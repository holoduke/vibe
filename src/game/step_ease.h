#pragma once
// THE EYE OVER STEPS (2026-12-08; the owner: "walking the stairs at the beachfront results in very jerky
// movement"). docs/ARCHITECTURE.md "Stairs: the eye over steps".
//
// The walker's body goes up and down a flight of stairs in steps - 0.19 m at once, every 0.3 m (a step
// up over a tread's riser in collision::slide_move, a step down onto the next tread in collision::step_down,
// a lift onto a rock's ledge). The EYE must not: each step's height is put into an OFFSET the eye is drawn
// lower (up a step) or higher (down a step) by, and that offset is taken back to nothing by a CRITICALLY
// DAMPED SPRING - a second-order filter. Its position AND its speed are continuous, so a flight reads as
// one even slope; the steps' ripple left in it falls with the square of (kOmega / the steps' own rate)
// (running, 13 steps a second: two millimetres). The exponential decay used before (rate 10 a second)
// was first order: its speed jumped at every step (from 1.7 to 3.6 m/s going up at a run).
// Only discrete steps go in: a jump, a fall, a slope of the terrain move the eye as the body does.
//
// Pure (no engine types): tests/test_step_ease.cpp, tag [stairs].
#include <algorithm>
#include <cmath>

namespace vibe::game::step_ease {

// How fast the eye catches up with the body (rad/s). The lag on an even flight is 2 v / kOmega for a
// vertical speed v: 0.36 m at a run (4 m/s along 0.19 / 0.30 stairs), 0.6 m at a sprint; after the last
// step the eye is where the body puts it within about 0.3 s.
inline constexpr float kOmega = 14.0f;
// The offset never grows beyond this (a fall through steps in one tick, a teleport onto a box).
inline constexpr float kMax = 0.8f;

struct State {
    float off = 0.0f;       // metres the eye is drawn LOWER than the body puts it (> 0 after a step up)
    float vel = 0.0f;       // its rate of change (m/s)
};

// A step of `h` metres (+ up, - down): the body moved, the eye stays where it was.
inline void add(State& s, float h) {
    s.off = std::clamp(s.off + h, -kMax, kMax);
}

// One tick: the exact solution of the critically damped spring over dt (stable for any dt).
inline void tick(State& s, float dt) {
    const float w = kOmega, e = std::exp(-w * dt);
    const float c = s.vel + w * s.off;
    const float off = (s.off + c * dt) * e;
    const float vel = (s.vel - w * c * dt) * e;
    s.off = std::clamp(off, -kMax, kMax);
    s.vel = std::abs(s.off) >= kMax ? 0.0f : vel;
    if (std::abs(s.off) < 1e-5f && std::abs(s.vel) < 1e-4f) { s.off = 0.0f; s.vel = 0.0f; }
}

}  // namespace vibe::game::step_ease
