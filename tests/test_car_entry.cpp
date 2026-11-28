// Getting into and out of a car: the sequence as numbers (src/engine/car_entry.h).
#include "engine/car_entry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <glm/geometric.hpp>

#include <cmath>

using namespace vibe::car_entry;

namespace {
Geom saloon() {
    Geom g;
    g.side = -1.0f; g.x_out = 0.92f; g.z_hinge = -0.95f; g.z_latch = 0.20f; g.sill = 0.32f; g.top = 1.30f;
    g.open_rad = 1.12f; g.hip = { -0.37f, 0.52f, 0.15f }; g.roof = 1.42f; g.variant = Variant::Normal; g.t_in = 1.3f;
    return g;
}
}  // namespace

TEST_CASE("getting in: walk, the hand on the handle, the door, round it, in, shut, hands", "[car_entry]") {
    const Geom g = saloon();
    const Plan p = plan_enter(g, glm::vec3(-2.5f, 0.0f, 1.5f), 0.0f);
    Phase last = Phase::Walk;
    int order[16] = {}; int n = 0;
    float door_max = 0.0f;
    glm::vec3 feet_last = p.from;
    bool reached = false;
    for (float t = 0.0f; t <= p.total + 0.05f; t += 1.0f / 120.0f) {
        const Frame f = at(p, t);
        if (n == 0 || f.phase != last) { order[n++] = int(f.phase); last = f.phase; }
        door_max = std::max(door_max, f.door);
        if (f.phase == Phase::Reach || f.phase == Phase::Open) {
            // the rear hand (the right, at the left door) holds the handle, wherever the door has swung it
            CHECK(f.hold[1]);
            CHECK(glm::distance(f.grip[1], handle(g, std::max(f.door, 0.0f), false)) < 1e-4f);
            reached = true;
        }
        if (!f.seated && f.clip == 0) {      // (the feet never jump while walking)
            CHECK(glm::distance(f.feet, feet_last) < 0.05f);
            feet_last = f.feet;
        }
        if (f.clip == 1) feet_last = f.feet;
    }
    REQUIRE(n >= 8);
    const int want[] = { int(Phase::Walk), int(Phase::Reach), int(Phase::Open), int(Phase::Round), int(Phase::StepIn), int(Phase::Shut), int(Phase::Hands), int(Phase::Done) };
    for (int i = 0; i < 8; ++i) CHECK(order[i] == want[i]);
    CHECK(reached);
    CHECK(door_max == Catch::Approx(1.0f));
    CHECK(at(p, 0.0f).door == 0.0f);
    CHECK(at(p, p.total).door == 0.0f);                 // shut at the end
    CHECK(at(p, p.total).seated);
    CHECK(p.total > 3.0f); CHECK(p.total < 5.0f);
}

TEST_CASE("the handle swings with the door, round its hinge, outward", "[car_entry]") {
    const Geom g = saloon();
    const glm::vec3 shut = handle(g, 0.0f, false), open = handle(g, 1.0f, false);
    const glm::vec3 hinge(g.side * g.x_out, shut.y, g.z_hinge);
    CHECK(std::abs(glm::distance(shut, hinge) - glm::distance(open, hinge)) < 1e-4f);
    CHECK(open.x < shut.x - 0.5f);                      // out to the left
    Geom r = g; r.side = 1.0f;
    CHECK(handle(r, 1.0f, false).x > handle(r, 0.0f, false).x + 0.5f);      // ... and to the right on that side
}

TEST_CASE("an open-sided car or a lost door: no door in it; the truck takes longer than the sports car", "[car_entry]") {
    Geom g = saloon(); g.door = false; g.variant = Variant::Open;
    const Plan p = plan_enter(g, glm::vec3(-2.0f, 0.0f, 0.0f), 0.0f);
    CHECK(p.t_end[int(Phase::Reach)] == 0.0f);
    CHECK(p.t_end[int(Phase::Shut)] == 0.0f);
    for (float t = 0.0f; t <= p.total; t += 0.05f) CHECK(at(p, t).door < 0.01f);
    Geom low = saloon(); low.variant = Variant::Low; low.t_in = 1.55f;
    Geom truck = saloon(); truck.variant = Variant::Climb; truck.t_in = 1.8f;
    CHECK(plan_enter(truck, glm::vec3(-2.0f, 0.0f, 1.0f), 0.0f).total > plan_enter(low, glm::vec3(-2.0f, 0.0f, 1.0f), 0.0f).total);
    // a high car: a hand on the grab handle while stepping up
    bool grab = false;
    const Plan tp = plan_enter(truck, glm::vec3(-2.0f, 0.0f, 1.0f), 0.0f);
    for (float t = 0.0f; t <= tp.total; t += 0.02f) { const Frame f = at(tp, t); if (f.phase == Phase::StepIn && f.hold[1] && f.grip[1].y > truck.roof - 0.2f) grab = true; }
    CHECK(grab);
}

TEST_CASE("in by the other door: along the seat to the wheel", "[car_entry]") {
    Geom g = saloon(); g.side = 1.0f; g.hip.x = 0.37f; g.slide = true;
    const Plan p = plan_enter(g, glm::vec3(2.5f, 0.0f, 1.0f), 0.0f);
    CHECK(p.t_end[int(Phase::Slide)] > 0.0f);
    CHECK(at(p, 0.0f).feet.x > 0.0f);
    CHECK(at(p, p.total).seat_x == Catch::Approx(-0.37f));      // the driver's seat
}

TEST_CASE("getting out: the door pushed open, out, round it, shut from outside", "[car_entry]") {
    const Geom g = saloon();
    const Plan p = plan_exit(g);
    CHECK(at(p, 0.0f).seated);
    CHECK(at(p, 0.0f).door == 0.0f);
    float door_max = 0.0f; bool clip = false;
    for (float t = 0.0f; t <= p.total; t += 0.02f) { const Frame f = at(p, t); door_max = std::max(door_max, f.door); clip |= f.clip == 2; }
    CHECK(clip);
    CHECK(door_max > 0.95f);
    const Frame end = at(p, p.total + 1.0f);
    CHECK(!end.seated);
    CHECK(end.door == 0.0f);
    CHECK(end.feet.x < -g.x_out);                        // outside, on its side
}
