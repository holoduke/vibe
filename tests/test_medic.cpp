// The ambulance service (src/npc/medic.h) and the road graph it plans on (src/npc/road_graph.h).
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

#include "npc/medic.h"
#include "npc/road_graph.h"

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
    for (int i = 0; i <= 200; ++i) a.pts.push_back(glm::vec3(25.0f + 10.0f * float(i), 0.0f, 0.0f));
    for (int i = 1; i <= 30; ++i) b.pts.push_back(glm::vec3(1000.0f, 0.0f, -6.0f - 10.0f * float(i)));
    return { a, b };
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
