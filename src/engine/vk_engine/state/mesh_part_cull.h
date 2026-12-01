#pragma once
// GPU visibility of the mesh parts (mesh_part_cull.cpp, shaders/mesh_part_cull.comp): its state.
//
// Private to mesh_part_cull.cpp - vk_engine.h only knows the name of this struct and holds a
// pointer to it (pcull_). Made on first use, freed by destroy_part_cull().

#include "engine/vk_engine.h"
#include "engine/vk_pipelines.h"
#include "engine/range_alloc.h"

#include <array>
#include <functional>
#include <future>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vibe {

// init_pipeline (pipelines_setup.cpp) hands over the world pipeline's set-up (colour, depth pre-pass):
// the batched draws build the same pipelines with cube_batch.vert / cube_batch.frag / cube_gbuf_batch.frag.
void part_batch_keep_configs(const vkpipe::GraphicsPipelineConfig& colour, const vkpipe::GraphicsPipelineConfig& depth);

struct VulkanEngine::PartCullState {
    struct PartIn {                      // = mesh_part_cull.comp Part
        glm::vec4  lo, hi;
        glm::uvec4 a, b;
        glm::vec4  err;
        glm::uvec4 c;                    // batched: first index, vertex offset in the shared buffers
    };
    struct PartInst {                    // = part_batch.glsl PartInst: what a part's own draw pushed
        glm::mat4 model, prev_model;
        glm::vec4 color, emissive, tex_params, grass_params;
        glm::vec4 lod_fade;              // .x the level cross-fade 0..1 (0: none)
    };
    static_assert(sizeof(PartInst) == 208, "part_batch.glsl PartInst");
    static constexpr uint32_t kOldLevelBit = 0x40000u;       // = part_batch.glsl kPartOldLevelBit (the outgoing level's draw)
    static constexpr uint64_t kLodFadeFrames = 16;           // a level change cross-fades over this many frames
    struct PerFrame {                    // one per frame in flight: the CPU writes `in` / `inst` while the other frame runs
        VkBuffer in = VK_NULL_HANDLE, cmd = VK_NULL_HANDLE, scmd = VK_NULL_HANDLE, rb = VK_NULL_HANDLE, inst = VK_NULL_HANDLE;
        VmaAllocation in_alloc = nullptr, cmd_alloc = nullptr, scmd_alloc = nullptr, rb_alloc = nullptr, inst_alloc = nullptr;
        void* in_map = nullptr;
        void* rb_map = nullptr;
        void* inst_map = nullptr;
        VkDeviceAddress inst_addr = 0;
        bool rb_written = false;
        VkDescriptorSet set = VK_NULL_HANDLE, sset = VK_NULL_HANDLE;     // the camera's, the sun map's
        VkImageView hiz_bound = VK_NULL_HANDLE, shiz_bound = VK_NULL_HANDLE;
    };
    static constexpr uint32_t kCap = 65536;      // parts per frame (more: drawn from the CPU as before; 16384 until the object fields, 2026-12-01 - the slot is 18 bits: part_batch.glsl kPartSlotMask)
    // The command buffer: [0..15] counters, then the slot commands, the colour pass's list, the pre-pass's list.
    static constexpr VkDeviceSize kCmdStride = sizeof(VkDrawIndexedIndirectCommand);
    static constexpr VkDeviceSize kListC = 64 + VkDeviceSize(kCap) * kCmdStride;
    static constexpr VkDeviceSize kListD = 64 + 2 * VkDeviceSize(kCap) * kCmdStride;
    static constexpr VkDeviceSize kCmdSize = 64 + 3 * VkDeviceSize(kCap) * kCmdStride;
    static constexpr uint32_t kBatchedBit = 0x80000000u;     // in CastleMeshGpu::cull_slot: drawn by the batch
    std::array<PerFrame, kFrameOverlap> fr{};
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool      pool = VK_NULL_HANDLE;
    VkPipelineLayout      layout = VK_NULL_HANDLE;
    VkPipeline            pipeline = VK_NULL_HANDLE;
    VkShaderModule        module = VK_NULL_HANDLE;
    bool     inited = false, failed = false;
    // This frame's selection (each part's slot: CastleMeshGpu::cull_slot / cull_frame) is valid while stamp == frame_number_.
    uint64_t stamp = ~0ull;
    VkBuffer cur_cmd = VK_NULL_HANDLE;
    // The sun map's selection (CastleMeshGpu::shadow_slot / shadow_frame), valid while shadow_stamp == frame_number_.
    uint64_t shadow_stamp = ~0ull;
    VkBuffer cur_scmd = VK_NULL_HANDLE;

    // ---- Batched draws: the parts' geometry copied into shared buffers ----
    struct ArenaKey {
        VkBuffer vb = VK_NULL_HANDLE, ib = VK_NULL_HANDLE;
        bool operator==(const ArenaKey& o) const { return vb == o.vb && ib == o.ib; }
    };
    struct ArenaKeyHash {
        size_t operator()(const ArenaKey& k) const {
            return std::hash<const void*>()(reinterpret_cast<const void*>(k.vb)) * 31u ^ std::hash<const void*>()(reinterpret_cast<const void*>(k.ib));
        }
    };
    struct ArenaEntry { uint32_t vfirst = 0, vcount = 0, ifirst = 0, icount = 0; uint64_t used = 0; };
    // The arena starts small and doubles when a part does not fit (mesh_part_cull.cpp arena_grow:
    // the old contents copied on the GPU, the old buffer freed when no frame in flight reads it),
    // up to these: 4 M vertices (128 MB), 16 M indices (64 MB).
    static constexpr uint32_t kArenaVerts = 4u << 20;
    static constexpr uint32_t kArenaIdx   = 16u << 20;
    static constexpr uint32_t kArenaVerts0 = 512u << 10;     // at the start: 16 MB
    static constexpr uint32_t kArenaIdx0   = 2u << 20;       //               8 MB
    struct ArenaGrow { VkBuffer from = VK_NULL_HANDLE, to = VK_NULL_HANDLE; VkDeviceSize bytes = 0; };
    std::vector<ArenaGrow> arena_grow_copies;                 // this frame's: recorded before the parts' copies
    struct ArenaRetired { uint64_t frame = 0; VkBuffer buf = VK_NULL_HANDLE; VmaAllocation alloc = nullptr; };
    std::vector<ArenaRetired> arena_retired;                 // old buffers, freed from that frame on
    uint64_t arena_grown_frame[2] = { ~0ull, ~0ull };         // (one growth a frame of each buffer)
    std::unordered_map<ArenaKey, ArenaEntry, ArenaKeyHash> arena;
    std::vector<std::pair<uint64_t, ArenaEntry>> arena_dead;  // (frame from which its ranges are free, ranges)
    RangeAlloc vtx, idx;
    VkBuffer arena_vb = VK_NULL_HANDLE, arena_ib = VK_NULL_HANDLE;
    VmaAllocation arena_vb_alloc = nullptr, arena_ib_alloc = nullptr;
    bool arena_ok = false, arena_full_logged = false;
    uint64_t now = 0;                                         // frame_number_ at the last cull (the destroy hook's clock)
    // the pipelines: 0 depth pre-pass, 1 colour (forward), 2 colour (G-buffer)
    VkShaderModule bvert = VK_NULL_HANDLE, bfrag = VK_NULL_HANDLE, bfrag_gbuf = VK_NULL_HANDLE, bfrag_depth = VK_NULL_HANDLE;
    VkPipeline bp[3] = { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
    std::future<VkPipeline> bp_build[3];
    bool bp_asked[3] = { false, false, false };
    uint32_t batched = 0;                                     // this frame's batched parts
    uint32_t batched_max = 0;                                 // their commands at most (a cross-fading part has two)
    int batch_colour = 1;                                     // the colour pipeline this frame's batch uses (1 / 2)

    // ---- Shadow-caster occlusion: last time's sun map as a MAX pyramid ----
    static constexpr uint32_t kSpyrMaxMips = 14;
    VkImage       spyr = VK_NULL_HANDLE;
    VmaAllocation spyr_alloc = nullptr;
    VkImageView   spyr_arr = VK_NULL_HANDLE;                  // all levels, as a one-layer array (the culls: sampler2DArray)
    std::array<VkImageView, kSpyrMaxMips> spyr_mip{};
    std::array<VkDescriptorSet, kSpyrMaxMips> spyr_set{};
    VkDescriptorPool spyr_pool = VK_NULL_HANDLE;
    uint32_t spyr_w = 0, spyr_h = 0, spyr_mips = 0;
    int      spyr_dim = 0;
    VkImageView spyr_src = VK_NULL_HANDLE;                    // the shadow map view its level 0 reads
    glm::mat4 spyr_vp{ 1.0f };                                // the light view-projection it was drawn with
    uint64_t spyr_frame = ~0ull;                              // built at that frame (~0: never)
};

} // namespace vibe
