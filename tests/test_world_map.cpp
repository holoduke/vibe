// The map's rules (game/world_map.h): its view, the minimap's reach, places as points of interest, roads by class,
// the picture's colours, labels that do not overlap.
#include "game/world_map.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

using namespace vibe::game::worldmap;
using Catch::Matchers::WithinAbs;

TEST_CASE("map: zooming about the cursor keeps the world point under it", "[map]") {
    View v; v.centre = glm::vec2(500.0f, -200.0f); v.mpp = 4.0f;
    const glm::vec2 cursor(130.0f, -70.0f);
    const glm::vec2 before = to_world(v, cursor);
    zoom_about(v, cursor, 0.5f);
    CHECK_THAT(v.mpp, WithinAbs(2.0, 1e-5));
    const glm::vec2 after = to_world(v, cursor);
    CHECK_THAT(after.x, WithinAbs(before.x, 1e-3));
    CHECK_THAT(after.y, WithinAbs(before.y, 1e-3));
    // clamped at the ends
    for (int i = 0; i < 40; ++i) zoom_about(v, cursor, 0.5f);
    CHECK(v.mpp == kMinMpp);
    for (int i = 0; i < 40; ++i) zoom_about(v, cursor, 2.0f);
    CHECK(v.mpp == kMaxMpp);
    // to_screen is to_world's inverse
    const glm::vec2 w(812.0f, 77.0f);
    const glm::vec2 back = to_world(v, to_screen(v, w));
    CHECK_THAT(back.x, WithinAbs(w.x, 1e-2));
    CHECK_THAT(back.y, WithinAbs(w.y, 1e-2));
}

TEST_CASE("map: the view stays on the map; the smooth zoom reaches its aim without overshoot", "[map]") {
    View v; v.centre = glm::vec2(9000.0f, -9000.0f);
    clamp_view(v, glm::vec4(-100.0f, -100.0f, 300.0f, 300.0f));
    CHECK(v.centre == glm::vec2(300.0f, -100.0f));
    float m = 8.0f;
    float prev = m;
    for (int i = 0; i < 200; ++i) { m = ease_mpp(m, 1.0f, 1.0f / 60.0f); CHECK(m <= prev); CHECK(m >= 1.0f); prev = m; }
    CHECK_THAT(m, WithinAbs(1.0, 0.01));
}

TEST_CASE("map: the whole world is shown; the screen's edges stop at the world's edges", "[map]") {
    // the world: the content's box and kWorldReach round it
    const glm::vec4 content(-5000.0f, -4000.0f, 5000.0f, 6000.0f);
    const glm::vec4 w = world_bounds(content);
    CHECK(w.x == content.x - kWorldReach);
    CHECK(w.w == content.w + kWorldReach);
    // the farthest zoom still fills a 1280 x 720 screen with the world (its shorter fit)
    const float m = max_mpp(w, 1280.0f, 720.0f);
    CHECK(m * 1280.0f <= (w.z - w.x) + 1e-2f);
    CHECK(m * 720.0f <= (w.w - w.y) + 1e-2f);
    CHECK(m > 20.0f);                                  // (34 km over 1280 px: much more than the old 24 m a pixel's square)
    CHECK(m <= kMaxMpp);
    // panned far past a corner: the screen's corner sits on the world's corner, not beyond
    View v; v.mpp = 10.0f; v.centre = glm::vec2(1e6f, -1e6f);
    const glm::vec2 half(640.0f, 360.0f);
    clamp_view(v, w, half);
    CHECK_THAT(v.centre.x + half.x * v.mpp, WithinAbs(w.z, 1e-2));
    CHECK_THAT(v.centre.y - half.y * v.mpp, WithinAbs(w.y, 1e-2));
    // inside: untouched
    v.centre = glm::vec2(100.0f, 200.0f);
    clamp_view(v, w, half);
    CHECK(v.centre == glm::vec2(100.0f, 200.0f));
    // a view wider than the world sits in its middle
    v.mpp = 1000.0f;
    clamp_view(v, w, half);
    CHECK_THAT(v.centre.x, WithinAbs(0.5f * (w.x + w.z), 1e-2));
}

TEST_CASE("map: the minimap reaches further the faster one goes, flying furthest", "[map]") {
    CHECK(minimap_reach(Moving::Foot, 0.0f) == minimap_reach(Moving::Foot, 9.0f));
    CHECK(minimap_reach(Moving::Car, 0.0f) > minimap_reach(Moving::Foot, 0.0f));
    CHECK(minimap_reach(Moving::Car, 30.0f) > minimap_reach(Moving::Car, 5.0f));
    CHECK(minimap_reach(Moving::Car, 400.0f) == minimap_reach(Moving::Car, 40.0f));
    CHECK(minimap_reach(Moving::Air, 0.0f) > minimap_reach(Moving::Car, 40.0f));
    float r = 110.0f;
    for (int i = 0; i < 600; ++i) r = ease_reach(r, 520.0f, 1.0f / 60.0f);
    CHECK(r > 480.0f); CHECK(r <= 520.0f);
}

TEST_CASE("map: the level's places that are points of interest; roads by class", "[map]") {
    PoiInfo p{};
    REQUIRE(poi_for_place("service_station", p));
    CHECK(p.kind == Poi::Fuel);
    REQUIRE(poi_for_place("beach", p));
    CHECK(p.kind == Poi::BeachBar);
    REQUIRE(poi_for_place("race_track", p));
    CHECK(p.kind == Poi::DirtTrack);
    CHECK_FALSE(poi_for_place("airfield_paving", p));
    CHECK_FALSE(poi_for_place("home_tile", p));
    for (int i = 0; i < int(Poi::Count); ++i) CHECK(poi_legend(Poi(i))[0] != 0);
    CHECK(road_class(1.0f, false, false) == RoadClass::Highway);
    CHECK(road_class(1.0f, true, false) == RoadClass::Ramp);
    CHECK(road_class(0.364f, false, false) == RoadClass::Lane);
    CHECK(road_class(0.47f, false, false) == RoadClass::Dirt);
    CHECK(road_class(0.33f, false, false) == RoadClass::Track);
    CHECK(road_class(0.92f, false, true) == RoadClass::RaceTrack);
    CHECK(road_px(11.0f, 0.5f, 2.0f, 14.0f) == 14.0f);
    CHECK(road_px(11.0f, 20.0f, 2.0f, 14.0f) == 2.0f);
}

TEST_CASE("map: the picture's colours - water blue, deeper darker; a slope lit from the north-west brighter", "[map]") {
    const glm::vec3 sea = land_colour(10.0f, 0.0f, 0.0f, 20.0f, 0.0f, false);
    const glm::vec3 deep = land_colour(-30.0f, 0.0f, 0.0f, 20.0f, 0.0f, false);
    CHECK(sea.b > sea.r);
    CHECK(deep.b < sea.b);
    const glm::vec3 flat = land_colour(60.0f, 0.0f, 0.0f, 20.0f, 0.0f, false);
    const glm::vec3 lit = land_colour(60.0f, 0.4f, 0.4f, 20.0f, 0.0f, false);       // rising to the south-east: faces the light
    const glm::vec3 shade = land_colour(60.0f, -0.4f, -0.4f, 20.0f, 0.0f, false);
    CHECK(lit.g > flat.g);
    CHECK(shade.g < flat.g);
    const glm::vec3 woods = land_colour(60.0f, 0.0f, 0.0f, 20.0f, 1.0f, false);
    CHECK(woods.r < flat.r);
    const glm::vec3 b = glm::vec3(land_colour(21.0f, 0.0f, 0.0f, 20.0f, 0.0f, false));      // just above the water: sand
    CHECK(b.r > flat.r * 0.98f);
}

TEST_CASE("map: overlapping labels - the more important one is kept; bounds are square with a margin", "[map]") {
    std::vector<Label> L = {
        { { 0, 0 }, { 100, 20 }, 2 },
        { { 50, 10 }, { 150, 30 }, 0 },
        { { 300, 0 }, { 400, 20 }, 3 },
    };
    declutter(L);
    CHECK_FALSE(L[0].keep);
    CHECK(L[1].keep);
    CHECK(L[2].keep);
    const glm::vec4 b = bounds_of({ { 0.0f, 0.0f }, { 1000.0f, 400.0f } }, 100.0f);
    CHECK_THAT(b.z - b.x, WithinAbs(1200.0, 1e-3));
    CHECK_THAT(b.w - b.y, WithinAbs(1200.0, 1e-3));
    CHECK(edge_point(glm::vec2(300.0f, 400.0f), 100.0f) == glm::vec2(60.0f, 80.0f));
    CHECK(edge_point(glm::vec2(3.0f, 4.0f), 100.0f) == glm::vec2(3.0f, 4.0f));
}
