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
    cannon.targets = kTargetAll | kTargetAir;  // can fire on low-flying helicopters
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

UnitDef makeAttackHelicopter() {
    UnitDef d;
    d.name = "Attack Helicopter";
    d.maxSpeed = 22_fx;
    d.accel = 10_fx;
    d.radius = 3_fx;
    d.layer = MoveLayer::Air;
    d.air = AirRole::Helicopter;
    d.altitude = 18_fx;
    d.vision = 90_fx;
    d.maxHp = 650;
    d.armor = ArmorClass::Aircraft;
    d.cost = 550;
    d.buildTicks = 25 * 20;
    d.producedBy = kHelipad;
    WeaponDef atgm;
    atgm.name = "Hellfire-type missile";
    atgm.range = 95_fx;
    atgm.reloadTicks = 110;
    atgm.damage = 380;
    atgm.damageType = DamageType::AntiTank;
    atgm.accuracy = 0.9_fx;
    atgm.accuracyAtRange = 0.75_fx;
    atgm.splashRadius = 2_fx;
    atgm.projectileSpeed = 110_fx;
    atgm.targets = kTargetVehicles | kTargetBuildings;
    WeaponDef cannon;
    cannon.name = "30 mm chain gun";
    cannon.range = 70_fx;
    cannon.reloadTicks = 8;
    cannon.damage = 18;
    cannon.damageType = DamageType::Autocannon;
    cannon.accuracy = 0.6_fx;
    cannon.accuracyAtRange = 0.3_fx;
    cannon.splashRadius = 1.5_fx;
    cannon.projectileSpeed = 500_fx;
    cannon.targets = kTargetInfantry | kTargetVehicles;
    d.weapons[0] = atgm;
    d.weapons[1] = cannon;
    d.weaponCount = 2;
    return d;
}

UnitDef makeTransportHelicopter() {
    UnitDef d;
    d.name = "Transport Helicopter";
    d.maxSpeed = 24_fx;
    d.accel = 9_fx;
    d.radius = 3.5_fx;
    d.layer = MoveLayer::Air;
    d.air = AirRole::Helicopter;
    d.altitude = 16_fx;
    d.vision = 70_fx;
    d.maxHp = 800;
    d.armor = ArmorClass::Aircraft;
    d.cost = 350;
    d.buildTicks = 20 * 20;
    d.producedBy = kHelipad;
    return d;
}

UnitDef makeStrikeJet() {
    UnitDef d;
    d.name = "Strike Jet";
    d.maxSpeed = 70_fx;
    d.accel = 22_fx;
    d.radius = 4_fx;
    d.layer = MoveLayer::Air;
    d.air = AirRole::Jet;
    d.altitude = 45_fx;
    d.vision = 80_fx;
    d.maxHp = 500;
    d.armor = ArmorClass::Aircraft;
    d.cost = 800;
    d.buildTicks = 35 * 20;
    d.producedBy = kAirfield;
    d.homeKind = kAirfield;
    d.sortieShots = 2;  // two bombing runs, then back to the airfield
    d.rearmTicks = 20 * 20;
    WeaponDef bombs;
    bombs.name = "Guided bombs";
    bombs.range = 50_fx;
    bombs.reloadTicks = 60;
    bombs.damage = 700;
    bombs.damageType = DamageType::HighExplosive;
    bombs.accuracy = 1_fx;
    bombs.accuracyAtRange = 1_fx;
    bombs.splashRadius = 12_fx;
    bombs.projectileSpeed = 60_fx;
    bombs.targets = kTargetGround;
    d.weapons[0] = bombs;
    d.weaponCount = 1;
    return d;
}

UnitDef makeAirSuperiorityJet() {
    UnitDef d;
    d.name = "Air Superiority Jet";
    d.maxSpeed = 80_fx;
    d.accel = 26_fx;
    d.radius = 4_fx;
    d.layer = MoveLayer::Air;
    d.air = AirRole::Jet;
    d.altitude = 55_fx;
    d.vision = 110_fx;
    d.maxHp = 450;
    d.armor = ArmorClass::Aircraft;
    d.cost = 700;
    d.buildTicks = 30 * 20;
    d.producedBy = kAirfield;
    d.homeKind = kAirfield;
    d.sortieShots = 3;  // three missiles per trip
    d.rearmTicks = 20 * 20;
    WeaponDef missile;
    missile.name = "Air-to-air missile";
    missile.range = 160_fx;
    missile.reloadTicks = 40;
    missile.damage = 420;
    missile.damageType = DamageType::AntiAir;
    missile.accuracy = 0.9_fx;
    missile.accuracyAtRange = 0.7_fx;
    missile.splashRadius = 3_fx;
    missile.projectileSpeed = 300_fx;
    missile.targets = kTargetAir;
    d.weapons[0] = missile;
    d.weaponCount = 1;
    return d;
}

UnitDef makeMobileAa() {
    UnitDef d;
    d.name = "Mobile AA";
    d.maxSpeed = 11_fx;
    d.accel = 6_fx;
    d.radius = 2_fx;
    d.vision = 120_fx;  // search radar
    d.maxHp = 600;
    d.armor = ArmorClass::Light;
    d.cost = 400;
    d.buildTicks = 20 * 20;
    d.producedBy = kFactory;
    WeaponDef sam;
    sam.name = "Radar-guided missile";
    sam.range = 180_fx;
    sam.reloadTicks = 70;
    sam.damage = 380;
    sam.damageType = DamageType::AntiAir;
    sam.accuracy = 0.85_fx;
    sam.accuracyAtRange = 0.65_fx;
    sam.splashRadius = 3_fx;
    sam.projectileSpeed = 260_fx;
    sam.fireOnMove = false;
    sam.targets = kTargetAir;
    d.weapons[0] = sam;
    d.weaponCount = 1;
    return d;
}

UnitDef makeFlakTrack() {
    UnitDef d;
    d.name = "Flak Track";
    d.maxSpeed = 9_fx;
    d.accel = 5_fx;
    d.radius = 2_fx;
    d.vision = 90_fx;
    d.maxHp = 750;
    d.armor = ArmorClass::Light;
    d.cost = 300;
    d.buildTicks = 16 * 20;
    d.producedBy = kFactory;
    WeaponDef flak;
    flak.name = "Twin 30 mm flak";
    flak.range = 90_fx;
    flak.reloadTicks = 6;
    flak.damage = 30;
    flak.damageType = DamageType::AntiAir;
    flak.accuracy = 0.55_fx;
    flak.accuracyAtRange = 0.3_fx;
    flak.splashRadius = 2_fx;
    flak.projectileSpeed = 600_fx;
    flak.targets = kTargetAir | kTargetInfantry;  // also chews up infantry in a pinch
    d.weapons[0] = flak;
    d.weaponCount = 1;
    return d;
}

UnitDef makePatrolBoat() {
    UnitDef d;
    d.name = "Patrol Boat";
    d.maxSpeed = 14_fx;
    d.accel = 4_fx;
    d.radius = 3_fx;
    d.layer = MoveLayer::Naval;
    d.vision = 100_fx;
    d.maxHp = 700;
    d.armor = ArmorClass::Light;
    d.cost = 350;
    d.buildTicks = 20 * 20;
    d.producedBy = kDock;
    WeaponDef cannon;
    cannon.name = "25 mm cannon";
    cannon.range = 75_fx;
    cannon.reloadTicks = 7;
    cannon.damage = 18;
    cannon.damageType = DamageType::Autocannon;
    cannon.accuracy = 0.65_fx;
    cannon.accuracyAtRange = 0.3_fx;
    cannon.splashRadius = 1_fx;
    cannon.projectileSpeed = 500_fx;
    cannon.targets = kTargetAll | kTargetAir;
    WeaponDef missile;
    missile.name = "Light anti-ship missile";
    missile.range = 110_fx;
    missile.reloadTicks = 200;
    missile.damage = 340;
    missile.damageType = DamageType::AntiTank;
    missile.accuracy = 0.85_fx;
    missile.accuracyAtRange = 0.7_fx;
    missile.splashRadius = 2_fx;
    missile.projectileSpeed = 150_fx;
    missile.targets = kTargetVehicles | kTargetBuildings;
    d.weapons[0] = cannon;
    d.weapons[1] = missile;
    d.weaponCount = 2;
    return d;
}

UnitDef makeMissileBoat() {
    UnitDef d;
    d.name = "Missile Boat";
    d.maxSpeed = 11_fx;
    d.accel = 3_fx;
    d.radius = 3.5_fx;
    d.layer = MoveLayer::Naval;
    d.vision = 90_fx;
    d.maxHp = 900;
    d.armor = ArmorClass::Light;
    d.cost = 650;
    d.buildTicks = 30 * 20;
    d.producedBy = kDock;
    WeaponDef strike;
    strike.name = "Land-attack missile";
    strike.range = 260_fx;
    strike.minRange = 40_fx;
    strike.reloadTicks = 150;
    strike.damage = 420;
    strike.damageType = DamageType::HighExplosive;
    strike.accuracy = 0.9_fx;
    strike.accuracyAtRange = 0.8_fx;
    strike.splashRadius = 6_fx;
    strike.projectileSpeed = 160_fx;
    strike.fireOnMove = false;
    strike.targets = kTargetVehicles | kTargetBuildings;
    d.weapons[0] = strike;
    d.weaponCount = 1;
    return d;
}

UnitDef makeGunboat() {
    UnitDef d;
    d.name = "Gunboat";
    d.maxSpeed = 9_fx;
    d.accel = 3_fx;
    d.radius = 3.5_fx;
    d.layer = MoveLayer::Naval;
    d.vision = 90_fx;
    d.maxHp = 1200;
    d.armor = ArmorClass::Light;
    d.cost = 450;
    d.buildTicks = 25 * 20;
    d.producedBy = kDock;
    WeaponDef gun;
    gun.name = "76 mm gun";
    gun.range = 120_fx;
    gun.reloadTicks = 50;
    gun.damage = 260;
    gun.damageType = DamageType::AntiTank;
    gun.accuracy = 0.8_fx;
    gun.accuracyAtRange = 0.45_fx;
    gun.splashRadius = 3_fx;
    gun.projectileSpeed = 600_fx;
    gun.targets = kTargetGround;
    WeaponDef mg;
    mg.name = "Heavy machine gun";
    mg.range = 60_fx;
    mg.reloadTicks = 5;
    mg.damage = 10;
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

UnitDef makeDock() {
    UnitDef d = makeBuilding("Dock", 2500, 500, 40, 5);
    d.shore = true;
    return d;
}

UnitDef makeVantorRifleman() {
    UnitDef d = makeRifleman();
    d.name = "Rifleman";
    d.cost = 65;
    d.weapons[0].name = "Carbine with optic";
    d.weapons[0].range = 50_fx;
    d.weapons[0].accuracyAtRange = 0.35_fx;
    return d;
}

UnitDef makeMissileTeam() {
    UnitDef d = makeRifleman();
    d.name = "Missile Team";
    d.maxSpeed = 3.6_fx;
    d.cost = 160;
    d.buildTicks = 12 * 20;
    WeaponDef atgm;
    atgm.name = "Fire-and-forget missile";
    atgm.range = 75_fx;
    atgm.reloadTicks = 120;
    atgm.damage = 330;
    atgm.damageType = DamageType::AntiTank;
    atgm.accuracy = 0.9_fx;
    atgm.accuracyAtRange = 0.8_fx;
    atgm.splashRadius = 1.5_fx;
    atgm.projectileSpeed = 140_fx;
    atgm.fireOnMove = false;
    atgm.targets = kTargetVehicles | kTargetBuildings;
    WeaponDef manpads;
    manpads.name = "Shoulder-fired AA missile";
    manpads.range = 110_fx;
    manpads.reloadTicks = 160;
    manpads.damage = 300;
    manpads.damageType = DamageType::AntiAir;
    manpads.accuracy = 0.8_fx;
    manpads.accuracyAtRange = 0.6_fx;
    manpads.splashRadius = 2_fx;
    manpads.projectileSpeed = 240_fx;
    manpads.fireOnMove = false;
    manpads.targets = kTargetAir;
    d.weapons[0] = atgm;
    d.weapons[1] = manpads;
    d.weaponCount = 2;
    return d;
}

UnitDef makeScoutCar() {
    UnitDef d;
    d.name = "Scout Car";
    d.maxSpeed = 16_fx;
    d.accel = 9_fx;
    d.radius = 1.8_fx;
    d.vision = 140_fx;  // sees far: spots for aircraft and missile boats
    d.maxHp = 450;
    d.armor = ArmorClass::Light;
    d.cost = 150;
    d.buildTicks = 10 * 20;
    d.producedBy = kFactory;
    WeaponDef hmg;
    hmg.name = "Heavy machine gun";
    hmg.range = 60_fx;
    hmg.reloadTicks = 5;
    hmg.damage = 12;
    hmg.damageType = DamageType::SmallArms;
    hmg.accuracy = 0.6_fx;
    hmg.accuracyAtRange = 0.25_fx;
    hmg.projectileSpeed = 450_fx;
    hmg.targets = kTargetInfantry;
    d.weapons[0] = hmg;
    d.weaponCount = 1;
    return d;
}

UnitDef makeLightTank() {
    UnitDef d = makeTank();
    d.name = "Light Tank";
    d.maxSpeed = 12_fx;
    d.accel = 7_fx;
    d.maxHp = 1050;
    d.cost = 360;
    d.buildTicks = 20 * 20;
    d.weapons[0].name = "105 mm gun";
    d.weapons[0].damage = 360;
    d.weapons[0].reloadTicks = 80;
    d.weapons[0].accuracyAtRange = 0.65_fx;
    return d;
}

std::uint8_t nationsOf(std::size_t kind) {
    constexpr std::uint8_t kVarkov = nationBit(Nation::Varkov), kVantor = nationBit(Nation::Vantor);
    switch (kind) {
        case kRifleman:
        case kIfv:
        case kTank:
        case kAtSoldier:
        case kArtillery:
        case kFlakTrack:
        case kGunboat: return kVarkov;
        case kHeadquarters:
        case kBarracks:
        case kFactory:
        case kDock: return kVarkov | kVantor;
        default: return kVantor;
    }
}

std::array<UnitDef, kUnitKindCount> makeDefs() {
    std::array<UnitDef, kUnitKindCount> d = {
        makeRifleman(), makeIfv(), makeTank(), makeAtSoldier(), makeArtillery(),
        // Headquarters: the heart of the base. Lose it and you lose the match.
        makeBuilding("Headquarters", 6000, 0, 0, 5),
        makeBuilding("Barracks", 2500, 300, 30, 4),
        makeBuilding("Vehicle Factory", 3500, 600, 45, 5),
        makeAttackHelicopter(), makeTransportHelicopter(), makeStrikeJet(), makeAirSuperiorityJet(),
        makeMobileAa(), makeFlakTrack(),
        makeBuilding("Helipad", 2000, 500, 35, 4),
        makeBuilding("Airfield", 4000, 900, 60, 8),
        makePatrolBoat(), makeMissileBoat(), makeGunboat(),
        makeDock(),
        makeVantorRifleman(), makeMissileTeam(), makeScoutCar(), makeLightTank(),
    };
    for (std::size_t k = 0; k < d.size(); ++k) d[k].nations = nationsOf(k);
    d[kTransportHelicopter].carries = 8;
    return d;
}

const std::array<UnitDef, kUnitKindCount> kDefs = makeDefs();

}  // namespace

const UnitDef& unitDef(std::uint16_t kind) { return kDefs[kind < kUnitKindCount ? kind : 0]; }

}  // namespace rts::sim
