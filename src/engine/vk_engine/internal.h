#pragma once

// Implementation-private header for vk_engine's split-up .cpp files. Holds
// the shared statics — push-constant + UBO layouts, RT extension function
// pointers, the validation messenger callback, and small math/RNG helpers
// that several engine sections reach for. Outside of `src/engine/vk_engine/`
// nothing should include this file.

#include "engine/vk_engine.h"
#include "engine/log.h"
#include "engine/vk_initializers.h"

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <algorithm>

#include "engine/world_places.h"      // (the level's ground shapes in the scene constants; after the headers above: included first, min / max end up as macros in what follows)

namespace vibe {

// A level paved pad (a .col file's `pad` line, place-local) as solid boxes in `out`: from `deep` under
// `base` to its top, tiles of at most 32 m; a sloping pad gives none. Returns how many (rocket.cpp).
int paved_colliders(std::vector<collision::AABB>& out, glm::vec3 base, float x0, float z0, float x1, float z1, float h0, float h1, float deep);
// The top of the highest SLOPING pad (h0 != h1: a ramp; a level one is a box) over (x, z), -1e30 if none. The
// player's floor as the stone bridge's deck is (game_loop.cpp ground_at); the physics has it as triangles
// (world.cpp phys_stream_tick, PhysicsWorld::kStaticPaving).
template <class Pads>          // (drive_pads_: a vector of VulkanEngine::DrivePad)
inline float sloped_pad_top(const Pads& pads, float x, float z) {
    float top = -1e30f;
    for (const auto& p : pads) {
        if (std::abs(p.h1 - p.h0) <= 1e-3f || x < p.x0 || x > p.x1 || z < p.z0 || z > p.z1) continue;
        const float t = (std::clamp)((x - p.x0) / (std::max)(p.x1 - p.x0, 0.01f), 0.0f, 1.0f);
        top = (std::max)(top, p.h0 + (p.h1 - p.h0) * t);
    }
    return top;
}

// The shuttle bus's two places on the coast road (npc_world.cpp npc_set_ground gives them to the
// NPC world, which lays a stop either side of the road 12 m before and after the nearest point;
// highway_furniture.cpp leaves the guard rail, lamps and reflector posts out there).
inline constexpr glm::vec2 kBusStopHints[2] = { glm::vec2(1534.8f, -430.0f), glm::vec2(1680.0f, 760.0f) };
// ... and every place it has: those two and the one by the mine's haul road, worked out from the roads (highway_furniture.cpp).
std::vector<glm::vec2> bus_stop_hints(float water_level, glm::vec3* mine_work = nullptr);

// How tinted a pane of glass (a -3 material) is, from its colour: 0 clear (every window's
// colour, green 0.075 .. 0.085), 1 privacy glass (green 0.02 and below; rocket.cpp g_glass_t).
// glass.frag darkens what is seen through it by this (push constant grass_params.w).
inline float glass_shade(glm::vec3 tint) { return glm::clamp((0.07f - tint.g) / 0.05f, 0.0f, 1.0f); }

// ---- Validation layer toggle ----
// Debug builds: always on. Release builds: OFF by default (validation
// is far too slow for shipping), but force-enable when the env var
// VIBE_VK_VALIDATION is set to a non-empty value. This lets us run
// the normal Release exe WITH SYNC + GPU-ASSISTED validation to
// diagnose intermittent device-lost crashes that leave no signal in
// a plain Release build (validation was previously compiled out, so
// "vk_err=0" was meaningless — nothing was checking).
inline bool vk_validation_enabled() {
#ifndef NDEBUG
    return true;
#else
    static const bool v = []{
        const char* e = std::getenv("VIBE_VK_VALIDATION");
        return e != nullptr && e[0] != '\0';
    }();
    return v;
#endif
}

// Path of the autosaved settings file relative to CWD.
// VIBE_CFG=<path>: another settings file (test runs use a copy, so a game the user is playing is not disturbed).
inline const char* const kSettingsPath = std::getenv("VIBE_CFG") ? std::getenv("VIBE_CFG") : "vibe_settings.cfg";

// Pi constants used by several engine sections. Float-precision; matches the
// literal `3.14159265f` previously scattered across combat / world / helpers.
inline constexpr float kPi     = 3.14159265358979f;
inline constexpr float kHalfPi = 1.57079632679490f;
inline constexpr float kTwoPi  = 6.28318530717958f;

// Stage flags used for every vkCmdPushConstants call against pipeline_layout_.
// The PushConstants struct is consumed by the vertex, fragment, tessellation-
// control AND tessellation-evaluation stages (see init_pipeline). Same bit
// pattern was previously inlined at 16+ call sites; lifting it removes both
// the line-noise and the per-site mismatch risk.
inline constexpr VkShaderStageFlags kPushConstantStages =
    VK_SHADER_STAGE_VERTEX_BIT |
    VK_SHADER_STAGE_FRAGMENT_BIT |
    VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
    VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;

// ---- Shared push-constant + UBO layouts ----

// Per-draw push constants for the cube/cylinder raster pipeline. The depth
// pre-pass uses the same layout (depth_pipeline_'s shader ignores everything
// past mvp/model); grass.vert reads `grass_params` and ignores the rest.
// 256 bytes total — see static_assert in helpers.cpp.
struct PushConstants {
    glm::mat4 mvp        = glm::mat4(1.0f);
    glm::mat4 model      = glm::mat4(1.0f);
    // prev_view_proj × prev_model. cube.vert emits `vPrevClip` from this
    // and cube.frag turns it into a screen-space motion vector (location=1)
    // for the TAA / SVGF pass.
    glm::mat4 prev_mvp   = glm::mat4(1.0f);
    glm::vec4 color      = glm::vec4(1.0f);
    glm::vec4 emissive   = glm::vec4(0.0f);
    // x: albedo idx (-1 = none), y: normal idx (-1 = none), z: uv scale,
    // w: 0 = world-space triplanar, 1 = object-space triplanar, 2 = terrain.
    glm::vec4 tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, 0.0f);
    // Grass-only knobs (read by grass.vert):
    //   x: max draw distance (m). beyond this the vertex shader collapses
    //      the blade to a degenerate triangle so the rasteriser drops it.
    //   y: wind strength (peak side-sway in metres at the blade tip).
    //   z: time (seconds; drives the wind sin).
    //   w: unused.
    glm::vec4 grass_params = glm::vec4(80.0f, 0.04f, 0.0f, 0.0f);
};

// Per-frame scene UBO, bound at scene_desc_set binding 0.
struct SceneUBO {
    glm::vec4  sun_direction;
    glm::vec4  sun_color;
    glm::vec4  ambient;
    glm::vec4  sky_color;
    glm::ivec4 rt_flags;     // x:shadow_on, y:shadow_samples, z:ao_samples, w:frame
    glm::vec4  rt_params;    // x:shadow_softness, y:ao_radius, z:ambient_strength, w:shadow_strength
    glm::ivec4 rt_flags2;    // x:gi_samples, y:reflections_on, z:gi_bounces
    glm::vec4  rt_params2;   // x:gi_strength, y:gi_radius, z:reflection_strength, w:shadow_curve
    glm::vec4  camera_pos;   // xyz = world-space eye
    glm::vec4  rt_lod;       // x:lod_near, y:lod_far
    glm::vec4  viewport;     // x:w, y:h, z:1/w, w:1/h — used by motion-vec output
    // Muzzle flash dynamic light. Pulses for kMuzzleFlashDuration on each
    // shot; cube.frag adds a point-light contribution with an RT shadow ray
    // when intensity > 0. Off-frames have intensity = 0 (the gate).
    //   muzzle_pos.xyz   = world-space light origin
    //   muzzle_pos.w     = intensity (0 = off)
    //   muzzle_color.rgb = light color (linear)
    //   muzzle_color.w   = falloff radius (m); contribution drops to ~0 past it
    glm::vec4  muzzle_pos;
    glm::vec4  muzzle_color;
    // Terrain-only shader knobs (raster path with tex_params.w==2):
    //   x: atmospheric fog strength (0=off, 1=full)
    //   y: half-Lambert wrap amount (0=hard Lambert, 1=full wrap)
    //   z: detail-texture brightness (multiplier on the layer base)
    //   w: shadow softness scale — multiplies global shadow softness
    //      for terrain pixels, lets the user reduce PCSS dither
    //      without affecting brush/dyn shadow softness.
    glm::vec4  terrain_params;
    // Per-layer height transitions (start..end smoothstep widths):
    //   x..y: sand → grass (default 4..12)
    //   z..w: grass → dirt (default 28..42)
    glm::vec4  terrain_h_low;
    //   x..y: dirt → rock (default 58..80)
    //   z..w: rock → snow (default 95..120)
    glm::vec4  terrain_h_high;
    // Grass shader knobs (read by grass.vert / grass.frag):
    //   x: height_scale (multiplies per-blade Y, 0.3..2.0)
    //   y: alpha_cutoff (side-taper discard, 0..0.6)
    //   z: slope_n_min  (blade fades to 0 below this stored n.y)
    //   w: distance_density (0..1, 0 = uniform, 1 = strong far falloff)
    glm::vec4  grass_extra;
    // More grass knobs:
    //   x: alt_min (blade fades to 0 below this world Y)
    //   y: alt_max (blade fades to 0 above this world Y)
    //   z, w: unused
    glm::vec4  grass_extra2;
    // Sun shadow map's view-projection matrix. Grass.vert transforms its
    // world position into light-clip space and samples binding 7 (a
    // sampler2DShadow) for sun visibility. Computed each frame in
    // update_scene_ubo from sun_pitch/sun_yaw + the player position;
    // texel-grid-snapped so distant edges don't crawl as the camera moves.
    glm::mat4  light_vp;
    // Misc terrain knobs:
    //   x: shading contrast — power exponent on n_dot_l for terrain.
    //      1.0 = pure Lambert (default), 2..6 sharpens the lit/shadow
    //      transition by darkening grazing-angle areas.
    //   y: shadow_near_mult, z: gi_softener, w: gi_debug_viz flag.
    glm::vec4  terrain_extra;
    // Ocean / water plane.
    //   water_params.x = enabled (0/1)
    //   water_params.y = water level (world Y)
    //   water_params.z = wave strength (height of bump pattern, m)
    //   water_params.w = animation time (seconds, drives wave scroll)
    //   water_color.rgb = deep-water tint
    glm::vec4  water_params;
    glm::vec4  water_color;
    // Shallow-water colour (used near shores). Linear gradient from
    // this toward water_color over `water_shore.x` metres of depth,
    // with `water_shore.y` strength of FBM noise so the shore line
    // isn't perfectly geometric. .w slot reserved.
    glm::vec4  water_color_shallow;
    //   x: shore blend distance (m of water depth where shallow→deep)
    //   y: shore noise strength (0..1, perturbs the depth in shore band)
    //   z: TLAS reflection flag (0/1) — RT cubes / castle into water
    //   w: water transparency (0..1)
    glm::vec4  water_shore;
    // Shore-foam band overlay (rendered AFTER fresnel mix so it shows
    // through the reflection too):
    //   rgb = foam tint (typically pale blue-white)
    //   a   = strength (0 disables; 1 = full tint at depth=0)
    glm::vec4  water_foam_color;
    //   x   = band width in metres of NOISE-FREE depth (0.6 ≈ surf line)
    //   y/z/w spare
    glm::vec4  water_foam_params;
    // Volumetric ground-fog band:
    //   x: y_start (world Y where fog density starts)
    //   y: y_top   (world Y where fog density falls to zero)
    //   z: noise strength (0..1, FBM modulation on density)
    //   w: unused
    glm::vec4  fog_band;
    // Raymarched-terrain RT tuning, exposed as sliders so the user can
    // trade visual fidelity vs perf without recompiling. Each value is
    // the per-pixel cap applied INSIDE the terrain shader (cube.frag
    // continues to honour the global rt_flags / rt_params sliders for
    // its own RT work).
    //   x: terrain_pcss_samples_cap   — max PCSS shadow rays per terrain pixel
    //   y: terrain_gi_samples_cap     — max GI primary rays per terrain pixel
    //   z: terrain_ao_final_strength  — strength of final-colour AO multiplier
    //                                   (0 = no extra AO darkening; 1 = full)
    //   w: terrain_gi_bounces_cap     — max bounces in terrain GI loop
    glm::vec4  terrain_rt_extra;
    // Grass appearance — exposed via UI sliders.
    //   grass_color_top.rgb       = blade tip colour (lit, sunward)
    //   grass_color_top.w         = raymarched grass density (0..1, per-cell skip)
    //   grass_color_bottom.rgb    = blade base colour (shadowed, near ground)
    //   grass_color_bottom.w      = blade-base AO floor (0..1; 0=full dark base,
    //                               1=no AO darkening between base and tip)
    //   grass_color_ground.rgb    = CLOSE ground tint where grass is eligible
    //   grass_color_ground.w      = ground tint strength (0..1; 0=no tint,
    //                               1=full green-mat replaces rock/sand)
    //   grass_color_ground_far.rgb = FAR ground tint. Blends 0..1 from
    //                               grass_color_ground at grass_cutoff_soft_dist
    //                               to here at grass_raymarch_distance, in both
    //                               the terrain shader and the grass shader's
    //                               distance fade target.
    //   grass_color_ground_far.w  = unused.
    glm::vec4  grass_color_top;
    glm::vec4  grass_color_bottom;
    glm::vec4  grass_color_ground;
    glm::vec4  grass_color_ground_far;
    // Fake grass-cast shadows on the raymarched terrain.
    //   x: strength (0 = off, 1 = full shadow under dense grass cells)
    //   y: sample count (0..8, more = smoother but slower)
    //   z: max sample distance (m, controls shadow reach along sun XZ)
    //   w: unused
    glm::vec4  grass_shadow_params;
    // Shoreline grass tint. Blades within a few metres of water level
    // get drier/browner — reads as dry sandy grass at the beach,
    // fading back to the slider greens further uphill. ~13 ALU/pixel
    // in grass_raymarch.frag, no texture taps.
    //   grass_shore_color.rgb = tint colour
    //   grass_shore_color.w   = strength (0 = disabled, 1 = full mix)
    //   grass_shore_params.x  = fade distance in metres (height above
    //                            water level where the tint hits zero)
    //   grass_shore_params.yzw = unused
    glm::vec4  grass_shore_color;
    glm::vec4  grass_shore_params;
    // Shoreline TERRAIN tint — same shape as grass_shore_*, but
    // applied to the bare terrain `col` in terrain_raymarch.frag's
    // getMaterial. Lets the beach read as sand/wet-rock without
    // depending on slope detection alone.
    //   terrain_shore_color.rgb = tint colour
    //   terrain_shore_color.w   = strength (0 = disabled, 1 = full mix)
    //   terrain_shore_params.x  = fade distance (m above water level)
    //   terrain_shore_params.yzw = unused
    glm::vec4  terrain_shore_color;
    glm::vec4  terrain_shore_params;
    // Distance fog — standard exponential² atmospheric depth fog,
    // applied as final-step mix in cube/terrain/grass shaders.
    //   distance_fog_color.rgb   = fog tint (linear RGB)
    //   distance_fog_color.w     = master strength (0 = disabled)
    //   distance_fog_params.x    = density (per metre, exp² falloff)
    //   distance_fog_params.y    = start distance in metres (no fog before this)
    //   distance_fog_params.z    = height-falloff top (m); 0 disables height fog
    //   distance_fog_params.w    = max fog amount (0..1; clamp on the mix weight)
    glm::vec4  distance_fog_color;
    glm::vec4  distance_fog_params;
    // GENERAL terrain shore tint — applied to BARE terrain near water
    // (where grass eligibility is 0). Companion to terrain_shore_*
    // which now only tints the GRASS-area ground at shore.
    //   terrain_shore_general_color.rgb = tint colour
    //   terrain_shore_general_color.w   = strength (0 disables)
    //   terrain_shore_general_params.x  = fade distance (m above water)
    glm::vec4  terrain_shore_general_color;
    glm::vec4  terrain_shore_general_params;
    // Bare-shore SAND base colour used by the raymarched terrain's
    // beach blend. Was hardcoded (0.50, 0.45, 0.35) inside the
    // shader; now slider-driven so the user can tune the wet-sand /
    // dry-sand / coral hue without rebuilding shaders.
    //   terrain_sand_color.rgb = sand colour
    //   terrain_sand_color.w   = reserved
    glm::vec4  terrain_sand_color;
    // River water style extras (only consumed when water_style >= 1).
    //   .x = flow direction angle (radians; 0 = +X)
    //   .y = animation time speed multiplier (1 = engine default)
    //   .z = detail scale (multiplier on the 20× UV constant inside
    //        pm_flowing_normal; >1 = denser ripples, <1 = bigger swells)
    //   .w = foam contrast (0 = no foam, 1 = engine default, 2 = strong)
    glm::vec4  water_river_extra;
    // Underwater extinction colour for the river style. rgb is the
    // per-channel absorption coefficient (red attenuates fastest by
    // default), .w is density scale (1 = engine default).
    glm::vec4  water_river_extinct;
    // ReSTIR GI runtime knobs (session 3+ in docs/restir_plan.md).
    //   .x = enabled (0/1) — gates the temporal reservoir read in cube.frag
    //   .y = M_max (sample-count cap; default 32). Higher = more lag but
    //        less noise on stable surfaces.
    //   .z = disocclusion normal-dot threshold (default 0.8 ≈ 36° max angle)
    //   .w = reserved
    glm::vec4  restir_params;
    // SPOM (silhouette parallax occlusion mapping) tuning.
    //   .x = strength multiplier on the per-pixel height scale.
    //        1.0 = engine default (~4 cm peak-to-trough), 0 = disabled
    //        (effectively flat textures). Only affects the active SPOM
    //        materials (currently castle wall bricks; floors are
    //        excluded — see #198).
    //   .yzw = reserved
    glm::vec4  spom_params;
    // Reserved (was the unsafe single camera-local max — see
    // terrainMaxHeight() comment). Kept for layout stability.
    glm::vec4  terrain_local_info;
    // Per-cell maximum-height hi-Z grid for the terrain raymarcher.
    // 32×32 cells over the 2048 m world (64 m per cell), each holding
    // max(terrain height in cell) + safety margin. Baked once at
    // level load from terrain_data_.heights. The marcher samples the
    // cell at its current XZ each step: if a rising ray is above the
    // cell's max it skips ~1 cell forward and re-checks (never
    // declares sky — the NEXT cell is re-evaluated, so a distant
    // taller peak is never missed). 1024 floats packed 4-per-vec4.
    glm::vec4  terrain_max_grid[256];
    // Runtime knobs added later. Appended at the very END of the UBO
    // so the (large) terrain_max_grid array indexing in shaders stays
    // unchanged.
    //   .x = rocky-grass vertex displacement amplitude (m)
    //   .y = rocky displacement smoothing mip-bias (0 = crisp, +2 = blurred)
    //   .z = per-pixel POM far-fade distance (m)
    //   .w = reserved
    glm::vec4  terrain_disp_params;
    // Anti-tile sampling on terrain ground (cube.frag is_terrain block).
    //   .x = master toggle (0 / 1)
    //   .y = blend strength of the rotated sample (0..1)
    //   .zw = reserved
    glm::vec4  terrain_antitile_params;
    // Grass-cast shadow on rasterised terrain (cube.frag is_terrain),
    // sampled along the sun XZ direction through the grass mask
    // (binding 13). Separate from grass_shadow_params (raymarched
    // terrain only).
    //   .x = strength (0 = off, 1 = full dark under dense grass)
    //   .y = sample count along sun XZ (1..8)
    //   .z = max walk distance (m)
    //   .w = master toggle (0 / 1) -- shader fast-exits when 0 even if
    //        strength was left non-zero, to keep the toggle deterministic.
    glm::vec4  grass_shadow_on_terrain_params;
    // Side-lit grass shading (grass.frag / grass_raymarch.frag).
    //   .x = strength (0 = engine default flat shading, 1 = full wrap)
    //   .y = master toggle (0 / 1)
    //   .zw = reserved
    glm::vec4  grass_side_lit_params;
    // Voxel building (Session B) — lets cube.frag's inline-RT shadow + GI
    // rays intersect the brickmap voxel shape analytically (one shape for
    // now; no AABB BLAS — the DDA *is* the intersection, so a HW BVH over a
    // single box would add cost without benefit). Brick atlas + directory
    // live at scene bindings 24 / 25.
    //   voxel_origin.xyz = shape origin in world space, .w = enabled (0/1)
    //   voxel_dims.xyz   = shape extent in world meters, .w = voxel size (m)
    //   voxel_grid.xyz   = brick grid dims (float), .w = brick size (m)
    glm::vec4  voxel_origin;
    glm::vec4  voxel_dims;
    glm::vec4  voxel_grid;
    // Castle road polyline for the terrain shader (cube.frag is_terrain).
    //   road_info.x = point count (0 = no road), .y = paved half-width (m),
    //   .z = verge width (m), .w = reserved.
    //   road_pts[i].xyz = centreline point (world), .w = 0.
    glm::vec4  road_info;
    glm::vec4  road_bbox;      // xz min (xy), xz max (zw) incl. verge
    glm::vec4  road_pts[64];
    // Raymarched-grass params for the terrain blade-shadow march in
    // cube.frag: .x blade height scale, .y wind, .z time (s), .w density.
    glm::vec4  grass_rm_params;
    // .x slope_max (grass eligibility), .y shadow on (0/1), .z strength.
    glm::vec4  grass_rm_params2;
    // Clutter (flowers / ferns / small rocks) sun-shadow light VP; [3].w = 0
    // when the map is not rendered this frame. Read by terrain_raymarch.frag.
    glm::mat4  clutter_vp;
    // Physical sky for raymarched terrain / water reflections + GI misses:
    // x = sky_mode active (sky-view LUT bound at scene binding 30),
    // y = atmosphere radiance scale (intensity * pi; times sun colour).
    glm::vec4  atmo_params;
    // Two nearest road lanterns: xyz position, w = intensity (0 by day).
    // Read by deferred_lighting.frag and terrain_raymarch.frag.
    glm::vec4  lamp_lights[24];     // (lamp_info.y = slots in use)
    // Raymarched terrain palette: dry.rgb + green amount, green.rgb + red
    // sand amount, red sand.rgb + patch scale, rock.rgb + saturation.
    glm::vec4  rm_ground_dry;
    glm::vec4  rm_ground_green;
    glm::vec4  rm_red_sand;
    glm::vec4  rm_rock;
    // Bomb craters (mud material): xyz centre, w bowl radius; crater_info.x = count.
    glm::vec4  craters[24];
    glm::vec4  crater_info;
    // Splash ring waves on the water (water_fx.cpp): xy = world xz,
    // z = age (s), w = amplitude (m); ripple_info.x = count.
    glm::vec4  ripples[16];
    glm::vec4  ripple_info;
    // Short-lived glow lights (AA muzzle flashes + tracer rounds), picked
    // per frame in update_scene_ubo; count in ripple_info.w.
    glm::vec4  fx_lights[8];
    glm::vec4  fx_light_col[8];
    // Hand flashlight (flashlight.cpp): lens position + range, beam
    // direction + cos(outer), colour + cos(inner).
    glm::vec4  flash_pos;
    glm::vec4  flash_dir;
    glm::vec4  flash_col;
    glm::mat4  flash_vp;     // flashlight shadow map of the small plants (zero = off)
    glm::vec4  lamp_info;    // x = bit mask of lanterns with a small-plant shadow map
    glm::vec4  cloud_a;      // cloud layer: coverage, size, base altitude, tallest (clouds.comp params)
    glm::vec4  cloud_b;      // xy = wind offset of the weather field (m), z = density
    glm::vec4  footprints[32];   // prints in the snow (environment.cpp update_footprints): xz, heading, depth
    glm::vec4  season;           // how much of each season shows: x spring, y summer, z autumn, w winter
    glm::mat4  globe_frame;      // the globe: the current chart (engine/globe.h; scene_ubo.glsl)
    glm::vec4  globe_info;
    glm::ivec4 globe_cell[12];
    glm::vec4  globe_frac[12];
    glm::vec4  rm_perf;          // raymarched terrain, speed settings (scene_ubo.glsl)
    glm::vec4  site_ground;      // the site in sight: centre in this chart, flag (scene_ubo.glsl)
    glm::vec4  site_shape;       // ... and the shape of its ground
    glm::vec4  sea_org;          // the sea's wave field: local origin + per-octave constants (scene_ubo.glsl)
    glm::vec4  sea_a[5];
    glm::vec4  sea_b[5];
    glm::vec4  shelter_a[4];     // the roofed boxes nearest the camera (scene_ubo.glsl scene_sheltered)
    glm::vec4  shelter_b[4];
    glm::vec4  hw_info;          // the highways' field (highway_field.cpp; shaders: rm_highway)
    glm::vec4  hw_bbox;
    glm::vec4  ring_info;        // home's flat formula from another chart (engine/globe.h Ring; shaders: rm_ring*)
    glm::vec4  ring_h0;
    glm::vec4  ring_j;
    glm::vec4  ring_cell[24];
    glm::vec4  grass_cam;        // the grass's blade lattice at the camera (grass_raymarch.frag map)
    glm::mat4  ray_mat;          // screen -> view ray, camera at the origin (scene_ubo.glsl scene_ray)
    glm::vec4  wm_cache;         // the world's slow fields as textures, near and far (wm_cache.cpp; shaders: rm_world_vr)
    glm::vec4  wm_cache1;
    glm::vec4  car_press[4];     // cars pressing the grass down (scene_ubo.glsl car_press)
    glm::vec4  car_snow[16];     // the snow each car still carries (jeep.cpp jeep_snow_fill; scene_ubo.glsl car_snow)
    glm::vec4  flower_field[4];  // the flowering meadow's fields (flower_fields_; scene_ubo.glsl flower_field)
    glm::vec4  hw_jn[12];        // where side roads leave a highway, 4 a junction (highway.h kJnMax) (highway_field.cpp hw_junction_scene; scene_ubo.glsl hw_jn)
    glm::ivec4 lp_flags;         // the lighting ports (light_port.cpp; scene_ubo.glsl lp_*)
    glm::vec4  lp_params;
    glm::mat4  lp_vp;
    glm::vec4  water_wind;       // the wind on the water: dir xy, m/s, swell scale (environment.cpp; scene_ubo.glsl water_wind)
    glm::vec4  water_swell;      // x = the water surface at the eye about the level (water_fx.cpp water_swell_height)
    glm::vec4  river_piers[64];   // the piers and stones standing in the water: x z, width, top (water_fx.cpp river_piers, kRiverPiers; scene_ubo.glsl river_piers)
    glm::vec4  river_piers_u[16];
    glm::vec4  fall_mist[8];      // the waterfalls' feet near the eye: xyz the pool's surface at the foot, w the fall's half width (water_fx.cpp fall_mist_fill; froxel_fog.comp)
    glm::vec4  fall_mist_s[2];    // ... how strongly each mists (0: none), four a vec4 // ... the current at each (m/s), four a vec4: its standing waves' length and height (water_relief.glsl)
    glm::vec4  stream_info;      // the stream (engine/water_course.h; scene_ubo.glsl stream_*)
    glm::vec4  stream_box[16];
    glm::vec4  stream_pts[128];
    glm::vec4  water_body;       // the player's body middle (scatter.vert: lilies part round it; scene_ubo.glsl water_body)
    glm::vec4  water_fft;        // the wind sea's cascades (water_sim.cpp water_sim_fill; scene_ubo.glsl water_fft)
    glm::vec4  water_fft_L;
    glm::vec4  water_rip;
    glm::vec4  water_flags;
    glm::vec4  water_sun;        // x: the sun's disc seen through the cloud deck (glints, caustics; water_sim.cpp)
    glm::vec4  water_sw;         // the shallow-water solver's window: corner x z, size (m), 1 = on (water_solver.cpp; scene_ubo.glsl water_sw)
    glm::vec4  water_sw2;        // x 1 = foam particles on
    glm::vec4  water_wet;        // materials at the water: switches, growth rate, band heights (water_wet.cpp; scene_ubo.glsl water_wet)
    glm::vec4  water_grid;       // the sea's projected grid, foam lift, lamp glint, in-water fog light (water_wet.cpp)
    glm::vec4  car_flex;         // the driven car's live twist and bend (jeep.cpp jeep_flex_fill; scene_ubo.glsl car_flex)
    glm::vec4  weather;          // weather on surfaces: film, air drying, puddle level, runoff (engine/weather_surface.h; descriptors.cpp)
    glm::vec4  weather_b;        // sun drying, drops on glass, temperature (C), rain now
    glm::vec4  weather_c;        // the shelter map: corner x z, size (m; 0 = none), base y (weather_shelter.cpp)
    places::GpuStamps stamps;    // the level's ground shapes (engine/world_places.h; scene_ubo.glsl stamp_*)
    glm::vec4  people_info;      // x: how many of people_blob are set
    glm::vec4  people_blob[32];  // where people stand, nearest the camera first: feet xyz, the shade's reach (deferred_lighting.frag PEOPLE-2)
};
// Materials at the water and the sea's surface switches (water_wet.cpp): fills water_wet / water_grid.
void water_wet_fill(SceneUBO& d);
const glm::vec4* hw_junction_scene();      // (highway_field.cpp: four vec4 a junction, highway::kJnMax of them, in the chart's coordinates)
// The wind sea's height (m about the level) from the FFT cascades read back from the GPU, and the
// bound of it the shader's hit search uses (water_sim.cpp; the CPU twin of water_waves.glsl).
float water_fft_height(float x, float z);
float water_fft_bound();
// The cascades' slope / fold / height picture and its sampler (deferred_lighting.cpp binding 29:
// the reflected caustics); null before water_sim.cpp made them.
void water_sim_grad_view(VkImageView& view, VkSampler& sampler);
// The water's level under the datum rt_.water_level at (x, z) (<= 0; water_fx.cpp, the twin of
// shaders/water_level.glsl): the open sea 1 m under it, the river falling to it down its course.
float water_level_off(float x, float z);
void  water_set_tide(float t);      // the sea's tide over its level (m; water_fx.cpp THE TIDE)
float water_tide();
// The piers standing in the river, for the foam behind them (water_fx.cpp; scene_ubo.glsl river_piers).
void river_piers_clear();
// top: the height of its top (1e5 = unknown, a wall standing out of the water); a stone whose top lies
// under the water is a round stone in the solver's bed and a hump in the stream's surface (river_piers w).
void river_pier_add(glm::vec2 p, float half_width, float top = 1e5f);
// The boulders standing in the water (scatter.cpp adds them; their boxes near a place, for a walker: props.cpp).
void water_boulder_add(glm::vec2 p, float ground, float r);
void water_boulder_colliders(glm::vec3 c, float reach, std::vector<collision::AABB>& out);
void river_piers_stone_bridge(glm::vec3 a, glm::vec3 b, const std::function<float(float, float)>& ground, float water_level);
int  fall_mist_fill(glm::vec4* pos8, glm::vec4* str2, glm::vec3 eye, float water_level);      // (the waterfalls' feet near the eye: froxel_fog.comp's mist)
constexpr int kRiverPiers = 64;      // (SceneUBO::river_piers; scene_ubo.glsl)
int  river_piers_fill(glm::vec4* out, glm::vec4* out_u, glm::vec3 eye, float water_level);      // (out_u: the current at each, four a vec4)
// The same piers, rocks and boulders as raised bed for the shallow-water solver (water_fx.cpp;
// water_solver.cpp): x z, radius, w = the centre's height of a round stone, or >= 5e4 for a wall
// (a pier, a rock standing out of the water). Those within `reach` of c; returns a signature that
// changes when the list does.
uint64_t water_bed_obstacles(glm::vec2 c, float reach, std::vector<glm::vec4>& out);
// The open sea's weight at (x, z) (0 inland, 1 out at sea; water_fx.cpp - the shader's wt_sea_k).
float water_sea_weight(float x, float z);
// The surf's height over the sea's level at (x, z) for the bed z0 over that level and its slope
// (water_fx.cpp, the CPU twin of shaders/water_surf.glsl su_at); brk (may be null): how hard a
// front breaks there now, 0..1 (the spray off the breakers, water_spray.cpp).
float surf_eta(float x, float z, float z0, float beta, float t, float W, glm::vec2 drift, float* brk);
// The lighting ports' per-frame numbers that passes other than the scene block need (light_port.cpp).
struct LightPortFrame {
    float cache_scale = 1.0f;    // this frame's scale of the bounce-light caches (< 1: the sky's light dropped suddenly)
};
const LightPortFrame& light_port_frame();
// Lamps beyond the scene block's 24 slots, this frame (position, intensity): update_scene_ubo
// hands them over, light_port_fill puts them in the lamp list.
void light_port_extra_lamps(const glm::vec4* lamps, size_t n);
// More of them, added to those (white: the ceiling lamp of a room - neutral white, not the warm glow of a lantern).
void light_port_add_lamps(const glm::vec4* lamps, size_t n, bool white);
// Which of the scene block's slots hold the ceiling lamp of a room this frame (bit k = slot k).
void light_port_white_slots(uint32_t mask);
// Is the lamp list in use (the setting, or VIBE_LP_LAMP_PICK)?
bool light_port_pick_on(bool setting);
// The lamp list's buffer (deferred pass binding 26; made on first use) and its release.
VkBuffer light_port_lamp_buffer(VmaAllocator a);
void light_port_destroy(VmaAllocator a);
// Last frame's lit picture for the screen march (deferred pass binding 28; null until one was
// kept) and the copy that keeps it (end of the deferred pass; src in TRANSFER_SRC layout).
VkImageView light_port_prev_lit();
void light_port_copy_lit(VkCommandBuffer cmd, VkDevice dev, VmaAllocator a, VkImage src, VkExtent2D ext, VkFormat fmt);

// The notice while background pipelines compile (loader_screen.cpp; from vkpipe::compile_status):
// what is happening, n of m, which one, the estimated time left; fades out when done. Call
// between ImGui::NewFrame and ImGui::Render.
void draw_compile_notice();

// ---- KHR ray tracing entry points ----
//
// Not exported by vulkan-1.lib; loaded once at device-create time and
// shared across rt.cpp / world.cpp / pipeline.cpp via this struct. The
// definition lives in helpers.cpp.
struct RtFuncs {
    PFN_vkCreateAccelerationStructureKHR create_as = nullptr;
    PFN_vkDestroyAccelerationStructureKHR destroy_as = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR cmd_build_as = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR get_as_device_addr = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR get_as_build_sizes = nullptr;
    PFN_vkCmdWriteAccelerationStructuresPropertiesKHR cmd_write_as_props = nullptr;
    PFN_vkCmdCopyAccelerationStructureKHR cmd_copy_as = nullptr;
    // VK_KHR_ray_tracing_position_fetch is on (setup.cpp): every BLAS is built with
    // ALLOW_DATA_ACCESS (blas_data_access_flag) and the deferred pass reads a hit triangle's
    // corners for its true normal (light_port.cpp).
    bool pos_fetch = false;
};
extern RtFuncs g_rt;
// The extra BLAS build flag position fetch needs (0 when it is off).
inline VkBuildAccelerationStructureFlagsKHR blas_data_access_flag() {
    return g_rt.pos_fetch ? VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DATA_ACCESS_BIT_KHR : 0u;
}
void load_rt_functions(VkDevice device);

// Validation messenger callback — increments g_validation_warning_count /
// g_validation_error_count from vk_engine.h and forwards the message to the
// engine logger.
VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void*);

// ---- Geometry / animation helpers ----

// Spark "temperature" gradient. t ∈ [0, 1], 0 = cooled / dim ember,
// 1 = freshly emitted yellow-white.
glm::vec3 spark_blackbody(float t);

// Rotate the local +Y axis to point along `dir`, then translate to `pos`.
// Used by projectile + spark trail rendering to align the cylinder mesh
// to its current velocity vector.
glm::mat4 align_local_y_to(glm::vec3 pos, glm::vec3 dir);

// Quaternion-only counterpart of align_local_y_to — used at Jolt body
// spawn time where the engine needs an orientation, not a full transform.
glm::quat align_local_y_to_quat(glm::vec3 dir);

// Compute the world-space AABB of an axis-aligned local box (half-extents
// `he`, centred at the local origin) under a rigid/non-shearing transform
// `m`. Closed-form alternative to the 8-corner loop: extent = |R| * he
// where R is the rotation/scale 3x3 — saves ~120 mul + 24 min/max per call
// and is exact for any rotation-and-scale transform (which is everything
// Jolt produces for rigid bodies).
inline void world_aabb_of_box(const glm::mat4& m, const glm::vec3& he,
                              glm::vec3& out_min, glm::vec3& out_max) {
    const glm::mat3 R(m);
    const glm::vec3 ext = glm::abs(R[0]) * he.x +
                          glm::abs(R[1]) * he.y +
                          glm::abs(R[2]) * he.z;
    const glm::vec3 ctr(m[3]);
    out_min = ctr - ext;
    out_max = ctr + ext;
}

// Smoothstep-ish curve for viewmodel recoil offset given how much of the
// recoil-stroke duration has already elapsed.
float recoil_kick(float t_remaining, float duration, float stroke);

// ---- Deterministic RNG used for box / spark spawns ----
uint32_t xorshift32(uint32_t& s);
float    frand(uint32_t& s);
float    frand_range(uint32_t& s, float a, float b);

// ---- Buffer / acceleration-structure address lookups ----
VkDeviceAddress buffer_device_address(VkDevice device, VkBuffer buffer);
// Acceleration-structure scratch memory must start on a multiple of the
// GPU's scratch alignment (AMD: a fault / device lost when it does not).
// Scratch buffers are made kAsScratchPad bytes larger and the address rounded up.
constexpr VkDeviceSize kAsScratchPad = 256;
inline VkDeviceAddress scratch_device_address(VkDevice device, VkBuffer buffer) {
    return (buffer_device_address(device, buffer) + (kAsScratchPad - 1)) & ~VkDeviceAddress(kAsScratchPad - 1);
}
VkDeviceAddress as_device_address(VkDevice device, VkAccelerationStructureKHR as);
// VIBE_CHECK_TLAS=1: the live acceleration structures' addresses are kept (helpers.cpp) and
// rebuild_tlas checks every instance against them (rt.cpp).
bool as_check_enabled();
bool as_address_live(VkDeviceAddress a, uint64_t frame);      // (also notes the frame it was referred to in)
void as_check_idle();      // (the device is idle - shutdown: what is destroyed after it is in use nowhere)

// ---- Descriptor wiring ----
//
// Writes the scene desc set's bindings 0–5 (UBO, TLAS, materials, albedo[N],
// normal[N], prev_transforms). Called once after init_rt(); buffer/TLAS/view
// handles are stable for the life of the engine.
void write_scene_descriptors_once(
    VkDevice device, VkDescriptorSet set,
    VkBuffer ubo, VkAccelerationStructureKHR tlas, VkBuffer materials,
    VkBuffer prev_transforms,
    const VkImageView* albedo_views, const VkImageView* normal_views,
    uint32_t tex_count, VkSampler tex_sampler,
    const VkImageView* spom_height_views, uint32_t spom_count,
    VkImageView grass_mask_view,
    VkImageView fog_wisp_view,
    VkBuffer reservoir_prev,
    VkBuffer reservoir_cur);

// Hash + value noise shared by the terrain sculpt / texture bakes.
inline float fbm_hash(float x, float y) {
    float n = std::sin(x * 12.9898f + y * 78.233f) * 43758.5453f;
    return n - std::floor(n);
}
inline float fbm_noise2(float x, float y) {
    float ix = std::floor(x), iy = std::floor(y);
    float fx = x - ix,        fy = y - iy;
    float a = fbm_hash(ix,        iy);
    float b = fbm_hash(ix + 1.0f, iy);
    float c = fbm_hash(ix,        iy + 1.0f);
    float d = fbm_hash(ix + 1.0f, iy + 1.0f);
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);
    return (a * (1 - ux) + b * ux) * (1 - uy) +
           (c * (1 - ux) + d * ux) * uy;
}

// Hash + value-noise with analytical derivatives, matching the
// `noised()` GLSL helper in terrain_raymarch.frag. The brush's
// "FBM erosion" mode uses this so a stroke's high-frequency detail
// matches the procedural raymarched terrain in character.
} // namespace vibe
