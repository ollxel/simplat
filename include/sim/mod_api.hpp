#pragma once
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <string_view>

namespace sim {
class World;
using ActionCallback=std::function<void(World&,uint32_t actor,uint32_t target,int32_t argument)>;

class ModRegistrar {
public:
    virtual ~ModRegistrar() = default;
    virtual bool add_component(std::string_view namespaced_id) = 0;
    virtual bool add_action(std::string_view namespaced_id,ActionCallback callback) = 0;
};

// Stable, deliberately small extension boundary. Mods run in deterministic load order
// and may only mutate the world through documented hook methods.
class Mod {
public:
    virtual ~Mod() = default;
    virtual std::string_view name() const noexcept = 0;
    virtual void on_register(ModRegistrar&) {}
    virtual void on_attach(World&, uint32_t) {}
    virtual void on_birth(World&,uint32_t child,uint32_t parent_a,uint32_t parent_b) { (void)child; (void)parent_a; (void)parent_b; }
    virtual void on_death(World&,uint32_t agent) { (void)agent; }
    virtual void on_tick(World& world, uint64_t tick) = 0;
    virtual bool known_resource(uint32_t agent, uint32_t current, uint32_t& location, uint8_t& confidence) const { (void)agent; (void)current; (void)location; (void)confidence; return false; }
    virtual void inspect_agent(const World& world,uint32_t agent,std::ostream& out) const { (void)world; (void)agent; (void)out; }
    virtual uint64_t state_hash() const noexcept { return 0; }
    virtual void save_state(std::ostream&) const {}
    virtual bool load_state(std::istream&) { return true; }
};
}
