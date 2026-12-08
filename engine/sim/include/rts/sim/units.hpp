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
    kUnitKindCount = 8,
};
inline constexpr std::uint16_t kNoKind = 0xFFFF;

// What a unit is protected by. Damage is scaled by the weapon's DamageType against this.
enum class ArmorClass : std::uint8_t { Infantry = 0, Light = 1, Heavy = 2, Building = 3 };
inline constexpr std::size_t kArmorClassCount = 4;

enum class DamageType : std::uint8_t {
    SmallArms = 0,   // rifles, machine guns: deadly to people, harmless to armour
    Autocannon = 1,  // 20-40 mm: shreds light vehicles and infantry
    AntiTank = 2,    // tank shells, rockets, guided missiles
    HighExplosive = 3,  // artillery: area damage
};
inline constexpr std::size_t kDamageTypeCount = 4;

// Percent of a weapon's damage that each armour class takes, [damage type][armour class].
inline constexpr std::uint8_t kDamageTable[kDamageTypeCount][kArmorClassCount] = {
    //            Infantry Light Heavy Building
    /* SmallArms */ {100, 8, 0, 4},
    /* Autocannon */ {75, 100, 12, 30},
    /* AntiTank */ {35, 100, 100, 60},
    /* HighExpl. */ {100, 60, 35, 100},
};

// Which targets a weapon is allowed to pick by itself.
enum TargetMask : std::uint8_t {
    kTargetInfantry = 1,
    kTargetVehicles = 2,
    kTargetBuildings = 4,
    kTargetAll = 7,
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

    // Base building and production.
    std::int32_t cost = 0;            // supply
    std::uint16_t buildTicks = 0;     // time to train the unit or construct the building
    std::uint16_t producedBy = kNoKind;  // building kind that trains this unit (kNoKind: none)
    bool building = false;
    std::int32_t footprint = 0;       // buildings: square side in map cells
};

const UnitDef& unitDef(std::uint16_t kind);
inline bool isBuilding(std::uint16_t kind) { return unitDef(kind).building; }

// True when the armour class is one this weapon will pick on its own.
constexpr bool weaponWantsTarget(const WeaponDef& w, ArmorClass a) {
    switch (a) {
        case ArmorClass::Infantry: return (w.targets & kTargetInfantry) != 0;
        case ArmorClass::Light:
        case ArmorClass::Heavy: return (w.targets & kTargetVehicles) != 0;
        case ArmorClass::Building: return (w.targets & kTargetBuildings) != 0;
    }
    return false;
}

constexpr std::int32_t scaledDamage(std::int32_t damage, DamageType type, ArmorClass armor) {
    return damage * kDamageTable[static_cast<std::size_t>(type)][static_cast<std::size_t>(armor)] / 100;
}

}  // namespace rts::sim
