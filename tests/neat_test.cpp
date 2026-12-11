// F8 NEAT brain + mod intent channel regression tests.
//
// Covers the genome/speciation primitives, the forward pass, the engine-side
// intent gates (including the zero-allocation inert path) and the v8 snapshot
// round-trip of mod state.
#include "neat_brain.hpp"
#include "sim/engine.hpp"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <new>
#include <sstream>
#include <string>
#include <vector>

namespace {
using sim::ActionIntent;
using sim::neat::Genome;
using sim::neat::Rng;

std::atomic<size_t> g_allocations{0};
int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

Genome genome_for(uint64_t seed, uint32_t agent, uint32_t generation) {
    Rng rng = sim::neat::make_rng(sim::neat::rng_seed_for(seed, agent, generation));
    return sim::neat::make_genome(rng);
}

void fill_brain_inputs(float* inputs) {
    for (size_t i = 0; i < sim::neat::input_count; ++i) inputs[i] = float(i % 7) / 7.0f;
}

void test_genome_determinism() {
    const Genome a = genome_for(7, 3, 1);
    const Genome b = genome_for(7, 3, 1);
    const Genome c = genome_for(7, 4, 1);
    check(a.hash() == b.hash(), "same seed/agent/generation produces an identical genome");
    check(a.hash() != c.hash(), "a different agent produces a different genome");
    check(a.valid() && b.valid(), "generated genomes are valid");
    check(a.nodes.size() == sim::neat::first_hidden_node, "initial genome has inputs, bias and outputs");
    check(a.connections.size() == (sim::neat::input_count + 1) * sim::neat::output_count,
          "initial genome is fully connected (inputs + bias)");
}

void test_mutation_validity() {
    Rng rng = sim::neat::make_rng(0x5eed1234);
    Genome genome = sim::neat::make_genome(rng);
    uint32_t next_node = sim::neat::first_hidden_node;
    uint32_t next_innovation = 512;
    bool saw_hidden = false;
    bool saw_link = false;
    for (int i = 0; i < 400; ++i) {
        const size_t nodes = genome.nodes.size();
        const size_t connections = genome.connections.size();
        check(sim::neat::mutate(genome, rng, next_node, next_innovation),
              "mutation keeps the genome structurally valid");
        if (genome.nodes.size() > nodes) saw_hidden = true;
        if (genome.connections.size() > connections) saw_link = true;
        if (failures > 20) break;
    }
    check(saw_hidden, "add-node mutation fires within 400 rounds");
    check(saw_link, "add-link mutation fires within 400 rounds");
    check(next_node > sim::neat::first_hidden_node, "hidden node ids advance");
    for (const auto& c : genome.connections) {
        check(std::fabs(c.weight) <= 4.0001f, "mutated weights stay bounded");
        check(c.from < genome.nodes.size() && c.to < genome.nodes.size(),
              "mutated connections reference existing nodes");
    }
}

void test_crossover_validity() {
    Rng rng = sim::neat::make_rng(0xc0ffee);
    Genome a = sim::neat::make_genome(rng);
    Genome b = sim::neat::make_genome(rng);
    uint32_t next_node = sim::neat::first_hidden_node;
    uint32_t next_innovation = 512;
    for (int i = 0; i < 30; ++i) {
        sim::neat::mutate(a, rng, next_node, next_innovation);
        sim::neat::mutate(b, rng, next_node, next_innovation);
    }
    a.fitness = 1.0f;
    b.fitness = 2.0f;
    Rng first_rng = sim::neat::make_rng(5);
    Rng second_rng = sim::neat::make_rng(5);
    const Genome first = sim::neat::crossover(a, b, first_rng);
    const Genome second = sim::neat::crossover(a, b, second_rng);
    check(first.valid(), "crossover produces a valid genome");
    check(first.hash() == second.hash(), "crossover is deterministic for a fixed rng");
    check(first.nodes.size() == b.nodes.size(), "crossover inherits the fitter parent's nodes");
    check(first.generation == std::max(a.generation, b.generation),
          "crossover keeps the parent generation");
}

void test_speciation() {
    const Genome a = genome_for(11, 1, 1);
    const Genome b = a;
    check(sim::neat::compatibility(a, b) == 0.0f, "identical genomes are compatible");
    Rng rng = sim::neat::make_rng(77);
    Genome c = a;
    uint32_t next_node = sim::neat::first_hidden_node;
    uint32_t next_innovation = 512;
    sim::neat::mutate(c, rng, next_node, next_innovation, 0.0f, 0.0f, 1.0f, 0.0f);
    check(c.nodes.size() > a.nodes.size(), "forced add-node adds a hidden node");
    const float distance = sim::neat::compatibility(a, c);
    check(distance > 0.005f, "a structural mutation moves the genome away from its parent");

    std::vector<const Genome*> same{&a, &b};
    const auto same_ids = sim::neat::speciate(same, 0.5f);
    check(same_ids.size() == 2 && same_ids[0] == same_ids[1], "identical genomes share a species");

    std::vector<const Genome*> pair{&a, &c};
    const auto pair_ids = sim::neat::speciate(pair, 0.005f);
    const auto pair_again = sim::neat::speciate(pair, 0.005f);
    check(pair_ids[0] != pair_ids[1], "structurally different genomes split species at a tight threshold");
    check(pair_ids == pair_again, "speciation is deterministic");
}

void test_forward_pass() {
    const Genome genome = genome_for(3, 9, 1);
    std::vector<float> scratch;
    float inputs[sim::neat::input_count];
    fill_brain_inputs(inputs);
    float first[sim::neat::output_count];
    float second[sim::neat::output_count];
    sim::neat::evaluate(genome, inputs, sim::neat::input_count, first, scratch);
    sim::neat::evaluate(genome, inputs, sim::neat::input_count, second, scratch);
    for (size_t i = 0; i < sim::neat::output_count; ++i) {
        check(first[i] == second[i], "forward pass is deterministic");
        check(std::isfinite(first[i]) && std::fabs(first[i]) <= 1.0f,
              "tanh outputs stay finite and bounded");
    }
    Genome mutated = genome;
    Rng rng = sim::neat::make_rng(9);
    uint32_t next_node = sim::neat::first_hidden_node;
    uint32_t next_innovation = 512;
    sim::neat::mutate(mutated, rng, next_node, next_innovation, 0.0f, 0.0f, 1.0f, 0.0f);
    float after[sim::neat::output_count];
    sim::neat::evaluate(mutated, inputs, sim::neat::input_count, after, scratch);
    for (float value : after) check(std::isfinite(value), "hidden-node network still evaluates");
}

void test_intent_dispatch_and_gates() {
    sim::World off;
    off.initialize(4, 6, 32, 24);
    check(!off.mod_intents_enabled(), "mod intents are off by default");
    sim::neat::NeatBrainMod inert;
    off.add_mod(inert);
    check(!inert.enabled(), "the brain is inert without --neat");
    check(!off.mod_intents_enabled(), "attaching an inert brain does not open the gate");
    check(!off.dispatch_intent(0, sim::ActionIntent{}), "an empty intent is rejected");
    check(!off.dispatch_intent(sim::invalid_id, ActionIntent{}), "an invalid actor is rejected");
    check(!off.dispatch_intent(0, ActionIntent{0x8000ffffu, sim::invalid_id, 0}),
          "an unknown builtin action is rejected");

    sim::AgentView view;
    off.fill_agent_view(0, view);
    check(view.id == 0 && view.location != UINT32_MAX, "fill_agent_view reports the agent slot");

    const size_t before = g_allocations.load();
    off.step(128);
    check(g_allocations.load() == before, "the inert intent path performs no heap allocation");

    sim::World on;
    on.initialize(4, 6, 32, 24);
    on.enable_mod_intents(true);
    sim::neat::NeatBrainMod brain;
    on.add_mod(brain);
    check(brain.enabled(), "the brain activates when intents were enabled before attach");
    check(on.mod_intents_enabled(), "the engine gate opens for an intent mod");

    uint32_t rest = UINT32_MAX;
    for (size_t i = 0; i < on.registered_actions().size(); ++i)
        if (on.registered_actions()[i] == "sim.neat.rest") rest = uint32_t(i);
    check(rest != UINT32_MAX, "the brain registered its rest action");
    check(on.dispatch_intent(0, ActionIntent{rest, sim::invalid_id, 0}),
          "a registered mod action executes through dispatch_intent");

    on.step(2);
    // The new per-agent hook and dispatch path must not allocate. (A rejected
    // builtin action still writes the engine's existing diagnostic string, which
    // is pre-F8 behaviour and is exercised by blocks_test.)
    sim::AgentView live_view;
    on.fill_agent_view(0, live_view);
    const size_t warm = g_allocations.load();
    for (int tick = 0; tick < 256; ++tick) {
        ActionIntent fired;
        (void)brain.on_agent_tick(on, 0, live_view, fired);
    }
    check(g_allocations.load() == warm, "the per-agent intent hook performs no heap allocation");
    const size_t dispatch_before = g_allocations.load();
    bool all_executed = true;
    for (int tick = 0; tick < 64; ++tick) {
        if (!on.dispatch_intent(0, ActionIntent{rest, sim::invalid_id, 0})) {
            all_executed = false;
            break;
        }
    }
    check(g_allocations.load() == dispatch_before, "intent dispatch performs no heap allocation");
    check(all_executed, "rest intent keeps executing");
}

struct DummyMod final : sim::Mod {
    std::string_view name() const noexcept override { return "dummy_mod"; }
    void on_tick(sim::World&, uint64_t) override {}
};

void test_snapshot_round_trip() {
    const auto path = std::filesystem::temp_directory_path() / "simplat-neat.snapshot";
    sim::World world;
    world.initialize(11, 8, 32, 24);
    world.enable_mod_intents(true);
    sim::neat::NeatBrainMod mod;
    world.add_mod(mod);
    world.step(40);
    const uint64_t expected = world.state_hash();
    std::string error;
    check(world.save(path, error), "v8 snapshot with mod state saves: " + error);

    std::string text;
    {
        std::ifstream in(path, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    check(text.rfind("SIMPLAT22 ", 0) == 0, "v8 snapshot writes the SIMPLAT22 magic");
    check(text.find("\nMODS 1\n") != std::string::npos, "v8 snapshot carries the MODS section");

    sim::World restored;
    restored.initialize(1, 1);
    restored.enable_mod_intents(true);
    sim::neat::NeatBrainMod restored_mod;
    restored.add_mod(restored_mod);
    check(restored.load(path, error), "v8 snapshot with a matching mod loads: " + error);
    check(restored.state_hash() == expected, "mod state round-trips through the snapshot");

    sim::World mismatched;
    mismatched.initialize(1, 1);
    DummyMod dummy;
    mismatched.add_mod(dummy);
    check(!mismatched.load(path, error), "a mismatched mod set is rejected");
    std::filesystem::remove(path);
}

} // namespace

void* operator new(std::size_t size) {
    ++g_allocations;
    void* pointer = std::malloc(size ? size : 1);
    if (!pointer) throw std::bad_alloc();
    return pointer;
}
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void* operator new[](std::size_t size) {
    ++g_allocations;
    void* pointer = std::malloc(size ? size : 1);
    if (!pointer) throw std::bad_alloc();
    return pointer;
}
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }

int main() {
    test_genome_determinism();
    test_mutation_validity();
    test_crossover_validity();
    test_speciation();
    test_forward_pass();
    test_intent_dispatch_and_gates();
    test_snapshot_round_trip();
    if (failures) {
        std::fprintf(stderr, "neat_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("neat_test: OK\n");
    return 0;
}
