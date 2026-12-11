// The heath by the dirt tracks (engine/heath.h, the twin of shaders/heath_region.glsl): where the plume grass, the
// heather and the rusty tussocks grow, and the colours of their clumps.
#include "engine/heath.h"
#include "engine/airfield.h"
#include "engine/race_track.h"
#include "engine/track_dress.h"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>

namespace hh = vibe::heath;

TEST_CASE("heath: only by the two dirt tracks, in drifts - not a carpet", "[heath]") {
    // Nothing away from the two boxes (the launch site, the castle, the coast highway).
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
    for (float k = 0.0f; k < 1.0f; k += 0.05f) REQUIRE(hh::turf_keep(k + 0.05f) <= hh::turf_keep(k));
    // (second pass) in the outer fringe the grass all stands: heath and grass mix there
    REQUIRE(hh::turf_keep(0.25f) == 1.0f);
}

TEST_CASE("heath: a drift thins out over several metres - fewer, smaller clumps, a few outliers", "[heath][fringe]") {
    // By kind: heather is the body's plant (nearly all candidates stand in full cover, about a tenth in the outer
    // fringe - the outliers), the plume grass reaches further out, the tussocks are most at half cover.
    REQUIRE(hh::want(2, 1.0f) > 0.99f);
    REQUIRE(hh::want(2, 0.24f) > 0.05f);
    REQUIRE(hh::want(2, 0.24f) < 0.12f);
    REQUIRE(hh::want(1, 0.40f) > hh::want(2, 0.40f) * 2.0f);
    REQUIRE(hh::want(3, 0.5f) > hh::want(3, 0.05f));
    REQUIRE(hh::want(3, 0.5f) > hh::want(3, 1.0f));
    for (int kind = 1; kind <= 2; ++kind)
        for (float k = 0.0f; k < 1.0f; k += 0.02f) {
            REQUIRE(hh::want(kind, k + 0.02f) >= hh::want(kind, k));
            REQUIRE(hh::want(kind, k + 0.02f) - hh::want(kind, k) < 0.08f);          // no step: a line of clumps would show
        }
    REQUIRE(hh::want(1, 0.0f) == 0.0f);
    REQUIRE(hh::want(2, 0.0f) == 0.0f);
    // Size: half at the very edge, whole in the body, never a jump.
    REQUIRE(hh::size_k(0.0f) == 0.5f);
    REQUIRE(hh::size_k(1.0f) == 1.0f);
    for (float k = 0.0f; k < 1.0f; k += 0.02f) REQUIRE(hh::size_k(k + 0.02f) >= hh::size_k(k));
    // The ground's colour follows the plants: none of the heath's where only outliers stand, all of it in the body.
    REQUIRE(hh::ground_k(0.15f) == 0.0f);
    REQUIRE(hh::ground_k(0.9f) == 1.0f);
    // Next to cleared ground (a track's bed): at the mask's edge a seventh of the cover is left, all of it 4 m in.
    REQUIRE(hh::thin(1.0f, 0.5f) < 0.2f);
    REQUIRE(hh::thin(1.0f, 1.0f) == 1.0f);
    REQUIRE(hh::thin(1.0f, 0.75f) > 0.2f);
    REQUIRE(hh::thin(1.0f, 0.75f) < 0.8f);
    // HOW WIDE the edge of a drift is on the showpiece hillside: where the cover passes one half along x, the metres
    // it would take from none to all at that slope (a smoothstep is 1.5 times its mean slope in the middle) -
    // several metres, not a line.
    double sum = 0.0; int runs = 0;
    for (float z = hh::kShowZ - 60.0f; z <= hh::kShowZ + 60.0f; z += 3.0f) {
        float prev = hh::cover(hh::kShowX - 80.0f, z, 55.0f, 1.0f, 0.0f, 20.0f);
        for (float x = hh::kShowX - 79.75f; x <= hh::kShowX + 80.0f; x += 0.25f) {
            const float k = hh::cover(x, z, 55.0f, 1.0f, 0.0f, 20.0f);
            if ((k - 0.5f) * (prev - 0.5f) < 0.0f) { sum += std::min(1.5 * 0.25 / double(std::fabs(k - prev)), 40.0); ++runs; }
            prev = k;
        }
    }
    INFO("mean edge width " << sum / runs << " m over " << runs << " edges");
    REQUIRE(runs > 20);
    REQUIRE(sum / runs > 6.0);
    REQUIRE(sum / runs < 20.0);
}

TEST_CASE("heath: none on the race track, its run-off, the paddock or among what stands along the lap", "[heath][track]") {
    vibe::race_track::Track T;
    std::string err;
    REQUIRE(vibe::race_track::load(VIBE_SOURCE_DIR "/assets/world/home.track", T, &err));
    // The points heath.h carries are the file's.
    REQUIRE(int(T.pts.size()) == hh::kRaceN);
    for (int i = 0; i < hh::kRaceN; ++i) { REQUIRE(T.pts[size_t(i)].x == hh::kRace[i][0]); REQUIRE(T.pts[size_t(i)].z == hh::kRace[i][1]); }
    // ... and the access road's (it moved on 2026-12-11 and the heath kept off its old line): the file's `access` points,
    // and no heath on the road between them inside the heath's box
    REQUIRE(int(T.access.size()) == hh::kAccessN);
    for (int i = 0; i < hh::kAccessN; ++i) { REQUIRE(T.access[size_t(i)].x == hh::kAccess[i][0]); REQUIRE(T.access[size_t(i)].z == hh::kAccess[i][1]); }
    for (int i = 0; i + 1 < hh::kAccessN; ++i)
        for (float f = 0.0f; f <= 1.0f; f += 0.05f) {
            const float ax = hh::mix(hh::kAccess[i][0], hh::kAccess[i + 1][0], f), az = hh::mix(hh::kAccess[i][1], hh::kAccess[i + 1][1], f);
            for (float o : { -10.0f, 0.0f, 10.0f }) REQUIRE(hh::race_clear(ax, az + o) == 0.0f);
        }
    auto cover = [](float x, float z) { return hh::cover(x, z, 60.0f, std::cos(0.2f), 0.2f, 20.0f); };      // (a sunny slope: the most heath there can be)
    // The lap: nothing within 16 m of the driven line (the firm dirt is 5 m either side, the shelf 7.4 m, the banks,
    // berms and run-off beyond it), anywhere along it.
    float worst = 0.0f;
    for (size_t i = 0; i + 1 < T.line.size(); ++i) {
        const glm::vec3 a = T.line[i], b = T.line[i + 1];
        glm::vec2 dir = glm::normalize(glm::vec2(b.x - a.x, b.z - a.z));
        const glm::vec2 nrm(-dir.y, dir.x);
        for (float d = -16.0f; d <= 16.0f; d += 2.0f) worst = std::max(worst, cover(a.x + nrm.x * d, a.z + nrm.y * d));
    }
    REQUIRE(worst == 0.0f);
    // Everything that stands along the lap (cones, drums, bales, hoardings, marshals' posts, ...) and the paddock's things.
    const std::vector<vibe::track_dress::Thing> D = vibe::track_dress::make(T);
    REQUIRE(D.size() > 500);
    int in_heath = 0;
    for (const auto& t : D) if (cover(t.p.x, t.p.y) > 0.0f) ++in_heath;
    REQUIRE(in_heath == 0);
    for (const auto& p : T.props) { INFO(p.kind << " at " << p.p.x << ", " << p.p.y); REQUIRE(cover(p.p.x, p.p.y) == 0.0f); }
    for (float z = T.paddock.y; z <= T.paddock.w; z += 4.0f)
        for (float x = T.paddock.x; x <= T.paddock.z; x += 4.0f) REQUIRE(cover(x, z) == 0.0f);
    for (const glm::vec3& a : T.access) REQUIRE(cover(a.x, a.z) == 0.0f);
    // ... and there is still heath at the track: in the infield and outside the lap.
    int n = 0;
    for (float z = 2150.0f; z <= 2510.0f; z += 4.0f)
        for (float x = 980.0f; x <= 1340.0f; x += 4.0f) if (cover(x, z) > 0.5f) ++n;
    INFO("cells of 16 m2 in heath at the race track: " << n);
    REQUIRE(n > 400);
}

TEST_CASE("heath: the airfield's hills - drawn regions, on to the snow line, clear of what is built", "[heath][airfield]") {
    // The rectangles heath.h carries are the airfield's terrace and the spotters' viewpoint.
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j) REQUIRE(hh::kAirTerrace[i][j] == vibe::airfield::kTerrace[i][j]);
    {
        std::ifstream f(VIBE_SOURCE_DIR "/assets/places/spotting/spotting.places");
        REQUIRE(f.good());
        std::string line; bool found = false;
        while (std::getline(f, line)) {
            float r[4];
            if (std::sscanf(line.c_str(), " shape rect %f %f %f %f", &r[0], &r[1], &r[2], &r[3]) == 4) {
                for (int j = 0; j < 4; ++j) REQUIRE(r[j] == hh::kSpot[j]);
                found = true; break;
            }
        }
        REQUIRE(found);
    }
    auto cover = [](float x, float z, float h) { return hh::cover(x, z, h, std::cos(0.2f), 0.2f, 20.0f); };      // (a sunny slope: the most there can be)
    // None on the terrace (every runway, taxiway, apron, road, car park and floor lies on it), nor within 5 m of it,
    // nor on the viewpoint - at any height.
    for (float h : { 66.0f, 80.0f, 95.0f }) {
        for (const auto& r : hh::kAirTerrace)
            for (float z = r[1] - 5.0f; z <= r[3] + 5.0f; z += 3.0f)
                for (float x = r[0] - 5.0f; x <= r[2] + 5.0f; x += 3.0f) REQUIRE(cover(x, z, h) == 0.0f);
        for (float z = hh::kSpot[1] - 4.0f; z <= hh::kSpot[3] + 4.0f; z += 1.5f)
            for (float x = hh::kSpot[0] - 4.0f; x <= hh::kSpot[2] + 4.0f; x += 1.5f) REQUIRE(cover(x, z, h) == 0.0f);
    }
    for (int i = 0; i < vibe::airfield::kPavedN; ++i) {
        const float* r = vibe::airfield::kPaved[i];
        REQUIRE(cover(0.5f * (r[0] + r[2]), 0.5f * (r[1] + r[3]), 85.0f) == 0.0f);
    }
    REQUIRE(hh::box_distance(1185.0f, -500.0f) == 0.0f);      // (the apron: the kinds are dispatched there)
    // The drawn regions: drifts on the slope behind the runway and on the saddle (not a carpet), higher than the green
    // grass grows (it ends by 70 m) -, nothing away from them, none above 122 m (the summer snow line is far over
    // them: snow_line.glsl).
    auto share = [&](float x0, float z0, float x1, float z1, float h) {
        int n = 0, in = 0;
        for (float z = z0; z <= z1; z += 4.0f)
            for (float x = x0; x <= x1; x += 4.0f) { ++n; if (cover(x, z, h) > 0.5f) ++in; }
        return float(in) / float(n);
    };
    const float north = share(300.0f, -500.0f, 800.0f, -450.0f, 90.0f), saddle = share(930.0f, -200.0f, 1130.0f, -80.0f, 95.0f);
    INFO("north slope " << north << ", saddle " << saddle);
    REQUIRE(north > 0.20f); REQUIRE(north < 0.90f);
    REQUIRE(saddle > 0.20f); REQUIRE(saddle < 0.90f);
    REQUIRE(share(400.0f, -760.0f, 800.0f, -680.0f, 90.0f) == 0.0f);       // (the high ground behind the northern band)
    REQUIRE(share(930.0f, -200.0f, 1130.0f, -80.0f, 125.0f) == 0.0f);
    // The other regions are as they were: the cap of 76 - 86 m holds there.
    REQUIRE(hh::cover(hh::kShowX, hh::kShowZ, 95.0f, 1.0f, 0.0f, 20.0f) == 0.0f);
}
