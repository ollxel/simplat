// F3 zoom + glyph-atlas renderer test.
//
// The zoom state machine, the layout sizing, the cursor-anchor math and the
// footer HUD are SFML-free and unit tested directly. The glyph renderer is
// exercised through a real offscreen sf::RenderTexture (no window): the test
// rasterises the production ViewFrame at all three zoom levels, asserts each
// frame is non-empty, deterministic and distinct from the other levels, and
// inspects the resolved FrameCell grid for agents, settlement footprints and
// block stacks.
//
// A counting global operator new proves the steady-state frame build performs no
// heap allocation. Set SIMPLAT_VIEW_DUMP=<dir> to also write one PNG per level,
// which is how the zoom levels were checked by eye during development.
#include "sim/embedded_font.hpp"
#include "sim/engine.hpp"
#include "sim/render.hpp"
#include "sim/view.hpp"
#include <SFML/Graphics.hpp>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <new>
#include <set>
#include <string>
#include <utility>
#include <vector>

// ---------------------------------------------------------------------------
// Allocation counter (global new/delete override, this binary only)
// ---------------------------------------------------------------------------
namespace {
bool counting_allocations = false;
long long allocation_count = 0;
} // namespace

void* operator new(std::size_t size) {
    if (counting_allocations) ++allocation_count;
    void* pointer = std::malloc(size ? size : 1);
    if (!pointer) throw std::bad_alloc();
    return pointer;
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void* operator new(std::size_t size, std::align_val_t alignment) {
    if (counting_allocations) ++allocation_count;
    void* pointer = nullptr;
    if (posix_memalign(&pointer, std::size_t(alignment), size ? size : 1) != 0) throw std::bad_alloc();
    return pointer;
}
void* operator new[](std::size_t size, std::align_val_t alignment) { return ::operator new(size, alignment); }
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::align_val_t) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::align_val_t) noexcept { std::free(pointer); }

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}
uint64_t image_hash(const sf::Image& image) {
    uint64_t h = 0xcbf29ce484222325ULL;
    const sf::Vector2u size = image.getSize();
    for (unsigned y = 0; y < size.y; ++y)
        for (unsigned x = 0; x < size.x; ++x) {
            const sf::Color c = image.getPixel({x, y});
            for (uint8_t channel : {c.r, c.g, c.b, c.a}) {
                h ^= channel;
                h *= 0x100000001b3ULL;
            }
        }
    return h;
}
size_t distinct_colours(const sf::Image& image) {
    std::set<uint32_t> seen;
    const sf::Vector2u size = image.getSize();
    for (unsigned y = 0; y < size.y; ++y)
        for (unsigned x = 0; x < size.x; ++x) {
            const sf::Color c = image.getPixel({x, y});
            seen.insert((uint32_t(c.r) << 24) | (uint32_t(c.g) << 16) | (uint32_t(c.b) << 8) | c.a);
        }
    return seen.size();
}
size_t non_background(const sf::Image& image) {
    size_t count = 0;
    const sf::Vector2u size = image.getSize();
    for (unsigned y = 0; y < size.y; ++y)
        for (unsigned x = 0; x < size.x; ++x) count += image.getPixel({x, y}) != sf::Color(8, 9, 12);
    return count;
}
// Resolved cell for a world micro position, or nullptr when it is off-window.
const sim::FrameCell* find_cell(const sim::ViewFrame& frame, const sim::ZoomViewport& view,
                                int micro_x, int micro_y) {
    const int per = view.micros_per_cell();
    const int col = micro_x / per - view.origin_cells_x();
    const int row = micro_y / per - view.origin_cells_y();
    if (col < 0 || row < 0 || col >= view.cols || row >= view.rows) return nullptr;
    const std::size_t index = std::size_t(row) * std::size_t(view.cols) + std::size_t(col);
    if (index >= frame.cells().size()) return nullptr;
    return &frame.cells()[index];
}

struct LevelFrame {
    uint64_t hash{};
    size_t painted{};
    size_t colours{};
    size_t drawn_cells{};
};
// Rasterise one level through the production frame builder.
LevelFrame render_level(const sim::World& world, const sim::GlyphAtlas& atlas, sf::RenderTexture& target,
                        sim::ViewFrame& frame, const sim::ZoomViewport& view, const std::string& dump_dir,
                        const char* dump_name) {
    target.clear(sf::Color(8, 9, 12));
    frame.ensure(view, atlas);
    frame.build(world, view, atlas, 0.f, 0.f, false);
    frame.draw(target, atlas);
    target.display();
    const sf::Image image = target.getTexture().copyToImage();
    LevelFrame out;
    out.hash = image_hash(image);
    out.painted = non_background(image);
    out.colours = distinct_colours(image);
    out.drawn_cells = frame.drawn_cells();
    if (!dump_dir.empty()) {
        std::error_code error;
        std::filesystem::create_directories(dump_dir, error);
        const std::filesystem::path path = std::filesystem::path(dump_dir) / dump_name;
        if (!image.saveToFile(path)) std::fprintf(stderr, "view_test: could not write %s\n", path.string().c_str());
    }
    return out;
}
bool habitable(const sim::World& world, int x, int y) {
    if (x < 0 || y < 0 || x >= int(world.width) || y >= int(world.height)) return false;
    const sim::TerrainKind kind = world.terrain_at(uint16_t(x), uint16_t(y));
    return kind != sim::TerrainKind::River && kind != sim::TerrainKind::Ford && kind != sim::TerrainKind::Mountain;
}
// A hearth needs `radius` tiles of buildable ground around it, inside the world,
// so a tier-3 footprint is emitted in full.
bool has_clear_box(const sim::World& world, int x, int y, int radius) {
    for (int dy = -radius; dy <= radius; ++dy)
        for (int dx = -radius; dx <= radius; ++dx)
            if (!habitable(world, x + dx, y + dy)) return false;
    return true;
}
} // namespace

int main() {
    // --- (a) three-level zoom state machine --------------------------------
    {
        sim::CameraZoom zoom;
        check(zoom.is_overview() && zoom.is_macro() && !zoom.is_micro(), "camera starts at OVERVIEW");
        check(zoom.ordinal() == 1, "OVERVIEW is zoom step 1");
        check(zoom.handle_key(true, true, false), "Ctrl+plus is consumed");
        check(zoom.is_region() && zoom.is_macro() && !zoom.is_micro(), "Ctrl+plus steps OVERVIEW -> REGION");
        check(zoom.ordinal() == 2, "REGION is zoom step 2");
        check(zoom.handle_key(true, true, false) && zoom.is_local(), "Ctrl+plus steps REGION -> LOCAL");
        check(zoom.is_local() && zoom.is_micro() && !zoom.is_macro(), "LOCAL is the micro glyph level");
        check(zoom.ordinal() == 3, "LOCAL is zoom step 3");
        check(zoom.handle_key(true, true, false) && zoom.is_local(), "Ctrl+plus at LOCAL stays at LOCAL");
        check(!zoom.zoom_in() && zoom.is_local(), "zoom_in is idempotent at LOCAL");
        check(zoom.handle_key(true, false, true) && zoom.is_region(), "Ctrl+minus steps LOCAL -> REGION");
        check(zoom.handle_key(true, false, true) && zoom.is_overview(), "Ctrl+minus steps REGION -> OVERVIEW");
        check(!zoom.zoom_out() && zoom.is_overview(), "zoom_out is idempotent at OVERVIEW");
        check(!zoom.handle_key(true, true, true) && zoom.is_overview(), "ambiguous plus+minus is ignored");
        check(!zoom.handle_key(false, true, false), "plain plus is not consumed by the zoom machine");
        check(zoom.is_overview(), "plain plus leaves the zoom level unchanged");
        check(zoom.handle_scroll(true, 1.f) && zoom.is_region(), "Ctrl+wheel up steps OVERVIEW -> REGION");
        check(zoom.handle_scroll(true, -1.f) && zoom.is_overview(), "Ctrl+wheel down steps REGION -> OVERVIEW");
        check(!zoom.handle_scroll(false, 1.f) && zoom.is_overview(), "plain wheel is not consumed");
        check(!zoom.handle_scroll(true, 0.f), "a zero wheel delta is not consumed");
        check(zoom.set_level(sim::ViewZoomLevel::Local) && zoom.is_local(), "set_level jumps straight to LOCAL");
        check(!zoom.set_level(sim::ViewZoomLevel::Local), "set_level reports a no-op");
        // The chain is walkable one step at a time in both directions.
        for (int step = 0; step < 2; ++step) check(zoom.zoom_out(), "stepping out walks down one level at a time");
        check(zoom.is_overview(), "two steps out from LOCAL reach OVERVIEW");
        for (int step = 0; step < 2; ++step) check(zoom.zoom_in(), "stepping in walks up one level at a time");
        check(zoom.is_local(), "two steps in from OVERVIEW reach LOCAL");
        check(sim::view_zoom_micros_per_cell(sim::ViewZoomLevel::Overview) == 10, "OVERVIEW glyph covers 10 m");
        check(sim::view_zoom_micros_per_cell(sim::ViewZoomLevel::Region) == 10, "REGION glyph covers 10 m");
        check(sim::view_zoom_micros_per_cell(sim::ViewZoomLevel::Local) == 1, "LOCAL glyph covers 1 m");
        check(sim::view_zoom_name(sim::ViewZoomLevel::Overview) == "OVERVIEW", "level names are stable");
        check(sim::view_zoom_name(sim::ViewZoomLevel::Region) == "REGION", "level names are stable");
        check(sim::view_zoom_name(sim::ViewZoomLevel::Local) == "LOCAL", "level names are stable");
        check(sim::view_zoom_level_count == 3, "there are exactly three zoom levels");

    // --- (c2) continuous wheel zoom, hysteresis, discrete snap ------------
    {
        using sim::ViewZoomLevel;
        sim::CameraZoom zoom;
        const std::array<float, sim::view_zoom_level_count> defaults{1.0f, 2.4f, 36.0f};
        zoom.set_level_defaults(defaults);
        check(zoom.is_overview() && zoom.pixels_per_meter == 1.0f,
              "continuous camera starts at the OVERVIEW default scale");

        // Wheel notches are multiplicative; the level changes only at the
        // threshold, and the world scale never jumps by a whole level.
        int notches = 0;
        zoom.pixels_per_meter = 1.0f;
        while (zoom.is_overview() && notches < 20) {
            check(zoom.handle_wheel(1.f), "plain wheel up changes the continuous scale");
            ++notches;
        }
        check(notches == 4 && zoom.is_region(),
              "wheel-up crosses OVERVIEW -> REGION on the threshold notch (" + std::to_string(notches) + ")");
        check(std::abs(zoom.pixels_per_meter - std::pow(1.25f, 4.f)) < 1e-4f,
              "wheel zoom is multiplicative, not a level jump");

        // 10% hysteresis: an old scale inside the band stays at the new level.
        zoom.level = ViewZoomLevel::Overview;
        zoom.pixels_per_meter = 2.05f;
        check(zoom.handle_wheel(1.f) && zoom.is_region(), "crossing 2.2 enters REGION");
        check(std::abs(zoom.pixels_per_meter - 2.5625f) < 1e-3f, "the entered scale is continuous");
        check(zoom.handle_wheel(-1.f) && zoom.is_region() && zoom.pixels_per_meter < 2.2f,
              "coming back to a scale inside the band stays in REGION (no flap)");
        check(zoom.handle_wheel(-1.f) && zoom.is_overview(),
              "dropping below the 10% down threshold returns to OVERVIEW");

        // REGION <-> LOCAL boundary, both directions.
        zoom.level = ViewZoomLevel::Region;
        zoom.pixels_per_meter = 4.5f;
        check(zoom.handle_wheel(1.f) && zoom.is_local(), "crossing 4.6 enters LOCAL");
        check(zoom.handle_wheel(-1.f) && zoom.is_local() && zoom.pixels_per_meter > 4.14f,
              "returning to 4.5 stays in LOCAL (hysteresis)");
        check(zoom.handle_wheel(-1.f) && zoom.is_region() && zoom.pixels_per_meter < 4.14f,
              "dropping below 4.14 returns to REGION");

        // One large delta cascades through both thresholds.
        zoom.level = ViewZoomLevel::Overview;
        zoom.pixels_per_meter = 1.0f;
        check(zoom.handle_wheel(12.f) && zoom.is_local(), "a large wheel delta cascades OVERVIEW -> LOCAL");
        check(zoom.handle_wheel(-40.f) && zoom.is_overview() && zoom.pixels_per_meter == sim::zoom_ppm_min,
              "zooming far out clamps at the whole-world minimum");
        zoom.level = ViewZoomLevel::Local;
        zoom.pixels_per_meter = sim::zoom_ppm_max;
        check(!zoom.handle_wheel(5.f), "zooming past the maximum is a no-op");
        check(zoom.pixels_per_meter == sim::zoom_ppm_max, "the scale clamps at the atlas maximum");

        // Ctrl+plus/minus stays discrete and snaps to the target level default.
        zoom.level = ViewZoomLevel::Overview;
        zoom.pixels_per_meter = 2.0f;
        check(zoom.zoom_in() && zoom.is_region() && zoom.pixels_per_meter == 2.4f,
              "the discrete step snaps to the REGION default scale");
        check(zoom.zoom_in() && zoom.is_local() && zoom.pixels_per_meter == 36.0f,
              "the discrete step snaps to the LOCAL default scale");
        check(!zoom.zoom_in() && zoom.pixels_per_meter == 36.0f, "the discrete step stops at LOCAL");
        check(zoom.zoom_out() && zoom.is_region() && zoom.pixels_per_meter == 2.4f,
              "the discrete step back snaps to the REGION default");

        // Window-sized defaults stay inside their own hysteresis band.
        const auto sized = sim::zoom_level_defaults(64, 32, 1280, 720, 48.f);
        check(sized[0] >= sim::zoom_ppm_min && sized[0] < sim::zoom_overview_region_ppm,
              "the OVERVIEW default sits below the up threshold");
        check(sized[1] >= sim::zoom_overview_region_ppm * (1.f + sim::zoom_level_hysteresis) &&
                  sized[1] < sim::zoom_region_local_ppm,
              "the REGION default sits inside its band");
        check(sized[2] > sim::zoom_region_local_ppm && sized[2] <= sim::zoom_ppm_max,
              "the LOCAL default sits above the down threshold");
        sim::CameraZoom probe;
        probe.set_level_defaults(sized);
        for (uint8_t level = 0; level < sim::view_zoom_level_count; ++level) {
            probe.level = ViewZoomLevel(level);
            probe.pixels_per_meter = sized[level];
            check(probe.level_for_pixels_per_meter(sized[level], ViewZoomLevel(level)) == ViewZoomLevel(level),
                  "each level's default scale maps back to that level");
        }

        // Continuous layout math: cell size = pixels/metre * metres/cell, never
        // above the atlas resolution.
        const sim::ZoomViewport region_cont =
            sim::zoom_layout_continuous(ViewZoomLevel::Region, 64, 32, 1280, 720, 48.f, 3.0f);
        check(region_cont.cell_px == 30.f && region_cont.micros_per_cell() == 10,
              "continuous REGION layout sizes the glyph from the metre scale");
        check(region_cont.cols == 42 && region_cont.rows == 24, "continuous layout fills the window with glyph cells");
        const sim::ZoomViewport local_cont =
            sim::zoom_layout_continuous(ViewZoomLevel::Local, 64, 32, 1280, 720, 48.f, 4.6f);
        check(local_cont.cell_px == 4.6f && local_cont.micros_per_cell() == 1,
              "continuous LOCAL layout sizes 1 m glyphs");
        check(sim::zoom_layout_continuous(ViewZoomLevel::Region, 64, 32, 1280, 720, 48.f, 1000.f).cell_px == 48.f &&
                  sim::zoom_layout_continuous(ViewZoomLevel::Local, 64, 32, 1280, 720, 48.f, 1000.f).cell_px == 48.f,
              "continuous layouts never exceed the pre-rasterised atlas cell");

        // The world scale is continuous across the level switch: only the glyph
        // granularity changes (a REGION glyph covers 10x the metres of LOCAL).
        const float switch_ppm = sim::zoom_region_local_ppm;
        const sim::ZoomViewport last_region =
            sim::zoom_layout_continuous(ViewZoomLevel::Region, 64, 32, 1280, 720, 48.f, switch_ppm);
        const sim::ZoomViewport first_local =
            sim::zoom_layout_continuous(ViewZoomLevel::Local, 64, 32, 1280, 720, 48.f, switch_ppm);
        check(last_region.cell_px / float(last_region.micros_per_cell()) ==
                  first_local.cell_px / float(first_local.micros_per_cell()),
              "pixels per metre is continuous across REGION -> LOCAL");
        check(std::abs(last_region.cell_px - 10.f * first_local.cell_px) < 1e-3f,
              "the 10 m glyph and the 1 m glyph differ only by world coverage");
        const float cursor_x = 640.f, cursor_y = 360.f;
        const sim::ZoomViewport switch_anchor =
            sim::anchor_to(first_local, last_region, cursor_x, cursor_y, 64, 32);
        const double drift_x = std::abs(sim::world_micro_x_at(last_region, cursor_x) -
                                        sim::world_micro_x_at(switch_anchor, cursor_x));
        const double drift_y = std::abs(sim::world_micro_y_at(last_region, cursor_y) -
                                        sim::world_micro_y_at(switch_anchor, cursor_y));
        check(drift_x <= 0.5 && drift_y <= 0.5,
              "a continuous level switch keeps the cursor world point within half a local metre");
        check(sim::zoom_layout_continuous(ViewZoomLevel::Region, 64, 32, 1280, 720, 48.f, 3.0f).cell_px ==
                  sim::zoom_layout_continuous(ViewZoomLevel::Region, 64, 32, 1280, 720, 48.f, 3.0f).cell_px,
              "continuous layout is a pure function of its inputs");
    }
    }

    // --- (d) footer HUD format ---------------------------------------------
    {
        check(sim::footer_hud(sim::ViewZoomLevel::Overview, 12, 7, 125, 75) ==
                  "LEVEL: OVERVIEW  macro(12,7)  zoom: 1/3",
              "OVERVIEW footer format is stable and suppresses micro coordinates");
        check(sim::footer_hud(sim::ViewZoomLevel::Region, 12, 7, 125, 75) ==
                  "LEVEL: REGION  macro(12,7)  micro(125,75)  zoom: 2/3",
              "REGION footer format is stable");
        check(sim::footer_hud(sim::ViewZoomLevel::Local, 12, 7, 125, 75) ==
                  "LEVEL: LOCAL  macro(12,7)  micro(125,75)  zoom: 3/3",
              "LOCAL footer shows full coordinates and the zoom indicator");
        for (uint8_t level = 0; level < 3; ++level)
            check(sim::footer_hud(sim::ViewZoomLevel(level), -3, 0, 0, 0).rfind(sim::footer_hud_prefix, 0) == 0,
                  "every footer starts with the LEVEL: prefix");
        std::string buffer;
        buffer.reserve(256);
        sim::footer_hud_into(buffer, sim::ViewZoomLevel::Local, 12, 7, 125, 75);
        check(buffer == sim::footer_hud(sim::ViewZoomLevel::Local, 12, 7, 125, 75),
              "footer_hud_into matches footer_hud byte for byte");
    }

    // --- shared glyph mapping (ASCII parity) -------------------------------
    {
        constexpr sim::TerrainKind kinds[] = {sim::TerrainKind::Plains, sim::TerrainKind::Forest,
                                             sim::TerrainKind::Mountain, sim::TerrainKind::River,
                                             sim::TerrainKind::Ford, sim::TerrainKind::OreVein,
                                             sim::TerrainKind::HerbGrove};
        for (sim::TerrainKind kind : kinds) {
            const sim::GlyphSpec spec = sim::macro_glyph(kind);
            check(spec.glyph == sim::terrain_glyph(kind), "macro_glyph reproduces terrain_glyph exactly");
            check(spec.fg == sim::glyph_color(spec.glyph), "macro_glyph takes its slot from the shared palette");
        }
        sim::MicroCell flat{};
        sim::set_micro_terrain(flat, sim::MicroTerrain::Rock);
        check(sim::micro_glyph(flat).glyph == sim::micro_terrain_glyph(sim::MicroTerrain::Rock),
              "micro_glyph reproduces the ASCII terrain glyph for an empty cell");
        sim::MicroCell stacked{};
        sim::set_micro_terrain(stacked, sim::MicroTerrain::Meadow);
        stacked.block_count = 2;
        check(sim::micro_glyph(stacked).glyph == '2', "micro_glyph reproduces the ASCII stack-count digit");
        stacked.block_count = 4;
        check(sim::micro_glyph(stacked).glyph == '4', "micro_glyph clamps the digit like the ASCII map");
        check(sim::glyph_color_ansi(sim::glyph_color('@')) == "\033[1;37m", "agent slot keeps its F2 SGR");
        check(sim::glyph_color_ansi(sim::glyph_color('#')) == "\033[1;90m", "wall slot keeps its F2 SGR");
        check(sim::glyph_color_ansi(sim::glyph_color(';')) == "\033[92m", "herb slot keeps its F2 SGR");
        check(sim::glyph_color_ansi(sim::glyph_color('.')) == sim::glyph_color_ansi(sim::glyph_color(':')),
              "ground and road share one SGR, exactly as the pre-F3 switch did");
        check(sim::settlement_micro_glyph('#') == U'\u2588', "walls become solid blocks at LOCAL");
        check(sim::settlement_micro_glyph('h') == U'D', "dwellings become D at LOCAL");
        check(sim::settlement_micro_glyph('H') == U'D', "houses become D at LOCAL");
        check(sim::settlement_micro_glyph(':') == U'\u00B7', "streets become middle dots at LOCAL");
        check(sim::settlement_micro_glyph('+') == U'+', "gates keep their glyph at LOCAL");
        check(sim::settlement_marker_glyph(1) == U'\u25C7', "camps use the open marker at OVERVIEW");
        check(sim::settlement_marker_glyph(3) == U'\u25C6', "cities use the filled marker at OVERVIEW");
        check(sim::GlyphAtlas::slot_for(U'@') == int(U'@'), "ASCII glyphs map to their own slot");
        check(sim::GlyphAtlas::slot_for(U'\u2588') == 130, "the block glyph has an atlas slot");
        check(sim::GlyphAtlas::slot_for(U'\u00B7') == 131, "the street dot has an atlas slot");
        check(sim::GlyphAtlas::slot_for(U'\u25C6') == 128 && sim::GlyphAtlas::slot_for(U'\u25C7') == 129,
              "settlement markers have atlas slots");
        check(sim::GlyphAtlas::slot_for(U'\u4e2d') == -1, "unknown glyphs have no slot");
    }

    // --- world + city setup -------------------------------------------------
    sim::World world;
    world.initialize(42, 2, 64, 32);
    int hearth_tile_x = -1, hearth_tile_y = -1;
    for (int y = 10; y < int(world.height) - 10 && hearth_tile_x < 0; ++y)
        for (int x = 10; x < int(world.width) - 10; ++x)
            if (has_clear_box(world, x, y, 10)) {
                hearth_tile_x = x;
                hearth_tile_y = y;
                break;
            }
    check(hearth_tile_x > 0, "the test world has clear ground for a full city footprint");
    if (hearth_tile_x < 0) {
        std::fprintf(stderr, "view_test: %d failure(s)\n", failures);
        return 1;
    }
    // Grow a tier-3 city (walls, gate, streets, hall, houses) on that ground.
    const sim::Id city_id = 0;
    world.locations[city_id].settlement_level = 3;
    world.locations[city_id].settlement_x = uint16_t(hearth_tile_x);
    world.locations[city_id].settlement_y = uint16_t(hearth_tile_y);
    const int hearth_micro_x = hearth_tile_x * 10;
    const int hearth_micro_y = hearth_tile_y * 10;
    // One macro cell north-west of the hearth: bare ground (the city layout has
    // no footprint cell there) that still falls inside the LOCAL window, so the
    // agent glyph cannot be hidden by the settlement overlay at any level.
    sim::Agent& traveller = world.agents[0];
    traveller.x = uint16_t(hearth_tile_x - 1);
    traveller.y = uint16_t(hearth_tile_y - 1);
    traveller.micro_x = 5;
    traveller.micro_y = 5;
    // F7: the LOCAL renderer draws the interpolated visual trail, so a test that
    // repositions an agent by hand must re-anchor it (the engine does this on
    // spawn/load and on every logical move).
    world.sync_agent_visual(sim::Id(0));
    const int traveller_micro_x = int(traveller.x) * 10 + 5;
    const int traveller_micro_y = int(traveller.y) * 10 + 5;
    const uint64_t state_at_setup = world.state_hash();
    const uint64_t grid_at_setup = world.grid_hash();

    // --- (c) cursor-anchor math (SFML-free) --------------------------------
    {
        const int w = int(world.width), h = int(world.height);
        const int screen_w = 1280, screen_h = 720;
        const float cursor_x = 640.f, cursor_y = 360.f;
        const sim::ZoomViewport overview = sim::zoom_layout(sim::ViewZoomLevel::Overview, w, h, screen_w, screen_h, 48.f);
        const sim::ZoomViewport region_template = sim::zoom_layout(sim::ViewZoomLevel::Region, w, h, screen_w, screen_h, 48.f);
        const sim::ZoomViewport local_template = sim::zoom_layout(sim::ViewZoomLevel::Local, w, h, screen_w, screen_h, 48.f);

        check(overview.cols == w && overview.rows == h, "OVERVIEW shows the whole world, one glyph per macro cell");
        check(overview.origin_micro_x == 0 && overview.origin_micro_y == 0, "OVERVIEW is pinned to the world origin");
        check(overview.cell_px < region_template.cell_px && region_template.cell_px != local_template.cell_px,
              "the three levels use different glyph sizes");
        check(local_template.micros_per_cell() == 1, "LOCAL draws one glyph per metre");
        check(local_template.cols >= 20 && local_template.rows >= 20,
              "LOCAL still covers at least two macro cells on both axes");

        const double anchor_x = sim::world_micro_x_at(overview, cursor_x);
        const double anchor_y = sim::world_micro_y_at(overview, cursor_y);
        const sim::ZoomViewport region = sim::anchor_to(region_template, overview, cursor_x, cursor_y, w, h);
        const double after_x = sim::world_micro_x_at(region, cursor_x);
        const double after_y = sim::world_micro_y_at(region, cursor_y);
        check(std::abs(anchor_x - after_x) <= 5.0 && std::abs(anchor_y - after_y) <= 5.0,
              "OVERVIEW -> REGION keeps the world point under the cursor within half a glyph cell (5 m)");
        check(std::abs(anchor_x - after_x) <= 10.0 && std::abs(anchor_y - after_y) <= 10.0,
              "OVERVIEW -> REGION keeps the world point under the cursor within one macro cell");

        // Single step: compare against the point under the cursor in REGION (the
        // chain's accumulated error is what the round-trip check below covers).
        const double region_anchor_x = sim::world_micro_x_at(region, cursor_x);
        const double region_anchor_y = sim::world_micro_y_at(region, cursor_y);
        const sim::ZoomViewport local = sim::anchor_to(local_template, region, cursor_x, cursor_y, w, h);
        check(std::abs(region_anchor_x - sim::world_micro_x_at(local, cursor_x)) <= 1.0 &&
                  std::abs(region_anchor_y - sim::world_micro_y_at(local, cursor_y)) <= 1.0,
              "REGION -> LOCAL keeps the world point under the cursor within one metre");
        check(std::abs(sim::world_micro_x_at(region, cursor_x) - sim::world_micro_x_at(region, cursor_x)) < 1e-9,
              "world_micro_x_at is a pure function of the viewport");
        // Every step re-quantises onto the target level's glyph lattice, so a
        // three-step round trip accumulates at most half a macro cell per step.
        const sim::ZoomViewport back = sim::anchor_to(region_template, local, cursor_x, cursor_y, w, h);
        const double drift_x = std::abs(anchor_x - sim::world_micro_x_at(back, cursor_x));
        const double drift_y = std::abs(anchor_y - sim::world_micro_y_at(back, cursor_y));
        check(drift_x <= 15.0 && drift_y <= 15.0,
              "an OVERVIEW -> LOCAL -> REGION round trip stays within 1.5 macro cells (measured " +
                  std::to_string(int(drift_x)) + "," + std::to_string(int(drift_y)) + " m)");
        for (const float edge : {0.f, 1279.f}) {
            const sim::ZoomViewport clamped = sim::anchor_to(local_template, overview, edge, edge, w, h);
            check(clamped.origin_micro_x >= 0 && clamped.origin_micro_y >= 0, "anchored origins stay non-negative");
            check(clamped.origin_micro_x + clamped.cols <= w * 10 && clamped.origin_micro_y + clamped.rows <= h * 10,
                  "anchored windows stay inside the world");
            check(clamped.origin_micro_x % clamped.micros_per_cell() == 0, "anchored origins stay on the glyph lattice");
        }
        int mx = -1, my = -1, sx = -1, sy = -1;
        check(sim::hover_cell(region, cursor_x, cursor_y, w, h, mx, my, sx, sy), "the centre cursor hovers a cell");
        check(double(mx * 10) <= region_anchor_x && region_anchor_x <= double(mx * 10 + 9) &&
                  double(my * 10) <= region_anchor_y && region_anchor_y <= double(my * 10 + 9),
              "the anchor world point falls inside the hovered glyph cell");
        check(!sim::hover_cell(region, -5.f, -5.f, w, h, mx, my, sx, sy), "a cursor outside the window hovers nothing");
        const sim::ZoomViewport panned = sim::pan_viewport(local, 3, -2, w, h);
        check(panned.origin_micro_x != local.origin_micro_x && panned.cell_px == local.cell_px,
              "panning moves the window without changing the glyph size");
        // A world smaller than the window is centred instead of glued to the corner.
        const sim::ZoomViewport tiny_region =
            sim::zoom_layout(sim::ViewZoomLevel::Region, 8, 6, 1280, 720, 48.f);
        check(tiny_region.cols * 10 > 8 * 10 && tiny_region.origin_px_x > 0.f,
              "a world smaller than the REGION window is centred in it");
    }

    // --- offscreen rasterisation at each level ------------------------------
    sf::RenderTexture target;
    if (!target.resize(sf::Vector2u{1280, 720})) {
        std::printf("view_test: SKIP - no offscreen GL context available\n");
        return 77;
    }
    sf::Font font;
    std::string font_note;
    if (!sim::load_view_font(font, font_note)) {
        std::printf("view_test: SKIP - %s\n", font_note.c_str());
        return 77;
    }
    check(font_note.empty(), "the embedded font shipped in the repo loads without a system font");

    sim::GlyphAtlas atlas;
    std::string atlas_note;
    if (!atlas.build(font, 48, atlas_note)) {
        std::printf("view_test: SKIP - %s\n", atlas_note.c_str());
        return 77;
    }
    check(atlas.ready(), "the glyph atlas builds once at startup");
    check(atlas.cell_px() == 48, "the atlas keeps the requested glyph size");
    check(atlas.texture().getSize().x == 16 * 48 && atlas.texture().getSize().y == 16 * 48,
          "the atlas texture holds the whole 16x16 glyph set");
    check(atlas.solid_rect().size.x == 48, "the atlas exposes a solid cell for background quads");
    check(atlas_note.empty(), "the vendored font has every glyph the renderer asks for: " + atlas_note);

    const char* dump_env = std::getenv("SIMPLAT_VIEW_DUMP");
    const std::string dump_dir = dump_env ? dump_env : "";
    sim::ViewFrame frame;
    const int w = int(world.width), h = int(world.height);
    const int screen_w = 1280, screen_h = 720;

    // Each level is centred on the same world point so the comparison is fair.
    const sim::ZoomViewport overview = sim::viewport_at_point(sim::ViewZoomLevel::Overview, w, h, screen_w, screen_h,
                                                              48.f, hearth_micro_x, hearth_micro_y);
    const sim::ZoomViewport region = sim::viewport_at_point(sim::ViewZoomLevel::Region, w, h, screen_w, screen_h,
                                                            48.f, hearth_micro_x, hearth_micro_y);
    const sim::ZoomViewport local = sim::viewport_at_point(sim::ViewZoomLevel::Local, w, h, screen_w, screen_h,
                                                           48.f, hearth_micro_x, hearth_micro_y);

    const LevelFrame overview_frame = render_level(world, atlas, target, frame, overview, dump_dir, "zoom_overview.png");
    const LevelFrame region_frame = render_level(world, atlas, target, frame, region, dump_dir, "zoom_region.png");
    const LevelFrame local_frame = render_level(world, atlas, target, frame, local, dump_dir, "zoom_local.png");

    for (const auto* entry : {&overview_frame, &region_frame, &local_frame}) {
        check(entry->painted > (1280u * 720u) / 2u, "each level fills the viewport (F2 threshold kept)");
        check(entry->colours >= 6, "each level uses several terrain colours (F2 threshold kept)");
        check(entry->drawn_cells > 0, "each level resolves glyph cells");
    }
    check(overview_frame.hash != region_frame.hash, "OVERVIEW and REGION frames differ");
    check(region_frame.hash != local_frame.hash, "REGION and LOCAL frames differ");
    check(overview_frame.hash != local_frame.hash, "OVERVIEW and LOCAL frames differ");
    check(local_frame.colours > overview_frame.colours, "LOCAL carries more detail than OVERVIEW");

    const LevelFrame overview_again = render_level(world, atlas, target, frame, overview, "", "unused.png");
    check(overview_again.hash == overview_frame.hash, "OVERVIEW rendering is deterministic");
    const LevelFrame region_again = render_level(world, atlas, target, frame, region, "", "unused.png");
    check(region_again.hash == region_frame.hash, "REGION rendering is deterministic");
    const LevelFrame local_again = render_level(world, atlas, target, frame, local, "", "unused.png");
    check(local_again.hash == local_frame.hash, "LOCAL rendering is deterministic");
    check(world.grid_hash() == grid_at_setup && world.state_hash() == state_at_setup,
          "rendering never mutates world state");

    // --- agents are glyphs at all three levels ------------------------------
    for (const auto& pair : std::vector<std::pair<const char*, const sim::ZoomViewport*>>{
             {"OVERVIEW", &overview}, {"REGION", &region}}) {
        sim::ViewFrame probe;
        probe.ensure(*pair.second, atlas);
        probe.build(world, *pair.second, atlas, 0.f, 0.f, false);
        const sim::FrameCell* cell = find_cell(probe, *pair.second, traveller_micro_x, traveller_micro_y);
        check(cell != nullptr && cell->glyph == U'@', std::string("agents render as the '@' glyph at ") + pair.first);
        if (cell) check(cell->priority == 5, std::string("agents sit in the overlay layer at ") + pair.first);
    }
    {
        // LOCAL draws agents as direct quads at their continuous position rather
        // than stamping the cell, so a cell lookup no longer finds '@'.
        sim::ViewFrame probe;
        probe.ensure(local, atlas);
        probe.build(world, local, atlas, 0.f, 0.f, false);
        check(probe.drawn_agents() >= 1, "LOCAL draws at least one continuous agent glyph quad");
    }
    {
        // F5/F7: the drawn (interpolated) position must actually move the glyph.
        // Rendering the same world with the traveller at the cell centre, at a
        // sub-cell offset, and halfway between two cells has to produce three
        // distinct rasters — this is the "agents glide" contract at the pixel
        // level, independent of the logical integer cell.
        const float old_visual_x = traveller.visual_micro_x, old_visual_y = traveller.visual_micro_y;
        traveller.visual_micro_x = float(traveller_micro_x);
        traveller.visual_micro_y = float(traveller_micro_y);
        const LevelFrame corner = render_level(world, atlas, target, frame, local, "", "unused.png");
        traveller.visual_micro_x = float(traveller_micro_x) + 0.75f;
        traveller.visual_micro_y = float(traveller_micro_y) + 0.75f;
        const LevelFrame offset = render_level(world, atlas, target, frame, local, "", "unused.png");
        traveller.visual_micro_x = float(traveller_micro_x) + 0.5f;
        traveller.visual_micro_y = float(traveller_micro_y) + 0.5f;
        const LevelFrame halfway = render_level(world, atlas, target, frame, local, "", "f7_local_halfway.png");
        traveller.visual_micro_x = old_visual_x;
        traveller.visual_micro_y = old_visual_y;
        check(corner.hash != offset.hash, "LOCAL agent pixels follow the continuous sub-cell position");
        check(halfway.hash != corner.hash && halfway.hash != offset.hash,
              "an intermediate visual position between two cells renders intermediate pixels");
        check(corner.painted == offset.painted || corner.painted + 4 >= offset.painted,
              "continuous agent positioning does not change how many cells are painted");
    }


    // --- settlement footprints at all three levels --------------------------
    {
        sim::ViewFrame probe;
        probe.ensure(overview, atlas);
        probe.build(world, overview, atlas, 0.f, 0.f, false);
        const sim::FrameCell* marker = find_cell(probe, overview, hearth_micro_x, hearth_micro_y);
        check(marker != nullptr && marker->glyph == U'\u25C6',
              "OVERVIEW reduces a city to a filled settlement marker");

        probe.ensure(region, atlas);
        probe.build(world, region, atlas, 0.f, 0.f, false);
        const sim::FrameCell* hall = find_cell(probe, region, hearth_micro_x, hearth_micro_y);
        check(hall != nullptr && hall->glyph == U'O', "REGION draws the great hall glyph 'O' at the hearth");
        const sim::FrameCell* wall = find_cell(probe, region, (hearth_tile_x - 9) * 10, (hearth_tile_y - 9) * 10);
        check(wall != nullptr && wall->glyph == U'#', "REGION draws the palisade wall glyph '#'");
        const sim::FrameCell* house = find_cell(probe, region, (hearth_tile_x - 2) * 10, (hearth_tile_y - 3) * 10);
        check(house != nullptr && house->glyph == U'h', "REGION draws dwelling glyphs 'h'");
        const sim::FrameCell* street = find_cell(probe, region, (hearth_tile_x + 4) * 10, hearth_micro_y);
        check(street != nullptr && street->glyph == U':', "REGION draws footprint streets ':'");

        probe.ensure(local, atlas);
        probe.build(world, local, atlas, 0.f, 0.f, false);
        const sim::FrameCell* hall_block = find_cell(probe, local, hearth_micro_x + 5, hearth_micro_y + 5);
        check(hall_block != nullptr && hall_block->glyph == U'D',
              "LOCAL draws the footprint glyph at the centre of a 10x10 metre block");
        const sim::FrameCell* street_block = find_cell(probe, local, hearth_micro_x + 10 + 5, hearth_micro_y + 5);
        check(street_block != nullptr && street_block->glyph == U'\u00B7', "LOCAL draws streets as middle dots");
        // The street block (+1,0) is tinted; the macro cell (+1,-1) carries no
        // footprint symbol, so its metres keep the plain terrain background.
        const sim::FrameCell* street_edge = find_cell(probe, local, hearth_micro_x + 10 + 2, hearth_micro_y + 5);
        const sim::FrameCell* bare = find_cell(probe, local, hearth_micro_x + 15, hearth_micro_y - 5);
        if (street_edge && bare)
            check(street_edge->bg != bare->bg, "LOCAL tints a footprint block differently from bare terrain");
    }

    // --- LOCAL block stacks -------------------------------------------------
    {
        // A row of adjacent micro cells carrying 1, 2, 3 and 4 blocks, so the
        // light/heavy platform indicators and the digit overlay are all visible
        // at once (and in the dumped PNG).
        const int stack_row_y = hearth_micro_y - 8;
        const int stack_row_x = hearth_micro_x - 4;
        sim::ViewFrame probe;
        probe.ensure(local, atlas);
        probe.build(world, local, atlas, 0.f, 0.f, false);
        const sim::FrameCell* before = find_cell(probe, local, stack_row_x, stack_row_y);
        check(before != nullptr, "the block-stack test cells are inside the LOCAL window");
        const sf::Color bare_bg = before ? before->bg : sf::Color::Black;
        for (int count = 1; count <= 4; ++count) {
            const int micro_x = stack_row_x + count - 1;
            sim::MicroCell& cell = world.grid.micro_at(
                sim::WorldGrid::macro_index(uint16_t(micro_x / 10), uint16_t(stack_row_y / 10), world.grid.width()),
                uint16_t(micro_x % 10), uint16_t(stack_row_y % 10));
            cell.base_height = 3;
            for (int slot = 0; slot < count; ++slot) cell.blocks[size_t(slot)] = 1;
            cell.block_count = uint8_t(count);
        }
        probe.build(world, local, atlas, 0.f, 0.f, false);
        const sim::FrameCell* single = find_cell(probe, local, stack_row_x, stack_row_y);
        const sim::FrameCell* light = find_cell(probe, local, stack_row_x + 1, stack_row_y);
        const sim::FrameCell* heavy = find_cell(probe, local, stack_row_x + 2, stack_row_y);
        const sim::FrameCell* heavy4 = find_cell(probe, local, stack_row_x + 3, stack_row_y);
        for (const sim::FrameCell* cell : {single, light, heavy, heavy4})
            check(cell != nullptr && cell->priority == 4, "placed stacks take the block-stack layer");
        check(single != nullptr && single->glyph == U'1', "a single block shows its count digit");
        check(single != nullptr && single->bg != bare_bg, "a single block still changes the cell shading");
        check(light != nullptr && light->glyph == U'2' && light->bg != bare_bg,
              "1-2 blocks get a light stack indicator with the count digit");
        check(heavy != nullptr && heavy->glyph == U'3' && light != nullptr && heavy->bg != light->bg,
              "3-4 blocks get a heavier indicator than 1-2 blocks");
        check(heavy4 != nullptr && heavy4->glyph == U'4' && heavy4->bg == heavy->bg,
              "the heavy indicator covers four blocks");
        // Pixel level: the stack mutation must change the LOCAL frame, not just
        // the resolved cells (this is the F2 assertion, kept).
        const LevelFrame stacked_local = render_level(world, atlas, target, frame, local, "", "unused.png");
        check(stacked_local.hash != local_frame.hash, "placed block stacks change the LOCAL frame");
        probe.ensure(region, atlas);
        probe.build(world, region, atlas, 0.f, 0.f, false);
        const sim::FrameCell* pip = find_cell(probe, region, stack_row_x, stack_row_y);
        check(pip != nullptr && pip->pip, "REGION marks a macro cell that contains placed blocks");
        // Five macro cells away (inside the REGION window) nothing was placed.
        const sim::FrameCell* no_pip = find_cell(probe, region, stack_row_x + 50, stack_row_y + 50);
        check(no_pip != nullptr && !no_pip->pip, "REGION leaves untouched macro cells unmarked");
        if (!dump_dir.empty()) {
            render_level(world, atlas, target, frame, local, dump_dir, "zoom_local_stacks.png");
            render_level(world, atlas, target, frame, region, dump_dir, "zoom_region_stacks.png");
        }
        check(world.grid_hash() != grid_at_setup, "the test mutation is visible to the grid hash");
        check(world.state_hash() == state_at_setup, "the view never perturbs macro state");
    }

    // --- F6 faith/dialogue markers ------------------------------------------
    {
        const LevelFrame before = render_level(world, atlas, target, frame, local, "", "unused.png");
        world.record({world.tick ? world.tick - 1 : 0, uint16_t(sim::EventType::Vision),
                      sim::Id(0), sim::invalid_id, 0, traveller.location, traveller.x, traveller.y, 0, 0});
        const LevelFrame after = render_level(world, atlas, target, frame, local, "", "unused.png");
        check(before.hash != after.hash, "a recent vision renders a marker at LOCAL");
        check(after.drawn_cells == before.drawn_cells, "the vision marker is a direct quad, not a cell change");
    }

    // --- no per-frame heap allocation (all three levels) --------------------
    for (const auto& pair : std::vector<std::pair<const char*, const sim::ZoomViewport*>>{
             {"OVERVIEW", &overview}, {"REGION", &region}, {"LOCAL", &local}}) {
        std::string hud;
        hud.reserve(512);
        for (int warmup = 0; warmup < 2; ++warmup) {
            frame.ensure(*pair.second, atlas);
            frame.build(world, *pair.second, atlas, 640.f, 360.f, true);
            sim::footer_hud_into(hud, pair.second->level, 12, 7, 125, 75);
        }
        allocation_count = 0;
        counting_allocations = true;
        for (int i = 0; i < 8; ++i) {
            frame.build(world, *pair.second, atlas, 640.f + float(i), 360.f, true);
            sim::footer_hud_into(hud, pair.second->level, 12 + i, 7, 125, 75);
        }
        counting_allocations = false;
        const long long steady_allocations = allocation_count;
        check(steady_allocations == 0,
              std::string("steady-state frame build + footer formatting allocate nothing at ") + pair.first + " (" +
                  std::to_string(steady_allocations) + " allocations over 8 frames)");
        std::printf("view_test: steady-state allocations over 8 frames at %-8s = %lld\n", pair.first,
                    steady_allocations);
    }

    // --- renderer timing (reported, not asserted) ---------------------------
    {
        const auto time_level = [&](const sim::ZoomViewport& view) {
            frame.ensure(view, atlas);
            frame.build(world, view, atlas, 640.f, 360.f, true);
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < 200; ++i) {
                frame.build(world, view, atlas, 640.f + float(i % 64), 360.f, true);
                frame.draw(target, atlas);
            }
            const auto end = std::chrono::steady_clock::now();
            return std::chrono::duration<double, std::micro>(end - start).count() / 200.0;
        };
        const double overview_us = time_level(overview);
        const double region_us = time_level(region);
        const double local_us = time_level(local);
        std::printf("view_test: geometry+draw  overview=%.1f us  region=%.1f us  local=%.1f us  (per frame; "
                    "cells %zu/%zu/%zu, local vertex buffer %zu)\n",
                    overview_us, region_us, local_us, overview_frame.drawn_cells, region_frame.drawn_cells,
                    local_frame.drawn_cells, frame.vertices().getVertexCount());
    }

    if (failures) {
        std::fprintf(stderr, "view_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("view_test: OK (city=%u at %d,%d; painted/cells overview=%zu/%zu region=%zu/%zu local=%zu/%zu; "
                "colours overview=%zu region=%zu local=%zu)\n",
                unsigned(city_id), hearth_tile_x, hearth_tile_y, overview_frame.painted, overview_frame.drawn_cells,
                region_frame.painted, region_frame.drawn_cells, local_frame.painted, local_frame.drawn_cells,
                overview_frame.colours, region_frame.colours, local_frame.colours);
    return 0;
}
