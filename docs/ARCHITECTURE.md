# Architecture and extension plan

## Proposed production module layout

```text
include/sim/core/          IDs, errors, deterministic RNG, fixed-capacity utilities
include/sim/world/         graph, resources, agent/group stores, beliefs, inventory
include/sim/actions/       action IDs, preconditions, costs, outcomes
include/sim/events/        typed event records, subscribers, phase hooks
include/sim/mod/           manifest, host API, lifecycle, diagnostics
include/sim/io/            versioned snapshots and report export
include/sim/ui/            CLI parser and ASCII renderers
src/core/ src/world/ src/actions/ src/events/ src/mod/ src/io/ src/ui/
mods/bounded_memory/       independent example mod: bounded subjective memory
mods/settlement_watcher/   example mod: settlement tracking, knowledge, action
data/base/                 declarative baseline world and rules
```

The current small layout intentionally keeps the initial implementation easy to build without third-party dependencies. This proposed layout is the split to use as features land.

## Storage and tick design

Use dense integer IDs and contiguous storage. Locations and directed edges are flat vectors; adjacency can be a CSR index (`offsets[N+1]`, `edge_ids[E]`) when graph traversal is profiled as a bottleneck. Agents should move to SoA arrays (`location[]`, `energy[]`, `skill[]`, `rng[]`) if most phases touch only a subset of attributes. Relationship edges should be a packed sparse vector with per-agent offsets; avoid an `N*N` matrix. Inventories should be pooled item IDs with offsets and capacities. Optional mod components should allocate one dense column per registered component, not a pointer/map per entity.

The tick order is explicit and stable:

1. Apply scheduled environment changes and resource regeneration.
2. Build perception from each agent's own belief store, never from hidden ground truth directly.
3. Evaluate decisions in stable agent-ID order using per-agent deterministic random streams.
4. Resolve action costs and capacity conflicts in stable priority/ID order.
5. Apply consequences and dispatch typed events; drain a preallocated event queue until empty or a configured cascade limit is reached.
6. Run group/world rules, mod hooks, metrics, and chronicle capture.

The initial implementation has environment, per-agent decision/action, mod, and tick-advance phases. It uses a fixed-size chronicle ring. A production event bus can use `Event {tick, type_id, actor_id, subject_id, payload[2]}` records and a fixed-capacity queue. Subscribers register by numeric event ID at startup; dispatch iterates a prebuilt subscriber span. Pre/post action hooks use the same integer action ID. Overflow and cascade-limit behavior must be explicit and counted, never silently allocate.

## Action and hook contract

Register action definitions only during mod initialization. The starter now accepts namespaced action IDs with callbacks and can dispatch them by ID; the CLI exposes this for inspection. Integrating those callbacks into agent utility selection, preconditions, costs, and contested-action resolution is the next action-system step. Override points should be narrow: named formula hooks (such as harvest yield) select the highest-priority registered override with deterministic tie breaking. Mods cannot replace the scheduler or tick ordering.

For safety and diagnosability, the host wraps each callback, attaches mod identity and tick to failures, disables only the failing mod, and continues. Callback registration, manifest parsing, dependency sorting, and library loading happen outside the hot loop. Runtime hook errors are stored in `World::mod_errors()` and surfaced by the CLI `mods` report.

## Manifest and dependency rules

Manifest fields:

```toml
id = "example.my_mod"
version = "1.0.0"
api_version = 1
library = "my_mod"
dependencies = []
load_priority = 100
```

Validate unique IDs, API compatibility, library/factory availability, dependency availability, and cycles before loading any module. Resolve dependencies first; among simultaneously ready modules order by `(load_priority, id)`. This makes load order repeatable. The loader discovers `mods/*/mod.toml`, builds native modules with CMake, and loads them with `dlopen`/`LoadLibrary`. Each plugin exports a versioned C entry point (`sim_create_mod_v1` / `sim_destroy_mod_v1`); all richer hooks cross the boundary as C++ `sim::Mod` virtuals because the plugin and host are built together from the same headers. A future stable ABI should add a C host function table instead of exposing C++ vtables and standard-library types directly. Modules remain loaded for the process lifetime because `World` owns `std::function` action callbacks created by the module.

Per-mod loader problems are accumulated as diagnostics and the affected mod is skipped; only an unusable mod directory fails the scan. The CLI `mods` command prints discovered manifests, loaded mods, components, actions, loader diagnostics, and runtime errors. See `mods/MODDING.md` for the authoring guide.

## Snapshot and deterministic replay

Snapshots carry a format version and seed, tick, all ground-truth world columns, event-ring contents/drop count, and private mod state in the same mod order. The starter uses a readable text encoding with count caps. A production format should be little-endian binary with checksums, explicit schema migration, and temporary-file/rename writes. Every mod should expose bounded versioned state serialization. Determinism also requires stable iteration, no wall clock use in simulation callbacks, no unordered-container iteration in decisions, and a named/versioned PRNG algorithm.

## ASCII presentation

Keep renderers read-only and outside tick execution. The fullscreen SFML view is a black ASCII tile field with no labels or panels beyond the single bottom hover line. Every agent has a persistent map coordinate and moves one tile per tick; recent event records provide short-decay interaction glyphs. `@`, resource symbols, `+`, `~`, `&`, and `!` remain ASCII; movement arrows are intentionally omitted. Settlement footprints come from one shared deterministic layout function used by both renderers: tier 1 has a hearth, paths, and dwellings; tier 2 adds a hall, cross streets, and houses; tier 3 adds a palisade wall, gate, streets, hall, and dense housing. Structures render above agents so they remain readable in crowded regions. Roads connect settlements via deterministic nearest-neighbor links and render as visible `:` routes below agents and settlements. The CLI has named event templates, filtered chronicle queries, faction reports, and a detailed agent inspector. `who` clamps ranges past the current tick and reports the clamp. TOML manifests are validated, dependency-sorted, and loaded from `mods/` before the first tick.

## Implementation sequence

1. Keep the current core compilable; add fixed queues and event subscriptions, then action registration and contested-action resolution.
2. Move hot data into SoA stores, add relationship/inventory/belief stores, and profile before adding allocator complexity.
3. Manifest parsing, validation, stable dependency sorting, native plugin loading, hook diagnostics, and registry freeze before tick 0 are in place; add a fully versioned C host function table before promising cross-compiler binary compatibility.
4. Add snapshot schema/version migration, filtering/export, and timer/memory metrics.
5. Grow bounded memory into a configurable plugin with tunable slot count, replacement rules, confidence decay, and transfer rate. Keep its behavior covered by determinism and snapshot checks.
