// Per-frame render-graph orchestration: VulkanEngine::draw() walks the
// whole frame -- depth pre-pass, shadow bake, world color pass, deferred
// lighting, TAA/FSR, bloom, compose, screenshot readback, present.
// Split out of vk_engine.cpp (maintainability pass).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/atmosphere.h"
#include "engine/vk_engine/state/fsr2.h"
#include "engine/vk_engine/state/fog.h"
#include "engine/vk_engine/state/svgf.h"
#include "engine/vk_engine/state/taau.h"
#include "engine/vk_engine/state/clouds.h"
#include "engine/vk_engine/state/terrain_raymarch.h"
#include "engine/terrain_keep.h"
#include "engine/vk_engine/state/compose.h"
#include "engine/vk_engine/state/taa.h"
#include "engine/vk_engine/state/fsr3.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/sun_shadow.h"
#include "engine/vk_engine/state/plants_first.h"
#include "engine/vk_engine/state/plants_first_gpu.h"
#include "engine/globe.h"
// Pulled in here (not in vk_engine.h) so the unique_ptr<voxel::VoxelWorld>
// member's destructor can be generated in this TU where the type is
// complete. Forward-declared in the header to keep its include surface tight.
// Must be at file scope (NOT inside namespace vibe) so voxel_world.h's
// `namespace vibe::voxel` resolves to the same fully-qualified name as
// the forward decl in vk_engine.h.
#include "engine/voxel/voxel_world.h"

#include "engine/audio.h"
#include "engine/world_sound.h"

#include "engine/frustum.h"
#include "engine/gltf_loader.h"
#include "engine/cpu_prof.h"
#include "engine/log.h"
#include "engine/texture.h"
#include "engine/window.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"

#include <VkBootstrap.h>
#include <GLFW/glfw3.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>

// stb_image declarations only — implementation owned by skybox.cpp's TU.
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeinfo>
#include "engine/vk_engine/prim_stats.h"     // (VIBE_LOG_PRIMS)

#ifndef VIBE_SHADER_DIR
#define VIBE_SHADER_DIR "shaders"
#endif

namespace vibe {

void fg_test_bring_to_front(void* hwnd);   // (dlss.cpp: VIBE_TEST_FOCUS_AT)
// Compose push constants (compose.frag + its -DSKY_FILL variant).
struct ComposePC {
    glm::vec4 viewport;
    glm::vec4 bloom_params;
    glm::vec4 sun_dir;
    glm::vec4 sun_color;
    glm::vec4 sky_color;
    glm::vec4 flare_params;   // strength, threshold, dispersal, halo_w
    glm::vec4 flare_params2;  // ghost_count, aberration, enabled, _
    glm::vec4 sun_screen;     // xy = sun screen-uv, z = visibility (0/1), w = spare
    glm::vec4 sharpen_params; // x = post-TAA unsharp strength, yzw spare
    // Brush indicator ring drawn on the terrain in compose.frag.
    // xy = brush world XZ, z = brush radius (m), w = enabled (0/1).
    // Reconstructs each pixel's world position from depth +
    // inv_view_proj so the ring projects onto whatever surface
    // is under the brush hit (no separate gizmo geometry).
    glm::vec4 brush_indicator;
    glm::mat4 inv_view_proj;
    // Physical sky: x = sky_mode (1 = atmosphere), y = intensity,
    // z = camera radius in planet space (km), w = AP max distance (km).
    glm::vec4 atmo;
    glm::vec4 tone;   // x = tonemap mode (0 ACES, 1 AgX, 2 PBR Neutral)
};

void VulkanEngine::draw(uint32_t img_index) {
    auto& frame = current_frame();
    { CPU_SCOPE("async-reap"); gpu_async_reap(device_, false); }     // (uploads and BLAS builds the GPU has finished: their staging freed, their BLAS traceable - mesh.h)
    auto dz_t = std::chrono::steady_clock::now();
    auto dz_mark = [&]() {
        auto n = std::chrono::steady_clock::now();
        float ms = std::chrono::duration<float, std::milli>(n - dz_t).count();
        dz_t = n;
        return ms;
    };

    // Snapshot every dynamic body's world matrix + AABB ONCE for this frame.
    // rebuild_tlas (below) and render_world (in the rendering pass) both read
    // from this cache, so we avoid repeating O(n) Jolt queries.
    { CPU_SCOPE("dyn-cache"); rebuild_dyn_render_cache(); }

    // Two frames in flight: no CPU wait for the previous frame here. Its
    // GPU work may still be running, so everything written below goes to
    // per-slot memory (upload ring, TLAS instance slot, CLOD / FX rings)
    // and the TLAS rebuild waits on the GPU for the previous graphics
    // submit (gfx_timeline_). See UploadRing in vk_engine.h.
    dz_mark();
    // VIBE_SERIAL_FRAMES=1: old behaviour (CPU waits for the previous frame)
    // - A/B switch for the frames-in-flight path.
    static const bool serial_frames = std::getenv("VIBE_SERIAL_FRAMES") != nullptr;
    if (serial_frames) wait_gpu_frames_idle();
    { CPU_SCOPE("frame-prep");
    begin_frame_uploads();
    post_fx_prepare();   // (post_fx.cpp: resize, enclosure rays - before anything binds its sets)
    terrain_water_pass_prepare();   // (terrain_water_pass.cpp: the water hit picture's size)
    water_grid_prepare(); }   // (water_grid.cpp: the sea grid's depth picture size, this frame's on / off - before anything binds the scene set)
    hitch_draw_[0] = dz_mark();

    // The frame's camera and every soldier's pose: the TLAS build skins their ray-tracing copies.
    { CPU_SCOPE("poses"); pose_characters_for_frame(); }

    // ---------- Compute queue: per-frame TLAS rebuild ----------
    { CPU_SCOPE("tlas"); submit_tlas_build(frame); }
    hitch_draw_[1] = dz_mark();

    // ---------- Graphics command buffer ----------
    const uint32_t gpu_query_slot = frame_number_ % kFrameOverlap;
    { CPU_SCOPE("rec-begin");   begin_frame_commands(frame, gpu_query_slot); }   // camera, uploads, culling, CLOD
    { CPU_SCOPE("rec-shadow");  record_shadow_passes(frame); }                   // sun shadow, depth pre-pass, half-rate shadow
    { CPU_SCOPE("rec-world");   record_terrain_and_world(frame); }               // low-res raymarch terrain + world G-buffer
    { CPU_SCOPE("rec-light");   record_lighting_and_upscale(frame); }            // deferred, SVGF, TAA, sky fill, DLSS/FSR/TAAU
    static const bool kNoHud = std::getenv("VIBE_SHOT_NO_HUD") != nullptr;   // clean captures from the command line
    hide_ui_this_frame_ = kNoHud || (!pending_screenshot_path_.empty() && !pending_shot_ui_);   // F12 photo: no HUD / crosshair / debug boxes (a talk's test pictures keep it)
    { CPU_SCOPE("rec-compose"); record_compose_and_ui(frame, img_index); }       // bloom, compose, ImGui -> swapchain


    // Two screenshot triggers: the --screenshot CLI one-shot AND F12 in-game.
    std::string screenshot_path_this_frame;
    bool screenshot_is_oneshot = false;
    if (!pending_screenshot_path_.empty()) {
        screenshot_path_this_frame = pending_screenshot_path_;
        pending_screenshot_path_.clear();
        pending_shot_ui_ = false;
    } else if (!opts_.screenshot_path.empty() && !screenshot_taken_ &&
               static_cast<int>(frame_number_) >= opts_.screenshot_after_frames) {
        if (opts_.screenshot_burst <= 1) {
            screenshot_path_this_frame = opts_.screenshot_path;
            screenshot_is_oneshot = true;
        } else {
            // Burst: PATH.NN.ppm for N consecutive frames, exit after the
            // last one (screenshot_is_oneshot latches screenshot_taken_).
            int idx = static_cast<int>(frame_number_) -
                      opts_.screenshot_after_frames;
            char buf[512];
            std::snprintf(buf, sizeof(buf), "%s.%02d.ppm",
                          opts_.screenshot_path.c_str(), idx);
            screenshot_path_this_frame = buf;
            screenshot_is_oneshot = (idx + 1 >= opts_.screenshot_burst);
        }
    }
    bool want_screenshot = !screenshot_path_this_frame.empty();
    if (want_screenshot) {
        capture_screenshot(frame.command_buffer, swapchain_images_[img_index],
                           swapchain_extent_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }

    vkinit::transition_image(frame.command_buffer, swapchain_images_[img_index],
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                             VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    // history image was just sampled by compose; leave it in SHADER_READ_ONLY
    // for next frame's TAA-pass read of this slot.

    if (gpu_query_pool_) {
        const uint32_t base = gpu_query_slot *
                              static_cast<uint32_t>(kQueriesPerFrame);
        vkCmdWriteTimestamp(frame.command_buffer,
                            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                            gpu_query_pool_,
                            base + static_cast<uint32_t>(kStageScene) * 2u + 1u);
        gpu_query_recorded_mask_ |= uint64_t{1} << gpu_query_slot;
    }
    { CPU_SCOPE("rec-end"); vk_check(vkEndCommandBuffer(frame.command_buffer), "vkEndCommandBuffer"); }

    // Snapshot for next frame's reprojection.
    prev_view_proj_ = last_view_proj_;
    prev_view_proj_valid_ = true;
    // Snapshot the jitter we used this frame so the next frame can
    // compute (cur_jitter − prev_jitter) and emit unjittered motion.
    prev_jitter_ = current_frame_view_.jitter;
    history_write_slot_ = 1 - history_write_slot_;

    // Two wait semaphores on the graphics submit:
    //   1. swapchain image acquired (wait at COLOR_ATTACHMENT_OUTPUT — the
    //      compose pass writes to the swapchain image).
    //   2. TLAS build completed on the compute queue (wait at FRAGMENT_SHADER —
    //      cube.frag's ray queries dereference the TLAS during the world pass).
    VkSemaphoreSubmitInfo waits[2] = {
        vkinit::semaphore_submit_info(
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, frame.swapchain_semaphore),
        vkinit::semaphore_submit_info(
            // + COMPUTE: the froxel fog pass ray-queries the TLAS from compute.
            // + AS_BUILD: record_tlas_publish clones the stage TLAS at frame start.
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
            VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, frame.tlas_build_done),
    };
    // Signals: present semaphore + the frames-in-flight timeline (next
    // frame's TLAS rebuild waits for this value).
    VkSemaphoreSubmitInfo signals[2] = {
        vkinit::semaphore_submit_info(
            VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT, render_semaphores_[img_index]),
        VkSemaphoreSubmitInfo{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .pNext = nullptr,
            .semaphore = gfx_timeline_,
            .value = gfx_timeline_value_ + 1,
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .deviceIndex = 0,
        },
    };
    auto cmd_info = vkinit::command_buffer_submit_info(frame.command_buffer);
    VkSubmitInfo2 submit{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .pNext = nullptr, .flags = 0,
        .waitSemaphoreInfoCount = 2,
        .pWaitSemaphoreInfos = waits,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos = &cmd_info,
        .signalSemaphoreInfoCount = 2,
        .pSignalSemaphoreInfos = signals,
    };

    sl_marker(2);   // PCL render submit start
    { CPU_SCOPE("submit");
    vk_check(vkQueueSubmit2(graphics_queue_, 1, &submit, frame.render_fence),
             "vkQueueSubmit2"); }
    sl_marker(3);   // PCL render submit end
    ++gfx_timeline_value_;
    upload_ring_.in_frame = false;

    if (want_screenshot) {
        CPU_SCOPE("screenshot");
        cpuprof::ignore_frame_time();
        vk_check(vkWaitForFences(device_, 1, &frame.render_fence, VK_TRUE, UINT64_MAX),
                 "screenshot vkWaitForFences");
        write_ppm(screenshot_path_this_frame, swapchain_extent_.width, swapchain_extent_.height);
        if (screenshot_is_oneshot) screenshot_taken_ = true;
        log::infof("[screenshot] saved %s", screenshot_path_this_frame.c_str());
    }

    // Session 5 — push the latest HUDLessColor into the FG context's
    // pacer state right before present. The SDK uses this for the next
    // pair of (real, generated) frames.
    { CPU_SCOPE("fg-config"); update_fsr3_fg_per_frame_config(); }

    // Route through FSR3 SwapChain proxy fn when active — that path
    // internally paces real + generated frames into the present chain.
    sl_marker(4);   // PCL present start
    anti_lag_mark(true);   // AMD Anti-Lag 2: present stage
    VkResult pres;
    { CPU_SCOPE("present"); pres = queue_present_image(img_index, render_semaphores_[img_index]); }
    sl_marker(5);   // PCL present end
    hitch_draw_[2] = dz_mark();
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) {
        resize_requested_ = true;
    } else if (swapchain_busy(pres, "present")) {
        // (the frame-generation proxy found no image of the real swapchain in time and skipped the present)
    } else if (pres != VK_SUCCESS) {
        vk_check(pres, "vkQueuePresentKHR");
    }
    fsr3_fg_ratio_tick();   // (every ~3 s: "[fg] FSR 3: x frames presented per rendered frame")
    {   // VIBE_TEST_FOCUS_AT=<frame>: the window brought to the front then (dlss.cpp fg_test_bring_to_front)
        static const long long focus_at = [] { const char* e = std::getenv("VIBE_TEST_FOCUS_AT"); return e ? std::atoll(e) : -1ll; }();
        if (focus_at >= 0 && frame_number_ == uint64_t(focus_at)) fg_test_bring_to_front(window_->native_handle());
    }
}

// ---------------------------------------------------------------------
// draw() stages. Each records one group of passes into frame.command_buffer
// (submit_tlas_build: the compute-queue TLAS rebuild) in frame order.
// ---------------------------------------------------------------------

// Capture per-frame camera state once for all render passes, and pose every soldier with it.
// Before the TLAS build: the nearest soldiers are in the ray-traced scene (body_rt.cpp), and
// their copies are skinned from this frame's poses.
void VulkanEngine::pose_characters_for_frame() {
    current_frame_view_ = compute_frame_view();
    if (flashlight_on_) flash_pos_ = player_eye_drawn_ + flash_off_;   // ride on the interpolated eye (the camera's, except in third person: tps.cpp)
    { CPU_SCOPE("+pose-player"); update_player_body(last_frame_dt_); }
    seat_after_body();                 // (player/seat.cpp: first person low in a seat with no seated pose - no standing body round the eye)
    { CPU_SCOPE("+pose-mp"); mp_pose_avatars(last_frame_dt_); }       // the other players (multiplayer)
    { CPU_SCOPE("+pose-npc"); npc_tick(last_frame_dt_); }            // the station's people and the traffic (npc_world.cpp)
    { CPU_SCOPE("+pose-corpses"); corpses_update(last_frame_dt_); }        // the fallen (ragdoll.cpp)
    { CPU_SCOPE("+pose-sharks"); sharks_tick(last_frame_dt_); }           // the sharks in the sea (sharks.cpp; after the people: they share the bone palette)
    { CPU_SCOPE("+pose-blood"); blood_update(last_frame_dt_); }          // drops, splats, pools, bleeding wounds (npc_hits.cpp; was in npc_tick, which can return early)
    { CPU_SCOPE("+pose-water-bodies"); water_bodies_tick(last_frame_dt_); }     // loose things in the water (water_fx.cpp)
}

void VulkanEngine::submit_tlas_build(FrameData& frame) {
    // Recorded onto a separate compute command buffer and submitted on the
    // compute queue (or graphics queue if hardware lacks a dedicated compute
    // family). Signals frame.tlas_build_done; the graphics submit below
    // waits on it at fragment-shader stage so cube.frag's ray queries see
    // a built TLAS. On NVIDIA with a separate compute family this overlaps
    // with the previous frame's raster on the graphics queue.
    {
        auto begin_c = vkinit::command_buffer_begin_info(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
        vk_check(vkBeginCommandBuffer(frame.compute_buffer, &begin_c),
                 "vkBeginCommandBuffer compute");
        rebuild_tlas(frame.compute_buffer);
        vk_check(vkEndCommandBuffer(frame.compute_buffer),
                 "vkEndCommandBuffer compute");

        VkCommandBufferSubmitInfo cb_info{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
            .pNext = nullptr,
            .commandBuffer = frame.compute_buffer,
            .deviceMask = 0,
        };
        VkSemaphoreSubmitInfo signal_info{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .pNext = nullptr,
            .semaphore = frame.tlas_build_done,
            .value = 0,
            // Ensure the AS-build write has completed before the graphics
            // queue's fragment shader reads the TLAS. The semaphore is
            // signaled at the AS-build stage; the graphics queue waits at
            // FRAGMENT_SHADER_BIT.
            .stageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
            .deviceIndex = 0,
        };
        VkSubmitInfo2 csubmit{
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
            .pNext = nullptr, .flags = 0,
            // No wait: the build targets tlas_stage_[slot], which only frame
            // N-2 (fence already waited) touched - it overlaps frame N-1.
            .waitSemaphoreInfoCount = 0, .pWaitSemaphoreInfos = nullptr,
            .commandBufferInfoCount = 1, .pCommandBufferInfos = &cb_info,
            .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &signal_info,
        };
        CPU_SCOPE("+tlas-submit");
        vk_check(vkQueueSubmit2(compute_queue_, 1, &csubmit, VK_NULL_HANDLE),
                 "vkQueueSubmit2 compute (TLAS build)");
    }
}

void VulkanEngine::begin_frame_commands(FrameData& frame, uint32_t gpu_query_slot) {
    auto begin = vkinit::command_buffer_begin_info(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
    vk_check(vkBeginCommandBuffer(frame.command_buffer, &begin), "vkBeginCommandBuffer");
    // GPU watchdog: reset this slot's queries and write the BEGIN
    // timestamp at TOP_OF_PIPE. The matching END timestamp goes in
    // before vkEndCommandBuffer below, into kStageScene's slot — the
    // pair brackets the entire frame so total GPU time can be diff'd
    // out post-fence-wait. (Other GpuStage slots stay zero — wire
    // per-stage breakdown later if we need to localise costs.)
    if (gpu_query_pool_) {
        const uint32_t base = gpu_query_slot *
                              static_cast<uint32_t>(kQueriesPerFrame);
        vkCmdResetQueryPool(frame.command_buffer, gpu_query_pool_, base,
                            static_cast<uint32_t>(kQueriesPerFrame));
        vkCmdWriteTimestamp(frame.command_buffer,
                            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            gpu_query_pool_,
                            base + static_cast<uint32_t>(kStageScene) * 2u);
    }

    // Capture per-frame camera state once for all three render passes
    // (terrain raymarch LR, depth pre-pass, color pass). Replaces three
    // identical aspect/lerp/view/proj/Halton-jitter rebuilds per frame.
    prof_begin_frame(frame.command_buffer, gpu_query_slot);
    // (the frame's camera and the soldiers' poses: pose_characters_for_frame, before the TLAS build)
    finish_terrain_raymarch_pipeline(0);   // (variants of the terrain shader still compiling on a first start)
    { CPU_SCOPE("+terrain-patches"); update_terrain_patches(); }   // (before the scene constants: terrain_patches.cpp)
    // Scene UBO + per-pass UBOs: staged after this frame's camera so
    // camera_pos / jitter are current, then copied in one batch before any
    // pass reads them (frames in flight - see frame_upload.cpp).
    // Ground clutter follows the active terrain surface (raymarch FBM is
    // finer than the CPU heightmap) - no-op unless the mode was toggled.
    if (scatter_.rm_surface != rt_.terrain_raymarch_enabled) {
        wait_gpu_frames_idle();   // rewrites the live (single-buffered) clutter instances
        scatter_set_raymarch_surface(scatter_, rt_.terrain_raymarch_enabled);
    }
    { CPU_SCOPE("+scene-ubo"); update_scene_ubo(); write_pass_ubos(); }
    flush_frame_uploads(frame.command_buffer);
    record_sun_horizon_upload(frame.command_buffer, gpu_query_slot);
    record_nf_upload(frame.command_buffer, gpu_query_slot);
    record_hw_upload(frame.command_buffer, gpu_query_slot);
    record_region_uploads(frame.command_buffer, gpu_query_slot);     // (regions.cpp: a height tile -> its layer)
    record_ground_shapes_upload(frame.command_buffer, gpu_query_slot);     // (ground_shapes.cpp: the level's shapes by cell, when the camera left the windows' middle)
    record_tlas_publish(frame.command_buffer);   // this frame's TLAS -> tlas_
    prof_mark(frame.command_buffer, "uploads_tlas");
    weather_shelter_dispatch(frame.command_buffer);   // what is over the ground round the player, for the rain (weather_shelter.cpp)
    prof_mark(frame.command_buffer, "weather_shelter");
    face_morph_dispatch(frame.command_buffer);        // the nearest faces' shapes, before any draw skins them (people/face_morph.cpp)
    prof_mark(frame.command_buffer, "face_morph");
    // GPU vegetation: cull + LOD-select every instance, fill indirect draws.
    // Where the camera is on the planet's map, the water level and the snow: for the ground seen from high up (compose.frag planet_surface).
    if (exposure_buf_) {
        // (the nearest site: the one the view from high up can show - compose.frag planet_surface)
        const glm::vec3 site_planet = site_near_ > 0 ? glm::vec3(globe::site(site_near_).G) : glm::vec3(0.0f);
        const float pl[24] = { current_frame_view_.eye_pos.x * 0.001f, current_frame_view_.eye_pos.z * 0.001f, rt_.water_level, env_->snow,
                               rt_.terrain_h_sand_grass_start, rt_.terrain_h_sand_grass_end, rt_.terrain_h_grass_dirt_start, rt_.terrain_h_grass_dirt_end,
                               rt_.terrain_h_dirt_rock_start, rt_.terrain_h_dirt_rock_end, rt_.terrain_h_rock_snow_start, rt_.terrain_h_rock_snow_end,
                               // the local cloud layer's top (m): above it the clouds are composited over the land too
                               (rt_.clouds_enabled && rt_.sky_mode == 1) ? glm::clamp(rt_.cloud_base_m, 400.0f, 8000.0f) + glm::clamp(rt_.cloud_tower_m, 300.0f, 12000.0f) : 1.0e9f,
                               // ... and the weather field of clouds.comp (coverage, cloud size, metres the wind has carried it)
                               glm::clamp(rt_.cloud_coverage, 0.0f, 1.0f), glm::clamp(rt_.cloud_scale, 0.3f, 4.0f), float(cloud_->travel),
                               // the layer's base (m): from above it the clouds are in front of the land
                               (rt_.clouds_enabled && rt_.sky_mode == 1) ? glm::clamp(rt_.cloud_base_m, 400.0f, 8000.0f) : 1.0e9f, 
                               // the hour angle: how far the sky has turned (the stars, compose.frag star_sky_dir)
                               rt_.day_night_enabled ? (rt_.time_of_day - 12.0f) / 24.0f * 6.2831853f : 0.0f,
                               // the second site's place on the planet (x, y here; z in the last slot below)
                               site_planet.x, site_planet.y,
                               // the sunlight as the landscape gets it (scene.sun_color: golden-hour colour x intensity)
                               last_sun_rgb_.x * rt_.sun_intensity, last_sun_rgb_.y * rt_.sun_intensity, last_sun_rgb_.z * rt_.sun_intensity, site_planet.z };
        vkCmdUpdateBuffer(frame.command_buffer, exposure_buf_, 16, sizeof(pl), pl);
        // The globe: the frame at the camera's ground point and the FBM lattice there.
        {
            struct { float f[12]; int32_t cells[globe::kOctaves][4]; float fracs[globe::kOctaves][4]; } gb{};
            const globe::Chart& gc = globe::current();
            const glm::dmat3 fc = globe::frame_at(gc, double(current_frame_view_.eye_pos.x), double(current_frame_view_.eye_pos.z));
            for (int c = 0; c < 3; ++c) { gb.f[c * 4 + 0] = float(fc[c].x); gb.f[c * 4 + 1] = float(fc[c].y); gb.f[c * 4 + 2] = float(fc[c].z); }
            globe::lattice(fc[1] * globe::kR, gb.cells, gb.fracs);
            vkCmdUpdateBuffer(frame.command_buffer, exposure_buf_, 112, sizeof(gb), &gb);
        }
    }
    // The depth pyramids the culls test against (shaders/hiz_test.glsl): last frame's depth, then
    // this frame's patch terrain - drawn here, before the culls (terrain_patches_early).
    { CPU_SCOPE("+occlusion"); occlusion_begin(frame.command_buffer); terrain_patches_early(frame.command_buffer); prof_mark(frame.command_buffer, "occl_pyramids"); }
    { CPU_SCOPE("+veg-cull");      // (by step: +vc-*, 2026-12-05 - 11 - 15 ms frames in a low flight)
      { CPU_SCOPE("+vc-veg"); cull_vegetation(frame.command_buffer); } prof_mark(frame.command_buffer, "cull_veg");
      { CPU_SCOPE("+vc-clusters"); cull_clusters(frame.command_buffer); } prof_mark(frame.command_buffer, "cull_clusters");
      { CPU_SCOPE("+vc-plants"); cull_plants(frame.command_buffer); } prof_mark(frame.command_buffer, "cull_plants");
      { CPU_SCOPE("+vc-partimp"); part_imp_frame(frame.command_buffer); }
      { CPU_SCOPE("+vc-static"); cull_static_clusters(frame.command_buffer); }
      { CPU_SCOPE("+vc-parts"); cull_mesh_parts(frame.command_buffer); } prof_mark(frame.command_buffer, "cull_parts");
      { CPU_SCOPE("+vc-chars"); cull_characters(frame.command_buffer); } }
    { CPU_SCOPE("+tex-stream"); tex_stream_tick(); }        // (texture levels by need: tex_stream_gpu.cpp)
    prof_mark(frame.command_buffer, "cull");

    // Quadtree CLOD terrain: select nodes + fill this frame's instance
    // ranges (camera list + light list). Must run after
    // compute_frame_view (camera frustum) and update_sun_shadow_light_vp
    // (light frustum), before any pass records terrain draws — depth,
    // colour and shadow all consume the same selection.
    { CPU_SCOPE("+clod"); update_terrain_clod_instances(); }

}

void VulkanEngine::record_shadow_passes(FrameData& frame) {
    // Sun shadow map pass — runs first so its depth target is in
    // SHADER_READ_ONLY_OPTIMAL by the time the scene color pass samples
    // it via grass.vert (binding 7). Skip the entire pass when no
    // consumer wants the result this frame: grass paths off + water-
    // surface shadows off / water itself off. Image stays in
    // SHADER_READ_ONLY from the previous pass (the init transition
    // covers the very first frame), so the descriptor read returns
    // stale-but-valid depth that nothing samples anyway.
    bool sun_shadow_needed =
        rt_.grass_enabled || rt_.grass_raymarch_enabled ||
        (rt_.water_enabled && rt_.water_shadows_enabled) ||
        scatter_.instance_count > 0;   // scatter.vert samples it every frame
    if (sun_shadow_needed && (frame_number_ & 1) == 0) {       // (every other frame: see update_sun_shadow_light_vp's call)
        prims::prim_switch(frame.command_buffer, prims::kSunMap);
        { CPU_SCOPE("+rec-sunmap"); render_sun_shadow_pass(frame.command_buffer); }
        prims::prim_stop(frame.command_buffer);
    }
    prof_mark(frame.command_buffer, "sun_shadow_map");
    // The trail and the wind field, BEFORE anything draws a plant: the depth pre-pass, the
    // plants' shadow maps and the colour pass must all move a leaf by the same wind (the colour
    // pass tests depth EQUAL - when these ran after the pre-pass, leaves near a moving car
    // dropped out in grey specks).
    { CPU_SCOPE("+rec-sims");
    { CPU_SCOPE("+sim-trail"); grass_trail_update(frame.command_buffer); }   // where people and cars have just been, for the plants (grass_trail.cpp)
    { CPU_SCOPE("+sim-wind"); wind_fluid_update(frame.command_buffer); }    // the air people and cars stir up, for the plants (wind_fluid.cpp)
    prof_mark(frame.command_buffer, "trail_wind");
    { CPU_SCOPE("+sim-water"); water_sim_update(frame.command_buffer); }     // the wind sea's cascades, the ripple field (water_sim.cpp)
    prof_mark(frame.command_buffer, "water_sim");
    { CPU_SCOPE("+sim-solver"); water_solver_update(frame.command_buffer); }  // the local shallow-water solver round the camera (water_solver.cpp)
    prof_mark(frame.command_buffer, "water_solver");
    { CPU_SCOPE("+sim-grid"); render_water_grid(frame.command_buffer); }    // the open sea's projected grid, its depth picture - before any terrain pass reads it (water_grid.cpp)
    prof_mark(frame.command_buffer, "water_grid");
    { CPU_SCOPE("+sim-clutter"); render_clutter_shadow(frame.command_buffer); }
    }
    prof_mark(frame.command_buffer, "clutter_shadow");

    // Batch the world-pass attachment transitions into a single
    // vkCmdPipelineBarrier2 — was 3 separate barrier calls each
    // forcing a driver cache flush. (Perf P1.)
    {
        const vkinit::ImageTransition kWorldStart[] = {
            { scene_color_image_, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
            { motion_vec_image_, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
            { gbuffer0_image_, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
            { gbuffer1_image_, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
            { depth_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
              VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL },
        };
        vkinit::transition_images_batch(frame.command_buffer,
                                         kWorldStart, 5);
    }

    VkClearValue clear_color{};
    clear_color.color = { { 0.55f, 0.72f, 0.95f, 1.0f } };  // sky color matches UBO
    VkClearValue clear_depth{};
    clear_depth.depthStencil.depth = vkpipe::kSceneDepthClear;

    // ---------- Pass 0: depth pre-pass (no color attachment) ----------
    // Populates depth_image_ with the front-most surface so the color pass's
    // depth_compare=LESS_OR_EQUAL early-rejects occluded pixels before the
    // expensive cube.frag (inline RT, sun-shadow PCSS, GI bounce) runs. The
    // color pass below uses depth loadOp=LOAD instead of CLEAR.
    {
        VkRenderingAttachmentInfo prepass_depth{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .pNext = nullptr,
            .imageView = depth_view_,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .resolveMode = VK_RESOLVE_MODE_NONE,
            .resolveImageView = VK_NULL_HANDLE,
            .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue = clear_depth,
        };
        VkRenderingInfo prepass_ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            // Depth pre-pass renders into depth_image_ at render_extent_;
            // the user's render_scale controls how many fragments it covers.
            .renderArea = { {0, 0}, render_extent_ },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 0, .pColorAttachments = nullptr,
            .pDepthAttachment = &prepass_depth, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(frame.command_buffer, &prepass_ri);
        { CPU_SCOPE("+rec-depth"); render_world_depth_pass(frame.command_buffer); }
        vkCmdEndRendering(frame.command_buffer);
    }
    prof_mark(frame.command_buffer, "depth_prepass");

    // Snapshot the prepass depth into a sampled image (binding 27). The
    // grass raymarcher draws INSIDE the colour pass, where the live depth
    // attachment cannot be sampled; with this copy it stops marching at
    // the nearest opaque surface instead of walking 96 steps through the
    // blade field behind castle walls. ~5 MB copy, negligible.
    if (depth_copy_image_) {
        VkCommandBuffer c = frame.command_buffer;
        const vkinit::ImageTransition pre[] = {
            { depth_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
              VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL },
            { depth_copy_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
              depth_copy_layout_valid_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                       : VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL },
        };
        vkinit::transition_images_batch(c, pre, 2);
        VkImageCopy region{};
        region.srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
        region.dstSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
        region.extent = { render_extent_.width, render_extent_.height, 1 };
        vkCmdCopyImage(c, depth_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       depth_copy_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &region);
        const vkinit::ImageTransition post[] = {
            { depth_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL },
            { depth_copy_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        };
        vkinit::transition_images_batch(c, post, 2);
        depth_copy_layout_valid_ = true;
    }

    // ---------- Pass 0.1: the small plants, before the ground is shaded (state/plants_first.h) ----------
    // Stones, flowers, ferns and the GPU-placed grass into the world pass's own targets, against the
    // pre-pass depth. Their depth then goes to the terrain's hit pass (the stop depth), so the ground
    // and the water are not shaded where a plant covers them - under a wood's floor of grass and ferns
    // that is most of the ground's pixels. The world pass below then LOADS the colour targets.
    // VIBE_PLANTS_FIRST=0/1: the small plants drawn after the ground as before (0) / before it (1), whatever the setting
    static const int kPlantsFirstHook = []{ const char* e = std::getenv("VIBE_PLANTS_FIRST"); return e ? std::atoi(e) : -1; }();
    const bool plants_first_on = plants_first::wanted(true, kPlantsFirstHook, rt_.terrain_raymarch_enabled, tr_use_lowres(),
                                                      terrain_water_pass_ready(false), scatter_.instance_count > 0 && scatter_pipeline_ != VK_NULL_HANDLE) &&
                                 plants_first::stop_depth().image != VK_NULL_HANDLE;
    plants_first::g_drawn = plants_first_on;      // (the world pass, in record_terrain_and_world, goes by this)
    if (plants_first_on) {
        VkCommandBuffer c = frame.command_buffer;
        VkClearValue zero{};
        VkRenderingAttachmentInfo pf_color[4] = {
            vkinit::color_attachment_info(scene_color_view_, &clear_color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
            vkinit::color_attachment_info(motion_vec_view_, &zero, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
            vkinit::color_attachment_info(gbuffer0_view_, &zero, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
            vkinit::color_attachment_info(gbuffer1_view_, &zero, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
        };
        VkRenderingAttachmentInfo pf_depth{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .pNext = nullptr,
            .imageView = depth_view_,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .resolveMode = VK_RESOLVE_MODE_NONE,
            .resolveImageView = VK_NULL_HANDLE,
            .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue = clear_depth,
        };
        VkRenderingInfo pf_ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            .renderArea = { {0, 0}, render_extent_ },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 4, .pColorAttachments = pf_color,
            .pDepthAttachment = &pf_depth, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(c, &pf_ri);
        plants_first::g_phase = plants_first::kPlantsOnly;
        { CPU_SCOPE("+rec-plants-first"); render_world(c); }
        plants_first::g_phase = plants_first::kAll;
        vkCmdEndRendering(c);
    }
    // The stop depth (binding 75): the depth as it is now - with the plants when they went first, else the
    // pre-pass alone (the hit pass then finds nothing nearer than the pre-pass and stops as it always did).
    if (plants_first::stop_depth().image) {
        VkCommandBuffer c = frame.command_buffer;
        plants_first::StopDepth& sd = plants_first::stop_depth();
        const vkinit::ImageTransition pre[] = {
            { depth_image_, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL },
            { sd.image, VK_IMAGE_ASPECT_DEPTH_BIT, sd.layout_valid ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL },
        };
        vkinit::transition_images_batch(c, pre, 2);
        VkImageCopy region{};
        region.srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
        region.dstSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
        region.extent = { render_extent_.width, render_extent_.height, 1 };
        vkCmdCopyImage(c, depth_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sd.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        const vkinit::ImageTransition post[] = {
            { depth_image_, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL },
            { sd.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        };
        vkinit::transition_images_batch(c, post, 2);
        sd.layout_valid = true;
        prof_mark(c, "plants_first");
    }

    // ---------- Pass 0.25: half-rate sun shadow producer ----------
    // Roadmap item #4 Phase 2 — when rt_.half_rate_shadows is on, fire
    // one RT shadow ray per half-res pixel into shadow_lr_image_ for
    // brushes + dyn props. cube.frag's Phase-3 bilateral consumer will
    // sample this instead of doing the inline 24/40-tap PCSS trace. The
    // entire pass is skipped (zero cost) when the toggle is off or the
    // shadow_strength slider is at 0.
    // (not with deferred lighting: only the forward path reads its result - it was traced
    // every frame for nothing)
    if (rt_.half_rate_shadows && shadow_lr_pipeline_ && !deferred_lighting_active_ &&
        rt_.shadow_strength > 0.0f) {
        vkinit::transition_image(frame.command_buffer, shadow_lr_image_,
                                 VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkClearValue lr_clear{};
        lr_clear.color = { { 0.0f, 0.0f, 0.0f, 0.0f } };
        VkRenderingAttachmentInfo sh_att = vkinit::color_attachment_info(
            shadow_lr_view_, &lr_clear,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingInfo sh_ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            .renderArea = { {0, 0}, shadow_lr_extent_ },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 1, .pColorAttachments = &sh_att,
            .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(frame.command_buffer, &sh_ri);
        render_world_shadow_lr_pass(frame.command_buffer);
        vkCmdEndRendering(frame.command_buffer);
        vkinit::transition_image(frame.command_buffer, shadow_lr_image_,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }

    prof_mark(frame.command_buffer, "shadow_lr");
}

void VulkanEngine::record_terrain_and_world(FrameData& frame) {
    VkClearValue clear_color{};
    clear_color.color = { { 0.55f, 0.72f, 0.95f, 1.0f } };  // sky color matches UBO
    VkClearValue clear_depth{};
    clear_depth.depthStencil.depth = vkpipe::kSceneDepthClear;
    wm_cache_bake(frame.command_buffer);        // the world's slow fields, when the camera has moved on (wm_cache.cpp)
    // (the trail and the wind field are brought up to date before the depth pre-pass: draw())
    // ---------- Pass 0.45: the terrain's low-resolution march ("march pre-pass") ----------
    // One ray per block of pixels finds how far it can go before the ground comes near;
    // the terrain pass - the full-resolution one in the world pass, or the low-resolution
    // terrain just below - starts its march there.
    if (tr_march_prepass_on()) {
        VkCommandBuffer c = frame.command_buffer;
        vkinit::transition_image(c, tr_->march_image, VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        vkinit::transition_image(c, tr_->shade_image, VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkClearValue mc{};
        mc.color = { { 0.0f, 0.0f, 0.0f, 0.0f } };          // 0 = nothing known: march from the eye
        VkRenderingAttachmentInfo m_att =
            vkinit::color_attachment_info(tr_->march_view, &mc, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        // (second attachment: the sun-shadow terms at the march's hits - cleared to "not valid")
        const VkRenderingAttachmentInfo m_atts[2] = {
            m_att, vkinit::color_attachment_info(tr_->shade_view, &mc, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) };
        VkRenderingInfo m_ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            .renderArea = { {0, 0}, tr_->march_extent },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 2, .pColorAttachments = m_atts,
            .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(c, &m_ri);
        render_terrain_march_prepass(c);
        vkCmdEndRendering(c);
        vkinit::transition_image(c, tr_->march_image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        vkinit::transition_image(c, tr_->shade_image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        prof_mark(c, "terrain_march_lo");
    }

    // ---------- Pass 0.5: low-res raymarch terrain (when scale < 1) ----------
    // Renders the FBM raymarch into tr_lr_* attachments at a fraction of
    // the main resolution. Compose pass at the start of the world color
    // pass below upscales it into scene_color/depth with depth-aware
    // composite so cube/castle/dyn-props (drawn afterwards) layer on top.
    if (tr_use_lowres() && (terrain_raymarch_pipeline_ || terrain_raymarch_lite_lr_pipeline_)) {
        // The "temporal" strategy: this frame's picture goes into the first or the second
        // target in turn, offset by a quarter of its pixel one way or the other (so the two
        // together sample twice as many places: a checkerboard); the compose pass puts this
        // one together with last frame's, which is still in the other target.
        const bool tb = tr_->lrb_color_view != VK_NULL_HANDLE && tr_->lrb_depth_view != VK_NULL_HANDLE;
        const uint64_t fn = uint64_t(frame_number_);
        tr_->lr_hist_ok = tb && tr_->lr_frame + 1 == fn;
        tr_->lr_frame = fn;
        tr_->lr_cur_b = tb && (fn & 1) != 0;
        tr_->lr_jit_prev = tr_->lr_jit;
        // (the temporal upscaler: the low-resolution picture offset inside its own pixel to
        //  keep_n x keep_n places in turn - at half size, the sixteen kept pixels under each of
        //  its own. lr_cur_b: which of the two kept pictures is this frame's.)
        // The terrain's own picture is kept in the STILL picture's pixels: the
        // main upscaler (DLSS, FSR) moves the camera by part of a pixel every frame, and a
        // history that followed it was sampled between its pixels again every frame - blurred
        // a little more each time, so nothing was gained. So the low-resolution terrain takes
        // that offset out again (the projection's offset j shows, at uv, the scene at uv + j / 2)
        // and adds its own places: lr_phase. The compose pass reads the kept picture
        // where its (moved) pixel lies in the still one.
        tr_->lr_phase = tb ? terrain_keep_phase(tr_->keep_n, fn) / glm::vec2(float(tr_->lr_extent.width), float(tr_->lr_extent.height)) : glm::vec2(0.0f);
        tr_->lr_jit = tb ? tr_->lr_phase - 0.5f * current_frame_view_.jitter : glm::vec2(0.0f);
        {   // (the camera stands still: every number of the view as last frame's)
            const glm::mat4& v = current_frame_view_.view;
            float dmax = 0.0f;
            for (int c = 0; c < 4; ++c) for (int r = 0; r < 3; ++r)
                dmax = std::max(dmax, std::abs(v[c][r] - tr_->keep_prev_view[c][r]) * (c == 3 ? 0.01f : 1.0f));
            tr_->cam_still = tb && tr_->lr_hist_ok && dmax < 1e-6f;
            tr_->keep_prev_view = v;
        }
        // Under a temporal upscaler (DLSS, FSR, TAA) the camera's sub-pixel offset covers one
        // pixel of the main picture over its sequence - of this smaller picture that is only a
        // part of a pixel (a quarter of its area at 50 %), so the upscaler kept seeing the same
        // blocks and their flicker and could not average them away. The low-resolution picture
        // is offset further, by the same sequence stretched to its own pixel; the compose pass
        // samples it back in place, so every main pixel still shows the scene where the
        // upscaler expects it - through a grid of samples that now moves over the whole block.
        if (!tb && rt_.terrain_rm_lr_full_jitter && current_frame_view_.jitter != glm::vec2(0.0f)) {
            const glm::vec2 stretch(float(render_extent_.width) / float(std::max(1u, tr_->lr_extent.width)),
                                    float(render_extent_.height) / float(std::max(1u, tr_->lr_extent.height)));
            // (the projection's offset j shows, at uv, the scene at uv + j / 2)
            tr_->lr_jit = 0.5f * current_frame_view_.jitter * (stretch - 1.0f);
        }
        // (the terrain's hit pass at this size, before its pass: terrain_water_pass.cpp)
        render_terrain_hit(frame.command_buffer, true);
        const VkImage     lr_ci = tr_->lr_color_image;
        const VkImageView lr_cv = tr_->lr_color_view;
        const VkImage     lr_di = tr_->lr_depth_image;
        const VkImageView lr_dv = tr_->lr_depth_view;
        vkinit::transition_image(frame.command_buffer, lr_ci,
                                 VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        vkinit::transition_image(frame.command_buffer, tr_->lr_motion_image,
                                 VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        vkinit::transition_image_aspect(frame.command_buffer, lr_di,
                                        VK_IMAGE_LAYOUT_UNDEFINED,
                                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                        VK_IMAGE_ASPECT_DEPTH_BIT);

        VkClearValue lr_clear_c{};
        lr_clear_c.color = { { 0.0f, 0.0f, 0.0f, 0.0f } };
        VkClearValue lr_clear_m{};
        lr_clear_m.color = { { 0.0f, 0.0f, 0.0f, 0.0f } };
        VkClearValue lr_clear_d{};
        lr_clear_d.depthStencil.depth = vkpipe::kSceneDepthClear;

        VkRenderingAttachmentInfo lr_color_att =
            vkinit::color_attachment_info(lr_cv, &lr_clear_c,
                                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo lr_motion_att =
            vkinit::color_attachment_info(tr_->lr_motion_view, &lr_clear_m,
                                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo lr_color_atts[2] = { lr_color_att, lr_motion_att };
        VkRenderingAttachmentInfo lr_depth_att{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .pNext = nullptr,
            .imageView = lr_dv,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .resolveMode = VK_RESOLVE_MODE_NONE,
            .resolveImageView = VK_NULL_HANDLE,
            .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue = lr_clear_d,
        };
        // Optional attachment-based VRS — chained via pNext. The texel
        // size + shading-rate combiner are pipeline state; the attachment
        // image just supplies the per-tile rate.
        VkRenderingFragmentShadingRateAttachmentInfoKHR vrs_info{};
        if (vrs_supported_ && vrs_view_) {
            vrs_info.sType = VK_STRUCTURE_TYPE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR;
            vrs_info.imageView = vrs_view_;
            vrs_info.imageLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
            vrs_info.shadingRateAttachmentTexelSize = vrs_texel_size_;
        }
        VkRenderingInfo lr_ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            // No VRS here: the rate image maps full-res pixels, so on the
            // low-res target it put coarse shading in the wrong places.
            .pNext = nullptr,
            .flags = 0,
            .renderArea = { {0, 0}, tr_->lr_extent },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 2, .pColorAttachments = lr_color_atts,
            .pDepthAttachment = &lr_depth_att, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(frame.command_buffer, &lr_ri);

        VkViewport lr_vp{};
        lr_vp.x = 0.0f; lr_vp.y = 0.0f;
        lr_vp.width  = static_cast<float>(tr_->lr_extent.width);
        lr_vp.height = static_cast<float>(tr_->lr_extent.height);
        lr_vp.minDepth = 0.0f; lr_vp.maxDepth = 1.0f;
        vkCmdSetViewport(frame.command_buffer, 0, 1, &lr_vp);
        VkRect2D lr_sc{ {0, 0}, tr_->lr_extent };
        vkCmdSetScissor(frame.command_buffer, 0, 1, &lr_sc);

        render_terrain_raymarch_lr(frame.command_buffer);

        vkCmdEndRendering(frame.command_buffer);

        // Transition all three to SHADER_READ_ONLY for the compose pass.
        vkinit::transition_image(frame.command_buffer, lr_ci,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        vkinit::transition_image(frame.command_buffer, tr_->lr_motion_image,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        vkinit::transition_image_aspect(frame.command_buffer, lr_di,
                                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                        VK_IMAGE_ASPECT_DEPTH_BIT);
    }
    prof_mark(frame.command_buffer, "terrain_raymarch_lr");

    // ---------- Pass 0.52: the patch terrain's depth picture ----------
    // (terrain_patches.cpp: the ground as instanced grid patches, depth only, into the depth
    //  target of the low-resolution terrain above - which does not run then. The terrain pass
    //  in the world pass reads it in place of marching.)
    if (terrain_patches_active()) {
        prims::prim_switch(frame.command_buffer, prims::kTerrainPatches);
        render_terrain_patch_depth(frame.command_buffer);
        prims::prim_stop(frame.command_buffer);
        prof_mark(frame.command_buffer, "terrain_patches");
    }
    // ---------- Pass 0.53: the baked ground texture - what is missing of it ----------
    update_terrain_bake(frame.command_buffer);
    prof_mark(frame.command_buffer, "terrain_bake");
    update_ground_sun(frame.command_buffer);    // the still objects' sun shadow on far ground, kept (ground_sun.cpp)
    prof_mark(frame.command_buffer, "ground_sun");
    // ---------- Pass 0.54: the ground's object effects (ground_fx.cpp): the capture of placed objects, the decals, their block ----------
    ground_fx_frame(frame.command_buffer);
    prof_mark(frame.command_buffer, "ground_fx");

    // ---------- Pass 0.55: the terrain's temporal upscaler ----------
    // (terrain_rm_resolve.frag: this frame's low-resolution terrain and the kept
    //  terrain picture of the frame before, into this frame's - which the compose pass in the
    //  world pass then takes its colour from.)
    if (tr_use_lowres() && tr_->lrb_color_view && tr_->lrb_depth_view && tr_->resolve_pipeline &&
        (terrain_raymarch_pipeline_ || terrain_raymarch_lite_lr_pipeline_)) {
        VkCommandBuffer c = frame.command_buffer;
        const VkImage     h_img  = tr_->lr_cur_b ? tr_->lrb_depth_image : tr_->lrb_color_image;
        const VkImageView h_view = tr_->lr_cur_b ? tr_->lrb_depth_view  : tr_->lrb_color_view;
        vkinit::transition_image(c, h_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkClearValue zc{};
        VkRenderingAttachmentInfo h_att = vkinit::color_attachment_info(h_view, &zc, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingInfo h_ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            .renderArea = { {0, 0}, tr_->keep_extent },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 1, .pColorAttachments = &h_att,
            .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(c, &h_ri);
        VkViewport hvp{};
        hvp.width = float(tr_->keep_extent.width); hvp.height = float(tr_->keep_extent.height);
        hvp.minDepth = 0.0f; hvp.maxDepth = 1.0f;
        vkCmdSetViewport(c, 0, 1, &hvp);
        VkRect2D hsc{ {0, 0}, tr_->keep_extent };
        vkCmdSetScissor(c, 0, 1, &hsc);
        render_terrain_raymarch_compose(c, true);
        vkCmdEndRendering(c);
        vkinit::transition_image(c, h_img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        prof_mark(c, "terrain_resolve");
    }

    // ---------- Pass 0.65: the ground's shading rate, from that march ----------
    // (terrain_vrs.frag: one number per tile of pixels - 2 x 2 where all the ground in the
    //  tile is near, every pixel elsewhere. Without the march there are no distances to go
    //  by, and the rate image is not used: every pixel.)
    const bool world_vrs_on = rt_.terrain_vrs > 0 && tr_vrs_near_m() > 0.5f && vrs_supported_ && vrs_view_ && !tr_use_lowres() &&
                              tr_march_prepass_on() && tr_->vrs_pipeline != VK_NULL_HANDLE &&
                              vrs_extent_.width * vrs_texel_size_.width >= render_extent_.width &&
                              vrs_extent_.height * vrs_texel_size_.height >= render_extent_.height;
    if (world_vrs_on) {
        VkCommandBuffer c = frame.command_buffer;
        vkinit::transition_image(c, vrs_image_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkClearValue zc{};
        VkRenderingAttachmentInfo r_att = vkinit::color_attachment_info(vrs_view_, &zc, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingInfo r_ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            .renderArea = { {0, 0}, vrs_extent_ },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 1, .pColorAttachments = &r_att,
            .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(c, &r_ri);
        render_terrain_vrs_rate(c);
        vkCmdEndRendering(c);
        vkinit::transition_image(c, vrs_image_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR);
        prof_mark(c, "terrain_rate");
    }

    // ---------- Pass 0.7: the terrain's hit (terrain_water_pass.cpp; read by the ground and water draws in the world pass) ----------
    if (rt_.terrain_raymarch_enabled && !tr_use_lowres()) {
        render_terrain_hit(frame.command_buffer, false);
        prof_mark(frame.command_buffer, "terrain_hit");
    }
    auto color_att = vkinit::color_attachment_info(scene_color_view_,
                                                   plants_first::g_drawn ? nullptr : &clear_color,
                                                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    // Motion-vector attachment: cleared to (0, 0). cube.frag writes its
    // location=1 output for every brush/dyn fragment that survives the
    // depth test. Sky pixels (no fragment runs) keep the cleared 0; TAA's
    // existing "outside [0,1]" guard handles the resulting prev_uv branch.
    VkClearValue clear_motion{};
    clear_motion.color = { { 0.0f, 0.0f, 0.0f, 0.0f } };
    auto motion_att = vkinit::color_attachment_info(motion_vec_view_,
                                                    plants_first::g_drawn ? nullptr : &clear_motion,
                                                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    // G-buffer attachments (Phase 2 of deferred migration). Cleared to
    // (0, 0, 0, 0). cube.frag dual-writes albedo+material to gbuffer0 and
    // octa-normal+roughness+metallic to gbuffer1; other pipelines drawing
    // in this scope (water, voxel, terrain, etc) don't write G-buffer
    // and the attachments keep cleared / previously-written values.
    VkClearValue clear_gbuf{};
    clear_gbuf.color = { { 0.0f, 0.0f, 0.0f, 0.0f } };
    auto gbuffer0_att = vkinit::color_attachment_info(gbuffer0_view_,
                                                     plants_first::g_drawn ? nullptr : &clear_gbuf,
                                                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    auto gbuffer1_att = vkinit::color_attachment_info(gbuffer1_view_,
                                                     plants_first::g_drawn ? nullptr : &clear_gbuf,
                                                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo color_atts[4] = { color_att, motion_att,
                                                gbuffer0_att, gbuffer1_att };

    VkRenderingAttachmentInfo depth_att{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .pNext = nullptr,
        .imageView = depth_view_,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .resolveMode = VK_RESOLVE_MODE_NONE,
        .resolveImageView = VK_NULL_HANDLE,
        .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        // LOAD (not CLEAR): depth was just written by the prepass above. The
        // color pipeline uses LESS_OR_EQUAL, so brushes/dyn props will pass
        // exactly at the depth value the prepass wrote, while particles,
        // projectiles and the viewmodel (which skipped the prepass) still
        // depth-test against existing world depth correctly.
        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = clear_depth,
    };
    // Shading rate of the raymarched ground (settings 'ground shading rate'): the rate image
    // is attached to the world pass; only the terrain pipeline listens to it (the others
    // have no shading-rate state: 1x1, attachment ignored).
    VkRenderingFragmentShadingRateAttachmentInfoKHR world_vrs{};
    if (world_vrs_on) {
        world_vrs.sType = VK_STRUCTURE_TYPE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR;
        world_vrs.imageView = vrs_view_;
        world_vrs.imageLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
        world_vrs.shadingRateAttachmentTexelSize = vrs_texel_size_;
    }
    VkRenderingInfo rendering{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .pNext = world_vrs_on ? &world_vrs : nullptr, .flags = 0,
        // Pass 1 outputs scene_color + motion_vec at render_extent_.
        .renderArea = { {0, 0}, render_extent_ },
        .layerCount = 1, .viewMask = 0,
        .colorAttachmentCount = 4, .pColorAttachments = color_atts,
        .pDepthAttachment = &depth_att, .pStencilAttachment = nullptr,
    };

    // ---------- Pass 1: scene → scene_color_image_ + motion_vec_image_ ----------
    // (svgf_->gi_image is in GENERAL — transitioned once at init via
    // one_time_submit in init_svgf_targets, survives recreate cleanly.)
    vkCmdBeginRendering(frame.command_buffer, &rendering);
    // When LR upscaling is active, run the compose first so the
    // upscaled raymarch terrain populates scene_color/motion/depth
    // before the rasterised geometry draws on top.
    if (tr_use_lowres() && tr_->compose_pipeline != VK_NULL_HANDLE) {
        VkViewport vp{};
        vp.x = 0.0f; vp.y = 0.0f;
        vp.width  = static_cast<float>(render_extent_.width);
        vp.height = static_cast<float>(render_extent_.height);
        vp.minDepth = 0.0f; vp.maxDepth = 1.0f;
        vkCmdSetViewport(frame.command_buffer, 0, 1, &vp);
        VkRect2D sc{ {0, 0}, render_extent_ };
        vkCmdSetScissor(frame.command_buffer, 0, 1, &sc);
        render_terrain_raymarch_compose(frame.command_buffer);
    }
    plants_first::g_phase = plants_first::g_drawn ? plants_first::kRest : plants_first::kAll;
    { CPU_SCOPE("+rec-colour"); render_world(frame.command_buffer); }
    plants_first::g_phase = plants_first::kAll;
    vkCmdEndRendering(frame.command_buffer);
    // The pre-pass depth copy has done its job for this frame (ground and
    // grass marches). Overwrite it with the FINISHED depth - ground, castle
    // walls and all: next frame's vegetation Hi-Z is built from it, so hills
    // and walls hide trees. (The pre-pass alone holds neither the raymarched
    // ground nor the relief walls, so almost nothing was ever occluded.)
    if (depth_copy_image_ && depth_copy_layout_valid_) {
        VkCommandBuffer c = frame.command_buffer;
        const vkinit::ImageTransition pre[] = {
            { depth_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
              VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL },
            { depth_copy_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL },
        };
        vkinit::transition_images_batch(c, pre, 2);
        VkImageCopy region{};
        region.srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
        region.dstSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
        region.extent = { render_extent_.width, render_extent_.height, 1 };
        vkCmdCopyImage(c, depth_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       depth_copy_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &region);
        const vkinit::ImageTransition post[] = {
            { depth_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL },
            { depth_copy_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        };
        vkinit::transition_images_batch(c, post, 2);
    }
    prof_mark(frame.command_buffer, "world_tail");
}

void VulkanEngine::record_lighting_and_upscale(FrameData& frame) {
    // ---------- Pass 2: TAA into history_image_[history_write_slot_] ----------
    // Flip scene_color + depth into shader-read for TAA in one batched
    // barrier (was 2 calls + a dead motion_vec one). The motion_vec
    // image isn't sampled by anyone right now — dropping its transition
    // saves a real cross-pass cache flush on the 16 MB RG16F surface.
    // Perf P1+P2.
    {
        const vkinit::ImageTransition kPostWorld[] = {
            { scene_color_image_, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { motion_vec_image_, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { gbuffer0_image_, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { gbuffer1_image_, VK_IMAGE_ASPECT_COLOR_BIT,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { depth_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
              VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        };
        vkinit::transition_images_batch(frame.command_buffer, kPostWorld, 5);
        // cube.frag imageStore()s the raw GI (svgf_->gi_image, GENERAL) that
        // deferred_lighting samples next: make those writes visible.
        {
            VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, nullptr,
                                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                 VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                 VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT };
            VkDependencyInfo di{}; di.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            di.memoryBarrierCount = 1; di.pMemoryBarriers = &mb;
            vkCmdPipelineBarrier2(frame.command_buffer, &di);
        }
    }

    // ---------- Pass 1c: GPU decals into the G-buffer (gpu_decals.cpp) ----------
    // After the whole world pass (the depth is final, screen-space displacement included),
    // before anything lights or reads the G-buffer.
    { CPU_SCOPE("+rec-decals"); gpu_decals_render(frame.command_buffer); }
    prof_mark(frame.command_buffer, "gpu_decals");
    // ---------- Pass 1c2: painted markings into the G-buffer (render/paint.cpp): after the decals, before the lighting ----------
    { CPU_SCOPE("+rec-paint"); paint_render(frame.command_buffer); }
    prof_mark(frame.command_buffer, "paint");

    // ---------- Pass 1d: Deferred lighting (Phase 3 of migration) ----------
    // Reads gbuffer0/1 + depth + sun_shadow and writes lit colour to
    // staging_color_image_. Skipped when deferred_lighting_active_ is
    // false (default until Phase 4 promotes this to the canonical scene
    // colour writer).
    { CPU_SCOPE("+rec-deferred"); render_deferred_lighting(frame.command_buffer); }
    prof_mark(frame.command_buffer, "deferred_lighting");
    dispatch_radiance_cache(frame.command_buffer);
    prof_mark(frame.command_buffer, "rcache");
    // When the toggle is on, blit the deferred output back into
    // scene_color so the downstream chain (SVGF, TAA, FSR3, compose)
    // sees the deferred result without descriptor surgery. scene_color
    // is currently in SHADER_READ_ONLY (post-world transition); the
    // blit needs it in TRANSFER_DST, then back to SHADER_READ_ONLY.
    if (deferred_lighting_active_) {
        vkinit::transition_image(frame.command_buffer, scene_color_image_,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageBlit blit{};
        blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        blit.srcOffsets[1] = { (int32_t)render_extent_.width,
                                (int32_t)render_extent_.height, 1 };
        blit.dstOffsets[1] = { (int32_t)render_extent_.width,
                                (int32_t)render_extent_.height, 1 };
        vkCmdBlitImage(frame.command_buffer,
                        staging_color_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        scene_color_image_,   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        1, &blit, VK_FILTER_NEAREST);
        vkinit::transition_image(frame.command_buffer, scene_color_image_,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    // Light under the skin of whoever is near (skin_blur.cpp): two passes over the skin's pixels.
    if (deferred_lighting_active_) render_skin_blur(frame.command_buffer);

    // ---------- Pass 1.5: SVGF deep denoise (4a-deep) ----------
    // Updates the per-pixel luminance moments (binding 22/23) by
    // reprojecting last frame's moments through motion_vec, then runs
    // a 3-pass a-trous filter with edge-stop weights derived from the
    // resulting per-pixel variance plus depth + normal-from-depth. The
    // final pass writes its filtered colour BACK into scene_color,
    // so TAA (below) sees a denoised input and its own single-pass
    // a-trous compounds rather than competes. No-op when
    // rt_.svgf_enabled is false (per-frame branch -- pipelines stand
    // up unconditionally so the toggle is allocation-free).
    prof_mark(frame.command_buffer, "deferred_blit");
    // FX: explosions (volumetric), contrails, laser beams - blended into
    // the lit HDR scene before SVGF/TAA/bloom.
    // GPU particles: emitted, simulated against this frame's depth and sorted (gpu_particles_gpu.cpp); drawn in render_fx.
    { CPU_SCOPE("+gpu-particles"); gpu_particles_update(frame.command_buffer); }
    blood_fluid_upload(frame.command_buffer);       // (the pools that changed, to their texture layers: blood_fluid_gpu.cpp; drawn in render_fx)
    { CPU_SCOPE("+render-fx"); render_fx(frame.command_buffer); }
    smoke_volume_motion(frame.command_buffer);      // (the smoke volume's own motion vectors where it covers the picture: smoke_volume.cpp)
    prof_mark(frame.command_buffer, "fx");
    { CPU_SCOPE("+rec-svgf"); render_svgf(frame.command_buffer, static_cast<uint32_t>(frame_number_)); }
    prof_mark(frame.command_buffer, "svgf");
    // Both history slots end the previous frame in SHADER_READ_ONLY (write slot
    // exited at frame end; read slot wasn't touched). Read slot needs no
    // transition; write slot moves into COLOR_ATTACHMENT.
    vkinit::transition_image(frame.command_buffer, history_image_[history_write_slot_],
                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

    // (TAA UBO: staged in write_pass_ubos() before the frame upload flush.)

    // Render TAA pass to the chosen history slot.
    {
        auto taa_color = vkinit::color_attachment_info(
            history_view_[history_write_slot_], nullptr,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingInfo ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            // History images live at render_extent_, so TAA renders at that.
            .renderArea = { {0, 0}, render_extent_ },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 1, .pColorAttachments = &taa_color,
            .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(frame.command_buffer, &ri);

        VkViewport vp{};
        vp.width = static_cast<float>(render_extent_.width);
        vp.height = static_cast<float>(render_extent_.height);
        vp.minDepth = 0.0f; vp.maxDepth = 1.0f;
        vkCmdSetViewport(frame.command_buffer, 0, 1, &vp);
        VkRect2D sc{ {0,0}, render_extent_ };
        vkCmdSetScissor(frame.command_buffer, 0, 1, &sc);

        vkCmdBindPipeline(frame.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, taa_->pipeline);
        vkCmdBindDescriptorSets(frame.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                taa_->pipeline_layout, 0, 1,
                                &taa_->desc_sets[history_write_slot_], 0, nullptr);
        vkCmdDraw(frame.command_buffer, 3, 1, 0, 0);
        vkCmdEndRendering(frame.command_buffer);
    }

    vkinit::transition_image(frame.command_buffer, history_image_[history_write_slot_],
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    prof_mark(frame.command_buffer, "taa");

    // ---------- Pass 2.15: sky fill (DLSS and FSR 3 paths) ----------
    // Put the real sky (atmosphere + clouds) into the render-res scene
    // colour BEFORE DLSS. Sky coverage lives in the colour's alpha, written
    // at the same jittered positions as the colour, so the blend
    // (colour += (sky - placeholder) * dst.alpha) is exact per pixel. DLSS
    // then upscales a finished image; compose no longer rebuilds the sky
    // at silhouettes from a mismatched depth / upscaled alpha (dark rims).
    // (FSR 3 too. Without it the sky was rebuilt after the upscaler from the jittered low-
    // resolution depth, which does not line up with FSR's anti-aliased edges: every object
    // against the sky kept a rim of the placeholder colour - bright bleeding, worst at night.)
    // (first: the block the sky fill and compose read - the moon, rain on the lens, heat shimmer)
    dispatch_lens_fx(frame.command_buffer);
    atmo_->dispatched_this_frame = false;
    sky_filled_this_frame_ = false;
    // (FSR 2 as well, 2026-12-06 - the path FSR 3 falls to when its DLL does not load, and DLSS when it cannot run:
    //  it was the one upscaler left with the sky rebuilt after it. The picture compose reads is FSR 2's exactly
    //  when compose_->uses_fsr2 says so: set before the frame is recorded.)
    if (rt_.fsr2_enabled && ((rt_.fsr_backend == 2 && dlss_active()) || (rt_.fsr_backend == 1 && fsr3_->context_valid) ||
                             (compose_->uses_fsr2 && fsr2_->context_valid)) &&
        deferred_lighting_active_ && sky_fill_pipeline_ != VK_NULL_HANDLE) {
        sky_filled_this_frame_ = true;
        VkCommandBuffer cmd = frame.command_buffer;
        if (rt_.sky_mode == 1) {
            dispatch_atmosphere(cmd);
            atmo_->dispatched_this_frame = true;
        }
        vkinit::transition_image(cmd, scene_color_image_,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        vkinit::transition_image(cmd, motion_vec_image_,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        auto sc_att = vkinit::color_attachment_info(scene_color_view_, nullptr,
                                                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const VkRenderingAttachmentInfo sky_atts[2] = {
            sc_att, vkinit::color_attachment_info(motion_vec_view_, nullptr, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) };
        VkRenderingInfo ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            .renderArea = { {0, 0}, render_extent_ },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 2, .pColorAttachments = sky_atts,
            .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(cmd, &ri);
        VkViewport vp{ 0.0f, 0.0f, float(render_extent_.width), float(render_extent_.height), 0.0f, 1.0f };
        vkCmdSetViewport(cmd, 0, 1, &vp);
        VkRect2D sc{ {0, 0}, render_extent_ };
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sky_fill_pipeline_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, compose_->pipeline_layout,
                                0, 1, &compose_->desc_sets[history_write_slot_], 0, nullptr);
        ComposePC sp{};
        const float rw = float(render_extent_.width), rh = float(render_extent_.height);
        sp.viewport = glm::vec4(rw, rh, 1.0f / rw, 1.0f / rh);
        {
            float pitch = glm::radians(rt_.sun_pitch_deg), yaw = glm::radians(rt_.sun_yaw_deg);
            glm::vec3 sun = glm::normalize(glm::vec3(std::cos(pitch) * std::sin(yaw), std::sin(pitch),
                                                     std::cos(pitch) * std::cos(yaw)));
            sp.sun_dir = glm::vec4(sun, rt_.sun_shaft_intensity);
        }
        sp.sun_color = glm::vec4(rt_.sun_color, rt_.sun_intensity * rt_.sun_glare_strength);
        sp.sky_color = glm::vec4(last_sky_rgb_, 1.0f);
        sp.flare_params2 = glm::vec4(0.0f, 0.0f, 0.0f, skybox_.hdr ? 1.0f : 0.0f);
        // High above the ground (flying out) the camera's position is so large that the
        // inverse view-projection loses the view DIRECTIONS in rounding (the horizon
        // tilted, the sky tore into bands). Directions do not need the position: use
        // the inverse of the projection times the rotation only. Below 2 km: as always.
        // (Always: the loss is there at any height, only smaller - from a few hundred metres up
        // the sky already showed horizontal bands. This pass only needs directions.)
        sp.inv_view_proj = glm::mat4(glm::inverse(glm::dmat4(current_frame_view_.proj) * glm::dmat4(glm::dmat3(current_frame_view_.view))));
        // Sky motion: last frame's view-projection (columns 0..2: a direction has w = 0),
        // with the jitter difference folded in like every other motion vector.
        // Carried in three fields the sky-fill shader does not use otherwise.
        {
            glm::mat4 P(0.0f);
            if (prev_view_proj_valid_) {
                glm::mat4 T(1.0f);
                if (rt_.fsr2_enabled) {
                    const glm::vec2 jd = -(current_frame_view_.jitter - prev_jitter_) * 0.5f;
                    T[3][0] = 2.0f * jd.x; T[3][1] = 2.0f * jd.y;
                }
                P = T * prev_view_proj_;
            }
            sp.bloom_params = P[0]; sp.sharpen_params = P[1]; sp.brush_indicator = P[2];
        }
        sp.atmo = glm::vec4((rt_.sky_mode == 1 && atmo_->pipeline) ? 1.0f : 0.0f,
                            std::max(0.0f, rt_.atmosphere_intensity),
                            6360.0f + std::max(current_frame_view_.eye_pos.y, 1.0f) * 0.001f,
                            std::max(0.5f, rt_.aerial_max_km));
        vkCmdPushConstants(cmd, compose_->pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(sp), &sp);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        vkinit::transition_image(cmd, scene_color_image_,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        vkinit::transition_image(cmd, motion_vec_image_,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        prof_mark(cmd, "sky_fill");
    }
    // Sun shafts into the render-resolution scene colour, before the upscaler
    // (any temporal upscaler: DLSS or FSR). See compose.frag SUN_SHAFTS.
    // ---- The cloud layer in front of the land ----
    // From inside or above the layer the clouds lie between the eye and the ground
    // (clouds.comp renders them over far geometry then). They go into the scene colour
    // here, before the upscaler - exactly as the sky's clouds do in the sky fill - so
    // they are the same clouds, as sharp and as steady. (Pasted in after the upscaler
    // they were the raw low-resolution buffer: blocks, or a blur to hide the blocks.)
    // (From below the layer as well: a mountain that stands above the cloud base has cloud in
    //  front of it. The pass discards every pixel clouds.comp left empty.)
    if (clouds_over_pipeline_ != VK_NULL_HANDLE && rt_.clouds_enabled && rt_.sky_mode == 1 && atmo_->pipeline &&
        rt_.cloud_coverage > 0.001f) {
        VkCommandBuffer cmd = frame.command_buffer;
        vkinit::transition_image(cmd, scene_color_image_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        auto att = vkinit::color_attachment_info(scene_color_view_, nullptr, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingInfo ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            .renderArea = { {0, 0}, render_extent_ },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 1, .pColorAttachments = &att,
            .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(cmd, &ri);
        VkViewport vp{ 0.0f, 0.0f, float(render_extent_.width), float(render_extent_.height), 0.0f, 1.0f };
        vkCmdSetViewport(cmd, 0, 1, &vp);
        VkRect2D sc{ {0, 0}, render_extent_ };
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, clouds_over_pipeline_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, compose_->pipeline_layout,
                                0, 1, &compose_->desc_sets[history_write_slot_], 0, nullptr);
        ComposePC op{};
        const float rw = float(render_extent_.width), rh = float(render_extent_.height);
        op.viewport = glm::vec4(rw, rh, 1.0f / rw, 1.0f / rh);
        op.atmo = glm::vec4(1.0f, std::max(0.0f, rt_.atmosphere_intensity),
                            6360.0f + std::max(current_frame_view_.eye_pos.y, 1.0f) * 0.001f, std::max(0.5f, rt_.aerial_max_km));
        // (the pixel's height above the ground: the pass leaves land under the cloud base alone)
        op.inv_view_proj = glm::mat4(glm::inverse(glm::dmat4(current_frame_view_.proj) * glm::dmat4(glm::dmat3(current_frame_view_.view))));
        vkCmdPushConstants(cmd, compose_->pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(op), &op);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        vkinit::transition_image(cmd, scene_color_image_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    sun_->shafts_prepass_ran = false;
    prof_mark(frame.command_buffer, "clouds_over");
    if (rt_.fsr2_enabled && sun_->shafts_pipeline != VK_NULL_HANDLE && rt_.sun_shaft_intensity > 0.001f &&
        !std::getenv("VIBE_SHAFTS_LATE")) {
        const float pitch = glm::radians(rt_.sun_pitch_deg), yaw = glm::radians(rt_.sun_yaw_deg);
        const glm::vec3 sun = glm::normalize(glm::vec3(std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw)));
        const glm::vec4 sun_clip = current_frame_view_.vp * glm::vec4(sun, 0.0f);
        if (sun_clip.w > 0.0f) {
            VkCommandBuffer cmd = frame.command_buffer;
            vkinit::transition_image(cmd, scene_color_image_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            auto att = vkinit::color_attachment_info(scene_color_view_, nullptr, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            VkRenderingInfo ri{
                .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                .pNext = nullptr, .flags = 0,
                .renderArea = { {0, 0}, render_extent_ },
                .layerCount = 1, .viewMask = 0,
                .colorAttachmentCount = 1, .pColorAttachments = &att,
                .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
            };
            vkCmdBeginRendering(cmd, &ri);
            VkViewport vp{ 0.0f, 0.0f, float(render_extent_.width), float(render_extent_.height), 0.0f, 1.0f };
            vkCmdSetViewport(cmd, 0, 1, &vp);
            VkRect2D sc{ {0, 0}, render_extent_ };
            vkCmdSetScissor(cmd, 0, 1, &sc);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sun_->shafts_pipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, compose_->pipeline_layout,
                                    0, 1, &compose_->desc_sets[history_write_slot_], 0, nullptr);
            ComposePC hp{};
            const float rw = float(render_extent_.width), rh = float(render_extent_.height);
            hp.viewport = glm::vec4(rw, rh, 1.0f / rw, 1.0f / rh);
            hp.sun_dir = glm::vec4(sun, rt_.sun_shaft_intensity * sun_horizon_visibility(current_frame_view_.eye_pos));
            hp.sun_color = glm::vec4(rt_.sun_color, rt_.sun_intensity * rt_.sun_glare_strength);
            hp.sun_screen = glm::vec4(sun_clip.x / sun_clip.w * 0.5f + 0.5f, sun_clip.y / sun_clip.w * 0.5f + 0.5f, 1.0f, 0.0f);
            hp.flare_params = glm::vec4(float(frame_number_ % 64), 0.0f, 0.0f, 0.0f);
            vkCmdPushConstants(cmd, compose_->pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(hp), &hp);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            vkCmdEndRendering(cmd);
            vkinit::transition_image(cmd, scene_color_image_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            sun_->shafts_prepass_ran = true;
        }
    }

    prof_mark(frame.command_buffer, "sun_shafts");
    // ---------- Pass 2.2: FSR2 dispatch (optional, replaces TAAU) ----------
    // When FSR2 is on, the SDK does its own temporal accumulation +
    // upscale from raw scene_color/depth/motion (NOT from the TAA history,
    // which is already temporally blended). TAA still runs each frame
    // because compose falls back to it when fsr2 toggles off; the per-
    // frame cost is negligible vs the world pass and avoids a one-frame
    // black flash on toggle.
    if (rt_.fsr2_enabled) {
        if (rt_.fsr_backend == 2 && dlss_active()) {   // else: FSR2 fallback below
            dispatch_dlss(frame.command_buffer);   // NVIDIA DLSS (Streamline)
        } else
        if (rt_.fsr_backend == 1 && !fsr3_->fatal) {
            // Lazy init on first frame the FSR3 backend is selected.
            // SEH-guarded: if init AVs in the SDK, fsr3_->fatal flips
            // and the next branch falls back to FSR2.
            if (!fsr3_->context_valid) init_fsr3();
            if (fsr3_->context_valid) {
                dispatch_fsr3(frame.command_buffer);
                // (frame generation through the swapchain proxy: its prepare pass, every frame - fsr3.cpp
                //  dispatch_fsr3_fg_prepare; VIBE_FSR3_NO_PREPARE=1 leaves it out, as it was)
                static const bool no_prep = std::getenv("VIBE_FSR3_NO_PREPARE") != nullptr;
                if (!no_prep && fsr3_->swapchain_active && fsr3_->fg_context_valid) dispatch_fsr3_fg_prepare(frame.command_buffer);
                // THE LOW-FRAME-RATE SWITCH. What it is for: a frame generated between two rendered
                // frames far apart in time shows its errors (smeared edges, judder) and the input
                // waits a rendered frame longer - below about 35 rendered frames a second AMD's
                // generation does more harm than good. So: off when the scene's own cost stays over
                // 28.6 ms (35 fps) for 5 s, on again when it stays under 22 ms (45 fps) for 5 s.
                // Measured on the GPU's frame time (gpu_timers_.scene_ms), NOT the loop's dt: with
                // generation on, the loop is held to half the display's rate (the pacer and the
                // proxy's present), so at 60 Hz it reads 33 ms whatever the scene costs.
                // Before 2026-12-10 it used the loop's dt at 50 / 60 fps with 1 - 2 s windows and
                // 3 s between switches; on the AMD machine it went off 10 - 20 s into every start
                // (45 - 52 fps there), and each switch makes the SDK wait for every present and
                // stop or start its presenter thread. Nothing is decided in the first 20 s after
                // the first frame or until 10 s after the background shader builds end (that low
                // rate is the loading), and no two switches come within 30 s.
                // Switching changes ONLY the FG configure call (update_fsr3_fg_per_frame_config:
                // frameGenerationEnabled); the proxy swapchain stays, as the SDK intends.
                fg_dt_avg_ms_ = fg_dt_avg_ms_ * 0.95f + gpu_timers_.scene_ms * 0.05f;
                const float  kDisableMs   = 1000.0f / 35.0f;
                const float  kEnableMs    = 1000.0f / 45.0f;
                const double kSustainS    = 5.0;
                const double kMinFlipS    = 30.0;
                const double kStartHoldS  = 20.0;
                const double kAfterBuildS = 10.0;
                const double now_s = glfwGetTime();
                // VIBE_TEST_FG_AUTO_OFF="<off_frame>[:<on_frame>]": forced off at
                // off_frame and on at on_frame (the automatic rule is skipped).
                static const char* t_auto = std::getenv("VIBE_TEST_FG_AUTO_OFF");
                if (t_auto) {
                    int f_off = -1, f_on = -1;
                    std::sscanf(t_auto, "%d:%d", &f_off, &f_on);
                    if (f_off >= 0 && uint64_t(f_off) == uint64_t(frame_number_) && !fg_runtime_disabled_) {
                        fg_runtime_disabled_ = true;
                        log::infof("[fsr3 fg] auto-disabled (test, frame %d) — proxy kept, generation off", f_off);
                    }
                    if (f_on >= 0 && uint64_t(f_on) == uint64_t(frame_number_) && fg_runtime_disabled_) {
                        fg_runtime_disabled_ = false;
                        log::infof("[fsr3 fg] auto-re-enabled (test, frame %d)", f_on);
                    }
                } else {
                    if (fsr3_->fg_auto_hold_until_s == 0.0) fsr3_->fg_auto_hold_until_s = now_s + kStartHoldS;
                    if (vkpipe::compile_status().active)
                        fsr3_->fg_auto_hold_until_s = std::max(fsr3_->fg_auto_hold_until_s, now_s + kAfterBuildS);
                    const bool held = now_s < fsr3_->fg_auto_hold_until_s ||
                                      now_s - fsr3_->fg_auto_last_flip_s < kMinFlipS;
                    // (the condition for a switch, and since when it has held without a break)
                    const bool want_flip = fg_runtime_disabled_ ? fg_dt_avg_ms_ < kEnableMs : fg_dt_avg_ms_ > kDisableMs;
                    if (held || !want_flip) {
                        fsr3_->fg_auto_cond_since_s = 0.0;
                    } else if (fsr3_->fg_auto_cond_since_s == 0.0) {
                        fsr3_->fg_auto_cond_since_s = now_s;
                    } else if (now_s - fsr3_->fg_auto_cond_since_s >= kSustainS) {
                        fg_runtime_disabled_ = !fg_runtime_disabled_;
                        fsr3_->fg_auto_cond_since_s = 0.0;
                        fsr3_->fg_auto_last_flip_s = now_s;
                        log::infof(fg_runtime_disabled_
                                   ? "[fsr3 fg] generation off - the scene costs %.1f ms on the GPU (< 35 fps rendered) for %.0f s; the proxy stays"
                                   : "[fsr3 fg] generation on again - the scene costs %.1f ms on the GPU (> 45 fps rendered) for %.0f s",
                                   double(fg_dt_avg_ms_), kSustainS);
                    }
                }
                // FG is on iff user opted in AND we're not auto-disabled.
                const bool fg_active = rt_.fg_enabled && !fsr3_->fg_fatal &&
                                       !fg_runtime_disabled_;
                if (fg_active) {
                    if (!fsr3_->fg_context_valid) init_fsr3_fg();
                    if (fsr3_->fg_context_valid) {
                        // Lazy-init the SwapChain proxy so generated frames
                        // actually reach the display via the SDK's pacer.
                        // NOT here: replacing the swapchain mid-draw left this
                        // frame recording into / presenting an image of the old
                        // one. run() does it before the next acquire.
                        if (!fsr3_->swapchain_active && !fsr3_->swapchain_fatal) {
                            fsr3_->swapchain_init_pending = true;
                        }
                    }
                }
                // (FG-off teardown handled by the universal gate above.)
            } else if (fsr3_->fatal && fsr2_->context_valid) {
                rt_.fsr_backend = 0;     // permanently revert UI to FSR2
                dispatch_fsr2(frame.command_buffer);
            }
        } else if (fsr2_->context_valid) {
            dispatch_fsr2(frame.command_buffer);
        }
    }

    // The sights' lenses, into the upscaler's output at its resolution (glass.cpp; nothing when
    // there is no such output: then the FX pass drew them).
    glass_draw_lenses_hr(frame.command_buffer);

    // (DLSS on/off + output (re)creation: ensure_dlss_bindings(), before recording.)

    // ---------- Pass 2.25: TAAU temporal upsample (optional) ----------
    // Reads LR history (just written) + LR motion + LR depth + previous-
    // frame native upscaled. Outputs new native upscaled. Compose then
    // samples taau_->view instead of history_view_ (set by
    // rewrite_compose_image_bindings via the toggle handler).
    if (rt_.taau_enabled && taau_->pipeline != VK_NULL_HANDLE) {

        vkinit::transition_image(frame.command_buffer,
                                  taau_->image[history_write_slot_],
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        auto taau_color = vkinit::color_attachment_info(
            taau_->view[history_write_slot_], nullptr,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingInfo taau_ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            // Output at NATIVE — this is the upscale step.
            .renderArea = { {0, 0}, swapchain_extent_ },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 1, .pColorAttachments = &taau_color,
            .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(frame.command_buffer, &taau_ri);
        VkViewport tvp{};
        tvp.width = static_cast<float>(swapchain_extent_.width);
        tvp.height = static_cast<float>(swapchain_extent_.height);
        tvp.minDepth = 0.0f; tvp.maxDepth = 1.0f;
        vkCmdSetViewport(frame.command_buffer, 0, 1, &tvp);
        VkRect2D tsc{ {0, 0}, swapchain_extent_ };
        vkCmdSetScissor(frame.command_buffer, 0, 1, &tsc);
        vkCmdBindPipeline(frame.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          taau_->pipeline);
        vkCmdBindDescriptorSets(frame.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                taau_->pipeline_layout, 0, 1,
                                &taau_->desc_sets[history_write_slot_], 0, nullptr);
        vkCmdDraw(frame.command_buffer, 3, 1, 0, 0);
        vkCmdEndRendering(frame.command_buffer);

        vkinit::transition_image(frame.command_buffer,
                                  taau_->image[history_write_slot_],
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        taau_->history_valid = true;
    } else {
        // Mode flipped off — invalidate history so toggling back on
        // doesn't reproject stale frames.
        taau_->history_valid = false;
    }

    prof_mark(frame.command_buffer, "fsr_taau");
}

void VulkanEngine::record_compose_and_ui(FrameData& frame, uint32_t img_index) {
    // ---------- Copy denoised history → swapchain ----------
    // ---------- Pass 2.5: Compose history (HDR) into swapchain (LDR) with ACES tonemap ----------

    // Bloom mip chain reads the now-SHADER_READ history image (mip 0 input)
    // and writes mips 0..N down then back up additively. Final state leaves
    // mip 0 in SHADER_READ_ONLY which is what compose's binding 3 expects.
    // Skipped internally if rt_.bloom_enabled is false, but compose still
    // samples the texture — the previous frame's bloom mip 0 stays bound,
    // which is fine because compose multiplies by bloom_params.x and the
    // strength slider is the user-facing toggle.
    { CPU_SCOPE("+cmp-post");       // (bloom, sky, fog, exposure, the post effects: recorded)
    run_bloom_chain(frame.command_buffer);
    prof_mark(frame.command_buffer, "bloom");
    // src stage = COLOR_ATTACHMENT_OUTPUT (NOT the default TOP_OF_PIPE
    // for UNDEFINED) so this layout write chains with the acquire
    // semaphore wait (also COLOR_ATTACHMENT_OUTPUT, see the submit's
    // waits[] below). Without this the presentation engine's read of
    // the swapchain image isn't ordered before this write —
    // sync-validation flagged it as a WRITE_AFTER_READ hazard and it
    // is a real intermittent device-lost risk under load.
    // Auto-exposure: reduce the final HDR image to an adapted log-luminance
    // (compose binding 4) before the compose pass reads it.
    // Physical sky LUTs + aerial perspective for compose (sky_mode 1).
    if (rt_.sky_mode == 1 && !atmo_->dispatched_this_frame) dispatch_atmosphere(frame.command_buffer);
    if (rt_.fog_volumetric && fog_->pipeline) dispatch_fog(frame.command_buffer);
    prof_mark(frame.command_buffer, "sky_clouds");
    post_fx_upload(frame.command_buffer);    // the post-effects parameter block exposure.comp writes into
    dispatch_exposure(frame.command_buffer);
    post_fx_run(frame.command_buffer);       // local tone mapping, depth of field, motion blur, glare (post_fx.cpp)
    }
    vkinit::transition_image_src_stage(
        frame.command_buffer, swapchain_images_[img_index],
        VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);
    {
        auto sw_color = vkinit::color_attachment_info(swapchain_views_[img_index], nullptr,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingInfo ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            .renderArea = { {0, 0}, swapchain_extent_ },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 1, .pColorAttachments = &sw_color,
            .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(frame.command_buffer, &ri);
        VkViewport vp{};
        vp.width = static_cast<float>(swapchain_extent_.width);
        vp.height = static_cast<float>(swapchain_extent_.height);
        vp.minDepth = 0.0f; vp.maxDepth = 1.0f;
        vkCmdSetViewport(frame.command_buffer, 0, 1, &vp);
        VkRect2D sc{ {0,0}, swapchain_extent_ };
        vkCmdSetScissor(frame.command_buffer, 0, 1, &sc);
        vkCmdBindPipeline(frame.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, compose_->pipeline);
        // (post_fx.cpp: its copy of the set that reads the post colour, when an effect wrote it)
        const VkDescriptorSet compose_set = post_fx_compose_set(history_write_slot_);
        vkCmdBindDescriptorSets(frame.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                compose_->pipeline_layout, 0, 1,
                                &compose_set, 0, nullptr);
        ComposePC pc_data{};
        float w = static_cast<float>(swapchain_extent_.width);
        float h = static_cast<float>(swapchain_extent_.height);
        pc_data.viewport = glm::vec4(w, h, 1.0f / w, 1.0f / h);
        {
            // The push-constant block is full (256 B), so the colour-grading
            // controls ride in viewport.xy (unused by the shader): four 6-bit
            // values per float.
            auto q6 = [](float v01) { return std::floor(glm::clamp(v01, 0.0f, 1.0f) * 62.0f + 0.5f); };   // 31 = exact middle
            auto pack4 = [](float a, float b, float c, float d) { return a + 64.0f * (b + 64.0f * (c + 64.0f * d)); };
            pc_data.viewport.x = pack4(q6(rt_.grade_temperature * 0.5f + 0.5f), q6(rt_.grade_saturation * 0.5f),
                                       q6(rt_.grade_vibrance), float(frame_number_ % 64u));
            pc_data.viewport.y = pack4(q6(rt_.grade_split_tone), q6(rt_.film_grain), q6(rt_.vignette_strength), 0.0f);
        }
        pc_data.bloom_params = glm::vec4(rt_.bloom_strength,
                                         rt_.bloom_threshold,
                                         rt_.bloom_radius,
                                         rt_.bloom_enabled ? 1.0f : 0.0f);
        float pitch = glm::radians(rt_.sun_pitch_deg);
        float yaw   = glm::radians(rt_.sun_yaw_deg);
        glm::vec3 sun(std::cos(pitch) * std::sin(yaw),
                      std::sin(pitch),
                      std::cos(pitch) * std::cos(yaw));
        sun = glm::normalize(sun);
        // .w carries sun_shaft_intensity for compose.frag's screen-space
        // crepuscular-ray accumulation. Free slot — the shader treats
        // sun_dir as a normalized direction (xyz) regardless.
        // Sun hidden behind a mountain (as seen from the eye): no screen-space
        // shafts and no lens flare from it.
        // ... or behind a cloud: glare, shafts and flare dim with it.
        // (compose.frag looks at the cloud layer in front of the sun itself)
        float sun_eye_vis_now = 1.0f;
        { CPU_SCOPE("+cmp-sunvis"); sun_eye_vis_now = sun_horizon_visibility(current_frame_view_.eye_pos); }
        const float sun_eye_vis = sun_eye_vis_now;
        // (0 when the shafts were already added before the upscaler)
        pc_data.sun_dir   = glm::vec4(sun, sun_->shafts_prepass_ran ? 0.0f : rt_.sun_shaft_intensity * sun_eye_vis);
        // .a scaled by sun_glare_strength so the user can dial down
        // every sun-derived compose-pass effect together: procedural
        // disc + halo, lens flare, AND sun shafts (compose.frag reads
        // pc.sun_color.a for the shaft tint too). Scene direct
        // lighting comes from scene.sun_color in the UBO and is
        // unaffected — the slider only changes the "look-at-the-sun"
        // brightness, not how much the sun illuminates the world.
        pc_data.sun_color = glm::vec4(rt_.sun_color,
                                      rt_.sun_intensity * rt_.sun_glare_strength);
        // Sky colour deferred wrote into clear sky pixels (w = 1 when the
        // deferred pass ran); compose subtracts it before adding the sky.
        // .w: 1 = deferred active, + the twinkle clock (64 s cycle) in the fraction (x 0.49)
        pc_data.sky_color = glm::vec4(last_sky_rgb_, (deferred_lighting_active_ ? 1.0f : 0.0f) +
                                          0.49f * glm::fract(anim_time_ / 64.0f));
        pc_data.flare_params = glm::vec4(rt_.lens_flare_strength * sun_eye_vis,
                                          rt_.lens_flare_threshold,
                                          rt_.lens_flare_dispersal,
                                          rt_.lens_flare_halo_width);
        pc_data.flare_params2 = glm::vec4(static_cast<float>(rt_.lens_flare_ghosts),
                                           rt_.lens_flare_aberration,
                                           rt_.lens_flare_enabled ? 1.0f : 0.0f,
                                           // .w: 1 = sky is HDR, + star strength in the fraction (x 0.45)
                                           (skybox_.hdr ? 1.0f : 0.0f) +
                                           glm::clamp(rt_.star_brightness * glm::mix(1.0f, 0.6f, env_->moon) * 0.45f, 0.0f, 0.99f));
        // Project the sun direction (treated as a directional light at infinity
        // — w = 0 in homogeneous coords) to NDC to find its screen-space UV.
        // The lens-flare shader uses this to gate ghost contributions to the
        // sun only — emissive lanterns and other bright pixels are rejected
        // by angular distance regardless of their HDR luminance. sun_screen.z
        // = 1 when sun is in front of camera (clip.w > 0), else 0.
        {
            glm::vec4 sun_clip = last_view_proj_ * glm::vec4(sun, 0.0f);
            if (sun_clip.w > 0.0f) {
                glm::vec2 sun_ndc(sun_clip.x / sun_clip.w, sun_clip.y / sun_clip.w);
                glm::vec2 sun_uv = sun_ndc * 0.5f + 0.5f;
                pc_data.sun_screen = glm::vec4(sun_uv.x, sun_uv.y, 1.0f,
                                                rt_.image_gamma);
            } else {
                pc_data.sun_screen = glm::vec4(0.0f, 0.0f, 0.0f,
                                                rt_.image_gamma);
            }
        }
        // Post-TAA unsharp strength. 0.55 is a reasonable default that
        // recovers most of the detail taa.frag's à-trous spatial filter
        // blurs away (default taa_spatial_strength can be 0.4–0.5). User
        // can override via `compose_sharpen_strength` in vibe_settings.cfg.
        // sharpen_params.y carries auto_exposure_strength so compose.frag
        // can scale pre-tonemap HDR by (target / scene_avg). 0 = off.
        pc_data.sharpen_params = glm::vec4(rt_.compose_sharpen_strength,
                                            rt_.auto_exposure_strength,
                                            rt_.image_contrast,
                                            rt_.image_brightness);
        // Brush ring: enabled whenever the user is in edit mode AND the
        // crosshair raycast hit the terrain this frame.
        if (terrain_edit_mode_ && terrain_brush_has_hit_) {
            pc_data.brush_indicator = glm::vec4(terrain_brush_world_pos_.x,
                                                 terrain_brush_world_pos_.z,
                                                 terrain_brush_radius_,
                                                 1.0f);
        } else {
            pc_data.brush_indicator = glm::vec4(0.0f);
            // Underwater view: the slot carries the eye depth below the
            // surface, the animation clock and the turbidity (w = -1).
            const glm::vec3 ueye = current_frame_view_.eye_pos;
            const float usurf = water_surface_live(ueye.x, ueye.z);      // (the sea's swell: water_fx.cpp; the solver's wave as drawn)
            static const bool no_motes = std::getenv("VIBE_NO_SEA_LIFE") != nullptr;      // (w -2: no suspended sediment - compose.frag)
            if (rt_.water_enabled && ueye.y < usurf && water_at(ueye.x, ueye.z))
                pc_data.brush_indicator = glm::vec4(usurf - ueye.y, anim_time_,
                                                     rt_.underwater_turbidity, no_motes ? -2.0f : -1.0f);
        }
        // (see the sky fill above. The full matrix only where compose needs world POSITIONS: the
        // terrain brush ring and the underwater view - both flagged in brush_indicator.w.)
        // The directions are those of the OUTPUT picture: without the sub-pixel jitter of this
        // frame's projection. Compose runs after the temporal resolve / upscaler, whose result
        // stands still; with the jittered matrix everything compose places by direction moved
        // with the jitter - the stars (one output pixel wide) hopped up to a render pixel from
        // frame to frame, two screen pixels at 50 % render scale. (The sky fill above keeps the
        // jitter: it draws into the jittered picture the upscaler resolves.)
        // VIBE_TEST_SKY_JITTER=1 puts the jitter back (to compare).
        static const bool kSkyJitter = std::getenv("VIBE_TEST_SKY_JITTER") && std::atoi(std::getenv("VIBE_TEST_SKY_JITTER")) != 0;
        glm::dmat4 out_proj(current_frame_view_.proj);
        if (!kSkyJitter) {
            out_proj[2][0] -= double(current_frame_view_.jitter.x);
            out_proj[2][1] -= double(current_frame_view_.jitter.y);
        }
        pc_data.inv_view_proj = (std::abs(pc_data.brush_indicator.w) > 0.5f && current_frame_view_.eye_pos.y <= 2000.0f)
            ? last_inv_view_proj_
            : glm::mat4(glm::inverse(out_proj * glm::dmat4(glm::dmat3(current_frame_view_.view))));
        // tone.x: tonemap mode, +8 = colour is DLSS output whose alpha
        // carries exact sky coverage (deferred writes geometry alpha 0).
        pc_data.tone = glm::vec4(float(rt_.tonemap_mode) +
                                     ((compose_->uses_dlss && deferred_lighting_active_) ? 8.0f : 0.0f) +
                                     // +16 = FSR 3 output with the sky already in it (no coverage in its alpha)
                                     (((compose_->uses_fsr3 || compose_->uses_fsr2) && sky_filled_this_frame_ && !compose_->uses_dlss) ? 16.0f : 0.0f),      // (FSR 2 too)
                                 (rt_.fog_volumetric && fog_->pipeline) ? std::max(20.0f, rt_.fog_max_dist) : 0.0f,
                                 hdr_active_ ? std::max(80.0f, rt_.hdr_paper_nits) : 0.0f,
                                 std::max(rt_.hdr_peak_nits, rt_.hdr_paper_nits));
        // .x: 1 = physical sky, + 0.4 x cloud cover (stars thin out under cloud)
        pc_data.atmo = glm::vec4(((rt_.sky_mode == 1 && atmo_->pipeline) ? 1.0f : 0.0f) +
                                     0.4f * (rt_.clouds_enabled ? glm::clamp(rt_.cloud_coverage, 0.0f, 1.0f) : 0.0f),
                                 std::max(0.0f, rt_.atmosphere_intensity),
                                 6360.0f + std::max(current_frame_view_.eye_pos.y, 1.0f) * 0.001f,
                                 std::max(0.5f, rt_.aerial_max_km));
        vkCmdPushConstants(frame.command_buffer, compose_->pipeline_layout,
                           VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(pc_data), &pc_data);
        vkCmdDraw(frame.command_buffer, 3, 1, 0, 0);
        vkCmdEndRendering(frame.command_buffer);
    }

    // ---------- Session 5: snapshot hudless backbuffer for FG ----------
    // Captures the post-compose, pre-ImGui swapchain to a private image
    // the SDK uses for HUD extraction. No-op when FSR3 SwapChain proxy
    // isn't active.
    prof_mark(frame.command_buffer, "compose");
    capture_hudless_snapshot(frame.command_buffer, img_index);
    dlssg_capture_hudless(frame.command_buffer, img_index);

    // ---------- Pass 3: ImGui directly on swapchain (still in COLOR_ATTACHMENT) ----------

    if (imgui_initialized_) {
        auto sw_color = vkinit::color_attachment_info(swapchain_views_[img_index], nullptr,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingInfo ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            .renderArea = { {0, 0}, swapchain_extent_ },
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 1, .pColorAttachments = &sw_color,
            .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(frame.command_buffer, &ri);
        ImDrawData* dd = ImGui::GetDrawData();
        if (dd && hdr_active_) {
            // HDR10 swapchain: ImGui vertex colours are sRGB code values;
            // re-encode them as PQ at paper-white so the UI keeps its SDR
            // brightness instead of being read as up-to-10000-nit PQ.
            static uint8_t lut[256];
            static float lut_paper = -1.0f;
            const float paper = std::max(80.0f, rt_.hdr_paper_nits);
            if (lut_paper != paper) {
                lut_paper = paper;
                for (int i = 0; i < 256; ++i) {
                    float c = i / 255.0f;
                    float lin = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
                    float lp = std::pow(lin * paper / 10000.0f, 0.1593017578125f);
                    float pq = std::pow((0.8359375f + 18.8515625f * lp) / (1.0f + 18.6875f * lp), 78.84375f);
                    lut[i] = static_cast<uint8_t>(std::clamp(pq * 255.0f + 0.5f, 0.0f, 255.0f));
                }
            }
            for (int l = 0; l < dd->CmdListsCount; ++l) {
                for (ImDrawVert& v : dd->CmdLists[l]->VtxBuffer) {
                    ImU32 c = v.col;
                    v.col = (c & 0xFF000000u) |
                            (ImU32(lut[(c >> 16) & 0xFF]) << 16) |
                            (ImU32(lut[(c >> 8) & 0xFF]) << 8) |
                             ImU32(lut[c & 0xFF]);
                }
            }
        }
        // (+cmp-imgui: 8 ms in ONE frame means the UI library's font atlas grew - a text size or a glyph drawn for the
        //  first time is rasterised and uploaded by its Vulkan backend, which then waits for the queue: its own FIXME)
        if (dd && !hide_ui_this_frame_) { CPU_SCOPE("+cmp-imgui"); ImGui_ImplVulkan_RenderDrawData(dd, frame.command_buffer); }
        vkCmdEndRendering(frame.command_buffer);
    }

    prof_mark(frame.command_buffer, "imgui");
}


// Per-pass UBOs (TAA, TAAU, SVGF, voxel camera): their inputs are all known
// at frame start, so they are staged here, before flush_frame_uploads().
void VulkanEngine::write_pass_ubos() {
    // Update TAA UBO. inv_vp/prev_vp dropped after svgf-tao-rewrite —
    // the motion-vec image (binding 4) provides the reprojection now,
    // so TAA only needs viewport metrics + the history-blend params.
    {
        struct TaaUBO {
            glm::vec4 viewport;
            glm::vec4 params;
            glm::mat4 inv_vp;    // current frame
            glm::mat4 prev_vp;   // previous frame (sky reprojection)
            glm::vec4 eye;
        } u{};
        u.inv_vp  = current_frame_view_.inv_vp;
        u.prev_vp = prev_view_proj_valid_ ? prev_view_proj_ : current_frame_view_.vp;
        { static const bool no_wtaa = std::getenv("VIBE_NO_WATER_TAA") != nullptr;
        static const bool nan_show = std::getenv("VIBE_NAN_SHOW") != nullptr;      // (+2: VIBE_NAN_SHOW, bloom.cpp)
          u.eye   = glm::vec4(current_frame_view_.eye_pos, (no_wtaa ? 0.0f : 1.0f) + (nan_show ? 2.0f : 0.0f)); }      // (w: water keeps less history, taa.frag)
        // TAA reads + writes at render_extent_, so the viewport vec it uses
        // for `gl_FragCoord → uv` conversion must reflect that.
        float w = static_cast<float>(render_extent_.width);
        float h = static_cast<float>(render_extent_.height);
        u.viewport = glm::vec4(w, h, 1.0f / w, 1.0f / h);
        // When SVGF is on, its 3-pass a-trous already filtered the
        // scene_color we're about to TAA-blend; running TAA's own
        // single-pass a-trous on top of that is just double-blurring.
        // Zero out the spatial strength so TAA degrades to temporal-
        // only (history blend + variance clip). When SVGF is off,
        // taa_spatial_strength keeps its slider value -- the existing
        // single-pass a-trous covers the spatial reconstruction.
        const float spatial = rt_.svgf_enabled ? 0.0f
                                               : rt_.taa_spatial_strength;
        u.params = glm::vec4(rt_.taa_history_blend,
                             0.05f,
                             prev_view_proj_valid_ ? 1.0f : 0.0f,
                             spatial);
        VmaAllocationInfo ai{};
        vmaGetAllocationInfo(allocator_, taa_->ubo_alloc, &ai);
        upload(taa_->ubo_buffer, 0, &u, sizeof(u), ai.pMappedData);
    }
    if (rt_.taau_enabled && taau_->pipeline != VK_NULL_HANDLE) {
        // Update UBO each frame — LR + native viewport sizes, params.
        struct TaauUBO { glm::vec4 lr_vp; glm::vec4 full_vp; glm::vec4 params; };
        TaauUBO u{};
        u.lr_vp = glm::vec4(static_cast<float>(render_extent_.width),
                            static_cast<float>(render_extent_.height),
                            1.0f / render_extent_.width,
                            1.0f / render_extent_.height);
        u.full_vp = glm::vec4(static_cast<float>(swapchain_extent_.width),
                              static_cast<float>(swapchain_extent_.height),
                              1.0f / swapchain_extent_.width,
                              1.0f / swapchain_extent_.height);
        u.params = glm::vec4(rt_.taa_history_blend,
                             taau_->history_valid ? 1.0f : 0.0f,
                             std::getenv("VIBE_NO_WATER_TAA") ? 0.0f : 1.0f, 0.0f);      // (z: water keeps less history, taau.frag)
        VmaAllocationInfo ai{};
        vmaGetAllocationInfo(allocator_, taau_->ubo_alloc, &ai);
        upload(taau_->ubo_buffer, 0, &u, sizeof(u), ai.pMappedData);
    }
    write_svgf_ubos();
    update_voxel_camera_ubo();
}
} // namespace vibe
