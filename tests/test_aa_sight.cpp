// The air defence's line of sight (engine/aa_sight.h): a sight line over a height field, which target a
// look picks with and without sight, and how often a gun looks.
#include "engine/aa_sight.h"

#include <catch2/catch_test_macros.hpp>
#include <glm/glm.hpp>

#include <cmath>
#include <set>
#include <vector>

using namespace vibe::aasight;

namespace {
// Flat ground at 0 with a ridge 100 m high across x = 500 (a triangle 100 m wide at its foot).
float ridge(float x, float) { return std::max(0.0f, 100.0f - std::abs(x - 500.0f) * 2.0f); }
}  // namespace

TEST_CASE("a sight line over a ridge is blocked, one above it or beside it is clear", "[aa_sight]") {
    const glm::vec3 gun(0.0f, 3.0f, 0.0f);
    REQUIRE_FALSE(heightfield_clear(gun, glm::vec3(1000.0f, 60.0f, 0.0f), ridge));      // (low, behind the ridge)
    REQUIRE(heightfield_clear(gun, glm::vec3(1000.0f, 400.0f, 0.0f), ridge));           // (high above it)
    REQUIRE(heightfield_clear(gun, glm::vec3(400.0f, 60.0f, 0.0f), ridge));             // (this side of it)
    REQUIRE(heightfield_clear(gun, glm::vec3(0.0f, 60.0f, 1000.0f), ridge));            // (along it, not over it)
}

TEST_CASE("the gun's own ground near it does not block, and the march is cheap", "[aa_sight]") {
    auto hump = [](float x, float) { return x < 4.0f ? 5.0f : 0.0f; };                 // (a bank within the skipped 6 m)
    REQUIRE(heightfield_clear(glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(800.0f, 200.0f, 0.0f), hump));
    int n = 0;
    REQUIRE(heightfield_clear(glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(1100.0f, 300.0f, 0.0f), [](float, float) { return 0.0f; },
                              6.0f, 6.0f, 60.0f, &n));
    REQUIRE(n < 40);                                                                    // (1.1 km in under 40 samples over open ground)
}

TEST_CASE("a narrow peak cannot hide between two samples near the ground", "[aa_sight]") {
    auto spike = [](float x, float) { return std::max(0.0f, 40.0f - std::abs(x - 300.0f) * 4.0f); };   // 20 m wide at its foot
    REQUIRE_FALSE(heightfield_clear(glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(600.0f, 20.0f, 0.0f), spike));
}

TEST_CASE("a look picks the nearest aircraft in sight, skipping one behind cover", "[aa_sight]") {
    const std::vector<Candidate> c = { { 7, 900.0f }, { 3, 400.0f }, { 5, 600.0f } };
    auto sees = [](uint32_t id) { return id != 3; };                                    // (the nearest is behind the hill)
    const Look lk = look(kNone, c, sees);
    REQUIRE(lk.id == 5);
    REQUIRE(lk.clear);
    const Look all = look(kNone, c, [](uint32_t) { return true; });
    REQUIRE(all.id == 3);
    REQUIRE(all.tests == 1);
    const Look none = look(kNone, c, [](uint32_t) { return false; });
    REQUIRE(none.id == kNone);
    REQUIRE_FALSE(none.clear);
}

TEST_CASE("a look keeps the target it holds while in sight, and follows it unfired behind cover", "[aa_sight]") {
    const std::vector<Candidate> c = { { 7, 900.0f }, { 3, 400.0f } };
    const Look keep = look(7, c, [](uint32_t) { return true; });                          // (7 is farther but held: no flip)
    REQUIRE(keep.id == 7);
    REQUIRE(keep.clear);
    const Look hid = look(7, c, [](uint32_t) { return false; });                          // (nothing in sight: follow 7, hold fire)
    REQUIRE(hid.id == 7);
    REQUIRE_FALSE(hid.clear);
    const Look sw = look(7, c, [](uint32_t id) { return id == 3; });                      // (7 hidden, 3 in sight: engage 3)
    REQUIRE(sw.id == 3);
    REQUIRE(sw.clear);
}

TEST_CASE("a look tests at most kMaxTests sight lines", "[aa_sight]") {
    std::vector<Candidate> c;
    for (uint32_t i = 0; i < 10; ++i) c.push_back({ i, 100.0f + float(i) });
    int calls = 0;
    const Look lk = look(kNone, c, [&](uint32_t) { ++calls; return false; });
    REQUIRE(calls == kMaxTests);
    REQUIRE(lk.tests == kMaxTests);
}

TEST_CASE("hidden: fire stops, the target is given up after kMemory, and taken again when seen", "[aa_sight]") {
    Sight s;
    Look seen{ 4, true, 1 }, hidden{ 4, false, 1 };
    REQUIRE(step(s, 0.1f, &seen));
    REQUIRE(s.clear);
    REQUIRE(step(s, 0.1f, &hidden));                                                    // (seen -> hidden: a change, for the log)
    REQUIRE_FALSE(s.clear);
    REQUIRE(s.id == 4);
    for (float t = 0.0f; t < kMemory - 0.5f; t += 0.1f) step(s, 0.1f, nullptr);
    REQUIRE(s.id == 4);                                                                 // (still followed)
    for (int k = 0; k < 10; ++k) step(s, 0.1f, nullptr);
    REQUIRE(s.id == kNone);                                                             // (given up)
    REQUIRE(step(s, 0.1f, &seen));                                                      // (in sight again: engaged at once)
    REQUIRE(s.clear);
    REQUIRE(s.id == 4);
}

TEST_CASE("a gun looks about 3 times a second, never twice in a frame, the guns spread over the period", "[aa_sight]") {
    Sight s;
    int looks = 0;
    for (int f = 0; f < 600; ++f) if (due(s, float(f) / 60.0f, 0)) ++looks;           // 10 s at 60 fps
    REQUIRE(looks >= 32);
    REQUIRE(looks <= 35);
    Sight slow;
    int slow_looks = 0;
    for (int f = 0; f < 50; ++f) if (due(slow, float(f) * 1.0f, 0)) ++slow_looks;     // (1 s frames: one look each, no catching up)
    REQUIRE(slow_looks == 50);
    // 12 guns: in no frame at 60 fps do more than 3 of them look.
    std::vector<Sight> g(12);
    int worst = 0;
    for (int f = 0; f < 600; ++f) {
        int n = 0;
        for (size_t i = 0; i < g.size(); ++i) if (due(g[i], float(f) / 60.0f, i)) ++n;
        worst = std::max(worst, n);
    }
    REQUIRE(worst <= 3);
}
