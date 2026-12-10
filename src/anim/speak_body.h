#pragma once
// THE BODY OF SOMEBODY WHO SPEAKS (2026-12-10, agent "brows"; the owner: the player says his lines in a talk now, and his
// body stood as a statue while his voice was heard). Calm speaking body language from two plain inputs - is he speaking,
// and how strongly right now (0 .. 1: the stress of the syllable being said) - for whoever poses a body
// (vk_engine/player_body.cpp: the player's own, from VulkanEngine::talk_player_speaking). Plain numbers, no engine or
// animator types; tests tests/test_speak_body.cpp [speakbody].
//
// What it gives, all small and slow (the calm-talk rule, engine/talk_calm.h: the head and the eyes do the talking, the
// hands rest most of the time and never go up):
//   - NODS: the head dips with a stressed syllable - quick down (kNodIn), slower back (kNodOut), kNod radians at full
//     stress (the stress handed in x kGain). A line with no stress at all in its first kQuietAfter seconds (an unvoiced line) gets a slow nod of its own
//     every kQuietEvery seconds instead.
//   - A TILT: the head a few degrees to one side for the line, the side and the size the line's own, eased over kTiltEase;
//     level again when he has said it.
//   - ONE MOVE A LINE, a little after its first word (at): the talking hand - low, in front of the stomach - when the last
//     one began at least `gap` seconds ago, else a shift of the weight when the last of those is kShiftGap ago, else
//     nothing. The caller turns it into the animator's gesture (Gesture::Talk small and slow, Gesture::Shift).
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::anim::speak {

constexpr float kNod = 0.105f;              // radians (6 degrees) at full stress
constexpr float kGain = 2.5f;               // the stress handed in x this (a slow, low voice: its stressed syllables measure 0.2 - 0.35 in the game)
constexpr float kNodIn = 0.07f, kNodOut = 0.24f;      // seconds: down with the syllable, back after it
constexpr float kTilt = 0.075f;             // radians (4.3 degrees) at most
constexpr float kTiltEase = 0.55f;          // seconds
constexpr float kQuietAfter = 0.5f, kQuietEvery = 1.7f, kQuietNod = 0.55f;      // an unvoiced line's own nods (share of kNod)
constexpr double kShiftGap = 3.0;           // seconds between two shifts of the weight

enum Move : int { kNone = 0, kHand = 1, kShift = 2 };

struct State {
    bool     was = false;
    float    line_t = 0.0f, peak = 0.0f;    // seconds into the line; the largest stress it had so far
    float    nod = 0.0f, tilt = 0.0f, tilt_to = 0.0f;
    bool     moved = false;                 // this line's move was decided
    double   clock = 0.0, last_hand = -1e9, last_shift = -1e9;
    uint32_t lines = 0, seq = 0;
    int      move = kNone;
};

struct Out {
    float    nod = 0.0f;                    // radians, the head down
    float    tilt = 0.0f;                   // radians, the head to its right (+) or left
    int      move = kNone;                  // the last move asked for ...
    uint32_t seq = 0;                       // ... and its number: a new number is a new move
};

inline float unit(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return float(x & 0xFFFFFFu) / float(0x1000000); }

// `at`: seconds into a line its move begins; `gap`: seconds between two talking hands (talk_calm.h kLineGestureAt, kMinGap).
inline Out update(State& s, float dt, bool speaking, float energy, float at = 0.35f, float gap = 6.0f) {
    dt = std::clamp(dt, 0.0f, 0.1f);
    energy = std::clamp(energy * kGain, 0.0f, 1.0f);
    s.clock += double(dt);
    if (speaking && !s.was) {
        s.line_t = 0.0f; s.peak = 0.0f; s.moved = false; ++s.lines;
        s.tilt_to = (unit(s.lines * 2654435761u) < 0.5f ? -1.0f : 1.0f) * (0.55f + 0.45f * unit(s.lines * 40503u + 7u)) * kTilt;
    }
    s.was = speaking;
    float want = 0.0f;
    if (speaking) {
        s.line_t += dt;
        s.peak = std::max(s.peak, energy);
        want = energy;
        if (s.peak < 0.02f && s.line_t > kQuietAfter) {
            const float x = std::fmod(s.line_t - kQuietAfter, kQuietEvery) / 0.6f;      // (0.6 s down and up, then still)
            want = x < 1.0f ? kQuietNod * std::sin(3.14159265f * x) : 0.0f;
        }
        if (!s.moved && s.line_t >= at) {
            s.moved = true;
            if (s.clock - s.last_hand >= double(gap)) { s.move = kHand; s.last_hand = s.clock; ++s.seq; }
            else if (s.clock - s.last_shift >= kShiftGap) { s.move = kShift; s.last_shift = s.clock; ++s.seq; }
        }
    } else s.tilt_to = 0.0f;
    const float nod_to = kNod * want;
    s.nod += (nod_to - s.nod) * (1.0f - std::exp(-dt / (nod_to > s.nod ? kNodIn : kNodOut)));
    s.tilt += (s.tilt_to - s.tilt) * (1.0f - std::exp(-dt / kTiltEase));
    if (!speaking && std::abs(s.nod) < 1e-4f) s.nod = 0.0f;
    if (!speaking && std::abs(s.tilt) < 1e-4f) s.tilt = 0.0f;
    return { s.nod, s.tilt, s.move, s.seq };
}

}  // namespace vibe::anim::speak
