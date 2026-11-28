#pragma once

// Flow fields: one Dijkstra pass from a goal cell gives every cell on the map a
// direction toward the goal, so any number of units heading to the same place
// share a single path computation.

#include <cstdint>
#include <list>
#include <memory>
#include <unordered_map>
#include <vector>

#include "rts/core/fixed.hpp"
#include "rts/sim/map.hpp"

namespace rts::sim {

class FlowField {
public:
    static constexpr std::uint32_t kUnreachable = 0xFFFFFFFFu;
    static constexpr std::int8_t kNoDirection = -1;
    static constexpr std::int8_t kAtGoal = 8;

    FlowField(const Map& map, MoveLayer layer, CellCoord goal);

    CellCoord goal() const { return goal_; }
    MoveLayer layer() const { return layer_; }

    // Accumulated path cost from a cell to the goal (10 per straight step on flat ground).
    std::uint32_t distance(CellCoord c) const;
    bool reachable(CellCoord c) const { return distance(c) != kUnreachable; }

    // Unit direction to move from this cell, or zero at the goal / when unreachable.
    FVec2 direction(CellCoord c) const;
    std::int8_t directionIndex(CellCoord c) const;

    // The 8 neighbour offsets and their unit vectors, in a fixed order.
    static const CellCoord kOffsets[8];
    static const FVec2 kDirections[8];

private:
    std::int32_t width_ = 0;
    std::int32_t height_ = 0;
    MoveLayer layer_;
    CellCoord goal_;
    std::vector<std::uint32_t> distance_;
    std::vector<std::int8_t> direction_;
};

// Finds the passable cell nearest to `c` (searching outward ring by ring), or `c` itself.
CellCoord nearestPassable(const Map& map, MoveLayer layer, CellCoord c, std::int32_t maxRadius = 32);

// Small LRU cache so repeated orders to the same place reuse their field.
// The cache only affects speed: a field is always computed the same way.
class FlowFieldCache {
public:
    explicit FlowFieldCache(std::size_t capacity = 64) : capacity_(capacity) {}

    std::shared_ptr<const FlowField> get(const Map& map, MoveLayer layer, CellCoord goal);
    std::size_t size() const { return entries_.size(); }
    void clear();

private:
    using Key = std::uint64_t;
    static Key makeKey(MoveLayer layer, CellCoord goal);

    std::size_t capacity_;
    std::list<Key> lru_;  // front = most recent
    struct Entry {
        std::shared_ptr<const FlowField> field;
        std::list<Key>::iterator lruIt;
    };
    std::unordered_map<Key, Entry> entries_;
};

}  // namespace rts::sim
