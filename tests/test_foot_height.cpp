// npc/foot_height.h: where somebody's feet are - on what lies under them, not on a height written in a
// site's file (2026-12-04, "people floating a bit above the ground. like 10 or 20 cm").
#include "npc/foot_height.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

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

TEST_CASE("feet: a body lies on the land as drawn, a paved place keeps its own height", "[npc][feet]") {
    using namespace vibe::npc;
    // (open land at 10 m with a relief of 8 cm on the +x side of a point; a pad 0.3 m over it from x = 5)
    const auto stand = [](float x, float) { return x >= 5.0f ? 10.3f : 10.0f; };
    const auto close = [](float x, float, float g) { return x >= 5.0f ? kNoSolid : g + (x > 0.0f ? 0.08f : 0.0f); };
    CHECK(lying_height(-1.0f, 0.0f, stand, close, false) == Catch::Approx(10.0f));
    CHECK(lying_height(1.0f, 0.0f, stand, close, false) == Catch::Approx(10.08f));
    CHECK(lying_height(1.0f, 0.0f, stand, close, true) == Catch::Approx(10.08f));
    // (the mean under the footprint at the relief's edge: the middle counts twice)
    CHECK(lying_height(0.05f, 0.0f, stand, close, true) == Catch::Approx(10.0f + 0.08f * 5.0f / 6.0f));
    // (on the pad: its height, and no mean with the land beside it)
    CHECK(lying_height(5.05f, 0.0f, stand, close, true) == Catch::Approx(10.3f));
    // (a drawn height far from the land people stand on is held to kCloseMax)
    const auto wild = [](float, float, float g) { return g + 2.0f; };
    CHECK(lying_height(0.0f, 0.0f, stand, wild, false) == Catch::Approx(10.0f + kCloseMax));
}

TEST_CASE("feet: a lying body is lifted onto the land as drawn, never pulled down out of the air", "[npc][feet]") {
    using namespace vibe::npc;
    // its deepest part 18 cm under the drawn land (the close relief over the ground it fell on): up by that
    CHECK(lying_lift(0.18f, 0.0f) == Catch::Approx(0.18f));
    // the drawn land lies 6 cm under the ground the physics has (more octaves away from home): down, when it lies
    CHECK(lying_lift(-0.06f, 0.01f) == Catch::Approx(-0.06f));
    // ... not while it falls
    CHECK(lying_lift(-0.06f, 0.40f) == 0.0f);
    CHECK(lying_lift(-1.50f, 1.50f) == 0.0f);
    // no part near the ground: nothing
    CHECK(lying_lift(kNoSolid, 3.0f) == 0.0f);
    // a wrong number moves nobody further than the close land can be from the land
    CHECK(lying_lift(2.0f, 0.0f) == Catch::Approx(kCloseMax));
    CHECK(lying_lift(-2.0f, 0.0f) == Catch::Approx(-kCloseMax));
    // why the body's height field is not the close land: rills 0.2 m deep and 0.65 m across are lost whole
    // between two points half a metre apart; the land people stand on (bumps of 1.3 m and more) loses a part
    CHECK(field_miss(0.20f, 0.5f, 0.5f) == Catch::Approx(0.20f));
    CHECK(field_miss(0.20f, 4.0f, 0.5f) == Catch::Approx(0.025f));
}

// "NPCs sometimes walk inside the ground ... like 30 cm, then suddenly it's correct" (2026-12-10). A walker on a navmesh
// path as npc_people.cpp nav_walk moves him: toward the next corner, his height drawn toward the corner's by the share of
// the way he went (walk_toward), the corner's held to half a metre from his own (nav_walk). `rule`: path_height after
// every step. Returns the most his feet (as drawn: foot_height) are off the real floor on the way.
namespace {
template <class Ground, class Solid>
float walk_path(const std::vector<std::array<float, 2>>& corners, Ground&& ground, Solid&& solid, bool rule, float* mean = nullptr) {
    using namespace vibe::npc;
    const auto real = [&](float x) { return std::max(ground(x), solid(x)); };
    float x = corners[0][0], y = real(x), worst = 0.0f, sum = 0.0f; int n = 0;
    for (size_t i = 1; i < corners.size(); ++i)
        for (;;) {
            const float dist = std::abs(corners[i][0] - x);
            if (dist <= 0.5f) break;
            const float st = std::min(1.3f * 0.05f, dist), cy = y + std::clamp(corners[i][1] - y, -0.5f, 0.5f);
            x += corners[i][0] > x ? st : -st;
            y += (cy - y) * std::min(1.0f, st / dist);
            const float s = solid(x) > y + kFootProbeUp || solid(x) < y - kFootReach ? kNoSolid : solid(x);      // (the ray down from a step over him)
            if (rule) y = path_height(y, ground(x), s);
            const float off = std::abs(foot_height(y, ground(x), s) - real(x));
            worst = std::max(worst, off); sum += off; ++n;
        }
    if (mean) *mean = n ? sum / float(n) : 0.0f;
    return worst;
}
}  // namespace

TEST_CASE("feet: a walker on a navmesh path keeps his feet on the real floor - a slope, a hump, steps, a deck", "[npc][feet]") {
    using namespace vibe::npc;
    const auto none = [](float) { return kNoSolid; };
    // A beach 1 in 20 with a dune's foot on it; the path's two corners 60 m apart, on the navmesh's idea of the sand
    // (a voxel off). Up the beach and down it.
    const auto sand = [](float x) { return 12.0f + 0.05f * x + 0.6f * std::exp(-(x - 30.0f) * (x - 30.0f) / 40.0f); };
    const std::vector<std::array<float, 2>> up = { { 0.0f, sand(0.0f) + 0.15f }, { 60.0f, sand(60.0f) - 0.15f } }, down = { up[1], up[0] };
    CHECK(walk_path(up, sand, none, true) < 0.03f);
    CHECK(walk_path(down, sand, none, true) < 0.03f);
    // ... as it was: metres from corner to corner in a straight line, the corner never more than half a metre off -
    // under the sand on the way up (and left there), over it on the way down
    CHECK(walk_path(up, sand, none, false) > 0.5f);
    CHECK(walk_path(down, sand, none, false) > 0.3f);
    // A stair of solid treads (0.17 m each 0.3 m) from the sand to a deck 2.04 m up, then the deck: one flat polygon's
    // corners at its ends.
    const auto flat = [](float) { return 10.0f; };
    const auto stair = [](float x) { return x < 5.0f ? kNoSolid : 10.0f + 0.17f * std::min(std::floor((x - 5.0f) / 0.3f) + 1.0f, 12.0f); };
    const std::vector<std::array<float, 2>> climb = { { 0.0f, 10.0f }, { 5.0f, 10.15f }, { 8.6f, 12.0f }, { 20.0f, 12.0f } };
    CHECK(walk_path(climb, flat, stair, true) < 0.03f);
    CHECK(walk_path({ climb[3], climb[2], climb[1], climb[0] }, flat, stair, true) < 0.03f);
    // A boardwalk 0.3 m over the sand, the path on the navmesh.s idea of them, a voxel under: on the boards, not on the sand
    const auto boards = [](float x) { return x > 4.0f && x < 16.0f ? 10.3f : kNoSolid; };
    CHECK(walk_path({ { 0.0f, 10.0f }, { 4.5f, 10.15f }, { 20.0f, 10.0f } }, flat, boards, true) < 0.03f);
    // A row of sunbeds (0.43 m over the sand) whose ends he brushes: not stepped on, by the path's rule or the drawn feet's
    const auto beds = [](float x) { return std::fmod(x, 2.0f) < 0.7f ? 10.43f : kNoSolid; };
    CHECK(path_height(10.0f, 10.0f, 10.43f) == Catch::Approx(10.0f));
    CHECK(foot_height(10.0f, 10.0f, 10.43f) == Catch::Approx(10.0f));
    { float y = 10.0f, worst = 0.0f; for (float x = 0.0f; x < 20.0f; x += 0.065f) { y = path_height(y, 10.0f, beds(x)); worst = std::max(worst, std::abs(foot_height(y, 10.0f, beds(x)) - 10.0f)); } CHECK(worst < 0.03f); }
    // A site graph's walker whose file says 3 to 25 cm over the sand that is there: on the sand - and so on its close
    // relief (he sank to the ankles in the drawn sand until his height came within 3 cm of the ground)
    CHECK(foot_height(21.837f, 21.609f, kNoSolid) == Catch::Approx(21.609f));
    CHECK(foot_height_close(21.356f, 21.321f, kNoSolid, 21.472f) == Catch::Approx(21.472f));
    CHECK(foot_height(36.45f, 36.00f, kNoSolid) == Catch::Approx(36.45f));     // (the terrace without a solid stands)
    // The rule itself: which level the path means, and nothing in reach leaves the path's height
    CHECK(path_height(10.4f, 10.0f, kNoSolid) == Catch::Approx(10.0f));       // (DOWN onto the ground too - foot_height would not)
    CHECK(path_height(10.0f, 10.3f, 10.2f) == Catch::Approx(10.3f));
    CHECK(path_height(13.0f, 10.0f, 13.2f) == Catch::Approx(13.2f));          // (a storey up: its floor, not the ground under it)
    CHECK(path_height(13.0f, 10.0f, kNoSolid) == Catch::Approx(13.0f));
}
