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
