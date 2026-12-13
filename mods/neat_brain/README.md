# NEAT brain module

Loaded with `--neat`, this module gives each agent a bounded NEAT genome. Genome topology, scratch state, lineage bookkeeping, action histograms, active IDs, representatives, and offspring buffers reserve capacity during `on_attach` so per-tick decisions and scheduled selection do not allocate.

## Sensors and actions

Forty normalized inputs combine the 32 core observations—energy and HP, local and nearest nutrient, energy gradients, cardinal cell energy/passability, charged battery/generator direction and storage, block density, open exits, ally/rival counts and distances, ally energy difference, gestation, and terrain—with eight compact temporal/spatial signals derived from the 32-slot recent-visit ring, including revisit age, stagnation and failed-action streak. Thirteen outputs choose move north/east/south/west, harvest, attack, share, divide, build wall/battery/generator, transfer, or break. If all outputs are below the confidence threshold, the agent idles. Target selection is deterministic; the engine rejects attacks on clanmates.

## Clans and fitness

Founder agents receive deterministic clan IDs and, on sufficiently spacious maps, begin in separate resource-aware colony patches; offspring inherit their parent's ID. Local perception includes nearby allies and rivals. Adjacent groups of two or more clanmates receive a cooperative metabolism discount, can exchange surplus energy, and can provide defensive interposition. Walls give cover to nearby defenders and shape movement, but a build is rejected if it would seal a nearby agent's last safe exit. Low-energy agents use local sensor targets to harvest/withdraw or move toward energy, and break adjacent barriers when trapped.

Selection combines net agent energy change, survival duration, and credit for offspring that survive with bounded credit for durable investments: wall value depends on nearby resources, colony members and rival pressure; completed generators, battery reserves and energy sharing also receive rewards sized against their real energy costs. Failed repeated actions and revisiting recent positions are penalized. When stuck, a fixed-buffer radius-8 breadth-first frontier search chooses among reachable unexplored cells by resource value and path distance. Species representatives remain during periodic selection; offspring inherit/cross over genomes and receive weight/topology mutations. A lower compatibility threshold and species-local reproduction preserve several active niches. Build costs/cooldowns and the energy-derived carrying capacity constrain structure and population growth.

## Diagnostics and persistence

`inspect <id>` shows the current action, genome hash/generation/species, fitness, energy, HP, clan, position, and gestation. `neat` reports action counts, species, genome diversity, and the top sample. Mod snapshots use `NEAT9` and include genomes, fitness, species assignments, 32-cell visit histories, failed-action streaks, and lineage state; the loader also accepts NEAT6/7/8. World snapshots use `SIMPLAT2D 9` and preserve event-time clan ownership. The deterministic `--sweep` evaluates nutrient-regeneration, metabolism, birth-cost, and generator-output combinations across weight seeds.

Run the integration checks with `ctest --test-dir build --output-on-failure`. `simplat_neat_test` covers deterministic genome creation, mutation/crossover, finite evaluation, snapshot state, and zero allocations across 361 ticks including scheduled selection.
