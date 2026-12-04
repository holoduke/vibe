#pragma once
// WHO STANDS ON A VEHICLE GOES WITH IT (2026-12-04, the owner: "when standing on npc car. i cannot travel. player
// is not sticky to car.").
//
// THE ROOT. A walker meets the cars as boxes (jeep_player_colliders): he can stand on a roof or a lorry's bed.
// But a box is only a floor - the walker's own speed is measured against the WORLD, so when the car drove off
// the floor slid away under his feet and he dropped off the back.
//
// The rule, as for a lift or a deck: what he stands on is his frame. Each tick, the vehicle he stood on at the
// end of the last tick has moved from `prev` to `now`; the walker is moved by the same rigid motion BEFORE his
// own step (so he keeps his place ON it: drives off with it, turns with it, climbs with it), and his own speed
// stays what it is relative to the vehicle (he can walk about on a moving lorry). Stepping or jumping off he
// keeps the vehicle's speed (he leaves a moving thing); landing on one, its speed is taken out of his.
// No engine types (tests/test_platform_carry.cpp); the engine's side is jeep.cpp jeep_player_colliders and
// game_loop.cpp.
#include <cmath>

#include <glm/glm.hpp>

namespace vibe::platform {

constexpr float kStandUnder = 0.25f;      // the feet may be this far under a box's top (a tilted box's corner)
constexpr float kStandOver  = 0.30f;      // ... or over it
constexpr float kJump       = 3.0f;       // a vehicle that moved further than this in a tick was put elsewhere

// Do feet at `feet` (world) stand on the box (centre `c`, half extents `h`, in the body's own frame) of a body?
// `radius`: the walker's half width (he may stand on an edge).
inline bool stands_on(const glm::mat4& body, glm::vec3 c, glm::vec3 h, glm::vec3 feet, float radius) {
    const glm::vec3 l(glm::inverse(body) * glm::vec4(feet, 1.0f));
    return std::abs(l.x - c.x) <= h.x + radius && std::abs(l.z - c.z) <= h.z + radius &&
           l.y >= c.y + h.y - kStandUnder && l.y <= c.y + h.y + kStandOver;
}

struct Carry {
    bool on = false;            // carried this tick
    glm::vec3 move{ 0.0f };     // metres, to add to the walker's place before his own step
    float yaw = 0.0f;           // radians, to add to where he looks (0 looks toward -z; forward = (sin, ., -cos))
};

// The walker at `p`, on a body that went from `prev` to `now`.
inline Carry carry(const glm::mat4& prev, const glm::mat4& now, glm::vec3 p) {
    Carry c;
    const glm::vec3 q(now * glm::inverse(prev) * glm::vec4(p, 1.0f));
    c.move = q - p;
    if (!(glm::dot(c.move, c.move) < kJump * kJump)) { c.move = glm::vec3(0.0f); return c; }      // (also catches a broken matrix)
    const glm::vec3 f0 = -glm::vec3(prev[2]), f1 = -glm::vec3(now[2]);
    float d = std::atan2(f1.x, -f1.z) - std::atan2(f0.x, -f0.z);
    while (d > 3.14159265f) d -= 6.2831853f;
    while (d < -3.14159265f) d += 6.2831853f;
    c.yaw = d;
    c.on = true;
    return c;
}

// What the engine hands from the colliders' pass to the walker's step, once a tick.
struct Pending {
    Carry carry;
    glm::vec3 vel{ 0.0f };      // the vehicle's speed (smoothed), m/s
    bool got_on = false;        // this tick he came to stand on one: take `vel` out of his speed
    bool got_off = false;       // this tick he left one: add `vel` to his speed
};
inline Pending& pending() { static Pending p; return p; }

} // namespace vibe::platform
