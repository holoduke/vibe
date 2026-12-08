// HUMAN JOINT RANGES - the table and the soft clamp (joint_limits.h).
#include "anim/joint_limits.h"

#include <algorithm>
#include <cmath>

namespace vibe::anim::limits {

namespace {

constexpr float kDeg = 57.2957795f, kRad = 1.0f / kDeg;
const glm::quat kI(1.0f, 0.0f, 0.0f, 0.0f);

glm::vec3 norm_or(glm::vec3 v, glm::vec3 fb) {
    const float l = glm::length(v);
    return l > 1e-6f ? v / l : fb;
}
float soft_abs(float x, float lim, float w) { return x >= 0.0f ? soft_max(x, lim, w) : -soft_max(-x, lim, w); }
float soft_range(float x, float lo, float hi, float w) { return x >= 0.0f ? soft_max(x, hi, w) : -soft_max(-x, -lo, w); }
float smooth01(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
glm::quat slerp_from_i(glm::quat d, float w) {
    if (d.w < 0.0f) d = -d;
    return glm::normalize(glm::slerp(kI, d, w));
}
glm::quat slerp_q(glm::quat a, glm::quat b, float w) {
    if (glm::dot(a, b) < 0.0f) b = -b;
    return glm::normalize(glm::slerp(a, b, w));
}
float qangle(glm::quat q) { return 2.0f * std::acos(std::min(1.0f, std::fabs(q.w))); }

// Puts the wanted rotations (s.set / s.want) on the pose: every other joint keeps its turn against its parent, positions are
// carried by the parent's change (bones rigid; what a joint is moved by beyond its bone - the hips over the root - kept).
void propagate(std::span<glm::quat> R, std::span<glm::vec3> P, std::span<const int> parents, Scratch& s) {
    const size_t n = R.size();
    s.R0.assign(R.begin(), R.end());
    s.P0.assign(P.begin(), P.end());
    s.D.assign(n, kI);
    s.moved.assign(n, 0);
    std::vector<uint8_t>& moved = s.moved;
    for (size_t j = 0; j < n; ++j) {
        const int p = parents[j];
        const bool pm = p >= 0 && moved[size_t(p)];
        if (pm) P[j] = P[size_t(p)] + s.D[size_t(p)] * (s.P0[j] - s.P0[size_t(p)]);
        if (s.set[j]) {
            R[j] = glm::normalize(s.want[j]);
            s.D[j] = R[j] * glm::inverse(s.R0[j]);
            moved[j] = 1;
        } else if (pm) {
            s.D[j] = s.D[size_t(p)];
            R[j] = glm::normalize(s.D[j] * s.R0[j]);
            moved[j] = 1;
        }
    }
    std::fill(s.set.begin(), s.set.end(), uint8_t(0));
}

void want(Scratch& s, int j, glm::quat q) {
    if (j < 0) return;
    s.set[size_t(j)] = 1;
    s.want[size_t(j)] = q;
}

// Bent backward by h degrees (h > 0): the soft limit up to 2 x the limit, then (to 8 x) turned over to bent FORWARD by as much
// (the end as far from the root as before), eased in between - continuous in h.
float hyper_flex(float h, float lim, float w) {
    const float soft = -soft_max(h, lim, w);
    return glm::mix(soft, h, smooth01(2.0f * lim, 8.0f * lim, h));
}

// A hinge u -> l -> e (knee or elbow). Returns how far it was corrected (degrees: the upper bone's roll plus the lower bone's
// turn); writes the wants.
//   sideways   first the UPPER bone is rolled about its own axis (hip / shoulder rotation, up to `max_roll`) so its hinge plane
//              holds the lower bone: nothing moves but the roll - knee and ankle, elbow and wrist stay exactly where they were;
//              what the roll may not do is eased along the cone of the same bend (the end as far away)
//   backward   past the limit: turned over to bent forward (hyper_flex), the whole limb then turned about the root joint so the
//              end is where it was
float fix_hinge(std::span<const glm::quat> R, std::span<const glm::vec3> P, Scratch& s, int u, int l, int e, glm::vec3 flex_dir,
                float lim_hyper, float lim_side, float lim_flex, float max_roll, float width) {
    if (u < 0 || l < 0 || e < 0) return 0.0f;
    const glm::quat Ru = R[size_t(u)];
    const glm::vec3 a0 = norm_or(glm::inverse(Ru) * (P[size_t(l)] - P[size_t(u)]), glm::vec3(0, -1, 0));
    const glm::vec3 n = norm_or(flex_dir - a0 * glm::dot(flex_dir, a0), glm::vec3(0, 0, -1));
    const glm::vec3 sd = glm::cross(a0, n);
    const glm::vec3 Dw = P[size_t(e)] - P[size_t(l)];
    const float L2 = glm::length(Dw);
    if (L2 < 1e-5f) return 0.0f;
    glm::vec3 d = glm::inverse(Ru) * (Dw / L2);
    float x = glm::dot(d, a0), y = glm::dot(d, n), z = glm::dot(d, sd);
    const float side = std::asin(std::clamp(z, -1.0f, 1.0f)) * kDeg;
    const float side1 = soft_abs(side, lim_side, std::min(width, 0.8f * lim_side));
    float roll = 0.0f;
    glm::quat Ru1 = Ru;
    if (side1 != side) {
        const float rho = std::sqrt(y * y + z * z);
        if (rho > 1e-4f) {
            // the roll that brings the side bend to side1, for a limb bent FORWARD (its bend to the front half); one bent the wrong
            // way is not rolled round (it is turned over below), and in between the roll fades (|phi| 70 .. 110 degrees) - no
            // jump where a limb bent straight sideways tips from one half to the other
            const float phi = std::atan2(z, y);
            const float a = std::asin(std::clamp(std::sin(side1 * kRad) / rho, -1.0f, 1.0f));
            const float fade = 1.0f - smooth01(70.0f, 110.0f, std::fabs(phi) * kDeg);
            roll = std::clamp((phi - a) * fade, -max_roll * kRad, max_roll * kRad);
            Ru1 = glm::normalize(Ru * glm::angleAxis(roll, a0));
            d = glm::inverse(Ru1) * (Dw / L2);
            x = glm::dot(d, a0); y = glm::dot(d, n); z = glm::dot(d, sd);
        }
        if (std::fabs(z) > std::sin(std::fabs(side1) * kRad) + 1e-5f) {      // (beyond the roll: along the cone, x kept)
            z = std::sin(side1 * kRad);
            const float yy = std::sqrt(std::max(0.0f, 1.0f - x * x - z * z));
            y = yy * std::clamp(y / 0.05f, -1.0f, 1.0f);      // (through y = 0 without a jump; the direction is normalised below)
        }
    }
    const float rho = std::sqrt(x * x + y * y);
    const float flex = std::atan2(y, x) * kDeg;
    const float flex1 = flex < 0.0f ? hyper_flex(-flex, lim_hyper, std::min(width, 0.8f * lim_hyper))
                                    : soft_max(flex, lim_flex, width);
    if (flex1 != flex) { x = rho * std::cos(flex1 * kRad); y = rho * std::sin(flex1 * kRad); }
    const glm::vec3 d1 = norm_or(a0 * x + n * y + sd * z, d);
    const float turned = std::acos(std::clamp(glm::dot(d, d1), -1.0f, 1.0f)) * kDeg;
    if (turned + std::fabs(roll) * kDeg < 0.1f) return 0.0f;          // (a tenth of a degree is nothing to show: a pose left as it is)
    const glm::quat Rl = glm::normalize(Ru1 * quat_from_to(d, d1) * glm::inverse(Ru1) * R[size_t(l)]);
    // the whole limb about the root joint: the end where it was
    const glm::vec3 pe1 = P[size_t(l)] + Ru1 * d1 * L2;
    const glm::quat T = turned < 1e-3f ? glm::quat(1, 0, 0, 0) : quat_from_to(norm_or(pe1 - P[size_t(u)], a0), norm_or(P[size_t(e)] - P[size_t(u)], a0));
    want(s, u, T * Ru1);
    want(s, l, T * Rl);
    want(s, e, R[size_t(e)]);
    return turned + std::fabs(roll) * kDeg;
}

}  // namespace

float soft_max(float x, float lim, float w) {
    w = std::max(w, 1e-4f);
    const float k = lim - w;
    if (x <= k) return x;
    return k + w * std::tanh((x - k) / w);
}

void to_ypr(glm::quat q, float& yaw, float& pitch, float& roll) {
    const glm::vec3 fw = q * glm::vec3(0.0f, 0.0f, -1.0f);
    yaw = std::atan2(fw.x, -fw.z);
    pitch = std::asin(std::clamp(fw.y, -1.0f, 1.0f));
    const glm::quat base = glm::angleAxis(-yaw, glm::vec3(0, 1, 0)) * glm::angleAxis(pitch, glm::vec3(1, 0, 0));
    glm::quat r = glm::inverse(base) * q;          // (a turn about Z: it keeps -Z)
    if (r.w < 0.0f) r = -r;
    roll = 2.0f * std::atan2(r.z, r.w);
}

glm::quat from_ypr(float yaw, float pitch, float roll) {
    return glm::angleAxis(-yaw, glm::vec3(0, 1, 0)) * glm::angleAxis(pitch, glm::vec3(1, 0, 0)) * glm::angleAxis(roll, glm::vec3(0, 0, 1));
}

Table runtime_table() {
    // Every limit 2 degrees past the cook's, eased over those 2: the soft zone begins where the cook's limit is, so a cooked pose
    // (always inside the cook's limits) is never changed again - only what a layer adds past them (a soft clamp applied twice
    // would shrink the ranges a little more every time).
    Table t;
    float* lims[] = { &t.knee_hyper, &t.knee_side, &t.elbow_hyper, &t.elbow_side, &t.elbow_flex, &t.wrist_bend, &t.wrist_twist,
                      &t.head_yaw, &t.head_up, &t.head_down, &t.head_roll, &t.spine_twist, &t.spine_side, &t.spine_bend, &t.spine_back };
    for (float* l : lims) *l += 2.0f;
    t.width = 2.0f;
    t.spine_twist = 64.0f;          // (the aim's hips warp: 60 by design - character_animator.h max_hips_warp)
    return t;
}

Joints joints_of(const Rig& r) {
    Joints j;
    j.hips = r[Role::Hips];
    j.spine[0] = r[Role::Spine]; j.spine[1] = r[Role::Spine1]; j.spine[2] = r[Role::Spine2];
    j.neck = r[Role::Neck]; j.head = r[Role::Head];
    const Role sh[2] = { Role::LeftShoulder, Role::RightShoulder }, ar[2] = { Role::LeftArm, Role::RightArm };
    const Role fo[2] = { Role::LeftForeArm, Role::RightForeArm }, ha[2] = { Role::LeftHand, Role::RightHand };
    const Role up[2] = { Role::LeftUpLeg, Role::RightUpLeg }, lg[2] = { Role::LeftLeg, Role::RightLeg }, ft[2] = { Role::LeftFoot, Role::RightFoot };
    for (int k = 0; k < 2; ++k) {
        j.shoulder[k] = r[sh[k]]; j.arm[k] = r[ar[k]]; j.fore[k] = r[fo[k]]; j.hand[k] = r[ha[k]];
        j.up[k] = r[up[k]]; j.leg[k] = r[lg[k]]; j.foot[k] = r[ft[k]];
    }
    return j;
}

bool clamp_pose(std::span<glm::quat> R, std::span<glm::vec3> P, std::span<const int> parents, const Joints& j, const Table& t,
                Scratch& s, Stats* st) {
    const size_t n = R.size();
    if (P.size() != n || parents.size() != n) return false;
    s.set.assign(n, 0);
    s.want.resize(n);
    if (st) ++st->frames;
    bool changed = false;
    const float w = t.width;

    // ---- 1. the trunk and the head ----
    const int C = j.spine[2];
    if (j.hips >= 0 && C >= 0 && j.head >= 0) {
        const glm::quat Rh = R[size_t(j.hips)], Rc = R[size_t(C)], Rd = R[size_t(j.head)];
        float ys, ps, rs, yh, ph, rh;
        to_ypr(glm::inverse(Rh) * Rc, ys, ps, rs);
        to_ypr(glm::inverse(Rc) * Rd, yh, ph, rh);
        // (toward a pitch of 90 degrees yaw and roll become one turn and their split jumps about: their clamp fades out from 50
        //  to 75 - a body bowed that far is not clamped for its twist, rather than given a twist that jumps)
        auto gimbal = [&](float p) { return 1.0f - smooth01(50.0f, 75.0f, std::fabs(p) * kDeg); };
        auto clamp_head = [&](float& y, float& p, float& r) {
            const float g = gimbal(p);
            y = glm::mix(y, soft_abs(y * kDeg, t.head_yaw, w) * kRad, g);
            r = glm::mix(r, soft_abs(r * kDeg, t.head_roll, w) * kRad, g);
            p = soft_range(p * kDeg, -t.head_down, t.head_up, w) * kRad;
        };
        float yh1 = yh, ph1 = ph, rh1 = rh;
        clamp_head(yh1, ph1, rh1);
        // the spine takes what the head may not - all of a turn, half of a nod or a tilt (and its own excess is eased)
        const float gs = gimbal(ps);
        const float ys1 = glm::mix(ys, soft_abs((ys + yh - yh1) * kDeg, t.spine_twist, w) * kRad, gs);
        const float ps1 = soft_range((ps + t.head_pitch_to_spine * (ph - ph1)) * kDeg, -t.spine_bend, t.spine_back, w) * kRad;
        const float rs1 = glm::mix(rs, soft_abs((rs + t.head_pitch_to_spine * (rh - rh1)) * kDeg, t.spine_side, w) * kRad, gs);
        const float dsp = std::max({ std::fabs(ys1 - ys), std::fabs(ps1 - ps), std::fabs(rs1 - rs) });
        const float dhd = std::max({ std::fabs(yh1 - yh), std::fabs(ph1 - ph), std::fabs(rh1 - rh) });
        if (std::max(dsp, dhd) > 0.1f * kRad) {          // (a tenth of a degree is nothing to show)
            const glm::quat C1 = glm::normalize(Rh * from_ypr(ys1, ps1, rs1));
            const glm::quat Dc = C1 * glm::inverse(Rc);
            const float share[3] = { 1.0f / 3.0f, 2.0f / 3.0f, 1.0f };
            for (int k = 0; k < 3; ++k)
                if (j.spine[k] >= 0) want(s, j.spine[k], (k == 2 ? Dc : slerp_from_i(Dc, share[k])) * R[size_t(j.spine[k])]);
            // the head: where it looked, within its range on the new chest
            float y2, p2, r2;
            to_ypr(glm::inverse(C1) * Rd, y2, p2, r2);
            clamp_head(y2, p2, r2);
            const glm::quat H1 = glm::normalize(C1 * from_ypr(y2, p2, r2));
            want(s, j.head, H1);
            if (j.neck >= 0) want(s, j.neck, slerp_q(Dc, H1 * glm::inverse(Rd), 0.5f) * R[size_t(j.neck)]);
            // the upper arms keep their direction (hands stay near what they hold)
            if (dsp > 1e-5f) for (int k = 0; k < 2; ++k) if (j.arm[k] >= 0) want(s, j.arm[k], R[size_t(j.arm[k])]);
            if (st) {
                st->note(dsp * kDeg, "spine");
                st->note(qangle(H1 * glm::inverse(Rd)) * kDeg, "head");
            }
            propagate(R, P, parents, s);
            changed = true;
        }
    }

    // ---- 2. the limbs: knees, elbows, wrists ----
    bool limbs = false;
    for (int k = 0; k < 2; ++k) {
        const float dk = fix_hinge(R, P, s, j.up[k], j.leg[k], j.foot[k], glm::vec3(0, 0, 1), t.knee_hyper, t.knee_side, 179.0f, t.hip_roll, w);
        if (dk > 0.0f) { limbs = true; if (st) st->note(dk, "knee"); }
        const float de = fix_hinge(R, P, s, j.arm[k], j.fore[k], j.hand[k], glm::vec3(0, 0, -1), t.elbow_hyper, t.elbow_side, t.elbow_flex, t.shoulder_roll, w);
        if (de > 0.0f) { limbs = true; if (st) st->note(de, "elbow"); }
        // the wrist (on the forearm as the elbow left it; the hand's turn in the world as it is)
        const int f = j.fore[k], h = j.hand[k];
        if (f < 0 || h < 0) continue;
        glm::quat Rf = s.set[size_t(f)] ? s.want[size_t(f)] : R[size_t(f)];
        const glm::quat Rd = R[size_t(h)];
        const glm::vec3 a = norm_or(glm::inverse(R[size_t(f)]) * (P[size_t(h)] - P[size_t(f)]), glm::vec3(1, 0, 0));
        auto split = [&](glm::quat q, float& tw, glm::quat& sw) {
            if (q.w < 0.0f) q = -q;
            const float pr = glm::dot(glm::vec3(q.x, q.y, q.z), a);
            tw = 2.0f * std::atan2(pr, q.w);
            if (tw > glm::pi<float>()) tw -= 2.0f * glm::pi<float>();
            sw = glm::normalize(q * glm::inverse(glm::angleAxis(tw, a)));
        };
        float tw;
        glm::quat sw;
        split(glm::inverse(Rf) * Rd, tw, sw);
        // (a hand turned nearly half round is as much one way as the other: the twist's clamp fades out from 150 to 178
        //  degrees rather than flip from +limit to -limit)
        const float wrap = 1.0f - smooth01(150.0f, 178.0f, std::fabs(tw) * kDeg);
        const float tw_lim = glm::mix(tw, soft_abs(tw * kDeg, t.wrist_twist, w) * kRad, wrap);
        const float bend = qangle(sw) * kDeg;
        const float bend1 = soft_max(bend, t.wrist_bend, w);
        if (std::fabs(tw_lim - tw) * kDeg < 0.1f && bend - bend1 < 0.1f) continue;
        // the forearm turns first (pronation / supination live there)
        const float take = std::clamp(tw - tw_lim, -t.forearm_take * kRad, t.forearm_take * kRad);
        if (std::fabs(take) > 1e-5f) {
            Rf = glm::normalize(Rf * glm::angleAxis(take, a));
            split(glm::inverse(Rf) * Rd, tw, sw);
        }
        const float tw1 = glm::mix(tw, soft_abs(tw * kDeg, t.wrist_twist, w) * kRad, wrap);
        glm::quat sw1 = sw;
        const float b0 = qangle(sw);
        if (b0 > 1e-5f) {
            const float b1 = soft_max(b0 * kDeg, t.wrist_bend, w) * kRad;
            glm::quat q = sw.w < 0.0f ? -sw : sw;
            const glm::vec3 ax = norm_or(glm::vec3(q.x, q.y, q.z), a);
            sw1 = glm::angleAxis(b1, ax);
        }
        want(s, f, Rf);
        want(s, h, glm::normalize(Rf * sw1 * glm::angleAxis(tw1, a)));
        limbs = true;
        if (st) st->note(qangle(glm::inverse(Rd) * s.want[size_t(h)]) * kDeg + std::fabs(take) * kDeg, "wrist");
    }
    if (limbs) { propagate(R, P, parents, s); changed = true; }
    if (st && changed) ++st->changed;
    return changed;
}

}  // namespace vibe::anim::limits
