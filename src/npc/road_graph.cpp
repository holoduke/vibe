#include "npc/road_graph.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <queue>
#include <unordered_map>

namespace vibe::npc {

namespace {
glm::vec2 xz(glm::vec3 p) { return glm::vec2(p.x, p.z); }
float flat_dist(glm::vec3 a, glm::vec3 b) { return glm::length(xz(a) - xz(b)); }

// A line's metres: arc[i] at point i; total (with the closing piece of a closed line).
struct Arc { std::vector<float> s; float total = 0.0f; };
Arc arc_of(const std::vector<glm::vec3>& P, bool closed) {
    Arc a; a.s.assign(P.size(), 0.0f);
    for (size_t i = 1; i < P.size(); ++i) a.s[i] = a.s[i - 1] + flat_dist(P[i], P[i - 1]);
    a.total = P.empty() ? 0.0f : a.s.back() + (closed && P.size() > 2 ? flat_dist(P.back(), P.front()) : 0.0f);
    return a;
}
// The point `s` metres along (wrapped on a closed line, clamped on an open one) and the way there.
glm::vec3 point_at(const std::vector<glm::vec3>& P, const Arc& A, bool closed, float s, glm::vec2* tan = nullptr) {
    const size_t n = P.size();
    if (closed) { s = std::fmod(s, A.total); if (s < 0.0f) s += A.total; }
    else s = std::clamp(s, 0.0f, A.s.back());
    size_t i = size_t(std::upper_bound(A.s.begin(), A.s.end(), s) - A.s.begin());   // (first point beyond s)
    glm::vec3 a, b; float sa, sb;
    if (i >= n) {
        if (closed) { a = P.back(); b = P.front(); sa = A.s.back(); sb = A.total; }
        else { a = P[n - 2]; b = P[n - 1]; sa = A.s[n - 2]; sb = A.s[n - 1]; }
    } else if (i == 0) { a = P[0]; b = P[1]; sa = A.s[0]; sb = A.s[1]; }
    else { a = P[i - 1]; b = P[i]; sa = A.s[i - 1]; sb = A.s[i]; }
    const glm::vec2 d = xz(b) - xz(a);
    if (tan) *tan = glm::length(d) > 1e-5f ? glm::normalize(d) : glm::vec2(0.0f, -1.0f);
    return glm::mix(a, b, std::clamp((s - sa) / std::max(sb - sa, 1e-5f), 0.0f, 1.0f));
}
// The foot of q on the line: its distance on the ground plan, metres along, the point (with height), the way.
float foot_on(const std::vector<glm::vec3>& P, const Arc& A, bool closed, glm::vec2 q, float& s, glm::vec3& p, glm::vec2& tan) {
    float best = std::numeric_limits<float>::max();
    const size_t n = P.size(), segs = closed && n > 2 ? n : n - 1;
    for (size_t i = 0; i < segs; ++i) {
        const glm::vec3 a = P[i], b = P[(i + 1) % n];
        const glm::vec2 ab = xz(b) - xz(a);
        const float l2 = glm::dot(ab, ab);
        const float t = l2 > 1e-8f ? std::clamp(glm::dot(q - xz(a), ab) / l2, 0.0f, 1.0f) : 0.0f;
        const glm::vec3 f = glm::mix(a, b, t);
        const float d = glm::length(q - xz(f));
        if (d < best) {
            best = d; p = f; s = A.s[i] + t * std::sqrt(l2);
            tan = l2 > 1e-8f ? ab / std::sqrt(l2) : glm::vec2(0.0f, -1.0f);
        }
    }
    return best;
}
}  // namespace

void RoadGraph::build(const std::vector<LineIn>& lines, float step) {
    nodes_.clear(); adj_.clear(); lines_.clear(); joins_ = 0; turns_ = 0; join_log_.clear();
    const int NL = int(lines.size());
    std::vector<Arc> arcs; arcs.resize(size_t(NL));
    for (int li = 0; li < NL; ++li) {
        arcs[size_t(li)] = arc_of(lines[size_t(li)].pts, lines[size_t(li)].closed);
        lines_.push_back({ lines[size_t(li)].pts, lines[size_t(li)].closed, lines[size_t(li)].half_w, lines[size_t(li)].oneway });
    }
    auto usable = [&](int li) { return lines[size_t(li)].pts.size() >= 2; };

    // ---- 1. the joins: which open ends touch which road, and the turns there
    struct Attach { int line; float s; int node = -1; };          // a point that must be a node
    struct Turn {
        int self, end;              // the line and which end (0 first point, 1 last)
        int att;                    // the node on the other road (Attach index)
        glm::vec3 F{0.0f};          // the curve's corner: the end's foot on the other's centre line
        bool straight = false;      // (end to end: a plain edge)
        bool out = true, in = true; // may be driven end -> other (out of this line), other -> end (into it)
        float lane_self = 0.0f, lane_other = 0.0f;
    };
    std::vector<Attach> att;
    std::vector<Turn> turns;
    char buf[256];
    for (int li = 0; li < NL; ++li) {
        const LineIn& L = lines[size_t(li)];
        if (!usable(li) || L.closed) continue;
        const Arc& A = arcs[size_t(li)];
        for (int e = 0; e < 2; ++e) {
            const glm::vec3 E = e == 0 ? L.pts.front() : L.pts.back();
            // (the way out of the line at this end: from a point ~4 m inside it)
            const float s_in = e == 0 ? std::min(4.0f, A.total) : std::max(A.total - 4.0f, 0.0f);
            glm::vec2 d = xz(E) - xz(point_at(L.pts, A, false, s_in));
            d = glm::length(d) > 1e-4f ? glm::normalize(d) : glm::vec2(0.0f, -1.0f);
            int best = -1; float bd = std::numeric_limits<float>::max(), bs = 0.0f; glm::vec3 bp(0.0f); glm::vec2 bt(0.0f);
            for (int lj = 0; lj < NL; ++lj) {
                if (lj == li || !usable(lj)) continue;
                const LineIn& O = lines[size_t(lj)];
                float s; glm::vec3 p; glm::vec2 t;
                const float dist = foot_on(O.pts, arcs[size_t(lj)], O.closed, xz(E), s, p, t);
                if (std::abs(p.y - E.y) > 3.5f) continue;                       // (a road over or under it: not met)
                if (dist > O.half_w + L.half_w + 1.5f) continue;                // (does not touch it)
                // (the road it lies furthest inside)
                const float score = dist - O.half_w;
                if (best < 0 || score < bd) { best = lj; bd = score; bs = s; bp = p; bt = t; }
            }
            if (best < 0) {
                std::snprintf(buf, sizeof(buf), "line %d end %d at (%.0f, %.0f): touches no road - open\n", li, e, double(E.x), double(E.z));
                join_log_ += buf;
                continue;
            }
            const LineIn& O = lines[size_t(best)];
            const Arc& OA = arcs[size_t(best)];
            // (this line's own way: a one-way line is entered at its first point and left at its last)
            const bool self_out = !L.oneway || e == 1, self_in = !L.oneway || e == 0;
            ++joins_;
            if (!O.closed && (bs < 2.0f || bs > OA.total - 2.0f)) {
                // end to end: the road goes on as the other
                const bool at0 = bs < 2.0f;
                Turn T; T.self = li; T.end = e; T.straight = true; T.F = bp;
                T.att = int(att.size()); att.push_back({ best, at0 ? 0.0f : OA.total });
                T.out = self_out && (!O.oneway || at0);
                T.in = self_in && (!O.oneway || !at0);
                if (T.out || T.in) turns.push_back(T);
                std::snprintf(buf, sizeof(buf), "line %d end %d -> line %d's %s end, %.1f m: straight%s%s\n", li, e, best, at0 ? "first" : "last", double(bd + O.half_w),
                              T.out ? " out" : "", T.in ? " in" : "");
                join_log_ += buf;
                continue;
            }
            const float cr = std::abs(d.x * bt.y - d.y * bt.x);                  // (1: a square T, 0: a merge)
            const float R = 30.0f + (10.0f - 30.0f) * cr;
            std::string what;
            for (int sg = -1; sg <= 1; sg += 2) {
                const float sigma = float(sg);
                if (glm::dot(d, bt * sigma) < -0.3f) continue;                 // (a U-turn: no)
                float sa = bs + sigma * R;
                if (!O.closed) sa = std::clamp(sa, 0.0f, OA.total);
                if (std::abs(sa - bs) < 0.4f * R) continue;                     // (the other road ends there)
                Turn T; T.self = li; T.end = e; T.F = bp;
                // out: from the end onto the other road going sigma; in: arriving along it going -sigma
                T.out = self_out && (!O.oneway || sg > 0);
                T.in = self_in && (!O.oneway || sg < 0);
                if (!T.out && !T.in) continue;
                T.lane_self = L.lane; T.lane_other = O.lane;
                T.att = int(att.size()); att.push_back({ best, O.closed ? std::fmod(sa + OA.total, OA.total) : sa });
                turns.push_back(T);
                what += sg > 0 ? " +" : " -";
                what += T.out ? (T.in ? "(both)" : "(out)") : "(in)";
            }
            std::snprintf(buf, sizeof(buf), "line %d end %d -> line %d at %.0f m, %.1f m from its middle, %.0f deg: turns%s\n", li, e, best, double(bs), double(bd + O.half_w),
                          double(std::asin(std::min(cr, 1.0f)) * 57.2958f), what.empty() ? " none" : what.c_str());
            join_log_ += buf;
        }
    }

    // ---- 2. the nodes: each line thinned to about `step`, every attach point a node of its own
    struct Span { int first = 0, count = 0; bool closed = false, oneway = false; };
    std::vector<Span> spans;
    for (int li = 0; li < NL; ++li) {
        const LineIn& L = lines[size_t(li)];
        Span sp; sp.first = int(nodes_.size()); sp.closed = L.closed; sp.oneway = L.oneway;
        if (!usable(li)) { spans.push_back(sp); continue; }
        const Arc& A = arcs[size_t(li)];
        struct Item { float s; glm::vec3 p; std::vector<int> atts; };
        std::vector<Item> items;
        for (size_t i = 0; i < L.pts.size(); ++i) items.push_back({ A.s[i], L.pts[i], {} });
        for (size_t k = 0; k < att.size(); ++k) {
            if (att[k].line != li) continue;
            float s = att[k].s;
            if (L.closed && s >= A.s.back() + 0.25f && A.total - s < 0.25f) s = 0.0f;     // (at the closing point: the first)
            // (onto a point within 0.25 m, else a point of its own)
            size_t j = size_t(std::lower_bound(items.begin(), items.end(), s, [](const Item& it, float v) { return it.s < v; }) - items.begin());
            if (j < items.size() && items[j].s - s < 0.25f) { items[j].atts.push_back(int(k)); continue; }
            if (j > 0 && s - items[j - 1].s < 0.25f) { items[j - 1].atts.push_back(int(k)); continue; }
            items.insert(items.begin() + long(j), Item{ s, point_at(L.pts, A, L.closed, s), { int(k) } });
        }
        float last_s = 0.0f;
        for (size_t i = 0; i < items.size(); ++i) {
            const bool keep = i == 0 || i + 1 == items.size() || !items[i].atts.empty() || items[i].s - last_s >= step;
            if (!keep) continue;
            if (i + 1 == items.size() && i > 0 && items[i].s - last_s < 0.5f && items[i].atts.empty() && nodes_.size() > size_t(sp.first)) {
                // (the last point right after the one before: that one becomes the end)
                nodes_.back().p = items[i].p;
                last_s = items[i].s;
                continue;
            }
            for (int k : items[i].atts) att[size_t(k)].node = int(nodes_.size());
            nodes_.push_back({ items[i].p, li, L.lane });
            last_s = items[i].s;
        }
        sp.count = int(nodes_.size()) - sp.first;
        spans.push_back(sp);
    }
    adj_.assign(nodes_.size(), {});
    auto link = [&](int a, int b, bool ab, bool ba) {
        const float d = std::max(glm::distance(nodes_[size_t(a)].p, nodes_[size_t(b)].p), 0.01f);
        if (ab) adj_[size_t(a)].push_back({ b, d });
        if (ba) adj_[size_t(b)].push_back({ a, d });
    };
    for (const Span& sp : spans) {
        for (int k = 0; k + 1 < sp.count; ++k) link(sp.first + k, sp.first + k + 1, true, !sp.oneway);
        if (sp.closed && sp.count > 2) link(sp.first + sp.count - 1, sp.first, true, !sp.oneway);
    }

    // ---- 3. the turns: curves from the end to the attach point, cornered at the foot
    for (const Turn& T : turns) {
        const Span& sp = spans[size_t(T.self)];
        if (sp.count < 1) continue;
        const int en = T.end == 0 ? sp.first : sp.first + sp.count - 1;
        const int an = att[size_t(T.att)].node;
        if (an < 0) continue;
        if (T.straight) { link(en, an, T.out, T.in); continue; }
        const glm::vec3 P0 = nodes_[size_t(en)].p, P1 = T.F, P2 = nodes_[size_t(an)].p;
        const float approx = glm::distance(P0, P1) + glm::distance(P1, P2);
        const int n = std::max(2, int(std::ceil(approx / 3.0f)));
        const int line_id = NL + turns_;
        int prev = en;
        for (int k = 1; k < n; ++k) {
            const float u = float(k) / float(n);
            const glm::vec3 q = (1.0f - u) * (1.0f - u) * P0 + 2.0f * u * (1.0f - u) * P1 + u * u * P2;
            nodes_.push_back({ q, line_id, T.lane_self + (T.lane_other - T.lane_self) * u });
            adj_.emplace_back();
            const int cur = int(nodes_.size()) - 1;
            link(prev, cur, T.out, T.in);
            prev = cur;
        }
        link(prev, an, T.out, T.in);
        ++turns_;
    }
}

int RoadGraph::nearest(glm::vec3 p, float* d) const {
    int best = -1; float bd = std::numeric_limits<float>::max();
    for (size_t i = 0; i < nodes_.size(); ++i) {
        const float x = flat_dist(nodes_[i].p, p);
        if (x < bd) { bd = x; best = int(i); }
    }
    if (d) *d = bd;
    return best;
}

bool RoadGraph::route(int from, int to, std::vector<int>& path, float* length) const {
    path.clear();
    const int n = int(nodes_.size());
    if (from < 0 || to < 0 || from >= n || to >= n) return false;
    std::vector<float> dist(size_t(n), std::numeric_limits<float>::max());
    std::vector<int> prev(size_t(n), -1);
    using QE = std::pair<float, int>;
    std::priority_queue<QE, std::vector<QE>, std::greater<QE>> q;
    dist[size_t(from)] = 0.0f; q.push({ 0.0f, from });
    while (!q.empty()) {
        const auto [d, u] = q.top(); q.pop();
        if (d > dist[size_t(u)]) continue;
        if (u == to) break;
        for (const Edge& e : adj_[size_t(u)]) {
            const float nd = d + e.len;
            if (nd < dist[size_t(e.to)]) { dist[size_t(e.to)] = nd; prev[size_t(e.to)] = u; q.push({ nd, e.to }); }
        }
    }
    ++routes_;
    if (from != to && prev[size_t(to)] < 0) {
        ++no_route_;
        char b[200];
        std::snprintf(b, sizeof(b), "no legal route from road point %d (%.0f, %.0f) to %d (%.0f, %.0f) - one-way roads respected\n", from, double(nodes_[size_t(from)].p.x), double(nodes_[size_t(from)].p.z),
                      to, double(nodes_[size_t(to)].p.x), double(nodes_[size_t(to)].p.z));
        if (route_log_.size() < 4000) route_log_ += b;
        return false;
    }
    for (int v = to; v >= 0; v = (v == from ? -1 : prev[size_t(v)])) path.push_back(v);
    std::reverse(path.begin(), path.end());
    backwards_ += backwards(path);
    if (length) *length = dist[size_t(to)];
    return true;
}

bool RoadGraph::route_toward(int from, int to, std::vector<int>& path, bool& partial, float* length) const {
    partial = false;
    if (route(from, to, path, length)) return true;
    const int n = int(nodes_.size());
    if (from < 0 || to < 0 || from >= n || to >= n) return false;
    // (every road point reachable from `from`, by legal edges: the one nearest the goal)
    std::vector<float> dist(size_t(n), std::numeric_limits<float>::max());
    std::vector<int> prev(size_t(n), -1);
    using QE = std::pair<float, int>;
    std::priority_queue<QE, std::vector<QE>, std::greater<QE>> q;
    dist[size_t(from)] = 0.0f; q.push({ 0.0f, from });
    int best = from; float bd = flat_dist(nodes_[size_t(from)].p, nodes_[size_t(to)].p);
    while (!q.empty()) {
        const auto [d, u] = q.top(); q.pop();
        if (d > dist[size_t(u)]) continue;
        const float g = flat_dist(nodes_[size_t(u)].p, nodes_[size_t(to)].p);
        if (g < bd) { bd = g; best = u; }
        for (const Edge& e : adj_[size_t(u)]) {
            const float nd = d + e.len;
            if (nd < dist[size_t(e.to)]) { dist[size_t(e.to)] = nd; prev[size_t(e.to)] = u; q.push({ nd, e.to }); }
        }
    }
    for (int v = best; v >= 0; v = (v == from ? -1 : prev[size_t(v)])) path.push_back(v);
    std::reverse(path.begin(), path.end());
    backwards_ += backwards(path);
    if (length) *length = dist[size_t(best)];
    partial = true;
    char b[200];
    std::snprintf(b, sizeof(b), "  ... so to the nearest road point it can reach: %d (%.0f, %.0f), %.0f m from the goal\n", best,
                  double(nodes_[size_t(best)].p.x), double(nodes_[size_t(best)].p.z), double(bd));
    if (route_log_.size() < 4000) route_log_ += b;
    return true;
}

int RoadGraph::backwards(const std::vector<int>& path) const {
    int n = 0;
    for (size_t i = 1; i < path.size(); ++i) {
        const int a = path[i - 1], b = path[i], la = nodes_[size_t(a)].line;
        if (la != nodes_[size_t(b)].line || la < 0 || size_t(la) >= lines_.size() || !lines_[size_t(la)].oneway) continue;
        if (b < a) ++n;                                   // (a line's nodes are numbered in its points' order)
    }
    return n;
}

std::vector<glm::vec3> RoadGraph::lane_points(const std::vector<int>& path) const {
    std::vector<glm::vec3> out;
    out.reserve(path.size());
    for (size_t i = 0; i < path.size(); ++i) {
        const Node& N = nodes_[size_t(path[i])];
        const glm::vec3 a = nodes_[size_t(path[i > 0 ? i - 1 : i])].p, b = nodes_[size_t(path[i + 1 < path.size() ? i + 1 : i])].p;
        glm::vec2 f(b.x - a.x, b.z - a.z);
        const float fl = glm::length(f);
        if (fl < 1e-3f) { out.push_back(N.p); continue; }
        f /= fl;
        // (where two lines meet, the lesser lane of the two: a ramp's middle, not the highway's lane)
        float lane = N.lane;
        if (i > 0 && nodes_[size_t(path[i - 1])].line != N.line) lane = std::min(lane, nodes_[size_t(path[i - 1])].lane);
        if (i + 1 < path.size() && nodes_[size_t(path[i + 1])].line != N.line) lane = std::min(lane, nodes_[size_t(path[i + 1])].lane);
        const glm::vec2 right(-f.y, f.x);                   // (forward (sin yaw, -cos yaw) -> right (cos yaw, sin yaw))
        out.push_back(N.p + glm::vec3(right.x, 0.0f, right.y) * lane);
    }
    return out;
}

int RoadGraph::components() const {
    std::vector<int> comp(nodes_.size(), -1);
    // (edges of one-way lines count both ways here: "connected", not "drivable both ways")
    std::vector<std::vector<int>> und(nodes_.size());
    for (size_t u = 0; u < adj_.size(); ++u) for (const Edge& e : adj_[u]) { und[u].push_back(e.to); und[size_t(e.to)].push_back(int(u)); }
    int c = 0;
    for (size_t s = 0; s < nodes_.size(); ++s) {
        if (comp[s] >= 0) continue;
        std::vector<int> st{ int(s) }; comp[s] = c;
        while (!st.empty()) {
            const int u = st.back(); st.pop_back();
            for (int v : und[size_t(u)]) if (comp[size_t(v)] < 0) { comp[size_t(v)] = c; st.push_back(v); }
        }
        ++c;
    }
    return c;
}

float RoadGraph::off_road_at(glm::vec3 p) const {
    float best = 1e9f;
    const glm::vec2 q = xz(p);
    for (const Ln& L : lines_) {
        const size_t n = L.pts.size();
        if (n < 2) continue;
        const size_t m = L.closed && n > 2 ? n : n - 1;
        for (size_t i = 0; i < m; ++i) {
            const glm::vec2 a = xz(L.pts[i]), ab = xz(L.pts[(i + 1) % n]) - a;
            const float l2 = glm::dot(ab, ab);
            const float t = l2 > 1e-8f ? std::clamp(glm::dot(q - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
            best = std::min(best, glm::length(q - (a + ab * t)) - L.half_w);
        }
    }
    return best;
}

float RoadGraph::off_road(glm::vec3* where, float step) const {
    // (the lines' pieces in a 32 m grid, each in every cell its box - grown by its half width - covers)
    constexpr float kCell = 32.0f;
    struct Seg { glm::vec2 a, b; float hw; };
    std::vector<Seg> segs;
    std::unordered_map<int64_t, std::vector<int>> grid;
    auto key = [](int x, int z) { return (int64_t(x) << 32) ^ int64_t(uint32_t(z)); };
    for (const Ln& L : lines_) {
        const size_t n = L.pts.size();
        if (n < 2) continue;
        const size_t m = L.closed && n > 2 ? n : n - 1;
        for (size_t i = 0; i < m; ++i) {
            const Seg s{ xz(L.pts[i]), xz(L.pts[(i + 1) % n]), L.half_w };
            const int id = int(segs.size());
            segs.push_back(s);
            const glm::vec2 lo = glm::min(s.a, s.b) - s.hw, hi = glm::max(s.a, s.b) + s.hw;
            for (int gz = int(std::floor(lo.y / kCell)); gz <= int(std::floor(hi.y / kCell)); ++gz)
                for (int gx = int(std::floor(lo.x / kCell)); gx <= int(std::floor(hi.x / kCell)); ++gx) grid[key(gx, gz)].push_back(id);
        }
    }
    auto off_at = [&](glm::vec2 q) {
        auto it = grid.find(key(int(std::floor(q.x / kCell)), int(std::floor(q.y / kCell))));
        if (it == grid.end()) return 1e9f;
        float best = 1e9f;
        for (int id : it->second) {
            const Seg& s = segs[size_t(id)];
            const glm::vec2 ab = s.b - s.a;
            const float l2 = glm::dot(ab, ab);
            const float t = l2 > 1e-8f ? std::clamp(glm::dot(q - s.a, ab) / l2, 0.0f, 1.0f) : 0.0f;
            best = std::min(best, glm::length(q - (s.a + ab * t)) - s.hw);
        }
        return best;
    };
    float worst = 0.0f;
    for (size_t u = 0; u < adj_.size(); ++u)
        for (const Edge& e : adj_[u]) {
            const glm::vec3 a = nodes_[u].p, b = nodes_[size_t(e.to)].p;
            const int n = std::max(1, int(std::ceil(flat_dist(a, b) / step)));
            for (int k = 0; k <= n; ++k) {
                const glm::vec3 q = glm::mix(a, b, float(k) / float(n));
                const float o = off_at(xz(q));
                if (o > worst) { worst = o; if (where) *where = q; }
            }
        }
    return worst;
}

}  // namespace vibe::npc
