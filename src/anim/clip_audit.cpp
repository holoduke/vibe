// CLIP AUDIT - what makes a motion look wrong, in numbers (clip_audit.h).
#include "anim/clip_audit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace vibe::anim::audit {

namespace {

constexpr float kDeg = 57.2957795f;

float angle_deg(glm::quat q) {
    const float w = std::min(1.0f, std::fabs(q.w));
    return 2.0f * std::acos(w) * kDeg;
}
glm::vec3 safe_norm(glm::vec3 v, glm::vec3 fb) {
    const float l = glm::length(v);
    return l > 1e-6f ? v / l : fb;
}
float percentile(std::vector<float> v, float p) {
    if (v.empty()) return 0.0f;
    const size_t k = std::min(v.size() - 1, size_t(p * float(v.size() - 1) + 0.5f));
    std::nth_element(v.begin(), v.begin() + ptrdiff_t(k), v.end());
    return v[k];
}

}  // namespace

void PoseTrack::push(std::span<const glm::mat4> model) {
    if (frames == 0) joints = int(model.size());
    for (const glm::mat4& m : model) {
        R.push_back(glm::normalize(glm::quat_cast(glm::mat3(m))));
        P.push_back(glm::vec3(m[3]));
    }
    ++frames;
}

void hinge_angles(glm::quat R_upper, glm::quat R_lower, glm::vec3 upper_dir, glm::vec3 lower_dir, glm::vec3 flex_dir,
                  float& flex_deg, float& side_deg) {
    const glm::vec3 a0 = safe_norm(upper_dir, glm::vec3(0, -1, 0));
    const glm::vec3 f0 = safe_norm(lower_dir, a0);
    const glm::vec3 n = safe_norm(flex_dir - a0 * glm::dot(flex_dir, a0), glm::vec3(0, 0, -1));
    const glm::vec3 s = glm::cross(a0, n);
    const glm::vec3 d = glm::normalize(glm::inverse(R_upper) * R_lower * f0);
    auto flex = [&](glm::vec3 v) { return std::atan2(glm::dot(v, n), glm::dot(v, a0)); };
    auto side = [&](glm::vec3 v) { return std::asin(std::clamp(glm::dot(v, s), -1.0f, 1.0f)); };
    flex_deg = flex(d) * kDeg;      // (from straight: this rig's rest already bends the elbows)
    side_deg = side(d) * kDeg;
}

void swing_twist(glm::quat q, glm::vec3 axis, float& swing_deg, float& twist_deg) {
    axis = safe_norm(axis, glm::vec3(0, 1, 0));
    if (q.w < 0.0f) q = -q;
    const float pr = glm::dot(glm::vec3(q.x, q.y, q.z), axis);
    glm::quat tw(q.w, axis * pr);
    const float l = glm::length(glm::vec4(tw.w, tw.x, tw.y, tw.z));
    tw = l > 1e-6f ? glm::quat(tw.w / l, tw.x / l, tw.y / l, tw.z / l) : glm::quat(1, 0, 0, 0);
    twist_deg = 2.0f * std::atan2(pr, q.w) * kDeg;
    if (twist_deg > 180.0f) twist_deg -= 360.0f;
    swing_deg = angle_deg(q * glm::inverse(tw));
}

ClipAudit audit_track(const PoseTrack& t, const Rig& rig, std::span<const int> parents, std::span<const glm::vec3> rest, const Limits& lim) {
    ClipAudit a;
    const int F = t.frames;
    a.seconds = F > 1 ? float(F - 1) / t.rate : 0.0f;
    if (F < 2 || t.joints != int(parents.size())) return a;
    auto J = [&](Role r) { return rig[r]; };
    const int root = J(Role::Root), hips = J(Role::Hips), chest = J(Role::Spine2), neck = J(Role::Neck), head = J(Role::Head);
    const int sh[2] = { J(Role::LeftShoulder), J(Role::RightShoulder) }, arm[2] = { J(Role::LeftArm), J(Role::RightArm) };
    const int fore[2] = { J(Role::LeftForeArm), J(Role::RightForeArm) }, hand[2] = { J(Role::LeftHand), J(Role::RightHand) };
    const int up[2] = { J(Role::LeftUpLeg), J(Role::RightUpLeg) }, leg[2] = { J(Role::LeftLeg), J(Role::RightLeg) };
    const int foot[2] = { J(Role::LeftFoot), J(Role::RightFoot) }, toe[2] = { J(Role::LeftToe), J(Role::RightToe) };
    const float dt = 1.0f / t.rate;
    auto root_frame = [&](int f, int j) {           // a joint's place in the root's frame (the travel taken out)
        if (root < 0) return t.p(f, j);
        return glm::inverse(t.r(f, root)) * (t.p(f, j) - t.p(f, root));
    };

    // ---- feet ----
    {
        std::vector<float> speeds;
        int planted = 0, floating = 0, run_float = 0;
        float sink = 0.0f;
        const float hips_rest = hips >= 0 ? rest[size_t(hips)].y : 1.0f;
        for (int k = 0; k < 2; ++k) {
            if (foot[k] < 0) continue;
            const float h0 = rest[size_t(foot[k])].y, t0 = toe[k] >= 0 ? rest[size_t(toe[k])].y : 0.0f;
            // (planted: low against the clip's own floor for this foot - its 3rd-percentile ankle height - so a clip
            //  whose floor is off still has its stances found; the offset itself is `sink` / hover)
            std::vector<float> ys(static_cast<size_t>(F));
            for (int f = 0; f < F; ++f) ys[size_t(f)] = t.p(f, foot[k]).y;
            const float floor_y = percentile(ys, 0.03f);
            int run = 0;
            for (int f = 0; f <= F; ++f) {
                const bool low = f < F && t.p(f, foot[k]).y < floor_y + lim.planted_height;
                if (f < F) {
                    sink = std::max(sink, h0 - t.p(f, foot[k]).y);
                    if (toe[k] >= 0) sink = std::max(sink, t0 - t.p(f, toe[k]).y);
                }
                if (low) { ++run; continue; }
                if (run >= 3) {                     // a plant [f - run, f): its inner steps
                    planted += run;
                    for (int g = f - run + 1; g < f - 2; ++g) {
                        const glm::vec3 d = t.p(g + 1, foot[k]) - t.p(g, foot[k]);
                        speeds.push_back(std::sqrt(d.x * d.x + d.z * d.z) / dt * 100.0f);
                    }
                }
                run = 0;
            }
        }
        // hovering: standing up (the hips high) with both feet clear of the floor for half a second or more
        for (int f = 0; f <= F; ++f) {
            bool fl = false;
            if (f < F && hips >= 0 && foot[0] >= 0 && foot[1] >= 0 && t.p(f, hips).y > 0.8f * hips_rest) {
                fl = true;
                for (int k = 0; k < 2; ++k) {
                    float lo = t.p(f, foot[k]).y - rest[size_t(foot[k])].y;
                    if (toe[k] >= 0) lo = std::min(lo, t.p(f, toe[k]).y - rest[size_t(toe[k])].y);
                    if (lo < lim.float_height) fl = false;
                }
            }
            if (fl) { ++run_float; continue; }
            if (float(run_float) * dt >= 0.5f) floating += run_float;
            run_float = 0;
        }
        a.planted_share = float(planted) / float(2 * F);
        if (!speeds.empty()) {
            double s = 0.0;
            for (float v : speeds) s += v;
            a.skate_cms = float(s / double(speeds.size()));
            a.skate_p95_cms = percentile(speeds, 0.95f);
        }
        a.sink_cm = std::max(0.0f, sink) * 100.0f;
        a.float_share = float(floating) / float(F);
    }

    // ---- joint ranges ----
    {
        int bad_frames = 0;
        float worst_excess = 0.0f;
        char worst[96] = "";
        auto check = [&](float v, float limit, float& keep, const char* what, int side, int f, bool& bad) {
            keep = std::max(keep, v);
            if (v > limit) {
                bad = true;
                if (v - limit > worst_excess) {
                    worst_excess = v - limit;
                    std::snprintf(worst, sizeof(worst), "%s%s %.0f deg @%.1fs", what, side < 0 ? "" : side == 0 ? " L" : " R", double(v), double(f) * double(dt));
                }
            }
        };
        for (int f = 0; f < F; ++f) {
            bool bad = false;
            for (int k = 0; k < 2; ++k) {
                if (up[k] >= 0 && leg[k] >= 0 && foot[k] >= 0) {
                    float fx, sd;
                    hinge_angles(t.r(f, up[k]), t.r(f, leg[k]), rest[size_t(leg[k])] - rest[size_t(up[k])], rest[size_t(foot[k])] - rest[size_t(leg[k])],
                                 glm::vec3(0, 0, 1), fx, sd);
                    check(-fx, lim.knee_hyper, a.knee_hyper, "knee hyper", k, f, bad);
                    check(std::fabs(sd), lim.knee_side, a.knee_side, "knee side", k, f, bad);
                }
                if (arm[k] >= 0 && fore[k] >= 0 && hand[k] >= 0) {
                    float fx, sd;
                    hinge_angles(t.r(f, arm[k]), t.r(f, fore[k]), rest[size_t(fore[k])] - rest[size_t(arm[k])], rest[size_t(hand[k])] - rest[size_t(fore[k])],
                                 glm::vec3(0, 0, -1), fx, sd);
                    check(-fx, lim.elbow_hyper, a.elbow_hyper, "elbow hyper", k, f, bad);
                    check(std::fabs(sd), lim.elbow_side, a.elbow_side, "elbow side", k, f, bad);
                    check(fx, lim.elbow_flex, a.elbow_flex, "elbow flex", k, f, bad);
                    float sw, tw;
                    swing_twist(glm::inverse(t.r(f, fore[k])) * t.r(f, hand[k]), rest[size_t(hand[k])] - rest[size_t(fore[k])], sw, tw);
                    check(sw, lim.wrist_bend, a.wrist_bend, "wrist bend", k, f, bad);
                    check(std::fabs(tw), lim.wrist_twist, a.wrist_twist, "wrist twist", k, f, bad);
                }
            }
            if (chest >= 0 && head >= 0) {
                const glm::quat q = glm::inverse(t.r(f, chest)) * t.r(f, head);
                const glm::vec3 fw = q * glm::vec3(0, 0, -1), rt = q * glm::vec3(1, 0, 0);
                const float yaw = std::atan2(fw.x, -fw.z) * kDeg, pitch = std::asin(std::clamp(fw.y, -1.0f, 1.0f)) * kDeg;
                const float roll = std::asin(std::clamp(rt.y, -1.0f, 1.0f)) * kDeg;
                check(std::fabs(yaw), lim.head_yaw, a.head_yaw, "head turn", -1, f, bad);
                check(-pitch, lim.head_down, a.head_down, "head down", -1, f, bad);
                check(pitch, lim.head_up, a.head_up, "head up", -1, f, bad);
                check(std::fabs(roll), lim.head_roll, a.head_roll, "head tilt", -1, f, bad);
            }
            if (hips >= 0 && chest >= 0) {
                const glm::quat q = glm::inverse(t.r(f, hips)) * t.r(f, chest);
                const glm::vec3 fw = q * glm::vec3(0, 0, -1), rt = q * glm::vec3(1, 0, 0);
                check(std::fabs(std::atan2(fw.x, -fw.z) * kDeg), lim.spine_twist, a.spine_twist, "spine twist", -1, f, bad);
                check(-std::asin(std::clamp(fw.y, -1.0f, 1.0f)) * kDeg, lim.spine_bend, a.spine_bend, "spine bend", -1, f, bad);
                check(std::fabs(std::asin(std::clamp(rt.y, -1.0f, 1.0f)) * kDeg), lim.spine_side, a.spine_side, "spine side", -1, f, bad);
            }
            bad_frames += bad;
        }
        a.limit_share = float(bad_frames) / float(F);
        a.worst_limit = worst;
    }

    // ---- pops, speed, acceleration (the rig's role joints: no fingers, no face) ----
    {
        std::vector<int> js;
        for (int r = 0; r < int(Role::Count); ++r)
            if (r != int(Role::Root) && rig.role[r] >= 0) js.push_back(rig.role[r]);
        auto local = [&](int f, int j) {
            const int p = parents[size_t(j)];
            return p >= 0 ? glm::inverse(t.r(f, p)) * t.r(f, j) : t.r(f, j);
        };
        std::vector<float> step(size_t(F - 1));
        std::vector<glm::vec3> w(size_t(F - 1));
        for (int j : js) {
            for (int f = 0; f + 1 < F; ++f) {
                const glm::quat d = glm::inverse(local(f, j)) * local(f + 1, j);
                step[size_t(f)] = angle_deg(d);
                w[size_t(f)] = quat_to_scaled_axis(d) * t.rate;
                a.peak_rads = std::max(a.peak_rads, step[size_t(f)] / kDeg * t.rate);
                if (f > 0) a.peak_acc = std::max(a.peak_acc, glm::length(w[size_t(f)] - w[size_t(f - 1)]) * t.rate);
            }
            for (int f = 0; f + 1 < F; ++f) {
                if (step[size_t(f)] < lim.pop_min_deg) continue;
                float nb[6];
                int n = 0;
                for (int g = f - 3; g <= f + 3; ++g)
                    if (g != f && g >= 0 && g + 1 < F) nb[n++] = step[size_t(g)];
                if (n < 3) continue;
                std::sort(nb, nb + n);
                const float med = nb[n / 2];
                if (step[size_t(f)] > lim.pop_ratio * std::max(med, 0.5f)) {
                    ++a.pops;
                    if (step[size_t(f)] > a.pop_deg) {
                        a.pop_deg = step[size_t(f)];
                        char b[64];
                        std::snprintf(b, sizeof(b), "j%d @%.1fs", j, double(f) * double(dt));
                        a.pop_joint = b;
                    }
                }
            }
        }
        // the seam: the last frame against the first
        for (int j : js) a.seam_deg = std::max(a.seam_deg, angle_deg(glm::inverse(local(F - 1, j)) * local(0, j)));
        if (hips >= 0) a.seam_cm = glm::length(root_frame(F - 1, hips) - root_frame(0, hips)) * 100.0f;
    }

    // ---- shake: frame-to-frame noise (RMS, mm) - the 4th difference / 16 ([1 -4 6 -4 1]: a sign that flips every frame
    //      passes whole, a smooth push - a fall hitting the ground, a hit - hardly at all). (2026-12-08, agent "anim2": it was
    //      what a 5-tap binomial smoothing takes away, which counted the shot clips' falls - their hips and head hitting the
    //      ground in 3 - 5 frames, smooth accelerations - as 12 - 18 mm of shake.) ----
    auto jitter = [&](int j) {
        if (j < 0 || F < 5) return 0.0f;
        double s = 0.0;
        int n = 0;
        for (int f = 2; f + 2 < F; ++f) {
            const glm::vec3 r = (root_frame(f - 2, j) - 4.0f * root_frame(f - 1, j) + 6.0f * root_frame(f, j) - 4.0f * root_frame(f + 1, j) + root_frame(f + 2, j)) / 16.0f;
            s += double(glm::dot(r, r));
            ++n;
        }
        return n ? float(std::sqrt(s / n)) * 1000.0f : 0.0f;
    };
    a.hips_jitter_mm = jitter(hips);
    a.head_jitter_mm = jitter(head);

    // ---- turn: the hips' facing (their forward on the ground), summed step by step ----
    if (hips >= 0) {
        auto yaw = [&](int f) { const glm::vec3 fw = t.r(f, hips) * glm::vec3(0, 0, -1); return std::atan2(fw.x, -fw.z); };
        float sum = 0.0f;
        for (int f = 0; f + 1 < F; ++f) sum += wrap_angle(yaw(f + 1) - yaw(f));
        a.turn_deg = sum * kDeg;
    }

    // ---- shoulders, rest arms, lean ----
    if (chest >= 0) {
        double rise[2] = { 0.0, 0.0 };
        int tp = 0;
        double lean = 0.0;
        for (int f = 0; f < F; ++f) {
            bool rest_arms = true;
            for (int k = 0; k < 2; ++k) {
                if (sh[k] < 0 || arm[k] < 0) { rest_arms = false; continue; }
                const glm::vec3 v = glm::inverse(t.r(f, chest)) * (t.p(f, arm[k]) - t.p(f, sh[k]));
                rise[k] += double(v.y - (rest[size_t(arm[k])] - rest[size_t(sh[k])]).y);
                if (angle_deg(glm::inverse(t.r(f, chest)) * t.r(f, arm[k])) > 10.0f ||
                    (fore[k] >= 0 && angle_deg(glm::inverse(t.r(f, arm[k])) * t.r(f, fore[k])) > 10.0f)) rest_arms = false;
            }
            tp += rest_arms;
            if (hips >= 0 && neck >= 0) {
                const glm::vec3 d = root_frame(f, neck) - root_frame(f, hips);
                lean += double(std::atan2(-d.z, d.y)) * kDeg;
            }
        }
        a.shrug_cm = float(std::max(rise[0], rise[1]) / F) * 100.0f;
        a.tpose_share = float(tp) / float(F);
        a.lean_deg = float(lean / F);
    }
    score(a, lim);
    return a;
}

bool played_once(std::string_view n) {
    for (const char* s : { "sit_down", "stand_up", "car_", "shot_", "_stop", "_start", "pivot", "_turn", "drive", "vault", "land_hard" })
        if (n.find(s) != std::string_view::npos) return true;
    return false;
}

void score(ClipAudit& a, const Limits& lim) {
    struct Term { const char* name; float v; };
    auto over = [](float v, float limit, float unit) { return std::max(0.0f, v - limit) / unit; };
    const Term terms[] = {
        { "skate", a.planted_share > 0.05f ? over(a.skate_cms, 3.0f, 3.0f) : 0.0f },
        { "sink", over(a.sink_cm, 2.0f, 2.0f) },
        { "hover", a.float_share * 4.0f },
        { "knee hyper", over(a.knee_hyper, lim.knee_hyper, 5.0f) },
        { "knee side", over(a.knee_side, lim.knee_side, 8.0f) },
        { "elbow hyper", over(a.elbow_hyper, lim.elbow_hyper, 5.0f) },
        { "elbow side", over(a.elbow_side, lim.elbow_side, 10.0f) },
        { "elbow flex", over(a.elbow_flex, lim.elbow_flex, 10.0f) },
        { "wrist bend", over(a.wrist_bend, lim.wrist_bend, 10.0f) },
        { "wrist twist", over(a.wrist_twist, lim.wrist_twist, 15.0f) },
        { "head", over(a.head_yaw, lim.head_yaw, 10.0f) + over(a.head_down, lim.head_down, 10.0f) + over(a.head_up, lim.head_up, 10.0f) + over(a.head_roll, lim.head_roll, 10.0f) },
        { "spine", over(a.spine_twist, lim.spine_twist, 10.0f) + over(a.spine_side, lim.spine_side, 10.0f) + over(a.spine_bend, lim.spine_bend, 10.0f) },
        { "ranges", a.limit_share * 3.0f },
        { "pops", std::min(5.0f, float(a.pops) * 0.5f) },
        { "seam", a.loop_played ? over(a.seam_deg, 6.0f, 6.0f) + over(a.seam_cm, 2.0f, 2.0f) : 0.0f },
        { "jitter", over(a.hips_jitter_mm, 1.5f, 1.5f) + over(a.head_jitter_mm, 2.0f, 2.0f) },
        { "limbs in body", over(a.limb_cm, 1.0f, 2.0f) + a.limb_share * 2.0f },
        { "shrug", over(a.shrug_cm, 3.0f, 2.0f) },
        { "T/A pose", a.tpose_share * 5.0f },
    };
    a.score = 0.0f;
    float best = 0.0f;
    a.worst.clear();
    for (const Term& t : terms) {
        a.score += t.v;
        if (t.v > best) { best = t.v; a.worst = t.name; }
    }
}

}  // namespace vibe::anim::audit
