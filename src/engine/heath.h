#pragma once
// THE HEATH (2026-12-06): the red and purple grassland by the dirt tracks - plume grass whose seed
// heads stand as a pink haze, heather cushions, rusty tussocks. This is the C++ twin of
// shaders/heath_region.glsl (where it grows, in drifts; a clump's colour) - KEEP THE TWO IN STEP:
// constants, hashes, order of operations. The shaders place and colour it (tuft_place.comp,
// scatter.frag, terrain_rm_main_light.glsl); this side is for the tests (tests/test_heath.cpp
// `[heath]`), for plant_gpu.cpp (is the camera near any of it) and for the kinds' numbers.
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vibe::heath {

inline float fract(float v) { return v - std::floor(v); }
inline float saturate(float v) { return std::fmin(std::fmax(v, 0.0f), 1.0f); }
inline float smoothstep(float e0, float e1, float x) {
    const float t = saturate((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}
inline float mix(float a, float b, float t) { return a + (b - a) * t; }
inline float h21(float x, float y) {                    // heath_region.glsl hr_h21
    float p0 = fract(x * 0.1031f), p1 = fract(y * 0.1031f), p2 = fract(x * 0.1031f);
    const float d = p0 * (p1 + 33.33f) + p1 * (p2 + 33.33f) + p2 * (p0 + 33.33f);
    p0 += d; p1 += d; p2 += d;
    return fract((p0 + p1) * p2);
}
inline float vn(float x, float y) {                     // hr_vn
    const float ix = std::floor(x), iy = std::floor(y);
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3.0f - 2.0f * fx); fy = fy * fy * (3.0f - 2.0f * fy);
    return mix(mix(h21(ix, iy), h21(ix + 1.0f, iy), fx), mix(h21(ix, iy + 1.0f), h21(ix + 1.0f, iy + 1.0f), fx), fy);
}
inline float seg(float px, float pz, float ax, float az, float bx, float bz) {
    const float pax = px - ax, paz = pz - az, bax = bx - ax, baz = bz - az;
    const float t = saturate((pax * bax + paz * baz) / (bax * bax + baz * baz));
    return std::hypot(pax - bax * t, paz - baz * t);
}
inline float blob(float px, float pz, float cx, float cz, float r, float soft) {
    return 1.0f - smoothstep(r - soft, r, std::hypot(px - cx, pz - cz));
}

// The hill track's line (heath_region.glsl kHeathTrack).
constexpr int kTrackN = 17;
constexpr float kTrack[kTrackN][2] = {
    { 948.0f, 369.0f }, { 912.0f, 321.0f }, { 926.0f, 270.0f }, { 984.0f, 269.0f }, { 1031.0f, 302.0f }, { 1087.0f, 305.0f },
    { 1134.0f, 272.0f }, { 1110.0f, 220.0f }, { 1068.0f, 179.0f }, { 1012.0f, 158.0f }, { 967.0f, 125.0f }, { 1000.0f, 81.0f },
    { 1059.0f, 81.0f }, { 1100.0f, 122.0f }, { 1137.0f, 165.0f }, { 1175.0f, 129.0f }, { 1149.0f, 78.0f } };
// The boxes outside which there is no heath (x0, z0, x1, z1): the hill track, the race track, the airfield's hills.
constexpr float kBoxHill[4] = { 840.0f, -10.0f, 1260.0f, 440.0f };
constexpr float kBoxRace[4] = { 900.0f, 2060.0f, 1440.0f, 2600.0f };
constexpr float kBoxAir[4] = { -80.0f, -800.0f, 1530.0f, -20.0f };
// The showpiece hillside's middle (the loop below the valley's head) - where to go and look.
constexpr float kShowX = 1052.0f, kShowZ = 126.0f;

// How far (x, z) is from the nearest box (0 inside one): plant_gpu.cpp does not dispatch the kinds beyond their range.
inline float box_distance(float x, float z) {
    auto bd = [&](const float* b) { return std::hypot(std::fmax(std::fmax(b[0] - x, x - b[2]), 0.0f), std::fmax(std::fmax(b[1] - z, z - b[3]), 0.0f)); };
    return std::fmin(std::fmin(bd(kBoxHill), bd(kBoxRace)), bd(kBoxAir));
}

// The race track's own ground (heath_region.glsl kHeathRace / heath_race_clear): 0 on the lap's line, its run-off,
// the access road and the paddock, 1 away from them.
constexpr int kRaceN = 33;
constexpr float kRace[kRaceN][2] = {
    { 1346.0f, 2335.0f }, { 1339.0f, 2270.0f }, { 1336.0f, 2210.0f }, { 1326.0f, 2172.0f }, { 1300.0f, 2150.0f }, { 1262.0f, 2142.0f },
    { 1225.0f, 2140.0f }, { 1188.0f, 2141.0f }, { 1150.0f, 2146.0f }, { 1115.0f, 2160.0f }, { 1092.0f, 2190.0f }, { 1078.0f, 2225.0f },
    { 1060.0f, 2252.0f }, { 1032.0f, 2260.0f }, { 1000.0f, 2250.0f }, { 974.0f, 2266.0f }, { 976.0f, 2300.0f }, { 1006.0f, 2318.0f },
    { 1040.0f, 2340.0f }, { 1052.0f, 2375.0f }, { 1044.0f, 2412.0f }, { 1022.0f, 2445.0f }, { 1028.0f, 2486.0f }, { 1062.0f, 2516.0f },
    { 1108.0f, 2520.0f }, { 1150.0f, 2498.0f }, { 1180.0f, 2465.0f }, { 1215.0f, 2440.0f }, { 1252.0f, 2420.0f }, { 1284.0f, 2406.0f },
    { 1316.0f, 2398.0f }, { 1338.0f, 2392.0f }, { 1350.0f, 2370.0f } };
// The access road's line: the `access` points of assets/world/home.track, in the file's order (from the south highway to
// the pit lane). NOT typed twice by hand and left: the test `[heath]` holds these against the file - the road moved in the
// junctions round of 2026-12-11 and the heath was still kept off its old line (1346, 2258) - (1556, 2262).
// heath_region.glsl kHeathAccess: the same numbers.
constexpr int kAccessN = 5;
constexpr float kAccess[kAccessN][2] = { { 1556.0f, 2262.0f }, { 1500.0f, 2281.0f }, { 1450.0f, 2268.0f }, { 1400.0f, 2258.0f }, { 1352.0f, 2258.0f } };
inline float race_clear(float x, float z) {
    float d = 1e9f;
    for (int i = 0; i < kRaceN; ++i) { const int j = (i + 1) % kRaceN; d = std::fmin(d, seg(x, z, kRace[i][0], kRace[i][1], kRace[j][0], kRace[j][1])); }
    float k = smoothstep(21.0f, 32.0f, d);
    float da = 1e9f;
    for (int i = 0; i + 1 < kAccessN; ++i) da = std::fmin(da, seg(x, z, kAccess[i][0], kAccess[i][1], kAccess[i + 1][0], kAccess[i + 1][1]));
    k *= smoothstep(14.0f, 24.0f, da);
    k *= smoothstep(13.0f, 24.0f, std::hypot(x - 1013.0f, z - 2286.0f));
    const float qx = std::fmax(std::fmax(1356.0f - x, x - 1440.0f), 0.0f), qz = std::fmax(std::fmax(2215.0f - z, z - 2300.0f), 0.0f);
    return k * smoothstep(12.0f, 24.0f, std::hypot(qx, qz));
}

// THE AIRFIELD'S HILLS (heath_region.glsl heath_air_open / heath_air_clear): drawn by hand - bands along the foot of
// the northern hills and the southern slope, blobs on the big hill's flank, the saddle, the west end's hill, a knoll
// and the valley's far side - kept off the airfield's terrace (all its paving and floors lie on it) and the plane
// spotters' viewpoint, fading toward the box's sides; on up to the snow line (not capped at 76 - 86 m).
constexpr float kAirTerrace[3][4] = { { 100.0f, -410.0f, 1455.0f, -250.0f }, { 1030.0f, -625.0f, 1455.0f, -410.0f }, { 1455.0f, -444.0f, 1510.0f, -420.0f } };   // engine/airfield.h kTerrace
constexpr float kSpot[4] = { 1052.5f, -198.0f, 1088.0f, -165.5f };                                     // assets/places/spotting/spotting.places
constexpr int kAirNN = 9, kAirSN = 6;
constexpr float kAirN[kAirNN][2] = { { 60.0f, -465.0f }, { 300.0f, -470.0f }, { 560.0f, -465.0f }, { 800.0f, -470.0f }, { 990.0f, -500.0f },
                                     { 1000.0f, -650.0f }, { 1150.0f, -665.0f }, { 1300.0f, -670.0f }, { 1420.0f, -655.0f } };
constexpr float kAirS[kAirSN][2] = { { 40.0f, -225.0f }, { 300.0f, -215.0f }, { 600.0f, -212.0f }, { 900.0f, -208.0f }, { 1040.0f, -205.0f }, { 1160.0f, -215.0f } };
inline float rect_out(float x, float z, const float* r) { return std::hypot(std::fmax(std::fmax(r[0] - x, x - r[2]), 0.0f), std::fmax(std::fmax(r[1] - z, z - r[3]), 0.0f)); }
inline bool in_air(float x, float z) { return x > kBoxAir[0] && x < kBoxAir[2] && z > kBoxAir[1] && z < kBoxAir[3]; }
inline float air_clear(float x, float z) {
    float d = std::fmin(std::fmin(rect_out(x, z, kAirTerrace[0]), rect_out(x, z, kAirTerrace[1])), rect_out(x, z, kAirTerrace[2]));
    d += 12.0f * (vn(x * (1.0f / 37.0f) + 2.3f, z * (1.0f / 37.0f) + 6.1f) - 0.5f);
    float k = smoothstep(11.0f, 30.0f, d);
    k *= smoothstep(8.0f, 18.0f, rect_out(x, z, kSpot) + 4.0f * (vn(x * (1.0f / 11.0f) + 4.4f, z * (1.0f / 11.0f) + 0.7f) - 0.5f));
    const float e = std::fmin(std::fmin(x - kBoxAir[0], kBoxAir[2] - x), std::fmin(z - kBoxAir[1], kBoxAir[3] - z));
    return k * smoothstep(10.0f, 90.0f, e + 40.0f * (vn(x * (1.0f / 47.0f) + 8.8f, z * (1.0f / 47.0f) + 3.3f) - 0.5f));
}
inline float air_region(float x, float z) {
    float dn = 1e9f, ds = 1e9f;
    for (int i = 0; i + 1 < kAirNN; ++i) dn = std::fmin(dn, seg(x, z, kAirN[i][0], kAirN[i][1], kAirN[i + 1][0], kAirN[i + 1][1]));
    for (int i = 0; i + 1 < kAirSN; ++i) ds = std::fmin(ds, seg(x, z, kAirS[i][0], kAirS[i][1], kAirS[i + 1][0], kAirS[i + 1][1]));
    const float w = 34.0f * (vn(x * (1.0f / 41.0f) + 5.2f, z * (1.0f / 41.0f) + 1.4f) - 0.5f);
    const float r = 40.0f * (vn(x * (1.0f / 90.0f) + 0.6f, z * (1.0f / 90.0f) + 7.7f) - 0.5f);
    float o = 0.88f * (1.0f - smoothstep(30.0f, 95.0f, dn + w));
    o = std::fmax(o, 0.90f * (1.0f - smoothstep(25.0f, 85.0f, ds + w)));
    o = std::fmax(o, 0.95f * blob(x, z, 930.0f, -570.0f, 140.0f + r, 70.0f));
    o = std::fmax(o, 0.95f * blob(x, z, 1010.0f, -140.0f, 110.0f + r, 60.0f));
    o = std::fmax(o, 0.85f * blob(x, z, 1140.0f, -110.0f, 90.0f + r, 50.0f));
    o = std::fmax(o, 0.80f * blob(x, z, 1400.0f, -140.0f, 70.0f + r, 40.0f));
    o = std::fmax(o, 0.90f * blob(x, z, 20.0f, -310.0f, 120.0f + r, 60.0f));
    o = std::fmax(o, 0.80f * blob(x, z, 1480.0f, -615.0f, 65.0f, 40.0f));
    return o;
}
inline float air_open(float x, float z) { const float o = air_region(x, z); return o > 0.004f ? o * air_clear(x, z) : 0.0f; }

// heath_open: 0..1, how much of the land the heath may take at (x, z).
inline float open(float x, float z) {
    float o = 0.0f;
    if (x > kBoxHill[0] && x < kBoxHill[2] && z > kBoxHill[1] && z < kBoxHill[3]) {
        float d = 1e9f;
        for (int i = 0; i + 1 < kTrackN; ++i) d = std::fmin(d, seg(x, z, kTrack[i][0], kTrack[i][1], kTrack[i + 1][0], kTrack[i + 1][1]));
        d += 26.0f * (vn(x * (1.0f / 31.0f) + 4.7f, z * (1.0f / 31.0f) + 2.2f) - 0.5f);
        o = 0.60f * (1.0f - smoothstep(12.0f, 62.0f, d));
        o = std::fmax(o, blob(x, z, kShowX, kShowZ, 150.0f + 50.0f * (vn(x * (1.0f / 90.0f) + 1.9f, z * (1.0f / 90.0f) + 8.3f) - 0.5f), 80.0f));
        o = std::fmax(o, 0.80f * blob(x, z, 1078.0f, 258.0f, 88.0f, 60.0f));
        o = std::fmax(o, 0.85f * blob(x, z, 978.0f, 267.0f, 52.0f, 36.0f));
    } else if (x > kBoxRace[0] && x < kBoxRace[2] && z > kBoxRace[1] && z < kBoxRace[3]) {
        const float e = 60.0f * (vn(x * (1.0f / 80.0f) + 6.1f, z * (1.0f / 80.0f) + 3.4f) - 0.5f);
        o = 0.78f * blob(x, z, 1168.0f, 2330.0f, 140.0f + e, 90.0f);
        o = std::fmax(o, 0.50f * blob(x, z, 1168.0f, 2330.0f, 255.0f + e, 80.0f));
        if (o > 0.004f) o *= race_clear(x, z);
    } else if (in_air(x, z)) {
        o = air_open(x, z);
    }
    return o;
}

// heath_drift: the drifts' pattern (0..1) for a share `open_k` of the land.
inline float drift(float x, float z, float open_k) {
    if (open_k <= 0.004f) return 0.0f;
    const float wx = vn(x * (1.0f / 64.0f) + 3.1f, z * (1.0f / 64.0f) + 7.7f) - 0.5f;
    const float wz = vn(x * (1.0f / 64.0f) + 9.4f, z * (1.0f / 64.0f) + 1.3f) - 0.5f;
    const float qx = x + wx * 44.0f, qz = z + wz * 44.0f;
    const float bx = (0.866f * qx + 0.5f * qz) * (1.0f / 44.0f), bz = (-0.5f * qx + 0.866f * qz) * (1.0f / 21.0f);
    const float n = 0.58f * vn(bx, bz) + 0.28f * vn(qx * (1.0f / 13.0f) + 5.5f, qz * (1.0f / 13.0f) + 0.9f)
                  + 0.14f * vn(x * (1.0f / 4.3f) + 2.4f, z * (1.0f / 4.3f) + 6.6f);
    const float th = mix(0.80f, 0.42f, saturate(open_k));
    return smoothstep(th - 0.13f, th + 0.085f, n) * smoothstep(0.0f, 0.12f, open_k);
}

// heath_cover: the heath at (x, z) on ground at height h with normal (nx, ny, nz), the water's level `water`.
inline float cover(float x, float z, float h, float ny, float nz, float water) {
    float o = open(x, z);
    if (o <= 0.004f) return 0.0f;
    const float steep = 1.0f - ny;
    const bool air = in_air(x, z);
    o = saturate(o + 0.26f * smoothstep(0.01f, 0.07f, steep) * (0.35f + 0.65f * smoothstep(-0.25f, 0.25f, nz)) - 0.08f);
    float k = drift(x, z, o);
    k *= smoothstep(water + 2.5f, water + 6.0f, h) * (1.0f - (air ? smoothstep(112.0f, 122.0f, h) : smoothstep(76.0f, 86.0f, h)));
    k *= 1.0f - (air ? smoothstep(0.18f, 0.26f, steep) : smoothstep(0.13f, 0.20f, steep));
    return k;
}

// heath_clump_colour: kind 0 the plume grass's seed heads, 1 heather, 2 the rusty tussocks.
struct Rgb { float r, g, b; };
inline Rgb lerp(Rgb a, Rgb b, float t) { return { mix(a.r, b.r, t), mix(a.g, b.g, t), mix(a.b, b.b, t) }; }
inline Rgb clump_colour(int kind, float hue, float pale, float v) {
    Rgb c;
    if (kind == 0) {
        c = hue < 0.5f ? lerp({ 0.230f, 0.050f, 0.085f }, { 0.310f, 0.090f, 0.190f }, hue * 2.0f)
                       : lerp({ 0.310f, 0.090f, 0.190f }, { 0.200f, 0.095f, 0.250f }, hue * 2.0f - 1.0f);
        if (pale > 0.90f) c = { 0.33f, 0.27f, 0.16f };
    } else if (kind == 1) {
        c = hue < 0.5f ? lerp({ 0.150f, 0.040f, 0.072f }, { 0.185f, 0.055f, 0.135f }, hue * 2.0f)
                       : lerp({ 0.185f, 0.055f, 0.135f }, { 0.125f, 0.058f, 0.160f }, hue * 2.0f - 1.0f);
        if (pale > 0.90f) c = { 0.13f, 0.085f, 0.058f };
    } else {
        c = lerp({ 0.200f, 0.075f, 0.028f }, { 0.275f, 0.135f, 0.042f }, hue);
        if (pale > 0.90f) c = { 0.29f, 0.23f, 0.10f };
    }
    const float k = 0.82f + 0.36f * v;
    return { c.r * k, c.g * k, c.b * k };
}

// THE FRINGE (heath_region.glsl heath_thin / heath_want / heath_size / heath_turf_drop / heath_ground): a drift thins
// out over several metres - fewer and smaller clumps in the ordinary grass, a few outliers, the ground's colour with them.
inline float thin(float k, float edge) { return k * mix(0.15f, 1.0f, smoothstep(0.50f, 0.90f, edge)); }
inline float want(int kind, float k) {
    if (kind == 1) return 0.10f * smoothstep(0.02f, 0.20f, k) + 0.90f * smoothstep(0.18f, 0.62f, k);
    if (kind == 2) return 0.10f * smoothstep(0.03f, 0.22f, k) + 0.90f * smoothstep(0.26f, 0.82f, k);
    return 0.25f * k + 0.75f * 4.0f * k * (1.0f - k);
}
inline float size_k(float k) { return mix(0.50f, 1.0f, smoothstep(0.08f, 0.78f, k)); }
inline float turf_drop(float k) { return 0.72f * smoothstep(0.30f, 0.86f, k); }
inline float ground_k(float k) { return smoothstep(0.20f, 0.82f, k); }

// The kinds' numbers (plant_gpu.cpp's table, scatter.h k*Shape[0]): clump height at size 1 and range (m).
// (the ground has the heath's colour by 75 m - terrain_rm_main_light.glsl -, so the low cushions need not stand far)
constexpr float kPlumeHeight = 1.15f, kPlumeRange = 150.0f;
constexpr float kHeatherHeight = 0.40f, kHeatherRange = 110.0f;
constexpr float kTussockRange = 120.0f;
// The share of the turf's candidates left standing in heath of cover k (tuft_place.comp "THE TURF IN THE HEATH"):
// grass between the cushions, the rest gives way; in the outer fringe all of it stands.
inline float turf_keep(float k) { return 1.0f - turf_drop(saturate(k)); }

inline bool hook_off() { static const bool b = std::getenv("VIBE_NO_HEATH") != nullptr; return b; }      // VIBE_NO_HEATH=1: no heath - no plume grass, heather or tussocks, the turf and the ground as before (A/B, timings)

} // namespace vibe::heath
