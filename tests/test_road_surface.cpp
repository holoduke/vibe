// The rules of a road's surface shared by the CPU and the ground shader (engine/road_surface.h).
#include <catch2/catch_test_macros.hpp>

#include "engine/road_surface.h"

using namespace vibe;

TEST_CASE("the verge's edge wanders between its limits and has no jumps", "[road_surface]") {
    float lo = 1e9f, hi = -1e9f, step = 0.0f;
    float prev = road_surface::verge_edge(-900.0f, 300.0f);
    for (int i = 1; i < 8000; ++i) {
        const float x = -900.0f + 0.25f * float(i);
        const float v = road_surface::verge_edge(x, 300.0f + 0.1f * float(i));
        lo = std::min(lo, v); hi = std::max(hi, v);
        step = std::max(step, std::abs(v - prev));
        prev = v;
        REQUIRE(v >= road_surface::kVergeMin);
        REQUIRE(v <= road_surface::kVergeMax);
    }
    REQUIRE(hi - lo > 1.8f);        // it does vary: broad shoulders and narrow ones
    REQUIRE(step < 0.25f);          // ... smoothly (a quarter of a metre along)
    // the same everywhere it is asked (the grass's cut and the shader agree)
    REQUIRE(road_surface::verge_edge(123.5f, -77.25f) == road_surface::verge_edge(123.5f, -77.25f));
    // ... and the same one tile on (the engine re-centres: scene_ubo.glsl kTile)
    REQUIRE(std::abs(road_surface::verge_edge(40.0f, 60.0f) - road_surface::verge_edge(40.0f + 6400.0f, 60.0f)) < 1e-3f);
}

TEST_CASE("a dirt road's mouth: asphalt at the highway, earth beyond the apron", "[road_surface]") {
    REQUIRE(road_surface::dirt_apron(-2.0f) == 1.0f);
    REQUIRE(road_surface::dirt_apron(0.0f) == 1.0f);
    REQUIRE(road_surface::dirt_apron(road_surface::kDirtApron) == 0.5f);
    REQUIRE(road_surface::dirt_apron(8.0f) == 0.0f);
    float prev = 1.0f;
    for (float e = 0.0f; e < 8.0f; e += 0.05f) { const float a = road_surface::dirt_apron(e); REQUIRE(a <= prev); prev = a; }
}

TEST_CASE("a low lamp lights the road by its own cosine, softly", "[road_surface]") {
    // A car's lamp 0.7 m up, 40 m ahead: cosine 0.0175. The asphalt's grain turns the fine
    // normal by +-0.1: the fine cosine runs from 0 to 0.12 - seven times the mean. The lit
    // value must stay within 30 % of the surface's own.
    const float m = 0.0175f;
    for (float f = -0.10f; f <= 0.125f; f += 0.005f) {
        const float c = road_surface::graze_cos(f, m, 20.0f);
        REQUIRE(c >= m * 0.699f);
        REQUIRE(c <= m * 1.301f);
    }
    // by 70 m nothing of the fine relief is left in it
    REQUIRE(std::abs(road_surface::graze_cos(0.12f, m, 70.0f) - m) < 1e-6f);
    REQUIRE(std::abs(road_surface::graze_cos(0.0f, m, 120.0f) - m) < 1e-6f);
    // a lamp high over the ground, close by: the fine normal as it is
    REQUIRE(std::abs(road_surface::graze_cos(0.8f, 0.7f, 10.0f) - 0.8f) < 1e-6f);
    // no step with distance or with the lamp's height
    float prev = road_surface::graze_cos(0.10f, m, 0.0f);
    for (float t = 0.5f; t < 200.0f; t += 0.5f) { const float c = road_surface::graze_cos(0.10f, m, t); REQUIRE(std::abs(c - prev) < 0.0005f); prev = c; }
    prev = road_surface::graze_cos(0.3f, 0.0f, 15.0f);
    for (float mc = 0.005f; mc < 0.6f; mc += 0.005f) { const float c = road_surface::graze_cos(mc + 0.1f, mc, 15.0f); REQUIRE(std::abs(c - prev) < 0.03f); prev = c; }
    // turned away at the surface's scale: dark, whatever a grain's facet says
    REQUIRE(road_surface::graze_cos(0.2f, -0.05f, 10.0f) <= 0.0f);
}
