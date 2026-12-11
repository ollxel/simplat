#pragma once
#include "sim/mod_api.hpp"
#include "sim/world_grid.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace sim {
using Id = uint32_t;
constexpr Id invalid_id = UINT32_MAX;
// F4 city handles. A CityId is the city's index in World::cities; ids are never
// reused, so a deque-like "active" flag (not erasure) retires a city.
using CityId = uint32_t;
constexpr CityId invalid_city = UINT32_MAX;
constexpr uint16_t map_width = 128;
constexpr uint16_t map_height = 48;
constexpr uint16_t region_size = 16;
constexpr size_t max_regions = 65536;
constexpr size_t presence_history_capacity = 1048576;
enum class TerrainKind : uint8_t { Plains, Forest, Mountain, River, Ford, OreVein, HerbGrove };

// Deterministic PRNG stream IDs. WorldMacro is deliberately the legacy identity
// derivation (stream_seed(seed, WorldMacro) == seed) so existing macro terrain,
// regions, and agent streams stay bit-identical. WorldMicro is a fresh stream
// used only by the 1 m sub-grid, which is why adding micro cells cannot perturb
// any pre-existing simulation output.
enum class RngStreamId : uint64_t { WorldMacro = 0, WorldMicro = 1, Agent = 2 };
uint64_t rng_stream_seed(uint64_t seed, RngStreamId stream) noexcept;

// Fills the 10x10 micro layer for every macro cell from the seed and the
// already-generated macro terrain. Pure function of its inputs; allocates once.
void build_micro_grid(WorldGrid& grid, uint64_t seed, uint16_t macro_width, uint16_t macro_height,
                      const std::vector<TerrainKind>& macro_terrain);

enum class ResourceKind : uint8_t { Food, Ore, Timber, Herbs, Count };
enum class ItemKind : uint8_t { Tool, Weapon, Armor, Medicine, Ration, Count };
constexpr size_t item_kind_count=size_t(ItemKind::Count);
constexpr size_t resource_kind_count=size_t(ResourceKind::Count);
struct Location {
    int32_t x{}, y{};
    uint8_t specialty{};
    TerrainKind biome{TerrainKind::Plains};
    bool river_nearby{};
    uint8_t settlement_level{};
    uint8_t settlement_progress{};
    uint16_t settlement_x{}, settlement_y{};
    Id faction_owner{invalid_id};
    std::array<uint32_t,resource_kind_count> resources{};
    std::array<uint16_t,resource_kind_count> regen{};
    std::array<uint16_t,resource_kind_count> shortage_cooldown{};
};
struct Edge { Id from{}, to{}; uint16_t cost{1}, capacity{8}, hazard{}, crossing{}; };
struct Relationship { Id peer{invalid_id}; int16_t trust{}, grudge{}, affinity{}; };
constexpr size_t relationship_capacity=4;
struct Traits { uint8_t greed{}, loyalty{}, cruelty{}, curiosity{}, trust{}; };
struct Agent {
    Id location{invalid_id}, destination{invalid_id}, travel_origin{invalid_id};
    uint16_t x{}, y{}, travel_left{}, travel_waypoint{};
    uint8_t travel_axis{};
    int8_t move_dx{}, move_dy{};
    int32_t energy{100};
    uint16_t age{20};
    uint16_t zero_energy_ticks{}, birth_cooldown{}, wounds{};
    uint8_t hunger_phase{}, decree_belief{}, decree_trust{};
    struct Core { uint8_t endurance{50}, intellect{50}, strength{50}, agility{50}, perception{50}; } core;
    bool active{true}, migrating{};
    uint32_t generation{1};
    Traits traits{};
    std::array<uint16_t,resource_kind_count> inventory{};
    std::array<uint16_t,item_kind_count> items{};
    std::array<uint8_t,item_kind_count> item_quality{};
    Id faction{invalid_id};
    std::array<Relationship,relationship_capacity> relations{};
    // F2 micro-placement state. Deliberately excluded from state_hash() so the
    // macro determinism contract stays identical to F1.
    uint8_t micro_x{5}, micro_y{5};
    uint8_t position_height{};
    uint64_t rng{};
    // F4 clay -> brick chain. Kept out of inventory/ItemKind so the frozen
    // resource economy, its AI gather loop and the ASCII map are untouched.
    // Folded into state_hash() only when non-zero so F3-era runs keep their hash.
    uint16_t clay{};
    uint16_t brick{};
    uint16_t fire_timer{}; // ticks left in a FireBrick job, 0 = idle
    // F7 kiln material. Like clay/brick it stays out of the frozen ResourceKind
    // inventory so the legacy gather AI and the ASCII map are untouched; it is
    // folded into state_hash() only when non-zero.
    uint16_t stone{};
    // F5 visual sub-cell position inside the authoritative micro cell, in
    // [0,1). It drives LOCAL rendering and idle wander only; reach/climb/
    // placement rules and the snapshot's integer cell stay authoritative.
    float micro_fx{};
    float micro_fy{};
    // F7 visual interpolation. `visual_micro_x/y` is the drawn position in global
    // micro units (macro*10 + micro + offset); `visual_from_x/y` is the origin of
    // the current visual leg and `move_progress` its 0..1 completion. This is a
    // rendering-only trail: the authoritative integer cell, reach/climb/placement
    // rules and the tick timing do not change, and the fields are excluded from
    // state_hash(). Code that repositions an agent outside the engine (tests,
    // mods) must call World::sync_agent_visual() so the LOCAL view does not lag.
    float visual_micro_x{};
    float visual_micro_y{};
    float visual_from_x{};
    float visual_from_y{};
    float move_progress{1.f};
    // F6 religion/social state. Compact 0..100 normalized values; excluded from
    // state_hash() so frozen macro hashes stay identical.
    uint8_t faith{255};            // 255 = non-believer; otherwise index into World::faiths()
    uint8_t faith_devotion{};      // 0..100 == 0.0..1.0
    uint8_t faith_doubt{};         // 0..100 == 0.0..1.0
    uint8_t short_goal{};          // ShortGoal
    uint32_t goal_target{};        // meaning depends on short_goal
    uint32_t dialogue_partner{invalid_id};
    uint16_t dialogue_cooldown{};
};
struct Faction { Id id{}, leader{invalid_id}; uint32_t member_count{}; uint16_t stability{700}, crisis_cooldown{}, raid_cooldown{}, decree_cooldown{}; uint8_t specialty{}, decree{}; bool active{true}; std::array<uint32_t,resource_kind_count> pooled{}; std::vector<uint64_t> territory; };

// ---------------------------------------------------------------------------
// F4 cities, suburbs and the clay -> brick chain
// ---------------------------------------------------------------------------
// A clay deposit on one 1 m micro cell. Deposits are generated deterministically
// from the WorldMicro stream (no new stream id) and deplete as they are mined.
struct ClayNode {
    uint32_t micro_index{}; // global micro index: macro_index*100 + y*10 + x
    uint16_t amount{};
};

// F7: a stone outcrop on one 1 m micro cell of a mountain macro cell. Outcrops
// are permanent (they never deplete), which is why they carry no persisted
// amount: the list is a pure function of the world grid + terrain and is
// regenerated on load instead of being stored in the snapshot.
struct StoneNode {
    uint32_t micro_index{};
};

// ---------------------------------------------------------------------------
// F5 blueprints and construction sites
// ---------------------------------------------------------------------------
using BlueprintId = uint32_t;
constexpr BlueprintId invalid_blueprint = UINT32_MAX;

// One block of a structure, relative to the site origin micro cell. `dz` is the
// stack index: dz=0 sits on the terrain, dz=1 on top of the dz=0 block in the
// same cell, and so on.
struct BlueprintCell { int8_t dx{}, dy{}, dz{}; uint8_t block_type{}; };
// F7: a plan's material cost is derived from its cell block types — a cell that
// places the kiln block costs one gathered stone, every other cell costs one
// fired brick. `core.hut` (bricks) keeps id 0; `core.kiln` (one stone-fed kiln
// block) is id 1 so existing ids never move.
struct Blueprint {
    BlueprintId id{invalid_blueprint};
    std::string name;   // "core.hut", "core.kiln"
    uint8_t priority{}; // higher is preferred by choose_construction_site
    std::vector<BlueprintCell> cells;
};

// A city's pending structure. `built` has one flag per blueprint cell (build
// order = blueprint cell order); ids are stable (never erased).
struct ConstructionSite {
    Id id{};
    BlueprintId blueprint{invalid_blueprint};
    uint32_t origin_cell{}; // global micro index of the blueprint's (0,0)
    CityId city{invalid_city};
    uint64_t started_tick{};
    std::vector<uint8_t> built;
    uint32_t built_count{};
    bool complete{};
};

// ---------------------------------------------------------------------------
// F6 faith, short-term goals and dialogue
// ---------------------------------------------------------------------------
using FaithId = uint32_t;
constexpr FaithId invalid_faith = UINT32_MAX;
enum class FaithObjectKind : uint8_t { Abstract = 0, Bush, Person, Place };
struct Faith {
    FaithId id{invalid_faith};
    std::string name;   // "core.grove"
    std::string object; // "the old bush at the ford", "the river", ...
    FaithObjectKind object_kind{FaithObjectKind::Abstract};
    std::string dogma;
};
enum class ShortGoal : uint8_t { None = 0, SeekClay, SeekKiln, Build, Preach, SeekStone, Count };

enum class DialogueEffectKind : uint8_t { Relationship, Belief, Goal, Action };
struct DialogueEffect {
    DialogueEffectKind kind{DialogueEffectKind::Relationship};
    int16_t trust{}, grudge{}, affinity{}; // Relationship deltas
    uint8_t faith{255};                    // Belief target
    uint8_t devotion{}, doubt{};           // Belief deltas (signed by convention: value-100?)
    uint8_t goal{};                        // Goal / Action target (ShortGoal)
};
struct DialogueConditions {
    bool require_city{true};
    int16_t min_trust{-100}, max_trust{100};
    uint8_t faith{255};       // 255 = any
    uint8_t min_devotion{};
    uint8_t max_doubt{100};
};
struct DialogueFragment {
    Id id{};
    std::string category;               // "greeting", "faith", "work", ...
    std::vector<std::string> templates; // slot templates
    DialogueConditions conditions;
    std::vector<DialogueEffect> effects;
};

inline constexpr uint16_t construction_min_bricks = 4;
inline constexpr int32_t construction_min_energy = 55;
inline constexpr size_t construction_max_sites = 64;
inline constexpr uint8_t hut_blueprint_priority = 50;
// F7: the kiln blueprint is deliberately lower priority than the hut so an agent
// that can build both keeps finishing huts first; the bootstrap picks it
// explicitly while no kiln exists.
inline constexpr uint8_t kiln_blueprint_priority = 40;


// A city is a closed loop of placed blocks. Detection is incremental and driven
// by the dirty-cell queue filled by place_block()/remove_block(); the only full
// scans are the overflow rescan and the v1-v3 snapshot migration.
//
// `cells` holds every enclosed 1 m micro cell (ring + interior), sorted, so the
// renderer and the ownership dedup can binary-search it. `territory` is the
// macro-cell bitmask (width*height bits) used for population/residency and as
// the city's footprint. `population`/`mayor` are refreshed deterministically.
struct City {
    CityId id{invalid_city};
    uint16_t center_macro_x{}, center_macro_y{};
    std::vector<uint32_t> cells;      // sorted global micro indices (ring + interior)
    std::vector<uint64_t> territory;  // macro-cell bitmask
    Id mayor{invalid_id};
    uint32_t population{};
    uint64_t formed_tick{};
    uint32_t probe{};                 // first still-built ring cell (abandon probe)
    bool active{true};
    uint64_t missing_since_tick{};    // 0 = ring probe present
};

// A cluster of placed blocks outside every city's ring that persisted long
// enough to count as a suburb. Suburbs keep stable ids and are deactivated
// (never erased) so event references stay valid.
struct Suburb {
    uint32_t id{};
    CityId city{invalid_city};
    std::vector<uint32_t> cells; // sorted global micro indices
    uint64_t formed_tick{};
    uint32_t probe{};
    bool active{true};
    uint64_t absent_since_tick{};
};

// F4 tunables. All are documented limits/periods, not silent truncation points.
inline constexpr size_t city_max_cities = 64;
inline constexpr size_t city_max_suburbs = 64;
inline constexpr size_t city_max_candidates = 64;
inline constexpr size_t city_scan_max_cells = 4096;   // one ring component
inline constexpr size_t city_bbox_max_cells = 65536;  // interior flood-fill box
inline constexpr size_t city_dirty_capacity = 4096;
inline constexpr uint64_t city_maintenance_interval = 8;
inline constexpr uint64_t city_abandon_ticks = 96;
inline constexpr size_t suburb_min_blocks = 4;
inline constexpr uint64_t suburb_persist_ticks = 96;
inline constexpr uint64_t suburb_abandon_ticks = 96;

inline constexpr uint16_t clay_node_limit = 1024;
inline constexpr uint8_t clay_required_tool_tier = 1;
// F7 economy bootstrap tunables. Stone outcrops sit on mountain macros, are
// inexhaustible, and unlock the core.kiln blueprint that starts the F6 chain.
inline constexpr uint16_t stone_node_limit = 1024;
inline constexpr uint8_t stone_required_tool_tier = 1;
inline constexpr uint16_t stone_inventory_cap = 999;
inline constexpr uint16_t clay_inventory_cap = 999;
inline constexpr uint16_t clay_per_brick = 2;
inline constexpr uint16_t brick_fire_ticks = 8;
// F6 economy / religion / dialogue tunables.
inline constexpr int32_t economy_min_energy = 55;
inline constexpr uint16_t economy_target_bricks = 8;
inline constexpr uint8_t vision_min_devotion = 50;
inline constexpr uint64_t vision_period = 2048;
inline constexpr uint8_t conversion_doubt_threshold = 50;
inline constexpr uint64_t dialogue_period = 512;
inline constexpr uint16_t dialogue_cooldown_ticks = 64;
// F7 visual interpolation: fraction of a visual leg covered per tick. A leg is
// three ticks, so a move between adjacent metre cells or macro tiles is drawn at
// two intermediate positions. Only rendering advances; the integer cell changes
// on the same tick as before.
inline constexpr float visual_move_speed = 1.f / 3.f;


// F2 content registries. Flat vectors; the integer id is the 1-based index so
// ids are stable for a fixed registration order (built-ins first, then mods in
// load order).
struct BlockType { Id id{}; uint8_t hardness{}; uint8_t required_tool_tier{}; uint32_t material_tag{}; };
struct ToolType { Id id{}; uint8_t tier{}; uint8_t min_quality{}; };

// Built-in action ids live above the dense mod action-id space (mods start at 0)
// so adding them cannot renumber any existing action. F4 only appends new ids.
enum class BuiltinAction : Id { PlaceBlock = 0x80000000u, RemoveBlock = 0x80000001u, Climb = 0x80000002u, GatherClay = 0x80000003u, FireBrick = 0x80000004u, BuildBlock = 0x80000005u, GatherStone = 0x80000006u };

inline constexpr uint8_t block_reach_levels = 1;     // one level above the feet
inline constexpr uint8_t climb_vertical_reach = 2;   // climb/descend up to two levels
inline constexpr uint8_t block_horizontal_reach = 1; // adjacent (incl. diagonal) micro cells

enum class EventType : uint16_t { Gather=1, Move=2, MemoryTransfer=3, Share=4, Conflict=5, FactionFormed=6, FactionJoined=7, Starvation=8, ModError=9, LeaderChanged=10, Birth=11, Death=12, Kill=13, FactionAttack=14, FactionDestroyed=15, Trade=16, Theft=17, Defection=18, FactionCrisis=19, Craft=20, TerritoryChanged=21, Shortage=22, SettlementFounded=23, SettlementGrew=24, SettlementAbandoned=25, FactionDecree=26, Propaganda=27, Migration=28, BlockPlaced=29, BlockRemoved=30, Climbed=31, CityFormed=32, SuburbFormed=33, SuburbAbandoned=34, MayorChanged=35, ClayGathered=36, BrickFired=37, CityAbandoned=38, StructureCompleted=39, Vision=40, FaithChanged=41, Dialogue=42, StoneGathered=43 };
enum class PresenceKind : uint8_t { SnapshotStart, SnapshotAgent, Change };
struct PresenceRecord { uint64_t tick{}; Id agent{invalid_id}; uint32_t generation{}; Id from{invalid_id},to{invalid_id}; PresenceKind kind{PresenceKind::Change}; };
struct Event {
    uint64_t tick{}; uint16_t type{}; Id actor{invalid_id}, subject{invalid_id};
    int32_t value{}; Id origin{invalid_id}; uint16_t x{},y{}; int8_t dx{},dy{};
    uint32_t actor_generation{}, subject_generation{}, other_generation{};
};

class EventLog {
public:
    static constexpr size_t capacity = 131072;
    EventLog();
    EventLog(EventLog&&) noexcept = default;
    EventLog& operator=(EventLog&&) noexcept = default;
    EventLog(const EventLog&) = delete;
    EventLog& operator=(const EventLog&) = delete;
    void push(const Event& e) noexcept;
    size_t size() const noexcept { return size_; }
    const Event& at(size_t oldest_first) const noexcept;
    // Index of the first event with tick >= the argument (size() when none).
    size_t first_at_or_after(uint64_t tick) const noexcept;
    uint64_t dropped() const noexcept { return dropped_; }
    void restore(const Event* events, size_t count, uint64_t dropped) noexcept;
private:
    std::unique_ptr<Event[]> events_;
    size_t begin_{}, size_{};
    uint64_t dropped_{};
};

class World {
public:
    uint64_t seed{}, tick{};
    uint16_t width{map_width}, height{map_height};
    uint16_t region_cols{}, region_rows{};
    std::vector<TerrainKind> terrain;
    WorldGrid grid;
    std::vector<Location> locations;
    std::vector<Edge> edges;
    std::vector<Agent> agents;
    std::vector<Faction> factions;
    // F4 authoritative world state (cities/suburbs/clay are persisted in v4).
    std::vector<ClayNode> clay_nodes;
    // F7 stone outcrops. Derived from mountain terrain (never persisted, never
    // hashed): regenerated by initialize() and by load().
    std::vector<StoneNode> stone_nodes;
    std::vector<City> cities;
    std::vector<Suburb> suburbs;
    std::vector<ConstructionSite> construction_sites;
    EventLog chronicle;
    EventLog lore;
    std::unique_ptr<PresenceRecord[]> presence_history;
    size_t presence_begin{}, presence_count{};
    uint64_t presence_dropped{};

    void initialize(uint64_t seed_value, uint32_t agent_count = 1000, uint16_t world_width = map_width, uint16_t world_height = map_height);
    void step(uint32_t count = 1);
    void add_mod(Mod& mod);
    bool save(const std::filesystem::path& path, std::string& error) const;
    bool load(const std::filesystem::path& path, std::string& error);
    uint32_t population_at(Id location) const noexcept;
    Id region_at(uint16_t x,uint16_t y) const noexcept;
    uint16_t region_x(Id id) const noexcept { return region_cols?uint16_t(id%region_cols):0; }
    uint16_t region_y(Id id) const noexcept { return region_cols?uint16_t(id/region_cols):0; }
    TerrainKind terrain_at(uint16_t x,uint16_t y) const noexcept;
    Id next_region(Id from,Id target) const noexcept;
    size_t living_count() const noexcept { return active_ids_.size(); }
    size_t agent_capacity() const noexcept { return max_agent_slots_; }
    const std::vector<Id>& active_agent_ids() const noexcept { return active_ids_; }
    bool known_resource(Id agent, Id current, Id& location, uint8_t& confidence);
    bool execute_action(Id action,Id actor,Id target,int32_t argument=0);
    // F8 mod intent channel. `fill_agent_view` is an allocation-free snapshot of
    // one agent for intent mods; `dispatch_intent` routes an intent through the
    // same validation as execute_action()/execute_builtin_action(); `events_since`
    // copies (oldest first) up to `capacity` chronicle events with tick >= the
    // given tick. The per-agent hook only runs when a mod supplies intents AND
    // intents were enabled, so untouched runs stay byte-identical.
    void enable_mod_intents(bool on=true) noexcept;
    bool mod_intents_enabled() const noexcept { return mod_intents_enabled_; }
    void fill_agent_view(Id agent,AgentView& out) const noexcept;
    bool dispatch_intent(Id agent,const ActionIntent& intent);
    size_t events_since(uint64_t since_tick,Event* out,size_t capacity) const noexcept;
    // F2 micro construction. Each returns false and writes a human-readable
    // diagnostic (agent id, cell, height, reason) on failure. last_action_error()
    // mirrors the last failure for callers that cannot pass a string.
    bool place_block(Id agent,uint16_t macro_x,uint16_t macro_y,uint8_t micro_x,uint8_t micro_y,Id block_type,std::string* diagnostic=nullptr);
    bool remove_block(Id agent,uint16_t macro_x,uint16_t macro_y,uint8_t micro_x,uint8_t micro_y,std::string* diagnostic=nullptr);
    bool climb(Id agent,uint16_t macro_x,uint16_t macro_y,uint8_t micro_x,uint8_t micro_y,std::string* diagnostic=nullptr);
    uint8_t tool_tier(Id agent) const noexcept;
    // F4 production chain. Both return false and write an explicit diagnostic on
    // failure (agent, cell, node/kiln reason). last_action_error() mirrors it.
    bool gather_clay(Id agent,std::string* diagnostic=nullptr);
    bool fire_brick(Id agent,std::string* diagnostic=nullptr);
    // F7 stone. Gathers from a permanent outcrop on mountain terrain within the
    // same 1 m 3x3 reach as clay; tier-1 tool gated. Returns false with an
    // explicit diagnostic on every rejected precondition.
    bool gather_stone(Id agent,std::string* diagnostic=nullptr);
    // F7 visual interpolation. Re-anchors the drawn position on the agent's
    // authoritative micro cell. Call this after repositioning an agent outside
    // the engine (tests/mods); the engine calls it on spawn, load and migration.
    void sync_agent_visual(Id agent) noexcept;
    // F5 construction. The evaluator picks (or deterministically creates) a
    // pending blueprint site inside the agent's city; build_block performs one
    // step: micro-walk toward the next cell, climb if needed, place one block
    // and consume one brick. Both return false with a diagnostic on failure.
    bool choose_construction_site(Id agent,Id& site_out,std::string* diagnostic=nullptr);
    bool build_block(Id agent,Id site,std::string* diagnostic=nullptr);
    const std::vector<Blueprint>& blueprints() const noexcept { return blueprints_; }
    // F6 faith, visions and dialogue.
    const std::vector<Faith>& faiths() const noexcept { return faiths_; }
    const Faith* faith(FaithId id) const noexcept;
    bool receive_vision(Id agent,FaithId source,std::string* diagnostic=nullptr);
    bool run_dialogue(Id agent,std::string* diagnostic=nullptr);
    bool load_patroll_directory(const std::filesystem::path& directory,std::string* error=nullptr);
    const std::vector<DialogueFragment>& dialogue_fragments() const noexcept { return dialogue_fragments_; }
    const DialogueFragment* dialogue_fragment(Id id) const noexcept;
    const std::vector<std::string>& data_errors() const noexcept { return data_errors_; }
    // F4 mod policy surface. Only "mayor_selection" is invoked today; unknown
    // names return false and push a named diagnostic instead of silently no-op.
    // Called through ModRegistrar::add_policy from Mod::on_register.
    bool register_policy(std::string_view id,PolicyCallback callback);
    const std::vector<std::string>& registered_policies() const noexcept { return policy_names_; }
    bool register_block_type(std::string_view id,uint8_t hardness,uint8_t required_tool_tier,uint32_t material_tag);
    bool register_tool(std::string_view id,uint8_t tier,uint8_t min_quality);
    const std::vector<BlockType>& block_types() const noexcept { return block_types_; }
    const std::vector<ToolType>& tool_types() const noexcept { return tool_types_; }
    std::string_view block_type_name(Id id) const noexcept;
    const std::string& last_action_error() const noexcept { return last_action_error_; }
    Relationship& relationship(Id agent, Id peer) noexcept;
    void record(Event event) noexcept;
    const std::vector<std::string>& mod_errors() const noexcept { return mod_errors_; }
    const std::vector<std::string>& registered_components() const noexcept { return components_; }
    const std::vector<std::string>& registered_actions() const noexcept { return actions_; }
    std::vector<std::string> mod_state(Id agent) const;
    uint64_t state_hash() const noexcept;
    // Separate from state_hash(): the macro simulation contract is unchanged,
    // so state_hash() intentionally excludes the micro layer. grid_hash()
    // covers every micro cell and is what the multi-scale determinism test uses.
    uint64_t grid_hash() const noexcept;
    void record_presence(PresenceRecord record) noexcept;
    void capture_presence_snapshot(uint64_t at_tick) noexcept;
    bool query_presence(Id location,uint64_t start_tick,uint64_t end_tick,std::ostream& out) const;
private:
    std::vector<Mod*> mods_;
    std::vector<uint8_t> mod_enabled_;
    std::vector<std::string> components_, actions_, mod_errors_;
    std::vector<ActionCallback> action_callbacks_;
    std::vector<size_t> action_owners_;
    // F8 intent gate. `mod_intents_enabled_` is the CLI opt-in (--neat);
    // `mod_supplies_intents_` is the derived hot-loop gate (an enabled intent mod
    // is attached) and is the value persisted in snapshot v8.
    bool mod_intents_enabled_{};
    bool mod_supplies_intents_{};
    std::vector<Id> active_ids_, free_slots_, newly_dead_;
    std::vector<BlockType> block_types_;
    std::vector<ToolType> tool_types_;
    std::vector<std::string> block_type_names_, tool_type_names_;
    // F4 policy registry (deterministic registration order, owner for isolation).
    struct PolicyEntry { std::string name; PolicyCallback callback; size_t owner{}; };
    // A block cluster outside every city that may become a suburb after
    // suburb_persist_ticks; `probe` is a cell that must still be built on.
    struct CityCandidate { uint32_t probe{}; uint64_t first_tick{}; };
    std::vector<PolicyEntry> policies_;
    std::vector<std::string> policy_names_;
    Id kiln_block_type_{invalid_id};
    Id brick_block_type_{invalid_id};
    std::vector<Blueprint> blueprints_;
    BlueprintId kiln_blueprint_{invalid_blueprint}; // F7: id of the core.kiln plan
    std::vector<Faith> faiths_;
    std::vector<DialogueFragment> dialogue_fragments_;
    std::vector<std::string> data_errors_;
    std::vector<uint32_t> kiln_cells_; // sorted top-block kiln micro indices (derived)
    bool has_kiln_{};
    std::vector<uint32_t> dirty_cells_;
    std::vector<uint64_t> dirty_bits_; // 1 bit per micro cell, dedup for the queue
    bool city_rescan_pending_{};
    std::vector<CityCandidate> city_candidates_;
    // Reused scan scratch: no steady-state allocation once reserved/allocated.
    std::vector<uint32_t> city_scan_queue_, city_component_, city_interior_, city_flood_queue_;
    std::vector<uint64_t> city_scan_bits_;
    std::vector<uint8_t> city_flood_marks_;
    std::string last_action_error_;
    void register_builtin_content();
    void build_clay_nodes();
    void build_stone_nodes();
    void note_block_dirty(uint32_t micro_index) noexcept;
    // The one city sub-step inside World::step's existing world-update phase.
    void update_city_state();
    void process_dirty_blocks();
    void rebuild_city_state_from_blocks(bool emit_events,bool clear_existing);
    void maintain_city_state();
    void form_city(const std::vector<uint32_t>& cells,const std::vector<uint32_t>& interior,bool emit_events);
    void assign_mayor(City& city,bool force_elect,bool emit_event);
    void candidate_for_component(const std::vector<uint32_t>& component);
    bool city_owns_micro(uint32_t micro_index) const noexcept;
    bool city_territory_has(const City& city,uint16_t macro_x,uint16_t macro_y) const noexcept;
    bool adjacent_kiln(Id agent) const noexcept;
    void register_builtin_blueprints();
    CityId city_of_agent(Id agent) const noexcept;
    // F7: material need of a plan derived from its cell block types (kiln cells
    // cost stone, every other cell costs a brick) plus the hut's minimum batch.
    bool can_afford_blueprint(const Agent& agent,const Blueprint& plan) const noexcept;
    Id create_construction_site(Id agent,CityId city,BlueprintId blueprint,std::string* diagnostic);
    Id next_blueprint_cell(const ConstructionSite& site) const noexcept;
    bool micro_step_towards(Id agent,uint32_t target_cell,std::string* diagnostic);
    uint32_t agent_micro_cell(const Agent& agent) const noexcept;
    void register_builtin_faiths();
    void assign_initial_faith(Agent& agent,uint64_t salt) const noexcept;
    void inherit_faith(Agent& child,const Agent& parent_a,const Agent& parent_b,uint64_t salt) const noexcept;
    bool economy_step(Id agent,std::string* diagnostic);
    // F7 economy bootstrap: with a city but no kiln, gather stone on mountains and
    // build the first core.kiln. Only reached from economy_step, i.e. behind the
    // !cities.empty() / !has_kiln_ gate that keeps golden runs out.
    bool kiln_bootstrap_step(Id agent,std::string* diagnostic);
    bool seek_to_cell(Id agent,uint32_t target_cell,std::string* diagnostic);
    void track_kiln_cell(uint32_t micro_index,bool added);
    void rebuild_kiln_cells();
    uint32_t nearest_kiln_cell(const Agent& agent) const noexcept;
    bool agent_in_city(Id agent) const noexcept;
    bool execute_builtin_action(Id action,Id actor,Id target,int32_t argument);
    size_t max_agent_slots_{10000};
    std::vector<uint32_t> territory_presence_, region_residents_;
    std::vector<uint64_t> region_x_sum_, region_y_sum_;
    std::vector<uint32_t> edge_offsets_;
    std::vector<uint32_t> contact_counts_, contact_offsets_, contact_cursor_, contact_local_;
    std::vector<Id> contact_ids_;
    Id spawn_agent(const Agent& newborn,Id parent_a,Id parent_b);
    void kill_agent(Id id,EventType cause,Id killer=invalid_id);
    void compact_population();
    bool try_birth(Id parent_a,Id parent_b,uint64_t social_roll);
};

// Shared, inlineable reach check used by PlaceBlock/RemoveBlock every
// construction tick. It is a pure read of the agent + 3x3 neighbourhood, so it
// never allocates and never mutates. Horizontal reach is one micro cell
// (including diagonals); vertical reach is one level above the agent's feet, or
// up to the highest surface in the neighbouring cells (working from the side).
inline bool agent_can_place_at(const World& world,const Agent& agent,uint16_t macro_x,uint16_t macro_y,
                               uint8_t micro_x,uint8_t micro_y,uint8_t target_level) noexcept {
    if(world.grid.empty()||macro_x>=world.grid.width()||macro_y>=world.grid.height())return false;
    if(micro_x>=micro_per_macro_axis||micro_y>=micro_per_macro_axis)return false;
    const int ax=int(agent.x)*micro_per_macro_axis+int(agent.micro_x);
    const int ay=int(agent.y)*micro_per_macro_axis+int(agent.micro_y);
    const int tx=int(macro_x)*micro_per_macro_axis+int(micro_x);
    const int ty=int(macro_y)*micro_per_macro_axis+int(micro_y);
    int dx=ax-tx;if(dx<0)dx=-dx;
    int dy=ay-ty;if(dy<0)dy=-dy;
    if(dx>block_horizontal_reach||dy>block_horizontal_reach)return false;
    int reach=int(agent.position_height)+int(block_reach_levels);
    const int full_w=int(world.grid.width())*micro_per_macro_axis;
    const int full_h=int(world.grid.height())*micro_per_macro_axis;
    for(int oy=-int(block_horizontal_reach);oy<=int(block_horizontal_reach);++oy) {
        for(int ox=-int(block_horizontal_reach);ox<=int(block_horizontal_reach);++ox) {
            if(ox==0&&oy==0)continue;
            const int wx=tx+ox,wy=ty+oy;
            if(wx<0||wy<0||wx>=full_w||wy>=full_h)continue;
            const uint32_t mi=WorldGrid::macro_index(uint16_t(wx/micro_per_macro_axis),uint16_t(wy/micro_per_macro_axis),world.grid.width());
            const MicroCell& cell=world.grid.micro_at(mi,uint16_t(wx%micro_per_macro_axis),uint16_t(wy%micro_per_macro_axis));
            const int surface=int(micro_surface_height(cell));
            if(surface>reach)reach=surface;
        }
    }
    return int(target_level)<=reach;
}

uint64_t mix64(uint64_t x) noexcept;
std::string agent_name(uint64_t seed, Id id);
std::string agent_name(uint64_t seed, Id id,uint32_t generation);
std::string location_name(uint64_t seed, Id id);
std::string faction_name(uint64_t seed, Id id);
std::string city_name(uint64_t seed, CityId id);
std::string resource_name(ResourceKind kind);
std::string_view item_name(ItemKind kind) noexcept;
std::string_view terrain_name(TerrainKind kind) noexcept;
char terrain_glyph(TerrainKind kind) noexcept;
}
