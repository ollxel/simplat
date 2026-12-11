// F2 block/climb/tool-tier regression tests.
//
// Covers the acceptance cases directly: flat ground cannot place three levels
// up, climbing unlocks it, weak tools are rejected with a diagnostic, stacks are
// bounded and round-trip through snapshots, the action path allocates nothing on
// success, and the whole sequence is deterministic.
#include "sim/engine.hpp"
#include "sim/render.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <new>
#include <string>

namespace {
std::atomic<size_t> g_allocations{0};
int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

uint8_t block_dirt() { return 1; }
uint8_t block_stone() { return 3; }

uint64_t fnv1a(const std::string& text) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char ch : text) {
        h ^= ch;
        h *= 0x100000001b3ULL;
    }
    return h;
}

sim::MicroCell& cell_at(sim::World& world, uint16_t mx, uint16_t my, uint8_t ux, uint8_t uy) {
    const uint32_t index = sim::WorldGrid::macro_index(mx, my, world.grid.width());
    return world.grid.micro_at(index, ux, uy);
}

void flatten_around(sim::World& world, uint16_t mx, uint16_t my, uint8_t ux, uint8_t uy) {
    // Radius 2 so the reach check's 3x3 neighbourhood around every target is
    // fully controlled, not just the cells touching the agent.
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            const int x = int(ux) + dx, y = int(uy) + dy;
            if (x < 0 || y < 0 || x >= 10 || y >= 10) continue;
            sim::MicroCell& cell = cell_at(world, mx, my, uint8_t(x), uint8_t(y));
            cell.base_height = 0;
            cell.block_count = 0;
            for (uint8_t b = 0; b < sim::micro_block_capacity; ++b) cell.blocks[b] = 0;
        }
    }
}

struct Scenario {
    sim::World world;
    uint16_t mx{}, my{};
    Scenario() {
        world.initialize(2024, 8, 24, 16);
        mx = uint16_t(world.agents[0].x);
        my = uint16_t(world.agents[0].y);
        sim::Agent& agent = world.agents[0];
        agent.micro_x = 5;
        agent.micro_y = 5;
        agent.position_height = 0;
        agent.energy = 100;
        agent.items[size_t(sim::ItemKind::Tool)] = 0;
        agent.item_quality[size_t(sim::ItemKind::Tool)] = 0;
        flatten_around(world, mx, my, 5, 5);
    }
};

void test_place_reach_and_climb() {
    Scenario scenario;
    sim::World& world = scenario.world;
    // A target whose surface is 2 => placing there is level 3, "three cells up".
    cell_at(world, scenario.mx, scenario.my, 6, 5).base_height = 2;
    // A climbable two-high platform adjacent to the agent.
    cell_at(world, scenario.mx, scenario.my, 5, 6).base_height = 2;

    std::string diagnostic;
    check(!world.place_block(0, scenario.mx, scenario.my, 6, 5, block_dirt(), &diagnostic),
          "flat-ground agent cannot place three levels up");
    check(diagnostic.find("out of reach") != std::string::npos, "reach failure diagnostic is explicit: " + diagnostic);
    check(world.last_action_error() == diagnostic, "last_action_error mirrors the failure");

    check(world.climb(0, scenario.mx, scenario.my, 5, 6, &diagnostic),
          "agent can climb an adjacent two-high platform: " + diagnostic);
    check(world.agents[0].position_height == 2, "climb sets the agent standing height");
    check(world.agents[0].micro_x == 5 && world.agents[0].micro_y == 6, "climb moves the agent onto the platform");

    check(world.place_block(0, scenario.mx, scenario.my, 6, 5, block_dirt(), &diagnostic),
          "after climbing, the agent can place at level 3: " + diagnostic);
    const sim::MicroCell& target = cell_at(world, scenario.mx, scenario.my, 6, 5);
    check(target.block_count == 1 && target.blocks[0] == block_dirt(), "placed block is recorded in the stack");
    check(sim::micro_surface_height(target) == 3, "stack surface height is base + blocks");

    bool placed_event = false;
    bool climbed_event = false;
    for (size_t i = 0; i < world.chronicle.size(); ++i) {
        const sim::Event& event = world.chronicle.at(i);
        placed_event |= event.type == uint16_t(sim::EventType::BlockPlaced);
        climbed_event |= event.type == uint16_t(sim::EventType::Climbed);
    }
    check(placed_event && climbed_event, "block and climb events reach the chronicle");
}

void test_tool_tier_gate() {
    Scenario scenario;
    sim::World& world = scenario.world;
    cell_at(world, scenario.mx, scenario.my, 6, 5).base_height = 0;

    std::string diagnostic;
    check(!world.place_block(0, scenario.mx, scenario.my, 6, 5, block_stone(), &diagnostic),
          "untooled agent cannot place stone");
    check(diagnostic.find("requires tool tier 1") != std::string::npos, "tool tier diagnostic names the gate: " + diagnostic);

    // Flint (tier 1) unlocks stone but not a tier-2 material.
    world.agents[0].items[size_t(sim::ItemKind::Tool)] = 1;
    world.agents[0].item_quality[size_t(sim::ItemKind::Tool)] = 0;
    check(world.tool_tier(0) == 1, "flint-quality tool reads as tier 1");
    check(world.place_block(0, scenario.mx, scenario.my, 6, 5, block_stone(), &diagnostic),
          "tier-1 tool places stone: " + diagnostic);

    check(world.register_block_type("test.basalt", 4, 2, 4), "mod block type registration succeeds");
    const sim::Id basalt = sim::Id(world.block_types().size());
    check(world.block_types().size() == 6, "block registry is flat and append-only (incl. core.kiln + core.brick)");
    cell_at(world, scenario.mx, scenario.my, 4, 5).base_height = 0;
    check(!world.place_block(0, scenario.mx, scenario.my, 4, 5, basalt, &diagnostic),
          "tier-1 tool is rejected for a tier-2 block");
    check(diagnostic.find("requires tool tier 2") != std::string::npos, "tier-2 diagnostic is explicit: " + diagnostic);

    world.agents[0].item_quality[size_t(sim::ItemKind::Tool)] = 40;
    check(world.tool_tier(0) == 2, "bronze-quality tool reads as tier 2");
    check(world.place_block(0, scenario.mx, scenario.my, 4, 5, basalt, &diagnostic),
          "tier-2 tool places basalt: " + diagnostic);
    check(world.block_type_name(basalt) == "test.basalt", "block type names are registry-backed");
}

void test_stack_bounds_and_remove() {
    Scenario scenario;
    sim::World& world = scenario.world;
    sim::Agent& agent = world.agents[0];
    agent.position_height = 10; // high enough to reach the growing stack
    std::string diagnostic;
    for (uint8_t i = 0; i < sim::micro_block_capacity; ++i) {
        check(world.place_block(0, scenario.mx, scenario.my, 5, 5, block_dirt(), &diagnostic),
              "stack placement " + std::to_string(i) + " succeeds: " + diagnostic);
    }
    check(cell_at(world, scenario.mx, scenario.my, 5, 5).block_count == sim::micro_block_capacity, "stack reaches capacity");
    check(!world.place_block(0, scenario.mx, scenario.my, 5, 5, block_dirt(), &diagnostic),
          "a full stack rejects another block");
    check(diagnostic.find("stack full") != std::string::npos, "stack-full diagnostic is explicit: " + diagnostic);

    for (uint8_t i = sim::micro_block_capacity; i > 0; --i) {
        check(world.remove_block(0, scenario.mx, scenario.my, 5, 5, &diagnostic),
              "remove block " + std::to_string(i) + " succeeds: " + diagnostic);
    }
    check(cell_at(world, scenario.mx, scenario.my, 5, 5).block_count == 0, "stack empties");
    check(!world.remove_block(0, scenario.mx, scenario.my, 5, 5, &diagnostic), "empty stack cannot be removed from");
    check(diagnostic.find("no block stack") != std::string::npos, "empty-stack diagnostic is explicit: " + diagnostic);

    // Climb limits: a ten-high step is not climbable in one action.
    agent.position_height = 0;
    cell_at(world, scenario.mx, scenario.my, 5, 6).base_height = 10;
    check(!world.climb(0, scenario.mx, scenario.my, 5, 6, &diagnostic), "ten-level climb is rejected");
    check(diagnostic.find("exceeds reach") != std::string::npos, "climb reach diagnostic is explicit: " + diagnostic);
}

void test_builtin_action_dispatch() {
    Scenario scenario;
    sim::World& world = scenario.world;
    cell_at(world, scenario.mx, scenario.my, 6, 5).base_height = 0;
    const sim::Id macro_index = sim::Id(uint32_t(scenario.my) * world.width + scenario.mx);
    // argument packs micro_x (bits 0-3), micro_y (bits 4-7), block type (bits 8-15).
    const int32_t argument = int32_t(6u | (5u << 4) | (uint32_t(block_dirt()) << 8));
    check(world.execute_action(sim::Id(sim::BuiltinAction::PlaceBlock), 0, macro_index, argument),
          "PlaceBlock built-in action dispatches: " + world.last_action_error());
    check(cell_at(world, scenario.mx, scenario.my, 6, 5).block_count == 1, "built-in PlaceBlock mutates the stack");
    const int32_t remove_argument = int32_t(6u | (5u << 4));
    check(world.execute_action(sim::Id(sim::BuiltinAction::RemoveBlock), 0, macro_index, remove_argument),
          "RemoveBlock built-in action dispatches: " + world.last_action_error());
    check(cell_at(world, scenario.mx, scenario.my, 6, 5).block_count == 0, "built-in RemoveBlock pops the stack");
    // Out-of-reach built-in failure surfaces a diagnostic instead of throwing.
    world.agents[0].position_height = 0;
    cell_at(world, scenario.mx, scenario.my, 6, 5).base_height = 9;
    check(!world.execute_action(sim::Id(sim::BuiltinAction::PlaceBlock), 0, macro_index, argument),
          "built-in PlaceBlock returns false on precondition failure");
    check(!world.last_action_error().empty(), "built-in failure leaves a diagnostic");
}

void test_no_allocation_on_success() {
    Scenario scenario;
    sim::World& world = scenario.world;
    cell_at(world, scenario.mx, scenario.my, 6, 5).base_height = 0;
    const size_t before = g_allocations.load();
    const bool ok = world.place_block(0, scenario.mx, scenario.my, 6, 5, block_dirt(), nullptr);
    const size_t after = g_allocations.load();
    check(ok, "allocation probe placement succeeds");
    check(after == before, "successful block placement performs no heap allocation");
}

void test_determinism_and_snapshot() {
    auto run = [](sim::World& world) {
        world.initialize(99, 12, 32, 24);
        const uint16_t mx = uint16_t(world.agents[0].x);
        const uint16_t my = uint16_t(world.agents[0].y);
        world.agents[0].position_height = 6;
        world.agents[0].energy = 100;
        world.agents[0].micro_x = 5;
        world.agents[0].micro_y = 5;
        std::string error;
        for (uint8_t i = 0; i < 3; ++i) world.place_block(0, mx, my, 5, 5, block_dirt(), &error);
        world.climb(0, mx, my, 5, 6, &error);
        world.step(5);
    };
    sim::World a, b;
    run(a);
    run(b);
    check(a.grid_hash() == b.grid_hash(), "same seed and action sequence produce the same grid hash");
    check(a.state_hash() == b.state_hash(), "same seed and action sequence produce the same macro state hash");

    const auto path_a = std::filesystem::temp_directory_path() / "simplat-blocks-a.snapshot";
    const auto path_b = std::filesystem::temp_directory_path() / "simplat-blocks-b.snapshot";
    std::string error;
    check(a.save(path_a, error), "snapshot A saves: " + error);
    check(b.save(path_b, error), "snapshot B saves: " + error);
    auto read_all = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    check(read_all(path_a) == read_all(path_b), "same seed and action sequence produce byte-identical snapshots");

    sim::World restored;
    restored.initialize(1, 1);
    check(restored.load(path_a, error), "block snapshot loads: " + error);
    check(restored.grid_hash() == a.grid_hash(), "block stack round-trips through the snapshot");
    check(restored.state_hash() == a.state_hash(), "macro state round-trips with blocks");
    check(restored.agents[0].micro_x == a.agents[0].micro_x && restored.agents[0].micro_y == a.agents[0].micro_y,
          "agent micro position round-trips");
    check(restored.agents[0].position_height == a.agents[0].position_height, "agent standing height round-trips");
    check(restored.block_types().size() == a.block_types().size(), "block registry survives load");
    std::filesystem::remove(path_a);
    std::filesystem::remove(path_b);
}


// ---------------------------------------------------------------------------
// F4: cities, suburbs, mayor, clay -> brick, snapshot v4
// ---------------------------------------------------------------------------
constexpr uint8_t block_wood() { return 2; }
constexpr uint8_t block_kiln() { return 4; }

size_t count_events(const sim::World& world, sim::EventType type) {
    size_t count = 0;
    for (size_t i = 0; i < world.chronicle.size(); ++i)
        count += world.chronicle.at(i).type == uint16_t(type);
    return count;
}

void pin_agent(sim::World& world, sim::Id id, uint16_t mx, uint16_t my, uint8_t ux, uint8_t uy) {
    sim::Agent& agent = world.agents[id];
    agent.x = mx;
    agent.y = my;
    agent.micro_x = ux;
    agent.micro_y = uy;
    agent.location = world.region_at(mx, my);
    agent.destination = sim::invalid_id;
    const uint32_t index = sim::WorldGrid::macro_index(mx, my, world.grid.width());
    agent.position_height = sim::micro_surface_height(world.grid.micro_at(index, ux, uy));
    agent.energy = 100;
    // F7: a hand-placed agent must re-anchor the drawn position, exactly like the
    // engine does on spawn/load and on every logical move.
    world.sync_agent_visual(id);
}

// Place one block at (mx,my,ux,uy) with agent 0 standing on the target cell, so
// the reach rules are satisfied on any terrain height.
bool place_with_agent(sim::World& world, uint16_t mx, uint16_t my, uint8_t ux, uint8_t uy, uint8_t type,
                      std::string& diagnostic) {
    sim::Agent& agent = world.agents[0];
    agent.x = mx;
    agent.y = my;
    agent.micro_x = ux;
    agent.micro_y = uy;
    agent.destination = sim::invalid_id;
    agent.energy = 100;
    const uint32_t index = sim::WorldGrid::macro_index(mx, my, world.grid.width());
    agent.position_height = sim::micro_surface_height(world.grid.micro_at(index, ux, uy));
    return world.place_block(0, mx, my, ux, uy, type, &diagnostic);
}

// A 5x5 metre ring (perimeter of a 7x7 block footprint) inside one macro cell,
// enclosing a 3x3 interior at offsets 3..5.
constexpr uint8_t ring_offsets[16][2] = {
    {2, 2}, {3, 2}, {4, 2}, {5, 2}, {6, 2},
    {2, 3}, {6, 3}, {2, 4}, {6, 4}, {2, 5}, {6, 5},
    {2, 6}, {3, 6}, {4, 6}, {5, 6}, {6, 6},
};

void place_ring(sim::World& world, uint16_t mx, uint16_t my) {
    std::string diagnostic;
    for (const auto& offset : ring_offsets) {
        const bool ok = place_with_agent(world, mx, my, offset[0], offset[1], block_wood(), diagnostic);
        check(ok, "ring block placement succeeds: " + diagnostic);
    }
}

void equalize_status(sim::World& world) {
    for (sim::Id id : world.active_agent_ids()) {
        sim::Agent& agent = world.agents[id];
        agent.core = {50, 50, 50, 50, 50};
        agent.traits = {50, 50, 50, 50, 50};
        agent.energy = 80;
        agent.destination = sim::invalid_id;
    }
}

class MayorPolicyMod final : public sim::Mod {
public:
    explicit MayorPolicyMod(uint32_t chosen) : chosen_(chosen) {}
    std::string_view name() const noexcept override { return "test.mayor_policy"; }
    void on_register(sim::ModRegistrar& registrar) override {
        registered = registrar.add_policy(
            "mayor_selection",
            [this](sim::World&, std::string_view policy, uint32_t city, uint32_t& choice) {
                if (policy != "mayor_selection" || city != 0) return false;
                choice = chosen_;
                return true;
            });
        unknown_accepted = registrar.add_policy(
            "not_a_policy", [](sim::World&, std::string_view, uint32_t, uint32_t&) { return false; });
    }
    void on_tick(sim::World&, uint64_t) override {}
    bool registered{false};
    bool unknown_accepted{false};
private:
    uint32_t chosen_{};
};

void test_city_ring_detection() {
    sim::World world;
    world.initialize(404, 4, 24, 16);
    const uint16_t mx = 6, my = 6;
    place_ring(world, mx, my);
    check(world.cities.empty(), "no city is formed before the world-update sub-step");
    check(count_events(world, sim::EventType::CityFormed) == 0, "no CityFormed before the step");

    world.step(1);
    check(world.cities.size() == 1, "a closed ring of blocks forms exactly one city");
    check(count_events(world, sim::EventType::CityFormed) == 1, "CityFormed is emitted exactly once");
    const sim::City& city = world.cities.front();
    check(city.id == 0 && city.active, "the first city gets CityId 0 and is active");
    check(city.center_macro_x == mx && city.center_macro_y == my, "city center is the ring centroid");
    check(city.cells.size() == 25, "city cells are the 16 ring blocks plus the 9 enclosed micro cells");
    check(city.territory.size() == (size_t(world.width) * world.height + 63) / 64, "territory mask covers every macro cell");
    check(city.population >= 1, "an agent inside the ring counts toward the population");
    check(city.mayor != sim::invalid_id, "a populated city gets a mayor");

    // Adding more blocks to the same ring must not create a duplicate city.
    std::string diagnostic;
    check(place_with_agent(world, mx, my, 2, 2, block_wood(), diagnostic), "extra block on the ring succeeds");
    world.step(3);
    check(world.cities.size() == 1, "an already-enclosed ring never forms a second city");
    check(count_events(world, sim::EventType::CityFormed) == 1, "CityFormed stays exactly once");

    // A second, disjoint ring becomes a second city with its own id.
    place_ring(world, 14, 6);
    world.step(1);
    check(world.cities.size() == 2, "a separate closed ring forms a second city");
    check(world.cities[1].id == 1, "city ids are assigned incrementally");
    check(count_events(world, sim::EventType::CityFormed) == 2, "one CityFormed per city");

    // Breaking the ring's probe cell retires the city after the abandonment
    // hysteresis window instead of flapping.
    pin_agent(world, 0, mx, my, 2, 2);
    check(world.remove_block(0, mx, my, 2, 2, &diagnostic), "ring block removal succeeds");
    pin_agent(world, 0, mx, my, 2, 2);
    check(world.remove_block(0, mx, my, 2, 2, &diagnostic), "second ring block removal succeeds");
    world.step(sim::city_abandon_ticks + sim::city_maintenance_interval);
    check(!world.cities[0].active, "a city whose ring cell stays broken is retired");
    check(count_events(world, sim::EventType::CityAbandoned) == 1, "CityAbandoned is emitted once");
}

void test_mayor_selection() {
    // Deterministic tiebreak: identical status => lowest agent id.
    {
        sim::World world;
        world.initialize(505, 6, 24, 16);
        equalize_status(world);
        pin_agent(world, 0, 6, 6, 3, 3);
        pin_agent(world, 1, 6, 6, 4, 4);
        place_ring(world, 6, 6);
        pin_agent(world, 0, 6, 6, 3, 3);
        pin_agent(world, 1, 6, 6, 4, 4);
        world.step(1);
        check(world.cities.size() == 1, "mayor world formed a city");
        check(world.cities.front().mayor == 0, "equal status resolves to the lowest agent id");
    }
    // Mayor death: the replacement is elected at the next frame start.
    {
        sim::World world;
        world.initialize(505, 6, 24, 16);
        equalize_status(world);
        pin_agent(world, 0, 6, 6, 3, 3);
        pin_agent(world, 1, 6, 6, 4, 4);
        place_ring(world, 6, 6);
        pin_agent(world, 0, 6, 6, 3, 3);
        pin_agent(world, 1, 6, 6, 4, 4);
        world.step(1);
        check(world.cities.front().mayor == 0, "mayor starts as agent 0");
        world.locations[world.agents[0].location].resources[size_t(sim::ResourceKind::Food)] = 0;
        world.agents[0].inventory = {};
        world.agents[0].items = {};
        world.agents[0].energy = 0;
        world.agents[0].zero_energy_ticks = 5000;
        world.agents[0].core.endurance = 0;
        pin_agent(world, 1, 6, 6, 4, 4);
        world.step(1);
        check(!world.agents[0].active, "starved mayor dies");
        pin_agent(world, 1, 6, 6, 4, 4);
        world.step(1);
        check(world.cities.front().mayor == 1, "the surviving resident becomes mayor after a mayoral death");
    }
    // Mod policy override.
    {
        sim::World plain;
        plain.initialize(606, 6, 24, 16);
        equalize_status(plain);
        pin_agent(plain, 0, 6, 6, 3, 3);
        pin_agent(plain, 5, 6, 6, 4, 4);
        place_ring(plain, 6, 6);
        pin_agent(plain, 0, 6, 6, 3, 3);
        pin_agent(plain, 5, 6, 6, 4, 4);
        plain.step(1);
        check(plain.cities.front().mayor == 0, "without a policy the built-in tiebreak wins");

        sim::World world;
        world.initialize(606, 6, 24, 16);
        MayorPolicyMod mod(5);
        world.add_mod(mod);
        check(mod.registered, "a mod can register the mayor_selection policy");
        check(!mod.unknown_accepted, "an unknown policy name is rejected");
        equalize_status(world);
        pin_agent(world, 0, 6, 6, 3, 3);
        pin_agent(world, 5, 6, 6, 4, 4);
        place_ring(world, 6, 6);
        pin_agent(world, 0, 6, 6, 3, 3);
        pin_agent(world, 5, 6, 6, 4, 4);
        world.step(1);
        check(world.cities.front().mayor == 5, "the mod policy overrides the built-in mayor choice");
        check(!world.mod_errors().empty(), "the rejected unknown policy leaves a diagnostic");
    }
}

void test_suburbs() {
    sim::World world;
    world.initialize(707, 4, 32, 16);
    equalize_status(world);
    pin_agent(world, 0, 6, 6, 3, 3);
    place_ring(world, 6, 6);
    pin_agent(world, 0, 6, 6, 3, 3);
    world.step(1);
    check(world.cities.size() == 1, "suburb test formed a city");

    // A 2x2 block cluster outside the ring: 4 blocks -> candidate.
    std::string diagnostic;
    const uint16_t sx = 16, sy = 9;
    check(place_with_agent(world, sx, sy, 2, 2, block_wood(), diagnostic), "suburb block 1");
    check(place_with_agent(world, sx, sy, 3, 2, block_wood(), diagnostic), "suburb block 2");
    check(place_with_agent(world, sx, sy, 2, 3, block_wood(), diagnostic), "suburb block 3");
    check(place_with_agent(world, sx, sy, 3, 3, block_wood(), diagnostic), "suburb block 4");
    world.step(1);
    check(world.suburbs.empty(), "a fresh cluster is only a candidate");

    // Hysteresis: not a suburb before the persistence window, a suburb after it.
    world.step(sim::suburb_persist_ticks - 1);
    check(world.suburbs.empty(), "a cluster younger than suburb_persist_ticks is not a suburb yet");
    world.step(sim::city_maintenance_interval);
    check(world.suburbs.size() == 1 && world.suburbs.front().active, "a persistent cluster becomes an active suburb");
    check(count_events(world, sim::EventType::SuburbFormed) == 1, "SuburbFormed is emitted exactly once");
    check(world.suburbs.front().city == 0, "the suburb is attached to the nearest active city");
    check(world.suburbs.front().cells.size() >= sim::suburb_min_blocks, "the suburb recorded its built cells");
}

void test_clay_gathering() {
    sim::World world;
    world.initialize(2024, 8, 64, 32);
    check(!world.clay_nodes.empty(), "river banks spawn deterministic clay nodes");
    sim::World twin;
    twin.initialize(2024, 8, 64, 32);
    bool same_nodes = world.clay_nodes.size() == twin.clay_nodes.size();
    for (size_t i = 0; same_nodes && i < world.clay_nodes.size(); ++i)
        same_nodes = world.clay_nodes[i].micro_index == twin.clay_nodes[i].micro_index &&
                     world.clay_nodes[i].amount == twin.clay_nodes[i].amount;
    check(same_nodes, "clay node placement is deterministic for the same seed");

    const sim::ClayNode node = world.clay_nodes.front();
    const uint32_t node_macro = node.micro_index / sim::micro_per_macro_area;
    const uint16_t mx = uint16_t(node_macro % world.width);
    const uint16_t my = uint16_t(node_macro / world.width);
    const uint8_t ux = uint8_t(node.micro_index % sim::micro_per_macro_axis);
    const uint8_t uy = uint8_t((node.micro_index % sim::micro_per_macro_area) / sim::micro_per_macro_axis);
    sim::Agent& agent = world.agents[0];
    agent.x = mx;
    agent.y = my;
    agent.micro_x = ux;
    agent.micro_y = uy;
    agent.energy = 100;
    const uint32_t index = sim::WorldGrid::macro_index(mx, my, world.grid.width());
    agent.position_height = sim::micro_surface_height(world.grid.micro_at(index, ux, uy));
    agent.items[size_t(sim::ItemKind::Tool)] = 0;

    std::string diagnostic;
    check(!world.gather_clay(0, &diagnostic), "clay gathering is tool-tier gated");
    check(diagnostic.find("tool tier 1") != std::string::npos, "clay tool diagnostic names the gate: " + diagnostic);

    agent.items[size_t(sim::ItemKind::Tool)] = 1;
    agent.item_quality[size_t(sim::ItemKind::Tool)] = 0;
    const uint16_t before = world.clay_nodes.front().amount;
    check(world.execute_action(sim::Id(sim::BuiltinAction::GatherClay), 0, 0, 0),
          "GatherClay built-in action dispatches: " + world.last_action_error());
    check(world.agents[0].clay > 0, "the agent carries gathered clay");
    check(world.clay_nodes.front().amount < before, "the clay node depletes");
    check(count_events(world, sim::EventType::ClayGathered) == 1, "ClayGathered reaches the chronicle");

    world.agents[0].x = 0;
    world.agents[0].y = 0;
    world.agents[0].micro_x = 0;
    world.agents[0].micro_y = 0;
    world.agents[0].position_height = 0;
    check(!world.gather_clay(0, &diagnostic), "an agent away from the river cannot gather clay");
    check(diagnostic.find("no clay node") != std::string::npos, "out-of-reach clay diagnostic is explicit: " + diagnostic);
}

void test_brick_production() {
    sim::World world;
    world.initialize(303, 4, 32, 24);
    sim::Agent& agent = world.agents[0];
    agent.x = 8;
    agent.y = 8;
    agent.micro_x = 5;
    agent.micro_y = 5;
    agent.energy = 100;
    agent.items[size_t(sim::ItemKind::Tool)] = 1;
    agent.item_quality[size_t(sim::ItemKind::Tool)] = 0;
    const uint32_t index = sim::WorldGrid::macro_index(8, 8, world.grid.width());
    agent.position_height = sim::micro_surface_height(world.grid.micro_at(index, 5, 5));
    agent.clay = 4;
    std::string diagnostic;
    check(!world.fire_brick(0, &diagnostic), "firing requires an adjacent kiln");
    check(diagnostic.find("core.kiln") != std::string::npos, "missing-kiln diagnostic is explicit: " + diagnostic);

    check(place_with_agent(world, 8, 8, 5, 5, block_kiln(), diagnostic), "kiln block placement succeeds: " + diagnostic);
    check(world.fire_brick(0, &diagnostic), "firing starts next to a kiln: " + diagnostic);
    check(world.agents[0].fire_timer == sim::brick_fire_ticks, "the firing timer starts at brick_fire_ticks");
    check(world.agents[0].clay == 4 - sim::clay_per_brick, "firing consumes clay up front");

    world.step(sim::brick_fire_ticks - 1);
    check(world.agents[0].brick == 0, "no brick is produced before the timer elapses");
    check(world.agents[0].fire_timer == 1, "one tick remains before the brick");
    world.step(1);
    check(world.agents[0].brick == 1, "one brick is produced when the timer reaches zero");
    check(world.agents[0].fire_timer == 0, "the firing timer clears");
    check(count_events(world, sim::EventType::BrickFired) == 1, "BrickFired reaches the chronicle");

    pin_agent(world, 0, 8, 8, 5, 5);
    world.agents[0].clay = sim::clay_per_brick - 1;
    check(!world.fire_brick(0, &diagnostic), "firing with too little clay fails");
    check(diagnostic.find("needs 2") != std::string::npos, "clay-shortage diagnostic is explicit: " + diagnostic);
}

void test_snapshot_v5_roundtrip() {
    sim::World world;
    world.initialize(707, 4, 24, 16);
    equalize_status(world);
    pin_agent(world, 0, 6, 6, 3, 3);
    place_ring(world, 6, 6);
    pin_agent(world, 0, 6, 6, 5, 5);
    world.step(1);
    check(world.cities.size() == 1, "v4 round-trip world formed a city");

    std::string diagnostic;
    world.agents[0].items[size_t(sim::ItemKind::Tool)] = 1;
    world.agents[0].item_quality[size_t(sim::ItemKind::Tool)] = 0;
    check(place_with_agent(world, 6, 6, 5, 5, block_kiln(), diagnostic), "v4 kiln placement: " + diagnostic);
    world.agents[0].clay = 4;
    check(world.fire_brick(0, &diagnostic), "v4 firing starts: " + diagnostic);

    const auto path = std::filesystem::temp_directory_path() / "simplat-blocks-v4.snapshot";
    std::string error;
    check(world.save(path, error), "v4 snapshot saves: " + error);
    {
        std::ifstream in(path);
        std::string magic;
        in >> magic;
        check(magic == "SIMPLAT22", "save writes the v8 magic (SIMPLAT22)");
    }
    const uint64_t expected_state = world.state_hash();
    const uint64_t expected_grid = world.grid_hash();
    sim::World restored;
    restored.initialize(1, 1);
    check(restored.load(path, error), "v4 snapshot loads: " + error);
    check(restored.state_hash() == expected_state, "v4 preserves the F4 state hash (cities, dirty queue, materials)");
    check(restored.grid_hash() == expected_grid, "v4 preserves every micro cell");
    check(restored.cities.size() == 1 && restored.cities[0].cells == world.cities[0].cells,
          "v4 round-trips the city ring/interior cells");
    check(restored.cities[0].mayor == world.cities[0].mayor && restored.cities[0].population == world.cities[0].population,
          "v4 round-trips the mayor and population");
    check(restored.clay_nodes.size() == world.clay_nodes.size(), "v4 round-trips clay nodes");
    check(restored.agents[0].clay == world.agents[0].clay && restored.agents[0].brick == world.agents[0].brick &&
              restored.agents[0].fire_timer == world.agents[0].fire_timer,
          "v4 round-trips agent clay, brick and the firing timer");
    world.step(sim::brick_fire_ticks);
    restored.step(sim::brick_fire_ticks);
    check(world.state_hash() == restored.state_hash(), "a loaded v4 world replays identically");
    std::filesystem::remove(path);
}

void test_city_steady_state_allocation() {
    sim::World world;
    world.initialize(808, 1, 24, 16);
    place_ring(world, 6, 6);
    world.step(1);
    check(world.cities.size() == 1, "allocation probe formed a city");
    // F7: keep the lone agent permanently ineligible for the kiln bootstrap (no
    // tool, and no craftable tool), so this window measures city maintenance plus
    // the rejected per-tick AI path instead of a one-off construction-site
    // allocation that the kiln bootstrap would legitimately make.
    world.agents[0].items[size_t(sim::ItemKind::Tool)] = 0;
    world.agents[0].core.strength = 0;
    world.agents[0].core.intellect = 0;
    const size_t before = g_allocations.load();
    world.step(200);
    check(g_allocations.load() == before, "steady-state city maintenance performs no heap allocation");
    size_t kiln_blocks = 0;
    for (size_t mi = 0; mi < world.grid.macro_count(); ++mi)
        for (const sim::MicroCell& cell : world.grid.macro_at(uint32_t(mi)).micros)
            for (uint8_t k = 0; k < cell.block_count; ++k) kiln_blocks += cell.blocks[k] == block_kiln();
    check(kiln_blocks == 0, "a tool-less city agent never starts the kiln bootstrap");
}

// ---------------------------------------------------------------------------
// F5: continuous sub-cell positions and autonomous construction
// ---------------------------------------------------------------------------
uint8_t block_brick() { return 5; }

size_t count_block_type(const sim::World& world, uint8_t type) {
    size_t count = 0;
    for (size_t mi = 0; mi < world.grid.macro_count(); ++mi)
        for (const sim::MicroCell& cell : world.grid.macro_at(uint32_t(mi)).micros)
            for (uint8_t k = 0; k < cell.block_count; ++k)
                count += cell.blocks[k] == type;
    return count;
}

void test_agent_subcell_position() {
    sim::World world;
    world.initialize(913, 120, 32, 24);
    sim::World twin;
    twin.initialize(913, 120, 32, 24);
    bool valid = true, deterministic = true, varied = false;
    for (size_t i = 0; i < world.agents.size(); ++i) {
        const sim::Agent& a = world.agents[i];
        const sim::Agent& b = twin.agents[i];
        valid = valid && a.micro_x < 10 && a.micro_y < 10 && a.micro_fx >= 0.f && a.micro_fx < 1.f &&
                a.micro_fy >= 0.f && a.micro_fy < 1.f;
        deterministic = deterministic && a.micro_x == b.micro_x && a.micro_y == b.micro_y &&
                        a.micro_fx == b.micro_fx && a.micro_fy == b.micro_fy;
        varied = varied || a.micro_x != 5 || a.micro_y != 5 || a.micro_fx > 0.f || a.micro_fy > 0.f;
    }
    check(valid, "agent sub-cell positions are a valid micro cell + offset in [0,1)");
    check(deterministic, "random initial sub-cell positions are deterministic for the same seed");
    check(varied, "agents are not locked to micro (5,5)");

    bool distinct_in_macro = false;
    for (size_t i = 0; i < world.agents.size() && !distinct_in_macro; ++i)
        for (size_t j = i + 1; j < world.agents.size() && !distinct_in_macro; ++j) {
            const sim::Agent& a = world.agents[i];
            const sim::Agent& b = world.agents[j];
            if (a.x != b.x || a.y != b.y) continue;
            distinct_in_macro = a.micro_x != b.micro_x || a.micro_y != b.micro_y || a.micro_fx != b.micro_fx ||
                                a.micro_fy != b.micro_fy;
        }
    check(distinct_in_macro, "agents sharing one macro cell have different continuous positions");

    sim::World wander_a;
    wander_a.initialize(914, 60, 24, 16);
    sim::World wander_b;
    wander_b.initialize(914, 60, 24, 16);
    std::vector<float> before_fx;
    before_fx.reserve(wander_a.active_agent_ids().size());
    for (sim::Id id : wander_a.active_agent_ids()) before_fx.push_back(wander_a.agents[id].micro_fx);
    wander_a.step(4);
    wander_b.step(4);
    bool wander_deterministic = wander_a.active_agent_ids().size() == wander_b.active_agent_ids().size();
    bool wander_moved = false;
    for (size_t k = 0; k < wander_a.active_agent_ids().size() && wander_deterministic; ++k) {
        const sim::Agent& a = wander_a.agents[wander_a.active_agent_ids()[k]];
        const sim::Agent& b = wander_b.agents[wander_b.active_agent_ids()[k]];
        wander_deterministic = a.micro_x == b.micro_x && a.micro_y == b.micro_y && a.micro_fx == b.micro_fx &&
                               a.micro_fy == b.micro_fy;
        wander_moved = wander_moved || a.micro_fx != before_fx[k] ||
                       a.micro_y != wander_a.agents[wander_a.active_agent_ids()[k]].micro_y;
    }
    check(wander_deterministic, "sub-cell wander is deterministic for the same seed and tick");
    check(wander_moved, "idle agents wander inside their micro cell");
    bool bounded = true;
    for (sim::Id id : wander_a.active_agent_ids())
        bounded = bounded && wander_a.agents[id].micro_fx >= 0.f && wander_a.agents[id].micro_fx < 1.f &&
                  wander_a.agents[id].micro_fy >= 0.f && wander_a.agents[id].micro_fy < 1.f;
    check(bounded, "wander keeps the sub-cell offsets bounded");
}

// Drive one agent through gather -> fire -> autonomous hut construction.
void test_agent_builds_hut() {
    sim::World world;
    world.initialize(515, 1, 32, 24);
    equalize_status(world);
    pin_agent(world, 0, 6, 6, 3, 3);
    place_ring(world, 6, 6);
    pin_agent(world, 0, 6, 6, 3, 3);
    world.step(1);
    check(world.cities.size() == 1, "hut test formed a city");
    check(world.block_type_name(block_brick()) == "core.brick", "built-in core.brick keeps id 5");

    check(!world.clay_nodes.empty(), "hut test world has a clay deposit");
    const sim::ClayNode node = world.clay_nodes.front();
    const uint32_t node_macro = node.micro_index / sim::micro_per_macro_area;
    const uint16_t node_mx = uint16_t(node_macro % world.width);
    const uint16_t node_my = uint16_t(node_macro / world.width);
    const uint8_t node_ux = uint8_t(node.micro_index % sim::micro_per_macro_axis);
    const uint8_t node_uy = uint8_t((node.micro_index % sim::micro_per_macro_area) / sim::micro_per_macro_axis);

    // Phase 1: gather clay through the public action.
    sim::Agent& builder = world.agents[0];
    builder.items[size_t(sim::ItemKind::Tool)] = 1;
    builder.item_quality[size_t(sim::ItemKind::Tool)] = 0;
    pin_agent(world, 0, node_mx, node_my, node_ux, node_uy);
    std::string diagnostic;
    for (int round = 0; round < 8 && world.agents[0].clay < sim::clay_per_brick * 5; ++round)
        check(world.gather_clay(0, &diagnostic), "the agent gathers clay: " + diagnostic);
    check(world.agents[0].clay >= sim::clay_per_brick * 5, "the agent has enough clay for five bricks");

    // Phase 2: a kiln and five fired bricks.
    check(place_with_agent(world, node_mx, node_my, node_ux, node_uy, block_kiln(), diagnostic),
          "the agent places a kiln: " + diagnostic);
    for (int brick = 0; brick < 5; ++brick) {
        pin_agent(world, 0, node_mx, node_my, node_ux, node_uy);
        check(world.fire_brick(0, &diagnostic), "the agent starts firing brick " + std::to_string(brick) + ": " + diagnostic);
        for (int t = 0; t < sim::brick_fire_ticks && world.agents[0].brick <= brick; ++t) world.step(1);
        check(world.agents[0].brick > brick, "brick " + std::to_string(brick) + " is produced");
    }
    check(world.agents[0].brick >= 5, "the agent holds at least five bricks");

    // Phase 3: put the builder in the city and let its AI construct the hut.
    // Flatten the city macro so the two-high hut genuinely needs a climb.
    const uint32_t city_macro = sim::WorldGrid::macro_index(6, 6, world.grid.width());
    for (uint8_t uy = 0; uy < sim::micro_per_macro_axis; ++uy)
        for (uint8_t ux = 0; ux < sim::micro_per_macro_axis; ++ux)
            world.grid.micro_at(city_macro, ux, uy).base_height = 0;
    world.locations[world.agents[0].location].resources[size_t(sim::ResourceKind::Food)] = 5000;
    world.agents[0].inventory[size_t(sim::ResourceKind::Food)] = 100;
    pin_agent(world, 0, 6, 6, 3, 3);
    world.agents[0].energy = 100;
    const uint16_t bricks_before = world.agents[0].brick;
    size_t ticks = 0;
    for (; ticks < 1200 && count_events(world, sim::EventType::StructureCompleted) == 0; ++ticks) {
        if (world.agents[0].energy < 70) world.agents[0].energy = 100;
        world.step(1);
    }
    check(count_events(world, sim::EventType::StructureCompleted) == 1,
          "an agent autonomously completes the hut and StructureCompleted fires once");
    check(world.construction_sites.size() == 1, "the autonomous builder created one construction site");
    if (!world.construction_sites.empty()) {
        check(world.construction_sites.front().complete, "the blueprint progress is complete");
        check(world.construction_sites.front().built_count == world.construction_sites.front().built.size(),
              "every blueprint cell is marked built");
    }
    check(count_events(world, sim::EventType::Climbed) >= 1, "the two-high hut forces the builder to climb");
    check(count_block_type(world, block_brick()) >= 4, "the hut placed four core.brick blocks");
    check(world.agents[0].brick + 4 <= bricks_before, "building consumed one brick per placed block");
    check(ticks < 1200, "the hut completes in bounded time");
}

void test_construction_snapshot_roundtrip() {
    sim::World world;
    world.initialize(717, 1, 32, 24);
    equalize_status(world);
    pin_agent(world, 0, 6, 6, 3, 3);
    place_ring(world, 6, 6);
    pin_agent(world, 0, 6, 6, 3, 3);
    world.step(1);
    world.agents[0].brick = 6;
    world.agents[0].energy = 100;
    pin_agent(world, 0, 6, 6, 3, 3);
    world.locations[world.agents[0].location].resources[size_t(sim::ResourceKind::Food)] = 5000;
    size_t ticks = 0;
    for (; ticks < 400 && world.construction_sites.empty(); ++ticks) world.step(1);
    check(!world.construction_sites.empty(), "snapshot test created a construction site");
    for (; ticks < 400 && world.construction_sites.front().built_count < 2; ++ticks) world.step(1);
    check(world.construction_sites.front().built_count >= 2, "snapshot test placed at least two blocks");

    const auto path = std::filesystem::temp_directory_path() / "simplat-blocks-v5.snapshot";
    std::string error;
    check(world.save(path, error), "v5 construction snapshot saves: " + error);
    const uint64_t expected_state = world.state_hash();
    const uint64_t expected_grid = world.grid_hash();
    sim::World restored;
    restored.initialize(1, 1);
    check(restored.load(path, error), "v5 construction snapshot loads: " + error);
    check(restored.state_hash() == expected_state, "v5 preserves construction progress in the state hash");
    check(restored.grid_hash() == expected_grid, "v5 preserves every placed block");
    check(restored.construction_sites.size() == world.construction_sites.size(), "v5 round-trips the site list");
    if (!restored.construction_sites.empty()) {
        check(restored.construction_sites.front().built == world.construction_sites.front().built,
              "v5 round-trips the per-cell built flags");
        check(restored.construction_sites.front().origin_cell == world.construction_sites.front().origin_cell,
              "v5 round-trips the site origin");
    }
    check(restored.agents[0].micro_fx == world.agents[0].micro_fx &&
              restored.agents[0].micro_fy == world.agents[0].micro_fy,
          "v5 round-trips the continuous sub-cell position exactly");
    for (int t = 0; t < 400 && count_events(world, sim::EventType::StructureCompleted) == 0; ++t) world.step(1);
    for (int t = 0; t < 400 && count_events(restored, sim::EventType::StructureCompleted) == 0; ++t) restored.step(1);
    check(count_events(restored, sim::EventType::StructureCompleted) == 1,
          "a loaded v5 construction completes the hut identically");
    check(world.state_hash() == restored.state_hash(), "a loaded v5 construction replays to the same state");
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// F6: autonomous economy, faith/visions and patroll dialogue
// ---------------------------------------------------------------------------
void test_autonomous_economy_loop() {
    sim::World world;
    world.initialize(515, 1, 32, 24);
    check(!world.clay_nodes.empty(), "economy test world has clay");
    const sim::ClayNode node = world.clay_nodes.front();
    const uint32_t node_macro = node.micro_index / sim::micro_per_macro_area;
    const uint16_t mx = uint16_t(node_macro % world.width);
    const uint16_t my = uint16_t(node_macro / world.width);
    sim::Agent& builder = world.agents[0];
    builder.items[size_t(sim::ItemKind::Tool)] = 1;
    builder.item_quality[size_t(sim::ItemKind::Tool)] = 0;
    std::string diagnostic;
    place_ring(world, mx, my);
    check(place_with_agent(world, mx, my, 4, 4, block_kiln(), diagnostic),
          "economy test places a kiln: " + diagnostic);
    pin_agent(world, 0, mx, my, 3, 3);
    world.step(1);
    check(world.cities.size() == 1, "economy test formed a city");
    world.agents[0].brick = 0;
    world.agents[0].clay = 0;
    world.agents[0].fire_timer = 0;
    world.agents[0].short_goal = 0;
    world.agents[0].energy = 100;
    pin_agent(world, 0, mx, my, 3, 3);
    world.locations[world.agents[0].location].resources[size_t(sim::ResourceKind::Food)] = 5000;
    world.agents[0].inventory[size_t(sim::ResourceKind::Food)] = 100;

    // No action calls: only world.step drives the whole clay -> brick -> hut loop.
    size_t ticks = 0;
    for (; ticks < 2000 && count_events(world, sim::EventType::StructureCompleted) == 0; ++ticks)
        world.step(1);
    check(count_events(world, sim::EventType::StructureCompleted) == 1,
          "an agent with no intervention gathers, fires and builds a hut");
    check(count_events(world, sim::EventType::ClayGathered) >= 4, "the autonomous agent gathered clay");
    check(count_events(world, sim::EventType::BrickFired) >= 4, "the autonomous agent fired bricks");
    check(count_block_type(world, block_brick()) >= 4, "the autonomous hut has four brick blocks");
    check(ticks < 2000, "the autonomous economy loop completes in bounded time");
}

void test_economy_seeks_kiln_across_macros() {
    sim::World world;
    world.initialize(616, 1, 32, 24);
    sim::Agent& builder = world.agents[0];
    builder.items[size_t(sim::ItemKind::Tool)] = 1;
    builder.item_quality[size_t(sim::ItemKind::Tool)] = 0;
    std::string diagnostic;
    pin_agent(world, 0, 12, 0, 5, 5);
    check(world.place_block(0, 12, 0, 5, 5, block_kiln(), &diagnostic), "kiln placement for the seek test");
    pin_agent(world, 0, 14, 0, 5, 5);
    world.agents[0].clay = sim::clay_per_brick;
    world.agents[0].brick = 0;
    world.agents[0].energy = 100;
    world.locations[world.agents[0].location].resources[size_t(sim::ResourceKind::Food)] = 5000;
    for (int t = 0; t < 40 && world.agents[0].x > 12; ++t) world.step(1);
    check(world.agents[0].x < 14, "an agent with clay walks toward a kiln in another macro");
}

void test_faith_inheritance_from_parents() {
    sim::World world;
    world.initialize(717, 2, 24, 16);
    world.agents[0].age = world.agents[1].age = 25;
    world.agents[0].birth_cooldown = world.agents[1].birth_cooldown = 0;
    world.agents[0].energy = world.agents[1].energy = 100;
    world.agents[0].inventory[size_t(sim::ResourceKind::Food)] = 50;
    world.agents[1].inventory[size_t(sim::ResourceKind::Food)] = 50;
    pin_agent(world, 0, 6, 6, 3, 3);
    pin_agent(world, 1, 6, 6, 4, 3);
    world.agents[0].faith = 0;
    world.agents[0].faith_devotion = 80;
    world.agents[0].faith_doubt = 10;
    world.agents[1].faith = 1;
    world.agents[1].faith_devotion = 40;
    world.agents[1].faith_doubt = 20;
    for (sim::Agent& agent : world.agents) {
        for (auto& relation : agent.relations) {
            relation.peer = sim::invalid_id;
            relation.trust = 0;
            relation.grudge = 0;
            relation.affinity = 0;
        }
        for (auto& relation : agent.relations) {
            if (relation.peer == sim::invalid_id) {
                relation.peer = agent.location == world.agents[0].location ? 1 : 0;
                break;
            }
        }
    }
    world.agents[0].relations[0] = {1, 20, 0, 60};
    world.agents[1].relations[0] = {0, 20, 0, 60};
    world.locations[world.agents[0].location].resources[size_t(sim::ResourceKind::Food)] = 5000;
    sim::Id child = sim::invalid_id;
    for (int t = 0; t < 6000 && child == sim::invalid_id; ++t) {
        world.step(1);
        for (size_t i = world.chronicle.size(); i > 0; --i) {
            const sim::Event& event = world.chronicle.at(i - 1);
            if (event.type != uint16_t(sim::EventType::Birth)) break;
            child = event.subject;
        }
    }
    check(child != sim::invalid_id && child < world.agents.size(), "faith inheritance test produced a child");
    if (child < world.agents.size()) {
        check(world.agents[child].faith == 0,
              "the child inherits the more devout parent's faith");
        check(world.agents[child].faith_devotion <= 100 && world.agents[child].faith_doubt <= 100,
              "inherited devotion/doubt stay normalized");
    }
}

void test_visions_and_conversion() {
    sim::World world;
    world.initialize(818, 2, 24, 16);
    world.agents[0].faith = 255;
    world.agents[0].faith_devotion = 0;
    world.agents[0].faith_doubt = 0;
    std::string diagnostic;
    check(world.receive_vision(0, 1, &diagnostic), "a non-believer receives a vision: " + diagnostic);
    check(world.agents[0].faith == 1, "a vision converts a non-believer to the vision's faith");
    check(count_events(world, sim::EventType::Vision) == 1, "Vision is recorded");
    check(count_events(world, sim::EventType::FaithChanged) == 1, "FaithChanged is recorded on conversion");
    std::ostringstream story;
    sim::render_story(world, story, 50);
    check(story.str().find("dreamed of") != std::string::npos,
          "the story log renders a vision referencing a real faith");
    check(story.str().find("the river") != std::string::npos,
          "the vision story names the object of worship");

    world.agents[1].faith = 0;
    world.agents[1].faith_devotion = 80;
    world.agents[1].faith_doubt = 10;
    const uint8_t old_devotion = world.agents[1].faith_devotion;
    const uint8_t old_doubt = world.agents[1].faith_doubt;
    check(world.receive_vision(1, 0, &diagnostic), "a devout believer receives a vision: " + diagnostic);
    check(world.agents[1].faith == 0, "a faithful vision does not convert");
    check(world.agents[1].faith_devotion != old_devotion || world.agents[1].faith_doubt != old_doubt,
          "a faithful vision moves devotion or doubt");
}

void test_dialogue_effects_and_schema() {
    const auto dir = std::filesystem::temp_directory_path() / "simplat-patroll-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    {
        std::ofstream out(dir / "a.json");
        out << R"({"id":"test.faith","category":"faith","when_conditions":{"city":false,"max_doubt":100},)"
            << R"("template_slots":["{name} tells {other} about {deity} at {location}"],)"
            << R"("effects":[{"kind":"relationship","trust":5,"affinity":3},)"
            << R"({"kind":"belief","faith":"core.river","devotion":10},)"
            << R"({"kind":"goal","goal":"seek_clay"},{"kind":"action","action":"preach"}]})";
    }
    sim::World world;
    world.initialize(919, 2, 24, 16);
    pin_agent(world, 0, 6, 6, 3, 3);
    pin_agent(world, 1, 6, 6, 4, 3);
    std::string error;
    check(world.load_patroll_directory(dir, &error), "patroll directory loads: " + error);
    check(world.dialogue_fragments().size() == 1, "one patroll fragment is parsed");
    const sim::Faith* river = nullptr;
    for (const sim::Faith& faith : world.faiths()) if (faith.name == "core.river") river = &faith;
    check(river != nullptr, "the faith registry exposes core.river");
    std::string diagnostic;
    check(world.run_dialogue(0, &diagnostic), "two agents hold a dialogue: " + diagnostic);
    check(count_events(world, sim::EventType::Dialogue) == 1, "Dialogue is recorded");
    int relation_trust = 0;
    for (const auto& relation : world.agents[0].relations)
        if (relation.peer == 1) relation_trust = relation.trust;
    check(relation_trust >= 5, "dialogue shifts the relationship");
    if (river) check(world.agents[1].faith == river->id, "dialogue belief effect changes the listener's faith");
    check(world.agents[1].short_goal == uint8_t(sim::ShortGoal::SeekClay), "dialogue sets the listener goal");
    check(world.agents[0].short_goal == uint8_t(sim::ShortGoal::Preach), "dialogue action enqueues preaching");
    check(world.agents[0].dialogue_cooldown == sim::dialogue_cooldown_ticks, "dialogue sets a cooldown");
    std::ostringstream log;
    sim::render_chronicle(world, log, 20, "dialogue");
    check(log.str().find("tells") != std::string::npos && log.str().find("{name}") == std::string::npos,
          "dialogue text is slot-substituted in the chronicle");

    const auto empty = dir / "empty";
    std::filesystem::create_directories(empty);
    check(world.load_patroll_directory(empty, &error), "an empty corpus is a graceful no-op");
    check(world.dialogue_fragments().empty(), "an empty corpus leaves no fragments");
    check(!world.run_dialogue(0, &diagnostic), "dialogue without a corpus reports a diagnostic");
    check(diagnostic.find("no patroll") != std::string::npos, "the empty-corpus diagnostic is explicit: " + diagnostic);

    const auto broken = dir / "broken";
    std::filesystem::create_directories(broken);
    {
        std::ofstream out(broken / "broken.json");
        out << "{\"id\": incomplete";
    }
    check(world.load_patroll_directory(broken, &error), "a malformed corpus does not throw");
    check(world.dialogue_fragments().empty(), "malformed files are skipped");
    check(!world.data_errors().empty(), "malformed files leave a data diagnostic");
    std::filesystem::remove_all(dir);
}

void test_snapshot_v7_state() {
    sim::World world;
    world.initialize(1001, 4, 24, 16);
    world.agents[0].faith = 2;
    world.agents[0].faith_devotion = 61;
    world.agents[0].faith_doubt = 7;
    world.agents[0].short_goal = uint8_t(sim::ShortGoal::SeekKiln);
    world.agents[0].goal_target = 12345;
    world.agents[0].dialogue_partner = 2;
    world.agents[0].dialogue_cooldown = 37;
    world.agents[0].stone = 3;
    world.agents[0].visual_micro_x = 12.5f;
    world.agents[0].visual_micro_y = 7.25f;
    world.agents[0].move_progress = 0.34f;
    const auto path = std::filesystem::temp_directory_path() / "simplat-blocks-v7.snapshot";
    std::string error;
    check(world.save(path, error), "v7 snapshot saves: " + error);
    sim::World restored;
    restored.initialize(1, 1);
    check(restored.load(path, error), "v7 snapshot loads: " + error);
    check(restored.agents[0].faith == 2 && restored.agents[0].faith_devotion == 61 &&
              restored.agents[0].faith_doubt == 7,
          "v7 round-trips faith state");
    check(restored.agents[0].short_goal == uint8_t(sim::ShortGoal::SeekKiln) &&
              restored.agents[0].goal_target == 12345,
          "v7 round-trips short-term goals");
    check(restored.agents[0].dialogue_partner == 2 && restored.agents[0].dialogue_cooldown == 37,
          "v7 round-trips dialogue state");
    check(restored.agents[0].stone == 3, "v7 round-trips gathered stone");
    check(restored.agents[0].visual_micro_x == 12.5f && restored.agents[0].visual_micro_y == 7.25f &&
              restored.agents[0].move_progress == 0.34f,
          "v7 round-trips the visual interpolation trail exactly");
    check(restored.state_hash() == world.state_hash(), "v7 round-trips the deterministic macro hash");
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// F7: visual interpolation and the autonomous kiln bootstrap
// ---------------------------------------------------------------------------
void test_gather_stone_action() {
    sim::World world;
    world.initialize(20, 1, 32, 24);
    check(!world.stone_nodes.empty(), "the world generates stone outcrops on mountain terrain");
    bool on_mountain = true;
    for (const sim::StoneNode& node : world.stone_nodes)
        on_mountain = on_mountain &&
                      world.terrain[node.micro_index / sim::micro_per_macro_area] == sim::TerrainKind::Mountain;
    check(on_mountain, "every stone outcrop sits on a mountain macro cell");

    const sim::StoneNode node = world.stone_nodes.front();
    const uint32_t macro = node.micro_index / sim::micro_per_macro_area;
    const uint16_t mx = uint16_t(macro % world.width), my = uint16_t(macro / world.width);
    const uint8_t ux = uint8_t(node.micro_index % sim::micro_per_macro_axis);
    const uint8_t uy = uint8_t((node.micro_index % sim::micro_per_macro_area) / sim::micro_per_macro_axis);
    pin_agent(world, 0, mx, my, ux, uy);
    sim::Agent& agent = world.agents[0];
    agent.items[size_t(sim::ItemKind::Tool)] = 0;
    agent.item_quality[size_t(sim::ItemKind::Tool)] = 0;
    const auto action = sim::Id(sim::BuiltinAction::GatherStone);
    check(!world.execute_action(action, 0, 0, 0), "stone gathering without a tool is rejected");
    check(world.last_action_error().find("tool tier") != std::string::npos,
          "stone tool-tier diagnostic is explicit: " + world.last_action_error());
    agent.items[size_t(sim::ItemKind::Tool)] = 1;
    agent.item_quality[size_t(sim::ItemKind::Tool)] = 0;
    check(world.execute_action(action, 0, 0, 0), "a tier-1 tool gathers stone: " + world.last_action_error());
    check(world.agents[0].stone > 0, "gathering adds stone to the agent");
    check(count_events(world, sim::EventType::StoneGathered) == 1, "StoneGathered reaches the chronicle");

    pin_agent(world, 0, 0, 0, 5, 5);
    if (world.terrain[0] != sim::TerrainKind::Mountain) {
        check(!world.execute_action(action, 0, 0, 0), "stone gathering needs an outcrop within reach");
        check(world.last_action_error().find("no stone outcrop within reach") != std::string::npos,
              "stone reach diagnostic is explicit: " + world.last_action_error());
    }
}

// The integer cell updates on the tick of the move; the drawn position follows
// over the next ticks (fixed speed, no RNG) and snaps onto the cell when done.
void test_visual_interpolation() {
    sim::World world;
    world.initialize(515, 1, 32, 24);
    equalize_status(world);
    pin_agent(world, 0, 6, 6, 3, 3);
    place_ring(world, 6, 6);
    pin_agent(world, 0, 6, 6, 3, 3);
    world.step(1);
    check(world.cities.size() == 1, "visual-interpolation world formed a city");
    const uint32_t city_macro = sim::WorldGrid::macro_index(6, 6, world.grid.width());
    for (uint8_t uy = 0; uy < sim::micro_per_macro_axis; ++uy)
        for (uint8_t ux = 0; ux < sim::micro_per_macro_axis; ++ux)
            world.grid.micro_at(city_macro, ux, uy).base_height = 0;
    sim::Agent& builder = world.agents[0];
    builder.items[size_t(sim::ItemKind::Tool)] = 1;
    builder.item_quality[size_t(sim::ItemKind::Tool)] = 0;
    builder.brick = 6;
    builder.energy = 100;
    world.locations[builder.location].resources[size_t(sim::ResourceKind::Food)] = 5000;
    builder.inventory[size_t(sim::ResourceKind::Food)] = 100;
    pin_agent(world, 0, 6, 6, 3, 3);

    bool saw_trail = false;       // an intermediate frame existed
    bool saw_lag_on_move = false; // the integer cell changed while the trail lagged
    bool between = true, progress_valid = true, bounded = true;
    float last_visual_x = builder.visual_micro_x, last_visual_y = builder.visual_micro_y;
    uint16_t last_x = builder.x, last_y = builder.y;
    uint8_t last_mx = builder.micro_x, last_my = builder.micro_y;
    for (int t = 0; t < 200 && count_events(world, sim::EventType::StructureCompleted) == 0; ++t) {
        if (world.agents[0].energy < 70) world.agents[0].energy = 100;
        world.step(1);
        const sim::Agent& a = world.agents[0];
        const float logical_x = float(a.x) * 10.f + float(a.micro_x) + a.micro_fx;
        const float logical_y = float(a.y) * 10.f + float(a.micro_y) + a.micro_fy;
        progress_valid = progress_valid && a.move_progress >= 0.f && a.move_progress <= 1.f &&
                         std::isfinite(a.visual_micro_x) && std::isfinite(a.visual_micro_y);
        if (a.move_progress >= 1.f) {
            between = between && a.visual_micro_x == logical_x && a.visual_micro_y == logical_y;
        } else {
            const float lo_x = std::min(a.visual_from_x, logical_x), hi_x = std::max(a.visual_from_x, logical_x);
            const float lo_y = std::min(a.visual_from_y, logical_y), hi_y = std::max(a.visual_from_y, logical_y);
            between = between && a.visual_micro_x >= lo_x - 1e-4f && a.visual_micro_x <= hi_x + 1e-4f &&
                      a.visual_micro_y >= lo_y - 1e-4f && a.visual_micro_y <= hi_y + 1e-4f;
            saw_trail = saw_trail || a.visual_micro_x != logical_x || a.visual_micro_y != logical_y;
        }
        const bool moved = a.x != last_x || a.y != last_y || a.micro_x != last_mx || a.micro_y != last_my;
        if (moved) saw_lag_on_move = saw_lag_on_move || a.move_progress < 1.f;
        bounded = bounded && std::hypot(a.visual_micro_x - last_visual_x,
                                        a.visual_micro_y - last_visual_y) < 1.5f;
        last_visual_x = a.visual_micro_x; last_visual_y = a.visual_micro_y;
        last_x = a.x; last_y = a.y; last_mx = a.micro_x; last_my = a.micro_y;
    }
    check(count_events(world, sim::EventType::StructureCompleted) == 1,
          "the interpolation world still completes its hut");
    check(saw_trail, "a moving agent is drawn between cells on intermediate ticks");
    check(saw_lag_on_move, "the integer cell updates before the visual trail arrives");
    check(between, "the visual position stays on the leg between its origin and the target");
    check(progress_valid, "visual interpolation state stays finite and in [0,1]");
    check(bounded, "metre-scale moves glide instead of teleporting");
    // The trail may still be in flight on the completion tick; the public re-anchor
    // helper is what tests/mods use after repositioning an agent by hand.
    world.sync_agent_visual(0);
    const sim::Agent& settled = world.agents[0];
    check(settled.move_progress == 1.f &&
              settled.visual_micro_x == float(settled.x) * 10.f + float(settled.micro_x) + settled.micro_fx &&
              settled.visual_micro_y == float(settled.y) * 10.f + float(settled.micro_y) + settled.micro_fy,
          "sync_agent_visual snaps the trail exactly onto the authoritative cell");
}

// Zero intervention: a city ring + a tool is enough for agents to gather stone,
// raise the first kiln, then run the F6 clay -> brick -> hut economy by themselves.
void test_autonomous_kiln_bootstrap() {
    sim::World world;
    world.initialize(20, 1, 32, 24);
    check(!world.stone_nodes.empty(), "the bootstrap world has stone outcrops");
    check(!world.clay_nodes.empty(), "the bootstrap world has clay deposits");
    bool kiln_plan = false;
    for (const sim::Blueprint& plan : world.blueprints())
        kiln_plan = kiln_plan || (plan.name == "core.kiln" && plan.cells.size() == 1 &&
                                  plan.cells[0].dx == 0 && plan.cells[0].dy == 0 && plan.cells[0].dz == 0 &&
                                  plan.cells[0].block_type == block_kiln());
    check(kiln_plan, "the core.kiln blueprint is one kiln block (1x1x1)");
    check(world.blueprints().size() == 2, "the blueprint registry holds core.hut and core.kiln");

    const sim::StoneNode node = world.stone_nodes.front();
    const uint32_t node_macro = node.micro_index / sim::micro_per_macro_area;
    const uint16_t mx = uint16_t(node_macro % world.width), my = uint16_t(node_macro / world.width);
    pin_agent(world, 0, mx, my, 3, 3);
    place_ring(world, mx, my);
    pin_agent(world, 0, mx, my, 3, 3);
    world.step(1);
    check(world.cities.size() == 1, "the bootstrap world formed a city");
    check(count_block_type(world, block_kiln()) == 0, "the bootstrap world starts without a kiln");

    const uint32_t city_macro = sim::WorldGrid::macro_index(mx, my, world.grid.width());
    for (uint8_t uy = 0; uy < sim::micro_per_macro_axis; ++uy)
        for (uint8_t ux = 0; ux < sim::micro_per_macro_axis; ++ux)
            world.grid.micro_at(city_macro, ux, uy).base_height = 0;
    sim::Agent& builder = world.agents[0];
    builder.items[size_t(sim::ItemKind::Tool)] = 1;
    builder.item_quality[size_t(sim::ItemKind::Tool)] = 0;
    builder.energy = 100;
    builder.brick = 0;
    builder.clay = 0;
    builder.stone = 0;
    world.locations[builder.location].resources[size_t(sim::ResourceKind::Food)] = 5000;
    builder.inventory[size_t(sim::ResourceKind::Food)] = 100;
    pin_agent(world, 0, mx, my, 3, 3);

    bool lag_bounded = true;
    size_t ticks = 0;
    for (; ticks < 3000 && count_block_type(world, block_brick()) < 4; ++ticks) {
        if (world.agents[0].energy < 70) world.agents[0].energy = 100;
        world.step(1);
        const sim::Agent& a = world.agents[0];
        const float logical_x = float(a.x) * 10.f + float(a.micro_x) + a.micro_fx;
        const float logical_y = float(a.y) * 10.f + float(a.micro_y) + a.micro_fy;
        lag_bounded = lag_bounded && std::hypot(a.visual_micro_x - logical_x,
                                                a.visual_micro_y - logical_y) <= 22.5f;
    }
    check(ticks < 3000, "the bootstrap economy completes in bounded time");
    check(count_events(world, sim::EventType::StoneGathered) >= 1, "agents gathered stone from the mountains");
    check(count_block_type(world, block_kiln()) >= 1, "agents built the first kiln block");
    check(count_events(world, sim::EventType::ClayGathered) >= sim::clay_per_brick * 2,
          "the F6 clay loop took over once the kiln existed");
    check(count_events(world, sim::EventType::BrickFired) >= 4, "agents fired bricks after the kiln");
    check(count_block_type(world, block_brick()) >= 4, "agents built the hut on top of the bootstrapped economy");
    bool hut_complete = false, kiln_complete = false;
    for (const sim::ConstructionSite& site : world.construction_sites) {
        if (!site.complete) continue;
        const std::string& name = world.blueprints()[site.blueprint].name;
        hut_complete = hut_complete || name == "core.hut";
        kiln_complete = kiln_complete || name == "core.kiln";
    }
    check(kiln_complete, "the kiln construction site completed");
    check(hut_complete, "the hut construction site completed");
    check(lag_bounded, "the visual trail never lags more than two macro tiles behind");
}

void test_mod_free_golden() {
    // F8: the intent channel must be completely inert without an intent mod.
    // grid_test asserts this fingerprint for the F7 engine; repeating it here
    // pins the no-mod path against accidental per-agent intent work.
    sim::World world;
    world.initialize(1, 120, 128, 48);
    check(!world.mod_intents_enabled(), "mod intents are off by default");
    world.step(200);
    std::ostringstream output;
    sim::render_status(world, output);
    sim::render_map(world, output);
    check(fnv1a(output.str()) == 0x03770b9ce7c37016ULL,
          "macro ASCII golden is byte-identical with the F8 engine and no mod");
}

void test_zoom_state_machine_linkage() {
    // Compile-time linkage guard: the block/height model is what the renderer
    // consumes. This keeps the two deliverables coupled without SFML here.
    static_assert(sizeof(sim::MicroCell) == 8, "renderer reads 8-byte micro cells");
    static_assert(sim::micro_block_capacity == 4, "SFML overlay assumes at most four stack layers");
}
}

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
    test_place_reach_and_climb();
    test_tool_tier_gate();
    test_stack_bounds_and_remove();
    test_builtin_action_dispatch();
    test_no_allocation_on_success();
    test_determinism_and_snapshot();
    test_city_ring_detection();
    test_mayor_selection();
    test_suburbs();
    test_clay_gathering();
    test_brick_production();
    test_snapshot_v5_roundtrip();
    test_agent_subcell_position();
    test_agent_builds_hut();
    test_construction_snapshot_roundtrip();
    test_autonomous_economy_loop();
    test_economy_seeks_kiln_across_macros();
    test_faith_inheritance_from_parents();
    test_visions_and_conversion();
    test_dialogue_effects_and_schema();
    test_gather_stone_action();
    test_visual_interpolation();
    test_autonomous_kiln_bootstrap();
    test_snapshot_v7_state();
    test_city_steady_state_allocation();
    test_mod_free_golden();
    test_zoom_state_machine_linkage();
    if (failures) {
        std::fprintf(stderr, "blocks_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("blocks_test: OK\n");
    return 0;
}
