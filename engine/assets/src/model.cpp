#include "rts/assets/model.hpp"

#include <cgltf.h>
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>

namespace rts::assets {

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string directoryOf(const std::string& path) {
    auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

bool readFile(const std::string& path, std::vector<std::uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto size = static_cast<std::size_t>(f.tellg());
    out.resize(size);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    return static_cast<bool>(f);
}

struct GltfDeleter {
    void operator()(cgltf_data* d) const { cgltf_free(d); }
};
using GltfPtr = std::unique_ptr<cgltf_data, GltfDeleter>;

class Loader {
public:
    Loader(cgltf_data* data, std::string baseDir) : data_(data), baseDir_(std::move(baseDir)) {}

    LoadResult run() {
        LoadResult result;
        imageToTexture_.assign(data_->images_count, -1);

        for (cgltf_size i = 0; i < data_->materials_count; ++i) {
            if (!addMaterial(data_->materials[i])) {
                result.error = error_;
                return result;
            }
        }
        // Primitives without a material use this default (index = materials_count).
        MaterialData fallback;
        fallback.name = "default";
        fallback.metallicFactor = 0.0f;
        fallback.roughnessFactor = 0.8f;
        model_.materials.push_back(fallback);

        const cgltf_scene* scene = data_->scene ? data_->scene : (data_->scenes_count ? &data_->scenes[0] : nullptr);
        if (scene) {
            for (cgltf_size i = 0; i < scene->nodes_count; ++i) visit(scene->nodes[i]);
        } else {
            for (cgltf_size i = 0; i < data_->nodes_count; ++i)
                if (!data_->nodes[i].parent) visit(&data_->nodes[i]);
        }
        if (!error_.empty()) {
            result.error = error_;
            return result;
        }
        if (model_.indices.empty()) {
            result.error = "file has no triangle meshes";
            return result;
        }
        computeBounds();
        result.model = std::move(model_);
        return result;
    }

private:
    std::int32_t textureFor(const cgltf_texture_view& view, bool srgb) {
        if (!view.texture || !view.texture->image) return -1;
        auto imageIndex = static_cast<std::size_t>(cgltf_image_index(data_, view.texture->image));
        if (imageToTexture_[imageIndex] >= 0) return imageToTexture_[imageIndex];

        const cgltf_image& img = *view.texture->image;
        std::vector<std::uint8_t> encoded;
        if (img.buffer_view) {
            const auto* base = static_cast<const std::uint8_t*>(img.buffer_view->buffer->data);
            if (!base) {
                error_ = "image buffer not loaded";
                return -1;
            }
            base += img.buffer_view->offset;
            encoded.assign(base, base + img.buffer_view->size);
        } else if (img.uri && std::strncmp(img.uri, "data:", 5) == 0) {
            const char* comma = std::strstr(img.uri, ";base64,");
            if (!comma) {
                error_ = "unsupported data URI in image";
                return -1;
            }
            const char* b64 = comma + 8;
            std::size_t len = std::strlen(b64);
            std::size_t size = len / 4 * 3;
            if (len >= 1 && b64[len - 1] == '=') --size;
            if (len >= 2 && b64[len - 2] == '=') --size;
            cgltf_options opts{};
            void* out = nullptr;
            if (cgltf_load_buffer_base64(&opts, size, b64, &out) != cgltf_result_success) {
                error_ = "bad base64 image data";
                return -1;
            }
            const auto* p = static_cast<const std::uint8_t*>(out);
            encoded.assign(p, p + size);
            std::free(out);
        } else if (img.uri) {
            std::string uri = img.uri;
            cgltf_decode_uri(uri.data());
            uri.resize(std::strlen(uri.c_str()));
            if (!readFile(baseDir_ + uri, encoded)) {
                error_ = "cannot read image " + baseDir_ + uri;
                return -1;
            }
        } else {
            error_ = "image has no data";
            return -1;
        }

        int w = 0, h = 0, comp = 0;
        stbi_uc* pixels = stbi_load_from_memory(encoded.data(), static_cast<int>(encoded.size()), &w, &h, &comp, 4);
        if (!pixels) {
            error_ = std::string("cannot decode image: ") + stbi_failure_reason();
            return -1;
        }
        TextureData tex;
        tex.width = static_cast<std::uint32_t>(w);
        tex.height = static_cast<std::uint32_t>(h);
        tex.srgb = srgb;
        tex.rgba.assign(pixels, pixels + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        stbi_image_free(pixels);

        auto index = static_cast<std::int32_t>(model_.textures.size());
        model_.textures.push_back(std::move(tex));
        imageToTexture_[imageIndex] = index;
        return index;
    }

    bool addMaterial(const cgltf_material& m) {
        MaterialData mat;
        mat.name = m.name ? m.name : "";
        mat.teamColor = lower(mat.name).find("team") != std::string::npos;
        mat.doubleSided = m.double_sided;
        mat.alphaCutoff = m.alpha_cutoff;
        mat.alphaMode = m.alpha_mode == cgltf_alpha_mode_mask    ? AlphaMode::Mask
                        : m.alpha_mode == cgltf_alpha_mode_blend ? AlphaMode::Blend
                                                                 : AlphaMode::Opaque;
        if (m.has_pbr_metallic_roughness) {
            const auto& pbr = m.pbr_metallic_roughness;
            mat.baseColorFactor = {pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2], pbr.base_color_factor[3]};
            mat.metallicFactor = pbr.metallic_factor;
            mat.roughnessFactor = pbr.roughness_factor;
            mat.baseColorTexture = textureFor(pbr.base_color_texture, true);
            mat.metallicRoughnessTexture = textureFor(pbr.metallic_roughness_texture, false);
        }
        mat.normalTexture = textureFor(m.normal_texture, false);
        if (m.normal_texture.texture) mat.normalScale = m.normal_texture.scale;
        model_.materials.push_back(std::move(mat));
        return error_.empty();
    }

    void visit(const cgltf_node* node) {
        if (!error_.empty()) return;
        glm::mat4 world{1.0f};
        cgltf_node_transform_world(node, &world[0][0]);
        if (node->name && node->name[0]) model_.nodes.push_back({node->name, world});
        if (node->mesh) {
            for (cgltf_size i = 0; i < node->mesh->primitives_count; ++i) addPrimitive(node->mesh->primitives[i], world);
        }
        for (cgltf_size i = 0; i < node->children_count; ++i) visit(node->children[i]);
    }

    void addPrimitive(const cgltf_primitive& prim, const glm::mat4& world) {
        if (prim.type != cgltf_primitive_type_triangles) return;  // lines and points are not drawn
        const cgltf_accessor* pos = nullptr;
        const cgltf_accessor* nrm = nullptr;
        const cgltf_accessor* uv = nullptr;
        const cgltf_accessor* tan = nullptr;
        const cgltf_accessor* col = nullptr;
        for (cgltf_size i = 0; i < prim.attributes_count; ++i) {
            const auto& a = prim.attributes[i];
            if (a.type == cgltf_attribute_type_position) pos = a.data;
            else if (a.type == cgltf_attribute_type_normal) nrm = a.data;
            else if (a.type == cgltf_attribute_type_texcoord && a.index == 0) uv = a.data;
            else if (a.type == cgltf_attribute_type_tangent) tan = a.data;
            else if (a.type == cgltf_attribute_type_color && a.index == 0) col = a.data;
        }
        if (!pos) return;

        const auto base = static_cast<std::uint32_t>(model_.vertices.size());
        const glm::mat3 normalMat = glm::transpose(glm::inverse(glm::mat3(world)));
        const glm::mat3 linear{world};
        for (cgltf_size v = 0; v < pos->count; ++v) {
            Vertex out{};
            out.color = glm::vec4(1.0f);
            float tmp[4] = {0, 0, 0, 1};
            cgltf_accessor_read_float(pos, v, tmp, 3);
            out.position = glm::vec3(world * glm::vec4(tmp[0], tmp[1], tmp[2], 1.0f));
            if (nrm && cgltf_accessor_read_float(nrm, v, tmp, 3)) out.normal = glm::normalize(normalMat * glm::vec3(tmp[0], tmp[1], tmp[2]));
            if (uv && cgltf_accessor_read_float(uv, v, tmp, 2)) out.uv = {tmp[0], tmp[1]};
            if (tan && cgltf_accessor_read_float(tan, v, tmp, 4)) {
                out.tangent = glm::vec4(glm::normalize(linear * glm::vec3(tmp[0], tmp[1], tmp[2])), tmp[3]);
            }
            if (col) {
                float c[4] = {1, 1, 1, 1};
                cgltf_accessor_read_float(col, v, c, cgltf_num_components(col->type));
                out.color = {c[0], c[1], c[2], c[3]};
            }
            model_.vertices.push_back(out);
        }

        const auto first = static_cast<std::uint32_t>(model_.indices.size());
        if (prim.indices) {
            for (cgltf_size i = 0; i < prim.indices->count; ++i)
                model_.indices.push_back(base + static_cast<std::uint32_t>(cgltf_accessor_read_index(prim.indices, i)));
        } else {
            for (cgltf_size i = 0; i < pos->count; ++i) model_.indices.push_back(base + static_cast<std::uint32_t>(i));
        }
        auto count = static_cast<std::uint32_t>(model_.indices.size()) - first;
        count -= count % 3;
        model_.indices.resize(first + count);
        // A mirrored node (negative scale) flips the winding; flip it back so front faces stay front faces.
        if (glm::determinant(linear) < 0.0f) {
            for (std::uint32_t i = first; i + 2 < first + count; i += 3) std::swap(model_.indices[i + 1], model_.indices[i + 2]);
        }

        if (!nrm) computeNormals(base, first, count);
        if (!tan) computeTangents(base, first, count);

        MeshPart part;
        part.firstIndex = first;
        part.indexCount = count;
        part.material = prim.material ? static_cast<std::uint32_t>(cgltf_material_index(data_, prim.material))
                                      : static_cast<std::uint32_t>(data_->materials_count);
        if (count) model_.parts.push_back(part);
    }

    void computeNormals(std::uint32_t base, std::uint32_t first, std::uint32_t count) {
        auto& vs = model_.vertices;
        for (std::size_t v = base; v < vs.size(); ++v) vs[v].normal = glm::vec3(0.0f);
        for (std::uint32_t i = first; i + 2 < first + count; i += 3) {
            auto a = model_.indices[i], b = model_.indices[i + 1], c = model_.indices[i + 2];
            glm::vec3 n = glm::cross(vs[b].position - vs[a].position, vs[c].position - vs[a].position);
            vs[a].normal += n;
            vs[b].normal += n;
            vs[c].normal += n;
        }
        for (std::size_t v = base; v < vs.size(); ++v) {
            float len = glm::length(vs[v].normal);
            vs[v].normal = len > 0.0f ? vs[v].normal / len : glm::vec3(0, 1, 0);
        }
    }

    // Per-vertex tangents from UV derivatives (good enough for hard-surface models; Blender's
    // exporter writes proper MikkTSpace tangents when "Tangents" is ticked).
    void computeTangents(std::uint32_t base, std::uint32_t first, std::uint32_t count) {
        auto& vs = model_.vertices;
        std::vector<glm::vec3> tan(vs.size() - base, glm::vec3(0.0f));
        std::vector<glm::vec3> bit(vs.size() - base, glm::vec3(0.0f));
        for (std::uint32_t i = first; i + 2 < first + count; i += 3) {
            auto a = model_.indices[i], b = model_.indices[i + 1], c = model_.indices[i + 2];
            glm::vec3 e1 = vs[b].position - vs[a].position, e2 = vs[c].position - vs[a].position;
            glm::vec2 d1 = vs[b].uv - vs[a].uv, d2 = vs[c].uv - vs[a].uv;
            float det = d1.x * d2.y - d2.x * d1.y;
            if (std::fabs(det) < 1e-12f) continue;
            float r = 1.0f / det;
            glm::vec3 t = (e1 * d2.y - e2 * d1.y) * r;
            glm::vec3 bt = (e2 * d1.x - e1 * d2.x) * r;
            for (auto idx : {a, b, c}) {
                tan[idx - base] += t;
                bit[idx - base] += bt;
            }
        }
        for (std::size_t v = base; v < vs.size(); ++v) {
            glm::vec3 n = vs[v].normal;
            glm::vec3 t = tan[v - base] - n * glm::dot(n, tan[v - base]);
            if (glm::length(t) < 1e-8f) {
                // No usable UVs: any vector perpendicular to the normal.
                t = std::fabs(n.x) < 0.9f ? glm::cross(n, glm::vec3(1, 0, 0)) : glm::cross(n, glm::vec3(0, 1, 0));
            }
            t = glm::normalize(t);
            float w = glm::dot(glm::cross(n, t), bit[v - base]) < 0.0f ? -1.0f : 1.0f;
            vs[v].tangent = glm::vec4(t, w);
        }
    }

    void computeBounds() {
        glm::vec3 lo{std::numeric_limits<float>::max()}, hi{std::numeric_limits<float>::lowest()};
        for (const auto& v : model_.vertices) {
            lo = glm::min(lo, v.position);
            hi = glm::max(hi, v.position);
        }
        model_.boundsMin = lo;
        model_.boundsMax = hi;
    }

    cgltf_data* data_;
    std::string baseDir_;
    ModelData model_;
    std::vector<std::int32_t> imageToTexture_;
    std::string error_;
};

LoadResult finish(cgltf_data* raw, cgltf_result parsed, const std::string& pathForBuffers, const std::string& baseDir) {
    LoadResult r;
    GltfPtr data(raw);
    if (parsed != cgltf_result_success || !data) {
        r.error = "not a valid glTF file (cgltf error " + std::to_string(static_cast<int>(parsed)) + ")";
        return r;
    }
    cgltf_options options{};
    if (cgltf_load_buffers(&options, data.get(), pathForBuffers.c_str()) != cgltf_result_success) {
        r.error = "cannot load glTF buffers";
        return r;
    }
    if (cgltf_validate(data.get()) != cgltf_result_success) {
        r.error = "glTF file failed validation";
        return r;
    }
    return Loader(data.get(), baseDir).run();
}

}  // namespace

const NodeInfo* ModelData::findNode(const std::string& name) const {
    for (const auto& n : nodes)
        if (n.name == name) return &n;
    return nullptr;
}

LoadResult loadGltf(const std::string& path) {
    std::vector<std::uint8_t> bytes;
    if (!readFile(path, bytes)) return {std::nullopt, "cannot open " + path};
    cgltf_options options{};
    cgltf_data* data = nullptr;
    cgltf_result parsed = cgltf_parse(&options, bytes.data(), bytes.size(), &data);
    LoadResult r = finish(data, parsed, path, directoryOf(path));
    if (!r.model) r.error = path + ": " + r.error;
    return r;
}

LoadResult loadGltfFromMemory(std::span<const std::uint8_t> bytes, const std::string& baseDir) {
    cgltf_options options{};
    cgltf_data* data = nullptr;
    cgltf_result parsed = cgltf_parse(&options, bytes.data(), bytes.size(), &data);
    std::string dir = baseDir;
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
    return finish(data, parsed, dir + "memory.gltf", dir);
}

}  // namespace rts::assets
