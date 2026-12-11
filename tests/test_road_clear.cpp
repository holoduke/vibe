// ROCKS KEEP OFF EVERY ROAD (engine/road_clear.h; 2026-12-11, the owner: "near fuelstation in direction of airport there
// are rocks on the road"). The rule every rock placer asks, held to its numbers and to every line of the shipped road
// network: anything within a road's carriageway and verge, by that road's own width, is on the road.
#include <catch2/catch_test_macros.hpp>

#include "engine/road_clear.h"
#include "engine/highway.h"
#include "engine/highway_roadnet.h"
#include "engine/resource.h"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace vibe;

TEST_CASE("road_clear: the rule in numbers - the verge by the road's own width, the margin and the footprint in metres", "[rocks][roads]") {
    // a highway (width class 1): its verge ends 8 m out, the margin 1 m beyond
    CHECK(road_clear::reaches(0.0f, 1.0f, 0.0f));
    CHECK(road_clear::reaches(8.9f, 1.0f, 0.0f));
    CHECK_FALSE(road_clear::reaches(9.1f, 1.0f, 0.0f));
    // a rock's footprint counts: 12 m out, 3.5 m across its middle - it reaches the margin
    CHECK(road_clear::reaches(12.0f, 1.0f, 3.5f));
    CHECK_FALSE(road_clear::reaches(12.0f, 1.0f, 2.5f));
    // the castle lane (0.364): 2.9 m of verge + 1 m; distances in its own measure (metres / 0.364)
    const float k = 0.364f;
    CHECK(road_clear::reaches(3.8f / k, k, 0.0f));
    CHECK_FALSE(road_clear::reaches(4.0f / k, k, 0.0f));
    // the height window: under the road (a root) or 5 m over it (a bridge's deck over the river's rocks) is clear
    CHECK(road_clear::in_height(10.0f, 12.0f, 11.0f));
    CHECK(road_clear::in_height(8.0f, 10.0f, 10.2f));
    CHECK_FALSE(road_clear::in_height(2.0f, 9.0f, 10.0f));
    CHECK_FALSE(road_clear::in_height(16.0f, 20.0f, 10.0f));
}

TEST_CASE("road_clear: every line of the road network is kept clear - its centre line and its verge, any width", "[rocks][roads]") {
    constexpr float kWl = highway::roadnet::kWaterLevel;
    highway::roadnet::reset();
    {
        std::ifstream f(res::where(highway::roadnet::kFile), std::ios::binary);
        const std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        std::string why;
        if (!highway::roadnet::load(file, kWl, &why)) highway::roadnet::search(kWl);      // (the shipped bake not today's: the search)
    }
    REQUIRE(highway::ready());
    const std::vector<std::string> ids = highway::road_ids();      // (the roads and the race track's lines)
    REQUIRE(ids.size() > 10);
    int samples = 0, lines = 0;
    for (size_t li = 0; li < ids.size(); ++li) {
        const std::vector<glm::vec3>& P = highway::line_points(int(li));
        if (P.size() < 3) continue;
        ++lines;
        const float verge = highway::kVerge * highway::line_width(int(li));      // (metres)
        for (size_t i = 1; i + 1 < P.size(); i += 5) {
            glm::vec2 t(P[i + 1].x - P[i - 1].x, P[i + 1].z - P[i - 1].z);
            if (glm::length(t) < 1e-3f) continue;
            t = glm::normalize(t);
            const glm::vec2 n(-t.y, t.x);
            for (float o : { 0.0f, 0.5f * verge, -0.5f * verge, 0.98f * verge, -0.98f * verge }) {
                const glm::vec2 q = glm::vec2(P[i].x, P[i].z) + n * o;
                INFO(ids[li] << " point " << i << " at (" << q.x << ", " << q.y << "), " << o << " m from its centre line (verge " << verge << " m)");
                CHECK(road_clear::on_road(q.x, q.y, 0.0f));
                ++samples;
            }
            // a rock standing on the road's surface there, one at its height under a bridge's deck excepted
            CHECK(road_clear::on_road(P[i].x, P[i].z, 0.5f, P[i].y - 0.3f, P[i].y + 1.5f));
        }
    }
    CHECK(lines > 10);
    CHECK(samples > 5000);
    // far from every road (and off the airfield): clear
    int far = 0;
    for (float z = -3000.0f; z <= 3000.0f && far < 20; z += 97.0f)
        for (float x = -3000.0f; x <= 3000.0f && far < 20; x += 89.0f)
            if (highway::distance(x, z) > 1e8f && !airfield::in_box(x, z)) {
                float dk;
                if (highway::deck(x, z, dk) || highway::ramp_at(x, z, 20.0f, dk)) continue;
                CHECK_FALSE(road_clear::on_road(x, z, 2.0f));
                ++far;
            }
    CHECK(far >= 20);
    highway::roadnet::reset();
}
