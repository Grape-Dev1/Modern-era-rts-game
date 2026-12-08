#include <doctest/doctest.h>

#include "rts/sim/world.hpp"

using namespace rts;
using namespace rts::sim;

namespace {

WorldConfig config() {
    WorldConfig c;
    c.seed = 8;
    c.map.width = 128;
    c.map.height = 128;
    c.map.seed = 8;
    return c;
}

entt::entity spawn(World& w, TeamId team, std::uint16_t kind, FVec2 pos, bool armed = true) {
    UnitSpawn s;
    s.team = team;
    s.kind = kind;
    s.pos = pos;
    auto e = w.spawnUnit(s);
    if (!armed) w.registry().remove<Combat>(e);
    return e;
}

// An open cell two cells away from a cell with good cover, with flat-ish open ground around.
bool findCoverSetup(const World& w, CellCoord& open, CellCoord& cover) {
    const Map& m = w.map();
    for (std::int32_t y = 10; y < m.height() - 10; ++y) {
        for (std::int32_t x = 10; x < m.width() - 10; ++x) {
            CellCoord c{x, y};
            if (m.cover(c) < 40 || !m.passable(MoveLayer::Land, c)) continue;
            CellCoord o{x + 2, y};
            if (m.cover(o) == 0 && m.passable(MoveLayer::Land, o) && m.passable(MoveLayer::Land, CellCoord{x + 1, y})) {
                open = o;
                cover = c;
                return true;
            }
        }
    }
    return false;
}

Soldier& soldierOf(World& w, entt::entity e) { return w.registry().get<Soldier>(e); }

void run(World& w, int ticks, entt::entity keepSuppressed = entt::null) {
    for (int t = 0; t < ticks; ++t) {
        if (keepSuppressed != entt::null && w.registry().valid(keepSuppressed)) soldierOf(w, keepSuppressed).suppression = 80_fx;
        w.step();
    }
}

}  // namespace

TEST_CASE("the map has cover: woods and scattered scrub") {
    World w(config());
    int woods = 0, scrub = 0;
    for (auto f : w.map().features()) {
        woods += f == Feature::Woods ? 1 : 0;
        scrub += f == Feature::Scrub ? 1 : 0;
    }
    CHECK(woods > 100);
    CHECK(scrub > 100);
}

TEST_CASE("a soldier under fire runs to nearby cover") {
    World w(config());
    CellCoord open, cover;
    REQUIRE(findCoverSetup(w, open, cover));
    auto s = spawn(w, 0, kRifleman, w.map().cellCenter(open));
    spawn(w, 1, kRifleman, w.map().cellCenter(open) + FVec2{40_fx, 0_fx}, false);
    soldierOf(w, s).suppression = 50_fx;
    run(w, 60);
    CellCoord now = w.map().cellOf(w.registry().get<Transform>(s).pos);
    CHECK(w.map().cover(now) >= 40);
    Behavior b = soldierOf(w, s).behavior;
    CHECK((b == Behavior::InCover || b == Behavior::TakeCover));
}

TEST_CASE("with autonomy off, soldiers only follow orders") {
    World w(config());
    CellCoord open, cover;
    REQUIRE(findCoverSetup(w, open, cover));
    auto s = spawn(w, 0, kRifleman, w.map().cellCenter(open));
    spawn(w, 1, kRifleman, w.map().cellCenter(open) + FVec2{40_fx, 0_fx}, false);
    Command c;
    c.tick = 0;
    c.player = 0;
    c.type = CommandType::SetAutonomy;
    c.param = static_cast<std::uint8_t>(Autonomy::Off);
    w.schedule(c);
    run(w, 60, s);
    CHECK(w.autonomy(0) == Autonomy::Off);
    CHECK(soldierOf(w, s).behavior == Behavior::FollowOrders);
    CHECK(w.map().cellOf(w.registry().get<Transform>(s).pos) == open);
}

TEST_CASE("a pinned soldier on open ground goes prone and is harder to hit") {
    World w(config());
    // Open ground with no cover anywhere near.
    const Map& m = w.map();
    CellCoord spot{-1, -1};
    for (std::int32_t y = 10; y < m.height() - 10 && spot.x < 0; ++y)
        for (std::int32_t x = 10; x < m.width() - 10 && spot.x < 0; ++x) {
            bool clear = true;
            for (std::int32_t dy = -4; dy <= 4; ++dy)
                for (std::int32_t dx = -4; dx <= 4; ++dx) clear = clear && m.cover({x + dx, y + dy}) == 0 && m.passable(MoveLayer::Land, CellCoord{x + dx, y + dy});
            if (clear) spot = {x, y};
        }
    REQUIRE(spot.x >= 0);
    auto s = spawn(w, 0, kRifleman, m.cellCenter(spot));
    spawn(w, 1, kRifleman, m.cellCenter(spot) + FVec2{40_fx, 0_fx}, false);
    run(w, 30, s);
    CHECK(soldierOf(w, s).behavior == Behavior::Prone);
}

TEST_CASE("broken morale makes a soldier retreat, but only under Full autonomy") {
    for (Autonomy a : {Autonomy::Full, Autonomy::Limited}) {
        CAPTURE(static_cast<int>(a));
        World w(config());
        CellCoord open, cover;
        REQUIRE(findCoverSetup(w, open, cover));
        w.setSoldierProfile(0, a, 10);
        FVec2 start = w.map().cellCenter(open);
        auto s = spawn(w, 0, kRifleman, start);
        for (int i = 0; i < 3; ++i) spawn(w, 1, kTank, start + FVec2{50_fx, Fixed::fromInt(i * 8)}, false);
        run(w, 5);  // let the soldier see the tanks first
        soldierOf(w, s).morale = 10_fx;
        run(w, 40);
        if (a == Autonomy::Full) {
            CHECK(soldierOf(w, s).behavior == Behavior::Retreat);
            run(w, 100);
            // Ran away from the tanks (they are to the east).
            CHECK(w.registry().get<Transform>(s).pos.x < start.x - 10_fx);
        } else {
            CHECK(soldierOf(w, s).behavior != Behavior::Retreat);
        }
    }
}

TEST_CASE("hold position stance keeps a soldier from running to cover") {
    World w(config());
    CellCoord open, cover;
    REQUIRE(findCoverSetup(w, open, cover));
    auto s = spawn(w, 0, kRifleman, w.map().cellCenter(open));
    spawn(w, 1, kRifleman, w.map().cellCenter(open) + FVec2{40_fx, 0_fx}, false);
    Command c;
    c.tick = 0;
    c.player = 0;
    c.type = CommandType::SetStance;
    c.param = static_cast<std::uint8_t>(Stance::HoldPosition);
    c.units = {World::idOf(s)};
    w.schedule(c);
    soldierOf(w, s).suppression = 30_fx;
    run(w, 60);
    CHECK(soldierOf(w, s).stance == Stance::HoldPosition);
    CHECK(soldierOf(w, s).behavior != Behavior::TakeCover);
    CHECK(w.map().cellOf(w.registry().get<Transform>(s).pos) == open);
}

TEST_CASE("near misses suppress soldiers and wounds lower morale") {
    World w(config());
    CellCoord open, cover;
    REQUIRE(findCoverSetup(w, open, cover));
    FVec2 p = w.map().cellCenter(open);
    auto target = spawn(w, 1, kRifleman, p, false);
    w.setSoldierProfile(1, Autonomy::Off, 10);  // keep it standing in the open
    for (int i = 0; i < 4; ++i) spawn(w, 0, kRifleman, p + FVec2{-35_fx, Fixed::fromInt(i * 2)});
    Fixed maxSuppression = 0_fx;
    for (int t = 0; t < 100 && w.registry().valid(target); ++t) {
        w.step();
        if (w.registry().valid(target)) maxSuppression = max(maxSuppression, soldierOf(w, target).suppression);
    }
    CHECK(maxSuppression > 20_fx);
}
