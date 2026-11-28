#include "rts/sim/fog.hpp"

#include <algorithm>

namespace rts::sim {

FogOfWar::FogOfWar(std::int32_t width, std::int32_t height, std::uint32_t teams)
    : width_(width), height_(height), grids_(teams, std::vector<std::uint8_t>(static_cast<std::size_t>(width * height), 0)) {}

void FogOfWar::beginTick() {
    for (auto& g : grids_)
        for (auto& v : g)
            if (v == static_cast<std::uint8_t>(Visibility::Visible)) v = static_cast<std::uint8_t>(Visibility::Explored);
}

void FogOfWar::reveal(std::uint8_t team, CellCoord center, std::int32_t r) {
    if (team >= grids_.size()) return;
    auto& g = grids_[team];
    const std::int32_t r2 = r * r;
    const std::int32_t y0 = std::max(0, center.y - r), y1 = std::min(height_ - 1, center.y + r);
    for (std::int32_t y = y0; y <= y1; ++y) {
        std::int32_t dy = y - center.y;
        // Half-width of the circle on this row.
        std::int32_t span = 0;
        while ((span + 1) * (span + 1) + dy * dy <= r2) ++span;
        std::int32_t x0 = std::max(0, center.x - span), x1 = std::min(width_ - 1, center.x + span);
        for (std::int32_t x = x0; x <= x1; ++x) g[static_cast<std::size_t>(y * width_ + x)] = static_cast<std::uint8_t>(Visibility::Visible);
    }
}

Visibility FogOfWar::at(std::uint8_t team, CellCoord c) const {
    if (team >= grids_.size() || c.x < 0 || c.y < 0 || c.x >= width_ || c.y >= height_) return Visibility::Unexplored;
    return static_cast<Visibility>(grids_[team][static_cast<std::size_t>(c.y * width_ + c.x)]);
}

}  // namespace rts::sim
