// A place package's frame in the chart the engine is in (engine/place_frame.h; 2026-12-10, places in any chart): a
// package 50 - 200 km from home, carried into a near chart round it, puts every point of its model where that point
// is on the planet - to a few centimetres over a place 600 m across - and in home's chart it is the plain translation
// it always was. And the index finds such a package from that chart.
#include "engine/place_frame.h"
#include "engine/place_index.h"
#include "engine/globe.h"

#include <catch2/catch_test_macros.hpp>
#include "test_tmp.h"

#include <cmath>
#include <vector>

using namespace vibe;

TEST_CASE("a package's frame in home's chart is its base", "[placeframe]") {
    const glm::dvec3 base(1616.0, 41.825, 545.0);
    const glm::dmat4 X = place_frame::to_chart(globe::Chart{}, base);
    const glm::dvec3 p = glm::dvec3(X * glm::dvec4(12.5, 3.0, -7.25, 1.0));
    CHECK(std::abs(p.x - 1628.5) < 1e-9);
    CHECK(std::abs(p.y - 44.825) < 1e-9);
    CHECK(std::abs(p.z - 537.75) < 1e-9);
}

TEST_CASE("a package far out lands where it is on the planet, in the chart round it", "[placeframe]") {
    const globe::Chart home{};
    double worst = 0.0;
    for (const double km : { 20.0, 50.0, 120.0, 200.0 })
        for (const double ang : { 0.3, 1.9, 3.6, 5.1 }) {
            const glm::dvec3 base(km * 1000.0 * std::cos(ang), 300.0, km * 1000.0 * std::sin(ang));
            // the chart the engine would be in with the player 400 m from the package
            const globe::Chart c = globe::near_chart(home, base.x + 400.0, base.z - 150.0);
            REQUIRE_FALSE(c.home);
            const glm::dmat4 X = place_frame::to_chart(c, base);
            for (const double dx : { -300.0, 0.0, 300.0 })
                for (const double dz : { -300.0, 0.0, 300.0 }) {
                    const glm::dvec3 q = glm::dvec3(X * glm::dvec4(dx, 5.0, dz, 1.0));
                    CHECK(std::abs(q.y - 305.0) < 1e-6);
                    // small numbers in the chart: near the player, never the large home coordinates
                    CHECK(std::abs(q.x) < 20000.0);
                    CHECK(std::abs(q.z) < 20000.0);
                    // where it lands on the planet, against where the model's point is (home coordinates)
                    const glm::dvec3 Gq = globe::to_planet(c, q.x, q.z), Gt = globe::to_planet(home, base.x + dx, base.z + dz);
                    worst = std::max(worst, glm::length(Gq - Gt) * globe::kR);
                }
        }
    INFO("worst " << worst << " m");
    CHECK(worst < 0.10);
}

TEST_CASE("the index finds a package 150 km out from the near chart round it", "[placeframe][placeindex]") {
    place_index::Index ix;
    const glm::vec2 at(150000.0f * std::cos(0.7f), 150000.0f * std::sin(0.7f));
    ix.add({ "far", glm::vec4(at.x - 30.0f, at.y - 30.0f, at.x + 30.0f, at.y + 30.0f), 2500.0f, 0 });
    ix.add({ "home", glm::vec4(-30.0f, -30.0f, 30.0f, 30.0f), 2500.0f, 1 });
    const globe::Chart c = globe::near_chart(globe::Chart{}, double(at.x) + 500.0, double(at.y));
    const glm::dvec2 eye = globe::to_chart(c, globe::to_planet(globe::Chart{}, double(at.x) + 500.0, double(at.y)));
    std::vector<uint32_t> hits;
    ix.within(c, eye.x, eye.y, hits);
    REQUIRE(hits.size() == 1);
    CHECK(ix.at(hits[0]).id == "far");
    hits.clear();
    const glm::dvec2 eye2 = globe::to_chart(c, globe::to_planet(globe::Chart{}, double(at.x) + 4000.0, double(at.y)));
    ix.within(c, eye2.x, eye2.y, hits);
    CHECK(hits.empty());
}

// An arrival in two halves (engine/world_places.h home_prepare / home_commit): parsed on a worker, put in place on the
// frame thread; one prepared on a level that changed meanwhile is refused (and prepared again by the caller).
#include "engine/world_places.h"
TEST_CASE("an arrival is parsed apart and swapped in; a stale one is refused", "[placeframe][arrive]") {
    places::home();
    const size_t n0 = places::home().all().size();
    places::Prepared a, b;
    REQUIRE(places::home_prepare("place planet_test_a\n  shape rect 150000 150000 150060 150060\n  at 150030 900 150030\n", a));
    REQUIRE(places::home_prepare("place planet_test_b\n  shape rect 160000 150000 160060 150060\n  at 160030 900 150030\n", b));
    CHECK(places::home().find("planet_test_a") == nullptr);          // (nothing swapped yet)
    REQUIRE(places::home_commit(a));
    CHECK(places::home().find("planet_test_a") != nullptr);
    CHECK(places::home().all().size() == n0 + 1);
    CHECK_FALSE(places::home_commit(b));                               // (prepared on the level before a came)
    REQUIRE(places::home_prepare("place planet_test_b\n  shape rect 160000 150000 160060 150060\n  at 160030 900 150030\n", b));
    REQUIRE(places::home_commit(b));
    CHECK(places::home().find("planet_test_a") != nullptr);
    CHECK(places::home().find("planet_test_b") != nullptr);
}

// On-demand download (engine/place_fetch.h): a sealed package fetched from a remote folder (file://, as a server would
// serve it) into the cache - every file its manifest names, checked against its checksum - and the folder then
// complete; a remote that does not have it refuses it whole.
#include "engine/place_fetch.h"
#include "engine/place_package.h"
#include "engine/resource.h"
#include <filesystem>
TEST_CASE("a sealed package is fetched from a remote folder, checked, whole", "[fetch]") {
    namespace fs = std::filesystem;
    place_fetch::set_base(std::string("file:///") + VIBE_SOURCE_DIR "/tests/data/place_pkg");
    const std::string root = res::where("cache:places") + "/" + vibe::test::own_name("__fetch_test_pavilion");      // (this process's own: test_tmp.h)
    std::error_code ec;
    fs::remove_all(fs::u8path(root), ec);
    REQUIRE(place_fetch::remote_package(root));
    REQUIRE_FALSE(place_fetch::complete(root));
    std::string err; uint64_t bytes = 0;
    REQUIRE(place_fetch::ensure_package("pavilion", root, &err, &bytes));
    INFO(err);
    CHECK(place_fetch::complete(root));
    CHECK(bytes > 1000);
    place_package::Package p;
    std::string perr;
    REQUIRE(place_package::load(root, p, &perr));      // (sealed: every file there and matching)
    CHECK(p.id == "demo_pavilion");
    // (review 2026-12-10) a cached copy older than the version the remote's index names is fetched again
    CHECK_FALSE(place_fetch::drop_if_stale(root, p.version));          // the same version: kept
    CHECK(place_fetch::complete(root));
    CHECK(place_fetch::drop_if_stale(root, p.version + 1));            // the remote has a newer one
    CHECK_FALSE(place_fetch::complete(root));
    REQUIRE(place_fetch::ensure_package("pavilion", root, &err, &bytes));
    CHECK(place_fetch::complete(root));
    CHECK_FALSE(place_fetch::ensure_package("no_such_place", res::where("cache:places") + "/" + vibe::test::own_name("__fetch_test_none"), &err));
    fs::remove_all(fs::u8path(root), ec);
    fs::remove_all(fs::u8path(res::where("cache:places") + "/" + vibe::test::own_name("__fetch_test_none")), ec);
    place_fetch::set_base("");
}

// GROUND SHAPES IN ANY CHART (2026-12-10; world_places.h GpuGround's own origin, place_frame.h ground_frame): a place
// 50 - 200 km from home has its terrace in the near chart round it. The shader's walk over the cells - asked with a
// CHART point taken to the windows' own small coordinates - gives the ground the registry gives at that point's exact
// home coordinates; and the numbers the shader works with there are small.
TEST_CASE("a far place's ground shape is in the cells of the chart round it", "[placeframe][cells]") {
    const globe::Chart home{};
    for (const double km : { 50.0, 120.0, 200.0 })
        for (const double ang : { 0.4, 2.3, 4.4 }) {
            const double bx = std::round(km * 1000.0 * std::cos(ang)), bz = std::round(km * 1000.0 * std::sin(ang));
            places::Registry R;
            char text[600];
            std::snprintf(text, sizeof(text),
                          "place far\n shape rect %.0f %.0f %.0f %.0f\n at %.0f 300 %.0f\n ground flat 300 blend 24\n"
                          "place far_ramp\n shape rect %.0f %.0f %.0f %.0f\n ground slope 300 at %.0f %.0f to 320 at %.0f %.0f blend 10\n"
                          "place far_pit\n shape disc %.0f %.0f 30\n ground sink 6 feather -8 -1\n woods 4 40\n",
                          bx - 60.0, bz - 40.0, bx + 60.0, bz + 40.0, bx, bz,
                          bx + 200.0, bz - 20.0, bx + 300.0, bz + 20.0, bx + 200.0, bz, bx + 300.0, bz,
                          bx - 400.0, bz + 300.0);
            std::string err;
            REQUIRE(R.parse(text, &err));
            INFO(err);
            REQUIRE(R.stamps().size() >= 3);
            // the chart the engine is in with the camera 250 m from the place, and the windows made as the engine makes them
            const globe::Chart c = globe::near_chart(home, bx + 250.0, bz - 120.0);
            REQUIRE_FALSE(c.home);
            const glm::dvec2 eye = globe::to_chart(c, globe::to_planet(home, bx + 250.0, bz - 120.0));
            const place_frame::GroundFrame F = place_frame::ground_frame(c, eye);
            places::GpuGround g;
            R.fill_gpu_grid(g, glm::vec2(F.home(eye)), ~size_t(0), F.o);
            g.set_frame(F.row0, F.row1);
            CHECK(g.shapes == 4);      // (the terrace, the ramp, the pit, the pit's clearing in the woods)
            // small numbers: every record's box is within the coarse window's reach of the origin
            for (size_t i = 0; i < g.v.size(); ++i) { CHECK(std::abs(g.v[i].x) < 70000.0f); CHECK(std::abs(g.v[i].y) < 70000.0f); }
            double worst = 0.0, worst_w = 0.0, worst_map = 0.0;
            int changed = 0;
            for (double dx = -520.0; dx <= 420.0; dx += 7.3)
                for (double dz = -160.0; dz <= 420.0; dz += 6.1) {
                    const glm::dvec2 p = globe::to_chart(c, globe::to_planet(home, bx + dx, bz + dz));      // a chart point
                    const glm::dvec2 hp = globe::home_az(globe::to_planet(c, p.x, p.y));                      // ... its exact home coordinates
                    const glm::vec2 lp = g.local(glm::vec2(p));                                             // ... and what the shader works with
                    worst_map = std::max(worst_map, glm::length(glm::dvec2(lp) + glm::dvec2(g.o_m()) - hp));
                    const float land = 310.0f + 0.01f * float(dx);
                    const float want = R.ground(land, float(hp.x), float(hp.y));
                    const float got = R.ground_gpu_l(g, land, lp);
                    worst = std::max(worst, double(std::abs(want - got)));
                    worst_w = std::max(worst_w, double(std::abs(R.woods(float(hp.x), float(hp.y)) - R.woods_gpu_l(g, lp))));
                    if (std::abs(want - land) > 0.01f) ++changed;
                }
            INFO(km << " km: the map " << worst_map << " m, the ground " << worst << " m, the woods " << worst_w);
            CHECK(changed > 500);                 // (the terrace, the ramp and the pit are there)
            CHECK(worst_map < 0.03);              // the linear frame against the exact map, 600 m round the camera (+ a float of home coordinates)
            CHECK(worst < 0.03);                  // ... and the ground with it (a blend of 20 m over 24 m: a slope under 1)
            CHECK(worst_w < 0.01);
            // at home the block is what it always was: origin 0, the identity
            places::GpuGround gh;
            R.fill_gpu_grid(gh, glm::vec2(float(bx), float(bz)));
            CHECK(gh.o_m() == glm::vec2(0.0f));
            CHECK(gh.local(glm::vec2(123.5f, -77.25f)) == glm::vec2(123.5f, -77.25f));
            CHECK(R.ground_gpu(gh, 310.0f, float(bx), float(bz)) == 300.0f);
        }
}

// THE REST OF A FAR PACKAGE'S SIDECAR (2026-12-10; package_stream.cpp pkg_lists_sync): its roofs, pads, grass cuts and
// lawns are rectangles in home coordinates near its base; the engine's lists are asked in the chart's coordinates. A
// rectangle carried by the package's frame holds every point of the rectangle where that point is on the planet, and is
// larger than it by centimetres only - 50 to 200 km out.
TEST_CASE("a far package's roofs, pads and grass cuts are carried into the chart round it", "[placeframe]") {
    const globe::Chart home{};
    double worst_grow = 0.0, worst_miss = 0.0;
    for (const double km : { 50.0, 120.0, 200.0 })
        for (const double ang : { 0.3, 2.6, 4.9 }) {
            const glm::dvec3 based(km * 1000.0 * std::cos(ang), 300.0, km * 1000.0 * std::sin(ang));
            const glm::vec3 base(based);
            const globe::Chart c = globe::near_chart(home, based.x - 300.0, based.z + 200.0);
            const glm::mat4 X(place_frame::to_chart(c, glm::dvec3(base)));
            // a pad 28 x 12 m beside the building, 40 m from the base
            const glm::vec4 r(base.x + 26.0f, base.z - 6.0f, base.x + 54.0f, base.z + 6.0f);
            const glm::vec4 rc = place_frame::rect_to_chart(X, base, r);
            CHECK(std::abs(rc.x) < 20000.0f);      // small numbers: the chart's
            CHECK(std::abs(rc.y) < 20000.0f);
            worst_grow = std::max(worst_grow, double((rc.z - rc.x) + (rc.w - rc.y)) - 40.0);
            // every point of the pad, where it is on the planet, lies in the carried box (to 3 cm: the frame is linear)
            for (double u = 0.0; u <= 1.0; u += 0.25)
                for (double v = 0.0; v <= 1.0; v += 0.25) {
                    const glm::dvec2 hp(double(r.x) + u * double(r.z - r.x), double(r.y) + v * double(r.w - r.y));
                    const glm::dvec2 p = globe::to_chart(c, globe::to_planet(home, hp.x, hp.y));
                    const double out = std::max(std::max(double(rc.x) - p.x, p.x - double(rc.z)), std::max(double(rc.y) - p.y, p.y - double(rc.w)));
                    worst_miss = std::max(worst_miss, out);
                }
            // at home it is the rectangle itself
            const glm::mat4 Xh(place_frame::to_chart(home, glm::dvec3(base)));
            const glm::vec4 rh = place_frame::rect_to_chart(Xh, base, r);
            CHECK(glm::length(rh - r) < 0.05f);      // (a float 200 km out holds 1.6 cm: the engine keeps the numbers as they are at home)
        }
    INFO("the box grows by " << worst_grow << " m at most; a point lies outside it by " << worst_miss << " m at most");
    CHECK(worst_grow < 1.0);      // (turned by under a degree: 40 m of edges x sin)
    CHECK(worst_grow >= -0.05);
    CHECK(worst_miss < 0.05);
}
