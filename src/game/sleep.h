#pragma once
// SLEEP IN A BED (2026-12-05; the owner: "make possible to sleep in a bed").
//
// The beds come with the houses (tools/residential/make_shoreside.py bed(): a `bed` line in each house's .col - the
// mattress's middle on its top, the pillow's end, the width). E at a bed the eye looks at: the player lies down, the
// screen goes dark, the clock moves on, the screen comes back, E (or the end of the night) and he gets up.
//
//   THE PHASES   LyingDown (kLie: the eye goes to the pillow, the body onto the mattress) - FadeOut (kFade) - Asleep
//                (at least kMinAsleep: the clock is set here) - FadeIn (kFade) - GettingUp (kUp) - Awake.
//                E in bed gets up from wherever it is, without a jump in the picture (a fade turns round where it is).
//   THE CLOCK    sleep_wake_hour: to the next 07:00 when that is 2 to 12 hours away (an evening or a night); else
//                8 hours on (a nap by day: from 14:00 to 22:00, not a whole day away).
//   MULTIPLAYER  the clock is one for everybody (multiplayer.cpp mp_sync_world: the host's). So the night passes only
//                when EVERY player lies asleep: the AUTHORITY (no network, or the host) sets the clock when all are
//                (each player's state carries net::kFlagSleep); a client never sets it by sleeping - asleep alone it
//                waits in the dark ("waiting for the others") and wakes when the host's clock has jumped (> 1 h at
//                once), or gets up with E. One player alone in a session sleeps as in a game of his own.
// No engine types: tests/test_sleep.cpp.
#include <cmath>
#include <glm/glm.hpp>

namespace vibe::game {

struct Bed {
    glm::vec3 mid{0.0f};      // the mattress's middle, on its top (world)
    glm::vec3 head{0.0f};     // the pillow's end (world, same height)
    float     width = 1.6f;
};

// The hour the sleeper wakes at, from the hour he lies down (0..24).
inline float sleep_wake_hour(float now) {
    now = std::fmod(std::fmod(now, 24.0f) + 24.0f, 24.0f);
    const float to7 = std::fmod(7.0f - now + 48.0f, 24.0f);
    if (to7 >= 2.0f && to7 <= 12.0f) return 7.0f;
    return std::fmod(now + 8.0f, 24.0f);
}
// Hours from `from` on to `to` (the clock goes forward only).
inline float hours_forward(float from, float to) { return std::fmod(to - from + 48.0f, 24.0f); }

enum class SleepPhase : unsigned char { Awake = 0, LyingDown, FadeOut, Asleep, FadeIn, GettingUp };

struct SleepRun {
    static constexpr float kLie = 1.2f, kFade = 1.6f, kMinAsleep = 1.0f, kUp = 1.2f, kAfterSkip = 0.8f;
    SleepPhase phase = SleepPhase::Awake;
    float t = 0.0f;              // seconds in the phase
    bool  slept = false;         // the clock moved this time in bed (ours or the host's)

    bool busy() const { return phase != SleepPhase::Awake; }
    // Asleep for the others (net::kFlagSleep): from the fade on, until he gets up.
    bool asleep() const { return phase == SleepPhase::FadeOut || phase == SleepPhase::Asleep; }
    void lie_down() { if (phase == SleepPhase::Awake) { phase = SleepPhase::LyingDown; t = 0.0f; slept = false; } }
    // E in bed: up from wherever it is (a fade turns round at its own darkness).
    void get_up() {
        switch (phase) {
        case SleepPhase::LyingDown: phase = SleepPhase::GettingUp; t = kUp * (1.0f - std::fmin(t / kLie, 1.0f)); break;
        case SleepPhase::FadeOut:   phase = SleepPhase::FadeIn; t = kFade * (1.0f - std::fmin(t / kFade, 1.0f)); break;
        case SleepPhase::Asleep:    phase = SleepPhase::FadeIn; t = 0.0f; break;
        default: break;
        }
    }
    // One frame. authority: this machine sets the clock (no network, or the host); all_asleep: every player is
    // (this one included); clock_jumped: the clock moved more than an hour at once (the host's night, on a client).
    // True the one frame the clock is to be set to the wake hour.
    bool step(float dt, bool authority, bool all_asleep, bool clock_jumped) {
        t += dt;
        switch (phase) {
        case SleepPhase::LyingDown: if (t >= kLie) { phase = SleepPhase::FadeOut; t = 0.0f; } break;
        case SleepPhase::FadeOut:   if (t >= kFade) { phase = SleepPhase::Asleep; t = 0.0f; } break;
        case SleepPhase::Asleep:
            if (!slept) {
                if (authority && all_asleep && t >= kMinAsleep) { slept = true; t = 0.0f; return true; }
                if (!authority && clock_jumped) { slept = true; t = 0.0f; }
            } else if (t >= kAfterSkip) { phase = SleepPhase::FadeIn; t = 0.0f; }
            break;
        case SleepPhase::FadeIn:    if (t >= kFade) { phase = SleepPhase::GettingUp; t = 0.0f; } break;
        case SleepPhase::GettingUp: if (t >= kUp) { phase = SleepPhase::Awake; t = 0.0f; } break;
        default: t = 0.0f; break;
        }
        return false;
    }
    // How dark the screen is (0..1).
    float dark() const {
        switch (phase) {
        case SleepPhase::FadeOut: return std::fmin(t / kFade, 1.0f);
        case SleepPhase::Asleep:  return 1.0f;
        case SleepPhase::FadeIn:  return 1.0f - std::fmin(t / kFade, 1.0f);
        default: return 0.0f;
        }
    }
    // How far he lies (0 standing .. 1 on the pillow), eased.
    float lying() const {
        float k = 0.0f;
        switch (phase) {
        case SleepPhase::LyingDown: k = std::fmin(t / kLie, 1.0f); break;
        case SleepPhase::FadeOut: case SleepPhase::Asleep: case SleepPhase::FadeIn: k = 1.0f; break;
        case SleepPhase::GettingUp: k = 1.0f - std::fmin(t / kUp, 1.0f); break;
        default: break;
        }
        return k * k * (3.0f - 2.0f * k);
    }
};

}  // namespace vibe::game
