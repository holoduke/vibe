// The lamps' shadow filter (2026-12-10 "lampvis"; docs/ARCHITECTURE.md "The lamps' shadow filter").
// The lighting pass traces one shadow ray a frame for each lamp of a pixel's choice; in a half shade and wherever the
// picture had no time to settle that stayed a stipple of lit and unlit on the walls. The lighting pass leaves per pixel
// the shadowed lamps' diffuse light before the rays and what the rays took away (binding 45: deferred_lighting.frag
// "THE LAMPS' SHADOW, FILTERED"); shaders/lamp_shadow_dn.comp averages that share over the alike pixels round it and
// over frames, and corrects the lit picture in place, before it is copied on (and before Ray Reconstruction / TAA).
// The pass uses the lighting pass's descriptor set and pipeline layout (deferred_lighting.cpp: bindings 45..48).
// VIBE_LAMP_DN=0: off (a dummy picture at 45 - the lighting pass then writes nothing; no pass).
#include "engine/vk_engine/render/lamp_denoise.h"
#include "engine/vk_pipelines.h"
#include "engine/vk_initializers.h"
#include "engine/log.h"

#include <cstdlib>
#include <string>

namespace vibe {

namespace {

struct Img { VkImage image = VK_NULL_HANDLE; VmaAllocation alloc = nullptr; VkImageView view = VK_NULL_HANDLE; };

struct LampDn {
    VkDevice   dev = VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
    bool       failed = false;
    Img        aux, hist[2], dummy_u, dummy;
    VkExtent2D ext{ 0, 0 };
};
LampDn g;

bool want() {
    static const bool off = [] { const char* e = std::getenv("VIBE_LAMP_DN"); return e && e[0] == '0'; }();      // VIBE_LAMP_DN=0: the lamps' shadow filter off (the lighting as before)
    return !off && !g.failed;
}

bool make_image(VmaAllocator al, VkExtent2D e, Img& o, VkFormat fmt) {
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = fmt;
    ici.extent = { e.width, e.height, 1 };
    ici.mipLevels = 1; ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateImage(al, &ici, &aci, &o.image, &o.alloc, nullptr) != VK_SUCCESS) { o = Img{}; return false; }
    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = o.image; vci.viewType = VK_IMAGE_VIEW_TYPE_2D; vci.format = fmt;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    return vkCreateImageView(g.dev, &vci, nullptr, &o.view) == VK_SUCCESS;
}
void free_image(VmaAllocator al, Img& o) {
    if (o.view) vkDestroyImageView(g.dev, o.view, nullptr);
    if (o.image) vmaDestroyImage(al, o.image, o.alloc);
    o = Img{};
}
void free_pictures(VmaAllocator al) {
    free_image(al, g.aux); free_image(al, g.hist[0]); free_image(al, g.hist[1]);
    g.ext = { 0, 0 };
}
void clear(VkCommandBuffer cb, const Img& im, bool first) {
    VkImageSubresourceRange r{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    if (first) vkinit::transition_image(cb, im.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    VkClearColorValue z{};
    vkCmdClearColorImage(cb, im.image, VK_IMAGE_LAYOUT_GENERAL, &z, 1, &r);
}
void barrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da) {
    VkMemoryBarrier mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = sa; mb.dstAccessMask = da;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &mb, 0, nullptr, 0, nullptr);
}

} // namespace

bool lamp_dn_active() { return want() && g.pipe && g.aux.view && g.hist[1].view; }

bool lamp_dn_stale(VkExtent2D ext) {
    if (!g.dummy.view) return true;
    if (!want()) return false;
    return !g.pipe || g.ext.width != ext.width || g.ext.height != ext.height;
}

void lamp_dn_prepare(VkDevice dev, VmaAllocator al, VkCommandBuffer cb, VkPipelineCache cache,
                     VkPipelineLayout layout, VkExtent2D ext) {
    g.dev = dev;
    if (!g.dummy.view) {
        make_image(al, { 8, 8 }, g.dummy_u, VK_FORMAT_R32G32B32A32_UINT);
        make_image(al, { 8, 8 }, g.dummy, VK_FORMAT_R16G16B16A16_SFLOAT);
        clear(cb, g.dummy_u, true); clear(cb, g.dummy, true);
    }
    if (!want()) return;
    if (!g.pipe) {
        VkShaderModule m = vkpipe::load_shader_module(dev, std::string(VIBE_SHADER_DIR) + "/lamp_shadow_dn.comp.spv");
        if (m) {
            VkComputePipelineCreateInfo cci{};
            cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
            cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            cci.stage.module = m;
            cci.stage.pName = "main";
            cci.layout = layout;
            if (vkCreateComputePipelines(dev, cache, 1, &cci, nullptr, &g.pipe) != VK_SUCCESS) g.pipe = VK_NULL_HANDLE;
            vkDestroyShaderModule(dev, m, nullptr);
        }
        if (!g.pipe) { g.failed = true; log::info("[lamp-dn] the lamps' shadow filter could not be made: none"); return; }
    }
    if (g.ext.width == ext.width && g.ext.height == ext.height) return;
    free_pictures(al);
    if (!make_image(al, ext, g.aux, VK_FORMAT_R32G32B32A32_UINT) ||
        !make_image(al, ext, g.hist[0], VK_FORMAT_R16G16B16A16_SFLOAT) ||
        !make_image(al, ext, g.hist[1], VK_FORMAT_R16G16B16A16_SFLOAT)) {
        free_pictures(al);
        g.failed = true;
        log::info("[lamp-dn] no memory for the lamps' shadow filter: none");
        return;
    }
    clear(cb, g.aux, true); clear(cb, g.hist[0], true); clear(cb, g.hist[1], true);
    g.ext = ext;
    log::infof("[lamp-dn] the lamps' shadow filter, %ux%u", ext.width, ext.height);
}

void lamp_dn_bindings(VkImageView views[3]) {
    const bool on = lamp_dn_active();
    views[0] = on ? g.aux.view : g.dummy_u.view;
    views[1] = on ? g.hist[0].view : g.dummy.view;
    views[2] = on ? g.hist[1].view : g.dummy.view;
}

void lamp_dn_begin(VkCommandBuffer cmd) {
    if (!lamp_dn_active()) return;
    // (last frame's filter read the record: done before it is cleared; the clear done before the lighting pass writes)
    barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, 0);
    clear(cmd, g.aux, false);
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
}

bool lamp_dn_dispatch(VkCommandBuffer cmd, VkPipelineLayout layout, VkDescriptorSet set, VkExtent2D ext) {
    if (!lamp_dn_active() || g.ext.width != ext.width || g.ext.height != ext.height) return false;
    barrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.pipe);
    vkCmdDispatch(cmd, (ext.width + 7) / 8, (ext.height + 7) / 8, 1);
    return true;
}

void lamp_dn_destroy(VkDevice dev, VmaAllocator al) {
    if (!g.dev) g.dev = dev;
    free_pictures(al);
    free_image(al, g.dummy); free_image(al, g.dummy_u);
    if (g.pipe) vkDestroyPipeline(dev, g.pipe, nullptr);
    g.pipe = VK_NULL_HANDLE;
    g.failed = false;
}

} // namespace vibe
