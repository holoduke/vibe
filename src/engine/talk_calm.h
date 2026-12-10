#pragma once
// CALM TALK (2026-12-08, agent "calm"; the owner: "when people talk, don't let the arms move so erratically. Do it like
// the reference RPG's dialogue scenes. Calm movements."). Plain numbers, no engine types - tests tests/test_talk_calm.cpp
// [talkcalm]. Read by vk_engine/people/talk.cpp (the person talked to) and vk_engine/npc_world.cpp (the bar's groups and
// the standing talkers elsewhere); measured with VIBE_LOG_TALK_ARMS (people/talk_arms_log.h), docs/animation/actions.md
// "Calm talk".
//
// What a dialogue scene of the reference game does, and what this asks of the animator (character_animator.h
// gesture_amp / gesture_rate / gesture_blend, the layer clip):
//   - few, slow, small gestures with long holds: a hand lifted a little (amp), stirring at half pace (rate), going
//     in and out over 1.5 s (blend) - never the arm thrown up in half a second;
//   - a gesture only where a line begins (one per line, a little after the first word), none again within kMinGap;
//   - the hands rest between them; the head and the eyes do the rest (the nod, the look);
//   - a group's talker keeps the turn longer (fewer changes of clip for everybody in it), plays the talking loop
//     slower, and half of its arms' swing is taken out (the listening loop's arms laid over at kTalkArmsCalm).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace talkcalm {

inline bool off() { static const bool o = std::getenv("VIBE_NO_CALM_TALK") != nullptr; return o; }      // VIBE_NO_CALM_TALK=1: talk as before 2026-12-08 (the old gestures, turns, talkers' clips - to compare)

struct GestureStyle { float amp = 1.0f, rate = 1.0f, blend = 0.0f; };

// The gesture numbers of anim::Gesture (person_style.h) that move an arm.
enum : int { kTalk = 7, kPoint = 6 };

// A line's gesture: the talking hand and the "over there" hand.
inline GestureStyle line_gesture(int gesture) {
    if (gesture == kTalk)  return { 0.45f, 0.45f, 1.5f };
    if (gesture == kPoint) return { 0.60f, 0.50f, 1.4f };
    return { 1.0f, 1.0f, 1.4f };
}

// A hand that rests on a counter does not leave it for a line's gesture: it turns half up and lifts a few centimetres there
// and lies down again (vk_engine/npc_world.cpp, the bartender). Its envelope, 0 .. 1, by seconds since the gesture began:
// in over kHandIn, held kHandHold, out over kHandOut.
constexpr float kHandIn = 1.2f, kHandHold = 1.8f, kHandOut = 1.3f;
inline float hand_env(float since) {
    auto s01 = [](float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); };
    if (since <= 0.0f) return 0.0f;
    return s01(since / kHandIn) * (1.0f - s01((since - kHandIn - kHandHold) / kHandOut));
}

constexpr float kLineGestureAt = 0.35f;     // seconds into a line: the hand goes with the first stressed word, not before it
constexpr float kMinGap = 6.0f;             // seconds: no arm gesture again within this of the last one's start

// Did a gesture begin at line start `line_t` (seconds into the line) after the last one began at `last_start`
// (seconds on the talk's clock, `now` the same clock)? (one per line; the gap kept across lines)
inline bool line_gesture_due(float line_t, double now, double last_start) {
    return line_t >= kLineGestureAt && now - last_start >= double(kMinGap);
}

// THE BAR'S GROUPS (engine/bar_crowd.h plan_groups): a turn lasts kTurnMin .. kTurnMin + kTurnSpread seconds.
constexpr double kTurnMin = 9.0, kTurnSpread = 5.0;      // (was 5 .. 8 s: everybody in the group changed clip every 6 s or so)
// the talking loops' pace, and how much of the listening loop's arms are laid over the talker's (0: none, 1: all)
constexpr float kTalkRate = 0.75f, kTalkArmsCalm = 0.5f;
// standing talkers away from the bar (spot style 6, not beach dress): the talking hand every 14 .. 20 s
constexpr double kHandEvery = 14.0, kHandSpread = 6.0;

// SHE LISTENS (2026-12-10: the player says his line, Phase::Answer): no gesture, her eyes on him, and one nod when he
// has said it - in the last 0.65 s of his line of `len` seconds (0 .. 1 .. 0).
inline float listen_nod(float t, float len) {
    const float a = std::max(len - 0.65f, 0.2f), b = std::max(len - 0.05f, a + 0.3f);
    if (t <= a || t >= b) return 0.0f;
    return std::sin(3.14159265f * (t - a) / (b - a));
}

// A LIVE FACE (2026-12-10, the owner: "really make sure the lip sync is super realistic"): a mouth alone on a still
// face reads as a mask. Small things laid over a speaker's face (vk_engine/people/talk.cpp), all slow and small:
//   - STRESS: a syllable said with the jaw well open is a stressed one - the brows rise a little and the cheeks lift,
//     eased in over kStressEase (never a twitch per syllable), and the head dips a centimetre or two (kStressNod, m
//     at the look target);
//   - BLINKS: one every 2.4 .. 5.2 s, 0.13 s shut-and-open, sometimes two in a row;
//   - EYE DARTS: the eyes rest on the listener and now and then go a few degrees aside for a quarter of a second.
constexpr float kStressEase = 0.16f;        // seconds
constexpr float kStressNod = 0.035f;        // metres at the look target for full stress
inline float stress_of(float jaw_open) { return std::clamp((jaw_open - 0.14f) / 0.22f, 0.0f, 1.0f); }      // (the shaped jaw: face_curve.h talk_gain_mh)
inline void stress_face(float s, float& brow_inner, float& brow_outer_l, float& brow_outer_r, float& cheek_l, float& cheek_r) {
    brow_inner += 0.22f * s; brow_outer_l += 0.10f * s; brow_outer_r += 0.10f * s;
    cheek_l += 0.08f * s; cheek_r += 0.08f * s;
}
namespace detail {
inline uint32_t hash(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
inline float unit(uint32_t x) { return float(hash(x) & 0xFFFFFFu) / float(0x1000000); }
}  // namespace detail
// The lids at `t` seconds (0 open .. 1 shut). Time is cut into 2.8 s windows; each has one blink at its own moment
// in the window's first 2.4 s, and one window in five a second blink 0.3 s after.
constexpr float kBlinkS = 0.13f;
inline float blink(double t, uint32_t seed) {
    if (t < 0.0) return 0.0f;
    const double win = 2.8;
    const uint32_t i = uint32_t(t / win);
    const float in = float(t - double(i) * win);
    auto one = [](float x) { return x <= 0.0f || x >= kBlinkS ? 0.0f : std::sin(3.14159265f * x / kBlinkS); };
    const float at = 0.2f + 2.1f * detail::unit(seed * 977u + i);
    float b = one(in - at);
    if (detail::unit(seed * 131u + i * 7u + 3u) < 0.2f) b = std::max(b, one(in - at - 0.3f));
    return b;
}
// The eyes' offset from the listener at `t`: face-unit weights (x > 0: to the speaker's left, y > 0: up), at most
// kDartMost; most of the time 0. A dart is 0.25 s, eased in and out, one in some of the 1.7 s windows.
constexpr float kDartMost = 0.22f;
struct Dart { float x = 0.0f, y = 0.0f; };
inline Dart eye_dart(double t, uint32_t seed) {
    if (t < 0.0) return {};
    const double win = 1.7;
    const uint32_t i = uint32_t(t / win);
    if (detail::unit(seed * 53u + i * 11u) > 0.45f) return {};
    const float in = float(t - double(i) * win), at = 0.2f + 1.0f * detail::unit(seed * 17u + i * 5u);
    const float x = (in - at) / 0.25f;
    if (x <= 0.0f || x >= 1.0f) return {};
    const float e = std::sin(3.14159265f * x);
    const float ax = (detail::unit(seed * 3u + i) - 0.5f) * 2.0f, ay = (detail::unit(seed * 29u + i) - 0.6f) * 1.2f;
    return { kDartMost * ax * e, 0.5f * kDartMost * ay * e };
}

}  // namespace talkcalm
