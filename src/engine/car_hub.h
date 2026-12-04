#pragma once
// THE HUB CARRIER'S FRAME (2026-12-04, the owner: "brake calipers are rotating with wheels. not good.").
// A wheel's matrix carries its place, its axle (column 0: steering, camber, the suspension's travel) and its
// spin about that axle. What is bolted to the hub carrier - the brake caliper, a dust shield - has the first
// two and not the third: it is drawn with the wheel's place and axle and the BODY's up.
//   carrier(wheel, body): column 0 the wheel's axle, column 1 the body's up made square to the axle, column 2
//   their cross product (the same handedness as the wheel's), column 3 the wheel's place; each column as long
//   as the wheel's own (a scaled wheel keeps its scale).
// No engine types (tests/test_car_hub.cpp).
#include <glm/glm.hpp>

namespace vibe::car_hub {

inline glm::mat4 carrier(const glm::mat4& wheel, const glm::mat4& body) {
    const glm::vec3 ax(wheel[0]), wy(wheel[1]), wz(wheel[2]);
    const float lx = glm::length(ax), ly = glm::length(wy), lz = glm::length(wz);
    if (lx < 1e-6f) return wheel;
    const glm::vec3 x = ax / lx;
    glm::vec3 up(body[1]);
    up -= x * glm::dot(up, x);
    if (glm::dot(up, up) < 1e-8f) return wheel;          // (the axle along the body's up: a wheel torn round - as it is)
    const glm::vec3 y = glm::normalize(up);
    glm::vec3 z = glm::cross(x, y);
    if (glm::dot(glm::cross(ax, wy), wz) < 0.0f) z = -z;      // (a mirrored wheel stays mirrored)
    glm::mat4 m(1.0f);
    m[0] = glm::vec4(x * lx, 0.0f);
    m[1] = glm::vec4(y * ly, 0.0f);
    m[2] = glm::vec4(z * lz, 0.0f);
    m[3] = wheel[3];
    return m;
}

} // namespace vibe::car_hub
