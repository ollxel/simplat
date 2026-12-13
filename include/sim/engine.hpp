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
  uint16_t nutrient_regen_period{32};
  uint16_t base_metabolism_period{2};
  uint16_t birth_energy_cost{600};
  uint16_t wall_build_cost{220};
  uint16_t battery_build_cost{500};
  uint16_t generator_build_cost{800};
  uint16_t generator_output_per_tick{8};
  uint16_t generator_contribution{400};
  uint16_t build_cooldown_ticks{60};
  uint16_t birth_cooldown_ticks{360};
  uint16_t gestation_ticks{80};
  uint16_t transfer_rate{200};
  uint16_t battery_capacity{5000};
  uint16_t generator_capacity{5000};
  uint16_t wall_hp{200};
};

struct EnergyLedger {
  uint64_t initial_agent_energy{}, initial_nutrient_energy{}, agent_ticks{}, observed_ticks{};
  uint64_t natural_regen{}, generator_output{};
  uint64_t metabolism_spent{}, idle_metabolism_spent{}, active_metabolism_spent{};
  uint64_t movement_spent{}, attack_spent{}, attack_loot_transferred{}, break_spent{}, structure_energy_dissipated{};
  uint64_t wall_build_spent{}, battery_build_spent{}, generator_build_spent{};
  uint64_t reproduction_cost{}, birth_energy_issued{}, failed_birth_energy{};
  uint64_t death_energy_returned{}, death_energy_lost{};
  uint64_t harvested{}, shared{}, battery_deposited{}, battery_withdrawn{}, generator_withdrawn{};
  uint64_t moves{}, harvest_actions{}, attacks{}, shares{}, divisions{}, builds{}, transfers{}, breaks{};
  uint64_t successful_actions{}, failed_actions{}, idle_actions{};
  std::array<uint64_t,9> action_counts{};
};
enum class Action : uint8_t { None, Move, Harvest, Attack, Share, Divide, Build, Transfer, Break };
enum class EventType : uint16_t { Harvest=1, Move, Transfer, Build, Break, Attack, Birth, Death, ModError, Kill, GeneratorCompleted, BatteryBreached, EnergyMilestone, GeneratorDeposit, Share, WallBuilt, BatteryBuilt, GeneratorContribution, CosmicNeutrino, NeatGeneration, AgentAction, SpeciesCreated, SpeciesExtinction, GenomeFingerprintLow, GenomeFingerprintHigh, EnergyFlow };
struct Event { uint64_t tick{}; EventType type{}; Id actor{invalid_id}, subject{invalid_id}; uint32_t cell{}; int32_t value{}; uint32_t clan{}; };

class EventLog {
public:
  explicit EventLog(size_t capacity=default_event_capacity);
  void push(Event event) noexcept;
  size_t size() const noexcept { return size_; }
  size_t capacity() const noexcept { return capacity_; }
  void grow(size_t capacity);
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
  bool can_build_wall(uint32_t target) const noexcept;
  uint32_t battery_structure_count() const noexcept { return battery_structures_; }
  uint32_t generator_structure_count() const noexcept { return generator_structures_; }
  uint32_t wall_structure_count() const noexcept { return wall_structures_; }
  uint32_t wall_structure_limit() const noexcept { return uint32_t(std::max<size_t>(4,cells.size()/512)); }
  uint16_t ecology_window_ticks() const noexcept { return ecology_window_count_; }
  const EnergyLedger& energy_ledger() const noexcept { return energy_ledger_; }
  uint64_t first_population_cap_tick() const noexcept { return first_population_cap_tick_; }
  void enable_forensic_capture(uint64_t ticks);
  uint32_t battery_structure_limit() const noexcept { return uint32_t(std::max<size_t>(2,cells.size()/512)); }
  uint32_t generator_structure_limit() const noexcept { return uint32_t(std::max<size_t>(2,cells.size()/1024)); }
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
  uint32_t wall_structures_{};
  uint32_t living_agents_{};
  EnergyLedger energy_ledger_{};
  uint64_t first_population_cap_tick_{UINT64_MAX};
  bool forensic_capture_{};
  static constexpr size_t ecology_window_size_ = 512;
  std::array<uint64_t,ecology_window_size_> ecology_source_samples_{};
  std::array<int64_t,ecology_window_size_> ecology_burn_samples_{};
  std::array<uint32_t,ecology_window_size_> ecology_population_samples_{};
  uint64_t ecology_window_sources_{}, ecology_window_agent_ticks_{};
  int64_t ecology_window_burn_{};
  uint16_t ecology_window_cursor_{}, ecology_window_count_{};
  Cell invalid_cell_{};
  bool occupancy_ready_{};
  void tick_once() noexcept;
  void kill(Id id,Id killer=invalid_id) noexcept;
  void spawn(Id parent_a, Id parent_b) noexcept;
};

uint64_t mix64(uint64_t value) noexcept;
}
