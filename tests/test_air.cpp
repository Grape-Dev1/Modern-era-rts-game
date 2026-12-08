#include <doctest/doctest.h>

#include "rts/sim/world.hpp"

using namespace rts;
using namespace rts::sim;

namespace {

WorldConfig flatConfig() {
    WorldConfig c;
    c.seed = 11;
    c.map.width = 128;
    c.map.height = 128;
    c.map.seed = 11;
    return c;
}

FVec2 spot(const World& w, CellCoord c) { return w.map().cellCenter(nearestPassable(w.map(), MoveLayer::Land, c, 64)); }

entt::entity spawn(World& w, TeamId team, std::uint16_t kind, FVec2 pos) {
    UnitSpawn s;
    s.team = team;
    s.kind = kind;
    s.pos = pos;
    return w.spawnUnit(s);
}

bool alive(const World& w, entt::entity e) { return w.registry().valid(e); }
std::int32_t hp(const World& w, entt::entity e) { return w.registry().get<Health>(e).hp; }

void order(World& w, CommandType type, TeamId team, std::vector<entt::entity> units, FVec2 target = {},
           entt::entity targetUnit = entt::null) {
    Command c;
    c.tick = w.tick();
    c.player = team;
    c.type = type;
    for (auto e : units) c.units.push_back(World::idOf(e));
    c.target = target;
    if (targetUnit != entt::null) c.targetUnit = World::idOf(targetUnit);
    w.schedule(c);
}

}  // namespace

TEST_CASE("damage table: ground guns can't touch aircraft, anti-air can") {
    CHECK(scaledDamage(100, DamageType::AntiTank, ArmorClass::Aircraft) == 0);
    CHECK(scaledDamage(100, DamageType::HighExplosive, ArmorClass::Aircraft) == 0);
    CHECK(scaledDamage(100, DamageType::AntiAir, ArmorClass::Aircraft) == 100);
    CHECK(scaledDamage(100, DamageType::AntiAir, ArmorClass::Heavy) == 0);
    CHECK(weaponWantsTarget(unitDef(kMobileAa).weapons[0], ArmorClass::Aircraft));
    CHECK_FALSE(weaponWantsTarget(unitDef(kTank).weapons[0], ArmorClass::Aircraft));
    CHECK_FALSE(weaponWantsTarget(unitDef(kRifleman).weapons[0], ArmorClass::Aircraft));
}

TEST_CASE("a helicopter flies over a river that blocks tanks") {
    World w(flatConfig());
    FVec2 a = spot(w, {20, 64});
    auto heli = spawn(w, 0, kAttackHelicopter, a);
    FVec2 goal = a + FVec2{300_fx, 0_fx};
    order(w, CommandType::Move, 0, {heli}, goal);
    for (int t = 0; t < 20 * 30; ++t) w.step();
    FVec2 at = w.registry().get<Transform>(heli).pos;
    CHECK((at - goal).length() < 3_fx);
}

TEST_CASE("tanks ignore a helicopter; mobile AA shoots it down") {
    World w(flatConfig());
    FVec2 a = spot(w, {50, 64});
    auto tank = spawn(w, 0, kTank, a);
    auto heli = spawn(w, 1, kAttackHelicopter, a + FVec2{60_fx, 0_fx});
    w.registry().remove<Combat>(heli);  // unarmed, so the test only watches the ground side
    for (int t = 0; t < 20 * 20; ++t) w.step();
    CHECK(hp(w, heli) == unitDef(kAttackHelicopter).maxHp);
    CHECK(w.registry().get<Combat>(tank).target[0] == kNoEntity);

    // An explicit attack order from a tank is refused rather than chased forever.
    order(w, CommandType::Attack, 0, {tank}, {}, heli);
    w.step();
    CHECK_FALSE(w.registry().all_of<AttackOrder>(tank));

    spawn(w, 0, kMobileAa, a + FVec2{0_fx, 10_fx});
    for (int t = 0; t < 20 * 60 && alive(w, heli); ++t) w.step();
    CHECK_FALSE(alive(w, heli));
}

TEST_CASE("anti-air splash does not hurt soldiers under the aircraft") {
    World w(flatConfig());
    FVec2 a = spot(w, {50, 64});
    auto heli = spawn(w, 1, kTransportHelicopter, a + FVec2{60_fx, 0_fx});
    auto soldier = spawn(w, 1, kRifleman, a + FVec2{60_fx, 0_fx});
    w.registry().remove<Combat>(soldier);
    w.registry().remove<Soldier>(soldier);
    spawn(w, 0, kMobileAa, a);
    for (int t = 0; t < 20 * 60 && alive(w, heli); ++t) w.step();
    CHECK_FALSE(alive(w, heli));
    REQUIRE(alive(w, soldier));
    CHECK(hp(w, soldier) == unitDef(kRifleman).maxHp);
}

TEST_CASE("a strike jet makes two bombing runs, flies home, rearms and can go again") {
    World w(flatConfig());
    FVec2 base = spot(w, {20, 64});
    auto airfield = w.spawnBuilding(0, kAirfield, base, true);
    auto jet = spawn(w, 0, kStrikeJet, base);
    // Park it as production would.
    auto& ac = w.registry().get<Aircraft>(jet);
    ac.landed = true;
    ac.home = World::idOf(airfield);

    FVec2 far = spot(w, {100, 64});
    auto target = w.spawnBuilding(1, kHeadquarters, far, true);
    order(w, CommandType::Attack, 0, {jet}, {}, target);

    int bombs = 0;
    bool landedAgain = false;
    for (int t = 0; t < 20 * 120; ++t) {
        w.step();
        for (const auto& ev : w.events())
            if (ev.type == SimEvent::Type::Fire && ev.kind == kStrikeJet) ++bombs;
        if (bombs == 2 && w.registry().get<Aircraft>(jet).landed) {
            landedAgain = true;
            break;
        }
    }
    CHECK(bombs == 2);
    REQUIRE(landedAgain);
    CHECK(hp(w, target) < unitDef(kHeadquarters).maxHp);
    CHECK(w.registry().get<Aircraft>(jet).ammo == 0);
    CHECK_FALSE(w.registry().all_of<AttackOrder>(jet));

    // Twenty seconds on the ground and it is ready again.
    for (int t = 0; t < unitDef(kStrikeJet).rearmTicks + 2; ++t) w.step();
    CHECK(w.registry().get<Aircraft>(jet).ammo == unitDef(kStrikeJet).sortieShots);
    order(w, CommandType::Attack, 0, {jet}, {}, target);
    for (int t = 0; t < 20 * 60 && bombs < 3; ++t) {
        w.step();
        for (const auto& ev : w.events())
            if (ev.type == SimEvent::Type::Fire && ev.kind == kStrikeJet) ++bombs;
    }
    CHECK(bombs == 3);
}

TEST_CASE("a jet that loses its airfield keeps circling and can't rearm") {
    World w(flatConfig());
    FVec2 a = spot(w, {60, 64});
    auto jet = spawn(w, 0, kAirSuperiorityJet, a);
    w.registry().get<Aircraft>(jet).ammo = 0;
    for (int t = 0; t < 20 * 60; ++t) w.step();
    const auto& ac = w.registry().get<Aircraft>(jet);
    CHECK_FALSE(ac.landed);
    CHECK(ac.ammo == 0);
    CHECK(w.registry().get<Velocity>(jet).v.length() > 20_fx);  // still flying, never hovering
    CHECK((w.registry().get<Transform>(jet).pos - a).length() < 400_fx);
}

TEST_CASE("fighters hunt helicopters; parked jets can be destroyed by ground fire") {
    World w(flatConfig());
    FVec2 a = spot(w, {40, 64});
    auto fighter = spawn(w, 0, kAirSuperiorityJet, a);
    auto heli = spawn(w, 1, kTransportHelicopter, a + FVec2{140_fx, 0_fx});
    order(w, CommandType::AttackMove, 0, {fighter}, a + FVec2{140_fx, 0_fx});
    for (int t = 0; t < 20 * 60 && alive(w, heli); ++t) w.step();
    CHECK_FALSE(alive(w, heli));

    World g(flatConfig());
    FVec2 b = spot(g, {60, 64});
    auto field = g.spawnBuilding(1, kAirfield, b, true);
    auto parked = spawn(g, 1, kStrikeJet, b);
    auto& pac = g.registry().get<Aircraft>(parked);
    pac.landed = true;
    pac.home = World::idOf(field);
    auto tank = spawn(g, 0, kTank, spot(g, {60, 50}));
    order(g, CommandType::Attack, 0, {tank}, {}, parked);
    for (int t = 0; t < 20 * 90 && alive(g, parked); ++t) g.step();
    CHECK_FALSE(alive(g, parked));
}

TEST_CASE("air combat is deterministic") {
    auto run = [] {
        World w(flatConfig());
        FVec2 a = spot(w, {30, 64});
        w.spawnBuilding(0, kAirfield, a, true);
        for (int i = 0; i < 3; ++i) spawn(w, 0, kStrikeJet, a + FVec2{Fixed::fromInt(i * 10), 0_fx});
        for (int i = 0; i < 4; ++i) spawn(w, 0, kAttackHelicopter, a + FVec2{0_fx, Fixed::fromInt(20 + i * 8)});
        FVec2 b = spot(w, {100, 64});
        for (int i = 0; i < 3; ++i) spawn(w, 1, kFlakTrack, b + FVec2{0_fx, Fixed::fromInt(i * 8)});
        for (int i = 0; i < 4; ++i) spawn(w, 1, kTank, b + FVec2{10_fx, Fixed::fromInt(i * 8)});
        std::vector<entt::entity> mine;
        for (auto e : w.registry().view<Aircraft>()) mine.push_back(e);
        order(w, CommandType::AttackMove, 0, mine, b);
        for (int t = 0; t < 20 * 90; ++t) w.step();
        return w.lastChecksum();
    };
    CHECK(run() == run());
}
