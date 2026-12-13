# Mod API

The engine exposes a small C++20 extension boundary in `include/sim/mod_api.hpp`. A mod may register components and actions, observe initialization/ticks/events, and provide one intent per agent when it opts in.

```cpp
class ExampleMod final : public sim::Mod {
public:
  std::string_view name() const noexcept override { return "example.mod"; }
  void on_register(sim::ModRegistrar& registrar) override {
    registrar.add_component("example.mod.state");
  }
  void on_init(sim::World&) override {}
  void on_tick(sim::World&, uint64_t) override {}
  void on_event(sim::World&, const sim::Event&) override {}
  bool supplies_intents() const noexcept override { return true; }
  bool on_agent_tick(sim::World&, uint32_t id, const sim::AgentView& view,
                     sim::ActionIntent& out) override {
    (void)id; (void)view; (void)out;
    return false;
  }
};
```

`AgentView` contains only POD values: agent ID/tick/position, HP and energy ratios, perception, local terrain/block state, energy gradients, nearest energy/battery/generator/breakable cell IDs, and nearby-agent/threat signals. An intent is `{action, target, argument}`. Built-in action IDs are the `sim::Action` enum values. Registered callbacks receive IDs beginning at `0x10000`; `target` is a flat cell index or agent ID according to the action.

The engine calls `on_agent_tick` for live agents in ID order when `supplies_intents()` is true. Keep per-agent hook work allocation-free and deterministic. Use only `world.seed`, ticks, IDs, and `sim::mix64` for reproducible choices. Register mods in a fixed order because registration order participates in action IDs and mod-state hashing.

The dynamic loader reads `mod.toml` manifests with `id`, `version`, `api_version`, and `library` keys. Native libraries export:

```cpp
extern "C" sim::Mod* sim_create_mod_v1();
extern "C" void sim_destroy_mod_v1(sim::Mod*);
```

The sample `mods/neat_brain` still targets the previous engine and is not built by P1; it will be adapted to this observation/action surface in P2.
