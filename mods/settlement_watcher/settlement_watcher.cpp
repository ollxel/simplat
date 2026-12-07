#include "sim/engine.hpp"
#include <istream>
#include <ostream>
#include <vector>

namespace sim {
// Practical example mod: tracks settlement growth, exposes settlement knowledge
// to agents through the known_resource hook, registers an inspectable component
// and an observe action. Uses only the public Mod API and no hardcoded engine
// internals beyond documented fields.
class SettlementWatcherMod final : public Mod {
    // Per-settlement highest announced tier (0 = not yet tracked).
    std::vector<uint8_t> announced_;

public:
    std::string_view name() const noexcept override { return "sim.settlement_watcher"; }

    void on_register(ModRegistrar& registrar) override {
        registrar.add_component("sim.settlement_watcher.tracked");
        registrar.add_action("sim.settlement_watcher.observe",
            [](World& world, uint32_t, uint32_t target, int32_t) {
                if (target >= world.locations.size()) return;
                const auto& loc = world.locations[target];
                if (!loc.settlement_level) return;
                world.record({world.tick, uint16_t(EventType::SettlementGrew),
                    loc.faction_owner < world.factions.size() ? world.factions[loc.faction_owner].leader : invalid_id,
                    Id(target), int32_t(loc.settlement_level), Id(target),
                    loc.settlement_x, loc.settlement_y, 0, 0});
            });
    }

    void on_attach(World& world, uint32_t) override {
        announced_.assign(world.locations.size(), 0);
    }

    void on_tick(World& world, uint64_t tick) override {
        // Deterministic, allocation-free per-tick watch: announce newly grown
        // settlements. Uses only stack scalars and the pre-sized announced_
        // vector sized in on_attach (no per-tick heap allocation).
        for (Id id = 0; id < world.locations.size(); ++id) {
            const auto& loc = world.locations[id];
            if (!loc.settlement_level) continue;
            const uint8_t prev = announced_[id];
            if (loc.settlement_level > prev) {
                announced_[id] = loc.settlement_level;
                world.record({tick, uint16_t(EventType::SettlementGrew),
                    loc.faction_owner < world.factions.size() ? world.factions[loc.faction_owner].leader : invalid_id,
                    id, int32_t(loc.settlement_level), id, loc.settlement_x, loc.settlement_y, 0, 0});
            }
        }
    }

    // Knowledge hook: hint any tracked settlement other than the current region
    // so agents can learn about population centers through mod-provided memory.
    bool known_resource(uint32_t agent, uint32_t current, uint32_t& location,
                        uint8_t& confidence) const override {
        (void)agent;
        if (current >= announced_.size()) return false;
        for (Id id = 0; id < (Id)announced_.size(); ++id) {
            if (announced_[id] && id != (Id)current) {
                location = uint32_t(id);
                confidence = 45; // moderate confidence: a rumor, not a guarantee
                return true;
            }
        }
        return false;
    }

    void inspect_agent(const World& world, uint32_t agent, std::ostream& out) const override {
        (void)agent;
        out << "settlement_watcher: tracked settlements:\n";
        bool first = true;
        for (Id id = 0; id < (Id)announced_.size(); ++id) {
            if (announced_[id]) {
                if (!first) out << "; ";
                first = false;
                out << location_name(world.seed, id) << " tier=" << unsigned(announced_[id]);
            }
        }
        if (first) out << "  none yet";
    }

    uint64_t state_hash() const noexcept override {
        uint64_t h = 0x77617463686572ULL; // "watchr"
        for (auto v : announced_) h = mix64(h ^ v);
        return h;
    }

    void save_state(std::ostream& out) const override {
        out << announced_.size() << '\n';
        for (auto v : announced_) out << int(v) << '\n';
    }

    bool load_state(std::istream& in) override {
        size_t n{}; if (!(in >> n) || n > 1000000) return false;
        announced_.assign(n, 0);
        for (auto& v : announced_) { int x{}; if (!(in >> x)) return false; v = uint8_t(x); }
        return true;
    }
};

}  // namespace sim

extern "C" sim::Mod* sim_create_mod_v1() { return new sim::SettlementWatcherMod(); }
extern "C" void sim_destroy_mod_v1(sim::Mod* mod) { delete mod; }
