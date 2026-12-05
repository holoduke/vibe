#pragma once
// WHAT IS IN THE PLAYER'S HANDS (2026-12-05; the owner: "make possible that we don't have weapon in hand. activated
// with '0' also rotate with mouse scroll. and on controller something that other games have").
//
// The weapons are a RING: laser (0) - airstrike tablet (1) - rifle (2) - EMPTY HANDS - laser again. The engine keeps
// `weapon` (the last one taken in the hand: what 0 brings back, what the code that draws a weapon looks at) and
// `away` (empty hands: nothing is drawn in them, nothing fires, the body's arms hang - anim::HeldItem::None).
//   1 / 2 / 3                 that weapon in the hand
//   0                         away, or the last one back in the hand
//   mouse wheel down / up     the next / the previous in the ring
//   controller, D-pad right   a TAP the next in the ring; HELD (kPadHold) away, or the last one back - the usual way of
//                             a pad with few buttons free (the buttons of a pad are all taken by the game's other actions)
// No engine types: tests/test_weapon_select.cpp.
namespace vibe::game {

constexpr int kRingWeapons = 3;               // laser, tablet, rifle; the ring's fourth place is the empty hands
constexpr float kPadHold = 0.4f;              // s: a press this long is a hold

struct WeaponChoice {
    int  weapon = 0;                          // 0 laser, 1 tablet, 2 rifle: the last one in the hand
    bool away = false;                        // empty hands
    bool operator==(const WeaponChoice& o) const { return weapon == o.weapon && away == o.away; }
};

// A weapon by its number: in the hand.
inline WeaponChoice weapon_pick(WeaponChoice c, int w) {
    if (w >= 0 && w < kRingWeapons) { c.weapon = w; c.away = false; }
    return c;
}
// Away, or the last one back.
inline WeaponChoice weapon_toggle_away(WeaponChoice c) { c.away = !c.away; return c; }
// `steps` places round the ring (+ the next, - the previous); the empty hands are the place after the rifle.
inline WeaponChoice weapon_cycle(WeaponChoice c, int steps) {
    constexpr int n = kRingWeapons + 1;
    int at = c.away ? kRingWeapons : c.weapon;
    at = ((at + steps) % n + n) % n;
    if (at == kRingWeapons) c.away = true;
    else { c.weapon = at; c.away = false; }
    return c;
}

// One button that is a tap or a hold: step() each frame with whether it is down; it says 1 on the release of a TAP,
// 2 the moment a press has lasted kPadHold (once; its release then says nothing), else 0.
struct PadTapHold {
    float held = 0.0f;
    bool  down = false, fired = false;
    int step(bool now, float dt) {
        int out = 0;
        if (now) {
            if (!down) { held = 0.0f; fired = false; }
            held += dt;
            if (!fired && held >= kPadHold) { fired = true; out = 2; }
        } else if (down && !fired) out = 1;
        down = now;
        return out;
    }
};

}  // namespace vibe::game
