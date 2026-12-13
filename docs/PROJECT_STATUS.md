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
