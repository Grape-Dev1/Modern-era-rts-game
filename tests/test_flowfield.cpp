#include <doctest/doctest.h>

#include "rts/sim/flowfield.hpp"
#include "rts/sim/map.hpp"

using namespace rts;
using namespace rts::sim;

namespace {
MapDesc smallMap() {
    MapDesc d;
    d.width = 64;
    d.height = 64;
    d.seed = 3;
    return d;
}

CellCoord findPassable(const Map& map) {
    for (std::int32_t y = 0; y < map.height(); ++y)
        for (std::int32_t x = 0; x < map.width(); ++x)
            if (map.passable(MoveLayer::Land, CellCoord{x, y})) return {x, y};
    return {0, 0};
}
}  // namespace

TEST_CASE("map has land and is deterministic") {
    Map a(smallMap()), b(smallMap());
    int land = 0;
    for (std::int32_t y = 0; y < a.height(); ++y)
        for (std::int32_t x = 0; x < a.width(); ++x) {
            CHECK(a.cost(MoveLayer::Land, {x, y}) == b.cost(MoveLayer::Land, {x, y}));
            if (a.passable(MoveLayer::Land, CellCoord{x, y})) ++land;
        }
    CHECK(land > 64 * 64 / 4);
    CHECK(a.vertexHeights() == b.vertexHeights());
}

TEST_CASE("following a flow field reaches the goal") {
    Map map(smallMap());
    CellCoord goal = findPassable(map);
    FlowField field(map, MoveLayer::Land, goal);
    CHECK(field.distance(goal) == 0u);
    CHECK(field.directionIndex(goal) == FlowField::kAtGoal);

    int checked = 0;
    for (std::int32_t y = 0; y < map.height(); y += 5) {
        for (std::int32_t x = 0; x < map.width(); x += 5) {
            CellCoord c{x, y};
            if (!field.reachable(c)) continue;
            ++checked;
            // Walk the directions; distance must strictly fall every step until the goal.
            for (int steps = 0; steps < 64 * 64 && !(c == goal); ++steps) {
                std::int8_t d = field.directionIndex(c);
                REQUIRE(d >= 0);
                REQUIRE(d < 8);
                CellCoord next{c.x + FlowField::kOffsets[d].x, c.y + FlowField::kOffsets[d].y};
                REQUIRE(map.passable(MoveLayer::Land, next));
                REQUIRE(field.distance(next) < field.distance(c));
                c = next;
            }
            CHECK(c == goal);
        }
    }
    CHECK(checked > 10);
}

TEST_CASE("blocked cells are unreachable and nearestPassable finds land") {
    Map map(smallMap());
    CellCoord goal = findPassable(map);
    FlowField field(map, MoveLayer::Land, goal);
    for (std::int32_t y = 0; y < map.height(); ++y)
        for (std::int32_t x = 0; x < map.width(); ++x)
            if (!map.passable(MoveLayer::Land, CellCoord{x, y})) CHECK_FALSE(field.reachable({x, y}));

    for (std::int32_t y = 0; y < map.height(); y += 7)
        for (std::int32_t x = 0; x < map.width(); x += 7)
            CHECK(map.passable(MoveLayer::Land, nearestPassable(map, MoveLayer::Land, {x, y}, 64)));
}

TEST_CASE("flow field cache reuses fields") {
    Map map(smallMap());
    FlowFieldCache cache(2);
    CellCoord g = findPassable(map);
    auto a = cache.get(map, MoveLayer::Land, g);
    auto b = cache.get(map, MoveLayer::Land, g);
    CHECK(a.get() == b.get());
    cache.get(map, MoveLayer::Land, {g.x + 1, g.y});
    cache.get(map, MoveLayer::Land, {g.x + 2, g.y});
    CHECK(cache.size() == 2);
}
