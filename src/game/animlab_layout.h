#pragma once
// THE ANIMATION LAB's FLOOR (2026-12-12, agent "animlab"; docs/animation/animlab.md). What stands in the lab, in its
// own coordinates: metres, y up, the floor's top at y 0, x east, z south (yaw 0 faces -z, as the player's). Pure data
// and maths - the engine (vk_engine/player/animlab.cpp) lays it at the lab's origin as meshes, collider boxes and
// sloping pads; the unit tests (tests/anim/test_animlab.cpp) check the slopes, the steps and the spots.
//
//   floor      80 x 80 m, a metre grid (every fifth line wider), a rail round the edge
//   ramps      10 deg (z -32 .. -27) and 20 deg (z -22 .. -17): up along +x from x 0, a level top, down again
//   stairs     z -12 .. -7: ten steps of 17 x 30 cm up from x 0, a landing, nine down
//   dummies    a post with a body and a head, 5, 15 and 30 m in front of the firing spot
//   spots      where each scenario starts (game/animlab_script.h)
#include <glm/glm.hpp>

#include <cmath>
#include <vector>

namespace vibe::game::animlab {

inline constexpr float kHalf = 40.0f;                 // the floor's half size (m)
inline constexpr float kRailH = 1.1f, kRailW = 0.2f;

enum class Paint : int { Floor = 0, Grid, Rail, Ramp, Stair, Post, Dummy };

struct Box { glm::vec3 lo, hi; Paint paint; };
// A sloping pad: its top runs from h0 at x0 to h1 at x1 (the engine's DrivePad: slopes run along x only).
struct Pad { float x0, z0, x1, z1, h0, h1; };
struct Ramp { float deg; float z0, z1; float run; float top; };      // up from x 0 to x run, level to run + top, down to 2 run + top
struct Spot { glm::vec2 xz; float yaw; };                           // yaw radians (0 faces -z)

inline constexpr float kPi = 3.14159265358979f;
inline const Ramp kRamps[2] = { { 10.0f, -32.0f, -27.0f, 10.0f, 4.0f }, { 20.0f, -22.0f, -17.0f, 8.0f, 4.0f } };
inline float ramp_rise(const Ramp& r) { return std::tan(r.deg * kPi / 180.0f) * r.run; }
// The ramp's surface over x (0 outside it).
inline float ramp_height(const Ramp& r, float x) {
    const float h = ramp_rise(r);
    if (x <= 0.0f || x >= 2.0f * r.run + r.top) return 0.0f;
    if (x < r.run) return h * x / r.run;
    if (x <= r.run + r.top) return h;
    return h * (2.0f * r.run + r.top - x) / r.run;
}

inline constexpr int kSteps = 10;
inline constexpr float kRise = 0.17f, kTread = 0.30f, kLanding = 3.0f, kStairZ0 = -12.0f, kStairZ1 = -7.0f;

// The firing spot and the dummies in front of it.
inline const Spot kFireSpot{ { 25.0f, 34.0f }, 0.0f };
inline constexpr float kDummyDist[3] = { 5.0f, 15.0f, 30.0f };

// Where the scenarios start.
inline const Spot kRunSpot{ { -15.0f, 34.0f }, 0.0f };          // a 70 m lane toward -z
inline const Spot kTurnSpot{ { -20.0f, 12.0f }, 0.0f };         // room for turns either way
inline const Spot kRampSpot[2] = { { { -4.0f, -29.5f }, kPi * 0.5f }, { { -4.0f, -19.5f }, kPi * 0.5f } };      // facing +x
inline const Spot kStairSpot{ { -4.0f, -9.5f }, kPi * 0.5f };

// Every collider box (they are also drawn) and every sloping pad of the lab.
inline void layout(std::vector<Box>& boxes, std::vector<Pad>& pads) {
    boxes.clear(); pads.clear();
    boxes.push_back({ { -kHalf, -1.0f, -kHalf }, { kHalf, 0.0f, kHalf }, Paint::Floor });
    // the rail round the edge
    boxes.push_back({ { -kHalf, 0.0f, -kHalf }, { kHalf, kRailH, -kHalf + kRailW }, Paint::Rail });
    boxes.push_back({ { -kHalf, 0.0f, kHalf - kRailW }, { kHalf, kRailH, kHalf }, Paint::Rail });
    boxes.push_back({ { -kHalf, 0.0f, -kHalf }, { -kHalf + kRailW, kRailH, kHalf }, Paint::Rail });
    boxes.push_back({ { kHalf - kRailW, 0.0f, -kHalf }, { kHalf, kRailH, kHalf }, Paint::Rail });
    // the ramps: the walker's floor is the pad; under it boxes in 0.5 m slices whose tops stay 6 cm under the slope (a wall
    // from the side, never a lip under the feet), and the level top as a box
    for (const Ramp& r : kRamps) {
        const float h = ramp_rise(r), end = 2.0f * r.run + r.top;
        pads.push_back({ 0.0f, r.z0, r.run, r.z1, 0.0f, h });
        pads.push_back({ r.run + r.top, r.z0, end, r.z1, h, 0.0f });
        for (float x = 0.0f; x < r.run - 1e-3f; x += 0.5f) {
            const float t = std::max(ramp_height(r, x) - 0.06f, 0.0f);
            if (t > 0.0f) boxes.push_back({ { x, 0.0f, r.z0 }, { x + 0.5f, t, r.z1 }, Paint::Ramp });
            const float xd = end - x - 0.5f;          // (the same slice on the way down)
            if (t > 0.0f) boxes.push_back({ { xd, 0.0f, r.z0 }, { xd + 0.5f, t, r.z1 }, Paint::Ramp });
        }
        boxes.push_back({ { r.run, 0.0f, r.z0 }, { r.run + r.top, h, r.z1 }, Paint::Ramp });
    }
    // the stairs: up, the landing, down
    for (int i = 0; i < kSteps; ++i)
        boxes.push_back({ { kTread * float(i), 0.0f, kStairZ0 }, { kTread * float(i + 1), kRise * float(i + 1), kStairZ1 }, Paint::Stair });
    const float top = kRise * float(kSteps), x1 = kTread * float(kSteps);
    boxes.push_back({ { x1, 0.0f, kStairZ0 }, { x1 + kLanding, top, kStairZ1 }, Paint::Stair });
    for (int j = 0; j < kSteps - 1; ++j)
        boxes.push_back({ { x1 + kLanding + kTread * float(j), 0.0f, kStairZ0 }, { x1 + kLanding + kTread * float(j + 1), top - kRise * float(j + 1), kStairZ1 }, Paint::Stair });
    // the dummies: a post, a body, a head
    for (float d : kDummyDist) {
        const glm::vec2 c = kFireSpot.xz + glm::vec2(std::sin(kFireSpot.yaw), -std::cos(kFireSpot.yaw)) * d;
        boxes.push_back({ { c.x - 0.06f, 0.0f, c.y - 0.06f }, { c.x + 0.06f, 1.0f, c.y + 0.06f }, Paint::Post });
        boxes.push_back({ { c.x - 0.24f, 1.0f, c.y - 0.13f }, { c.x + 0.24f, 1.6f, c.y + 0.13f }, Paint::Dummy });
        boxes.push_back({ { c.x - 0.11f, 1.62f, c.y - 0.11f }, { c.x + 0.11f, 1.84f, c.y + 0.11f }, Paint::Dummy });
    }
}

// The top of the lab's floor under (x, z): the highest box top or pad there that is not above `reach` (lab
// coordinates; for tests and the spots' check).
inline float floor_at(const std::vector<Box>& boxes, const std::vector<Pad>& pads, float x, float z, float reach = 1e9f) {
    float g = -1e9f;
    for (const Box& b : boxes)
        if (x >= b.lo.x && x <= b.hi.x && z >= b.lo.z && z <= b.hi.z && b.hi.y <= reach) g = std::max(g, b.hi.y);
    for (const Pad& p : pads)
        if (x >= p.x0 && x <= p.x1 && z >= p.z0 && z <= p.z1) {
            const float t = (x - p.x0) / std::max(p.x1 - p.x0, 0.01f);
            g = std::max(g, p.h0 + (p.h1 - p.h0) * t);
        }
    return g;
}

}  // namespace vibe::game::animlab
