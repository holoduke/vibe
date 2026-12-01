// Jets heard from afar (engine/jet_roar.h): the layer share has no step, the moment a sound left
// is found in a track, the ground's reflection, and the roar loop joins without a click.
#include "engine/jet_roar.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cmath>
#include <vector>

namespace jr = vibe::jet_roar;
using Catch::Approx;

TEST_CASE("a jet's share of the roar: low and close the engine, high or far the roar, no step", "[sound][jet]") {
    REQUIRE(jr::roar_share(100.0f, 200.0f) == 0.0f);          // low and close
    REQUIRE(jr::roar_share(400.0f, 450.0f) == Approx(1.0f));   // high, overhead
    REQUIRE(jr::roar_share(50.0f, 2000.0f) == Approx(1.0f));   // low, far off
    REQUIRE(jr::roar_share(2000.0f, 30.0f) == 0.0f);           // high, but the listener flies beside it
    float prev = jr::roar_share(120.0f, 0.0f);
    for (float d = 1.0f; d < 3000.0f; d += 1.0f) {
        const float s = jr::roar_share(120.0f, d);
        REQUIRE(s >= prev);
        REQUIRE(s - prev < 0.01f);
        prev = s;
    }
    for (float s = 0.0f; s <= 1.0f; s += 0.05f) {               // equal power
        const jr::Mix m = jr::mix_of(s);
        REQUIRE(m.synth * m.synth + m.roar * m.roar == Approx(1.0f));
    }
}

TEST_CASE("the sound heard now left from where the jet was", "[sound][jet]") {
    jr::Track t;
    const glm::vec3 v(200.0f, 0.0f, 0.0f), ear(0.0f, 0.0f, 0.0f);
    // straight east at 200 m/s, 1000 m up, passing over the ear at t = 10 s
    for (int i = 0; i <= 300; ++i) {
        const double time = i * 0.05;
        t.push(time, glm::vec3(float(time - 10.0) * 200.0f, 1000.0f, 0.0f), v);
    }
    glm::vec3 p, vv; float tau;
    REQUIRE(t.heard(15.0, ear, p, vv, tau));
    // the found point is as far as sound goes in tau
    REQUIRE(glm::length(p - ear) == Approx(tau * vibe::sound_space::kSpeedOfSound).epsilon(0.002));
    REQUIRE(p.x < 1000.0f);                                    // behind where the jet is now (x = 1000)
    REQUIRE(tau > 2.9f);
    // the straight-line answer agrees for a straight track
    const float tau2 = jr::delay_straight(glm::vec3(1000.0f, 1000.0f, 0.0f), v, ear);
    REQUIRE(tau2 == Approx(tau).epsilon(0.002));
}

TEST_CASE("a jet's physical level against the wind (-34 dBFS), the knee, the duck", "[sound][jet]") {
    const float wind = -34.0f;
    REQUIRE(jr::target_dbfs(300.0f) - wind > 15.0f);           // 300 m: 15 - 20 dB over the wind
    REQUIRE(jr::target_dbfs(300.0f) - wind < 20.0f);
    REQUIRE(jr::target_dbfs(1000.0f) >= wind);                 // 1 km: level with it or over it
    REQUIRE(wind - jr::target_dbfs(5000.0f) > 10.0f);          // 5 km: 10 - 15 dB under it
    REQUIRE(wind - jr::target_dbfs(5000.0f) < 15.0f);
    float prev = jr::knee_db(-40.0f);
    for (float db = -39.9f; db < 20.0f; db += 0.1f) {          // the knee: rises, never steps, never over -16
        const float k = jr::knee_db(db);
        REQUIRE(k >= prev);
        REQUIRE(k - prev < 0.11f);
        REQUIRE(k <= jr::kKneeDbfs + jr::kKneeRangeDb);
        prev = k;
    }
    // overhead at 50 m, four of them: under -16 dBFS RMS together
    REQUIRE(jr::knee_db(jr::target_dbfs(50.0f) + 6.0f) <= -16.0f);
    REQUIRE(jr::group_knee(-30.0f) == Approx(1.0f));
    REQUIRE(jr::group_knee(0.0f) < 0.3f);
    // the layer's level puts it on the curve: level x ref/d x air x rms = the curve
    for (float d : { 300.0f, 1000.0f, 5000.0f }) {
        const float heard = jr::layer_level(0.05f) * jr::kRef / d * std::pow(10.0f, -jr::kAirDbPerM * d / 20.0f) * 0.05f;
        REQUIRE(20.0f * std::log10(heard) == Approx(jr::target_dbfs(d)).margin(0.05));
    }
    REQUIRE(jr::duck_db(-40.0f) == 0.0f);
    REQUIRE(jr::duck_db(-10.0f) == Approx(-6.0f));
}

TEST_CASE("the ground's reflection", "[sound][jet]") {
    REQUIRE(jr::reflect_delay_s(0.0f, 500.0f, 1.7f) == Approx(2.0f * 1.7f / vibe::sound_space::kSpeedOfSound).epsilon(0.01));
    REQUIRE(jr::reflect_delay_s(5000.0f, 300.0f, 1.7f) < 0.001f);      // grazing: almost no delay
    REQUIRE(jr::reflect_gain(1.7f) == Approx(jr::kGroundR));
    REQUIRE(jr::reflect_gain(30.0f) == 0.0f);
}

TEST_CASE("the roar loop is level and loops without a click", "[sound][jet]") {
    const int rate = 8000;
    std::vector<std::vector<float>> clips;
    for (int c = 0; c < 2; ++c) {
        std::vector<float> pcm(size_t(15 * rate));
        uint32_t r = 1234u + uint32_t(c);
        for (size_t i = 0; i < pcm.size(); ++i) {
            r = r * 1664525u + 1013904223u;
            const float n = float(int32_t(r)) * (1.0f / 2147483648.0f);
            pcm[i] = n * 0.5f * std::exp(-float(i) / float(rate) / 12.0f);      // a pass dying away
        }
        clips.push_back(pcm);
    }
    jr::RoarLoopInfo info;
    const std::vector<float> loop = jr::build_roar_loop(clips, { 3.0f, 3.0f }, rate, &info);
    REQUIRE(info.parts == 2);
    REQUIRE(info.seconds > 15.0f);
    REQUIRE(info.rms == Approx(jr::kLoopRms).epsilon(0.15));
    // its level, second by second, does not swell or sink by more than 3 dB
    for (size_t s = 0; s + size_t(rate) <= loop.size(); s += size_t(rate)) {
        double e = 0.0;
        for (size_t i = 0; i < size_t(rate); ++i) e += double(loop[s + i]) * loop[s + i];
        const double db = 10.0 * std::log10(e / rate / (double(jr::kLoopRms) * jr::kLoopRms));
        REQUIRE(std::fabs(db) < 3.0);
    }
}
