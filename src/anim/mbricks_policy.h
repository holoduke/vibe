#pragma once
// WHICH OF THE PLAYER'S MOVES THE MOTIONBRICKS MODEL HAS (2026-12-11, agent "mbfix"; docs/animation/motionbricks.md section 6d).
// The owner: "my character walks like a drunk now. Legs are flying and erratic movements. Strafing and just walking is weird."
// Measured side by side with motion matching (section 6d): on plain walking, jogging, strafing and turning the model's body
// leans and sways 1.5 - 3x as much (trunk tilt), its feet slide up to twice as much sideways and its hips jump 2 - 4x as
// much - so plain locomotion is motion matching's again, and the model keeps what it does better: the vault (motion matching
// has none), the landing (read from the fall: the knees bend), stairs and steep slopes (the owner's choice: the targets stand on
// the treads), and walking up to a seat and sitting down on it.
// ONE TABLE (kPolicy) says which state is whose; the settings key `player_mbricks` picks the mode: 0 never the model,
// 1 selective (the table; the default), 2 the model for every state on foot (as 2026-12-10 - 12-11). VIBE_NO_MBRICKS=1: 0.
// Pure (no engine): tests [mbricks].

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace vibe::anim::mbricks {

enum class Loco : uint8_t {
    Idle,          // standing (turning on the spot included)
    Walk,          // forward, under 2.5 m/s
    Run,           // forward, 2.5 m/s and over
    Strafe,        // sideways or diagonal (the wish more than 30 degrees off the facing)
    Backpedal,     // backwards (more than 120 degrees off the facing)
    Crouch,        // crouched, still or moving
    Stairs,        // the ground 0.6 m ahead on the wish more than kStairsRise over or under the feet (a flight, a steep slope)
    Vault,         // over a box (game/vault.h)
    Landing,       // the landing after a jump or a fall: from the touchdown's ask (0.5 s before) to kLandHold after it
    Seat,          // walking up to a chair or a stool and sitting down on it (the seated loop and getting up are clips)
    Count
};

// STAIRS AND STEEP SLOPES (2026-12-12, agent "gait"; the owner, playing: "the animations of our player are drunk"). The probe:
// the ground kStairsProbe metres ahead on the wish against the ground under the feet. It was 0.12 m - a slope of 11 degrees,
// which the hills of the home island pass all the time, so on ordinary hillsides the model walked (its trunk leans and sways
// 1.5 - 3x as much as the matcher's: the drunk look the selective mode was made against). 0.25 m is 23 degrees: two treads
// of a flight (0.17 - 0.20 m each) and a really steep slope pass it, a hill does not.
inline constexpr float kStairsProbe = 0.6f, kStairsRise = 0.25f;
inline bool stairs_ahead(float ground_here, float ground_ahead) { return std::abs(ground_ahead - ground_here) > kStairsRise; }

struct PolicyRow { Loco state; bool model; const char* why; };

// THE TABLE (selective mode). Numbers: docs/animation/motionbricks.md section 6d.
inline constexpr PolicyRow kPolicy[] = {
    { Loco::Idle,      false, "the matcher's idle and its turn on the spot (the model pivots with the feet down: step 1)" },
    { Loco::Walk,      false, "as steady as the matcher only straight ahead; a walk turns into strafes, turns and stops, and every switch is a blend" },
    { Loco::Run,       false, "trunk tilt 12.7 vs 8.4 degrees, hips jumping 13.6 vs 4.2 cm (max)" },
    { Loco::Strafe,    false, "feet slide 30 vs 15 cm/s, trunk tilt 15.6 vs 5.9 degrees at a run, legs flung (the drunk look)" },
    { Loco::Backpedal, false, "no better than the matcher (equal slide, hips jumping 2x)" },
    { Loco::Crouch,    false, "an arm rises to the head at times (step 1); no gain over the matcher" },
    { Loco::Stairs,    true,  "the owner's choice (2026-12-11): the model on flights and steep slopes; step 2 offline: feet slide 37 vs 28 cm/s, trunk lean 2.5x on a run up a flight - the hips band and foot fit hold it" },
    { Loco::Vault,     true,  "the hand on the box and the legs swung over; the matcher has no vault" },
    { Loco::Landing,   true,  "the landing read from the fall (a deep knee bend from 2 m); the matcher lands upright" },
    { Loco::Seat,      true,  "walks up, turns round and sits on the seat in one motion" },
};
static_assert(sizeof(kPolicy) / sizeof(kPolicy[0]) == size_t(Loco::Count), "one row per state");

enum Mode : int { kOff = 0, kSelective = 1, kAll = 2 };

inline bool uses_model(Loco s, int mode) {
    if (mode <= kOff) return false;
    if (mode >= kAll) return true;
    for (const PolicyRow& r : kPolicy) if (r.state == s) return r.model;
    return false;
}

// What the player's body is doing this frame (the glue fills it: player/mbricks_player.cpp).
struct LocoIn {
    bool seat = false, vaulting = false, landing = false, crouch = false, stairs = false;
    float wish_fwd = 0.0f, wish_right = 0.0f;   // the wish (desired velocity) in the facing's frame, m/s
};

inline Loco classify(const LocoIn& in) {
    if (in.seat) return Loco::Seat;
    if (in.vaulting) return Loco::Vault;
    if (in.landing) return Loco::Landing;
    if (in.stairs) return Loco::Stairs;
    if (in.crouch) return Loco::Crouch;
    const float f = in.wish_fwd, r = in.wish_right;
    const float sp2 = f * f + r * r;
    if (sp2 < 0.3f * 0.3f) return Loco::Idle;
    // (angles off the facing: cos 30 deg = 0.866, cos 120 deg = -0.5)
    const float c = f / std::sqrt(sp2);
    if (c < -0.5f) return Loco::Backpedal;
    if (c < 0.866f) return Loco::Strafe;
    return sp2 >= 2.5f * 2.5f ? Loco::Run : Loco::Walk;
}

// The gate between the two: the model is let in at once when a state wants it, and held kHold after the last frame that
// did (no flicker in and out - a flight of stairs with landings, a landing followed by a step); every change is the
// planner's blend (in 0.25 s, out 0.20 s).
struct PolicyGate {
    static constexpr float kHold = 0.60f;      // (a flight's landing of 1 m at a walk: the model stays on)
    float left = 0.0f;
    bool update(bool want, float dt) {
        if (want) left = kHold;
        else left = left > dt ? left - dt : 0.0f;
        return want || left > 0.0f;
    }
};

}  // namespace vibe::anim::mbricks
