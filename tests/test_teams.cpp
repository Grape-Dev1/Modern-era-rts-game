#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <set>

#include "rts/sim/map.hpp"
#include "rts/sim/replay.hpp"
#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

using namespace rts;
using namespace rts::sim;

namespace {

std::string assetDir() {
    if (std::filesystem::exists(RTS_ASSET_DIR)) return RTS_ASSET_DIR;
    return "assets";  // a downloaded build run from its own folder
}

// Four teams on a plain map, 0 and 1 against 2 and 3.
WorldConfig fourTeams() {
    WorldConfig c;
    c.seed = 31;
    c.teams = 4;
    c.map.width = 160;
    c.map.height = 160;
    c.map.seed = 31;
    return c;
}

void twoSides(World& w) {
    for (TeamId t = 0; t < 4; ++t) w.setAlliance(t, t < 2 ? 0 : 1);
}

entt::entity hqOf(World& w, TeamId team) {
    for (auto e : w.registry().view<Building, Owner, UnitKind>())
        if (w.registry().get<Owner>(e).team == team && w.registry().get<UnitKind>(e).id == kHeadquarters) return e;
    return entt::null;
}

entt::entity spawn(World& w, TeamId team, std::uint16_t kind, FVec2 pos) {
    UnitSpawn s;
    s.team = team;
    s.kind = kind;
    s.pos = pos;
    return w.spawnUnit(s);
}

ScenarioDesc skirmish(std::uint32_t teams) {
    ScenarioDesc d;
    d.mode = ScenarioMode::Skirmish;
    d.seed = 4;
    d.computerTeams = static_cast<std::uint8_t>((1u << teams) - 1u);
    for (std::uint32_t t = 0; t < World::kMaxTeams; ++t) d.alliances[t] = static_cast<std::uint8_t>(t < teams / 2 ? 0 : 1);
    return d;
}

}  // namespace

TEST_CASE("allies share what they see; enemies don't") {
    World w(fourTeams());
    twoSides(w);
    const FVec2 pos = w.map().cellCenter(nearestPassable(w.map(), MoveLayer::Land, {40, 40}, 64));
    spawn(w, 0, kRifleman, pos);
    w.step();
    const CellCoord c = w.map().cellOf(pos);
    CHECK(w.fog().visible(0, c));
    CHECK(w.fog().visible(1, c));
    CHECK_FALSE(w.fog().visible(2, c));
    CHECK_FALSE(w.fog().visible(3, c));
    CHECK(w.allied(0, 1));
    CHECK(w.hostile(1, 3));
    CHECK_FALSE(w.hostile(2, 3));
}

TEST_CASE("units don't shoot allies, only enemies") {
    World w(fourTeams());
    twoSides(w);
    const FVec2 at = w.map().cellCenter(nearestPassable(w.map(), MoveLayer::Land, {80, 80}, 64));
    spawn(w, 0, kTank, at);
    const auto ally = spawn(w, 1, kRifleman, at + FVec2{20_fx, 0_fx});
    const auto allyHp = w.registry().get<Health>(ally).hp;
    for (int i = 0; i < 300; ++i) w.step();
    REQUIRE(w.registry().valid(ally));
    CHECK(w.registry().get<Health>(ally).hp == allyHp);
    // An enemy on the far side of the tank is shot.
    const auto enemy = spawn(w, 2, kRifleman, at + FVec2{-25_fx, 0_fx});
    for (int i = 0; i < 400 && w.registry().valid(enemy); ++i) w.step();
    CHECK_FALSE(w.registry().valid(enemy));
}

TEST_CASE("a side wins once every enemy headquarters is gone") {
    World w(fourTeams());
    twoSides(w);
    ScenarioDesc d = skirmish(4);
    d.computerTeams = 0;
    spawnScenario(w, d);
    w.step();
    for (TeamId t = 0; t < 4; ++t) REQUIRE((hqOf(w, t) != entt::null));
    // One enemy down is not enough.
    w.registry().destroy(hqOf(w, 2));
    for (int i = 0; i < 5; ++i) w.step();
    CHECK(w.winner() == World::kNoWinner);
    // Losing one of our own doesn't lose the match either, while an ally stands.
    w.registry().destroy(hqOf(w, 1));
    w.registry().destroy(hqOf(w, 3));
    for (int i = 0; i < 5; ++i) w.step();
    CHECK(w.winner() == 0);  // the winning side
    CHECK(w.won(0));
    CHECK(w.won(1));  // team 1 lost its HQ but its side won
    CHECK_FALSE(w.won(2));
    CHECK_FALSE(w.won(3));
}

TEST_CASE("an eight-team skirmish puts every base in its own place and runs the same twice") {
    WorldConfig c = fourTeams();
    c.teams = 8;
    c.map.width = 256;
    c.map.height = 256;
    const ScenarioDesc d = skirmish(8);
    auto play = [&] {
        World w(c);
        for (TeamId t = 0; t < 8; ++t) w.setAlliance(t, d.alliances[t]);
        spawnScenario(w, d);
        std::set<std::pair<std::int64_t, std::int64_t>> spots;
        for (TeamId t = 0; t < 8; ++t) {
            const auto hq = hqOf(w, t);
            REQUIRE((hq != entt::null));
            const FVec2 p = w.registry().get<Transform>(hq).pos;
            spots.insert({p.x.raw() / 65536 / 40, p.y.raw() / 65536 / 40});
            // West side for alliance 0, east for alliance 1.
            CHECK((p.x < w.map().cellCenter({w.map().width() / 2, 0}).x) == (d.alliances[t] == 0));
        }
        CHECK(spots.size() == 8);
        std::vector<std::uint64_t> sums;
        for (int t = 0; t < 400; ++t) {
            w.step();
            sums.push_back(w.lastChecksum());
        }
        return sums;
    };
    CHECK(play() == play());
}

TEST_CASE("the Fulda Gap map loads from its file and is checked by hash") {
    MapDesc desc;
    desc.preset = MapPreset::Imported;
    desc.name = "fulda_gap";
    std::string error;
    REQUIRE_MESSAGE(resolveMap(desc, assetDir(), &error), error);
    REQUIRE(desc.field);
    CHECK(desc.width == 640);
    CHECK(desc.height == 640);
    CHECK(desc.fieldHash != 0);
    // Real hills: well over 50 m between the lowest and highest point.
    auto [lo, hi] = std::minmax_element(desc.field->heightsMm.begin(), desc.field->heightsMm.end());
    CHECK(*hi - *lo > 50000);

    MapDesc other = desc;
    other.field.reset();
    other.fieldHash ^= 1;  // a player with a different file
    CHECK_FALSE(resolveMap(other, assetDir(), &error));
    MapDesc missing;
    missing.preset = MapPreset::Imported;
    missing.name = "no_such_map";
    CHECK_FALSE(resolveMap(missing, assetDir(), &error));
    MapDesc sneaky = missing;
    sneaky.name = "../maps/fulda_gap";
    CHECK_FALSE(resolveMap(sneaky, assetDir(), &error));
}

TEST_CASE("a replay keeps the map name, the teams' nations and their sides") {
    Replay r;
    r.world.teams = 6;
    r.world.map.preset = MapPreset::Imported;
    r.world.map.name = "fulda_gap";
    r.world.map.fieldHash = 0x1234;
    r.scenario.mode = ScenarioMode::Skirmish;
    r.scenario.nations[5] = Nation::Vantor;
    r.scenario.alliances = {0, 0, 0, 1, 1, 1, 6, 7};
    r.checksums = {1, 2, 3};
    auto back = Replay::deserialize(r.serialize());
    REQUIRE(back);
    CHECK(back->world.teams == 6);
    CHECK(back->world.map.preset == MapPreset::Imported);
    CHECK(back->world.map.name == "fulda_gap");
    CHECK(back->world.map.fieldHash == 0x1234);
    CHECK(back->scenario.nations[5] == Nation::Vantor);
    CHECK(back->scenario.alliances == r.scenario.alliances);
}
