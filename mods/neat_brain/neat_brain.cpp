// F8 NEAT brain mod. Deterministic by construction: every random draw comes
// from a splitmix64 stream seeded by (world seed, agent id, generation), and no
// container iteration order depends on hashing or pointer values.
#include "neat_brain.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <iomanip>
#include <istream>
#include <ostream>
#include <string>

namespace sim {
namespace neat {
namespace {

constexpr float weight_limit = 4.0f;
constexpr size_t max_genome_nodes = 4096;
constexpr size_t max_genome_connections = 65536;

float event_reward(uint16_t type) noexcept {
    switch (EventType(type)) {
    case EventType::StructureCompleted: return 4.0f;
    case EventType::BrickFired: return 2.0f;
    case EventType::StoneGathered: return 1.5f;
    case EventType::ClayGathered: return 1.5f;
    case EventType::Dialogue: return 1.0f;
    case EventType::Starvation: return -4.0f;
    case EventType::Conflict: return -3.0f;
    case EventType::Theft: return -3.0f;
    case EventType::Death: return -2.0f;
    default: return 0.0f;
    }
}

NodeType node_type_for(uint32_t id) noexcept {
    if (id < 16) return NodeType::Input;
    if (id == bias_node) return NodeType::Bias;
    if (id < first_hidden_node) return NodeType::Output;
    return NodeType::Hidden;
}

} // namespace

Rng make_rng(uint64_t seed) noexcept {
    Rng rng;
    rng.state = seed ? seed : 0x9e3779b97f4a7c15ULL;
    return rng;
}

uint64_t Rng::next() noexcept {
    state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

float Rng::uniform() noexcept { return float((next() >> 40) * (1.0 / 16777216.0)); }

float Rng::signed_unit() noexcept { return uniform() * 2.0f - 1.0f; }

uint32_t Rng::below(uint32_t bound) noexcept { return bound ? uint32_t(next() % bound) : 0u; }

uint64_t rng_seed_for(uint64_t world_seed, uint32_t agent, uint32_t generation) noexcept {
    uint64_t h = mix64(world_seed ^ 0x6e6561745f627261ULL);
    h = mix64(h ^ (uint64_t(agent) * 0xd1b54a32d192ed03ULL));
    h = mix64(h ^ (uint64_t(generation) * 0x9e3779b97f4a7c15ULL));
    return h;
}

void sort_connections(Genome& genome) {
    std::stable_sort(genome.connections.begin(), genome.connections.end(),
                     [](const Connection& a, const Connection& b) {
                         return a.to < b.to || (a.to == b.to && a.from < b.from);
                     });
}

Genome make_genome(Rng& rng) {
    Genome genome;
    genome.nodes.reserve(first_hidden_node);
    for (uint32_t i = 0; i < 16; ++i) genome.nodes.push_back({i, NodeType::Input});
    genome.nodes.push_back({bias_node, NodeType::Bias});
    for (uint32_t o = 0; o < uint32_t(output_count); ++o)
        genome.nodes.push_back({first_output_node + o, NodeType::Output});
    uint32_t innovation = 0;
    for (uint32_t from = 0; from <= bias_node; ++from)
        for (uint32_t o = 0; o < uint32_t(output_count); ++o)
            genome.connections.push_back(
                {from, first_output_node + o, innovation++, rng.signed_unit() * 2.0f, true});
    sort_connections(genome);
    genome.fitness = 0.0f;
    genome.generation = 1;
    genome.species = 0;
    return genome;
}

uint64_t genome_hash(const Genome& genome) noexcept {
    uint64_t h = 0x67656e6f6d655f31ULL;
    for (const Node& n : genome.nodes)
        h = mix64(h ^ uint64_t(n.id) ^ (uint64_t(n.type) << 32) ^ 0x6e6f6465ULL);
    for (const Connection& c : genome.connections) {
        const uint32_t bits = std::bit_cast<uint32_t>(c.weight);
        h = mix64(h ^ ((uint64_t(c.from) << 32) | uint64_t(c.to)) ^ uint64_t(bits) ^
                  (c.enabled ? 0x656e6162ULL : 0ULL) ^ (uint64_t(c.innovation) << 17));
    }
    return h;
}

uint64_t Genome::hash() const noexcept { return genome_hash(*this); }
bool Genome::valid() const noexcept { return valid_genome(*this); }

bool valid_genome(const Genome& genome) noexcept {
    if (genome.nodes.size() < first_hidden_node || genome.nodes.size() > max_genome_nodes)
        return false;
    for (size_t i = 0; i < genome.nodes.size(); ++i) {
        const Node& n = genome.nodes[i];
        if (n.id != i) return false;
        if (n.type != node_type_for(uint32_t(i))) return false;
    }
    if (genome.connections.size() > max_genome_connections) return false;
    for (size_t i = 0; i < genome.connections.size(); ++i) {
        const Connection& c = genome.connections[i];
        if (c.from >= genome.nodes.size() || c.to >= genome.nodes.size() || c.from == c.to)
            return false;
        if (genome.nodes[c.from].type == NodeType::Output) return false;
        if (genome.nodes[c.to].type == NodeType::Input ||
            genome.nodes[c.to].type == NodeType::Bias)
            return false;
        if (!std::isfinite(c.weight) || std::fabs(c.weight) > weight_limit + 0.0001f) return false;
        if (i) {
            const Connection& p = genome.connections[i - 1];
            if (p.to > c.to || (p.to == c.to && p.from >= c.from)) return false;
        }
    }
    return true;
}

bool mutate(Genome& genome, Rng& rng, uint32_t& next_node, uint32_t& next_innovation,
            float weight_rate, float weight_step, float node_rate, float link_rate) {
    for (Connection& c : genome.connections) {
        if (rng.uniform() < weight_rate) {
            c.weight += rng.signed_unit() * weight_step;
            c.weight = std::clamp(c.weight, -weight_limit, weight_limit);
        }
    }
    if (rng.uniform() < node_rate && genome.nodes.size() < max_genome_nodes) {
        size_t enabled = 0;
        for (const Connection& c : genome.connections) if (c.enabled) ++enabled;
        if (enabled) {
            size_t pick = size_t(rng.below(uint32_t(enabled)));
            for (Connection& c : genome.connections) {
                if (!c.enabled) continue;
                if (pick) { --pick; continue; }
                c.enabled = false;
                const uint32_t hidden = next_node++;
                genome.nodes.push_back({hidden, NodeType::Hidden});
                genome.connections.push_back({c.from, hidden, next_innovation++, 1.0f, true});
                genome.connections.push_back({hidden, c.to, next_innovation++, c.weight, true});
                break;
            }
        }
    }
    if (rng.uniform() < link_rate && genome.connections.size() < max_genome_connections) {
        for (int attempt = 0; attempt < 8; ++attempt) {
            const Node& from = genome.nodes[rng.below(uint32_t(genome.nodes.size()))];
            const Node& to = genome.nodes[rng.below(uint32_t(genome.nodes.size()))];
            if (from.type == NodeType::Output) continue;
            if (to.type == NodeType::Input || to.type == NodeType::Bias) continue;
            if (from.id == to.id) continue;
            bool duplicate = false;
            for (const Connection& c : genome.connections)
                if (c.from == from.id && c.to == to.id) { duplicate = true; break; }
            if (duplicate) continue;
            genome.connections.push_back({from.id, to.id, next_innovation++, rng.signed_unit(), true});
            break;
        }
    }
    sort_connections(genome);
    return valid_genome(genome);
}

Genome crossover(const Genome& a, const Genome& b, Rng& rng) {
    const bool a_fitter = a.fitness != b.fitness ? a.fitness > b.fitness
                                                 : a.connections.size() >= b.connections.size();
    const Genome& fit = a_fitter ? a : b;
    const Genome& other = a_fitter ? b : a;
    Genome child;
    child.nodes = fit.nodes;
    child.connections.reserve(fit.connections.size());
    for (const Connection& ca : fit.connections) {
        Connection copy = ca;
        for (const Connection& cb : other.connections) {
            if (cb.from != ca.from || cb.to != ca.to) continue;
            copy.weight = rng.uniform() < 0.5f ? ca.weight : cb.weight;
            copy.enabled = ca.enabled && cb.enabled;
            break;
        }
        child.connections.push_back(copy);
    }
    child.generation = std::max(a.generation, b.generation);
    sort_connections(child);
    return child;
}

float compatibility(const Genome& a, const Genome& b) noexcept {
    size_t i = 0, j = 0, matching = 0, disjoint = 0, excess = 0;
    float weight_delta = 0.0f;
    while (i < a.connections.size() || j < b.connections.size()) {
        if (i == a.connections.size()) { excess += b.connections.size() - j; break; }
        if (j == b.connections.size()) { excess += a.connections.size() - i; break; }
        const Connection& ca = a.connections[i];
        const Connection& cb = b.connections[j];
        const bool a_first = ca.to < cb.to || (ca.to == cb.to && ca.from < cb.from);
        const bool b_first = cb.to < ca.to || (cb.to == ca.to && cb.from < ca.from);
        if (a_first) { ++disjoint; ++i; }
        else if (b_first) { ++disjoint; ++j; }
        else {
            ++matching;
            weight_delta += std::fabs(ca.weight - cb.weight);
            ++i;
            ++j;
        }
    }
    const float n = float(std::max<size_t>(1, std::max(a.connections.size(), b.connections.size())));
    return (float(excess) + float(disjoint)) / n +
           0.4f * (weight_delta / float(std::max<size_t>(1, matching)));
}

void evaluate(const Genome& genome, const float* inputs, size_t input_size, float* outputs,
              std::vector<float>& scratch) {
    const uint32_t max_id = genome.nodes.back().id;
    if (scratch.size() <= size_t(max_id)) scratch.resize(size_t(max_id) + 1);
    std::fill(scratch.begin(), scratch.begin() + size_t(max_id) + 1, 0.0f);
    for (size_t i = 0; i < input_size && i < input_count; ++i) scratch[i] = inputs[i];
    scratch[bias_node] = 1.0f;
    // Feed-forward order: hidden nodes ascending (new ids are always created
    // downstream), then the fixed output band.
    for (int pass = 0; pass < 2; ++pass) {
        for (const Node& node : genome.nodes) {
            const bool is_output = node.type == NodeType::Output;
            if ((pass == 0) == is_output) continue;
            if (node.type == NodeType::Input || node.type == NodeType::Bias) continue;
            float sum = 0.0f;
            auto it = std::lower_bound(genome.connections.begin(), genome.connections.end(),
                                       node.id, [](const Connection& c, uint32_t id) {
                                           return c.to < id;
                                       });
            for (; it != genome.connections.end() && it->to == node.id; ++it)
                if (it->enabled) sum += scratch[it->from] * it->weight;
            scratch[node.id] = std::tanh(sum);
        }
    }
    for (size_t o = 0; o < output_count; ++o) outputs[o] = scratch[first_output_node + o];
}

std::vector<uint32_t> speciate(const std::vector<const Genome*>& genomes, float threshold) {
    std::vector<uint32_t> ids(genomes.size(), 0u);
    std::vector<const Genome*> representatives;
    for (size_t i = 0; i < genomes.size(); ++i) {
        uint32_t assigned = UINT32_MAX;
        for (size_t s = 0; s < representatives.size(); ++s) {
            if (compatibility(*genomes[i], *representatives[s]) <= threshold) {
                assigned = uint32_t(s);
                break;
            }
        }
        if (assigned == UINT32_MAX) {
            assigned = uint32_t(representatives.size());
            representatives.push_back(genomes[i]);
        }
        ids[i] = assigned;
    }
    return ids;
}

// ---------------------------------------------------------------------------
// Mod adapter
// ---------------------------------------------------------------------------
void NeatBrainMod::on_register(ModRegistrar& registrar) {
    registrar.add_component("sim.neat_brain.genomes");
    registrar.add_action("sim.neat.preach", [](World& world, uint32_t actor, uint32_t, int32_t) {
        (void)world.run_dialogue(actor, nullptr);
    });
    registrar.add_action("sim.neat.rest", [](World&, uint32_t, uint32_t, int32_t) {});
}

void NeatBrainMod::on_attach(World& world, uint32_t) {
    enabled_ = world.mod_intents_enabled();
    for (size_t i = 0; i < world.registered_actions().size(); ++i) {
        const std::string& name = world.registered_actions()[i];
        if (name == "sim.neat.preach") preach_action_ = uint32_t(i);
        else if (name == "sim.neat.rest") rest_action_ = uint32_t(i);
    }
    if (!enabled_) return;
    genomes_.resize(world.agent_capacity());
    for (size_t id = 0; id < genomes_.size(); ++id) {
        Rng rng = make_rng(rng_seed_for(world.seed, uint32_t(id), 1));
        genomes_[id] = make_genome(rng);
    }
    event_buffer_.resize(4096);
    event_cursor_ = world.tick;
    scratch_.resize(first_hidden_node);
}

void NeatBrainMod::ensure_genome(uint32_t agent, uint64_t seed) {
    if (agent >= genomes_.size()) genomes_.resize(size_t(agent) + 1);
    if (genomes_[agent].nodes.empty()) {
        Rng rng = make_rng(rng_seed_for(seed, agent, 1));
        genomes_[agent] = make_genome(rng);
    }
}

void NeatBrainMod::on_tick(World& world, uint64_t) {
    if (!enabled_) return;
    const size_t count =
        world.events_since(event_cursor_, event_buffer_.data(), event_buffer_.size());
    for (size_t i = 0; i < count; ++i) {
        const Event& event = event_buffer_[i];
        if (event.actor >= genomes_.size()) continue;
        const float reward = event_reward(event.type);
        if (reward != 0.0f) genomes_[event.actor].fitness += reward;
    }
    event_cursor_ = world.tick + 1;
    const size_t population = std::min<size_t>(genomes_.size(), world.agents.size());
    for (size_t id = 0; id < population; ++id) {
        if (!world.agents[id].active) continue;
        if (world.agents[id].energy < 40) genomes_[id].fitness -= 0.01f;
    }
    if (world.tick > 0 && world.tick % evolution_period == 0) evolve(world);
}

bool NeatBrainMod::on_agent_tick(World& world, uint32_t agent, const AgentView& view,
                                 ActionIntent& intent) {
    if (!enabled_ || agent >= genomes_.size()) return false;
    Genome& genome = genomes_[agent];
    if (genome.nodes.empty()) {
        Rng rng = make_rng(rng_seed_for(world.seed, agent, 1));
        genome = make_genome(rng);
    }
    float inputs[input_count];
    inputs[0] = float(view.energy) / 100.0f;
    inputs[1] = float(view.clay) / 999.0f;
    inputs[2] = float(view.brick) / 999.0f;
    inputs[3] = float(view.stone) / 999.0f;
    inputs[4] = float(view.inventory[0]) / 100.0f;
    inputs[5] = float(view.inventory[1]) / 100.0f;
    inputs[6] = float(view.inventory[2]) / 100.0f;
    inputs[7] = float(view.inventory[3]) / 100.0f;
    inputs[8] = float(view.tool_tier) / 2.0f;
    inputs[9] = view.faith == 0 ? 1.0f : 0.0f;
    inputs[10] = view.faith == 1 ? 1.0f : 0.0f;
    inputs[11] = view.faith == 2 ? 1.0f : 0.0f;
    inputs[12] = float(view.devotion) / 100.0f;
    inputs[13] = float(view.doubt) / 100.0f;
    inputs[14] = view.city != UINT32_MAX ? 1.0f : 0.0f;
    inputs[15] = view.destination != UINT32_MAX ? 1.0f : 0.0f;
    float outputs[output_count];
    evaluate(genome, inputs, input_count, outputs, scratch_);
    size_t best = 0;
    for (size_t i = 1; i < output_count; ++i)
        if (outputs[i] > outputs[best]) best = i;
    switch (best) {
    case 0: intent.action = uint32_t(BuiltinAction::GatherClay); return true;
    case 1: intent.action = uint32_t(BuiltinAction::GatherStone); return true;
    case 2: intent.action = uint32_t(BuiltinAction::FireBrick); return true;
    case 3: {
        // Only claim an existing pending site: creating one from the hook would
        // be a heap allocation on the per-agent hot path. With no site the
        // engine's own construction gate stays free to start one.
        Id site = invalid_id;
        for (const ConstructionSite& candidate : world.construction_sites) {
            if (!candidate.complete) { site = candidate.id; break; }
        }
        if (site == invalid_id) return false;
        intent.action = uint32_t(BuiltinAction::BuildBlock);
        intent.target = site;
        return true;
    }
    case 4:
        intent.action = preach_action_;
        return preach_action_ != UINT32_MAX;
    case 5:
        intent.action = rest_action_;
        return rest_action_ != UINT32_MAX;
    default:
        return false;
    }
}

void NeatBrainMod::on_death(World& world, uint32_t agent) {
    if (!enabled_ || agent >= genomes_.size()) return;
    (void)world;
    genomes_[agent].fitness -= 2.0f;
}

void NeatBrainMod::on_birth(World& world, uint32_t child, uint32_t parent_a, uint32_t parent_b) {
    if (!enabled_) return;
    if (child >= genomes_.size()) genomes_.resize(size_t(child) + 1);
    Rng rng = make_rng(rng_seed_for(world.seed, child, 1));
    if (parent_a < genomes_.size() && parent_b < genomes_.size() &&
        valid_genome(genomes_[parent_a]) && valid_genome(genomes_[parent_b])) {
        Genome genome = crossover(genomes_[parent_a], genomes_[parent_b], rng);
        mutate(genome, rng, next_node_, next_innovation_);
        genome.generation = std::max(genomes_[parent_a].generation, genomes_[parent_b].generation) + 1;
        genome.fitness = 0.0f;
        genomes_[child] = std::move(genome);
    } else {
        genomes_[child] = make_genome(rng);
    }
}

void NeatBrainMod::evolve(World& world) {
    std::vector<uint32_t> alive;
    alive.reserve(world.living_count());
    for (Id id : world.active_agent_ids())
        if (id < genomes_.size() && world.agents[id].active) alive.push_back(id);
    if (alive.size() < 2) return;
    std::stable_sort(alive.begin(), alive.end(), [&](uint32_t a, uint32_t b) {
        if (genomes_[a].fitness != genomes_[b].fitness)
            return genomes_[a].fitness > genomes_[b].fitness;
        return a < b;
    });
    std::vector<const Genome*> representatives;
    representatives.reserve(alive.size());
    for (uint32_t id : alive) representatives.push_back(&genomes_[id]);
    const std::vector<uint32_t> species = speciate(representatives);
    uint32_t species_max = 0;
    for (size_t i = 0; i < alive.size(); ++i) {
        genomes_[alive[i]].species = species[i];
        species_max = std::max(species_max, species[i]);
    }
    species_next_ = species_max + 2;
    Rng rng = make_rng(rng_seed_for(world.seed, uint32_t(world.tick), generation_));
    std::vector<Genome> next;
    next.reserve(alive.size());
    next.push_back(genomes_[alive.front()]);
    next.front().fitness = 0.0f;
    auto tournament = [&]() {
        uint32_t best = alive[rng.below(uint32_t(alive.size()))];
        for (int t = 0; t < 2; ++t) {
            const uint32_t candidate = alive[rng.below(uint32_t(alive.size()))];
            if (genomes_[candidate].fitness > genomes_[best].fitness ||
                (genomes_[candidate].fitness == genomes_[best].fitness && candidate < best))
                best = candidate;
        }
        return best;
    };
    while (next.size() < alive.size()) {
        const uint32_t parent_a = tournament();
        const uint32_t parent_b = tournament();
        Genome child = crossover(genomes_[parent_a], genomes_[parent_b], rng);
        mutate(child, rng, next_node_, next_innovation_);
        child.generation =
            std::max(genomes_[parent_a].generation, genomes_[parent_b].generation) + 1;
        child.fitness = 0.0f;
        next.push_back(std::move(child));
    }
    for (size_t i = 0; i < alive.size(); ++i) genomes_[alive[i]] = std::move(next[i]);
    ++generation_;
}

uint64_t NeatBrainMod::state_hash() const noexcept {
    // Inert mods must contribute nothing: render_status() prints state_hash(),
    // so a non-zero constant here would break F7 macro byte-identity.
    if (!enabled_) return 0;
    uint64_t h = mix64(0x6e6561745f627261ULL ^ 1ULL);
    h = mix64(h ^ uint64_t(next_node_) ^ (uint64_t(next_innovation_) << 16));
    h = mix64(h ^ uint64_t(species_next_) ^ (uint64_t(generation_) << 8));
    if (enabled_)
        for (const Genome& genome : genomes_) h = mix64(h ^ genome.hash());
    return h;
}

void NeatBrainMod::save_state(std::ostream& out) const {
    out << "NEAT1 " << (enabled_ ? 1 : 0) << ' ' << next_node_ << ' ' << next_innovation_ << ' '
        << species_next_ << ' ' << generation_ << ' ' << genomes_.size() << '\n';
    if (!enabled_) return;
    out << std::setprecision(9);
    for (const Genome& genome : genomes_) {
        out << genome.generation << ' ' << genome.species << ' ' << genome.fitness << ' '
            << genome.nodes.size() << ' ' << genome.connections.size() << '\n';
        for (const Node& n : genome.nodes) out << n.id << ' ' << unsigned(n.type) << ' ';
        out << '\n';
        for (const Connection& c : genome.connections)
            out << c.from << ' ' << c.to << ' ' << c.weight << ' ' << c.innovation << ' '
                << (c.enabled ? 1 : 0) << ' ';
        out << '\n';
    }
}

bool NeatBrainMod::load_state(std::istream& in) {
    std::string tag;
    unsigned enabled = 0;
    size_t population = 0;
    if (!(in >> tag) || tag != "NEAT1") return false;
    if (!(in >> enabled >> next_node_ >> next_innovation_ >> species_next_ >> generation_ >>
          population))
        return false;
    if (enabled > 1 || population > 1000000 || next_node_ > max_genome_nodes ||
        generation_ > 1000000)
        return false;
    enabled_ = enabled != 0;
    genomes_.assign(population, Genome{});
    if (!enabled_) return true;
    for (Genome& genome : genomes_) {
        size_t nodes = 0, connections = 0;
        if (!(in >> genome.generation >> genome.species >> genome.fitness >> nodes >>
              connections))
            return false;
        if (nodes < first_hidden_node || nodes > max_genome_nodes ||
            connections > max_genome_connections)
            return false;
        genome.nodes.resize(nodes);
        genome.connections.resize(connections);
        for (Node& n : genome.nodes) {
            unsigned type = 0;
            if (!(in >> n.id >> type) || type > 3) return false;
            n.type = NodeType(type);
        }
        for (Connection& c : genome.connections) {
            unsigned on = 0;
            if (!(in >> c.from >> c.to >> c.weight >> c.innovation >> on) || on > 1) return false;
            c.enabled = on != 0;
        }
        if (!valid_genome(genome)) return false;
    }
    return true;
}

} // namespace neat
} // namespace sim

extern "C" sim::Mod* sim_create_mod_v1() { return new sim::neat::NeatBrainMod(); }
extern "C" void sim_destroy_mod_v1(sim::Mod* mod) { delete mod; }
