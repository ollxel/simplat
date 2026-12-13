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

Snapshots use the `SIMPLAT2D 6` format. The loader retains compatibility with
versions 1 through 5 and validates the world dimensions, simulation parameters,
cell data, event log, and registered mod state.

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

`--forensics` (10,000 ticks), `--forensics-ticks N`, `--trace-agent ID`, and `--trace-limit N` emit a structured energy ledger and causal timeline. Forensic mode pre-reserves its larger chronicle before stepping; it reports natural/generator inflow, metabolism and action costs, reproduction/death accounting, storage transfers, exact build and birth agents, event-time genome fingerprints, NEAT lineage creation/extinction, founder ancestry, actor leaders, and individual action traces. The world records a rolling 512-tick source/burn/population window in fixed-size storage so adaptive carrying capacity tracks recent economics without tick-time allocations. Snapshot format `SIMPLAT2D 8` preserves that window and its state hash.

The default 64×64 ecology was made less nutrient-saturated: the natural regeneration interval is 32 ticks and starting terrain nutrient stocks are one quarter of their former values. Generators output 8 energy/tick and up to four can be built on a 64×64 map; low-reserve NEAT agents draw from adjacent batteries/generators before distant foraging. Clanmates retain a partial alternating-cycle upkeep discount. NEAT compatibility threshold 1.3 preserves multiple active species, species-local reproduction, and explicit lineage extinction records. The browser map now fills the viewport, with floating controls and click-open side inspection.


### 10,000-tick ecology comparison (64×64, 24 founders, NEAT)

| Seed | Live / safe rolling limit | First limit tick | Active / total generators | Natural regen | Generator output | Generator share of new energy | Active species | Dominant parent-A founder |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 17 | 58 / 44 | 440 | 4 / 4 | 496,934 | 41,303 | 7.7% | 8 | 6 (50 descendants) |
| 42 | 71 / 59 | 512 | 3 / 4 | 593,426 | 68,433 | 10.3% | 5 | 8 (53 descendants) |
| 91 | 75 / 72 | 456 | 3 / 4 | 676,635 | 108,594 | 13.8% | 10 | 6 (22 descendants) |

Every run reconciled the cumulative ledger to a zero energy residual and had no dropped forensic events. Battery transfers were substantial in all three worlds (seed 17: 135,693 deposited / 132,053 drawn; seed 42: 90,097 / 68,728; seed 91: 184,349 / 175,376). Generator draw was likewise material (21,303; 56,704; 98,762). The safe limit is an 85%-margin birth gate, not a population-culling rule; a population that was already larger can persist above the displayed rolling limit while deaths reduce it. Species-level behavior diverged, but clan dominance remained seed-dependent (seed 17 had a strongly dominant clan); multi-species dynamics are verified, universal stable clan balance is not claimed.

On seed 17 the first generator contribution was made by agent 4 at tick 0 and completed at tick 61 (event-time genome hash `0xe86b1954abf38cb2`); the first battery was built by agent 5 at tick 0. The dominant surviving parent-A ancestry chain traces to founder 6. The main behavior leaders at tick 10,000 were agent 22 for harvesting, 27 for sharing, 10 for attacks, and 4 for generator withdrawal. NEAT reached generation 28 with 5–10 active species across the three seeds; 14–17 species lineages went extinct during turnover.
