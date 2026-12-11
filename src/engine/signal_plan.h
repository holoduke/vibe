#pragma once
// WHERE A T JUNCTION'S LIGHTS STAND (2026-12-11, agent "jx": after the junctions round moved the tower's road and gave it
// pavements). Everything is worked out from the side road's JUNCTION RECORD (highway.h Junction kSideMouth: J on the
// main road's centre line, the way out, the two roads' widths, the corners' radius) and the pavements' rule
// (engine/road_walk.h) - no coordinates, no "nearest 8 m station": move the road, bake, and the lights, their stop
// lines, the walkers' crossing and its zebra move with it.
//   the main road's two ways   their stop lines kMainBack m before J (the turns in and out sweep through both lanes
//                              within ~14 m of the middle), the pole on the verge a metre past the line;
//   the side road's way out    its stop line where the mouth's corners end (kSideBack from J) - or, when the road has
//                              pavements (`walk` > 0), kLineGap m before the crossing over its mouth, whose dropped
//                              kerbs road_walk lays kCrossU m past the corners; the pole behind the footway;
//   the crossing               over the side road at the dropped kerbs, kerb to kerb; a walkers' head each side.
// No engine types but the record: tests/test_signal_plan.cpp holds every position to the baked roads.
#include "engine/highway.h"
#include "engine/road_walk.h"

#include <glm/glm.hpp>

namespace vibe::signal_plan {

constexpr float kMainBack = 18.0f;      // the main road's stop lines, metres before J
constexpr float kSideBack = 11.0f;      // the side road's, without a crossing
constexpr float kLineGap = 1.2f;        // a stop line this far before a zebra's edge
constexpr float kMainLane = 1.9f, kMainVerge = 3.1f;      // the main road's lane from its middle; the pole from the lane's middle
constexpr float kZebraW = road_walk::kDropLen;           // the zebra's width along the road: the dropped kerb's

struct Approach {
    glm::vec2 stop{0.0f};      // the stop line's middle: the lane's middle
    glm::vec2 f{0.0f, 1.0f};   // the way its traffic drives
    float     lane = 1.9f;     // the lane's middle from the road's
    glm::vec2 foot{0.0f};      // the pole's foot
};
struct Zebra {
    bool      on = false;
    glm::vec2 c{0.0f};         // its middle, on the side road's centre line
    glm::vec2 walk{1.0f, 0.0f};        // the way one walks: across the side road
    float     across = 6.0f, width = kZebraW;
    float     line = 0.0f;     // both stop lines' distance from its middle, along the road
    glm::vec2 head[2];         // the walkers' heads: behind each kerb, beside the zebra
};
struct T {
    glm::vec2 jc{0.0f};        // J: on the main road's centre line
    glm::vec2 d_sb{0.0f, 1.0f};        // the main road's way toward +z
    glm::vec2 out{1.0f, 0.0f};         // the way the side road leaves
    float     side_half = 3.0f, main_half = highway::kPaved;
    Approach  app[3];          // the main road toward +z, toward -z, the side road's way out
    Zebra     zebra;
};

inline glm::vec2 right_of(glm::vec2 f) { return glm::vec2(-f.y, f.x); }

// `side_lane`: the side road's lanes from its middle; `walk`: its pavements' width (0: none - no crossing).
inline T plan(const highway::Junction& M, float side_lane, float walk) {
    T P;
    P.jc = M.j;
    P.out = glm::normalize(M.w);
    P.d_sb = right_of(P.out);
    if (P.d_sb.y < 0.0f) P.d_sb = -P.d_sb;
    P.side_half = highway::kPaved * M.k;
    P.main_half = highway::kPaved * M.km;
    const float r = M.flare > 0.0f ? M.flare : highway::kJnFlare;
    const float u_corner = P.main_half + r;
    float u_stop = kSideBack, side_verge = side_lane + 1.2f;
    if (walk > 0.0f) {
        Zebra& Z = P.zebra;
        Z.on = true;
        const float u_cross = u_corner + road_walk::kCrossU;
        Z.c = P.jc + P.out * u_cross;
        Z.walk = right_of(P.out);
        Z.across = 2.0f * (P.side_half - road_walk::kKerbIn);
        Z.line = 0.5f * Z.width + kLineGap;
        u_stop = u_cross + Z.line;
        // (the pole and the walkers' heads at the footway's back edge: the footway stays free)
        const float back = P.side_half - road_walk::kKerbIn + walk - 0.25f;
        side_verge = back + 0.5f - side_lane;
        for (int k = 0; k < 2; ++k) Z.head[k] = Z.c + Z.walk * ((k ? -1.0f : 1.0f) * back) - P.out * (0.5f * Z.width + 0.3f);
    }
    const struct { glm::vec2 at, f; float lane, verge; } in[3] = {
        { P.jc - P.d_sb * kMainBack, P.d_sb, kMainLane * M.km, kMainVerge },
        { P.jc + P.d_sb * kMainBack, -P.d_sb, kMainLane * M.km, kMainVerge },
        { P.jc + P.out * u_stop, -P.out, side_lane, side_verge },
    };
    for (int a = 0; a < 3; ++a) {
        Approach& A = P.app[a];
        const glm::vec2 r2 = right_of(in[a].f);
        A.f = in[a].f; A.lane = in[a].lane;
        A.stop = in[a].at + r2 * in[a].lane;
        A.foot = A.stop + r2 * in[a].verge + in[a].f * 1.0f;
    }
    return P;
}

// The record of the side road `line` (false: none - VIBE_NO_SIDE_MOUTH, or the road is not there).
inline bool mouth_of(int line, highway::Junction& out) {
    if (line < 0) return false;
    for (const highway::Junction& J : highway::junctions())
        if (J.on && J.kind == highway::Junction::kSideMouth && J.line == line) { out = J; return true; }
    return false;
}

}  // namespace vibe::signal_plan
