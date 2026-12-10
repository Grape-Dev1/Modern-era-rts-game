#pragma once

// Terrain used by the simulation: heights, passability and movement cost per layer.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "rts/core/fixed.hpp"

namespace rts::sim {

enum class MoveLayer : std::uint8_t { Land = 0, Naval = 1, Air = 2 };

struct CellCoord {
    std::int32_t x = 0;
    std::int32_t y = 0;
    constexpr bool operator==(const CellCoord&) const = default;
};

// Which terrain generator builds the map.
enum class MapPreset : std::uint8_t {
    Random = 0,      // rolling noise terrain from the seed
    IronValley = 1,  // the M2 test map: two bases split by a river with three fords
    HarborPoint = 2, // coastal map: two seas with islands, a harbour by each base, a river mouth at each end
    Imported = 3,    // heights from a map file (real-world terrain), named by MapDesc::name
};

// Heights read from a map file (assets/maps/<name>.rtsmap), in millimetres at the cell corners.
struct HeightField {
    std::int32_t width = 0;   // cells
    std::int32_t height = 0;  // cells
    std::int32_t cellSizeMm = 4000;
    std::vector<std::int32_t> heightsMm;  // (width + 1) * (height + 1), row 0 is the southern edge
    std::uint64_t hash = 0;               // of the file contents, so every player has the same map
};

struct MapDesc {
    std::int32_t width = 256;     // cells
    std::int32_t height = 256;    // cells
    Fixed cellSize = 4_fx;        // metres per cell
    std::uint64_t seed = 1;
    Fixed seaLevel = 0_fx;
    MapPreset preset = MapPreset::Random;
    // Imported maps only: the file's name (without folder or extension), its hash, and the
    // heights themselves once loaded with resolveMap().
    std::string name;
    std::uint64_t fieldHash = 0;
    std::shared_ptr<const HeightField> field;
};

// Loads an .rtsmap file. Returns null with a reason on failure.
std::shared_ptr<const HeightField> loadHeightField(const std::string& path, std::string* error = nullptr);
// For an imported map, loads assets/maps/<name>.rtsmap into `desc` (size, cell size, heights) and
// checks its hash against desc.fieldHash when that is set. Other maps need nothing and succeed.
bool resolveMap(MapDesc& desc, const std::string& assetDir, std::string* error = nullptr);
// The real-world maps that ship with the game: file name and the name shown to players.
struct ImportedMapInfo {
    const char* file;
    const char* title;
};
inline constexpr ImportedMapInfo kImportedMaps[] = {{"fulda_gap", "FULDA GAP"}};

// What stands on a cell, for cover and for drawing it.
enum class Feature : std::uint8_t { None = 0, Scrub = 1, Woods = 2, Crater = 3, Wreck = 4 };

class Map {
public:
    // Cost value for a cell that cannot be entered.
    static constexpr std::uint8_t kBlocked = 0;

    explicit Map(const MapDesc& desc);

    const MapDesc& desc() const { return desc_; }
    std::int32_t width() const { return desc_.width; }
    std::int32_t height() const { return desc_.height; }
    Fixed cellSize() const { return desc_.cellSize; }
    Fixed worldWidth() const { return desc_.cellSize * desc_.width; }
    Fixed worldHeight() const { return desc_.cellSize * desc_.height; }

    bool inBounds(CellCoord c) const { return c.x >= 0 && c.y >= 0 && c.x < desc_.width && c.y < desc_.height; }
    std::int32_t index(CellCoord c) const { return c.y * desc_.width + c.x; }
    CellCoord cellOf(FVec2 p) const;
    FVec2 cellCenter(CellCoord c) const;
    FVec2 clampToMap(FVec2 p) const;

    // Height at grid vertex (0..width, 0..height).
    Fixed vertexHeight(std::int32_t vx, std::int32_t vy) const;
    // Bilinear height at a world position.
    Fixed heightAt(FVec2 p) const;

    // Movement cost for a layer: kBlocked (0) or 1..255, where 10 is flat open ground.
    std::uint8_t cost(MoveLayer layer, CellCoord c) const;
    bool passable(MoveLayer layer, CellCoord c) const { return inBounds(c) && cost(layer, c) != kBlocked; }
    bool passable(MoveLayer layer, FVec2 p) const { return passable(layer, cellOf(p)); }

    const std::vector<Fixed>& vertexHeights() const { return heights_; }

    // Cover on a cell, 0 (open ground) to 100 (solid). Soldiers seek it; it makes them harder
    // to hit and shields them from blasts.
    std::uint8_t cover(CellCoord c) const { return inBounds(c) ? cover_[static_cast<std::size_t>(index(c))] : 0; }
    Feature feature(CellCoord c) const { return inBounds(c) ? features_[static_cast<std::size_t>(index(c))] : Feature::None; }
    // Battle damage creates new cover: shell craters and burnt-out wrecks. Never lowers cover.
    void addFeature(CellCoord c, Feature f, std::uint8_t cover);
    const std::vector<std::uint8_t>& coverGrid() const { return cover_; }

    // Buildings occupy cells: land units cannot enter them while the building stands.
    void setOccupied(CellCoord c, bool occupied);
    bool occupied(CellCoord c) const { return inBounds(c) && occupied_[static_cast<std::size_t>(index(c))] != 0; }
    // Ground a building could stand on (land, not too steep, not already built on).
    bool buildable(CellCoord c) const { return inBounds(c) && landCost_[static_cast<std::size_t>(index(c))] != kBlocked && landCost_[static_cast<std::size_t>(index(c))] <= 24 && !occupied(c); }
    const std::vector<Feature>& features() const { return features_; }

private:
    void generateHeights();
    void generateIronValley();
    void generateHarborPoint();
    void loadField();
    void computeCosts();
    void generateCover();

    MapDesc desc_;
    std::vector<Fixed> heights_;            // (width + 1) * (height + 1)
    std::vector<std::uint8_t> landCost_;    // width * height
    std::vector<std::uint8_t> navalCost_;   // width * height
    std::vector<std::uint8_t> cover_;       // width * height
    std::vector<Feature> features_;         // width * height
    std::vector<std::uint8_t> occupied_;    // width * height, 1 under a building
};

}  // namespace rts::sim
