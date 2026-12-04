#pragma once
// HOW A PLACED CAR'S BODY LEANS AND NODS ON ITS SPRINGS (2026-12-04, the owner: "use [the reference game's]
// physics for suspension" - soft, long-travel, the body moving on its springs; "heavier and softer for lorries").
//
// Every car the game does not simulate (the traffic, the commuters, the ambulances, the lorries) is a place and a
// speed; its body is drawn over its wheels (vk_engine/jeep.cpp "where they are"). The wheels stand on the ground
// under each of them and the axles ride it as masses on springs (npc/car_ride.h). What the body did on top of
// that was a lean of 0.011 rad per m/s2 sideways and a dip of 0.009 per m/s2 along, the same for a roadster and
// a loaded tipper, eased toward at a fixed rate: no weight, no spring - it never swayed, never nodded back.
//
// A body on springs is a mass on a spring in roll and in pitch, driven by the weight that shifts:
//   roll:   the sideways force acts at the centre of mass, `h_roll` above the roll axis; the springs (and the
//           anti-roll bars) resist over the track. Steady lean per m/s2 = h_roll / (w^2 t^2 / 8 + bar), with
//           w = 2 pi x the springs' own frequency: a tall soft lorry leans four times what a saloon does.
//   pitch:  the same along the wheelbase: it dives under braking, squats pulling away, and NODS BACK when it
//           has stopped (the spring gives the weight back; the damper lets it swing once).
//   both swing at their own frequency with the kind's damping, and stop at the bump stops (`roll_max`, `pitch_max`).
// The numbers per kind come from the rows the simulated car of that kind is built from (npc/car_handling.h:
// spring frequency, damping, centre of mass, anti-roll) and the model's own track and wheelbase - one truth.
// Plain numbers; tests/test_car_body.cpp.
#include <algorithm>
#include <cmath>

namespace vibe::npc {

struct BodyTune {
    float roll_per_a = 0.010f;      // steady lean, rad per m/s2 sideways
    float pitch_per_a = 0.004f;     // steady dive, rad per m/s2 along
    float roll_hz = 1.9f, pitch_hz = 1.6f;
    float zeta = 0.5f;              // damping ratio of both
    float roll_max = 0.10f, pitch_max = 0.045f;
};

// From what the kind is: the springs' frequency (Hz) and damping ratio, the centre of mass over the ground (m),
// the anti-roll bars (N/m at the wheel, both axles together) and the mass (kg), the track and the wheelbase (m),
// the wheel's radius (the roll axis lies about a third of it up).
inline BodyTune body_tune(float spring_hz, float damping, float com_height, float antiroll, float mass, float track, float wheelbase, float wheel_radius) {
    BodyTune t;
    const float w2 = (6.2831853f * spring_hz) * (6.2831853f * spring_hz);
    const float h_roll = std::max(com_height - 0.33f * wheel_radius, 0.15f);
    const float bar = antiroll * track * track * 0.5f / std::max(mass, 300.0f);
    t.roll_per_a = h_roll / (w2 * track * track / 8.0f + bar);
    t.pitch_per_a = com_height / (w2 * wheelbase * wheelbase / 4.0f);
    // (the body's radius of gyration about its length is a little under half its track, about its width near
    //  a third of its wheelbase: it rolls quicker than it heaves, and pitches about as it heaves)
    t.roll_hz = spring_hz * std::sqrt(1.0f + bar * 8.0f / (w2 * track * track)) * 1.15f;
    t.pitch_hz = spring_hz * 1.05f;
    t.zeta = std::clamp(damping, 0.2f, 0.9f);
    t.roll_per_a = std::clamp(t.roll_per_a, 0.003f, 0.045f);
    t.pitch_per_a = std::clamp(t.pitch_per_a, 0.001f, 0.015f);
    return t;
}

struct BodySway {
    float roll = 0.0f, roll_v = 0.0f;       // rad (+: leans to its right), rad/s
    float pitch = 0.0f, pitch_v = 0.0f;     // rad (+: nose down), rad/s
};

// One step. `a_lat`: its acceleration toward its right, m/s2 (a right-hand bend: positive - the body leans LEFT,
// out of the bend: roll goes negative); `a_long`: along the way it faces (braking: negative - the nose goes down).
inline void body_sway_step(BodySway& s, float a_lat, float a_long, const BodyTune& t, float dt) {
    if (dt <= 0.0f) return;
    const float roll_to = std::clamp(-a_lat * t.roll_per_a, -t.roll_max, t.roll_max);
    const float pitch_to = std::clamp(-a_long * t.pitch_per_a, -t.pitch_max, t.pitch_max);
    // (semi-implicit, in pieces of 1/120 s at the most: stable at any frame rate)
    const int parts = std::clamp(int(std::ceil(dt * 120.0f)), 1, 12);
    const float h = dt / float(parts);
    const float wr = 6.2831853f * t.roll_hz, wp = 6.2831853f * t.pitch_hz;
    for (int i = 0; i < parts; ++i) {
        s.roll_v += (wr * wr * (roll_to - s.roll) - 2.0f * t.zeta * wr * s.roll_v) * h;
        s.roll += s.roll_v * h;
        s.pitch_v += (wp * wp * (pitch_to - s.pitch) - 2.0f * t.zeta * wp * s.pitch_v) * h;
        s.pitch += s.pitch_v * h;
        // (the bump stops: it goes no further, and what it had of speed that way is gone)
        if (std::abs(s.roll) > t.roll_max) { s.roll = std::copysign(t.roll_max, s.roll); if (s.roll * s.roll_v > 0.0f) s.roll_v = 0.0f; }
        if (std::abs(s.pitch) > t.pitch_max) { s.pitch = std::copysign(t.pitch_max, s.pitch); if (s.pitch * s.pitch_v > 0.0f) s.pitch_v = 0.0f; }
    }
}

} // namespace vibe::npc
