// The controller per mode (src/game/pad_map.h): no two actions of a mode on one button, every vehicle action
// reachable, the analog amounts in range, the dead zones and curves.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/window.h"      // (enum Action: the walker's table follows it)
#include "game/pad_map.h"

#include <cstring>

using namespace vibe;
using namespace vibe::game;

namespace {
template <class T, int N> void ids_unique(const T (&t)[N]) {
    for (int j = 1; j < N; ++j)
        for (int k = 0; k < j; ++k) CHECK(std::strcmp(t[j].id, t[k].id) != 0);
}
}  // namespace

TEST_CASE("pad: no two actions of a mode share a button, and Start / Guide are never bound", "[pad]") {
    REQUIRE(kFootPadCount == kActionCount);
    CHECK(pad_conflict(kFootPad, kFootPadCount) == -1);
    int car[kCarActCount], air[kAirActCount];
    for (int i = 0; i < kCarActCount; ++i) car[i] = kCarPad[i].pad;
    for (int i = 0; i < kAirActCount; ++i) air[i] = kAirPad[i].pad;
    CHECK(pad_conflict(car, kCarActCount) == -1);
    CHECK(pad_conflict(air, kAirActCount) == -1);
    for (int c : kFootPad) CHECK_FALSE(pad_reserved(c));
    for (int c : car) { CHECK_FALSE(pad_reserved(c)); CHECK(c >= 0); CHECK(c < pad::kCodes); }      // every driving action has a button
    for (int c : air) { CHECK_FALSE(pad_reserved(c)); CHECK(c >= 0); CHECK(c < pad::kCodes); }      // every flying action has a button
    ids_unique(kCarPad);                                                                              // (the settings keys bind_car_<id>)
    ids_unique(kAirPad);
    // the conflict finder itself
    const int clash[] = { pad::A, pad::B, -1, -1, pad::A };
    CHECK(pad_conflict(clash, 5) == 4);
}

TEST_CASE("pad: the expected layouts - triggers drive, the left stick flies, Y gets out everywhere", "[pad]") {
    CHECK(kCarPad[int(CarAct::Throttle)].pad == pad::RT);
    CHECK(kCarPad[int(CarAct::Brake)].pad == pad::LT);
    CHECK(kCarPad[int(CarAct::Throttle)].analog);
    CHECK(kCarPad[int(CarAct::Brake)].analog);
    CHECK(kAirPad[int(AirAct::ThrottleUp)].pad == pad::RT);
    CHECK(kAirPad[int(AirAct::ThrottleDown)].pad == pad::LT);
    CHECK(kCarPad[int(CarAct::Exit)].pad == kFootPad[int(Action::Use)]);      // (the button that got you in gets you out)
    CHECK(kAirPad[int(AirAct::Exit)].pad == kFootPad[int(Action::Use)]);
    // the walker's actions that matter in play all have a button (the rest are reached through the weapon ring or are editor keys)
    for (Action a : { Action::Jump, Action::Sprint, Action::Crouch, Action::Fire, Action::Aim, Action::Use, Action::Reload,
                      Action::Flashlight, Action::Weapon1, Action::Weapon2, Action::WeaponNext, Action::ThirdPerson })
        CHECK(kFootPad[int(a)] >= 0);
}

TEST_CASE("pad: triggers - a dead zone at rest, then 0..1 over the rest of the travel", "[pad]") {
    using Catch::Matchers::WithinAbs;
    CHECK(trigger_shape(0.0f) == 0.0f);
    CHECK(trigger_shape(kTriggerDead) == 0.0f);
    CHECK(trigger_shape(kTriggerDead + 0.01f) > 0.0f);
    CHECK_THAT(trigger_shape(1.0f), WithinAbs(1.0f, 1e-6));
    CHECK_THAT(trigger_shape(1.5f), WithinAbs(1.0f, 1e-6));       // (out of range in: clamped)
    CHECK(trigger_shape(-0.5f) == 0.0f);
    float prev = 0.0f;
    for (int i = 0; i <= 100; ++i) { const float v = trigger_shape(float(i) / 100.0f); CHECK(v >= prev); prev = v; }      // never goes back
}

TEST_CASE("pad: sticks - dead zone, curve, never past 1", "[pad]") {
    using Catch::Matchers::WithinAbs;
    const float dead = 0.16f;
    CHECK(axis_shape(0.10f, dead, kSteerCurve) == 0.0f);
    CHECK(axis_shape(-0.16f, dead, kSteerCurve) == 0.0f);
    CHECK(axis_shape(0.2f, dead, kSteerCurve) > 0.0f);
    CHECK(axis_shape(-0.2f, dead, kSteerCurve) < 0.0f);
    CHECK_THAT(axis_shape(1.0f, dead, kSteerCurve), WithinAbs(1.0f, 1e-6));
    CHECK_THAT(axis_shape(-1.0f, dead, kSteerCurve), WithinAbs(-1.0f, 1e-6));
    CHECK(axis_shape(0.5f, dead, kSteerCurve) < (0.5f - dead) / (1.0f - dead));      // (the curve: finer near the centre than straight)
    float x = 0.1f, y = 0.1f; stick_shape(x, y, dead, kFlightCurve);
    CHECK(x == 0.0f); CHECK(y == 0.0f);                                               // (length 0.14: inside)
    x = 0.9f; y = 0.9f; stick_shape(x, y, dead, kFlightCurve);
    CHECK(x * x + y * y <= 1.0f + 1e-5f);                                             // (a corner of the gate is no more than full)
    CHECK_THAT(x, WithinAbs(y, 1e-6));                                                // (the diagonal stays diagonal)
}

TEST_CASE("pad: driving - analog throttle and brake, steering, buttons", "[pad]") {
    int bind[kCarActCount]; for (int i = 0; i < kCarActCount; ++i) bind[i] = kCarPad[i].pad;
    PadState s;
    CarPad c = car_pad(s, bind, 0.16f);
    CHECK(c.throttle == 0.0f); CHECK(c.brake == 0.0f); CHECK(c.steer == 0.0f); CHECK_FALSE(c.handbrake);
    for (int i = 0; i <= 20; ++i) {
        s.rt = float(i) / 20.0f; s.lt = 1.0f - s.rt; s.lx = s.rt * 2.0f - 1.0f;
        c = car_pad(s, bind, 0.16f);
        CHECK(c.throttle >= 0.0f); CHECK(c.throttle <= 1.0f);
        CHECK(c.brake >= 0.0f); CHECK(c.brake <= 1.0f);
        CHECK(c.steer >= -1.0f); CHECK(c.steer <= 1.0f);
    }
    s = PadState{}; s.rt = 0.5f;
    c = car_pad(s, bind, 0.16f);
    CHECK(c.throttle > 0.4f); CHECK(c.throttle < 0.5f);        // (half the trigger: about half the throttle - analog, not on / off)
    s = PadState{}; s.btn[pad::A] = true; s.btn[pad::Y] = true; s.btn[pad::R3] = true;
    c = car_pad(s, bind, 0.16f);
    CHECK(c.handbrake); CHECK(c.exit); CHECK(c.look_back); CHECK_FALSE(c.boost);
    // a trigger action moved to a button: 0 or 1; a button action moved to a trigger: pressed past kTriggerPress
    bind[int(CarAct::Throttle)] = pad::X; bind[int(CarAct::Boost)] = pad::RT;
    s = PadState{}; s.btn[pad::X] = true; s.rt = kTriggerPress + 0.05f;
    c = car_pad(s, bind, 0.16f);
    CHECK(c.throttle == 1.0f); CHECK(c.boost);
}

TEST_CASE("pad: flying - stick pitch and roll, rudder, throttle rate, buttons", "[pad]") {
    int bind[kAirActCount]; for (int i = 0; i < kAirActCount; ++i) bind[i] = kAirPad[i].pad;
    PadState s;
    AirPad a = air_pad(s, bind, 0.16f);
    CHECK(a.pitch == 0.0f); CHECK(a.roll == 0.0f); CHECK(a.yaw == 0.0f); CHECK(a.throttle_rate == 0.0f);
    s.ly = 1.0f;                                    // stick back (GLFW: down is +)
    a = air_pad(s, bind, 0.16f);
    CHECK(a.pitch > 0.99f);                         // the nose up
    s = PadState{}; s.lx = -1.0f; s.btn[pad::RB] = true; s.rt = 1.0f; s.lt = 0.3f;
    a = air_pad(s, bind, 0.16f);
    CHECK(a.roll < -0.99f);
    CHECK(a.yaw == 1.0f);
    CHECK(a.throttle_rate > 0.0f); CHECK(a.throttle_rate < 1.0f);
    s = PadState{}; s.lt = 1.0f; s.btn[pad::LB] = true;
    a = air_pad(s, bind, 0.16f);
    CHECK(a.throttle_rate == -1.0f); CHECK(a.yaw == -1.0f);
    s = PadState{}; s.btn[pad::A] = s.btn[pad::B] = s.btn[pad::X] = s.btn[pad::DRight] = s.btn[pad::DUp] = s.btn[pad::L3] = s.btn[pad::R3] = true;
    a = air_pad(s, bind, 0.16f);
    CHECK(a.gun); CHECK(a.bomb); CHECK(a.flares); CHECK(a.gear); CHECK(a.flaps_up); CHECK_FALSE(a.flaps_down); CHECK(a.afterburner); CHECK(a.brakes);
}
