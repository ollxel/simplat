#pragma once
// The viewer's monospace font, shipped in the repository (assets/fonts) and
// embedded into the binary at build time by cmake/embed_font.cmake. Embedding
// means the SFML viewer never depends on a system font being installed and
// never resolves a path relative to the working directory, which is what the
// F3 glyph-atlas contract requires.
//
// License: Bitstream Vera / Arev / DejaVu (permissive, redistribution allowed
// with the notice included). See assets/fonts/LICENSE_DejaVuSansMono.txt.
#include <cstddef>
#include <span>

namespace sim {

// Raw bytes of the embedded TrueType font. Empty only if the generated
// translation unit was not linked in.
std::span<const std::byte> embedded_font_data() noexcept;

// Repository-relative path of the embedded font, for diagnostics and the HUD.
const char* embedded_font_name() noexcept;

} // namespace sim
