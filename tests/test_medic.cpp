// The ambulance service (src/npc/medic.h) and the road graph it plans on (src/npc/road_graph.h).
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "npc/medic.h"
#include "npc/road_graph.h"
#include "npc/vehicle_space.h"

using namespace vibe;

namespace {

// A small hospital west of a straight road that runs east 2 km from x = 25 along z = 0 (and a side
// road from it north at x = 1000, 300 m): three bays facing south, a way out to the road and in again.
npc::MedicSite site() {
    npc::MedicSite s;
    for (int k = 0; k < 3; ++k) s.bays.push_back(glm::vec4(4.0f * float(k), 0.0f, -20.0f, 3.14159265f));
    s.out = { glm::vec3(5.0f, 0.0f, -6.0f), glm::vec3(15.0f, 0.0f, 1.6f), glm::vec3(26.0f, 0.0f, 1.6f) };
    s.in = { glm::vec3(26.0f, 0.0f, -1.6f), glm::vec3(12.0f, 0.0f, -1.6f), glm::vec3(5.0f, 0.0f, -4.0f) };
    s.stop = glm::vec4(5.0f, 0.0f, -9.0f, 0.0f);
    s.apron = { glm::vec3(5.0f, 0.0f, -13.0f), glm::vec3(9.0f, 0.0f, -11.5f) };
    s.door = glm::vec3(-1.0f, 0.0f, -9.0f);
    s.plot = glm::vec4(-10.0f, -30.0f, 24.0f, 5.0f);
    return s;
}
std::vector<npc::RoadGraph::LineIn> roads() {
    npc::RoadGraph::LineIn a, b;
    a.half_w = 5.5f; a.lane = 1.9f;
    b.half_w = 3.0f; b.lane = 1.4f;
    for (int i = 0; i <= 200; ++i) a.pts.push_back(glm::vec3(25.0f + 10.0f * float(i), 0.0f, 0.0f));
    // (a side road as highway.cpp makes them: its first point 7 m from the highway's middle)
    for (int i = 0; i < 30; ++i) b.pts.push_back(glm::vec3(1000.0f, 0.0f, -7.0f - 10.0f * float(i)));
    return { a, b };
}

float L0x(float z) { return 0.002f * z * z * 0.05f; }      // (t_roads: the highway's x at z)

// The game's T (highway.cpp build_south_highway): a highway bending through it, a side road leaving it square
// from 7 m out to a car park's gate 70 m away, a second one 136 m along whose gate end lies 70 m from the
// highway too, and a one-way ramp merging onto it.
std::vector<npc::RoadGraph::LineIn> t_roads() {
    std::vector<npc::RoadGraph::LineIn> L(4);
    L[0].half_w = 5.5f; L[0].lane = 1.9f;
    for (int i = 0; i <= 100; ++i) {                    // (south from z = -200 to 600, a gentle bend east)
        const float z = -200.0f + 8.0f * float(i);
        L[0].pts.push_back(glm::vec3(0.002f * z * z * 0.05f, 0.0f, z));
    }
    auto side = [&](npc::RoadGraph::LineIn& S, float z0) {
        S.half_w = 3.0f; S.lane = 1.4f;
        const float x0 = 0.002f * z0 * z0 * 0.05f;
        for (float d = 7.0f; d <= 70.0f; d += 4.0f) S.pts.push_back(glm::vec3(x0 - d, 0.0f, z0));
    };
    side(L[1], 100.0f);
    side(L[2], 236.0f);
    L[3].half_w = 2.5f; L[3].lane = 0.0f; L[3].oneway = true;      // (a ramp coming in from the east onto the highway, heading south)
    for (int i = 0; i <= 20; ++i) {
        const float u = float(i) / 20.0f;
        const float z = 300.0f + 80.0f * u;
        L[3].pts.push_back(glm::vec3(0.002f * z * z * 0.05f + 9.0f * (1.0f - u) + 7.0f * (1.0f - u) * (1.0f - u), 0.0f, z));
    }
    return L;
}

}  // namespace

TEST_CASE("road graph: lines joined at their ends, routes along them", "[medic]") {
    npc::RoadGraph g;
    g.build(roads());
    REQUIRE(g.components() == 1);
    REQUIRE(g.joins() >= 1);
    const int a = g.nearest(glm::vec3(30.0f, 0.0f, 0.0f)), b = g.nearest(glm::vec3(1000.0f, 0.0f, -300.0f));
    std::vector<int> path; float len = 0.0f;
    REQUIRE(g.route(a, b, path, &len));
    CHECK(len > 1250.0f);
    CHECK(len < 1320.0f);
    // the lane: driving east along z = 0, the right-hand lane is at +z (south)
    const std::vector<glm::vec3> lp = g.lane_points(path);
    REQUIRE(lp.size() == path.size());
    CHECK(lp[2].z > 1.0f);
}

TEST_CASE("road graph: every edge lies on a road, side roads join only where they touch", "[medic]") {
    npc::RoadGraph g;
    g.build(t_roads());
    INFO(g.describe_joins());
    // every edge, sampled every metre, within some road's asphalt
    glm::vec3 w(0.0f);
    CHECK(g.off_road(&w, 1.0f) < 0.05f);
    // the side roads' first ends and the ramp's last end join; their gate ends (70 m from the highway) do not
    CHECK(g.joins() == 3);
    CHECK(g.components() == 1);
    // into the first side road from the north and from the south, and out of it both ways: each drive's lane
    // points stay on the asphalt (a car's middle at least 0.5 m inside its edge: where the side road's rounded end meets the
    // highway's edge, 5.5 .. 7 m from its middle, there is no more room for a lane 1.4 m off the middle)
    glm::vec3 worst_at(0.0f);
    auto inside = [&](const std::vector<glm::vec3>& lp) {
        float worst = -1e9f;
        const auto L = t_roads();
        for (const glm::vec3& p : lp) {
            float best = 1e9f;
            for (const auto& l : L)
                for (size_t i = 0; i + 1 < l.pts.size(); ++i) {
                    const glm::vec2 a(l.pts[i].x, l.pts[i].z), b(l.pts[i + 1].x, l.pts[i + 1].z), q(p.x, p.z), ab = b - a;
                    const float t = std::clamp(glm::dot(q - a, ab) / glm::dot(ab, ab), 0.0f, 1.0f);
                    best = std::min(best, glm::length(q - (a + ab * t)) - l.half_w);
                }
            if (best > worst) { worst = best; worst_at = p; }
        }
        return worst;
    };
    const glm::vec3 gate(L0x(100.0f) - 70.0f, 0.0f, 100.0f), north(L0x(-150.0f), 0.0f, -150.0f), south(L0x(500.0f), 0.0f, 500.0f);
    for (const auto& [from, to] : { std::pair{ north, gate }, std::pair{ south, gate }, std::pair{ gate, north }, std::pair{ gate, south } }) {
        std::vector<int> path; float len = 0.0f;
        REQUIRE(g.route(g.nearest(from), g.nearest(to), path, &len));
        // (no shortcut: at least the way along the roads)
        CHECK(len > glm::distance(glm::vec2(from.x, from.z), glm::vec2(L0x(100.0f), 100.0f)) + 60.0f);
        const float in_by = inside(g.lane_points(path));
        INFO("from " << from.z << " to " << to.z << ": worst lane point at " << worst_at.x << ", " << worst_at.z << " (" << in_by << ")");
        CHECK(in_by < -0.5f);
    }
    // the gate of the first side road to the gate of the second: by the highway, never across the land between
    {
        const glm::vec3 gate2(L0x(236.0f) - 70.0f, 0.0f, 236.0f);
        std::vector<int> path; float len = 0.0f;
        REQUIRE(g.route(g.nearest(gate), g.nearest(gate2), path, &len));
        CHECK(len > 136.0f + 2.0f * 60.0f);
    }
    // the one-way ramp: from it onto the highway southward, but no way from the highway up it
    {
        const glm::vec3 ramp0 = t_roads()[3].pts.front();
        std::vector<int> path;
        REQUIRE(g.route(g.nearest(ramp0), g.nearest(south), path));
        CHECK(inside(g.lane_points(path)) < 0.0f);
        CHECK_FALSE(g.route(g.nearest(north), g.nearest(ramp0), path));
        CHECK(g.take_route_log().find("no legal route") != std::string::npos);
        // (every node to every other where a way exists: none of them takes a one-way line backwards)
        for (int a = 0; a < int(g.size()); a += 7)
            for (int b = 0; b < int(g.size()); b += 11)
                if (g.route(a, b, path)) CHECK(g.backwards(path) == 0);
        CHECK(g.backwards_steps() == 0);
    }
}

TEST_CASE("road graph: a goal with no legal way - the path still keeps to the roads", "[medic]") {
    // the T layout, and a road 400 m off that touches nothing (a goal there cannot be reached)
    std::vector<npc::RoadGraph::LineIn> L = t_roads();
    npc::RoadGraph::LineIn far;
    far.half_w = 3.0f; far.lane = 1.4f;
    for (int i = 0; i <= 20; ++i) far.pts.push_back(glm::vec3(400.0f + 8.0f * float(i), 0.0f, 100.0f));
    L.push_back(far);
    npc::RoadGraph g;
    g.build(L);
    CHECK(g.components() == 2);
    const int from = g.nearest(glm::vec3(L0x(-150.0f), 0.0f, -150.0f)), to = g.nearest(glm::vec3(480.0f, 0.0f, 100.0f));
    std::vector<int> path;
    CHECK_FALSE(g.route(from, to, path));
    bool partial = false;
    REQUIRE(g.route_toward(from, to, path, partial));
    CHECK(partial);
    REQUIRE(path.size() > 1);
    // every step an edge of the roads (neighbours along a line: under two node spacings apart) and every metre of it on the asphalt
    for (size_t i = 1; i < path.size(); ++i) {
        const glm::vec3 a = g.node(path[i - 1]).p, b = g.node(path[i]).p;
        CHECK(glm::distance(a, b) < 16.1f);
        for (int k = 0; k <= 8; ++k) CHECK(g.off_road_at(glm::mix(a, b, float(k) / 8.0f)) < 0.05f);
    }
    CHECK(g.backwards(path) == 0);
    // it ends at the road point it can reach nearest the goal: on the highway abreast of it, not on the far road
    CHECK(g.node(path.back()).line == 0);
    CHECK(std::abs(g.node(path.back()).p.z - 100.0f) < 10.0f);
    CHECK(g.take_route_log().find("nearest road point it can reach") != std::string::npos);
    // an ambulance sent there: no way for any of them - the case is given up, nothing drives across the land
    npc::Medic m;
    REQUIRE(m.set_site(site()));
    std::vector<npc::RoadGraph::LineIn> R = roads();
    npc::RoadGraph::LineIn far2 = far;
    for (glm::vec3& p : far2.pts) p.z = -900.0f;
    R.push_back(far2);
    m.set_roads(R);
    m.set_ground([](float, float) { return 0.0f; });
    m.populate();
    REQUIRE(m.report(glm::vec3(480.0f, 0.0f, -903.0f), npc::Medic::CaseKind::Dead) > 0);
    m.update(0.1f);
    CHECK(m.ready() == 3);
    CHECK(m.waiting() == 0);
}

TEST_CASE("an ambulance stops on the asphalt, also at a road's dead end", "[medic]") {
    // (a body in the grass beyond the side road's far end, x = 1000 z = -297: the way ends at that end; 6 m on
    //  from there was grass)
    for (const glm::vec3 body : { glm::vec3(1003.0f, 0.0f, -310.0f), glm::vec3(600.0f, 0.0f, 25.0f) }) {
        npc::Medic m;
        REQUIRE(m.set_site(site()));
        m.set_roads(roads());
        m.set_ground([](float, float) { return 0.0f; });
        m.populate();
        REQUIRE(m.report(body, npc::Medic::CaseKind::Dead) > 0);
        m.update(0.1f);
        REQUIRE(!m.last_way().empty());
        npc::RoadGraph g;
        g.build(roads());
        INFO("body at " << body.x << ", " << body.z << ": stops at " << m.last_way().back().x << ", " << m.last_way().back().z);
        CHECK(g.off_road_at(m.last_way().back()) < -0.9f);
    }
}

TEST_CASE("an ambulance fetches a body and is ready again", "[medic]") {
    npc::Medic m;
    REQUIRE(m.set_site(site()));
    m.set_roads(roads());
    m.set_ground([](float, float) { return 0.0f; });
    m.populate();
    REQUIRE(m.ready() == 3);
    const uint32_t id = m.report(glm::vec3(800.0f, 0.0f, 14.0f), npc::Medic::CaseKind::Dead);
    REQUIRE(id > 0);
    bool fetched = false, siren = false, crew_seen = false;
    float t_fetch = 0.0f, t_ready = -1.0f;
    std::vector<npc::Medic::Unit> us;
    for (int i = 0; i < 6000; ++i) {
        m.update(0.1f);
        m.units(us);
        for (const auto& u : us) {
            siren |= u.siren;
            crew_seen |= u.crew[0].shown && u.crew[1].shown;
            REQUIRE(std::isfinite(u.pos.x + u.pos.z + u.yaw));
        }
        for (const auto& d : m.take_done()) if (d.id == id) { fetched = true; t_fetch = float(i) * 0.1f; }
        if (fetched && m.ready() == 3) { t_ready = float(i) * 0.1f; break; }
    }
    CHECK(siren);
    CHECK(crew_seen);
    REQUIRE(fetched);
    CHECK(t_fetch > 30.0f);                  // (775 m away: it drives, they walk, they load)
    CHECK(t_fetch < 200.0f);
    REQUIRE(t_ready > t_fetch);
    CHECK_FALSE(m.open_case(id));
}

TEST_CASE("an ambulance taken by a player: another takes its case, a new one comes later", "[medic]") {
    npc::Medic m;
    REQUIRE(m.set_site(site()));
    m.set_roads(roads());
    m.set_ground([](float, float) { return 0.0f; });
    m.populate();
    REQUIRE(m.can_take(0));
    REQUIRE(m.take(0));
    CHECK_FALSE(m.can_take(0));
    CHECK(m.ready() == 2);
    std::vector<npc::Medic::Unit> us;
    m.update(0.1f); m.units(us);
    REQUIRE(us.size() == 3);
    CHECK(us[0].pos.y < -5000.0f);               // (out of the world: the game hides its view)
    const uint32_t id = m.report(glm::vec3(800.0f, 0.0f, 14.0f), npc::Medic::CaseKind::Dead);
    bool fetched = false;
    for (int i = 0; i < 4000 && !fetched; ++i) {
        m.update(0.1f);
        for (const auto& d : m.take_done()) if (d.id == id) fetched = true;
        m.units(us);
        CHECK(us[0].pos.y < -5000.0f);           // (the taken one never went)
    }
    CHECK(fetched);
    for (int i = 0; i < int(npc::Medic::kTakenFor * 10.0f) + 20; ++i) m.update(0.1f);
    m.units(us);
    CHECK(us[0].pos.y > -100.0f);                // (a new one stands in its bay)
    CHECK(m.can_take(0));
}

TEST_CASE("the others follow the authority's ambulances", "[medic]") {
    npc::Medic host, client;
    REQUIRE(host.set_site(site()));
    host.set_roads(roads());
    host.populate();
    host.report(glm::vec3(300.0f, 0.0f, 5.0f), npc::Medic::CaseKind::Dead);
    for (int i = 0; i < 300; ++i) host.update(0.1f);
    std::vector<uint8_t> wire;
    host.serialize(wire);
    REQUIRE(wire.size() > 100);
    REQUIRE(wire.size() < 1024);
    REQUIRE(client.apply(wire.data(), wire.size()));
    REQUIRE(client.replica());
    std::vector<npc::Medic::Unit> a, b;
    host.units(a); client.units(b);
    REQUIRE(a.size() == b.size());
    for (size_t i = 0; i < a.size(); ++i) {
        CHECK(std::abs(a[i].pos.x - b[i].pos.x) < 0.01f);
        CHECK(a[i].phase == b[i].phase);
    }
    // (a damaged state is refused)
    wire.resize(wire.size() / 2);
    CHECK_FALSE(client.apply(wire.data(), wire.size()));
}

// THE VERGE (medic.cpp drive_step): a queue that stands cannot make way, and the cars the other way
// stand at the wreck too.
TEST_CASE("an ambulance held up by a standing queue goes round it over the verge", "[medic]") {
    using npc::VBox;
    auto run = [](bool bank_right, bool solid_right, float* worst_gap, float* max_out, float* min_out) {
        npc::Medic m;
        npc::VehicleSpace space;
        REQUIRE(m.set_site(site()));
        m.set_roads(roads());
        // (level ground - or a bank dropping away right of the road: south of its edge)
        m.set_ground([bank_right](float, float z) { return bank_right && z > 5.6f ? -4.0f : 0.0f; });
        if (solid_right) m.set_solid([](glm::vec3 p, float r) { return std::abs(p.x - 700.0f) < 2.0f + r && p.z > 5.0f; });      // (a wall across the right verge at x = 700)
        m.set_space(&space);
        m.populate();
        // The wreck's place, 800 m east; a queue of ten standing in the eastbound lane (z = +1.9) from x = 690
        // back, and another of ten in the westbound lane beside it: no room in the middle, none in the other lane.
        std::vector<VBox> jam;
        for (int k = 0; k < 10; ++k) {
            jam.push_back(npc::vs_box(npc::vs_key(npc::VSys::Traffic, uint32_t(k)), glm::vec3(690.0f - 7.0f * float(k), 0.0f, 1.9f), 1.5707963f, 2.3f, 0.95f, 0.0f));
            jam.push_back(npc::vs_box(npc::vs_key(npc::VSys::Traffic, uint32_t(100 + k)), glm::vec3(640.0f + 7.0f * float(k), 0.0f, -1.9f), -1.5707963f, 2.3f, 0.95f, 0.0f));
        }
        for (const VBox& b : jam) space.put(b);
        const uint32_t id = m.report(glm::vec3(760.0f, 0.0f, 6.0f), npc::Medic::CaseKind::Dead);
        REQUIRE(id > 0);
        bool fetched = false;
        std::vector<npc::Medic::Unit> us;
        *worst_gap = 1e9f; *max_out = -1e9f; *min_out = 1e9f;
        float t = 0.0f;
        for (int i = 0; i < 4000 && !fetched; ++i) {
            m.update(0.1f);
            t += 0.1f;
            m.units(us);
            for (const auto& u : us) {
                if (!u.siren || u.pos.x < 600.0f) continue;
                const VBox me = npc::vs_box(1u, u.pos, u.yaw, 2.70f, 1.02f);
                for (const VBox& b : jam) *worst_gap = std::min(*worst_gap, npc::vs_gap(me, b));
                *max_out = std::max(*max_out, u.pos.z);
                *min_out = std::min(*min_out, u.pos.z);
            }
            for (const auto& d : m.take_done()) if (d.id == id) fetched = true;
        }
        return fetched ? t : -1.0f;
    };
    float gap = 0.0f, zmax = 0.0f, zmin = 0.0f;
    // Level verges: round the queue on its own side, and the body is fetched.
    const float t0 = run(false, false, &gap, &zmax, &zmin);
    CHECK(t0 > 0.0f);
    CHECK(t0 < 260.0f);
    CHECK(gap > 0.0f);                       // never into anybody
    CHECK(zmax > 5.5f);                      // it was off the asphalt (the road's edge: 5.5 m), on the right
    // A bank on its own side: the far verge.
    const float t1 = run(true, false, &gap, &zmax, &zmin);
    CHECK(t1 > 0.0f);
    CHECK(gap > 0.0f);
    CHECK(zmax < 5.5f);                      // never over the bank
    CHECK(zmin < -5.5f);                     // ... but out on the other side
    // Something standing across its own verge: not through it.
    const float t2 = run(false, true, &gap, &zmax, &zmin);
    CHECK(gap > 0.0f);
    CHECK(t2 > 0.0f);
}
