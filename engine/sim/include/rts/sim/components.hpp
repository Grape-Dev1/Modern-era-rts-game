#pragma once

// Simulation components. Plain data only; all logic lives in systems inside World.

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "rts/core/fixed.hpp"
#include "rts/sim/flowfield.hpp"
#include "rts/sim/map.hpp"
#include "rts/sim/units.hpp"

namespace rts::sim {

using TeamId = std::uint8_t;

// "No entity" for entity ids stored as plain integers (commands, targets).
inline constexpr std::uint32_t kNoEntity = 0xFFFFFFFFu;

struct Transform {
    FVec2 pos;
    FVec2 prevPos;          // position at the start of the last tick, for render interpolation
    FVec2 facing{1_fx, 0_fx};  // unit vector
};

struct Velocity {
    FVec2 v;
};

struct Mobility {
    Fixed maxSpeed = 8_fx;  // m/s
    Fixed accel = 16_fx;    // m/s^2
    Fixed radius = 1_fx;    // m, used for separation
    MoveLayer layer = MoveLayer::Land;
};

struct Owner {
    TeamId team = 0;
};

struct Vision {
    Fixed range = 60_fx;  // m
};

// Which unit definition this entity uses. Rendering looks up models by this id.
struct UnitKind {
    std::uint16_t id = 0;
};

struct MoveOrder {
    FVec2 slot;                                // this unit's own destination inside the formation
    FVec2 goal;                                // centre of the formation
    Fixed directRadius = 12_fx;                // steer straight to the slot once this close to the goal
    std::shared_ptr<const FlowField> field;    // shared by every unit in the same order
    Fixed bestDist = Fixed::max();
    std::uint16_t ticksWithoutProgress = 0;
};

// Set by attack-move orders: the unit stops to fight anything it meets, then carries on.
struct AttackMove {};

// Hit points. The unit is removed at the end of the tick its hp reaches zero.
struct Health {
    std::int32_t hp = 100;
    std::int32_t maxHp = 100;
};

// Weapon state: one entry per weapon in the unit's UnitDef.
struct Combat {
    std::array<std::uint16_t, kMaxWeapons> cooldown{};          // ticks until the weapon can fire again
    std::array<std::uint32_t, kMaxWeapons> target{kNoEntity, kNoEntity};
    bool engaged = false;    // some weapon has a target in range (attack-move and must-stop weapons halt)
    bool mustStop = false;   // a weapon that cannot fire on the move wants to fire
};

// An explicit attack order: chase a unit, or (artillery) shell a spot on the ground.
struct AttackOrder {
    std::uint32_t target = kNoEntity;
    FVec2 ground;
    bool groundOnly = false;
    std::uint16_t repathIn = 0;  // ticks until the chase path is refreshed
};

// A shell, rocket or bullet in flight. It already knows whether it hits: the roll happens when
// it is fired, so flight time only delays the damage.
struct Projectile {
    FVec2 from;
    FVec2 to;
    FVec2 pos;
    FVec2 prevPos;
    Fixed arcHeight;               // peak height above the straight line, for lobbed shells
    std::uint16_t ticksLeft = 1;
    std::uint16_t totalTicks = 1;
    std::uint32_t target = kNoEntity;  // takes the direct hit when `hits` is true
    bool hits = false;
    bool air = false;              // aimed at an aircraft in flight: its splash only touches aircraft
    TeamId team = 0;
    std::uint16_t shooterKind = 0;
    std::uint8_t weapon = 0;
};

// Flight state of a helicopter or jet.
//
// Helicopters move with ordinary MoveOrders and only use `landed`. Jets fly themselves: the air
// system turns the player's orders into a waypoint every tick (strike passes, patrol circles,
// the way home) and they never hover. A jet that has used its shots flies back to an airfield,
// lands and rearms before it can go out again.
struct Aircraft {
    std::uint8_t ammo = 0;               // shots left this trip (jets with sortieShots > 0)
    bool landed = false;
    bool returning = false;              // out of ammunition (or sent home): heading for an airfield
    bool hasAnchor = false;              // patrolling around `anchor`
    bool passing = false;                // strike run: flying past the target before turning back
    FVec2 anchor;
    FVec2 passPoint;
    FVec2 waypoint;                      // where a jet steers this tick
    std::uint32_t home = kNoEntity;      // airfield it belongs to
    std::uint16_t rearmLeft = 0;         // ticks until rearmed, while landed
};

// A base building. Under construction until `progress` reaches the kind's buildTicks.
struct Building {
    std::uint16_t progress = 0;
    bool complete = false;
    std::vector<std::uint16_t> queue;  // unit kinds waiting to be trained, front first
    std::uint16_t trainTicks = 0;      // progress on queue.front()
    FVec2 rally;                       // where new units go
};

// A supply point on the map. Infantry standing next to it capture it for their side; every
// owned point adds income.
struct CapturePoint {
    static constexpr TeamId kNeutral = 0xFF;
    static constexpr std::int32_t kFull = 400;  // capture progress needed
    TeamId owner = kNeutral;
    TeamId capturer = kNeutral;  // side whose progress is counting while neutral
    std::int32_t progress = 0;   // 0..kFull
};

// How much a player's units may decide for themselves (the "Unit Autonomy" setting).
enum class Autonomy : std::uint8_t {
    Off = 0,      // units do exactly what they are told
    Limited = 1,  // units take cover and go prone under fire, but never leave their orders
    Full = 2,     // units also retreat when broken and wait for backup before pushing on (default)
};

// Per-unit stance, on top of the player's autonomy setting.
enum class Stance : std::uint8_t {
    Normal = 0,
    Aggressive = 1,    // never retreats or waits for backup
    HoldPosition = 2,  // never moves on its own; may still go prone
};

// What a soldier has decided to do right now.
enum class Behavior : std::uint8_t {
    FollowOrders = 0,
    TakeCover = 1,      // dashing to a nearby spot with better cover
    InCover = 2,        // at the cover spot, fighting from it
    Prone = 3,          // pinned down on open ground
    Retreat = 4,        // morale broke: falling back away from the threat
    WaitForBackup = 5,  // alone against too many: holding until friends catch up
};

// The infantry brain: state for the utility AI in soldierAiSystem. Values are 0..100.
struct Soldier {
    Fixed suppression;        // rises when shots land close, decays quickly
    Fixed morale = 100_fx;    // falls with wounds, near misses and friends dying; recovers slowly
    Behavior behavior = Behavior::FollowOrders;
    Stance stance = Stance::Normal;
    FVec2 spot;               // cover spot or retreat point
    std::uint16_t behaviorTicks = 0;  // ticks spent in the current behavior
    std::uint16_t thinkIn = 0;        // ticks until the next decision
};

// Infantry riding in a transport. Passengers leave the world while aboard; they come back as
// new units when set down (and are lost if the transport is shot down).
struct Passenger {
    std::uint16_t kind = 0;
    std::int32_t hp = 0;
    Stance stance = Stance::Normal;
};
struct Cargo {
    std::vector<Passenger> aboard;
};
// A soldier on the way to board `transport`.
struct BoardOrder {
    std::uint32_t transport = kNoEntity;
    std::uint16_t repathIn = 0;
};
// A transport on the way to set its passengers down at `spot`.
struct UnloadOrder {
    FVec2 spot;
};

}  // namespace rts::sim
