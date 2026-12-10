// Base building and economy: buildings, production queues, supply points, income, victory.
//
// One resource, Supply. Every player earns it from their headquarters and from supply points
// their infantry capture on the map, and spends it on buildings and units. Losing the
// headquarters loses the match.

#include <algorithm>

#include "rts/sim/world.hpp"

namespace rts::sim {

namespace {
constexpr std::size_t kMaxQueue = 5;
constexpr std::int32_t kMaxSupply = 99999 * 100;
constexpr std::int32_t kCaptureRateCap = 3;  // at most 3 soldiers' worth of capture speed

CellCoord footprintOrigin(const Map& map, FVec2 centre, std::int32_t n) {
    // Round to the nearest cell corner (even sizes) or cell centre (odd sizes).
    Fixed fx = centre.x / map.cellSize() - Fixed::fromInt(n) / 2 + 0.5_fx;
    Fixed fy = centre.y / map.cellSize() - Fixed::fromInt(n) / 2 + 0.5_fx;
    return {static_cast<std::int32_t>(fx.toInt()), static_cast<std::int32_t>(fy.toInt())};
}
}  // namespace

FVec2 World::snapBuilding(std::uint16_t kind, FVec2 centre) const {
    std::int32_t n = unitDef(kind).footprint;
    CellCoord o = footprintOrigin(map_, centre, n);
    Fixed half = map_.cellSize() * n / 2;
    return {map_.cellSize() * o.x + half, map_.cellSize() * o.y + half};
}

void World::setFootprint(FVec2 centre, std::int32_t n, bool occupied) {
    CellCoord o = footprintOrigin(map_, centre, n);
    for (std::int32_t y = 0; y < n; ++y)
        for (std::int32_t x = 0; x < n; ++x) map_.setOccupied({o.x + x, o.y + y}, occupied);
    // Paths around the old layout are stale now.
    flowFields_.clear();
}

bool World::canPlaceBuilding(TeamId team, std::uint16_t kind, FVec2 rawCentre) const {
    const UnitDef& def = unitDef(kind);
    if (!def.building) return false;
    const FVec2 centre = snapBuilding(kind, rawCentre);
    const std::int32_t n = def.footprint;
    CellCoord o = footprintOrigin(map_, centre, n);
    for (std::int32_t y = 0; y < n; ++y)
        for (std::int32_t x = 0; x < n; ++x)
            if (!map_.buildable({o.x + x, o.y + y})) return false;

    // A dock reaches the water: navigable cells within a few cells of its edge.
    if (def.shore) {
        bool water = false;
        for (std::int32_t y = -kShoreReach; y < n + kShoreReach && !water; ++y)
            for (std::int32_t x = -kShoreReach; x < n + kShoreReach && !water; ++x)
                water = map_.passable(MoveLayer::Naval, CellCoord{o.x + x, o.y + y});
        if (!water) return false;
    }

    // No units standing on the spot.
    const Fixed half = map_.cellSize() * n / 2 + 1_fx;
    auto units = registry_.view<const Transform, const Mobility>();
    for (auto e : units) {
        if (units.get<const Mobility>(e).layer == MoveLayer::Air && airborne(e)) continue;  // flying overhead
        FVec2 d = units.get<const Transform>(e).pos - centre;
        if (abs(d.x) < half && abs(d.y) < half) return false;
    }
    // Close to the player's own base.
    bool nearBase = false;
    auto buildings = registry_.view<const Building, const Owner, const Transform>();
    for (auto e : buildings) {
        if (buildings.get<const Owner>(e).team != team) continue;
        if ((buildings.get<const Transform>(e).pos - centre).lengthSq() <= kBuildRange * kBuildRange) nearBase = true;
    }
    return nearBase;
}

entt::entity World::spawnBuilding(TeamId team, std::uint16_t kind, FVec2 rawCentre, bool complete) {
    const UnitDef& def = unitDef(kind);
    const FVec2 centre = snapBuilding(kind, rawCentre);
    auto e = registry_.create();
    // Face the middle of the map, where the fight will be.
    FVec2 mid{map_.worldWidth() / 2, map_.worldHeight() / 2};
    FVec2 facing = (mid - centre).normalized();
    if (facing.lengthSq() == 0_fx) facing = {0_fx, 1_fx};
    registry_.emplace<Transform>(e, Transform{centre, centre, facing});
    registry_.emplace<Owner>(e, Owner{team});
    registry_.emplace<Vision>(e, Vision{def.vision});
    registry_.emplace<UnitKind>(e, UnitKind{kind});
    std::int32_t hp = complete ? def.maxHp : std::max(1, def.maxHp / 10);
    registry_.emplace<Health>(e, Health{hp, def.maxHp});
    Building b;
    b.complete = complete;
    b.progress = complete ? def.buildTicks : 0;
    b.rally = map_.clampToMap(centre + facing * (map_.cellSize() * def.footprint / 2 + 14_fx));
    if (def.shore) {
        // Boats gather on the water in front of the dock.
        CellCoord wet = nearestPassable(map_, MoveLayer::Naval, map_.cellOf(centre), def.footprint + kShoreReach + 2);
        if (map_.passable(MoveLayer::Naval, wet)) b.rally = map_.cellCenter(wet);
    }
    registry_.emplace<Building>(e, std::move(b));
    setFootprint(centre, def.footprint, true);
    return e;
}

entt::entity World::spawnCapturePoint(FVec2 pos) {
    auto e = registry_.create();
    FVec2 p = map_.cellCenter(nearestPassable(map_, MoveLayer::Land, map_.cellOf(map_.clampToMap(pos))));
    registry_.emplace<Transform>(e, Transform{p, p, {0_fx, 1_fx}});
    registry_.emplace<CapturePoint>(e);
    return e;
}

std::vector<entt::entity> World::ownedBuildings(const Command& c) const {
    std::vector<std::uint32_t> ids = c.units;
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    std::vector<entt::entity> out;
    for (std::uint32_t id : ids) {
        entt::entity e = entityOf(id);
        if (!registry_.valid(e) || !registry_.all_of<Building, Owner>(e) || registry_.get<Owner>(e).team != c.player) continue;
        out.push_back(e);
    }
    return out;
}

void World::executeBuild(const Command& c) {
    if (c.player >= kMaxTeams || c.param >= kUnitKindCount || c.param == kHeadquarters) return;
    const UnitDef& def = unitDef(c.param);
    PlayerState& ps = players_[c.player];
    if (!def.building || ps.defeated || ps.supply < def.cost * 100 || !fieldedBy(c.param, ps.nation)) return;
    if (!canPlaceBuilding(c.player, c.param, c.target)) return;
    ps.supply -= def.cost * 100;
    spawnBuilding(c.player, c.param, c.target, false);
}

void World::executeTrain(const Command& c) {
    if (c.player >= kMaxTeams || c.param >= kUnitKindCount) return;
    const UnitDef& def = unitDef(c.param);
    PlayerState& ps = players_[c.player];
    if (def.building || def.producedBy == kNoKind || ps.supply < def.cost * 100 || !fieldedBy(c.param, ps.nation)) return;
    // The selected building with the shortest queue takes the order.
    entt::entity best = entt::null;
    std::size_t bestLen = kMaxQueue;
    for (entt::entity e : ownedBuildings(c)) {
        const auto& b = registry_.get<Building>(e);
        if (!b.complete || registry_.get<UnitKind>(e).id != def.producedBy) continue;
        if (b.queue.size() < bestLen) {
            bestLen = b.queue.size();
            best = e;
        }
    }
    if (best == entt::null) return;
    ps.supply -= def.cost * 100;
    registry_.get<Building>(best).queue.push_back(c.param);
}

void World::executeCancelTrain(const Command& c) {
    if (c.player >= kMaxTeams) return;
    for (entt::entity e : ownedBuildings(c)) {
        auto& b = registry_.get<Building>(e);
        if (b.queue.empty()) continue;
        players_[c.player].supply = std::min(kMaxSupply, players_[c.player].supply + unitDef(b.queue.back()).cost * 100);
        b.queue.pop_back();
        if (b.queue.empty()) b.trainTicks = 0;
        return;  // one unit per command
    }
}

void World::executeSetRally(const Command& c) {
    for (entt::entity e : ownedBuildings(c)) registry_.get<Building>(e).rally = map_.clampToMap(c.target);
}

void World::constructionSystem() {
    auto view = registry_.view<Building, Health, const UnitKind>();
    for (auto e : view) {
        auto& b = view.get<Building>(e);
        if (b.complete) continue;
        const UnitDef& def = unitDef(view.get<const UnitKind>(e).id);
        auto& hp = view.get<Health>(e);
        // Hit points grow with the building, from 10 percent to full.
        const std::int32_t grow = def.maxHp * 9 / 10;
        const std::int32_t total = std::max<std::int32_t>(def.buildTicks, 1);
        std::int32_t before = grow * b.progress / total;
        ++b.progress;
        std::int32_t after = grow * b.progress / total;
        hp.hp = std::min(hp.maxHp, hp.hp + after - before);
        if (b.progress >= def.buildTicks) b.complete = true;
    }
}

void World::productionSystem() {
    struct Spawn {
        TeamId team;
        std::uint16_t kind;
        FVec2 at;
        FVec2 rally;
        entt::entity from;
    };
    std::vector<Spawn> spawns;
    auto view = registry_.view<Building, const Transform, const Owner, const UnitKind>();
    for (auto e : view) {
        auto& b = view.get<Building>(e);
        if (!b.complete || b.queue.empty()) continue;
        const UnitDef& unit = unitDef(b.queue.front());
        if (++b.trainTicks < unit.buildTicks) continue;
        b.trainTicks = 0;
        // Roll out of the door facing the rally point.
        const FVec2 centre = view.get<const Transform>(e).pos;
        const std::int32_t n = unitDef(view.get<const UnitKind>(e).id).footprint;
        FVec2 dir = (b.rally - centre).normalized();
        if (dir.lengthSq() == 0_fx) dir = {0_fx, 1_fx};
        FVec2 door = map_.clampToMap(centre + dir * (map_.cellSize() * n / 2 + 4_fx));
        if (unit.layer == MoveLayer::Naval) {
            door = map_.cellCenter(nearestPassable(map_, MoveLayer::Naval, map_.cellOf(centre), n + kShoreReach + 2));
        } else {
            door = map_.cellCenter(nearestPassable(map_, MoveLayer::Land, map_.cellOf(door)));
        }
        if (unit.air == AirRole::Jet) door = centre;  // jets roll out onto their own runway
        spawns.push_back({view.get<const Owner>(e).team, b.queue.front(), door, b.rally, e});
        b.queue.erase(b.queue.begin());
    }
    for (const Spawn& s : spawns) {
        UnitSpawn us;
        us.team = s.team;
        us.kind = s.kind;
        us.pos = s.at;
        us.facing = s.rally - s.at;
        entt::entity u = spawnUnit(us);
        if (unitDef(s.kind).air == AirRole::Jet) {
            // A new jet waits on its airfield, armed, until it is given a job.
            auto& ac = registry_.get<Aircraft>(u);
            ac.landed = true;
            ac.home = idOf(s.from);
            continue;
        }
        orderMove({u}, s.rally, true);
    }
}

void World::captureSystem() {
    auto view = registry_.view<CapturePoint, const Transform>();
    for (auto e : view) {
        auto& cp = view.get<CapturePoint>(e);
        const FVec2 at = view.get<const Transform>(e).pos;
        std::array<std::int32_t, kMaxTeams> present{};
        // Only infantry capture: walk the buckets around the point.
        const Fixed bucketSize = map_.cellSize() * kBucketCells;
        CellCoord c = map_.cellOf(at);
        std::int32_t bx = c.x / kBucketCells, by = c.y / kBucketCells;
        auto reach = static_cast<std::int32_t>((kCaptureRadius / bucketSize).toInt()) + 1;
        for (std::int32_t y = std::max(0, by - reach); y <= std::min(bucketsY_ - 1, by + reach); ++y)
            for (std::int32_t x = std::max(0, bx - reach); x <= std::min(bucketsX_ - 1, bx + reach); ++x)
                for (std::int32_t i = bucketHead_[static_cast<std::size_t>(y * bucketsX_ + x)]; i != -1;
                     i = bucketNext_[static_cast<std::size_t>(i)]) {
                    const Combatant& u = combatants_[static_cast<std::size_t>(i)];
                    if (u.armor != ArmorClass::Infantry || !registry_.valid(u.e)) continue;
                    if ((u.pos - at).lengthSq() <= kCaptureRadius * kCaptureRadius) ++present[u.team % kMaxTeams];
                }
        // Allies capture together: count soldiers per alliance. The point goes to the ally with
        // the most soldiers on it (the lowest team number on a tie).
        TeamId only = CapturePoint::kNeutral;
        std::int32_t alliancesHere = 0, together = 0;
        std::uint32_t seen = 0;  // bit per alliance
        for (std::uint32_t t = 0; t < kMaxTeams; ++t) {
            if (present[t] == 0) continue;
            const std::uint32_t bit = 1u << (alliance(static_cast<TeamId>(t)) % 32);
            if (!(seen & bit)) ++alliancesHere;
            seen |= bit;
        }
        if (alliancesHere != 1) continue;  // empty or contested: nothing changes
        for (std::uint32_t t = 0; t < kMaxTeams; ++t) {
            together += present[t];
            if (present[t] > 0 && (only == CapturePoint::kNeutral || present[t] > present[only])) only = static_cast<TeamId>(t);
        }
        const std::int32_t rate = std::min(together, kCaptureRateCap);
        if (cp.owner != CapturePoint::kNeutral && allied(cp.owner, only)) {
            cp.progress = std::min(CapturePoint::kFull, cp.progress + rate);
        } else if (cp.owner != CapturePoint::kNeutral) {
            // Take it off the enemy first: it becomes neutral at zero.
            cp.progress -= rate;
            if (cp.progress <= 0) {
                cp.owner = CapturePoint::kNeutral;
                cp.capturer = only;
                cp.progress = 0;
            }
        } else if ((cp.capturer != CapturePoint::kNeutral && allied(cp.capturer, only)) || cp.progress == 0) {
            cp.capturer = only;
            cp.progress += rate;
            if (cp.progress >= CapturePoint::kFull) {
                cp.progress = CapturePoint::kFull;
                cp.owner = only;
            }
        } else {
            cp.progress = std::max(0, cp.progress - rate);
        }
    }
}

void World::economySystem() {
    std::array<std::int32_t, kMaxTeams> income{};
    std::array<bool, kMaxTeams> hasHq{};
    auto buildings = registry_.view<const Building, const Owner, const UnitKind>();
    for (auto e : buildings) {
        if (buildings.get<const UnitKind>(e).id != kHeadquarters) continue;
        TeamId t = buildings.get<const Owner>(e).team % kMaxTeams;
        hasHq[t] = true;
        income[t] += kHqIncome;
    }
    auto points = registry_.view<const CapturePoint>();
    for (auto e : points) {
        TeamId owner = points.get<const CapturePoint>(e).owner;
        if (owner != CapturePoint::kNeutral) income[owner % kMaxTeams] += kPointIncome;
    }
    // Brutal computer players get half as much income again.
    for (const AiBrain& b : brains_)
        if (b.difficulty == AiDifficulty::Brutal) income[b.team % kMaxTeams] += income[b.team % kMaxTeams] / 2;
    for (std::uint32_t t = 0; t < kMaxTeams; ++t) {
        players_[t].income = players_[t].defeated ? 0 : income[t];
        players_[t].supply = std::min(kMaxSupply, players_[t].supply + players_[t].income);
    }

    if (!victoryEnabled_ || winner_ != kNoWinner) return;
    // An alliance is still in the match while any of its teams has a headquarters.
    std::uint32_t standing = 0;  // bit per alliance
    TeamId last = kNoWinner;
    for (std::uint32_t t = 0; t < config_.teams && t < kMaxTeams; ++t) {
        if (!hasHq[t]) players_[t].defeated = true;
        if (!players_[t].defeated) {
            standing |= 1u << (players_[t].alliance % 32);
            last = players_[t].alliance;
        }
    }
    if ((standing & (standing - 1)) == 0) winner_ = last;  // one alliance left (or none)
}

}  // namespace rts::sim
