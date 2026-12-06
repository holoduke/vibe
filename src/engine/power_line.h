#pragma once
// POWER LINES AS DATA (2026-12-06; the owner: "make powerlines. make them high quality").
//
// A level's overhead lines are a file (assets/world/<level>.powerlines), not code: every line is a list of
// waypoints, and the towers between them are STOOD BY RULE - so a new line is a few numbers, and a thousand
// towers cost what ten do to describe. No engine types here: tests/test_power_line.cpp drives it bare.
//
//   THE FILE      substation <id> <x> <z> <quarter turns>     a yard at a line's end (its model: tools/power)
//                 line <id> <class>                           class: trunk (400 kV towers) | branch (the same towers at 0.62)
//                   gantry <x> <z> <yaw>                      it begins / ends on the station's line gantry there
//                   sub <id> <a|b>                            ... or on a substation's gantry (side a or b)
//                   p <x> <z>                                 a waypoint: a tension tower stands here
//                   cable                                     the leg to the next waypoint is a buried cable (a terminal
//                                                             tower at both ends, nothing between: under a runway's approach)
//                   balls                                     the legs from here on carry aerial marker balls ...
//                   plain                                     ... until here
//                 A line that is not understood refuses the file, with its number.
//   PLACING       place(): on every leg tower by tower - the next suspension tower stands as far on as the land
//                 lets it (the even share of what is left of the leg at most, so no span is longer than the
//                 class's; nearer where the wires would come too near the ground between: a ridge gets a tower),
//                 on the highest free spot of that reach's last third - not in water, on a road, in a place
//                 (Ground::blocked). Then every span's catenary is held
//                 against the ground: where the lowest conductor comes nearer than the class allows - over a road
//                 or over water it is asked for more (Ground::extra) -, the lower of the two towers is made a
//                 TALL one (suspension towers only), then the other; and where that is not enough one more
//                 tower is stood where the wires come nearest the ground.
//   SUPPORTS      whatever holds conductors is a Support: six points for the phases (two circuits of three),
//                 one for the earth wire, each twice - where the span that arrives is fixed and where the one
//                 that leaves is. A suspension tower's are the same point; a tension tower's lie its strings'
//                 length apart; a gantry has one side only.
//   THE CATENARY  a wire between two points is y = y0 + c (cosh((x - x0) / c) - 1), c = the horizontal pull
//                 over the wire's weight a metre (m). Catenary: its lowest point, its sag, a point along it.
//
// Coordinates: home (x east, y up, z south). yaw in radians: a tower's line runs along (sin yaw, -cos yaw).
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <istream>
#include <sstream>
#include <string>
#include <vector>

namespace vibe::power {

// ---------------------------------------------------------------- the catenary
struct Catenary {
    glm::vec3 a{0.0f}, b{0.0f};     // the two ends
    float c = 1500.0f;              // the catenary's parameter (m): bigger = tighter
    float L = 0.0f;                 // the horizontal distance between the ends
    float x0 = 0.0f, y0 = 0.0f;     // where its lowest point lies along the span (may be outside it), and how high

    Catenary() = default;
    Catenary(glm::vec3 a_, glm::vec3 b_, float c_) : a(a_), b(b_), c(std::max(c_, 1.0f)) {
        L = glm::length(glm::vec2(b.x - a.x, b.z - a.z));
        if (L < 1e-3f) { x0 = 0.0f; y0 = std::min(a.y, b.y); return; }
        // both ends on the curve: x0 = L/2 - c asinh((yb - ya) / (2 c sinh(L / 2c)))
        x0 = 0.5f * L - c * std::asinh((b.y - a.y) / (2.0f * c * std::sinh(L / (2.0f * c))));
        y0 = a.y - c * (std::cosh(x0 / c) - 1.0f);
    }
    // The wire's height `x` metres along the span (0 at a).
    float height(float x) const { return L < 1e-3f ? glm::mix(a.y, b.y, 0.5f) : y0 + c * (std::cosh((x - x0) / c) - 1.0f); }
    // A point of the wire, t = 0 at a .. 1 at b (even along the ground, not along the wire).
    glm::vec3 at(float t) const {
        if (L < 1e-3f) return glm::mix(a, b, t);
        return glm::vec3(glm::mix(a.x, b.x, t), height(t * L), glm::mix(a.z, b.z, t));
    }
    // How far the wire hangs under the straight line between its ends, at its deepest.
    float sag() const {
        if (L < 1e-3f) return 0.0f;
        // deepest under the chord where the wire's slope is the chord's: x = x0 + c asinh((yb - ya) / L)
        const float x = std::clamp(x0 + c * std::asinh((b.y - a.y) / L), 0.0f, L);
        return glm::mix(a.y, b.y, x / L) - height(x);
    }
    // The lowest height of the wire between its ends.
    float lowest() const { return (x0 > 0.0f && x0 < L) ? y0 : std::min(a.y, b.y); }
};

// ---------------------------------------------------------------- the file
enum class Class : uint8_t { Trunk = 0, Branch = 1 };
struct ClassRule { float scale, span, c, clearance; };
inline ClassRule rule_of(Class c) {
    return c == Class::Trunk ? ClassRule{ 1.0f, 340.0f, 1500.0f, 8.5f } : ClassRule{ 0.62f, 215.0f, 950.0f, 6.0f };
}

struct Node {
    enum Kind : uint8_t { Point = 0, Gantry = 1, Sub = 2 };
    Kind      kind = Point;
    glm::vec2 p{0.0f};
    float     yaw = 0.0f;           // a gantry's
    int       sub = -1; char side = 'a';
    bool      cable_after = false;  // the leg from this node to the next is a buried cable
    bool      balls_after = false;  // the leg from this node carries marker balls
};
struct LineDef { std::string id; Class cls = Class::Trunk; std::vector<Node> nodes; };
struct SubDef { std::string id; glm::vec2 p{0.0f}; int turns = 0; };
struct File { std::vector<LineDef> lines; std::vector<SubDef> subs; };

// Reads the file. False with `err` ("line 12: ...") when a statement is not understood.
inline bool parse(std::istream& in, File& out, std::string* err = nullptr) {
    out = File{};
    std::string line; int no = 0; bool balls = false;
    auto fail = [&](const std::string& what) { if (err) *err = "line " + std::to_string(no) + ": " + what; out = File{}; return false; };
    while (std::getline(in, line)) {
        ++no;
        const size_t h = line.find('#'); if (h != std::string::npos) line.resize(h);
        std::istringstream ls(line);
        std::string kw; if (!(ls >> kw)) continue;
        if (kw == "substation") {
            SubDef s; if (!(ls >> s.id >> s.p.x >> s.p.y >> s.turns)) return fail("substation <id> <x> <z> <quarter turns>");
            out.subs.push_back(s);
        } else if (kw == "line") {
            LineDef l; std::string c; if (!(ls >> l.id >> c)) return fail("line <id> <trunk|branch>");
            if (c == "trunk") l.cls = Class::Trunk; else if (c == "branch") l.cls = Class::Branch; else return fail("a line's class is trunk or branch");
            out.lines.push_back(l); balls = false;
        } else if (out.lines.empty()) return fail("'" + kw + "' before any line");
        else if (kw == "p" || kw == "gantry" || kw == "sub") {
            Node n; n.balls_after = balls;
            if (kw == "p") { if (!(ls >> n.p.x >> n.p.y)) return fail("p <x> <z>"); }
            else if (kw == "gantry") { n.kind = Node::Gantry; if (!(ls >> n.p.x >> n.p.y >> n.yaw)) return fail("gantry <x> <z> <yaw>"); }
            else {
                n.kind = Node::Sub; std::string id, side;
                if (!(ls >> id >> side) || (side != "a" && side != "b")) return fail("sub <id> <a|b>");
                for (size_t i = 0; i < out.subs.size(); ++i) if (out.subs[i].id == id) n.sub = int(i);
                if (n.sub < 0) return fail("no substation '" + id + "' above this line");
                n.side = side[0];
            }
            out.lines.back().nodes.push_back(n);
        } else if (kw == "cable") { if (out.lines.back().nodes.empty()) return fail("cable before the line's first point"); out.lines.back().nodes.back().cable_after = true; }
        else if (kw == "balls" || kw == "plain") { balls = kw == "balls"; if (!out.lines.back().nodes.empty()) out.lines.back().nodes.back().balls_after = balls; }
        else return fail("'" + kw + "' is not a statement");
    }
    for (const LineDef& l : out.lines) if (l.nodes.size() < 2) { no = 0; return fail("line '" + l.id + "' has fewer than two points"); }
    return true;
}

// ---------------------------------------------------------------- kinds and supports
// A kind of support as tools/power/make_pylons.py wrote it (assets/power/pylons.def), in its own frame:
// x across the line, y up, z along it.
struct KindDef {
    std::string name;
    float height = 0.0f, half = 0.0f;
    glm::vec3 att[6]{};             // (x, y, dz): the span that arrives is fixed at z = -dz, the one that leaves at +dz
    glm::vec3 earth{0.0f};
    int   n_att = 0;
    float at_z = 0.0f;              // a substation's gantry: where along the yard
    std::vector<glm::vec3> feet;    // (x, z, half size)
    std::vector<std::pair<glm::vec3, glm::vec3>> boxes;
    std::vector<glm::vec3> lights;
};
inline bool parse_kinds(std::istream& in, std::vector<KindDef>& out) {
    out.clear();
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string kw; if (!(ls >> kw) || kw[0] == '#') continue;
        if (kw == "kind") { KindDef k; ls >> k.name >> k.height >> k.half; out.push_back(k); continue; }
        if (out.empty()) return false;
        KindDef& k = out.back();
        glm::vec3 a, b;
        if (kw == "att") { if (k.n_att < 6 && (ls >> a.x >> a.y >> a.z)) k.att[k.n_att++] = a; }
        else if (kw == "earth") { ls >> k.earth.x >> k.earth.y >> k.earth.z; }
        else if (kw == "foot") { if (ls >> a.x >> a.y >> a.z) k.feet.push_back(a); }
        else if (kw == "box") { if (ls >> a.x >> a.y >> a.z >> b.x >> b.y >> b.z) k.boxes.push_back({ glm::min(a, b), glm::max(a, b) }); }
        else if (kw == "light") { if (ls >> a.x >> a.y >> a.z) k.lights.push_back(a); }
        else if (kw == "at") { ls >> k.at_z; }
    }
    return !out.empty();
}

enum class TowerKind : uint8_t { Sus = 0, Tall = 1, Ang = 2, Gantry = 3, SubGantry = 4 };

struct Support {
    glm::vec3 foot{0.0f};           // where it stands (a gantry: the middle under its beam)
    float     yaw = 0.0f;           // its line runs along (sin yaw, -cos yaw)
    float     scale = 1.0f;
    TowerKind kind = TowerKind::Sus;
    uint16_t  line = 0;
    glm::vec3 in[7]{}, out[7]{};    // 0..5 the phases, 6 the earth wire: where the arriving / the leaving span is fixed
};
struct Span {
    uint32_t a = 0, b = 0;          // supports
    uint16_t line = 0;
    bool     balls = false;
    float    c = 1500.0f, c_earth = 1900.0f;
};
struct Network {
    std::vector<Support> supports;
    std::vector<Span>    spans;
    int short_clearance = 0;        // spans that could not be given the class's clearance
};

inline glm::vec2 dir_of(float yaw) { return glm::vec2(std::sin(yaw), -std::cos(yaw)); }
inline float yaw_of(glm::vec2 d) { return std::atan2(d.x, -d.y); }

// A support's fixing points in the world from its kind's table.
inline void set_points(Support& s, const KindDef& k) {
    const glm::vec2 f = dir_of(s.yaw), r(-f.y, f.x);          // along the line, and to its right
    auto P = [&](glm::vec3 a, float sgn) {
        const glm::vec2 xz = glm::vec2(s.foot.x, s.foot.z) + (r * a.x + f * (a.z * sgn)) * s.scale;
        return glm::vec3(xz.x, s.foot.y + a.y * s.scale, xz.y);
    };
    for (int i = 0; i < 6; ++i) { s.in[i] = P(k.att[i], -1.0f); s.out[i] = P(k.att[i], 1.0f); }
    s.in[6] = P(k.earth, -1.0f); s.out[6] = P(k.earth, 1.0f);
}

// What the placing asks of the land.
struct Ground {
    std::function<float(float x, float z)> height;                 // the ground as it is drawn
    std::function<bool(float x, float z, float r)> blocked;        // water, a road, a place: no tower here
    std::function<float(float x, float z)> extra;                  // more clearance asked for here (m): over a road, over water
};

// The lowest clearance of a span's lowest conductors over the ground (sampled every ~6 m: a road is 11 m wide);
// `where`: how far along the span (0..1) that is.
inline float span_clearance(const Support& A, const Support& B, float c, const Ground& G, float* where = nullptr) {
    float worst = 1e9f;
    for (int ph : { 0, 3 }) {
        const Catenary w(A.out[ph], B.in[ph], c);
        const int n = std::max(4, int(w.L / 6.0f));
        for (int i = 1; i < n; ++i) {
            const glm::vec3 p = w.at(float(i) / float(n));
            const float cl = p.y - G.height(p.x, p.z) - (G.extra ? G.extra(p.x, p.z) : 0.0f);
            if (cl < worst) { worst = cl; if (where) *where = float(i) / float(n); }
        }
    }
    return worst;
}

// Stands a line's towers and strings its spans. `kinds`: by name sus, tall, ang, sub_a, sub_b; `gantry_pts`
// gives a Gantry node's seven points (the station's own: its model knows them).
inline void place(const File& F, size_t li, const std::vector<KindDef>& kinds, const Ground& G,
                  const std::function<bool(const Node&, Support&)>& gantry_pts, Network& N) {
    const LineDef& Ld = F.lines[li];
    const ClassRule R = rule_of(Ld.cls);
    auto kind = [&](const char* nm) -> const KindDef* { for (const KindDef& k : kinds) if (k.name == nm) return &k; return nullptr; };
    const KindDef *ksus = kind("sus"), *ktall = kind("tall"), *kang = kind("ang");
    if (!ksus || !ktall || !kang) return;
    auto node_xz = [&](const Node& n) { return n.kind == Node::Sub ? F.subs[size_t(n.sub)].p : n.p; };
    std::vector<int> node_support(Ld.nodes.size(), -1);
    struct Leg { int a, b; bool balls; };
    std::vector<Leg> legs;
    int prev = -1;
    for (size_t ni = 0; ni < Ld.nodes.size(); ++ni) {
        const Node& n = Ld.nodes[ni];
        Support s; s.line = uint16_t(li); s.scale = R.scale;
        const glm::vec2 p = node_xz(n);
        // the way the line runs here: the mean of the legs before and after
        glm::vec2 d(0.0f);
        if (ni > 0) d += glm::normalize(p - node_xz(Ld.nodes[ni - 1]));
        if (ni + 1 < Ld.nodes.size()) d += glm::normalize(node_xz(Ld.nodes[ni + 1]) - p);
        if (glm::dot(d, d) < 1e-6f) d = glm::vec2(0.0f, -1.0f);
        if (n.kind == Node::Gantry) {
            s.kind = TowerKind::Gantry; s.yaw = n.yaw; s.scale = 1.0f;
            s.foot = glm::vec3(p.x, G.height(p.x, p.y), p.y);
            if (!gantry_pts || !gantry_pts(n, s)) continue;
        } else if (n.kind == Node::Sub) {
            const SubDef& sd = F.subs[size_t(n.sub)];
            const KindDef* kg = kind(n.side == 'a' ? "sub_a" : "sub_b");
            if (!kg) continue;
            s.kind = TowerKind::SubGantry; s.scale = 1.0f;
            const float yaw = float(sd.turns) * 1.5707963f;
            const glm::vec2 f = dir_of(yaw);
            const glm::vec2 q = sd.p - f * kg->at_z;                  // (the model's +z is -f: a yard's side a looks along its yaw)
            s.foot = glm::vec3(q.x, G.height(sd.p.x, sd.p.y), q.y);
            // its points face the way the line runs through it: the phases' order turns with it
            s.yaw = glm::dot(dir_of(yaw), d) >= 0.0f ? yaw : yaw + 3.14159265f;
            KindDef flat = *kg; flat.at_z = 0.0f;
            set_points(s, flat);
        } else {
            s.kind = TowerKind::Ang; s.yaw = yaw_of(glm::normalize(d));
            s.foot = glm::vec3(p.x, G.height(p.x, p.y), p.y);
            set_points(s, *kang);
        }
        const int me = int(N.supports.size());
        N.supports.push_back(s);
        node_support[ni] = me;
        // the leg from the node before: suspension towers between, unless it is a cable
        if (ni > 0 && prev >= 0 && !Ld.nodes[ni - 1].cable_after) {
            const glm::vec2 a = node_xz(Ld.nodes[ni - 1]), b = p;
            const float len = glm::distance(a, b);
            const glm::vec2 u = (b - a) / std::max(len, 1e-3f);
            // TOWER BY TOWER along the leg. The next one stands as far on as the land lets it: the even share of what is
            // left of the leg at most (so level ground gets even spans, none longer than the class's), nearer where
            // the wires would come too near the ground between - a ridge gets a tower, a valley is spanned. Among the
            // free spots in the last third of that reach whose span clears the ground the highest stands.
            int last = prev; float s_at = 0.0f;
            auto tower_at = [&](float s) {
                const glm::vec2 q = a + u * s;
                Support t; t.line = uint16_t(li); t.scale = R.scale; t.kind = TowerKind::Sus; t.yaw = yaw_of(u);
                t.foot = glm::vec3(q.x, G.height(q.x, q.y), q.y);
                set_points(t, *ksus);
                return t;
            };
            for (int guard = 0; guard < 4096; ++guard) {
                const float left = len - s_at;
                if (left <= R.span * 1.02f && span_clearance(N.supports[size_t(last)], N.supports[size_t(me)], R.c, G) >= R.clearance) break;
                if (left < R.span * 0.5f) break;                      // (too near the leg's end for another tower: the tall ones see to it)
                const float each = left / float(std::max(2, int(std::ceil(left / R.span))));
                float best_s = -1.0f, best_score = -1e18f, fall_s = s_at + each, fall_c = -1e18f; bool any = false;
                for (int j = 16; j >= 5; --j) {
                    const float sj = s_at + each * float(j) / 16.0f;
                    if (len - sj < R.span * 0.3f) continue;
                    const glm::vec2 q = a + u * sj;
                    if (G.blocked && G.blocked(q.x, q.y, 9.0f * R.scale)) continue;
                    const Support t = tower_at(sj);
                    const float c = span_clearance(N.supports[size_t(last)], t, R.c, G);
                    if (c > fall_c) { fall_c = c; fall_s = sj; }
                    if (c < R.clearance) continue;
                    if (!any) { any = true; best_s = sj; best_score = t.foot.y; if (j < 11) break; continue; }      // (the farthest that clears)
                    if (j < 11) break;                                // (only the last third of the reach competes on height)
                    if (t.foot.y > best_score + 0.5f) { best_score = t.foot.y; best_s = sj; }
                }
                const Support t = tower_at(any ? best_s : fall_s);
                const int ti = int(N.supports.size()); N.supports.push_back(t);
                legs.push_back({ last, ti, Ld.nodes[ni - 1].balls_after });
                last = ti; s_at = any ? best_s : fall_s;
            }
            legs.push_back({ last, me, Ld.nodes[ni - 1].balls_after });
        }
        prev = me;
    }
    // clearance: make towers tall where a span hangs too near the ground
    auto raise = [&](int i) {
        Support& s = N.supports[size_t(i)];
        if (s.kind != TowerKind::Sus) return false;
        s.kind = TowerKind::Tall; set_points(s, *ktall); return true;
    };
    for (int pass = 0; pass < 2; ++pass)
        for (const Leg& lg : legs) {
            Support &A = N.supports[size_t(lg.a)], &B = N.supports[size_t(lg.b)];
            if (span_clearance(A, B, R.c, G) >= R.clearance) continue;
            const int lo = A.out[0].y < B.in[0].y ? lg.a : lg.b, hi = lo == lg.a ? lg.b : lg.a;
            if (!raise(lo)) raise(hi);
        }
    // ... and where that was not enough (the span into a way point's tower, which stands where the file says): one
    // more tower where the wires come nearest the ground, if a tower may stand there
    for (int pass = 0; pass < 3; ++pass) {
        const size_t n_legs = legs.size();
        for (size_t k = 0; k < n_legs; ++k) {
            const Leg lg = legs[k];
            const Support A = N.supports[size_t(lg.a)], B = N.supports[size_t(lg.b)];
            float t = 0.5f;
            if (span_clearance(A, B, R.c, G, &t) >= R.clearance) continue;
            const glm::vec2 a(A.foot.x, A.foot.z), b(B.foot.x, B.foot.z);
            const float len = glm::distance(a, b);
            if (len < 110.0f * R.scale) continue;                     // (two towers a stone's throw apart: no third between)
            t = std::clamp(t, 45.0f * R.scale / len, 1.0f - 45.0f * R.scale / len);
            const glm::vec2 q = glm::mix(a, b, t);
            if (G.blocked && G.blocked(q.x, q.y, 9.0f * R.scale)) continue;
            Support s; s.line = uint16_t(li); s.scale = R.scale; s.kind = TowerKind::Sus; s.yaw = yaw_of((b - a) / len);
            s.foot = glm::vec3(q.x, G.height(q.x, q.y), q.y);
            set_points(s, *ksus);
            const int ti = int(N.supports.size()); N.supports.push_back(s);
            legs[k].b = ti;
            legs.push_back({ ti, lg.b, lg.balls });
        }
    }
    for (const Leg& lg : legs) {
        Span sp; sp.a = uint32_t(lg.a); sp.b = uint32_t(lg.b); sp.line = uint16_t(li); sp.balls = lg.balls; sp.c = R.c; sp.c_earth = R.c * 1.25f;
        if (span_clearance(N.supports[sp.a], N.supports[sp.b], R.c, G) < R.clearance) ++N.short_clearance;
        N.spans.push_back(sp);
    }
}

// ---------------------------------------------------------------- streaming: what lies near
// Supports and spans by square cell, so "what is within r of the eye" looks at a few cells however long the lines are.
struct Index {
    float cell = 512.0f;
    struct Cell { std::vector<uint32_t> supports, spans; };
    std::vector<std::pair<uint64_t, Cell>> cells;      // sorted by key
    static uint64_t key(int cx, int cz) { return (uint64_t(uint32_t(cx)) << 32) | uint64_t(uint32_t(cz)); }
    const Cell* find(int cx, int cz) const {
        const uint64_t k = key(cx, cz);
        auto it = std::lower_bound(cells.begin(), cells.end(), k, [](const std::pair<uint64_t, Cell>& a, uint64_t b) { return a.first < b; });
        return (it != cells.end() && it->first == k) ? &it->second : nullptr;
    }
    void build(const Network& N, float cell_m) {
        cell = cell_m; cells.clear();
        auto at = [&](int cx, int cz) -> Cell& {
            const uint64_t k = key(cx, cz);
            auto it = std::lower_bound(cells.begin(), cells.end(), k, [](const std::pair<uint64_t, Cell>& a, uint64_t b) { return a.first < b; });
            if (it == cells.end() || it->first != k) it = cells.insert(it, { k, Cell{} });
            return it->second;
        };
        for (size_t i = 0; i < N.supports.size(); ++i)
            at(int(std::floor(N.supports[i].foot.x / cell)), int(std::floor(N.supports[i].foot.z / cell))).supports.push_back(uint32_t(i));
        for (size_t i = 0; i < N.spans.size(); ++i) {      // a span is in every cell its box touches
            const glm::vec3 a = N.supports[N.spans[i].a].foot, b = N.supports[N.spans[i].b].foot;
            for (int cz = int(std::floor(std::min(a.z, b.z) / cell)); cz <= int(std::floor(std::max(a.z, b.z) / cell)); ++cz)
                for (int cx = int(std::floor(std::min(a.x, b.x) / cell)); cx <= int(std::floor(std::max(a.x, b.x) / cell)); ++cx) at(cx, cz).spans.push_back(uint32_t(i));
        }
    }
    // The spans whose cells lie within r of (x, z), each once.
    void spans_near(float x, float z, float r, std::vector<uint32_t>& out) const {
        out.clear();
        for (int cz = int(std::floor((z - r) / cell)); cz <= int(std::floor((z + r) / cell)); ++cz)
            for (int cx = int(std::floor((x - r) / cell)); cx <= int(std::floor((x + r) / cell)); ++cx)
                if (const Cell* c = find(cx, cz)) out.insert(out.end(), c->spans.begin(), c->spans.end());
        std::sort(out.begin(), out.end()); out.erase(std::unique(out.begin(), out.end()), out.end());
    }
};

// The distance from p to the segment a-b.
inline float seg_dist(glm::vec3 p, glm::vec3 a, glm::vec3 b) {
    const glm::vec3 ab = b - a;
    const float t = std::clamp(glm::dot(p - a, ab) / std::max(glm::dot(ab, ab), 1e-9f), 0.0f, 1.0f);
    return glm::length(p - (a + ab * t));
}

// Does a ball of radius r at p touch one of the span's seven wires? (an aircraft against the conductors)
inline bool span_hit(const Network& N, const Span& s, glm::vec3 p, float r) {
    const Support &A = N.supports[s.a], &B = N.supports[s.b];
    const glm::vec3 lo = glm::min(glm::min(A.foot, B.foot), glm::min(A.out[0], B.in[0])) - glm::vec3(14.0f + r), hi = glm::max(glm::max(A.out[6], B.in[6]), glm::max(A.foot, B.foot)) + glm::vec3(14.0f + r);
    if (p.x < lo.x || p.z < lo.z || p.x > hi.x || p.z > hi.z || p.y > hi.y) return false;
    for (int w = 0; w < 7; ++w) {
        const Catenary c(A.out[w], B.in[w], w == 6 ? s.c_earth : s.c);
        const int n = std::max(4, int(c.L / 25.0f));
        glm::vec3 q0 = c.at(0.0f);
        for (int i = 1; i <= n; ++i) { const glm::vec3 q1 = c.at(float(i) / float(n)); if (seg_dist(p, q0, q1) < r) return true; q0 = q1; }
    }
    return false;
}

}  // namespace vibe::power
