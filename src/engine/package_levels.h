#pragma once
// WHAT IS DRAWN OF A STREAMED PLACE PACKAGE, AND WHICH BAYS HAVE A CAR (2026-12-09; engine/place_package.h format 2;
// the game's side: vk_engine/places/package_stream.cpp). Numbers only - no engine types: tests/test_package_levels.cpp.
// These rules were the shopping centre's own (the first place made in several levels); they are every package's now.

#include <algorithm>
#include <cmath>

namespace vibe::pkg_levels {

// The distance from a point to a box on the ground (0 inside): x0, z0, x1, z1.
inline float rect_distance(float x, float z, float x0, float z0, float x1, float z1) {
    const float dx = (std::max)((std::max)(x0 - x, x - x1), 0.0f), dz = (std::max)((std::max)(z0 - z, z - z1), 0.0f);      // (in brackets: max is a macro where windows.h came first)
    return std::sqrt(dx * dx + dz * dz);
}

// THE LEVEL BY DISTANCE, with slack both ways. Levels are numbered nearest first; level i (all but the last) is
// entered within in[i] and left beyond out[i] (out > in, and in[i + 1] > out[i]). `now`: the level drawn until now
// (-1: none yet). A point between an `in` and its `out` keeps what it has: no flicker at a boundary.
inline int pick_level(int now, float d, const float* in, const float* out, int levels) {
    if (levels <= 1) return 0;
    int lo = levels - 1, hi = levels - 1;       // lo: the nearest level `d` still allows; hi: the level `d` asks for
    for (int i = 0; i + 1 < levels; ++i) if (d <= out[i]) { lo = i; break; }
    for (int i = 0; i + 1 < levels; ++i) if (d < in[i]) { hi = i; break; }
    if (now < 0) return hi;
    return std::clamp(now, lo, hi);
}
// A STREAM NOT READ FROM THE AIR (`stream .. below <m>`, 2026-12-11: the shopping centre's inside - 276 parts, 405 000
// triangles - was read whenever the eye came within 180 m of the building, also flying straight over its roof, and the
// frame it landed in took 20 - 25 ms). The distance a stream's read / free is judged by: `dist` (to its box, height over
// the top counted) while the eye is no more than `below` over the box's top; higher than that it is at least `read`
// plus the metres over the limit - never read from up there, and one that is in is given back once the eye is
// (free - read) over the limit, as it is (free - read) beyond `read` on the ground: no flicker at the limit.
inline float read_distance(float dist, float over_top, float below, float read) {
    return below > 0.0f && over_top > below ? std::max(dist, read + (over_top - below)) : dist;
}
// Shown within `in`, gone beyond `out` (out > in), as it was between.
inline bool shown(bool now, float d, float in, float out) { return d < in ? true : d > out ? false : now; }

// WHICH BAYS HAVE A CAR. The same every run: by the bay's number, `take_far` of them where `toward` is 0 (the rows
// farthest from the doors) to `take_near` where it is 1.
inline unsigned bay_hash(int bay) { unsigned h = (unsigned(bay) + 7u) * 2654435761u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13; return h; }
inline bool bay_taken(int bay, float toward, float take_far, float take_near) {
    const float want = take_far + (take_near - take_far) * (toward < 0.0f ? 0.0f : toward > 1.0f ? 1.0f : toward);
    return float(bay_hash(bay) & 1023u) < want * 1024.0f;
}
// The car in a taken bay: which of the game's `kinds` car models (the sixth - a van - one in eight), which of
// `paints` colours, and whether it is backed in (one in eight).
struct BayCar { int kind, paint; bool backed; };
inline BayCar bay_car(int bay, int kinds, int paints) {
    const unsigned h = bay_hash(bay * 3 + 1);
    BayCar c;
    c.backed = ((h >> 3) & 7u) == 0u;
    c.kind = ((h >> 5) & 7u) == 3u ? 5 : int((h >> 17) % 5u);
    c.kind = (std::min)(c.kind, (std::max)(kinds, 1) - 1);
    c.paint = int((h >> 22) % unsigned((std::max)(paints, 1)));
    return c;
}

}  // namespace vibe::pkg_levels
