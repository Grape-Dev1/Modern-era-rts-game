// Aircraft: helicopters and jets.
//
// The simulation stays flat: an aircraft is a unit on the Air move layer, which ignores terrain,
// pathfinding and crowding. What makes it an aircraft is who can shoot it (only weapons that ask
// for kTargetAir while it is in the air) and, for jets, how it flies:
//  - a jet never stops in the air. Every tick this system picks the waypoint it steers for:
//    the target and then a point past it on a strike run, a circle around a patrol point, or
//    its airfield when it is out of ammunition;
//  - each trip carries `sortieShots` shots. After the last one the jet flies home, lands and
//    rearms for `rearmTicks`. A jet with no airfield left circles where it is and can't rearm.
// Helicopters use ordinary move orders; this system leaves them alone.

#include "rts/sim/world.hpp"

namespace rts::sim {

namespace {
constexpr Fixed kLandDistance = 25_fx;     // this close to its airfield, a returning jet lands
constexpr Fixed kPassTrigger = 30_fx;      // this close to the target, a strike run turns into a pass
constexpr Fixed kPassLength = 220_fx;      // how far past the target a jet flies before turning back
constexpr Fixed kPassDone = 45_fx;
constexpr Fixed kOrbitRadius = 60_fx;  // the ring flown is about 85 m out: inside the jet's own vision
constexpr Fixed kParkSpacing = 9_fx;
}  // namespace

bool World::airborne(entt::entity e) const {
    const auto* mob = registry_.try_get<Mobility>(e);
    if (!mob || mob->layer != MoveLayer::Air) return false;
    const auto* ac = registry_.try_get<Aircraft>(e);
    return !ac || !ac->landed;
}

ArmorClass World::armorOf(entt::entity e) const {
    ArmorClass a = unitDef(registry_.get<UnitKind>(e).id).armor;
    // A jet parked on its airfield is a thin-skinned vehicle like any other.
    if (a == ArmorClass::Aircraft && !airborne(e)) return ArmorClass::Light;
    return a;
}

entt::entity World::findAirBase(TeamId team, std::uint16_t homeKind, FVec2 from) const {
    entt::entity best = entt::null;
    Fixed bestD2 = Fixed::max();
    auto view = registry_.view<const Building, const Owner, const Transform, const UnitKind>();
    for (auto e : view) {
        if (view.get<const Owner>(e).team != team || view.get<const UnitKind>(e).id != homeKind) continue;
        if (!view.get<const Building>(e).complete) continue;
        Fixed d2 = (view.get<const Transform>(e).pos - from).lengthSq();
        if (d2 < bestD2 || (d2 == bestD2 && idOf(e) < idOf(best))) {
            best = e;
            bestD2 = d2;
        }
    }
    return best;
}

void World::airSystem() {
    auto view = registry_.view<Aircraft, Transform, Velocity, const Owner, const UnitKind>();
    for (auto e : view) {
        auto& ac = view.get<Aircraft>(e);
        auto& tr = view.get<Transform>(e);
        auto& vel = view.get<Velocity>(e);
        const TeamId team = view.get<const Owner>(e).team;
        const UnitDef& def = unitDef(view.get<const UnitKind>(e).id);
        if (def.air != AirRole::Jet) continue;

        // New orders from the player or the computer.
        const bool outOfAmmo = def.sortieShots > 0 && ac.ammo == 0;
        if (auto* mo = registry_.try_get<MoveOrder>(e)) {
            if (!outOfAmmo) {
                ac.anchor = mo->slot;
                ac.hasAnchor = true;
                ac.returning = false;
                ac.landed = false;
            }
            registry_.remove<MoveOrder>(e);
        }
        const auto* order = registry_.try_get<AttackOrder>(e);
        if (order && (outOfAmmo || order->groundOnly)) {
            registry_.remove<AttackOrder>(e);
            order = nullptr;
        }
        if (outOfAmmo && !ac.landed) {
            ac.returning = true;
            registry_.remove<AttackMove>(e);
        }

        if (ac.landed) {
            vel.v = {};
            if (ac.rearmLeft > 0 && --ac.rearmLeft == 0) ac.ammo = def.sortieShots;
            if (!order) continue;
            ac.landed = false;  // scramble for the strike
            ac.rearmLeft = 0;
        }

        // Strike run: fly at the target, over it, out the far side, and back again.
        if (order) {
            entt::entity t = entityOf(order->target);
            if (!registry_.valid(t) || !registry_.all_of<Transform, Health>(t)) {
                registry_.remove<AttackOrder>(e);
                ac.anchor = tr.pos;
                ac.hasAnchor = true;
            } else {
                FVec2 target = registry_.get<Transform>(t).pos;
                ac.returning = false;
                if (!ac.passing) {
                    ac.waypoint = target;
                    if ((target - tr.pos).lengthSq() < kPassTrigger * kPassTrigger) {
                        FVec2 dir = vel.v.normalized();
                        if (dir.lengthSq() == 0_fx) dir = tr.facing;
                        ac.passPoint = map_.clampToMap(target + dir * kPassLength);
                        ac.passing = true;
                    }
                }
                if (ac.passing) {
                    ac.waypoint = ac.passPoint;
                    if ((ac.passPoint - tr.pos).lengthSq() < kPassDone * kPassDone) ac.passing = false;
                }
                continue;
            }
        }
        ac.passing = false;

        // Home to rearm, or circle a patrol point.
        if (ac.returning || !ac.hasAnchor) {
            entt::entity base = entityOf(ac.home);
            if (ac.home == kNoEntity || !registry_.valid(base) || !registry_.all_of<Building, Owner>(base) ||
                registry_.get<Owner>(base).team != team || !registry_.get<Building>(base).complete) {
                base = findAirBase(team, def.homeKind, tr.pos);
                ac.home = base == entt::null ? kNoEntity : idOf(base);
            }
            if (base == entt::null) {
                // Nowhere to land: stay up and circle.
                if (!ac.hasAnchor) ac.anchor = tr.pos;
                ac.hasAnchor = true;
            } else {
                // Each jet has its own parking spot along the runway.
                const FVec2 centre = registry_.get<Transform>(base).pos;
                const auto slot = static_cast<std::int32_t>(idOf(e) % 6) - 3;
                const FVec2 park = map_.clampToMap(centre + FVec2{kParkSpacing * slot + kParkSpacing / 2, 0_fx});
                ac.waypoint = park;
                if ((park - tr.pos).lengthSq() < kLandDistance * kLandDistance) {
                    ac.landed = true;
                    ac.returning = false;
                    ac.hasAnchor = false;
                    tr.pos = park;
                    vel.v = {};
                    ac.rearmLeft = ac.ammo < def.sortieShots ? def.rearmTicks : 0;
                }
                continue;
            }
        }
        // Circle the anchor: head for it from afar, then fly a ring around it.
        FVec2 out = tr.pos - ac.anchor;
        Fixed dist = out.length();
        if (dist > kOrbitRadius * 2 || dist.raw() == 0) {
            ac.waypoint = ac.anchor;
            if (dist.raw() == 0) ac.waypoint = ac.anchor + tr.facing * kOrbitRadius;
        } else {
            FVec2 radial = out / dist;
            FVec2 tangent{-radial.y, radial.x};
            ac.waypoint = map_.clampToMap(ac.anchor + radial * kOrbitRadius + tangent * kOrbitRadius);
        }
    }
}

}  // namespace rts::sim
