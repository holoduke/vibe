// The parts of one turn of the main loop (VulkanEngine::run, vk_engine.cpp) that deal with
// the game rather than with drawing a frame: what the keys do, firing and the
// terrain brush, the simulation steps, and the per-frame upkeep. run() calls them in this
// order, then builds the UI and renders. They were one 900-line stretch of run().
// The input that does not come from the player (autodemo, VIBE_TEST_* hooks): game_loop_test.cpp.

#include "engine/vk_engine.h"
#include <ctime>
#include <filesystem>
#include <system_error>
#include "engine/vk_engine/internal.h"
#include "engine/road_walk.h"
#include "engine/platform_carry.h"
#include "engine/vk_engine/state/jeep.h"
#include "anim/character_animator.h"
#include "engine/vk_engine/state/taau.h"
#include "engine/vk_engine/state/voxel.h"
#include "engine/vk_engine/state/sun_shadow.h"
#include "engine/frame_pacer.h"
#include "engine/voxel/voxel_world.h"
#include "game/tri_collision.h"
#include "game/step_ease.h"
#include "game/weapon_select.h"
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/step_synth.h"
#include "engine/frustum.h"
#include "engine/gltf_loader.h"
#include "engine/cpu_prof.h"
#include "engine/log.h"
#include "engine/texture.h"
#include "engine/window.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"
#include <cstdlib>
#include <VkBootstrap.h>
#include "engine/highway.h"
#include "engine/water_course.h"
#include "engine/region_tile.h"
#include "engine/vk_engine/river_stream.h"
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>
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
#ifndef VIBE_SHADER_DIR
#define VIBE_SHADER_DIR "shaders"
#endif

namespace vibe {

// What the keys and buttons do, once per frame: the menu, edit mode and its brushes, weapon
// choice, reload, aim, fly mode, back to the start - and the view (mouse and look stick).
void VulkanEngine::loop_handle_keys(InputFrame& in, float frame_dt) {
    bool menu_edge = in.menu_key && !prev_menu_key_;
    prev_menu_key_ = in.menu_key;
    // E toggles terrain edit mode (task #201). Edge-detected so a held
    // key doesn't oscillate. Only fires while playing — pressing E in
    // the menu shouldn't drop into edit-mode behind the menu.
    bool edit_edge = in.edit_key && !prev_edit_key_;
    prev_edit_key_ = in.edit_key;
    // (at the control house's launch button E presses the button instead)
    // (the editor is a developer's since 2026-12-07: E only uses things unless editor_allowed - settings_types.h)
    const bool may_edit = editor_allowed(game_);
    if (!may_edit && terrain_edit_mode_) terrain_edit_mode_ = false;
    if (edit_edge && state_ == State::Playing && !(!terrain_edit_mode_ && (sleep_use() || pilot_use() || talk_use() || seat_use() || spot_use() || jeep_use() || rocket_press_button() || stdet_use() || wdoor_use())) && may_edit) {
        terrain_edit_mode_ = !terrain_edit_mode_;
        log::infof("[terrain] edit mode %s (E)",
                   terrain_edit_mode_ ? "ON" : "OFF");
    }
    if (in.cam_key && !prev_cam_key_ && state_ == State::Playing) rocket_toggle_camera();      // C: ride along with the rocket
    prev_cam_key_ = in.cam_key;
    // Digit 9 -> toggle terrain wireframe. Same edge-detect pattern
    // as the E key above. Only fires while playing so a 9 in the
    // pause menu / chat input wouldn't flip it.
    // (fly mode stays as it was through the pause menu)
    // Weapon select: 1 = laser gun, 2 = airstrike tablet, 3 = rifle.
    // 0 = empty hands, the mouse wheel and the controller's D-pad right go round the ring (game/weapon_select.h).
    {
        static game::PadTapHold pad_next;            // (the controller's tap / hold; one player per machine)
        static bool prev_away = false, prev_next = false, prev_prev = false;
        const int pad = pad_next.step(in.weapon_next && in.using_pad, frame_dt);
        if (state_ == State::Playing && !terrain_edit_mode_ && !sleep_busy() && !seat_busy()) {      // (edit mode: the number keys pick what to draw; in a bed or on a seat: empty hands)
            game::WeaponChoice c{ weapon_, holstered_ };
            const game::WeaponChoice was = c;
            if (in.weapon1 && !prev_weapon_key_[0]) c = game::weapon_pick(c, 0);
            if (in.weapon2 && !prev_weapon_key_[1]) c = game::weapon_pick(c, 1);
            if (in.weapon3 && !prev_weapon_key_[2]) c = game::weapon_pick(c, 2);
            if (in.holster && !prev_away) c = game::weapon_toggle_away(c);
            if (in.wheel != 0 && window_->cursor_captured()) c = game::weapon_cycle(c, -in.wheel);      // (down: the next)
            if (pad == 1 || (in.weapon_next && !in.using_pad && !prev_next)) c = game::weapon_cycle(c, 1);
            if (pad == 2) c = game::weapon_toggle_away(c);
            if (in.weapon_prev && !prev_prev) c = game::weapon_cycle(c, -1);
            const bool picked = (in.weapon1 && !prev_weapon_key_[0]) || (in.weapon2 && !prev_weapon_key_[1]) || (in.weapon3 && !prev_weapon_key_[2]);
            if (!(c == was) || picked || (in.holster && !prev_away)) {
                flashlight_on_ = false;                 // (a weapon or empty hands: the torch goes away as well)
                if (!(c == was)) log::infof("[weapon] %s", c.away ? "empty hands" : c.weapon == 0 ? "laser" : c.weapon == 1 ? "tablet" : "rifle");
            }
            weapon_ = c.weapon; holstered_ = c.away;
        }
        prev_away = in.holster; prev_next = in.weapon_next; prev_prev = in.weapon_prev;
    }
    if (static const char* tw = std::getenv("VIBE_TEST_WEAPON"); tw) { weapon_ = std::clamp(std::atoi(tw), 0, 3); holstered_ = weapon_ == 3; if (holstered_) weapon_ = 0; }   // (tests: which weapon is in the hand; 3 = empty hands)
    prev_weapon_key_[0] = in.weapon1; prev_weapon_key_[1] = in.weapon2; prev_weapon_key_[2] = in.weapon3;
    // R: reload. Cosmetic (no ammunition is counted): it is shown and replicated, and firing ends it.
    if (state_ == State::Playing && !terrain_edit_mode_ && in.brush_mode_next && !prev_reload_key_ && gun_in_hand() &&
        body_reload_left_ <= 0.0f && body_animator_) {
        ++body_reload_seq_;
        body_reload_left_ = body_animator_->weapon.reload_time;
    }
    prev_reload_key_ = in.brush_mode_next;
    // Right mouse: aim. (Test hook: VIBE_TEST_AIM=1 holds it.)
    static const bool kTestAim = std::getenv("VIBE_TEST_AIM") != nullptr;
    body_aim_ = state_ == State::Playing && !terrain_edit_mode_ && gun_in_hand() && (in.alt_fire_held || kTestAim);
    if (state_ != State::Playing) last_pin_ = game::PlayerInput{};
    tps_keys(in);                      // T: third person; middle mouse: the other shoulder (tps.cpp)
    if (in.fly_key && !prev_fly_key_ && state_ == State::Playing) {
        fly_mode_ = !fly_mode_;
        player_.velocity = glm::vec3(0.0f);
        if (!fly_mode_) {
            // Landing: if the player ended up inside a wall / post / rock,
            // lift them clear (straight up, in 0.5 m steps) before normal
            // collision takes over again.
            rebuild_tick_aabbs();
            for (int k = 0; k < 80; ++k) {
                const auto box = player_.shape();
                bool inside = false;
                for (const auto& a : tick_aabbs_)
                    if (collision::aabb_overlap(collision::aabb_translate(box, player_.position), a)) { inside = true; break; }
                if (!inside) break;
                player_.position.y += 0.5f;
            }
        }
        log::infof("[player] fly mode %s", fly_mode_ ? "on" : "off");
    }
    prev_fly_key_ = in.fly_key;
    // H: home. Wherever the flight went (orbit included), back on the ground by the chapel,
    // facing the castle, on foot.
    if (in.home_key && !prev_home_key_ && state_ == State::Playing) {
        fly_mode_ = false;
        globe_go_home();
        player_.position = glm::vec3(30.741f, 27.9f, 118.9f);
        player_.velocity = glm::vec3(0.0f);
        player_.yaw = 0.6f;
        player_.pitch = 0.0f;
        prev_player_position_ = player_.position;
        log::info("[home] back to the home spot (H)");
    }
    prev_home_key_ = in.home_key;
    bool wire_edge = in.wireframe_key && !prev_wireframe_key_;
    prev_wireframe_key_ = in.wireframe_key;
    if (wire_edge && state_ == State::Playing) {
        rt_.terrain_wireframe = !rt_.terrain_wireframe;
        log::infof("[terrain] wireframe %s (9)",
                   rt_.terrain_wireframe ? "ON" : "OFF");
    }
    // Hold [ / ] in edit mode to shrink/grow the brush radius
    // (mirrors the common sculpt UX in Blender, Houdini, etc.).
    // 4 m/s rate covers the practical 0.5-50 m clamp in ~12 s; the
    // existing slider in the tools panel still works.
    if (terrain_edit_mode_ && state_ == State::Playing) {
        const float kBrushRate = 4.0f;
        if (in.brush_larger)  terrain_brush_radius_ += kBrushRate * frame_dt;
        if (in.brush_smaller) terrain_brush_radius_ -= kBrushRate * frame_dt;
        terrain_brush_radius_ = std::clamp(terrain_brush_radius_, 0.5f, 50.0f);
    }
    // Q / R cycle brush mode (edge-detected so a held key doesn't spin
    // through every mode each frame). Wraps around the 8-entry enum.
    bool bm_prev_edge = in.brush_mode_prev && !prev_brush_mode_prev_;
    bool bm_next_edge = in.brush_mode_next && !prev_brush_mode_next_;
    prev_brush_mode_prev_ = in.brush_mode_prev;
    prev_brush_mode_next_ = in.brush_mode_next;
    if (terrain_edit_mode_ && state_ == State::Playing &&
        (bm_prev_edge || bm_next_edge)) {
        constexpr int kModeCount = 9;   // matches TerrainBrushMode enum
        int m = static_cast<int>(terrain_brush_mode_);
        // The raymarched terrain cannot be sculpted: skip the height tools there.
        for (int tries = 0; tries < kModeCount; ++tries) {
            m = (m + (bm_next_edge ? 1 : kModeCount - 1)) % kModeCount;
            if (!rt_.terrain_raymarch_enabled || m == 4 || m == 5 || m == 8) break;
        }
        terrain_brush_mode_ = static_cast<TerrainBrushMode>(m);
        static const char* kModeNames[kModeCount] = {
            "Raise", "Lower", "Smooth", "Flatten",
            "GrassAdd", "GrassRemove", "Erode", "ErodeSmooth", "Zones"
        };
        log::infof("[terrain] brush mode -> %s (%s)",
                   kModeNames[m], bm_next_edge ? "R" : "Q");
    }
    // The full map (ui/ui_map.cpp): M opens and closes it; open, it takes Esc too (menu_edge is spent there).
    map_keys(in, menu_edge, frame_dt);
    // The pause menu (ui_pause.cpp): Esc / Start opens it; open, its keys are its own (game/menu_nav.h).
    menu_keys(in, menu_edge, frame_dt);

    // Mouse-look at render rate (low latency). Only when window has focus
    // AND cursor is captured AND we're in Playing state.
    if (state_ == State::Playing && window_->cursor_captured() &&
        window_->has_focus()) {
        float dx = static_cast<float>(in.mouse_dx);
        float dy = static_cast<float>(in.mouse_dy);
        player_.yaw   += dx * game::Player::kMouseSensitivity * rt_.mouse_sens;
        player_.pitch -= dy * game::Player::kMouseSensitivity * rt_.mouse_sens;
        // kHalfPi from engine/vk_engine/internal.h.
        constexpr float kPitchCap = kHalfPi - 0.01f;
        if (player_.pitch >  kPitchCap) player_.pitch =  kPitchCap;
        if (player_.pitch < -kPitchCap) player_.pitch = -kPitchCap;
    }
    // The controller's look stick: an angular speed, so by time (the mouse is a distance).
    if (state_ == State::Playing && window_->has_focus() && (in.look_x != 0.0f || in.look_y != 0.0f)) {
        // (aim assist: slower while the reticle is on or near an enemy - player/aim_assist.cpp)
        const float sp = glm::radians(input_.pad_look_speed) * frame_dt * aim_assist_look_scale();
        player_.yaw   += in.look_x * sp;
        player_.pitch -= in.look_y * sp * input_.pad_look_ratio_y * (input_.pad_invert_y ? -1.0f : 1.0f);
        constexpr float kPitchCap = kHalfPi - 0.01f;
        player_.pitch = glm::clamp(player_.pitch, -kPitchCap, kPitchCap);
    }
    aim_assist_tick(in, frame_dt);     // (the controller's aim assist: the snap when the sights go up, the pull, the next frame's friction)
}

// Firing: the weapon's timers, the network's turn, then either the terrain editor's brush
// (edit mode) or the rifle / the airstrike marker.
void VulkanEngine::loop_weapons_and_edit(InputFrame& in, float frame_dt) {
    // Auto-fire: hold LMB, fires at game_.fire_rate_rps. The cooldown
    // accumulates frame_dt so the rate is independent of frame rate.
    // fire_rate_rps == 0 falls back to one-shot-per-click.
    if (fire_cooldown_ > 0.0f) fire_cooldown_ -= frame_dt;
    if (muzzle_flash_timer_ > 0.0f) muzzle_flash_timer_ -= frame_dt;
    if (recoil_timer_       > 0.0f) recoil_timer_       -= frame_dt;
    spread_tick(frame_dt);             // the weapon's spread: the cone of the next shot, the crosshair's opening
    mp_update(frame_dt);              // LAN multiplayer: network, other players' shots, hits
    if (state_ == State::Playing && (window_->cursor_captured() ||
                                       std::getenv("VIBE_TEST_FIRE") || std::getenv("VIBE_TEST_NPC_SHOOT") || std::getenv("VIBE_TEST_PLAY"))) {
        // Raymarch terrain reads FBM directly in the shader — sculpting
        // the heightmap has no visual effect and only triggers wasted
        // chunk rebuilds / BLAS rebuilds / texture uploads.
        if (terrain_edit_mode_) {
            // ---- Phase 4 sculpt path ----
            // Raycast from the eye along the camera forward against
            // the heightfield (Jolt's static body) — works because
            // the heightfield is in NON_MOVING and add_static_heightfield
            // uses the standard collision layer.
            glm::vec3 origin = player_.eye_position();
            glm::vec3 dir    = player_.forward();
            if (physics_) {
                auto rh = physics_->raycast(origin, dir, 400.0f);
                if (rh.hit) {
                    terrain_brush_world_pos_ = rh.position;
                    terrain_brush_has_hit_ = true;
                } else {
                    terrain_brush_has_hit_ = false;
                }
            }
            // (region tiles are sculpted anywhere on the planet: the brush is aimed at the CPU's ground)
            if (regions_edit_on()) regions_brush_aim();
            // Height tools only work on the mesh terrain; grass and zone
            // painting work on both renderers.
            const bool zone_tool = terrain_brush_mode_ == TerrainBrushMode::ZonePaint;
            const bool tool_ok = zone_tool || brush_mode_is_grass(terrain_brush_mode_) ||
                                 !rt_.terrain_raymarch_enabled || regions_edit_on();
            bool sculpt_active = (in.fire_held || in.alt_fire_held) &&
                                  terrain_brush_has_hit_ && tool_ok;
            if (sculpt_active) {
                // Right-click swaps mode to its inverse for the
                // duration of the stroke: Raise↔Lower for the
                // height brush, GrassAdd↔GrassRemove for the grass
                // brush. Smooth / Flatten stay as-is. Restored
                // after the call so the UI shows the user's
                // selected mode on the next frame.
                TerrainBrushMode prev_mode = terrain_brush_mode_;
                if (in.alt_fire_held && !in.fire_held) {
                    if (terrain_brush_mode_ == TerrainBrushMode::Raise) {
                        terrain_brush_mode_ = TerrainBrushMode::Lower;
                    } else if (terrain_brush_mode_ == TerrainBrushMode::GrassAdd) {
                        terrain_brush_mode_ = TerrainBrushMode::GrassRemove;
                    } else if (terrain_brush_mode_ == TerrainBrushMode::Erode) {
                        terrain_brush_mode_ = TerrainBrushMode::ErodeSmooth;
                    }
                }
                if (zone_tool)      // right button erases (back to automatic)
                    paint_veg(in.alt_fire_held && !in.fire_held);
                else if (!regions_brush(frame_dt))          // (a region tile's, when those are being edited: regions.cpp)
                    apply_terrain_brush(frame_dt);
                terrain_brush_mode_ = prev_mode;
                // CLOD raster reads the heightmap texture, so the
                // stroke shows up via the terrain_height_dirty_
                // re-upload — no per-chunk mesh rebuild needed.
                if (!terrain_stroke_active_) terrain_stroke_active_ = true;
            } else if (terrain_stroke_active_ && !in.fire_held && !in.alt_fire_held) {
                // Mouse-up: heavy refresh (BLAS + Jolt) deferred until
                // here so the stroke itself stays cheap. Grass-only
                // strokes have no dirty bits to consume — the
                // mask reupload already happened the frame the
                // stroke modified the CPU mirror.
                if (regions_edit_on() && !zone_tool) {
                    regions_stroke_end();
                } else if (zone_tool) {
                    if (veg_auto_replant_) request_paint_apply(false);
                } else if (!brush_mode_is_grass(terrain_brush_mode_)) {
                    refresh_terrain_blas();
                    refresh_terrain_collision();
                    // Re-bake the curvature/sky-vis aux for the new
                    // surface (cheap ~100 ms, only at stroke end).
                    vkDeviceWaitIdle(device_);
                    destroy_terrain_aux_texture();
                    init_terrain_aux_texture();
                }
                terrain_stroke_active_ = false;
            }
        } else if (flashlight_on_) {
            // Left click: next brightness (4 levels, wrapping to the lowest).
            if (in.fire) {
                flash_level_ = (flash_level_ + 1) % 4;
                if (audio_) audio_->play_local(ClipID::Jump, 0.22f, 0.02f, 1.7f + 0.15f * float(flash_level_));
            }
            airstrike_click_ = false;
        } else if (!game_.weapons_enabled) {
            airstrike_click_ = false;            // game setting: player weapons off
        } else if (holstered_ || sleep_busy() || seat_busy()) {
            airstrike_click_ = false;            // empty hands, or lying in a bed: nothing to fire (game/weapon_select.h)
            fire_cooldown_ = 0.0f;
        } else if (weapon_ == 1) {
            // Airstrike tablet: a click marks the ground under the crosshair.
            airstrike_click_ = in.fire;
            fire_cooldown_ = 0.0f;
        } else {
            // The laser fires at the game's rate (0: one bolt per click); the rifle is automatic.
            const bool rifle = weapon_ == 2;
            float rps = rifle ? kRifleRps : std::max(0.0f, game_.fire_rate_rps);
            if (rps <= 0.0f) {
                if (in.fire) {
                    glm::vec3 o; const glm::vec3 d = shot_aim(o);      // (third person: toward what the crosshair is on - tps.cpp)
                    fire_projectile(o, spread_shot_dir(aim_assist_bend(o, d, rifle), rifle), rifle);
                }
            } else if (in.fire_held) {
                float interval = 1.0f / rps;
                // (no debt beyond one shot: at a frame rate below the fire rate the cooldown ran far below
                //  zero, and once the frame rate came back the gun fired every frame until it was paid)
                fire_cooldown_ = std::max(fire_cooldown_, -interval);
                if (fire_cooldown_ <= 0.0f) {
                    // (the direction: inside the cone of the weapon's spread, game/aim_spread.h)
                    glm::vec3 o; const glm::vec3 d = shot_aim(o);      // (third person: toward what the crosshair is on - tps.cpp)
                    fire_projectile(o, spread_shot_dir(aim_assist_bend(o, d, rifle), rifle), rifle);
                    fire_cooldown_ += interval;
                }
            } else {
                fire_cooldown_ = 0.0f;  // reset between bursts
            }
        }
    }

    tick_airstrike(state_ == State::Playing ? frame_dt : 0.0f, airstrike_click_ && state_ == State::Playing);
    airstrike_click_ = false;
}

// The player and the physics world, in fixed steps of 1 / 120 s: movement (walking, swimming,
// flying), collisions, the rigid bodies - and once a second the statistics line of the log.
void VulkanEngine::loop_simulate(InputFrame& in, float frame_dt) {
    constexpr float kFixedDt = 1.0f / 120.0f;  // 120 Hz physics
    constexpr int   kMaxTicksPerFrame = 6;
    // Fixed-timestep physics: accumulate frame dt, drain in fixed ticks.
    last_physics_ticks_ = 0;
    if (state_ == State::Playing) {
        physics_accumulator_ += frame_dt;
        if (physics_accumulator_ > kFixedDt * (kMaxTicksPerFrame + 1)) {
            sim_debt_s_ += physics_accumulator_ - kFixedDt * kMaxTicksPerFrame;      // (time that will not be simulated)
            physics_accumulator_ = kFixedDt * kMaxTicksPerFrame;  // anti-spiral
        }
        while (physics_accumulator_ >= kFixedDt &&
               last_physics_ticks_ < kMaxTicksPerFrame) {
            prev_player_position_ = player_.position;
            player_.step_smooth_prev = player_.step_smooth_offset;      // (drawn between the ticks as the position is: compute_frame_view)
            game::PlayerInput pin{};
            pin.fwd = in.fwd; pin.back = in.back;
            pin.left = in.left; pin.right = in.right;
            pin.ax = in.move_x; pin.ay = in.move_y;     // (the stick: how far, not only which way)
            pin.jump = in.jump;
            pin.sprint = in.sprint;
            pin.crawl = in.crawl;
            pin.aiming = body_aim_;
            pin.gravity = game_.gravity;
            if (sleep_busy() || seat_busy()) { pin.fwd = pin.back = pin.left = pin.right = pin.jump = pin.sprint = pin.crawl = false; pin.ax = pin.ay = 0.0f; }      // (in a bed: player/sleep.cpp; on a seat: player/seat.cpp)
            last_pin_ = pin;                 // (what the player wants: the animation's prediction reads it)
            // Water: how much of the 1.8 m body is under the surface.
            // Swimming starts once the water reaches the chest (the
            // feet no longer carry the body) and ends when it drops
            // back to the waist; in between the player wades.
            {
                const float wl = water_surface_live(player_.position.x, player_.position.z);     // (the sea's swell lifts and drops it, and the solver's wave - a car's wake - as drawn)
                const float feet0 = player_.position.y - 0.9f;
                // Winter: the lake is frozen - no wading or swimming, the ice carries (below).
                // (the stream runs on through the winter: the water shader draws no ice on it)
                const bool frozen = season_w_[3] > 0.6f && !(wc::stream_surface(glm::vec2(player_.position.x, player_.position.z), rt_.water_level) > rt_.water_level + 0.005f);
                const bool open_w = !frozen && !fly_mode_ && water_at(player_.position.x, player_.position.z);
                const float sub = open_w ? glm::clamp((wl - feet0) / 1.8f, 0.0f, 1.0f) : 0.0f;
                const bool was_swim = player_swimming_;
                player_swimming_ = open_w && sub > (was_swim ? 0.52f : 0.64f);
                pin.swim = player_swimming_;
                pin.water_y = wl;
                pin.wade = player_swimming_ ? 0.0f : glm::smoothstep(0.08f, 0.6f, sub);
                // Entering the water: a splash sized by how hard we hit it.
                const float prev_feet = prev_player_position_.y - 0.9f;
                (void)prev_feet;
                if (open_w && player_water_prev_sub_ <= 0.0f && sub > 0.0f && player_.velocity.y < -2.5f)
                    spawn_water_splash(glm::vec3(player_.position.x, wl, player_.position.z),
                                       glm::clamp(1.2f + 0.25f * -player_.velocity.y, 1.5f, 5.0f));
                player_water_prev_sub_ = sub;
                // Moving through the surface leaves rings behind.
                const float hsp = std::sqrt(player_.velocity.x * player_.velocity.x +
                                            player_.velocity.z * player_.velocity.z);
                if (sub > 0.03f && sub < 0.97f) {
                    swim_ripple_acc_ += kFixedDt * (0.6f + hsp);
                    if (swim_ripple_acc_ > 1.6f) {
                        swim_ripple_acc_ = 0.0f;
                        add_water_ripple(player_.position.x, player_.position.z,
                                         hsp > 0.5f ? 0.022f : 0.012f);
                    }
                }
            }
            pin.mouse_dx = 0.0f;  // mouse already applied above
            pin.mouse_dy = 0.0f;
            glm::vec3 pre_vel = player_.velocity;
            bool was_on_ground = player_.on_ground;
            const int pre_air_jumps = player_.air_jumps_left;
            if (fly_mode_) {
                // Free flight: along the view direction, Space up, Ctrl
                // down, Shift for a burst. No gravity, no collision.
                const float cp = std::cos(player_.pitch), sp = std::sin(player_.pitch);
                const glm::vec3 fwd(std::sin(player_.yaw) * cp, sp, -std::cos(player_.yaw) * cp);
                const glm::vec3 rgt(std::cos(player_.yaw), 0.0f, std::sin(player_.yaw));
                glm::vec3 wish(0.0f);
                if (pin.fwd)   wish += fwd;
                if (pin.back)  wish -= fwd;
                if (pin.right) wish += rgt;
                if (pin.left)  wish -= rgt;
                if (pin.jump)  wish.y += 1.0f;
                if (pin.crawl) wish.y -= 1.0f;
                // The higher above the ground, the faster: 40 m/s low down, kilometres
                // a second on the way to orbit (so the planet can be left in a minute).
                // (height above the lowest ground, not above the hill being crossed: with the ground's
                // own height in it the speed rose and fell over every ridge - the flight surged)
                const float alt_fly = player_.position.y - rt_.water_level;
                const float speed = (pin.sprint ? 120.0f : 40.0f) * glm::clamp(alt_fly / 60.0f, 1.0f, 2000.0f);   // walking is 8 m/s
                const glm::vec3 target = glm::dot(wish, wish) > 1e-6f ? glm::normalize(wish) * speed : glm::vec3(0.0f);
                player_.velocity += (target - player_.velocity) * std::min(1.0f, 8.0f * kFixedDt);
                player_.position += player_.velocity * kFixedDt;
                // The ceiling, for now: 1000 km. Above that ordinary coordinates lose
                // too much precision (camera-relative rendering is the next step for going further).
                if (player_.position.y > 1.0e6f) { player_.position.y = 1.0e6f; player_.velocity.y = std::min(player_.velocity.y, 0.0f); }
                // Never below the ground.
                const float gmin = sample_terrain_height(player_.position.x, player_.position.z) + 0.95f;
                if (player_.position.y < gmin) { player_.position.y = gmin; player_.velocity.y = std::max(player_.velocity.y, 0.0f); }
                player_.on_ground = false;
                player_.crouch_factor = 0.0f;
                if (physics_) { CPU_SCOPE("+physics"); physics_->step(kFixedDt); }
                update_projectiles(kFixedDt);
                update_particles(kFixedDt);
                update_decals(kFixedDt);
                physics_accumulator_ -= kFixedDt;
                ++last_physics_ticks_;
                continue;
            }
            if (seat_busy()) {
                // On a seat (player/seat.cpp): the root is where sitting down or getting up puts it - no walking, no
                // collisions (he is in the chair's box); the rest of the world steps as ever.
                { CPU_SCOPE("tick-aabbs"); rebuild_tick_aabbs(); }
                seat_place_player();
                if (physics_) { CPU_SCOPE("+physics"); physics_->step(kFixedDt); }
                update_projectiles(kFixedDt);
                update_particles(kFixedDt);
                update_decals(kFixedDt);
                physics_accumulator_ -= kFixedDt;
                ++last_physics_ticks_;
                continue;
            }
            { CPU_SCOPE("tick-aabbs"); rebuild_tick_aabbs(); }
            CPU_SCOPE("tick-rest");
            // VIBE_TEST_BROADPHASE=1: replay the tick against EVERY static
            // collider and report any difference from the near-set result.
            static const bool kCheckBroad = std::getenv("VIBE_TEST_BROADPHASE") != nullptr;
            // Who stands on a vehicle goes with it (engine/platform_carry.h; found in jeep_player_colliders, which
            // rebuild_tick_aabbs has just run): moved as it moved, before his own step.
            // VIBE_TEST_CARRY=<frame>: at that frame the player is put on top of the nearest NPC vehicle that moves
            // faster than 3 m/s (the log says which; with VIBE_LOG_CARRY=1 it then says once a second where on the
            // vehicle his feet are). The camera's hold (VIBE_TEST_HOLD) is off with it.
            if (static const char* tc = std::getenv("VIBE_TEST_CARRY"); tc) {
                static bool put = false;
                if (!put && int(frame_number_) >= std::atoi(tc)) {
                    const NpcCar* best = nullptr; float bd = 150.0f;
                    for (const NpcCar& c : npc_cars_) {
                        if (c.agent < 0 || !c.car || std::abs(c.last_speed) < 3.0f) continue;
                        const float d = glm::distance(glm::vec3(c.car->st.body[3]), player_.position);
                        if (d < bd) { bd = d; best = &c; }
                    }
                    if (best) {
                        put = true;
                        glm::vec3 top(0.0f, 0.0f, 0.0f);
                        for (const auto& b : best->car->boxes) if (b.center.y + b.half_extents.y > top.y) top = glm::vec3(b.center.x, b.center.y + b.half_extents.y, b.center.z);
                        player_.position = glm::vec3(best->car->st.body * glm::vec4(top, 1.0f)) + glm::vec3(0.0f, 0.02f - player_.shape().min.y, 0.0f);
                        player_.velocity = glm::vec3(0.0f); player_.on_ground = true;
                        player_.yaw = std::atan2(-best->car->st.body[2].x, best->car->st.body[2].z);
                        log::infof("[carry] test: the player is put on %s (agent %d, %.1f m/s) at (%.1f, %.1f, %.1f)", best->car->dir.c_str(), best->agent, double(best->last_speed), double(player_.position.x), double(player_.position.y), double(player_.position.z));
                    }
                }
            }
            if (platform::Pending& pc = platform::pending(); pc.carry.on || pc.got_off) {
                if (pc.carry.on) { player_.position += pc.carry.move; player_.yaw += pc.carry.yaw; }
                if (pc.got_on)  { player_.velocity.x -= pc.vel.x; player_.velocity.z -= pc.vel.z; }
                if (pc.got_off) { player_.velocity += pc.vel; pc.got_off = false; }
            }
            game::Player ref_player = player_;
            { CPU_SCOPE("+player");
            game::update_player(player_, pin, tick_aabbs_, kFixedDt, tick_static_count_); }
            // The current carries a swimmer downstream (the river's and the stream's: water_fx.cpp
            // water_river_flow, the CPU twin of what the water shader draws); a wader is pushed by
            // the part of the body that is in it.
            if (rt_.water_enabled && !fly_mode_ && (player_swimming_ || pin.wade > 0.0f)) {
                const glm::vec2 fl = water_flow_at(player_.position.x, player_.position.z, 1.2f);     // (the shallow-water solver's current round the body where it runs: water_solver.cpp)
                const float k = player_swimming_ ? 0.9f : 0.35f * pin.wade;
                // (through the colliders: the current must not carry a body into a boulder or a pier)
                if (fl.x != 0.0f || fl.y != 0.0f)
                    player_.position = collision::slide_move(player_.shape(), player_.position, glm::vec3(fl.x, 0.0f, fl.y) * k,
                                                             tick_aabbs_, kFixedDt, 2, tick_static_count_).position;
            }
            // Frozen lake: the ice is a floor at the water level.
            if (season_w_[3] > 0.6f && !fly_mode_ && rt_.water_enabled &&
                player_.position.y - 0.9f < rt_.water_level + water_level_off(player_.position.x, player_.position.z) + 0.02f &&
                water_at(player_.position.x, player_.position.z)) {
                player_.position.y = rt_.water_level + water_level_off(player_.position.x, player_.position.z) + 0.92f;      // (the level here: the river falls, the sea lies 1 m under the datum)
                if (player_.velocity.y < 0.0f) player_.velocity.y = 0.0f;
                player_.on_ground = true;
                player_.air_jumps_left = game::Player::kAirJumps;
            }
            if (kCheckBroad) {
                static std::vector<collision::AABB> full;
                static uint64_t ticks = 0, bad = 0;
                full.assign(world_.aabbs.begin(), world_.aabbs.end());
                full.insert(full.end(), pkg_colliders().begin(), pkg_colliders().end());
                full.insert(full.end(), voxel_->collision_aabbs.begin(), voxel_->collision_aabbs.end());
                const size_t full_static = full.size();
                full.insert(full.end(), tick_aabbs_.begin() + static_cast<std::ptrdiff_t>(tick_static_count_), tick_aabbs_.end());
                game::update_player(ref_player, pin, full, kFixedDt, full_static);
                if (glm::distance(ref_player.position, player_.position) > 1e-4f ||
                    ref_player.on_ground != player_.on_ground) ++bad;
                if (++ticks % 300 == 0)
                    log::infof("[broadphase-check] %llu ticks, %llu mismatches, near set %zu of %zu colliders",
                               static_cast<unsigned long long>(ticks), static_cast<unsigned long long>(bad),
                               tick_static_count_, full_static);
            }

            // Terrain ground clamp. update_player collides only
            // against AABBs; the heightfield isn't an AABB so the
            // player would free-fall through it. We:
            //   1. Sample terrain at player XZ.
            //   2. Estimate slope normal from finite differences;
            //      anything steeper than ~50° is a "wall" — no
            //      ground-clamp, the player slides off.
            //   3. If feet sank below ground, snap up.
            //   4. STICKY GROUNDING: if the player WAS grounded
            //      last tick and is still moving downward (or zero)
            //      vertically and their feet sit within kStepDown
            //      above the new ground sample, snap them DOWN.
            //      Without this, walking down a slope alternates
            //      airborne/grounded each frame — gravity accumulates
            //      between snaps and the player slides faster than
            //      they intended (the user's "weird sliding").
            {
                constexpr float kHalfHeight   = 0.9f;
                constexpr float kStepDown     = 0.45f;
                constexpr float kMinGroundN   = 0.55f;  // ≈56° max walkable
                constexpr float kSampleDelta  = 1.0f;
                float gx = player_.position.x;
                float gz = player_.position.z;
                // The stone bridge's deck is a floor like the terrain (it has no collision
                // boxes: tiled boxes on a sloping, diagonal deck are a field of lips) - for a
                // player who is on or above it, not for one walking underneath.
                const float feet_now = player_.position.y - kHalfHeight;
                bool deck_hit = false;
                auto ground_at = [&](float x, float z) {
                    float g = sample_terrain_height(x, z);
                    deck_hit = false;
                    if (bridge_placed_) {
                        const float dk = game::stone_bridge_deck_height(bridge_a_, bridge_b_, 2.0f * castle_road_.half_width, x, z);
                        if (dk > g && feet_now > dk - 0.7f) { g = dk; deck_hit = true; }
                    }
                    // (a sloping paved pad - a ramp to a road, a drive's end: a level one is a collider box -
                    //  is a floor the same way: internal.h sloped_pad_top, 2026-12-01)
                    if (const float sp = sloped_pad_top(drive_pads_, x, z); sp > g && feet_now > sp - 0.7f) g = sp;
                    // (a road's pavement: the kerb and the footway as drawn - engine/road_walk.h Floor, 2026-12-11)
                    if (float wh = 0.0f; road_walk_floor().at(x, z, wh) && wh > g && feet_now > wh - 0.7f) g = wh;
                    return g;
                };
                float h0  = ground_at(gx, gz);
                const bool on_deck = deck_hit;
                // (on the deck the floor is level for the slope test: a sample a metre to the
                // side may lie beyond the parapet, 17 m down - that is not a slope)
                float hpx = on_deck ? h0 : ground_at(gx + kSampleDelta, gz);
                float hnx = on_deck ? h0 : ground_at(gx - kSampleDelta, gz);
                float hpz = on_deck ? h0 : ground_at(gx, gz + kSampleDelta);
                float hnz = on_deck ? h0 : ground_at(gx, gz - kSampleDelta);
                glm::vec3 n(-(hpx - hnx) / (2.0f * kSampleDelta),
                             1.0f,
                             -(hpz - hnz) / (2.0f * kSampleDelta));
                n = glm::normalize(n);
                bool walkable = n.y > kMinGroundN;

                float feet = player_.position.y - kHalfHeight;
                if (feet < h0) {
                    // Snapped up onto terrain.
                    player_.position.y = h0 + kHalfHeight;
                    if (player_.velocity.y < 0.0f) player_.velocity.y = 0.0f;
                    if (walkable) player_.on_ground = true;
                } else if (walkable && was_on_ground && !player_swimming_ &&
                           !player_.on_ground &&
                           player_.velocity.y <= 0.5f &&
                           (feet - h0) < kStepDown) {
                    // Sticky-ground: pull the player down onto the
                    // surface they were just on. Keeps slopes and
                    // stairs feeling "stuck to the ground" instead of
                    // hopping on every step.
                    //
                    // Skip if slide_move already grounded us on a brush
                    // (player_.on_ground TRUE this tick). Otherwise the
                    // castle floor brush sits 5 cm above the heightmap
                    // plateau and sticky-ground yanks the player DOWN
                    // through the floor every tick — depenetration
                    // pushes them back up next frame, oscillating
                    // between 22.0 and 22.05. That oscillation:
                    //   - reads as "invisible terrain" (heightmap
                    //     under the rendered castle floor),
                    //   - disrupts stair step-up (player feet keep
                    //     reverting to terrain Y between steps).
                    player_.position.y = h0 + kHalfHeight;
                    player_.velocity.y = 0.0f;
                    player_.on_ground = true;
                }
            }
            // Rock formations: their own surface (game/tri_collision.h), not boxes. The body is a
            // capsule pushed out of the rock's triangles: a face one can stand on is ground (lifted
            // straight onto it), a steep face is a wall that is slid down, an overhang a ceiling.
            // Walking down the rock the walker is kept on it as on the terrain (the sticky snap).
            //
            // (2026-11-27, "moving against a small thing the movement stops; the mesh rocks are
            // sharp and difficult to move around") The wall test now starts at the STEP height:
            // the capsule's lower sphere sits kStepUp over the feet, so an edge, a knob or a lip
            // below that is not a wall but a step - the floor probe (five points: the middle and
            // four 20 cm out) finds the highest walkable face within the step and lifts the walker
            // onto it, eased on the screen by step_smooth_offset. Before, the whole body was the
            // capsule and any edge over 13 cm (where the push turns steeper than the walkable
            // slope) stopped it. The same for the round obstacles (boulders, trunks, the water's
            // boulders: AABB::round, tri_collision.h round_in_box) - the walker glides round them
            // instead of catching on the corners of their boxes. VIBE_WALK_OLD=1: as before;
            // VIBE_WALK_STEP=<m>: the step (0.40).
            static const bool kWalkOld = std::getenv("VIBE_WALK_OLD") != nullptr;
            static const float kStepUp = [] { const char* e = std::getenv("VIBE_WALK_STEP"); return e ? std::clamp(float(std::atof(e)), 0.05f, 0.6f) : 0.40f; }();
            static std::vector<tricol::Round> rounds;
            rounds.clear();
            if (!fly_mode_ && !kWalkOld)
                for (const collision::AABB& o : tick_rounds_)
                    if (std::abs(0.5f * (o.min.x + o.max.x) - player_.position.x) < 4.0f + 0.5f * (o.max.x - o.min.x) &&
                        std::abs(0.5f * (o.min.z + o.max.z) - player_.position.z) < 4.0f + 0.5f * (o.max.z - o.min.z))
                        rounds.push_back(tricol::round_in_box(o.min, o.max));
            if (!fly_mode_ && !kWalkOld) {
                const std::vector<const tricol::Mesh*>& rocks = rockf_walk_meshes();
                if (!rocks.empty() || !rounds.empty()) {
                    constexpr float kR = 0.3f, kWalkN = 0.55f, kStepDown = 0.45f;
                    const float half = game::Player::kHalfExtents.y;
                    const bool grounded_before = player_.on_ground;
                    glm::vec3 a(player_.position.x, player_.position.y - half + kStepUp + kR, player_.position.z);
                    glm::vec3 b = player_.position + glm::vec3(0.0f, half - kR, 0.0f);
                    tricol::Contact c{};
                    if (!rocks.empty()) c = tricol::resolve_capsule(rocks, a, b, kR, player_.velocity, kWalkN);
                    if (!rounds.empty()) tricol::resolve_capsule_rounds(rounds, a, b, kR, player_.velocity, kWalkN, c);
                    if (c.touched) player_.position = b - glm::vec3(0.0f, half - kR, 0.0f);
                    bool ground = c.ground;
                    if (player_.velocity.y <= 0.5f) {
                        const float feet = player_.position.y - half;
                        float reach = (was_on_ground && !player_swimming_) ? kStepDown : 0.06f;
                        if (c.ground) reach = std::max(reach, kStepUp + 0.05f);       // (lifted by a slope: back down onto it)
                        static const glm::vec2 kProbe[5] = { { 0.0f, 0.0f }, { 0.2f, 0.0f }, { -0.2f, 0.0f }, { 0.0f, 0.2f }, { 0.0f, -0.2f } };
                        float best = -1e30f; bool found = false;
                        for (const glm::vec2& p : kProbe) {
                            float fy = 0.0f; glm::vec3 fn(0.0f, 1.0f, 0.0f);
                            const float x = player_.position.x + p.x, z = player_.position.z + p.y;
                            if (!rocks.empty() && tricol::floor_below(rocks, x, z, feet + kStepUp + 0.05f, feet - reach, kWalkN, fy, fn) && fy > best) { best = fy; found = true; }
                            if (!rounds.empty() && tricol::floor_below_rounds(rounds, x, z, feet + kStepUp + 0.05f, feet - reach, kWalkN, fy, fn) && fy > best) { best = fy; found = true; }
                        }
                        // (not pulled down off ground the boxes or the terrain already carry)
                        if (found && !(grounded_before && best < feet - 0.01f)) {
                            const float lift = best - feet;
                            if (lift > 0.02f) player_.step_smooth_offset = std::clamp(player_.step_smooth_offset + lift, -game::step_ease::kMax, game::step_ease::kMax);
                            player_.position.y = best + half;
                            if (player_.velocity.y < 0.0f) player_.velocity.y = 0.0f;
                            ground = true;
                        }
                    }
                    if (ground) { player_.on_ground = true; player_.air_jumps_left = game::Player::kAirJumps; }
                    static const bool kLogWalk = std::getenv("VIBE_LOG_WALK") != nullptr;
                    static int walk_log_n = 0;
                    if (kLogWalk && c.touched && (++walk_log_n % 30) == 1)
                        log::infof("[walk] touched rock/round at (%.2f, %.2f, %.2f): push (%.2f, %.2f, %.2f), ground %d, speed %.2f, %zu rounds near",
                                   player_.position.x, player_.position.y, player_.position.z, c.push.x, c.push.y, c.push.z, int(ground),
                                   glm::length(glm::vec2(player_.velocity.x, player_.velocity.z)), rounds.size());
                }
            }
            if (!fly_mode_ && kWalkOld) {
                const std::vector<const tricol::Mesh*>& rocks = rockf_walk_meshes();
                if (!rocks.empty()) {
                    constexpr float kR = 0.3f, kWalkN = 0.55f, kStepDown = 0.45f;
                    const float half = game::Player::kHalfExtents.y;
                    glm::vec3 a = player_.position - glm::vec3(0.0f, half - kR, 0.0f);
                    glm::vec3 b = player_.position + glm::vec3(0.0f, half - kR, 0.0f);
                    const tricol::Contact c = tricol::resolve_capsule(rocks, a, b, kR, player_.velocity, kWalkN);
                    if (c.touched) player_.position = 0.5f * (a + b);
                    bool ground = c.ground;
                    if (!ground && player_.velocity.y <= 0.5f) {
                        // resting on the rock (no push this tick), or walking down it
                        const float feet = player_.position.y - half;
                        const float reach = (was_on_ground && !player_swimming_) ? kStepDown : 0.06f;
                        float fy = 0.0f; glm::vec3 fn(0.0f, 1.0f, 0.0f);
                        if (tricol::floor_below(rocks, player_.position.x, player_.position.z, feet + 0.05f, feet - reach, kWalkN, fy, fn)) {
                            player_.position.y = fy + half;
                            if (player_.velocity.y < 0.0f) player_.velocity.y = 0.0f;
                            ground = true;
                        }
                    }
                    if (ground) { player_.on_ground = true; player_.air_jumps_left = game::Player::kAirJumps; }
                }
            }
            // Audio triggers from the player tick. Land sound used to
            // fire on every air→ground transition, but on_ground flickers
            // each tick while walking over uneven terrain → it doubled as
            // an unwanted footstep sound. Removed; only jump remains.
            if (audio_ && state_ == State::Playing) {
                if (was_on_ground && !player_.on_ground && pin.jump && !player_swimming_) {
                    audio_->play_local(ClipID::Jump, 0.7f, 0.06f, 0.10f);
                }
                // The second jump, in the air: it had no sound at all.
                if (player_.air_jumps_left < pre_air_jumps && !player_.on_ground && !player_swimming_)
                    audio_->play_local(ClipID::Jump, 0.5f, 0.06f, 0.10f);
                // Landing: only after a real fall (5 m/s down or more). The plain "touched the
                // ground" test flickers while walking over bumps - that is why it was removed.
                if (!was_on_ground && player_.on_ground && pre_vel.y < -5.0f && !player_swimming_)
                    audio_->play_local(ClipID::Land, glm::clamp(-pre_vel.y / 15.0f, 0.3f, 1.0f), 0.06f, 0.08f);
            }
            // FOOTSTEPS (2026-11-30): the player walked without a sound. A step every stride walked on
            // the ground (three a second at most, however fast the player goes; 0.62 m apart at a careful walk), by what is underfoot: hard on the
            // road and on anything built (a paved place, a floor, a bridge: the feet are above the
            // natural ground), a crunch on the sand by the water, on snow and on steep scree, else the
            // soft step of grass. Louder the faster; crouched, half. Not in the air, in the water, in a
            // seat or flying. The clips are made in code (engine/step_synth.h) the first time.
            // VIBE_NO_STEPS=1: none. VIBE_LOG_STEPS=1: each step.
            if (audio_ && audio_->ok() && state_ == State::Playing) {
                static const bool no_steps = std::getenv("VIBE_NO_STEPS") != nullptr;
                static float walked = 0.0f;
                static int   made = 0, last = -1;
                const float sp = glm::length(glm::vec2(player_.velocity.x, player_.velocity.z));
                const bool walking = !no_steps && player_.on_ground && !player_swimming_ && !fly_mode_ && !body_seated_ && sp > 0.8f && sp < 14.0f;
                if (!walking) walked = std::min(walked, 0.3f);       // (the first step after standing comes soon)
                else {
                    walked += sp * kFixedDt;
                    const float stride = glm::clamp(sp / 3.2f, 0.62f, 4.0f);       // (the player runs at 8 m/s: by the stride of a body that was six steps a second)
                    if (walked >= stride) {
                        walked = 0.0f;
                        if (made == 0) {
                            made = 1;
                            static const char* kName[3] = { "hard", "soft", "crunch" };
                            for (int k = 0; k < 9; ++k) {
                                char path[64]; std::snprintf(path, sizeof(path), "assets/sounds/step_%s_%d.wav", kName[k / 3], k % 3 + 1);
                                std::error_code ec;
                                bool there = std::filesystem::exists(path, ec);
                                if (!there) {
                                    there = glass_synth::write_wav(path, k < 3 ? step_synth::hard(k) : k < 6 ? step_synth::soft(k - 3) : step_synth::crunch(k - 6));
                                    log::infof("[steps] sound %s: %s (engine/step_synth.h)", path, there ? "made now" : "could not be written");
                                }
                                if (there) audio_->load_clip(ClipID(int(ClipID::StepHard1) + k), path); else made = -1;
                            }
                        }
                        if (made > 0) {
                            const float x = player_.position.x, z = player_.position.z, feet = player_.position.y - game::Player::kHalfExtents.y;
                            const float nat = world_ground_height(x, z, rt_.water_level, 9);
                            int ground = 0;
                            if (!(highway::distance(x, z) < 5.7f || feet > nat + 0.25f)) {
                                const float hx = world_ground_height(x + 1.0f, z, rt_.water_level, 9) - nat, hz = world_ground_height(x, z + 1.0f, rt_.water_level, 9) - nat;
                                const float ny = 1.0f / std::sqrt(1.0f + hx * hx + hz * hz);
                                ground = (nat < rt_.water_level + 1.8f || season_w_[3] > 0.5f || ny < 0.80f) ? 2 : 1;
                            }
                            int v = int(frame_number_ + uint64_t(walked * 1000.0f)) % 3;
                            if (ground * 3 + v == last) v = (v + 1) % 3;
                            last = ground * 3 + v;
                            const float vol = glm::clamp(0.14f + 0.02f * sp, 0.16f, 0.40f) * (1.0f - 0.5f * player_.crouch_factor);
                            audio_->play_local(ClipID(int(ClipID::StepHard1) + last), vol, 0.07f, 0.12f);
                            if (static const bool lg = std::getenv("VIBE_LOG_STEPS") != nullptr; lg)
                                log::infof("[steps] %s %d at %.1f m/s, volume %.2f", ground == 0 ? "hard" : ground == 1 ? "soft" : "crunch", v + 1, double(sp), double(vol));
                        }
                    }
                }
            }
            { CPU_SCOPE("+pushes"); apply_player_pushes(pre_vel); }
            if (physics_) { CPU_SCOPE("+physics"); physics_->step(kFixedDt); }
            { CPU_SCOPE("+projectiles"); update_projectiles(kFixedDt); }
            { CPU_SCOPE("+particles"); update_particles(kFixedDt); }
            { CPU_SCOPE("+decals"); update_decals(kFixedDt); }
            physics_accumulator_ -= kFixedDt;
            ++last_physics_ticks_;
        }

        // Continuous spawner: drop a new tilted box on a timer derived
        // from the user-configurable cubes-per-minute setting.
        float interval = 60.0f / std::max(1.0f, float(game_.cubes_per_minute));
        spawn_timer_ += frame_dt;
        // (2026-11-25: nothing falls on the castle any more - the user asked for it to stop.
        //  VIBE_BOX_RAIN=1 brings it back.)
        static const bool box_rain = std::getenv("VIBE_BOX_RAIN") != nullptr;
        while (spawn_timer_ >= interval) {
            spawn_timer_ -= interval;
            if (box_rain) spawn_random_box();
        }

        pos_log_timer_ += frame_dt;
        if (pos_log_timer_ >= 1.0f) {
            pos_log_timer_ = 0.0f;
            glm::vec2 hv(player_.velocity.x, player_.velocity.z);
            log::infof("player pos=(%.3f, %.3f, %.3f) vel=(%.3f, %.3f, %.3f) "
                       "speed_h=%.3f grounded=%d feet_y=%.3f fps=%.1f ticks=%d",
                       player_.position.x, player_.position.y, player_.position.z,
                       player_.velocity.x, player_.velocity.y, player_.velocity.z,
                       glm::length(hv),
                       player_.on_ground ? 1 : 0,
                       player_.position.y - game::Player::kHalfExtents.y,
                       ema_fps_, last_physics_ticks_);
            log::infof("state  proj=%zu particles=%zu dyn_props=%zu "
                       "tlas_n=%u frame=%llu vk_warn=%llu vk_err=%llu",
                       projectiles_.size(), particles_.size(),
                       dyn_props_.size(), last_tlas_n_,
                       static_cast<unsigned long long>(frame_number_),
                       static_cast<unsigned long long>(g_validation_warning_count.load()),
                       static_cast<unsigned long long>(g_validation_error_count.load()));
            if (gpu_query_pool_) {
                log::infof("gpu    frame=%.2f ms (TDR limit ~2000 ms)",
                           gpu_timers_.scene_ms);
                prof_log();
            }
        }
    }
}

// Per-frame upkeep between the simulation and the frame: jobs that finished in the
// background (replanting, baking), rebuilds a changed setting asked for, the environment
// (time of day, weather), the listener's position for the sound.
void VulkanEngine::loop_upkeep(InputFrame& in, float frame_dt) {
    // Voxel destruction: debounced heavy work (collapse + collision
    // rebuild) once per frame, off the per-bullet impact path.
    { CPU_SCOPE("+uk-voxel"); process_voxel_updates(frame_dt); }
    tick_flashlight(frame_dt);       // F key, sway, beam direction
    // Test hooks: VIBE_TEST_ZONE=<zone> paints a 70 m disc of that zone
    // 90 m ahead of the camera on frame 5; VIBE_TEST_EDIT=1 opens edit
    // mode with the zone tool (for UI captures).
    {
        static const char* kTestZone = std::getenv("VIBE_TEST_ZONE");
        static const bool kTestEdit = std::getenv("VIBE_TEST_EDIT") != nullptr;
        if (frame_number_ == 5 && (kTestZone || kTestEdit)) {
            const glm::vec3 fw(std::sin(player_.yaw), 0.0f, -std::cos(player_.yaw));
            terrain_brush_world_pos_ = player_.position + fw * 90.0f;
            terrain_brush_world_pos_.y = sample_terrain_height(terrain_brush_world_pos_.x, terrain_brush_world_pos_.z);
            terrain_brush_has_hit_ = true;
            if (kTestZone) {
                const float keep = terrain_brush_radius_;
                terrain_brush_radius_ = 70.0f;
                paint_active_ = std::clamp(std::atoi(kTestZone), 1, int(paint_.presets.size()) - 1);
                paint_veg(false);
                terrain_brush_radius_ = keep;
                request_paint_apply(false);
            }
            if (kTestEdit) { terrain_edit_mode_ = true; terrain_brush_mode_ = TerrainBrushMode::ZonePaint; }
        }
    }
    if (veg_replant_request_ && !veg_job_active_) {
        veg_replant_request_ = false;
        start_veg_replant();                 // placement runs in the background
    }
    // (each named in the hitch log: streaming that stalls a frame showed as "unaccounted")
    { CPU_SCOPE("regions"); regions_update(); }                        // (regions.cpp: the height tiles round the camera; before what reads the ground)
    { CPU_SCOPE("wv-nf"); wv_nf_poll(); }
    { CPU_SCOPE("hw"); hw_poll(); }
    { CPU_SCOPE("hw-objects"); hw_objects_poll(); }
    { CPU_SCOPE("rockf"); rockf_poll(); }                            // (rock formations near the player: rock_formations_gpu.cpp)
    { CPU_SCOPE("objects"); objects_poll(); }                        // (object fields: cells in and out round the eye - objects.cpp)
    { CPU_SCOPE("shop"); shop_poll(); }                             // (the mart's goods near the station: shop_goods.cpp)
    spot_tick();                                                    // (the spotters' caravan: VIBE_TEST_SPOT_BUY - spotting.cpp)
    { CPU_SCOPE("airfield"); airfield_poll(); }                         // (the airfield's model streamed in near it: airfield.cpp)
    { CPU_SCOPE("place packages"); pkg_stream_poll(); }                  // (the streamed place packages: their files by distance, what is drawn of each - package_stream.cpp)
    { CPU_SCOPE("power"); power_poll(); }                             // (the power station streamed in near it, the lines' nearest wires: power_station.cpp, power_lines.cpp)
    { CPU_SCOPE("doors"); wdoor_tick(frame_dt); }                      // (every door of the world: doors.cpp)
    { CPU_SCOPE("sleep"); sleep_tick(frame_dt); }                      // (a bed: lying down, the night, getting up - player/sleep.cpp)
    { CPU_SCOPE("station-detail"); stdet_poll(); }                    // (the service station's fine detail by zone, its jukebox and radio: station_detail.cpp)
    { CPU_SCOPE("scree"); scree_poll(); }                            // (scree round the camera: scree_stream.cpp)
    { CPU_SCOPE("+uk-river"); river_stream::poll(allocator_, player_.eye_position(), globe::current().home, rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24)); }   // (the river's plants beyond the home tile)
    if (veg_job_active_ && veg_job_.valid() &&
        veg_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        VegJobResult r = veg_job_.get();
        veg_job_active_ = false;
        finish_veg_replant(std::move(r));
        // Ground cover depends on where the tree crowns are - but that
        // rebuild stalls the game for most of a second, so while editing
        // it waits until edit mode is left.
        if (terrain_edit_mode_) scatter_after_edit_ = true;
        else scatter_rebuild_request_ = true;
    }
    if (scatter_after_edit_ && !terrain_edit_mode_) {
        scatter_after_edit_ = false;
        scatter_rebuild_request_ = true;
    }
    if (scatter_rebuild_request_) {
        scatter_rebuild_request_ = false;
        rebuild_scatter();
    }

    // Castle gate animation — proximity trigger + lerp toward target
    // angles. Runs once per frame (the lerp is dt-relative so it's
    // not tied to the physics fixed-step).
    { CPU_SCOPE("+uk-doors"); update_doors(frame_dt); }

    // Recompute the sun shadow-map light view-proj before update_scene_ubo
    // so the matrix copied into the UBO this frame matches the geometry
    // we'll draw into the shadow target.
    // The sun's shadow map and the small plants' are redrawn in turn, one a frame (each
    // keeps the light matrix it was drawn with until its next turn).
    { CPU_SCOPE("+uk-sun-vp"); if ((frame_number_ & 1) == 0) update_sun_shadow_light_vp(); }
    // If the user changed the shadow-map resolution slider, recreate the
    // image at the new size. Cheap (one vkDeviceWaitIdle + a 4-16MB
    // alloc); only fires when the slider actually moves.
    if (rt_.shadow_map_resolution != sun_->shadow_dim) {
        vkDeviceWaitIdle(device_);
        destroy_sun_shadow_resources();
        init_sun_shadow_resources();
    }
    // (The chunk-LOD stride rebake + near-densify systems are gone —
    // the quadtree CLOD terrain has no per-chunk geometry to rebake.
    // Density follows the camera continuously via per-frame node
    // selection in update_terrain_clod_instances.)
    // Heightmap-bake supersample changed → recreate texture and
    // restart the worker so subsequent jobs run at the new ss.
    // The user can flip 1x/2x/4x freely; texture realloc is cheap.
    if (rt_.terrain_bake_supersample != terrain_shadow_active_ss_) {
        vkDeviceWaitIdle(device_);
        stop_terrain_shadow_worker();
        destroy_terrain_shadow_texture();
        rebuild_terrain_shadow_texture();
        start_terrain_shadow_worker();
        // Trigger an immediate re-bake at the new ss so the worker
        // refines beyond the SS=1 fallback the sync-bake replicated.
        float p_rad = glm::radians(rt_.sun_pitch_deg);
        float y_rad = glm::radians(rt_.sun_yaw_deg);
        glm::vec3 cur(std::sin(y_rad) * std::cos(p_rad),
                      std::sin(p_rad),
                      std::cos(y_rad) * std::cos(p_rad));
        enqueue_terrain_shadow_rebake(cur);
    }
    // update_scene_ubo() moved into draw(), after the prev-frame fence
    // wait: writing it here raced the GPU still reading it for the
    // previous frame (single host-visible UBO shared by both slots).
    // Heightmap sun-shadow is sun-direction-dependent. Instead of
    // re-baking the whole 1024² texture in one go (~100 ms hitch),
    // we tile the bake (kShadowTileSize per side), sort tiles by
    // distance to the camera, and drain a small budget per frame.
    // Near-camera tiles update first so grass shadows under the
    // player respond promptly to the sun slider; distant tiles
    // catch up over the next handful of frames. Threshold ~1.4°
    // — enough to absorb continuous slider drag without thrashing
    // the queue.
    // Lazy-build for the rasterised mesh/chunks/grass — only fires
    // the first time the user toggles a raymarch flag off (init
    // skips the build when raymarch is on to save VRAM).
    if (!rt_.terrain_raymarch_enabled) ensure_terrain_raster_built();
    if (rt_.grass_enabled && !rt_.grass_raymarch_enabled) {
        ensure_grass_raster_built();
    }
    // TAAU toggle: re-point compose's history sampler at taau_->view or
    // history_view_. Cheap when state matches.
    { CPU_SCOPE("+uk-taau"); rewrite_compose_for_taau(); }
    // FSR2 toggle: takes priority over TAAU/TAA in compose's history
    // binding when the context is valid. wait_idle is paid only on the
    // actual switch.
    { CPU_SCOPE("+uk-fsr2"); rewrite_compose_for_fsr2(); }
    // FSR3 toggle: only meaningful when fsr2_enabled is on AND the
    // backend is 1 (FSR3). Same wait-idle-only-on-actual-switch semantics.
    { CPU_SCOPE("+uk-fsr3"); rewrite_compose_for_fsr3(); }
    // DLSS: output (re)creation + compose rebind, never mid-recording.
    { CPU_SCOPE("+uk-dlss"); ensure_dlss_bindings(); }
    { CPU_SCOPE("+uk-cloud"); ensure_cloud_target(); }
    // Day / night clock + weather drive the sun, sky, clouds, fog and wind.
    { CPU_SCOPE("env"); apply_environment(state_ == State::Playing ? frame_dt : 0.0f); }
    story_env();                       // (story/story.cpp: a story scene's sun, clouds and haze over the clock's and the weather's)
    { CPU_SCOPE("+uk-horizon"); tick_sun_horizon(); }      // far-mountain sun shadow follows the light

    // Heightmap-shadow texture is sampled by cube.frag's mesh-terrain
    // branch and grass.vert (raster grass). When raymarch terrain is on
    // AND raster grass is off, nothing reads it — skip the rebake.
    if (!terrain_data_.heights.empty() && needs_heightmap_shadow()) {
        float p_rad = glm::radians(rt_.sun_pitch_deg);
        float y_rad = glm::radians(rt_.sun_yaw_deg);
        glm::vec3 cur_sun(std::sin(y_rad) * std::cos(p_rad),
                          std::sin(p_rad),
                          std::cos(y_rad) * std::cos(p_rad));
        if (glm::distance(cur_sun, terrain_shadow_target_sun_dir_) > 0.025f) {
            enqueue_terrain_shadow_rebake(cur_sun);
        }
        { CPU_SCOPE("+uk-terrain-shadow"); tick_terrain_shadow_progressive(); }
    }
    // Menu: 'Recalculate shadows' - force a full re-bake of everything
    // precomputed: the heightmap sun-shadow texture (mesh terrain, grass,
    // deferred terrain), the curvature / sky-visibility aux map, and the
    // terrain BLAS + collision.
    if (shadow_rebake_request_ && !terrain_data_.heights.empty()) {
        shadow_rebake_request_ = false;
        const float p_rad = glm::radians(rt_.sun_pitch_deg), y_rad = glm::radians(rt_.sun_yaw_deg);
        const glm::vec3 cur_sun(std::sin(y_rad) * std::cos(p_rad), std::sin(p_rad),
                                std::cos(y_rad) * std::cos(p_rad));
        vkDeviceWaitIdle(device_);
        destroy_terrain_aux_texture();
        init_terrain_aux_texture();
        refresh_terrain_blas();
        refresh_terrain_collision();
        enqueue_terrain_shadow_rebake(cur_sun);
        log::info("[shadow] full re-bake requested from the menu");
    }
    // Re-upload the heightmap delta texture if the user sculpted /

    // added plateau noise this frame. Cheap one-shot upload of
    // dim*dim*4 bytes; happens only on the frame the dirty bit
    // is set, not every frame the brush is held.
    if (terrain_height_dirty_) {
        terrain_bake_invalidate();          // (the baked ground texture shows the ground as it was)
        refresh_terrain_height_texture();
        refresh_terrain_height_full_texture();
    }
    // Reupload grass eligibility mask if a GrassAdd/GrassRemove
    // stroke modified the CPU mirror this frame. Same one-shot
    // upload pattern as the heightmap delta texture above.
    if (grass_mask_dirty_) {
        reupload_grass_mask();
    }
    // Audio listener follows the camera. Reaping drained one-shots
    // also runs here so the active-voice list stays small.
    if (audio_) {
        { CPU_SCOPE("+uk-listener"); world_sound_->set_listener(player_.eye_position(), player_.forward()); }
        { CPU_SCOPE("+uk-car-audio"); car_audio_tick(last_frame_dt_); }
    }
    car_lamps_tick(last_frame_dt_);        // (every car's lamp sections: car_lamps.cpp)
}

} // namespace vibe
