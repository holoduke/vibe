// A shot's sparks by material and blow (engine/impact_sparks.h).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/impact_sparks.h"

using namespace vibe::impact_sparks;

TEST_CASE("sparks: earth, wood and glass give none; steel more than stone", "[sparks]") {
    for (Mat m : { Mat::Earth, Mat::Wood, Mat::Glass }) {
        const Spec s = of(m, 900.0f, 1.0f);
        REQUIRE(s.count == 0);
        REQUIRE(s.fast == 0);
    }
    const Spec st = of(Mat::Stone, 900.0f, 1.0f), me = of(Mat::Metal, 900.0f, 1.0f);
    REQUIRE(st.count >= 1);
    REQUIRE(me.count > st.count);
    REQUIRE(me.count <= 12);                  // (was 45 for every strike)
    REQUIRE(me.speed > st.speed);
}

TEST_CASE("sparks: millimetre flecks, short streaks, short lives", "[sparks]") {
    for (Mat m : { Mat::Stone, Mat::Metal })
        for (float v : { 300.0f, 900.0f, 4800.0f })
            for (float h : { 0.0f, 0.5f, 1.0f }) {
                const Spec s = of(m, v, h, 1.63f);
                REQUIRE(s.radius <= 0.002f);
                REQUIRE(s.life <= 0.35f);
                // the fast one: twice the speed - its streak still well under a hand's width
                REQUIRE(streak_length(2.0f * s.speed * 1.5f, s.radius) < 0.5f);
                REQUIRE(streak_length(s.speed, s.radius) < 0.2f);
            }
}

TEST_CASE("sparks: a harder blow throws more; a grazing one throws them further", "[sparks]") {
    REQUIRE(of(Mat::Metal, 1400.0f, 1.0f).count > of(Mat::Metal, 450.0f, 1.0f).count);
    REQUIRE(of(Mat::Metal, 900.0f, 0.0f).speed > of(Mat::Metal, 900.0f, 1.0f).speed);
    // the setting scales how many, not how fast or how big
    const Spec a = of(Mat::Metal, 900.0f, 1.0f, 1.0f), b = of(Mat::Metal, 900.0f, 1.0f, 2.0f);
    REQUIRE(b.count > a.count);
    REQUIRE_THAT(b.speed, Catch::Matchers::WithinAbs(a.speed, 1e-6));
    REQUIRE_THAT(b.radius, Catch::Matchers::WithinAbs(a.radius, 1e-6));
}
