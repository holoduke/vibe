#pragma once
// A WALKER'S WAY AS A CURVE (2026-12-11, the owner: "people ... when they make a turn it looks very robotic").
//
// Before, somebody on foot walked straight at the next corner of his way (a navmesh path's string-pulled corners, the
// site graph's nodes), reached it, and swung round at up to 3 rad/s toward the next - slowing to a tenth of his pace while
// he did: a robot's turn at every corner, and a stop-turn-go at every node. Now the corners are planned once, when the
// way is known, into a curve with a speed along it (WalkPlan), and the walker follows that:
//
//   CORNERS   each becomes an arc whose TANGENT LENGTH goes with the pace (0.9 s of walking, 0.5 .. 2.5 m, at most half
//             of either leg): a gentle bend gets a wide arc and no slowing, a right angle about 1.25 m of radius, a
//             turn back a small one. A navmesh corner is the inside of the bend (the path is pulled tight round what is
//             in the way), so the arc is moved OUT along the bisector until it passes through the corner; a site
//             graph's node lies in the open, the arc is moved out by half. Each arc is checked with the caller's
//             `walkable` (the navmesh's raycast_walkable; a site graph: none) - not walkable: moved out less, then a
//             smaller arc, at last the sharp corner.
//   SPEED     on an arc no faster than sqrt(a_lat * r) and w_max * r; a sharp corner kVSharp. Then a backward pass
//             (braking at `decel`) slows him down BEFORE the turn, a forward pass (`accel`) gets him up to pace after.
//             A way that ends with a stop runs down to 0 at its end.
//   FOLLOWING (npc_people.cpp follow_plan) the walker's place is projected on the curve (never backward), he steers at
//             a point `lookahead(v)` ahead on it, at no more than the planned speed, and his HEADING turns at a bounded
//             rate with a bounded change of rate (steer_yaw) - his crowd avoidance and keep-apart act on top as before.
//
// Numbers only, no world: tests/test_walk_path.cpp. Cost: building a plan is a few microseconds (a few hundred points);
// following one a projection over a window of points.
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

#include <glm/glm.hpp>

#include "npc/walk_ahead.h"

namespace vibe::npc::walkpath {

constexpr float kPiW = 3.14159265f;
constexpr float kVSharp = 0.35f;            // m/s through a corner no arc could be fitted to
constexpr float kStraightStep = 0.5f;       // m between points of a straight (the speed profile's resolution)
constexpr float kArcStep = 0.2f;            // rad between points of an arc

struct Params {
    float v_cruise = 1.35f;        // m/s: his pace
    float v_start = 0.0f;          // m/s: how fast he walks now
    bool  stop_end = true;         // the way ends with a stop (speed 0 at its end)
    float shift = 1.0f;            // how far a corner's arc is moved out: 1 through the corner (navmesh), 0.5 half (graph)
    float a_lat = 1.0f;            // m/s2 sideways in a bend
    float w_max = 1.8f;            // rad/s the planned way turns at most
    float decel = 0.6f, accel = 0.8f;      // m/s2 along the way
};

struct Pt { glm::vec3 p{0.0f}; float s = 0.0f; float v = 0.0f; };

struct Plan {
    std::vector<Pt> pts;            // the curve (x, y, z; y the corners' heights, interpolated), s along it, planned speed
    std::vector<float> corner_s;    // where each input corner is passed (its arc's middle), for the input's corners
    float len = 0.0f;
    bool  stop_end = true;
    bool  valid() const { return pts.size() >= 2; }
};

// Can somebody walk straight from a to b? (none given: everything is)
using Walkable = std::function<bool(glm::vec3, glm::vec3)>;

inline glm::vec2 xz(glm::vec3 p) { return glm::vec2(p.x, p.z); }
inline float wrap(float a) { while (a > kPiW) a -= 2.0f * kPiW; while (a < -kPiW) a += 2.0f * kPiW; return a; }
inline float yaw_of2(glm::vec2 d) { return std::atan2(d.x, -d.y); }
inline glm::vec2 dir_of_yaw(float y) { return glm::vec2(std::sin(y), -std::cos(y)); }

// Tangent length of a corner's arc at pace v.
inline float tangent_len(float v) { return std::clamp(0.9f * v, 0.5f, 2.5f); }
// How far ahead on the curve the walker steers.
inline float lookahead(float v) { return std::clamp(0.4f + 0.5f * v, 0.5f, 2.0f); }

// Build the curve through `c` (c[0] where he is now, c.back() where the way ends).
inline void build(Plan& P, const std::vector<glm::vec3>& c, const Params& prm, const Walkable& ok = {}) {
    P.pts.clear(); P.corner_s.assign(c.size(), 0.0f); P.len = 0.0f; P.stop_end = prm.stop_end;
    if (c.size() < 2) return;
    auto walk_ok = [&](glm::vec3 a, glm::vec3 b) { return !ok || glm::distance(xz(a), xz(b)) < 0.02f || ok(a, b); };
    std::vector<Pt> out; out.reserve(c.size() * 8);
    std::vector<int> corner_pt(c.size(), 0);        // (the point standing for each input corner)
    auto push = [&](glm::vec3 p, float v) {
        if (!out.empty() && glm::distance(xz(out.back().p), xz(p)) < 1e-3f) { out.back().v = std::min(out.back().v, v); return; }
        Pt q; q.p = p; q.v = v; out.push_back(q);
    };
    push(c[0], std::max(prm.v_start, 0.0f));
    corner_pt[0] = 0;
    const float vc = std::max(prm.v_cruise, 0.1f);
    for (size_t i = 1; i + 1 < c.size(); ++i) {
        const glm::vec2 a = xz(c[i - 1]), b = xz(c[i]), n = xz(c[i + 1]);
        const float la = glm::length(b - a), lb = glm::length(n - b);
        if (la < 0.05f || lb < 0.05f) { push(c[i], vc); corner_pt[i] = int(out.size()) - 1; continue; }
        const glm::vec2 din = (b - a) / la, dout = (n - b) / lb;
        const float phi = std::acos(std::clamp(glm::dot(din, dout), -1.0f, 1.0f));       // (how far it turns)
        if (phi < 0.03f) { push(c[i], vc); corner_pt[i] = int(out.size()) - 1; continue; }
        const glm::vec2 inner = glm::length(dout - din) > 1e-4f ? glm::normalize(dout - din) : glm::vec2(-din.y, din.x);
        const float side = (din.x * dout.y - din.y * dout.x) >= 0.0f ? 1.0f : -1.0f;    // (which way the arc bends)
        // (the leg before may be shared with the arc before: half of it; the first leg is his alone, nearly all of it)
        const float t_max = std::min(i == 1 ? 0.9f * la : 0.5f * la, i + 2 == c.size() ? 0.6f * lb : 0.5f * lb);
        const float t_want = std::min(tangent_len(vc), t_max);
        bool done = false;
        // tries: (how far out, how big) - smaller and less far out until the walkable check passes
        const float tries[4][2] = { { prm.shift, 1.0f }, { prm.shift * 0.5f, 0.6f }, { 0.0f, 0.35f }, { 0.0f, 0.15f } };
        for (const auto& tr : tries) {
            const float t = t_want * tr[1];
            if (t < 0.08f) break;
            const float half = 0.5f * (kPiW - phi);                // (half the inside angle)
            const float r = t * std::tan(half);                    // (tangent length t = r / tan(half))
            const float e = r / std::max(std::sin(half), 1e-3f) - r;   // (how far inside the corner the arc's middle is)
            const glm::vec2 cs = b - inner * (e * tr[0]);          // (the corner moved out)
            const glm::vec2 t_in = cs - din * t, t_out = cs + dout * t;
            const glm::vec2 ctr = cs + inner * (r / std::max(std::sin(half), 1e-3f));
            // the arc from t_in to t_out round ctr
            const int k = std::max(2, int(std::ceil(phi / kArcStep)));
            std::vector<glm::vec3> arc; arc.reserve(size_t(k) + 1);
            const glm::vec2 r0 = t_in - ctr;
            const float y0 = c[i].y;
            for (int j = 0; j <= k; ++j) {
                const float ang = side * phi * float(j) / float(k);
                const float cs_ = std::cos(ang), sn = std::sin(ang);
                const glm::vec2 q = ctr + glm::vec2(r0.x * cs_ - r0.y * sn, r0.x * sn + r0.y * cs_);
                // (heights: along the legs as the corners have them)
                const float fa = std::clamp(glm::length(q - a) / std::max(la, 1e-3f), 0.0f, 1.0f);
                const float fb = std::clamp(glm::length(q - b) / std::max(lb, 1e-3f), 0.0f, 1.0f);
                const float y = j <= k / 2 ? glm::mix(c[i - 1].y, y0, fa) : glm::mix(y0, c[i + 1].y, fb);
                arc.push_back(glm::vec3(q.x, y, q.y));
            }
            bool good = walk_ok(out.back().p, arc.front());
            for (size_t j = 1; good && j < arc.size(); ++j) good = walk_ok(arc[j - 1], arc[j]);
            // (the way on from the arc's end: to the next corner - a straight it will take at least the start of)
            if (good) good = walk_ok(arc.back(), c[i + 1]);
            if (!good) continue;
            const float v_arc = std::max(kVSharp, std::min({ vc, std::sqrt(prm.a_lat * r), prm.w_max * r }));
            push(arc.front(), vc);
            out.back().v = std::min(out.back().v, v_arc);
            corner_pt[i] = int(out.size()) - 1;
            for (size_t j = 1; j < arc.size(); ++j) {
                push(arc[j], v_arc);                               // (a point on top of the last is merged into it)
                if (j == (arc.size() - 1) / 2) corner_pt[i] = int(out.size()) - 1;
            }
            done = true;
            break;
        }
        if (!done) { push(c[i], std::min(vc, kVSharp)); corner_pt[i] = int(out.size()) - 1; }
    }
    push(c.back(), prm.stop_end ? 0.0f : vc);
    corner_pt[c.size() - 1] = int(out.size()) - 1;
    // the straights cut into short pieces (the speed profile is per point)
    P.pts.reserve(out.size() * 2);
    std::vector<int> remap(out.size(), 0);
    for (size_t i = 0; i < out.size(); ++i) {
        if (i > 0) {
            const float L = glm::distance(xz(out[i - 1].p), xz(out[i].p));
            const int n = int(L / kStraightStep);
            for (int j = 1; j < n; ++j) { Pt q; q.p = glm::mix(out[i - 1].p, out[i].p, float(j) / float(n)); q.v = vc; P.pts.push_back(q); }
        }
        remap[i] = int(P.pts.size());
        P.pts.push_back(out[i]);
    }
    float s = 0.0f;
    for (size_t i = 0; i < P.pts.size(); ++i) { if (i) s += glm::distance(xz(P.pts[i - 1].p), xz(P.pts[i].p)); P.pts[i].s = s; P.pts[i].v = std::min(P.pts[i].v, vc); }
    P.len = s;
    // speed: braked into what comes, then got up to pace from what was
    for (size_t i = P.pts.size() - 1; i-- > 0;) {
        const float ds = P.pts[i + 1].s - P.pts[i].s;
        P.pts[i].v = std::min(P.pts[i].v, std::sqrt(P.pts[i + 1].v * P.pts[i + 1].v + 2.0f * prm.decel * ds));
    }
    for (size_t i = 1; i < P.pts.size(); ++i) {
        const float ds = P.pts[i].s - P.pts[i - 1].s;
        P.pts[i].v = std::min(P.pts[i].v, std::max(std::sqrt(P.pts[i - 1].v * P.pts[i - 1].v + 2.0f * prm.accel * ds), kVSharp));
    }
    if (prm.stop_end) P.pts.back().v = 0.0f;
    for (size_t i = 0; i < c.size(); ++i) P.corner_s[i] = P.pts[size_t(remap[size_t(corner_pt[i])])].s;
}

// The point at s (clamped), its unit tangent (x/z) and the planned speed.
inline glm::vec3 at(const Plan& P, float s, glm::vec2* tangent = nullptr, float* v = nullptr) {
    if (P.pts.empty()) return glm::vec3(0.0f);
    if (P.pts.size() == 1 || s <= 0.0f) {
        if (tangent && P.pts.size() > 1) { const glm::vec2 d = xz(P.pts[1].p) - xz(P.pts[0].p); *tangent = glm::length(d) > 1e-5f ? glm::normalize(d) : glm::vec2(0.0f, -1.0f); }
        if (v) *v = P.pts[0].v;
        return P.pts[0].p;
    }
    auto it = std::upper_bound(P.pts.begin(), P.pts.end(), s, [](float x, const Pt& q) { return x < q.s; });
    size_t i = size_t(it - P.pts.begin());
    if (i >= P.pts.size()) i = P.pts.size() - 1;
    const Pt& A = P.pts[i - 1]; const Pt& B = P.pts[i];
    const float f = B.s > A.s ? std::clamp((s - A.s) / (B.s - A.s), 0.0f, 1.0f) : 1.0f;
    if (tangent) { const glm::vec2 d = xz(B.p) - xz(A.p); *tangent = glm::length(d) > 1e-5f ? glm::normalize(d) : glm::vec2(0.0f, -1.0f); }
    if (v) *v = A.v + (B.v - A.v) * f;
    return glm::mix(A.p, B.p, f);
}

// Where along the curve somebody at `p` is: the nearest point within a window round s_was (never behind s_was).
inline float project(const Plan& P, glm::vec2 p, float s_was) {
    if (P.pts.size() < 2) return 0.0f;
    float best = 1e30f, best_s = s_was;
    auto it = std::upper_bound(P.pts.begin(), P.pts.end(), s_was - 0.5f, [](float x, const Pt& q) { return x < q.s; });
    size_t i = it == P.pts.begin() ? 1 : size_t(it - P.pts.begin());
    for (; i < P.pts.size() && P.pts[i - 1].s < s_was + 4.0f; ++i) {
        const glm::vec2 a = xz(P.pts[i - 1].p), b = xz(P.pts[i].p), ab = b - a;
        const float L2 = glm::dot(ab, ab);
        const float f = L2 > 1e-8f ? std::clamp(glm::dot(p - a, ab) / L2, 0.0f, 1.0f) : 0.0f;
        const glm::vec2 q = a + ab * f;
        const float d = glm::dot(p - q, p - q);
        if (d < best) { best = d; best_s = P.pts[i - 1].s + (P.pts[i].s - P.pts[i - 1].s) * f; }
    }
    return std::max(best_s, s_was);
}

// The heading after dt: toward `want` at a rate of no more than w_max, changed by no more than w_acc a second, and slowed
// in time not to swing past it. `rate` is carried from step to step.
inline float steer_yaw(float yaw, float& rate, float want, float dt, float w_max, float w_acc) {
    if (dt <= 0.0f) return yaw;
    const float err = wrap(want - yaw);
    float r_want = std::clamp(err * 4.0f, -w_max, w_max);
    const float brake = std::sqrt(2.0f * w_acc * std::abs(err));        // (what can still be stopped in what is left)
    r_want = std::clamp(r_want, -brake, brake);
    rate += std::clamp(r_want - rate, -w_acc * dt, w_acc * dt);
    rate = std::clamp(rate, -w_max, w_max);
    float step = rate * dt;
    if ((step > 0.0f && step > err && err >= 0.0f) || (step < 0.0f && step < err && err <= 0.0f)) { step = err; rate = err / dt; }
    return wrap(yaw + step);
}

// The six samples ahead of somebody at s walking at v_now along the plan, and where/when it stops. `stop_dir`: the facing
// at the stop (zero: the way's last direction). `from` (optional): where he really is - beside his way when the people
// round him or a car pushed him off it: the samples start from there and join the way by the last one (1.4 s); dir is
// then the way the samples go (on the way: its tangent).
inline void ahead(const Plan& P, float s, float v_now, glm::vec2 stop_dir, WalkAhead& out, WalkStop& st, const glm::vec2* from = nullptr) {
    out.n = 0; st = WalkStop{};
    if (!P.valid()) return;
    const glm::vec2 off = from ? *from - xz(at(P, s)) : glm::vec2(0.0f);
    glm::vec2 prev = from ? *from : xz(at(P, s));
    float v = std::max(v_now, 0.0f), t = 0.0f;
    float h = 0.05f;
    int k = 0;
    float stop_in = -1.0f;
    while (t < 6.0f - 1e-4f) {
        h = t < kWalkAheadT[5] ? 0.05f : 0.25f;          // (past the last sample only the stop is looked for: coarser)
        float vp = 0.0f; at(P, s, nullptr, &vp);
        if (P.stop_end && s >= P.len - 1e-3f) { vp = 0.0f; v = 0.0f; }
        else if (P.stop_end) vp = std::min(std::max(vp, 0.25f), 0.22f + 1.7f * (P.len - s));      // (the last steps as walk_toward takes them)
        v += std::clamp(vp - v, -2.0f * h, 1.2f * h);
        if (P.stop_end && s < P.len - 1e-3f) v = std::max(v, 0.1f);
        if (!P.stop_end && vp < 0.05f) v = std::max(v, 0.05f);
        s = std::min(s + v * h, P.len);
        t += h;
        if (P.stop_end && stop_in < 0.0f && s >= P.len - 0.02f) stop_in = t;
        while (k < 6 && t >= kWalkAheadT[k] - 1e-4f) {
            glm::vec2 tg; float vv = 0.0f;
            const glm::vec3 p = at(P, s, &tg, &vv);
            const float w = std::clamp(1.0f - kWalkAheadT[k] / kWalkAheadT[5], 0.0f, 1.0f);
            const glm::vec2 q = xz(p) + off * w;
            const glm::vec2 d = q - prev;
            out.t[k] = kWalkAheadT[k]; out.pos[k] = q;
            out.dir[k] = (glm::dot(off, off) > 1e-4f && glm::length(d) > 0.02f) ? d / glm::length(d) : tg;
            prev = q;
            out.speed[k] = (P.stop_end && s >= P.len - 0.02f) ? 0.0f : v;
            ++k;
        }
        if (k >= 6 && (!P.stop_end || stop_in >= 0.0f)) break;
    }
    out.n = uint8_t(k);
    if (P.stop_end) {
        st.stop = true;
        st.pos = xz(P.pts.back().p);
        glm::vec2 last; at(P, P.len, &last);
        st.dir = glm::length(stop_dir) > 1e-3f ? glm::normalize(stop_dir) : last;
        st.in = stop_in;
        // (the samples he stands at the end at: facing the way he will turn to there)
        for (int j = 0; j < k; ++j) if (out.speed[j] == 0.0f && glm::distance(out.pos[j], st.pos) < 0.05f) out.dir[j] = st.dir;
    }
}

}  // namespace vibe::npc::walkpath
