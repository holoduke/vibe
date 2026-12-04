// The table of road joins and their ruler: road_joins.h.
#include "engine/road_joins.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace vibe::road_joins {

namespace {
glm::vec2 xz(const glm::vec3& p) { return glm::vec2(p.x, p.z); }
glm::vec2 unit(glm::vec2 v, glm::vec2 or_else = glm::vec2(1.0f, 0.0f)) { const float l = glm::length(v); return l > 1e-5f ? v / l : or_else; }
float to_linear(float s) { s /= 255.0f; return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f); }
float to_shown(float l) { l = std::clamp(l, 0.0f, 1.0f); return 255.0f * (l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f); }
Join make(std::string name, glm::vec2 at, float y, glm::vec2 n, const char* a, const char* b) {
    Join j; j.name = std::move(name); j.p = glm::vec3(at.x, y, at.y); j.n = unit(n); j.a = a; j.b = b; return j;
}
}  // namespace

std::vector<Join> table(const Net& net) {
    using highway::Junction;
    std::vector<Join> out;
    if (net.control) out.push_back(make("control", xz(net.control_p), net.control_p.y, net.control_dir, "ground", "ground"));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (size_t r = 0; r < net.jn.size(); ++r) {
        const Junction& J = net.jn[r];
        if (!J.on) continue;
        const std::string who = r < net.jn_name.size() ? net.jn_name[r] : std::string();
        const glm::vec2 w = unit(J.w), v(-w.y, w.x);
        const glm::vec2 edge = J.j + w * highway::kPaved;        // (the highway's asphalt edge, abreast of J)
        const float y = J.hs[0];
        switch (J.kind) {
        case Junction::kLane:      out.push_back(make("lane_mouth", edge, y, w, "ground", "ground")); break;
        case Junction::kMouth: {
            const std::string t = J.tag == Junction::kTagLaunch ? "launch" : "airfield";
            out.push_back(make(t + "_mouth", edge, y, w, "ground", "mesh"));
            out.push_back(make(t + "_road", J.j + w * (highway::kJnMouthU + 6.0f), y, w, "mesh", "mesh"));      // (beyond the junction's own paving: the model's road)
            break;
        }
        case Junction::kGap:
            out.push_back(make("station_a", edge + v * (highway::kPaved * J.k * 0.55f), y, w, "ground", "mesh"));
            out.push_back(make("station_b", edge - v * (highway::kPaved * J.k * 0.55f), y, w, "ground", "mesh"));
            break;
        case Junction::kEnd:
            out.push_back(make(who.empty() ? "end" + std::to_string(r) : who == "tower" ? std::string("tower_gate") : who == "hospital" ? std::string("hospital_end") : who + "_gate", J.j, y, w, "ground", "mesh"));
            break;
        case Junction::kDirtMouth: out.push_back(make("quarry_mouth", edge, y, w, "ground", "dirt")); break;
        case Junction::kSideMouth: out.push_back(make((who.empty() ? "side" + std::to_string(r) : who) + "_mouth", edge, y, w, "ground", "ground")); break;
        case Junction::kBay:
            // (hs[0] / hs[1]: where along v the bay of the +u / -u side has its middle)
            out.push_back(make("bus_bay_a", J.j + w * highway::kPaved + v * J.hs[0], nan, w, "ground", "ground"));
            out.push_back(make("bus_bay_b", J.j - w * highway::kPaved + v * J.hs[1], nan, -w, "ground", "ground"));
            break;
        default: break;
        }
    }
    for (const Road& R : net.side) {
        // (its line begins 7 m from the highway's centre line: the highway's asphalt edge is 1.5 m before it)
        if (!R.mouth_record) out.push_back(make(R.name + "_mouth", xz(R.first.p) + R.first.dir * 1.5f, R.first.p.y, -R.first.dir, "ground", "ground"));
        bool has_end = false;
        for (size_t r = 0; r < net.jn.size() && r < net.jn_name.size(); ++r) has_end = has_end || (net.jn[r].on && net.jn[r].kind == Junction::kEnd && net.jn_name[r] == R.name);
        if (!has_end) out.push_back(make(R.name + "_end", xz(R.last.p), R.last.p.y, R.last.dir, R.k < 0.5f && R.k > 0.44f ? "dirt" : "ground", "mesh"));
    }
    for (const Foot& F : net.feet) out.push_back(make(F.name, xz(F.p), F.p.y, F.n, F.across ? "sheet" : "ground", F.across ? "ground" : "sheet"));
    // A deck's or a sheet's end. Two that end at one place are one join (a sheet runs on as a flyover's deck);
    // one that ends where a ramp's foot was already taken is that foot.
    static const char* kKind[4] = { "bridge", "flyover", "slip", "sheet" };
    std::vector<uint8_t> done(net.spans.size(), 0);
    int count[4] = { 0, 0, 0, 0 };
    for (size_t i = 0; i < net.spans.size(); ++i) {
        if (done[i]) continue;
        const SpanEnd& S = net.spans[i];
        const int k = std::clamp(S.kind, 0, 3);
        bool foot = false;
        for (const Foot& F : net.feet) foot = foot || glm::distance(xz(F.p), xz(S.p)) < 14.0f;
        const SpanEnd* other = nullptr;
        for (size_t q = i + 1; q < net.spans.size(); ++q)
            if (!done[q] && glm::distance(xz(net.spans[q].p), xz(S.p)) < 5.0f && std::abs(net.spans[q].p.y - S.p.y) < 1.5f) { done[q] = 1; other = &net.spans[q]; }
        if (foot) continue;
        const char* deck = k == 0 || k == 1 ? "deck" : "sheet";
        const char* beyond = other ? (other->kind == 0 || other->kind == 1 ? "deck" : "sheet") : "ground";
        out.push_back(make(std::string(kKind[k]) + std::to_string(++count[k]) + (S.first ? "_a" : "_b"), xz(S.p), S.p.y, S.dir, deck, beyond));
    }
    if (net.lane_end) out.push_back(make("lane_end", xz(net.lane_end_p), net.lane_end_p.y, net.lane_end_dir, "ground", "ground"));
    // (names are what a picture is called by: no two alike)
    for (size_t i = 0; i < out.size(); ++i) {
        int same = 0;
        for (size_t q = 0; q < i; ++q) same += out[q].name == out[i].name ? 1 : 0;
        if (same) out[i].name += "_" + std::to_string(same + 1);
    }
    return out;
}

glm::vec2 view_eye_xz(const Join& j, int v) {
    const glm::vec2 p(j.p.x, j.p.z), t(-j.n.y, j.n.x);
    switch (v) {
    case 0: return p - j.n * 3.0f;
    case 1: return p - j.n * 8.0f;
    case 2: return p - t * 3.0f;
    case 3: return p - t * 8.0f;
    default: return p - t * 1.5f;       // (from above: over the seam's line, so that both sides are seen at one angle)
    }
}

Pose view(const Join& j, int v, float eye_ground) {
    Pose o;
    const glm::vec2 e = view_eye_xz(j, v);
    o.eye = glm::vec3(e.x, v >= 4 ? j.p.y + 22.0f : eye_ground + kEyeH, e.y);
    const glm::vec3 d = j.p - o.eye;
    o.yaw = std::atan2(d.x, -d.z);
    o.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
    return o;
}

void patches(const Join& j, glm::vec3 out[8]) {
    const glm::vec2 p(j.p.x, j.p.z), t(-j.n.y, j.n.x);
    for (int s = 0; s < 2; ++s) {
        const glm::vec2 c = p + j.n * (s == 0 ? -kPatchOff : kPatchOff);
        const glm::vec2 q[4] = { c - j.n * kPatchHalfN - t * kPatchHalfT, c + j.n * kPatchHalfN - t * kPatchHalfT, c + j.n * kPatchHalfN + t * kPatchHalfT, c - j.n * kPatchHalfN + t * kPatchHalfT };
        for (int i = 0; i < 4; ++i) out[s * 4 + i] = glm::vec3(q[i].x, j.p.y, q[i].y);
    }
}

Stat patch_stat(const uint8_t* rgb, int w, int h, const glm::vec2 quad[4]) {
    Stat o;
    if (!rgb || w <= 0 || h <= 0) return o;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < 4; ++i) { x0 = std::min(x0, quad[i].x); y0 = std::min(y0, quad[i].y); x1 = std::max(x1, quad[i].x); y1 = std::max(y1, quad[i].y); }
    const int ax = std::max(0, int(std::floor(x0))), ay = std::max(0, int(std::floor(y0))), bx = std::min(w - 1, int(std::ceil(x1))), by = std::min(h - 1, int(std::ceil(y1)));
    struct Px { float l, c[3]; };
    std::vector<Px> px;
    for (int y = ay; y <= by; ++y)
        for (int x = ax; x <= bx; ++x) {
            const glm::vec2 q(float(x) + 0.5f, float(y) + 0.5f);
            int pos = 0, neg = 0;
            for (int i = 0; i < 4; ++i) {
                const glm::vec2 a = quad[i], b = quad[(i + 1) & 3];
                const float c = (b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x);
                (c >= 0.0f ? pos : neg)++;
            }
            if (pos && neg) continue;
            const uint8_t* s = rgb + (size_t(y) * size_t(w) + size_t(x)) * 3;
            Px p; for (int k = 0; k < 3; ++k) p.c[k] = to_linear(float(s[k]));
            p.l = 0.2126f * p.c[0] + 0.7152f * p.c[1] + 0.0722f * p.c[2];
            px.push_back(p);
        }
    o.n = int(px.size());
    if (px.size() < 8) return o;
    std::sort(px.begin(), px.end(), [](const Px& a, const Px& b) { return a.l < b.l; });
    const size_t lo = px.size() / 5, hi = px.size() - px.size() / 5;
    double sum[3] = { 0.0, 0.0, 0.0 }, sl = 0.0, sl2 = 0.0;
    for (size_t i = lo; i < hi; ++i) { for (int k = 0; k < 3; ++k) sum[k] += px[i].c[k]; }
    const size_t lo2 = px.size() / 10, hi2 = px.size() - px.size() / 5;      // (the grain: without the brightest fifth - paint)
    for (size_t i = lo2; i < hi2; ++i) { sl += px[i].l; sl2 += double(px[i].l) * px[i].l; }
    for (int k = 0; k < 3; ++k) o.rgb[k] = to_shown(float(sum[k] / double(hi - lo)));
    const double m = sl / double(hi2 - lo2), var = std::max(0.0, sl2 / double(hi2 - lo2) - m * m);
    o.sd = m > 1e-6 ? float(100.0 * std::sqrt(var) / m) : 0.0f;
    return o;
}

glm::vec2 profile_xz(const Join& j, int iu, int iv) {
    const glm::vec2 p(j.p.x, j.p.z), t(-j.n.y, j.n.x);
    return p + j.n * (float(iu - kProfNU / 2) * kProfCell) + t * (float(iv - kProfNV / 2) * kProfCell);
}

float pixel_lum(const uint8_t* rgb, int w, int h, glm::vec2 px) {
    const int x = int(std::floor(px.x)), y = int(std::floor(px.y));
    if (!rgb || x < 0 || y < 0 || x >= w || y >= h) return -1.0f;
    const uint8_t* s = rgb + (size_t(y) * size_t(w) + size_t(x)) * 3;
    return 0.2126f * to_linear(float(s[0])) + 0.7152f * to_linear(float(s[1])) + 0.0722f * to_linear(float(s[2]));
}

Seam seam_profile(const float* lum) {
    Seam o;
    if (!lum) return o;
    std::vector<float> all;
    for (int i = 0; i < kProfNU * kProfNV; ++i) if (lum[i] >= 0.0f) all.push_back(lum[i]);
    if (all.size() < 200) return o;
    std::nth_element(all.begin(), all.begin() + long(all.size() / 2), all.end());
    const float paint = all[all.size() / 2] * 1.8f + 0.004f;
    float L[kProfNU];
    std::vector<float> row;
    for (int iu = 0; iu < kProfNU; ++iu) {
        row.clear();
        int seen = 0;
        for (int iv = 0; iv < kProfNV; ++iv) { const float v = lum[iu * kProfNV + iv]; if (v < 0.0f) continue; ++seen; if (v <= paint) row.push_back(v); }
        if (seen < kProfNV / 2 || row.size() < size_t(kProfNV) / 4) { L[iu] = -1.0f; continue; }
        std::nth_element(row.begin(), row.begin() + long(row.size() / 2), row.end());
        L[iu] = row[row.size() / 2]; ++o.n;
    }
    auto mean = [&](int a, int b, float& m) {         // [a, b)
        float s = 0.0f; int n = 0;
        for (int i = std::max(a, 0); i < std::min(b, kProfNU); ++i) if (L[i] >= 0.0f) { s += L[i]; ++n; }
        if (n < (b - a + 1) / 2) return false;
        m = s / float(n); return true;
    };
    // (the middle one of a stretch: a thin line inside it does not make a step)
    auto median = [&](int a, int b, float& m) {
        float v[32]; int n = 0;
        for (int i = std::max(a, 0); i < std::min(b, kProfNU) && n < 32; ++i) if (L[i] >= 0.0f) v[n++] = L[i];
        if (n < (b - a + 1) / 2) return false;
        std::sort(v, v + n);
        m = (n & 1) ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]); return true;
    };
    const int mid = kProfNU / 2, reach = int(0.6f / kProfCell + 0.5f), w30 = int(0.3f / kProfCell + 0.5f), w25 = int(0.25f / kProfCell + 0.5f);
    for (int c = mid - reach; c <= mid + reach; ++c) {
        float a = 0.0f, b = 0.0f;
        if (median(c - 1 - w30, c - 1, a) && median(c + 2, c + 2 + w30, b) && a + b > 1e-5f) {
            const float s = 200.0f * (b - a) / (a + b);
            if (std::abs(s) > std::abs(o.step)) o.step = s;
        }
        float in = 0.0f, lo = 0.0f, hi = 0.0f;
        if (mean(c, c + 2, in) && mean(c - 2 - w25, c - 2, lo) && mean(c + 4, c + 4 + w25, hi) && lo + hi > 1e-5f) {
            // (against the side it differs LESS from: a step is not a line)
            const float dl = 100.0f * (in - lo) / lo, dh = 100.0f * (in - hi) / hi;
            const float d = (dl > 0.0f) != (dh > 0.0f) ? 0.0f : (std::abs(dl) < std::abs(dh) ? dl : dh);
            if (std::abs(d) > std::abs(o.line)) o.line = d;
        }
    }
    return o;
}

Diff differ(const Stat& a, const Stat& b) {

    Diff d;
    float la[3], lb[3];
    for (int k = 0; k < 3; ++k) { la[k] = to_linear(a.rgb[k]); lb[k] = to_linear(b.rgb[k]); }
    const float ya = 0.2126f * la[0] + 0.7152f * la[1] + 0.0722f * la[2], yb = 0.2126f * lb[0] + 0.7152f * lb[1] + 0.0722f * lb[2];
    if (ya + yb < 1e-6f) return d;
    d.lum = 200.0f * (yb - ya) / (ya + yb);
    float lo = 1e9f, hi = -1e9f, mean = 0.0f;
    for (int k = 0; k < 3; ++k) { const float r = (lb[k] + 1e-4f) / (la[k] + 1e-4f); lo = std::min(lo, r); hi = std::max(hi, r); mean += r / 3.0f; }
    d.hue = 100.0f * (hi - lo) / std::max(mean, 1e-4f);
    return d;
}

}  // namespace vibe::road_joins
