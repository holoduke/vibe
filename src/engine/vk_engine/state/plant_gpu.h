#pragma once
// Small plants on the GPU path (plant_gpu.cpp, plant_cull.comp): its state.
//
// Private to the few files that implement it - vk_engine.h only knows the name of this
// struct and holds a pointer to it (pg_), so a change here rebuilds those files and not
// the whole engine. Created and freed in vk_engine/private_state.cpp.

#include "engine/vk_engine.h"

namespace vibe {

struct VulkanEngine::PlantGpuState {
    uint32_t      total = 0, packed_cap = 0;
    bool          hiz_bound = false, drawn = false;
    // How many levels of detail draw_plants_gpu draws (the small plants' shadow maps: 2 for the turf and the meadow -
    // their maps reach 16 m and the coarsest level starts at 48 m: those clumps were run through the vertex shader
    // only to be clipped; with the far turf, 2026-12-05, that was most of them)
    int           draw_levels = 3;
    VkBuffer      packed_buf = VK_NULL_HANDLE, cmd_buf = VK_NULL_HANDLE, tmpl_buf = VK_NULL_HANDLE, spec_buf = VK_NULL_HANDLE;
    VmaAllocation packed_alloc = nullptr, cmd_alloc = nullptr, tmpl_alloc = nullptr, spec_alloc = nullptr;
    void*         spec_mapped = nullptr;
    // The culling shader's own copy of the plants, in GPU memory (the engine's instance buffer is
    // in host memory, for the CPU to rewrite: read from a shader it costs a trip per plant).
    VkBuffer      inst_buf = VK_NULL_HANDLE;
    VmaAllocation inst_alloc = nullptr;
    uint32_t      inst_gen = 0;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool      pool = VK_NULL_HANDLE;
    VkDescriptorSet       set = VK_NULL_HANDLE;
    VkPipelineLayout      layout = VK_NULL_HANDLE;
    VkPipeline            pipeline = VK_NULL_HANDLE;
    VkShaderModule        module = VK_NULL_HANDLE;
    // The automatic grass - long tufts and turf - placed on the GPU every frame (tuft_place.comp):
    // the rules picture it reads (ScatterSet::tuft_rules, binding 5), the height map and lawn
    // mask last bound at 6 and 7, its pipeline, and how many each list of species 15 (tufts)
    // and 17 (turf) has room for.
    VkImage        tuft_img = VK_NULL_HANDLE;
    VmaAllocation  tuft_img_alloc = nullptr;
    VkImageView    tuft_view = VK_NULL_HANDLE;
    VkImageView    ground_view = VK_NULL_HANDLE, lawn_view = VK_NULL_HANDLE;
    VkSampler      tuft_sampler = VK_NULL_HANDLE;
    VkPipeline     tuft_pipeline = VK_NULL_HANDLE;
    VkShaderModule tuft_module = VK_NULL_HANDLE;
    uint32_t       tuft_room = 0, turf_room = 0, meadow_room = 0;
    uint32_t       plume_room = 0, heather_room = 0;      // the heath's two species (35 plume grass, 36 heather: engine/heath.h; 0 with VIBE_NO_HEATH)
    VkImageView    near_view = VK_NULL_HANDLE;      // the ground beyond the home tile, last bound at 8
    VkImageView    shade_view = VK_NULL_HANDLE;     // how much vegetation stands over the ground (albedo slot 22), last bound at 9 (the debris)
    VkImageView    tops_view = VK_NULL_HANDLE;      // the rock formations' tops from above, last bound at 10 (rock_formations_gpu.cpp)
    uint32_t       debris_room = 0;                 // room in each list of the debris species 19..29 (ground_fx: VIBE_NO_GROUND_DEBRIS; 27..29 the sea's strand line)
    uint32_t       tuft_gen = 0;
    // THE SEA'S LIFE (2026-12-01; tuft_place.comp "THE SEA", sea_life.glsl): room in the lists of
    // species 30..34 (sea grass, kelp, fish shoals, gulls, kelp rafts); the sea grid the placement reads
    // (the CPU's sea weight and water level round the camera - water_fx.cpp - kept per node as the
    // camera moves: x, z of the node, sea weight, the level under the datum without the tide); the
    // depth pre-pass pipeline that puts what lives under water into the pre-pass depth, so the water's
    // cut-out over objects in it shows them (terrain_rm_main_water.glsl wt_ob_t).
    uint32_t       sea_room[5] = {};
    std::vector<glm::vec4> sea_cache;               // 32 x 32 nodes, toroidal
    bool           sea_near = false;                // some sea within the grid this frame
    VkPipeline     sea_depth_pipeline = VK_NULL_HANDLE;
    VkShaderModule sea_depth_frag = VK_NULL_HANDLE;
    bool           sea_depth_failed = false;
    // VIBE_LOG_GRASS=1 (2026-12-05): the draw counts of the GPU grass read back, one buffer a frame in flight
    // (plant_gpu.cpp grass_count_readback) - instances and triangles per kind and level, once a second.
    VkBuffer       grass_rb[2] = {};
    VmaAllocation  grass_rb_alloc[2] = {};
    void*          grass_rb_map[2] = {};
};

} // namespace vibe
