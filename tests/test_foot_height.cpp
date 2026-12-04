// npc/foot_height.h: where somebody's feet are - on what lies under them, not on a height written in a
// site's file (2026-12-04, "people floating a bit above the ground. like 10 or 20 cm").
#include "npc/foot_height.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace vibe::npc;
using Catch::Approx;

TEST_CASE("feet: a site's point beside its floor stands on the ground that is there", "[npc][feet]") {
    // the launch site's gate as measured: the file's height 36.22, the verge's slab 36.07, the land 36.00
    CHECK(foot_height(36.22f, 36.00f, 36.07f) == Approx(36.07f));
    // nothing solid found there: not lowered (a drawn deck without a solid - the pavilion's terrace, 0.45 m up)
    CHECK(foot_height(36.45f, 36.00f, kNoSolid) == Approx(36.45f));
    // a paved place that lies over the land and has no solid of its own (the ground carries it)
    CHECK(foot_height(42.00f, 42.025f, kNoSolid) == Approx(42.025f));
    // lower than what is there: up onto it (never in it)
    CHECK(foot_height(35.90f, 36.00f, kNoSolid) == Approx(36.00f));
}

TEST_CASE("feet: the simulation's height says which level", "[npc][feet]") {
    // an upper floor, 3 m over the ground, with its slab under the feet
    CHECK(foot_height(39.00f, 36.00f, 39.04f) == Approx(39.04f));
    // an upper floor without a solid: nothing is known under the feet - the height stands
    CHECK(foot_height(39.00f, 36.00f, kNoSolid) == Approx(39.00f));
    // under a bridge whose deck the ground function reports far above: the land's solid counts
    CHECK(foot_height(20.00f, 26.00f, 20.03f) == Approx(20.03f));
    // a solid far under the feet (the ray went past a hole) is not stood on
    CHECK(foot_height(39.00f, 36.00f, 38.2f) == Approx(39.00f));
}

TEST_CASE("feet: they follow a change at a walking pace, a change of level at once", "[npc][feet]") {
    CHECK(foot_follow(kNoSolid, 36.0f, 0.016f) == Approx(36.0f));                 // first time
    const float y = foot_follow(36.00f, 36.14f, 0.016f);                          // a kerb
    CHECK(y > 36.00f);
    CHECK(y <= 36.00f + kFootSpeed * 0.016f + 1e-5f);
    float f = 36.0f;
    for (int i = 0; i < 10; ++i) f = foot_follow(f, 36.14f, 0.016f);
    CHECK(f == Approx(36.14f));                                                   // there within a stride
    CHECK(foot_follow(36.0f, 39.0f, 0.016f) == Approx(39.0f));                    // another level
    CHECK(foot_follow(36.0f, 36.0f, 0.016f) == Approx(36.0f));
}

TEST_CASE("feet: on open land, near the eye, the land as it is drawn from close by", "[npc][feet]") {
    // on the land (the solid under the feet is the land's own collider, a centimetre off): onto the drawn relief
    CHECK(foot_height_close(36.00f, 36.00f, 36.01f, 36.12f) == Approx(36.12f));
    // down too (away from home the drawn land has more octaves than the nine people walk on)
    CHECK(foot_height_close(36.00f, 36.00f, kNoSolid, 35.93f) == Approx(35.93f));
    // not on the land: a slab 7 cm over it is what is seen - the relief under it is nobody's floor
    CHECK(foot_height_close(36.07f, 36.00f, 36.07f, 36.12f) == Approx(36.07f));
    // an upper floor, a deck without a solid: the simulation's level stands
    CHECK(foot_height_close(39.00f, 36.00f, kNoSolid, 36.12f) == Approx(39.00f));
    CHECK(foot_height_close(36.45f, 36.00f, kNoSolid, 36.12f) == Approx(36.45f));
    // nothing drawn over the land there (a paved place, or too far to see it)
    CHECK(foot_height_close(36.00f, 36.00f, 36.01f, kNoSolid) == Approx(36.01f));
    // a wrong number never throws somebody about
    CHECK(foot_height_close(36.00f, 36.00f, kNoSolid, 39.0f) == Approx(36.00f + kCloseMax));
}

TEST_CASE("feet: the close relief's fade and the footprint", "[npc][feet]") {
    CHECK(relief_fade(0.0f) == Approx(1.0f));
    CHECK(relief_fade(kReliefFull) == Approx(1.0f));
    CHECK(relief_fade(0.5f * (kReliefFull + kReliefNone)) == Approx(0.5f));
    CHECK(relief_fade(kReliefNone) == Approx(0.0f));
    CHECK(relief_fade(200.0f) == Approx(0.0f));
    // a stone under the middle lifts a body by a third of its height, not by all of it
    CHECK(footprint_mean(0.06f, 0.0f, 0.0f, 0.0f, 0.0f) == Approx(0.02f));
    CHECK(footprint_mean(0.1f, 0.1f, 0.1f, 0.1f, 0.1f) == Approx(0.1f));
    // a walker over clods 12 cm high does not bob: the feet follow at kFootSpeed
    CHECK(foot_follow(36.00f, 36.12f, 1.0f / 60.0f) == Approx(36.00f + kFootSpeed / 60.0f));
}
