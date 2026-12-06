// Grass by altitude (engine/grass_colour.h, the twin of shaders/scene_ubo.glsl grass_alt_*): lush low down, a
// little yellower toward the local snow line, fresh by the stream and the water whatever the height.
#include "engine/grass_colour.h"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>

namespace gc = vibe::grass_colour;

TEST_CASE("grass colour: lush in the valley, drier toward the snow line, gradually", "[grasscolour]") {
    const float line = gc::snow_line_start(0.25f, 0.0f);            // a level shelf, the typical noise: 75 m
    REQUIRE(line == 75.0f);
    // Nothing in the low country (the lakes at 21 m, the launch site, the coast).
    for (float y = 15.0f; y <= 38.0f; y += 1.0f) REQUIRE(gc::alt_dry(y, line, 0.5f, 1000.0f, 100.0f) == 0.0f);
    // All of it just under the snow's start, and never a step on the way up.
    REQUIRE(gc::alt_dry(line - 4.0f, line, 0.5f, 1000.0f, 100.0f) == 1.0f);
    REQUIRE(gc::alt_dry(line + 10.0f, line, 0.5f, 1000.0f, 100.0f) == 1.0f);
    for (float y = 20.0f; y < 90.0f; y += 0.5f) {
        const float a = gc::alt_dry(y, line, 0.5f, 1000.0f, 100.0f), b = gc::alt_dry(y + 0.5f, line, 0.5f, 1000.0f, 100.0f);
        REQUIRE(b >= a);
        REQUIRE(b - a < 0.03f);                  // (over 32 m of height: no band a metre high)
    }
    // Half way up the band it is about half.
    REQUIRE(gc::alt_dry(line - 20.0f, line, 0.5f, 1000.0f, 100.0f) > 0.35f);
    REQUIRE(gc::alt_dry(line - 20.0f, line, 0.5f, 1000.0f, 100.0f) < 0.65f);
}

TEST_CASE("grass colour: by the LOCAL snow line - a north face dries lower than a south face", "[grasscolour]") {
    // The same height, three aspects (the ground's snow rule: +z faces the midday sun).
    const float north = gc::snow_line_start(0.25f, -0.4f), level = gc::snow_line_start(0.25f, 0.0f), south = gc::snow_line_start(0.25f, 0.4f);
    REQUIRE(north == level - 12.0f);
    REQUIRE(south == level + 12.0f);
    REQUIRE(gc::snow_line_start(0.25f, 1.0f) == level + 16.0f);     // (the shift is held at 16 m)
    const float y = 55.0f;
    const float dn = gc::alt_dry(y, north, 0.5f, 1000.0f, 100.0f), dl = gc::alt_dry(y, level, 0.5f, 1000.0f, 100.0f), ds = gc::alt_dry(y, south, 0.5f, 1000.0f, 100.0f);
    REQUIRE(dn > dl + 0.2f);
    REQUIRE(dl > ds + 0.2f);
    // The slow noise moves the line where the snow's own noise does (a lower line where nz is high).
    REQUIRE(gc::snow_line_start(1.0f, 0.0f) == 60.0f);
    REQUIRE(gc::snow_line_start(0.0f, 0.0f) == 80.0f);
}

TEST_CASE("grass colour: no contour line - the slow noise shifts the band by up to 7 m", "[grasscolour]") {
    const float line = 75.0f;
    for (float y = 40.0f; y <= 70.0f; y += 5.0f) {
        const float lo = gc::alt_dry(y, line, 0.0f, 1000.0f, 100.0f), mid = gc::alt_dry(y, line, 0.5f, 1000.0f, 100.0f), hi = gc::alt_dry(y, line, 1.0f, 1000.0f, 100.0f);
        REQUIRE(lo <= mid);
        REQUIRE(mid <= hi);
        REQUIRE(gc::alt_dry(y - 7.0f, line, 1.0f, 1000.0f, 100.0f) == mid);       // the noise's whole swing is 7 m of height either way
    }
    REQUIRE(gc::alt_dry(55.0f, line, 1.0f, 1000.0f, 100.0f) - gc::alt_dry(55.0f, line, 0.0f, 1000.0f, 100.0f) > 0.25f);
}

TEST_CASE("grass colour: fresh by the stream and by the water at any height", "[grasscolour]") {
    const float line = 75.0f, y = 70.0f;                             // right under the snow: as dry as it gets
    REQUIRE(gc::alt_dry(y, line, 0.5f, 1000.0f, 100.0f) > 0.95f);
    for (float sd = 0.0f; sd <= gc::kStreamNear; sd += 1.0f) REQUIRE(gc::alt_dry(y, line, 0.5f, sd, 100.0f) == 0.0f);      // the bank
    REQUIRE(gc::alt_dry(y, line, 0.5f, 26.0f, 100.0f) > 0.3f);       // half way out
    REQUIRE(gc::alt_dry(y, line, 0.5f, 26.0f, 100.0f) < 0.7f);
    REQUIRE(gc::alt_dry(y, line, 0.5f, gc::kStreamFar, 100.0f) > 0.95f);
    for (float sd = 0.0f; sd < 60.0f; sd += 1.0f) REQUIRE(gc::alt_dry(y, line, 0.5f, sd + 1.0f, 100.0f) >= gc::alt_dry(y, line, 0.5f, sd, 100.0f));
    // a tarn's shore high up: the first metre and a half over the water
    REQUIRE(gc::alt_dry(y, line, 0.5f, 1000.0f, 1.0f) == 0.0f);
    REQUIRE(gc::alt_dry(y, line, 0.5f, 1000.0f, 8.0f) > 0.95f);
}

TEST_CASE("grass colour: the tint is a bit - yellower, about as bright, still grass", "[grasscolour]") {
    const gc::Rgb greens[] = { { 0.10f, 0.22f, 0.05f }, { 0.16f, 0.27f, 0.05f }, { 0.07f, 0.16f, 0.04f }, { 0.20f, 0.30f, 0.07f } };
    for (const gc::Rgb g : greens) {
        // none at dryness 0
        const gc::Rgb z = gc::alt_tint(g, 0.0f);
        REQUIRE(z.r == g.r); REQUIRE(z.g == g.g); REQUIRE(z.b == g.b);
        const gc::Rgb d = gc::alt_tint(g, 1.0f);
        // yellower: red comes up against green; the hue stays on the green side of yellow (an olive straw, not orange)
        REQUIRE(d.r / d.g > g.r / g.g * 1.25f);
        REQUIRE(d.r < d.g);
        REQUIRE(d.b < d.g * 0.5f);
        // about as bright (a dry sward is a little lighter)
        REQUIRE(gc::luminance(d) > gc::luminance(g) * 0.98f);
        REQUIRE(gc::luminance(d) < gc::luminance(g) * 1.10f);
        // "a bit": no channel moves by as much as half the colour's brightness
        const float gl = gc::luminance(g);
        REQUIRE(std::fabs(d.r - g.r) < gl * 0.45f);
        REQUIRE(std::fabs(d.g - g.g) < gl * 0.45f);
        REQUIRE(std::fabs(d.b - g.b) < gl * 0.45f);
        // gradual and monotonic in the dryness
        float prev = g.r / g.g;
        for (float k = 0.05f; k <= 1.0f; k += 0.05f) {
            const gc::Rgb c = gc::alt_tint(g, k);
            REQUIRE(c.r / c.g >= prev);
            prev = c.r / c.g;
        }
    }
}
