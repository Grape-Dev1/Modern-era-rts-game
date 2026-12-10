#pragma once

// Test scenarios used by the prototype client, the headless runner and the tests.

#include <array>
#include <cstdint>
#include <vector>

#include "rts/core/rng.hpp"
#include "rts/sim/command.hpp"
#include "rts/sim/units.hpp"
#include "rts/sim/world.hpp"

namespace rts::sim {

enum class ScenarioMode : std::uint8_t {
    Battle = 0,    // two big armies, no bases: soak and determinism tests
    Skirmish = 1,  // headquarters, a few starting units, supply points; destroy the enemy HQ to win
    AirShow = 2,   // air test: team 0's jets and helicopters attack team 1's armour and anti-air
};

struct ScenarioDesc {
    std::uint32_t unitsPerTeam = 500;  // Battle only
    std::uint64_t seed = 7;
    ScenarioMode mode = ScenarioMode::Battle;
    std::uint8_t computerTeams = 0;  // Skirmish: bit per team played by the computer
    AiDifficulty difficulty = AiDifficulty::Normal;
    std::array<Nation, World::kMaxTeams> nations{};  // Skirmish: per team (Varkov unless set)
    // Skirmish: which side each team is on. Teams with the same number are allies. The default
    // (every team its own number) is a free-for-all.
    std::array<std::uint8_t, World::kMaxTeams> alliances{0, 1, 2, 3, 4, 5, 6, 7};
};

// Sets up the match. Deterministic for a given desc.
void spawnScenario(World& world, const ScenarioDesc& desc);

// Skirmish start: supply, headquarters, starting squad, supply points.
inline constexpr std::int32_t kStartingSupply = 800;

// The centre of a spot near `near` where a building of `kind` fits, searching outward.
FVec2 findBuildingSpot(const World& world, std::uint16_t kind, FVec2 near, std::int32_t maxRadiusCells = 40);

// Generates random move orders for every team, for soak and determinism testing.
class ScriptedOrders {
public:
    explicit ScriptedOrders(std::uint64_t seed, std::uint32_t intervalTicks = 40) : rng_(seed), interval_(intervalTicks) {}

    // Commands to schedule after `world` has simulated `world.tick()` ticks.
    std::vector<Command> generate(const World& world);

private:
    Rng rng_;
    std::uint32_t interval_;
};

}  // namespace rts::sim
