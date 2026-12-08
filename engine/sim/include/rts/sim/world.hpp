#pragma once

// The deterministic simulation. Runs at a fixed 20 ticks per second and only
// changes through Commands, so two Worlds fed the same commands stay identical.

#include <array>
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
    FVec2 facing{0_fx, 1_fx};
};

// Things that happened during the last tick, for sound and visual effects only. The client
// reads them after step(); they never feed back into the simulation or its checksum.
struct SimEvent {
    enum class Type : std::uint8_t { Fire, Impact, Death };
    Type type = Type::Fire;
    FVec2 pos;
    TeamId team = 0;
    std::uint16_t kind = 0;    // unit kind (shooter for Fire/Impact, victim for Death)
    std::uint8_t weapon = 0;
    bool hit = false;          // Impact: the shot struck its target
};

class World {
public:
    static constexpr std::uint32_t kTicksPerSecond = 20;
    static constexpr std::uint32_t kMaxTeams = 8;
    static constexpr Fixed kDt = Fixed::fromRatio(1, kTicksPerSecond);

    explicit World(const WorldConfig& config);

    const WorldConfig& config() const { return config_; }
    const Map& map() const { return map_; }
    const FogOfWar& fog() const { return fog_; }
    entt::registry& registry() { return registry_; }
    const entt::registry& registry() const { return registry_; }

    // Creates a unit with the stats from its UnitDef.
    entt::entity spawnUnit(const UnitSpawn& spawn);

    // The Unit Autonomy setting of a team (changed with SetAutonomy commands).
    Autonomy autonomy(TeamId team) const { return autonomy_[team % kMaxTeams]; }
    // Match setup, before the first tick: how a team's soldiers think. `thinkTicks` is the time
    // between decisions (computer opponents on Easy react slower, on Hard faster).
    void setSoldierProfile(TeamId team, Autonomy autonomy, std::uint8_t thinkTicks);

    // Effects of the last step() (shots, impacts, deaths). Cleared at the start of every step.
    const std::vector<SimEvent>& events() const { return events_; }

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
    void executeAttack(const Command& c);
    void executeAttackGround(const Command& c);
    void executeSetAutonomy(const Command& c);
    void executeSetStance(const Command& c);
    // Gives `units` (already checked to belong to the player) formation slots around `target`.
    void orderMove(const std::vector<entt::entity>& units, FVec2 target, bool attackMove);
    std::vector<entt::entity> ownedUnits(const Command& c) const;

    void buildCombatGrid();
    void targetingSystem();
    void attackOrderSystem();
    void soldierAiSystem();
    void decide(entt::entity e, Soldier& soldier);
    // Effects of incoming fire landing at `at` on soldiers of teams other than `shooterTeam`.
    void suppress(FVec2 at, Fixed radius, TeamId shooterTeam, Fixed amount);
    void moraleShock(FVec2 at, TeamId team, Fixed amount);
    void movementSystem();
    void weaponSystem();
    void projectileSystem();
    // Multiplier (0..1) on hit chance and blast damage against `e`: soldiers in cover or prone are harder to hurt.
    Fixed protection(entt::entity e) const;
    void applyDamage(entt::entity target, std::int32_t damage, DamageType type);
    void deathSystem();
    void fogSystem();

    // Is `e` a live unit that `team` may shoot at with this weapon from `from` right now?
    bool canEngage(TeamId team, FVec2 from, const WeaponDef& w, std::uint32_t targetId, bool explicitOrder) const;
    std::uint32_t findTarget(TeamId team, FVec2 from, const WeaponDef& w) const;

    WorldConfig config_;
    Map map_;
    FogOfWar fog_;
    entt::registry registry_;
    Rng rng_;
    FlowFieldCache flowFields_;
    std::map<std::uint32_t, std::vector<Command>> pending_;
    std::uint32_t tick_ = 0;
    std::uint64_t lastChecksum_ = 0;
    std::vector<SimEvent> events_;

    // Every live unit, bucketed on a coarse grid each tick for range queries.
    struct Combatant {
        entt::entity e;
        FVec2 pos;
        TeamId team;
        ArmorClass armor;
    };
    static constexpr std::int32_t kBucketCells = 4;  // bucket edge in map cells
    std::vector<Combatant> combatants_;
    std::vector<std::int32_t> bucketHead_;
    std::vector<std::int32_t> bucketNext_;
    std::int32_t bucketsX_ = 0;
    std::int32_t bucketsY_ = 0;
    std::vector<entt::entity> dead_;
    std::array<Autonomy, kMaxTeams> autonomy_{};
    std::array<std::uint8_t, kMaxTeams> thinkTicks_{};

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
