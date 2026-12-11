#pragma once
// GUNSHOTS BY DISTANCE AND SURROUNDINGS (2026-12-11, agent "gunsfx"; docs/ARCHITECTURE.md "Weapon sounds").
//
// A shot is not one sound heard louder or softer: close by it is a sharp, loud report with the gun's
// own action in it; at a hundred metres the crack is gone and the body and the surroundings' answer
// are what is heard; far off in open land a dull thump; far off among hills or buildings a crack
// followed by long rolling echoes off the slopes. Each of those is its own recording-like LAYER
// (engine/gunfire_synth.h makes them; assets/sounds/weapons/), and a shot heard from somewhere is a
// blend of them chosen here - plain functions of numbers, checked by tests/test_gun_sound.cpp:
//
//   layers(d, echo)   the four layers' gains (equal power) for a shot d metres away, with `echo`
//                     0 open land .. 1 hills / mountains / between buildings round the listener:
//                       CLOSE     full to kCloseFullM, gone at kCloseGoneM
//                       MID       between them and the far ones (30 .. 150 m)
//                       FAR       from kFarFromM, full at kFarFullM; shared between OPEN and HILLS by echo
//   level(d)          the loudness by distance (a shot carries: -11 dB at 400 m, silent beyond kHearM)
//   air_cutoff_hz(d)  the air's low-pass on top (the far layers are dull already: half of it)
//   delay_s(d)        the speed of sound: a far shot is heard after its flash
//   occ_gain/_cutoff   what is between (a hill, a building), softened: a shot carries over a rise
//   echo_amount(...)  the surroundings' measures (vk_engine/sound_env.cpp) to one number for layers()
//
// THE BULLET GOING PAST: a bullet that passes within kPassRadiusM of the listener without hitting
// gives a short supersonic crack (or a whiz, further out) from the point where it was nearest -
// at most one every kPassGapS (a burst is not a row of cracks: "don't overdo that"), at a moderate
// level that falls with the miss distance. closest() finds that point on one step of the bullet's
// flight; PassGate is the rate limit.
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::gun_sound {

enum class Weapon : uint8_t { Rifle, Pistol };
enum Layer : int { Close = 0, Mid, FarOpen, FarHills, kLayers };

// --- which layer, by distance (m) ---
constexpr float kCloseFullM = 15.0f;    // only the close report up to here
constexpr float kCloseGoneM = 45.0f;    // ... none of it beyond
constexpr float kFarFromM   = 110.0f;   // the far layers come in here ...
constexpr float kFarFullM   = 220.0f;   // ... and are all that is heard from here
// --- the surroundings: echo 0 open .. 1 closed in by hills / buildings ---
constexpr float kEchoFrom   = 0.15f;    // under this: open land, the open far layer only
constexpr float kEchoFull   = 0.55f;    // over this: the rolling echoes only
// --- loudness ---
constexpr float kRefM       = 25.0f;    // level(d) = (1 + d / kRefM)^-kFallPow
constexpr float kFallPow    = 0.45f;    // (set by the recording: a shot has to stand over the land's own sound - wind, birds, -30 .. -38 dBFS)
constexpr float kFadeFromM  = 1300.0f;  // a window to nothing ...
constexpr float kHearM      = 1800.0f;  // ... ends here: a shot further off is not played
// --- the air ---
constexpr float kAirTopHz   = 18000.0f; // cutoff(d) = top x exp(-d / kAirLenM), not under kAirMinHz
constexpr float kAirLenM    = 500.0f;
constexpr float kAirMinHz   = 700.0f;
constexpr float kSpeedOfSound = 343.0f;
// --- what is between (sound_occlusion.h) ---
constexpr float kOccFloor   = 0.60f;    // a hill or a building between takes at most this much of a shot (-4.4 dB) ...
constexpr float kOccMinHz   = 1200.0f;  // ... and its highs down to here at the most: a shot is loud and carries over a rise
                                        // (the full occlusion made a 400 m shot over a low hump 21 dB quieter and 300 Hz dull)
// --- the bullet going past ---
constexpr float kPassRadiusM  = 4.0f;   // nearer than this: heard
constexpr float kPassMinMissM = 0.4f;   // nearer than this it hit (the shooter's dice said so): no pass-by
constexpr float kPassFromGunM = 6.0f;   // not within this of the muzzle (the shooter's own ear, a man beside him)
constexpr float kPassGapS     = 0.4f;   // at most one pass-by in this long
constexpr float kPassLevel    = 0.42f;  // its level at the nearest (moderate: under a close report's 1)

inline float smooth(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

struct Mix { float g[kLayers] = { 0.0f, 0.0f, 0.0f, 0.0f }; };

// The layers' gains: weights that sum to 1, played as their square roots (uncorrelated sounds
// cross-faded at equal power: no dip in the middle of a fade).
inline Mix layers(float d, float echo) {
    d = (std::max)(d, 0.0f);
    const float w_close = 1.0f - smooth(kCloseFullM, kCloseGoneM, d);
    const float w_far   = smooth(kFarFromM, kFarFullM, d);
    const float w_mid   = (std::max)(0.0f, 1.0f - w_close - w_far);
    const float hills = smooth(kEchoFrom, kEchoFull, echo);
    Mix m;
    m.g[Close]    = std::sqrt(w_close);
    m.g[Mid]      = std::sqrt(w_mid);
    m.g[FarOpen]  = std::sqrt(w_far * (1.0f - hills));
    m.g[FarHills] = std::sqrt(w_far * hills);
    return m;
}

inline float level(float d) {
    d = (std::max)(d, 0.0f);
    return std::pow(1.0f + d / kRefM, -kFallPow) * (1.0f - smooth(kFadeFromM, kHearM, d));
}
inline float air_cutoff_hz(float d) { return (std::max)(kAirTopHz * std::exp(-(std::max)(d, 0.0f) / kAirLenM), kAirMinHz); }
inline float delay_s(float d) { return (std::max)(d, 0.0f) / kSpeedOfSound; }
inline float occ_gain(float g) { return std::clamp(g, kOccFloor, 1.0f); }
inline float occ_cutoff_hz(float hz) { return (std::max)(hz, kOccMinHz); }

// The surroundings (sound_env.cpp, all 0..1): `land` the horizon round the ear within 160 m (a valley,
// a cutting), `walls` buildings round it within 40 m, `hills` the relief out to a kilometre (slopes
// that send a far shot back). Any one of them closed is enough for the rolling echoes.
inline float echo_amount(float land, float walls, float hills) {
    return std::clamp((std::max)({ hills, land * 0.9f, walls * 1.1f }), 0.0f, 1.0f);
}

// THE HILLS round a listener at (x, y, z) (y: the ear), out to a kilometre, for a far shot's rolling echoes:
// in 12 directions at 150 / 300 / 600 / 1000 m the land's height (never under the water) - how much of the
// horizon stands above the ear (6 degrees up all round: closed), and how uneven the land is (a hilltop over
// a valley has slopes all round it too: the spread of the heights, 8 m nothing .. 48 m all). The larger.
template <class Height>
inline float hills_measure(float x, float y, float z, float water, Height&& height, float* horizon_out = nullptr, float* relief_out = nullptr) {
    static const float kR[4] = { 150.0f, 300.0f, 600.0f, 1000.0f };
    float horizon = 0.0f; double sum = 0.0, sum2 = 0.0; int n = 0;
    for (int k = 0; k < 12; ++k) {
        const float a = (float(k) + 0.5f) * 0.52359878f;
        float up = 0.0f;
        for (float r : kR) {
            const float h = (std::max)(float(height(x + std::cos(a) * r, z + std::sin(a) * r)), water);
            up = (std::max)(up, (h - y) / r);
            sum += h; sum2 += double(h) * h; ++n;
        }
        horizon += std::clamp(up / 0.10f, 0.0f, 1.0f) / 12.0f;
    }
    const double mean = sum / n;
    const float spread = float(std::sqrt((std::max)(sum2 / n - mean * mean, 0.0)));
    if (horizon_out) *horizon_out = horizon;
    if (relief_out) *relief_out = spread;
    return std::clamp((std::max)(horizon, (spread - 8.0f) / 40.0f), 0.0f, 1.0f);
}

// The nearest point of a bullet's step a -> b to the listener p: t 0..1 along it, the miss distance.
// True only when the nearest point lies inside the step (0 < t <= 1): each bullet then passes the
// listener in exactly one step of its flight.
inline bool closest(glm::vec3 a, glm::vec3 b, glm::vec3 p, float& t, float& miss) {
    const glm::vec3 ab = b - a;
    const float len2 = glm::dot(ab, ab);
    if (len2 < 1e-8f) return false;
    t = glm::dot(p - a, ab) / len2;
    if (!(t > 0.0f && t <= 1.0f)) return false;
    miss = glm::length(a + ab * t - p);
    return true;
}

// Is this pass close enough (and not a hit, and not at the gun)?
inline bool pass_heard(float miss, float from_gun) {
    return miss < kPassRadiusM && miss >= kPassMinMissM && from_gun >= kPassFromGunM;
}
inline float pass_level(float miss) { return kPassLevel * (1.0f - 0.6f * smooth(1.0f, kPassRadiusM, miss)); }

// One pass-by in kPassGapS at the most (the clock: seconds, any origin).
struct PassGate {
    double last = -1.0e9;
    bool allow(double now, float gap = kPassGapS) {
        if (now - last < double(gap)) return false;
        last = now;
        return true;
    }
};

}  // namespace vibe::gun_sound
