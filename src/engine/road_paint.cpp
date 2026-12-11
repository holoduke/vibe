// THE INTERCHANGE'S PAINT - see road_paint.h.
#include "engine/road_paint.h"

#include "engine/highway.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace vibe::highway::roadnet {
namespace {

constexpr float kEdgeIn = 0.26f;        // an edge line's middle this far inside the asphalt's edge (bridges.cpp: kPave - 0.31 .. - 0.21)
constexpr float kEdgeW = 0.10f;
constexpr float kBeside = 0.3f;         // a ramp lies on its road's paving while the ground between them is under this
constexpr float kGoreOpen = 3.0f;       // a gore ends where this much ground lies between the two asphalts ...
constexpr float kGoreLong = 45.0f;      // ... or this far from where they part
constexpr float kHatchW = 0.30f, kHatchGap = 2.0f;

// The nearest point of a polyline to (x, z): its distance, the point (with its height), the line's way there, and
// whether it is inside the line (not held at an end - beyond a road's end there is no gore to lay).
struct Near { float d = 1e30f; glm::vec3 q{0.0f}; glm::vec2 t{1.0f, 0.0f}; bool inner = false; };
Near near_on(const std::vector<glm::vec3>& P, glm::vec2 x) {
    Near n;
    for (size_t i = 0; i + 1 < P.size(); ++i) {
        const glm::vec2 a(P[i].x, P[i].z), b(P[i + 1].x, P[i + 1].z), ab = b - a;
        const float L2 = glm::dot(ab, ab);
        if (L2 < 1e-8f) continue;
        const float u = glm::dot(x - a, ab) / L2, uc = std::clamp(u, 0.0f, 1.0f);
        const glm::vec2 q = a + ab * uc;
        const float d = glm::length(x - q);
        if (d < n.d) {
            n.d = d; n.q = glm::vec3(q.x, P[i].y + (P[i + 1].y - P[i].y) * uc, q.y); n.t = ab / std::sqrt(L2);
            n.inner = !((i == 0 && u < 0.0f) || (i + 2 == P.size() && u > 1.0f));
        }
    }
    return n;
}

// The same, the line taken on past its ends (where a road ends, the road that goes on from it runs on along that line).
Near near_on_any(const std::vector<glm::vec3>& P, glm::vec2 x) {
    Near n = near_on(P, x);
    if (n.inner || P.size() < 2) return n;
    for (const size_t e : { size_t(0), P.size() - 1 }) {
        const size_t f = e == 0 ? 1 : P.size() - 2;
        const glm::vec2 a(P[e].x, P[e].z), d = glm::normalize(a - glm::vec2(P[f].x, P[f].z));
        const float u = glm::dot(x - a, d);
        if (u > 0.0f) { const float dd = glm::length(x - (a + d * u)); if (dd < n.d) n.d = dd; }
    }
    return n;
}

void put_pts(std::string& o, const std::vector<glm::vec3>& p) {
    char b[96];
    std::snprintf(b, sizeof b, " n %zu ", p.size()); o += b;
    for (const glm::vec3& q : p) { std::snprintf(b, sizeof b, " %.3f %.3f %.3f", double(q.x), double(q.y), double(q.z)); o += b; }
    o += '\n';
}

}  // namespace

std::string paint_text(PaintStats* stats) {
    PaintStats st;
    const int roads[2] = { road_line("course"), road_line("south") };
    std::string o = "vibe-paint 1\nwear_seed 4471\n"
                     "# the interchange's ramps: edge lines and the hatched gores where they leave and join the course and the south\n"
                     "# highway, in home coordinates. Written by vibe_roadbake from the road records (engine/road_paint.h) - do not edit.\n";
    for (int r = 0; r < 4; ++r) {
        const int li = ramp_line(r);
        if (li < 0) continue;
        const std::vector<glm::vec3>& P = line_points(li);
        const size_t n = P.size();
        if (n < 3) continue;
        ++st.ramps;
        const float hw = kPaved * line_width(li);
        // per point: its way, its left hand, and the road it runs beside - the nearest of the course, the south highway and
        // the other ramps (where the south highway begins, a ramp that leaves it runs on beside the ramps that are its lanes)
        std::vector<int> others(roads, roads + 2);
        for (int r2 = 0; r2 < 4; ++r2) if (r2 != r && ramp_line(r2) >= 0) others.push_back(ramp_line(r2));
        struct At { glm::vec2 t, nrm; int road = -1; float gap = 1e9f; Near nr; float side = 0.0f; };
        std::vector<At> A(n);
        for (size_t i = 0; i < n; ++i) {
            const glm::vec3& a = P[i > 0 ? i - 1 : 0];
            const glm::vec3& b = P[i + 1 < n ? i + 1 : n - 1];
            A[i].t = glm::normalize(glm::vec2(b.x - a.x, b.z - a.z));
            A[i].nrm = glm::vec2(-A[i].t.y, A[i].t.x);
            const glm::vec2 x(P[i].x, P[i].z);
            for (const int rd : others) {
                if (rd < 0) continue;
                const Near nr = near_on(line_points(rd), x);
                if (!nr.inner || nr.d > 40.0f || std::abs(nr.q.y - P[i].y) > 1.5f) continue;     // (not one it runs beside: a flyover passes over it)
                const float gap = nr.d - hw - kPaved * line_width(rd);
                if (gap < A[i].gap) { A[i].gap = gap; A[i].road = rd; A[i].nr = nr; A[i].side = glm::dot(glm::vec2(nr.q.x, nr.q.z) - x, A[i].nrm) > 0.0f ? 1.0f : -1.0f; }
            }
        }
        // ---- the edge lines: each side in runs, broken where the ramp lies on its road's paving on the road's side
        for (float sd : { -1.0f, 1.0f }) {
            std::vector<glm::vec3> run;
            bool broken = false;
            auto flush = [&]() {
                if (run.size() >= 2) {
                    o += broken ? "polyline 0.100 white dash 4.0 2.0" : "polyline 0.100 white";
                    put_pts(o, run);
                    ++st.edge_lines;
                }
                run.clear();
            };
            for (size_t i = 0; i < n; ++i) {
                const bool b = A[i].road >= 0 && A[i].gap < kBeside && A[i].side == sd;
                if (!run.empty() && b != broken) { const glm::vec3 last = run.back(); flush(); run.push_back(last); }
                broken = b;
                const glm::vec2 q = glm::vec2(P[i].x, P[i].z) + A[i].nrm * (sd * (hw - kEdgeIn));
                run.push_back(glm::vec3(q.x, P[i].y, q.y));
            }
            flush();
        }
        (void)kEdgeW;
        // ---- the gores: from each end inward, where the ramp parts from the road it lay on
        for (int end = 0; end < 2; ++end) {
            const int step = end == 0 ? 1 : -1;
            int i = end == 0 ? 0 : int(n) - 1;
            auto in = [&](int k) { return k >= 0 && k < int(n); };
            // (the end must lie on a road's paving: a ramp that ends on its own - in the air, at a deck - has no gore)
            if (!(A[size_t(i)].road >= 0 && A[size_t(i)].gap < kBeside)) { o += "# " + road_id(li) + (end == 0 ? ", its start" : ", its end") + ": on no road - no gore\n"; continue; }
            const int road = A[size_t(i)].road;
            while (in(i + step) && A[size_t(i + step)].road == road && A[size_t(i + step)].gap < 0.0f) i += step;
            const int i0 = i;                                   // (the last point still on the paving)
            std::vector<glm::vec3> ramp_edge, road_edge;
            float along = 0.0f;
            // (on along whatever road lies beside it - where the south highway begins, its lanes go on as ramps - while the
            //  road's edge runs on without a jump)
            for (int k = i0; in(k) && A[size_t(k)].road >= 0; k += step) {
                const At& a = A[size_t(k)];
                const glm::vec2 x(P[size_t(k)].x, P[size_t(k)].z), q(a.nr.q.x, a.nr.q.z);
                const glm::vec2 to_road = glm::normalize(q - x);
                const glm::vec2 re = x + to_road * hw, ro = q - to_road * (kPaved * line_width(a.road));
                if (k != i0 && a.road != A[size_t(k - step)].road) {      // (another road: its edge must go on where the last one's was)
                    const int prev = A[size_t(k - step)].road;
                    const Near pn = near_on_any(line_points(prev), ro);
                    if (std::abs(pn.d - kPaved * line_width(prev)) > 1.0f) break;
                }
                ramp_edge.push_back(glm::vec3(re.x, P[size_t(k)].y, re.y));
                road_edge.push_back(glm::vec3(ro.x, a.nr.q.y, ro.y));
                if (k != i0) along += glm::length(x - glm::vec2(P[size_t(k - step)].x, P[size_t(k - step)].z));
                if (a.gap >= kGoreOpen || along >= kGoreLong) break;
            }
            {
                char c[160];
                std::snprintf(c, sizeof c, "# %s, its %s: on %s to point %d, %zu points%s\n", road_id(li).c_str(), end == 0 ? "start" : "end", road_id(road).c_str(), i0,
                              ramp_edge.size(), ramp_edge.size() < 3 ? " - no gore" : "");
                o += c;
            }
            if (ramp_edge.size() < 3) continue;
            // the wedge: along the ramp's inner edge, back along the road's edge (its first point where the two meet)
            std::vector<glm::vec3> poly(ramp_edge.begin(), ramp_edge.end());
            for (size_t k = road_edge.size(); k-- > 1;) poly.push_back(road_edge[k]);
            const glm::vec2 t = A[size_t(i0)].t * float(step);
            const float ang = std::atan2(t.y, t.x) * 57.29578f + 45.0f;
            char b[96];
            std::snprintf(b, sizeof b, "hatch %.2f %.2f %.1f white wear 0.25", double(kHatchW), double(kHatchGap), double(ang));
            o += b;
            put_pts(o, poly);
            ++st.gores;
        }
    }
    if (stats) *stats = st;
    return st.ramps ? o : std::string();
}

}  // namespace vibe::highway::roadnet
