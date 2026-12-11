// Multi-scale world grid regression tests.
//
// Covers the task's acceptance criteria that are not already exercised by
// simplat_smoke: micro-cell determinism, index-helper round trips, byte-identical
// macro ASCII output (golden FNV fingerprints captured from the pre-refactor
// build), renderer zoom dispatch, and v1/v2 -> v3 snapshot migration.
#include "sim/engine.hpp"
#include "sim/render.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

uint64_t fnv1a(const std::string& text) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char ch : text) {
        h ^= ch;
        h *= 0x100000001b3ULL;
    }
    return h;
}

bool same_micros(const sim::WorldGrid& a, const sim::WorldGrid& b) {
    if (a.macro_count() != b.macro_count() || a.width() != b.width() || a.height() != b.height()) return false;
    for (size_t mi = 0; mi < a.macro_count(); ++mi) {
        const sim::MacroCell& ma = a.macro_at(uint32_t(mi));
        const sim::MacroCell& mb = b.macro_at(uint32_t(mi));
        for (size_t k = 0; k < sim::micro_per_macro_area; ++k) {
            if (ma.micros[k].elevation != mb.micros[k].elevation || ma.micros[k].detail != mb.micros[k].detail) return false;
            if (ma.micros[k].base_height != mb.micros[k].base_height) return false;
            if (ma.micros[k].block_count != mb.micros[k].block_count) return false;
            for (uint8_t b = 0; b < ma.micros[k].block_count; ++b) if (ma.micros[k].blocks[b] != mb.micros[k].blocks[b]) return false;
        }
    }
    return true;
}

// Recomputes a macro cell's derived means from its micros; load() must do this.
bool means_consistent(const sim::WorldGrid& grid) {
    for (size_t mi = 0; mi < grid.macro_count(); ++mi) {
        const sim::MacroCell& macro = grid.macro_at(uint32_t(mi));
        uint32_t elevation = 0, moisture = 0;
        for (const sim::MicroCell& cell : macro.micros) {
            elevation += cell.elevation;
            moisture += sim::micro_moisture(cell);
        }
        if (macro.mean_elevation != uint8_t(elevation / sim::micro_per_macro_area)) return false;
        if (macro.mean_moisture != uint8_t(moisture / sim::micro_per_macro_area)) return false;
    }
    return true;
}

void test_layout_and_index_helpers() {
    static_assert(sizeof(sim::MicroCell) == 8, "MicroCell must stay an 8-byte POD");
    static_assert(sizeof(sim::MacroCell) == 802, "MacroCell is 100 8-byte micros + 2 derived bytes");
    static_assert(std::is_trivially_copyable_v<sim::MacroCell>);

    sim::WorldGrid grid;
    check(grid.empty(), "fresh grid is empty");
    grid.resize(4, 3);
    check(grid.width() == 4 && grid.height() == 3, "grid dimensions");
    check(grid.macro_count() == 12, "macro count");
    check(grid.micro_count() == 12 * sim::micro_per_macro_area, "micro count is 100 per macro");

    // Global index <-> (macro, micro_x, micro_y) round trip, with a unique value
    // written through one access path and read through the other.
    for (uint16_t my = 0; my < 3; ++my) {
        for (uint16_t mx = 0; mx < 4; ++mx) {
            for (uint8_t uy = 0; uy < sim::micro_per_macro_axis; ++uy) {
                for (uint8_t ux = 0; ux < sim::micro_per_macro_axis; ++ux) {
                    const uint32_t gi = sim::WorldGrid::micro_index(mx, my, ux, uy, 4);
                    check(gi < grid.micro_count(), "micro_index in range");
                    sim::MicroCell& cell = grid.micro_at(gi);
                    cell.elevation = uint8_t((gi * 7) & 0xFF);
                    cell.detail = uint8_t((gi * 13) & 0xFF);
                    const uint32_t macro = gi / sim::micro_per_macro_area;
                    const uint32_t offset = gi % sim::micro_per_macro_area;
                    const sim::MicroCell& other = grid.micro_at(macro, uint16_t(offset % 10), uint16_t(offset / 10));
                    check(&cell == &other, "micro_at(global) and micro_at(macro,x,y) alias the same cell");
                    check(&other == &grid.macro_at(mx, my).micros[size_t(uy) * 10 + ux], "micro cell maps into its owning macro");
                }
            }
        }
    }

    // Within a macro cell the 100 micros are one contiguous run of 2-byte PODs.
    for (uint32_t mi = 0; mi < uint32_t(grid.macro_count()); ++mi) {
        for (uint16_t y = 0; y < 10; ++y) {
            for (uint16_t x = 0; x < 10; ++x) {
                const sim::MicroCell* p = &grid.micro_at(mi, x, y);
                if (x + 1 < 10) check(p + 1 == &grid.micro_at(mi, uint16_t(x + 1), y), "micro_x stride is one MicroCell");
                if (x == 9 && y + 1 < 10) check(p + 1 == &grid.micro_at(mi, 0, uint16_t(y + 1)), "micro rows are contiguous");
            }
        }
    }

    grid.clear();
    check(grid.empty() && grid.macro_count() == 0, "clear empties the grid");
}

void test_rng_stream_split() {
    // WorldMacro must remain the legacy identity so pre-refactor saves, terrain
    // and agent streams are untouched; the new streams must be distinct.
    check(sim::rng_stream_seed(123, sim::RngStreamId::WorldMacro) == 123, "macro stream keeps legacy seed");
    const uint64_t micro = sim::rng_stream_seed(123, sim::RngStreamId::WorldMicro);
    const uint64_t agent = sim::rng_stream_seed(123, sim::RngStreamId::Agent);
    check(micro != 123 && agent != 123 && micro != agent, "micro and agent streams are separate from macro");
    check(sim::rng_stream_seed(124, sim::RngStreamId::WorldMicro) != micro, "micro stream tracks the seed");
}

void test_micro_determinism() {
    sim::World a, b;
    a.initialize(42, 120, 64, 32);
    b.initialize(42, 120, 64, 32);
    check(a.grid.micro_count() == size_t(a.width) * a.height * sim::micro_per_macro_area, "micro layer covers every macro cell");
    check(same_micros(a.grid, b.grid), "same seed produces identical micro content");
    check(a.grid_hash() == b.grid_hash(), "same seed produces identical grid hash");
    check(means_consistent(a.grid), "generated macro means derive from micros");

    a.step(60);
    b.step(60);
    check(same_micros(a.grid, b.grid), "micro content stable across ticks for the same seed");
    check(a.grid_hash() == b.grid_hash(), "grid hash stable after stepping");
    check(a.state_hash() == b.state_hash(), "macro state hash remains the existing deterministic contract");

    sim::World c;
    c.initialize(43, 120, 64, 32);
    check(!same_micros(a.grid, c.grid), "different seed produces different micro content");
    check(a.grid_hash() != c.grid_hash(), "different seed produces a different grid hash");

    // The micro layer must actually vary: at least two terrain kinds and more
    // than one elevation value.
    bool terrain_variety = false, elevation_variety = false;
    const sim::MicroCell& first = a.grid.micro_at(0);
    for (uint32_t gi = 1; gi < uint32_t(a.grid.micro_count()) && !(terrain_variety && elevation_variety); ++gi) {
        const sim::MicroCell& cell = a.grid.micro_at(gi);
        if (sim::micro_terrain(cell) != sim::micro_terrain(first)) terrain_variety = true;
        if (cell.elevation != first.elevation) elevation_variety = true;
    }
    check(terrain_variety && elevation_variety, "micro layer is not uniform");
    check(!a.grid.empty(), "initialized world has a micro grid");
}

void test_macro_ascii_golden() {
    // Fingerprints captured from the pre-refactor build (NO_COLOR=1). Any change
    // to macro output, including folding micro state into state_hash(), fails.
    struct Golden { uint64_t seed; uint32_t agents; uint16_t w, h; uint32_t ticks; uint64_t fnv; };
    const Golden cases[] = {
        {1, 120, 128, 48, 200, 0x03770b9ce7c37016ULL},
        {42, 300, 128, 48, 200, 0x8b7a016ba1f38b4dULL},
        {12345, 80, 96, 40, 150, 0xac9d1d2ab74bb6f0ULL},
    };
    for (const Golden& golden : cases) {
        sim::World world;
        world.initialize(golden.seed, golden.agents, golden.w, golden.h);
        world.step(golden.ticks);
        std::ostringstream output;
        sim::render_status(world, output);
        sim::render_map(world, output);
        check(fnv1a(output.str()) == golden.fnv,
              "macro ASCII byte-identical for seed " + std::to_string(golden.seed));
        check(world.grid.micro_count() > 0, "golden world still has micro data");

        std::ostringstream explicit_macro;
        sim::render_map(world, explicit_macro, sim::ZoomLevel::Macro);
        check(explicit_macro.str() == output.str().substr(output.str().find("WORLD ")),
              "ZoomLevel::Macro dispatch matches the legacy renderer");
    }
}

void test_zoom_dispatch() {
    sim::World world;
    world.initialize(7, 20, 32, 24);

    std::ostringstream macro_once, macro_twice, micro_once, micro_twice;
    sim::render_map(world, macro_once);
    sim::render_map(world, macro_twice, sim::ZoomLevel::Macro);
    sim::render_map(world, micro_once, sim::ZoomLevel::Micro);
    sim::render_map(world, micro_twice, sim::ZoomLevel::Micro);
    check(macro_once.str() == macro_twice.str(), "macro dispatch is stable");
    check(micro_once.str() == micro_twice.str(), "micro dispatch is stable");
    check(micro_once.str().find("MICRO ") != std::string::npos, "micro view identifies its zoom level");
    check(micro_once.str() != macro_once.str(), "micro view differs from macro view");
    check(micro_once.str().find(" |") != std::string::npos, "micro view carries the right-hand height column");
    for (unsigned char ch : micro_once.str()) check(ch < 0x80, "micro view is pure ASCII");

    // Block stacks overlay as a count digit in the ASCII micro view, matching
    // the SFML overlay. Mutate a cell that is certainly inside the viewport.
    const int viewport_x = std::max(0, int(world.grid.width()) * int(sim::micro_per_macro_axis) / 2 - 40) + 5;
    const int viewport_y = std::max(0, int(world.grid.height()) * int(sim::micro_per_macro_axis) / 2 - 12) + 5;
    sim::MicroCell& stack_cell = world.grid.micro_at(
        sim::WorldGrid::macro_index(uint16_t(viewport_x / 10), uint16_t(viewport_y / 10), world.grid.width()),
        uint16_t(viewport_x % 10), uint16_t(viewport_y % 10));
    std::ostringstream micro_flat;
    sim::render_map(world, micro_flat, sim::ZoomLevel::Micro);
    stack_cell.base_height = 3;
    stack_cell.blocks[0] = 1;
    stack_cell.block_count = 1;
    std::ostringstream micro_stacked;
    sim::render_map(world, micro_stacked, sim::ZoomLevel::Micro);
    check(micro_flat.str() != micro_stacked.str(), "ASCII micro view shows placed block stacks");

    const uint64_t hash_before = world.state_hash();
    const uint64_t grid_before = world.grid_hash();
    std::ostringstream again;
    sim::render_map(world, again, sim::ZoomLevel::Micro);
    check(world.state_hash() == hash_before && world.grid_hash() == grid_before, "rendering never mutates world state");

    sim::World empty;
    std::ostringstream no_grid;
    sim::render_map(empty, no_grid, sim::ZoomLevel::Micro);
    check(no_grid.str().find("unavailable") != std::string::npos, "empty world reports an unavailable micro grid");
}

void test_snapshot_v2_roundtrip() {
    const auto path = std::filesystem::temp_directory_path() / "simplat-grid-v2.snapshot";
    sim::World world;
    world.initialize(9, 50, 32, 24);
    world.step(20);

    // Mutate one micro to a value generation would not produce, so a load that
    // silently regenerated instead of deserializing would be caught.
    sim::MicroCell& mutated = world.grid.micro_at(0, 0, 0);
    mutated.elevation = 3;
    sim::set_micro_terrain(mutated, sim::MicroTerrain::Ore);
    sim::set_micro_moisture(mutated, 1);
    mutated.base_height = 4;
    mutated.blocks[0] = 3; // core.stone
    mutated.blocks[1] = 1; // core.dirt
    mutated.block_count = 2;
    const uint64_t expected_grid_hash = world.grid_hash();
    const uint64_t expected_state_hash = world.state_hash();

    std::string error;
    check(world.save(path, error), "v2 save succeeds: " + error);

    {
        std::ifstream in(path);
        std::string magic;
        in >> magic;
        check(magic == "SIMPLAT22", "save writes the v8 magic (SIMPLAT22)");
    }

    sim::World restored;
    restored.initialize(1, 1);
    check(restored.load(path, error), "v2 load succeeds: " + error);
    check(restored.seed == world.seed && restored.tick == world.tick, "v2 preserves seed and tick");
    check(restored.state_hash() == expected_state_hash, "v2 preserves the macro state hash");
    check(restored.grid_hash() == expected_grid_hash, "v2 preserves every micro cell");
    check(means_consistent(restored.grid), "v2 load recomputes macro means");
    const sim::MicroCell& cell = restored.grid.micro_at(0, 0, 0);
    check(cell.elevation == 3 && sim::micro_terrain(cell) == sim::MicroTerrain::Ore && sim::micro_moisture(cell) == 1,
          "v3 deserializes mutated micro content instead of regenerating it");
    check(cell.base_height == 4 && cell.block_count == 2 && cell.blocks[0] == 3 && cell.blocks[1] == 1,
          "v3 round-trips the block stack and terrain height");
    check(sim::micro_surface_height(cell) == 6, "v3 surface height is base plus stack");
    std::filesystem::remove(path);
}

void test_snapshot_bytes_deterministic() {
    // The no-break contract requires identical seed + config to produce a
    // byte-identical snapshot, including the new micro section.
    const auto path_a = std::filesystem::temp_directory_path() / "simplat-grid-det-a.snapshot";
    const auto path_b = std::filesystem::temp_directory_path() / "simplat-grid-det-b.snapshot";
    sim::World a, b;
    a.initialize(2024, 60, 48, 32);
    b.initialize(2024, 60, 48, 32);
    a.step(45);
    b.step(45);
    std::string error;
    check(a.save(path_a, error), "determinism save A: " + error);
    check(b.save(path_b, error), "determinism save B: " + error);
    auto read_all = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    check(read_all(path_a) == read_all(path_b), "same seed produces byte-identical snapshots");
    std::filesystem::remove(path_a);
    std::filesystem::remove(path_b);
}

void test_snapshot_v2_migration() {
    // SIMPLAT16 (v2) predates base heights and block stacks: load must rebuild
    // the deterministic heightmap and leave every stack empty.
    const auto path = std::filesystem::path(SIMPLAT_SOURCE_DIR) / "tests" / "data" / "snapshot_v2.txt";
    {
        std::ifstream in(path);
        std::string magic;
        in >> magic;
        check(magic == "SIMPLAT16", "v2 fixture is a legacy SIMPLAT16 file");
    }
    sim::World migrated;
    std::string error;
    check(migrated.load(path, error), "v2 snapshot loads through migration: " + error);
    check(migrated.seed == 7777 && migrated.tick == 37, "v2 migration preserves seed and tick");
    check(migrated.living_count() == 40, "v2 migration preserves population");
    check(means_consistent(migrated.grid), "v2 migration recomputes macro means");
    size_t stacks = 0;
    for (size_t mi = 0; mi < migrated.grid.macro_count(); ++mi)
        for (const sim::MicroCell& cell : migrated.grid.macro_at(uint32_t(mi)).micros) stacks += cell.block_count;
    check(stacks == 0, "v2 migration leaves block stacks empty");

    sim::World replay;
    replay.initialize(7777, 40, 32, 16);
    replay.step(37);
    check(migrated.state_hash() == replay.state_hash(), "v2 migration matches a fresh replay hash");
    check(same_micros(migrated.grid, replay.grid), "v2 migration reconstructs the same heightmap and micro content");
    check(migrated.grid_hash() == replay.grid_hash(), "v2 migration matches a fresh replay grid hash");
}

void test_snapshot_v1_migration() {
    const auto path = std::filesystem::path(SIMPLAT_SOURCE_DIR) / "tests" / "data" / "snapshot_v1.txt";
    {
        std::ifstream in(path);
        std::string magic;
        in >> magic;
        check(magic == "SIMPLAT15", "v1 fixture is a legacy SIMPLAT15 file");
    }

    sim::World migrated;
    std::string error;
    check(migrated.load(path, error), "v1 snapshot loads through migration: " + error);
    check(migrated.seed == 7777 && migrated.tick == 37, "v1 migration preserves seed and tick");
    check(migrated.living_count() == 40, "v1 migration preserves population");
    check(migrated.grid.micro_count() == size_t(migrated.width) * migrated.height * sim::micro_per_macro_area,
          "v1 migration synthesizes a full micro layer");
    check(means_consistent(migrated.grid), "v1 migration recomputes macro means");

    // The migrated world must equal a fresh deterministic replay of the same
    // seed/config/ticks, including micro content.
    sim::World replay;
    replay.initialize(7777, 40, 64, 32);
    replay.step(37);
    check(migrated.state_hash() == replay.state_hash(), "v1 migration matches a fresh replay hash");
    check(same_micros(migrated.grid, replay.grid), "v1 migration matches a fresh replay micro layer");
    check(migrated.grid_hash() == replay.grid_hash(), "v1 migration matches a fresh replay grid hash");

    // Loading twice is stable.
    sim::World second;
    check(second.load(path, error), "v1 snapshot reloads: " + error);
    check(second.grid_hash() == migrated.grid_hash(), "v1 migration is deterministic");
}


void test_snapshot_v3_migration() {
    // SIMPLAT17 (v3) predates cities, clay and the material chain: load must
    // regenerate the deterministic clay deposits, rebuild no city state, default
    // the agent materials, and otherwise match a fresh replay of the same seed.
    const auto path = std::filesystem::path(SIMPLAT_SOURCE_DIR) / "tests" / "data" / "snapshot_v3.txt";
    {
        std::ifstream in(path);
        std::string magic;
        in >> magic;
        check(magic == "SIMPLAT17", "v3 fixture is a legacy SIMPLAT17 file");
    }
    sim::World migrated;
    std::string error;
    check(migrated.load(path, error), "v3 snapshot loads through migration: " + error);
    check(migrated.seed == 7777 && migrated.tick == 37, "v3 migration preserves seed and tick");
    check(migrated.living_count() == 40, "v3 migration preserves population");
    check(!migrated.clay_nodes.empty(), "v3 migration regenerates clay nodes from seed and terrain");
    check(migrated.cities.empty() && migrated.suburbs.empty(), "v3 migration starts with no city or suburb state");

    sim::World replay;
    replay.initialize(7777, 40, 32, 16);
    replay.step(37);
    bool same_clay = migrated.clay_nodes.size() == replay.clay_nodes.size();
    for (size_t i = 0; same_clay && i < migrated.clay_nodes.size(); ++i)
        same_clay = migrated.clay_nodes[i].micro_index == replay.clay_nodes[i].micro_index &&
                    migrated.clay_nodes[i].amount == replay.clay_nodes[i].amount;
    check(same_clay, "v3 migration regenerates the same clay nodes as a fresh replay");
    check(same_micros(migrated.grid, replay.grid), "v3 migration preserves every micro cell");
    check(migrated.grid_hash() == replay.grid_hash(), "v3 migration matches a fresh replay grid hash");
    check(migrated.state_hash() == replay.state_hash(), "v3 migration matches a fresh replay macro state hash");
}


void test_snapshot_v4_migration() {
    // SIMPLAT18 (v4) predates the F5 continuous sub-cell position and city
    // construction sites. Loading must default offsets to cell centres, leave
    // the site list empty, and otherwise match a fresh replay of the same seed.
    const auto path = std::filesystem::path(SIMPLAT_SOURCE_DIR) / "tests" / "data" / "snapshot_v4.txt";
    {
        std::ifstream in(path);
        std::string magic;
        in >> magic;
        check(magic == "SIMPLAT18", "v4 fixture is a legacy SIMPLAT18 file");
    }
    sim::World migrated;
    std::string error;
    check(migrated.load(path, error), "v4 snapshot loads through migration: " + error);
    check(migrated.seed == 7777 && migrated.tick == 37, "v4 migration preserves seed and tick");
    check(migrated.living_count() == 40, "v4 migration preserves population");
    bool centered = true;
    for (size_t i = 0; i < migrated.agents.size(); ++i)
        centered = centered && migrated.agents[i].micro_fx == 0.5f && migrated.agents[i].micro_fy == 0.5f;
    check(centered, "v4 migration places agents at the cell centre");
    check(migrated.construction_sites.empty(), "v4 migration starts with no construction sites");
    check(!migrated.clay_nodes.empty(), "v4 migration preserves the deterministic clay deposits");

    sim::World replay;
    replay.initialize(7777, 40, 32, 16);
    replay.step(37);
    bool same_clay = migrated.clay_nodes.size() == replay.clay_nodes.size();
    for (size_t i = 0; same_clay && i < migrated.clay_nodes.size(); ++i)
        same_clay = migrated.clay_nodes[i].micro_index == replay.clay_nodes[i].micro_index &&
                    migrated.clay_nodes[i].amount == replay.clay_nodes[i].amount;
    check(same_clay, "v4 migration keeps the same clay nodes as a fresh replay");
    check(same_micros(migrated.grid, replay.grid), "v4 migration preserves every micro cell");
    check(migrated.grid_hash() == replay.grid_hash(), "v4 migration matches a fresh replay grid hash");
    check(migrated.state_hash() == replay.state_hash(), "v4 migration matches a fresh replay macro state hash");
}


void test_snapshot_v5_migration() {
    // SIMPLAT19 (v5) predates religion, goals and dialogue. Loading defaults the
    // new state (non-believer, no goal, no conversation) and otherwise matches a
    // fresh replay of the same seed.
    const auto path = std::filesystem::path(SIMPLAT_SOURCE_DIR) / "tests" / "data" / "snapshot_v5.txt";
    {
        std::ifstream in(path);
        std::string magic;
        in >> magic;
        check(magic == "SIMPLAT19", "v5 fixture is a legacy SIMPLAT19 file");
    }
    sim::World migrated;
    std::string error;
    check(migrated.load(path, error), "v5 snapshot loads through migration: " + error);
    check(migrated.seed == 7777 && migrated.tick == 37, "v5 migration preserves seed and tick");
    check(migrated.living_count() == 40, "v5 migration preserves population");
    bool faith_default = true;
    for (const sim::Agent& agent : migrated.agents) {
        faith_default = faith_default && agent.faith == 255 && agent.faith_devotion == 0 &&
                        agent.faith_doubt == 0 && agent.short_goal == uint8_t(sim::ShortGoal::None) &&
                        agent.dialogue_partner == sim::invalid_id && agent.dialogue_cooldown == 0;
    }
    check(faith_default, "v5 migration defaults faith, goals and dialogue state");
    check(migrated.construction_sites.empty(), "v5 migration has no construction sites");

    sim::World replay;
    replay.initialize(7777, 40, 32, 16);
    replay.step(37);
    check(same_micros(migrated.grid, replay.grid), "v5 migration preserves every micro cell");
    check(migrated.grid_hash() == replay.grid_hash(), "v5 migration matches a fresh replay grid hash");
    check(migrated.state_hash() == replay.state_hash(), "v5 migration matches a fresh replay macro state hash");
}

void test_snapshot_v6_migration() {
    // SIMPLAT20 (v6) predates the F7 visual interpolation trail and stone.
    // Loading must default the trail to the authoritative cell (progress 1),
    // stone to 0, and otherwise match a fresh replay of the same seed.
    const auto path = std::filesystem::path(SIMPLAT_SOURCE_DIR) / "tests" / "data" / "snapshot_v6.txt";
    {
        std::ifstream in(path);
        std::string magic;
        in >> magic;
        check(magic == "SIMPLAT20", "v6 fixture is a legacy SIMPLAT20 file");
    }
    sim::World migrated;
    // load() copies the built-in registries from the target world, so a v6 file
    // (which stores faith ids) needs an initialized destination exactly like the
    // v6 round-trip in blocks_test.
    migrated.initialize(1, 1);
    std::string error;
    check(migrated.load(path, error), "v6 snapshot loads through migration: " + error);
    check(migrated.seed == 7777 && migrated.tick == 37, "v6 migration preserves seed and tick");
    check(migrated.living_count() == 40, "v6 migration preserves population");
    bool visual_default = true;
    for (const sim::Agent& agent : migrated.agents) {
        const float logical_x = float(agent.x) * 10.f + float(agent.micro_x) + agent.micro_fx;
        const float logical_y = float(agent.y) * 10.f + float(agent.micro_y) + agent.micro_fy;
        visual_default = visual_default && agent.stone == 0 && agent.move_progress == 1.f &&
                         agent.visual_micro_x == logical_x && agent.visual_micro_y == logical_y;
    }
    check(visual_default, "v6 migration defaults the visual trail to the authoritative cell and stone to 0");

    sim::World replay;
    replay.initialize(7777, 40, 32, 16);
    replay.step(37);
    check(same_micros(migrated.grid, replay.grid), "v6 migration preserves every micro cell");
    check(migrated.grid_hash() == replay.grid_hash(), "v6 migration matches a fresh replay grid hash");
    check(migrated.state_hash() == replay.state_hash(), "v6 migration matches a fresh replay macro state hash");
    bool stones_equal = migrated.stone_nodes.size() == replay.stone_nodes.size();
    for (size_t i = 0; stones_equal && i < migrated.stone_nodes.size(); ++i)
        stones_equal = migrated.stone_nodes[i].micro_index == replay.stone_nodes[i].micro_index;
    check(stones_equal, "v6 migration regenerates the same stone outcrops as a fresh replay");
}

void test_error_paths() {
    const auto bad = std::filesystem::temp_directory_path() / "simplat-grid-bad.snapshot";
    {
        std::ofstream out(bad);
        out << "GARBAGE 1 2 3\n";
    }
    sim::World world;
    std::string error;
    check(!world.load(bad, error), "unsupported snapshot magic is rejected");
    check(error.find("unsupported snapshot format") != std::string::npos, "unsupported format diagnostic is explicit: " + error);
    std::filesystem::remove(bad);

    bool threw = false;
    std::string message;
    try {
        sim::World oversized;
        oversized.initialize(1, 0, 2000, 2000);
    } catch (const std::invalid_argument& e) {
        threw = true;
        message = e.what();
    }
    check(threw, "oversized micro grid is rejected");
    check(message.find("micro grid too large") != std::string::npos, "oversized world diagnostic names the limit: " + message);
}
}

void test_snapshot_v7_layout_migration() {
    // v8 adds exactly one header token (the mod intent flag) and a MODS section
    // only when mods are attached. Downgrade a mod-free v8 stream to the v7
    // layout and check that it migrates silently.
    const auto path = std::filesystem::temp_directory_path() / "simplat-v7-layout.snapshot";
    sim::World world;
    world.initialize(9, 3, 32, 24);
    world.step(20);
    const uint64_t expected = world.state_hash();
    std::string error;
    check(world.save(path, error), "v8 save succeeds: " + error);
    std::string text;
    {
        std::ifstream in(path, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const size_t newline = text.find('\n');
    check(newline != std::string::npos, "snapshot header line exists");
    std::string header = text.substr(0, newline);
    check(header.rfind("SIMPLAT22 ", 0) == 0, "v8 header starts with SIMPLAT22");
    check(header.size() > 2 && header.compare(header.size() - 2, 2, " 0") == 0,
          "v8 header ends with the two-byte intent flag");
    header.replace(0, 9, "SIMPLAT21");
    header.resize(header.size() - 2);
    text = header + text.substr(newline);
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
    }
    sim::World restored;
    restored.initialize(1, 1);
    check(restored.load(path, error), "v7 layout loads as v8: " + error);
    check(restored.state_hash() == expected, "v7 layout migration preserves the state hash");
    std::filesystem::remove(path);
}

int main() {
    // Goldens are colour-free; force the same rendering mode regardless of env.
    setenv("NO_COLOR", "1", 1);
    test_layout_and_index_helpers();
    test_rng_stream_split();
    test_micro_determinism();
    test_macro_ascii_golden();
    test_zoom_dispatch();
    test_snapshot_v2_roundtrip();
    test_snapshot_bytes_deterministic();
    test_snapshot_v1_migration();
    test_snapshot_v2_migration();
    test_snapshot_v3_migration();
    test_snapshot_v4_migration();
    test_snapshot_v5_migration();
    test_snapshot_v6_migration();
    test_snapshot_v7_layout_migration();
    test_error_paths();
    if (failures) {
        std::fprintf(stderr, "grid_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("grid_test: OK\n");
    return 0;
}
