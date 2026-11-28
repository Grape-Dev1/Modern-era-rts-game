#include "rts/sim/scenario.hpp"

namespace rts::sim {

namespace {

UnitSpawn makeUnit(TeamId team, FVec2 pos, std::uint16_t kind) {
    UnitSpawn s;
    s.team = team;
    s.pos = pos;
    s.kind = kind;
    switch (kind) {
        case kInfantry:
            s.mobility = {4_fx, 8_fx, 0.6_fx, MoveLayer::Land};
            s.visionRange = 50_fx;
            break;
        case kIfv:
            s.mobility = {10_fx, 6_fx, 2_fx, MoveLayer::Land};
            s.visionRange = 70_fx;
            break;
        default:
            s.mobility = {9_fx, 5_fx, 2.2_fx, MoveLayer::Land};
            s.visionRange = 60_fx;
            break;
    }
    return s;
}

FVec2 randomPassable(const Map& map, Rng& rng, FVec2 center, Fixed halfSize) {
    for (int attempt = 0; attempt < 64; ++attempt) {
        FVec2 p = map.clampToMap({center.x + rng.range(-halfSize, halfSize), center.y + rng.range(-halfSize, halfSize)});
        if (map.passable(MoveLayer::Land, p)) return p;
    }
    return map.cellCenter(nearestPassable(map, MoveLayer::Land, map.cellOf(center), 128));
}

}  // namespace

void spawnScenario(World& world, const ScenarioDesc& desc) {
    Rng rng(desc.seed);
    const Map& map = world.map();
    const FVec2 corners[2] = {
        {map.worldWidth() * 0.2_fx, map.worldHeight() * 0.2_fx},
        {map.worldWidth() * 0.8_fx, map.worldHeight() * 0.8_fx},
    };
    for (TeamId team = 0; team < 2; ++team) {
        for (std::uint32_t i = 0; i < desc.unitsPerTeam; ++i) {
            std::uint32_t roll = rng.below(100);
            std::uint16_t kind = roll < 60 ? kInfantry : (roll < 85 ? kIfv : kTank);
            world.spawnUnit(makeUnit(team, randomPassable(map, rng, corners[team], 90_fx), kind));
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
        c.type = CommandType::Move;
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
