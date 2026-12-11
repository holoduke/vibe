// Gunshots by distance and surroundings (engine/gun_sound.h) and their layers (engine/gunfire_synth.h):
// which layer is heard where, that the blend has no step and no dip, that the hills bring the rolling
// echoes, and that a burst going past gives few pass-bys.
#include "engine/gun_sound.h"
#include "engine/gunfire_synth.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <vector>

namespace gs = vibe::gun_sound;
namespace syn = vibe::gunfire_synth;
using Catch::Approx;

static float power(const gs::Mix& m) { float p = 0.0f; for (float g : m.g) p += g * g; return p; }
static int loudest(const gs::Mix& m) { int k = 0; for (int i = 1; i < gs::kLayers; ++i) if (m.g[i] > m.g[k]) k = i; return k; }

TEST_CASE("a shot's layers follow the distance: close, mid, far", "[gunsfx]") {
    for (float echo : { 0.0f, 1.0f }) {
        CHECK(loudest(gs::layers(5.0f, echo)) == gs::Close);
        CHECK(gs::layers(5.0f, echo).g[gs::Close] == Approx(1.0f));
        CHECK(loudest(gs::layers(80.0f, echo)) == gs::Mid);
        CHECK(gs::layers(80.0f, echo).g[gs::Close] == Approx(0.0f));
        CHECK(gs::layers(400.0f, echo).g[gs::Mid] == Approx(0.0f));
        CHECK(gs::layers(400.0f, echo).g[gs::Close] == Approx(0.0f));
    }
    CHECK(loudest(gs::layers(400.0f, 0.0f)) == gs::FarOpen);
    CHECK(loudest(gs::layers(400.0f, 1.0f)) == gs::FarHills);
}

TEST_CASE("the layers cross-fade at equal power, without a step", "[gunsfx]") {
    for (float echo : { 0.0f, 0.3f, 0.7f, 1.0f }) {
        gs::Mix prev = gs::layers(0.0f, echo);
        for (float d = 0.5f; d < 600.0f; d += 0.5f) {
            const gs::Mix m = gs::layers(d, echo);
            REQUIRE(power(m) == Approx(1.0f).margin(1e-4));
            for (int i = 0; i < gs::kLayers; ++i) REQUIRE(std::fabs(m.g[i] - prev.g[i]) < 0.12f);
            prev = m;
        }
    }
}

TEST_CASE("the surroundings choose the far layer: open land a thump, hills rolling echoes", "[gunsfx]") {
    CHECK(gs::layers(500.0f, 0.0f).g[gs::FarHills] == Approx(0.0f));
    CHECK(gs::layers(500.0f, gs::kEchoFrom).g[gs::FarHills] == Approx(0.0f));
    CHECK(gs::layers(500.0f, gs::kEchoFull).g[gs::FarOpen] == Approx(0.0f));
    const gs::Mix half = gs::layers(500.0f, 0.5f * (gs::kEchoFrom + gs::kEchoFull));
    CHECK(half.g[gs::FarOpen] > 0.5f);
    CHECK(half.g[gs::FarHills] > 0.5f);
    // any one closed measure is enough: a valley, a street, hills far round
    CHECK(gs::echo_amount(0.0f, 0.0f, 0.0f) == Approx(0.0f));
    CHECK(gs::echo_amount(0.0f, 0.0f, 0.8f) == Approx(0.8f));
    CHECK(gs::echo_amount(0.0f, 0.6f, 0.0f) > gs::kEchoFull);
    CHECK(gs::echo_amount(1.0f, 1.0f, 1.0f) == Approx(1.0f));
}

TEST_CASE("the hills measure: flat land is open, a valley is closed", "[gunsfx]") {
    auto flat = [](float, float) { return 20.0f; };
    auto valley = [](float x, float) { return 20.0f + 0.25f * std::fabs(x); };             // slopes of 14 degrees each side
    auto rolling = [](float x, float z) { return 40.0f + 25.0f * std::sin(x / 180.0f) * std::cos(z / 220.0f); };
    auto sea = [](float, float) { return -30.0f; };
    CHECK(gs::hills_measure(0.0f, 21.7f, 0.0f, 0.0f, flat) == Approx(0.0f));
    CHECK(gs::hills_measure(0.0f, 21.7f, 0.0f, 0.0f, sea) == Approx(0.0f));            // (the sea is flat: never under the water)
    CHECK(gs::hills_measure(0.0f, 21.7f, 0.0f, 0.0f, valley) > gs::kEchoFull);
    const float r = gs::hills_measure(0.0f, 41.7f, 0.0f, 0.0f, rolling);
    CHECK(r > 0.05f);
    CHECK(r < 1.0f);
}

TEST_CASE("a shot's level and tone fall with the distance; far beyond hearing it is not played", "[gunsfx]") {
    float prev = gs::level(0.0f);
    CHECK(prev == Approx(1.0f));
    for (float d = 1.0f; d < gs::kHearM + 50.0f; d += 1.0f) {
        const float l = gs::level(d);
        REQUIRE(l <= prev + 1e-6f);
        prev = l;
    }
    CHECK(20.0f * std::log10(gs::level(400.0f)) == Approx(-11.1f).margin(1.0f));
    CHECK(gs::level(gs::kHearM) == Approx(0.0f).margin(1e-6));
    CHECK(gs::air_cutoff_hz(0.0f) == Approx(gs::kAirTopHz));
    CHECK(gs::air_cutoff_hz(400.0f) < 9000.0f);
    CHECK(gs::air_cutoff_hz(5000.0f) == Approx(gs::kAirMinHz));
    CHECK(gs::delay_s(343.0f) == Approx(1.0f));
}

TEST_CASE("a bullet passes the listener in exactly one step of its flight", "[gunsfx]") {
    const glm::vec3 ear(0.0f, 1.7f, 0.0f), muzzle(-200.0f, 1.7f, 2.5f);
    const glm::vec3 dir = glm::normalize(glm::vec3(1.0f, 0.0f, 0.0f));
    int found = 0; float miss_at = -1.0f;
    for (int s = 0; s < 10; ++s) {                       // steps of 80 m (4800 m/s at 60 frames a second)
        const glm::vec3 a = muzzle + dir * (80.0f * float(s)), b = muzzle + dir * (80.0f * float(s + 1));
        float t, miss;
        if (gs::closest(a, b, ear, t, miss)) { ++found; miss_at = miss; }
    }
    CHECK(found == 1);
    CHECK(miss_at == Approx(2.5f).margin(1e-3));
    CHECK(gs::pass_heard(2.5f, 200.0f));
    CHECK_FALSE(gs::pass_heard(gs::kPassRadiusM + 0.1f, 200.0f));     // too far off
    CHECK_FALSE(gs::pass_heard(0.2f, 200.0f));                        // a hit
    CHECK_FALSE(gs::pass_heard(1.0f, 2.0f));                          // the shooter's own ear
    CHECK(gs::pass_level(1.0f) > gs::pass_level(3.5f));
    CHECK(gs::pass_level(0.5f) <= gs::kPassLevel);
}

TEST_CASE("a burst going past gives a pass-by now and then, not one a round", "[gunsfx]") {
    gs::PassGate gate;
    int heard = 0;
    for (int i = 0; i < 11; ++i) heard += gate.allow(double(i) / 11.0) ? 1 : 0;     // one second at 11 rounds a second
    CHECK(heard == 3);
    CHECK_FALSE(gate.allow(10.0 / 11.0 + 0.1));
    CHECK(gate.allow(10.0 / 11.0 + gs::kPassGapS + 0.01));
}

TEST_CASE("the layers as made: lengths, ceiling, a close crack, far tails", "[gunsfx]") {
    size_t n = 0; const syn::File* f = syn::files(n);
    REQUIRE(n == 21);
    auto rms = [](const std::vector<int16_t>& p, float t0, float t1) {
        const size_t a = syn::idx(t0), b = (std::min)(syn::idx(t1), p.size());
        double e = 0.0; for (size_t i = a; i < b; ++i) e += double(p[i]) * double(p[i]);
        return b > a ? float(std::sqrt(e / double(b - a)) / 32767.0) : 0.0f;
    };
    auto peak = [](const std::vector<int16_t>& p) { int m = 0; for (int16_t x : p) m = (std::max)(m, std::abs(int(x))); return float(m) / 32767.0f; };
    const auto close = syn::rifle_close(0), open = syn::far_open(0), hills = syn::far_hills(0), pass = syn::passby(0);
    CHECK(close.size() == syn::idx(0.9f));
    CHECK(hills.size() == syn::idx(4.8f));
    for (const auto* p : { &close, &open, &hills, &pass }) { CHECK(peak(*p) <= 0.95f); CHECK(peak(*p) > 0.3f); }
    // close: all in the first tenth of a second, a short tail after it
    CHECK(rms(close, 0.0f, 0.05f) > 6.0f * rms(close, 0.3f, 0.6f));
    // far in the open: little after it; among hills: echoes still rolling seconds later
    CHECK(rms(hills, 1.5f, 3.0f) > 4.0f * rms(open, 0.7f, 1.1f));
    CHECK(rms(hills, 1.5f, 3.0f) > 0.1f * rms(hills, 0.0f, 0.3f));
}

// Not run with the others: writes the layers again under assets/sounds/weapons/ (run from the project root:
// build/tests/vibe_tests.exe "[.gunsfx_make]") and prints each one's peak, loudness and tail.
TEST_CASE("make the gunshot files again", "[.gunsfx_make]") {
    REQUIRE(syn::make_missing(true) == 21);
    size_t n = 0; const syn::File* f = syn::files(n);
    for (size_t i = 0; i < n; ++i) {
        const auto p = f[i].make(f[i].v);
        auto rms = [&](float t0, float t1) {
            const size_t a = (std::min)(syn::idx(t0), p.size()), b = (std::min)(syn::idx(t1), p.size());
            double e = 0.0; for (size_t k = a; k < b; ++k) e += double(p[k]) * double(p[k]);
            return b > a ? 20.0 * std::log10(std::sqrt(e / double(b - a)) / 32767.0 + 1e-9) : -200.0;
        };
        int pk = 0; for (int16_t x : p) pk = (std::max)(pk, std::abs(int(x)));
        std::printf("%-20s %.2f s  peak %5.1f dB  rms 0-50ms %6.1f  50-300ms %6.1f  0.3-1s %6.1f  1-2s %6.1f  2-4s %6.1f\n", f[i].name,
                    double(p.size()) / syn::kRate, 20.0 * std::log10(pk / 32767.0), rms(0.0f, 0.05f), rms(0.05f, 0.3f), rms(0.3f, 1.0f), rms(1.0f, 2.0f), rms(2.0f, 4.0f));
    }
}

TEST_CASE("a hill or a building between takes only so much of a shot", "[gunsfx]") {
    CHECK(gs::occ_gain(1.0f) == Approx(1.0f));
    CHECK(gs::occ_gain(0.6f) == Approx(0.6f));
    CHECK(gs::occ_gain(0.05f) == Approx(gs::kOccFloor));
    CHECK(gs::occ_cutoff_hz(20000.0f) == Approx(20000.0f));
    CHECK(gs::occ_cutoff_hz(300.0f) == Approx(gs::kOccMinHz));
}
