// SFML presentation (F3 redesign).
//
// F2 drew one coloured quad per metre with elevation shading: a pixel-art look
// that broke the project's ASCII-first presentation, with only two zoom states
// and an abrupt, context-losing transition. This file replaces that renderer
// with a monospace glyph atlas drawn as batched textured quads, three discrete
// zoom levels (OVERVIEW / REGION / LOCAL), cursor-anchored level transitions, a
// footer HUD and settlement footprints at every level.
//
// Everything that can be reasoned about without a GPU lives in sim/view.hpp as
// pure functions (zoom state machine, layout sizing, cursor anchoring, footer
// text) so tests/view_test.cpp can pin it down headlessly. The gameplay systems
// from F2 (heights, block stacks, actions) are untouched: this is view-only.
#include "sim/view.hpp"
#include "sim/embedded_font.hpp"
#include "sim/settlement.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace sim {
namespace {

// The atlas is rasterised once at this size and never upscaled: zoom_layout()
// takes it as the maximum glyph cell, so every level draws at or below the
// pre-rendered resolution.
constexpr unsigned view_atlas_cell_px = 48;
// Glyph size below which a block-stack cell cannot carry its count digit and
// falls back to a shaded platform instead.
constexpr float digit_glyph_min_px = 10.f;

// Layout targets (F3 brief): REGION aims at ~40x30 macro cells, LOCAL expands a
// macro cell into its 10x10 one-metre cells and keeps ~2-3 macro cells on the
// short axis, which is also what keeps its glyphs a different size from REGION.
constexpr int region_target_macro_cols = 40;
constexpr int region_target_macro_rows = 30;
constexpr int local_target_micro_cells = 20;
constexpr float region_min_cell_px = 6.f;
constexpr float local_min_cell_px = 8.f;
constexpr float local_max_cell_px = 36.f;

constexpr std::array<sf::Color, 6> faction_palette = {
    sf::Color(230, 120, 120), sf::Color(130, 205, 145), sf::Color(145, 175, 245),
    sf::Color(235, 200, 120), sf::Color(215, 150, 235), sf::Color(120, 220, 215),
};
constexpr sf::Color neutral_agent(226, 226, 226);
constexpr sf::Color event_gather(140, 226, 120);
constexpr sf::Color event_conflict(235, 105, 105);
constexpr sf::Color event_share(120, 220, 200);
constexpr sf::Color stack_light(174, 160, 132);
constexpr sf::Color stack_heavy(232, 220, 190);
constexpr sf::Color background_clear(8, 9, 12);

// RGB palette for the shared GlyphColor slots (include/sim/render.hpp). The
// ASCII renderer maps the same slots to its ANSI table, so one world state can
// never look like two different things in the map and in the window.
constexpr std::array<sf::Color, glyph_color_count> rgb_palette = {
    sf::Color(152, 148, 98),   // Ground   '.'
    sf::Color(158, 158, 164),  // Stone    '^'
    sf::Color(74, 120, 200),   // Water    '~' '='
    sf::Color(226, 190, 66),   // Resource '*'
    sf::Color(96, 158, 86),    // Forest   'T'
    sf::Color(146, 134, 112),  // Road     ':'
    sf::Color(198, 194, 184),  // Wall     '#'
    sf::Color(250, 250, 250),  // Agent    '@'
    sf::Color(255, 206, 84),   // Hearth   'o' '+'
    sf::Color(238, 124, 255),  // Hall     'O' 'H'
    sf::Color(206, 112, 232),  // Dwelling 'h'
    sf::Color(140, 226, 120),  // Herbs    ';'
};

sf::Color slot_color(GlyphColor slot) noexcept {
    const size_t index = size_t(slot);
    return index < rgb_palette.size() ? rgb_palette[index] : neutral_agent;
}
sf::Color shade(sf::Color color, float factor) noexcept {
    auto channel = [factor](uint8_t value) {
        return uint8_t(std::clamp(float(value) * factor, 0.f, 255.f));
    };
    return sf::Color(channel(color.r), channel(color.g), channel(color.b), color.a);
}
sf::Color brighten(sf::Color color, uint8_t amount) noexcept {
    auto channel = [amount](uint8_t value) { return uint8_t(std::min(255, int(value) + int(amount))); };
    return sf::Color(channel(color.r), channel(color.g), channel(color.b), color.a);
}
sf::Color mix(sf::Color a, sf::Color b, float t) noexcept {
    auto channel = [t](uint8_t x, uint8_t y) {
        return uint8_t(std::clamp(float(x) + (float(y) - float(x)) * t, 0.f, 255.f));
    };
    return sf::Color(channel(a.r, b.r), channel(a.g, b.g), channel(a.b, b.b), a.a);
}
// Elevation -> background brightness. A cell never drops below ~16% of its
// terrain colour, so even the lowest ground keeps reading as terrain.
float elevation_factor(uint8_t elevation) noexcept { return 0.16f + float(elevation) / 255.f * 0.34f; }
sf::Color faction_color(const World& world, Id faction) noexcept {
    if (faction >= world.factions.size()) return neutral_agent;
    return faction_palette[size_t(faction) % faction_palette.size()];
}
// Colour of a settlement footprint symbol, without the faction tint. Used for
// the background tint of a district and for the LOCAL block glyphs.
sf::Color settlement_symbol_color(char glyph) noexcept {
    switch (glyph) {
        case 'h': case 'H': return slot_color(GlyphColor::Dwelling);
        case 'o': case '+': return slot_color(GlyphColor::Hearth);
        case 'O': return slot_color(GlyphColor::Hall);
        case '#': return slot_color(GlyphColor::Wall);
        case ':': return slot_color(GlyphColor::Road);
        default: return slot_color(GlyphColor::Wall);
    }
}
// LOCAL district tint for a footprint block. Deliberately brighter than the
// dimmed palette slot used at REGION: at metre scale most cells of a block carry
// no glyph, so the tint itself has to read against the terrain background.
sf::Color settlement_district_tint(char glyph) noexcept {
    switch (glyph) {
        case '#': return sf::Color(96, 96, 104);                                    // wall ring
        case ':': return sf::Color(104, 86, 56);                                    // street
        case 'o': case 'O': case '+': case 'h': case 'H': return sf::Color(96, 54, 108); // built ground
        default: return sf::Color(96, 96, 104);
    }
}
// Foreground colour of a settlement footprint symbol at REGION zoom: dwellings
// carry the owning faction's colour, everything else its palette slot (this
// mirrors the ASCII map, which tints only 'H'/'h' by faction).
sf::Color settlement_foreground(const World& world, const Location& place, char glyph) noexcept {
    if (glyph == 'h' || glyph == 'H') return faction_color(world, place.faction_owner);
    return settlement_symbol_color(glyph);
}

void push_quad(sf::VertexArray& quads, std::size_t& cursor, float x, float y, float size,
               sf::Color color, const sf::IntRect& texture_rect) {
    const float x1 = x + size, y1 = y + size;
    const float u0 = float(texture_rect.position.x), v0 = float(texture_rect.position.y);
    const float u1 = u0 + float(texture_rect.size.x), v1 = v0 + float(texture_rect.size.y);
    quads[cursor++] = sf::Vertex{sf::Vector2f{x, y}, color, sf::Vector2f{u0, v0}};
    quads[cursor++] = sf::Vertex{sf::Vector2f{x1, y}, color, sf::Vector2f{u1, v0}};
    quads[cursor++] = sf::Vertex{sf::Vector2f{x1, y1}, color, sf::Vector2f{u1, v1}};
    quads[cursor++] = sf::Vertex{sf::Vector2f{x, y}, color, sf::Vector2f{u0, v0}};
    quads[cursor++] = sf::Vertex{sf::Vector2f{x1, y1}, color, sf::Vector2f{u1, v1}};
    quads[cursor++] = sf::Vertex{sf::Vector2f{x, y1}, color, sf::Vector2f{u0, v1}};
}

// Slots 128.. hold the roguelike glyphs that do not fit in ASCII.
constexpr std::array<char32_t, 8> atlas_extras = {
    U'\u25C6', // ◆ settlement marker (city)
    U'\u25C7', // ◇ settlement marker (camp/village)
    U'\u2588', // █ wall block
    U'\u00B7', // · street
    U'\u2591', // ░ light shade
    U'\u2592', // ▒ medium shade
    U'\u2593', // ▓ heavy shade
    U'\u2022', // • bullet
};
char32_t atlas_extras_at(int slot) noexcept {
    const int index = slot - 128;
    return index >= 0 && index < int(atlas_extras.size()) ? atlas_extras[size_t(index)] : char32_t{};
}
bool is_land(const World& world, int x, int y) noexcept {
    if (x < 0 || y < 0 || x >= int(world.width) || y >= int(world.height)) return false;
    const TerrainKind ground = world.terrain_at(uint16_t(x), uint16_t(y));
    return ground != TerrainKind::River && ground != TerrainKind::Ford && ground != TerrainKind::Mountain;
}
// Bresenham walk identical to the ASCII renderer's road drawing.
template <class Put>
void walk_line(int x0, int y0, int x1, int y1, Put&& put) {
    int dx = std::abs(x1 - x0), dy = std::abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy;
    for (;;) {
        put(x0, y0);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}
bool macro_has_stacks(const World& world, int macro_x, int macro_y) noexcept {
    if (world.grid.empty()) return false;
    const MacroCell& macro = world.grid.macro_at(uint16_t(macro_x), uint16_t(macro_y));
    for (const MicroCell& micro : macro.micros)
        if (micro.block_count) return true;
    return false;
}
// Scratch grid for the LOCAL footprint overlay: one symbol per visible macro
// cell plus a one-cell border, so roads and footprints only touch cells that are
// actually in the window.
std::size_t macro_symbol_scratch_size(const ZoomViewport& view) noexcept {
    const int stride = view.cols / int(micro_per_macro_axis) + 3;
    const int lines = view.rows / int(micro_per_macro_axis) + 3;
    return std::size_t(std::max(0, stride)) * std::size_t(std::max(0, lines));
}
} // namespace

// ---------------------------------------------------------------------------
// Zoom contract
// ---------------------------------------------------------------------------
std::string_view view_zoom_name(ViewZoomLevel level) noexcept {
    switch (level) {
        case ViewZoomLevel::Overview: return "OVERVIEW";
        case ViewZoomLevel::Region: return "REGION";
        case ViewZoomLevel::Local: return "LOCAL";
    }
    return "OVERVIEW";
}
uint8_t view_zoom_ordinal(ViewZoomLevel level) noexcept {
    switch (level) {
        case ViewZoomLevel::Overview: return 1;
        case ViewZoomLevel::Region: return 2;
        case ViewZoomLevel::Local: return 3;
    }
    return 1;
}
int view_zoom_micros_per_cell(ViewZoomLevel level) noexcept {
    return level == ViewZoomLevel::Local ? 1 : int(micro_per_macro_axis);
}
ViewZoomLevel CameraZoom::level_for_pixels_per_meter(float ppm, ViewZoomLevel current) const noexcept {
    ViewZoomLevel result = current;
    // Upward cascade first (a single large delta can cross two thresholds),
    // then downward using the 10% hysteresis band.
    if (result == ViewZoomLevel::Overview && ppm >= zoom_overview_region_ppm) result = ViewZoomLevel::Region;
    if (result == ViewZoomLevel::Region && ppm >= zoom_region_local_ppm) result = ViewZoomLevel::Local;
    if (result == ViewZoomLevel::Local && ppm <= zoom_region_local_ppm * (1.f - zoom_level_hysteresis))
        result = ViewZoomLevel::Region;
    if (result == ViewZoomLevel::Region && ppm <= zoom_overview_region_ppm * (1.f - zoom_level_hysteresis))
        result = ViewZoomLevel::Overview;
    return result;
}
bool CameraZoom::zoom_in() noexcept {
    if (level == ViewZoomLevel::Local) return false;
    level = ViewZoomLevel(uint8_t(level) + 1u);
    pixels_per_meter = std::clamp(level_default_ppm[size_t(level)], zoom_ppm_min, zoom_ppm_max);
    return true;
}
bool CameraZoom::zoom_out() noexcept {
    if (level == ViewZoomLevel::Overview) return false;
    level = ViewZoomLevel(uint8_t(level) - 1u);
    pixels_per_meter = std::clamp(level_default_ppm[size_t(level)], zoom_ppm_min, zoom_ppm_max);
    return true;
}
bool CameraZoom::set_level(ViewZoomLevel next) noexcept {
    if (next == level) return false;
    level = next;
    pixels_per_meter = std::clamp(level_default_ppm[size_t(level)], zoom_ppm_min, zoom_ppm_max);
    return true;
}
bool CameraZoom::handle_key(bool control, bool plus, bool minus) noexcept {
    if (!control || plus == minus) return false;
    if (plus) zoom_in(); else zoom_out();
    return true;
}
bool CameraZoom::handle_scroll(bool control, float delta) noexcept {
    // Kept from F3: Ctrl+wheel is the discrete level step.
    if (!control || delta == 0.f) return false;
    if (delta > 0.f) zoom_in(); else zoom_out();
    return true;
}
bool CameraZoom::handle_wheel(float delta) noexcept {
    if (delta == 0.f) return false;
    const float next_ppm = std::clamp(pixels_per_meter * std::pow(zoom_wheel_factor, delta),
                                      zoom_ppm_min, zoom_ppm_max);
    if (next_ppm == pixels_per_meter) return false;
    pixels_per_meter = next_ppm;
    level = level_for_pixels_per_meter(pixels_per_meter, level);
    return true;
}

std::array<float, view_zoom_level_count> zoom_level_defaults(int world_macro_w, int world_macro_h,
                                                             int screen_w, int screen_h,
                                                             float max_cell_px) noexcept {
    std::array<float, view_zoom_level_count> defaults{};
    const auto per = [](ViewZoomLevel level) { return float(view_zoom_micros_per_cell(level)); };
    for (size_t i = 0; i < view_zoom_level_count; ++i) {
        const ViewZoomLevel level = ViewZoomLevel(uint8_t(i));
        const ZoomViewport layout = zoom_layout(level, world_macro_w, world_macro_h, screen_w, screen_h, max_cell_px);
        defaults[i] = layout.cell_px / per(level);
    }
    // Clamp each default into its own hysteresis band so the camera starts at a
    // level that level_for_pixels_per_meter() agrees with.
    defaults[0] = std::clamp(defaults[0], zoom_ppm_min, zoom_overview_region_ppm * (1.f - zoom_level_hysteresis));
    defaults[1] = std::clamp(defaults[1], zoom_overview_region_ppm * (1.f + zoom_level_hysteresis),
                             zoom_region_local_ppm * (1.f - zoom_level_hysteresis));
    defaults[2] = std::clamp(defaults[2], zoom_region_local_ppm * (1.f + zoom_level_hysteresis), zoom_ppm_max);
    return defaults;
}

// ---------------------------------------------------------------------------
// Layout and cursor anchoring
// ---------------------------------------------------------------------------
void place_view_origin(ZoomViewport& view, int world_macro_w, int world_macro_h) noexcept {
    const int per = view.micros_per_cell();
    const int world_micro_w = std::max(0, world_macro_w) * int(micro_per_macro_axis);
    const int world_micro_h = std::max(0, world_macro_h) * int(micro_per_macro_axis);
    auto align = [per](int origin, int world_micro, int cells) {
        const int span = std::max(0, cells) * per;
        const int max_origin = std::max(0, world_micro - span);
        int placed = std::clamp(origin, 0, max_origin);
        placed -= placed % per; // stay on the glyph lattice: never draw a partial glyph
        return placed;
    };
    view.origin_micro_x = align(view.origin_micro_x, world_micro_w, view.cols);
    view.origin_micro_y = align(view.origin_micro_y, world_micro_h, view.rows);
}

ZoomViewport zoom_layout(ViewZoomLevel level, int world_macro_w, int world_macro_h,
                         int screen_w, int screen_h, float max_cell_px) noexcept {
    ZoomViewport view{};
    view.level = level;
    const float sw = float(std::max(1, screen_w));
    const float sh = float(std::max(1, screen_h));
    const float cap = std::max(1.f, max_cell_px);
    const int macro_w = std::max(1, world_macro_w);
    const int macro_h = std::max(1, world_macro_h);
    const int world_micro_w = macro_w * int(micro_per_macro_axis);
    const int world_micro_h = macro_h * int(micro_per_macro_axis);

    float cell_px = 1.f;
    int cols = 1, rows = 1;
    switch (level) {
        case ViewZoomLevel::Overview:
            // One glyph is one macro cell and the whole world has to fit.
            cell_px = std::clamp(std::min(sw / float(macro_w), sh / float(macro_h)), 1.f, cap);
            cols = macro_w;
            rows = macro_h;
            break;
        case ViewZoomLevel::Region:
            // One glyph is one macro cell; aim at ~40x30 macro cells of context.
            cell_px = std::clamp(std::min(sw / float(region_target_macro_cols), sh / float(region_target_macro_rows)),
                                 std::min(region_min_cell_px, cap), cap);
            cols = std::max(1, int(sw / cell_px));
            rows = std::max(1, int(sh / cell_px));
            break;
        case ViewZoomLevel::Local:
            // One glyph is one metre; the short axis keeps ~3 macro cells before
            // the glyph-size cap trades context for legibility.
            cell_px = std::clamp(sh / float(local_target_micro_cells),
                                 std::min(local_min_cell_px, cap), std::min(local_max_cell_px, cap));
            cols = std::max(1, int(sw / cell_px));
            rows = std::max(1, int(sh / cell_px));
            break;
    }
    if (int64_t(cols) * int64_t(rows) > int64_t(max_view_cells)) {
        // Absurdly large windows are cropped rather than allocating unbounded
        // vertex memory for a single frame.
        const double scale = std::sqrt(double(max_view_cells) / (double(cols) * double(rows)));
        cols = std::max(1, int(double(cols) * scale));
        rows = std::max(1, int(double(rows) * scale));
    }
    view.cell_px = cell_px;
    view.cols = cols;
    view.rows = rows;
    // Centre the drawn world in the window instead of gluing it to the corner:
    // always for OVERVIEW (which spans the whole world), and for REGION/LOCAL
    // when the world is smaller than the window (only reachable on tiny worlds).
    const float drawn_px_w = std::min(float(cols) * cell_px, float(world_micro_w) / float(view.micros_per_cell()) * cell_px);
    const float drawn_px_h = std::min(float(rows) * cell_px, float(world_micro_h) / float(view.micros_per_cell()) * cell_px);
    view.origin_px_x = std::max(0.f, (sw - drawn_px_w) * 0.5f);
    view.origin_px_y = std::max(0.f, (sh - drawn_px_h) * 0.5f);
    place_view_origin(view, world_macro_w, world_macro_h);
    return view;
}

ZoomViewport zoom_layout_continuous(ViewZoomLevel level, int world_macro_w, int world_macro_h,
                                    int screen_w, int screen_h, float max_cell_px,
                                    float pixels_per_meter) noexcept {
    ZoomViewport view{};
    view.level = level;
    const float sw = float(std::max(1, screen_w));
    const float sh = float(std::max(1, screen_h));
    const float cap = std::max(1.f, max_cell_px);
    const int per = view_zoom_micros_per_cell(level);
    const int macro_w = std::max(1, world_macro_w);
    const int macro_h = std::max(1, world_macro_h);
    const int world_micro_w = macro_w * int(micro_per_macro_axis);
    const int world_micro_h = macro_h * int(micro_per_macro_axis);
    // One glyph covers `per` metres, so the continuous scale maps to a glyph
    // cell that never exceeds the pre-rasterised atlas.
    const float cell_px = std::clamp(pixels_per_meter * float(per), 1.f, cap);
    int cols = std::max(1, int(sw / cell_px));
    int rows = std::max(1, int(sh / cell_px));
    if (int64_t(cols) * int64_t(rows) > int64_t(max_view_cells)) {
        const double scale = std::sqrt(double(max_view_cells) / (double(cols) * double(rows)));
        cols = std::max(1, int(double(cols) * scale));
        rows = std::max(1, int(double(rows) * scale));
    }
    view.cell_px = cell_px;
    view.cols = cols;
    view.rows = rows;
    // Centre only when the whole world is smaller than the window. Unlike a
    // per-frame `cols*cell` centring, this does not wobble while the wheel
    // continuously changes the cell size, and it keeps the cursor anchor exact
    // across a level switch (both levels use the same origin_px).
    const float world_px_w = float(world_micro_w) / float(per) * cell_px;
    const float world_px_h = float(world_micro_h) / float(per) * cell_px;
    view.origin_px_x = world_px_w < sw ? (sw - world_px_w) * 0.5f : 0.f;
    view.origin_px_y = world_px_h < sh ? (sh - world_px_h) * 0.5f : 0.f;
    place_view_origin(view, world_macro_w, world_macro_h);
    return view;
}

double world_micro_x_at(const ZoomViewport& view, float screen_px) noexcept {
    if (view.cell_px <= 0.f) return double(view.origin_micro_x); // degenerate viewport: no scale
    return double(view.origin_micro_x) +
           (double(screen_px) - double(view.origin_px_x)) / double(view.cell_px) * double(view.micros_per_cell());
}
double world_micro_y_at(const ZoomViewport& view, float screen_px) noexcept {
    if (view.cell_px <= 0.f) return double(view.origin_micro_y);
    return double(view.origin_micro_y) +
           (double(screen_px) - double(view.origin_px_y)) / double(view.cell_px) * double(view.micros_per_cell());
}

ZoomViewport viewport_at_point(ViewZoomLevel level, int world_macro_w, int world_macro_h,
                               int screen_w, int screen_h, float max_cell_px,
                               int focus_micro_x, int focus_micro_y) noexcept {
    ZoomViewport view = zoom_layout(level, world_macro_w, world_macro_h, screen_w, screen_h, max_cell_px);
    const int per = view.micros_per_cell();
    view.origin_micro_x = focus_micro_x - view.cols * per / 2;
    view.origin_micro_y = focus_micro_y - view.rows * per / 2;
    place_view_origin(view, world_macro_w, world_macro_h);
    return view;
}

ZoomViewport anchor_to(ZoomViewport target, const ZoomViewport& from,
                       float screen_x, float screen_y,
                       int world_macro_w, int world_macro_h) noexcept {
    const double anchor_x = world_micro_x_at(from, screen_x);
    const double anchor_y = world_micro_y_at(from, screen_y);
    const double per = double(target.micros_per_cell());
    const double origin_x = anchor_x -
                            (double(screen_x) - double(target.origin_px_x)) / double(target.cell_px) * per;
    const double origin_y = anchor_y -
                            (double(screen_y) - double(target.origin_px_y)) / double(target.cell_px) * per;
    // Round to the nearest micro cell so glyph-lattice quantisation costs at
    // most half a target glyph, as the header documents.
    auto to_int = [](double value) { return int(std::llround(std::clamp(value, -1.0e9, 1.0e9))); };
    target.origin_micro_x = to_int(origin_x);
    target.origin_micro_y = to_int(origin_y);
    place_view_origin(target, world_macro_w, world_macro_h);
    return target;
}

ZoomViewport pan_viewport(ZoomViewport view, int dx_cells, int dy_cells,
                          int world_macro_w, int world_macro_h) noexcept {
    const int per = view.micros_per_cell();
    view.origin_micro_x += dx_cells * per;
    view.origin_micro_y += dy_cells * per;
    place_view_origin(view, world_macro_w, world_macro_h);
    return view;
}

bool hover_cell(const ZoomViewport& view, float screen_x, float screen_y,
                int world_macro_w, int world_macro_h,
                int& macro_x, int& macro_y, int& micro_x, int& micro_y) noexcept {
    if (view.cell_px <= 0.f) return false;
    const int col = int(std::floor((double(screen_x) - double(view.origin_px_x)) / double(view.cell_px)));
    const int row = int(std::floor((double(screen_y) - double(view.origin_px_y)) / double(view.cell_px)));
    if (col < 0 || row < 0 || col >= view.cols || row >= view.rows) return false;
    const int per = view.micros_per_cell();
    const int gx = view.origin_micro_x + col * per;
    const int gy = view.origin_micro_y + row * per;
    const int world_micro_w = std::max(0, world_macro_w) * int(micro_per_macro_axis);
    const int world_micro_h = std::max(0, world_macro_h) * int(micro_per_macro_axis);
    if (gx < 0 || gy < 0 || gx >= world_micro_w || gy >= world_micro_h) return false;
    // A glyph that covers several metres reports the metre at its centre.
    micro_x = gx + per / 2;
    micro_y = gy + per / 2;
    macro_x = micro_x / int(micro_per_macro_axis);
    macro_y = micro_y / int(micro_per_macro_axis);
    return true;
}

// ---------------------------------------------------------------------------
// Footer HUD
// ---------------------------------------------------------------------------
void footer_hud_into(std::string& out, ViewZoomLevel level,
                     int macro_x, int macro_y, int micro_x, int micro_y) {
    char buffer[128];
    // view_zoom_name() views a string literal, so it is NUL terminated and safe
    // to hand to snprintf; nothing here may allocate (hot loop).
    const int written = level == ViewZoomLevel::Overview
        ? snprintf(buffer, sizeof(buffer), "LEVEL: %s  macro(%d,%d)  zoom: %u/%u",
                   view_zoom_name(level).data(), macro_x, macro_y,
                   unsigned(view_zoom_ordinal(level)), unsigned(view_zoom_level_count))
        : snprintf(buffer, sizeof(buffer), "LEVEL: %s  macro(%d,%d)  micro(%d,%d)  zoom: %u/%u",
                   view_zoom_name(level).data(), macro_x, macro_y, micro_x, micro_y,
                   unsigned(view_zoom_ordinal(level)), unsigned(view_zoom_level_count));
    if (written > 0) out.assign(buffer, std::min<size_t>(size_t(written), sizeof(buffer) - 1));
    else out.clear();
}
std::string footer_hud(ViewZoomLevel level, int macro_x, int macro_y, int micro_x, int micro_y) {
    std::string out;
    footer_hud_into(out, level, macro_x, macro_y, micro_x, micro_y);
    return out;
}

// ---------------------------------------------------------------------------
// Glyph atlas
// ---------------------------------------------------------------------------
int GlyphAtlas::slot_for(char32_t glyph) noexcept {
    if (glyph < 128) return int(glyph);
    for (size_t i = 0; i < atlas_extras.size(); ++i)
        if (atlas_extras[i] == glyph) return 128 + int(i);
    return -1;
}
const sf::IntRect& GlyphAtlas::slot_rect(int slot) const noexcept {
    return rects_[size_t(std::clamp(slot, 0, slot_count - 1))];
}
bool GlyphAtlas::build(const sf::Font& font, unsigned cell_px, std::string& diagnostic) {
    ready_ = false;
    if (cell_px == 0) {
        diagnostic = "glyph atlas: zero glyph size requested";
        return false;
    }
    const unsigned side = unsigned(columns) * cell_px;
    sf::RenderTexture scratch;
    if (!scratch.resize(sf::Vector2u{side, side})) {
        diagnostic = "glyph atlas: could not create the " + std::to_string(side) + "x" + std::to_string(side) +
                     " scratch render texture (no graphics context?)";
        return false;
    }
    scratch.clear(sf::Color::Transparent);

    // Slot 255 is a solid white cell: background quads sample it, which keeps the
    // whole frame in one draw call against one texture.
    sf::RectangleShape solid(sf::Vector2f{float(cell_px), float(cell_px)});
    solid.setFillColor(sf::Color::White);
    solid.setPosition({float((solid_slot % columns) * cell_px), float((solid_slot / columns) * cell_px)});
    scratch.draw(solid);

    const float line_height = font.getLineSpacing(cell_px);
    std::vector<char32_t> missing;
    for (int slot = 0; slot < slot_count; ++slot) {
        if (slot == solid_slot) continue;
        const char32_t code = slot < 128 ? char32_t(slot) : atlas_extras_at(slot);
        if (code == 0 || code < U' ' || code == U' ') continue; // control codes and blank slots stay transparent
        const sf::Glyph& glyph = font.getGlyph(code, cell_px, false);
        if (glyph.textureRect.size.x == 0 || glyph.textureRect.size.y == 0) {
            missing.push_back(code);
            continue;
        }
        sf::Text text(font, sf::String(code), cell_px);
        text.setFillColor(sf::Color::White);
        text.setPosition({float((slot % columns) * cell_px) + (float(cell_px) - glyph.advance) * 0.5f,
                          float((slot / columns) * cell_px) + (float(cell_px) - line_height) * 0.5f});
        scratch.draw(text);
    }
    scratch.display();
    const sf::Image image = scratch.getTexture().copyToImage();
    if (!texture_.loadFromImage(image)) {
        diagnostic = "glyph atlas: the pre-rendered " + std::to_string(side) + "x" + std::to_string(side) +
                     " atlas could not be uploaded as a texture";
        return false;
    }
    texture_.setSmooth(false); // a pre-rendered bitmap atlas: keep the ASCII edges crisp
    for (int slot = 0; slot < slot_count; ++slot)
        rects_[size_t(slot)] = sf::IntRect({(slot % columns) * int(cell_px), (slot / columns) * int(cell_px)},
                                           {int(cell_px), int(cell_px)});
    cell_px_ = cell_px;
    ready_ = true;
    diagnostic.clear();
    if (!missing.empty()) {
        // Report rather than draw blanks silently (no-break: no swallowed errors).
        const int fallback = slot_for(U'?');
        std::string list;
        for (char32_t code : missing) {
            if (!list.empty()) list += ' ';
            list += "U+" + std::to_string(unsigned(code));
            const int slot = slot_for(code);
            if (slot >= 0 && fallback >= 0) rects_[size_t(slot)] = rects_[size_t(fallback)];
        }
        diagnostic = "glyph atlas: font '" + std::string(embedded_font_name()) + "' has no glyph for " + list +
                     " (drawn as '?')";
    }
    return true;
}

// ---------------------------------------------------------------------------
// Frame building
// ---------------------------------------------------------------------------
void ViewFrame::ensure(const ZoomViewport& view, const GlyphAtlas& atlas) {
    (void)atlas;
    const std::size_t cells = std::size_t(std::max(0, view.cols)) * std::size_t(std::max(0, view.rows));
    if (cells_.size() < cells) cells_.resize(cells);
    if (view.level == ViewZoomLevel::Local) {
        // One symbol per visible macro cell (plus a one-cell border) for the
        // footprint/street overlay that LOCAL paints over the metre grid.
        const std::size_t needed = macro_symbol_scratch_size(view);
        if (macro_symbols_.size() < needed) macro_symbols_.resize(needed);
    }
    // Up to three quads per cell (background, glyph, construction pip) plus a
    // small reserve. Grown only when the layout grows: a steady-state frame
    // (same level, same window) never resizes and therefore never allocates.
    const std::size_t required = (cells * 3 + 64) * 6;
    if (quads_.getVertexCount() < required) quads_.resize(required);
}

void ViewFrame::build(const World& world, const ZoomViewport& view, const GlyphAtlas& atlas,
                      float cursor_px_x, float cursor_px_y, bool cursor_visible) {
    drawn_cells_ = 0;
    drawn_agents_ = 0;
    const int cols = std::max(0, view.cols);
    const int rows = std::max(0, view.rows);
    const std::size_t cell_total = std::size_t(cols) * std::size_t(rows);
    if (cells_.size() < cell_total) cells_.resize(cell_total);
    // LOCAL draws agents as direct quads on top of the cell grid; make room once
    // here (the steady-state allocation test warms this up).
    if (view.level == ViewZoomLevel::Local) {
        const std::size_t needed = (cell_total * 3 + 64 + world.active_agent_ids().size() * 8) * 6;
        if (quads_.getVertexCount() < needed) quads_.resize(needed);
    }
    std::fill(cells_.begin(), cells_.begin() + std::ptrdiff_t(cell_total), FrameCell{});

    const int per = view.micros_per_cell();
    const int micro_axis = int(micro_per_macro_axis);
    const int macro_w = world.grid.empty() ? 0 : int(world.grid.width());
    const int macro_h = world.grid.empty() ? 0 : int(world.grid.height());
    const int origin_macro_x = view.origin_micro_x / micro_axis;
    const int origin_macro_y = view.origin_micro_y / micro_axis;
    const bool micro_level = view.level == ViewZoomLevel::Local;

    auto cell_at = [&](int cx, int cy) -> FrameCell& {
        return cells_[std::size_t(cy) * std::size_t(cols) + std::size_t(cx)];
    };
    // Full cell write; a lower priority never overwrites a higher one. This is
    // the same overlay order the ASCII map uses (terrain < roads < event marks <
    // agents < settlement footprint), so both renderers tell the same story.
    auto paint = [&](int cx, int cy, uint8_t priority, char32_t glyph, sf::Color fg, sf::Color bg) {
        if (cx < 0 || cy < 0 || cx >= cols || cy >= rows) return;
        FrameCell& cell = cell_at(cx, cy);
        if (priority < cell.priority) return;
        cell.priority = priority;
        cell.glyph = glyph;
        cell.fg = fg;
        cell.bg = bg;
        cell.bg_enabled = true;
        cell.pip = false;
    };
    // Glyph-only write (agents, markers): keeps the background the terrain or
    // footprint layer already established.
    auto stamp = [&](int cx, int cy, uint8_t priority, char32_t glyph, sf::Color fg) {
        if (cx < 0 || cy < 0 || cx >= cols || cy >= rows) return;
        FrameCell& cell = cell_at(cx, cy);
        if (priority < cell.priority) return;
        cell.priority = priority;
        cell.glyph = glyph;
        cell.fg = fg;
        cell.bg_enabled = true;
    };
    // Background-only write, used for the 10x10 metre block of a footprint cell.
    auto tint = [&](int cx, int cy, uint8_t priority, sf::Color bg) {
        if (cx < 0 || cy < 0 || cx >= cols || cy >= rows) return;
        FrameCell& cell = cell_at(cx, cy);
        if (priority < cell.priority) return;
        cell.priority = priority;
        cell.bg = bg;
        cell.bg_enabled = true;
    };

    if (macro_w > 0 && macro_h > 0) {
        if (!micro_level) {
            // ---- OVERVIEW / REGION: one glyph per 10 m macro cell ----
            const bool region = view.level == ViewZoomLevel::Region;
            for (int cy = 0; cy < rows; ++cy) {
                const int my = origin_macro_y + cy;
                if (my < 0 || my >= macro_h) continue;
                for (int cx = 0; cx < cols; ++cx) {
                    const int mx = origin_macro_x + cx;
                    if (mx < 0 || mx >= macro_w) continue;
                    const GlyphSpec spec = macro_glyph(world.terrain_at(uint16_t(mx), uint16_t(my)));
                    const sf::Color base = slot_color(spec.fg);
                    // REGION adds elevation shading and a construction pip: this
                    // is the "more detail per glyph" that separates it from
                    // OVERVIEW, which stays a flat world map.
                    const uint8_t elevation = world.grid.macro_at(uint16_t(mx), uint16_t(my)).mean_elevation;
                    paint(cx, cy, 1, char32_t(uint8_t(spec.glyph)), base,
                          shade(base, region ? elevation_factor(elevation) + 0.10f : 0.30f));
                    if (region && macro_has_stacks(world, mx, my)) cell_at(cx, cy).pip = true;
                }
            }
            // Roads between settlements, drawn under everything else.
            std::array<RoadSegment, 64> roads{};
            const size_t road_count = settlement_roads(world, roads.data(), roads.size());
            for (size_t k = 0; k < road_count; ++k)
                walk_line(roads[k].x1, roads[k].y1, roads[k].x2, roads[k].y2, [&](int wx, int wy) {
                    if (!is_land(world, wx, wy)) return;
                    const int cx = wx - origin_macro_x, cy = wy - origin_macro_y;
                    if (cx < 0 || cy < 0 || cx >= cols || cy >= rows) return;
                    paint(cx, cy, 3, U':', slot_color(GlyphColor::Road), cell_at(cx, cy).bg);
                });
            // Recent event marks, the same glyphs the ASCII map shows.
            const uint64_t shown_tick = world.tick ? world.tick - 1 : 0;
            for (size_t i = world.chronicle.size(); i > 0; --i) {
                const Event& event = world.chronicle.at(i - 1);
                if (event.tick > shown_tick) continue;
                if (shown_tick - event.tick > 2) break;
                if (event.actor >= world.agents.size()) continue;
                const uint16_t type = event.type;
                char32_t mark = 0;
                sf::Color color = event_gather;
                if (type == uint16_t(EventType::Gather)) { mark = U'+'; }
                else if (type == uint16_t(EventType::Conflict) || type == uint16_t(EventType::Starvation)) { mark = U'!'; color = event_conflict; }
                else if (type == uint16_t(EventType::Share)) { mark = U'&'; color = event_share; }
                else if (type == uint16_t(EventType::FactionFormed) || type == uint16_t(EventType::FactionJoined) ||
                         type == uint16_t(EventType::FactionDecree)) { mark = U'&'; color = faction_color(world, event.subject); }
                else if (type == uint16_t(EventType::Vision)) { mark = U'?'; color = sf::Color(150, 190, 255); }
                else if (type == uint16_t(EventType::Dialogue)) { mark = U'!'; color = sf::Color(222, 208, 120); }
                if (!mark) continue;
                stamp(int(event.x) - origin_macro_x, int(event.y) - origin_macro_y, 4, mark, color);
            }
            // Agents as '@' glyphs, coloured by faction.
            for (Id id : world.active_agent_ids()) {
                const Agent& agent = world.agents[id];
                const int gx = int(agent.x) * micro_axis + int(agent.micro_x);
                const int gy = int(agent.y) * micro_axis + int(agent.micro_y);
                stamp(gx / per - origin_macro_x, gy / per - origin_macro_y, 5, U'@',
                      faction_color(world, agent.faction));
            }
            // Settlements last, so a footprint never vanishes under a crowd.
            // settlement_max_cells, not the historical 128: a tier-3 city emits
            // 184 cells, and the SFML view must not drop its hall and houses.
            std::array<SettlementCell, settlement_max_cells> layout{};
            for (Id id = 0; id < world.locations.size(); ++id) {
                const Location& place = world.locations[id];
                if (!place.settlement_level) continue;
                if (region) {
                    const size_t count = settlement_layout(world, id, layout.data(), layout.size());
                    for (size_t k = 0; k < count; ++k) {
                        const char symbol = layout[k].glyph;
                        paint(int(place.settlement_x) + layout[k].dx - origin_macro_x,
                              int(place.settlement_y) + layout[k].dy - origin_macro_y, 6,
                              char32_t(uint8_t(symbol)), settlement_foreground(world, place, symbol),
                              shade(settlement_symbol_color(symbol), 0.34f));
                    }
                } else {
                    // OVERVIEW: one tier-aware marker glyph per settlement.
                    const char32_t marker = settlement_marker_glyph(place.settlement_level);
                    const int cx = int(place.settlement_x) - origin_macro_x;
                    const int cy = int(place.settlement_y) - origin_macro_y;
                    if (cx < 0 || cy < 0 || cx >= cols || cy >= rows) continue;
                    const sf::Color owner = faction_color(world, place.faction_owner);
                    paint(cx, cy, 6, marker, owner, shade(owner, 0.34f));
                }
            }
        } else {
            // ---- LOCAL: one glyph per 1 m micro cell ----
            for (int cy = 0; cy < rows; ++cy) {
                const int gy = view.origin_micro_y + cy;
                if (gy < 0) continue;
                const int my = gy / micro_axis;
                if (my >= macro_h) continue;
                const uint16_t uy = uint16_t(gy % micro_axis);
                const uint32_t row_index = WorldGrid::macro_index(0, uint16_t(my), uint16_t(macro_w));
                for (int cx = 0; cx < cols; ++cx) {
                    const int gx = view.origin_micro_x + cx;
                    if (gx < 0) continue;
                    const int mx = gx / micro_axis;
                    if (mx >= macro_w) continue;
                    const uint16_t ux = uint16_t(gx % micro_axis);
                    const MicroCell& micro = world.grid.micro_at(row_index + uint32_t(mx), ux, uy);
                    const char terrain_glyph_char = micro_terrain_glyph(micro_terrain(micro));
                    const GlyphColor terrain_slot = glyph_color(terrain_glyph_char);
                    char32_t glyph = char32_t(uint8_t(terrain_glyph_char));
                    sf::Color fg = slot_color(terrain_slot);
                    sf::Color bg = shade(slot_color(terrain_slot), elevation_factor(micro.elevation));
                    uint8_t priority = 1;
                    if (micro.block_count) {
                        // Block stacks: a light platform for 1-2 blocks, a heavy
                        // one for 3-4, with the count as a digit when the glyph
                        // is big enough to carry it ("if space allows").
                        const bool heavy = micro.block_count >= 3;
                        bg = shade(heavy ? stack_heavy : stack_light, 0.72f);
                        fg = heavy ? sf::Color(255, 245, 220) : sf::Color(226, 214, 190);
                        if (view.cell_px >= digit_glyph_min_px) glyph = char32_t(uint8_t(micro_glyph(micro).glyph));
                        priority = 4;
                    }
                    paint(cx, cy, priority, glyph, fg, bg);
                }
            }
            // Clay deposits (F4): one marker per visible node. The node list is
            // sparse, so this is a single scan of the list rather than a
            // per-visible-cell lookup, and it allocates nothing.
            for (const ClayNode& node : world.clay_nodes) {
                if (!node.amount) continue;
                const uint32_t macro = node.micro_index / micro_per_macro_area;
                const int gx = int(macro % world.grid.width()) * micro_axis + int(node.micro_index % micro_per_macro_axis);
                const int gy = int(macro / world.grid.width()) * micro_axis +
                               int((node.micro_index % micro_per_macro_area) / micro_per_macro_axis);
                const int cx = gx - view.origin_micro_x, cy = gy - view.origin_micro_y;
                if (cx < 0 || cy < 0 || cx >= cols || cy >= rows) continue;
                paint(cx, cy, 2, U'c', slot_color(GlyphColor::Resource), cell_at(cx, cy).bg);
            }
            // Settlement footprint + street overlay: a macro footprint cell owns
            // its whole 10x10 metre block, drawn as a tinted district with the
            // footprint glyph (wall █, dwelling D, street ·) at the block centre.
            if (macro_symbols_.size() >= macro_symbol_scratch_size(view)) {
                const int stride = cols / micro_axis + 3;
                const int lines = rows / micro_axis + 3;
                std::fill(macro_symbols_.begin(), macro_symbols_.begin() + std::ptrdiff_t(macro_symbol_scratch_size(view)), char{});
                auto set_symbol = [&](int wx, int wy, char value) {
                    const int sx = wx - origin_macro_x + 1, sy = wy - origin_macro_y + 1;
                    if (sx < 0 || sy < 0 || sx >= stride || sy >= lines) return;
                    macro_symbols_[size_t(sy) * size_t(stride) + size_t(sx)] = value;
                };
                std::array<RoadSegment, 64> roads{};
                const size_t road_count = settlement_roads(world, roads.data(), roads.size());
                for (size_t k = 0; k < road_count; ++k)
                    walk_line(roads[k].x1, roads[k].y1, roads[k].x2, roads[k].y2, [&](int wx, int wy) {
                        if (is_land(world, wx, wy)) set_symbol(wx, wy, ':');
                    });
                std::array<SettlementCell, settlement_max_cells> layout{};
                for (Id id = 0; id < world.locations.size(); ++id) {
                    const Location& place = world.locations[id];
                    if (!place.settlement_level) continue;
                    const size_t count = settlement_layout(world, id, layout.data(), layout.size());
                    for (size_t k = 0; k < count; ++k)
                        set_symbol(int(place.settlement_x) + layout[k].dx,
                                   int(place.settlement_y) + layout[k].dy, layout[k].glyph);
                }
                for (int sy = 0; sy < lines; ++sy) {
                    const int my = origin_macro_y + sy - 1;
                    if (my < 0 || my >= macro_h) continue;
                    for (int sx = 0; sx < stride; ++sx) {
                        const int mx = origin_macro_x + sx - 1;
                        if (mx < 0 || mx >= macro_w) continue;
                        const char symbol = macro_symbols_[size_t(sy) * size_t(stride) + size_t(sx)];
                        if (!symbol) continue;
                        const sf::Color district = settlement_district_tint(symbol);
                        const int base_x = mx * micro_axis - view.origin_micro_x;
                        const int base_y = my * micro_axis - view.origin_micro_y;
                        for (int by = 0; by < micro_axis; ++by)
                            for (int bx = 0; bx < micro_axis; ++bx)
                                tint(base_x + bx, base_y + by, 3, district);
                        paint(base_x + micro_axis / 2, base_y + micro_axis / 2, 3,
                              settlement_micro_glyph(symbol), settlement_symbol_color(symbol), district);
                    }
                }
            }
            // F5: agents are emitted as direct quads at their continuous
            // position after the cell grid (see below), so they are not stamped
            // into the per-cell overlay at LOCAL.
        }
    }

    // Cursor highlight: makes the cursor-anchored transition visible by hand.
    if (cursor_visible && view.cell_px > 0.f) {
        const int col = int(std::floor((double(cursor_px_x) - double(view.origin_px_x)) / double(view.cell_px)));
        const int row = int(std::floor((double(cursor_px_y) - double(view.origin_px_y)) / double(view.cell_px)));
        if (col >= 0 && row >= 0 && col < cols && row < rows) {
            FrameCell& cell = cell_at(col, row);
            if (cell.priority) cell.bg = brighten(mix(cell.bg, sf::Color(255, 255, 255), 0.30f), 24);
        }
    }

    // Emit geometry: at most three quads per cell, all sampling one atlas.
    std::size_t cursor = 0;
    const std::size_t capacity = quads_.getVertexCount();
    const float px = std::max(1.f, view.cell_px);
    for (int cy = 0; cy < rows; ++cy) {
        const float y = view.origin_px_y + float(cy) * px;
        for (int cx = 0; cx < cols; ++cx) {
            const FrameCell& cell = cell_at(cx, cy);
            if (!cell.priority) continue;
            ++drawn_cells_;
            const float x = view.origin_px_x + float(cx) * px;
            if (cell.bg_enabled && cursor + 6 <= capacity)
                push_quad(quads_, cursor, x, y, px, cell.bg, atlas.solid_rect());
            if (cell.glyph && cell.glyph != U' ') {
                const int slot = GlyphAtlas::slot_for(cell.glyph);
                if (slot >= 0 && cursor + 6 <= capacity)
                    push_quad(quads_, cursor, x, y, px, cell.fg, atlas.slot_rect(slot));
            }
            if (cell.pip && cursor + 6 <= capacity) {
                const float size = std::max(2.f, px * 0.24f);
                push_quad(quads_, cursor, x + px - size - 1.f, y + 1.f, size,
                          slot_color(GlyphColor::Stone), atlas.solid_rect());
            }
        }
    }
    // F5 LOCAL agents: one glyph quad per visible agent at its continuous
    // position, not a cell stamp. F7: the position is the interpolated visual
    // trail, so a moving agent is drawn between cells on intermediate ticks.
    if (view.level == ViewZoomLevel::Local) {
        const int slot = GlyphAtlas::slot_for(U'@');
        const float right = view.origin_px_x + float(cols) * px;
        const float bottom = view.origin_px_y + float(rows) * px;
        for (Id id : world.active_agent_ids()) {
            const Agent& agent = world.agents[id];
            const float gx = agent.visual_micro_x;
            const float gy = agent.visual_micro_y;
            const float sx = view.origin_px_x + (gx - float(view.origin_micro_x)) * px;
            const float sy = view.origin_px_y + (gy - float(view.origin_micro_y)) * px;
            if (sx + px <= view.origin_px_x || sy + px <= view.origin_px_y || sx >= right || sy >= bottom) continue;
            if (slot < 0 || cursor + 6 > capacity) break;
            push_quad(quads_, cursor, sx, sy, px, faction_color(world, agent.faction), atlas.slot_rect(slot));
            ++drawn_agents_;
        }
        // F6: a short-lived '?'/'!' above the head for a recent vision/dialogue.
        const uint64_t shown_tick = world.tick ? world.tick - 1 : 0;
        for (size_t i = world.chronicle.size(); i > 0; --i) {
            const Event& event = world.chronicle.at(i - 1);
            if (event.tick > shown_tick) continue;
            if (shown_tick - event.tick > 2) break;
            if (event.actor >= world.agents.size() || !world.agents[event.actor].active) continue;
            char32_t mark = 0;
            sf::Color colour = sf::Color(150, 190, 255);
            if (event.type == uint16_t(EventType::Vision)) mark = U'?';
            else if (event.type == uint16_t(EventType::Dialogue)) { mark = U'!'; colour = sf::Color(222, 208, 120); }
            if (!mark) continue;
            const int marker_slot = GlyphAtlas::slot_for(mark);
            const Agent& agent = world.agents[event.actor];
            // F7: the marker follows the same interpolated position as the glyph.
            const float gx = agent.visual_micro_x;
            const float gy = agent.visual_micro_y;
            const float sx = view.origin_px_x + (gx - float(view.origin_micro_x)) * px;
            const float sy = view.origin_px_y + (gy - float(view.origin_micro_y)) * px - px * 0.75f;
            if (marker_slot < 0 || cursor + 6 > capacity) break;
            push_quad(quads_, cursor, sx, sy, px, colour, atlas.slot_rect(marker_slot));
        }
    }
    quads_.resize(cursor);
}

void ViewFrame::draw(sf::RenderTarget& target, const GlyphAtlas& atlas) const {
    if (!atlas.ready() || quads_.getVertexCount() == 0) return;
    target.draw(quads_, sf::RenderStates(&atlas.texture()));
}

// ---------------------------------------------------------------------------
// Font + window loop
// ---------------------------------------------------------------------------
bool load_view_font(sf::Font& font, std::string& diagnostic) {
    const std::span<const std::byte> embedded = embedded_font_data();
    if (!embedded.empty() && font.openFromMemory(embedded.data(), embedded.size())) {
        diagnostic.clear();
        return true;
    }
    constexpr const char* fallback_paths[] = {
        "/System/Library/Fonts/Menlo.ttc",
        "/System/Library/Fonts/Monaco.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "C:/Windows/Fonts/consola.ttf",
    };
    for (const char* path : fallback_paths) {
        if (font.openFromFile(path)) {
            diagnostic = std::string("embedded font unavailable, using system font '") + path + "'";
            return true;
        }
    }
    diagnostic = "no monospace font available: the embedded font failed to load and no system fallback was found";
    return false;
}

void run_view(World& world) {
    // A view of an uninitialized world has nothing to draw: fail with a clear
    // diagnostic instead of an empty window with a meaningless HUD.
    if (world.grid.empty() || world.terrain.empty() || world.width == 0 || world.height == 0) {
        std::cerr << "view: world is not initialized (world=" << world.width << 'x' << world.height
                  << " terrain=" << world.terrain.size() << " macros=" << world.grid.macro_count()
                  << "): call World::initialize() before run_view()\n";
        return;
    }
    sf::Font font;
    std::string font_note;
    if (!load_view_font(font, font_note)) {
        std::cerr << "view: " << font_note << '\n';
        return;
    }
    if (!font_note.empty()) std::cerr << "view: " << font_note << '\n';
    font.setSmooth(false); // bitmap glyphs: keep the ASCII look crisp

    const sf::VideoMode desktop = sf::VideoMode::getDesktopMode();
    sf::RenderWindow window(desktop, "", sf::Style::None, sf::State::Fullscreen);
    window.setVerticalSyncEnabled(true);
    window.setFramerateLimit(30);
    window.setMouseCursorVisible(true);

    // Built once at startup and reused for every frame afterwards.
    GlyphAtlas atlas;
    std::string atlas_note;
    if (!atlas.build(font, view_atlas_cell_px, atlas_note)) {
        std::cerr << "view: " << atlas_note << '\n';
        return;
    }
    if (!atlas_note.empty()) std::cerr << "view: " << atlas_note << '\n';

    const int screen_w = std::max(1, int(desktop.size.x));
    const int screen_h = std::max(1, int(desktop.size.y));
    const unsigned hud_px = unsigned(std::clamp(screen_h / 48, 12, 22));
    const int footer_h = int(font.getLineSpacing(hud_px)) + 6;
    const int map_h = std::max(1, screen_h - footer_h);
    const int world_macro_w = int(world.width), world_macro_h = int(world.height);

    CameraZoom zoom;
    // F4: window-sized defaults per level; the camera scale is continuous.
    zoom.set_level_defaults(zoom_level_defaults(world_macro_w, world_macro_h, screen_w, map_h,
                                                float(atlas.cell_px())));
    zoom.pixels_per_meter = zoom.level_default_ppm[0];
    std::array<ZoomViewport, view_zoom_level_count> views{};
    std::array<std::array<int, 2>, view_zoom_level_count> origins{};
    const int centre_x = world_macro_w * int(micro_per_macro_axis) / 2;
    const int centre_y = world_macro_h * int(micro_per_macro_axis) / 2;
    for (size_t i = 0; i < view_zoom_level_count; ++i) {
        const ZoomViewport view = viewport_at_point(ViewZoomLevel(uint8_t(i)), world_macro_w, world_macro_h,
                                                    screen_w, map_h, float(atlas.cell_px()), centre_x, centre_y);
        origins[i] = {view.origin_micro_x, view.origin_micro_y};
    }

    ViewFrame frame;
    std::string hud;
    hud.reserve(512);
    std::string hint;
    hint.reserve(256);
    std::string last_hud;
    sf::Text hud_text(font, "", hud_px);
    hud_text.setFillColor(sf::Color(216, 216, 216));

    bool quit = false, paused = false, dragging = false;
    uint32_t speed = 1;
    sf::Vector2i last_mouse{};
    Id last_settlement = invalid_id;
    int hover_macro_x = world_macro_w / 2, hover_macro_y = world_macro_h / 2;
    int hover_micro_x = hover_macro_x * int(micro_per_macro_axis) + int(micro_per_macro_axis) / 2;
    int hover_micro_y = hover_macro_y * int(micro_per_macro_axis) + int(micro_per_macro_axis) / 2;

    auto index_of = [](ViewZoomLevel level) { return size_t(uint8_t(level)); };
    // Re-sizes a level for the current window and re-applies its stored origin.
    // The active level uses the continuous camera scale; the other levels keep
    // their default scale until they are entered (entering anchors them).
    auto refresh = [&](ViewZoomLevel level) -> const ZoomViewport& {
        const size_t i = index_of(level);
        const float ppm = level == zoom.level ? zoom.pixels_per_meter : zoom.level_default_ppm[i];
        ZoomViewport view = zoom_layout_continuous(level, world_macro_w, world_macro_h, screen_w, map_h,
                                                   float(atlas.cell_px()), ppm);
        view.origin_micro_x = origins[i][0];
        view.origin_micro_y = origins[i][1];
        place_view_origin(view, world_macro_w, world_macro_h);
        origins[i][0] = view.origin_micro_x;
        origins[i][1] = view.origin_micro_y;
        views[i] = view;
        return views[i];
    };
    auto set_view = [&](ViewZoomLevel level, const ZoomViewport& view) {
        const size_t i = index_of(level);
        origins[i][0] = view.origin_micro_x;
        origins[i][1] = view.origin_micro_y;
        views[i] = view;
    };
    // A continuous-zoom window centred on a world point (Tab / Home).
    auto centred_view = [&](ViewZoomLevel level, float ppm, int focus_x, int focus_y) {
        ZoomViewport view = zoom_layout_continuous(level, world_macro_w, world_macro_h, screen_w, map_h,
                                                   float(atlas.cell_px()), ppm);
        const int per = view.micros_per_cell();
        view.origin_micro_x = focus_x - view.cols * per / 2;
        view.origin_micro_y = focus_y - view.rows * per / 2;
        place_view_origin(view, world_macro_w, world_macro_h);
        return view;
    };
    // Cursor-anchored continuous zoom: the world point under the cursor and the
    // px/metre scale stay put; only the glyph granularity changes with the level.
    auto apply_zoom = [&](ViewZoomLevel next_level, float next_ppm) {
        const ViewZoomLevel before = zoom.level;
        if (next_level == before && next_ppm == zoom.pixels_per_meter) return;
        const ZoomViewport from = refresh(before);
        const sf::Vector2i mouse = sf::Mouse::getPosition(window);
        const ZoomViewport target = zoom_layout_continuous(next_level, world_macro_w, world_macro_h, screen_w, map_h,
                                                           float(atlas.cell_px()), next_ppm);
        const ZoomViewport anchored = anchor_to(target, from, float(mouse.x), float(mouse.y),
                                                world_macro_w, world_macro_h);
        set_view(next_level, anchored);
        zoom.level = next_level;
        zoom.pixels_per_meter = next_ppm;
        if (next_level != before)
            std::cout << "view: " << view_zoom_name(next_level) << " (zoom "
                      << unsigned(view_zoom_ordinal(next_level)) << "/" << view_zoom_level_count << ")  " << next_ppm
                      << " px/m  anchor micro(" << int(world_micro_x_at(from, float(mouse.x))) << ','
                      << int(world_micro_y_at(from, float(mouse.y))) << ")  glyph " << anchored.cell_px << "px\n";
    };
    for (size_t i = 0; i < view_zoom_level_count; ++i) refresh(ViewZoomLevel(uint8_t(i)));

    while (window.isOpen() && !quit) {
        for (size_t i = 0; i < view_zoom_level_count; ++i) refresh(ViewZoomLevel(uint8_t(i)));
        // NOTE: never bind a ZoomViewport reference across an event that can step
        // the level (goto_level rewrites views[]); re-read views[index_of(level)]
        // at each use instead. Panning must always use the *current* level's cell
        // size, otherwise a zoom-while-panning jumps the camera.
        auto current_view = [&]() -> const ZoomViewport& { return views[index_of(zoom.level)]; };

        while (const auto event = window.pollEvent()) {
            if (event->is<sf::Event::Closed>()) { quit = true; break; }
            if (const auto* key = event->getIf<sf::Event::KeyPressed>()) {
                const bool plus_key = key->code == sf::Keyboard::Key::Equal || key->code == sf::Keyboard::Key::Add;
                const bool minus_key = key->code == sf::Keyboard::Key::Hyphen || key->code == sf::Keyboard::Key::Subtract;
                if (plus_key || minus_key) {
                    // Discrete F4 step: the target level's default scale is applied.
                    CameraZoom probe = zoom;
                    if (probe.handle_key(key->control, plus_key, minus_key)) {
                        if (probe.level == zoom.level) {
                            std::cout << "view: already at LEVEL: " << view_zoom_name(zoom.level) << " (zoom "
                                      << unsigned(view_zoom_ordinal(zoom.level)) << "/" << view_zoom_level_count << ")\n";
                        } else {
                            apply_zoom(probe.level, probe.pixels_per_meter);
                        }
                    }
                    continue;
                }
                switch (key->code) {
                    case sf::Keyboard::Key::Escape:
                    case sf::Keyboard::Key::Q: quit = true; break;
                    case sf::Keyboard::Key::Space: paused = !paused; break;
                    case sf::Keyboard::Key::N: paused = true; world.step(); break;
                    case sf::Keyboard::Key::Tab: {
                        for (size_t k = 0; k < world.locations.size(); ++k) {
                            const Id id = Id((size_t(last_settlement) + 1 + k) % world.locations.size());
                            const Location& place = world.locations[id];
                            if (!place.settlement_level) continue;
                            last_settlement = id;
                            const ZoomViewport jumped = centred_view(
                                zoom.level, zoom.pixels_per_meter,
                                int(place.settlement_x) * int(micro_per_macro_axis) + int(micro_per_macro_axis) / 2,
                                int(place.settlement_y) * int(micro_per_macro_axis) + int(micro_per_macro_axis) / 2);
                            set_view(zoom.level, jumped);
                            std::cout << "view: jumped to settlement " << id << " at " << int(place.settlement_x) << ','
                                      << int(place.settlement_y) << " (tier " << unsigned(place.settlement_level) << ")\n";
                            break;
                        }
                        break;
                    }
                    case sf::Keyboard::Key::Home:
                        set_view(zoom.level, centred_view(zoom.level, zoom.pixels_per_meter, centre_x, centre_y));
                        break;
                    default: break;
                }
            }
            if (const auto* wheel = event->getIf<sf::Event::MouseWheelScrolled>()) {
                if (wheel->delta == 0.f) continue;
                const bool control = sf::Keyboard::isKeyPressed(sf::Keyboard::Key::LControl) ||
                                     sf::Keyboard::isKeyPressed(sf::Keyboard::Key::RControl);
                CameraZoom probe = zoom;
                if (control) {
                    // Ctrl+wheel stays the discrete F3 step.
                    if (probe.handle_scroll(true, wheel->delta)) apply_zoom(probe.level, probe.pixels_per_meter);
                } else if (probe.handle_wheel(wheel->delta)) {
                    // Plain wheel: continuous scale, level follows the thresholds.
                    apply_zoom(probe.level, probe.pixels_per_meter);
                }
            }
            if (const auto* button = event->getIf<sf::Event::MouseButtonPressed>())
                if (button->button == sf::Mouse::Button::Left) { dragging = true; last_mouse = button->position; }
            if (const auto* button = event->getIf<sf::Event::MouseButtonReleased>())
                if (button->button == sf::Mouse::Button::Left) dragging = false;
            if (const auto* motion = event->getIf<sf::Event::MouseMoved>()) {
                if (dragging) {
                    const ZoomViewport& panning = current_view();
                    const float px = std::max(1.f, panning.cell_px);
                    const int dx = int(std::lround(float(motion->position.x - last_mouse.x) / px));
                    const int dy = int(std::lround(float(motion->position.y - last_mouse.y) / px));
                    last_mouse = motion->position;
                    if (dx || dy)
                        set_view(zoom.level, pan_viewport(panning, -dx, -dy, world_macro_w, world_macro_h));
                }
            }
        }
        if (quit) break;

        // Held movement keys. LOCAL pans by half a macro cell (5 m) per tick so
        // it does not crawl at metre granularity.
        const int pan_step = zoom.is_local() ? int(micro_per_macro_axis) / 2 : 2;
        int pan_dx = 0, pan_dy = 0;
        if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Left) || sf::Keyboard::isKeyPressed(sf::Keyboard::Key::A)) pan_dx -= pan_step;
        if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Right) || sf::Keyboard::isKeyPressed(sf::Keyboard::Key::D)) pan_dx += pan_step;
        if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Up) || sf::Keyboard::isKeyPressed(sf::Keyboard::Key::W)) pan_dy -= pan_step;
        if (sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Down) || sf::Keyboard::isKeyPressed(sf::Keyboard::Key::S)) pan_dy += pan_step;
        if (pan_dx || pan_dy)
            set_view(zoom.level, pan_viewport(current_view(), pan_dx, pan_dy, world_macro_w, world_macro_h));

        if (!paused) world.step(speed);
        const ZoomViewport& active = views[index_of(zoom.level)];

        // ---- footer HUD + hover readout ----
        const sf::Vector2i mouse = sf::Mouse::getPosition(window);
        const bool cursor_visible = mouse.x >= 0 && mouse.y >= 0 && mouse.y < map_h && mouse.x < screen_w;
        const bool hovered = cursor_visible &&
            hover_cell(active, float(mouse.x), float(mouse.y), world_macro_w, world_macro_h,
                       hover_macro_x, hover_macro_y, hover_micro_x, hover_micro_y);
        // Keep the last hovered cell when the cursor leaves the map, so the HUD
        // never claims "macro(0,0)" for "nothing is hovered".
        const int macro_x = hover_macro_x, macro_y = hover_macro_y;
        const int micro_x = hover_micro_x, micro_y = hover_micro_y;
        footer_hud_into(hud, zoom.level, macro_x, macro_y, micro_x, micro_y);
        hud += "   wheel zoom  Ctrl+plus/minus levels";
        if (hovered) {
            hint.assign("  \u2022  ");
            if (zoom.is_local()) {
                const uint32_t macro_index = WorldGrid::macro_index(uint16_t(macro_x), uint16_t(macro_y),
                                                                   world.grid.width());
                const MicroCell& cell = world.grid.micro_at(macro_index, uint16_t(micro_x % int(micro_per_macro_axis)),
                                                            uint16_t(micro_y % int(micro_per_macro_axis)));
                hint += "micro ";
                hint += micro_terrain_glyph(micro_terrain(cell));
                hint += " height=";
                hint += std::to_string(micro_surface_height(cell));
                hint += " blocks=";
                hint += std::to_string(cell.block_count);
            } else {
                const TerrainKind kind = world.terrain_at(uint16_t(macro_x), uint16_t(macro_y));
                const Id region = world.region_at(uint16_t(macro_x), uint16_t(macro_y));
                hint += terrain_name(kind);
                if (region < world.locations.size()) {
                    hint += " region=";
                    hint += location_name(world.seed, region);
                    hint += " settlement=";
                    hint += std::to_string(unsigned(world.locations[region].settlement_level));
                    hint += " owner=";
                    hint += world.locations[region].faction_owner < world.factions.size()
                                ? faction_name(world.seed, world.locations[region].faction_owner)
                                : std::string("none");
                }
            }
            hint += "  \u2022  Space pause  N step  WASD/arrows pan  Tab settlement  Q quit";
        } else {
            hint.assign("  \u2022  Space pause  N step  WASD/arrows pan  drag pan  Tab settlement  Q quit");
        }
        hud += hint;
        if (last_hud != hud) { // rebuild the sf::Text only when the text changed
            hud_text.setString(hud);
            last_hud = hud;
        }

        window.clear(background_clear);
        frame.ensure(active, atlas);
        frame.build(world, active, atlas, float(mouse.x), float(mouse.y), cursor_visible && hovered);
        frame.draw(window, atlas);
        hud_text.setPosition({0.f, float(map_h) + 2.f});
        window.draw(hud_text);
        window.display();
    }
    window.close();
}
} // namespace sim
