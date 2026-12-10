#include "rts/sim/scenario.hpp"

#include <algorithm>
#include <cstdlib>

namespace rts::sim {

namespace {

UnitSpawn makeUnit(TeamId team, FVec2 pos, std::uint16_t kind, FVec2 facing) {
    UnitSpawn s;
    s.team = team;
    s.pos = pos;
    s.kind = kind;
    s.facing = facing;
    return s;
}

// A Varkov Union battle group: mostly infantry, backed by armour and a few guns.
std::uint16_t rollKind(Rng& rng) {
    std::uint32_t roll = rng.below(100);
    if (roll < 45) return kRifleman;
    if (roll < 60) return kAtSoldier;
    if (roll < 78) return kIfv;
    if (roll < 94) return kTank;
    return kArtillery;
}

FVec2 randomPassable(const Map& map, Rng& rng, FVec2 center, Fixed halfSize) {
    for (int attempt = 0; attempt < 64; ++attempt) {
        FVec2 p = map.clampToMap({center.x + rng.range(-halfSize, halfSize), center.y + rng.range(-halfSize, halfSize)});
        if (map.passable(MoveLayer::Land, p)) return p;
    }
    return map.cellCenter(nearestPassable(map, MoveLayer::Land, map.cellOf(center), 128));
}

}  // namespace

FVec2 findBuildingSpot(const World& world, std::uint16_t kind, FVec2 near, std::int32_t maxRadiusCells) {
    const Map& map = world.map();
    const std::int32_t n = unitDef(kind).footprint;
    CellCoord c = map.cellOf(map.clampToMap(near));
    for (std::int32_t r = 0; r <= maxRadiusCells; ++r) {
        for (std::int32_t dy = -r; dy <= r; ++dy) {
            for (std::int32_t dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;  // ring only
                FVec2 centre = world.snapBuilding(kind, map.cellCenter({c.x + dx, c.y + dy}));
                CellCoord o = map.cellOf(centre - FVec2{map.cellSize() * n / 2, map.cellSize() * n / 2} + FVec2{1_fx, 1_fx});
                bool ok = true;
                // One cell of margin all round so units can drive past.
                for (std::int32_t y = -1; y <= n && ok; ++y)
                    for (std::int32_t x = -1; x <= n && ok; ++x) ok = map.buildable({o.x + x, o.y + y});
                if (ok) return centre;
            }
        }
    }
    return world.snapBuilding(kind, near);
}

namespace {

// Where each team's headquarters goes. Two teams: opposite corners (the 1v1 maps are made for
// that). Two alliances: one down the west edge, the other down the east edge. Anything else: a
// ring around the middle.
std::vector<FVec2> startPositions(const World& world, std::uint32_t teams) {
    const Map& map = world.map();
    const FVec2 size{map.worldWidth(), map.worldHeight()};
    std::vector<FVec2> out(teams);
    if (teams <= 2) {
        out[0] = {size.x * 0.14_fx, size.y * 0.14_fx};
        if (teams == 2) out[1] = {size.x * 0.86_fx, size.y * 0.86_fx};
        return out;
    }
    std::vector<std::uint8_t> sides;
    for (std::uint32_t t = 0; t < teams; ++t) {
        const std::uint8_t a = world.alliance(static_cast<TeamId>(t));
        if (std::find(sides.begin(), sides.end(), a) == sides.end()) sides.push_back(a);
    }
    if (sides.size() == 2) {
        std::sort(sides.begin(), sides.end());
        for (std::size_t side = 0; side < 2; ++side) {
            std::vector<std::uint32_t> members;
            for (std::uint32_t t = 0; t < teams; ++t)
                if (world.alliance(static_cast<TeamId>(t)) == sides[side]) members.push_back(t);
            for (std::size_t i = 0; i < members.size(); ++i) {
                const Fixed y = Fixed::fromRatio(static_cast<std::int64_t>(2 * i + 1), static_cast<std::int64_t>(2 * members.size())) * 0.8_fx + 0.1_fx;
                out[members[i]] = {size.x * (side == 0 ? 0.11_fx : 0.89_fx), size.y * y};
            }
        }
        return out;
    }
    const Fixed ring[8][2] = {{0.12_fx, 0.5_fx}, {0.88_fx, 0.5_fx}, {0.5_fx, 0.12_fx}, {0.5_fx, 0.88_fx},
                              {0.2_fx, 0.2_fx},  {0.8_fx, 0.8_fx},  {0.2_fx, 0.8_fx},  {0.8_fx, 0.2_fx}};
    for (std::uint32_t t = 0; t < teams; ++t) out[t] = {size.x * ring[t % 8][0], size.y * ring[t % 8][1]};
    return out;
}

void spawnSkirmish(World& world, const ScenarioDesc& desc) {
    const Map& map = world.map();
    const FVec2 size{map.worldWidth(), map.worldHeight()};
    const std::uint32_t teams = std::min<std::uint32_t>(world.config().teams, World::kMaxTeams);
    for (std::uint32_t t = 0; t < teams; ++t) world.setAlliance(static_cast<TeamId>(t), desc.alliances[t]);
    const std::vector<FVec2> bases = startPositions(world, teams);
    Rng rng(desc.seed);
    world.setVictoryEnabled(true);
    std::vector<FVec2> hqs;
    for (TeamId team = 0; team < teams; ++team) {
        world.setNation(team, desc.nations[team]);
        if (desc.computerTeams & (1u << team)) world.addComputerPlayer(team, desc.difficulty);
        world.setSupply(team, kStartingSupply);
        FVec2 hq = findBuildingSpot(world, kHeadquarters, bases[team]);
        world.spawnBuilding(team, kHeadquarters, hq, true);
        hqs.push_back(hq);
        // Starting squad between the HQ and the middle of the map.
        FVec2 toward = (size / 2_fx - hq).normalized();
        FVec2 rally = hq + toward * 30_fx;
        const std::uint16_t varkov[] = {kRifleman, kRifleman, kRifleman, kRifleman, kRifleman, kRifleman, kAtSoldier, kAtSoldier, kIfv};
        const std::uint16_t vantor[] = {kVantorRifleman, kVantorRifleman, kVantorRifleman, kVantorRifleman, kVantorRifleman,
                                        kVantorRifleman, kMissileTeam, kMissileTeam, kScoutCar};
        const auto& squad = desc.nations[team] == Nation::Vantor ? vantor : varkov;
        for (std::uint16_t kind : squad) world.spawnUnit(makeUnit(team, randomPassable(map, rng, rally, 10_fx), kind, toward));
    }
    if (teams <= 2) {
        // Supply points: two near each base, three in the contested middle (on Iron Valley and
        // Harbor Point: at the fords).
        const MapPreset preset = map.desc().preset;
        const bool valley = preset == MapPreset::IronValley;
        const bool harbor = preset == MapPreset::HarborPoint;
        const Fixed a = valley ? 0.26_fx : harbor ? 0.39_fx : 0.32_fx;
        const Fixed spots[7][2] = {{0.30_fx, 0.16_fx}, {0.16_fx, 0.30_fx}, {0.70_fx, 0.84_fx}, {0.84_fx, 0.70_fx},
                                   {0.50_fx, 0.50_fx}, {a, 1_fx - a}, {1_fx - a, a}};
        for (const auto& sp : spots) world.spawnCapturePoint({size.x * sp[0], size.y * sp[1]});
        return;
    }
    // Bigger matches: one point in front of each base, and a 3 x 3 grid in the middle.
    for (const FVec2& hq : hqs) {
        FVec2 toward = (size / 2_fx - hq).normalized();
        world.spawnCapturePoint(randomPassable(map, rng, hq + toward * (size.x * 0.1_fx), 8_fx));
    }
    for (std::int32_t gy = 0; gy < 3; ++gy)
        for (std::int32_t gx = 0; gx < 3; ++gx)
            world.spawnCapturePoint(randomPassable(map, rng, {size.x * (0.32_fx + 0.18_fx * gx), size.y * (0.25_fx + 0.25_fx * gy)}, 8_fx));
}

// A small, fixed air (and sea) battle for looking at aircraft and boats end to end: team 0 has an
// airfield, jets, helicopters and patrol boats; team 1 has armour, anti-air and a gunboat.
void spawnAirShow(World& world, const ScenarioDesc& desc) {
    const Map& map = world.map();
    const FVec2 size{map.worldWidth(), map.worldHeight()};
    Rng rng(desc.seed);
    world.setVictoryEnabled(true);
    for (TeamId team = 0; team < 2; ++team) world.setSupply(team, kStartingSupply);
    world.setNation(0, Nation::Vantor);
    const FVec2 west{size.x * 0.2_fx, size.y * 0.5_fx};
    const FVec2 east{size.x * 0.8_fx, size.y * 0.5_fx};
    world.spawnBuilding(0, kHeadquarters, findBuildingSpot(world, kHeadquarters, west - FVec2{0_fx, 60_fx}), true);
    entt::entity field = world.spawnBuilding(0, kAirfield, findBuildingSpot(world, kAirfield, west + FVec2{0_fx, 40_fx}), true);
    world.spawnBuilding(0, kHelipad, findBuildingSpot(world, kHelipad, west + FVec2{50_fx, -10_fx}), true);
    world.spawnBuilding(1, kHeadquarters, findBuildingSpot(world, kHeadquarters, east + FVec2{40_fx, 0_fx}), true);

    const FVec2 fieldPos = world.registry().get<Transform>(field).pos;
    std::vector<std::uint32_t> air;
    for (int i = 0; i < 3; ++i) {
        entt::entity jet = world.spawnUnit(makeUnit(0, fieldPos, kStrikeJet, {1_fx, 0_fx}));
        air.push_back(World::idOf(jet));
    }
    for (int i = 0; i < 2; ++i) air.push_back(World::idOf(world.spawnUnit(makeUnit(0, fieldPos, kAirSuperiorityJet, {1_fx, 0_fx}))));
    for (int i = 0; i < 4; ++i)
        air.push_back(World::idOf(world.spawnUnit(makeUnit(0, randomPassable(map, rng, west + FVec2{70_fx, 0_fx}, 15_fx), kAttackHelicopter, {1_fx, 0_fx}))));
    const std::uint16_t defenders[] = {kTank, kTank, kTank, kTank, kIfv, kIfv, kFlakTrack, kFlakTrack, kMobileAa, kRifleman, kRifleman, kRifleman};
    for (std::uint16_t kind : defenders) world.spawnUnit(makeUnit(1, randomPassable(map, rng, east, 25_fx), kind, {-1_fx, 0_fx}));
    // Team 1 also has a helicopter on patrol for the fighters to find.
    world.spawnUnit(makeUnit(1, randomPassable(map, rng, east - FVec2{40_fx, 0_fx}, 10_fx), kTransportHelicopter, {-1_fx, 0_fx}));

    // Boats, where the map has deep water near the middle: two patrol boats against a gunboat.
    const CellCoord mid = map.cellOf(size / 2_fx);
    const CellCoord wet = nearestPassable(map, MoveLayer::Naval, mid, 60);
    if (map.passable(MoveLayer::Naval, wet)) {
        for (int i = 0; i < 2; ++i) {
            CellCoord c = nearestPassable(map, MoveLayer::Naval, {wet.x - 6 + i * 3, wet.y - 6}, 20);
            air.push_back(World::idOf(world.spawnUnit(makeUnit(0, map.cellCenter(c), kPatrolBoat, {1_fx, 0_fx}))));
        }
        CellCoord g = nearestPassable(map, MoveLayer::Naval, {wet.x + 8, wet.y + 8}, 20);
        world.spawnUnit(makeUnit(1, map.cellCenter(g), kGunboat, {-1_fx, 0_fx}));
    }

    Command attack;
    attack.tick = 2;
    attack.player = 0;
    attack.type = CommandType::AttackMove;
    attack.units = air;
    attack.target = east;
    world.schedule(attack);
}

}  // namespace

void spawnScenario(World& world, const ScenarioDesc& desc) {
    if (desc.mode == ScenarioMode::Skirmish) {
        spawnSkirmish(world, desc);
        return;
    }
    if (desc.mode == ScenarioMode::AirShow) {
        spawnAirShow(world, desc);
        return;
    }
    Rng rng(desc.seed);
    const Map& map = world.map();
    const FVec2 corners[2] = {
        {map.worldWidth() * 0.2_fx, map.worldHeight() * 0.2_fx},
        {map.worldWidth() * 0.8_fx, map.worldHeight() * 0.8_fx},
    };
    for (TeamId team = 0; team < 2; ++team) {
        for (std::uint32_t i = 0; i < desc.unitsPerTeam; ++i) {
            std::uint16_t kind = rollKind(rng);
            FVec2 facing = (corners[1 - team] - corners[team]).normalized();
            world.spawnUnit(makeUnit(team, randomPassable(map, rng, corners[team], 90_fx), kind, facing));
        }
    }
}

std::vector<Command> ScriptedOrders::generate(const World& world) {
    std::vector<Command> out;
    if (world.tick() % interval_ != 0) return out;
    const Map& map = world.map();
    const auto& reg = world.registry();
    for (TeamId team = 0; team < world.config().teams; ++team) {
        Command c;
        c.tick = world.tick() + 2;
        c.player = team;
        // Mostly attack-moves so the armies actually fight; some plain moves to test both.
        c.type = rng_.below(4) == 0 ? CommandType::Move : CommandType::AttackMove;
        c.target = randomPassable(map, rng_, {rng_.range(0_fx, map.worldWidth()), rng_.range(0_fx, map.worldHeight())}, 20_fx);
        auto view = reg.view<const Owner>();
        for (auto e : view) {
            if (view.get<const Owner>(e).team == team && rng_.below(3) == 0) c.units.push_back(World::idOf(e));
        }
        if (!c.units.empty()) out.push_back(std::move(c));
    }
    return out;
}

}  // namespace rts::sim
