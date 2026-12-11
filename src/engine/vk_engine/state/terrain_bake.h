#pragma once
// The baked ground texture (vk_engine/terrain_bake.cpp; shaders/terrain_rm_bake.glsl): its state.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct
// and holds a pointer to it (tb_). Created and freed in vk_engine/private_state.cpp.

#include "engine/vk_engine.h"

#include <array>
#include <cstdint>
#include <future>
#include <vector>

namespace vibe {

struct VulkanEngine::TerrainBakeState {
    // (shaders/terrain_rm_bake.glsl kBakeLevels / kBakeSize / kBakeTexel0 - keep them the same)
    // Levels 0..6 are the near ground (7.5 mm .. 48 cm a texel); 7..9 the far ground (0.96 .. 3.84 m,
    // read out to 512 x t0 = 1.6 km). VIBE_NO_GROUND_VT=1 leaves the far three out (`levels` = 7: the
    // terrain pass then works the material out per pixel beyond 64 x t0, as before).
    static constexpr int   kLevels = 10;
    static constexpr int   kNearLevels = 7;
    static constexpr int   kSize   = 2048;
    static constexpr float kTexel0 = 0.0075f;
    static constexpr int   kSnap   = 16;        // a level's window moves in steps of this many texels

    // Three pictures (terrain_rm_bake.glsl), each an array of kLevels layers.
    VkImage        image[3]{};
    VmaAllocation  alloc[3]{};
    VkImageView    array_view[3]{};
    VkImageView    layer_view[3][kLevels]{};
    VkFormat       format[3]{};
    VkSampler      sampler = VK_NULL_HANDLE;    // linear, repeating: a texel's place is its world index modulo kSize
    // Block compression (terrain_bake_bc.comp; VIBE_GROUND_VT_RAW=1 keeps the pictures uncompressed,
    // drawn straight into the levels): the bake draws into three uncompressed staging pictures of
    // one level's size, and a compute pass encodes the same rectangles into the level's layer of the
    // BC7 / BC5 / BC3 arrays above (12 bytes a texel -> 3).
    bool           bc = true;
    VkFormat       stage_format[3]{};
    VkImage        stage[3]{};
    VmaAllocation  stage_alloc[3]{};
    VkImageView    stage_view[3]{};
    VkImageView    block_view[3][kLevels]{};    // a level's layer as 128-bit blocks (R32G32B32A32_UINT)
    VkShaderModule bc_module = VK_NULL_HANDLE;
    VkDescriptorSetLayout bc_set_layout = VK_NULL_HANDLE;
    VkDescriptorPool bc_pool = VK_NULL_HANDLE;
    VkDescriptorSet  bc_set[kLevels]{};
    VkPipelineLayout bc_layout = VK_NULL_HANDLE;
    VkPipeline       bc_pipeline = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;
    VkPipeline     pipeline = VK_NULL_HANDLE;
    std::future<VkPipeline> build;              // the bake shader is as large as the terrain's: built on a thread

    struct Level {
        glm::ivec2 c{0};        // the window's centre, a world texel index (the window is c - kSize/2 .. c + kSize/2)
        bool       valid = false;
        int        tiles = 0;   // while filling: tiles done, of 64 (an 8 x 8 grid)
    };
    int      speed_min = 0, fly_min = 0;    // want_min's two parts: the ground speed's rule, and the flying rule (engine/bake_levels.h)
    Level    level[kLevels];
    int      levels = kLevels;  // in use (allocated): kLevels, or kNearLevels with VIBE_NO_GROUND_VT=1
    // What the material depends on, hashed (terrain_bake_signature): the pictures are made
    // again when it has changed and then stood still for a moment.
    uint64_t sig = 0, sig_baked = ~0ull, sig_seen = 0;
    int      sig_still = 0;
    bool     ready = false;     // every level is whole: the terrain pass may read them
    bool     air   = false;     // this frame from the air (no patch terrain there): made and read all the same - terrain_bake.cpp
    // Craters: the list as last seen, the ones that last changed (drawn again when the height
    // texture follows a frame or two later), and the ground having been changed at all.
    std::vector<glm::vec4> craters_seen, crater_last;
    int      crater_cool = 0;
    bool     height_dirty = false;
    // Boxes of ground (chart x0, z0, x1, z1) whose height changed - a region's height tile
    // came, went or was edited (terrain_bake_redraw): drawn again in every level, like a crater.
    std::vector<glm::vec4> redo_boxes;
    float    t0 = 0.0f;         // the distance level 0 is made for
    int      lmin = 0, want_min = 0;    // the first level read this frame / wanted at this speed
    glm::vec3 prev_eye{0.0f};
    float    speed = 0.0f;      // the camera's, smoothed (m/s)
    uint32_t texels_frame = 0;  // drawn this frame (for the log)
    // THE HEIGHT'S OCTAVES (2026-12-07, engine/bake_octaves.h): each level's octave counts as the camera's height sets them
    // now, and as its pictures were made. A level whose count changed is drawn again IN PLACE, a sixteenth a frame, and
    // stays in use meanwhile (it was: every level thrown away - the ground worked out per pixel - and all ten made again).
    std::array<int16_t, 3> okey_now[kLevels]{}, okey_baked[kLevels]{};
    int      okey_redo[kLevels] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };      // tiles redrawn, of 64 (-1: none under way)
    uint32_t okey_redraws = 0;  // levels redrawn so (for the log)
};

} // namespace vibe
