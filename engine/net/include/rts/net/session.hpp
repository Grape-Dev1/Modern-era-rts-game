#pragma once

// A multiplayer match from one player's side: the lobby, then lockstep turns.
//
// Each frame: update(); then, while canStep(world), beforeStep(world), world.step(),
// afterStep(world). Local orders go through submit(), never straight into the world, so they
// run on every machine on the same tick.

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "rts/net/protocol.hpp"
#include "rts/net/transport.hpp"

namespace rts::net {

class Session {
public:
    enum class Role : std::uint8_t { Host, Client };
    enum class State : std::uint8_t {
        Joining,   // client: waiting for the host to answer
        Lobby,     // waiting for the host to start
        Running,   // the match is on
        Desynced,  // two players' simulations disagreed; the match is stopped
        Failed,    // lost the connection or was turned away (see error())
        Finished,  // everyone has finished the match
    };

    static constexpr std::uint32_t kChecksumInterval = 20;  // ticks between checksum reports (one second)
    static constexpr std::size_t kMaxPlayers = 8;

    // The host's side. `base` is the match to play (map, seed, mode); start() fills in the rest.
    static std::unique_ptr<Session> host(Transport& transport, PlayerSlot self, MatchSetup base);
    // A client's side, already connecting to the host through `transport`.
    static std::unique_ptr<Session> join(Transport& transport, PlayerSlot self);

    Role role() const { return role_; }
    State state() const { return state_; }
    const std::string& error() const { return error_; }
    // Something to tell the player that doesn't stop the match ("Sam left the match").
    const std::string& notice() const { return notice_; }

    // Reads the network. Call every frame, also after the match has ended.
    void update();

    // ---- Lobby
    // Players in the lobby so far, in slot order (the host is slot 0).
    const std::vector<PlayerSlot>& players() const { return slots_; }
    // The match being set up (map, number of teams, each team's side) with the players in
    // setup().slots. Each player who joins gets a free team on the side with fewer players;
    // when no team is free they watch.
    // Asks for a team (or kSpectator) and a nation. The host decides: a team someone else
    // plays is refused, the nation is always taken.
    void choose(std::uint8_t team, sim::Nation nation);
    // Host: changes the map, teams or sides before the start. Players whose team no longer
    // exists are moved to a free one.
    void configure(const sim::WorldConfig& world, const sim::ScenarioDesc& scenario);
    // Host: starts the match with everyone in the lobby. Teams nobody plays go to the
    // computer. The input delay is chosen from the slowest player's ping, unless
    // `fixedDelayTurns` is given (tests that must replay the same on every run).
    void start(std::optional<std::uint32_t> fixedDelayTurns = std::nullopt);

    // ---- Match
    const MatchSetup& setup() const { return setup_; }
    std::uint8_t localSlot() const { return localSlot_; }
    // The local player's team, or kSpectator.
    std::uint8_t localTeam() const;
    // A local order. It runs setup().delayTurns turns from now, on every machine.
    void submit(sim::Command c);
    // Can the world's next tick be simulated? False while waiting for a turn to arrive.
    bool canStep(const sim::World& world) const;
    void beforeStep(sim::World& world);
    void afterStep(const sim::World& world);
    // Tells everyone this player has stopped simulating: the match is over, or (`quitting`)
    // the player is leaving early. When the host quits, the match ends for everyone.
    void finish(const sim::World& world, bool quitting = false);

    // Every command executed so far, for a replay or a desync report.
    const std::vector<sim::Command>& executed() const { return executed_; }
    std::optional<msg::Desync> desync() const { return desync_; }
    // Host: final checksums reported by each slot (with Bye), and whether they all agree.
    const std::map<std::uint8_t, msg::Bye>& finals() const { return finals_; }
    bool finalsAgree() const;
    // Milliseconds of round trip to the slowest player (host) or to the host (client).
    int worstPingMs() const;

private:
    Session(Transport& transport, Role role, PlayerSlot self);
    void send(PeerId peer, const Message& m);
    void broadcast(const Message& m);
    void onHostMessage(PeerId peer, Message m);
    void onClientMessage(Message m);
    std::uint8_t freeTeam(std::size_t forSlot) const;
    void applyChoice(std::size_t slot, std::uint8_t team, sim::Nation nation);
    void sendLobby();
    void hostCollect(std::uint8_t slot, std::uint32_t turn, std::vector<sim::Command> cmds);
    void hostChecksum(std::uint8_t slot, std::uint32_t tick, std::uint64_t value);
    void hostTrySendTurns();
    void hostBye(std::uint8_t slot, msg::Bye bye, bool quitting = false);
    void fail(std::string why);

    Transport& transport_;
    Role role_;
    State state_ = State::Joining;
    std::string error_;
    std::string notice_;
    PlayerSlot self_;
    MatchSetup setup_;
    std::vector<PlayerSlot> slots_;
    std::uint8_t localSlot_ = 0;

    // Host: which peer plays each slot (slot 0 is the host itself), and who is still here.
    std::vector<PeerId> peerOfSlot_;
    std::vector<bool> live_;
    std::map<std::uint32_t, std::vector<std::optional<std::vector<sim::Command>>>> collecting_;
    std::uint32_t nextTurnToSend_ = 0;
    std::map<std::uint32_t, std::pair<std::uint64_t, std::uint8_t>> checksums_;  // tick -> first value, reporter
    std::map<std::uint8_t, msg::Bye> finals_;

    std::map<std::uint32_t, std::vector<sim::Command>> turns_;  // arrived, not yet simulated
    std::vector<sim::Command> pendingLocal_;
    std::vector<sim::Command> executed_;
    std::optional<msg::Desync> desync_;
    bool finished_ = false;
};

}  // namespace rts::net
