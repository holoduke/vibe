#pragma once
// THE SANDSTONE QUARRY (2026-12-01; the owner: "The sandstone area - can you make it a lorry site /
// mining site"). An open pit cut into the white sandstone plateau west of the castle (the sandstone
// country: shaders/sandstone_region.glsl, round (-460, 420)), with a works yard beside it, a haul
// road to the castle lane's car park (engine/highway.cpp build_quarry_road) and lorries that run
// loads out on the road network (npc/quarry.h, vk_engine/quarry.cpp).
//
// Home coordinates (x east, z south). Everything is laid out on the axes.
//
//   the pit floor     x -590 .. -480, z 400 .. 470, level at kF (92 m)
//   the benches       round it: a 6 m cut face over 2 m, then a 7 m ledge - seven of them, then a
//                     steep cut back up to the natural ground. The natural ground cuts them off
//                     where it is lower (a hillside quarry: open to the north-east, where the land
//                     lies at the floor's level), so the walls stand on the west and south sides
//   the in-pit ramp   along the south wall, from the floor's east end (x -482) up 12 m to the
//                     second ledge at x -572 (13 %): cut through the first bench, on fill above the
//                     floor (its inner side a 1.4 : 1 bank)
//   the works yard    x -475 .. -340, z 355 .. 420, level at kF: the crusher and screens, the
//                     stockpiles, the site office, the weighbridge, the fuel tank
//   the haul road     a road line of the highway system from the yard's east gate (-340, 390) to
//                     the castle lane's car park (engine/highway.cpp build_quarry_road)
//
// THE GROUND (shaders/quarry_region.glsl qr_ground - KEEP IN STEP): the natural ground cut down to
// the benches (never filled up to them), filled up to the floor's level round the floor where the
// land is lower (over 20 m), the yard cut and filled level (met by the natural ground over 30 m),
// the ramp cut and filled. The ground in the home tile is the baked height map: world.cpp cuts
// this same rule into it and into its baseline, as the airfield's terrace.
//
// The rest - the model, its colliders, lights, the people, the lorries - is vk_engine/quarry.cpp.
#include <algorithm>
#include <cmath>

namespace vibe {
namespace quarry {

constexpr float kF = 92.0f;                                    // the floor's and the yard's level
constexpr float kPit[4] = { -590.0f, 400.0f, -480.0f, 470.0f };   // the pit's floor (x0, z0, x1, z1)
constexpr float kYard[4] = { -475.0f, 355.0f, -340.0f, 420.0f };  // the works yard
constexpr float kBenchH = 6.0f, kBenchP = 9.0f, kFaceW = 2.0f;     // a bench: its face's height, the period (face + ledge), the face's width
constexpr int   kBenches = 7;
constexpr float kBackSlope = 3.0f;                              // past the last bench: the cut rises 3 m a metre
constexpr float kFillBlend = 20.0f, kYardBlend = 30.0f;
// The ramp: in the band kRampZ0 .. kRampZ1 along the south wall, from x kRampX0 (at the floor's level)
// to kRampX1 (kRampRise up), level beyond to kRampXEnd.
constexpr float kRampZ0 = 471.0f, kRampZ1 = 481.0f, kRampX0 = -482.0f, kRampX1 = -572.0f, kRampXEnd = -606.0f, kRampRise = 12.0f;
constexpr float kRampBank = 1.4f;                               // the fill's bank on its inner side: 1.4 m down a metre out
// What the rule needs to look at all: x0, z0, x1, z1.
constexpr float kBox[4] = { -680.0f, 300.0f, -300.0f, 560.0f };
// The yard's gate: where the haul road ends (on the yard's east edge), and the model's origin.
constexpr float kGateX = -340.0f, kGateZ = 390.0f;
constexpr float kOriginX = -420.0f, kOriginZ = 390.0f;          // (tools/quarry/make_quarry.py: Blender X = x + 420, Y = -(z - 390), Z = y - kF)

inline float sstep(float a, float b, float x) { float t = (std::clamp)((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
inline float rect_out(float x, float z, const float* r) {
    const float qx = (std::max)((std::max)(r[0] - x, x - r[2]), 0.0f), qz = (std::max)((std::max)(r[1] - z, z - r[3]), 0.0f);
    return std::sqrt(qx * qx + qz * qz);
}
inline bool in_box(float x, float z) { return x > kBox[0] && x < kBox[2] && z > kBox[1] && z < kBox[3]; }
// The benches' level at e metres out from the pit's floor.
inline float bench(float e) {
    if (e <= 0.0f) return kF;
    const float k = std::floor(e / kBenchP);
    if (k >= float(kBenches)) return kF + float(kBenches) * kBenchH + (e - float(kBenches) * kBenchP) * kBackSlope;
    return kF + k * kBenchH + kBenchH * sstep(0.0f, kFaceW, e - k * kBenchP);
}
// The ramp's surface at x (its own band only).
inline float ramp_h(float x) { return kF + kRampRise * std::clamp((kRampX0 - x) / (kRampX0 - kRampX1), 0.0f, 1.0f); }
inline thread_local bool t_off = false;        // (without the quarry: the highway plans its route from the land as it was)
// THE RULE: the natural ground h at (x, z) -> the ground with the quarry.
inline float ground(float h, float x, float z) {
    if (t_off || !in_box(x, z)) return h;
    const float ep = rect_out(x, z, kPit);
    float g = (std::min)(h, bench(ep));                                                // the pit: cut down to the benches
    if (h < kF) g = (std::max)(g, kF + (h - kF) * sstep(0.0f, kFillBlend, ep));        // ... filled up to the floor round it where the land is lower
    const float ey = rect_out(x, z, kYard);
    if (ey < kYardBlend) g = kF + (g - kF) * sstep(0.0f, kYardBlend, ey);            // the yard: level
    if (x < kRampX0 + 2.0f && x > kRampXEnd) {
        const float r = ramp_h(x);
        const float wx = 1.0f - sstep(kRampX0, kRampX0 + 2.0f, x);
        if (z < kRampZ0) g = (std::max)(g, r - (kRampZ0 - z) * kRampBank - (1.0f - wx) * 50.0f);   // its bank over the floor
        const float wz = sstep(kRampZ0 - 1.0f, kRampZ0, z) * (1.0f - sstep(kRampZ1, kRampZ1 + 1.0f, z)) * wx;
        g += (r - g) * wz;                                                             // the ramp itself, cut and filled
    }
    return g;
}
// How much of a place is the quarry's working ground (the floor, the yard, the ramp): 0 .. 1.
inline float haul(float x, float z) {
    if (!in_box(x, z)) return 0.0f;
    float w = 1.0f - sstep(0.0f, 2.0f, (std::min)(rect_out(x, z, kPit), rect_out(x, z, kYard)));
    if (x < kRampX0 + 2.0f && x > kRampXEnd && z > kRampZ0 - 1.0f && z < kRampZ1 + 1.0f) w = 1.0f;
    return w;
}
// Nothing else stands here - no rock formations, cliff walls, boulders, trees: in the pit and its
// first benches, the yard, the ramp (within `margin` more). The rim beyond keeps its boulders.
inline bool clear_of(float x, float z, float margin) {
    if (!in_box(x, z)) return false;
    return rect_out(x, z, kPit) < 36.0f + margin || rect_out(x, z, kYard) < 8.0f + margin;
}

}  // namespace quarry
}  // namespace vibe
