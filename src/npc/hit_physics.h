#pragma once
// WHAT A BLOW DOES TO A BODY (2026-12-03, the owner: "shooting people sometimes result in people flying
// 5 meters ... make it more realistic with proper hit physics. right direction etc." and "make it possible
// to hit people with a car. use proper physics").
//
// Everything a body gets when something strikes it is a MOMENTUM (kg m/s) worked out here from what struck
// it - never a speed picked by hand. Three things strike:
//
//   A BULLET   mass x speed: 4 g at 900 m/s = 3.6 kg m/s, in the bullet's direction, at the point it went
//              in, on the part it went into. On an 80 kg body that is 0.045 m/s: a shot does not move
//              anybody - the body buckles and falls under its own weight, the limb that was hit jerks.
//   A CAR      a blow without much bounce (restitution 0.1) between the car (its mass) and the person
//              (80 kg) at the speed they close at: the person leaves with (1 + e) M / (M + m) of that
//              speed, the car loses (1 + e) m / (M + m) of it. The bumper strikes LOW: what is below the
//              bonnet's edge goes with the car, what is above lags - the body turns onto the bonnet (a
//              lorry's or a bus's flat front takes all of it at once). By the speed of the blow: a bump
//              (he staggers, the car is stopped), a knock-down (he falls, hurt), a throw (hurt or dead,
//              the chance of death rising with the speed as on a real road).
//   A BLAST    the only thing that THROWS: a speed that falls with the square of the distance to nothing
//              at the blast's reach, away from it and a little up.
//
// And what a shot body may do at most (shot_speed_limit): it falls - no part of it faster than a fall from
// its own height, its middle no faster along the ground than it walked plus a step.
// No engine, no physics library: tests/test_hit_physics.cpp ([hit]).
#include <algorithm>
#include <cmath>
#include <cstdint>

#include <glm/glm.hpp>

namespace vibe::hit {

// ---------------------------------------------------------------- a bullet
constexpr float kBulletMass = 0.004f;       // kg (a rifle's: 4 g)
constexpr float kBulletSpeed = 900.0f;      // m/s at the muzzle
constexpr float kBodyMass = 80.0f;          // kg: the ragdoll's parts together (ragdoll.cpp kParts)
// The momentum a bullet leaves in what stops it (kg m/s). `shots`: how many at once (a hit's power; at most 3).
inline float bullet_impulse(float shots = 1.0f, float mass = kBulletMass, float speed = kBulletSpeed) {
    return mass * speed * std::clamp(shots, 0.0f, 3.0f);
}
// The speed that momentum gives a free mass.
inline float delta_v(float impulse, float mass) { return impulse / std::max(mass, 1e-3f); }

// What a body that was SHOT may do: it falls. A part: no faster than a fall from head height under the
// world's gravity (and a jerk of the bullet on a light limb: 3 m/s); the whole body along the ground: the
// speed it had on its feet and a toppling body's own (2.5 m/s) more.
inline float shot_part_speed_limit(float gravity) { return std::sqrt(2.0f * std::max(gravity, 1.0f) * 1.8f) + 3.0f; }
inline float shot_ground_speed_limit(float walking_speed) { return std::max(walking_speed, 0.0f) + 2.5f; }      // (a body that topples: its middle moves at up to about 2.5 m/s)
// A velocity brought under a limit along the ground (its fall is left as it is).
inline glm::vec3 limit_ground_speed(glm::vec3 v, float limit) {
    const float h = std::sqrt(v.x * v.x + v.z * v.z);
    if (h <= limit || h < 1e-6f) return v;
    const float k = limit / h;
    return glm::vec3(v.x * k, v.y, v.z * k);
}
inline glm::vec3 limit_speed(glm::vec3 v, float limit) {
    const float s = glm::length(v);
    return s <= limit || s < 1e-6f ? v : v * (limit / s);
}

// THE LAST WAYS A SHOT BODY FLEW (2026-12-05, the owner: "people still fly sometimes when shot"). The limits
// above held only (a) a body handed over by a reaction clip, (b) for its first second, (c) part by part, and
// (d) not at all while any moving car was within 7 - 8 m. What was left:
//   * shot ON A SEAT, in the middle of sitting down or getting into a car (the hips carried by a warp), with no
//     clip: the body started with the animation's velocity as it was - a warp's speed, metres in a frame - on
//     every part, unlimited, and the per-part hold was that speed + 6 m/s. shot_start_velocity: what he can
//     move at on his own (kOwnSpeed along the ground, a step's up and down), or the car's when he rides in one;
//   * a body that starts in a seat, a desk, a wall: the physics pushes it out, every part at up to the fall's
//     8.9 m/s - each within the limit, the whole body sliding 8 m. Now its MIDDLE is held as well, all the hold
//     long (shot_hold_correction: what every part loses alike, so the fall within it is kept), for kShotHold;
//   * a car that merely passed (a parked car's neighbour, a lane over): now only a car whose footprint the body
//     is in, or nearly (car_at_body) - that is a blow, and the car's own path (car_hits.cpp) has it.
constexpr float kOwnSpeed = 7.0f;            // m/s: a sprint - nobody moves faster on his own feet
constexpr float kShotHold = 1.5f;            // s a shot body is held to a fall
constexpr float kCarTouch = 0.9f;            // m: a car's footprint grown by this is "at the body"
inline glm::vec3 shot_start_velocity(glm::vec3 v, bool in_moving_car) {
    if (in_moving_car) return v;
    v = limit_ground_speed(v, kOwnSpeed);
    v.y = std::clamp(v.y, -3.0f, 1.0f);
    return v;
}
// What every part's velocity gets added so that the body's middle (`com`, the mass-weighted mean) goes no faster
// along the ground than `walk` and a topple; zero when it is within it.
inline glm::vec3 shot_hold_correction(glm::vec3 com, float walk) {
    return limit_ground_speed(com, shot_ground_speed_limit(walk)) - com;
}
// Is the point `body` within a car's footprint (centre `car`, its yaw - forward (sin, -cos) - half its length and
// width) grown by `margin`? Only the ground's plane.
inline bool car_at_body(glm::vec3 car, float yaw, float half_len, float half_wid, glm::vec3 body, float margin = kCarTouch) {
    const glm::vec2 d(body.x - car.x, body.z - car.z);
    const float f = d.x * std::sin(yaw) - d.y * std::cos(yaw);
    const float s = d.x * std::cos(yaw) + d.y * std::sin(yaw);
    return std::abs(f) <= half_len + margin && std::abs(s) <= half_wid + margin;
}

// THE HAND-OVER FROM THE REACTION CLIP (2026-12-09, the owner: "people still fly through the air when hit by a gun. It's
// like the ragdoll is pushed hard"). The physics takes a shot body over from its reaction clip with each part's velocity
// worked out from two poses a frame apart. Measured (VIBE_LOG_RAG_FLY, six people shot in one run): three of six came
// over with EVERY part at the old 7 m/s cap - a pose that jumped in its last frame (1.7 - 1.9 m from where they stood),
// read as a velocity: 5.4 m/s along the ground and 4.2 m/s down; the same on the way up is a body thrown into the air.
// A body that buckles from standing moves its parts at 1 - 4 m/s (the head falling from 1.7 m: at most 4.5 m/s when it
// strikes), and never upward by more than a sag rebounding. So: a step of a part longer than kPoseJump in one frame is a
// jump of the pose, not a motion - the frame before's velocity is used; and every part is held to kHandSpeed, upward to
// kHandUp. No engine: tests/test_hit_physics.cpp ([hit]).
constexpr float kPoseJump = 0.20f;          // m in one frame: more is a jump of the pose (12 m/s at 60 frames a second)
constexpr float kHandSpeed = 4.5f;          // m/s: a part handed over from a reaction, at most
constexpr float kHandUp = 1.0f;             // m/s upward, at most
inline glm::vec3 handover_velocity(glm::vec3 now, glm::vec3 prev, float dt, glm::vec3 last_velocity, bool have_last, bool* jumped = nullptr) {
    const glm::vec3 step = now - prev;
    const bool jump = glm::dot(step, step) > kPoseJump * kPoseJump;
    if (jumped) *jumped = jump;
    glm::vec3 v = jump ? (have_last ? last_velocity : glm::vec3(0.0f)) : step / std::max(dt, 1e-4f);
    v.y = std::min(v.y, kHandUp);
    return limit_speed(v, kHandSpeed);
}

// ---------------------------------------------------------------- a car
constexpr float kCarRestitution = 0.1f;     // a body on sheet metal hardly bounces
constexpr float kBumpSpeed = 0.5f;          // m/s: under it nothing happened (a touch)
constexpr float kKnockSpeed = 2.5f;         // m/s (9 km/h): from here he is knocked off his feet; under it he staggers
constexpr float kThrowSpeed = 5.5f;         // m/s (20 km/h): from here he is thrown (over the bonnet)
constexpr float kEmergencyBrake = 8.0f;     // m/s2: what a driver who stands on the brake gets
constexpr float kBonnetEdge = 0.80f;        // m above the road: a car's bonnet edge (the bumper is below it)
constexpr float kFlatFront = 2.2f;          // ... a bus's or a lorry's front: all of a person

enum class Blow : int { None = 0, Bump = 1, Knock = 2, Throw = 3 };
inline Blow blow_of(float closing) {
    return closing < kBumpSpeed ? Blow::None : closing < kKnockSpeed ? Blow::Bump : closing < kThrowSpeed ? Blow::Knock : Blow::Throw;
}
// The speed a car still has when it reaches what stands `gap` metres in front of it, its driver on the
// brake all the way (0: it stops short).
inline float speed_at_contact(float closing, float gap, float brake = kEmergencyBrake) {
    const float v2 = closing * closing - 2.0f * brake * std::max(gap, 0.0f);
    return v2 > 0.0f && closing > 0.0f ? std::sqrt(v2) : 0.0f;
}
// A blow between a car (M) and a person (m) closing at `closing` m/s: the speed the person's middle leaves
// with, and what the car loses (both along the blow). Momentum is kept: M x car_loss = m x person_gain.
struct CarBlow { float person_gain = 0.0f, car_loss = 0.0f; };
inline CarBlow car_blow(float closing, float car_mass, float person_mass = kBodyMass, float e = kCarRestitution) {
    const float M = std::max(car_mass, 1.0f), m = std::max(person_mass, 1.0f), v = std::max(closing, 0.0f);
    return { (1.0f + e) * M / (M + m) * v, (1.0f + e) * m / (M + m) * v };
}
// How much of the blow a part of the body gets at once, by the height of its middle above the road: all of
// it up to the front's edge, less above (0.25 at a head's height over a car's bonnet) - the rest comes when
// the body, turning, lands on the bonnet (the physics: the car's own body strikes it).
inline float part_share(float height, float front_edge = kBonnetEdge) {
    if (height <= front_edge) return 1.0f;
    return std::max(1.0f - 0.75f * (height - front_edge) / 0.9f, 0.25f);
}
// The lift the bonnet's slope gives what it scoops (m/s, up): a part of the blow, from a throw on; none
// from a flat front.
inline float scoop_up(float person_gain, float front_edge = kBonnetEdge) {
    if (front_edge > 1.5f || person_gain < kThrowSpeed) return 0.0f;
    return std::min(0.18f * person_gain, 3.5f);
}
// HOW BAD (0 .. 100: a player's health; 100 and more kills). Nothing under a knock; from there with the
// square of the speed (the energy): 30 km/h a third, 50 km/h near all of it, 60 km/h and more is death.
inline float car_damage(float closing) {
    if (closing < kKnockSpeed) return closing >= kBumpSpeed ? 2.0f : 0.0f;
    const float kmh = closing * 3.6f;
    return std::min(8.0f + kmh * kmh * 0.034f, 150.0f);
}
// The chance that somebody struck at that speed is dead rather than hurt (the road's own numbers: about
// one in ten at 30 km/h, half at 55, nine in ten at 80).
inline float death_chance(float closing) {
    const float kmh = closing * 3.6f;
    if (closing < kThrowSpeed) return 0.0f;                 // (knocked down at a walking pace: hurt, never dead)
    return 1.0f / (1.0f + std::exp(-(kmh - 55.0f) / 11.0f));
}
// ... decided the same on every machine from who it is (a number 0 .. 2^32).
inline bool car_kills(float closing, uint32_t who) {
    uint32_t h = who * 2654435761u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
    return float(h & 0xFFFFu) / 65536.0f < death_chance(closing);
}
// How far a thrown body goes before it lies (Searle's slide: v2 / (2 mu g)) - what the logs are held against.
inline float throw_distance(float speed, float gravity, float friction = 0.7f) {
    return speed * speed / (2.0f * friction * std::max(gravity, 1.0f));
}

// ---------------------------------------------------------------- a blast
// The speed a blast gives somebody `dist` from it: `at_centre` right at it, falling to nothing at `reach`.
inline float blast_speed(float dist, float reach, float at_centre = 11.0f) {
    if (reach <= 0.0f || dist >= reach) return 0.0f;
    const float k = 1.0f - std::max(dist, 0.0f) / reach;
    return at_centre * k * k;
}
// ... and its direction: away from the blast, a third of it up.
inline glm::vec3 blast_velocity(glm::vec3 centre, glm::vec3 body_mid, float reach, float at_centre = 11.0f) {
    glm::vec3 d = body_mid - centre;
    const float L = glm::length(d);
    d = L > 1e-3f ? d / L : glm::vec3(0.0f, 1.0f, 0.0f);
    d = glm::normalize(glm::vec3(d.x, std::max(d.y, 0.0f) + 0.35f, d.z));
    return d * blast_speed(L, reach, at_centre);
}

}  // namespace vibe::hit
