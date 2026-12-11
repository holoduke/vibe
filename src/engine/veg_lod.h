// Trees and bushes: which detail level, and how one hands over to the next (2026-12-03).
//
// The numbers of shaders/veg_cull.comp as plain functions - the shader has the same lines (keep
// them in step); the CPU uses these for the shape a shadow ray meets (vegetation.cpp
// collect_veg_rt_instances), for the streamed woods' thinning (veg_stream.cpp) and for the
// VIBE_LOG_VEGLOD count. Tests: tests/test_veg_lod.cpp, tag [veglod].
//
// THE CHAIN, by a tree's size on the screen (pixels of its bounding radius, in the output
// picture; so the field of view and the resolution are in it):
//   whole tree -> thinned tree (continuous: branches and leaf cards go one by one, the leaves
//   that stay are drawn larger; four index ranges of the same mesh) -> its baked card (64 views
//   with depth and normals) -> the far wood (a share of the trees, each card drawn larger) ->
//   the ground in the woods' colour (terrain_rm_main_light.glsl).
// EVERY HAND-OVER IS A BLEND, never a switch:
//   * thinning: each element grows from nothing (veg.vert), nothing to blend;
//   * mesh <-> card: both are drawn over a band of sizes and share the pixels by a dither that
//     the temporal filter resolves (card_blend);
//   * a tree that the distance leaves out (the wood thins) is taken out by the same kind of
//     dither, over a band of ITS OWN distance (presence_*): no cell of trees comes or goes at once.
// Where a level is a STATE (the shape in the ray-tracing scene, a streamed cell's level) it has
// hysteresis: it only changes once the measure is well past the border (detail_bucket_hyst).
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace vibe::veglod {

inline float saturate(float x) { return std::clamp(x, 0.0f, 1.0f); }
inline float smoothstep(float a, float b, float x) { const float t = saturate((x - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
inline float fract(float x) { return x - std::floor(x); }

// ---- size on the screen -------------------------------------------------------------------
// Pixels per radian of the OUTPUT picture (vertical field of view 80 degrees unless given).
inline float pixels_per_radian(float out_height_px, float fov_y_rad = 1.3962634f) { return out_height_px / (2.0f * std::tan(fov_y_rad * 0.5f)); }
// A tree's own number (its wind phase) spreads the borders: neighbours never change together.
inline float inst_dither(float phase) { return fract(phase * 2.7182818f) * 0.25f + 0.88f; }
// `scale`: pixels per radian x the detail setting x the render-scale factor (vegetation.cpp).
inline float screen_px(float radius_m, float dist_m, float scale, float phase) { return radius_m / std::max(dist_m, 0.1f) * scale * inst_dither(phase); }

// ---- the thinned tree ---------------------------------------------------------------------
// The share of a tree's branches / leaf cards that is drawn. `tri_px`: at most that many
// triangles per pixel of the crown's disc (0: no such limit); `full_tris`: the whole mesh.
inline float tree_detail(float px, bool bush, float tri_px, float full_tris) {
    float detail = std::clamp(std::pow(px / (bush ? 25.0f : 60.0f), 1.4f), 0.03f, 1.0f);
    if (tri_px > 0.0f) detail = std::min(detail, std::max(tri_px * 3.14159f * px * px / std::max(full_tris, 1.0f), 0.03f));
    return detail;
}
constexpr int   kMeshLevels = 4;                         // index ranges of a tree's mesh
constexpr int   kCardLevel = 4;                          // the baked card
constexpr float kBucketDetail[kMeshLevels - 1] = { 0.5f, 0.22f, 0.09f };
inline int detail_bucket(float detail) {
    for (int k = 0; k < kMeshLevels - 1; ++k) if (detail > kBucketDetail[k]) return k;
    return kMeshLevels - 1;
}
// THE DRAW BUCKETS (2026-12-03). A tree is submitted as an index range that holds every element up to
// a detail; what the tree's own detail leaves out of it is collapsed in the vertex shader - work
// for nothing. With four ranges (1, 0.5, 0.22, 0.09) up to 56 % of a submitted tree was that. Now
// seven: the four built meshes (the even ones - also the shapes of the ray-tracing scene) and,
// between them, three more index lists over the SAME vertices (vegetation.cpp filters the finer
// mesh's triangles by their element's priority): no new vertices, at most 36 % left out.
// (Second round, same day: two more UNDER the coarsest built mesh - 0.055 and 0.03. Measured at
// the spawn view: 5262 of 6100 bushes in sight stood on the coarsest mesh, most of them at the
// smallest detail there is (0.03), where two thirds of the submitted triangles were collapsed:
// 3.3 of the 5.7 million tree triangles. Nothing drawn changes - only what is not drawn is left out.)
constexpr int   kDrawBuckets = 9;
constexpr float kDrawDetail[kDrawBuckets] = { 1.0f, 0.7f, 0.5f, 0.33f, 0.22f, 0.14f, 0.09f, 0.055f, 0.03f };
constexpr float kDetailMin = 0.03f;                      // the least a standing tree shows (tree_detail)
constexpr int   kLastBuilt = 6;                          // the coarsest built mesh's bucket
// Is bucket `b` a filtered index list (over the vertices of built mesh bucket_mesh(b)), or a built mesh?
constexpr bool  bucket_filtered(int b) { return b > kLastBuilt || (b & 1) != 0; }
constexpr int   bucket_mesh(int b) { return b > kLastBuilt ? kLastBuilt / 2 : b / 2; }
inline int draw_bucket(float detail) {
    for (int k = 1; k < kDrawBuckets; ++k) if (detail > kDrawDetail[k]) return k - 1;
    return kDrawBuckets - 1;
}
inline int bucket_of_level(int level) { return 2 * level; }      // a built mesh's (and a rock's) draw bucket
// The priority of the tree element a vertex belongs to (eztree.h: branch tubes material 8,
// leaf cards 7 and 9 ..), or -1: not an element - always drawn.
inline float element_priority(float u, float material) {
    const int m = int(material + 0.5f);
    if (m == 8) return std::floor(u) / 1023.0f;
    if (m == 7 || m >= 9) return std::floor(u * 0.25f) / 1023.0f;
    return -1.0f;
}
// With a memory: the level stays `prev` until the detail is `h` (as a share) past the border.
// prev < 0: no memory.
inline int detail_bucket_hyst(float detail, int prev, float h = 0.15f) {
    const int b = detail_bucket(detail);
    if (prev < 0 || b == prev) return b;
    if (b > prev) return std::max(detail_bucket(detail * (1.0f + h)), prev);     // coarser: only when well under the border
    return std::min(detail_bucket(detail / (1.0f + h)), prev);                   // finer: only when well over it
}

// ---- mesh <-> card ------------------------------------------------------------------------
// Under `imp_px` the card comes in; from kCardBandLo x imp_px down the mesh is gone. In between
// both are drawn: the mesh keeps the share `f` of the pixels, the card the rest.
constexpr float kCardBandLo = 0.6f;
struct CardBlend { bool mesh = true; bool card = false; float f = 0.0f; };
inline CardBlend card_blend(float px, float imp_px, bool has_card) {
    CardBlend b;
    if (!has_card || px >= imp_px) return b;
    b.card = true;
    b.f = saturate((px - imp_px * kCardBandLo) / (imp_px * (1.0f - kCardBandLo)));
    b.mesh = b.f > 0.0f;
    return b;
}

// ---- presence: how much of a plant is there at all (1 all, 0 none; dithered in between) ----
// A plant's own number 0..1 (which ones go first at the far end).
inline float keep_number(float phase, float x, float z) { return fract(phase * 7.3891f + x * 0.37f + z * 0.61f); }
// The far end of the draw distance: over its last fifth fewer and fewer stay, each one fading
// over a band of its own instead of going at once.
inline float presence_far(float keep, float d, float far_m) {
    const float e = smoothstep(0.8f * far_m, far_m, d);
    return saturate((keep + 0.12f - e * 1.12f) / 0.12f);
}
// Shrinking toward a pixel: gone at 0.9 .. 1.6 px (by its number), whole from 1.3 x that.
inline float presence_size(float keep, float px) {
    const float thr = 0.9f + 0.7f * keep;
    return saturate((px / thr - 1.0f) / 0.3f);
}
// The wood thinning with distance (streamed cells): a tree with a reach is whole up to
// kReachBand of it and gone at it. reach <= 0: no limit. `d`: the larger of its distance and the
// camera's height over the land (from the air the wood thins as a whole).
constexpr float kReachBand = 0.86f;
inline float presence_reach(float reach, float d) {
    if (reach <= 0.0f) return 1.0f;
    return 1.0f - smoothstep(reach * kReachBand, reach, d);
}
// What the cull writes for the pixel shaders: hidden share in 32 steps (0: all there).
inline int hide_steps(float presence) { return std::clamp(int(std::floor((1.0f - presence) * 32.0f)), 0, 32); }

// ---- the streamed woods: every tree its own reach ---------------------------------------------
// A cell of trees is kept in rank order (the big ones first). The engine brings a cell's trees to
// life in leading parts by the distance to the cell's middle (kCellReach); what is SEEN is each
// tree's own reach, at most the cell's border less the cell's half diagonal - so a tree is already
// (still) out of sight when the cell's level brings it in (takes it away), and the wood thins
// evenly instead of in rings: all of it to 560 m, half at 780, a quarter at 1280, the far shares
// (the trees under the rank limits) at 1780 / 2480 / 3180, the rest to the draw distance.
constexpr int   kCellLevels = 7;
constexpr float kCellReach[kCellLevels] = { 380.0f, 900.0f, 1400.0f, 1900.0f, 2600.0f, 3300.0f, 1e9f };
constexpr float kCellMargin = 120.0f;                    // half the diagonal of a 128 m cell + the 24 m the camera moves between two scans of the cells
constexpr float kFullTo = 560.0f;                        // every tree stands to here
constexpr float kBushLo = 200.0f;                        // bushes thin out from here to kCellReach[0] - kCellMargin
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
// The reach (m) of tree `i` of `n` in a cell; n_far[k]: how many leading trees the three far
// levels show (n_far[0] >= n_far[1] >= n_far[2]). 0: no limit.
inline float tree_reach(uint32_t i, uint32_t n, const uint32_t n_far[3]) {
    const uint32_t n2 = std::max(uint32_t(std::ceil(float(n) * 0.5f)), n_far[0]);
    const uint32_t n4 = std::max(uint32_t(std::ceil(float(n) * 0.25f)), n_far[0]);
    const float hi[5] = { kCellReach[1] - kCellMargin, kCellReach[2] - kCellMargin, kCellReach[3] - kCellMargin,
                          kCellReach[4] - kCellMargin, kCellReach[5] - kCellMargin };
    auto in = [&](uint32_t a, uint32_t b, float far_r, float near_r) {       // a <= i < b: the first of them reaches furthest
        return lerp(far_r, near_r, (float(i - a) + 0.5f) / float(std::max(b - a, 1u)));
    };
    if (i < n_far[2]) return 0.0f;
    if (i < n_far[1]) return in(n_far[2], n_far[1], hi[4], hi[3]);
    if (i < n_far[0]) return in(n_far[1], n_far[0], hi[3], hi[2]);
    if (i < n4)       return in(n_far[0], n4, hi[2], hi[1]);
    if (i < n2)       return in(n4, n2, hi[1], hi[0]);
    return in(n2, std::max(n, n2 + 1), hi[0], kFullTo);
}
// A bush's reach from a number 0..1 of its own.
inline float bush_reach(float u) { return lerp(kBushLo, kCellReach[0] - kCellMargin, saturate(u)); }
// How many of a cell's `n` trees are live at a level (what veg_stream.cpp asks for).
inline uint32_t live_trees(int level, uint32_t n, const uint32_t n_far[3]) {
    if (level <= 1) return n;
    if (level == 2) return std::min(n, std::max(uint32_t(std::ceil(float(n) * 0.5f)), n_far[0]));
    if (level == 3) return std::min(n, std::max(uint32_t(std::ceil(float(n) * 0.25f)), n_far[0]));
    if (level < kCellLevels) return n_far[level - 4];
    return 0;
}
// The level of a cell whose middle is `d` away (`prev`: the level it has, kCellLevels = none;
// a cell keeps its level until 8 % past the border).
inline int cell_level(float d, int prev) {
    for (int l = 0; l < kCellLevels; ++l)
        if (d < kCellReach[l] * (prev <= l ? 1.08f : 1.0f)) return l;
    return kCellLevels - 1;
}

// The reach travels in the instance record with the archetype's number: the number is read
// rounded (uint(y + 0.5)), so its fraction is free. 0.02 .. 0.45 = 0 .. kReachMax metres; under
// 0.01: no reach. (veg_cull.comp decodes it the same way.)
constexpr float kReachMax = 4096.0f;
inline float encode_reach(int arch, float reach_m) {
    if (reach_m <= 0.0f) return float(arch);
    return float(arch) + 0.02f + 0.43f * saturate(reach_m / kReachMax);
}
inline float decode_reach(float y) {
    const float f = y - std::floor(y + 0.5f);
    return f < 0.01f ? 0.0f : saturate((f - 0.02f) / 0.43f) * kReachMax;
}
inline int decode_arch(float y) { return int(y + 0.5f); }

// The share of a closed wood's trees still drawn at a distance (what the ground's far colour
// makes up for - terrain_rm_main_light.glsl has the same knots).
inline float wood_share(float d) {
    const float hi[5] = { kCellReach[1] - kCellMargin, kCellReach[2] - kCellMargin, kCellReach[3] - kCellMargin,
                          kCellReach[4] - kCellMargin, kCellReach[5] - kCellMargin };
    if (d <= kFullTo) return 1.0f;
    if (d <= hi[0]) return lerp(1.0f, 0.5f, (d - kFullTo) / (hi[0] - kFullTo));
    if (d <= hi[1]) return lerp(0.5f, 0.25f, (d - hi[0]) / (hi[1] - hi[0]));
    if (d <= hi[2]) return lerp(0.25f, 0.14f, (d - hi[1]) / (hi[2] - hi[1]));
    if (d <= hi[3]) return lerp(0.14f, 0.085f, (d - hi[2]) / (hi[3] - hi[2]));
    if (d <= hi[4]) return lerp(0.085f, 0.05f, (d - hi[3]) / (hi[4] - hi[3]));
    return 0.05f;
}

// The home tile's trees (placed once, in no cell): the same thinning by a number 0..1 of the
// tree's own - it stands while wood_share(distance) is over its number, so the home tile's woods
// and the streamed ones thin alike and the ground's far colour makes up for both. 0: no limit.
inline float home_number(float phase, float x, float z) { return fract(phase * 3.7717f + x * 0.137f + z * 0.291f); }
inline float home_reach(float u) {
    const float d[6] = { kFullTo, kCellReach[1] - kCellMargin, kCellReach[2] - kCellMargin, kCellReach[3] - kCellMargin,
                         kCellReach[4] - kCellMargin, kCellReach[5] - kCellMargin };
    const float s[6] = { 1.0f, 0.5f, 0.25f, 0.14f, 0.085f, 0.05f };
    if (u < s[5]) return 0.0f;
    for (int k = 1; k < 6; ++k)
        if (u >= s[k]) return lerp(d[k], d[k - 1], (u - s[k]) / (s[k - 1] - s[k]));
    return d[0];
}
inline bool hook_no_home_reach() { static const bool b = std::getenv("VIBE_VEG_NO_HOME_REACH") != nullptr; return b; }
// (species 0, 1: trees. `Inst`: pos_scale, rot_arch_phase as the instance record has them.)
template <class Inst, class Archs> void give_home_reaches(std::vector<Inst>& v, const Archs& arch) {
    if (hook_no_home_reach()) return;
    for (auto& vi : v) {
        const int a = decode_arch(vi.rot_arch_phase.y);
        if (a < 0 || size_t(a) >= arch.size() || arch[size_t(a)].species > 1) continue;
        vi.rot_arch_phase.y = encode_reach(a, home_reach(home_number(vi.rot_arch_phase.z, vi.pos_scale.x, vi.pos_scale.z)));
    }
}

// ---- grass by its size on the screen (tuft_place.comp P_PIX; third round, 2026-12-03) --------------
// A clump under `min_px` pixels high is kept with the share (height / min_px)^2 and the ones kept
// are grown so the ground they cover stays the same. The meadow of the flower fields takes twice
// the limit of the other kinds: the ground under a field takes the field's colour as its clumps
// go (terrain_rm_main_light.glsl, by meadow_gone below - the same numbers), so a gap between two
// far clumps shows the field, not the earth.
//   VIBE_GRASS_MIN_PX=<px>    tufts, turf, debris (default 9 - it was 6 until the third round; 0: no cut)
//   VIBE_MEADOW_MIN_PX=<px>   the flowering meadow (default 12; 0: no cut)
inline float hook_grass_min_px() { static const float v = [] { const char* e = std::getenv("VIBE_GRASS_MIN_PX"); return e ? std::max(0.0f, float(std::atof(e))) : 9.0f; }(); return v; }
inline float hook_meadow_min_px() { static const float v = [] { const char* e = std::getenv("VIBE_MEADOW_MIN_PX"); return e ? std::max(0.0f, float(std::atof(e))) : 12.0f; }(); return v; }
// The meadow's numbers (plant_gpu.cpp's kinds table and scatter.h kMeadowShape hold the same; a
// test compares what can be compared): clump height at size 1, its range, where the thinning by
// distance starts and ends (shares of the range), the share that keeps its size.
constexpr float kMeadowHeight = 0.66f, kMeadowRange = 230.0f, kMeadowFade0 = 0.12f, kMeadowFade1 = 0.50f, kMeadowShare = 0.20f;
// How much the clumps still standing at distance `d` have been grown by the thinning by distance.
inline float meadow_growth(float d) {
    const float f = 1.0f - saturate((d - kMeadowFade0 * kMeadowRange) / ((kMeadowFade1 - kMeadowFade0) * kMeadowRange));
    return 1.0f / std::sqrt(std::max(kMeadowShare + (1.0f - kMeadowShare) * f * f, 0.05f));
}
// The share of the meadow's clumps the size cut has taken at distance `d`. `lim`: the limit as
// height over distance (min_px / pixels a metre covers at 1 m); 0: no cut. 0 up to where the cut
// starts and rising without a step from there - what the ground blends toward the field's colour by.
inline float meadow_gone(float d, float lim) {
    if (lim <= 0.0f) return 0.0f;
    const float r = saturate(kMeadowHeight * meadow_growth(d) / std::max(d, 0.1f) / lim);
    return 1.0f - r * r;
}
// THE LIMIT AS THE GROUND READS IT (the scene block's field .w, pack_field_w below): from the field of view
// of the SETTINGS, not the frame's. The frame's view narrows when the player aims, widens with a car's speed
// and its boost and trembles in a shake - and this number is one of the baked ground texture's inputs
// (terrain_bake.cpp terrain_bake_signature): with the frame's view in it every such change threw all ten
// levels away (measured 2026-12-07: 759 changes on one coast drive, 13 - 25 ms frames). The plants' own
// cut (plant_gpu.cpp) keeps the frame's view; the ground's colour between far clumps is a blend that
// does not need it. `base_fov_y_rad`: the vertical field of view of the settings.
inline float field_limit(float min_px, float out_height_px, float base_fov_y_rad) {
    return min_px / std::max(pixels_per_radian(std::max(out_height_px, 1.0f), base_fov_y_rad), 1.0f);
}
// ---- one distance scheme for the turf and the meadow (2026-12-05) ----------------------------------
// The owner: "the yellow grass has smart render distance ... make [the green] the same". The meadow
// (yellow) thinned with distance - a share keeps its size, the rest shrinks away, and what stands is
// grown so the ground it covers stays the same; then the cut by size on the screen. The turf (green)
// instead kept EVERY clump to its range and grew each with distance (x2.35 at the end): four to five
// times the cover far out, and its grown clumps also passed the size cut - in the field view 19 800
// turf clumps / 6.2 M triangles / 1.05 ms against the meadow's 30 300 / 4.4 M / 0.65 ms. Now both go
// through tuft_place.comp's one "thins with distance" branch with their numbers from here; the
// turf's own growth runs only until its thinning starts (`grow` capped at fade0: the clumps within
// that reach are exactly what they were). plant_gpu.cpp's kinds table reads these.
struct GrassThin {
    float height;      // clump height at size 1 (m: scatter.h kTurfShape / kMeadowShape [0])
    float range;       // how far it is placed (m; the turf's is a setting - this is its usual 75 m)
    float fade0, fade1;  // where the thinning starts and ends, shares of the range
    float share;       // the share that keeps its size to the end
    float band;        // the dissolve over the end of the range (share of the range)
    float grow;        // the old growth with distance (size x (1 + 3 grow d / range)), up to fade0 only
};
constexpr GrassThin kMeadowThin{ kMeadowHeight, kMeadowRange, kMeadowFade0, kMeadowFade1, kMeadowShare, 0.10f, 0.0f };
constexpr GrassThin kTurfThin  { 0.36f, 75.0f, 0.12f, 0.50f, 0.20f, 0.10f, 0.45f };
// VIBE_GRASS_OLD_TURF=1: the turf as it was (every clump to the range, grown with distance, shrinking
// away over its second half, the 9 px size cut) - to compare in the same build.
inline bool hook_old_turf() { static const bool b = std::getenv("VIBE_GRASS_OLD_TURF") != nullptr; return b; }      // VIBE_GRASS_OLD_TURF=1: the turf's distance scheme as before 2026-12-05 (A/B in one build)
// THE TURF UNDER A FLOWER FIELD (tuft_place.comp: keep in step): the share of turf candidates kept where the
// field's weight is `fw` (0 outside, 1 inside, frayed at the edge - the meadow grows by the same weight) at d m:
// all within 6 m, from 14 m only what the field leaves. Turf + meadow never fall below the ground's full cover.
constexpr float kTurfFieldCut0 = 6.0f, kTurfFieldCut1 = 14.0f;
inline float turf_field_keep(float fw, float d) { return 1.0f - saturate(fw) * smoothstep(kTurfFieldCut0, kTurfFieldCut1, d); }
// NO ROWS (2026-12-05, "the grass looks like it's planted in straight lines"): tuft_place.comp's per-clump
// choices are this integer hash of the clump's world cell, a number and the kind (keep in step with cl_pcg /
// cl_hash01 there). The kept-share pick was fract(0.5698403 z + 0.7548776 x) - a plane wave: the kept fifth
// stood in stripes a metre apart. `cl_old_pick` keeps that formula for the test that shows the difference.
inline bool hook_old_pick() { static const bool b = std::getenv("VIBE_GRASS_OLD_PICK") != nullptr; return b; }      // VIBE_GRASS_OLD_PICK=1: the GPU grass placed and picked as before 2026-12-05 (the rows; A/B in one build)
inline uint32_t cl_pcg(uint32_t v) { const uint32_t s = v * 747796405u + 2891336453u; const uint32_t w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u; return (w >> 22u) ^ w; }
inline float cl_hash01(int cx, int cz, uint32_t n, uint32_t kind) {
    return float(cl_pcg(uint32_t(cx) ^ cl_pcg(uint32_t(cz) ^ cl_pcg(n ^ cl_pcg(kind)))) >> 8u) * (1.0f / 16777216.0f);
}
inline float cl_old_pick(float x, float z) {
    const float h = std::fabs(z) * 0.5698403f + std::fabs(x) * 0.7548776f, hs = h - std::floor(h);
    return hs < 0.5f ? hs * 2.0f : 2.0f - hs * 2.0f;
}
// Where tuft_place.comp puts candidate `n` (= point * 5 + child) of the cell with middle (cell_mid_x, cell_mid_z),
// half side `cs` (step 1; the same arithmetic).
inline void cl_candidate(float cell_mid_x, float cell_mid_z, float cs, uint32_t n, uint32_t kind, float& x, float& z) {
    const int cx = int(std::lround(cell_mid_x / cs)), cz = int(std::lround(cell_mid_z / cs));
    const uint32_t parent = n / 5u;
    const float fp = float(parent), f = float(n);
    auto fr = [](float v) { return v - std::floor(v); };
    const float rx = cl_hash01(cx, cz, 0x7F4A7C15u, kind), rz = cl_hash01(cx, cz, 0x9E3779B9u, kind);
    const float px = (fr(fp * 0.7548776f + 0.5f + rx) * 2.0f - 1.0f) * cs + cl_hash01(cx, cz, parent * 4u + 1u, kind) - 0.5f;
    const float pz = (fr(fp * 0.5698403f + 0.5f + rz) * 2.0f - 1.0f) * cs + cl_hash01(cx, cz, parent * 4u + 2u, kind) - 0.5f;
    const float r2x = fr(f * 0.7548776f + 0.5f) * 2.0f - 1.0f, r2z = fr(f * 0.5698403f + 0.5f) * 2.0f - 1.0f;
    const float qx = (std::fabs(r2x) + 2.0f) * r2x, qz = (std::fabs(r2z) + 2.0f) * r2z;
    const float k = std::max(std::fabs(r2x), std::fabs(r2z)) / std::sqrt(std::max(qx * qx + qz * qz, 1e-8f));
    const float a = 6.2831853f * cl_hash01(cx, cz, parent * 4u + 3u, kind);
    x = cell_mid_x + px + std::cos(a) * qx * k - std::sin(a) * qz * k;
    z = cell_mid_z + pz + std::sin(a) * qx * k + std::cos(a) * qz * k;
}
// The kept-share pick of candidate `n` (tuft_place.comp `hsh`).
inline float cl_keep_pick(int cx, int cz, uint32_t n, uint32_t kind) { return cl_hash01(cx, cz, 0x40000000u + n, kind); }
// The thinning ramp: 1 before fade0, 0 from fade1 (tuft_place.comp step 2 `fade`).
inline float thin_ramp(const GrassThin& T, float d) {
    return 1.0f - saturate((d - T.fade0 * T.range) / std::max((T.fade1 - T.fade0) * T.range, 0.01f));
}
// How much a clump at distance d is grown (tuft_place.comp step 5, the branch with a kept share):
// the capped old growth times the thinning's cover-keeping growth.
inline float thin_size(const GrassThin& T, float d) {
    const float f = thin_ramp(T, d);
    const float g = 1.0f + 3.0f * T.grow * std::min(d, T.fade0 * T.range) / T.range;
    return g / std::sqrt(std::max(T.share + (1.0f - T.share) * f * f, 0.05f));
}
// The share of the candidates drawn at d before the size cut (the kept share, and the others while
// they are over a fifth of their size: tuft_place.comp drops them below it).
inline float thin_drawn(const GrassThin& T, float d) { return T.share + (1.0f - T.share) * (thin_ramp(T, d) > 0.2f ? 1.0f : 0.0f); }
// The ground those drawn cover against what all candidates cover at size 1 near by (1 = the same).
inline float thin_cover(const GrassThin& T, float d) {
    const float f = thin_ramp(T, d), s = thin_size(T, d);
    return s * s * (T.share + (f > 0.2f ? (1.0f - T.share) * f * f : 0.0f));
}
// The old turf (before 2026-12-05): every clump, grown with distance, shrinking over [0.5, 1] of the range.
inline float old_turf_size(float d, float range) {
    const float f = 1.0f - saturate((d - 0.5f * range) / (0.5f * range));
    return f * (1.0f + 3.0f * 0.45f * d / range);
}
inline float old_turf_drawn(float d, float range) { return 1.0f - saturate((d - 0.5f * range) / (0.5f * range)) > 0.2f ? 1.0f : 0.0f; }
// The share the size cut keeps of clumps `size` large at d (`ppm`: pixels a metre covers at 1 m, `lim` px).
inline float size_cut_kept(float height, float size, float d, float ppm, float lim) {
    if (lim <= 0.0f) return 1.0f;
    const float hpx = height * size / std::max(d, 0.1f) * ppm;
    return hpx >= lim ? 1.0f : (hpx / lim) * (hpx / lim);
}
// Clumps drawn on a flat ring of ground (per candidate a square metre, summed over [d0, d1] in 0.25 m
// steps, times 2 pi r): the model behind the numbers in docs/ARCHITECTURE.md. new_scheme false = the old turf.
inline double turf_clumps(bool new_scheme, float d0, float d1, float ppm, float lim) {
    double n = 0.0;
    const GrassThin& T = kTurfThin;
    const float h = T.height * 0.85f;      // (the mean clump: sizes 0.65 .. 1.05)
    for (float d = d0 + 0.125f; d < d1 && d < T.range; d += 0.25f) {
        float k;
        if (new_scheme) {
            const float f = thin_ramp(T, d), s = thin_size(T, d);
            k = T.share * size_cut_kept(h, s, d, ppm, lim) + (f > 0.2f ? (1.0f - T.share) * size_cut_kept(h, f * s, d, ppm, lim) : 0.0f);
        } else {
            k = old_turf_drawn(d, T.range) * size_cut_kept(h, old_turf_size(d, T.range), d, ppm, lim);
        }
        n += double(k) * 6.2831853 * double(d) * 0.25;
    }
    return n;
}
// ---- THE FAR TURF, and fade instead of pop (2026-12-05) -------------------------------------------
// The owner: "lots of green grass popping in ... much higher draw distance, but same performance". The turf ended
// at 75 m at every quality (its range was clamp(grass distance, 24, 75)); past 37.5 m only its kept fifth stands,
// grown x 2.6, and past ~56 m (at 720 lines) the 9 px size cut thins that. A FAR RING (tuft_place.comp P_FAR,
// plant_gpu.cpp "THE FAR TURF") carries on from there: a kind of its own with cells three times as large and only
// that fifth of the candidates (so the placement does not grow with the square of the range), its clumps already
// grown as the near kind's kept ones are, dissolving in over the band where the near kind dissolves out, to the
// quality's grass distance (at most kFarTurfMax). Past ~56 m the size cut keeps the clumps a far ring draws growing
// only with the logarithm of its range.
// TWICE AS FAR (2026-12-11, the owner: "grass must be rendered further away ... less dense ... let it fade in"): the far
// ring reaches kFarTurfReach times the grass distance (insane 350 -> 560 m, very high 220 -> 352, high 150 -> 240, medium
// 100 -> 160), at most kFarTurfMax; beyond the home tile the near ground's window is 1024 m for it (veg_stream.cpp
// kNfSide). Paid for by fewer clumps further out (kFarTurfLimit) and placement work that ends early for a candidate the
// size cut is sure to drop (tuft_place.comp); its clumps grow by the cut at most kFarTurfCutGrow (no giant clumps far off:
// thinner there, the ground under it has the grass's colour).
constexpr float kFarTurfMax = 600.0f;      // (tuft_place.comp drops everything past 600 m)
constexpr float kFarTurfReach = 1.6f;
constexpr float kFarTurfCutGrow = 2.0f;   // the size cut grows a far-ring clump at most this much (share floor 1 / 4)
constexpr float kFarTurfBand = 0.25f;      // its own dissolve at its far end (share of its range)
// Its size-cut limit: the near kind's at its fade-in, rising to kFarTurfLimit times that by 2.5 times the distance -
// fewer, larger clumps further out (there each instance is what costs; the cover is the same: the kept ones grow).
constexpr float kFarTurfLimit = 2.2f;      // (1.7 before 2026-12-11, with the range at most 300 m)
inline float far_turf_limit(float d, float fade_in1, float base_px, float top = kFarTurfLimit) {
    return base_px * (1.0f + (top - 1.0f) * smoothstep(fade_in1, 2.5f * fade_in1, d));
}
// VIBE_GRASS_FAR=<m>: the far ring's range instead of the quality's (0: none - the turf ends with its near range, as before).
inline float hook_far_turf() { static const float v = [] { const char* e = std::getenv("VIBE_GRASS_FAR"); return e ? std::max(0.0f, float(std::atof(e))) : -1.0f; }(); return v; }      // VIBE_GRASS_FAR=<m>: the far turf to that range instead of the grass distance setting (0: none, as before 2026-12-05)
// VIBE_GRASS_POP=1: clumps pop at the size cut and the end of the thinning as before (no fade) - A/B in one build.
inline bool hook_grass_pop() { static const bool b = std::getenv("VIBE_GRASS_POP") != nullptr; return b; }      // VIBE_GRASS_POP=1: GPU grass pops at the size cut / thinning as before 2026-12-05 (no fade)
// The near turf's range for a grass distance setting (plant_gpu.cpp: keep in step).
inline float near_turf_range(float grass_m) { return std::clamp(grass_m, 24.0f, kTurfThin.range); }
// The far ring's range: the grass distance, at most kFarTurfMax; 0 = no far ring (it must reach a little past the near
// kind's to be worth a dispatch). `hook` < 0: no override.
inline float far_turf_range(float grass_m, float hook = -1.0f) {
    const float n = near_turf_range(grass_m);
    if (hook >= 0.0f) return hook >= n + 10.0f ? std::min(hook, kFarTurfMax) : 0.0f;
    return grass_m >= n + 10.0f ? std::min(grass_m * kFarTurfReach, kFarTurfMax) : 0.0f;      // (none at low quality, as before)
}
// Where the far ring dissolves in: the near kind's own dissolve band (its last `band` share).
inline float far_turf_fade_in0(float grass_m) { return near_turf_range(grass_m) * (1.0f - kTurfThin.band); }
inline float far_turf_fade_in1(float grass_m) { return near_turf_range(grass_m); }
// The far ring's clumps: grown as the near kind's kept share is past its thinning (thin_size there).
inline float far_turf_growth() { return thin_size(kTurfThin, kTurfThin.range); }
// The far ring's candidates against the near kind's: its kept share.
inline float far_turf_candidates() { return kTurfThin.share; }
// FADE, NOT POP: a clump whose number is `u` (0..1) at a size-cut share `share`: its opacity. A linear ramp 0.4 x
// share wide round share - so the mean over u is the share (the cover as before) up to 0.6 - moving up to 1.2 by a
// share of 1, where every clump is whole (no step where the cut begins; above 0.6 a little more cover than the
// share). A clump's opacity follows its share without a jump as the camera moves.
inline float cut_fade(float share, float u) {
    const float c = share * (1.0f + 0.2f * smoothstep(0.6f, 1.0f, share)), w = std::max(0.4f * share, 1e-5f);
    return saturate((c - u) / w + 0.5f);
}
// The thinning's last part: a clump outside the kept share is dropped at a fifth of its size; it dissolves out over
// 0.4 .. 0.2 of its size instead.
inline float thin_fade(float ramp) { return smoothstep(0.2f, 0.4f, ramp); }
// Clumps of the kept share (the near kind past its thinning, the far ring) on a flat ring of ground [d0, d1] per
// candidate a square metre of the near kind, after the size cut - the model of what the far ring costs.
// `ring`: the far ring's rising limit past 75 m (far_turf_limit), else `lim` everywhere.
inline double kept_turf_clumps(float d0, float d1, float ppm, float lim, bool ring = false, float top = kFarTurfLimit) {
    double n = 0.0;
    const float h = kTurfThin.height * 0.85f, s = far_turf_growth();
    for (float d = d0 + 0.125f; d < d1; d += 0.25f)
        n += double(kTurfThin.share * size_cut_kept(h, s, d, ppm, ring ? far_turf_limit(d, kTurfThin.range, lim, top) : lim)) * 6.2831853 * double(d) * 0.25;
    return n;
}

// The limit rides in the field's fourth number in the scene block (its frayed edge, whole half
// metres) as the fraction: under 0.24.
inline float pack_field_w(float fray_m, float lim) { return std::floor(fray_m * 2.0f + 0.5f) * 0.5f + std::clamp(lim, 0.0f, 0.24f); }

// ---- hooks (vegetation.cpp reads the environment once) ------------------------------------------
//   VIBE_VEG_FORCE_LOD=<0..4>  every tree / bush at that level (4: the card, where it has one)
//   VIBE_VEG_LOD_COLOURS=1     tint by level: red whole, orange, yellow, green, blue card;
//                              white where two levels blend, magenta while a plant fades in or out
//   VIBE_VEG_NO_FADE=1         the old way: no presence fades, cells of trees come and go at once
//   VIBE_VEG_OLD_BUCKETS=1     only the four built index ranges (to measure what the others save);
//                              =7: the seven of the first round
//   VIBE_VEG_NO_HOME_REACH=1   the home tile's trees all stand to the draw distance (as before 2026-12-03)
//   VIBE_LOG_VEGLOD=1          once a second: plants per level, level changes, and how many
//                              plants came or went while in sight ("pops")
inline int  hook_force_lod() { static const int v = std::getenv("VIBE_VEG_FORCE_LOD") ? std::clamp(std::atoi(std::getenv("VIBE_VEG_FORCE_LOD")), 0, 4) : -1; return v; }
inline bool hook_colours()   { static const bool v = std::getenv("VIBE_VEG_LOD_COLOURS") != nullptr; return v; }
inline bool hook_no_fade()   { static const bool v = std::getenv("VIBE_VEG_NO_FADE") != nullptr; return v; }
inline bool hook_old_buckets() { static const bool v = [] { const char* e = std::getenv("VIBE_VEG_OLD_BUCKETS"); return e && std::atoi(e) != 7; }(); return v; }
// (VIBE_VEG_OLD_BUCKETS=7: the seven ranges of the first round - without the two under the coarsest mesh)
inline bool hook_seven_buckets() { static const bool v = [] { const char* e = std::getenv("VIBE_VEG_OLD_BUCKETS"); return e && std::atoi(e) == 7; }(); return v; }
inline bool hook_log()       { static const bool v = std::getenv("VIBE_LOG_VEGLOD") != nullptr; return v; }
// Plants of the streamed woods that came or went while they could be seen (veg_stream.cpp counts, the log line resets).
// VIBE_PLANT_SKIP=<mask>: leave plant kinds out of the picture, to measure what each costs by
// difference. 1 tall tufts, 2 turf, 4 meadow, 8 flowers / ferns / debris, 16 tree meshes,
// 32 tree cards, 64 the trees' depth pre-pass, 128 rocks and scree.
inline uint32_t hook_skip() { static const uint32_t m = [] { const char* v = std::getenv("VIBE_PLANT_SKIP"); return v ? uint32_t(std::atoi(v)) : 0u; }(); return m; }
inline std::atomic<uint32_t> g_pops{ 0 };

}  // namespace vibe::veglod
