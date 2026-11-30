// GPU visibility of the mesh parts (docs/ARCHITECTURE.md "Mesh parts on the GPU").
//
// The mesh parts - castle, sites, highway stretches, rock formations, the station, the
// airfield, the mart's goods, the cars, the bus: everything mesh_parts_now() lists and
// draw_castle_meshes() draws - were culled by the CPU against the view frustum only, and
// every part in the frustum was drawn whole-or-at-its-level in the depth pre-pass and the colour
// pass, however hidden behind a hill or a building.
//
// Now, once per frame after the vegetation's cull (same depth pyramid, last frame's):
//   CPU  - the parts in the frustum that draw_castle_meshes would draw from one plain index
//          list (not glass, not the clustered ones) get a slot; their box, index ranges of the
//          levels made beforehand and flags go into this frame's input buffer.
//   GPU  - mesh_part_cull.comp writes one VkDrawIndexedIndirectCommand per slot: instance
//          count 0/1 (frustum, too small, far small-object cut, last frame's Hi-Z) and the
//          level's index range.
//   draw - draw_castle_meshes keeps its order, pipelines and push constants; for a part with a
//          slot it calls vkCmdDrawIndexedIndirect on that command (part_cull_draw). The depth
//          pre-pass and the colour pass read the SAME command, so they agree (depth EQUAL).
//          The sun's shadow map stays on the CPU path (its own view).
//
// Switches: VIBE_NO_PART_CULL=1 (all from the CPU as before), VIBE_NO_PART_OCCL=1 (no Hi-Z
// test), VIBE_NO_PART_LOD=1 (the GPU path draws whole meshes; VIBE_NO_MESH_LOD=1 switches the
// levels off everywhere), VIBE_NO_PART_FARCUT=1, VIBE_LOG_PART_CULL=1 (every 2 s: parts in,
// drawn, dropped by which test, by level, triangles).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/mesh_part_cull.h"
#include "engine/vk_engine/state/static_clusters.h"
#include "engine/vk_pipelines.h"
#include "engine/log.h"
#include "engine/cpu_prof.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>

namespace vibe {

namespace {
VkBuffer pc_buffer(VmaAllocator a, VkDeviceSize size, VkBufferUsageFlags usage, VmaAllocationCreateFlags host,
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
    vk_check(vmaCreateBuffer(a, &bci, &aci, &b, &alloc, &ai), "part cull buffer");
    if (mapped) *mapped = ai.pMappedData;
    return b;
}
}  // namespace

// (a template: the state's type is private to VulkanEngine, named only by its members)
template <class PS>
static bool part_cull_init(VkDevice dev, VmaAllocator al, PS& S) {
    const std::string sd = VIBE_SHADER_DIR;
    S.module = vkpipe::load_shader_module(dev, sd + "/mesh_part_cull.comp.spv");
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
    vk_check(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &S.set_layout), "part cull set layout");
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kFrameOverlap }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kFrameOverlap } };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = kFrameOverlap; pci.poolSizeCount = 2; pci.pPoolSizes = ps;
    vk_check(vkCreateDescriptorPool(dev, &pci, nullptr, &S.pool), "part cull pool");
    for (auto& F : S.fr) {
        F.in = pc_buffer(al, sizeof(PS::PartIn) * PS::kCap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                         VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, F.in_alloc, &F.in_map);
        F.cmd = pc_buffer(al, 64 + VkDeviceSize(PS::kCap) * sizeof(VkDrawIndexedIndirectCommand),
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                          VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0, F.cmd_alloc, nullptr);
        F.rb = pc_buffer(al, 64, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                         VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, F.rb_alloc, &F.rb_map);
        if (!F.in_map || !F.rb_map) return false;
        VkDescriptorSetAllocateInfo dai{};
        dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dai.descriptorPool = S.pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &S.set_layout;
        vk_check(vkAllocateDescriptorSets(dev, &dai, &F.set), "part cull set");
        VkDescriptorBufferInfo bi[2] = { { F.in, 0, VK_WHOLE_SIZE }, { F.cmd, 0, VK_WHOLE_SIZE } };
        VkWriteDescriptorSet w[2]{};
        for (uint32_t i = 0; i < 2; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = F.set; w[i].dstBinding = i; w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[i].pBufferInfo = &bi[i];
        }
        vkUpdateDescriptorSets(dev, 2, w, 0, nullptr);
    }
    VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(glm::vec4) * 13 };
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1; pli.pSetLayouts = &S.set_layout;
    pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    vk_check(vkCreatePipelineLayout(dev, &pli, nullptr, &S.layout), "part cull layout");
    VkComputePipelineCreateInfo cci{};
    cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cci.stage.module = S.module;
    cci.stage.pName = "main";
    cci.layout = S.layout;
    vk_check(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cci, nullptr, &S.pipeline), "part cull pipeline");
    return true;
}

void VulkanEngine::destroy_part_cull() {
    if (!pcull_) return;
    PartCullState& S = *pcull_;
    for (auto& F : S.fr) {
        if (F.in) vmaDestroyBuffer(allocator_, F.in, F.in_alloc);
        if (F.cmd) vmaDestroyBuffer(allocator_, F.cmd, F.cmd_alloc);
        if (F.rb) vmaDestroyBuffer(allocator_, F.rb, F.rb_alloc);
    }
    if (S.pipeline) vkDestroyPipeline(device_, S.pipeline, nullptr);
    if (S.layout) vkDestroyPipelineLayout(device_, S.layout, nullptr);
    if (S.module) vkDestroyShaderModule(device_, S.module, nullptr);
    if (S.pool) vkDestroyDescriptorPool(device_, S.pool, nullptr);
    if (S.set_layout) vkDestroyDescriptorSetLayout(device_, S.set_layout, nullptr);
    delete pcull_;
    pcull_ = nullptr;
}

// Each frame after cull_static_clusters (the depth pyramid is built by cull_vegetation, and the
// static clusters' `ready` says which parts draw their own selection).
void VulkanEngine::cull_mesh_parts(VkCommandBuffer cmd) {
    static const bool off = std::getenv("VIBE_NO_PART_CULL") != nullptr;
    if (off || castle_meshes_.empty()) return;
    if (!pcull_) {
        pcull_ = new PartCullState();
        if (!part_cull_init(device_, allocator_, *pcull_)) {
            pcull_->failed = true;
            log::warnf("[part-cull] could not set up (shader missing?): mesh parts drawn from the CPU");
        }
    }
    PartCullState& S = *pcull_;
    if (S.failed || !veg_hiz_arr_view_ || !veg_hiz_sampler_) return;
    PartCullState::PerFrame& F = S.fr[frame_number_ % kFrameOverlap];
    static const bool lg = std::getenv("VIBE_LOG_PART_CULL") != nullptr;

    // (this frame slot's last use has finished - its fence was waited for: its counters can be read)
    static uint64_t logged = ~0ull;
    if (lg && F.rb_written && frame_number_ % 120 < kFrameOverlap && logged / 120 != frame_number_ / 120) {
        logged = frame_number_;
        vmaInvalidateAllocation(allocator_, F.rb_alloc, 0, VK_WHOLE_SIZE);
        uint32_t c[16];
        std::memcpy(c, F.rb_map, sizeof(c));
        log::infof("[part-cull] %u parts tested, %u drawn (%u at level 1, %u at 2, %u at 3); dropped: %u frustum, %u too small, %u far cut, %u hidden; %u triangles instead of %u",
                   c[0], c[1], c[6], c[7], c[8], c[2], c[3], c[4], c[5], c[9], c[10]);
    }

    // Descriptor: the pyramid (re-made when the window size changes) - this frame slot's set is not in use now.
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

    // ---- The parts draw_castle_meshes would draw from a plain index list ----
    CPU_SCOPE("+part-cull");
    const FrameView& fv = current_frame_view_;
    static const bool mesh_lod_off = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
    // (the same pixel limit as castle_mesh.cpp "WHICH LEVEL")
    static const float lod_px = std::getenv("VIBE_MESH_LOD_PX") ? std::max(0.1f, float(std::atof(std::getenv("VIBE_MESH_LOD_PX")))) : 1.0f;
    const float lod_scale = 0.5f * float(render_extent_.height) * std::abs(fv.proj[1][1]);
    auto* in = static_cast<PartCullState::PartIn*>(F.in_map);
    uint32_t n = 0;
    for (const CastleMeshGpu* gp : mesh_parts_now()) {
        if (n >= PartCullState::kCap) break;
        const CastleMeshGpu& g = *gp;
        if (g.tex_albedo == -3) continue;                                                     // (glass: the glass pass)
        if (scl_->ready && g.cl_part >= 0 && size_t(g.cl_part) < scl_->parts.size()) continue;   // (its clusters: cull_static_clusters)
        if (!aabb_visible(fv.frustum, g.bmin, g.bmax)) continue;
        // (too small to draw: draw_castle_meshes skips it before it would ask for the slot - castle_mesh.cpp
        //  "WHICH LEVEL"; most of the parts in view are such, so they are not sent at all)
        if (!mesh_lod_off && g.emissive.a <= 0.0f) {
            const float d = std::max(glm::distance(fv.eye_pos, glm::clamp(fv.eye_pos, g.bmin, g.bmax)), 0.5f);
            if (0.5f * glm::length(g.bmax - g.bmin) * (lod_scale / d) < 1.5f * lod_px) continue;
        }
        const bool car = !jeep_draw_.empty() && gp >= jeep_draw_.data() && gp < jeep_draw_.data() + jeep_draw_.size();
        // Occlusion only for what stands still: a moving part's old surface is in last frame's depth
        // (and a car's live flex moves its vertices beyond its box).
        const bool still = !car && g.xf == g.xf_prev;
        uint32_t flags = (still ? 1u : 0u) | ((g.ssdm <= 0.0f && g.lod_levels > 0) ? 2u : 0u) | (g.emissive.a > 0.0f ? 4u : 0u);
        PartCullState::PartIn& P = in[n];
        P.lo = glm::vec4(g.bmin, 0.0f);
        P.hi = glm::vec4(g.bmax, 0.0f);
        const int L = std::min(g.lod_levels, 3);
        P.a = glm::uvec4(g.mesh.index_count, L > 0 ? g.lod_first[0] : 0u, L > 0 ? g.lod_count[0] : 0u, L > 1 ? g.lod_first[1] : 0u);
        P.b = glm::uvec4(L > 1 ? g.lod_count[1] : 0u, L > 2 ? g.lod_first[2] : 0u, L > 2 ? g.lod_count[2] : 0u, flags);
        P.err = glm::vec4(L > 0 ? g.lod_error[0] : 0.0f, L > 1 ? g.lod_error[1] : 0.0f, L > 2 ? g.lod_error[2] : 0.0f, float(L));
        g.cull_slot = n;
        g.cull_frame = frame_number_;
        ++n;
    }
    if (n == 0) return;
    vmaFlushAllocation(allocator_, F.in_alloc, 0, VkDeviceSize(n) * sizeof(PartCullState::PartIn));

    // ---- Counters to zero (after this slot's last draws read it), the selection, then the draws ----
    VkMemoryBarrier2 mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask  = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);
    vkCmdFillBuffer(cmd, F.cmd, 0, 64, 0u);
    mb.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    vkCmdPipelineBarrier2(cmd, &dep);

    static const bool no_occl = std::getenv("VIBE_NO_PART_OCCL") != nullptr;
    static const bool no_lod = std::getenv("VIBE_NO_PART_LOD") != nullptr || std::getenv("VIBE_NO_MESH_LOD") != nullptr;
    static const bool no_far = std::getenv("VIBE_NO_PART_FARCUT") != nullptr;
    struct { glm::vec4 planes[6]; glm::vec4 cam; glm::vec4 params; glm::mat4 prev_vp; glm::vec4 hiz; } pc{};
    for (int i = 0; i < 6; ++i) pc.planes[i] = fv.frustum.planes[i];
    pc.cam = glm::vec4(fv.eye_pos, lod_scale);
    // (occl_mode_: which pyramids this frame has - hiz_test.glsl, set by occlusion_begin in vegetation.cpp)
    const bool occl = !no_occl;
    pc.params = glm::vec4(float(n), occl ? occl_mode_ : 0.0f, no_lod ? 0.0f : 1.0f, lod_px);
    pc.prev_vp = veg_cull_prev_vp_;
    pc.hiz = glm::vec4(float(veg_hiz_w_), float(veg_hiz_h_), float(veg_hiz_mips_), no_far ? 0.0f : 1.0f);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 1, &F.set, 0, nullptr);
    vkCmdPushConstants(cmd, S.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(cmd, (n + 63) / 64, 1, 1);

    mb.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    mb.dstStageMask  = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier2(cmd, &dep);
    if (lg) {
        VkBufferCopy cp{ 0, 0, 64 };
        vkCmdCopyBuffer(cmd, F.cmd, F.rb, 1, &cp);
        mb.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask  = VK_PIPELINE_STAGE_2_HOST_BIT;
        mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        vkCmdPipelineBarrier2(cmd, &dep);
        F.rb_written = true;
    }
    S.stamp = frame_number_;
    S.cur_cmd = F.cmd;
}

// draw_castle_meshes, camera passes: the part's command from cull_mesh_parts, if it has one.
bool VulkanEngine::part_cull_draw(VkCommandBuffer cmd, const CastleMeshGpu* gp, bool shadow) {
    if (shadow || !pcull_ || pcull_->stamp != frame_number_) return false;
    if (gp->cull_frame != frame_number_) return false;
    vkCmdDrawIndexedIndirect(cmd, pcull_->cur_cmd, 64 + VkDeviceSize(gp->cull_slot) * sizeof(VkDrawIndexedIndirectCommand),
                             1, sizeof(VkDrawIndexedIndirectCommand));
    return true;
}

}  // namespace vibe
