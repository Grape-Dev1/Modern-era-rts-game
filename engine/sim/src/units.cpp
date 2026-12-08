#include "rts/sim/units.hpp"

namespace rts::sim {

namespace {

// Varkov Union: the armour and artillery nation. Heavy, slow, hard-hitting.
UnitDef makeRifleman() {
    UnitDef d;
    d.name = "Rifleman";
    d.maxSpeed = 4_fx;
    d.accel = 8_fx;
    d.radius = 0.6_fx;
    d.vision = 60_fx;
    d.maxHp = 100;
    d.armor = ArmorClass::Infantry;
    d.infantry = true;
    d.cost = 60;
    d.buildTicks = 8 * 20;
    d.producedBy = kBarracks;
    WeaponDef rifle;
    rifle.name = "Assault rifle";
    rifle.range = 45_fx;
    rifle.reloadTicks = 14;
    rifle.damage = 14;
    rifle.damageType = DamageType::SmallArms;
    rifle.accuracy = 0.75_fx;
    rifle.accuracyAtRange = 0.3_fx;
    rifle.projectileSpeed = 400_fx;
    rifle.targets = kTargetAll;
    d.weapons[0] = rifle;
    d.weaponCount = 1;
    return d;
}

UnitDef makeAtSoldier() {
    UnitDef d = makeRifleman();
    d.name = "AT Soldier";
    d.maxSpeed = 3.6_fx;
    d.cost = 100;
    d.buildTicks = 10 * 20;
    WeaponDef rpg;
    rpg.name = "Anti-tank rocket";
    rpg.range = 55_fx;
    rpg.reloadTicks = 90;
    rpg.damage = 280;
    rpg.damageType = DamageType::AntiTank;
    rpg.accuracy = 0.8_fx;
    rpg.accuracyAtRange = 0.4_fx;
    rpg.splashRadius = 1.5_fx;
    rpg.projectileSpeed = 120_fx;
    rpg.fireOnMove = false;
    rpg.targets = kTargetVehicles | kTargetBuildings;
    WeaponDef pistol;
    pistol.name = "Carbine";
    pistol.range = 35_fx;
    pistol.reloadTicks = 18;
    pistol.damage = 10;
    pistol.damageType = DamageType::SmallArms;
    pistol.accuracy = 0.6_fx;
    pistol.accuracyAtRange = 0.25_fx;
    pistol.projectileSpeed = 400_fx;
    pistol.targets = kTargetInfantry;
    d.weapons[0] = rpg;
    d.weapons[1] = pistol;
    d.weaponCount = 2;
    return d;
}

UnitDef makeIfv() {
    UnitDef d;
    d.name = "IFV";
    d.maxSpeed = 10_fx;
    d.accel = 6_fx;
    d.radius = 2_fx;
    d.vision = 80_fx;
    d.maxHp = 700;
    d.armor = ArmorClass::Light;
    d.cost = 250;
    d.buildTicks = 18 * 20;
    d.producedBy = kFactory;
    WeaponDef cannon;
    cannon.name = "30 mm autocannon";
    cannon.range = 70_fx;
    cannon.reloadTicks = 6;
    cannon.damage = 20;
    cannon.damageType = DamageType::Autocannon;
    cannon.accuracy = 0.7_fx;
    cannon.accuracyAtRange = 0.35_fx;
    cannon.splashRadius = 1_fx;
    cannon.projectileSpeed = 500_fx;
    cannon.targets = kTargetAll;
    WeaponDef atgm;
    atgm.name = "Guided missile";
    atgm.range = 80_fx;
    atgm.reloadTicks = 220;
    atgm.damage = 360;
    atgm.damageType = DamageType::AntiTank;
    atgm.accuracy = 0.9_fx;
    atgm.accuracyAtRange = 0.8_fx;
    atgm.splashRadius = 1.5_fx;
    atgm.projectileSpeed = 90_fx;
    atgm.fireOnMove = false;
    atgm.targets = kTargetVehicles;
    d.weapons[0] = cannon;
    d.weapons[1] = atgm;
    d.weaponCount = 2;
    return d;
}

UnitDef makeTank() {
    UnitDef d;
    d.name = "Battle Tank";
    d.maxSpeed = 9_fx;
    d.accel = 5_fx;
    d.radius = 2.2_fx;
    d.vision = 80_fx;
    d.maxHp = 1600;
    d.armor = ArmorClass::Heavy;
    d.cost = 450;
    d.buildTicks = 25 * 20;
    d.producedBy = kFactory;
    WeaponDef gun;
    gun.name = "125 mm gun";
    gun.range = 80_fx;
    gun.reloadTicks = 100;
    gun.damage = 460;
    gun.damageType = DamageType::AntiTank;
    gun.accuracy = 0.9_fx;
    gun.accuracyAtRange = 0.6_fx;
    gun.splashRadius = 3_fx;
    gun.projectileSpeed = 700_fx;
    gun.targets = kTargetVehicles | kTargetBuildings;
    WeaponDef mg;
    mg.name = "Coaxial machine gun";
    mg.range = 50_fx;
    mg.reloadTicks = 5;
    mg.damage = 9;
    mg.damageType = DamageType::SmallArms;
    mg.accuracy = 0.6_fx;
    mg.accuracyAtRange = 0.25_fx;
    mg.projectileSpeed = 450_fx;
    mg.targets = kTargetInfantry;
    d.weapons[0] = gun;
    d.weapons[1] = mg;
    d.weaponCount = 2;
    return d;
}

UnitDef makeArtillery() {
    UnitDef d;
    d.name = "Self-Propelled Gun";
    d.maxSpeed = 7_fx;
    d.accel = 4_fx;
    d.radius = 2.2_fx;
    d.vision = 50_fx;
    d.maxHp = 600;
    d.armor = ArmorClass::Light;
    d.cost = 400;
    d.buildTicks = 25 * 20;
    d.producedBy = kFactory;
    WeaponDef howitzer;
    howitzer.name = "152 mm howitzer";
    howitzer.range = 400_fx;
    howitzer.minRange = 60_fx;
    howitzer.reloadTicks = 160;
    howitzer.damage = 320;
    howitzer.damageType = DamageType::HighExplosive;
    howitzer.accuracy = 1_fx;  // indirect fire always lands; scatter decides what it hits
    howitzer.accuracyAtRange = 1_fx;
    howitzer.splashRadius = 10_fx;
    howitzer.scatter = 14_fx;
    howitzer.projectileSpeed = 120_fx;
    howitzer.indirect = true;
    howitzer.fireOnMove = false;
    howitzer.targets = kTargetAll;
    d.weapons[0] = howitzer;
    d.weaponCount = 1;
    return d;
}

UnitDef makeBuilding(std::string_view name, std::int32_t hp, std::int32_t cost, std::uint16_t seconds, std::int32_t footprint) {
    UnitDef d;
    d.name = name;
    d.radius = Fixed::fromInt(footprint) * 2;  // cells are 4 m: half the footprint side
    d.vision = 70_fx;
    d.maxHp = hp;
    d.armor = ArmorClass::Building;
    d.cost = cost;
    d.buildTicks = static_cast<std::uint16_t>(seconds * 20);
    d.building = true;
    d.footprint = footprint;
    return d;
}

const std::array<UnitDef, kUnitKindCount> kDefs = {
    makeRifleman(), makeIfv(), makeTank(), makeAtSoldier(), makeArtillery(),
    // Headquarters: the heart of the base. Lose it and you lose the match.
    makeBuilding("Headquarters", 6000, 0, 0, 5),
    makeBuilding("Barracks", 2500, 300, 30, 4),
    makeBuilding("Vehicle Factory", 3500, 600, 45, 5),
};

}  // namespace

const UnitDef& unitDef(std::uint16_t kind) { return kDefs[kind < kUnitKindCount ? kind : 0]; }

}  // namespace rts::sim
