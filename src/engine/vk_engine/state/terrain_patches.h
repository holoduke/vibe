#pragma once
// The patch terrain (vk_engine/terrain_patches.cpp; docs/ARCHITECTURE.md "Patch terrain"): its state.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct
// and holds a pointer to it (tp_). Created and freed in vk_engine/private_state.cpp.

#include "engine/vk_engine.h"
#include "engine/jobs.h"

#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace vibe {

struct VulkanEngine::TerrainPatchState {
    // One patch: kN x kN quads (shaders/terrain_patch.vert kPatchN - keep the two the same).
    static constexpr int      kN          = 64;
    // Vertex spacing of the finest level (m); every level up doubles it. A patch of level L
    // is kN * kSpacing0 * 2^L metres a side: 16 m .. 2048 m.
    static constexpr float    kSpacing0   = 0.25f;
    static constexpr int      kLevels     = 8;
    static constexpr uint32_t kMaxPatches = 1024;
    // The patches' own projection: reversed depth from this near plane, no far plane
    // (terrain_rm_heightfield.glsl kPatchNear - keep the two the same).
    static constexpr float    kNear       = 0.05f;
    // How far the patches reach: what the ray march reaches (its t_limit). Beyond it the far
    // march draws the land, as before.
    static constexpr float    kRange      = 1500.0f;

    struct Instance {
        glm::vec4 patch;        // corner x, corner z, vertex spacing, level
        glm::vec4 view;         // the camera's height above the ground under it; the node box's lowest (skirt included) and highest ground (terrain_patch_cull.comp); spare
    };

    // The grid's index buffer (the vertices are made from gl_VertexIndex: no vertex buffer).
    VkBuffer       index_buf   = VK_NULL_HANDLE;
    VmaAllocation  index_alloc = nullptr;
    uint32_t       index_count = 0;
    // This frame's instances: a ring of kFrameOverlap lists, written every frame.
    VkBuffer       inst_buf    = VK_NULL_HANDLE;
    VmaAllocation  inst_alloc  = nullptr;
    void*          inst_map    = nullptr;
    VkDeviceSize   inst_offset = 0;
    uint32_t       count       = 0;

    VkShaderModule vert     = VK_NULL_HANDLE;
    VkPipeline     pipeline = VK_NULL_HANDLE;      // depth only

    // This frame: the patches are drawn and the terrain pass reads their depth picture.
    bool           active   = false;
    bool           was_on   = false;               // last frame's terrain_patches_on(): a change resizes the depth picture
    float          cam_h    = 0.0f;                // the camera's height above the ground under it
    glm::mat4      rel_proj{1.0f};                 // the patches' projection x the view's rotation

    // Lowest and highest ground of a quadtree node, from the CPU's ground function, kept:
    // key = level and cell, made again when the chart changes (bounds_serial).
    struct Bounds { float lo, hi; };
    std::unordered_map<uint64_t, Bounds> bounds;
    uint32_t       bounds_serial = ~0u;
    int            bounds_made   = 0;              // (this frame: for the log line)
    // SAMPLED ON A WORKER (2026-12-05, engine/terrain_patch_nodes.h): a node not in `bounds` is drawn with
    // its parent's box this frame and asked for; a long job samples what was asked; the frame takes it.
    struct Ask { uint64_t key; int level, ix, iz; };
    std::vector<Ask> want;                         // asked, not yet handed to a job
    std::unordered_set<uint64_t> asked;            // in `want` or in the running job
    std::vector<Ask> job_in;                       // the running job's nodes
    std::vector<Bounds> job_out;                   // ... and their boxes (written by the job)
    jobs::Group    job;
    uint32_t       job_serial = ~0u;               // the chart the job samples
    bool           job_home   = true;
    int            bounds_borrowed = 0;            // (this frame: nodes drawn with their parent's box)
    glm::vec3      last_eye{0.0f};                 // (the camera's speed, for the walk ahead)
    bool           last_eye_ok = false;

    // Occlusion (2026-11-30; terrain_patch_cull.comp, docs/ARCHITECTURE.md "Occlusion test"):
    // the patches are tested against last frame's depth pyramid on the GPU and drawn with one
    // indirect draw from the list it writes (per frame slot, kMaxPatches each). The command
    // buffer is host-visible only for the VIBE_LOG_TERRAIN_PATCHES line.
    VkBuffer       vis_buf     = VK_NULL_HANDLE;   // the patches that may be seen (vertex buffer)
    VmaAllocation  vis_alloc   = nullptr;
    VkBuffer       cmd_buf     = VK_NULL_HANDLE;   // one VkDrawIndexedIndirectCommand a frame slot
    VmaAllocation  cmd_alloc   = nullptr;
    void*          cmd_map     = nullptr;
    VkShaderModule cull_module = VK_NULL_HANDLE;
    VkDescriptorSetLayout cull_set_layout = VK_NULL_HANDLE;
    VkDescriptorPool cull_pool = VK_NULL_HANDLE;
    VkDescriptorSet  cull_set  = VK_NULL_HANDLE;
    VkPipelineLayout cull_layout = VK_NULL_HANDLE;
    VkPipeline     cull_pipeline = VK_NULL_HANDLE;
    bool           hiz_bound   = false;            // the pyramid is in cull_set
    bool           culled      = false;            // this frame: drawn from cmd_buf
    bool           drawn_early = false;            // this frame: drawn before the object culls (this frame's terrain pyramid)
    bool           drawn       = false;            // this frame's depth picture is made (render_terrain_patch_depth)
    uint32_t       count_slot[kFrameOverlap] = {}; // patches handed to the cull, per frame slot (for the log)

    int            per_level[kLevels] = {};
    std::vector<Instance> list;
    std::vector<float>    list_d;                  // each one's distance, for the order
    std::vector<uint32_t> order;
};

} // namespace vibe
