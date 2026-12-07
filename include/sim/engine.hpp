#pragma once
#include "sim/mod_api.hpp"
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
constexpr uint16_t map_width = 128;
constexpr uint16_t map_height = 48;
constexpr uint16_t region_size = 16;
constexpr size_t max_regions = 65536;
constexpr size_t presence_history_capacity = 1048576;
enum class TerrainKind : uint8_t { Plains, Forest, Mountain, River, Ford, OreVein, HerbGrove };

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
    uint64_t rng{};
};
struct Faction { Id id{}, leader{invalid_id}; uint32_t member_count{}; uint16_t stability{700}, crisis_cooldown{}, raid_cooldown{}, decree_cooldown{}; uint8_t specialty{}, decree{}; bool active{true}; std::array<uint32_t,resource_kind_count> pooled{}; std::vector<uint64_t> territory; };
enum class EventType : uint16_t { Gather=1, Move=2, MemoryTransfer=3, Share=4, Conflict=5, FactionFormed=6, FactionJoined=7, Starvation=8, ModError=9, LeaderChanged=10, Birth=11, Death=12, Kill=13, FactionAttack=14, FactionDestroyed=15, Trade=16, Theft=17, Defection=18, FactionCrisis=19, Craft=20, TerritoryChanged=21, Shortage=22, SettlementFounded=23, SettlementGrew=24, SettlementAbandoned=25, FactionDecree=26, Propaganda=27, Migration=28 };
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
    std::vector<Location> locations;
    std::vector<Edge> edges;
    std::vector<Agent> agents;
    std::vector<Faction> factions;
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
    Relationship& relationship(Id agent, Id peer) noexcept;
    void record(Event event) noexcept;
    const std::vector<std::string>& mod_errors() const noexcept { return mod_errors_; }
    const std::vector<std::string>& registered_components() const noexcept { return components_; }
    const std::vector<std::string>& registered_actions() const noexcept { return actions_; }
    std::vector<std::string> mod_state(Id agent) const;
    uint64_t state_hash() const noexcept;
    void record_presence(PresenceRecord record) noexcept;
    void capture_presence_snapshot(uint64_t at_tick) noexcept;
    bool query_presence(Id location,uint64_t start_tick,uint64_t end_tick,std::ostream& out) const;
private:
    std::vector<Mod*> mods_;
    std::vector<uint8_t> mod_enabled_;
    std::vector<std::string> components_, actions_, mod_errors_;
    std::vector<ActionCallback> action_callbacks_;
    std::vector<size_t> action_owners_;
    std::vector<Id> active_ids_, free_slots_, newly_dead_;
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

uint64_t mix64(uint64_t x) noexcept;
std::string agent_name(uint64_t seed, Id id);
std::string agent_name(uint64_t seed, Id id,uint32_t generation);
std::string location_name(uint64_t seed, Id id);
std::string faction_name(uint64_t seed, Id id);
std::string resource_name(ResourceKind kind);
std::string_view item_name(ItemKind kind) noexcept;
std::string_view terrain_name(TerrainKind kind) noexcept;
char terrain_glyph(TerrainKind kind) noexcept;
}
