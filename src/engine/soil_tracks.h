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

}  // namespace vibe::soil_tracks
