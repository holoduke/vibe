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

}  // namespace talkcalm
