#include "anim/offline/raw_clip.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace vibe::anim::offline {

void clip_fk(const SkeletonDef& s, const RawClip& c, int frame, std::vector<glm::quat>& rot, std::vector<glm::vec3>& pos) {
    const int n = s.size();
    rot.resize(size_t(n));
    pos.resize(size_t(n));
    for (int j = 0; j < n; ++j) {
        const Transform& t = c.at(frame, j);
        const int p = s.parents[size_t(j)];
        if (p < 0) { rot[size_t(j)] = t.r; pos[size_t(j)] = t.t; }
        else {
            rot[size_t(j)] = rot[size_t(p)] * t.r;
            pos[size_t(j)] = pos[size_t(p)] + rot[size_t(p)] * t.t;
        }
    }
}

namespace {
std::vector<float> gauss(const std::vector<float>& x, float sigma) {
    const int r = std::max(1, int(sigma * 3.0f));
    std::vector<float> k(size_t(2 * r + 1));
    float sum = 0.0f;
    for (int i = -r; i <= r; ++i) { k[size_t(i + r)] = std::exp(-0.5f * float(i * i) / (sigma * sigma)); sum += k[size_t(i + r)]; }
    const int n = int(x.size());
    std::vector<float> out(x.size(), 0.0f);
    for (int i = 0; i < n; ++i)
        for (int j = -r; j <= r; ++j) out[size_t(i)] += k[size_t(j + r)] / sum * x[size_t(std::clamp(i + j, 0, n - 1))];
    return out;
}
}  // namespace

void label_contacts(const SkeletonDef& s, RawClip& c, const ContactParams& p) {
    const int feet[2] = { s.find("LeftFoot"), s.find("RightFoot") };
    c.contact.assign(size_t(c.frames) * 2, 0);
    if (feet[0] < 0 || feet[1] < 0 || c.frames < 2) return;
    std::vector<glm::vec3> fp[2];
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    for (int f = 0; f < c.frames; ++f) {
        clip_fk(s, c, f, rot, pos);
        for (int k = 0; k < 2; ++k) fp[k].push_back(pos[size_t(feet[k])]);
    }
    const float dt = 1.0f / c.info.sample_rate;
    for (int k = 0; k < 2; ++k) {
        const float rest_y = s.rest_pos[size_t(feet[k])].y;
        std::vector<float> raw(size_t(c.frames));
        for (int f = 0; f < c.frames; ++f) {
            const int a = std::max(f - 1, 0), b = std::min(f + 1, c.frames - 1);
            const float speed = glm::length(fp[k][size_t(b)] - fp[k][size_t(a)]) / (float(b - a) * dt);
            raw[size_t(f)] = (speed < p.max_speed && fp[k][size_t(f)].y < rest_y + p.max_height) ? 1.0f : 0.0f;
        }
        const std::vector<float> sm = gauss(raw, p.smooth_sigma);
        for (int f = 0; f < c.frames; ++f) c.contact[size_t(f) * 2 + size_t(k)] = sm[size_t(f)] > 0.5f ? 1 : 0;
    }
}

namespace {
// Per foot: ankle positions over the clip, the clip's ground for it (3rd percentile of its height),
// horizontal speeds (central differences), and the root's horizontal speed.
struct FootTrack {
    std::vector<glm::vec3> p[2];
    std::vector<float>     speed[2], root_speed;
    float                  ground[2] = { 0.0f, 0.0f };
};
FootTrack track_feet(const SkeletonDef& s, const RawClip& c, const int feet[2]) {
    FootTrack t;
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos, root;
    for (int f = 0; f < c.frames; ++f) {
        clip_fk(s, c, f, rot, pos);
        for (int k = 0; k < 2; ++k) t.p[k].push_back(pos[size_t(feet[k])]);
        root.push_back(pos[0]);
    }
    const float rate = c.info.sample_rate;
    auto hspeed = [&](const std::vector<glm::vec3>& v, int f) {
        const int a = std::max(f - 1, 0), b = std::min(f + 1, c.frames - 1);
        return glm::length(glm::vec2(v[size_t(b)].x - v[size_t(a)].x, v[size_t(b)].z - v[size_t(a)].z)) * rate / float(std::max(b - a, 1));
    };
    for (int k = 0; k < 2; ++k) {
        std::vector<float> ys;
        for (const glm::vec3& q : t.p[k]) ys.push_back(q.y);
        const size_t n = size_t(double(ys.size() - 1) * 0.03);
        std::nth_element(ys.begin(), ys.begin() + std::ptrdiff_t(n), ys.end());
        t.ground[k] = ys[n];
        for (int f = 0; f < c.frames; ++f) t.speed[k].push_back(hspeed(t.p[k], f));
    }
    for (int f = 0; f < c.frames; ++f) t.root_speed.push_back(hspeed(root, f));
    return t;
}
}  // namespace

void relabel_contacts_strict(const SkeletonDef& s, RawClip& c, const StrictContactParams& p) {
    const int feet[2] = { s.find("LeftFoot"), s.find("RightFoot") };
    c.contact.assign(size_t(c.frames) * 2, 0);
    if (feet[0] < 0 || feet[1] < 0 || c.frames < 2) return;
    const FootTrack t = track_feet(s, c, feet);
    // (the ball of the foot too: through a run's stance the heel lifts and the ankle rolls forward
    //  while the toes stand - the ankle alone found 0 - 10 % contact in the CMU runs)
    const int toes[2] = { s.find("LeftToeBase"), s.find("RightToeBase") };
    const bool has_toes = toes[0] >= 0 && toes[1] >= 0;
    const FootTrack tt = has_toes ? track_feet(s, c, toes) : t;
    for (int k = 0; k < 2; ++k) {
        bool on = false;
        int run = 0, out = 0;
        std::vector<uint8_t> lab(size_t(c.frames), 0);
        for (int f = 0; f < c.frames; ++f) {
            // (the ground under this step: the lowest the point gets within half a second either side - a
            //  capture's floor is not level over its volume: one ground for the clip found 1 low frame in
            //  some CMU runs)
            auto local_ground = [&](const std::vector<glm::vec3>& v) {
                const int r = std::max(2, int(0.5f * c.info.sample_rate));
                float g = 1e9f;
                for (int q = std::max(0, f - r); q <= std::min(c.frames - 1, f + r); ++q) g = std::min(g, v[size_t(q)].y);
                return g;
            };
            const float ha = t.p[k][size_t(f)].y - local_ground(t.p[k]), va = t.speed[k][size_t(f)];
            const float ht = tt.p[k][size_t(f)].y - local_ground(tt.p[k]), vt = tt.speed[k][size_t(f)];
            const bool down = (ha < p.max_height && va < p.max_speed) || (ht < p.max_height && vt < p.max_speed);
            const bool up = (ha > p.exit_height || va > p.exit_speed) && (ht > p.exit_height || vt > p.exit_speed);
            if (!on) {
                run = down ? run + 1 : 0;
                if (run >= p.enter_frames) {
                    on = true;
                    for (int b = f - run + 1; b <= f; ++b) lab[size_t(b)] = 1;     // (planted from where the run began)
                }
            } else {
                out = up ? out + 1 : 0;
                if (out >= 2) { on = false; run = 0; out = 0; lab[size_t(f - 1)] = 0; }
                else lab[size_t(f)] = 1;
            }
        }
        for (int f = 0; f < c.frames; ++f) c.contact[size_t(f) * 2 + size_t(k)] = lab[size_t(f)];
        if (std::getenv("VIBE_COOK_CONTACT_TRACE")) {         // (diagnosis: what the rule saw in this foot)
            float vlow = 1e9f, vtl = 1e9f; int low = 0;
            for (int f = 0; f < c.frames; ++f) {
                if (t.p[k][size_t(f)].y - t.ground[k] < p.max_height) { ++low; vlow = std::min(vlow, t.speed[k][size_t(f)]); }
                if (tt.p[k][size_t(f)].y - tt.ground[k] < p.max_height) vtl = std::min(vtl, tt.speed[k][size_t(f)]);
            }
            std::printf("  contact trace: %d frames, foot %d: %d low ankle frames, slowest low ankle %.2f m/s, slowest low toe %.2f m/s\n", c.frames, k, low, double(vlow), double(vtl));
        }
    }
}

namespace {
// The two-bone fit of one leg of frame f to a target for its ankle: the knee's bend plane and the foot's
// orientation kept, bone lengths unchanged (rot / pos: that frame's clip_fk, before the change).
void solve_leg(const SkeletonDef& s, RawClip& c, int f, int A, int B, int C, const glm::vec3& target,
               const std::vector<glm::quat>& rot, const std::vector<glm::vec3>& pos) {
    const glm::vec3 pa = pos[size_t(A)], pb0 = pos[size_t(B)], pc0 = pos[size_t(C)];
    const float l1 = glm::length(pb0 - pa), l2 = glm::length(pc0 - pb0);
    glm::vec3 d = target - pa;
    float dist = glm::length(d);
    if (l1 < 1e-5f || l2 < 1e-5f || dist < 1e-4f) return;
    const glm::vec3 dir = d / dist;
    dist = std::clamp(dist, std::abs(l1 - l2) + 0.01f, (l1 + l2) * 0.999f);
    const float ca = std::clamp((l1 * l1 + dist * dist - l2 * l2) / (2.0f * l1 * dist), -1.0f, 1.0f);
    glm::vec3 pole = pb0 - pa;
    pole -= dir * glm::dot(pole, dir);
    if (glm::dot(pole, pole) < 1e-8f) return;
    pole = glm::normalize(pole);
    const glm::vec3 pb = pa + dir * (l1 * ca) + pole * (l1 * std::sqrt(std::max(0.0f, 1.0f - ca * ca)));
    const glm::vec3 pc = pa + dir * dist;
    const int par = s.parents[size_t(A)];
    const glm::quat P = par >= 0 ? rot[size_t(par)] : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    const glm::quat Ra = rot[size_t(A)], Rb = rot[size_t(B)], Rc = rot[size_t(C)];
    const glm::quat Ra2 = glm::normalize(quat_from_to(glm::normalize(pb0 - pa), glm::normalize(pb - pa)) * Ra);
    const glm::quat turned = Ra2 * glm::inverse(Ra);
    const glm::quat Rb2 = glm::normalize(quat_from_to(glm::normalize(turned * (pc0 - pb0)), glm::normalize(pc - pb)) * turned * Rb);
    c.at(f, A).r = glm::normalize(glm::inverse(P) * Ra2);
    c.at(f, B).r = glm::normalize(glm::inverse(Ra2) * Rb2);
    c.at(f, C).r = glm::normalize(glm::inverse(Rb2) * Rc);     // (the foot keeps its orientation)
}
}  // namespace

int clean_foot_skate(const SkeletonDef& s, RawClip& c, const SkateCleanupParams& p) {
    const int feet[2] = { s.find("LeftFoot"), s.find("RightFoot") };
    const int legs[2][2] = { { s.find("LeftUpLeg"), s.find("LeftLeg") }, { s.find("RightUpLeg"), s.find("RightLeg") } };
    if (feet[0] < 0 || feet[1] < 0 || legs[0][0] < 0 || legs[0][1] < 0 || legs[1][0] < 0 || legs[1][1] < 0 || c.frames < 4) return 0;
    const FootTrack t = track_feet(s, c, feet);
    // where each foot should be, and how much (0 = as captured)
    std::vector<glm::vec3> want[2];
    std::vector<float> w[2];
    int pinned = 0;
    for (int k = 0; k < 2; ++k) {
        want[k] = t.p[k];
        w[k].assign(size_t(c.frames), 0.0f);
        std::vector<uint8_t> st(size_t(c.frames), 0);
        for (int f = 0; f < c.frames; ++f) {
            const float lim = std::max(p.min_speed, p.body_share * t.root_speed[size_t(f)]);
            st[size_t(f)] = (t.p[k][size_t(f)].y - t.ground[k] < p.max_height && t.speed[k][size_t(f)] < lim) ? 1 : 0;
        }
        for (int f = 1; f + 1 < c.frames; ++f) if (!st[size_t(f)] && st[size_t(f - 1)] && st[size_t(f + 1)]) st[size_t(f)] = 1;   // (one-frame gaps)
        for (int a = 0; a < c.frames;) {
            if (!st[size_t(a)]) { ++a; continue; }
            int b = a;
            while (b + 1 < c.frames && st[size_t(b + 1)]) ++b;
            if (b - a + 1 >= p.min_frames) {
                int slow = a;
                for (int f = a; f <= b; ++f) if (t.speed[k][size_t(f)] < t.speed[k][size_t(slow)]) slow = f;
                glm::vec3 pin = t.p[k][size_t(slow)];
                for (int f = a - p.blend_frames; f <= b + p.blend_frames; ++f) {
                    if (f < 0 || f >= c.frames) continue;
                    const float k_in = f < a ? float(f - (a - p.blend_frames - 1)) / float(p.blend_frames + 1)
                                     : f > b ? float((b + p.blend_frames + 1) - f) / float(p.blend_frames + 1) : 1.0f;
                    if (k_in <= w[k][size_t(f)]) continue;
                    w[k][size_t(f)] = k_in;
                    glm::vec3 q = t.p[k][size_t(f)];
                    q.x = pin.x; q.z = pin.z;
                    q.y = std::max(q.y, t.ground[k]);
                    want[k][size_t(f)] = q;
                }
                ++pinned;
            }
            a = b + 1;
        }
    }
    // the legs solved to the pinned feet, frame by frame
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    for (int f = 0; f < c.frames; ++f) {
        for (int k = 0; k < 2; ++k) {
            const float wk = w[k][size_t(f)];
            if (wk <= 0.0f) continue;
            clip_fk(s, c, f, rot, pos);
            solve_leg(s, c, f, legs[k][0], legs[k][1], feet[k], glm::mix(pos[size_t(feet[k])], want[k][size_t(f)], wk), rot, pos);
        }
    }
    return pinned;
}

int stretch_stride(const SkeletonDef& s, RawClip& c, float scale, const StrideStretchParams& p) {
    const int feet[2] = { s.find("LeftFoot"), s.find("RightFoot") };
    const int legs[2][2] = { { s.find("LeftUpLeg"), s.find("LeftLeg") }, { s.find("RightUpLeg"), s.find("RightLeg") } };
    if (feet[0] < 0 || feet[1] < 0 || legs[0][0] < 0 || legs[0][1] < 0 || legs[1][0] < 0 || legs[1][1] < 0 || c.frames < 2) return 0;
    const int n = c.frames;
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    // what is scaled: the root's travel and both ankles' paths over the ground, about where the clip starts
    std::vector<glm::vec3> foot[2];
    std::vector<float> leg_len[2];
    std::vector<float> was_reach[2];
    clip_fk(s, c, 0, rot, pos);
    const glm::vec3 o = pos[0];
    // Each foot's path moves by (scale - 1) x the root's travel up to the middle of the stance it is in - so a
    // planted foot stays planted, the step between two plants is `scale` times as long, and at the middle of a
    // stance the foot is where it was against the hips (the stance is not widened: scaled as a whole about the
    // start, the sidestep's feet went 1.5 times as far apart and the hips had to come down 15 cm). Between two
    // stances (the swing) the shift is eased from one to the next.
    const FootTrack tr = track_feet(s, c, feet);
    std::vector<glm::vec3> root(static_cast<size_t>(n));
    for (int f = 0; f < n; ++f) { clip_fk(s, c, f, rot, pos); root[size_t(f)] = pos[0]; }
    for (int k = 0; k < 2; ++k) {
        std::vector<char> st(static_cast<size_t>(n), 0);
        for (int f = 0; f < n; ++f)
            st[size_t(f)] = tr.p[k][size_t(f)].y - tr.ground[k] < 0.07f && tr.speed[k][size_t(f)] < std::max(0.6f, 0.35f * tr.root_speed[size_t(f)]) ? 1 : 0;
        std::vector<glm::vec2> shift(static_cast<size_t>(n), glm::vec2(0.0f));
        std::vector<char> have(static_cast<size_t>(n), 0);
        std::vector<std::pair<int, int>> stances;
        for (int a = 0; a < n;) {
            if (!st[size_t(a)]) { ++a; continue; }
            int b = a;
            while (b + 1 < n && st[size_t(b + 1)]) ++b;
            stances.emplace_back(a, b);
            const glm::vec3 m = root[size_t((a + b) / 2)];
            for (int g = a; g <= b; ++g) { shift[size_t(g)] = glm::vec2(m.x - o.x, m.z - o.z) * (scale - 1.0f); have[size_t(g)] = 1; }
            a = b + 1;
        }
        if (stances.empty()) {      // (no stance found: the whole path scaled)
            for (int f = 0; f < n; ++f) shift[size_t(f)] = glm::vec2(tr.p[k][size_t(f)].x - o.x, tr.p[k][size_t(f)].z - o.z) * (scale - 1.0f);
        } else {
            for (int f = 0; f < stances.front().first; ++f) shift[size_t(f)] = shift[size_t(stances.front().first)];
            for (int f = stances.back().second + 1; f < n; ++f) shift[size_t(f)] = shift[size_t(stances.back().second)];
            for (size_t i = 0; i + 1 < stances.size(); ++i) {
                const int a = stances[i].second, b = stances[i + 1].first;
                for (int g = a + 1; g < b; ++g) {
                    const float u = float(g - a) / float(b - a), e = u * u * (3.0f - 2.0f * u);
                    shift[size_t(g)] = glm::mix(shift[size_t(a)], shift[size_t(b)], e);
                }
            }
        }
        for (int f = 0; f < n; ++f) {
            glm::vec3 q = tr.p[k][size_t(f)];
            q.x += shift[size_t(f)].x;
            q.z += shift[size_t(f)].y;
            foot[k].push_back(q);
        }
    }
    for (int f = 0; f < n; ++f) {
        clip_fk(s, c, f, rot, pos);
        for (int k = 0; k < 2; ++k) {
            const float L = glm::length(pos[size_t(legs[k][1])] - pos[size_t(legs[k][0])]) + glm::length(pos[size_t(feet[k])] - pos[size_t(legs[k][1])]);
            leg_len[k].push_back(L);
            was_reach[k].push_back(glm::length(pos[size_t(feet[k])] - pos[size_t(legs[k][0])]) / std::max(L, 1e-4f));   // (as the take has it)
        }
    }
    for (int f = 0; f < n; ++f) {
        Transform& r = c.at(f, 0);
        r.t.x = o.x + (r.t.x - o.x) * scale;
        r.t.z = o.z + (r.t.z - o.z) * scale;
    }
    // the hips lowered where a foot would be out of reach (a longer step is taken lower), eased over time
    std::vector<float> drop(size_t(n), 0.0f);
    int lowered = 0;
    for (int f = 0; f < n; ++f) {
        clip_fk(s, c, f, rot, pos);
        for (int k = 0; k < 2; ++k) {
            const glm::vec3 h = pos[size_t(legs[k][0])], q = foot[k][size_t(f)];
            const float reach = std::max(p.max_reach, was_reach[k][size_t(f)]) * leg_len[k][size_t(f)];   // (never lower than the take had to be)
            const float dh = glm::length(glm::vec2(q.x - h.x, q.z - h.z));
            const float most_dy = std::sqrt(std::max(0.0f, reach * reach - dh * dh));
            drop[size_t(f)] = std::max(drop[size_t(f)], (h.y - q.y) - most_dy);
        }
    }
    {
        // (ONE height for the whole take - the drop_share-th of what the frames need: lowered frame by frame, as
        //  each step needed, the hips bobbed 9.4 cm in the sidestep against the take's 5.8)
        std::vector<float> sorted = drop;
        std::sort(sorted.begin(), sorted.end());
        const float one = sorted[size_t(std::clamp(int(p.drop_share * float(n - 1)), 0, n - 1))];
        std::fill(drop.begin(), drop.end(), one);
    }
    const int hips = s.find("Hips");      // (the hips, not the root: the root stays on the ground plane)
    for (int f = 0; f < n; ++f) {
        const float d = std::clamp(drop[size_t(f)], 0.0f, p.max_drop);
        if (d > 1e-4f && hips > 0) { c.at(f, hips).t.y -= d; lowered = std::max(lowered, int(std::lround(d * 1000.0f))); }
    }
    // both legs solved to the scaled ankle paths
    for (int f = 0; f < n; ++f)
        for (int k = 0; k < 2; ++k) {
            clip_fk(s, c, f, rot, pos);
            solve_leg(s, c, f, legs[k][0], legs[k][1], feet[k], foot[k][size_t(f)], rot, pos);
        }
    return lowered;
}

std::vector<std::pair<int, int>> gallop_free_spans(const SkeletonDef& s, const RawClip& c, const GallopParams& p) {
    const int n = c.frames;
    std::vector<std::pair<int, int>> keep;
    if (n <= 0) return keep;
    if (c.contact.size() != size_t(n) * 2 || n < 3) { keep.emplace_back(0, n); return keep; }
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    std::vector<glm::vec3> rp(static_cast<size_t>(n));
    std::vector<glm::quat> rr(static_cast<size_t>(n));
    for (int f = 0; f < n; ++f) { clip_fk(s, c, f, rot, pos); rp[size_t(f)] = pos[0]; rr[size_t(f)] = rot[0]; }
    // frames inside a sideways flight
    std::vector<char> cut(static_cast<size_t>(n), 0);
    const int margin = int(std::lround(p.margin * c.info.sample_rate));
    int f = 0;
    while (f < n) {
        if (c.contact[size_t(f) * 2] || c.contact[size_t(f) * 2 + 1]) { ++f; continue; }
        int e = f;
        while (e < n && !c.contact[size_t(e) * 2] && !c.contact[size_t(e) * 2 + 1]) ++e;
        if (e - f >= p.min_flight) {
            const int a = std::max(f - 1, 0), b = std::min(e, n - 1);
            const glm::vec3 v = (rp[size_t(b)] - rp[size_t(a)]) * (c.info.sample_rate / float(std::max(b - a, 1)));
            const glm::quat q = rr[size_t((a + b) / 2)];
            const float side = std::abs(glm::dot(v, q * glm::vec3(1.0f, 0.0f, 0.0f)));
            const float fwd = std::abs(glm::dot(v, q * glm::vec3(0.0f, 0.0f, -1.0f)));
            if (side > p.min_side_speed && side > fwd)
                for (int k = std::max(f - margin, 0); k < std::min(e + margin, n); ++k) cut[size_t(k)] = 1;
        }
        f = e;
    }
    const int min_keep = std::max(2, int(std::lround(p.min_keep * c.info.sample_rate)));
    for (int a = 0; a < n;) {
        if (cut[size_t(a)]) { ++a; continue; }
        int b = a;
        while (b < n && !cut[size_t(b)]) ++b;
        if (b - a >= min_keep || (a == 0 && b == n)) keep.emplace_back(a, b);
        a = b;
    }
    return keep;
}

int remove_spikes(RawClip& c, float min_deg) {
    const int F = c.frames, J = c.joints;
    auto ang = [](glm::quat a, glm::quat b) { const glm::quat d = glm::inverse(a) * b; return 2.0f * std::acos(std::min(1.0f, std::fabs(d.w))) * 57.2957795f; };
    int fixed = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (int j = 1; j < J; ++j)
            for (int len = 1; len <= 2; ++len)
                for (int f = 1; f + len < F; ++f) {
                    // frames f .. f + len - 1 off the line from f - 1 to f + len: big steps in and out, the two ends close
                    const glm::quat a = c.at(f - 1, j).r, b = c.at(f + len, j).r;
                    const float in = ang(a, c.at(f, j).r), out = ang(c.at(f + len - 1, j).r, b), across = ang(a, b);
                    if (std::min(in, out) < min_deg || across > 0.5f * std::min(in, out)) continue;
                    for (int k = 0; k < len; ++k) {
                        glm::quat bb = b;
                        if (glm::dot(a, bb) < 0.0f) bb = -bb;
                        c.at(f + k, j).r = glm::normalize(glm::slerp(a, bb, float(k + 1) / float(len + 1)));
                        c.at(f + k, j).t = glm::mix(c.at(f - 1, j).t, c.at(f + len, j).t, float(k + 1) / float(len + 1));
                    }
                    ++fixed;
                }
    return fixed;
}

int spread_pops(const SkeletonDef& s, RawClip& c, float min_deg, float ratio, int half) {
    const int F = c.frames;
    if (F < 2 * half + 4) return 0;
    const Rig rig = make_rig(s);
    // (not the hips and the legs above the ankle: easing their turn moves the feet - a planted foot would slide)
    std::vector<int> js;
    for (int r = 0; r < int(Role::Count); ++r) {
        const Role ro = Role(r);
        if (ro == Role::Root || ro == Role::Hips || ro == Role::LeftUpLeg || ro == Role::RightUpLeg || ro == Role::LeftLeg || ro == Role::RightLeg) continue;
        if (rig.role[r] >= 0) js.push_back(rig.role[r]);
    }
    int fixed = 0;
    auto lg = [](glm::quat a, glm::quat b) { return quat_to_scaled_axis(glm::inverse(a) * b); };     // (the step a -> b, in a's frame)
    auto ease = [](float u) { u = std::clamp(u, 0.0f, 1.0f); return u * u * (3.0f - 2.0f * u); };
    std::vector<float> step(size_t(F - 1));
    for (int pass = 0; pass < 2; ++pass)
        for (int j : js) {
            for (int f = 0; f + 1 < F; ++f) step[size_t(f)] = glm::length(lg(c.at(f, j).r, c.at(f + 1, j).r)) * 57.2957795f;
            for (int f = half; f + 1 + half < F; ++f) {
                if (step[size_t(f)] < min_deg) continue;
                float nb[6];
                int n = 0;
                for (int g = f - 3; g <= f + 3; ++g)
                    if (g != f && g >= 0 && g + 1 < F) nb[n++] = step[size_t(g)];
                std::sort(nb, nb + n);
                if (step[size_t(f)] < ratio * std::max(nb[n / 2], 0.5f)) continue;
                // (a step beside it nearly as big: a flick out and back, or a burst of real motion - not an isolated jump)
                if (std::max(step[size_t(f - 1)], step[size_t(f + 1)]) > 0.5f * step[size_t(f)]) continue;
                // (the parent - or a child - stepping back by as much in the same frame: the two cancel, nothing pops on the
                //  body (a spine split differently between its joints for a frame) - easing one of them alone would make a zigzag)
                bool cancels = false;
                const int pj = s.parents[size_t(j)];
                auto comb_step = [&](int a, int b) {        // a parent's and its child's turns together, frame f -> f + 1
                    return glm::length(lg(c.at(f, a).r * c.at(f, b).r, c.at(f + 1, a).r * c.at(f + 1, b).r)) * 57.2957795f;
                };
                if (pj > 0 && comb_step(pj, j) < 0.5f * step[size_t(f)]) cancels = true;
                for (int k = 0; k < c.joints && !cancels; ++k)
                    if (s.parents[size_t(k)] == j && comb_step(j, k) < 0.5f * step[size_t(f)]) cancels = true;
                if (cancels) continue;
                // the step's excess over the steps beside it, eased in over [f - half + 1, f + half] instead of taken at once
                const glm::vec3 E = lg(c.at(f, j).r, c.at(f + 1, j).r) - 0.5f * (lg(c.at(f - 1, j).r, c.at(f, j).r) + lg(c.at(f + 1, j).r, c.at(f + 2, j).r));
                for (int g = f - half + 1; g <= f + half; ++g) {
                    const float r = ease((float(g - f + half) - 0.5f) / float(2 * half));
                    const glm::vec3 corr = E * (g <= f ? r : r - 1.0f);
                    c.at(g, j).r = glm::normalize(c.at(g, j).r * quat_from_scaled_axis(corr));
                }
                for (int g = std::max(0, f - half); g <= std::min(F - 2, f + half); ++g)
                    step[size_t(g)] = glm::length(lg(c.at(g, j).r, c.at(g + 1, j).r)) * 57.2957795f;
                ++fixed;
            }
        }
    // the toes besides: a light low-pass (binomial, 5 frames). At 30 frames a second the capture's toes flick 10 - 30 degrees
    // in a frame at every push-off and back - the most of the audit's pops; nothing stands on a toe's turn (the feet are
    // planted by the ankle), so nothing slides. (Not frames 0, 1 and the last two: a loop's ends stay one pose.)
    for (Role ro : { Role::LeftToe, Role::RightToe }) {
        const int j = rig[ro];
        if (j < 0) continue;
        std::vector<glm::quat> q(static_cast<size_t>(F));
        for (int f = 0; f < F; ++f) q[size_t(f)] = c.at(f, j).r;
        const float w[5] = { 1.0f, 4.0f, 6.0f, 4.0f, 1.0f };
        for (int f = 2; f + 2 < F; ++f) {
            glm::vec4 acc(0.0f);
            for (int k = -2; k <= 2; ++k) {
                glm::quat x = q[size_t(f + k)];
                if (glm::dot(x, q[size_t(f)]) < 0.0f) x = -x;
                acc += w[k + 2] * glm::vec4(x.x, x.y, x.z, x.w);
            }
            c.at(f, j).r = glm::normalize(glm::quat(acc.w, acc.x, acc.y, acc.z));
        }
    }
    return fixed;
}

limits::Stats limit_joints(const SkeletonDef& s, RawClip& c, const limits::Table& t) {
    limits::Stats st;
    const limits::Joints jt = limits::joints_of(make_rig(s));
    limits::Scratch scratch;
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    for (int f = 0; f < c.frames; ++f) {
        clip_fk(s, c, f, rot, pos);
        if (!limits::clamp_pose(rot, pos, s.parents, jt, t, scratch, &st)) continue;
        for (int j = 0; j < c.joints; ++j) {
            const int p = s.parents[size_t(j)];
            c.at(f, j).r = glm::normalize(p < 0 ? rot[size_t(j)] : glm::inverse(rot[size_t(p)]) * rot[size_t(j)]);
        }
    }
    return st;
}

float lift_to_floor(const SkeletonDef& s, RawClip& c, float share) {
    const int ft[4] = { s.find("LeftFoot"), s.find("RightFoot"), s.find("LeftToeBase"), s.find("RightToeBase") };
    if (ft[0] < 0 || ft[1] < 0 || c.frames < 2) return 0.0f;
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    std::vector<float> low(size_t(c.frames));
    for (int f = 0; f < c.frames; ++f) {
        clip_fk(s, c, f, rot, pos);
        float lo = 1e9f;
        for (int k = 0; k < 4; ++k)
            if (ft[k] >= 0) lo = std::min(lo, pos[size_t(ft[k])].y - s.rest_pos[size_t(ft[k])].y);
        low[size_t(f)] = lo;
    }
    std::sort(low.begin(), low.end());
    const float under = -low[std::min(low.size() - 1, size_t(share * float(low.size())))];
    if (under <= 0.01f) return 0.0f;
    const int hips = s.find("Hips");      // (the body, not the root: a caller may put the root on the ground itself)
    if (hips < 0) return 0.0f;
    for (int f = 0; f < c.frames; ++f) c.at(f, hips).t.y += under;
    return under;
}

float fix_climb(const SkeletonDef& s, RawClip& c, bool down, float max_height) {
    const int hips = s.find("Hips");
    const int feet[2] = { s.find("LeftFoot"), s.find("RightFoot") };
    const int legs[2][2] = { { s.find("LeftUpLeg"), s.find("LeftLeg") }, { s.find("RightUpLeg"), s.find("RightLeg") } };
    if (hips < 0 || feet[0] < 0 || feet[1] < 0 || legs[0][0] < 0 || legs[0][1] < 0 || legs[1][0] < 0 || legs[1][1] < 0 || c.frames < 8) return 0.0f;
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    // the ground: where the lower ankle is at the end the take stands on it (its lowest in a fifth of a second)
    const int n = c.frames, span = std::min(6, n);
    float low = 1e9f;
    for (int i = 0; i < span; ++i) {
        clip_fk(s, c, down ? n - 1 - i : i, rot, pos);
        low = std::min({ low, pos[size_t(feet[0])].y - s.rest_pos[size_t(feet[0])].y, pos[size_t(feet[1])].y - s.rest_pos[size_t(feet[1])].y });
    }
    for (int f = 0; f < n; ++f) c.at(f, hips).t.y -= low;
    if (!down) return -low;
    // getting down: the hips' height made again - from at most max_height over where they end, down to it, by the
    // curve the animator's own warp has (smooth01 of the clip's share): warped to a seat, the hips go from the seat's
    // height to standing on one smooth path
    const float end = c.at(n - 1, hips).t.y, top = end + std::clamp(c.at(0, hips).t.y - end, 0.0f, max_height);
    for (int f = 0; f < n; ++f) {
        const float u = float(f) / float(n - 1), k = u * u * (3.0f - 2.0f * u);
        // (a foot that stood on the ground in the take stays there; one in the air goes with the hips; none under the ground)
        clip_fk(s, c, f, rot, pos);
        const float was = c.at(f, hips).t.y, now = top + (end - top) * k;
        glm::vec3 want[2];
        for (int g = 0; g < 2; ++g) {
            want[g] = pos[size_t(feet[g])];
            const float floor = s.rest_pos[size_t(feet[g])].y, up = want[g].y - floor;
            const float carried = std::clamp((up - 0.06f) / 0.19f, 0.0f, 1.0f);
            want[g].y = std::max(want[g].y + (now - was) * carried * carried * (3.0f - 2.0f * carried), floor);
        }
        c.at(f, hips).t.y = now;
        for (int g = 0; g < 2; ++g) {
            clip_fk(s, c, f, rot, pos);
            if (glm::distance(pos[size_t(feet[g])], want[g]) > 1e-4f) solve_leg(s, c, f, legs[g][0], legs[g][1], feet[g], want[g], rot, pos);
        }
    }
    return -low;
}

namespace {
// The closest points of segments [p0, p1] and [q0, q1]: their parameters (0..1) and the distance.
float seg_seg(glm::vec3 p0, glm::vec3 p1, glm::vec3 q0, glm::vec3 q1, float& s, float& t) {
    const glm::vec3 d1 = p1 - p0, d2 = q1 - q0, r = p0 - q0;
    const float a = glm::dot(d1, d1), e = glm::dot(d2, d2), f = glm::dot(d2, r);
    const float c = glm::dot(d1, r), b = glm::dot(d1, d2), den = a * e - b * b;
    s = den > 1e-9f ? std::clamp((b * f - c * e) / den, 0.0f, 1.0f) : 0.0f;
    t = e > 1e-9f ? (b * s + f) / e : 0.0f;
    if (t < 0.0f) { t = 0.0f; s = a > 1e-9f ? std::clamp(-c / a, 0.0f, 1.0f) : 0.0f; }
    else if (t > 1.0f) { t = 1.0f; s = a > 1e-9f ? std::clamp((b - c) / a, 0.0f, 1.0f) : 0.0f; }
    return glm::length((p0 + d1 * s) - (q0 + d2 * t));
}
}  // namespace

float separate_arms(const SkeletonDef& s, RawClip& c, float gap) {
    const char* side[2] = { "Left", "Right" };
    int A[2], B[2], C[2];
    for (int k = 0; k < 2; ++k) {
        const std::string S = side[k];
        A[k] = s.find((S + "Arm").c_str()); B[k] = s.find((S + "ForeArm").c_str()); C[k] = s.find((S + "Hand").c_str());
        if (A[k] < 0 || B[k] < 0 || C[k] < 0) return 0.0f;
    }
    const int hips = s.find("Hips"), neck = s.find("Neck"), ul = s.find("LeftUpLeg"), ur = s.find("RightUpLeg"), ft = s.find("LeftFoot"), toe = s.find("LeftToeBase");
    if (hips < 0 || neck < 0 || ul < 0 || ur < 0) return 0.0f;
    // the body's forward from its hips and its back (the sign from the rest pose's toes: the skeleton's own convention)
    auto fwd_of = [&](const std::vector<glm::vec3>& p) { return glm::cross(p[size_t(ul)] - p[size_t(ur)], p[size_t(neck)] - p[size_t(hips)]); };
    float sign = 1.0f;
    if (ft >= 0 && toe >= 0) sign = glm::dot(fwd_of(s.rest_pos), s.rest_pos[size_t(toe)] - s.rest_pos[size_t(ft)]) < 0.0f ? -1.0f : 1.0f;
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    // one frame's closest approach of the two forearms' cores - elbow to `kCore` of the way to the wrist: hands that meet
    // (a tool held in both, a phone, clapped hands) bring the wrists together, not the forearms' middles - the overlap
    // (gap - distance), the way apart (across both cores - for an X, forward / back - turned to the body's forward), how
    // far the left arm is in front along it, and the lever of each arm's point (half way down the forearm: half the wrist's move)
    constexpr float kCore = 0.75f;
    struct Near { float deficit = 0.0f, ahead = 0.0f, lever[2]{ 1.0f, 1.0f }; glm::vec3 n{0.0f}; };
    auto measure = [&](int f) {
        Near r;
        clip_fk(s, c, f, rot, pos);
        glm::vec3 e[2], w[2];
        for (int k = 0; k < 2; ++k) { e[k] = pos[size_t(B[k])]; w[k] = glm::mix(e[k], pos[size_t(C[k])], kCore); }
        float bs = 0.0f, bt = 0.0f;
        r.deficit = gap - seg_seg(e[0], w[0], e[1], w[1], bs, bt);
        if (r.deficit <= 0.0f) return r;
        glm::vec3 fwd = fwd_of(pos) * sign;
        fwd = glm::length(fwd) > 1e-6f ? glm::normalize(fwd) : glm::vec3(0, 0, 1);
        glm::vec3 n = glm::cross(w[0] - e[0], w[1] - e[1]);
        n = glm::length(n) > 1e-6f ? glm::normalize(n) : fwd;
        if (glm::dot(n, fwd) < 0.0f) n = -n;
        r.n = n;
        r.ahead = glm::dot(glm::mix(e[0], w[0], bs) - glm::mix(e[1], w[1], bt), n);
        r.lever[0] = std::max(bs * kCore, 0.5f);
        r.lever[1] = std::max(bt * kCore, 0.5f);
        return r;
    };
    // which arm is in front: ONE for the whole take (by the overlap-weighted vote), so it never changes sides mid-take
    float deepest = 0.0f, vote = 0.0f;
    for (int f = 0; f < c.frames; ++f) {
        const Near r = measure(f);
        if (r.deficit <= 0.0f) continue;
        deepest = std::max(deepest, r.deficit);
        vote += r.ahead * r.deficit;
    }
    if (deepest <= 0.002f) return 0.0f;
    const int front = vote >= 0.0f ? 0 : 1;
    for (int f = 0; f < c.frames; ++f)
        for (int it = 0; it < 4; ++it) {          // (moving the wrist moves the elbow: measured again)
            const Near r = measure(f);
            if (r.deficit <= 0.002f) break;
            // (n points the body's way: the front arm goes further forward)
            const glm::vec3 move = r.n * std::min(r.deficit / r.lever[front], 0.15f);
            solve_leg(s, c, f, A[front], B[front], C[front], pos[size_t(C[front])] + move, rot, pos);     // (two bones: an arm as a leg)
        }
    return deepest;
}

float close_loop_seam(RawClip& c, float window_s, float max_deg) {
    const int F = c.frames, J = c.joints;
    if (F < 4 || J < 2) return 0.0f;
    float before = 0.0f;
    for (int j = 1; j < J; ++j) {
        const glm::quat d = c.at(0, j).r * glm::inverse(c.at(F - 1, j).r);
        before = std::max(before, 2.0f * std::acos(std::min(1.0f, std::fabs(d.w))) * 57.2957795f);
    }
    if (before > max_deg) return -before;      // (not a loop: a joint ends half a turn from where it began)
    // the root's drift (its place on the ground and its turn), spread evenly over the whole clip
    {
        const Transform r0 = c.at(0, 0), rN = c.at(F - 1, 0);
        glm::quat dq = r0.r * glm::inverse(rN.r);
        if (dq.w < 0.0f) dq = -dq;
        const glm::vec3 dp = r0.t - rN.t;
        for (int f = 1; f < F; ++f) {
            const float u = float(f) / float(F - 1);
            Transform& t = c.at(f, 0);
            t.t += dp * u;
            t.r = glm::normalize(glm::slerp(glm::quat(1, 0, 0, 0), dq, u) * t.r);
        }
    }
    // the body: the last `window_s` eased into the first frame (so the last frame IS the first)
    const int W = std::clamp(int(std::lround(window_s * c.info.sample_rate)), 2, std::max(2, (F - 1) / 3));
    for (int j = 1; j < J; ++j) {
        glm::quat d = c.at(0, j).r * glm::inverse(c.at(F - 1, j).r);
        if (d.w < 0.0f) d = -d;
        const glm::vec3 dt = c.at(0, j).t - c.at(F - 1, j).t;
        for (int f = F - 1 - W; f < F; ++f) {
            if (f < 1) continue;
            const float x = float(f - (F - 1 - W)) / float(W), w = x * x * (3.0f - 2.0f * x);
            Transform& t = c.at(f, j);
            t.r = glm::normalize(glm::slerp(glm::quat(1, 0, 0, 0), d, w) * t.r);
            t.t += dt * w;
        }
    }
    return before;
}

RawClip sub_clip(const RawClip& c, int first, int end) {
    RawClip o;
    first = std::clamp(first, 0, c.frames);
    end = std::clamp(end, first, c.frames);
    o.info = c.info;
    o.joints = c.joints;
    o.frames = end - first;
    o.info.duration = o.frames > 1 ? float(o.frames - 1) / c.info.sample_rate : 0.0f;
    o.local.assign(c.local.begin() + ptrdiff_t(size_t(first) * size_t(c.joints)), c.local.begin() + ptrdiff_t(size_t(end) * size_t(c.joints)));
    if (c.contact.size() == size_t(c.frames) * 2) o.contact.assign(c.contact.begin() + ptrdiff_t(first) * 2, c.contact.begin() + ptrdiff_t(end) * 2);
    if (o.frames > 0 && o.joints > 0) {          // (the travel from the piece's first frame, on the ground plane)
        const glm::vec3 r0 = o.local[0].t;
        for (int k = 0; k < o.frames; ++k) { Transform& t = o.at(k, 0); t.t.x -= r0.x; t.t.z -= r0.z; }
    }
    return o;
}

ClipReport validate_clip(const SkeletonDef& s, const RawClip& c, float max_root_speed) {
    ClipReport r;
    auto err = [&](const std::string& m) { r.ok = false; r.errors += m + "; "; };
    auto warn = [&](const std::string& m) { r.warnings += m + "; "; };
    if (c.joints != s.size()) { err("joint count differs from the rig"); return r; }
    if (c.frames < 2) { err("fewer than two frames"); return r; }
    if (c.local.size() != size_t(c.frames) * size_t(c.joints)) { err("pose array has the wrong size"); return r; }
    if (!(c.info.sample_rate >= 10.0f && c.info.sample_rate <= 240.0f)) err("sample rate outside 10..240 Hz");
    if (std::abs(c.info.duration - float(c.frames - 1) / c.info.sample_rate) > 1e-3f) err("duration does not match frames / rate");
    for (const Transform& t : c.local) {
        if (!is_finite(t.t) || !is_finite(t.r)) { err("a transform is not finite"); return r; }
        if (std::abs(glm::dot(t.r, t.r) - 1.0f) > 1e-3f) { err("a rotation is not a unit quaternion"); return r; }
    }
    const int la = s.find("LeftFoot"), ra = s.find("RightFoot");
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos, prev_pos;
    float speed_sum = 0.0f, low = 1e9f;
    for (int f = 0; f < c.frames; ++f) {
        clip_fk(s, c, f, rot, pos);
        for (int j = 1; j < s.size(); ++j) {
            const int p = s.parents[size_t(j)];
            if (p == 0) continue;                              // the hips move freely over the root
            const float len = glm::length(pos[size_t(j)] - pos[size_t(p)]);
            r.max_limb_error = std::max(r.max_limb_error, std::abs(len - glm::length(s.rest_local(j))));
        }
        if (la >= 0 && ra >= 0)
            low = std::min(low, std::min(pos[size_t(la)].y - s.rest_pos[size_t(la)].y, pos[size_t(ra)].y - s.rest_pos[size_t(ra)].y));
        if (f > 0) {
            const float sp = glm::length(glm::vec2(pos[0].x - prev_pos[0].x, pos[0].z - prev_pos[0].z)) * c.info.sample_rate;
            speed_sum += sp;
            r.max_speed = std::max(r.max_speed, sp);
        }
        prev_pos = pos;
    }
    r.mean_speed = speed_sum / float(c.frames - 1);
    r.lowest_ankle = low < 1e8f ? low : 0.0f;
    if (r.max_limb_error > 0.002f) err("bone lengths change (retargeting must keep them)");
    if (r.max_speed > max_root_speed) err("root moves faster than a person can");
    if (std::abs(c.at(0, 0).t.y) > 1e-3f) warn("root is not on the ground plane");
    if (r.lowest_ankle < -0.08f) warn("a foot goes more than 8 cm under the ground");
    if (c.contact.size() == size_t(c.frames) * 2) {
        size_t l = 0, rr = 0;
        for (int f = 0; f < c.frames; ++f) { l += c.contact[size_t(f) * 2]; rr += c.contact[size_t(f) * 2 + 1]; }
        r.contact_left = float(l) / float(c.frames);
        r.contact_right = float(rr) / float(c.frames);
        if ((c.info.tags & kTagJump) == 0 && r.contact_left + r.contact_right < 0.3f) warn("feet are hardly ever on the ground");
    } else {
        warn("no contact labels");
    }
    return r;
}

}  // namespace vibe::anim::offline
