#pragma once
#include "sim/engine.hpp"
#include "sim/world_grid.hpp"
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string_view>
namespace sim {
// Renderer zoom contract. Macro is the historical 10 m tile field and must stay
// byte-identical; Micro expands one macro cell into its 10x10 one-metre cells.
// This enum is the CLI's contract and is deliberately untouched by the F3 SFML
// redesign: the window has its own three-level ViewZoomLevel (sim/view.hpp).
enum class ZoomLevel : uint8_t { Macro, Micro };

// ---------------------------------------------------------------------------
// Shared cell palette (F3)
// ---------------------------------------------------------------------------
// The CLI ASCII renderer and the SFML glyph atlas both take the *glyph* from
// macro_glyph()/micro_glyph(), so a given world state can never be drawn with
// one symbol in the map and a different one in the window. GlyphColor is an
// abstract palette slot: the ASCII renderer maps it to an ANSI SGR sequence,
// the SFML renderer to an RGB triple (this header stays SFML-free).
enum class GlyphColor : uint8_t {
    Ground,   // plains '.'      dim olive / bright-black
    Stone,    // mountain '^'    grey / white
    Water,    // river, ford     blue
    Resource, // ore vein '*'    yellow
    Forest,   // forest 'T'      green
    Road,     // street, path    dim grey
    Wall,     // palisade '#'    bright white-on-black
    Agent,    // agent '@'       bright white
    Hearth,   // camp hearth 'o' bright yellow
    Hall,     // great hall 'O'  bright magenta
    Dwelling, // dwelling 'h'    magenta
    Herbs,    // herb grove ';'  bright green
    Count
};
inline constexpr size_t glyph_color_count = size_t(GlyphColor::Count);

// One cell as the renderers see it: the glyph plus the palette slot of its
// foreground. Backgrounds are a level/feature decision and live in the renderer.
struct GlyphSpec {
    char glyph{};
    GlyphColor fg{GlyphColor::Ground};
};

// Terrain kind -> glyph + palette slot. Reproduces the historical
// terrain_glyph() choices exactly; the macro ASCII map is a frozen contract.
GlyphSpec macro_glyph(TerrainKind kind) noexcept;

// One 1 m micro cell -> glyph + palette slot. Reproduces the ASCII micro map:
// a placed block shows its stack count digit, otherwise the terrain glyph.
GlyphSpec micro_glyph(const MicroCell& cell) noexcept;

// Palette slot of an already-chosen drawn glyph (terrain, road ':', agent '@',
// or any settlement footprint symbol). Single source for both renderers'
// colours; the ASCII renderer keeps emitting the same SGR sequences it did
// before F3 (see tests/grid_test.cpp golden fingerprints).
GlyphColor glyph_color(char glyph) noexcept;

// ANSI SGR sequence for a palette slot, or "" for "default colour". Used by the
// CLI renderer; documented here so the palette is spelled out in one place.
std::string_view glyph_color_ansi(GlyphColor color) noexcept;

// Settlement footprint symbol at macro scale ('#' wall, 'O'/'o' hearth/hall,
// 'h'/'H' dwelling, ':' street, '+' gate) -> the symbol that reads on a 1 m
// lattice at LOCAL zoom: walls become blocks U+2588, dwellings 'D' and streets
// '·'. Returns a Unicode code point because the block/dot glyphs sit outside
// ASCII; the SFML atlas has a slot for each of them.
char32_t settlement_micro_glyph(char layout_glyph) noexcept;

// The single marker glyph a settlement is reduced to at OVERVIEW zoom, where a
// settlement cannot show its footprint: U+25C6 for a city (tier >= 3) and
// U+25C7 for a camp or village.
char32_t settlement_marker_glyph(uint8_t settlement_tier) noexcept;

void render_map(const World&, std::ostream&);
void render_map(const World&, std::ostream&, ZoomLevel);
void render_status(const World&, std::ostream&);
void render_chronicle(const World&, std::ostream&, size_t limit = 20, std::string_view filter = {});
void render_story(const World&, std::ostream&, size_t limit = 20);
void inspect_agent(const World&, Id, std::ostream&);
void render_factions(const World&, std::ostream&);
}
