# simplat

Deterministic C++20 artificial life on a 2D grid. Agents forage on regenerating nutrient patches, compete with rival clans, and can share energy or divide. Walls, batteries, and generators are functional structures: walls block movement, batteries buffer donated energy, and generators require staged investment before producing energy. Adjacent same-clan agents with at least two nearby allies receive a 50% metabolism discount on alternating upkeep cycles, making cohesive clusters advantageous without making their upkeep free. Optional NEAT control evolves from energy balance, survival, and offspring survival.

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
./build/simplat --seed 42 --agents 600 --size 120x40 --neat --web 8765
./build/simplat --seed 42 --agents 300 --size 128x48 --neat --batch 400
./build/simplat --seed 42 --agents 300 --cli
./build/simplat --seed 17 --agents 24 --size 64x64 --neat --forensics
./build/simplat --sweep --ticks 4000 --trials 2 --agents 64 --size 64x64 --top 5
```

`--neat` loads the deterministic NEAT module. Without it, agents use the core fallback action policy. Batch mode prints status and NEAT action/species/genome diagnostics. The default interactive prompt and explicit `--cli` keep the CLI available; `--tui` (alias `--gui`) opens the terminal viewport. `--web [PORT]` (default port 8765) starts the React browser client, served by the same C++ process at `http://127.0.0.1:PORT/`; the server binds loopback only. Node.js and npm are required for the Vite production build, which CMake runs automatically when npm is available. The CLI supports `step [N]`, `run [N]`, `inspect <id>`, `story [N]`, `log [N]`, `neat`, `map`, `status`, `tui` (also `gui`), `save`, `load`, and `quit`.

NEAT selects four moves, harvest, attack, share, divide, wall/battery/generator construction, transfer, and break; low-confidence decisions idle. Offspring inherit their parent's clan and receive energy paid at division. Birth cooldowns and an energy-supply carrying capacity limit runaway growth. The default ecology uses a 32-tick natural regeneration interval and one-quarter of the former starting nutrient stock. Carrying capacity is recalculated from a preallocated rolling 512-tick energy-source and per-agent-spend window; SoA storage reserves headroom for later infrastructure-driven changes. Same-clan attacks are rejected, and agents with two adjacent same-clan allies receive the alternating-cycle metabolism discount.

`--sweep` (alias `--autotune`) ranks nutrient regeneration, metabolism, birth-cost, and generator-output settings across deterministic NEAT weight seeds. Use `--ticks`, `--trials`, `--agents`, `--size`, and `--top` to set its run budget. Ranked rows include population turnover, combat, structure activity, action diversity, and replay commands. For causal debugging, `--forensics` runs 10,000 ticks (or use `--forensics-ticks N`) and prints an energy ledger, population-cap tick, build/birth/species timeline with event-time genome fingerprints, founder ancestry, behavior leaders, per-agent action trace, and clan/species role summaries. `--trace-agent ID` selects a particular trace and `--trace-limit N` controls its retained length. The forensic event ring is reserved before stepping; the tick path remains allocation-free. Individual runs accept `--wall-build-cost`, `--battery-build-cost`, `--generator-build-cost`, `--generator-output`, `--generator-contribution`, `--build-cooldown`, `--birth-cooldown`, and `--transfer-rate`.

The Web Observatory is a React 19 client built with Vite. The map is a true edge-to-edge `100vw × 100vh` canvas with small translucent floating HUD controls; agent/cell details remain hidden until click and open in a side drawer. Its uncluttered Canvas field draws terrain, nutrient patches, clan-coloured agents, and structures; small HUD controls show only the essentials. Canvas animation reads a compact binary `SPF1` frame while React updates the textual HUD less often. Static tile sprites are cached. Agent vitals and NEAT genome/parentage details are fetched from `/api/inspect` only after selecting an agent, and appear in a side inspector rather than a permanent lineage panel. Cell selection opens a smaller environment inspector. The TUI shortcuts are available in the browser: Space/P pause, N step, `[`/`]` speed, WASD pan, arrows/HJKL move the selection, +/- zoom, and `:` opens the command bar. The command bar accepts CLI-style commands such as `status`, `map`, `story`, `neat`, `step 100`, `save PATH`, and `load PATH`. Snapshot buttons use `simplat-web.snapshot` in the server working directory.

Battery/generator placement is capped by map area and spacing: batteries have a map-scaled cap (8 on 64×64 maps) and require Manhattan separation; generators allow up to 4 on 64×64 maps and require a larger separation. Generators produce 8 energy per tick by default; agents at critical reserves prefer an adjacent charged generator or battery before distant foraging. In-progress generators count against the quota, so unfinished sites cannot be spammed. The deterministic long-run regression runs 2,400 ticks and checks the structure limits. Start the UI with `./build/simplat --seed 42 --agents 600 --size 120x120 --neat --web 8765`, then open `http://127.0.0.1:8765/`. The C++ `World` remains the sole simulation authority; no browser-side simulation or external runtime service is used.

The terminal viewport opens with `--tui` (or `--gui`) or from the CLI with `tui`. `@` glyphs use clan colors, nutrient intensity colors the ground, and low/high agent energy tints their background. At larger zoom, agents show clan and energy role, while batteries and generators show charge/progress. Arrow keys or HJKL move the inspection cursor; WASD pans; `+`/`-` expands cells up to three informative columns; Space/P pauses or resumes; N advances exactly one tick; `[`/`]` changes speed through 1x, 2x, 4x, 8x, 16x, and 32x. Press `:` for CLI commands. Q/Escape restores the terminal and returns to the CLI.

The world uses row-major cells, fixed-size SoA agent vectors, and a preallocated event ring. Tick and NEAT decision/evolution paths use preallocated buffers. NEAT blocks immediate reversal into the cell just left and adds deterministic nutrient-aware exploration when an agent stays idle or becomes critically low on energy. A keyed PRNG occasionally applies a tiny weight perturbation (`--neat`, roughly one cosmic-neutrino trial per 8,192 ticks); it is seed/tick deterministic, recorded in the chronicle, snapshot-compatible, and allocation-free in the tick path. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), [docs/PROJECT_STATUS.md](docs/PROJECT_STATUS.md), [mods/neat_brain/README.md](mods/neat_brain/README.md), and [mods/MODDING.md](mods/MODDING.md).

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
