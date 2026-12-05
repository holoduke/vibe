#pragma once

// Tyre tracks in the soil (2026-12-05; the owner: "also show tracks of cars", "also new tracks with displacement").
// The CPU's twin of what the GPU keeps in the tracks' window round the player (post_fx.cpp post_fx_tracks):
// track_stamp.comp adds WEAR where a wheel rolls - the rule below -, track_rim.comp makes the rut's depth from it
// (track_soil.glsl, the same formula as soil_depth here) and the rim the earth is pushed up into, and the ground
// shader (terrain_rm_pebbles.glsl track_soil, terrain_rm_main_ground.glsl / _light.glsl) presses the rut into
// soft ground - dirt roads, earth, grass, mud - as height for the screen-space displacement and as darker,
// pressed earth. Not on asphalt or paving. Tests: tests/test_road_decks.cpp [tracks].
//
// The tracks are DRAWN ONLY: a car's physics does not feel them (the ground the physics has is the shelf and the
// land; the ruts live on the GPU in a 64 m window that follows the player).

#include <algorithm>
#include <cmath>

namespace vibe::soil_tracks {

constexpr float kWearMax = 6.0f;          // (track_stamp.comp: min(W, 6))
constexpr float kFadeSeconds = 600.0f;    // the wear fades with this time constant (post_fx.cpp soil_decay)
constexpr float kCarPress = 1.0f;         // a car's tyre: one pass adds about this much wear (grass_trail.cpp)
constexpr float kFootPress = 0.25f;       // a foot

// How deep the rut is that `wear` presses into firm soil (m): about 1.7 cm after one pass, 3 cm after three.
inline float soil_depth(float wear) { return 0.035f * (1.0f - std::exp(-0.7f * wear)); }

// One frame of one wheel at one place: `cover` how much of the place the tyre covers (0..1, track_stamp.comp's
// smoothstep from its edge), `moved` how far the wheel went this frame (m), `r` its half width. A pass adds about
// `press` whatever the speed - 0.73 of it at walking pace, 1.05 at 20 m/s (a slow wheel covers a place for many
// frames, a little each); a wheel that stands adds nothing.
inline float wear_add(float wear, float press, float cover, float moved, float r) {
    return std::min(wear + press * cover * moved / (moved + 2.0f * r), kWearMax);
}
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

// [marks 2026-12-05] How clearly a rut of `depth` (soil_depth) MARKS the ground, 0..1 (track_soil.glsl track_soil_mark - the same
// formula): the colour of the packed earth (terrain_rm_main_light.glsl) goes by this, not by the depth the ground's softness
// leaves - a dirt road's packed body takes 60 % of the depth, and its marks were too faint to see from the driving view
// (the owner: "there are no dirt marks when driving on dirt road"). One pass of a car 0.8 - 1, a walker 0.2.
inline float mark(float depth) {
    const float x = std::clamp(depth / (0.035f * 0.55f), 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}
// How far the grass stays laid down along a wheel's line (grass_trail.frag: the plants' trail is held at least at this
// while the wear lasts - without it the blades stood up again in a second and hid the ruts in a field).
constexpr float kGrassDownMax = 0.85f;
inline float grass_down(float wear) { return kGrassDownMax * mark(soil_depth(wear)); }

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
inline bool claims_tile(bool on_dirt, float road_dist, bool on_deck) {
    if (on_deck) return false;
    return on_dirt || road_dist >= kHardRoadD;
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
