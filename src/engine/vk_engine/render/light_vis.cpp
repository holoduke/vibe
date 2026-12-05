// The visibility pass (2026-12-05; docs/ARCHITECTURE.md "The visibility pass"): the part of the deferred
// lighting that is not bounce light - the sun's shadow rays and the occlusion rays - traced BEFORE the
// lighting pass, by compute, with the lighting pass's own text (shaders/dl_vis.glsl):
//   light_vis_tiles.comp   the screen tiles that hold pixels the lighting pass lights, as a list
//   light_vis.comp         one work group a listed tile: the rays. At the quarter rate one pixel of
//                          each 2 x 2 a frame, in turn (engine/light_vis_rule.h lv_phase)
//   light_vis_pick.comp    (quarter rate) the lamps' pick for the same traced pixel: the light tree's walk,
//                          the sprites' sum, the neighbour reuse - the lighting pass takes it for the 2 x 2
//                          round it and traces the lamps' shadow rays itself (VIBE_LV_LAMPS=0: off)
//   light_vis_join.comp    (quarter rate) every pixel of the listed tiles gets a value: its own sample,
//                          else last frame's where the surface was - held between this frame's samples
//                          round it, so nothing trails - else the join of those samples
// The lighting pass (deferred_lighting.frag lv_fetch) reads the result at its own pixel and still runs
// once a pixel: its histories, light reuse and cache feeds are untouched.
// The passes use the lighting pass's descriptor set (deferred_lighting.cpp: bindings 33..41 are this
// file's) and its pipeline layout.
//
// Settings lv_tiles / lv_quarter (render menu); VIBE_LV_TILES / VIBE_LV_QUARTER = 0 / 1 override them.

#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/settings_types.h"
#include "engine/vk_engine/render/light_vis_lamps.h"
#include "engine/light_vis_rule.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"
#include "engine/log.h"

#include <cstdlib>
#include <string>

namespace vibe {

namespace {

struct Img { VkImage image = VK_NULL_HANDLE; VmaAllocation alloc = nullptr; VkImageView view = VK_NULL_HANDLE; };

struct LightVis {
    VkDevice   dev = VK_NULL_HANDLE;
    VkPipeline tiles = VK_NULL_HANDLE, trace = VK_NULL_HANDLE, join = VK_NULL_HANDLE, pick = VK_NULL_HANDLE;
    bool       failed = false;
    Img        a[2], b[2], key[2], raw_a, raw_b, raw_k, sel, spr, dummy, dummy_u;
    VkBuffer   list = VK_NULL_HANDLE, dummy_buf = VK_NULL_HANDLE;
    VmaAllocation list_alloc = nullptr, dummy_buf_alloc = nullptr;
    VkExtent2D ext{ 0, 0 };
    int        mode = -1;          // what the pictures were made for: 0 none, 1 full rate, 2 quarter rate
    int        frame_mode = 0;     // this frame's (light_vis_frame_bits)
    bool       ran = false;
};
LightVis g;

int env_switch(const char* v, bool setting) {
    if (!v || !*v) return setting ? 1 : 0;
    return v[0] != '0' ? 1 : 0;
}

bool make_image(VmaAllocator al, VkExtent2D e, Img& o, VkFormat fmt = VK_FORMAT_R16G16B16A16_SFLOAT) {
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
    vci.image = o.image; vci.viewType = VK_IMAGE_VIEW_TYPE_2D; vci.format = ici.format;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    return vkCreateImageView(g.dev, &vci, nullptr, &o.view) == VK_SUCCESS;
}
void free_image(VmaAllocator al, Img& o) {
    if (o.view) vkDestroyImageView(g.dev, o.view, nullptr);
    if (o.image) vmaDestroyImage(al, o.image, o.alloc);
    o = Img{};
}
bool make_buffer(VmaAllocator al, VkDeviceSize size, VkBuffer& b, VmaAllocation& a) {
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    return vmaCreateBuffer(al, &bci, &aci, &b, &a, nullptr) == VK_SUCCESS;
}
void free_pictures(VmaAllocator al) {
    for (int i = 0; i < 2; ++i) { free_image(al, g.a[i]); free_image(al, g.b[i]); free_image(al, g.key[i]); }
    free_image(al, g.raw_a); free_image(al, g.raw_b); free_image(al, g.raw_k);
    free_image(al, g.sel); free_image(al, g.spr);
    if (g.list) vmaDestroyBuffer(al, g.list, g.list_alloc);
    g.list = VK_NULL_HANDLE; g.list_alloc = nullptr;
    g.ext = { 0, 0 }; g.mode = -1;
}

VkPipeline make_pipeline(VkPipelineCache cache, VkPipelineLayout layout, const char* file) {
    VkShaderModule m = vkpipe::load_shader_module(g.dev, std::string(VIBE_SHADER_DIR) + "/" + file);
    if (!m) return VK_NULL_HANDLE;
    VkComputePipelineCreateInfo cci{};
    cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cci.stage.module = m;
    cci.stage.pName = "main";
    cci.layout = layout;
    VkPipeline p = VK_NULL_HANDLE;
    if (vkCreateComputePipelines(g.dev, cache, 1, &cci, nullptr, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
    vkDestroyShaderModule(g.dev, m, nullptr);
    return p;
}

} // namespace

int light_vis_frame_bits(const RtSettings& rt, bool rt_ready, uint64_t frame) {
    static const char* e_tiles = std::getenv("VIBE_LV_TILES");        // 0: the visibility pass off altogether (the lighting traces in its own pixels, as before 2026-12-05); 1: on at the full rate unless the quarter rate is on
    static const char* e_quarter = std::getenv("VIBE_LV_QUARTER");    // 0 / 1: the visibility pass at the quarter rate (one pixel of each 2 x 2 a frame) off / on, whatever the setting lv_quarter
    // (the quarter rate brings the pass with it; VIBE_LV_TILES=0 switches the whole pass off - the lighting as it was)
    const bool off = e_tiles && e_tiles[0] == '0';
    const bool quarter = !off && env_switch(e_quarter, rt.lv_quarter) != 0;
    const bool tiles = !off && (quarter || env_switch(e_tiles, rt.lv_tiles) != 0);
    g.frame_mode = (!rt_ready || g.failed || !tiles) ? 0 : (quarter ? 2 : 1);
    int bits = 0;
    if (g.frame_mode > 0) bits |= lv::kOn;
    if (g.frame_mode == 2) bits |= lv::kQuarter | ((frame & 1) ? lv::kSet1 : 0);
    return bits;
}

bool light_vis_stale(VkExtent2D ext) {
    if (!g.dummy.view) return true;
    if (g.failed) return false;
    return g.mode != g.frame_mode || (g.frame_mode > 0 && (g.ext.width != ext.width || g.ext.height != ext.height));
}

// With the GPU idle (the caller's wait): the pictures and the list for this frame's mode and size. Their first
// layout and contents are recorded into the frame's own commands (cb) - never a submit of its own here: the
// queue is shared with the upload thread.
void light_vis_prepare(VkDevice dev, VmaAllocator al, VkCommandBuffer cb, VkPipelineCache cache,
                       VkPipelineLayout layout, VkExtent2D ext) {
    g.dev = dev;
    if (!g.dummy.view) {
        make_image(al, { 8, 8 }, g.dummy);
        make_buffer(al, 256, g.dummy_buf, g.dummy_buf_alloc);
        vkinit::transition_image(cb, g.dummy.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
        make_image(al, { 8, 8 }, g.dummy_u, VK_FORMAT_R32G32B32A32_UINT);
        vkinit::transition_image(cb, g.dummy_u.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    }
    if (g.frame_mode > 0 && !g.trace && !g.failed) {
        g.tiles = make_pipeline(cache, layout, "light_vis_tiles.comp.spv");
        g.trace = make_pipeline(cache, layout, "light_vis.comp.spv");
        g.join  = make_pipeline(cache, layout, "light_vis_join.comp.spv");
        g.pick  = make_pipeline(cache, layout, "light_vis_pick.comp.spv");
        if (!g.tiles || !g.trace || !g.join || !g.pick) {
            g.failed = true; g.frame_mode = 0;
            log::info("[light-vis] the pass's pipelines could not be made: the lighting traces in its own pixels");
        }
    }
    if (g.mode == g.frame_mode && (g.frame_mode == 0 || (g.ext.width == ext.width && g.ext.height == ext.height))) return;
    free_pictures(al);
    g.mode = g.frame_mode;
    if (g.mode == 0) return;
    bool ok = true;
    const int sets = g.mode == 2 ? 2 : 1;
    for (int i = 0; i < sets; ++i) {
        ok = ok && make_image(al, ext, g.a[i]) && make_image(al, ext, g.b[i]);
        if (g.mode == 2) ok = ok && make_image(al, ext, g.key[i]);
    }
    if (g.mode == 2) ok = ok && make_image(al, ext, g.raw_a) && make_image(al, ext, g.raw_b) && make_image(al, ext, g.raw_k);
    if (g.mode == 2) ok = ok && make_image(al, ext, g.sel, VK_FORMAT_R32G32B32A32_UINT) && make_image(al, ext, g.spr);
    const VkDeviceSize n_tiles = VkDeviceSize(lv::tiles_across(int(ext.width), 3)) * VkDeviceSize(lv::tiles_across(int(ext.height), 3));
    ok = ok && make_buffer(al, (8 + n_tiles) * sizeof(uint32_t), g.list, g.list_alloc);
    if (!ok) {
        free_pictures(al);
        g.failed = true; g.mode = 0; g.frame_mode = 0;
        log::info("[light-vis] no memory for the pass's pictures: the lighting traces in its own pixels");
        return;
    }
    g.ext = ext;
    {
        // (no record anywhere, and a stamp no frame carries: nothing is taken from a picture before it was written)
        VkClearColorValue none{}; none.float32[0] = -1.0f; none.float32[1] = -1.0f; none.float32[2] = 1.0f; none.float32[3] = 1.0f;
        VkClearColorValue nokey{}; nokey.float32[0] = -1.0f; nokey.float32[1] = 2000.0f;
        VkImageSubresourceRange r{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        auto init = [&](Img& im, const VkClearColorValue& c) {
            if (!im.image) return;
            vkinit::transition_image(cb, im.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
            vkCmdClearColorImage(cb, im.image, VK_IMAGE_LAYOUT_GENERAL, &c, 1, &r);
        };
        for (int i = 0; i < 2; ++i) { init(g.a[i], none); init(g.b[i], none); init(g.key[i], nokey); }
        init(g.raw_a, none); init(g.raw_b, none); init(g.raw_k, nokey);
        VkClearColorValue nosel{};      // (the choice: no stamp - never this frame's)
        init(g.sel, nosel); init(g.spr, nosel);
    }
    log::infof("[light-vis] %s, %ux%u (%d-pixel tiles)", g.mode == 2 ? "quarter rate" : "full rate", ext.width, ext.height, g.mode == 2 ? 16 : 8);
}

// The views of bindings 33..40 and 42 and the buffer of 41 (a small stand-in where the mode has none).
void light_vis_bindings(VkImageView views[9], VkBuffer& list) {
    auto v = [](const Img& im) { return im.view ? im.view : g.dummy.view; };
    views[0] = v(g.a[0]); views[1] = v(g.b[0]); views[2] = v(g.a[1]); views[3] = v(g.b[1]);
    views[4] = v(g.raw_a); views[5] = v(g.raw_b); views[6] = v(g.key[0]); views[7] = v(g.key[1]); views[8] = v(g.raw_k);
    list = g.list ? g.list : g.dummy_buf;
}

// The views of bindings 43 (the lamps' pick, rgba32ui) and 44 (the sprites' sum).
void light_vis_pick_bindings(VkImageView views[2]) {
    views[0] = g.sel.view ? g.sel.view : g.dummy_u.view;
    views[1] = g.spr.view ? g.spr.view : g.dummy.view;
}

// Records the pass (the lighting pass's set and push constants are bound by the caller's values).
// True when it ran: its work then lies between the marks before and after this call.
bool light_vis_dispatch(VkCommandBuffer cmd, VkPipelineLayout layout, VkDescriptorSet set, const void* pc, uint32_t pc_size, VkExtent2D ext) {
    g.ran = false;
    if (g.frame_mode == 0 || g.mode != g.frame_mode || !g.trace || !g.list) return false;
    const bool quarter = g.mode == 2;
    const int  shift = lv::tile_shift(quarter);
    const uint32_t tx = uint32_t(lv::tiles_across(int(ext.width), shift)), ty = uint32_t(lv::tiles_across(int(ext.height), shift));

    // The list's head: no tiles yet; rows of 256 work groups, one a tile for the rays, four for the join.
    const uint32_t head[8] = { lv::kRow, 0, 1, 0, lv::kRow, 0, 4, 0 };
    vkCmdUpdateBuffer(cmd, g.list, 0, sizeof(head), head);
    auto barrier = [&](VkPipelineStageFlags src, VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da) {
        VkMemoryBarrier mb{};
        mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        mb.srcAccessMask = sa; mb.dstAccessMask = da;
        vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &mb, 0, nullptr, 0, nullptr);
    };
    barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);

    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, 0, pc_size, pc);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.tiles);
    vkCmdDispatch(cmd, (tx + 7) / 8, (ty + 7) / 8, 1);
    barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.trace);
    vkCmdDispatchIndirect(cmd, g.list, 0);
    // (the lamps' pick: the same list, the same traced pixels; it writes pictures of its own and the reuse buffer)
    static const char* e_lamps = std::getenv("VIBE_LV_LAMPS");        // 0: the lamps' pick not in the visibility pass - every pixel of the lighting pass chooses its lights itself (as before 2026-12-05 evening)
    if (quarter && !(e_lamps && e_lamps[0] == '0')) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.pick);
        vkCmdDispatchIndirect(cmd, g.list, 0);
    }
    if (quarter) {
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.join);
        vkCmdDispatchIndirect(cmd, g.list, 4 * sizeof(uint32_t));
    }
    barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);      // (write: the lighting pass stores into the reuse buffer the pick wrote)
    g.ran = true;
    return true;
}

void light_vis_destroy(VkDevice dev, VmaAllocator al) {
    if (!g.dev) g.dev = dev;
    free_pictures(al);
    free_image(al, g.dummy); free_image(al, g.dummy_u);
    if (g.dummy_buf) vmaDestroyBuffer(al, g.dummy_buf, g.dummy_buf_alloc);
    g.dummy_buf = VK_NULL_HANDLE; g.dummy_buf_alloc = nullptr;
    for (VkPipeline* p : { &g.tiles, &g.trace, &g.join, &g.pick }) { if (*p) vkDestroyPipeline(dev, *p, nullptr); *p = VK_NULL_HANDLE; }
    g.failed = false;
}

} // namespace vibe
