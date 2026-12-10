#pragma once
// A HELD THING ON A BODY, AS DRAWN - without the engine (2026-12-10, agent "guns2"; docs/ARCHITECTURE.md "The weapon holds,
// round 2"). The animator poses the canonical skeleton; the game then puts that pose on the body's own joints and runs
// build_fit, the joint limits and the hold (player_body.cpp body_push_pose). What the owner sees is the END of that chain,
// so that is what a check has to measure: `drawn()` is the same chain, step for step, on a build's joints at rest (`g`),
// and returns the palm centres against their grip points, both wrists' bends and the collarbones' drop. Used by the unit
// tests ("[hold]", tests/anim/test_animator.cpp) and the bench's table (vibe_animbench <asset> holds).
// KEEP IN STEP with body_push_pose: a step added there is added here.
#include "anim/arm_swivel.h"
#include "anim/character_animator.h"
#include "anim/joint_limits.h"
#include "anim/shoulder_girdle.h"
#include "engine/build_fit.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace vibe::hold_probe {

// A body file's joints at rest (.qchar: "QCH1", bones of 60 bytes - name 32, parent, head, tail), times `scale`.
inline bool read_joints(const std::string& path, float scale, std::vector<glm::vec3>& head) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t hdr[16];
    bool ok = std::fread(hdr, 1, 16, f) == 16 && std::memcmp(hdr, "QCH1", 4) == 0;
    uint32_t nb = 0;
    if (ok) std::memcpy(&nb, hdr + 4, 4);
    ok = ok && nb > 0 && nb < 4096;
    head.clear();
    for (uint32_t i = 0; ok && i < nb; ++i) {
        uint8_t b[60];
        if (std::fread(b, 1, 60, f) != 60) { ok = false; break; }
        float h[3];
        std::memcpy(h, b + 36, 12);
        head.push_back(glm::vec3(h[0], h[1], h[2]) * scale);
    }
    std::fclose(f);
    return ok;
}

// THE GUN AS THE GAME GIVES IT TO AN ANIMATOR (tps.cpp held_weapon_def + tps_weapon_style), with the two models' measures as
// props.cpp load_gun logs them (gun.glb: the laser rifle, weapon 0; rifle.glb: the machine gun, weapon 2) - for the checks
// and the bench, which have no engine. KEEP IN STEP with tps.cpp.
inline void weapon_as_game(anim::WeaponDef& w, bool machine_gun, bool third_person) {
    const anim::WeaponDef d0 = anim::default_rifle();
    w.ads_shift_fp = machine_gun ? glm::vec3(-0.162f, 0.159f, -0.120f) : d0.ads_shift_fp;
    w.grip_l = machine_gun ? glm::vec3(0.1615f, -0.233f, -0.470f) : glm::vec3(0.1615f, -0.221f, -0.470f);
    w.fore_r = machine_gun ? 0.018f : 0.023f;
    w.muzzle = machine_gun ? glm::vec3(0.162f, -0.211f, -0.706f) : glm::vec3(0.162f, -0.191f, -0.703f);
    w.sight = machine_gun ? glm::vec3(0.162f, -0.159f, w.butt.z - 0.15f) : d0.sight;
    w.ready_shift = third_person ? glm::vec3(0.00f, -0.20f, -0.08f) : d0.ready_shift;
    w.ready_pitch = third_person ? -0.52f : d0.ready_pitch;
    w.ready_yaw = third_person ? 0.22f : d0.ready_yaw;
    w.hip_fire_hold = third_person ? 0.4f : d0.hip_fire_hold;
    w.recoil_duration = third_person ? 0.12f : d0.recoil_duration;
    w.eye_relief = third_person ? 0.09f : d0.eye_relief;
}

struct Out {
    float palm_off[2] = { 0.0f, 0.0f };        // m: the drawn palm centre from its grip point (left, right)
    float wrist_gap[2] = { 0.0f, 0.0f };       // m: the drawn wrist from the animator's
    float wrist_deg[2] = { 0.0f, 0.0f };       // degrees: forearm against the hand (anim/arm_swivel.h wrist_bend_deg, the skeleton's own at rest taken off)
    float clav_drop_deg[2] = { 0.0f, 0.0f };   // degrees the collarbone is under the pose's own before any reach (+ lower)
    float pron_deg[2] = { 0.0f, 0.0f };        // degrees: the forearm's pronation (+) / supination (-) from the neutral (anim/arm_swivel.h arm_twist)
    float upper_twist_deg[2] = { 0.0f, 0.0f }; // degrees: the upper arm's turn about itself against where the chest carries it
    float wrist_twist_deg[2] = { 0.0f, 0.0f }; // degrees: the hand's turn about the forearm BONE (the skin's twist at the wrist)
    std::vector<glm::mat3> R;                  // the drawn pose: model rotations from rest, and the build's joints
    std::vector<glm::vec3> P;
};

// The animator's pose as drawn on the joints `g` (empty: the canonical skeleton itself). `own_view`: the player's own view
// (the steps body_push_pose makes there only).
inline Out drawn(const anim::AnimationSet& set, const anim::CharacterAnimator& a, std::span<const glm::vec3> g_in, bool own_view) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const anim::SkeletonDef& sk = rt.skeleton();
    const anim::Rig& rig = rt.rig();
    const size_t J = size_t(sk.size());
    const std::span<const glm::mat4> m = a.model();
    Out o;
    o.R.resize(J); o.P.resize(J);
    std::vector<glm::vec3> Pc(J);
    for (size_t j = 0; j < J; ++j) { o.R[j] = glm::mat3(m[j]); Pc[j] = glm::vec3(m[j][3]); }
    const std::vector<glm::vec3>& rest = sk.rest_pos;
    const bool own = g_in.size() >= J;
    const std::span<const glm::vec3> g = own ? g_in : std::span<const glm::vec3>(rest);
    for (size_t j = 0; j < J; ++j) {
        const int p = sk.parents[j];
        if (!own) { o.P[j] = Pc[j]; continue; }
        if (p < 0) { o.P[j] = Pc[j] + o.R[j] * (g[j] - rest[j]); continue; }
        const glm::vec3 beyond = Pc[j] - Pc[size_t(p)] - o.R[size_t(p)] * (rest[j] - rest[size_t(p)]);
        o.P[j] = o.P[size_t(p)] + o.R[size_t(p)] * (g[j] - g[size_t(p)]) + beyond;
    }
    using anim::Role;
    build_fit::Limbs L;
    L.legs[0] = { rig[Role::LeftUpLeg], rig[Role::LeftLeg], rig[Role::LeftFoot] };
    L.legs[1] = { rig[Role::RightUpLeg], rig[Role::RightLeg], rig[Role::RightFoot] };
    L.arms[0] = { rig[Role::LeftArm], rig[Role::LeftForeArm], rig[Role::LeftHand] };
    L.arms[1] = { rig[Role::RightArm], rig[Role::RightForeArm], rig[Role::RightHand] };
    L.clav[0] = rig[Role::LeftShoulder]; L.clav[1] = rig[Role::RightShoulder];
    std::vector<int> below[4], below_clav[2];
    auto under = [&](size_t j, int e) { for (int x = sk.parents[j]; x >= 0; x = sk.parents[size_t(x)]) if (x == e) return true; return false; };
    for (size_t j = 0; j < J; ++j) {
        for (int k = 0; k < 4; ++k) if (under(j, k < 2 ? L.legs[k].end : L.arms[k - 2].end)) below[k].push_back(int(j));
        for (int s = 0; s < 2; ++s) if (L.clav[s] >= 0 && under(j, L.clav[s])) below_clav[s].push_back(int(j));
    }
    for (int k = 0; k < 4; ++k) L.below[k] = below[k];
    for (int s = 0; s < 2; ++s) L.below_clav[s] = below_clav[s];
    float clav_ref[2] = { 0.0f, 0.0f };
    for (int s = 0; s < 2; ++s) {
        const int c = L.clav[s], u = L.arms[s].root;
        if (c < 0 || u < 0) continue;
        const float e_clip = anim::girdle::elevation(Pc[size_t(u)] - Pc[size_t(c)]);
        clav_ref[s] = anim::girdle::elevation(o.P[size_t(u)] - o.P[size_t(c)]) + (a.debug().clav_e0[s] - e_clip);
        if (a.tuning.clav_drop_max >= 0.0f) L.clav_floor[s] = clav_ref[s] - a.tuning.clav_drop_max;
    }
    const float hand_w[2] = { a.hand_pin(0), a.hand_pin(1) };
    if (own) build_fit::fit_pose(o.R, o.P, Pc, rest, g, L, hand_w);
    glm::vec3 held_p[2]{}; glm::mat3 held_r[2]{}; float held_w[2] = { 0.0f, 0.0f };
    for (int s = 0; s < 2; ++s) {
        const int hj = L.arms[s].end;
        if (hj < 0 || hand_w[s] <= 0.0f) continue;
        held_w[s] = std::min(hand_w[s], 1.0f); held_p[s] = o.P[size_t(hj)]; held_r[s] = o.R[size_t(hj)];
    }
    {
        static const anim::limits::Table T = anim::limits::runtime_table();
        const anim::limits::Joints Jn = anim::limits::joints_of(rig);
        std::vector<glm::quat> q(J);
        anim::limits::Scratch scratch;
        for (size_t i = 0; i < J; ++i) q[i] = glm::normalize(glm::quat_cast(o.R[i]));
        if (anim::limits::clamp_pose(q, o.P, sk.parents, Jn, T, scratch))
            for (size_t i = 0; i < J; ++i) o.R[i] = glm::mat3_cast(q[i]);
        for (int s = 0; s < 2; ++s)
            if (held_w[s] > 0.0f) build_fit::clav_reach(o.R, o.P, L, s, glm::mix(o.P[size_t(L.arms[s].end)], held_p[s], held_w[s]));
        for (int s = 0; s < 2; ++s)
            if (held_w[s] > 0.0f) build_fit::hold(o.R, o.P, L.arms[s], held_p[s], held_r[s], held_w[s], below[2 + s]);
    }
    // (the elbows where the forearms line up with the held hands - build_fit.h inline_elbow; the fingers hang from the hand, which is not touched)
    const int chest = rig[Role::Spine2];
    for (int s = 0; s < 2; ++s)
        if (held_w[s] > 0.0f && a.arm_inline(s) > 0.0f && set.hand[s].ok && chest >= 0) {
            const build_fit::Limb& arm = L.arms[s];
            const size_t hj = size_t(arm.end);
            const build_fit::ArmFrame fr{ o.R[hj] * set.hand[s].a0, o.R[hj] * set.hand[s].n0, s == 0 ? -1.0f : 1.0f, o.R[size_t(chest)],
                                          own_view ? glm::vec3(0.0f) : g[size_t(arm.mid)] - g[size_t(arm.root)] };      // (the own view: the shoulder joint is the view's - no twist against the chest to keep)
            const float k = a.arm_inline(s) * held_w[s];
            build_fit::inline_elbow(o.R, o.P, arm, fr, a.arm_inline_top(s), k);
            build_fit::settle_arm(o.R, o.P, arm, g[size_t(arm.mid)] - g[size_t(arm.root)], g[size_t(arm.end)] - g[size_t(arm.mid)], k);
        }
    // ---- what is measured ----
    for (int s = 0; s < 2; ++s) {
        const anim::AnimationSet::Hand& H = set.hand[s];
        const int hj = L.arms[s].end, ej = L.arms[s].mid, c = L.clav[s], u = L.arms[s].root;
        if (hj < 0 || ej < 0) continue;
        o.wrist_gap[s] = glm::distance(o.P[size_t(hj)], Pc[size_t(hj)]);
        const int k = H.finger[1][0];
        if (k >= 0) {
            const float r0 = anim::swivel::wrist_bend_deg(rest[size_t(ej)], rest[size_t(hj)], rest[size_t(k)]);
            o.wrist_deg[s] = anim::swivel::wrist_bend_deg(o.P[size_t(ej)], o.P[size_t(hj)], o.P[size_t(k)], r0);
            // (the palm centre as the animator places a hand on a grip: 0.8 of the palm along the hand - this body's own
            //  palm - and 2.8 cm out of it)
            const float own_palm = H.palm * glm::distance(g[size_t(k)], g[size_t(hj)]) / std::max(glm::distance(rest[size_t(k)], rest[size_t(hj)]), 1e-4f);
            const glm::vec3 palm = o.P[size_t(hj)] + o.R[size_t(hj)] * (H.a0 * (own_palm * 0.80f) + H.n0 * 0.028f);
            o.palm_off[s] = glm::distance(palm, a.debug().grip_point[s]);
        }
        if (c >= 0 && u >= 0) o.clav_drop_deg[s] = glm::degrees(clav_ref[s] - anim::girdle::elevation(o.P[size_t(u)] - o.P[size_t(c)]));
        if (chest >= 0 && set.hand[s].ok) {
            const anim::swivel::ArmTwist t = anim::swivel::arm_twist(o.P[size_t(u)], o.P[size_t(ej)], o.P[size_t(hj)], o.R[size_t(hj)] * set.hand[s].n0, s == 0 ? -1.0f : 1.0f,
                                                                    o.R[size_t(chest)], g[size_t(ej)] - g[size_t(u)]);
            o.pron_deg[s] = t.pron; o.upper_twist_deg[s] = t.upper;
            // (the bones' own turns: the elbow's joint against a pure hinge - forearm bone about itself against the upper arm's -
            //  and the wrist's - hand about the forearm bone)
            const glm::vec3 f0 = glm::normalize(g[size_t(hj)] - g[size_t(ej)]);
            auto twist = [&](const glm::mat3& A, const glm::mat3& B) { glm::quat q = glm::normalize(glm::quat_cast(glm::transpose(A) * B)); if (q.w < 0.0f) q = -q; float tw = 2.0f * std::atan2(glm::dot(glm::vec3(q.x, q.y, q.z), f0), q.w); return glm::degrees(tw); };
            o.wrist_twist_deg[s] = twist(o.R[size_t(ej)], o.R[size_t(hj)]);
        }
    }
    return o;
}

}  // namespace vibe::hold_probe
