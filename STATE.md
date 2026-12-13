# Project state

## Current milestone

P1 2D engine and P2 NEAT integration are implemented. The engine is deterministic, uses a flat grid, fixed-capacity SoA agents and a 131,072-event ring. NEAT receives compact local observations, selects core actions, inherits/mutates genomes, and evolves with energy/outcome rewards, compatibility species, and behavior novelty.

The CLI includes `inspect`, `story`, and NEAT diagnostics. The SFML viewport supports pan, zoom, pause, single stepping, and returns to the CLI on close.

## Limits

- `mods/neat_brain` caps genomes at 64 nodes and 192 connections to keep tick-time storage bounded.
- The GUI is a 2D grid viewport with basic controls; it omits the former multi-scale settlement overlays and HUD.
- Snapshots use `SIMPLAT2D 1`; future field changes need a format version/migration decision.

## Verification

Build with `cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j`; run `ctest --test-dir build --output-on-failure`. `simplat_neat_test` verifies that the NEAT loop and scheduled evolution allocate nothing during 361 ticks.
