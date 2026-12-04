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

}  // namespace vibe::soil_tracks
