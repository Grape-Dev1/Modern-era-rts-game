#include <doctest/doctest.h>

#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

using namespace rts;
using namespace rts::sim;

namespace {

WorldConfig flatConfig() {
    WorldConfig c;
    c.seed = 21;
    c.map.width = 128;
    c.map.height = 128;
    c.map.seed = 21;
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

Command cmd(const World& w, TeamId team, CommandType type) {
    Command c;
    c.tick = w.tick();
    c.player = team;
    c.type = type;
    return c;
}

std::size_t countKind(const World& w, TeamId team, std::uint16_t kind) {
    std::size_t n = 0;
    for (auto e : w.registry().view<const UnitKind, const Owner>())
        if (w.registry().get<const Owner>(e).team == team && w.registry().get<const UnitKind>(e).id == kind) ++n;
    return n;
}

}  // namespace

TEST_CASE("each nation fields its own units and buildings") {
    CHECK(fieldedBy(kTank, Nation::Varkov));
    CHECK_FALSE(fieldedBy(kTank, Nation::Vantor));
    CHECK(fieldedBy(kAttackHelicopter, Nation::Vantor));
    CHECK_FALSE(fieldedBy(kAttackHelicopter, Nation::Varkov));
    CHECK_FALSE(fieldedBy(kAirfield, Nation::Varkov));
    for (std::uint16_t shared : {kHeadquarters, kBarracks, kFactory, kDock}) {
        CHECK(fieldedBy(shared, Nation::Varkov));
        CHECK(fieldedBy(shared, Nation::Vantor));
    }
    // Every unit kind belongs to someone, and each nation can fight aircraft.
    for (std::uint16_t k = 0; k < kUnitKindCount; ++k) CHECK(unitDef(k).nations != 0);
    CHECK(fieldedBy(kFlakTrack, Nation::Varkov));
    CHECK(fieldedBy(kMobileAa, Nation::Vantor));
}

TEST_CASE("a Varkov player can't build a helipad or train Vantor units") {
    World w(flatConfig());
    w.setNation(0, Nation::Varkov);
    w.setSupply(0, 5000);
    FVec2 base = spot(w, {40, 64});
    w.spawnBuilding(0, kHeadquarters, base, true);
    auto factory = w.spawnBuilding(0, kFactory, findBuildingSpot(w, kFactory, base + FVec2{40_fx, 0_fx}), true);

    Command pad = cmd(w, 0, CommandType::Build);
    pad.param = kHelipad;
    pad.target = findBuildingSpot(w, kHelipad, base - FVec2{40_fx, 0_fx});
    w.schedule(pad);
    Command lt = cmd(w, 0, CommandType::Train);
    lt.param = kLightTank;
    lt.units = {World::idOf(factory)};
    w.schedule(lt);
    w.step();
    CHECK(countKind(w, 0, kHelipad) == 0);
    CHECK(w.registry().get<Building>(factory).queue.empty());
    CHECK(w.player(0).supplyWhole() == 5000);

    // The same orders from a Vantor player go through.
    w.setNation(0, Nation::Vantor);
    pad.tick = lt.tick = w.tick();
    w.schedule(pad);
    w.schedule(lt);
    w.step();
    CHECK(countKind(w, 0, kHelipad) == 1);
    CHECK(w.registry().get<Building>(factory).queue.size() == 1);
}

TEST_CASE("infantry board a transport helicopter and are set down across the map") {
    World w(flatConfig());
    FVec2 a = spot(w, {20, 64});
    auto heli = spawn(w, 0, kTransportHelicopter, a + FVec2{0_fx, 15_fx});
    std::vector<std::uint32_t> squad;
    for (int i = 0; i < 4; ++i) squad.push_back(World::idOf(spawn(w, 0, kVantorRifleman, a + FVec2{Fixed::fromInt(i * 3), 0_fx})));
    w.registry().get<Health>(World::entityOf(squad[0])).hp = 40;

    Command board = cmd(w, 0, CommandType::Board);
    board.units = squad;
    board.targetUnit = World::idOf(heli);
    w.schedule(board);
    for (int t = 0; t < 20 * 20; ++t) w.step();
    REQUIRE(w.registry().all_of<Cargo>(heli));
    CHECK(w.registry().get<Cargo>(heli).aboard.size() == 4);
    CHECK(countKind(w, 0, kVantorRifleman) == 0);

    FVec2 drop = spot(w, {100, 64});
    Command unload = cmd(w, 0, CommandType::Unload);
    unload.units = {World::idOf(heli)};
    unload.target = drop;
    w.schedule(unload);
    for (int t = 0; t < 20 * 40; ++t) w.step();
    CHECK(w.registry().get<Cargo>(heli).aboard.empty());
    CHECK(countKind(w, 0, kVantorRifleman) == 4);
    std::int32_t wounded = 0;
    for (auto e : w.registry().view<const UnitKind, const Transform, const Health>()) {
        if (w.registry().get<const UnitKind>(e).id != kVantorRifleman) continue;
        CHECK((w.registry().get<const Transform>(e).pos - drop).length() < 30_fx);
        if (w.registry().get<const Health>(e).hp == 40) ++wounded;
    }
    CHECK(wounded == 1);  // health comes along for the ride
}

TEST_CASE("a transport takes no more than it can carry, and its passengers die with it") {
    World w(flatConfig());
    FVec2 a = spot(w, {40, 64});
    auto heli = spawn(w, 0, kTransportHelicopter, a + FVec2{0_fx, 12_fx});
    std::vector<std::uint32_t> squad;
    for (int i = 0; i < 10; ++i) squad.push_back(World::idOf(spawn(w, 0, kVantorRifleman, a + FVec2{Fixed::fromInt(i * 2), 0_fx})));
    Command board = cmd(w, 0, CommandType::Board);
    board.units = squad;
    board.targetUnit = World::idOf(heli);
    w.schedule(board);
    for (int t = 0; t < 20 * 20; ++t) w.step();
    CHECK(w.registry().get<Cargo>(heli).aboard.size() == unitDef(kTransportHelicopter).carries);
    CHECK(countKind(w, 0, kVantorRifleman) == 10 - unitDef(kTransportHelicopter).carries);

    spawn(w, 1, kFlakTrack, a + FVec2{60_fx, 12_fx});
    for (int t = 0; t < 20 * 60 && w.registry().valid(heli); ++t) w.step();
    CHECK_FALSE(w.registry().valid(heli));
    CHECK(countKind(w, 0, kVantorRifleman) <= 10 - unitDef(kTransportHelicopter).carries);
}

TEST_CASE("Vantor against Varkov: the computer uses aircraft and anti-air, and someone wins") {
    WorldConfig c;
    c.seed = 41;
    c.map.seed = 41;
    c.map.preset = MapPreset::IronValley;
    World w(c);
    ScenarioDesc d{0, 42, ScenarioMode::Skirmish};
    d.computerTeams = 3;
    d.difficulty = AiDifficulty::Hard;
    d.nations = {Nation::Vantor, Nation::Varkov};
    spawnScenario(w, d);
    std::size_t maxAir = 0, maxAa = 0;
    for (int t = 0; t < 20 * 60 * 40 && w.winner() == World::kNoWinner; ++t) {
        w.step();
        if (t % 100 != 0) continue;
        std::size_t air = 0;
        for (auto e : w.registry().view<const Aircraft>()) air += w.registry().get<const Owner>(e).team == 0 ? 1 : 0;
        maxAir = std::max(maxAir, air);
        maxAa = std::max(maxAa, countKind(w, 1, kFlakTrack));
    }
    MESSAGE("winner: team " << int(w.winner()) << " after " << w.tick() / 1200 << " min, Vantor aircraft up to " << maxAir
                            << ", Varkov flak up to " << maxAa);
    CHECK(w.winner() != World::kNoWinner);
    CHECK(maxAir >= 2);
    CHECK(maxAa >= 2);
}
