// Network play without a window: every player is a computer player (a bot outside the
// simulation, sending its orders over the network like a person would).
//
//   --netplay N          N players in this one process, over real UDP on 127.0.0.1
//   --host --players N   host and wait for N-1 others to join, then play
//   --join ADDRESS       join a host
//
// Each player simulates its own copy of the match. At the end the host checks that everyone
// finished with the same checksum; a mismatch writes desync reports and fails.

#include "netplay.hpp"

#include <chrono>
#include <memory>
#include <thread>

#include "rts/core/log.hpp"
#include "rts/net/report.hpp"
#include "rts/net/session.hpp"
#include "rts/sim/scenario.hpp"

namespace rts {

using namespace rts::net;
using namespace rts::sim;

namespace {

struct NetPlayer {
    std::unique_ptr<Transport> transport;
    std::unique_ptr<Session> session;
    std::unique_ptr<World> world;
    World::AiBrain bot;
    bool useBot = true;
    std::vector<std::uint64_t> checksums;
    bool reported = false;

    bool done(std::uint32_t endTick) const {
        return world && (world->tick() >= endTick || world->winner() != World::kNoWinner);
    }

    std::string assetDir;
    bool mapMissing = false;

    void frame(std::uint32_t endTick, AiDifficulty difficulty) {
        session->update();
        if (session->state() == Session::State::Running && !world && !mapMissing) {
            const MatchSetup& s = session->setup();
            WorldConfig config = s.world;
            std::string error;
            if (!resolveMap(config.map, assetDir, &error)) {
                RTS_ERROR("slot {}: {}", session->localSlot(), error);
                mapMissing = true;
                return;
            }
            world = std::make_unique<World>(config);
            spawnScenario(*world, s.scenario);
            bot.team = session->localTeam();
            bot.difficulty = difficulty;
            bot.nextThink = 20u + bot.team * 7u;
            RTS_INFO("slot {}: playing team {} of {} ({} ms input delay)", session->localSlot(),
                     session->localTeam() == kSpectator ? -1 : int(session->localTeam()), s.slots.size(), s.delayTurns * s.turnTicks * 50);
        }
        if (!world) return;
        // Up to a second of simulation per frame, so all players move along together.
        for (int n = 0; n < 20 && !done(endTick) && session->canStep(*world); ++n) {
            if (useBot && session->localTeam() != kSpectator)
                for (Command& c : world->botThink(bot)) session->submit(std::move(c));
            session->beforeStep(*world);
            world->step();
            session->afterStep(*world);
            checksums.push_back(world->lastChecksum());
        }
        if (done(endTick)) session->finish(*world);
        if (session->state() == Session::State::Desynced && !reported) {
            reported = true;
            auto files = writeDesyncReport(*session, *world, checksums, "desync-slot" + std::to_string(session->localSlot()));
            for (const auto& f : files) RTS_ERROR("desync report written to {}", f);
        }
    }
};

MatchSetup baseSetup(const NetplayOptions& o) {
    MatchSetup m;
    m.world = o.world;
    m.scenario = o.scenario;
    return m;
}

int finishHost(NetPlayer& host, const NetplayOptions& o) {
    const Session& s = *host.session;
    if (s.state() == Session::State::Desynced) {
        RTS_ERROR("netplay: DESYNC at tick {}", s.desync() ? s.desync()->tick : 0);
        return 1;
    }
    if (s.state() != Session::State::Finished || !s.finalsAgree()) {
        RTS_ERROR("netplay: match did not finish cleanly ({})", s.error().empty() ? "players' final checksums differ or are missing" : s.error());
        return 1;
    }
    for (const auto& [slot, bye] : s.finals()) RTS_INFO("  slot {} finished at tick {} with checksum {:016x}", slot, bye.tick, bye.finalChecksum);
    const World& w = *host.world;
    if (w.winner() != World::kNoWinner) RTS_INFO("netplay: team {} won after {}:{:02}", w.winner(), w.tick() / 1200, w.tick() / 20 % 60);
    else RTS_INFO("netplay: no winner after {} ticks", w.tick());
    RTS_INFO("netplay: OK, {} players agree, {} commands sent over the network", s.finals().size(), s.executed().size());
    if (!o.recordPath.empty()) {
        if (!matchReplay(s, host.checksums).save(o.recordPath)) {
            RTS_ERROR("could not write {}", o.recordPath);
            return 1;
        }
        RTS_INFO("replay written to {}", o.recordPath);
    }
    return 0;
}

}  // namespace

int runNetplay(const NetplayOptions& o) {
    std::string error;
    if (!initGns({o.lagMs, o.lossPercent}, &error)) {
        RTS_ERROR("networking: {}", error);
        return 1;
    }
    if (o.lagMs || o.lossPercent > 0) RTS_INFO("netplay: fake {} ms lag and {}% packet loss on every send", o.lagMs, o.lossPercent);
    std::vector<NetPlayer> players;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(o.timeoutSeconds);

    if (o.mode == NetplayOptions::Mode::Local || o.mode == NetplayOptions::Mode::Host) {
        NetPlayer host;
        host.transport = gnsListen(o.port, &error);
        if (!host.transport) {
            RTS_ERROR("networking: {}", error);
            return 1;
        }
        host.session = Session::host(*host.transport, PlayerSlot{"Host", 0, o.scenario.nations[0]}, baseSetup(o));
        host.useBot = o.bots;
        host.assetDir = o.assetDir;
        players.push_back(std::move(host));
        if (o.mode == NetplayOptions::Mode::Host) RTS_INFO("netplay: hosting on port {}, waiting for {} more player(s)", o.port, o.players - 1);
    } else {
        NetPlayer client;
        client.transport = gnsConnect(o.joinAddress, &error);
        if (!client.transport) {
            RTS_ERROR("networking: {}", error);
            return 1;
        }
        client.session = Session::join(*client.transport, PlayerSlot{"Headless", 0, o.scenario.nations[1]});
        client.useBot = o.bots;
        client.assetDir = o.assetDir;
        players.push_back(std::move(client));
    }
    if (o.mode == NetplayOptions::Mode::Local) {
        for (std::uint32_t i = 1; i < o.players; ++i) {
            NetPlayer c;
            c.transport = gnsConnect("127.0.0.1:" + std::to_string(o.port), &error);
            if (!c.transport) {
                RTS_ERROR("networking: {}", error);
                return 1;
            }
            c.session = Session::join(*c.transport, PlayerSlot{"Bot " + std::to_string(i), 0, o.scenario.nations[i % World::kMaxTeams]});
            c.assetDir = o.assetDir;
            players.push_back(std::move(c));
        }
    }

    const bool hosting = players[0].session->role() == Session::Role::Host;
    bool started = false;
    for (;;) {
        for (NetPlayer& p : players) p.frame(o.ticks, o.scenario.difficulty);
        Session& first = *players[0].session;
        if (hosting && !started && first.players().size() >= o.players) {
            // Let the connections settle so the measured ping is real, then go.
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            for (NetPlayer& p : players) p.session->update();
            first.start(o.delayTurns ? std::optional<std::uint32_t>(o.delayTurns) : std::nullopt);
            started = true;
        }
        const auto st = first.state();
        if (st == Session::State::Failed) {
            RTS_ERROR("netplay: {}", first.error());
            return 1;
        }
        if (hosting && (st == Session::State::Finished || st == Session::State::Desynced)) {
            // Give the clients a moment to hear the news and write their reports.
            for (int i = 0; i < 50; ++i) {
                for (NetPlayer& p : players) p.frame(o.ticks, o.scenario.difficulty);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return finishHost(players[0], o);
        }
        if (!hosting && (st == Session::State::Finished || st == Session::State::Desynced)) {
            RTS_INFO("netplay: {} at tick {}", st == Session::State::Finished ? "finished" : "DESYNC",
                     players[0].world ? players[0].world->tick() : 0);
            return st == Session::State::Finished ? 0 : 1;
        }
        if (std::chrono::steady_clock::now() > deadline) {
            RTS_ERROR("netplay: timed out after {} s (tick {})", o.timeoutSeconds, players[0].world ? players[0].world->tick() : 0);
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

}  // namespace rts
