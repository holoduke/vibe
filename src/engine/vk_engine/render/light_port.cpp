// The lighting ports: techniques of the reference game's lighting that Vibe lacked (survey of
// 2026-11-26; docs/ARCHITECTURE.md "Lighting ports"). This file fills their part of the scene
// block (scene_ubo.glsl lp_*): the switches, the projection numbers the screen-space marches
// need, and the sky-change scale of the bounce-light caches. The shading itself is in
// deferred_lighting.frag, contact_shadow.glsl and terrain_rm_main_light.glsl.
//
// Every switch is a setting (RtSettings lp_*, render menu) and has an environment override:
// VIBE_LP_CONTACT, VIBE_LP_FAR_AO, VIBE_LP_LEAF_TINT, VIBE_LP_SKY_RESCALE, VIBE_LP_BOUNCE_ALBEDO,
// VIBE_LP_LAMP_PICK, VIBE_LP_SCREEN_MARCH = 0 / 1. VIBE_LOG_LP=1 logs the state every 2 s.

#include "engine/vk_engine.h"
#include "engine/vk_pipelines.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/scene_ubo.h"
#include "engine/vk_engine/state/lights.h"
#include "engine/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <vector>

namespace vibe {

namespace {

LightPortFrame g_lp;
float g_sky_ref = -1.0f;      // the sky's light the caches were last in step with
int   g_rescales = 0;

// (The lamp list - deferred pass binding 26 - is the light list now: lights.cpp, state/lights.h.)

// A setting, unless the environment says otherwise.
bool lp_switch(const char* env, bool setting) {
    const char* v = std::getenv(env);
    if (!v || !*v) return setting;
    return v[0] != '0';
}

// [forest 2026-12-05] The ground's sun-shadow rays shared across 2 x 2 quads (terrain_raymarch.frag
// rm_sun_shadow_quad; lp_flags.x bit 33554432) - the setting, unless VIBE_RM_QUAD says otherwise, and only
// where fragment shaders have ballot and quad subgroup operations (every GPU that traces rays has them).
int quad_share_bit(VkPhysicalDevice pd, bool setting) {
    static const int ok = [pd] {
        VkPhysicalDeviceSubgroupProperties sg{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES };
        VkPhysicalDeviceProperties2 p2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &sg };
        vkGetPhysicalDeviceProperties2(pd, &p2);
        const bool has = (sg.supportedStages & VK_SHADER_STAGE_FRAGMENT_BIT) && sg.subgroupSize >= 4 &&
                         (sg.supportedOperations & VK_SUBGROUP_FEATURE_BALLOT_BIT) && (sg.supportedOperations & VK_SUBGROUP_FEATURE_QUAD_BIT);
        vibe::log::infof("[ground] sun-shadow rays shared in 2 x 2 quads: %s (subgroup %u)", has ? "possible" : "not on this GPU", sg.subgroupSize);
        return has ? 1 : 0;
    }();
    if (!ok) return 0;
    const int share = lp_switch("VIBE_RM_QUAD", setting) ? 33554432 : 0;     // VIBE_RM_QUAD=0/1: the ground's shadow rays shared in 2 x 2 quads off / on (else the setting terrain_quad_share)
    // (bit 67108864 alone: the demotion of pixels that are not the ground's - on every path; with 33554432: the lone quarter too)
    return share | (lp_switch("VIBE_RM_QUAD_LONE", true) ? 67108864 : 0);      // VIBE_RM_QUAD_LONE=0/1: a ground pixel whose 2 x 2 quad is not whole traces the whole ray set as before (0) / its own quarter (1, the default)
}

// The bounce-light cache's switches (2026-12-03; deferred_lighting.frag kGi*): bits 16.. of lp_flags.x.
// VIBE_GI_OPT=<n>: bits 1 blocks, 2 one feeding ray, 4 coarse cells, 8 early use, 16 coarse leaf cells, 32 calm cells fed slowly, 64 to 1600 m -
// in place of the seven settings (0: the pass as before the round). VIBE_GI_DEBUG=1: the picture of who traces (2: leaves only, 3: all but leaves).
int gi_cache_bits(const RtSettings& r) {
    static const int opt = [] { const char* e = std::getenv("VIBE_GI_OPT"); return e && *e ? std::atoi(e) : -1; }();
    static const int dbg = [] { const char* e = std::getenv("VIBE_GI_DEBUG"); return e && *e ? std::atoi(e) : 0; }();
    const int o = opt >= 0 ? opt : (r.gi_cache_blocks ? 1 : 0) | (r.gi_cache_feed1 ? 2 : 0) | (r.gi_cache_coarse ? 4 : 0) |
                                   (r.gi_cache_early ? 8 : 0) | (r.gi_cache_leaf_coarse ? 16 : 0) | (r.gi_cache_calm ? 32 : 0) | (r.gi_cache_far ? 64 : 0) | (r.gi_cache_ground ? 128 : 0);
    // (bits 24..30: the feeding period; VIBE_GI_FEED=<n>. Odd: no common factor with the 32 frames of the ray directions)
    static const int feed = [] { const char* e = std::getenv("VIBE_GI_FEED"); return e && *e ? std::atoi(e) : 0; }();
    const int per = std::clamp(feed > 0 ? feed : r.gi_cache_feed_period, 5, 127) | 1;
    // (bits 6-7: the block's side, 8 << n pixels; VIBE_GI_BLOCK=<0..3>)
    static const int blk = [] { const char* e = std::getenv("VIBE_GI_BLOCK"); return e && *e ? std::atoi(e) : -1; }();
    const int bs = std::clamp(blk >= 0 ? blk : r.gi_cache_block, 0, 3);
    return ((o & 31) << 17) | ((o & 32) ? 8192 : 0) | ((o & 64) ? 256 : 0) | ((o & 128) ? 512 : 0) | (bs << 6) | (dbg > 0 ? 65536 : 0) | (dbg == 2 ? 4194304 : 0) | (dbg == 3 ? 8388608 : 0) | (per << 24);
}

} // namespace

const LightPortFrame& light_port_frame() { return g_lp; }

// Last frame's lit picture (deferred pass binding 28; scene.lp_flags bit 32): a copy of the
// deferred pass's output, made at the end of that pass while the screen march is on.
namespace {
VkImage       g_prev_img = VK_NULL_HANDLE;
VmaAllocation g_prev_alloc = nullptr;
VkImageView   g_prev_view = VK_NULL_HANDLE;
VkExtent2D    g_prev_ext{ 0, 0 };
VkDevice      g_prev_dev = VK_NULL_HANDLE;
bool          g_prev_valid = false;
bool          g_march_want = false;    // the screen march is switched on (light_port_fill)
void prev_free(VmaAllocator a) {
    if (g_prev_view) vkDestroyImageView(g_prev_dev, g_prev_view, nullptr);
    if (g_prev_img) vmaDestroyImage(a, g_prev_img, g_prev_alloc);
    g_prev_img = VK_NULL_HANDLE; g_prev_alloc = nullptr; g_prev_view = VK_NULL_HANDLE;
    g_prev_ext = { 0, 0 }; g_prev_valid = false;
}
} // namespace

VkImageView light_port_prev_lit() { return g_prev_valid ? g_prev_view : VK_NULL_HANDLE; }

void light_port_copy_lit(VkCommandBuffer cmd, VkDevice dev, VmaAllocator a, VkImage src, VkExtent2D ext, VkFormat fmt) {
    if (!g_march_want) return;
    if (g_prev_img && (g_prev_ext.width != ext.width || g_prev_ext.height != ext.height)) {
        vkDeviceWaitIdle(dev);              // (a new render size: rare)
        prev_free(a);
    }
    if (!g_prev_img) {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = fmt;
        ici.extent = { ext.width, ext.height, 1 };
        ici.mipLevels = 1; ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (vmaCreateImage(a, &ici, &aci, &g_prev_img, &g_prev_alloc, nullptr) != VK_SUCCESS) { g_prev_img = VK_NULL_HANDLE; return; }
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = g_prev_img; vci.viewType = VK_IMAGE_VIEW_TYPE_2D; vci.format = fmt;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCreateImageView(dev, &vci, nullptr, &g_prev_view);
        g_prev_ext = ext; g_prev_dev = dev; g_prev_valid = false;
    }
    vkinit::transition_image(cmd, g_prev_img, g_prev_valid ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy r{};
    r.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    r.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    r.extent = { ext.width, ext.height, 1 };
    vkCmdCopyImage(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_prev_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    vkinit::transition_image(cmd, g_prev_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    g_prev_valid = true;
}

void light_port_destroy(VmaAllocator a) {
    light_list_destroy(a);           // (the light list: lights.cpp)
    prev_free(a);
}

void VulkanEngine::light_port_fill(SceneUBO& d) {
    static_assert(kTextureCount == 53, "LP_TEX_COUNT in deferred_lighting.frag must match");
    const bool contact = lp_switch("VIBE_LP_CONTACT", rt_.lp_contact_shadows);
    const bool far_ao  = lp_switch("VIBE_LP_FAR_AO", rt_.lp_far_ao);
    const bool leaf    = lp_switch("VIBE_LP_LEAF_TINT", rt_.lp_leaf_tint);
    // (VIBE_NO_SKY_SNAP=1 / VIBE_NO_HIT_ALBEDO=1: the same as VIBE_LP_SKY_RESCALE=0 / VIBE_LP_BOUNCE_ALBEDO=0)
    static const bool no_snap = [] { const char* e = std::getenv("VIBE_NO_SKY_SNAP"); return e && e[0] == '1'; }();
    static const bool no_halb = [] { const char* e = std::getenv("VIBE_NO_HIT_ALBEDO"); return e && e[0] == '1'; }();
    const bool sky_rs  = !no_snap && lp_switch("VIBE_LP_SKY_RESCALE", rt_.lp_sky_rescale);
    const bool albedo  = !no_halb && lp_switch("VIBE_LP_BOUNCE_ALBEDO", rt_.lp_bounce_albedo);
    // Test hook VIBE_TEST_TOD_JUMP=FRAME:HOUR - at that frame the clock jumps to that hour (day / night
    // on), as the menu's time buttons do: a sudden sky change for the caches to answer.
    {
        static int jf = -2; static float jh = 0.0f;
        if (jf == -2) {
            jf = -1;
            if (const char* e = std::getenv("VIBE_TEST_TOD_JUMP")) { int f = 0; float h = 0.0f; if (std::sscanf(e, "%d:%f", &f, &h) == 2) { jf = f; jh = h; } }
        }
        if (jf >= 0 && int(frame_number_) == jf) {
            rt_.day_night_enabled = true; rt_.time_of_day = jh;
            log::infof("[light-port] test: clock jumped to %.2f h at frame %d", double(jh), jf);
        }
    }
    const bool lamps   = light_port_pick_on(rt_.lp_lamp_pick);      // (VIBE_OLD_LIGHTS=1: off - lights.cpp)
    const bool smarch  = lp_switch("VIBE_LP_SCREEN_MARCH", rt_.lp_screen_march);
    // (the screen march reads last frame's lit picture: on from the frame after one was kept)
    g_march_want = smarch;
    // VIBE_LEAF_SHADE_OLD=1: leaves / grass in ANY shadow lose 55 % of their sky light again (the
    // old rule; now only under a blocker within a few metres - deferred_lighting.frag 'canopy').
    static const bool leaf_shade_old = [] { const char* e = std::getenv("VIBE_LEAF_SHADE_OLD"); return e && e[0] == '1'; }();
    // VIBE_OLD_EYES=1: people's eyes as before 2026-12-01 (no cornea / iris refraction, no eye
    // material - shaders/people.glsl people_eye)
    static const bool old_eyes = [] { const char* e = std::getenv("VIBE_OLD_EYES"); return e && e[0] == '1'; }();
    const int bits = (contact ? 1 : 0) | (far_ao ? 2 : 0) | (leaf ? 4 : 0) | (albedo ? 8 : 0) |
                     (lamps ? 16 : 0) | ((smarch && light_port_prev_lit() != VK_NULL_HANDLE) ? 32 : 0) |
                     (leaf_shade_old ? 1024 : 0) | (old_eyes ? 4096 : 0) | gi_cache_bits(rt_) |
                     quad_share_bit(physical_device_, rt_.terrain_quad_share) |
                     light_vis_frame_bits(rt_, deferred_lighting_active_ && tlas_ != VK_NULL_HANDLE, frame_number_);      // (2048, 16384, 32768: the visibility pass - light_vis.cpp)
    // (the terrain's slot in the materials table: rt.cpp - after the brushes, when it is traced)
    d.lp_flags = glm::ivec4(bits, 0, tlas_includes_terrain_blas() ? int(world_.brushes.size()) : -1, 0);
    const glm::mat4& P = current_frame_view_.proj;
    d.lp_params = glm::vec4(vkpipe::std_p32(P), vkpipe::std_p22(P), 1.0f, -1.0f);       // (for standard depth: shaders/depth_conv.glsl)
    d.lp_vp = current_frame_view_.vp;

    // (the light list itself - lp_flags.y, .w, lp_params.w - is filled after the rest of the scene
    //  block: VulkanEngine::light_list_fill, lights.cpp)

    // A sudden drop of the sky's light (the reference game: more than 4x darker at once ->
    // the caches are scaled down rather than left to fade for seconds). The light the caches
    // hold comes from the sun and the sky; a drop that the caches would follow within a
    // fraction of a second (sunset over minutes) never trips it: the reference follows the
    // light slowly, and only a step larger than 4x in about a second does.
    {
        const glm::vec3 kLum(0.2126f, 0.7152f, 0.0722f);
        const float sun_up = std::max(d.sun_direction.y, 0.0f);
        const float cloud = std::clamp(d.crater_info.y, 0.0f, 1.0f);
        const float E = glm::dot(glm::vec3(d.sky_color), kLum) * 0.45f +
                        glm::dot(glm::vec3(d.sun_color), kLum) * d.sun_color.w * sun_up * (1.0f - 0.6f * cloud) +
                        glm::dot(glm::vec3(d.ambient), kLum) + 1e-4f;
        g_lp.cache_scale = 1.0f;
        if (g_sky_ref < 0.0f) g_sky_ref = E;
        if (sky_rs && E < g_sky_ref * 0.25f) {
            g_lp.cache_scale = std::max(E / g_sky_ref, 0.002f);
            g_sky_ref = E;
            ++g_rescales;
        } else {
            // (up at once - a brighter sky is no ghost; down slowly, ~1 s at 60 fps)
            g_sky_ref = E > g_sky_ref ? E : g_sky_ref + (E - g_sky_ref) * 0.05f;
        }
        d.lp_params.z = g_lp.cache_scale;
        static const bool lg = std::getenv("VIBE_LOG_LP") != nullptr;
        if ((lg && frame_number_ % 120 == 0) || g_lp.cache_scale < 1.0f)       // (a snap is rare: always logged)
            log::infof("[light-port] bits 0x%x  sky light %.4f (ref %.4f)  cache scale %.3f  rescales %d",
                       bits, double(E), double(g_sky_ref), double(g_lp.cache_scale), g_rescales);
    }
}

} // namespace vibe
