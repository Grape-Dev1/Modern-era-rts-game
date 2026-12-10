#include "rts/sim/map.hpp"

#include <algorithm>

namespace rts::sim {
namespace {

std::uint32_t hash3(std::int32_t x, std::int32_t y, std::uint64_t seed) {
    std::uint64_t h = seed * 0x9E3779B97F4A7C15ULL;
    h ^= static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) * 0xC2B2AE3D27D4EB4FULL;
    h ^= static_cast<std::uint64_t>(static_cast<std::uint32_t>(y)) * 0x165667B19E3779F9ULL;
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDULL;
    h ^= h >> 33;
    h *= 0xC4CEB9FE1A85EC53ULL;
    h ^= h >> 33;
    return static_cast<std::uint32_t>(h);
}

// Lattice value in [0, 1).
Fixed latticeValue(std::int32_t x, std::int32_t y, std::uint64_t seed) {
    return Fixed::fromRaw(static_cast<std::int64_t>(hash3(x, y, seed) >> 16));
}

Fixed smoothstep(Fixed t) { return t * t * (3_fx - t * 2); }

// Smooth value noise in [0, 1) with lattice spacing `spacing` vertices.
Fixed valueNoise(std::int32_t vx, std::int32_t vy, std::int32_t spacing, std::uint64_t seed) {
    std::int32_t gx = vx / spacing;
    std::int32_t gy = vy / spacing;
    Fixed tx = smoothstep(Fixed::fromRatio(vx % spacing, spacing));
    Fixed ty = smoothstep(Fixed::fromRatio(vy % spacing, spacing));
    Fixed a = latticeValue(gx, gy, seed);
    Fixed b = latticeValue(gx + 1, gy, seed);
    Fixed c = latticeValue(gx, gy + 1, seed);
    Fixed d = latticeValue(gx + 1, gy + 1, seed);
    return lerp(lerp(a, b, tx), lerp(c, d, tx), ty);
}

// Smooth bump: 1 at the centre, 0 at `radius` and beyond (all in the same units).
Fixed bump(Fixed dx, Fixed dy, Fixed radius) {
    Fixed d2 = dx * dx + dy * dy;
    Fixed r2 = radius * radius;
    if (d2 >= r2) return 0_fx;
    Fixed t = 1_fx - d2 / r2;
    return t * t;
}

// sin(x) for any x, Bhaskara I's approximation (within about 0.2 percent), integer-exact everywhere.
Fixed fixedSin(Fixed x) {
    const Fixed pi = Fixed::fromRaw(205887);  // 3.14159 in Q16
    const Fixed twoPi = pi * 2;
    while (x > pi) x -= twoPi;
    while (x < -pi) x += twoPi;
    bool neg = x < 0_fx;
    if (neg) x = -x;
    Fixed p = x * (pi - x);
    Fixed r = (p * 16) / (pi * pi * 5 - p * 4);
    return neg ? -r : r;
}

}  // namespace

Map::Map(const MapDesc& desc) : desc_(desc) {
    generateHeights();
    computeCosts();
    generateCover();
}

void Map::generateCover() {
    const auto cells = static_cast<std::size_t>(desc_.width * desc_.height);
    cover_.assign(cells, 0);
    occupied_.assign(cells, 0);
    features_.assign(cells, Feature::None);
    const std::uint64_t woodsSeed = desc_.seed * 31 + 77;
    const std::uint64_t scrubSeed = desc_.seed * 17 + 5;
    for (std::int32_t y = 0; y < desc_.height; ++y) {
        for (std::int32_t x = 0; x < desc_.width; ++x) {
            auto i = static_cast<std::size_t>(y * desc_.width + x);
            if (landCost_[i] == kBlocked) continue;
            if (desc_.preset == MapPreset::IronValley || desc_.preset == MapPreset::HarborPoint) {
                // Keep the bases and the fords clear; woods elsewhere follow the noise below.
                Fixed u = Fixed::fromRatio(x, desc_.width), v = Fixed::fromRatio(y, desc_.height);
                if (bump(u - 0.14_fx, v - 0.14_fx, 0.13_fx) > 0_fx || bump(u - 0.86_fx, v - 0.86_fx, 0.13_fx) > 0_fx) continue;
                if (abs(u + v - 1_fx) < 0.07_fx) continue;
            }
            // Woods grow in patches; scrub, rocks and ditches are scattered everywhere.
            Fixed woods = valueNoise(x, y, 12, woodsSeed) * 2 + valueNoise(x, y, 4, woodsSeed + 1);
            if (woods > 2.05_fx) {
                features_[i] = Feature::Woods;
                cover_[i] = 70;
            } else if (hash3(x, y, scrubSeed) % 100 < 5) {
                features_[i] = Feature::Scrub;
                cover_[i] = 45;
            }
        }
    }
}

void Map::setOccupied(CellCoord c, bool occ) {
    if (inBounds(c)) occupied_[static_cast<std::size_t>(index(c))] = occ ? 1 : 0;
}

void Map::addFeature(CellCoord c, Feature f, std::uint8_t amount) {
    if (!inBounds(c)) return;
    auto i = static_cast<std::size_t>(index(c));
    if (landCost_[i] == kBlocked || cover_[i] >= amount) return;
    cover_[i] = amount;
    features_[i] = f;
}

CellCoord Map::cellOf(FVec2 p) const {
    return {static_cast<std::int32_t>((p.x / desc_.cellSize).toInt()),
            static_cast<std::int32_t>((p.y / desc_.cellSize).toInt())};
}

FVec2 Map::cellCenter(CellCoord c) const {
    return {desc_.cellSize * c.x + desc_.cellSize / 2, desc_.cellSize * c.y + desc_.cellSize / 2};
}

FVec2 Map::clampToMap(FVec2 p) const {
    Fixed eps = Fixed::fromRaw(1);
    return {clamp(p.x, 0_fx, worldWidth() - eps), clamp(p.y, 0_fx, worldHeight() - eps)};
}

Fixed Map::vertexHeight(std::int32_t vx, std::int32_t vy) const {
    vx = std::clamp(vx, 0, desc_.width);
    vy = std::clamp(vy, 0, desc_.height);
    return heights_[static_cast<std::size_t>(vy * (desc_.width + 1) + vx)];
}

Fixed Map::heightAt(FVec2 p) const {
    p = clampToMap(p);
    Fixed fx = p.x / desc_.cellSize;
    Fixed fy = p.y / desc_.cellSize;
    auto vx = static_cast<std::int32_t>(fx.toInt());
    auto vy = static_cast<std::int32_t>(fy.toInt());
    Fixed tx = fx - Fixed::fromInt(vx);
    Fixed ty = fy - Fixed::fromInt(vy);
    Fixed h00 = vertexHeight(vx, vy);
    Fixed h10 = vertexHeight(vx + 1, vy);
    Fixed h01 = vertexHeight(vx, vy + 1);
    Fixed h11 = vertexHeight(vx + 1, vy + 1);
    return lerp(lerp(h00, h10, tx), lerp(h01, h11, tx), ty);
}

std::uint8_t Map::cost(MoveLayer layer, CellCoord c) const {
    if (!inBounds(c)) return kBlocked;
    auto i = static_cast<std::size_t>(index(c));
    switch (layer) {
        case MoveLayer::Land: return occupied_[i] ? kBlocked : landCost_[i];
        case MoveLayer::Naval: return navalCost_[i];
        case MoveLayer::Air: return 10;
    }
    return kBlocked;
}

void Map::generateHeights() {
    if (desc_.preset == MapPreset::IronValley) {
        generateIronValley();
        return;
    }
    if (desc_.preset == MapPreset::HarborPoint) {
        generateHarborPoint();
        return;
    }
    if (desc_.preset == MapPreset::Imported) {
        loadField();
        return;
    }
    const std::int32_t vw = desc_.width + 1;
    const std::int32_t vh = desc_.height + 1;
    heights_.assign(static_cast<std::size_t>(vw * vh), Fixed{});

    struct Octave {
        std::int32_t spacing;
        Fixed amplitude;
    };
    // Large hills down to small bumps. Heights in metres.
    const Octave octaves[] = {{64, 48_fx}, {32, 20_fx}, {16, 8_fx}, {8, 3_fx}};

    for (std::int32_t vy = 0; vy < vh; ++vy) {
        for (std::int32_t vx = 0; vx < vw; ++vx) {
            Fixed h = -14_fx;  // shifts part of the map below sea level
            std::uint64_t octaveSeed = desc_.seed;
            for (const Octave& o : octaves) {
                h += valueNoise(vx, vy, o.spacing, octaveSeed) * o.amplitude;
                octaveSeed = octaveSeed * 6364136223846793005ULL + 1442695040888963407ULL;
            }
            heights_[static_cast<std::size_t>(vy * vw + vx)] = h + desc_.seaLevel;
        }
    }
}

void Map::generateIronValley() {
    // Iron Valley: two bases on low plateaus in the south-west and north-east corners. A river
    // winds between them from north-west to south-east and can be crossed at three fords. Two
    // wooded hills on the flanks make chokepoints. Point-symmetric, so both sides are equal.
    const std::int32_t W = desc_.width, H = desc_.height;
    const std::int32_t vw = W + 1, vh = H + 1;
    heights_.assign(static_cast<std::size_t>(vw * vh), Fixed{});
    const Fixed riverHalf = 0.02_fx, bankWidth = 0.06_fx, fordHalf = 0.04_fx;
    const Fixed fords[3] = {-0.48_fx, 0_fx, 0.48_fx};
    for (std::int32_t vy = 0; vy < vh; ++vy) {
        for (std::int32_t vx = 0; vx < vw; ++vx) {
            Fixed u = Fixed::fromRatio(vx, W), v = Fixed::fromRatio(vy, H);
            // Gentle rolling ground, averaged with its mirror image so both halves match.
            Fixed n = valueNoise(vx, vy, 32, desc_.seed) * 6 + valueNoise(vx, vy, 12, desc_.seed + 9) * 2 +
                      valueNoise(W - vx, H - vy, 32, desc_.seed) * 6 + valueNoise(W - vx, H - vy, 12, desc_.seed + 9) * 2;
            Fixed h = 5_fx + n / 2;
            h += bump(u - 0.14_fx, v - 0.14_fx, 0.16_fx) * 6 + bump(u - 0.86_fx, v - 0.86_fx, 0.16_fx) * 6;  // base plateaus
            h += bump(u - 0.38_fx, v - 0.8_fx, 0.1_fx) * 22 + bump(u - 0.62_fx, v - 0.2_fx, 0.1_fx) * 22;  // flank hills
            h += bump(u - 0.5_fx, v - 0.9_fx, 0.12_fx) * 10 + bump(u - 0.5_fx, v - 0.1_fx, 0.12_fx) * 10;

            // The river: distance across the valley diagonal, with a meander.
            Fixed along = u - v;              // -1..1, north-west to south-east
            Fixed across = u + v - 1_fx;      // 0 on the centre line
            Fixed meander = fixedSin(along * 9) * 0.05_fx;
            Fixed d = abs(across - meander);
            bool atFord = false;
            for (Fixed f : fords) atFord = atFord || abs(along - f) < fordHalf;
            if (d < riverHalf + bankWidth) {
                Fixed bed = atFord ? desc_.seaLevel + 1.6_fx : desc_.seaLevel - 3_fx;
                if (d < riverHalf) {
                    h = bed;
                } else {
                    Fixed t = (d - riverHalf) / bankWidth;  // 0 at the water, 1 at the top of the bank
                    h = lerp(bed, max(h, bed), t * t * (3_fx - t * 2));
                }
            }
            heights_[static_cast<std::size_t>(vy * vw + vx)] = h;
        }
    }
}

void Map::generateHarborPoint() {
    // Harbor Point: the two bases sit on the same south-west / north-east corners as Iron Valley,
    // but the other two corners are open sea, each with an island. A strip of coast runs past each
    // base, so each side has a harbour of its own that opens into one of the seas. A river crosses
    // the middle from one sea to the other (a river mouth at each end) with three fords.
    // Point-symmetric, so both sides are equal.
    const std::int32_t W = desc_.width, H = desc_.height;
    const std::int32_t vw = W + 1, vh = H + 1;
    heights_.assign(static_cast<std::size_t>(vw * vh), Fixed{});
    const Fixed riverHalf = 0.02_fx, bankWidth = 0.05_fx, fordHalf = 0.035_fx;
    const Fixed fords[3] = {-0.22_fx, 0_fx, 0.22_fx};
    const Fixed bayRadius = 0.4_fx, harbourEdge = 0.065_fx, islandRadius = 0.06_fx;
    // Shoreline, from inland out to sea: a long gentle slope, a flat strip of sand (room for a
    // dock), then the drop to deep water.
    const Fixed slopeWidth = 0.05_fx, sandWidth = 0.025_fx, shelf = 0.02_fx;
    const Fixed seaDepth = 7_fx;
    for (std::int32_t vy = 0; vy < vh; ++vy) {
        for (std::int32_t vx = 0; vx < vw; ++vx) {
            Fixed u = Fixed::fromRatio(vx, W), v = Fixed::fromRatio(vy, H);
            Fixed n = valueNoise(vx, vy, 32, desc_.seed) * 6 + valueNoise(vx, vy, 12, desc_.seed + 9) * 2 +
                      valueNoise(W - vx, H - vy, 32, desc_.seed) * 6 + valueNoise(W - vx, H - vy, 12, desc_.seed + 9) * 2;
            Fixed h = 3_fx + n / 4;
            h += bump(u - 0.14_fx, v - 0.14_fx, 0.16_fx) * 3 + bump(u - 0.86_fx, v - 0.86_fx, 0.16_fx) * 3;  // base plateaus
            h += bump(u - 0.55_fx, v - 0.72_fx, 0.08_fx) * 16 + bump(u - 0.45_fx, v - 0.28_fx, 0.08_fx) * 16;  // headlands

            // How far into the sea this point is (positive = water): the two bays, plus the
            // harbour strips along the south and north edges.
            Fixed sea = max(bayRadius - FVec2{1_fx - u, v}.length(), bayRadius - FVec2{u, 1_fx - v}.length());
            sea = max(sea, harbourEdge - v - max(0_fx, 0.06_fx - u) * 2);
            sea = max(sea, v - (1_fx - harbourEdge) - max(0_fx, u - 0.94_fx) * 2);
            // A wavy coastline (the wobble is mirrored too).
            Fixed wobble = (valueNoise(vx, vy, 10, desc_.seed + 21) + valueNoise(W - vx, H - vy, 10, desc_.seed + 21) - 1_fx) * 0.012_fx;
            sea += wobble;
            // Islands, one in each bay.
            sea = min(sea, FVec2{u - 0.9_fx, v - 0.26_fx}.length() - islandRadius);
            sea = min(sea, FVec2{u - 0.1_fx, v - 0.74_fx}.length() - islandRadius);
            if (sea > -(slopeWidth + sandWidth)) {
                const Fixed floor = desc_.seaLevel - seaDepth, sand = desc_.seaLevel + 1_fx;
                if (sea >= shelf) {
                    h = floor;
                } else if (sea >= 0_fx) {
                    h = lerp(sand, floor, smoothstep(sea / shelf));
                } else if (sea >= -sandWidth) {
                    h = sand;
                } else {
                    h = lerp(sand, h, smoothstep((-sea - sandWidth) / slopeWidth));
                }
            }

            // The river, from the north-west sea to the south-east one, deep enough for boats
            // between the fords and the sea.
            Fixed along = u - v;
            Fixed across = u + v - 1_fx;
            Fixed meander = fixedSin(along * 11) * 0.035_fx;
            Fixed d = abs(across - meander);
            bool atFord = false;
            for (Fixed f : fords) atFord = atFord || abs(along - f) < fordHalf;
            if (d < riverHalf + bankWidth) {
                Fixed bed = atFord ? desc_.seaLevel + 1.6_fx : desc_.seaLevel - 3.5_fx;
                if (d < riverHalf) {
                    h = min(h, bed);
                } else {
                    Fixed t = (d - riverHalf) / bankWidth;
                    h = min(h, lerp(bed, max(h, bed), smoothstep(t)));
                }
            }
            heights_[static_cast<std::size_t>(vy * vw + vx)] = h;
        }
    }
}

void Map::loadField() {
    // Without its file the map is flat ground, so a missing file shows up as a mistake, not a crash.
    const std::int32_t vw = desc_.width + 1, vh = desc_.height + 1;
    heights_.assign(static_cast<std::size_t>(vw * vh), 5_fx);
    const HeightField* f = desc_.field.get();
    if (!f || f->width != desc_.width || f->height != desc_.height) return;
    for (std::size_t i = 0; i < heights_.size() && i < f->heightsMm.size(); ++i)
        heights_[i] = Fixed::fromRaw(static_cast<std::int64_t>(f->heightsMm[i]) * Fixed::kOne / 1000) + desc_.seaLevel;
}

void Map::computeCosts() {
    const auto cells = static_cast<std::size_t>(desc_.width * desc_.height);
    landCost_.assign(cells, kBlocked);
    navalCost_.assign(cells, kBlocked);

    const Fixed shoreMargin = 0.5_fx;
    const Fixed navalDepth = 1.5_fx;
    const Fixed maxSlope = 0.7_fx;  // rise over run

    for (std::int32_t y = 0; y < desc_.height; ++y) {
        for (std::int32_t x = 0; x < desc_.width; ++x) {
            Fixed h[4] = {vertexHeight(x, y), vertexHeight(x + 1, y), vertexHeight(x, y + 1), vertexHeight(x + 1, y + 1)};
            Fixed lo = min(min(h[0], h[1]), min(h[2], h[3]));
            Fixed hi = max(max(h[0], h[1]), max(h[2], h[3]));
            auto i = static_cast<std::size_t>(y * desc_.width + x);

            if (lo > desc_.seaLevel + shoreMargin) {
                Fixed slope = (hi - lo) / desc_.cellSize;
                if (slope <= maxSlope) {
                    // 10 on flat ground, up to about 38 on the steepest passable slope.
                    landCost_[i] = static_cast<std::uint8_t>(10 + (slope * 40).toInt());
                }
            }
            if (hi < desc_.seaLevel - navalDepth) {
                navalCost_[i] = 10;
            }
        }
    }
}

}  // namespace rts::sim
