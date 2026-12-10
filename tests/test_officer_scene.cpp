// The officer at a scene (src/npc/officer_scene.h): he walks to the place itself, stops clear of it, never into a wall,
// and goes through looking round, kneeling at a body, the phone and pointing. And in the NPC world: a police car sent
// to a place 40 m off its stop - the officer ends up beside the place, not on a post beside his car.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <set>

#include "npc/officer_scene.h"

using namespace vibe;
using namespace vibe::npc;

namespace {
float flat(glm::vec3 a, glm::vec3 b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); }
}  // namespace

TEST_CASE("officer: he walks to the place and stops beside it - a body close, a crater clear of its rim", "[security][officer]") {
    const auto open = [](glm::vec3, glm::vec3) { return true; };
    const glm::vec3 car(0.0f, 0.0f, 0.0f), body(30.0f, 0.0f, 12.0f);
    const glm::vec3 g = officer_goal(car, body, 0.0f, open);
    REQUIRE(std::abs(flat(g, body) - kOfficerStandOff) < 0.05f);              // 1.3 m from the body
    const glm::vec3 hole(0.0f, 0.0f, -40.0f);
    const glm::vec3 h = officer_goal(car, hole, 4.5f, open);
    REQUIRE(std::abs(flat(h, hole) - (kOfficerStandOff + 4.5f)) < 0.05f);     // never into the hole
    REQUIRE(flat(officer_goal(car, glm::vec3(1.0f, 0.0f, 0.0f), 0.0f, open), car) < 1e-4f);     // already there
    const glm::vec3 far_away(500.0f, 0.0f, 0.0f);
    REQUIRE(std::abs(flat(officer_goal(car, far_away, 0.0f, open), car) - kOfficerReach) < 0.05f);     // no further than his reach
}

TEST_CASE("officer: a wall on the line - he stops at it, on the line to the place, not back at the car", "[security][officer]") {
    const glm::vec3 car(0.0f, 0.0f, 0.0f), body(40.0f, 0.0f, 0.0f);
    const auto wall = [](glm::vec3 p, glm::vec3) { return p.x < 22.0f; };     // a wall at x = 22
    const glm::vec3 g = officer_goal(car, body, 0.0f, wall);
    REQUIRE(g.x > 20.9f); REQUIRE(g.x < 22.0f);
    REQUIRE(std::abs(g.z) < 1e-4f);
    // a step he does not walk up: a 1.5 m bank at x = 10 (the caller compares the ground's height of two points)
    const auto bank = [](glm::vec3 p, glm::vec3 prev) { const float y = p.x > 10.0f ? 1.5f : 0.0f, y0 = prev.x > 10.0f ? 1.5f : 0.0f; return std::abs(y - y0) <= kOfficerStep; };
    const glm::vec3 b = officer_goal(car, body, 0.0f, bank);
    REQUIRE(b.x <= 10.0f); REQUIRE(b.x > 9.0f);
}

TEST_CASE("officer: at the scene he looks round, kneels at a body, phones, points - by turns", "[security][officer]") {
    std::set<int> seen_body, seen_hole;
    bool phone_in_hand = false, looked_left = false, looked_right = false;
    for (float t = 0.0f; t < 64.0f; t += 0.25f) {
        const OfficerBeat b = officer_beat(t, 7u, true);
        seen_body.insert(b.manner);
        phone_in_hand |= b.phone && b.manner == kRingPhone;
        REQUIRE((b.phone == (b.manner == kRingPhone)));                     // the phone only while on it
        looked_left |= b.look < -0.6f; looked_right |= b.look > 0.6f;
        REQUIRE(std::abs(b.look) < 1.2f);                                    // never his back to the place
        seen_hole.insert(officer_beat(t, 7u, false).manner);
    }
    REQUIRE(seen_body.count(kRingWatch)); REQUIRE(seen_body.count(kRingKneel)); REQUIRE(seen_body.count(kRingPhone)); REQUIRE(seen_body.count(kRingPoint));
    REQUIRE(phone_in_hand); REQUIRE(looked_left); REQUIRE(looked_right);
    REQUIRE_FALSE(seen_hole.count(kRingKneel));                              // at a crater: no kneeling
    // officers are not in step: a second into the scene, twenty of them look all ways round it
    float lo = 9.0f, hi = -9.0f;
    for (uint32_t s = 1; s <= 20; ++s) { const float l = officer_beat(1.0f, s, true).look; lo = std::min(lo, l); hi = std::max(hi, l); }
    REQUIRE(hi - lo > 1.2f);
}

TEST_CASE("officer: his car creeps over to the shoulder before it stands - not past its run, not without him", "[security][officer]") {
    REQUIRE(call_pull_over(1.9f, 4.4f, 0.0f, true) == kPullOverV);         // in its lane at its stop: on, over
    REQUIRE(call_pull_over(4.2f, 4.4f, -5.0f, true) == kPullOverV);        // half over, a little past it: still on
    REQUIRE(call_pull_over(4.36f, 4.4f, 0.0f, true) < 0.0f);               // on the shoulder: stands
    REQUIRE(call_pull_over(1.9f, 4.4f, -kPullOverRun - 1.0f, true) < 0.0f);     // no further than its run
    REQUIRE(call_pull_over(1.9f, 4.4f, 0.0f, false) < 0.0f);               // its officer out: nobody drives it
    REQUIRE(call_pull_over(1.9f, 4.4f, 600.0f, true) == kPullOverV);       // held up far short of its place (police_stop)
}
