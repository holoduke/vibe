// How a placed car's body leans and nods on its springs (npc/car_body.h).
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "npc/car_body.h"
#include "npc/car_handling.h"

using namespace vibe::npc;

namespace {
BodyTune tune_of(const char* kind, float mass, float track, float wheelbase, float wheel_r) {
    const CarHandling* h = car_handling(kind);
    REQUIRE(h != nullptr);
    return body_tune(h->spring_hz, h->damping, h->com_height, h->antiroll, mass, track, wheelbase, wheel_r);
}
}  // namespace

TEST_CASE("car body: a lorry leans and nods far more than a saloon, a sports car least", "[body]") {
    const BodyTune saloon = tune_of("saloon", 1450.0f, 1.56f, 2.80f, 0.33f);
    const BodyTune sports = tune_of("sportscar", 1380.0f, 1.62f, 2.65f, 0.34f);
    const BodyTune tipper = tune_of("tipper", 7500.0f, 1.95f, 3.60f, 0.54f);
    INFO("lean per m/s2: sports " << sports.roll_per_a << ", saloon " << saloon.roll_per_a << ", tipper " << tipper.roll_per_a
         << "; dive per m/s2: " << sports.pitch_per_a << ", " << saloon.pitch_per_a << ", " << tipper.pitch_per_a);
    CHECK(tipper.roll_per_a > 2.0f * saloon.roll_per_a);
    CHECK(saloon.roll_per_a > 1.5f * sports.roll_per_a);
    CHECK(tipper.pitch_per_a > 1.8f * saloon.pitch_per_a);
    CHECK(tipper.roll_hz < saloon.roll_hz);            // and slower
    // a saloon in a bend at half a g: three to six degrees, as a road car does
    CHECK(saloon.roll_per_a * 4.9f > 0.025f);
    CHECK(saloon.roll_per_a * 4.9f < 0.105f);
}

TEST_CASE("car body: into a bend it leans out and settles; braking it dives, and nods back when it has stopped", "[body]") {
    const BodyTune t = tune_of("tipper", 7500.0f, 1.95f, 3.60f, 0.54f);
    BodySway s;
    const float dt = 1.0f / 60.0f;
    // a right-hand bend at 2 m/s2 from t = 0
    float most = 0.0f;
    for (int i = 0; i < 360; ++i) { body_sway_step(s, 2.0f, 0.0f, t, dt); most = std::min(most, s.roll); }
    const float steady = -2.0f * t.roll_per_a;
    CHECK(s.roll < 0.0f);                              // out of the bend: to its left
    CHECK(std::abs(s.roll - steady) < 0.003f);         // settled where its springs hold it
    CHECK(most < steady * 1.02f);                      // it swung past that first (a body with weight)
    CHECK(most > steady * 1.6f);                       // ... but not wildly
    // out of the bend: upright again
    for (int i = 0; i < 360; ++i) body_sway_step(s, 0.0f, 0.0f, t, dt);
    CHECK(std::abs(s.roll) < 0.002f);
    // braking at 3 m/s2 for 3 s, then stopped
    float dive = 0.0f, back = 0.0f;
    for (int i = 0; i < 180; ++i) { body_sway_step(s, 0.0f, -3.0f, t, dt); dive = std::max(dive, s.pitch); }
    CHECK(dive > 3.0f * t.pitch_per_a * 0.95f);        // nose down
    for (int i = 0; i < 240; ++i) { body_sway_step(s, 0.0f, 0.0f, t, dt); back = std::min(back, s.pitch); }
    CHECK(back < -0.1f * dive);                        // the nod: it comes up past level once
    CHECK(std::abs(s.pitch) < 0.002f);                 // and rests
}

TEST_CASE("car body: the same at 30 and at 240 frames a second, and it stops at its bump stops", "[body]") {
    const BodyTune t = tune_of("saloon", 1450.0f, 1.56f, 2.80f, 0.33f);
    BodySway a, b;
    for (int i = 0; i < 30; ++i) body_sway_step(a, 4.0f, -2.0f, t, 1.0f / 30.0f);
    for (int i = 0; i < 240; ++i) body_sway_step(b, 4.0f, -2.0f, t, 1.0f / 240.0f);
    CHECK(std::abs(a.roll - b.roll) < 0.004f);
    CHECK(std::abs(a.pitch - b.pitch) < 0.002f);
    BodySway c;
    for (int i = 0; i < 600; ++i) { body_sway_step(c, 60.0f * ((i / 20) % 2 ? 1.0f : -1.0f), 40.0f, t, 1.0f / 60.0f); CHECK(std::abs(c.roll) <= t.roll_max + 1e-5f); CHECK(std::abs(c.pitch) <= t.pitch_max + 1e-5f); }
}
