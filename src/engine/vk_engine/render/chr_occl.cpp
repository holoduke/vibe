// People's occlusion (docs/ARCHITECTURE.md "People: occlusion").
//
// The NPC bodies (npc_world.cpp) and the other players (multiplayer.cpp) were culled only by the
// animation level of detail's frustum test (npc_pose / mp_pose_avatars: off screen = level 3, not
// posed, not drawn): somebody in the view but behind a building or a hill was posed at full rate
// and skinned in the colour pass all the same. The reference game runs its characters through the
// same frustum + last-frame Hi-Z test as everything else.
//
// Now, once per frame after the mesh parts' cull (the same pyramids):
//   CPU  - every body that will be drawn this frame gets a slot: its box in the world (a generous
//          box round the skeleton's frame, this frame's AND last frame's place - so its own old
//          surface in last frame's depth cannot hide it).
//   GPU  - chr_occl.comp tests the box (planes, hiz_test.glsl) and writes 1 / 0 into the
//          instanceCount of the body's four draw commands, and into a word the CPU reads back.
//   draw - draw_player_body draws each of the body's meshes with vkCmdDrawIndexedIndirect on its
//          slot's command (the CPU fills the rest of the command while recording; the GPU, which
//          runs later, sets the count), so a hidden body costs no vertex work, this same frame.
//   CPU, later - the read-back (when the frame slot comes round again, its fence waited for) says
//          who was hidden; an NPC hidden for two results in a row is posed at most at animation
//          level 2 (twice a second, every other frame; chr_occl_hidden in npc_pose). It keeps a
//          pose (palette): its shadows (clutter_shadow.cpp, body_rt.cpp) and the simulation are
//          as before, and when it comes out it is drawn at once (the GPU test is this frame's).
//
// Not tested (drawn as before): the player's own body, the dying and the fallen (their palette
// moves the body away from its frame), anybody within 4 m of the eye. The shadow passes do not
// use this test.
//
// Switches: VIBE_NO_CHR_OCCL=1 (all of it off), VIBE_LOG_CHR_OCCL=1 (every 2 s: bodies tested,
// seen, out of the view, hidden - means over the interval - and the NPCs posed lower for it).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/chr_occl.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_pipelines.h"
#include "engine/frustum.h"
#include "engine/log.h"
#include "engine/cpu_prof.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>

namespace vibe {

namespace {
const bool kOff = std::getenv("VIBE_NO_CHR_OCCL") != nullptr;
constexpr float kNear = 4.0f;           // no occlusion test within this distance of the eye (m)

VkBuffer co_buffer(VmaAllocator a, VkDeviceSize size, VkBufferUsageFlags usage, VmaAllocationCreateFlags host,
                   VmaAllocation& alloc, void** mapped) {
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = usage;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = host;
    VkBuffer b = VK_NULL_HANDLE;
    VmaAllocationInfo ai{};
    vk_check(vmaCreateBuffer(a, &bci, &aci, &b, &alloc, &ai), "chr occl buffer");
    if (mapped) *mapped = ai.pMappedData;
    return b;
}

// A body's box: round its frame (feet at the origin), this frame and last - wide enough for the arms,
// a seated body's legs, a lean out of a car window, any build (player_body.cpp people_look scales it).
void body_box(const glm::mat4& m, const glm::mat4& prev, glm::vec3& lo, glm::vec3& hi) {
    const glm::vec3 l(-1.15f, -0.6f, -1.15f), h(1.15f, 2.35f, 1.15f);
    lo = glm::vec3(1e30f); hi = glm::vec3(-1e30f);
    for (const glm::mat4* M : { &m, &prev })
        for (int k = 0; k < 8; ++k) {
            const glm::vec3 p((k & 1) ? h.x : l.x, (k & 2) ? h.y : l.y, (k & 4) ? h.z : l.z);
            const glm::vec3 w = glm::vec3(*M * glm::vec4(p, 1.0f));
            lo = glm::min(lo, w); hi = glm::max(hi, w);
        }
}
}  // namespace

template <class CS>
static bool chr_occl_init(VkDevice dev, VmaAllocator al, CS& S) {
    const std::string sd = VIBE_SHADER_DIR;
    S.module = vkpipe::load_shader_module(dev, sd + "/chr_occl.comp.spv");
    if (!S.module) return false;
    VkDescriptorSetLayoutBinding b[3]{};
    for (uint32_t i = 0; i < 3; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = 3; lci.pBindings = b;
    vk_check(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &S.set_layout), "chr occl set layout");
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kFrameOverlap }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kFrameOverlap } };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = kFrameOverlap; pci.poolSizeCount = 2; pci.pPoolSizes = ps;
    vk_check(vkCreateDescriptorPool(dev, &pci, nullptr, &S.pool), "chr occl pool");
    for (auto& F : S.fr) {
        F.boxes = co_buffer(al, sizeof(glm::vec4) * 2 * CS::kCap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, F.boxes_alloc, &F.boxes_map);
        void* io = nullptr;
        // (the CPU writes the commands while recording and reads the results back: host memory)
        F.io = co_buffer(al, CS::kIoSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                         VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, F.io_alloc, &io);
        F.io_map = static_cast<uint32_t*>(io);
        if (!F.boxes_map || !F.io_map) return false;
        std::memset(F.io_map, 0, size_t(CS::kIoSize));
        VkDescriptorSetAllocateInfo dai{};
        dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dai.descriptorPool = S.pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &S.set_layout;
        vk_check(vkAllocateDescriptorSets(dev, &dai, &F.set), "chr occl set");
        VkDescriptorBufferInfo bi[2] = { { F.boxes, 0, VK_WHOLE_SIZE }, { F.io, 0, VK_WHOLE_SIZE } };
        VkWriteDescriptorSet w[2]{};
        for (uint32_t i = 0; i < 2; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = F.set; w[i].dstBinding = i; w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[i].pBufferInfo = &bi[i];
        }
        vkUpdateDescriptorSets(dev, 2, w, 0, nullptr);
    }
    VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(glm::vec4) * 12 };
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1; pli.pSetLayouts = &S.set_layout;
    pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    vk_check(vkCreatePipelineLayout(dev, &pli, nullptr, &S.layout), "chr occl layout");
    VkComputePipelineCreateInfo cci{};
    cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cci.stage.module = S.module;
    cci.stage.pName = "main";
    cci.layout = S.layout;
    vk_check(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cci, nullptr, &S.pipeline), "chr occl pipeline");
    return true;
}

void VulkanEngine::destroy_chr_occl() {
    if (!chrocc_) return;
    ChrOcclState& S = *chrocc_;
    for (auto& F : S.fr) {
        if (F.boxes) vmaDestroyBuffer(allocator_, F.boxes, F.boxes_alloc);
        if (F.io) vmaDestroyBuffer(allocator_, F.io, F.io_alloc);
    }
    if (S.pipeline) vkDestroyPipeline(device_, S.pipeline, nullptr);
    if (S.layout) vkDestroyPipelineLayout(device_, S.layout, nullptr);
    if (S.module) vkDestroyShaderModule(device_, S.module, nullptr);
    if (S.pool) vkDestroyDescriptorPool(device_, S.pool, nullptr);
    if (S.set_layout) vkDestroyDescriptorSetLayout(device_, S.set_layout, nullptr);
    delete chrocc_;
    chrocc_ = nullptr;
}

// Each frame after cull_mesh_parts (the pyramids are built; the bodies were posed in
// pose_characters_for_frame, so `drawn`, `model` and `prev_model` are this frame's).
void VulkanEngine::cull_characters(VkCommandBuffer cmd) {
    if (kOff) return;
    if (!chrocc_) chrocc_ = new ChrOcclState();
    ChrOcclState& S = *chrocc_;
    if (!S.inited && !S.failed) {
        S.inited = true;
        if (!chr_occl_init(device_, allocator_, S)) {
            S.failed = true;
            log::warnf("[chr-occl] could not set up (shader missing?): people drawn without the occlusion test");
        }
    }
    S.n = 0;
    if (S.failed || !veg_hiz_arr_view_ || !veg_hiz_sampler_) return;
    ChrOcclState::PerFrame& F = S.fr[frame_number_ % kFrameOverlap];
    CPU_SCOPE("+chr-occl");

    // ---- What this slot's last use found (its fence was waited for) ----
    static const bool lg = std::getenv("VIBE_LOG_CHR_OCCL") != nullptr;
    if (F.written) {
        vmaInvalidateAllocation(allocator_, F.io_alloc, 0, VkDeviceSize(16 + ChrOcclState::kCap) * 4);
        for (uint32_t i = 0; i < F.n; ++i) {
            const uint32_t key = F.key[i];
            if (F.io_map[16 + i] == 0u) {
                ChrOcclState::Hidden& h = S.hidden[key];
                h.run = std::min(h.run + 1u, 1000u);
                h.frame = frame_number_;
            } else S.hidden.erase(key);
        }
        S.sum_in += F.io_map[0]; S.sum_seen += F.io_map[1]; S.sum_out += F.io_map[2]; S.sum_hidden += F.io_map[3];
        ++S.sum_frames;
        // (keys not heard of for a while: gone)
        if (frame_number_ % 64 == 0)
            for (auto it = S.hidden.begin(); it != S.hidden.end();) it = (it->second.frame + 16 < frame_number_) ? S.hidden.erase(it) : std::next(it);
    }
    if (lg && frame_number_ % 120 == 0 && S.sum_frames > 0) {
        int lowered = 0;
        for (const MpAvatar& a : npc_bodies_) if (a.id && a.drawn && chr_occl_hidden(a.id)) ++lowered;
        const double f = double(S.sum_frames);
        log::infof("[chr-occl] a frame (mean of %llu): %.1f bodies tested, %.1f seen, %.1f out of the view, %.1f hidden; NPCs posed at level 2 for being hidden now: %d",
                   static_cast<unsigned long long>(S.sum_frames), double(S.sum_in) / f, double(S.sum_seen) / f, double(S.sum_out) / f, double(S.sum_hidden) / f, lowered);
        S.sum_in = S.sum_seen = S.sum_out = S.sum_hidden = S.sum_frames = 0;
    }

    // ---- This frame's bodies ----
    auto* box = static_cast<glm::vec4*>(F.boxes_map);
    uint32_t n = 0;
    auto add = [&](const MpAvatar& a, uint32_t key) {
        if (n >= ChrOcclState::kCap) return;
        glm::vec3 lo, hi;
        body_box(a.model, a.prev_model, lo, hi);
        box[n * 2] = glm::vec4(lo, 0.0f);
        box[n * 2 + 1] = glm::vec4(hi, 0.0f);
        S.who[n] = &a;
        F.key[n] = key;
        ++n;
    };
    if (net_ && mp_)
        for (const MpAvatar& a : mp_->avatars)
            if (a.id && a.drawn && !a.corpse) add(a, 0x80000000u | a.id);
    for (const MpAvatar& a : npc_bodies_)
        if (a.id && a.drawn && !a.corpse) add(a, a.id);
    F.n = n;
    F.written = n > 0;
    if (n == 0) return;
    vmaFlushAllocation(allocator_, F.boxes_alloc, 0, VkDeviceSize(n) * 2 * sizeof(glm::vec4));
    // Counters to zero and every command's instance count to 1 (the draws fill the rest; a slot
    // whose body is not drawn after all keeps 0 indices).
    std::memset(F.io_map, 0, 16 * 4);
    for (uint32_t i = 0; i < n * 4; ++i) {
        uint32_t* c = F.io_map + ChrOcclState::kCmdFirst + i * 5;
        c[0] = 0u; c[1] = 1u; c[2] = 0u; c[3] = 0u; c[4] = 0u;
    }

    // (the set's pyramid: re-made when the window size changes - this frame slot's set is not in use now)
    if (F.hiz_bound != veg_hiz_arr_view_) {
        VkDescriptorImageInfo ii{ veg_hiz_sampler_, veg_hiz_arr_view_, VK_IMAGE_LAYOUT_GENERAL };
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = F.set; w.dstBinding = 2; w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
        F.hiz_bound = veg_hiz_arr_view_;
    }
    const FrameView& fv = current_frame_view_;
    struct { glm::vec4 planes[6]; glm::vec4 cam; glm::vec4 params; glm::mat4 prev_vp; } pc{};
    for (int i = 0; i < 6; ++i) pc.planes[i] = fv.frustum.planes[i];
    pc.cam = glm::vec4(fv.eye_pos, kNear);
    pc.params = glm::vec4(float(n), occl_mode_, float(ChrOcclState::kCmdFirst), 0.0f);
    pc.prev_vp = veg_cull_prev_vp_;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 1, &F.set, 0, nullptr);
    vkCmdPushConstants(cmd, S.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(cmd, (n + 63) / 64, 1, 1);
    VkMemoryBarrier2 mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;
    mb.dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);
    S.n = n;
    S.stamp = frame_number_;
}

// draw_player_body: mesh k (0 body, 1 head, 2 / 3 hair and headgear) of `who` - drawn from its slot's
// command when it has one this frame (the GPU set its instance count). False: draw it directly.
bool VulkanEngine::chr_occl_draw(VkCommandBuffer cmd, const void* who, uint32_t k, uint32_t index_count) {
    if (!chrocc_ || chrocc_->stamp != frame_number_ || k > 3 || !who) return false;
    ChrOcclState& S = *chrocc_;
    uint32_t slot = 0;
    while (slot < S.n && S.who[slot] != who) ++slot;
    if (slot >= S.n) return false;
    ChrOcclState::PerFrame& F = S.fr[frame_number_ % kFrameOverlap];
    const uint32_t first = ChrOcclState::kCmdFirst + (slot * 4 + k) * 5;
    F.io_map[first] = index_count;          // (instanceCount [first + 1]: the GPU's; firstIndex, vertexOffset, firstInstance 0)
    vmaFlushAllocation(allocator_, F.io_alloc, VkDeviceSize(first) * 4, 20);
    vkCmdDrawIndexedIndirect(cmd, F.io, VkDeviceSize(first) * 4, 1, sizeof(VkDrawIndexedIndirectCommand));
    return true;
}

// npc_pose: was this NPC body (its id) hidden in the last two results read back?
bool VulkanEngine::chr_occl_hidden(uint32_t key) const {
    if (kOff || !chrocc_) return false;
    auto it = chrocc_->hidden.find(key);
    return it != chrocc_->hidden.end() && it->second.run >= 2 && it->second.frame + 8 >= frame_number_;
}

}  // namespace vibe
