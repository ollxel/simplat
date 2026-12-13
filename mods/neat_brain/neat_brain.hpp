#pragma once
// F8: deterministic NEAT brain exposed as a mod. The genome/speciation code is
// kept free of World state so tests can exercise it directly; NeatBrainMod is a
// thin adapter over the F8 intent API (AgentView in, ActionIntent out).
#include "sim/engine.hpp"
#include <cstdint>
#include <iosfwd>
#include <string_view>
#include <vector>

namespace sim {
namespace neat {

inline constexpr size_t input_count = 40;
inline constexpr size_t output_count = 13;
inline constexpr size_t behavior_count = 14; // final diagnostic bucket is implicit idle
inline constexpr uint32_t bias_node = uint32_t(input_count);
inline constexpr uint32_t first_output_node = bias_node + 1;
inline constexpr uint32_t first_hidden_node = first_output_node + uint32_t(output_count);
inline constexpr float compatibility_threshold = 0.9f;
inline constexpr uint64_t evolution_period = 360;
inline constexpr size_t max_genome_nodes = 80;
inline constexpr size_t max_genome_connections = 192;
inline constexpr size_t visit_history_size = 32;

enum class NodeType : uint8_t { Input = 0, Bias = 1, Output = 2, Hidden = 3 };
struct Node { uint32_t id{}; NodeType type{NodeType::Hidden}; };
struct Connection { uint32_t from{}; uint32_t to{}; uint32_t innovation{}; float weight{}; bool enabled{true}; };

struct Genome {
    std::vector<Node> nodes;
    std::vector<Connection> connections; // sorted by (to, from)
    float fitness{};
    uint32_t generation{1};
    uint32_t species{};
    uint64_t hash() const noexcept;
    bool valid() const noexcept;
};

struct Rng {
    uint64_t state{};
    uint64_t next() noexcept;
    float uniform() noexcept;      // [0, 1)
    float signed_unit() noexcept;  // [-1, 1)
    uint32_t below(uint32_t bound) noexcept;
};

Rng make_rng(uint64_t seed) noexcept;
uint64_t rng_seed_for(uint64_t world_seed, uint32_t agent, uint32_t generation) noexcept;

Genome make_genome(Rng& rng);
uint64_t genome_hash(const Genome& genome) noexcept;
void sort_connections(Genome& genome);
bool valid_genome(const Genome& genome) noexcept;
bool mutate(Genome& genome, Rng& rng, uint32_t& next_node, uint32_t& next_innovation,
            float weight_rate = 0.8f, float weight_step = 0.5f,
            float node_rate = 0.03f, float link_rate = 0.05f);
Genome crossover(const Genome& a, const Genome& b, Rng& rng);
float compatibility(const Genome& a, const Genome& b) noexcept;
void evaluate(const Genome& genome, const float* inputs, size_t input_size,
              float* outputs, std::vector<float>& scratch);
std::vector<uint32_t> speciate(const std::vector<const Genome*>& genomes,
                               float threshold = compatibility_threshold);

// The mod. Opt-in: it only supplies intents when the world enabled mod intents
// (CLI `--neat`) before the mod was attached, so every default run is inert.
class NeatBrainMod final : public Mod {
public:
    std::string_view name() const noexcept override { return "sim.neat_brain"; }
    bool supplies_intents() const noexcept override { return true; }
    void on_register(ModRegistrar& registrar) override;
    void on_attach(World& world, uint32_t count) override;
    void on_tick(World& world, uint64_t tick) override;
    void on_event(World& world,const Event& event) override;
    void on_action_result(World& world,uint32_t agent,uint32_t action,bool succeeded) override;
    bool on_agent_tick(World& world, uint32_t agent, const AgentView& view, ActionIntent& intent) override;
    void on_death(World& world, uint32_t agent) override;
    void on_birth(World& world, uint32_t child, uint32_t parent_a, uint32_t parent_b) override;
    void inspect_agent(const World& world, uint32_t agent, std::ostream& out) const override;
    void log_summary(std::ostream& out) const override;
    void write_web_snapshot(const World& world, std::ostream& out) const override;
    void write_web_agent_json(const World& world,uint32_t agent,std::ostream& out) const override;
    uint64_t state_hash() const noexcept override;
    void save_state(std::ostream& out) const override;
    bool load_state(std::istream& in) override;

    bool enabled() const noexcept { return enabled_; }
    size_t population() const noexcept { return genomes_.size(); }
    const Genome& genome(uint32_t agent) const { return genomes_[agent]; }
    size_t species_count() const noexcept { return active_species_count_; }
    uint32_t generation() const noexcept { return generation_; }

private:
    static const char* action_name(uint8_t action) noexcept;
    static void reserve_genome(Genome& genome);
    static void copy_genome(const Genome& source,Genome& target);
    void choose_intent(World& world,uint32_t agent,const AgentView& view,ActionIntent& intent,size_t output);
    void evolve(World& world);
    void maybe_cosmic_neutrino(World& world) noexcept;

    std::vector<Genome> genomes_;
    std::vector<float> scratch_;
    std::vector<uint8_t> last_action_;
    std::vector<int32_t> previous_x_,previous_y_;
    std::vector<uint16_t> stuck_ticks_;
    std::vector<uint32_t> recent_cells_;
    std::vector<uint8_t> recent_cursor_,failed_action_,failed_streak_;
    std::vector<uint32_t> species_of_;
    std::vector<float> fitness_;
    std::vector<int32_t> decision_energy_;
    std::vector<uint8_t> decision_valid_;
    std::vector<uint32_t> offspring_parent_;
    std::vector<uint64_t> offspring_credit_tick_;
    std::vector<uint32_t> action_histograms_;
    std::vector<uint32_t> active_ids_,representative_ids_;
    std::vector<uint32_t> species_sizes_;
    std::vector<uint32_t> species_group_of_,species_members_,species_offsets_,species_cursor_;
    std::vector<uint32_t> cluster_species_ids_,previous_species_ids_,previous_species_representatives_;
    std::vector<Genome> offspring_;
    std::array<uint64_t, behavior_count> action_counts_{};
    uint32_t next_node_{first_hidden_node};
    uint32_t next_innovation_{4096};
    uint32_t species_next_{1};
    uint32_t next_species_lineage_{1},active_species_count_{};
    uint32_t generation_{1};
    bool enabled_{};
};

} // namespace neat
} // namespace sim
