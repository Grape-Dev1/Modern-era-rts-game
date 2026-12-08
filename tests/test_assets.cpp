#include <doctest/doctest.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "rts/assets/model.hpp"

using namespace rts::assets;

namespace {

// The assets folder: RTS_ASSET_DIR in the environment, then the source tree this was built from,
// then ./assets (a downloaded build run from its own folder, where the build machine's path
// does not exist).
std::string assetDir() {
    if (const char* env = std::getenv("RTS_ASSET_DIR"); env && *env) return env;
    if (std::filesystem::exists(RTS_ASSET_DIR)) return RTS_ASSET_DIR;
    return "assets";
}

std::span<const std::uint8_t> bytes(const std::string& s) {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}

// One triangle (positions only, no normals or UVs) in a node moved up by 2 m, using a
// material named "team_paint". The buffer is embedded as base64:
// three vec3 floats (0,0,0) (1,0,0) (0,0,1), then uint16 indices 0 1 2 and 2 bytes of padding.
const char* kTriangle = R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"name": "hull", "mesh": 0, "translation": [0, 2, 0], "children": [1]},
            {"name": "muzzle", "translation": [0, 0, 5]}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1, "material": 0}]}],
  "materials": [{"name": "team_paint", "pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.5, 0.5, 1], "metallicFactor": 0.25}}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 0, 1]},
    {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}
  ],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 6}],
  "buffers": [{"byteLength": 44, "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAAAAAAIA/AAABAAIAAAA="}]
})";

}  // namespace

TEST_CASE("glTF loader flattens nodes and reads materials") {
    LoadResult r = loadGltfFromMemory(bytes(kTriangle));
    REQUIRE_MESSAGE(r.model.has_value(), r.error);
    const ModelData& m = *r.model;
    CHECK(m.triangleCount() == 1);
    REQUIRE(m.vertices.size() == 3);
    // Node translation is applied.
    CHECK(m.vertices[1].position.x == doctest::Approx(1.0f));
    CHECK(m.vertices[1].position.y == doctest::Approx(2.0f));
    // Missing normals are generated, facing up or down for a flat triangle in the XZ plane.
    CHECK(std::abs(m.vertices[0].normal.y) == doctest::Approx(1.0f));
    // Material, plus the built-in default material.
    REQUIRE(m.materials.size() == 2);
    CHECK(m.materials[0].teamColor);
    CHECK(m.materials[0].metallicFactor == doctest::Approx(0.25f));
    CHECK(m.parts.size() == 1);
    CHECK(m.parts[0].material == 0);
    // Named empty nodes are kept as attachment points, in model space.
    const NodeInfo* muzzle = m.findNode("muzzle");
    REQUIRE(muzzle != nullptr);
    CHECK(muzzle->transform[3].y == doctest::Approx(2.0f));
    CHECK(muzzle->transform[3].z == doctest::Approx(5.0f));
    CHECK(m.boundsMax.x == doctest::Approx(1.0f));
}

TEST_CASE("glTF loader rejects bad input") {
    CHECK_FALSE(loadGltfFromMemory(bytes("not json")).model.has_value());
    CHECK_FALSE(loadGltf("does/not/exist.glb").model.has_value());
}

TEST_CASE("placeholder unit models load with textures and attachment points") {
    for (const char* name : {"mbt_heavy", "ifv", "rifleman", "at_soldier", "spg"}) {
        CAPTURE(name);
        LoadResult r = loadGltf(assetDir() + "/models/varkov/" + name + ".glb");
        REQUIRE_MESSAGE(r.model.has_value(), r.error);
        const ModelData& m = *r.model;
        CHECK(m.triangleCount() > 100);
        CHECK(m.triangleCount() < 15000);  // style guide budget
        CHECK(m.findNode("muzzle") != nullptr);
        CHECK(m.boundsMin.y >= -0.01f);  // origin on the ground
        bool hasTeam = false;
        for (const auto& mat : m.materials) hasTeam = hasTeam || mat.teamColor;
        CHECK(hasTeam);
        CHECK(m.textures.size() >= 3);
        for (const auto& mat : m.materials) {
            // Colour textures are sRGB, data textures (normals, roughness/metal) are linear.
            if (mat.baseColorTexture >= 0) CHECK(m.textures[static_cast<std::size_t>(mat.baseColorTexture)].srgb);
            if (mat.normalTexture >= 0) CHECK_FALSE(m.textures[static_cast<std::size_t>(mat.normalTexture)].srgb);
            if (mat.metallicRoughnessTexture >= 0) CHECK_FALSE(m.textures[static_cast<std::size_t>(mat.metallicRoughnessTexture)].srgb);
        }
        for (const auto& t : m.textures) CHECK(t.rgba.size() == std::size_t{t.width} * t.height * 4);
        // Baked weathering: vertex colours are present and not all white.
        bool weathered = false;
        for (const auto& v : m.vertices) weathered = weathered || v.color.a < 0.99f;
        CHECK(weathered);
        MESSAGE(std::string(name) << ": " << m.triangleCount() << " triangles");
    }
}
