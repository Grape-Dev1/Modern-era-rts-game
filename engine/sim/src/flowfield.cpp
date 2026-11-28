#include "rts/sim/flowfield.hpp"

#include <queue>
#include <utility>

namespace rts::sim {

namespace {
constexpr Fixed kDiag = Fixed::fromRaw(46341);  // 1/sqrt(2) in Q16
}

// Order matters: it is the tie-break when two neighbours are equally close.
const CellCoord FlowField::kOffsets[8] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 1}, {-1, 1}, {-1, -1}, {1, -1}};
const FVec2 FlowField::kDirections[8] = {
    {1_fx, 0_fx}, {0_fx, 1_fx}, {-1_fx, 0_fx}, {0_fx, -1_fx},
    {kDiag, kDiag}, {-kDiag, kDiag}, {-kDiag, -kDiag}, {kDiag, -kDiag},
};

FlowField::FlowField(const Map& map, MoveLayer layer, CellCoord goal)
    : width_(map.width()), height_(map.height()), layer_(layer), goal_(goal) {
    const auto cells = static_cast<std::size_t>(width_ * height_);
    distance_.assign(cells, kUnreachable);
    direction_.assign(cells, kNoDirection);
    if (!map.passable(layer, goal)) return;

    // Dijkstra from the goal. Entries are (distance, cell index); std::greater gives a
    // total order, so the expansion order is identical on every platform.
    using Item = std::pair<std::uint32_t, std::int32_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
    distance_[static_cast<std::size_t>(map.index(goal))] = 0;
    open.push({0u, map.index(goal)});

    while (!open.empty()) {
        auto [d, idx] = open.top();
        open.pop();
        if (d != distance_[static_cast<std::size_t>(idx)]) continue;
        CellCoord c{idx % width_, idx / width_};
        for (int i = 0; i < 8; ++i) {
            CellCoord n{c.x + kOffsets[i].x, c.y + kOffsets[i].y};
            if (!map.inBounds(n)) continue;
            std::uint8_t cost = map.cost(layer, n);
            if (cost == Map::kBlocked) continue;
            if (i >= 4) {
                // No cutting corners past blocked cells on a diagonal step.
                if (!map.passable(layer, CellCoord{c.x + kOffsets[i].x, c.y}) ||
                    !map.passable(layer, CellCoord{c.x, c.y + kOffsets[i].y}))
                    continue;
            }
            std::uint32_t step = i < 4 ? cost : (static_cast<std::uint32_t>(cost) * 141u + 50u) / 100u;
            std::uint32_t nd = d + step;
            auto ni = static_cast<std::size_t>(map.index(n));
            if (nd < distance_[ni]) {
                distance_[ni] = nd;
                open.push({nd, map.index(n)});
            }
        }
    }

    // Each reachable cell points at its lowest-distance neighbour.
    for (std::int32_t y = 0; y < height_; ++y) {
        for (std::int32_t x = 0; x < width_; ++x) {
            auto ci = static_cast<std::size_t>(y * width_ + x);
            if (distance_[ci] == kUnreachable) continue;
            if (x == goal.x && y == goal.y) {
                direction_[ci] = kAtGoal;
                continue;
            }
            std::uint32_t best = distance_[ci];
            std::int8_t bestDir = kNoDirection;
            for (int i = 0; i < 8; ++i) {
                CellCoord n{x + kOffsets[i].x, y + kOffsets[i].y};
                if (!map.inBounds(n)) continue;
                if (i >= 4 && (!map.passable(layer, CellCoord{x + kOffsets[i].x, y}) ||
                               !map.passable(layer, CellCoord{x, y + kOffsets[i].y})))
                    continue;
                std::uint32_t nd = distance_[static_cast<std::size_t>(map.index(n))];
                if (nd < best) {
                    best = nd;
                    bestDir = static_cast<std::int8_t>(i);
                }
            }
            direction_[ci] = bestDir;
        }
    }
}

std::uint32_t FlowField::distance(CellCoord c) const {
    if (c.x < 0 || c.y < 0 || c.x >= width_ || c.y >= height_) return kUnreachable;
    return distance_[static_cast<std::size_t>(c.y * width_ + c.x)];
}

std::int8_t FlowField::directionIndex(CellCoord c) const {
    if (c.x < 0 || c.y < 0 || c.x >= width_ || c.y >= height_) return kNoDirection;
    return direction_[static_cast<std::size_t>(c.y * width_ + c.x)];
}

FVec2 FlowField::direction(CellCoord c) const {
    std::int8_t d = directionIndex(c);
    if (d < 0 || d >= 8) return {};
    return kDirections[d];
}

CellCoord nearestPassable(const Map& map, MoveLayer layer, CellCoord c, std::int32_t maxRadius) {
    if (map.passable(layer, c)) return c;
    for (std::int32_t r = 1; r <= maxRadius; ++r) {
        // Walk the square ring at distance r in a fixed order; keep the closest by squared distance.
        bool found = false;
        CellCoord best{};
        std::int32_t bestD = 0;
        for (std::int32_t dy = -r; dy <= r; ++dy) {
            for (std::int32_t dx = -r; dx <= r; ++dx) {
                if (dx != -r && dx != r && dy != -r && dy != r) continue;
                CellCoord n{c.x + dx, c.y + dy};
                if (!map.passable(layer, n)) continue;
                std::int32_t d = dx * dx + dy * dy;
                if (!found || d < bestD) {
                    found = true;
                    best = n;
                    bestD = d;
                }
            }
        }
        if (found) return best;
    }
    return c;
}

FlowFieldCache::Key FlowFieldCache::makeKey(MoveLayer layer, CellCoord goal) {
    return (static_cast<std::uint64_t>(layer) << 48) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(goal.y) & 0xFFFFFFu) << 24) |
           (static_cast<std::uint64_t>(static_cast<std::uint32_t>(goal.x) & 0xFFFFFFu));
}

std::shared_ptr<const FlowField> FlowFieldCache::get(const Map& map, MoveLayer layer, CellCoord goal) {
    Key key = makeKey(layer, goal);
    if (auto it = entries_.find(key); it != entries_.end()) {
        lru_.splice(lru_.begin(), lru_, it->second.lruIt);
        return it->second.field;
    }
    auto field = std::make_shared<const FlowField>(map, layer, goal);
    lru_.push_front(key);
    entries_.emplace(key, Entry{field, lru_.begin()});
    while (entries_.size() > capacity_) {
        entries_.erase(lru_.back());
        lru_.pop_back();
    }
    return field;
}

void FlowFieldCache::clear() {
    entries_.clear();
    lru_.clear();
}

}  // namespace rts::sim
