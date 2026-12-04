// The quarry's lorries at a hole in the road (npc/quarry.cpp): round it where there is a way, turned away where there is none.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

#include "npc/quarry.h"
#include "npc/vehicle_space.h"

using namespace vibe;

namespace {
// A yard west of a straight road that runs north-south at x = 100; the drop 1000 m down it.
void hole_site(npc::Quarry& q, npc::VehicleSpace& space) {
    npc::QuarrySite s;
    s.in = { glm::vec3(101.9f, 0.0f, 40.0f), glm::vec3(60.0f, 0.0f, 40.0f), glm::vec3(20.0f, 0.0f, 40.0f) };
    s.out = { glm::vec3(20.0f, 0.0f, 40.0f), glm::vec3(20.0f, 0.0f, 20.0f) };
    s.exit = { glm::vec3(20.0f, 0.0f, 20.0f), glm::vec3(60.0f, 0.0f, 20.0f), glm::vec3(98.1f, 0.0f, 30.0f) };
    s.yard = glm::vec4(0.0f, 0.0f, 60.0f, 60.0f);
    s.drops = { glm::vec3(100.0f, 0.0f, 1000.0f) };
    REQUIRE(q.set_site(s));
    std::vector<npc::RoadGraph::LineIn> lines(1);
    for (float z = -100.0f; z <= 1200.0f; z += 25.0f) lines[0].pts.push_back(glm::vec3(100.0f, 0.0f, z));
    lines[0].lane = 1.9f; lines[0].half_w = 5.5f;
    q.set_roads(lines);
    q.set_space(&space);
    q.populate(7, 1);
}
// (slide: the most it moved ACROSS the way it faces, m/s - 2026-12-04, "dump trucks are sliding sideways")
struct Seen { float nearest = 1e9f; bool beyond = false, home_again = false; float slide = 0.0f, slide_x = 0.0f, slide_z = 0.0f; };
Seen run(npc::Quarry& q, glm::vec3 hole, float seconds, bool stop_at_turn) {
    Seen r;
    std::vector<npc::Quarry::Unit> u;
    bool turned = false, have = false;
    glm::vec3 last(0.0f); float last_yaw = 0.0f;
    for (float t = 0.0f; t < seconds; t += 0.1f) {
        q.update(0.1f);
        q.units(u);
        if (u.empty()) break;
        const glm::vec3 p = u[0].pos;
        if (std::abs(p.y) > 1000.0f) { have = false; continue; }      // (out of the fleet a moment)
        if (have && glm::distance(p, last) < 3.0f) {
            // its REAR AXLE (1.8 m behind its middle: the wheels that do not steer) across the way it faces (the mean
            // of the step's two headings), while it drives forward on the road
            const float ym = last_yaw + 0.5f * std::remainder(u[0].yaw - last_yaw, 6.2831853f);
            const glm::vec2 ra(p.x - std::sin(u[0].yaw) * 1.8f, p.z + std::cos(u[0].yaw) * 1.8f), rb(last.x - std::sin(last_yaw) * 1.8f, last.z + std::cos(last_yaw) * 1.8f);
            const float across = std::abs((ra.x - rb.x) * std::cos(ym) + (ra.y - rb.y) * std::sin(ym)) / 0.1f;
            if (u[0].speed > 0.0f && across > r.slide) { r.slide = across; r.slide_x = p.x; r.slide_z = p.z; }
        }
        have = true; last = p; last_yaw = u[0].yaw;
        r.nearest = std::min(r.nearest, std::max(std::abs(p.x - hole.x), std::abs(p.z - hole.z)));
        if (p.z > hole.z + 60.0f) r.beyond = true;
        if (q.turned_away() > 0) turned = true;
        if (turned && p.x < 60.0f) { r.home_again = true; if (stop_at_turn) break; }
    }
    return r;
}
}  // namespace

TEST_CASE("a lorry goes round a hole in the road and delivers its load", "[quarry][hole]") {
    npc::VehicleSpace space;
    npc::Quarry q;
    hole_site(q, space);
    const glm::vec3 hole(100.0f, 0.0f, 500.0f);
    space.put(npc::vs_box(npc::vs_key(npc::VSys::Hazard, 1u), hole, 0.0f, 3.0f, 3.0f, 0.0f, npc::kVsParked));
    const Seen r = run(q, hole, 600.0f, false);
    INFO(q.describe());
    INFO("nearest the hole's middle " << r.nearest << " m, loads out " << q.loads_out() << ", turned away " << q.turned_away());
    INFO("the most it moved across the way it faces: " << r.slide << " m/s at (" << r.slide_x << ", " << r.slide_z << ")");
    REQUIRE(r.nearest > 3.0f + 0.9f);        // never in it (its own half width is a metre)
    REQUIRE(r.beyond);                       // past it
    REQUIRE(q.loads_out() >= 1);             // and tipped at its drop
    REQUIRE(q.turned_away() == 0);
    REQUIRE(r.slide < 0.30f);                // it steered round: no speed across its own length (it was 1.2 m/s)
}

TEST_CASE("a lorry at a hole with no way round turns round in the road and drives back - it does not stand there for good", "[quarry][hole][turn]") {
    npc::VehicleSpace space;
    npc::Quarry q;
    hole_site(q, space);
    const glm::vec3 hole(100.0f, 0.0f, 500.0f);
    space.put(npc::vs_box(npc::vs_key(npc::VSys::Hazard, 1u), hole, 0.0f, 9.0f, 9.0f, 0.0f, npc::kVsParked));        // (the whole road)
    // (walls along both sides, 10.5 m from the middle: nothing gets by over the verge)
    uint32_t wk = 100u;
    for (float z = 440.0f; z <= 540.0f; z += 6.0f) for (float side : { -10.5f, 10.5f })
        space.put(npc::vs_box(npc::vs_key(npc::VSys::Hazard, wk++), glm::vec3(100.0f + side, 0.0f, z), 0.0f, 3.0f, 0.5f, 0.0f, npc::kVsParked));
    const Seen r = run(q, hole, 900.0f, true);
    INFO(q.describe());
    INFO("nearest the hole's middle " << r.nearest << " m, turned away " << q.turned_away());
    REQUIRE(r.nearest > 9.0f + 0.9f);
    REQUIRE_FALSE(r.beyond);
    REQUIRE(q.turned_away() >= 1);
    REQUIRE(r.home_again);                   // back in the yard after its turn
    REQUIRE(q.loads_out() == 0);
}

TEST_CASE("a lorry at a hole on a one-lane road backs out to the two-lane road, turns there and drives back", "[quarry][hole][turn][plan]") {
    npc::VehicleSpace space;
    npc::Quarry q;
    {
        npc::QuarrySite s;
        s.in = { glm::vec3(101.9f, 0.0f, 40.0f), glm::vec3(60.0f, 0.0f, 40.0f), glm::vec3(20.0f, 0.0f, 40.0f) };
        s.out = { glm::vec3(20.0f, 0.0f, 40.0f), glm::vec3(20.0f, 0.0f, 20.0f) };
        s.exit = { glm::vec3(20.0f, 0.0f, 20.0f), glm::vec3(60.0f, 0.0f, 20.0f), glm::vec3(98.1f, 0.0f, 30.0f) };
        s.yard = glm::vec4(0.0f, 0.0f, 60.0f, 60.0f);
        s.drops = { glm::vec3(100.0f, 0.0f, 1000.0f) };
        // (one lane from z = 380 on, to beyond the hole)
        s.narrow.emplace_back();
        for (float z = 380.0f; z <= 700.0f; z += 4.0f) s.narrow.back().push_back(glm::vec3(100.0f, 0.0f, z));
        REQUIRE(q.set_site(s));
        std::vector<npc::RoadGraph::LineIn> lines(1);
        for (float z = -100.0f; z <= 1200.0f; z += 25.0f) lines[0].pts.push_back(glm::vec3(100.0f, 0.0f, z));
        lines[0].lane = 1.9f; lines[0].half_w = 5.5f;
        q.set_roads(lines);
        q.set_space(&space);
        q.populate(7, 1);
    }
    const glm::vec3 hole(100.0f, 0.0f, 500.0f);
    space.put(npc::vs_box(npc::vs_key(npc::VSys::Hazard, 1u), hole, 0.0f, 9.0f, 9.0f, 0.0f, npc::kVsParked));
    // (it must really BACK: never facing north while still on the one-lane stretch)
    std::vector<npc::Quarry::Unit> u;
    bool turned_on_narrow = false, home = false; float nearest = 1e9f, far_back = 1e9f;
    for (float t = 0.0f; t < 1200.0f && !home; t += 0.1f) {
        q.update(0.1f);
        q.units(u);
        if (u.empty()) break;
        const glm::vec3 p = u[0].pos;
        if (std::abs(p.y) > 1000.0f) continue;
        nearest = std::min(nearest, std::max(std::abs(p.x - hole.x), std::abs(p.z - hole.z)));
        if (q.turned_away() > 0) {
            far_back = std::min(far_back, p.z);
            if (p.z > 392.0f && std::cos(u[0].yaw) > 0.3f) turned_on_narrow = true;      // (forward (sin, -cos): cos > 0 faces -z, north)
            if (p.x < 60.0f) home = true;
        }
    }
    INFO(q.describe());
    INFO("nearest the hole's middle " << nearest << " m, turned away " << q.turned_away());
    REQUIRE(nearest > 9.0f + 0.9f);
    REQUIRE(q.turned_away() >= 1);
    REQUIRE_FALSE(turned_on_narrow);
    REQUIRE(home);
}

TEST_CASE("a lorry whose road the others found closed stops in good time and turns - it does not drive up to the place", "[quarry][hole][closed]") {
    npc::VehicleSpace space;
    npc::Quarry q;
    hole_site(q, space);
    const glm::vec3 hole(100.0f, 0.0f, 500.0f);
    space.put(npc::vs_box(npc::vs_key(npc::VSys::Hazard, 1u), hole, 0.0f, 9.0f, 9.0f, 0.0f, npc::kVsParked));
    space.close_lane(glm::vec2(hole.x, hole.z), glm::vec2(0.0f, 1.0f), 1);      // (the lane that runs to the drop: closed, said the commuters)
    const Seen r = run(q, hole, 900.0f, true);
    INFO(q.describe());
    INFO("nearest the hole's middle " << r.nearest << " m, turned away " << q.turned_away());
    REQUIRE(r.nearest > 40.0f);              // nowhere near it
    REQUIRE(q.turned_away() >= 1);
    REQUIRE(r.home_again);
    // open again: the next one drives through to where the hole was (the hole is gone too)
    space.open_lane(glm::vec2(hole.x, hole.z), glm::vec2(0.0f, 1.0f), 1);
    space.drop(npc::vs_key(npc::VSys::Hazard, 1u));
    const Seen r2 = run(q, hole, 900.0f, false);
    INFO("after it was opened: nearest " << r2.nearest << " m");
    REQUIRE(r2.beyond);
}
