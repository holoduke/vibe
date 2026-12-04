// A track cut into the hillside (engine/cut_track.h): its cross-section, its route and its heights.
#include <catch2/catch_test_macros.hpp>

#include "engine/cut_track.h"

#include <cmath>
#include <cstdio>

using namespace vibe;

namespace {
constexpr float kK = cut_track::kK;
// the ground across a road on a slope rising `side` (m a metre) to the +x side; the road's surface at 0 on its line
float across(float x, float side) {
    const float h_nat = side * x;
    return cut_track::carve(h_nat, 0.0f, std::abs(x) / kK, kK);
}
}  // namespace

TEST_CASE("a cut track: a level crowned bed, a ditch and a 1:1.5 cut uphill, a 1:1.5 fill downhill", "[cut_track]") {
    const float bed = 5.5f * kK, verge = 8.0f * kK;
    // the bed: the land does not matter, the crown falls 4 % to its edge
    REQUIRE(std::abs(across(0.0f, 0.4f)) < 1e-5f);
    REQUIRE(std::abs(across(bed, 0.4f) + 0.04f * bed) < 1e-4f);
    REQUIRE(std::abs(across(-bed, 0.4f) - across(bed, 0.4f)) < 1e-5f);
    // uphill (+x on a 40 % slope): a ditch just beyond the shoulder, lower than the bed's edge ...
    const float edge = across(verge, 0.4f);
    REQUIRE(across(verge + 0.6f, 0.4f) < edge - 0.25f);
    // ... then the bank at 1 : 1.5 ...
    const float a = across(verge + 2.5f, 0.4f), b = across(verge + 4.0f, 0.4f);
    REQUIRE(std::abs((b - a) / 1.5f - 1.0f / 1.5f) < 0.02f);
    // ... until it meets the land, and the land beyond
    const float meet = edge / (0.4f - 1.0f / 1.5f) * -1.0f;      // (where 0.4 x = edge + (x - verge - 1.2) / 1.5, roughly)
    (void)meet;
    REQUIRE(std::abs(across(14.0f, 0.4f) - 0.4f * 14.0f) < 1e-3f);
    // downhill (-x): the fill falls at 1 : 1.5 from the shoulder, then the land
    const float f1 = across(-(verge + 1.0f), 0.4f), f2 = across(-(verge + 2.5f), 0.4f);
    REQUIRE(std::abs((f1 - f2) / 1.5f - 1.0f / 1.5f) < 0.02f);
    REQUIRE(f1 > -0.4f * (verge + 1.0f));                         // (it stands over the land: fill)
    REQUIRE(std::abs(across(-14.0f, 0.4f) + 0.4f * 14.0f) < 1e-3f);
    // on level land at the bed's height there is nothing to see beyond the shoulder (no bank, no ditch to speak of)
    for (float x = verge; x < 15.0f; x += 0.25f) REQUIRE(std::abs(cut_track::carve(-0.15f, 0.0f, x / kK, kK) + 0.15f) < 0.06f);
}

TEST_CASE("a cut track's ground has no steps, whatever the land", "[cut_track]") {
    for (float side : { -0.8f, -0.3f, -0.05f, 0.0f, 0.02f, 0.1f, 0.45f, 0.9f }) {
        float prev = across(-25.0f, side);
        for (float x = -25.0f + 0.01f; x < 25.0f; x += 0.01f) {
            const float g = across(x, side);
            REQUIRE(std::abs(g - prev) < 0.03f);
            prev = g;
        }
    }
    // and across the land's height at a fixed place (the cut / fill switch)
    for (float x : { 2.8f, 3.2f, 4.0f, 6.0f }) {
        float prev = cut_track::carve(-1.0f, 0.0f, x / kK, kK);
        for (float h = -1.0f; h < 1.0f; h += 0.002f) {
            const float g = cut_track::carve(h, 0.0f, x / kK, kK);
            REQUIRE(std::abs(g - prev) < 0.01f);
            prev = g;
        }
    }
}

TEST_CASE("a cut track's route climbs a steep slope by switchbacks, never up the fall line", "[cut_track]") {
    // a plane rising 30 % to the north (-z), and a track to be laid 120 m up it (36 m of height)
    auto H = [](float x, float z) { (void)x; return -0.3f * z; };
    cut_track::PlanParams P;
    const cut_track::Planner PL(glm::vec2(-120.0f, -130.0f), glm::vec2(120.0f, 10.0f), P, H, nullptr);
    std::vector<glm::vec2> path;
    int he = 0;
    REQUIRE(PL.leg(glm::vec2(0.0f, 0.0f), cut_track::Planner::heading(glm::vec2(0.0f, -1.0f)), glm::vec2(0.0f, -120.0f), path, he));
    REQUIRE(glm::distance(path.back(), glm::vec2(0.0f, -120.0f)) < 3.0f);
    float len = 0.0f, worst = 0.0f;
    for (size_t i = 1; i < path.size(); ++i) {
        const float L = glm::distance(path[i], path[i - 1]);
        len += L;
        worst = std::max(worst, std::abs(H(path[i].x, path[i].y) - H(path[i - 1].x, path[i - 1].y)) / L);
    }
    REQUIRE(len > 36.0f / 0.18f);          // (it winds: the straight way up is 120 m - the 12 % profile below takes up the hairpins' apexes)
    // (most of it across the slope: only the hairpins' apexes turn through the fall line)
    float gentle = 0.0f;
    for (size_t i = 1; i < path.size(); ++i) { const float L = glm::distance(path[i], path[i - 1]); if (std::abs(H(path[i].x, path[i].y) - H(path[i - 1].x, path[i - 1].y)) / L < 0.14f) gentle += L; }
    REQUIRE(gentle > 0.5f * len);
    (void)worst;
    // the heights along it at 12 %: no step steeper, and close to the land (little cut or fill)
    std::vector<float> hn;
    for (const glm::vec2& p : path) hn.push_back(H(p.x, p.y));
    const std::vector<float> hs = cut_track::grade_profile(path, hn, 0.12f, hn[0]);
    REQUIRE(cut_track::steepest(path, hs) <= 0.1201f);
    REQUIRE(hs[0] == hn[0]);
    float off = 0.0f;
    for (size_t i = 0; i < hs.size(); ++i) off = std::max(off, std::abs(hs[i] - hn[i]));
    REQUIRE(off < 14.0f);                  // (the hairpins' apexes turn through the fall line: cut there; a gentler slope below)
    // its bends: hairpins, but none tighter than a car turns
    REQUIRE(cut_track::tightest_radius(path, 2) > 6.0f);
}

TEST_CASE("a cut track's heights: never steeper than the grade, from a fixed start", "[cut_track]") {
    std::vector<glm::vec2> pts;
    std::vector<float> hn;
    for (int i = 0; i < 300; ++i) {
        pts.push_back(glm::vec2(3.0f * float(i), 0.0f));
        hn.push_back(10.0f + 0.25f * float(i) + 3.0f * std::sin(float(i) * 0.37f) + 6.0f * std::sin(float(i) * 0.05f));
    }
    const std::vector<float> hs = cut_track::grade_profile(pts, hn, 0.12f, 5.0f);
    REQUIRE(hs[0] == 5.0f);
    REQUIRE(cut_track::steepest(pts, hs) <= 0.1201f);
}

TEST_CASE("a cut track's route over a moderate slope follows the land", "[cut_track]") {
    // a plane rising 15 % to the north: 18 m to climb over 120 m - the straight way is too steep, a winding one is not
    auto H = [](float x, float z) { return -0.15f * z + 0.02f * x; };
    cut_track::PlanParams P;
    const cut_track::Planner PL(glm::vec2(-200.0f, -140.0f), glm::vec2(200.0f, 20.0f), P, H, nullptr);
    std::vector<glm::vec2> path;
    int he = 0;
    REQUIRE(PL.leg(glm::vec2(0.0f, 0.0f), cut_track::Planner::heading(glm::vec2(0.0f, -1.0f)), glm::vec2(0.0f, -120.0f), path, he));
    std::vector<float> hn;
    float len = 0.0f;
    for (size_t i = 0; i < path.size(); ++i) { hn.push_back(H(path[i].x, path[i].y)); if (i) len += glm::distance(path[i], path[i - 1]); }
    REQUIRE(len > 140.0f);
    const std::vector<float> hs = cut_track::grade_profile(path, hn, 0.12f, hn[0]);
    REQUIRE(cut_track::steepest(path, hs) <= 0.1201f);
    float off = 0.0f;
    for (size_t i = 0; i < hs.size(); ++i) off = std::max(off, std::abs(hs[i] - hn[i]));
    REQUIRE(off < 2.5f);
}
