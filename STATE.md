# STATE.md

Read this file before starting a feed. It is the shared memory for the
`simplat` / emergent-simulation-engine effort and supersedes repeated context in
later task briefs. Update it at the end of every feed.

## Project overview

`simplat` is a deterministic C++20 agent simulation with an ASCII-first
interface: a tile world of agents, regions, resources, factions, relationships,
barter, crafted equipment, tiered settlements, a named chronicle, and a native
mod plugin surface. It builds as one static core library (`simcore`) plus an
SFML interactive map and a text CLI/batch runner. Design goals are determinism
(same seed + config + mod order => byte-identical output), dense integer-handle
storage on flat vectors, a preallocated event ring, and no per-tick heap
allocation in the hot loop. Since F1 every 10 m macro cell owns a 10x10 block of
1 m micro cells. F2 made that layer interactive and visible: each micro cell now
carries a terrain surface height plus a bounded typed block stack, agents have a
micro position and standing height, PlaceBlock/RemoveBlock/Climb actions enforce
reach and tool-tier rules, the SFML view toggles between macro and micro zoom
with Ctrl+plus/Ctrl+minus/Ctrl+scroll, and micro zoom draws one elevation-shaded
quad per 1 m cell with a block-stack overlay. F3 then replaced that quad renderer
with an ASCII-first glyph atlas: one pre-rendered monospace atlas supplies every
cell as a textured quad, the window has three discrete zoom levels
(OVERVIEW / REGION / LOCAL) with cursor-anchored transitions and a footer HUD,
and settlement footprints render at all three levels. F4 kept the atlas and made
the camera scale continuous (`pixels_per_meter`, wheel zoom with 10% hysteresis
level switching and discrete Ctrl snapping) and added the first real city layer:
a closed ring of placed blocks becomes a `CityId` with ring/interior cells, a
macro territory mask, a population and a deterministic mod-overridable mayor;
block clusters outside the ring persist into suburbs; deterministic river-bank
clay deposits feed a `GatherClay` -> `core.kiln` -> `FireBrick` chain; snapshot
v4 persists all of it with v1/v2/v3 migration. F5 then fixed the last visible
shortcut in the micro layer: every agent now has a deterministic continuous
sub-cell position inside its authoritative 1 m cell (`micro_fx/fy`), wanders
while idle, and is drawn at fractional pixels at LOCAL zoom. It also restored the
city-construction layer F4 deferred: a blueprint registry (`core.hut`), a
`ChooseConstructionSite` utility gate in the agent loop, and `BuildBlock`, which
micro-walks, climbs, places `core.brick` blocks, consumes one brick per block and
emits `StructureCompleted`. Snapshot v5 persists sites/progress and the float
offsets and migrates v1-v4. F6 then closed the economy loop end to end: with a
kiln present, idle agents autonomously seek clay, gather it, return to a kiln,
fire bricks and build a hut with no player actions. It also added religion and
dialogue: every agent has an inherited `FaithState` (faith, devotion, doubt),
deterministic visions reference real people/locations and the object of worship,
can move devotion/doubt and convert non-believers or doubters, and an optional
external patroll JSON corpus drives slot-filled conversations with relationship,
belief, goal and action effects. Snapshot v6 persists faith/goals/dialogue and
migrates v1-v5. F7 then closed the last two visible gaps: agents glide between
cells because every logical move starts a short visual interpolation leg
(`visual_micro_x/y`, `move_progress`) that the per-agent tick advances and the
LOCAL renderer draws, and the economy can bootstrap itself because agents gather
stone on mountain outcrops and build the first `core.kiln` before the F6 clay ->
brick -> hut chain takes over. Both parts are gated so golden worlds never enter
them: the trail is rendering-only (excluded from `state_hash`) and the kiln AI
only runs when a city exists. Snapshot v7 persists stone and the visual trail and
migrates v1-v6. F8 then opened the extension boundary to decisions: a mod can
opt in (`supplies_intents`) to receive an allocation-free `AgentView` per agent
per tick and return an `ActionIntent` that `World::dispatch_intent` validates and
executes through the existing action space, while `World::events_since` feeds
deterministic event rewards. The per-agent loop is one false branch unless an
intent mod is attached and the world enabled intents (CLI `--neat`), so mod-free
runs are untouched. The reference consumer is `mods/neat_brain` (deterministic
NEAT genomes, speciation, evolution, snapshot state), and snapshot v8
(`SIMPLAT22`) adds a two-byte intent header token plus an explicit `MODS`
section. The CLI ASCII output is still byte-identical to F2/F3/F4/F5/F6/F7.

## Actual directory layout (verified by listing the repo)

```text
CMakeLists.txt                  build, mod plugin discovery, smoke/grid/blocks/view/bench targets
README.md                       user-facing build, controls (incl. Ctrl zoom), CLI and mod contract
docs/ARCHITECTURE.md            proposed production layout and tick design
include/sim/engine.hpp          world/agent data, cities, clay/stone nodes, blueprints/sites, faith/dialogue, events, registries, actions, snapshots, RNG streams
include/sim/world_grid.hpp      MicroCell (8-byte POD, height + 4-slot stack) / MacroCell / WorldGrid
include/sim/mod_api.hpp         Mod / ModRegistrar virtual hook surface (F2 content hooks, F4 policy hook)
include/sim/mod_loader.hpp      TOML discovery, dependency ordering, native plugin loading
include/sim/render.hpp          ASCII reports, ZoomLevel dispatch, and the shared cell palette (macro_glyph/micro_glyph/glyph_color)
include/sim/settlement.hpp      deterministic tiered settlement footprint + settlement_max_cells
include/sim/view.hpp            ViewZoomLevel + CameraZoom (continuous ppm + discrete snap), continuous layout, cursor anchoring, footer HUD, GlyphAtlas, ViewFrame
include/sim/embedded_font.hpp   accessor for the font embedded into the binary at build time
assets/fonts/DejaVuSansMono.ttf vendored monospace font (340 KiB, Bitstream Vera/Arev license)
assets/fonts/LICENSE_DejaVuSansMono.txt  font license text (redistribution notice)
assets/fonts/README.md          font provenance, sha256, glyph coverage and embedding notes
cmake/embed_font.cmake          pure-CMake generator for the embedded-font translation unit
src/engine.cpp                  tick phases, RNG, micro/clay, sub-cell agents, cities, construction, autonomous economy, faith/visions, patroll dialogue, snapshot IO
src/render.cpp                  macro/micro ASCII maps, stack overlay + height column, chronicle, story, inspector
src/settlement.cpp              tier-dependent hearth/dwelling/street/wall layout
src/view.cpp                    SFML glyph-atlas renderer: zoom, HUD, overlays, interpolated LOCAL agents, ?/! markers
src/mod_loader.cpp              manifest validation, dependency sort, dlopen/LoadLibrary
src/main.cpp                    argument parsing, SFML launch, CLI loop, batch runner (unchanged by F2 and F3)
mods/MODDING.md                 in-folder modding guide
mods/bounded_memory/            example plugin: bounded subjective memory
mods/settlement_watcher/        example plugin: settlement tracking + observe action
tests/smoke.cpp                 end-to-end determinism/mod/snapshot test
tests/grid_test.cpp             grid, macro-ASCII golden, ASCII zoom, v1-v5 snapshot migration
tests/blocks_test.cpp           blocks/actions/cities + F5/F6/F7 trail, economy, kiln bootstrap, faith/dialogue, v7 snapshots
tests/view_test.cpp             SFML-free zoom + offscreen frames, continuous LOCAL agent pixels
tests/bench.cpp                 reproducible perf harness (not a timed ctest)
tests/data/snapshot_v1.txt      frozen SIMPLAT15 fixture (seed 7777, 64x32, 40 agents, tick 37)
tests/data/snapshot_v2.txt      frozen SIMPLAT16 fixture (seed 7777, 32x16, 40 agents, tick 37)
tests/data/snapshot_v3.txt      frozen SIMPLAT17 fixture (seed 7777, 32x16, 40 agents, tick 37)
tests/data/snapshot_v4.txt      frozen SIMPLAT18 fixture (seed 7777, 32x16, 40 agents, tick 37)
tests/data/snapshot_v5.txt      frozen SIMPLAT19 fixture (seed 7777, 32x16, 40 agents, tick 37)
tests/data/snapshot_v6.txt      frozen SIMPLAT20 fixture (seed 7777, 32x16, 40 agents, tick 37)
build/                          CMake build tree (untracked)
```

## Existing subsystems and their files

| Subsystem | Files | Notes |
|---|---|---|
| Deterministic PRNG | `include/sim/engine.hpp`, `src/engine.cpp` | `mix64`; `RngStreamId {WorldMacro, WorldMicro, Agent}`; `rng_stream_seed()`. `WorldMacro` is the legacy identity (`== seed`). Agent streams unchanged. |
| Macro world | `include/sim/engine.hpp`, `src/engine.cpp` | `TerrainKind` tile grid, `Location` regions (16x16 tiles), `Edge` graph, flat vectors. |
| Micro world grid | `include/sim/world_grid.hpp`, `src/engine.cpp` | `MicroCell` 8 bytes = elevation, detail, `base_height`, `block_count`, 4 block-type slots. `MacroCell` = 100 micros inline + derived means (802 bytes). `WorldGrid` = one `vector<MacroCell>`, `macro_at`/`micro_at`, `micro_index`. |
| Heightmap worldgen | `src/engine.cpp` (`build_micro_grid`) | Deterministic: elevation + micro terrain + `variant` byte => surface height. Region-centre macros get a low flat "city bias" plateau (2..6); open field follows elevation. Pure function of seed + macro terrain. |
| Block/tool registries | `include/sim/engine.hpp`, `src/engine.cpp` | Flat vectors, id = 1-based index. Built-ins: `core.dirt` (t0), `core.wood` (t0), `core.stone` (t1); tools `core.flint` t1/q0, `core.bronze` t2/q34, `core.steel` t3/q67. Max 255 ids each. |
| Construction actions | `src/engine.cpp` | `World::place_block/remove_block/climb` + built-in dispatch `BuiltinAction::PlaceBlock/RemoveBlock/Climb/GatherClay/FireBrick/BuildBlock/GatherStone` (ids `0x80000000+`, F5 appends `0x80000005`, F7 appends `0x80000006`). Reach helper `agent_can_place_at` is inline in `engine.hpp`. Tool tier is derived from `item_quality[Tool]` through the tool registry. |
| Agents / factions / social | `include/sim/engine.hpp`, `src/engine.cpp` | Dense `Id` handles. Authoritative standing cell remains integer `micro_x/micro_y` + `position_height`; F5 adds continuous `micro_fx/micro_fy` in `[0,1)` (excluded from `state_hash`), a deterministic random cell+offset on init/spawn/macro entry, and a pure idle wander. Macro movement/pathfinding/RNG stream unchanged; `position_height` follows the authoritative cell. F7 adds the rendering-only trail `visual_micro_x/y` (global metres), `visual_from_x/y` (leg origin) and `move_progress` (0..1, `visual_move_speed=1/3`), advanced once per agent per tick and lerped from the leg origin to the authoritative cell; excluded from `state_hash`, no RNG draws. `World::sync_agent_visual()` re-anchors agents repositioned by hand (tests/mods). |
| Tick loop | `src/engine.cpp` (`World::step`) | Environment -> per-agent decisions/actions -> social/faction -> mods -> tick advance. **Still unchanged by F2** (phase order and RNG). |
| Event log / chronicle | `include/sim/engine.hpp`, `src/engine.cpp` | Fixed 131072-event ring, zero allocation per emit. F2 appended 29-31, F4 32-38, F5 appends `StructureCompleted=39`, F6 40-42, F7 appends `StoneGathered=43`. |
| Snapshot IO | `src/engine.cpp` (`World::save` / `World::load`) | Text format, `SIMPLAT22` (v8) written; `SIMPLAT15`..`SIMPLAT21` migrated on load. v7 appends `visual_micro_x visual_micro_y move_progress stone` per agent; v8 appends one intent-flag token to the header and writes a `MODS <n>` section (name + state per mod) only when mods are attached; older defaults are the authoritative cell, progress 1, stone 0 and intents off. |
| Mod API | `include/sim/mod_api.hpp` | F2 added `ModRegistrar::register_block_type` and `register_tool`; F4 added `ModRegistrar::add_policy` with the `mayor_selection` policy; F8 added `supplies_intents()`/`on_agent_tick(... AgentView, ActionIntent&)` and the `AgentView`/`ActionIntent` PODs (additive, source-compatible; API version stays 1). |
| Mod loader | `include/sim/mod_loader.hpp`, `src/mod_loader.cpp` | Manifest validation, dependency/cycle resolution, stable `(load_priority, id)` order, native plugins. |
| Settlement layout | `include/sim/settlement.hpp`, `src/settlement.cpp` | Shared deterministic footprint used by both renderers. |
| Shared cell palette | `include/sim/render.hpp`, `src/render.cpp` | `GlyphColor` slots, `GlyphSpec`, `macro_glyph()`, `micro_glyph()`, `glyph_color()`, `settlement_micro_glyph()`, `settlement_marker_glyph()`. Both renderers take their glyph from here, so the CLI map and the window can never disagree. The ASCII SGR table is the pre-F3 per-glyph switch expressed as data; `render_macro_map` still emits the identical byte stream. |
| ASCII presentation | `include/sim/render.hpp`, `src/render.cpp` | `ZoomLevel {Macro, Micro}` (CLI contract, untouched by F3); macro map byte-identical to F1/F2 goldens; micro map overlays block-count digits and a right-hand max-surface-height column. Its settlement buffer stays at the historical 128 cells because the bytes are frozen. |
| SFML presentation | `include/sim/view.hpp`, `src/view.cpp` | `ViewZoomLevel {Overview, Region, Local}` with an additively extended `CameraZoom` (F3 discrete + F4 continuous `pixels_per_meter`/hysteresis/`zoom_layout_continuous`) and the same pure helpers. `GlyphAtlas` is still built once; `ViewFrame` stays allocation-free in steady state. F5 draws LOCAL agents as direct glyph quads at their continuous position (never cell stamps) and exposes `drawn_agents()`; F7 draws them from the interpolated trail (`visual_micro_x/y`) so a moving agent appears between cells on intermediate ticks; the vertex array grows once if the visible agent count grows. |
| City ring detection | `include/sim/engine.hpp`, `src/engine.cpp` | `CityId`/`City`/`Suburb`/`ClayNode`. `place_block`/`remove_block` feed a dedup dirty-cell queue (bitmap + reserved vector); the first statement of each `World::step` frame runs `update_city_state()`. 4-connected placed-block components are flood-filled; a component with an enclosed interior becomes a city (ring+interior sorted `cells`, macro territory mask, center, population, mayor). Bounded by `city_scan_max_cells`/`city_bbox_max_cells`; overflow does one full scan. City ids/probes are stable; a broken probe retires a city after `city_abandon_ticks`. |
| Suburbs | `include/sim/engine.hpp`, `src/engine.cpp` | Outside-city block clusters of >= `suburb_min_blocks` become candidates; surviving `suburb_persist_ticks` promotes them to a `Suburb` attached to the nearest active city (`SuburbFormed`/`SuburbAbandoned`) with 96-tick abandonment hysteresis. Maintenance runs every `city_maintenance_interval` ticks. |
| Mayor + policy | `include/sim/engine.hpp`, `src/engine.cpp`, `include/sim/mod_api.hpp` | Resident = active agent whose macro cell is in the city territory mask. Status = intellect+perception+loyalty+trust+energy/4, tiebreak lowest id. Assigned at formation, after a mayoral death (`kill_agent` clears the slot; prompt re-election) and by the maintenance sweep. `ModRegistrar::add_policy("mayor_selection", ...)` can replace the built-in choice; invalid overrides are diagnosed and ignored. |
| Blueprints / construction | `include/sim/engine.hpp`, `src/engine.cpp` | F5 `BlueprintId`/`BlueprintCell`/`Blueprint` (`core.hut`, priority 50: 2x1 footprint, 2 high, `core.brick` id 5) and `ConstructionSite` (stable id, blueprint, origin micro, city, per-cell `built`, `complete`). `choose_construction_site` gates on brick/energy/city and deterministically creates a local site inside the agent's city macro; `build_block` (action `0x80000005`) micro-walks, climbs onto the lower layer, places one block, consumes one brick, and emits `StructureCompleted=39`. Wired into the existing per-agent loop as one energy/brick-gated option; no extra RNG draws. F7 appends the second built-in plan `core.kiln` (id 1, priority 40, 1x1x1 cell of block `core.kiln` id 4) and makes the material data-driven: kiln cells cost 1 gathered stone, every other cell costs 1 brick. `can_afford_blueprint` gates new structures, existing incomplete sites are continuation-checked per next cell (so a stone kiln site never traps a brick-only hut builder), and a world that already has a kiln never starts another one from the generic builder. |
| Autonomous economy | `include/sim/engine.hpp`, `src/engine.cpp` | F6 `economy_step`/`seek_to_cell` are called from the per-agent block when `has_kiln_` (derived `kiln_cells_`). Agents micro-walk / nudge one macro tile / use existing region travel to the nearest clay node, gather, return to the nearest top-block kiln, fire, then return to their city for the F5 builder. Goals (`ShortGoal {SeekClay, SeekKiln, Build, Preach, SeekStone}` + `goal_target`) persist. Gated on energy>=55 and `fire_timer==0`; normal AI is suppressed while a brick is firing. No new RNG draws; golden worlds have no kiln and never enter the branch. F7 adds the bootstrap in front of it: the per-agent gate is `has_kiln_ || !cities.empty()`, and with no kiln but a city `economy_step` calls `kiln_bootstrap_step`, which gathers stone from the nearest outcrop and builds a `core.kiln` site (or walks back to the city macro first). Agents already carrying bricks/clay are never diverted, and every rejection on the AI path is silent (no per-tick diagnostic string); the F6 loop takes over on the tick the kiln block appears. |
| Faith / visions | `include/sim/engine.hpp`, `src/engine.cpp` | F6 `Faith` registry (3 built-ins: grove/bush, river, hearth/ancestors), per-agent compact `faith/devotion/doubt` (uint8 0..100, excluded from `state_hash`), deterministic initial faith and birth inheritance (more devout parent, tie lower faith id). `receive_vision(agent, source)` picks a real related agent/faith/location, moves devotion/doubt by deterministic hash, converts non-believers and doubters (`FaithChanged`), and records `Vision=40`/`FaithChanged=41`. The periodic trigger is city-gated (goldens never fire it). |
| Dialogue | `include/sim/engine.hpp`, `src/engine.cpp`, `src/render.cpp` | F6 external patroll schema `{id, category, when_conditions, template_slots, effects[]}`, loaded by a dependency-free JSON reader from `data/patroll/generated` (missing/empty = silent no-op, malformed = skipped + `data_errors()`). `run_dialogue` picks a relation first then a stranger, filters fragments by city/trust/faith/devotion/doubt, substitutes slots at render time (`{name}/{other}/{faith}/{deity}/{location}/{topic}`), applies relationship/belief/goal/action effects, sets the cooldown and records `Dialogue=42`. Per-agent periodic trigger is city+corpus gated. |
| Clay -> brick | `include/sim/engine.hpp`, `src/engine.cpp` | Independent of the frozen `ResourceKind`/`ItemKind` economy: `Agent::clay`, `brick`, `fire_timer` and `World::clay_nodes`. Nodes are generated from `WorldMicro` + a salt (no new stream), one per four river-bank macro cells, sorted. `GatherClay` (`0x80000003`, tier 1, reach 1 m) depletes a node; `FireBrick` (`0x80000004`) needs an adjacent `core.kiln` top block, consumes 2 clay, and produces 1 brick after `brick_fire_ticks=8`. F7 appends the stone side: `Agent::stone`, `World::stone_nodes` (one permanent outcrop per mountain macro, derived from `WorldMicro` + a salt, never persisted/hashed), `GatherStone` (`0x80000006`, tier 1, reach 1 m, inexhaustible) and `StoneGathered=43`. |
| Embedded font | `include/sim/embedded_font.hpp`, `cmake/embed_font.cmake`, `assets/fonts/` | The viewer's monospace font is shipped in the repo and embedded into `simcore` at build time; `load_view_font()` prefers it and only falls back to a system font with a printed diagnostic. |
| CLI / batch | `src/main.cpp` | `--cli`, `--batch N`, `--size WxH`, seed/agent/world args. **Unchanged by F2** (no new flags; built-in actions reachable via `action ID ACTOR TARGET` with argument defaulted). |
| Tests | `tests/*.cpp` | CTest: `simplat_smoke`, `simplat_grid_test` (v2-v6 fixture migration), `simplat_blocks_test` (F5 + F6 + F7: visual trail lag/snap, autonomous kiln bootstrap, gather-stone action, cross-macro seek, faith/vision/dialogue, v7 round-trip), `simplat_view_test` (zoom, continuous pixels, interpolated LOCAL raster, ?/! marker). `simplat_bench` is not a timed test. |

## No-break rules (verbatim from the feed)

Severity: **blocking** — if violated, STOP and report instead of coding.

- Do NOT change tick phase order or add/remove phases.
- Do NOT change PRNG seeding API or per-subsystem stream IDs — determinism is a hard contract.
- Do NOT change snapshot layout without bumping the version + providing migration.
- Do NOT remove/rename existing event types, action IDs, or mod hook names — additive only.
- Do NOT change public mod-API signatures without bumping mod-API version + compat shim.
- Do NOT touch files outside the declared scope. If cross-cutting change is unavoidable, stop and propose a re-split.
- Do NOT modify macro-zoom ASCII output.
- Do NOT introduce per-tick heap allocation in the hot loop.
- Do NOT weaken existing tests. All green tests stay green.
- Do NOT swallow errors — every new failure path emits a clear diagnostic (file, entity id, reason).
- If the task would require touching tick-loop core or EventBus internals, that is a signal to re-split — stop and report.

### F3 additions (verbatim from the F3 feed's danger zone)

Severity: **blocking** — same rule: stop and report instead of coding.

- Do NOT change tick loop / decision / actions / event bus / snapshot / mod API. F3 is a view-only refactor.
- Do NOT modify macro ASCII output byte-for-byte (run the `grid_test` golden BEFORE and AFTER).
- Do NOT touch `src/main.cpp` argument parsing.
- The glyph atlas must be built ONCE at startup and reused across frames — no per-frame texture creation.
- Cursor-anchored transition math is easy to get wrong: write a synthetic test BEFORE the wiring.
- Extend the existing `CameraZoom` state machine additively; a breaking change to its interface means stopping and reporting instead of patching silently.
- Do NOT try to build block-built cities at Local zoom — those arrive in F5. Local renders settlement footprints from `settlement.cpp` only.

### F4 additions (from the F4 feed's danger zone and scope)

Severity: **blocking** — same rule: stop and report instead of coding.

- Do NOT change tick phase order. City detection is a sub-step (`update_city_state()`) at the start of the existing world-update frame, not a new phase.
- Do NOT change PRNG seeding API or existing stream ids. Clay uses `WorldMicro` + a fixed salt; it consumes no stateful RNG.
- Do NOT change existing action ids, event ids, block ids 1-3, macro ASCII bytes, or the glyph-atlas builder. F4 only appends: actions `0x80000003/0x80000004`, events 32-38, block `core.kiln` = id 4, continuous-zoom state.
- Do NOT fold `clay_nodes` into `state_hash()`, and fold the new agent fields only when non-zero: `render_status` prints `hash=`, so `grid_test`'s frozen macro-ASCII goldens depend on untouched runs keeping the F3 hash.
- City detection is O(dirty cells) in the normal path; the only full scans are the dirty-queue overflow rescan and the v1-v3 snapshot migration.
- Ring detection and mayor tiebreak are integer-deterministic (sorted cells, lowest id on ties); no map iteration order may leak into city ids.
- If snapshot format changes, bump the magic and migrate. v4 must load v1/v2/v3; it must never silently reinterpret old macro/agent/faction/event/mod data.

### F5 additions (from the F5 feed's danger zone and scope)

Severity: **blocking** — same rule: stop and report instead of coding.

- Do NOT touch macro movement logic: agent `x/y` pathfinding, travel timing and RNG stream identity stay exactly as in F4. F5 only adds the authoritative-cell sub-cell offset, deterministic anchoring on entry, and a pure wander that consumes no random values.
- Do NOT change macro ASCII output or `state_hash` for untouched runs. `micro_x/micro_y/micro_fx/micro_fy/position_height` are excluded from `state_hash()`; construction sites are hashed but empty unless an agent actually builds. `grid_test` goldens must stay byte-identical.
- Do NOT change existing action ids, event ids, block ids 1-4, or the SFML atlas. F5 only appends `BuildBlock=0x80000005`, `StructureCompleted=39`, and block `core.brick` = id 5.
- Construction is a sub-step inside the existing per-agent decision block; the tick phase order and the EventLog are untouched.
- The construction evaluator is gated on spare energy + bricks and must fall through to normal survival behaviour on failure; it may not starve gather/travel needs.
- Snapshot v5 must load v1-v4; it must never reinterpret old agent/event/mod state.
- If combining Part A and Part B had required a tick-phase or EventBus change, the feed says STOP and re-split; it did not.

### F6 additions (from the F6 feed's danger zone and scope)

Severity: **blocking** — same rule: stop and report instead of coding.

- Do NOT change tick phase order or EventLog. Economy, visions and dialogue are sub-steps inside the existing per-agent decision block.
- Do NOT change existing action/event/block ids or the glyph atlas. F6 only appends `Vision=40`, `FaithChanged=41`, `Dialogue=42` and reuses ASCII `?`/`!`.
- Do NOT change macro ASCII. Economy requires a kiln; periodic visions/dialogue require a city; dialogue requires an external corpus; faith/goals/dialogue are excluded from `state_hash()`. Golden worlds have none of these, so they never enter F6 branches or emit F6 events.
- Economy must not starve survival: gated on energy>=55, `fire_timer==0`, and normal AI is suppressed only while a brick is firing.
- All new triggers use deterministic `mix64` (seed/id/tick/salt); no `rand()`, no extra `a.rng` draws.
- The patroll loader must no-op gracefully on a missing/empty corpus; malformed files are skipped with `data_errors()`.
- Faith/goal/dialogue state stays compact (uint8/uint32) and is persisted in v6; snapshot v5 loads via migration.

### F7 additions (from the F7 feed's danger zone and scope)

Severity: **blocking** — same rule: stop and report instead of coding.

- Do NOT change tick phase order, EventLog internals or the per-agent decision
  ordering. The visual advance is one helper call inside the existing per-agent
  block; the kiln bootstrap is a sub-step of the existing `economy_step`.
- Do NOT change logical integer movement, pathfinding or travel timing. Only the
  drawn position interpolates: `move_progress += visual_move_speed` (no `rand()`,
  no `a.rng` draws), and the integer cell still changes on the tick it always
  did.
- The kiln AI **must** stay gated on `!cities.empty()` (and `!has_kiln_`). Golden
  runs have no city, so they short-circuit before any stone logic and their
  macro ASCII stays byte-identical.
- Do NOT make the visual fields part of `state_hash()`, and fold `stone` only when
  non-zero (same rule as clay/brick). `stone_nodes` stay out of the hash.
- Existing action/event/block ids are append-only: `GatherStone = 0x80000006`,
  `StoneGathered = 43`, blueprint `core.kiln` (id 1). No existing id moved.
- `GatherStone` uses the existing tier-1 tool gate; the kiln block itself keeps
  its F4 tier-1 requirement.
- The hot AI path must not grow a diagnostic string per tick: bootstrap
  rejections are silent unless a diagnostic sink is provided.
- Snapshot v7 must load v1-v6; a v6 agent's trail defaults to the authoritative
  cell with `move_progress = 1` and `stone = 0`.

### Verify before done (from the feed)

- full test suite green
- determinism test: same seed twice => byte-identical chronicle + snapshot
- perf benchmark before/after reported
- allocation sanity: no per-tick heap churn in hot loop
- diff summary listing every touched file + why

## Snapshot format version + migration notes

- **Current writer: `SIMPLAT22` (format v8).**
- **Legacy readers: `SIMPLAT15`..`SIMPLAT21` (v1-v7), migrated automatically.**
- All versions share header token order; v2+ append `grid.micro_count()` as the
  final header field. After the terrain row: v1 has no micro section (regenerated),
  v2 stores 4 hex digits per micro, v3+ stores `base_height` (6 digits) plus
  `BLOCKS`; v4+ adds `CLAY`, `CITIES`, `SUBURBS`, `CANDIDATES`, `DIRTY`; v5 adds
  `SITES` (construction sites + built flags). **v6 adds no section**: the new
  faith/goal/dialogue state lives in each agent record. **v7 adds no section
  either**: stone and the visual trail are per-agent tokens, and stone outcrops
  are derived data regenerated on load. **v8 adds one header token** (the mod
  intent flag, `0`/`1`, exactly two bytes) and an explicit `MODS <n>` section
  (validated against the header count) containing one `name` line plus
  `save_state` per mod. The section is written only when mods are attached, so a
  mod-less snapshot grows by exactly the two-byte token; no agent/per-cell token
  changed in v8.
- Agent records: v3 appends `micro_x micro_y position_height`; v4 appends
  `clay brick fire_timer`; v5 appends `micro_fx micro_fy` (9-digit float text);
  v6 appends `faith faith_devotion faith_doubt short_goal goal_target
  dialogue_partner dialogue_cooldown` (unsigned ints, validated on load);
  v7 appends `visual_micro_x visual_micro_y move_progress stone` (9-digit floats
  plus an unsigned material, all validated: finite, progress in [0,1],
  stone <= `stone_inventory_cap`).
- **v1 -> v7**: synthesize the micro layer; default later fields.
- **v2 -> v7**: rebuild `base_height`; stacks empty.
- **v3 -> v7**: keep micros/blocks/agents; clay regenerated; city/suburb rebuilt;
  materials 0; no sites.
- **v4 -> v7**: keep clay/cities/suburbs/dirty/agents; sub-cell offsets 0.5.
- **v5 -> v7**: keep construction sites/snapshots; faith = 255 (non-believer),
  devotion/doubt 0, goal None, no dialogue partner/cooldown.
- **v6 -> v7**: keep everything; visual position = authoritative cell +
  `micro_fx/fy`, `move_progress = 1`, `stone = 0`; the leg origin is re-based to
  the loaded visual (rendering-only, the trail keeps gliding); stone outcrops are
  regenerated from terrain. `tests/data/snapshot_v6.txt` is the frozen SIMPLAT20
  fixture for this path.
- **v7 -> v8**: keep everything; the intent flag defaults to 0 and there is no
  `MODS` section, so a v7 stream is the v8 layout minus the two-byte header token.
  `grid_test` synthesises that layout from a mod-free v8 save and asserts the
  state hash survives the downgrade.
- Migration never reinterprets macro/agent/faction/event/mod state.
- `state_hash()` still excludes the micro layer, clay nodes and stone outcrops; it
  also **excludes** `faith/faith_devotion/faith_doubt/short_goal/goal_target/
  dialogue_partner/dialogue_cooldown` and the F7 visual trail
  (`visual_micro_x/visual_micro_y/visual_from_x/visual_from_y/move_progress`) so
  F3-F6 golden hashes stay identical; `stone` is folded only when non-zero.
  Determinism for those fields is enforced by snapshot tests and explicit field
  comparisons instead. The v8 intent flag and the `MODS` section layout are not
  hashed (mod state was already folded per mod); `AgentView`/`ActionIntent` are
  ephemeral and never stored in an agent record.
- Block/tool/blueprint/faith registries are derived from built-ins + loaded mods,
  not stored in the snapshot. `core.kiln` is block id 4, `core.brick` id 5; mod
  block ids keep shifting by one per feed (in-tree mods register no blocks).
- Patroll fragments are external data (`data/patroll/generated`), not persisted;
  regenerated/loaded on start. Missing/empty is a silent no-op.

## Registered mod hooks (mod API version 1)

`Mod` virtuals (all additive; none removed or renamed):
`name()`, `on_register(ModRegistrar&)`, `on_attach(World&, uint32_t id)`,
`on_birth(World&, child, parent_a, parent_b)`, `on_death(World&, agent)`,
`on_tick(World&, uint64_t tick)` (pure virtual), `known_resource(...)`,
`inspect_agent(const World&, agent, std::ostream&)`, `state_hash()`,
`save_state(std::ostream&)`, `load_state(std::istream&)`.

`ModRegistrar` methods: `add_component(namespaced_id)`,
`add_action(namespaced_id, ActionCallback)`, (F2)
`register_block_type(namespaced_id, hardness, required_tool_tier, material_tag)`,
`register_tool(namespaced_id, tier, min_quality)`, and (F4)
`add_policy(namespaced_id, PolicyCallback)`. `PolicyCallback` is
`bool(World&, string_view policy, uint32_t context, uint32_t& choice)`: the
engine pre-seeds `choice` with its deterministic answer and the first enabled
policy returning true wins. Only `"mayor_selection"` is invoked today (context =
`CityId`, choice = agent id); unknown names are rejected with a named diagnostic
in `mod_errors_`. Mods are isolated as everywhere else: a policy exception
disables that mod and records `ModError`.

Native entry points: `sim_create_mod_v1`, `sim_destroy_mod_v1`.
Manifest keys: `id`, `version`, `api_version`, `library` (or `factory`),
`dependencies`, `load_priority`, optional `description`.

F8 additive (API stays 1, all virtuals have default implementations):
`Mod::supplies_intents()` and
`Mod::on_agent_tick(World&, uint32_t agent, const AgentView&, ActionIntent&)`.
`AgentView` is a plain-value snapshot (id, region/city/destination, tick, macro
position, energy, clay/brick/stone, food/ore/timber/herbs, faith/devotion/doubt,
short goal, tool tier); `ActionIntent{action,target,argument}` uses `~0u` as
"none". Engine entry points: `World::enable_mod_intents(bool)`,
`World::fill_agent_view`, `World::dispatch_intent` (same validation as a CLI
`action`; ids `>= 0x80000000` outside the builtin range are rejected instead of
falling through to `climb`), and
`World::events_since(since_tick, Event* out, capacity)` (binary search + copy, no
allocation). The per-agent loop runs only when intents were enabled before
attach (CLI `--neat`) and a mod reports `supplies_intents()`; otherwise it is a
single false branch with no RNG draw and no allocation. `ModLoader::skip_id`
keeps opt-in mods such as `sim.neat_brain` out of the default load order, which
is what preserves the F7 status hash/ASCII.

## Current milestone / completed task ids

- **Current milestone: 11 - Mod-supplied decisions and learning agents (closed by
  F8).**
- **Completed: F8** (opt-in mod intent channel: `AgentView`/`ActionIntent`,
  `supplies_intents`/`on_agent_tick`, `fill_agent_view`/`dispatch_intent`/
  `events_since`, gated per-agent loop; `mods/neat_brain` deterministic NEAT
  brain enabled by `--neat` (genomes, speciation, crossover/mutation, event
  rewards, evolution every 360 ticks, persisted state); snapshot v8
  (`SIMPLAT22`) with a two-byte intent header token and an explicit `MODS`
  section, all v1-v7 streams still load; 5/5 ctest green). Mod-free macro ASCII
  is byte-identical to F7.
- **Completed: F7** (rendering-only visual interpolation: `visual_micro_x/y` +
  leg origin + `move_progress` advanced at a fixed speed, LOCAL agents drawn from
  the trail, `sync_agent_visual` for hand-placed agents; autonomous kiln bootstrap
  from mountain stone outcrops — `StoneNode` generation, `GatherStone`
  (`0x80000006`), `StoneGathered=43`, `core.kiln` blueprint (1x1x1, stone-fed),
  material-aware affordability and continuation, `!cities.empty()`-gated AI in
  `economy_step`; snapshot v7 (`SIMPLAT21`) with a frozen v6 fixture and v1-v6
  migration; tests, README/STATE). Macro ASCII is byte-identical to F6.
- **Completed: F6** (autonomous clay->kiln->brick->hut economy with macro seeking
  and diagnostics; FaithState + 3-faith registry, inheritance, deterministic
  visions referencing real state, devotion/doubt and conversion; patroll JSON
  schema + dependency-free loader + dialogue partner/condition/slot/effect
  engine with relationship/belief/goal/action effects; ?/! markers and
  chronicle/story text; snapshot v6 with v5 migration and a frozen v5 fixture;
  tests and README/STATE). Macro ASCII is byte-identical to F5.
- **Completed: F5** (deterministic continuous sub-cell position + idle wander,
  random micro cell/offset on init/spawn/macro entry, LOCAL agents drawn as
  fractional glyph quads; blueprint registry with built-in `core.hut`,
  `ChooseConstructionSite` utility gate wired into the agent loop, `BuildBlock`
  with micro-walk/climb/place/brick-consumption, `StructureCompleted`; snapshot
  v5 with v4 migration and a frozen v4 fixture; extended tests; README/STATE).
  Macro ASCII is byte-identical to F4.
- **Completed: F4** (wheel-driven continuous `pixels_per_meter` zoom with 10%
  hysteresis level switching and `Ctrl`+plus/minus snap; incremental dirty-cell
  ring detection -> `CityFormed` once, `CityId`, ring+interior cells, macro
  territory mask, population; persistent suburbs with hysteresis; deterministic
  mayor with `mayor_selection` mod policy; deterministic river-bank clay nodes,
  `GatherClay`, `core.kiln`, `FireBrick` with an 8-tick timer; snapshot v4 with
  v1/v2/v3 migration and a frozen v3 fixture; tests and README/STATE updated).
  Macro ASCII is byte-identical to F3.
- **Completed: F3** (SFML glyph-atlas renderer replacing the coloured quads;
  three discrete zoom levels `OVERVIEW`/`REGION`/`LOCAL` with cursor-anchored
  transitions; footer HUD with the `zoom: N/3` indicator; settlement footprints
  at all three levels (marker at Overview, full footprint at Region, 10x10 metre
  blocks at Local); agents as `@` glyphs at all levels; block-stack indicators and
  count digits at Local; shared glyph palette with byte-identical ASCII output;
  vendored + embedded DejaVu Sans Mono font; allocation-free batched frame path;
  extended `tests/view_test.cpp`; README/STATE updated). No gameplay file changed.
- **Completed: F2** (SFML `Ctrl`+plus/minus/scroll zoom, batched micro quad
  renderer with elevation shading and block overlay, `MicroCell` heights + 4-slot
  stacks, deterministic city-biased heightmap, PlaceBlock/RemoveBlock/Climb with
  reach + tool-tier gates, `register_block_type`/`register_tool`, snapshot v3 with
  v1/v2 migration, ASCII stack overlay + height column, tests, README).
- **Completed: F1** (hierarchical macro/micro grid, flat storage, ZoomLevel
  dispatch, RNG stream split, snapshot v2 + v1 migration).
- Previously completed (README): milestones 1-4 (core/CLI, mod SDK,
  inspector/map, bounded memory).

## Verified numbers (F8)

- **CLI byte-identity**: macro ASCII SHA-256 after F8 is identical to the F7
  baseline for seeds 1/42/12345 (`NO_COLOR=1 ./build/simplat <seed> 300 --batch 200`,
  128x48): `e2a9db46…`, `f6707590…`, `36be1aa1…`. `sim.neat_brain` is kept out of
  the default load order by `ModLoader::skip_id`, so the rendered status hash line
  (which folds mod names/state) is unchanged.
- **--neat determinism**: seed 7 / 300 agents / 200 ticks twice →
  `1054df6f85522508c24ff9c376e549fbb4c2a768366c8dc0520f5e081787f83f` both times;
  two 300-agent 200-tick `--neat` snapshots are byte-identical (**5,394,989 B**),
  both `SIMPLAT22`, with a `MODS 3` section and a clean reload.
- **Snapshot**: 0-agent 128x48 no-mod bench snapshot **3,708,289 B** (F7
  3,708,287, exactly +2: the intent header token). A mod-less v8 snapshot has no
  MODS section. Save/load ~40/70 ms.
- **Tests**: `ctest` 5/5 green (smoke ~2.1 s, now also loads the third mod; grid
  ~0.7 s including the v7-layout downgrade; blocks ~0.6 s including the mod-free
  golden; neat ~0.5 s; view ~1.2 s). New coverage: genome
  determinism/mutation/crossover, speciation, forward-pass bounds, intent gates
  and dispatch, 0 allocations for the per-agent hook and dispatch loops, v8
  mod-state round-trip and mod-name mismatch rejection, the F8 mod-free macro
  golden, and v7-layout migration.
- **Tick cost** (noisy host): `bench` empty 0.000078 ms (F7 0.000107), 1000
  agents 0.2148-0.2385 ms (F7 0.2088) — within run-to-run noise; the added
  per-agent work is one branch when no intent mod is loaded.
- **Memory / IDs**: no `Agent` field was added (`sizeof(Agent)` stays 208 B);
  `AgentView`/`ActionIntent` are stack PODs. Builtin ids unchanged
  (`0x80000000`-`0x80000006`); `~0u` is the empty-intent sentinel.
  `mods/neat_brain` uses load_priority 300, so the `--neat` order is
  bounded_memory(100) → settlement_watcher(200) → neat_brain(300).
- **Allocation**: the inert intent path is 0 allocations over 128 ticks; the
  enabled per-agent hook (256 calls) and `dispatch_intent` (64 calls) are 0
  allocations. Failed intents still write the engine's existing
  `last_action_error_` diagnostic string (pre-F8 behaviour).

## Verified numbers (F2)

- Macro ASCII byte-identical to the F1 binary for seeds 1, 42, 12345
  (`--batch 200`, `NO_COLOR=1`); F1 golden FNV still asserted in `grid_test`.
- Tick time (median of 7, interleaved baseline/F2): 0 agents **0.000041 ms both**;
  1000 agents **0.1899 -> 0.1918 ms (+1%)**. Tick phase code untouched.
- Init 128x48: ~3.5 ms (F1) -> ~8.8 ms (F2 heightmap + 4x micro memory).
- Micro memory: `sizeof(MicroCell)=8`, default world 614,400 micros =
  **4,915,200 bytes (4.69 MiB)**; `sizeof(MacroCell)=802`, `sizeof(Agent)=152`.
- Snapshot size: 0-agent default 2.48 MB (F1) -> **3.71 MB (F2)**; 300-agent
  tick-200 0.95 MB (F1) -> **4.65 MB (F2)**. Save/load ~35/66 ms (default).
- Allocation: `blocks_test` asserts **0 heap allocations** for a successful
  `place_block`; `bench` still reports 0 allocations over 2000 empty ticks.

## Verified numbers (F7)

- **CLI byte-identity**: macro ASCII SHA-256 after F7 is identical to the F6
  baseline for seeds 1/42/12345 (`NO_COLOR=1 ./build/simplat <seed> 300 --batch 200`,
  128x48): `e2a9db46…`, `f6707590…`, `36be1aa1…`; with colour enabled
  `b4924e22…`, `1dd6bbbd…`, `8b530424…`. `grid_test` goldens pass. The kiln AI is
  gated on `!cities.empty()`, and the trail is excluded from `state_hash()`, so
  untouched runs are byte-identical.
- **Tests**: `ctest` 4/4 green (smoke ~1.1 s, grid ~0.3 s incl. the v6 fixture
  migration, blocks ~0.7 s incl. F7, view ~0.7 s). New coverage: trail
  lag/between/snap invariants while a hut is built; autonomous kiln bootstrap
  (stone -> kiln -> clay -> brick -> hut) in **70 ticks** in the deterministic test
  world (seed 20, 32x24, one tooled agent); `GatherStone` tier/reach/event;
  `core.kiln` blueprint shape; v7 round-trip of stone + trail; v6 fixture
  migration versus a fresh replay.
- **Interpolation contract**: `visual_move_speed = 1/3` (three-tick leg, two
  intermediate frames). The integer cell changes on the same tick as before; the
  drawn position lerps from the leg origin to the authoritative cell and snaps
  exactly when `move_progress` reaches 1. Wander pauses during a leg (no extra RNG
  draws). Macro travel restarts a leg every tick, so a continuously travelling
  agent trails by at most ~2 macro tiles (a 22.5 m bound is asserted in
  `blocks_test`).
- **Determinism**: two same-seed 300-agent worlds stepped 200 ticks produce
  byte-identical `SIMPLAT21` snapshots (4,652,871 B) with identical visual fields,
  stone and `state_hash`.
- **Snapshot**: 0-agent default 128x48 unchanged at **3,708,287 B** (no agents, no
  tokens); 300-agent seed-42 tick-200 (305 slots) **4,652,871 B**, of which
  **10,905 B** are the four new tokens (~35.8 B/agent); v6-equivalent bytes
  4,641,966 B. Save/load ~36/56 ms.
- **Memory**: `sizeof(Agent)` 184 -> **208 B** (+24: five floats + stone +
  padding); `sizeof(StoneNode)=4`; `Blueprint`/`BlueprintCell`/`ConstructionSite`
  unchanged.
- **Tick cost** (noisy host): empty **0.000107 ms** (F6 baseline captured this
  session: 0.000204); 1000 agents **0.208833 ms** (baseline 0.205582) — within
  run-to-run noise. The new per-tick work is one branch plus a few float ops per
  agent.
- **Allocation**: `blocks_test` still asserts 0 allocations for `place_block` and
  for 200 steady-state city ticks (with the agent permanently ineligible for the
  bootstrap, so the window covers city maintenance plus the rejected AI path);
  `view_test` still reports 0 allocations over 8 frames at all three levels. Site
  creation remains the documented one-off allocation.
- **View**: LOCAL draws `@` from `visual_micro_x/y`; `view_test` proves a trailing
  offset, an intermediate position and the `?`/`!` marker all change the raster
  and the atlas is untouched. Frame cost ~179/418/72 us (overview/region/local) —
  same order as F6.
- **IDs / constants**: `GatherStone = 0x80000006`, `StoneGathered = 43`, blueprint
  `core.kiln` id 1 priority 40; `stone_required_tool_tier = 1`,
  `stone_inventory_cap = 999`, `stone_node_limit = 1024`,
  `visual_move_speed = 1/3`. No existing action/event/block id changed.

## Verified numbers (F6)

- **CLI byte-identity**: macro ASCII SHA-256 after F6 is identical to the F5
  baseline for seeds 1/42/12345 (`--batch 200`, 128x48, 300 agents), with and
  without colour; `grid_test` goldens pass. F6 state is either excluded from
  `state_hash` (faith/goals/dialogue) or gated behind a kiln/city/corpus that
  the golden worlds do not have.
- **Tests**: `ctest` 4/4 green. New coverage: zero-action autonomous economy
  (city + kiln + clay + tool setup; `world.step` only) reaches one
  `StructureCompleted` with 4 `core.brick` blocks in **59 ticks** in the
  deterministic test world; cross-macro kiln seeking; birth faith inheritance;
  non-believer vision conversion + devout vision; patroll dialogue effects and
  slot text; empty/malformed corpus handling; v6 faith/goal/dialogue round-trip;
  v5 fixture migration; LOCAL ? marker rendering.
- **Determinism**: two same-seed worlds produce identical sub-cell positions,
  wander, faith, visions, dialogue and snapshots; a v6 save mid-state reloads
  with identical faith/goals/dialogue and replays to the same hashes; v5
  migration matches a fresh replay (new fields excluded from the hash and
  compared explicitly).
- **Tick cost** (noisy host): empty **0.000051-0.000070 ms**; 1000 agents
  **0.195-0.204 ms** (F5 measured 0.207-0.232 in quiet runs). Golden runs take
  only a `cities.empty()` short-circuit, a `has_kiln_` bool and an
  `dialogue_fragments_.empty()` check per agent; `sizeof(Agent)` grew
  **168 -> 184 B** (faith/goal/dialogue fields).
- **Snapshot**: 0-agent unchanged at **3,708,287 B** (no new section); 300-agent
  tick-200 **4,663,410 B** (F5 4,655,876 B; +7,534 B from the seven new agent
  tokens). Save/load ~35-47/50-60 ms.
- **Memory**: `sizeof(Faith)=88`, `sizeof(DialogueFragment)=96`; faith registry
  is 3 small entries; patroll fragments are only allocated when a corpus exists.
- **IDs / constants**: `Vision=40`, `FaithChanged=41`, `Dialogue=42`; faith object
  kinds Abstract/Bush/Person/Place; `vision_period=2048`,
  `conversion_doubt_threshold=50`, `dialogue_period=512`,
  `dialogue_cooldown_ticks=64`, `economy_min_energy=55`,
  `economy_target_bricks=8`. No action or block ids changed.
- **Allocation**: steady-state tick/frame paths still 0 allocations; economy
  scans, vision and dialogue event emission allocate nothing. Only corpus load,
  first site creation and vertex growth allocate (once).
- **Rendering**: recent Vision/Dialogue events draw `?`/`!` markers at macro
  levels and above the continuous LOCAL agent glyph (ASCII slots already in the
  atlas); `simplat_view_test` proves the LOCAL raster changes and the atlas is
  untouched.

## Verified numbers (F5)

- **CLI byte-identity**: macro ASCII SHA-256 after F5 is identical to the F4
  baseline for seeds 1/42/12345 (`--batch 200`, 128x48, 300 agents), with and
  without colour; `grid_test` goldens pass. This proves the sub-cell position,
  wander and the construction guard add nothing to untouched runs (no RNG draws,
  no hash terms, no ASCII changes).
- **Tests**: `ctest` 4/4 green — smoke, grid (v3+v4 fixture migration), blocks
  (existing + sub-cell/wander determinism, end-to-end gather->fire->autonomous
  hut, v5 mid-build round-trip), view (continuous LOCAL agent pixels). The hut
  test completes all 4 cells in ~6 ticks after the site is created and asserts
  `StructureCompleted` once, 4 `core.brick` blocks, a `Climbed` event and the
  brick decrement.
- **Determinism**: same seed/actions -> byte-identical snapshots and equal
  `state_hash`/`grid_hash`; a v5 save mid-build reloads with the exact float
  offsets and built flags, then both worlds complete the hut to the same hash.
  Random initial sub-cell positions and wander are identical across two worlds.
- **Tick cost** (very load-sensitive host): empty **0.000056-0.000088 ms**
  (F4 0.000049-0.000072); 1000 agents **0.207-0.232 ms** in quiet runs, but the
  same binary measured 0.23-0.70 ms under host load, so treat it as "within
  noise of F4's 0.193-0.245 ms". The structural cost is `sizeof(Agent)`
  **160 -> 168 B** (+5%); wander reuses the tick's existing `roll` (zero extra
  hashes/RNG) and the construction guard is a `brick>0` branch.
- **Snapshot**: 0-agent 128x48 **3,708,287 B** (v4 3,708,279 B; +8 B for the
  empty `SITES` tag) plus two float tokens per agent (300-agent tick-200 4,655,876 B,
  +7,196 B over F4). Save/load ~35/50-72 ms.
- **Memory**: `sizeof(Agent)=168`, `sizeof(Blueprint)=64`,
  `sizeof(BlueprintCell)=4`, `sizeof(ConstructionSite)=56`.
- **Construction contract**: `core.hut` priority 50, 4 `core.brick` cells
  (2x1 footprint, 2 high); `core.brick` block id 5 (hardness 2, tier 0);
  `BuildBlock=0x80000005`; `StructureCompleted=39`;
  `construction_min_bricks=4`, `construction_min_energy=55`,
  `construction_max_sites=64`. A site is created deterministically in the
  builder's macro inside the city ring; building walks 1 m per action, climbs
  onto the lower layer when the target is out of reach, and consumes exactly one
  brick per placed block.
- **Allocation**: steady-state tick/frame paths still 0 allocations; the only
  new allocating paths are first site creation (one `built` vector) and the
  once-per-growth vertex resize when the visible LOCAL agent count rises.
- **View**: LOCAL agents are direct quads at `(macro*10 + micro + micro_fx/fy)`
  in pixels; `view_test` proves changing the offset changes the rendered image
  and that the steady-state frame path still allocates nothing.

## Verified numbers (F4)

- **CLI byte-identity re-proved**: macro ASCII SHA-256 after F4 is identical to
  the captured pre-F4 F3 binary for seeds 1/42/12345 (`--batch 200`, 128x48,
  300 agents) both with `NO_COLOR=1` and with colour enabled
  (`e2a9db46…`, `f6707590…`, `36be1aa1…` / `b4924e22…`, `1dd6bbbd…`,
  `8b530424…`). `grid_test`'s frozen FNV goldens still pass. This works because
  the state_hash additions are no-ops for untouched runs: cities/suburbs/
  candidates/dirty are empty, new agent fields fold only when non-zero, and
  clay nodes are deliberately not hashed.
- **Tests**: `ctest` 4/4 green — smoke 1.4 s, grid 0.56 s (incl. v3 fixture
  migration), blocks 0.47 s (incl. city/suburb/mayor/clay/brick/v4), view 0.53 s
  (offscreen GL available here; continuous zoom math runs headlessly).
- **Determinism**: same seed + actions -> byte-identical snapshots (`blocks_test`),
  equal `grid_hash`/`state_hash`; a saved v4 world (city, pending dirty cell,
  clay, firing timer) reloads and replays the next 8 ticks to the same hash; the
  v3 fixture migrates to the same hash/micros/clay as a fresh replay.
- **Tick cost** (same host, single runs; very load-sensitive):
  empty 0.000060 ms (F3 capture) -> **0.000049-0.000070 ms**; 1000 agents
  0.2456 ms (F3 capture) -> **0.1945-0.1951 ms**. No measurable regression; the
  per-tick city path is a dirty-queue empty check plus an O(cities) mayor check,
  and the 8-tick sweep is confined to city/suburb/candidate maintenance.
- **Init**: 128x48 ~8.6-9.0 ms with 1000 agents, ~11.9-13.3 ms with 0 agents
  (clay generation + the two micro-sized bitmaps and scan scratch).
- **Snapshot**: 0-agent 128x48 **3,708,279 B** (F3 3,707,729 B; +550 B from the
  five tagged v4 sections and 51 clay nodes for seed 42). 300-agent tick-200
  **4,648,680 B** (~4.43 MiB). Save/load ~35/50-58 ms (default world).
- **Memory**: `sizeof(MicroCell)=8`, `sizeof(MacroCell)=802`,
  `sizeof(Agent)=152 -> 160` (+clay/brick/fire_timer), `sizeof(City)=88`,
  `sizeof(Suburb)=56`, `sizeof(ClayNode)=8`. City/dirty bitmaps are 1 bit per
  micro cell (77 KiB each at the default 614,400 micros, 16 MiB at the 128 Mi
  cap); the flood-fill scratch is a fixed 64 KiB.
- **City limits**: `city_scan_max_cells=4096`, `city_bbox_max_cells=65536`,
  `city_max_cities=64`, `city_max_suburbs=64`, `city_max_candidates=64`,
  `city_dirty_capacity=4096`; `city_abandon_ticks=96`, `suburb_persist_ticks=96`,
  `suburb_abandon_ticks=96`, `city_maintenance_interval=8`, `suburb_min_blocks=4`.
- **Clay chain**: `clay_required_tool_tier=1`, `clay_per_brick=2`,
  `brick_fire_ticks=8`, `clay_node_limit=1024`; default seed 42/128x48 spawns
  **51** nodes. Deposits persist and deplete in the snapshot; both actions emit
  explicit diagnostics on every rejected precondition.
- **Allocation**: successful `place_block` still performs 0 heap allocations
  (`blocks_test`), the steady-state city maintenance over 200 ticks performs 0,
  and the steady-state SFML frame path is still 0 at all three levels. The only
  allocating paths are city/suburb/candidate formation (placement-driven, capped)
  and first-use scan-scratch growth.
- **Frame cost** (1280x720 offscreen, one run this session): OVERVIEW 197.8 us,
  REGION 418.8 us, LOCAL 65.9 us — same order as F3's 162/266/58 us; the numbers
  are load-sensitive and REGION also pays for the unchanged settlement/footprint
  rescans. LOCAL adds one sparse clay-node loop per frame.

## Verified numbers (F3)

- **CLI byte-identity re-proved after the palette refactor**: macro ASCII
  identical to the pre-F3 binary for seeds 1/42/12345 (`NO_COLOR=1`, `--batch 200`),
  for `--size 64x32`, **and with colours enabled** (`env -u NO_COLOR`); `grid_test`
  goldens pass unchanged.
- **Renderer allocation**: `simplat_view_test` counts `operator new` calls with a
  global override — **0 allocations over 8 steady-state frames at each of the
  three levels** (frame geometry build + footer formatting; REGION includes the
  road/settlement scans). The vertex array and the per-cell scratch grid grow only
  when the zoom level or the window size changes.
- **Frame cost** (1280x720 offscreen, geometry build + draw submission, no GPU
  sync, no readback): best of 5 runs OVERVIEW **162 us** (2048 cells), REGION
  **266 us** (1590 cells), LOCAL **58 us** (700 cells). The number is very
  load-sensitive (loaded runs measured up to 3-4x that on this host), so treat it
  as an order of magnitude, not a benchmark; REGION is the most expensive because
  it rescans settlements, roads and per-macro block stacks every frame. Per frame
  the cells need 2 quads (background + glyph) plus an optional construction pip,
  all in one `sf::VertexArray` and one texture.
- **Levels are provably distinct**: the test rasterises all three levels over the
  same world point and asserts distinct frame hashes, non-empty frames (>50% of
  pixels painted, actually ~89-99%), deterministic re-render at every level, and
  distinct glyph sizes (20 px / 24 px / 36 px on a 1280x720 window).
- **Cursor anchoring**: every step re-quantises onto the target level's glyph
  lattice, so a single step preserves the world point under the cursor within
  half a target glyph cell — measured 3.3 m for OVERVIEW->REGION and 0.5 m for
  REGION->LOCAL at the test cursor; `view_test` asserts <=5 m and <=1 m. A
  three-step round trip stays within 15 m (1.5 macro cells) at the cursor. Near a
  world edge the anchor is intentionally *not* preserved: `place_view_origin`
  clamps the window inside the world (fuzzed over 200k random windows, always
  inside the world and on the lattice).
- **Atlas**: one 768x768 texture (16x16 cells of 48 px) built at startup from the
  embedded font; `view_test` asserts the vendored font covers every requested
  glyph (◆ ◇ █ · and the 95 printable ASCII glyphs), so no glyph is silently
  missing.
- **Tick loop unchanged**: `simplat_bench` reports per_tick 0.000043 ms (0 agents,
  median of 3) and 0.184-0.187 ms (1000 agents), i.e. the F2 numbers within
  run-to-run noise. `src/engine.cpp`, `include/sim/engine.hpp`,
  `src/main.cpp`, `src/settlement.cpp` and the mod API have F2 modification
  timestamps, not F3 ones.
- **Scope**: `find -newermt` since the F3 session start lists only
  `CMakeLists.txt`, `cmake/embed_font.cmake`, `include/sim/embedded_font.hpp`,
  `include/sim/render.hpp`, `include/sim/settlement.hpp`, `include/sim/view.hpp`,
  `src/render.cpp`, `src/view.cpp`, `tests/view_test.cpp`, `assets/fonts/*`,
  plus the README/STATE edits.

## Manual SFML verification (interactive window)

The automated `simplat_view_test` rasterises the production `ViewFrame` at all
three levels into an offscreen `sf::RenderTexture` (works in this environment)
and asserts each frame is non-empty, deterministic and distinct, that agents,
settlement footprints and block stacks resolve to the expected glyphs, and that
a steady-state frame allocates nothing. It also unit-tests the continuous zoom
state machine (thresholds, 10% hysteresis, cascading, clamping, discrete snap),
the continuous layout math, and cursor anchoring across a level switch. The full
window is not scriptable here, so verify manually:

1. `cmake --build build -j8 && ./build/simplat 42 300`
   (starts cleanly: no font/atlas diagnostic, i.e. the embedded font loaded and
   every glyph rasterised).
2. **Continuous wheel zoom**: scroll the plain wheel up/down. The map must scale
   smoothly in small steps (no discrete jump). The level changes automatically
   at 2.2 px/m (OVERVIEW -> REGION) and 4.6 px/m (REGION -> LOCAL); the console
   prints one `view: <LEVEL> ... <ppm> px/m ...` line per level change, not per
   notch. Scrolling a notch back must not immediately flip the level (10%
   hysteresis), and resting on a threshold must not oscillate.
3. `Ctrl`+`+` / `Ctrl`+`-`: exactly one level per press, snapping the scale to
   that level's default (the console prints the new `px/m`). At OVERVIEW/LOCAL
   the step is refused with an "already at LEVEL" line. `Ctrl`+wheel keeps the
   old discrete step.
4. Hover a settlement (`◆` at OVERVIEW) and wheel in: the metres under the
   cursor stay under the cursor through the level switch (the anchored micro
   coordinates printed on a level change match the hovered point), even though
   the glyph granularity changes from 10 m to 1 m.
5. LOCAL shows one glyph per metre, settlement footprint blocks, block stacks,
   and a `c` marker on river-bank clay deposits (seed 42/128x48 has 51). Agents
   are drawn at continuous sub-cell pixels: agents sharing a macro cell appear at
   different offsets instead of stacked on the cell centre, and the sprite drifts
   subtly while idle. F7: a moving agent glides — the drawn position advances a
   third of the remaining leg per tick and snaps exactly onto the cell when the
   leg completes, so consecutive frames show intermediate pixels instead of a
   teleport (a continuously travelling agent trails its logical cell by up to ~2
   macro tiles; that lag is the documented trade-off). Scrolling far in can reach
   48 px/m glyphs; at the REGION->LOCAL crossing the 1 m glyphs are intentionally
   tiny (~4.6 px) and grow from there.
6. Footer HUD stays `LEVEL: <level>  macro(mx,my)  micro(sx,sy)  zoom: N/3`
   (micro coordinates suppressed at OVERVIEW) plus the hovered-cell readout and
   the `wheel zoom  Ctrl+plus/minus levels` hint. A recent vision or dialogue
   draws a short-lived `?`/`!` above the agent's head at LOCAL and on the macro
   glyph at OVERVIEW/REGION.
7. `Tab` jumps to the next settlement at the current continuous scale, `Home`
   recentres, `Space` pauses, `N` steps one tick, `Q`/`Escape` closes.
8. City/suburb/mayor/clay/brick mechanics, the F6 zero-action economy loop, the
   F7 kiln bootstrap, the visual trail invariants, faith inheritance/visions and
   patroll dialogue are covered end-to-end by `simplat_blocks_test`; v2-v6
   migrations by `simplat_grid_test`. The bootstrap itself is a test scenario
   (ring on a mountain macro + a tier-1 tool + food), because the CLI cannot hand
   out a tool: with a city and no kiln the agent gathers stone, builds the kiln,
   then gathers clay, fires bricks and builds the hut with no action calls. Stone
   gathering is also reachable from the CLI once an agent holds a tool:
   `action 2147483654 <actor> <target>` (`0x80000006`). Dialogue can be tried by
   writing a JSON fragment to `data/patroll/generated/` and running a city world;
   the chronicle filters are `log 20 dialogue`, `log 20 faith` and
   `log 20 economy` (clay/brick/stone), and `inspect <id>` shows
   faith/goal/dialogue plus `stone=`.

## Known TODO / deferred items

- F7 closes the kiln-less gap: with a city and a tier-1 tool, agents gather
  stone and build the first kiln themselves. Limits that remain deliberate: stone
  outcrops are permanent/inexhaustible and derived (not persisted, not hashed); a
  world with no mountain terrain cannot bootstrap a kiln; and site construction
  stays same-macro, so the bootstrap walks the builder back into the city macro
  before creating the 1x1 kiln site (the seeker itself travels across regions).
- The visual trail is rendering-only by design: the integer cell stays
  authoritative, a continuously travelling agent can be drawn up to ~2 macro
  tiles behind its logical position, and any code that repositions an agent
  outside the engine (mods, tests) must call `World::sync_agent_visual()` or the
  LOCAL view keeps drawing the old spot until the next tick.
- No GUI keybinding for placement/removal/climbing yet (rendering + actions are
  ready; input binding was out of the F2 scope and F3 was view-only).
- The ASCII macro map truncates a tier-3 footprint at its historical 128-cell
  buffer, so the CLI map draws the city's walls and streets but not its hall and
  houses. That is frozen by the `grid_test` golden hash and must not change
  silently; the SFML view uses `settlement_max_cells` (256) and draws the whole
  footprint. Fixing the CLI path would need a golden re-freeze in a later feed.
- `ViewZoomLevel` lives in `view.hpp` instead of reusing `render.hpp`'s
  `ZoomLevel`, because the CLI enum is the frozen Macro/Micro contract. If a
  later feed needs one shared enum, that is a render.hpp API change.
- LOCAL shows the block-stack count digit only when the glyph cell is >= 10 px
  (the shipped cap is 36 px, so it always is); smaller cells fall back to the
  shaded platform, which is the documented "if space allows" rule.
- City-ring/territory visuals are still not drawn (F4 left them out; F5 only
  makes the hut blocks appear as normal LOCAL block stacks). A dedicated city
  overlay remains a later feed.
- F5 has one code-defined blueprint (`core.hut`); there is no mod blueprint
  registration hook and no blueprint/site rendering. The registry is a public
  read-only vector so a later feed can extend it.
- `StructureCompleted` now has chronicle/story text (added in F6 because
  `render.cpp` is in F6 scope). Vision/FaithChanged are lore events and appear in
  `story`; Dialogue is chronicle-only (conversations are too frequent for the
  annual story).
- The continuous position and the F7 interpolation trail are visual state: the
  integer micro cell stays authoritative for reach, climb and placement, so
  agents cannot stand on a half-cell for gameplay purposes. This is deliberate
  (keeps F2/F4 rules and snapshot semantics unchanged). Stone outcrops have no
  ASCII/SFML marker yet (LOCAL shows clay `c` only, and the ASCII micro map is
  frozen); `inspect` prints `stone=` but the CLI has no stone/city report.
- `sizeof(Agent)` grew 160 -> 168 -> 184 -> 208 bytes for sub-cell position, F6
  faith/goal/dialogue state and the F7 trail (five floats) plus stone; the benches
  are within host noise but this is the structural cost. Faith/goals/dialogue and
  the trail are deliberately excluded from `state_hash`, so determinism for them
  is snapshot- and field-tested.
- City residency/population is macro-cell granularity (an agent in the same 10 m
  macro cell as any city territory cell counts), and city abandonment probes one
  ring cell (`City::probe`) rather than re-checking the whole ring every sweep.
  Both are deliberate simplifications documented in `engine.hpp`.
- Ring detection is bounded (4096 ring cells / 65536 bbox cells / 64 cities);
  a larger or disjoint built area is simply not promoted, and the dirty-queue
  overflow (4096 placements between ticks) triggers one full occupied-cell scan.
- The periodic vision/dialogue triggers are deliberately city-gated (religion
  and conversation emerge in settlements) to keep the frozen golden worlds
  silent; `receive_vision`/`run_dialogue` remain directly callable for tests and
  mods, and a dialogue fragment with `when_conditions.city=false` can fire
  outside a city through the public API.
- The patroll corpus is optional and not shipped. The loader accepts a practical
  JSON subset (objects/arrays/strings/numbers/bools/null); effects support
  relationship deltas, faith/devotion/doubt changes, goals and the `preach`
  action. Negative belief deltas, nested conditions, and generated 1000+ corpus
  production remain offline/later work. The default path is
  `data/patroll/generated` relative to the process working directory; the CLI
  has no load command (engine API `load_patroll_directory` is public).
- Faith objects support Bush/Person/Place/Abstract kinds, but the three shipped
  faiths only use Bush and Abstract; person-object faiths need a later feed.
- Patroll fragments are not persisted; they are reloaded from disk on start, so
  a save/load can change dialogue availability if the corpus changed on disk
  (documented external-data contract). Safe for the in-tree mods
  (they register no blocks); documented in the snapshot section for old saves
  with mod blocks.
- Clay node state is persisted in v4 but intentionally excluded from
  `state_hash()` to keep the frozen status-line hash; snapshot round-trips compare
  the node vector explicitly in `blocks_test`.
- Event marks (`+` `!` `&`) are drawn at OVERVIEW/REGION but not at LOCAL, where
  a macro-tile event has no single metre to attach to.
- Snapshot v5 adds the `SITES` section and two float tokens per agent to v4;
  binary/RLE compaction remains deferred (v3's height/stack growth is unchanged).
- Micro storage is dense and capped at `max_micro_cells = 134217728` (128 Mi
  cells, 1 GiB at 8 bytes). Larger worlds throw with the exact size and limit.
- `state_hash()` is still micro-free and keeps F3/F4 values for untouched runs.
  It folds city/suburb/candidate/dirty/construction-site state and non-zero agent
  materials; the F5 float offsets are deliberately excluded. Use `grid_hash()`
  for micro determinism; clay nodes are covered by explicit snapshot comparisons,
  not the hash.
- CLI zoom command remains deferred (`main.cpp` untouched by F2/F3/F4), and the
  CLI has no `cities`/`clay` report or city log filter. The `help` text still
  advertises the F2 controls ("wheel/+/- zoom"); since F4 the plain wheel zooms
  continuously and Ctrl steps levels, so that help line is stale. Fixing it means
  touching `main.cpp`, which the feed scopes forbid; README is correct.
- At the REGION->LOCAL threshold the continuous scale is preserved, so LOCAL
  glyphs start at ~4.6 px (below the 10 px block-digit threshold) and become
  legible as the wheel continues. This is the inherent 10 m/1 m granularity
  change, not a scale jump; the atlas is never upscaled.
- `simplat_view_test` returns 77 (ctest SKIP) when no offscreen GL context is
  available, which is how F2 handled headless machines. The SFML-free half (zoom
  state machine, layout, anchoring, HUD format, palette parity) still runs and is
  asserted before that skip, so only the raster, glyph-coverage and allocation
  assertions are skipped on a GL-less box.

- F8's brain is opt-in twice: `--neat` enables mod intents before the mods load
  (the flag is queried in `add_mod`/`supplies_intents` at attach time, not
  retroactively), and `ModLoader::skip_id` keeps `sim.neat_brain` out of the
  default load order. With several intent mods the first one that supplies a
  dispatched intent wins that agent/tick.
- The reference brain only emits existing builtin actions plus its two registered
  actions (`sim.neat.preach`, `sim.neat.rest`); there is no movement intent, so
  travel/survival stays with the engine whenever the brain falls through.
  Evolution runs every 360 ticks and is the only periodic allocation in the mod
  (genomes are preallocated at attach).
- A failed intent still allocates inside `execute_builtin_action` because the
  engine formats `last_action_error_`; that is pre-F8 behaviour and the reason
  the allocation assertions measure the hook and dispatch paths rather than every
  rejected gather.
- `AgentView` is a fixed POD (no strings/spans); extending it is an additive
  header change but existing mods keep compiling. `events_since` covers the
  chronicle ring only (not `lore`) and the oldest events fall out at capacity.

## Off-band note (not a harness task)

Bulk Patroll dialogue-fragment corpus generation (1000+ pieces) is produced by a
shell script driving a local LLM into `data/patroll/generated/*.json`. The
harness never generates it; later feeds only consume those files. Neither the
script nor that data directory exists in the repo yet.

## How to verify F8 quickly

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8                        # also builds mods/neat_brain
ctest --test-dir build --output-on-failure     # 5/5: smoke, grid, blocks, neat, view
NO_COLOR=1 ./build/simplat 42 300 --batch 200 | shasum -a 256   # must equal f6707590…
./build/simplat 7 300 --batch 200 --neat       # NEAT-driven decisions
./build/simplat_bench                          # snapshot bytes=3708289 (+2 vs F7)
SIMPLAT_VIEW_DUMP=/tmp/frames ./build/simplat_view_test   # one PNG per level
```

Acceptance spot checks:
- Default macro hashes for seeds 1/42/12345 are the F7 values in "Verified
  numbers (F8)"; `--neat` runs repeat byte-identically.
- `simplat_neat_test` covers the seven F8 cases (genome determinism, mutation,
  crossover, speciation, forward pass, intent gates/dispatch, snapshot
  round-trip); `simplat_blocks_test` asserts the mod-free macro golden with the
  F8 engine; `simplat_grid_test` asserts `SIMPLAT22` and loads a hand-downgraded
  v7-layout stream.
- `--neat` snapshots are byte-identical across runs and reload with `MODS 3` /
  `hash_stable=1`.
