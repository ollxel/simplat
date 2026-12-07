#include "sim/settlement.hpp"

namespace sim {
namespace {
struct Emitter {
    const World& world;
    SettlementCell* cells;
    size_t capacity;
    size_t count{};
    int origin_x{}, origin_y{};
    int center_x{}, center_y{};

    void emit(int dx, int dy, char glyph) {
        if (count >= capacity) return;
        const int x = center_x + dx, y = center_y + dy;
        if (x < 0 || y < 0 || x >= int(world.width) || y >= int(world.height)) return;
        const TerrainKind ground = world.terrain_at(uint16_t(x), uint16_t(y));
        if (ground == TerrainKind::River || ground == TerrainKind::Ford || ground == TerrainKind::Mountain) return;
        cells[count++] = {int16_t(x - origin_x), int16_t(y - origin_y), glyph};
    }
};

// Bresenham line walker: calls `put(x, y)` for every tile on the segment.
// Deterministic and allocation-free.
template <class Put>
void walk_line(int x0, int y0, int x1, int y1, Put&& put) {
    int dx = std::abs(x1 - x0), dy = std::abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;
    for (;;) {
        put(x0, y0);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}
}  // namespace

size_t settlement_layout(const World& world, Id location, SettlementCell* cells, size_t capacity) {
    if (!cells || !capacity || location >= world.locations.size()) return 0;
    const Location& place = world.locations[location];
    const uint8_t tier = place.settlement_level;
    if (!tier) return 0;

    const int origin_x = int(place.settlement_x), origin_y = int(place.settlement_y);
    auto habitable = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= int(world.width) || y >= int(world.height)) return false;
        const TerrainKind ground = world.terrain_at(uint16_t(x), uint16_t(y));
        return ground != TerrainKind::River && ground != TerrainKind::Ford && ground != TerrainKind::Mountain;
    };

    // Legacy snapshots (or explicit world edits) may place a hearth on water.
    // Shift the whole footprint to the nearest buildable tile so it can never
    // vanish completely. New settlements are already founded on dry ground.
    int center_x = origin_x, center_y = origin_y;
    if (!habitable(center_x, center_y)) {
        bool found = false;
        for (int radius = 1; radius <= 12 && !found; ++radius)
            for (int dy = -radius; dy <= radius && !found; ++dy)
                for (int dx = -radius; dx <= radius && !found; ++dx)
                    if (habitable(origin_x + dx, origin_y + dy)) {
                        center_x = origin_x + dx;
                        center_y = origin_y + dy;
                        found = true;
                    }
    }

    Emitter out{world, cells, capacity, 0, origin_x, origin_y, center_x, center_y};

    if (tier == 1) {
        // Camp: a central hearth, short paths, and six outlying dwellings.
        out.emit(0, 0, 'o');
        out.emit(-1, 0, ':');
        out.emit(1, 0, ':');
        out.emit(0, -1, ':');
        out.emit(0, 1, ':');
        out.emit(-2, 0, ':');
        out.emit(2, 0, ':');
        out.emit(0, -2, ':');
        out.emit(0, 2, ':');
        out.emit(-2, -2, 'h');
        out.emit(2, -2, 'h');
        out.emit(-2, 2, 'h');
        out.emit(2, 2, 'h');
        out.emit(-3, 0, 'h');
        out.emit(3, 0, 'h');
        out.emit(0, -3, 'h');
        out.emit(0, 3, 'h');
    } else if (tier == 2) {
        // Village: a great hall, full cross streets out to radius 4, and a ring
        // of houses around the center.
        out.emit(0, 0, 'O');
        for (int d = 1; d <= 4; ++d) {
            out.emit(-d, 0, ':');
            out.emit(d, 0, ':');
            out.emit(0, -d, ':');
            out.emit(0, d, ':');
        }
        constexpr int houses[][2] = {
            {-3, 0}, {3, 0}, {0, -3}, {0, 3},
            {-4, 0}, {4, 0}, {0, -4}, {0, 4},
            {-3, -3}, {3, -3}, {-3, 3}, {3, 3},
        };
        for (const auto& house : houses) out.emit(house[0], house[1], 'H');
    } else {
        // City: a palisade wall at radius 9 with a gate at the south, cross
        // streets, an inner ring street, a great hall, and dense housing.
        for (int d = -9; d <= 9; ++d) {
            out.emit(d, -9, '#');
            out.emit(-9, d, '#');
            out.emit(9, d, '#');
            if (d != 0) out.emit(d, 9, '#');
        }
        out.emit(0, 9, '+');  // south gate
        for (int d = 1; d <= 8; ++d) {
            out.emit(-d, 0, ':');
            out.emit(d, 0, ':');
            out.emit(0, -d, ':');
            out.emit(0, d, ':');
        }
        // inner ring street at radius 6
        for (int d = -6; d <= 6; ++d) {
            out.emit(d, -6, ':');
            out.emit(-6, d, ':');
            out.emit(6, d, ':');
            if (d != 0) out.emit(d, 6, ':');
        }
        out.emit(0, 0, 'O');  // great hall
        constexpr int houses[][2] = {
            {-2, -3}, {2, -3}, {-3, -2}, {3, -2},
            {-2, 3}, {2, 3}, {-3, 2}, {3, 2},
            {-4, -4}, {4, -4}, {-4, 4}, {4, 4},
            {-5, -3}, {5, -3}, {-5, 3}, {5, 3},
            {-3, -5}, {3, -5}, {-3, 5}, {3, 5},
            {-6, -2}, {6, -2}, {-6, 2}, {6, 2},
        };
        for (const auto& house : houses) out.emit(house[0], house[1], 'h');
    }
    return out.count;
}

size_t settlement_roads(const World& world, RoadSegment* out, size_t capacity) {
    // Gather settlement hearth tiles (stack storage, no heap).
    int16_t sx[128], sy[128];
    size_t n = 0;
    for (Id id = 0; id < world.locations.size() && n < 128; ++id)
        if (world.locations[id].settlement_level) {
            sx[n] = int16_t(world.locations[id].settlement_x);
            sy[n] = int16_t(world.locations[id].settlement_y);
            ++n;
        }
    if (n < 2 || !out) return 0;

    constexpr int16_t max_radius = 280;
    constexpr int32_t max_radius2 = int32_t(max_radius) * max_radius;
    constexpr uint8_t max_links = 4;

    size_t count = 0;
    // Track emitted pairs to avoid duplicate segments (i,j) and (j,i).
    uint64_t emitted[4] = {0, 0, 0, 0};  // up to 128 settlements -> 4x64 bits
    auto already = [&](size_t i, size_t j) -> bool {
        if (i > j) std::swap(i, j);
        // Simple pair hash: (i * 128 + j) bits spread across 4 words
        size_t idx = (i * 128 + j) / 64;
        size_t b = (i * 128 + j) % 64;
        if (idx >= 4) return false;
        return (emitted[idx] >> b) & 1ULL;
    };
    auto mark = [&](size_t i, size_t j) {
        if (i > j) std::swap(i, j);
        size_t idx = (i * 128 + j) / 64;
        size_t b = (i * 128 + j) % 64;
        if (idx < 4) emitted[idx] |= (1ULL << b);
    };

    for (size_t i = 0; i < n; ++i) {
        uint8_t used = 0;
        for (size_t round = 0; round < max_links && used < max_links; ++round) {
            size_t best = n;
            int32_t best_d = INT32_MAX;
            for (size_t j = 0; j < n; ++j) {
                if (j == i) continue;
                if (already(i, j)) continue;
                const int32_t dx = int32_t(sx[i]) - int32_t(sx[j]);
                const int32_t dy = int32_t(sy[i]) - int32_t(sy[j]);
                const int32_t dist2 = dx * dx + dy * dy;
                if (dist2 > max_radius2) continue;
                if (dist2 < best_d) { best_d = dist2; best = j; }
            }
            if (best == n) break;
            ++used;
            mark(i, best);
            if (count < capacity) {
                out[count].x1 = sx[i];
                out[count].y1 = sy[i];
                out[count].x2 = sx[best];
                out[count].y2 = sy[best];
                ++count;
            }
        }
    }
    return count;
}
}  // namespace sim
