#pragma once
// SFML presentation (F3 redesign).
//
// Three discrete zoom levels replace F2's two, and the renderer is a monospace
// glyph atlas instead of coloured quads:
//
//   OVERVIEW  1 glyph = 1 macro cell (10 m), whole world in the window
//   REGION    1 glyph = 1 macro cell (10 m), ~40x30 macro cells, elev. shading
//   LOCAL     1 glyph = 1 micro cell (1 m), block stacks + settlement footprint
//
// Everything the renderer does that can be reasoned about without a GPU (the
// zoom state machine, layout sizing, cursor anchoring, the footer text) is a
// pure function in this header so tests/view_test.cpp can cover it headlessly.
#include "sim/engine.hpp"
#include "sim/render.hpp"
#include <SFML/Graphics.hpp>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sim {

// ---------------------------------------------------------------------------
// Zoom contract
// ---------------------------------------------------------------------------
// The window's zoom levels. `ZoomLevel` in render.hpp stays the CLI's frozen
// Macro/Micro contract and is deliberately not reused here.
enum class ViewZoomLevel : uint8_t { Overview = 0, Region = 1, Local = 2 };
inline constexpr size_t view_zoom_level_count = 3;

std::string_view view_zoom_name(ViewZoomLevel level) noexcept; // "OVERVIEW" | "REGION" | "LOCAL"
uint8_t view_zoom_ordinal(ViewZoomLevel level) noexcept;       // 1 | 2 | 3 (HUD "zoom: N/3")
// World extent each glyph covers at that level, in 1 m micro cells.
int view_zoom_micros_per_cell(ViewZoomLevel level) noexcept;   // 10 | 10 | 1

// ---------------------------------------------------------------------------
// F4 continuous zoom contract
// ---------------------------------------------------------------------------
// `pixels_per_meter` is the single continuous camera scale. The level is
// derived from it with 10% hysteresis so a wheel resting on a threshold cannot
// thrash between levels:
//
//   OVERVIEW  ppm < 2.2            REGION  2.2 .. 4.6            LOCAL  > 4.6
//
// Switching up happens at the threshold, switching back down at 90% of it.
// World scale is preserved across a switch (the world point under the cursor and
// the metres-per-pixel stay continuous); only the glyph granularity changes,
// because a REGION glyph is a 10 m cell and a LOCAL glyph is a 1 m cell.
inline constexpr float zoom_ppm_min = 1.0f;                  // whole-world limit
inline constexpr float zoom_ppm_max = 48.0f;                 // 48 px per metre
inline constexpr float zoom_overview_region_ppm = 2.2f;
inline constexpr float zoom_region_local_ppm = 4.6f;
inline constexpr float zoom_level_hysteresis = 0.10f;
inline constexpr float zoom_wheel_factor = 1.25f;            // per wheel notch

// SFML-free zoom state machine, extended additively from F2/F3. Ctrl+plus /
// Ctrl+minus (and Ctrl+wheel) still step one discrete level and snap
// `pixels_per_meter` to that level's default; the plain wheel now changes
// `pixels_per_meter` continuously and the level follows the thresholds above.
struct CameraZoom {
    ViewZoomLevel level{ViewZoomLevel::Overview};
    float pixels_per_meter{1.0f};
    // Defaults used by the discrete step. The window loop overwrites these with
    // the window-sized defaults from zoom_level_defaults() at startup.
    std::array<float, view_zoom_level_count> level_default_ppm{1.0f, 2.4f, 36.0f};

    bool is_overview() const noexcept { return level == ViewZoomLevel::Overview; }
    bool is_region() const noexcept { return level == ViewZoomLevel::Region; }
    bool is_local() const noexcept { return level == ViewZoomLevel::Local; }
    // Glyph-granularity predicates kept from F2: macro == one glyph is one 10 m
    // cell (Overview and Region), micro == one glyph is one 1 m cell (Local).
    bool is_macro() const noexcept { return level != ViewZoomLevel::Local; }
    bool is_micro() const noexcept { return level == ViewZoomLevel::Local; }
    uint8_t ordinal() const noexcept { return view_zoom_ordinal(level); }

    void set_level_defaults(const std::array<float, view_zoom_level_count>& defaults) noexcept {
        level_default_ppm = defaults;
    }
    // The level the continuous scale belongs to, honouring the hysteresis band
    // around `current`. Pure and monotonic: large jumps cascade through levels.
    ViewZoomLevel level_for_pixels_per_meter(float ppm, ViewZoomLevel current) const noexcept;

    // Returns true when the level actually changed (discrete F2/F3 semantics).
    bool zoom_in() noexcept;
    bool zoom_out() noexcept;
    bool set_level(ViewZoomLevel next) noexcept;
    // Ctrl+Equal/Add or Ctrl+Hyphen/Subtract. Returns true when consumed.
    bool handle_key(bool control, bool plus, bool minus) noexcept;
    // Ctrl+wheel discrete step. Returns true when consumed.
    bool handle_scroll(bool control, float delta) noexcept;
    // Plain wheel continuous zoom. Returns true when the scale or level changed.
    bool handle_wheel(float delta) noexcept;
};

// Window-sized default scale per level (the level's fit), clamped into its
// hysteresis band so a very large or very small world can never start outside
// the band that defines its level.
std::array<float, view_zoom_level_count> zoom_level_defaults(int world_macro_w, int world_macro_h,
                                                             int screen_w, int screen_h,
                                                             float max_cell_px) noexcept;

// ---------------------------------------------------------------------------
// Camera window
// ---------------------------------------------------------------------------
// Visible glyph window. The origin is a world position in 1 m micro cells and is
// always a multiple of micros_per_cell(), so the renderer never draws a partial
// glyph; the price is that cursor anchoring is exact to within half a glyph
// cell of the target level (<= 5 micro cells at REGION, < 1 at LOCAL).
struct ZoomViewport {
    ViewZoomLevel level{ViewZoomLevel::Overview};
    int origin_micro_x{};
    int origin_micro_y{};
    int cols{};      // visible glyph cells
    int rows{};
    float cell_px{12.f};                    // glyph cell edge in pixels
    float origin_px_x{};                    // screen pixel of the first glyph
    float origin_px_y{};
    int micros_per_cell() const noexcept { return view_zoom_micros_per_cell(level); }
    int origin_cells_x() const noexcept { return origin_micro_x / micros_per_cell(); }
    int origin_cells_y() const noexcept { return origin_micro_y / micros_per_cell(); }
};

// Upper bound on glyph cells in one frame; a world larger than this is cropped
// (only reachable with absurd --size values) instead of allocating unbounded
// vertex memory.
inline constexpr int max_view_cells = 262144;

// Sizes a level for a window of screen_w x screen_h pixels. `max_cell_px` is the
// atlas resolution: the drawn glyph never exceeds the rasterised glyph.
ZoomViewport zoom_layout(ViewZoomLevel level, int world_macro_w, int world_macro_h,
                         int screen_w, int screen_h, float max_cell_px) noexcept;

// Continuous-zoom layout: the same window/clamping rules as zoom_layout(), but
// the glyph cell is `pixels_per_meter * micros_per_cell` clamped to the atlas
// resolution instead of a fixed per-level size. Used by the mouse wheel path.
ZoomViewport zoom_layout_continuous(ViewZoomLevel level, int world_macro_w, int world_macro_h,
                                    int screen_w, int screen_h, float max_cell_px,
                                    float pixels_per_meter) noexcept;

// Clamp/align an origin so the window stays inside the world and on the lattice.
void place_view_origin(ZoomViewport& view, int world_macro_w, int world_macro_h) noexcept;

// World point (micro cells, continuous) under a screen pixel.
double world_micro_x_at(const ZoomViewport& view, float screen_px) noexcept;
double world_micro_y_at(const ZoomViewport& view, float screen_px) noexcept;

// A level laid out for the screen and centred on a world point (used for the
// initial camera and for Tab-jumping between settlements).
ZoomViewport viewport_at_point(ViewZoomLevel level, int world_macro_w, int world_macro_h,
                               int screen_w, int screen_h, float max_cell_px,
                               int focus_micro_x, int focus_micro_y) noexcept;

// Cursor-anchored level transition: returns `target` re-origined so the world
// point that sits under (screen_x, screen_y) in `from` is still under that
// pixel. Pure function - this is the contract tests/view_test.cpp pins down.
ZoomViewport anchor_to(ZoomViewport target, const ZoomViewport& from,
                       float screen_x, float screen_y,
                       int world_macro_w, int world_macro_h) noexcept;

// Pan by whole glyph cells, clamped like anchor_to.
ZoomViewport pan_viewport(ZoomViewport view, int dx_cells, int dy_cells,
                          int world_macro_w, int world_macro_h) noexcept;

// Screen pixel -> world cell under the cursor. False when the pixel is outside
// the world or outside the window. At OVERVIEW/REGION a glyph covers 100 metres,
// so the reported micro coordinate is the metre at the centre of that cell; at
// LOCAL the glyph is one metre and both coordinates describe the same cell.
bool hover_cell(const ZoomViewport& view, float screen_x, float screen_y,
                int world_macro_w, int world_macro_h,
                int& macro_x, int& macro_y, int& micro_x, int& micro_y) noexcept;

// ---------------------------------------------------------------------------
// Footer HUD
// ---------------------------------------------------------------------------
// Exact, stable format (tests/view_test.cpp asserts it):
//   "LEVEL: LOCAL  macro(12,7)  micro(125,75)  zoom: 3/3"
// OVERVIEW suppresses the micro coordinates ("LEVEL: OVERVIEW  macro(12,7)  zoom: 1/3").
inline constexpr std::string_view footer_hud_prefix = "LEVEL: ";
std::string footer_hud(ViewZoomLevel level, int macro_x, int macro_y, int micro_x, int micro_y);
// Allocation-free variant for the hot loop: writes into a caller-owned string
// (reserved once), so a steady-state frame performs no heap allocation.
void footer_hud_into(std::string& out, ViewZoomLevel level,
                     int macro_x, int macro_y, int micro_x, int micro_y);

// ---------------------------------------------------------------------------
// Glyph atlas
// ---------------------------------------------------------------------------
// Pre-rendered monospace atlas: 16x16 cells of `cell_px` pixels, slots 0..127 =
// printable ASCII (slot == code point), 128.. = the roguelike extras, 255 = a
// solid white cell used for background quads. Built once from the embedded font
// and reused for every frame; the renderer only copies texture rectangles.
class GlyphAtlas {
public:
    static constexpr int slot_count = 256;
    static constexpr int solid_slot = 255;
    static constexpr int columns = 16;

    // Requires a live graphics context (it rasterises through a scratch
    // sf::RenderTexture), so it must run after the window exists. Fails with a
    // diagnostic instead of silently rendering nothing.
    bool build(const sf::Font& font, unsigned cell_px, std::string& diagnostic);
    bool ready() const noexcept { return ready_; }
    unsigned cell_px() const noexcept { return cell_px_; }
    const sf::Texture& texture() const noexcept { return texture_; }
    const sf::IntRect& slot_rect(int slot) const noexcept;
    const sf::IntRect& solid_rect() const noexcept { return rects_[solid_slot]; }
    // Atlas slot for a code point, or -1 when the atlas has no such glyph.
    static int slot_for(char32_t glyph) noexcept;

private:
    sf::Texture texture_;
    std::array<sf::IntRect, slot_count> rects_{};
    unsigned cell_px_{};
    bool ready_{false};
};

// ---------------------------------------------------------------------------
// Frame building / drawing
// ---------------------------------------------------------------------------
// One visible glyph cell after overlay resolution (terrain, roads, event marks,
// settlement footprint, agents). Higher `priority` wins, matching the overlay
// order the ASCII renderer uses.
struct FrameCell {
    char32_t glyph{};
    sf::Color fg{};
    sf::Color bg{};
    uint8_t priority{};
    bool bg_enabled{};
    bool pip{}; // REGION construction marker (blocks exist in this macro cell)
};

// Owns the vertex array and the scratch cell grid. ensure() may grow them (a
// level step or a window resize); build() only grows the cell grid as a safety
// net for a caller that skipped ensure(), so call ensure(view, atlas) first. A
// caller that does gets a steady-state build() that performs no heap allocation
// at all (checked in tests/view_test.cpp with a counting global operator new),
// and an undersized optional scratch buffer makes build() skip the district
// overlay rather than allocate, so a missing ensure() shows up as a missing
// overlay layer, never as a crash.
class ViewFrame {
public:
    void ensure(const ZoomViewport& view, const GlyphAtlas& atlas);
    void build(const World& world, const ZoomViewport& view, const GlyphAtlas& atlas,
               float cursor_px_x, float cursor_px_y, bool cursor_visible);
    void draw(sf::RenderTarget& target, const GlyphAtlas& atlas) const;
    const sf::VertexArray& vertices() const noexcept { return quads_; }
    const std::vector<FrameCell>& cells() const noexcept { return cells_; }
    std::size_t drawn_cells() const noexcept { return drawn_cells_; }
    // LOCAL draws agents as direct glyph quads at their continuous world
    // position instead of stamping one glyph per cell; this is their count.
    std::size_t drawn_agents() const noexcept { return drawn_agents_; }

private:
    sf::VertexArray quads_{sf::PrimitiveType::Triangles};
    std::vector<FrameCell> cells_;
    std::vector<char> macro_symbols_; // LOCAL: footprint/street symbol per visible macro cell
    std::size_t drawn_cells_{};
    std::size_t drawn_agents_{};
};

// Loads the font: the repository's embedded font first, a system monospace font
// only as a last resort. Writes a diagnostic on failure (never silent).
bool load_view_font(sf::Font& font, std::string& diagnostic);

void run_view(World& world);
}
