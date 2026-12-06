#pragma once
// THE BEACH GUESTS' CARS (2026-12-06, second pass; npc_beach.cpp drives them, npc/beach_day.h says who comes when):
// some of the beach's guests come by car. A car comes down Shoreside's road from the south highway, along
// the quarter's north street into the car park's aisle, turns nose first into a bay and stands there for the
// day; its people get out and walk to the stairs. When their hours are over they walk back, get in, the car
// backs out of the bay and drives the same way out to the highway, where it leaves the world once no player
// is near enough to see it go. Nobody appears or vanishes at the car park.
//
// This file is the GEOMETRY (pure: tests/test_beach.cpp, tag [beach]): the car park is an aisle with a dead
// end - a line from its mouth, `into` it - and bays square to it on either side. A car turns in as a driver
// does (out to the far side first, a quarter circle, the last of it straight) and backs out the OTHER way
// round, its tail toward the dead end, so that it stands in the aisle with its nose to the mouth.
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace vibe::npc::beachcars {

constexpr float kTurn = 4.6f;            // the quarter circle's radius (a car turns in 4 m)
constexpr float kSwing = 1.8f;           // how far it swings out to the far side of the aisle first
constexpr float kBackSwing = 0.3f;       // ... and how far beyond the aisle's middle its rear axle goes backing out,
constexpr float kBackTurn = 4.6f;        //     on a circle of this radius
constexpr float kRunIn = 4.1f;           // metres of the aisle before the circle in which it swings out
constexpr float kBackEnd = 1.5f;         // metres past the circle it backs on along the aisle
constexpr float kDoor = 1.3f;            // a door's place: so far beside the car's middle

struct Park {
    glm::vec3 mouth{0.0f};               // the middle of the aisle where it leaves the street
    glm::vec2 into{0.0f, -1.0f};         // the way in (x, z; unit)
    float     length = 20.0f;            // from the mouth to the dead end
};
struct Bay { glm::vec3 p{0.0f}; float yaw = 0.0f; };

inline glm::vec2 side_of(const Park& P) { return glm::vec2(-P.into.y, P.into.x); }       // (to the right of the way in)
// A bay's place along the aisle (u, from the mouth) and beside it (w, + = right of the way in).
inline glm::vec2 along(const Park& P, glm::vec3 p) {
    const glm::vec2 d(p.x - P.mouth.x, p.z - P.mouth.z);
    return glm::vec2(glm::dot(d, P.into), glm::dot(d, side_of(P)));
}
inline glm::vec3 at(const Park& P, float u, float w, float y) {
    const glm::vec2 q = glm::vec2(P.mouth.x, P.mouth.z) + P.into * u + side_of(P) * w;
    return glm::vec3(q.x, y, q.y);
}
// The curve of a turn into (dir +1) a bay, or of the same turn mirrored along the aisle (dir -1: what a car
// backing out drives, read from the bay outward). From the aisle to the bay's middle.
inline std::vector<glm::vec3> curve(const Park& P, glm::vec3 bay, float dir, float swing = kSwing, float R = kTurn) {
    const glm::vec2 b = along(P, bay);
    const float s = b.y >= 0.0f ? 1.0f : -1.0f, y = bay.y, k = swing / kSwing;
    auto pt = [&](float du, float w) { return at(P, b.x + dir * du, s * w, y); };
    std::vector<glm::vec3> p = { pt(-(R + kRunIn), 0.0f), pt(-(R + 2.7f), -0.35f * k), pt(-(R + 1.2f), -1.2f * k) };
    for (float a = 0.0f; a <= 90.1f; a += 15.0f) {
        const float r = a * 0.0174533f;
        p.push_back(pt(-(R - R * std::sin(r)), -swing + R * (1.0f - std::cos(r))));
    }
    if (std::abs(b.y) > R - swing + 0.6f) p.push_back(pt(0.0f, 0.5f * (R - swing + std::abs(b.y))));
    p.push_back(bay);
    return p;
}
// Nose first into the bay, from the aisle's line.
inline std::vector<glm::vec3> bay_in(const Park& P, glm::vec3 bay) { return curve(P, bay, 1.0f); }
// Backwards out of it: from the bay to where it stands in the aisle, nose to the mouth (the rear axle leads).
inline std::vector<glm::vec3> bay_back(const Park& P, glm::vec3 bay) {
    // (its tail stays clear of the cars in the bays opposite; its nose swings over the bay beside it - guest_bay)
    std::vector<glm::vec3> c = curve(P, bay, -1.0f, kBackSwing, kBackTurn);
    std::reverse(c.begin(), c.end());
    // (the mirrored run-in is longer than a car backs: it stops kBackEnd past the circle)
    const float u_end = along(P, bay).x + kBackTurn + kBackEnd;
    while (c.size() > 2 && along(P, c.back()).x > u_end + 0.05f) c.pop_back();
    return c;
}
// Can a car use this bay both ways? The turn in needs the run-in before it (the street's corner may be
// part of it: 2 m of grace), the way out the room behind it before the dead end (a car's rear overhang).
inline bool usable(const Park& P, glm::vec3 bay) {
    const glm::vec2 b = along(P, bay);
    return b.x - (kTurn + kRunIn) > -2.0f && b.x + kTurn + kBackEnd + 2.4f < P.length && std::abs(b.y) > 3.5f && std::abs(b.y) < 8.0f;
}
// Does a guest's car park in bay k? Every second of the usable bays of its side, from the mouth: a car turning in
// or backing out swings its nose over the bay beside it (the bays are 2.6 m apart, a car is 1.9 m wide, and the
// vehicles' guard lets no outline touch another), so the bays beside a guest's bay stay empty.
inline bool guest_bay(const Park& P, const std::vector<glm::vec4>& bays, size_t k) {
    if (k >= bays.size() || !usable(P, glm::vec3(bays[k]))) return false;
    const glm::vec2 a = along(P, glm::vec3(bays[k]));
    int before = 0;
    for (const glm::vec4& o : bays) {
        if (!usable(P, glm::vec3(o))) continue;
        const glm::vec2 c = along(P, glm::vec3(o));
        if ((c.y > 0.0f) == (a.y > 0.0f) && c.x < a.x - 0.5f) ++before;
    }
    return before % 2 == 0;
}
// Where somebody stands at a door of a car: seat 0 the driver's (left), 1 beside him, 2 behind on the right.
inline glm::vec3 door(glm::vec3 car, float yaw, int seat) {
    const glm::vec3 f(std::sin(yaw), 0.0f, -std::cos(yaw)), r(std::cos(yaw), 0.0f, std::sin(yaw));
    return car + r * (seat == 0 ? -kDoor : kDoor) + f * (seat == 2 ? -0.55f : 0.30f);
}
// A point of the aisle beside a place (a door): where somebody on foot leaves the aisle for it.
inline glm::vec3 aisle_beside(const Park& P, glm::vec3 p) { return at(P, std::clamp(along(P, p).x, 1.0f, P.length - 1.0f), 0.0f, P.mouth.y); }

}  // namespace vibe::npc::beachcars
