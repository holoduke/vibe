// FACE SHAPES (2026-12-07; docs/ARCHITECTURE.md "Face shapes"). The full-detail heads (people_head_<n>.qchar, level 0)
// carry the 52 face units of a face tracker / an audio-to-face network as sparse deltas (tools/character/make_people.py
// 4c; engine/face_morph_data.h). The nearest kSlots people whose head is drawn at that level are shaped every frame:
//
//   expression (npc_world.cpp kEmotions -> facemorph::emotion_weights) or a test hook -> 72 weights a face
//     -> face_morph.comp: per head vertex its deltas summed (this frame's and last frame's weights)
//     -> cube_skin.vert: the rest pose + the delta, then skinned as before (motion vectors from last frame's delta)
//
// For those faces the jaw, the brows and the lids of the expression are shapes, not bones (face_morph_drives: npc_world.cpp
// gives the animator 0 for them; its blinks, breath and a hit's flinch stay bones), and the shader's old hand-made pushes
// are left out. Further off, the other levels keep the bones and the pushes. The ray-traced copies are level 2: unshaped.
// METAHUMANS (stage 4, 2026-12-08): their heads' levels 0 AND 1 are shaped the same way, from a file beside the head
// (assets/people_mh/mh_<who>_head_lod<n>.qfm: the person's own rig evaluated per face unit offline -
// tools/character/mh_face_shapes.py); the four nearest people of either kind get the slots.
//
// Test hooks (on the nearest shaped face):
//   VIBE_FACE_TEST=<name>[:<weight>][+<name>[:<weight>]...]  a face unit (jawOpen, mouthSmileLeft, ...), a viseme (aa, PP, FF,
//                  E, I, O, U, ...: facemorph::viseme_weights) or a pose below (smile, frown, browsup, blink, ah, oo, ee, mm, fv)
//   VIBE_FACE_TEST=cycle[:<frames>]                      every face unit at 1 in turn (the log names each)
//   VIBE_FACE_TEST=seq:<frames>:<name>,<name>,...       one after another, the last at the --screenshot frame (with
//                  VIBE_SHOT_SEQ=<frames>,<count - 1> each gets its own picture)
//   VIBE_FACE_TALK=1 | "<viseme>:<s> <viseme>:<s> ..."  a spoken line as visemes, round and round (frame clock, 60 a second)
//   VIBE_FACE_CURVE=<file.face>[,<frame>]                a recorded line's face curve (assets/voice/<who>/<node>.face), round and round
//   VIBE_LOG_FACE=1                                      once a second: the shaped faces, their weights' sum, the pass's GPU time
// FACIAL HAIR AND PAIRS (stage 5, 2026-12-08): a shaped MetaHuman's facial-hair cards follow its face - the hair draw reads
// the head's deltas at the skin vertices each card vertex is bound to (mh_<who>_hair_lod<n>.qfb, tools/character/mh_beard.py;
// face_morph_gp_w gives the hair mesh its value too); four pair correctives (weights 68 .. 71, facemorph::pair_weights) are the
// products of two units' weights.
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/face_morph.h"
#include "engine/face_curve.h"
#include "engine/vk_engine/state/people.h"
#include "engine/vk_engine/state/tps.h"
#include "engine/seg_pack.h"
#include "engine/mesh.h"            // (gpu_async_submit)
#include "engine/log.h"
#include "engine/vk_pipelines.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#ifndef VIBE_SHADER_DIR
#define VIBE_SHADER_DIR "shaders"
#endif

void talk_face_add(uint32_t person, float* w);      // (people/talk.cpp)
bool talk_face_own(float* w);                       // (people/talk.cpp: the local player's own face in a talk)

namespace vibe {

namespace {
using namespace facemorph;

// The test's named poses (as tools/character/face_shapes_test.py showed them)
bool pose_weights(const std::string& n, float s, float w[kWeights]) {
    auto both = [&](int left, float v) { w[left] += s * v; w[right_of(left)] += s * v; };
    if (n == "neutral") return true;
    if (n == "smile") { both(MouthSmileLeft, 1.0f); both(CheekSquintLeft, 0.6f); both(EyeSquintLeft, 0.2f); return true; }
    if (n == "frown") { both(MouthFrownLeft, 0.8f); both(BrowDownLeft, 0.6f); w[MouthShrugLower] += s * 0.3f; return true; }
    if (n == "browsup") { w[BrowInnerUp] += s * 0.9f; both(BrowOuterUpLeft, 0.8f); both(EyeWideLeft, 0.3f); return true; }
    if (n == "blink") { both(EyeBlinkLeft, 1.0f); return true; }
    if (n == "ah") { w[JawOpen] += s * 0.55f; both(MouthLowerDownLeft, 0.35f); both(MouthUpperUpLeft, 0.15f); return true; }
    if (n == "oo") { w[MouthFunnel] += s * 0.65f; w[MouthPucker] += s * 0.55f; w[JawOpen] += s * 0.12f; return true; }
    if (n == "ee") { both(MouthStretchLeft, 0.8f); both(MouthSmileLeft, 0.45f); w[JawOpen] += s * 0.1f; return true; }
    if (n == "mm") { both(MouthPressLeft, 0.6f); w[MouthClose] += s * 0.15f; w[JawOpen] += s * 0.15f; return true; }
    if (n == "fv") { w[MouthRollLower] += s * 0.75f; both(MouthUpperUpLeft, 0.25f); w[JawOpen] += s * 0.08f; return true; }
    return false;
}

// "<name>[:<weight>]+..." into w
bool named_weights(const std::string& spec, float w[kWeights]) {
    bool any = false;
    size_t at = 0;
    while (at <= spec.size()) {
        const size_t end = std::min(spec.find('+', at), spec.size());
        std::string one = spec.substr(at, end - at);
        at = end + 1;
        if (one.empty()) continue;
        float s = 1.0f;
        if (const size_t c = one.find(':'); c != std::string::npos) { s = float(std::atof(one.c_str() + c + 1)); one = one.substr(0, c); }
        if (const int k = key_index(one); k >= 0) { w[k] += s; any = true; }
        else if (pose_weights(one, s, w) || viseme_weights(one, s, w)) any = true;
        else log::warnf("[face] VIBE_FACE_TEST: unknown shape '%s'", one.c_str());
    }
    return any;
}

const char* kDefaultTalk =      // ("Hello! What can I get you? A pint? Fine." - by ear, as visemes)
    "sil:0.25 E:0.08 nn:0.06 O:0.2 sil:0.12 U:0.08 aa:0.12 DD:0.06 kk:0.07 aa:0.1 nn:0.06 aa:0.08 I:0.12 kk:0.06 E:0.09 DD:0.06 U:0.2 "
    "sil:0.3 E:0.06 PP:0.08 aa:0.1 I:0.1 nn:0.07 DD:0.06 sil:0.18 FF:0.11 aa:0.12 I:0.14 nn:0.08 sil:0.7";
}

void VulkanEngine::face_morph_create_output() {
    if (!face_morph_) face_morph_ = new FaceMorphState();
    FaceMorphState& F = *face_morph_;
    if (!F.out_buf) {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = sizeof(glm::vec4) * (FaceMorphState::kBindVec4 + 3ull * FaceMorphState::kMaxVerts * FaceMorphState::kSlots * kFrameOverlap);      // (the facial hair's bindings first)
        bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci, &F.out_buf, &F.out_alloc, nullptr), "face shapes output");
    }
    VkDescriptorBufferInfo bi{ F.out_buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = scene_desc_set_; w.dstBinding = FaceMorphState::kBinding;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.pBufferInfo = &bi;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
}

void VulkanEngine::face_morph_destroy_output() {
    destroy_face_morph();
    if (!face_morph_) return;
    if (face_morph_->out_buf) vmaDestroyBuffer(allocator_, face_morph_->out_buf, face_morph_->out_alloc);
    delete face_morph_;
    face_morph_ = nullptr;
}

void VulkanEngine::destroy_face_morph() {
    if (!face_morph_) return;
    FaceMorphState& F = *face_morph_;
    if (F.pipe) vkDestroyPipeline(device_, F.pipe, nullptr);
    if (F.module) vkDestroyShaderModule(device_, F.module, nullptr);
    if (F.layout) vkDestroyPipelineLayout(device_, F.layout, nullptr);
    if (F.pool) vkDestroyDescriptorPool(device_, F.pool, nullptr);
    if (F.set_layout) vkDestroyDescriptorSetLayout(device_, F.set_layout, nullptr);
    if (F.off_buf) vmaDestroyBuffer(allocator_, F.off_buf, F.off_alloc);
    if (F.ent_buf) vmaDestroyBuffer(allocator_, F.ent_buf, F.ent_alloc);
    if (F.w_buf) vmaDestroyBuffer(allocator_, F.w_buf, F.w_alloc);
    F.pipe = VK_NULL_HANDLE; F.module = VK_NULL_HANDLE; F.layout = VK_NULL_HANDLE; F.pool = VK_NULL_HANDLE; F.set_layout = VK_NULL_HANDLE;
    F.off_buf = F.ent_buf = F.w_buf = VK_NULL_HANDLE; F.w_map = nullptr;
    for (auto& h : F.heads) h = FaceMorphState::Head{};
    for (auto& b : F.beards) b = FaceMorphState::Beard{};
    F.bind_uints = 0;
    for (auto& s : F.slots) s = FaceMorphState::Slot{};
}

void VulkanEngine::init_face_morph() {
    // (cube_skin.vert reads the facial hair's table and the heads' regions by these numbers: keep in step)
    static_assert(FaceMorphState::kBindVec4 == 65536 && FaceMorphState::kMaxVerts == 12288 && FaceMorphState::kSlots * kFrameOverlap <= 16);
    static const bool kOff = std::getenv("VIBE_NO_FACE_SHAPES") != nullptr;      // VIBE_NO_FACE_SHAPES=1: no face shapes (the bones and the shader's pushes, as before 2026-12-07)
    destroy_face_morph();
    if (kOff || !people_ || !people_->ok || !face_morph_ || !face_morph_->out_buf) return;
    FaceMorphState& F = *face_morph_;
    std::vector<uint32_t> off, packed;
    auto add = [&](int h, const HeadShapes& hs) {
        const uint32_t ebase = uint32_t(packed.size() / 4);
        F.heads[h] = { uint32_t(off.size()), hs.vertex_count, true };
        for (uint32_t o : hs.offsets) off.push_back(ebase + o);
        packed.insert(packed.end(), hs.packed.begin(), hs.packed.end());
    };
    // THE METAHUMANS (stage 4): levels 0 and 1 of each identity, the shapes in a file beside the head's
    // (assets/people_mh/mh_<who>_head_lod<n>.qfm - tools/character/mh_face_shapes.py, from the person's own rig)
    int mh_heads = 0;
    for (int k = 0; k < kMhIds; ++k) {
        if (!people_->mh_ok[k]) continue;
        for (int l = 0; l < FaceMorphState::kMhLevels; ++l) {
            const SkinMesh& m = people_->mh_head[k][l];
            const std::string path = "assets/people_mh/mh_" + people_->mh_name[k] + "_head_lod" + std::to_string(l) + ".qfm";
            std::vector<uint8_t> bytes;
            if (!m.index_count || !segpack::file_or_packed_exists(path) || !segpack::read_file_or_packed(path, bytes)) continue;
            HeadShapes hs;
            std::string why;
            if (!parse_face_shapes_section(bytes.data(), bytes.size(), m.vertex_count, hs, &why) || m.vertex_count > FaceMorphState::kMaxVerts) {
                log::warnf("[face] %s: %s - no face shapes on it", path.c_str(), why.empty() ? "too many vertices" : why.c_str());
                continue;
            }
            add(FaceMorphState::mh_head_key(k, l), hs);
            ++mh_heads;
        }
    }
    for (int h = 0; h < kPeopleHeads; ++h) {
        const SkinMesh& m = people_->heads[h][0];
        if (!m.index_count) continue;
        std::string path;
        for (const char* dir : { "assets/character/", "../assets/character/" }) {
            const std::string p = std::string(dir) + "people_head_" + std::to_string(h) + ".qchar";
            if (segpack::file_or_packed_exists(p)) { path = p; break; }
        }
        std::vector<uint8_t> bytes;
        if (path.empty() || !segpack::read_file_or_packed(path, bytes)) continue;
        HeadShapes hs;
        std::string why;
        if (!parse_qchar_face_shapes(bytes.data(), bytes.size(), hs, &why)) {
            if (!why.empty()) log::warnf("[face] %s: %s - no face shapes on it", path.c_str(), why.c_str());
            continue;
        }
        if (hs.vertex_count != m.vertex_count || hs.vertex_count > FaceMorphState::kMaxVerts) {
            log::warnf("[face] %s: %u vertices in its shapes, %u in its mesh (at most %u) - no face shapes on it", path.c_str(), hs.vertex_count, m.vertex_count, FaceMorphState::kMaxVerts);
            continue;
        }
        add(h, hs);
    }
    if (packed.empty()) { log::info("[face] no head file has face shapes (tools/character/make_people.py ... faces)"); return; }
    F.entries = packed.size() / 4;
    F.bytes = off.size() * 4 + packed.size() * 4;
    auto make = [&](VkDeviceSize size, bool mapped, VmaAllocation& alloc, void** map) {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = size;
        bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        // (mapped: written once by the CPU - in video memory the CPU can write where there is such, read by the pass)
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        (void)mapped;
        VmaAllocationInfo info{};
        VkBuffer b = VK_NULL_HANDLE;
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci, &b, &alloc, &info), "face shapes buffer");
        if (map) *map = info.pMappedData;
        return b;
    };
    // The shapes themselves: in video memory, copied there once through a staging buffer (2026-12-08, MetaHuman faces:
    // 48 MB of them left the mapped kind in memory the GPU reads over the bus - the pass took 0.3 - 0.6 ms, not 0.02).
    auto upload = [&](const std::vector<uint32_t>& src, VmaAllocation& alloc) {
        const VkDeviceSize size = src.size() * 4;
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = size;
        bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        VkBuffer dst = VK_NULL_HANDLE;
        vk_check(vmaCreateBuffer(allocator_, &bci, &aci, &dst, &alloc, nullptr), "face shapes buffer");
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo sci{};
        sci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        sci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VkBuffer stage = VK_NULL_HANDLE;
        VmaAllocation stage_a = nullptr;
        VmaAllocationInfo info{};
        vk_check(vmaCreateBuffer(allocator_, &bci, &sci, &stage, &stage_a, &info), "face shapes staging");
        std::memcpy(info.pMappedData, src.data(), size_t(size));
        vmaFlushAllocation(allocator_, stage_a, 0, VK_WHOLE_SIZE);
        VmaAllocator al = allocator_;
        gpu_async_submit(device_, graphics_queue_, graphics_queue_family_,
            [=](VkCommandBuffer cmd) { const VkBufferCopy r{ 0, 0, size }; vkCmdCopyBuffer(cmd, stage, dst, 1, &r); },
            [al, stage, stage_a]() { vmaDestroyBuffer(al, stage, stage_a); });
        return dst;
    };
    F.off_buf = upload(off, F.off_alloc);
    F.ent_buf = upload(packed, F.ent_alloc);
    // FACIAL HAIR (stage 5): each shaped MetaHuman level's hair file's facial-hair bindings (mh_<who>_hair_lod<n>.qfb,
    // tools/character/mh_beard.py) into the start of the output buffer: [first facial vertex, one u32 a facial vertex]
    {
        std::vector<uint32_t> table;
        int beards = 0;
        for (int k = 0; k < kMhIds; ++k) {
            if (!people_->mh_ok[k]) continue;
            for (int l = 0; l < FaceMorphState::kMhLevels; ++l) {
                if (!F.heads[FaceMorphState::mh_head_key(k, l)].ok) continue;
                const SkinMesh& hair = people_->mh_hair[k][l];
                const std::string path = "assets/people_mh/mh_" + people_->mh_name[k] + "_hair_lod" + std::to_string(l) + ".qfb";
                std::vector<uint8_t> bytes;
                if (!hair.index_count || !segpack::file_or_packed_exists(path) || !segpack::read_file_or_packed(path, bytes)) continue;
                FaceBind fb;
                std::string why;
                if (!parse_face_bind(bytes.data(), bytes.size(), hair.vertex_count, people_->mh_head[k][l].vertex_count, fb, &why)) {
                    log::warnf("[face] %s: %s - the facial hair stays on the jaw", path.c_str(), why.c_str());
                    continue;
                }
                if (table.size() + 1 + fb.bind.size() > FaceMorphState::kBindUints) {
                    log::warnf("[face] %s: no room left for the facial hair's bindings (%u u32) - it stays on the jaw", path.c_str(), FaceMorphState::kBindUints);
                    continue;
                }
                F.beards[k * FaceMorphState::kMhLevels + l] = { uint32_t(table.size()), true };
                table.push_back(fb.first);
                table.insert(table.end(), fb.bind.begin(), fb.bind.end());
                ++beards;
            }
        }
        if (!table.empty()) {
            const VkDeviceSize size = table.size() * 4;
            VkBufferCreateInfo bci{};
            bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bci.size = size;
            bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            VmaAllocationCreateInfo sci{};
            sci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
            sci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
            VkBuffer stage = VK_NULL_HANDLE;
            VmaAllocation stage_a = nullptr;
            VmaAllocationInfo info{};
            vk_check(vmaCreateBuffer(allocator_, &bci, &sci, &stage, &stage_a, &info), "facial hair staging");
            std::memcpy(info.pMappedData, table.data(), size_t(size));
            vmaFlushAllocation(allocator_, stage_a, 0, VK_WHOLE_SIZE);
            VmaAllocator al = allocator_;
            const VkBuffer dst = F.out_buf;
            gpu_async_submit(device_, graphics_queue_, graphics_queue_family_,
                [=](VkCommandBuffer cmd) { const VkBufferCopy r{ 0, 0, size }; vkCmdCopyBuffer(cmd, stage, dst, 1, &r); },
                [al, stage, stage_a]() { vmaDestroyBuffer(al, stage, stage_a); });
            F.bind_uints = table.size();
            log::infof("[face] facial hair on the face shapes: %d hair levels bound, %zu u32 (%.2f MB of %.2f)", beards, table.size(),
                       double(size) / 1048576.0, double(FaceMorphState::kBindUints * 4) / 1048576.0);
        }
    }
    void* wm = nullptr;
    F.w_buf = make(sizeof(float) * kWeights * 2 * FaceMorphState::kSlots * kFrameOverlap, true, F.w_alloc, &wm);
    F.w_map = static_cast<float*>(wm);
    std::memset(F.w_map, 0, sizeof(float) * kWeights * 2 * FaceMorphState::kSlots * kFrameOverlap);

    VkDescriptorSetLayoutBinding lb[4]{};
    for (uint32_t i = 0; i < 4; ++i) {
        lb[i].binding = i;
        lb[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        lb[i].descriptorCount = 1;
        lb[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = 4;
    lci.pBindings = lb;
    vk_check(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &F.set_layout), "face shapes set layout");
    VkDescriptorPoolSize ps{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = 1;
    pci.poolSizeCount = 1;
    pci.pPoolSizes = &ps;
    vk_check(vkCreateDescriptorPool(device_, &pci, nullptr, &F.pool), "face shapes pool");
    VkDescriptorSetAllocateInfo dai{};
    dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dai.descriptorPool = F.pool;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &F.set_layout;
    vk_check(vkAllocateDescriptorSets(device_, &dai, &F.set), "face shapes set");
    VkDescriptorBufferInfo bi[4] = { { F.off_buf, 0, VK_WHOLE_SIZE }, { F.ent_buf, 0, VK_WHOLE_SIZE }, { F.w_buf, 0, VK_WHOLE_SIZE }, { F.out_buf, 0, VK_WHOLE_SIZE } };
    VkWriteDescriptorSet w[4]{};
    for (uint32_t i = 0; i < 4; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = F.set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[i].pBufferInfo = &bi[i];
    }
    vkUpdateDescriptorSets(device_, 4, w, 0, nullptr);
    VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, 20 };
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &F.set_layout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pcr;
    vk_check(vkCreatePipelineLayout(device_, &pli, nullptr, &F.layout), "face shapes layout");
    F.module = vkpipe::load_shader_module(device_, std::string(VIBE_SHADER_DIR) + "/face_morph.comp.spv");
    if (!F.module) { log::warn("[face] face_morph.comp.spv missing: no face shapes"); destroy_face_morph(); return; }
    VkComputePipelineCreateInfo cci{};
    cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cci.stage.module = F.module;
    cci.stage.pName = "main";
    cci.layout = F.layout;
    vk_check(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &cci, nullptr, &F.pipe), "face shapes pipeline");
    int n = 0;
    for (const auto& h : F.heads) n += h.ok ? 1 : 0;
    log::infof("[face] face shapes on %d heads (%d of them MetaHumans' levels 0 / 1): %zu deltas, %.1f MB on the GPU (+ %.1f MB output), up to %u faces a frame",
               n, mh_heads, F.entries, double(F.bytes) / 1048576.0, double(sizeof(glm::vec4) * (FaceMorphState::kBindVec4 + 3ull * FaceMorphState::kMaxVerts * FaceMorphState::kSlots * kFrameOverlap)) / 1048576.0,
               FaceMorphState::kSlots);
}

float VulkanEngine::face_morph_gp_w(uint32_t id, const SkinMesh* drawn) const {
    if (!face_morph_ || !id || !drawn || !people_) return 0.0f;
    for (uint32_t s = 0; s < FaceMorphState::kSlots; ++s) {
        const FaceMorphState::Slot& S = face_morph_->slots[s];
        if (S.id != id || S.head < 0) continue;
        // (only the very mesh the shapes were made for: an old head's level 0, a MetaHuman's level 0 or 1)
        const int h = S.head, hm = h - kPeopleHeads;
        const SkinMesh* mesh = h < kPeopleHeads ? &people_->heads[h][0]
                                                : &people_->mh_head[hm / FaceMorphState::kMhLevels][hm % FaceMorphState::kMhLevels];
        if (mesh == drawn) return S.gp_w;
        if (h < kPeopleHeads || S.gp_w == 0.0f) return 0.0f;
        // (a MetaHuman's facial hair: the hair file of the very level its head was shaped at, when it has bindings)
        const int m = S.head - kPeopleHeads;
        const FaceMorphState::Beard& B = face_morph_->beards[m];
        // (... or an outfit's hair under a hat: the same vertices in the same order, fewer triangles - state/people.h mh_hat_hair)
        bool its_hair = &people_->mh_hair[m / FaceMorphState::kMhLevels][m % FaceMorphState::kMhLevels] == drawn;
        for (int o = 0; o < mhp::kMaxOutfits && !its_hair; ++o) its_hair = &people_->mh_hat_hair[m / FaceMorphState::kMhLevels][o][m % FaceMorphState::kMhLevels] == drawn;
        if (!B.ok || !its_hair) return 0.0f;
        const uint32_t region = uint32_t(frame_number_ % kFrameOverlap) * FaceMorphState::kSlots + s;
        return FaceMorphState::kHairFlag + float(region + 16u * B.table);
    }
    return 0.0f;
}

bool VulkanEngine::face_morph_drives(uint32_t id) const {
    if (!face_morph_ || !face_morph_->pipe || !id) return false;
    for (const auto& s : face_morph_->slots) if (s.id == id) return true;
    return false;
}

void VulkanEngine::face_morph_dispatch(VkCommandBuffer cmd) {
    if (!face_morph_ || !face_morph_->pipe || !people_ || !people_->ok) return;
    FaceMorphState& F = *face_morph_;
    for (auto& s : F.slots) s.gp_w = 0.0f;
    // ---- who: the nearest people drawn with a full-detail head that has shapes
    struct Cand { float d2; const MpAvatar* a; int head; uint32_t id; };
    Cand cand[48];
    int nc = 0;
    const glm::vec3 eye = current_frame_view_.eye_pos;
    // THE PLAYER'S OWN HEAD IN A TALK (2026-12-10: he speaks his lines - people/talk.cpp "THE PLAYER SPEAKS"): his body
    // is drawn whole then (tps.cpp), on a MetaHuman build its head has shapes as any other's - it takes a slot first
    // (id kOwnFaceId: its avatar has none), whoever else is near.
    float own_w[kWeights] = {};
    const bool own = tps_ && tps_->on && tps_->av.drawn && tps_->av.palette >= 0 && ::talk_face_own(own_w);
    if (own) {
        const MpAvatar& a = tps_->av;
        if (const int mh = mh_of_build(int(a.build)); mh >= 0 && people_->mh_ok[mh] && a.mesh_lod >= 0 && a.mesh_lod < FaceMorphState::kMhLevels)
            if (const int h = FaceMorphState::mh_head_key(mh, a.mesh_lod); F.heads[h].ok) cand[nc++] = { -1.0f, &a, h, kOwnFaceId };
    }
    for (const MpAvatar& a : npc_bodies_) {
        if (!a.id || !a.drawn || !a.person || a.palette < 0 || nc >= int(std::size(cand))) continue;
        int h = -1;
        if (const int mh = mh_of_build(int(a.build)); mh >= 0 && people_->mh_ok[mh]) {      // (a MetaHuman: its own head, levels 0 and 1)
            if (a.mesh_lod < 0 || a.mesh_lod >= FaceMorphState::kMhLevels) continue;
            h = FaceMorphState::mh_head_key(mh, a.mesh_lod);
        } else {
            if (a.mesh_lod != 0) continue;
            h = people_look(a.person, a.dress).head;
            if (h < 0 || h >= kPeopleHeads) continue;
        }
        if (!F.heads[h].ok) continue;
        const glm::vec3 d = a.eye - eye;
        cand[nc++] = { glm::dot(d, d), &a, h, a.id };
    }
    std::sort(cand, cand + nc, [](const Cand& x, const Cand& y) { return x.d2 < y.d2; });
    nc = std::min(nc, int(FaceMorphState::kSlots));
    // (a face keeps its slot while it stays among the nearest: its last frame's weights are there for the motion vectors)
    bool keep[FaceMorphState::kSlots] = {};
    int slot_of[FaceMorphState::kSlots];
    for (int c = 0; c < nc; ++c) {
        slot_of[c] = -1;
        for (uint32_t s = 0; s < FaceMorphState::kSlots; ++s)
            if (F.slots[s].id == cand[c].id && F.slots[s].head == cand[c].head) { slot_of[c] = int(s); keep[s] = true; }
    }
    for (int c = 0; c < nc; ++c) {
        if (slot_of[c] >= 0) continue;
        for (uint32_t s = 0; s < FaceMorphState::kSlots; ++s)
            if (!keep[s]) { keep[s] = true; slot_of[c] = int(s); F.slots[s] = FaceMorphState::Slot{}; F.slots[s].id = 0; break; }
    }
    for (uint32_t s = 0; s < FaceMorphState::kSlots; ++s) if (!keep[s]) F.slots[s] = FaceMorphState::Slot{};
    F.nearest_id = 0u;      // (the test hooks' face: the nearest of the NPC world's, not the player's own)
    for (int c = nc - 1; c >= 0; --c) if (cand[c].id != kOwnFaceId) F.nearest_id = cand[c].id;

    // ---- the test hooks' weights for the nearest face
    static const char* kTest = std::getenv("VIBE_FACE_TEST");      // VIBE_FACE_TEST=<face unit|viseme|pose>[:<w>][+...] | cycle[:<frames>] | seq:<frames>:<a>,<b>,...: the nearest shaped face held in that shape (people/face_morph.cpp)
    static const char* kTalk = std::getenv("VIBE_FACE_TALK");      // VIBE_FACE_TALK=1 | "<viseme>:<s> ...": the nearest shaped face speaks a line of visemes, round and round (people/face_morph.cpp)
    float test_w[kWeights] = {};
    bool test_on = false;
    if (kTest && nc > 0) {
        const std::string t(kTest);
        if (t.rfind("cycle", 0) == 0) {
            const int every = t.size() > 6 ? std::max(std::atoi(t.c_str() + 6), 1) : 90;
            const int k = int(frame_number_ / uint64_t(every)) % kFaceUnitKeys;
            test_w[k] = 1.0f;
            if (frame_number_ % uint64_t(every) == 0) log::infof("[face] cycle: %s", kKeyNames[k]);
        } else if (t.rfind("seq:", 0) == 0) {
            const int every = std::max(std::atoi(t.c_str() + 4), 1);
            const size_t c2 = t.find(':', 4);
            std::vector<std::string> names;
            for (size_t at = c2 == std::string::npos ? t.size() : c2 + 1; at < t.size();) {
                const size_t e = std::min(t.find(',', at), t.size());
                names.push_back(t.substr(at, e - at));
                at = e + 1;
            }
            if (!names.empty()) {
                // (shape k is held through the frames up to the picture N - every * (n - 1 - k): VIBE_SHOT_SEQ=<every>,<n - 1>)
                const int64_t N = opts_.screenshot_after_frames, n = int64_t(names.size());
                const int64_t back = (N - int64_t(frame_number_) + every - 1) / every;
                const int k = int(std::clamp<int64_t>(n - 1 - back, 0, n - 1));
                named_weights(names[size_t(k)], test_w);
                static int said = -1;
                if (k != said) { said = k; log::infof("[face] seq: %s from frame %llu", names[size_t(k)].c_str(), static_cast<unsigned long long>(frame_number_)); }
            }
        } else named_weights(t, test_w);
        test_on = true;
    }
    if (kTalk && nc > 0) {
        if (F.talk.empty()) F.talk = parse_viseme_track(std::strcmp(kTalk, "1") == 0 ? kDefaultTalk : kTalk);
        if (F.test_start == ~uint64_t(0)) F.test_start = frame_number_;
        float len = 0.0f;
        for (const VisemeKey& k : F.talk) len = std::max(len, k.t0 + k.dur);
        const float t = std::fmod(float(frame_number_ - F.test_start) / 60.0f, std::max(len, 0.1f));
        track_weights(F.talk, t, test_w);
        test_on = true;
    }
    static const char* kCurve = std::getenv("VIBE_FACE_CURVE");    // VIBE_FACE_CURVE=<file.face>[,<from frame>]: the nearest shaped face plays a recorded line's face curve (assets/voice/...), round and round, 0.5 s apart, from that frame (a video in step with the line's .ogg) (people/face_morph.cpp)
    if (kCurve && nc > 0) {
        static FaceCurve curve;
        static bool read = false;
        static std::string file;
        static long long from = -1;
        if (!read) {
            read = true;
            file = kCurve;
            if (const size_t c = file.rfind(','); c != std::string::npos) { from = std::atoll(file.c_str() + c + 1); file.resize(c); }
            std::vector<uint8_t> bytes;
            std::string err;
            if (!segpack::read_file_or_packed(file, bytes) ||
                !parse_face_curve(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), curve, err))
                log::warnf("[face] VIBE_FACE_CURVE %s: %s", kCurve, err.empty() ? "not read" : err.c_str());
            else log::infof("[face] VIBE_FACE_CURVE %s: %d frames, %.2f s", kCurve, curve.frames(), double(curve.seconds()));
        }
        if (!curve.empty()) {
            if (F.test_start == ~uint64_t(0)) F.test_start = from >= 0 ? uint64_t(from) : frame_number_;
            if (frame_number_ >= F.test_start) curve.add(std::fmod(float(frame_number_ - F.test_start) / 60.0f, curve.seconds() + 0.5f), test_w);
            test_on = true;
        }
    }

    // (the bartender's MetaHuman - the identity of place "bartender", nadia: her talk is tuned on her face alone, 2026-12-08)
    auto bartender_head = [&](int head) {
        const int m = head - kPeopleHeads;
        return m >= 0 && (people_->mh_rig[m / FaceMorphState::kMhLevels].places & mhp::kBartender) != 0u;
    };
    // ---- the weights, this frame's region
    const uint32_t fslot = uint32_t(frame_number_ % kFrameOverlap);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, F.pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, F.layout, 0, 1, &F.set, 0, nullptr);
    int shaped = 0;
    for (int c = 0; c < nc; ++c) {
        const int s = slot_of[c];
        if (s < 0) continue;
        FaceMorphState::Slot& S = F.slots[s];
        const MpAvatar& a = *cand[c].a;
        const uint32_t fid = cand[c].id;
        const bool fresh = S.id != fid;
        float w[kWeights] = {};
        if (fid == kOwnFaceId) std::memcpy(w, own_w, sizeof(w));      // (the player's own: his line, blinks - shaped in talk.cpp)
        else if (test_on && fid == F.nearest_id) std::memcpy(w, test_w, sizeof(w));
        else {
            emotion_weights(a.face, w);
            float t[kWeights] = {};
            ::talk_face_add(a.person, t);      // (people/talk.cpp: a recorded line's face, for the person talked to)
            if (bartender_head(cand[c].head)) talk_gain_mh(t);      // (her MetaHuman shapes: the mouth lifted - face_curve.h; tuned on nadia alone)
            for (int k = 0; k < kWeights; ++k) w[k] += t[k];
        }
        for (float& x : w) x = std::clamp(x, 0.0f, 1.0f);
        pair_weights(w);                   // (the pair correctives: products of two units - MetaHumans)
        if (fresh) std::memcpy(S.w_prev, w, sizeof(w));
        else std::memcpy(S.w_prev, S.w, sizeof(w));
        std::memcpy(S.w, w, sizeof(w));
        S.id = fid; S.head = cand[c].head;
        const uint32_t region = fslot * FaceMorphState::kSlots + uint32_t(s);
        float* dst = F.w_map + size_t(region) * kWeights * 2;
        std::memcpy(dst, S.w, sizeof(S.w));
        std::memcpy(dst + kWeights, S.w_prev, sizeof(S.w_prev));
        const FaceMorphState::Head& H = F.heads[S.head];
        const uint32_t out_base = FaceMorphState::kBindVec4 + region * FaceMorphState::kMaxVerts * 3u;
        // (the normal deltas in full for every head: since the recook a face unit turns a skin normal by 20 degrees at most -
        //  mh_face_shapes.py TURN_MOST; the bartender's special case of 2026-12-08, normals left out, went with it)
        struct { uint32_t vbase, count, out_base, wbase; float scale; } pc{ H.vbase, H.vcount, out_base, region * uint32_t(kWeights) * 2u, body_scale_ };
        vkCmdPushConstants(cmd, F.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatch(cmd, (H.vcount + 63u) / 64u, 1, 1);
        S.gp_w = float(out_base + 1u);
        ++shaped;
    }
    vmaFlushAllocation(allocator_, F.w_alloc, 0, VK_WHOLE_SIZE);
    if (shaped) {   // the deltas are written before the vertex shaders read them
        VkMemoryBarrier2 mb{};
        mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
        mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cmd, &dep);
    }
    if (static const bool kLog = std::getenv("VIBE_LOG_FACE") != nullptr; kLog && frame_number_ % 60 == 0) {      // VIBE_LOG_FACE=1: once a second the shaped faces, their weights, the pass's GPU time (people/face_morph.cpp)
        float ms = -1.0f;
        for (uint32_t k = 0; k < prof_ema_count_; ++k) if (prof_ema_[k].name && std::strcmp(prof_ema_[k].name, "face_morph") == 0) ms = prof_ema_[k].ms;
        std::string line;
        for (const auto& S : F.slots) {
            if (!S.id || S.gp_w == 0.0f) continue;
            float sum = 0.0f; int top = 0;
            for (int k = 0; k < kWeights; ++k) { sum += S.w[k]; if (S.w[k] > S.w[top]) top = k; }
            char b[96];
            std::snprintf(b, sizeof(b), " [id %u head %d sum %.2f top %s %.2f]", S.id, S.head, double(sum), top < kFaceUnitKeys ? kKeyNames[top] : "-", double(S.w[top]));
            line += b;
        }
        log::infof("[face] %d shaped, GPU %.4f ms%s", shaped, double(ms), line.c_str());
    }
}

}  // namespace vibe
