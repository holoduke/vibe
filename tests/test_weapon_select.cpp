// What is in the player's hands (src/game/weapon_select.h): 1 / 2 / 3, empty hands with 0, the ring of the mouse
// wheel, the controller's tap and hold.
#include <catch2/catch_test_macros.hpp>

#include "game/weapon_select.h"

using namespace vibe::game;

TEST_CASE("weapons: a number takes that weapon, 0 puts it away and brings the same one back", "[weapon][holster]") {
    WeaponChoice c;
    REQUIRE(c.weapon == 0); REQUIRE_FALSE(c.away);
    c = weapon_pick(c, 2);
    REQUIRE(c.weapon == 2); REQUIRE_FALSE(c.away);
    c = weapon_toggle_away(c);
    REQUIRE(c.away); REQUIRE(c.weapon == 2);           // (the rifle is what comes back)
    c = weapon_toggle_away(c);
    REQUIRE_FALSE(c.away); REQUIRE(c.weapon == 2);
    c = weapon_toggle_away(c);
    c = weapon_pick(c, 1);                              // a number while the hands are empty: that one in the hand
    REQUIRE_FALSE(c.away); REQUIRE(c.weapon == 1);
    c = weapon_pick(c, 7);                              // no such weapon: nothing changes
    REQUIRE(c.weapon == 1);
}

TEST_CASE("weapons: the wheel's ring is laser, tablet, rifle, empty hands - both ways round", "[weapon][holster]") {
    WeaponChoice c;                                     // the laser
    c = weapon_cycle(c, 1); REQUIRE(c.weapon == 1); REQUIRE_FALSE(c.away);
    c = weapon_cycle(c, 1); REQUIRE(c.weapon == 2); REQUIRE_FALSE(c.away);
    c = weapon_cycle(c, 1); REQUIRE(c.away);
    c = weapon_cycle(c, 1); REQUIRE(c.weapon == 0); REQUIRE_FALSE(c.away);
    c = weapon_cycle(c, -1); REQUIRE(c.away);           // back from the laser: the empty hands
    c = weapon_cycle(c, -1); REQUIRE(c.weapon == 2); REQUIRE_FALSE(c.away);
    c = weapon_cycle(c, -6); REQUIRE(c.weapon == 0); REQUIRE_FALSE(c.away);     // (fast: -6 = -2 round a ring of 4 - from the rifle past the tablet to the laser)
    c = weapon_cycle(c, 4);  REQUIRE(c.weapon == 0); REQUIRE_FALSE(c.away);     // once round
}

TEST_CASE("weapons: the controller's button - a tap is the next, a hold puts away once", "[weapon][holster]") {
    PadTapHold p;
    const float dt = 1.0f / 60.0f;
    // a tap: down for 0.1 s, the release says 1
    int got = 0;
    for (int i = 0; i < 6; ++i) got += p.step(true, dt);
    REQUIRE(got == 0);
    REQUIRE(p.step(false, dt) == 1);
    REQUIRE(p.step(false, dt) == 0);
    // a hold: 2 at kPadHold, once, and nothing on the release
    int twos = 0, ones = 0;
    for (int i = 0; i < 60; ++i) { const int r = p.step(true, dt); twos += r == 2; ones += r == 1; }
    REQUIRE(twos == 1); REQUIRE(ones == 0);
    REQUIRE(p.step(false, dt) == 0);
    // the hold's moment: not before kPadHold
    PadTapHold q; float t = 0.0f; int at = -1;
    for (int i = 0; i < 60 && at < 0; ++i) { t += dt; if (q.step(true, dt) == 2) at = i; }
    REQUIRE(t >= kPadHold - 1e-4f);
    REQUIRE(t < kPadHold + 2.0f * dt);
}
