#pragma once

// ROAD SIGNS: which sign stands where, and what it says (2026-12-03).
//
// No engine types: centre lines in, a list of signs out (tests/test_road_signs.cpp). The drawing
// is vk_engine/sign_kit.h + highway_furniture.cpp; the level's rules are a file
// (assets/world/home.signs - its statements are described there and in parse() below).
//
// What is worked out here, not written down by hand:
//   * WHERE A PLACE IS REACHED FROM. A destination is a point (a place of the registry). It is
//     snapped to the nearest centre line; the roads are one graph (a side road's end joins the
//     road it ends beside; a closed line is a ring; a ramp is one-way), and the distance on a
//     sign is the shortest way through that graph from the sign's foot to the destination, plus
//     the straight rest from the road to the place - real metres, rounded as signs round.
//   * DIRECTION SIGNS: before every point where the shortest way to some destination leaves the
//     road (a junction, or the place's own entrance beside the road), for each way of travel:
//     which way to turn and how far it is; what lies straight on. A fingerpost at the turn.
//     After the junction a board with the next places and their distances.
//   * SPEED LIMITS by road, where a road is entered and after every junction; STOP / GIVE WAY
//     where a side road meets its main road; BENDS from the line's curvature; FALLING ROCKS
//     where the road runs in a cutting (from the land's height beside it); and the level's own
//     notices `ahead` of a place (low-flying aircraft, a bus stop, services, a hospital).
//   * THE PLACE OF A SIGN: on the right of the traffic it speaks to, facing it, set back from
//     the paving's edge by its size; never on a bridge, in a junction, on another road's
//     paving or in a bus bay (it is moved back up the road until it is clear, or left out);
//     never nearer than the spacing to another sign for the same traffic.
// Traffic drives on the right. Coordinates: x east, z south; a direction (x, z); the right of a
// direction f is (-f.y, f.x).

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <queue>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::road_signs {

struct Road {
    std::string name;                 // what the level's file calls it ("course", "quarry_road" ...)
    std::vector<glm::vec3> p;         // the centre line: points a few metres apart, y the surface
    float k = 1.0f;                   // its width class (engine/highway.h: 1 = a highway, asphalt to 5.5 k)
    int   oneway = 0;                 // a ramp: +1 the traffic runs along the points, -1 against them. No sign stands on one.
};

enum class Kind : uint8_t {
    Direction, Turn, Confirm, Place, Speed, Stop, GiveWay, BendLeft, BendRight, Rocks, Aircraft, Unpaved,
    Checkpoint, Restricted, DeadEnd, Parking, Bus, Services, Hospital, Warning, kCount
};
inline const char* kind_name(Kind k) {
    static const char* n[] = { "direction", "turn", "confirm", "place", "speed", "stop", "giveway", "bend_left", "bend_right", "rocks", "aircraft", "unpaved",
                               "checkpoint", "restricted", "deadend", "parking", "bus", "services", "hospital", "warning" };
    return n[size_t(k)];
}
inline bool kind_from(std::string_view s, Kind& k) {
    for (int i = 0; i < int(Kind::kCount); ++i) if (s == kind_name(Kind(i))) { k = Kind(i); return true; }
    return false;
}
// A board (text, as wide as it needs) or a plate (a fixed shape on one post).
inline bool is_board(Kind k) { return k == Kind::Direction || k == Kind::Confirm || k == Kind::Place || k == Kind::Turn || k == Kind::Restricted || k == Kind::Services; }

struct Row { int arrow = 0; std::string text, dist; };      // arrow: 0 none, 1 straight on, 2 left, 3 right
struct Sign {
    Kind      kind = Kind::Warning;
    glm::vec3 foot{0.0f};             // where its post (a board: its middle) meets the ground; y: the road's surface beside it
    glm::vec2 face{0.0f, 1.0f};       // the way its front looks (unit): against the traffic it speaks to
    int       road = -1, at = 0;      // the road and the point of its line it stands beside (-1: a fixed one)
    int       dir = 1;                // that traffic's way along the points
    float     k = 1.0f;               // the road's width class (the lettering's size follows it)
    int       value = 0;              // Speed: km/h
    std::vector<Row> rows;            // a board's lines
    std::string plate;                // a plate under a warning ("300 m", "Unpaved road", a bend's advised speed "60 km/h")
    int       side = 1;               // +1 on the right of its traffic; -1 across the road from it (a fingerpost for a left turn at the mouth's far corner)
};

// ---------------------------------------------------------------- the level's rules (a file)
struct RoadRule  { std::string name; int speed = 0; int mouth = 2; float bends = 0.0f; float walk = 0.0f; };      // walk: a pavement each side that wide (m; 0 none - engine/road_walk.h, places/road_walks.cpp)      // mouth: 0 nothing, 1 stop, 2 give way; bends: > 0 a radius, < 0 `auto` (by the limit: find_bends), 0 none
struct DestRule  { std::string id, label, place; bool has_at = false; glm::vec2 at{0.0f}; bool has_turn = false; glm::vec2 turn{0.0f}; float advance = 0.0f; bool name = false; };
struct AheadRule { Kind kind = Kind::Warning; int src = 0; std::string name; glm::vec2 at{0.0f}; float metres = 150.0f; std::string plate; };     // src: 0 a place, 1 a point, 2 a set of points
struct EdgeRule  { Kind kind = Kind::Warning; std::string road; float metres = 40.0f; std::string plate; bool free_end = false; };
struct FixedRule { Kind kind = Kind::Warning; glm::vec2 at{0.0f}; float heading = 0.0f; std::string text; };
struct Rules {
    std::vector<RoadRule> roads; RoadRule def;
    std::vector<DestRule> dests;
    std::vector<AheadRule> ahead;
    std::vector<EdgeRule> edges;
    std::vector<FixedRule> fixed;
    float rocks_cut = 0.0f, rocks_run = 60.0f;      // a cutting: the land this much over the road beside it, for this long (0: no such signs)
    float confirm = 220.0f;                         // the board of distances: this far past a junction (0: none)
    float spacing = 45.0f;                          // between two signs for the same traffic, on a highway (narrower roads: by their width, at least 18 m)
};

inline std::vector<std::string> tokens(std::string_view line) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < line.size()) {
        if (line[i] == ' ' || line[i] == '\t' || line[i] == '\r') { ++i; continue; }
        if (line[i] == '#') break;
        if (line[i] == '"') {
            const size_t e = line.find('"', i + 1);
            out.emplace_back(line.substr(i + 1, (e == std::string_view::npos ? line.size() : e) - i - 1));
            i = e == std::string_view::npos ? line.size() : e + 1;
            continue;
        }
        size_t e = i;
        while (e < line.size() && line[e] != ' ' && line[e] != '\t' && line[e] != '\r') ++e;
        out.emplace_back(line.substr(i, e - i));
        i = e;
    }
    return out;
}

// The file. A line a statement; # starts a comment; text with spaces in "quotes".
//   road <name|default> [speed <km/h>] [mouth stop|giveway|none] [bends <radius m> | auto] [walk <m>]
//   dest <id> place <name> | at <x> <z>  "<what a sign calls it>" [turn <x> <z>] [advance <m>] [name]
//   ahead <kind> place <name> | at <x> <z> | points <set>  <metres> ["plate"]
//   enter <kind> <road> <metres> ["plate"]       from each end of the road that joins another, for who drives in
//   end <kind> <road> <metres> ["plate"]         before each end that joins nothing
//   fixed <kind> <x> <z> <heading deg> ["text|second line"]      a sign beside a model's paving: its foot, the way its traffic drives (0 north, 90 east)
//   rocks <cut m> <run m>      confirm <m>      spacing <m>
inline bool parse(std::string_view text, Rules& R, std::string* error = nullptr) {
    R = Rules{};
    int ln = 0;
    auto fail = [&](const std::string& why) { if (error) *error = "line " + std::to_string(ln) + ": " + why; return false; };
    auto num = [](const std::string& s) { return float(std::atof(s.c_str())); };
    while (!text.empty()) {
        const size_t e = text.find('\n');
        const std::string_view line = text.substr(0, e);
        text = e == std::string_view::npos ? std::string_view{} : text.substr(e + 1);
        ++ln;
        const std::vector<std::string> t = tokens(line);
        if (t.empty()) continue;
        size_t i = 1;
        auto have = [&](size_t n) { return i + n <= t.size(); };
        if (t[0] == "road") {
            if (!have(1)) return fail("road: a name");
            RoadRule r; r.name = t[i++];
            while (i < t.size()) {
                if (t[i] == "speed" && have(2)) { r.speed = int(num(t[i + 1])); i += 2; }
                else if (t[i] == "bends" && have(2)) { r.bends = t[i + 1] == "auto" ? -1.0f : num(t[i + 1]); i += 2; }
                else if (t[i] == "walk" && have(2)) { r.walk = num(t[i + 1]); i += 2; }
                else if (t[i] == "mouth" && have(2)) {
                    if (t[i + 1] == "stop") r.mouth = 1; else if (t[i + 1] == "giveway") r.mouth = 2; else if (t[i + 1] == "none") r.mouth = 0; else return fail("mouth: stop, giveway or none");
                    i += 2;
                } else return fail("road: unknown word '" + t[i] + "'");
            }
            if (r.name == "default") R.def = r; else R.roads.push_back(r);
        } else if (t[0] == "dest") {
            DestRule d;
            if (!have(1)) return fail("dest: an id");
            d.id = t[i++];
            if (have(2) && t[i] == "place") { d.place = t[i + 1]; i += 2; }
            else if (have(3) && t[i] == "at") { d.has_at = true; d.at = glm::vec2(num(t[i + 1]), num(t[i + 2])); i += 3; }
            else return fail("dest: place <name> or at <x> <z>");
            if (!have(1)) return fail("dest: what a sign calls it");
            d.label = t[i++];
            while (i < t.size()) {
                if (t[i] == "turn" && have(3)) { d.has_turn = true; d.turn = glm::vec2(num(t[i + 1]), num(t[i + 2])); i += 3; }
                else if (t[i] == "advance" && have(2)) { d.advance = num(t[i + 1]); i += 2; }
                else if (t[i] == "name") { d.name = true; ++i; }
                else return fail("dest: unknown word '" + t[i] + "'");
            }
            R.dests.push_back(d);
        } else if (t[0] == "ahead") {
            AheadRule a;
            if (!have(1) || !kind_from(t[i], a.kind)) return fail("ahead: a kind of sign");
            ++i;
            if (have(2) && t[i] == "place") { a.src = 0; a.name = t[i + 1]; i += 2; }
            else if (have(3) && t[i] == "at") { a.src = 1; a.at = glm::vec2(num(t[i + 1]), num(t[i + 2])); i += 3; }
            else if (have(2) && t[i] == "points") { a.src = 2; a.name = t[i + 1]; i += 2; }
            else return fail("ahead: place <name>, at <x> <z> or points <set>");
            if (!have(1)) return fail("ahead: metres");
            a.metres = num(t[i++]);
            if (have(1)) a.plate = t[i++];
            R.ahead.push_back(a);
        } else if (t[0] == "enter" || t[0] == "end") {
            EdgeRule g; g.free_end = t[0] == "end";
            if (!have(3) || !kind_from(t[i], g.kind)) return fail(t[0] + ": <kind> <road> <metres>");
            g.road = t[i + 1]; g.metres = num(t[i + 2]); i += 3;
            if (have(1)) g.plate = t[i++];
            R.edges.push_back(g);
        } else if (t[0] == "fixed") {
            FixedRule f;
            if (!have(4) || !kind_from(t[i], f.kind)) return fail("fixed: <kind> <x> <z> <heading>");
            f.at = glm::vec2(num(t[i + 1]), num(t[i + 2])); f.heading = num(t[i + 3]); i += 4;
            if (have(1)) f.text = t[i++];
            R.fixed.push_back(f);
        } else if (t[0] == "rocks" && have(2)) { R.rocks_cut = num(t[1]); R.rocks_run = num(t[2]); }
        else if (t[0] == "confirm" && have(1)) R.confirm = num(t[1]);
        else if (t[0] == "spacing" && have(1)) R.spacing = num(t[1]);
        else return fail("unknown statement '" + t[0] + "'");
    }
    return true;
}

// A distance as a sign gives it: to 50 m under a kilometre, to 100 m under ten, whole kilometres beyond.
inline std::string fmt_dist(float m) {
    if (m < 975.0f) { const int v = std::max(50, int(std::lround(m / 50.0f)) * 50); return std::to_string(v) + " m"; }
    const float km = m / 1000.0f;
    if (km < 9.95f) { const int t = int(std::lround(km * 10.0f)); return t % 10 == 0 ? std::to_string(t / 10) + " km" : std::to_string(t / 10) + "." + std::to_string(t % 10) + " km"; }
    return std::to_string(int(std::lround(km))) + " km";
}

// ---------------------------------------------------------------- BENDS (signs round 2, 2026-12-03)
// A bend is warned of when it cannot be driven comfortably at the road's limit - not when it is tighter
// than some fixed radius: 300 m is a bend at 100 km/h and a straight at 40.
//   * What is comfortable: the sideways pull v^2 / R a driver accepts falls with speed (a share of g: 0.21 at
//     20 km/h, 0.12 at 100 and beyond - the side friction road design allows for). comfortable_kmh(R) is the
//     speed at which the bend's pull is just that.
//   * A point of the line is IN A BEND when its comfortable speed is more than 5 km/h under the limit; a bend
//     is a run of such points turning one way (gaps under 30 m belong to it) that turns 15 degrees or more.
//   * Its ADVISED SPEED is the comfortable speed of its tightest part, rounded DOWN to 10 km/h; the bend is
//     signed when that is 10 km/h or more under the limit, and the plate under the sign says it.
//   * The sign stands where a driver at the limit still has the room to come down to the advised speed
//     gently (1.5 m/s2) after two seconds: bend_warn_metres, 40 .. 250 m.
inline float comfortable_pull(float kmh) { return 9.81f * std::clamp(0.21f - (kmh - 20.0f) * (0.09f / 80.0f), 0.12f, 0.21f); }      // m/s2
inline float comfortable_kmh(float radius_m) {
    float v = 60.0f;
    for (int i = 0; i < 8; ++i) v = 3.6f * std::sqrt(comfortable_pull(v) * std::max(radius_m, 1.0f));
    return v;
}
inline int advised_kmh(float radius_m) { return std::max(10, int(comfortable_kmh(radius_m) / 10.0f) * 10); }
inline float bend_warn_metres(float limit_kmh, float advised) {
    const float v = limit_kmh / 3.6f, a = std::min(advised, limit_kmh) / 3.6f;
    return std::clamp(2.0f * v + (v * v - a * a) / (2.0f * 1.5f), 40.0f, 250.0f);
}
struct Bend { int i0 = 0, i1 = 0; float turn = 0.0f; float radius = 0.0f; int advised = 0; };      // points i0 .. i1; turn: radians, > 0 with positive curvature; radius: its tightest
// `s`: metres along at each point, `curv`: the turn per metre there (signed).
inline std::vector<Bend> find_bends(const std::vector<float>& s, const std::vector<float>& curv, float limit_kmh) {
    std::vector<Bend> out;
    const int m = int(std::min(s.size(), curv.size()));
    auto in_bend = [&](int i) { const float c = std::abs(curv[size_t(i)]); return c > 1e-5f && comfortable_kmh(1.0f / c) < limit_kmh - 5.0f; };
    for (int i = 0; i < m;) {
        if (!in_bend(i)) { ++i; continue; }
        const bool pos = curv[size_t(i)] > 0.0f;
        Bend b; b.i0 = b.i1 = i;
        float tight = 0.0f;
        int j = i;
        for (; j < m; ++j) {
            const bool same = (curv[size_t(j)] > 0.0f) == pos;
            if (in_bend(j) && same) {
                b.i1 = j; tight = std::max(tight, std::abs(curv[size_t(j)]));
            } else if (!same && in_bend(j)) break;                                  // (it turns the other way: another bend)
            else if (s[size_t(j)] - s[size_t(b.i1)] > 30.0f) break;                 // (straightened out)
        }
        for (int q = b.i0; q <= b.i1 && q + 1 < m; ++q) b.turn += curv[size_t(q)] * (s[size_t(q + 1)] - s[size_t(q)]);
        b.radius = 1.0f / tight;
        b.advised = advised_kmh(b.radius);
        if (std::abs(b.turn) >= glm::radians(15.0f) && float(b.advised) <= limit_kmh - 10.0f) out.push_back(b);
        i = std::max(b.i1 + 1, i + 1);
    }
    return out;
}

// ---------------------------------------------------------------- what the generator is given
struct Input {
    std::vector<Road> roads;
    std::function<bool(std::string_view place, glm::vec2& at)> place;           // a place of the registry: where it is
    std::map<std::string, std::vector<glm::vec2>> points;                       // named sets ("bus_stop": the bus's places)
    std::function<bool(int road, int i)> on_span;                               // a bridge or a deck at the road's point i
    std::function<float(float x, float z)> land;                                // the land's own height (for cuttings); none: no rock signs
    std::vector<glm::vec3> keep_clear;                                          // x, z, radius: no sign's foot in there (a model's paving, a mouth)
};

// The roads as one graph, and the questions asked of it. (Public for the tests.)
struct Net {
    const std::vector<Road>* roads = nullptr;
    std::vector<std::vector<float>> s;          // metres along, per point
    std::vector<int> off;                       // a road's first vertex
    std::vector<uint8_t> ring;
    struct Join { int r = 0, end = 0, m = 0, im = 0; float gap = 0.0f; bool grade_separated = false; };
    std::vector<Join> joins;                    // road r's end (0 its first point, 1 its last) meets road m at its point im
    std::vector<std::vector<std::pair<int, float>>> radj;       // per vertex: who drives INTO it, and how far
    int verts = 0;

    static glm::vec2 xz(glm::vec3 p) { return glm::vec2(p.x, p.z); }
    int  n(int r) const { return int((*roads)[size_t(r)].p.size()); }
    int  vid(int r, int i) const { return off[size_t(r)] + i; }
    float len(int r) const { return s[size_t(r)].empty() ? 0.0f : s[size_t(r)].back(); }
    glm::vec2 pt(int r, int i) const { return xz((*roads)[size_t(r)].p[size_t(i)]); }
    // the way the road runs at a point (along its points)
    glm::vec2 tangent(int r, int i) const {
        const int m = n(r);
        int a = i - 1, b = i + 1;
        if (ring[size_t(r)]) { a = (a + m) % m; b = b % m; } else { a = std::max(a, 0); b = std::min(b, m - 1); }
        const glm::vec2 d = pt(r, b) - pt(r, a);
        const float l = glm::length(d);
        return l > 1e-6f ? d / l : glm::vec2(1.0f, 0.0f);
    }
    // `metres` on from point i the way `dir` (+1 / -1): the point there, or -1 past the road's end
    int step(int r, int i, int dir, float metres) const {
        const int m = n(r);
        float left = metres;
        while (left > 0.0f) {
            int j = i + dir;
            if (j < 0 || j >= m) { if (!ring[size_t(r)]) return -1; j = (j + m) % m; }
            left -= glm::distance(pt(r, i), pt(r, j));
            i = j;
        }
        return i;
    }
    // metres from point a on to point b the way `dir` (a ring: round it), or -1 when b is not that way
    float ahead(int r, int a, int b, int dir) const {
        const float d = (s[size_t(r)][size_t(b)] - s[size_t(r)][size_t(a)]) * float(dir);
        if (d >= 0.0f) return d;
        return ring[size_t(r)] ? d + len(r) + glm::distance(pt(r, 0), pt(r, n(r) - 1)) : -1.0f;
    }
    // the nearest point of any road that carries signs (two-way), within `reach`
    bool snap(glm::vec2 q, float reach, int& r, int& i, float* gap = nullptr, int but = -1, bool ramps = false) const {
        float best = reach * reach; bool found = false;
        for (int a = 0; a < int(roads->size()); ++a) {
            if (a == but || (((*roads)[size_t(a)].oneway != 0) != ramps)) continue;
            for (int b = 0; b < n(a); ++b) {
                const glm::vec2 d = pt(a, b) - q;
                const float d2 = glm::dot(d, d);
                if (d2 < best) { best = d2; r = a; i = b; found = true; }
            }
        }
        if (found && gap) *gap = std::sqrt(best);
        return found;
    }
    void build(const std::vector<Road>& R) {
        roads = &R;
        s.assign(R.size(), {}); off.assign(R.size(), 0); ring.assign(R.size(), 0); joins.clear();
        verts = 0;
        for (size_t r = 0; r < R.size(); ++r) {
            off[r] = verts; verts += int(R[r].p.size());
            s[r].assign(R[r].p.size(), 0.0f);
            for (size_t i = 1; i < R[r].p.size(); ++i) s[r][i] = s[r][i - 1] + glm::distance(xz(R[r].p[i]), xz(R[r].p[i - 1]));
            ring[r] = R[r].p.size() > 8 && s[r].back() > 200.0f && glm::distance(xz(R[r].p.front()), xz(R[r].p.back())) < 30.0f;
        }
        radj.assign(size_t(verts), {});
        auto edge = [&](int from, int to, float w) { radj[size_t(to)].emplace_back(from, w); };
        for (int r = 0; r < int(R.size()); ++r) {
            const int o = R[size_t(r)].oneway, m = n(r);
            for (int i = 0; i + 1 < m; ++i) {
                const float w = s[size_t(r)][size_t(i + 1)] - s[size_t(r)][size_t(i)];
                if (o >= 0) edge(vid(r, i), vid(r, i + 1), w);
                if (o <= 0) edge(vid(r, i + 1), vid(r, i), w);
            }
            if (ring[size_t(r)]) { const float w = glm::distance(pt(r, 0), pt(r, m - 1)); edge(vid(r, m - 1), vid(r, 0), w); edge(vid(r, 0), vid(r, m - 1), w); }
        }
        // A road's end joins the road it ends beside (a two-way road before a ramp).
        for (int r = 0; r < int(R.size()); ++r) {
            if (ring[size_t(r)] || n(r) < 2) continue;
            for (int end = 0; end < 2; ++end) {
                const int ie = end ? n(r) - 1 : 0;
                Join j; j.r = r; j.end = end;
                if (!snap(pt(r, ie), 30.0f, j.m, j.im, &j.gap, r, false) && !snap(pt(r, ie), 30.0f, j.m, j.im, &j.gap, r, true)) continue;
                const int o = R[size_t(r)].oneway;
                const bool starts = (o > 0 && end == 0) || (o < 0 && end == 1), ends = (o > 0 && end == 1) || (o < 0 && end == 0);
                if (!ends) edge(vid(j.m, j.im), vid(r, ie), j.gap);          // (one drives from the main road into it)
                if (!starts) edge(vid(r, ie), vid(j.m, j.im), j.gap);        // (and out of it onto the main road)
                joins.push_back(j);
            }
        }
        // Where ramps leave a road, a two-way road that ends there too goes over or under it: an
        // interchange. Its end is no mouth and no turn (the ramps are).
        for (Join& j : joins) {
            if (R[size_t(j.r)].oneway != 0) continue;
            for (const Join& q : joins)
                if (R[size_t(q.r)].oneway != 0 && q.m == j.m && std::abs(s[size_t(j.m)][size_t(q.im)] - s[size_t(j.m)][size_t(j.im)]) < 500.0f) { j.grade_separated = true; break; }
        }
    }
    // metres to drive from every vertex to vertex `to` (1e30: no way)
    std::vector<float> to(int to_v) const {
        std::vector<float> d(size_t(verts), 1e30f);
        using Q = std::pair<float, int>;
        std::priority_queue<Q, std::vector<Q>, std::greater<Q>> q;
        d[size_t(to_v)] = 0.0f; q.emplace(0.0f, to_v);
        while (!q.empty()) {
            const auto [dv, v] = q.top(); q.pop();
            if (dv > d[size_t(v)]) continue;
            for (const auto& [u, w] : radj[size_t(v)])
                if (dv + w < d[size_t(u)]) { d[size_t(u)] = dv + w; q.emplace(dv + w, u); }
        }
        return d;
    }
};

// How far from the centre line a sign's foot stands: beyond the paving's edge by its size.
inline float lateral(Kind kind, float k) { return 5.5f * k + (is_board(kind) ? (k > 0.8f ? 2.7f : 1.9f) : 1.5f); }

// All of a level's signs. `log`: a line a sign that was left out or moved, and the totals.
inline std::vector<Sign> generate(const Rules& R, const Input& in, std::string* log = nullptr) {
    std::vector<Sign> out;
    Net N; N.build(in.roads);
    const std::vector<Road>& roads = in.roads;
    auto say = [&](const std::string& s) { if (log) { *log += s; *log += '\n'; } };
    auto rule_of = [&](int r) -> const RoadRule& { for (const RoadRule& q : R.roads) if (q.name == roads[size_t(r)].name) return q; return R.def; };
    auto road_named = [&](const std::string& nm) { for (int r = 0; r < int(roads.size()); ++r) if (roads[size_t(r)].name == nm) return r; return -1; };
    auto right_of = [](glm::vec2 f) { return glm::vec2(-f.y, f.x); };
    // a board's lines from one text: "first|second|third"
    auto lines = [](const std::string& text, std::vector<Row>& rows) {
        size_t a = 0;
        while (a <= text.size()) { const size_t e = text.find('|', a); rows.push_back({ 0, text.substr(a, e == std::string::npos ? std::string::npos : e - a), {} }); if (e == std::string::npos) break; a = e + 1; }
    };

    // ---- the destinations: where each is, where the road is left for it
    struct Dest { const DestRule* rule; glm::vec2 at; int r = -1, i = 0; float extra = 0.0f; bool at_end = false; std::vector<float> d; };
    std::vector<Dest> dests;
    for (const DestRule& dr : R.dests) {
        Dest d; d.rule = &dr; d.at = dr.at;
        if (!dr.has_at && !(in.place && in.place(dr.place, d.at))) { say("dest " + dr.id + ": no such place '" + dr.place + "'"); continue; }
        const glm::vec2 from = dr.has_turn ? dr.turn : d.at;
        float gap = 0.0f;
        if (!N.snap(from, 1500.0f, d.r, d.i, &gap)) { say("dest " + dr.id + ": no road within 1500 m"); continue; }
        d.extra = glm::distance(N.pt(d.r, d.i), d.at);
        if (d.extra < 25.0f) d.extra = 0.0f;
        d.at_end = !N.ring[size_t(d.r)] && (N.s[size_t(d.r)][size_t(d.i)] < 25.0f || N.len(d.r) - N.s[size_t(d.r)][size_t(d.i)] < 25.0f);
        d.d = N.to(N.vid(d.r, d.i));
        dests.push_back(std::move(d));
    }
    auto dist_to = [&](const Dest& d, int r, int i) { return d.d[size_t(N.vid(r, i))] + d.extra; };

    for (const Net::Join& j : N.joins)
        say("join: " + roads[size_t(j.r)].name + (j.end ? " (its last point)" : " (its first point)") + " meets " + roads[size_t(j.m)].name + " at " + std::to_string(int(N.s[size_t(j.m)][size_t(j.im)])) + " m (" +
            std::to_string(int(N.pt(j.m, j.im).x)) + ", " + std::to_string(int(N.pt(j.m, j.im).y)) + ")" + (j.grade_separated ? ", grade-separated" : ""));
    // ---- where no sign stands: junctions (on both roads), the bus's bays, what the caller names
    struct Zone { int r; float s, half; bool junction; };       // junction: roads meet there (a fingerpost is not moved back through one); else a model's way in, a bus bay
    std::vector<Zone> zones;
    for (const Net::Join& j : N.joins) {
        const float km = roads[size_t(j.m)].k, kr = roads[size_t(j.r)].k;
        zones.push_back({ j.m, N.s[size_t(j.m)][size_t(j.im)], 5.5f * kr + 10.0f, true });
        if (roads[size_t(j.r)].oneway == 0) zones.push_back({ j.r, j.end ? N.len(j.r) : 0.0f, std::max(5.5f * km + 2.0f - j.gap, 2.0f), true });
    }
    for (const Dest& d : dests) if (!d.at_end && d.extra > 0.0f) zones.push_back({ d.r, N.s[size_t(d.r)][size_t(d.i)], 20.0f, false });
    if (auto it = in.points.find("bus_stop"); it != in.points.end())
        for (const glm::vec2& q : it->second) { int r, i; if (N.snap(q, 80.0f, r, i)) zones.push_back({ r, N.s[size_t(r)][size_t(i)], 26.0f, false }); }
    // (a place with a bus BAY: the paving is wider from taper to taper - 12 m to each stop, 10 m of bay, 14 m of taper, and room)
    if (auto it = in.points.find("bus_bay"); it != in.points.end())
        for (const glm::vec2& q : it->second) { int r, i; if (N.snap(q, 80.0f, r, i)) zones.push_back({ r, N.s[size_t(r)][size_t(i)], 40.0f, false }); }
    // (but_s: not the way in at these metres - a fingerpost for a LEFT turn into it stands across the road from that way in)
    auto in_zone = [&](int r, int i, bool junctions_only = false, float but_s = -1e9f) {
        const float s = N.s[size_t(r)][size_t(i)];
        for (const Zone& z : zones) {
            if (z.r != r || (junctions_only && !z.junction) || (!z.junction && std::abs(z.s - but_s) < 1.0f && z.half < 21.0f)) continue;
            float d = std::abs(s - z.s);
            if (N.ring[size_t(r)]) d = std::min(d, N.len(r) - d);
            if (d < z.half) return true;
        }
        return false;
    };
    auto foot_of = [&](Kind kind, int r, int i, int dir, int side = 1) {
        const glm::vec2 t = N.tangent(r, i) * float(dir);
        return N.pt(r, i) + right_of(t) * (lateral(kind, roads[size_t(r)].k) * float(side));
    };
    auto foot_clear = [&](glm::vec2 f, int r) {
        for (const glm::vec3& c : in.keep_clear) if (glm::distance(f, glm::vec2(c.x, c.y)) < c.z) return false;
        for (int o = 0; o < int(roads.size()); ++o) {
            if (o == r) continue;
            const float need = 5.5f * roads[size_t(o)].k + 1.5f;
            for (int b = 0; b < N.n(o); ++b) { const glm::vec2 d = N.pt(o, b) - f; if (glm::dot(d, d) < need * need) return false; }
        }
        return true;
    };

    // ---- candidates, then their places
    // redo: a board's lines again for the place it got (its distances are from its own foot); toward: how many 10 m
    // steps it may also be tried NEARER what it speaks of (a direction board: up to where it is still an advance
    // board); turn_i / turn_half: a fingerpost's turn and the half-width of that turn's zone.
    struct Cand { Sign sg; int pri; bool fixed_place; std::function<void(Sign&, int)> redo; int toward = 0; int turn_i = -1; float turn_half = 0.0f; };
    std::vector<Cand> cands;
    auto add = [&](Kind kind, int r, int i, int dir, int pri, bool fixed_place = false) -> Sign& {
        Cand c; c.sg.kind = kind; c.sg.road = r; c.sg.at = i; c.sg.dir = dir; c.sg.k = roads[size_t(r)].k; c.pri = pri; c.fixed_place = fixed_place;
        cands.push_back(std::move(c));
        return cands.back().sg;
    };
    auto two_way = [&](int r) { return roads[size_t(r)].oneway == 0; };

    // ---- the turns: (road, point) where the way to some destination leaves the road
    struct Turn { int r, i; int arrow[2]; std::vector<int> dests; };        // arrow[0]: for the traffic along the points, [1] against; 0: not for that traffic
    std::vector<Turn> turns;
    for (const Net::Join& j : N.joins) {
        if (j.grade_separated || !two_way(j.m)) continue;
        const int o = roads[size_t(j.r)].oneway;
        const bool can_enter = o == 0 || (o > 0 && j.end == 0) || (o < 0 && j.end == 1);
        if (!can_enter) continue;
        const int ie = j.end ? N.n(j.r) - 1 : 0;
        Turn t; t.r = j.m; t.i = j.im;
        // the way the side road leaves: to its point some 25 m in
        const int in25 = N.step(j.r, ie, j.end ? -1 : 1, 25.0f);
        const glm::vec2 w = glm::normalize(N.pt(j.r, in25 >= 0 ? in25 : (j.end ? 0 : N.n(j.r) - 1)) - N.pt(j.m, j.im));
        for (int a = 0; a < 2; ++a) {
            const glm::vec2 f = N.tangent(j.m, j.im) * (a ? -1.0f : 1.0f);
            const bool right = glm::dot(w, right_of(f)) > 0.0f;
            // (a ramp leaves ahead and to the right only)
            t.arrow[a] = o != 0 ? ((right && glm::dot(w, f) > -0.2f) ? 3 : 0) : (right ? 3 : 2);
            // (where the road itself ends and goes on as the ramp: straight on - a line on the board, no turn and no fingerpost)
            const float left_m = a ? N.s[size_t(j.m)][size_t(j.im)] : N.len(j.m) - N.s[size_t(j.m)][size_t(j.im)];
            if (o != 0 && !N.ring[size_t(j.m)] && left_m < 40.0f && glm::dot(w, f) > 0.5f) t.arrow[a] = 1;
        }
        for (size_t k = 0; k < dests.size(); ++k) {
            // (the shortest way from here goes up the side road: through its point 25 m in - its first point may lie ON this road)
            const int in = in25 >= 0 ? in25 : ie;
            const float here = dests[k].d[size_t(N.vid(j.m, j.im))], there = dests[k].d[size_t(N.vid(j.r, in))];
            const float via = there + std::abs(N.s[size_t(j.r)][size_t(in)] - N.s[size_t(j.r)][size_t(ie)]) + j.gap;
            if (here < 1e29f && there < here && std::abs(here - via) < 0.5f) t.dests.push_back(int(k));
        }
        if (!t.dests.empty()) turns.push_back(std::move(t));
    }
    for (size_t k = 0; k < dests.size(); ++k) {
        const Dest& d = dests[k];
        if (d.at_end || d.extra <= 0.0f || !two_way(d.r)) continue;
        Turn t; t.r = d.r; t.i = d.i;
        const glm::vec2 w = d.at - N.pt(d.r, d.i);
        for (int a = 0; a < 2; ++a) t.arrow[a] = glm::dot(w, right_of(N.tangent(d.r, d.i) * (a ? -1.0f : 1.0f))) > 0.0f ? 3 : 2;
        t.dests.push_back(int(k));
        turns.push_back(std::move(t));
    }
    // what lies straight on from (r, i) the way dir: the nearest destinations that come nearer that way
    auto straight_on = [&](int r, int i, int dir, const std::vector<int>& but, size_t most) {
        std::vector<std::pair<float, int>> v;
        const int j = N.step(r, i, dir, 40.0f);
        if (j < 0) return v;
        for (size_t k = 0; k < dests.size(); ++k) {
            if (std::find(but.begin(), but.end(), int(k)) != but.end()) continue;
            const float a = dests[k].d[size_t(N.vid(r, i))], b = dests[k].d[size_t(N.vid(r, j))];
            if (b < 1e29f && b + 5.0f < a) v.emplace_back(b + dests[k].extra, int(k));
        }
        std::sort(v.begin(), v.end());
        if (v.size() > most) v.resize(most);
        return v;
    };
    for (int r = 0; r < int(roads.size()); ++r) {
        if (!two_way(r)) continue;
        const bool major = roads[size_t(r)].k > 0.8f;
        for (int a = 0; a < 2; ++a) {
            const int dir = a ? -1 : 1;
            std::vector<const Turn*> ts;
            for (const Turn& t : turns) if (t.r == r && t.arrow[a] != 0) ts.push_back(&t);
            if (ts.empty()) continue;
            std::sort(ts.begin(), ts.end(), [&](const Turn* x, const Turn* y) { return N.s[size_t(r)][size_t(x->i)] * float(dir) < N.s[size_t(r)][size_t(y->i)] * float(dir); });
            // (on a ring the first of them may belong with the last: good enough - a group is at most 250 m long)
            for (size_t g0 = 0; g0 < ts.size();) {
                size_t g1 = g0 + 1;
                while (g1 < ts.size() && std::abs(N.s[size_t(r)][size_t(ts[g1]->i)] - N.s[size_t(r)][size_t(ts[g0]->i)]) < 250.0f) ++g1;
                std::vector<int> all;
                std::vector<std::pair<int, int>> trn;          // arrow, destination
                float adv = major ? 300.0f : 120.0f;
                for (size_t g = g0; g < g1; ++g) for (int k : ts[g]->dests) { all.push_back(k); trn.push_back({ ts[g]->arrow[a], k }); if (dests[size_t(k)].rule->advance > 0.0f) adv = std::max(adv, dests[size_t(k)].rule->advance); }
                const int first_i = ts[g0]->i, last_i = ts[g1 - 1]->i;
                // The board's lines for where it stands (its distances are from its own foot). Part 0: what lies straight
                // on (two places, and what the road itself goes on to), then the four nearest turns. Part 1: the turns
                // that found no room on it - a second board, further back.
                auto fill = [&, r, dir, all, trn, last_i](Sign& sg, int at, int part) {
                    std::vector<Row> on, turn;
                    auto have = [&](const std::string& label) { for (const Row& w : on) if (w.text == label) return true; for (const Row& w : turn) if (w.text == label) return true; return false; };
                    for (const auto& [dd, k] : straight_on(r, last_i, dir, all, 2)) if (dd > 0.0f) on.push_back({ 1, dests[size_t(k)].rule->label, fmt_dist(dist_to(dests[size_t(k)], r, at)) });
                    std::vector<std::pair<float, std::pair<int, int>>> tr;
                    for (const auto& q : trn) tr.push_back({ dist_to(dests[size_t(q.second)], r, at), q });
                    std::sort(tr.begin(), tr.end());
                    for (const auto& q : tr) if (q.second.first == 1 && on.size() < 3 && !have(dests[size_t(q.second.second)].rule->label)) on.push_back({ 1, dests[size_t(q.second.second)].rule->label, fmt_dist(q.first) });
                    for (const auto& q : tr) if (q.second.first != 1 && !have(dests[size_t(q.second.second)].rule->label)) turn.push_back({ q.second.first, dests[size_t(q.second.second)].rule->label, fmt_dist(q.first) });
                    sg.rows.clear();
                    if (part == 0) { sg.rows = on; for (size_t i = 0; i < turn.size() && i < 4; ++i) sg.rows.push_back(turn[i]); }
                    else for (size_t i = 4; i < turn.size() && i < 8; ++i) sg.rows.push_back(turn[i]);
                };
                // the board before the first of them
                int at = N.step(r, first_i, -dir, adv);
                if (at < 0 && N.s[size_t(r)][size_t(first_i)] * float(dir) > 0.0f) at = N.step(r, first_i, -dir, 0.5f * N.ahead(r, dir > 0 ? 0 : N.n(r) - 1, first_i, dir));
                if (at >= 0 && N.ahead(r, at, first_i, dir) > 70.0f) {
                    Sign probe; fill(probe, at, 1);
                    {
                        Sign& sg = add(Kind::Direction, r, at, dir, 2);
                        fill(sg, at, 0);
                        cands.back().redo = [fill](Sign& s, int where) { fill(s, where, 0); };
                        // (no clear place back up the road: nearer the turn, while it is still a board IN ADVANCE of it)
                        cands.back().toward = int(std::max(0.0f, N.ahead(r, at, first_i, dir) - (major ? 110.0f : 45.0f)) / 10.0f);
                    }
                    if (!probe.rows.empty()) {
                        const int at2 = N.step(r, at, -dir, major ? 90.0f : 40.0f);
                        if (at2 >= 0) { Sign& s2 = add(Kind::Direction, r, at2, dir, 2); fill(s2, at2, 1); cands.back().redo = [fill](Sign& s, int where) { fill(s, where, 1); }; }
                    }
                }
                // a fingerpost at each turn
                for (size_t g = g0; g < g1; ++g) {
                    const int arrow = ts[g]->arrow[a], ti = ts[g]->i;
                    if (arrow == 1) continue;
                    const int tp = N.step(r, ti, -dir, major ? 30.0f : 16.0f);
                    if (tp < 0) continue;
                    const std::vector<int> ds = ts[g]->dests;
                    auto fill_t = [&, r, arrow, ds](Sign& sg, int where) {
                        sg.rows.clear();
                        for (int k : ds) {
                            const float dd = dist_to(dests[size_t(k)], r, where);
                            sg.rows.push_back({ arrow, dests[size_t(k)].rule->label, dd > 120.0f ? fmt_dist(dd) : std::string() });
                        }
                    };
                    Sign& sg = add(Kind::Turn, r, tp, dir, 1);
                    fill_t(sg, tp);
                    cands.back().redo = fill_t;
                    if (arrow == 2) {
                        cands.back().turn_i = ti; cands.back().turn_half = 20.0f;
                        for (const Zone& z : zones) if (z.r == r && std::abs(z.s - N.s[size_t(r)][size_t(ti)]) < 1.0f) cands.back().turn_half = std::max(cands.back().turn_half, z.half);
                    }
                }
                // past the last of them: what comes next, and how far
                if (major && R.confirm > 0.0f) {
                    const int cp = N.step(r, last_i, dir, R.confirm);
                    if (cp >= 0) {
                        auto fill_c = [&, r, dir](Sign& sg, int where) {
                            sg.rows.clear();
                            for (const auto& [dd, k] : straight_on(r, where, dir, {}, 3)) if (dd > 0.0f) sg.rows.push_back({ 0, dests[size_t(k)].rule->label, fmt_dist(dist_to(dests[size_t(k)], r, where)) });
                        };
                        Sign probe; fill_c(probe, cp);
                        if (!probe.rows.empty()) { Sign& sg = add(Kind::Confirm, r, cp, dir, 6); sg.rows = probe.rows; cands.back().redo = fill_c; cands.back().toward = 20; }      // (no place back toward the junction: up to 200 m further on)
                    }
                }
                g0 = g1;
            }
        }
    }
    // ---- at the END of a side road, for who drives up to the road it meets: which way along that road each place
    //      lies (a board before the mouth; the nearest places each way). Signs round 2: a T had its boards on the
    //      main road only - who came down the lane had a stop sign and no word of where left and right lead.
    for (const Net::Join& j : N.joins) {
        if (j.grade_separated || !two_way(j.r) || !two_way(j.m)) continue;
        const int r = j.r, ie = j.end ? N.n(r) - 1 : 0, inward = j.end ? -1 : 1;
        const int in25 = N.step(r, ie, inward, 25.0f);
        const int mp = N.step(j.m, j.im, 1, 40.0f), mm = N.step(j.m, j.im, -1, 40.0f);
        if (in25 < 0) continue;
        const glm::vec2 arrive = glm::normalize(N.pt(j.m, j.im) - N.pt(r, in25));
        std::vector<std::pair<int, int>> trn;          // arrow, destination
        for (size_t k = 0; k < dests.size(); ++k) {
            const std::vector<float>& d = dests[k].d;
            const float here = d[size_t(N.vid(r, ie))];
            if (here > 1e29f || d[size_t(N.vid(r, in25))] < here) continue;       // (no way there, or it lies back up this road)
            const float dp = mp >= 0 ? d[size_t(N.vid(j.m, mp))] : 1e30f, dm = mm >= 0 ? d[size_t(N.vid(j.m, mm))] : 1e30f;
            if (std::min(dp, dm) > 1e29f) continue;
            const glm::vec2 f = N.tangent(j.m, j.im) * (dp <= dm ? 1.0f : -1.0f);
            trn.push_back({ glm::dot(f, right_of(arrive)) > 0.0f ? 3 : 2, int(k) });
        }
        if (trn.empty()) continue;
        const bool major = roads[size_t(r)].k > 0.8f;
        const float back = std::min(major ? 150.0f : 70.0f, 0.4f * N.len(r));
        const int at = N.step(r, ie, inward, back);
        if (at < 0) continue;
        const size_t most = major ? 3 : 2;
        auto fill = [&, r, trn, most](Sign& sg, int where) {
            sg.rows.clear();
            std::vector<std::pair<float, std::pair<int, int>>> tr;
            for (const auto& q : trn) tr.push_back({ dist_to(dests[size_t(q.second)], r, where), q });
            std::sort(tr.begin(), tr.end());
            for (int arrow : { 2, 3 }) {                                           // (left first, then right; each the nearest first)
                size_t n = 0;
                for (const auto& q : tr) if (q.second.first == arrow && n < most) { sg.rows.push_back({ arrow, dests[size_t(q.second.second)].rule->label, fmt_dist(q.first) }); ++n; }
            }
        };
        Sign& sg = add(Kind::Direction, r, at, -inward, 2);
        fill(sg, at);
        cands.back().redo = fill;
        cands.back().toward = int(std::max(0.0f, back - (major ? 60.0f : 30.0f)) / 10.0f);
    }
    // ---- a place's name where one arrives: before the end of the road that leads to it, or at its entrance beside the road
    for (const Dest& d : dests) {
        if (!d.rule->name) continue;
        for (int dir : { 1, -1 }) {
            if (d.at_end && ((dir > 0) != (d.i > N.n(d.r) / 2))) continue;       // (only for who drives toward that end)
            const int at = N.step(d.r, d.i, -dir, d.at_end ? 45.0f : 110.0f);
            if (at < 0) continue;
            add(Kind::Place, d.r, at, dir, 7).rows.push_back({ 0, d.rule->label, {} });
        }
    }
    // ---- junction by junction: stop / give way on the side road, the limits beyond it
    for (const Net::Join& j : N.joins) {
        if (j.grade_separated || !two_way(j.r) || !two_way(j.m)) continue;
        const RoadRule& rr = rule_of(j.r);
        const int ie = j.end ? N.n(j.r) - 1 : 0, inward = j.end ? -1 : 1;
        const float km = roads[size_t(j.m)].k, kr = roads[size_t(j.r)].k;
        if (rr.mouth != 0) {
            // (beside the side road just before the main road's paving and the mouth's rounded corners)
            const int at = N.step(j.r, ie, inward, std::max(5.5f * km + 2.5f + (kr > 0.6f ? 3.0f : 0.5f) - j.gap, 1.0f));
            if (at >= 0) add(rr.mouth == 1 ? Kind::Stop : Kind::GiveWay, j.r, at, -inward, 0, true);
        }
        if (rr.speed > 0) { const int at = N.step(j.r, ie, inward, std::min(60.0f, 0.3f * N.len(j.r))); if (at >= 0) add(Kind::Speed, j.r, at, inward, 5).value = rr.speed; }
        const RoadRule& mr = rule_of(j.m);
        if (mr.speed > 0)
            for (int dir : { 1, -1 }) { const int at = N.step(j.m, j.im, dir, 110.0f); if (at >= 0) add(Kind::Speed, j.m, at, dir, 5).value = mr.speed; }
    }
    // (a road nobody joins - a ring by itself - still has its limit: every 2.5 km)
    for (int r = 0; r < int(roads.size()); ++r) {
        const RoadRule& rr = rule_of(r);
        if (!two_way(r) || rr.speed <= 0 || N.len(r) < 3000.0f) continue;
        for (int dir : { 1, -1 })
            for (float s = dir > 0 ? 400.0f : 1650.0f; s < N.len(r); s += 2500.0f) {
                const int at = N.step(r, 0, 1, s);
                if (at >= 0) add(Kind::Speed, r, at, dir, 8).value = rr.speed;
            }
    }
    // ---- the level's own: `enter` and `end`
    for (const EdgeRule& g : R.edges) {
        const int r = road_named(g.road);
        if (r < 0 || N.ring[size_t(r)]) { say(std::string(g.free_end ? "end " : "enter ") + kind_name(g.kind) + ": no such road '" + g.road + "'"); continue; }
        for (int end = 0; end < 2; ++end) {
            bool joined = false;
            for (const Net::Join& j : N.joins) joined = joined || (j.r == r && j.end == end);
            if (joined == g.free_end) continue;
            const int ie = end ? N.n(r) - 1 : 0, inward = end ? -1 : 1;
            const int at = N.step(r, ie, inward, g.metres);
            if (at < 0) continue;
            Sign& sg = add(g.kind, r, at, g.free_end ? -inward : inward, 3);
            sg.plate = g.plate;
            if (is_board(g.kind)) lines(g.plate, sg.rows);
        }
    }
    // ---- ... and `ahead` of a place
    for (const AheadRule& a : R.ahead) {
        std::vector<glm::vec2> pts;
        if (a.src == 1) pts.push_back(a.at);
        else if (a.src == 0) { glm::vec2 q; if (in.place && in.place(a.name, q)) pts.push_back(q); else say(std::string("ahead ") + kind_name(a.kind) + ": no such place '" + a.name + "'"); }
        else if (auto it = in.points.find(a.name); it != in.points.end()) pts = it->second;
        for (const glm::vec2& q : pts) {
            int r, i;
            if (!N.snap(q, 1500.0f, r, i)) continue;
            for (int dir : { 1, -1 }) {
                const int at = N.step(r, i, -dir, a.metres);
                if (at < 0) continue;
                Sign& sg = add(a.kind, r, at, dir, 3);
                sg.plate = a.plate.empty() ? fmt_dist(a.metres) : a.plate;
                if (is_board(a.kind)) sg.rows.push_back({ 0, sg.plate, {} });
            }
        }
    }
    // ---- bends. `bends auto`: by what the limit lets a driver take (find_bends, above); `bends <radius>`: where the
    //      line turns tighter than that for 25 degrees or more.
    for (int r = 0; r < int(roads.size()); ++r) {
        const RoadRule& rr = rule_of(r);
        const int m = N.n(r);
        const bool by_speed = rr.bends < 0.0f;
        if (!two_way(r) || rr.bends == 0.0f || m < 12 || (by_speed && rr.speed <= 0)) continue;
        // the turn per metre at each point, from the points some 20 m either side
        std::vector<float> curv(size_t(m), 0.0f);
        for (int i = 0; i < m; ++i) {
            const int a = N.step(r, i, -1, 20.0f), b = N.step(r, i, 1, 20.0f);
            if (a < 0 || b < 0) continue;
            const glm::vec2 u = N.pt(r, i) - N.pt(r, a), v = N.pt(r, b) - N.pt(r, i);
            const float lu = glm::length(u), lv = glm::length(v);
            if (lu < 1.0f || lv < 1.0f) continue;
            curv[size_t(i)] = std::atan2(u.x * v.y - u.y * v.x, glm::dot(u, v)) / (0.5f * (lu + lv));       // (> 0: turning right along the points)
        }
        struct Run { int i0, i1; float turn; int advised; };
        std::vector<Run> runs;
        if (by_speed) {
            for (const Bend& b : find_bends(N.s[size_t(r)], curv, float(rr.speed))) {
                runs.push_back({ b.i0, b.i1, b.turn, b.advised });
                say("bend: " + roads[size_t(r)].name + " at " + std::to_string(int(N.s[size_t(r)][size_t(b.i0)])) + " m, radius " + std::to_string(int(b.radius)) + " m, " + std::to_string(int(glm::degrees(std::abs(b.turn)))) + " degrees: advised " + std::to_string(b.advised) + " km/h");
            }
        } else {
            for (int i = 0; i < m;) {
                if (std::abs(curv[size_t(i)]) < 1.0f / rr.bends) { ++i; continue; }
                int j = i; float turn = 0.0f;
                while (j < m && std::abs(curv[size_t(j)]) >= 1.0f / rr.bends && (curv[size_t(j)] > 0.0f) == (curv[size_t(i)] > 0.0f)) {
                    if (j + 1 < m) turn += curv[size_t(j)] * (N.s[size_t(r)][size_t(j + 1)] - N.s[size_t(r)][size_t(j)]);
                    ++j;
                }
                if (std::abs(turn) > glm::radians(25.0f)) runs.push_back({ i, j - 1, turn, 0 });
                i = j;
            }
        }
        const float fixed_before = roads[size_t(r)].k > 0.8f ? 130.0f : 50.0f;
        // (a second bend right after the first: one sign - within 350 m, or by the limit within twelve seconds' drive)
        const float again = by_speed ? std::max(120.0f, 12.0f * float(rr.speed) / 3.6f) : 350.0f;
        for (int dir : { 1, -1 }) {
            float last = -1e9f;
            for (size_t q = 0; q < runs.size(); ++q) {
                const Run& b = runs[dir > 0 ? q : runs.size() - 1 - q];
                const int first = dir > 0 ? b.i0 : b.i1;
                const float along = N.s[size_t(r)][size_t(first)] * float(dir);
                if (along - last < again) { last = along; continue; }
                last = along;
                const float before = by_speed ? bend_warn_metres(float(rr.speed), float(b.advised)) : fixed_before;
                const int at = N.step(r, first, -dir, before);
                if (at < 0) continue;
                Sign& sg = add((b.turn * float(dir) > 0.0f) ? Kind::BendRight : Kind::BendLeft, r, at, dir, 4);
                cands.back().toward = int(0.75f * before / 10.0f);              // (no place that far back: nearer the bend, a quarter of the way at least)
                if (b.advised > 0) sg.plate = std::to_string(b.advised) + " km/h";
            }
        }
    }
    // ---- cuttings: the land stands over the road beside it
    if (R.rocks_cut > 0.0f && in.land) {
        for (int r = 0; r < int(roads.size()); ++r) {
            if (!two_way(r)) continue;
            const int m = N.n(r);
            const float k = roads[size_t(r)].k, side = 8.0f * k + 7.0f;
            std::vector<uint8_t> cut(size_t(m), 0);
            for (int i = 0; i < m; ++i) {
                if (in.on_span && in.on_span(r, i)) continue;
                const glm::vec2 p = N.pt(r, i), nrm = right_of(N.tangent(r, i));
                const float y = roads[size_t(r)].p[size_t(i)].y;
                cut[size_t(i)] = std::max(in.land(p.x + nrm.x * side, p.y + nrm.y * side), in.land(p.x - nrm.x * side, p.y - nrm.y * side)) - y > R.rocks_cut;
            }
            struct Run { int i0, i1; };
            std::vector<Run> runs;
            for (int i = 0; i < m;) {
                if (!cut[size_t(i)]) { ++i; continue; }
                int j = i; while (j < m && cut[size_t(j)]) ++j;
                if (N.s[size_t(r)][size_t(j - 1)] - N.s[size_t(r)][size_t(i)] >= R.rocks_run) {
                    if (!runs.empty() && N.s[size_t(r)][size_t(i)] - N.s[size_t(r)][size_t(runs.back().i1)] < 400.0f) runs.back().i1 = j - 1;      // (one cutting after another: one stretch)
                    else runs.push_back({ i, j - 1 });
                }
                i = j;
            }
            for (const Run& b : runs)
                for (int dir : { 1, -1 }) {
                    const int at = N.step(r, dir > 0 ? b.i0 : b.i1, -dir, k > 0.8f ? 110.0f : 45.0f);
                    if (at < 0) continue;
                    add(Kind::Rocks, r, at, dir, 4).plate = fmt_dist(N.s[size_t(r)][size_t(b.i1)] - N.s[size_t(r)][size_t(b.i0)]);
                }
        }
    }

    // ---- every candidate's place: clear, and not on top of another sign
    std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.pri < b.pri; });
    struct Placed { int r, dir, verge; float s; Kind kind; std::string what; };      // dir: the traffic it speaks to; verge: the traffic whose right-hand verge it stands on
    std::vector<Placed> placed;
    int moved = 0, dropped = 0, said = 0, again = 0;
    for (Cand& c : cands) {
        Sign& sg = c.sg;
        const int r = sg.road;
        // Where it may be tried, in order. A fingerpost belongs AT its turn: where it was put, then up to 18 m nearer
        // the turn, then back up the road - 60 m at most, and never through another junction (it would point into
        // that one; a bus bay or a model's way in it is moved back past) - and, for a LEFT turn, across the road at
        // the mouth's far corner. Any other sign: back up the road, toward who is coming, up to 170 m; a direction
        // board then nearer its turn too, as long as it is still a board in advance of it.
        const bool finger = sg.kind == Kind::Turn;
        const float gap = finger ? 20.0f : std::max(18.0f, R.spacing * std::min(roads[size_t(r)].k, 1.0f));
        const std::string what = sg.rows.empty() ? sg.plate + std::to_string(sg.value) : sg.rows[0].text;
        struct Try { int at, side; };
        std::vector<Try> tries{ { sg.at, 1 } };
        if (finger) for (float f : { 6.0f, 12.0f, 18.0f }) tries.push_back({ N.step(r, sg.at, sg.dir, f), 1 });
        if (!c.fixed_place) {
            for (int k = 1, at = sg.at; k <= (finger ? 6 : 17) && at >= 0; ++k) {
                at = N.step(r, at, -sg.dir, 10.0f);
                if (finger && at >= 0 && in_zone(r, at, true)) break;
                tries.push_back({ at, 1 });
            }
            for (int k = 1, at = sg.at; k <= c.toward && at >= 0; ++k) { at = N.step(r, at, sg.dir, 10.0f); tries.push_back({ at, 1 }); }
            if (finger && c.turn_i >= 0) for (float f : { 2.0f, 8.0f, 14.0f }) tries.push_back({ N.step(r, c.turn_i, sg.dir, c.turn_half + f), -1 });
        }
        int at = -1, side = 1; bool ok = false, dup = false;
        for (const Try& t : tries) {
            if (t.at < 0) continue;
            at = t.at; side = t.side;
            const float s = N.s[size_t(r)][size_t(at)];
            bool free_here = c.fixed_place || (!(in.on_span && in.on_span(r, at)) && !in_zone(r, at, false, (finger && c.turn_i >= 0 && side > 0) ? N.s[size_t(r)][size_t(c.turn_i)] : -1e9f));
            free_here = free_here && foot_clear(foot_of(sg.kind, r, at, sg.dir, side), r);
            for (const Placed& p : placed) {
                if (p.r != r) continue;
                float d = std::abs(p.s - s);
                if (N.ring[size_t(r)]) d = std::min(d, N.len(r) - d);
                if (p.dir == sg.dir && p.kind == sg.kind && p.what == what && d < (sg.kind == Kind::Speed ? 700.0f : 300.0f)) dup = true;       // (the same sign again so soon)
                if (p.verge != sg.dir * side) continue;                             // (across the road from it)
                // (the same traffic's: the spacing; back to back with the other traffic's: only room to stand)
                if (d < (p.dir != sg.dir ? 8.0f : p.kind == Kind::Turn ? 20.0f : gap)) free_here = false;
            }
            if (dup) break;
            if (free_here) { ok = true; break; }
        }
        if (!ok && !dup && sg.kind == Kind::Confirm) {
            // COMBINED: a board of distances with no place of its own is not missed where the next direction board
            // for the same traffic, within 450 m, gives the same places straight on.
            bool by_next = false;
            for (const Sign& o : out) {
                if (o.kind != Kind::Direction || o.road != r || o.dir != sg.dir || sg.rows.empty()) continue;
                const float ah = N.ahead(r, sg.at, o.at, sg.dir);
                if (ah < 0.0f || ah > 450.0f) continue;
                for (const Row& w : o.rows) by_next = by_next || (w.arrow == 1 && w.text == sg.rows[0].text);
            }
            if (by_next) { ++said; say(std::string("combined: confirm '") + what + "' on " + roads[size_t(r)].name + " at " + std::to_string(int(N.s[size_t(r)][size_t(sg.at)])) + " m is said by the direction board ahead"); continue; }
        }
        if (!ok && dup) { ++again; continue; }
        if (!ok) { ++dropped; say(std::string("left out: ") + kind_name(sg.kind) + " '" + what + "' on " + roads[size_t(r)].name + " at " + std::to_string(int(N.s[size_t(r)][size_t(sg.at)])) + " m"); continue; }
        if (at != sg.at) { ++moved; if (c.redo) c.redo(sg, at); }
        sg.at = at; sg.side = side;
        const glm::vec2 f = foot_of(sg.kind, r, at, sg.dir, side);
        sg.foot = glm::vec3(f.x, roads[size_t(r)].p[size_t(at)].y, f.y);
        sg.face = -N.tangent(r, at) * float(sg.dir);
        placed.push_back({ r, sg.dir, sg.dir * side, N.s[size_t(r)][size_t(at)], sg.kind, what });
        out.push_back(sg);
    }
    // ---- the fixed ones (beside a model's paving: no line to go by)
    for (const FixedRule& f : R.fixed) {
        Sign sg; sg.kind = f.kind; sg.road = -1; sg.k = 0.6f;
        const float h = glm::radians(f.heading);
        sg.face = -glm::vec2(std::sin(h), -std::cos(h));
        sg.foot = glm::vec3(f.at.x, in.land ? in.land(f.at.x, f.at.y) : 0.0f, f.at.y);
        if (is_board(f.kind)) lines(f.text, sg.rows); else sg.plate = f.text;
        out.push_back(std::move(sg));
    }
    say(std::to_string(out.size()) + " signs (" + std::to_string(moved) + " moved back to a clear place, " + std::to_string(dropped) + " left out for want of a legal place, " + std::to_string(said) + " said by the next board instead, " + std::to_string(again) + " not repeated so soon), " +
        std::to_string(N.joins.size()) + " joins, " + std::to_string(dests.size()) + " destinations");
    return out;
}

}  // namespace vibe::road_signs
