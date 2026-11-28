#pragma once

// The deterministic simulation. Runs at a fixed 20 ticks per second and only
// changes through Commands, so two Worlds fed the same commands stay identical.

#include <cstdint>
#include <map>
#include <vector>

#include <entt/entity/registry.hpp>

#include "rts/core/fixed.hpp"
#include "rts/core/rng.hpp"
#include "rts/sim/command.hpp"
#include "rts/sim/components.hpp"
#include "rts/sim/flowfield.hpp"
#include "rts/sim/fog.hpp"
#include "rts/sim/map.hpp"

namespace rts::sim {

struct WorldConfig {
    std::uint64_t seed = 1;
    MapDesc map{};
    std::uint32_t teams = 2;
};

struct UnitSpawn {
    TeamId team = 0;
    FVec2 pos;
    std::uint16_t kind = 0;
    Mobility mobility{};
    Fixed visionRange = 60_fx;
};

class World {
public:
    static constexpr std::uint32_t kTicksPerSecond = 20;
    static constexpr Fixed kDt = Fixed::fromRatio(1, kTicksPerSecond);

    explicit World(const WorldConfig& config);

    const WorldConfig& config() const { return config_; }
    const Map& map() const { return map_; }
    const FogOfWar& fog() const { return fog_; }
    entt::registry& registry() { return registry_; }
    const entt::registry& registry() const { return registry_; }

    entt::entity spawnUnit(const UnitSpawn& spawn);

    // Queues a command. Returns false if its tick has already been simulated.
    bool schedule(Command command);

    // Advances the simulation by one tick.
    void step();

    // Number of ticks simulated so far. The next step() runs tick `tick()`.
    std::uint32_t tick() const { return tick_; }
    // Checksum taken at the end of the most recent step().
    std::uint64_t lastChecksum() const { return lastChecksum_; }
    std::uint64_t computeChecksum() const;

    static std::uint32_t idOf(entt::entity e) { return static_cast<std::uint32_t>(entt::to_integral(e)); }
    static entt::entity entityOf(std::uint32_t id) { return static_cast<entt::entity>(id); }

private:
    void executeCommands();
    void executeMove(const Command& c);
    void executeStop(const Command& c);
    void movementSystem();
    void fogSystem();

    WorldConfig config_;
    Map map_;
    FogOfWar fog_;
    entt::registry registry_;
    Rng rng_;
    FlowFieldCache flowFields_;
    std::map<std::uint32_t, std::vector<Command>> pending_;
    std::uint32_t tick_ = 0;
    std::uint64_t lastChecksum_ = 0;

    // Scratch buffers reused every tick.
    struct MoveScratch {
        entt::entity e;
        FVec2 newPos;
        FVec2 push;
        Fixed radius;
        MoveLayer layer;
    };
    std::vector<MoveScratch> scratch_;
    std::vector<std::int32_t> cellHead_;
    std::vector<std::int32_t> cellNext_;
};

}  // namespace rts::sim
