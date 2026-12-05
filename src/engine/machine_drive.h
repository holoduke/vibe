#pragma once
// MACHINES AS CARS (2026-12-05; the owner: "drive all cars" - the road roller and the airfield's vehicles).
// docs/ARCHITECTURE.md "Every vehicle with wheels is drivable".
//
// The engine's car (vk_engine/jeep.cpp, state/jeep.h) has four physics wheels and one rigid body. Two kinds of
// machine need a little more in the DRAWING only (the physics stays the four wheels):
//   * AN ARTICULATED MACHINE (the tandem roller): the front half turns about a vertical pivot instead of its
//     wheels. Its physics steers the front wheels by `d`; the front half is drawn turned by the articulation that
//     drives the same circle (artic_angle), and the front drum with it (front_wheel_m).
//   * A THIRD AXLE (the crash tender's and the refuellers' rear tandem): drawn `dz` metres behind the rear axle,
//     turning and riding as the rear wheel of its side (extra_axle_m).
// Pure functions: tests/test_vehicles_all.cpp "[machines]".
#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace vibe::machine {

// The articulation (radians, + the same way as the steer) that drives the circle a front-steered car of the same
// wheelbase drives with its front wheels steered by `d`, for a pivot in the middle of the wheelbase: the turning
// centre on the rear axle's line, R = L / tan d (front-steered) = (L / 2) / tan(g / 2) (articulated).
inline float artic_angle(float d) { return 2.0f * std::atan(0.5f * std::tan(d)); }

// The yaw (radians, about the body's +y) of a wheel drawn with `wheel` on a body `body`: the wheel's own axle
// (its +x) in the body's frame - the spin about that axle does not move it.
inline float wheel_yaw(const glm::mat4& body, const glm::mat4& wheel) {
    const glm::vec3 ax = glm::vec3(glm::inverse(body) * glm::vec4(glm::vec3(wheel[0]), 0.0f));
    return std::atan2(-ax.z, ax.x);
}

// The front half's frame: the body turned by `g` about the vertical through `pivot` (the body's frame).
inline glm::mat4 artic_m(const glm::mat4& body, glm::vec3 pivot, float g) {
    return body * glm::translate(glm::mat4(1.0f), pivot) * glm::rotate(glm::mat4(1.0f), g, glm::vec3(0.0f, 1.0f, 0.0f)) *
           glm::translate(glm::mat4(1.0f), -pivot);
}

// A front wheel drawn with the front half: `m` the wheel as the physics has it (steered by `d` about its own
// middle, spun, on its spring); its own steer taken back about its middle, then turned with the front half.
inline glm::mat4 front_wheel_m(const glm::mat4& body, const glm::mat4& m, float d, glm::vec3 pivot, float g) {
    const glm::mat4 inv = glm::inverse(body);
    const glm::vec3 c = glm::vec3((inv * m)[3]);
    const glm::mat4 unsteer = glm::translate(glm::mat4(1.0f), c) * glm::rotate(glm::mat4(1.0f), -d, glm::vec3(0.0f, 1.0f, 0.0f)) *
                              glm::translate(glm::mat4(1.0f), -c);
    return artic_m(body, pivot, g) * unsteer * inv * m;
}

// A wheel of an axle `dz` metres behind the rear one (+z of the body): the rear wheel `m` moved along the body.
inline glm::mat4 extra_axle_m(const glm::mat4& body, const glm::mat4& m, float dz) {
    const glm::vec3 back = glm::normalize(glm::vec3(body[2]));
    return glm::translate(glm::mat4(1.0f), back * dz) * m;
}

}  // namespace vibe::machine
