#pragma once
// The ground's cached sun visibility (vk_engine/ground_sun.cpp; shaders/ground_sun_cache.glsl):
// its state.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct
// and holds a pointer to it (gsun_). Created and freed in vk_engine/private_state.cpp.

#include "engine/vk_engine.h"

#include <future>

namespace vibe {

struct VulkanEngine::GroundSunState {
    // The far levels of the ground's pictures (terrain_bake.h: kSize texels a side, level l's texel
    // kTexel0 x 2^l, a texel's place its world index modulo kSize) from level kL0 up, one R8 layer
    // each. 0 = not made (the terrain pass traces its ray there), else 1/255 (in the shadow of a
    // still object) .. 1 (lit). (shaders/ground_sun_cache.glsl kGscL0 / the bake's constants - keep them the same)
    static constexpr int   kL0     = 4;
    static constexpr int   kTop    = 9;                 // the last level (terrain_bake.h kLevels - 1)
    static constexpr int   kLayers = kTop - kL0 + 1;
    static constexpr int   kSize   = 2048;
    static constexpr float kTexel0 = 0.0075f;
    static constexpr int   kSnap   = 16;                // a level's window moves in steps of this many texels

    VkImage        image = VK_NULL_HANDLE;
    VmaAllocation  alloc = nullptr;
    VkImageView    array_view = VK_NULL_HANDLE;
    VkImageView    layer_view[kLayers]{};
    VkSampler      sampler = VK_NULL_HANDLE;            // (read with textureGather: repeat)
    VkShaderModule frag = VK_NULL_HANDLE;               // terrain_raymarch.frag -DVIBE_BAKE -DVIBE_SUN_CACHE
    VkPipeline     pipeline = VK_NULL_HANDLE;
    std::future<VkPipeline> build;
    bool           on = false;                          // VIBE_GROUND_SUN_CACHE=1 (opt-in): else never filled - all rays, as before

    struct Level {
        glm::ivec2 c{0};        // the window's centre, a world texel index
        bool       made = false;    // the layer holds this window (else: cleared, then filled)
        int        tiles = 4;   // quarters drawn in the current round (4 = done)
    };
    Level     level[kLayers];
    // A round: every level drawn again, a quarter a frame - when the sun has turned by more than the
    // limit, the camera has gone far, the reach changed, or it is old.
    glm::vec3 round_sun{0.0f};
    glm::vec3 round_eye{0.0f};
    float     round_lo = 0.0f, round_hi = 0.0f;
    double    round_time = -1.0;
    int       rounds = 0;
    uint32_t  chart = ~0u;      // globe::chart_serial when made: another chart, other coordinates - all cleared
    uint32_t  texels_frame = 0;
    float     t0 = 0.0f;
};

} // namespace vibe
