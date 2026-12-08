#include <doctest/doctest.h>

#include "rts/sim/world.hpp"

using namespace rts;
using namespace rts::sim;

namespace {

WorldConfig flatConfig() {
    WorldConfig c;
    c.seed = 5;
    c.map.width = 96;
    c.map.height = 96;
    c.map.seed = 5;
    return c;
}

// A passable spot near the given cell.
FVec2 spot(const World& w, CellCoord c) { return w.map().cellCenter(nearestPassable(w.map(), MoveLayer::Land, c, 64)); }

entt::entity spawn(World& w, TeamId team, std::uint16_t kind, FVec2 pos) {
    UnitSpawn s;
    s.team = team;
    s.kind = kind;
    s.pos = pos;
    return w.spawnUnit(s);
}

bool alive(const World& w, entt::entity e) { return w.registry().valid(e); }

}  // namespace

TEST_CASE("damage table: rifles cannot hurt tanks, rockets can") {
    CHECK(scaledDamage(100, DamageType::SmallArms, ArmorClass::Heavy) == 0);
    CHECK(scaledDamage(100, DamageType::SmallArms, ArmorClass::Infantry) == 100);
    CHECK(scaledDamage(100, DamageType::AntiTank, ArmorClass::Heavy) == 100);
    CHECK(scaledDamage(100, DamageType::HighExplosive, ArmorClass::Heavy) == 35);
}

TEST_CASE("two tanks in range fight until one is destroyed") {
    World w(flatConfig());
    FVec2 a = spot(w, {40, 48});
    auto t0 = spawn(w, 0, kTank, a);
    auto t1 = spawn(w, 1, kTank, a + FVec2{50_fx, 0_fx});
    int fires = 0;
    for (int t = 0; t < 20 * 90 && alive(w, t0) && alive(w, t1); ++t) {
        w.step();
        for (const auto& ev : w.events()) fires += ev.type == SimEvent::Type::Fire ? 1 : 0;
    }
    CHECK(fires > 0);
    CHECK(alive(w, t0) != alive(w, t1));
}

TEST_CASE("riflemen shooting a tank never damage it") {
    World w(flatConfig());
    FVec2 a = spot(w, {40, 48});
    auto tank = spawn(w, 1, kTank, a + FVec2{30_fx, 0_fx});
    // Take the tank's guns away so the riflemen survive the whole test.
    w.registry().remove<Combat>(tank);
    for (int i = 0; i < 4; ++i) spawn(w, 0, kRifleman, a + FVec2{0_fx, Fixed::fromInt(i * 2)});
    for (int t = 0; t < 20 * 20; ++t) w.step();
    REQUIRE(alive(w, tank));
    CHECK(w.registry().get<Health>(tank).hp == unitDef(kTank).maxHp);
}

TEST_CASE("units only shoot at what their team can see") {
    World w(flatConfig());
    FVec2 a = spot(w, {20, 20});
    spawn(w, 0, kArtillery, a);
    // Far outside the gun's own vision but inside its range: nobody spots it, so no shots.
    auto target = spawn(w, 1, kRifleman, a + FVec2{200_fx, 0_fx});
    w.registry().remove<Combat>(target);
    int fires = 0;
    for (int t = 0; t < 20 * 15; ++t) {
        w.step();
        for (const auto& ev : w.events()) fires += ev.type == SimEvent::Type::Fire ? 1 : 0;
    }
    CHECK(fires == 0);
}

TEST_CASE("artillery barrage order shells the ground and splash hurts enemies there") {
    World w(flatConfig());
    FVec2 a = spot(w, {20, 48});
    auto gun = spawn(w, 0, kArtillery, a);
    FVec2 b = a + FVec2{150_fx, 0_fx};
    std::vector<entt::entity> squad;
    for (int i = 0; i < 6; ++i) {
        auto e = spawn(w, 1, kRifleman, b + FVec2{Fixed::fromInt(i % 3) * 2, Fixed::fromInt(i / 3) * 2});
        w.registry().remove<Combat>(e);
        squad.push_back(e);
    }
    Command c;
    c.tick = 0;
    c.player = 0;
    c.type = CommandType::AttackGround;
    c.target = b;
    c.units = {World::idOf(gun)};
    REQUIRE(w.schedule(c));
    int impacts = 0;
    for (int t = 0; t < 20 * 60; ++t) {
        w.step();
        for (const auto& ev : w.events()) impacts += ev.type == SimEvent::Type::Impact ? 1 : 0;
    }
    CHECK(impacts >= 5);
    std::int32_t damage = 0;
    for (auto e : squad) damage += alive(w, e) ? 100 - w.registry().get<Health>(e).hp : 100;
    CHECK(damage > 0);
}

TEST_CASE("attack order chases a target out of range") {
    World w(flatConfig());
    FVec2 a = spot(w, {20, 48});
    auto ifv = spawn(w, 0, kIfv, a);
    auto target = spawn(w, 1, kIfv, a + FVec2{120_fx, 0_fx});
    w.registry().remove<Combat>(target);
    Command c;
    c.tick = 0;
    c.player = 0;
    c.type = CommandType::Attack;
    c.targetUnit = World::idOf(target);
    c.units = {World::idOf(ifv)};
    REQUIRE(w.schedule(c));
    for (int t = 0; t < 20 * 120 && alive(w, target); ++t) w.step();
    CHECK_FALSE(alive(w, target));
    w.step();  // the order notices its target is gone on the next tick
    CHECK_FALSE(w.registry().all_of<AttackOrder>(ifv));
}

TEST_CASE("orders cannot target your own units") {
    World w(flatConfig());
    FVec2 a = spot(w, {20, 48});
    auto t0 = spawn(w, 0, kTank, a);
    auto t1 = spawn(w, 0, kTank, a + FVec2{20_fx, 0_fx});
    Command c;
    c.tick = 0;
    c.player = 0;
    c.type = CommandType::Attack;
    c.targetUnit = World::idOf(t1);
    c.units = {World::idOf(t0)};
    w.schedule(c);
    w.step();
    CHECK_FALSE(w.registry().all_of<AttackOrder>(t0));
}
