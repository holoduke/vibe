#include "engine/world_places.h"
#include "engine/airfield.h"
#include "engine/quarry.h"
#include "engine/terrain.h"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <sstream>

using namespace vibe;
using namespace vibe::places;

TEST_CASE("places: a level file is read, its mistakes named with their line", "[places]") {
    Registry R;
    std::string err;
    REQUIRE(R.parse("# a level\nplace a\n  shape disc 10 20 5   # round\n  clear rocks 3\nplace b\n  shape rect 0 0 10 10\n  clear rocks 1\n  clear props 2\n", &err));
    REQUIRE(R.all().size() == 2);
    REQUIRE(R.find("a") != nullptr);
    REQUIRE(R.find("a")->shape == Shape::Disc);
    REQUIRE(R.find("b")->claims.size() == 2);
    REQUIRE(R.layer("rocks") >= 0);
    REQUIRE(R.layer("props") >= 0);
    REQUIRE(R.layer("trees") == -1);
    REQUIRE(!R.blocked(R.layer("trees"), 5.0f, 5.0f));            // a layer nobody claims blocks nothing

    Registry B;
    REQUIRE(!B.parse("place a\n  shape disc 1 2\n", &err));
    REQUIRE(err.find("line 2") != std::string::npos);
    REQUIRE(!B.parse("shape disc 1 2 3\n", &err));                // before any place
    REQUIRE(!B.parse("place a\n  shape disc 1 2 3\nplace a\n  shape disc 1 2 3\n", &err));     // the name twice
    REQUIRE(!B.parse("place a\n  clear rocks 3\n", &err));        // no shape
    REQUIRE(!B.parse("place a\n  shape disc 1 2 3\n  clear rocks 3 4\n", &err));               // something left over
    REQUIRE(!B.parse("place a\n  shape disc 1 2 3\n  paint red\n", &err));
    REQUIRE(!B.loaded());                                         // nothing of a broken file is taken
    REQUIRE(B.all().empty());
}

TEST_CASE("places: disc, rect and code outlines with a margin and a reach", "[places]") {
    Registry R;
    R.code_shape("strip", [](float x, float, float reach) { return std::abs(x - 500.0f) < 10.0f + reach; });
    REQUIRE(R.parse("place d\n shape disc 100 100 20\n clear rocks 5\nplace r\n shape rect 200 0 220 40\n clear rocks 2\nplace s\n shape code strip\n clear rocks 1\nplace u\n shape code unknown\n clear rocks 1\n"));
    const int L = R.layer("rocks");
    REQUIRE(R.blocked(L, 100.0f, 124.0f));                        // 24 m from the centre: within 20 + 5
    REQUIRE(!R.blocked(L, 100.0f, 126.0f));
    REQUIRE(R.blocked(L, 100.0f, 126.0f, 2.0f));                  // ... a thing 2 m wide reaches it
    REQUIRE(R.blocked(L, 221.0f, 20.0f));
    REQUIRE(!R.blocked(L, 223.0f, 20.0f));
    REQUIRE(R.blocking(L, 221.0f, 20.0f)->id == "r");
    REQUIRE(R.blocked(L, 510.5f, 9999.0f));                       // the code outline: anywhere along it
    REQUIRE(!R.blocked(L, 512.0f, 9999.0f));
    REQUIRE(!R.blocked(L, -3000.0f, -3000.0f));                   // (an outline named and not given blocks nothing)
    REQUIRE(R.blocked(L, 100.0f, 400.0f, 280.0f));                // a reach larger than a grid cell (300 m from the disc: 20 + 5 + 280)
    REQUIRE(!R.blocked(L, 100.0f, 400.0f, 270.0f));
}

TEST_CASE("places: the grid answers as going through every place does", "[places]") {
    std::ostringstream f;
    uint32_t s = 7u;
    auto rnd = [&]() { s = s * 1664525u + 1013904223u; return float((s >> 8) & 0xFFFFu) / 65535.0f; };
    struct P { bool disc; float a, b, c, d, m; };
    std::vector<P> ps;
    for (int i = 0; i < 400; ++i) {
        P p{ rnd() < 0.5f, rnd() * 8000.0f - 4000.0f, rnd() * 8000.0f - 4000.0f, 0.0f, 0.0f, rnd() * 30.0f };
        if (p.disc) { p.c = rnd() * 60.0f; f << "place p" << i << "\n shape disc " << p.a << " " << p.b << " " << p.c << "\n clear rocks " << p.m << "\n"; }
        else { p.c = p.a + rnd() * 120.0f; p.d = p.b + rnd() * 120.0f; f << "place p" << i << "\n shape rect " << p.a << " " << p.b << " " << p.c << " " << p.d << "\n clear rocks " << p.m << "\n"; }
        ps.push_back(p);
    }
    // (one as large as a country: kept out of the grid, still found)
    f << "place huge\n shape rect -90000 9000 90000 9500\n clear rocks 0\n";
    Registry R;
    std::string err;
    REQUIRE(R.parse(f.str(), &err));
    // (the file's numbers are the text's: read them back as the registry has them)
    const int L = R.layer("rocks");
    int hits = 0;
    for (int i = 0; i < 20000; ++i) {
        const float x = rnd() * 9000.0f - 4500.0f, z = rnd() * 9000.0f - 4500.0f, r = rnd() < 0.2f ? rnd() * 200.0f : rnd() * 10.0f;
        bool slow = false;
        for (const Place& p : R.all()) {
            const float m = p.claims[0].margin;
            if (p.shape == Shape::Disc) slow = slow || glm::distance(glm::vec2(x, z), glm::vec2(p.a.x, p.a.y)) < p.a.z + m + r;
            else slow = slow || (x > p.a.x - m - r && x < p.a.z + m + r && z > p.a.y - m - r && z < p.a.w + m + r);
        }
        REQUIRE(R.blocked(L, x, z, r) == slow);
        hits += slow ? 1 : 0;
    }
    REQUIRE(hits > 500);
    REQUIRE(hits < 19500);
    REQUIRE(R.blocked(L, 50000.0f, 9200.0f));
}

// Home's own file against the rules as they were typed into the code before it (rock_formations_gpu.cpp
// keep_out, world_props.cpp excluded): the same answer everywhere, so no rock and no tuft has moved.
TEST_CASE("places: home's file keeps the rocks and props where the code's lists kept them", "[places]") {
    std::ifstream in(VIBE_SOURCE_DIR "/assets/world/home.places");
    REQUIRE(in.good());
    std::stringstream ss;
    ss << in.rdbuf();
    Registry R;
    R.code_shape("airfield", [](float x, float z, float reach) { return airfield::clear_of(x, z, reach); });
    R.code_shape("quarry", [](float x, float z, float reach) { return quarry::clear_of(x, z, reach); });
    std::string err;
    REQUIRE(R.parse(ss.str(), &err));
    const int rocks = R.layer("rocks"), props = R.layer("props");
    REQUIRE(rocks >= 0);
    REQUIRE(props >= 0);
    auto old_rocks = [](float x, float z, float r) {
        if (x > kCastlePark[0] - 8.0f - r && x < kCastlePark[2] + 8.0f + r && z > kCastlePark[1] - 8.0f - r && z < kCastlePark[3] + 8.0f + r) return true;
        if (x > kStationRect[0] - 12.0f - r && x < kStationRect[2] + 12.0f + r && z > kStationRect[1] - 12.0f - r && z < kStationRect[3] + 12.0f + r) return true;
        if (airfield::clear_of(x, z, 20.0f + r)) return true;
        if (quarry::clear_of(x, z, r)) return true;
        if (glm::length(glm::vec2(x, z)) < 95.0f + r) return true;
        if (glm::distance(glm::vec2(x, z), glm::vec2(kLaunchSiteX, kLaunchSiteZ)) < 230.0f + r) return true;
        return false;
    };
    auto old_props = [](float x, float z) { return airfield::clear_of(x, z, 25.0f) || quarry::clear_of(x, z, 6.0f); };
    uint32_t s = 99u;
    auto rnd = [&]() { s = s * 1664525u + 1013904223u; return float((s >> 8) & 0xFFFFu) / 65535.0f; };
    int in_rocks = 0, in_props = 0;
    // everywhere, and close round each place (where the edges are)
    const glm::vec2 near_[5] = { { 0.0f, 0.0f }, { 113.0f, 335.0f }, { kStationX, kStationZ }, { kLaunchSiteX, kLaunchSiteZ }, { airfield::kOriginX, airfield::kOriginZ } };
    for (int i = 0; i < 200000; ++i) {
        float x, z;
        if (i % 2) { x = rnd() * 12000.0f - 6000.0f; z = rnd() * 12000.0f - 6000.0f; }
        else { const glm::vec2 c = near_[size_t(i / 2) % 5]; x = c.x + rnd() * 700.0f - 350.0f; z = c.y + rnd() * 700.0f - 350.0f; }
        const float r = rnd() < 0.5f ? 0.0f : rnd() * 12.0f;
        const bool a = old_rocks(x, z, r), b = R.blocked(rocks, x, z, r);
        REQUIRE(a == b);
        REQUIRE(old_props(x, z) == R.blocked(props, x, z, 0.0f));
        in_rocks += a ? 1 : 0; in_props += old_props(x, z) ? 1 : 0;
    }
    REQUIRE(in_rocks > 1000);
    REQUIRE(in_props > 100);

    // the streamed woods (veg_stream.cpp in_home, as it was typed)
    const int trees = R.layer("trees");
    REQUIRE(trees >= 0);
    int in_trees = 0, differ = 0;
    for (int i = 0; i < 200000; ++i) {
        const float x = rnd() * 6000.0f - 2000.0f, z = rnd() * 6000.0f - 3000.0f;
        const float dx = x - kLaunchSiteX, dz = z - kLaunchSiteZ;
        const bool a = (std::abs(x) < 1000.0f && std::abs(z) < 1000.0f) || dx * dx + dz * dz < 150.0f * 150.0f || airfield::clear_of(x, z, 12.0f);
        differ += a != R.blocked(trees, x, z, 0.0f) ? 1 : 0;
        in_trees += a ? 1 : 0;
    }
    REQUIRE(differ == 0);
    REQUIRE(in_trees > 10000);

    // where the models stand: the file says what the code's constants said
    auto same = [&](const char* id, glm::vec3 was) {
        const Place* p = R.find(id);
        return p && p->has_at && p->at == was && R.origin(id, glm::vec3(-1.0f)) == was;
    };
    REQUIRE(same("office", glm::vec3(kLaunchSiteX, kLaunchSiteH, kLaunchSiteZ - 86.0f)));
    REQUIRE(same("houses", glm::vec3(kLaunchSiteX, kLaunchSiteH, kLaunchSiteZ - 132.0f)));
    REQUIRE(same("service_station", glm::vec3(kStationX, kStationH, kStationZ)));
    REQUIRE(same("tower", glm::vec3(kTowerX, kTowerH, kTowerZ)));
    REQUIRE(same("hospital", glm::vec3(kHospitalX, kTowerH, kHospitalZ)));
    REQUIRE(same("airfield", glm::vec3(airfield::kOriginX, airfield::kLevel, airfield::kOriginZ)));
    REQUIRE(same("quarry", glm::vec3(quarry::kOriginX, quarry::kF, quarry::kOriginZ)));
    REQUIRE(R.origin("nowhere", glm::vec3(1.0f, 2.0f, 3.0f)) == glm::vec3(1.0f, 2.0f, 3.0f));      // (not in the file: the caller's own)
    REQUIRE(R.origin("castle", glm::vec3(7.0f)) == glm::vec3(7.0f));                                // (a place without an `at`)
}
