#pragma once

// Test scenarios used by the prototype client, the headless runner and the tests.

#include <cstdint>
#include <vector>

#include "rts/core/rng.hpp"
#include "rts/sim/command.hpp"
#include "rts/sim/world.hpp"

namespace rts::sim {

enum UnitKindId : std::uint16_t {
    kInfantry = 0,
    kIfv = 1,
    kTank = 2,
};

struct ScenarioDesc {
    std::uint32_t unitsPerTeam = 500;
    std::uint64_t seed = 7;
};

// Spawns two armies in opposite corners of the map. Deterministic for a given desc.
void spawnScenario(World& world, const ScenarioDesc& desc);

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
