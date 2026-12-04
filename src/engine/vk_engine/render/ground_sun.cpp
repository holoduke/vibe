// The ground's cached sun visibility: the still objects' sun shadow on far ground, kept per texel
// instead of traced per pixel every frame.
//
// What it replaces: beyond the soft-shadow band round the camera (terrain_rt_lod_distance) the
// terrain pass traced one hard ray per ground pixel toward the sun, out to 900 m
// (terrain_raymarch.frag rm_rt_sun_shadow, "far field"). Trees, rocks and buildings stand still
// and the sun turns slowly (a degree in two minutes of a 107-minute day), so the answer barely
// changes from frame to frame. The reference game keeps its static shadow cascades cached and
// moves them in steps; here the same answer is kept in the ground's own clipmap.
//
// The pictures: the far levels of the baked ground texture (terrain_bake.h: kSize texels, level l's
// texel kTexel0 x 2^l, a texel's place its world index modulo kSize, windows round the camera that
// move in kSnap steps) from level kL0 up - one R8 layer each (24 MB). A texel holds 0 = not made,
// else 1/255 (in a still object's shadow) .. 1 (lit). The making build of the terrain shader
// (terrain_raymarch.frag -DVIBE_BAKE -DVIBE_SUN_CACHE = ground_sun_cache.frag.spv) stands on each
// texel's ground and traces the far ray from there against the TLAS's still casters (mask 0x40:
// rt.cpp) - only for texels at the distances the level is read at (a ring round the eye, with a
// margin); the rest stay 0 and the terrain pass traces there itself.
//
// When it is made (update_ground_sun, once a frame after update_terrain_bake):
//   * a level's window that moved gets its new strips at once (as the bake); one that jumped is
//     cleared and filled again;
//   * a ROUND - every level again, a quarter of a level a frame, coarse levels first - starts when
//     the sun has turned by more than VIBE_GROUND_SUN_DEG (0.15 degrees), the camera has gone a
//     quarter of the soft band's radius, the band's radius changed, or 30 s have passed (streamed
//     buildings, rocks, the trees the TLAS holds round the camera).
// The terrain pass reads it (shaders/ground_sun_cache.glsl gsc_read) only where the ground's
// material came from the baked pictures (not on steep faces, not under water) and all four texels
// are made; else it traces as before. Moving casters' shadows on far ground: the contact shadow.
//
// OPT-IN (2026-12-01, measured: no gain - the far ray is one cheap opaque ray): VIBE_GROUND_SUN_CACHE=1
// turns it on; by default it is never made (a 4 x 4 placeholder holds the binding) and every far
// pixel traces, as before. Other hooks:
// VIBE_GROUND_SUN_DEG=<degrees>, VIBE_LOG_GROUND_SUN=1 (every 2 s: rounds, texels made),
// VIBE_TEST_GROUND_SUN=1 (every made texel "in shadow": the far ground where it is read goes dark).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/ground_sun.h"

#include "engine/globe.h"
#include "engine/log.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace vibe {

namespace {
double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}

void VulkanEngine::init_ground_sun() {
    using GS = GroundSunState;
    GroundSunState& S = *gsun_;
    { const char* e = std::getenv("VIBE_GROUND_SUN_CACHE"); S.on = e && std::atoi(e) != 0; }
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8_UNORM;
    // (switched off: a 4 x 4 picture that stays 0 - the binding must be valid)
    const uint32_t side = S.on ? uint32_t(GS::kSize) : 4u;
    ici.extent = { side, side, 1 };
    ici.mipLevels = 1;
    ici.arrayLayers = uint32_t(GS::kLayers);
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(allocator_, &ici, &aci, &S.image, &S.alloc, nullptr), "ground sun cache image");
    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = S.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vci.format = VK_FORMAT_R8_UNORM;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, uint32_t(GS::kLayers) };
    vk_check(vkCreateImageView(device_, &vci, nullptr, &S.array_view), "ground sun cache view");
    for (int i = 0; i < GS::kLayers; ++i) {
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, uint32_t(i), 1 };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &S.layer_view[i]), "ground sun cache layer view");
    }
    {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;          // (read with textureGather)
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk_check(vkCreateSampler(device_, &si, nullptr, &S.sampler), "ground sun cache sampler");
    }
    // (all 0 = "not made" from the start)
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
        vkinit::transition_image(cb, S.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkClearColorValue z{};
        VkImageSubresourceRange r{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, uint32_t(GS::kLayers) };
        vkCmdClearColorImage(cb, S.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &z, 1, &r);
        vkinit::transition_image(cb, S.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    });
    VkDescriptorImageInfo ii{ S.sampler, S.array_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = scene_desc_set_;
    w.dstBinding = 67;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &ii;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    if (!S.on) { log::info("[ground sun] cached sun visibility off (VIBE_GROUND_SUN_CACHE=1 turns it on)"); return; }

    S.frag = vkpipe::load_shader_module(device_, std::string(VIBE_SHADER_DIR) + "/ground_sun_cache.frag.spv");
    if (S.frag && terrain_raymarch_vert_module_) {
        vkpipe::GraphicsPipelineConfig cfg{};
        cfg.vert = terrain_raymarch_vert_module_;       // the full-screen triangle
        cfg.frag = S.frag;
        cfg.layout = pipeline_layout_;
        cfg.color_formats = { VK_FORMAT_R8_UNORM };
        cfg.depth_format = VK_FORMAT_UNDEFINED;
        cfg.cull = VK_CULL_MODE_NONE;
        cfg.depth_test = false;
        cfg.depth_write = false;
        S.build = vkpipe::build_graphics_pipeline_async(device_, cfg, -1);
    }
    log::infof("[ground sun] cached sun visibility: levels %d..%d of the ground's pictures, %d x %d R8 (%d MB)",
               GS::kL0, GS::kTop, GS::kSize, GS::kSize, GS::kLayers * GS::kSize / 1024 * GS::kSize / 1024);
}

void VulkanEngine::destroy_ground_sun() {
    if (!gsun_) return;
    GroundSunState& S = *gsun_;
    if (S.build.valid()) S.pipeline = S.build.get();
    if (S.pipeline) vkDestroyPipeline(device_, S.pipeline, nullptr);
    if (S.frag) vkDestroyShaderModule(device_, S.frag, nullptr);
    if (S.sampler) vkDestroySampler(device_, S.sampler, nullptr);
    for (VkImageView& v : S.layer_view) if (v) vkDestroyImageView(device_, v, nullptr);
    if (S.array_view) vkDestroyImageView(device_, S.array_view, nullptr);
    if (S.image) vmaDestroyImage(allocator_, S.image, S.alloc);
    S = GroundSunState{};
}

void VulkanEngine::update_ground_sun(VkCommandBuffer cmd) {
    if (!gsun_) return;
    using GS = GroundSunState;
    GroundSunState& S = *gsun_;
    S.texels_frame = 0;
    if (S.build.valid() && S.build.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        S.pipeline = S.build.get();
        log::info("[ground sun] its shader is compiled");
    }
    if (!S.on || !S.pipeline || !terrain_patches_active() || !rt_.shadow_enabled) return;

    const int N = GS::kSize, H = N / 2;
    const glm::vec3 eye = current_frame_view_.eye_pos;
    const float pr = glm::radians(rt_.sun_pitch_deg), yr = glm::radians(rt_.sun_yaw_deg);
    const glm::vec3 sun = glm::normalize(glm::vec3(std::cos(pr) * std::sin(yr), std::sin(pr), std::cos(pr) * std::cos(yr)));
    // The distances the terrain pass reads it at: the far ray runs from the soft band's inner edge
    // (60 % of terrain_rt_lod_distance) to 900 m - with a margin both ways, for a camera on the move.
    S.t0 = std::min(3.2f, GS::kTexel0 * float(render_extent_.height) / 1.68f);
    const float lod_far = std::max(50.0f, rt_.terrain_rt_lod_distance), lod_near = 0.6f * lod_far;
    const float r_in = 0.6f * lod_near, r_out = 1000.0f;
    // A level is read where the distance rounds to it (gsc_read): from t0 x 2^(l - 0.5) to t0 x 2^(l + 0.5).
    auto ring = [&](int l, float& lo, float& hi) {
        lo = l == GS::kL0 ? r_in : std::max(r_in, 0.6f * S.t0 * std::exp2(float(l) - 0.5f));
        hi = l == GS::kTop ? r_out : std::min(r_out, 1.6f * S.t0 * std::exp2(float(l) + 0.5f));
    };

    // A new round?
    {
        static const float kDeg = [] { const char* e = std::getenv("VIBE_GROUND_SUN_DEG"); return e ? float(std::atof(e)) : 0.15f; }();
        const double t_now = now_s();
        const float moved = glm::length(glm::vec2(eye.x - S.round_eye.x, eye.z - S.round_eye.z));
        const bool turn = glm::dot(sun, S.round_sun) < std::cos(glm::radians(std::max(kDeg, 0.001f)));
        const bool reach = std::abs(r_in - S.round_lo) > 0.05f * r_in || std::abs(r_out - S.round_hi) > 1.0f;
        if (S.round_time < 0.0 || turn || moved > 0.25f * lod_near || reach || t_now - S.round_time > 30.0) {
            static const bool kLogR = std::getenv("VIBE_LOG_GROUND_SUN") != nullptr;
            if (kLogR)
                log::infof("[ground sun] round %d: %s%s%s%s (sun turned %.3f deg, camera moved %.1f m)", S.rounds + 1,
                           S.round_time < 0.0 ? "first " : "", turn ? "sun " : "", moved > 0.25f * lod_near ? "moved " : "",
                           reach ? "reach " : (t_now - S.round_time > 30.0 ? "age" : ""),
                           double(glm::degrees(std::acos(glm::clamp(glm::dot(sun, S.round_sun), -1.0f, 1.0f)))), double(moved));
            S.round_sun = sun; S.round_eye = eye; S.round_lo = r_in; S.round_hi = r_out; S.round_time = t_now;
            ++S.rounds;
            for (GS::Level& lv : S.level) lv.tiles = 0;
        }
    }

    struct Rect { int layer; glm::ivec2 w0; VkRect2D sc; };
    std::vector<Rect> rects;
    std::vector<int> clear;
    // A rectangle of world texel indices of a level, as the one to four rectangles of the picture it falls on.
    const auto add_world = [&](int i, glm::ivec2 w0, int x0, int x1, int z0, int z1) {
        if (x1 <= x0 || z1 <= z0) return;
        int xs[2][2], zs[2][2], nx = 0, nz = 0;
        const auto spans = [&](int a, int b, int out[2][2], int& n) {
            const int am = a & (N - 1), len = b - a;
            if (am + len <= N) { out[0][0] = am; out[0][1] = len; n = 1; }
            else { out[0][0] = am; out[0][1] = N - am; out[1][0] = 0; out[1][1] = len - (N - am); n = 2; }
        };
        spans(x0, x1, xs, nx); spans(z0, z1, zs, nz);
        for (int j = 0; j < nz; ++j)
            for (int k = 0; k < nx; ++k) {
                rects.push_back({ i, w0, VkRect2D{ { xs[k][0], zs[j][0] }, { uint32_t(xs[k][1]), uint32_t(zs[j][1]) } } });
                S.texels_frame += uint32_t(xs[k][1]) * uint32_t(zs[j][1]);
            }
    };
    // (another chart: the same coordinates are another place)
    if (S.chart != globe::chart_serial()) {
        if (S.chart != ~0u) for (GS::Level& lv : S.level) if (lv.made) lv.c = glm::ivec2(1 << 30);
        S.chart = globe::chart_serial();
    }
    // Windows that moved: the new strips at once; a jump: cleared, made again in the round.
    for (int i = 0; i < GS::kLayers; ++i) {
        GS::Level& lv = S.level[i];
        const int l = GS::kL0 + i;
        const double step = double(GS::kTexel0) * double(1 << l) * double(GS::kSnap);
        const glm::ivec2 c(int(std::llround(double(eye.x) / step)) * GS::kSnap, int(std::llround(double(eye.z) / step)) * GS::kSnap);
        if (!lv.made || std::abs(c.x - lv.c.x) >= H || std::abs(c.y - lv.c.y) >= H) {
            if (lv.made) clear.push_back(i);                 // (a jump: what the layer holds is another place; at the start it is 0 already)
            lv.c = c; lv.made = true; lv.tiles = 0;
            continue;
        }
        if (c != lv.c) {
            const glm::ivec2 d = c - lv.c, w0 = c - H;
            if (d.x > 0) add_world(i, w0, lv.c.x + H, c.x + H, w0.y, w0.y + N);
            if (d.x < 0) add_world(i, w0, w0.x, lv.c.x - H, w0.y, w0.y + N);
            if (d.y > 0) add_world(i, w0, w0.x, w0.x + N, lv.c.y + H, c.y + H);
            if (d.y < 0) add_world(i, w0, w0.x, w0.x + N, w0.y, lv.c.y - H);
            lv.c = c;
        }
    }
    // The round: a quarter of a level this frame, the coarse levels first (they are read over the most of the screen).
    for (int i = GS::kLayers - 1; i >= 0; --i) {
        GS::Level& lv = S.level[i];
        if (lv.tiles >= 4) continue;
        float lo, hi;
        ring(GS::kL0 + i, lo, hi);
        if (lo >= hi) { lv.tiles = 4; continue; }          // (not read at these settings)
        rects.push_back({ i, lv.c - H, VkRect2D{ { (lv.tiles & 1) * H, (lv.tiles >> 1) * H }, { uint32_t(H), uint32_t(H) } } });
        S.texels_frame += uint32_t(H) * uint32_t(H);
        ++lv.tiles;
        break;
    }
    static const bool kLog = std::getenv("VIBE_LOG_GROUND_SUN") != nullptr;
    if (kLog && frame_number_ % 120 == 0)
        log::infof("[ground sun] rounds %d, this frame %u texels in %zu rectangles, %zu layers cleared; ring %.0f .. %.0f m",
                   S.rounds, S.texels_frame, rects.size(), clear.size(), double(r_in), double(r_out));
    if (rects.empty() && clear.empty()) return;

    const VkImageSubresourceRange all{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, uint32_t(GS::kLayers) };
    auto barrier = [&](VkImageLayout from, VkImageLayout to, VkAccessFlags sa, VkAccessFlags da, VkPipelineStageFlags ss, VkPipelineStageFlags ds) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout = from; b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = S.image;
        b.subresourceRange = all;
        b.srcAccessMask = sa; b.dstAccessMask = da;
        vkCmdPipelineBarrier(cmd, ss, ds, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    const VkPipelineStageFlags kFs = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, kCo = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               kTr = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    if (!clear.empty()) {
        barrier(layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, kFs, kTr);
        VkClearColorValue z{};
        for (int i : clear) {
            const VkImageSubresourceRange r{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, uint32_t(i), 1 };
            vkCmdClearColorImage(cmd, S.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &z, 1, &r);
        }
        layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    }
    if (!rects.empty()) {
        if (layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
            barrier(layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, kTr, kCo);
        else
            barrier(layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, kFs, kCo);
        layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &scene_desc_set_, 0, nullptr);
        // (the terrain pass's constants for the height formula, as terrain_bake.cpp pushes them)
        PushConstants pc{};
        pc.mvp = current_frame_view_.vp;
        pc.prev_mvp = current_frame_view_.vp;
        pc.color = glm::vec4(0.0f, 0.0f, 11.5f, 22.0f);
        pc.emissive = glm::vec4(
            std::clamp(rt_.terrain_raymarch_step_factor, 0.05f, 0.8f),
            std::max(1.0f, rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_),
            std::max(rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_ + 1.0f, rt_.terrain_raymarch_lod_far_m * rm_air_lod_k_),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_lod_min_octaves, 2, 8)));
        pc.tex_params = glm::vec4(
            static_cast<float>(std::clamp(rt_.terrain_raymarch_max_steps, 60, 300)),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_shadow_steps, 16, 96)),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_octaves, 4, 24)),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_normal_octaves, 4, 32)));
        VkViewport vp{};
        vp.width = float(N); vp.height = float(N);
        vp.minDepth = 0.0f; vp.maxDepth = 1.0f;
        for (int i = 0; i < GS::kLayers; ++i) {
            bool any = false;
            for (const Rect& r : rects) any = any || r.layer == i;
            if (!any) continue;
            const int l = GS::kL0 + i;
            float lo, hi;
            ring(l, lo, hi);
            VkRenderingAttachmentInfo att{};
            att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            att.imageView = S.layer_view[i];
            att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo ri{};
            ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ri.renderArea = { { 0, 0 }, { uint32_t(N), uint32_t(N) } };
            ri.layerCount = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments = &att;
            vkCmdBeginRendering(cmd, &ri);
            vkCmdSetViewport(cmd, 0, 1, &vp);
            const float texel = GS::kTexel0 * float(1 << l);
            for (const Rect& r : rects) {
                if (r.layer != i) continue;
                vkCmdSetScissor(cmd, 0, 1, &r.sc);
                pc.model = glm::mat4(0.0f);
                pc.model[0] = glm::vec4(float(r.w0.x), float(r.w0.y), texel, S.t0 * float(1 << l));
                static const bool kTest = std::getenv("VIBE_TEST_GROUND_SUN") != nullptr;
                pc.model[1] = glm::vec4(lo >= hi ? 1.0e9f : lo, hi, kTest ? 1.0f : 0.0f, 0.0f);
                vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
                vkCmdDraw(cmd, 3, 1, 0, 0);
            }
            vkCmdEndRendering(cmd);
        }
    }
    if (layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
        barrier(layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, kCo, kFs);
    else
        barrier(layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, kTr, kFs);
}

} // namespace vibe
