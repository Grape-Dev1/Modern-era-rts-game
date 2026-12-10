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

// Computer opponent strength.
enum class AiDifficulty : std::uint8_t { None = 0, Easy = 1, Normal = 2, Hard = 3, Brutal = 4 };

// Per-player economy and match state.
struct PlayerState {
    std::int32_t supply = 0;      // in hundredths, so income per tick stays a whole number
    std::int32_t income = 0;      // hundredths per tick, recomputed every tick
    bool defeated = false;
    Nation nation = Nation::Varkov;
    std::uint8_t alliance = 0;    // teams in the same alliance share vision and win together
    std::int32_t supplyWhole() const { return supply / 100; }
    std::int32_t incomePerSecond() const { return income * 20 / 100; }
};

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

    // Economy and match.
    const PlayerState& player(TeamId team) const { return players_[team % kMaxTeams]; }
    void setSupply(TeamId team, std::int32_t whole) { players_[team % kMaxTeams].supply = whole * 100; }
    // Match setup: which nation a team plays. It decides what the team can build and train.
    void setNation(TeamId team, Nation nation) { players_[team % kMaxTeams].nation = nation; }
    Nation nation(TeamId team) const { return players_[team % kMaxTeams].nation; }
    // Match setup: which side a team is on. By default every team is its own alliance
    // (free for all); allies share vision, never shoot each other and win together.
    void setAlliance(TeamId team, std::uint8_t alliance) { players_[team % kMaxTeams].alliance = alliance; }
    std::uint8_t alliance(TeamId team) const { return players_[team % kMaxTeams].alliance; }
    bool allied(TeamId a, TeamId b) const { return alliance(a) == alliance(b); }
    bool hostile(TeamId a, TeamId b) const { return alliance(a) != alliance(b); }
    // Can `team` start a building of `kind` centred here? Checks ground, overlap and base range.
    bool canPlaceBuilding(TeamId team, std::uint16_t kind, FVec2 centre) const;
    // Snaps a building centre to the cell grid the way placement does.
    FVec2 snapBuilding(std::uint16_t kind, FVec2 centre) const;
    entt::entity spawnBuilding(TeamId team, std::uint16_t kind, FVec2 centre, bool complete);
    entt::entity spawnCapturePoint(FVec2 pos);
    // The winning alliance once every other alliance has lost all its headquarters, else
    // kNoWinner. (With no alliances set up, alliance numbers are team numbers.)
    static constexpr TeamId kNoWinner = 0xFF;
    TeamId winner() const { return winner_; }
    bool won(TeamId team) const { return winner_ != kNoWinner && alliance(team) == winner_; }
    // Enables victory checks (a skirmish). Plain battles never end.
    void setVictoryEnabled(bool on) { victoryEnabled_ = on; }

    static constexpr Fixed kBuildRange = 70_fx;
    static constexpr std::int32_t kShoreReach = 6;  // a dock needs navigable water within this many cells (past the bank)  // new buildings go within this of an existing one
    static constexpr std::int32_t kHqIncome = 15;     // hundredths per tick: 3 supply per second
    static constexpr std::int32_t kPointIncome = 10;  // 2 supply per second per captured point
    static constexpr Fixed kCaptureRadius = 15_fx;

    // Makes `team` a computer player. Its soldiers' autonomy and reaction speed follow the
    // difficulty too. Call during match setup.
    void addComputerPlayer(TeamId team, AiDifficulty difficulty);
    AiDifficulty computerDifficulty(TeamId team) const;

    // What a computer player remembers between thinks.
    struct AiBrain {
        TeamId team = 0;
        AiDifficulty difficulty = AiDifficulty::Normal;
        std::uint32_t nextThink = 0;
        std::uint32_t waves = 0;       // attack waves sent so far
        std::uint32_t lastWaveTick = 0;
        bool seenAir = false;          // enemy aircraft spotted at some point: buy anti-air
    };
    // A computer player that runs outside the simulation, like a human at a keyboard (for
    // example a headless network player). It reads the world the same way the built-in computer
    // does, but returns its orders instead of executing them, so they can be sent over the
    // network like anyone else's. Returns nothing until the brain's next think is due.
    std::vector<Command> botThink(AiBrain& brain);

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
    void executeBuild(const Command& c);
    void executeTrain(const Command& c);
    void executeSetRally(const Command& c);
    void executeCancelTrain(const Command& c);
    void executeBoard(const Command& c);
    void executeUnload(const Command& c);
    void transportSystem();
    std::vector<entt::entity> ownedBuildings(const Command& c) const;
    void setFootprint(FVec2 centre, std::int32_t footprint, bool occupied);
    // Gives `units` (already checked to belong to the player) formation slots around `target`.
    void orderMove(const std::vector<entt::entity>& units, FVec2 target, bool attackMove);
    std::vector<entt::entity> ownedUnits(const Command& c) const;

    void buildCombatGrid();
    void targetingSystem();
    void attackOrderSystem();
    void airSystem();
    // Nearest complete airfield (or other `homeKind` building) of `team`, or entt::null.
    entt::entity findAirBase(TeamId team, std::uint16_t homeKind, FVec2 from) const;
    // Aircraft in flight are only hit by weapons that can reach them; parked jets are soft targets.
    bool airborne(entt::entity e) const;
    ArmorClass armorOf(entt::entity e) const;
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
    void constructionSystem();
    void productionSystem();
    void captureSystem();
    void economySystem();
    void aiSystem();
    void think(AiBrain& brain);
    void issue(Command c);  // a command from inside the simulation (computer players)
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
        bool air;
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
    std::array<PlayerState, kMaxTeams> players_{};
    bool victoryEnabled_ = false;
    std::vector<AiBrain> brains_;
    std::vector<Command>* commandSink_ = nullptr;  // set while a bot outside the simulation thinks
    TeamId winner_ = kNoWinner;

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
