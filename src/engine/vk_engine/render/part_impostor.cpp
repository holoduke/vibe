// FAR IMPOSTORS FOR MESH PARTS (docs/ARCHITECTURE.md "Far impostors for mesh parts"; state:
// vk_engine/state/part_impostor.h; shaders part_imp.glsl, part_imp.vert / .frag, part_imp_bake.vert / .frag).
//
// The reference game draws its far buildings and big objects as impostors: a few baked views of the
// whole thing on one card. Here the trees already had that (veg_impostor.cpp: octahedral views with
// depth); this takes the same machinery to the mesh parts - the castle, the station, the office by the
// launch pad, the tower, the sites' buildings, the highways' roadside objects, the far landmarks.
//
//   GROUPS   - every frame the static parts of the frame's list, mesh_parts_now (since 2026-12-04 also
//              the airfield, Shoreside, the quarry, the works depot, the station's detail: part_imp_rules.h)
//              (not glass, not swaying, not moving, not a rock kit piece, not
//              wider than 150 m: a road is no object; not flat and wide: an apron or a car park is a
//              sliver in most baked views) are put in groups by the 64 m cell the middle
//              of their box is in. A group with a radius under 4 m is left to the parts' own levels.
//   WHEN     - by the group's size on the screen: its sphere's diameter in pixels (the same pixels a
//              metre covers as castle_mesh.cpp "WHICH LEVEL", but of the output picture, as the trees'
//              hand-over - not of the render scale). Under kBand x the limit (64 px:
//              VIBE_PART_IMP_PX) the card fades in over the parts with the trees' screen-door dither
//              (its depth stands a texel in front of the mesh, so where the dither keeps the card it
//              wins); under the limit the parts are no longer drawn in the camera's passes
//              (CastleMeshGpu::imp_frame: draw_castle_meshes and the GPU part cull skip them). The
//              sun's shadow map and the ray-tracing structure keep the parts (the traced shadows and
//              light of the card's pixels are the parts'). A heavy group (many triangles) hands over
//              sooner: up to twice the limit at 80 000 triangles (2026-12-01).
//   BAKE     - lazily, on the GPU, when a group first wants its card (nearest first, one group a
//              frame): every part of it drawn once with 64 instances, one per view of the
//              hemi-octahedron (8 x 8, 64 px tiles - the trees' layout), into a 512 x 512 block (the
//              part's coarsest level whose error is under half a texel), rendered at twice that and
//              blitted down into the atlas
//              (2 layers of 4 x 4 blocks) and its mips made. Colour x coverage, and the normal in the
//              view's axes, the depth along the view and the kind (plain / window pane / self-lit) x
//              coverage - premultiplied, so the mips average them right. A group whose parts change
//              (a chunk streamed in) is baked again; blocks not drawn for a while are given to others.
//   DRAW     - one draw for all cards at the end of draw_castle_meshes, colour pass only (the card
//              writes its depth there; no pre-pass copy that must agree with it to the bit): the
//              trees' lookup (part_imp.glsl), the G-buffer written as cube.frag writes a mesh part.
//
// Glass (material -3) is not baked: the panes stay with the glass pass (fx.cpp), over the card. The
// tower's windows (material -7, a room drawn by the shader) are baked as dark glass, some lit at night.
//
// Switches: VIBE_NO_PART_IMPOSTORS=1 (none), VIBE_PART_IMP_PX=<px> (the hand-over, default 64),
// VIBE_LOG_PART_IMP=1 (every 2 s: groups, cards, parts and triangles not drawn, bakes and their cost).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/part_impostor.h"
#include "engine/vk_engine/state/place_stream.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_pipelines.h"
#include "engine/frustum.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/vk_engine/part_lod.h"      // (part_lod_levels: the levels the part's buffer really holds)
#include "engine/vk_engine/part_imp_rules.h"   // (which parts may stand on a card)

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace vibe {

namespace {

vkpipe::GraphicsPipelineConfig g_colour_cfg;
bool g_have_cfg = false;

const bool kOff = std::getenv("VIBE_NO_PART_IMPOSTORS") != nullptr;
const bool kLog = std::getenv("VIBE_LOG_PART_IMP") != nullptr;
constexpr float kBand = 1.3f;                  // the card fades in from kBand x the limit down to the limit
constexpr float kMinRadius = 4.0f;             // smaller groups: the parts' own levels
                                               // (which parts may be grouped at all: part_imp_rules.h)

float imp_px() {
    static const float v = std::getenv("VIBE_PART_IMP_PX") ? std::max(4.0f, float(std::atof(std::getenv("VIBE_PART_IMP_PX")))) : 64.0f;
    return v;
}
uint64_t mix64(uint64_t h, uint64_t v) { return h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2)); }

struct BakePC {                                // = part_imp_bake.vert / .frag PC
    glm::mat4 model;
    glm::vec4 cr, tex, color, emi;
};
struct DrawPC {                                // = part_imp.vert / .frag PC
    glm::mat4 vp, prev_vp;
    glm::vec4 cam, params;
};

bool make_image(VkDevice dev, VmaAllocator al, VkFormat fmt, uint32_t w, uint32_t h, uint32_t layers, uint32_t mips,
                VkImageUsageFlags usage, VkImageAspectFlags aspect, VkImage& img, VmaAllocation& alloc, VkImageView& view) {
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = fmt;
    ici.extent = { w, h, 1 };
    ici.mipLevels = mips; ici.arrayLayers = layers;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateImage(al, &ici, &aci, &img, &alloc, nullptr) != VK_SUCCESS) return false;
    vmaSetAllocationName(al, alloc, "part impostor atlas");
    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = img;
    vci.viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    vci.format = fmt;
    vci.subresourceRange = { aspect, 0, mips, 0, layers };
    return vkCreateImageView(dev, &vci, nullptr, &view) == VK_SUCCESS;
}

void img_barrier(VkCommandBuffer cmd, VkImage img, VkImageAspectFlags aspect, uint32_t mip0, uint32_t nmips, uint32_t layer0, uint32_t nlayers,
                 VkImageLayout from, VkImageLayout to,
                 VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask = ss; b.srcAccessMask = sa; b.dstStageMask = ds; b.dstAccessMask = da;
    b.oldLayout = from; b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = { aspect, mip0, nmips, layer0, nlayers };
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1; dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

// (templates: the state's type is private to VulkanEngine, named only by its members)
template <class PS>
bool pi_init(VkDevice dev, VmaAllocator al, VkDescriptorSetLayout scene_layout, PS& S) {
    const std::string sd = VIBE_SHADER_DIR;
    S.bake_vert = vkpipe::load_shader_module(dev, sd + "/part_imp_bake.vert.spv");
    S.bake_frag = vkpipe::load_shader_module(dev, sd + "/part_imp_bake.frag.spv");
    S.vert = vkpipe::load_shader_module(dev, sd + "/part_imp.vert.spv");
    S.frag = vkpipe::load_shader_module(dev, sd + "/part_imp.frag.spv");
    if (!S.bake_vert || !S.bake_frag || !S.vert || !S.frag) return false;

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = float(PS::kMips - 1);
    vk_check(vkCreateSampler(dev, &sci, nullptr, &S.sampler), "part impostor sampler");

    VkDescriptorSetLayoutBinding b[3]{};
    for (uint32_t i = 0; i < 3; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = 3; lci.pBindings = b;
    vk_check(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &S.set_layout), "part impostor set layout");
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kFrameOverlap }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kFrameOverlap } };
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = kFrameOverlap; pci.poolSizeCount = 2; pci.pPoolSizes = ps;
    vk_check(vkCreateDescriptorPool(dev, &pci, nullptr, &S.pool), "part impostor pool");
    // (set 0 the scene's, as the world pipeline's; the same push range - the layouts stay compatible
    //  for set 0, so binding set 1 here leaves the pass's scene set bound)
    VkPushConstantRange pcr{ kPushConstantStages, 0, sizeof(PushConstants) };
    VkDescriptorSetLayout sets[2] = { scene_layout, S.set_layout };
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 2; pli.pSetLayouts = sets;
    pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    vk_check(vkCreatePipelineLayout(dev, &pli, nullptr, &S.layout), "part impostor layout");
    static_assert(sizeof(BakePC) <= sizeof(PushConstants) && sizeof(DrawPC) <= sizeof(PushConstants), "push range");

    for (auto& F : S.fr) {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = sizeof(typename PS::Inst) * PS::kSlots;
        bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO;
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo ai{};
        vk_check(vmaCreateBuffer(al, &bci, &aci, &F.inst, &F.inst_alloc, &ai), "part impostor instances");
        F.inst_map = ai.pMappedData;
        if (!F.inst_map) return false;
        VkDescriptorSetAllocateInfo dai{};
        dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dai.descriptorPool = S.pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &S.set_layout;
        vk_check(vkAllocateDescriptorSets(dev, &dai, &F.set), "part impostor set");
        VkDescriptorBufferInfo bi{ F.inst, 0, VK_WHOLE_SIZE };
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = F.set; w.dstBinding = 2; w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &bi;
        vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);
    }
    return true;
}

// The atlas and the bake's scratch block (on the first group that wants its card: the streaming rule).
template <class PS>
bool pi_make_atlas(VkDevice dev, VmaAllocator al, VkCommandBuffer cmd, PS& S) {
    const VkImageUsageFlags at = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    const uint32_t P = PS::kPage, B = PS::kBlock;
    if (!make_image(dev, al, VK_FORMAT_R8G8B8A8_SRGB, P, P, PS::kLayers, PS::kMips, at, VK_IMAGE_ASPECT_COLOR_BIT, S.atlas_col, S.atlas_col_alloc, S.atlas_col_view) ||
        !make_image(dev, al, VK_FORMAT_R16G16B16A16_SFLOAT, P, P, PS::kLayers, PS::kMips, at, VK_IMAGE_ASPECT_COLOR_BIT, S.atlas_aux, S.atlas_aux_alloc, S.atlas_aux_view) ||
        !make_image(dev, al, VK_FORMAT_R8G8B8A8_SRGB, B * PS::kSS, B * PS::kSS, 1, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, S.sc_col, S.sc_col_alloc, S.sc_col_view) ||
        !make_image(dev, al, VK_FORMAT_R16G16B16A16_SFLOAT, B * PS::kSS, B * PS::kSS, 1, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, S.sc_aux, S.sc_aux_alloc, S.sc_aux_view) ||
        !make_image(dev, al, VK_FORMAT_D32_SFLOAT, B * PS::kSS, B * PS::kSS, 1, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, S.sc_depth, S.sc_depth_alloc, S.sc_depth_view))
        return false;
    for (VkImage img : { S.atlas_col, S.atlas_aux }) {
        img_barrier(cmd, img, VK_IMAGE_ASPECT_COLOR_BIT, 0, PS::kMips, 0, PS::kLayers, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkClearColorValue z{};
        VkImageSubresourceRange r{ VK_IMAGE_ASPECT_COLOR_BIT, 0, PS::kMips, 0, PS::kLayers };
        vkCmdClearColorImage(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &z, 1, &r);
        img_barrier(cmd, img, VK_IMAGE_ASPECT_COLOR_BIT, 0, PS::kMips, 0, PS::kLayers, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    // (no frame has bound these sets yet with the atlas in them: written once, here)
    for (auto& F : S.fr) {
        VkDescriptorImageInfo ii[2] = { { S.sampler, S.atlas_col_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                        { S.sampler, S.atlas_aux_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
        VkWriteDescriptorSet w[2]{};
        for (uint32_t i = 0; i < 2; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = F.set; w[i].dstBinding = i; w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[i].pImageInfo = &ii[i];
        }
        vkUpdateDescriptorSets(dev, 2, w, 0, nullptr);
    }
    S.atlas_ready = true;
    log::infof("[part-imp] atlas made: %d blocks of %d x %d views at %d px (%.0f MB with mips)", PS::kSlots, PS::kN, PS::kN, PS::kTile,
               double(PS::kPage) * PS::kPage * PS::kLayers * (4 + 8) * 1.33 / 1048576.0);
    return true;
}

}  // namespace

void part_imp_keep_configs(const vkpipe::GraphicsPipelineConfig& colour, const vkpipe::GraphicsPipelineConfig& depth) {
    (void)depth;
    g_colour_cfg = colour;
    g_have_cfg = true;
}

void VulkanEngine::destroy_part_impostors() {
    if (!pimp_) return;
    PartImpState& S = *pimp_;
    for (int k = 0; k < 3; ++k) {
        if (S.pipe_build[k].valid()) { VkPipeline p = S.pipe_build[k].get(); if (p) vkDestroyPipeline(device_, p, nullptr); }
        if (S.pipe[k]) vkDestroyPipeline(device_, S.pipe[k], nullptr);
    }
    for (VkShaderModule m : { S.bake_vert, S.bake_frag, S.vert, S.frag, S.depth_frag }) if (m) vkDestroyShaderModule(device_, m, nullptr);
    for (auto& F : S.fr) if (F.inst) vmaDestroyBuffer(allocator_, F.inst, F.inst_alloc);
    for (VkImageView v : { S.atlas_col_view, S.atlas_aux_view, S.sc_col_view, S.sc_aux_view, S.sc_depth_view }) if (v) vkDestroyImageView(device_, v, nullptr);
    if (S.atlas_col) vmaDestroyImage(allocator_, S.atlas_col, S.atlas_col_alloc);
    if (S.atlas_aux) vmaDestroyImage(allocator_, S.atlas_aux, S.atlas_aux_alloc);
    if (S.sc_col) vmaDestroyImage(allocator_, S.sc_col, S.sc_col_alloc);
    if (S.sc_aux) vmaDestroyImage(allocator_, S.sc_aux, S.sc_aux_alloc);
    if (S.sc_depth) vmaDestroyImage(allocator_, S.sc_depth, S.sc_depth_alloc);
    if (S.sampler) vkDestroySampler(device_, S.sampler, nullptr);
    if (S.layout) vkDestroyPipelineLayout(device_, S.layout, nullptr);
    if (S.pool) vkDestroyDescriptorPool(device_, S.pool, nullptr);
    if (S.set_layout) vkDestroyDescriptorSetLayout(device_, S.set_layout, nullptr);
    delete pimp_;
    pimp_ = nullptr;
}

// Each frame before the GPU part cull (frame.cpp): the groups, the bake of one, this frame's cards and
// which parts they stand in for.
void VulkanEngine::part_imp_frame(VkCommandBuffer cmd) {
    if (kOff) return;
    if (!pimp_) pimp_ = new PartImpState();
    PartImpState& S = *pimp_;
    S.n_inst = 0;
    if (!S.inited) {
        S.inited = true;
        if (!pi_init(device_, allocator_, scene_desc_set_layout_, S)) {
            S.failed = true;
            log::warnf("[part-imp] could not set up (shaders missing?): no far impostors for mesh parts");
        }
    }
    if (S.failed || !g_have_cfg) return;
    // ---- Pipelines (in the background; nothing is drawn as a card until they are ready) ----
    if (!S.pipe[0] && !S.pipe_build[0].valid()) {
        vkpipe::GraphicsPipelineConfig c{};
        c.vert = S.bake_vert; c.frag = S.bake_frag; c.layout = S.layout;
        c.color_formats = { VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R16G16B16A16_SFLOAT };
        c.color_attachment_count = 2;
        c.depth_format = VK_FORMAT_D32_SFLOAT;
        c.depth_test = true; c.depth_write = true; c.depth_compare = VK_COMPARE_OP_LESS; c.own_depth = true;
        // The faces the camera's pass culls are culled here too (the views' axes and the y flip are the
        // camera's: the winding is the same). Baked with no culling, a single-sided face seen from
        // behind - a canopy's fascia, a sign - covered the lit faces behind it that the mesh shows:
        // against the light the card was darker than the mesh and its red bands were gone.
        c.cull = g_colour_cfg.cull;
        c.front_face = g_colour_cfg.front_face;
        c.vbindings = g_colour_cfg.vbindings; c.vattrs = g_colour_cfg.vattrs;
        S.pipe_build[0] = vkpipe::build_graphics_pipeline_async(device_, c, 1);
    }
    if (!S.pipe[1] && !S.pipe_build[1].valid()) {
        vkpipe::GraphicsPipelineConfig c = g_colour_cfg;
        c.vert = S.vert; c.frag = S.frag; c.layout = S.layout;
        c.vbindings.clear(); c.vattrs.clear();
        c.cull = VK_CULL_MODE_NONE;
        c.depth_test = true; c.depth_write = true; c.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;
        S.pipe_build[1] = vkpipe::build_graphics_pipeline_async(device_, c, 1);
    }
    for (int k = 0; k < 2; ++k)
        if (!S.pipe[k] && S.pipe_build[k].valid() && S.pipe_build[k].wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            S.pipe[k] = S.pipe_build[k].get();
            if (!S.pipe[k]) { S.failed = true; log::warnf("[part-imp] pipeline %d failed: no far impostors for mesh parts", k); return; }
        }
    if (!S.pipe[0] || !S.pipe[1]) return;

    const auto t0 = std::chrono::steady_clock::now();
    const FrameView& fv = current_frame_view_;
    // (pixels a metre covers at 1 m - of the OUTPUT, as the trees' hand-over: whatever the render scale)
    const float lod_scale = 0.5f * float(std::max(swapchain_extent_.height, 1u)) * std::abs(fv.proj[1][1]);
    const float T = imp_px();
    const uint64_t now = frame_number_;

    // ---- The groups ----
    const auto& now_parts = mesh_parts_now();   // (the far landmarks are placed for this frame there)
    for (auto& kv : S.groups) kv.second.parts.clear();
    uint32_t n_skip[int(ImpSkip::Count)] = {};
    auto add = [&](const CastleMeshGpu& g) {
        // (part_imp_rules.h: not glass, not swaying, not moving, not a rock kit piece, not wider than 150 m,
        //  not flat and wide - an apron, paving, a car park: seen from the side in most baked views it is a
        //  sliver, and the card lost it - the ground showed through. Such parts keep their own levels.)
        // (the cheap tests first; whether it moves last - the cars, most of the frame's parts, by their array,
        //  the rest by the sorted list: a search for every part of the frame cost ~0.3 ms)
        ImpSkip why = imp_skip_reason(g.tex_albedo, g.sway, g.xf != g.xf_prev, g.rock_piece,
                                      g.mesh.vertex_count == 0 || g.mesh.index_count == 0, g.bmax - g.bmin);
        if (why == ImpSkip::None && ((!jeep_draw_.empty() && &g >= jeep_draw_.data() && &g < jeep_draw_.data() + jeep_draw_.size()) ||
                                     std::binary_search(mesh_parts_moving_.begin(), mesh_parts_moving_.end(), &g)))
            why = ImpSkip::Moving;
        ++n_skip[int(why)];
        if (why != ImpSkip::None) return;
        const glm::vec3 c = 0.5f * (g.bmin + g.bmax);
        const int32_t ix = int32_t(std::floor(c.x / PartImpState::kCell)), iz = int32_t(std::floor(c.z / PartImpState::kCell));
        const uint64_t key = (uint64_t(uint32_t(ix)) << 32) | uint64_t(uint32_t(iz));
        S.groups[key].parts.push_back(&g);
    };
    // EVERY STATIC PART OF THE FRAME (2026-12-04): the buildings that stream as places of their own
    // (airfield, Shoreside, quarry, works depot, the station's detail) joined the cards; before, only home's
    // level, the site, the highway stretches and the landmarks did (VIBE_PART_IMP_OLD=1: those four only).
    static const bool old_lists = std::getenv("VIBE_PART_IMP_OLD") != nullptr;      // VIBE_PART_IMP_OLD=1: far cards only for the four lists of before 2026-12-04
    if (old_lists) {
        const globe::Chart& gc = globe::current();
        if (gc.home)
            for (size_t i = 0; i < castle_meshes_.size(); ++i)
                if (const CastleMeshGpu* g = PlaceStreamState::shown(*this, i)) add(*g);      // (a place's part or its far version: state/place_stream.h)
        if (site_here()) for (const auto& g : site_meshes_) add(g);
        for (const auto& ch : hw_chunks_) for (const auto& g : ch.second) add(g);
        if (!gc.high && gc.site < 0) for (const auto& g : landmark_parts_) add(g);
    } else
        for (const CastleMeshGpu* gp : now_parts) add(*gp);

    // THE AUDIT (2026-12-04, VIBE_LOG_LOD_AUDIT=1: every 1200 frames): per building or list, what is drawn now -
    // its parts, how many have levels made beforehand and how many, the triangles whole and at the coarsest
    // level, the displaced (SSDM) parts, and how many may stand on a far card (part_imp_rules.h) or why not.
    static const bool audit = std::getenv("VIBE_LOG_LOD_AUDIT") != nullptr;      // VIBE_LOG_LOD_AUDIT=1: every 1200 frames, per building / list: parts, levels, triangles whole and coarsest, far-card candidates
    if (audit && frame_number_ % 1200 == 600) {
        auto line = [&](const std::string& what, const std::vector<const CastleMeshGpu*>& v) {
            if (v.empty()) return;
            size_t with = 0, lv_sum = 0, whole = 0, coarse = 0, ssdm = 0;
            int lv_min = 99, lv_max = 0;
            uint32_t why[int(ImpSkip::Count)] = {};
            for (const CastleMeshGpu* gp : v) {
                const CastleMeshGpu& g = *gp;
                const int L = part_lod_levels(g);
                if (L > 0) { ++with; lv_sum += size_t(L); lv_min = std::min(lv_min, L); }
                lv_max = std::max(lv_max, L);
                whole += g.mesh.index_count / 3;
                coarse += (L > 0 ? g.lod_count[L - 1] : g.mesh.index_count) / 3;
                ssdm += g.ssdm > 0.0f ? 1u : 0u;
                ++why[int(imp_skip_reason(g.tex_albedo, g.sway, g.xf != g.xf_prev || mesh_part_moves(&g), g.rock_piece,
                                          g.mesh.vertex_count == 0 || g.mesh.index_count == 0, g.bmax - g.bmin))];
            }
            std::string skip;
            for (int k = 1; k < int(ImpSkip::Count); ++k)
                if (why[k]) skip += " " + std::string(imp_skip_name(ImpSkip(k))) + " " + std::to_string(why[k]);
            log::infof("[lod-audit] %-22s %5zu parts, %5zu with levels (%d..%d, mean %.1f), %8zu triangles whole -> %7zu at the coarsest, %3zu displaced; far card: %u%s",
                       what.c_str(), v.size(), with, with ? lv_min : 0, lv_max, with ? double(lv_sum) / double(with) : 0.0, whole, coarse, ssdm,
                       why[int(ImpSkip::None)], skip.empty() ? "" : (", not:" + skip).c_str());
        };
        std::vector<const CastleMeshGpu*> v;
        if (globe::current().home && pstream_) {
            std::vector<char> placed(castle_meshes_.size(), 0);
            for (const auto& P : pstream_->places) {
                v.clear();
                for (int slot : P.parts) {
                    if (slot >= 0 && size_t(slot) < placed.size()) placed[size_t(slot)] = 1;
                    if (const CastleMeshGpu* g = PlaceStreamState::shown(*this, size_t(slot))) v.push_back(g);
                }
                line("place " + P.id + (P.stage == PlaceStreamState::In ? " (near)" : " (far)"), v);
            }
            v.clear();
            for (size_t i = 0; i < castle_meshes_.size(); ++i)
                if (!placed[i]) if (const CastleMeshGpu* g = PlaceStreamState::shown(*this, i)) v.push_back(g);
            line("level, in no place", v);
        }
        v.clear(); if (site_here()) for (const auto& g : site_meshes_) v.push_back(&g); line("site", v);
        v.clear(); for (const auto& ch : hw_chunks_) for (const auto& g : ch.second) v.push_back(&g); line("highway objects", v);
        v.clear(); landmark_parts(v); line("landmarks", v);
        v.clear(); airfield_parts(v); line("airfield", v);
        v.clear(); pkg_stream_parts(v); line("place packages", v);
        v.clear(); works_parts(v); line("works patches", v);
        v.clear(); shop_parts(v); line("mart goods", v);
        v.clear(); signals_parts(v); line("signals + gates", v);
        v.clear(); rockf_parts(v); line("rock formations", v);
        log::infof("[lod-audit] all mesh parts this frame: %zu", now_parts.size());
    }

    auto* inst = static_cast<PartImpState::Inst*>(S.fr[now % kFrameOverlap].inst_map);
    uint64_t bake_key = 0; float bake_px = -1.0f;
    uint32_t n_groups = 0, n_elig = 0, n_full = 0, n_parts_off = 0, n_wait = 0;
    size_t tris_off = 0;
    for (auto it = S.groups.begin(); it != S.groups.end();) {
        PartImpState::Group& G = it->second;
        if (G.parts.empty()) {
            if (G.seen + 600 < now) {                                   // (gone for a while: its block is free)
                if (G.slot >= 0 && S.slot_busy[size_t(G.slot)] && S.slot_key[size_t(G.slot)] == it->first) S.slot_busy[size_t(G.slot)] = false;
                it = S.groups.erase(it);
            } else ++it;
            continue;
        }
        ++n_groups;
        G.seen = now;
        G.lo = glm::vec3(1e30f); G.hi = glm::vec3(-1e30f);
        uint64_t sig = 0xcbf29ce484222325ull;
        for (const CastleMeshGpu* gp : G.parts) {
            G.lo = glm::min(G.lo, gp->bmin); G.hi = glm::max(G.hi, gp->bmax);
            sig = mix64(sig, uint64_t(reinterpret_cast<uintptr_t>(gp->mesh.vertex_buffer)));
            sig = mix64(sig, uint64_t(gp->mesh.index_count));
        }
        G.sig = mix64(sig, G.parts.size());
        const glm::vec3 c = 0.5f * (G.lo + G.hi);
        const float R = 0.5f * glm::length(G.hi - G.lo) * 1.02f;
        const uint64_t key = it->first;
        ++it;
        if (R < kMinRadius) continue;
        ++n_elig;
        const float px0 = 2.0f * R * lod_scale / std::max(glm::distance(fv.eye_pos, c), 1.0f);
        // EARLIER FOR HEAVY GROUPS (2026-12-01): a group of many triangles for its size on the screen
        // hands over sooner - up to twice the limit for 80 000 triangles or more (its whole meshes; the
        // card costs the same whatever they are). Taken as a smaller size on the screen, so the bands
        // below keep their shape.
        size_t gtris = 0;
        for (const CastleMeshGpu* gp : G.parts) gtris += gp->mesh.index_count / 3;
        const float heavy = glm::clamp(std::sqrt(float(gtris) / 20000.0f), 1.0f, 2.0f);
        const float px = px0 / heavy;
        if (px >= T * kBand) continue;                                  // (near: the parts)
        const bool baked = G.slot >= 0 && G.baked_sig == G.sig && S.slot_busy[size_t(G.slot)] && S.slot_key[size_t(G.slot)] == key;
        // OUT OF VIEW (2026-12-04): not baked, and its block not held as in use - it keeps its card until a
        // group in view needs the block (the one drawn longest ago is given). Before, every far group round
        // the eye was baked and held its block: with the airfield, Shoreside, the quarry and the depot among
        // the groups the 32 blocks were all taken and groups in view waited for one.
        const bool in_view = aabb_visible(fv.frustum, G.lo, G.hi);
        if (!baked) {                                                   // (the nearest first)
            if (!in_view) continue;
            ++n_wait;
            if (px > bake_px) { bake_px = px; bake_key = key; }
            continue;
        }
        if (!in_view) continue;                                         // (the cull drops its parts anyway)
        const int L = G.slot / PartImpState::kPerLayer, s = G.slot % PartImpState::kPerLayer;
        const float fade = glm::clamp((T * kBand - px) / (T * kBand - T), 0.0f, 1.0f);
        inst[S.n_inst++] = { glm::vec4(c, R), glm::vec4(float(L), float((s % PartImpState::kPerRow) * PartImpState::kBlock),
                                                       float((s / PartImpState::kPerRow) * PartImpState::kBlock), fade) };
        G.used = now; S.slot_used[size_t(G.slot)] = now;
        if (px < T) {                                                   // (the card alone: the parts are not drawn by the camera)
            ++n_full;
            for (const CastleMeshGpu* gp : G.parts) { gp->imp_frame = now; ++n_parts_off; tris_off += gp->mesh.index_count / 3; }
        }
    }
    if (S.n_inst > 0) vmaFlushAllocation(allocator_, S.fr[now % kFrameOverlap].inst_alloc, 0, VkDeviceSize(S.n_inst) * sizeof(PartImpState::Inst));
    S.stamp = now;

    // ---- One bake a frame ----
    if (bake_px > 0.0f) {
        PartImpState::Group& G = S.groups[bake_key];
        bool ready = true;
        for (const CastleMeshGpu* gp : G.parts)
            ready = ready && !gpu_async_as_pending((uint64_t)gp->mesh.vertex_buffer) && !gpu_async_as_pending((uint64_t)gp->mesh.index_buffer);
        if (ready && !S.atlas_ready && !pi_make_atlas(device_, allocator_, cmd, S)) {
            S.failed = true;
            log::warnf("[part-imp] could not make the atlas: no far impostors for mesh parts");
            return;
        }
        // Its block: its own, a free one, or the one drawn longest ago (not by a frame still in flight).
        int slot = -1;
        if (ready) {
            if (G.slot >= 0 && S.slot_busy[size_t(G.slot)] && S.slot_key[size_t(G.slot)] == bake_key) slot = G.slot;
            for (int k = 0; k < PartImpState::kSlots && slot < 0; ++k) if (!S.slot_busy[size_t(k)]) slot = k;
            if (slot < 0) {
                uint64_t oldest = now;
                for (int k = 0; k < PartImpState::kSlots; ++k)
                    if (S.slot_used[size_t(k)] + kFrameOverlap + 2 < now && S.slot_used[size_t(k)] < oldest) { oldest = S.slot_used[size_t(k)]; slot = k; }
                if (slot >= 0) {
                    auto o = S.groups.find(S.slot_key[size_t(slot)]);
                    if (o != S.groups.end()) { o->second.slot = -1; o->second.baked_sig = 0; }
                }
            }
        }
        if (slot >= 0 && G.slot >= 0 && G.slot != slot && S.slot_busy[size_t(G.slot)] && S.slot_key[size_t(G.slot)] == bake_key)
            S.slot_busy[size_t(G.slot)] = false;
        if (slot >= 0) {
            const glm::vec3 c = 0.5f * (G.lo + G.hi);
            const float R = 0.5f * glm::length(G.hi - G.lo) * 1.02f;
            const float texel = 2.0f * R / float(PartImpState::kTile);
            const uint32_t B = PartImpState::kBlock;
            const uint32_t SB = B * uint32_t(PartImpState::kSS);           // (rendered at kSS x, blitted down: soft edges, thin parts kept as partial coverage)
            // Render the block.
            img_barrier(cmd, S.sc_col, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            img_barrier(cmd, S.sc_aux, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            img_barrier(cmd, S.sc_depth, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
            VkRenderingAttachmentInfo ca[2]{};
            for (int i = 0; i < 2; ++i) {
                ca[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                ca[i].imageView = i == 0 ? S.sc_col_view : S.sc_aux_view;
                ca[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                ca[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                ca[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            }
            VkRenderingAttachmentInfo da{};
            da.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            da.imageView = S.sc_depth_view;
            da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            da.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            da.clearValue.depthStencil = { 1.0f, 0 };
            VkRenderingInfo ri{};
            ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ri.renderArea = { { 0, 0 }, { SB, SB } };
            ri.layerCount = 1;
            ri.colorAttachmentCount = 2; ri.pColorAttachments = ca;
            ri.pDepthAttachment = &da;
            vkCmdBeginRendering(cmd, &ri);
            VkViewport vpt{ 0.0f, 0.0f, float(SB), float(SB), 0.0f, 1.0f };
            VkRect2D sc{ { 0, 0 }, { SB, SB } };
            vkCmdSetViewport(cmd, 0, 1, &vpt);
            vkCmdSetScissor(cmd, 0, 1, &sc);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.pipe[0]);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 0, 1, &scene_desc_set_, 0, nullptr);
            const bool tex_on = rt_.textures_enabled;
            for (const CastleMeshGpu* gp : G.parts) {
                const CastleMeshGpu& g = *gp;
                uint32_t first = 0, count = g.mesh.index_count;
                for (int k = 0, nl = part_lod_levels(g); k < nl; ++k) if (g.lod_error[k] < 0.5f * texel) { first = g.lod_first[k]; count = g.lod_count[k]; }
                static const bool old_sign_cards = std::getenv("VIBE_OLD_SIGN_CARDS") != nullptr;      // VIBE_OLD_SIGN_CARDS=1: a self-lit picture on a far card at a light's day strength (0.12, not 0.45), as before 2026-12-12 (a before / after picture)
                int kind = 0;
                if (g.tex_albedo == -7) kind = 1;
                // (lit at night - castle_mesh.cpp's test: by day the mesh shows its light at 0.12 and its own colour at 0.45; a part with
                //  no light of its own beside its colour - a sign whose PICTURE is its light - is kind 3, so its card keeps 0.45)
                else if (g.emissive.a > 0.5f) kind = (g.emissive.a < 1.5f && (g.emissive.r < 3.5f || g.emissive.a > 1.2f)) ? (glm::dot(glm::vec3(g.emissive), glm::vec3(1.0f)) > 1e-4f || old_sign_cards ? 2 : 3) : 4;
                BakePC pc{};
                pc.model = g.xf;
                pc.cr = glm::vec4(c, R);
                pc.tex = glm::vec4(tex_on && g.tex_albedo >= 0 ? float(g.tex_albedo) : -1.0f, g.uv_scale, g.triplanar ? 1.0f : 0.0f, float(kind));
                pc.color = glm::vec4(tex_on ? g.tint : g.fallback, 0.0f);
                pc.emi = glm::vec4(glm::vec3(g.emissive), float(PartImpState::kTile * PartImpState::kSS));
                vkCmdPushConstants(cmd, S.layout, kPushConstantStages, 0, sizeof(pc), &pc);
                VkDeviceSize off = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &g.mesh.vertex_buffer, &off);
                vkCmdBindIndexBuffer(cmd, g.mesh.index_buffer, 0, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(cmd, count, uint32_t(PartImpState::kN * PartImpState::kN), first, 0, 0);
                S.bake_tris += size_t(count / 3) * size_t(PartImpState::kN * PartImpState::kN);
            }
            vkCmdEndRendering(cmd);
            // Into the atlas, and its mips (only this block's region of each level).
            const uint32_t L = uint32_t(slot / PartImpState::kPerLayer), s = uint32_t(slot % PartImpState::kPerLayer);
            const int32_t bx = int32_t((s % PartImpState::kPerRow) * B), by = int32_t((s / PartImpState::kPerRow) * B);
            for (VkImage img : { S.sc_col, S.sc_aux })
                img_barrier(cmd, img, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            for (int a = 0; a < 2; ++a) {
                VkImage dst = a == 0 ? S.atlas_col : S.atlas_aux, src = a == 0 ? S.sc_col : S.sc_aux;
                img_barrier(cmd, dst, VK_IMAGE_ASPECT_COLOR_BIT, 0, PartImpState::kMips, L, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
                VkImageBlit dn{};
                dn.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                dn.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, L, 1 };
                dn.srcOffsets[1] = { int32_t(SB), int32_t(SB), 1 };
                dn.dstOffsets[0] = { bx, by, 0 };
                dn.dstOffsets[1] = { bx + int32_t(B), by + int32_t(B), 1 };
                vkCmdBlitImage(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &dn, VK_FILTER_LINEAR);
                for (uint32_t m = 1; m < uint32_t(PartImpState::kMips); ++m) {
                    img_barrier(cmd, dst, VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 1, L, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
                    VkImageBlit bl{};
                    bl.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m - 1, L, 1 };
                    bl.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m, L, 1 };
                    bl.srcOffsets[0] = { bx >> (m - 1), by >> (m - 1), 0 };
                    bl.srcOffsets[1] = { (bx + int32_t(B)) >> (m - 1), (by + int32_t(B)) >> (m - 1), 1 };
                    bl.dstOffsets[0] = { bx >> m, by >> m, 0 };
                    bl.dstOffsets[1] = { (bx + int32_t(B)) >> m, (by + int32_t(B)) >> m, 1 };
                    vkCmdBlitImage(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
                }
                img_barrier(cmd, dst, VK_IMAGE_ASPECT_COLOR_BIT, 0, PartImpState::kMips - 1, L, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
                img_barrier(cmd, dst, VK_IMAGE_ASPECT_COLOR_BIT, PartImpState::kMips - 1, 1, L, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            }
            S.slot_busy[size_t(slot)] = true;
            S.slot_key[size_t(slot)] = bake_key;
            S.slot_used[size_t(slot)] = now;
            G.slot = slot;
            G.baked_sig = G.sig;
            ++S.bakes;
            if (kLog) log::infof("[part-imp] baked a group of %zu parts (radius %.0f m, %.0f px on the screen) into block %d", G.parts.size(), double(R), double(bake_px), slot);
        }
    }
    S.bake_cpu_us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();

    if (kLog && now % 120 == 0) {
        uint32_t busy = 0;
        for (bool b : S.slot_busy) busy += b ? 1u : 0u;
        log::infof("[part-imp] %u groups (%u big enough), %u cards drawn (%u alone: %u parts, %zu triangles not drawn by the camera); blocks %u / %d; %llu bakes (%llu triangles drawn into them); CPU %.1f us a frame",
                   n_groups, n_elig, S.n_inst, n_full, n_parts_off, tris_off, busy, PartImpState::kSlots,
                   (unsigned long long)S.bakes, (unsigned long long)S.bake_tris, S.bake_cpu_us / 120.0);
        log::infof("[part-imp] %u groups far enough still waiting for a card; parts left out: %u glass, %u sway, %u moving, %u rock, %u wider than 150 m, %u flat and wide, %u empty; %u candidates",
                   n_wait, n_skip[int(ImpSkip::Glass)], n_skip[int(ImpSkip::Sway)], n_skip[int(ImpSkip::Moving)], n_skip[int(ImpSkip::Rock)],
                   n_skip[int(ImpSkip::Wide)], n_skip[int(ImpSkip::Flat)], n_skip[int(ImpSkip::Empty)], n_skip[int(ImpSkip::None)]);
        S.bakes = 0; S.bake_tris = 0; S.bake_cpu_us = 0.0;
    }
}

// The end of draw_castle_meshes, colour pass: every card in one draw.
void VulkanEngine::part_imp_draw(VkCommandBuffer cmd, bool depth_only, const glm::mat4& vp, const glm::mat4& prev_vp) {
    if (depth_only || !pimp_ || pimp_->stamp != frame_number_ || pimp_->n_inst == 0 || !pimp_->pipe[1]) return;
    PartImpState& S = *pimp_;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.pipe[1]);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 1, 1, &S.fr[frame_number_ % kFrameOverlap].set, 0, nullptr);
    const float night = env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg);
    static const float dbg = std::getenv("VIBE_PART_IMP_DEBUG") ? float(std::atoi(std::getenv("VIBE_PART_IMP_DEBUG"))) : 0.0f;
    DrawPC pc{ vp, prev_vp, glm::vec4(current_frame_view_.eye_pos, night), glm::vec4(float(frame_number_ & 7u), dbg, 0.0f, 0.0f) };
    vkCmdPushConstants(cmd, S.layout, kPushConstantStages, 0, sizeof(pc), &pc);
    vkCmdDraw(cmd, 6, S.n_inst, 0, 0);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());      // (the caller goes on with its own)
}

}  // namespace vibe
