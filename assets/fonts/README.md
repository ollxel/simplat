# DejaVu Sans Mono asset

This directory retains the unmodified DejaVu Sans Mono font and its license
notice as a vendored asset. The current application uses a POSIX ANSI terminal
viewport and does not load or embed this font; the asset is not part of the
current CMake build or runtime dependency set.

The font is retained for possible future use by a graphical renderer. Do not
remove or redistribute it without keeping `LICENSE_DejaVuSansMono.txt`.

Provenance: the upstream DejaVu Sans Mono release, unmodified, same bytes as the
copy distributed with matplotlib's `mpl-data/fonts/ttf` directory
(sha256 `602ec86b8948cfcd956482fe64f94c36c867770149ef2f791d4613f443bcecb3`,
340240 bytes).
