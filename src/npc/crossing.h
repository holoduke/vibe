// PEDESTRIAN CROSSINGS (2026-12-10, the owner: "think of AI when someone wants to cross the road. No blocking
// situations and no harm to people, and people should cross the road when possible").
//
// Every `mark crossing` of the world (a place's sidecar) is a crossing here. One controller for all of them, on
// the one space of all vehicles (vehicle_space.h) - so it needs nothing of the systems that drive or walk:
//
//   WHO WALKS   asks before he steps off the kerb (may_step: the commuters' drivers, the people of the sites, the
//               bus's riders - the player is seen in the space). Not let: he stands at the kerb and is counted as
//               waiting. Let: he crosses briskly and does not stop in the road.
//   WHO DRIVES  is held by a low BAR across its lane before the zebra - the red lights' own means (signals.cpp):
//               every system brakes for what stands on its way. A bar is laid only before a car that can still stop
//               (cx_can_stop: closing speed against stopping distance); a car that cannot is let through and the
//               walkers wait for it - nobody steps out in front of it (cx_gap_ok).
//   FAIRNESS    walkers cross as a platoon: the crossing is theirs until it is empty, but nobody new steps off
//               after kWalkMax seconds while a car waits; then the cars have at least kCarRun seconds. A walker who
//               has waited kWaitMax seconds gets the next gap whatever the cars' run. Nobody waits for ever.
//   KEEP CLEAR  a car is held before the zebra while the lane beyond it is full (nobody stops ON a crossing), and
//               a vehicle that stands on one for kStuck seconds is reported: the walkers go round it (their own
//               rule: nobody walks through a vehicle), the bars behind it stay down.
//   SIRENS      a siren coming: no bar, nobody steps off.
//   SIGNALS     a crossing at a junction with lights (junction >= 0) lets walkers step off on their green only
//               (cx_walk_green: over a side road with the main road's phase, over the main road with the side
//               roads'); cars turning over it give way to who is on it. All the zebras of one junction tell the
//               centre together (TrafficCentre::ped, once a step): how many walk, which phase the waiting call.
//   REFUGES     a crossing with an island in its middle (`mark crossing .. refuge`, 2026-12-10) is TWO HALVES: each
//               carriageway has its own walkers, its own gap and yield decision and its own fairness (CxFair per
//               half). Who steps off the kerb asks for the half before him only, crosses it and may wait on the island
//               (within kCxIsle of the middle) for the other half; a car is held only by who waits for or is on ITS half.
//
// The decisions are the plain functions below (tests/test_crossing.cpp); Crossings::tick measures and applies them.
#pragma once
#include <glm/glm.hpp>

#include "npc/traffic_centre.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace vibe::npc {

class VehicleSpace;

constexpr float kCxBrake = 3.2f;       // m/s2: what a driver brakes with for somebody at a zebra (comfortably hard)
constexpr float kCxReact = 0.7f;       // s before he brakes
constexpr float kCxMargin = 2.0f;      // m to spare
constexpr float kCxWalk = 1.7f;        // m/s: crossing briskly
constexpr float kCxGapSpare = 2.0f;    // s to spare when somebody crosses before a car that is not held
constexpr float kCxWalkMax = 10.0f;    // s: a platoon's time to step off while a car waits
constexpr float kCxCarRun = 6.0f;      // s: the cars' turn after a platoon, at least (while cars wait)
constexpr float kCxWaitMax = 12.0f;    // s: a walker who has waited this long gets the next gap
constexpr float kCxStuck = 8.0f;       // s: a vehicle standing on a crossing this long is reported; so is a walker 3 x this
constexpr float kCxLook = 170.0f;      // m: how far up the road a crossing looks
constexpr float kCxSiren = 160.0f;
constexpr float kCxIsle = 0.6f;        // m either side of a refuge crossing's middle: the island (1.2 m wide), out of both lanes

// How far a vehicle at v m/s goes before it stands.
inline float cx_stop_dist(float v) { v = std::max(v, 0.0f); return v * kCxReact + v * v / (2.0f * kCxBrake) + kCxMargin; }
// Can a vehicle whose nose is d metres before the line, at v m/s, still stop before it? (One that stands or crawls
// before the line can.)
inline bool cx_can_stop(float d, float v) { return d >= 0.0f && (v < 0.8f || d >= cx_stop_dist(v)); }
// THE YIELD DECISION: must this vehicle stop before the line? Somebody waits at the kerb or is on the crossing,
// no siren is coming, and the vehicle can still stop. (`passing`: the cars' turn runs - cx_fair.)
inline bool cx_yield(float d, float v, bool walkers, bool siren, bool cars_turn = false) {
    return walkers && !siren && !cars_turn && cx_can_stop(d, v);
}
// GAP ACCEPTANCE: may somebody step off before this vehicle, which is not held? Only when it is further off than
// the time he needs to cross (`cross_s`) and some to spare. A vehicle that stands does not count as coming.
inline bool cx_gap_ok(float d, float v, float cross_s) {
    if (d < 0.0f) return true;                         // (past the line: not coming)
    if (v < 0.3f) return d > 1.0f;                     // (stands before it; one standing with its nose at the line may move off)
    return d / v > cross_s + kCxGapSpare;
}
inline float cx_cross_time(float across) { return across / kCxWalk; }

// FAIRNESS, one crossing's turn-taking. mode 0: the cars go, 1: the walkers have it.
struct CxFair {
    int   mode = 0;
    float t = 0.0f;                // seconds in this mode
    float waited = 0.0f;           // the longest-waiting walker's wait (the caller's measure, set before each step)
    // What the measures say this step.
    struct In { bool waiting = false, on = false, cars_wait = false, safe = false, siren = false; };
    // Does the platoon still take people from the kerb?
    bool open(const In& in) const { return mode == 1 && !in.siren && (t < kCxWalkMax || !in.cars_wait); }
    // Are the cars in their guaranteed run (walkers are not given the crossing, cars not asked to stop)? Not once
    // somebody has waited kCxWaitMax.
    bool cars_turn(const In& in) const { return mode == 0 && in.cars_wait && t < kCxCarRun && waited < kCxWaitMax && ran_; }
    void step(float dt, const In& in) {
        t += dt;
        if (mode == 0) {
            if (in.waiting && in.safe && !in.siren && !cars_turn(in)) { mode = 1; t = 0.0f; }
        } else {
            // (it ends when the road is empty of walkers and nobody may step off any more - or nobody is left)
            if (!in.on && (!in.waiting || !open(in) || in.siren)) { mode = 0; t = 0.0f; ran_ = true; }
        }
    }
    bool ran_ = false;             // (a platoon has crossed: the cars' run means something)
};

// THE SIGNAL PHASES of a junction with a side road, as the centre runs them (traffic_centre.h): phase 0 the main
// road both ways (the walkers over the side road go with it), 1 the protected turn into the side road (the
// approach whose turn crosses the oncoming lane goes alone), 2 the side road out. stage: 0 green, 1 amber, 2 all red.
// A CROSSROADS (2026-12-11, agent "mallx": the shopping centre's main road and the road works depot's road leave the
// south highway at one point) has two more: 3 the protected turn of the other main-road way (across the first), 4 the
// second side road out. Each side road goes ALONE (their turns would cross); each protected turn goes alone.
//   phase  green for                                  the walkers' green
//   0      the main road both ways (turns in yield)   over both side roads (a car turning in gives way to them)
//   1      the far way alone (its turn across)         -
//   2      side road 1 out                            over the main road's arm on the side the side roads turn onto
//   3      the near way alone (its turn across)        -
//   4      side road 2 out                            as 2
constexpr int kPhMain = 0, kPhTurn = 1, kPhSide = 2, kPhTurn2 = 3, kPhSide2 = 4;
// Which phases a zebra's walkers have green in: over a side road with the main road's (phase 0); over the main road's
// arm with the side roads' way out (2 and 4: of the side roads' turns only the one onto that arm crosses it, and gives way).
constexpr uint32_t kCxWalkSide = 1u << kPhMain, kCxWalkMain = (1u << kPhSide) | (1u << kPhSide2);
// The walkers' light: green (true) in one of its phases' green only - not in the amber (the clearance: who is on the
// zebra walks on, the centre's all-red waits for him), not in a phase whose traffic drives over the zebra.
inline bool cx_walk_green(int phase, int stage, uint32_t walk = kCxWalkSide) { return stage == 0 && phase >= 0 && phase < 32 && (walk >> phase & 1u); }
// The phase a walker waiting at that zebra calls when the junction is in none of its phases: its first.
inline int cx_walk_call(uint32_t walk) { for (int p = 0; p < 32; ++p) if (walk >> p & 1u) return p; return kPhMain; }
// THE PLAN, given to a junction's approaches in this order: 0 the main road's NEAR way (the side road on its right), 1 its
// FAR way (its turn into the side road crosses the near way), 2 the side road's way out, 3 (a crossroads) the other side
// road's way out (the near way's turn into it crosses the far way). Sets each approach's phase, the phases it also has
// green in and its protected turn; returns the number of phases. (signals.cpp; the plan's test: tests/test_crossing.cpp)
inline int cx_plan(std::vector<TcApproach>& app) {
    if (app.size() < 3) return 1;
    const bool cross = app.size() >= 4;
    app[0].phase = kPhMain; app[0].also = cross ? 1u << kPhTurn2 : 0u; app[0].turn = cross ? kPhTurn2 : -1;
    app[1].phase = kPhMain; app[1].also = 1u << kPhTurn;               app[1].turn = kPhTurn;
    app[2].phase = kPhSide; app[2].also = 0u;                          app[2].turn = -1;
    if (cross) { app[3].phase = kPhSide2; app[3].also = 0u; app[3].turn = -1; }
    return cross ? 5 : 3;
}

// ---------------------------------------------------------------------------------------------------------
struct CrossingDef {
    std::string name;
    glm::vec3 c{0.0f};             // its middle
    glm::vec2 walk{1.0f, 0.0f};    // the way one walks (unit, x z)
    float across = 7.0f;           // metres over the road
    float width = 3.0f;            // of the zebra, along the road
    float line[2] = { -1.0f, -1.0f };      // the stop line of each approach, metres from the middle along the road (< 0: width / 2 + 1.2)
    int   junction = -1;           // the centre's junction whose lights it obeys, -1: a plain zebra
    uint32_t walk_phases = kCxWalkSide;    // ... and the phases its walkers have green in (kCxWalkSide / kCxWalkMain)
    bool  refuge = false;          // an island in its middle: each half is a crossing of its own
};

struct CrossingBar { glm::vec3 pos{0.0f}; float yaw = 0.0f, half_w = 1.0f; bool down = false; };

class Crossings {
   public:
    int  add(const CrossingDef& d);
    void clear();
    int  count() const { return int(c_.size()); }
    const CrossingDef& def(int i) const { return c_[size_t(i)].d; }
    // The controller's step (ten times a second: server::Server::step_crossings). `centre`: the lights (may be null).
    void tick(float dt, VehicleSpace& V, TrafficCentre* centre);
    // May the walker `id` (any number that is his alone) go from `from` to `to` (feet)? False only when that step
    // takes him off the kerb onto a crossing that is not his now; he is then counted as waiting there.
    bool may_step(uint32_t id, glm::vec3 from, glm::vec3 to);
    // Is p on a crossing's road (the zebra and half a metre either side)? Who is, walks briskly and does not stop.
    bool on_road(glm::vec3 p) const { return at(glm::vec2(p.x, p.z), 0.5f, p.y) >= 0; }
    // The crossing whose zebra (+ `grow` either side along the road) holds p, -1: none.
    int  at(glm::vec2 p, float grow, float y = 1e9f) const;
    // The bars (two a crossing: approach 0 drives along +road, 1 along -road; road = the walk's left).
    const std::vector<CrossingBar>& bars() const { return bars_; }
    // What a head shows for crossing i: true = walk.
    bool walk(int i) const { return i >= 0 && i < count() && c_[size_t(i)].walk_now; }
    // ... for one half of a refuge crossing (half 0: the side the walk's direction leaves from - approach 1 drives
    // there; half 1: approach 0's). A crossing without an island: both halves as walk().
    bool walk_half(int i, int h) const { return i >= 0 && i < count() && h >= 0 && h < 2 && c_[size_t(i)].walk_h[h]; }
    // For a log: a line per crossing that was used since the last call.
    std::string report(float seconds);
    struct Stat { int walked = 0, yielded = 0, stuck = 0; float longest_walker = 0.0f, longest_car = 0.0f; };
    Stat stat(int i) const { return c_[size_t(i)].st; }

   private:
    struct Wait { uint32_t id; float age, t; int side; };      // side: the half he steps into (0: the one by the walk's back kerb)
    struct C {
        CrossingDef d;
        glm::vec2 road{0.0f, 1.0f};
        CxFair fair[2];            // (a refuge: one a half; else [0])
        bool  hold[2] = { false, false }, safe[2] = { true, true };
        bool  walk_h[2] = { false, false };      // (a refuge: may somebody step into that half now; else both as walk_now)
        bool  walk_now = false, siren = false, veh_on = false, signal_green = true;
        float veh_on_t = 0.0f, on_t = 0.0f, car_wait[2] = { 0.0f, 0.0f };
        int   on = 0;
        bool  said_stuck = false, said_walker = false;
        std::vector<Wait> waits;
        std::vector<Wait> grants;  // (who was let off the kerb in the last seconds)
        Stat st;
        int  rep_walked = 0, rep_yield = 0;
    };
    std::vector<C> c_;
    std::vector<CrossingBar> bars_;
    std::string log_;

   public:
    std::string take_log() { std::string s; s.swap(log_); return s; }
};

}  // namespace vibe::npc
