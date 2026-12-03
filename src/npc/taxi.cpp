// Aircraft that live on the ground: the network, the ways, the steering, the reservations, the flights.
// The header says what each part is for.
#include "npc/taxi.h"

#include "npc/vehicle_space.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <queue>
#include <sstream>

namespace vibe::npc {

namespace {
constexpr float kPi = 3.14159265f;
float wrap(float a) { return std::remainder(a, 2.0f * kPi); }
glm::vec2 fwd2(float yaw) { return glm::vec2(std::sin(yaw), -std::cos(yaw)); }
glm::vec2 right2(float yaw) { return glm::vec2(std::cos(yaw), std::sin(yaw)); }
float yaw_of(glm::vec2 d) { return std::atan2(d.x, -d.y); }
float smooth01(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
uint32_t xs(uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
float frand(uint32_t& s, float a, float b) { return a + (b - a) * float(xs(s) & 0xFFFFFFu) / float(0x1000000u); }
}  // namespace

const char* taxi_kind_name(TaxiKind k) {
    static const char* n[] = { "way", "stand", "hangar", "fuel", "hold", "runway", "lineup" };
    return n[std::min<size_t>(size_t(k), 6)];
}

// ------------------------------------------------------------------------------------------- the network
bool TaxiNet::parse(const std::string& text, glm::vec2 origin) {
    nodes_.clear(); edges_.clear(); out_.clear(); has_runway = false;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        char a[64], b[64], k[32]; float x = 0.0f, z = 0.0f, r = 12.0f, v = 8.0f, x1 = 0.0f, hw = 22.5f;
        if (std::sscanf(line.c_str(), "node %63s %f %f %31s %f", a, &x, &z, k, &r) == 5) {
            TaxiNode n; n.name = a; n.p = glm::vec2(x, z) + origin; n.r = std::max(r, 1.0f);
            bool known = false;
            for (int i = 0; i < 7; ++i) if (std::strcmp(k, taxi_kind_name(TaxiKind(i))) == 0) { n.kind = TaxiKind(i); known = true; }
            if (!known || find(a) >= 0) return false;
            nodes_.push_back(n);
        } else if (std::sscanf(line.c_str(), "edge %63s %63s %f", a, b, &v) == 3) {
            TaxiEdge e; e.a = find(a); e.b = find(b); e.vmax = std::max(v, 1.0f);
            if (e.a < 0 || e.b < 0 || e.a == e.b) return false;
            e.len = glm::distance(nodes_[size_t(e.a)].p, nodes_[size_t(e.b)].p);
            edges_.push_back(e);
        } else if (std::sscanf(line.c_str(), "runway %f %f %f %f", &x, &x1, &z, &hw) == 4) {
            has_runway = true; rwy_x0 = std::min(x, x1) + origin.x; rwy_x1 = std::max(x, x1) + origin.x; rwy_z = z + origin.y; rwy_hw = hw;
        }
    }
    out_.assign(nodes_.size(), {});
    for (size_t e = 0; e < edges_.size(); ++e) out_[size_t(edges_[e].a)].push_back(int(e));
    return !nodes_.empty() && !edges_.empty();
}

bool TaxiNet::load(const std::string& path, glm::vec2 origin) {
    std::ifstream f(path);
    if (!f) return false;
    std::stringstream ss; ss << f.rdbuf();
    return parse(ss.str(), origin);
}

int TaxiNet::find(const std::string& name) const {
    for (size_t i = 0; i < nodes_.size(); ++i) if (nodes_[i].name == name) return int(i);
    return -1;
}
int TaxiNet::edge(int a, int b) const {
    if (a < 0 || size_t(a) >= out_.size()) return -1;
    for (int e : out_[size_t(a)]) if (edges_[size_t(e)].b == b) return e;
    return -1;
}
std::vector<int> TaxiNet::of_kind(TaxiKind k) const {
    std::vector<int> r;
    for (size_t i = 0; i < nodes_.size(); ++i) if (nodes_[i].kind == k) r.push_back(int(i));
    return r;
}

std::vector<int> TaxiNet::route(int from, int to) const {
    std::vector<int> r;
    if (from < 0 || to < 0 || size_t(from) >= nodes_.size() || size_t(to) >= nodes_.size()) return r;
    std::vector<float> dist(nodes_.size(), 1e30f);
    std::vector<int> prev(nodes_.size(), -1);
    typedef std::pair<float, int> QE;
    std::priority_queue<QE, std::vector<QE>, std::greater<QE>> q;
    // (from == to: the way round and back to it - the first step is taken before it may end)
    for (int e : out_[size_t(from)]) {
        const TaxiEdge& E = edges_[size_t(e)];
        if (E.len < dist[size_t(E.b)]) { dist[size_t(E.b)] = E.len; prev[size_t(E.b)] = from; q.push({ E.len, E.b }); }
    }
    while (!q.empty()) {
        const QE t = q.top(); q.pop();
        if (t.first > dist[size_t(t.second)]) continue;
        if (t.second == to) break;
        for (int e : out_[size_t(t.second)]) {
            const TaxiEdge& E = edges_[size_t(e)];
            const float nd = t.first + E.len;
            if (nd < dist[size_t(E.b)]) { dist[size_t(E.b)] = nd; prev[size_t(E.b)] = t.second; q.push({ nd, E.b }); }
        }
    }
    if (dist[size_t(to)] > 1e29f) return r;
    r.push_back(to);
    for (int n = prev[size_t(to)], guard = 0; n >= 0 && guard < 4096; ++guard) {
        r.push_back(n);
        if (n == from) break;
        n = prev[size_t(n)];
    }
    std::reverse(r.begin(), r.end());
    if (r.front() != from) r.clear();
    return r;
}

float TaxiNet::route_length(const std::vector<int>& nodes) const {
    float L = 0.0f;
    for (size_t i = 1; i < nodes.size(); ++i) { const int e = edge(nodes[i - 1], nodes[i]); if (e >= 0) L += edges_[size_t(e)].len; }
    return L;
}

std::string TaxiNet::check() const {
    std::string bad;
    auto say = [&](const std::string& s) { bad += s; bad += "\n"; };
    for (const TaxiEdge& e : edges_) if (e.len < 2.0f) say("edge " + nodes_[size_t(e.a)].name + "-" + nodes_[size_t(e.b)].name + " is shorter than 2 m");
    for (size_t n = 0; n < nodes_.size(); ++n) {
        if (!stop_kind(nodes_[n].kind)) continue;
        int ins = 0;
        for (const TaxiEdge& in : edges_) {
            if (in.b != int(n)) continue;
            ++ins;
            const glm::vec2 di = glm::normalize(nodes_[n].p - nodes_[size_t(in.a)].p);
            for (int oe : out_[n]) {
                const glm::vec2 dout = glm::normalize(nodes_[size_t(edges_[size_t(oe)].b)].p - nodes_[n].p);
                if (glm::dot(di, dout) < 0.999f) say(nodes_[n].name + ": an aircraft stops here, but its way in and its way out are not in one line");
            }
        }
        if (!ins) say(nodes_[n].name + ": no way in");
    }
    const std::vector<int> stands = of_kind(TaxiKind::Stand);
    if (stands.empty()) say("no stands");
    for (int a : stands) {
        for (size_t n = 0; n < nodes_.size(); ++n) {
            if (!stop_kind(nodes_[n].kind) || int(n) == a) continue;
            if (route(a, int(n)).empty()) say("no way from " + nodes_[size_t(a)].name + " to " + nodes_[n].name);
            if (nodes_[n].kind != TaxiKind::LineUp && route(int(n), a).empty()) say("no way from " + nodes_[n].name + " to " + nodes_[size_t(a)].name);
        }
        if (route(a, a).empty()) say("no way round from " + nodes_[size_t(a)].name + " back to it");
    }
    return bad;
}

// ------------------------------------------------------------------------------------------- a way
void TaxiPath::build(const std::vector<Pt>& pts) {
    segs_.clear(); corner_.assign(pts.size(), 0.0f); radius_.assign(pts.size(), 0.0f); len_ = 0.0f;
    const size_t n = pts.size();
    if (n < 2) { if (n == 1) segs_.push_back({ pts[0].p, 0.0f, 0.0f, 0.0f, 0.0f }); return; }
    std::vector<glm::vec2> d(n - 1);
    std::vector<float> L(n - 1), t(n, 0.0f), th(n, 0.0f);
    for (size_t i = 0; i + 1 < n; ++i) {
        const glm::vec2 v = pts[i + 1].p - pts[i].p;
        L[i] = glm::length(v);
        d[i] = L[i] > 1e-5f ? v / L[i] : (i ? d[i - 1] : glm::vec2(0.0f, -1.0f));
    }
    for (size_t i = 1; i + 1 < n; ++i) {
        th[i] = wrap(yaw_of(d[i]) - yaw_of(d[i - 1]));
        if (std::abs(th[i]) < 1e-3f) { th[i] = 0.0f; continue; }
        const float tn = std::tan(std::abs(th[i]) * 0.5f);
        t[i] = std::min({ pts[i].r * tn, 0.5f * L[i - 1], 0.5f * L[i] });
        radius_[i] = t[i] / tn;
        if (radius_[i] < 0.05f) { t[i] = 0.0f; radius_[i] = 0.0f; th[i] = 0.0f; }
    }
    float s = 0.0f;
    for (size_t i = 0; i + 1 < n; ++i) {
        const float yaw = yaw_of(d[i]);
        const float straight = std::max(L[i] - t[i] - t[i + 1], 0.0f);
        segs_.push_back({ pts[i].p + d[i] * t[i], yaw, straight, 0.0f, s });
        s += straight;
        if (i + 2 < n && t[i + 1] > 0.0f) {
            const float R = radius_[i + 1], al = std::abs(th[i + 1]) * R;
            segs_.push_back({ pts[i + 1].p - d[i] * t[i + 1], yaw, al, (th[i + 1] > 0.0f ? 1.0f : -1.0f) / R, s });
            corner_[i + 1] = s + 0.5f * al;
            s += al;
        } else {
            corner_[i + 1] = s;
        }
    }
    len_ = s;
}

void TaxiPath::at(float s, glm::vec2& p, float& yaw, float& curv) const {
    if (segs_.empty()) { p = glm::vec2(0.0f); yaw = 0.0f; curv = 0.0f; return; }
    if (s <= 0.0f) { const Seg& g = segs_.front(); p = g.a + fwd2(g.yaw) * s; yaw = g.yaw; curv = 0.0f; return; }
    size_t lo = 0, hi = segs_.size() - 1;
    while (lo < hi) { const size_t mid = (lo + hi + 1) / 2; if (segs_[mid].s0 <= s) lo = mid; else hi = mid - 1; }
    const Seg& g = segs_[lo];
    const float u = std::min(s - g.s0, g.len), over = (s - g.s0) - u;
    if (std::abs(g.k) < 1e-7f) { yaw = g.yaw; p = g.a + fwd2(g.yaw) * u; curv = 0.0f; }
    else {
        yaw = g.yaw + g.k * u;
        p = g.a + glm::vec2(std::cos(g.yaw) - std::cos(yaw), -(std::sin(yaw) - std::sin(g.yaw))) / g.k;
        curv = g.k;
    }
    if (over > 0.0f) { p += fwd2(yaw) * over; curv = 0.0f; }       // (beyond the end: straight on)
}

float TaxiPath::project(glm::vec2 p, float s0, float back, float ahead) const {
    const float a = std::max(s0 - back, 0.0f), b = std::min(s0 + ahead, len_);
    float best = std::clamp(s0, 0.0f, len_), bd = 1e30f;
    glm::vec2 q; float y, c;
    for (float s = a; s <= b + 1e-4f; s += 0.5f) { at(s, q, y, c); const float dd = glm::dot(q - p, q - p); if (dd < bd) { bd = dd; best = s; } }
    const float a2 = std::max(best - 0.5f, 0.0f), b2 = std::min(best + 0.5f, len_);
    for (float s = a2; s <= b2 + 1e-4f; s += 0.05f) { at(s, q, y, c); const float dd = glm::dot(q - p, q - p); if (dd < bd) { bd = dd; best = s; } }
    return best;
}

// ------------------------------------------------------------------------------------------- the aircraft
const char* TaxiSim::tour_name(uint8_t t) {
    static const char* n[] = { "none", "to another stand", "hangar and fuel", "to the runway and back", "hangar, fuel, the runway and back", "a circuit" };
    return n[t < kTours ? t : 0];
}

struct TaxiSim::Impl {
    struct Held { bool edge; int id; float s_rel; };
    struct Stop { int node; float dwell; };
    struct Flight {
        TaxiPath path;
        float s = 0.0f, s_lo = 0.0f, s_td = 0.0f, s_dec = 0.0f;
        bool  from_air = false, decided = false;
        glm::vec2 p3{0.0f}, p4{0.0f};          // the downwind's end and the turn onto final (a go-around flies them again)
        float sx = -1.0f;                       // the runway's direction in use (x)
        int   rounds = 0;
    };
    struct P {
        glm::vec2 r{0.0f};                      // the main wheels' middle
        float yaw = 0.0f, v = 0.0f;
        TaxiPath path;
        std::vector<int> rn;                    // this leg's nodes
        std::vector<float> sn;                  // ... where on the way each is passed
        std::vector<float> leg_v, leg_s;        // per leg of the way: its speed, where it begins
        float s = 0.0f;
        int   claimed = -1;
        std::vector<Held> held;
        std::deque<Stop> itin;
        float t = 0.0f, dwell = 0.0f, idle = 30.0f, wait_t = 0.0f, block_t = 0.0f, respawn = 0.0f, bank_v = 0.0f;
        int   wait_who = -9;
        Flight fl;
    };

    const TaxiNet& net;
    TaxiParams prm;
    VehicleSpace* space = nullptr;
    std::function<float(float, float)> ground;
    bool busy = false, night = false, fast = false, flights = true, is_replica = false;
    std::vector<TaxiPlane> view, target;
    std::vector<P> pl;
    std::vector<int> node_owner, edge_owner, book;
    int rwy_owner = -1;
    uint32_t rng = 0x7A5Fu;
    long done = 0;
    std::string log;

    explicit Impl(const TaxiNet& n, TaxiParams p) : net(n), prm(p) {
        node_owner.assign(net.nodes().size(), -1); edge_owner.assign(net.edges().size(), -1); book.assign(net.nodes().size(), -1);
    }

    void say(const char* fmt, ...) {
        char b[512];
        va_list ap; va_start(ap, fmt); std::vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
        log += b; log += "\n";
    }
    const char* nn(int n) const { return n >= 0 && size_t(n) < net.nodes().size() ? net.nodes()[size_t(n)].name.c_str() : "-"; }
    float gy(float x, float z) const { return ground ? ground(x, z) : 0.0f; }
    VBox box(int k, glm::vec2 r, float yaw, float v, bool parked) const {
        const glm::vec2 c = r + fwd2(yaw) * prm.rear;
        return vs_box(vs_key(VSys::Aircraft, uint32_t(k)), glm::vec3(c.x, gy(c.x, c.y), c.y), yaw, prm.half_len, prm.half_span, v, parked ? kVsParked : 0);
    }
    void sync(int k) {
        const P& a = pl[size_t(k)]; TaxiPlane& w = view[size_t(k)];
        const glm::vec2 c = a.r + fwd2(a.yaw) * prm.rear;
        w.pos = glm::vec3(c.x, gy(c.x, c.y) + w.agl, c.y); w.yaw = a.yaw; w.speed = a.v;
    }
    void put(int k) {
        if (!space) return;
        const P& a = pl[size_t(k)]; const TaxiPlane& w = view[size_t(k)];
        if (w.phase == TaxiPlane::Gone || w.agl > 1.0f) { space->drop(vs_key(VSys::Aircraft, uint32_t(k))); return; }
        space->put(box(k, a.r, a.yaw, a.v, w.phase == TaxiPlane::Parked));
    }
    void release_all(int k) {
        for (const Held& h : pl[size_t(k)].held) (h.edge ? edge_owner : node_owner)[size_t(h.id)] = -1;
        pl[size_t(k)].held.clear();
    }
    bool holds(const P& a, bool edge, int id) const { for (const Held& h : a.held) if (h.edge == edge && h.id == id) return true; return false; }
    void hold(int k, bool edge, int id, float s_rel) {
        P& a = pl[size_t(k)];
        (edge ? edge_owner : node_owner)[size_t(id)] = k;
        for (Held& h : a.held) if (h.edge == edge && h.id == id) { h.s_rel = s_rel; return; }
        a.held.push_back({ edge, id, s_rel });
    }
    int movers() const { int n = 0; for (const TaxiPlane& w : view) if (w.phase != TaxiPlane::Parked && w.phase != TaxiPlane::Gone) ++n; return n; }
    bool flying() const { for (const TaxiPlane& w : view) if (w.tour == Fly && w.phase != TaxiPlane::Parked && w.phase != TaxiPlane::Gone) return true; return false; }
    int first_free(TaxiKind kind, int k) const {
        for (int n : net.of_kind(kind)) if (book[size_t(n)] < 0 || book[size_t(n)] == k) return n;
        return -1;
    }

    // ---- a movement: where it goes, in order
    bool plan(int k, uint8_t tour) {
        P& a = pl[size_t(k)]; TaxiPlane& w = view[size_t(k)];
        if (w.phase != TaxiPlane::Parked || w.at < 0) return false;
        std::vector<Stop> stops;
        auto want = [&](TaxiKind kind, float d0, float d1) {
            const int n = first_free(kind, k);
            if (n < 0) return false;
            stops.push_back({ n, frand(rng, d0, d1) * (fast ? 0.4f : 1.0f) });
            return true;
        };
        if (tour == Service || tour == Full) { want(TaxiKind::Hangar, 25.0f, 40.0f); want(TaxiKind::Fuel, 40.0f, 60.0f); if (stops.empty()) return false; }
        if (tour == RunwayLoop || tour == Full || tour == Fly) { if (!want(TaxiKind::Hold, 8.0f, 12.0f)) return false; }
        if (tour == Fly) { if (!flights || flying() || !net.has_runway || !want(TaxiKind::LineUp, 5.0f, 6.0f)) return false; }
        // the stand it ends on: another one that is free; its own when there is none (and it goes somewhere first)
        std::vector<int> free_stands;
        for (int n : net.of_kind(TaxiKind::Stand)) if (book[size_t(n)] < 0 && node_owner[size_t(n)] < 0) free_stands.push_back(n);
        int dest = -1;
        if (!free_stands.empty()) dest = free_stands[xs(rng) % free_stands.size()];
        else if (!stops.empty()) dest = w.at;
        if (dest < 0) return false;
        a.itin.clear();
        for (const Stop& s : stops) { a.itin.push_back(s); book[size_t(s.node)] = k; }
        a.itin.push_back({ dest, 0.0f });
        book[size_t(dest)] = k;
        w.dest = dest; w.tour = tour; w.phase = TaxiPlane::Startup; a.t = 0.0f;
        std::string way;
        for (const Stop& s : a.itin) { way += way.empty() ? "" : ", "; way += nn(s.node); }
        say("aircraft %d on %s: start-up for %s (%s)", k, nn(w.at), tour_name(tour), way.c_str());
        return true;
    }

    // ---- a leg on the ground: the way, its nodes, its speeds
    void ground_way(int k, const std::vector<TaxiPath::Pt>& pts, const std::vector<int>& route, size_t i0) {
        P& a = pl[size_t(k)];
        a.path.build(pts);
        a.rn = route; a.sn.clear(); a.leg_v.clear(); a.leg_s.clear();
        for (size_t j = 0; j < route.size(); ++j) a.sn.push_back(a.path.corner_s(i0 + j));
        for (size_t i = 0; i + 1 < pts.size(); ++i) {
            float v = prm.rwy_speed;
            if (i >= i0) { const int e = net.edge(route[i - i0], route[i - i0 + 1]); if (e >= 0) v = net.edges()[size_t(e)].vmax; }
            a.leg_v.push_back(v); a.leg_s.push_back(a.path.corner_s(i));
        }
        a.s = 0.0f; a.claimed = -1; a.wait_who = -9;
    }
    bool begin_leg(int k) {
        P& a = pl[size_t(k)]; TaxiPlane& w = view[size_t(k)];
        if (a.itin.empty() || w.at < 0) return false;
        const int from = w.at, to = a.itin.front().node;
        const std::vector<int> route = net.route(from, to);
        if (route.size() < 2) { say("aircraft %d: no way from %s to %s", k, nn(from), nn(to)); a.itin.clear(); w.phase = TaxiPlane::Shutdown; a.t = 0.0f; return false; }
        std::vector<TaxiPath::Pt> pts;
        for (int n : route) pts.push_back({ net.nodes()[size_t(n)].p, net.nodes()[size_t(n)].r });
        ground_way(k, pts, route, 0);
        for (Held& h : a.held) h.s_rel = prm.clear;                 // (the node it stands on and the edge it came by: free once it is clear of them)
        bool again = false;
        for (const Stop& s : a.itin) if (s.node == from) again = true;
        if (!again && book[size_t(from)] == k) book[size_t(from)] = -1;
        w.phase = TaxiPlane::Taxi; w.goal = to; w.at = -1;
        std::string way;
        for (int n : route) { way += way.empty() ? "" : " "; way += nn(n); }
        say("aircraft %d leaves %s for %s: %s, %.0f m", k, nn(from), nn(to), way.c_str(), double(a.path.length()));
        return true;
    }

    // ---- reservations
    bool need_token(const std::vector<std::pair<bool, int>>& res) const {
        for (const auto& r : res) {
            if (!r.first) { if (TaxiNet::runway_kind(net.nodes()[size_t(r.second)].kind)) return true; }
            else if (TaxiNet::runway_kind(net.nodes()[size_t(net.edges()[size_t(r.second)].b)].kind)) return true;
        }
        return false;
    }
    float limit(const P& a) const {
        const int m = int(a.rn.size()) - 1;
        return a.claimed >= m ? a.path.length() : std::max(a.sn[size_t(a.claimed + 1)] - prm.hold, 0.0f);
    }
    void extend(int k) {
        P& a = pl[size_t(k)]; TaxiPlane& w = view[size_t(k)];
        const int m = int(a.rn.size()) - 1;
        for (int guard = 0; guard < 64 && a.claimed < m; ++guard) {
            if (limit(a) - a.s > a.v * a.v / (2.0f * prm.decel) + 25.0f) return;       // (not yet: it would only keep others out)
            std::vector<std::pair<bool, int>> res;
            std::vector<float> rel;
            int j = a.claimed + 1;
            for (;; ++j) {
                if (j > 0 || node_owner[size_t(a.rn[0])] != k) { res.push_back({ false, a.rn[size_t(j)] }); rel.push_back(a.sn[size_t(j)] + prm.clear); }
                if (j == m) break;
                const int e = net.edge(a.rn[size_t(j)], a.rn[size_t(j + 1)]);
                res.push_back({ true, e }); rel.push_back(a.sn[size_t(j + 1)] + prm.clear);
                const bool chain = TaxiNet::runway_kind(net.nodes()[size_t(a.rn[size_t(j + 1)])].kind) || net.edges()[size_t(e)].len < prm.hold + prm.clear;
                if (!chain) break;
            }
            int who = -1; bool ok = true;
            for (const auto& r : res) {
                const int o = (r.first ? edge_owner : node_owner)[size_t(r.second)];
                if (o >= 0 && o != k) { ok = false; who = o; break; }
            }
            bool rwy = false;
            if (ok && need_token(res) && rwy_owner != k) {
                if (rwy_owner >= 0) { ok = false; who = rwy_owner; rwy = true; }
                else if (busy) { ok = false; who = -1; rwy = true; }
            }
            if (!ok) {
                if (a.v < 0.05f && a.s >= limit(a) - 0.3f) {
                    w.wait = rwy ? TaxiPlane::Runway : TaxiPlane::Reserved;
                    if (a.wait_who != who + (rwy ? 100 : 0)) {
                        a.wait_who = who + (rwy ? 100 : 0);
                        if (rwy && who < 0) say("aircraft %d holds short of the runway at %s: the runway is not free", k, nn(a.rn[size_t(std::max(a.claimed, 0))]));
                        else if (rwy) say("aircraft %d holds short of the runway at %s: aircraft %d has it", k, nn(a.rn[size_t(std::max(a.claimed, 0))]), who);
                        else say("aircraft %d gives way to aircraft %d, %0.f m short of %s", k, who, double(prm.hold), nn(a.rn[size_t(a.claimed + 1)]));
                    }
                }
                return;
            }
            if (need_token(res) && rwy_owner != k) { rwy_owner = k; say("aircraft %d has the runway", k); }
            for (size_t i = 0; i < res.size(); ++i) hold(k, res[i].first, res[i].second, rel[i]);
            a.claimed = j; a.wait_who = -9;
        }
    }
    void release_passed(int k) {
        P& a = pl[size_t(k)];
        for (size_t i = 0; i < a.held.size();) {
            if (a.held[i].s_rel <= a.s) { (a.held[i].edge ? edge_owner : node_owner)[size_t(a.held[i].id)] = -1; a.held.erase(a.held.begin() + long(i)); }
            else ++i;
        }
    }
    void token_check(int k) {
        if (rwy_owner != k || !net.has_runway) return;
        const P& a = pl[size_t(k)];
        for (const Held& h : a.held) if (!h.edge && TaxiNet::runway_kind(net.nodes()[size_t(h.id)].kind)) return;
        if (std::abs(a.r.y - net.rwy_z) > net.rwy_hw + 50.0f) { rwy_owner = -1; say("aircraft %d has vacated the runway", k); }
    }

    // ---- the speed the way allows `s` along it: its leg's, the turns', braking in time for what is ahead and for `stop`
    float leg_speed(const P& a, float s) const {
        float v = a.leg_v.empty() ? 6.0f : a.leg_v.back();
        for (size_t i = 0; i < a.leg_s.size(); ++i) if (s >= a.leg_s[i]) v = a.leg_v[i];
        return v;
    }
    float way_speed(const P& a, float stop) const {
        float best = 1e9f;
        const float look = a.v * a.v / (2.0f * prm.decel) + 12.0f;
        glm::vec2 q; float y, c0, c1;
        for (float d = 0.0f; d <= look; d += 1.0f) {
            const float s = a.s + d;
            if (s > stop) break;
            a.path.at(s, q, y, c0); a.path.at(s + 2.5f, q, y, c1);
            const float kc = std::max(std::abs(c0), std::abs(c1));
            float vl = leg_speed(a, s);
            if (kc > 1e-4f) vl = std::min(vl, std::sqrt(prm.lat_acc / kc));
            best = std::min(best, std::sqrt(vl * vl + 2.0f * prm.decel * d));
        }
        const float left = stop - a.s;
        if (left <= 0.1f) return 0.0f;
        return std::min(best, std::max(std::sqrt(2.0f * prm.decel * std::max(left - 0.05f, 0.0f)), 0.3f));
    }

    void arrive(int k) {
        P& a = pl[size_t(k)]; TaxiPlane& w = view[size_t(k)];
        const Stop st = a.itin.front(); a.itin.pop_front();
        glm::vec2 q; float y, c; a.path.at(a.path.length(), q, y, c);
        a.r = q; a.yaw = y; a.v = 0.0f; a.s = a.path.length();
        w.at = st.node; w.goal = -1; w.steer = 0.0f; w.wait = TaxiPlane::Go; a.t = 0.0f; a.dwell = st.dwell;
        if (a.itin.empty()) { w.phase = TaxiPlane::Shutdown; say("aircraft %d on stand %s: shutting down", k, nn(st.node)); }
        else { w.phase = TaxiPlane::Dwell; say("aircraft %d at %s (%s), %.0f s", k, nn(st.node), taxi_kind_name(net.nodes()[size_t(st.node)].kind), double(st.dwell)); }
    }

    // ---- one step of an aircraft under way on the ground
    void drive(int k, float dt) {
        P& a = pl[size_t(k)]; TaxiPlane& w = view[size_t(k)];
        extend(k);
        const float stop = limit(a);
        float v_allow = way_speed(a, stop);
        bool traffic = false;
        if (space) {
            const VBox me = box(k, a.r, a.yaw, a.v, false);
            const float range = std::min(a.v * a.v / (2.0f * prm.brake * 0.8f) + 18.0f, stop - a.s + 1.0f);
            if (range > 0.8f) {
                const VehicleSpace::Hit h = space->sweep(me, [&](float d, glm::vec2& c, float& yw) {
                    float cv; a.path.at(a.s + d, c, yw, cv); c += fwd2(yw) * prm.rear; return true; }, range, 1.0f, 0.5f, nullptr, 0.6f);
                if (h.hit) {
                    const bool person = (h.flags & kVsPerson) != 0;
                    // (somebody who stands in the way is not asked aside while it keeps its distance: after a while it rolls up to him)
                    const float off = person ? (a.block_t > 6.0f ? 0.3f : 3.0f) : 5.0f;
                    float vt = follow_speed(h.d, std::max(h.v_along, 0.0f), 1.5f, prm.brake * 0.8f, off);
                    if (person && a.block_t > 6.0f) vt = std::min(vt, 0.6f);
                    if (vt < v_allow) { v_allow = vt; traffic = true; }
                }
            }
        }
        if (a.v < v_allow) a.v = std::min(a.v + prm.accel * dt, v_allow);
        else a.v = std::max(a.v - (traffic ? prm.brake : prm.decel * 1.5f) * dt, v_allow);
        // the nose wheel: steered at a point ahead on the way
        {
            const float ld = std::clamp(3.0f + 0.6f * a.v, 3.0f, 8.0f);
            glm::vec2 tgt; float ty, tc; a.path.at(a.s + ld, tgt, ty, tc);
            const glm::vec2 to = tgt - a.r;
            const float dx = glm::dot(to, fwd2(a.yaw)), dy = glm::dot(to, right2(a.yaw));
            const float kap = 2.0f * dy / std::max(dx * dx + dy * dy, 1e-3f);
            const float want = std::clamp(std::atan(prm.wheelbase * kap), -prm.max_steer, prm.max_steer);
            w.steer += std::clamp(want - w.steer, -prm.steer_rate * dt, prm.steer_rate * dt);
        }
        if (a.v > 0.0f) {
            const float dyaw = a.v * std::tan(w.steer) / prm.wheelbase * dt;
            const float ny = wrap(a.yaw + dyaw);
            const glm::vec2 nr = a.r + fwd2(a.yaw + 0.5f * dyaw) * a.v * dt;
            bool ok = true;
            if (space) {
                uint32_t blocker = 0;
                ok = space->may_move(box(k, nr, ny, a.v, false), &blocker);
                space->note_blocked(vs_key(VSys::Aircraft, uint32_t(k)), !ok, dt);
            }
            if (ok) { a.r = nr; a.yaw = ny; }
            else { a.v = 0.0f; traffic = true; }
        }
        a.s = a.path.project(a.r, a.s);
        release_passed(k);
        token_check(k);
        if (a.v < 0.05f) {
            a.wait_t += dt;
            if (traffic) { w.wait = TaxiPlane::Traffic; a.block_t += dt; if (a.wait_who != -5) { a.wait_who = -5; say("aircraft %d stops: something is in its way", k); } }
        } else { a.wait_t = 0.0f; w.wait = TaxiPlane::Go; if (!traffic) a.block_t = 0.0f; }
        if (!traffic && a.v >= 0.05f) a.wait_who = -9;
        w.engine = 0.14f + (a.v < v_allow - 0.2f ? 0.16f : 0.04f);
        w.lights = TaxiPlane::Beacon | TaxiPlane::Nav | TaxiPlane::TaxiLight;
        const int m = int(a.rn.size()) - 1;
        if (a.claimed >= m && a.s >= a.path.length() - 0.15f) arrive(k);
    }

    // ---- a flight
    float fl_speed(const Flight& f, float s) const {
        if (s > f.s_td) return std::sqrt(std::max(prm.v_touch * prm.v_touch - 2.0f * prm.roll_decel * (s - f.s_td), prm.v_vacate * prm.v_vacate));
        const float v_to = f.from_air ? prm.v_circuit : std::sqrt(2.0f * prm.to_accel * std::max(s, 0.25f));
        return std::min({ v_to, prm.v_circuit, prm.v_touch + 0.008f * (f.s_td - s) });
    }
    float fl_height(const Flight& f, float s) const {
        float up = prm.circuit_h;
        if (!f.from_air) { const float d = s - f.s_lo; up = d <= 0.0f ? 0.0f : d < 150.0f ? prm.climb * d * d / 300.0f : prm.climb * (d - 75.0f); }
        const float d = f.s_td - s;
        const float down = d <= 0.0f ? 0.0f : d < 60.0f ? prm.glide * d * d / 120.0f : prm.glide * (d - 30.0f);
        return std::min({ up, prm.circuit_h, down });
    }
    void circuit(int k, bool go_round) {
        P& a = pl[size_t(k)]; Flight& f = a.fl;
        const float R = prm.circuit_r, rz = net.rwy_z;
        std::vector<TaxiPath::Pt> pts;
        if (!go_round) {
            f = Flight();
            f.sx = fwd2(a.yaw).x < 0.0f ? -1.0f : 1.0f;
        }
        const float sx = f.sx;
        const float side = -sx;                                     // (a left-hand circuit: heading west the turns go south, + z)
        const float dep = sx < 0.0f ? net.rwy_x0 : net.rwy_x1, aim = sx < 0.0f ? net.rwy_x1 - prm.aim_in : net.rwy_x0 + prm.aim_in;
        const float roll = (prm.v_touch * prm.v_touch - prm.v_vacate * prm.v_vacate) / (2.0f * prm.roll_decel) + 4.0f;
        const glm::vec2 p1(dep + sx * 2.0f * R, rz), p2(p1.x, rz + side * 2.0f * R);
        const float xe = aim - sx * (prm.final_m + R);
        f.p3 = glm::vec2(xe, rz + side * 2.0f * R); f.p4 = glm::vec2(xe, rz);
        pts.push_back({ a.r, R });
        if (go_round) { pts.push_back({ f.p3, R }); pts.push_back({ f.p4, R }); }
        pts.push_back({ p1, R }); pts.push_back({ p2, R }); pts.push_back({ f.p3, R }); pts.push_back({ f.p4, R });
        pts.push_back({ glm::vec2(aim + sx * roll, rz), R });
        f.path.build(pts);
        f.s = 0.0f; f.from_air = go_round; f.decided = false;
        f.s_td = f.path.length() - roll;
        f.s_lo = prm.v_lift * prm.v_lift / (2.0f * prm.to_accel);
        f.s_dec = f.path.corner_s(pts.size() - 3) - 0.25f * kPi * R - 60.0f;
    }
    void fly(int k, float dt) {
        P& a = pl[size_t(k)]; TaxiPlane& w = view[size_t(k)]; Flight& f = a.fl;
        a.v = fl_speed(f, f.s);
        f.s = std::min(f.s + a.v * dt, f.path.length());
        float curv; glm::vec2 q; float yaw;
        f.path.at(f.s, q, yaw, curv);
        a.r = q; a.yaw = wrap(yaw);
        const float h = fl_height(f, f.s);
        w.agl = h;
        const float slope = (fl_height(f, f.s + 2.0f) - fl_height(f, f.s - 2.0f)) / 4.0f;
        float extra = 0.0f;
        if (!f.from_air && f.s < f.s_lo + 400.0f) extra = 0.15f * smooth01(prm.v_rotate, prm.v_lift, a.v) * (1.0f - smooth01(f.s_lo + 150.0f, f.s_lo + 400.0f, f.s));
        const float d_td = f.s_td - f.s;
        if (d_td > 0.0f && d_td < 400.0f) extra = std::max(extra, 0.03f + 0.07f * (1.0f - smooth01(0.0f, 120.0f, d_td)));
        if (d_td <= 0.0f) extra = 0.10f * (1.0f - smooth01(0.0f, 60.0f, -d_td));      // (the nose comes down on the roll-out)
        const float pitch_t = std::atan(slope) + extra;
        w.pitch += std::clamp(pitch_t - w.pitch, -0.35f * dt, 0.35f * dt);
        const float bank_t = h > 3.0f ? std::clamp(std::atan(a.v * a.v * curv / 9.81f), -1.05f, 1.05f) : 0.0f;
        w.bank += std::clamp(bank_t - w.bank, -0.45f * dt, 0.45f * dt);
        const bool approach = f.s > f.s_dec;
        const float gear_t = (h > 15.0f && f.s < f.s_td - 3200.0f) ? 1.0f : 0.0f;
        w.gear += std::clamp(gear_t - w.gear, -dt / 4.0f, dt / 4.0f);
        w.steer = 0.0f;
        w.lights = TaxiPlane::Beacon | TaxiPlane::Nav | TaxiPlane::Strobe | ((f.s < f.s_lo + 1500.0f && !f.from_air) || approach ? TaxiPlane::Landing : 0);
        if (f.s >= f.s_td) { w.engine = 0.05f; w.burner = 0.0f; }
        else if (!f.from_air && h < 150.0f && f.s < f.s_lo + 2500.0f) { w.engine = 1.0f; w.burner = 1.0f; }
        else if (approach) { w.engine = 0.32f; w.burner = 0.0f; }
        else { w.engine = h < prm.circuit_h - 5.0f && f.s < f.s_dec ? 0.85f : 0.55f; w.burner = 0.0f; }
        // phases
        if (w.phase == TaxiPlane::Takeoff && h > 1.0f) {
            w.phase = TaxiPlane::Flight; release_all(k);
            say("aircraft %d airborne at x %.0f, %.0f m/s", k, double(a.r.x), double(a.v));
        }
        if (w.phase == TaxiPlane::Flight && rwy_owner == k && !f.decided && h > 60.0f) { rwy_owner = -1; say("aircraft %d climbs out: the runway is free", k); }
        if (w.phase == TaxiPlane::Flight && !f.decided && f.s >= f.s_dec) {
            if (rwy_owner < 0 && !busy) { rwy_owner = k; f.decided = true; say("aircraft %d turns to final: it has the runway", k); }
            else {
                ++f.rounds;
                say("aircraft %d: the runway is not free - it goes round (%d)", k, f.rounds);
                circuit(k, true);
                return;
            }
        }
        if (w.phase == TaxiPlane::Flight && f.s >= f.s_td) {
            w.phase = TaxiPlane::Rollout; w.agl = 0.0f;
            say("aircraft %d touched down at x %.0f, %.0f m/s", k, double(a.r.x), double(a.v));
        }
        if (w.phase == TaxiPlane::Rollout && f.s >= f.path.length() - 0.5f) landed(k);
    }
    // The roll-out is over: round on the runway if the way off it lies behind, to that node, and on to the stand.
    void landed(int k) {
        P& a = pl[size_t(k)]; TaxiPlane& w = view[size_t(k)];
        w.agl = 0.0f; w.pitch = 0.0f; w.bank = 0.0f; w.gear = 0.0f; w.burner = 0.0f;
        int exit = -1; float best = 1e30f;
        for (int n : net.of_kind(TaxiKind::Runway)) {
            bool off = false;
            for (int e : net.out(n)) if (!TaxiNet::runway_kind(net.nodes()[size_t(net.edges()[size_t(e)].b)].kind)) off = true;
            const float d = glm::distance(net.nodes()[size_t(n)].p, a.r);
            if (off && d < best) { best = d; exit = n; }
        }
        const int dest = a.itin.empty() ? -1 : a.itin.back().node;
        std::vector<int> route = exit >= 0 && dest >= 0 ? net.route(exit, dest) : std::vector<int>();
        if (route.size() < 2) { say("aircraft %d: no way off the runway", k); lose_it(k); return; }
        const glm::vec2 f = fwd2(a.yaw), rg = right2(a.yaw);
        std::vector<TaxiPath::Pt> pts;
        pts.push_back({ a.r, 60.0f });
        if (glm::dot(net.nodes()[size_t(exit)].p - a.r, f) < 40.0f) {
            // (behind it: off to the right of the centre line, round to the left on the runway's width, back onto the line)
            pts.push_back({ a.r + f * 15.0f, 60.0f }); pts.push_back({ a.r + f * 45.0f + rg * 8.0f, 60.0f });
            pts.push_back({ a.r + f * 70.0f + rg * 8.0f, 8.0f }); pts.push_back({ a.r + f * 70.0f - rg * 8.0f, 8.0f });
            pts.push_back({ a.r + f * 45.0f - rg * 8.0f, 60.0f }); pts.push_back({ a.r + f * 10.0f, 60.0f });
        }
        const size_t i0 = pts.size();
        for (int n : route) pts.push_back({ net.nodes()[size_t(n)].p, net.nodes()[size_t(n)].r });
        ground_way(k, pts, route, i0);
        hold(k, false, exit, a.sn[0] + prm.clear);
        while (a.itin.size() > 1) a.itin.pop_front();
        w.phase = TaxiPlane::Taxi; w.goal = dest; w.at = -1;
        say("aircraft %d rolled out at x %.0f: back along the runway to %s and on to %s, %.0f m", k, double(a.r.x), nn(exit), nn(dest), double(a.path.length()));
    }

    void lose_it(int k) {
        P& a = pl[size_t(k)]; TaxiPlane& w = view[size_t(k)];
        release_all(k);
        for (int& b : book) if (b == k) b = -1;
        if (rwy_owner == k) rwy_owner = -1;
        a.itin.clear(); a.v = 0.0f;
        w = TaxiPlane(); w.phase = TaxiPlane::Gone;
        a.respawn = fast ? 20.0f : 120.0f;
        if (space) space->drop(vs_key(VSys::Aircraft, uint32_t(k)));
    }
    bool stand_on(int k, int n) {
        P& a = pl[size_t(k)]; TaxiPlane& w = view[size_t(k)];
        // (it faces the way out of the stand)
        float yaw = 0.0f;
        if (!net.out(n).empty()) yaw = yaw_of(net.nodes()[size_t(net.edges()[size_t(net.out(n)[0])].b)].p - net.nodes()[size_t(n)].p);
        const glm::vec2 r = net.nodes()[size_t(n)].p;
        if (space && !space->free(box(k, r, yaw, 0.0f, true), 0.3f)) return false;
        a = P(); a.r = r; a.yaw = yaw;
        w = TaxiPlane(); w.phase = TaxiPlane::Parked; w.at = n;
        hold(k, false, n, 1e9f);
        book[size_t(n)] = k;
        sync(k); put(k);
        return true;
    }
    float idle_time() { return fast ? frand(rng, 6.0f, 14.0f) : frand(rng, 70.0f, 170.0f); }

    void step_one(int k, float dt) {
        P& a = pl[size_t(k)]; TaxiPlane& w = view[size_t(k)];
        switch (w.phase) {
        case TaxiPlane::Parked: {
            w.engine = 0.0f; w.burner = 0.0f; w.lights = 0; w.steer = 0.0f; w.wait = TaxiPlane::Go;
            a.idle -= dt;
            if (a.idle > 0.0f) break;
            if (movers() >= (fast ? 3 : 2)) { a.idle = 5.0f; break; }
            // what it does: by chance, whatever is possible now
            static const uint8_t kPick[] = { Service, Service, RunwayLoop, RunwayLoop, Full, Full, Fly, Fly, Fly, Move };
            bool ok = false;
            for (int tries = 0; tries < 6 && !ok; ++tries) ok = plan(k, kPick[xs(rng) % (sizeof(kPick))]);
            if (!ok) a.idle = 10.0f;
            break; }
        case TaxiPlane::Startup: {
            // the beacon; the crew clear (chocks, a walk round); the engines; brakes off
            a.t += dt;
            const float t_eng = fast ? 1.5f : 5.0f, t_go = fast ? 6.0f : 16.0f;
            w.lights = TaxiPlane::Beacon | (a.t > t_eng ? TaxiPlane::Nav : 0);
            w.engine = a.t > t_eng ? 0.12f : 0.0f;
            if (a.t > t_go) begin_leg(k);
            break; }
        case TaxiPlane::Taxi:
            drive(k, dt);
            break;
        case TaxiPlane::Dwell: {
            a.t += dt;
            const TaxiKind kind = net.nodes()[size_t(w.at)].kind;
            w.lights = TaxiPlane::Beacon | TaxiPlane::Nav;
            w.engine = 0.12f; w.steer *= std::exp(-dt * 2.0f);
            if (kind == TaxiKind::Fuel && a.t > 2.0f && a.t < a.dwell - (fast ? 4.0f : 8.0f)) { w.engine = 0.0f; w.lights = TaxiPlane::Beacon; }   // (engines off while it is fuelled)
            if (kind == TaxiKind::LineUp) w.lights |= TaxiPlane::Landing | TaxiPlane::Strobe;
            if (a.t < a.dwell) break;
            if (kind == TaxiKind::LineUp) {
                circuit(k, false);
                if (book[size_t(w.at)] == k) book[size_t(w.at)] = -1;
                w.phase = TaxiPlane::Takeoff; w.at = -1; w.goal = w.dest;
                say("aircraft %d lined up at x %.0f: take-off", k, double(a.r.x));
            } else begin_leg(k);
            break; }
        case TaxiPlane::Shutdown:
            a.t += dt;
            w.engine = a.t < 1.5f ? 0.12f : 0.0f;
            w.lights = a.t < 6.0f ? uint8_t(TaxiPlane::Beacon) : uint8_t(0);
            if (a.t > (fast ? 4.0f : 9.0f)) {
                w.phase = TaxiPlane::Parked; w.tour = None; a.idle = idle_time(); ++done;
                say("aircraft %d parked on %s", k, nn(w.at));
            }
            break;
        case TaxiPlane::Takeoff: case TaxiPlane::Flight: case TaxiPlane::Rollout:
            fly(k, dt);
            break;
        case TaxiPlane::Gone:
            a.respawn -= dt;
            if (a.respawn <= 0.0f) {
                a.respawn = 10.0f;
                for (int n : net.of_kind(TaxiKind::Stand))
                    if (book[size_t(n)] < 0 && node_owner[size_t(n)] < 0 && stand_on(k, n)) { pl[size_t(k)].idle = idle_time(); say("aircraft %d: a new one on stand %s", k, nn(n)); break; }
            }
            return;
        }
        sync(k); put(k);
    }
};

TaxiSim::TaxiSim(const TaxiNet& net, TaxiParams p) : d_(new Impl(net, p)) {}
TaxiSim::~TaxiSim() { delete d_; }
void TaxiSim::set_space(VehicleSpace* space) { d_->space = space; }
void TaxiSim::set_ground(std::function<float(float, float)> height) { d_->ground = std::move(height); }
void TaxiSim::set_runway_busy(bool busy) { d_->busy = busy; }
void TaxiSim::set_night(bool night) { d_->night = night; }
void TaxiSim::set_fast(bool fast) { d_->fast = fast; }
void TaxiSim::set_flights(bool on) { d_->flights = on; }
const std::vector<TaxiPlane>& TaxiSim::planes() const { return d_->view; }
const TaxiNet& TaxiSim::net() const { return d_->net; }
const TaxiParams& TaxiSim::params() const { return d_->prm; }
bool TaxiSim::runway_held() const { return d_->rwy_owner >= 0; }
int  TaxiSim::runway_owner() const { return d_->rwy_owner; }
int  TaxiSim::node_owner(int n) const { return n >= 0 && size_t(n) < d_->node_owner.size() ? d_->node_owner[size_t(n)] : -1; }
int  TaxiSim::edge_owner(int e) const { return e >= 0 && size_t(e) < d_->edge_owner.size() ? d_->edge_owner[size_t(e)] : -1; }
long TaxiSim::movements() const { return d_->done; }
bool TaxiSim::replica() const { return d_->is_replica; }
std::string TaxiSim::take_log() { std::string s; s.swap(d_->log); return s; }

void TaxiSim::populate(uint32_t seed, int n) {
    Impl& D = *d_;
    D.rng = seed ? seed : 1u;
    D.is_replica = false;
    const std::vector<int> stands = D.net.of_kind(TaxiKind::Stand);
    n = std::clamp(n, 0, std::min(int(stands.size()), kMax));
    D.view.assign(size_t(n), TaxiPlane()); D.pl.assign(size_t(n), Impl::P());
    std::fill(D.node_owner.begin(), D.node_owner.end(), -1); std::fill(D.edge_owner.begin(), D.edge_owner.end(), -1); std::fill(D.book.begin(), D.book.end(), -1);
    D.rwy_owner = -1;
    for (int k = 0; k < n; ++k) {
        if (!D.stand_on(k, stands[size_t(k)])) { D.view[size_t(k)].phase = TaxiPlane::Gone; D.pl[size_t(k)].respawn = 5.0f; continue; }
        D.pl[size_t(k)].idle = D.fast ? 2.0f + 7.0f * float(k) : 20.0f + 55.0f * float(k) + frand(D.rng, 0.0f, 25.0f);
    }
}

void TaxiSim::step(float dt) {
    Impl& D = *d_;
    if (dt <= 0.0f) return;
    if (D.is_replica) {
        // (another machine's: toward its last state, carried on along its heading)
        const float k = 1.0f - std::exp(-dt * 10.0f);
        if (D.view.size() != D.target.size()) D.view = D.target;
        for (size_t i = 0; i < D.view.size(); ++i) {
            TaxiPlane& t = D.target[i]; TaxiPlane& w = D.view[i];
            const float cp = std::cos(t.pitch);
            t.pos += glm::vec3(std::sin(t.yaw) * cp, std::sin(t.pitch), -std::cos(t.yaw) * cp) * (t.speed * dt);
            const glm::vec3 vel = glm::vec3(std::sin(t.yaw) * cp, std::sin(t.pitch), -std::cos(t.yaw) * cp) * t.speed;
            const glm::vec3 on = w.pos + vel * dt;                       // (it rolls on as the authority's does, and closes what is left)
            const glm::vec3 p = glm::distance(on, t.pos) > 60.0f ? t.pos : on + (t.pos - on) * k;
            const float yaw = wrap(w.yaw + wrap(t.yaw - w.yaw) * k), pitch = w.pitch + (t.pitch - w.pitch) * k, bank = w.bank + (t.bank - w.bank) * k;
            const float steer = w.steer + (t.steer - w.steer) * k, gear = w.gear + (t.gear - w.gear) * k;
            w = t; w.pos = p; w.yaw = yaw; w.pitch = pitch; w.bank = bank; w.steer = steer; w.gear = gear;
        }
        return;
    }
    const int n = std::max(1, int(std::ceil(dt / 0.05f)));
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < int(D.pl.size()); ++k) D.step_one(k, dt / float(n));
}

bool TaxiSim::send(int k, Tour tour) {
    if (k < 0 || size_t(k) >= d_->pl.size() || d_->is_replica) return false;
    return d_->plan(k, uint8_t(tour));
}
void TaxiSim::set_idle(int k, float seconds) { if (k >= 0 && size_t(k) < d_->pl.size()) d_->pl[size_t(k)].idle = seconds; }
void TaxiSim::lose(int k) {
    if (k < 0 || size_t(k) >= d_->pl.size() || d_->is_replica || d_->view[size_t(k)].phase == TaxiPlane::Gone) return;
    d_->say("aircraft %d is lost", k);
    d_->lose_it(k);
}
float TaxiSim::off_track(int k) const {
    if (k < 0 || size_t(k) >= d_->pl.size() || d_->view[size_t(k)].phase != TaxiPlane::Taxi) return 0.0f;
    const Impl::P& a = d_->pl[size_t(k)];
    glm::vec2 q; float y, c; a.path.at(a.s, q, y, c);
    return glm::distance(q, a.r);
}
float TaxiSim::waited(int k) const { return k >= 0 && size_t(k) < d_->pl.size() && d_->view[size_t(k)].phase == TaxiPlane::Taxi ? d_->pl[size_t(k)].wait_t : 0.0f; }

std::string TaxiSim::describe(int k) const {
    if (k < 0 || size_t(k) >= d_->view.size()) return "";
    static const char* ph[] = { "parked", "start-up", "taxi", "stopped", "shutdown", "take-off", "flight", "roll-out", "gone" };
    static const char* wt[] = { "", " (gives way)", " (something in its way)", " (holds for the runway)" };
    const TaxiPlane& w = d_->view[size_t(k)];
    char b[256];
    std::snprintf(b, sizeof(b), "aircraft %d: %s%s at (%.1f, %.1f) heading %.0f, %.1f m/s, nose wheel %.0f deg, %.0f m up; at %s, to %s, ends on %s; %s",
                  k, ph[w.phase], wt[w.wait], double(w.pos.x), double(w.pos.z), double(glm::degrees(w.yaw)), double(w.speed), double(glm::degrees(w.steer)), double(w.agl),
                  d_->nn(w.at), d_->nn(w.goal), d_->nn(w.dest), tour_name(w.tour));
    return b;
}

// ---- the wire: a version, how many, 33 bytes an aircraft
namespace {
void put16(std::vector<uint8_t>& o, int v) { const int16_t s = int16_t(std::clamp(v, -32767, 32767)); o.push_back(uint8_t(s & 0xFF)); o.push_back(uint8_t((s >> 8) & 0xFF)); }
int get16(const uint8_t* p) { return int16_t(uint16_t(p[0]) | (uint16_t(p[1]) << 8)); }
constexpr size_t kWire = 33;
}  // namespace

void TaxiSim::serialize(std::vector<uint8_t>& out) const {
    out.clear();
    out.push_back(1); out.push_back(uint8_t(d_->view.size()));
    for (const TaxiPlane& w : d_->view) {
        const size_t at = out.size();
        out.resize(at + 12);
        std::memcpy(out.data() + at, &w.pos, 12);
        put16(out, int(std::lround(wrap(w.yaw) * 10000.0f))); put16(out, int(std::lround(w.pitch * 10000.0f))); put16(out, int(std::lround(w.bank * 10000.0f)));
        const uint16_t sp = uint16_t(std::clamp(w.speed * 100.0f, 0.0f, 65535.0f));
        out.push_back(uint8_t(sp & 0xFF)); out.push_back(uint8_t(sp >> 8));
        out.push_back(uint8_t(int8_t(std::clamp(w.steer * 100.0f, -127.0f, 127.0f))));
        out.push_back(uint8_t(std::clamp(w.engine * 200.0f, 0.0f, 255.0f))); out.push_back(uint8_t(std::clamp(w.burner * 255.0f, 0.0f, 255.0f)));
        out.push_back(uint8_t(std::clamp(w.gear * 255.0f, 0.0f, 255.0f))); out.push_back(w.lights);
        out.push_back(uint8_t(w.phase)); out.push_back(uint8_t(w.wait));
        out.push_back(uint8_t(int8_t(w.at))); out.push_back(uint8_t(int8_t(w.goal))); out.push_back(uint8_t(int8_t(w.dest))); out.push_back(w.tour);
        const uint16_t ag = uint16_t(std::clamp(w.agl * 50.0f, 0.0f, 65535.0f));
        out.push_back(uint8_t(ag & 0xFF)); out.push_back(uint8_t(ag >> 8));
    }
}

bool TaxiSim::apply(const uint8_t* data, size_t size) {
    if (!data || size < 2 || data[0] != 1) return false;
    const size_t n = data[1];
    if (n > size_t(kMax) || size != 2 + n * kWire) return false;
    std::vector<TaxiPlane> t(n);
    for (size_t i = 0; i < n; ++i) {
        const uint8_t* p = data + 2 + i * kWire;
        TaxiPlane& w = t[i];
        std::memcpy(&w.pos, p, 12);
        if (!std::isfinite(w.pos.x + w.pos.y + w.pos.z)) return false;
        w.yaw = float(get16(p + 12)) / 10000.0f; w.pitch = float(get16(p + 14)) / 10000.0f; w.bank = float(get16(p + 16)) / 10000.0f;
        w.speed = float(uint16_t(p[18]) | (uint16_t(p[19]) << 8)) / 100.0f;
        w.steer = float(int8_t(p[20])) / 100.0f; w.engine = float(p[21]) / 200.0f; w.burner = float(p[22]) / 255.0f; w.gear = float(p[23]) / 255.0f;
        w.lights = p[24];
        if (p[25] > uint8_t(TaxiPlane::Gone) || p[26] > uint8_t(TaxiPlane::Runway)) return false;
        w.phase = TaxiPlane::Phase(p[25]); w.wait = TaxiPlane::Wait(p[26]);
        w.at = int8_t(p[27]); w.goal = int8_t(p[28]); w.dest = int8_t(p[29]); w.tour = p[30];
        w.agl = float(uint16_t(p[31]) | (uint16_t(p[32]) << 8)) / 50.0f;
    }
    if (!d_->is_replica) {
        d_->is_replica = true;
        if (d_->space) for (size_t k = 0; k < d_->pl.size(); ++k) d_->space->drop(vs_key(VSys::Aircraft, uint32_t(k)));
        d_->view = t;
    }
    d_->target.swap(t);
    return true;
}

}  // namespace vibe::npc
