#include <doctest/doctest.h>

#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

using namespace rts;
using namespace rts::sim;

namespace {

WorldConfig config() {
    WorldConfig c;
    c.seed = 21;
    c.map.width = 160;
    c.map.height = 160;
    c.map.seed = 21;
    return c;
}

ScenarioDesc skirmish() {
    ScenarioDesc d;
    d.mode = ScenarioMode::Skirmish;
    d.seed = 3;
    return d;
}

entt::entity hqOf(World& w, TeamId team) {
    for (auto e : w.registry().view<Building, Owner, UnitKind>()) {
        if (w.registry().get<Owner>(e).team == team && w.registry().get<UnitKind>(e).id == kHeadquarters) return e;
    }
    return entt::null;
}

Command cmd(const World& w, TeamId player, CommandType type) {
    Command c;
    c.tick = w.tick();
    c.player = player;
    c.type = type;
    return c;
}

void run(World& w, int ticks) {
    for (int i = 0; i < ticks; ++i) w.step();
}

}  // namespace

TEST_CASE("a skirmish starts with a headquarters, supply, a squad and supply points") {
    World w(config());
    spawnScenario(w, skirmish());
    CHECK(w.registry().valid(hqOf(w, 0)));
    CHECK(w.registry().valid(hqOf(w, 1)));
    CHECK(w.player(0).supplyWhole() == kStartingSupply);
    std::size_t points = 0;
    for (auto e : w.registry().view<CapturePoint>()) points += e != entt::null ? 1 : 0;
    CHECK(points == 7);
    std::size_t units = 0;
    for (auto e : w.registry().view<Mobility>()) units += e != entt::null ? 1 : 0;
    CHECK(units == 18);
}

TEST_CASE("the headquarters earns supply over time") {
    World w(config());
    spawnScenario(w, skirmish());
    run(w, 100);  // 5 seconds at 3 supply per second
    CHECK(w.player(0).supplyWhole() == kStartingSupply + 15);
    CHECK(w.player(0).incomePerSecond() == 3);
}

TEST_CASE("buildings go up near the base only, cost supply and take time") {
    World w(config());
    spawnScenario(w, skirmish());
    FVec2 hq = w.registry().get<Transform>(hqOf(w, 0)).pos;

    Command far = cmd(w, 0, CommandType::Build);
    far.param = kBarracks;
    far.target = hq + FVec2{300_fx, 300_fx};
    w.schedule(far);
    Command onTop = cmd(w, 0, CommandType::Build);
    onTop.param = kBarracks;
    onTop.target = hq;
    w.schedule(onTop);
    run(w, 1);
    CHECK(w.registry().view<Building>().size() == 2);  // only the two HQs

    FVec2 spot = findBuildingSpot(w, kBarracks, hq + FVec2{0_fx, -36_fx}, 10);
    REQUIRE(w.canPlaceBuilding(0, kBarracks, spot));
    CHECK_FALSE(w.canPlaceBuilding(1, kBarracks, spot));  // not near team 1's base
    Command ok = cmd(w, 0, CommandType::Build);
    ok.param = kBarracks;
    ok.target = spot;
    w.schedule(ok);
    run(w, 1);
    REQUIRE(w.registry().view<Building>().size() == 3);
    CHECK(w.player(0).supplyWhole() < kStartingSupply - 299);
    entt::entity barracks = entt::null;
    for (auto e : w.registry().view<Building, UnitKind>())
        if (w.registry().get<UnitKind>(e).id == kBarracks) barracks = e;
    REQUIRE((barracks != entt::null));
    CHECK_FALSE(w.registry().get<Building>(barracks).complete);
    // Its cells are blocked for movement now.
    CHECK(w.map().occupied(w.map().cellOf(w.registry().get<Transform>(barracks).pos)));
    run(w, unitDef(kBarracks).buildTicks);
    CHECK(w.registry().get<Building>(barracks).complete);
    CHECK(w.registry().get<Health>(barracks).hp == unitDef(kBarracks).maxHp);

    // Train two riflemen: they appear and walk to the rally point.
    Command train = cmd(w, 0, CommandType::Train);
    train.param = kRifleman;
    train.units = {World::idOf(barracks)};
    w.schedule(train);
    train.tick = w.tick() + 1;
    w.schedule(train);
    std::size_t before = w.registry().view<Mobility>().size();
    run(w, 2 * unitDef(kRifleman).buildTicks + 4);
    CHECK(w.registry().view<Mobility>().size() == before + 2);

    // A factory cannot train infantry, a barracks cannot train tanks.
    Command tank = cmd(w, 0, CommandType::Train);
    tank.param = kTank;
    tank.units = {World::idOf(barracks)};
    w.schedule(tank);
    std::int32_t supply = w.player(0).supply;
    run(w, 1);
    CHECK(w.registry().get<Building>(barracks).queue.empty());
    CHECK(w.player(0).supply >= supply);
}

TEST_CASE("cancelling a queued unit refunds it") {
    World w(config());
    spawnScenario(w, skirmish());
    FVec2 hq = w.registry().get<Transform>(hqOf(w, 0)).pos;
    entt::entity barracks = w.spawnBuilding(0, kBarracks, findBuildingSpot(w, kBarracks, hq + FVec2{30_fx, 0_fx}, 10), true);
    Command train = cmd(w, 0, CommandType::Train);
    train.param = kAtSoldier;
    train.units = {World::idOf(barracks)};
    w.schedule(train);
    run(w, 1);
    std::int32_t after = w.player(0).supplyWhole();
    Command cancel = cmd(w, 0, CommandType::CancelTrain);
    cancel.units = {World::idOf(barracks)};
    w.schedule(cancel);
    run(w, 1);
    CHECK(w.registry().get<Building>(barracks).queue.empty());
    CHECK(w.player(0).supplyWhole() >= after + unitDef(kAtSoldier).cost);
}

TEST_CASE("infantry capture supply points, which raise income") {
    World w(config());
    auto point = w.spawnCapturePoint({200_fx, 200_fx});
    FVec2 at = w.registry().get<Transform>(point).pos;
    for (int i = 0; i < 3; ++i) {
        UnitSpawn s;
        s.team = 1;
        s.kind = kRifleman;
        s.pos = at + FVec2{Fixed::fromInt(i * 2), 3_fx};
        w.spawnUnit(s);
    }
    run(w, CapturePoint::kFull / 3 + 5);
    CHECK(w.registry().get<CapturePoint>(point).owner == 1);
    run(w, 1);
    CHECK(w.player(1).incomePerSecond() == 2);
}

TEST_CASE("losing the headquarters loses the match") {
    World w(config());
    spawnScenario(w, skirmish());
    run(w, 1);
    CHECK(w.winner() == World::kNoWinner);
    w.registry().get<Health>(hqOf(w, 1)).hp = 1;
    // Clear away the defenders so the tank only has the HQ to shoot at.
    std::vector<entt::entity> defenders;
    for (auto e : w.registry().view<Mobility, Owner>())
        if (w.registry().get<Owner>(e).team == 1) defenders.push_back(e);
    for (auto e : defenders) w.registry().destroy(e);
    // Drop a tank next to it to finish it off.
    UnitSpawn s;
    s.team = 0;
    s.kind = kTank;
    s.pos = w.registry().get<Transform>(hqOf(w, 1)).pos + FVec2{0_fx, -30_fx};
    w.spawnUnit(s);
    for (int i = 0; i < 400 && w.winner() == World::kNoWinner; ++i) w.step();
    CHECK(w.winner() == 0);
    CHECK(w.player(1).defeated);
    // The cells under the destroyed HQ are free again.
    CHECK_FALSE(w.map().occupied(w.map().cellOf(s.pos + FVec2{0_fx, 30_fx})));
}

TEST_CASE("a skirmish replays exactly") {
    WorldConfig c = config();
    ScenarioDesc d = skirmish();
    auto play = [&]() {
        World w(c);
        spawnScenario(w, d);
        ScriptedOrders orders(4, 30);
        std::vector<std::uint64_t> sums;
        for (int t = 0; t < 600; ++t) {
            for (auto& cmdv : orders.generate(w)) w.schedule(std::move(cmdv));
            w.step();
            sums.push_back(w.lastChecksum());
        }
        return sums;
    };
    CHECK(play() == play());
}
