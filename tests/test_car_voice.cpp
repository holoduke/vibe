// The driven car's voice (engine/car_voice.h) and the road under it (engine/road_synth.h): the rules
// that tell its live engine what to do - start, stop, idle, shifts, limiter, over-run, turbo - and
// what the cabin and the ground do to the sound. Tag [carsnd].
#include "engine/car_voice.h"
#include "engine/road_synth.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

namespace cv = vibe::car_voice;

namespace {
cv::Kind sporty() { cv::Kind k; k.idle_rpm = 900.0f; k.max_rpm = 7000.0f; k.shift_time = 0.25f; k.pops = 0.9f; return k; }
cv::In at(float rpm, float pedal, int gear, bool on = true) { cv::In i; i.dt = 1.0f / 60.0f; i.on = on; i.rpm = rpm; i.pedal = pedal; i.gear = gear; return i; }
float rms(const std::vector<float>& v, size_t from = 0) { double s = 0.0; for (size_t i = from; i < v.size(); ++i) s += double(v[i]) * v[i]; return float(std::sqrt(s / double(v.size() - from))); }
}

TEST_CASE("the engine is started by its starter, catches and settles to its idle", "[carsnd]") {
    cv::OwnEngine e;
    const cv::Kind k = sporty();
    cv::Out o = e.step(k, at(900.0f, 0.0f, 0, false));
    REQUIRE_FALSE(o.audible);                                   // (nobody at the wheel: silent)
    o = e.step(k, at(900.0f, 0.0f, 0));
    REQUIRE(e.phase() == cv::OwnEngine::Cranking);
    // cranking: no spark, the starter whines, the crank at about 200 rpm
    float t = 0.0f, top = 0.0f;
    while (e.phase() == cv::OwnEngine::Cranking && t < 2.0f) { o = e.step(k, at(900.0f, 0.0f, 0)); t += 1.0f / 60.0f; if (e.phase() == cv::OwnEngine::Cranking) { REQUIRE_FALSE(o.spark); REQUIRE(o.rpm < 260.0f); REQUIRE(o.rpm > 150.0f); } }
    REQUIRE(t >= cv::kCrankS - 0.05f);
    REQUIRE(t < cv::kCrankS + 0.1f);
    // the catch: spark on, a flare over the idle, then the idle
    while (e.phase() == cv::OwnEngine::Catching) { o = e.step(k, at(900.0f, 0.0f, 0)); REQUIRE(o.spark); top = std::max(top, o.rpm); }
    REQUIRE(top > 1.4f * k.idle_rpm);
    REQUIRE(top < 1.7f * k.idle_rpm);
    for (int i = 0; i < 120; ++i) o = e.step(k, at(900.0f, 0.0f, 0));
    REQUIRE(e.phase() == cv::OwnEngine::Running);
    REQUIRE(std::abs(o.rpm - 900.0f) < 0.03f * 900.0f);       // (the idle, wandering a little)
}

TEST_CASE("the idle wanders a little and only at idle", "[carsnd]") {
    cv::OwnEngine e; e.run_now();
    const cv::Kind k = sporty();
    float lo = 1e9f, hi = 0.0f;
    for (int i = 0; i < 600; ++i) { const cv::Out o = e.step(k, at(900.0f, 0.0f, 0)); lo = std::min(lo, o.rpm); hi = std::max(hi, o.rpm); }
    REQUIRE(hi - lo > 0.005f * 900.0f);                         // it moves
    REQUIRE(lo > 900.0f * (1.0f - cv::kWander - 0.001f));     // ... within +-2.5 %
    REQUIRE(hi < 900.0f * (1.0f + cv::kWander + 0.001f));
    for (int i = 0; i < 60; ++i) { const cv::Out o = e.step(k, at(3000.0f, 0.5f, 1)); REQUIRE(o.rpm == 3000.0f); }     // (on the road: the physics' rpm exactly)
}

TEST_CASE("switched off it runs down to nothing in about a second, then is silent", "[carsnd]") {
    cv::OwnEngine e; e.run_now();
    const cv::Kind k = sporty();
    cv::Out o = e.step(k, at(2500.0f, 0.0f, 1));
    float t = 0.0f, prev = 3000.0f;
    o = e.step(k, at(2500.0f, 0.0f, 1, false));
    REQUIRE(e.phase() == cv::OwnEngine::Stopping);
    while (o.audible && t < 5.0f) {
        REQUIRE_FALSE(o.spark);
        REQUIRE(o.rpm <= prev * 1.2f + 1.0f);
        prev = o.rpm;
        o = e.step(k, at(2500.0f, 0.0f, 1, false)); t += 1.0f / 60.0f;
    }
    REQUIRE_FALSE(o.audible);
    REQUIRE(t > 0.7f); REQUIRE(t < 2.0f);
    REQUIRE(e.phase() == cv::OwnEngine::Off);
}

TEST_CASE("a change up takes the throttle off and cuts the spark with the pedal down; a change down blips", "[carsnd]") {
    cv::OwnEngine e; e.run_now();
    const cv::Kind k = sporty();
    for (int i = 0; i < 10; ++i) e.step(k, at(6000.0f, 1.0f, 1));
    int cut = 0, lifted = 0, frames = 0;
    for (int i = 0; i < 30; ++i) {
        const cv::Out o = e.step(k, at(4200.0f, 1.0f, 2));
        if (!o.spark) ++cut;
        if (o.throttle < 0.5f) ++lifted;
        ++frames;
    }
    const float frame = 1.0f / 60.0f;
    REQUIRE(float(cut) * frame > 0.05f);                        // (the first third of 0.25 s)
    REQUIRE(float(cut) * frame < 0.12f);
    REQUIRE(float(lifted) * frame > 0.10f);
    REQUIRE(float(lifted) * frame < 0.25f);
    // easy (pedal half): lift, but no cut
    cv::OwnEngine e2; e2.run_now();
    for (int i = 0; i < 10; ++i) e2.step(k, at(3000.0f, 0.4f, 1));
    for (int i = 0; i < 30; ++i) REQUIRE(e2.step(k, at(2000.0f, 0.4f, 2)).spark);
    // down: the throttle blipped open with the foot off
    float blip = 0.0f;
    for (int i = 0; i < 20; ++i) blip = std::max(blip, e2.step(k, at(2500.0f, 0.0f, 1)).throttle);
    REQUIRE(blip > 0.5f);
}

TEST_CASE("the limiter bounces only with the pedal down at the top", "[carsnd]") {
    cv::OwnEngine e; e.run_now();
    const cv::Kind k = sporty();
    REQUIRE_FALSE(e.step(k, at(6000.0f, 1.0f, 1)).limiter);
    REQUIRE(e.step(k, at(6900.0f, 1.0f, 1)).limiter);
    REQUIRE(e.step(k, at(6800.0f, 1.0f, 1)).limiter);          // (hysteresis)
    REQUIRE_FALSE(e.step(k, at(6900.0f, 0.2f, 1)).limiter);
}

TEST_CASE("pops follow a lift at high revs, never at low revs, and not from a diesel", "[carsnd]") {
    const cv::Kind k = sporty();
    cv::OwnEngine e; e.run_now();
    for (int i = 0; i < 20; ++i) e.step(k, at(6000.0f, 1.0f, 2));
    float most = 0.0f; int frames = 0;
    for (int i = 0; i < 180; ++i) { const float p = e.step(k, at(6000.0f - 15.0f * float(i), 0.0f, 2)).pops; most = std::max(most, p); if (p > 0.05f) ++frames; }
    REQUIRE(most > 0.4f);
    REQUIRE(float(frames) / 60.0f < cv::kOverrunS + 0.1f);
    cv::OwnEngine low; low.run_now();
    for (int i = 0; i < 20; ++i) low.step(k, at(2000.0f, 1.0f, 2));
    for (int i = 0; i < 60; ++i) REQUIRE(low.step(k, at(2000.0f, 0.0f, 2)).pops == 0.0f);
    const cv::Kind diesel = cv::kind_of("bus", 600.0f, 2800.0f, 0.4f);
    REQUIRE(diesel.pops == 0.0f);
    REQUIRE(diesel.turbo);
    REQUIRE_FALSE(cv::kind_of("muscle", 700.0f, 6000.0f, 0.3f).turbo);
}

TEST_CASE("a turbo spools with load, and a lift with boost up blows off; no turbo, no boost", "[carsnd]") {
    cv::Kind k = cv::kind_of("truck", 600.0f, 3000.0f, 0.4f);
    cv::OwnEngine e; e.run_now();
    float b = 0.0f;
    for (int i = 0; i < 120; ++i) b = e.step(k, at(2600.0f, 1.0f, 2)).boost;
    REQUIRE(b > 0.7f);
    const cv::Out o = e.step(k, at(2600.0f, 0.0f, 2));
    REQUIRE(o.blowoff == 1u);
    cv::OwnEngine n; n.run_now();
    const cv::Kind na = sporty();
    for (int i = 0; i < 120; ++i) REQUIRE(n.step(na, at(6000.0f, 1.0f, 2)).boost == 0.0f);
}

TEST_CASE("from the seat the exhaust is dull and the boom is there; outside it is bright", "[carsnd]") {
    // a buzzy exhaust (200 Hz pulses with their overtones) and an intake hum: the share over 2 kHz, outside and in
    const float sr = 44100.0f;
    auto run = [&](float cabin) {
        cv::CabinShaper c; c.prepare(sr); c.c = cabin;
        vibe::car_voice::Biquad hp, hp2; hp.high(2000.0f, 0.707f, sr); hp2.high(2000.0f, 0.707f, sr);
        std::vector<float> all, high;
        for (int i = 0; i < 44100; ++i) {
            const float t = float(i) / sr;
            const float ex = std::fmod(t * 200.0f, 1.0f) < 0.1f ? 0.5f : -0.05f;
            const float v = c.run(ex, 0.1f * std::sin(6.2831853f * 90.0f * t), cabin, 0.0f);
            all.push_back(v); high.push_back(hp2.run(hp.run(v)));
        }
        return std::make_pair(rms(all, 4410), rms(high, 4410));
    };
    const auto out = run(0.0f), in = run(1.0f);
    REQUIRE(in.second / in.first < 0.25f * (out.second / out.first));       // (the highs: a quarter of their share at most)
    REQUIRE(in.first > 0.3f * out.first);                                    // (not silent)
}

TEST_CASE("the road: gravel is rougher than asphalt, a wet road hisses, the cabin is duller", "[carsnd]") {
    auto take = [](float road, float dirt, float wet, float cabin) {
        auto* r = new vibe::RoadSynth();
        r->roll.store(0.6f); r->wind.store(0.4f); r->wet.store(wet); r->cabin.store(cabin);
        r->surf[vibe::RoadSynth::Road].store(road); r->surf[vibe::RoadSynth::Dirt].store(dirt);
        std::vector<float> v(44100 * 2);
        r->read(v.data(), v.size());
        vibe::car_voice::Biquad hp; hp.band(3500.0f, 0.7f, 44100.0f);
        std::vector<float> h(v.size());
        for (size_t i = 0; i < v.size(); ++i) h[i] = hp.run(v[i]);
        const float a = rms(v, 22050), b = rms(h, 22050);
        delete r;
        return std::make_pair(a, b);
    };
    const auto asphalt = take(1.0f, 0.0f, 0.0f, 0.0f), gravel = take(0.0f, 1.0f, 0.0f, 0.0f), wet = take(1.0f, 0.0f, 1.0f, 0.0f), seat = take(1.0f, 0.0f, 0.0f, 1.0f);
    REQUIRE(gravel.first > 1.5f * asphalt.first);
    REQUIRE(wet.second > 1.5f * asphalt.second);
    REQUIRE(seat.second < 0.5f * asphalt.second);
    REQUIRE(asphalt.first > 0.0f);
}
