#include "anim/offline/beat_loop.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace vibe::anim::offline {

namespace {
// The pose of a frame in the body's own frame: every joint's place with the root's travel and turn taken out.
void body_frame(const SkeletonDef& s, const RawClip& c, int f, std::vector<glm::vec3>& out) {
    std::vector<glm::quat> rot;
    std::vector<glm::vec3> pos;
    clip_fk(s, c, f, rot, pos);
    const glm::quat inv = glm::inverse(c.at(f, 0).r);
    const glm::vec3 r0 = c.at(f, 0).t;
    out.resize(pos.size());
    for (size_t j = 0; j < pos.size(); ++j) out[j] = inv * (pos[j] - r0);
}
Transform lerp_tr(const Transform& a, const Transform& b, float w) {
    Transform t;
    t.t = glm::mix(a.t, b.t, w);
    glm::quat q = b.r;
    if (glm::dot(a.r, q) < 0.0f) q = -q;
    t.r = glm::normalize(glm::slerp(a.r, q, w));
    return t;
}
Transform sample(const RawClip& c, float f, int j) {
    f = std::clamp(f, 0.0f, float(c.frames - 1));
    const int a = std::min(int(f), c.frames - 1), b = std::min(a + 1, c.frames - 1);
    return lerp_tr(c.at(a, j), c.at(b, j), f - float(a));
}
glm::quat qpow(const glm::quat& q, float w) {        // slerp from identity
    glm::quat d = q;
    if (d.w < 0.0f) d = -d;
    return glm::normalize(glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), d, w));
}
float yaw_of(const glm::quat& q) {
    const glm::vec3 f = q * glm::vec3(0.0f, 0.0f, -1.0f);
    return std::atan2(-f.x, -f.z);       // (quat_yaw's sense: + turns -z toward -x)
}
}  // namespace

float trunk_lean_deg(const SkeletonDef& s, const RawClip& c) {
    const int hips = s.find("Hips"), neck = s.find("Neck");
    if (hips < 0 || neck < 0 || c.frames < 1) return 0.0f;
    std::vector<glm::vec3> BF;
    double sum = 0.0;
    for (int f = 0; f < c.frames; ++f) {
        body_frame(s, c, f, BF);
        const glm::vec3 v = BF[size_t(neck)] - BF[size_t(hips)];
        sum += std::atan2(double(-v.z), double(v.y));
    }
    return float(sum / double(c.frames) * 57.29578);
}

bool make_loop(const SkeletonDef& s, const RawClip& in, const LoopParams& p, RawClip& out, LoopReport& rep, std::string* why) {
    auto fail = [&](const char* m) { if (why) *why = m; return false; };
    rep = LoopReport{};
    const int F = in.frames, J = in.joints;
    const float rate = in.info.sample_rate;
    const int hips = s.find("Hips");
    if (F < int(rate * 2.5f) || J != s.size() || hips < 0) return fail("too short for a loop, or not on this rig");
    // ---- every frame in the body's own frame, and its velocities
    std::vector<std::vector<glm::vec3>> BF(static_cast<size_t>(F));
    for (int f = 0; f < F; ++f) body_frame(s, in, f, BF[size_t(f)]);
    auto vel = [&](int f, int j) {
        const int a = std::max(f - 1, 0), b = std::min(f + 1, F - 1);
        return (BF[size_t(b)][size_t(j)] - BF[size_t(a)][size_t(j)]) * (rate / float(std::max(b - a, 1)));
    };
    const int skip = std::min(int(p.skip_s * rate), F / 4);
    // ---- the beat's signal: the hips' bob and how fast the hands, feet and head move
    std::vector<float> sig;
    if (p.beat) {
        std::vector<int> limbs;
        for (const char* nm : { "LeftHand", "RightHand", "LeftFoot", "RightFoot", "Head" }) if (s.find(nm) >= 0) limbs.push_back(s.find(nm));
        std::vector<float> bob, mov;
        for (int f = skip; f < F; ++f) {
            bob.push_back(BF[size_t(f)][size_t(hips)].y);
            float m = 0.0f;
            for (int j : limbs) m += glm::length(vel(f, j));
            mov.push_back(m);
        }
        // (each signal without its slow drift - a 1.2 s mean taken off - and to unit variance)
        auto prep = [&](std::vector<float>& x) {
            const int r = std::max(2, int(0.6f * rate)), n = int(x.size());
            std::vector<float> y(x.size());
            for (int i = 0; i < n; ++i) {
                double m = 0.0; int k = 0;
                for (int q = std::max(0, i - r); q <= std::min(n - 1, i + r); ++q) { m += x[size_t(q)]; ++k; }
                y[size_t(i)] = x[size_t(i)] - float(m / double(k));
            }
            double v = 0.0;
            for (float a : y) v += double(a) * a;
            v = std::sqrt(v / double(std::max(n, 1)));
            for (float& a : y) a = v > 1e-9 ? float(a / v) : 0.0f;
            x = y;
        };
        prep(bob); prep(mov);
        sig.resize(bob.size());
        for (size_t i = 0; i < sig.size(); ++i) sig[i] = bob[i] + 0.7f * mov[i];
    }
    // ---- the loop: where it comes back to itself best
    auto seam_cost = [&](int a, float L, float* cm) {
        const float b = float(a) + L;
        const int b0 = int(b);
        const float w = b - float(b0);
        double dp = 0.0, dv = 0.0, mx = 0.0;
        for (int j = 0; j < J; ++j) {
            const glm::vec3 pb = glm::mix(BF[size_t(b0)][size_t(j)], BF[size_t(std::min(b0 + 1, F - 1))][size_t(j)], w);
            const glm::vec3 vb = glm::mix(vel(b0, j), vel(std::min(b0 + 1, F - 1), j), w);
            const double d = glm::length(pb - BF[size_t(a)][size_t(j)]);
            dp += d * d; mx = std::max(mx, d);
            const double e = glm::length(vb - vel(a, j)) * 0.12;
            dv += e * e;
        }
        // (and the root's drift and turn over the loop: spread over it, but a loop that walks away is no dance on the spot)
        const Transform ra = in.at(a, 0), rb = sample(in, b, 0);
        const double drift = glm::length(glm::vec2(rb.t.x - ra.t.x, rb.t.z - ra.t.z)) * 0.6;
        float dy = yaw_of(rb.r) - yaw_of(ra.r);
        dy = std::remainder(dy, 6.2831853f);
        const double turn = double(dy) * 0.25;
        if (cm) *cm = float(mx * 100.0);
        return std::sqrt(dp / J + dv / J + drift * drift + turn * turn);
    };
    struct Best { double cost = 1e30; int a = -1; float L = 0.0f; int beats = 0; float cm = 0.0f; };
    auto search = [&](float L, int beats) {
        Best b;
        for (int a = skip; float(a) + L < float(F - 1); ++a) {
            float cm = 0.0f;
            const double c = seam_cost(a, L, &cm);
            if (c < b.cost) { b.cost = c; b.a = a; b.L = L; b.beats = beats; b.cm = cm; }
        }
        return b;
    };
    Best best;
    {
        // THE LOOP FIRST: the stretch that comes back to itself best, 1.6 .. 6.5 s (a dance) or min_s .. max_s,
        // longer preferred a little; then (a dance) how many beats it holds - 4 or 8, the one whose tempo is
        // in min_bpm .. max_bpm and whose beat the signal repeats at best (the prior's tempo breaks a tie).
        // (Finding the beat first and cutting whole beats was tried: the generated dances repeat weakly
        // beat by beat - correlations of 0.1 .. 0.5 - and the loops cut by it had seams of 20 - 45 cm.)
        const float l0 = p.beat ? p.beat_min_s : p.min_s, l1 = p.beat ? p.beat_max_s : p.max_s;
        for (float L = l0 * rate; L <= l1 * rate; L += 1.0f) {
            const Best b = search(L, 0);
            if (b.a >= 0 && b.cost * (1.0 - 0.03 * double(L / rate)) < best.cost * (1.0 - 0.03 * double(best.L / rate))) best = b;
        }
        if (best.a >= 0 && p.beat) {
            auto corr = [&](float lag) {
                const int n = int(sig.size()), L = int(std::lround(lag));
                double xy = 0.0, xx = 0.0, yy = 0.0;
                for (int i = 0; i + L < n; ++i) { xy += double(sig[size_t(i)]) * sig[size_t(i + L)]; xx += double(sig[size_t(i)]) * sig[size_t(i)]; yy += double(sig[size_t(i + L)]) * sig[size_t(i + L)]; }
                return xx > 1e-12 && yy > 1e-12 ? float(xy / std::sqrt(xx * yy)) : 0.0f;
            };
            double bs = -1e9;
            for (int N : { 2, 4, 8, 16 }) {
                const float bpm = 60.0f * float(N) * rate / best.L;
                const float c = corr(best.L / float(N));
                const double o = std::log2(double(bpm) / double(p.prior_bpm)) / 0.6;
                double sc = double(c) + 0.25 * std::exp(-0.5 * o * o) - (bpm < p.min_bpm || bpm > p.max_bpm ? 2.0 : 0.0) - (N == 2 || N == 16 ? 0.15 : 0.0);
                if (sc > bs) { bs = sc; best.beats = N; rep.beat_strength = c; rep.bpm = bpm; }
            }
        }
    }
    if (best.a < 0) return fail("the take is too short for its loop");
    rep.beats = best.beats;
    rep.first_s = float(best.a) / rate;
    rep.length_s = best.L / rate;
    rep.seam_cm = best.cm;
    // ---- resampled: a beat is 60 / ref_bpm s (beat), or the take's own pace
    const int M = p.beat ? best.beats * std::max(1, int(std::lround(rate * 60.0f / p.ref_bpm))) : int(std::lround(best.L));
    RawClip o;
    o.info = in.info;
    o.info.sample_rate = rate;
    o.joints = J;
    o.frames = M + 1;
    o.info.duration = float(M) / rate;
    o.info.loop = true;
    o.local.resize(size_t(o.frames) * size_t(J));
    for (int i = 0; i <= M; ++i)
        for (int j = 0; j < J; ++j) o.at(i, j) = sample(in, float(best.a) + best.L * float(i) / float(M), j);
    // ---- the seam closed: what the end is off the start, spread over the loop
    {
        std::vector<Transform> a(static_cast<size_t>(J)), e(static_cast<size_t>(J));
        for (int j = 0; j < J; ++j) { a[size_t(j)] = o.at(0, j); e[size_t(j)] = o.at(M, j); }
        for (int i = 0; i <= M; ++i) {
            const float w = float(i) / float(M);
            for (int j = 0; j < J; ++j) {
                Transform& t = o.at(i, j);
                const glm::quat corr = a[size_t(j)].r * glm::inverse(e[size_t(j)].r);
                t.r = glm::normalize(qpow(corr, w) * t.r);
                if (j == 0) { t.t.x -= w * (e[0].t.x - a[0].t.x); t.t.z -= w * (e[0].t.z - a[0].t.z); }
                else if (j == hips) t.t += w * (a[size_t(j)].t - e[size_t(j)].t);
            }
        }
        for (int j = 0; j < J; ++j) o.at(M, j) = o.at(0, j);
    }
    // ---- turned round so frame 0 is on a beat with the hips at their lowest
    if (p.beat) {
        const int per = M / best.beats;
        std::complex<double> c(0.0, 0.0);
        for (int i = 0; i < M; ++i) {
            const double h = o.at(i, hips).t.y;
            c += h * std::exp(std::complex<double>(0.0, -6.283185307 * double(i) / double(per)));
        }
        const double ph = std::arg(c);
        // h ~ A cos(2 pi i / per + ph): lowest where the angle is pi
        double imin = double(per) * (3.14159265 - ph) / 6.283185307;
        imin = std::fmod(std::fmod(imin, double(per)) + double(per), double(per));
        const int shift = int(std::lround(imin)) % per;
        rep.bob_cm = float(4.0 * std::abs(c) / double(M) * 100.0);
        if (shift) {
            std::vector<Transform> tmp(size_t(M) * size_t(J));
            for (int i = 0; i < M; ++i)
                for (int j = 0; j < J; ++j) tmp[size_t(i) * size_t(J) + size_t(j)] = o.at((i + shift) % M, j);
            // (the root: continuous across the old seam, because the seam is closed)
            for (int i = 0; i < M; ++i)
                for (int j = 0; j < J; ++j) o.at(i, j) = tmp[size_t(i) * size_t(J) + size_t(j)];
            for (int j = 0; j < J; ++j) o.at(M, j) = o.at(0, j);
        }
    }
    // ---- facing forward (the loop's mean facing; a spin's first frame's), the root from the origin
    {
        glm::vec3 m(0.0f);
        for (int i = 0; i < M; ++i) m += o.at(i, 0).r * glm::vec3(0.0f, 0.0f, -1.0f);
        m /= float(M);
        const float yaw = glm::length(glm::vec2(m.x, m.z)) > 0.4f ? std::atan2(-m.x, -m.z) : yaw_of(o.at(0, 0).r);
        const glm::quat R = glm::angleAxis(-yaw, glm::vec3(0.0f, 1.0f, 0.0f));
        const glm::vec3 r0 = o.at(0, 0).t;
        glm::vec2 mid(0.0f);
        for (int i = 0; i <= M; ++i) {
            Transform& t = o.at(i, 0);
            t.t = R * (t.t - glm::vec3(r0.x, 0.0f, r0.z));
            t.t.y = 0.0f;
            t.r = glm::normalize(R * t.r);
            if (i < M) mid += glm::vec2(t.t.x, t.t.z) / float(M);
        }
        for (int i = 0; i <= M; ++i) rep.wander_cm = std::max(rep.wander_cm, 100.0f * glm::length(glm::vec2(o.at(i, 0).t.x, o.at(i, 0).t.z) - mid));
        for (int i = 1; i <= M; ++i) if (glm::dot(o.at(i, 0).r, o.at(i - 1, 0).r) < 0.0f) o.at(i, 0).r = -o.at(i, 0).r;
    }
    // ---- the floor: the lower foot's 5th-percentile ankle at the ankle's rest height
    const int feet[2] = { s.find("LeftFoot"), s.find("RightFoot") };
    if (feet[0] >= 0 && feet[1] >= 0) {
        std::vector<glm::quat> rot;
        std::vector<glm::vec3> pos;
        std::vector<float> ys[2];
        for (int i = 0; i < M; ++i) {
            clip_fk(s, o, i, rot, pos);
            for (int k = 0; k < 2; ++k) ys[k].push_back(pos[size_t(feet[k])].y - s.rest_pos[size_t(feet[k])].y);
        }
        float g = 1e9f;
        for (int k = 0; k < 2; ++k) {
            const size_t n = size_t(double(ys[k].size() - 1) * 0.05);
            std::nth_element(ys[k].begin(), ys[k].begin() + std::ptrdiff_t(n), ys[k].end());
            g = std::min(g, ys[k][n]);
        }
        if (std::abs(g) > 0.004f) for (int i = 0; i <= M; ++i) o.at(i, hips).t.y -= g;
        rep.floor_cm = -g * 100.0f;
    }
    if (p.clean_feet) {
        rep.pinned = clean_foot_skate(s, o);
        for (int j = 0; j < J; ++j) o.at(M, j) = o.at(0, j);
    }
    relabel_contacts_strict(s, o);
    // ---- what is left of foot slide: a planted ankle's horizontal speed
    if (feet[0] >= 0 && feet[1] >= 0) {
        std::vector<glm::quat> rot;
        std::vector<glm::vec3> pos, prev;
        double sum = 0.0; int n = 0;
        for (int i = 0; i <= M; ++i) {
            clip_fk(s, o, i, rot, pos);
            if (i > 0)
                for (int k = 0; k < 2; ++k)
                    if (o.contact[size_t(i) * 2 + size_t(k)] && o.contact[size_t(i - 1) * 2 + size_t(k)]) {
                        const glm::vec3 d = pos[size_t(feet[k])] - prev[size_t(feet[k])];
                        sum += glm::length(glm::vec2(d.x, d.z)) * rate; ++n;
                    }
            prev = pos;
        }
        rep.slide_cms = n ? float(sum / n * 100.0) : 0.0f;
    }
    rep.lean_deg = trunk_lean_deg(s, o);
    out = std::move(o);
    return true;
}

}  // namespace vibe::anim::offline
