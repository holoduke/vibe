#pragma once
// THE COMMUTERS' LANES AS GEOMETRY (moved here from vk_engine/npc_world.cpp, 2026-12-11, agent "jx", so that a test can
// lay them on the baked roads: tests/test_signal_plan.cpp). A lane beside a road's centre line, a connector between two
// lanes, the turns at a T and at a side road's mouth - all from the roads' own points; npc_world.cpp commute_setup puts
// them together. No engine types.
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace vibe {

inline glm::vec2 cm_h(glm::vec2 a, glm::vec2 ta, glm::vec2 b, glm::vec2 tb, float x) {
    const float len = glm::distance(a, b), x2 = x * x, x3 = x2 * x;
    return (2.0f * x3 - 3.0f * x2 + 1.0f) * a + (x3 - 2.0f * x2 + x) * glm::normalize(ta) * len + (-2.0f * x3 + 3.0f * x2) * b + (x3 - x2) * glm::normalize(tb) * len;
}
inline void cm_curve(std::vector<glm::vec3>& out, glm::vec2 b, glm::vec2 tb, float y) {
    const glm::vec2 a(out.back().x, out.back().z);
    const glm::vec2 ta = glm::normalize(a - glm::vec2(out[out.size() - 2].x, out[out.size() - 2].z));
    const int n = std::max(4, int(glm::distance(a, b) / 1.5f));
    for (int i = 1; i <= n; ++i) { const glm::vec2 q = cm_h(a, ta, b, tb, float(i) / float(n)); out.push_back(glm::vec3(q.x, y, q.y)); }
}
// A lane beside a centre line: `off` metres right of the way it is driven (rev: against the points' order).
inline std::vector<glm::vec3> cm_lane(const std::vector<glm::vec3>& C, float off, bool rev, float drop) {
    std::vector<glm::vec3> out;
    const size_t n = C.size();
    for (size_t k = 0; k < n; ++k) {
        const size_t i = rev ? n - 1 - k : k;
        const size_t a = rev ? std::min(i + 1, n - 1) : (i ? i - 1 : 0), b = rev ? (i ? i - 1 : 0) : std::min(i + 1, n - 1);
        glm::vec2 t(C[b].x - C[a].x, C[b].z - C[a].z);
        if (glm::dot(t, t) < 1e-8f) continue;
        t = glm::normalize(t);
        out.push_back(C[i] + glm::vec3(-t.y, 0.0f, t.x) * off - glm::vec3(0.0f, drop, 0.0f));
    }
    return out;
}
// A point of a lane `u` metres from its start (and the way it runs there).
inline glm::vec3 cm_at(const std::vector<glm::vec3>& L, float u, glm::vec2& t) {
    for (size_t i = 1; i < L.size(); ++i) {
        const float l = glm::distance(glm::vec2(L[i].x, L[i].z), glm::vec2(L[i - 1].x, L[i - 1].z));
        if (u <= l || i + 1 == L.size()) { t = glm::normalize(glm::vec2(L[i].x - L[i - 1].x, L[i].z - L[i - 1].z)); return glm::mix(L[i - 1], L[i], std::clamp(u / std::max(l, 1e-4f), 0.0f, 1.0f)); }
        u -= l;
    }
    t = glm::vec2(0.0f, -1.0f); return L.empty() ? glm::vec3(0.0f) : L.back();
}
inline float cm_u_near(const std::vector<glm::vec3>& L, glm::vec2 q) {
    float u = 0.0f, bu = 0.0f, bd = 1e30f;
    for (size_t i = 0; i < L.size(); ++i) {
        if (i) u += glm::distance(glm::vec2(L[i].x, L[i].z), glm::vec2(L[i - 1].x, L[i - 1].z));
        const float d = glm::distance(glm::vec2(L[i].x, L[i].z), q);
        if (d < bd) { bd = d; bu = u; }
    }
    return bu;
}
// A connector: from lane A at ua to lane B at ub (a turn, a mouth).
inline std::vector<glm::vec3> cm_join(const std::vector<glm::vec3>& A, float ua, const std::vector<glm::vec3>& B, float ub) {
    glm::vec2 ta, tb; const glm::vec3 a = cm_at(A, ua, ta), b = cm_at(B, ub, tb);
    std::vector<glm::vec3> out;
    const int n = std::max(6, int(glm::distance(glm::vec2(a.x, a.z), glm::vec2(b.x, b.z)) / 1.5f));
    for (int i = 0; i <= n; ++i) {
        const float x = float(i) / float(n);
        const glm::vec2 q = cm_h(glm::vec2(a.x, a.z), ta, glm::vec2(b.x, b.z), tb, x);
        out.push_back(glm::vec3(q.x, glm::mix(a.y, b.y, x), q.y));
    }
    return out;
}
// A TURN at a T (2026-12-01, "cars go through the terrain at the intersection": the Hermite connector above, from
// 16 m before the T to 9 m into the side road, cut the inner corner by ~3 m over the verge). The two lanes' lines meet
// at C; the turn is a quadratic Bezier cornered at C from `l_in` metres before it on lane A to `l_out` after it on lane
// B - it stays inside the triangle of the two lanes and the chord, so short legs keep it on the paving (a right turn,
// whose inner corner is near, ~7 m; a left turn ~12 m). C: where lane B's first piece (`b_first`) or else lane A's
// last piece, carried on as a line, crosses the other lane.
inline std::vector<glm::vec3> cm_corner(const std::vector<glm::vec3>& A, const std::vector<glm::vec3>& B, bool b_first, float l_in, float l_out) {
    auto xz2 = [](glm::vec3 p) { return glm::vec2(p.x, p.z); };
    const std::vector<glm::vec3>& L = b_first ? A : B;                       // (the lane crossed)
    const glm::vec2 p = b_first ? xz2(B[0]) : xz2(A.back());
    const glm::vec2 d = glm::normalize(b_first ? xz2(B[1]) - xz2(B[0]) : xz2(A.back()) - xz2(A[A.size() - 2]));
    float u = 0.0f, uc = -1.0f, best = 1e30f;
    for (size_t i = 1; i < L.size(); ++i) {
        const glm::vec2 a = xz2(L[i - 1]), e = xz2(L[i]) - a;
        const float l = glm::length(e), den = e.x * d.y - e.y * d.x;
        if (std::abs(den) > 1e-6f) {
            const float t = ((p.x - a.x) * d.y - (p.y - a.y) * d.x) / den;      // (a + e t on the line p + d s)
            if (t >= 0.0f && t <= 1.0f) {
                const float s = glm::dot(a + e * t - p, d);
                if (std::abs(s) < best) { best = std::abs(s); uc = u + t * l; }
            }
        }
        u += l;
    }
    if (uc < 0.0f) return {};
    glm::vec2 tc; const glm::vec3 C = cm_at(L, uc, tc);
    glm::vec3 a, b; glm::vec2 t;
    float la = 0.0f; for (size_t i = 1; i < A.size(); ++i) la += glm::distance(xz2(A[i]), xz2(A[i - 1]));
    if (b_first) { a = cm_at(A, std::max(uc - l_in, 0.0f), t); b = cm_at(B, std::max(l_out - glm::distance(xz2(C), xz2(B[0])), 0.0f), t); }
    else { a = cm_at(A, std::max(la - (l_in - glm::distance(xz2(C), xz2(A.back()))), 0.0f), t); b = cm_at(B, uc + l_out, t); }
    std::vector<glm::vec3> out;
    const int n = std::max(6, int((glm::distance(a, C) + glm::distance(C, b)) / 1.5f));
    for (int i = 0; i <= n; ++i) {
        const float x = float(i) / float(n);
        out.push_back((1.0f - x) * (1.0f - x) * a + 2.0f * x * (1.0f - x) * C + x * x * b);
    }
    return out;
}
// The sharpest turn between two pieces of a lane (degrees), and where: a kink, a hook, a step back.
inline float cm_worst_turn(const std::vector<glm::vec3>& L, glm::vec3* at = nullptr) {
    float worst = 0.0f;
    glm::vec2 prev(0.0f); bool have = false;
    for (size_t i = 1; i < L.size(); ++i) {
        const glm::vec2 d(L[i].x - L[i - 1].x, L[i].z - L[i - 1].z);
        if (glm::length(d) < 0.05f) continue;
        const glm::vec2 t = glm::normalize(d);
        if (have) { const float a = glm::degrees(std::acos(std::clamp(glm::dot(t, prev), -1.0f, 1.0f))); if (a > worst) { worst = a; if (at) *at = L[i - 1]; } }
        prev = t; have = true;
    }
    return worst;
}
inline float cm_len(const std::vector<glm::vec3>& p) { float l = 0.0f; for (size_t i = 1; i < p.size(); ++i) l += glm::distance(p[i], p[i - 1]); return l; }

// THE TOWER'S T: the turn in (a right turn off the main road's lane `sb` into the side road's lane in) and the turn out
// (a left turn from the lane out onto `nb`, across `sb`). j: the side road's first point.
struct CmTurns { std::vector<glm::vec3> in, out; };
inline CmTurns cm_t_turns(const std::vector<glm::vec3>& sb, const std::vector<glm::vec3>& nb, const std::vector<glm::vec3>& tin, const std::vector<glm::vec3>& tout, glm::vec2 j) {
    const float us = cm_u_near(sb, j), un = cm_u_near(nb, j), tl = cm_len(tout);
    CmTurns T;
    T.in = cm_corner(sb, tin, true, 7.0f, 7.0f); T.out = cm_corner(tout, nb, false, 12.0f, 12.0f);
    if (T.in.empty()) T.in = cm_join(sb, std::max(us - 16.0f, 0.0f), tin, 9.0f);
    if (T.out.empty()) T.out = cm_join(tout, std::max(tl - 5.0f, 0.0f), nb, un + 16.0f);
    return T;
}
// THE TURNS AT A SIDE ROAD'S MOUTH: `near_l` is the public road's lane on the side the road leaves it, `far_l` the
// other; `in` / `out` the side road's lanes; j its end on the public road. In the order right-in, left-in, right-out,
// left-out. (The two turns in end 6 m apart on the lane in, the two out begin 6 m apart on the lane out: a lane's end
// joins the NEAREST lane - npc/commute.cpp find_join - and two turns ending at one point joined each other's end.)
struct CmMouth { std::vector<glm::vec3> right_in, left_in, right_out, left_out; };
// `corner` (2026-12-11, Shoreside's mouth): each turn a curve CORNERED where the two lanes' lines meet (cm_corner, as the
// tower's T) - the connectors below, from 14 m before the mouth to 9 m into the side road, cut the inner corner: the
// right turns ran 0.7 m outside the asphalt over the verge (tests/test_signal_plan.cpp measures it). The right turns
// 7 m either side of the corner, the left turns 12 m on the public road and 17 m on the side road - so the two turns
// in still end, and the two out still begin, 6 m apart. Without it (the shopping centre's mouths, whose model's
// islands the old curves were laid round): the connectors.
inline CmMouth cm_mouth_turns(const std::vector<glm::vec3>& near_l, const std::vector<glm::vec3>& far_l, const std::vector<glm::vec3>& in, const std::vector<glm::vec3>& out, glm::vec2 j, bool corner = false) {
    const float un = cm_u_near(near_l, j), uf = cm_u_near(far_l, j), ol = cm_len(out);
    CmMouth M;
    if (corner) {
        M.right_in = cm_corner(near_l, in, true, 7.0f, 7.0f);
        M.left_in = cm_corner(far_l, in, true, 12.0f, 17.0f);
        M.right_out = cm_corner(out, near_l, false, 7.0f, 7.0f);
        M.left_out = cm_corner(out, far_l, false, 17.0f, 12.0f);
        if (!M.right_in.empty() && !M.left_in.empty() && !M.right_out.empty() && !M.left_out.empty()) return M;
    }
    M.right_in = cm_join(near_l, std::max(un - 14.0f, 0.0f), in, 9.0f);
    M.left_in = cm_join(far_l, std::max(uf - 15.0f, 0.0f), in, 15.0f);
    M.right_out = cm_join(out, std::max(ol - 9.0f, 0.0f), near_l, un + 14.0f);
    M.left_out = cm_join(out, std::max(ol - 15.0f, 0.0f), far_l, uf + 15.0f);
    return M;
}

}  // namespace vibe
