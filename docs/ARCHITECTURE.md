# Swarm ecology architecture

## State and determinism

Cells are row-major (`y * width + x`). Agent state lives in fixed-size SoA vectors created during initialization; unused slots form a bounded birth pool. An occupancy array is reused each tick, and a 131,072-entry event ring is preallocated. Seed/ID/tick-derived integer streams control terrain, starting positions, and mutations. State hashes and snapshots include world configuration, cells, agents, events, and mods in registration order.

## Tick phases

1. Rebuild cell occupancy in agent-ID order.
2. Collect optional mod intents using compact `AgentView` values.
3. Apply upkeep and actions in agent-ID order; movement conflict resolution is deterministic.
4. Advance gestation and emit births/deaths.
5. Regenerate fertile cells, charge active generators, run mod `on_tick`, and increment the tick.

Core vectors and NEAT decision/evolution buffers are sized before ticking. Per-tick hooks should use only preallocated storage.

## Ecology and actions

Terrain includes ground, bushes, trees, boulders, and water. Fertility is distributed in deterministic patches and slowly replenishes cell energy. Agents choose four cardinal moves, harvest, attack, share, divide, build, transfer, or break; low-confidence NEAT decisions idle. Harvest moves energy from a cell into an agent up to its capacity. Attacks cost energy and can target only rival clans. Sharing transfers surplus energy to an adjacent clanmate. Batteries buffer deposited energy and allow nearby agents to withdraw it. Generator frames require several paid contributions before activation; active generators add energy to their local store at a fixed rate. Construction has a per-agent cooldown and placement guards preserve escape routes. Battery placement is additionally limited to `max(2, cell_count / 512)` structures with Manhattan spacing of at least 6; generator placement is limited to `max(1, cell_count / 4096)` with spacing of at least 14. In-progress generators count against this quota from their first contribution. Counts are rebuilt across initialization and snapshot loading and decremented when structures are broken. Break actions damage walls and organic barriers.

Division transfers the configured birth cost into the newborn and observes gestation and parent cooldowns. A carrying capacity is derived from fertile-cell regeneration and active generator output, which prevents reproduction from growing beyond the local energy supply. The initial population is retained as a floor for the cap so new runs are not constrained below their configured starting population.

Initial agents begin in separated, resource-aware founder-colony patches when the map has room for them; offspring inherit the founder clan. Two or more adjacent clanmates reduce each other's metabolism and can interpose defensively; local sensors report ally and rival counts, distance, and relative energy. Clan clustering therefore has an immediate energy benefit, while rival competition and predation create territorial pressure.

## NEAT decision layer

The optional `sim.neat_brain` module consumes 40 normalized inputs: 32 core signals covering self energy/health, local and nearest nutrient, resource gradients, cardinal cell contents and passability, charged battery/generator direction and storage, block density, open exits, ally/rival signals, gestation, and terrain; plus eight compact temporal/spatial summaries derived from the 32-slot successful-move visit ring, including recent direction revisits, stagnation and failed-action streak. Thirteen outputs map to four moves, harvest, attack, share, divide, three construction types, transfer, and break; when all outputs are weak the agent idles. A low-energy reflex uses those same sensed energy sources to withdraw/harvest or take a passable step toward them, and breaks nearby barriers after repeated blocking. Immediate reversal is discouraged; the visit ring penalizes revisits and repeated failed actions. When stagnation is detected and no fresh local exit exists, a fixed-buffer radius-8 breadth-first search selects a reachable unvisited frontier according to resource value and path length. Once per tick a separate seed/tick-keyed PRNG trial has a 1-in-8,192 chance of changing one connection weight by at most ±0.02. This rare cosmic-neutrino perturbation is recorded as a chronicle event and uses no heap storage; it therefore preserves repeatability and the zero-allocation tick path.

Genomes use bounded vectors for nodes and connections. Genome, scratch, lineage, action-history, active-agent, representative, and offspring buffers are prepared at attach time. Selection preserves species representatives and uses energy change, survival duration, and surviving offspring; bounded additional credit values long-lived walls, batteries, completed generators, and energy sharing relative to their real costs. Wall-site selection weighs nearby assets, colony members and enemy pressure, a local density cap prevents wall spam, and a safety check protects at least two free exits for directly adjacent living agents. Walls and nearby allies reduce incoming combat damage.

## Web observatory

`--web [PORT]` runs a dependency-free POSIX HTTP server bound to `127.0.0.1` (default `8765`). CMake invokes the React/Vite production build when Node.js/npm is available; built assets are served from the CMake build directory. The C++ `World` remains the only simulation authority and is advanced on the server event loop, not a second simulation thread.

`GET /api/frame` returns a compact little-endian `SPF1` frame: fixed header, 8 bytes per cell, and 22 bytes per living agent. It deliberately omits event history and genome details. The React client polls into a mutable frame reference, updates the textual HUD at a slower cadence, and renders the world independently on `requestAnimationFrame`. Tile sprites are cached by terrain/structure state. `GET /api/inspect?id=N` is only requested while a specific agent is selected; it adds vitals and the selected NEAT genome fingerprint, generation, species, fitness, parents, and offspring metrics. Cell inspection is similarly shown only on selection. There is no always-visible lineage graph or genome payload in the normal frame stream.

`POST /api/control` handles play/pause/step/speed/save/load; `POST /api/command` accepts CLI-style commands such as `step`, `run`, `status`, `map`, `story`, `log`, `neat`, `inspect`, `save`, `load`, and `quit`. The browser mirrors the terminal viewport keyboard map: Space/P pause, N steps, brackets change speed, WASD pans, arrows/HJKL move the selection, +/- zoom, and `:` opens the command bar. Snapshots from the save/load controls use `simplat-web.snapshot` in the server working directory. HTTP polling, rendering, and JSON inspection all occur outside `tick()`.

## Terminal viewport

`--tui` (also `--gui`) opens a full-color ANSI viewport. Clan IDs color agents, nutrient density colors ground, and agent energy tints backgrounds. Magnified tiles add clan/role, battery charge, generator progress/output, or nutrient bands instead of repeating glyphs. The cursor reports terrain, nutrient, structure state/energy/HP, and agent details. `N` queues one tick while paused; Space/P pauses or resumes; brackets select 1x through 32x; WASD pans; arrows/HJKL move selection. The alternate screen, cursor, terminal mode, and signal handlers are restored on exit. The `:` command prompt exposes `step`, `run`, `status`, `map`, `inspect`, `story`, `neat`, `log`, `save`, `load`, and `quit`.
