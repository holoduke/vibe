#pragma once
// cut_track.h - a dirt TRACK carved into the hillside (2026-12-04; the owner, standing on a slope north of the
// castle lane: "make the dirt road here. Carve it in the existing terrain, like in real life"). Pure functions, no
// engine state: tests/test_cut_track.cpp. Used by highway.cpp (build_hill_track, ground_but) and - the same
// numbers - by the ground shader (terrain_rm_noise_road.glsl rm_cut_carve: KEEP IN STEP).
//
//   * carve()        THE CROSS-SECTION of a road line of the track's width class (highway.h kCutK). Not a
//                    highway's shelf (level to the verge, then a smooth blend to the land by 30 x its width): a
//                    real cut and fill. A level bed with a crown (4 % to its edge, 8 % over the loose shoulder);
//                    beyond the shoulder, WHERE THE LAND STANDS HIGHER (the uphill side) a drainage ditch and then
//                    the cut bank rising at 1 : 1.5 until it meets the land (rounded at its top), WHERE THE LAND
//                    LIES LOWER (downhill) the fill falling at 1 : 1.5 until it meets the land. So a track across
//                    a slope is a shelf cut into it - a bank on one side, a shoulder of spoil on the other - and
//                    on level ground there is nothing to see beyond the shoulder. Past 72 .. 96 % of what the
//                    highway field reaches (64 in the road's measure: 21 m of a track) it fades back to the land.
//   * Planner        THE ROUTE: a least-cost path over a grid of the land, in which the state is a cell AND a
//                    heading (24 of them) and a step may turn by one heading only - so the path has a least radius
//                    (about 10 m on 4 m cells: a hairpin). A step's cost grows fast with its grade above the soft
//                    limit and is not taken above the hard one; across a slope it costs earthwork (the side
//                    slope squared). Where the land is too steep to climb straight the cheapest path is a series of
//                    switchbacks along the contours - nothing in the planner asks for them.
//   * grade_profile  THE HEIGHTS along the planned line: the land's own, smoothed; the mean of its lower and upper
//                    envelopes at the steepest grade (cuts through crests, fill over hollows); the fixed start as
//                    a hard limit; and a last pass that holds every step to the grade.

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <queue>
#include <vector>

namespace vibe::cut_track {

// ---- the cross-section (metres unless said) ----
constexpr float kK          = 0.33f;            // the width class (highway.h kCutK): the bed 5.5 k = 1.82 m each side, the shoulder to 8 k = 2.64 m
constexpr float kCamber     = 0.04f;            // the crown: the bed falls 4 % from its middle to its edge
constexpr float kShoulder   = 0.08f;            // ... and the loose shoulder 8 % more
constexpr float kDitchW     = 1.2f, kDitchD = 0.35f;     // the ditch on the uphill side: 1.2 m across, 35 cm deep
constexpr float kCutSlope   = 1.0f / 1.5f;      // the cut bank: 1 up for 1.5 across
constexpr float kFillSlope  = 1.0f / 1.5f;      // the fill's face: 1 down for 1.5 across
constexpr float kRound      = 0.35f;            // the cut's top and the fill's toe rounded over this much (m of height)
constexpr float kReach      = 64.0f;            // what the highway field holds (its measure: highway.h kFieldMaxD)
constexpr float kFade0 = 0.72f, kFade1 = 0.96f; // ... and where the carving gives way to the land, as parts of it

inline float ss(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
// (a smooth minimum / maximum: exact where a and b are more than r apart)
inline float smin(float a, float b, float r) {
    if (r <= 1e-5f) return (std::min)(a, b);
    const float h = std::clamp(0.5f + 0.5f * (b - a) / r, 0.0f, 1.0f);
    return b + (a - b) * h - r * h * (1.0f - h);
}
inline float smax(float a, float b, float r) { return -smin(-a, -b, r); }

// How far the surface lies under the centre line's height, x metres from it (the crown and the shoulder).
inline float fall(float x, float k) {
    const float bed = 5.5f * k, verge = 8.0f * k;
    return kCamber * (std::min)(x, bed) + kShoulder * std::clamp(x - bed, 0.0f, verge - bed);
}
// The ground `ad` from the centre line (THE ROAD'S MEASURE: metres / k, as the highway field and nearest() give it),
// where the road's surface on its centre line is h_road and the land stands at h_nat.
inline float carve(float h_nat, float h_road, float ad, float k) {
    const float x = ad * k, verge = 8.0f * k;
    if (x <= verge) return h_road - fall(x, k);
    const float edge = h_road - fall(verge, k);
    const float xo = x - verge;
    const float c = h_nat - edge;                                  // (> 0: the land stands higher - the cut side)
    // the cut side: the ditch, then the bank
    const float t = xo / kDitchW;
    const float ditch = t < 1.0f ? 4.0f * t * (1.0f - t) : 0.0f;
    const float hc = edge + (std::max)(xo - kDitchW, 0.0f) * kCutSlope - kDitchD * ss(0.05f, 0.6f, c) * ditch;
    const float r = kRound * ss(0.0f, 2.0f, xo);                  // (no rounding at the shoulder: the bed's edge stays where it is)
    const float g_cut = smin(h_nat, hc, r);
    // the fill side
    const float g_fill = smax(h_nat, edge - xo * kFillSlope, r);
    const float g = g_fill + (g_cut - g_fill) * ss(-0.15f, 0.15f, c);
    // (and back to the land toward the field's reach)
    return g + (h_nat - g) * ss(kFade0 * kReach * k, kFade1 * kReach * k, x);
}

// ---- the route ----
struct PlanParams {
    float cell       = 4.0f;       // metres a grid cell
    float grade_soft = 0.08f;      // above this a step's cost rises fast ...
    float grade_hard = 0.12f;      // ... and above this it is dearer still (the land's grade over the step) ...
    float grade_wall = 0.70f;      // ... and above this it is not taken at all (a cliff)
    float side_cost  = 4.0f;       // x side slope squared, a metre: the earthwork of crossing a slope
    float turn_cost  = 1.2f;       // a metre's cost for every heading changed
};

class Planner {
public:
    // The land's height (and an extra cost a metre at a place: 0 normal, >= 1e8 not passable) over the box lo..hi.
    Planner(glm::vec2 lo, glm::vec2 hi, const PlanParams& P, const std::function<float(float, float)>& height,
            const std::function<float(float, float)>& extra)
        : P_(P), lo_(lo) {
        nx_ = (std::max)(2, int((hi.x - lo.x) / P.cell) + 1);
        nz_ = (std::max)(2, int((hi.y - lo.y) / P.cell) + 1);
        h_.resize(size_t(nx_) * nz_); x_.resize(h_.size());
        for (int j = 0; j < nz_; ++j)
            for (int i = 0; i < nx_; ++i) {
                const glm::vec2 p = at(i, j);
                h_[idx(i, j)] = height(p.x, p.y);
                x_[idx(i, j)] = extra ? extra(p.x, p.y) : 0.0f;
            }
    }
    // (24 headings: the knight's moves of 1 : 2 and 1 : 3 too - so a slope can be climbed at a third of its grade, not only half)
    static constexpr int kDirs = 24;
    static glm::ivec2 dir(int k) {
        static const int d[24][2] = { {1,0},{3,1},{2,1},{1,1},{1,2},{1,3},{0,1},{-1,3},{-1,2},{-1,1},{-2,1},{-3,1},{-1,0},{-3,-1},{-2,-1},{-1,-1},{-1,-2},{-1,-3},{0,-1},{1,-3},{1,-2},{1,-1},{2,-1},{3,-1} };
        k = ((k % kDirs) + kDirs) % kDirs;
        return glm::ivec2(d[k][0], d[k][1]);
    }
    // The heading nearest a direction.
    static int heading(glm::vec2 w) {
        int best = 0; float bd = -2.0f;
        for (int k = 0; k < kDirs; ++k) { const glm::vec2 u = glm::normalize(glm::vec2(dir(k))); const float d = glm::dot(u, glm::normalize(w)); if (d > bd) { bd = d; best = k; } }
        return best;
    }
    glm::ivec2 cell_of(glm::vec2 p) const { return glm::clamp(glm::ivec2(glm::round((p - lo_) / P_.cell)), glm::ivec2(0), glm::ivec2(nx_ - 1, nz_ - 1)); }
    glm::vec2 at(int i, int j) const { return lo_ + glm::vec2(float(i), float(j)) * P_.cell; }
    float height(int i, int j) const { return h_[idx(i, j)]; }
    // The cheapest way from `from` (heading `h0`; -1: any) to the cell of `to`. Out: the cells' centres (from's
    // first) and the heading it arrives with. False when there is none.
    bool leg(glm::vec2 from, int h0, glm::vec2 to, std::vector<glm::vec2>& out, int& h_end, float* cost_out = nullptr) const {
        const glm::ivec2 a = cell_of(from), b = cell_of(to);
        const size_t N = size_t(nx_) * nz_ * kDirs;
        std::vector<float> cost(N, 1e30f);
        std::vector<int32_t> prev(N, -1);
        using QE = std::pair<float, int32_t>;
        std::priority_queue<QE, std::vector<QE>, std::greater<QE>> q;
        for (int k = 0; k < kDirs; ++k) {
            if (h0 >= 0 && k != h0) continue;
            const int32_t s = int32_t(idx(a.x, a.y) * kDirs + size_t(k));
            cost[size_t(s)] = 0.0f; q.push({ 0.0f, s });
        }
        int32_t goal = -1;
        while (!q.empty()) {
            const auto [c, s] = q.top(); q.pop();
            if (c > cost[size_t(s)]) continue;
            const int k = s % kDirs, ci = s / kDirs, i = ci % nx_, j = ci / nx_;
            if (i == b.x && j == b.y) { goal = s; break; }
            for (int dk = -1; dk <= 1; ++dk) {
                const int k2 = (k + dk + kDirs) % kDirs;
                const glm::ivec2 d = dir(k2);
                const int i2 = i + d.x, j2 = j + d.y;
                if (i2 < 0 || j2 < 0 || i2 >= nx_ || j2 >= nz_) continue;
                const float sc = step_cost(i, j, i2, j2) + (dk != 0 ? P_.turn_cost : 0.0f);
                if (sc >= 1e8f) continue;
                const int32_t s2 = int32_t(idx(i2, j2) * kDirs + size_t(k2));
                if (c + sc < cost[size_t(s2)]) { cost[size_t(s2)] = c + sc; prev[size_t(s2)] = s; q.push({ c + sc, s2 }); }
            }
        }
        if (goal < 0) return false;
        std::vector<glm::vec2> rev;
        for (int32_t s = goal; s >= 0; s = prev[size_t(s)]) { const int ci = s / kDirs; rev.push_back(at(ci % nx_, ci / nx_)); }
        out.assign(rev.rbegin(), rev.rend());
        h_end = goal % kDirs;
        if (cost_out) *cost_out = cost[size_t(goal)];
        return true;
    }
    // A step's cost (metres, weighted), >= 1e8 when it may not be taken.
    float step_cost(int i, int j, int i2, int j2) const {
        const float ha = height(i, j), hb = height(i2, j2);
        const glm::vec2 pa = at(i, j), pb = at(i2, j2);
        const float L = glm::distance(pa, pb);
        const float g = std::abs(hb - ha) / L;
        if (g > P_.grade_wall) return 1e9f;
        const glm::ivec2 m((i + i2) / 2, (j + j2) / 2);
        const float ex = (std::max)((std::max)(x_[idx(i, j)], x_[idx(i2, j2)]), x_[idx(m.x, m.y)]);
        if (ex >= 1e8f) return 1e9f;
        // (the side slope: the land's gradient across the step, from the cells round its middle)
        const glm::vec2 gr = grad(m.x, m.y);
        const glm::vec2 u = (pb - pa) / L, n(-u.y, u.x);
        const float side = std::abs(glm::dot(gr, n));
        const float over = (std::max)(g - P_.grade_soft, 0.0f) / (std::max)(P_.grade_hard - P_.grade_soft, 1e-3f);
        return L * (1.0f + 3.0f * (g / P_.grade_soft) * (g / P_.grade_soft) + 300.0f * over * over + P_.side_cost * side * side + ex);
    }
    glm::vec2 grad(int i, int j) const {
        const int i0 = (std::max)(i - 1, 0), i1 = (std::min)(i + 1, nx_ - 1), j0 = (std::max)(j - 1, 0), j1 = (std::min)(j + 1, nz_ - 1);
        return glm::vec2((height(i1, j) - height(i0, j)) / (float(i1 - i0) * P_.cell), (height(i, j1) - height(i, j0)) / (float(j1 - j0) * P_.cell));
    }

private:
    size_t idx(int i, int j) const { return size_t(j) * size_t(nx_) + size_t(i); }
    PlanParams P_;
    glm::vec2 lo_;
    int nx_ = 0, nz_ = 0;
    std::vector<float> h_, x_;
};

// ---- the heights along the line ----
// pts: the line's points on the ground plan; h_nat: the land's height at each; g: the steepest grade;
// y0: the first point's height (fixed; NaN: free). Returns the surface height at every point.
inline std::vector<float> grade_profile(const std::vector<glm::vec2>& pts, const std::vector<float>& h_nat, float g, float y0) {
    const size_t m = pts.size();
    std::vector<float> s(m, 0.0f), hs = h_nat;
    for (size_t i = 1; i < m; ++i) s[i] = s[i - 1] + glm::distance(pts[i], pts[i - 1]);
    if (m < 2) return hs;
    auto smooth = [&](std::vector<float>& v, int r, int passes) {
        std::vector<float> t(v.size());
        for (int p = 0; p < passes; ++p) {
            for (size_t i = 0; i < v.size(); ++i) {
                const int rr = (std::min)({ r, int(i), int(v.size()) - 1 - int(i) });
                float a = v[i];
                for (int k = 1; k <= rr; ++k) a += v[i - size_t(k)] + v[i + size_t(k)];
                t[i] = a / float(2 * rr + 1);
            }
            v.swap(t);
        }
    };
    smooth(hs, 2, 2);
    {   // the mean of the land's lower and upper envelopes at the grade
        std::vector<float> lo = hs, hi = hs;
        for (size_t i = 1; i < m; ++i) { const float ds = s[i] - s[i - 1]; lo[i] = (std::min)(lo[i], lo[i - 1] + g * ds); hi[i] = (std::max)(hi[i], hi[i - 1] - g * ds); }
        for (size_t i = m - 1; i-- > 0;) { const float ds = s[i + 1] - s[i]; lo[i] = (std::min)(lo[i], lo[i + 1] + g * ds); hi[i] = (std::max)(hi[i], hi[i + 1] - g * ds); }
        for (size_t i = 0; i < m; ++i) hs[i] = 0.5f * (lo[i] + hi[i]);
    }
    if (!std::isnan(y0)) {   // the fixed start: a cone of the grade on it
        for (size_t i = 0; i < m; ++i) hs[i] = std::clamp(hs[i], y0 - g * s[i], y0 + g * s[i]);
        hs[0] = y0;
    }
    smooth(hs, 2, 1);
    if (!std::isnan(y0)) hs[0] = y0;
    // every step held to the grade (the smoothing above may have let a step out by a little)
    const float gg = g * 0.995f;
    for (size_t i = 1; i < m; ++i) { const float ds = s[i] - s[i - 1]; hs[i] = std::clamp(hs[i], hs[i - 1] - gg * ds, hs[i - 1] + gg * ds); }
    return hs;
}

// The steepest step of a profile (grade) and the tightest bend of a line (radius in metres, from three points
// `span` apart) - for the log and the tests.
inline float steepest(const std::vector<glm::vec2>& pts, const std::vector<float>& hs) {
    float st = 0.0f;
    for (size_t i = 1; i < pts.size(); ++i) { const float ds = glm::distance(pts[i], pts[i - 1]); if (ds > 1e-3f) st = (std::max)(st, std::abs(hs[i] - hs[i - 1]) / ds); }
    return st;
}
inline float tightest_radius(const std::vector<glm::vec2>& pts, int span) {
    float r = 1e9f;
    for (size_t i = size_t(span); i + size_t(span) < pts.size(); ++i) {
        const glm::vec2 a = pts[i - size_t(span)], b = pts[i], c = pts[i + size_t(span)];
        const float ab = glm::distance(a, b), bc = glm::distance(b, c), ca = glm::distance(c, a);
        const float cr = std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
        if (cr > 1e-4f) r = (std::min)(r, ab * bc * ca / (2.0f * cr));
    }
    return r;
}

}  // namespace vibe::cut_track
