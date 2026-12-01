#pragma once
// The sun's shadow map and horizon shadows (sun_shadow.cpp, sun_horizon.cpp): its state.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct
// and holds a pointer to it (sun_), so a change here rebuilds those files and not the
// whole engine. Created and freed in vk_engine/private_state.cpp.

#include "engine/vk_engine.h"

namespace vibe {

struct VulkanEngine::SunShadowState {
    // Whole-map terrain sun shadow (sun_horizon.cpp): far mountains block
    // the low sun. R16G16F, re-baked on the worker pool as the light moves.
    VkImage       horizon_image = VK_NULL_HANDLE;
    VmaAllocation horizon_alloc = nullptr;
    VkImageView   horizon_view = VK_NULL_HANDLE;
    VkSampler     horizon_sampler = VK_NULL_HANDLE;
    VkBuffer      horizon_stage[kFrameOverlap]{};
    VmaAllocation horizon_stage_alloc[kFrameOverlap]{};
    void*         horizon_stage_map[kFrameOverlap]{};
    std::vector<uint16_t> horizon_bake;     // worker output (RG half floats)
    std::vector<float>    horizon_s_bake;   // worker: shadow-volume height
    std::vector<float>    horizon_s;        // live copy for CPU queries
    jobs::Group   horizon_job;
    bool          horizon_baking = false, horizon_upload_pending = false;
    int           horizon_age = 100000;
    glm::vec3     horizon_dir{0.0f}, horizon_bake_dir{0.0f};
    int             shadow_dim     = 1024;     // current image side
    VkImage         shadow_image   = VK_NULL_HANDLE;
    VmaAllocation   shadow_alloc   = nullptr;
    VkImageView     shadow_view    = VK_NULL_HANDLE;
    VkSampler       shadow_sampler = VK_NULL_HANDLE;
    VkPipeline       shadow_pipeline = VK_NULL_HANDLE;
    // Dedicated pipeline layout — shadow.vert reads only push constants,
    // not the scene descriptor set. Using the cube pipeline_layout_ here
    // forced render_sun_shadow_pass to bind scene_desc_set (TLAS, every
    // texture array) for nothing.
    VkPipelineLayout shadow_pipeline_layout = VK_NULL_HANDLE;
    VkShaderModule   shadow_vert_module = VK_NULL_HANDLE;
    glm::mat4       shadow_light_vp = glm::mat4(1.0f);
    // The still casters' cache (sun_shadow.cpp "THE CACHE"; opt-in, VIBE_SHADOW_CACHE=1): a second
    // depth picture of the map's size holding only what does not move, laid out by world texel
    // modulo its size (a texel's place is its index in the light's frame); the map itself is a
    // copy of the window round the camera plus the moving casters drawn on top. The light's frame
    // (sun direction, the origin along it) is held until the sun turns past a small angle.
    VkImage         cache_image = VK_NULL_HANDLE;
    VmaAllocation   cache_alloc = nullptr;
    VkImageView     cache_view = VK_NULL_HANDLE;
    VkImageLayout   cache_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool            cache_frame_ok = false;         // the held light frame below is set
    glm::vec3       cache_sun{0.0f}, cache_r{1.0f, 0.0f, 0.0f}, cache_u{0.0f, 1.0f, 0.0f};
    float           cache_d0 = 0.0f, cache_half = 0.0f, cache_texel = 0.0f;
    int             cache_dim = 0;
    glm::ivec2      cache_win{0};                   // the map's window: its first world texel (column, row)
    bool            cache_s_valid = false;          // the cache holds the still casters for cache_s_win
    glm::ivec2      cache_s_win{0};
    bool            cache_l_valid = false;          // the map holds the cache's window cache_l_win (+ moving casters)
    glm::ivec2      cache_l_win{0};
    std::vector<glm::ivec4> cache_dyn;              // map texel rectangles the moving casters were drawn into last time
    bool            cache_dyn_all = false;          // ... or anywhere (the rocket: no box known)
    uint32_t        cache_full = 0, cache_strips = 0, cache_redraws = 0;      // (VIBE_LOG_SHADOW_CACHE)
    VkShaderModule         shafts_frag_module = VK_NULL_HANDLE;  // compose.frag -DSUN_SHAFTS
    VkPipeline             shafts_pipeline = VK_NULL_HANDLE;
    bool                   shafts_prepass_ran = false;           // this frame: compose skips its own shafts
};

} // namespace vibe
