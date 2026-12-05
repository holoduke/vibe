// The meadow's dry areas (engine/meadow_dry.h, the twin of scene_ubo.glsl meadow_dry_area / meadow_dry_tint).
#include "engine/meadow_dry.h"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>

namespace md = vibe::meadow_dry;

TEST_CASE("meadow dry areas: some of the land, in whole areas", "[meadow_dry]") {
    // Sampled every 20 m over 6.4 km x 6.4 km (one tile).
    int dry = 0, some = 0, n = 0;
    for (float z = -3200.0f; z < 3200.0f; z += 20.0f)
        for (float x = -3200.0f; x < 3200.0f; x += 20.0f) {
            const float a = md::area(x, z);
            REQUIRE(a >= 0.0f); REQUIRE(a <= 1.0f);
            if (a > 0.5f) ++dry;
            if (a > 0.02f) ++some;
            ++n;
        }
    const float share = float(dry) / float(n), touched = float(some) / float(n);
    INFO("dry share " << share << ", touched " << touched);
    REQUIRE(share > 0.05f);       // there are dry areas ...
    REQUIRE(touched < 0.45f);     // ... and most of the land is the usual green
}

TEST_CASE("meadow dry areas: smooth - an area, not a speckle per plant", "[meadow_dry]") {
    // Steepest change over 1 m anywhere on a 2 km line: an edge spreads over tens of metres.
    float worst = 0.0f;
    for (float x = 0.0f; x < 2000.0f; x += 1.0f) {
        worst = std::max(worst, std::abs(md::area(x + 1.0f, 137.0f) - md::area(x, 137.0f)));
        worst = std::max(worst, std::abs(md::area(511.0f, x + 1.0f) - md::area(511.0f, x)));
    }
    REQUIRE(worst < 0.05f);
    // Two blades 30 cm apart see the same dryness.
    for (float x = 0.0f; x < 500.0f; x += 7.3f) REQUIRE(std::abs(md::area(x, 40.0f) - md::area(x + 0.3f, 40.0f)) < 0.01f);
}

TEST_CASE("meadow dry areas: the tint is slight, yellower, about the same brightness", "[meadow_dry]") {
    const md::Rgb green{ 0.10f, 0.20f, 0.05f };
    const md::Rgb d = md::tint(green, 1.0f);
    const auto lum = [](md::Rgb c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; };
    REQUIRE(d.r > green.r);                      // warmer
    REQUIRE(d.b < green.b + 1e-6f);              // less blue
    REQUIRE(d.r / d.g > green.r / green.g);      // yellower
    REQUIRE(std::abs(lum(d) / lum(green) - 1.0f) < 0.1f);    // no lighter or darker by more than a tenth
    REQUIRE(std::abs(d.g - green.g) < 0.02f);    // "just a tiny bit"
    const md::Rgb none = md::tint(green, 0.0f);
    REQUIRE(none.r == green.r); REQUIRE(none.g == green.g); REQUIRE(none.b == green.b);
}
