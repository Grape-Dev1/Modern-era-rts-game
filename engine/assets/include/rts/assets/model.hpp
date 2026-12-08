#pragma once

// glTF 2.0 model loading (.glb or .gltf) into plain CPU-side data.
// No GPU code here, so the loader can be unit-tested and used by tools.
//
// The loader flattens the node tree: every mesh is moved into model space (node transforms
// applied), and each glTF primitive becomes one MeshPart. Named nodes are kept as attachment
// points (muzzle, exhaust, turret) so effects and animation can find them later.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace rts::assets {

struct Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv;
    glm::vec4 tangent;  // xyz = tangent, w = bitangent sign
    glm::vec4 color;    // glTF COLOR_0 (linear), multiplies base colour; used for baked dirt and occlusion
};
static_assert(sizeof(Vertex) == 64, "Vertex layout is shared with the GPU vertex input");

// Always RGBA8 after decoding.
struct TextureData {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool srgb = false;  // true for colour textures (base color, emissive), false for data (normals, roughness)
    std::vector<std::uint8_t> rgba;
};

enum class AlphaMode : std::uint8_t { Opaque, Mask, Blend };

struct MaterialData {
    std::string name;
    glm::vec4 baseColorFactor{1.0f};
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    float normalScale = 1.0f;
    float alphaCutoff = 0.5f;
    AlphaMode alphaMode = AlphaMode::Opaque;
    bool doubleSided = false;
    // Materials whose name contains "team" (for example "team_paint") are tinted with the
    // owning player's colour, so one model works for every team.
    bool teamColor = false;
    // Indices into ModelData::textures, -1 when absent.
    std::int32_t baseColorTexture = -1;
    std::int32_t metallicRoughnessTexture = -1;  // glTF packing: roughness in G, metallic in B
    std::int32_t normalTexture = -1;
};

struct MeshPart {
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t material = 0;
};

struct NodeInfo {
    std::string name;
    glm::mat4 transform{1.0f};  // model space
};

struct ModelData {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<MeshPart> parts;
    std::vector<MaterialData> materials;  // never empty after a successful load
    std::vector<TextureData> textures;
    std::vector<NodeInfo> nodes;          // every named node, in file order
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};

    std::size_t triangleCount() const { return indices.size() / 3; }
    const NodeInfo* findNode(const std::string& name) const;
};

struct LoadResult {
    std::optional<ModelData> model;
    std::string error;  // set when model is empty
};

// Loads a .glb or .gltf file. External buffers and images are resolved relative to the file.
LoadResult loadGltf(const std::string& path);

// Loads a glTF from memory. `baseDir` is used for external files (may be empty).
LoadResult loadGltfFromMemory(std::span<const std::uint8_t> bytes, const std::string& baseDir = {});

}  // namespace rts::assets
