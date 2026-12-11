#pragma once
// Hierarchical world grid: every macro cell (10 m) contains a 10x10 block of
// micro cells (1 m each). Storage is one flat, contiguous vector of MacroCell;
// a macro cell owns its 100 micros inline so the whole micro field is a single
// allocation and a sequential scan. MicroCell is a 2-byte trivially-copyable
// POD so the renderer and tests can walk it without touching the heap.
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace sim {

// Physical scale of one grid step. Macro state (terrain, agents) stays on the
// 10 m lattice; micro state is the 1 m sub-lattice beneath it.
inline constexpr uint32_t macro_cell_cm = 1000; // 10 m
inline constexpr uint32_t micro_cell_cm = 100;  // 1 m

inline constexpr uint16_t micro_per_macro_axis = 10;
inline constexpr uint16_t micro_per_macro_area = micro_per_macro_axis * micro_per_macro_axis; // 100

// Upper bound on dense micro cells (2 bytes each, so 256 MiB at this limit).
// A world above the bound fails initialization with an actionable diagnostic
// instead of silently truncating the micro layer.
inline constexpr uint64_t max_micro_cells = 134217728; // 128 Mi micros

enum class MicroTerrain : uint8_t { Meadow = 0, Grass, Shrub, Dirt, Rock, Water, Sand, Ore, Herbs, Count };
inline constexpr uint8_t micro_terrain_count = uint8_t(MicroTerrain::Count);

// 8 bytes: fine elevation, packed material/moisture, terrain surface height, and
// a bounded fixed-capacity block stack. No per-cell heap: a placed block is an
// integer slot write. 8 bytes keeps 8 cells per cache line.
inline constexpr uint8_t micro_block_capacity = 4;

struct MicroCell {
    uint8_t elevation{}; // 0..255 fine elevation
    uint8_t detail{};    // low nibble: MicroTerrain; high nibble: moisture bucket 0..15
    uint8_t base_height{}; // terrain surface height in block levels, 0..15
    uint8_t block_count{}; // number of placed blocks, 0..micro_block_capacity
    std::array<uint8_t, micro_block_capacity> blocks{}; // block type ids, 0 = empty
};
static_assert(sizeof(MicroCell) == 8, "MicroCell must stay an 8-byte POD");
static_assert(std::is_trivially_copyable_v<MicroCell>, "MicroCell must be trivially copyable");
static_assert(std::is_standard_layout_v<MicroCell>, "MicroCell must be standard layout");

// Surface the agent stands on or a new block rests on: terrain plus stack.
constexpr uint8_t micro_surface_height(const MicroCell& cell) noexcept {
    return uint8_t(cell.base_height + cell.block_count);
}
constexpr bool micro_stack_full(const MicroCell& cell) noexcept { return cell.block_count >= micro_block_capacity; }
constexpr uint8_t micro_top_block(const MicroCell& cell) noexcept {
    return cell.block_count ? cell.blocks[size_t(cell.block_count) - 1] : 0;
}


constexpr MicroTerrain micro_terrain(const MicroCell& cell) noexcept { return MicroTerrain(cell.detail & 0x0Fu); }
constexpr uint8_t micro_moisture(const MicroCell& cell) noexcept { return uint8_t(cell.detail >> 4); }
constexpr void set_micro_terrain(MicroCell& cell, MicroTerrain terrain) noexcept {
    cell.detail = uint8_t((cell.detail & 0xF0u) | (uint8_t(terrain) & 0x0Fu));
}
constexpr void set_micro_moisture(MicroCell& cell, uint8_t bucket) noexcept {
    cell.detail = uint8_t((cell.detail & 0x0Fu) | ((bucket & 0x0Fu) << 4));
}
constexpr char micro_terrain_glyph(MicroTerrain terrain) noexcept {
    switch (terrain) {
        case MicroTerrain::Meadow: return '.';
        case MicroTerrain::Grass: return ',';
        case MicroTerrain::Shrub: return 'T';
        case MicroTerrain::Dirt: return ':';
        case MicroTerrain::Rock: return '^';
        case MicroTerrain::Water: return '~';
        case MicroTerrain::Sand: return '=';
        case MicroTerrain::Ore: return '*';
        case MicroTerrain::Herbs: return ';';
        default: return '?';
    }
}

// One macro cell and the 10x10 micro cells it owns. Micros are row-major with a
// stride of micro_per_macro_axis, so a row is a 20-byte contiguous run.
struct MacroCell {
    std::array<MicroCell, micro_per_macro_area> micros{};
    uint8_t mean_elevation{};
    uint8_t mean_moisture{};
};
static_assert(std::is_trivially_copyable_v<MacroCell>, "MacroCell must be trivially copyable");

// Flat storage with index helpers. All indices are preconditions of the
// accessors; tests cover the round-trip. resize() is the only allocating path.
class WorldGrid {
public:
    bool empty() const noexcept { return macros_.empty(); }
    size_t macro_count() const noexcept { return macros_.size(); }
    size_t micro_count() const noexcept { return macros_.size() * micro_per_macro_area; }
    uint16_t width() const noexcept { return width_; }
    uint16_t height() const noexcept { return height_; }

    // Clears all micro state and allocates macro_width*macro_height macro cells.
    // Throws std::invalid_argument (with the sizes) when the dense micro layer
    // would exceed max_micro_cells.
    void resize(uint16_t macro_width, uint16_t macro_height) {
        const uint64_t total_macros = uint64_t(macro_width) * uint64_t(macro_height);
        if (total_macros * micro_per_macro_area > max_micro_cells) {
            throw std::invalid_argument("micro grid too large: " + std::to_string(macro_width) + "x" +
                                        std::to_string(macro_height) + " macro cells need " +
                                        std::to_string(total_macros * micro_per_macro_area) +
                                        " micro cells, limit is " + std::to_string(max_micro_cells));
        }
        width_ = macro_width;
        height_ = macro_height;
        macros_.clear();
        macros_.resize(size_t(total_macros));
    }
    void clear() noexcept {
        macros_.clear();
        width_ = 0;
        height_ = 0;
    }

    MacroCell& macro_at(uint32_t macro_index) noexcept {
        assert(size_t(macro_index) < macros_.size());
        return macros_[macro_index];
    }
    const MacroCell& macro_at(uint32_t macro_index) const noexcept {
        assert(size_t(macro_index) < macros_.size());
        return macros_[macro_index];
    }
    MacroCell& macro_at(uint16_t macro_x, uint16_t macro_y) noexcept {
        assert(macro_x < width_ && macro_y < height_);
        return macros_[size_t(macro_y) * width_ + macro_x];
    }
    const MacroCell& macro_at(uint16_t macro_x, uint16_t macro_y) const noexcept {
        assert(macro_x < width_ && macro_y < height_);
        return macros_[size_t(macro_y) * width_ + macro_x];
    }

    // Micro access by (macro index, 0..9, 0..9) or by one global micro index in
    // [0, micro_count()). The global index is macro_index*100 + y*10 + x.
    MicroCell& micro_at(uint32_t macro_index, uint16_t micro_x, uint16_t micro_y) noexcept {
        assert(size_t(macro_index) < macros_.size() && micro_x < micro_per_macro_axis && micro_y < micro_per_macro_axis);
        return macros_[macro_index].micros[size_t(micro_y) * micro_per_macro_axis + micro_x];
    }
    const MicroCell& micro_at(uint32_t macro_index, uint16_t micro_x, uint16_t micro_y) const noexcept {
        assert(size_t(macro_index) < macros_.size() && micro_x < micro_per_macro_axis && micro_y < micro_per_macro_axis);
        return macros_[macro_index].micros[size_t(micro_y) * micro_per_macro_axis + micro_x];
    }
    MicroCell& micro_at(uint32_t global_micro_index) noexcept {
        assert(size_t(global_micro_index) < micro_count());
        return macros_[global_micro_index / micro_per_macro_area]
            .micros[global_micro_index % micro_per_macro_area];
    }
    const MicroCell& micro_at(uint32_t global_micro_index) const noexcept {
        assert(size_t(global_micro_index) < micro_count());
        return macros_[global_micro_index / micro_per_macro_area]
            .micros[global_micro_index % micro_per_macro_area];
    }

    static constexpr uint32_t macro_index(uint16_t macro_x, uint16_t macro_y, uint16_t macro_width) noexcept {
        return uint32_t(macro_y) * macro_width + macro_x;
    }
    static constexpr uint32_t micro_index(uint16_t macro_x, uint16_t macro_y, uint8_t micro_x, uint8_t micro_y,
                                          uint16_t macro_width) noexcept {
        return macro_index(macro_x, macro_y, macro_width) * micro_per_macro_area +
               uint32_t(micro_y) * micro_per_macro_axis + micro_x;
    }

private:
    std::vector<MacroCell> macros_;
    uint16_t width_{};
    uint16_t height_{};
};

} // namespace sim
