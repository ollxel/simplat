#pragma once
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <string_view>

namespace sim {
class World;
using ActionCallback=std::function<void(World&,uint32_t actor,uint32_t target,int32_t argument)>;
// F4 policy hook. The engine pre-seeds `choice` with its deterministic answer;
// a callback returns true to accept/replace it, false to leave the engine rule.
// `context` is the policy-specific subject (for "mayor_selection" it is the
// CityId) and `policy` is the registered policy name.
using PolicyCallback=std::function<bool(World&,std::string_view policy,uint32_t context,uint32_t& choice)>;

// F8: allocation-free, read-only snapshot of one agent handed to intent mods.
// Plain POD on purpose (no engine types, no strings) so the extension boundary
// stays stable and a mod needs no access to World internals to decide.
struct AgentView {
    uint32_t id{~0u};
    uint32_t location{~0u};     // macro region id
    uint32_t city{~0u};         // CityId, ~0u when the agent is not in a city
    uint32_t destination{~0u};  // current travel destination, ~0u when idle
    uint64_t tick{};
    uint16_t x{}, y{};          // macro coordinates
    int32_t energy{};
    uint16_t clay{}, brick{}, stone{};
    uint16_t inventory[4]{};    // ResourceKind order: Food, Ore, Timber, Herbs
    uint8_t faith{255};         // 255 = non-believer
    uint8_t devotion{}, doubt{}, short_goal{}, tool_tier{};
};

// F8: one action a mod asks the engine to perform for an agent this tick.
// `~0u` means "no intent"; any other id is validated by World::dispatch_intent
// exactly like a caller of execute_action().
struct ActionIntent {
    uint32_t action{~0u};
    uint32_t target{~0u};
    int32_t argument{};
};

class ModRegistrar {
public:
    virtual ~ModRegistrar() = default;
    virtual bool add_component(std::string_view namespaced_id) = 0;
    virtual bool add_action(std::string_view namespaced_id,ActionCallback callback) = 0;
    // F2 additive content hooks. IDs are assigned in registration order after
    // the deterministic built-ins, so mod load order still fully determines ids.
    virtual bool register_block_type(std::string_view namespaced_id,uint8_t hardness,uint8_t required_tool_tier,uint32_t material_tag) = 0;
    virtual bool register_tool(std::string_view namespaced_id,uint8_t tier,uint8_t min_quality) = 0;
    // F4 additive policy hook. Only "mayor_selection" is invoked today; an
    // unknown policy name is rejected with a named diagnostic (not a silent
    // no-op). Additive virtual: mod-API version stays 1, source compatible.
    virtual bool add_policy(std::string_view namespaced_id,PolicyCallback callback) = 0;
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
    // F8 additive intent hook. Default is inert. The engine calls it once per
    // agent per tick only for mods that report supplies_intents() and only when
    // the world enabled mod intents (CLI `--neat`). Return true with `intent`
    // filled to ask World::dispatch_intent; a false return or a rejected intent
    // falls through to the engine's own decision logic.
    virtual bool supplies_intents() const noexcept { return false; }
    virtual bool on_agent_tick(World&, uint32_t agent, const AgentView&, ActionIntent&) { (void)agent; return false; }
    virtual bool known_resource(uint32_t agent, uint32_t current, uint32_t& location, uint8_t& confidence) const { (void)agent; (void)current; (void)location; (void)confidence; return false; }
    virtual void inspect_agent(const World& world,uint32_t agent,std::ostream& out) const { (void)world; (void)agent; (void)out; }
    virtual uint64_t state_hash() const noexcept { return 0; }
    virtual void save_state(std::ostream&) const {}
    virtual bool load_state(std::istream&) { return true; }
};
}
