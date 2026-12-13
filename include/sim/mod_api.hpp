#pragma once
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <ostream>
#include <string_view>
namespace sim {
class World;
using ActionCallback=std::function<void(World&,uint32_t,uint32_t,int32_t)>;
using PolicyCallback=std::function<bool(World&,std::string_view,uint32_t,uint32_t&)>;
struct AgentView {
  uint32_t id{~0u}; uint64_t tick{}; int32_t x{},y{},hp{},max_hp{},energy{},max_energy{};
  uint32_t clan_id{};
  uint8_t perception_radius{}; uint32_t nearby_energy{};
  uint32_t nearest_agent{~0u};
  uint32_t nearest_adjacent_agent{~0u}, compatible_partner{~0u};
  int32_t energy_gradient_x{},energy_gradient_y{};
  uint16_t nearest_agent_distance{UINT16_MAX};
  uint16_t nearby_agents{},nearby_threats{};
  uint16_t nearby_allies{},nearby_enemies{};
  uint16_t nearest_ally_distance{UINT16_MAX},nearest_enemy_distance{UINT16_MAX};
  uint32_t nearest_ally{~0u},nearest_enemy{~0u};
  uint32_t nearest_energy_cell{~0u};
  uint32_t nearest_battery_cell{~0u}, nearest_generator_cell{~0u};
  uint32_t nearest_battery_energy{}, nearest_generator_energy{};
  uint16_t nearest_battery_distance{UINT16_MAX}, nearest_generator_distance{UINT16_MAX};
  uint16_t nearby_blocks{};
  uint8_t open_exits{};
  uint8_t terrain{};
  uint8_t fertility{};
};
struct ActionIntent {
  uint32_t action{}; uint32_t target{~0u}; int32_t argument{};
};
struct Event;
class ModRegistrar {
public:
  virtual ~ModRegistrar()=default;
  virtual bool add_component(std::string_view)=0;
  virtual bool add_action(std::string_view,ActionCallback)=0;
};
class Mod {
public:
  virtual ~Mod()=default;
  virtual std::string_view name() const noexcept=0;
  virtual void on_register(ModRegistrar&) {}
  virtual void on_init(World&) {}
  virtual void on_attach(World&,uint32_t) {}
  virtual void on_event(World&,const Event&) {}
  virtual void inspect_agent(const World&,uint32_t,std::ostream&) const {}
  virtual void on_birth(World&,uint32_t,uint32_t,uint32_t) {}
  virtual void on_death(World&,uint32_t) {}
  virtual void on_tick(World&,uint64_t)=0;
  virtual bool supplies_intents() const noexcept { return false; }
  virtual bool on_agent_tick(World&,uint32_t,const AgentView&,ActionIntent&) { return false; }
  virtual void on_action_result(World&,uint32_t,uint32_t,bool) {}
  virtual uint64_t state_hash() const noexcept { return 0; }
  virtual void log_summary(std::ostream&) const {}
  // Optional JSON fragment for observation clients; called outside tick().
  virtual void write_web_snapshot(const World&, std::ostream& out) const { out << "{}"; }
  virtual void write_web_agent_json(const World&,uint32_t,std::ostream& out) const { out << "{}"; }
  virtual void save_state(std::ostream&) const {}
  virtual bool load_state(std::istream&) { return true; }
};
}
