// The trail: where people and cars have just been, as two textures round the player.
//
// Grass that is walked or driven through leans away and comes back up by itself. For that the
// plants have to know, cheaply and for any number of walkers, where something pushed and which
// way - also a moment AFTER it has passed. This is how the reference game does it (its
// interaction shader GenerateTrailInteractionCS and GenerateTrailHeightAndDeformedTrailCS, read
// from the compiled shaders; this is our own code for it): top-down textures that follow the
// player, drawn again every frame from the last ones.
//
//   256 x 256 texels of 25 cm (a 64 m square).
//   The trail, RGBA16F (scene binding 41; last frame's at 42):
//     .xy  the direction things were pushed in (world x, z; unit length where .w > 0)
//     .z   how fast what pushed went (0 slow .. 1 a run or a car)
//     .w   how much the plants here are down (0 = standing, 1 = fully pushed over)
//   The heights, RG32F (scene binding 43; last frame's at 44):
//     .x   the underside of the body that pushed here (world y), .y its top
//          (nothing: +1e5, -1e5). A blade reacts only when its root lies between them - less
//          a metre, plus 20 cm: nothing bends under a bridge that is being crossed.
//   Every frame (grass_trail_update, before the world is drawn; shaders/grass_trail.frag and
//   grass_trail_h.frag):
//     - the old pictures are shifted by however many whole texels the window moved,
//     - .z and .w fall off with a half-life of 0.56 s (exp2(-1.7847 dt), the game's rate),
//     - every "pusher" (the player on foot, cars, the world's people and their cars: the
//       nearest twelve, a person 0.6 m, a car 2.1 m) stamps a disc: .w climbs under it at the
//       game's rate (faster the faster it moves), direction outward from its middle, turned
//       toward the way it moves; and its underside and top go into the heights, which are
//       kept for as long as the trail is.
//   (The game finds the bodies in a top-down picture of everything that moves; here they are
//   a list.)
//
// Who reads them: scatter.vert (the grass: tuft_cd.glsl - every blade turns about its root
// away from the push). The window's place goes to it in the plant draws' push constants
// (grass_trail_window).
//
// VIBE_NO_GRASS_TRAIL=1: nothing is stamped (the textures stay empty: plants stand).
// VIBE_TEST_TRAIL_R=<m>: the player's disc that wide (test shots with a standing camera).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/taa.h"
#include "engine/vk_engine/state/post_fx.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"
#include "npc/npc.h"
#include "engine/soil_tracks.h"
#include "engine/highway.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>

namespace vibe {

namespace {
constexpr uint32_t kTrailN     = 256;       // texels a side
constexpr float    kTrailTexel = 0.25f;     // metres a texel
constexpr VkFormat kTrailFormat  = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kHeightFormat = VK_FORMAT_R32G32_SFLOAT;
constexpr int      kTrailPushers = 12;      // (three matrices of the push-constant block)

// The heights' own objects (the engine has one trail; the trail's are members of the engine).
struct TrailHeights {
    VkImage        image[2] = {};           // [0] this frame's (binding 43), [1] last frame's (44)
    VmaAllocation  alloc[2] = {};
    VkImageView    view[2] = {};
    VkSampler      sampler = VK_NULL_HANDLE;
    VkPipeline     pipeline = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;
} g_th;

void make_image(VkDevice dev, VmaAllocator al, VkFormat fmt, VkImage& img, VmaAllocation& alloc, VkImageView& view) {
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = fmt;
    ici.extent = { kTrailN, kTrailN, 1 };
    ici.mipLevels = 1; ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(al, &ici, &aci, &img, &alloc, nullptr), "grass trail image");
    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = img;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = fmt;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vk_check(vkCreateImageView(dev, &vci, nullptr, &view), "grass trail view");
}
}  // namespace

void VulkanEngine::init_grass_trail() {
    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_LINEAR; si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    vk_check(vkCreateSampler(device_, &si, nullptr, &grass_trail_sampler_), "grass trail sampler");
    si.magFilter = VK_FILTER_NEAREST; si.minFilter = VK_FILTER_NEAREST;        // (heights are not blended across a body's edge)
    vk_check(vkCreateSampler(device_, &si, nullptr, &g_th.sampler), "grass trail height sampler");
    for (int l = 0; l < 4; ++l) {
        const bool h = l >= 2;
        VkImage& img = h ? g_th.image[l - 2] : grass_trail_image_[l];
        VkImageView& view = h ? g_th.view[l - 2] : grass_trail_view_[l];
        make_image(device_, allocator_, h ? kHeightFormat : kTrailFormat, img, h ? g_th.alloc[l - 2] : grass_trail_alloc_[l], view);
        // (empty and readable from the start: the bindings must be valid before the first frame)
        vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
            vkinit::transition_image(cb, img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkClearColorValue zero{};
            if (h) { zero.float32[0] = 1e5f; zero.float32[1] = -1e5f; }
            VkImageSubresourceRange all{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdClearColorImage(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &all);
            vkinit::transition_image(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        });
        VkDescriptorImageInfo ii{};
        ii.sampler = h ? g_th.sampler : grass_trail_sampler_;
        ii.imageView = view;
        ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = scene_desc_set_;
        w.dstBinding = 41 + uint32_t(l);
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    }
    std::string sd = VIBE_SHADER_DIR;
    grass_trail_frag_ = vkpipe::load_shader_module(device_, sd + "/grass_trail.frag.spv");
    g_th.frag = vkpipe::load_shader_module(device_, sd + "/grass_trail_h.frag.spv");
    vkpipe::GraphicsPipelineConfig cfg{};
    cfg.vert = taa_->vert_module;            // (the full-screen triangle)
    cfg.layout = pipeline_layout_;
    cfg.cull = VK_CULL_MODE_NONE;
    cfg.depth_test = false;
    cfg.depth_write = false;
    if (grass_trail_frag_) {
        cfg.frag = grass_trail_frag_;
        cfg.color_format = kTrailFormat;
        grass_trail_pipeline_ = vkpipe::build_graphics_pipeline(device_, cfg);
    }
    if (g_th.frag) {
        cfg.frag = g_th.frag;
        cfg.color_format = kHeightFormat;
        g_th.pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
    }
    if (!grass_trail_pipeline_ || !g_th.pipeline) log::warnf("[grass-trail] shader or pipeline missing - plants will not bend");
    else log::info("grass trail built (64 m round the player, 25 cm a texel)");
}

void VulkanEngine::destroy_grass_trail() {
    if (grass_trail_pipeline_) vkDestroyPipeline(device_, grass_trail_pipeline_, nullptr);
    if (grass_trail_frag_)     vkDestroyShaderModule(device_, grass_trail_frag_, nullptr);
    if (grass_trail_sampler_)  vkDestroySampler(device_, grass_trail_sampler_, nullptr);
    if (g_th.pipeline) vkDestroyPipeline(device_, g_th.pipeline, nullptr);
    if (g_th.frag)     vkDestroyShaderModule(device_, g_th.frag, nullptr);
    if (g_th.sampler)  vkDestroySampler(device_, g_th.sampler, nullptr);
    for (int l = 0; l < 2; ++l) {
        if (grass_trail_view_[l])  vkDestroyImageView(device_, grass_trail_view_[l], nullptr);
        if (grass_trail_image_[l]) vmaDestroyImage(allocator_, grass_trail_image_[l], grass_trail_alloc_[l]);
        grass_trail_view_[l] = VK_NULL_HANDLE; grass_trail_image_[l] = VK_NULL_HANDLE; grass_trail_alloc_[l] = nullptr;
        if (g_th.view[l])  vkDestroyImageView(device_, g_th.view[l], nullptr);
        if (g_th.image[l]) vmaDestroyImage(allocator_, g_th.image[l], g_th.alloc[l]);
    }
    g_th = TrailHeights{};
    grass_trail_pipeline_ = VK_NULL_HANDLE; grass_trail_frag_ = VK_NULL_HANDLE; grass_trail_sampler_ = VK_NULL_HANDLE;
}

// The window as the plant shaders need it: xy = the world x, z of its corner, z = 1 / its side
// in metres, w = 1 when there is a trail to read.
glm::vec4 VulkanEngine::grass_trail_window() const {
    return glm::vec4(grass_trail_org_.x, grass_trail_org_.y, 1.0f / (float(kTrailN) * kTrailTexel),
                     grass_trail_pipeline_ && g_th.pipeline ? 1.0f : 0.0f);
}

// Once a frame, before anything that reads the trail is drawn.
void VulkanEngine::grass_trail_update(VkCommandBuffer cmd) {
    if (grass_trail_pipeline_ == VK_NULL_HANDLE || g_th.pipeline == VK_NULL_HANDLE) return;
    static const bool off = std::getenv("VIBE_NO_GRASS_TRAIL") != nullptr;
    const float dt = std::clamp(anim_time_ - grass_trail_time_, 0.0f, 0.25f);
    grass_trail_time_ = anim_time_;

    // ---- The window: centred on the player, moved in whole texels (so the old pictures are
    // shifted without being blurred) ----
    const glm::vec3 eye = player_.eye_position();
    const glm::vec2 prev_org = grass_trail_org_;
    const float half = 0.5f * float(kTrailN) * kTrailTexel;
    grass_trail_org_ = glm::floor((glm::vec2(eye.x, eye.z) - glm::vec2(half)) / kTrailTexel) * kTrailTexel;

    // ---- The pushers: xz, velocity xz; underside, top; radius. The nearest twelve. ----
    struct Pusher { glm::vec4 p; glm::vec2 h; float r; float d2; bool player_car = false; bool air = false; };
    std::vector<Pusher> all;
    auto add = [&](glm::vec3 p, glm::vec2 vel, float r, float bottom, float top) {
        const float dx = p.x - eye.x, dz = p.z - eye.z;
        // ([marks2 2026-12-05] out to 256 m (soil_tracks.h kStampReach) for the tyre tracks in the world's tiles; the plants'
        //  pushers and the fine window take the nearest only)
        if (std::abs(dx) > soil_tracks::kStampReach || std::abs(dz) > soil_tracks::kStampReach) return;
        all.push_back({ glm::vec4(p.x, p.z, vel.x, vel.y), glm::vec2(bottom, top), r, dx * dx + dz * dz });
    };
    constexpr float kPerson = 0.6f, kCar = 2.1f;        // (0.6 m: the game's radius for its player)
    if (!off && globe::current().home) {
        // The player on foot (not in a car's seat).
        if (!body_seated_) {
            // (VIBE_TEST_TRAIL_R=<m>: a wider disc, to see the plants round a standing camera go down)
            static const float test_r = std::getenv("VIBE_TEST_TRAIL_R") ? float(std::atof(std::getenv("VIBE_TEST_TRAIL_R"))) : 0.0f;
            add(eye, glm::vec2(player_.velocity.x, player_.velocity.z), test_r > 0.0f ? test_r : kPerson, eye.y - 1.7f, eye.y + 0.1f);
            // [2026-12-06] in the air (a jump, a fall, free flight) the player leaves no footprints: free flight goes at
            // kilometres a second high up, and a frame's "footprint" was a line of hundreds of metres pressed into the soil
            // field - frames of seconds on the way to space (soil_field.h stamp_one)
            if (!all.empty() && (fly_mode_ || (!player_.on_ground && player_.position.y - 0.9f - people_ground(eye.x, eye.z) > 0.5f))) all.back().air = true;
        }
        // Cars: a disc under the body; their speed from where they were a frame ago.
        static std::vector<glm::vec3> cars_prev;
        std::vector<glm::vec3> cars;
        jeep_positions(cars);
        for (size_t i = 0; i < cars.size(); ++i) {
            const glm::vec3& p = cars[i];
            glm::vec2 vel(0.0f);
            if (cars_prev.size() == cars.size() && dt > 1e-4f) {
                vel = glm::vec2(p.x - cars_prev[i].x, p.z - cars_prev[i].z) / dt;
                if (glm::dot(vel, vel) > 80.0f * 80.0f) vel = glm::vec2(0.0f);      // (put somewhere else, not driven there)
            }
            add(p, vel, kCar, p.y - 1.2f, p.y + 1.0f);
            if (!all.empty() && all.back().r == kCar && all.back().p.x == p.x && all.back().p.y == p.z) all.back().player_car = true;      // ([ruts] its wheels are stamped one by one)
        }
        cars_prev = cars;
        // The people and cars of the world (npc_world.cpp).
        for (const npc::View& v : npc_views_) {
            if (v.hidden) continue;
            const glm::vec2 fw(std::sin(v.yaw), -std::cos(v.yaw));
            const bool car = v.kind == npc::Kind::Car;
            add(v.pos, fw * v.speed, car ? kCar : kPerson, v.pos.y - 0.2f, v.pos.y + (car ? 1.6f : 1.8f));
        }
    }
    std::sort(all.begin(), all.end(), [](const Pusher& a, const Pusher& b) { return a.d2 < b.d2; });
    const int n = int(std::min<size_t>(all.size(), kTrailPushers));
    // (pushers 8..11 are people in the shaders: the cars go first)
    std::stable_sort(all.begin(), all.begin() + n, [](const Pusher& a, const Pusher& b) { return a.r > b.r; });
    glm::vec4 push[kTrailPushers] = {}, push_h[kTrailPushers] = {};
    float     radius[8] = {};
    for (int i = 0; i < n; ++i) {
        const Pusher& P = all[size_t(i)];
        push[i] = P.p;
        push_h[i] = glm::vec4(P.p.x, P.p.y, P.h.x, P.h.y);
        if (i < 8) radius[i] = P.r;
    }

    // ---- Draw them: into [0], reading last frame's [1]; then keep a copy as the next "last".
    // The trail first: the heights read this frame's trail. ----
    const VkImageLayout RO = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, CA = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkImageLayout TS = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, TD = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    PushConstants pc{};          // (as the two shaders read the block)
    pc.color = glm::vec4(grass_trail_org_, prev_org);
    pc.emissive = glm::vec4(dt, float(n), kTrailTexel, float(kTrailN));
    pc.tex_params = glm::vec4(radius[0], radius[1], radius[2], radius[3]);
    pc.grass_params = glm::vec4(radius[4], radius[5], radius[6], radius[7]);
    for (int pass = 0; pass < 2; ++pass) {
        VkImage*     img  = pass == 0 ? grass_trail_image_ : g_th.image;
        VkImageView* view = pass == 0 ? grass_trail_view_ : g_th.view;
        const glm::vec4* src = pass == 0 ? push : push_h;
        vkinit::transition_image(cmd, img[0], RO, CA);
        VkClearValue cv{};
        VkRenderingAttachmentInfo att = vkinit::color_attachment_info(view[0], &cv, CA);
        VkRenderingInfo ri{};
        ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea = { {0, 0}, { kTrailN, kTrailN } };
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &att;
        vkCmdBeginRendering(cmd, &ri);
        VkViewport vp{};
        vp.width = float(kTrailN); vp.height = float(kTrailN); vp.minDepth = 0.0f; vp.maxDepth = 1.0f;
        vkCmdSetViewport(cmd, 0, 1, &vp);
        VkRect2D sc{ {0, 0}, { kTrailN, kTrailN } };
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass == 0 ? grass_trail_pipeline_ : g_th.pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &scene_desc_set_, 0, nullptr);
        for (int i = 0; i < 4; ++i) { pc.mvp[i] = src[i]; pc.model[i] = src[4 + i]; pc.prev_mvp[i] = src[8 + i]; }
        vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);

        vkinit::transition_image(cmd, img[0], CA, TS);
        vkinit::transition_image(cmd, img[1], RO, TD);
        VkImageCopy r{};
        r.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        r.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        r.extent = { kTrailN, kTrailN, 1 };
        vkCmdCopyImage(cmd, img[0], TS, img[1], TD, 1, &r);
        vkinit::transition_image(cmd, img[1], TD, RO);
        vkinit::transition_image(cmd, img[0], TS, RO);
    }

    // ---- Tracks in snow and sand (post_fx.cpp post_fx_tracks): from EVERY body in the window
    // (not only the twelve the plants see), nearest first: a car's four wheels (from its heading,
    // while it moves), a person's two feet (a line each, a hip's width apart, across its heading)
    // and the parts of a body that fell (ragdoll.cpp), where they lie on the ground. Each a short
    // capsule back along this frame's move, so a fast car leaves an unbroken rut. ----
    {
        std::vector<glm::vec4> trk;
        const size_t cap = 2 * size_t(PostFxState::kTrkMaxStamps);
        // (`press`: the wear it adds to the SOIL a pass - tyre tracks in earth, grass and mud: engine/soil_tracks.h)
        auto stamp = [&](glm::vec2 p, glm::vec2 back, float r, float depth, float press = 0.0f, float most = 0.0f) {
            if (trk.size() + 2 > cap) return;
            trk.push_back(glm::vec4(p, back));
            trk.push_back(glm::vec4(r, depth, press, most));      // ([ruts] z: the soil's wear a pass - 0 on a hard road: no tile either -, w: the most wear)
        };
        // The fallen first (few, and they lie still: a hollow the shape of the body).
        for (size_t k = 0; physics_ && k < corpses_.size(); ++k) {
            const Corpse& c = corpses_[k];
            if (!c.rag) continue;
            for (int part = 0; part < kCorpseParts; ++part) {
                glm::vec3 p = c.p0[part]; glm::quat q = c.q0[part];
                physics_->ragdoll_part(c.rag, size_t(part), p, q);
                if (std::abs(p.x - eye.x) > half || std::abs(p.z - eye.z) > half) continue;
                const float r = std::max(c.rad[part], 0.06f);
                // (a part lying on the ground - within its radius and a little of it - presses its capsule in; one held up does not)
                if (p.y - r - people_ground(p.x, p.z) > 0.12f) continue;
                const glm::vec3 ax = (q * glm::inverse(c.q0[part])) * c.half0[part];       // (half the capsule's axis, as corpse_bolt_hits)
                stamp(glm::vec2(p.x + ax.x, p.z + ax.z), glm::vec2(2.0f * ax.x, 2.0f * ax.z), r * 1.15f, 0.6f * r);
            }
        }
        int hard_n = 0, asked_n = 0; double hard_us = 0.0;      // ([marks3] cars on a hard road / asked, the time the asking took)
        // [ruts 2026-12-05] WHAT KIND OF GROUND a wheel presses (engine/soil_tracks.h press_of: how much a pass, how deep at
        // most): a bridge's deck, a paved pad, the castle road's paving or a road's asphalt - none; the haul road - firm; the
        // race track, the hill track - loose; the open land - a field. Wet (standing water) presses deeper: mud.
        const float puddle = env_ ? env_->ws.puddle : 0.0f;
        // [paving 2026-12-05] the paved places that are no road line - drive pads, the footprints the grass is cut out of
        // (aprons, the launch pad, forecourts, car parks): soil_tracks.h Paving, the drawing's own rectangles
        static soil_tracks::Paving paving;
        static size_t paving_n[2] = { size_t(-1), size_t(-1) };
        static uint64_t paving_gen = ~0ull;      // (the lists are the chart's: pkg_lists_gen counts when they are written again)
        if (paving_n[0] != drive_pads_.size() || paving_n[1] != home_grass_cuts_.size() || paving_gen != pkg_lists_gen()) {
            paving_gen = pkg_lists_gen();
            paving.pads.clear(); paving.cuts.clear();
            for (const DrivePad& p : drive_pads_) paving.pads.push_back({ p.x0, p.z0, p.x1, p.z1 });
            for (const glm::vec4& c : home_grass_cuts_) paving.cuts.push_back({ std::min(c.x, c.z), std::min(c.y, c.w), std::max(c.x, c.z), std::max(c.y, c.w) });
            paving_n[0] = drive_pads_.size(); paving_n[1] = home_grass_cuts_.size();
        }
        auto press_at = [&](float x, float z) -> soil_tracks::Press {
            bool hard = false, dirt = false, deck = false;
            float wk = 1.0f, road_d = 1e30f;
            if (highway::ready()) {
                float dh = 0.0f;
                deck = highway::deck(x, z, dh);
                dirt = !deck && highway::on_dirt(x, z);
                if (dirt) { float d = 0.0f, h = 0.0f, sa = 0.0f; int line = -1; if (highway::nearest(x, z, 64.0f, d, h, sa, line) && line >= 0) wk = highway::line_width(line); }
                else if (!deck) road_d = highway::distance(x, z);
            }
            const bool pad = !deck && paving.pad_at(x, z);
            hard = soil_tracks::hard_ground(deck, dirt, road_d, pad, !deck && !pad && !dirt && paving.cut_at(x, z));
            const Road& R = castle_road_;
            if (!hard && R.pts.size() >= 2 && x >= R.paved_bb_min.x - 1.0f && z >= R.paved_bb_min.y - 1.0f && x <= R.paved_bb_max.x + 1.0f && z <= R.paved_bb_max.y + 1.0f) {
                float best = 1e30f;
                for (size_t k = 0; k + 1 < R.pts.size(); ++k) {
                    const glm::vec2 a(R.pts[k].x, R.pts[k].z), ab = glm::vec2(R.pts[k + 1].x, R.pts[k + 1].z) - a;
                    const float u = glm::clamp(glm::dot(glm::vec2(x, z) - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
                    best = std::min(best, glm::length(glm::vec2(x, z) - (a + ab * u)));
                }
                hard = best < R.half_width + 0.2f;
            }
            return soil_tracks::press_of(soil_tracks::ground_kind(hard, dirt, wk), puddle);
        };
        // [ruts 2026-12-05] THE PLAYERS' CARS: each wheel where it is on the car (its body and wheel_pos - the place the physics
        // has it, the same on every machine from the car's replicated pose), at any distance (the other player's ruts must be
        // in this machine's field too: soil_field.h "the same on every machine"), while it touches the ground.
        {
            static std::vector<std::array<glm::vec2, 4>> wprev;
            static std::vector<uint8_t> wok;
            wprev.resize(jeep_all_.size()); wok.resize(jeep_all_.size(), 0);
            for (size_t c = 0; c < jeep_all_.size(); ++c) {
                const JeepState& J = *jeep_all_[c];
                if (!J.posed) { wok[c] = 0; continue; }
                std::array<glm::vec2, 4> now{};
                const float r = std::clamp(0.5f * J.wheel_width, 0.10f, 0.22f);
                bool moved = false;
                for (int k = 0; k < 4; ++k) {
                    const glm::vec3 w = glm::vec3(J.st.body * glm::vec4(J.wheel_pos[k], 1.0f));
                    now[size_t(k)] = glm::vec2(w.x, w.z);
                    const glm::vec2 back = now[size_t(k)] - wprev[c][size_t(k)];
                    const float bl = glm::length(back);
                    if (!wok[c] || bl < 1e-4f || bl > 3.0f) continue;      // (standing; or put somewhere else, not driven there)
                    moved = true;
                    if (w.y - J.wheel_radius - car_ground(w.x, w.z) > 0.25f) continue;      // (in the air over a jump: no rut)
                    const soil_tracks::Press pr = press_at(w.x, w.z);
                    hard_n += pr.press <= 0.0f ? 1 : 0;
                    stamp(now[size_t(k)], back, r, 0.10f, pr.press, pr.cap);      // (on a hard road: the snow's rut only)
                }
                asked_n += moved ? 1 : 0;
                wprev[c] = now; wok[c] = 1;
            }
        }
        int n_fine = -1;      // ([marks2] the stamps for the fine window: those of the bodies within it - the nearest come first)
        for (const Pusher& B : all) {
            if (B.player_car) continue;      // ([ruts] stamped above, wheel by wheel)
            if (B.air) continue;             // (the player off the ground: no prints)
            if (n_fine < 0 && B.d2 > 2.0f * half * half) n_fine = int(trk.size() / 2);
            const glm::vec2 pos(B.p.x, B.p.y), vel(B.p.z, B.p.w);
            const float sp = glm::length(vel);
            const glm::vec2 back = vel * dt;
            // [marks3 2026-12-05] a body on a hard road (asphalt, its paving, a ramp, a bridge's deck) claims no tile of the
            // soil's tracks in the world: the highway's traffic had the 64 slots full in seconds (soil_tracks.h claims_tile).
            // [ruts 2026-12-05] and wears no soil: the kind of ground under the car says how much a pass presses (press_at).
            soil_tracks::Press pr{ 0.0f, 0.0f };
            if (B.r > 1.0f && sp >= 0.3f) {
                const auto q0 = std::chrono::steady_clock::now();
                pr = press_at(pos.x, pos.y);
                hard_n += pr.press <= 0.0f ? 1 : 0; ++asked_n;
                hard_us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - q0).count();
            }
            if (B.r > 1.0f) {
                if (sp < 0.3f) continue;
                const glm::vec2 fw = vel / sp, rt(-fw.y, fw.x);
                for (int k = 0; k < 4; ++k)
                    stamp(pos + fw * ((k < 2) ? 1.3f : -1.3f) + rt * ((k & 1) ? 0.78f : -0.78f), back, 0.15f, 0.10f, pr.press, pr.cap);   // (a tyre's width, 10 cm deep in snow)
            } else {
                // Two feet 9 cm either side of the line walked, each a 7 cm wide print 6 cm deep (standing still: two hollows)
                const glm::vec2 fw = sp > 0.2f ? vel / sp : glm::vec2(0.0f, -1.0f), rt(-fw.y, fw.x);
                const float fcap = soil_tracks::wear_for_depth(0.02f);      // ([ruts] a path trodden in: 2 cm at most)
                stamp(pos + rt * 0.09f, back, 0.075f, 0.06f, soil_tracks::kFootPress, fcap);
                stamp(pos - rt * 0.09f, back, 0.075f, 0.06f, soil_tracks::kFootPress, fcap);
            }
        }
        if (static const bool lg = std::getenv("VIBE_LOG_TRACKS") != nullptr; lg && frame_number_ % 120 == 0) {      // VIBE_LOG_TRACKS=1: every 120 frames the tracks' stamps - bodies, wheel stamps, the nearest car's speed (soil marks)
            int wheels = 0; float near_sp = -1.0f, near_d2 = 1e30f;
            for (size_t i = 0; i + 1 < trk.size(); i += 2) if (trk[i + 1].z > soil_tracks::kFootPress) ++wheels;
            for (const Pusher& B : all) if (B.r > 1.0f && B.d2 < near_d2) { near_d2 = B.d2; near_sp = glm::length(glm::vec2(B.p.z, B.p.w)); }
            log::infof("[tracks] frame %d: %zu bodies, %zu stamps (%d wheels), nearest car %.1f m off at %.1f m/s, dt %.4f, eye (%.1f, %.1f); %d of %d moving cars on a hard road (no tile), %.0f us to ask",
                       int(frame_number_), all.size(), trk.size() / 2, wheels, double(std::sqrt(near_d2)), double(near_sp), double(dt), double(eye.x), double(eye.z), hard_n, asked_n, hard_us);
        }
        pfx_->trk_n_fine = n_fine < 0 ? int(trk.size() / 2) : n_fine;
        post_fx_tracks(cmd, trk, eye);
    }
}

}  // namespace vibe
