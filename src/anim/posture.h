#pragma once
// POSTURE OF THE BODY SEEN FROM OUTSIDE (2026-12-02; the owner: "our posture while walking - it must
// really be AAA"). Pure helpers for CharacterAnimator (character_animator.cpp upper_body / arms /
// pelvis_and_warp), kept here so they can be tested on their own (tests/anim/test_posture.cpp).
//
//   * The trunk's forward lean is a property of the PACE, not of whichever take is playing: the
//     captures lean anywhere from 9 to 48 degrees at the same speed. trunk_lean_target gives the
//     lean for a speed and direction; the animator moves the slow part of the clip's lean onto it and
//     keeps the step-to-step rocking.
//   * high_pass splits a joint's turn into its slow part (where it is held) and its fast part (the
//     swing of the gait): the head is steadied by taking most of the fast part out, the chest's twist
//     under a rifle held in both hands is damped, and the rifle at the ready takes the chest's swing
//     instead of floating fixed in the view.
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::anim {

struct TrunkLean {
    // radians of forward lean of the trunk (base of the spine -> neck) at these speeds, moving forward
    float walk = 0.07f, run = 0.15f, sprint = 0.23f;        // about 4, 8.6 and 13 degrees
    float walk_speed = 1.5f, run_speed = 4.0f, sprint_speed = 6.8f;
    float side_share = 0.5f;                                // ... moving sideways or backward: this share of it
};

// The lean wanted at `speed` (m/s), `forward` the part of it straight ahead (m/s; negative backward).
inline float trunk_lean_target(const TrunkLean& p, float speed, float forward) {
    if (speed <= 1e-3f) return 0.0f;
    float l;
    if (speed <= p.walk_speed) l = p.walk * speed / p.walk_speed;
    else if (speed <= p.run_speed) l = p.walk + (p.run - p.walk) * (speed - p.walk_speed) / (p.run_speed - p.walk_speed);
    else l = p.run + (p.sprint - p.run) * std::min((speed - p.run_speed) / (p.sprint_speed - p.run_speed), 1.25f);
    const float fwd = std::clamp(forward / speed, 0.0f, 1.0f);
    return l * (p.side_share + (1.0f - p.side_share) * fwd);
}

// Low-pass `lp` toward `q` with time constant `tau` (seconds) and return the fast part: q * inverse(lp).
// (`lp` follows the shortest way round; a first call should start it at q.)
inline glm::quat high_pass(glm::quat& lp, const glm::quat& q, float dt, float tau) {
    const float k = tau > 1e-4f ? 1.0f - std::exp(-std::max(dt, 0.0f) / tau) : 1.0f;
    glm::quat qq = q;
    if (glm::dot(lp, qq) < 0.0f) qq = -qq;
    lp = glm::normalize(glm::slerp(lp, qq, k));
    glm::quat h = qq * glm::inverse(lp);
    if (h.w < 0.0f) h = -h;
    return glm::normalize(h);
}

// The yaw (radians, + to the right) a turn gives the model's forward (-z).
inline float yaw_of_turn(const glm::quat& q) {
    const glm::vec3 f = q * glm::vec3(0.0f, 0.0f, -1.0f);
    return std::atan2(f.x, -f.z);
}

// A share of a turn (0 = none, 1 = all of it), the short way round.
inline glm::quat turn_share(const glm::quat& q, float k) {
    return glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), q.w < 0.0f ? -q : q, std::clamp(k, 0.0f, 1.0f));
}

// STANDING TALL (2026-12-09, the owner: "make sure our player's posture when talking to an NPC is more upright. He
// looks a bit down now. Make it also a stronger character."). The idle takes stand as tired people do: the back a
// little round, the shoulders forward, the head carried in front of the chest. `presence` 0 .. 1 (the caller's: a
// talk's film camera is on him) puts a small constant correction on whatever is played: the back straightened from
// the bottom up and the chest opened (extension, radians per joint), the neck drawn back over the shoulders, the
// shoulder girdle back; the head is turned DOWN again by all the back and neck gave, less a little for the chin - so
// the eyes stay where the look has them, level. Far inside every joint's range (joint_limits.h: the spine extends
// 25 - 30 degrees; this is 11 over three joints).
struct Upright { float spine = 0.0f, spine1 = 0.0f, spine2 = 0.0f, neck = 0.0f, head = 0.0f, shoulders_back = 0.0f; };
inline Upright upright_turns(float presence) {
    const float k = std::clamp(presence, 0.0f, 1.0f);
    Upright u;
    u.spine = 0.05f * k; u.spine1 = 0.07f * k; u.spine2 = 0.07f * k;       // (about 3, 4 and 4 degrees back)
    u.neck = 0.06f * k;                                                     // (the neck over the shoulders)
    u.head = -(u.spine + u.spine1 + u.spine2 + u.neck) + 0.045f * k;        // (level again, the chin 2.5 degrees up)
    u.shoulders_back = 0.11f * k;                                           // (6 degrees: the shoulder joints 1.5 - 2 cm back)
    return u;
}

}  // namespace vibe::anim
