# AGENTS.md — simplat

## Build & Test
- Build: `cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j`
- Test: `ctest --test-dir build --output-on-failure`
- Do NOT inspect or diff anything inside `build/` or `.git/`.

## Hard Rules
- Language: C++20, zero third-party deps beyond SFML (for GUI) and standard library.
- Determinism: identical seed + config + mod order must produce byte-identical `state_hash` and logs.
- Performance: ZERO heap allocations inside `tick()` (no `push_back`, `new`, `malloc`, dynamic maps/sets). Preallocate flat SoA vectors at init.
- Keep commits/edits batched: inspect in 1 pass, edit files in batches, verify with `cmake --build` + `ctest`.
