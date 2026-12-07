#pragma once
// What is around a body for the limb guard (anim/limb_guard.h World), from what a place knows - a seat's point and
// facing, a counter's edge, a car's seat frame and wheel - in the world, brought into the pose's own space (the
// model's, before the look's height and width: people.h PersonLook). Simple boxes and capsules: the guard needs
// where a thing's surfaces are, not its triangles. Used by npc_world.cpp and player_body.cpp (people/limb_guard.cpp).
#include "anim/limb_guard.h"
#include "anim/seat_extras.h"

#include <glm/glm.hpp>

#include <cmath>

namespace vibe::limbworld {

namespace lb = anim::limb;

// World -> the pose's space (the inverse of the drawn model matrix, the look's scale in it).
struct Into {
    glm::mat4 Mi{1.0f};
    // a box: centre, half sizes along three world directions (unit, square to each other)
    void box(lb::World& w, glm::vec3 c, glm::vec3 half, glm::vec3 ax, glm::vec3 ay, glm::vec3 az, uint8_t touch) const {
        const glm::mat3 M(Mi);
        const glm::vec3 X = M * (ax * half.x), Y = M * (ay * half.y), Z = M * (az * half.z);
        const float lx = glm::length(X), ly = glm::length(Y), lz = glm::length(Z);
        if (lx < 1e-6f || ly < 1e-6f || lz < 1e-6f) return;
        w.add(lb::box(glm::vec3(Mi * glm::vec4(c, 1.0f)), glm::vec3(lx, ly, lz), glm::mat3(X / lx, Y / ly, Z / lz)), touch);
    }
    void capsule(lb::World& w, glm::vec3 a, glm::vec3 b, float r, uint8_t touch) const {
        const float s = glm::length(glm::mat3(Mi)[0]);
        w.add(lb::capsule(glm::vec3(Mi * glm::vec4(a, 1.0f)), glm::vec3(Mi * glm::vec4(b, 1.0f)), r * s), touch);
    }
};

// A car's seat: the cushion under the hips (for the legs), the door on `side` (+1 the hip frame's right, -1 its
// left; 0 none) up to the window's sill, and - at a wheel - its rim (for the knees and thighs).
// `hip`: the seat's hip frame (x right, y up, z back, origin the hips).
inline void car_seat(lb::World& w, const Into& to, const glm::mat4& hip, float side, const anim::SeatExtras* more) {
    const glm::vec3 r(hip[0]), u(hip[1]), b(hip[2]), h(hip[3]);
    to.box(w, h - u * 0.22f, glm::vec3(0.24f, 0.07f, 0.24f), r, u, b, lb::kLegs);
    // (the door's inside 0.40 m from the middle of the seat; its top a hand under the shoulder - an arm out of
    //  the window, leaning out, is above it)
    if (side != 0.0f) to.box(w, h + r * (side * 0.46f) + u * 0.04f, glm::vec3(0.06f, 0.26f, 0.50f), r, u, b, lb::kArms | lb::kLegs);
    if (more && more->wheel) {
        const glm::vec3 ax = glm::normalize(more->axis);
        glm::vec3 e1 = glm::cross(ax, glm::vec3(0.0f, 1.0f, 0.0f));
        if (glm::dot(e1, e1) < 1e-4f) e1 = glm::cross(ax, glm::vec3(1.0f, 0.0f, 0.0f));
        e1 = glm::normalize(e1);
        const glm::vec3 e2 = glm::cross(ax, e1);
        constexpr int kN = 8;
        constexpr float kR = 0.185f;
        for (int i = 0; i < kN; ++i) {
            const float a0 = 6.2831853f * float(i) / float(kN), a1 = 6.2831853f * float(i + 1) / float(kN);
            to.capsule(w, more->hub + (e1 * std::cos(a0) + e2 * std::sin(a0)) * kR, more->hub + (e1 * std::cos(a1) + e2 * std::sin(a1)) * kR, 0.017f, lb::kLegs);
        }
    }
}

}  // namespace vibe::limbworld
