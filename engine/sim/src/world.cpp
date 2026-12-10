#include "rts/sim/world.hpp"

#include <algorithm>

#include "rts/core/hash.hpp"

namespace rts::sim {

namespace {
constexpr Fixed kArriveDistance = 0.4_fx;
constexpr Fixed kProgressEpsilon = 0.05_fx;
constexpr std::uint16_t kStuckNearTicks = 60;    // 3 s without progress near the goal: done
constexpr std::uint16_t kGiveUpTicks = 200;      // 10 s without progress anywhere: done
constexpr Fixed kMaxPushPerTick = 0.5_fx;
constexpr Fixed kFormationGap = 1.5_fx;
}  // namespace

World::World(const WorldConfig& config)
    : config_(config),
      map_(config.map),
      fog_(config.map.width, config.map.height, config.teams),
      rng_(config.seed) {
    autonomy_.fill(Autonomy::Full);
    thinkTicks_.fill(10);
    for (std::uint32_t t = 0; t < kMaxTeams; ++t) players_[t].alliance = static_cast<std::uint8_t>(t);
}

void World::setSoldierProfile(TeamId team, Autonomy autonomy, std::uint8_t thinkTicks) {
    autonomy_[team % kMaxTeams] = autonomy;
    thinkTicks_[team % kMaxTeams] = std::max<std::uint8_t>(thinkTicks, 1);
}

entt::entity World::spawnUnit(const UnitSpawn& s) {
    const UnitDef& def = unitDef(s.kind);
    if (def.building) return spawnBuilding(s.team, s.kind, s.pos, true);
    auto e = registry_.create();
    FVec2 pos = map_.clampToMap(s.pos);
    FVec2 facing = s.facing.normalized();
    if (facing.lengthSq() == 0_fx) facing = {0_fx, 1_fx};
    registry_.emplace<Transform>(e, Transform{pos, pos, facing});
    registry_.emplace<Velocity>(e);
    registry_.emplace<Mobility>(e, Mobility{def.maxSpeed, def.accel, def.radius, def.layer});
    registry_.emplace<Owner>(e, Owner{s.team});
    registry_.emplace<Vision>(e, Vision{def.vision});
    registry_.emplace<UnitKind>(e, UnitKind{s.kind});
    registry_.emplace<Health>(e, Health{def.maxHp, def.maxHp});
    if (def.weaponCount > 0) registry_.emplace<Combat>(e);
    if (def.air != AirRole::None) {
        Aircraft ac;
        ac.ammo = def.sortieShots;
        ac.anchor = pos;
        ac.waypoint = pos;
        registry_.emplace<Aircraft>(e, ac);
    }
    if (def.infantry) {
        Soldier soldier;
        soldier.thinkIn = static_cast<std::uint16_t>(1 + idOf(e) % 10);  // spread decisions over ticks
        registry_.emplace<Soldier>(e, soldier);
    }
    return e;
}

bool World::schedule(Command command) {
    if (command.tick < tick_) return false;
    pending_[command.tick].push_back(std::move(command));
    return true;
}

void World::step() {
    events_.clear();
    executeCommands();
    buildCombatGrid();
    targetingSystem();
    attackOrderSystem();
    airSystem();
    transportSystem();
    soldierAiSystem();
    movementSystem();
    weaponSystem();
    projectileSystem();
    deathSystem();
    constructionSystem();
    productionSystem();
    captureSystem();
    economySystem();
    aiSystem();
    fogSystem();
    lastChecksum_ = computeChecksum();
    ++tick_;
}

void World::executeCommands() {
    auto it = pending_.find(tick_);
    if (it == pending_.end()) return;
    std::vector<Command> cmds = std::move(it->second);
    pending_.erase(it);
    // Same order on every machine regardless of arrival order: by player, then queue order.
    std::stable_sort(cmds.begin(), cmds.end(), [](const Command& a, const Command& b) { return a.player < b.player; });
    for (const Command& c : cmds) {
        switch (c.type) {
            case CommandType::Move:
            case CommandType::AttackMove: executeMove(c); break;
            case CommandType::Stop: executeStop(c); break;
            case CommandType::Attack: executeAttack(c); break;
            case CommandType::AttackGround: executeAttackGround(c); break;
            case CommandType::SetAutonomy: executeSetAutonomy(c); break;
            case CommandType::SetStance: executeSetStance(c); break;
            case CommandType::Build: executeBuild(c); break;
            case CommandType::Train: executeTrain(c); break;
            case CommandType::SetRally: executeSetRally(c); break;
            case CommandType::CancelTrain: executeCancelTrain(c); break;
            case CommandType::Board: executeBoard(c); break;
            case CommandType::Unload: executeUnload(c); break;
        }
    }
}

std::vector<entt::entity> World::ownedUnits(const Command& c) const {
    std::vector<std::uint32_t> ids = c.units;
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    std::vector<entt::entity> out;
    out.reserve(ids.size());
    for (std::uint32_t id : ids) {
        entt::entity e = entityOf(id);
        if (!registry_.valid(e)) continue;
        const auto* owner = registry_.try_get<Owner>(e);
        if (!owner || owner->team != c.player || !registry_.all_of<Transform, Mobility>(e)) continue;
        out.push_back(e);
    }
    return out;
}

void World::executeStop(const Command& c) {
    for (entt::entity e : ownedUnits(c)) {
        registry_.remove<MoveOrder>(e);
        registry_.remove<AttackMove>(e);
        registry_.remove<AttackOrder>(e);
        registry_.remove<BoardOrder>(e);
        registry_.remove<UnloadOrder>(e);
        if (auto* combat = registry_.try_get<Combat>(e)) combat->target.fill(kNoEntity);
    }
}

void World::executeMove(const Command& c) {
    std::vector<entt::entity> units = ownedUnits(c);
    for (entt::entity e : units) {
        registry_.remove<AttackOrder>(e);
        registry_.remove<BoardOrder>(e);
        registry_.remove<UnloadOrder>(e);
    }
    orderMove(units, c.target, c.type == CommandType::AttackMove);
}

void World::executeAttack(const Command& c) {
    entt::entity target = entityOf(c.targetUnit);
    if (!registry_.valid(target) || !registry_.all_of<Health, Owner>(target)) return;
    if (registry_.get<Owner>(target).team == c.player) return;  // no friendly fire orders
    const ArmorClass armor = armorOf(target);
    for (entt::entity e : ownedUnits(c)) {
        if (!registry_.all_of<Combat>(e)) continue;
        // Units that cannot hurt the target (a tank against a helicopter) ignore the order.
        const UnitDef& def = unitDef(registry_.get<UnitKind>(e).id);
        bool canHurt = false;
        for (std::size_t i = 0; i < def.weaponCount; ++i)
            canHurt = canHurt || scaledDamage(def.weapons[i].damage, def.weapons[i].damageType, armor) > 0;
        if (!canHurt) continue;
        registry_.remove<MoveOrder>(e);
        registry_.remove<AttackMove>(e);
        registry_.emplace_or_replace<AttackOrder>(e, AttackOrder{c.targetUnit, {}, false, 0});
    }
}

void World::executeAttackGround(const Command& c) {
    FVec2 spot = map_.clampToMap(c.target);
    for (entt::entity e : ownedUnits(c)) {
        const auto* kind = registry_.try_get<UnitKind>(e);
        if (!kind || !registry_.all_of<Combat>(e)) continue;
        const UnitDef& def = unitDef(kind->id);
        if (def.weaponCount == 0 || !def.weapons[0].indirect) continue;  // only artillery shells a spot
        registry_.remove<MoveOrder>(e);
        registry_.remove<AttackMove>(e);
        registry_.emplace_or_replace<AttackOrder>(e, AttackOrder{kNoEntity, spot, true, 0});
    }
}

void World::executeSetAutonomy(const Command& c) {
    if (c.param > static_cast<std::uint8_t>(Autonomy::Full) || c.player >= kMaxTeams) return;
    autonomy_[c.player] = static_cast<Autonomy>(c.param);
}

void World::executeSetStance(const Command& c) {
    if (c.param > static_cast<std::uint8_t>(Stance::HoldPosition)) return;
    for (entt::entity e : ownedUnits(c)) {
        if (auto* soldier = registry_.try_get<Soldier>(e)) soldier->stance = static_cast<Stance>(c.param);
    }
}

void World::orderMove(const std::vector<entt::entity>& units, FVec2 rawTarget, bool attackMove) {
    struct Member {
        entt::entity e;
        FVec2 pos;
        Fixed fwd;
        Fixed right;
    };
    std::vector<Member> members;
    Fixed maxRadius = 0_fx;
    FVec2 sum{};
    for (entt::entity e : units) {
        const auto& tr = registry_.get<Transform>(e);
        const auto& mob = registry_.get<Mobility>(e);
        members.push_back({e, tr.pos, {}, {}});
        sum += tr.pos;
        maxRadius = max(maxRadius, mob.radius);
        if (attackMove) registry_.emplace_or_replace<AttackMove>(e);
        else registry_.remove<AttackMove>(e);
    }
    if (members.empty()) return;

    const auto n = static_cast<std::int64_t>(members.size());
    FVec2 target = map_.clampToMap(rawTarget);
    FVec2 centroid = sum / Fixed::fromInt(n);
    FVec2 forward = (target - centroid).normalized();
    if (forward.lengthSq() == 0_fx) forward = {0_fx, 1_fx};
    FVec2 right{forward.y, -forward.x};

    // Square-ish grid of slots, front row facing the direction of travel.
    auto cols = static_cast<std::int64_t>(isqrt(static_cast<std::uint64_t>(n - 1))) + 1;
    std::int64_t rows = (n + cols - 1) / cols;
    Fixed spacing = maxRadius * 2 + kFormationGap;

    for (auto& m : members) {
        FVec2 rel = m.pos - centroid;
        m.fwd = rel.dot(forward);
        m.right = rel.dot(right);
    }
    // Units already in front take the front row; within a row, left to right.
    std::stable_sort(members.begin(), members.end(), [](const Member& a, const Member& b) { return a.fwd > b.fwd; });
    for (std::int64_t r = 0; r < rows; ++r) {
        auto begin = members.begin() + r * cols;
        auto end = members.begin() + std::min(n, (r + 1) * cols);
        std::stable_sort(begin, end, [](const Member& a, const Member& b) { return a.right < b.right; });
    }

    Fixed halfExtent = spacing * std::max(cols, rows) / 2;
    std::shared_ptr<const FlowField> fields[3];

    for (std::int64_t i = 0; i < n; ++i) {
        const Member& m = members[static_cast<std::size_t>(i)];
        std::int64_t r = i / cols;
        std::int64_t col = i % cols;
        std::int64_t inRow = std::min(cols, n - r * cols);
        Fixed side = spacing * (col * 2 - (inRow - 1)) / 2;
        Fixed back = spacing * (r * 2 - (rows - 1)) / 2;
        FVec2 slot = map_.clampToMap(target + right * side - forward * back);

        const Mobility& mob = registry_.get<Mobility>(m.e);
        if (!map_.passable(mob.layer, slot)) {
            slot = map_.cellCenter(nearestPassable(map_, mob.layer, map_.cellOf(slot)));
        }

        MoveOrder order;
        order.slot = slot;
        order.goal = target;
        order.directRadius = halfExtent + 12_fx;
        if (mob.layer != MoveLayer::Air) {
            auto li = static_cast<std::size_t>(mob.layer);
            if (!fields[li]) fields[li] = flowFields_.get(map_, mob.layer, nearestPassable(map_, mob.layer, map_.cellOf(target)));
            order.field = fields[li];
        }
        registry_.emplace_or_replace<MoveOrder>(m.e, std::move(order));
    }
}

void World::movementSystem() {
    scratch_.clear();
    auto view = registry_.view<Transform, Velocity, Mobility>();

    // 1. Steering: pick a desired velocity and accelerate toward it.
    for (auto e : view) {
        auto& tr = view.get<Transform>(e);
        auto& vel = view.get<Velocity>(e);
        const auto& mob = view.get<Mobility>(e);
        tr.prevPos = tr.pos;

        FVec2 desired{};
        const auto* aircraft = registry_.try_get<Aircraft>(e);
        if (aircraft && unitDef(registry_.get<UnitKind>(e).id).air == AirRole::Jet) {
            // Jets keep their speed and bank toward the waypoint the air system picked.
            if (aircraft->landed) {
                vel.v = {};
            } else {
                FVec2 heading = vel.v.lengthSq() > 0_fx ? vel.v.normalized() : tr.facing;
                FVec2 want = (aircraft->waypoint - tr.pos).normalized();
                if (want.lengthSq() == 0_fx) want = heading;
                if (heading.dot(want) < -0.5_fx) {
                    // Turning around: bank to the side the waypoint is on.
                    FVec2 left{-heading.y, heading.x};
                    want = left.dot(want) >= 0_fx ? left : -left;
                }
                FVec2 dir = (heading * 12_fx + want).normalized();
                Fixed speed = min(mob.maxSpeed, vel.v.length() + mob.accel * kDt);
                vel.v = dir * speed;
            }
            scratch_.push_back({e, tr.pos + vel.v * kDt, {}, mob.radius, mob.layer});
            continue;
        }
            bool holdForCombat = false;
            if (const auto* combat = registry_.try_get<Combat>(e)) {
                holdForCombat = combat->engaged && (combat->mustStop || registry_.all_of<AttackMove>(e));
            }
            Fixed speedScale = 1_fx;
            const auto* soldier = registry_.try_get<Soldier>(e);
            if (soldier) {
                switch (soldier->behavior) {
                    case Behavior::Prone:
                    case Behavior::InCover:
                    case Behavior::WaitForBackup: holdForCombat = true; break;
                    case Behavior::Retreat: speedScale = 1.25_fx; holdForCombat = false; break;
                    default: break;
                }
            }
            auto* mo = holdForCombat ? nullptr : registry_.try_get<MoveOrder>(e);
            if (soldier && soldier->behavior == Behavior::TakeCover) {
                // Dash straight to the chosen cover; the player's order waits until the soldier leaves it.
                mo = nullptr;
                FVec2 to = soldier->spot - tr.pos;
                Fixed dist = to.length();
                if (dist > 0.3_fx) desired = to / dist * min(mob.maxSpeed * 1.25_fx, dist * 3);
            }
            if (mo) {
                FVec2 toSlot = mo->slot - tr.pos;
                Fixed dist = toSlot.length();
                bool done = dist < kArriveDistance;
                if (!done) {
                    if (dist + kProgressEpsilon < mo->bestDist) {
                        mo->bestDist = dist;
                        mo->ticksWithoutProgress = 0;
                    } else {
                        ++mo->ticksWithoutProgress;
                    }
                    bool nearGoal = (mo->goal - tr.pos).lengthSq() < mo->directRadius * mo->directRadius;
                    if ((nearGoal && mo->ticksWithoutProgress > kStuckNearTicks) || mo->ticksWithoutProgress > kGiveUpTicks) done = true;

                    if (!done) {
                        FVec2 dir{};
                        if (!nearGoal && mo->field) dir = mo->field->direction(map_.cellOf(tr.pos));
                        if (dir.lengthSq() == 0_fx) dir = toSlot / dist;
                        Fixed speed = min(mob.maxSpeed * speedScale, dist * 2);  // slow down on arrival
                        // Helicopters carry a lot of speed: start braking early enough to stop on the spot.
                        if (mob.layer == MoveLayer::Air) speed = min(speed, sqrt(mob.accel * dist * 2) * 0.8_fx);
                        desired = dir * speed;
                    }
                }
                if (done) {
                    registry_.remove<MoveOrder>(e);
                    registry_.remove<AttackMove>(e);
                    desired = {};
                }
            }

        FVec2 dv = (desired - vel.v).clampedLength(mob.accel * kDt);
        vel.v += dv;
        scratch_.push_back({e, tr.pos + vel.v * kDt, {}, mob.radius, mob.layer});
    }

    // 2. Separation: push overlapping units apart, using a uniform grid over map cells.
    const auto cells = static_cast<std::size_t>(map_.width() * map_.height());
    cellHead_.assign(cells, -1);
    cellNext_.assign(scratch_.size(), -1);
    for (std::size_t i = 0; i < scratch_.size(); ++i) {
        CellCoord c = map_.cellOf(map_.clampToMap(scratch_[i].newPos));
        auto ci = static_cast<std::size_t>(map_.index(c));
        cellNext_[i] = cellHead_[ci];
        cellHead_[ci] = static_cast<std::int32_t>(i);
    }
    for (std::size_t i = 0; i < scratch_.size(); ++i) {
        auto& a = scratch_[i];
        if (a.layer == MoveLayer::Air) continue;
        CellCoord c = map_.cellOf(map_.clampToMap(a.newPos));
        for (std::int32_t dy = -1; dy <= 1; ++dy) {
            for (std::int32_t dx = -1; dx <= 1; ++dx) {
                CellCoord n{c.x + dx, c.y + dy};
                if (!map_.inBounds(n)) continue;
                for (std::int32_t j = cellHead_[static_cast<std::size_t>(map_.index(n))]; j != -1; j = cellNext_[static_cast<std::size_t>(j)]) {
                    if (static_cast<std::size_t>(j) == i) continue;
                    const auto& b = scratch_[static_cast<std::size_t>(j)];
                    if (b.layer != a.layer) continue;
                    FVec2 d = a.newPos - b.newPos;
                    Fixed minDist = a.radius + b.radius;
                    Fixed distSq = d.lengthSq();
                    if (distSq >= minDist * minDist) continue;
                    Fixed dist = sqrt(distSq);
                    FVec2 dir;
                    if (dist.raw() == 0) {
                        // Exactly overlapping: split along x by id order so both sides agree.
                        dir = idOf(a.e) < idOf(b.e) ? FVec2{-1_fx, 0_fx} : FVec2{1_fx, 0_fx};
                    } else {
                        dir = d / dist;
                    }
                    a.push += dir * ((minDist - dist) / 2);
                }
            }
        }
    }

    // 3. Commit, sliding along impassable cells instead of entering them.
    for (auto& s : scratch_) {
        auto& tr = registry_.get<Transform>(s.e);
        auto& vel = registry_.get<Velocity>(s.e);
        FVec2 cand = map_.clampToMap(s.newPos + s.push.clampedLength(kMaxPushPerTick));
        if (s.layer != MoveLayer::Air && !map_.passable(s.layer, cand)) {
            FVec2 slideX{cand.x, tr.pos.y};
            FVec2 slideY{tr.pos.x, cand.y};
            if (map_.passable(s.layer, slideX)) {
                cand = slideX;
                vel.v.y = 0_fx;
            } else if (map_.passable(s.layer, slideY)) {
                cand = slideY;
                vel.v.x = 0_fx;
            } else {
                cand = tr.pos;
                vel.v = {};
            }
        }
        tr.pos = cand;
        if (vel.v.lengthSq() > 0.25_fx) {
            tr.facing = vel.v.normalized();
        } else if (const auto* combat = registry_.try_get<Combat>(s.e); combat && combat->target[0] != kNoEntity) {
            // Standing still and fighting: turn toward the main weapon's target.
            entt::entity t = entityOf(combat->target[0]);
            if (registry_.valid(t)) {
                FVec2 to = (registry_.get<Transform>(t).pos - tr.pos).normalized();
                FVec2 turned = (tr.facing * 3_fx + to).normalized();
                if (turned.lengthSq() > 0_fx) tr.facing = turned;
            }
        }
    }
}

void World::fogSystem() {
    fog_.beginTick();
    auto view = registry_.view<const Transform, const Owner, const Vision>();
    for (auto e : view) {
        const auto& tr = view.get<const Transform>(e);
        const auto& owner = view.get<const Owner>(e);
        const auto& vision = view.get<const Vision>(e);
        auto radius = static_cast<std::int32_t>((vision.range / map_.cellSize()).toInt());
        // Allies see what we see.
        for (std::uint32_t t = 0; t < config_.teams && t < kMaxTeams; ++t)
            if (allied(static_cast<TeamId>(t), owner.team)) fog_.reveal(static_cast<std::uint8_t>(t), map_.cellOf(tr.pos), radius);
    }
}

std::uint64_t World::computeChecksum() const {
    Hasher h;
    h.add(tick_);
    h.add(rng_.state());
    auto view = registry_.view<const Transform, const Velocity>();
    for (auto e : view) {
        const auto& tr = view.get<const Transform>(e);
        const auto& vel = view.get<const Velocity>(e);
        h.add(idOf(e));
        h.add(tr.pos.x.raw());
        h.add(tr.pos.y.raw());
        h.add(vel.v.x.raw());
        h.add(vel.v.y.raw());
        h.add(static_cast<std::uint32_t>(registry_.all_of<MoveOrder>(e) ? 1 : 0) |
              static_cast<std::uint32_t>(registry_.all_of<AttackMove>(e) ? 2 : 0) |
              static_cast<std::uint32_t>(registry_.all_of<AttackOrder>(e) ? 4 : 0));
        if (const auto* hp = registry_.try_get<Health>(e)) h.add(hp->hp);
        if (const auto* combat = registry_.try_get<Combat>(e)) {
            for (std::size_t i = 0; i < kMaxWeapons; ++i) {
                h.add(static_cast<std::uint32_t>(combat->cooldown[i]));
                h.add(combat->target[i]);
            }
        }
    }
    auto aircraft = registry_.view<const Aircraft>();
    for (auto e : aircraft) {
        const auto& ac = aircraft.get<const Aircraft>(e);
        h.add(idOf(e));
        h.add(static_cast<std::uint32_t>(ac.ammo) | static_cast<std::uint32_t>(ac.landed) << 8 |
              static_cast<std::uint32_t>(ac.returning) << 9 | static_cast<std::uint32_t>(ac.hasAnchor) << 10 |
              static_cast<std::uint32_t>(ac.passing) << 11 | static_cast<std::uint32_t>(ac.rearmLeft) << 16);
        h.add(ac.waypoint.x.raw());
        h.add(ac.waypoint.y.raw());
        h.add(ac.home);
    }
    auto cargos = registry_.view<const Cargo>();
    for (auto e : cargos) {
        h.add(idOf(e));
        for (const Passenger& p : cargos.get<const Cargo>(e).aboard) {
            h.add(static_cast<std::uint32_t>(p.kind) | static_cast<std::uint32_t>(p.stance) << 16);
            h.add(p.hp);
        }
    }
    for (auto e : registry_.view<const BoardOrder>()) {
        h.add(idOf(e));
        h.add(registry_.get<const BoardOrder>(e).transport);
    }
    for (auto e : registry_.view<const UnloadOrder>()) {
        h.add(idOf(e));
        h.add(registry_.get<const UnloadOrder>(e).spot.x.raw());
        h.add(registry_.get<const UnloadOrder>(e).spot.y.raw());
    }
    auto soldiers = registry_.view<const Soldier>();
    for (auto e : soldiers) {
        const auto& so = soldiers.get<const Soldier>(e);
        h.add(idOf(e));
        h.add(so.suppression.raw());
        h.add(so.morale.raw());
        h.add(static_cast<std::uint32_t>(so.behavior) | static_cast<std::uint32_t>(so.stance) << 8 |
              static_cast<std::uint32_t>(so.behaviorTicks) << 16);
        h.add(so.spot.x.raw());
        h.add(so.spot.y.raw());
    }
    for (std::uint32_t t = 0; t < kMaxTeams; ++t) {
        h.add(static_cast<std::uint32_t>(autonomy_[t]) | static_cast<std::uint32_t>(thinkTicks_[t]) << 8 |
              static_cast<std::uint32_t>(players_[t].defeated ? 1 : 0) << 16);
        h.add(players_[t].supply);
        h.add(static_cast<std::uint32_t>(players_[t].nation) | static_cast<std::uint32_t>(players_[t].alliance) << 8);
    }
    h.add(static_cast<std::uint32_t>(winner_));
    for (const AiBrain& b : brains_) {
        h.add(static_cast<std::uint32_t>(b.team) | static_cast<std::uint32_t>(b.difficulty) << 8);
        h.add(b.nextThink);
        h.add(b.waves);
        h.add(static_cast<std::uint32_t>(b.seenAir));
    }
    auto buildings = registry_.view<const Building>();
    for (auto e : buildings) {
        const auto& b = buildings.get<const Building>(e);
        h.add(idOf(e));
        h.add(static_cast<std::uint32_t>(b.progress) | static_cast<std::uint32_t>(b.trainTicks) << 16);
        if (const auto* hp = registry_.try_get<Health>(e)) h.add(hp->hp);
        for (std::uint16_t k : b.queue) h.add(static_cast<std::uint32_t>(k));
        h.add(b.rally.x.raw());
        h.add(b.rally.y.raw());
    }
    auto points = registry_.view<const CapturePoint>();
    for (auto e : points) {
        const auto& cp = points.get<const CapturePoint>(e);
        h.add(static_cast<std::uint32_t>(cp.owner) | static_cast<std::uint32_t>(cp.capturer) << 8);
        h.add(cp.progress);
    }
    auto shots = registry_.view<const Projectile>();
    for (auto e : shots) {
        const auto& p = shots.get<const Projectile>(e);
        h.add(idOf(e));
        h.add(p.to.x.raw());
        h.add(p.to.y.raw());
        h.add(static_cast<std::uint32_t>(p.ticksLeft) | (p.hits ? 0x10000u : 0u));
    }
    return h.value();
}

}  // namespace rts::sim
