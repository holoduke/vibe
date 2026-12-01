#pragma once
// THE ROAD GRAPH (2026-12-01): every road of the world as one network to plan a drive on - the
// course, the castle lane, the south highway, its interchange's ramps, the side roads to the tower
// and the hospital (src/engine/highway.cpp lines) - for whatever has to get from one place to
// another by road and not just round the course (npc/medic.h: the ambulances).
//
// It is given the lines as plain point lists (no engine, no globe, no physics: vibe_core) and makes
//   nodes   the lines' points, thinned to about `step` metres;
//   edges   along each line (both ways, or only in its own order for a one-way ramp), and at every
//           line's open end to the nearest point of another line within `join` metres - that is
//           where one road leaves another (a side road's first point lies on the highway's verge);
//           an end that finds nothing so near is tried again up to `join_far` (the south highway's
//           first point is 130 m from the course when the interchange is not built).
// route() is Dijkstra over the lengths; lane_points() turns a route into points on the right-hand
// lane (each line's own lane offset: a one-lane ramp drives on its middle).
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace vibe::npc {

class RoadGraph {
public:
    struct LineIn {
        std::vector<glm::vec3> pts;
        bool  closed = false;          // the last point joins the first (the course)
        bool  oneway = false;          // only in the order of its points (a ramp)
        float lane = 1.8f;             // metres from the middle to the right-hand lane's middle
    };
    struct Node { glm::vec3 p{0.0f}; int line = -1; float lane = 1.8f; };

    void build(const std::vector<LineIn>& lines, float step = 8.0f, float join = 25.0f, float join_far = 160.0f);
    bool empty() const { return nodes_.empty(); }
    size_t size() const { return nodes_.size(); }
    const Node& node(int i) const { return nodes_[size_t(i)]; }
    // The node nearest to p (on the ground plan); -1 when there are none. `d`: how far.
    int  nearest(glm::vec3 p, float* d = nullptr) const;
    // The shortest way from node `from` to node `to` (both in it); false when there is none.
    bool route(int from, int to, std::vector<int>& path, float* length = nullptr) const;
    // The route's points moved onto the right-hand lane (a car's way along it).
    std::vector<glm::vec3> lane_points(const std::vector<int>& path) const;
    // How many separate pieces the network is in (tests, logs: 1 is what it should be).
    int  components() const;
    int  joins() const { return joins_; }

private:
    struct Edge { int to; float len; };
    std::vector<Node> nodes_;
    std::vector<std::vector<Edge>> adj_;
    int joins_ = 0;
};

}  // namespace vibe::npc
