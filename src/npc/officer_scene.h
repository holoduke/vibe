#pragma once
// THE OFFICER AT A SCENE (2026-12-05; the owner: "when police comes. somebody steps out but walks to a point that
// doesn't make sense. let it actively go to the place where something happened. and maybe check his/her phone").
//
// WHAT IT WAS (npc_traffic.cpp step_officer, the root): the car stops `stand_off` short of the place - the incident's
// radius + 30 m (security.cpp) - and its officer walked to a POST fixed to the CAR: 5.4 m ahead of it and 3 m to its
// right ("on the verge, looking back up the road"). Only off the course, with the place 14 - 90 m from the car's stop
// and nothing between, did he walk toward it, and then stopped 7 m short. So mostly he stood beside the road 25 -
// 40 m from the body, the wreck or the hole, looking the other way.
//
// NOW: the place itself is the goal. officer_goal walks the straight line from where he leaves the car to the place
// and stops at kStandOff from it (the incident's radius more for a crater or a wreck: never in the hole); where the
// line meets something he cannot walk through (a wall, a fence, a step of more than kStep - the caller's `clear`),
// he stops at the last good point on it - never back at a post by the car. Further than kReach: as far as kReach.
// THERE (officer_beat, a fixed round by time, each officer at a moment of his own): he looks round the scene (his
// head and body turning over the place), goes down on a knee at it when it is small and near (a body: kneel within
// kKneelR - a crater or a wreck he only looks at), talks into the phone / radio (the phone in his hand), points at
// it, looks round again. When the scene is given up he walks back to the car the way he came.
// The renderer needs nothing new: the beats are the crowd's ways of standing round a body (npc/crowd.h manners:
// kRingWatch, kRingKneel, kRingPhone, kRingPoint) and Item::Phone in the hand. No engine types: tests/test_officer_scene.cpp.
#include <cmath>
#include <cstdint>

#include <glm/glm.hpp>

#include "npc/crowd.h"

namespace vibe::npc {

constexpr float kOfficerStandOff = 1.3f;     // m from a body (or a point) he stops at
constexpr float kOfficerReach = 120.0f;      // m: no further from where he left the car
constexpr float kOfficerKneelR = 2.0f;       // a place this small (its radius) and he this near: he kneels at it
constexpr float kOfficerStep = 1.0f;         // m: a rise from one metre of the line to the next he does not walk up

// Where he goes: from `from` toward `place` (radius `radius`), as far as `clear(p)` - the caller's: can he stand at
// p (the ground's height at it, no wall there) - says the line is good, in steps of 0.5 m; stops kOfficerStandOff
// (+ the radius) short of the place. `clear` takes (point, the point before it) and says whether the step between
// them can be walked.
template <class Clear>
glm::vec3 officer_goal(glm::vec3 from, glm::vec3 place, float radius, Clear&& clear) {
    const glm::vec2 d(place.x - from.x, place.z - from.z);
    const float L = glm::length(d);
    const float stop = kOfficerStandOff + std::fmax(radius, 0.0f);
    if (L <= stop + 0.05f) return from;
    const glm::vec2 u = d / L;
    const float want = std::fmin(L - stop, kOfficerReach);
    glm::vec3 last = from;
    for (float a = 0.5f; ; a += 0.5f) {
        const float s = std::fmin(a, want);
        const glm::vec3 p(from.x + u.x * s, from.y, from.z + u.y * s);
        if (!clear(p, last)) break;
        last = p;
        if (s >= want) break;
    }
    return last;
}

// One beat of his time at the scene.
struct OfficerBeat {
    uint8_t manner = kRingWatch;   // npc/crowd.h: kRingWatch (looks), kRingKneel, kRingPhone, kRingPoint
    bool    phone = false;         // the phone in his hand (Item::Phone)
    float   look = 0.0f;           // radians his body turns off the line to the place (looking round)
};
// t: seconds since he got there; seed: his own number (each officer at his own moment); kneel: the place is small
// and he is near it. The round: look round 6 s, kneel 7 s (or look on), phone 9 s, point 4 s, look round 6 s.
inline OfficerBeat officer_beat(float t, uint32_t seed, bool kneel) {
    constexpr float kRound = 32.0f;
    const float u = std::fmod(std::fmax(t, 0.0f), kRound);      // (every round starts with the look; the seed sets the sweep's phase)
    uint32_t h = seed * 0x9E3779B1u; h ^= h >> 15; h *= 0x85EBCA77u; h ^= h >> 13;
    const float wobble = float(h >> 24) / 255.0f;                     // 0..1, his own
    OfficerBeat b;
    if (u < 6.0f) {                                // looking round the place: a slow sweep either side of it
        b.manner = kRingWatch;
        b.look = 1.1f * std::sin((u / 6.0f) * 6.2831853f + wobble * 6.2831853f);
    } else if (u < 13.0f) {                        // down at it
        b.manner = kneel ? kRingKneel : kRingWatch;
        b.look = kneel ? 0.0f : 0.5f * std::sin((u - 6.0f) * 0.9f);
    } else if (u < 22.0f) {                        // on the phone (the radio): reporting, looking at the place
        b.manner = kRingPhone; b.phone = true;
        b.look = 0.35f * std::sin((u - 13.0f) * 0.5f + wobble);
    } else if (u < 26.0f) {                        // pointing at it
        b.manner = kRingPoint;
    } else {                                       // looking round again, the other way
        b.manner = kRingWatch;
        b.look = -1.1f * std::sin(((u - 26.0f) / 6.0f) * 6.2831853f + wobble * 6.2831853f);
    }
    return b;
}

// OFF THE LANE BEFORE IT STANDS (2026-12-10, the queue at the service station - traced to ONE car: it stood 16 s with a
// police car at its scene as its lead, 2.5 m beside its nose, and the cars behind it with it; nobody may pass there,
// by the station's mouths). A unit at its scene (or stopped where the hunt held it up, World::police_stop) asks for the
// shoulder, kCallLat, but it braked to a stand before its sideways move was done - and a standing car cannot move
// sideways: it stood for the whole hold with a part of its body in the lane, its own officer out, the lane closed.
// Now it rolls on at a crawl, steering over, until it is on the shoulder - with its officer still in it (he gets out
// when it stands), and no more than kPullOverRun metres past its stopping place; what is ahead of it still stops it
// (the traffic's rules, the guard). `lat`: how far right of the centre line it is; `ahead`: metres to its stopping
// place (past it: < 0). The speed to ask for - or a negative number: stand.
constexpr float kPullOverRun = 20.0f;
constexpr float kPullOverV = 2.0f;
constexpr float kPullOverTol = 0.06f;      // (to 4.34 of kCallLat 4.4: the traffic stops for anything within its own half width + 1.37 m of its lane's middle - 1.9 + 1.02 + 1.37 = 4.29)
inline float call_pull_over(float lat, float call_lat, float ahead, bool officer_in) {
    if (!officer_in || ahead < -kPullOverRun || lat >= call_lat - kPullOverTol) return -1.0f;
    return kPullOverV;
}

}  // namespace vibe::npc
