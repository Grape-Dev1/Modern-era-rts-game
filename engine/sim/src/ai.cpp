// Computer opponent. It plays by the same rules as a person: it sees only what its units see
// (apart from knowing where the enemy headquarters stands), pays for everything, and acts only
// through ordinary Commands. It runs inside the simulation, so it is deterministic and replays
// reproduce it without recording its orders.
//
// Each "think" (every 0.5 to 3 seconds depending on difficulty) it:
//   1. builds a Barracks, then a Vehicle Factory (a second Barracks on Hard and Brutal),
//   2. keeps its production queues busy with a balanced army,
//   3. defends its base when enemies come close,
//   4. sends small infantry squads to capture supply points,
//   5. gathers idle units into attack waves aimed at enemy supply points, then the enemy HQ,
//   6. on Normal and above, points its artillery at the thickest enemy group it can see.

#include <algorithm>
#include <optional>

#include "rts/sim/flowfield.hpp"
#include "rts/sim/scenario.hpp"
#include "rts/sim/world.hpp"

namespace rts::sim {

namespace {

struct Tuning {
    std::uint32_t thinkTicks;
    std::uint32_t waveSize;
    std::uint32_t captureSquads;
    bool secondBarracks;
    bool barrage;
    Autonomy autonomy;
    std::uint8_t soldierThink;
    std::int32_t incomeBonusPercent;
    std::uint32_t firstWaveTick;
};

Tuning tuning(AiDifficulty d) {
    switch (d) {
        case AiDifficulty::Easy: return {60, 14, 1, false, false, Autonomy::Limited, 20, 0, 20 * 240};
        case AiDifficulty::Hard: return {15, 8, 3, true, true, Autonomy::Full, 6, 0, 20 * 100};
        case AiDifficulty::Brutal: return {10, 7, 3, true, true, Autonomy::Full, 4, 50, 20 * 70};
        default: return {30, 10, 2, false, true, Autonomy::Full, 10, 0, 20 * 160};
    }
}

// Share of the army the computer aims for, per unit kind (percent). Anti-air is only worth
// buying once enemy aircraft have been seen.
std::int32_t targetShare(std::uint16_t kind, bool enemyAir) {
    switch (kind) {
        // Varkov Union
        case kRifleman: return 40;
        case kAtSoldier: return 15;
        case kIfv: return 18;
        case kTank: return 20;
        case kArtillery: return 7;
        case kFlakTrack: return enemyAir ? 10 : 0;
        // Vantor Alliance
        case kVantorRifleman: return 34;
        case kMissileTeam: return 18;
        case kScoutCar: return 6;
        case kLightTank: return 16;
        case kAttackHelicopter: return 14;
        case kStrikeJet: return 6;
        case kAirSuperiorityJet: return enemyAir ? 6 : 0;
        case kMobileAa: return enemyAir ? 9 : 0;
        // Boats (only bought where the map gives a dock).
        case kGunboat: return 6;
        case kPatrolBoat: return 4;
        case kMissileBoat: return 4;
        default: return 0;
    }
}

struct Mine {
    entt::entity e;
    std::uint32_t id;
    std::uint16_t kind;
    FVec2 pos;
    bool busy;  // has a move or attack order
};

}  // namespace

void World::addComputerPlayer(TeamId team, AiDifficulty difficulty) {
    if (difficulty == AiDifficulty::None) return;
    Tuning t = tuning(difficulty);
    setSoldierProfile(team, t.autonomy, t.soldierThink);
    AiBrain b;
    b.team = team;
    b.difficulty = difficulty;
    b.nextThink = 20 + team * 7u;  // a moment to settle; teams think on different ticks
    brains_.push_back(b);
}

AiDifficulty World::computerDifficulty(TeamId team) const {
    for (const AiBrain& b : brains_)
        if (b.team == team) return b.difficulty;
    return AiDifficulty::None;
}

void World::issue(Command c) {
    c.tick = tick_ + 1;
    if (commandSink_) {
        commandSink_->push_back(std::move(c));
        return;
    }
    schedule(std::move(c));
}

std::vector<Command> World::botThink(AiBrain& brain) {
    std::vector<Command> out;
    if (tick_ < brain.nextThink || players_[brain.team % kMaxTeams].defeated || winner_ != kNoWinner) return out;
    brain.nextThink = tick_ + tuning(brain.difficulty).thinkTicks;
    commandSink_ = &out;
    think(brain);
    commandSink_ = nullptr;
    return out;
}

void World::aiSystem() {
    for (AiBrain& b : brains_) {
        if (tick_ < b.nextThink) continue;
        b.nextThink = tick_ + tuning(b.difficulty).thinkTicks;
        if (players_[b.team % kMaxTeams].defeated || winner_ != kNoWinner) continue;
        think(b);
    }
}

void World::think(AiBrain& brain) {
    const TeamId team = brain.team;
    const Tuning tune = tuning(brain.difficulty);
    const PlayerState& me = players_[team % kMaxTeams];
    std::int32_t supply = me.supplyWhole();

    // ---- What do I have?
    entt::entity hq = entt::null;
    FVec2 hqPos;
    FVec2 enemyHq;
    bool enemyHqKnown = false;
    std::vector<Mine> buildings;
    std::vector<FVec2> enemyHqs;
    std::uint32_t barracks = 0, factories = 0, helipads = 0, airfields = 0, docks = 0;
    const Nation nation = me.nation;
    bool barracksReady = false;
    for (auto e : registry_.view<const Building, const Owner, const UnitKind, const Transform>()) {
        const TeamId owner = registry_.get<const Owner>(e).team;
        const std::uint16_t kind = registry_.get<const UnitKind>(e).id;
        const FVec2 pos = registry_.get<const Transform>(e).pos;
        if (owner != team) {
            if (kind == kHeadquarters && hostile(owner, team)) enemyHqs.push_back(pos);
            continue;
        }
        if (kind == kHeadquarters) {
            hq = e;
            hqPos = pos;
        }
        if (kind == kBarracks) {
            ++barracks;
            barracksReady = barracksReady || registry_.get<const Building>(e).complete;
        }
        if (kind == kFactory) ++factories;
        if (kind == kHelipad) ++helipads;
        if (kind == kAirfield) ++airfields;
        if (kind == kDock) ++docks;
        buildings.push_back({e, idOf(e), kind, pos, false});
    }
    if (hq == entt::null) return;
    // With several enemies, go for the nearest headquarters.
    for (const FVec2& p : enemyHqs) {
        if (!enemyHqKnown || (p - hqPos).lengthSq() < (enemyHq - hqPos).lengthSq()) enemyHq = p;
        enemyHqKnown = true;
    }

    std::vector<Mine> units;
    std::array<std::int32_t, kUnitKindCount> count{};
    for (auto e : registry_.view<const Mobility, const Owner, const UnitKind, const Transform>()) {
        if (registry_.get<const Owner>(e).team != team) continue;
        const std::uint16_t kind = registry_.get<const UnitKind>(e).id;
        bool busy = registry_.all_of<MoveOrder>(e) || registry_.all_of<AttackOrder>(e);
        units.push_back({e, idOf(e), kind, registry_.get<const Transform>(e).pos, busy});
        ++count[kind];
    }
    for (const Mine& b : buildings)
        for (std::uint16_t k : registry_.get<const Building>(b.e).queue) ++count[k];

    const FVec2 mid{map_.worldWidth() / 2, map_.worldHeight() / 2};
    FVec2 forward = (mid - hqPos).normalized();
    if (forward.lengthSq() == 0_fx) forward = {0_fx, 1_fx};
    const FVec2 side{forward.y, -forward.x};

    // ---- 1. Build.
    auto tryBuild = [&](std::uint16_t kind, std::initializer_list<FVec2> wanted) {
        if (supply < unitDef(kind).cost) return false;
        for (FVec2 w : wanted) {
            FVec2 spot = findBuildingSpot(*this, kind, w, 12);
            if (!canPlaceBuilding(team, kind, spot)) continue;
            Command c;
            c.player = team;
            c.type = CommandType::Build;
            c.param = static_cast<std::uint8_t>(kind);
            c.target = spot;
            issue(std::move(c));
            supply -= unitDef(kind).cost;
            return true;
        }
        return false;
    };
    // A coast close to home: somewhere for a dock.
    std::optional<FVec2> dockSpot;
    if (docks == 0 && factories > 0 && tick_ > 20 * 60 * 6 && (nation != Nation::Vantor || airfields > 0)) {
        static constexpr std::int32_t kDirs[16][2] = {{1, 0}, {2, 1}, {1, 1}, {1, 2}, {0, 1}, {-1, 2}, {-1, 1}, {-2, 1},
                                                     {-1, 0}, {-2, -1}, {-1, -1}, {-1, -2}, {0, -1}, {1, -2}, {1, -1}, {2, -1}};
        std::vector<std::pair<Fixed, FVec2>> shores;
        for (const auto& d : kDirs) {
            const FVec2 dir = FVec2{Fixed::fromInt(d[0]), Fixed::fromInt(d[1])}.normalized();
            for (Fixed r = 20_fx; r <= 104_fx; r += 4_fx) {
                if (!map_.passable(MoveLayer::Naval, map_.cellOf(map_.clampToMap(hqPos + dir * r)))) continue;
                shores.push_back({r, hqPos + dir * (r - 24_fx)});
                break;
            }
        }
        std::stable_sort(shores.begin(), shores.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [r, spot] : shores)
            if (canPlaceBuilding(team, kDock, spot)) {
                dockSpot = spot;
                break;
            }
    }
    const bool wantDock = dockSpot.has_value();
    if (barracks == 0) {
        tryBuild(kBarracks, {hqPos + forward * 32_fx + side * 22_fx, hqPos + side * 34_fx, hqPos - side * 34_fx});
    } else if (factories == 0 && barracksReady) {
        tryBuild(kFactory, {hqPos + forward * 32_fx - side * 24_fx, hqPos - side * 36_fx, hqPos - forward * 34_fx});
    } else if (nation == Nation::Vantor && factories > 0 && helipads == 0 && supply >= 560) {
        // Vantor's strength is the air: helicopters first, then jets.
        tryBuild(kHelipad, {hqPos - forward * 30_fx - side * 10_fx, hqPos + side * 46_fx, hqPos - side * 46_fx});
    } else if (nation == Nation::Vantor && helipads > 0 && airfields == 0 && supply >= 1000) {
        tryBuild(kAirfield, {hqPos - forward * 50_fx + side * 30_fx, hqPos - forward * 50_fx - side * 30_fx, hqPos + side * 60_fx});
    } else if (wantDock && supply >= unitDef(kDock).cost) {
        Command c;
        c.player = team;
        c.type = CommandType::Build;
        c.param = static_cast<std::uint8_t>(kDock);
        c.target = *dockSpot;
        issue(std::move(c));
        supply -= unitDef(kDock).cost;
    } else if (tune.secondBarracks && barracks < 2 && factories > 0 && supply >= 700) {
        tryBuild(kBarracks, {hqPos - forward * 32_fx + side * 20_fx, hqPos + side * 40_fx});
    }

    // Has the enemy been seen flying?
    bool enemyAir = false;
    for (const Combatant& c : combatants_)
        if (hostile(c.team, team) && c.air && fog_.visible(team, map_.cellOf(c.pos))) enemyAir = true;
    brain.seenAir = brain.seenAir || enemyAir;

    // ---- 2. Train: fill the most under-represented kind each building can make.
    // Infantry production pauses while saving up for the next key building.
    std::int32_t reserve = 0;
    if (factories == 0) reserve = 620;
    else if (nation == Nation::Vantor && helipads == 0) reserve = 560;
    else if (nation == Nation::Vantor && airfields == 0 && tick_ > 20 * 60 * 6) reserve = 1000;
    if (wantDock) reserve = std::max(reserve, unitDef(kDock).cost);
    const std::int32_t airfieldReserve = nation == Nation::Vantor && helipads > 0 && airfields == 0 && tick_ > 20 * 60 * 6 ? 1000 : 0;
    // Enemy aircraft about: anti-air comes first, from the factory.
    const std::uint16_t aaKind = nation == Nation::Vantor ? kMobileAa : kFlakTrack;
    std::int32_t armyTotal = 0;
    for (std::uint16_t k = 0; k < kUnitKindCount; ++k) armyTotal += count[k];
    // Aircraft cost more than a think's income: air bases buy first, and while one is short of
    // supply for the aircraft it wants, the other buildings wait so the money builds up.
    // Docks are the same: a boat costs more than a think's income.
    auto isAirBase = [](std::uint16_t kind) { return kind == kHelipad || kind == kAirfield || kind == kDock; };
    std::stable_sort(buildings.begin(), buildings.end(), [&](const Mine& a, const Mine& b) { return isAirBase(a.kind) && !isAirBase(b.kind); });
    std::int32_t armyForAa = 0;
    for (std::uint16_t k = 0; k < kUnitKindCount; ++k) armyForAa += count[k];
    const bool needAa = brain.seenAir && count[aaKind] * 100 < targetShare(aaKind, true) * (armyForAa + 1);
    if (needAa) {
        std::stable_sort(buildings.begin(), buildings.end(), [](const Mine& a, const Mine& b) { return a.kind == kFactory && b.kind != kFactory; });
        reserve = std::max(reserve, unitDef(aaKind).cost);
    }
    for (const Mine& b : buildings) {
        const auto& bd = registry_.get<const Building>(b.e);
        if (needAa || !isAirBase(b.kind) || !bd.complete || bd.queue.size() >= 1) continue;
        for (std::uint16_t k = 0; k < kUnitKindCount; ++k) {
            const std::int32_t share = targetShare(k, brain.seenAir);
            if (unitDef(k).producedBy != b.kind || share == 0 || !fieldedBy(k, nation)) continue;
            if (share * (armyTotal + 1) - count[k] * 100 > 0) reserve = std::max(reserve, unitDef(k).cost);
        }
    }
    for (const Mine& b : buildings) {
        const auto& bd = registry_.get<const Building>(b.e);
        if (!bd.complete || bd.queue.size() >= 2) continue;
        std::uint16_t best = kNoKind;
        std::int32_t bestDeficit = -1000000;
        for (std::uint16_t k = 0; k < kUnitKindCount; ++k) {
            const std::int32_t share = targetShare(k, brain.seenAir);
            if (unitDef(k).producedBy != b.kind || share == 0 || !fieldedBy(k, nation)) continue;
            std::int32_t deficit = share * (armyTotal + 1) - count[k] * 100;
            if (deficit > bestDeficit) {
                bestDeficit = deficit;
                best = k;
            }
        }
        if (needAa && b.kind == kFactory) best = aaKind;
        // Saving for the factory holds back infantry; saving for air bases holds back everything.
        const bool saving = (nation == Nation::Vantor && factories > 0 && reserve > 0) || needAa || wantDock;
        std::int32_t keep = b.kind == kBarracks || saving ? reserve : 0;
        if (isAirBase(b.kind)) keep = b.kind == kHelipad ? airfieldReserve : 0;
        if (needAa && b.kind == kFactory) keep = 0;
        if (best == kNoKind || supply - unitDef(best).cost < keep) continue;
        Command c;
        c.player = team;
        c.type = CommandType::Train;
        c.param = static_cast<std::uint8_t>(best);
        c.units = {b.id};
        issue(std::move(c));
        supply -= unitDef(best).cost;
        ++count[best];
        ++armyTotal;
    }

    auto attackMove = [&](const std::vector<std::uint32_t>& ids, FVec2 target) {
        if (ids.empty()) return;
        Command c;
        c.player = team;
        c.type = CommandType::AttackMove;
        c.target = target;
        c.units = ids;
        issue(std::move(c));
    };

    // ---- 3. Defend: enemies close to any of my buildings pull the whole idle army back.
    const Fixed defendRange = 120_fx;
    std::optional<FVec2> intruder;
    Fixed intruderD2 = Fixed::max();
    for (const Combatant& c : combatants_) {
        if (!hostile(c.team, team) || !fog_.visible(team, map_.cellOf(c.pos))) continue;
        for (const Mine& b : buildings) {
            Fixed d2 = (c.pos - b.pos).lengthSq();
            if (d2 < defendRange * defendRange && d2 < intruderD2) {
                intruderD2 = d2;
                intruder = c.pos;
            }
        }
    }
    std::vector<bool> used(units.size(), false);
    if (intruder) {
        std::vector<std::uint32_t> ids;
        for (std::size_t i = 0; i < units.size(); ++i) {
            const bool nearHome = (units[i].pos - hqPos).lengthSq() < 260_fx * 260_fx;
            if ((!units[i].busy || nearHome) && units[i].kind != kArtillery && unitDef(units[i].kind).layer != MoveLayer::Naval) {
                ids.push_back(units[i].id);
                used[i] = true;
            }
        }
        attackMove(ids, *intruder);
    }

    // ---- 4. Capture supply points with small infantry squads.
    struct Point {
        FVec2 pos;
        TeamId owner;
        Fixed d2;
    };
    std::vector<Point> points;
    auto ours = [&](TeamId owner) { return owner != CapturePoint::kNeutral && allied(owner, team); };
    for (auto e : registry_.view<const CapturePoint, const Transform>()) {
        FVec2 p = registry_.get<const Transform>(e).pos;
        points.push_back({p, registry_.get<const CapturePoint>(e).owner, (p - hqPos).lengthSq()});
    }
    std::stable_sort(points.begin(), points.end(), [](const Point& a, const Point& b) { return a.d2 < b.d2; });
    std::uint32_t squadsSent = 0;
    for (const Point& p : points) {
        if (ours(p.owner) || squadsSent >= tune.captureSquads) continue;
        // Someone already there or heading there?
        bool covered = false;
        for (std::size_t i = 0; i < units.size() && !covered; ++i) {
            if (!unitDef(units[i].kind).infantry) continue;
            if ((units[i].pos - p.pos).lengthSq() < 40_fx * 40_fx) covered = true;
            if (const auto* mo = registry_.try_get<MoveOrder>(units[i].e); mo && (mo->goal - p.pos).lengthSq() < 15_fx * 15_fx) covered = true;
        }
        ++squadsSent;
        if (covered) continue;
        // The three closest idle soldiers go.
        std::vector<std::pair<Fixed, std::size_t>> idle;
        for (std::size_t i = 0; i < units.size(); ++i)
            if (!used[i] && !units[i].busy && unitDef(units[i].kind).infantry) idle.push_back({(units[i].pos - p.pos).lengthSq(), i});
        std::stable_sort(idle.begin(), idle.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<std::uint32_t> ids;
        for (std::size_t k = 0; k < idle.size() && k < 3; ++k) {
            ids.push_back(units[idle[k].second].id);
            used[idle[k].second] = true;
        }
        attackMove(ids, p.pos);
    }

    // ---- 5. Attack waves.
    std::vector<std::uint32_t> wave;
    for (std::size_t i = 0; i < units.size(); ++i)
        if (!used[i] && !units[i].busy && units[i].kind != kArtillery && unitDef(units[i].kind).layer != MoveLayer::Naval)
            wave.push_back(units[i].id);
    if (!intruder && tick_ >= tune.firstWaveTick && wave.size() >= tune.waveSize) {
        // Nearest enemy-held point first; once the map is ours (or after a few waves on Hard), the HQ.
        std::optional<FVec2> target;
        for (const Point& p : points) {
            if (!ours(p.owner) && p.owner != CapturePoint::kNeutral) {
                target = p.pos;
                break;
            }
        }
        const bool goForHq = brain.waves >= (brain.difficulty >= AiDifficulty::Hard ? 2u : 4u);
        if ((!target || goForHq) && enemyHqKnown) target = enemyHq;
        if (!target) {
            for (const Point& p : points)
                if (!ours(p.owner)) {
                    target = p.pos;
                    break;
                }
        }
        if (target) {
            attackMove(wave, *target);
            // Artillery follows at a distance.
            std::vector<std::uint32_t> guns;
            for (const Mine& u : units)
                if (u.kind == kArtillery && !u.busy) guns.push_back(u.id);
            attackMove(guns, hqPos + (*target - hqPos) / 2_fx);
            ++brain.waves;
            brain.lastWaveTick = tick_;
        }
    }

    // ---- 6. Boats: sail to the water nearest the closest supply point we don't hold (they can
    // shell a ford or a beach from there), else as close to the enemy base as the water goes.
    std::vector<const Mine*> boats;
    for (const Mine& u : units)
        if (unitDef(u.kind).layer == MoveLayer::Naval && !u.busy) boats.push_back(&u);
    if (!boats.empty()) {
        // The water the boats can reach: flood fill from the first boat.
        const std::int32_t W = map_.width(), H = map_.height();
        std::vector<std::uint8_t> wet(static_cast<std::size_t>(W * H), 0);
        std::vector<CellCoord> open{map_.cellOf(boats.front()->pos)};
        if (map_.passable(MoveLayer::Naval, open.front())) wet[static_cast<std::size_t>(map_.index(open.front()))] = 1;
        else open.clear();
        for (std::size_t i = 0; i < open.size(); ++i) {
            const CellCoord c = open[i];
            const CellCoord next[4] = {{c.x + 1, c.y}, {c.x - 1, c.y}, {c.x, c.y + 1}, {c.x, c.y - 1}};
            for (CellCoord n : next) {
                if (!map_.passable(MoveLayer::Naval, n) || wet[static_cast<std::size_t>(map_.index(n))]) continue;
                wet[static_cast<std::size_t>(map_.index(n))] = 1;
                open.push_back(n);
            }
        }
        auto nearestWet = [&](FVec2 p, Fixed within) -> std::optional<FVec2> {
            std::optional<FVec2> best;
            Fixed bestD2 = within * within;
            for (CellCoord c : open) {
                const Fixed d2 = (map_.cellCenter(c) - p).lengthSq();
                if (d2 < bestD2) {
                    bestD2 = d2;
                    best = map_.cellCenter(c);
                }
            }
            return best;
        };
        std::optional<FVec2> goal;
        for (const Point& p : points) {
            if (ours(p.owner)) continue;
            goal = nearestWet(p.pos, 100_fx);
            if (goal) break;
        }
        if (!goal && enemyHqKnown) goal = nearestWet(enemyHq, Fixed::fromInt(4096));
        if (goal) {
            std::vector<std::uint32_t> ids;
            for (const Mine* b : boats)
                if ((b->pos - *goal).lengthSq() > 30_fx * 30_fx) ids.push_back(b->id);
            attackMove(ids, *goal);
        }
    }

    // ---- 7. Artillery: shell the biggest visible enemy group in range.
    if (!tune.barrage) return;
    for (const Mine& u : units) {
        if (u.kind != kArtillery) continue;
        const WeaponDef& gun = unitDef(kArtillery).weapons[0];
        const auto* order = registry_.try_get<AttackOrder>(u.e);
        FVec2 bestSpot;
        std::int32_t bestCount = 0;
        std::int32_t examined = 0;
        for (const Combatant& c : combatants_) {
            if (!hostile(c.team, team) || !fog_.visible(team, map_.cellOf(c.pos))) continue;
            Fixed d2 = (c.pos - u.pos).lengthSq();
            if (d2 > gun.range * gun.range || d2 < gun.minRange * gun.minRange) continue;
            if (++examined > 40) break;
            std::int32_t near = 0;
            for (const Combatant& o : combatants_)
                if (o.team == c.team && (o.pos - c.pos).lengthSq() < 15_fx * 15_fx) ++near;
            if (near > bestCount) {
                bestCount = near;
                bestSpot = c.pos;
            }
        }
        if (bestCount >= 2) {
            if (order && order->groundOnly && (order->ground - bestSpot).lengthSq() < 20_fx * 20_fx) continue;
            Command c;
            c.player = team;
            c.type = CommandType::AttackGround;
            c.target = bestSpot;
            c.units = {u.id};
            issue(std::move(c));
        } else if (order && order->groundOnly) {
            Command c;  // nothing left there: stop shelling empty ground
            c.player = team;
            c.type = CommandType::Stop;
            c.units = {u.id};
            issue(std::move(c));
        }
    }
}

}  // namespace rts::sim
