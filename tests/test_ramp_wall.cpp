// THE INTERCHANGE'S RETAINING WALLS (engine/ramp_wall.h): where one is wanted across a ramp, and where not.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "engine/ramp_wall.h"

#include <algorithm>
#include <vector>

using namespace vibe;

namespace {
// a profile across: level at `hi` out to `seam` m from o0, then falling over `run` m to `lo`, level after
std::vector<float> profile(float hi, float lo, float seam, float run, int n = 33) {
    std::vector<float> g;
    for (int i = 0; i < n; ++i) {
        const float o = float(i) * ramp_wall::kStep;
        const float t = run <= 0.0f ? (o < seam ? 0.0f : 1.0f) : std::clamp((o - seam) / run, 0.0f, 1.0f);
        g.push_back(hi + (lo - hi) * t);
    }
    return g;
}
}  // namespace

TEST_CASE("ramp walls: a ramp's shelf over another road's, meeting in one texel, gets a wall on that road's verge", "[rampwall]") {
    const float o0 = 2.4f;
    // the ramp 6 m over the highway, the bank over 4 m (the shader's one texel), the highway's verge 4.5 m out
    const std::vector<float> g = profile(80.0f, 74.0f, 2.0f, 4.0f);
    const ramp_wall::Wall w = ramp_wall::find(g, o0, 80.0f, o0 + 4.5f);
    REQUIRE(w.on);
    CHECK(w.face == Catch::Approx(o0 + 4.5f));
    CHECK(w.top == Catch::Approx(80.0f - 0.02f + 0.04f).margin(0.05f));      // level with the ramp (the ground inside never stands through it)
    CHECK(w.foot < 74.0f - 0.4f);                                            // into the lower shelf
    // a vertical step (the CPU's ground at the field's seam) as well
    CHECK(ramp_wall::find(profile(80.0f, 74.0f, 3.0f, 0.0f), o0, 80.0f, o0 + 4.5f).on);
}

TEST_CASE("ramp walls: none on open land, on a slip lane, on a gentle bank or a hillside", "[rampwall]") {
    const float o0 = 2.4f;
    const std::vector<float> steep = profile(80.0f, 74.0f, 2.0f, 4.0f);
    CHECK_FALSE(ramp_wall::find(steep, o0, 80.0f, -1.0f).on);                 // no other road beside it: the ramp's own fill keeps its slope
    CHECK_FALSE(ramp_wall::find(steep, o0, 80.0f, o0 + 0.2f).on);             // a slip lane on the road's shoulder: no room
    CHECK_FALSE(ramp_wall::find(profile(80.0f, 78.5f, 2.0f, 6.0f), o0, 80.0f, o0 + 9.0f).on);     // a gentle bank (14 degrees)
    CHECK_FALSE(ramp_wall::find(profile(83.0f, 74.0f, 2.0f, 4.0f), o0, 80.0f, o0 + 4.5f).on);     // the ground beside the ramp is higher: a cut
    CHECK_FALSE(ramp_wall::find(profile(80.0f, 79.4f, 1.0f, 0.0f), o0, 80.0f, o0 + 4.5f).on);     // a step lower than kMinHigh
}
