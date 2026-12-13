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
