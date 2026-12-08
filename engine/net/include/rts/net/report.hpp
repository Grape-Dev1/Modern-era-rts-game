#pragma once

// What a player saves when a multiplayer match goes wrong, so the bug can be found later: a
// replay of the match so far, and a readable dump of every unit in this player's world.

#include <cstdint>
#include <string>
#include <vector>

#include "rts/net/session.hpp"
#include "rts/sim/replay.hpp"

namespace rts::net {

// The match as a replay: setup, every executed command, and this player's checksums.
sim::Replay matchReplay(const Session& session, const std::vector<std::uint64_t>& checksums);

// Writes `<prefix>.rtsreplay` and `<prefix>.txt`. Returns the paths written (empty on failure).
std::vector<std::string> writeDesyncReport(const Session& session, const sim::World& world,
                                           const std::vector<std::uint64_t>& checksums, const std::string& prefix);

}  // namespace rts::net
