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

Terrain includes ground, bushes, trees, boulders, and water. Fertility is distributed in deterministic patches and slowly replenishes cell energy. Agents choose four cardinal moves, harvest, attack, share, divide, build, transfer, or break; low-confidence NEAT decisions idle. Harvest moves energy from a cell into an agent up to its capacity. Attacks cost energy and can target only rival clans. Sharing transfers surplus energy to an adjacent clanmate. Batteries buffer deposited energy and allow nearby agents to withdraw it. Generator frames require several paid contributions before activation; active generators add energy to their local store at a fixed rate. Construction has a per-agent cooldown and placement guards preserve escape routes. Break actions damage walls and organic barriers.

Division transfers the configured birth cost into the newborn and observes gestation and parent cooldowns. A carrying capacity is derived from fertile-cell regeneration and active generator output, which prevents reproduction from growing beyond the local energy supply. The initial population is retained as a floor for the cap so new runs are not constrained below their configured starting population.

Initial agents begin in small deterministic founder clans. Two or more adjacent clanmates reduce each other's metabolism; local sensors report ally and rival counts, distance, and relative energy. Clan clustering therefore has an immediate energy benefit, while rival competition and predation create territorial pressure.

## NEAT decision layer

The optional `sim.neat_brain` module consumes 32 normalized inputs covering self energy/health, local and nearest nutrient, resource gradients, cardinal cell contents and passability, charged battery/generator direction and storage, block density, open exits, ally/rival signals, gestation, and terrain. Thirteen outputs map to four moves, harvest, attack, share, divide, three construction types, transfer, and break; when all outputs are weak the agent idles. A low-energy reflex uses those same sensed energy sources to withdraw/harvest or take a passable step toward them, and breaks nearby barriers after repeated blocking.

Genomes use bounded vectors for nodes and connections. Genome, scratch, lineage, action-history, active-agent, representative, and offspring buffers are prepared at attach time. Selection preserves species representatives and uses energy change, survival duration, and surviving offspring. It does not award action-specific bonuses.

## Terminal viewport

`--tui` (also `--gui`) opens a full-color ANSI viewport. Clan IDs color agents, nutrient density colors ground, and agent energy tints backgrounds. Magnified tiles add clan/role, battery charge, generator progress/output, or nutrient bands instead of repeating glyphs. The cursor reports terrain, nutrient, structure state/energy/HP, and agent details. `N` queues one tick while paused; Space/P pauses or resumes; brackets select 1x through 32x; WASD pans; arrows/HJKL move selection. The alternate screen, cursor, terminal mode, and signal handlers are restored on exit. The `:` command prompt exposes `step`, `run`, `status`, `map`, `inspect`, `story`, `neat`, `log`, `save`, `load`, and `quit`.
