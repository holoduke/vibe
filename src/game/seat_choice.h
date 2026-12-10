#pragma once
// SITTING DOWN (2026-12-10; the owner: "sit on a beach sunbed, a chair or a bar stool with his own character"). The rules the
// game side (vk_engine/player/seat.cpp) follows, with no engine in them: which seats of the sites a player may use, which one
// the prompt offers, where his root (his feet) goes while he sits down and gets up, where he stands afterwards, where his eye
// is while seated. tests/test_seat.cpp. The seats themselves are the NPC world's (npc::World::seat_list): no second list.
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace vibe::game::seat {

enum Kind : int { Chair = 0, Stool = 1, Sunbed = 2, Towel = 3 };

// A site file's seat kind ("seat <kind> x y z yaw" of the .nav files) as a player's seat; -1: not one for a player (a desk at
// work, a guard's seat, the spotters' benches at their scopes).
inline int kind_of(const std::string& k) {
    if (k == "stool") return Stool;
    if (k == "sunbed") return Sunbed;
    if (k == "towel") return Towel;
    if (k == "chair" || k == "bench" || k == "booth" || k == "picnic" || k == "sofa" || k == "wait" || k == "meet" || k == "brief") return Chair;
    return -1;
}
inline bool lying(int kind) { return kind == Sunbed || kind == Towel; }

constexpr float kReach = 1.5f;        // the prompt: the seat point within this (level) of the feet ...
constexpr float kReachBed = 1.9f;     // ... a sunbed's or a towel's (the bed is 2 m long, its seat point near the middle)
constexpr float kFacing = 0.35f;      // ... and roughly ahead: the cosine between the level look and the way to it (right by it: any)
constexpr float kSitTime = 1.2f, kLieTime = 1.8f, kLeaveTime = 1.0f;      // seconds: sitting down (approach, turn, sit), lying down, getting up
inline float sit_time(int kind) { return lying(kind) ? kLieTime : kSitTime; }

inline glm::vec3 fwd_of(float yaw) { return glm::vec3(std::sin(yaw), 0.0f, -std::cos(yaw)); }
inline glm::vec3 right_of(float yaw) { return glm::vec3(std::cos(yaw), 0.0f, std::sin(yaw)); }
inline float smooth(float a, float b, float t) { const float x = std::clamp((t - a) / std::max(b - a, 1e-6f), 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }
inline float angle_lerp(float a, float b, float t) {
    float d = std::fmod(b - a, 6.2831853f);
    if (d > 3.14159265f) d -= 6.2831853f;
    if (d < -3.14159265f) d += 6.2831853f;
    return a + d * t;
}

struct Spot {
    glm::vec3 p{0.0f};      // the seat's top at the seat point (npc::World::SeatInfo::p)
    float yaw = 0.0f;       // the way the seated face
    int kind = -1;          // Kind, -1: not a player's
    bool free = true;       // nobody on it, nobody on his way to it, no other player's
};

// The seat the prompt offers: free, on this floor (its top 0.3 m under .. 1.2 m over the feet), within reach, roughly ahead
// of the look; of those the nearest, the one looked at more straight preferred. -1: none.
inline int choose(const std::vector<Spot>& seats, glm::vec3 feet, glm::vec3 look) {
    glm::vec2 l(look.x, look.z);
    const float ll = glm::length(l);
    l = ll > 1e-4f ? l / ll : glm::vec2(0.0f);
    int best = -1;
    float bs = 1e9f;
    for (size_t i = 0; i < seats.size(); ++i) {
        const Spot& s = seats[i];
        if (!s.free || s.kind < 0) continue;
        const float up = s.p.y - feet.y;
        if (up < -0.3f || up > 1.2f) continue;
        const glm::vec2 d(s.p.x - feet.x, s.p.z - feet.z);
        const float dl = glm::length(d);
        if (dl > (lying(s.kind) ? kReachBed : kReach)) continue;
        const float c = dl > 1e-3f ? glm::dot(d / dl, l) : 1.0f;
        if (dl > 0.6f && c < kFacing) continue;
        const float score = dl - 0.8f * c;
        if (score < bs) { bs = score; best = int(i); }
    }
    return best;
}

// Where the player's root (his feet) is while he sits: on a chair or a stool 0.30 m in front of the seat point (where a seated
// person's feet are), on a sunbed or a towel under the seat point - on the floor he stood on (`floor_y`, kept within a metre
// under the seat's top).
inline glm::vec3 seated_root(const Spot& s, float floor_y) {
    const float y = std::clamp(floor_y, s.p.y - 1.0f, s.p.y);
    const glm::vec3 at = lying(s.kind) ? s.p : s.p + fwd_of(s.yaw) * 0.30f;
    return glm::vec3(at.x, y, at.z);
}

// THE APPROACH (phase 0 .. 1 of sit_time): the root goes from where he stood to seated_root over the first 60 %, he turns to the
// seat's way over 10 .. 70 %; the rest is the clip's sitting down (the root stays).
struct Path { glm::vec3 from{0.0f}; float from_yaw = 0.0f; glm::vec3 to{0.0f}; float to_yaw = 0.0f; };
inline glm::vec3 approach_root(const Path& p, float phase) { return glm::mix(p.from, p.to, smooth(0.0f, 0.6f, phase)); }
inline float approach_yaw(const Path& p, float phase) { return angle_lerp(p.from_yaw, p.to_yaw, smooth(0.1f, 0.7f, phase)); }
// GETTING UP (leave_phase 0 .. 1 of kLeaveTime): the clip's standing up over the first 40 % (the root stays), then the step to
// where he stands.
inline glm::vec3 leave_root(glm::vec3 seated, glm::vec3 stand, float lp) { return glm::mix(seated, stand, smooth(0.4f, 1.0f, lp)); }
// How far down into the seat the body is (0 standing .. 1 seated): what the eye's height follows until the pose gives the head.
inline float down(float phase, bool leaving, float leave_phase) { return leaving ? 1.0f - smooth(0.0f, 0.55f, leave_phase) : smooth(0.5f, 1.0f, phase); }

// WHERE HE STANDS AFTER GETTING UP: the first free of the places round the seat, by its kind - in front of a chair, behind a
// stool (the counter is in front of it), beside a sunbed or a towel, then the other sides - and last where he stood before he
// sat down. `free(feet)`: the body fits there (no furniture, nobody). found = false: none was free - where he came from.
inline std::vector<glm::vec3> stand_candidates(const Spot& s, float floor_y) {
    const glm::vec3 f = fwd_of(s.yaw), r = right_of(s.yaw), base = seated_root(s, floor_y);
    const glm::vec3 c(s.p.x, base.y, s.p.z);
    std::vector<glm::vec3> o;
    switch (s.kind) {
    case Stool:  for (glm::vec3 d : { -f * 0.72f, -f * 0.6f + r * 0.6f, -f * 0.6f - r * 0.6f, r * 0.78f, -r * 0.78f }) o.push_back(c + d); break;
    case Sunbed: for (glm::vec3 d : { r * 0.76f, -r * 0.76f, r * 0.76f + f * 0.5f, -r * 0.76f + f * 0.5f, f * 1.45f, -f * 1.40f }) o.push_back(c + d); break;
    case Towel:  for (glm::vec3 d : { r * 0.80f, -r * 0.80f, f * 1.35f, -f * 1.00f }) o.push_back(c + d); break;
    default:     for (glm::vec3 d : { f * 0.72f, f * 0.6f + r * 0.6f, f * 0.6f - r * 0.6f, r * 0.78f, -r * 0.78f, -f * 0.80f }) o.push_back(c + d); break;
    }
    return o;
}
inline glm::vec3 stand_spot(const Spot& s, float floor_y, glm::vec3 came_from, const std::function<bool(glm::vec3)>& free, bool* found = nullptr) {
    for (const glm::vec3& p : stand_candidates(s, floor_y))
        if (free(p)) { if (found) *found = true; return p; }
    if (found) *found = free(came_from);
    return came_from;
}

// THE EYE OF SOMEBODY SEATED THERE (first person, until the pose gives the head: PlayerSeat's consumer calls
// VulkanEngine::seat_pose_eye): over a chair's or a stool's seat point; lying, up the raised back (engine/lying_pose.h: the hips
// 0.13 m head-ward of the seat point on a sunbed, the trunk 36 + 22 degrees back from upright; on a towel 64 + 14).
inline glm::vec3 seated_eye(const Spot& s) {
    const glm::vec3 up(0.0f, 1.0f, 0.0f), f = fwd_of(s.yaw);
    if (!lying(s.kind)) return s.p + up * 0.74f - f * 0.04f;
    const bool towel = s.kind == Towel;
    const float a = glm::radians(towel ? 78.0f : 58.0f);
    const glm::vec3 hips = s.p + f * (towel ? 0.0f : -0.13f) + up * 0.105f;
    const glm::vec3 t = up * std::cos(a) - f * std::sin(a), n = f * std::cos(a) + up * std::sin(a);
    return hips + t * 0.66f + n * 0.09f;
}
// The look he settles into (first person): seated, as he was (the turn to the seat's way is the approach's); lying back on a
// sunbed a little up and forward - over his feet to the sea; on a towel up into the sky ahead. Radians, as Player::pitch.
inline float settle_pitch(int kind, float pitch) { return kind == Sunbed ? 0.18f : kind == Towel ? 0.55f : pitch; }
// How far he may turn the look from the seat's way while seated (first person): the neck's and the trunk's turn.
inline float look_limit(int kind) { return lying(kind) ? glm::radians(80.0f) : glm::radians(110.0f); }

}  // namespace vibe::game::seat
