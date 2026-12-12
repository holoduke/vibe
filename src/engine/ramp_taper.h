#pragma once
// THE TAPER AT A SLIP LANE'S END (2026-12-12, agent "exits"; docs/ARCHITECTURE.md "Exits and junctions: the standard").
// The owner: "a driver must be able to see where an exit starts". A ramp of the interchange begins and ends as a lane
// on the shoulder of the road it leaves or joins (highway.cpp build_interchange: its centre line 5.8 m out, 4.6 m of
// asphalt), and its sheet began SQUARE: a lane 2.6 m wider than the road, there at once at full width. A slip lane opens
// and closes over a taper: over the first kLen metres from such an end the lane's OUTER edge runs from the road's own
// edge line out to the lane's full width, so the road's edge line goes over into the lane's without a jump.
// This is the plan only - no engine types (tests/test_road_decks.cpp [taper]). Three users keep in step through it:
// the sheet's mesh (vk_engine/places/bridges.cpp), its outer edge line (engine/road_paint.cpp -> home.paint) and the
// junction check (engine/junction_check.cpp: a slip lane without its taper breaks a limit).
// The ramp's LINE does not move (the cars' lanes, the shelf and the bake are as they were): only what is paved and painted.
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace vibe::ramp_taper {

constexpr float kLen     = 50.0f;       // the taper's length (m): 2.2 m of width, 1 in 23
constexpr float kEdgeIn  = 0.26f;       // an edge line's middle this far inside the asphalt's edge (road_paint.cpp)
constexpr float kRoadLine = 5.1f;       // a highway's own edge line from its centre line, in the road's measure (x its width class)
constexpr float kBeside  = 0.3f;        // the ramp's end lies ON a road's paving while less ground than this lies between the two
constexpr float kMinHalf = 0.15f;       // the sheet's outer half is never narrower (its tip: the inner half and this)

// A road the ramp may run beside: its centre line on the plan, its asphalt's half width (m) and its width class.
struct Road { const std::vector<glm::vec2>* p; float half; float k; };

// One end of a ramp that is a slip lane on a road: which road, and on which hand of the ramp it lies (+1: on the side
// its left normal (-t.y, t.x) points to; the lane's outer edge is the other side). `on` false: no taper at this end
// (it ends on no road's paving, or end to end with it - the two lanes that become the south highway).
struct End { bool on = false; int road = -1; float side = 0.0f; };

namespace detail {
struct Foot { float d = 1e30f; glm::vec2 p{0.0f}; bool inside = false; };
inline Foot foot(const std::vector<glm::vec2>& L, glm::vec2 q) {
    Foot f;
    for (size_t i = 0; i + 1 < L.size(); ++i) {
        const glm::vec2 a = L[i], ab = L[i + 1] - a;
        const float l2 = glm::dot(ab, ab);
        if (l2 < 1e-8f) continue;
        const float t = glm::dot(q - a, ab) / l2, tc = std::clamp(t, 0.0f, 1.0f);
        const glm::vec2 c = a + ab * tc;
        const float d = glm::distance(q, c);
        if (d < f.d) { f.d = d; f.p = c; f.inside = !((i == 0 && t < 0.0f) || (i + 2 == L.size() && t > 1.0f)); }
    }
    return f;
}
}  // namespace detail

// The end of `ramp` (its first point, or with at_end its last; `half` its asphalt's half width): a slip lane's when
// it lies on a road's paving beside it AND still does kLen / 2 further along (a lane, not a crossing).
inline End find_end(const std::vector<glm::vec2>& ramp, bool at_end, float half, const std::vector<Road>& roads) {
    End e;
    if (ramp.size() < 4) return e;
    const size_t i0 = at_end ? ramp.size() - 1 : 0, i1 = at_end ? ramp.size() - 2 : 1;
    const glm::vec2 q = ramp[i0], t = glm::normalize(ramp[i1] - ramp[i0]) * (at_end ? -1.0f : 1.0f);      // (t: the way the points run)
    float best = kBeside;
    for (size_t r = 0; r < roads.size(); ++r) {
        if (!roads[r].p || roads[r].p->size() < 2) continue;
        const detail::Foot f = detail::foot(*roads[r].p, q);
        if (!f.inside) continue;
        const float gap = f.d - half - roads[r].half;
        if (gap >= best) continue;
        if (f.d + half < roads[r].half + 1.0f) continue;          // (a lane OF that road, not one beside it: the two that become the south highway)
        // (still beside it half a taper on)
        float run = 0.0f; size_t k = i0;
        while (run < 0.5f * kLen && (at_end ? k > 0 : k + 1 < ramp.size())) { const size_t n = at_end ? k - 1 : k + 1; run += glm::distance(ramp[k], ramp[n]); k = n; }
        const detail::Foot g = detail::foot(*roads[r].p, ramp[k]);
        if (!g.inside || g.d - half - roads[r].half >= kBeside) continue;
        best = gap; e.on = true; e.road = int(r);
        e.side = glm::dot(f.p - q, glm::vec2(-t.y, t.x)) > 0.0f ? 1.0f : -1.0f;
    }
    return e;
}

// The outer EDGE LINE's middle, measured from the ramp's centre line toward its outer side, `u` metres from the end
// (along the ramp), where the ramp's centre line lies `d` metres from the road's: from the road's own edge line at the
// end to kEdgeIn inside the lane's full width at kLen.
inline float line_off(float u, float d, float half, const Road& road) {
    const float full = half - kEdgeIn;
    if (u >= kLen) return full;
    const float tip = (std::min)(kRoadLine * road.k - d, full);
    return tip + (full - tip) * std::clamp(u / kLen, 0.0f, 1.0f);
}
// The sheet's outer half width there: the asphalt runs kEdgeIn beyond the line, as everywhere.
inline float outer_half(float u, float d, float half, const Road& road) {
    return std::clamp(line_off(u, d, half, road) + kEdgeIn, kMinHalf, half);
}

// Metres along a polyline of the point of it nearest q, and the polyline's length.
inline float along(const std::vector<glm::vec2>& L, glm::vec2 q, float* length = nullptr) {
    float best = 1e30f, at = 0.0f, run = 0.0f;
    for (size_t i = 0; i + 1 < L.size(); ++i) {
        const glm::vec2 a = L[i], ab = L[i + 1] - a;
        const float l2 = glm::dot(ab, ab), l = std::sqrt(l2);
        if (l2 > 1e-8f) {
            const float tc = std::clamp(glm::dot(q - a, ab) / l2, 0.0f, 1.0f);
            const float d = glm::distance(q, a + ab * tc);
            if (d < best) { best = d; at = run + l * tc; }
        }
        run += l;
    }
    if (length) *length = run;
    return at;
}

// A ramp's two ends at once, and the outer half width of its sheet / the outer line's offset at any point of it.
struct Ramp {
    std::vector<glm::vec2> p;
    float half = 0.0f, len = 0.0f;
    std::vector<Road> roads;
    End end[2];
    // `side`: -1 / +1 as the sheet's two halves are named (toward the left normal: +1). The half width there.
    float half_at(glm::vec2 q, float side) const { float l = 0.0f; return edge(q, side, false, l); }
    // ... and the edge line's offset on that side (from the centre line, toward that side); `tapered`: within a taper
    float line_at(glm::vec2 q, float side, bool* tapered = nullptr) const {
        float l = half - kEdgeIn;
        const float h = edge(q, side, true, l);
        if (tapered) *tapered = h < half || l < half - kEdgeIn;
        return l;
    }
private:
    float edge(glm::vec2 q, float side, bool want_line, float& line) const {
        const float s = along(p, q);
        for (int e = 0; e < 2; ++e) {
            if (!end[e].on || end[e].side != -side) continue;
            const float u = e == 0 ? s : len - s;
            if (u >= kLen) continue;
            const Road& R = roads[size_t(end[e].road)];
            const float d = detail::foot(*R.p, q).d;
            if (want_line) line = line_off(u, d, half, R);
            return outer_half(u, d, half, R);
        }
        return half;
    }
};
inline Ramp make(const std::vector<glm::vec2>& ramp, float half, const std::vector<Road>& roads) {
    Ramp R; R.p = ramp; R.half = half; R.roads = roads;
    along(ramp, ramp.empty() ? glm::vec2(0.0f) : ramp[0], &R.len);
    R.end[0] = find_end(ramp, false, half, roads);
    R.end[1] = find_end(ramp, true, half, roads);
    return R;
}

}  // namespace vibe::ramp_taper
