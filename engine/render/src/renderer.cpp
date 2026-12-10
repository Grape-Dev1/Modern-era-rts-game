#include "rts/render/renderer.hpp"

#include <volk.h>

#include <vk_mem_alloc.h>
#include <VkBootstrap.h>
#include <SDL3/SDL_vulkan.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

#include "rts/assets/model.hpp"
#include "rts/core/log.hpp"
#include "rts/platform/window.hpp"

namespace rts::render {

namespace {

constexpr std::uint32_t kFramesInFlight = 2;
constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
constexpr std::uint32_t kShadowMapSize = 4096;

// Matches `Frame` in common.glsl (std140).
struct FrameUniform {
    glm::mat4 lightViewProj;
    glm::vec4 shadowParams;  // x = 1 / shadow map size, y = shadows on (1/0), z = light-space radius (m), w = unused
    glm::vec4 shadowCenter;  // xz = centre of the shadowed area
};

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string(what) + " failed (VkResult " + std::to_string(static_cast<int>(r)) + ")");
}

template <typename T>
T unwrap(vkb::Result<T> r, const char* what) {
    if (!r) throw std::runtime_error(std::string(what) + ": " + r.error().message());
    return r.value();
}

struct PushConstants {
    glm::mat4 viewProj;
    glm::vec4 mapSize;
    glm::vec4 sunDir;
    glm::vec4 cameraPos;
};
static_assert(sizeof(PushConstants) <= 128, "push constants must fit the guaranteed minimum");

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    void* mapped = nullptr;
    VkDeviceSize size = 0;
};

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    VkExtent2D extent{};
    std::uint32_t mipLevels = 1;
};

// Matches `Material` in model.frag (std140).
struct MaterialUniform {
    glm::vec4 baseColorFactor;
    glm::vec4 params;  // metallic, roughness, normal scale, alpha cutoff
    glm::uvec4 flags;  // team colour, alpha mask, has normal map
};

struct GpuModel {
    Buffer vbo, ibo, materials;
    std::vector<assets::MeshPart> parts;
    std::vector<Image> textures;
    std::vector<VkDescriptorSet> materialSets;
    VkDescriptorPool pool = VK_NULL_HANDLE;
};

struct TerrainVertex {
    glm::vec3 pos;
    glm::vec3 normal;
    glm::vec3 color;
};

struct OverlayVertex {
    glm::vec2 pos;
    glm::vec4 color;
};

struct Frame {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    Buffer instances;
    Buffer overlay;
    Buffer fogStaging;
    Buffer frameUniform;
    VkDescriptorSet set0 = VK_NULL_HANDLE;  // fog, shadow map, this frame's uniforms
};

void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
                  VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = srcStage;
    b.srcAccessMask = srcAccess;
    b.dstStageMask = dstStage;
    b.dstAccessMask = dstAccess;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspect, 0, 1, 0, 1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

glm::vec3 terrainColor(float h, float slope, float sea) {
    float rel = h - sea;
    glm::vec3 sand{0.62f, 0.57f, 0.43f};
    glm::vec3 grass{0.30f, 0.40f, 0.20f};
    glm::vec3 forest{0.20f, 0.29f, 0.15f};
    glm::vec3 dirt{0.42f, 0.36f, 0.26f};
    glm::vec3 rock{0.47f, 0.45f, 0.42f};
    glm::vec3 mud{0.30f, 0.27f, 0.21f};
    glm::vec3 c;
    if (rel < -0.5f) c = mud;
    else if (rel < 1.5f) c = glm::mix(sand, grass, glm::clamp((rel + 0.5f) / 2.0f, 0.0f, 1.0f));
    else if (rel < 14.0f) c = glm::mix(grass, forest, glm::clamp((rel - 1.5f) / 12.5f, 0.0f, 1.0f));
    else c = glm::mix(forest, dirt, glm::clamp((rel - 14.0f) / 12.0f, 0.0f, 1.0f));
    return glm::mix(c, rock, glm::clamp((slope - 0.35f) / 0.4f, 0.0f, 1.0f));
}

std::vector<std::uint32_t> readSpirv(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) throw std::runtime_error("cannot open shader " + path);
    auto size = static_cast<std::size_t>(f.tellg());
    if (size == 0 || size % 4 != 0) throw std::runtime_error("bad SPIR-V file " + path);
    std::vector<std::uint32_t> words(size / 4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(words.data()), static_cast<std::streamsize>(size));
    return words;
}

}  // namespace

struct Renderer::Impl {
    platform::Window& window;
    RendererOptions options;

    vkb::Instance vkbInstance;
    vkb::Device vkbDevice;
    vkb::Swapchain vkbSwapchain;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::uint32_t queueFamily = 0;
    VmaAllocator allocator = nullptr;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDeviceSize uniformAlign = 256;
    float maxAnisotropy = 1.0f;
    std::string gpuName;

    std::vector<VkImage> swapImages;
    std::vector<VkImageView> swapViews;
    std::vector<VkSemaphore> renderDone;  // one per swapchain image
    VkFormat swapFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D swapExtent{};
    Image depth;       // multisampled when MSAA is on
    Image colorMsaa;   // multisampled colour target, resolved into the swapchain image
    VkSampleCountFlagBits msaa = VK_SAMPLE_COUNT_1_BIT;
    bool swapchainDirty = false;

    // Sun shadows: one 4096^2 depth map that follows the camera.
    Image shadowMap;
    VkSampler shadowSampler = VK_NULL_HANDLE;
    VkPipeline shadowTerrainPipe = VK_NULL_HANDLE, shadowUnitPipe = VK_NULL_HANDLE, shadowModelPipe = VK_NULL_HANDLE;

    std::array<Frame, kFramesInFlight> frames{};
    std::uint32_t frameIndex = 0;

    VkCommandPool uploadPool = VK_NULL_HANDLE;

    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool descPool = VK_NULL_HANDLE;
    VkSampler fogSampler = VK_NULL_HANDLE;
    Image fogImage;
    std::vector<std::uint8_t> fogPixels;
    bool fogDirty = false;

    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline terrainPipe = VK_NULL_HANDLE, waterPipe = VK_NULL_HANDLE, unitPipe = VK_NULL_HANDLE, overlayPipe = VK_NULL_HANDLE;

    // glTF models: set 1 holds one material (three textures + parameters).
    VkDescriptorSetLayout materialLayout = VK_NULL_HANDLE;
    VkPipelineLayout modelPipelineLayout = VK_NULL_HANDLE;
    VkPipeline modelPipe = VK_NULL_HANDLE;
    VkSampler materialSampler = VK_NULL_HANDLE;
    Image whiteTexture, flatNormalTexture;
    std::vector<GpuModel> models;

    Buffer terrainVbo, terrainIbo, waterVbo, cubeVbo, cubeIbo;
    std::uint32_t terrainIndexCount = 0, cubeIndexCount = 0;
    glm::vec2 mapSize{1024.0f, 1024.0f};
    float seaLevel = 0.0f;

    std::string screenshotPath;
    Buffer screenshotBuffer;

    Impl(platform::Window& w, const RendererOptions& o) : window(w), options(o) {
        initDevice();
        initSwapchain();
        initFrames();
        initShadows();
        initFog(64, 64);
        initPipelines();
        initCube();
        initMaterials();
    }

    ~Impl() {
        if (device) vkDeviceWaitIdle(device);
        auto destroyBuffer = [&](Buffer& b) {
            if (b.buffer) vmaDestroyBuffer(allocator, b.buffer, b.alloc);
            b = {};
        };
        destroyBuffer(terrainVbo);
        destroyBuffer(terrainIbo);
        destroyBuffer(waterVbo);
        destroyBuffer(cubeVbo);
        destroyBuffer(cubeIbo);
        destroyBuffer(screenshotBuffer);
        for (auto& m : models) {
            destroyBuffer(m.vbo);
            destroyBuffer(m.ibo);
            destroyBuffer(m.materials);
            for (auto& t : m.textures) destroyImage(t);
            if (m.pool) vkDestroyDescriptorPool(device, m.pool, nullptr);
        }
        models.clear();
        destroyImage(whiteTexture);
        destroyImage(flatNormalTexture);
        if (materialSampler) vkDestroySampler(device, materialSampler, nullptr);
        if (modelPipe) vkDestroyPipeline(device, modelPipe, nullptr);
        if (modelPipelineLayout) vkDestroyPipelineLayout(device, modelPipelineLayout, nullptr);
        if (materialLayout) vkDestroyDescriptorSetLayout(device, materialLayout, nullptr);
        for (auto& f : frames) {
            destroyBuffer(f.instances);
            destroyBuffer(f.overlay);
            destroyBuffer(f.fogStaging);
            destroyBuffer(f.frameUniform);
            if (f.fence) vkDestroyFence(device, f.fence, nullptr);
            if (f.acquired) vkDestroySemaphore(device, f.acquired, nullptr);
            if (f.pool) vkDestroyCommandPool(device, f.pool, nullptr);
        }
        destroyImage(shadowMap);
        if (shadowSampler) vkDestroySampler(device, shadowSampler, nullptr);
        for (VkPipeline p : {terrainPipe, waterPipe, unitPipe, overlayPipe, shadowTerrainPipe, shadowUnitPipe, shadowModelPipe})
            if (p) vkDestroyPipeline(device, p, nullptr);
        if (pipelineLayout) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
        destroyImage(fogImage);
        if (fogSampler) vkDestroySampler(device, fogSampler, nullptr);
        if (descPool) vkDestroyDescriptorPool(device, descPool, nullptr);
        if (setLayout) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
        if (uploadPool) vkDestroyCommandPool(device, uploadPool, nullptr);
        destroySwapchainResources();
        if (vkbSwapchain.swapchain) vkb::destroy_swapchain(vkbSwapchain);
        if (allocator) vmaDestroyAllocator(allocator);
        vkb::destroy_device(vkbDevice);
        if (surface) vkb::destroy_surface(vkbInstance, surface);
        vkb::destroy_instance(vkbInstance);
    }

    // ---------------------------------------------------------------- setup

    void initDevice() {
        check(volkInitialize(), "volkInitialize (is a Vulkan driver installed?)");

        vkb::InstanceBuilder ib(vkGetInstanceProcAddr);
        ib.set_app_name("Modern Era RTS").set_engine_name("rts").require_api_version(1, 3, 0).set_headless(true);
        for (const char* ext : platform::Window::requiredVulkanExtensions()) ib.enable_extension(ext);
        if (options.validation) ib.request_validation_layers(true).use_default_debug_messenger();
        vkbInstance = unwrap(ib.build(), "create Vulkan instance");
        volkLoadInstance(vkbInstance.instance);

        if (!SDL_Vulkan_CreateSurface(window.handle(), vkbInstance.instance, nullptr, &surface))
            throw std::runtime_error(std::string("SDL_Vulkan_CreateSurface: ") + SDL_GetError());

        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        f13.dynamicRendering = VK_TRUE;
        f13.synchronization2 = VK_TRUE;
        vkb::PhysicalDeviceSelector selector(vkbInstance);
        auto phys = unwrap(selector.set_surface(surface).set_minimum_version(1, 3).set_required_features_13(f13).select(),
                           "find a Vulkan 1.3 GPU");
        gpuName = phys.name;
        // Anisotropic filtering keeps ground-level textures sharp at the RTS camera's grazing angles.
        VkPhysicalDeviceFeatures optional{};
        optional.samplerAnisotropy = VK_TRUE;
        if (phys.enable_features_if_present(optional)) maxAnisotropy = std::min(8.0f, phys.properties.limits.maxSamplerAnisotropy);
        uniformAlign = std::max<VkDeviceSize>(phys.properties.limits.minUniformBufferOffsetAlignment, 16);
        physicalDevice = phys.physical_device;
        // 4x MSAA smooths unit and terrain edges; fall back to none if the GPU can't do it.
        VkSampleCountFlags counts = phys.properties.limits.framebufferColorSampleCounts & phys.properties.limits.framebufferDepthSampleCounts;
        msaa = (counts & VK_SAMPLE_COUNT_4_BIT) ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;

        vkbDevice = unwrap(vkb::DeviceBuilder(phys).build(), "create Vulkan device");
        device = vkbDevice.device;
        volkLoadDevice(device);
        queue = unwrap(vkbDevice.get_queue(vkb::QueueType::graphics), "get graphics queue");
        queueFamily = unwrap(vkbDevice.get_queue_index(vkb::QueueType::graphics), "get graphics queue index");
        std::uint32_t presentFamily = unwrap(vkbDevice.get_queue_index(vkb::QueueType::present), "get present queue index");
        if (presentFamily != queueFamily) throw std::runtime_error("GPU needs a separate present queue, which is not supported yet");

        VmaVulkanFunctions fns{};
        fns.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
        fns.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
        VmaAllocatorCreateInfo ai{};
        ai.physicalDevice = phys.physical_device;
        ai.device = device;
        ai.instance = vkbInstance.instance;
        ai.vulkanApiVersion = VK_API_VERSION_1_3;
        ai.pVulkanFunctions = &fns;
        check(vmaCreateAllocator(&ai, &allocator), "vmaCreateAllocator");

        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pi.queueFamilyIndex = queueFamily;
        check(vkCreateCommandPool(device, &pi, nullptr, &uploadPool), "vkCreateCommandPool");

        RTS_INFO("Vulkan device: {}", gpuName);
    }

    void initSwapchain() {
        int w = 0, h = 0;
        window.pixelSize(w, h);
        vkb::SwapchainBuilder sb(vkbDevice, surface);
        sb.set_desired_format({VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
            .add_fallback_format({VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
            .set_desired_present_mode(options.vsync ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_MAILBOX_KHR)
            .add_fallback_present_mode(VK_PRESENT_MODE_FIFO_KHR)
            .set_desired_extent(static_cast<std::uint32_t>(std::max(w, 1)), static_cast<std::uint32_t>(std::max(h, 1)))
            .set_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
            .set_old_swapchain(vkbSwapchain);
        vkb::Swapchain next = unwrap(sb.build(), "create swapchain");
        destroySwapchainResources();
        if (vkbSwapchain.swapchain) vkb::destroy_swapchain(vkbSwapchain);
        vkbSwapchain = next;
        swapFormat = vkbSwapchain.image_format;
        swapExtent = vkbSwapchain.extent;
        swapImages = unwrap(vkbSwapchain.get_images(), "get swapchain images");
        swapViews = unwrap(vkbSwapchain.get_image_views(), "get swapchain views");

        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        renderDone.resize(swapImages.size());
        for (auto& s : renderDone) check(vkCreateSemaphore(device, &si, nullptr, &s), "vkCreateSemaphore");

        depth = createImage(swapExtent, kDepthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, msaa);
        if (msaa != VK_SAMPLE_COUNT_1_BIT)
            colorMsaa = createImage(swapExtent, swapFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                                    VK_IMAGE_ASPECT_COLOR_BIT, msaa);
        swapchainDirty = false;
    }

    void destroySwapchainResources() {
        for (VkImageView v : swapViews) vkDestroyImageView(device, v, nullptr);
        swapViews.clear();
        swapImages.clear();
        for (VkSemaphore s : renderDone) vkDestroySemaphore(device, s, nullptr);
        renderDone.clear();
        destroyImage(depth);
        destroyImage(colorMsaa);
    }

    void recreateSwapchain() {
        int w = 0, h = 0;
        window.pixelSize(w, h);
        if (w <= 0 || h <= 0) return;
        vkDeviceWaitIdle(device);
        initSwapchain();
    }

    void initFrames() {
        for (auto& f : frames) {
            VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            pi.queueFamilyIndex = queueFamily;
            check(vkCreateCommandPool(device, &pi, nullptr, &f.pool), "vkCreateCommandPool");
            VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            ai.commandPool = f.pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = 1;
            check(vkAllocateCommandBuffers(device, &ai, &f.cmd), "vkAllocateCommandBuffers");
            VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            check(vkCreateFence(device, &fi, nullptr, &f.fence), "vkCreateFence");
            VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            check(vkCreateSemaphore(device, &si, nullptr, &f.acquired), "vkCreateSemaphore");
            f.instances = createHostBuffer(sizeof(UnitInstance) * kMaxUnits, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
            f.overlay = createHostBuffer(sizeof(OverlayVertex) * 6 * kMaxOverlayRects, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        }
    }

    // ---------------------------------------------------------------- resources

    Buffer createHostBuffer(VkDeviceSize size, VkBufferUsageFlags usage) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = size;
        bi.usage = usage;
        VmaAllocationCreateInfo ai{};
        ai.usage = VMA_MEMORY_USAGE_AUTO;
        ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        Buffer b;
        VmaAllocationInfo info{};
        check(vmaCreateBuffer(allocator, &bi, &ai, &b.buffer, &b.alloc, &info), "vmaCreateBuffer");
        b.mapped = info.pMappedData;
        b.size = size;
        return b;
    }

    Buffer createDeviceBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage) {
        Buffer staging = createHostBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        std::memcpy(staging.mapped, data, size);
        vmaFlushAllocation(allocator, staging.alloc, 0, size);

        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = size;
        bi.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo ai{};
        ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        Buffer b;
        check(vmaCreateBuffer(allocator, &bi, &ai, &b.buffer, &b.alloc, nullptr), "vmaCreateBuffer");
        b.size = size;
        immediateSubmit([&](VkCommandBuffer cmd) {
            VkBufferCopy region{0, 0, size};
            vkCmdCopyBuffer(cmd, staging.buffer, b.buffer, 1, &region);
        });
        vmaDestroyBuffer(allocator, staging.buffer, staging.alloc);
        return b;
    }

    Image createImage(VkExtent2D extent, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect,
                      VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT) {
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType = VK_IMAGE_TYPE_2D;
        ii.format = format;
        ii.extent = {extent.width, extent.height, 1};
        ii.mipLevels = 1;
        ii.arrayLayers = 1;
        ii.samples = samples;
        ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = usage;
        VmaAllocationCreateInfo ai{};
        ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        Image img;
        img.extent = extent;
        check(vmaCreateImage(allocator, &ii, &ai, &img.image, &img.alloc, nullptr), "vmaCreateImage");
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = format;
        vi.subresourceRange = {aspect, 0, 1, 0, 1};
        check(vkCreateImageView(device, &vi, nullptr, &img.view), "vkCreateImageView");
        return img;
    }

    void destroyImage(Image& img) {
        if (img.view) vkDestroyImageView(device, img.view, nullptr);
        if (img.image) vmaDestroyImage(allocator, img.image, img.alloc);
        img = {};
    }

    template <typename F>
    void immediateSubmit(F&& record) {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = uploadPool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkCommandBuffer cmd;
        check(vkAllocateCommandBuffers(device, &ai, &cmd), "vkAllocateCommandBuffers");
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
        record(cmd);
        vkEndCommandBuffer(cmd);
        VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        cbi.commandBuffer = cmd;
        VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        si.commandBufferInfoCount = 1;
        si.pCommandBufferInfos = &cbi;
        check(vkQueueSubmit2(queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit2");
        vkQueueWaitIdle(queue);
        vkFreeCommandBuffers(device, uploadPool, 1, &cmd);
    }

    // ---------------------------------------------------------------- shadows

    void initShadows() {
        shadowMap = createImage({kShadowMapSize, kShadowMapSize}, kDepthFormat,
                                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = VK_FILTER_LINEAR;  // with compareEnable, linear gives free 2x2 percentage-closer filtering
        si.minFilter = VK_FILTER_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;  // outside the map = lit
        si.compareEnable = VK_TRUE;
        si.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        check(vkCreateSampler(device, &si, nullptr, &shadowSampler), "vkCreateSampler");
        // Leave it in the read layout so the first frame's barrier is the same as every other frame's.
        immediateSubmit([&](VkCommandBuffer cmd) {
            imageBarrier(cmd, shadowMap.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        });
    }

    // Orthographic sun view that covers the ground around what the camera is looking at.
    // The covered radius grows with camera height, so detail is sharpest when zoomed in.
    FrameUniform shadowSetup(const RtsCamera* camera, glm::vec3 sunDir) const {
        FrameUniform u{};
        glm::vec3 centre = camera ? camera->target() : glm::vec3(mapSize.x * 0.5f, 0.0f, mapSize.y * 0.5f);
        float height = camera ? camera->height : 400.0f;
        float radius = std::clamp(height * 2.4f, 90.0f, 1400.0f);
        // Snap the centre to whole shadow-map texels so shadows don't crawl while the camera pans.
        float texel = 2.0f * radius / static_cast<float>(kShadowMapSize);
        // The depth range must cover the whole shadowed square even with a low sun, or ground past the
        // far plane reads as shadowed (large maps showed dark wedges).
        const float eyeDist = 2.0f * radius + 1000.0f;
        glm::vec3 eye = centre + sunDir * eyeDist;
        glm::mat4 view = glm::lookAt(eye, centre, glm::vec3(0, 1, 0));
        glm::vec4 c = view * glm::vec4(centre, 1.0f);
        glm::vec2 snapped = glm::floor(glm::vec2(c) / texel) * texel;
        view = glm::translate(glm::mat4(1.0f), glm::vec3(glm::vec2(c) - snapped, 0.0f)) * view;
        glm::mat4 proj = glm::orthoRH_ZO(-radius, radius, -radius, radius, 100.0f, 2.0f * eyeDist);
        u.lightViewProj = proj * view;
        u.shadowParams = {1.0f / static_cast<float>(kShadowMapSize), 1.0f, radius, 0.0f};
        u.shadowCenter = {centre.x, centre.y, centre.z, 0.0f};
        return u;
    }

    // ---------------------------------------------------------------- fog

    void initFog(std::int32_t w, std::int32_t h) {
        if (!setLayout) {
            // Set 0, shared by every 3D pipeline: 0 = fog, 1 = sun shadow map, 2 = per-frame uniforms.
            VkDescriptorSetLayoutBinding b[3]{};
            b[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
            b[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
            b[2] = {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            li.bindingCount = 3;
            li.pBindings = b;
            check(vkCreateDescriptorSetLayout(device, &li, nullptr, &setLayout), "vkCreateDescriptorSetLayout");

            VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kFramesInFlight},
                                          {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kFramesInFlight}};
            VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            pi.maxSets = kFramesInFlight;
            pi.poolSizeCount = 2;
            pi.pPoolSizes = ps;
            check(vkCreateDescriptorPool(device, &pi, nullptr, &descPool), "vkCreateDescriptorPool");
            for (auto& f : frames) {
                VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                ai.descriptorPool = descPool;
                ai.descriptorSetCount = 1;
                ai.pSetLayouts = &setLayout;
                check(vkAllocateDescriptorSets(device, &ai, &f.set0), "vkAllocateDescriptorSets");
                f.frameUniform = createHostBuffer(sizeof(FrameUniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
                VkDescriptorImageInfo si{shadowSampler, shadowMap.view, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL};
                VkDescriptorBufferInfo ub{f.frameUniform.buffer, 0, sizeof(FrameUniform)};
                VkWriteDescriptorSet wr[2]{};
                wr[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                wr[0].dstSet = f.set0;
                wr[0].dstBinding = 1;
                wr[0].descriptorCount = 1;
                wr[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                wr[0].pImageInfo = &si;
                wr[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                wr[1].dstSet = f.set0;
                wr[1].dstBinding = 2;
                wr[1].descriptorCount = 1;
                wr[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                wr[1].pBufferInfo = &ub;
                vkUpdateDescriptorSets(device, 2, wr, 0, nullptr);
            }

            VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            si.magFilter = VK_FILTER_LINEAR;
            si.minFilter = VK_FILTER_LINEAR;
            si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            check(vkCreateSampler(device, &si, nullptr, &fogSampler), "vkCreateSampler");
        }

        vkDeviceWaitIdle(device);
        destroyImage(fogImage);
        for (auto& f : frames) {
            if (f.fogStaging.buffer) vmaDestroyBuffer(allocator, f.fogStaging.buffer, f.fogStaging.alloc);
            f.fogStaging = createHostBuffer(static_cast<VkDeviceSize>(w * h), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        }
        fogImage = createImage({static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)}, VK_FORMAT_R8_UNORM,
                               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        fogPixels.assign(static_cast<std::size_t>(w * h), 255);

        // Start fully visible until the game sends real fog.
        std::memcpy(frames[0].fogStaging.mapped, fogPixels.data(), fogPixels.size());
        vmaFlushAllocation(allocator, frames[0].fogStaging.alloc, 0, fogPixels.size());
        immediateSubmit([&](VkCommandBuffer cmd) { recordFogUpload(cmd, frames[0].fogStaging, VK_IMAGE_LAYOUT_UNDEFINED); });

        VkDescriptorImageInfo ii{fogSampler, fogImage.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        for (auto& f : frames) {
            VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            wr.dstSet = f.set0;
            wr.dstBinding = 0;
            wr.descriptorCount = 1;
            wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            wr.pImageInfo = &ii;
            vkUpdateDescriptorSets(device, 1, &wr, 0, nullptr);
        }
        fogDirty = false;
    }

    void recordFogUpload(VkCommandBuffer cmd, const Buffer& staging, VkImageLayout from) {
        imageBarrier(cmd, fogImage.image, VK_IMAGE_ASPECT_COLOR_BIT, from, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                     VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {fogImage.extent.width, fogImage.extent.height, 1};
        vkCmdCopyBufferToImage(cmd, staging.buffer, fogImage.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        imageBarrier(cmd, fogImage.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    void updateFog(std::span<const std::uint8_t> grid, std::int32_t w, std::int32_t h) {
        if (static_cast<std::uint32_t>(w) != fogImage.extent.width || static_cast<std::uint32_t>(h) != fogImage.extent.height) initFog(w, h);
        if (grid.size() < static_cast<std::size_t>(w * h)) return;
        // Map states to brightness, then a 3x3 box blur so fog edges are soft instead of blocky.
        const std::uint8_t levels[3] = {40, 120, 255};  // unexplored, explored, visible
        for (std::int32_t y = 0; y < h; ++y) {
            for (std::int32_t x = 0; x < w; ++x) {
                int sum = 0, n = 0;
                for (std::int32_t dy = -1; dy <= 1; ++dy) {
                    for (std::int32_t dx = -1; dx <= 1; ++dx) {
                        std::int32_t sx = x + dx, sy = y + dy;
                        if (sx < 0 || sy < 0 || sx >= w || sy >= h) continue;
                        sum += levels[std::min<std::uint8_t>(grid[static_cast<std::size_t>(sy * w + sx)], 2)];
                        ++n;
                    }
                }
                fogPixels[static_cast<std::size_t>(y * w + x)] = static_cast<std::uint8_t>(sum / n);
            }
        }
        fogDirty = true;
    }

    // ---------------------------------------------------------------- pipelines

    VkShaderModule loadShader(const std::string& name) {
        auto words = readSpirv(options.shaderDir + "/" + name + ".spv");
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = words.size() * 4;
        ci.pCode = words.data();
        VkShaderModule m;
        check(vkCreateShaderModule(device, &ci, nullptr, &m), "vkCreateShaderModule");
        return m;
    }

    struct PipelineDesc {
        const char* vert;
        const char* frag;
        std::vector<VkVertexInputBindingDescription> bindings;
        std::vector<VkVertexInputAttributeDescription> attributes;
        bool depthTest = true;
        bool depthWrite = true;
        bool blend = false;
        VkPipelineLayout layout = VK_NULL_HANDLE;  // default: the shared layout (set 0 = fog)
        bool shadow = false;                       // depth-only sun shadow pass: no fragment shader, depth bias
    };

    VkPipeline createPipeline(const PipelineDesc& d) {
        VkShaderModule vs = loadShader(d.vert);
        VkShaderModule fs = d.shadow ? VK_NULL_HANDLE : loadShader(d.frag);
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr};

        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = static_cast<std::uint32_t>(d.bindings.size());
        vi.pVertexBindingDescriptions = d.bindings.data();
        vi.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(d.attributes.size());
        vi.pVertexAttributeDescriptions = d.attributes.data();

        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount = 1;
        vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;
        if (d.shadow) {
            // Push depth away from the light a little so lit surfaces don't shadow themselves ("acne").
            rs.depthBiasEnable = VK_TRUE;
            rs.depthBiasConstantFactor = 1.5f;
            rs.depthBiasSlopeFactor = 2.0f;
        }
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = d.shadow ? VK_SAMPLE_COUNT_1_BIT : msaa;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = d.depthTest;
        ds.depthWriteEnable = d.depthWrite;
        ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineColorBlendAttachmentState cb{};
        cb.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        if (d.blend) {
            cb.blendEnable = VK_TRUE;
            cb.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            cb.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            cb.colorBlendOp = VK_BLEND_OP_ADD;
            cb.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            cb.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            cb.alphaBlendOp = VK_BLEND_OP_ADD;
        }
        VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cbs.attachmentCount = 1;
        cbs.pAttachments = &cb;
        VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dsi{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dsi.dynamicStateCount = 2;
        dsi.pDynamicStates = dyn;

        VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        ri.colorAttachmentCount = d.shadow ? 0 : 1;
        ri.pColorAttachmentFormats = d.shadow ? nullptr : &swapFormat;
        ri.depthAttachmentFormat = kDepthFormat;
        if (d.shadow) cbs.attachmentCount = 0;

        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.pNext = &ri;
        pi.stageCount = d.shadow ? 1 : 2;
        pi.pStages = stages;
        pi.pVertexInputState = &vi;
        pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vp;
        pi.pRasterizationState = &rs;
        pi.pMultisampleState = &ms;
        pi.pDepthStencilState = &ds;
        pi.pColorBlendState = &cbs;
        pi.pDynamicState = &dsi;
        pi.layout = d.layout ? d.layout : pipelineLayout;
        VkPipeline p;
        check(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &p), "vkCreateGraphicsPipelines");
        vkDestroyShaderModule(device, vs, nullptr);
        if (fs) vkDestroyShaderModule(device, fs, nullptr);
        return p;
    }

    void initPipelines() {
        VkPushConstantRange pr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants)};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = 1;
        li.pSetLayouts = &setLayout;
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &pr;
        check(vkCreatePipelineLayout(device, &li, nullptr, &pipelineLayout), "vkCreatePipelineLayout");

        constexpr auto vec3 = VK_FORMAT_R32G32B32_SFLOAT;
        constexpr auto vec4 = VK_FORMAT_R32G32B32A32_SFLOAT;
        constexpr auto vec2 = VK_FORMAT_R32G32_SFLOAT;
        constexpr auto perVertex = VK_VERTEX_INPUT_RATE_VERTEX;
        constexpr auto perInstance = VK_VERTEX_INPUT_RATE_INSTANCE;

        terrainPipe = createPipeline({"terrain.vert", "terrain.frag",
                                      {{0, sizeof(TerrainVertex), perVertex}},
                                      {{0, 0, vec3, 0}, {1, 0, vec3, 12}, {2, 0, vec3, 24}}});
        waterPipe = createPipeline({"water.vert", "water.frag", {{0, sizeof(glm::vec3), perVertex}}, {{0, 0, vec3, 0}}, true, false, true});
        unitPipe = createPipeline({"unit.vert", "unit.frag",
                                   {{0, sizeof(float) * 6, perVertex}, {1, sizeof(UnitInstance), perInstance}},
                                   {{0, 0, vec3, 0}, {1, 0, vec3, 12}, {2, 1, vec4, 0}, {3, 1, vec4, 16}, {4, 1, vec4, 32}}});
        overlayPipe = createPipeline({"overlay.vert", "overlay.frag",
                                      {{0, sizeof(OverlayVertex), perVertex}},
                                      {{0, 0, vec2, 0}, {1, 0, vec4, 8}}, false, false, true});

        VkDescriptorSetLayoutBinding mb[4]{};
        for (std::uint32_t i = 0; i < 3; ++i) mb[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        mb[3] = {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo mli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        mli.bindingCount = 4;
        mli.pBindings = mb;
        check(vkCreateDescriptorSetLayout(device, &mli, nullptr, &materialLayout), "vkCreateDescriptorSetLayout");
        VkDescriptorSetLayout sets[2] = {setLayout, materialLayout};
        VkPipelineLayoutCreateInfo mpl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        mpl.setLayoutCount = 2;
        mpl.pSetLayouts = sets;
        mpl.pushConstantRangeCount = 1;
        mpl.pPushConstantRanges = &pr;
        check(vkCreatePipelineLayout(device, &mpl, nullptr, &modelPipelineLayout), "vkCreatePipelineLayout");

        static_assert(sizeof(assets::Vertex) == 64);
        PipelineDesc md{"model.vert", "model.frag",
                        {{0, sizeof(assets::Vertex), perVertex}, {1, sizeof(UnitInstance), perInstance}},
                        {{0, 0, vec3, 0}, {1, 0, vec3, 12}, {2, 0, vec2, 24}, {3, 0, vec4, 32}, {7, 0, vec4, 48},
                         {4, 1, vec4, 0}, {5, 1, vec4, 16}, {6, 1, vec4, 32}}};
        md.layout = modelPipelineLayout;
        modelPipe = createPipeline(md);

        // Depth-only versions of the terrain, box and model pipelines for the sun's shadow map.
        PipelineDesc st{"terrain.vert", nullptr, {{0, sizeof(TerrainVertex), perVertex}}, {{0, 0, vec3, 0}, {1, 0, vec3, 12}, {2, 0, vec3, 24}}};
        st.shadow = true;
        shadowTerrainPipe = createPipeline(st);
        PipelineDesc su{"unit.vert", nullptr,
                        {{0, sizeof(float) * 6, perVertex}, {1, sizeof(UnitInstance), perInstance}},
                        {{0, 0, vec3, 0}, {1, 0, vec3, 12}, {2, 1, vec4, 0}, {3, 1, vec4, 16}, {4, 1, vec4, 32}}};
        su.shadow = true;
        shadowUnitPipe = createPipeline(su);
        PipelineDesc sm = md;
        sm.frag = nullptr;
        sm.shadow = true;
        shadowModelPipe = createPipeline(sm);
    }

    // ---------------------------------------------------------------- models

    void initMaterials() {
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = VK_FILTER_LINEAR;
        si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        si.maxLod = VK_LOD_CLAMP_NONE;
        si.anisotropyEnable = maxAnisotropy > 1.0f ? VK_TRUE : VK_FALSE;
        si.maxAnisotropy = maxAnisotropy;
        check(vkCreateSampler(device, &si, nullptr, &materialSampler), "vkCreateSampler");

        assets::TextureData white{1, 1, true, {255, 255, 255, 255}};
        assets::TextureData flat{1, 1, false, {128, 128, 255, 255}};
        whiteTexture = createTexture(white);
        flatNormalTexture = createTexture(flat);
    }

    // Uploads RGBA8 pixels and builds the full mip chain on the GPU, so distant units do not shimmer.
    Image createTexture(const assets::TextureData& tex) {
        VkFormat format = tex.srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &fp);
        bool canBlit = (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) &&
                       (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) &&
                       (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT);
        std::uint32_t mips = 1;
        if (canBlit) {
            for (std::uint32_t s = std::max(tex.width, tex.height); s > 1; s /= 2) ++mips;
        }

        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType = VK_IMAGE_TYPE_2D;
        ii.format = format;
        ii.extent = {tex.width, tex.height, 1};
        ii.mipLevels = mips;
        ii.arrayLayers = 1;
        ii.samples = VK_SAMPLE_COUNT_1_BIT;
        ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo ai{};
        ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        Image img;
        img.extent = {tex.width, tex.height};
        img.mipLevels = mips;
        check(vmaCreateImage(allocator, &ii, &ai, &img.image, &img.alloc, nullptr), "vmaCreateImage");
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1};
        check(vkCreateImageView(device, &vi, nullptr, &img.view), "vkCreateImageView");

        Buffer staging = createHostBuffer(tex.rgba.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        std::memcpy(staging.mapped, tex.rgba.data(), tex.rgba.size());
        vmaFlushAllocation(allocator, staging.alloc, 0, VK_WHOLE_SIZE);

        immediateSubmit([&](VkCommandBuffer cmd) {
            auto barrier = [&](std::uint32_t mip, std::uint32_t count, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 srcStage,
                               VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
                VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
                b.srcStageMask = srcStage;
                b.srcAccessMask = srcAccess;
                b.dstStageMask = dstStage;
                b.dstAccessMask = dstAccess;
                b.oldLayout = from;
                b.newLayout = to;
                b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = img.image;
                b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, count, 0, 1};
                VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                dep.imageMemoryBarrierCount = 1;
                dep.pImageMemoryBarriers = &b;
                vkCmdPipelineBarrier2(cmd, &dep);
            };
            barrier(0, mips, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {tex.width, tex.height, 1};
            vkCmdCopyBufferToImage(cmd, staging.buffer, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

            auto w = static_cast<std::int32_t>(tex.width), h = static_cast<std::int32_t>(tex.height);
            for (std::uint32_t m = 1; m < mips; ++m) {
                barrier(m - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                        VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
                VkImageBlit blit{};
                blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 1};
                blit.srcOffsets[1] = {w, h, 1};
                w = std::max(w / 2, 1);
                h = std::max(h / 2, 1);
                blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
                blit.dstOffsets[1] = {w, h, 1};
                vkCmdBlitImage(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                               VK_FILTER_LINEAR);
                barrier(m - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                        VK_ACCESS_2_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            }
            barrier(mips - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        });
        vmaDestroyBuffer(allocator, staging.buffer, staging.alloc);
        return img;
    }

    ModelId addModel(const assets::ModelData& data) {
        if (data.vertices.empty() || data.indices.empty()) throw std::runtime_error("addModel: model has no geometry");
        GpuModel m;
        m.vbo = createDeviceBuffer(data.vertices.data(), data.vertices.size() * sizeof(assets::Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        m.ibo = createDeviceBuffer(data.indices.data(), data.indices.size() * sizeof(std::uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        m.parts = data.parts;
        for (const auto& t : data.textures) m.textures.push_back(createTexture(t));

        const auto materialCount = static_cast<std::uint32_t>(data.materials.size());
        const VkDeviceSize stride = (sizeof(MaterialUniform) + uniformAlign - 1) / uniformAlign * uniformAlign;
        m.materials = createHostBuffer(stride * materialCount, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);

        VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 * materialCount},
                                         {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, materialCount}};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = materialCount;
        pi.poolSizeCount = 2;
        pi.pPoolSizes = sizes;
        check(vkCreateDescriptorPool(device, &pi, nullptr, &m.pool), "vkCreateDescriptorPool");
        std::vector<VkDescriptorSetLayout> layouts(materialCount, materialLayout);
        m.materialSets.resize(materialCount);
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = m.pool;
        ai.descriptorSetCount = materialCount;
        ai.pSetLayouts = layouts.data();
        check(vkAllocateDescriptorSets(device, &ai, m.materialSets.data()), "vkAllocateDescriptorSets");

        auto view = [&](std::int32_t index, const Image& fallback) {
            return index >= 0 && static_cast<std::size_t>(index) < m.textures.size() ? m.textures[static_cast<std::size_t>(index)].view : fallback.view;
        };
        for (std::uint32_t i = 0; i < materialCount; ++i) {
            const assets::MaterialData& md = data.materials[i];
            MaterialUniform u{};
            u.baseColorFactor = md.baseColorFactor;
            u.params = {md.metallicFactor, md.roughnessFactor, md.normalScale, md.alphaCutoff};
            u.flags = {md.teamColor ? 1u : 0u, md.alphaMode == assets::AlphaMode::Mask ? 1u : 0u, md.normalTexture >= 0 ? 1u : 0u, 0u};
            std::memcpy(static_cast<std::uint8_t*>(m.materials.mapped) + stride * i, &u, sizeof(u));

            VkDescriptorImageInfo images[3] = {
                {materialSampler, view(md.baseColorTexture, whiteTexture), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                {materialSampler, view(md.metallicRoughnessTexture, whiteTexture), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                {materialSampler, view(md.normalTexture, flatNormalTexture), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            };
            VkDescriptorBufferInfo ubo{m.materials.buffer, stride * i, sizeof(MaterialUniform)};
            VkWriteDescriptorSet writes[2]{};
            writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[0].dstSet = m.materialSets[i];
            writes[0].dstBinding = 0;
            writes[0].descriptorCount = 3;
            writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[0].pImageInfo = images;
            writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[1].dstSet = m.materialSets[i];
            writes[1].dstBinding = 3;
            writes[1].descriptorCount = 1;
            writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            writes[1].pBufferInfo = &ubo;
            vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
        }
        vmaFlushAllocation(allocator, m.materials.alloc, 0, VK_WHOLE_SIZE);

        models.push_back(std::move(m));
        RTS_INFO("model uploaded: {} triangles, {} materials, {} textures", data.triangleCount(), materialCount, data.textures.size());
        return static_cast<ModelId>(models.size() - 1);
    }

    void initCube() {
        // Unit box with its base on y = 0, x and z in [-0.5, 0.5]; per-face normals.
        struct V { float p[3]; float n[3]; };
        std::vector<V> v;
        std::vector<std::uint16_t> idx;
        auto face = [&](glm::vec3 n, glm::vec3 u, glm::vec3 w) {
            auto base = static_cast<std::uint16_t>(v.size());
            glm::vec3 c = n * 0.5f + glm::vec3(0, 0.5f, 0);
            for (glm::vec2 s : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)}) {
                glm::vec3 p = c + u * (s.x * 0.5f) + w * (s.y * 0.5f);
                v.push_back({{p.x, p.y, p.z}, {n.x, n.y, n.z}});
            }
            for (int i : {0, 1, 2, 0, 2, 3}) idx.push_back(static_cast<std::uint16_t>(base + i));
        };
        face({1, 0, 0}, {0, 0, 1}, {0, 1, 0});
        face({-1, 0, 0}, {0, 0, 1}, {0, 1, 0});
        face({0, 1, 0}, {1, 0, 0}, {0, 0, 1});
        face({0, -1, 0}, {1, 0, 0}, {0, 0, 1});
        face({0, 0, 1}, {1, 0, 0}, {0, 1, 0});
        face({0, 0, -1}, {1, 0, 0}, {0, 1, 0});
        cubeVbo = createDeviceBuffer(v.data(), v.size() * sizeof(V), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        cubeIbo = createDeviceBuffer(idx.data(), idx.size() * sizeof(std::uint16_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        cubeIndexCount = static_cast<std::uint32_t>(idx.size());
    }

    // ---------------------------------------------------------------- terrain

    void setTerrain(const TerrainData& t) {
        vkDeviceWaitIdle(device);
        for (Buffer* b : {&terrainVbo, &terrainIbo, &waterVbo})
            if (b->buffer) {
                vmaDestroyBuffer(allocator, b->buffer, b->alloc);
                *b = {};
            }

        const std::int32_t vw = t.width + 1, vh = t.height + 1;
        auto H = [&](std::int32_t x, std::int32_t y) {
            x = std::clamp(x, 0, t.width);
            y = std::clamp(y, 0, t.height);
            return t.heights[static_cast<std::size_t>(y * vw + x)];
        };
        std::vector<TerrainVertex> verts;
        verts.reserve(static_cast<std::size_t>(vw * vh));
        for (std::int32_t y = 0; y < vh; ++y) {
            for (std::int32_t x = 0; x < vw; ++x) {
                float h = H(x, y);
                float dx = (H(x + 1, y) - H(x - 1, y)) / (2.0f * t.cellSize);
                float dz = (H(x, y + 1) - H(x, y - 1)) / (2.0f * t.cellSize);
                glm::vec3 n = glm::normalize(glm::vec3(-dx, 1.0f, -dz));
                float slope = std::sqrt(dx * dx + dz * dz);
                verts.push_back({{static_cast<float>(x) * t.cellSize, h, static_cast<float>(y) * t.cellSize}, n, terrainColor(t.seaLevel + (h - t.seaLevel) * t.colourHeightScale, slope, t.seaLevel)});
            }
        }
        std::vector<std::uint32_t> idx;
        idx.reserve(static_cast<std::size_t>(t.width * t.height * 6));
        for (std::int32_t y = 0; y < t.height; ++y) {
            for (std::int32_t x = 0; x < t.width; ++x) {
                auto i0 = static_cast<std::uint32_t>(y * vw + x);
                auto i1 = i0 + 1;
                auto i2 = i0 + static_cast<std::uint32_t>(vw);
                auto i3 = i2 + 1;
                for (std::uint32_t i : {i0, i2, i1, i1, i2, i3}) idx.push_back(i);
            }
        }
        terrainVbo = createDeviceBuffer(verts.data(), verts.size() * sizeof(TerrainVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        terrainIbo = createDeviceBuffer(idx.data(), idx.size() * sizeof(std::uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        terrainIndexCount = static_cast<std::uint32_t>(idx.size());

        mapSize = {static_cast<float>(t.width) * t.cellSize, static_cast<float>(t.height) * t.cellSize};
        seaLevel = t.seaLevel;
        // Water plane slightly larger than the map so the edge is not visible from the side.
        float m = 200.0f;
        glm::vec3 water[6] = {{-m, seaLevel, -m}, {mapSize.x + m, seaLevel, -m}, {mapSize.x + m, seaLevel, mapSize.y + m},
                              {-m, seaLevel, -m}, {mapSize.x + m, seaLevel, mapSize.y + m}, {-m, seaLevel, mapSize.y + m}};
        waterVbo = createDeviceBuffer(water, sizeof(water), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    }

    // ---------------------------------------------------------------- frame

    bool render(const FrameParams& fp) {
        if (window.minimized()) return false;
        if (swapchainDirty) recreateSwapchain();
        if (swapImages.empty()) return false;

        Frame& f = frames[frameIndex];
        check(vkWaitForFences(device, 1, &f.fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");

        std::uint32_t imageIndex = 0;
        VkResult acq = vkAcquireNextImageKHR(device, vkbSwapchain.swapchain, UINT64_MAX, f.acquired, VK_NULL_HANDLE, &imageIndex);
        if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
            swapchainDirty = true;
            return false;
        }
        if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) check(acq, "vkAcquireNextImageKHR");
        check(vkResetFences(device, 1, &f.fence), "vkResetFences");
        check(vkResetCommandPool(device, f.pool, 0), "vkResetCommandPool");

        // Per-frame data.
        // Boxes first, then each model's instances, all in one instance buffer.
        auto unitCount = static_cast<std::uint32_t>(std::min<std::size_t>(fp.units.size(), kMaxUnits));
        auto* instanceDst = static_cast<UnitInstance*>(f.instances.mapped);
        if (unitCount) std::memcpy(instanceDst, fp.units.data(), unitCount * sizeof(UnitInstance));
        struct ModelBatch {
            const GpuModel* model;
            std::uint32_t first, count;
        };
        std::vector<ModelBatch> modelBatches;
        std::uint32_t instanceCount = unitCount;
        for (const ModelDraw& d : fp.models) {
            if (d.model >= models.size() || d.instances.empty()) continue;
            auto n = static_cast<std::uint32_t>(std::min<std::size_t>(d.instances.size(), kMaxUnits - instanceCount));
            if (n == 0) break;
            std::memcpy(instanceDst + instanceCount, d.instances.data(), n * sizeof(UnitInstance));
            modelBatches.push_back({&models[d.model], instanceCount, n});
            instanceCount += n;
        }
        vmaFlushAllocation(allocator, f.instances.alloc, 0, VK_WHOLE_SIZE);

        glm::vec2 vp{static_cast<float>(swapExtent.width), static_cast<float>(swapExtent.height)};
        auto rectCount = static_cast<std::uint32_t>(std::min<std::size_t>(fp.overlay.size(), kMaxOverlayRects));
        auto* ov = static_cast<OverlayVertex*>(f.overlay.mapped);
        for (std::uint32_t i = 0; i < rectCount; ++i) {
            const OverlayRect& r = fp.overlay[i];
            glm::vec2 a = r.min / vp * 2.0f - 1.0f;
            glm::vec2 b = r.max / vp * 2.0f - 1.0f;
            OverlayVertex q[6] = {{{a.x, a.y}, r.color}, {{b.x, a.y}, r.color}, {{b.x, b.y}, r.color},
                                  {{a.x, a.y}, r.color}, {{b.x, b.y}, r.color}, {{a.x, b.y}, r.color}};
            std::memcpy(ov + i * 6, q, sizeof(q));
        }
        vmaFlushAllocation(allocator, f.overlay.alloc, 0, VK_WHOLE_SIZE);

        bool uploadFog = fogDirty;
        if (uploadFog) {
            std::memcpy(f.fogStaging.mapped, fogPixels.data(), fogPixels.size());
            vmaFlushAllocation(allocator, f.fogStaging.alloc, 0, VK_WHOLE_SIZE);
            fogDirty = false;
        }

        bool takeShot = !screenshotPath.empty();
        if (takeShot) {
            VkDeviceSize need = static_cast<VkDeviceSize>(swapExtent.width) * swapExtent.height * 4;
            if (screenshotBuffer.size < need) {
                if (screenshotBuffer.buffer) vmaDestroyBuffer(allocator, screenshotBuffer.buffer, screenshotBuffer.alloc);
                screenshotBuffer = createHostBuffer(need, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            }
        }

        VkCommandBuffer cmd = f.cmd;
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);

        if (uploadFog) recordFogUpload(cmd, f.fogStaging, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        PushConstants pc{};
        pc.viewProj = fp.camera ? fp.camera->viewProj(vp.x / vp.y) : glm::mat4(1.0f);
        pc.mapSize = {mapSize.x, mapSize.y, seaLevel, fp.timeSeconds};
        // Mid-afternoon sun: high enough for clear shapes, low enough for readable shadows.
        glm::vec3 sunDir = glm::normalize(glm::vec3(0.45f, 0.8f, 0.3f));
        pc.sunDir = glm::vec4(sunDir, 0.0f);
        pc.cameraPos = fp.camera ? glm::vec4(fp.camera->eye(), 1.0f) : glm::vec4(0.0f);

        FrameUniform fu = shadowSetup(fp.camera, sunDir);
        std::memcpy(f.frameUniform.mapped, &fu, sizeof(fu));
        vmaFlushAllocation(allocator, f.frameUniform.alloc, 0, VK_WHOLE_SIZE);

        VkDeviceSize zero = 0;
        auto drawModels = [&](bool withMaterials) {
            for (const ModelBatch& b : modelBatches) {
                VkBuffer bufs[2] = {b.model->vbo.buffer, f.instances.buffer};
                VkDeviceSize offs[2] = {0, 0};
                vkCmdBindVertexBuffers(cmd, 0, 2, bufs, offs);
                vkCmdBindIndexBuffer(cmd, b.model->ibo.buffer, 0, VK_INDEX_TYPE_UINT32);
                if (!withMaterials) {
                    // Shadow pass: depth only, so no material switches.
                    for (const assets::MeshPart& part : b.model->parts) vkCmdDrawIndexed(cmd, part.indexCount, b.count, part.firstIndex, 0, b.first);
                    continue;
                }
                for (const assets::MeshPart& part : b.model->parts) {
                    VkDescriptorSet set = b.model->materialSets[std::min<std::size_t>(part.material, b.model->materialSets.size() - 1)];
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, modelPipelineLayout, 1, 1, &set, 0, nullptr);
                    vkCmdDrawIndexed(cmd, part.indexCount, b.count, part.firstIndex, 0, b.first);
                }
            }
        };

        // ---- Shadow pass: depth from the sun's point of view.
        {
            imageBarrier(cmd, shadowMap.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                         VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                         VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
            VkRenderingAttachmentInfo sd{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            sd.imageView = shadowMap.view;
            sd.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            sd.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            sd.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            sd.clearValue.depthStencil = {1.0f, 0};
            VkRenderingInfo sri{VK_STRUCTURE_TYPE_RENDERING_INFO};
            sri.renderArea = {{0, 0}, {kShadowMapSize, kShadowMapSize}};
            sri.layerCount = 1;
            sri.pDepthAttachment = &sd;
            vkCmdBeginRendering(cmd, &sri);
            VkViewport sv{0, 0, static_cast<float>(kShadowMapSize), static_cast<float>(kShadowMapSize), 0.0f, 1.0f};
            VkRect2D ss{{0, 0}, {kShadowMapSize, kShadowMapSize}};
            vkCmdSetViewport(cmd, 0, 1, &sv);
            vkCmdSetScissor(cmd, 0, 1, &ss);
            PushConstants spc = pc;
            spc.viewProj = fu.lightViewProj;
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &f.set0, 0, nullptr);
            vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(spc), &spc);
            if (terrainIndexCount) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowTerrainPipe);
                vkCmdBindVertexBuffers(cmd, 0, 1, &terrainVbo.buffer, &zero);
                vkCmdBindIndexBuffer(cmd, terrainIbo.buffer, 0, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(cmd, terrainIndexCount, 1, 0, 0, 0);
            }
            if (unitCount) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowUnitPipe);
                VkBuffer bufs[2] = {cubeVbo.buffer, f.instances.buffer};
                VkDeviceSize offs[2] = {0, 0};
                vkCmdBindVertexBuffers(cmd, 0, 2, bufs, offs);
                vkCmdBindIndexBuffer(cmd, cubeIbo.buffer, 0, VK_INDEX_TYPE_UINT16);
                vkCmdDrawIndexed(cmd, cubeIndexCount, unitCount, 0, 0, 0);
            }
            if (!modelBatches.empty()) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowModelPipe);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, modelPipelineLayout, 0, 1, &f.set0, 0, nullptr);
                vkCmdPushConstants(cmd, modelPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(spc), &spc);
                drawModels(false);
            }
            vkCmdEndRendering(cmd);
            imageBarrier(cmd, shadowMap.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                         VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }

        // ---- Main pass (multisampled, resolved into the swapchain image).
        VkImage target = swapImages[imageIndex];
        imageBarrier(cmd, target, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        if (colorMsaa.image)
            imageBarrier(cmd, colorMsaa.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                         VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        imageBarrier(cmd, depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.clearValue.color = {{0.36f, 0.45f, 0.55f, 1.0f}};
        if (colorMsaa.image) {
            color.imageView = colorMsaa.view;
            color.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
            color.resolveImageView = swapViews[imageIndex];
            color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        } else {
            color.imageView = swapViews[imageIndex];
            color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        }
        VkRenderingAttachmentInfo depthAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        depthAtt.imageView = depth.view;
        depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depthAtt.clearValue.depthStencil = {1.0f, 0};
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = {{0, 0}, swapExtent};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &color;
        ri.pDepthAttachment = &depthAtt;
        vkCmdBeginRendering(cmd, &ri);

        VkViewport viewport{0, 0, vp.x, vp.y, 0.0f, 1.0f};
        VkRect2D scissor{{0, 0}, swapExtent};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &f.set0, 0, nullptr);
        vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);

        if (terrainIndexCount) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, terrainPipe);
            vkCmdBindVertexBuffers(cmd, 0, 1, &terrainVbo.buffer, &zero);
            vkCmdBindIndexBuffer(cmd, terrainIbo.buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, terrainIndexCount, 1, 0, 0, 0);
        }
        if (unitCount) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, unitPipe);
            VkBuffer bufs[2] = {cubeVbo.buffer, f.instances.buffer};
            VkDeviceSize offs[2] = {0, 0};
            vkCmdBindVertexBuffers(cmd, 0, 2, bufs, offs);
            vkCmdBindIndexBuffer(cmd, cubeIbo.buffer, 0, VK_INDEX_TYPE_UINT16);
            vkCmdDrawIndexed(cmd, cubeIndexCount, unitCount, 0, 0, 0);
        }
        if (!modelBatches.empty()) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, modelPipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, modelPipelineLayout, 0, 1, &f.set0, 0, nullptr);
            vkCmdPushConstants(cmd, modelPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
            drawModels(true);
        }
        if (waterVbo.buffer) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, waterPipe);
            vkCmdBindVertexBuffers(cmd, 0, 1, &waterVbo.buffer, &zero);
            vkCmdDraw(cmd, 6, 1, 0, 0);
        }
        if (rectCount) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, overlayPipe);
            vkCmdBindVertexBuffers(cmd, 0, 1, &f.overlay.buffer, &zero);
            vkCmdDraw(cmd, rectCount * 6, 1, 0, 0);
        }
        vkCmdEndRendering(cmd);

        if (takeShot) {
            imageBarrier(cmd, target, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {swapExtent.width, swapExtent.height, 1};
            vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, screenshotBuffer.buffer, 1, &region);
            imageBarrier(cmd, target, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                         VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
        } else {
            imageBarrier(cmd, target, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                         VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
        }
        vkEndCommandBuffer(cmd);

        VkSemaphoreSubmitInfo waitInfo{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        waitInfo.semaphore = f.acquired;
        waitInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSemaphoreSubmitInfo signalInfo{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        signalInfo.semaphore = renderDone[imageIndex];
        signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        cbi.commandBuffer = cmd;
        VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        si.waitSemaphoreInfoCount = 1;
        si.pWaitSemaphoreInfos = &waitInfo;
        si.commandBufferInfoCount = 1;
        si.pCommandBufferInfos = &cbi;
        si.signalSemaphoreInfoCount = 1;
        si.pSignalSemaphoreInfos = &signalInfo;
        check(vkQueueSubmit2(queue, 1, &si, f.fence), "vkQueueSubmit2");

        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &renderDone[imageIndex];
        pi.swapchainCount = 1;
        pi.pSwapchains = &vkbSwapchain.swapchain;
        pi.pImageIndices = &imageIndex;
        VkResult pres = vkQueuePresentKHR(queue, &pi);
        if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) swapchainDirty = true;
        else check(pres, "vkQueuePresentKHR");

        if (takeShot) {
            vkWaitForFences(device, 1, &f.fence, VK_TRUE, UINT64_MAX);
            writeScreenshot();
        }
        frameIndex = (frameIndex + 1) % kFramesInFlight;
        return true;
    }

    void writeScreenshot() {
        vmaInvalidateAllocation(allocator, screenshotBuffer.alloc, 0, VK_WHOLE_SIZE);
        std::ofstream out(screenshotPath, std::ios::binary);
        if (!out) {
            RTS_ERROR("cannot write screenshot {}", screenshotPath);
        } else {
            out << "P6\n" << swapExtent.width << " " << swapExtent.height << "\n255\n";
            const auto* px = static_cast<const std::uint8_t*>(screenshotBuffer.mapped);
            bool bgra = swapFormat == VK_FORMAT_B8G8R8A8_SRGB || swapFormat == VK_FORMAT_B8G8R8A8_UNORM;
            std::vector<std::uint8_t> row(static_cast<std::size_t>(swapExtent.width) * 3);
            for (std::uint32_t y = 0; y < swapExtent.height; ++y) {
                for (std::uint32_t x = 0; x < swapExtent.width; ++x) {
                    const std::uint8_t* p = px + (static_cast<std::size_t>(y) * swapExtent.width + x) * 4;
                    row[x * 3 + 0] = bgra ? p[2] : p[0];
                    row[x * 3 + 1] = p[1];
                    row[x * 3 + 2] = bgra ? p[0] : p[2];
                }
                out.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
            }
            RTS_INFO("screenshot saved to {}", screenshotPath);
        }
        screenshotPath.clear();
    }
};

Renderer::Renderer(platform::Window& window, const RendererOptions& options) : impl_(std::make_unique<Impl>(window, options)) {}
Renderer::~Renderer() = default;

void Renderer::setTerrain(const TerrainData& terrain) { impl_->setTerrain(terrain); }
ModelId Renderer::addModel(const assets::ModelData& model) { return impl_->addModel(model); }
void Renderer::updateFog(std::span<const std::uint8_t> grid, std::int32_t width, std::int32_t height) { impl_->updateFog(grid, width, height); }
bool Renderer::render(const FrameParams& frame) { return impl_->render(frame); }
void Renderer::requestScreenshot(const std::string& path) { impl_->screenshotPath = path; }
glm::vec2 Renderer::viewportSize() const {
    return {static_cast<float>(impl_->swapExtent.width), static_cast<float>(impl_->swapExtent.height)};
}
std::string Renderer::deviceName() const { return impl_->gpuName; }
void Renderer::waitIdle() { vkDeviceWaitIdle(impl_->device); }

}  // namespace rts::render
