#include <doctest/doctest.h>

#include "rts/sim/replay.hpp"
#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

using namespace rts;
using namespace rts::sim;

namespace {
WorldConfig testConfig() {
    WorldConfig c;
    c.seed = 11;
    c.map.width = 96;
    c.map.height = 96;
    c.map.seed = 11;
    return c;
}

Replay runMatch(std::uint32_t ticks) {
    WorldConfig config = testConfig();
    ScenarioDesc scenario{60, 5};
    World world(config);
    spawnScenario(world, scenario);
    ScriptedOrders orders(9, 20);
    ReplayRecorder rec(config, scenario);
    for (std::uint32_t t = 0; t < ticks; ++t) {
        for (auto& c : orders.generate(world)) {
            rec.recordCommand(c);
            world.schedule(std::move(c));
        }
        world.step();
        rec.recordTick(world.lastChecksum());
    }
    return rec.replay();
}
}  // namespace

TEST_CASE("two identical matches produce identical checksums every tick") {
    Replay a = runMatch(400);
    Replay b = runMatch(400);
    REQUIRE(a.checksums.size() == 400);
    CHECK(a.checksums == b.checksums);
    CHECK(a.commands == b.commands);
    // Something actually happened.
    CHECK(a.checksums.front() != a.checksums.back());
}

TEST_CASE("replay serializes and verifies") {
    Replay a = runMatch(200);
    auto bytes = a.serialize();
    auto b = Replay::deserialize(bytes);
    REQUIRE(b.has_value());
    CHECK(b->commands == a.commands);
    CHECK(b->checksums == a.checksums);
    VerifyResult r = verifyReplay(*b);
    CHECK(r.ok);
    CHECK(r.ticks == 200u);
}

TEST_CASE("a tampered replay is detected") {
    Replay a = runMatch(200);
    REQUIRE(!a.commands.empty());
    REQUIRE(!a.commands.front().units.empty());
    // Drop one unit from the first order: that unit stays put, so the state diverges.
    a.commands.front().units.pop_back();
    VerifyResult r = verifyReplay(a);
    CHECK_FALSE(r.ok);
}

TEST_CASE("corrupt replay bytes are rejected") {
    std::vector<std::byte> junk(10, std::byte{0x42});
    CHECK_FALSE(Replay::deserialize(junk).has_value());
}

TEST_CASE("move order brings units to their formation slots") {
    WorldConfig config = testConfig();
    World world(config);
    const Map& map = world.map();
    CellCoord start = nearestPassable(map, MoveLayer::Land, map.cellOf({100_fx, 100_fx}), 64);
    std::vector<std::uint32_t> ids;
    for (int i = 0; i < 9; ++i) {
        UnitSpawn s;
        s.team = 0;
        s.pos = map.cellCenter(start) + FVec2{Fixed::fromInt(i % 3) * 3, Fixed::fromInt(i / 3) * 3};
        s.mobility = {8_fx, 16_fx, 1_fx, MoveLayer::Land};
        ids.push_back(World::idOf(world.spawnUnit(s)));
    }
    // A target reachable from the start.
    FlowField field(map, MoveLayer::Land, start);
    CellCoord goal = start;
    for (std::int32_t y = 0; y < map.height(); ++y)
        for (std::int32_t x = 0; x < map.width(); ++x)
            if (field.reachable({x, y}) && field.distance({x, y}) > field.distance(goal) && field.distance({x, y}) < 600) goal = {x, y};
    REQUIRE(!(goal == start));

    Command c;
    c.tick = 0;
    c.player = 0;
    c.type = CommandType::Move;
    c.target = map.cellCenter(goal);
    c.units = ids;
    REQUIRE(world.schedule(c));
    for (int t = 0; t < 20 * 60; ++t) world.step();

    int arrived = 0;
    for (std::uint32_t id : ids) {
        entt::entity e = World::entityOf(id);
        CHECK_FALSE(world.registry().all_of<MoveOrder>(e));
        if ((world.registry().get<Transform>(e).pos - c.target).length() < 20_fx) ++arrived;
    }
    CHECK(arrived == 9);
}

TEST_CASE("orders for past ticks and other players' units are rejected") {
    World world(testConfig());
    UnitSpawn s;
    s.team = 1;
    s.pos = world.map().cellCenter(nearestPassable(world.map(), MoveLayer::Land, {20, 20}, 64));
    auto e = world.spawnUnit(s);
    world.step();
    Command late;
    late.tick = 0;
    CHECK_FALSE(world.schedule(late));

    Command steal;
    steal.tick = world.tick();
    steal.player = 0;
    steal.target = s.pos + FVec2{20_fx, 0_fx};
    steal.units = {World::idOf(e)};
    world.schedule(steal);
    world.step();
    CHECK_FALSE(world.registry().all_of<MoveOrder>(e));
}

TEST_CASE("fog reveals around units only for their team") {
    World world(testConfig());
    UnitSpawn s;
    s.team = 0;
    s.pos = world.map().cellCenter(nearestPassable(world.map(), MoveLayer::Land, {40, 40}, 64));
    s.visionRange = 40_fx;
    world.spawnUnit(s);
    world.step();
    CellCoord c = world.map().cellOf(s.pos);
    CHECK(world.fog().visible(0, c));
    CHECK_FALSE(world.fog().visible(1, c));
    CHECK(world.fog().at(0, {c.x + 30, c.y + 30}) == Visibility::Unexplored);
}
