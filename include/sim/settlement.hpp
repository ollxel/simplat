#pragma once
#include "sim/engine.hpp"
#include <cstddef>
#include <cstdint>

namespace sim {
// A single glyph in a settlement's deterministic, tier-dependent footprint.
// Offsets are relative to Location::settlement_x / settlement_y.
struct SettlementCell { int16_t dx{}, dy{}; char glyph{}; };

// Upper bound on the cells settlement_layout() can emit for any tier: a tier-3
// city emits 184 cells (75 wall + 1 gate + 83 street + 1 hall + 24 houses). Callers that
// pass a smaller capacity get a silently truncated footprint; the ASCII macro
// map deliberately keeps its historical 128-cell buffer because its byte output
// is a frozen contract (see tests/grid_test.cpp golden fingerprints), while the
// SFML renderer sizes its buffer from this constant.
inline constexpr size_t settlement_max_cells = 256;

// A road segment between two settlement hearth tiles, in world tile coordinates.
struct RoadSegment { int16_t x1{}, y1{}, x2{}, y2{}; };

// Fill `cells` with the readable layout for a settlement. Only land tiles are
// emitted (rivers, fords and mountains are skipped). Returns the cell count.
// The caller supplies the storage so the hot render loop performs no allocation.
size_t settlement_layout(const World& world, Id location, SettlementCell* cells, size_t capacity);

// Fill `out` with deterministic nearest-neighbor road segments connecting
// settlements. Returns the segment count. Uses no heap allocation (fixed
// stack storage); results depend only on world state so they are reproducible.
size_t settlement_roads(const World& world, RoadSegment* out, size_t capacity);
}
