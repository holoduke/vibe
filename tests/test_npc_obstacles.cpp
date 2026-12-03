// The players' and the other systems' vehicles as the course's traffic sees them (npc.cpp build_things):
// what finding them on the road costs. One that drives about AWAY from the road must not be looked for
// along the whole course again and again (2026-12-03: that was 5 - 10 ms every third step of the world).
#include <catch2/catch_test_macros.hpp>

#include "npc/npc.h"

#include <cmath>
#include <memory>

using namespace vibe;

namespace {
// A straight road of 6 km along +z, then back to its start far away (the test never gets there).
// `calls` counts how often the world asks where a point of it is.
npc::Road counted_road(std::shared_ptr<long> calls) {
    npc::Road r;
    r.length = 6000.0f;
    r.at = [calls](float s, glm::vec3& pos, glm::vec2& dir) {
        ++*calls;
        pos = glm::vec3(0.0f, 0.0f, s); dir = glm::vec2(0.0f, 1.0f);
        return true;
    };
    return r;
}
}  // namespace

TEST_CASE("npc obstacles: a vehicle driving about far from the course costs no look along all of it", "[npc][npc_obstacles]") {
    auto calls = std::make_shared<long>(0);
    npc::World w;
    w.set_road(counted_road(calls));
    w.populate(3, 0);
    npc::Obstacle o; o.id = 7; o.pos = glm::vec3(800.0f, 0.0f, 1000.0f);        // 800 m beside the road
    w.set_obstacles({ o });
    w.update(npc::kStep);                             // (found once: a look along the whole road)
    const long first = *calls;
    REQUIRE(first >= 600);                            // 6 km in steps of 10 m
    *calls = 0;
    for (int i = 0; i < 300; ++i) {                   // half a minute at 10 m/s, along the road, 800 m from it
        o.pos.z += 1.0f; o.vel = glm::vec3(0.0f, 0.0f, 10.0f);
        w.set_obstacles({ o });
        w.update(npc::kStep);
    }
    INFO("looks at the road in 300 steps: " << *calls << " (the first step: " << first << ")");
    REQUIRE(*calls < first);                          // was: one whole look every third step, 100 x `first`
}

TEST_CASE("npc obstacles: a vehicle that comes from far away onto the lane is still seen in time", "[npc][npc_obstacles]") {
    auto calls = std::make_shared<long>(0);
    npc::World w;
    w.set_road(counted_road(calls));
    w.populate(3, 0);
    const int c = w.add_car(100.0f, 1, 20.0f);        // drives up the road in its lane (x = -1.9)
    // It starts 400 m from the road and drives straight at the lane 500 m ahead of the car, 25 m a step
    // (far faster than anything drives), then stands there.
    npc::Obstacle o; o.id = 4; o.pos = glm::vec3(-401.9f, 0.0f, 600.0f); o.yaw = 3.14159265f;
    float nearest = 1e9f;
    for (int i = 0; i < 10 * 60; ++i) {
        if (o.pos.x < -1.9f) o.pos.x = std::min(o.pos.x + 25.0f, -1.9f);
        w.set_obstacles({ o });
        w.update(npc::kStep);
        if (o.pos.x >= -1.9f) nearest = std::min(nearest, glm::distance(w.state()[size_t(c)].pos, o.pos));
    }
    const npc::View v = w.state()[size_t(c)];
    INFO("nearest to it " << nearest << " m; after a minute the car is at z " << v.pos.z << ", x " << v.pos.x << ", " << v.speed << " m/s");
    REQUIRE(nearest > 2.25f);                         // never in it: beside it at least (two car widths are 2.04 m)
    REQUIRE(v.pos.z > 650.0f);                        // and it went round it, as round a car left on the lane
    REQUIRE(w.sane());
}
