#pragma once
// CROWD AVOIDANCE (2026-12-10, navigation round 2; docs/ARCHITECTURE.md "Navigation"): how somebody on foot picks the
// velocity that takes him where he wants to go without walking into the people round him - sampled velocities, the way
// Detour's crowd does it (DetourObstacleAvoidance), as one plain function of numbers (no world): tests/test_nav.cpp.
//
// The candidates: the velocity he wants, standing still, and two rings of twelve directions (half and full pace) turned
// to the way he wants to go. Each is scored by
//   how far it is from what he wants (w_des) and from what he does now (w_cur: no jitter from one step to the next),
//   the time until it would touch somebody (w_toi: 1 / (0.1 + t / horizon)) - RECIPROCAL: each of the two is taken to
//   do half of the getting out of the way (2 v - v_now - v_other), so two who meet pass without a dance,
//   and, while somebody is in the way within the horizon, a bias to pass him on the right (w_side).
// The lowest score wins. 26 candidates x the neighbours (at most kAvoidNb): about a microsecond a walker.
#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

namespace vibe::npc {

constexpr int kAvoidNb = 10;                     // neighbours looked at (the nearest)
constexpr float kAvoidRange = 4.0f;              // m: who is nearer than this is a neighbour

struct AvoidNb { glm::vec2 p{0.0f}, v{0.0f}; float r = 0.34f; };
struct AvoidParams { float horizon = 2.2f, w_des = 2.0f, w_cur = 0.6f, w_side = 0.6f, w_toi = 2.5f; };

// The first time (>= 0) at which a point at `rel` moving at `v` comes within R of the origin; 1e9 never. Inside already: 0.
inline float avoid_sweep(glm::vec2 rel, glm::vec2 v, float R) {
    const float c = glm::dot(rel, rel) - R * R;
    if (c <= 0.0f) return 0.0f;
    const float a = glm::dot(v, v), b = glm::dot(rel, v);
    if (a < 1e-8f || b >= 0.0f) return 1e9f;     // (not moving toward it)
    const float disc = b * b - a * c;
    if (disc < 0.0f) return 1e9f;
    return (-b - std::sqrt(disc)) / a;
}

// p: where he is; v_cur: his velocity now; v_des: the one he wants (its length his pace); r: his radius; v_max: his
// fastest. nb: the people round him (their places and velocities). The velocity to walk at.
inline glm::vec2 avoid_velocity(glm::vec2 p, glm::vec2 v_cur, glm::vec2 v_des, float r, float v_max, const AvoidNb* nb, int n, const AvoidParams& P = {}) {
    if (n <= 0 || v_max < 1e-3f) return v_des;
    const float ld = glm::length(v_des);
    const glm::vec2 fwd = ld > 1e-3f ? v_des / ld : (glm::length(v_cur) > 1e-3f ? glm::normalize(v_cur) : glm::vec2(0.0f, -1.0f));
    const glm::vec2 right(-fwd.y, fwd.x);              // (npc_people.cpp steer_clear's "my right")
    const float inv_v = 1.0f / v_max;
    glm::vec2 best = v_des; float best_pen = 1e30f;
    auto score = [&](glm::vec2 vc) {
        float pen = P.w_des * glm::length(vc - v_des) * inv_v + P.w_cur * glm::length(vc - v_cur) * inv_v;
        if (pen >= best_pen) return;
        float tmin = P.horizon, side = 0.0f; int sn = 0;
        const float lc = glm::length(vc);
        for (int i = 0; i < n; ++i) {
            const glm::vec2 rel = p - nb[i].p;                          // (me, seen from him)
            const glm::vec2 vab = 2.0f * vc - v_cur - nb[i].v;          // (reciprocal: he does half)
            const float R = r + nb[i].r;
            float t = avoid_sweep(rel, vab, R);
            if (t == 0.0f) {                                            // (touching now: only a way apart is free)
                const float sep = glm::dot(vab, rel);
                t = sep >= 0.0f ? 1e9f : 0.0f;
            }
            if (t < P.horizon) {
                if (lc > 1e-3f) side += 0.5f * (1.0f - glm::dot(vc / lc, right));
                ++sn;
            }
            tmin = std::min(tmin, t);
        }
        if (sn) pen += P.w_side * side / float(sn);
        pen += P.w_toi * (1.0f / (0.1f + tmin / P.horizon));
        if (pen < best_pen) { best_pen = pen; best = vc; }
    };
    score(v_des);
    score(glm::vec2(0.0f));
    for (int ring = 1; ring <= 2; ++ring) {
        const float s = v_max * float(ring) * 0.5f;
        for (int k = 0; k < 12; ++k) {
            const float a = float(k) * (6.2831853f / 12.0f) + (ring == 1 ? 0.2618f : 0.0f);
            score((fwd * std::cos(a) + right * std::sin(a)) * s);
        }
    }
    return best;
}

}  // namespace vibe::npc
