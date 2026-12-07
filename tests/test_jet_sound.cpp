// A jet's engine as it sounds (engine/jet_synth.h) and how far it carries by its power and on the
// ground (engine/jet_roar.h power_db, ground_db, heard_dbfs, spool_step) - 2026-12-07.
#include "engine/jet_roar.h"
#include "engine/jet_synth.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cmath>
#include <vector>

namespace jr = vibe::jet_roar;
namespace jl = vibe::jet_layers;
using Catch::Approx;

namespace {
float heard_on_ground(float d, float n1, float ab) { const float h = jr::heard_dbfs(d, n1, ab, 2.0f, 1.7f); return jr::audible(h) > 0.0f ? h : -200.0f; }
double rms_db(const std::vector<float>& x, size_t from = 0) { double e = 0.0; for (size_t i = from; i < x.size(); ++i) e += double(x[i]) * x[i]; return 10.0 * std::log10(e / double(x.size() - from) + 1e-30); }
}

TEST_CASE("an idling jet on the ground: loud near, faint at 600 m, gone past ~1 km", "[sound][jet]") {
    const float wind = -34.0f;
    REQUIRE(heard_on_ground(100.0f, jr::kIdleN1, 0.0f) > wind + 5.0f);             // 100 m: well over the wind
    REQUIRE(heard_on_ground(200.0f, jr::kIdleN1, 0.0f) > wind - 3.0f);             // 200 m: about the wind
    REQUIRE(heard_on_ground(600.0f, jr::kIdleN1, 0.0f) < -48.0f);                  // 600 m: faint
    REQUIRE(heard_on_ground(600.0f, jr::kIdleN1, 0.0f) > jr::kCutDbfs);            // ... but there
    REQUIRE(jr::level_factor(1200.0f, jr::kIdleN1, 0.0f, 2.0f, 1.7f) == 0.0f);     // 1.2 km: nothing
    REQUIRE(jr::level_factor(1000.0f, jr::kIdleN1, 0.0f, 2.0f, 1.7f) < 0.25f);     // 1 km: almost nothing
}

TEST_CASE("power and height carry a jet further", "[sound][jet]") {
    // full power with the burner on the ground carries several times as far as idle ...
    REQUIRE(jr::level_factor(3000.0f, 1.0f, 1.0f, 2.0f, 1.7f) > 0.0f);
    REQUIRE(jr::level_factor(5000.0f, 1.0f, 1.0f, 2.0f, 1.7f) == 0.0f);
    // ... and in the air at patrol power it is the old curve, to the roar's 9 km
    for (float d : { 300.0f, 1000.0f, 5000.0f })
        REQUIRE(jr::heard_dbfs(d, jr::kRefN1, 0.0f, 300.0f, 1.7f) == Approx(jr::target_dbfs(d)).margin(0.01));
    REQUIRE(jr::level_factor(8000.0f, jr::kRefN1, 0.0f, 1000.0f, 1.7f) > 0.0f);
    REQUIRE(jr::power_db(jr::kIdleN1, 0.0f) == Approx(-16.8f).margin(0.2));
    REQUIRE(jr::power_db(1.0f, 1.0f) == Approx(2.9f + jr::kBurnerDb).margin(0.2));
    // the ground's share goes as the path rises, smoothly
    float prev = jr::ground_db(800.0f, 0.0f, 1.7f);
    for (float h = 1.0f; h < 100.0f; h += 1.0f) { const float g = jr::ground_db(800.0f, h, 1.7f); REQUIRE(g <= prev); REQUIRE(prev - g < 1.0f); prev = g; }
    REQUIRE(prev == 0.0f);
    // no step anywhere in the distance
    float pl = jr::level_factor(10.0f, 0.3f, 0.0f, 2.0f, 1.7f);
    for (float d = 11.0f; d < 3000.0f; d += 1.0f) { const float l = jr::level_factor(d, 0.3f, 0.0f, 2.0f, 1.7f); REQUIRE(std::fabs(l - pl) < 0.01f); pl = l; }
}

TEST_CASE("a jet on the ground is never the recordings' roar", "[sound][jet]") {
    REQUIRE(jr::roar_share(2.0f, 3000.0f) == 0.0f);
    REQUIRE(jr::roar_share(60.0f, 3000.0f) == Approx(1.0f));
}

TEST_CASE("the spool: slow up, slower run-down, no overshoot", "[sound][jet]") {
    float n = jr::kIdleN1;
    float t = 0.0f;
    while (n < 0.95f * 1.0f + 0.05f * jr::kIdleN1 && t < 20.0f) { n = jr::spool_step(n, 1.0f, 1.0f / 60.0f); t += 1.0f / 60.0f; }
    REQUIRE(t > 3.0f); REQUIRE(t < 5.0f);                   // idle -> 95 %: ~4 s
    float down = 1.0f; for (int i = 0; i < 60 * 3; ++i) down = jr::spool_step(down, jr::kIdleN1, 1.0f / 60.0f);
    REQUIRE(down > jr::kIdleN1); REQUIRE(down < 0.3f);       // back to near idle in 3 s
    float off = jr::kIdleN1; for (int i = 0; i < 60 * 12; ++i) off = jr::spool_step(off, 0.0f, 1.0f / 60.0f);
    REQUIRE(off < 0.01f);                                    // shut down: run down in ~10 s
}

TEST_CASE("directivity: the inlet forward, the exhaust aft", "[sound][jet]") {
    REQUIRE(jl::inlet_db(1.0f) == 0.0f);
    REQUIRE(jl::inlet_db(-1.0f) == Approx(-12.0f));
    REQUIRE(jl::exhaust_db(std::cos(140.0f / 57.2957795f)) == Approx(0.0f).margin(0.05));
    REQUIRE(jl::exhaust_db(1.0f) == Approx(-14.0f));
    REQUIRE(jl::exhaust_db(0.0f) == Approx(-8.0f).margin(0.05));
    float prev = jl::exhaust_db(1.0f);
    for (float deg = 1.0f; deg <= 180.0f; deg += 1.0f) {
        const float db = jl::exhaust_db(std::cos(deg / 57.2957795f));
        REQUIRE(std::fabs(db - prev) < 0.2f);
        prev = db;
    }
}

TEST_CASE("the synthesiser: the same RMS from the side at every power, its layers by the power", "[sound][jet]") {
    for (float n1 : { 0.22f, 0.5f, 0.8f, 1.0f }) {
        vibe::JetSynth s(3u);
        s.want = n1; s.aim = 0.0f; s.burner = n1 >= 1.0f ? 1.0f : 0.0f;
        std::vector<float> buf(size_t(vibe::JetSynth::kRate) * 3);
        s.read(buf.data(), buf.size());
        const double db = rms_db(buf, size_t(vibe::JetSynth::kRate)) - 20.0 * std::log10(double(vibe::JetSynth::kOut));
        INFO("N1 " << n1 << ": " << db << " dB of kOut");
        REQUIRE(std::fabs(db) < 1.5);
        float peak = 0.0f; for (float x : buf) peak = std::max(peak, std::fabs(x));
        REQUIRE(peak < 0.5f);
        REQUIRE(s.now.load() == Approx(n1).margin(0.01));
    }
    // idle is mostly the whine, full power mostly the roar
    const jl::Weights idle = jl::weights(jr::kIdleN1, 0.0f), full = jl::weights(1.0f, 0.0f);
    REQUIRE(idle.w[jl::Whine] > idle.w[jl::Roar] * 3.0f);
    REQUIRE(full.w[jl::Roar] > full.w[jl::Whine] * 3.0f);
    REQUIRE(idle.w[jl::Buzz] == 0.0f); REQUIRE(full.w[jl::Buzz] > 0.4f);
    REQUIRE(jl::weights(1.0f, 1.0f).w[jl::Burner] > 1.0f);
    // a stopped engine is silent
    vibe::JetSynth off(4u);
    std::vector<float> b(4410);
    off.read(b.data(), b.size());
    for (float x : b) REQUIRE(x == 0.0f);
}

TEST_CASE("the direction's whole effect on the level", "[sound][jet]") {
    REQUIRE(jl::aim_db(0.5f, 0.0f, 0.0f) == Approx(0.0f).margin(0.01));           // from the side: the reference
    REQUIRE(jl::aim_db(jr::kIdleN1, 0.0f, 1.0f) > 2.0f);                            // idle: the whine is loudest in front
    REQUIRE(jl::aim_db(1.0f, 1.0f, std::cos(140.0f / 57.2957795f)) > 3.5f);         // full power: the exhaust's quarter
    REQUIRE(jl::aim_db(1.0f, 1.0f, 1.0f) < 0.0f);
    // ... and where a jet stops being heard follows it: behind an idling jet it ends sooner than in front
    REQUIRE(jr::level_factor(900.0f, jr::kIdleN1, 0.0f, 2.0f, 1.7f, jl::aim_db(jr::kIdleN1, 0.0f, -1.0f))
            < jr::level_factor(900.0f, jr::kIdleN1, 0.0f, 2.0f, 1.7f, jl::aim_db(jr::kIdleN1, 0.0f, 1.0f)));
}
