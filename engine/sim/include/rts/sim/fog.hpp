#pragma once

// Fog of war: a per-team grid at map-cell resolution.
// Unexplored -> Explored (seen before) -> Visible (seen right now).

#include <cstdint>
#include <vector>

#include "rts/sim/map.hpp"

namespace rts::sim {

enum class Visibility : std::uint8_t { Unexplored = 0, Explored = 1, Visible = 2 };

class FogOfWar {
public:
    FogOfWar(std::int32_t width, std::int32_t height, std::uint32_t teams);

    void beginTick();  // turns Visible into Explored for every team
    void reveal(std::uint8_t team, CellCoord center, std::int32_t radiusCells);

    Visibility at(std::uint8_t team, CellCoord c) const;
    bool visible(std::uint8_t team, CellCoord c) const { return at(team, c) == Visibility::Visible; }
    const std::vector<std::uint8_t>& grid(std::uint8_t team) const { return grids_[team]; }
    std::int32_t width() const { return width_; }
    std::int32_t height() const { return height_; }

private:
    std::int32_t width_;
    std::int32_t height_;
    std::vector<std::vector<std::uint8_t>> grids_;
};

}  // namespace rts::sim
