# Project status

Last reviewed: 2026-12-13

## Current implementation

`simplat` is a deterministic C++20 artificial-life simulation on a two-dimensional
grid. The engine uses row-major cells, fixed-capacity structure-of-arrays agent
storage, preallocated tick buffers, and a 131,072-entry event ring.

The optional `mods/neat_brain` module supplies agent decisions and evolves
bounded neural-network genomes. Its current limits are 64 nodes and 192
connections per genome. The CLI provides inspection, event/story diagnostics,
NEAT diagnostics, batch runs, parameter sweeps, and snapshots.

The interactive viewport is a full-color ANSI terminal interface built on
POSIX terminal APIs; it is not an SFML window. It supports pan, zoom, pause,
single stepping, speed control, inspection, and returning to the CLI.

## Persistence and compatibility

Snapshots use the `SIMPLAT2D 9` format. The loader retains compatibility with
versions 1 through 8 and validates world dimensions, simulation parameters,
cell data, event log (including event-time clan ownership in v9), and registered
mod state. The NEAT module writes `NEAT9` state with 32 recent visited cells; it
can still read `NEAT6`, `NEAT7`, and `NEAT8` states.

## Build and verification

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The top-level CMake project currently registers two tests:
`simplat_smoke` and `simplat_neat_test`. `simplat_bench` is a separate benchmark
executable and is not registered as a CTest test.

## Repository conventions

- Keep generated CMake output in ignored `build/` or `build-*` directories.
- Keep standalone development utilities in `tools/`.
- Keep architecture and project-state documentation in `docs/`.
- Keep generated Patroll dialogue batches under `data/patroll/generated/`;
  these are local outputs and are intentionally excluded from Git.
- Preserve the font's license notice if the vendored font asset is reused.


## Observation modes and recent simulation behavior

The executable supports the interactive CLI (`--cli`, also the default), terminal viewport (`--tui` / `--gui`), batch runs (`--batch N`), and the local React/Vite browser observatory (`--web [PORT]`). CMake builds the React production assets with npm and the same C++ process serves them from loopback. `GET /api/frame` is a compact binary world stream; selected-agent detail and NEAT parentage are queried on demand through `/api/inspect`. The C++ engine remains the only simulation source of truth.

NEAT movement avoids immediate backtracking and uses deterministic nutrient-aware exploration when repeated idling or critically low energy would otherwise stall an agent. The module also performs a rare, seed/tick-keyed 1-in-8,192 cosmic-neutrino trial that can perturb one connection weight by at most 0.02. The event is included in chronicle snapshots and the state hash. Existing per-tick allocation tests now include the cosmic perturbation path.


The Web client keeps the Canvas field in the foreground and exposes selected-agent genome/lineage detail only in a contextual side inspector. Frame polling is decoupled from React text-state updates, and tile sprites are cached. It mirrors TUI shortcuts for pause, step, speed, pan, selection, zoom, and the `:` command bar.

Battery and generator construction now has map-area quotas and Manhattan spacing. A 2,400-tick regression verifies the bounded number of structures in a 64×64 NEAT run.


## Ecological forensics and economic tuning

`--forensics` (10,000 ticks), `--forensics-ticks N`, `--trace-agent ID`, and `--trace-limit N` emit a structured energy ledger and causal timeline. Forensic mode pre-reserves its larger chronicle before stepping; it reports natural/generator inflow, metabolism and action costs, reproduction/death accounting, storage transfers, exact build and birth agents, event-time genome fingerprints, NEAT lineage creation/extinction, founder ancestry, actor leaders, and individual action traces. The world records a rolling 512-tick source/burn/population window in fixed-size storage so adaptive carrying capacity tracks recent economics without tick-time allocations. Snapshot format `SIMPLAT2D 9` preserves that window, event-time clan ownership, and its state hash.

The default 64×64 ecology was made less nutrient-saturated: the natural regeneration interval is 32 ticks and starting terrain nutrient stocks are one quarter of their former values. Generators output 8 energy/tick and up to four can be built on a 64×64 map; low-reserve NEAT agents draw from adjacent batteries/generators before distant foraging. Founder clans begin in separated resource-aware patches on sufficiently spacious maps. Clanmates retain a partial alternating-cycle upkeep discount, can share energy, and provide defensive interposition. NEAT now uses a 32-successful-move recent-visit memory, repeated-failure/revisit penalties, and a bounded radius-8 BFS frontier escape when movement stagnates. Wall construction is evaluated against nearby resources/assets, allies, and enemies; a safety check prevents closing a nearby agent's last escape route, while walls reduce damage to adjacent defenders. Fitness credits wall/battery/generator investments and sharing relative to their energy costs. Compatibility threshold 0.9 and species-local reproduction preserve multiple active species, with explicit lineage extinction records. The browser map has fixed `100vw × 100vh` edge-to-edge framing and a fit camera that can zoom below 1 px per cell; the HUD floats above the field and the inspector opens on click.


### Previous 10,000-tick ecology comparison (pre-colony changes; 64×64, 24 founders, NEAT)

| Seed | Live / safe rolling limit | First limit tick | Active / total generators | Natural regen | Generator output | Generator share of new energy | Active species | Dominant parent-A founder |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 17 | 58 / 44 | 440 | 4 / 4 | 496,934 | 41,303 | 7.7% | 8 | 6 (50 descendants) |
| 42 | 71 / 59 | 512 | 3 / 4 | 593,426 | 68,433 | 10.3% | 5 | 8 (53 descendants) |
| 91 | 75 / 72 | 456 | 3 / 4 | 676,635 | 108,594 | 13.8% | 10 | 6 (22 descendants) |

Every run reconciled the cumulative ledger to a zero energy residual and had no dropped forensic events. Battery transfers were substantial in all three worlds (seed 17: 135,693 deposited / 132,053 drawn; seed 42: 90,097 / 68,728; seed 91: 184,349 / 175,376). Generator draw was likewise material (21,303; 56,704; 98,762). The safe limit is an 85%-margin birth gate, not a population-culling rule; a population that was already larger can persist above the displayed rolling limit while deaths reduce it. Species-level behavior diverged, but clan dominance remained seed-dependent (seed 17 had a strongly dominant clan); multi-species dynamics are verified, universal stable clan balance is not claimed.

On seed 17 the first generator contribution was made by agent 4 at tick 0 and completed at tick 61 (event-time genome hash `0xe86b1954abf38cb2`); the first battery was built by agent 5 at tick 0. The dominant surviving parent-A ancestry chain traces to founder 6. The main behavior leaders at tick 10,000 were agent 22 for harvesting, 27 for sharing, 10 for attacks, and 4 for generator withdrawal. NEAT reached generation 28 with 5–10 active species across the three seeds; 14–17 species lineages went extinct during turnover.


## Colonial behavior follow-up (December 13, 2026)

The later run below includes compact founder colonies, a 32-move visit ring and frontier escape, durable-investment/share fitness, safer wall placement, wall/ally defensive cover, event-time clan provenance, and per-life actor trace accounting. It supersedes the earlier table for behavior comparisons; the earlier values remain above as a historical pre-colony baseline.

| Seed | Live / rolling birth limit | Live clans at 10k | Active NEAT species | Completed wall segments | Last-100 trace revisits (32-cell window) | A–B–A returns | Share intents | Ledger residual / dropped events |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 17 | 68 / 51 | 1 | 7 | 12 | 1 | 0 | 6,490 | 0 / 0 |
| 42 | 97 / 86 | 2 (3, 94) | 6 | 14 | 0 | 0 | 8,488 | 0 / 0 |
| 91 | 124 / 85 | 1 | 5 | 18 | 0 | 0 | 8,025 | 0 / 0 |

Walls are no longer an unused output: all three seeds reached the map's quota of eight extant wall cells, with 12–18 completed wall-build events over the run (multiple build attempts can replace or destroy segments). The NEAT action histograms reported 21, 48, and 101 `build_wall` decisions for seeds 17, 42, and 91 respectively. All three retained 5–7 active species. Seed 42 retained two founder clans, while seeds 17 and 91 still converged to one; the largest seed-42 clan accounts for most of its population. Clan balance is therefore demonstrably seed-dependent and remains an open ecological tuning problem. The revisit/A–B–A figures describe the current living trace leader's last 100 actions, not a global count across every agent and tick. Each run had zero dropped chronicle events and an exactly reconciled energy ledger.

A separate 5,000-tick `--batch` regression on seed 17 ended at population 69 (safe rolling limit 53), with eight walls, eight batteries and four active generators; eight species were represented in the diagnostic output. A one-trial, 1,800-tick `--sweep` completed across parameter combinations; its top-ranked row scored 92.13 and explored 14/14 action types, including wall construction, sharing, and attacks. Two independent 2,500-tick forensic executions with an individual trace produced byte-identical output.
