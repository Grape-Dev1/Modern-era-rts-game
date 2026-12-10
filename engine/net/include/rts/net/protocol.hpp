#pragma once

// The messages players exchange. All little-endian, encoded with the simulation's ByteWriter.
//
// Host relay lockstep: every client sends the host its commands for a future turn; once the host
// has every player's commands for a turn it sends the whole turn to everyone (itself included).
// Nobody simulates a turn before it has arrived, so every machine runs the same commands on the
// same tick. Checksums go to the host, which stops the match if two players disagree.

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "rts/sim/command.hpp"
#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

namespace rts::net {

inline constexpr std::uint32_t kProtocolVersion = 2;
inline constexpr std::uint8_t kSpectator = 0xFF;  // a player slot that watches but has no army

struct PlayerSlot {
    std::string name;
    std::uint8_t team = 0;  // kSpectator for watchers
    sim::Nation nation = sim::Nation::Varkov;
    bool operator==(const PlayerSlot&) const = default;
};

// Everything needed to start the same match on every machine.
struct MatchSetup {
    sim::WorldConfig world{};
    sim::ScenarioDesc scenario{};
    std::uint32_t turnTicks = 2;   // simulation ticks per turn
    std::uint32_t delayTurns = 3;  // a command given during turn T runs at turn T + delayTurns
    std::vector<PlayerSlot> slots; // slot 0 is the host
};

namespace msg {
struct Hello { std::uint32_t version = kProtocolVersion; std::string name; sim::Nation nation = sim::Nation::Varkov; };
struct Welcome { std::uint8_t slot = 0; };
struct Reject { std::string reason; };
// The lobby as it stands (map, teams, sides, players in setup.slots), sent to each player with
// their own slot number. turnTicks and delayTurns are only decided at the start.
struct Lobby { MatchSetup setup; std::uint8_t you = 0; };
// A player asks the host for a team (or kSpectator) and a nation, in the lobby.
struct Choose { std::uint8_t team = 0; sim::Nation nation = sim::Nation::Varkov; };
struct Start { MatchSetup setup; };
struct Commands { std::uint32_t turn = 0; std::vector<sim::Command> commands; };  // one player's, client to host
struct Turn { std::uint32_t turn = 0; std::vector<sim::Command> commands; };      // everyone's, host to all
struct Checksum { std::uint32_t tick = 0; std::uint64_t value = 0; };
struct Desync { std::uint32_t tick = 0; std::uint8_t slotA = 0; std::uint8_t slotB = 0; };
struct Bye { std::uint32_t tick = 0; std::uint64_t finalChecksum = 0; };
}  // namespace msg

using Message = std::variant<msg::Hello, msg::Welcome, msg::Reject, msg::Lobby, msg::Start, msg::Commands, msg::Turn,
                             msg::Checksum, msg::Desync, msg::Bye, msg::Choose>;

std::vector<std::byte> encode(const Message& m);
std::optional<Message> decode(std::span<const std::byte> bytes);

}  // namespace rts::net
