// A car's lamps as sections (engine/car_lamps.h): which group is which section, how bright each is
// for what the car does, the flasher, the glare's size and strength, when a car indicates.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "engine/car_lamps.h"

using namespace vibe;
using namespace vibe::car_lamps;

TEST_CASE("lamp groups are told apart by their material's name", "[lamps]") {
    CHECK(section_of("s_light") == Low);
    CHECK(section_of("j_light") == Low);
    CHECK(section_of("s_light_lens") == Lens);
    CHECK(section_of("s_light_drl") == Drl);
    CHECK(section_of("s_light_red") == Tail);
    CHECK(section_of("s_light_brake") == Brake);
    CHECK(section_of("s_light_rev") == Rev);
    CHECK(section_of("s_light_amber") == IndL);
    CHECK(section_of("s_light_amber@r") == IndR);
    CHECK(section_of("s_paint") == None);
    CHECK(section_of("s_lightning") == None);
    CHECK(section_of("s_glass") == None);
}

TEST_CASE("each section is lit by what the car does", "[lamps]") {
    State off;
    for (int s = 1; s < kSections; ++s) CHECK(level(Section(s), off).r == 0.0f);

    State day; day.running = true;                       // driven by day: running lights only
    CHECK(level(Drl, day).r > 1.5f);
    CHECK(level(Low, day).r == 0.0f);
    CHECK(level(Tail, day).r == 0.0f);

    State night = day; night.lights = true;              // the beam on: the running lights dim to position lights
    CHECK(level(Low, night).r > level(Lens, night).r * 3.0f);
    CHECK(level(Drl, night).r < level(Drl, day).r * 0.5f);
    CHECK(level(Drl, night).r > 0.0f);
    CHECK(level(Tail, night).r > 0.0f);
    CHECK(level(Brake, night).r == 0.0f);

    State brake = night; brake.braking = true;           // a brake light is several times a tail light, and red
    CHECK(level(Brake, brake).r > 4.0f * level(Tail, brake).r);
    CHECK(level(Brake, brake).g < 0.1f * level(Brake, brake).r);
    CHECK(level(Tail, brake).r == level(Tail, night).r); // (the tail light does not change beside its own brake section)

    State old = brake; old.has_brake = false;            // a model without brake sections: its tail lights brighten
    CHECK(level(Tail, old).r > 4.0f * level(Tail, night).r);

    State rev = night; rev.reversing = true;
    CHECK(level(Rev, rev).r > 1.0f);
    CHECK(level(Rev, rev).b > 0.7f * level(Rev, rev).r); // white
    CHECK(level(Rev, night).r == 0.0f);

    State left = night; left.blink = 1; left.blink_on = true;
    CHECK(level(IndL, left).r > 1.0f);
    CHECK(level(IndR, left).r == 0.0f);
    CHECK(level(IndL, left).b < 0.1f * level(IndL, left).r);   // amber
    left.blink_on = false;
    CHECK(level(IndL, left).r == 0.0f);
    State haz = night; haz.blink = 3; haz.blink_on = true;
    CHECK(level(IndL, haz).r > 1.0f);
    CHECK(level(IndR, haz).r > 1.0f);
}

TEST_CASE("the flasher is on half the time, 1.5 times a second", "[lamps]") {
    int on = 0, flips = 0; bool last = flasher_on(0.0);
    for (int i = 0; i < 6000; ++i) {
        const bool f = flasher_on(i / 1000.0);
        on += f ? 1 : 0;
        if (f != last) ++flips;
        last = f;
    }
    CHECK(on == Catch::Approx(3000).margin(20));
    CHECK(flips >= 17);
    CHECK(flips <= 18);
    CHECK(flasher_on(0.1, 0.0f) != flasher_on(0.1, 0.5f));     // two cars half a period apart
}

TEST_CASE("the glare hugs a lamp close by and is a point from afar", "[lamps]") {
    const float px = 1.678f / 720.0f;
    // a tail bar 60 cm wide and 3 cm high, looked at from 3 m: its own outline plus a few centimetres - no ball
    const Glare n = glare(0.30f, 0.015f, 3.0f, 1.0f, px, false, 35.0f);
    CHECK(n.half_w < 0.36f);
    CHECK(n.half_h < 0.06f);
    CHECK(n.half_w > 5.0f * n.half_h);                         // a bar glows as a bar
    CHECK(n.strength < 0.6f);                                  // dimmed: the lit faces are in view themselves
    // from 200 m: at least three pixels across, and dimmer by the square of the distance
    const Glare f = glare(0.30f, 0.015f, 200.0f, 1.0f, px, false, 35.0f);
    CHECK(f.half_h >= 200.0f * px * 1.5f * 0.999f);
    CHECK(f.strength == Catch::Approx((35.0f / 200.0f) * (35.0f / 200.0f)).epsilon(0.02));
    // never growing brighter with distance, no step
    float last = 1e9f;
    for (float d = 6.0f; d < 600.0f; d += 0.5f) {
        const float s = glare(0.05f, 0.05f, d, 1.0f, px, true, 60.0f).strength;
        CHECK(s <= last + 1e-6f);
        if (last < 1e8f && s > 0.0f) CHECK(last - s < 0.02f);
        last = s;
    }
    // from behind and from the side: nothing; a head lamp dazzles on its axis only
    CHECK(glare(0.05f, 0.05f, 20.0f, -0.5f, px, true, 60.0f).strength == 0.0f);
    CHECK(glare(0.05f, 0.05f, 20.0f, 0.02f, px, true, 60.0f).strength == 0.0f);
    const float on_axis = glare(0.05f, 0.05f, 20.0f, 1.0f, px, true, 60.0f).strength;
    const float off_axis = glare(0.05f, 0.05f, 20.0f, 0.7f, px, true, 60.0f).strength;      // 45 degrees off
    CHECK(off_axis < 0.4f * on_axis);
    CHECK(glare(0.05f, 0.05f, 20.0f, 0.7f, px, false, 35.0f).strength > 0.9f);              // a tail lamp is seen from the side
}

TEST_CASE("a car indicates while it turns tightly at town speed, and hazard lights win", "[lamps]") {
    Indicate s;
    const float dt = 1.0f / 60.0f;
    uint8_t b = 0;
    for (int i = 0; i < 60; ++i) b = indicate_step(s, 0.05f, 12.0f, dt, 0.0f);       // a lane held: nothing
    CHECK(b == 0);
    for (int i = 0; i < 12; ++i) b = indicate_step(s, 0.6f, 6.0f, dt, 0.0f);         // a flick of the wheel: nothing yet
    CHECK(b == 0);
    for (int i = 0; i < 30; ++i) b = indicate_step(s, 0.6f, 6.0f, dt, 0.0f);         // held: the right one
    CHECK(b == 2);
    for (int i = 0; i < 30; ++i) b = indicate_step(s, 0.0f, 6.0f, dt, 0.0f);         // straight again: it hangs on a moment
    CHECK(b == 2);
    for (int i = 0; i < 90; ++i) b = indicate_step(s, 0.0f, 6.0f, dt, 0.0f);
    CHECK(b == 0);
    for (int i = 0; i < 60; ++i) b = indicate_step(s, -0.6f, 6.0f, dt, 0.0f);        // the other way
    CHECK(b == 1);
    Indicate fast;
    for (int i = 0; i < 120; ++i) b = indicate_step(fast, 0.6f, 30.0f, dt, 0.0f);    // a slide at speed is not a turn
    CHECK(b == 0);
    CHECK(indicate_step(fast, 0.0f, 0.0f, dt, 4.0f) == 3);                           // hazard lights
}
