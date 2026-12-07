# SimPlat ASCII modding guide

This directory is the mod root. Every direct child with a `mod.toml` manifest is
discovered by the loader and, if it contains C++ sources, built as a native
plugin by CMake. Core simulation files do not contain built-in mod names or
factory registrations.

```text
mods/
├── MODDING.md                 this guide
├── bounded_memory/
│   ├── mod.toml               manifest
│   └── bounded_memory_mod.cpp plugin implementation
└── settlement_watcher/
    ├── mod.toml               manifest
    └── settlement_watcher.cpp plugin implementation
```

The simulator prints loader notes and diagnostics on stderr. Inside the CLI,
`mods` lists discovered mods, loaded mods, registered components, registered
actions, loader diagnostics, and runtime mod errors.

## Quick start

1. Create `mods/my_mod/mod.toml`:

   ```toml
   id = "example.my_mod"
   version = "1.0.0"
   api_version = 1
   library = "my_mod"
   load_priority = 100
   dependencies = []
   ```

2. Create `mods/my_mod/my_mod.cpp` with a native entry point:

   ```cpp
   #include "sim/engine.hpp"

   namespace {
   class MyMod final : public sim::Mod {
   public:
       std::string_view name() const noexcept override { return "example.my_mod"; }

       void on_register(sim::ModRegistrar& registrar) override {
           registrar.add_component("example.my_mod.camp_quality");
       }

       void on_attach(sim::World& world, uint32_t agent_count) override {
           // Called once after registration and before tick 0.
           (void)world; (void)agent_count;
       }

       void on_tick(sim::World& world, uint64_t tick) override {
           // Called once per simulated tick, after core agent/faction rules.
           (void)world; (void)tick;
       }
   };
   }

   extern "C" sim::Mod* sim_create_mod_v1() { return new MyMod(); }
   extern "C" void sim_destroy_mod_v1(sim::Mod* mod) { delete mod; }
   ```

3. Re-run CMake configuration so the new folder is discovered:

   ```sh
   cmake -S . -B build
   cmake --build build
   ./build/simplat 42 1000 --cli
   ```

   Then type `mods`. The output should include `loaded example.my_mod v1.0.0`.

The plugin is built as a shared module (`libmy_mod.so` on Linux, a `.so` or
`.dylib` module on macOS, `my_mod.dll` on Windows). The loader searches the
manifest's directory first and then any library path supplied by the host
(`build/` in the standard build).

## Example: `settlement_watcher`

The `mods/settlement_watcher/` directory contains a complete, self-contained
example mod that demonstrates the practical mod workflow:

- **Manifest** (`mod.toml`): namespaced id `sim.settlement_watcher`, API 1,
  `library = "settlement_watcher"`, load priority 200, no dependencies.
- **Component** `sim.settlement_watcher.tracked` — registered at startup so the
  CLI `mods` command lists it.
- **Action** `sim.settlement_watcher.observe ACTOR_ID TARGET_ID` — records a
  `SettlementGrew` chronicle event for the target settlement when invoked
  through the CLI `action` command.
- **`on_tick` hook** — watches every location each tick; when a settlement
  grows to a higher tier, the mod records its own `SettlementGrew` event and
  remembers the tier so it is announced only once per tier transition.
- **`known_resource` hook** — hints the location of a tracked settlement to
  agents looking for places to go, with moderate confidence (45/100).
- **`inspect_agent` hook** — lists all tracked settlements with their tiers for
  the CLI `inspect ID` command.
- **Snapshot hooks** — `state_hash`, `save_state`, `load_state` keep the
  announced-tiers table in sync with save/load.

Build it by re-running CMake (it is discovered automatically from
`mods/settlement_watcher/mod.toml`), then verify with:

```sh
cmake -S . -B build
cmake --build build
./build/simplat 42 1000 --cli
> mods
```

You should see both `sim.bounded_memory` and `sim.settlement_watcher` listed as
loaded, with components `sim.bounded_memory.slots` and
`sim.settlement_watcher.tracked`, and actions
`sim.bounded_memory.share_rumor` and `sim.settlement_watcher.observe`.

## Manifest fields (`mod.toml`)

| Field | Required | Meaning |
| --- | --- | --- |
| `id` | yes | Stable, globally unique, namespaced identifier. Use dots, for example `example.my_mod`. |
| `version` | yes | Human-readable mod version, for example `1.0.0`. |
| `api_version` | yes | Host mod API version. The current host supports `1`. |
| `library` | one of `library`/`factory` | Base name or path of the native plugin. CMake uses this as the output name. |
| `factory` | one of `library`/`factory` | Name of a statically registered factory. Prefer `library` for normal mods. |
| `dependencies` | no | TOML string array of mod IDs. Dependencies load first. Missing dependencies and cycles are diagnosed and only the affected mod is skipped. |
| `load_priority` | no | Integer. Lower values load earlier among mods whose dependencies are already satisfied. Default `100`. |
| `description`, `author` | no | Ignored by the loader; useful documentation. |

Load order is deterministic: dependency-ready mods are chosen by
`(load_priority, id)`. Identical worlds, seeds, dimensions, and mod
configurations must therefore produce identical hashes.

Parser details: comments start with `#`, strings may be quoted, `dependencies`
must be a `["a", "b"]` array, and unknown keys are ignored. A malformed manifest
is reported as a diagnostic instead of aborting the process.

## Native ABI

A native plugin must export both symbols with C linkage:

```cpp
extern "C" sim::Mod* sim_create_mod_v1();
extern "C" void sim_destroy_mod_v1(sim::Mod*);
```

The create function may throw; the loader reports the exception and skips the
mod. The destroy function is called once for each successfully created object.
Native modules stay loaded for the process lifetime because action callbacks are
stored in `World`, which may outlive the loader object.

## Lifecycle and hooks

All hooks are optional except `name()` and `on_tick()`.

```cpp
class Mod {
public:
    virtual std::string_view name() const noexcept = 0;
    virtual void on_register(ModRegistrar&) {}
    virtual void on_attach(World&, uint32_t agent_count) {}
    virtual void on_birth(World&, uint32_t child, uint32_t parent_a, uint32_t parent_b);
    virtual void on_death(World&, uint32_t agent);
    virtual void on_tick(World&, uint64_t tick) = 0;
    virtual bool known_resource(uint32_t agent, uint32_t current,
                                uint32_t& location, uint8_t& confidence) const;
    virtual void inspect_agent(const World&, uint32_t agent, std::ostream&) const;
    virtual uint64_t state_hash() const noexcept;
    virtual void save_state(std::ostream&) const;
    virtual bool load_state(std::istream&);
};
```

- `on_register` runs first, before agents are attached. Register namespaced
  component and action IDs here. Registration is closed after startup.
- `on_attach` runs once per world with the current agent-slot count. Use it to
  size fixed-capacity per-agent storage.
- `on_birth` / `on_death` run during population changes. New agents may have a
  reused slot ID with a higher `generation`.
- `on_tick` runs once per tick after core rules. It should be deterministic and
  should not allocate per agent per tick in the hot loop.
- `known_resource` is the perception hook. Return `true` and fill `location`
  (a region ID) plus `confidence` (0-100) to let an agent consider a remembered
  place. The host scales confidence by the agent's intellect.
- `inspect_agent` writes free-form text for the CLI `inspect ID` command.
- `state_hash` contributes to `World::state_hash()`, so it must cover all
  simulation-affecting private state.
- `save_state` / `load_state` are called in stable mod load order. Save a
  version/count first and reject impossible counts on load.

### Registration and actions

```cpp
registrar.add_component("example.my_mod.slots");
registrar.add_action("example.my_mod.share_rumor",
    [this](World& world, uint32_t actor, uint32_t target, int32_t argument) {
        // Validate IDs and only mutate through documented World methods.
    });
```

Actions receive dense numeric IDs in registration order. They can be invoked
from the CLI with `action ACTION_ID ACTOR_ID TARGET_ID`. The world verifies the
actor is active and disables only the owning mod if its callback throws.

### Error isolation

Exceptions from registration, attach, birth, death, tick, knowledge, action,
and snapshot hooks are caught by the host. The failing mod is disabled, a
`ModError` chronicle event is emitted where applicable, and a message is
available through `World::mod_errors()`. Inspection failures are caught and
shown inline as `inspection hook failed` so the inspector still works. The CLI
`mods` command prints these runtime errors. A failed mod never crashes the
simulation.

### Determinism and performance

- Never use wall-clock time, randomness from the OS, or unordered container
  iteration to make simulation decisions.
- Use `world.seed`, the tick, entity IDs, and `sim::mix64` for deterministic
  pseudo-random choices.
- Keep per-tick work linear in the entities you touch. Pre-size vectors in
  `on_attach`; avoid allocating inside per-agent loops.
- Iterate `world.active_agent_ids()` in order. Do not reorder active IDs.
- Update `state_hash()` whenever you add state that changes behavior.
- Do not replace the scheduler or tick order. Mutate the world only through the
  public `World` API and clearly documented fields.

## Key engine types

IDs are dense `uint32_t` values. `sim::invalid_id` (`UINT32_MAX`) means "none".
Never use a dense ID without checking it against the relevant vector size.

### `World`

```cpp
struct World {
    uint64_t seed, tick;
    uint16_t width, height, region_cols, region_rows;
    std::vector<TerrainKind> terrain;
    std::vector<Location> locations;   // one entry per 16x16 region
    std::vector<Edge> edges;           // directed region graph
    std::vector<Agent> agents;         // slot storage, may contain dead slots
    std::vector<Faction> factions;
    EventLog chronicle, lore;
    // presence history for `who` queries
};
```

Useful methods:

- `initialize(seed, agent_count, width, height)` - build a deterministic world.
- `step(count)` - advance the simulation.
- `add_mod(mod)` - normally called by `ModLoader`.
- `save(path, error)` / `load(path, error)` - versioned snapshots.
- `population_at(region)` - living agents in a region.
- `region_at(x, y)` / `region_x(id)` / `region_y(id)` - tile/region mapping.
- `terrain_at(x, y)` / `next_region(from, target)`.
- `known_resource(agent, current, location, confidence)` - host perception path.
- `execute_action(action, actor, target, argument)`.
- `relationship(agent, peer)` - access one relationship slot.
- `record(event)` - append to the chronicle and, for important event types, lore.
- `state_hash()` - full deterministic hash including registered mod state.
- `active_agent_ids()` / `living_count()` / `agent_capacity()`.
- `query_presence(region, start, end, out)` - historical presence report.

`World` owns an 128x48 default map only when no size is supplied. The simulation
uses 16x16 regions (`region_size == 16`); regions are economy and settlement
zones, not visible terrain stamps.

### `Agent`

Core survival and identity fields:

```cpp
Id location, destination, travel_origin;
uint16_t x, y;                 // tile inside the current map
uint16_t travel_left, travel_waypoint;
uint8_t travel_axis;
int8_t move_dx, move_dy;
int32_t energy;                // 0 means starving
uint16_t age, zero_energy_ticks, birth_cooldown, wounds;
uint8_t hunger_phase, decree_belief, decree_trust;
bool active, migrating;
uint32_t generation;
uint64_t rng;
```

Core stats (0-100, trained by behavior):

```cpp
struct Core { uint8_t endurance, intellect, strength, agility, perception; } core;
```

Traits (0-100, inherited with noise):

```cpp
struct Traits { uint8_t greed, loyalty, cruelty, curiosity, trust; } traits;
```

Inventory and crafted gear:

```cpp
std::array<uint16_t, 4> inventory;   // Food, Ore, Timber, Herbs
std::array<uint16_t, 5> items;       // Tool, Weapon, Armor, Medicine, Ration
std::array<uint8_t, 5> item_quality; // 0-100
```

Social and faction state:

```cpp
Id faction;                               // invalid_id for unaffiliated
std::array<Relationship,4> relations;     // peer, trust, grudge, affinity
```

`Relationship` fields are signed 16-bit values clamped to `[-100, 100]`.
Relationship slots are bounded; adding a fifth peer may replace a slot
deterministically. Agents are stored in slots. Dead slots can be reused with a
higher `generation`, so always check `active` and treat `(id, generation)` as
the identity for history.

### `Faction`

```cpp
Id id, leader;
uint32_t member_count;
uint16_t stability;                  // 0-1000
uint16_t crisis_cooldown, raid_cooldown, decree_cooldown;
uint8_t specialty, decree;           // decree 0 none, 1 growth, 2 rally, 3 ration
bool active;
std::array<uint32_t,4> pooled;       // shared Food, Ore, Timber, Herbs
std::vector<uint64_t> territory;     // bitset of region IDs
```

Factions form from local encounters, pool resources, pay upkeep, issue crisis
decrees, expel defectors, and can collapse. Decrees spread through trusted
contacts and bounded-memory rumors.

### Regions and settlements (`Location`)

```cpp
struct Location {
    int32_t x, y;                    // region grid position (not tiles)
    uint8_t specialty;               // ResourceKind index
    TerrainKind biome;
    bool river_nearby;
    uint8_t settlement_level;        // 0 none, 1 camp, 2 village, 3 city
    uint8_t settlement_progress;     // 0-3 founding progress
    uint16_t settlement_x, settlement_y; // hearth tile on the map
    Id faction_owner;
    std::array<uint32_t,4> resources;    // current stock
    std::array<uint16_t,4> regen;        // per-batch regeneration
    std::array<uint16_t,4> shortage_cooldown;
};
```

Settlements emerge from local population, food support, and faction ownership.
They are placed on dry, buildable land (not river, ford, or mountain) and are
separated from other settlements. Rendering uses a deterministic tier layout
shared by both the CLI map and the SFML viewer:

- **Tier 1 camp** — `o` hearth at the center, `:` paths radiating outward, and
  `h` dwellings around the edge.
- **Tier 2 village** — `O` great hall at the center, full `:` cross streets out
  to radius 4, and a ring of `H` houses.
- **Tier 3 city** — `#` palisade wall at radius 9 with a `+` gate at the south,
  `:` cross streets and an inner ring street, an `O` great hall, and dense `h`
  housing.

Settlement glyphs are stamped **after** agents so crowds can never hide a
hearth, home, street, or wall. Rivers, fords, and mountains are never built
over.

**Roads** connect settlements via deterministic nearest-neighbor links and are
rendered as `:` tiles below agents and settlements. They form visible
transportation networks between population centers rather than relying on
invisible agent trails.

`TerrainKind` is `Plains, Forest, Mountain, River, Ford, OreVein, HerbGrove`.
`ResourceKind` is `Food, Ore, Timber, Herbs`. `ItemKind` is
`Tool, Weapon, Armor, Medicine, Ration`.

### Events and the chronicle

```cpp
struct Event {
    uint64_t tick;
    uint16_t type;                   // EventType
    Id actor, subject;
    int32_t value;
    Id origin;
    uint16_t x, y;
    int8_t dx, dy;
    uint32_t actor_generation, subject_generation, other_generation;
};
```

`World::record(event)` appends to the 131,072-event chronicle ring. High-impact
types are also appended to `lore` and rendered by `story`. Important types
include `Birth`, `Death`, `Kill`, `FactionFormed`, `FactionJoined`, `FactionAttack`,
`FactionCrisis`, `FactionDecree`, `Propaganda`, `Migration`, `Trade`, `Theft`,
`Shortage`, `Craft`, `TerritoryChanged`, `SettlementFounded`, `SettlementGrew`,
and `SettlementAbandoned`. Mod failures use `ModError`.

The `event.actor_generation` and related fields are filled by `record()` from
the current agent slots when available. Preserve them when synthesizing events.

Presence history is a bounded ring of `PresenceRecord` entries
(`SnapshotStart`, `SnapshotAgent`, `Change`). The world snapshots presence at
tick 0 and every 360 ticks, and records moves and deaths. `who` queries clamp
requests that extend past the current tick and report when the requested start
is in the future.

### Helpers

- `mix64(x)` - stable 64-bit mixer for deterministic pseudo-random choices.
- `agent_name(seed, id, generation)`, `location_name(seed, id)`,
  `faction_name(seed, id)` - display names; do not use them as identity.
- `resource_name`, `item_name`, `terrain_name`, `terrain_glyph`.

## Snapshots

Snapshots carry the seed, tick, map, regions, edges, agent slots, factions,
chronicle/lore rings, presence history, and each mod's private state in load
order. A mod must serialize exactly the state that its `state_hash()` covers.
On load, the host checks the mod count and each mod's `name()` before calling
`load_state`. Reject truncated or out-of-range data by returning `false`.

## Checklist for a new mod

- [ ] Unique namespaced `id` and an `api_version = 1` manifest.
- [ ] Exported `sim_create_mod_v1` / `sim_destroy_mod_v1`.
- [ ] Namespaced component and action IDs.
- [ ] Deterministic decisions using seed, tick, IDs, and `mix64`.
- [ ] Bounded, pre-sized storage; no per-tick heap churn in agent loops.
- [ ] `state_hash`, `save_state`, and `load_state` kept in sync.
- [ ] Exceptions allowed to propagate to the host; the loader isolates them.
- [ ] Verify with `mods`, `status`, `step N`, `inspect ID`, `save`, and `load`.
