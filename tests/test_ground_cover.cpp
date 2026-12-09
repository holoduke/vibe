// Ground cover footprints (engine/ground_cover.h): what is built on the ground to be walked on - a boardwalk,
// timber stairs, a deck - declares a strip, and no grass grows on it nor within the margin. The rule's own logic:
// the footprint test, the sidecar line, the registry's grid (a thousand places cost what one does), the bake's cut.
#include "engine/ground_cover.h"
#include "engine/site_store.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <string>
#include <vector>

using namespace vibe;
using Catch::Approx;

TEST_CASE("cover: on the deck no grass, within the margin none, off the deck grass", "[cover]") {
    // a walk 1.7 m wide along x, from x = 10 to 30 at z = 5
    const cover::Strip s{ { 10.0f, 5.0f }, { 30.0f, 5.0f }, 0.85f };
    CHECK(cover::distance(s, 20.0f, 5.0f) == Approx(0.0f));               // its middle
    CHECK(cover::distance(s, 20.0f, 5.8f) == Approx(0.0f));               // on a plank's end
    CHECK(cover::on(s, 20.0f, 5.0f));
    CHECK(cover::on(s, 20.0f, 5.85f + 0.25f));                            // beside it, inside the margin
    CHECK_FALSE(cover::on(s, 20.0f, 5.85f + cover::kMargin + 0.05f));     // just beyond: grass
    CHECK_FALSE(cover::on(s, 20.0f, 9.0f));
    CHECK(cover::on(s, 9.75f, 5.0f));                                      // before its end, inside the margin
    CHECK_FALSE(cover::on(s, 9.4f, 5.0f));                                // square ends: no round cap of the width
    CHECK(cover::distance(s, 33.0f, 5.85f + 4.0f) == Approx(5.0f));       // a corner: 3 and 4 away
    CHECK(cover::on(s, 20.0f, 6.0f, 0.2f));                               // a margin of the caller's own
    CHECK_FALSE(cover::on(s, 20.0f, 6.2f, 0.2f));
    // a diagonal walk: the same test in its own frame
    const cover::Strip d{ { 0.0f, 0.0f }, { 10.0f, 10.0f }, 1.0f };
    CHECK(cover::on(d, 5.0f, 5.0f));
    CHECK(cover::on(d, 5.7f, 4.3f));                                      // 0.99 m off the line
    CHECK_FALSE(cover::on(d, 6.5f, 3.5f));                                // 2.12 m off it
    CHECK_FALSE(cover::on(d, 12.0f, 12.0f));                              // past its end
    // no length: only its width, across
    const cover::Strip p{ { 3.0f, 3.0f }, { 3.0f, 3.0f }, 1.0f };
    CHECK(cover::on(p, 3.0f, 3.9f, 0.0f));
    CHECK_FALSE(cover::on(p, 3.9f, 3.0f, 0.5f));
}

TEST_CASE("cover: a sidecar's deck line, from the place's origin", "[cover]") {
    cover::Strip s;
    REQUIRE(cover::parse_line("deck -66.500 0.000 0.000 0.000 1.700\n", glm::vec3(2018.0f, 23.0f, 2667.0f), s));
    CHECK(s.a.x == Approx(1951.5f));
    CHECK(s.a.y == Approx(2667.0f));
    CHECK(s.b.x == Approx(2018.0f));
    CHECK(s.half == Approx(0.85f));
    CHECK(cover::on(s, 1980.0f, 2667.5f));
    CHECK_FALSE(cover::on(s, 1980.0f, 2669.0f));
    CHECK_FALSE(cover::parse_line("box 0 0 0 1 1 1", glm::vec3(0.0f), s));
    CHECK_FALSE(cover::parse_line("deck 0 0 1 1", glm::vec3(0.0f), s));           // no width
    CHECK_FALSE(cover::parse_line("deck 0 0 1 1 0", glm::vec3(0.0f), s));         // no width
    CHECK_FALSE(cover::parse_line("deck 0 0 1 1 -2", glm::vec3(0.0f), s));
    CHECK_FALSE(cover::parse_line("decking 0 0 1 1 2", glm::vec3(0.0f), s));
}

TEST_CASE("cover: the registry answers as going through every strip does", "[cover]") {
    cover::Footprints F;
    std::vector<cover::Strip> all;
    uint32_t r = 12345u;
    auto rnd = [&r](float lo, float hi) { r = r * 1664525u + 1013904223u; return lo + (hi - lo) * float(r >> 8) / 16777216.0f; };
    // 300 places of 1..4 strips each over 6 x 6 km, negative coordinates and long diagonals among them
    for (int k = 0; k < 300; ++k) {
        std::vector<cover::Strip> mine;
        const int n = 1 + k % 4;
        for (int i = 0; i < n; ++i) {
            const glm::vec2 a(rnd(-3000.0f, 3000.0f), rnd(-3000.0f, 3000.0f));
            mine.push_back({ a, a + glm::vec2(rnd(-150.0f, 150.0f), rnd(-150.0f, 150.0f)), rnd(0.4f, 6.0f) });
        }
        F.set("place" + std::to_string(k), mine);
        all.insert(all.end(), mine.begin(), mine.end());
    }
    CHECK(F.size() == all.size());
    CHECK(F.owners() == 300);
    int covered = 0;
    for (int q = 0; q < 60000; ++q) {
        // (half of the questions close to a strip, where the answer is not always no)
        glm::vec2 p(rnd(-3200.0f, 3200.0f), rnd(-3200.0f, 3200.0f));
        if (q & 1) { const cover::Strip& s = all[size_t(q / 2) % all.size()]; p = glm::mix(s.a, s.b, rnd(-0.1f, 1.1f)) + glm::vec2(rnd(-8.0f, 8.0f), rnd(-8.0f, 8.0f)); }
        bool brute = false;
        for (const cover::Strip& s : all) if (cover::on(s, p.x, p.y)) { brute = true; break; }
        REQUIRE(F.covered(p.x, p.y) == brute);
        covered += brute ? 1 : 0;
    }
    CHECK(covered > 3000);
    // gather: exactly the strips whose box touches the window, each once
    for (int q = 0; q < 200; ++q) {
        const glm::vec2 c(rnd(-3000.0f, 3000.0f), rnd(-3000.0f, 3000.0f));
        const glm::vec2 lo = c - 257.0f, hi = c + 257.0f;
        std::vector<cover::Strip> got;
        F.gather(lo, hi, got);
        size_t want = 0;
        for (const cover::Strip& s : all) { const glm::vec4 b = cover::box(s); want += (b.z >= lo.x && b.x <= hi.x && b.w >= lo.y && b.y <= hi.y) ? 1 : 0; }
        REQUIRE(got.size() == want);
    }
}

TEST_CASE("cover: a place given back takes its footprints with it; a question looks at its own cell only", "[cover]") {
    cover::Footprints F;
    const uint32_t s0 = F.serial();
    F.set("walk", { { { 0.0f, 0.0f }, { 20.0f, 0.0f }, 1.0f } });
    CHECK(F.serial() != s0);                           // (the bake is made again)
    CHECK(F.covered(10.0f, 0.5f));
    // ten thousand other places, far away: the question at the walk still looks at one strip
    for (int k = 0; k < 10000; ++k)
        F.set("far" + std::to_string(k), { { { 5000.0f + 70.0f * float(k % 100), 5000.0f + 70.0f * float(k / 100) }, { 5010.0f + 70.0f * float(k % 100), 5000.0f + 70.0f * float(k / 100) }, 1.0f } });
    CHECK(F.size() == 10001);
    CHECK(F.looked_at(10.0f, 0.5f) == 1);
    CHECK(F.looked_at(5000.0f + 70.0f * 50.0f, 5000.0f + 70.0f * 50.0f) <= 4);
    std::vector<cover::Strip> got;
    F.gather(glm::vec2(-257.0f), glm::vec2(257.0f), got);
    CHECK(got.size() == 1);
    // replaced: the old strip is gone, the new one holds
    F.set("walk", { { { 0.0f, 40.0f }, { 20.0f, 40.0f }, 1.0f } });
    CHECK_FALSE(F.covered(10.0f, 0.5f));
    CHECK(F.covered(10.0f, 40.5f));
    const uint32_t s1 = F.serial();
    F.remove("walk");
    CHECK(F.serial() != s1);
    CHECK_FALSE(F.covered(10.0f, 40.5f));
    CHECK(F.size() == 10000);
    F.remove("walk");                                   // (not there: nothing happens)
    CHECK(F.size() == 10000);
    F.set("again", { { { 0.0f, 0.0f }, { 20.0f, 0.0f }, 1.0f } });      // (a freed slot is used again)
    CHECK(F.covered(10.0f, 0.5f));
    CHECK(F.size() == 10001);
}

TEST_CASE("cover: the near ground's bake - a walk's texels are cut whatever its place on the 1 m grid", "[cover]") {
    // The bake is 1 m a texel, read bilinearly with the grass starting at alpha 0.25 .. 0.75 (tuft_place.comp): a blade
    // may stand where the interpolated alpha is over a quarter. Every point ON a 1.7 m walk must be under that.
    const int N = 64;
    for (int step = 0; step < 10; ++step) {
        const float zc = 30.0f + 0.1f * float(step);                        // the walk's middle, anywhere between two rows
        std::vector<unsigned char> px(size_t(N) * N * 4, 255);
        const std::vector<cover::Strip> strips{ { { 8.0f, zc }, { 56.0f, zc }, 0.85f } };
        const size_t cut = cover::cut_alpha(px.data(), N, 0.0f, 0.0f, 1.0f, strips, cover::bake_reach(1.0f), 1);
        CHECK(cut >= 3u * 48u);
        CHECK(cut <= 4u * 52u);
        auto alpha = [&](float x, float z) {                                // (bilinear, texel middles at whole metres)
            const int i = int(std::floor(x)), j = int(std::floor(z));
            const float fx = x - float(i), fz = z - float(j);
            auto a = [&](int ii, int jj) { return float(px[(size_t(jj) * N + size_t(ii)) * 4 + 3]) / 255.0f; };
            return glm::mix(glm::mix(a(i, j), a(i + 1, j), fx), glm::mix(a(i, j + 1), a(i + 1, j + 1), fx), fz);
        };
        for (float x = 8.0f; x <= 56.0f; x += 0.37f)
            for (float dz = -0.85f - cover::kMargin; dz <= 0.851f + cover::kMargin; dz += 0.115f) REQUIRE(alpha(x, zc + dz) < 0.2501f);      // (on it, and within the margin)
        // ... and 2.5 m from its edge the grass is whole
        CHECK(alpha(30.0f, zc + 0.85f + 2.5f) == Approx(1.0f));
        CHECK(alpha(30.0f, zc - 0.85f - 2.5f) == Approx(1.0f));
        CHECK(px[3] == 255);                                                // (row 0, the bake's header, is not touched)
    }
    // row 0 is left alone even under a strip
    std::vector<unsigned char> px(size_t(N) * N * 4, 255);
    cover::cut_alpha(px.data(), N, 0.0f, 0.0f, 1.0f, { { { 0.0f, 0.0f }, { 63.0f, 0.0f }, 2.0f } }, cover::bake_reach(1.0f), 1);
    CHECK(px[3] == 255);
    CHECK(px[(size_t(1) * N + 5) * 4 + 3] == 0);
}

TEST_CASE("cover: a site's file declares footprints", "[cover]") {
    SiteData d;
    REQUIRE(SiteStore::parse_site("house -15 70\ndeck -20 5 40 5 2.4   # the quay's boardwalk\ndeck 0 0 1e30 0 2\ndeck 1 2 3\n", d));
    REQUIRE(d.decks.size() == 1);
    CHECK(d.decks[0].a.x == Approx(-20.0f));
    CHECK(d.decks[0].b.x == Approx(40.0f));
    CHECK(d.decks[0].half == Approx(1.2f));
    CHECK(d.objects.size() == 1);
}

TEST_CASE("cover: the beach's model declares its walks (assets/places/beach/beach.col)", "[cover]") {
    // The stairway from Shoreside's car park down the bluff is the walk that had grass through it: its strip must be
    // in the file the model's script writes (tools/beach/make_beach.py DECK).
    FILE* fp = std::fopen("assets/places/beach/beach.col", "r");
    if (!fp) fp = std::fopen("../assets/places/beach/beach.col", "r");
    if (!fp) fp = std::fopen("../../assets/places/beach/beach.col", "r");
    REQUIRE(fp != nullptr);
    cover::Footprints F;
    std::vector<cover::Strip> strips;
    char line[200];
    const glm::vec3 base(2018.0f, 23.0f, 2667.0f);                          // (engine/beach.h kOrigin)
    while (std::fgets(line, sizeof(line), fp)) { cover::Strip s; if (cover::parse_line(line, base, s)) strips.push_back(s); }
    std::fclose(fp);
    REQUIRE(strips.size() >= 6);
    F.set("beach", strips);
    for (float x = 1952.0f; x <= 2017.5f; x += 1.5f) {
        REQUIRE(F.covered(x, 2667.0f));                                     // the path and the stairs, all the way down
        REQUIRE(F.covered(x, 2667.8f));
        REQUIRE_FALSE(F.covered(x, 2667.0f + 0.85f + 0.6f));                // grass beside them
        REQUIRE_FALSE(F.covered(x, 2667.0f - 0.85f - 0.6f));
    }
    CHECK(F.covered(2030.0f, 2690.0f));                                     // the bar's deck
    CHECK(F.covered(2070.0f, 2735.0f));                                     // the pier
    CHECK_FALSE(F.covered(1940.0f, 2667.0f));                               // the car park's side: not a walk
}
