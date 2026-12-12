#include "engine/highway.h"
#include "engine/highway_roadnet.h"
#include "engine/bridge_deck.h"
#include "engine/road_profile.h"

#include "engine/terrain.h"
#include "engine/airfield.h"      // (the airfield's mouth on the coast road: kGateX, kGateZ)
#include "engine/road_surface.h"   // (a dirt road's apron: on_dirt)
#include "engine/quarry.h"        // (the quarry's yard: its gate and level - build_quarry_road)
#include "engine/race_track.h"    // (the dirt race track's loop and access road - build_tracks)
#include "engine/cut_track.h"     // (the hill track: its plan, heights and cross-section - build_hill_track, ground_but)
#include "engine/residential.h"   // (Shoreside's road: where it leaves, its way down, its gate)
#include "engine/power_station.h" // (the power station's road: where it leaves the course, its way round the bay, its gate - build_power_road)
#include "engine/works_depot.h"   // (the road works depot's road: where it leaves, its gate)
#include "engine/place_package.h"   // (the place packages' roads: build_package_roads)
#include "engine/place_roads.h"
#include "engine/resource.h"
#include "engine/log.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <chrono>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <type_traits>
#include <mutex>
#include <unordered_map>

#undef min
#undef max

namespace vibe::highway {

namespace {

struct Line {
    std::vector<glm::vec3> p;      // centre line, y = surface height
    std::vector<float>     s;      // metres along, per point
    float                  k = 1.0f;   // its width against a highway's (highway.h add_line)
    // A FLYOVER (2026-11-30): piece i is carried OVER THE LAND on a bridge (an interchange's ramp over another
    // road). Such a piece is no road in the ground: the searches below (nearest, the baked field) do not see
    // it, so whatever road runs under it keeps its shelf, its asphalt and its markings. What drives on it asks
    // for its deck by name (deck_of).
    std::vector<uint8_t>   fly;
    // A RAMP (2026-11-30, the interchange's): its SURFACE IS A MESH from end to end - a sheet of asphalt with
    // its own lines where it is on the ground (`sheet`, Span::kind 3), a deck where it flies. In the ground it
    // is a SHELF ONLY - level gravel, never asphalt or paint - and has no sign of its own (bake_field). (Tried and
    // dropped: its own signed distance - bands of asphalt in every gore; texels at a change of sign written "far" -
    // the shelf went from under the sheets.) And it YIELDS: within kMainFirst metres of a road that is
    // not a ramp, that road has the texel (and `nearest`'s answer) - so the road's own shelf, asphalt and paint
    // are untouched where a ramp leaves or joins it. Why: the field holds one road per 4 m texel and is read
    // bilinearly; two roads that come near each other smeared into one another (paint in chevrons, asphalt in
    // stair steps, seen at every fork of the interchange).
    bool                   ramp = false;
    // The line BEGINS SQUARE (the south highway, which begins between two ramps): nothing before its first point
    // is its. Without this a line's end is round, and past it the two sides' signed distances meet along the
    // line's own extension - the shader read a road's middle there: a zigzag band of asphalt with centre dashes
    // ran on from the highway's end through the gore.
    bool                   square0 = false;
    // Written into the field with its sign turned (bake_field): the south highway, so that the side of it the
    // ramps lie on has the sign that side of the course has. (The shader's blend between two texels of opposite
    // signs passes through zero and reads as a road's middle: between the highway's east side and a ramp's shelf
    // beside it that drew a band of asphalt.)
    bool                   flip = false;
    std::vector<uint8_t>   sheet;
};
// (8.5 m: a road's own shelf, level to 8 m, and no more. At 12 the ramp left the land between 8 and 12 m to the
//  road, whose cut has ended by there: a hillside stood through the ramp where it ran 10 m beside the south highway.)
constexpr float kMainFirst = 8.5f;


std::vector<Line> g_lines;
// Segments by 64 m cell: every cell a segment comes within kGridReach of. Value: line << 20 | segment.
constexpr float kCell = 64.0f, kGridReach = 66.0f;
std::unordered_map<uint64_t, std::vector<uint32_t>> g_grid;
std::atomic<bool> g_ready{false};
std::mutex g_build_mutex;
// kind: 0 a bridge over water; 1 a flyover; 2 a SLIP LANE - a ramp where it runs beside a road, on that road's
// own level shoulder: a sheet of asphalt laid there (bridges.cpp), not a road in the ground (the field holds one
// road per 4 m texel: two side by side came out as stair-stepped edges and tangled paint); 3 a COVER - the same
// sheet over a ramp that IS in the ground, for the metres where it parts from the road and the field is still
// unsure whose texels are whose. land: not a road in the ground (kinds 1, 2).
struct Span { uint32_t li; float a, b; bool land = false; int kind = 0; };      // (land: a flyover, not a bridge over water)
std::vector<Span> g_fly_spans;    // the flyovers the interchange asks for (build_interchange): added to g_spans when those are made
glm::vec4 g_ramp_box{ 1e9f, 1e9f, -1e9f, -1e9f };     // round all the ramps, 80 m wider (ramp_dist)
std::vector<Span> g_spans;        // bridges: line li from a to b (that line's Line::s)
bool in_span(uint32_t li, float s) { for (const Span& b : g_spans) if (b.kind != 3 && b.li == li && s >= b.a && s <= b.b) return true; return false; }
// THE ENDS OF A BRIDGE (2026-12-05; engine/bridge_deck.h - the owner's "weird bump" at the station's bridge, the land
// in the castle lane at its bridge): the field says "no road" only bridge_deck::kShelfIn metres inside a bridge over
// water (the shelf's fade lies under the deck), and the deck answers for its overrun onto the land. Kinds 1 / 2 as before.
// VIBE_OLD_BRIDGE_ENDS=1: as before 2026-12-05 (the field's "far" and the deck both from the span's very end).
bool old_bridge_ends() { static const bool o = std::getenv("VIBE_OLD_BRIDGE_ENDS") != nullptr; return o; }
bool in_span_far(uint32_t li, float s) { for (const Span& b : g_spans) if (b.li == li && bridge_deck::field_far(b.a, b.b, b.kind, s, old_bridge_ends())) return true; return false; }
bool in_deck(uint32_t li, float s) { for (const Span& b : g_spans) if (b.li == li && bridge_deck::on_deck(b.a, b.b, b.kind, s, old_bridge_ends())) return true; return false; }
// WHERE A ROAD GOES UP ONTO ITS FLYOVER IT ENDS SQUARE (2026-12-12, terr3; bridge_deck::square_end). The flyover's own
// segments are not in the ground (Line::fly), so the last segment before it answered for everything round its end
// point: a round end, 64 m of it - and all of it "far" (the end point is the span's first metre). A ramp has a texel
// where no road is within kMainFirst: so round the foot of a flyover the ramp held the land with "no road" - inside
// that round patch the ground was the natural land, outside it the cut or fill of the road beside it. Under R3's deck
// beside the south highway (z 1689 - 1696) that was a rock step of 2.3 m across and 4.2 m along the highway's cut,
// in a half circle ("the rock step under the flyover"). Now a segment does not answer beyond its end where its
// flyover begins: the land there is the next road's, or nobody's - and the shelf ends ACROSS the road at the span's
// end, where the deck's abutment stands (bridges.cpp). `u`: the place along segment i of line li, 0 .. 1 on it.
// VIBE_OLD_BRIDGE_ENDS=1: as before.
bool past_flyover_end(const Line& L, uint32_t li, uint32_t i, float u) {
    if (L.fly.empty() || (u >= 0.0f && u <= 1.0f) || old_bridge_ends()) return false;
    const bool up = u > 1.0f;
    if (up ? !(size_t(i) + 2 < L.p.size() && L.fly[i + 1]) : !(i > 0 && L.fly[i - 1])) return false;
    const float s = L.s[up ? i + 1 : i];
    for (const Span& b : g_spans) if (b.li == li && bridge_deck::square_end(b.a, b.b, b.kind, s)) return true;
    return false;
}
int   g_junction = -1;             // index into g_lines[0] where the spur leaves
glm::vec4 g_tightest(0.0f);        // the tightest bend of the coast road: where (xyz), its radius (w)

uint64_t cell_key(int cx, int cz) { return (uint64_t(uint32_t(cx)) << 32) | uint32_t(cz); }

void index_line(uint32_t li) {
    const Line& L = g_lines[li];
    for (size_t i = 0; i + 1 < L.p.size(); ++i) {
        const glm::vec2 a(L.p[i].x, L.p[i].z), b(L.p[i + 1].x, L.p[i + 1].z);
        const int x0 = int(std::floor((std::min(a.x, b.x) - kGridReach) / kCell)), x1 = int(std::floor((std::max(a.x, b.x) + kGridReach) / kCell));
        const int z0 = int(std::floor((std::min(a.y, b.y) - kGridReach) / kCell)), z1 = int(std::floor((std::max(a.y, b.y) + kGridReach) / kCell));
        for (int cz = z0; cz <= z1; ++cz)
            for (int cx = x0; cx <= x1; ++cx) g_grid[cell_key(cx, cz)].push_back((li << 20) | uint32_t(i));
    }
}

float sstep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// One segment's answer for q: squared distance, and where on it.
struct Hit { float d2 = 1e30f; float t = 0.0f; uint32_t li = 0, i = 0; };
void test_segment(const glm::vec2 q, uint32_t li, uint32_t i, Hit& best) {
    const Line& L = g_lines[li];
    if (!L.fly.empty() && L.fly[i]) return;                     // (a flyover is not a road in the ground: Line::fly)
    const glm::vec2 a(L.p[i].x, L.p[i].z), ab = glm::vec2(L.p[i + 1].x, L.p[i + 1].z) - a;
    if (L.square0) { const glm::vec2 p0(L.p[0].x, L.p[0].z), p1(L.p[1].x, L.p[1].z); if (glm::dot(q - p0, p1 - p0) < 0.0f) return; }      // (behind its first point: no segment of it - the second's end would be a round end again)
    const float u = glm::dot(q - a, ab) / std::max(glm::dot(ab, ab), 1e-6f);
    if (past_flyover_end(L, li, i, u)) return;                  // (beyond its end at a flyover's foot: no round end)
    const float t = std::clamp(u, 0.0f, 1.0f);
    const glm::vec2 dv = q - (a + ab * t);
    const float d2 = glm::dot(dv, dv) / (L.k * L.k);            // (in the road's own measure: highway.h nearest)
    if (d2 < best.d2) { best.d2 = d2; best.t = t; best.li = li; best.i = i; }
}
void resolve(const std::vector<Line>& lines, const glm::vec2 q, const Hit& b, float& d, float& h, float& s) {
    const Line& L = lines[b.li];
    const glm::vec3 pa = L.p[b.i], pb = L.p[b.i + 1];
    const glm::vec2 ab(pb.x - pa.x, pb.z - pa.z), rel(q.x - pa.x, q.y - pa.z);
    const float side = ab.x * rel.y - ab.y * rel.x;
    d = std::sqrt(b.d2) * (side < 0.0f ? -1.0f : 1.0f);
    h = glm::mix(pa.y, pb.y, b.t);
    s = glm::mix(L.s[b.i], L.s[b.i + 1], b.t);
}

// ROADS BY NAME (2026-12-09). A road used to be known by its line's number in a variable of its own (g_depot_road ..):
// whoever drives it - the repair teams, the beach's guests, the lorries - asked a function named after it. Now every
// road has a stable id, `<place>/<road>` for a place package's (its roads file), a plain word for the level's own
// (`course`, `south`, `tower`, `hospital`), and is asked for by it: highway::road_line(id). A line's number is an
// accident of the order roads are built in; the id is not.
struct NamedRoad { std::string id; int line; };
std::vector<NamedRoad> g_named;
void name_road(const std::string& id, int line) {
    for (NamedRoad& n : g_named) if (n.id == id) { n.line = line; return; }
    g_named.push_back({ id, line });
}
// A line's points and metres as one number (millimetres, FNV-1a): two builds made the same road when this is the same.
uint64_t print_of(const Line& L) {
    uint64_t h = 1469598103934665603ull;
    auto put = [&](float v) { const int32_t q = int32_t(std::lround(double(v) * 1000.0)); for (int k = 0; k < 4; ++k) { h ^= uint64_t((q >> (8 * k)) & 0xff); h *= 1099511628211ull; } };
    for (size_t i = 0; i < L.p.size(); ++i) { put(L.p[i].x); put(L.p[i].y); put(L.p[i].z); put(i < L.s.size() ? L.s[i] : 0.0f); }
    put(L.k);
    return h;
}
void finish_line(Line& L, float s0) {
    L.s.resize(L.p.size());
    float s = s0;
    for (size_t i = 0; i < L.p.size(); ++i) {
        if (i) s += glm::distance(glm::vec2(L.p[i].x, L.p[i].z), glm::vec2(L.p[i - 1].x, L.p[i - 1].z));
        L.s[i] = s;
    }
}

// A running mean over +-r points, `passes` times (the ends keep their place).
template <typename T>
void smooth(std::vector<T>& v, int r, int passes) {
    const int n = int(v.size());
    if (n < 3) return;
    std::vector<T> tmp(v.size());
    for (int p = 0; p < passes; ++p) {
        for (int i = 0; i < n; ++i) {
            const int rr = std::min({ r, i, n - 1 - i });          // (the window shrinks toward the ends)
            T acc = v[size_t(i)];
            for (int k = 1; k <= rr; ++k) acc += v[size_t(i - k)] + v[size_t(i + k)];
            tmp[size_t(i)] = acc / float(2 * rr + 1);
        }
        v.swap(tmp);
    }
}

// A DRAWN ROAD'S PLAN (2026-12-11, the junctions round): a smooth curve through its points, about `step` metres a
// point. A Catmull-Rom curve - except that the first `n_square` points are the road's SQUARE stretch off the road it
// leaves: there the curve's way is `out` (the square's own way), so the stretch between them is a straight line and
// the bend after the last of them begins ON that line, tangent to it. (As a plain Catmull-Rom the way at the last
// square point was the chord to the first `via`: the "square" stretch was a bend already, a kink at the mouth and an
// S where the via lay to the side - the mall's and Shoreside's mouths.) Every point keeps its tangent's length, so
// the curve is as round as before beyond the square stretch.
std::vector<glm::vec2> curve_through(const std::vector<glm::vec2>& c, size_t n_square, glm::vec2 out, float step) {
    std::vector<glm::vec2> pl;
    if (c.size() < 2) return c;
    auto C = [&](long i) { return c[size_t(std::clamp(i, 0L, long(c.size()) - 1))]; };
    auto tan_at = [&](long i) {
        const glm::vec2 m = 0.5f * (C(i + 1) - C(i - 1));
        return size_t(i) < n_square ? out * glm::length(m) : m;
    };
    for (long i = 0; i + 1 < long(c.size()); ++i) {
        const glm::vec2 p1 = C(i), p2 = C(i + 1), m1 = tan_at(i), m2 = tan_at(i + 1);
        const int n = std::max(1, int(std::ceil(glm::distance(p1, p2) / step)));
        for (int k = 0; k < n; ++k) {
            const float t = float(k) / float(n), t2 = t * t, t3 = t2 * t;
            pl.push_back((2.0f * t3 - 3.0f * t2 + 1.0f) * p1 + (t3 - 2.0f * t2 + t) * m1 + (-2.0f * t3 + 3.0f * t2) * p2 + (t3 - t2) * m2);
        }
    }
    pl.push_back(c.back());
    return pl;
}

// Points `step` apart along a polyline.
std::vector<glm::vec2> resample(const std::vector<glm::vec2>& in, float step) {
    std::vector<glm::vec2> out;
    if (in.size() < 2) return out;
    out.push_back(in[0]);
    float carry = 0.0f;
    for (size_t i = 0; i + 1 < in.size(); ++i) {
        const glm::vec2 a = in[i], b = in[i + 1];
        const float len = glm::distance(a, b);
        float t = step - carry;
        while (t <= len) { out.push_back(glm::mix(a, b, t / std::max(len, 1e-6f))); t += step; }
        carry = len - (t - step);
    }
    return out;
}

// (not used by the course: kept for coast roads elsewhere)
// The shoreline's contour, traced from `start` one way (dir = +1 / -1) in 25 m steps.
std::vector<glm::vec2> trace(glm::vec2 start, float v0, float dir, int max_steps, float max_range) {
    auto V = [](glm::vec2 p) { return world_continent_home(p.x, p.y); };
    auto grad = [&](glm::vec2 p) {
        const float e = 8.0f;
        return glm::vec2(V(p + glm::vec2(e, 0.0f)) - V(p - glm::vec2(e, 0.0f)), V(p + glm::vec2(0.0f, e)) - V(p - glm::vec2(0.0f, e))) / (2.0f * e);
    };
    std::vector<glm::vec2> out;
    glm::vec2 p = start;
    for (int n = 0; n < max_steps; ++n) {
        glm::vec2 g = grad(p);
        float g2 = glm::dot(g, g);
        if (g2 < 1e-16f) break;
        p += dir * glm::vec2(-g.y, g.x) / std::sqrt(g2) * 25.0f;
        for (int k = 0; k < 2; ++k) {                              // back onto the contour
            g = grad(p); g2 = glm::dot(g, g);
            if (g2 < 1e-16f) break;
            const glm::vec2 corr = (V(p) - v0) * g / g2;
            const float cl = glm::length(corr);
            p -= cl > 20.0f ? corr * (20.0f / cl) : corr;
        }
        if (glm::distance(p, start) > max_range) break;
        if (std::max(std::abs(p.x), std::abs(p.y)) < 1150.0f) break;          // (not into the home tile: its ground is a bake)
        out.push_back(p);
    }
    return out;
}

// A closed curve's values smoothed (running mean over +-r, `passes` times), cyclically.
template <typename T>
void smooth_loop(std::vector<T>& v, int r, int passes) {
    const int n = int(v.size());
    if (n < 2 * r + 2) return;
    std::vector<T> tmp(v.size());
    for (int p = 0; p < passes; ++p) {
        for (int i = 0; i < n; ++i) {
            T acc = v[size_t(i)];
            for (int k = 1; k <= r; ++k) acc += v[size_t((i - k + n) % n)] + v[size_t((i + k) % n)];
            tmp[size_t(i)] = acc / float(2 * r + 1);
        }
        v.swap(tmp);
    }
}
// Points `step` apart round a closed polyline (the last joins the first).
std::vector<glm::vec2> resample_loop(const std::vector<glm::vec2>& in, float step) {
    std::vector<glm::vec2> closed = in;
    closed.push_back(in.front());
    float len = 0.0f;
    for (size_t i = 0; i + 1 < closed.size(); ++i) len += glm::distance(closed[i], closed[i + 1]);
    const int n = std::max(8, int(std::round(len / step)));
    std::vector<glm::vec2> out = resample(closed, len / float(n));
    while (int(out.size()) > n) out.pop_back();                    // (the closing point is the first again)
    return out;
}
// A smooth number 0..1 of a place along the road (value noise of the metres along it):
// the same every run.
// THE CASTLE LANE: one lane of asphalt from the coast road to the castle, along the river.
// It leaves the highway south of the river's mouth (the far side of the bridge from the
// service station), turns inland and follows the south bank upstream; after some 1.4 km it
// crosses to the north bank and follows that to the valley below the castle's stone bridge,
// where it climbs the knoll east of the bridge's end to a car park (rocket.cpp
// place_castle_parking). Its line is FOUND from the river's own course (terrain.h
// world_river_course): at every 8 m of the river, the place on the chosen bank where the
// natural ground first stands 5 m over the water, and a few metres back from there - so it
// runs on the bank's shoulder with the least earthwork, the river side filled (rocks are
// stacked against that fill where the bank is steep: bridges.cpp place_lane_rocks).
// Inside the home tile the shelf is cut into the baked heights as well (world.cpp).
constexpr float kLaneWidth = 2.0f / kPaved;         // 4 m of asphalt
constexpr float kLaneS0 = 20000.0f;                 // its metres start here (apart from the course's)
const glm::vec2 kLaneEnd(127.0f, 334.0f);           // where it ends: the gate in the car park's east side (terrain.h kCastlePark*)
glm::vec3 g_lane_end(0.0f), g_lane_end_dir(0.0f);
Junction g_jn;                                       // where it leaves the highway (highway.h)
float g_south_len = 0.0f;                             // the south highway (build_south_highway): its length, and lowest / highest / steepest / line
glm::vec4 g_south_info{0.0f};
int g_far_plain = -1;                                // far_is_plain's answer (-1: not asked since the junctions were made)
std::vector<Junction> g_jns;                         // every junction: the lane's, the airfield's mouth (build)

void build_castle_lane(float wl) {
    const glm::vec2* R = nullptr;
    const int nr = world_river_course(R);
    if (nr < 8 || g_lines.empty() || std::getenv("VIBE_NO_LANE")) return;
    auto Hn = [&](glm::vec2 p) { return world_ground_height_natural(p.x, p.y, wl, 9); };
    // ---- the river from near its mouth upstream: a station every 8 m - the channel's middle,
    //      and the way upstream there
    struct RS { glm::vec2 c, t; };
    std::vector<RS> rs;
    {
        int i0 = nr - 1;
        while (i0 > 0 && R[i0].x > 1610.0f) --i0;
        std::vector<glm::vec2> up;
        for (int i = i0; i >= 0; --i) up.push_back(R[i]);
        std::vector<glm::vec2> p = resample(up, 8.0f);
        std::vector<glm::vec2> q = p;
        smooth(q, 5, 2);                                    // (the course has corners; a bank does not)
        for (size_t i = 0; i < p.size(); ++i) {
            const glm::vec2 a = q[i ? i - 1 : 0], b = q[std::min(i + 1, q.size() - 1)];
            glm::vec2 c = q[i];
            for (int k = 0; k < 3; ++k) c = q[i] - world_river_wander(c);
            rs.push_back({ c, glm::normalize(b - a) });
        }
    }
    // Where on a bank the road goes: `side` +1 = left of the way upstream (the south bank of
    // the lower river), -1 = right. Metres from the channel's middle.
    auto bank = [&](const RS& s, float side) {
        const glm::vec2 n(s.t.y * side, -s.t.x * side);
        float r = 22.0f;                                    // (low flat land: not far from the water)
        for (float q = 13.0f; q <= 56.0f; q += 1.0f) if (Hn(s.c + n * q) >= wl + 5.0f) { r = q; break; }
        return std::clamp(r + 3.5f, 17.0f, 52.0f);
    };
    auto section = [&](size_t i0, size_t i1, float side, std::vector<glm::vec2>& out) {
        std::vector<float> off;
        for (size_t i = i0; i <= i1 && i < rs.size(); ++i) off.push_back(bank(rs[i], side));
        smooth(off, 6, 3);
        for (size_t k = 0; k < off.size(); ++k) {
            const RS& s = rs[i0 + k];
            const glm::vec2 n(s.t.y * side, -s.t.x * side);
            glm::vec2 p = s.c + n * off[k];
            // (the smoothing may have carried it out over the water where the channel widens
            //  or the bank steps back: away from the river until it stands on dry ground with
            //  dry ground beside it)
            for (int it = 0; it < 24 && (Hn(p) < wl + 4.5f || Hn(p - n * 4.0f) < wl + 1.2f); ++it) p += n * 2.0f;
            out.push_back(p);
        }
        smooth(out, 2, 2);
    };
    const size_t kB0 = 7, kCross0 = 154, kCross1 = 161;     // stations: 8 m each from x = 1600
    if (rs.size() < kCross1 + 30) return;
    size_t kEnd = kCross1;                                  // the last station on the bank: where the valley to the knoll opens
    while (kEnd + 1 < rs.size() && rs[kEnd].c.x > 258.0f) ++kEnd;
    // ---- the plan ----
    // From the highway: straight off it, to the west.
    const Line& H = g_lines[0];
    size_t jn = 0; { float best = 1e30f; const glm::vec2 jt(1671.0f, 692.0f);
        for (size_t i = 0; i < H.p.size(); ++i) { const glm::vec2 d = glm::vec2(H.p[i].x, H.p[i].z) - jt; if (glm::dot(d, d) < best) { best = glm::dot(d, d); jn = i; } } }
    const glm::vec2 j0(H.p[jn].x, H.p[jn].z);
    glm::vec2 hd = glm::normalize(glm::vec2(H.p[std::min(jn + 1, H.p.size() - 1)].x, H.p[std::min(jn + 1, H.p.size() - 1)].z) - glm::vec2(H.p[jn ? jn - 1 : 0].x, H.p[jn ? jn - 1 : 0].z));
    glm::vec2 west(hd.y, -hd.x); if (west.x > 0.0f) west = -west;
    std::vector<glm::vec2> plan;
    std::vector<uint8_t> fixed;
    auto put = [&](glm::vec2 p, bool fx) { plan.push_back(p); fixed.push_back(fx ? 1 : 0); };
    // (straight for 56 m: the junction is worked out from a record that takes the lane as a
    //  straight line for its first 48 m - highway.h Junction)
    for (float d : { 0.0f, 8.0f, 16.0f, 24.0f, 32.0f, 40.0f, 48.0f, 56.0f }) put(j0 + west * d, true);
    std::vector<glm::vec2> sec;
    section(kB0, kCross0, 1.0f, sec);
    {   // (from the junction round to the bank: a quarter bend)
        const glm::vec2 a = plan.back(), b = sec.front();
        const glm::vec2 mid = 0.5f * (a + b) + west * (0.18f * glm::distance(a, b));
        for (float t : { 0.25f, 0.5f, 0.75f }) put((1.0f - t) * (1.0f - t) * a + 2.0f * t * (1.0f - t) * mid + t * t * b, false);
    }
    for (const glm::vec2& p : sec) put(p, false);
    // The crossing: straight over, from the south bank to the north.
    sec.clear();
    section(kCross1, kEnd, -1.0f, sec);
    const size_t span_a = plan.size() - 1;
    {
        const glm::vec2 a = plan.back(), b = sec.front();
        const int nseg = std::max(2, int(glm::distance(a, b) / 8.0f));
        fixed.back() = 1;
        for (int k = 1; k < nseg; ++k) put(glm::mix(a, b, float(k) / float(nseg)), true);
    }
    const size_t span_b = plan.size();
    for (size_t k = 0; k < sec.size(); ++k) put(sec[k], k == 0);
    // Up the little valley east of the knoll, round its head, and on to the knoll's shoulder.
    for (const glm::vec2& p : { glm::vec2(200.0f, 405.0f), glm::vec2(183.0f, 381.0f), glm::vec2(172.0f, 358.0f), glm::vec2(163.0f, 343.0f), glm::vec2(152.0f, 336.0f) }) put(p, false);
    // (straight for its last 14 m: it meets the gate square)
    put(kLaneEnd + glm::vec2(14.0f, 0.0f), true);
    put(kLaneEnd + glm::vec2(7.0f, 0.0f), true);
    put(kLaneEnd, true);
    (void)span_a; (void)span_b;
    // ---- a road's curves: the free points eased, set out 8 m apart, and relaxed where the
    //      plan turns tighter than a car can follow comfortably
    for (int pass = 0; pass < 4; ++pass) {
        std::vector<glm::vec2> nx = plan;
        for (size_t i = 1; i + 1 < plan.size(); ++i) if (!fixed[i]) nx[i] = 0.25f * plan[i - 1] + 0.5f * plan[i] + 0.25f * plan[i + 1];
        plan.swap(nx);
    }
    std::vector<glm::vec2> pts = resample(plan, 8.0f);
    if (glm::distance(pts.back(), plan.back()) > 1.0f) pts.push_back(plan.back());
    const float kMinRadius = 20.0f;
    const size_t n = pts.size();
    auto radius_at = [&](size_t i) {
        const glm::vec2 a = pts[i - 1], b = pts[i], c = pts[i + 1];
        const float area2 = std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
        return area2 < 1e-6f ? 1e9f : glm::distance(a, b) * glm::distance(b, c) * glm::distance(c, a) / (2.0f * area2);
    };
    for (int it = 0; it < 400; ++it) {
        bool tight = false;
        std::vector<glm::vec2> nx = pts;
        for (size_t i = 4; i + 4 < n; ++i) {
            if (radius_at(i) >= kMinRadius) continue;
            tight = true;
            for (size_t k = std::max<size_t>(i, 11) - 3; k <= std::min(i + 3, n - 4); ++k) nx[k] = glm::mix(pts[k], 0.5f * (pts[k - 1] + pts[k + 1]), 0.5f);      // (the first eight stay: the junction's straight)
        }
        if (!tight) break;
        pts.swap(nx);
    }
    // ---- the surface: the natural ground under the line (never lower than 3.5 m over the
    //      water), with what a road cannot follow smoothed off, no steeper than 13 %. Over
    //      the river it runs straight from bank to bank.
    const size_t m = pts.size();
    std::vector<float> hs(m);
    std::vector<uint8_t> wet(m);
    for (size_t i = 0; i < m; ++i) { const float h = Hn(pts[i]); wet[i] = h < wl + 0.6f; hs[i] = std::max(h, wl + 3.5f); }
    for (size_t i = 0; i < m;) {
        if (!wet[i]) { ++i; continue; }
        size_t j = i; while (j < m && wet[j]) ++j;
        const size_t a = i >= 3 ? i - 3 : 0, b = std::min(j + 2, m - 1);
        for (size_t k = a; k <= b; ++k) hs[k] = glm::mix(hs[a], hs[b], float(k - a) / float(std::max<size_t>(b - a, 1)));
        i = j;
    }
    const float y0 = H.p[jn].y;
    hs[0] = y0;
    smooth(hs, 3, 3);
    {
        const float g = 0.14f * 8.0f;
        std::vector<float> up = hs, dn = hs;
        for (size_t i = 1; i < m; ++i) { up[i] = std::max(up[i], up[i - 1] - g); dn[i] = std::min(dn[i], dn[i - 1] + g); }
        for (size_t i = m - 1; i-- > 0;) { up[i] = std::max(up[i], up[i + 1] - g); dn[i] = std::min(dn[i], dn[i + 1] + g); }
        for (size_t i = 0; i < m; ++i) hs[i] = std::max(0.5f * (up[i] + dn[i]), wl + 3.5f);
    }
    smooth(hs, 2, 2);
    // (it leaves the highway at the highway's own height, and falls away from its crown as the highway's surface does)
    for (size_t i = 0; i < m && i < 8; ++i) {
        const float d = glm::distance(pts[i], j0);
        hs[i] = glm::mix(y0 - cross_fall(std::min(d, kVerge)), hs[i], sstep(6.0f, 40.0f, d));
    }
    // (a landing: the last 8 m before the gate are level - a car does not come into a car park off a ramp. [roads
    //  2026-12-05] And the way up to it no steeper than 12 %: it was mixed to the gate's level over the 14 m before
    //  the landing, and where the lane came up from lower down that was a pitch of 26 % - a step under a wheel 17 m
    //  from the gate, [probe]. Now limits run back from the landing, 12 cm a metre, and the lane keeps within them.)
    {
        std::vector<float> run(m, 0.0f);
        std::vector<bool> fixed(m, false);
        for (size_t i = 0; i < m; ++i) { if (glm::distance(pts[i], pts[m - 1]) < 8.0f) { fixed[i] = true; hs[i] = hs[m - 1]; } if (i + 1 < m) run[i] = glm::distance(pts[i], pts[i + 1]); }
        road_profile::limit_to_fixed(hs, run, fixed, 0.12f);      // (12 %: under the 14 % the lane keeps everywhere, so it changes nothing but the approach)
    }
    Line L;
    L.k = kLaneWidth;
    auto P3 = [&](long i) { const size_t k = size_t(std::clamp(i, 0L, long(m) - 1)); return glm::vec3(pts[k].x, hs[k], pts[k].y); };
    for (long i = 0; i + 1 < long(m); ++i) {
        const glm::vec3 p0 = P3(i - 1), p1 = P3(i), p2 = P3(i + 1), p3 = P3(i + 2);
        for (int k = 0; k < 4; ++k) {
            const float t = float(k) / 4.0f, t2 = t * t, t3 = t2 * t;
            L.p.push_back(0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3));
        }
    }
    L.p.push_back(P3(long(m) - 1));
    finish_line(L, kLaneS0);
    g_lane_end = L.p.back();
    { const glm::vec3 d = L.p.back() - L.p[L.p.size() - 4]; g_lane_end_dir = glm::normalize(glm::vec3(d.x, 0.0f, d.z)); }
    // The junction's record (highway.h): only when the lane's first points are where the plan put them.
    if (m >= 10 && glm::distance(pts[7], j0 + west * 56.0f) < 0.05f && !std::getenv("VIBE_NO_JUNCTION")) {
        g_jn.on = true;
        g_jn.line = int(g_lines.size());
        g_jn.j = j0; g_jn.w = west;
        g_jn.k = kLaneWidth; g_jn.s0 = kLaneS0;
        for (int i = 0; i < 8; ++i) g_jn.hs[i] = hs[size_t(i)];
    }
    name_road("castle_lane", int(g_lines.size()));
    g_lines.push_back(std::move(L));
}

// THE SOUTH HIGHWAY (2026-11-30): a second highway. It leaves the course 730 m after the launch pad,
// where the course turns inland, and runs south along the coast's hills: past the tower's plot
// (terrain.h kTowerRect) 2.7 km on, and 1.5 km further. A side road - two narrow lanes - goes from it
// to the car park's gate.
//
// THE PLAN is found, not drawn: between its fixed points (the course, the plot's gate, the end) the road
// is laid out station by station, 110 m apart, each station free to lie up to 150 m to either side of
// the straight line; of all the ways through, the one that costs least - a way is dear where it climbs
// (by the square of the grade), where it swings from side to side, and very dear in the water or across
// the tower's plot. So it winds round a hill instead of cutting through it. Then as every road here:
// rounded to bends no tighter than the course's, the surface the land's own height smoothed, no steeper
// than 8 %, 3.5 m clear of the water (a bridge is made where it crosses any: build's spans).
// VIBE_NO_SOUTH_HIGHWAY=1: none. The log tells its length, heights and steepest grade.
// ---- THE INTERCHANGE (2026-11-30): where the south highway meets the course. A three-leg directional
// interchange for two two-lane roads - nobody crosses anybody's path on the level:
//
//   R1  course eastbound -> south      a right turn on the ground: leaves the course's south edge 330 m
//                                      before the middle, bends south, becomes the south highway's
//                                      southbound lane;
//   R2  south (northbound) -> course eastbound   a right turn on the ground: leaves the highway's east
//                                      edge, bends east, runs into the course's south edge;
//   R4  south (northbound) -> course westbound   the northbound lane goes straight on, climbs 6.8 m, crosses
//                                      the course on a viaduct, bends west and comes down into the course's
//                                      north edge;
//   R3  course westbound -> south      leaves the course's north edge, climbs, swings south over the course,
//                                      over R2 and over the highway's first metres on one long viaduct, and
//                                      comes down into the highway's west (southbound) edge.
//
// Every ramp is a ROAD OF THIS SYSTEM (half a highway wide: one lane, 5.5 m of asphalt), so its ground, its
// surface and its markings are made as the course's are and fit it: where a ramp leaves or joins a road it
// runs beside that road's own edge at that road's own height, built from the road's own points - the two
// asphalts are one sheet, and the ramp's edge line is the line between the through lane and the lane that
// leaves. Its height elsewhere is the height of the two roads round it, weighed by how near each is.
// What is carried over another road is a flyover (Line::fly, g_fly_spans): a bridge stands there
// (vk_engine/bridges.cpp, no pier in a road), and the road beneath is not disturbed.
// VIBE_NO_INTERCHANGE=1: the ramps are not made (the highway then begins 130 m short of the course).
struct LineAt { glm::vec2 p{0.0f}, t{1.0f, 0.0f}; float h = 0.0f; };
LineAt line_at(const Line& L, float s) {
    LineAt r;
    const size_t n = L.p.size();
    if (n < 2) return r;
    size_t i = size_t(std::upper_bound(L.s.begin(), L.s.end(), s) - L.s.begin());
    i = std::clamp<size_t>(i, 1, n - 1);
    const float f = std::clamp((s - L.s[i - 1]) / std::max(L.s[i] - L.s[i - 1], 1e-4f), 0.0f, 1.0f);
    const glm::vec3 q = glm::mix(L.p[i - 1], L.p[i], f);
    r.p = glm::vec2(q.x, q.z); r.h = q.y;
    r.t = glm::normalize(glm::vec2(L.p[i].x - L.p[i - 1].x, L.p[i].z - L.p[i - 1].z));
    return r;
}
struct LineNear { float d = 1e9f, h = 0.0f, s = 0.0f; };
LineNear line_near(const Line& L, glm::vec2 q) {
    LineNear r; float best = 1e30f;
    for (size_t i = 0; i + 1 < L.p.size(); ++i) {
        const glm::vec2 a(L.p[i].x, L.p[i].z), ab = glm::vec2(L.p[i + 1].x, L.p[i + 1].z) - a;
        const float tt = std::clamp(glm::dot(q - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
        const glm::vec2 dv = q - (a + ab * tt);
        const float d2 = glm::dot(dv, dv);
        if (d2 < best) { best = d2; r.h = glm::mix(L.p[i].y, L.p[i + 1].y, tt); r.s = glm::mix(L.s[i], L.s[i + 1], tt); }
    }
    r.d = std::sqrt(best);
    return r;
}
float g_ix_len[4] = {};        // the four ramps' lengths (the log)
int g_ix_line[4] = { -1, -1, -1, -1 };  // ... and their lines (ramp_line)
int g_tower_road = -1;               // the side road to the tower's car park (tower_road_line)
size_t g_tower_gate_n = 0;           // its points up to the car park's gate (the rest runs on under the gate to the slab)
int g_hospital_road = -1;            // the side road to the hospital (hospital_road_line)
int g_shoreside_road = -1;           // the side road down to Shoreside, the residential quarter (shoreside_road_line)
int g_depot_road = -1;               // the side road to the road works depot (depot_road_line)
void build_interchange(size_t ji, glm::vec2 w, float wl);
void build_data_roads(const std::string& parent, float wl);      // (the place packages' roads: below)
std::vector<glm::vec2> g_south_pts;      // the south highway's stations and their heights, for the roads that leave it
std::vector<float> g_south_hs;

constexpr glm::vec2 kSouthJ{ 1394.9f, 1480.7f };       // where it leaves the course (the nearest point of the course is taken)
constexpr float kSouthS0 = 40000.0f;                    // its metres start here; the side road's at 60000
void build_south_highway(float wl) {
    if (std::getenv("VIBE_NO_SOUTH_HIGHWAY") || g_lines.empty() || g_lines[0].p.size() < 8) return;
    auto Hn = [&](glm::vec2 p) { return world_ground_height_natural(p.x, p.y, wl, 9); };
    const Line& H = g_lines[0];
    size_t ji = 1; float best = 1e18f;
    for (size_t i = 1; i + 1 < H.p.size(); ++i) {
        const glm::vec2 q(H.p[i].x, H.p[i].z);
        const float d = glm::dot(q - kSouthJ, q - kSouthJ);
        if (d < best) { best = d; ji = i; }
    }
    if (best > 250.0f * 250.0f) return;                 // (the course does not pass there: another world)
    const glm::vec3 J = H.p[ji];
    const glm::vec2 j0(J.x, J.z);
    const glm::vec2 t = glm::normalize(glm::vec2(H.p[ji + 1].x - H.p[ji - 1].x, H.p[ji + 1].z - H.p[ji - 1].z));
    glm::vec2 w(t.y, -t.x);
    if (w.y < 0.0f) w = -w;                             // the side that looks south
    const glm::vec2 gate(kTowerRect[2] + 70.0f, kTowerZ);                 // abreast of the car park's gate, 70 m east of the plot
    const glm::vec2 end(gate.x - 80.0f, gate.y + 1500.0f);
    auto in_plot = [&](glm::vec2 p) { return p.x > std::min(kTowerRect[0], kHospitalRect[0]) - 55.0f && p.x < kTowerRect[2] + 40.0f && p.y > kHospitalRect[1] - 55.0f && p.y < kTowerRect[3] + 55.0f; };      // (the tower's plot and the hospital's north of it)
    // one leg of the plan: from a to b (both fixed)
    auto leg = [&](glm::vec2 a, glm::vec2 b, std::vector<glm::vec2>& out) {
        const float len = glm::distance(a, b);
        const int n = std::max(2, int(len / 110.0f));
        const glm::vec2 u = (b - a) / len, sd(-u.y, u.x);
        constexpr int K = 17;                            // offsets: (j - 8) x 18.75 m
        std::vector<float> cost(size_t(n + 1) * K, 1e18f), hh(size_t(n + 1) * K);
        std::vector<int> from(size_t(n + 1) * K, -1);
        auto at = [&](int i, int j) { return a + u * (len * float(i) / float(n)) + sd * (float(j - 8) * 18.75f); };
        for (int i = 0; i <= n; ++i) for (int j = 0; j < K; ++j) hh[size_t(i * K + j)] = Hn(at(i, j));
        cost[8] = 0.0f;
        for (int i = 1; i <= n; ++i)
            for (int j = 0; j < K; ++j) {
                if ((i == n) && j != 8) continue;
                const glm::vec2 p = at(i, j);
                const float h = hh[size_t(i * K + j)];
                float own = 0.0f;
                if (h < wl + 1.0f) own += 900.0f;
                if (in_plot(p)) own += 1.0e5f;
                for (int k = std::max(0, j - 4); k <= std::min(K - 1, j + 4); ++k) {
                    const float c0 = cost[size_t((i - 1) * K + k)];
                    if (c0 > 1e17f) continue;
                    const float d = glm::distance(p, at(i - 1, k));
                    const float g = std::abs(h - hh[size_t((i - 1) * K + k)]) / d;
                    const float c = c0 + own + d * (1.0f + 1.5f * (g / 0.05f) * (g / 0.05f)) + 0.9f * float((j - k) * (j - k)) * 18.75f;
                    if (c < cost[size_t(i * K + j)]) { cost[size_t(i * K + j)] = c; from[size_t(i * K + j)] = k; }
                }
            }
        std::vector<glm::vec2> rev;
        for (int i = n, j = 8; i >= 1; --i) { rev.push_back(at(i, j)); j = from[size_t(i * K + j)]; if (j < 0) j = 8; }
        for (size_t i = rev.size(); i-- > 0;) out.push_back(rev[i]);
    };
    std::vector<glm::vec2> way;
    // (it does not touch the course: its two lanes begin 130 m to the south, where the interchange's ramps
    //  have come together - build_interchange)
    way.push_back(j0 + w * 130.0f);
    way.push_back(j0 + w * 215.0f);                     // (square to the course for its first metres)
    leg(way.back(), gate, way);
    const size_t at_gate = way.size() - 1;
    leg(gate, end, way);
    (void)at_gate;
    std::vector<glm::vec2> pts = resample(way, 8.0f);
    if (pts.size() < 24) return;
    // (bends: a running mean over 160 m either way, the first 70 m kept straight)
    {
        std::vector<glm::vec2> sm = pts;
        smooth(sm, 14, 4);
        for (size_t i = 0; i < pts.size(); ++i) pts[i] = glm::mix(pts[i], sm[i], sstep(70.0f, 170.0f, glm::distance(pts[i], pts[0])));
    }
    // THE CORNER WHERE THE SQUARE START ENDS (2026-12-12, agent "exits"; found by `vibe_roadbake --junctions`: R2's lane
    // beside it "bends at 24 m"). The first 85 m are laid square to the course, then the searched way begins - and the
    // running mean above leaves that corner alone (its weight at 85 m is 0.06): the highway turns 42 degrees in 16 m,
    // a 22 m bend on a 100 km/h road just past the merge, and R2's lane beside it turns with it.
    // The rule: a round bend between the two straights - an arc from kSouthBendFrom metres after the start (the ramps'
    // lips and R3's crossing lie before it and do not move) to as far past the corner, some 105 m of radius.
    // NOT ON YET - VIBE_SOUTH_BEND=1 lays it (the game then searches instead of reading the bake): it shortens the highway
    // by ~3 m, so R3's landing and with it the last metres of its flyover's deck move by decimetres, and the ground
    // round that deck was being worked on the day this was found. To turn it on for good: make it the default here,
    // bump kBuilderVersion, bake again (vibe_roadbake), take interchange/r2 out of junction_check.cpp known().
    if (std::getenv("VIBE_SOUTH_BEND")) {      // VIBE_SOUTH_BEND=1: the south highway's corner 85 m after its start is laid as a round bend of ~100 m (off by default: it moves R3's landing; a bake hook)
        constexpr float kSouthBendFrom = 45.0f;
        const glm::vec2 a0 = pts[0], d0 = glm::normalize(pts[4] - pts[0]);
        size_t i1 = 0, i2 = 0;
        for (size_t i = 0; i < pts.size(); ++i) { const float d = glm::distance(pts[i], a0); if (!i1 && d >= 105.0f) i1 = i; if (!i2 && d >= 150.0f) { i2 = i; break; } }
        if (i1 > 4 && i2 > i1) {
            const glm::vec2 b0 = pts[i1], d1 = glm::normalize(pts[i2] - pts[i1]);
            const float cr = d0.x * d1.y - d0.y * d1.x, th = std::acos(std::clamp(glm::dot(d0, d1), -1.0f, 1.0f));
            if (std::abs(cr) > 0.14f) {                         // (a corner of 8 degrees or more)
                const float ta = ((b0.x - a0.x) * d1.y - (b0.y - a0.y) * d1.x) / cr;      // (metres along the first straight to where the two meet)
                const glm::vec2 V = a0 + d0 * ta;
                const float T = std::min(ta - kSouthBendFrom, glm::dot(pts[i2] - V, d1) - 8.0f);
                if (T > 10.0f) {
                    const float R = T / std::tan(0.5f * th), sg = cr > 0.0f ? 1.0f : -1.0f;
                    const glm::vec2 A = V - d0 * T, C = A + glm::vec2(-d0.y, d0.x) * (sg * R);
                    std::vector<glm::vec2> out;
                    for (const glm::vec2& p : pts) if (glm::dot(p - a0, d0) < ta - T - 2.0f && glm::distance(p, a0) < ta) out.push_back(p);
                    const int na = std::max(2, int(R * th / 8.0f));
                    for (int k = 0; k <= na; ++k) {
                        const float an = sg * th * float(k) / float(na), cs = std::cos(an), sn = std::sin(an);
                        const glm::vec2 r0 = A - C;
                        out.push_back(C + glm::vec2(r0.x * cs - r0.y * sn, r0.x * sn + r0.y * cs));
                    }
                    bool past = false;
                    for (const glm::vec2& p : pts) { past = past || (glm::distance(p, a0) > ta && glm::dot(p - V, d1) > T + 2.0f); if (past) out.push_back(p); }
                    pts = resample(out, 8.0f);
                    log::infof("[highway] the south highway's first corner (%.0f deg, %.0f m from its start) is a bend of %.0f m radius", double(th * 57.29578f), double(ta), double(R));
                }
            }
        }
    }
    const size_t m = pts.size();
    std::vector<float> hs(m);
    for (size_t i = 0; i < m; ++i) hs[i] = Hn(pts[i]);
    smooth(hs, 6, 3);
    {
        const float g = 0.08f * 8.0f;
        std::vector<float> up = hs, dn = hs;
        for (size_t i = 1; i < m; ++i) { up[i] = std::max(up[i], up[i - 1] - g); dn[i] = std::min(dn[i], dn[i - 1] + g); }
        for (size_t i = m - 1; i-- > 0;) { up[i] = std::max(up[i], up[i + 1] - g); dn[i] = std::min(dn[i], dn[i + 1] + g); }
        for (size_t i = 0; i < m; ++i) hs[i] = std::max(0.5f * (up[i] + dn[i]), wl + 3.5f);
    }
    smooth(hs, 3, 2);
    size_t gi = 0; float gd = 1e18f;
    for (size_t i = 0; i < m; ++i) { const float dg = glm::distance(pts[i], gate); if (dg < gd) { gd = dg; gi = i; } }
    // TWO FIXED HEIGHTS: where it begins, the interchange's (the course's height), and abreast of the plot the car
    // park's level (for the side road to run in level). They are held as HARD LIMITS: every point lies within
    // the 7.5 % cones that stand on the fixed points (lo / hi below), the land's own profile (itself under 7 %)
    // clamped between them. (Until 2026-12-01 the fixed heights were blended in over 180 - 220 m and the grade
    // brought down again by a mean of up / down envelopes mixed with the fixed weights: the mix was not under
    // the limit where the land fell away from a fixed point - the log said 19 % against the 8 % aimed at.)
    {
        const float g = 0.07f * 8.0f;          // (the land's profile, under 7 % between 8 m points)
        std::vector<float> up = hs, dn = hs;
        for (size_t i = 1; i < m; ++i) { up[i] = std::max(up[i], up[i - 1] - g); dn[i] = std::min(dn[i], dn[i - 1] + g); }
        for (size_t i = m - 1; i-- > 0;) { up[i] = std::max(up[i], up[i + 1] - g); dn[i] = std::min(dn[i], dn[i + 1] + g); }
        for (size_t i = 0; i < m; ++i) hs[i] = std::max(0.5f * (up[i] + dn[i]), wl + 3.5f);
    }
    {
        std::vector<float> sa(m, 0.0f), lo(m, -1e9f), hi(m, 1e9f);
        for (size_t i = 1; i < m; ++i) sa[i] = sa[i - 1] + glm::distance(pts[i], pts[i - 1]);
        for (size_t i = 0; i < m; ++i) {
            if (glm::distance(pts[i], pts[0]) < 20.0f) lo[i] = hi[i] = J.y - 0.25f;
            else if (glm::distance(pts[i], gate) < 40.0f) lo[i] = hi[i] = kTowerH + 0.06f;
        }
        const float g = 0.075f;
        for (size_t i = 1; i < m; ++i) { lo[i] = std::max(lo[i], lo[i - 1] - g * (sa[i] - sa[i - 1])); hi[i] = std::min(hi[i], hi[i - 1] + g * (sa[i] - sa[i - 1])); }
        for (size_t i = m - 1; i-- > 0;) { lo[i] = std::max(lo[i], lo[i + 1] - g * (sa[i + 1] - sa[i])); hi[i] = std::min(hi[i], hi[i + 1] + g * (sa[i + 1] - sa[i])); }
        for (size_t i = 0; i < m; ++i) hs[i] = lo[i] <= hi[i] ? std::clamp(hs[i], lo[i], hi[i]) : 0.5f * (lo[i] + hi[i]);
        smooth(hs, 2, 1);                       // (a mean of points under the limit is under it; the fixed stretches are level, so they stay)
    }
    Line L;
    L.k = 1.0f;
    auto P3 = [&](long i) { const size_t k = size_t(std::clamp(i, 0L, long(m) - 1)); return glm::vec3(pts[k].x, hs[k], pts[k].y); };
    for (long i = 0; i + 1 < long(m); ++i) {
        const glm::vec3 p0 = P3(i - 1), p1 = P3(i), p2 = P3(i + 1), p3 = P3(i + 2);
        for (int k = 0; k < 2; ++k) {
            const float tt = float(k) / 2.0f, t2 = tt * tt, t3 = t2 * tt;
            L.p.push_back(0.5f * ((2.0f * p1) + (-p0 + p2) * tt + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3));
        }
    }
    L.p.push_back(P3(long(m) - 1));
    finish_line(L, kSouthS0);
    float lo = 1e9f, hi = -1e9f, steep = 0.0f;
    for (size_t i = 0; i < L.p.size(); ++i) {
        lo = std::min(lo, L.p[i].y); hi = std::max(hi, L.p[i].y);
        if (i) steep = std::max(steep, std::abs(L.p[i].y - L.p[i - 1].y) / std::max(L.s[i] - L.s[i - 1], 0.5f));
    }
    g_south_len = L.s.back() - kSouthS0;
    g_south_info = glm::vec4(lo, hi, steep, float(g_lines.size()));
    name_road("south", int(g_lines.size()));
    L.square0 = !std::getenv("VIBE_NO_INTERCHANGE");
    if (L.square0 && L.p.size() > 60) {
        // (a point 30 m to the east of it, 200 m on - where a ramp leaves it: its side of this road, and of the course)
        const glm::vec2 a(L.p[50].x, L.p[50].z), ab = glm::vec2(L.p[51].x, L.p[51].z) - a;
        const glm::vec2 q = a - t * 30.0f, rel = q - a;
        const float mine = (ab.x * rel.y - ab.y * rel.x) < 0.0f ? -1.0f : 1.0f;
        const glm::vec2 ha(H.p[ji].x, H.p[ji].z), hab = glm::vec2(H.p[ji + 1].x, H.p[ji + 1].z) - ha, hrel = q - ha;
        const float theirs = (hab.x * hrel.y - hab.y * hrel.x) < 0.0f ? -1.0f : 1.0f;
        L.flip = mine != theirs;
    }
    g_lines.push_back(std::move(L));
    build_interchange(ji, w, wl);
    // THE TOWER'S AND THE HOSPITAL'S SIDE ROADS (2026-12-11, the junctions round - the owner: "no weird bendings and
    // morphing roads. Saw it near the skyscraper"). Each leaves the highway at the FOOT of its gate on the highway's
    // line, so it runs square off the highway and straight to the gate (from the nearest 8 m station it was 5 deg off
    // square; squared there it had to jog onto the gate - an S at the mouth: both tried, junctions_tower_*.png). Its mouth is a kSideMouth record (below, in
    // search_network), as Shoreside's: the paving, the corners and the paint at the T are the record's, not the
    // field's raw union of two lines, whose bilinear mix of two roads' distances made the paving's edge wander.
    // The climb: level for the first 14 m (a level T: the owner, "make it flatter at the intersection"), an even
    // grade eased in and out over up to 12 m, level the last 12 m before the gate (the barrier and the queue). Before 2026-12-11: a straight line from the station to the gate,
    // a smoothstep climb (the tower) and no junction record.
    auto side_road = [&](glm::vec2 g, float y1, float s0, bool to_slab) -> int {
        // (the foot of the gate on the highway: the road from there to the gate is square to the highway AND straight - from
        //  the nearest 8 m station it had to jog sideways onto the gate's axis, an S-bend at the mouth)
        float bd = 1e30f; glm::vec2 q(0.0f), tg(1.0f, 0.0f); float h0 = 0.0f;
        for (size_t i = 0; i + 1 < m; ++i) {
            const glm::vec2 ab = pts[i + 1] - pts[i];
            const float l2 = glm::dot(ab, ab);
            if (l2 < 1e-8f) continue;
            const float t = std::clamp(glm::dot(g - pts[i], ab) / l2, 0.0f, 1.0f);
            const float d = glm::distance(g, pts[i] + ab * t);
            if (d < bd) { bd = d; q = pts[i] + ab * t; tg = ab / std::sqrt(l2); h0 = glm::mix(hs[i], hs[i + 1], t); }
        }
        if (bd < 20.0f || bd > 250.0f) return -1;
        glm::vec2 out(-tg.y, tg.x);
        if (glm::dot(out, g - q) < 0.0f) out = -out;
        std::vector<glm::vec2> c{ q + out * 7.0f, q + out * 22.0f };
        if (glm::dot(g - c.back(), out) < 4.0f) return -1;
        c.push_back(g);
        const std::vector<glm::vec2> pl = curve_through(c, 2, out, 2.0f)      /* (points 2 m apart: its climb is a curve, not 4 m chords - a kink of the grade at every point) */;
        std::vector<float> run(pl.size(), 0.0f);
        for (size_t i = 1; i < pl.size(); ++i) run[i] = run[i - 1] + glm::distance(pl[i], pl[i - 1]);
        const float total = run.back(), y0 = h0 - cross_fall(7.0f);
        // (level for its first 14 m - the T is a level plateau: the side road's cars wait there - and its last 12 m; the climb
        //  between at an even grade eased over 6 m. When that is too short for the climb at 6 %, the level stretches give way.)
        const float dh = std::abs(y1 - y0), hold = std::clamp(total - 12.0f - dh / 0.06f - 12.0f, 0.0f, 14.0f);
        const float L = std::max(total - 12.0f - hold, 8.0f), e = std::min(12.0f, 0.3f * L);      // (eased over up to 12 m: over 6 m, between 4 m points, the hospital road's 12 % climb began and ended in a kink of 7 cm - [junctions] edge step)
        Line S;
        S.k = 3.0f / kPaved;                             // 6 m of asphalt: two narrow lanes
        for (size_t i = 0; i < pl.size(); ++i) S.p.push_back(glm::vec3(pl[i].x, glm::mix(y0, y1, road_profile::eased_even(run[i] - hold, L, e)), pl[i].y));
        // (2026-12-04, third round: THE TOWER ROAD RUNS ON UNDER THE GATE to the car park's slab - its edge 6 m inside the
        //  plot, make_tower.py - and ends under it; the road for the traffic still ends at the gate: tower_road_to_gate.
        //  VIBE_NO_GATE_ROAD=1: as before.)
        if (to_slab) {
            g_tower_gate_n = S.p.size();
            if (!std::getenv("VIBE_NO_GATE_ROAD")) for (float d : { 4.0f, 8.0f, 10.0f }) S.p.push_back(glm::vec3(g.x + out.x * d, y1, g.y + out.y * d));
        }
        finish_line(S, s0);
        const int line = int(g_lines.size());
        g_lines.push_back(std::move(S));
        return line;
    };
    {
        const glm::vec2 g2(kTowerRect[2], kTowerZ);
        if (glm::distance(pts[gi], g2) > 20.0f) {
            g_tower_road = side_road(g2, kTowerH + 0.06f, kSouthS0 + 20000.0f, true);
            if (g_tower_road >= 0) name_road("tower", g_tower_road);
        }
    }
    // the hospital's road (2026-12-01; terrain.h kHospitalRect, npc/medic.h): the same, from the highway's station
    // nearest the gate in the middle of the hospital plot's east edge. VIBE_NO_HOSPITAL=1: none.
    if (!std::getenv("VIBE_NO_HOSPITAL")) {
        const glm::vec2 g3(kHospitalRect[2], kHospitalZ);
        size_t hi = 0; float hd = 1e18f;
        for (size_t i = 0; i < m; ++i) { const float d = glm::distance(pts[i], g3); if (d < hd) { hd = d; hi = i; } }
        if (hd > 20.0f && hd < 250.0f) {
            g_hospital_road = side_road(g3, kTowerH + 0.06f, kSouthS0 + 25000.0f, false);
            if (g_hospital_road >= 0) name_road("hospital", g_hospital_road);
        }
    }
    // THE ROADS THAT LEAVE IT are data since 2026-12-09 (step E): Shoreside's and the works depot's are their packages'
    // roads files (`from south`), built here, right after their parent, in the order of their chainage.
    g_south_pts = pts; g_south_hs = hs;
    build_data_roads("south", wl);
}

// THE PLACE PACKAGES' ROADS (2026-12-09; engine/place_roads.h says the file). Every road that is not one of the level's
// highways is a package's: an ACCESS ROAD drawn through points (the shopping centre's, Shoreside's, the works depot's),
// or a SEARCHED one whose plan is the cheapest way over the land between its points (the quarry's dirt haul road, the
// power station's road round the bay). Until step E the last four were functions here (build_quarry_road,
// build_power_road, two blocks of build_south_highway) with their numbers in engine headers; the functions' rules
// are this one's, their numbers the files'. A road is known by its id, `<package>/<road>` (road_line).
//   WHERE IT LEAVES: the parent's point nearest `leave` (`from course`: a vertex of the course, its tangent there;
//   `from south`: a station of the south highway, the tangent across its neighbours), square off it for its first points.
//   ITS CHAINAGE: the file's (`chainage`); a road without one gets kPkgRoadS0 + kPkgRoadStep x its place among those.
//   Roads are built in the order of their chainage, each parent's after the parent.
// LEFT IN CODE, by the road's id: which hook leaves it out (road_off), and the junction records of the four that had
// their own before (the dirt mouth and the bus stop of `quarry/haul`, the side mouths of the other three - below, in
// build): they are made by the same lines as before from the variables set here.
// LIMITS (docs/ARCHITECTURE.md "Places as data"): every road is built at start-up with the network, and takes one or
// two of the kJnMax junction records.
constexpr float kQuarryS0 = 90000.0f;
int g_quarry_road = -1;
glm::vec2 g_mine_stop(0.0f); bool g_mine_stop_on = false, g_mine_stop_bay = false;      // the bus's place by the haul road (mine_stop)
glm::vec3 g_quarry_T(0.0f);        // where the haul road leaves the highway: the point on the highway's centre line (x, its height, z)
glm::vec2 g_quarry_out(0.0f);      // ... and the way it leaves (unit, square off the highway)
int g_power_road = -1;
constexpr float kPkgRoadS0 = 170000.0f, kPkgRoadStep = 4000.0f;
struct PkgRoad { int line; float end_width; std::string id; bool own_mouth; float mouth = 0.0f; };
std::vector<PkgRoad> g_pkg_roads;
struct RoadDef { std::string pkg; place_roads::AccessRoad r; };
std::vector<RoadDef> g_road_defs;
struct StopDef { std::string pkg; place_roads::BusStop b; };
std::vector<StopDef> g_stop_defs;          // (the packages' `busstop` blocks: read_road_defs)
std::vector<BusPlace> g_bus_places;        // (... as built: bus_places)
void read_road_defs() {
    g_road_defs.clear(); g_pkg_roads.clear(); g_stop_defs.clear(); g_bus_places.clear();
    g_quarry_road = g_power_road = g_shoreside_road = g_depot_road = -1;
    int unkeyed = 0;
    for (const place_package::Record& pk : place_package::records()) {      // (a record holds its roads' text: no package's folder is opened for it)
        if (pk.roads_text.empty()) continue;
        std::vector<place_roads::AccessRoad> roads;
        std::string err;
        std::vector<place_roads::BusStop> stops;
        if (!place_roads::parse(pk.roads_text, roads, &err, &stops)) { log::warnf("[highway] package %s: its roads file - %s: no road", pk.id.c_str(), err.c_str()); continue; }
        for (place_roads::AccessRoad& R : roads) {
            if (R.chainage < 0.0f) R.chainage = kPkgRoadS0 + kPkgRoadStep * float(unkeyed++);
            g_road_defs.push_back({ pk.id, std::move(R) });
        }
        for (place_roads::BusStop& b : stops) g_stop_defs.push_back({ pk.id, std::move(b) });
    }
    std::stable_sort(g_road_defs.begin(), g_road_defs.end(), [](const RoadDef& a, const RoadDef& b) { return a.r.chainage < b.r.chainage; });
}
// (behaviour by a road's id: the hooks that leave a place's road out)
bool road_off(const std::string& pkg, const std::string& id) {
    if (id == "quarry/haul") return std::getenv("VIBE_NO_QUARRY_ROAD") != nullptr;
    if (pkg == "power_station") return std::getenv("VIBE_NO_POWER") != nullptr;
    if (pkg == "shoreside") return std::getenv("VIBE_NO_SHORESIDE") != nullptr;
    if (pkg == "works_depot") return std::getenv("VIBE_NO_WORKS_DEPOT") != nullptr;
    return false;
}
void build_data_roads(const std::string& parent, float wl) {
    if (g_lines.empty()) return;
    auto Hn = [&](glm::vec2 p) { return world_ground_height_natural(p.x, p.y, wl, 9); };
    for (const RoadDef& D : g_road_defs) {
        const place_roads::AccessRoad& R = D.r;
        if (R.from != parent) continue;
        const std::string id = D.pkg + "/" + R.name;
        if (road_off(D.pkg, id)) continue;
        // ---- where it leaves the parent: the point, the parent's direction and height there
        const glm::vec2 from = R.leave, gate(R.arrive.x, R.arrive.z);
        glm::vec2 q(0.0f), tg(1.0f, 0.0f); float h0 = 0.0f;
        if (parent == "south") {
            const std::vector<glm::vec2>& sp = g_south_pts;
            size_t si = 0; float sd = 1e18f;
            for (size_t i = 0; i < sp.size(); ++i) { const float d = glm::distance(sp[i], from); if (d < sd) { sd = d; si = i; } }
            if (!(sd < R.reach && si > 0 && si + 1 < sp.size())) { log::warnf("[highway] road %s: the south highway does not pass within %.0f m of its `leave` - no road", id.c_str(), double(R.reach)); continue; }
            q = sp[si]; tg = glm::normalize(sp[si + 1] - sp[si - 1]); h0 = g_south_hs[si];
        } else {
            int pl = -1;
            for (const NamedRoad& n : g_named) if (n.id == parent) pl = n.line;
            if (pl < 0 || g_lines[size_t(pl)].p.size() < 40) { log::warnf("[highway] road %s: no road `%s` to leave - no road", id.c_str(), parent.c_str()); continue; }
            const Line* course = &g_lines[size_t(pl)];
            size_t bi = 0; float bd = 1e30f;
            for (size_t i = 0; i < course->p.size(); ++i) {
                const float d = glm::distance(glm::vec2(course->p[i].x, course->p[i].z), from);
                if (d < bd) { bd = d; bi = i; }
            }
            if (bd > R.reach) { log::warnf("[highway] road %s: `%s` does not pass within %.0f m of its `leave` - no road", id.c_str(), parent.c_str(), double(R.reach)); continue; }
            const LineAt la = line_at(*course, course->s[bi]);
            q = la.p; tg = la.t; h0 = la.h;
        }
        glm::vec2 out(-tg.y, tg.x);
        if (glm::dot(out, gate - q) < 0.0f) out = -out;
        const float y0 = h0 - cross_fall(7.0f), y1 = R.arrive.y;
        std::vector<float> sq = R.square;
        if (sq.empty()) sq = R.search ? std::vector<float>{ 7.0f, 45.0f } : std::vector<float>{ 7.0f, 22.0f };
        Line S;
        S.k = R.dirt ? kDirtK : 0.5f * R.width / kPaved;      // (dirt: the ground shader lays no asphalt on this width class)
        float total = 0.0f;
        if (!R.search) {
            // AN ACCESS ROAD: a smooth curve through its points, climbing evenly (half an even grade, half eased)
            std::vector<glm::vec2> c;
            for (const float d : sq) c.push_back(q + out * d);
            for (const glm::vec2& v : R.via) c.push_back(v);
            c.push_back(gate);
            // (2026-12-11: a `square` stretch is STRAIGHT - with two points the old curve bent between them already (Shoreside's
            //  bent from 22 m in a 17 m radius); with three the stretch to the last but one already was, and the bend begins at
            //  the last as before, so the models laid along those roads - the mall's pavements - keep their place. A road with
            //  no `square` statement (the default 7 22) is drawn as before: the mall's west road, whose model follows its curve -
            //  junction_check.h known())
            const size_t n_sq = R.square.empty() ? 0 : sq.size() >= 3 ? sq.size() - 1 : sq.size();
            const std::vector<glm::vec2> pl = curve_through(c, n_sq, out, 4.0f);
            std::vector<float> run(pl.size(), 0.0f);
            for (size_t i = 1; i < pl.size(); ++i) run[i] = run[i - 1] + glm::distance(pl[i], pl[i - 1]);
            total = run.back();
            for (size_t i = 0; i < pl.size(); ++i) {
                const float u = std::clamp((run[i] - R.ease0) / std::max(total - R.ease1, 1.0f), 0.0f, 1.0f);
                S.p.push_back(glm::vec3(pl[i].x, glm::mix(y0, y1, glm::mix(u, u * u * (3.0f - 2.0f * u), 0.5f)), pl[i].y));
            }
        } else {
            // A SEARCHED ROAD: between the square-off point and each `via` the cheapest way over the land - 40 m stations
            // free to lie 150 m either side of the straight line, a station's cost its length, more where it climbs
            // (2.5 x at `grade`), where it turns, in water and in what it must avoid - then straight to `arrive`.
            const glm::vec2 a0 = q + out * sq[0], a1 = q + out * sq[1];
            std::vector<glm::vec2> anchors{ a1 };
            for (const glm::vec2& v : R.via) anchors.push_back(v);
            std::vector<glm::vec2> way{ a0, a1 };
            for (size_t leg = 0; leg + 1 < anchors.size(); ++leg) {
                const glm::vec2 a = anchors[leg], b = anchors[leg + 1];
                const float len = glm::distance(a, b);
                const int n = std::max(2, int(len / 40.0f));
                const glm::vec2 u = (b - a) / len, sd(-u.y, u.x);
                constexpr int K = 21, M = K / 2;                        // offsets: (j - 10) x 15 m
                std::vector<float> cost(size_t(n + 1) * K, 1e18f), hh(size_t(n + 1) * K);
                std::vector<int> from_j(size_t(n + 1) * K, -1);
                auto at = [&](int i, int j) { return a + u * (len * float(i) / float(n)) + sd * (float(j - M) * 15.0f); };
                for (int i = 0; i <= n; ++i) for (int j = 0; j < K; ++j) hh[size_t(i * K + j)] = Hn(at(i, j));
                cost[M] = 0.0f;
                for (int i = 1; i <= n; ++i)
                    for (int j = 0; j < K; ++j) {
                        if (i == n && j != M) continue;
                        const glm::vec2 p = at(i, j);
                        const float h = hh[size_t(i * K + j)];
                        float own = 0.0f;
                        for (const auto& w : R.water) if (h < wl + w.below) { own += w.cost; break; }
                        for (const auto& av : R.avoid) {
                            if (av.disc ? glm::distance(p, glm::vec2(av.a.x, av.a.y)) < av.a.z : (p.x > av.a.x && p.x < av.a.z && p.y > av.a.y && p.y < av.a.w)) own += 1.0e5f;
                        }
                        for (int k = std::max(0, j - 3); k <= std::min(K - 1, j + 3); ++k) {
                            const float c0 = cost[size_t((i - 1) * K + k)];
                            if (c0 > 1e17f) continue;
                            const float d = glm::distance(p, at(i - 1, k));
                            const float g = std::abs(h - hh[size_t((i - 1) * K + k)]) / d;
                            const float cc = c0 + own + d * (1.0f + 1.5f * (g / R.grade_ref) * (g / R.grade_ref)) + 0.6f * float((j - k) * (j - k)) * 15.0f;
                            if (cc < cost[size_t(i * K + j)]) { cost[size_t(i * K + j)] = cc; from_j[size_t(i * K + j)] = k; }
                        }
                    }
                std::vector<glm::vec2> rev;
                for (int i = n, j = M; i >= 1; --i) { rev.push_back(at(i, j)); j = from_j[size_t(i * K + j)]; if (j < 0) j = M; }
                for (size_t i = rev.size(); i-- > 0;) way.push_back(rev[i]);
            }
            way.push_back(gate);
            std::vector<glm::vec2> pts = resample(way, 8.0f);
            if (pts.size() < 12) { log::warnf("[highway] road %s: too short to be a searched road - no road", id.c_str()); continue; }
            {   // (bends: a running mean, eased in over 15 m either side of the square stretch's end - 30 .. 60 m for the default 45: a dirt mouth's record holds a straight first 30 m, highway.h kDirtMouth - and the last metres kept straight)
                std::vector<glm::vec2> sm = pts;
                smooth(sm, R.bend_r, R.bend_n);
                for (size_t i = 0; i < pts.size(); ++i)
                    pts[i] = glm::mix(pts[i], sm[i], sstep(sq[1] - 15.0f, sq[1] + 15.0f, glm::distance(pts[i], a0)) * sstep(R.straight0, R.straight1, glm::distance(pts[i], gate)));
            }
            const size_t m = pts.size();
            std::vector<float> hs(m), sa(m, 0.0f);
            std::vector<uint8_t> wet(m);
            for (size_t i = 0; i < m; ++i) { const float h = Hn(pts[i]); wet[i] = h < wl + 0.6f; hs[i] = std::max(h, wl + R.clear); }
            for (size_t i = 1; i < m; ++i) sa[i] = sa[i - 1] + glm::distance(pts[i], pts[i - 1]);
            if (R.level_water)
                for (size_t i = 0; i < m;) {                              // (level from bank to bank over the water)
                    if (!wet[i]) { ++i; continue; }
                    size_t j = i; while (j < m && wet[j]) ++j;
                    const size_t a = i >= 3 ? i - 3 : 0, b = std::min(j + 2, m - 1);
                    for (size_t k = a; k <= b; ++k) hs[k] = glm::mix(hs[a], hs[b], float(k - a) / float(std::max<size_t>(b - a, 1)));
                    i = j;
                }
            smooth(hs, R.prof_r, R.prof_n);
            const float g = R.max_grade;
            {   // NOWHERE STEEPER THAN `grade`: the mean of the land's lower and upper envelopes - cuts through the crests,
                // fill across the hollows.
                std::vector<float> lo2 = hs, hi2 = hs;
                for (size_t i = 1; i < m; ++i) { const float ds = sa[i] - sa[i - 1]; lo2[i] = std::min(lo2[i], lo2[i - 1] + g * ds); hi2[i] = std::max(hi2[i], hi2[i - 1] - g * ds); }
                for (size_t i = m - 1; i-- > 0;) { const float ds = sa[i + 1] - sa[i]; lo2[i] = std::min(lo2[i], lo2[i + 1] + g * ds); hi2[i] = std::max(hi2[i], hi2[i + 1] - g * ds); }
                for (size_t i = 0; i < m; ++i) hs[i] = 0.5f * (lo2[i] + hi2[i]);
            }
            {   // the two fixed heights as hard limits: cones on them
                std::vector<float> lo(m, -1e9f), hi(m, 1e9f);
                for (size_t i = 0; i < m; ++i) {
                    if (sa[i] < 12.0f) lo[i] = hi[i] = y0;
                    else if (glm::distance(pts[i], gate) < R.pin) lo[i] = hi[i] = y1;
                }
                for (size_t i = 1; i < m; ++i) { lo[i] = std::max(lo[i], lo[i - 1] - g * (sa[i] - sa[i - 1])); hi[i] = std::min(hi[i], hi[i - 1] + g * (sa[i] - sa[i - 1])); }
                for (size_t i = m - 1; i-- > 0;) { lo[i] = std::max(lo[i], lo[i + 1] - g * (sa[i + 1] - sa[i])); hi[i] = std::min(hi[i], hi[i + 1] + g * (sa[i + 1] - sa[i])); }
                for (size_t i = 0; i < m; ++i) hs[i] = lo[i] <= hi[i] ? std::clamp(hs[i], lo[i], hi[i]) : 0.5f * (lo[i] + hi[i]);
                smooth(hs, 2, 1);
                if (R.pin_again) for (size_t i = 0; i < m; ++i) { if (sa[i] < 12.0f) hs[i] = y0; else if (glm::distance(pts[i], gate) < R.pin) hs[i] = y1; }
            }
            auto P3 = [&](long i) { const size_t k = size_t(std::clamp(i, 0L, long(m) - 1)); return glm::vec3(pts[k].x, hs[k], pts[k].y); };
            for (long i = 0; i + 1 < long(m); ++i) {
                const glm::vec3 p0 = P3(i - 1), p1 = P3(i), p2 = P3(i + 1), p3 = P3(i + 2);
                for (int k = 0; k < 2; ++k) {
                    const float tt = float(k) / 2.0f, t2 = tt * tt, t3 = t2 * tt;
                    S.p.push_back(0.5f * ((2.0f * p1) + (-p0 + p2) * tt + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3));
                }
            }
            S.p.push_back(P3(long(m) - 1));
        }
        finish_line(S, R.chainage);
        if (R.search) total = S.s.back() - R.chainage;
        float steep = 0.0f;
        for (size_t i = 1; i < S.p.size(); ++i) steep = std::max(steep, std::abs(S.p[i].y - S.p[i - 1].y) / std::max(S.s[i] - S.s[i - 1], 0.5f));
        const int line = int(g_lines.size());
        // (the four roads whose junction records are made by their own lines in build: the variables those read)
        bool own_mouth = true;
        if (id == "quarry/haul") { g_quarry_road = line; g_quarry_T = glm::vec3(q.x, h0, q.y); g_quarry_out = out; }
        else if (id == "power_station/access") g_power_road = line;
        else if (id == "shoreside/access") g_shoreside_road = line;
        else if (id == "works_depot/access") g_depot_road = line;
        else own_mouth = false;
        g_pkg_roads.push_back({ line, R.end_width, D.pkg, own_mouth, R.mouth });
        name_road(id, line);
        log::infof("[highway] road %s (%s%s, off `%s`): %.0f m from (%.1f, %.1f, %.1f) to (%.1f, %.1f, %.1f), %.1f %% on average, steepest %.1f %%", id.c_str(), R.dirt ? "dirt" : "asphalt", R.search ? ", searched" : "", parent.c_str(),
                   double(total), double(q.x), double(y0), double(q.y), double(gate.x), double(y1), double(gate.y), double(100.0f * std::abs(y1 - y0) / std::max(total, 1.0f)), double(steep * 100.0f));
        g_lines.push_back(std::move(S));
    }
}

// THE DIRT RACE TRACK (2026-12-04; engine/race_track.h, assets/world/home.track; docs/ARCHITECTURE.md "The dirt race
// track"). Its loop and its access road are lines of this system of the width class kTrackK - a shelf at the file's
// heights, drawn as dirt -, put AFTER every road: line_count() stops before them (g_road_count), so nothing that is
// built along the roads (traffic, signs, rails, walls, rocks) is built along them. The access road leaves the road
// nearest its first point square, straight for 30 m (a kDirtMouth junction, as the quarry's), then runs through
// the file's points to the track. VIBE_NO_TRACK=1: none (race_track::home).
constexpr float kTrackS0 = 120000.0f, kTrackAccessS0 = 130000.0f;
int g_road_count = -1, g_track_loop = -1, g_track_access = -1, g_track_pit = -1;
glm::vec3 g_track_T(0.0f); glm::vec2 g_track_out(0.0f);
void build_tracks() {
    g_road_count = int(g_lines.size()); g_track_loop = g_track_access = -1;
    const race_track::Track* T = race_track::home();
    if (!T || T->line.size() < 16) return;
    {
        Line L;
        L.k = kTrackK;
        for (size_t i = 0; i + 1 < T->line.size(); i += 2) L.p.push_back(T->line[i]);      // (every 2 m)
        L.p.push_back(T->line.back());                                                     // (closed: the last point is the first)
        finish_line(L, kTrackS0);
        g_track_loop = int(g_lines.size());
        g_lines.push_back(std::move(L));
    }
    if (T->access.size() < 2) return;
    // the road it leaves: the nearest point of any road (not a ramp) to the file's first access point
    const glm::vec2 q0(T->access[0].x, T->access[0].z), q1(T->access[1].x, T->access[1].z);
    int bl = -1; float bd = 1e30f, bs = 0.0f;
    for (int li = 0; li < g_road_count; ++li) {
        const Line& R = g_lines[size_t(li)];
        if (R.ramp || R.p.size() < 2) continue;
        const LineNear n = line_near(R, q0);
        if (n.d < bd) { bd = n.d; bl = li; bs = n.s; }
    }
    if (bl < 0 || bd > 60.0f) { log::warnf("[track] the access road's first point (%.0f, %.0f) is %.0f m from any road: no access road", double(q0.x), double(q0.y), double(bd)); return; }
    const LineAt la = line_at(g_lines[size_t(bl)], bs);
    glm::vec2 out(-la.t.y, la.t.x);
    if (glm::dot(out, q1 - la.p) < 0.0f) out = -out;
    const float kj = g_lines[size_t(bl)].k;
    const glm::vec2 a0 = la.p + out * (7.0f * kj / 1.0f), a1 = la.p + out * (7.0f * kj + 24.0f);
    const float y0 = la.h - cross_fall(7.0f);
    // the way: square out of the road, then the file's points; heights: the road's at the start, the file's after
    std::vector<glm::vec2> way{ a0, a1 };
    std::vector<float> wh{ y0, y0 };
    for (size_t i = 1; i < T->access.size(); ++i) { way.push_back(glm::vec2(T->access[i].x, T->access[i].z)); wh.push_back(T->access[i].y); }
    std::vector<float> wa(way.size(), 0.0f);
    for (size_t i = 1; i < way.size(); ++i) wa[i] = wa[i - 1] + glm::distance(way[i], way[i - 1]);
    if (way.size() > 2) wh[1] = glm::mix(wh[0], wh[2], (wa[1] - wa[0]) / std::max(wa[2] - wa[0], 1.0f));      // (the straight out of the mouth already climbs: no step behind it)
    // (2026-12-11, the junctions round: a curve through the points, leaving the square stretch on its own line - as a
    //  polyline the stretch met the first file point in a corner 26 m from the T, smoothed only from 30 m on: a kink with
    //  steps of 40 cm in the shelf at the corner, [junctions])
    std::vector<glm::vec2> pts = resample(curve_through(way, 2, out, 1.0f), 2.0f);      // (2 m points: at the inside of its bends the shelf on 4 m chords had 7 cm steps at every point)
    if (glm::distance(pts.back(), way.back()) > 0.5f) pts.push_back(way.back());
    {   // (bends: a running mean, the first 30 m kept straight and the end where the file has it)
        std::vector<glm::vec2> sm = pts;
        smooth(sm, 6, 3);
        for (size_t i = 0; i < pts.size(); ++i) pts[i] = glm::mix(pts[i], sm[i], sstep(30.0f, 45.0f, glm::distance(pts[i], a0)) * sstep(4.0f, 16.0f, glm::distance(pts[i], way.back())));
    }
    Line S;
    S.k = kTrackK;
    {
        // (height: along the curve's own metres, between the points that have one - each way point is where the curve
        //  passes nearest it, in order. By the nearest straight piece of the way, as until 2026-12-11, the height jumped
        //  where the curve cut a corner of the way: 7 cm steps in the shelf, [junctions])
        std::vector<float> run(pts.size(), 0.0f);
        for (size_t i = 1; i < pts.size(); ++i) run[i] = run[i - 1] + glm::distance(pts[i], pts[i - 1]);
        std::vector<size_t> at(way.size(), 0);
        for (size_t j = 0, from = 0; j < way.size(); ++j) {
            float bd = 1e30f;
            for (size_t i = from; i < pts.size(); ++i) { const float d = glm::distance(pts[i], way[j]); if (d < bd) { bd = d; at[j] = i; } }
            from = at[j];
        }
        at.back() = pts.size() - 1;
        for (size_t i = 0; i < pts.size(); ++i) {
            size_t j = 0;
            while (j + 2 < way.size() && i > at[j + 1]) ++j;
            const float span = run[at[j + 1]] - run[at[j]];
            const float t = span > 1e-3f ? std::clamp((run[i] - run[at[j]]) / span, 0.0f, 1.0f) : 0.0f;
            S.p.push_back(glm::vec3(pts[i].x, glm::mix(wh[j], wh[j + 1], t), pts[i].y));
        }
    }
    {   // (the heights eased: a running mean, the two ends kept)
        std::vector<float> hs(S.p.size());
        for (size_t i = 0; i < hs.size(); ++i) hs[i] = S.p[i].y;
        smooth(hs, 6, 2);
        for (size_t i = 0; i < hs.size(); ++i) if (i > 7 && i + 4 < hs.size()) S.p[i].y = hs[i];
    }
    finish_line(S, kTrackAccessS0);
    float steep = 0.0f;
    for (size_t i = 1; i < S.p.size(); ++i) steep = std::max(steep, std::abs(S.p[i].y - S.p[i - 1].y) / std::max(S.s[i] - S.s[i - 1], 0.5f));
    log::infof("[track] the access road (dirt): from line %d at (%.1f, %.1f, %.1f) to the track at (%.1f, %.1f, %.1f), %.0f m, steepest %.1f %%",
               bl, double(la.p.x), double(la.h), double(la.p.y), double(S.p.back().x), double(S.p.back().y), double(S.p.back().z), double(S.s.back() - kTrackAccessS0), double(steep * 100.0f));
    g_track_access = int(g_lines.size());
    g_lines.push_back(std::move(S));
    g_track_T = glm::vec3(la.p.x, la.h, la.p.y); g_track_out = out;
}

// THE RACE TRACK'S PIT LANE (2026-12-07, the owner: "make the road inside also dirt. and a bit closer to the track,
// with also an entrance and exit to the track from the pit"): race_track::pit_lane's line (home.track `pit`) - off the
// start straight, beside it past the pit's garages and back onto it - as a line of the road system
// (drawn as the track is, a car on it is on loose ground: on_dirt). After the track's lines: no traffic, signs or walls along it. Its heights are the track's beside it.
void build_pit_lane() {
    g_track_pit = -1;
    const race_track::Track* T = race_track::home();
    if (!T || T->pit_line.size() < 4 || g_track_loop < 0 || std::getenv("VIBE_NO_PIT_LANE")) return;      // VIBE_NO_PIT_LANE=1: the race track's pit lane is not laid as dirt (the pit stands as before 2026-12-07's ground)
    Line P;
    // (DRAWN AS THE TRACK IS: its width class kTrackK, its sign turned (Line::flip) so that the land between it and the
    //  track has one sign. The road field holds one road per 4 m texel, read bilinearly: with the dirt road's class 0.47
    //  12.7 m beside the track's 0.92, the texels between blended the two into a class the shader paves - a strip of
    //  asphalt with paint, and the two signs met in a "middle". With one class and one sign the track, the strip
    //  between and the lane are one dirt surface; the lane's DRIVING width is race_track::pit_half_width's.)
    P.k = kTrackK;
    P.flip = true;
    P.p = T->pit_line;
    // (its metres are THE TRACK'S beside it: the field's texels between the two lines are read bilinearly, the metres
    //  too - the ruts' hollows and the washboard go by them; metres of another range there were a jumble)
    P.s.resize(P.p.size());
    for (size_t i = 0; i < P.p.size(); ++i) {
        float s = T->pit_s[i];
        if (s > 0.5f * T->length) s -= T->length;           // (the entry lies before the loop's 0: just under it)
        P.s[i] = kTrackS0 + s;
        if (i && P.s[i] <= P.s[i - 1]) P.s[i] = P.s[i - 1] + 0.01f;
    }
    log::infof("[track] the pit lane (dirt): from (%.1f, %.1f) to (%.1f, %.1f), %.0f m, %.1f m beside the line",
               double(P.p.front().x), double(P.p.front().z), double(P.p.back().x), double(P.p.back().z), double(P.s.back() - P.s.front()), double(T->pit_off));
    g_track_pit = int(g_lines.size());
    g_lines.push_back(std::move(P));
}

// THE HILL TRACK (2026-12-04; the owner, on the steep wooded slope north of the river opposite the castle lane, about
// (975, 265): "I think the place where I am now is a good place to make the dirt road. Carve it in the existing terrain,
// like in real life"). A narrow dirt track (width class kCutK: a bed of 3.6 m) from a T on the CASTLE LANE - the
// nearest road, on the river's south bank - straight over the river on a bridge of its own, up the side valley past
// the owner's spot, by switchbacks up the valley's steep head, and along the upper valley to the SADDLE above the
// airfield (about 100 m up, its runway 35 m below): a viewpoint over the runway one way and down the valley to the
// river and the castle the other. Its ground is not a highway's shelf but a real cut and fill (engine/cut_track.h
// carve: a level crowned bed, a ditch and a 1 : 1.5 cut bank uphill, a 1 : 1.5 fill downhill).
// THE ROUTE IS FOUND: engine/cut_track.h Planner over the land north of the river (a grade the cost of which rises
// fast above 8.5 % and that is not taken above 16 %, the side slope's earthwork, one heading's turn a step: bends no
// tighter than ~10 m); the heights then held to 12 % (cut_track::grade_profile). VIBE_NO_HILL_TRACK=1: none.
constexpr float kHillS0 = 96000.0f;
constexpr glm::vec2 kHillSpot{ 975.0f, 265.0f };       // where the owner stood
constexpr glm::vec2 kHillEnd{ 1068.0f, -168.0f };      // the saddle: the viewpoint over the airfield
constexpr float kHillMouth = 3.4f;                     // its first point this far from the lane's centre line (beside the lane's asphalt)
int g_hill_track = -1;
float g_wl = 0.0f;                 // (the water level the roads were built with: in_track_works asks the land's height)
bool g_pull_on = false; glm::vec2 g_pull_c(0.0f), g_pull_along(0.0f), g_pull_out(0.0f);      // (the hill track's pull-out: hill_pullout)
glm::vec3 g_hill_T(0.0f);          // where it leaves the castle lane: the point on the lane's centre line (x, its height, z)
glm::vec2 g_hill_out(0.0f);        // ... and the way it leaves (unit, square off the lane)
float g_hill_km = kLaneWidth;      // ... and the lane's width class
void build_hill_track(float wl) {
    g_hill_track = -1;
    if (std::getenv("VIBE_NO_HILL_TRACK") || g_lines.size() < 2) return;      // (VIBE_NO_HILL_TRACK=1: no hill track - its ground, bridge, pull-out and cars - as before 2026-12-04)
    const int lane_li = g_jn.on ? g_jn.line : 1;
    if (lane_li < 0 || size_t(lane_li) >= g_lines.size() || std::abs(g_lines[size_t(lane_li)].k - kLaneWidth) > 1e-3f) return;
    const Line& lane = g_lines[size_t(lane_li)];
    auto Hn = [&](glm::vec2 p) { return world_ground_height_natural(p.x, p.y, wl, 9); };
    // THE T: the lane's point from which a straight crossing northward is shortest over the water, in reach of the
    // side valley that leads up to the owner's spot (x 900 .. 1060); and where the crossing lands on dry ground.
    size_t bi = 0; float bscore = 1e30f, bland = 0.0f;
    glm::vec2 bout(0.0f);
    for (size_t i = 0; i < lane.p.size(); i += 2) {
        const glm::vec2 p(lane.p[i].x, lane.p[i].z);
        if (p.x < 900.0f || p.x > 1060.0f) continue;
        const LineAt la = line_at(lane, lane.s[i]);
        glm::vec2 out(-la.t.y, la.t.x);
        if (glm::dot(out, kHillSpot - la.p) < 0.0f) out = -out;
        if (glm::dot(out, glm::normalize(kHillSpot - la.p)) < 0.75f) continue;         // (toward the spot, not along the bank)
        float wet = 0.0f, land = -1.0f;
        for (float u = kHillMouth; u < 160.0f; u += 2.0f) {
            const float h = Hn(la.p + out * u);
            if (h < wl + 1.2f) { wet = u; land = -1.0f; }
            else if (wet > 0.0f && land < 0.0f && u > wet + 6.0f) land = u;
        }
        if (wet <= 0.0f || land < 0.0f) continue;
        const float score = (wet + 0.25f * std::abs(p.x - 960.0f));
        if (score < bscore) { bscore = score; bi = i; bland = land; bout = out; }
    }
    if (bscore > 1e29f) { log::warnf("[hilltrack] no crossing of the river found for the hill track"); return; }
    const LineAt la = line_at(lane, lane.s[bi]);
    const glm::vec2 a0 = la.p + bout * kHillMouth;
    const glm::vec2 a1 = la.p + bout * (bland + 6.0f);          // (on the far bank: from here the track is planned)
    // THE PLAN north of the river.
    const glm::vec2 lo(std::min({ a1.x, kHillSpot.x, kHillEnd.x }) - 110.0f, kHillEnd.y - 50.0f), hi(std::max({ a1.x, kHillSpot.x, kHillEnd.x }) + 110.0f, a1.y + 4.0f);
    cut_track::PlanParams PP;
    // (the land's height a cell, the mean of five points 3 m apart: the planner follows the land, not its stones)
    auto Hs = [&](float x, float z) { return 0.2f * (Hn({ x, z }) + Hn({ x + 3.0f, z }) + Hn({ x - 3.0f, z }) + Hn({ x, z + 3.0f }) + Hn({ x, z - 3.0f })); };
    // (not in the water, not on the lane or the river's bank under it, not down the airfield terrace's scarp)
    auto extra = [&](float x, float z) {
        const glm::vec2 q(x, z);
        if (Hn(q) < wl + 1.0f) return 1e9f;
        if (z < kHillEnd.y - 30.0f) return 1e9f;
        if (line_near(lane, q).d < 20.0f) return 1e9f;
        return 0.0f;
    };
    const cut_track::Planner PL(lo, hi, PP, Hs, extra);
    std::vector<glm::vec2> legA, legB;
    int hA = 0, hB = 0;
    float cA = 0.0f, cB = 0.0f;
    if (!PL.leg(a1, cut_track::Planner::heading(bout), kHillSpot, legA, hA, &cA) || !PL.leg(legA.back(), hA, kHillEnd, legB, hB, &cB)) {
        log::warnf("[hilltrack] the hill track: no way found from (%.0f, %.0f) by (%.0f, %.0f) to (%.0f, %.0f)", double(a1.x), double(a1.y), double(kHillSpot.x), double(kHillSpot.y), double(kHillEnd.x), double(kHillEnd.y));
        return;
    }
    std::vector<glm::vec2> way{ a0 };
    for (const glm::vec2& p : legA) way.push_back(p);
    for (size_t i = 1; i < legB.size(); ++i) way.push_back(legB[i]);
    way[1] = a1;                                                  // (the grid's cell of a1 is a1 within half a cell: the crossing stays straight)
    std::vector<glm::vec2> pts = resample(way, 2.0f);
    if (pts.size() < 20) return;
    {   // (the grid's steps rounded: a running mean, the straight crossing kept)
        const float straight = glm::distance(a0, a1);
        std::vector<glm::vec2> sm = pts;
        smooth(sm, 3, 4);
        float s = 0.0f;
        for (size_t i = 0; i < pts.size(); ++i) {
            if (i) s += glm::distance(pts[i], pts[i - 1]);
            const float keep_end = sstep(2.0f, 10.0f, glm::distance(pts[i], pts.back()));
            pts[i] = glm::mix(pts[i], sm[i], sstep(straight, straight + 14.0f, s) * keep_end);
        }
        pts = resample(pts, 3.0f);
    }
    const size_t m = pts.size();
    std::vector<float> hn(m);
    // (at the lane's crown - [roads 2026-12-05] not its shelf's outer edge, 23 cm lower: within 14 m of the bridge the
    //  ground is read from the field's 4 m texels as the shader reads it, and the texels of the lane - its crown, its
    //  asphalt - lifted the track's first metres 0.1 - 0.2 m over its own line and over the bridge's deck that starts
    //  there: the deck lay buried in the mouth. The track's line starts where the texels put the land - measured
    //  ([probe] line 12 at 0 m): from the shelf's edge the deck's first metre was 0.19 m under the land, from the
    //  asphalt's edge 0.11, 3 cm under the crown 0.07.)
    const float y0 = la.h;
    const float straight = glm::distance(a0, a1);
    const float y1 = Hn(a1);
    float s = 0.0f;
    for (size_t i = 0; i < m; ++i) {
        if (i) s += glm::distance(pts[i], pts[i - 1]);
        // (over the crossing: level from the lane to the far bank - a bridge is made where it stands over the water)
        hn[i] = s <= straight ? glm::mix(y0, std::max(y1, y0), sstep(0.0f, 1.0f, s / std::max(straight, 1.0f))) : Hn(pts[i]);
    }
    const std::vector<float> hs = cut_track::grade_profile(pts, hn, 0.12f, y0);
    Line S;
    S.k = kCutK;
    for (size_t i = 0; i < m; ++i) S.p.push_back(glm::vec3(pts[i].x, hs[i], pts[i].y));
    finish_line(S, kHillS0);
    float cut = 0.0f, fill = 0.0f;
    for (size_t i = 0; i < m; ++i) { const float d = Hn(pts[i]) - hs[i]; cut = std::max(cut, d); fill = std::max(fill, -d); }
    log::infof("[hilltrack] the hill track: from the castle lane at (%.1f, %.1f, %.1f) over the river (%.0f m of water) by the owner's spot (%.0f, %.0f) to the saddle (%.1f, %.1f, %.1f): "
               "%.0f m, steepest %.1f %%, tightest bend %.0f m, deepest cut %.1f m, highest fill %.1f m (plan costs %.0f + %.0f)",
               double(la.p.x), double(la.h), double(la.p.y), double(bland), double(kHillSpot.x), double(kHillSpot.y), double(S.p.back().x), double(S.p.back().y), double(S.p.back().z),
               double(S.s.back() - kHillS0), double(cut_track::steepest(pts, hs) * 100.0f), double(cut_track::tightest_radius(pts, 3)), double(cut), double(fill), double(cA), double(cB));
    {   // (its points every 60 m: where to look at it)
        std::string at;
        char b[64];
        for (size_t i = 0; i < m; i += 20) { std::snprintf(b, sizeof(b), " (%.0f, %.1f, %.0f)", double(S.p[i].x), double(S.p[i].y), double(S.p[i].z)); at += b; }
        log::infof("[hilltrack] every 60 m:%s", at.c_str());
    }
    g_hill_track = int(g_lines.size());
    g_lines.push_back(std::move(S));
    g_hill_T = glm::vec3(la.p.x, la.h, la.p.y); g_hill_out = bout; g_hill_km = lane.k;
}

// (ji: the course's point J; w: the unit vector to the south of it; `handed`: unused, kept for the caller)
void build_interchange(size_t ji, glm::vec2 w, float wl) {
    if (std::getenv("VIBE_NO_INTERCHANGE") || g_lines.size() < 3) return;
    const Line H = g_lines[0];                           // (copies: g_lines grows below)
    const Line B = g_lines[size_t(g_south_info.w)];
    if (ji + 1 >= H.p.size() || B.p.size() < 100) return;
    const float sJ = H.s[ji];
    constexpr float kR3Lane = 400.0f;                    // R3 leaves the course this far before J (the other three ramps: 330)
    if (sJ - (kR3Lane + 10.0f) < H.s.front() || sJ + 340.0f > H.s.back()) return;
    const glm::vec2 j0(H.p[ji].x, H.p[ji].z);
    glm::vec2 t = glm::normalize(glm::vec2(H.p[ji + 1].x - H.p[ji - 1].x, H.p[ji + 1].z - H.p[ji - 1].z));      // the way the course's metres run (west here)
    const float S0 = B.s.front();
    const glm::vec2 tB = line_at(B, S0 + 6.0f).t;        // the highway's own way (south)
    // points beside a line: from s0 to s1 (either way), o0 .. o1 metres to the side `side` points to
    auto beside = [](const Line& L, float s0, float s1, float o0, float o1, glm::vec2 side, std::vector<glm::vec2>& out) {
        const int n = std::max(1, int(std::abs(s1 - s0) / 4.0f));
        for (int i = (out.empty() ? 0 : 1); i <= n; ++i) {
            const float f = float(i) / float(n);
            const LineAt a = line_at(L, glm::mix(s0, s1, f));
            glm::vec2 nrm(-a.t.y, a.t.x);
            if (glm::dot(nrm, side) < 0.0f) nrm = -nrm;
            out.push_back(a.p + nrm * glm::mix(o0, o1, f));
        }
    };
    // a bend: from the last point, the way it was going, to b arriving the way tb points (a cubic)
    auto bend = [](glm::vec2 b, glm::vec2 tb, std::vector<glm::vec2>& out) {
        const glm::vec2 a = out.back(), ta = glm::normalize(out.back() - out[out.size() - 2]);
        const float len = glm::distance(a, b);
        const glm::vec2 m0 = ta * len, m1 = glm::normalize(tb) * len;
        const int n = std::max(4, int(len / 4.0f));
        for (int i = 1; i <= n; ++i) {
            const float x = float(i) / float(n), x2 = x * x, x3 = x2 * x;
            out.push_back((2.0f * x3 - 3.0f * x2 + 1.0f) * a + (x3 - 2.0f * x2 + x) * m0 + (-2.0f * x3 + 3.0f * x2) * b + (x3 - x2) * m1);
        }
    };
    auto side_pt = [](const Line& L, float s, float off, glm::vec2 side) {
        const LineAt a = line_at(L, s);
        glm::vec2 nrm(-a.t.y, a.t.x);
        if (glm::dot(nrm, side) < 0.0f) nrm = -nrm;
        return a.p + nrm * off;
    };
    // A SLIP LANE lies on the road's own shelf, which is level to 8 m from the centre line (kVerge): 4.4 m of
    // asphalt from 3.6 m to 8 m - over the road's edge line, which so ends where the lane begins.
    constexpr float kRampK = 0.42f;                      // a ramp's width: 4.6 m of asphalt (and over 0.39: terrain_rm_noise_road.glsl rm_hw_dh knows a ramp's shelf by it)
    constexpr float kEdge = 5.8f;                        // its centre line beside a highway
    constexpr float kIn = 5.8f;
    constexpr float kOut = 10.5f;                        // ... where it is clear of the highway (a flyover's parapet beside it)
    // (where the two ramps that make the highway's two lanes end on it: their outer edge lines on the highway's
    //  own - 5.1 m out - and a nose of gravel 1.9 m wide between them, which the highway's centre line takes over)
    constexpr float kLaneC = 3.15f;
    constexpr float kUp = 6.8f;                          // a flyover's surface over the road it crosses
    std::vector<glm::vec2> way[4];
    size_t mark[4] = {};                                 // (R3: the point where it crosses the highway)
    // R1: course eastbound -> south
    beside(H, sJ + 330.0f, sJ + 270.0f, kIn, kEdge, w, way[0]);
    beside(H, sJ + 270.0f, sJ + 150.0f, kEdge, kEdge, w, way[0]);
    bend(side_pt(B, S0 + 0.5f, kLaneC, t), tB, way[0]);
    beside(B, S0 + 0.5f, S0 + 14.0f, kLaneC, kLaneC, t, way[0]);      // (14 m onto the highway: a lip, not a gap)
    // R2: south (northbound) -> course eastbound
    beside(B, S0 + 140.0f, S0 + 80.0f, kIn, kEdge, -t, way[1]);
    beside(B, S0 + 80.0f, S0 + 20.0f, kEdge, kEdge, -t, way[1]);
    bend(side_pt(H, sJ - 150.0f, kEdge, w), -line_at(H, sJ - 150.0f).t, way[1]);
    beside(H, sJ - 150.0f, sJ - 270.0f, kEdge, kEdge, w, way[1]);
    beside(H, sJ - 270.0f, sJ - 330.0f, kEdge, kIn, w, way[1]);
    // R4: south (northbound) -> course westbound, over the course
    beside(B, S0 + 14.0f, S0 + 0.5f, kLaneC, kLaneC, -t, way[2]);
    { const glm::vec2 a = way[2].back(); for (float d = 4.0f; d <= 56.0f; d += 4.0f) way[2].push_back(a - w * d); }
    bend(side_pt(H, sJ + 235.0f, kEdge, -w), line_at(H, sJ + 235.0f).t, way[2]);
    beside(H, sJ + 235.0f, sJ + 270.0f, kEdge, kEdge, -w, way[2]);
    beside(H, sJ + 270.0f, sJ + 330.0f, kEdge, kIn, -w, way[2]);
    // R3: course westbound -> south, over the course, R2 and the highway
    // (2026-12-12, agent "exits": its lane on the course's shoulder began 24 m before it turns out to climb - 56 m of lane,
    //  taper included, to leave an 80 km/h road by. It begins 70 m earlier: 126 m. vibe_roadbake --junctions: >= 100.)
    beside(H, sJ - kR3Lane, sJ - 306.0f, kIn, kEdge, -w, way[3]);
    beside(H, sJ - 306.0f, sJ - 240.0f, kEdge, kOut, -w, way[3]);
    bend(line_at(H, sJ - 110.0f).p, t * 0.55f + w * 0.83f, way[3]);
    bend(j0 - t * 38.0f + w * 105.0f, t * 0.35f + w * 0.94f, way[3]);
    bend(line_at(B, S0 + 45.0f).p + t * 2.0f, t * 0.30f + w * 0.95f, way[3]);
    mark[3] = way[3].size() - 1;
    bend(side_pt(B, S0 + 285.0f, kEdge, t), tB, way[3]);          // (one bend into the edge: a taper after it made a kink)
    beside(B, S0 + 285.0f, S0 + 345.0f, kEdge, kIn, t, way[3]);

    for (int r = 0; r < 4; ++r) {
        std::vector<glm::vec2>& P = way[r];
        const size_t n = P.size();
        if (n < 12) continue;
        std::vector<float> u(n, 0.0f);
        for (size_t i = 1; i < n; ++i) u[i] = u[i - 1] + glm::distance(P[i], P[i - 1]);
        // where it is up: R4 round its crossing of the course; R3 from its crossing of the course to past the highway
        float u0 = 1e9f, u1 = -1e9f;
        if (r >= 2) {
            float best = 1e9f; size_t ic = 0;
            const size_t lim = r == 3 ? mark[3] : n;
            for (size_t i = 0; i < lim; ++i) { const float d = line_near(H, P[i]).d; if (d < best && u[i] > 60.0f && u[i] < u[n - 1] - 100.0f) { best = d; ic = i; } }
            u0 = u[ic] - 30.0f;
            u1 = r == 3 ? u[mark[3]] + 28.0f : u[ic] + 30.0f;
        }
        // THE POINTS' ORDER (not the traffic's way): where a ramp runs beside a road its points must run AGAINST
        // that road's. The field holds a signed distance per texel, of whichever road is nearest; between a
        // texel of the road and one of the ramp the shader reads a blend, and with both running the same way the
        // two distances have opposite signs - the blend passes through zero and a centre line's dashes are drawn
        // along the seam (seen: chevrons of paint where a ramp left the course). Run against each other they
        // have the same sign. The two flyovers were laid out the wrong way round for this: turned here.
        if (r >= 2) {
            std::reverse(P.begin(), P.end());
            const float U = u[n - 1], a0 = U - u1, a1 = U - u0;
            u0 = a0; u1 = a1;
            for (size_t i = 1; i < n; ++i) u[i] = u[i - 1] + glm::distance(P[i], P[i - 1]);
        }
        // [roads 2026-12-05] Where a ramp lies on the south highway's asphalt (its lip, the 14 m where it becomes or leaves a
        // lane of it) it climbs nothing: R4's climb to the course began 120 m before its crossing less 30, and that is
        // ON the lip - 0.27 m over the highway where the two lanes meet, a hump under R1's wheels beside it and a step of
        // 0.16 m where the ramp's shelf gave way to the highway's ([probe] line 2 at its start; "the R1 jolt").
        // (R4's only: R3 flies OVER the highway's first metres - with this its deck sagged where it crossed them, a step of
        //  0.29 m in its points: [probe] line 6 at 325 m, the car thrown at 20 m/s)
        auto on_B = [&](const LineNear& b) { return r != 2 ? 0.0f : (1.0f - sstep(kLaneC + 1.0f, 12.0f, b.d)) * (1.0f - sstep(S0 + 20.0f, S0 + 40.0f, b.s)); };      // (by the highway's first metres only: R3 comes down into it 285 m on)
        Line L;
        L.k = kRampK;
        L.ramp = true;
        for (size_t i = 0; i < n; ++i) {
            const LineNear a = line_near(H, P[i]), b = line_near(B, P[i]);
            float wa = 1.0f / ((a.d + 12.0f) * (a.d + 12.0f)), wb = 1.0f / ((b.d + 12.0f) * (b.d + 12.0f));
            wa *= wa; wb *= wb;                          // (beside one road the other counts for nothing: a slip lane is to the centimetre)
            const float dmin = std::min(a.d, b.d);
            // (on a road's shelf: 4 cm over its crown - the sheet then clears the shelf's fall from edge to edge)
            const float on_shelf = 1.0f - sstep(9.0f, 14.0f, dmin);
            float y = (a.h * wa + b.h * wb) / (wa + wb) + 0.04f * on_shelf - (1.0f - on_shelf) * cross_fall(std::min(dmin, kVerge)) * (1.0f - sstep(10.0f, 25.0f, dmin));
            // ([roads 2026-12-05] ON THE LIP - R1's and R4's 14 m that are a lane of the highway - the ground is the ramp's
            //  where it is the nearest road, from 2.2 m to the asphalt's edge: there its crown falls 4.8 % either way (its
            //  width class) over a highway that falls 2 % outwards, and behind the highway's first point (the nose between
            //  R1 and R4) its inner edge meets the highway's crown. 4 cm over the crown it stood 0.09 m over the highway's
            //  surface at its middle ([probe] line 2 at its start); 3 cm under it, its inner edge was a step of 0.13 m.
            //  At the crown's own height: 6 cm at most either way.)
            const float lip = (1.0f - sstep(kLaneC + 0.5f, kLaneC + 2.5f, b.d)) * (1.0f - sstep(S0 + 14.0f, S0 + 24.0f, b.s));
            y = glm::mix(y, b.h, lip);
            if (r >= 2) y += kUp * sstep(u0 - 150.0f, u0, u[i]) * (1.0f - sstep(u1, u1 + 150.0f, u[i])) * (1.0f - on_B(b));
            L.p.push_back(glm::vec3(P[i].x, y, P[i].y));
        }
        finish_line(L, kSouthS0 + 30000.0f + 3000.0f * float(r));
        // What each stretch is (Span::kind): a flyover over what it crosses, beside a road while it is climbing, and
        // wherever else its surface is well up and the land lies under it (where the land is HIGHER than the surface
        // - a hillside - it is a road in the ground and cuts its shelf: a deck there had the hill standing through
        // it); a slip lane on a road's shoulder; a cover where it parts from the road; else a road in the ground.
        {
            std::vector<uint8_t> f(n, 0);
            for (size_t i = 0; i < n; ++i) {
                const LineNear a = line_near(H, P[i]), b = line_near(B, P[i]);
                const float up = r >= 2 ? kUp * sstep(u0 - 150.0f, u0, u[i]) * (1.0f - sstep(u1, u1 + 150.0f, u[i])) * (1.0f - on_B(b)) : 0.0f;
                const float dmin = std::min(a.d, b.s < S0 + 1.0f ? 1e9f : b.d);          // (beside a road: not end to end with it)
                // (the land under it: a road's shelf within 9 m of that road, else the land as it lay. Beside the south
                //  highway the rule was "a deck wherever it is up and a road is within 20 m": the deck ran into the
                //  hillside the highway is cut through)
                const float land = std::min(a.d, b.d) < 9.0f ? (a.d < b.d ? a.h : b.h) : world_ground_height_natural(P[i].x, P[i].y, wl, 9);
                if (up > 0.5f && ((u[i] > u0 - 8.0f && u[i] < u1 + 8.0f) || land < L.p[i].y - 0.35f)) f[i] = 1;
                else f[i] = 3;                           // (on the ground: a sheet, all of it - Line::ramp)
            }
            for (size_t i = 0; i < n;) {                 // (a short stretch of ground between two decks: deck too)
                if (f[i]) { ++i; continue; }
                size_t j = i; while (j < n && !f[j]) ++j;
                if (i > 0 && j < n && u[j] - u[i] < 24.0f) for (size_t k = i; k < j; ++k) f[k] = f[i - 1];
                i = j;
            }
            // (a deck too short to be one is a sheet: dropped, it left a hole in the ramp)
            for (size_t i = 0; i < n;) {
                size_t j = i; while (j < n && f[j] == f[i]) ++j;
                if (f[i] == 1 && u[j - 1] - u[i] <= 30.0f) for (size_t k = i; k < j; ++k) f[k] = 3;
                i = j;
            }
            for (size_t i = 0; i < n;) {
                if (!f[i]) { ++i; continue; }
                size_t j = i; while (j < n && f[j] == f[i]) ++j;
                if (j - i >= 2) g_fly_spans.push_back({ uint32_t(g_lines.size()), L.s[i], L.s[j - 1], f[i] != 3, int(f[i]) });
                i = j;
            }
        }
        g_ix_len[r] = L.s.back() - L.s.front();
        g_ix_line[r] = int(g_lines.size());
        g_lines.push_back(std::move(L));
    }
}

float along_noise(float s) {
    const float i = std::floor(s), f = s - i;
    auto h = [](float x) { const float v = std::sin(x * 127.1f + 311.7f) * 43758.5453f; return v - std::floor(v); };
    const float u = f * f * (3.0f - 2.0f * f);
    return glm::mix(h(i), h(i + 1.0f), u);
}

// ---- THE BAKE (2026-12-10; engine/highway_roadnet.h) -------------------------------------------------------------------
// Every piece of state build() makes, visited in one order by one function for writing and for reading - so the two
// cannot drift apart. A NEW VARIABLE THAT build() SETS AND A QUERY READS GOES INTO walk(), and kBuilderVersion is
// bumped. Field by field (no struct is copied whole: padding bytes would make two equal networks differ).
// kBuilderVersion: bump it whenever the builder (or the land's formula under it) would make a different road from the
// same inputs - the shipped bake is then not used until `vibe_roadbake` has written it again (the test
// [roadbake] "the shipped bake" fails while a bake that claims today's inputs is not today's search).
constexpr uint32_t kBuilderVersion = 5;          // ( 5: home.paint - the slip lanes' outer lines taper out from the road's edge line, the gores are chevrons (2026-12-12, engine/ramp_taper.h); 2: a package road's `mouth` and the packages' bus stops - place_roads.h - are part of the state; 3: the bake also writes the ramps' paint, assets/world/home.paint - engine/road_paint.h; 4: the junctions round - drawn roads square and straight off their road (curve_through), the tower's and the hospital's side roads square with kSideMouth records)
constexpr uint32_t kBakeMagic = 0x42525656u;          // "VVRB"
constexpr uint32_t kBakeFormat = 1;
const char* g_source = "";                             // roadnet::source()

struct Writer {
    static constexpr bool reading = false;
    std::string b;
    bool ok = true;
    template <typename T> void v(T& x) { static_assert(std::is_trivially_copyable_v<T>); b.append(reinterpret_cast<const char*>(&x), sizeof(T)); }
    void flag(bool& x) { uint8_t u = x ? 1 : 0; v(u); }
    template <typename T> void vec(std::vector<T>& x) { uint32_t n = uint32_t(x.size()); v(n); if (n) b.append(reinterpret_cast<const char*>(x.data()), sizeof(T) * n); }
    void str(std::string& s) { uint32_t n = uint32_t(s.size()); v(n); b.append(s); }
    bool count(uint32_t& n, size_t) { v(n); return true; }
};
struct Reader {
    static constexpr bool reading = true;
    const char* p = nullptr; const char* e = nullptr;
    bool ok = true;
    bool need(size_t n) { if (!ok || size_t(e - p) < n) ok = false; return ok; }
    template <typename T> void v(T& x) { static_assert(std::is_trivially_copyable_v<T>); if (need(sizeof(T))) { std::memcpy(&x, p, sizeof(T)); p += sizeof(T); } }
    void flag(bool& x) { uint8_t u = 0; v(u); x = u != 0; }
    template <typename T> void vec(std::vector<T>& x) { uint32_t n = 0; v(n); if (!need(size_t(n) * sizeof(T))) return; x.resize(n); if (n) std::memcpy(x.data(), p, sizeof(T) * n); p += sizeof(T) * n; }
    void str(std::string& s) { uint32_t n = 0; v(n); if (!need(n)) return; s.assign(p, n); p += n; }
    bool count(uint32_t& n, size_t each) { v(n); return need(size_t(n) * each); }      // (a count no file of this size can hold: not read)
};
template <typename IO> void walk_jn(IO& io, Junction& J) {
    io.flag(J.on); io.v(J.kind); io.v(J.tag); io.v(J.stop_side); io.v(J.line); io.v(J.j); io.v(J.w); io.v(J.k); io.v(J.km); io.v(J.s0); io.v(J.flare);
    for (float& h : J.hs) io.v(h);
}
template <typename IO> void walk_spans(IO& io, std::vector<Span>& v) {
    uint32_t n = uint32_t(v.size());
    if (!io.count(n, 14)) return;
    if (IO::reading) v.resize(n);
    for (Span& s : v) { io.v(s.li); io.v(s.a); io.v(s.b); io.flag(s.land); io.v(s.kind); }
}
template <typename IO> void walk(IO& io) {
    uint32_t n = uint32_t(g_lines.size());
    if (!io.count(n, 20)) return;
    if (IO::reading) g_lines.assign(n, Line{});
    for (Line& L : g_lines) { io.vec(L.p); io.vec(L.s); io.v(L.k); io.vec(L.fly); io.flag(L.ramp); io.flag(L.square0); io.flag(L.flip); io.vec(L.sheet); }
    walk_spans(io, g_spans);
    walk_spans(io, g_fly_spans);
    io.v(g_ramp_box); io.v(g_junction); io.v(g_tightest);
    n = uint32_t(g_named.size());
    if (!io.count(n, 8)) return;
    if (IO::reading) g_named.assign(n, NamedRoad{});
    for (NamedRoad& r : g_named) { io.str(r.id); io.v(r.line); }
    io.v(g_lane_end); io.v(g_lane_end_dir); walk_jn(io, g_jn); io.v(g_south_len); io.v(g_south_info);
    n = uint32_t(g_jns.size());
    if (!io.count(n, 60)) return;
    if (IO::reading) g_jns.assign(n, Junction{});
    g_far_plain = -1;
    for (Junction& J : g_jns) walk_jn(io, J);
    for (int r = 0; r < 4; ++r) { io.v(g_ix_len[r]); io.v(g_ix_line[r]); }
    uint64_t gate = g_tower_gate_n; io.v(gate); g_tower_gate_n = size_t(gate);
    io.v(g_tower_road); io.v(g_hospital_road); io.v(g_shoreside_road); io.v(g_depot_road);
    io.vec(g_south_pts); io.vec(g_south_hs);
    io.v(g_quarry_road); io.v(g_mine_stop); io.flag(g_mine_stop_on); io.flag(g_mine_stop_bay); io.v(g_quarry_T); io.v(g_quarry_out); io.v(g_power_road);
    n = uint32_t(g_pkg_roads.size());
    if (!io.count(n, 17)) return;
    if (IO::reading) g_pkg_roads.assign(n, PkgRoad{});
    for (PkgRoad& r : g_pkg_roads) { io.v(r.line); io.v(r.end_width); io.str(r.id); io.flag(r.own_mouth); io.v(r.mouth); }
    n = uint32_t(g_bus_places.size());
    if (!io.count(n, 33)) return;
    if (IO::reading) g_bus_places.assign(n, BusPlace{});
    for (BusPlace& b : g_bus_places) { io.str(b.id); io.v(b.line); io.v(b.at); io.flag(b.bay); io.v(b.dest); }
    io.v(g_road_count); io.v(g_track_loop); io.v(g_track_access); io.v(g_track_pit); io.v(g_track_T); io.v(g_track_out);
    io.v(g_hill_track); io.v(g_wl); io.flag(g_pull_on); io.v(g_pull_c); io.v(g_pull_along); io.v(g_pull_out); io.v(g_hill_T); io.v(g_hill_out); io.v(g_hill_km);
}
std::string state_bytes() { Writer w; walk(w); return std::move(w.b); }
bool read_state(std::string_view bytes) {
    Reader r; r.p = bytes.data(); r.e = bytes.data() + bytes.size();
    walk(r);
    return r.ok && r.p == r.e;
}
// (the state before any build: what reset() goes back to - made at static initialisation, after every variable above)
const std::string g_pristine = state_bytes();

uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const auto* c = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) { h ^= c[i]; h *= 1099511628211ull; }
    return h;
}
uint64_t fnv_str(uint64_t h, std::string_view s) { const uint64_t n = s.size(); h = fnv(h, &n, sizeof n); return fnv(h, s.data(), s.size()); }

// The hooks that change what build() makes (the test holds this file's getenv calls to this list).
const std::vector<const char*> kBakeHooks = {
    "VIBE_NO_AIRFIELD", "VIBE_NO_BRIDGES", "VIBE_NO_BUS_BAY", "VIBE_NO_DIRT_MOUTH", "VIBE_NO_GATE_ROAD", "VIBE_NO_HILL_PULLOUT",
    "VIBE_NO_HILL_TRACK", "VIBE_NO_HOSPITAL", "VIBE_NO_INTERCHANGE", "VIBE_NO_JUNCTION", "VIBE_NO_LANE", "VIBE_NO_LAUNCH_MOUTH",
    "VIBE_NO_MINE_STOP", "VIBE_NO_PIT_LANE", "VIBE_NO_POWER", "VIBE_NO_QUARRY_ROAD", "VIBE_NO_ROAD_END", "VIBE_NO_SHORESIDE",
    "VIBE_NO_SIDE_MOUTH", "VIBE_NO_SOUTH_HIGHWAY", "VIBE_SOUTH_BEND", "VIBE_NO_STATION_GAP", "VIBE_NO_WORKS_DEPOT", "VIBE_NO_TRACK",
};
// (not in it: VIBE_OLD_BRIDGE_ENDS - read by the queries, not by build; VIBE_ROAD_BAKE / _VERIFY - this file's own)

uint64_t inputs_signature(float water_level) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &kBuilderVersion, sizeof kBuilderVersion);
    h = fnv(h, &water_level, sizeof water_level);
    for (const char* k : kBakeHooks) { const char* e = std::getenv(k); h = fnv_str(h, k); h = fnv_str(h, e ? std::string_view(e) : std::string_view("\x01unset")); }
    // the land: home's level file (its ground shapes) and every place package's blocks and roads, in the order the
    // builder reads them (by id); the race track's file
    const res::Blob lvl = res::read("asset:world/home.places");
    h = fnv_str(h, lvl.ok ? lvl.text() : std::string_view("\x01none"));
    for (const place_package::Record& r : place_package::records()) { h = fnv_str(h, r.id); h = fnv_str(h, r.places_text); h = fnv_str(h, r.roads_text); }
    const res::Blob trk = res::read("asset:world/home.track");
    h = fnv_str(h, trk.ok ? trk.text() : std::string_view("\x01none"));
    return h;
}

void log_named_roads() {
    for (const NamedRoad& n : g_named) {
        const Line& L = g_lines[size_t(n.line)];
        log::infof("[highway] road %-22s line %2d, %4zu points, %6.0f m from (%.3f, %.3f, %.3f), print %016llx", n.id.c_str(), n.line, L.p.size(), double(L.s.back() - L.s.front()), double(L.p.front().x), double(L.p.front().y), double(L.p.front().z), static_cast<unsigned long long>(print_of(L)));
    }
}

// The file: magic, format, the inputs' signature, the water level, the state's length, its FNV, the state.
struct BakeHead { uint32_t magic, format; uint64_t sig; float water; uint32_t pad; uint64_t len, sum; };
static_assert(sizeof(BakeHead) == 40);
bool load_bake(const std::vector<uint8_t>& file, float water_level, std::string* why, bool any_inputs = false) {
    auto fail = [&](const char* w) { if (why) *why = w; return false; };
    BakeHead H{};
    if (file.size() < sizeof H) return fail("not a road bake: too short");
    std::memcpy(&H, file.data(), sizeof H);
    if (H.magic != kBakeMagic) return fail("not a road bake");
    if (H.format != kBakeFormat) return fail("another format of bake");
    if (H.len != file.size() - sizeof H) return fail("cut short");
    const std::string_view st(reinterpret_cast<const char*>(file.data()) + sizeof H, size_t(H.len));
    if (fnv(1469598103934665603ull, st.data(), st.size()) != H.sum) return fail("damaged (its checksum)");
    if (H.water != water_level) return fail("made for another water level");
    if (!any_inputs && H.sig != inputs_signature(water_level)) return fail("its inputs changed: the builder's version, a hook, home.places, a place package's places or roads, or the race track");
    if (!read_state(st)) { read_state(g_pristine); return fail("its state could not be read"); }
    return true;
}

void index_all() { g_grid.clear(); for (uint32_t li = 0; li < g_lines.size(); ++li) index_line(li); }

}  // namespace

bool ready() { return g_ready.load(std::memory_order_acquire); }

void add_line(const std::vector<glm::vec3>& pts, float s0, float width) {
    if (pts.size() < 2) return;
    Line L;
    L.p = pts;
    L.k = std::clamp(width, 0.1f, 2.0f);
    finish_line(L, s0);
    g_lines.push_back(std::move(L));
    index_line(uint32_t(g_lines.size() - 1));
}

static void search_network(float water_level);

// THE NETWORK AT START-UP (2026-12-10): read from the bake (engine/highway_roadnet.h) when it was made from today's inputs,
// else searched as before - with a line in the log that says why.
void build(float water_level) {
    std::lock_guard<std::mutex> lk(g_build_mutex);
    if (g_ready.load()) return;
    const char* use = std::getenv("VIBE_ROAD_BAKE");          // VIBE_ROAD_BAKE=0: the road network is always searched, the baked file (assets/world/home.roadnet) is not read
    const bool verify = std::getenv("VIBE_ROAD_BAKE_VERIFY") != nullptr;      // VIBE_ROAD_BAKE_VERIFY=1: the roads are searched (timed), then read from the baked file as usual (timed) and the two states compared bit for bit in the log; the game goes on with the file's
    std::string searched;
    if (verify) {
        search_network(water_level);
        searched = state_bytes();
        read_state(g_pristine); g_grid.clear(); g_road_defs.clear();
    }
    if (!(use && use[0] == '0')) {
        const auto t0 = std::chrono::steady_clock::now();
        const res::Blob b = res::read(roadnet::kFile);
        std::string why = b.ok ? std::string() : "not there";
        if (b.ok && load_bake(b.bytes, water_level, &why)) {
            index_all();
            g_source = "bake";
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            log_named_roads();
            double km = 0.0; size_t pts = 0;
            for (const Line& L : g_lines) { if (!L.s.empty()) km += double(L.s.back() - L.s.front()) * 0.001; pts += L.p.size(); }
            log::infof("[highway] the network: read from %s in %.1f ms (its inputs' signature checked, the cell index made; no search), %zu lines, %.1f km, %zu points, %zu junction records",
                       b.path.c_str(), ms, g_lines.size(), km, pts, g_jns.size());
            if (verify) {
                const std::string mine = state_bytes();
                size_t first = 0;
                while (first < mine.size() && first < searched.size() && mine[first] == searched[first]) ++first;
                log::infof("[highway] VERIFY: the searched network is %s the baked file's (%zu / %zu bytes of state)%s", mine == searched ? "BIT FOR BIT" : "NOT",
                           searched.size(), mine.size(), mine == searched ? "" : (" - first difference at byte " + std::to_string(first)).c_str());
            }
            g_ready.store(true, std::memory_order_release);
            return;
        }
        log::warnf("[highway] the baked road network %s is not used - %s: the roads are searched (vibe_roadbake writes it again)", res::where(roadnet::kFile).c_str(), why.c_str());
    }
    if (verify) read_state(g_pristine);
    search_network(water_level);
    g_source = "search";
    g_ready.store(true, std::memory_order_release);
}

static void search_network(float water_level) {
    g_wl = water_level;
    // (the route and its heights from the land as it was before the service station: terrain.h)
    struct NoStation { NoStation() { world_ground_without_station(true); } ~NoStation() { world_ground_without_station(false); } } no_station;
    const auto t_build = std::chrono::steady_clock::now();      // (what the network costs at start-up: the log line at the end - 2026-12-10, the streamed highways' "measure first")
    // ---- the course ----
    // One closed road round home: along the coast past the launch pad, round the castle's
    // country on the far side, through the mountains and back - some 12 km. Its line is FOUND,
    // not drawn: of all the ways round, the cheapest by a cost that a road engineer would
    // recognise (below), by dynamic programming over a polar grid about home - 720 bearings, a
    // radius every 40 m between the edge of the home tile (whose ground is a bake: the road
    // keeps out) and 2.7 km. The same search gives the same road every run.
    //   a place costs:  water (a river is crossed where it must be; the sea is not), ground
    //                   that falls away sideways, great height; and it earns for running by
    //                   the shore
    //   a step costs:   its length, the height it gains or loses, the swerve
    const glm::vec2 pad(kLaunchRoadX, kLaunchSiteZ);       // (terrain.h: where the pad stood when the road was planned - the road stays)
    const glm::vec2 gate(kLaunchRoadX + 96.0f, kLaunchSiteZ - 13.0f);      // it passes the pad's seaward edge
    constexpr int   kA = 720;
    constexpr float kR0 = 1220.0f, kR1 = 2700.0f, kDr = 40.0f;
    constexpr int   kNr = int((kR1 - 1150.0f) / kDr) + 1;
    constexpr float kTau = 6.2831853f;
    auto dir_of = [&](int a) { const float th = kTau * float(a) / float(kA); return glm::vec2(std::cos(th), std::sin(th)); };
    auto rmin_of = [&](int a) { const glm::vec2 d = dir_of(a); return kR0 / std::max(std::abs(d.x), std::abs(d.y)); };     // (a square: the home tile)
    auto pos_of = [&](int a, int j) { return dir_of(a) * (rmin_of(a) + kDr * float(j)); };
    auto Hn = [&](glm::vec2 p) { return world_ground_height_natural(p.x, p.y, water_level, 6); };
    const float kInf = 1e9f;
    std::vector<float> node(size_t(kA) * kNr, kInf), hgt(size_t(kA) * kNr, 0.0f);
    for (int a = 0; a < kA; ++a)
        for (int j = 0; j < kNr; ++j) {
            const glm::vec2 p = pos_of(a, j);
            if (glm::length(p) > kR1) continue;
            const float h = Hn(p);
            hgt[size_t(a) * kNr + j] = h;
            float c = 0.0f;
            if (h < water_level + 1.5f) c += 600.0f;                                   // water
            const glm::vec2 d = dir_of(a);
            c += 60.0f * std::abs(Hn(p + d * 30.0f) - Hn(p - d * 30.0f)) / 60.0f;      // side slope (the road runs round)
            c += 2.0f * std::max(h - water_level - 85.0f, 0.0f);                       // not over the tops
            const float v = world_continent_home(p.x, p.y);
            if (v > 0.003f && v < 0.05f) c -= 14.0f * (1.0f - (v - 0.003f) / 0.047f);  // the shore
            if (glm::distance(p, pad) < 90.0f) c = kInf;                               // (not across the apron)
            node[size_t(a) * kNr + j] = c;
        }
    // The bearing of the gate, and the ring radius nearest it: the search starts and ends there.
    int a0 = int(std::round(std::atan2(gate.y, gate.x) / kTau * float(kA)));
    a0 = (a0 % kA + kA) % kA;
    const int j0 = std::clamp(int(std::round((glm::length(gate) - rmin_of(a0)) / kDr)), 0, kNr - 1);
    std::vector<float> cost(size_t(kA + 1) * kNr, kInf);
    std::vector<int8_t> from(size_t(kA + 1) * kNr, 0);
    cost[size_t(j0)] = 0.0f;
    for (int s = 1; s <= kA; ++s) {
        const int a = (a0 + s) % kA, ap = (a0 + s - 1) % kA;
        for (int j = 0; j < kNr; ++j) {
            if (s == kA && j != j0) continue;                                          // (back at the gate)
            const float nc = node[size_t(a) * kNr + j];
            if (nc >= kInf) continue;
            const glm::vec2 p = pos_of(a, j);
            for (int dj = -1; dj <= 1; ++dj) {
                const int k = j + dj;
                if (k < 0 || k >= kNr) continue;
                const float pc = cost[size_t(s - 1) * kNr + k];
                if (pc >= kInf) continue;
                const float len = glm::distance(p, pos_of(ap, k));
                const float c = pc + nc + len * 0.5f + 3.0f * std::abs(hgt[size_t(a) * kNr + j] - hgt[size_t(ap) * kNr + k]) + (dj ? 6.0f : 0.0f);
                if (c < cost[size_t(s) * kNr + j]) { cost[size_t(s) * kNr + j] = c; from[size_t(s) * kNr + j] = int8_t(dj); }
            }
        }
    }
    std::vector<glm::vec2> raw;
    if (cost[size_t(kA) * kNr + j0] < kInf) {
        int j = j0;
        for (int s = kA; s >= 1; --s) {
            raw.push_back(pos_of((a0 + s) % kA, j));
            j += from[size_t(s) * kNr + j];
        }
        std::reverse(raw.begin(), raw.end());
    }
    if (raw.size() > 100) {
        // A road's curves, not a grid's: the line is smoothed (bends shorter than a few hundred
        // metres go), set out in 20 m steps, and relaxed wherever it turns tighter than
        // kMinRadius.
        // (and it keeps clear of the launch pad's apron: smoothing pulled it across)
        auto clear_pad = [&](std::vector<glm::vec2>& v) {
            for (int it = 0; it < 6; ++it) {
                for (glm::vec2& p : v) {
                    const glm::vec2 d = p - pad;
                    const float l = glm::length(d);
                    if (l < 96.0f && l > 1e-3f) p = pad + d * (96.0f / l);
                }
                smooth_loop(v, 2, 1);
            }
        };
        smooth_loop(raw, 10, 4);
        clear_pad(raw);
        std::vector<glm::vec2> pts = resample_loop(raw, 20.0f);
        smooth_loop(pts, 3, 2);
        clear_pad(pts);
        const float kMinRadius = 120.0f;
        const size_t n = pts.size();
        auto at = [&](size_t i) -> glm::vec2& { return pts[i % n]; };
        auto radius_at = [&](size_t i) {
            const glm::vec2 a = at(i + n - 1), b = at(i), c = at(i + 1);
            const float area2 = std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
            return area2 < 1e-6f ? 1e9f : glm::distance(a, b) * glm::distance(b, c) * glm::distance(c, a) / (2.0f * area2);
        };
        for (int it = 0; it < 600; ++it) {
            bool tight = false;
            std::vector<glm::vec2> nx = pts;
            for (size_t i = 0; i < n; ++i) {
                if (radius_at(i) >= kMinRadius) continue;
                tight = true;
                for (size_t k = i + n - 6; k <= i + n + 6; ++k)
                    nx[k % n] = glm::mix(pts[k % n], 0.5f * (pts[(k + n - 1) % n] + pts[(k + 1) % n]), 0.5f);
            }
            if (!tight) break;
            pts.swap(nx);
        }
        pts = resample_loop(pts, 20.0f);
        const size_t m = pts.size();
        // The surface follows the land: the natural ground under the line, with only the bumps
        // shorter than a car smoothed off, never lower than 3 m over the water (a river or a
        // cove is crossed on fill) - and no steeper than a road can be (kGrade). Where the land
        // is steeper than that along the line, the road climbs at its limit: the top of the
        // rise is cut into and the foot filled, by equal measure.
        const float kGrade = 0.10f;                               // 10 %
        std::vector<float> hs(m);
        for (size_t i = 0; i < m; ++i)
            hs[i] = std::max(world_ground_height_natural(pts[i].x, pts[i].y, water_level, 9), water_level + 3.0f);
        smooth_loop(hs, 2, 2);
        {
            const float g = kGrade * 20.0f;                       // (points are 20 m apart)
            std::vector<float> up = hs, dn = hs;
            // `up`: the lowest profile at or above the land that keeps the grade; `dn`: the
            // highest one at or below it. Their mean keeps the grade too. (Twice round: a loop.)
            for (size_t q = 1; q < 2 * m + 1; ++q) { const size_t i = q % m, p = (q - 1) % m; up[i] = std::max(up[i], up[p] - g); dn[i] = std::min(dn[i], dn[p] + g); }
            for (size_t q = 2 * m; q-- > 0;) { const size_t i = q % m, p = (q + 1) % m; up[i] = std::max(up[i], up[p] - g); dn[i] = std::min(dn[i], dn[p] + g); }
            for (size_t i = 0; i < m; ++i) hs[i] = std::max(0.5f * (up[i] + dn[i]), water_level + 3.0f);
        }
        smooth_loop(hs, 3, 2);                                    // (crests and dips rounded: a vertical curve, not a kink)
        // Past the launch pad it runs at the pad's own level.
        for (size_t i = 0; i < m; ++i)
            hs[i] = glm::mix(kLaunchSiteH, hs[i], sstep(130.0f, 420.0f, glm::distance(pts[i], pad)));
        // The line: a smooth closed curve through these points (Catmull-Rom), in 4 m pieces.
        Line L;
        auto P3 = [&](size_t i) { return glm::vec3(pts[i % m].x, hs[i % m], pts[i % m].y); };
        for (size_t i = 0; i < m; ++i) {
            const glm::vec3 p0 = P3(i + m - 1), p1 = P3(i), p2 = P3(i + 1), p3 = P3(i + 2);
            for (int k = 0; k < 5; ++k) {
                const float t = float(k) / 5.0f, t2 = t * t, t3 = t2 * t;
                L.p.push_back(0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3));
            }
        }
        L.p.push_back(L.p.front());                               // (closed)
        finish_line(L, 0.0f);
        // No road is laid dead level: the surface rises and falls a hand's width over tens of
        // metres (how the base settled), and a finger's over a car's length. A function of the
        // metres along the road - the same every run - fading out where the road meets the pad
        // and where the loop closes.
        {
            const float total = L.s.back();
            for (size_t i = 0; i < L.p.size(); ++i) {
                const float s = L.s[i];
                float k = sstep(110.0f, 260.0f, glm::distance(glm::vec2(L.p[i].x, L.p[i].z), pad));
                k *= sstep(0.0f, 60.0f, std::min(s, total - s));
                L.p[i].y += k * (0.11f * (along_noise(s / 47.0f) - 0.5f) * 2.0f + 0.035f * (along_noise(s / 13.0f + 91.0f) - 0.5f) * 2.0f);
            }
        }
        {   // (for the log: how tight the tightest bend is, and where)
            float rmin = 1e9f; size_t where = 0;
            for (size_t i = 5; i + 5 < L.p.size(); i += 5) {
                const glm::vec2 a(L.p[i - 5].x, L.p[i - 5].z), b(L.p[i].x, L.p[i].z), c(L.p[i + 5].x, L.p[i + 5].z);
                const float area2 = std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
                const float r = area2 < 1e-6f ? 1e9f : glm::distance(a, b) * glm::distance(b, c) * glm::distance(c, a) / (2.0f * area2);
                if (r < rmin) { rmin = r; where = i; }
            }
            g_tightest = glm::vec4(L.p[where], rmin);
        }
        g_named.clear();
        name_road("course", int(g_lines.size()));
        g_lines.push_back(std::move(L));
        // (where the road passes the pad: the zero of point_along)
        const Line& H = g_lines[0];
        size_t jn = 0; float best = 1e30f;
        for (size_t i = 0; i < H.p.size(); ++i) {
            const float d2 = glm::dot(glm::vec2(H.p[i].x, H.p[i].z) - pad, glm::vec2(H.p[i].x, H.p[i].z) - pad);
            if (d2 < best) { best = d2; jn = i; }
        }
        g_junction = int(jn);
    }
    g_fly_spans.clear();
    read_road_defs();                   // (the place packages' roads files: every road that is not a highway of the level's)
    build_castle_lane(water_level);
    build_south_highway(water_level);   // (and the roads that leave it: build_data_roads("south"))
    build_data_roads("course", water_level);      // (the roads off the course - the haul road, the power station's, the shopping centre's: before the tracks, as every road)
    build_hill_track(water_level);       // (the dirt track up from the castle lane: a road like the others - before the race track's lines)
    build_tracks();                     // (the race track's lines: after every road - line_count)
    build_pit_lane();                   // (and its pit lane's)
    // The junctions (highway.h Junction): the castle lane's, then the airfield's mouth - its access
    // road (a model on the airfield's terrace, airfield.h) meets the coast road at the gate's z.
    g_jns.clear();
    g_far_plain = -1;
    if (g_jn.on) g_jns.push_back(g_jn);
    if (!g_lines.empty() && !std::getenv("VIBE_NO_JUNCTION") && !std::getenv("VIBE_NO_AIRFIELD")) {
        const Line& H = g_lines[0];
        for (size_t i = 0; i + 1 < H.p.size(); ++i) {
            const glm::vec3 a = H.p[i], b = H.p[i + 1];
            if ((a.z - airfield::kGateZ) * (b.z - airfield::kGateZ) > 0.0f || std::abs(b.z - a.z) < 1e-4f) continue;
            const float f = (airfield::kGateZ - a.z) / (b.z - a.z);
            const glm::vec3 p = glm::mix(a, b, f);
            if (p.x < airfield::kGateX || p.x > airfield::kGateX + 200.0f) continue;
            Junction J;
            J.tag = Junction::kTagAirfield;
            J.on = true; J.kind = Junction::kMouth; J.line = -1;
            J.j = glm::vec2(p.x, p.z); J.w = glm::vec2(-1.0f, 0.0f);      // (the access road runs straight west along z = kGateZ)
            J.k = 6.0f / kPaved;                                           // (12 m of asphalt: two lanes)
            J.stop_side = -1.0f;                                           // (the half that drives east, up to the highway: v < 0)
            for (float& h : J.hs) h = p.y;
            g_jns.push_back(J);
            break;
        }
    }
    // ... and the launch site's access road (2026-12-04; vk_engine/rocket.cpp place_parking: a slab of asphalt 7.2 m
    // wide along z = kLaunchSiteZ - 96, from the car park east to the coast road). It had no record: its mesh lapped
    // 0.9 m onto the coast road instead - a lighter patch with a lip, the coast road's edge line running on behind
    // it. A mouth as the airfield's: the ground draws the junction's paving and corners and breaks the edge line.
    // VIBE_NO_LAUNCH_MOUTH=1: none (as before).
    if (!g_lines.empty() && !std::getenv("VIBE_NO_JUNCTION") && !std::getenv("VIBE_NO_LAUNCH_MOUTH") && int(g_jns.size()) < kJnMax) {
        const Line& H = g_lines[0];
        const float zc = kLaunchSiteZ - 96.0f;
        for (size_t i = 0; i + 1 < H.p.size(); ++i) {
            const glm::vec3 a = H.p[i], b = H.p[i + 1];
            if ((a.z - zc) * (b.z - zc) > 0.0f || std::abs(b.z - a.z) < 1e-4f) continue;
            const glm::vec3 p = glm::mix(a, b, (zc - a.z) / (b.z - a.z));
            if (p.x < kLaunchSiteX + 70.0f || p.x > kLaunchSiteX + 290.0f) continue;
            Junction J;
            J.on = true; J.kind = Junction::kMouth; J.tag = Junction::kTagLaunch; J.line = -1;
            J.j = glm::vec2(p.x, p.z); J.w = glm::vec2(-1.0f, 0.0f);      // (the access road runs straight west)
            J.k = 3.6f / kPaved;                                           // (7.2 m of asphalt)
            J.stop_side = -1.0f;                                           // (the half that drives east, up to the coast road)
            for (float& h : J.hs) h = p.y;
            g_jns.push_back(J);
            break;
        }
    }
    // ... and the service station's way in and out (highway.h Junction kGap; tools/gasstation/make_gasstation.py: a
    // flared mouth 28 m wide at the road, about the station's z): the coast road's edge line in dashes across it.
    if (!g_lines.empty() && !std::getenv("VIBE_NO_JUNCTION") && !std::getenv("VIBE_NO_STATION_GAP") && int(g_jns.size()) < kJnMax) {
        const Line& H = g_lines[0];
        for (size_t i = 0; i + 1 < H.p.size(); ++i) {
            const glm::vec3 a = H.p[i], b = H.p[i + 1];
            if ((a.z - kStationZ) * (b.z - kStationZ) > 0.0f || std::abs(b.z - a.z) < 1e-4f) continue;
            const glm::vec3 p = glm::mix(a, b, (kStationZ - a.z) / (b.z - a.z));
            if (p.x < kStationEdge || p.x > kStationEdge + 60.0f) continue;
            Junction J;
            J.on = true; J.kind = Junction::kGap; J.line = -1;
            J.j = glm::vec2(p.x, p.z); J.w = glm::vec2(-1.0f, 0.0f);      // (the station lies west of the road)
            J.k = 14.0f / kPaved;                                          // (the mouth's half width at the road: the script's HALF1)
            for (float& h : J.hs) h = p.y;
            g_jns.push_back(J);
            break;
        }
    }
    // ... and the mouth of the quarry's dirt road (highway.h Junction kDirtMouth; VIBE_NO_DIRT_MOUTH=1: none -
    // the mouth as the field alone gives it).
    // ... and where the tower road ends at the car park's slab (highway.h Junction kEnd): open paving beyond.
    if (g_tower_road >= 0 && g_tower_gate_n > 0 && g_tower_gate_n < g_lines[size_t(g_tower_road)].p.size() && !std::getenv("VIBE_NO_JUNCTION") && !std::getenv("VIBE_NO_ROAD_END") && int(g_jns.size()) < kJnMax) {
        Junction J;
        J.on = true; J.kind = Junction::kEnd; J.line = -1;
        J.j = glm::vec2(kTowerX + 104.0f, kTowerZ); J.w = glm::vec2(-1.0f, 0.0f);      // (the slab's east edge - make_tower.py -, the car park lies west of it)
        J.k = 220.0f / kPaved;
        for (float& h : J.hs) h = kTowerH;
        g_jns.push_back(J);
    }
    // ... and where the castle lane ends at its car park's slab (2026-12-10; terrain.h kCastlePark, rocket.cpp
    // place_castle_parking): a kEnd with a BELL MOUTH (highway.h end_mouth_out). Before, the lane's round end lay
    // under a 3 m box of mesh asphalt as wide as the gate - a lip, the field's fan of wheel tracks on it, a narrow
    // slot between two kerbs. Now the ground draws the road through, widening with 3 m corners to the slab's edge,
    // and the slab dives under it there (road_joins fit_mesh). VIBE_NO_ROAD_END=1: none.
    if (g_lane_end != glm::vec3(0.0f) && !std::getenv("VIBE_NO_JUNCTION") && !std::getenv("VIBE_NO_ROAD_END") && int(g_jns.size()) < kJnMax) {
        Junction J;
        J.on = true; J.kind = Junction::kEnd; J.line = -1;
        J.j = glm::vec2(kCastlePark[2], g_lane_end.z); J.w = glm::vec2(-1.0f, 0.0f);      // (the slab's east edge; the lane arrives along -x)
        J.flare = kLaneMouthR;
        J.k = (kPaved * kLaneWidth + kLaneMouthR + 0.5f) / kPaved;                      // (the open paving beyond: the mouth's width at the slab)
        for (float& h : J.hs) h = g_lane_end.y;
        g_jns.push_back(J);
    }
    if (g_quarry_road >= 0 && !std::getenv("VIBE_NO_JUNCTION") && !std::getenv("VIBE_NO_DIRT_MOUTH") && int(g_jns.size()) < kJnMax) {
        Junction J;
        J.on = true; J.kind = Junction::kDirtMouth; J.line = g_quarry_road;
        J.j = glm::vec2(g_quarry_T.x, g_quarry_T.z); J.w = g_quarry_out;
        J.k = kDirtK; J.s0 = kQuarryS0 - 7.0f;                           // (its line starts 7 m from J)
        for (float& h : J.hs) h = g_quarry_T.y;
        g_jns.push_back(J);
    }
    // ... and Shoreside's road on the south highway (highway.h Junction kSideMouth; VIBE_NO_SIDE_MOUTH=1: the field's raw union).
    if (g_shoreside_road >= 0 && !std::getenv("VIBE_NO_JUNCTION") && !std::getenv("VIBE_NO_SIDE_MOUTH") && int(g_jns.size()) < kJnMax) {
        const Line& S = g_lines[size_t(g_shoreside_road)];
        if (S.p.size() > 3) {
            const glm::vec2 p0(S.p[0].x, S.p[0].z), p1(S.p[1].x, S.p[1].z);
            Junction J;
            J.on = true; J.kind = Junction::kSideMouth; J.line = g_shoreside_road;
            J.w = glm::normalize(p1 - p0); J.j = p0 - J.w * 7.0f;       // (its line starts 7 m from the highway's centre line, square to it)
            J.k = S.k; J.s0 = S.s[0] - 7.0f;
            for (float& h : J.hs) h = S.p[0].y;
            g_jns.push_back(J);
            log::infof("[highway] Shoreside's road meets the south highway at (%.0f, %.1f, %.0f), leaving it toward (%.2f, %.2f)", double(J.j.x), double(S.p[0].y), double(J.j.y), double(J.w.x), double(J.w.y));
        }
    }
    // ... and the works depot's road, the tower's and the hospital's on the south highway (the same kind; VIBE_NO_SIDE_MOUTH=1:
    // none. The tower's and the hospital's since 2026-12-11: their mouths were the field's raw union of two lines).
    for (int li : { g_depot_road, g_tower_road, g_hospital_road }) {
        if (li < 0 || std::getenv("VIBE_NO_JUNCTION") || std::getenv("VIBE_NO_SIDE_MOUTH") || int(g_jns.size()) >= kJnMax) continue;
        const Line& S = g_lines[size_t(li)];
        if (S.p.size() > 3) {
            const glm::vec2 p0(S.p[0].x, S.p[0].z), p1(S.p[1].x, S.p[1].z);
            Junction J;
            J.on = true; J.kind = Junction::kSideMouth; J.line = li;
            if (li == g_tower_road) J.stop_side = 2.0f;                  // (the tower's T has traffic lights - signals.cpp paints their stop line: no give-way dashes)
            J.w = glm::normalize(p1 - p0); J.j = p0 - J.w * 7.0f;
            J.k = S.k; J.s0 = S.s[0] - 7.0f;
            for (float& h : J.hs) h = S.p[0].y;
            g_jns.push_back(J);
        }
    }
    // THE BUS'S PLACE BY THE MINE ROAD, and its bay (highway.h Junction kBay). 75 m along the coast road from where
    // the haul road leaves it - the bay's taper ends 39 m short of that T -, on the side of the T where the ground
    // beside the road lies flatter (a stop either side of the road needs both verges).
    g_mine_stop_on = false; g_mine_stop_bay = false;
    if (g_quarry_road >= 0 && !g_lines.empty() && g_lines[0].p.size() > 8 && !std::getenv("VIBE_NO_MINE_STOP")) {
        const std::vector<glm::vec3>& C = g_lines[0].p;
        auto xz = [](glm::vec3 p) { return glm::vec2(p.x, p.z); };
        const glm::vec2 T(g_quarry_T.x, g_quarry_T.z);
        size_t t0 = 0; float bd = 1e30f;
        for (size_t i = 0; i < C.size(); ++i) { const float d = glm::distance(xz(C[i]), T); if (d < bd) { bd = d; t0 = i; } }
        float best = 1e30f; size_t at = 0;
        for (int dir : { 1, -1 }) {
            long i = long(t0); float gone = 0.0f;
            while (gone < 75.0f && i + dir > 0 && i + dir < long(C.size()) - 1) { gone += glm::distance(xz(C[size_t(i)]), xz(C[size_t(i + dir)])); i += dir; }
            if (gone < 75.0f) continue;
            float rough = 0.0f;
            for (long k = -6; k <= 6; ++k) {
                const size_t j = size_t(std::clamp(i + k, 1L, long(C.size()) - 2));
                const glm::vec2 d = glm::normalize(xz(C[j + 1]) - xz(C[j - 1])), n(-d.y, d.x);
                for (float sd : { -1.0f, 1.0f }) { const glm::vec2 p = xz(C[j]) + n * (sd * 12.0f); rough += std::abs(world_ground_height_natural(p.x, p.y, water_level, 9) - C[j].y); }
            }
            if (rough < best) { best = rough; at = size_t(i); }
        }
        if (best < 1e29f && bd < 40.0f) {
            g_mine_stop_on = true; g_mine_stop = xz(C[at]);
            if (!std::getenv("VIBE_NO_BUS_BAY") && int(g_jns.size()) < kJnMax) {
                const glm::vec2 f = glm::normalize(xz(C[at + 1]) - xz(C[at - 1]));
                Junction J;
                J.on = true; J.kind = Junction::kBay; J.line = -1;
                J.j = g_mine_stop; J.w = glm::vec2(-f.y, f.x);           // (the right of the way the points run; v then runs AGAINST the points)
                J.k = kBayDepth;
                for (float& h : J.hs) h = 0.0f;
                J.hs[0] = kBayStopOff; J.hs[1] = -kBayStopOff; J.hs[2] = kBayHalf; J.hs[3] = kBayTaper;
                g_jns.push_back(J);
                g_mine_stop_bay = true;
            }
            log::infof("[bus] the mine's stop: on the coast road at (%.0f, %.0f), %.0f m from where the haul road leaves it%s", double(g_mine_stop.x), double(g_mine_stop.y), double(glm::distance(g_mine_stop, T)),
                       g_mine_stop_bay ? "; a bay either side (3 m deep, 20 m and two 14 m tapers)" : "; no bay");
        }
    }
    // ... and the other drawn roads that end at a plot paved with a mesh (kEnd): the hospital's, Shoreside's.
    if (!std::getenv("VIBE_NO_JUNCTION") && !std::getenv("VIBE_NO_ROAD_END")) {
        for (int li : { g_hospital_road, g_shoreside_road, g_depot_road }) {
            if (li < 0 || int(g_jns.size()) >= kJnMax || g_lines[size_t(li)].p.size() < 2) continue;
            const std::vector<glm::vec3>& p = g_lines[size_t(li)].p;
            const glm::vec3 a = p[p.size() - 2], b = p.back();
            Junction J;
            J.on = true; J.kind = Junction::kEnd; J.line = -1;
            J.j = glm::vec2(b.x, b.z); J.w = glm::normalize(glm::vec2(b.x - a.x, b.z - a.z));
            J.k = 160.0f / kPaved;
            for (float& h : J.hs) h = b.y;
            g_jns.push_back(J);
        }
    }
    // ... and the hill track's mouth on the castle lane (kDirtMouth on a LANE: Junction::km is the lane's width class).
    if (g_hill_track >= 0 && !std::getenv("VIBE_NO_JUNCTION") && !std::getenv("VIBE_NO_DIRT_MOUTH")) {
        if (int(g_jns.size()) < kJnMax) {
            const Line& S = g_lines[size_t(g_hill_track)];
            Junction J;
            J.on = true; J.kind = Junction::kDirtMouth; J.line = g_hill_track;
            J.j = glm::vec2(g_hill_T.x, g_hill_T.z); J.w = g_hill_out;
            J.k = kCutK; J.km = g_hill_km; J.s0 = S.s[0] - kHillMouth;
            for (float& h : J.hs) h = g_hill_T.y;
            g_jns.push_back(J);
        } else log::warnf("[hilltrack] no junction record left (kJnMax %d): the hill track's mouth is the field's alone", kJnMax);
    }
    // ... and the hill track's PULL-OUT by the owner's spot (2026-12-04, the owner: "also park some of those new dirt cars
    // and jeep there"): its bed widened 3.6 m to one side over 26 m (9 m tapers) - a Junction::kBay on the track, so the
    // carving, the dirt and what keeps off it all move out with it (bay_ad; terrain_rm_noise_road.glsl rm_highway). On
    // the straightest stretch within 70 m of the spot, to the side where the land lies nearer the bed (less to cut or
    // fill). Its cars: jeep.cpp "THE HILL TRACK'S CARS". VIBE_NO_HILL_PULLOUT=1: none.
    g_pull_on = false;
    if (g_hill_track >= 0 && !std::getenv("VIBE_NO_HILL_PULLOUT") && int(g_jns.size()) < kJnMax) {      // (VIBE_NO_HILL_PULLOUT=1: the hill track without its pull-out; its cars then stand nowhere special)
        const Line& S = g_lines[size_t(g_hill_track)];
        auto xz = [](glm::vec3 p) { return glm::vec2(p.x, p.z); };
        size_t at = 0; float bs = 1e30f;
        for (size_t i = 8; i + 8 < S.p.size(); ++i) {
            const float d = glm::distance(xz(S.p[i]), kHillSpot);
            if (d > 70.0f) continue;
            const glm::vec2 a = glm::normalize(xz(S.p[i]) - xz(S.p[i - 8])), b = glm::normalize(xz(S.p[i + 8]) - xz(S.p[i]));
            const float score = d + 400.0f * (1.0f - glm::dot(a, b));
            if (score < bs) { bs = score; at = i; }
        }
        if (bs < 1e29f) {
            const glm::vec2 f = glm::normalize(xz(S.p[at + 3]) - xz(S.p[at - 3])), w(-f.y, f.x);
            const glm::vec2 c = xz(S.p[at]);
            const float y = S.p[at].y;
            const float e_r = std::abs(world_ground_height_natural(c.x + w.x * 6.0f, c.y + w.y * 6.0f, water_level, 9) - y);
            const float e_l = std::abs(world_ground_height_natural(c.x - w.x * 6.0f, c.y - w.y * 6.0f, water_level, 9) - y);
            Junction J;
            J.on = true; J.kind = Junction::kBay; J.line = -1;
            J.j = c; J.w = e_r <= e_l ? w : -w;
            J.k = 3.6f / kCutK;                                            // (its depth, in the track's measure)
            for (float& hh : J.hs) hh = 0.0f;
            J.hs[0] = 0.0f; J.hs[1] = 1e4f; J.hs[2] = 13.0f; J.hs[3] = 9.0f;
            g_jns.push_back(J);
            g_pull_on = true; g_pull_c = c; g_pull_along = f; g_pull_out = J.w;
            log::infof("[hilltrack] the pull-out at (%.1f, %.1f, %.1f), %.0f m from the owner's spot, on its %s (cut or fill there %.1f m against %.1f m)",
                       double(c.x), double(y), double(c.y), double(glm::distance(c, kHillSpot)), e_r <= e_l ? "right" : "left", double(std::min(e_r, e_l)), double(std::max(e_r, e_l)));
        }
    }
    // ... and the race track's access road where it leaves its road (kDirtMouth, as the quarry's; VIBE_NO_DIRT_MOUTH=1: none).
    if (g_track_access >= 0 && !std::getenv("VIBE_NO_JUNCTION") && !std::getenv("VIBE_NO_DIRT_MOUTH")) {
        if (int(g_jns.size()) < kJnMax) {
            const Line& S = g_lines[size_t(g_track_access)];
            Junction J;
            J.on = true; J.kind = Junction::kDirtMouth; J.line = g_track_access;
            J.j = glm::vec2(g_track_T.x, g_track_T.z); J.w = g_track_out;
            J.k = kTrackK; J.s0 = S.s[0] - glm::distance(J.j, glm::vec2(S.p[0].x, S.p[0].z));
            for (float& h : J.hs) h = g_track_T.y;
            g_jns.push_back(J);
        } else log::warnf("[track] no junction record left (kJnMax %d): the access road's mouth is the field's alone", kJnMax);
    }
    // ... and the power station's road: a kSideMouth where it leaves the course. LAST:
    // if the records have run out, nobody else's junction is the one that goes without.
    if (g_power_road >= 0 && !std::getenv("VIBE_NO_JUNCTION")) {
        const Line& S = g_lines[size_t(g_power_road)];
        if (S.p.size() > 3 && int(g_jns.size()) < kJnMax && !std::getenv("VIBE_NO_SIDE_MOUTH")) {
            const glm::vec2 p0(S.p[0].x, S.p[0].z), p1(S.p[1].x, S.p[1].z);
            Junction J;
            J.on = true; J.kind = Junction::kSideMouth; J.line = g_power_road;
            J.w = glm::normalize(p1 - p0); J.j = p0 - J.w * 7.0f;
            J.k = S.k; J.s0 = S.s[0] - 7.0f;
            for (float& h : J.hs) h = S.p[0].y;
            g_jns.push_back(J);
        } else log::warnf("[power] no junction record left (kJnMax %d): the station road's mouth is the field's alone", kJnMax);
        // (no kEnd record at the plot: its paving is the model's own material, not asphalt of the road system - the
        //  rule a kEnd record switches off does not reach it; and this mouth takes the sixteenth and last record)
    }
    // ... and the place packages' roads (build_package_roads): a kSideMouth where each leaves the course, a kEnd where
    // it meets the plot's asphalt (a mesh). After everybody else's: if the records run out, it is these mouths that
    // are the field's alone.
    if (!std::getenv("VIBE_NO_JUNCTION")) for (const PkgRoad& R : g_pkg_roads) {
        if (R.own_mouth) continue;      // (made above, by its own lines)
        const Line& S = g_lines[size_t(R.line)];
        const bool end = R.end_width > 0.0f;
        if (S.p.size() > 3 && int(g_jns.size()) + (end ? 1 : 0) < kJnMax && !std::getenv("VIBE_NO_SIDE_MOUTH")) {
            const glm::vec2 p0(S.p[0].x, S.p[0].z), p1(S.p[1].x, S.p[1].z);
            Junction J;
            J.on = true; J.kind = Junction::kSideMouth; J.line = R.line;
            J.w = glm::normalize(p1 - p0); J.j = p0 - J.w * 7.0f;
            J.k = S.k; J.s0 = S.s[0] - 7.0f;
            if (R.mouth > 0.0f) {       // (its corners' radius: the record's box is 16 m either side of the axis - road_field.glsl rm_jn_surf_in)
                J.flare = std::min(R.mouth, 14.5f - kPaved * S.k);
                if (J.flare < R.mouth) log::warnf("[highway] package %s: its road's `mouth %.1f` is cut to %.1f m (a mouth's record holds 14.5 m from the axis)", R.id.c_str(), double(R.mouth), double(J.flare));
            }
            for (float& h : J.hs) h = S.p[0].y;
            g_jns.push_back(J);
            if (end && !std::getenv("VIBE_NO_ROAD_END")) {
                const glm::vec3 a = S.p[S.p.size() - 2], b = S.p.back();
                Junction E;
                E.on = true; E.kind = Junction::kEnd; E.line = -1;
                E.j = glm::vec2(b.x, b.z); E.w = glm::normalize(glm::vec2(b.x - a.x, b.z - a.z));
                E.k = R.end_width / kPaved;
                for (float& h : E.hs) h = b.y;
                g_jns.push_back(E);
            }
        } else log::warnf("[highway] package %s: no junction record left (kJnMax %d): its road's mouth is the field's alone", R.id.c_str(), kJnMax);
    }
    // ... and the packages' bus stops (place_roads.h `busstop`): the place on its road's centre line, and with `bay` a kBay
    // record as the mine's stop has (the lay-bys either side, their kerbs: highway_furniture.cpp).
    for (const StopDef& D : g_stop_defs) {
        int li = -1;
        for (const NamedRoad& n : g_named) if (n.id == D.b.on) li = n.line;
        if (D.b.on == "course" && !g_lines.empty()) li = 0;
        if (li < 0 || g_lines[size_t(li)].p.size() < 8) { log::warnf("[highway] bus stop %s/%s: no road `%s` - no stop", D.pkg.c_str(), D.b.name.c_str(), D.b.on.c_str()); continue; }
        const std::vector<glm::vec3>& C = g_lines[size_t(li)].p;
        size_t at = 1; float bd = 1e30f;
        for (size_t i = 1; i + 1 < C.size(); ++i) { const float d = glm::distance(glm::vec2(C[i].x, C[i].z), D.b.at); if (d < bd) { bd = d; at = i; } }
        if (bd > 60.0f) { log::warnf("[highway] bus stop %s/%s: `%s` does not pass within 60 m of it - no stop", D.pkg.c_str(), D.b.name.c_str(), D.b.on.c_str()); continue; }
        BusPlace P;
        P.id = D.pkg + "/" + D.b.name; P.line = li; P.at = glm::vec2(C[at].x, C[at].z);
        P.dest = D.b.has_dest ? D.b.dest : glm::vec3(P.at.x, 0.0f, P.at.y);
        if (D.b.bay && !std::getenv("VIBE_NO_BUS_BAY") && int(g_jns.size()) < kJnMax) {
            const glm::vec2 f = glm::normalize(glm::vec2(C[at + 1].x - C[at - 1].x, C[at + 1].z - C[at - 1].z));
            Junction J;
            J.on = true; J.kind = Junction::kBay; J.line = -1;
            J.j = P.at; J.w = glm::vec2(-f.y, f.x);
            J.k = kBayDepth;
            for (float& h : J.hs) h = 0.0f;
            J.hs[0] = kBayStopOff; J.hs[1] = -kBayStopOff; J.hs[2] = kBayHalf; J.hs[3] = kBayTaper;
            g_jns.push_back(J);
            P.bay = true;
        }
        log::infof("[bus] stop %s: on `%s` at (%.0f, %.0f)%s", P.id.c_str(), D.b.on.c_str(), double(P.at.x), double(P.at.y), P.bay ? "; a bay either side" : "; no bay");
        g_bus_places.push_back(std::move(P));
    }
    log::infof("[highway] %zu of %d junction records in use", g_jns.size(), kJnMax);
    // (the roads by name: what highway::road_line answers - and each road's print, the same number while it is the same road)
    // (EVERY line has an id since 2026-12-10 - the API by (road id, chainage): highway.h RoadAt. The ramps, the hill track and
    //  the race track's lines had none; a line nobody named would be `line/<n>`, which no code should ask for.)
    {
        const char* rn[4] = { "interchange/r1", "interchange/r2", "interchange/r4", "interchange/r3" };      // (ramp_line's order: highway.h)
        for (int r = 0; r < 4; ++r) if (g_ix_line[r] >= 0) name_road(rn[r], g_ix_line[r]);
        if (g_hill_track >= 0) name_road("hill_track", g_hill_track);
        if (g_track_loop >= 0) name_road("track/loop", g_track_loop);
        if (g_track_access >= 0) name_road("track/access", g_track_access);
        if (g_track_pit >= 0) name_road("track/pit", g_track_pit);
        for (size_t li = 0; li < g_lines.size(); ++li)
            if (road_id(int(li)).empty()) { log::warnf("[highway] line %zu has no id: line/%zu", li, li); name_road("line/" + std::to_string(li), int(li)); }
    }
    log_named_roads();
    const auto t_lines = std::chrono::steady_clock::now();
    index_all();
    // Bridges: where the line runs well above the natural ground AND that ground is under
    // water somewhere in the run - a river's mouth, a cove. (A dry dip stays an embankment.)
    g_spans.clear();
    if (!g_lines.empty() && !std::getenv("VIBE_NO_BRIDGES")) {
      for (uint32_t li = 0; li < g_lines.size(); ++li) {
        const Line& H = g_lines[li];
        const size_t n = H.p.size();
        std::vector<uint8_t> low(n), wet(n);
        for (size_t i = 0; i < n; ++i) {
            const float hn = world_ground_height_natural(H.p[i].x, H.p[i].z, water_level, 9);
            low[i] = hn < H.p[i].y - 1.3f; wet[i] = hn < water_level + 0.15f;
        }
        for (size_t i = 0; i < n;) {
            if (!low[i]) { ++i; continue; }
            size_t j = i; bool w = false;
            while (j < n && low[j]) { w = w || wet[j]; ++j; }
            // (the hill track leaves the castle lane straight onto its bridge: its first point stands over the lane's river bank)
            if (w && j < n && (i > 0 || int(li) == g_hill_track)) {
                // (its ends on the banks: half a point's spacing into the dry ground)
                const float a = i > 0 ? 0.5f * (H.s[i - 1] + H.s[i]) : H.s[0] + 0.6f, b = 0.5f * (H.s[j - 1] + H.s[j]);
                g_spans.push_back({ li, a, b });
            }
            i = j;
        }
      }
    }
    for (const Span& sp : g_fly_spans) g_spans.push_back(sp);
    g_ramp_box = glm::vec4(1e9f, 1e9f, -1e9f, -1e9f);
    for (const Line& L : g_lines) if (L.ramp) for (const glm::vec3& p : L.p) g_ramp_box = glm::vec4(std::min(g_ramp_box.x, p.x - 80.0f), std::min(g_ramp_box.y, p.z - 80.0f), std::max(g_ramp_box.z, p.x + 80.0f), std::max(g_ramp_box.w, p.z + 80.0f));
    for (const Span& sp : g_spans) {
        if (!sp.land || sp.li >= g_lines.size()) continue;
        Line& L = g_lines[sp.li];
        L.fly.assign(L.p.size(), 0);
    }
    for (const Span& sp : g_spans) {
        if (!sp.land || sp.li >= g_lines.size()) continue;
        Line& L = g_lines[sp.li];
        for (size_t i = 0; i + 1 < L.p.size(); ++i) if (L.s[i + 1] > sp.a && L.s[i] < sp.b) L.fly[i] = 1;
    }
    for (const Span& sp : g_spans) {
        if (sp.kind != 3 || sp.li >= g_lines.size()) continue;
        Line& L = g_lines[sp.li];
        if (L.sheet.empty()) L.sheet.assign(L.p.size(), 0);
        if (L.fly.empty()) L.fly.assign(L.p.size(), 0);
        for (size_t i = 0; i + 1 < L.p.size(); ++i) if (L.s[i + 1] > sp.a && L.s[i] < sp.b) L.sheet[i] = 1;
    }
    {   // THE COST OF THE NETWORK (2026-12-10): built at every start - the searches over the land, the lines, their index by
        // cell, the bridges - on the thread that asks first; what it holds a kilometre (the streamed highways' plan, step E)
        double km = 0.0; size_t bytes = 0, pts = 0;
        for (const Line& L : g_lines) {
            if (!L.s.empty()) km += double(L.s.back() - L.s.front()) * 0.001;
            pts += L.p.size();
            bytes += L.p.size() * sizeof(glm::vec3) + L.s.size() * sizeof(float) + L.fly.size() + L.sheet.size() + sizeof(Line);
        }
        size_t grid = 0;
        for (const auto& kv : g_grid) grid += kv.second.size() * sizeof(uint32_t) + 32;
        const auto t_end = std::chrono::steady_clock::now();
        log::infof("[highway] the network: %.1f ms to build (%.1f ms the lines - the searches and the roads from data -, %.1f ms their index and bridges), %zu lines, %.1f km, %zu points; %.0f KB in the lines + %.0f KB the cell index = %.1f KB a km",
                   std::chrono::duration<double, std::milli>(t_end - t_build).count(), std::chrono::duration<double, std::milli>(t_lines - t_build).count(),
                   std::chrono::duration<double, std::milli>(t_end - t_lines).count(), g_lines.size(), km, pts, double(bytes) / 1024.0, double(grid) / 1024.0,
                   km > 0.0 ? double(bytes + grid) / 1024.0 / km : 0.0);
    }
}

// ---- the bake's API (engine/highway_roadnet.h) ----
namespace roadnet {
uint64_t inputs(float water_level) { return inputs_signature(water_level); }
std::string state() { return state_bytes(); }
std::vector<uint8_t> save(float water_level) {
    if (!ready()) return {};
    const std::string st = state_bytes();
    BakeHead H{ kBakeMagic, kBakeFormat, inputs_signature(water_level), water_level, 0u, uint64_t(st.size()), fnv(1469598103934665603ull, st.data(), st.size()) };
    std::vector<uint8_t> out(sizeof H + st.size());
    std::memcpy(out.data(), &H, sizeof H);
    std::memcpy(out.data() + sizeof H, st.data(), st.size());
    return out;
}
bool load(const std::vector<uint8_t>& file, float water_level, std::string* why, bool any_inputs) {
    std::lock_guard<std::mutex> lk(g_build_mutex);
    if (g_ready.load()) { if (why) *why = "a network is built already"; return false; }
    if (!load_bake(file, water_level, why, any_inputs)) return false;
    index_all();
    g_source = "bake";
    g_ready.store(true, std::memory_order_release);
    return true;
}
void search(float water_level) {
    std::lock_guard<std::mutex> lk(g_build_mutex);
    if (g_ready.load()) return;
    search_network(water_level);
    g_source = "search";
    g_ready.store(true, std::memory_order_release);
}
void reset() {
    std::lock_guard<std::mutex> lk(g_build_mutex);
    g_ready.store(false, std::memory_order_release);
    read_state(g_pristine);
    g_grid.clear(); g_road_defs.clear();
    g_source = "";
}
const char* source() { return g_source; }
const std::vector<const char*>& hooks() { return kBakeHooks; }
}  // namespace roadnet

namespace {
// `skip`: a line left out of the search (-1: none).
bool nearest_but(float x, float z, float reach, float& d, float& h, float& s, int& line, int skip) {
    if (!ready() || g_lines.empty()) return false;
    const auto it = g_grid.find(cell_key(int(std::floor(x / kCell)), int(std::floor(z / kCell))));
    if (it == g_grid.end()) return false;
    const glm::vec2 q(x, z);
    Hit best;
    Hit bestR;
    for (uint32_t key : it->second) if (int(key >> 20) != skip) test_segment(q, key >> 20, key & 0xFFFFFu, g_lines[key >> 20].ramp ? bestR : best);
    // (a ramp yields to a road: Line::ramp)
    if (bestR.d2 < 1e29f && (best.d2 > 1e29f || (bestR.d2 < best.d2 && std::sqrt(best.d2) * g_lines[best.li].k > kMainFirst))) best = bestR;
    if (best.d2 > reach * reach) return false;
    resolve(g_lines, q, best, d, h, s);
    line = int(best.li);
    return true;
}
// Metres from the nearest centre line that is not the junction's side road (64 when none is near).
float jn_main_dist(float x, float z, const Junction& J) {
    float d, h, s; int li = 0;
    return nearest_but(x, z, kFieldMaxD, d, h, s, li, J.kind != Junction::kMouth ? J.line : -1) ? std::abs(d) * g_lines[size_t(li)].k : kFieldMaxD;
}
glm::vec2 jn_uv(float x, float z, const Junction& J) {
    const glm::vec2 r = glm::vec2(x, z) - J.j;
    return glm::vec2(glm::dot(r, J.w), glm::dot(r, glm::vec2(-J.w.y, J.w.x)));
}
}  // namespace

bool nearest(float x, float z, float reach, float& d, float& h, float& s) { int li; return nearest(x, z, reach, d, h, s, li); }
bool nearest(float x, float z, float reach, float& d, float& h, float& s, int& line) { return nearest_but(x, z, reach, d, h, s, line, -1); }

const Junction& junction() { return g_jn; }
const std::vector<BusPlace>& bus_places() { return g_bus_places; }
const std::vector<Junction>& junctions() { return g_jns; }

// (terrain_rm_noise_road.glsl rm_highway's way out far from every road - the why is there and in highway.h.)
bool far_is_plain() {
    if (g_far_plain >= 0) return g_far_plain != 0;
    bool ok = true;
    for (const Junction& J : g_jns) {
        if (!J.on || J.kind != Junction::kLane) continue;
        const glm::vec2 side(-J.w.y, J.w.x);
        const float reach = 30.0f * J.k + 2.0f;
        for (float u = 0.0f; u <= 46.0f && ok; u += 2.0f)
            for (float v = -reach; v <= reach; v += 2.0f) {
                const glm::vec2 p = J.j + J.w * u + side * v;
                float d = 0.0f, h = 0.0f, s = 0.0f; int li = 0;
                // (without the lane itself: the field does not hold it this near its junction. 6 under the field's
                //  "far": a bilinear read of 4 m texels, some of them far, is not the distance itself)
                if (!nearest_but(p.x, p.y, kFieldMaxD, d, h, s, li, J.line) || std::abs(d) > kFieldMaxD - 6.0f || in_span_far(uint32_t(li), s)) { ok = false; break; }
            }
    }
    g_far_plain = ok ? 1 : 0;
    return ok;
}

// (terrain_rm_noise_road.glsl rm_jn_lane_h - keep in step.) The lane's line is a Catmull-Rom
// curve through its 8 m points, cut into four straight pieces a span (build_castle_lane): the
// same pieces here, so this is the line's own height to the last digit.
float junction_lane_h(const Junction& J, float u) {
    if (J.kind != Junction::kLane) return J.hs[0];
    u = std::clamp(u, 0.0f, 47.999f);
    const int i = int(u / 8.0f);
    auto cr = [](float p0, float p1, float p2, float p3, float t) {
        const float t2 = t * t, t3 = t2 * t;
        return 0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
    };
    const int a = std::max(i - 1, 0);
    const float h0 = J.hs[a], h1 = J.hs[i], h2 = J.hs[i + 1], h3 = J.hs[i + 2];
    const float u0 = 8.0f * float(a), u1 = 8.0f * float(i), u2 = u1 + 8.0f, u3 = u1 + 16.0f;
    float ua = u1, ha = h1;
    for (int k = 1; k <= 4; ++k) {
        const float t = 0.25f * float(k);
        const float ub = k == 4 ? u2 : cr(u0, u1, u2, u3, t), hb = k == 4 ? h2 : cr(h0, h1, h2, h3, t);
        if (u <= ub || k == 4) return glm::mix(ha, hb, std::clamp((u - ua) / std::max(ub - ua, 1e-4f), 0.0f, 1.0f));
        ua = ub; ha = hb;
    }
    return h2;
}

// (terrain_rm_noise_road.glsl rm_jn_ad - keep in step.)
float junction_ad(const Junction& J, float u, float v, float xh) {
    // (xh in metres; the road it leaves is J.km wide - a highway 1, the castle lane 0.364 for the hill track's mouth)
    const float a = xh - kPaved * J.km, b = u > 0.0f ? std::abs(v) - kPaved * J.k : 1e3f, r = J.flare > 0.0f ? J.flare : kJnFlare;      // (a package road's `mouth <r>`: place_roads.h)
    // (the two pavings' union with the corner between them rounded to r)
    const float sd = std::max(r, std::min(a, b)) - glm::length(glm::max(glm::vec2(r - a, r - b), glm::vec2(0.0f)));
    // (in the lane's measure where it is the lane's edge, in the highway's by the highway)
    const float lw = sstep(kPaved * J.km, kPaved * J.km + 4.0f, xh) * (1.0f - sstep(8.0f, 12.0f, std::abs(v)));
    return kPaved + sd / glm::mix(J.km, J.k, lw);
}

// (terrain_rm_noise_road.glsl rm_bay_w - keep in step.)
float bay_widen(float x, float z) {
    float w = 0.0f;
    for (const Junction& J : g_jns) {
        if (J.kind != Junction::kBay) continue;
        const glm::vec2 uv = jn_uv(x, z, J);
        const float av = std::abs(uv.y - (uv.x > 0.0f ? J.hs[0] : J.hs[1]));
        if (std::abs(uv.x) < 48.0f && av < J.hs[2] + J.hs[3]) w = std::max(w, J.k * (1.0f - sstep(J.hs[2], J.hs[2] + J.hs[3], av)));
    }
    return w;
}
bool mine_stop(glm::vec2& at, bool* bay) {
    if (bay) *bay = g_mine_stop_bay;
    at = g_mine_stop;
    return g_mine_stop_on;
}

// WHAT IS PUT IN THE WORLD MUST KEEP OFF A RAMP TOO (trees, rocks, walls). `nearest` does not tell of one: a
// flyover is not a road in the ground, and a ramp beside a road yields to it - a rock formation stood in the
// ramp where it came down beside the south highway, trees in others. ramp_dist: metres from the nearest ramp's
// centre line (any stretch of it: sheet or deck), its width and its height there; 1e9 when none is near.
float ramp_dist(float x, float z, float& k, float& h) {
    if (x < g_ramp_box.x || z < g_ramp_box.y || x > g_ramp_box.z || z > g_ramp_box.w) return 1e9f;
    const glm::vec2 q(x, z);
    float best = 1e18f;
    for (const Line& L : g_lines) {
        if (!L.ramp) continue;
        for (size_t i = 0; i + 1 < L.p.size(); ++i) {
            const glm::vec2 a(L.p[i].x, L.p[i].z), rel = q - a;
            if (std::abs(rel.x) > 80.0f || std::abs(rel.y) > 80.0f) continue;
            const glm::vec2 ab = glm::vec2(L.p[i + 1].x, L.p[i + 1].z) - a;
            const float tt = std::clamp(glm::dot(rel, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
            const glm::vec2 dv = rel - ab * tt;
            const float d2 = glm::dot(dv, dv);
            if (d2 < best) { best = d2; k = L.k; h = glm::mix(L.p[i].y, L.p[i + 1].y, tt); }
        }
    }
    return best < 1e17f ? std::sqrt(best) : 1e9f;
}
bool ramp_at(float x, float z, float reach, float& h) {
    if (!ready()) return false;
    float k = 1.0f;
    return ramp_dist(x, z, k, h) < kPaved * k + reach;
}
float distance(float x, float z) {
    float d, h, s;
    float r = nearest(x, z, kFieldMaxD, d, h, s) ? std::abs(d) : 1e9f;
    { float rk = 1.0f, rh = 0.0f; const float rd = ramp_dist(x, z, rk, rh); if (rd < 1e8f) r = std::min(r, rd / rk); }      // (a ramp: in its own measure)
    // (the junction's mouth is paved between the two roads' own asphalt)
     for (const Junction& J : g_jns) {
        if (J.kind == Junction::kBay || J.kind == Junction::kGap || J.kind == Junction::kEnd) continue;
        const glm::vec2 uv = jn_uv(x, z, J);
        const float ue = J.kind != Junction::kLane ? kJnMouthU : 16.0f;
        if (uv.x > 0.0f && uv.x < std::max(ue, kPaved * J.km + J.flare + 2.5f) && std::abs(uv.y) < std::max(12.0f, kPaved * J.k + J.flare + 2.5f)) r = std::min(r, junction_ad(J, uv.x, uv.y, jn_main_dist(x, z, J)));
    }
    return bay_ad(r, bay_widen(x, z));                 // (a bus bay: the paving reaches further out)
}

// The road is not flat across: the asphalt falls 2 % from the crown to its edge (the rain
// runs off), the verge 5 % beyond. (shaders: rm_highway - keep in step.)
float cross_fall(float ad) { return 0.02f * std::min(ad, kPaved) + 0.05f * std::clamp(ad - kPaved, 0.0f, kVerge - kPaved); }

namespace { float ground_but(float h_nat, float x, float z, int skip); }

float ground(float h_nat, float x, float z) {
    const Junction& J = g_jn;
    if (!J.on) return ground_but(h_nat, x, z, -1);
    const glm::vec2 uv = jn_uv(x, z, J);
    const float u = uv.x, av = std::abs(uv.y);
    if (!(u > kJnU0 && u < kJnU1 && av < kJnV)) return ground_but(h_nat, x, z, -1);
    // At the junction (highway.h Junction; terrain_rm_noise_road.glsl rm_jn_ground - keep in
    // step): the highway's ground first, as if the lane were not there ...
    float hh = ground_but(h_nat, x, z, J.line);
    // (... which the field does not hold beyond kJnFieldU in the lane's corridor: it has ended by there)
    hh = glm::mix(hh, h_nat, sstep(25.0f, 29.0f, u) * (1.0f - sstep(16.0f, 20.0f, av)));
    float res = hh;
    // ... then the lane laid over it: nothing of it inside the highway's asphalt, all of it 8 m on.
    const float adl = av / J.k;
    if (u > 0.0f && adl < kBlend) {
        const float m = u > 20.0f ? 1.0f : sstep(kPaved, kPaved + 8.0f, jn_main_dist(x, z, J));
        res = glm::mix(hh, junction_lane_h(J, u) - cross_fall(adl), (1.0f - sstep(kVerge, kBlend, adl)) * m);
    }
    // (and back to the field's lane)
    if (u > 41.0f) res = glm::mix(res, ground_but(h_nat, x, z, -1), std::min((u - 41.0f) / 5.0f, 1.0f));
    return res;
}

namespace {
float ground_but(float h_nat, float x, float z, int skip) {
    float d, h, s; int li = 0;
    // (as far as the field reaches: a CUT TRACK's banks go further out than a shelf's 30 - cut_track.h carve)
    if (!nearest_but(x, z, kFieldMaxD, d, h, s, li, skip)) return h_nat;
    // Near a bridge's end the ground is worked out AS THE SHADER READS IT: from the field's
    // texels (4 m apart, their centres at 4 k + 2 in home coordinates - the window's centre
    // is a multiple of 256), read bilinearly. The exact answer switches from shelf to bare
    // land on a line across the road; the shader's read of "far" beside real distances slides
    // from one to the other over a texel. For 4 m either side of every bridge's end the two
    // grounds differed by up to the shelf's whole height: grass, stones and the player stood
    // on the one while the other was drawn (seen at the bridge by the service station).
    bool by_span = false;
    for (const Span& b : g_spans) if (b.kind != 3 && b.li == uint32_t(li) && s > b.a - 14.0f && s < b.b + 14.0f) { by_span = true; break; }
    if (by_span) {
        const float fx = (x - 0.5f * kFieldCell) / kFieldCell, fz = (z - 0.5f * kFieldCell) / kFieldCell;
        const float ix = std::floor(fx), iz = std::floor(fz), tx = fx - ix, tz = fz - iz;
        float dd[4], hh[4];
        for (int k = 0; k < 4; ++k) {
            const float cx = (ix + float(k & 1)) * kFieldCell + 0.5f * kFieldCell, cz = (iz + float(k >> 1)) * kFieldCell + 0.5f * kFieldCell;
            float cd, ch, cs; int cl = 0;
            if (nearest_but(cx, cz, kFieldMaxD, cd, ch, cs, cl, skip)) {
                cd = std::clamp(cd, -kFieldMaxD, kFieldMaxD);
                if (in_span_far(uint32_t(cl), cs)) cd = cd < 0.0f ? -kFieldMaxD : kFieldMaxD;
            } else { cd = kFieldMaxD; ch = 0.0f; }
            dd[k] = cd; hh[k] = ch;
        }
        // (all four "far", some on each side of the centre line: read bilinearly that goes through
        //  zero along the line - a wall of shelf under the whole deck. No road: rm_hw_dh, the same.)
        if (std::abs(dd[0]) > kFieldMaxD - 0.25f && std::abs(dd[1]) > kFieldMaxD - 0.25f && std::abs(dd[2]) > kFieldMaxD - 0.25f && std::abs(dd[3]) > kFieldMaxD - 0.25f) return h_nat;
        d = glm::mix(glm::mix(dd[0], dd[1], tx), glm::mix(dd[2], dd[3], tx), tz);
        h = glm::mix(glm::mix(hh[0], hh[1], tx), glm::mix(hh[2], hh[3], tx), tz);
    }
    const float ad_line = std::abs(d);
    // (a bus bay: the shelf moves out with the paving, the 2 % fall runs on over the bay - rm_highway, keep in step)
    const float bay_e = ad_line - bay_ad(ad_line, bay_widen(x, z));
    const float ad = ad_line - bay_e;
    // A CUT TRACK (kCutK, the hill track): its own cross-section - the bed, the ditch and cut bank uphill, the fill downhill
    // (cut_track.h carve; terrain_rm_noise_road.glsl rm_highway - keep in step).
    if (std::abs(g_lines[size_t(li)].k - kCutK) < 0.005f) return cut_track::carve(h_nat, h, std::min(ad, kFieldMaxD), kCutK);
    if (ad >= kBlend) return h_nat;
    float hr = glm::mix(h_nat, h - cross_fall(ad) - 0.02f * bay_e, 1.0f - sstep(kVerge, kBlend, ad));
    // Beside the service station (terrain.h kStationEdge; terrain_rm_noise_road.glsl rm_highway -
    // keep in step): the terrace up to the plot's edge, then a straight ramp to the road's verge.
    // (it ends before the bridge south of the station begins: z 565..573 - as the shader)
    if (z > 503.0f && z < 573.0f && x < 1654.0f && ad > kVerge) {
        const float a = x - kStationEdge, b = ad - kVerge;
        const float k = a <= 0.0f ? 0.0f : sstep(0.0f, 1.0f, a / (a + b));
        const float hz = a <= 0.0f ? h_nat : glm::mix(kStationH, h - cross_fall(ad), k);
        hr = glm::mix(hr, hz, sstep(503.0f, 509.0f, z) * (1.0f - sstep(565.0f, 573.0f, z)));
    }
    return hr;
}
}  // namespace

bool bake(glm::vec2 center, std::vector<uint8_t>& A, std::vector<uint8_t>& B, glm::vec4& bbox, const globe::Ring& ring, glm::vec4* jn) {
    const int N = kFieldN;
    A.assign(size_t(N) * N * 4, 0);
    B.assign(size_t(N) * N * 4, 255);
    bbox = glm::vec4(0.0f);
    if (jn) for (int i = 0; i < 4 * kJnMax; ++i) jn[i] = glm::vec4(0.0f);
    if (!ready() || g_lines.empty()) return false;
    // The junction in the coordinates the field is laid out in (highway.h Junction).
    glm::vec2 cj = g_jn.j, cw = g_jn.w;
    if (g_jn.on && ring.on) {
        const glm::dmat2 Ji = glm::inverse(ring.J);
        const glm::dvec2 c = ring.wp0 + Ji * (glm::dvec2(cj) - ring.h0), w = Ji * glm::dvec2(cw);
        cj = glm::vec2(c); cw = glm::normalize(glm::vec2(w));
    }
    // The lines in the coordinates the field is laid out in.
    std::vector<Line> carried;
    if (ring.on) {
        carried = g_lines;
        const glm::dmat2 Ji = glm::inverse(ring.J);
        for (Line& L : carried)
            for (glm::vec3& p : L.p) {
                const glm::dvec2 c = ring.wp0 + Ji * (glm::dvec2(p.x, p.z) - ring.h0);
                p.x = float(c.x); p.z = float(c.y);
            }
    }
    const std::vector<Line>& lines = ring.on ? carried : g_lines;
    const glm::vec2 org = center - glm::vec2(0.5f * kFieldSide);          // (texel i's centre: org + (i + 0.5) * cell)
    std::vector<float> D2(size_t(N) * N, 1e30f);
    std::vector<uint32_t> W(size_t(N) * N, 0);                            // the winning segment (line << 20 | i) + 1
    std::vector<float> D2r(size_t(N) * N, 1e30f);                         // ... among the ramps (Line::ramp)
    std::vector<uint32_t> Wr(size_t(N) * N, 0);
    bool any_ramp = false;
    glm::vec2 lo(1e30f), hi(-1e30f);
    float s_near = 0.0f, s_best = 1e30f;
    bool any = false;
    for (uint32_t li = 0; li < lines.size(); ++li) {
        const Line& L = lines[li];
        for (uint32_t i = 0; i + 1 < L.p.size(); ++i) {
            const glm::vec2 a(L.p[i].x, L.p[i].z), b(L.p[i + 1].x, L.p[i + 1].z);
            const glm::vec2 mn = glm::min(a, b) - glm::vec2(kFieldMaxD), mx = glm::max(a, b) + glm::vec2(kFieldMaxD);
            if (mx.x < org.x || mx.y < org.y || mn.x > org.x + kFieldSide || mn.y > org.y + kFieldSide) continue;
            any = true;
            lo = glm::min(lo, glm::min(a, b)); hi = glm::max(hi, glm::max(a, b));
            const float dc = glm::dot(a - center, a - center);
            if (li == 0 && dc < s_best) { s_best = dc; s_near = L.s[i]; }
            const int i0 = std::max(0, int(std::floor((mn.x - org.x) / kFieldCell))), i1 = std::min(N - 1, int(std::floor((mx.x - org.x) / kFieldCell)));
            const int j0 = std::max(0, int(std::floor((mn.y - org.y) / kFieldCell))), j1 = std::min(N - 1, int(std::floor((mx.y - org.y) / kFieldCell)));
            const glm::vec2 ab = b - a;
            const float inv = 1.0f / std::max(glm::dot(ab, ab), 1e-6f);
            // (round the junction the field holds the highway alone: the side road is not written there)
            const bool side_road = g_jn.on && int(li) == g_jn.line && L.s[i] < g_jn.s0 + 160.0f;
            if (!L.fly.empty() && L.fly[i]) continue;             // (a flyover: not written - the road under it is)
            for (int j = j0; j <= j1; ++j)
                for (int ii = i0; ii <= i1; ++ii) {
                    const glm::vec2 q = org + (glm::vec2(float(ii), float(j)) + 0.5f) * kFieldCell;
                    if (side_road) {
                        const glm::vec2 r = q - cj;
                        const float u = glm::dot(r, cw), v = glm::dot(r, glm::vec2(-cw.y, cw.x));
                        if (u > kJnU0 && u < kJnFieldU && std::abs(v) < kJnV) continue;
                    }
                    if (L.square0) { const glm::vec2 p0(L.p[0].x, L.p[0].z), p1(L.p[1].x, L.p[1].z); if (glm::dot(q - p0, p1 - p0) < 0.0f) continue; }
                    const float u = glm::dot(q - a, ab) * inv;
                    if (past_flyover_end(L, li, uint32_t(i), u)) continue;      // (as test_segment: no round end at a flyover's foot)
                    const float t = std::clamp(u, 0.0f, 1.0f);
                    const glm::vec2 dv = q - (a + ab * t);
                    const float d2 = glm::dot(dv, dv) / (L.k * L.k);       // (the road's own measure)
                    const size_t k = size_t(j) * N + size_t(ii);
                    if (L.ramp) { if (d2 < D2r[k]) { D2r[k] = d2; Wr[k] = ((li << 20) | i) + 1u; any_ramp = true; } }
                    else if (d2 < D2[k]) { D2[k] = d2; W[k] = ((li << 20) | i) + 1u; }
                }
        }
    }
    if (!any) return false;
    const float s_ref = std::round(s_near / 12.0f) * 12.0f;               // (a whole number of dash periods: the pattern keeps its place)
    // The records (highway.h Junction; scene_ubo.glsl hw_jn): [0] J and the way out, [1] kind, width,
    // the side road's metres at J as the field counts them, the stop line's side; [2], [3] its heights.
    for (size_t r = 0; jn && r < g_jns.size() && r < size_t(kJnMax); ++r) {
        const Junction& J = g_jns[r];
        glm::vec2 rj = J.j, rw = J.w;
        if (ring.on) {
            const glm::dmat2 Ji = glm::inverse(ring.J);
            const glm::dvec2 c = ring.wp0 + Ji * (glm::dvec2(rj) - ring.h0), w = Ji * glm::dvec2(rw);
            rj = glm::vec2(c); rw = glm::normalize(glm::vec2(w));
        }
        glm::vec4* o = jn + 4 * r;
        o[0] = glm::vec4(rj, rw);
        o[1] = glm::vec4(float(J.kind), J.k, J.kind == Junction::kLane ? J.s0 - s_ref : (J.kind == Junction::kEnd ? J.flare : 0.0f), J.stop_side);      // ([1].z: a road end's bell mouth - road_field.glsl rm_hw_ad)
        o[2] = glm::vec4(J.hs[0], J.hs[1], J.hs[2], J.hs[3]);
        o[3] = glm::vec4(J.hs[4], J.hs[5], J.hs[6], J.hs[7]);
        if (J.kind == Junction::kDirtMouth || J.kind == Junction::kSideMouth) {
            // A dirt road's mouth (and a paved side road's, kSideMouth - which also gets [2].z: its own metres at J as the field counts them): the shader works the HIGHWAY out from the record too (the field's texels in
            // the mouth are the dirt road's). [1].w: the sign of the field's distance on the side road's side;
            // [2].x: the highway's metres at J as the field counts them, [2].y: +-1 - which way they grow along v.
            // (asked of the lines as the field's texels are: nearest_but + Line::flip, the side road left out)
            const glm::vec2 side(-J.w.y, J.w.x);
            float d = 0.0f, h = 0.0f, s = 0.0f, sj = 0.0f, sv = 0.0f; int li = 0;
            float sg = 1.0f, dir = 1.0f;
            if (nearest_but(J.j.x + J.w.x * 3.0f, J.j.y + J.w.y * 3.0f, kFieldMaxD, d, h, s, li, J.line)) sg = (d < 0.0f) != g_lines[size_t(li)].flip ? -1.0f : 1.0f;
            if (nearest_but(J.j.x, J.j.y, kFieldMaxD, d, h, sj, li, J.line) && nearest_but(J.j.x + side.x * 4.0f, J.j.y + side.y * 4.0f, kFieldMaxD, d, h, sv, li, J.line)) dir = sv < sj ? -1.0f : 1.0f;
            o[1].w = sg;
            // [2].w (2026-12-12, agent "exits"): THE BEND OF THE ROAD IT LEAVES, as u = [2].w v^2 / 2 - the shader lays that
            // road's lines in the mouth from the record, as a STRAIGHT line through J; on a bend it was a chord 30 m long that
            // went back to the field's own (curved) distance between 9 and 15 m either side: the centre and edge lines
            // stepped sideways there and back - 16 cm at the shopping centre's west mouth (a 706 m bend), 29 cm at the
            // crossroads (393 m): "wavy lane lines". Measured as the field has that road: its signed distance 10 m either
            // side of J on the tangent, less J's own.
            float bend = 0.0f;
            {
                float uu[3] = {}; bool ok = true; int q = 0;
                for (float v : { -10.0f, 0.0f, 10.0f }) {
                    float dd = 0.0f, hh = 0.0f, ss = 0.0f; int l2 = 0;
                    if (!nearest_but(J.j.x + side.x * v, J.j.y + side.y * v, kFieldMaxD, dd, hh, ss, l2, J.line)) { ok = false; break; }
                    const float fs = (dd < 0.0f) != g_lines[size_t(l2)].flip ? -1.0f : 1.0f;
                    uu[q++] = -sg * fs * std::abs(dd) * g_lines[size_t(l2)].k;      // (the centre line's u there: on the side road's side of this point when the signs differ)
                }
                if (ok) bend = std::clamp((uu[0] + uu[2] - 2.0f * uu[1]) / 100.0f, -0.02f, 0.02f);
            }
            o[2] = glm::vec4(sj - s_ref, dir, J.s0 - s_ref, bend);
            o[3] = glm::vec4(J.km, J.flare, J.kind == Junction::kSideMouth && J.stop_side > 1.5f ? 1.0f : 0.0f, 0.0f);      // ([3].x: the width class of the road it leaves - road_field.glsl rm_jn_km; [3].y: its corners' radius when it is not the usual 4 m - rm_jn_rr; [3].z: 1 - a mouth with traffic lights: no give-way dashes, the lights' stop line is paint of signals.cpp)
        }
    }
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            const size_t k = size_t(j) * N + size_t(i);
            float d = kFieldMaxD, h = 0.0f, s = s_ref, wk = 1.0f;
            // (a ramp has the texel where no road is within kMainFirst: Line::ramp. `main_sign`: the side of the
            //  nearest road this texel is on - the ramp's distance is written with that sign, so the shader's
            //  blend between this texel and the road's beside it does not pass through zero)
            float main_sign = 0.0f;
            if (any_ramp && Wr[k]) {
                bool take = !W[k];
                if (W[k]) {
                    const uint32_t mli = (W[k] - 1u) >> 20, mi = (W[k] - 1u) & 0xFFFFFu;
                    const Line& M = lines[mli];
                    const glm::vec2 q = org + (glm::vec2(float(i), float(j)) + 0.5f) * kFieldCell;
                    const glm::vec2 a(M.p[mi].x, M.p[mi].z), ab = glm::vec2(M.p[mi + 1].x, M.p[mi + 1].z) - a, rel = q - a;
                    main_sign = (ab.x * rel.y - ab.y * rel.x) < 0.0f ? -1.0f : 1.0f;
                    if (M.flip) main_sign = -main_sign;
                    if (std::sqrt(D2[k]) * M.k > 24.0f) main_sign = 0.0f;      // (only a road close by: its texels are this one's neighbours)
                    take = D2r[k] < D2[k] && std::sqrt(D2[k]) * M.k > kMainFirst;
                }
                if (take) { W[k] = Wr[k]; D2[k] = D2r[k]; }
            }
            if (W[k]) {
                Hit hit; hit.d2 = D2[k]; hit.li = (W[k] - 1u) >> 20; hit.i = (W[k] - 1u) & 0xFFFFFu;
                const glm::vec2 q = org + (glm::vec2(float(i), float(j)) + 0.5f) * kFieldCell;
                const Line& L = lines[hit.li];
                const glm::vec2 a(L.p[hit.i].x, L.p[hit.i].z), ab = glm::vec2(L.p[hit.i + 1].x, L.p[hit.i + 1].z) - a;
                hit.t = std::clamp(glm::dot(q - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
                resolve(lines, q, hit, d, h, s);
                d = std::clamp(d, -kFieldMaxD, kFieldMaxD);
                wk = L.k;
                // A RAMP IN THE FIELD IS A SHELF ONLY (Line::ramp): its distance is written as the verge's
                // (5.7 .. 8 m for 0 .. 4.5 m from its line: level gravel, never asphalt or paint - the sheet over it is
                // the road), and WITHOUT A SIGN OF ITS OWN: a ramp's texel has the sign of the side of the course
                // (line 0) it lies on; and the road the ramps lead to is written with its sign turned if need be
                // (Line::flip), so that ALL THE LAND BETWEEN THE ROADS OF AN INTERCHANGE HAS ONE SIGN. Why: the shader's blend
                // between two texels of opposite signs passes through zero, which reads as a road's middle - two
                // ramps side by side, or a ramp beside a road, drew a zigzag band of asphalt along the seam.
                if (L.ramp) {
                    float sg = 1.0f;
                    // (beside a road - within 24 m - that road's sign as it is written on this side: its texels inside
                    //  5.6 are this one's neighbours, and there the shader reads signs; else the course's side)
                    if (main_sign != 0.0f) sg = main_sign;
                    else {
                        // (the side of the course - line 0 - this texel is on, however far off)
                        const Line& M = lines[0];
                        float best = 1e30f;
                        for (size_t u = 0; u + 1 < M.p.size(); ++u) {
                            const glm::vec2 a(M.p[u].x, M.p[u].z), ab = glm::vec2(M.p[u + 1].x, M.p[u + 1].z) - a, rel = q - a;
                            if (std::abs(rel.x) > 700.0f || std::abs(rel.y) > 700.0f) continue;
                            const glm::vec2 dv = rel - ab * std::clamp(glm::dot(rel, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
                            const float d2 = glm::dot(dv, dv);
                            if (d2 < best) { best = d2; sg = (ab.x * rel.y - ab.y * rel.x) < 0.0f ? -1.0f : 1.0f; }
                        }
                    }
                    const float ad = std::abs(d), kHalf = 4.5f / std::max(L.k, 0.1f);
                    d = sg * std::min(ad < kHalf ? 5.7f + ad * ((kVerge - 5.7f) / kHalf) : kVerge + (ad - kHalf), kFieldMaxD);
                }
                // A bridge: no road in the ground here - the distance is "far". It keeps its SIGN:
                // set to +far on both sides, the texels beside the span's end on the road's
                // negative side read (-20 ... +64), and the shader's bilinear read between them
                // went through zero - a strip of "road" a texel wide, shelf and asphalt, running
                // straight out from each end of every bridge on one side, as far as the field reaches.
                if (in_span_far(hit.li, s)) d = d < 0.0f ? -kFieldMaxD : kFieldMaxD;
                if (L.flip) d = -d;
            }
            const uint32_t dv = uint32_t(std::clamp((d + kFieldMaxD) / (2.0f * kFieldMaxD), 0.0f, 1.0f) * 65535.0f + 0.5f);
            const uint32_t hv = uint32_t(std::clamp((h - kFieldHLo) / kFieldHSpan, 0.0f, 1.0f) * 65535.0f + 0.5f);
            const uint32_t sv = uint32_t(std::clamp((s - s_ref) * 1000.0f + 8388608.0f, 0.0f, 16777215.0f));
            uint8_t* pa = &A[k * 4]; uint8_t* pb = &B[k * 4];
            pa[0] = uint8_t(dv >> 8); pa[1] = uint8_t(dv); pa[2] = uint8_t(hv >> 8); pa[3] = uint8_t(hv);
            pb[0] = uint8_t(sv >> 16); pb[1] = uint8_t(sv >> 8); pb[2] = uint8_t(sv); pb[3] = uint8_t(std::clamp(wk, 0.0f, 1.0f) * 255.0f + 0.5f);
        }
    // Where the shader reads the field: round the lines, inside the window (a margin keeps the
    // bilinear read off the window's edge).
    const float m = 3.0f * kFieldCell;
    lo = glm::max(lo - glm::vec2(kBlend + 2.0f), org + glm::vec2(m));
    hi = glm::min(hi + glm::vec2(kBlend + 2.0f), org + glm::vec2(kFieldSide - m));
    if (hi.x <= lo.x || hi.y <= lo.y) return false;
    bbox = glm::vec4(lo, hi);
    return true;
}

int bridge_count() { int n = 0; if (ready()) for (const Span& b : g_spans) n += b.li == 0 ? 1 : 0; return n; }
void bridge(int i, float& s0, float& s1) {
    const float j = g_lines[0].s[size_t(std::max(g_junction, 0))];
    for (const Span& b : g_spans) if (b.li == 0 && i-- == 0) { s0 = b.a - j; s1 = b.b - j; return; }
}
int span_count() { return ready() ? int(g_spans.size()) : 0; }
bool line_is_ramp(int line) { return line >= 0 && size_t(line) < g_lines.size() && g_lines[size_t(line)].ramp; }
int span_kind(int i) { return (i >= 0 && size_t(i) < g_spans.size()) ? g_spans[size_t(i)].kind : 0; }
bool slip_lane_at(float x, float z, float reach) {
    if (!ready()) return false;
    const glm::vec2 q(x, z);
    for (const Span& sp : g_spans) {
        if (sp.kind < 2 || sp.li >= g_lines.size()) continue;
        const Line& L = g_lines[sp.li];
        for (size_t i = 0; i + 1 < L.p.size(); ++i) {
            if (L.s[i + 1] < sp.a || L.s[i] > sp.b) continue;
            const glm::vec2 a(L.p[i].x, L.p[i].z), ab = glm::vec2(L.p[i + 1].x, L.p[i + 1].z) - a;
            const float tt = std::clamp(glm::dot(q - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
            const glm::vec2 dv = q - (a + ab * tt);
            if (glm::dot(dv, dv) < reach * reach) return true;
        }
    }
    return false;
}
void span(int i, int& line, float& s0, float& s1) { const Span& b = g_spans[size_t(i)]; line = int(b.li); s0 = b.a; s1 = b.b; }
float line_width(int line) { return (line >= 0 && size_t(line) < g_lines.size()) ? g_lines[size_t(line)].k : 1.0f; }
bool point_on(int line, float s, glm::vec3& pos, glm::vec2& dir) {
    if (!ready() || line < 0 || size_t(line) >= g_lines.size()) return false;
    const Line& H = g_lines[size_t(line)];
    if (H.p.size() < 2) return false;
    s = std::clamp(s, H.s.front(), H.s.back());
    size_t i = size_t(std::upper_bound(H.s.begin(), H.s.end(), s) - H.s.begin());
    i = std::clamp<size_t>(i, 1, H.p.size() - 1) - 1;
    const float t = std::clamp((s - H.s[i]) / std::max(H.s[i + 1] - H.s[i], 1e-3f), 0.0f, 1.0f);
    pos = glm::mix(H.p[i], H.p[i + 1], t);
    dir = glm::normalize(glm::vec2(H.p[i + 1].x - H.p[i].x, H.p[i + 1].z - H.p[i].z));
    return true;
}
// The lane's end: where the car park begins, and the way the road arrives.
bool lane_end(glm::vec3& pos, glm::vec3& dir) { if (!ready() || g_lines.size() < 2) return false; pos = g_lane_end; dir = g_lane_end_dir; return true; }
bool deck(float x, float z, float& h) {
    if (g_spans.empty()) return false;
    float d, h0, s; int li = 0;
    if (!nearest(x, z, 8.0f, d, h0, s, li) || !in_deck(uint32_t(li), s)) return false;      // (with its overrun onto the land: in_deck)
    const float ad = std::abs(d), k = g_lines[size_t(li)].k;
    if (ad > (kPaved * k + (k < 0.75f ? 0.55f : 1.1f)) / k) return false;          // (the deck's half width: bridges.cpp)
    // (a cut track's deck - the hill track's bridge - falls with the track's own camber, as its bed does: cut_track::fall;
    //  with the highway's 2 % its edge lay 4 cm under the bed where the deck runs onto the land - bridges.cpp keeps in step)
    const bool cut = std::abs(k - kCutK) < 0.005f;
    h = h0 - (cut ? cut_track::fall(std::min(ad, kPaved) * k, k) : cross_fall(std::min(ad, kPaved))) + (ad > kPaved ? 0.15f : 0.0f);
    return true;
}

bool line_surface(int line, float x, float z, float& h) {
    if (!ready() || line < 0 || size_t(line) >= g_lines.size()) return false;
    const auto it = g_grid.find(cell_key(int(std::floor(x / kCell)), int(std::floor(z / kCell))));
    if (it == g_grid.end()) return false;
    Hit best;
    for (uint32_t key : it->second) if (int(key >> 20) == line) test_segment(glm::vec2(x, z), key >> 20, key & 0xFFFFFu, best);
    if (best.d2 > kVerge * kVerge) return false;
    float d = 0.0f, h0 = 0.0f, s = 0.0f;
    resolve(g_lines, glm::vec2(x, z), best, d, h0, s);
    const float k = g_lines[size_t(line)].k, ad = std::abs(d);
    h = h0 - (std::abs(k - kCutK) < 0.005f ? cut_track::fall(ad * k, k) : cross_fall(ad));
    return true;
}

bool other_paving(int line, float x, float z, float& h) {
    if (!ready()) return false;
    // (the castle lane's junction: ground() lays the lane over the highway's ground, all of it only 8 m past the asphalt -
    //  for the highway's own asphalt there too: in the mouth the lane is the nearest line, but the ground is the highway's)
    if (g_jn.on && (line == g_jn.line || line == 0)) {
        const glm::vec2 uv = jn_uv(x, z, g_jn);
        if (uv.x > kJnU0 && uv.x < 41.0f && std::abs(uv.y) < kJnV) { h = ground(world_ground_height_natural(x, z, g_wl, 9), x, z); return true; }
    }
    // (elsewhere the ground is made from the road nearest in its own measure: where that is another road, its surface)
    float d = 0.0f, h0 = 0.0f, s = 0.0f; int li = -1;
    if (!nearest(x, z, kVerge, d, h0, s, li) || li < 0 || li == line || g_lines[size_t(li)].ramp) return false;
    const float k = g_lines[size_t(li)].k, ad = std::abs(d);
    h = h0 - (std::abs(k - kCutK) < 0.005f ? cut_track::fall(ad * k, k) : cross_fall(ad));
    return true;
}

bool south_highway(float& length, float& lowest, float& highest, float& steepest, int& line) {
    if (!ready() || g_south_len <= 0.0f) return false;
    length = g_south_len; lowest = g_south_info.x; highest = g_south_info.y; steepest = g_south_info.z; line = int(g_south_info.w);
    return true;
}
int ramp_line(int r) { return (ready() && r >= 0 && r < 4) ? g_ix_line[r] : -1; }
int road_line(std::string_view id) {
    if (!ready()) return -1;
    for (const NamedRoad& n : g_named) if (n.id == id) return n.line;
    return -1;
}
std::string road_id(int line) {
    for (const NamedRoad& n : g_named) if (n.line == line) return n.id;
    return {};
}
uint64_t road_print(int line) { return (!ready() || line < 0 || size_t(line) >= g_lines.size()) ? 0 : print_of(g_lines[size_t(line)]); }
std::vector<std::string> road_ids() {
    std::vector<std::string> v;
    if (!ready()) return v;
    for (size_t li = 0; li < g_lines.size(); ++li) v.push_back(road_id(int(li)));
    return v;
}
bool road_nearest(float x, float z, float reach, RoadAt& at) {
    int li = -1;
    if (!nearest(x, z, reach, at.d, at.h, at.s, li) || li < 0) return false;
    at.id = road_id(li);
    return true;
}
bool road_point(std::string_view id, float s, glm::vec3& pos, glm::vec2& dir) { return point_on(road_line(id), s, pos, dir); }
bool road_range(std::string_view id, float& s0, float& s1) {
    const int li = road_line(id);
    if (li < 0 || g_lines[size_t(li)].s.empty()) return false;
    s0 = g_lines[size_t(li)].s.front(); s1 = g_lines[size_t(li)].s.back();
    return true;
}
float road_width(std::string_view id) { const int li = road_line(id); return li < 0 ? 0.0f : g_lines[size_t(li)].k; }
const std::vector<glm::vec3>* road_points(std::string_view id) { const int li = road_line(id); return li < 0 ? nullptr : &g_lines[size_t(li)].p; }
int tower_road_line() { return ready() ? g_tower_road : -1; }
std::vector<glm::vec3> tower_road_to_gate() {
    if (!ready() || g_tower_road < 0) return {};
    const std::vector<glm::vec3>& p = g_lines[size_t(g_tower_road)].p;
    return std::vector<glm::vec3>(p.begin(), p.begin() + long(std::min(g_tower_gate_n ? g_tower_gate_n : p.size(), p.size())));
}
bool tower_road_under_gate() { return ready() && g_tower_road >= 0 && g_tower_gate_n > 0 && g_tower_gate_n < g_lines[size_t(g_tower_road)].p.size(); }
int hospital_road_line() { return ready() ? g_hospital_road : -1; }
int shoreside_road_line() { return ready() ? g_shoreside_road : -1; }
int depot_road_line() { return ready() ? g_depot_road : -1; }
int power_road_line() { return ready() ? g_power_road : -1; }
int quarry_road_line() { return ready() ? g_quarry_road : -1; }
int hill_track_line() { return ready() ? g_hill_track : -1; }
bool hill_pullout(glm::vec2& centre, glm::vec2& along, glm::vec2& out) { centre = g_pull_c; along = g_pull_along; out = g_pull_out; return ready() && g_pull_on; }
bool in_track_works(float x, float z, float margin) {
    if (!ready() || g_hill_track < 0) return false;
    float d = 0.0f, h = 0.0f, s = 0.0f; int li = 0;
    if (!nearest_but(x, z, kFieldMaxD, d, h, s, li, -1) || std::abs(g_lines[size_t(li)].k - kCutK) > 0.005f) return false;
    const float ad = bay_ad(std::abs(d), bay_widen(x, z)), xm = ad * kCutK;      // (its pull-out: the bed reaches further - bay_ad)
    if (xm < kVerge * kCutK + cut_track::kDitchW + margin) return true;           // (the bed, its shoulders, the ditch)
    if (in_span(uint32_t(li), s)) return false;                                   // (under its bridge the land is as it was)
    const float hn = world_ground_height_natural(x, z, g_wl, 9);
    // (the earthwork: where the carved ground leaves the land - here, or `margin` nearer the line, the land taken as level)
    if (std::abs(cut_track::carve(hn, h, ad, kCutK) - hn) > 0.12f) return true;
    return margin > 0.0f && std::abs(cut_track::carve(hn, h, std::max(ad - margin / kCutK, 0.0f), kCutK) - hn) > 0.12f;
}
bool on_dirt(float x, float z) {
    float d = 0.0f, h = 0.0f, s = 0.0f; int li = 0;
    if (!nearest_but(x, z, kFieldMaxD, d, h, s, li, -1)) return false;
    if (std::abs(g_lines[size_t(li)].k - kTrackK) < 0.005f) return std::abs(d) < kVerge + 0.5f;      // (the race track: loose to its shelf's edge)
    if (std::abs(g_lines[size_t(li)].k - kCutK) < 0.005f && std::abs(d) > kVerge + 0.5f) return false;      // (a cut track: loose to its shoulder's edge)
    const bool cut = std::abs(g_lines[size_t(li)].k - kCutK) < 0.005f;
    if (!cut && (std::abs(g_lines[size_t(li)].k - kDirtK) > 0.005f || std::abs(d) > kPaved + 0.4f)) return false;
    for (const Junction& J : g_jns)
        if (J.kind == Junction::kDirtMouth && J.line == li && jn_uv(x, z, J).x < kPaved * J.km + road_surface::kDirtApron * std::max(J.km, 0.5f)) return false;      // (its mouth's asphalt apron)
    return true;
}
bool interchange(float len[4]) {
    if (!ready() || g_ix_len[0] <= 0.0f) return false;
    for (int r = 0; r < 4; ++r) len[r] = g_ix_len[r];
    return true;
}
bool deck_of(int line, float x, float z, float& h) {
    if (!ready() || line < 0 || size_t(line) >= g_lines.size()) return false;
    const Line& L = g_lines[size_t(line)];
    if (L.fly.empty()) return false;
    const glm::vec2 q(x, z);
    float best = 1e30f; bool found = false; size_t best_i = 0;
    // (a ramp's stretches - sheet, flyover, sheet - each run from one of its points to another: the piece between the last
    //  point of one and the first of the next belonged to neither. The car's ground had a hole 4 m long there - the
    //  wheels dropped 0.5 m between a sheet and a flyover's deck, "invisible walls" (2026-12-05, [probe]). A piece
    //  between two pieces of deck is deck.)
    auto deck_seg = [&](size_t i) { return L.fly[i] || (!L.sheet.empty() && L.sheet[i]); };
    for (size_t i = 0; i + 1 < L.p.size(); ++i) {
        if (!deck_seg(i) && !(i > 0 && i + 2 < L.p.size() && deck_seg(i - 1) && deck_seg(i + 1))) continue;
        const glm::vec2 a(L.p[i].x, L.p[i].z), ab = glm::vec2(L.p[i + 1].x, L.p[i + 1].z) - a;
        // (the quick reject against the piece's whole box, not its first point: a flyover's straight pieces are longer than
        //  16 m, and past 16 m from one's start it was skipped - the next piece's end, clamped, stood a step of 0.3 m
        //  higher up the grade: R3's car was thrown into the parapet, 2026-12-05 [drive])
        const glm::vec2 lo = glm::min(a, a + ab), hi = glm::max(a, a + ab);
        if (q.x < lo.x - 16.0f || q.x > hi.x + 16.0f || q.y < lo.y - 16.0f || q.y > hi.y + 16.0f) continue;
        const float tt = std::clamp(glm::dot(q - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
        const glm::vec2 dv = q - (a + ab * tt);
        const float d2 = glm::dot(dv, dv);
        if (d2 < best) { best = d2; best_i = i; h = glm::mix(L.p[i].y, L.p[i + 1].y, tt); found = true; }
    }
    if (!found) return false;
    const float ad = std::sqrt(best);
    if (ad > kPaved * L.k + 0.55f) return false;         // (the deck's half width: bridges.cpp)
    // (a sheet lies on the land the formula makes, and where the main road is the nearest that land is the main road's:
    //  the sheet is no ground of its own over that road's asphalt. Its edge stood over B's lanes where the ramps leave
    //  and join it, and a car on B taken as on the ramp (on_line) struck it, 2026-12-05 [drive]. A flyover's deck stays.)
    // (the fall as bridges.cpp draws the deck and the ground makes the ramp's shelf: cross_fall of the offset in the
    //  ramp's own measure - [roads 2026-12-05] it was that times the width class, 6 cm over both at the edge: where the
    //  car's ground took the ramp's deck in or left it out (on_line changing at a gore) the wheels met a 10 cm edge)
    h -= cross_fall(std::min(ad / L.k, kPaved));
    if (!L.sheet.empty()) h += 0.05f;                   // (a sheet lies this far over its line: bridges.cpp)
    if (!L.fly[best_i]) {
        // (only where it lies ON that road's asphalt, within a wheel's step of its surface: beside the course, climbing,
        //  a sheet stands up to 0.9 m over the course's edge and its shelf, and there it IS the ground - without it the
        //  wheel dropped off it, [probe] line 5 at 122 m. Between the two, from 6 to 20 cm over, it goes over from one to
        //  the other: no edge anywhere.)
        float d = 0.0f, h0 = 0.0f, s = 0.0f; int li = -1;
        if (nearest(x, z, kVerge, d, h0, s, li) && li >= 0 && li != line && !g_lines[size_t(li)].ramp && std::abs(d) < kPaved) {
            const float road = h0 - cross_fall(std::abs(d));
            h = glm::mix(road, h, sstep(0.06f, 0.20f, h - road));
        }
    }
    return true;
}
int on_line(float x, float z, float y) {
    if (!ready()) return -1;
    // (on a flyover's deck: within its width and at its height)
    for (size_t li = 0; li < g_lines.size(); ++li) {
        float h = 0.0f;
        if (!g_lines[li].fly.empty() && deck_of(int(li), x, z, h) && std::abs(y - h) < 2.2f) return int(li);
    }
    float d, h, s; int li = -1;
    if (nearest(x, z, kPaved + 0.4f, d, h, s, li)) return li;
    return -1;
}
bool road_under(int line, float x, float z, float reach) {
    float d, h, s; int li = -1;
    return nearest(x, z, reach, d, h, s, li) && li != line;
}
float course_length() {
 return (ready() && !g_lines.empty()) ? g_lines[0].s.back() : 0.0f; }
int line_count() { return ready() ? (g_road_count >= 0 ? g_road_count : int(g_lines.size())) : 0; }
void track_lines(int& loop, int& access) { loop = ready() ? g_track_loop : -1; access = ready() ? g_track_access : -1; }
int track_pit_line() { return ready() ? g_track_pit : -1; }
const std::vector<glm::vec3>& line_points(int line) { return g_lines[size_t(line)].p; }

glm::vec4 tightest_bend() { return g_tightest; }

bool point_along(float metres, glm::vec3& pos, glm::vec2& dir) {
    if (!ready() || g_lines.empty() || g_junction < 0) return false;
    const Line& H = g_lines[0];
    const float total = H.s.back();
    float target = std::fmod(H.s[size_t(g_junction)] + metres, total);
    if (target < 0.0f) target += total;
    size_t i = 0;
    while (i + 2 < H.p.size() && H.s[i + 1] < target) ++i;
    const float t = std::clamp((target - H.s[i]) / std::max(H.s[i + 1] - H.s[i], 1e-3f), 0.0f, 1.0f);
    pos = glm::mix(H.p[i], H.p[i + 1], t);
    dir = glm::normalize(glm::vec2(H.p[i + 1].x - H.p[i].x, H.p[i + 1].z - H.p[i].z));
    return true;
}

}  // namespace vibe::highway
