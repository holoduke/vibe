#pragma once
// DRESSED FOR THE WAY HOME (2026-12-11, agent "dress"; docs/ARCHITECTURE.md "The dress rules"). The owner: a beach day
// guest walked home on the boardwalk after nine at night still in her bikini. The beach's day guests are picked from the
// `beach` rows of assets/people_mh/wear.txt (swimwear, bare chests) for as long as they live - wherever they are. Now a
// day guest off the sand, or anywhere after dusk, is drawn from the `street` rows (mh_people.h pick_home_wear) - and
// back in beachwear on the sand by day. Nothing new on the wire: every machine decides from what it has - the person's
// place against the bay's sand (engine/beach.h kSandBox) and the clock the NPC world keeps.
// THE CHANGE IS NEVER SEEN: it happens only while the person is off screen or beyond kFar from the eye; the place has
// two lines (off the sand kOut beyond its edge, on it kIn inside), the wish must hold kSettle seconds, and after a
// change the next waits kHold seconds - no back and forth.
// Pure: tests/test_beach.cpp, tag [beach][dress].
#include <algorithm>
#include <cstdint>

#include "beach.h"

namespace beachdress {

constexpr float kDusk = 20.0f, kDawn = 6.0f;     // (sunset's set begins 18:45 - engine/beach_party.h; the last day guests leave by 19:30)
constexpr float kOut = 2.0f, kIn = 3.0f;         // metres beyond / inside the sand's outline
constexpr float kFar = 40.0f;                    // beyond this from the eye a change of clothes is not made out
constexpr float kSettle = 1.5f, kHold = 30.0f;   // seconds

// How far (x, z) lies outside the bay's sand box (negative: inside).
inline float outside_sand(float x, float z) {
    const float* b = beach::kSandBox;
    return std::max(std::max(b[0] - x, x - b[2]), std::max(b[1] - z, z - b[3]));
}
inline bool dark(float hours) { return hours >= kDusk || hours < kDawn; }

struct State {
    bool  street = false;     // drawn in the street's clothes
    bool  off = false;        // off the sand (with the two lines)
    float want_for = 0.0f;    // how long the other dress has been wanted
    float since = 1e9f;       // seconds since the last change
};
// One step. `unseen`: the person is off screen or beyond kFar (the caller's view). Returns whether he wears the street's.
inline bool step(State& s, float x, float z, float hours, bool unseen, float dt) {
    const float o = outside_sand(x, z);
    if (o > kOut) s.off = true;
    else if (o < -kIn) s.off = false;
    const bool want = s.off || dark(hours);
    s.since += dt;
    if (want == s.street) { s.want_for = 0.0f; return s.street; }
    s.want_for += dt;
    if (s.want_for >= kSettle && s.since >= kHold && unseen) { s.street = want; s.want_for = 0.0f; s.since = 0.0f; }
    return s.street;
}
// A new person under this number (another agent, or first seen): dressed for where he is at once - he has not been seen in
// anything else on this machine.
inline void start(State& s, float x, float z, float hours) {
    s = State{};
    s.off = outside_sand(x, z) > 0.0f;
    s.street = s.off || dark(hours);
    s.since = 0.0f;           // (and keeps it a while: no change in his first kHold seconds)
}

}  // namespace beachdress
