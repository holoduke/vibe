#pragma once
// FACE SHAPES on the GPU (people/face_morph.cpp; the data: engine/face_morph_data.h; docs/ARCHITECTURE.md
// "Face shapes"). Private to face_morph.cpp - vk_engine.h holds a pointer.
//
// Every frame the nearest kSlots people drawn with a full-detail head (mesh level 0) get a slot: their 72 weights
// (52 face units + 16 tongue + 4 spare), this frame's and last frame's, go into `weights`; face_morph.comp sums each
// head vertex's sparse deltas into `out` - per vertex three vec4: position delta, normal delta, LAST frame's
// position delta (the motion vectors). cube_skin.vert adds them to the rest pose before skinning (scene binding 77,
// pc.grass_params.w = 1 + the head's first vec4). Both buffers have one region per frame in flight.
#include "engine/vk_engine.h"
#include "engine/face_morph_data.h"
#include "engine/vk_engine/state/people.h"

#include <cstdint>
#include <string>
#include <vector>

namespace vibe {

struct VulkanEngine::FaceMorphState {
    static constexpr uint32_t kSlots = 4;          // faces shaped a frame (the nearest)
    static constexpr uint32_t kMaxVerts = 12288;   // a full-detail head has ~6.5k vertices, a MetaHuman's level 0 (with its brows) up to 8.8k
    static constexpr uint32_t kBinding = 77;       // in the scene set (descriptors.cpp)
    struct Head { uint32_t vbase = 0, vcount = 0; bool ok = false; };
    // heads 0 .. kPeopleHeads - 1: the old heads' level 0; then per MetaHuman identity its levels 0 and 1 (mh_<who>_head_lod<n>.qfm):
    // head kPeopleHeads + 2 x identity + level (head_key)
    static constexpr int kMhLevels = 2;
    static constexpr int kHeads = kPeopleHeads + kMhIds * kMhLevels;
    static constexpr int mh_head_key(int mh, int level) { return kPeopleHeads + mh * kMhLevels + level; }
    Head heads[kHeads];
    // FACIAL HAIR (2026-12-08, MetaHumans stage 5): the hair draw of a shaped MetaHuman takes its head's deltas at the skin
    // vertices each card vertex is bound to (mh_<who>_hair_lod<n>.qfb, engine/face_morph_data.h FaceBind). The bindings of
    // all identities sit at the START of the output buffer (kBindUints u32, uploaded once: per hair file its first facial
    // vertex, then one u32 a facial vertex); the slots' regions follow (out_base = kBindVec4 + region x kMaxVerts x 3).
    // The hair draw's pc.grass_params.w = kHairFlag + region + 16 x its table's start (cube_skin.vert; keep in step).
    static constexpr uint32_t kBindUints = 262144; // 1 MB: the cast's facial hair, levels 0 + 1, ~150 k vertices
    static constexpr uint32_t kBindVec4 = kBindUints / 4;
    static constexpr float kHairFlag = 4194304.0f; // 2^22 (heads' values stay below; region + 16 x table < 2^22: exact in a float)
    struct Beard { uint32_t table = 0; bool ok = false; };
    Beard beards[kMhIds * kMhLevels];              // per identity x level (as the heads past kPeopleHeads)
    size_t bind_uints = 0;                         // (log)
    size_t entries = 0, bytes = 0;                 // all heads' (log)
    VkBuffer      off_buf = VK_NULL_HANDLE, ent_buf = VK_NULL_HANDLE, w_buf = VK_NULL_HANDLE, out_buf = VK_NULL_HANDLE;
    VmaAllocation off_alloc = nullptr, ent_alloc = nullptr, w_alloc = nullptr, out_alloc = nullptr;
    float*        w_map = nullptr;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet  set = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline       pipe = VK_NULL_HANDLE;
    VkShaderModule   module = VK_NULL_HANDLE;
    struct Slot {
        uint32_t id = 0;                           // the avatar's (MpAvatar::id), 0 = free
        int head = -1;
        float w[facemorph::kWeights]{}, w_prev[facemorph::kWeights]{};
        float gp_w = 0.0f;                         // this frame's pc.grass_params.w (0: not shaped this frame)
    };
    Slot slots[kSlots];
    uint32_t nearest_id = 0;                       // the face the test hooks drive (the nearest shaped one)
    uint64_t test_start = ~uint64_t(0);            // (the talk demo's clock: frames)
    std::vector<facemorph::VisemeKey> talk;
};

} // namespace vibe
