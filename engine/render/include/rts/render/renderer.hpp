#pragma once

// Vulkan 1.3 renderer: terrain, water, instanced units and a 2D overlay.
// Uses dynamic rendering and synchronization2, so there are no render pass objects.

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "rts/render/camera.hpp"

namespace rts::platform {
class Window;
}

namespace rts::render {

struct RendererOptions {
    bool vsync = true;
    bool validation = false;     // Vulkan validation layers (needs the Vulkan SDK installed)
    std::string shaderDir;       // folder with the compiled .spv files
};

// Heights on a (width + 1) x (height + 1) vertex grid, in metres.
struct TerrainData {
    std::int32_t width = 0;
    std::int32_t height = 0;
    float cellSize = 4.0f;
    float seaLevel = 0.0f;
    std::vector<float> heights;
};

struct UnitInstance {
    glm::vec4 posYaw;     // xyz = base position, w = yaw in radians (0 = facing +z)
    glm::vec4 scaleSel;   // xyz = box size in metres, w = 1 when selected
    glm::vec4 color;
};

struct OverlayRect {
    glm::vec2 min;        // pixels, top left
    glm::vec2 max;
    glm::vec4 color;      // straight alpha
};

struct FrameParams {
    const RtsCamera* camera = nullptr;
    std::span<const UnitInstance> units;
    std::span<const OverlayRect> overlay;
    float timeSeconds = 0.0f;
};

class Renderer {
public:
    Renderer(platform::Window& window, const RendererOptions& options);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void setTerrain(const TerrainData& terrain);
    // Visibility grid (0 = unexplored, 1 = explored, 2 = visible), one byte per map cell.
    void updateFog(std::span<const std::uint8_t> grid, std::int32_t width, std::int32_t height);

    // Draws and presents one frame. Returns false when nothing was drawn (minimised window).
    bool render(const FrameParams& frame);

    // Saves the next presented frame as a binary PPM image. For tests and bug reports.
    void requestScreenshot(const std::string& path);

    glm::vec2 viewportSize() const;
    std::string deviceName() const;
    void waitIdle();

    static constexpr std::uint32_t kMaxUnits = 16384;
    static constexpr std::uint32_t kMaxOverlayRects = 256;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace rts::render
