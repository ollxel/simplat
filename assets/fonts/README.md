# Vendored viewer font

`DejaVuSansMono.ttf` is the monospace font the SFML viewer rasterises into its
pre-rendered glyph atlas (and draws the footer HUD with). It is shipped in the
repository and embedded into the `simcore` static library at build time by
`cmake/embed_font.cmake`, so:

- the viewer never depends on a system font being installed, and
- the runtime never resolves a path relative to the working directory.

`include/sim/embedded_font.hpp` exposes the bytes; `src/view.cpp`
(`load_view_font`) loads them with `sf::Font::openFromMemory` and only falls back
to a system font (with a printed diagnostic) if that fails.

Provenance: the upstream DejaVu Sans Mono release, unmodified, same bytes as the
copy distributed with matplotlib's `mpl-data/fonts/ttf` directory
(sha256 `602ec86b8948cfcd956482fe64f94c36c867770149ef2f791d4613f443bcecb3`,
340240 bytes).

License: Bitstream Vera Fonts Copyright (c) 2003 Bitstream, Inc.; DejaVu changes
are in the public domain; glyphs imported from the Arev fonts are (c) Tavmjong
Bah. Redistribution is permitted provided the copyright and license notice is
included, which is why `LICENSE_DejaVuSansMono.txt` sits next to the font. The
font is redistributed unmodified and is not renamed, as the license requires.

Glyph coverage used by the viewer: the 95 printable ASCII characters plus
U+25C6 (◆), U+25C7 (◇), U+2588 (█), U+00B7 (·), U+2591 (░), U+2592 (▒),
U+2593 (▓) and U+2022 (•). `simplat_view_test` asserts that the atlas builds with
no missing glyph, so a swapped font that lacks one of these fails the test
instead of silently drawing blanks.
