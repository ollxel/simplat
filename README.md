# SimPlat ASCII

Deterministic C++20 agent simulation with a fullscreen black ASCII tile map, readable chronicle, named agents and regions, relationships, factions, a scarcity-driven resource economy, barter, data-driven recipes, crafted equipment, faction upkeep, visible tiered settlements with road networks, and native mod discovery from `mods/`. The bounded-memory mod and settlement_watcher example mod are standalone plugins under `mods/`. See `mods/MODDING.md` for the extension guide.

## Build and run

Requires CMake 3.20+, a C++20 compiler, and SFML 3 (Graphics, Window, System). On macOS with Homebrew, install SFML with `brew install sfml`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/simplat 42 1000
./build/simplat 42 1000 --batch 5000
./build/simplat 42 1000 --cli
```

The normal launch opens a fullscreen black map. There are no cards, panels, labels, or buttons on the map. Every character occupies one tile: agents are colored `@` glyphs; the generated terrain uses `.` plains, `T` forest, `^` mountains, `~` rivers, `=` fords, `*` ore veins, and `;` herb groves. Brief interaction marks show gathering, rumors, social exchange, and danger. Interaction marks remain visible for three ticks; movement leaves no directional trail marks. The default map is 128 by 48 cells and uses crisp monospace text; dimensions can be changed at launch.

Viewer controls: `WASD` or arrows pan, mouse drag pans, wheel or `+`/`-` zoom, `Tab` jumps to the next settlement, `Home` centers the view, `Space` pauses/resumes, `N` advances one tick, and `Q`/`Escape` closes. The viewer opens focused on the first existing settlement so emergent camps are immediately visible; `Tab` cycles through settlements as they appear. A single bottom line reports hovered tile details. Launch as `./build/simplat <seed|rand> <agents> [width] [height] [--cli]`; for example `./build/simplat 42 10000 1000 1000 --cli`. `rand` (or `random`) resolves once to a printed 64-bit seed. `--size 1000x1000` is an alternative. Each axis accepts 8..65535; the simulation currently supports up to 65,536 sixteen-tile regions. Use `--cli` for the separate text-command interface: `step [N]`, `run [N]`, `status`, `map`, `gui`/`view`, `who <location name or ID> <tick|A-B|year:N|year:N-M>`, `log [N] [filter]`, `story [years]`, `inspect ID`, `factions`, `mods`, `action ACTION_ID ACTOR_ID TARGET_ID`, `save PATH`, `load PATH`, `quit`. `who` clamps a requested tick or year range that extends beyond the current simulation tick and prints a note instead of an ambiguous range error. Log filters include `faction` (founding, joins, decrees, propaganda, defections, crises, leadership, territory, collapse), `social`, `conflict`, `economy`, `trade`, `rumor`, `move`, and `gather`.

Example CLI inspection:

```text
run 1000
status
log 20
log 10 faction
log 10 conflict
story 12
inspect 42
mods
```

## Layout

```text
include/sim/engine.hpp            world data, agents, social graph, event records, snapshots
include/sim/mod_api.hpp           lifecycle, registration, knowledge and inspect hooks
include/sim/mod_loader.hpp        TOML discovery, dependency ordering, native plugin loading
include/sim/settlement.hpp        deterministic tiered settlement footprint
src/engine.cpp                    deterministic tick phases and snapshot IO
src/render.cpp                    named chronicle, story, inspector, status, faction report
src/settlement.cpp                tier-dependent hearth/dwelling/street/wall layout
src/mod_loader.cpp                manifest validation, dependency sort, dlopen/LoadLibrary
src/view.cpp                      camera-based ASCII map with pan, zoom, hover, and interaction marks
mods/MODDING.md                   in-folder modding guide
mods/bounded_memory/mod.toml      example bounded-memory manifest
mods/bounded_memory/*.cpp         standalone bounded-memory plugin
mods/settlement_watcher/mod.toml  example settlement-watcher manifest
mods/settlement_watcher/*.cpp     standalone settlement-watcher plugin
src/main.cpp                      map launch, CLI, and batch runner
```

## Architecture and performance choices

- Dense `uint32_t` IDs index contiguous vectors; hot agent fields are stored in a compact record and location/edge data has no pointer graph. A next optimization is splitting `Agent` into SoA arrays after profiling shows field bandwidth is limiting.
- The chronicle is a preallocated 131072-event ring on the heap. Emission writes fixed records with named event IDs and tile coordinates; it drops the oldest entry at capacity. Human-readable strings are formatted only by CLI output.
- Each agent owns a deterministic random stream, derived from the run seed. Agent decisions do not depend on other agents consuming random values. `mix64` is a compact integer mixer; replace it with a named, versioned PRNG such as PCG when long-lived save compatibility is needed.
- Tick phases are batched stock regeneration; agent decisions, one-tile travel, gathering, and energy cost; local social encounters and faction updates; mod hooks; tick advance. Routing uses direct grid-region steps rather than a region-to-region distance matrix. Resource demand depends on energy, inventory, core attributes, regional supply, terrain, and specialty. Food restores energy, herbs provide emergency recovery, and ore plus timber are used for tools, weapons, and armor; herbs and food make medicine, and food plus timber preserve rations. Local food reserves and energy limit family growth, and regional food stocks set local carrying capacity. Faction pools support low-energy members and pay upkeep; crisis-driven decrees can favor family growth, rally against rivals, or ration stores. Decrees spread through trusted encounters and bounded-memory rumor exchange. The starting population is placed in small seed-dependent groups so relationships and settlements can form on large maps.
- Snapshot files use a version tag and bounded input counts. They include world arrays, retained chronicle events/drop count, and registered mod state. Writes are portable text for inspectability, not the eventual compact binary format.

## Mod contract

Mods live under `mods/<name>/` with a `mod.toml` and optional C++ sources. CMake discovers each manifest and builds a native plugin exporting `sim_create_mod_v1` / `sim_destroy_mod_v1`. The loader discovers manifests at runtime, validates IDs, API version, dependencies, and cycles, then loads dependency-ready mods in stable `(load_priority, id)` order. It also supports `dlopen`/`LoadLibrary` libraries and a static `factory` fallback. Per-mod load failures are reported as diagnostics and skipped; runtime hook exceptions disable only the failing mod. There are no built-in mod names or factories in core simulation files. Two example mods ship in `mods/`: `bounded_memory` (subjective location memory) and `settlement_watcher` (settlement tracking, knowledge hints, and an observe action).

Manifests contain `id`, `version`, `api_version`, `library` (or `factory`), `dependencies`, and optional `load_priority`. The CLI `mods` command reports loaded mods, registered components, registered actions, loader diagnostics, and runtime errors. The full extension API and engine struct reference are in `mods/MODDING.md`.

## ASCII interface

The fullscreen view is a configurable tile field on black (128 by 48 by default). Terrain is generated deterministically from continuous multi-scale noise fields: plains, forest, mountain ridges, a meandering river with fords, ore veins, and herb groves. Sixteen-tile regions are simulation/economy zones; they do not stamp biome rectangles or resource grids. The camera renders only the visible viewport, so large maps can be explored with pan, zoom, settlement-jump, and tile-hover controls. Settlement camps grow into villages and walled cities as population and local support rise. Each tier has a distinct readable footprint: a `o` hearth with `h` dwellings and `:` paths for camps, an `O` hall with `H` houses and cross streets for villages, and `#` walls with a `+` gate, streets, a hall, and dense houses for cities. Roads connect settlements as visible `:` routes across the map. Structures render above agents and never cover water or mountains, so towns cannot disappear under a dense crowd. `rand`/`random` seed input prints its resolved numeric seed for replay. `gui`/`view` opens the same live SFML map from `--cli` and returns to the prompt after close. `who 4 year:2` reports historical presence from bounded census/change records; ranges past the current tick are clamped with a clear note. The story combines high-impact events by year, including settlement changes, migration, family growth, faction decrees, defections, raids, and loss of territory.

## Milestones

1. **Core and CLI:** seeded grid travel, resources, chronicle, snapshots, readable log and inspector.
2. **Mod SDK foundation:** TOML manifests, deterministic dependency sorting, namespaced action/component registration, callable action hooks, and per-mod runtime isolation. Shared-library loading remains planned.
3. **Inspector and map:** named reports, filtered logs, ASCII relationships and decaying process marks, lifecycle and story reports. Timing and allocation export remain planned.
4. **Bounded memory:** four slots per agent, deterministic replacement, lossy transfer, occasional false rumors, decision influence, and inspector state.

This remains a simulation prototype. Native shared-library loading and JSON manifests are future work.
