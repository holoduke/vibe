#pragma once
// THE VIEW SHAKES ON A BLOW (2026-12-03, the owner: "when we crash. can we add a little shake in
// camera. like some other games are doing it"). Plain numbers, no engine (tests/test_cam_shake.cpp,
// tag [shake]).
//
// TRAUMA, not an amplitude: a blow adds to one number 0..1 (how hard: `trauma_of` - from the speed a
// car lost in the blow), it runs out in a straight line (kDecay a second: a full blow is over in
// 0.65 s, a light one in a fifth of that) and the shake is its SQUARE - so a light blow is a
// twitch and only a hard one throws the view about. What moves:
//   - the view TURNS (pitch, yaw, roll: at most 2.6 / 1.9 / 3.0 degrees at full trauma and full
//     setting) by smooth noise - a sum of sines of unrelated rates per axis, read at the time since
//     the blow: the same blow shakes the same way at any frame rate, nothing jumps between frames;
//   - it is PUSHED the way the blow went (the car stops, the view goes on): a short lunge of at
//     most 7 cm along the blow's direction that swings back like a damped spring, and a nod about
//     the axis across it; in the SEAT view this is the driver's head - thrown further (11 cm), softer,
//     and slower to settle;
//   - the field of view widens for a moment (at most 3.5 degrees, gone in a quarter of a second).
// Everything is times the player's setting (camera_shake 0..100 %, 55 by default). The HUD is not
// part of the view and does not move. Never above the caps whatever is added (kMaxTurnDeg).
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::cam_shake {

constexpr float kDecay = 1.55f;            // trauma lost a second
constexpr float kPitchDeg = 2.6f, kYawDeg = 1.9f, kRollDeg = 3.0f;      // (2026-12-03, measured in the game at the default setting: with 1.5 / 1.1 / 1.9 a wall at 60 km/h turned the view by half a degree - four pixels)
constexpr float kMaxTurnDeg = 3.5f;        // no axis ever turns further, whatever the setting
constexpr float kLunge = 0.07f, kLungeSeat = 0.11f;      // metres at full trauma
constexpr float kFovKickDeg = 3.5f;

struct State {
    float     trauma = 0.0f;
    float     t = 0.0f;                    // seconds since the last blow (the noise's clock)
    glm::vec3 dir{0.0f};                   // the way the last blow threw the view (world, unit or zero)
    glm::vec3 lunge{0.0f}, lunge_v{0.0f};  // the push: a spring (world)
    float     fov = 0.0f;                  // the kick left, 0..1
    float     seed = 0.0f;                 // each blow shakes its own way
};

// How much trauma a blow is. `dv`: the speed lost in it, m/s (a car's crash); 1.5 m/s - a nudge -
// is nothing, 5 m/s (18 km/h into a wall) a quarter, 12 m/s (43 km/h) and more everything (2026-12-03: it was 16 - a head-on that cost the car 11 m/s turned the view by 0.4 degrees).
inline float trauma_of(float dv) {
    const float x = std::clamp((dv - 1.5f) / 10.5f, 0.0f, 1.0f);
    return x * (0.35f + 0.65f * x) + (dv > 1.5f ? 0.08f : 0.0f) * (1.0f - x);
}
// A hard landing: the fall's speed taken up, m/s (2.5: off a kerb - nothing; 9 and more: 0.6).
inline float trauma_of_landing(float dv) { return 0.6f * std::clamp((dv - 2.5f) / 6.5f, 0.0f, 1.0f); }
// A kerb, a pothole, a rock under a wheel: the jolt up through the body, m/s in one step. Small.
inline float trauma_of_jolt(float dv) { return 0.30f * std::clamp((dv - 0.9f) / 1.6f, 0.0f, 1.0f); }
// A blast `d` metres off, `size` as the effects have it (fx.cpp spawn_explosion: a grenade 0.5, a bomb 1, a fuel
// tank 2 and more). The SHAKE (trauma squared) is most of everything beside it, half of that at 45 m x size, a twentieth from 200 m
// (2026-12-03, measured: with the trauma itself falling so a bomb 20 m off turned the view by a quarter of a degree).
inline float trauma_of_blast(float size, float d) {
    const float r = d / (45.0f * std::max(size, 0.3f));
    return std::sqrt(std::clamp(0.85f * size, 0.0f, 1.0f) / (1.0f + r * r));
}
// What RUMBLES on (a rocket's engines overhead): the amplitude 0..1 it should shake at, as trauma.
inline float trauma_of_rumble(float amplitude) { return std::sqrt(std::clamp(amplitude, 0.0f, 1.0f)); }


// A blow: `trauma` more (the sum never over 1), thrown along `dir` (world; zero: no direction).
inline void add(State& s, float trauma, glm::vec3 dir) {
    if (!(trauma > 0.0f)) return;
    const float before = s.trauma;
    s.trauma = std::min(1.0f, s.trauma + trauma);
    const float l = glm::length(dir);
    if (l > 1e-4f) {
        s.dir = dir / l;
        s.lunge_v += s.dir * (trauma * 2.6f);          // (the spring below turns this into a lunge of trauma x 1 at its top, about)
    }
    // (a new blow on a quiet view starts the noise anew, its own way; one on top of another carries on)
    if (before < 0.05f) { s.t = 0.0f; s.seed = std::fmod(s.seed * 1.618f + 7.31f + trauma * 13.7f, 97.0f); }
    s.fov = std::min(1.0f, s.fov + trauma);
}

// A rumble that lasts: trauma held at no less than this while it is called every frame (no push, no kick of the
// field of view - nothing struck the view); it runs out as a blow does once the calls stop.
inline void hold(State& s, float trauma) {
    if (!(trauma > 0.0f)) return;
    if (s.trauma < 0.05f) { s.t = 0.0f; s.seed = std::fmod(s.seed * 1.618f + 3.17f, 97.0f); }
    s.trauma = std::max(s.trauma, std::min(1.0f, trauma));
}

struct Out {
    glm::vec3 offset{0.0f};                // metres, world: add to the eye
    float pitch = 0.0f, yaw = 0.0f, roll = 0.0f;       // radians, in the view's own frame
    float fov_deg = 0.0f;                  // add to the field of view
};

// Smooth noise in -1..1 from three sines of unrelated rates (no table, no state): `rate` Hz at its fastest.
inline float noise(float t, float rate, float seed) {
    const float w = 6.2831853f * rate;
    return (std::sin(t * w + seed) + 0.62f * std::sin(t * w * 0.573f + seed * 2.3f + 1.7f) + 0.41f * std::sin(t * w * 0.311f + seed * 4.1f + 0.4f)) / 2.03f;
}

// One frame. `scale`: the setting 0..1. `seat`: the view from the driver's seat (the head lags and
// settles more slowly). `right`, `up`, `fwd`: the view's axes (world), to turn the blow's direction
// into a nod and a tilt.
inline Out step(State& s, float dt, float scale, bool seat, glm::vec3 right, glm::vec3 up, glm::vec3 fwd) {
    Out o;
    dt = std::clamp(dt, 0.0f, 0.1f);
    s.t += dt;
    // -- the push: a damped spring back to rest (a seat's head: softer, 9 rad/s; the chase view 15) --
    {
        const float w = seat ? 9.0f : 15.0f, z = seat ? 0.42f : 0.60f;
        const int n = std::max(1, int(std::ceil(dt / 0.004f)));       // (small steps: the same swing at 30 and at 240 frames a second)
        const float h = dt / float(n);
        for (int i = 0; i < n; ++i) {
            s.lunge_v += (-w * w * s.lunge - 2.0f * z * w * s.lunge_v) * h;
            s.lunge += s.lunge_v * h;
        }
    }
    const float shake = s.trauma * s.trauma;
    const float k = std::clamp(scale, 0.0f, 1.0f);
    if (shake > 1e-5f || glm::dot(s.lunge, s.lunge) > 1e-10f || s.fov > 1e-4f) {
        const float cap = glm::radians(kMaxTurnDeg);
        // (the lunge's size: the spring's swing is in "trauma" units - times the metres a full blow gives)
        const glm::vec3 push = s.lunge * ((seat ? kLungeSeat : kLunge) * (seat ? 9.0f : 15.0f) / 2.6f * 1.6f);
        o.offset = push * k;
        const float lim = (seat ? kLungeSeat : kLunge) * 1.25f * k;
        if (const float l = glm::length(o.offset); l > lim && l > 1e-6f) o.offset *= lim / l;
        // (the nod: the view tips the way it is thrown - forward: the nose down; sideways: a tilt)
        const float nod = glm::dot(push, fwd) * 0.25f, tilt = glm::dot(push, right) * 0.30f, bob = glm::dot(push, up) * 0.20f;
        o.pitch = std::clamp((glm::radians(kPitchDeg) * shake * noise(s.t, 7.0f, s.seed) - nod + bob) * k, -cap, cap);
        o.yaw   = std::clamp((glm::radians(kYawDeg) * shake * noise(s.t, 6.0f, s.seed + 31.7f)) * k, -cap, cap);
        o.roll  = std::clamp((glm::radians(kRollDeg) * shake * noise(s.t, 5.0f, s.seed + 63.1f) - tilt) * k, -cap, cap);
        o.fov_deg = kFovKickDeg * s.fov * k;
    }
    s.trauma = std::max(0.0f, s.trauma - kDecay * dt);
    s.fov *= std::exp(-dt * 11.0f);
    if (s.trauma <= 0.0f && glm::dot(s.lunge, s.lunge) < 1e-8f && glm::dot(s.lunge_v, s.lunge_v) < 1e-6f) { s.lunge = s.lunge_v = glm::vec3(0.0f); }
    return o;
}

}  // namespace vibe::cam_shake
