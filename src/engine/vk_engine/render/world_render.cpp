// Per-frame frame-view computation + the raster render passes: depth
// pre-pass, half-rate shadow pass, raymarched terrain/grass compose, and
// the main render_world color pass that emits every cube/cylinder draw.
// Split out of the old monolithic world.cpp (maintainability pass).

#include "engine/vk_pipelines.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/prim_stats.h"
#include "engine/cpu_prof.h"
#include "engine/vk_engine/state/terrain_raymarch.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/vk_engine/state/plants_first.h"
#include "engine/vk_engine/river_stream.h"
#include "engine/gltf_loader.h"
#include "engine/grass.h"
#include "engine/skybox.h"
#include "engine/terrain.h"
#include "engine/texture.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <future>
#include "engine/veg_lod.h"
#include <limits>
#include <utility>
#include <vector>

namespace vibe {


// Per-frame camera state shared across the three render passes
// (terrain_raymarch_lr, world depth pre-pass, world color pass). draw()
// calls this once before any of them; each pass reads the cached
// `current_frame_view_`. Bit-identical between passes so the LESS_OR_EQUAL
// depth test survives.
// A blow to the view (engine/cam_shake.h): trauma 0..1 and the way it throws the view. Scaled by the setting when applied.
void VulkanEngine::view_shake_add(float trauma, glm::vec3 dir, const char* why) {
    if (!(trauma > 0.003f)) return;
    cam_shake::add(view_shake_, trauma, dir);
    if (static const bool lg = std::getenv("VIBE_LOG_SHAKE") != nullptr; lg)
        log::infof("[shake] frame %d: +%.3f trauma (%s), now %.3f, thrown (%.2f, %.2f, %.2f)", int(frame_number_), double(trauma), why, double(view_shake_.trauma), double(view_shake_.dir.x), double(view_shake_.dir.y), double(view_shake_.dir.z));
}

VulkanEngine::FrameView VulkanEngine::compute_frame_view() {
    FrameView fv{};
    float aspect = static_cast<float>(render_extent_.width) /
                   static_cast<float>(render_extent_.height);
    constexpr float kFixedDt = 1.0f / 120.0f;
    float alpha = physics_accumulator_ / kFixedDt;
    if (alpha < 0.0f) alpha = 0.0f;
    if (alpha > 1.0f) alpha = 1.0f;
    fv.render_pos = glm::mix(prev_player_position_, player_.position, alpha);

    glm::vec3 saved = player_.position;
    player_.position = fv.render_pos;
    // The step ease between the same two ticks with the same weight (2026-12-08): the body was drawn between
    // them and the ease was not, so at every step up the eye dipped for a frame by the part of the riser the
    // position had not yet reached (up to 15 cm on the beach's stairs - the jerk the owner saw going up).
    const float saved_ease = player_.step_smooth_offset;
    player_.step_smooth_offset = glm::mix(player_.step_smooth_prev, saved_ease, alpha);
    fv.view = player_.view_matrix();
    // The seat view rolls with the car (jeep.cpp jeep_after_sim): a turn about the line of sight.
    if (const float vr = jeep_view_roll() + pilot_view_roll(); vr != 0.0f) fv.view = glm::rotate(glm::mat4(1.0f), vr, glm::vec3(0.0f, 0.0f, 1.0f)) * fv.view;
    // Third person: the camera over the shoulder, behind the body (tps.cpp; on foot and swimming only)
    const bool tps_view = tps_camera(fv.view);
    // A CRASH, a hard landing, a jolt, a blast, a rocket's rumble (2026-12-03; engine/cam_shake.h): the view turns by smooth noise, is pushed the way
    // the blow went and swings back; the eye moves with it (below). Once a frame; the HUD is not part of this.
    {
        const glm::mat4 inv = glm::inverse(fv.view);
        if (view_shake_frame_ != uint64_t(frame_number_)) {
            view_shake_frame_ = uint64_t(frame_number_);
            if (static const char* ts = std::getenv("VIBE_TEST_SHAKE"); ts) { int at = 0; float tr = 0.6f; std::sscanf(ts, "%d,%f", &at, &tr); if (int(frame_number_) == at) view_shake_add(tr, -glm::vec3(inv[2]), "test"); }
            view_shake_out_ = cam_shake::step(view_shake_, last_frame_dt_, rt_.camera_shake * 0.01f, jeep_cockpit(), glm::vec3(inv[0]), glm::vec3(inv[1]), -glm::vec3(inv[2]));
            if (static const bool lg = std::getenv("VIBE_LOG_SHAKE") != nullptr; lg && (view_shake_.trauma > 0.0f || glm::length(view_shake_out_.offset) > 1e-4f))
                log::infof("[shake] frame %d: trauma %.3f, turn pitch %+.2f yaw %+.2f roll %+.2f deg, push %.1f cm, fov %+.2f deg", int(frame_number_), double(view_shake_.trauma),
                           double(glm::degrees(view_shake_out_.pitch)), double(glm::degrees(view_shake_out_.yaw)), double(glm::degrees(view_shake_out_.roll)), double(glm::length(view_shake_out_.offset) * 100.0f), double(view_shake_out_.fov_deg));
        }
        const cam_shake::Out& o = view_shake_out_;
        if (o.pitch != 0.0f || o.yaw != 0.0f || o.roll != 0.0f || o.offset != glm::vec3(0.0f)) {
            const glm::mat4 turn = glm::rotate(glm::mat4(1.0f), o.pitch, glm::vec3(1, 0, 0)) * glm::rotate(glm::mat4(1.0f), o.yaw, glm::vec3(0, 1, 0)) * glm::rotate(glm::mat4(1.0f), o.roll, glm::vec3(0, 0, 1));
            fv.view = turn * fv.view * glm::translate(glm::mat4(1.0f), -o.offset);
        }
    }
    // Capture eye position with the lerped body pos still active so
    // raymarched passes (camera_pos in scene UBO) match the smoothed
    // view matrix. Without this the raw physics-tick eye is ahead of
    // the lerped camera and grass/terrain visibly lag rasterised geo.
    fv.eye_pos = player_.eye_position();
    fv.eye_pos += view_shake_out_.offset;       // (the crash shake's push: the view above and the eye the raymarched passes use move together)
    // First person on foot: the camera bob of the feet's plants (player_body.cpp body_cam_bob_ from
    // CharacterAnimator::fp_camera_bob - a dip and a sway to the planted foot at each step, a little
    // roll). Moved together: the view and the eye the raymarched passes use.
    if (!tps_view && body_cam_bob_ != glm::vec4(0.0f)) {
        const glm::vec3 b(body_cam_bob_);
        fv.eye_pos += glm::transpose(glm::mat3(fv.view)) * b;       // (view space -> world, before the roll)
        fv.view = glm::rotate(glm::mat4(1.0f), body_cam_bob_.w, glm::vec3(0.0f, 0.0f, 1.0f)) * glm::translate(glm::mat4(1.0f), -b) * fv.view;
    }
    // In a bed: first person the eye on the pillow, looking up; third person a camera by the bed - player/sleep.cpp.
    glm::vec3 bed_eye(0.0f); glm::mat4 bed_view(1.0f);
    const bool in_bed = sleep_view(bed_eye, bed_view);
    if (in_bed) { fv.view = bed_view; if (!tps_view) fv.eye_pos = bed_eye; }
    // On a seat: first person the eye low in it (the posed head when there is one); third person an orbit round him - player/seat.cpp.
    glm::vec3 seat_eye(0.0f); glm::mat4 seat_v(1.0f);
    const bool on_seat = !in_bed && seat_view(seat_eye, seat_v, tps_view);
    if (on_seat) { fv.view = seat_v; if (!tps_view) fv.eye_pos = seat_eye; }
    player_eye_drawn_ = fv.eye_pos;               // (the player's own eye, wherever the camera is)
    if (static const bool le = std::getenv("VIBE_LOG_EYE") != nullptr; le) {      // VIBE_LOG_EYE=1: every frame the eye as drawn (x, y), the body's lerped centre, the step ease and the feet's camera bob - stairs' smoothness (docs/ARCHITECTURE.md "Stairs")
        static float t = 0.0f; t += last_frame_dt_;
        log::infof("[eye] %llu %.4f x %.3f z %.3f eye %.4f body %.4f ease %.4f bob %.4f ground %d", static_cast<unsigned long long>(frame_number_), double(t),
                   double(fv.eye_pos.x), double(fv.eye_pos.z), double(fv.eye_pos.y), double(fv.render_pos.y), double(player_.step_smooth_offset), double(body_cam_bob_.y), int(player_.on_ground));
    }
    if (tps_view) fv.eye_pos = in_bed ? bed_eye : on_seat ? seat_eye : tps_camera_pos();
    // A STORY SCENE's camera (story/story.cpp): its eye, its view and (below) its lens, over everything of the player's.
    glm::vec3 story_eye(0.0f); glm::mat4 story_vw(1.0f); float story_fov = 0.0f;
    const bool story_cam = story_view(story_eye, story_vw, story_fov);
    if (story_cam) { fv.view = story_vw; fv.eye_pos = story_eye; }
    if (glm::vec3 lab_eye; !story_cam && animlab_view(fv.render_pos, lab_eye, fv.view)) fv.eye_pos = lab_eye;      // (the animation lab's side, top and orbit cameras: player/animlab.cpp)
    player_.position = saved;
    player_.step_smooth_offset = saved_ease;
    // From the air the far plane moves out (the near plane stays: the weapon in the hand).
    // Depth this far out is coarse (metres), which is fine for objects a few pixels tall;
    // the limits follow from where terrain_raymarch.frag clamps its depth.
    // (2026-11-25: the far plane is 30 km at every height. It was 1500 m up to 1 km altitude:
    // with the near plane at 0.05 the depth 0.99999 - which every pass reads as "sky" - then lay
    // 1154 m out, so nothing could be drawn beyond that on the ground; far trees ended there.
    // At 30 km it lies 4.3 km out and the terrain's own clamp, 0.999989, at 3.9 km. The depth's
    // resolution is set by the near plane and does not change. The shaders that turn the
    // terrain's depth into a distance by hand carry the matching constant, 1.0000016667
    // = far / (far - near): terrain_rm_upscale.glsl, terrain_rm_resolve.frag,
    // terrain_raymarch_compose.frag - change them together with this.)
    view_far_   = 30000.0f;
    object_far_ = std::min(view_far_ - 50.0f, 3800.0f);
    // The terrain's distance LOD (fewer octaves of the height formula beyond a few hundred metres) is a
    // saving for the view along the ground. From the air it showed: a smoothed version of the land
    // under the camera inside 1.5 km and the full one (raymarch_far) beyond, the border between the
    // two sweeping over the land while climbing. Airborne, the LOD distances move out of range.
    rm_air_lod_k_ = 1.0f + 40.0f * glm::smoothstep(80.0f, 350.0f, fv.eye_pos.y - rt_.water_level);
    // Aiming narrows the view a little: 0.72 of the view's height (VIBE_AIM_FOV=<vertical degrees>
    // instead; it was a fixed 62 against the old vertical 80).
    {
        static const float kAimFovEnv = std::getenv("VIBE_AIM_FOV") ? glm::clamp(float(std::atof(std::getenv("VIBE_AIM_FOV"))), 20.0f, 100.0f) : -1.0f;
        const float base_fov = rt_.fov_vertical_deg();
        const float aim_fov = kAimFovEnv > 0.0f ? kAimFovEnv : glm::degrees(2.0f * std::atan(0.72f * std::tan(glm::radians(base_fov) * 0.5f)));
        const float dtz = glm::clamp(last_frame_dt_, 0.0f, 0.1f);
        aim_zoom_ += ((body_aim_ ? 1.0f : 0.0f) - aim_zoom_) * (1.0f - std::exp(-dtz / 0.07f));
        view_fov_deg_ = glm::mix(base_fov, aim_fov, glm::smoothstep(0.0f, 1.0f, aim_zoom_));
        view_fov_deg_ = std::min(view_fov_deg_ + jeep_fov_extra() + view_shake_out_.fov_deg, 115.0f);       // (driving: a little wider with speed and the boost - jeep.cpp)
        if (tps_view) { glm::vec3 te; glm::mat4 tv; float tf = 0.0f; if (talk_view(te, tv, tf)) view_fov_deg_ = tf; }      // (a talk's film camera: its lens - people/talk.cpp)
        if (story_cam) view_fov_deg_ = story_fov;
    }
#ifdef VIBE_REVZ
    // (reversed depth: the same two planes the other way round - the near plane at 1, the far at 0. The
    //  buffer then holds exactly 1 - what it held, and resolves the distance: shaders/depth_conv.glsl)
    fv.proj = glm::perspective(glm::radians(view_fov_deg_), aspect, view_far_, 0.05f);
#else
    fv.proj = glm::perspective(glm::radians(view_fov_deg_), aspect, 0.05f, view_far_);
#endif
    fv.proj[1][1] *= -1.0f;
    if (rt_.taa_jitter_enabled || rt_.fsr2_enabled) {
        auto halton = [](int b, int i) {
            float f = 1.0f, r = 0.0f;
            while (i > 0) { f /= float(b); r += f * float(i % b); i /= b; }
            return r;
        };
        // FSR2 path: phase length scales with the upscale ratio so the
        // jitter fully covers each output pixel over `phase_count`
        // frames. Default formula: ceil(8 * (display / render)^2).
        // For 1.0x = 8 samples, 0.67x = 18, 0.5x = 32.
        // TAA path: keeps the original 16-sample loop.
        int phase_count;
        float strength;
        if (rt_.fsr2_enabled) {
            float ratio = static_cast<float>(swapchain_extent_.width) /
                          static_cast<float>(std::max(1u, render_extent_.width));
            phase_count = static_cast<int>(std::ceil(8.0f * ratio * ratio));
            phase_count = std::max(8, std::min(64, phase_count));
            strength    = 1.0f;   // full sub-pixel for FSR2
        } else {
            phase_count = 16;
            strength    = rt_.taa_jitter_strength;
        }
        int idx = static_cast<int>(frame_number_ % phase_count) + 1;
        float jx = (halton(2, idx) - 0.5f) * 2.0f * strength /
                   static_cast<float>(render_extent_.width);
        float jy = (halton(3, idx) - 0.5f) * 2.0f * strength /
                   static_cast<float>(render_extent_.height);
        fv.proj[2][0] += jx;
        fv.proj[2][1] += jy;
        // Stash for fsr2 dispatch (Phase 3 needs it for the
        // jitter-cancel reproject).
        fv.jitter = glm::vec2(jx, jy);
    }
    fv.vp = fv.proj * fv.view;
    // (inverted in double precision: with the far plane out at tens of km the matrix is too
    // ill-conditioned for a float inverse - positions rebuilt from depth wobbled from frame to frame)
    fv.inv_vp = glm::mat4(glm::inverse(glm::dmat4(fv.proj) * glm::dmat4(fv.view)));
    // Hoisted once-per-frame: inv_view (draw_viewmodel) + frustum (3
    // render passes used to each call extract_frustum on the same vp).
    fv.inv_view = glm::inverse(fv.view);
    fv.frustum = extract_frustum(fv.vp);
    return fv;
}

// The terrain passes' push constants (the hit pass, the ground pass and the water pass of one
// resolution must cast exactly the same rays: one place sets them). lr = the low-resolution pass.
void VulkanEngine::terrain_rm_push(VkCommandBuffer cmd, bool lr) {
    const FrameView& fv = current_frame_view_;
    const glm::mat4& vp = fv.vp;
    if (lr) {
        PushConstants pc{};
        pc.mvp      = vp;
        // Camera-relative (rotation only), as the full-resolution pass in render_world(): with the
        // full inverse the near and far points of a ray are both "camera + a little", and far
        // from the origin the difference - the ray's direction - lost its precision.
        pc.model    = glm::mat4(glm::inverse(glm::dmat4(fv.proj) * glm::dmat4(glm::dmat3(fv.view))));
        // (the temporal upscaler: the whole picture part of its pixel aside - the pixel at
        // uv then shows the scene at uv + lr_jit)
        if (tr_->lr_jit != glm::vec2(0.0f))
            pc.model = pc.model * glm::translate(glm::mat4(1.0f), glm::vec3(2.0f * tr_->lr_jit.x, 2.0f * tr_->lr_jit.y, 0.0f));
        pc.prev_mvp = prev_view_proj_valid_ ? prev_view_proj_ : vp;
        // Plateau half-extent must mirror the full-res raymarch path
        // (line ~2800) — otherwise the LR pass paints a much wider
        // plateau than the full-res one, and switching scale below 100%
        // makes the area around the castle visibly jump up to plateau
        // height. Was 28.0 (pre-shrink default), full-res was already 11.5.
        pc.color    = glm::vec4(0.0f, 0.0f, 11.5f, 22.0f);
        // emissive layout for the raymarch shader:
        //   x = step factor (0.15..0.8) — march step relative to SDF gap
        //   y = lod_near_m  — ray distance at which the FBM LOD ramp starts
        //   z = lod_far_m   — ray distance at which the FBM LOD ramp ends
        //   w = lod_min_oct — minimum octave count at far end of ramp
        pc.emissive = glm::vec4(
            std::clamp(rt_.terrain_raymarch_step_factor, 0.05f, 0.8f),
            std::max(1.0f, (rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_)),
            std::max((rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_) + 1.0f,
                     (rt_.terrain_raymarch_lod_far_m * rm_air_lod_k_)),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_lod_min_octaves, 2, 8)));
        pc.tex_params = glm::vec4(
            static_cast<float>(std::clamp(rt_.terrain_raymarch_max_steps, 60, 300)),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_shadow_steps, 16, 96)),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_octaves, 4, 24)),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_normal_octaves, 4, 32)));
        // grass_params slot repurposed for raymarch knobs:
        //   x = volumetric fog strength (0 = off)
        //   y = relaxation cone-stepping flag (>0.5 = on)
        //   z = fog god-ray self-shadow flag (>0.5 = on)
        //   w = water RT-reflection flag (>0.5 = march FBM in refl dir)
        pc.grass_params = glm::vec4(
            std::max(0.0f, rt_.terrain_raymarch_fog_strength),
            rt_.terrain_raymarch_relaxation ? 1.0f : 0.0f,
            rt_.terrain_raymarch_fog_godrays ? 1.0f : 0.0f,
            rt_.water_rt_reflections ? 1.0f : 0.0f);
        vkCmdPushConstants(cmd, pipeline_layout_,
                           kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        return;
    }
    const glm::mat4 prev_vp = prev_view_proj_;
        PushConstants pc{};
        pc.mvp = vp;
        // Reuse cached inverse from FrameView (was glm::inverse(vp) each
        // time -- same matrix as fv.inv_vp computed once in compute_frame_view).
        // Camera-relative (rotation only): the view rays must not depend on where the
        // camera is. With the full inverse the ray directions lost their precision
        // with altitude (the far and near points are both ~eye + something), and the
        // whole raymarched landscape shook from frame to frame when flying up.
        pc.model = glm::mat4(glm::inverse(glm::dmat4(fv.proj) * glm::dmat4(glm::dmat3(fv.view))));   // frag: + camera position where it needs a point
        pc.prev_mvp = prev_vp;
        // .xy = plateau centre, .z = plateau half-extent, .w = plateau
        // height. Shader's terrainM blends FBM toward the plateau
        // height inside the castle footprint so brushes / dyn-props
        // visibly sit on the procedural surface. Values mirror the
        // gameplay heightmap's plateau in init_world (11.5 m half-ext,
        // 22 m height, centred at origin — tight pad just under the
        // castle so the surrounding terrain stays fully procedural).
        pc.color = glm::vec4(0.0f, 0.0f, 11.5f, 22.0f);
        pc.emissive = glm::vec4(0.0f);
        // tex_params for the raymarch shader carries quality knobs:
        //   .x = max ray-march steps      (60..300)
        //   .y = shadow ray steps         (16..96)
        //   .z = FBM octaves for march    (4..9)
        //   .w = FBM octaves for normals  (4..16)
        // Lower = faster, higher = smoother / longer reach.
        pc.tex_params = glm::vec4(
            static_cast<float>(std::clamp(rt_.terrain_raymarch_max_steps, 60, 300)),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_shadow_steps, 16, 96)),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_octaves, 4, 24)),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_normal_octaves, 4, 32)));
        // The patch terrain (terrain_patches.cpp): the ground within the march's reach is in
        // its depth picture this frame - a negative step count tells the shader to read it
        // there instead of marching (terrain_raymarch.frag `patch_mode`).
        if (terrain_patches_active()) pc.tex_params.x = -pc.tex_params.x;
        // emissive layout — mirrors render_terrain_raymarch_lr:
        //   x = step factor (0.15..0.8)
        //   y = lod_near_m  — ray-t at which FBM LOD ramp starts
        //   z = lod_far_m   — ray-t at which FBM LOD ramp ends
        //   w = lod_min_oct — minimum octave count at far end
        // (x negative = this is the full-resolution pass: the shader may
        // clip its march against the depth pre-pass copy.)
        pc.emissive = glm::vec4(
            -std::clamp(rt_.terrain_raymarch_step_factor, 0.05f, 0.8f),
            std::max(1.0f, (rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_)),
            std::max((rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_) + 1.0f,
                     (rt_.terrain_raymarch_lod_far_m * rm_air_lod_k_)),
            static_cast<float>(std::clamp(rt_.terrain_raymarch_lod_min_octaves, 2, 8)));
        // grass_params slot — fog strength + flags (mirrors LR pass).
        pc.grass_params = glm::vec4(
            std::max(0.0f, rt_.terrain_raymarch_fog_strength),
            rt_.terrain_raymarch_relaxation ? 1.0f : 0.0f,
            rt_.terrain_raymarch_fog_godrays ? 1.0f : 0.0f,
            rt_.water_rt_reflections ? 1.0f : 0.0f);
        // With the patches the march's 'relaxation' flag is not read: its place carries the
        // baked ground texture - the distance its first level is made for, 0 = none this frame
        // (terrain_bake.cpp; shaders/terrain_rm_bake.glsl g_bake_t0).
        if (terrain_patches_active()) pc.grass_params.y = terrain_bake_ready() ? terrain_bake_read_t0() : 0.0f;
        else if (terrain_bake_ready()) pc.grass_params.y = -terrain_bake_read_t0();      // (from the air: terrain_bake.cpp; negative - the flag above is never)
        vkCmdPushConstants(cmd, pipeline_layout_,
                           kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
}

void VulkanEngine::render_terrain_raymarch_lr(VkCommandBuffer cmd) {
    const FrameView& fv = current_frame_view_;
    const glm::mat4& vp = fv.vp;

    VkViewport vp_state{};
    vp_state.x = 0.0f; vp_state.y = 0.0f;
    vp_state.width  = static_cast<float>(tr_->lr_extent.width);
    vp_state.height = static_cast<float>(tr_->lr_extent.height);
    vp_state.minDepth = 0.0f; vp_state.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &vp_state);
    VkRect2D scissor{ {0, 0}, tr_->lr_extent };
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    // (the ground builds only with the water pass ready: terrain_water_pass.cpp)
    terrain_rm_request_variant(2);      // (compiled when first wanted)
    VkPipeline lr_pipe = !terrain_water_pass_ready(true) ? terrain_raymarch_lite_lr_pipeline_
                       : terrain_raymarch_lr_pipeline_ ? terrain_raymarch_lr_pipeline_
                       : terrain_raymarch_lite_lr_pipeline_;
    if (simple_shading_ && shade_test_[0] <= 1 && terrain_raymarch_lite_lr_pipeline_)      // (shading test, the ground flat or simple: the first-start build)
        lr_pipe = terrain_raymarch_lite_lr_pipeline_;
    if (!lr_pipe) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, lr_pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_layout_, 0, 1, &scene_desc_set_,
                             0, nullptr);

    terrain_rm_push(cmd, true);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    if (lr_pipe != terrain_raymarch_lite_lr_pipeline_) draw_terrain_water_pass(cmd, true);
}

// The terrain's low-resolution march (frame.cpp "march pre-pass"): the cut-down terrain shader
// over a target 1/tr_->march_div the size. The push constants are those of the full-resolution
// terrain pass in render_world() - the two must cast the same rays over the same ground.
void VulkanEngine::render_terrain_march_prepass(VkCommandBuffer cmd) {
    const FrameView& fv = current_frame_view_;
    VkViewport vps{};
    vps.width  = static_cast<float>(tr_->march_extent.width);
    vps.height = static_cast<float>(tr_->march_extent.height);
    vps.minDepth = 0.0f; vps.maxDepth = 1.0f;
    // (the target rounds up to whole texels: the view covers render_extent_ exactly, so a
    // texel is tr_->march_div full pixels everywhere)
    vps.width  = static_cast<float>(render_extent_.width)  / static_cast<float>(tr_->march_div);
    vps.height = static_cast<float>(render_extent_.height) / static_cast<float>(tr_->march_div);
    vkCmdSetViewport(cmd, 0, 1, &vps);
    VkRect2D scissor{ {0, 0}, tr_->march_extent };
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, tr_->march_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &scene_desc_set_, 0, nullptr);
    PushConstants pc{};
    pc.mvp      = fv.vp;
    pc.model    = glm::mat4(glm::inverse(glm::dmat4(fv.proj) * glm::dmat4(glm::dmat3(fv.view))));
    pc.prev_mvp = prev_view_proj_valid_ ? prev_view_proj_ : fv.vp;
    pc.color    = glm::vec4(0.0f, 0.0f, 11.5f, 22.0f);
    pc.emissive = glm::vec4(
        -std::clamp(rt_.terrain_raymarch_step_factor, 0.05f, 0.8f),
        std::max(1.0f, (rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_)),
        std::max((rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_) + 1.0f,
                 (rt_.terrain_raymarch_lod_far_m * rm_air_lod_k_)),
        static_cast<float>(std::clamp(rt_.terrain_raymarch_lod_min_octaves, 2, 8)));
    pc.tex_params = glm::vec4(
        static_cast<float>(std::clamp(rt_.terrain_raymarch_max_steps, 60, 300)),
        static_cast<float>(std::clamp(rt_.terrain_raymarch_shadow_steps, 16, 96)),
        static_cast<float>(std::clamp(rt_.terrain_raymarch_octaves, 4, 24)),
        static_cast<float>(std::clamp(rt_.terrain_raymarch_normal_octaves, 4, 32)));
    pc.grass_params = glm::vec4(
        std::max(0.0f, rt_.terrain_raymarch_fog_strength),
        rt_.terrain_raymarch_relaxation ? 1.0f : 0.0f,
        rt_.terrain_raymarch_fog_godrays ? 1.0f : 0.0f,
        rt_.water_rt_reflections ? 1.0f : 0.0f);
    vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

// How far from the camera the ground is shaded once per 2 x 2 pixels (rt_.terrain_vrs).
//
// A coarse rate on ground that stands still in the picture shows: blocks of 2 x 2 rendered
// pixels - 4 x 4 on the screen after the upscaler, which cannot rebuild what was never
// sampled (measured 2026-11-23, close view: terrain pass 12.6 -> 5.9 ms, and the paving a
// mosaic). Ground that crosses the screen quickly is another matter: at 100 km/h the road
// 30 m ahead moves ten to twenty pixels a frame, and nothing that fine is seen on it. So:
//   1  only while moving fast: nothing up to about 20 km/h, then 1.2 m further for every m/s
//      (29 m at 108 km/h). Standing or walking: every pixel.
//   2  the same, and 8 m around the camera whatever the speed (for the slowest machines).
// Far ground and outlines never: terrain_vrs.frag.
float VulkanEngine::tr_vrs_near_m() const {
    if (static const char* e = std::getenv("VIBE_TEST_VRS_NEAR"); e) return float(std::atof(e));      // (tests: the distance itself)
    const float speed = glm::length(player_.velocity);
    if (rt_.terrain_vrs >= 2) return std::min(8.0f + 1.6f * speed, 110.0f);
    if (rt_.terrain_vrs == 1) return glm::clamp(1.2f * (speed - 6.0f), 0.0f, 60.0f);
    return 0.0f;
}

// The ground's shading rate for this frame, into the rate image (terrain_vrs.frag: 2 x 2 where
// all the ground in a tile is nearer than tr_vrs_near_m(), every pixel elsewhere).
void VulkanEngine::render_terrain_vrs_rate(VkCommandBuffer cmd) {
    VkViewport vps{};
    vps.width  = static_cast<float>(vrs_extent_.width);
    vps.height = static_cast<float>(vrs_extent_.height);
    vps.minDepth = 0.0f; vps.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &vps);
    VkRect2D scissor{ {0, 0}, vrs_extent_ };
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, tr_->vrs_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &scene_desc_set_, 0, nullptr);
    const float near_m = tr_vrs_near_m();
    PushConstants pc{};
    pc.color = glm::vec4(float(vrs_texel_size_.width), float(vrs_texel_size_.height), near_m, 0.0f);
    vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void VulkanEngine::render_terrain_raymarch_compose(VkCommandBuffer cmd, bool resolve) {
    // Fullscreen-tri compose pass — sits at the START of the main
    // world color pass. Samples LR raymarch outputs and writes
    // upscaled color/motion + gl_FragDepth. The pipeline's depth_test
    // = LESS_OR_EQUAL means cube/castle/dyn-prop fragments drawn
    // afterwards by the rest of render_world() correctly occlude the
    // terrain where they're closer.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                       resolve ? tr_->resolve_pipeline : tr_->compose_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_layout_, 0, 1, &scene_desc_set_,
                             0, nullptr);
    // pc.color = (sharpen, LR width, LR height, 0). The shader uses
    // .x for the CAS-style adaptive sharpen amount and .yz to size
    // the kernel's neighbour offsets at the LR resolution (so the
    // 4-tap kernel matches actual data, not the upscaled grid).
    PushConstants pc{};
    pc.color = glm::vec4(rt_.terrain_raymarch_sharpen,
                         static_cast<float>(tr_->lr_extent.width),
                         static_cast<float>(tr_->lr_extent.height),
                         0.0f);
    // The "temporal" strategy: where this frame's picture and last frame's are offset to (uv),
    // which of the two targets is this frame's, and whether last frame's can be used.
    pc.emissive = glm::vec4(tr_->lr_jit, tr_->lr_phase);      // (zw: the temporal upscaler's sample offset in the still picture)
    pc.tex_params = glm::vec4((tr_->lrb_color_view && tr_->resolve_pipeline) ? 1.0f : 0.0f, tr_->lr_cur_b ? 1.0f : 0.0f,
                              (tr_->lr_hist_ok && prev_view_proj_valid_) ? 1.0f : 0.0f,
                              tr_->cam_still ? 1.0f : 0.0f);      // (w: the camera stands still - the outline against the sky is kept too)
    vkCmdPushConstants(cmd, pipeline_layout_,
                       kPushConstantStages,
                       0, sizeof(PushConstants), &pc);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void VulkanEngine::render_grass_raymarch(VkCommandBuffer cmd) {
    // Fullscreen-tri pass that walks the SDF blade field. Drawn into the
    // same color/motion/depth attachments as the cube draws, AFTER them,
    // so cube/castle/dyn-prop depth (already in depth_image_) correctly
    // occludes the marched grass.
    const FrameView& fv = current_frame_view_;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, grass_rm_pipeline_);
    // descriptor set is already bound by render_world's earlier draws.

    PushConstants pc{};
    pc.mvp     = fv.vp;
    pc.model   = fv.inv_vp;          // shader uses model as inv(view_proj)
    pc.prev_mvp = prev_view_proj_valid_ ? prev_view_proj_ : fv.vp;
    pc.color   = glm::vec4(rt_.grass_raymarch_distance,
                            rt_.grass_wind,
                            anim_time_,
                            rt_.grass_cutoff_soft_dist);
    // emissive.{y,z,w} = LOD ramp params (shared with terrain raymarch).
    // .x stays 0 — the grass shader doesn't read a step factor.
    pc.emissive = glm::vec4(
        rt_.terrain_raymarch_enabled ? 0.0f : 1.0f,   // .x 1 = mesh terrain: read the height texture
        std::max(1.0f, (rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_)),
        std::max((rt_.terrain_raymarch_lod_near_m * rm_air_lod_k_) + 1.0f,
                 (rt_.terrain_raymarch_lod_far_m * rm_air_lod_k_)),
        static_cast<float>(std::clamp(rt_.terrain_raymarch_lod_min_octaves, 2, 8)));
    pc.tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, 0.0f);
    // .w = blade height scale. The SDF blade is ~1.7 units tall
    // intrinsically; grass_raymarch.frag multiplies by .w * 0.21 so the
    // default slider (в‰€1.0) gives ~0.25-0.37 m blades — matching the
    // instanced raster grass instead of the old 1.1-1.7 m dark spears.
    pc.grass_params = glm::vec4(rt_.grass_distance, rt_.grass_wind,
                                 anim_time_,
                                 rt_.grass_height_scale);
    vkCmdPushConstants(cmd, pipeline_layout_,
                       kPushConstantStages,
                       0, sizeof(PushConstants), &pc);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void VulkanEngine::render_world_depth_pass(VkCommandBuffer cmd) {
    // Cached FrameView built once at top of draw(); bit-identical with
    // the color pass so depth-EQUAL/LESS_OR_EQUAL stays correct.
    const FrameView& fv = current_frame_view_;
    const glm::mat4& vp = fv.vp;
    // Frustum hoisted into FrameView: was extract_frustum(vp) per pass
    // (3 callers all on the same vp); now shared.
    const Frustum& frustum = fv.frustum;

    VkViewport vp_state{};
    vp_state.x = 0.0f; vp_state.y = 0.0f;
    vp_state.width  = static_cast<float>(render_extent_.width);
    vp_state.height = static_cast<float>(render_extent_.height);
    vp_state.minDepth = 0.0f; vp_state.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &vp_state);
    VkRect2D scissor{ {0, 0}, render_extent_ };
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    prims::prim_switch(cmd, prims::kPrepass);      // (VIBE_LOG_PRIMS)
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                            0, 1, &scene_desc_set_, 0, nullptr);

    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
    vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);

    auto push_depth = [&](const glm::mat4& model) {
        PushConstants pc{};
        pc.mvp = vp * model;
        pc.model = model;
        vkCmdPushConstants(cmd, pipeline_layout_,
                           kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
    };

    // Skip SPOM brushes in the depth pre-pass. Their cube.frag color
    // path may emit alpha = 0 at silhouette cavities (so terrain /
    // earlier draws show through the bumpy brick edge); but if the
    // pre-pass writes the wall's full geometric depth here, the later
    // terrain compose's gl_FragDepth test fails at silhouette pixels
    // → terrain pixel discarded → scene_color stays at sky clear
    // colour → user sees sky through the cavity gap (the symptom that
    // looks like a "squared edge" with sky leak). Letting terrain
    // compose win the depth race for those pixels fixes it; we lose
    // early-Z on castle stone walls only.
    // Only the SPOM WALL brushes (albedo 1, 4) need to skip the depth
    // pre-pass — that's how their silhouette cavity shows what's
    // behind. Floors (albedo 5, 6) are SPOM-textured but face UP, so
    // their silhouette never points at terrain. Skipping them here
    // caused TAA flicker: cube color pass and terrain compose race
    // at the 5 cm floor-vs-plateau separation, and sub-pixel jitter
    // flips the winner every frame → "flashing through the floor".
    auto is_spom_albedo = [](int a) {
        return a == 1 || a == 4;
    };
    for (size_t i = 0; i < world_.brushes.size(); ++i) {
        const auto& b = world_.brushes[i];
        const auto& a = world_.render_aabbs[i];
        if (!aabb_visible(frustum, a.min, a.max)) continue;
        if (is_spom_albedo(b.tex_albedo)) {
            // Relief walls cut their own outline, so their faces cannot be
            // in the pre-pass - but their CORE can: the relief never reaches
            // deeper than 0.3 m (0.3 x the thinnest side for thin blocks), so
            // a block shrunk by that much on every side is solid stone for
            // every ray. It gives the ground / grass marches and the tree
            // occlusion something to stop at behind castle walls (they used
            // to run in full behind every wall pixel).
            const float mn = std::min({ b.size.x, b.size.y, b.size.z });
            const float inset = std::min(0.3f, 0.3f * mn) + 0.01f;
            const glm::vec3 core = b.size - glm::vec3(2.0f * inset);
            if (core.x > 0.05f && core.y > 0.05f && core.z > 0.05f)
                push_depth(glm::scale(glm::translate(glm::mat4(1.0f), b.center), core));
            continue;
        }
        push_depth(static_brush_models_[i]);    // pre-baked, see init_world
    }
    // Castle mesh parts (no discard in mesh mode -> safe in the prepass).
    if (!castle_meshes_.empty()) {
        draw_castle_meshes(cmd, vp, vp, frustum, true, VK_NULL_HANDLE);
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    if (!aa_.empty()) {
        draw_aa(cmd, vp, vp, frustum, true, VK_NULL_HANDLE);
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    if (!rocket_parts_.empty()) {
        draw_rocket(cmd, vp, vp, true, VK_NULL_HANDLE);
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    prof_mark(cmd, "d_solid");
    // GPU-instanced vegetation + rocks (indirect, culled on the GPU).
    if (veg_count_ > 0) {
        prims::prim_switch(cmd, prims::kPrepassVeg);
        draw_vegetation(cmd, true);
        prims::prim_switch(cmd, prims::kPrepass);
        prof_mark(cmd, "d_veg");
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_pipeline_);
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    // What lives under the water (sea grass, kelp, fish): the water's cut-out finds it here (plant_gpu.cpp).
    draw_sea_life_depth(cmd);
    draw_sharks_depth(cmd);                // (sharks.cpp)
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_pipeline_);
    vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
    vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    for (size_t i = 0; i < dyn_props_.size(); ++i) {
        const DynRender& dr = i < dyn_render_cache_.size() ? dyn_render_cache_[i]
                                                            : DynRender{};
        if (!dr.valid) continue;
        if (!aabb_visible(frustum, dr.aabb_min, dr.aabb_max)) continue;
        // dr.model = dr.world * scale(full_size), baked in
        // rebuild_dyn_render_cache (was per-draw glm::scale here).
        push_depth(dr.model);
    }
    // Terrain: quadtree CLOD, single instanced draw. The pre-pass and
    // colour pass share terrain.vert + the same instance list + the same
    // push constants, so the primed depth is bit-identical to the colour
    // pass and LESS_OR_EQUAL never rejects.
    if (terrain_clod_cam_count_ > 0 && !rt_.terrain_raymarch_enabled &&
        terrain_clod_patch_.vertex_buffer) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          terrain_depth_pipeline_);
        VkBuffer vbufs[2] = { terrain_clod_patch_.vertex_buffer,
                              terrain_clod_inst_buf_ };
        VkDeviceSize voffs[2] = { 0, terrain_clod_cam_offset_ };
        vkCmdBindVertexBuffers(cmd, 0, 2, vbufs, voffs);
        vkCmdBindIndexBuffer(cmd, terrain_clod_patch_.index_buffer, 0,
                             VK_INDEX_TYPE_UINT32);
        PushConstants pc{};
        pc.mvp = vp;
        pc.model = glm::mat4(1.0f);
        pc.emissive = terrain_clod_hm_params();
        pc.tex_params = glm::vec4(rt_.terrain_pom_strength, 0.0f, 1.0f, 2.0f);
        pc.grass_params = glm::vec4(rt_.terrain_sand_ripple_scale,
                                    rt_.terrain_grass_line_scale,
                                    rt_.terrain_disp_amp,
                                    rt_.terrain_disp_smooth_mip);
        vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, terrain_clod_patch_.index_count,
                         terrain_clod_cam_count_, 0, 0, 0);
        // Re-bind the caller's depth pipeline for any post-terrain draws.
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_pipeline_);
    }
    prims::prim_stop(cmd);
}

// Half-rate sun-shadow producer pass (roadmap item #4, Phase 2). Re-uses
// the depth pre-pass geometry walk (brushes + dyn props) at half the
// render extent. Skips terrain (terrain has its own hybrid bake/grass-
// shadow-map path that the consumer in cube.frag will continue to
// honour). Pipeline writes a single R8 occlusion value via one RT
// shadow ray per half-res pixel into shadow_lr_image_.
void VulkanEngine::render_world_shadow_lr_pass(VkCommandBuffer cmd) {
    const FrameView& fv = current_frame_view_;
    const glm::mat4& vp = fv.vp;
    // Shared FrameView frustum (same vp as the depth + color passes).
    const Frustum& frustum = fv.frustum;

    VkViewport vp_state{};
    vp_state.x = 0.0f; vp_state.y = 0.0f;
    vp_state.width  = static_cast<float>(shadow_lr_extent_.width);
    vp_state.height = static_cast<float>(shadow_lr_extent_.height);
    vp_state.minDepth = 0.0f; vp_state.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &vp_state);
    VkRect2D scissor{ {0, 0}, shadow_lr_extent_ };
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shadow_lr_pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                            0, 1, &scene_desc_set_, 0, nullptr);

    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
    vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);

    auto push = [&](const glm::mat4& model) {
        PushConstants pc{};
        pc.mvp = vp * model;
        pc.model = model;
        vkCmdPushConstants(cmd, pipeline_layout_,
                           kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
    };

    for (size_t i = 0; i < world_.brushes.size(); ++i) {
        const auto& a = world_.render_aabbs[i];
        if (!aabb_visible(frustum, a.min, a.max)) continue;
        push(static_brush_models_[i]);
    }
    for (size_t i = 0; i < dyn_props_.size(); ++i) {
        const DynRender& dr = i < dyn_render_cache_.size() ? dyn_render_cache_[i]
                                                            : DynRender{};
        if (!dr.valid) continue;
        if (!aabb_visible(frustum, dr.aabb_min, dr.aabb_max)) continue;
        // dr.model = dr.world * scale(full_size), baked once per frame.
        push(dr.model);
    }
}

void VulkanEngine::render_world(VkCommandBuffer cmd) {
    cpuprof::Lap rw_lap;      // (its CPU time between the GPU marks: +rw-* under +rec-colour, 2026-12-05)
    // Cached FrameView built once at top of draw().
    const FrameView& fv = current_frame_view_;
    last_view_proj_ = fv.vp;
    last_inv_view_proj_ = fv.inv_vp;
    const glm::mat4& vp = last_view_proj_;
    // Shared FrameView frustum -- same vp as depth + shadow_lr passes.
    const Frustum& frustum = fv.frustum;

    VkViewport vp_state{};
    vp_state.x = 0.0f; vp_state.y = 0.0f;
    vp_state.width  = static_cast<float>(render_extent_.width);
    vp_state.height = static_cast<float>(render_extent_.height);
    vp_state.minDepth = 0.0f; vp_state.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &vp_state);

    VkRect2D scissor{ {0, 0}, render_extent_ };
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                            0, 1, &scene_desc_set_, 0, nullptr);

    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
    vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);

    const bool tex_on = rt_.textures_enabled;
    // prev_view_proj_ is captured at the END of each frame from the previous
    // frame's last_view_proj_; on frame 0 it's identity (which produces a
    // single-frame motion-vector glitch — TAA's "history_valid" gate handles
    // the invalid-history first frame, so this doesn't surface visually).
    const glm::mat4 prev_vp = prev_view_proj_;
    auto draw_brush = [&](const glm::mat4& model, const glm::mat4& prev_model,
                          const glm::vec4& color,
                          const glm::vec3& emissive, bool full_emissive,
                          int tex_albedo, int tex_normal, float uv_scale,
                          bool object_space, int face_mask = -1) {
        PushConstants pc{};
        // Static brushes: .z = exposed-face bitmask, .w = 1 -> cube.frag box
        // relief (real depth at exposed edges, flat at brush-brush seams).
        if (face_mask >= 0)
            pc.grass_params = glm::vec4(0.0f, 0.0f, static_cast<float>(face_mask), 1.0f);
        pc.mvp = vp * model;
        pc.model = model;
        pc.prev_mvp = prev_vp * prev_model;
        pc.color = color;
        pc.emissive = glm::vec4(emissive, full_emissive ? 1.0f : 0.0f);
        if (tex_on) {
            pc.tex_params = glm::vec4(static_cast<float>(tex_albedo),
                                      static_cast<float>(tex_normal),
                                      uv_scale, object_space ? 1.0f : 0.0f);
        } else {
            pc.tex_params = glm::vec4(-1.0f, -1.0f, uv_scale, 0.0f);
        }
        vkCmdPushConstants(cmd, pipeline_layout_,
                           kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
    };

    // The small plants: stones, scree, flowers and ferns, the GPU-placed grass. A lambda because they are drawn
    // either here in the world pass (the old order) or in a pass of their own BEFORE the ground is shaded
    // (state/plants_first.h; frame.cpp "Pass 0.1").
    auto draw_small_plants = [&]() {
    // Ground clutter (AAA Phase 3): one instanced draw of the lumpy-rock
    // mesh. Independent of which grass path is active — clutter is what
    // breaks the bare-heightfield look between blades.
    if (scatter_.instance_count > 0 && scatter_pipeline_ != VK_NULL_HANDLE) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, scatter_pipeline_);
        VkBuffer  sbufs[2]    = { scatter_.rock_mesh.vertex_buffer,
                                  scatter_.instance_buffer };
        VkDeviceSize soffs[2] = { 0, 0 };
        vkCmdBindVertexBuffers(cmd, 0, 2, sbufs, soffs);
        vkCmdBindIndexBuffer(cmd, scatter_.rock_mesh.index_buffer, 0,
                             VK_INDEX_TYPE_UINT32);
        PushConstants spc{};
        spc.mvp = vp;
        spc.model = glm::mat4(1.0f);
        spc.prev_mvp = prev_vp;
        // .x = clutter draw distance — reuse the grass distance slider
        // so near-field density follows the user's grass preference.
        spc.grass_params = glm::vec4(std::max(60.0f, rt_.grass_distance * 1.6f),
                                     0.0f, 0.0f, 0.0f);
        vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages,
                           0, sizeof(PushConstants), &spc);
        // Per-cell frustum + distance culling (was: every instance in the
        // world, every frame). Vertex shader still fades by distance.
        const glm::vec3 eye_c = current_frame_view_.eye_pos;
        // Hidden cells (plants behind a castle wall or behind a hill) are not
        // drawn at all - they used to cost ~2 ms while standing in the courtyard.
        //  - wall: ONE solid box that blocks the sight lines to all 8 corners
        //    of the cell hides the whole cell (both are convex: exact);
        //  - hill: the sight lines to the cell's top corners and top centre
        //    all pass at least 1 m under the terrain somewhere on the way.
        struct Occ { glm::vec3 mn, mx; };
        static std::vector<Occ> occ;
        occ.clear();
        for (size_t i = 0; i < world_.brushes.size() && i < world_.aabbs.size(); ++i) {
            if (world_.brushes[i].full_emissive) continue;
            const auto& a = world_.aabbs[i];              // the tight solid box (render_aabbs are inflated)
            const glm::vec3 e = a.max - a.min;
            if (std::max(e.x, e.z) < 3.0f || e.y < 2.0f || std::min(e.x, e.z) < 0.5f) continue;   // only real walls
            if (!aabb_visible(frustum, a.min, a.max)) continue;
            // Shrunk: the relief can carve the visible surface in a little.
            const glm::vec3 mn = a.min + glm::vec3(0.2f), mx = a.max - glm::vec3(0.2f, 0.0f, 0.2f);
            if (all(greaterThan(eye_c, a.min - glm::vec3(0.5f))) && all(lessThan(eye_c, a.max + glm::vec3(0.5f)))) continue;
            occ.push_back({ mn, mx });
        }
        const bool occl_on = !std::getenv("VIBE_NO_SCATTER_OCCL");
        auto seg_hits = [&](const Occ& o, const glm::vec3& p) {
            const glm::vec3 d = p - eye_c;
            float t0 = 0.0f, t1 = 1.0f;
            for (int k = 0; k < 3; ++k) {
                if (std::abs(d[k]) < 1e-6f) { if (eye_c[k] < o.mn[k] || eye_c[k] > o.mx[k]) return false; continue; }
                float a0 = (o.mn[k] - eye_c[k]) / d[k], a1 = (o.mx[k] - eye_c[k]) / d[k];
                if (a0 > a1) std::swap(a0, a1);
                t0 = std::max(t0, a0); t1 = std::min(t1, a1);
                if (t0 > t1) return false;
            }
            return true;
        };
        auto cell_hidden = [&](const ScatterCell& c) {
            if (!occl_on) return false;
            if (all(greaterThan(eye_c, c.mn - glm::vec3(2.0f))) && all(lessThan(eye_c, c.mx + glm::vec3(2.0f)))) return false;
            for (const Occ& o : occ) {
                bool all_blocked = true;
                for (int k = 0; k < 8 && all_blocked; ++k)
                    all_blocked = seg_hits(o, glm::vec3(k & 1 ? c.mx.x : c.mn.x, k & 2 ? c.mx.y : c.mn.y, k & 4 ? c.mx.z : c.mn.z));
                if (all_blocked) return true;
            }
            // HILLS: not tested any more (2026-12-05, mainthr). The sight lines sampled the ground every 3 m
            // for every cell of every kind - 2.9 ms of the frame thread at the station, every frame, to save
            // about 0.1 ms of GPU (the kinds drawn here are few and near since the grass went to the GPU).
            // VIBE_SCATTER_HILL_OCCL=1: tested as before.
            static const bool kHillTest = std::getenv("VIBE_SCATTER_HILL_OCCL") != nullptr;      // VIBE_SCATTER_HILL_OCCL=1: plant cells behind a hill left out again (the old CPU test)
            if (!kHillTest) return false;
            const glm::vec3 tops[5] = { { c.mn.x, c.mx.y, c.mn.z }, { c.mx.x, c.mx.y, c.mn.z }, { c.mn.x, c.mx.y, c.mx.z },
                                        { c.mx.x, c.mx.y, c.mx.z }, { 0.5f * (c.mn.x + c.mx.x), c.mx.y, 0.5f * (c.mn.z + c.mx.z) } };
            for (const glm::vec3& p : tops) {
                const glm::vec3 d = p - eye_c;
                const float len = glm::length(d);
                bool blocked = false;
                for (float s = 4.0f; s < len - 4.0f && !blocked; s += 3.0f) {
                    const glm::vec3 q = eye_c + d * (s / len);
                    blocked = sample_terrain_height(q.x, q.z) > q.y + 1.0f;
                }
                if (!blocked) return false;
            }
            return true;
        };
        auto cell_in = [&](const ScatterCell& c, float max_d) {
            glm::vec3 q = glm::clamp(eye_c, c.mn, c.mx);
            if (glm::dot(q - eye_c, q - eye_c) > max_d * max_d) return false;
            return aabb_visible(frustum, c.mn, c.mx) && !cell_hidden(c);
        };
        const float rock_d = spc.grass_params.x;
        scatter_draw_cells(cmd, scatter_.rock_mesh.index_count, scatter_.rock_cells,
                           [&](const ScatterCell& c) { return cell_in(c, rock_d); });
        scree_draw(cmd, [&](const ScatterCell& c) { return cell_in(c, rock_d); });      // (the streamed scree: scree_stream.cpp)
        // Flowers + ferns: per-species mesh, instance ranges in one buffer.
        if (scatter_.plant_buffer && scatter_plant_pipeline_) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, scatter_plant_pipeline_);
            PushConstants ppc = spc;
            ppc.grass_params = glm::vec4(std::max(45.0f, rt_.grass_distance * 0.9f), 1.0f,
                                         anim_time_, rt_.terrain_raymarch_enabled ? 1.0f : 0.0f);
            // Grass tufts (scatter.vert): the trail window they lean away from, and the wind
            // (direction x, z; strength 0..1).
            ppc.emissive = grass_trail_window();
            ppc.color = glm::vec4(0.871f, 0.490f, glm::clamp(rt_.grass_wind * 12.5f, 0.0f, 1.0f), 0.0f);      // (the grass wind setting's default 0.04 = half strength)
            vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages,
                               0, sizeof(PushConstants), &ppc);
            for (int sp = 0; sp < ScatterSet::kPlantSpecies; ++sp) {
                if (scatter_.plant_count[sp] == 0 && sp != 15 && sp < 17) continue;      // (the grass placed on the GPU is in no list here)
                if (veglod::hook_skip() & (sp == 15 ? 1u : sp == 17 ? 2u : sp == 18 ? 4u : sp >= ScatterSet::kPlumeSpecies ? 256u : 8u)) continue;      // (VIBE_PLANT_SKIP: veg_lod.h; 256 = the heath's plume grass and heather)
                ppc.grass_params.x = plant_max_d(sp);   // per-group draw distance (settings)
                // (the two grass meshes: height, blades, root radius, root depth - tuft_cd.glsl)
                if (sp == 15 || sp == 17 || sp == 18) { const float* s = sp == 15 ? ScatterSet::kTuftShape : sp == 17 ? ScatterSet::kTurfShape : ScatterSet::kMeadowShape; ppc.tex_params = glm::vec4(s[0], s[1], s[2], s[3]); }
                // (the heath's two - the plume grass is told a fifth more height than it has: its seed heads wave more than the grass round them, tuft_cd.glsl)
                const bool heath_sp = sp == ScatterSet::kPlumeSpecies || sp == ScatterSet::kHeatherSpecies;
                if (heath_sp) { const float* s = sp == ScatterSet::kPlumeSpecies ? ScatterSet::kPlumeShape : ScatterSet::kHeatherShape; ppc.tex_params = glm::vec4(s[0] * (sp == ScatterSet::kPlumeSpecies ? 1.22f : 1.0f), s[1], s[2], s[3]); }
                vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &ppc);
                prims::prim_switch(cmd, (sp == 15 || sp == 17 || sp == 18 || heath_sp) ? prims::kGrassGpu : prims::kPlants);      // (VIBE_LOG_PRIMS)
                // (VIBE_LOG_GRASS: a GPU mark per kind of GPU grass - what came before it is w_scatter_pre)
                static const bool mark_grass = std::getenv("VIBE_LOG_GRASS") != nullptr;
                const bool gmark = mark_grass && (sp == 15 || sp == 17 || sp == 18 || heath_sp);
                if (gmark) prof_mark(cmd, "w_scatter_pre");
                // GPU path: only the plants that can be seen, each with the mesh its distance needs.
                if (draw_plants_gpu(cmd, sp)) { if (gmark) prof_mark(cmd, sp == 15 ? "w_g_tufts" : sp == 17 ? "w_g_turf" : heath_sp ? "w_g_heath" : "w_g_meadow"); continue; }
                if (scatter_.plant_count[sp] == 0) continue;
                VkBuffer pb[2] = { scatter_.plant_mesh[sp].vertex_buffer, scatter_.plant_buffer };
                VkDeviceSize po[2] = { 0, 0 };
                vkCmdBindVertexBuffers(cmd, 0, 2, pb, po);
                vkCmdBindIndexBuffer(cmd, scatter_.plant_mesh[sp].index_buffer, 0,
                                     VK_INDEX_TYPE_UINT32);
                const float plant_d = ppc.grass_params.x;
                // Up to three levels of detail, chosen per 32 m cell by its nearest point.
                const Mesh* lods[3] = { &scatter_.plant_mesh[sp], &scatter_.plant_mesh_far[sp], &scatter_.plant_mesh_far2[sp] };
                if (!lods[1]->vertex_buffer) lods[1] = lods[0];
                if (!lods[2]->vertex_buffer) lods[2] = lods[1];
                auto band = [&](const ScatterCell& c) {
                    const glm::vec3 q = glm::clamp(eye_c, c.mn, c.mx);
                    const float d2 = glm::dot(q - eye_c, q - eye_c);
                    return d2 < ScatterSet::kPlantFarLod * ScatterSet::kPlantFarLod ? 0
                         : (d2 < ScatterSet::kPlantFarLod2 * ScatterSet::kPlantFarLod2 ? 1 : 2);
                };
                for (int l = 0; l < 3; ++l) {
                    if (l > 0) {
                        VkBuffer fb[2] = { lods[l]->vertex_buffer, scatter_.plant_buffer };
                        vkCmdBindVertexBuffers(cmd, 0, 2, fb, po);
                        vkCmdBindIndexBuffer(cmd, lods[l]->index_buffer, 0, VK_INDEX_TYPE_UINT32);
                    }
                    scatter_draw_cells(cmd, lods[l]->index_count, scatter_.plant_cells[sp],
                                       [&](const ScatterCell& c) { return band(c) == l && cell_in(c, plant_d); });
                }
            }
            prims::prim_switch(cmd, prims::kPlants);
            // The river's plants beyond the home tile (river_stream.cpp): the same pipeline and meshes.
            if (globe::current().home)
                river_stream::draw(cmd, scatter_, eye_c,
                                   [&](int sp) {
                                       ppc.grass_params.x = plant_max_d(sp);
                                       vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &ppc);
                                       return ppc.grass_params.x;
                                   },
                                   [&](const ScatterCell& c, float d) { return cell_in(c, d); });
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    };
    if (plants_first::g_phase == plants_first::kPlantsOnly) {
        draw_small_plants();
        prof_mark(cmd, "w_scatter");
        return;
    }

    if (brush_face_mask_.size() != world_.brushes.size()) compute_brush_face_masks();
    prof_mark(cmd, "w_begin");
    CPU_LAP(rw_lap, "+rw-setup");
    prims::prim_switch(cmd, prims::kTerrainMesh);      // (VIBE_LOG_PRIMS: triangles by kind - prim_stats.cpp)
    int culled_static = 0, culled_dyn = 0, drawn_static = 0, drawn_dyn = 0;
    // Terrain pass — chunked. Each visible chunk is drawn at full LOD
    // when within `near_lod` metres of the camera, otherwise half LOD.
    // The merged-static-BLAS-style "single big draw" is reserved for the
    // RT path; for raster we want LOD + frustum cull per chunk so the
    // 2km terrain stays cheap from any viewpoint.
    // Mesh (CDLOD) terrain draws first when the raymarcher is off, so its
    // depth is in the buffer before the (optional) water-only raymarch
    // pass below — hills then correctly occlude the water plane.
    if (!rt_.terrain_raymarch_enabled && terrain_clod_cam_count_ > 0 &&
        terrain_clod_patch_.vertex_buffer) {
        // Quadtree CLOD terrain: ONE instanced draw. terrain.vert fetches
        // height + normal from the heightmap texture per instance node;
        // push constants are identical to the depth pre-pass so the
        // LESS_OR_EQUAL prime always matches.
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
            (rt_.terrain_wireframe && terrain_wire_pipeline_)
                ? terrain_wire_pipeline_
                : ((terrain_gbuf_pipeline_ && deferred_owns_lighting())
                       ? terrain_gbuf_pipeline_ : terrain_pipeline_));
        VkBuffer vbufs[2] = { terrain_clod_patch_.vertex_buffer,
                              terrain_clod_inst_buf_ };
        VkDeviceSize voffs[2] = { 0, terrain_clod_cam_offset_ };
        vkCmdBindVertexBuffers(cmd, 0, 2, vbufs, voffs);
        vkCmdBindIndexBuffer(cmd, terrain_clod_patch_.index_buffer, 0,
                             VK_INDEX_TYPE_UINT32);
        PushConstants pc{};
        pc.mvp = vp;
        pc.model = glm::mat4(1.0f);
        pc.prev_mvp = prev_vp;
        // .emissive = heightmap mapping (origin XZ, 1/cell, 1/(dim+1)).
        pc.emissive = terrain_clod_hm_params();
        // .x = terrain parallax-occlusion strength, .w = 2 → is_terrain.
        pc.tex_params = glm::vec4(rt_.terrain_pom_strength, 0.0f, 1.0f, 2.0f);
        // .xy = shore ripple scales (fragment), .zw = rocky detail
        // displacement amp / mip (vertex) — MUST match the depth pre-pass.
        pc.grass_params = glm::vec4(rt_.terrain_sand_ripple_scale,
                                    rt_.terrain_grass_line_scale,
                                    rt_.terrain_disp_amp,
                                    rt_.terrain_disp_smooth_mip);
        vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, terrain_clod_patch_.index_count,
                         terrain_clod_cam_count_, 0, 0, 0);
        // Switch back to the cube pipeline + cube mesh for the brush loop.
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    prof_mark(cmd, "w_terrain_mesh");
    prims::prim_stop(cmd);

    // Raymarch pass. Runs for the full FBM terrain (raymarch enabled) OR,
    // when the mesh terrain is active, as a water-only pass: the shader
    // sees terrain_local_info.x > 0.5, skips the terrain march entirely,
    // and only intersects + shades the water plane (all FBM water types,
    // foam, showthrough, reflections). Its per-pixel gl_FragDepth is
    // hardware depth-tested against the mesh depth written just above, so
    // hills occlude the water exactly like in the FBM path.
    if (rt_.terrain_raymarch_enabled
        && (terrain_raymarch_pipeline_ != VK_NULL_HANDLE || terrain_raymarch_lite_pipeline_ != VK_NULL_HANDLE)
        && !tr_use_lowres()) {
        // Procedural FBM ray-marched terrain — fullscreen draw, frag
        // writes hit-point depth so rasterised cubes / castle / dyn-
        // props (which already wrote depth earlier in this pass) still
        // occlude correctly. Misses (sky) discard, leaving compose's
        // sky pass to fill those pixels.
        // (the ground builds shade no water: drawn only once the water pass is there - terrain_water_pass.cpp)
        const bool rm_split_ok = terrain_water_pass_ready(false);
        if (env_->snow * 255.0f < 1.0f && !std::getenv("VIBE_NO_SUMMER_SHADER")) terrain_rm_request_variant(1);   // (compiled when first wanted)
        VkPipeline rm_pipe = !rm_split_ok ? terrain_raymarch_lite_pipeline_
                           : (env_->snow * 255.0f < 1.0f && terrain_raymarch_summer_pipeline_ && !std::getenv("VIBE_NO_SUMMER_SHADER"))
                              ? terrain_raymarch_summer_pipeline_
                              : terrain_raymarch_pipeline_ ? terrain_raymarch_pipeline_ : terrain_raymarch_lite_pipeline_;
        // (VIBE_LITE_TERRAIN=1: look at the first-start build)
        static const bool kForceLite = std::getenv("VIBE_LITE_TERRAIN") != nullptr;
        if ((kForceLite || (simple_shading_ && shade_test_[0] <= 1)) && terrain_raymarch_lite_pipeline_) rm_pipe = terrain_raymarch_lite_pipeline_;
        if (!rm_pipe) rm_pipe = terrain_raymarch_pipeline_;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, rm_pipe);
        terrain_rm_push(cmd, false);      // (the hit pass pushed the same: terrain_rm_push)
        // 3 verts, 1 instance — gl_VertexIndex 0..2 covers the screen.
        vkCmdDraw(cmd, 3, 1, 0, 0);
        // The water over the pixels the ground build marked (terrain_water_pass.cpp; the lite build shades its own).
        if (rm_pipe != terrain_raymarch_lite_pipeline_) {
            prof_mark(cmd, "w_terrain_ground");
            draw_terrain_water_pass(cmd, false);
            // (a mark's time is the work since the mark before: without this one the water pass was
            //  counted as "w_terrain_raymarch" below - 5-7 ms at the coast read as terrain cost)
            prof_mark(cmd, "w_terrain_water");
        }
        // Restore cube pipeline + cube mesh for the grass / dust /
        // viewmodel passes that follow.
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }

    prof_mark(cmd, "w_terrain_raymarch");
    CPU_LAP(rw_lap, "+rw-terrain");
    // Voxel buildings rendered BEFORE the rasterised water plane so the
    // water's alpha-blend pass sees the submerged voxel pixels in the
    // scene_color/depth buffer and blends over them. Without this swap,
    // voxel pixels written after the water draw replace the water tint
    // entirely — a submerged tower reads as fully opaque dry stone.
    render_voxels(cmd);
    // Re-bind cube pipeline + mesh: voxel pass swapped them out.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipeline_layout_, 0, 1, &scene_desc_set_,
                            0, nullptr);
    vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
    vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);

    // Castle gate panels — drawn after the static brushes (so they sit at
    // the entrance wall) but before the water raster so submerged panels
    // would also blend correctly. Same cube pipeline, just an extra two
    // draws with per-panel hinge-rotated model matrices.
    draw_doors(cmd, vp, prev_vp);
    prof_mark(cmd, "w_voxels_doors");
    CPU_LAP(rw_lap, "+rw-voxels-doors");

    // Mesh-terrain mode + water: draw the REAL rasterised water plane
    // (verbatim ocean shading in water.frag) instead of the fullscreen
    // analytic water-only pass. Depth is owned by the plane geometry, so
    // the terrain↔water silhouette is a pixel-exact hardware depth test
    // — the previous analytic-vs-rasterised mismatch (edge gaps / seam
    // lines) is gone by construction.
    if (rt_.water_enabled && !rt_.terrain_raymarch_enabled) terrain_water_plane_request();   // (compiled when first wanted)
    if (rt_.water_enabled && !rt_.terrain_raymarch_enabled
        && terrain_water_pipeline_ != VK_NULL_HANDLE
        && water_plane_mesh_.index_count > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          terrain_water_pipeline_);
        PushConstants pc{};
        pc.mvp = vp;
        // Reuse cached inverse (was a per-frame glm::inverse(vp) here).
        pc.model = fv.inv_vp;          // frag reconstructs the view ray
        pc.prev_mvp = prev_vp;
        // .x = water level → water.vert lifts the plane to it; the frag
        // still reads scene.water_params.y for the shaded surface.
        // .y = clarity depth (m) → Beer's-law absorption in water.frag.
        // .z = shoreline softness (m of depth the water fades in over).
        // .w = foam opacity (vs the see-through water it sits on).
        pc.color = glm::vec4(rt_.water_level,
                             std::max(0.1f, rt_.water_clarity_depth),
                             std::max(0.02f, rt_.water_shore_softness),
                             glm::clamp(rt_.water_foam_opacity, 0.0f, 1.0f));
        pc.emissive = glm::vec4(0.0f);
        pc.tex_params = glm::vec4(0.0f);
        // Fog strength + flags + water RT-reflection toggle (mirrors the
        // raymarch water-only push so reflections/fog match exactly).
        pc.grass_params = glm::vec4(
            std::max(0.0f, rt_.terrain_raymarch_fog_strength),
            rt_.terrain_raymarch_relaxation ? 1.0f : 0.0f,
            rt_.terrain_raymarch_fog_godrays ? 1.0f : 0.0f,
            rt_.water_rt_reflections ? 1.0f : 0.0f);
        vkCmdPushConstants(cmd, pipeline_layout_,
                           kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        // Push the water plane slightly farther in NDC than coplanar
        // terrain so depth-test ties go to the terrain. Constant 16 +
        // slope 1.5 is generous enough to swamp perspective-interp
        // precision differences between the 2-triangle water plane
        // and the tessellated CDLOD terrain at the shoreline. The
        // bias is in depth-buffer units (D32 float here) so the
        // effective world-space push is sub-mm at near depth and a
        // few cm at 1 km — invisible to the eye, decisive for the
        // depth test.
        vkCmdSetDepthBias(cmd, /*const*/ vkpipe::kSceneDepthReversed ? -16.0f : 16.0f, /*clamp*/ 0.0f,
                          /*slope*/ vkpipe::kSceneDepthReversed ? -1.5f : 1.5f);       // (away from the eye: the other sign in reversed depth)
        VkDeviceSize woff = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &water_plane_mesh_.vertex_buffer, &woff);
        vkCmdBindIndexBuffer(cmd, water_plane_mesh_.index_buffer, 0,
                             VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, water_plane_mesh_.index_count, 1, 0, 0, 0);
        // Restore cube pipeline + mesh for the passes that follow.
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }

    prof_mark(cmd, "w_water");
    CPU_LAP(rw_lap, "+rw-water");
    // Spacejet — hovering decoration on the plateau. One draw per
    // glTF primitive. Animated via sin(time) for the bob and a
    // slow yaw rotation. Raster-only; no physics, no BLAS.
    if (!spacejet_->meshes.empty() && !spacejet_->flights.empty()) {
        for (const auto& f : spacejet_->flights) {
            // (2026-11-29: not in the view - every flight's every part was drawn, 0.87 ms of GPU by a stream
            //  with none in sight. A box 40 m x its scale round it: the largest airframe's span with room)
            {
                const glm::vec3 R(40.0f * std::max(f.scale, 0.1f));
                if (!aabb_visible(frustum, f.pos - R, f.pos + R)) continue;
            }
            if (f.dead || f.as_parts || f.hidden) continue;       // (hidden: the pilot's own, seen from its cockpit - pilot.cpp; as_parts: near the eye it is drawn, shadowed and traced as mesh parts - airfield.cpp airfield_jet_instances)
            // Full 3D attitude from the AI's fwd/up basis. The asset's
            // nose points -Z, so local Z = -fwd, Y = up, X = fwd x up.
            auto build_model = [&](glm::vec3 pos, glm::vec3 fwd, glm::vec3 up) {
                glm::vec3 z = -glm::normalize(fwd);
                glm::vec3 x = glm::normalize(glm::cross(up, z));
                glm::vec3 y = glm::cross(z, x);
                glm::mat4 basis(glm::vec4(x, 0.0f), glm::vec4(y, 0.0f),
                                glm::vec4(z, 0.0f), glm::vec4(pos, 1.0f));
                return basis *
                       glm::scale    (glm::mat4(1.0f),
                                       glm::vec3(spacejet_->base_scale * f.scale)) *
                       glm::translate(glm::mat4(1.0f), spacejet_->centre_offset);
            };
            glm::mat4 model      = build_model(f.pos,      f.fwd,      f.up);
            glm::mat4 prev_model = build_model(f.prev_pos, f.prev_fwd, f.prev_up);

            // Red hit-flash: emissive bumps to bright red for the
            // hit_flash_t window (~0.2 s) so the player sees damage
            // register. Destroying flights also flash continuously
            // until they're removed at the end of the fade.
            const float flash = std::max(f.destroying ? 0.6f : 0.0f,
                                          glm::clamp(f.hit_flash_t / 0.20f,
                                                     0.0f, 1.0f));
            const glm::vec4 hit_emissive(2.8f * flash, 0.05f * flash,
                                          0.05f * flash, 0.0f);
            // Tint the base colour reddish while flashing too — emissive
            // alone reads as glow but the body still looks neutral; the
            // colour mix sells it as "the plane is on fire."
            const glm::vec4 hit_color = glm::mix(glm::vec4(1.0f),
                                                  glm::vec4(1.6f, 0.4f, 0.4f, 1.0f),
                                                  flash);
            for (const auto& sm : spacejet_->meshes) {
                VkDeviceSize off = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &sm.mesh.vertex_buffer, &off);
                vkCmdBindIndexBuffer(cmd, sm.mesh.index_buffer, 0,
                                      VK_INDEX_TYPE_UINT32);
                PushConstants pc{};
                pc.mvp      = vp * model;
                pc.model    = model;
                pc.prev_mvp = prev_vp * prev_model;
                pc.color    = sm.base_color * hit_color;
                pc.emissive = hit_emissive;
                pc.tex_params = glm::vec4(-1.0f, -9.0f, 1.0f, 0.0f);      // (-9: the aircraft's paint, cube_surface_helpers.glsl jet_livery)
                vkCmdPushConstants(cmd, pipeline_layout_,
                                   kPushConstantStages,
                                   0, sizeof(PushConstants), &pc);
                vkCmdDrawIndexed(cmd, sm.mesh.index_count, 1, 0, 0, 0);
            }
            if (f.home_base || f.flyable) airfield_draw_jet_gear(cmd, f, vp, prev_vp, model, prev_model);      // (the airfield's aircraft: their landing gear - airfield.cpp)
        }
        // Restore cube mesh binding for the grass / dust passes that
        // assume the cube vertex/index buffer is current.
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    // Break-up wreckage: airframe chunks (rotated about their own centroid,
    // scorched) and small dark fragments (cube mesh).
    if (!jet_debris_.empty()) {
        const float S0 = spacejet_->base_scale;
        for (const auto& d : jet_debris_) {
            auto chunk_model = [&](glm::vec3 pos, const glm::mat3& r) {
                const JetChunk& ch = spacejet_->chunks[size_t(d.chunk)];
                return glm::translate(glm::mat4(1.0f), pos) * glm::mat4(r) *
                       glm::scale(glm::mat4(1.0f), glm::vec3(S0 * d.scale)) *
                       glm::translate(glm::mat4(1.0f), -ch.centroid_raw);
            };
            auto frag_model = [&](glm::vec3 pos, const glm::mat3& r) {
                return glm::translate(glm::mat4(1.0f), pos) * glm::mat4(r) *
                       glm::scale(glm::mat4(1.0f), d.dims * d.scale);
            };
            const float burn = d.burning ? 0.8f + 0.2f * std::sin(d.t * 23.0f + float(d.id)) : 0.0f;
            PushConstants pc{};
            pc.tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, 0.0f);
            pc.emissive = glm::vec4(1.4f * burn, 0.35f * burn, 0.05f * burn, 0.0f);
            if (d.chunk >= 0 && size_t(d.chunk) < spacejet_->chunks.size()) {
                const glm::mat4 m = chunk_model(d.pos, d.rot), pm = chunk_model(d.prev_pos, d.prev_rot);
                for (const auto& sm : spacejet_->chunks[size_t(d.chunk)].parts) {
                    VkDeviceSize off = 0;
                    vkCmdBindVertexBuffers(cmd, 0, 1, &sm.mesh.vertex_buffer, &off);
                    vkCmdBindIndexBuffer(cmd, sm.mesh.index_buffer, 0, VK_INDEX_TYPE_UINT32);
                    pc.mvp = vp * m; pc.model = m; pc.prev_mvp = prev_vp * pm;
                    pc.color = sm.base_color * glm::vec4(0.45f, 0.42f, 0.40f, 1.0f);   // scorched
                    vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
                    vkCmdDrawIndexed(cmd, sm.mesh.index_count, 1, 0, 0, 0);
                }
            } else {
                vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
                vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
                const glm::mat4 m = frag_model(d.pos, d.rot), pm = frag_model(d.prev_pos, d.prev_rot);
                pc.mvp = vp * m; pc.model = m; pc.prev_mvp = prev_vp * pm;
                pc.color = glm::vec4(d.color, 1.0f);
                vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
                vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
            }
        }
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }

    prof_mark(cmd, "w_jets");
    CPU_LAP(rw_lap, "+rw-jets");
    prims::prim_switch(cmd, prims::kGrassScatter);
    // Grass — instanced billboard blades. Single draw call covers
    // every blade; the grass.vert collapses out-of-range blades to
    // a degenerate triangle (NaN clip space) so no fragment work runs
    // for them. Skipped entirely when disabled in Settings or when
    // build_grass produced an empty set.
    // Raymarched grass takes over the entire grass slot when enabled —
    // skip the rasterised draw to avoid double-rendering.
    // Raymarched grass is now deferred until AFTER static brushes +
    // dyn-props are drawn, so the alpha blend reads the castle/cube
    // colours instead of the still-cleared sky. See `render_grass_
    // raymarch` call further down.
    // (the single-blade sprites lit themselves differently from everything
    // around them and stood out as glowing: with the raymarched grass on they are not drawn)
    static const bool kBladeSprites = std::getenv("VIBE_GRASS_SPRITES") != nullptr;
    if (rt_.grass_enabled && grass_.instance_count > 0 &&
        (kBladeSprites || !rt_.grass_raymarch_enabled) &&
        grass_pipeline_ != VK_NULL_HANDLE) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, grass_pipeline_);
        // descriptor set is the same scene set, already bound at the
        // top of render_world; no need to rebind.
        VkBuffer  bufs[2]    = { grass_.blade_mesh.vertex_buffer,
                                  grass_.instance_buffer };
        VkDeviceSize offs[2] = { 0, 0 };
        vkCmdBindVertexBuffers(cmd, 0, 2, bufs, offs);
        vkCmdBindIndexBuffer(cmd, grass_.blade_mesh.index_buffer, 0,
                             VK_INDEX_TYPE_UINT32);
        // Grass push constants — only grass_params is read by grass.vert,
        // the rest are dummies. Time is just the frame number scaled to
        // a sane wind period.
        PushConstants gpc{};
        gpc.mvp = vp;
        gpc.model = glm::mat4(1.0f);
        gpc.prev_mvp = prev_vp;
        gpc.color = glm::vec4(1.0f);
        gpc.emissive = glm::vec4(0.0f);
        gpc.tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, 0.0f);
        float t = anim_time_;
        gpc.grass_params = glm::vec4(rt_.grass_distance, rt_.grass_wind, t, 0.0f);
        vkCmdPushConstants(cmd, pipeline_layout_,
                           kPushConstantStages,
                           0, sizeof(PushConstants), &gpc);
        // Density slider goes 0..4. We map (density / 4.0) onto the
        // [0, total_placed] range so density=1.0 gives 25% of the
        // placed blades (the original visual default after the 2M
        // bump) and density=4.0 unleashes the whole pile. Halton
        // placement order means any prefix is a uniformly sparser
        // sampling of the field.
        const float frac = std::clamp(rt_.grass_density, 0.0f, 4.0f) * 0.25f;
        // Per-cell draws: skip cells beyond grass distance (XZ distance to
        // the cell AABB is <= the shader's 3D distance, so this is
        // conservative), outside the altitude band grass.vert fades over,
        // or outside the view frustum. The per-cell prefix keeps the
        // density slider's uniform-thinning behaviour.
        const float max_d = rt_.grass_distance + 5.0f;
        const glm::vec2 cam_xz(fv.eye_pos.x, fv.eye_pos.z);
        const float alt_lo = rt_.grass_alt_min - 2.0f;
        const float alt_hi = std::max(rt_.grass_alt_max, rt_.grass_alt_min + 4.0f) + 2.0f;
        for (const auto& c : grass_.cells) {
            uint32_t n = static_cast<uint32_t>(std::ceil(static_cast<float>(c.count) * frac));
            if (n == 0) continue;
            glm::vec2 q = glm::clamp(cam_xz, glm::vec2(c.aabb_min.x, c.aabb_min.z),
                                     glm::vec2(c.aabb_max.x, c.aabb_max.z));
            if (glm::length(q - cam_xz) > max_d) continue;
            if (c.aabb_max.y < alt_lo || c.aabb_min.y > alt_hi) continue;
            if (!aabb_visible(frustum, c.aabb_min, c.aabb_max)) continue;
            vkCmdDrawIndexed(cmd, grass_.blade_mesh.index_count,
                             std::min(n, c.count), 0, 0, c.first);
        }
        // Restore the world pipeline + cube mesh bindings for the
        // brush loop below.
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }

    prof_mark(cmd, "w_jets_grass");
    CPU_LAP(rw_lap, "+rw-grass");
    if (plants_first::g_phase != plants_first::kRest) draw_small_plants();
    if (plants_first::g_phase != plants_first::kRest)
    prof_mark(cmd, "w_scatter");
    CPU_LAP(rw_lap, "+rw-scatter");
    prims::prim_switch(cmd, prims::kBrushes);
    for (size_t i = 0; i < world_.brushes.size(); ++i) {
        const auto& b = world_.brushes[i];
        const auto& a = world_.render_aabbs[i];
        if (!aabb_visible(frustum, a.min, a.max)) { ++culled_static; continue; }
        const glm::mat4& model = static_brush_models_[i];   // pre-baked, see init_world
        glm::vec4 brush_base = tex_on ? b.color : b.fallback_color;
        // Static brushes don't move — prev_model = current.
        draw_brush(model, model, brush_base, b.emissive, b.full_emissive,
                   b.tex_albedo, b.tex_normal, b.uv_scale, false,
                   i < brush_face_mask_.size() ? brush_face_mask_[i] : -1);
        ++drawn_static;
    }
    prof_mark(cmd, "w_brushes");
    CPU_LAP(rw_lap, "+rw-brushes");
    prims::prim_switch(cmd, prims::kParts);
    if (!castle_meshes_.empty()) {
        draw_castle_meshes(cmd, vp, prev_vp, frustum, false, VK_NULL_HANDLE);
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    if (!aa_.empty()) {
        draw_aa(cmd, vp, prev_vp, frustum, false, VK_NULL_HANDLE);
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    if (!rocket_parts_.empty()) {
        draw_rocket(cmd, vp, prev_vp, false, VK_NULL_HANDLE);
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    prof_mark(cmd, "w_castle");
    CPU_LAP(rw_lap, "+rw-parts");
    prims::prim_stop(cmd);      // (the screen-space displacement interrupts the pass)
    // Screen-space displacement mapping (ssdm.cpp), on the G-buffer: the static stonework is
    // in, the lighting is not done and trees, moving things, effects, grass and the weapon are
    // not drawn yet - they come after, against the displaced depth. The pass is interrupted
    // for it and taken up again.
    if (render_ssdm(cmd)) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &scene_desc_set_, 0, nullptr);
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        prof_mark(cmd, "w_ssdm");
    }
    if (veg_count_ > 0) {
        prims::prim_switch(cmd, prims::kVeg);
        draw_vegetation(cmd, false);
        prims::prim_stop(cmd);
        prof_mark(cmd, "w_veg");
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    for (size_t i = 0; i < dyn_props_.size(); ++i) {
        const DynRender& dr = i < dyn_render_cache_.size() ? dyn_render_cache_[i]
                                                            : DynRender{};
        if (!dr.valid) continue;
        if (!aabb_visible(frustum, dr.aabb_min, dr.aabb_max)) { ++culled_dyn; continue; }
        // dr.model / dr.prev_model: world * scale(full_size) baked once
        // per frame in rebuild_dyn_render_cache. Was per-draw glm::scale
        // + 2 mat4 muls here (and again in depth/shadow/TLAS sites).
        glm::vec4 dyn_base = tex_on
            ? dyn_props_[i].color
            : dyn_props_[i].fallback_color;
        draw_brush(dr.model, dr.prev_model, dyn_base, glm::vec3(0.0f), false,
                   dyn_props_[i].tex_albedo, dyn_props_[i].tex_normal,
                   dyn_props_[i].uv_scale, /*object_space=*/true);
        ++drawn_dyn;
    }

    prof_mark(cmd, "w_brushes_dyn");
    CPU_LAP(rw_lap, "+rw-ssdm-veg-dyn");
    // Hit sparks (raster path).
    if (physics_ && !particles_.empty()) {
        vkCmdBindVertexBuffers(cmd, 0, 1, &cylinder_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cylinder_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        draw_spark_trails(cmd, vp);
    }
    // Shadow debug overlay (gated by rt_.shadow_debug_overlay).
    draw_shadow_debug(cmd, vp);

    // Laser bolts + tracer streaks are drawn as glow ribbons in the FX
    // pass (fx.cpp, after deferred lighting). Falling bombs: dark body
    // with a lighter nose band, aligned to the velocity.
    // Flag poles (cloth itself is drawn in the FX pass).
    if (!flags_.empty()) {
        vkCmdBindVertexBuffers(cmd, 0, 1, &cylinder_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cylinder_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        for (const auto& f : flags_) {
            auto push = [&](glm::vec3 c, float r, float hl, glm::vec4 col) {
                glm::mat4 model = glm::translate(glm::mat4(1.0f), c) *
                                  glm::scale(glm::mat4(1.0f), glm::vec3(r, hl, r));
                PushConstants pc{};
                pc.mvp = vp * model;
                pc.model = model;
                pc.prev_mvp = prev_vp * model;
                pc.color = col;
                pc.tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, 1.0f);
                vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages,
                                   0, sizeof(PushConstants), &pc);
                vkCmdDrawIndexed(cmd, cylinder_mesh_.index_count, 1, 0, 0, 0);
            };
            push(f.pole_base + glm::vec3(0.0f, f.pole_h * 0.5f, 0.0f), 0.045f, f.pole_h * 0.5f,
                 glm::vec4(0.22f, 0.16f, 0.10f, 1.0f));                 // wooden pole
            push(f.pole_base + glm::vec3(0.0f, f.pole_h + 0.06f, 0.0f), 0.08f, 0.06f,
                 glm::vec4(0.75f, 0.55f, 0.15f, 1.0f));                 // gilt finial
        }
    }
    if (!bombs_.empty()) {
        vkCmdBindVertexBuffers(cmd, 0, 1, &cylinder_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cylinder_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        for (const auto& b : bombs_) {
            // Under a canopy the bomb hangs nose-down along the lines.
            glm::vec3 d = (b.chute && b.open > 0.05f) ? -bomb_chute_axis(b)
                                                       : glm::normalize(b.vel + glm::vec3(1e-4f));
            auto push = [&](glm::vec3 c, float r, float hl, glm::vec4 col) {
                glm::mat4 model = align_local_y_to(c, d) *
                                  glm::scale(glm::mat4(1.0f), glm::vec3(r, hl, r));
                PushConstants pc{};
                pc.mvp = vp * model;
                pc.model = model;
                pc.prev_mvp = prev_vp * model;   // camera motion (was zero -> TAA smear)
                pc.color = col;
                pc.emissive = glm::vec4(0.0f);
                pc.tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, 1.0f);
                vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages,
                                   0, sizeof(PushConstants), &pc);
                vkCmdDrawIndexed(cmd, cylinder_mesh_.index_count, 1, 0, 0, 0);
            };
            push(b.pos, 0.22f, 0.85f, glm::vec4(0.16f, 0.17f, 0.15f, 1.0f));
            push(b.pos + d * 0.95f, 0.16f, 0.12f, glm::vec4(0.55f, 0.45f, 0.12f, 1.0f));
            push(b.pos - d * 0.95f, 0.30f, 0.08f, glm::vec4(0.12f, 0.12f, 0.12f, 1.0f));
        }
    }

    prof_mark(cmd, "w_fx");
    CPU_LAP(rw_lap, "+rw-fx");
    // Raymarched grass — deferred to here so the alpha blend reads
    // the actual castle/cube/dyn-prop colours instead of the still-
    // cleared sky background. Was running before the brush loops,
    // which made translucent blades in front of the castle show sky
    // colour through them.
    // (not when the short grass is drawn as turf clumps - plant_gpu.cpp, tuft_place.comp)
    if (rt_.grass_enabled && rt_.grass_raymarch_enabled && !turf_on() &&
        grass_rm_pipeline_ != VK_NULL_HANDLE) {
        render_grass_raymarch(cmd);
        // Restore the world cube pipeline + cube mesh for the
        // viewmodel draw immediately below.
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &offset);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0,
                              VK_INDEX_TYPE_UINT32);
    }

    // Viewmodel: rendered last so it overdraws world geometry only when its
    // depth wins. Its depth values are tiny (close to camera), so it sits in
    // front of everything in practice.
    // fv.inv_view is cached in compute_frame_view (was a per-frame
    // glm::inverse(fv.view) here -- a full 4x4 mat inverse is ~80 fmuls).
    prof_mark(cmd, "w_grass_rm");
    prims::prim_switch(cmd, prims::kChars);
    draw_remote_players(cmd, vp);          // multiplayer: the other players, with their guns
    draw_npc_bodies(cmd, vp);              // the station's people (npc_world.cpp)
    draw_corpses(cmd, vp);
    draw_sharks(cmd);                      // the sharks in the sea (sharks.cpp)
    prims::prim_switch(cmd, prims::kViewmodel);
    static const bool kShotNoBody = std::getenv("VIBE_SHOT_NO_BODY") != nullptr;      // (clean pictures on foot: no arms, no weapon - player_body.cpp)
    if (!pilot_flying() && !(kShotNoBody && !body_seated_) && !story_draw_body(cmd, vp) && !tps_draw_body(cmd, vp)) draw_viewmodel(cmd, vp, fv.inv_view);      // (in an aircraft: no body, no gun - pilot.cpp draws the cockpit; third person: the whole body, tps.cpp)
    prof_mark(cmd, "w_viewmodel");
    CPU_LAP(rw_lap, "+rw-grass-rm-view");
    prims::prim_stop(cmd);

    // (Voxel buildings were drawn earlier, before the water raster, so
    // the water plane's alpha blend correctly tints submerged voxel
    // pixels. See the comment + call near the start of render_world's
    // water block.)

    last_draw_static_ = drawn_static;
    last_draw_dyn_    = drawn_dyn;
    last_culled_      = culled_static + culled_dyn;
}

} // namespace vibe

namespace vibe {

void VulkanEngine::compute_brush_face_masks() {
    const auto& bs = world_.brushes;
    brush_face_mask_.assign(bs.size(), 0);
    constexpr float kTouch = 0.02f;   // faces within 2 cm count as touching
    constexpr float kCovered = 0.98f; // only a (practically) fully covered face is hidden; a partly
                                      // covered one (door jamb under a lintel) stays a boundary and the
                                      // shader asks per ray whether the exit point is open air
    int exposed_total = 0;
    for (size_t i = 0; i < bs.size(); ++i) {
        const glm::vec3 lo = bs[i].center - bs[i].size * 0.5f;
        const glm::vec3 hi = bs[i].center + bs[i].size * 0.5f;
        int mask = 0;
        for (int a = 0; a < 3; ++a) {
            const int u = (a + 1) % 3, v = (a + 2) % 3;
            const float face_area = bs[i].size[u] * bs[i].size[v];
            for (int s = 0; s < 2; ++s) {
                const float plane = s ? hi[a] : lo[a];
                float covered = 0.0f;
                for (size_t j = 0; j < bs.size() && face_area > 0.0f; ++j) {
                    if (j == i) continue;
                    const glm::vec3 jlo = bs[j].center - bs[j].size * 0.5f;
                    const glm::vec3 jhi = bs[j].center + bs[j].size * 0.5f;
                    // j must reach across the face plane and extend past it
                    // on the outside by more than the touch tolerance.
                    const bool spans = s ? (jlo[a] <= plane + kTouch && jhi[a] >= plane + kTouch)
                                         : (jhi[a] >= plane - kTouch && jlo[a] <= plane - kTouch);
                    if (!spans) continue;
                    const float ou = std::min(hi[u], jhi[u]) - std::max(lo[u], jlo[u]);
                    const float ov = std::min(hi[v], jhi[v]) - std::max(lo[v], jlo[v]);
                    if (ou > 0.0f && ov > 0.0f) covered += ou * ov;
                }
                if (covered < kCovered * face_area) {
                    mask |= 1 << (a * 2 + s);
                    ++exposed_total;
                }
            }
        }
        brush_face_mask_[i] = mask;
    }
    log::infof("[spom] box relief: %d/%zu brush faces exposed", exposed_total,
               bs.size() * 6);
}

} // namespace vibe
