#pragma once
// THE GORES WHERE RAMPS PART AND JOIN (2026-12-11, agent "junctions"; docs/ARCHITECTURE.md "Junctions, measured").
// Where a ramp leaves a road or runs onto it, its asphalt and the road's part slowly: for 30 - 60 m there is a wedge
// between the two edges, narrower than a car. The ground drew it as grass or gravel (the field holds one road a texel,
// each paved to its own edge), and the hatched gore paint (home.paint) lay on it. A gore is paved: asphalt from the
// ramp's inner edge to the other road's edge wherever the two are less than kGoreW apart, ended by a round NOSE where
// they part further (half a circle across the wedge). The wedge between the two ramps that become the south highway's
// two lanes (R1 and R4 side by side, gravel between) is the same rule.
// This is the plan only (no engine types: tests/test_road_decks.cpp [gore]); bridges.cpp lays it as asphalt mesh with
// the ramps' sheets, at the heights of the two surfaces.
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace vibe::ramp_gore {

constexpr float kGoreW = 3.0f;          // paved while the two edges are this close (m); beyond it the nose - where the hatched
                                        // gore paint ends too (road_paint.cpp kGoreOpen: keep in step)
constexpr float kStep  = 1.0f;          // a station along the ramp every metre

// A road the ramp may part from: its centre line on the plan and its asphalt's half width (m).
struct Other { const std::vector<glm::vec2>* p; float half; int id; };
// One station of a gore: on the ramp's inner edge (a) and on the other road's edge straight across (b), both on the
// plan; `other`: which road; `gap` the width there (m).
struct Station { glm::vec2 a{0.0f}, b{0.0f}; float gap = 0.0f; int other = -1; };
// A gore: its stations in order along the ramp, and its nose - the half circle at the end where it widens past kGoreW
// (`nose_at` bits: 1 after the last station, 2 before the first; 0 none - it runs into the road, the edges meeting).
struct Gore { std::vector<Station> st; int nose_at = 0; };

namespace detail {
struct Foot { float d = 1e30f; glm::vec2 p{0.0f}; bool inside = false; };
inline Foot foot(const std::vector<glm::vec2>& L, glm::vec2 q) {
    Foot f;
    for (size_t i = 0; i + 1 < L.size(); ++i) {
        const glm::vec2 a = L[i], ab = L[i + 1] - a;
        const float l2 = glm::dot(ab, ab);
        if (l2 < 1e-8f) continue;
        const float t = glm::dot(q - a, ab) / l2, tc = std::clamp(t, 0.0f, 1.0f);
        const float d = glm::distance(q, a + ab * tc);
        if (d < f.d) { f.d = d; f.p = a + ab * tc; f.inside = !((i == 0 && t < 0.0f) || (i + 2 == L.size() && t > 1.0f)); }
    }
    return f;
}
}  // namespace detail

// The gores along a ramp (its centre line `ramp` on the plan, its asphalt's half width `half`) against `others`.
// A station counts where another road's edge lies 0.05 .. kGoreW from the ramp's edge, beside it (its foot not off
// that road's end), on one side; consecutive stations against the same road make one gore. Gores shorter than 4 m are
// dropped (a ramp that crosses a road's corner).
inline std::vector<Gore> find(const std::vector<glm::vec2>& ramp, float half, const std::vector<Other>& others) {
    std::vector<Gore> out;
    if (ramp.size() < 2) return out;
    std::vector<float> run(ramp.size(), 0.0f);
    for (size_t i = 1; i < ramp.size(); ++i) run[i] = run[i - 1] + glm::distance(ramp[i], ramp[i - 1]);
    auto at = [&](float s, glm::vec2& p, glm::vec2& t) {
        const size_t i = size_t(std::clamp<long>(long(std::upper_bound(run.begin(), run.end(), s) - run.begin()) - 1, 0, long(ramp.size()) - 2));
        const float f = run[i + 1] > run[i] ? std::clamp((s - run[i]) / (run[i + 1] - run[i]), 0.0f, 1.0f) : 0.0f;
        p = glm::mix(ramp[i], ramp[i + 1], f);
        t = glm::normalize(ramp[i + 1] - ramp[i]);
    };
    Gore cur; int cur_other = -1; float cur_side = 0.0f; bool prev_wide = false;
    auto close = [&](bool nose_after) {
        if (cur.st.size() >= 5) { if (nose_after) cur.nose_at |= 1; out.push_back(cur); }
        cur = Gore{}; cur_other = -1; cur_side = 0.0f;
    };
    for (float s = 0.0f; s <= run.back(); s += kStep) {
        glm::vec2 p, t;
        at(s, p, t);
        const glm::vec2 n(-t.y, t.x);
        // the nearest other road's edge on either side
        Station best; float best_gap = 1e30f, best_side = 0.0f; bool wide = false;
        for (const Other& o : others) {
            const detail::Foot f = detail::foot(*o.p, p);
            if (!f.inside || f.d > half + o.half + kGoreW + 6.0f) continue;
            const float gap = f.d - half - o.half;
            const float side = glm::dot(f.p - p, n) < 0.0f ? -1.0f : 1.0f;
            if (gap > kGoreW && gap < kGoreW + 6.0f && (cur_other < 0 || (o.id == cur_other && side == cur_side))) wide = true;      // (widening past the gore: its nose)
            if (gap < 0.05f || gap > kGoreW || gap >= best_gap) continue;
            const glm::vec2 dir = (f.p - p) / (std::max)(f.d, 1e-4f);
            best_gap = gap; best_side = side;
            best.a = p + dir * half; best.b = f.p - dir * o.half; best.gap = gap; best.other = o.id;
        }
        if (best.other < 0 || (cur_other >= 0 && (best.other != cur_other || best_side != cur_side))) {
            // (the gore ends here: widening past kGoreW gets a nose; running into the road - overlap - none)
            if (cur_other >= 0) close(wide || prev_wide);
            if (best.other < 0) { prev_wide = wide; continue; }
        }
        if (cur.st.empty() && prev_wide) cur.nose_at |= 2;      // (it begins where it was wide: a nose before its first station)
        cur.st.push_back(best); cur_other = best.other; cur_side = best_side;
        prev_wide = wide;
    }
    if (cur_other >= 0) close(false);
    return out;
}

}  // namespace vibe::ramp_gore
