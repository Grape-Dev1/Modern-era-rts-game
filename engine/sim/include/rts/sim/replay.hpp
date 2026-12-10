#pragma once

// A replay is the world setup plus every command, with the checksum after each
// tick. Playing it back must reproduce every checksum exactly.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "rts/sim/command.hpp"
#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

namespace rts::sim {

struct Replay {
    static constexpr std::uint32_t kVersion = 7;  // 2: combat commands, 3: autonomy and stance, 4: bases and skirmish mode, 5: maps and computer players, 6: aircraft, 7: alliances, 8 teams, imported maps

    WorldConfig world{};
    ScenarioDesc scenario{};
    std::vector<Command> commands;
    std::vector<std::uint64_t> checksums;  // checksums[t] = World::lastChecksum() after tick t

    std::vector<std::byte> serialize() const;
    static std::optional<Replay> deserialize(const std::vector<std::byte>& bytes);

    bool save(const std::string& path) const;
    static std::optional<Replay> load(const std::string& path);
};

// Records commands and checksums while a match runs.
class ReplayRecorder {
public:
    ReplayRecorder(const WorldConfig& world, const ScenarioDesc& scenario) {
        replay_.world = world;
        replay_.scenario = scenario;
    }
    void recordCommand(const Command& c) { replay_.commands.push_back(c); }
    void recordTick(std::uint64_t checksum) { replay_.checksums.push_back(checksum); }
    const Replay& replay() const { return replay_; }

private:
    Replay replay_;
};

struct VerifyResult {
    bool ok = true;
    std::uint32_t ticks = 0;
    std::uint32_t firstMismatchTick = 0;
};

// Re-simulates a replay from scratch and compares every tick's checksum.
VerifyResult verifyReplay(const Replay& replay);

}  // namespace rts::sim
