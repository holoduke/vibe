#pragma once
// Far impostors of mesh parts (part_impostor.cpp; shaders part_imp*.{vert,frag,glsl}): its state.
//
// Private to part_impostor.cpp (pipelines_setup.cpp hands it the world pipelines' set-up) -
// vk_engine.h only knows the name of this struct and holds a pointer to it (pimp_). Made on first
// use, freed by destroy_part_impostors().

#include "engine/vk_engine.h"
#include "engine/vk_pipelines.h"

#include <array>
#include <future>
#include <unordered_map>
#include <vector>

namespace vibe {

// init_pipeline (pipelines_setup.cpp): the world pipeline's set-up (colour, depth pre-pass), which the
// impostor cards' pipelines are built from (same attachments, same depth rule).
void part_imp_keep_configs(const vkpipe::GraphicsPipelineConfig& colour, const vkpipe::GraphicsPipelineConfig& depth);

struct VulkanEngine::PartImpState {
    // The atlas (shaders/part_imp.glsl kPi*: keep in step): kN x kN views of kTile px per group (a
    // "block"), 4 x 4 blocks a layer of kPage x kPage, kLayers layers. Mips 0..kMips-1 (a tile is 8
    // texels at the last: two blocks never mix).
    static constexpr int kN = 8, kTile = 64, kBlock = kN * kTile, kPage = 2048, kPerRow = kPage / kBlock;
    static constexpr int kPerLayer = kPerRow * kPerRow, kLayers = 2, kSlots = kPerLayer * kLayers, kMips = 4;
    static constexpr int kSS = 2;                  // a block is rendered at kSS x its size and blitted down
    static constexpr float kCell = 64.0f;          // parts are grouped by the cell (m) their box's middle is in

    struct Inst { glm::vec4 cr, info; };          // = part_imp.vert ImpInst: middle + radius; layer, block x, y (px), fade

    struct Group {
        std::vector<const CastleMeshGpu*> parts;   // this frame's members
        uint64_t sig = 0;                          // what its members are (this frame)
        uint64_t seen = 0;                         // the last frame it had members
        glm::vec3 lo{ 0.0f }, hi{ 0.0f };
        // Its baked block: valid while baked_sig == sig
        int      slot = -1;
        uint64_t baked_sig = 0;
        uint64_t used = 0;                         // the last frame its block was drawn
    };
    std::unordered_map<uint64_t, Group> groups;
    std::array<uint64_t, kSlots> slot_key{};       // the group a block belongs to (while slot_busy)
    std::array<bool, kSlots>     slot_busy{};
    std::array<uint64_t, kSlots> slot_used{};      // the last frame it was drawn

    // GPU side
    VkSampler sampler = VK_NULL_HANDLE;
    VkImage atlas_col = VK_NULL_HANDLE, atlas_aux = VK_NULL_HANDLE;           // RGBA8 sRGB / RGBA16F, kLayers layers
    VmaAllocation atlas_col_alloc = nullptr, atlas_aux_alloc = nullptr;
    VkImageView atlas_col_view = VK_NULL_HANDLE, atlas_aux_view = VK_NULL_HANDLE;
    bool atlas_ready = false;                      // made and cleared
    VkImage sc_col = VK_NULL_HANDLE, sc_aux = VK_NULL_HANDLE, sc_depth = VK_NULL_HANDLE;   // one block, rendered then copied in
    VmaAllocation sc_col_alloc = nullptr, sc_aux_alloc = nullptr, sc_depth_alloc = nullptr;
    VkImageView sc_col_view = VK_NULL_HANDLE, sc_aux_view = VK_NULL_HANDLE, sc_depth_view = VK_NULL_HANDLE;

    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;       // set 0 the scene's, set 1 this; the world's push range
    struct PerFrame {
        VkBuffer inst = VK_NULL_HANDLE;
        VmaAllocation inst_alloc = nullptr;
        void* inst_map = nullptr;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    std::array<PerFrame, kFrameOverlap> fr{};
    VkShaderModule bake_vert = VK_NULL_HANDLE, bake_frag = VK_NULL_HANDLE, vert = VK_NULL_HANDLE,
                   frag = VK_NULL_HANDLE, depth_frag = VK_NULL_HANDLE;
    // 0 bake, 1 card colour (2: not used - the cards are not in the depth pre-pass)
    VkPipeline pipe[3] = { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
    std::future<VkPipeline> pipe_build[3];
    bool inited = false, failed = false;

    // This frame's cards
    uint64_t stamp = ~0ull;
    uint32_t n_inst = 0;

    // VIBE_LOG_PART_IMP counters (since the last line)
    uint64_t bakes = 0, bake_tris = 0;
    double   bake_cpu_us = 0.0;
};

} // namespace vibe
