// The small plants drawn BEFORE the ground is shaded (2026-12-06, docs/ARCHITECTURE.md "Woods, third round").
//
// The ray-marched ground's shading is the dearest thing a pixel can show (its rays, its material), and
// in a wood or a meadow most of the ground's pixels end up under grass, ferns and flowers that were
// drawn AFTER it. So the small plants (world_render.cpp `draw_small_plants`: stones, scree, plants, the
// GPU-placed grass) are drawn in a pass of their own between the depth pre-pass and the terrain's hit
// pass (frame.cpp "Pass 0.1"); the depth with them is copied to scene binding 75 (`u_stop_depth`), the hit pass
// stops at it, and the ground and water draws never start on a pixel a plant covers.
// Binding 27 (the pre-pass depth: contact shadows, the water's "object under the surface") is left
// as it was - without the plants.
#pragma once

namespace plants_first {

// What VulkanEngine::render_world draws: all of the world pass (the old order), only the small plants
// (the pass of their own), or all but them (the world pass after it).
enum Phase { kAll = 0, kPlantsOnly = 1, kRest = 2 };
inline Phase g_phase = kAll;
// This frame's small plants are already in the world pass's targets (set where the pass is recorded).
inline bool g_drawn = false;

// The rule (pure; tests/test_plants_first.cpp, tag [plantsfirst]): the plants go first only where the
// hit pass exists to make use of it - the ray-marched terrain at full resolution, its split passes
// built - and something was placed to draw. `hook`: VIBE_PLANTS_FIRST (-1 not set, 0 off, 1 on).
inline bool wanted(bool setting, int hook, bool raymarch_terrain, bool terrain_lowres, bool split_ready, bool have_plants) {
    const bool on = hook >= 0 ? hook != 0 : setting;
    return on && raymarch_terrain && !terrain_lowres && split_ready && have_plants;
}

// ---- the numbers of the shaders, as plain functions (keep in step; tests [plantsfirst]) ----
// The ground's ray sets are shared in 2 x 2 quads: lane k of a quad traces rays k, k+4, k+8 .. of a set of n
// (terrain_raymarch.frag rm_shadow_quarter). How many rays that is:
inline int quarter_rays(int n, int k) { return k < n ? (n - k + 3) / 4 : 0; }
// A pixel that traces alone (its quad is not whole - rm_sun_shadow_lone) takes the quarter of its place in
// the 2 x 2, folded into the set when the set has fewer rays than lanes: never an empty quarter.
inline int lone_quarter(int n, int lane) { const int m = n < 1 ? 1 : (n > 4 ? 4 : n); return lane % m; }
// How far past a small plant the hit search still takes the ground (the objects' rule is 2 % + 0.3 m).
inline float plant_stop_t(float t_plant) { return t_plant * 1.003f + 0.04f; }

}  // namespace plants_first
