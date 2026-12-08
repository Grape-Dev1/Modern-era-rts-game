#pragma once

// Unit and weapon definitions: the numbers that make a tank a tank.
//
// Everything is fixed-point or integer so the simulation stays deterministic. The table lives in
// code for now; it is laid out so it can move to a data file (or Lua) later without changing
// any system that reads it.

#include <array>
#include <cstdint>
#include <string_view>

#include "rts/core/fixed.hpp"
#include "rts/sim/map.hpp"

namespace rts::sim {

// Every unit kind in the game. Rendering looks up models by this id, so keep the order stable.
enum UnitKindId : std::uint16_t {
    kRifleman = 0,
    kIfv = 1,
    kTank = 2,
    kAtSoldier = 3,
    kArtillery = 4,
    // Buildings share the id space so the same systems (health, targeting, selection) see them.
    kHeadquarters = 5,
    kBarracks = 6,
    kFactory = 7,
    // M3: air power and anti-air. New kinds are only ever appended.
    kAttackHelicopter = 8,
    kTransportHelicopter = 9,
    kStrikeJet = 10,
    kAirSuperiorityJet = 11,
    kMobileAa = 12,
    kFlakTrack = 13,
    kHelipad = 14,
    kAirfield = 15,
    // M3: boats and the dock that builds them.
    kPatrolBoat = 16,
    kMissileBoat = 17,
    kGunboat = 18,
    kDock = 19,
    // M3: the rest of the Vantor Alliance.
    kVantorRifleman = 20,
    kMissileTeam = 21,
    kScoutCar = 22,
    kLightTank = 23,
    kUnitKindCount = 24,
};

// The playable nations. Each unit and building belongs to one or more of them.
enum class Nation : std::uint8_t {
    Varkov = 0,  // Varkov Union: heavy armour and artillery
    Vantor = 1,  // Vantor Alliance: air power and precision weapons
};
inline constexpr std::size_t kNationCount = 2;
inline constexpr std::uint8_t nationBit(Nation n) { return static_cast<std::uint8_t>(1u << static_cast<unsigned>(n)); }
inline constexpr std::uint16_t kNoKind = 0xFFFF;

// What a unit is protected by. Damage is scaled by the weapon's DamageType against this.
enum class ArmorClass : std::uint8_t { Infantry = 0, Light = 1, Heavy = 2, Building = 3, Aircraft = 4 };
inline constexpr std::size_t kArmorClassCount = 5;

enum class DamageType : std::uint8_t {
    SmallArms = 0,   // rifles, machine guns: deadly to people, harmless to armour
    Autocannon = 1,  // 20-40 mm: shreds light vehicles and infantry
    AntiTank = 2,    // tank shells, rockets, guided missiles
    HighExplosive = 3,  // artillery: area damage
    AntiAir = 4,        // flak and surface-to-air missiles: made to hit aircraft
};
inline constexpr std::size_t kDamageTypeCount = 5;

// Percent of a weapon's damage that each armour class takes, [damage type][armour class].
inline constexpr std::uint8_t kDamageTable[kDamageTypeCount][kArmorClassCount] = {
    //            Infantry Light Heavy Building Aircraft
    /* SmallArms */ {100, 8, 0, 4, 6},
    /* Autocannon */ {75, 100, 12, 30, 60},
    /* AntiTank */ {35, 100, 100, 60, 0},
    /* HighExpl. */ {100, 60, 35, 100, 0},
    /* AntiAir */ {20, 25, 0, 0, 100},
};

// Which targets a weapon is allowed to pick by itself.
enum TargetMask : std::uint8_t {
    kTargetInfantry = 1,
    kTargetVehicles = 2,
    kTargetBuildings = 4,
    kTargetGround = 7,  // everything on the ground
    kTargetAir = 8,
    kTargetAll = kTargetGround,  // ground weapons ignore aircraft unless they ask for kTargetAir
};

// How a unit flies, if it does.
enum class AirRole : std::uint8_t {
    None = 0,
    Helicopter = 1,  // hovers, stops anywhere, unlimited ammunition
    Jet = 2,         // never stops in the air; makes passes and rearms at an airfield
};

struct WeaponDef {
    std::string_view name;
    Fixed range;              // m
    Fixed minRange;           // m (artillery cannot hit what is too close)
    std::uint16_t reloadTicks = 20;
    std::uint16_t damage = 0;
    DamageType damageType = DamageType::SmallArms;
    Fixed accuracy;           // chance to hit a standing target at point blank, 0..1
    Fixed accuracyAtRange;    // chance to hit at maximum range, 0..1
    Fixed splashRadius;       // m; 0 = only the target is hit
    Fixed scatter;            // m; indirect fire lands somewhere inside this circle around the aim point
    Fixed projectileSpeed;    // m/s
    bool indirect = false;    // lobbed shell: needs a spotter, not line of sight
    bool fireOnMove = true;   // false: the unit must stop to fire
    std::uint8_t targets = kTargetAll;
};

inline constexpr std::size_t kMaxWeapons = 2;

struct UnitDef {
    std::string_view name;
    Fixed maxSpeed;           // m/s
    Fixed accel;              // m/s^2
    Fixed radius;             // m
    MoveLayer layer = MoveLayer::Land;
    Fixed vision;             // m
    std::int32_t maxHp = 100;
    ArmorClass armor = ArmorClass::Infantry;
    std::array<WeaponDef, kMaxWeapons> weapons{};
    std::uint8_t weaponCount = 0;
    bool infantry = false;

    // Aircraft.
    AirRole air = AirRole::None;
    Fixed altitude;                   // m above the ground when flying (drawing only; the sim is 2D)
    std::uint8_t sortieShots = 0;     // jets: shots per trip before they must rearm (0: unlimited)
    std::uint16_t rearmTicks = 0;     // jets: time on the airfield to rearm
    std::uint16_t homeKind = kNoKind; // jets: building they land on and rearm at

    // Base building and production.
    std::int32_t cost = 0;            // supply
    std::uint16_t buildTicks = 0;     // time to train the unit or construct the building
    std::uint16_t producedBy = kNoKind;  // building kind that trains this unit (kNoKind: none)
    bool building = false;
    std::int32_t footprint = 0;       // buildings: square side in map cells
    bool shore = false;               // buildings: must stand on the shore, next to navigable water
    std::uint8_t nations = 0;         // nationBit() of every nation that fields it
    std::uint8_t carries = 0;         // transports: infantry it can carry
};

const UnitDef& unitDef(std::uint16_t kind);
inline bool fieldedBy(std::uint16_t kind, Nation n) { return (unitDef(kind).nations & nationBit(n)) != 0; }
inline bool isBuilding(std::uint16_t kind) { return unitDef(kind).building; }

// True when the armour class is one this weapon will pick on its own.
constexpr bool weaponWantsTarget(const WeaponDef& w, ArmorClass a) {
    switch (a) {
        case ArmorClass::Infantry: return (w.targets & kTargetInfantry) != 0;
        case ArmorClass::Light:
        case ArmorClass::Heavy: return (w.targets & kTargetVehicles) != 0;
        case ArmorClass::Building: return (w.targets & kTargetBuildings) != 0;
        case ArmorClass::Aircraft: return (w.targets & kTargetAir) != 0;
    }
    return false;
}

constexpr std::int32_t scaledDamage(std::int32_t damage, DamageType type, ArmorClass armor) {
    return damage * kDamageTable[static_cast<std::size_t>(type)][static_cast<std::size_t>(armor)] / 100;
}

}  // namespace rts::sim
