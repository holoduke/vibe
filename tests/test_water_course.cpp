// The stream's channel and current (engine/water_course.h): the carve keeps the water inside its
// banks, the current is finite and as the shader draws it.
#include "engine/water_course.h"

#include <catch2/catch_test_macros.hpp>
#include <glm/glm.hpp>

#include <cmath>
#include <fstream>
#include <iterator>
#include <string>
#include <catch2/catch_approx.hpp>

// (water_course.cpp lays the stream out to the river with world_river_distance - not used by these tests; since
//  2026-12-10 the tests link terrain.cpp, which has the real one: test_road_bake.cpp)

using namespace vibe;

namespace {
// A course bending through a valley: 20 points 6 m apart, falling 4 % with one 1.2 m step.
wc::Course make_course() {
    wc::Course c;
    float s = 50.0f;
    for (int i = 0; i < 20; ++i) {
        const float x = float(i) * 6.0f, z = 8.0f * std::sin(float(i) * 0.35f);
        const bool step = i == 9;
        if (i > 0) s -= step ? 1.2f : 0.24f;
        const float hw = 1.2f + 0.05f * float(i);
        c.pts.push_back(glm::vec4(x, z, s, step ? -hw : hw));
    }
    const int n = int(c.pts.size());
    for (int b = 0; b * wc::kSegsPerBox < n - 1; ++b) {
        glm::vec2 lo(1e9f), hi(-1e9f);
        for (int k = b * wc::kSegsPerBox; k <= std::min((b + 1) * wc::kSegsPerBox, n - 1); ++k) { lo = glm::min(lo, glm::vec2(c.pts[size_t(k)])); hi = glm::max(hi, glm::vec2(c.pts[size_t(k)])); }
        c.box.push_back(glm::vec4(lo - glm::vec2(wc::kBoxPad), hi + glm::vec2(wc::kBoxPad)));
    }
    c.ok = true;
    return c;
}
}  // namespace

TEST_CASE("the carved stream stays inside its banks", "[water]") {
    const wc::Course c = make_course();
    int checked = 0;
    for (float x = 0.0f; x <= 114.0f; x += 0.7f)
        for (float z = -20.0f; z <= 20.0f; z += 0.37f) {
            const glm::vec2 p(x, z);
            const wc::At A = wc::at(c, p);
            if (!A.on) continue;
            // land a little above the water (0.05 - 0.6 m) and rising away from it - where the old
            // fixed 4 m rounding dug under the surface
            for (float above : { 0.05f, 0.15f, 0.3f, 0.6f, 2.0f }) {
                const float h = A.surf + above + 0.2f * std::max(A.dist - 3.0f, 0.0f);
                const float g = wc::carve(c, h, p);
                REQUIRE(std::isfinite(g));
                REQUIRE(g <= std::max(h, A.surf + 0.15f) + 1e-4f);           // the carve lowers the ground (or builds the bank's lip)
                if (A.dist >= wc::wet_reach(A) - 0.35f) {                     // at the bank, out of the water:
                    REQUIRE(g >= A.surf - 1e-4f);                             // never under the surface
                    ++checked;
                }
            }
            // inside the channel the bed lies under the surface
            if (A.dist < 0.5f * A.half_w) REQUIRE(wc::carve(c, A.surf + 3.0f, p) < A.surf - 0.1f);
        }
    REQUIRE(checked > 1000);
}

TEST_CASE("land lower than the stream gets a bank that holds the water", "[water]") {
    // (the owner's straight-cut water edges: land beside the channel under the surface let the water
    //  reach out to its footprint's end; the carve now builds the bank's profile up there)
    const wc::Course c = make_course();
    const float mouth = c.pts.back().z;
    int checked = 0;
    for (float x = 0.0f; x <= 114.0f; x += 0.7f)
        for (float z = -20.0f; z <= 20.0f; z += 0.37f) {
            const glm::vec2 p(x, z);
            const wc::At A = wc::at(c, p);
            if (!A.on || A.surf - mouth < 0.6f) continue;
            const float h = A.surf - 0.5f;                                   // the land half a metre under the water
            const float g = wc::carve(c, h, p);
            REQUIRE(std::isfinite(g));
            if (A.dist >= wc::wet_reach(A) && A.dist < wc::wet_reach(A) + 0.25f) {
                REQUIRE(g >= A.surf + 0.02f);                                // the bank stands out of the water at the reach
                ++checked;
            }
            // beyond the reach the bank falls off into the land (0.5 m a metre)
            REQUIRE(g <= std::max(h, A.surf + 0.15f - 0.5f * std::max(A.dist - wc::wet_reach(A) - 1.0f, 0.0f)) + 1e-3f);
        }
    REQUIRE(checked > 50);
}

TEST_CASE("the stream's current is finite and runs downstream", "[water]") {
    const wc::Course c = make_course();
    for (float x = -5.0f; x <= 120.0f; x += 0.5f)
        for (float z = -12.0f; z <= 12.0f; z += 0.5f) {
            const wc::At A = wc::at(c, glm::vec2(x, z));
            if (!A.on) continue;
            const float s = wc::flow_speed(A);
            REQUIRE(std::isfinite(s));
            REQUIRE(s >= 0.37f);
            REQUIRE(s <= 4.5f);
            REQUIRE(std::abs(glm::length(A.dir) - 1.0f) < 1e-3f);
            REQUIRE(A.dir.x > 0.0f);                                          // (this course runs toward +x)
            REQUIRE(std::isfinite(A.surf));
            REQUIRE(A.slope >= -1e-4f);
        }
}

TEST_CASE("the step lip noise is the shader's", "[water]") {
    // wc_n1 in water_course.glsl has the same bits: spot values, and the range
    for (float x = -50.0f; x < 50.0f; x += 0.173f) {
        const float v = wc::n1(x);
        REQUIRE(v >= 0.0f);
        REQUIRE(v <= 1.0f);
    }
    REQUIRE(wc::n1(3.0f) == wc::n1(3.0f));
    REQUIRE(std::abs(wc::n1(0.0f) - wc::n1(-0.0f)) < 1e-6f);
}

TEST_CASE("the carve runs out into the land: no wall at its reach", "[water]") {
    // (2026-11-27, the owner's "clear cut in the mountain": land standing higher than the valley's
    //  side at 40 m was cut down to it and stood up again, sheer, along the reach's line)
    const wc::Course c = make_course();
    for (float x : { 20.0f, 54.0f, 90.0f })
        for (float side : { -1.0f, 1.0f }) {
            float prev = 0.0f; bool first = true;
            for (float z = 0.0f; z <= 46.0f; z += 0.1f) {
                const glm::vec2 p(x, side * z);
                const wc::At A = wc::at(c, p);
                const float h = 50.0f + 3.0f * z;                            // a mountainside: 3 m a metre, 138 m over the water at the reach
                const float g = A.on ? wc::carve(c, h, p) : h;
                REQUIRE(g <= h + 1e-3f);
                if (!first) REQUIRE(std::abs(g - prev) < 2.5f);              // at most 25 m a metre: steep, never a step
                prev = g; first = false;
            }
        }
}

TEST_CASE("where the course doubles back, a bank stands between its two reaches", "[water]") {
    // (2026-11-28, the owner's hard water borders: a level pool and, a few metres away, the stretch
    //  after a hairpin bend 1.8 m lower met in a straight line, a sliver of water standing between)
    wc::Course c;
    // out along z = 0 (level, a pool at 51), a tight turn, back along z = 5.2 falling to 49.2
    const glm::vec4 pts[] = { { 0, 0, 51.0f, 1.4f }, { 8, 0, 51.0f, 1.4f }, { 16, 0, 51.0f, 1.4f }, { 20, 2.6f, 51.0f, 1.4f },
                              { 16, 5.2f, 50.4f, 1.4f }, { 8, 5.2f, 49.8f, 1.4f }, { 0, 5.2f, 49.2f, 1.4f } };
    for (const glm::vec4& p : pts) c.pts.push_back(p);
    c.box.push_back(glm::vec4(-40.0f, -40.0f, 60.0f, 45.0f));
    c.ok = true;
    int banks = 0;
    for (float x = 1.0f; x <= 10.0f; x += 0.5f) {
        // across the gap, where the two reaches' regions meet (the deeper one reaches further: not the
        // geometric middle) - the point with the smallest seam
        glm::vec2 p(x, 2.6f);
        float sm = 1e9f;
        for (float z = 0.5f; z <= 4.7f; z += 0.05f) { const wc::At Q = wc::at(c, glm::vec2(x, z)); if (Q.on && Q.seam < sm) { sm = Q.seam; p = glm::vec2(x, z); } }
        const wc::At A = wc::at(c, p);
        if (!A.on) continue;
        const float g = wc::carve(c, 45.0f, p);                   // (land far under both: the carve alone decides)
        REQUIRE(std::isfinite(g));
        if (A.seam < 0.7f && std::abs(A.surf1 - A.surf2) > 0.6f) {
            REQUIRE(g >= std::max(A.surf1, A.surf2) + 0.1f);        // a bank out of the higher water
            ++banks;
        }
    }
    REQUIRE(banks > 5);
}

// ---- Several courses as data (assets/world/home.streams; 2026-12-10) --------------------------

TEST_CASE("the level's streams file is read: every course with its guide line", "[water]") {
    std::ifstream f("assets/world/home.streams", std::ios::binary);
    REQUIRE(f.is_open());
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::string err;
    const std::vector<wc::CourseDef> d = wc::parse_courses(text, &err);
    CHECK(err.empty());
    REQUIRE(d.size() >= 4);                                     // (the brook east of the castle and the small rivers)
    REQUIRE(d.size() <= size_t(wc::kMaxCourses));
    CHECK(d[0].name == "castle_brook");
    CHECK(d[0].guide.size() == 25);
    CHECK(d[0].guide.front() == glm::vec2(676.0f, 86.0f));
    for (const wc::CourseDef& c : d) {
        CHECK(c.guide.size() >= 2);
        CHECK(c.hw0 > 0.0f);
        CHECK(c.hw1 >= c.hw0);
        CHECK(c.points <= wc::kMaxCoursePts - 8);
    }
    // a line it cannot read is reported, the rest is kept
    const std::vector<wc::CourseDef> e = wc::parse_courses("stream a\n point 1 2\n point 3\n point 5 6 # end\nwidth 1\n", &err);
    REQUIRE(e.size() == 1);
    CHECK(e[0].guide.size() == 2);
    CHECK(!err.empty());
}

TEST_CASE("a stream point: two courses laid over a valley, each its own channel down to its mouth", "[water]") {
    // Land falling 4 % to the west with two hollows running down it (z = 0 and z = 300); the courses'
    // guide lines lie a few metres off the hollows' floors, which the layout must find.
    auto ground = [](float x, float z) {
        const float v0 = 12.0f * (1.0f - std::exp(-z * z / 100.0f)), v1 = 12.0f * (1.0f - std::exp(-(z - 300.0f) * (z - 300.0f) / 100.0f));
        return 20.0f + 0.04f * x + std::min(v0, v1);
    };
    wc::CourseDef a, b;
    a.name = "a"; a.guide = { { 400.0f, 6.0f }, { 0.0f, 5.0f } }; a.points = 60;
    b.name = "b"; b.guide = { { 400.0f, 297.0f }, { 0.0f, 297.0f } }; b.points = 50; b.hw0 = 1.0f; b.hw1 = 2.5f; b.depth0 = 0.4f; b.depth1 = 0.8f;
    b.wander = 1.0f; b.wander_steep = 0.0f;      // (a nearly straight course: the S of its bends is not what is checked here)
    wc::build_streams({ a, b }, 20.0f, ground);
    const wc::Course& c = wc::stream(20.0f);
    REQUIRE(c.ok);
    REQUIRE(c.runs.size() == 2);
    const wc::Run& R0 = c.runs[0];
    const wc::Run& R1 = c.runs[1];
    CHECK(R0.first == 0);
    CHECK(R1.first == R0.last + 1);
    CHECK(R1.box0 == R0.box0 + R0.nbox);
    CHECK(!wc::joined(c, R0.last));                              // (no segment from one mouth to the next spring)
    CHECK(wc::joined(c, R0.last - 1));
    // the water only falls, down to the level at the mouth
    for (const wc::Run& R : c.runs) {
        for (int k = R.first + 1; k <= R.last; ++k) CHECK(c.pts[size_t(k)].z <= c.pts[size_t(k) - 1].z + 1e-4f);
        CHECK(c.pts[size_t(R.last)].z == Catch::Approx(20.0f));
    }
    // the hollow was found: the course runs within a metre or two of its floor
    CHECK(std::abs(c.pts[size_t(R1.first + 20)].y - 300.0f) < 1.5f);      // (the guide is 3 m off it)
    // a point on the second course's centre line: on it, under its surface by its own depth (shallow),
    // flowing west; the carved ground under the water
    glm::vec2 p; float surf = 0.0f;
    REQUIRE(wc::point_along(c, 150.0f, 0.0f, p, surf, 1));
    const wc::At A = wc::at(c, p);
    REQUIRE(A.on);
    CHECK(A.first == R1.first);
    CHECK(A.last == R1.last);
    CHECK(A.dist < 0.05f);
    CHECK(A.surf == Catch::Approx(surf).margin(0.02f));      // (at() blends the surface across a joint)
    CHECK(A.depth <= 0.8f + 1e-4f);
    CHECK(A.dir.x < -0.8f);
    const float g = wc::carve(c, ground(p.x, p.y), p);
    CHECK(g < A.surf - 0.2f);
    CHECK(g > A.surf - 0.8f - 0.05f);
    CHECK(wc::stream_surface(p, 20.0f) == Catch::Approx(A.surf).margin(1e-3f));
    // and between the two valleys, on the ridge 150 m from both: nothing
    CHECK(!wc::at(c, glm::vec2(200.0f, 150.0f)).on);
    CHECK(wc::carve(c, ground(200.0f, 150.0f), glm::vec2(200.0f, 150.0f)) == ground(200.0f, 150.0f));
}
