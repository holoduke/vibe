#pragma once
// VIBE_LOG_TALK_ARMS=<metres> (2026-12-08, agent "calm"; the owner: "when people talk, don't let the arms move so
// erratically"): the arms of everybody who stands still within that distance of the player, measured every frame and
// summed up per body every 5 s of game time: the peak and 95th-percentile angular speed of the
// shoulder (upper arm against the collarbone), the elbow (forearm against the upper arm) and the wrist (hand against
// the forearm) in deg/s, the hands' speed against the chest (m/s), how often the body's clip changed and how often a
// gesture began (per minute), and which clips it played. Talk scenes: docs/animation/actions.md "Calm talk".
#include "anim/character_animator.h"
#include "engine/log.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace vibe::talkarms {

inline float radius() {
    static const float r = std::getenv("VIBE_LOG_TALK_ARMS") ? float(std::atof(std::getenv("VIBE_LOG_TALK_ARMS"))) : 0.0f;      // VIBE_LOG_TALK_ARMS=<metres>: arm joint speeds (peak, p95), clip changes and gestures per minute of who stands still that near, every 5 s
    return r;
}

struct Body {
    bool   have = false;
    glm::quat q[6]{};                       // l/r upper arm, forearm, hand: local to their parents in the chain
    glm::vec3 hand[2]{};
    std::vector<float> sp[3], hs;           // shoulder, elbow, wrist (deg/s); hands (m/s)
    int    last_clip = -2, last_gest = 0, switches = 0, gestures = 0;
    float  seconds = 0.0f;
    std::set<std::string> clips;
    glm::vec3 at{0.0f};
    uint64_t last_frame = 0;
};

inline std::map<uint32_t, Body>& bodies() { static std::map<uint32_t, Body> b; return b; }

inline float pct(std::vector<float> v, float p) {
    if (v.empty()) return 0.0f;
    const size_t k = std::min(v.size() - 1, size_t(p * float(v.size() - 1) + 0.5f));
    std::nth_element(v.begin(), v.begin() + long(k), v.end());
    return v[k];
}

inline void report() {
    for (auto& [id, b] : bodies()) {
        if (b.seconds < 2.0f) continue;
        std::string cl;
        for (const std::string& c : b.clips) cl += (cl.empty() ? "" : ",") + c;
        const float mins = b.seconds / 60.0f;
        log::infof("[talk-arms] body %u: %.0f s, clip changes %.1f/min, gestures %.1f/min; peak / p95 deg/s shoulder %.0f / %.0f, elbow %.0f / %.0f, wrist %.0f / %.0f; hands %.2f / %.2f m/s; at (%.1f %.1f); clips %s",
                   id, double(b.seconds), double(b.switches / mins), double(b.gestures / mins),
                   double(pct(b.sp[0], 1.0f)), double(pct(b.sp[0], 0.95f)), double(pct(b.sp[1], 1.0f)), double(pct(b.sp[1], 0.95f)),
                   double(pct(b.sp[2], 1.0f)), double(pct(b.sp[2], 0.95f)), double(pct(b.hs, 1.0f)), double(pct(b.hs, 0.95f)), double(b.at.x), double(b.at.z), cl.c_str());
    }
}

// One body, one frame (after it was posed). `fresh`: a body just given to this person (no step from before).
inline void frame(uint32_t id, const anim::CharacterAnimator& an, const anim::CharacterAnimationInput& in, bool fresh, uint64_t frame_no, glm::vec3 at) {
    const float dt = in.dt;
    if (dt <= 1e-4f) return;
    const auto& rig = an.set().runtime->rig();
    const auto M = an.model();
    using R = anim::Role;
    const int ch = rig[R::Spine2];
    const int j[2][4] = { { rig[R::LeftShoulder], rig[R::LeftArm], rig[R::LeftForeArm], rig[R::LeftHand] },
                          { rig[R::RightShoulder], rig[R::RightArm], rig[R::RightForeArm], rig[R::RightHand] } };
    if (ch < 0) return;
    for (const auto& s : j) for (int q : s) if (q < 0 || size_t(q) >= M.size()) return;
    // (who is talked to - talk.cpp's look id 4242 - is counted apart from the same body before and after the talk: id + 1000000)
    Body& b = bodies()[id + (in.look_id == 4242u ? 1000000u : 0u)];
    b.at = at;
    if (fresh || frame_no != b.last_frame + 1) b.have = false;      // (not measured every frame: no step from the last one)
    b.last_frame = frame_no;
    auto rot = [&](int q) { return glm::normalize(glm::quat_cast(glm::mat3(M[size_t(q)]))); };
    glm::quat now[6];
    glm::vec3 hand[2];
    const glm::vec3 c(M[size_t(ch)][3]);
    for (int s = 0; s < 2; ++s) {
        for (int k = 0; k < 3; ++k) now[s * 3 + k] = glm::inverse(rot(j[s][k])) * rot(j[s][k + 1]);
        hand[s] = glm::vec3(M[size_t(j[s][3])][3]) - c;
    }
    if (b.have) {
        for (int s = 0; s < 2; ++s) {
            for (int k = 0; k < 3; ++k) {
                const float d = std::min(1.0f, std::abs(glm::dot(now[s * 3 + k], b.q[s * 3 + k])));
                b.sp[k].push_back(glm::degrees(2.0f * std::acos(d)) / dt);
                static int spikes = 0;      // (a joint over 720 deg/s in a frame: what played then - at most 60 lines)
                if (b.sp[k].back() > 720.0f && spikes < 60) {
                    ++spikes;
                    log::infof("[talk-arms] spike body %u: %s %s %.0f deg/s; %s at %.2f s (before: clip %d), gesture %d (w %.2f), look id %u", id, s ? "right" : "left",
                               k == 0 ? "shoulder" : k == 1 ? "elbow" : "wrist", double(b.sp[k].back()), in.action_clip >= 0 ? an.set().runtime->clip(in.action_clip).name.c_str() : "(stand)",
                               double(in.action_time), b.last_clip, int(an.gesture()), double(an.gesture_weight()), in.look_id);
                }
            }
            b.hs.push_back(glm::distance(hand[s], b.hand[s]) / dt);
        }
        b.seconds += dt;
        if (in.action_clip != b.last_clip) ++b.switches;
        const int g = int(an.gesture());
        if (g != 0 && b.last_gest == 0) ++b.gestures;
    }
    if (in.action_clip >= 0) b.clips.insert(an.set().runtime->clip(in.action_clip).name);
    else b.clips.insert("(stand)");
    b.last_clip = in.action_clip;
    b.last_gest = int(an.gesture());
    for (int k = 0; k < 6; ++k) b.q[k] = now[k];
    b.hand[0] = hand[0]; b.hand[1] = hand[1];
    b.have = true;
    static uint64_t reported = 0;
    if (frame_no % 300 == 0 && frame_no != reported) { reported = frame_no; report(); }
}

}  // namespace vibe::talkarms
