#pragma once

// Tyre tracks in the soil (2026-12-05; the owner: "also show tracks of cars", "also new tracks with displacement").
// The CPU's twin of what the GPU keeps in the tracks' window round the player (post_fx.cpp post_fx_tracks):
// track_stamp.comp adds WEAR where a wheel rolls - the rule below -, track_rim.comp makes the rut's depth from it
// (track_soil.glsl, the same formula as soil_depth here) and the rim the earth is pushed up into, and the ground
// shader (terrain_rm_pebbles.glsl track_soil, terrain_rm_main_ground.glsl / _light.glsl) presses the rut into
// soft ground - dirt roads, earth, grass, mud - as height for the screen-space displacement and as darker,
// pressed earth. Not on asphalt or paving. Tests: tests/test_road_decks.cpp [tracks].
//
// [ruts 2026-12-05] FELT, DEEPER, AND THE SAME ON EVERY MACHINE (the owner: real ruts on the race track, seen from the driving
// seat, and the car feels them). The CPU is now the AUTHORITY for the fine field: engine/soil_field.h keeps the wear in
// world-anchored chunks at the fine window's 6.25 cm, stamps it (the rule below: per pass, per kind of ground), and writes
// the texels of the window round the player into a buffer track_stamp.comp reads - so what is drawn and what the wheels
// feel (PhysicsWorld::set_ground_relief) come from the same numbers. The world's coarse tiles (25 cm, far marks) are still
// stamped by the GPU from the same stamps. Tests: tests/test_soil_ruts.cpp [ruts], tests/test_road_decks.cpp [tracks].

#include <algorithm>
#include <cmath>
#include <vector>

namespace vibe::soil_tracks {

constexpr float kWearMax = 12.0f;         // (track_stamp.comp / track_coarse.comp: never more; the kinds' caps below are under it)
constexpr float kFadeSeconds = 600.0f;    // the wear fades with this time constant (post_fx.cpp soil_decay)
constexpr float kFootPress = 0.10f;       // a foot: one pass (grass_trail.cpp)

// [ruts 2026-12-05] HOW DEEP: one curve for all ground, the KIND decides how much wear a pass adds and where it stops
// (press_of). depth = 14 cm x (1 - e^(-wear / 4)).
constexpr float kDepthFull = 0.14f;
constexpr float kWearScale = 4.0f;
inline float soil_depth(float wear) { return kDepthFull * (1.0f - std::exp(-std::max(wear, 0.0f) / kWearScale)); }
// The wear that gives `depth` (m; under kDepthFull).
inline float wear_for_depth(float depth) { return -kWearScale * std::log(1.0f - std::min(depth, 0.999f * kDepthFull) / kDepthFull); }

// THE KINDS OF GROUND a wheel presses (grass_trail.cpp asks per wheel: highway.h, the castle road, the paved pads):
//   Hard   asphalt, paving, a bridge's deck, a paved pad: no rut at all
//   Firm   a compacted dirt road (the quarry's haul road, highway::kDirtK): ~1 cm a pass, never over 3 cm
//   Loose  the race track and its access road (kTrackK), the hill track (kCutK): 2.5 cm the first pass, 6 cm after
//          three, 8.5 cm pressed after several laps (10 cm from berm to floor: the berm grows as the rut widens)
//   Field  grass, earth, the open land: 1.6 cm a pass, 3.5 cm pressed at most (4.5 cm berm to floor)
// Wet ground (the weather's standing water, weather_surface.h puddle) is MUD: a pass presses up to 1.6 x as much and
// the rut can get 1.3 x as deep (the race track in rain: 4 cm the first pass, 11 cm pressed at most).
enum class Ground : int { Hard = 0, Firm = 1, Loose = 2, Field = 3 };
struct Press { float press = 0.0f, cap = 0.0f; };          // wear a pass, the most wear (track_coarse.comp: par.z, par.w)
inline float smooth01(float e0, float e1, float x) { const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
inline Press press_of(Ground g, float puddle) {
    float p = 0.0f, d = 0.0f;
    switch (g) {
        case Ground::Hard:  return {};
        case Ground::Firm:  p = 0.30f; d = 0.030f; break;
        case Ground::Loose: p = 0.80f; d = 0.085f; break;      // (pressed 8.5 cm: drawn berm to floor ~10 cm - the berm of a rut worn wide stands higher)
        case Ground::Field: p = 0.50f; d = 0.035f; break;
    }
    const float wet = smooth01(0.1f, 0.6f, puddle);
    return { p * (1.0f + 0.6f * wet), wear_for_depth(d * (1.0f + 0.3f * wet)) };
}
// Which kind (grass_trail.cpp asks with what it knows of the place): on a bridge's deck or a paved place, on the castle
// road's paving, or on a road's asphalt (within kHardRoadD of its line, not a dirt road) - Hard; on a dirt road by its
// width class; else the open land.
inline Ground ground_kind(bool hard, bool on_dirt, float width_class) {
    if (hard) return Ground::Hard;
    if (!on_dirt) return Ground::Field;
    if (std::abs(width_class - 0.47f) < 0.02f) return Ground::Firm;       // (highway.h kDirtK: the haul road)
    return Ground::Loose;                                                 // (kTrackK 0.92 the race track, kCutK 0.33 the hill track)
}

// ONE PASS: the rut's cross-section. A wheel of half width `r` adds press x cover(d) to a place `d` from its line (once,
// as its middle passes it - soil_field.h stamp, track_coarse.comp: the same at any speed and frame rate).
constexpr float kRutInner = 0.0f;         // (the cover rises from the edge to the middle: a rounded rut, its walls not one texel steep)
inline float cover(float d, float r) { return smooth01(r, kRutInner * r, d); }
inline float wear_add(float wear, float press, float cap, float c) { return wear >= cap ? wear : std::min(wear + press * c, cap); }
// The wear after `seconds` with no wheel.
inline float wear_fade(float wear, float seconds) { return wear * std::exp(-seconds / kFadeSeconds); }

// [marks 2026-12-05] THE FADE IN STEPS. The wear lives in a HALF float (track_stamp.comp writes it to an rg16f picture, track_rim.comp
// to rgba16f), and it was faded every frame by exp(-dt / 600): 0.99999 at 165 frames a second - under the half float's
// spacing (1/2048 at 1). Written back, the GPU rounds toward zero, so every frame took one whole step of the half float off:
// a rut was gone in some 12 s instead of 10 minutes (the owner: "there are no dirt marks when driving on dirt road" - by
// the time one looked back they had faded; the made-up test car of VIBE_TEST_TRACKS went round every 7 s and hid it).
// Now the time is gathered on the CPU and the fade applied once it is kFadeStepSeconds (1 % a step, far over the spacing at
// any wear up to kWearMax); between steps the factor is exactly 1 and the stored wear does not move.
constexpr float kFadeStepSeconds = 6.0f;
// This frame's factor for the stored wear; `acc` the seconds gathered since the last step (kept by the caller).
inline float fade_step(float& acc, float dt) {
    acc += std::max(dt, 0.0f);
    if (acc < kFadeStepSeconds) return 1.0f;
    const float f = std::exp(-acc / kFadeSeconds);
    acc = 0.0f;
    return f;
}

// [marks 2026-12-05] How clearly the WEAR MARKS the ground, 0..1 (track_soil.glsl track_soil_mark - the same formula): the
// colour of the packed earth (terrain_rm_main_light.glsl) goes by this, not by the depth - a compacted dirt road's rut is
// shallow, and its marks must still show from the driving view (the owner: "there are no dirt marks when driving on dirt
// road"). [ruts] by the wear itself now (the kinds press differently): one pass of a car on any soil 0.9 - 1, a walker 0.2.
inline float mark(float wear) { return smooth01(0.0f, 0.35f, wear); }
// How far the grass stays laid down along a wheel's line (grass_trail.frag: the plants' trail is held at least at this
// while the wear lasts - without it the blades stood up again in a second and hid the ruts in a field).
constexpr float kGrassDownMax = 0.85f;
inline float grass_down(float wear) { return kGrassDownMax * mark(wear); }

// [ruts 2026-12-05] THE SHAPE THAT IS DRAWN AND FELT. The screen-space displacement can only RAISE the ground (ssdm.cpp:
// heights 0 .. kGndSsdmMax over the marched surface), so a rut is drawn the way the earth moves: its floor at the old
// ground, the earth pressed out of it standing beside it as a berm. relief = kBermGain x max(blur - depth, 0), where
// blur is the depth spread by a Gaussian of kBermSigma (track_stamp.comp across, track_rim.comp along; soil_field.h
// relief_texel the CPU's same sum) - outside a rut it is the pushed-out earth, inside 0, over a broad worn band (the
// racing line) 0 again with berms at its sides. The gain makes a single fresh rut's berm as high as the rut is deep, so
// the drop from berm to floor is soil_depth. The wheels feel this same relief (PhysicsWorld::set_ground_relief).
constexpr float kBermSigma = 0.25f;       // m
constexpr int   kBermR     = 12;          // taps either side (fine texels of 6.25 cm: 3 sigma)
constexpr float kBermGain  = 4.9f;

// [marks2 2026-12-05] Any fade of a half-float picture by a time constant `tau` (s) - the snow's refill as well
// (post_fx.cpp post_fx_tracks, tau 6 s with no snow lying, 80 s / snowfall while it falls - that one was 0.9999985 a frame
// and hit the same limit as the soil's: tracks in falling snow were gone in seconds). `folds` gathers dt / tau; the fade
// is applied once it reaches kFadeStepFolds (1 %), and is exactly 1 between. A tau of "for ever" gathers nothing.
constexpr float kFadeStepFolds = 0.01f;
inline float fade_folds(float& folds, float dt, float tau) {
    if (!(tau > 0.0f) || tau > 1e20f) return 1.0f;
    folds += std::max(dt, 0.0f) / tau;
    if (folds < kFadeStepFolds) return 1.0f;
    const float f = std::exp(-folds);
    folds = 0.0f;
    return f;
}

// [marks2 2026-12-05] THE MARKS IN THE WORLD, NOT ONLY ROUND THE CAMERA (the owner looks back down a track, or drives a
// lap, and expects the marks still there). The fine window (track_stamp.comp: 64 m, 6.25 cm texels) loses whatever is
// more than 32 m behind. Beside it the soil's wear lives in WORLD-ANCHORED TILES: kTileM x kTileM m of kTileTexels^2
// texels (25 cm), in a pool of kPoolSlots layers of one R16F array picture (8 MB: post_fx.cpp, track_coarse.comp,
// scene binding 72), found through a table of kTableN^2 entries by the tile's place mod kTableN (scene binding 73:
// tile x, tile z, slot). A tile gets a slot when a wheel first marks it and keeps it until its marks have faded
// (kTileLife) or the pool is full and it is the one marked longest ago (TilePool below, tested). So a lap of the race
// track keeps its marks for the fade time wherever the camera goes. The fine window takes what re-enters it from the
// tiles (track_stamp.comp); the ground reads the fine window close by and the tiles beyond (terrain_rm_pebbles.glsl).
constexpr int   kTileTexels = 256;
constexpr float kTileTexel  = 0.25f;
constexpr float kTileM      = float(kTileTexels) * kTileTexel;     // 64 m
constexpr int   kPoolSlots  = 64;            // 64 x 128 KB: a lap of the race track takes about 35
constexpr int   kTableN     = 64;            // (the table repeats every 4096 m: two tiles that far apart share an entry)
constexpr float kTileLife   = 2400.0f;       // s after the last mark: even the deepest ruts (wear 6) are down to a mark of 0.05
constexpr float kStampReach = 256.0f;     // m round the camera: the wheels that mark the tiles (grass_trail.cpp)
inline int wrap(int w, int n) { const int m = w % n; return m < 0 ? m + n : m; }
inline int tile_of(float x) { return int(std::floor(x / kTileM)); }
inline int table_index(int tx, int tz) { return wrap(tx, kTableN) + kTableN * wrap(tz, kTableN); }
// A wheel's half width in the tiles: at least a texel, so its line is never between two texel centres.
inline float coarse_radius(float r) { return std::max(r, kTileTexel); }

// [marks3 2026-12-05] Which wheels claim a tile: those on soil - a dirt road, the race track, grass, mud, sand, snow.
// A wheel on a hard road (asphalt within kHardRoadD of a road's line in its own measure - highway::distance, its
// junctions, ramps and bays included - or a bridge's deck) claims none: the highway's traffic had all 64 slots in
// seconds and would have pushed a lap's marks out. (jeep.cpp's own rule for rubber or dust: the same 5.7 m.)
// grass_trail.cpp asks once a car a frame; its stamps carry it (par.w), post_fx.cpp and track_coarse.comp skip them.
constexpr float kHardRoadD = 5.7f;           // highway::kPaved 5.5 + 0.2
// [paving 2026-12-05] THE PAVED PLACES THAT ARE NO ROAD LINE (the owner: the service station's terrace, the airfield's
// aprons and runway, the launch pad, the car parks still counted as soil - wheels there claimed tiles). The ground the
// drawing knows is paved: a DRIVE PAD (vk_engine.h drive_pads_: a paved yard the cars stand on - hard even where a dirt
// road's line runs over it) and a footprint the grass is CUT out of (home_grass_cuts_: the aprons, the pad, forecourts,
// plots, the car parks - hard unless a dirt road runs there: a track through a cut stays a track). One rule for the
// kind (grass_trail.cpp press_at) and the tile (claims_tile). Tests: tests/test_vehicles_all.cpp [paving].
struct Rect { float x0 = 0.0f, z0 = 0.0f, x1 = 0.0f, z1 = 0.0f; };
inline bool inside(const Rect& r, float x, float z) { return x >= r.x0 && x <= r.x1 && z >= r.z0 && z <= r.z1; }
struct Paving {
    std::vector<Rect> pads, cuts;
    bool pad_at(float x, float z) const { for (const Rect& r : pads) if (inside(r, x, z)) return true; return false; }
    bool cut_at(float x, float z) const { for (const Rect& r : cuts) if (inside(r, x, z)) return true; return false; }
};
inline bool hard_ground(bool on_deck, bool on_dirt, float road_dist, bool on_pad = false, bool on_cut = false) {
    if (on_deck || on_pad) return true;
    if (on_dirt) return false;
    return on_cut || road_dist < kHardRoadD;
}
inline bool claims_tile(bool on_dirt, float road_dist, bool on_deck, bool on_pad = false, bool on_cut = false) {
    return !hard_ground(on_deck, on_dirt, road_dist, on_pad, on_cut);
}

// Which tile has which slot (the CPU's book; the GPU has its table). ensure() gives a tile a slot: its own, a free one,
// or - the pool full, or its table entry held by a tile 4096 m away - the slot of the tile marked longest ago, which
// is then dropped (`evicted` says which slot is to be cleared). expire() frees the tiles whose marks have faded.
struct TilePool {
    struct Tile { int tx = 0, tz = 0; double last = -1e30; bool used = false; };
    Tile slot[kPoolSlots];
    int  table[kTableN * kTableN];               // slot per entry, -1 none
    TilePool() { for (int& t : table) t = -1; }
    int find(int tx, int tz) const {
        const int s = table[table_index(tx, tz)];
        return (s >= 0 && slot[s].used && slot[s].tx == tx && slot[s].tz == tz) ? s : -1;
    }
    void drop(int s) {
        if (s < 0 || !slot[s].used) return;
        int& e = table[table_index(slot[s].tx, slot[s].tz)];
        if (e == s) e = -1;
        slot[s].used = false;
    }
    // The slot for tile (tx, tz), marked at `now`; `evicted` = a slot whose old content must be cleared (or -1),
    // `changed` = the table entry changed (the GPU's copy must be written).
    int ensure(int tx, int tz, double now, int& evicted, bool& changed) {
        evicted = -1; changed = false;
        int s = find(tx, tz);
        if (s >= 0) { slot[s].last = now; return s; }
        const int e = table[table_index(tx, tz)];
        if (e >= 0 && slot[e].used) { drop(e); s = e; }          // (the entry's other tile, 4096 m away, goes)
        if (s < 0) for (int k = 0; k < kPoolSlots; ++k) if (!slot[k].used) { s = k; break; }
        if (s < 0) {                                              // (full: the one marked longest ago)
            s = 0;
            for (int k = 1; k < kPoolSlots; ++k) if (slot[k].last < slot[s].last) s = k;
            drop(s);
        }
        slot[s] = Tile{ tx, tz, now, true };
        table[table_index(tx, tz)] = s;
        evicted = s; changed = true;                              // (a slot newly given: cleared before it is stamped)
        return s;
    }
    // Frees the tiles not marked for kTileLife; returns how many.
    int expire(double now) {
        int n = 0;
        for (int k = 0; k < kPoolSlots; ++k) if (slot[k].used && now - slot[k].last > kTileLife) { drop(k); ++n; }
        return n;
    }
    int used() const { int n = 0; for (const Tile& t : slot) n += t.used ? 1 : 0; return n; }
};

}  // namespace vibe::soil_tracks
