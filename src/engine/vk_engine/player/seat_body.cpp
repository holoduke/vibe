// A player's body on a seat (player/seat_body.h).
#include "engine/vk_engine/player/seat_body.h"
#include "engine/net/net_anim.h"
#include "engine/vk_engine/people/limb_world.h"
#include "game/seat_choice.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::seat_body {

namespace sc = game::seat;

namespace {
// a frame between two (rigid + one uniform scale): places mixed, turns slerped
glm::mat4 mix_frame(const glm::mat4& a, const glm::mat4& b, float t) {
    const float s = glm::length(glm::vec3(a[0]));
    auto rot = [](const glm::mat4& m) { glm::mat3 r(m); for (int k = 0; k < 3; ++k) r[k] = glm::normalize(r[k]); return glm::normalize(glm::quat_cast(r)); };
    glm::quat qa = rot(a), qb = rot(b);
    if (glm::dot(qa, qb) < 0.0f) qb = -qb;
    glm::mat4 o = glm::mat4_cast(glm::normalize(glm::slerp(qa, qb, t)));
    o = glm::scale(o, glm::vec3(glm::mix(s, glm::length(glm::vec3(b[0])), t)));
    o[3] = glm::vec4(glm::mix(glm::vec3(a[3]), glm::vec3(b[3]), t), 1.0f);
    return o;
}
constexpr float kSitFrom = 0.6f;            // (the root moves over the first 60 % of the approach: seat_choice / seat.cpp)
constexpr float kRiseTo = 0.6f;             // (getting up: the clip over the first 60 % of leave_phase; the root stays for 40 %)
}  // namespace

Result apply(const PlayerSeat& s, const anim::IAnimationRuntime& rt, glm::vec3 hips_rest, Loop& loop, float dt, bool mb_drives,
             glm::mat4& model, anim::CharacterAnimationInput& in) {
    Result r;
    if (!s.active) { loop.t = 0.0f; return r; }
    r.fwd = sc::fwd_of(s.seat_yaw);
    r.right = sc::right_of(s.seat_yaw);
    if (s.kind == sc::Sunbed || s.kind == sc::Towel) {
        const float t = sc::down(s.phase, s.leaving, s.leave_phase);
        if (t <= 0.0f) return r;
        const bool towel = s.kind == sc::Towel;
        r.lp = lying::pose(s.seat_pos, r.fwd, r.right, towel, true, 0.0f, true);
        r.lying = r.posed = true;
        const glm::mat4 lie = net::player_body_frame(r.lp.hip) * glm::translate(glm::mat4(1.0f), -hips_rest);
        model = t >= 1.0f ? lie : mix_frame(model, lie, t);
        const glm::mat4 inv = glm::inverse(model);
        auto pt = [&](glm::vec3 p) { return glm::vec3(inv * glm::vec4(p, 1.0f)); };
        in.seat_hand_l = pt(r.lp.hand[0]);
        in.seat_hand_r = pt(r.lp.hand[1]);
        in.seat_legs = 1.0f;
        in.seated = true;
        in.velocity = in.desired_velocity = glm::vec3(0.0f);
        in.action_clip = anim::kNoClip;
        in.seat_back = r.lp.back;
        in.seat_feet = true;
        in.seat_lie_l = r.lp.lie[0]; in.seat_lie_r = r.lp.lie[1];
        in.seat_heel_l = pt(r.lp.heel[0]); in.seat_ball_l = pt(r.lp.ball[0]);
        in.seat_heel_r = pt(r.lp.heel[1]); in.seat_ball_r = pt(r.lp.ball[1]);
        in.seat_fingers_l = glm::mat3(inv) * r.lp.fingers[0]; in.seat_fingers_r = glm::mat3(inv) * r.lp.fingers[1];
        in.seat_palm_l = glm::mat3(inv) * r.lp.palm[0]; in.seat_palm_r = glm::mat3(inv) * r.lp.palm[1];
        return r;
    }
    // a chair or a bar stool: clips, the hips carried onto the seat (as the NPC world's people: npc_world.cpp)
    const bool stool = s.kind == sc::Stool;
    const glm::vec3 hips_at = s.seat_pos + glm::vec3(0.0f, 0.10f, 0.0f) + (stool ? r.fwd * 0.08f : glm::vec3(0.0f));
    auto clip_at = [&](const char* name, float time, bool from_start) {
        const anim::ClipId c = rt.find_clip(name);
        if (c < 0) return false;
        in.action_clip = c;
        in.action_time = std::clamp(time, 0.0f, 1.0f) * rt.clip(c).duration;
        in.action_warp = true;
        in.action_hips = glm::vec3(glm::inverse(model) * glm::vec4(hips_at, 1.0f));
        in.action_warp_from_start = from_start;
        in.action_end_at_origin = from_start;
        in.velocity = in.desired_velocity = glm::vec3(0.0f);
        in.has_look_at = false;
        r.posed = true;
        return true;
    };
    if (s.leaving) {
        if (s.leave_phase < kRiseTo) clip_at("stand_up", s.leave_phase / kRiseTo, true);
        loop.t = 0.0f;
        return r;
    }
    if (s.phase < 1.0f) {
        if (s.phase >= kSitFrom && !mb_drives) clip_at("sit_down", sc::smooth(kSitFrom, 1.0f, s.phase), false);
        loop.t = 0.0f;
        return r;
    }
    const char* loop_nm = stool ? "bar_sit" : "sit_idle";
    const anim::ClipId c = rt.find_clip(loop_nm);
    if (c < 0) return r;
    const float dur = std::max(rt.clip(c).duration, 0.1f);
    loop.t = std::fmod(loop.t + dt, dur);
    clip_at(loop_nm, loop.t / dur, false);
    in.action_warp_full = true;
    if (stool) in.action_feet_up = true;
    return r;
}

void guard(const Result& r, const PlayerSeat& s, const glm::mat4& model, anim::limb::World& lw) {
    if (!r.lying) return;
    const limbworld::Into to{ glm::inverse(model) };
    lying::boxes(lw, to, s.seat_pos, r.fwd, r.right, s.kind == sc::Towel);
    lw.settle = r.lp.settle;
    lw.down = glm::normalize(glm::mat3(to.Mi) * glm::vec3(0.0f, -1.0f, 0.0f));
}

}  // namespace vibe::seat_body
