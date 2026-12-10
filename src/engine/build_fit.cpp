// A build's limbs fitted to what the clip touches (build_fit.h).
#include "engine/build_fit.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace vibe::build_fit {

namespace {
glm::mat3 arc(glm::vec3 from, glm::vec3 to) {          // (the smallest turn taking one direction onto the other)
    const float a = glm::length(from), b = glm::length(to);
    if (a < 1e-7f || b < 1e-7f) return glm::mat3(1.0f);
    from /= a; to /= b;
    const float c = glm::dot(from, to);
    if (c > 0.999999f) return glm::mat3(1.0f);
    if (c < -0.999999f) {                               // (a half turn about any line across)
        glm::vec3 ax = glm::cross(from, glm::vec3(1.0f, 0.0f, 0.0f));
        if (glm::dot(ax, ax) < 1e-6f) ax = glm::cross(from, glm::vec3(0.0f, 1.0f, 0.0f));
        return glm::mat3_cast(glm::angleAxis(3.14159265f, glm::normalize(ax)));
    }
    return glm::mat3_cast(glm::angleAxis(std::acos(std::clamp(c, -1.0f, 1.0f)), glm::normalize(glm::cross(from, to))));
}
}  // namespace

float reach(std::span<glm::mat3> R, std::span<glm::vec3> P, const Limb& l, glm::vec3 target, float w, std::span<const int> below) {
    const int n = int(std::min(R.size(), P.size()));
    if (w <= 0.0f || l.root < 0 || l.mid < 0 || l.end < 0 || l.root >= n || l.mid >= n || l.end >= n) return 0.0f;
    const glm::vec3 a = P[size_t(l.root)], b = P[size_t(l.mid)], c = P[size_t(l.end)];
    const glm::vec3 t = glm::mix(c, target, std::min(w, 1.0f));
    const float l1 = glm::length(b - a), l2 = glm::length(c - b);
    if (l1 < 1e-5f || l2 < 1e-5f || glm::distance(t, c) < 1e-5f) return 0.0f;
    glm::vec3 to = t - a;
    float d = glm::length(to);
    if (d < 1e-5f) return 0.0f;
    const glm::vec3 dir = to / d;
    d = std::clamp(d, std::fabs(l1 - l2) + 1e-4f, (l1 + l2) * 0.9995f);
    // (the bend's side: where the middle joint is now, across the new line; a straight limb keeps the old plane's)
    glm::vec3 side = (b - a) - dir * glm::dot(b - a, dir);
    if (glm::dot(side, side) < 1e-10f) {
        side = glm::cross(glm::cross(c - a, b - a), dir);
        if (glm::dot(side, side) < 1e-10f) return 0.0f;
    }
    side = glm::normalize(side);
    const float ca = std::clamp((l1 * l1 + d * d - l2 * l2) / (2.0f * l1 * d), -1.0f, 1.0f);
    const glm::vec3 b2 = a + dir * (l1 * ca) + side * (l1 * std::sqrt(std::max(0.0f, 1.0f - ca * ca)));
    const glm::vec3 c2 = a + dir * d;
    R[size_t(l.root)] = arc(b - a, b2 - a) * R[size_t(l.root)];
    R[size_t(l.mid)] = arc(c - b, c2 - b2) * R[size_t(l.mid)];
    P[size_t(l.mid)] = b2;
    P[size_t(l.end)] = c2;
    const glm::vec3 moved = c2 - c;
    for (int j : below) if (j >= 0 && j < n) P[size_t(j)] += moved;
    return glm::length(moved);
}

float hold(std::span<glm::mat3> R, std::span<glm::vec3> P, const Limb& arm, glm::vec3 wrist, const glm::mat3& turn, float w, std::span<const int> below) {
    const int n = int(std::min(R.size(), P.size()));
    if (w <= 0.0f || arm.end < 0 || arm.end >= n) return 0.0f;
    w = std::min(w, 1.0f);
    const float moved = reach(R, P, arm, wrist, w, below);
    // the hand's turn back (the smallest turn from what it is to what it was, `w` of it), the fingers with it
    const size_t h = size_t(arm.end);
    const glm::quat back = glm::normalize(glm::quat_cast(turn * glm::transpose(R[h])));
    const glm::mat3 U = glm::mat3_cast(glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), back.w < 0.0f ? -back : back, w));
    R[h] = U * R[h];
    for (int j : below)
        if (j >= 0 && j < n) { R[size_t(j)] = U * R[size_t(j)]; P[size_t(j)] = P[h] + U * (P[size_t(j)] - P[h]); }
    return moved;
}

float inline_elbow(std::span<glm::mat3> R, std::span<glm::vec3> P, const Limb& arm, const ArmFrame& fr, float top, float w) {
    const int n = int(std::min(R.size(), P.size()));
    if (w <= 0.0f || arm.root < 0 || arm.mid < 0 || arm.end < 0 || arm.root >= n || arm.mid >= n || arm.end >= n) return 0.0f;
    const glm::vec3 s = P[size_t(arm.root)], e = P[size_t(arm.mid)], wr = P[size_t(arm.end)];
    const glm::vec3 d = wr - s;
    const float dist = glm::length(d);
    if (dist < 1e-4f || glm::dot(fr.hand_a, fr.hand_a) < 1e-8f) return 0.0f;
    const glm::vec3 u = d / dist;
    glm::vec3 side = (e - s) - u * glm::dot(e - s, u);
    if (glm::dot(side, side) < 1e-8f) return 0.0f;                 // (a straight arm has no elbow side to turn)
    side = glm::normalize(side);
    const glm::vec3 p = anim::swivel::arm_pole(s, wr, glm::distance(s, e), glm::distance(e, wr), fr.hand_a, fr.hand_n, fr.side, fr.chest, fr.a0, side, s.y + top);
    const float ang = std::atan2(glm::dot(glm::cross(side, p), u), glm::dot(side, p)) * std::min(w, 1.0f);
    if (std::abs(ang) < 1e-5f) return 0.0f;
    const glm::mat3 Q = glm::mat3_cast(glm::angleAxis(ang, u));
    R[size_t(arm.root)] = Q * R[size_t(arm.root)];
    R[size_t(arm.mid)] = Q * R[size_t(arm.mid)];
    P[size_t(arm.mid)] = s + Q * (e - s);
    return ang;
}

float settle_arm(std::span<glm::mat3> R, std::span<const glm::vec3> P, const Limb& arm, glm::vec3 a0, glm::vec3 f0, float w) {
    const int n = int(std::min(R.size(), P.size()));
    if (w <= 0.0f || arm.root < 0 || arm.mid < 0 || arm.end < 0 || arm.root >= n || arm.mid >= n || arm.end >= n) return 0.0f;
    glm::vec3 a = P[size_t(arm.mid)] - P[size_t(arm.root)], f = P[size_t(arm.end)] - P[size_t(arm.mid)];
    if (glm::dot(a, a) < 1e-10f || glm::dot(f, f) < 1e-10f || glm::dot(a0, a0) < 1e-10f || glm::dot(f0, f0) < 1e-10f) return 0.0f;
    a = glm::normalize(a); f = glm::normalize(f); a0 = glm::normalize(a0); f0 = glm::normalize(f0);
    const glm::vec3 c = glm::cross(a, f);
    const float cl = glm::length(c);
    const float k = std::min(w, 1.0f) * std::clamp((cl - 0.08f) / 0.22f, 0.0f, 1.0f);      // (a straight arm has no hinge plane: left as it is)
    if (k <= 0.0f) return 0.0f;
    const glm::vec3 h = c / cl;
    auto ref = [](glm::vec3 ax) { glm::vec3 r = glm::vec3(0.0f, 0.0f, -1.0f) - ax * (-ax.z); return glm::dot(r, r) > 1e-8f ? glm::normalize(r) : glm::vec3(1.0f, 0.0f, 0.0f); };
    auto frame = [](glm::vec3 x, glm::vec3 y) { return glm::mat3(x, y, glm::cross(x, y)); };
    const glm::mat3 Ru = frame(a, glm::cross(h, a)) * glm::transpose(frame(a0, ref(a0)));
    const glm::mat3 Rh = frame(f, glm::cross(h, f)) * glm::transpose(frame(f0, ref(f0)));
    // (the forearm bone: the hinge's, and half of the hand's turn about it - the other half is the wrist's skin)
    glm::quat q = glm::normalize(glm::quat_cast(glm::transpose(Rh) * R[size_t(arm.end)]));
    if (q.w < 0.0f) q = -q;
    float tw = 2.0f * std::atan2(glm::dot(glm::vec3(q.x, q.y, q.z), f0), q.w);
    if (tw > 3.14159265f) tw -= 6.2831853f;
    const glm::mat3 Rf = Rh * glm::mat3_cast(glm::angleAxis(0.5f * tw, f0));
    auto mix = [&](glm::mat3& M, const glm::mat3& to) {
        const glm::quat qa = glm::normalize(glm::quat_cast(M));
        glm::quat qb = glm::normalize(glm::quat_cast(to));
        if (glm::dot(qa, qb) < 0.0f) qb = -qb;
        const glm::quat r = glm::normalize(glm::slerp(qa, qb, k));
        const float moved = 2.0f * std::acos(std::clamp(std::abs(glm::dot(qa, r)), 0.0f, 1.0f));
        M = glm::mat3_cast(r);
        return moved;
    };
    const float m1 = mix(R[size_t(arm.root)], Ru);
    return std::max(m1, mix(R[size_t(arm.mid)], Rf));
}

float wrap_fingers(std::span<glm::mat3> R, std::span<glm::vec3> P, std::span<const glm::vec3> g, std::span<const int> parent,
                   const int (&fingers)[4][3], const glm::vec3 (&tip)[4], glm::vec3 bend, const Wrap& wr) {
    const int n = int(std::min({ R.size(), P.size(), g.size(), parent.size() }));
    const float w = std::clamp(wr.w, 0.0f, 1.0f);
    if (w <= 0.0f || wr.cyl.touch <= 0.0f || glm::dot(bend, bend) < 1e-8f) return 0.0f;
    bend = glm::normalize(bend);
    float most = 0.0f;
    for (int f = 0; f < 4; ++f) {
        const int* J = fingers[f];
        if (J[0] < 0 || J[1] < 0 || J[2] < 0 || J[0] >= n || J[1] >= n || J[2] >= n) continue;
        const int hp = parent[size_t(J[0])];
        if (hp < 0 || hp >= n) continue;
        anim::wrap::Finger F;
        F.parent = R[size_t(hp)];
        F.knuckle = P[size_t(J[0])];
        F.b = bend;
        // (each joint's turn from its parent split into its bend about the axis and what comes before it: a fan)
        for (int j = 0; j < 3; ++j) {
            const glm::mat3& Rp = j == 0 ? R[size_t(hp)] : R[size_t(J[j - 1])];
            const glm::quat L = glm::normalize(glm::quat_cast(glm::transpose(Rp) * R[size_t(J[j])]));
            const float c = 2.0f * std::atan2(glm::dot(glm::vec3(L.x, L.y, L.z), bend), L.w);
            F.c[j] = c;
            F.pre[j] = glm::normalize(L * glm::angleAxis(-c, bend));
            F.share[j] = wr.share[j];
            F.lo[j] = std::min(F.lo[j], c);           // (never further than it is, either way: the range is the animator's)
            F.hi[j] = std::max(F.hi[j], c);
        }
        F.bone[0] = g[size_t(J[1])] - g[size_t(J[0])];
        F.bone[1] = g[size_t(J[2])] - g[size_t(J[1])];
        F.bone[2] = tip[f];
        const float s = anim::wrap::close(F, wr.cyl, 0.0f, -1.2f, 1.2f) * w;
        if (std::abs(s) < 1e-5f) continue;
        most = std::max(most, std::abs(s));
        glm::vec3 x[4]; glm::quat q[3];
        anim::wrap::pose(F, s, x, q);
        for (int j = 0; j < 3; ++j) { R[size_t(J[j])] = glm::mat3_cast(q[j]); P[size_t(J[j])] = x[j]; }
    }
    return most;
}

float cuff_radius(std::span<const glm::vec3> pos, std::span<const uint8_t> bone, int fore, glm::vec3 elbow, glm::vec3 wrist) {
    const glm::vec3 ax = wrist - elbow;
    const float len2 = glm::dot(ax, ax);
    if (len2 < 1e-8f || fore < 0) return 0.0f;
    std::vector<float> r;
    for (size_t i = 0; i < std::min(pos.size(), bone.size()); ++i) {
        if (int(bone[i]) != fore) continue;
        const glm::vec3 v = pos[i] - elbow;
        const float t = glm::dot(v, ax) / len2;
        if (t < 0.6f || t > 1.0f) continue;
        r.push_back(glm::length(v - ax * t));
    }
    if (r.size() < 8) return 0.0f;
    const size_t k = std::min(r.size() - 1, size_t(0.9f * float(r.size())));
    std::nth_element(r.begin(), r.begin() + ptrdiff_t(k), r.end());
    return r[k];
}

void thin_row(glm::vec4* row3, glm::vec3 c, glm::vec3 d, float k) {
    if (!row3 || glm::dot(d, d) < 1e-10f) return;
    d = glm::normalize(d);
    k = std::clamp(k, 0.0f, 1.0f);
    // A = k I + (1 - k) d d^T about c: the matrix M (rows) becomes A M, its translation A T + (c - A c)
    const glm::mat3 A = glm::mat3(k) + (1.0f - k) * glm::outerProduct(d, d);
    const glm::vec3 shift = c - A * c;
    glm::vec4 out[3];
    for (int r = 0; r < 3; ++r) {
        out[r] = glm::vec4(0.0f);
        for (int m = 0; m < 3; ++m) out[r] += A[m][r] * row3[m];      // (glm: A[column][row])
        out[r].w += shift[r];
    }
    for (int r = 0; r < 3; ++r) row3[r] = out[r];
}

namespace {
float sstep(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
// (the trunk's middle and half sizes at the height y: pelvis below the Spine joint, belly, chest above Spine2)
void trunk_at(const Trunk& t, float y, glm::vec2& c, glm::vec2& ab) {
    const float k1 = sstep(-0.06f, 0.06f, y), k2 = sstep(t.y_chest - 0.06f, t.y_chest + 0.06f, y);
    auto at = [&](float p, float b, float ch) { return glm::mix(glm::mix(p, b, k1), ch, k2); };
    c = glm::vec2(at(t.c[0].x, t.c[1].x, t.c[2].x), at(t.c[0].z, t.c[1].z, t.c[2].z));
    ab = glm::max(glm::vec2(at(t.a[0], t.a[1], t.a[2]), at(t.b[0], t.b[1], t.b[2])), glm::vec2(0.02f));
}
}  // namespace

float trunk_rho(const Trunk& t, glm::vec3 q) {
    glm::vec2 c, ab;
    trunk_at(t, q.y, c, ab);
    return glm::length((glm::vec2(q.x, q.z) - c) / ab);
}

glm::vec3 clear_target(const Trunk& clip, const Trunk& own, glm::vec3 q_clip, glm::vec3 q_own, float most) {
    if (!clip.ok || !own.ok) return q_own;
    glm::vec2 c, ab;
    trunk_at(own, q_own.y, c, ab);
    // (and never inside its own trunk: the joint's middle an arm's thickness outside the side)
    const float clip_rho = trunk_rho(clip, q_clip), have = trunk_rho(own, q_own);
    const float want = std::max(clip_rho, 1.0f + own.arm_r / std::max(std::min(ab.x, ab.y), 0.05f));
    // (near the trunk only: beside or before it - not over the shoulders, not under the hips, not at arm's length)
    const float w = (1.0f - sstep(1.4f, 2.4f, clip_rho)) * sstep(clip.y_low - 0.10f, clip.y_low, q_clip.y) * (1.0f - sstep(clip.y_top, clip.y_top + 0.12f, q_clip.y));
    if (w <= 0.0f || have >= want || have < 1e-3f) return q_own;
    glm::vec2 d = (glm::vec2(q_own.x, q_own.z) - c) * (w * (want / have - 1.0f));
    if (const float l = glm::length(d); l > most) d *= most / l;
    return glm::vec3(q_own.x + d.x, q_own.y, q_own.z + d.y);
}

float clav_reach(std::span<glm::mat3> R, std::span<glm::vec3> P, const Limbs& L, int s, glm::vec3 target) {
    const int n = int(std::min(R.size(), P.size()));
    const Limb& l = L.arms[s];
    const int c = L.clav[s];
    if (c < 0 || c >= n || l.root < 0 || l.mid < 0 || l.end < 0 || l.root >= n || l.mid >= n || l.end >= n) return 0.0f;
    const glm::vec3 pc = P[size_t(c)], pa = P[size_t(l.root)];
    const float arm = (glm::distance(pa, P[size_t(l.mid)]) + glm::distance(P[size_t(l.mid)], P[size_t(l.end)])) * 0.985f;
    const float deficit = glm::distance(target, pa) - arm, lc = glm::distance(pa, pc);
    if (deficit <= 0.0f || lc < 1e-4f || glm::distance(target, pc) < 1e-4f) return 0.0f;
    // (the shoulder joint swung about the collarbone's root toward the grip: the turn that takes it most of the way, at most clav_most)
    const glm::vec3 d0 = glm::normalize(pa - pc), d1 = glm::normalize(target - pc);
    const float full = std::acos(std::clamp(glm::dot(d0, d1), -1.0f, 1.0f));
    if (full < 1e-4f) return 0.0f;
    const float ang = std::min({ 1.3f * deficit / lc, full, L.clav_most });
    // (forward and up toward it, never down past the floor: anim/shoulder_girdle.h)
    const glm::mat3 A = anim::girdle::turn(d0, d1, ang, L.clav_floor[s]);
    R[size_t(c)] = A * R[size_t(c)];
    for (int j : L.below_clav[s])
        if (j >= 0 && j < n) { R[size_t(j)] = A * R[size_t(j)]; P[size_t(j)] = pc + A * (P[size_t(j)] - pc); }
    return glm::distance(P[size_t(l.root)], pa);
}

float fit_pose(std::span<glm::mat3> R, std::span<glm::vec3> Pb, std::span<const glm::vec3> P, std::span<const glm::vec3> rest,
               std::span<const glm::vec3> g, const Limbs& L, const float hand_w[2], float drawn, float seat) {
    const int n = int(std::min({ R.size(), Pb.size(), P.size(), rest.size(), g.size() }));
    float most = 0.0f;
    for (int s = 0; s < 2; ++s) {
        const int a = L.legs[s].end;
        if (a < 0 || a >= n) continue;
        const glm::vec3 t = foot_target(Pb[size_t(a)], g[size_t(a)].y, P[size_t(a)].y, rest[size_t(a)].y, 0.08f, drawn, seat);
        most = std::max(most, reach(R, Pb, L.legs[s], t, 1.0f, L.below[s]));
    }
    for (int s = 0; s < 2; ++s) {
        const int h = L.arms[s].end;
        if (h < 0 || h >= n || !hand_w || hand_w[s] <= 0.0f) continue;
        const glm::vec3 want = glm::mix(P[size_t(h)], P[size_t(h)] / std::max(drawn, 0.5f), seat);
        most = std::max(most, clav_reach(R, Pb, L, s, glm::mix(Pb[size_t(h)], want, std::min(hand_w[s], 1.0f))));
        most = std::max(most, reach(R, Pb, L.arms[s], glm::mix(P[size_t(h)], P[size_t(h)] / std::max(drawn, 0.5f), seat), hand_w[s], L.below[2 + s]));
    }
    // a free arm round this body's own trunk (see Trunk): the elbow about the shoulder, then the wrist about the elbow
    if (L.trunk_clip && L.trunk_own && L.trunk_clip->ok && L.trunk_own->ok && L.spine >= 0 && L.spine < n && L.chest >= 0 && L.chest < n) {
        const glm::mat3 Rt = R[size_t(L.chest)], Rti = glm::transpose(Rt);          // (the same turn for the clip and the build)
        const glm::vec3 oc = P[size_t(L.spine)], ob = Pb[size_t(L.spine)];
        for (int s = 0; s < 2; ++s) {
            const Limb& l = L.arms[s];
            const float f = 1.0f - (hand_w ? std::clamp(hand_w[s], 0.0f, 1.0f) : 0.0f);
            if (f <= 0.0f || l.root < 0 || l.mid < 0 || l.end < 0 || l.root >= n || l.mid >= n || l.end >= n) continue;
            const int piv[2] = { l.root, l.mid }, tip[2] = { l.mid, l.end };
            for (int k = 0; k < 2; ++k) {
                const glm::vec3 qo = Rti * (Pb[size_t(tip[k])] - ob);
                const glm::vec3 qt = glm::mix(qo, clear_target(*L.trunk_clip, *L.trunk_own, Rti * (P[size_t(tip[k])] - oc), qo), f);
                if (glm::distance(qt, qo) < 1e-5f) continue;
                const glm::vec3 a = Pb[size_t(piv[k])];
                const glm::mat3 A = arc(Pb[size_t(tip[k])] - a, ob + Rt * qt - a);
                auto turn = [&](int j) { R[size_t(j)] = A * R[size_t(j)]; Pb[size_t(j)] = a + A * (Pb[size_t(j)] - a); };
                R[size_t(piv[k])] = A * R[size_t(piv[k])];
                if (k == 0) turn(l.mid);
                turn(l.end);
                for (int j : L.below[2 + s]) if (j >= 0 && j < n) turn(j);
                most = std::max(most, glm::distance(qt, qo));
            }
        }
    }
    return most;
}

}  // namespace vibe::build_fit
