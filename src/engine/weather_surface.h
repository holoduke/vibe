#pragma once
// Weather on surfaces over time: how wet things are, the puddles, the water running down steep
// faces, the drops on glass, and the snow lying on everything - built up by the weather and taken
// away again by the sun, the wind and the warmth.
//
// environment.cpp (apply_environment) steps it once a frame in GAME time (the day clock's rate)
// and hands the numbers to the shaders (scene.weather / scene.weather_b; shaders/weather_surface.glsl
// turns them into the wetness of one pixel). No engine types here: tests/test_weather_surface.cpp.
//
// The model (after the reference game's weather block - rain, wind, humidity, puddle rate, snow
// amount, temperature - but with a memory: the reference derives wetness and snow from the current
// weather and a climate map; here they build up and go away again):
//   film     the water the rain left on what it reaches, 0..1. It rises within some game minutes
//            of rain and stays at its peak until everything has dried, then goes back to 0.
//   dry_air  the drying done since the rain stopped, by the air and the wind (1 = a surface of
//            the standard rate is dry); dry_sun the extra drying of a surface lying in the sun.
//            A pixel's wetness = film x (1 - smoothstep(0, 1, (dry_air + dry_sun x sunlit) x rate)),
//            with its own rate: porous / rough materials and upright faces faster, smooth stone and
//            metal slower, under a tree's crown slower (weather_surface.glsl wx_wet).
//   puddle   the level of the water standing in hollows and joints, 0..1: fills once the ground
//            is soaked (tens of game minutes of heavy rain), drains and evaporates over hours.
//   runoff   streams running down steep roads and walls, 0..1: only in heavy rain on soaked
//            ground; stops within minutes of the rain.
//   glass    drops sitting on window panes and windscreens, 0..1: they outlast the wet film.
//   snow     snow lying on the upward faces of everything, 0..1: builds up while it snows and the
//            air is cold, melts by the temperature and the sun; its meltwater wets the surfaces.

#include <algorithm>
#include <cmath>

namespace vibe {

struct WeatherInputs {
    float rain = 0.0f;       // rain falling now, 0..1 (in winter it falls as snow: pass it as snowfall)
    float snowfall = 0.0f;   // snow falling now, 0..1
    float sun = 0.0f;        // direct sun on open ground, 0..1 (its height and the cloud)
    float wind = 0.0f;       // the weather's wind amount, 0..1
    float humidity = 0.0f;   // fog / a grey deck, 0..1: damp air dries slowly
    float temp_c = 15.0f;    // the air's temperature (weather_temperature)
};

struct WeatherSurface {
    float film = 0.0f;
    float dry_air = 0.0f, dry_sun = 0.0f;
    float puddle = 0.0f;
    float runoff = 0.0f;
    float glass = 0.0f;
    float snow = 0.0f;
    float melt = 0.0f;                // snow melting now (snow lost per game hour)
    float hours_since_rain = 100.0f;  // game hours since it last rained (logging, tests)

    // The wetness of a surface of the standard rate (1) in shade (sunlit 0) or in the sun (1):
    // the same rule as weather_surface.glsl wx_wet.
    float wet_at(float rate, float sunlit) const {
        const float D = std::max((dry_air + dry_sun * sunlit) * rate, 0.0f);
        const float x = std::min(D, 1.0f);
        return film * (1.0f - x * x * (3.0f - 2.0f * x));
    }
};

// The air's temperature (C): the season's mean (spring 10, summer 22, autumn 9, winter -4), a day's
// swing of +-5 (warmest at 15:00, less under cloud), cooler in rain; while it snows the air is at
// about -1 (a snow shower in summer is a cold spell: the snow lies, then melts fast).
inline float weather_temperature(const float season_w[4], float hour, float overcast, float rain, float snowfall) {
    const float base = 10.0f * season_w[0] + 22.0f * season_w[1] + 9.0f * season_w[2] - 4.0f * season_w[3];
    const float swing = 5.0f * (1.0f - 0.6f * std::clamp(overcast, 0.0f, 1.0f));
    float t = base + swing * std::cos((hour - 15.0f) / 24.0f * 6.2831853f) - 2.5f * std::clamp(rain, 0.0f, 1.0f);
    const float sf = std::clamp(snowfall * 1.5f, 0.0f, 1.0f);
    return t + (std::min(t, -1.0f) - t) * sf;
}

// One step of `game_s` game seconds.
inline void weather_surface_step(WeatherSurface& s, const WeatherInputs& in, float game_s) {
    const float h = std::max(game_s, 0.0f) / 3600.0f;          // game hours
    if (h <= 0.0f) return;
    auto approach = [h](float& v, float target, float per_hour) { v += (target - v) * (1.0f - std::exp(-h * per_hour)); };
    const float rain = std::clamp(in.rain, 0.0f, 1.0f), sun = std::clamp(in.sun, 0.0f, 1.0f);
    const float wind = std::clamp(in.wind, 0.0f, 1.0f), hum = std::clamp(in.humidity, 0.0f, 1.0f);
    // warmth speeds drying: 20 C x 1, 0 C x 0.4, frost hardly dries at all
    const float tf = std::clamp(0.4f + 0.03f * in.temp_c, 0.1f, 1.6f);

    // ---- snow: builds while it snows below ~1.5 C, melts with warmth and sun ----
    const float cold = std::clamp((1.5f - in.temp_c) / 2.0f, 0.0f, 1.0f);
    s.snow += h * 0.9f * std::clamp(in.snowfall, 0.0f, 1.0f) * cold;
    s.melt = s.snow > 0.0f ?std::max(in.temp_c - 0.5f, 0.0f) * 0.09f + (in.temp_c > -3.0f ? 0.3f * sun : 0.0f) : 0.0f;
    s.snow = std::clamp(s.snow - h * s.melt, 0.0f, 1.0f);
    const bool melting = s.snow > 0.02f && s.melt > 0.05f;

    if (rain > 0.03f) {
        s.hours_since_rain = 0.0f;
        // wet within ~10 game minutes of heavy rain; a drizzle wets less
        s.film = std::max(s.film, 0.0f);
        float f = s.film;
        approach(f, std::min(1.0f, 0.35f + 1.3f * rain), 5.0f * (0.5f + rain));
        s.film = std::max(s.film, f);
        // what had dried is wet again within minutes
        s.dry_air *= std::exp(-h * 14.0f * (0.3f + rain));
        s.dry_sun *= std::exp(-h * 14.0f * (0.3f + rain));
        // puddles fill once the ground is soaked: ~40 game minutes of heavy rain to full
        if (s.film > 0.5f) s.puddle += h * 1.6f * std::pow(rain, 1.5f) * (1.0f - 0.5f * s.puddle);
        approach(s.runoff, s.film * std::clamp((rain - 0.45f) / 0.4f, 0.0f, 1.0f), 20.0f);
        approach(s.glass, std::min(1.0f, 0.3f + rain), 10.0f);
    } else {
        s.hours_since_rain += h;
        // air and wind: calm clear 20 C ~0.2 an hour (5 h in the shade), windy ~0.55;
        // the sun adds ~1.3 an hour at full strength (a sunny road dries in ~40 minutes)
        s.dry_air += h * 0.45f * (0.35f + 0.9f * wind) * tf * (1.0f - 0.6f * hum);
        s.dry_sun += h * 1.3f * sun * tf;
        s.puddle -= h * (0.18f + 0.35f * sun * tf + 0.15f * wind) * (1.0f - 0.5f * hum);
        approach(s.runoff, 0.0f, 15.0f);
        s.glass -= h * (0.15f + 0.45f * sun * tf + 0.2f * wind) * (1.0f - 0.5f * hum);   // (drops outlast the film: ~1.5 h in sun)
        // all dry, even the slowest surface (rate 0.3, shade): the film is gone
        if (s.dry_air * 0.3f > 1.0f || s.film < 0.01f) { s.film = 0.0f; s.dry_air = 0.0f; s.dry_sun = 0.0f; }
    }
    // meltwater wets what the snow lay on
    if (melting) {
        s.film = std::max(s.film, std::min(1.0f, 0.5f + 2.0f * s.melt));
        s.dry_air *= std::exp(-h * 4.0f);
        s.dry_sun *= std::exp(-h * 4.0f);
    }
    s.puddle = std::clamp(s.puddle, 0.0f, 1.0f);
    s.glass = std::clamp(std::max(s.glass, 0.0f), 0.0f, 1.0f);
    s.runoff = std::clamp(s.runoff, 0.0f, 1.0f);
    s.film = std::clamp(s.film, 0.0f, 1.0f);
}

// A CHANGE OF SEASON (2026-12-04, the owner: "changing winter to summer and snow remains").
// The snow lying on the ground (WeatherSurface::snow) has a memory and melts by the warmth in game
// time - after a winter that snowed it lay on for minutes of real time after the season was set
// to summer, and a "Snow" weather type went on snowing in summer. Two rules:
//  * what falls follows the season: in summer the snowfall comes down as rain (spring and autumn
//    keep their snow showers); season_precip.
//  * a season set away from winter takes the snow that lies with it, over the same cross-fade as
//    the rest of the land: SeasonThaw caps the lying snow at its amount when the change began times
//    the share of the change still to go. The cap is lifted once the change is complete (a later
//    snow shower in spring builds snow again).
inline void season_precip(const float season_w[4], float rain, float snowfall, float& rain_out, float& snowfall_out) {
    const float winter = std::clamp(season_w[3], 0.0f, 1.0f), summer = std::clamp(season_w[1], 0.0f, 1.0f);
    rain = std::clamp(rain, 0.0f, 1.0f); snowfall = std::clamp(snowfall, 0.0f, 1.0f);
    rain_out = std::max(rain * (1.0f - winter), 0.6f * snowfall * summer);     // (summer: a grey wet day instead)
    snowfall_out = std::max(snowfall * (1.0f - summer), rain * winter);        // (winter: the rain comes as snow)
}

struct SeasonThaw {
    int   seen = -1;       // the season last seen (-1 = none yet: the first frame sets it, no thaw)
    bool  active = false;
    float snow0 = 0.0f;    // the lying snow when the change began
    float w0 = 0.0f;       // the new season's weight when the change began
};
// Once a frame, after the season weights moved: `want` the season asked for, `w_want` its weight now.
// Returns the cap on the lying snow (1 = none).
inline float season_thaw_step(SeasonThaw& t, int want, float w_want, float snow_now) {
    if (want != t.seen) {
        const bool first = t.seen < 0;
        t.seen = want;
        t.active = !first && want != 3 && snow_now > 0.0f;
        t.snow0 = snow_now; t.w0 = std::clamp(w_want, 0.0f, 0.999f);
    }
    if (!t.active) return 1.0f;
    const float k = std::clamp((w_want - t.w0) / (1.0f - t.w0), 0.0f, 1.0f);   // how far the change has come
    if (k >= 0.999f) { t.active = false; return 0.0f; }
    return t.snow0 * (1.0f - k);
}

// ONE CAR'S OWN WEATHER (jeep.cpp cars_snow_tick for the player's cars, npc_cars_place for the
// traffic): a car carries its wetness and its snow with it. In the open in rain it gets wet within
// minutes; out of the rain it dries by air, wind and - in the open - sun (paint is smooth: x 0.8),
// and driving blows the water off. Snow settles on a car that stands in the open while it snows
// and the air is cold, is blown off by driving, melts at the ground's rate. Under a roof neither
// rain nor snow reaches it: it dries there, slowly. `snow` is absolute (0..1 of a full cover).
struct CarWeatherIn {
    float rain = 0.0f, snowfall = 0.0f, sun = 0.0f, wind = 0.0f, humidity = 0.0f, temp_c = 15.0f;
    float melt_per_h = 0.0f;     // the ground's snow melt now (WeatherSurface::melt)
    float speed = 0.0f;          // m/s
    bool  roofed = false;
};
inline void car_weather_step(float& wet, float& snow, const CarWeatherIn& in, float game_s, float real_dt) {
    const float h = std::max(game_s, 0.0f) / 3600.0f;
    const float rain = in.roofed ? 0.0f : std::clamp(in.rain, 0.0f, 1.0f);
    const float sun = in.roofed ? 0.0f : std::clamp(in.sun, 0.0f, 1.0f);
    const float tf = std::clamp(0.4f + 0.03f * in.temp_c, 0.1f, 1.6f);
    const float blow = std::min(std::abs(in.speed) / 20.0f, 1.0f);           // (72 km/h and more: all of the airflow)
    if (rain > 0.03f) {
        const float tgt = std::min(1.0f, 0.35f + 1.3f * rain);
        if (wet < tgt) wet += (tgt - wet) * (1.0f - std::exp(-h * 5.0f * (0.5f + rain)));
    } else {
        const float dry = 0.8f * (0.45f * (0.35f + 0.9f * std::clamp(in.wind, 0.0f, 1.0f)) * tf * (1.0f - 0.6f * std::clamp(in.humidity, 0.0f, 1.0f)) + 1.3f * sun * tf);
        wet -= h * dry + std::max(real_dt, 0.0f) * blow / 90.0f;              // (driving: off in ~1.5 minutes)
    }
    const float cold = std::clamp((1.5f - in.temp_c) / 2.0f, 0.0f, 1.0f);
    if (!in.roofed && std::abs(in.speed) < 1.0f) snow += h * 0.9f * std::clamp(in.snowfall, 0.0f, 1.0f) * cold;
    snow -= h * std::max(in.melt_per_h, 0.0f) + std::max(real_dt, 0.0f) * std::min(std::abs(in.speed) / 20.0f, 4.0f) / 60.0f;
    wet = std::clamp(wet, 0.0f, 1.0f);
    snow = std::clamp(snow, 0.0f, 1.0f);
}

}  // namespace vibe
