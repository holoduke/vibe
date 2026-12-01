#pragma once
// The GPU decal store (vk_engine/gpu_decals.cpp; shaders/gpu_decal.glsl - keep the layouts the same).
// Private to gpu_decals.cpp - vk_engine.h only knows the name of this struct and holds a pointer to
// it (gdec_). Made on first use, freed by destroy_gpu_decals().

#include "engine/vk_engine.h"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace vibe {

// = gpu_decal.glsl GpuDecal (80 bytes)
struct GpuDecalRec {
    glm::vec4  c;      // centre, w birth (s)
    glm::vec4  ax;     // half axis in the surface, w life (s; 0 = for ever)
    glm::vec4  ay;     // projection half axis, w fade-in (s)
    glm::vec4  az;     // half axis in the surface, w fade-out (s)
    glm::uvec4 p;      // look | flags << 8, seed bits, tint RGBA8, half(strength) | half(ratio) << 16
};
static_assert(sizeof(GpuDecalRec) == 80, "gpu_decal.glsl GpuDecal");

struct VulkanEngine::GpuDecalState {
    static constexpr uint32_t kAuthored = 1024;      // slots [0, kAuthored): the authored set near the camera
    static constexpr uint32_t kCap      = 8192;      // the store; [kAuthored, kCap) is the ring of marks
    static constexpr uint32_t kRing     = kCap - kAuthored;
    static constexpr uint32_t kMaxVis   = 1024;      // = gpu_decal.glsl kGdMaxVis
    static constexpr uint32_t kTile     = 16;        // = kGdTile
    static constexpr uint32_t kMaxTiles = 8192;      // = kGdMaxTiles
    static constexpr uint32_t kMaxScreenTiles = 256 * 160;   // the mask buffer's room (4096 x 2560 pixels)
    static constexpr VkDeviceSize kCtlSize = 64 + 4 * kMaxVis + 8 * kMaxVis + 4 * kMaxTiles;

    // The CPU's copy of the store; each slot's last change (frame number), so each frame-in-flight
    // copy on the GPU takes only what changed since it was last written.
    std::vector<GpuDecalRec> rec;
    std::vector<uint64_t>    changed;
    uint32_t used = 0;                // slots in use: [0, used) are tested
    uint32_t authored_n = 0;
    uint32_t ring_head = 0;           // the next ring slot written (the oldest), relative to kAuthored
    bool     ring_wrapped = false;
    double   t0 = 0.0;                // the store's clock: seconds since it was made (steady clock)
    float    now = 0.0f;

    struct PerFrame {
        VkBuffer store = VK_NULL_HANDLE; VmaAllocation store_alloc = nullptr; void* store_map = nullptr;
        VkBuffer rb = VK_NULL_HANDLE;    VmaAllocation rb_alloc = nullptr;    void* rb_map = nullptr;
        uint64_t synced = 0;          // the frame its store copy was last brought up to date (0: never)
        bool     rb_written = false;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    std::array<PerFrame, kFrameOverlap> fr{};
    VkBuffer ctl = VK_NULL_HANDLE;  VmaAllocation ctl_alloc = nullptr;
    VkBuffer mask = VK_NULL_HANDLE; VmaAllocation mask_alloc = nullptr;
    VkBuffer out = VK_NULL_HANDLE;  VmaAllocation out_alloc = nullptr;

    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool      pool = VK_NULL_HANDLE;
    VkPipelineLayout      layout = VK_NULL_HANDLE;
    VkPipeline            cull = VK_NULL_HANDLE, bin = VK_NULL_HANDLE, apply = VK_NULL_HANDLE, write = VK_NULL_HANDLE;
    VkShaderModule        mods[5] = {};
    bool inited = false, failed = false;

    // tyre marks: each car's wheels' last laid point (xyz, w = 1 while a mark is being laid)
    std::unordered_map<const void*, std::array<glm::vec4, 4>> tyre_last;

    bool log = false;
    uint32_t added = 0;               // since the last log line
};

} // namespace vibe
