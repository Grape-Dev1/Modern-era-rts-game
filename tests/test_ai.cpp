#include <doctest/doctest.h>

#include "rts/sim/flowfield.hpp"
#include "rts/sim/replay.hpp"
#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

using namespace rts;
using namespace rts::sim;

namespace {

WorldConfig valley(std::uint64_t seed) {
    WorldConfig c;
    c.seed = seed;
    c.map.seed = seed;
    c.map.preset = MapPreset::IronValley;
    return c;
}

ScenarioDesc aiMatch(std::uint8_t computers, AiDifficulty d) {
    ScenarioDesc s;
    s.mode = ScenarioMode::Skirmish;
    s.seed = 4;
    s.computerTeams = computers;
    s.difficulty = d;
    return s;
}

}  // namespace

TEST_CASE("Iron Valley: the bases are connected across the river by fords") {
    Map m(valley(5).map);
    CellCoord a = nearestPassable(m, MoveLayer::Land, {36, 36});
    CellCoord b = nearestPassable(m, MoveLayer::Land, {220, 220});
    FlowField f(m, MoveLayer::Land, b);
    REQUIRE(f.reachable(a));
    // The river is real: a line between the two halves, away from the fords, crosses water.
    int water = 0;
    for (std::int32_t i = 40; i < 200; ++i) water += m.passable(MoveLayer::Land, CellCoord{i, i + 24}) ? 0 : 1;
    CHECK(water > 0);
    // The centre ford is dry land.
    CHECK(m.passable(MoveLayer::Land, CellCoord{128, 128}));
}

TEST_CASE("Iron Valley is fair: heights mirror through the centre") {
    Map m(valley(9).map);
    int checked = 0, mismatched = 0;
    for (std::int32_t y = 0; y <= m.height(); y += 7) {
        for (std::int32_t x = 0; x <= m.width(); x += 7) {
            ++checked;
            if (abs(m.vertexHeight(x, y) - m.vertexHeight(m.width() - x, m.height() - y)) > 0.05_fx) ++mismatched;
        }
    }
    CHECK(mismatched * 50 < checked);  // fixed-point rounding aside, the map is symmetric
}

TEST_CASE("the computer builds, trains and captures in the first minutes") {
    World w(valley(5));
    spawnScenario(w, aiMatch(2, AiDifficulty::Normal));  // team 1 is the computer, team 0 idles
    CHECK(w.computerDifficulty(1) == AiDifficulty::Normal);
    CHECK(w.computerDifficulty(0) == AiDifficulty::None);
    for (int t = 0; t < 20 * 180; ++t) w.step();
    std::uint32_t buildings = 0, units = 0, points = 0;
    for (auto e : w.registry().view<Owner, Building>()) buildings += w.registry().get<Owner>(e).team == 1 ? 1 : 0;
    for (auto e : w.registry().view<Owner, Mobility>()) units += w.registry().get<Owner>(e).team == 1 ? 1 : 0;
    for (auto e : w.registry().view<CapturePoint>()) points += w.registry().get<CapturePoint>(e).owner == 1 ? 1 : 0;
    CHECK(buildings >= 2);  // HQ and at least a barracks
    CHECK(units > 9);       // trained more than the starting squad
    CHECK(points >= 1);
}

TEST_CASE("difficulty sets the computer's soldier autonomy") {
    World easy(valley(5));
    spawnScenario(easy, aiMatch(2, AiDifficulty::Easy));
    CHECK(easy.autonomy(1) == Autonomy::Limited);
    CHECK(easy.autonomy(0) == Autonomy::Full);
    World hard(valley(5));
    spawnScenario(hard, aiMatch(2, AiDifficulty::Hard));
    CHECK(hard.autonomy(1) == Autonomy::Full);
}

TEST_CASE("two computer players fight a full match to a win, and the replay reproduces it") {
    WorldConfig c = valley(23);
    ScenarioDesc d = aiMatch(3, AiDifficulty::Hard);
    World w(c);
    spawnScenario(w, d);
    ReplayRecorder rec(c, d);
    std::uint32_t t = 0;
    for (; t < 20 * 60 * 40 && w.winner() == World::kNoWinner; ++t) {
        w.step();
        rec.recordTick(w.lastChecksum());
    }
    REQUIRE(w.winner() != World::kNoWinner);
    MESSAGE("winner: team " << int(w.winner()) << " after " << t / 20 / 60 << " min");
    // The computer's orders are not stored: re-simulating must make the same decisions.
    VerifyResult r = verifyReplay(rec.replay());
    CHECK(r.ok);
}
