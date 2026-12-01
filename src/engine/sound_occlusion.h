#pragma once
// WHAT IS BETWEEN (2026-12-01): the maths of the sound environment's main processor - for one
// source, what stands between it and the listener's ear and what that does to the sound. Plain
// functions of numbers (no engine, no audio library): vk_engine/sound_env.cpp gathers the
// geometry (the land's height along the line, the level's walls and buildings, anything with a
// collider found by physics rays, the trees that stand, the woods) and the listener's and the
// source's enclosure (a car's cabin, a room); this file turns that into a loudness and a tone,
// and tests/test_sound_occlusion.cpp checks it. docs/ARCHITECTURE.md "Sound in space".
//
// Two bands carry the whole answer: LOW (kLoHz, the rumble an engine or a shot keeps through a
// wall) and HIGH (kHiHz, the hiss and bite that any obstacle takes first). Each obstacle is a
// loss in dB in each band; paths that run side by side (over the top, round the sides, through
// the wall) add as energy; obstacles one after the other multiply. At the end the two band
// gains become one gain and one low-pass corner (to_result), which is what the spatialiser's
// voice has (sound_dsp.h: a gain and two one-pole stages).
//
//   OVER AND ROUND   diffraction by the path difference z (how much longer the way over the
//                    edge is than the straight line; < 0 when the line clears it) - the
//                    standard outdoor formula (ISO 9613-2): 10 log10(3 + 20 z / lambda * C3),
//                    C3 > 1 for a thick obstacle (two edges e metres apart: a building, a ridge
//                    with a flat top), capped. Low notes bend round, high ones do not.
//                    THE LAND: the "rubber band" over the height profile along the line (the
//                    upper hull of ear, ground and source): one ridge is one edge, a mountain
//                    or a row of hills several (e = from the first to the last).
//                    A BOX (a wall, a building): its top joins the land's profile, and round
//                    its two sides in plan (each a path of its own).
//   THROUGH          transmission loss by material and thickness (a wall, a building's two
//                    faces, glass, a car's body, rock - which lets nothing through).
//   TREES            foliage along the line (the standard's dB a metre through woods, up to
//                    200 m) and each trunk and crown near the line scatters a little of the
//                    highs: one tree is barely there, a row of them is.
//   ENCLOSURE        the listener in a car's cabin (closed, or doors and windows open, a window
//                    broken) or in a room; the source in a room the listener is not in: a wall
//                    between them both ways - lower and much duller.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace vibe::sound_occl {

constexpr float kC    = 343.0f;     // speed of sound (m/s)
constexpr float kLoHz = 200.0f;     // the low band
constexpr float kHiHz = 2000.0f;    // the high band
// Diffraction caps (dB) - the standard's 20 / 25 for the low band; the high band's are higher
// (beyond the edge, wind and turbulence scatter mostly low-energy highs into the shadow, and the
// longer way over a hill loses more to the ground): what makes a hill sound like a hill - the
// rumble comes over, the rest does not.
constexpr float kCapLoSingle = 20.0f, kCapLoDouble = 25.0f;
constexpr float kCapHiSingle = 26.0f, kCapHiDouble = 34.0f;
constexpr float kRidgeExtraHiDb = 3.0f;       // each edge beyond the second (a row of hills): this much more off the highs ...
constexpr float kRidgeExtraLoDb = 1.0f;       // ... and the lows
constexpr float kRidgeExtraMaxDb = 12.0f;
constexpr float kRidgeFullZ = 10.0f;          // ... in full once the way over is this much longer than the line (m)
// Trees.
constexpr float kWoodsLoDbM = 0.04f, kWoodsHiDbM = 0.08f;     // foliage, dB a metre (ISO 9613-2 Annex A, 250 Hz / 2 kHz)
constexpr float kWoodsFromM = 10.0f, kWoodsMaxM = 200.0f;     // less than this much woods: nothing; beyond the last: no more
constexpr float kTreeLoDb = 0.15f, kTreeHiDb = 1.1f;          // a trunk and its crown near the line
constexpr int   kTreesMax = 16;
// The grazing ray: a straight line that passes this close over an edge is still a little less loud.

enum class Mat : uint8_t {
    Wall,       // a wall of brick or concrete (one face, with what leaks round doors and windows)
    Building,   // a building through: two faces and what is between
    Thin,       // glass, a board, a fence, a sheet of metal
    Rock,       // rock, earth, a thick solid: nothing goes through
    CarBody,    // a car between: its shell and glass twice (and round it is easy)
};
// What a material lets through (dB lost, low and high band).
struct Loss { float lo_db = 0.0f, hi_db = 0.0f; };
inline Loss transmission(Mat m) {
    switch (m) {
        case Mat::Wall:     return { 22.0f, 40.0f };
        case Mat::Building: return { 30.0f, 50.0f };
        case Mat::Thin:     return { 8.0f, 22.0f };
        case Mat::Rock:     return { 60.0f, 80.0f };
        case Mat::CarBody:  return { 4.0f, 12.0f };
    }
    return {};
}
// What a solid of this thickness (m) along the line is, when nothing else says.
inline Mat material_of(float thickness_m, bool moving) {
    if (moving) return Mat::CarBody;
    if (thickness_m < 0.35f) return Mat::Thin;
    if (thickness_m < 1.5f) return Mat::Wall;
    if (thickness_m < 25.0f) return Mat::Building;
    return Mat::Rock;
}
// The listener's (or the source's) enclosure: what its walls do to everything outside it.
constexpr Loss kCabinClosed{ 10.0f, 26.0f };    // a closed car: body, glass and seals
constexpr Loss kCabinOpen  { 1.5f, 3.0f };      // every door and window open
constexpr Loss kRoom       { 18.0f, 34.0f };    // a room: walls, windows, a door

// Energy in two bands (1: all of it).
struct Band {
    float lo = 1.0f, hi = 1.0f;
    Band operator*(Band b) const { return { lo * b.lo, hi * b.hi }; }
    Band operator+(Band b) const { return { lo + b.lo, hi + b.hi }; }
    Band operator*(float k) const { return { lo * k, hi * k }; }
};
inline float db_to_energy(float db) { return std::pow(10.0f, -db / 10.0f); }
inline Band band(Loss l) { return { db_to_energy(l.lo_db), db_to_energy(l.hi_db) }; }
inline Band least(Band a, Band b) { return { (std::min)(a.lo, b.lo), (std::min)(a.hi, b.hi) }; }
// A cabin with `open` 0 (shut) .. 1 (all open): the openings let through what they let through.
inline Band cabin(float open) {
    open = std::clamp(open, 0.0f, 1.0f);
    return band(kCabinClosed) * (1.0f - open) + band(kCabinOpen) * open;
}

// THE ENCLOSURES OF ONE LINE (2026-12-01, "car sound way too low when driving myself"): what the
// listener's enclosure and the source's do to it. RULE: a source ON THE LISTENER'S OWN VEHICLE (its
// engine and gearbox, its tyres and the road under them, a blow to its body, its horn) is inside that
// cabin with the listener - or, in a chase view, is the car the listener rides with: the cabin never
// muffles it, and the car's own body is never "between" (sound_env.cpp skips it). Everything else
// outside a closed cabin loses kCabinClosed (open doors, windows, the open jeep: less).
struct Enclosures {
    bool  cabin = false;          // the listener sits in a car's cabin (the driver's seat view)
    float cabin_open = 0.0f;      // its openings: 0 shut .. 1 open
    bool  room = false;           // the listener is in a room ...
    bool  with_ear = false;       // ... and the source is in that same room
    bool  source_room = false;    // the source is in a room the listener is not in
    bool  own_vehicle = false;    // the source is on the listener's own vehicle
};
inline Band enclosures(const Enclosures& e, uint16_t* what = nullptr);

// DIFFRACTION (dB lost) at `hz` for path difference z (m) and e (m) between the first and last edge.
inline float barrier_db(float z, float e, float hz, float cap_single, float cap_double) {
    const float lambda = kC / hz;
    float c3 = 1.0f;
    if (e > 0.01f) { const float q = (5.0f * lambda / e) * (5.0f * lambda / e); c3 = (1.0f + q) / (1.0f / 3.0f + q); }
    const float x = 3.0f + 20.0f / lambda * c3 * z;
    if (x <= 1.0f) return 0.0f;
    return (std::min)(10.0f * std::log10(x), e > 0.01f ? cap_double : cap_single);
}
inline Band barrier(float z, float e, int edges = 1) {
    if (z < -50.0f) return {};
    float lo = barrier_db(z, e, kLoHz, kCapLoSingle, kCapLoDouble);
    float hi = barrier_db(z, e, kHiHz, kCapHiSingle, kCapHiDouble);
    if (edges > 2 && z > 0.0f) {
        // (a smooth rounded slope bends the band at many small kinks: that is one long edge, not a
        // row of hills - the extra comes in only as the way over grows long, full at kRidgeFullZ)
        const float k = std::clamp(z / kRidgeFullZ, 0.0f, 1.0f);
        lo += k * (std::min)(kRidgeExtraLoDb * float(edges - 2), kRidgeExtraMaxDb * 0.5f);
        hi += k * (std::min)(kRidgeExtraHiDb * float(edges - 2), kRidgeExtraMaxDb);
    }
    return { db_to_energy(lo), db_to_energy(hi) };
}

// THE WAY OVER: a profile in the vertical plane through the line - s the horizontal distance
// from the ear, h the height. a: the ear (s 0), b: the source (s = its horizontal distance),
// pts: the obstacles' tops between them in order of s (the ground, a box's top at its two faces).
struct Pt { float s = 0.0f, h = 0.0f; };
struct Over {
    float z = -1.0e3f;      // the path difference (m; < 0: the line clears everything by that much)
    float e = 0.0f;         // from the first edge to the last (m; 0: one edge or none)
    int   edges = 0;        // how many edges the way over bends at (0: the line is clear)
};
inline float dist(Pt a, Pt b) { return std::sqrt((a.s - b.s) * (a.s - b.s) + (a.h - b.h) * (a.h - b.h)); }
inline Over over_the_top(Pt a, Pt b, const Pt* pts, size_t n) {
    Over o;
    const float d = dist(a, b);
    if (n == 0 || d < 1.0e-3f) return o;
    // the upper hull of a, pts, b (in order of s): the tightest band from the ear to the source over everything
    std::vector<Pt> hull;
    hull.reserve(n + 2);
    auto push = [&](Pt p) {
        while (hull.size() >= 2) {
            const Pt h0 = hull[hull.size() - 2], h1 = hull.back();
            const float cross = (h1.s - h0.s) * (p.h - h0.h) - (h1.h - h0.h) * (p.s - h0.s);
            if (cross >= 0.0f) hull.pop_back(); else break;
        }
        hull.push_back(p);
    };
    push(a);
    for (size_t i = 0; i < n; ++i) if (pts[i].s > a.s && pts[i].s < b.s) push(pts[i]);
    push(b);
    if (hull.size() > 2) {
        float L = 0.0f;
        for (size_t i = 1; i < hull.size(); ++i) L += dist(hull[i - 1], hull[i]);
        o.z = L - d;
        o.edges = int(hull.size()) - 2;
        for (size_t i = 2; i + 1 < hull.size(); ++i) o.e += dist(hull[i - 1], hull[i]);
        return o;
    }
    // nothing above the line: how close it comes (the point highest above the line)
    float best = -1.0e9f; Pt bp{};
    for (size_t i = 0; i < n; ++i) {
        if (pts[i].s <= a.s || pts[i].s >= b.s) continue;
        const float line = a.h + (b.h - a.h) * (pts[i].s - a.s) / (b.s - a.s);
        if (pts[i].h - line > best) { best = pts[i].h - line; bp = pts[i]; }
    }
    if (best > -1.0e8f) o.z = -(dist(a, bp) + dist(bp, b) - d);
    return o;
}

// THE WAY ROUND a box in plan (x, z): from a to b past its corners on one side and the other.
// Returns the two path differences (m; a huge number when that side has no way: the segment does
// not cross the box at all is not asked) and each side's e (between its first and last corner).
struct Round { float z[2] = { 1.0e9f, 1.0e9f }; float e[2] = { 0.0f, 0.0f }; };
inline bool segment_cuts_rect(float ax, float az, float bx, float bz, float lx, float lz, float hx, float hz) {
    // (the open rectangle shrunk a hair: a path along an edge or through a corner is not inside)
    constexpr float eps = 1.0e-3f;
    lx += eps; lz += eps; hx -= eps; hz -= eps;
    float t0 = 0.0f, t1 = 1.0f;
    const float d[2] = { bx - ax, bz - az }, o[2] = { ax, az }, lo[2] = { lx, lz }, hi[2] = { hx, hz };
    for (int k = 0; k < 2; ++k) {
        if (std::abs(d[k]) < 1.0e-7f) { if (o[k] <= lo[k] || o[k] >= hi[k]) return false; continue; }
        float u0 = (lo[k] - o[k]) / d[k], u1 = (hi[k] - o[k]) / d[k];
        if (u0 > u1) std::swap(u0, u1);
        t0 = (std::max)(t0, u0); t1 = (std::min)(t1, u1);
        if (t0 >= t1) return false;
    }
    return true;
}
inline Round round_the_sides(float ax, float az, float bx, float bz, float lx, float lz, float hx, float hz) {
    Round r;
    const float cx[4] = { lx, hx, hx, lx }, cz[4] = { lz, lz, hz, hz };      // corners in turn round the box
    const float dx = bx - ax, dz = bz - az, d = std::sqrt(dx * dx + dz * dz);
    if (d < 1.0e-3f) return r;
    auto len = [](float x0, float z0, float x1, float z1) { return std::sqrt((x1 - x0) * (x1 - x0) + (z1 - z0) * (z1 - z0)); };
    auto side = [&](int i) { return (dx * (cz[i] - az) - dz * (cx[i] - ax)) > 0.0f ? 0 : 1; };
    for (int i = 0; i < 4; ++i) {
        // by one corner
        if (!segment_cuts_rect(ax, az, cx[i], cz[i], lx, lz, hx, hz) && !segment_cuts_rect(cx[i], cz[i], bx, bz, lx, lz, hx, hz)) {
            const float z = len(ax, az, cx[i], cz[i]) + len(cx[i], cz[i], bx, bz) - d;
            if (z < r.z[side(i)]) { r.z[side(i)] = z; r.e[side(i)] = 0.0f; }
        }
        // by two corners next to each other (along one face)
        for (int j : { (i + 1) & 3, (i + 3) & 3 }) {
            if (side(i) != side(j)) continue;
            if (segment_cuts_rect(ax, az, cx[i], cz[i], lx, lz, hx, hz) || segment_cuts_rect(cx[j], cz[j], bx, bz, lx, lz, hx, hz)) continue;
            const float e = len(cx[i], cz[i], cx[j], cz[j]);
            const float z = len(ax, az, cx[i], cz[i]) + e + len(cx[j], cz[j], bx, bz) - d;
            if (z < r.z[side(i)]) { r.z[side(i)] = z; r.e[side(i)] = e; }
        }
    }
    return r;
}

// Trees along the line: metres of woods it runs through, and trunks (with their crowns) near it.
inline Band foliage(float woods_m, int trees) {
    float lo = 0.0f, hi = 0.0f;
    if (woods_m > kWoodsFromM) {
        const float m = (std::min)(woods_m, kWoodsMaxM);
        // (10 .. 20 m: the standard's 1 dB, rising into the dB a metre beyond)
        lo = (std::max)(1.0f * std::clamp((m - kWoodsFromM) / 10.0f, 0.0f, 1.0f), kWoodsLoDbM * m);
        hi = (std::max)(1.0f * std::clamp((m - kWoodsFromM) / 10.0f, 0.0f, 1.0f), kWoodsHiDbM * m);
    }
    const int t = std::clamp(trees, 0, kTreesMax);
    lo += kTreeLoDb * float(t); hi += kTreeHiDb * float(t);
    return { db_to_energy(lo), db_to_energy(hi) };
}

// What is found between, bit by bit (the log, the F9 view).
enum : uint16_t {
    kLand = 1, kWall = 2, kBuilding = 4, kSolid = 8, kCar = 16, kTrees = 32, kWoods = 64,
    kInCabin = 128, kInRoom = 256, kSourceInRoom = 512,
};
inline Band enclosures(const Enclosures& e, uint16_t* what) {
    uint16_t w = 0;
    Band b{};
    if (e.own_vehicle) { if (what) *what = 0; return b; }        // (in the cabin with the listener, or the car ridden with)
    if (e.cabin) { b = b * cabin(e.cabin_open); w |= kInCabin; }
    else if (e.room && !e.with_ear) { b = b * band(kRoom); w |= kInRoom; }
    if (e.source_room) { b = b * band(kRoom); w |= kSourceInRoom; }
    if (what) *what = w;
    return b;
}

// The answer for one source.
struct Result {
    float gain = 1.0f;          // amplitude (1: nothing between)
    float cutoff_hz = 20000.0f; // the low-pass that gives the high band its share
    float blocked = 0.0f;       // 0 clear .. 1 nothing of the highs comes through (for a HUD, the log)
    float lo_db = 0.0f, hi_db = 0.0f;   // the two bands' loss (dB)
    uint16_t what = 0;          // the k* bits above
    // the detail (the log)
    float land_z = -1.0e3f; int land_edges = 0;
    int   boxes = 0, trees = 0;
    float woods_m = 0.0f, solid_share = 0.0f, solid_m = 0.0f;
    float cost_us = 0.0f;
};
// Two bands' energy -> what the voice has: a gain and a low-pass corner. The voice's low-pass is
// two one-pole stages (|H(f)| = 1 / (1 + (f / fc)^2), fc = 1.554 x the corner given: the pair is
// 3 dB down at the corner); its corner is put where the high band falls short of the low by what
// the obstacles took, and the gain lifts the low band back to its own loss.
constexpr float kPairK = 1.554f;
constexpr float kMinCorner = 300.0f;
inline float pair_response(float f, float corner_hz) { const float q = f / (kPairK * corner_hz); return 1.0f / (1.0f + q * q); }
inline Result to_result(Band b) {
    Result r;
    const float lo = std::clamp(b.lo, 1.0e-10f, 1.0f), hi = std::clamp(b.hi, 1.0e-10f, 1.0f);
    r.lo_db = -10.0f * std::log10(lo); r.hi_db = -10.0f * std::log10(hi);
    const float g_lo = std::sqrt(lo), g_hi = std::sqrt(hi);
    const float ratio = g_hi / g_lo;              // amplitude: the highs against the lows
    if (ratio >= 0.97f) { r.gain = g_lo; r.cutoff_hz = 20000.0f; }
    else {
        // pair_response(kHiHz)/pair_response(kLoHz) = ratio, solved for the corner (by halving: it is monotone)
        // (not under kMinCorner: below it the lows themselves would go and the gain would have to
        // lift the deepest rumble to make up for it - the band's loss is then the gain's alone)
        float lo_c = kMinCorner, hi_c = 20000.0f;
        if (pair_response(kHiHz, lo_c) / pair_response(kLoHz, lo_c) >= ratio) hi_c = lo_c;
        for (int i = 0; i < 40 && hi_c > lo_c * 1.0001f; ++i) {
            const float c = std::sqrt(lo_c * hi_c);
            (pair_response(kHiHz, c) / pair_response(kLoHz, c) < ratio ? lo_c : hi_c) = c;
        }
        r.cutoff_hz = std::sqrt(lo_c * hi_c);
        r.gain = (std::min)(g_lo / pair_response(kLoHz, r.cutoff_hz), 1.0f);
    }
    r.blocked = std::clamp(1.0f - g_hi, 0.0f, 1.0f);
    return r;
}
// The outside's sound AT THE EAR (the wind and the leaves, the crickets, the rain's hiss - placed at the
// listener, so no line is looked at) heard from a car's cabin: the cabin's own rule, nothing else.
inline Result outside_at_ear_in_cabin(float cabin_open) {
    Enclosures e; e.cabin = true; e.cabin_open = cabin_open;
    return to_result(enclosures(e));
}

// The bits as the F9 view's letters: L W B S C T F (land, wall, building, solid, car, trees, forest), c r s.
inline std::string letters(uint16_t what) {
    static const char kL[] = "LWBSCTFcrs";
    std::string s;
    for (int i = 0; i < 10; ++i) if (what & (1u << i)) s += kL[i];
    return s.empty() ? "-" : s;
}

inline std::string describe(const Result& r) {
    char b[320];
    std::string w;
    static const char* kName[] = { "land", "wall", "building", "solid", "car", "trees", "woods", "in-cabin", "in-room", "source-in-room" };
    for (int i = 0; i < 10; ++i) if (r.what & (1u << i)) { if (!w.empty()) w += '+'; w += kName[i]; }
    std::snprintf(b, sizeof(b), "%s: land z %.2f m (%d edges), %d boxes, solids %.0f%% (%.1f m), %d trees, %.0f m woods -> low -%.1f dB, high -%.1f dB = gain %.3f, low-pass %.0f Hz (%.0f us)",
                  w.empty() ? "clear" : w.c_str(), double(r.land_z), r.land_edges, r.boxes, double(r.solid_share * 100.0f), double(r.solid_m), r.trees, double(r.woods_m),
                  double(r.lo_db), double(r.hi_db), double(r.gain), double(r.cutoff_hz), double(r.cost_us));
    return b;
}

}  // namespace vibe::sound_occl
