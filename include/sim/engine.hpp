#pragma once

#include "sim/mod_api.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace sim {
using Id = uint32_t;
inline constexpr Id invalid_id = UINT32_MAX;
inline constexpr uint16_t map_width = 256, map_height = 256;
inline constexpr uint32_t max_agents = 100000;
inline constexpr uint32_t default_event_capacity = 131072;

enum class Terrain : uint8_t { Ground, Bush, Tree, Boulder, Water };
// Kept as a snapshot parser compatibility type; new worlds have no placed blocks.
enum class BlockType : uint8_t { Empty, Wall, Battery, Generator };
struct Cell {
  Terrain terrain{Terrain::Ground};
  uint16_t obstacle_hp{};
  uint32_t energy{};
  uint8_t fertility{};
  BlockType block{BlockType::Empty};
  uint16_t block_hp{};
  uint16_t generator_progress{};
  uint8_t generator_active{};
  uint32_t block_energy{};
};
struct SimulationParameters {
  uint16_t nutrient_regen_period{8};
  uint16_t base_metabolism_period{2};
  uint16_t birth_energy_cost{600};
  uint16_t wall_build_cost{120};
  uint16_t battery_build_cost{500};
  uint16_t generator_build_cost{800};
  uint16_t generator_output_per_tick{2};
  uint16_t generator_contribution{400};
  uint16_t build_cooldown_ticks{60};
  uint16_t birth_cooldown_ticks{360};
  uint16_t gestation_ticks{80};
  uint16_t transfer_rate{200};
  uint16_t battery_capacity{5000};
  uint16_t generator_capacity{5000};
  uint16_t wall_hp{200};
};
enum class Action : uint8_t { None, Move, Harvest, Attack, Share, Divide, Build, Transfer, Break };
enum class EventType : uint16_t { Harvest=1, Move, Transfer, Build, Break, Attack, Birth, Death, ModError, Kill, GeneratorCompleted, BatteryBreached, EnergyMilestone, GeneratorDeposit, Share, WallBuilt, BatteryBuilt, GeneratorContribution, CosmicNeutrino };
struct Event { uint64_t tick{}; EventType type{}; Id actor{invalid_id}, subject{invalid_id}; uint32_t cell{}; int32_t value{}; };

class EventLog {
public:
  explicit EventLog(size_t capacity=default_event_capacity);
  void push(Event event) noexcept;
  size_t size() const noexcept { return size_; }
  const Event& at(size_t oldest_first) const noexcept;
  uint64_t dropped() const noexcept { return dropped_; }
  void restore(const Event* events,size_t count,uint64_t dropped) noexcept;
  void clear() noexcept { begin_=size_=0; dropped_=0; }
private:
  std::unique_ptr<Event[]> data_;
  size_t capacity_{}, begin_{}, size_{};
  uint64_t dropped_{};
};

class World {
public:
  uint64_t seed{}, tick{};
  uint64_t weight_seed{UINT64_MAX};
  uint16_t width{map_width}, height{map_height};
  SimulationParameters parameters{};
  std::vector<Cell> cells;
  // Flat SoA agent storage. All arrays are fixed-size after initialize().
  std::vector<int32_t> pos_x, pos_y, hp, max_hp, energy, max_energy, strength;
  std::vector<uint8_t> perception_radius, sex, repro_flag, alive;
  std::vector<uint32_t> clan_id;
  std::vector<uint16_t> gestation_timer;
  std::vector<uint16_t> build_cooldown, birth_cooldown;
  std::vector<uint32_t> pending_child_genome_idx;
  std::vector<uint64_t> birth_tick;
  EventLog chronicle;

  World();
  void initialize(uint64_t seed_value, uint32_t agent_count=1000,
                  uint16_t world_width=map_width, uint16_t world_height=map_height);
  void step(uint32_t count=1);
  void add_mod(Mod& mod);
  bool dispatch_intent(Id agent, const ActionIntent& intent) noexcept;
  bool submit_intent(Id agent,const ActionIntent& intent) noexcept { return dispatch_intent(agent,intent); }
  void fill_agent_view(Id agent, AgentView& view) const noexcept;
  bool save(const std::filesystem::path& path, std::string& error) const;
  bool load(const std::filesystem::path& path, std::string& error);
  uint64_t state_hash() const noexcept;
  size_t living_count() const noexcept;
  size_t agent_capacity() const noexcept { return alive.size(); }
  size_t events_since(uint64_t since_tick, Event* out, size_t capacity) const noexcept;
  const Cell& cell(int32_t x, int32_t y) const noexcept;
  Cell& cell(int32_t x, int32_t y) noexcept;
  bool inside(int32_t x, int32_t y) const noexcept;
  bool cell_occupied(uint32_t cell_index) const noexcept;
  uint32_t carrying_capacity() const noexcept;
  bool register_component(std::string_view id);
  bool register_action(std::string_view id, ActionCallback callback);
  void record(Event event) noexcept;
  const std::vector<std::string>& registered_components() const noexcept { return components_; }
  const std::vector<std::string>& registered_actions() const noexcept { return actions_; }
  const std::vector<std::string>& mod_errors() const noexcept { return mod_errors_; }
  void inspect_mods(Id agent,std::ostream& out) const;
  void log_mods(std::ostream& out) const;
  void write_web_mods_json(std::ostream& out) const;
  void write_web_agent_json(Id agent,std::ostream& out) const;
  bool can_build_structure(BlockType type,uint32_t target) const noexcept;
  uint32_t battery_structure_count() const noexcept { return battery_structures_; }
  uint32_t generator_structure_count() const noexcept { return generator_structures_; }
  uint32_t battery_structure_limit() const noexcept { return uint32_t(std::max<size_t>(2,cells.size()/512)); }
  uint32_t generator_structure_limit() const noexcept { return uint32_t(std::max<size_t>(1,cells.size()/4096)); }
private:
  std::vector<Mod*> mods_;
  std::vector<std::string> components_, actions_, mod_errors_;
  std::vector<ActionCallback> action_callbacks_;
  std::vector<ActionIntent> intents_;
  std::vector<uint8_t> has_intent_;
  std::vector<Id> occupancy_;
  uint32_t configured_initial_agents_{};
  uint64_t fertility_mass_{};
  uint32_t active_generators_{};
  uint32_t battery_structures_{};
  uint32_t generator_structures_{};
  uint32_t living_agents_{};
  Cell invalid_cell_{};
  bool occupancy_ready_{};
  void tick_once() noexcept;
  void kill(Id id,Id killer=invalid_id) noexcept;
  void spawn(Id parent_a, Id parent_b) noexcept;
};

uint64_t mix64(uint64_t value) noexcept;
}
