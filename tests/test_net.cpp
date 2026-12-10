#include <doctest/doctest.h>

#include <memory>

#include "rts/net/loopback.hpp"
#include "rts/net/session.hpp"
#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

using namespace rts;
using namespace rts::net;
using namespace rts::sim;

namespace {

MatchSetup ironValley() {
    MatchSetup m;
    m.world.seed = 5;
    m.world.map.seed = 5;
    m.world.map.preset = MapPreset::IronValley;
    m.scenario.mode = ScenarioMode::Skirmish;
    m.scenario.seed = 6;
    m.scenario.difficulty = AiDifficulty::Normal;
    return m;
}

// One machine in a test match: its session, its own copy of the world, and a computer player
// standing in for the person at the keyboard.
struct Player {
    std::unique_ptr<Session> session;
    std::unique_ptr<World> world;
    World::AiBrain bot;
    std::vector<std::uint64_t> checksums;

    void frame(std::uint32_t endTick, bool finishAtEnd) {
        session->update();
        if (session->state() == Session::State::Running && !world) {
            const MatchSetup& s = session->setup();
            world = std::make_unique<World>(s.world);
            spawnScenario(*world, s.scenario);
            bot.team = session->localTeam();
            bot.difficulty = AiDifficulty::Normal;
            bot.nextThink = 20u + bot.team * 7u;
        }
        if (!world) return;
        while (world->tick() < endTick && session->canStep(*world)) {
            if (session->localTeam() != kSpectator)
                for (Command& c : world->botThink(bot)) session->submit(std::move(c));
            session->beforeStep(*world);
            world->step();
            session->afterStep(*world);
            checksums.push_back(world->lastChecksum());
        }
        if (finishAtEnd && world->tick() >= endTick) session->finish(*world);
    }
};

// Runs host + clients on a loopback network until everyone reaches `endTick` (or gives up).
void play(LoopbackNetwork& net, std::vector<Player>& players, std::uint32_t endTick, bool finishAtEnd = true, std::uint32_t maxMs = 600000) {
    for (std::uint32_t ms = 0; ms < maxMs; ms += 10) {
        net.advance(10);
        for (Player& p : players) p.frame(endTick, finishAtEnd);
        bool done = true;
        for (Player& p : players) done = done && (p.world && p.world->tick() >= endTick);
        if (done && (!finishAtEnd || players[0].session->state() != Session::State::Running)) break;
        if (players[0].session->state() == Session::State::Desynced) break;
    }
}

std::vector<Player> lobby(LoopbackNetwork& net, int clients, std::vector<Nation> nations = {}) {
    std::vector<Player> players(static_cast<std::size_t>(clients + 1));
    players[0].session = Session::host(net.host(), PlayerSlot{"Host", 0, nations.size() > 0 ? nations[0] : Nation::Varkov}, ironValley());
    for (int i = 1; i <= clients; ++i)
        players[static_cast<std::size_t>(i)].session = Session::join(
            net.connect(), PlayerSlot{"Client " + std::to_string(i), 0, nations.size() > static_cast<std::size_t>(i) ? nations[static_cast<std::size_t>(i)] : Nation::Varkov});
    for (int ms = 0; ms < 2000; ms += 10) {
        net.advance(10);
        for (Player& p : players) p.session->update();
    }
    return players;
}

}  // namespace

TEST_CASE("network messages survive encoding") {
    MatchSetup setup = ironValley();
    setup.slots = {{"Alex", 0, Nation::Vantor}, {"Friend", 1, Nation::Varkov}, {"Watcher", kSpectator, Nation::Varkov}};
    setup.delayTurns = 5;
    Command c;
    c.tick = 40;
    c.player = 1;
    c.type = CommandType::AttackMove;
    c.target = {12_fx, 34_fx};
    c.units = {3, 4, 5};
    const Message msgs[] = {msg::Hello{kProtocolVersion, "Alex", Nation::Vantor}, msg::Welcome{2}, msg::Reject{"full"},
                            msg::Lobby{setup, 1}, msg::Start{setup}, msg::Commands{7, {c}}, msg::Turn{8, {c, c}},
                            msg::Checksum{99, 0x1234567890ULL}, msg::Desync{100, 0, 2}, msg::Bye{200, 42}, msg::Choose{3, Nation::Vantor}};
    for (const Message& m : msgs) {
        auto bytes = encode(m);
        auto back = decode(bytes);
        REQUIRE(back.has_value());
        CHECK(back->index() == m.index());
        CHECK(encode(*back) == bytes);
    }
    const auto start = std::get<msg::Start>(*decode(encode(msg::Start{setup})));
    CHECK(start.setup.slots == setup.slots);
    CHECK(start.setup.world.map.preset == MapPreset::IronValley);
    CHECK(start.setup.delayTurns == 5);
    // Junk is refused, not trusted.
    std::vector<std::byte> junk{std::byte{6}, std::byte{1}};
    CHECK_FALSE(decode(junk).has_value());
    CHECK_FALSE(decode({}).has_value());
}

TEST_CASE("two players and a spectator stay in lockstep over a laggy network") {
    LoopbackNetwork net({120, 40, 3});
    std::vector<Player> players = lobby(net, 2, {Nation::Vantor, Nation::Varkov, Nation::Varkov});
    REQUIRE(players[0].session->players().size() == 3);
    players[0].session->start();
    play(net, players, 20 * 60 * 3);  // three minutes of play

    const MatchSetup& s = players[0].session->setup();
    CHECK(s.delayTurns >= 3);                 // 240+ ms round trip needs more than the minimum delay
    CHECK(s.scenario.computerTeams == 0);     // both armies are played by people
    CHECK(s.scenario.nations[0] == Nation::Vantor);
    // Whoever joined first got team 1; the other watches.
    CHECK(players[1].session->localTeam() + players[2].session->localTeam() == 1 + kSpectator);
    for (Player& p : players) {
        REQUIRE(p.world);
        CHECK(p.world->tick() == 20 * 60 * 3);
        CHECK(p.checksums == players[0].checksums);
        CHECK(p.session->executed() == players[0].session->executed());
    }
    // Both teams gave orders, and every order arrived on every machine.
    bool team0 = false, team1 = false;
    for (const Command& c : players[0].session->executed()) {
        team0 = team0 || c.player == 0;
        team1 = team1 || c.player == 1;
    }
    CHECK(team0);
    CHECK(team1);
    CHECK(players[0].session->state() == Session::State::Finished);
    CHECK(players[0].session->finalsAgree());
}

TEST_CASE("a player whose simulation drifts is caught as a desync") {
    LoopbackNetwork net({30, 0, 1});
    std::vector<Player> players = lobby(net, 1);
    players[0].session->start();
    // Run a little, then let one machine do something the others don't know about.
    play(net, players, 200, false);
    UnitSpawn rogue;  // a tank only one machine knows about
    rogue.team = 1;
    rogue.kind = kTank;
    rogue.pos = {500_fx, 500_fx};
    players[1].world->spawnUnit(rogue);
    play(net, players, 400);
    CHECK(players[0].session->state() == Session::State::Desynced);
    REQUIRE(players[0].session->desync().has_value());
    CHECK(players[0].session->desync()->tick >= 200);
    CHECK(players[0].session->desync()->tick < 260);
    for (int ms = 0; ms < 200; ms += 10) {
        net.advance(10);
        players[1].session->update();
    }
    CHECK(players[1].session->state() == Session::State::Desynced);  // the client is told too
}

TEST_CASE("the host turns away late joiners, and carries on when a player leaves") {
    LoopbackNetwork net({20, 0, 1});
    std::vector<Player> players = lobby(net, 1);
    players[0].session->start();
    play(net, players, 100, false);
    // Too late to join.
    auto late = Session::join(net.connect(), PlayerSlot{"Late", 0, Nation::Varkov});
    for (int ms = 0; ms < 500; ms += 10) {
        net.advance(10);
        late->update();
        players[0].session->update();
    }
    CHECK(late->state() == Session::State::Failed);
    // The client leaves; the host's world keeps going on its own.
    players[1].session->finish(*players[1].world);
    for (int ms = 0; ms < 200; ms += 10) {
        net.advance(10);
        for (Player& p : players) p.session->update();
    }
    std::vector<Player> hostOnly;
    hostOnly.push_back(std::move(players[0]));
    play(net, hostOnly, 600);
    CHECK(hostOnly[0].world->tick() == 600);
}

TEST_CASE("when the host quits, the match ends for the other players with a message") {
    LoopbackNetwork net({20, 0, 1});
    std::vector<Player> players = lobby(net, 1);
    players[0].session->start();
    play(net, players, 300, false);
    players[0].session->finish(*players[0].world, true);
    for (int ms = 0; ms < 300; ms += 10) {
        net.advance(10);
        for (Player& p : players) p.session->update();
    }
    CHECK(players[1].session->state() == Session::State::Finished);
    CHECK(players[1].session->notice() == "Host left the match");
}

TEST_CASE("the lobby gives out teams side by side and lets players pick team and nation") {
    LoopbackNetwork net({20, 0, 1});
    MatchSetup base = ironValley();
    base.world.teams = 8;
    for (std::uint8_t t = 0; t < 8; ++t) base.scenario.alliances[t] = t < 4 ? 0 : 1;
    std::vector<Player> players(5);
    std::vector<Transport*> links(5, nullptr);
    players[0].session = Session::host(net.host(), PlayerSlot{"Host", 0, Nation::Varkov}, base);
    auto settle = [&] {
        for (int ms = 0; ms < 300; ms += 10) {
            net.advance(10);
            for (Player& p : players)
                if (p.session) p.session->update();
        }
    };
    for (std::size_t i = 1; i < 5; ++i) {
        links[i] = &net.connect();
        players[i].session = Session::join(*links[i], PlayerSlot{"P" + std::to_string(i), 0, Nation::Varkov});
        settle();  // join one at a time so the order is known
    }
    // Joiners go to the side with fewer people: host 0, then 4, 1, 5, 2.
    const std::uint8_t expected[5] = {0, 4, 1, 5, 2};
    for (std::size_t i = 0; i < 5; ++i) {
        CHECK(players[i].session->localSlot() == i);
        CHECK(players[i].session->localTeam() == expected[i]);
        CHECK(players[i].session->setup().world.teams == 8);
    }
    // A team someone plays is refused; a free one is taken, with the nation, and everyone sees it.
    players[1].session->choose(0, Nation::Vantor);
    settle();
    CHECK(players[1].session->localTeam() == 4);
    CHECK(players[1].session->players()[1].nation == Nation::Vantor);
    players[1].session->choose(7, Nation::Vantor);
    settle();
    for (Player& p : players) CHECK(p.session->players()[1].team == 7);
    // A player leaving the lobby: the ones after them get their new slot numbers.
    links[2]->close(kHostPeer);
    settle();
    players.erase(players.begin() + 2);
    REQUIRE(players[0].session->players().size() == 4);
    CHECK(players[2].session->localSlot() == 2);
    CHECK(players[2].session->localTeam() == 5);
    // The host shrinks the match to 2v2: anyone on a team that's gone moves to a free one.
    MatchSetup small = base;
    small.world.teams = 4;
    small.scenario.alliances = {0, 0, 1, 1, 4, 5, 6, 7};
    players[0].session->configure(small.world, small.scenario);
    settle();
    std::uint32_t used = 0;
    for (Player& p : players) {
        CHECK(p.session->localTeam() < 4);
        used |= 1u << p.session->localTeam();
        CHECK(p.session->setup().world.teams == 4);
    }
    CHECK(used == 0xF);  // four people, four teams
    players[0].session->start();
    play(net, players, 200);
    const MatchSetup& s = players[0].session->setup();
    CHECK(s.scenario.computerTeams == 0);
    CHECK(s.scenario.nations[players[1].session->localTeam()] == Nation::Vantor);
    for (Player& p : players) {
        REQUIRE(p.world);
        CHECK(p.checksums == players[0].checksums);
        CHECK(p.world->allied(0, 1));
        CHECK(p.world->hostile(1, 2));
    }
}
