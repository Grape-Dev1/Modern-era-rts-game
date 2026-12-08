#include "rts/sim/scenario.hpp"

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

void spawnScenario(World& world, const ScenarioDesc& desc) {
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
