#pragma once
// HOW A PLACED CAR RIDES OVER THE GROUND (2026-12-03, the owner: "the cars are driving through [a bomb's
// hole] like nothing happened. the car should follow physics. it should take off a bit. its now sticky to
// the road").
//
// THE ROOT. Every car the game does not simulate - the NPC traffic, the commuters, the ambulances, the
// lorries: all of them drawn by the same code (vk_engine/jeep.cpp "where they are") - was LAID on the
// ground under its four wheels each frame (car_on_ground): its body took the ground's height and slope at
// once, whatever its speed. Over a crater's rim at 20 m/s it followed the rim up and down the bowl like a
// train on rails. The ground was right (car_ground: the one height every vehicle stands on, craters in it);
// what was missing is that a body has mass.
//
// So each axle of such a car is a mass on a spring over the ground under it:
//   * the spring can only PUSH (a wheel hangs at the end of its travel, it does not pull the body down):
//     when the ground falls away faster than the body can fall, the axle is in the air and falls freely;
//   * over a rise taken fast the spring is squeezed to its stop and the body is thrown up with the ground's
//     speed - it leaves the ground beyond the crest and comes down later, on to its springs (travel, a
//     rebound, damped in a swing or two);
//   * slowly, it follows the ground as before.
// Two axles give the body's height and pitch; its roll stays the ground's (left against right).
// Pure numbers, no engine types: tests/test_security.cpp "a car's ride".
#include <algorithm>
#include <cmath>

namespace vibe::npc {

struct AxleRide {
    float y = 0.0f;         // the body's height at this axle (world, where the wheels' contact would be at rest)
    float vy = 0.0f;
    float g_last = 0.0f;    // the ground under it last step
    float vg_s = 0.0f;      // the least the ground rose under the moving car in the two steps before this one, m/s (THE THROW)
    float vg_1 = 0.0f;      // ... the step before this one
    bool  init = false;
    bool  air = false;      // the wheels are off the ground
    float air_t = 0.0f;     // for how long now
    float air_h = 0.0f;     // the most they were over the ground in this flight
    // what the last step found (the caller's log and effects)
    bool  landed = false;   // came down in this step
    float land_v = 0.0f;    // ... at this speed toward the ground (m/s)
    float flew_t = 0.0f, flew_h = 0.0f;      // ... after so long in the air, so high
};

struct RideTune {
    float hz = 1.5f;        // the body's own frequency on its springs
    float zeta = 0.38f;     // damping ratio
    float bump = 0.11f;     // travel to the bump stop (m)
    float droop = 0.13f;    // travel the wheel hangs down (m)
    // the most the ground can throw the body up with when the spring is on its stop (m/s). A tyre and a stop give;
    // a kerb's edge met at a walk is a knock, not a launch. The caller sets it by the car's speed.
    float throw_max = 6.0f;
};

// One step: the ground under the axle is at `g` now. `teleport`: the car was put somewhere (no motion).
// Returns the suspension's travel for the wheels: metres the wheel sits BELOW its rest place on the body
// (> 0 hanging, < 0 pressed in), so that the wheel is on the ground when it can reach it.
inline float ride_step(AxleRide& a, float g, float dt, const RideTune& T = RideTune(), bool teleport = false) {
    a.landed = false;
    if (!a.init || teleport || dt <= 0.0f) { a.y = g; a.vy = 0.0f; a.vg_s = 0.0f; a.vg_1 = 0.0f; a.g_last = g; a.init = true; a.air = false; a.air_t = 0.0f; a.air_h = 0.0f; return 0.0f; }
    // The ground itself changed under the car (a stored tile came in, a crater was dug under it, the chart moved):
    // more in one step than any slope a car drives gives. That is no bump - the car goes with it.
    if (std::abs(g - a.g_last) > 0.5f + 25.0f * dt) { a.y += g - a.g_last; a.g_last = g; return std::clamp(a.y - g, -T.bump, T.droop); }
    const float w = 6.2831853f * T.hz, kG = 9.81f;
    const int   n = std::clamp(int(std::ceil(dt / 0.004f)), 1, 16);
    const float h = dt / float(n);
    const float vg_raw = (g - a.g_last) / dt;
    const float vg = std::clamp(vg_raw, -40.0f, 40.0f);       // the ground's own vertical speed under the moving car
    // THE THROW (2026-12-03, the second look): what throws a body off the ground is a SLOPE taken fast - a rise that goes on
    // under the car for metres (a crater's rim, a ramp). A step met in ONE frame - a kerb, a paved pad's edge, the lip where
    // a bridge's deck begins, 12 cm or more - is no slope: its "speed" over that one frame is 7 m/s and more, and thrown
    // up with that a commuter flew 1.5 m high off every bridge's end. So the body is thrown with the LEAST the ground
    // rose in this step and the two before it: a rise that lasts three steps (a metre and more at a road's speed) is
    // a slope and throws; a step met in one frame or two lifts the body by its height only. (An average over 0.15 s
    // was tried first: one frame of 27 m/s still left 3 m/s in it, and the body flew 40 cm.)
    const float vg_min = std::min(vg, a.vg_s);
    a.vg_s = std::min(vg, a.vg_1); a.vg_1 = vg;
    const float v_throw = std::clamp(vg_min, 0.0f, T.throw_max);
    // (the damper too feels the averaged rise, not one frame's step: against a step's 27 m/s it shot the body up by itself)
    const float vg_d = vg > 0.0f ? std::max(vg_min, 0.0f) : vg;
    const bool  was_air = a.air;
    const float vy_in = a.vy;
    float worst_v = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float gi = a.g_last + (g - a.g_last) * (float(i + 1) / float(n));
        const float x = a.y - gi;                               // > 0: the body is higher over the ground than at rest
        float acc = -kG;
        if (x < T.droop) {
            // the spring (with the weight it carries at rest) and the damper; together they never pull
            acc = std::max(kG - w * w * x - 2.0f * T.zeta * w * (a.vy - vg_d), 0.0f) - kG;
        }
        a.vy += acc * h;
        a.y += a.vy * h;
        if (a.y < gi - T.bump) {                                // on the stop: it goes with the ground
            worst_v = std::max(worst_v, vg - a.vy);
            a.y = gi - T.bump;
            a.vy = std::max(a.vy, v_throw);
        }
    }
    a.g_last = g;
    const float x = a.y - g;
    a.air = x > T.droop + 0.02f;
    if (a.air) {
        a.air_t = was_air ? a.air_t + dt : dt;
        a.air_h = std::max(was_air ? a.air_h : 0.0f, x - T.droop);
    } else if (was_air) {
        a.landed = true; a.land_v = std::max(worst_v, std::max(vg - vy_in, 0.0f));
        a.flew_t = a.air_t; a.flew_h = a.air_h;
        a.air_t = 0.0f; a.air_h = 0.0f;
    }
    return std::clamp(x, -T.bump, T.droop);
}

}  // namespace vibe::npc
