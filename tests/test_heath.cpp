// The heath by the dirt tracks (engine/heath.h, the twin of shaders/heath_region.glsl): where the plume grass, the
// heather and the rusty tussocks grow, and the colours of their clumps.
#include "engine/heath.h"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>

namespace hh = vibe::heath;

TEST_CASE("heath: only by the two dirt tracks, in drifts - not a carpet", "[heath]") {
    // Nothing away from the two boxes (the launch site, the castle, the airfield, the coast highway).
    for (float z = -1000.0f; z < 3000.0f; z += 37.0f)
        for (float x = -1000.0f; x < 2000.0f; x += 37.0f)
            if (hh::box_distance(x, z) > 0.0f) REQUIRE(hh::open(x, z) == 0.0f);
    REQUIRE(hh::open(1600.0f, 830.0f) == 0.0f);      // the flower field by the launch pad
    // Along the hill track: heath within 12 m of its line at every point of it somewhere near, none 150 m off it
    // on the side away from the showpiece.
    REQUIRE(hh::open(926.0f, 270.0f) > 0.3f);
    REQUIRE(hh::open(850.0f, 400.0f) == 0.0f);
    // The showpiece hillside (the loop below the valley's head): drifts take a third to four fifths of level
    // ground in its middle 100 m - and leave gaps: the cover is neither nothing nor everything.
    int n = 0, in = 0, part = 0;
    for (float z = hh::kShowZ - 50.0f; z <= hh::kShowZ + 50.0f; z += 2.0f)
        for (float x = hh::kShowX - 50.0f; x <= hh::kShowX + 50.0f; x += 2.0f) {
            const float k = hh::cover(x, z, 55.0f, 1.0f, 0.0f, 20.0f);
            REQUIRE(k >= 0.0f); REQUIRE(k <= 1.0f);
            ++n; if (k > 0.5f) ++in; if (k > 0.02f && k < 0.98f) ++part;
        }
    const float share = float(in) / float(n);
    INFO("showpiece: share " << share << ", soft edge share " << float(part) / float(n));
    REQUIRE(share > 0.33f);
    REQUIRE(share < 0.85f);
    REQUIRE(part > n / 20);        // (frayed edges: a drift thins out into the grass, no hard outline)
    // The verges away from the showpiece (the first stretch north of the river): sparser drifts.
    n = in = 0;
    for (float z = 300.0f; z <= 360.0f; z += 2.0f)
        for (float x = 900.0f; x <= 960.0f; x += 2.0f) { ++n; if (hh::cover(x, z, 35.0f, 1.0f, 0.0f, 20.0f) > 0.5f) ++in; }
    INFO("verge share " << float(in) / float(n));
    REQUIRE(float(in) / float(n) < share);
    // The race track has some too.
    n = in = 0;
    for (float z = 2250.0f; z <= 2410.0f; z += 4.0f)
        for (float x = 1090.0f; x <= 1250.0f; x += 4.0f) { ++n; if (hh::cover(x, z, 60.0f, 1.0f, 0.0f, 20.0f) > 0.5f) ++in; }
    REQUIRE(in > n / 6);
    REQUIRE(in < n * 9 / 10);
}

TEST_CASE("heath: follows the ground - not by the water, on steep ground or in the snow's country; more on slopes", "[heath]") {
    // A place in the middle of a drift on level ground.
    float bx = hh::kShowX, bz = hh::kShowZ, best = 0.0f;
    for (float z = hh::kShowZ - 40.0f; z <= hh::kShowZ + 40.0f; z += 1.0f)
        for (float x = hh::kShowX - 40.0f; x <= hh::kShowX + 40.0f; x += 1.0f) {
            const float k = hh::cover(x, z, 55.0f, 1.0f, 0.0f, 20.0f);
            if (k > best) { best = k; bx = x; bz = z; }
        }
    REQUIRE(best > 0.95f);
    REQUIRE(hh::cover(bx, bz, 21.5f, 1.0f, 0.0f, 20.0f) == 0.0f);                 // 1.5 m over the water
    REQUIRE(hh::cover(bx, bz, 90.0f, 1.0f, 0.0f, 20.0f) == 0.0f);                 // above the snow line's top
    REQUIRE(hh::cover(bx, bz, 55.0f, std::cos(0.70f), 0.0f, 20.0f) == 0.0f);      // 40 degrees
    REQUIRE(hh::cover(bx, bz, 55.0f, std::cos(0.35f), 0.2f, 20.0f) > 0.9f);       // 20 degrees: there
    // Over the whole hillside a 15 degree slope turned to the sun carries more heath than level ground, and more
    // than the same slope turned north.
    double level = 0.0, south = 0.0, north = 0.0;
    const float c15 = std::cos(0.262f), s15 = std::sin(0.262f);
    for (float z = 0.0f; z <= 400.0f; z += 4.0f)
        for (float x = 880.0f; x <= 1220.0f; x += 4.0f) {
            level += hh::cover(x, z, 55.0f, 1.0f, 0.0f, 20.0f);
            south += hh::cover(x, z, 55.0f, c15, s15, 20.0f);
            north += hh::cover(x, z, 55.0f, c15, -s15, 20.0f);
        }
    INFO("level " << level << " south " << south << " north " << north);
    REQUIRE(south > level * 1.1);
    REQUIRE(south > north * 1.05);
    REQUIRE(north >= level);
}

TEST_CASE("heath: clump colours run wine red - magenta - violet, with a few bleached ones", "[heath]") {
    // Plume grass and heather: red and blue both over green everywhere along the hue (purple / pink, never brown or
    // grey), red strongest at the wine end, blue at the violet end; brightness within the albedo range.
    for (int kind = 0; kind < 2; ++kind) {
        const hh::Rgb wine = hh::clump_colour(kind, 0.0f, 0.0f, 0.5f), mag = hh::clump_colour(kind, 0.5f, 0.0f, 0.5f), vio = hh::clump_colour(kind, 1.0f, 0.0f, 0.5f);
        for (float h = 0.0f; h <= 1.0f; h += 0.05f)
            for (float v = 0.0f; v <= 1.0f; v += 0.25f) {
                const hh::Rgb c = hh::clump_colour(kind, h, 0.0f, v);
                REQUIRE(c.r > c.g * 1.5f);
                REQUIRE(c.b > c.g * 1.3f);
                REQUIRE(std::max({ c.r, c.g, c.b }) < 0.45f);      // (an albedo under the sun: the turf's green is 0.1 - 0.2)
                REQUIRE(std::max({ c.r, c.g, c.b }) > 0.10f);
            }
        REQUIRE(wine.r > wine.b * 1.8f);          // wine: red
        REQUIRE(vio.b > vio.r);                   // violet: blue over red
        REQUIRE(mag.r > mag.b);                   // magenta between them
        REQUIRE(mag.b / mag.r > wine.b / wine.r);
        // no jump along the hue
        for (float h = 0.0f; h < 1.0f; h += 0.01f) {
            const hh::Rgb a = hh::clump_colour(kind, h, 0.0f, 0.5f), b = hh::clump_colour(kind, h + 0.01f, 0.0f, 0.5f);
            REQUIRE(std::fabs(a.r - b.r) + std::fabs(a.g - b.g) + std::fabs(a.b - b.b) < 0.03f);
        }
    }
    // The bleached tenth: straw (plume grass), spent brown (heather) - warm, not purple.
    const hh::Rgb straw = hh::clump_colour(0, 0.5f, 0.95f, 0.5f), spent = hh::clump_colour(1, 0.5f, 0.95f, 0.5f);
    REQUIRE(straw.g > straw.b * 1.4f);
    REQUIRE(spent.g > spent.b);
    // The tussocks: rust to straw - red over green over blue.
    for (float h = 0.0f; h <= 1.0f; h += 0.1f) {
        const hh::Rgb c = hh::clump_colour(2, h, 0.0f, 0.5f);
        REQUIRE(c.r > c.g * 1.5f);
        REQUIRE(c.g > c.b * 2.0f);
    }
}

TEST_CASE("heath: the turf gives way to it and never vanishes", "[heath]") {
    REQUIRE(hh::turf_keep(0.0f) == 1.0f);
    REQUIRE(hh::turf_keep(1.0f) > 0.2f);
    REQUIRE(hh::turf_keep(1.0f) < 0.4f);
    for (float k = 0.0f; k < 1.0f; k += 0.05f) REQUIRE(hh::turf_keep(k + 0.05f) < hh::turf_keep(k));
}
