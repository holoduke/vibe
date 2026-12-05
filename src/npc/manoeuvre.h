#pragma once
// THE MANOEUVRE PLANNER (2026-12-03, the owner: "ai of cars when they are stuck can be better ... make sure
// cars can reverse and correct and plan alternative routes. also maybe make a uturn in some cases ... make
// sure it uses real physical attributes of the car. no ghosting or teleporting").
//
// Until now a vehicle got round what stood in its way by a SIDEWAYS DISTANCE from its lane's line
// (npc/hazard.h pass_round) and turned round by a fixed drill (npc/turn_round.h). Both fail where the lane
// bends (a car that turns off the highway exactly where the hole is), where something else stands in the
// strip, and where the vehicle is no longer on its line. This file is the general answer, ONE planner for
// every system that drives a vehicle (the commuters, the traffic, the police, the lorries, the ambulances):
//
//   THE GROUND   PlanGrid: a square of ground round the vehicle, cells of 0.4 m, each a SURFACE (asphalt <
//                verge < grass < rough < no-go) and, after finish(), how far it is from the nearest no-go
//                cell. The caller paints it: the surface from its roads and the land (fill), what stands
//                (block_box / block_disc: vehicles that stand, wrecks, holes, walls, trees, water, people).
//   THE VEHICLE  CarGeom: wheelbase and the most the wheels turn - so its tightest circle - and its outline.
//   THE PLAN     PlanSearch: hybrid A* over (place, heading, gear). A step is an arc or a straight of 0.9 m,
//                forward or BACKWARD, never tighter than the vehicle's circle; the outline (a row of circles
//                along the body) is tried against the distance field at every step. Backing costs more than
//                driving, a change of gear costs a few metres, grass costs more than asphalt: so a plan is
//                the way a driver would take, and where there is no room to swing out it backs up first, and
//                a turn in the road comes out in three moves. Near the goal an exact arc-straight-arc joins
//                the goal's pose. Guided by the distance round the obstacles (a flood from the goal) and by
//                the heading still to be turned. The search is a thing that is STEPPED: so many nodes a call.
//   THE BUDGET   Manoeuvre: every system asks here; each tick so many nodes are searched for the plans that
//                wait, in turn - counted in NODES, not in milliseconds, so the same world gives the same
//                plans on every machine (the server module's rule). A plan that a vehicle has DRIVEN to its
//                end is kept for the place it led round (prove / proven): the queue behind it takes the same
//                way without searching again.
//   THE DRIVE    ManFollow / man_step: each step, which way to steer, which gear, how fast - for the caller's
//                own bicycle model (as turn_step is): pure pursuit of the plan from the rear axle, stopped
//                at every change of gear, slow by the curve and the surface. The caller moves the vehicle and
//                THE GUARD (npc/vehicle_space.h) keeps the last word: a refused move is told here as
//                `blocked`; refused for 3 s, the plan is given up (`failed`) and the caller asks again from
//                where it stands. Nothing here moves anything: no sliding, no turning on the spot.
//
// Pure numbers, no engine: tests/test_manoeuvre.cpp ([plan]).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <queue>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "npc/jam_ladder.h"

#include "npc/traffic_centre.h"

namespace vibe::npc {

class VehicleSpace;
struct VBox;

struct CarGeom {
    float wheelbase = 2.7f, max_steer = 0.60f;       // m, rad (the wheels' most)
    float hl = 2.28f, hw = 0.94f;                    // half its outline (the body the guard knows: kVsBodyL/W of its kind's)
    float min_radius() const { return wheelbase / std::tan(max_steer); }      // of the rear axle's middle
};

// Where a vehicle is: its MIDDLE on the ground (x, z) and its heading as a View's (forward = (sin yaw, -cos yaw)).
struct CarPose { glm::vec2 p{0.0f}; float yaw = 0.0f; };

// A cell's surface is what a metre of it costs, in sixteenths (16 = asphalt). 255: nobody drives there.
constexpr uint8_t kSurfRoad = 16, kSurfVerge = 24, kSurfGrass = 40, kSurfRough = 80, kSurfNoGo = 255;

class PlanGrid {
public:
    // A square `half` metres each way round `centre`, all asphalt.
    void reset(glm::vec2 centre, float half, float cell = 0.4f, uint8_t all = kSurfRoad);
    // The surface of every cell from the caller (asked once per `every` x `every` cells: the land does not change in a metre).
    void fill(const std::function<uint8_t(glm::vec2)>& surface, int every = 2);
    // A road laid on it: every cell within r of c is `surface` at most (the caller lays its lanes point by point:
    // asphalt, round it the verge, round that the grass it may take to).
    void lay_disc(glm::vec2 c, float r, uint8_t surface);
    // What stands: no-go. (`margin`: metres more all round.)
    void block_box(glm::vec2 c, float yaw, float hl, float hw, float margin = 0.0f);
    void block_disc(glm::vec2 c, float r);
    // A stretch of ground that costs more (never makes a no-go cell drivable, never makes a cell cheaper).
    void cost_disc(glm::vec2 c, float r, uint8_t surface);
    void cost_box(glm::vec2 c, float yaw, float hl, float hw, uint8_t surface);
    // Where the vehicle itself stands is never no-go (it is there): rough at worst - a car in a hole drives out of it.
    // (2026-12-05) Except where another vehicle stands (block_space; not people, not holes): touching, or in it, the
    // vehicle starts in no-go and the search takes only moves that leave it less deep (PlanSearch start_room_) - the
    // way the guard lets it go. Hollowed, the other's corner was not on the square: two commuters in the forest jam,
    // corner to corner, were planned straight into each other and refused by the guard 96 times in a row.
    void free_box(glm::vec2 c, float yaw, float hl, float hw);
    // Every vehicle and everybody on foot of the one space inside the square: what stands (parked, a hole, slower than
    // `still` m/s) is no-go; what moves is left to the driving (the look ahead and the guard). `self`: not stamped.
    void block_space(const VehicleSpace& space, uint32_t self, float y, float still = 0.5f);
    // The distance field. Call after the last block / before the first query.
    void finish();

    bool  inside(glm::vec2 p) const;
    uint8_t surface(glm::vec2 p) const;              // (outside: no-go)
    float clearance(glm::vec2 p) const;              // metres to the nearest no-go cell's middle (outside: 0)
    // (2026-12-05) THE DEPTH as painted before free_box: metres to the nearest no-go cell outside what stands, MINUS the
    // metres to the nearest free cell inside it - where a vehicle stands in a hole's or a wreck's no-go, how deep in.
    // free_box hollows a pocket round the vehicle (clearance there says nothing about which way is out); this does not.
    float depth(glm::vec2 p) const;
    // Is the whole outline of `car` at `at` clear of every no-go cell (and inside the square)?
    bool  free(const CarPose& at, const CarGeom& car, float margin = 0.0f) const;
    glm::vec2 centre() const { return org_ + glm::vec2(float(n_) * cell_ * 0.5f); }
    float half() const { return float(n_) * cell_ * 0.5f; }
    float cell() const { return cell_; }
    int   n() const { return n_; }
    const std::vector<uint8_t>& cells() const { return surf_; }
    glm::vec2 cell_at(int x, int z) const { return org_ + glm::vec2(float(x) + 0.5f, float(z) + 0.5f) * cell_; }
    uint8_t cell(int x, int z) const { return surf_[size_t(z) * size_t(n_) + size_t(x)]; }
    void set_cell(int x, int z, uint8_t s) { surf_[size_t(z) * size_t(n_) + size_t(x)] = s; done_ = false; }
    const std::vector<float>& field() const { return dist_; }

private:
    int idx(glm::vec2 p) const;
    glm::vec2 org_{0.0f}; float cell_ = 0.4f; int n_ = 0;
    std::vector<uint8_t> surf_;
    std::vector<float> dist_;
    std::vector<float> sdist_;                       // (depth: signed, the pockets free_box made counted as no-go)
    std::vector<int> freed_;                         // (the cells free_box made drivable)
    std::vector<uint8_t> held_;                      // (2026-12-05: cells another vehicle stands on - block_space; free_box leaves them)
    bool holding_ = false;                           // (block_space is stamping: block_box / block_disc mark held_)
    bool done_ = false;
};

// THE LAND as the caller's world knows it (the game: vk_engine/security_world.cpp plan_land): what stands on it,
// how high the ground is, where the water is. paint_land lays it into a square whose roads are already laid:
// what stands is no-go; off the asphalt, ground steeper than a car climbs (0.45) is no-go and ground steeper than
// it likes (0.22) is rough; under the water's level is no-go.
struct LandBox { glm::vec2 c{0.0f}; float yaw = 0.0f, hl = 0.5f, hw = 0.5f; };
struct PlanLand {
    std::function<void(glm::vec3 centre, float half, std::vector<LandBox>& out)> boxes;      // walls, trunks, rocks, rails in the square
    std::function<bool(glm::vec3 p, float r)> solid;       // (without `boxes`: asked every 2 m off the asphalt)
    std::function<float(float x, float z)> ground;         // (null: level ground)
    float water_y = -1e9f;
};
void paint_land(PlanGrid& G, const PlanLand& L, float y);

struct PlanRequest {
    CarGeom car;
    CarPose start, goal;
    bool  reverse_ok = true;           // it may back (false: forward only - a trailer, a plan for a far car)
    bool  end_any_gear = false;        // it may ARRIVE backing (backing to a junction); else it arrives driving forward
    float tol_pos = 0.5f, tol_yaw = 0.2f;
    int   max_nodes = 24000;           // given up beyond (no way, or none worth looking for)
    // FURTHER GOALS (2026-12-04, the owner: "then stop, back up a little and continue - that was not needed"): poses
    // further along the same way. Traced: the first free pose beyond a hole lies too close behind it for the car's
    // circle to swing back onto its line in one sweep - the search honoured the pose with a 0.9 m step backward.
    // The exact arc-straight-arc may end at any of these instead (the goal first, then these in order).
    CarPose alt[3]; int n_alt = 0;
};

struct PlanPt {
    glm::vec2 rear{0.0f};              // the rear axle's middle (what follows the plan)
    glm::vec2 mid{0.0f};               // the vehicle's middle there
    float yaw = 0.0f;
    float kappa = 0.0f;                // 1/m, + = to the right
    float s = 0.0f;                    // metres along the plan
    bool  rev = false;                 // this stretch is driven backward
    uint8_t surface = kSurfRoad;
};

struct Plan {
    bool ok = false;
    std::vector<PlanPt> pts;           // every 0.3 m; a change of gear is where `rev` changes
    float length = 0.0f, backed = 0.0f;
    int   cusps = 0;                   // changes of gear
    int   expanded = 0;                // nodes it took
    CarGeom car; CarPose goal;         // (goal: the pose it ends at - the request's, or one of its further ones)
    int   goal_i = 0;                  // 0 the request's goal, 1.. its alt[goal_i - 1]
    std::shared_ptr<const PlanGrid> grid;      // the square it was planned on (Manoeuvre's plans: for the re-assessment while it is driven)
    double ms = 0.0;                   // (measured, for the log: never decides anything)
};

class PlanSearch {
public:
    void begin(std::shared_ptr<const PlanGrid> grid, const PlanRequest& rq);
    // Up to `nodes` more nodes. True: finished (plan().ok says whether there is a way).
    bool step(int nodes);
    bool done() const { return done_; }
    const Plan& plan() const { return plan_; }
    int  expanded() const { return expanded_; }
    const std::shared_ptr<const PlanGrid>& grid() const { return grid_; }

private:
    struct Node { float x, z, phi, g; int parent; float kappa, d; bool rev; bool closed; };
    int  key(float x, float z, float phi, bool rev) const;
    float h(float x, float z, float phi) const;
    bool free_at(float x, float z, float phi) const;
    void flood();
    bool shot(int from);
    void finish_plan(int last, const std::vector<std::pair<float, float>>& tail);
    std::shared_ptr<const PlanGrid> grid_;
    PlanRequest rq_;
    float kmax_ = 0.22f, gx_ = 0.0f, gz_ = 0.0f, gphi_ = 0.0f;       // (the goal's REAR axle, math heading)
    float ax_[4] = {}, az_[4] = {}, aphi_[4] = {}; int ng_ = 1;      // (every goal the exact way may end at: [0] the goal)
    float circ_r_ = 1.1f; std::vector<float> circ_o_;
    float start_room_ = 0.0f, start_deep_ = 0.0f;          // (the room its outline has where it begins: < 0 it begins touching - step's "getting free")
    int   nb_ = 0; float bin_ = 0.6f;
    std::vector<int32_t> slot_;
    std::vector<Node> nodes_;
    std::priority_queue<std::pair<float, int>, std::vector<std::pair<float, int>>, std::greater<std::pair<float, int>>> open_;
    std::vector<float> h2d_; int hn_ = 0; float hcell_ = 0.8f;
    Plan plan_;
    bool done_ = true;
    int  expanded_ = 0;
};

// The whole search at once (tests, tools).
Plan plan_now(const PlanGrid& grid, const PlanRequest& rq);

// ---------------------------------------------------------------- the budget, the queue, the proven ways
class Manoeuvre {
public:
    enum class St : uint8_t { Wait, Done, Failed, Unknown };
    // How much is searched a tick (all plans together), and how many squares of ground may be painted a tick.
    void set_budget(int nodes_per_tick, int grids_per_tick = 1) { nodes_tick_ = nodes_per_tick; grids_tick_ = grids_per_tick; }
    // May the caller paint a square this tick? (Painting asks the land cell by cell: it is the dear part.)
    bool may_build();
    bool can_build() const { return grids_left_ > 0; }
    void painted(double ms) { st_.paint_ms += ms; st_.worst_paint_ms = std::max(st_.worst_paint_ms, ms); }      // (the caller's measure of its painting: for the report)
    int  ask(std::shared_ptr<const PlanGrid> grid, const PlanRequest& rq);
    // Done / Failed: `out` is the plan (Failed: null) and the ticket is forgotten.
    St   poll(int ticket, std::shared_ptr<const Plan>& out);
    void cancel(int ticket);
    void tick();

    // THE PROVEN WAY round a place (key: the caller's - the place and where the way leads): kept when a vehicle has
    // driven it to its end. Another vehicle that stands on its first stretch (within 0.9 m, 0.3 rad, no wider and no
    // longer than the one that drove it by more than a hand) takes it from there: `join` is the point it begins at.
    void prove(uint64_t key, std::shared_ptr<const Plan> plan);
    std::shared_ptr<const Plan> proven(uint64_t key, const CarPose& me, const CarGeom& car, int* join = nullptr);
    void forget(uint64_t key);
    // NO WAY round a place is remembered too (for `ticks`): the next in the queue does not search the same square again.
    void no_way(uint64_t key, int ticks = 600) { if (key) none_[key] = ticks; }
    bool known_none(uint64_t key) const { return key && none_.count(key) != 0; }

    struct Stats { int asked = 0, found = 0, failed = 0, reused = 0, waiting = 0, grids = 0; long long nodes = 0; double ms = 0.0, worst_plan_ms = 0.0, worst_tick_ms = 0.0; int most_waiting = 0; double paint_ms = 0.0, worst_paint_ms = 0.0; };
    const Stats& stats() const { return st_; }
    std::string report() const;        // one line: plans, nodes, ms a plan, the worst tick
    void set_log(bool on) { log_on_ = on; }
    std::string take_log() { std::string s; s.swap(log_); return s; }
    void say(const std::string& line) { if (log_on_) { log_ += line; log_ += '\n'; } }
    bool logging() const { return log_on_; }
    // The plans vehicles drive now, for a picture (the caller's: put when a plan begins, dropped when it ends).
    // (`claim`: THE WAY IS ITS OWN WHILE IT DRIVES IT - a way round that goes over the other lane puts a bar across
    //  that lane 7 m beyond where the way ends (in the one space, under no system, as a red light's bar is): whoever
    //  comes the other way waits there, as at a contraflow, instead of driving up nose to nose with the car on its
    //  way round. Taken away with the plan (show(vehicle, nullptr)), and after 45 s whatever happens.)
    void show(uint32_t vehicle, std::shared_ptr<const Plan> plan, bool claim = false);
    void set_space(VehicleSpace* space);      // (and gives the space the passages: VehicleSpace::set_passages)
    // The land every system's squares are painted with (given once by the host: World::set_land).
    void set_land(const PlanLand& land) { land_ = land; }
    const PlanLand& land() const { return land_; }
    bool driving(uint32_t vehicle) const { return shown_.count(vehicle) != 0; }
    // THE PASSAGES AT BLOCKAGES (npc/traffic_centre.h TcPassages): who may set out round what stands, in turn - the one
    // instance every system asks (the planner is the one thing they all have). Ticked with the planner.
    TcPassages& passages() { return pass_; }
    const TcPassages& passages() const { return pass_; }
    // THE TURN TOKENS (npc/jam_ladder.h, 2026-12-05): one vehicle of any system turns or backs out at a time within 30 m;
    // asked with now(), held every step while it turns.
    JamTokens& turns() { return turns_; }
    int now() const { return now_; }
    // SOMEBODY GOT ROUND HERE (round 5): every system that drives a way round something to its end says so; a road
    // is not closed - by anybody - where somebody got round in the last minute (ticks since: 1<<30 when nobody did).
    // (2026-12-05, the jam at the interchange: `at` is WHAT was gone round - the hole, the wreck -, `dir` the way the
    //  vehicle drove past it (zero: not known). A lane is reopened only by somebody who got round the same thing in its
    //  own direction: a car that went round something else 50 m off, or round the same hole in the other lane, said
    //  "the road is open" every minute and the closed ramp let new trips in again and again - the queue never drained.)
    void note_round(glm::vec2 at, glm::vec2 dir = glm::vec2(0.0f)) { rounds_.push_back({ at, now_, dir }); if (rounds_.size() > 64) rounds_.erase(rounds_.begin()); }
    int  since_round(glm::vec2 at, float r, glm::vec2 dir = glm::vec2(0.0f)) const { return rounds_since(rounds_, now_, at, r, dir); }
    struct Round { glm::vec2 p; int tick; glm::vec2 dir; };
    // (the rule itself, pure: the ticks since the last round within r of `at` that went the way `dir` runs - both
    //  directions known and more than 60 degrees apart: not the same lane)
    static int rounds_since(const std::vector<Round>& rs, int now, glm::vec2 at, float r, glm::vec2 dir) {
        int best = 1 << 30;
        for (const Round& q : rs) {
            if (glm::distance(q.p, at) >= r) continue;
            if (glm::dot(dir, dir) > 1e-4f && glm::dot(q.dir, q.dir) > 1e-4f && glm::dot(glm::normalize(dir), glm::normalize(q.dir)) < 0.5f) continue;
            best = std::min(best, now - q.tick);
        }
        return best;
    }
    const std::unordered_map<uint32_t, std::shared_ptr<const Plan>>& shown() const { return shown_; }

private:
    struct Job { int ticket; PlanSearch search; double ms = 0.0; };
    struct Proven { std::shared_ptr<const Plan> plan; int age = 0; };
    std::vector<std::unique_ptr<Job>> jobs_;
    std::unordered_map<int, std::shared_ptr<const Plan>> ready_;      // (null: failed)
    std::unordered_map<uint64_t, Proven> proven_;
    std::unordered_map<uint64_t, int> none_;
    std::unordered_map<uint32_t, std::shared_ptr<const Plan>> shown_;
    VehicleSpace* space_ = nullptr;
    PlanLand land_;
    TcPassages pass_;
    JamTokens turns_;
    std::vector<Round> rounds_; int now_ = 0;
    std::unordered_map<uint32_t, int> claims_;      // (vehicle -> ticks its bar has stood)
    int next_ = 1, nodes_tick_ = 1500, grids_tick_ = 1, grids_left_ = 1;
    size_t turn_ = 0;
    Stats st_;
    bool log_on_ = false; std::string log_;
};

// ---------------------------------------------------------------- driving a plan
struct ManFollow {
    std::shared_ptr<const Plan> plan;
    int   i = 0;                 // the plan's point nearest the rear axle, in the stretch it drives
    float pause = 0.0f;          // seconds yet standing at a change of gear
    float stuck = 0.0f;          // seconds the guard has refused it
    bool  on = false;
    void begin(std::shared_ptr<const Plan> p, int from = 0) { plan = std::move(p); i = from; pause = 0.0f; stuck = 0.0f; on = plan && plan->ok && !plan->pts.empty(); }
    void end() { on = false; plan.reset(); }
};

struct ManCmd {
    float steer = 0.0f;          // the wheel's angle asked for (+ = to the right)
    float v = 0.0f;              // m/s wanted (never negative; `reverse` says which way)
    bool  reverse = false;
    bool  done = false;          // at the plan's end
    bool  failed = false;        // refused too long, or off the plan: ask again
    bool  braking = false;       // slowing or standing at a change of gear (brake lights)
};

// One step. `mid`, `yaw`: where the vehicle is; `v`: its speed now (m/s, >= 0); `blocked`: the guard refused its last move.
ManCmd man_step(ManFollow& F, glm::vec2 mid, float yaw, float v, const CarGeom& car, bool blocked, float dt);
// Where the vehicle's middle is `d` metres on along the stretch it drives now (false: past that stretch's end).
bool man_ahead(const ManFollow& F, float d, glm::vec2& mid, float& yaw);
// THE LOOK ALONG THE PLAN, the same for every system that drives one (2026-12-03, round 4: people first). In the gear
// it drives - backing, it looks BEHIND, along the way it backs. What it finds:
//  - a vehicle on the way ahead: followed, stopped for 0.6 m short (cap);
//  - SOMEBODY ON FOOT on the way: stopped for 1.6 m short; somebody beside it who WALKS TOWARD the way and would be
//    on it within two seconds: stopped for now (cap 0); anybody on foot within 6 m: walking pace (1.4 m/s);
//  - held_still: what it stopped for stands (the plan is made again round it after a few seconds: the caller).
struct ManLook { float cap = 1e9f; bool held_still = false, person = false; uint32_t key = 0; };
ManLook man_look(const VehicleSpace& space, const VBox& me, const ManFollow& F, float v);

// PEOPLE FIRST FOR A VEHICLE THAT ONLY DRIVES (round 5: one rule for every system - commuters, highway traffic,
// lorries, buses, police not on a call). `fwd`: the way it moves, `v` its speed. The speed it may have now:
//  - anybody on foot within 4 m of its line ahead: a brisk walk (2 m/s) from 8 m before him when he is within
//    1.2 m of its flank (4 m/s more for every metre further off), and before that no faster than normal braking
//    (3 m/s2) gets it down to that - a car on the highway lifts off before somebody on the verge;
//  - one who WALKS onto its strip (now, or by the time it gets to him - two to six seconds at his pace): it stops 7 m before him, braking in
//    good time (3.5 m/s2 from as far as it sees him);
//  - one who STANDS at its side is passed at a walk (1.2 m/s) - he waits for the car as it would for him.
// 1e9: nobody near. The guard and each system's own look along its path stay what they were.
float people_cap(const VehicleSpace& space, const VBox& me, glm::vec2 fwd, float v);
// ... as every system calls it, each step: looked at five times a second (`look`, `cap`: the vehicle's own). And NOT
// FOR GOOD: people who would walk across but cannot (a car in THEIR way) and a car stopped for them stood for good
// in a car park's mouth - stopped by this rule for 8 s (`held`) it creeps (0.6 m/s): the guard lets it roll only
// where its outline touches nobody, and at that pace nobody is struck.
float people_step(float& look, float& cap, float& held, const VehicleSpace& space, const VBox& me, glm::vec2 fwd, float v, float dt);
// Metres left to the plan's end.
float man_left(const ManFollow& F);

// THE DIRECT WAY: forward only - arc, straight, arc on the car's planning circle - from one pose to another, clear of
// everything on the square. False: there is none. (A few hundred look-ups: what the re-assessment costs.)
bool plan_direct(const std::shared_ptr<const PlanGrid>& grid, const CarGeom& car, const CarPose& from, const CarPose& to, Plan& out);
// Is there a change of gear (a stretch driven backward) in what is left of the plan it drives?
bool man_cusp_ahead(const ManFollow& F);
// THE RE-ASSESSMENT WHILE A PLAN IS DRIVEN (2026-12-04, the owner: "assess the situation more often"). A plan is made
// for the moment it was asked in. Every few tenths of a second the vehicle that drives one with a stop and a move
// backward still to come looks again: is there a DIRECT way from where it is now to the plan's end - on the plan's
// own square, or on a `fresh` one the caller has just painted (what stood there may have gone) - and does the caller
// find it clear of everything that is there now (`clear`: its sweep through the one space)? Then the rest of the
// plan is that way: it carries on forward instead of finishing a stale stop-and-back-up. True: the plan was changed
// (F.plan is the new one - the caller shows it). Never while it rolls backward (it stops first: the next look).
bool man_reassess(ManFollow& F, glm::vec2 mid, float yaw, float v, const std::function<bool(const Plan&)>& clear, const std::shared_ptr<const PlanGrid>& fresh = nullptr);

// ---------------------------------------------------------------- why a vehicle stands
// A vehicle that makes no way: WHY, and what it should do about it (one decision for every system).
enum class StuckWhy : uint8_t { Moving, Waiting, QueueAhead, BlockedAhead, BoxedIn, OffPath, Wedged, InHole };
enum class StuckDo : uint8_t { Nothing, Wait, PlanRound, BackAndCorrect, TurnRound };
struct StuckIn {
    float stood = 0.0f;              // seconds it has made no way where it should drive
    bool  waits_by_rule = false;     // a red light, a boom, a place where it gives way: legitimately
    bool  ahead = false;             // something on its way holds it
    bool  ahead_for_good = false;    // ... that will not move (a wreck, a hole, a body)
    bool  ahead_moved = false;       // ... a queue that moved within the last seconds
    bool  behind = false;            // something close behind it
    float guard_s = 0.0f;            // seconds the guard has refused its moves
    float off_path = 0.0f;           // metres from where its way runs
    bool  in_hole = false;           // it stands in a hole
    bool  closed_ahead = false;      // the road is known to be closed ahead
};
struct StuckOut { StuckWhy why = StuckWhy::Moving; StuckDo act = StuckDo::Nothing; };
StuckOut stuck_decide(const StuckIn& in);
const char* stuck_name(StuckWhy w);

}  // namespace vibe::npc
