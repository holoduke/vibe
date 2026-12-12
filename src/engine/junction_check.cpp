// THE JUNCTIONS' RULER (engine/junction_check.h - the why and the rules are there).
#include "engine/junction_check.h"

#include "engine/highway.h"
#include "engine/paint.h"
#include "engine/road_paint.h"
#include "engine/ramp_taper.h"
#include "engine/resource.h"
#include "engine/road_signs.h"
#include "engine/terrain.h"
#include "engine/world_places.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace vibe::highway::junction_check {

namespace {
constexpr float kDeg = 57.29578f;

// A road's centre line as a polyline on the plan, walked by metres from one end.
struct Poly {
    std::vector<glm::vec3> p;      // (in the arm's order)
    std::vector<float> t;          // metres from p[0]
    float len() const { return t.empty() ? 0.0f : t.back(); }
    glm::vec3 at(float u) const {
        if (p.size() < 2) return p.empty() ? glm::vec3(0.0f) : p[0];
        u = std::clamp(u, 0.0f, len());
        const size_t i = size_t(std::max<long>(0, long(std::upper_bound(t.begin(), t.end(), u) - t.begin()) - 1));
        const size_t j = (std::min)(i + 1, p.size() - 1);
        const float f = t[j] > t[i] ? (u - t[i]) / (t[j] - t[i]) : 0.0f;
        return glm::mix(p[i], p[j], f);
    }
    glm::vec2 xz(float u) const { const glm::vec3 q = at(u); return glm::vec2(q.x, q.z); }
    glm::vec2 dir(float u) const {
        const float a = (std::max)(0.0f, u - 1.0f), b = (std::min)(len(), u + 1.0f);
        const glm::vec2 d = xz(b) - xz(a);
        const float l = glm::length(d);
        return l > 1e-5f ? d / l : glm::vec2(1.0f, 0.0f);
    }
};
Poly make_poly(const std::vector<glm::vec3>& pts, bool reverse) {
    Poly P;
    P.p = pts;
    if (reverse) std::reverse(P.p.begin(), P.p.end());
    P.t.assign(P.p.size(), 0.0f);
    for (size_t i = 1; i < P.p.size(); ++i) P.t[i] = P.t[i - 1] + glm::distance(glm::vec2(P.p[i].x, P.p[i].z), glm::vec2(P.p[i - 1].x, P.p[i - 1].z));
    return P;
}
// The radius of the circle through three points of the plan (1e9: in a line).
float radius3(glm::vec2 a, glm::vec2 b, glm::vec2 c) {
    const float area2 = std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
    return area2 < 1e-6f ? 1e9f : glm::distance(a, b) * glm::distance(b, c) * glm::distance(c, a) / (2.0f * area2);
}
// The nearest point of a polyline to q: its distance, the point, the line's way there, metres along.
struct Foot { float d = 1e30f; glm::vec2 p{0.0f}, t{1.0f, 0.0f}; float s = 0.0f; };
Foot foot_on(const std::vector<glm::vec3>& L, glm::vec2 q) {
    Foot f;
    float run = 0.0f;
    for (size_t i = 0; i + 1 < L.size(); ++i) {
        const glm::vec2 a(L[i].x, L[i].z), b(L[i + 1].x, L[i + 1].z), ab = b - a;
        const float l2 = glm::dot(ab, ab), l = std::sqrt(l2);
        if (l2 > 1e-8f) {
            const float tt = std::clamp(glm::dot(q - a, ab) / l2, 0.0f, 1.0f);
            const glm::vec2 c = a + ab * tt;
            const float d = glm::distance(q, c);
            if (d < f.d) { f.d = d; f.p = c; f.t = ab / l; f.s = run + l * tt; }
        }
        run += l;
    }
    return f;
}
// The surface the wheels meet: a bridge's deck where there is one, else the ground with the roads.
float surface(float x, float z, float wl) {
    float h = 0.0f;
    if (highway::deck(x, z, h)) return h;
    return highway::ground(world_ground_height_natural(x, z, wl, 9), x, z);
}
bool is_dirt(float k) { return std::abs(k - kDirtK) < 0.01f || std::abs(k - kCutK) < 0.01f || std::abs(k - kTrackK) < 0.01f; }
}  // namespace

const char* kind_name(Kind k) {
    switch (k) {
        case Kind::kSide: return "side";
        case Kind::kDirt: return "dirt";
        case Kind::kLane: return "lane";
        case Kind::kRamp: return "merge";
        case Kind::kEnd: return "end";
        case Kind::kMouth: return "mouth";
    }
    return "?";
}

// THE LIMITS. Set from what a road engineer would build, then checked against the network (2026-12-11: every arm keeps
// them but the two KNOWN ones; docs/ARCHITECTURE.md "Junctions, measured" has the numbers before and after).
//   angle    >= 60 deg: a side road meets its road nearly square (a stop line, sight both ways) - a merge is exempt
//   radius   within the arm (side 40 m, dirt / lane 30 m, a road's end 15 m): side 25 m, dirt 15 m, lane and end 12 m,
//            a merge 40 m (15 m onto the race track's own lines): no kink, no S in the approach
//   straight from the asphalt's edge, within 4 deg of the way it meets: side 12 m, dirt and lane 8 m, an end 4 m
//   width    0.12 m of width a metre at most (a taper of 1 in 16 each side), 0.6 m off its own width (dirt 0.15 / 0.8)
//   twist    the cross fall changes 1.5 % a metre at most (an end at a plot 1.2 %, a lane 2 %); it may not swing from
//            one side to the other by more than 1.5 % (dirt, lane 2 %)
//   step     a second difference over 0.5 m in an edge's or the axis' height: side 4.5 cm (the mouth's shelf seam
//            measures up to 4 cm - the field's one road a texel), dirt 5 cm, lane 4 cm, an end 3 cm
//   parent   the road met bends no tighter than 150 m (dirt 100) within 16 m of the meeting - the mouth's corners are laid
//            square to a straight road; 0.4 of that for a lane; none on the race track's lines
//   a merge (a ramp, or under 30 deg) is measured for its bends only: where it runs onto a road its surface is a sheet
//   THE EXIT STANDARD (2026-12-12): a ramp's end that is a lane on a road's shoulder opens / closes over a TAPER
//            (engine/ramp_taper.h: 50 m) and runs kMinLane m beside the road, taper included (a driver sees the lane
//            begin and has its length to slow down or to find a gap); an arm that leaves a through road - a side
//            road, a dirt road, a lane, a model's mouth - is the way to a DESTINATION of home.signs (so the sign rules
//            stand a direction board before it and a fingerpost at it)
//            a ramp of the interchange is measured for its bends kRampArm m from its end (the lane and the bend that leads
//            into it: 40 m as every merge), and the road its lane lies on bends no tighter than kLaneRoadR along the lane
constexpr float kMinLane = 100.0f;
constexpr float kRampArm = 120.0f;       // a ramp of the interchange is measured this far from its end (its lane, and the bend that leads into it)
constexpr float kLaneRoadR = 150.0f;     // the road a slip lane lies on bends no tighter along the lane (the lane turns with it; a through road's own limit by a mouth)
const Limits& limits(Kind k) {
    static const Limits side { 40.0f, 60.0f, 25.0f, 12.0f, 0.12f, 0.6f, 0.015f, 0.015f, 0.045f, 0.0f, 150.0f };
    static const Limits dirt { 30.0f, 60.0f, 15.0f,  8.0f, 0.15f, 0.8f, 0.015f, 0.02f,  0.05f, 0.0f, 100.0f };
    static const Limits lane { 30.0f, 60.0f, 12.0f,  8.0f, 0.15f, 0.6f, 0.02f,  0.02f,  0.04f, 0.0f, 100.0f };
    static const Limits ramp { 40.0f,  0.0f, 40.0f,  0.0f, 1e9f,  1e9f, 1e9f,   1e9f,   1e9f,  kMinLane, 0.0f };
    static const Limits end  { 15.0f,  0.0f, 12.0f,  4.0f, 0.12f, 0.6f, 0.012f, 0.015f, 0.03f, 0.0f, 0.0f };
    static const Limits mouth{  0.0f, 60.0f,  0.0f,  0.0f, 1e9f, 1e9f, 1e9f,   1e9f,   1e9f,  0.0f, 150.0f };
    switch (k) {
        case Kind::kSide: return side;
        case Kind::kDirt: return dirt;
        case Kind::kLane: return lane;
        case Kind::kRamp: return ramp;
        case Kind::kEnd: return end;
        case Kind::kMouth: return mouth;
    }
    return side;
}

const std::vector<Known>& known() {
    // (2026-12-11: the shopping centre's three arms - mall/main at the crossroads, mall/west at the coast road and at its
    //  gate - were listed here; their roads and the centre's model were changed together, the strict check covers them.)
    // (2026-12-12, agent "exits": the lane by which R3 - the flyover from the course's westbound side - joins the south
    //  highway is 63 m, taper included. It ends 100 m before the crossroads of the shopping centre and the road works
    //  depot (traffic lights, a stop line 20 m before the mouth): 40 m longer and it would end in that junction's
    //  approach. Longer needs the flyover to come down further north - its deck and the ground under it.)
    //  Where it comes down onto that lane its line has a kink: a 6.5 m bend 60 m from its end - highway.cpp
    //  build_interchange `bend()`, a cubic whose two ends are pulled by the whole chord: its last metres swing in sharply.
    //  The same flyover's last bend; a rounder one moves the deck's end.
    //  R2 (the south highway northbound -> the course) lies beside the south highway where that road has a CORNER: 42
    //  degrees in 16 m, 76 - 92 m from its start (highway.cpp build_south_highway: the square start meets the searched
    //  way; the running mean begins after it). The fix is written and off: VIBE_SOUTH_BEND=1 (a 105 m bend; see there
    //  for what it moves and how to turn it on).)
    static const std::vector<Known> k = {
        { "interchange/r3", true, "its merge lane ends 100 m before the crossroads' lights, and its last bend onto it is a kink (highway.cpp bend()); both need the flyover to land further north / rounder: the deck's and the ground's matter" },
        { "interchange/r2", true, "the south highway has a corner 76 - 92 m from its start (42 deg in 16 m) and R2's lane lies beside it: VIBE_SOUTH_BEND=1 rounds it (highway.cpp build_south_highway) - off until the ground at the flyover is settled" },
    };
    return k;
}

std::vector<glm::vec2> destinations() {
    std::vector<glm::vec2> out;
    const res::Blob f = res::read("asset:world/home.signs");
    road_signs::Rules R;
    if (!f.ok || !road_signs::parse(f.text(), R, nullptr)) return out;
    for (const road_signs::DestRule& d : R.dests) {
        if (d.has_turn) { out.push_back(d.turn); continue; }
        if (d.has_at) { out.push_back(d.at); continue; }
        const places::Place* p = places::home().find(d.place);
        if (!p) continue;
        if (p->has_at) out.push_back(glm::vec2(p->at.x, p->at.z));
        else if (p->shape == places::Shape::Disc) out.push_back(glm::vec2(p->a.x, p->a.y));
        else if (p->shape == places::Shape::Rect) out.push_back(glm::vec2(0.5f * (p->a.x + p->a.z), 0.5f * (p->a.y + p->a.w)));
    }
    return out;
}

std::vector<Arm> measure(float wl) {
    std::vector<Arm> out;
    if (!highway::ready()) return out;
    const std::vector<std::string> ids = highway::road_ids();
    const std::vector<Junction>& jns = highway::junctions();
    // the road each destination of the sign rules is reached by: the nearest to its point (as road_signs.h snaps it)
    const std::vector<glm::vec2> dests = destinations();
    std::vector<std::string> dest_road(dests.size());
    for (size_t d = 0; d < dests.size(); ++d) {
        float best = 1500.0f;
        for (const std::string& id : ids) {
            const std::vector<glm::vec3>* p = highway::road_points(id);
            if (!p || p->size() < 2) continue;
            const float dd = foot_on(*p, dests[d]).d;
            if (dd < best) { best = dd; dest_road[d] = id; }
        }
    }

    // the world's paint as today's network gives it (engine/road_paint.h -> home.paint): its SOLID lines - none may run
    // across a side road's mouth (a ramp's edge line did, where the shopping centre's west road leaves the course
    // through a slip lane)
    std::vector<std::vector<glm::vec2>> solid;
    {
        paint::File pf;
        const std::string text = roadnet::paint_text();
        if (!text.empty() && paint::parse(text, pf, nullptr))
            for (const paint::Item& it : pf.items) {
                if ((it.kind != paint::Kind::kPolyline && it.kind != paint::Kind::kLine) || it.dash_on > 0.0f) continue;
                solid.emplace_back();
                for (const glm::vec3& p : it.pts) solid.back().push_back(glm::vec2(p.x, p.z));
            }
    }
    auto solid_across = [&](const Junction& J) {
        const glm::vec2 sd(-J.w.y, J.w.x);
        for (const std::vector<glm::vec2>& L : solid)
            for (size_t i = 0; i + 1 < L.size(); ++i) {
                if (glm::distance(L[i], J.j) > 60.0f) continue;
                const int m = (std::max)(1, int(glm::distance(L[i], L[i + 1]) / 0.5f));
                for (int k = 0; k <= m; ++k) {
                    const glm::vec2 d = glm::mix(L[i], L[i + 1], float(k) / float(m)) - J.j;
                    const float u = glm::dot(d, J.w), v = glm::dot(d, sd);
                    if (u > 0.5f && u < 13.0f && std::abs(v) < kPaved * J.k - 0.3f) return true;
                }
            }
        return false;
    };

    // the parent's tightest bend within 16 m of a point of it
    auto parent_radius = [&](const std::vector<glm::vec3>& L, float s) {
        const Poly P = make_poly(L, false);
        float r = 1e9f;
        for (float u = s - 16.0f; u <= s + 16.0f; u += 2.0f) {
            if (u - 8.0f < 0.0f || u + 8.0f > P.len()) continue;
            r = (std::min)(r, radius3(P.xz(u - 8.0f), P.xz(u), P.xz(u + 8.0f)));
        }
        return r;
    };

    for (const std::string& id : ids) {
        const int li = highway::road_line(id);
        const std::vector<glm::vec3>* pts = highway::road_points(id);
        if (!pts || pts->size() < 3 || id == "track/loop") continue;
        const float k = highway::road_width(id);
        const bool ramp = highway::line_is_ramp(li);
        for (int e = 0; e < 2; ++e) {
            const Poly A = make_poly(*pts, e == 1);
            const glm::vec2 q = A.xz(0.0f);
            // ---- what it meets: the road whose asphalt edge lies nearest its end (within 4 m of that edge)
            // (a road that is not a ramp first: beside the course a ramp runs on its shoulder, and a road leaving there
            //  leaves the course)
            std::string parent; Foot pf; float pk = 1.0f; float best = 4.0f;
            for (int pass = 0; pass < 2 && parent.empty(); ++pass)
            for (const std::string& oid : ids) {
                if (oid == id || highway::line_is_ramp(highway::road_line(oid)) != (pass == 1)) continue;
                const std::vector<glm::vec3>* op = highway::road_points(oid);
                if (!op || op->size() < 2) continue;
                const float ok = highway::road_width(oid);
                const Foot f = foot_on(*op, q);
                // (the end must lie beside it, not off its own end: the foot is inside the line)
                const float ol = make_poly(*op, false).len();
                if (f.s < 1.0f || f.s > ol - 1.0f) continue;
                const float edge = f.d - kPaved * ok;
                if (edge < best) { best = edge; parent = oid; pf = f; pk = ok; }
            }
            // ---- or the end at a plot's paving (a kEnd record within 3 m of it)
            const Junction* endrec = nullptr;
            for (const Junction& J : jns) if (J.on && J.kind == Junction::kEnd && glm::distance(J.j, q) < 3.0f) endrec = &J;
            if (parent.empty() && !endrec) continue;
            Arm a;
            a.road = id; a.parent = parent; a.at_start = e == 0;
            a.kind = !parent.empty() ? (ramp || highway::line_is_ramp(highway::road_line(parent)) ? Kind::kRamp : is_dirt(k) ? Kind::kDirt : k < 0.45f ? Kind::kLane : Kind::kSide) : Kind::kEnd;
            if (!parent.empty()) {      // (a road that runs onto another at a shallow angle - a pit lane, the lanes that become a highway's - is a merge)
                const Foot f0 = foot_on(*highway::road_points(parent), q);
                if (std::abs(glm::dot(A.dir(1.0f), f0.t)) > std::cos(30.0f / kDeg)) a.kind = Kind::kRamp;
            }
            Limits L = limits(a.kind);
            if (ramp) L.arm_len = kRampArm;      // (a ramp of the interchange: its bends are looked at through the whole lane and the bend beyond it)
            const float len = (std::min)(L.arm_len, A.len() - 2.0f);
            if (len < 4.0f) continue;
            a.way = A.dir(1.0f);
            // where the arm leaves the parent's asphalt (and clears its mouth's corners)
            float t_edge = 0.0f, t_clear = 0.0f;
            if (!parent.empty()) {
                const std::vector<glm::vec3>& P = *highway::road_points(parent);
                a.at = pf.p; a.foot = pf.d;
                const float c = std::abs(glm::dot(a.way, pf.t));
                a.angle = std::acos(std::clamp(c, 0.0f, 1.0f)) * kDeg;
                for (float t = 0.0f; t < len; t += 0.25f) { t_edge = t; if (foot_on(P, A.xz(t)).d > kPaved * pk) break; }
                float rr = kJnFlare;
                for (const Junction& J : jns) if (J.on && J.line == li && J.flare > 0.0f && J.kind != Junction::kEnd) rr = J.flare;
                t_clear = (std::min)(t_edge + (a.kind == Kind::kRamp ? 0.0f : rr) + 2.0f, len);
                a.parent_r = parent_radius(P, pf.s);
            } else {
                a.at = q;
                a.foot = 0.0f;
                t_edge = endrec->flare + 3.0f; t_clear = t_edge;      // (from where it is the road's own: its bell mouth and the slab are the plot's)
            }
            // ---- the centre line: bends, and how far it runs straight from the asphalt's edge
            const glm::vec2 d0 = A.dir(t_edge + 1.0f);
            a.straight = len - t_edge;
            for (float t = t_edge; t <= len; t += 0.5f) {
                if (glm::dot(A.dir(t), d0) < std::cos(4.0f / kDeg)) { a.straight = t - t_edge; break; }
            }
            for (float t = (std::max)(t_edge, 4.0f); t + 4.0f <= A.len() && t <= len; t += 1.0f) {
                const float r = radius3(A.xz(t - 4.0f), A.xz(t), A.xz(t + 4.0f));
                if (r < a.r_min) { a.r_min = r; if (r < L.min_radius) a.worst_at = t; }
            }
            // ---- the paving across it (as the ground's shader has it: highway::distance, 5.5 its edge in a road's measure)
            const float hw = kPaved * k;
            float w_prev = -1.0f;
            for (float t = t_clear; t <= len; t += 1.0f) {
                const glm::vec2 c = A.xz(t), dd = A.dir(t), n(-dd.y, dd.x);
                float half[2] = { 0.0f, 0.0f };
                for (int sd = 0; sd < 2; ++sd) {
                    const float sg = sd ? -1.0f : 1.0f;
                    float s = 0.0f;
                    for (; s < hw * 3.0f + 6.0f; s += 0.05f) {
                        const glm::vec2 p = c + n * (sg * s);
                        if (highway::distance(p.x, p.y) > kPaved) break;
                    }
                    half[sd] = s;
                }
                const float w = half[0] + half[1];
                a.dwidth_abs = (std::max)(a.dwidth_abs, std::abs(w - 2.0f * hw));
                if (w_prev >= 0.0f) {
                    const float dw = std::abs(w - w_prev);
                    if (dw > a.dwidth) { a.dwidth = dw; if (dw > L.max_dwidth) a.worst_at = t; }
                }
                w_prev = w;
            }
            // ---- the surface: the cross fall edge to edge, and steps along the edges and the axis
            {
                const float eo = 0.85f * hw;
                float cprev = 0.0f, cmax = -1e9f, cmin = 1e9f;
                bool first = true;
                std::vector<float> hl, hr, hc;
                for (float t = t_edge; t <= len; t += 0.5f) {
                    const glm::vec2 c = A.xz(t), dd = A.dir(t), n(-dd.y, dd.x);
                    const glm::vec2 pl = c + n * eo, pr = c - n * eo;
                    const float a_l = surface(pl.x, pl.y, wl), a_r = surface(pr.x, pr.y, wl), a_c = surface(c.x, c.y, wl);
                    hl.push_back(a_l); hr.push_back(a_r); hc.push_back(a_c);
                    if (t < t_clear) continue;          // (in the mouth the cross fall is the road it meets: its grade)
                    const float cf = (a_l - a_r) / (2.0f * eo);
                    cmax = (std::max)(cmax, cf); cmin = (std::min)(cmin, cf);
                    if (!first) {
                        const float tw = std::abs(cf - cprev) / 0.5f;
                        if (tw > a.twist) { a.twist = tw; if (tw > L.max_twist) a.worst_at = t; }
                    }
                    cprev = cf; first = false;
                }
                if (cmax > 0.0f && cmin < 0.0f) a.flip = (std::min)(cmax, -cmin);
                for (const std::vector<float>* hv : { &hl, &hr, &hc }) {
                    const std::vector<float>& h = *hv;
                    for (size_t i = 1; i + 1 < h.size(); ++i) {
                        const float s2 = std::abs(h[i + 1] - 2.0f * h[i] + h[i - 1]);
                        if (s2 > a.step) { a.step = s2; if (s2 > L.max_step) a.worst_at = t_edge + 0.5f * float(i); }
                    }
                }
            }
            // ---- THE EXIT STANDARD: a slip lane's taper and length; a destination for an arm that leaves a through road
            if (ramp && !parent.empty() && !highway::line_is_ramp(highway::road_line(parent))) {
                std::vector<glm::vec2> rp, pp;
                for (const glm::vec3& p : *pts) rp.push_back(glm::vec2(p.x, p.z));
                for (const glm::vec3& p : *highway::road_points(parent)) pp.push_back(glm::vec2(p.x, p.z));
                const ramp_taper::Road PR{ &pp, kPaved * pk, pk };
                a.slip = pf.d + hw >= kPaved * pk + 1.0f;          // (else a lane OF that road: the two that become the south highway)
                if (a.slip) {
                    a.taper = ramp_taper::find_end(rp, e == 1, hw, { PR }).on;
                    for (float t = 0.0f; t <= A.len(); t += 1.0f) { if (foot_on(*highway::road_points(parent), A.xz(t)).d - hw - kPaved * pk >= ramp_taper::kBeside) break; a.lane = t; }
                    // (the road its lane lies on, along the lane: a lane turns with its road)
                    {
                        const std::vector<glm::vec3>& PP = *highway::road_points(parent);
                        const Poly Q = make_poly(PP, false);
                        const float s0 = foot_on(PP, A.xz(0.0f)).s, s1 = foot_on(PP, A.xz(a.lane)).s;
                        for (float u = (std::min)(s0, s1); u <= (std::max)(s0, s1); u += 2.0f) {
                            if (u - 8.0f < 0.0f || u + 8.0f > Q.len()) continue;
                            a.lane_parent_r = (std::min)(a.lane_parent_r, radius3(Q.xz(u - 8.0f), Q.xz(u), Q.xz(u + 8.0f)));
                        }
                    }
                }
            }
            if (!parent.empty() && a.at_start && a.kind != Kind::kRamp && !dests.empty() && parent.rfind("track/", 0) != 0) {
                a.signed_for = 0;
                for (const std::string& dr : dest_road) if (dr == id) a.signed_for = 1;
            }
            // ---- the limits for this arm (by what it meets and what it is)
            if (!parent.empty() && pk < 0.9f) L.min_parent_r *= 0.4f;            // (a lane bends tighter: its mouths are laid to it)
            if (id.rfind("track/", 0) == 0 || parent.rfind("track/", 0) == 0) {  // (the race track's own lines: its pit lane and paddock road)
                L.min_parent_r = 0.0f;
                if (a.kind == Kind::kRamp) L.min_radius = 15.0f;
            }
            if (a.kind == Kind::kEnd && k < 0.45f) { L.max_twist = limits(Kind::kLane).max_twist; L.max_step = limits(Kind::kLane).max_step; }
            // ---- the breaches
            char b[200];
            auto breach = [&](bool bad, const char* fmt, double v, double lim) { if (bad) { std::snprintf(b, sizeof b, fmt, v, lim); a.breaches.push_back(b); } };
            // (a side road, a dirt road, a lane that begins on another road needs its junction record - kSideMouth, kDirtMouth,
            //  kLane: highway.h. Without one the mouth is the field's raw union of two lines, read bilinearly between texels of
            //  two roads - the paving's edge wanders and narrows ("morphing"), no rounded corners, the edge line runs on
            //  across the mouth: the tower's and the hospital's T until 2026-12-11)
            if (!parent.empty() && a.kind != Kind::kRamp && a.at_start) {
                bool rec = false;
                for (const Junction& J : jns) if (J.on && J.line == li && (J.kind == Junction::kSideMouth || J.kind == Junction::kDirtMouth || J.kind == Junction::kLane)) rec = true;
                if (!rec) a.breaches.push_back("no junction record (the paving is the field's raw union of two roads)");
                for (const Junction& J : jns) if (J.on && J.line == li && (J.kind == Junction::kSideMouth || J.kind == Junction::kDirtMouth || J.kind == Junction::kLane) && solid_across(J)) { a.solid_across = true; a.breaches.push_back("a solid line of home.paint runs across its mouth (a ramp's edge line: engine/road_paint.cpp breaks it there)"); }
            }
            breach(L.min_angle > 0.0f && a.angle < L.min_angle, "meets at %.0f deg (>= %.0f)", a.angle, L.min_angle);
            breach(a.r_min < L.min_radius, "bends at %.1f m radius (>= %.0f)", a.r_min, L.min_radius);
            breach(a.straight < L.min_straight, "straight %.1f m from the edge (>= %.0f)", a.straight, L.min_straight);
            breach(a.dwidth > L.max_dwidth, "width changes %.2f m/m (<= %.2f)", a.dwidth, L.max_dwidth);
            breach(a.dwidth_abs > L.max_dwidth_abs, "width off by %.2f m (<= %.2f)", a.dwidth_abs, L.max_dwidth_abs);
            breach(a.twist > L.max_twist, "cross fall changes %.3f /m (<= %.3f)", a.twist, L.max_twist);
            breach(a.flip > L.max_flip, "cross fall flips by %.3f (<= %.3f)", a.flip, L.max_flip);
            breach(a.step > L.max_step, "edge step %.3f m (<= %.3f)", a.step, L.max_step);
            breach(a.parent_r < L.min_parent_r, "the road it meets bends at %.0f m (>= %.0f)", a.parent_r, L.min_parent_r);
            if (a.slip && !a.taper) a.breaches.push_back("a slip lane that begins or ends square (no taper: engine/ramp_taper.h)");
            breach(a.slip && a.lane < L.min_lane, "a slip lane %.0f m long, taper included (>= %.0f)", a.lane, L.min_lane);
            breach(a.slip && a.lane_parent_r < kLaneRoadR, "the road its lane lies on bends at %.0f m along the lane (>= %.0f)", a.lane_parent_r, kLaneRoadR);
            if (a.signed_for == 0) a.breaches.push_back("no destination of home.signs is reached by it (no direction board before it, no fingerpost at it)");
            for (const Known& kn : known()) if (kn.road == a.road && kn.at_start == a.at_start && !a.breaches.empty()) { a.known = kn.why; a.known_breaches.swap(a.breaches); }
            out.push_back(std::move(a));
        }
    }
    // ---- the models' mouths (no line: only their way against the road they meet)
    for (const Junction& J : jns) {
        if (!J.on || (J.kind != Junction::kMouth && J.kind != Junction::kGap)) continue;
        Arm a;
        a.kind = Kind::kMouth; a.at = J.j; a.way = J.w;
        a.road = J.kind == Junction::kGap ? "(a model's way in: kGap)" : J.tag == Junction::kTagLaunch ? "(the launch site's mouth)" : "(the airfield's mouth)";
        float best = 1e30f;
        for (const std::string& oid : ids) {
            const std::vector<glm::vec3>* op = highway::road_points(oid);
            if (!op) continue;
            const Foot f = foot_on(*op, J.j);
            if (f.d < best) { best = f.d; a.parent = oid; a.angle = std::acos(std::clamp(std::abs(glm::dot(J.w, f.t)), 0.0f, 1.0f)) * kDeg; a.parent_r = parent_radius(*op, f.s); }
        }
        const Limits& L = limits(a.kind);
        char b[200];
        if (a.angle < L.min_angle) { std::snprintf(b, sizeof b, "meets at %.0f deg (>= %.0f)", double(a.angle), double(L.min_angle)); a.breaches.push_back(b); }
        if (a.parent_r < L.min_parent_r) { std::snprintf(b, sizeof b, "the road it meets bends at %.0f m (>= %.0f)", double(a.parent_r), double(L.min_parent_r)); a.breaches.push_back(b); }
        if (!dests.empty()) {
            a.signed_for = 0;
            for (const glm::vec2& d : dests) if (glm::distance(d, J.j) < 80.0f) a.signed_for = 1;
            if (a.signed_for == 0) a.breaches.push_back("no destination of home.signs within 80 m of it (no direction board before it, no fingerpost at it)");
        }
        out.push_back(std::move(a));
    }
    return out;
}

std::string describe(const Arm& a) {
    char buf[512];
    std::snprintf(buf, sizeof buf, "%-5s %-24s %-5s on %-16s at (%7.1f, %7.1f) way (%5.2f, %5.2f)  angle %4.0f  r_min %6.1f  straight %5.1f  dw %.2f/%.2f  twist %.3f  flip %.3f  step %.3f  parent_r %6.0f  worst at %.0f m",
                  kind_name(a.kind), a.road.c_str(), a.at_start ? "start" : "end", a.parent.empty() ? "(plot)" : a.parent.c_str(), double(a.at.x), double(a.at.y), double(a.way.x), double(a.way.y),
                  double(a.angle), double((std::min)(a.r_min, 99999.0f)), double(a.straight), double(a.dwidth), double(a.dwidth_abs), double(a.twist), double(a.flip), double(a.step), double((std::min)(a.parent_r, 99999.0f)), double(a.worst_at));
    std::string s = buf;
    if (a.slip) { std::snprintf(buf, sizeof buf, "  slip lane %.0f m%s", double(a.lane), a.taper ? ", taper" : ", NO taper"); s += buf; }
    if (a.signed_for >= 0) s += a.signed_for ? "  signed" : "  NOT signed";
    if (!a.breaches.empty()) {
        s += "\n      BAD:";
        for (const std::string& b : a.breaches) s += " " + b + ";";
    }
    if (!a.known.empty()) {
        s += "\n      KNOWN:";
        for (const std::string& b : a.known_breaches) s += " " + b + ";";
        s += " - " + a.known;
    }
    return s;
}

}  // namespace vibe::highway::junction_check
