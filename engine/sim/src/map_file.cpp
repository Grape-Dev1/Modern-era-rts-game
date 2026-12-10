// Map files for imported (real-world) terrain. See tools/terrain/import_heightmap.py.

#include <fstream>
#include <iterator>

#include "rts/core/hash.hpp"
#include "rts/sim/command.hpp"
#include "rts/sim/map.hpp"

namespace rts::sim {

std::shared_ptr<const HeightField> loadHeightField(const std::string& path, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (error) *error = "cannot open " + path;
        return nullptr;
    }
    std::vector<char> raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) bytes[i] = static_cast<std::byte>(raw[i]);
    ByteReader r(bytes);
    auto field = std::make_shared<HeightField>();
    const bool magic = r.u8() == 'R' && r.u8() == 'T' && r.u8() == 'S' && r.u8() == 'M';
    const std::uint32_t version = r.u32();
    field->width = static_cast<std::int32_t>(r.u32());
    field->height = static_cast<std::int32_t>(r.u32());
    field->cellSizeMm = r.i32();
    if (!r.ok() || !magic || version != 1 || field->width <= 0 || field->height <= 0 || field->width > 4096 ||
        field->height > 4096 || field->cellSizeMm < 500 || field->cellSizeMm > 50000) {
        if (error) *error = path + " is not a map file this version can read";
        return nullptr;
    }
    const auto count = static_cast<std::size_t>(field->width + 1) * static_cast<std::size_t>(field->height + 1);
    field->heightsMm.resize(count);
    for (auto& h : field->heightsMm) h = r.i32();
    if (!r.ok() || !r.atEnd()) {
        if (error) *error = path + " is cut short or too long";
        return nullptr;
    }
    Hasher hasher;
    hasher.addBytes(bytes);
    field->hash = hasher.value();
    return field;
}

bool resolveMap(MapDesc& desc, const std::string& assetDir, std::string* error) {
    if (desc.preset != MapPreset::Imported) return true;
    if (desc.name.empty() || desc.name.find_first_of("/\\.") != std::string::npos) {
        if (error) *error = "bad map name '" + desc.name + "'";
        return false;
    }
    std::string dir = assetDir;
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
    auto field = loadHeightField(dir + "maps/" + desc.name + ".rtsmap", error);
    if (!field) return false;
    if (desc.fieldHash != 0 && desc.fieldHash != field->hash) {
        if (error) *error = "map '" + desc.name + "' differs from the one this match was made with";
        return false;
    }
    desc.fieldHash = field->hash;
    desc.width = field->width;
    desc.height = field->height;
    desc.cellSize = Fixed::fromRatio(field->cellSizeMm, 1000);
    desc.field = std::move(field);
    return true;
}

}  // namespace rts::sim
