// Which levels of the baked ground are kept while flying (engine/bake_levels.h): none made for ground nearer than the
// eye is high, and at an aircraft's speed none whose strips cost more texels a second than allowed.
#include "engine/bake_levels.h"

#include <catch2/catch_test_macros.hpp>

using namespace vibe;

namespace {
bake_levels::In at(float h, float v, float t0 = 1.6f) {
    bake_levels::In in;
    in.h = h; in.speed = v; in.t0 = t0;
    return in;
}
// texels a second the strips of level l and all coarser ones cost at this speed
double strip_rate(const bake_levels::In& in, int l) {
    double r = 0.0;
    for (int k = l; k < in.levels; ++k) r += 2.0 * in.size * double(in.speed) / (double(in.texel0) * double(1 << k));
    return r;
}
}  // namespace

TEST_CASE("bake levels: on the ground every level is kept, whatever the speed", "[bakelevels]") {
    for (float v : { 0.0f, 30.0f, 90.0f, 300.0f }) {
        CHECK(bake_levels::first_level(at(0.0f, v)) == 0);
        CHECK(bake_levels::first_level(at(1.7f, v)) == 0);
        CHECK(bake_levels::first_level(at(bake_levels::kFlyingH, v)) == 0);
    }
}

TEST_CASE("bake levels: a level that is left out is one no ground on screen reads", "[bakelevels]") {
    // level l is read for ground from t0 x 2^l (blended with l + 1): standing still in the air, the first level kept
    // must be made for a distance no greater than the eye's height
    for (float t0 : { 0.8f, 1.6f, 3.2f })
        for (float h = 31.0f; h < 6000.0f; h *= 1.07f) {
            const auto in = at(h, 0.0f, t0);
            const int l = bake_levels::first_level(in);
            CHECK(l >= 0); CHECK(l <= in.levels - 1);
            if (l < in.levels - 1) CHECK(t0 * float(1 << l) <= h * 0.5f + 1e-3f);      // (one level of margin)
            if (l > 0 && l < in.levels - 1) CHECK(t0 * float(1 << (l + 1)) > h * 0.25f);      // (and not more than that)
        }
    CHECK(bake_levels::first_level(at(2000.0f, 0.0f)) == 9);      // (2 km up: the last level alone)
}

TEST_CASE("bake levels: in the air the strips stay under the allowance", "[bakelevels]") {
    for (float v : { 20.0f, 45.0f, 90.0f, 150.0f, 200.0f, 290.0f, 400.0f }) {
        const auto in = at(40.0f, v);
        const int l = bake_levels::first_level(in);
        if (l < in.levels - 1) CHECK(strip_rate(in, l) <= double(in.rate) * 1.001);
        // ... and no level more is given up than that takes
        const int by_h = bake_levels::first_level(at(40.0f, 0.0f));
        if (l > by_h) CHECK(strip_rate(in, l - 1) > double(in.rate));
    }
    // the faster, the coarser; never finer when higher
    int last = 0;
    for (float v = 0.0f; v <= 400.0f; v += 5.0f) { const int l = bake_levels::first_level(at(60.0f, v)); CHECK(l >= last); last = l; }
    last = 0;
    for (float h = 31.0f; h <= 4000.0f; h += 7.0f) { const int l = bake_levels::first_level(at(h, 120.0f)); CHECK(l >= last); last = l; }
}

TEST_CASE("bake levels: a height at a step's edge does not fill and drop a level over and over", "[bakelevels]") {
    // find a height where the level steps, then wobble 5 % round it: one change at most
    const float t0 = 1.6f;
    float edge = 0.0f;
    for (float h = 100.0f; h < 400.0f; h += 0.5f)
        if (bake_levels::first_level(at(h + 0.5f, 0.0f, t0)) > bake_levels::first_level(at(h, 0.0f, t0))) { edge = h + 0.25f; break; }
    REQUIRE(edge > 0.0f);
    int cur = bake_levels::first_level(at(edge * 0.9f, 0.0f, t0)), changes = 0;
    for (int i = 0; i < 200; ++i) {
        const int n = bake_levels::next_first_level(cur, at(edge * ((i & 1) ? 1.05f : 0.95f), 0.0f, t0));
        if (n != cur) ++changes;
        cur = n;
    }
    CHECK(changes <= 1);
    // coming down for good, the finer levels come back; landed, all of them at once
    CHECK(bake_levels::next_first_level(8, at(100.0f, 0.0f, t0)) < 8);
    CHECK(bake_levels::next_first_level(8, at(2.0f, 0.0f, t0)) == 0);
}
