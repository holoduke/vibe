// The road field's window and what was drawn from it (engine/road_field_window.h): when a new window is taken, the
// ground it holds road in and the old window did not hold is drawn again - all of it after a jump (fast travel: the
// tower's roads were drawn as grass for the rest of the run), the strip that came in after a drive, nothing twice.
#include <catch2/catch_test_macros.hpp>

#include "engine/road_field_window.h"

#include <cmath>

namespace rfw = vibe::road_field_window;

namespace {
constexpr float kSide = 4096.0f;
bool in_box(const glm::vec4& b, float x, float z) { return x >= b.x && x <= b.z && z >= b.y && z <= b.w; }
// How many of the boxes hold (x, z).
int holds(const glm::vec4* b, int n, float x, float z) { int k = 0; for (int i = 0; i < n; ++i) k += in_box(b[i], x, z) ? 1 : 0; return k; }
// Every point of `bbox` (a 16 m grid, off the boxes' edges): in exactly one box when the old window did not hold it, in
// none when it did.
void check(bool was_valid, glm::vec2 was, glm::vec4 bbox, const glm::vec4* b, int n) {
    const float h = 0.5f * kSide - rfw::kEdge;
    for (float z = bbox.y + 3.0f; z < bbox.w; z += 16.0f)
        for (float x = bbox.x + 3.0f; x < bbox.z; x += 16.0f) {
            const bool held = was_valid && std::abs(x - was.x) < h && std::abs(z - was.y) < h;
            if (std::abs(std::abs(x - was.x) - h) < 0.5f || std::abs(std::abs(z - was.y) - h) < 0.5f) continue;      // (on the old window's edge)
            INFO("at " << x << ", " << z << (held ? " (held)" : " (not held)"));
            REQUIRE(holds(b, n, x, z) == (held ? 0 : 1));
        }
}
}  // namespace

TEST_CASE("road field: kept near its middle, made on a worker on a drive, made at once after a jump", "[roadfield]") {
    using rfw::Step;
    REQUIRE(rfw::step(true, 0.0f) == Step::Keep);
    REQUIRE(rfw::step(true, 599.0f) == Step::Keep);
    REQUIRE(rfw::step(true, 600.0f) == Step::Worker);
    REQUIRE(rfw::step(true, 640.0f) == Step::Worker);          // (a drive: 40 m/s is under a metre a frame)
    REQUIRE(rfw::step(true, 2800.0f) == Step::Now);            // (the travel menu)
    REQUIRE(rfw::step(false, 0.0f) == Step::Now);              // (no window: the first, another chart's)
    // while a worker makes the new window the old one must still hold what is drawn round the eye: the near ground's
    // pictures reach 983 m (level 7), so the jump rule begins before the old window's edge is that near
    REQUIRE(rfw::kJump + 983.0f < 0.5f * kSide - rfw::kEdge);
    REQUIRE(rfw::kJump > rfw::kRebake);
}

TEST_CASE("road field: a new window has the ground drawn again where the old one held no road", "[roadfield]") {
    glm::vec4 b[4];
    // A FAST TRAVEL, 3.9 km: the old window holds nothing of the new one - all of its road.
    {
        const glm::vec4 bbox(1024.0f - 2048.0f, 4096.0f - 2048.0f, 1024.0f + 2048.0f, 4096.0f + 2048.0f);
        const int n = rfw::redo_boxes(true, glm::vec2(0.0f, 256.0f), kSide, bbox, b);
        REQUIRE(n >= 1);
        check(true, glm::vec2(0.0f, 256.0f), bbox, b, n);
        REQUIRE(holds(b, n, 1943.8f, 4093.3f) == 1);      // (the tower's T)
    }
    // A jump of 2.8 km along one axis: the windows overlap by a third - the rest.
    {
        const glm::vec2 was(1792.0f, 1280.0f);
        const glm::vec4 bbox(1792.0f - 2048.0f, 4096.0f - 2048.0f, 1792.0f + 2048.0f, 4096.0f + 2048.0f);
        const int n = rfw::redo_boxes(true, was, kSide, bbox, b);
        REQUIRE(n >= 1);
        check(true, was, bbox, b, n);
        REQUIRE(holds(b, n, 1943.8f, 4093.3f) == 1);
    }
    // A drive: the window moved 768 m diagonally - an L of two strips, none of the ground both hold.
    {
        const glm::vec2 was(1024.0f, 1024.0f);
        const glm::vec4 bbox(1792.0f - 2048.0f, 1792.0f - 2048.0f, 1792.0f + 2048.0f, 1792.0f + 2048.0f);
        const int n = rfw::redo_boxes(true, was, kSide, bbox, b);
        REQUIRE(n == 2);
        check(true, was, bbox, b, n);
        REQUIRE(holds(b, n, 1024.0f, 1024.0f) == 0);
        float area = 0.0f;
        for (int i = 0; i < n; ++i) area += (b[i].z - b[i].x) * (b[i].w - b[i].y);
        REQUIRE(area < 0.36f * kSide * kSide);            // (two strips of 776 m, not the window)
    }
    // The road lies only in a part of the new window (hw_bbox): nothing outside it, nothing when the old window held it.
    {
        const glm::vec2 was(0.0f, 0.0f);
        const glm::vec4 road(100.0f, -300.0f, 1500.0f, 900.0f);
        REQUIRE(rfw::redo_boxes(true, was, kSide, road, b) == 0);
        const glm::vec4 road2(1500.0f, -300.0f, 2600.0f, 900.0f);      // (it runs on past the old window's east side)
        const int n = rfw::redo_boxes(true, was, kSide, road2, b);
        REQUIRE(n == 1);
        check(true, was, road2, b, n);
        REQUIRE(b[0].x > 2030.0f);
    }
    // No window before (the first, another chart's, the eye came down from 3 km up): all of it. No road in it: nothing.
    {
        const glm::vec4 bbox(-500.0f, -500.0f, 700.0f, 300.0f);
        REQUIRE(rfw::redo_boxes(false, glm::vec2(0.0f), kSide, bbox, b) == 1);
        REQUIRE(b[0] == bbox);
        REQUIRE(rfw::redo_boxes(true, glm::vec2(9000.0f), kSide, glm::vec4(0.0f), b) == 0);
    }
}
