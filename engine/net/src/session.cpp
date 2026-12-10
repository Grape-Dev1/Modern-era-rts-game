#include "rts/net/session.hpp"

#include <algorithm>
#include <array>

#include "rts/core/log.hpp"

namespace rts::net {

Session::Session(Transport& transport, Role role, PlayerSlot self) : transport_(transport), role_(role), self_(std::move(self)) {}

std::unique_ptr<Session> Session::host(Transport& transport, PlayerSlot self, MatchSetup base) {
    std::unique_ptr<Session> s(new Session(transport, Role::Host, self));
    s->setup_ = std::move(base);
    s->state_ = State::Lobby;
    s->slots_.push_back(s->self_);
    s->peerOfSlot_.push_back(kHostPeer);
    s->live_.push_back(true);
    s->slots_[0].team = s->freeTeam(0);
    s->setup_.slots = s->slots_;
    return s;
}

std::unique_ptr<Session> Session::join(Transport& transport, PlayerSlot self) {
    std::unique_ptr<Session> s(new Session(transport, Role::Client, self));
    s->state_ = State::Joining;
    return s;
}

void Session::send(PeerId peer, const Message& m) {
    const auto bytes = encode(m);
    transport_.send(peer, bytes);
}

void Session::broadcast(const Message& m) {
    const auto bytes = encode(m);
    for (std::size_t i = 1; i < peerOfSlot_.size(); ++i)
        if (live_[i]) transport_.send(peerOfSlot_[i], bytes);
}

void Session::fail(std::string why) {
    if (state_ == State::Failed) return;
    RTS_WARN("network: {}", why);
    error_ = std::move(why);
    state_ = State::Failed;
}

std::uint8_t Session::localTeam() const {
    return localSlot_ < setup_.slots.size() ? setup_.slots[localSlot_].team : kSpectator;
}

int Session::worstPingMs() const {
    if (role_ == Role::Client) return transport_.pingMs(kHostPeer);
    int worst = 0;
    for (std::size_t i = 1; i < peerOfSlot_.size(); ++i)
        if (live_[i]) worst = std::max(worst, transport_.pingMs(peerOfSlot_[i]));
    return worst;
}

void Session::update() {
    std::vector<TransportEvent> events;
    transport_.poll(events);
    for (TransportEvent& e : events) {
        if (role_ == Role::Host) {
            if (e.kind == TransportEvent::Kind::Disconnected) {
                for (std::size_t i = 1; i < peerOfSlot_.size(); ++i) {
                    if (peerOfSlot_[i] != e.peer || !live_[i]) continue;
                    live_[i] = false;
                    RTS_INFO("network: {} left", slots_[i].name);
                    if (state_ == State::Lobby) {
                        // Before the start, the slot simply goes away.
                        slots_.erase(slots_.begin() + static_cast<std::ptrdiff_t>(i));
                        peerOfSlot_.erase(peerOfSlot_.begin() + static_cast<std::ptrdiff_t>(i));
                        live_.erase(live_.begin() + static_cast<std::ptrdiff_t>(i));
                        sendLobby();  // also tells the players after it their new slot numbers
                    } else if (!finals_.count(static_cast<std::uint8_t>(i))) {
                        notice_ = slots_[i].name + " left the match";
                        hostBye(static_cast<std::uint8_t>(i), msg::Bye{0, 0});  // gone without finishing: stop waiting for them
                        finals_.erase(static_cast<std::uint8_t>(i));
                    }
                    break;
                }
            } else if (e.kind == TransportEvent::Kind::Data) {
                if (auto m = decode(e.data)) onHostMessage(e.peer, std::move(*m));
                else transport_.close(e.peer);  // garbage: hang up
            }
        } else {
            if (e.kind == TransportEvent::Kind::Connected) {
                send(kHostPeer, msg::Hello{kProtocolVersion, self_.name, self_.nation});
            } else if (e.kind == TransportEvent::Kind::Disconnected) {
                if (finished_ || state_ == State::Finished) state_ = State::Finished;
                else if (!notice_.empty()) state_ = State::Finished;  // the host said goodbye first
                else if (state_ != State::Desynced) fail("lost the connection to the host");
            } else if (auto m = decode(e.data)) {
                onClientMessage(std::move(*m));
            } else {
                fail("the host sent a message this version cannot read");
            }
        }
    }
    if (role_ == Role::Host) hostTrySendTurns();
}

// ---- Host

void Session::onHostMessage(PeerId peer, Message m) {
    std::uint8_t slot = 0xFF;
    for (std::size_t i = 1; i < peerOfSlot_.size(); ++i)
        if (peerOfSlot_[i] == peer && live_[i]) slot = static_cast<std::uint8_t>(i);

    if (auto* hello = std::get_if<msg::Hello>(&m)) {
        if (slot != 0xFF) return;
        if (hello->version != kProtocolVersion) {
            send(peer, msg::Reject{"different game version"});
            transport_.close(peer);
        } else if (state_ != State::Lobby) {
            send(peer, msg::Reject{"the match has already started"});
            transport_.close(peer);
        } else if (slots_.size() >= kMaxPlayers) {
            send(peer, msg::Reject{"the match is full"});
            transport_.close(peer);
        } else {
            slots_.push_back(PlayerSlot{hello->name.empty() ? "Player" : hello->name, kSpectator, hello->nation});
            slots_.back().team = freeTeam(slots_.size() - 1);
            peerOfSlot_.push_back(peer);
            live_.push_back(true);
            RTS_INFO("network: {} joined", slots_.back().name);
            send(peer, msg::Welcome{static_cast<std::uint8_t>(slots_.size() - 1)});
            sendLobby();
        }
        return;
    }
    if (slot == 0xFF) return;  // not one of ours
    if (auto* ch = std::get_if<msg::Choose>(&m)) {
        if (state_ == State::Lobby) applyChoice(slot, ch->team, ch->nation);
        return;
    }
    if (auto* c = std::get_if<msg::Commands>(&m)) hostCollect(slot, c->turn, std::move(c->commands));
    else if (auto* cs = std::get_if<msg::Checksum>(&m)) hostChecksum(slot, cs->tick, cs->value);
    else if (auto* bye = std::get_if<msg::Bye>(&m)) hostBye(slot, *bye);
}

std::uint8_t Session::freeTeam(std::size_t forSlot) const {
    const std::uint32_t teams = std::min<std::uint32_t>(setup_.world.teams, sim::World::kMaxTeams);
    std::array<int, 256> humansOnSide{};
    std::uint32_t taken = 0;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (i == forSlot || slots_[i].team >= teams) continue;
        taken |= 1u << slots_[i].team;
        ++humansOnSide[setup_.scenario.alliances[slots_[i].team]];
    }
    // The side with the fewest players, then the lowest team on it.
    std::uint8_t best = kSpectator;
    for (std::uint32_t t = 0; t < teams; ++t) {
        if (taken & (1u << t)) continue;
        if (best == kSpectator || humansOnSide[setup_.scenario.alliances[t]] < humansOnSide[setup_.scenario.alliances[best]])
            best = static_cast<std::uint8_t>(t);
    }
    return best;
}

void Session::applyChoice(std::size_t slot, std::uint8_t team, sim::Nation nation) {
    if (slot >= slots_.size()) return;
    slots_[slot].nation = nation;
    bool ok = team == kSpectator || team < setup_.world.teams;
    for (std::size_t i = 0; i < slots_.size() && ok; ++i)
        if (i != slot && slots_[i].team == team && team != kSpectator) ok = false;
    if (ok) slots_[slot].team = team;
    sendLobby();
}

void Session::choose(std::uint8_t team, sim::Nation nation) {
    if (state_ != State::Lobby) return;
    if (role_ == Role::Host) applyChoice(0, team, nation);
    else send(kHostPeer, msg::Choose{team, nation});
}

void Session::configure(const sim::WorldConfig& world, const sim::ScenarioDesc& scenario) {
    if (role_ != Role::Host || state_ != State::Lobby) return;
    setup_.world = world;
    setup_.scenario = scenario;
    for (std::size_t i = 0; i < slots_.size(); ++i)
        if (slots_[i].team != kSpectator && slots_[i].team >= world.teams) slots_[i].team = kSpectator;
    for (std::size_t i = 0; i < slots_.size(); ++i)
        if (slots_[i].team == kSpectator) slots_[i].team = freeTeam(i);
    sendLobby();
}

void Session::sendLobby() {
    setup_.slots = slots_;
    for (std::size_t i = 1; i < peerOfSlot_.size(); ++i)
        if (live_[i]) send(peerOfSlot_[i], msg::Lobby{setup_, static_cast<std::uint8_t>(i)});
}

void Session::start(std::optional<std::uint32_t> fixedDelayTurns) {
    if (role_ != Role::Host || state_ != State::Lobby) return;
    const std::uint32_t teams = setup_.world.teams;
    std::uint8_t humans = 0;
    for (const PlayerSlot& s : slots_) {
        if (s.team >= teams) continue;
        humans |= static_cast<std::uint8_t>(1u << s.team);
        setup_.scenario.nations[s.team] = s.nation;
    }
    // Teams nobody plays are played by the computer.
    setup_.scenario.computerTeams = static_cast<std::uint8_t>(((1u << teams) - 1u) & ~static_cast<std::uint32_t>(humans));
    // Enough delay that a command reaches the host and comes back before its turn runs.
    const int ping = worstPingMs();
    const int turnMs = static_cast<int>(setup_.turnTicks) * 50;
    setup_.delayTurns = fixedDelayTurns ? std::clamp<std::uint32_t>(*fixedDelayTurns, 1, 50)
                                        : static_cast<std::uint32_t>(std::clamp((ping + 150 + turnMs - 1) / turnMs, 2, 12));
    setup_.slots = slots_;
    state_ = State::Running;
    collecting_.clear();
    nextTurnToSend_ = setup_.delayTurns;
    RTS_INFO("network: match starts with {} players, {} ms input delay", slots_.size(), setup_.delayTurns * static_cast<std::uint32_t>(turnMs));
    broadcast(msg::Start{setup_});
}

void Session::hostCollect(std::uint8_t slot, std::uint32_t turn, std::vector<sim::Command> cmds) {
    if (state_ != State::Running || turn < nextTurnToSend_) return;
    auto& entry = collecting_[turn];
    entry.resize(slots_.size());
    entry[slot] = std::move(cmds);
}

void Session::hostTrySendTurns() {
    if (state_ != State::Running && state_ != State::Finished) return;
    for (;;) {
        auto it = collecting_.find(nextTurnToSend_);
        if (it == collecting_.end()) return;
        auto& entry = it->second;
        entry.resize(slots_.size());
        bool complete = true;
        for (std::size_t i = 0; i < slots_.size(); ++i)
            if (live_[i] && !finals_.count(static_cast<std::uint8_t>(i)) && !entry[i]) complete = false;
        if (!complete) return;
        msg::Turn t;
        t.turn = nextTurnToSend_;
        for (std::size_t i = 0; i < slots_.size(); ++i) {
            if (!entry[i] || setup_.slots[i].team == kSpectator) continue;
            for (sim::Command& c : *entry[i]) {
                c.player = setup_.slots[i].team;  // nobody gives orders to someone else's army
                c.tick = t.turn * setup_.turnTicks;
                t.commands.push_back(std::move(c));
            }
        }
        broadcast(t);
        turns_[t.turn] = std::move(t.commands);
        collecting_.erase(it);
        ++nextTurnToSend_;
    }
}

void Session::hostChecksum(std::uint8_t slot, std::uint32_t tick, std::uint64_t value) {
    if (state_ != State::Running) return;
    auto [it, inserted] = checksums_.try_emplace(tick, value, slot);
    if (inserted || it->second.first == value) return;
    desync_ = msg::Desync{tick, it->second.second, slot};
    RTS_ERROR("network: desync at tick {} between {} and {}", tick, slots_[it->second.second].name, slots_[slot].name);
    broadcast(*desync_);
    state_ = State::Desynced;
}

void Session::hostBye(std::uint8_t slot, msg::Bye bye, bool quitting) {
    finals_[slot] = bye;
    if (quitting && slot == localSlot_ && state_ == State::Running) {
        // The host stopping ends the match for everyone still playing.
        bool othersDone = true;
        for (std::size_t i = 1; i < slots_.size(); ++i)
            if (live_[i] && !finals_.count(static_cast<std::uint8_t>(i))) othersDone = false;
        if (!othersDone) broadcast(bye);
    }
    if (bye.tick != 0) hostChecksum(slot, bye.tick, bye.finalChecksum);
    bool all = true;
    for (std::size_t i = 0; i < slots_.size(); ++i)
        if (live_[i] && !finals_.count(static_cast<std::uint8_t>(i))) all = false;
    if (all && state_ == State::Running) {
        state_ = State::Finished;
        for (std::size_t i = 1; i < peerOfSlot_.size(); ++i)
            if (live_[i]) transport_.close(peerOfSlot_[i]);
    }
}

bool Session::finalsAgree() const {
    std::optional<std::pair<std::uint32_t, std::uint64_t>> first;
    for (const auto& [slot, bye] : finals_) {
        if (bye.tick == 0) continue;  // left early
        if (!first) first = {bye.tick, bye.finalChecksum};
        else if (first->first != bye.tick || first->second != bye.finalChecksum) return false;
    }
    return first.has_value();
}

// ---- Client

void Session::onClientMessage(Message m) {
    if (auto* w = std::get_if<msg::Welcome>(&m)) {
        localSlot_ = w->slot;
        if (state_ == State::Joining) state_ = State::Lobby;
    } else if (auto* r = std::get_if<msg::Reject>(&m)) {
        fail("the host turned us away: " + r->reason);
    } else if (auto* l = std::get_if<msg::Lobby>(&m)) {
        if (state_ != State::Lobby) return;
        setup_ = l->setup;
        slots_ = setup_.slots;
        localSlot_ = l->you;
    } else if (auto* s = std::get_if<msg::Start>(&m)) {
        if (state_ != State::Lobby) return;
        setup_ = s->setup;
        slots_ = setup_.slots;
        state_ = State::Running;
    } else if (auto* t = std::get_if<msg::Turn>(&m)) {
        if (state_ == State::Running) turns_[t->turn] = std::move(t->commands);
    } else if (auto* d = std::get_if<msg::Desync>(&m)) {
        desync_ = *d;
        state_ = State::Desynced;
    } else if (std::get_if<msg::Bye>(&m)) {
        // The host has stopped (match over, or they quit): nothing more will come.
        if (state_ == State::Running) notice_ = (slots_.empty() ? std::string("The host") : slots_[0].name) + " left the match";
        state_ = State::Finished;
    }
}

// ---- Both

void Session::submit(sim::Command c) {
    if (state_ != State::Running || localTeam() == kSpectator) return;
    pendingLocal_.push_back(std::move(c));
}

bool Session::canStep(const sim::World& world) const {
    if (state_ != State::Running || finished_) return false;
    const std::uint32_t tick = world.tick();
    if (tick % setup_.turnTicks != 0) return true;
    const std::uint32_t turn = tick / setup_.turnTicks;
    return turn < setup_.delayTurns || turns_.count(turn) > 0;
}

void Session::beforeStep(sim::World& world) {
    const std::uint32_t tick = world.tick();
    if (tick % setup_.turnTicks != 0) return;
    const std::uint32_t turn = tick / setup_.turnTicks;
    // Our orders from the last turn go out for a future turn (an empty list still says "done").
    std::vector<sim::Command> mine = std::move(pendingLocal_);
    pendingLocal_.clear();
    if (role_ == Role::Host) hostCollect(localSlot_, turn + setup_.delayTurns, std::move(mine));
    else send(kHostPeer, msg::Commands{turn + setup_.delayTurns, std::move(mine)});
    if (role_ == Role::Host) hostTrySendTurns();

    auto it = turns_.find(turn);
    if (it == turns_.end()) return;  // one of the first, empty turns
    for (sim::Command& c : it->second) {
        executed_.push_back(c);
        world.schedule(std::move(c));
    }
    turns_.erase(it);
}

void Session::afterStep(const sim::World& world) {
    const std::uint32_t tick = world.tick() - 1;  // the tick just simulated
    if ((tick + 1) % kChecksumInterval != 0) return;
    if (role_ == Role::Host) hostChecksum(localSlot_, tick, world.lastChecksum());
    else send(kHostPeer, msg::Checksum{tick, world.lastChecksum()});
}

void Session::finish(const sim::World& world, bool quitting) {
    if (finished_) return;
    finished_ = true;
    const msg::Bye bye{world.tick() == 0 ? 0 : world.tick() - 1, world.lastChecksum()};
    if (role_ == Role::Host) hostBye(localSlot_, bye, quitting);
    else send(kHostPeer, bye);
}

}  // namespace rts::net
