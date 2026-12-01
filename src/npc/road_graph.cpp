#include "npc/road_graph.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

namespace vibe::npc {

namespace {
float flat_dist(glm::vec3 a, glm::vec3 b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); }
}

void RoadGraph::build(const std::vector<LineIn>& lines, float step, float join, float join_far) {
    nodes_.clear(); adj_.clear(); joins_ = 0;
    struct Span { int first = 0, count = 0; bool closed = false, oneway = false; };
    std::vector<Span> spans;
    for (size_t li = 0; li < lines.size(); ++li) {
        const LineIn& L = lines[li];
        Span sp; sp.first = int(nodes_.size()); sp.closed = L.closed; sp.oneway = L.oneway;
        if (L.pts.size() < 2) { spans.push_back(sp); continue; }
        // (thinned to about `step` apart; the first and the last point kept)
        float since = 0.0f;
        nodes_.push_back({ L.pts.front(), int(li), L.lane });
        for (size_t i = 1; i < L.pts.size(); ++i) {
            since += flat_dist(L.pts[i], L.pts[i - 1]);
            const bool last = i + 1 == L.pts.size();
            if (since >= step || (last && since > 0.5f)) { nodes_.push_back({ L.pts[i], int(li), L.lane }); since = 0.0f; }
        }
        sp.count = int(nodes_.size()) - sp.first;
        spans.push_back(sp);
    }
    adj_.assign(nodes_.size(), {});
    auto link = [&](int a, int b, bool both) {
        const float d = std::max(glm::distance(nodes_[size_t(a)].p, nodes_[size_t(b)].p), 0.01f);
        adj_[size_t(a)].push_back({ b, d });
        if (both) adj_[size_t(b)].push_back({ a, d });
    };
    for (const Span& sp : spans) {
        for (int k = 0; k + 1 < sp.count; ++k) link(sp.first + k, sp.first + k + 1, !sp.oneway);
        if (sp.closed && sp.count > 2) link(sp.first + sp.count - 1, sp.first, !sp.oneway);
    }
    // the open ends: to the nearest point of another line
    auto nearest_other = [&](int n, float reach) {
        int best = -1; float bd = reach;
        for (size_t i = 0; i < nodes_.size(); ++i) {
            if (nodes_[i].line == nodes_[size_t(n)].line) continue;
            const float d = flat_dist(nodes_[i].p, nodes_[size_t(n)].p);
            if (d < bd) { bd = d; best = int(i); }
        }
        return best;
    };
    for (const Span& sp : spans) {
        if (sp.count < 2 || sp.closed) continue;
        for (int e = 0; e < 2; ++e) {
            const int n = e == 0 ? sp.first : sp.first + sp.count - 1;
            int o = nearest_other(n, join);
            if (o < 0) o = nearest_other(n, join_far);
            if (o < 0) continue;
            // (a one-way line is entered at its first point and left at its last)
            if (!sp.oneway) link(n, o, true);
            else if (e == 0) link(o, n, false);
            else link(n, o, false);
            ++joins_;
        }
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
    if (from != to && prev[size_t(to)] < 0) return false;
    for (int v = to; v >= 0; v = (v == from ? -1 : prev[size_t(v)])) path.push_back(v);
    std::reverse(path.begin(), path.end());
    if (length) *length = dist[size_t(to)];
    return true;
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

}  // namespace vibe::npc
