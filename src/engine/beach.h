#pragma once
// SHORESIDE'S BEACH (2026-12-06; the owner: "a nice beach near the sea near the residential town. Also
// with a cocktail bar. People on the beach (during the day; they leave in the evening)").
// The bay lies below the bluff east of Shoreside (engine/residential.h): 170 m of sand that a
// `ground slope` of assets/world/home.places (`place beach`) lays from the bluff's foot into the sea
// at 1 in 15. This header is the numbers the code shares with that file and with
// shaders/beach_place.glsl (KEEP IN STEP; tests/test_beach.cpp reads home.places and checks), the day's rule for
// its people (who is there at which hour) is src/npc/beach_day.h. No engine types.
#include <algorithm>
#include <cmath>

namespace beach {

// The model's origin (`at` of the place): the foot of the stairway, the top of the sand.
constexpr float kOriginX = 2018.0f, kOriginY = 23.0f, kOriginZ = 2667.0f;
// The slope: kOriginY at x = kOriginX down to kSlopeLowY at kSlopeLowX; level along z.
constexpr float kSlopeLowX = 2190.0f, kSlopeLowY = 11.4f;      // (the same 1 in 15 as far as 7 m under the sea: the shelf's end is out of sight)
constexpr float kRect[4] = { 2018.0f, 2625.0f, 2072.0f, 2795.0f };      // min x, min z, max x, max z (the place's outline on land; three discs round it out under the water)
constexpr float kSandBox[4] = { 2009.0f, 2616.0f, 2175.0f, 2804.0f };   // shaders/beach_place.glsl kBeachSandBox

// The sand's height inside the outline (what `ground slope` gives there).
inline float slope_y(float x) {
    const float k = std::clamp((x - kOriginX) / (kSlopeLowX - kOriginX), 0.0f, 1.0f);
    return kOriginY + (kSlopeLowY - kOriginY) * k;
}
// Where the sea (at level `sea`) meets the sand: its x.
inline float waterline_x(float sea) { return kOriginX + (kOriginY - sea) / (kOriginY - kSlopeLowY) * (kSlopeLowX - kOriginX); }
// 0..1: the bay's sand at a place (beach_place.glsl beach_sand without its ragged edge).
inline float sand(float x, float z) {
    const float d = std::max(std::max(kSandBox[0] - x, x - kSandBox[2]), std::max(kSandBox[1] - z, z - kSandBox[3]));
    const float t = std::clamp((d + 3.0f) / 4.5f, 0.0f, 1.0f);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

}  // namespace beach

