// Combat: picking targets, firing, projectiles, damage and death.
//
// How a shot works:
//  1. targetingSystem picks a target for every weapon (time-sliced, so each unit searches a few
//     times per second rather than every tick).
//  2. weaponSystem fires ready weapons. The hit roll happens here, with the world's deterministic
//     RNG, and the result travels with the projectile.
//  3. projectileSystem moves projectiles; on arrival they deal direct and splash damage.
//  4. deathSystem removes units whose hit points reached zero.

#include <algorithm>

#include "rts/sim/world.hpp"

namespace rts::sim {

namespace {
constexpr std::uint32_t kSearchInterval = 4;     // a unit without a target looks for one every 4 ticks
constexpr std::uint32_t kReevaluateInterval = 20;  // and reconsiders its current target once a second
constexpr std::uint16_t kRepathTicks = 20;
constexpr Fixed kMovingSpeedSq = 1_fx;            // above 1 m/s a unit counts as moving
constexpr Fixed kMovingFirePenalty = 0.6_fx;
constexpr Fixed kMovingTargetPenalty = 0.85_fx;
constexpr Fixed kMissSpread = 4_fx;

// Suppression added to soldiers near an impact, by damage type.
constexpr Fixed kSuppression[kDamageTypeCount] = {7_fx, 12_fx, 18_fx, 45_fx, 6_fx};

std::int32_t effectiveness(const WeaponDef& w, ArmorClass a) {
    return kDamageTable[static_cast<std::size_t>(w.damageType)][static_cast<std::size_t>(a)];
}
}  // namespace

void World::buildCombatGrid() {
    bucketsX_ = (map_.width() + kBucketCells - 1) / kBucketCells;
    bucketsY_ = (map_.height() + kBucketCells - 1) / kBucketCells;
    bucketHead_.assign(static_cast<std::size_t>(bucketsX_ * bucketsY_), -1);
    combatants_.clear();
    auto view = registry_.view<const Transform, const Owner, const Health, const UnitKind>();
    for (auto e : view) {
        combatants_.push_back({e, view.get<const Transform>(e).pos, view.get<const Owner>(e).team, armorOf(e), airborne(e)});
    }
    bucketNext_.assign(combatants_.size(), -1);
    for (std::size_t i = 0; i < combatants_.size(); ++i) {
        CellCoord c = map_.cellOf(map_.clampToMap(combatants_[i].pos));
        auto b = static_cast<std::size_t>((c.y / kBucketCells) * bucketsX_ + c.x / kBucketCells);
        bucketNext_[i] = bucketHead_[b];
        bucketHead_[b] = static_cast<std::int32_t>(i);
    }
}

bool World::canEngage(TeamId team, FVec2 from, const WeaponDef& w, std::uint32_t targetId, bool explicitOrder) const {
    if (targetId == kNoEntity) return false;
    entt::entity t = entityOf(targetId);
    if (!registry_.valid(t)) return false;
    const auto* owner = registry_.try_get<Owner>(t);
    const auto* tr = registry_.try_get<Transform>(t);
    const auto* kind = registry_.try_get<UnitKind>(t);
    if (!owner || !tr || !kind || !registry_.all_of<Health>(t) || !hostile(owner->team, team)) return false;
    ArmorClass armor = armorOf(t);
    // Never waste time on something this weapon cannot hurt (rifles against tanks or concrete).
    if (scaledDamage(w.damage, w.damageType, armor) <= 0) return false;
    if (!explicitOrder && !weaponWantsTarget(w, armor)) return false;
    Fixed d2 = (tr->pos - from).lengthSq();
    if (d2 > w.range * w.range || d2 < w.minRange * w.minRange) return false;
    return fog_.visible(team, map_.cellOf(tr->pos));
}

std::uint32_t World::findTarget(TeamId team, FVec2 from, const WeaponDef& w) const {
    const Fixed bucketSize = map_.cellSize() * kBucketCells;
    CellCoord c = map_.cellOf(map_.clampToMap(from));
    std::int32_t bx = c.x / kBucketCells, by = c.y / kBucketCells;
    auto reach = static_cast<std::int32_t>((w.range / bucketSize).toInt()) + 1;
    const Fixed maxD2 = w.range * w.range, minD2 = w.minRange * w.minRange;

    std::uint32_t best = kNoEntity;
    std::int32_t bestEff = 0;
    Fixed bestD2 = Fixed::max();
    for (std::int32_t y = std::max(0, by - reach); y <= std::min(bucketsY_ - 1, by + reach); ++y) {
        for (std::int32_t x = std::max(0, bx - reach); x <= std::min(bucketsX_ - 1, bx + reach); ++x) {
            for (std::int32_t i = bucketHead_[static_cast<std::size_t>(y * bucketsX_ + x)]; i != -1;
                 i = bucketNext_[static_cast<std::size_t>(i)]) {
                const Combatant& cand = combatants_[static_cast<std::size_t>(i)];
                if (!hostile(cand.team, team) || !weaponWantsTarget(w, cand.armor) || scaledDamage(w.damage, w.damageType, cand.armor) <= 0) continue;
                Fixed d2 = (cand.pos - from).lengthSq();
                if (d2 > maxD2 || d2 < minD2) continue;
                if (!fog_.visible(team, map_.cellOf(cand.pos))) continue;
                std::int32_t eff = effectiveness(w, cand.armor);
                std::uint32_t id = idOf(cand.e);
                // Best: the target this weapon hurts most, then the closest, then the lowest id.
                if (eff > bestEff || (eff == bestEff && (d2 < bestD2 || (d2 == bestD2 && id < best)))) {
                    best = id;
                    bestEff = eff;
                    bestD2 = d2;
                }
            }
        }
    }
    return best;
}

void World::targetingSystem() {
    auto view = registry_.view<Combat, const Transform, const Owner, const UnitKind>();
    for (auto e : view) {
        auto& combat = view.get<Combat>(e);
        const FVec2 pos = view.get<const Transform>(e).pos;
        const TeamId team = view.get<const Owner>(e).team;
        const UnitDef& def = unitDef(view.get<const UnitKind>(e).id);
        const auto* order = registry_.try_get<AttackOrder>(e);
        const bool plainMove = registry_.all_of<MoveOrder>(e) && !registry_.all_of<AttackMove>(e) && !order;
        const std::uint32_t slice = tick_ + idOf(e);

        combat.engaged = false;
        combat.mustStop = false;
        if (const auto* ac = registry_.try_get<Aircraft>(e); ac && (ac->landed || (def.sortieShots > 0 && ac->ammo == 0))) {
            combat.target.fill(kNoEntity);  // parked, or nothing left to shoot with
            continue;
        }
        for (std::size_t i = 0; i < def.weaponCount; ++i) {
            const WeaponDef& w = def.weapons[i];
            std::uint32_t& target = combat.target[i];
            if (order && order->groundOnly && w.indirect) {
                // Barrage order: the gun shoots at the ground spot, handled by the weapon system.
                target = kNoEntity;
                Fixed d2 = (order->ground - pos).lengthSq();
                if (d2 <= w.range * w.range && d2 >= w.minRange * w.minRange) {
                    combat.engaged = true;
                    combat.mustStop = true;
                }
                continue;
            }
            if (order && order->target != kNoEntity && canEngage(team, pos, w, order->target, true)) {
                target = order->target;
            } else {
                bool valid = canEngage(team, pos, w, target, false);
                if (!valid ? slice % kSearchInterval == 0 : slice % kReevaluateInterval == 0) {
                    target = findTarget(team, pos, w);
                } else if (!valid) {
                    target = kNoEntity;
                }
            }
            if (target == kNoEntity) continue;
            combat.engaged = true;
            // On a plain move the unit keeps driving; weapons that must stop simply hold fire.
            if (!w.fireOnMove && !plainMove) combat.mustStop = true;
        }
    }
}

void World::attackOrderSystem() {
    std::vector<entt::entity> finished;
    auto view = registry_.view<AttackOrder, const Transform, const Owner, const UnitKind>();
    for (auto e : view) {
        auto& order = view.get<AttackOrder>(e);
        const FVec2 pos = view.get<const Transform>(e).pos;
        const TeamId team = view.get<const Owner>(e).team;
        const UnitDef& def = unitDef(view.get<const UnitKind>(e).id);
        if (def.air == AirRole::Jet) continue;  // jets fly their own strike runs (air.cpp)

        FVec2 goal;
        bool inRange = false;
        if (order.groundOnly) {
            goal = order.ground;
            Fixed d2 = (goal - pos).lengthSq();
            const WeaponDef& w = def.weapons[0];
            inRange = d2 <= w.range * w.range && d2 >= w.minRange * w.minRange;
        } else {
            entt::entity t = entityOf(order.target);
            if (!registry_.valid(t) || !registry_.all_of<Health, Transform>(t)) {
                finished.push_back(e);
                continue;
            }
            goal = registry_.get<Transform>(t).pos;
            for (std::size_t i = 0; i < def.weaponCount; ++i) inRange = inRange || canEngage(team, pos, def.weapons[i], order.target, true);
        }

        if (inRange) {
            registry_.remove<MoveOrder>(e);
            order.repathIn = 0;
        } else if (order.repathIn == 0) {
            orderMove({e}, goal, false);
            order.repathIn = kRepathTicks;
        } else {
            --order.repathIn;
        }
    }
    for (entt::entity e : finished) registry_.remove<AttackOrder>(e);
}

void World::weaponSystem() {
    auto view = registry_.view<Combat, const Transform, const Velocity, const Owner, const UnitKind>();
    for (auto e : view) {
        auto& combat = view.get<Combat>(e);
        const auto& tr = view.get<const Transform>(e);
        const bool moving = view.get<const Velocity>(e).v.lengthSq() > kMovingSpeedSq;
        const TeamId team = view.get<const Owner>(e).team;
        const std::uint16_t kind = view.get<const UnitKind>(e).id;
        const UnitDef& def = unitDef(kind);
        const auto* order = registry_.try_get<AttackOrder>(e);
        const auto* shooterSoldier = registry_.try_get<Soldier>(e);
        // Retreating soldiers run instead of shooting.
        const bool holdFire = shooterSoldier && shooterSoldier->behavior == Behavior::Retreat;
        auto* aircraft = registry_.try_get<Aircraft>(e);
        const bool noAmmo = aircraft && (aircraft->landed || (def.sortieShots > 0 && aircraft->ammo == 0));

        for (std::size_t i = 0; i < def.weaponCount; ++i) {
            auto& cooldown = combat.cooldown[i];
            if (cooldown > 0) {
                --cooldown;
                continue;
            }
            const WeaponDef& w = def.weapons[i];
            if ((moving && !w.fireOnMove) || holdFire || noAmmo) continue;

            FVec2 aim;
            std::uint32_t targetId = kNoEntity;
            bool targetMoving = false;
            bool targetAir = false;
            Fixed targetProtection = 1_fx;
            if (order && order->groundOnly && w.indirect) {
                aim = order->ground;
                Fixed d2 = (aim - tr.pos).lengthSq();
                if (d2 > w.range * w.range || d2 < w.minRange * w.minRange) continue;
            } else {
                bool explicitTarget = order && order->target == combat.target[i];
                if (!canEngage(team, tr.pos, w, combat.target[i], explicitTarget)) continue;
                targetId = combat.target[i];
                entt::entity t = entityOf(targetId);
                aim = registry_.get<Transform>(t).pos;
                if (const auto* v = registry_.try_get<Velocity>(t)) targetMoving = v->v.lengthSq() > 4_fx;
                targetProtection = protection(t);
                targetAir = airborne(t);
            }

            Fixed dist = (aim - tr.pos).length();
            Projectile p;
            p.from = tr.pos;
            p.pos = tr.pos;
            p.prevPos = tr.pos;
            p.team = team;
            p.shooterKind = kind;
            p.weapon = static_cast<std::uint8_t>(i);
            p.air = targetAir;
            if (w.indirect) {
                // Lobbed shell: lands somewhere around the aim point and hurts whatever is there.
                FVec2 offset;
                for (int attempt = 0; attempt < 8; ++attempt) {
                    offset = {rng_.range(-w.scatter, w.scatter), rng_.range(-w.scatter, w.scatter)};
                    if (offset.lengthSq() <= w.scatter * w.scatter) break;
                }
                p.to = map_.clampToMap(aim + offset);
                p.arcHeight = dist / 3;
            } else {
                Fixed t = w.range.raw() > 0 ? min(dist / w.range, 1_fx) : 0_fx;
                Fixed chance = lerp(w.accuracy, w.accuracyAtRange, t);
                if (moving && !aircraft) chance = chance * kMovingFirePenalty;  // aircraft fire guided or stabilised weapons
                if (targetMoving) chance = chance * kMovingTargetPenalty;
                chance = chance * targetProtection;
                // Suppressed soldiers fire wildly: at full suppression only half as well.
                if (shooterSoldier) chance = chance * (1_fx - shooterSoldier->suppression / 200);
                p.hits = rng_.unit() < chance;
                p.target = p.hits ? targetId : kNoEntity;
                p.to = aim;
                if (!p.hits) p.to = map_.clampToMap(aim + FVec2{rng_.range(-kMissSpread, kMissSpread), rng_.range(-kMissSpread, kMissSpread)});
            }
            Fixed speedPerTick = w.projectileSpeed * kDt;
            auto ticks = speedPerTick.raw() > 0 ? (dist / speedPerTick).toInt() + 1 : 1;
            p.totalTicks = static_cast<std::uint16_t>(std::clamp<std::int64_t>(ticks, 1, 600));
            p.ticksLeft = p.totalTicks;

            auto shot = registry_.create();
            registry_.emplace<Projectile>(shot, p);
            cooldown = w.reloadTicks;
            if (aircraft && def.sortieShots > 0 && aircraft->ammo > 0) --aircraft->ammo;
            events_.push_back({SimEvent::Type::Fire, tr.pos, team, kind, p.weapon, false});
        }
    }
}

Fixed World::protection(entt::entity e) const {
    const auto* soldier = registry_.try_get<Soldier>(e);
    if (!soldier) return 1_fx;
    // Cover 100 halves the chance to be hit; lying prone halves it again.
    Fixed p = 1_fx - Fixed::fromInt(map_.cover(map_.cellOf(registry_.get<Transform>(e).pos))) / 200;
    if (soldier->behavior == Behavior::Prone) p = p / 2;
    return p;
}

void World::applyDamage(entt::entity target, std::int32_t damage, DamageType type) {
    if (damage <= 0 || !registry_.valid(target)) return;
    auto* hp = registry_.try_get<Health>(target);
    const auto* kind = registry_.try_get<UnitKind>(target);
    if (!hp || !kind || hp->hp <= 0) return;
    std::int32_t dealt = scaledDamage(damage, type, armorOf(target));
    if (dealt <= 0) return;
    hp->hp -= dealt;
    if (auto* soldier = registry_.try_get<Soldier>(target)) {
        soldier->morale = max(0_fx, soldier->morale - Fixed::fromInt(dealt) * 0.4_fx);
        soldier->suppression = min(100_fx, soldier->suppression + 20_fx);
    }
    if (hp->hp <= 0) dead_.push_back(target);
}

void World::projectileSystem() {
    std::vector<entt::entity> landed;
    auto view = registry_.view<Projectile>();
    for (auto e : view) {
        auto& p = view.get<Projectile>(e);
        p.prevPos = p.pos;
        --p.ticksLeft;
        Fixed t = Fixed::one() - Fixed::fromRatio(p.ticksLeft, p.totalTicks);
        p.pos = p.from + (p.to - p.from) * t;
        if (p.ticksLeft > 0) continue;

        landed.push_back(e);
        const WeaponDef& w = unitDef(p.shooterKind).weapons[p.weapon];
        if (p.hits) applyDamage(entityOf(p.target), w.damage, w.damageType);
        if (w.splashRadius > 0_fx) {
            // Splash falls off linearly to zero at the edge of the blast. The direct target is
            // already hit in full, so it is skipped here.
            const Fixed r = w.splashRadius;
            const Fixed bucketSize = map_.cellSize() * kBucketCells;
            CellCoord c = map_.cellOf(p.to);
            std::int32_t bx = c.x / kBucketCells, by = c.y / kBucketCells;
            auto reach = static_cast<std::int32_t>((r / bucketSize).toInt()) + 1;
            for (std::int32_t y = std::max(0, by - reach); y <= std::min(bucketsY_ - 1, by + reach); ++y) {
                for (std::int32_t x = std::max(0, bx - reach); x <= std::min(bucketsX_ - 1, bx + reach); ++x) {
                    for (std::int32_t i = bucketHead_[static_cast<std::size_t>(y * bucketsX_ + x)]; i != -1;
                         i = bucketNext_[static_cast<std::size_t>(i)]) {
                        const Combatant& cand = combatants_[static_cast<std::size_t>(i)];
                        if (!hostile(cand.team, p.team) || cand.air != p.air || (p.hits && idOf(cand.e) == p.target)) continue;
                        Fixed d2 = (cand.pos - p.to).lengthSq();
                        if (d2 >= r * r) continue;
                        Fixed falloff = (Fixed::one() - sqrt(d2) / r) * protection(cand.e);
                        applyDamage(cand.e, static_cast<std::int32_t>((Fixed::fromInt(w.damage) * falloff).toInt()), w.damageType);
                    }
                }
            }
        }
        // Near misses pin soldiers down; heavy shells leave craters that become cover.
        suppress(p.to, max(5_fx, w.splashRadius * 2), p.team, kSuppression[static_cast<std::size_t>(w.damageType)]);
        if (w.damageType == DamageType::HighExplosive) map_.addFeature(map_.cellOf(p.to), Feature::Crater, 35);
        events_.push_back({SimEvent::Type::Impact, p.to, p.team, p.shooterKind, p.weapon, p.hits});
    }
    for (entt::entity e : landed) registry_.destroy(e);
}

void World::deathSystem() {
    for (entt::entity e : dead_) {
        if (!registry_.valid(e)) continue;
        const auto& tr = registry_.get<Transform>(e);
        const std::uint16_t kind = registry_.get<UnitKind>(e).id;
        // Losing a friend shakes the soldiers around; a destroyed vehicle leaves a wreck to hide behind.
        moraleShock(tr.pos, registry_.get<Owner>(e).team, unitDef(kind).infantry ? 12_fx : 20_fx);
        if (unitDef(kind).building) {
            setFootprint(tr.pos, unitDef(kind).footprint, false);
        } else if (!unitDef(kind).infantry) {
            map_.addFeature(map_.cellOf(tr.pos), Feature::Wreck, 60);
        }
        events_.push_back({SimEvent::Type::Death, tr.pos, registry_.get<Owner>(e).team, registry_.get<UnitKind>(e).id, 0, false});
        registry_.destroy(e);
    }
    dead_.clear();
}

}  // namespace rts::sim
