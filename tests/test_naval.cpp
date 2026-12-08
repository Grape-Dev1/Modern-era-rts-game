#include <doctest/doctest.h>

#include <optional>

#include "rts/sim/flowfield.hpp"
#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

using namespace rts;
using namespace rts::sim;

namespace {

// Iron Valley: a river crosses the map, with deep water between its three fords.
WorldConfig valleyConfig() {
    WorldConfig c;
    c.seed = 3;
    c.map.seed = 3;
    c.map.preset = MapPreset::IronValley;
    return c;
}

entt::entity spawn(World& w, TeamId team, std::uint16_t kind, FVec2 pos) {
    UnitSpawn s;
    s.team = team;
    s.kind = kind;
    s.pos = pos;
    return w.spawnUnit(s);
}

void order(World& w, CommandType type, TeamId team, std::vector<entt::entity> units, FVec2 target = {}) {
    Command c;
    c.tick = w.tick();
    c.player = team;
    c.type = type;
    for (auto e : units) c.units.push_back(World::idOf(e));
    c.target = target;
    w.schedule(c);
}

// The longest straight run of navigable water along a row, as its two end cells.
std::pair<CellCoord, CellCoord> longestWaterRun(const Map& map) {
    std::pair<CellCoord, CellCoord> best{};
    std::int32_t bestLen = 0;
    for (std::int32_t y = 0; y < map.height(); ++y) {
        std::int32_t start = -1;
        for (std::int32_t x = 0; x <= map.width(); ++x) {
            bool wet = x < map.width() && map.passable(MoveLayer::Naval, CellCoord{x, y});
            if (wet && start < 0) start = x;
            if (!wet && start >= 0) {
                if (x - start > bestLen) {
                    bestLen = x - start;
                    best = {{start, y}, {x - 1, y}};
                }
                start = -1;
            }
        }
    }
    for (std::int32_t x = 0; x < map.width(); ++x) {
        std::int32_t start = -1;
        for (std::int32_t y = 0; y <= map.height(); ++y) {
            bool wet = y < map.height() && map.passable(MoveLayer::Naval, CellCoord{x, y});
            if (wet && start < 0) start = y;
            if (!wet && start >= 0) {
                if (y - start > bestLen) {
                    bestLen = y - start;
                    best = {{x, start}, {x, y - 1}};
                }
                start = -1;
            }
        }
    }
    return best;
}

// A dock site: a centre where a dock may be built by `team` (with an HQ placed nearby first).
std::optional<FVec2> dockSite(World& w, TeamId team, CellCoord nearWater) {
    FVec2 hq = findBuildingSpot(w, kHeadquarters, w.map().cellCenter(nearWater), 30);
    w.spawnBuilding(team, kHeadquarters, hq, true);
    for (std::int32_t r = 0; r < 20; ++r)
        for (std::int32_t dy = -r; dy <= r; ++dy)
            for (std::int32_t dx = -r; dx <= r; ++dx) {
                FVec2 c = w.map().cellCenter({nearWater.x + dx, nearWater.y + dy});
                if (w.canPlaceBuilding(team, kDock, c)) return w.snapBuilding(kDock, c);
            }
    return std::nullopt;
}

}  // namespace

TEST_CASE("Iron Valley's river has deep water for boats") {
    World w(valleyConfig());
    auto [a, b] = longestWaterRun(w.map());
    CHECK(std::max(b.x - a.x, b.y - a.y) >= 12);
}

TEST_CASE("a boat sails along the river and never touches land") {
    World w(valleyConfig());
    auto [a, b] = longestWaterRun(w.map());
    auto boat = spawn(w, 0, kPatrolBoat, w.map().cellCenter(a));
    FVec2 goal = w.map().cellCenter(b);
    order(w, CommandType::Move, 0, {boat}, goal);
    bool dry = false;
    for (int t = 0; t < 20 * 60; ++t) {
        w.step();
        dry = dry || !w.map().passable(MoveLayer::Naval, w.registry().get<Transform>(boat).pos);
    }
    CHECK_FALSE(dry);
    CHECK((w.registry().get<Transform>(boat).pos - goal).length() < 6_fx);

    // Ordered onto dry land, it stops at the nearest water instead.
    FVec2 inland{w.map().worldWidth() * 0.15_fx, w.map().worldHeight() * 0.15_fx};
    order(w, CommandType::Move, 0, {boat}, inland);
    for (int t = 0; t < 20 * 60; ++t) w.step();
    CHECK(w.map().passable(MoveLayer::Naval, w.registry().get<Transform>(boat).pos));
}

TEST_CASE("a dock must stand on the shore and launches boats onto the water") {
    World w(valleyConfig());
    auto [a, b] = longestWaterRun(w.map());
    CellCoord mid{(a.x + b.x) / 2, (a.y + b.y) / 2};
    auto site = dockSite(w, 0, mid);
    REQUIRE(site.has_value());
    // Inland, next to the HQ but away from water, a dock is refused.
    bool inlandRefused = true;
    for (auto e : w.registry().view<Building>()) {
        FVec2 hq = w.registry().get<Transform>(e).pos;
        for (Fixed dx : {-40_fx, 40_fx}) {
            FVec2 p = hq + FVec2{dx, 0_fx};
            CellCoord c = w.map().cellOf(p);
            bool nearWater = false;
            for (std::int32_t y = -9; y <= 9; ++y)
                for (std::int32_t x = -9; x <= 9; ++x) nearWater = nearWater || w.map().passable(MoveLayer::Naval, CellCoord{c.x + x, c.y + y});
            if (!nearWater && w.canPlaceBuilding(0, kDock, p)) inlandRefused = false;
        }
    }
    CHECK(inlandRefused);

    auto dock = w.spawnBuilding(0, kDock, *site, true);
    w.setSupply(0, 2000);
    w.setNation(0, Nation::Vantor);  // patrol boats are Vantor's
    Command train;
    train.tick = w.tick();
    train.player = 0;
    train.type = CommandType::Train;
    train.param = kPatrolBoat;
    train.units = {World::idOf(dock)};
    w.schedule(train);
    entt::entity boat = entt::null;
    for (int t = 0; t < unitDef(kPatrolBoat).buildTicks + 40 && boat == entt::null; ++t) {
        w.step();
        for (auto e : w.registry().view<UnitKind>())
            if (w.registry().get<UnitKind>(e).id == kPatrolBoat) boat = e;
    }
    REQUIRE((boat != entt::null));
    for (int t = 0; t < 20 * 20; ++t) w.step();
    CHECK(w.map().passable(MoveLayer::Naval, w.registry().get<Transform>(boat).pos));
}

TEST_CASE("boats and tanks fight across the bank") {
    World w(valleyConfig());
    auto [a, b] = longestWaterRun(w.map());
    CellCoord mid{(a.x + b.x) / 2, (a.y + b.y) / 2};
    auto boat = spawn(w, 0, kGunboat, w.map().cellCenter(mid));
    CellCoord land = nearestPassable(w.map(), MoveLayer::Land, mid, 40);
    auto tank = spawn(w, 1, kTank, w.map().cellCenter(land));
    int fires = 0;
    for (int t = 0; t < 20 * 120 && w.registry().valid(boat) && w.registry().valid(tank); ++t) {
        w.step();
        for (const auto& ev : w.events()) fires += ev.type == SimEvent::Type::Fire ? 1 : 0;
    }
    CHECK(fires > 0);
    CHECK(w.registry().valid(boat) != w.registry().valid(tank));
}

namespace {

WorldConfig harborConfig(std::uint64_t seed) {
    WorldConfig c;
    c.seed = seed;
    c.map.seed = seed;
    c.map.preset = MapPreset::HarborPoint;
    return c;
}

}  // namespace

TEST_CASE("Harbor Point: two seas with islands, bases joined by fords, and it mirrors") {
    Map m(harborConfig(7).map);
    // The bases are on land and connected over the fords.
    CellCoord a = nearestPassable(m, MoveLayer::Land, {36, 36});
    CellCoord b = nearestPassable(m, MoveLayer::Land, {220, 220});
    REQUIRE(FlowField(m, MoveLayer::Land, b).reachable(a));
    // Open sea in the other two corners, with an island in each.
    CHECK(m.passable(MoveLayer::Naval, CellCoord{10, 245}));
    CHECK(m.passable(MoveLayer::Naval, CellCoord{245, 10}));
    CHECK(m.passable(MoveLayer::Land, CellCoord{26, 189}));
    CHECK(m.passable(MoveLayer::Land, CellCoord{230, 67}));
    // A harbour runs past each base and opens into its sea.
    FlowField sea(m, MoveLayer::Naval, CellCoord{245, 10});
    CHECK(sea.reachable(CellCoord{36, 6}));
    CHECK_FALSE(sea.reachable(CellCoord{10, 245}));  // the seas only meet through the fords' river, which boats can't cross
    // Point-symmetric, so neither side has the better ground.
    int checked = 0, mismatched = 0;
    for (std::int32_t y = 0; y <= m.height(); y += 7)
        for (std::int32_t x = 0; x <= m.width(); x += 7) {
            ++checked;
            if (abs(m.vertexHeight(x, y) - m.vertexHeight(m.width() - x, m.height() - y)) > 0.05_fx) ++mismatched;
        }
    CHECK(mismatched * 50 < checked);
}

TEST_CASE("Harbor Point: each side can build a dock by its base, and the computer does") {
    World w(harborConfig(5));
    ScenarioDesc s;
    s.mode = ScenarioMode::Skirmish;
    s.seed = 6;
    s.computerTeams = 3;
    s.difficulty = AiDifficulty::Hard;
    spawnScenario(w, s);
    // Within ten minutes both computers have a dock and at least one boat on the water.
    std::uint32_t docks[2] = {}, boats[2] = {};
    for (int t = 0; t < 20 * 60 * 10 && (docks[0] + docks[1] < 2 || boats[0] == 0 || boats[1] == 0); ++t) {
        w.step();
        if (t % 100 != 0) continue;
        docks[0] = docks[1] = boats[0] = boats[1] = 0;
        for (auto e : w.registry().view<const UnitKind, const Owner>()) {
            const TeamId team = w.registry().get<const Owner>(e).team;
            const std::uint16_t kind = w.registry().get<const UnitKind>(e).id;
            if (team > 1) continue;
            if (kind == kDock && w.registry().get<const Building>(e).complete) docks[team] = 1;
            if (unitDef(kind).layer == MoveLayer::Naval) {
                ++boats[team];
                CHECK(w.map().passable(MoveLayer::Naval, w.map().cellOf(w.registry().get<const Transform>(e).pos)));
            }
        }
    }
    CHECK(docks[0] == 1);
    CHECK(docks[1] == 1);
    CHECK(boats[0] > 0);
    CHECK(boats[1] > 0);
}
