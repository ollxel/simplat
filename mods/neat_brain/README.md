# NEAT brain module

Loaded with `--neat`, this module gives each agent a bounded NEAT genome. Genome topology, scratch state, lineage bookkeeping, action histograms, active IDs, representatives, and offspring buffers reserve capacity during `on_attach` so per-tick decisions and scheduled selection do not allocate.

## Sensors and actions

The 32 normalized inputs cover energy and HP, local and nearest nutrient, energy gradients, cardinal cell energy/passability, charged battery/generator direction and storage, block density, open exits, ally/rival counts and distances, ally energy difference, gestation, and terrain. Thirteen outputs choose move north/east/south/west, harvest, attack, share, divide, build wall/battery/generator, transfer, or break. If all outputs are below the confidence threshold, the agent idles. Target selection is deterministic; the engine rejects attacks on clanmates.

## Clans and fitness

Founder agents receive deterministic clan IDs and offspring inherit their parent's ID. Local perception includes nearby allies and rivals. Adjacent groups of two or more clanmates receive a cooperative metabolism discount, and agents can share surplus energy with adjacent clanmates. Low-energy agents use local sensor targets to harvest/withdraw or move toward energy, and break adjacent barriers when trapped.

Selection uses net agent energy change, survival duration, and credit for offspring that survive. No action-specific rewards encourage building or action spam. Species representatives remain during periodic selection; offspring inherit/cross over genomes and receive weight/topology mutations. Build costs/cooldowns and the energy-derived carrying capacity constrain structure and population growth.

## Diagnostics and persistence

`inspect <id>` shows the current action, genome hash/generation/species, fitness, energy, HP, clan, position, and gestation. `neat` reports action counts, species, genome diversity, and the top sample. Mod snapshots and hashes include genomes, fitness, species assignments, action histories, stuck-state tracking, and lineage state. The deterministic `--sweep` evaluates nutrient-regeneration, metabolism, birth-cost, and generator-output combinations across weight seeds.

Run the integration checks with `ctest --test-dir build --output-on-failure`. `simplat_neat_test` covers deterministic genome creation, mutation/crossover, finite evaluation, snapshot state, and zero allocations across 361 ticks including scheduled selection.
