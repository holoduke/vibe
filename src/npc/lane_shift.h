#pragma once
// A VEHICLE MOVES OVER BESIDE ITS WAY BY STEERING, NEVER BY SLIDING (2026-12-04, the owner: "dump trucks are
// sometimes sliding sidewars when they need to drive arround something? are we using physics there?").
//
// THE ROOT. The lorries and the ambulances follow a line (their drive) and keep `lat` metres beside it: to pass
// a hole, a queue, to make way for a siren. That `lat` was moved toward where it should be at so many metres A
// SECOND - 1.2 m/s for a lorry that crawls round a hole at 1.5 m/s, 0.6 m/s with the lorry standing - and the
// body was put at (line, lat) facing along the line: it went sideways like a crab, at a standstill purely so.
//
// A vehicle on wheels moves where its wheels point. So `lat` is a function of the WAY DRIVEN, not of time:
//   * `slope` = d lat / d s is the tangent of the angle between the body and its line; the body faces along
//     the way it really moves (heading = the line's + atan(slope)), so there is no speed across it at all;
//   * the slope changes no faster than the steering allows: d slope / d s <= tan(max_steer) / wheelbase (the
//     bicycle model's curvature limit, small angles) - a long lorry takes a wider arc than a van;
//   * the slope is the largest from which the vehicle can still straighten out by the time it is there
//     (sqrt(2 x curvature x what is left): the same rule as braking for a stop), at most kSlopeMax;
//   * standing, nothing moves.
// Plain numbers; tests/test_lane_shift.cpp.
#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

namespace vibe::npc {

struct LaneShift {
    float lat = 0.0f;        // metres right of the line
    float slope = 0.0f;      // d lat / d s: the tangent of the body's angle to the line
};

constexpr float kShiftSlopeMax = 0.55f;      // (29 degrees across the line at the most)

// The tightest curve a vehicle steers, 1 / m.
inline float shift_curvature(float wheelbase, float max_steer) { return std::tan(std::clamp(max_steer, 0.05f, 1.2f)) / std::max(wheelbase, 0.5f); }

// One step: `ds` metres driven along the line in this step (>= 0; backing along the line counts as driven too -
// give its absolute value and the line's own direction of travel), toward `lat_to`. Returns the angle the body
// makes with the line (radians, + toward the right of the line).
inline float lane_shift_step(LaneShift& s, float lat_to, float ds, float curvature) {
    ds = std::max(ds, 0.0f);
    if (ds <= 0.0f) return std::atan(s.slope);
    // (in pieces of a quarter metre at the most: at 20 m/s a step of the simulation is two metres of road)
    const int parts = std::clamp(int(std::ceil(ds / 0.25f)), 1, 64);
    const float d = ds / float(parts);
    for (int i = 0; i < parts; ++i) {
        const float e = lat_to - s.lat;
        // (0.8 of the curvature for planning the way back to straight: the rest is margin - it never overshoots;
        //  the last decimetres in proportion to what is left - it eases in, the steering never snaps)
        float want = std::min(std::sqrt(2.0f * 0.8f * curvature * std::abs(e)), std::abs(e) / 1.0f);
        want = std::min(want, kShiftSlopeMax) * (e < 0.0f ? -1.0f : 1.0f);
        s.slope += std::clamp(want - s.slope, -curvature * d, curvature * d);
        s.lat += s.slope * d;
        if (std::abs(lat_to - s.lat) < 0.004f && std::abs(s.slope) < 0.004f) { s.lat = lat_to; s.slope = 0.0f; break; }      // (there: a millimetre's worth)
    }
    return std::atan(s.slope);
}

// THE BODY TURNS AS ITS REAR AXLE IS DRAGGED (the same root, the other half). A vehicle's middle was put on its line
// and its heading eased toward the line's direction: through a corner the heading lagged the way it moved and the
// whole body went sideways (1.5 m/s for a lorry at a yard's mouth). The wheels of the rear axle do not steer: that
// axle can only roll along the body's length. So the heading is not chosen - it follows: the guide point (the
// middle of the wheelbase, on the line) moves, the rear axle is pulled after it at `lr` behind, and the body
// points from the one to the other. The rear axle then has no speed across the body at all, the tail cuts the
// corner as a long vehicle's does, and what the front wheels must steer is whatever the line asks.
//   `rear`: the rear axle's middle on the ground plan (x, z) - kept by the caller between steps;
//   returns the heading (radians; 0 looks toward -z, as everywhere), or `yaw_keep` when nothing moved.
// A guide that jumped (put somewhere else) or a first call: give `reset` - the axle is put behind it at that heading.
inline float drag_rear(glm::vec2 guide, glm::vec2& rear, float lr, float yaw_keep, bool reset = false) {
    const glm::vec2 d = guide - rear;
    const float l = glm::length(d);
    if (reset || l < 1e-3f || std::abs(l - lr) > 2.5f) {
        rear = guide - glm::vec2(std::sin(yaw_keep), -std::cos(yaw_keep)) * lr;
        return yaw_keep;
    }
    const glm::vec2 f = d / l;
    rear = guide - f * lr;
    return std::atan2(f.x, -f.y);
}

// How far along the line a shift of `d_lat` metres takes, about (for whoever plans one: where to begin).
inline float shift_length(float d_lat, float curvature) {
    d_lat = std::abs(d_lat);
    const float k = 0.8f * curvature;
    // up to the slope's cap in sqrt(e): two arcs; beyond, a straight piece at the cap between them
    const float e_cap = kShiftSlopeMax * kShiftSlopeMax / k;      // (the lat covered by the two arcs at the cap)
    if (d_lat <= e_cap) return 2.0f * std::sqrt(d_lat / k) * 1.15f;
    return (2.0f * kShiftSlopeMax / k + (d_lat - e_cap) / kShiftSlopeMax) * 1.15f;
}

} // namespace vibe::npc
