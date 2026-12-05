#include "engine/weather_surface.h"

#include <catch2/catch_test_macros.hpp>

using vibe::WeatherInputs;
using vibe::WeatherSurface;
using vibe::weather_surface_step;

namespace {
// run `minutes` game minutes in steps of 6 game seconds
void run(WeatherSurface& s, const WeatherInputs& in, float minutes) {
    for (int i = 0; i < int(minutes * 10.0f); ++i) weather_surface_step(s, in, 6.0f);
}
}

TEST_CASE("weather surface: rain wets, the sun dries faster than the shade", "[weather]") {
    WeatherSurface s;
    WeatherInputs rain; rain.rain = 1.0f; rain.humidity = 0.5f; rain.temp_c = 15.0f;
    run(s, rain, 20.0f);
    REQUIRE(s.film > 0.9f);
    REQUIRE(s.wet_at(1.0f, 1.0f) > 0.9f);
    REQUIRE(s.runoff > 0.5f);                 // heavy rain on soaked ground: streams
    const float p20 = s.puddle;
    REQUIRE(p20 > 0.05f);
    run(s, rain, 30.0f);
    REQUIRE(s.puddle > p20);                   // still filling

    WeatherInputs sunny; sunny.sun = 1.0f; sunny.wind = 0.1f; sunny.temp_c = 20.0f;
    run(s, sunny, 60.0f);                      // an hour after the rain
    REQUIRE(s.runoff < 0.05f);
    REQUIRE(s.wet_at(1.0f, 1.0f) < 0.05f);     // a sunny road is dry
    REQUIRE(s.wet_at(1.0f, 0.0f) > 0.5f);      // the shade is not
    REQUIRE(s.wet_at(1.6f, 0.0f) < s.wet_at(0.8f, 0.0f));   // porous before smooth
    REQUIRE(s.puddle > 0.0f);                  // puddles outlast the film
    REQUIRE(s.glass > 0.0f);
    run(s, sunny, 6.0f * 60.0f);
    REQUIRE(s.puddle == 0.0f);
    REQUIRE(s.wet_at(0.8f, 0.0f) < 0.05f);
}

TEST_CASE("weather surface: rain after a dry spell wets again at once", "[weather]") {
    WeatherSurface s;
    WeatherInputs rain; rain.rain = 0.8f; rain.temp_c = 12.0f;
    WeatherInputs dry; dry.sun = 0.8f; dry.temp_c = 18.0f;
    run(s, rain, 15.0f);
    run(s, dry, 50.0f);
    REQUIRE(s.wet_at(1.0f, 1.0f) < 0.2f);
    run(s, rain, 5.0f);
    REQUIRE(s.wet_at(1.0f, 1.0f) > 0.7f);
}

TEST_CASE("weather surface: snow builds in the cold and melts in the warmth", "[weather]") {
    WeatherSurface s;
    WeatherInputs snowing; snowing.snowfall = 1.0f; snowing.temp_c = -2.0f;
    run(s, snowing, 60.0f);
    REQUIRE(s.snow > 0.8f);
    WeatherInputs frost; frost.temp_c = -5.0f;
    run(s, frost, 120.0f);
    REQUIRE(s.snow > 0.8f);                    // frost keeps it
    WeatherInputs warm; warm.temp_c = 12.0f; warm.sun = 0.6f;
    run(s, warm, 20.0f);
    REQUIRE(s.film > 0.4f);                    // meltwater
    run(s, warm, 120.0f);
    REQUIRE(s.snow == 0.0f);
    WeatherInputs warm_snow; warm_snow.snowfall = 1.0f; warm_snow.temp_c = 8.0f;
    run(s, warm_snow, 30.0f);
    REQUIRE(s.snow == 0.0f);                   // snow does not lie in warm air
    const float season_summer[4] = { 0.0f, 1.0f, 0.0f, 0.0f };
    REQUIRE(vibe::weather_temperature(season_summer, 15.0f, 0.0f, 0.0f, 1.0f) < 0.0f);   // a snow shower is cold
    REQUIRE(vibe::weather_temperature(season_summer, 15.0f, 0.0f, 0.0f, 0.0f) > 25.0f);
}

TEST_CASE("weather surface: a car keeps its own wetness and snow", "[weather]") {
    vibe::CarWeatherIn in; in.rain = 1.0f; in.temp_c = 15.0f;
    float wet = 0.0f, snow = 0.0f;
    in.roofed = true;
    for (int i = 0; i < 600; ++i) vibe::car_weather_step(wet, snow, in, 6.0f, 0.1f);      // an hour under a roof in rain
    REQUIRE(wet == 0.0f);
    in.roofed = false;
    for (int i = 0; i < 100; ++i) vibe::car_weather_step(wet, snow, in, 6.0f, 0.1f);      // driven out: 10 minutes
    REQUIRE(wet > 0.6f);
    in.roofed = true;
    const float w0 = wet;
    for (int i = 0; i < 100; ++i) vibe::car_weather_step(wet, snow, in, 6.0f, 0.1f);      // back under the roof: dries, slowly
    REQUIRE(wet < w0);
    REQUIRE(wet > 0.5f);
    in.speed = 25.0f; in.roofed = false; in.rain = 0.0f;
    for (int i = 0; i < 1000; ++i) vibe::car_weather_step(wet, snow, in, 1.0f, 0.1f);     // 100 s at 90 km/h
    REQUIRE(wet == 0.0f);
    in.speed = 0.0f; in.snowfall = 1.0f; in.temp_c = -3.0f;
    for (int i = 0; i < 600; ++i) vibe::car_weather_step(wet, snow, in, 6.0f, 0.1f);
    REQUIRE(snow > 0.8f);
    in.roofed = true; snow = 0.0f;
    for (int i = 0; i < 600; ++i) vibe::car_weather_step(wet, snow, in, 6.0f, 0.1f);
    REQUIRE(snow == 0.0f);
}

TEST_CASE("weather surface: a season set away from winter takes the snow with it", "[weather]") {
    vibe::SeasonThaw t;
    // the first frame only notes the season (a start in summer with saved snow is not a change)
    REQUIRE(vibe::season_thaw_step(t, 3, 1.0f, 1.0f) == 1.0f);
    REQUIRE(vibe::season_thaw_step(t, 3, 1.0f, 1.0f) == 1.0f);
    // winter -> summer: the cap falls with the cross-fade and is 0 at its end
    REQUIRE(vibe::season_thaw_step(t, 1, 0.0f, 0.8f) == 0.8f);
    const float half = vibe::season_thaw_step(t, 1, 0.5f, 0.8f);
    REQUIRE(half > 0.39f); REQUIRE(half < 0.41f);
    REQUIRE(vibe::season_thaw_step(t, 1, 1.0f, 0.4f) == 0.0f);
    // then the cap is lifted: a later shower may lay snow again
    REQUIRE(vibe::season_thaw_step(t, 1, 1.0f, 0.3f) == 1.0f);
    // back to winter: no cap
    REQUIRE(vibe::season_thaw_step(t, 3, 0.0f, 0.0f) == 1.0f);
}

TEST_CASE("weather surface: what falls follows the season", "[weather]") {
    const float summer[4] = { 0.0f, 1.0f, 0.0f, 0.0f }, winter[4] = { 0.0f, 0.0f, 0.0f, 1.0f }, autumn[4] = { 0.0f, 0.0f, 1.0f, 0.0f };
    float r = 0.0f, s = 0.0f;
    vibe::season_precip(summer, 0.0f, 1.0f, r, s);   // a "Snow" type in summer: no snow, a wet day
    REQUIRE(s == 0.0f); REQUIRE(r > 0.5f);
    vibe::season_precip(winter, 0.8f, 0.0f, r, s);   // rain in winter comes as snow
    REQUIRE(r == 0.0f); REQUIRE(s == 0.8f);
    vibe::season_precip(autumn, 0.0f, 1.0f, r, s);   // autumn keeps its snow showers
    REQUIRE(s == 1.0f);
}
