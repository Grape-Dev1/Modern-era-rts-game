// Soldier AI: infantry decide for themselves, in the moment, how to survive a fight.
//
// Every soldier keeps a few numbers (suppression, morale) and, a few times per second, scores
// each thing it could do with a simple formula ("utility AI"). The highest score wins:
//
//   Follow orders     the default: do what the player said
//   Take cover        dash to the best cover nearby when shots are landing close
//   In cover          stay put in cover and fight from there while under fire
//   Prone             pinned on open ground: drop flat (much harder to hit, cannot move)
//   Retreat           morale broke: fall back away from the enemy, without shooting
//   Wait for backup   alone against a crowd: hold until friends arrive
//
// The player's Unit Autonomy setting limits the choices (Off: none, Limited: cover and prone
// only, Full: all of them), and per-unit stances on top (Aggressive never retreats or waits,
// Hold Position never moves on its own). The same code runs for the player and the computer.
//
// Like everything in the simulation it is fixed-point and visits units in a fixed order, so
// every machine makes the same decisions.

#include <algorithm>

#include "rts/sim/world.hpp"

namespace rts::sim {

namespace {
constexpr Fixed kSuppressionDecay = 0.6_fx;  // per tick: about 12 per second
constexpr Fixed kMoraleRecovery = 0.06_fx;   // per tick when not under fire
constexpr Fixed kThreatRange = 70_fx;
constexpr Fixed kAllyRange = 25_fx;
constexpr std::int32_t kCoverSearchCells = 3;  // look for cover up to 3 cells (12 m) away
constexpr std::uint16_t kWaitLimitTicks = 300;  // give up waiting for backup after 15 s
constexpr std::uint16_t kRetreatMinTicks = 100;
constexpr Fixed kRetreatDistance = 60_fx;
constexpr Fixed kHysteresis = 0.1_fx;  // bonus for the current behavior, so soldiers don't flip-flop
}  // namespace

void World::suppress(FVec2 at, Fixed radius, TeamId shooterTeam, Fixed amount) {
    const Fixed bucketSize = map_.cellSize() * kBucketCells;
    CellCoord c = map_.cellOf(map_.clampToMap(at));
    std::int32_t bx = c.x / kBucketCells, by = c.y / kBucketCells;
    auto reach = static_cast<std::int32_t>((radius / bucketSize).toInt()) + 1;
    for (std::int32_t y = std::max(0, by - reach); y <= std::min(bucketsY_ - 1, by + reach); ++y) {
        for (std::int32_t x = std::max(0, bx - reach); x <= std::min(bucketsX_ - 1, bx + reach); ++x) {
            for (std::int32_t i = bucketHead_[static_cast<std::size_t>(y * bucketsX_ + x)]; i != -1;
                 i = bucketNext_[static_cast<std::size_t>(i)]) {
                const Combatant& cand = combatants_[static_cast<std::size_t>(i)];
                if (!hostile(cand.team, shooterTeam) || (cand.pos - at).lengthSq() > radius * radius) continue;
                if (!registry_.valid(cand.e)) continue;
                if (auto* soldier = registry_.try_get<Soldier>(cand.e)) {
                    // Cover soaks up some of the fear too.
                    Fixed scaled = amount * (1_fx - Fixed::fromInt(map_.cover(map_.cellOf(cand.pos))) / 250);
                    soldier->suppression = min(100_fx, soldier->suppression + scaled);
                }
            }
        }
    }
}

void World::moraleShock(FVec2 at, TeamId team, Fixed amount) {
    const Fixed bucketSize = map_.cellSize() * kBucketCells;
    CellCoord c = map_.cellOf(map_.clampToMap(at));
    std::int32_t bx = c.x / kBucketCells, by = c.y / kBucketCells;
    auto reach = static_cast<std::int32_t>((kAllyRange / bucketSize).toInt()) + 1;
    for (std::int32_t y = std::max(0, by - reach); y <= std::min(bucketsY_ - 1, by + reach); ++y) {
        for (std::int32_t x = std::max(0, bx - reach); x <= std::min(bucketsX_ - 1, bx + reach); ++x) {
            for (std::int32_t i = bucketHead_[static_cast<std::size_t>(y * bucketsX_ + x)]; i != -1;
                 i = bucketNext_[static_cast<std::size_t>(i)]) {
                const Combatant& cand = combatants_[static_cast<std::size_t>(i)];
                if (!allied(cand.team, team) || (cand.pos - at).lengthSq() > kAllyRange * kAllyRange) continue;
                if (!registry_.valid(cand.e)) continue;
                if (auto* soldier = registry_.try_get<Soldier>(cand.e)) soldier->morale = max(0_fx, soldier->morale - amount);
            }
        }
    }
}

void World::soldierAiSystem() {
    auto view = registry_.view<Soldier>();
    for (auto e : view) {
        auto& soldier = view.get<Soldier>(e);
        soldier.suppression = max(0_fx, soldier.suppression - kSuppressionDecay);
        if (soldier.suppression < 10_fx) soldier.morale = min(100_fx, soldier.morale + kMoraleRecovery);
        if (soldier.behaviorTicks < 0xFFFF) ++soldier.behaviorTicks;

        // Arrived at the cover spot (anywhere in its cell will do): settle in. Could not get
        // there in 6 seconds: give up for a while and carry on with orders.
        if (soldier.behavior == Behavior::TakeCover) {
            const FVec2 pos = registry_.get<Transform>(e).pos;
            if (map_.cellOf(pos) == map_.cellOf(soldier.spot) || (pos - soldier.spot).lengthSq() < 2_fx) {
                soldier.behavior = Behavior::InCover;
                soldier.behaviorTicks = 0;
            } else if (soldier.behaviorTicks > 120) {
                soldier.behavior = Behavior::FollowOrders;
                soldier.behaviorTicks = 0;
                soldier.thinkIn = 60;
                continue;
            }
        }

        if (soldier.thinkIn > 1) {
            --soldier.thinkIn;
            continue;
        }
        soldier.thinkIn = thinkTicks_[registry_.get<Owner>(e).team % kMaxTeams];
        decide(e, soldier);
    }
}

void World::decide(entt::entity e, Soldier& soldier) {
    const FVec2 pos = registry_.get<Transform>(e).pos;
    const TeamId team = registry_.get<Owner>(e).team;
    const Autonomy autonomy = autonomy_[team % kMaxTeams];
    const Health& hp = registry_.get<Health>(e);

    auto setBehavior = [&](Behavior b) {
        if (soldier.behavior != b) soldier.behaviorTicks = 0;
        soldier.behavior = b;
    };
    if (autonomy == Autonomy::Off) {
        setBehavior(Behavior::FollowOrders);
        return;
    }

    // ---- What the soldier knows: threats it can see, friends nearby, cover around it.
    std::int32_t threat = 0;  // infantry count 1, vehicles 3
    std::int32_t allies = 0;
    FVec2 threatSum{};
    std::int32_t threatSeen = 0;
    {
        const Fixed bucketSize = map_.cellSize() * kBucketCells;
        CellCoord c = map_.cellOf(pos);
        std::int32_t bx = c.x / kBucketCells, by = c.y / kBucketCells;
        auto reach = static_cast<std::int32_t>((kThreatRange / bucketSize).toInt()) + 1;
        for (std::int32_t y = std::max(0, by - reach); y <= std::min(bucketsY_ - 1, by + reach); ++y) {
            for (std::int32_t x = std::max(0, bx - reach); x <= std::min(bucketsX_ - 1, bx + reach); ++x) {
                for (std::int32_t i = bucketHead_[static_cast<std::size_t>(y * bucketsX_ + x)]; i != -1;
                     i = bucketNext_[static_cast<std::size_t>(i)]) {
                    const Combatant& cand = combatants_[static_cast<std::size_t>(i)];
                    if (cand.e == e) continue;
                    Fixed d2 = (cand.pos - pos).lengthSq();
                    if (allied(cand.team, team)) {
                        if (d2 <= kAllyRange * kAllyRange) ++allies;
                    } else if (d2 <= kThreatRange * kThreatRange && fog_.visible(team, map_.cellOf(cand.pos))) {
                        threat += cand.armor == ArmorClass::Infantry ? 1 : 3;
                        threatSum += cand.pos - pos;
                        ++threatSeen;
                    }
                }
            }
        }
    }
    const std::int32_t hereCover = map_.cover(map_.cellOf(pos));
    CellCoord bestCell = map_.cellOf(pos);
    std::int32_t bestCover = hereCover;
    {
        // Best cover nearby, a little penalised by distance; ties go to the first cell in scan order.
        CellCoord c = map_.cellOf(pos);
        std::int32_t bestScore = hereCover * 4;
        for (std::int32_t dy = -kCoverSearchCells; dy <= kCoverSearchCells; ++dy) {
            for (std::int32_t dx = -kCoverSearchCells; dx <= kCoverSearchCells; ++dx) {
                CellCoord n{c.x + dx, c.y + dy};
                if (!map_.passable(MoveLayer::Land, n)) continue;
                std::int32_t cov = map_.cover(n);
                std::int32_t score = cov * 4 - (std::abs(dx) + std::abs(dy)) * 6;
                if (score > bestScore) {
                    bestScore = score;
                    bestCell = n;
                    bestCover = cov;
                }
            }
        }
    }

    const bool hasMoveOrder = registry_.all_of<MoveOrder>(e) && !registry_.all_of<AttackMove>(e);
    const bool advancing = registry_.all_of<MoveOrder>(e) || registry_.all_of<AttackOrder>(e);
    const bool underFire = soldier.suppression > 15_fx;
    const Fixed s = soldier.suppression / 100;  // 0..1
    const Fixed m = soldier.morale / 100;       // 0..1
    const Fixed health = Fixed::fromRatio(hp.hp, hp.maxHp);
    const bool full = autonomy == Autonomy::Full;
    const bool mayMove = soldier.stance != Stance::HoldPosition;
    const bool mayBreak = full && soldier.stance == Stance::Normal;
    // Under Limited autonomy soldiers never drop a move order the player gave, unless pinned.
    const bool orderOverride = !hasMoveOrder || full || soldier.suppression > 60_fx;

    // ---- Score every option (0..about 1.5). Higher wins.
    struct Option {
        Behavior b;
        Fixed score;
    };
    Option options[6] = {
        {Behavior::FollowOrders, 0.35_fx},
        {Behavior::TakeCover, 0_fx},
        {Behavior::InCover, 0_fx},
        {Behavior::Prone, 0_fx},
        {Behavior::Retreat, 0_fx},
        {Behavior::WaitForBackup, 0_fx},
    };
    const auto* combat = registry_.try_get<Combat>(e);
    const bool engaged = combat && combat->engaged;
    // Dash for cover when shot at or shooting; with enemies merely in sight only if not advancing,
    // so an attack keeps moving until the fight actually starts.
    if (mayMove && orderOverride && (underFire || engaged || (threat > 0 && !advancing)) && bestCover >= hereCover + 20) {
        options[1].score = 0.25_fx + s * 0.6_fx + Fixed::fromInt(std::min(threat, 6)) / 24;
    }
    // Fight from cover while shooting or being shot at; enemies merely in sight are not enough.
    if (orderOverride && hereCover >= 40 && (engaged || underFire)) {
        options[2].score = 0.4_fx + s * 0.4_fx;
        if (hasMoveOrder && !underFire) options[2].score = 0_fx;  // the coast is clear enough: carry on
        // Ordered forward (attack-move): bound from cover to cover instead of digging in for good.
        if (advancing && soldier.behavior == Behavior::InCover && soldier.behaviorTicks > 160 && soldier.suppression < 50_fx) {
            options[2].score = 0_fx;
        }
    }
    if (orderOverride && soldier.suppression > 45_fx) {
        options[3].score = hereCover >= 40 ? s * 0.6_fx : s;
    }
    if (mayBreak && (soldier.morale < 30_fx || (health < 0.3_fx && threat > allies * 2 + 2))) {
        options[4].score = 0.6_fx + (1_fx - m) + (1_fx - health) / 2;
    }
    if (soldier.behavior == Behavior::Retreat && (registry_.all_of<MoveOrder>(e) || soldier.behaviorTicks < kRetreatMinTicks)) {
        options[4].score = max(options[4].score, 1.2_fx);  // a retreat runs its course
    }
    if (mayBreak && advancing && allies < 2 && threat >= 4 && soldier.behaviorTicks < kWaitLimitTicks) {
        options[5].score = 0.55_fx;
    }
    if (soldier.behavior == Behavior::WaitForBackup && soldier.behaviorTicks >= kWaitLimitTicks) options[5].score = 0_fx;

    std::size_t best = 0;
    for (std::size_t i = 0; i < 6; ++i) {
        Fixed sc = options[i].score + (options[i].b == soldier.behavior && options[i].score > 0_fx ? kHysteresis : 0_fx);
        Fixed bestSc = options[best].score + (options[best].b == soldier.behavior && options[best].score > 0_fx ? kHysteresis : 0_fx);
        if (sc > bestSc) best = i;
    }
    Behavior choice = options[best].b;
    // Already sitting in the cover it would run to: stay.
    if (choice == Behavior::TakeCover && soldier.behavior == Behavior::InCover) {
        choice = (engaged || underFire) ? Behavior::InCover : Behavior::FollowOrders;
    }

    const Behavior previous = soldier.behavior;
    if (choice == Behavior::TakeCover && previous != Behavior::TakeCover) {
        soldier.spot = map_.cellCenter(bestCell);
    }
    if (choice == Behavior::Retreat && previous != Behavior::Retreat) {
        // Run directly away from what it sees; with nothing in sight, back the way it came.
        FVec2 away = threatSeen > 0 ? (-threatSum).normalized() : -registry_.get<Transform>(e).facing;
        if (away.lengthSq() == 0_fx) away = {0_fx, -1_fx};
        FVec2 goal = map_.clampToMap(pos + away * kRetreatDistance);
        goal = map_.cellCenter(nearestPassable(map_, MoveLayer::Land, map_.cellOf(goal)));
        soldier.spot = goal;
        registry_.remove<AttackOrder>(e);
        registry_.remove<AttackMove>(e);
        orderMove({e}, goal, false);
    }
    if (previous == Behavior::Retreat && choice != Behavior::Retreat) {
        // Rallied: steadier than when it broke.
        soldier.morale = max(soldier.morale, 50_fx);
    }
    setBehavior(choice);
}

}  // namespace rts::sim
