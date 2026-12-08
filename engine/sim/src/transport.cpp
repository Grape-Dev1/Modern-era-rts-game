// Transports: infantry boarding a transport helicopter and being set down elsewhere.
//
// Boarding: each soldier walks to the transport; once close enough while it is (nearly) still,
// the soldier leaves the world and is stored in the transport's Cargo with its health and
// stance. Unloading: the transport flies to the spot and, once there, the passengers come back
// as fresh units on the nearest open ground around it. If the transport is destroyed with
// people aboard, they are lost with it.

#include <algorithm>

#include "rts/sim/world.hpp"

namespace rts::sim {

namespace {
constexpr Fixed kBoardDistance = 12_fx;
constexpr Fixed kBoardMaxSpeedSq = 16_fx;   // the transport must be below 4 m/s
constexpr Fixed kUnloadDistance = 14_fx;
constexpr std::uint16_t kBoardRepathTicks = 20;
}  // namespace

void World::executeBoard(const Command& c) {
    entt::entity t = entityOf(c.targetUnit);
    if (!registry_.valid(t) || !registry_.all_of<Owner, UnitKind, Transform>(t)) return;
    if (registry_.get<Owner>(t).team != c.player || unitDef(registry_.get<UnitKind>(t).id).carries == 0) return;
    for (entt::entity e : ownedUnits(c)) {
        if (!unitDef(registry_.get<UnitKind>(e).id).infantry) continue;
        registry_.remove<MoveOrder>(e);
        registry_.remove<AttackMove>(e);
        registry_.remove<AttackOrder>(e);
        registry_.emplace_or_replace<BoardOrder>(e, BoardOrder{c.targetUnit, 0});
    }
}

void World::executeUnload(const Command& c) {
    for (entt::entity e : ownedUnits(c)) {
        const auto* cargo = registry_.try_get<Cargo>(e);
        if (!cargo || cargo->aboard.empty()) continue;
        FVec2 spot = map_.clampToMap(c.target);
        registry_.emplace_or_replace<UnloadOrder>(e, UnloadOrder{spot});
        registry_.remove<AttackOrder>(e);
        orderMove({e}, spot, false);
    }
}

void World::transportSystem() {
    // 1. Soldiers walking to their ride, and climbing in.
    std::vector<entt::entity> boarded;
    auto walkers = registry_.view<BoardOrder, const Transform, const UnitKind, const Health>();
    for (auto e : walkers) {
        auto& order = walkers.get<BoardOrder>(e);
        entt::entity t = entityOf(order.transport);
        if (!registry_.valid(t) || !registry_.all_of<Transform, Velocity, UnitKind>(t)) {
            registry_.remove<BoardOrder>(e);
            continue;
        }
        const FVec2 at = registry_.get<Transform>(t).pos;
        const FVec2 pos = walkers.get<const Transform>(e).pos;
        auto& cargo = registry_.get_or_emplace<Cargo>(t);
        const bool room = cargo.aboard.size() < unitDef(registry_.get<UnitKind>(t).id).carries;
        if (!room) {
            registry_.remove<BoardOrder>(e);
            continue;
        }
        if ((at - pos).lengthSq() <= kBoardDistance * kBoardDistance &&
            registry_.get<Velocity>(t).v.lengthSq() <= kBoardMaxSpeedSq) {
            Passenger p;
            p.kind = walkers.get<const UnitKind>(e).id;
            p.hp = walkers.get<const Health>(e).hp;
            if (const auto* so = registry_.try_get<Soldier>(e)) p.stance = so->stance;
            cargo.aboard.push_back(p);
            boarded.push_back(e);
            continue;
        }
        if (order.repathIn == 0) {
            orderMove({e}, at, false);
            order.repathIn = kBoardRepathTicks;
        } else {
            --order.repathIn;
        }
    }
    for (entt::entity e : boarded) registry_.destroy(e);

    // 2. Transports setting people down.
    struct Drop {
        TeamId team;
        FVec2 at;
        std::vector<Passenger> people;
    };
    std::vector<Drop> drops;
    std::vector<entt::entity> done;
    auto carriers = registry_.view<UnloadOrder, Cargo, const Transform, const Owner>();
    for (auto e : carriers) {
        const FVec2 pos = carriers.get<const Transform>(e).pos;
        const auto& order = carriers.get<UnloadOrder>(e);
        bool arrived = (order.spot - pos).lengthSq() <= kUnloadDistance * kUnloadDistance || !registry_.all_of<MoveOrder>(e);
        if (!arrived) continue;
        done.push_back(e);
        CellCoord ground = nearestPassable(map_, MoveLayer::Land, map_.cellOf(pos), 10);
        if (!map_.passable(MoveLayer::Land, ground)) continue;  // over open water: keep them aboard
        auto& cargo = carriers.get<Cargo>(e);
        drops.push_back({carriers.get<const Owner>(e).team, map_.cellCenter(ground), std::move(cargo.aboard)});
        cargo.aboard.clear();
    }
    for (entt::entity e : done) registry_.remove<UnloadOrder>(e);
    for (const Drop& d : drops) {
        std::int32_t i = 0;
        for (const Passenger& p : d.people) {
            // A small ring around the landing spot, on open ground.
            const FVec2 offset{Fixed::fromInt(i % 3 - 1) * 2_fx, Fixed::fromInt(i / 3 - 1) * 2_fx};
            FVec2 at = map_.clampToMap(d.at + offset);
            if (!map_.passable(MoveLayer::Land, at)) at = d.at;
            UnitSpawn s;
            s.team = d.team;
            s.kind = p.kind;
            s.pos = at;
            entt::entity u = spawnUnit(s);
            registry_.get<Health>(u).hp = std::clamp(p.hp, 1, registry_.get<Health>(u).maxHp);
            if (auto* so = registry_.try_get<Soldier>(u)) so->stance = p.stance;
            ++i;
        }
    }
}

}  // namespace rts::sim
