// Settings persistence — debounced auto-save / load / clamp. Reads
// vibe_settings.cfg in the working directory; ignored if missing (defaults
// from RtSettings / GameSettings apply). Format is one `key = value` per
// line; vec3 fields use space-separated triples.

#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/terrain_raymarch.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/dlss.h"
#include "engine/globe.h"
#include "engine/vk_pipelines.h"
#include "engine/settings_migrate.h"
#include "engine/window.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>

namespace vibe {

// Quick scan of vibe_settings.cfg for the raymarch flag — load_settings()
// runs AFTER init_world() (it restores the saved player pose, which init_world
// would otherwise overwrite), but init_world needs to know whether to use
// the FBM-matching heightmap source up-front. So we peek just this one key
// without applying anything else.
void VulkanEngine::preload_terrain_raymarch_flag() {
    std::ifstream f(kSettingsPath);
    if (!f.is_open()) return;
    std::string line;
    while (std::getline(f, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        auto trim = [](std::string& s) {
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))  s.pop_back();
        };
        trim(key); trim(val);
        if (key == "terrain_raymarch_enabled") {
            rt_.terrain_raymarch_enabled = (std::atoi(val.c_str()) != 0);
            log::infof("preload: terrain_raymarch_enabled = %d",
                       rt_.terrain_raymarch_enabled ? 1 : 0);
        }
        // The forest is planted inside init_world too: without these the
        // saved densities never took effect (always planted at 1.0).
        else if (key == "camera_shake")   rt_.camera_shake   = glm::clamp(float(std::atof(val.c_str())), 0.0f, 100.0f);
        else if (key == "forest_density") rt_.forest_density = glm::clamp(float(std::atof(val.c_str())), 0.0f, 2.0f);
        else if (key == "bush_density")   rt_.bush_density   = glm::clamp(float(std::atof(val.c_str())), 0.0f, 2.0f);
        // Same for the small plants (scattered in init_world as well).
        else if (key == "flower_density") rt_.flower_density = glm::clamp(float(std::atof(val.c_str())), 0.0f, 2.0f);
        else if (key == "ground_density") rt_.ground_density = glm::clamp(float(std::atof(val.c_str())), 0.0f, 3.0f);
    }
}

// reset_player lives here too — it's the menu's "Reset" action, conceptually
// adjacent to the settings save/load flow.
void VulkanEngine::reset_player() {
    player_ = game::Player{};
    // Lift spawn to terrain plateau height + a little headroom so the
    // player doesn't fall through the ground on startup.
    if (!terrain_data_.heights.empty()) {
        player_.position.y += 16.0f;
    }
    log::info("player reset to spawn");
}

// Quality presets bundle render-scale + sample counts + soft-shadow + AO mode
// into one toggle. Indices match the UI combo: 0=Low, 1=Medium, 2=High,
// 3=Ultra. The user can still nudge individual sliders afterward; we set
// quality_preset = -1 (custom) when that happens (handled in vk_ui.cpp).
//
// Numbers are tuned for an RTX 4080 at 1280×720 — Low ≈ 4–5× the FPS of
// Ultra in this scene's overdraw profile.
// Foliage: how many trees, bushes and plants stand, how far out they are drawn in full, how
// far the grass reaches. The forest is the costliest thing on screen where it is dense
// (measured in the woods at 1080p: 27 ms a frame against 9 in the open), so this is the first
// thing to turn down for speed. High is the game's own default; Ultra about what a strong
// card runs well; Insane is for looking, not for playing.
void VulkanEngine::apply_foliage_quality(int level) {
    struct L { float forest, bush, flower, ground, lod, flower_m, ground_m, reed_m, grass_m, grass, near_boost; };
    static const L kL[5] = {
        { 0.40f, 0.30f, 0.30f, 0.30f, 0.60f,  25.0f,  22.0f,  60.0f,  70.0f, 0.75f, 0.3f },
        { 0.70f, 0.60f, 0.60f, 0.60f, 0.85f,  34.0f,  32.0f, 100.0f, 110.0f, 0.90f, 0.5f },
        { 1.00f, 1.00f, 1.00f, 1.00f, 1.00f,  44.0f,  42.0f, 150.0f, 150.0f, 1.00f, 0.8f },
        { 1.40f, 1.30f, 1.35f, 1.30f, 1.50f,  70.0f,  60.0f, 200.0f, 220.0f, 1.15f, 1.0f },
        { 1.90f, 1.80f, 2.00f, 2.20f, 2.60f, 140.0f, 120.0f, 300.0f, 350.0f, 1.50f, 1.5f },
    };
    level = std::clamp(level, 0, 4);
    const L& l = kL[level];
    const bool replant = rt_.forest_density != l.forest || rt_.bush_density != l.bush;
    rt_.foliage_quality = level;
    rt_.forest_density = l.forest; rt_.bush_density = l.bush;
    rt_.flower_density = l.flower; rt_.ground_density = l.ground;
    rt_.veg_lod_bias = std::min(l.lod, 1.5f);
    rt_.flower_draw_distance = l.flower_m; rt_.ground_draw_distance = l.ground_m; rt_.reed_draw_distance = l.reed_m;
    rt_.grass_raymarch_distance = l.grass_m; rt_.grass_density = l.grass; rt_.grass_near_boost = l.near_boost;
    if (replant) veg_replant_request_ = true;          // (the forest is planted again: about a second)
    log::infof("[settings] foliage quality %d", level);
}

// Shadows: what the light's rays cost. With an upscaler on, the sun's rays per pixel are
// already held to a few (descriptors.cpp shadow_samples_eff), so the levels also set what
// else those rays do: whether a ray through a tree tests every leaf or takes the leaf card as
// solid (foliage_ray_mode), ray-traced or screen-space ambient occlusion, the terrain's own
// shadow march, the grass's shadow rays.
void VulkanEngine::apply_shadow_quality(int level) {
    struct L { int samples, leaf_mode, terrain_steps, grass, ao; };
    static const L kL[3] = { { 2, 2, 12, 0, 1 }, { 4, 1, 20, 2, 1 }, { 16, 1, 40, 4, -1 } };       // (ao -1: left as it is set)
    level = std::clamp(level, 0, 2);
    rt_.shadow_quality = level;
    rt_.shadow_samples = kL[level].samples;
    rt_.foliage_ray_mode = kL[level].leaf_mode;
    rt_.terrain_raymarch_shadow_steps = kL[level].terrain_steps;
    rt_.grass_shadow_samples = kL[level].grass;
    if (kL[level].ao >= 0) rt_.ao_mode = kL[level].ao;
    log::infof("[settings] shadow quality %d", level);
}

void VulkanEngine::apply_quality_preset(int level) {

    rt_.quality_preset = level;
    const float prev_tr_scale = rt_.terrain_raymarch_scale;
    switch (level) {
    case 0: // Low
        rt_.render_scale       = 0.65f;
        rt_.shadow_samples     = 8;
        rt_.shadow_softness    = 0.010f;
        rt_.ao_mode            = 1;     // GTAO
        rt_.ao_samples         = 2;     // unused by GTAO but keeps RTAO sane if user toggles
        rt_.gi_samples         = 16;
        rt_.gi_bounces         = 1;
        rt_.reflections_enabled = false;
        rt_.bloom_radius       = 16.0f;
        // Raymarch terrain — aggressive perf knobs. Half-res FBM + low
        // octaves + steep LOD ramp gets the worst-case horizon view
        // running on modest hardware.
        rt_.terrain_raymarch_scale         = 0.5f;
        rt_.terrain_raymarch_max_steps     = 120;
        rt_.terrain_raymarch_shadow_steps  = 32;
        rt_.terrain_raymarch_octaves       = 6;
        rt_.terrain_raymarch_normal_octaves = 10;
        rt_.terrain_raymarch_step_factor   = 0.7f;
        rt_.terrain_raymarch_lod_near_m    = 60.0f;
        rt_.terrain_raymarch_lod_far_m     = 300.0f;
        rt_.terrain_raymarch_lod_min_octaves = 2;
        break;
    case 1: // Medium
        rt_.render_scale       = 0.85f;
        rt_.shadow_samples     = 16;
        rt_.shadow_softness    = 0.014f;
        rt_.ao_mode            = 1;     // GTAO
        rt_.ao_samples         = 4;
        rt_.gi_samples         = 32;
        rt_.gi_bounces         = 1;
        rt_.reflections_enabled = true;
        rt_.bloom_radius       = 20.0f;
        rt_.terrain_raymarch_scale         = 0.75f;
        rt_.terrain_raymarch_max_steps     = 160;
        rt_.terrain_raymarch_shadow_steps  = 48;
        rt_.terrain_raymarch_octaves       = 8;
        rt_.terrain_raymarch_normal_octaves = 14;
        rt_.terrain_raymarch_step_factor   = 0.5f;
        rt_.terrain_raymarch_lod_near_m    = 100.0f;
        rt_.terrain_raymarch_lod_far_m     = 500.0f;
        rt_.terrain_raymarch_lod_min_octaves = 3;
        break;
    case 2: // High
        rt_.render_scale       = 1.0f;
        rt_.shadow_samples     = 24;
        rt_.shadow_softness    = 0.016f;
        rt_.ao_mode            = 1;     // GTAO (still cheaper than RTAO)
        rt_.ao_samples         = 4;
        rt_.gi_samples         = 64;
        rt_.gi_bounces         = 1;
        rt_.reflections_enabled = true;
        rt_.bloom_radius       = 24.0f;
        rt_.terrain_raymarch_scale         = 1.0f;
        rt_.terrain_raymarch_max_steps     = 200;
        rt_.terrain_raymarch_shadow_steps  = 64;
        rt_.terrain_raymarch_octaves       = 9;
        rt_.terrain_raymarch_normal_octaves = 18;
        rt_.terrain_raymarch_step_factor   = 0.4f;
        rt_.terrain_raymarch_lod_near_m    = 120.0f;
        rt_.terrain_raymarch_lod_far_m     = 600.0f;
        rt_.terrain_raymarch_lod_min_octaves = 3;
        break;
    case 3: // Ultra
        rt_.render_scale       = 1.25f;  // 1.5625× pixel count → SSAA-ish
        rt_.shadow_samples     = 40;
        rt_.shadow_softness    = 0.018f;
        rt_.ao_mode            = 2;     // RTAO — true off-screen occlusion
        rt_.ao_samples         = 6;
        rt_.gi_samples         = 96;
        rt_.gi_bounces         = 2;
        rt_.reflections_enabled = true;
        rt_.bloom_radius       = 28.0f;
        rt_.terrain_raymarch_scale         = 1.0f;
        rt_.terrain_raymarch_max_steps     = 250;
        rt_.terrain_raymarch_shadow_steps  = 80;
        rt_.terrain_raymarch_octaves       = 12;
        rt_.terrain_raymarch_normal_octaves = 24;
        rt_.terrain_raymarch_step_factor   = 0.4f;
        rt_.terrain_raymarch_lod_near_m    = 200.0f;
        rt_.terrain_raymarch_lod_far_m     = 1000.0f;
        rt_.terrain_raymarch_lod_min_octaves = 5;
        break;
    default:
        rt_.quality_preset = -1; // unknown → mark custom
        return;
    }
    // Raymarch LR targets are sized at render_extent_ × terrain_raymarch_scale.
    // The preset change above may have flipped that ratio; recreate the
    // attachments so the next frame's LR pass writes a valid extent.
    if (std::abs(rt_.terrain_raymarch_scale - prev_tr_scale) > 0.01f &&
        tr_->lr_color_image) {
        recreate_terrain_raymarch_lowres();
    }
    log::infof("quality preset %d applied (render_scale=%.2f shadows=%d ao=%d gi=%d)",
               level, rt_.render_scale, rt_.shadow_samples,
               rt_.ao_mode, rt_.gi_samples);
}

// Re-allocate render targets when render_scale changes. The hard work is
// already in recreate_swapchain — wait-idle, destroy targets, re-init at
// the new resolution. Don't touch the swapchain itself; only the targets
// that depend on render_extent_.
void VulkanEngine::apply_render_scale() {
    // DLSS accepts inputs from 50 % to 100 % of the output size (measured:
    // 0.49 and below fail every evaluate with NGX InvalidParameter, for
    // super resolution and Ray Reconstruction alike, leaving a stale image).
    if (rt_.fsr2_enabled && rt_.fsr_backend == 2 && dlss_->supported && rt_.render_scale < 0.5f) {
        log::infof("render_scale %.2f is below the DLSS minimum - using 0.50", rt_.render_scale);
        rt_.render_scale = 0.5f;
    }
    // From inside a frame (the menu, a quality level): at the start of the next one - see
    // in_frame_ in vk_engine.h.
    if (in_frame_) { log::infof("render_scale → %.2f, targets re-allocated at the next frame", rt_.render_scale); resize_requested_ = true; return; }
    log::infof("render_scale → %.2f, re-allocating targets", rt_.render_scale);
    recreate_swapchain();
}

namespace {
std::string trim(std::string s) {
    auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}
} // namespace

// The write time of the settings file as this game last wrote it (save_settings): a change of the
// file that is NOT this one was made by somebody else - an editor, a script - and is read in.
static uint64_t g_settings_own_stamp = 0;
static winplace::Saved g_window_saved;      // the window as the settings file has it (engine/window_place.h)

void VulkanEngine::maybe_autosave_settings(float frame_dt) {
    constexpr float kDebounceSec = 0.5f;
    // (the driver's compiled shaders go to disk as soon as a batch of background builds is done)
    if (vkpipe::take_batch_done()) pipeline_cache_checkpoint();
    if (story_active()) return;        // (a story scene's light and look are not the player's settings: story/story.cpp gives his back at its end)
    // SETTINGS HOT RELOAD: the settings file edited while the game runs (by hand, by a script: a test
    // run's `sed` on its cfg) is read again - no restart for a tuning value. Looked at twice a second;
    // taken when its write time has stood still for one look (the editor has finished). The player
    // stays where he is: the file's pose is for the next start. VIBE_NO_SETTINGS_RELOAD=1: off.
    {
        static const bool off = std::getenv("VIBE_NO_SETTINGS_RELOAD") != nullptr;
        static uint64_t seen = hot::file_stamp(kSettingsPath), pending = 0;
        static float look_t = 0.0f;
        look_t += frame_dt;
        if (!off && look_t >= 0.5f) {
            look_t = 0.0f;
            const uint64_t now = hot::file_stamp(kSettingsPath);
            if (now == 0 || now == seen) pending = 0;
            else if (now == g_settings_own_stamp) { seen = now; pending = 0; }
            else if (pending != now) pending = now;
            else {
                seen = now; pending = 0;
                const auto keep = player_;
                const bool swap = env_->applied;       // (the clock / weather driver holds the live values: load into the player's own, as save writes them)
                if (swap) env_swap_base();
                load_settings();
                if (swap) env_swap_base();
                player_ = keep;
                rt_last_saved_ = rt_; game_last_saved_ = game_;
                log::infof("[hot] settings read again from %s (changed outside the game)", kSettingsPath);
            }
        }
    }
    bool changed_this_frame = !(rt_ == rt_prev_frame_) ||
                              !(game_ == game_prev_frame_);
    // The terrain brush settings live outside rt_/game_; without this a
    // brush tweak was only written at a clean exit.
    const auto brush_now = std::make_tuple(
        terrain_brush_radius_, terrain_brush_strength_, int(terrain_brush_mode_),
        terrain_brush_flatten_target_, terrain_brush_noise_strength_, terrain_brush_noise_freq_,
        terrain_brush_use_fbm_erosion_, terrain_brush_fbm_octaves_);
    static auto brush_prev = brush_now;
    static auto brush_saved = brush_now;
    changed_this_frame = changed_this_frame || brush_now != brush_prev;
    bool dirty_vs_disk      = !(rt_ == rt_last_saved_) ||
                              !(game_ == game_last_saved_) || brush_now != brush_saved;
    // The window (a player's: moved, resized, maximised, Alt+Enter) is saved the same way, once it has stood still.
    if (Window::player_launch && window_) {
        static winplace::Saved win_prev = window_->placement();
        static bool win_first = true;
        if (win_first) { win_first = false; if (hot::file_stamp(kSettingsPath) != 0) g_window_saved = winplace::read_file(kSettingsPath); }
        const winplace::Saved win_now = window_->placement();
        changed_this_frame = changed_this_frame || !(win_now == win_prev);
        dirty_vs_disk = dirty_vs_disk || !(win_now == g_window_saved);
        win_prev = win_now;
    }
    brush_prev = brush_now;
    rt_prev_frame_   = rt_;
    game_prev_frame_ = game_;

    if (changed_this_frame) {
        // User just moved a slider → restart the debounce window.
        settings_dirty_timer_ = 0.0f;
        return;
    }
    if (dirty_vs_disk) {
        settings_dirty_timer_ += frame_dt;
        if (settings_dirty_timer_ >= kDebounceSec) {
            save_settings();
            brush_saved = brush_now;
            rt_last_saved_   = rt_;
            game_last_saved_ = game_;
            settings_dirty_timer_ = 0.0f;
        }
    } else {
        settings_dirty_timer_ = 0.0f;
    }
}

// ---------------------------------------------------------------------
// Settings registry: the ONE list of persisted keys. Save writes them in
// this order; load parses each by the member's type (float / int / bool /
// vec3 / enum). Adding a setting = one row here (+ a clamp below if it
// needs a range). Ranges and cross-field fix-ups live in load_settings'
// clamp block, so a hand-edited cfg cannot push values out of range.
// `Self` is VulkanEngine or const VulkanEngine (save is const).
// ---------------------------------------------------------------------
template <class Self, class F>
void VulkanEngine::visit_settings(Self& s, F&& f) {
    f("sun_pitch_deg", s.rt_.sun_pitch_deg);
    f("sun_yaw_deg", s.rt_.sun_yaw_deg);
    f("sun_intensity", s.rt_.sun_intensity);
    f("sun_color", s.rt_.sun_color);
    f("sky_color", s.rt_.sky_color);
    f("ground_ambient", s.rt_.ground_ambient);
    f("ambient_strength", s.rt_.ambient_strength);
    f("shadow_strength", s.rt_.shadow_strength);
    f("shadow_enabled", s.rt_.shadow_enabled);
    f("shadow_samples", s.rt_.shadow_samples);
    f("shadow_softness", s.rt_.shadow_softness);
    f("shadow_curve", s.rt_.shadow_curve);
    f("ao_samples", s.rt_.ao_samples);
    f("ao_radius", s.rt_.ao_radius);
    f("gi_samples", s.rt_.gi_samples);
    f("gi_bounces", s.rt_.gi_bounces);
    f("gi_restir_enabled", s.rt_.gi_restir_enabled);
    f("gi_shadow_max_bounce", s.rt_.gi_shadow_max_bounce);
    f("ao_floor", s.rt_.ao_floor);
    f("auto_exposure_strength", s.rt_.auto_exposure_strength);
    f("sky_mode", s.rt_.sky_mode);
    f("atmosphere_intensity", s.rt_.atmosphere_intensity);
    f("aerial_scale", s.rt_.aerial_scale);
    f("aerial_max_km", s.rt_.aerial_max_km);
    f("clouds_enabled", s.rt_.clouds_enabled);
    f("cloud_coverage", s.rt_.cloud_coverage);
    f("cloud_density", s.rt_.cloud_density);
    f("cloud_speed", s.rt_.cloud_speed);
    f("cloud_scale", s.rt_.cloud_scale);
    f("cloud_base_m", s.rt_.cloud_base_m);
    f("cloud_tower_m", s.rt_.cloud_tower_m);
    f("cloud_softness", s.rt_.cloud_softness);
    f("cloud_res", s.rt_.cloud_res);
    f("cloud_erosion", s.rt_.cloud_erosion);
    f("day_night_enabled", s.rt_.day_night_enabled);
    f("time_of_day", s.rt_.time_of_day);
    f("day_length_minutes", s.rt_.day_length_minutes);
    f("weather_enabled", s.rt_.weather_enabled);
    f("weather_bad_chance", s.rt_.weather_bad_chance);
    f("weather_change_minutes", s.rt_.weather_change_minutes);
    f("weather_manual", s.rt_.weather_manual);
    f("weather_preset", s.rt_.weather_preset);
    f("season", s.rt_.season);
    f("weather_transition_s", s.rt_.weather_transition_s);
    f("moon_brightness", s.rt_.moon_brightness);
    f("moon_phase", s.rt_.moon_phase);
    f("moon_phases", s.rt_.moon_phases);
    f("star_brightness", s.rt_.star_brightness);
    f("tonemap_mode", s.rt_.tonemap_mode);
    f("hdr_output", s.rt_.hdr_output);
    f("radiance_cache", s.rt_.radiance_cache);
    f("irradiance_cache", s.rt_.irradiance_cache);
    f("hdr_paper_nits", s.rt_.hdr_paper_nits);
    f("hdr_peak_nits", s.rt_.hdr_peak_nits);
    f("fog_volumetric", s.rt_.fog_volumetric);
    f("fog_density", s.rt_.fog_density);
    f("fog_height_falloff", s.rt_.fog_height_falloff);
    f("fog_anisotropy", s.rt_.fog_anisotropy);
    f("lake_mist", s.rt_.lake_mist);
    f("fog_max_dist", s.rt_.fog_max_dist);
    f("use_merged_static_blas", s.rt_.use_merged_static_blas);
    f("terrain_brush_radius", s.terrain_brush_radius_);
    f("terrain_brush_strength", s.terrain_brush_strength_);
    f("terrain_brush_mode", s.terrain_brush_mode_);
    f("terrain_brush_flatten_target", s.terrain_brush_flatten_target_);
    f("terrain_brush_noise_strength", s.terrain_brush_noise_strength_);
    f("terrain_brush_noise_freq", s.terrain_brush_noise_freq_);
    f("terrain_brush_use_fbm_erosion", s.terrain_brush_use_fbm_erosion_);
    f("terrain_brush_fbm_octaves", s.terrain_brush_fbm_octaves_);
    f("terrain_fog_strength", s.rt_.terrain_fog_strength);
    f("terrain_wrap_strength", s.rt_.terrain_wrap_strength);
    f("terrain_detail_strength", s.rt_.terrain_detail_strength);
    f("terrain_shadow_softness_scale", s.rt_.terrain_shadow_softness_scale);
    f("terrain_h_sand_grass_start", s.rt_.terrain_h_sand_grass_start);
    f("terrain_h_sand_grass_end", s.rt_.terrain_h_sand_grass_end);
    f("terrain_h_grass_dirt_start", s.rt_.terrain_h_grass_dirt_start);
    f("terrain_h_grass_dirt_end", s.rt_.terrain_h_grass_dirt_end);
    f("terrain_h_dirt_rock_start", s.rt_.terrain_h_dirt_rock_start);
    f("terrain_h_dirt_rock_end", s.rt_.terrain_h_dirt_rock_end);
    f("terrain_h_rock_snow_start", s.rt_.terrain_h_rock_snow_start);
    f("terrain_h_rock_snow_end", s.rt_.terrain_h_rock_snow_end);
    f("grass_enabled", s.rt_.grass_enabled);
    f("grass_raymarch_enabled", s.rt_.grass_raymarch_enabled);
    f("grass_raymarch_distance", s.rt_.grass_raymarch_distance);
    f("grass_distance", s.rt_.grass_distance);
    f("grass_wind", s.rt_.grass_wind);
    f("grass_density", s.rt_.grass_density);
    f("grass_edge_softness", s.rt_.grass_edge_softness);
    f("grass_near_boost", s.rt_.grass_near_boost);
    f("forest_density", s.rt_.forest_density);
    f("bush_density", s.rt_.bush_density);
    f("flower_density", s.rt_.flower_density);
    f("ground_density", s.rt_.ground_density);
    f("veg_lod_bias", s.rt_.veg_lod_bias);
    f("flower_draw_distance", s.rt_.flower_draw_distance);
    f("ground_draw_distance", s.rt_.ground_draw_distance);
    f("reed_draw_distance", s.rt_.reed_draw_distance);
    f("grass_height_scale", s.rt_.grass_height_scale);
    f("grass_alpha_cutoff", s.rt_.grass_alpha_cutoff);
    f("grass_cutoff_soft_dist", s.rt_.grass_cutoff_soft_dist);
    f("grass_slope_n_min", s.rt_.grass_slope_n_min);
    f("grass_distance_density", s.rt_.grass_distance_density);
    f("grass_alt_min", s.rt_.grass_alt_min);
    f("grass_alt_max", s.rt_.grass_alt_max);
    f("grass_color_top", s.rt_.grass_color_top);
    f("grass_color_bottom", s.rt_.grass_color_bottom);
    f("grass_color_ground", s.rt_.grass_color_ground);
    f("grass_color_ground_far", s.rt_.grass_color_ground_far);
    f("grass_ground_tint_far_distance", s.rt_.grass_ground_tint_far_distance);
    f("grass_base_ao_floor", s.rt_.grass_base_ao_floor);
    f("grass_ground_tint_strength", s.rt_.grass_ground_tint_strength);
    f("grass_shadow_strength", s.rt_.grass_shadow_strength);
    f("grass_shadow_samples", s.rt_.grass_shadow_samples);
    f("grass_shadow_max_dist", s.rt_.grass_shadow_max_dist);
    f("shadow_map_resolution", s.rt_.shadow_map_resolution);
    f("shadow_map_world_half", s.rt_.shadow_map_world_half);
    f("shadow_debug_overlay", s.rt_.shadow_debug_overlay);
    f("terrain_clod_range0", s.rt_.terrain_clod_range0);
    f("terrain_wireframe", s.rt_.terrain_wireframe);
    f("terrain_pom_strength", s.rt_.terrain_pom_strength);
    f("terrain_disp_amp", s.rt_.terrain_disp_amp);
    f("terrain_disp_smooth_mip", s.rt_.terrain_disp_smooth_mip);
    f("terrain_pom_far_m", s.rt_.terrain_pom_far_m);
    f("terrain_sand_ripple_scale", s.rt_.terrain_sand_ripple_scale);
    f("terrain_grass_line_scale", s.rt_.terrain_grass_line_scale);
    f("ground_mat_strength", s.rt_.ground_mat_strength);
    f("ground_mat_tile_m", s.rt_.ground_mat_tile_m);
    f("ground_mat_normal", s.rt_.ground_mat_normal);
    f("terrain_antitile", s.rt_.terrain_antitile);
    f("terrain_antitile_strength", s.rt_.terrain_antitile_strength);
    f("grass_shadow_on_terrain", s.rt_.grass_shadow_on_terrain);
    f("grass_shadow_on_terrain_strength", s.rt_.grass_shadow_on_terrain_strength);
    f("grass_shadow_on_terrain_samples", s.rt_.grass_shadow_on_terrain_samples);
    f("grass_shadow_on_terrain_dist", s.rt_.grass_shadow_on_terrain_dist);
    f("grass_side_lit_enabled", s.rt_.grass_side_lit_enabled);
    f("grass_side_lit_strength", s.rt_.grass_side_lit_strength);
    f("terrain_bake_supersample", s.rt_.terrain_bake_supersample);
    f("terrain_shading_contrast", s.rt_.terrain_shading_contrast);
    f("spom_strength", s.rt_.spom_strength);
    f("spom_mode", s.rt_.spom_mode);
    f("terrain_heightmap_scale", s.rt_.terrain_heightmap_scale);
    f("terrain_raymarch_enabled", s.rt_.terrain_raymarch_enabled);
    f("car_tyre_old", s.rt_.car_tyre_old);
    f("car_body_grip", s.rt_.car_body_grip);
    f("terrain_raymarch_max_steps", s.rt_.terrain_raymarch_max_steps);
    f("terrain_raymarch_shadow_steps", s.rt_.terrain_raymarch_shadow_steps);
    f("terrain_raymarch_octaves", s.rt_.terrain_raymarch_octaves);
    f("terrain_raymarch_normal_octaves", s.rt_.terrain_raymarch_normal_octaves);
    f("taau_enabled", s.rt_.taau_enabled);
    f("fsr2_enabled", s.rt_.fsr2_enabled);
    f("fsr_backend", s.rt_.fsr_backend);
    f("dlss_rr", s.rt_.dlss_rr);
    f("dlss_rr_low_samples", s.rt_.dlss_rr_low_samples);
    f("dlss_low_rays", s.rt_.dlss_low_rays);
    f("dlss_rr_model", s.rt_.dlss_rr_model);
    f("fg_enabled", s.rt_.fg_enabled);
    f("dlss_fg", s.rt_.dlss_fg);
    f("upscaler_auto", s.rt_.upscaler_auto);
    f("anti_lag", s.rt_.anti_lag);
    f("terrain_raymarch_step_factor", s.rt_.terrain_raymarch_step_factor);
    f("terrain_raymarch_lod_near_m", s.rt_.terrain_raymarch_lod_near_m);
    f("terrain_raymarch_lod_far_m", s.rt_.terrain_raymarch_lod_far_m);
    f("terrain_raymarch_lod_min_octaves", s.rt_.terrain_raymarch_lod_min_octaves);
    f("terrain_raymarch_scale", s.rt_.terrain_raymarch_scale);
    f("half_rate_shadows", s.rt_.half_rate_shadows);
    f("terrain_raymarch_sharpen", s.rt_.terrain_raymarch_sharpen);
    f("terrain_raymarch_fog_strength", s.rt_.terrain_raymarch_fog_strength);
    f("terrain_raymarch_relaxation", s.rt_.terrain_raymarch_relaxation);
    f("terrain_raymarch_fog_godrays", s.rt_.terrain_raymarch_fog_godrays);
    f("terrain_raymarch_fog_y_start", s.rt_.terrain_raymarch_fog_y_start);
    f("terrain_raymarch_fog_y_top", s.rt_.terrain_raymarch_fog_y_top);
    f("terrain_raymarch_fog_noise", s.rt_.terrain_raymarch_fog_noise);
    f("water_enabled", s.rt_.water_enabled);
    f("water_level", s.rt_.water_level);
    f("water_wave_strength", s.rt_.water_wave_strength);
    f("water_wave_scale", s.rt_.water_wave_scale);
    f("water_rt_reflections", s.rt_.water_rt_reflections);
    f("water_tlas_reflections", s.rt_.water_tlas_reflections);
    f("water_shore_blend", s.rt_.water_shore_blend);
    f("water_shore_noise", s.rt_.water_shore_noise);
    f("water_shadows_enabled", s.rt_.water_shadows_enabled);
    f("water_transparency", s.rt_.water_transparency);
    f("water_clarity_depth", s.rt_.water_clarity_depth);
    f("underwater_turbidity", s.rt_.underwater_turbidity);
    f("water_shore_softness", s.rt_.water_shore_softness);
    f("water_foam_opacity", s.rt_.water_foam_opacity);
    f("water_color_shallow", s.rt_.water_color_shallow);
    f("water_color", s.rt_.water_color);
    f("water_foam_color", s.rt_.water_foam_color);
    f("water_foam_strength", s.rt_.water_foam_strength);
    f("water_foam_width", s.rt_.water_foam_width);
    f("water_style", s.rt_.water_style);
    f("water_river_speed", s.rt_.water_river_speed);
    f("water_river_normal_str", s.rt_.water_river_normal_str);
    f("water_river_flow_angle", s.rt_.water_river_flow_angle);
    f("water_river_time_speed", s.rt_.water_river_time_speed);
    f("water_river_detail", s.rt_.water_river_detail);
    f("water_river_foam_amount", s.rt_.water_river_foam_amount);
    f("water_river_extinct_color", s.rt_.water_river_extinct_color);
    f("water_river_extinct_density", s.rt_.water_river_extinct_density);
    f("water_lake_bump_strength", s.rt_.water_lake_bump_strength);
    f("water_lake_time_speed", s.rt_.water_lake_time_speed);
    f("water_lake_uv_scale", s.rt_.water_lake_uv_scale);
    f("water_lake_bump_dist", s.rt_.water_lake_bump_dist);
    f("grass_shore_color", s.rt_.grass_shore_color);
    f("grass_shore_strength", s.rt_.grass_shore_strength);
    f("grass_shore_distance", s.rt_.grass_shore_distance);
    f("terrain_shore_color", s.rt_.terrain_shore_color);
    f("terrain_shore_strength", s.rt_.terrain_shore_strength);
    f("terrain_shore_distance", s.rt_.terrain_shore_distance);
    f("distance_fog_color", s.rt_.distance_fog_color);
    f("distance_fog_strength", s.rt_.distance_fog_strength);
    f("distance_fog_density", s.rt_.distance_fog_density);
    f("distance_fog_start", s.rt_.distance_fog_start);
    f("distance_fog_height", s.rt_.distance_fog_height);
    f("distance_fog_max", s.rt_.distance_fog_max);
    f("terrain_shore_general_color", s.rt_.terrain_shore_general_color);
    f("terrain_shore_general_strength", s.rt_.terrain_shore_general_strength);
    f("terrain_shore_general_distance", s.rt_.terrain_shore_general_distance);
    f("terrain_sand_color", s.rt_.terrain_sand_color);
    f("rm_ground_dry", s.rt_.rm_ground_dry);
    f("rm_ground_green", s.rt_.rm_ground_green);
    f("rm_green_amount", s.rt_.rm_green_amount);
    f("rm_red_sand", s.rt_.rm_red_sand);
    f("rm_red_sand_amount", s.rt_.rm_red_sand_amount);
    f("rm_red_sand_scale", s.rt_.rm_red_sand_scale);
    f("rm_rock_color", s.rt_.rm_rock_color);
    f("rm_ground_saturation", s.rt_.rm_ground_saturation);
    f("shadow_near_mult", s.rt_.shadow_near_mult);
    f("gi_strength", s.rt_.gi_strength);
    f("gi_radius", s.rt_.gi_radius);
    f("gi_softener", s.rt_.gi_softener);
    f("reflections_enabled", s.rt_.reflections_enabled);
    f("reflection_strength", s.rt_.reflection_strength);
    f("taa_history_blend", s.rt_.taa_history_blend);
    f("taa_spatial_strength", s.rt_.taa_spatial_strength);
    f("bloom_enabled", s.rt_.bloom_enabled);
    f("bloom_strength", s.rt_.bloom_strength);
    f("bloom_threshold", s.rt_.bloom_threshold);
    f("bloom_radius", s.rt_.bloom_radius);
    f("spark_bloom", s.rt_.spark_bloom);
    f("taa_jitter_enabled", s.rt_.taa_jitter_enabled);
    f("textures_enabled", s.rt_.textures_enabled);
    f("lens_flare_enabled", s.rt_.lens_flare_enabled);
    f("lens_rain", s.rt_.lens_rain);
    f("lens_flare_strength", s.rt_.lens_flare_strength);
    f("lens_flare_threshold", s.rt_.lens_flare_threshold);
    f("lens_flare_dispersal", s.rt_.lens_flare_dispersal);
    f("lens_flare_halo_width", s.rt_.lens_flare_halo_width);
    f("lens_flare_ghosts", s.rt_.lens_flare_ghosts);
    f("lens_flare_aberration", s.rt_.lens_flare_aberration);
    f("taa_jitter_strength", s.rt_.taa_jitter_strength);
    f("compose_sharpen_strength", s.rt_.compose_sharpen_strength);
    f("sun_shaft_intensity", s.rt_.sun_shaft_intensity);
    f("auto_golden_hour", s.rt_.auto_golden_hour);
    f("sun_glare_strength", s.rt_.sun_glare_strength);
    f("svgf_enabled", s.rt_.svgf_enabled);
    f("image_contrast", s.rt_.image_contrast);
    f("image_brightness", s.rt_.image_brightness);
    f("image_gamma", s.rt_.image_gamma);
    f("voxel_tower_enabled", s.rt_.voxel_tower_enabled);
    f("grade_temperature", s.rt_.grade_temperature);
    f("grade_saturation", s.rt_.grade_saturation);
    f("grade_vibrance", s.rt_.grade_vibrance);
    f("grade_split_tone", s.rt_.grade_split_tone);
    f("film_grain", s.rt_.film_grain);
    f("vignette_strength", s.rt_.vignette_strength);
    f("agx_look", s.rt_.agx_look);
    f("exposure_comp_ev", s.rt_.exposure_comp_ev);
    f("exposure_indoor", s.rt_.exposure_indoor);
    f("exposure_speed_up", s.rt_.exposure_speed_up);
    f("exposure_speed_down", s.rt_.exposure_speed_down);
    f("ltm_strength", s.rt_.ltm_strength);
    f("glare_strength", s.rt_.glare_strength);
    f("motion_blur", s.rt_.motion_blur);
    f("motion_blur_camera", s.rt_.motion_blur_camera);
    f("camera_shake", s.rt_.camera_shake);
    // (was "dof_strength", on at 1: renamed 2026-11-27 so an old file's value no longer switches the
    //  aim blur back on - the owner asked for it gone; it stays as an option, off)
    f("aim_dof", s.rt_.dof_strength);
    f("colorblind_mode", s.rt_.colorblind_mode);
    f("particle_fog_light", s.rt_.particle_fog_light);
    f("snow_tracks", s.rt_.snow_tracks);
    f("terrain_rt_lod_distance", s.rt_.terrain_rt_lod_distance);
    f("terrain_ao_punch", s.rt_.terrain_ao_punch);
    f("terrain_pcss_samples_cap", s.rt_.terrain_pcss_samples_cap);
    f("terrain_gi_samples_cap", s.rt_.terrain_gi_samples_cap);
    f("terrain_gi_bounces_cap", s.rt_.terrain_gi_bounces_cap);
    f("terrain_ao_final_strength", s.rt_.terrain_ao_final_strength);
    f("terrain_rm_contrast", s.rt_.terrain_rm_contrast);
    f("terrain_patches", s.rt_.terrain_patches);
    f("terrain_bake", s.rt_.terrain_bake);
    f("ground_paste", s.rt_.ground_paste);
    f("ground_lsd", s.rt_.ground_lsd);
    f("ground_decals", s.rt_.ground_decals);
    f("ground_debris", s.rt_.ground_debris);
    f("smoke_quality", s.rt_.smoke_quality);
    f("smoke_volume", s.rt_.smoke_volume);
    f("smoke_detail", s.rt_.smoke_detail);
    f("blood_fluid", s.rt_.blood_fluid);
    f("terrain_rm_prepass", s.rt_.terrain_rm_prepass);
    f("terrain_rm_prepass_div", s.rt_.terrain_rm_prepass_div);
    f("terrain_rm_converge", s.rt_.terrain_rm_converge);
    f("terrain_rm_normal_px", s.rt_.terrain_rm_normal_px);
    f("terrain_rm_relief_lite", s.rt_.terrain_rm_relief_lite);
    f("terrain_rm_shade_lo", s.rt_.terrain_rm_shade_lo);
    f("terrain_quad_share", s.rt_.terrain_quad_share);
    f("terrain_rm_start_at_hit", s.rt_.terrain_rm_start_at_hit);
    f("terrain_rm_temporal", s.rt_.terrain_rm_temporal);
    f("terrain_rm_lr_full_jitter", s.rt_.terrain_rm_lr_full_jitter);
    f("terrain_vrs", s.rt_.terrain_vrs);
    f("tex_stream", s.rt_.tex_stream);
    f("tex_stream_budget_mb", s.rt_.tex_stream_budget_mb);
    f("tex_stream_bias", s.rt_.tex_stream_bias);
    f("foliage_ray_mode", s.rt_.foliage_ray_mode);
    f("gi_leaf_lite", s.rt_.gi_leaf_lite);
    f("lp_contact_shadows", s.rt_.lp_contact_shadows);
    f("lp_far_ao", s.rt_.lp_far_ao);
    f("lp_leaf_tint", s.rt_.lp_leaf_tint);
    f("lp_sky_rescale", s.rt_.lp_sky_rescale);
    f("lp_bounce_albedo", s.rt_.lp_bounce_albedo);
    f("lp_lamp_pick", s.rt_.lp_lamp_pick);
    f("lp_screen_march", s.rt_.lp_screen_march);
    f("lv_tiles", s.rt_.lv_tiles);
    f("lv_quarter", s.rt_.lv_quarter);
    f("gi_cache_blocks", s.rt_.gi_cache_blocks);
    f("gi_cache_feed1", s.rt_.gi_cache_feed1);
    f("gi_cache_coarse", s.rt_.gi_cache_coarse);
    f("gi_cache_feed_period", s.rt_.gi_cache_feed_period);
    f("gi_cache_block", s.rt_.gi_cache_block);
    f("gi_cache_calm", s.rt_.gi_cache_calm);
    f("gi_cache_far", s.rt_.gi_cache_far);
    f("gi_cache_ground", s.rt_.gi_cache_ground);
    f("gi_cache_early", s.rt_.gi_cache_early);
    f("gi_cache_leaf_coarse", s.rt_.gi_cache_leaf_coarse);
    f("tree_impostor_px", s.rt_.tree_impostor_px);
    f("mesh_lod_px", s.rt_.mesh_lod_px);
    f("tree_draw_distance", s.rt_.tree_draw_distance);
    f("site_labels", s.rt_.site_labels);
    f("fov_horizontal_deg", s.rt_.fov_horizontal_deg);      // (the old vertical `fov_deg` is not read: 80 of it was 112 across)
    f("mouse_sens", s.rt_.mouse_sens);
    f("invert_mouse_y", s.input_.invert_mouse_y);
    f("pad_enabled", s.input_.pad_enabled);
    f("pad_look_speed", s.input_.pad_look_speed);
    f("pad_look_ratio_y", s.input_.pad_look_ratio_y);
    f("pad_invert_y", s.input_.pad_invert_y);
    f("pad_deadzone", s.input_.pad_deadzone);
    f("pad_curve", s.input_.pad_curve);
    f("pad_sprint_toggle", s.input_.pad_sprint_toggle);
    f("pad_swap_sticks", s.input_.pad_swap_sticks);
    f("pad_aim_assist", s.input_.pad_aim_assist);        // (0 off, 1 light, 2 normal, 3 strong: game/aim_assist.h)
    {   // The bindings: bind_key_<action> / bind_pad_<action> (codes: see InputBindings).
        static const auto names = [] {
            std::array<std::array<std::string, 2>, kActionCount> n;
            for (int i = 0; i < kActionCount; ++i) {
                n[i][0] = std::string("bind_key_") + action_id(static_cast<Action>(i));
                n[i][1] = std::string("bind_pad_") + action_id(static_cast<Action>(i));
            }
            return n;
        }();
        for (int i = 0; i < kActionCount; ++i) {
            f(names[i][0].c_str(), s.input_.key[i]);
            f(names[i][1].c_str(), s.input_.pad[i]);
        }
        // The controller while driving / flying: bind_car_<id> / bind_air_<id> (game/pad_map.h).
        static const auto veh = [] {
            std::array<std::string, game::kCarActCount + game::kAirActCount> n;
            for (int i = 0; i < game::kCarActCount; ++i) n[size_t(i)] = std::string("bind_car_") + game::kCarPad[i].id;
            for (int i = 0; i < game::kAirActCount; ++i) n[size_t(game::kCarActCount + i)] = std::string("bind_air_") + game::kAirPad[i].id;
            return n;
        }();
        for (int i = 0; i < game::kCarActCount; ++i) f(veh[size_t(i)].c_str(), s.input_.car_pad[i]);
        for (int i = 0; i < game::kAirActCount; ++i) f(veh[size_t(game::kCarActCount + i)].c_str(), s.input_.air_pad[i]);
    }
    f("render_scale", s.rt_.render_scale);
    f("auto_fps", s.rt_.auto_fps);
    f("fsr_min_render_scale", s.rt_.fsr_min_render_scale);
    f("quality_preset", s.rt_.quality_preset);
    f("gfx_all", s.rt_.gfx_all);
    f("terrain_rm_skip", s.rt_.terrain_rm_skip);
    {
        // (one key per row: "gfx_" + the row's own key; the strings live as long as the program)
        static const std::vector<std::string> keys = [] { std::vector<std::string> k; for (const auto& r : gfx_rows()) k.push_back(std::string("gfx_") + r.key); return k; }();
        for (size_t i = 0; i < keys.size() && i < 32; ++i) f(keys[i].c_str(), s.rt_.gfx[i]);
    }
    f("foliage_quality", s.rt_.foliage_quality);
    f("shadow_quality", s.rt_.shadow_quality);
    f("ao_mode", s.rt_.ao_mode);
    f("gravity", s.game_.gravity);
    f("cubes_per_minute", s.game_.cubes_per_minute);
    f("bullet_mass", s.game_.bullet_mass);
    f("fire_rate_rps", s.game_.fire_rate_rps);
    f("bullet_speed", s.game_.bullet_speed);
    f("spark_scale", s.game_.spark_scale);
    f("aircraft_enabled", s.game_.aircraft_enabled);
    f("aircraft_bombs", s.game_.aircraft_bombs);
    f("air_traffic", s.game_.air_traffic);              // (1 low, 2 normal, 3 busy: game/air_traffic.h density)
    f("aa_enabled", s.game_.aa_enabled);
    f("weapons_enabled", s.game_.weapons_enabled);
    f("player_body", s.game_.player_body);
    f("third_person", s.game_.third_person);
    f("third_person_left", s.game_.third_person_left);
    f("third_person_strafe", s.game_.third_person_strafe);
    f("tps_pace", s.game_.tps_pace);                  // (anim/pace_sync.h: the drawn body's human pace and soft sync)
    f("tps_pace_start", s.game_.tps_pace_start);
    f("tps_pace_stop", s.game_.tps_pace_stop);
    f("tps_pace_turn", s.game_.tps_pace_turn);
    f("player_mh", s.game_.player_mh);
    f("player_mbricks", s.game_.player_mbricks);      // (0 off, 1 selective, 2 all: anim/mbricks_policy.h)
    f("people_mh", s.game_.people_mh);
    f("minimap", s.game_.minimap);
    f("dev_editor", s.game_.dev_editor);          // (the world editor for a developer: settings_types.h editor_allowed)
    f("player_pos_x", s.player_.position.x);
    f("player_pos_y", s.player_.position.y);
    f("player_pos_z", s.player_.position.z);
    f("player_yaw", s.player_.yaw);
    f("player_pitch", s.player_.pitch);
}

namespace {
template <class T> void write_value(std::ostream& o, const T& v) {
    if constexpr (std::is_same_v<T, bool>)            o << (v ? 1 : 0);
    else if constexpr (std::is_same_v<T, glm::vec3>)  o << v.x << " " << v.y << " " << v.z;
    else if constexpr (std::is_enum_v<T>)             o << static_cast<int>(v);
    else                                              o << v;
}
// Returns false on a malformed value (the field is left unchanged).
template <class T> bool parse_value(const std::string& s, T& out) {
    if constexpr (std::is_same_v<T, bool>)      { out = std::stoi(s) != 0; }
    else if constexpr (std::is_same_v<T, int>)  { out = std::stoi(s); }
    else if constexpr (std::is_same_v<T, float>) {
        const float f = std::stof(s);
        if (!std::isfinite(f)) return false;   // NaN would also break the autosave change check
        out = f;
    }
    else if constexpr (std::is_same_v<T, glm::vec3>) {
        glm::vec3 v;
        if (std::sscanf(s.c_str(), "%f %f %f", &v.x, &v.y, &v.z) != 3) return false;
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return false;
        out = v;
    } else if constexpr (std::is_enum_v<T>) {
        const int m = std::stoi(s);   // only enum: TerrainBrushMode (0..ErodeSmooth = 7)
        if (m < 0 || m > 7) return false;
        out = static_cast<T>(m);
    } else {
        static_assert(sizeof(T) == 0, "settings: add a parse_value overload for this type");
    }
    return true;
}
} // namespace

void VulkanEngine::save_settings() const {
    // Test / capture runs (--frames, --screenshot, --autodemo, --scene,
    // VIBE_TEST_* hooks) pin or move the camera and tweak modes - never let
    // them overwrite the player's saved cfg (pose, toggles).
    static const bool test_run = [this] {
        for (const char* e : { "VIBE_TEST_HOLD", "VIBE_TEST_MOVE", "VIBE_TEST_WALK", "VIBE_TEST_FLIGHT", "VIBE_TEST_GROUND", "VIBE_TEST_PAN", "VIBE_TEST_SHOOTDOWN",
                               "VIBE_TEST_BOOM", "VIBE_TEST_BLAST", "VIBE_TEST_FIRE", "VIBE_TEST_CHUTE", "VIBE_TEST_SAM",
                               "VIBE_TEST_CRAWL", "VIBE_TEST_FLARE", "VIBE_TEST_STRIKE", "VIBE_TEST_ROCKS", "VIBE_TEST_AAFIRE", "VIBE_TEST_ZONE", "VIBE_TEST_EDIT", "VIBE_TEST_MENU", "VIBE_TEST_FLASHLIGHT", "VIBE_ANIMLAB" })
            if (std::getenv(e)) return true;
        return opts_.max_frames > 0 || !opts_.screenshot_path.empty() ||
               opts_.autodemo_seconds > 0.0f || opts_.scene != 0;
    }();
    if (test_run) return;
    if (simple_shading_) return;      // (the measuring mode: its settings are not the player's)
    // Write a sibling temp file and rename it over the cfg: a crash or a
    // kill mid-write (the autosave runs while playing) can no longer leave
    // a truncated cfg that silently resets every missing setting.
    const std::string tmp_path = std::string(kSettingsPath) + ".tmp";
    {
        std::ofstream f(tmp_path, std::ios::trunc);
        if (!f) {
            log::warnf("could not open %s for write", tmp_path.c_str());
            return;
        }
        f << "# Vibe settings - auto-generated; safe to edit\n";
        // The clock / weather driver overrides sun, sky, cloud and fog
        // values at run time: save the user's own ones.
        struct BaseSwap {
            VulkanEngine* e;
            explicit BaseSwap(VulkanEngine* x) : e(x) { if (e->env_->applied) e->env_swap_base(); }
            ~BaseSwap() { if (e->env_->applied) e->env_swap_base(); }
        } base_swap(const_cast<VulkanEngine*>(this));
        // A multiplayer client shows the host's weather and clock: the file keeps its own (multiplayer.cpp mp_world_swap_own)
        struct OwnWorldSwap {
            VulkanEngine* e;
            explicit OwnWorldSwap(VulkanEngine* x) : e(x) { e->mp_world_swap_own(); }
            ~OwnWorldSwap() { e->mp_world_swap_own(); }
        } own_world_swap(const_cast<VulkanEngine*>(this));
        // Away from home the engine's coordinates are those of a local chart of the planet
        // (engine/globe.h): the place is saved in home coordinates, which every start-up
        // understands (the engine re-anchors from them on the first frame).
        struct PlaceSwap {
            VulkanEngine* e; glm::vec3 keep;
            explicit PlaceSwap(VulkanEngine* x) : e(x), keep(x->player_.position) {
                const globe::Chart& c = globe::current();
                if (!c.home) {
                    const glm::dvec2 hz = globe::home_az(globe::to_planet(c, double(keep.x), double(keep.z)));
                    e->player_.position.x = float(hz.x); e->player_.position.z = float(hz.y);
                }
            }
            ~PlaceSwap() { e->player_.position = keep; }
        } place_swap(const_cast<VulkanEngine*>(this));
        f << "settings_version = " << settings_migrate::kVersion << "\n";      // (engine/settings_migrate.h)
        visit_settings(*this, [&](const char* key, const auto& v) {
            f << key << " = ";
            write_value(f, v);
            f << "\n";
        });
        // The window (engine/window_place.h): a player's is saved as it stands; a run that is not a player's writes
        // back what the file had (its window is the test's own).
        g_window_saved = Window::player_launch && window_ ? window_->placement() : winplace::read_file(kSettingsPath);
        f << winplace::write_keys(g_window_saved);
        f.flush();
        if (!f) {
            log::warnf("write to %s failed - cfg left unchanged", tmp_path.c_str());
            return;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp_path, kSettingsPath, ec);
    if (ec) {
        log::warnf("could not replace %s: %s", kSettingsPath, ec.message().c_str());
        return;
    }
    log::infof("settings saved to %s", kSettingsPath);
    g_settings_own_stamp = hot::file_stamp(kSettingsPath);
}

void VulkanEngine::load_settings() {
    if (const char* dd = std::getenv("VIBE_DUMP_DEFAULTS")) {      // VIBE_DUMP_DEFAULTS=<file>: writes what a new installation starts with (the code's defaults, before any settings file is read)
        static bool done = false;
        if (!done) {
            done = true;
            std::ofstream o(dd, std::ios::trunc);
            visit_settings(*this, [&](const char* key, const auto& v) { o << key << " = "; write_value(o, v); o << "\n"; });
            log::infof("[settings] the defaults written to %s", dd);
        }
    }
    std::ifstream f(kSettingsPath);
    if (!f) return;  // first run; defaults are fine
    std::unordered_map<std::string, std::string> kv;
    std::string line;
    while (std::getline(f, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    // Transient state that older cfgs may still carry: never restored.
    kv.erase("terrain_edit_mode");
    for (auto it = kv.begin(); it != kv.end();) it = winplace::is_key(it->first) ? kv.erase(it) : std::next(it);      // (the window's: read before the window is made, vk_engine.cpp init)
    // Defaults changed since the file was written: the new one holds (engine/settings_migrate.h)
    if (const int fv = settings_migrate::apply(kv); fv < settings_migrate::kVersion) log::infof("settings: file of version %d, now %d - changed defaults applied", fv, settings_migrate::kVersion);
    int loaded = 0;
    visit_settings(*this, [&](const char* key, auto& v) {
        auto it = kv.find(key);
        if (it == kv.end()) return;
        try {
            if (parse_value(it->second, v)) ++loaded;
            else log::warnf("settings: bad value '%s' = '%s' (kept default)", key, it->second.c_str());
        } catch (...) {
            log::warnf("settings: failed to parse '%s' = '%s'", key, it->second.c_str());
        }
        kv.erase(it);
    });
    for (const auto& [k, v] : kv) log::warnf("settings: unknown key '%s' (ignored)", k.c_str());
    // Clamp loaded values into sane ranges. A hand-edited or corrupted cfg
    // shouldn't be able to set shadow_samples = -1 and crash the renderer.
    auto clampi = [](int& v, int lo, int hi) { v = std::max(lo, std::min(hi, v)); };
    auto clampf = [](float& v, float lo, float hi) { v = std::max(lo, std::min(hi, v)); };
    // Clamp pitch above horizon — below is "night", which our shaders can't
    // currently model meaningfully (the sun would shine through the ground).
    clampf(rt_.sun_pitch_deg,    5.0f,    89.0f);
    clampf(rt_.sun_yaw_deg,    -360.0f,  360.0f);
    clampf(rt_.sun_intensity,    0.0f,   16.0f);
    clampf(rt_.ambient_strength, 0.0f,    8.0f);
    clampf(rt_.shadow_strength,  0.0f,    1.0f);
    clampi(rt_.shadow_samples,   1,      128);
    clampf(rt_.shadow_softness,  0.0f,    0.30f);
    // Player pose — guard against hand-edited cfg with NaN/over-range
    // pitch (would break view_matrix and the mouse-look clamp because
    // update_player only re-clamps if mouse_dx/dy are non-zero).
    constexpr float kPitchCap = 1.5707963f - 0.01f;
    if (!std::isfinite(player_.pitch)) player_.pitch = 0.0f;
    if (!std::isfinite(player_.yaw))   player_.yaw   = 0.0f;
    clampf(player_.pitch, -kPitchCap, kPitchCap);
    clampf(rt_.shadow_curve,     0.0f,    1.0f);
    clampi(rt_.ao_samples,       0,      128);
    clampf(rt_.ao_radius,        0.05f,  16.0f);
    clampi(rt_.gi_samples,       0,      256);
    clampi(rt_.gi_bounces,       1,        8);
    clampi(rt_.gi_shadow_max_bounce, 0,    8);
    clampf(rt_.ao_floor,         0.0f,    1.0f);
    clampf(rt_.auto_exposure_strength, 0.0f, 1.5f);
    clampf(rt_.gi_strength,      0.0f,    8.0f);
    clampf(rt_.gi_radius,        0.5f,  500.0f);
    clampf(rt_.gi_softener,      0.0f,    1.0f);
    clampf(rt_.reflection_strength, 0.0f, 1.0f);
    clampf(rt_.taa_history_blend,   0.0f, 0.98f);
    clampf(rt_.taa_spatial_strength,0.0f, 1.0f);
    clampf(rt_.bloom_strength,   0.0f,    4.0f);
    clampf(rt_.bloom_threshold,  0.0f,    8.0f);
    clampf(rt_.bloom_radius,     1.0f,  256.0f);
    clampf(rt_.spark_bloom,      0.0f,    8.0f);
    clampf(rt_.taa_jitter_strength, 0.0f, 4.0f);
    clampf(rt_.compose_sharpen_strength, 0.0f, 2.5f);
    clampf(rt_.image_contrast,           0.5f, 2.0f);
    clampf(rt_.image_brightness,         0.3f, 2.5f);
    clampf(rt_.image_gamma,              0.4f, 2.5f);
    clampf(rt_.terrain_rt_lod_distance,  50.0f, 1000.0f);
    clampf(rt_.terrain_ao_punch,         0.5f,  3.0f);
    clampi(rt_.terrain_pcss_samples_cap, 2,    32);
    clampi(rt_.terrain_gi_samples_cap,   0,    32);
    clampi(rt_.terrain_gi_bounces_cap,   1,     4);
    clampf(rt_.terrain_ao_final_strength,0.0f, 1.0f);
    clampf(rt_.terrain_rm_contrast, 0.5f, 2.5f);
    clampi(rt_.terrain_rm_prepass_div, 2, 4);
    clampi(rt_.terrain_vrs, 0, 2);
    clampi(rt_.tex_stream_budget_mb, 128, 8192);
    clampi(rt_.tex_stream_bias, -2, 4);
    clampf(rt_.terrain_rm_converge, 0.0f, 1.0f);
    clampf(rt_.terrain_rm_normal_px, 0.0f, 4.0f);
    clampi(rt_.foliage_ray_mode, 0, 2);
    clampi(rt_.water_style, 0, 2);
    // (VIBE_TERRAIN_PATCHES=0|1: the patch terrain or the march, whatever the file says)
    if (const char* e = std::getenv("VIBE_TERRAIN_PATCHES")) rt_.terrain_patches = std::atoi(e) != 0;
    if (const char* e = std::getenv("VIBE_TERRAIN_BAKE")) rt_.terrain_bake = std::atoi(e) != 0;
    // (the ground's object effects: ground_fx.cpp)
    if (const char* e = std::getenv("VIBE_NO_GROUND_PASTE"))  if (std::atoi(e) != 0) rt_.ground_paste = false;
    if (const char* e = std::getenv("VIBE_NO_GROUND_LSD"))    if (std::atoi(e) != 0) rt_.ground_lsd = false;
    if (const char* e = std::getenv("VIBE_NO_GROUND_DECALS")) if (std::atoi(e) != 0) rt_.ground_decals = false;
    if (const char* e = std::getenv("VIBE_NO_GROUND_DEBRIS")) if (std::atoi(e) != 0) rt_.ground_debris = false;
    // (VIBE_TEST_FOLIAGE=<0..4>, VIBE_TEST_SHADOWS=<0..2>: a level, whatever the file says - measurements)
    if (const char* e = std::getenv("VIBE_TEST_FOLIAGE")) apply_foliage_quality(std::atoi(e));
    if (const char* e = std::getenv("VIBE_TEST_SHADOWS")) apply_shadow_quality(std::atoi(e));
    gfx_test_hook();                    // (VIBE_TEST_GFX: gfx_quality.cpp)
    post_fx_settings_env();             // (VIBE_PFX_<KEY>: post_fx.cpp; also clamps those settings)
    clampf(rt_.tree_impostor_px, 7.0f, 64.0f);
    clampf(rt_.mesh_lod_px, 0.5f, 16.0f);
    clampf(rt_.veg_lod_bias, 0.4f, 1.5f);          // (was up to 4: above ~1 the picture no longer changed, the cost did)
    clampf(rt_.tree_draw_distance, 200.0f, 3800.0f);
    clampf(rt_.fov_horizontal_deg, 70.0f, 120.0f);
    clampf(rt_.mouse_sens, 0.2f, 4.0f);
    clampf(input_.pad_look_speed, 40.0f, 500.0f);
    clampf(input_.pad_look_ratio_y, 0.3f, 1.2f);
    clampf(input_.pad_deadzone, 0.02f, 0.5f);
    clampf(input_.pad_curve, 1.0f, 3.5f);
    clampi(input_.pad_aim_assist, 0, 3);
    clampi(game_.air_traffic, 1, 3);
    for (int i = 0; i < kActionCount; ++i) {
        clampi(input_.key[i], -1, InputBindings::kMouseBase + 7);
        clampi(input_.pad[i], -1, InputBindings::kPadRT);
    }
    for (int& c : input_.car_pad) clampi(c, -1, InputBindings::kPadRT);
    for (int& c : input_.air_pad) clampi(c, -1, InputBindings::kPadRT);
    clampf(rt_.render_scale,     0.4f,    2.5f);
    clampf(rt_.fsr_min_render_scale, 0.5f, 1.0f);
    clampi(rt_.quality_preset,  -1,         3);  // -1 = custom
    clampi(rt_.ao_mode,          0,         3);  // 0=off,1=fast,2=RTAO,3=HBAO
    clampi(rt_.spom_mode,        0,         3);  // 0 flat, 1 SPOM, 2 SSDM, 3 POM
    clampi(rt_.grass_shadow_samples, 0,      8);  // shader loop count
    clampi(terrain_brush_fbm_octaves_, 2,    9);
    clampf(terrain_brush_radius_,  0.5f,  50.0f);
    // Shadow-bake supersample: only 1 / 2 / 4 exist (anything else made the
    // per-frame "changed?" check fire forever, or a huge texture).
    rt_.terrain_bake_supersample = rt_.terrain_bake_supersample >= 4 ? 4 : (rt_.terrain_bake_supersample >= 2 ? 2 : 1);
    clampf(game_.gravity,        0.0f, 1500.0f);
    clampi(game_.cubes_per_minute, 0,    1000);
    clampf(game_.bullet_mass,    0.5f,  200.0f);
    clampf(game_.fire_rate_rps,  0.0f,  60.0f);
    clampf(game_.bullet_speed,   20.0f, 3000.0f);
    clampf(game_.spark_scale,    0.05f, 3.0f);

    log::infof("settings loaded from %s (%d keys)  textures=%d  shadows=%d/%d  gi=%d",
               kSettingsPath, loaded,
               rt_.textures_enabled ? 1 : 0,
               rt_.shadow_enabled ? 1 : 0, rt_.shadow_samples,
               rt_.gi_samples);
    rt_last_saved_   = rt_;
    rt_prev_frame_   = rt_;
    game_last_saved_ = game_;
    game_prev_frame_ = game_;
}

} // namespace vibe
