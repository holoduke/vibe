#pragma once
// GPU particles (vk_engine/gpu_particles_gpu.cpp): their state. Private to that file - the engine
// knows only init_gpu_particles / destroy_gpu_particles / gpu_particles_update / gpu_particles_draw.
// The layouts must match shaders/gpu_particles.glsl.

#include "engine/vk_engine.h"
#include "engine/gpu_particles.h"

namespace vibe::gpup {

constexpr uint32_t kPoolSize = 131072;   // the pool (64 B each: 8 MB)
constexpr uint32_t kMaxRequests  = 1024;     // bursts a frame
constexpr uint32_t kMaxEmit      = 32768;    // new particles a frame
constexpr uint32_t kBins         = 1024;     // the depth sort's bins
constexpr uint32_t kCounters     = 32;       // uints (gpu_particles.glsl Counters)

// gpu_particles.glsl GpuParams (std140: all vec4 / mat4).
struct GpuParams {
    glm::mat4 vp;
    glm::vec4 planes[5];
    glm::vec4 cam, fwd, right, up, wind, misc, screen, lp, opt;
    glm::vec4 field;                // x vortons, y smoke lamps, z smoke quality (0 off, 1 low, 2 high), -
    glm::vec4 vort[64];             // engine/gpu_particles.h set_vortons
    glm::vec4 lamp[8];              // ... set_smoke_lamps
    glm::vec4 fluid;                // xyz the air grid's corner (smoke_volume.cpp), w 1 = the particles read it
    glm::vec4 fluid2;               // x 1 = tyre smoke is drawn with the flipbook, y 1 = the smoke volume is drawn (tyre smoke hides inside the grid)
    glm::vec4 fluid3;               // xyz the smoke volume's outer grid's corner (engine/smoke_volume.h outer_corner)
};

struct GpuState {
    struct Buf { VkBuffer buf = VK_NULL_HANDLE; VmaAllocation alloc = nullptr; void* ptr = nullptr; };
    Buf parts, dead, alive[2], vis, sorted, counters, bins, params;
    Buf req[kFrameOverlap];          // host-visible: this frame's requests
    Buf readback[kFrameOverlap];     // host-visible: the counters, for VIBE_LOG_PARTICLES
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set[kFrameOverlap] = {};
    VkPipelineLayout comp_layout = VK_NULL_HANDLE, draw_layout = VK_NULL_HANDLE;
    VkPipeline comp = VK_NULL_HANDLE, draw = VK_NULL_HANDLE;
    // Big puffs at half resolution: their picture (premultiplied colour, coverage), its pipeline, the
    // pass that brings it up into the lit picture (gpu_particles_up.frag). Replaced on a resize; the
    // old one is freed once no frame in flight uses it.
    VkPipeline draw_half = VK_NULL_HANDLE, up = VK_NULL_HANDLE;
    VkImage half_img = VK_NULL_HANDLE; VmaAllocation half_alloc = nullptr; VkImageView half_view = VK_NULL_HANDLE;
    VkExtent2D half_ext{ 0, 0 };
    VkSampler samp = VK_NULL_HANDLE;
    struct Grave { VkImage img; VmaAllocation alloc; VkImageView view; uint64_t frame; };
    std::vector<Grave> grave;
    bool half_drawn = false;
    float puff_t = -1.0e9f;          // (anim time of the last smoke / dust / exhaust burst: the half pass runs for 45 s after)
    bool ok = false, inited = false, drawing = false;
    uint32_t cur = 0;                // the live list read this frame
    float last_time = -1.0f;
    std::vector<GpuRequest> reqs;
    // VIBE_LOG_PARTICLES
    float log_t = 0.0f;
    uint64_t rb_frame[kFrameOverlap] = {};
    uint32_t rb_list[kFrameOverlap] = {};     // (the live list the copy's survivors went to)
    uint32_t emitted_s = 0;
    float test_acc = 0.0f;
};

}  // namespace vibe::gpup
