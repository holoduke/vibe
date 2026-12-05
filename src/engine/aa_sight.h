#pragma once
// THE AIR DEFENCE'S LINE OF SIGHT (2026-12-05; the owner: "anti aircraft is trying to shoot through a
// mountain"). Pure logic, no engine: which aircraft a gun or a launcher may engage, how often it looks,
// and the march of a sight line over a height field. aa.cpp feeds it the ground as drawn (car_ground)
// and the physics' static ray (buildings, rocks, bridges, trees); tests/test_aa_sight.cpp tests it.
//
// Rules:
//  - A gun looks every kPeriod seconds, not every frame; the guns' first looks are spread over one
//    period by their number (golden-ratio steps), so many guns never look in the same frame.
//  - A look tests at most kMaxTests sight lines: the target it holds first (no flip-flop between two
//    aircraft at nearly one distance), then the others nearest first.
//  - A target behind cover is not fired at. The turret keeps following where it went for kMemory
//    seconds (a crew waits for it to come out on the other side), then gives it up and stands still.
//  - Seen again on a later look: engaged again at once.

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe::aasight {

constexpr float    kPeriod   = 0.3f;     // s between two looks of one gun (about 3 a second)
constexpr float    kMemory   = 2.5f;     // s the turret follows a target gone behind cover
constexpr int      kMaxTests = 3;        // sight lines tested per look at most
constexpr uint32_t kNone     = 0xFFFFFFFFu;

// One gun's (or launcher's) state of sight.
struct Sight {
    float    next = -1.0f;        // clock time of its next look (< 0: not scheduled yet)
    uint32_t id = kNone;          // the aircraft it engages or follows
    bool     clear = false;       // the last look saw it: may fire
    float    hidden_t = 0.0f;     // s since it went behind cover
};

// Gun number i's first look: spread over one period.
inline float phase(size_t i) {
    const float f = float(i) * 0.6180340f;
    return (f - std::floor(f)) * kPeriod;
}

// True when gun i looks this frame (then schedules the next look). A long frame never makes it look
// twice; a clock that jumped far ahead does not make it look every frame to catch up.
inline bool due(Sight& s, float now, size_t i) {
    if (s.next < 0.0f) s.next = now + phase(i);
    if (now < s.next) return false;
    s.next += kPeriod;
    if (s.next <= now) s.next = now + kPeriod;
    return true;
}

// A sight line from a to b over a height field ground(x, z): false where the line passes under the
// ground. The first `skip` metres are not tested (the gun's own hull and the ground it stands on).
// Steps grow with the line's height over the ground (step = half the clearance, between min_step and
// max_step): only ground rising steeper than 2:1 (63 degrees) over a whole step could hide between
// two samples.
template <class Ground>
bool heightfield_clear(glm::vec3 a, glm::vec3 b, Ground&& ground, float skip = 6.0f,
                       float min_step = 6.0f, float max_step = 60.0f, int* samples = nullptr,
                       glm::vec3* where = nullptr) {
    const glm::vec3 d = b - a;
    const float len = glm::length(d);
    if (len <= skip) return true;
    const glm::vec3 u = d / len;
    float t = skip;
    int n = 0;
    while (t < len) {
        const glm::vec3 p = a + u * t;
        const float clearance = p.y - float(ground(p.x, p.z));
        ++n;
        if (clearance < 0.0f) { if (samples) *samples = n; if (where) *where = p; return false; }
        t += std::clamp(clearance * 0.5f, min_step, max_step);
    }
    if (samples) *samples = n;
    return true;
}

// An aircraft the gun could engage (alive, in range, above its horizon): its id and distance.
struct Candidate { uint32_t id; float dist; };

// One look. `cands` in any order; sees(id) tests the sight line to that aircraft. Returns the new
// state's id and clear (the caller keeps the clock and hidden_t: step()).
struct Look { uint32_t id = kNone; bool clear = false; int tests = 0; };

template <class Sees>
Look look(uint32_t held, std::vector<Candidate> cands, Sees&& sees, int max_tests = kMaxTests) {
    std::sort(cands.begin(), cands.end(), [](const Candidate& x, const Candidate& y) { return x.dist < y.dist; });
    Look out;
    bool held_there = false;
    for (const Candidate& c : cands) if (c.id == held && held != kNone) held_there = true;
    if (held_there) {                               // the one it holds first
        ++out.tests;
        if (sees(held)) { out.id = held; out.clear = true; return out; }
    }
    for (const Candidate& c : cands) {              // then the others, nearest first
        if (c.id == held) continue;
        if (out.tests >= max_tests) break;
        ++out.tests;
        if (sees(c.id)) { out.id = c.id; out.clear = true; return out; }
    }
    if (held_there) { out.id = held; out.clear = false; }       // behind cover: follow it, do not fire
    return out;
}

// Puts a look into the state; between looks call step(s, dt, nullptr) every frame to age a hidden
// target. Returns true when the state changed between seen and not seen (for the log).
inline bool step(Sight& s, float dt, const Look* lk) {
    bool changed = false;
    if (lk) {
        changed = lk->clear != s.clear || (lk->clear && lk->id != s.id);
        if (lk->id != s.id || lk->clear) s.hidden_t = 0.0f;
        s.id = lk->id;
        s.clear = lk->clear;
    }
    if (s.id != kNone && !s.clear) {
        s.hidden_t += dt;
        if (s.hidden_t > kMemory) { s.id = kNone; s.hidden_t = 0.0f; }
    }
    return changed;
}

}  // namespace vibe::aasight
