#pragma once
// SHORESIDE'S BEACH (2026-12-06; the owner: "a nice beach near the sea near the residential town. Also
// with a cocktail bar. People on the beach (during the day; they leave in the evening)").
// The bay lies below the bluff east of Shoreside (engine/residential.h): 170 m of sand that a
// `ground slope` of assets/world/home.places (`place beach`) lays from the bluff's foot into the sea
// at 1 in 20 (1 in 15 until 2026-12-07). This header is the numbers the code shares with that file and with
// shaders/beach_place.glsl (KEEP IN STEP; tests/test_beach.cpp reads home.places and checks), the day's rule for
// its people (who is there at which hour) is src/npc/beach_day.h. No engine types.
#include <algorithm>
#include <cmath>

namespace beach {

// The model's origin (`at` of the place): the foot of the stairway, the top of the sand.
constexpr float kOriginX = 2018.0f, kOriginY = 23.0f, kOriginZ = 2667.0f;
// The slope: kOriginY at x = kOriginX down to kSlopeLowY at kSlopeLowX; level along z.
constexpr float kSlopeLowX = 2250.0f, kSlopeLowY = 11.4f;      // (1 in 20 since 2026-12-07 - 1 in 15 before: the dry sand 16 m wider, the waterline 62 m out; under the sea: shore_ground)
constexpr float kRect[4] = { 2018.0f, 2625.0f, 2088.0f, 2795.0f };      // min x, min z, max x, max z (the slope's outline: the sand and 8 m of the sea; beyond, shore_ground)
constexpr float kSandBox[4] = { 2009.0f, 2616.0f, 2175.0f, 2804.0f };   // shaders/beach_place.glsl kBeachSandBox

// The sand's height inside the outline (what `ground slope` gives there).
inline float slope_y(float x) {
    const float k = std::clamp((x - kOriginX) / (kSlopeLowX - kOriginX), 0.0f, 1.0f);
    return kOriginY + (kSlopeLowY - kOriginY) * k;
}
// Where the sea (at level `sea`) meets the sand: its x.
inline float waterline_x(float sea) { return kOriginX + (kOriginY - sea) / (kOriginY - kSlopeLowY) * (kSlopeLowX - kOriginX); }
// THE SHOREFACE (2026-12-07; the owner: "the sea in front of the new beach seems to be elevated ... a weird light
// part of the sea circled around it"). The natural coast here plunges: 20 m under the sea 15 m off the bluff, 55 m
// down 150 m out. The `ground slope`, carried on under the water by six discs, made the bay's bed a sand PLATFORM in
// that deep water - level with the beach's slope out to the discs' rim 7 m under the surface, then a 38 m wall within
// its 12 m blend. Seen from above the platform was a raised plate of pale water and its wall a light ring with hard
// edges (the swell calms over the shallows - terrain_rm_water.glsl wt_swell_shore - and a shallow plate that ends at a
// wall shows as a calm plate with a sharp rim). Now the slope's outline ends 8 m beyond the waterline (0.4 m down) and this
// `ground feature` (place `beach_shore` of home.places, number 2; shaders/beach_shore.glsl is its twin - KEEP IN
// STEP) carries the bed on from there as a beach's shoreface: the slope bent down from kShoreX by 0.04 x (x -
// kShoreX)^2 - 1.6 m deep 5 m out from there, 5 m at 10 m, 17 m at 20 m: as steep as the natural coast beside the
// bay, so its calm strip is as narrow as theirs - taken where it lies ABOVE the ground under it (max), so it meets the
// natural bed about 30 m down and never digs below it. Across the bay's ends (kShoreZ) it fades out over
// the slope's own side blend.
// THE SHELF (2026-12-07, second pass; the owner, from above: "a pale shallow-water band around the beach whose outer edge is a hard
// straight-sided outline"). The curve above was as steep as the natural coast - 5 m down 10 m out, 17 m at 20 m: the sand was seen
// through the water over a strip 10 m wide and then not at all, in a line (the bed is seen through to ~6 m: exp(-0.5 m^-1 x depth)),
// and the strip ended at the bay's ends in a 15 m blend - straight sides. A real beach's shoreface flattens out into a SHELF: now
// the slope goes on bent down by one smooth curve, gentle near the shore and ever steeper (kShoreA x d^2 + kShoreC x d^3: 4.2 m
// deep 30 m out, 12.7 m at 60 m, 32 m at 90 m - the sand fades out of sight over some 45 m), down to the natural bed, which it
// meets in a SMOOTH max (kShoreSoft), so not even its crease shows. One curve, not a shelf and a drop: the coast's distance the
// sea reads from depth / slope (the swell's calming, the surf) stays even across it - a kink there drew calm rings. Toward the bay's ends the shelf sinks away
// (kShoreEndDrop, more the further out) over 80 m instead of being cut off: the shallow band's ends are rounded, not walls.
// Still never below the natural bed, still the slope itself along the swash.
constexpr float kShoreX = 2088.0f;                       // (kShoreX = kRect[2]: the curve leaves the slope where its outline ends, so it lies over the slope's blend from the first metre)
constexpr float kShoreA = 0.0005f, kShoreC = 3.0e-5f, kShoreSoft = 12.0f, kShoreEndDrop = 12.0f;
constexpr float kShoreZ[4] = { 2600.0f, 2680.0f, 2740.0f, 2820.0f };     // z: nothing - all - all - nothing (the slope's outline is 2625 .. 2795)
constexpr float kShoreBox[4] = { 2080.0f, 2600.0f, 2220.0f, 2820.0f };   // its outline (home.places beach_shore)
inline float shore_ground(float h, float x, float z) {
    if (x < kShoreBox[0] || x > kShoreBox[2] || z < kShoreBox[1] || z > kShoreBox[3]) return h;
    auto ss = [](float a, float b, float v) { const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
    const float w = ss(kShoreZ[0], kShoreZ[1], z) * (1.0f - ss(kShoreZ[2], kShoreZ[3], z));
    if (w <= 0.0f) return h;
    const float d = std::max(x - kShoreX, 0.0f);
    const float p = slope_y(x) - kShoreA * d * d - kShoreC * d * d * d - kShoreEndDrop * (1.0f - w) * std::min(1.0f, (d + 8.0f) / 40.0f);
    const float k = kShoreSoft * ss(40.0f, 70.0f, d);     // (the smooth max only out where the curve meets the deep: along the swash the slope itself)
    float m = std::max(h, p);
    if (k > 0.0f) { const float q = std::max(k - std::abs(h - p), 0.0f) / k; m += q * q * k * 0.25f; }
    return h + (m - h) * ss(0.0f, 0.35f, w) * (1.0f - ss(kShoreBox[2] - 15.0f, kShoreBox[2], x));      // (and to nothing at the outline's seaward side)
}
// 0..1: the bay's sand at a place (beach_place.glsl beach_sand without its ragged edge).
inline float sand(float x, float z) {
    const float d = std::max(std::max(kSandBox[0] - x, x - kSandBox[2]), std::max(kSandBox[1] - z, z - kSandBox[3]));
    const float t = std::clamp((d + 3.0f) / 4.5f, 0.0f, 1.0f);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

}  // namespace beach

