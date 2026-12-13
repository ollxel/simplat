import React, { useCallback, useEffect, useRef, useState } from 'react';
import { createRoot } from 'react-dom/client';
import './style.css';

const $ = (v, min, max) => Math.max(min, Math.min(max, v));
const clanHue = (id) => (Number(id) * 47 + 158) % 360;
const speedLevels = [1, 2, 4, 8, 16, 32];
const terrainNames = ['Ground', 'Grass', 'Woodland', 'Rock', 'Water'];
const blockNames = ['None', 'Wall', 'Battery', 'Generator'];
const actionLabels = { move_n: 'Move north', move_e: 'Move east', move_s: 'Move south', move_w: 'Move west', harvest: 'Harvest', attack: 'Attack', share: 'Share energy', divide: 'Reproduce', build_wall: 'Build wall', build_battery: 'Build battery', build_generator: 'Build generator', transfer: 'Transfer energy', break: 'Break obstacle', idle: 'Idle' };

function decodeFrame(buffer) {
  const data = new DataView(buffer);
  if (data.byteLength < 24 || String.fromCharCode(data.getUint8(0), data.getUint8(1), data.getUint8(2), data.getUint8(3)) !== 'SPF1') throw new Error('Unsupported engine frame');
  const width = data.getUint16(4, true), height = data.getUint16(6, true), tick = Number(data.getBigUint64(8, true));
  const count = data.getUint32(16, true), speed = data.getUint16(20, true), flags = data.getUint16(22, true);
  const cellOffset = 24, agentOffset = cellOffset + width * height * 8;
  if (agentOffset + count * 22 > data.byteLength) throw new Error('Truncated engine frame');
  return { data, width, height, tick, count, speed, playing: Boolean(flags & 1), cellOffset, agentOffset };
}

async function postJson(path, payload) {
  const response = await fetch(path, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(payload) });
  const result = await response.json();
  if (!response.ok || result.ok === false) throw new Error(result.message || `HTTP ${response.status}`);
  return result;
}

const tileSprites = new Map();
function tileSprite(terrain, block, flags) {
  const key = `${terrain}:${block}:${flags & 3}`; let sprite = tileSprites.get(key); if (sprite) return sprite;
  sprite = document.createElement('canvas'); sprite.width = sprite.height = 32; const c = sprite.getContext('2d');
  c.fillStyle = terrain === 4 ? '#263c40' : terrain === 3 ? '#444945' : terrain === 2 ? '#33443a' : terrain === 1 ? '#3d4a39' : '#303a33'; c.fillRect(0, 0, 32, 32);
  if (terrain === 4) { c.fillStyle = 'rgba(126,172,174,.22)'; c.fillRect(0, 23, 32, 2); }
  else if (terrain === 2) { c.fillStyle = '#65745e'; c.beginPath(); c.arc(16, 15, 9, 0, Math.PI * 2); c.fill(); c.fillStyle = '#849178'; c.beginPath(); c.arc(14, 13, 3, 0, Math.PI * 2); c.fill(); }
  else if (terrain === 3) { c.fillStyle = '#85877c'; c.beginPath(); c.moveTo(6, 25); c.lineTo(9, 9); c.lineTo(21, 6); c.lineTo(27, 19); c.lineTo(22, 27); c.closePath(); c.fill(); }
  if ((flags & 1) && block === 0) { c.strokeStyle = '#9b9c8d'; c.lineWidth = 2; c.beginPath(); c.moveTo(8, 8); c.lineTo(24, 24); c.moveTo(24, 8); c.lineTo(8, 24); c.stroke(); }
  if (block === 1) { c.fillStyle = '#777c72'; c.fillRect(4, 6, 24, 20); c.strokeStyle = '#adb0a2'; c.lineWidth = 1; c.strokeRect(5, 7, 22, 18); }
  else if (block === 2) { c.fillStyle = '#526e73'; c.fillRect(6, 4, 20, 24); c.strokeStyle = '#9bafa3'; c.lineWidth = 1; c.strokeRect(7, 5, 18, 22); }
  else if (block === 3) { c.strokeStyle = flags & 2 ? '#c1c89d' : '#b5b4a1'; c.lineWidth = 2.5; c.beginPath(); c.arc(16, 16, 9.5, 0, Math.PI * 2); c.stroke(); c.fillStyle = '#e0cf9d'; c.beginPath(); c.arc(16, 16, 2.4, 0, Math.PI * 2); c.fill(); }
  tileSprites.set(key, sprite); return sprite;
}

function drawField(canvas, frame, camera, zoom, selectedCell) {
  const rect = canvas.getBoundingClientRect(), dpr = Math.min(2, window.devicePixelRatio || 1);
  const width = Math.max(1, Math.round(rect.width * dpr)), height = Math.max(1, Math.round(rect.height * dpr));
  if (canvas.width !== width || canvas.height !== height) { canvas.width = width; canvas.height = height; }
  const ctx = canvas.getContext('2d', { alpha: false }); ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  const w = rect.width, h = rect.height, size = zoom, data = frame.data;
  ctx.fillStyle = '#171d19'; ctx.fillRect(0, 0, w, h);
  const x0 = Math.max(0, Math.floor(camera.x)), y0 = Math.max(0, Math.floor(camera.y));
  const x1 = Math.min(frame.width, x0 + Math.ceil(w / size) + 1), y1 = Math.min(frame.height, y0 + Math.ceil(h / size) + 1);
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
    const i = y * frame.width + x, p = frame.cellOffset + i * 8, sx = (x - camera.x) * size, sy = (y - camera.y) * size;
    const tr = data.getUint8(p), fertility = data.getUint8(p + 1), block = data.getUint8(p + 2), flags = data.getUint8(p + 3), nutrients = data.getUint16(p + 4, true), stored = data.getUint16(p + 6, true);
    ctx.drawImage(tileSprite(tr, block, flags), sx, sy, size, size);
    if (fertility && block === 0 && tr !== 4) { ctx.fillStyle = 'rgba(174,199,139,.24)'; ctx.beginPath(); ctx.arc(sx + size * .5, sy + size * .54, Math.max(1, size * .045), 0, Math.PI * 2); ctx.fill(); }
    if (nutrients && block === 0 && tr !== 4 && size >= 8) { ctx.fillStyle = `rgba(218,190,126,${Math.min(.7, .12 + nutrients / 8000)})`; ctx.beginPath(); ctx.arc(sx + size * .5, sy + size * .5, Math.max(1, size * .045 + Math.sqrt(nutrients) * .012), 0, Math.PI * 2); ctx.fill(); }
    if (block === 2 && size >= 10 && stored > 0) { ctx.fillStyle = '#c0d0bb'; ctx.fillRect(sx + size * .29, sy + size * .68, size * .42 * Math.min(1, stored / 5000), Math.max(1, size * .07)); }
    if (size > 18) { ctx.strokeStyle = 'rgba(12,18,14,.18)'; ctx.lineWidth = .6; ctx.strokeRect(sx + .3, sy + .3, size - .6, size - .6); }
  }
  for (let i = 0, p = frame.agentOffset; i < frame.count; i++, p += 22) {
    const id = data.getUint32(p, true), x = data.getUint16(p + 4, true), y = data.getUint16(p + 6, true);
    if (x < x0 - 1 || x > x1 || y < y0 - 1 || y > y1) continue;
    const energy = data.getUint16(p + 8, true), maxEnergy = data.getUint16(p + 10, true), clan = data.getUint32(p + 16, true);
    const sx = (x - camera.x + .5) * size, sy = (y - camera.y + .5) * size, r = Math.max(2.2, size * .29), ratio = energy / Math.max(1, maxEnergy), hue = clanHue(clan);
    ctx.fillStyle = `hsl(${hue} 24% 58%)`; ctx.strokeStyle = `hsl(${hue} 35% 83%)`; ctx.lineWidth = Math.max(1, size * .065); ctx.beginPath(); ctx.arc(sx, sy, r, 0, Math.PI * 2); ctx.fill(); ctx.stroke();
    ctx.strokeStyle = ratio > .5 ? '#d0d5ad' : ratio > .22 ? '#dfbd81' : '#bd8179'; ctx.lineWidth = Math.max(1.2, size * .09); ctx.beginPath(); ctx.arc(sx, sy, r * .88, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * ratio); ctx.stroke();
  }
  if (selectedCell) { const sx = (selectedCell.x - camera.x) * size, sy = (selectedCell.y - camera.y) * size; ctx.strokeStyle = '#e0d8bd'; ctx.lineWidth = 1.5; ctx.strokeRect(sx + 1, sy + 1, size - 2, size - 2); }
}
function AgentInspector({ agentId, onClose, onSelectAgent }) {
  const [detail, setDetail] = useState(null), [error, setError] = useState('');
  useEffect(() => {
    let alive = true; const controller = new AbortController();
    const load = async () => { try { const r = await fetch(`/api/inspect?id=${agentId}`, { signal: controller.signal, cache: 'no-store' }); if (!r.ok) throw new Error('Agent no longer available'); const value = await r.json(); if (alive) { setDetail(value); setError(''); } } catch (e) { if (alive && e.name !== 'AbortError') setError(e.message); } };
    load(); const timer = setInterval(load, 1200);
    return () => { alive = false; controller.abort(); clearInterval(timer); };
  }, [agentId]);
  const genome = detail?.neat?.['sim.neat_brain'];
  return <aside className="inspector" aria-label="Agent inspector">
    <header className="inspector-head"><div><div className="overline">Selected agent</div><h2>#{agentId}</h2></div><button className="close" onClick={onClose} aria-label="Close inspector">×</button></header>
    {error && <p className="notice">{error}</p>}{!detail && !error && <p className="muted">Reading agent state…</p>}
    {detail && <>
      <div className="agent-identity"><span className="clan-mark" style={{ '--clan': clanHue(detail.clan) }}></span><div><strong>Clan {detail.clan}</strong><small>Coordinates {detail.x}, {detail.y}</small></div><span className={`alive ${detail.alive ? 'is-alive' : ''}`}>{detail.alive ? 'Alive' : 'Lost'}</span></div>
      <div className="bars"><div className="barline"><div><span>Energy</span><b>{detail.energy} / {detail.max_energy}</b></div><i><em style={{ width: `${$(100 * detail.energy / Math.max(1, detail.max_energy), 0, 100)}%` }} /></i></div><div className="barline"><div><span>Health</span><b>{detail.hp} / {detail.max_hp}</b></div><i><em className="health" style={{ width: `${$(100 * detail.hp / Math.max(1, detail.max_hp), 0, 100)}%` }} /></i></div></div>
      <section className="detail-section"><div className="section-label">Condition</div><dl className="detail-grid"><div><dt>Strength</dt><dd>{detail.strength}</dd></div><div><dt>Age</dt><dd>{genome?.age ?? '—'} ticks</dd></div><div><dt>Current action</dt><dd>{actionLabels[genome?.action] || genome?.action || '—'}</dd></div><div><dt>Gestation</dt><dd>{detail.gestation || '—'}</dd></div></dl></section>
      <section className="detail-section"><div className="section-label">Genome</div><dl className="detail-grid"><div><dt>Generation</dt><dd>{genome?.generation ?? '—'}</dd></div><div><dt>Species</dt><dd>{genome?.species ?? '—'}</dd></div><div><dt>Fitness</dt><dd>{Number(genome?.fitness || 0).toFixed(2)}</dd></div><div><dt>Offspring</dt><dd>{genome?.offspring ?? 0}</dd></div></dl><div className="hashline"><span>Genome fingerprint</span><code>{genome?.genome_hash || 'NEAT disabled'}</code></div></section>
      <section className="detail-section lineage-detail"><div className="section-label">Parentage</div><div className="parents">{(genome?.parents || [null, null]).map((id, index) => <div className="parent" key={index}><span>Parent {index + 1}</span>{id == null ? <b className="muted">Founder</b> : <button onClick={() => onSelectAgent(id)}>Agent #{id}</button>}</div>)}</div></section>
      <footer className="inspector-foot">State at tick {detail.tick}</footer>
    </>}
  </aside>;
}

function FieldInspector({ cell, onClose }) {
  return <aside className="inspector" aria-label="Cell inspector"><header className="inspector-head"><div><div className="overline">Selected location</div><h2>Cell {cell.x}, {cell.y}</h2></div><button className="close" onClick={onClose} aria-label="Close inspector">×</button></header>
    <section className="detail-section"><div className="section-label">Environment</div><dl className="detail-grid"><div><dt>Terrain</dt><dd>{terrainNames[cell.terrain]}</dd></div><div><dt>Fertility</dt><dd>{cell.fertility} / 3</dd></div><div><dt>Nutrient reserve</dt><dd>{cell.energy}</dd></div><div><dt>Structure</dt><dd>{blockNames[cell.block]}</dd></div><div><dt>Stored energy</dt><dd>{cell.stored}</dd></div><div><dt>Generator</dt><dd>{cell.block === 3 ? (cell.active ? 'Active' : 'In progress') : '—'}</dd></div></dl></section>
  </aside>;
}

function App() {
  const canvasRef=useRef(null), frameRef=useRef(null), cameraRef=useRef({x:0,y:0}), zoomRef=useRef(16), selectionRef=useRef(null), dragRef=useRef(null), commandRef=useRef(null), pointerMovedRef=useRef(false);
  const [playing,setPlaying]=useState(true),[speed,setSpeed]=useState(1),[tick,setTick]=useState(0),[population,setPopulation]=useState(0);
  const [selectedAgent,setSelectedAgent]=useState(null),[selectedCell,setSelectedCell]=useState(null);
  const [commandOpen,setCommandOpen]=useState(false),[command,setCommand]=useState(''),[commandOutput,setCommandOutput]=useState(''),[notice,setNotice]=useState('');
  const focusCell=useCallback((x,y,frame=frameRef.current)=>{if(!frame)return;const rect=canvasRef.current?.getBoundingClientRect();if(!rect)return;const cols=Math.ceil(rect.width/zoomRef.current),rows=Math.ceil(rect.height/zoomRef.current),camera=cameraRef.current;camera.x=$(x-Math.floor(cols/2),0,Math.max(0,frame.width-cols));camera.y=$(y-Math.floor(rows/2),0,Math.max(0,frame.height-rows));selectionRef.current={x,y};},[]);

  // Poll updates refs and small text only; it never feeds every frame through React.
  useEffect(()=>{let stopped=false,timer=null,inFlight=false,lastHudUpdate=0;const poll=async()=>{if(inFlight||stopped)return;inFlight=true;try{const r=await fetch('/api/frame',{cache:'no-store'});if(!r.ok)throw new Error(`Engine returned ${r.status}`);const frame=decodeFrame(await r.arrayBuffer());if(stopped)return;frameRef.current=frame;if(performance.now()-lastHudUpdate>900){setTick(frame.tick);setPopulation(frame.count);setPlaying(frame.playing);setSpeed(frame.speed);lastHudUpdate=performance.now();}if(!cameraRef.current.initialized){const rect=canvasRef.current?.getBoundingClientRect(),cols=rect?Math.ceil(rect.width/zoomRef.current):60,rows=rect?Math.ceil(rect.height/zoomRef.current):36;cameraRef.current={x:Math.max(0,(frame.width-cols)/2),y:Math.max(0,(frame.height-rows)/2),initialized:true};}setNotice('');}catch(e){if(!stopped)setNotice(`Engine connection: ${e.message}`);}finally{inFlight=false;if(!stopped)timer=setTimeout(poll,110);}};poll();return()=>{stopped=true;clearTimeout(timer);};},[]);

  useEffect(()=>{let raf=0,last=0;const draw=now=>{if(now-last>=30&&frameRef.current&&canvasRef.current){drawField(canvasRef.current,frameRef.current,cameraRef.current,zoomRef.current,selectionRef.current);last=now;}raf=requestAnimationFrame(draw);};raf=requestAnimationFrame(draw);const resize=()=>{if(frameRef.current&&canvasRef.current)drawField(canvasRef.current,frameRef.current,cameraRef.current,zoomRef.current,selectionRef.current);};window.addEventListener('resize',resize);return()=>{cancelAnimationFrame(raf);window.removeEventListener('resize',resize);};},[]);
  const setRate=useCallback(async(next)=>{const bounded=speedLevels.reduce((a,b)=>Math.abs(b-next)<Math.abs(a-next)?b:a,1);try{await postJson('/api/control',{action:'speed',value:bounded});setSpeed(bounded);}catch(e){setNotice(e.message);}},[]);
  const togglePlay=useCallback(async()=>{try{const result=await postJson('/api/control',{action:playing?'pause':'play'});setPlaying(result.message!=='simulation paused');}catch(e){setNotice(e.message);}},[playing]);
  const singleStep=useCallback(async()=>{try{await postJson('/api/control',{action:'step'});setPlaying(false);}catch(e){setNotice(e.message);}},[]);
  const closeInspector=useCallback(()=>{setSelectedAgent(null);setSelectedCell(null);selectionRef.current=null;},[]);
  const selectAt=useCallback((x,y)=>{const frame=frameRef.current;if(!frame||x<0||y<0||x>=frame.width||y>=frame.height)return;const i=y*frame.width+x,p=frame.cellOffset+i*8,d=frame.data;let agentId=null;for(let a=0,offset=frame.agentOffset;a<frame.count;a++,offset+=22){if(d.getUint16(offset+4,true)===x&&d.getUint16(offset+6,true)===y){agentId=d.getUint32(offset,true);break;}}selectionRef.current={x,y};setSelectedCell({x,y,terrain:d.getUint8(p),fertility:d.getUint8(p+1),block:d.getUint8(p+2),active:Boolean(d.getUint8(p+3)&2),energy:d.getUint16(p+4,true),stored:d.getUint16(p+6,true)});setSelectedAgent(agentId);},[]);
  const submitCommand=useCallback(async(event)=>{event?.preventDefault();const text=command.trim();if(!text){setCommandOpen(false);return;}try{const result=await postJson('/api/command',{command:text});setCommandOutput(result.message||'Done.');setTick(result.tick);setNotice('');}catch(e){setCommandOutput(e.message);}setCommand('');setCommandOpen(false);},[command]);

  // Port of the terminal viewport key map; text controls keep their native keys.
  useEffect(()=>{const onKey=event=>{
    const target=event.target;if(target instanceof HTMLElement&&(target.isContentEditable||['INPUT','TEXTAREA','SELECT'].includes(target.tagName)))return;
    const key=event.key,lower=key.toLowerCase(),frame=frameRef.current;
    if(key==='Escape'){if(commandOpen){setCommandOpen(false);setCommand('');}else closeInspector();return;}
    if(key===':'){event.preventDefault();setCommandOpen(true);requestAnimationFrame(()=>commandRef.current?.focus());return;}
    if(key===' '||lower==='p'){event.preventDefault();togglePlay();return;}
    if(lower==='n'){event.preventDefault();singleStep();return;}
    if(key==='['||key===']'){event.preventDefault();const index=speedLevels.indexOf(speed);setRate(speedLevels[$(index+(key===']'?1:-1),0,speedLevels.length-1)]);return;}
    if(key==='+'||key==='='){event.preventDefault();zoomRef.current=$(zoomRef.current+2,6,40);return;}
    if(key==='-'){event.preventDefault();zoomRef.current=$(zoomRef.current-2,6,40);return;}
    if(!frame)return;
    if(['w','a','s','d'].includes(lower)){event.preventDefault();const step=Math.max(2,Math.round(36/zoomRef.current));if(lower==='w')cameraRef.current.y-=step;if(lower==='s')cameraRef.current.y+=step;if(lower==='a')cameraRef.current.x-=step;if(lower==='d')cameraRef.current.x+=step;const rect=canvasRef.current?.getBoundingClientRect(),cols=rect?Math.ceil(rect.width/zoomRef.current):1,rows=rect?Math.ceil(rect.height/zoomRef.current):1;cameraRef.current.x=$(cameraRef.current.x,0,Math.max(0,frame.width-cols));cameraRef.current.y=$(cameraRef.current.y,0,Math.max(0,frame.height-rows));return;}
    const dir=({ArrowLeft:[-1,0],h:[-1,0],ArrowRight:[1,0],l:[1,0],ArrowUp:[0,-1],k:[0,-1],ArrowDown:[0,1],j:[0,1]})[key]||({h:[-1,0],l:[1,0],k:[0,-1],j:[0,1]})[lower];
    if(dir){event.preventDefault();const old=selectionRef.current||{x:Math.floor(frame.width/2),y:Math.floor(frame.height/2)};selectAt($(old.x+dir[0],0,frame.width-1),$(old.y+dir[1],0,frame.height-1));}
  };window.addEventListener('keydown',onKey);return()=>window.removeEventListener('keydown',onKey);},[commandOpen,closeInspector,selectAt,setRate,singleStep,speed,togglePlay]);

  const onPointerDown=e=>{e.currentTarget.setPointerCapture(e.pointerId);dragRef.current={x:e.clientX,y:e.clientY,camera:{...cameraRef.current}};pointerMovedRef.current=false;};
  const onPointerMove=e=>{if(!dragRef.current)return;const dx=e.clientX-dragRef.current.x,dy=e.clientY-dragRef.current.y;if(Math.abs(dx)+Math.abs(dy)>4)pointerMovedRef.current=true;if(pointerMovedRef.current){const frame=frameRef.current,rect=canvasRef.current?.getBoundingClientRect(),cols=rect?Math.ceil(rect.width/zoomRef.current):1,rows=rect?Math.ceil(rect.height/zoomRef.current):1;cameraRef.current.x=$(dragRef.current.camera.x-dx/zoomRef.current,0,Math.max(0,(frame?.width||1)-cols));cameraRef.current.y=$(dragRef.current.camera.y-dy/zoomRef.current,0,Math.max(0,(frame?.height||1)-rows));}};
  const onPointerUp=e=>{if(!dragRef.current)return;if(!pointerMovedRef.current){const r=canvasRef.current.getBoundingClientRect(),x=Math.floor(cameraRef.current.x+(e.clientX-r.left)/zoomRef.current),y=Math.floor(cameraRef.current.y+(e.clientY-r.top)/zoomRef.current);selectAt(x,y);}dragRef.current=null;};
  const onWheel=e=>{e.preventDefault();const r=canvasRef.current.getBoundingClientRect(),mx=e.clientX-r.left,my=e.clientY-r.top,wx=cameraRef.current.x+mx/zoomRef.current,wy=cameraRef.current.y+my/zoomRef.current;zoomRef.current=$(zoomRef.current*Math.exp(-e.deltaY*.001),6,40);const frame=frameRef.current,cols=Math.ceil(r.width/zoomRef.current),rows=Math.ceil(r.height/zoomRef.current);cameraRef.current.x=$(wx-mx/zoomRef.current,0,Math.max(0,(frame?.width||1)-cols));cameraRef.current.y=$(wy-my/zoomRef.current,0,Math.max(0,(frame?.height||1)-rows));};

  return <main className="app-shell">
    <header className="topbar"><div className="brand"><span className="brand-mark">s.</span><span className="brand-name">simplat</span><span className="brand-divider"/><span className="brand-mode">FIELD VIEW</span></div>
      <div className="run-controls"><span className="run-meta"><b>{tick.toLocaleString()}</b><small>tick</small><i/><b>{population.toLocaleString()}</b><small>agents</small></span><button className="transport" onClick={togglePlay}>{playing?'Pause':'Resume'}</button><button className="transport step" onClick={singleStep}>Step</button><label className="rate"><span>Speed</span><select value={speed} onChange={e=>setRate(Number(e.target.value))}>{speedLevels.map(v=><option value={v} key={v}>{v}×</option>)}</select></label></div>
    </header>
    <section className="field-area"><canvas ref={canvasRef} className="field-canvas" onPointerDown={onPointerDown} onPointerMove={onPointerMove} onPointerUp={onPointerUp} onPointerCancel={()=>{dragRef.current=null;}} onWheel={onWheel} aria-label="Artificial life field"/>
      <div className="field-caption"><span>WORLD FIELD</span><span>{frameRef.current?`${frameRef.current.width} × ${frameRef.current.height}`:'Connecting'}</span></div>
      <div className="field-legend"><span><i className="legend-agent"/>agents</span><span><i className="legend-resource"/>nutrients</span><span><i className="legend-structure"/>structures</span></div>
      <div className="field-hint">Drag to move · Scroll to zoom · Click an agent to inspect</div>
    </section>
    {selectedAgent!==null&&<AgentInspector key={selectedAgent} agentId={selectedAgent} onClose={closeInspector} onSelectAgent={id=>{setSelectedAgent(id);const frame=frameRef.current;let x=null,y=null;if(frame){for(let i=0,p=frame.agentOffset;i<frame.count;i++,p+=22)if(frame.data.getUint32(p,true)===id){x=frame.data.getUint16(p+4,true);y=frame.data.getUint16(p+6,true);break;}}if(x!==null)focusCell(x,y,frame);}}/>}
    {selectedAgent===null&&selectedCell&&<FieldInspector cell={selectedCell} onClose={closeInspector}/>}
    {commandOpen&&<div className="command-layer" role="dialog" aria-modal="true"><form className="command-box" onSubmit={submitCommand}><span>:</span><input ref={commandRef} autoFocus value={command} onChange={e=>setCommand(e.target.value)} placeholder="step 100 · status · map · story · neat · save PATH…"/><button type="submit">Run</button><button type="button" className="command-close" onClick={()=>setCommandOpen(false)}>Esc</button></form>{commandOutput&&<pre className="command-output">{commandOutput}</pre>}</div>}
    {notice&&<div className="notice-toast">{notice}</div>}{commandOutput&&!commandOpen&&<div className="command-result"><pre>{commandOutput}</pre><button aria-label="Dismiss command output" onClick={()=>setCommandOutput('')}>×</button></div>}
    <footer className="keyline"><span><kbd>Space</kbd>/<kbd>P</kbd> pause</span><span><kbd>N</kbd> step</span><span><kbd>[</kbd>/<kbd>]</kbd> speed</span><span><kbd>WASD</kbd> pan</span><span><kbd>← ↑ ↓ →</kbd>/<kbd>HJKL</kbd> inspect</span><span><kbd>+</kbd>/<kbd>−</kbd> zoom</span><span><kbd>:</kbd> command</span><span className="connection"><i/> C++ engine</span></footer>
  </main>;
}

createRoot(document.getElementById('root')).render(<React.StrictMode><App/></React.StrictMode>);
