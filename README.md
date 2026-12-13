# simplat

Deterministic C++20 artificial life on a 2D grid. Agents forage on regenerating nutrient patches, compete with rival clans, and can share energy or divide. Walls, batteries, and generators are functional structures: walls block movement, batteries buffer donated energy, and generators require staged investment before producing energy. Adjacent clanmates reduce each other's upkeep, making dense clusters physically advantageous. Optional NEAT control evolves from energy balance, survival, and offspring survival.

## Build

The full-color terminal viewport uses ANSI escape sequences and requires an interactive POSIX terminal.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

## Run

```sh
./build/simplat --seed 42 --agents 600 --size 120x40 --neat --tui
./build/simplat --seed 42 --agents 300 --size 128x48 --neat --batch 400
./build/simplat --sweep --ticks 4000 --trials 2 --agents 64 --size 64x64 --top 5
./build/simplat --seed 42 --agents 300
```

`--neat` loads the deterministic NEAT module. Without it, agents use the core fallback action policy. Batch mode prints status and NEAT action/species/genome diagnostics. The CLI supports `step [N]`, `run [N]`, `inspect <id>`, `story [N]`, `log [N]`, `neat`, `map`, `status`, `tui` (also `gui`), `save`, `load`, and `quit`.

NEAT selects four moves, harvest, attack, share, divide, wall/battery/generator construction, transfer, and break; low-confidence decisions idle. Offspring inherit their parent's clan and receive energy paid at division. Birth cooldowns and an energy-supply carrying capacity limit runaway growth. Same-clan attacks are rejected, and adjacent groups receive a metabolism discount.

`--sweep` (alias `--autotune`) ranks nutrient regeneration, metabolism, birth-cost, and generator-output settings across deterministic NEAT weight seeds. Use `--ticks`, `--trials`, `--agents`, `--size`, and `--top` to set its run budget. Ranked rows include population turnover, combat, structure activity, action diversity, and replay commands. Individual runs accept `--wall-build-cost`, `--battery-build-cost`, `--generator-build-cost`, `--generator-output`, `--generator-contribution`, `--build-cooldown`, `--birth-cooldown`, and `--transfer-rate`.

The terminal viewport opens with `--tui` (or `--gui`) or from the CLI with `tui`. `@` glyphs use clan colors, nutrient intensity colors the ground, and low/high agent energy tints their background. At larger zoom, agents show clan and energy role, while batteries and generators show charge/progress. Arrow keys or HJKL move the inspection cursor; WASD pans; `+`/`-` expands cells up to three informative columns; Space/P pauses or resumes; N advances exactly one tick; `[`/`]` changes speed through 1x, 2x, 4x, 8x, 16x, and 32x. Press `:` for CLI commands. Q/Escape restores the terminal and returns to the CLI.

The world uses row-major cells, fixed-size SoA agent vectors, and a preallocated event ring. Tick and NEAT decision/evolution paths use preallocated buffers. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), [docs/PROJECT_STATUS.md](docs/PROJECT_STATUS.md), [mods/neat_brain/README.md](mods/neat_brain/README.md), and [mods/MODDING.md](mods/MODDING.md).

## Repository layout

- `src/` — simulation engine, CLI, renderer, and terminal viewport.
- `include/sim/` — public engine and mod interfaces.
- `mods/` — loadable simulation modules and modding documentation.
- `tests/` — smoke tests, NEAT tests, and benchmarks.
- `docs/` — architecture and current project status.
- `assets/` — licensed source assets retained for possible future renderers.
- `tools/` — standalone development/content-generation utilities.
- `data/` — local generated content; generated dialogue batches are Git-ignored.
- `build/` — local CMake build output; never commit build directories.

## Development utilities

The optional dialogue generator is documented in [tools/README.md](tools/README.md). It is separate from the C++ simulation and requires Python `requests` plus a local Ollama-compatible service.
