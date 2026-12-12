// THE COMMUTERS: see commute.h.
#include "npc/commute.h"
#include "npc/crossing.h"
#include "npc/brain.h"
#include "npc/cost.h"
#include "npc/turn_round.h"
#include "npc/hazard.h"
#include "npc/manoeuvre.h"
#include "npc/way_choice.h"
#include "npc/queue_reroute.h"
#include "npc/tow_rule.h"
#include "npc/traffic_centre.h"
#include "npc/car_kinds.h"
#include "npc/car_slide.h"
#include "npc/vehicle_space.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <queue>
#include <sstream>
#include <unordered_map>

namespace vibe::npc {
namespace {

constexpr float kPi = 3.14159265f;
float wrap_pi(float a) { while (a > kPi) a -= 2.0f * kPi; while (a < -kPi) a += 2.0f * kPi; return a; }
float yaw_of(glm::vec2 d) { return std::atan2(d.x, -d.y); }
glm::vec2 fwd_of(float yaw) { return glm::vec2(std::sin(yaw), -std::cos(yaw)); }
glm::vec2 xz(glm::vec3 p) { return glm::vec2(p.x, p.z); }
float sstep(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

struct Rng {
    uint32_t s = 1;
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float uni() { return float(next() >> 8) * (1.0f / 16777216.0f); }
    float range(float a, float b) { return a + (b - a) * uni(); }
    int   pick(int n) { return n <= 0 ? 0 : int(next() % uint32_t(n)); }
};

// (kNear, 400 m - "within this of a player a car is driven as a car" - went on 2026-12-04: the brain decides, npc/brain.h)
constexpr float kStepPts = 3.0f;       // the lanes' points
constexpr float kAttach = 9.0f;        // a lane that begins / ends within this of another lane (running its way) leaves / joins it
constexpr float kBlend = 35.0f;        // ... and a lane change there is blended over this
constexpr float kOnLane = 1.5f;        // a lane that BEGINS within this of another's middle begins ON it: no lane change is laid (build, pass 1)
constexpr float kConflict = 2.2f;      // two lanes closer than this (and within 2.5 m in height) meet there
constexpr float kGapT = 3.0f;          // seconds a gap in the traffic must have to be taken
constexpr float kWatch = 160.0f;       // nothing appears at a garage or goes into it while a player is this near
constexpr float kPutAway = 400.0f;     // a car is never PUT back on its way (off it after a blow) while a player is this near
constexpr float kWheelbase = 2.7f, kMaxSteer = 0.60f, kSteerRate = 1.5f;
constexpr float kAccel = 1.8f, kBrake = 3.2f, kSide = 2.4f, kPlanBrake = 2.0f;
constexpr float kParkV = 2.0f;         // into a bay, out of it

// ---------------------------------------------------------------- lanes
struct Lane {
    std::string name;
    std::vector<glm::vec3> p;
    std::vector<float> u;
    float len = 0.0f;
    float v_max = 14.0f;
    bool minor = false, attach = true, ring = false;
    int rank = 0;                       // (among minor lanes that cross: the higher gives way, the lower does not - npc.h CommuteLane::rank)
    int cdir = 0;                       // the course: +1 / -1 (increasing / decreasing road s), else 0
    std::vector<float> cs;              // ... and the road's s at each point
    int start_parent = -1, end_target = -1;
    struct Conflict { int lane; float u_other, u_mine; float u_stop = -1.0f; };      // (u_stop: where it waits - stop_clear)
    std::vector<Conflict> conf;         // (minor lanes: where they meet or cross another lane, in order along this one)
    std::vector<float> cs_hint;         // (a lane that leaves or joins the course: the course's metres nearest each point within 15 m of it, else -1 - beside_course)
};

void finish(Lane& L) {
    L.u.assign(L.p.size(), 0.0f);
    for (size_t i = 1; i < L.p.size(); ++i) L.u[i] = L.u[i - 1] + glm::distance(xz(L.p[i]), xz(L.p[i - 1]));
    L.len = L.u.empty() ? 0.0f : L.u.back();
    if (L.ring && L.p.size() > 2) L.len += glm::distance(xz(L.p.back()), xz(L.p.front()));
}
float lwrap(const Lane& L, float u) {
    if (!L.ring) return std::clamp(u, 0.0f, L.len);
    u = std::fmod(u, L.len);
    return u < 0.0f ? u + L.len : u;
}
// The point u along a lane, its direction (x, z) and (course) the road's s there.
glm::vec3 lane_at(const Lane& L, float u, glm::vec2* dir = nullptr, float* cs = nullptr) {
    const size_t n = L.p.size();
    u = lwrap(L, u);
    size_t i = size_t(std::upper_bound(L.u.begin(), L.u.end(), u) - L.u.begin());
    size_t a, b; float ua, ub;
    if (i >= n) {
        if (L.ring) { a = n - 1; b = 0; ua = L.u[n - 1]; ub = L.len; }
        else { a = n - 2; b = n - 1; ua = L.u[a]; ub = L.u[b]; }
    } else { b = std::max<size_t>(i, 1); a = b - 1; ua = L.u[a]; ub = L.u[b]; }
    const float t = std::clamp((u - ua) / std::max(ub - ua, 1e-4f), 0.0f, 1.0f);
    if (dir) { const glm::vec2 d = xz(L.p[b]) - xz(L.p[a]); *dir = glm::dot(d, d) > 1e-8f ? glm::normalize(d) : glm::vec2(0.0f, -1.0f); }
    if (cs && !L.cs.empty()) {
        float s0 = L.cs[a], s1 = L.cs[b];
        // (the road's s wraps on a closed course)
        if (std::abs(s1 - s0) > 1000.0f) s1 = s0 + (L.cdir > 0 ? 1.0f : -1.0f) * (ub - ua);
        *cs = s0 + (s1 - s0) * t;
    }
    return glm::mix(L.p[a], L.p[b], t);
}
// The nearest point of a lane to q (plan): u, the distance.
struct Near { float u = 0.0f, d = 1e9f; };
Near lane_near(const Lane& L, glm::vec2 q) {
    Near r;
    const size_t n = L.p.size(), segs = L.ring ? n : n - 1;
    for (size_t i = 0; i < segs; ++i) {
        const size_t j = (i + 1) % n;
        const glm::vec2 a = xz(L.p[i]), ab = xz(L.p[j]) - a;
        const float t = std::clamp(glm::dot(q - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
        const float d = glm::length(q - (a + ab * t));
        if (d < r.d) { r.d = d; r.u = L.u[i] + t * glm::length(ab); }
    }
    return r;
}
std::vector<glm::vec3> resample(const std::vector<glm::vec3>& in, float step) {
    std::vector<glm::vec3> out;
    if (in.empty()) return out;
    out.push_back(in.front());
    float carry = 0.0f;
    for (size_t i = 1; i < in.size(); ++i) {
        const glm::vec3 a = in[i - 1], b = in[i];
        const float l = glm::distance(xz(a), xz(b));
        if (l < 1e-4f) continue;
        float d = step - carry;
        while (d < l) { out.push_back(glm::mix(a, b, d / l)); d += step; }
        carry = l - (d - step);
    }
    if (glm::distance(xz(out.back()), xz(in.back())) > 0.4f) out.push_back(in.back()); else out.back() = in.back();
    return out;
}
std::vector<glm::vec3> chaikin(std::vector<glm::vec3> p) {
    for (int pass = 0; pass < 2 && p.size() > 2; ++pass) {
        std::vector<glm::vec3> q; q.push_back(p.front());
        for (size_t i = 0; i + 1 < p.size(); ++i) { q.push_back(glm::mix(p[i], p[i + 1], 0.25f)); q.push_back(glm::mix(p[i], p[i + 1], 0.75f)); }
        q.push_back(p.back());
        p.swap(q);
    }
    return p;
}
// From a (running ta) to b (arriving tb): a cubic, points every `step` metres; the height eased between.
std::vector<glm::vec3> hermite(glm::vec3 a, glm::vec2 ta, glm::vec3 b, glm::vec2 tb, float step = 2.0f) {
    std::vector<glm::vec3> out;
    const float len = std::max(glm::distance(xz(a), xz(b)), 0.5f);
    const glm::vec2 m0 = glm::normalize(ta) * len, m1 = glm::normalize(tb) * len;
    const int n = std::max(3, int(len * 1.2f / step));
    for (int i = 0; i <= n; ++i) {
        const float x = float(i) / float(n), x2 = x * x, x3 = x2 * x;
        const glm::vec2 q = (2.0f * x3 - 3.0f * x2 + 1.0f) * xz(a) + (x3 - 2.0f * x2 + x) * m0 + (-2.0f * x3 + 3.0f * x2) * xz(b) + (x3 - x2) * m1;
        out.push_back(glm::vec3(q.x, glm::mix(a.y, b.y, x * x * (3.0f - 2.0f * x)), q.y));
    }
    return out;
}

// ---------------------------------------------------------------- paths
struct PathPt { glm::vec3 p; float s; float v; int lane; float lu; float cs; };
struct Event { float s_stop, s_conf; int lane; float u_other; };       // a place to give way: stop at s_stop until lane `lane` is clear at u_other
struct Path {
    std::vector<PathPt> pts;
    std::vector<Event> ev;
    float len = 0.0f;
    bool rev = false;                   // driven backwards (out of a bay)
    std::string route;                  // (logs)
};
size_t path_idx(const Path& P, float s) {
    size_t i = size_t(std::upper_bound(P.pts.begin(), P.pts.end(), s, [](float v, const PathPt& q) { return v < q.s; }) - P.pts.begin());
    return std::clamp<size_t>(i, 1, P.pts.size() - 1) - 1;
}
glm::vec3 path_at(const Path& P, float s, glm::vec2* dir = nullptr) {
    if (P.pts.size() < 2) { if (dir) *dir = glm::vec2(0.0f, -1.0f); return P.pts.empty() ? glm::vec3(0.0f) : P.pts[0].p; }
    s = std::clamp(s, 0.0f, P.len);
    const size_t i = path_idx(P, s);
    const PathPt& a = P.pts[i]; const PathPt& b = P.pts[i + 1];
    const float t = std::clamp((s - a.s) / std::max(b.s - a.s, 1e-4f), 0.0f, 1.0f);
    if (dir) { const glm::vec2 d = xz(b.p) - xz(a.p); *dir = glm::dot(d, d) > 1e-8f ? glm::normalize(d) : glm::vec2(0.0f, -1.0f); }
    return glm::mix(a.p, b.p, t);
}

enum Phase : uint8_t { Home, ToWork, Alight, WalkIn, Inside, WalkOut, Board, BackOut, ToHome, AtGarage };
const char* kPhaseName[] = { "home", "to-work", "alight", "walk-in", "inside", "walk-out", "board", "back-out", "to-home", "at-garage" };

struct Car {
    uint8_t look = 0, plook = 0;
    int slot = -1;                       // THE BRAIN (npc/brain.h): its slot there
    float far_hold = 0.0f;               // ... seconds it is not carried along FAR (something was on its way)
    bool stepped = false;                // ... it was stepped in this step of the world (what is shown of it: World "SHOWN OVER ITS OWN INTERVAL")
    int home = 0, bay = -1;
    int work = 0;                        // where it goes: 0 the tower, 1 the shopping centre (CommuteSetup::Bay::work)
    int bay2 = -1;                       // the bay it drives to after backing out of this one (reserved: the tower's, or its home's own)
    int park_bay = -1;                   // THE JAM LADDER's park rung in a car park: the free bay it was given (held until it is gone; ask_park)
    float square_t = 0.0f;               // (parked askew - something stood where squaring it up would put it: tried again now and then)
    float factor = 1.0f, gap_t = 1.4f;
    Phase phase = Home; float timer = 0.0f;
    bool present = false, dead = false, pdead = false;
    std::shared_ptr<Path> path, next;
    float s = 0.0f, v = 0.0f;
    glm::vec3 pos{0.0f}; float yaw = 0.0f; glm::vec3 rear{0.0f}; float steer = 0.0f; bool near_ = false;
    size_t ev = 0; bool committed = false; bool waiting = false;
    int give_lane = -1; float give_d = 0.0f, give_v = 0.0f; uint8_t give_who = 0;      // (the stuck log: the lane it last gave way on, and what it saw there - how far before the place, how fast; 1 a commuter, 2 the course's traffic, 3 another vehicle, 4 a siren)
    float stand = 0.0f, ghost = 0.0f, gone_t = 0.0f, yield_t = 0.0f;
    float yl = 0.0f;                     // metres right of its path: making way for a siren (step_drive); left (< 0): passing a wreck
    // PASSING WHAT STANDS FOR GOOD (step_drive): whether it is going round a wreck, how far over, where on its
    // path it is past it, and when it looks again
    float pass_yl = 0.0f, pass_end = 0.0f, pass_look = 0.0f; bool pass_hole = false;      // (pass_hole: round a hole, off the asphalt - npc/hazard.h)
    bool  passing = false;
    uint32_t gblock = 0;                 // what the guard last kept it from touching (the stuck log)
    // TURNING ROUND (step_drive, npc/turn_round.h): how long it has stood at something that stands for good with no way
    // round; the turn it is making, the strip it turns in, and the way it drives afterwards (planned before it turns)
    glm::vec3 prog_p{0.0f}; float prog_t = 0.0f;      // (out round a hole: where it last made way, and for how long it has made none)
    // THE QUEUE AT WHAT STANDS FOR GOOD (2026-12-03, second look): metres it still backs up to get room to swing out; how
    // often its way round failed; its look for "am I the last of a queue at a closed road", and how long it has been;
    // whether its turn has been told.
    float back_left = 0.0f, q_look = 0.0f, last_t = 0.0f; int pass_fail = 0; bool back_fail = false, turn_said = false, fail_said = false;
    uint8_t hole_why = 0; glm::vec3 hole_first{0.0f};      // (the stuck log: what its last look at a hole said, and who was before it)
    // BOXED IN AT A HOLE (step_drive): too near the hole to swing out and the queue behind it leaves no room to back -
    // the cars behind go round the hole from where THEY stand (it is no car to wait for), and it backs when they have gone
    bool boxed = false, round_said = false; glm::vec3 box_at{0.0f}; float box_hl = 0.0f, box_hw = 0.0f;
    // (THE QUEUE MAKES ROOM: asked by the car before it to back up - back_left - it then stays put a moment; how long the
    //  asker has been asking)
    bool back_asked = false; float back_hold = 0.0f, back_wait = 0.0f;
    bool at_hole = false;      // it stands at a hole, the head of its queue (the car behind keeps further back: room for it to back up)
    float block_t = 0.0f; bool turning = false, turn_rev = false, turn_blocked = false; float turn_adv = 0.0f;
    TurnRound turn; glm::vec2 turn_p{0.0f}, turn_d{0.0f, -1.0f}; float turn_half = 4.0f;
    std::shared_ptr<Path> turn_path; Phase turn_phase = Home; int turn_bay = -1;
    // A PLANNED MANOEUVRE (npc/manoeuvre.h; step_man): the plan it drives, the plan it waits for, what it is for (round
    // what stands, a turn in the road, back onto its way), where on its way (or on the way after the turn) it ends,
    // the proven way's key, when it asks next, how often it found no way
    ManFollow man; int man_ticket = 0; uint8_t man_kind = 0, man_again = 0; float man_goal_s = 0.0f; uint64_t man_key = 0;
    // (2026-12-04: where the further goals of the plan it asked lie on that way - the plan may end at one of them;
    //  when it looks again at the plan it drives (step_man: man_reassess), when it last painted a fresh square for
    //  that; the plan it asked for while still rolling up to the thing, which it joins when it gets to where the
    //  plan begins - look_round, "WITHOUT A STOP")
    float man_alt_s[3] = { 0.0f, 0.0f, 0.0f }; float man_re = 0.0f, man_fresh = 0.0f;
    std::shared_ptr<const Plan> man_pend; float man_pend_t = 0.0f; uint8_t trace_st = 255; bool man_roll = false;
    glm::vec2 knock{0.0f}; float knock_w = 0.0f, shaken = 0.0f; bool was_struck = false;      // (STRUCK: Commute::push)
    float knock_loose = 0.0f;            // (its brakes let go this long yet after a blow: npc/car_slide.h)
    bool own_none = false;                           // (it found no way round for ITSELF where the road is not closed: it may turn - note_block)
    float ppl_look = 0.0f, ppl_cap = 1e9f, ppl_held = 0.0f;           // (PEOPLE FIRST: step_drive)
    float re_look = 0.0f, early_cool = 0.0f, early_t = 0.0f; bool turn_early = false; int early_fail = 0; glm::vec3 early_at{0.0f};      // (A ROAD CLOSED FURTHER ON: step_drive)
    int trace_held = 0; float man_look = 0.0f, man_held = 0.0f; int man_fail = 0; bool man_rev = false, man_blocked = false, man_brake = false, man_said = false;
    float stuck_look = 0.0f; uint8_t stuck_said = 0;
    // THE JAM LADDER (npc/jam_ladder.h, 2026-12-05): when it looks next; seconds before it tries a rung that just failed
    // again (turn, back, park); it has just backed up to turn (the turn is tried at once); parked off the lane and left
    // on foot - the car stands there, parked, until nobody sees it
    float jl_look = 0.0f, jl_no_turn = 0.0f, jl_no_back = 0.0f, jl_no_park = 0.0f; bool jl_backed = false, abandoned = false, jl_room = false; uint8_t jl_said = 0; uint8_t jl_park_fail = 0, jl_park_try = 0;
    glm::vec3 still_p{0.0f}; float still_t = 0.0f;      // (where it last made two metres, and how long ago)
    // ANOTHER ROUTE OUT OF A LONG QUEUE (npc/queue_reroute.h, step_drive): seconds it has crawled, when it looks again, the
    // routes it took out of a queue on this trip, and the commuter it followed last step (-1: none - the queue's chain)
    float rr_slow = 0.0f, rr_cool = 0.0f; uint8_t rr_n = 0, rr_said = 0; int q_by = -1;
    float p_side = 0.0f;                 // on foot: metres right of his walk, going round a vehicle in his way (walk_on_clear)
    float backed = 0.0f;                 // metres it has backed up to let somebody on foot by (reset once it drives on)
    bool off_logged = false, wrong_logged = false; float wrong_t = 0.0f;
    // the driver on foot
    bool p_hidden = true, p_in_car = false;
    glm::vec3 p_pos{0.0f}; float p_yaw = 0.0f, p_v = 0.0f;
    Act act = Act::None; float act_t = 0.0f;
    std::vector<glm::vec3> walk; float walk_s = 0.0f, walk_len = 0.0f;
    float scared = 0.0f;                 // THE CROWD: seconds more it runs the walk (Commute::scare)
};

// The stretch of a lane a route takes: from a to b (on a closed lane b may be less than a: over its seam).
struct Seg { int lane; float a, b; };
struct Link { int la; float ua; int lb; float ub; };

}  // namespace

struct Commute::Impl {
    std::vector<Lane> lanes;
    std::vector<Link> links;
    CommuteSetup setup;
    float lane_off = 1.9f;
    bool ok = false;
    // the graph's nodes: every place a route may change lanes (and the lanes' ends)
    struct Node { int lane; float u; };
    std::vector<Node> nodes;
    std::vector<std::vector<int>> lane_nodes;            // per lane, its nodes by u
    std::vector<std::vector<std::pair<int, float>>> adj; // node -> (node, seconds)
    std::vector<Car> cars;
    std::vector<int> bay_user;
    int work_bays[4] = { 0, 0, 0, 0 };      // (per place to go: its usable bays)
    struct BayGeo { float u_in, u_out; glm::vec3 door; std::vector<glm::vec3> walk; int out = -1; };      // (out: the lane it backs out onto and leaves by - its aisle, or Bay::aisle_out)
    int out_lane(int b) const { return bay_geo[size_t(b)].out; }
    std::vector<BayGeo> bay_geo;
    Rng rng;
    Brain* brain = nullptr;               // THE BRAIN (npc/brain.h; the world's): every car's level of simulation, and where the players are and look
    std::vector<const VBox*> far_nb;      // (far_drive's look round: kept between steps)
    VehicleSpace* space = nullptr;        // (npc/vehicle_space.h: every vehicle's outline - the guard, sirens; null: none)
    bool settled = false;                 // (the first step in a space: what populate put on top of something goes home)
    uint32_t key_of(const Car& c) const { return vs_key(VSys::Commute, uint32_t(&c - cars.data())); }
    VBox box_of(const Car& c) const {
        const bool rev = (c.path && c.path->rev && !c.man.on && !c.turning) || (c.man.on && c.man_rev) || (c.turning && c.turn_rev);
        return vs_box(key_of(c), c.pos, c.yaw, kCarKind[car_kind(c.look)].half_l * kVsBodyL, kCarKind[car_kind(c.look)].half_w * kVsBodyW, rev ? -c.v : c.v,
                      (c.phase == ToWork || c.phase == ToHome || c.phase == BackOut) && !c.dead && !c.abandoned ? uint8_t(0) : kVsParked);
    }
    void publish(const Car& c) { if (!space) return; if (c.present && c.pos.y > -1000.0f) space->put(box_of(c)); else space->drop(key_of(c)); }
    std::ostringstream log;
    int plans_logged = 0, n_plans = 0, n_stuck = 0, n_off = 0, n_wrong = 0, n_trips = 0, n_fail = 0, n_turned = 0;
    // A ROAD CLOSED (2026-12-03, second look): a place on a lane where something stands for good and there is no way
    // round. Found by the head of the queue (stood kTurnAfter seconds, no strip free); from then on no NEW route passes
    // it (plan), and of the cars already queued only the LAST turns round - it has the room. Gone when the thing is.
    // (`soft`, round 6 - A BUSY PASSAGE: the way round a hole takes one car at a time and one direction at a time; when more
    //  than kBusyOn cars stand at it the lanes through it are closed TO NEW TRIPS ONLY - they route another way or wait at
    //  their bay, a car on its way takes another way at the next join if there is one - until the queue is down to
    //  kBusyOff. Nobody turns round for a soft block, it is not told to the other systems, and it is not "open again"
    //  because somebody got round. Found closed for good: it becomes a hard one.)
    struct Block { int lane = -1; float lu = 0.0f; glm::vec3 pos{0.0f}; glm::vec2 dir{0.0f}; bool soft = false; };
    static constexpr int kBusyOn = 8, kBusyOff = 3;
    int n_busy = 0;
    // (round 5: a place somebody found no way round - not closed yet: see note_block)
    struct Doubt { int lane = -1; float lu = 0.0f; glm::vec3 pos{0.0f}; glm::vec2 dir{0.0f}; float t0 = 0.0f, t_last = 0.0f; std::vector<int> cars; };
    std::vector<Doubt> doubts; float clock = 0.0f;
    std::vector<Block> blocks; float block_chk = 0.0f;
    // THE WAY ROUND A HOLE IS TAKEN IN TURN: one gate per hole. Cars of one direction go round in a file; when the
    // other direction waits for the same strip, after kHoleRun cars the first direction holds back until the others
    // have gone (or 8 s). `passed`: how many have gone round, for the log.
    struct HoleGate { float per_car = 8.0f; int passed_last = 0;      /* (seconds a car of the queue takes to get through, as measured: the choice further back) */
                      int ln[2] = { -1, -1 }; float lnu[2] = { 0.0f, 0.0f }; glm::vec2 lnd[2] = { glm::vec2(0.0f), glm::vec2(0.0f) }; bool busy = false; glm::vec3 p{0.0f}; glm::vec2 dir{0.0f, 1.0f}; int last = -1, run = 0; float hold[2] = { 0.0f, 0.0f }, want[2] = { 0.0f, 0.0f }; int passed = 0; float said = 0.0f; int most = 0; };
    std::vector<HoleGate> gates;
    static constexpr int kHoleRun = 4;
    TrafficCentre* centre = nullptr;
    Crossings* crossings = nullptr;
    HoleGate& gate_at(glm::vec3 p, glm::vec2 dir) {
        for (HoleGate& G : gates) if (glm::distance(xz(G.p), xz(p)) < 4.0f) return G;
        HoleGate G; G.p = p; G.dir = dir; gates.push_back(G);
        return gates.back();
    }
    double cost_ms = 0.0; int cost_n = 0;
    int n_carried = 0, n_ruled = 0;       // (THE BRAIN, since the last census: steps of a second a car was carried along its way - far_drive -, and steps it drove by the rules instead)
    float hours = 12.0f;
    bool ignore_tod = false;

    // ------------------------------------------------------------ THE GRAPH
    int add_link(int la, float ua, int lb, float ub) {
        for (const Link& l : links) if (l.la == la && l.lb == lb && std::abs(l.ua - ua) < 1.0f && std::abs(l.ub - ub) < 1.0f) return -1;
        links.push_back({ la, ua, lb, ub });
        return int(links.size()) - 1;
    }
    // The best lane to join for the end (at_start false) or the start of lane i: within kAttach, running its way.
    int find_join(int i, glm::vec2 q, glm::vec2 t, Near& best) const {
        int bj = -1; best = Near{};
        for (size_t j = 0; j < lanes.size(); ++j) {
            if (int(j) == i || lanes[j].p.size() < 2) continue;
            const Near n = lane_near(lanes[j], q);
            if (n.d > kAttach || n.d >= best.d) continue;
            glm::vec2 dj; lane_at(lanes[j], n.u, &dj);
            if (glm::dot(dj, t) < 0.8f) continue;
            best = n; bj = int(j);
        }
        return bj;
    }
    // WHERE A CAR WAITS TO CROSS A LANE (2026-12-07, traced at the airfield's mouth with VIBE_TRACE_CAR: a car waiting to
    // turn left across the southbound lane stood 5 m before the place the two lanes meet - already turned, its nose
    // over the middle of the road. A southbound car stopped against it - the guard - and stood in the place the turner
    // waited to see clear: both stood for good, and the northbound traffic behind the turner with them.) Where the way
    // CROSSES the other lane (more than 20 degrees between them there), it waits where its whole body - a car 4.8 m by
    // 2 m - is still kStopClear from that lane's middle: a vehicle up to 2.6 m wide drives by it with 0.5 m to spare.
    // Never nearer the place than 5 m (as before), never more than 14 m back (none there: the 5 m rule). A merge keeps the 5 m. -1: the 5 m rule.
    static constexpr float kStopClear = 1.8f;
    float stop_clear(const Lane& L, const Lane& O, float u_mine, float u_other) const {
        glm::vec2 tl, to; lane_at(L, u_mine, &tl); lane_at(O, u_other, &to);
        if (std::abs(glm::dot(tl, to)) > 0.94f) return -1.0f;
        std::vector<glm::vec2> op;      // (the other lane 40 m either way of the place, a point a metre)
        for (float d = -40.0f; d <= 40.0f; d += 1.0f) if (O.ring || (u_other + d >= 0.0f && u_other + d <= O.len)) op.push_back(xz(lane_at(O, u_other + d)));
        auto near_o = [&](glm::vec2 q) {
            float best = 1e9f;
            for (size_t i = 0; i + 1 < op.size(); ++i) {
                const glm::vec2 ab = op[i + 1] - op[i];
                const float t = std::clamp(glm::dot(q - op[i], ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
                best = std::min(best, glm::length(q - (op[i] + ab * t)));
            }
            return best;
        };
        for (float u = u_mine - 5.0f; u >= std::max(0.0f, u_mine - 14.0f); u -= 0.5f) {
            glm::vec2 t; const glm::vec2 p = xz(lane_at(L, u, &t)), n(-t.y, t.x);
            float dmin = 1e9f;
            for (float a : { -2.4f, 2.4f }) for (float b : { -1.0f, 1.0f }) dmin = std::min(dmin, near_o(p + t * a + n * b));
            if (dmin >= kStopClear) return u;
        }
        return -1.0f;      // (never clear within 14 m: the 5 m rule)
    }
    bool build(const CommuteSetup& s, const Road& road, float lane) {
        setup = s; lane_off = lane; lanes.clear(); links.clear();
        if (!road.at || road.length < 100.0f) return false;
        // the course, both ways
        for (int dir : { 1, -1 }) {
            Lane L; L.name = dir > 0 ? "course+" : "course-"; L.v_max = 21.0f; L.ring = true; L.attach = false; L.cdir = dir;
            const int n = int(road.length / kStepPts);
            for (int k = 0; k < n; ++k) {
                const float sv = dir > 0 ? float(k) * road.length / float(n) : road.length - float(k) * road.length / float(n);
                glm::vec3 c; glm::vec2 d;
                if (!road.at(std::fmod(sv, road.length), c, d)) return false;
                const glm::vec2 f = d * float(dir);
                L.p.push_back(c + glm::vec3(-f.y, 0.0f, f.x) * lane);
                L.cs.push_back(std::fmod(sv, road.length));
            }
            finish(L);
            lanes.push_back(std::move(L));
        }
        for (const CommuteLane& in : s.lanes) {
            Lane L; L.name = in.name; L.v_max = in.v_max; L.minor = in.minor; L.attach = in.attach; L.rank = in.rank;
            if (in.pts.size() >= 2) L.p = resample(chaikin(resample(in.pts, kStepPts)), kStepPts);
            finish(L);
            lanes.push_back(std::move(L));
        }
        // ---- the joins (pass 1: what joins what, and each joining lane's own ends blended onto it)
        struct Pending { int base, lane; bool at_start; };
        std::vector<Pending> pend;
        for (size_t i = 2; i < lanes.size(); ++i) {
            Lane& L = lanes[i];
            if (!L.attach || L.p.size() < 2) continue;
            const size_t n = L.p.size();
            const glm::vec2 te = glm::normalize(xz(L.p[n - 1]) - xz(L.p[n - 2]) + glm::vec2(1e-7f, 0.0f));
            Near nb; const int j = find_join(int(i), xz(L.p.back()), te, nb);
            if (j < 0) continue;
            const Lane& B = lanes[size_t(j)];
            if (!B.ring && nb.u >= B.len - 3.0f) continue;              // (an end beside an end: nothing)
            float uc = nb.u;
            if (!B.ring && nb.u <= 3.0f) uc = 0.0f;                     // (it runs on into that lane's beginning)
            else if (nb.d > 0.5f) uc = lwrap(B, nb.u + 8.0f);
            if (nb.d > 0.5f) {
                glm::vec2 tb; const glm::vec3 tgt = lane_at(B, uc, &tb);
                const float keep = L.len - std::min(kBlend, 0.5f * L.len);
                std::vector<glm::vec3> q;
                for (size_t k = 0; k < n && L.u[k] <= keep; ++k) q.push_back(L.p[k]);
                if (q.size() < 2) q.assign(L.p.begin(), L.p.begin() + 2);
                const glm::vec2 tq = glm::normalize(xz(q.back()) - xz(q[q.size() - 2]) + glm::vec2(1e-7f, 0.0f));
                const auto h = hermite(q.back(), tq, tgt, tb);
                q.insert(q.end(), h.begin() + 1, h.end());
                L.p = resample(q, kStepPts); finish(L);
            }
            L.end_target = j;
            pend.push_back({ j, int(i), false });
        }
        for (size_t i = 2; i < lanes.size(); ++i) {
            Lane& L = lanes[i];
            if (!L.attach || L.p.size() < 2) continue;
            const glm::vec2 ts = glm::normalize(xz(L.p[1]) - xz(L.p[0]) + glm::vec2(1e-7f, 0.0f));
            Near nb; const int j = find_join(int(i), xz(L.p.front()), ts, nb);
            if (j < 0) continue;
            const Lane& B = lanes[size_t(j)];
            if (!B.ring && nb.u <= 3.0f) continue;                      // (a beginning beside a beginning: nothing)
            bool from_end = !B.ring && nb.u >= B.len - 3.0f;
            if (from_end && B.end_target == int(i)) { L.start_parent = j; continue; }      // (that lane runs into this one already)
            // A LANE THAT BEGINS ON ANOTHER KEEPS ITS OWN SHAPE (2026-12-12, the shopping centre's `mall-aisle-e3-in`, traced:
            // it begins on the ring road where the ring's corner ends; smoothed, the ring's line lay a little over half a
            // metre from that point, so the aisle's lane was taken for a lane BESIDE the ring and its first 35 m - its own
            // turn through the opening and the straight past the first bays - were replaced by one long curve from the ring:
            // a diagonal over the row's bays, and every car that came met the first car parked in that row and stood, held
            // by the guard. A lane change is laid only for a lane that begins BESIDE another (more than kOnLane off its
            // middle: a slip lane is 3.9 m off). One that begins within it is that lane's own turn: its first point is laid
            // on the lane, the next half way, the rest is as it was given.
            const bool beside = nb.d > kOnLane;
            if (!from_end && !beside && nb.d > 0.5f && L.p.size() >= 3) {
                const glm::vec3 on = lane_at(B, nb.u);
                const glm::vec3 off(on.x - L.p[0].x, 0.0f, on.z - L.p[0].z);
                L.p[0] += off; L.p[1] += 0.5f * off; finish(L);
                log << "[commute] lane " << L.name << " begins " << nb.d << " m off the middle of " << B.name << ": its own turn, laid on it (no lane change)" << '\n';
            }
            float uc = from_end ? B.len : (beside ? lwrap(B, nb.u - 8.0f) : nb.u);
            if (beside) {
                glm::vec2 tb; const glm::vec3 src = lane_at(B, uc, &tb);
                const float skip = std::min(kBlend, 0.5f * L.len);
                glm::vec2 tl; const glm::vec3 to = lane_at(L, skip, &tl);
                std::vector<glm::vec3> q = hermite(src, tb, to, tl);
                for (size_t k = 0; k < L.p.size(); ++k) if (L.u[k] > skip + 0.5f) q.push_back(L.p[k]);
                L.p = resample(q, kStepPts); finish(L);
            }
            L.start_parent = j;
            pend.push_back({ j, int(i), true });
        }
        // ---- pass 2: where on the lane joined, now that every lane has its final shape
        for (const Pending& pd : pend) {
            const Lane& L = lanes[size_t(pd.lane)];
            const Lane& B = lanes[size_t(pd.base)];
            if (pd.at_start) {
                const bool from_end = !B.ring && B.end_target == pd.lane;
                const Near nb = lane_near(B, xz(L.p.front()));
                add_link(pd.base, from_end || (!B.ring && nb.u > B.len - 3.0f) ? B.len : nb.u, pd.lane, 0.0f);
            } else {
                const Near nb = lane_near(B, xz(L.p.back()));
                add_link(pd.lane, L.len, pd.base, (!B.ring && nb.u < 3.0f) ? 0.0f : nb.u);
            }
        }
        // (a lane that ran into another's beginning and that one's start: the link above made once)
        for (size_t i = 2; i < lanes.size(); ++i) {
            const Lane& L = lanes[i];
            if (L.end_target >= 0) continue;
            (void)L;
        }
        // ---- the conflicts of the lanes that give way
        {
            std::unordered_map<int64_t, std::vector<std::pair<int, int>>> pgrid;
            auto key = [](float x, float z) { return (int64_t(int32_t(std::floor(x / 8.0f))) << 32) ^ int64_t(uint32_t(int32_t(std::floor(z / 8.0f)))); };
            for (size_t j = 0; j < lanes.size(); ++j) for (size_t k = 0; k < lanes[j].p.size(); ++k) pgrid[key(lanes[j].p[k].x, lanes[j].p[k].z)].push_back({ int(j), int(k) });
            for (size_t i = 0; i < lanes.size(); ++i) {
                Lane& L = lanes[i];
                if (!L.minor) continue;
                // (a lane met again further on - a lane that leaves a road and joins it again, a road crossed twice - is
                //  another place to give way: a contact begins a new one 30 m after the last point within reach)
                std::unordered_map<int, float> last;
                for (size_t k = 0; k < L.p.size(); ++k) {
                    if (L.u[k] < 3.0f) continue;
                    const glm::vec3 q = L.p[k];
                    for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                        auto it = pgrid.find(key(q.x + float(dx) * 8.0f, q.z + float(dz) * 8.0f));
                        if (it == pgrid.end()) continue;
                        for (const auto& [j, m] : it->second) {
                            if (j == int(i)) continue;
                            const Lane& O = lanes[size_t(j)];
                            if (!commute_gives_way(L.minor, L.rank, O.minor, O.rank)) continue;      // (that one gives way to this one: one of two waits, never both)
                            if ((j == L.start_parent && L.u[k] < 40.0f) || O.start_parent == int(i) || O.end_target == int(i)) continue;
                            auto lt = last.find(j);
                            if (lt != last.end() && L.u[k] - lt->second < 1.0f) continue;      // (this point seen already, by another cell)
                            if (glm::distance(xz(O.p[size_t(m)]), xz(q)) > kConflict + kStepPts || std::abs(O.p[size_t(m)].y - q.y) > 2.5f) continue;
                            const Near nb = lane_near(O, xz(q));
                            if (nb.d > kConflict) continue;
                            const bool fresh = lt == last.end() || L.u[k] - lt->second > 30.0f;
                            last[j] = L.u[k];
                            if (fresh) L.conf.push_back({ j, nb.u, L.u[k] });
                        }
                    }
                }
                std::sort(L.conf.begin(), L.conf.end(), [](const Lane::Conflict& a, const Lane::Conflict& b) { return a.u_mine < b.u_mine; });
                for (Lane::Conflict& c : L.conf) c.u_stop = stop_clear(L, lanes[size_t(c.lane)], c.u_mine, c.u_other);
            }
        }
        // ---- the lanes that leave or join the course: where on the course each of their points lies (beside_course)
        for (size_t i = 2; i < lanes.size(); ++i) {
            Lane& L = lanes[i];
            L.cs_hint.clear();
            if (!(L.start_parent == 0 || L.start_parent == 1 || L.end_target == 0 || L.end_target == 1)) continue;
            L.cs_hint.assign(L.p.size(), -1.0f);
            for (size_t k = 0; k < L.p.size(); ++k) {
                const Near n = lane_near(lanes[0], xz(L.p[k]));
                if (n.d > 15.0f) continue;
                float cs = -1.0f; lane_at(lanes[0], n.u, nullptr, &cs);
                L.cs_hint[k] = cs;
            }
        }
        // ---- the nodes: each lane's ends and every link's two places
        nodes.clear(); lane_nodes.assign(lanes.size(), {});
        auto node_at = [&](int l, float u) {
            for (int n : lane_nodes[size_t(l)]) if (std::abs(nodes[size_t(n)].u - u) < 0.05f) return n;
            nodes.push_back({ l, u }); lane_nodes[size_t(l)].push_back(int(nodes.size()) - 1);
            return int(nodes.size()) - 1;
        };
        for (size_t l = 0; l < lanes.size(); ++l) if (!lanes[l].ring && lanes[l].p.size() >= 2) { node_at(int(l), 0.0f); node_at(int(l), lanes[l].len); }
        std::vector<std::pair<int, int>> link_nodes;
        for (const Link& k : links) link_nodes.push_back({ node_at(k.la, k.ua), node_at(k.lb, k.ub) });
        for (auto& v : lane_nodes) std::sort(v.begin(), v.end(), [&](int a, int b) { return nodes[size_t(a)].u < nodes[size_t(b)].u; });
        adj.assign(nodes.size(), {});
        for (size_t l = 0; l < lanes.size(); ++l) {
            const auto& v = lane_nodes[l];
            for (size_t k = 0; k + 1 < v.size(); ++k) adj[size_t(v[k])].push_back({ v[k + 1], (nodes[size_t(v[k + 1])].u - nodes[size_t(v[k])].u) / lanes[l].v_max });
            if (lanes[l].ring && v.size() > 1) adj[size_t(v.back())].push_back({ v.front(), (lanes[l].len - nodes[size_t(v.back())].u + nodes[size_t(v.front())].u) / lanes[l].v_max });
        }
        for (const auto& [a, b] : link_nodes) adj[size_t(a)].push_back({ b, 0.0f });
        // ---- the car park's bays: where on its aisle a car turns in and backs out to, where its driver walks
        bay_geo.assign(setup.bays.size(), {});
        bay_user.assign(setup.bays.size(), -1);
        int good_bays = 0, bend_bays = 0; std::string bend_list;
        constexpr float kBayBend = 0.97f;      // (cos 14 deg)
        for (size_t b = 0; b < setup.bays.size(); ++b) {
            const CommuteSetup::Bay& B = setup.bays[b];
            const int al = B.aisle >= 0 ? B.aisle + 2 : -1;
            BayGeo& g = bay_geo[b];
            if (al < 2 || size_t(al) >= lanes.size()) { bay_user[b] = -2; continue; }
            const Lane& A = lanes[size_t(al)];
            const Near nb = lane_near(A, xz(B.p));
            g.u_in = nb.u - 6.0f; g.u_out = nb.u - 3.2f; g.out = al;
            if (g.u_in < 4.0f || nb.u > A.len - 4.0f) { bay_user[b] = -2; continue; }
            // A BAY RIGHT AFTER THE AISLE'S BEND IS NOBODY'S (2026-12-12, the tower's car park: commuter 53 stood wedged at the
            // top of aisle-2 for good and the way in filled up behind it to the gate). A car leaves the aisle 6 m before its bay;
            // for the first bay of a row that is still IN the bend the aisle begins with, so the car came at its bay across the
            // corner, not square to it, met what stands beside the bay, and no way led on from there. Where the aisle at that
            // point does not yet run as it does beside the bay (kBayBend), the bay is given up.
            { glm::vec2 t_in, t_b4, t_at; lane_at(A, g.u_in, &t_in); lane_at(A, std::max(g.u_in - 3.0f, 0.0f), &t_b4); lane_at(A, nb.u, &t_at); if (glm::dot(t_in, t_at) < kBayBend || glm::dot(t_b4, t_at) < kBayBend) {      // (3 m before it too: the car is to be straight in its aisle when it begins)
                 bay_user[b] = -2; ++bend_bays; if (bend_bays <= 40) bend_list += " " + std::to_string(b) + "(" + A.name + ")"; continue; } }
            if (B.aisle_out >= 0 && size_t(B.aisle_out + 2) < lanes.size() && B.aisle_out != B.aisle) {      // (a dead-end aisle: in by one lane, out by the one that runs the other way)
                g.out = B.aisle_out + 2;
                g.u_out = lane_near(lanes[size_t(g.out)], xz(B.p)).u - 3.2f;
                if (g.u_out < 0.5f) { bay_user[b] = -2; continue; }
            }
            // (the driver's door: on the car's left, a metre beyond its side)
            const glm::vec2 f = fwd_of(B.yaw), left(f.y, -f.x);
            g.door = B.p + glm::vec3(left.x, 0.0f, left.y) * 1.35f - glm::vec3(f.x, 0.0f, f.y) * 0.4f;
            // the walk: to the aisle, along it to the walkway, along the walkway to the lobby
            g.walk.push_back(g.door);
            const std::vector<glm::vec3>& WL = B.walk >= 0 && size_t(B.walk) < setup.walks.size() ? setup.walks[size_t(B.walk)] : setup.walk;      // (a home's car park: its own walk to its door)
            if (B.walk >= 0 && WL.size() >= 2 && !B.via_aisle) {
                // (a walk of its own is a FOOTPATH beside the rows: from the door straight to its nearest point and along it -
                //  not along the aisle, where the airfield's staff car park locked: a car backing out held by somebody walking
                //  the aisle behind it, who waited for the car - 2026-12-07)
                size_t bw = 0; float bd = 1e9f;
                for (size_t w = 0; w < WL.size(); ++w) { const float d = glm::distance(xz(g.door), xz(WL[w])); if (d < bd) { bd = d; bw = w; } }
                for (size_t w = bw; w < WL.size(); ++w) g.walk.push_back(WL[w]);
                ++good_bays;
                continue;
            }
            g.walk.push_back(lane_at(A, nb.u) + glm::vec3(0.0f, 0.02f, 0.0f));
            if (WL.size() >= 2) {
                // (the aisle's point nearest the walkway, and the walkway's nearest to that)
                float bu = nb.u, bd = 1e9f; size_t bw = 0;
                for (float u = 0.0f; u <= A.len; u += 1.0f) {
                    const glm::vec3 q = lane_at(A, u);
                    for (size_t w = 0; w < WL.size(); ++w) { const float d = glm::distance(xz(q), xz(WL[w])); if (d < bd) { bd = d; bu = u; bw = w; } }
                }
                const float step = bu > nb.u ? 2.0f : -2.0f;
                for (float u = nb.u + step; (step > 0.0f ? u < bu : u > bu); u += step) g.walk.push_back(lane_at(A, u));
                for (size_t w = bw; w < WL.size(); ++w) g.walk.push_back(WL[w]);
            }
            ++good_bays;
        }
        ok = good_bays > 0 && !setup.homes.empty();
        if (bend_bays > 0) log << "[commute] " << bend_bays << " bays given up: the aisle still bends where a car would turn in -" << bend_list << '\n';
        // every home must reach a bay and be reached back
        if (ok) {
            int b0 = -1; for (size_t b = 0; b < bay_user.size(); ++b) if (bay_user[b] == -1 && setup.bays[b].home < 0) { b0 = int(b); break; }
            for (size_t hi = 0; hi < setup.homes.size(); ++hi) {
                const CommuteSetup::Home& h = setup.homes[hi];
                const int ol = h.out_lane + 2, il = h.in_lane + 2;
                if (b0 < 0 || ol < 2 || il < 2 || size_t(ol) >= lanes.size() || size_t(il) >= lanes.size()) { ok = false; break; }
                std::vector<Seg> a, b;
                if (!plan(ol, 0.0f, setup.bays[size_t(b0)].aisle + 2, bay_geo[size_t(b0)].u_in, a) ||
                    !plan(out_lane(b0), bay_geo[size_t(b0)].u_out, il, lanes[size_t(il)].len, b)) {
                    log << "[commute] home " << h.name << ": no way " << (a.empty() ? "to the car park" : "back") << '\n';
                    ok = false;
                }
                // (its own car park: a bay of it that cannot be reached from the tower's, or left for it, is given up)
                int own = 0;
                for (size_t hb = 0; hb < setup.bays.size(); ++hb) {
                    if (setup.bays[hb].home != int(hi) || bay_user[hb] != -1) continue;
                    std::vector<Seg> x, y;
                    if (!plan(out_lane(b0), bay_geo[size_t(b0)].u_out, setup.bays[hb].aisle + 2, bay_geo[hb].u_in, x) ||
                        !plan(out_lane(int(hb)), bay_geo[hb].u_out, setup.bays[size_t(b0)].aisle + 2, bay_geo[size_t(b0)].u_in, y)) { bay_user[hb] = -2; continue; }
                    ++own;
                }
                if (own > 0) log << "[commute] home " << h.name << ": a car park of its own, " << own << " bays\n";
            }
            // (another place to go: a bay of it that cannot be reached from the tower's, or left for it, is given up)
            int wn[4] = { 0, 0, 0, 0 }, wbad = 0;
            for (size_t wb = 0; ok && b0 >= 0 && wb < setup.bays.size(); ++wb) {
                if (setup.bays[wb].home >= 0 || setup.bays[wb].work <= 0 || bay_user[wb] != -1) continue;
                std::vector<Seg> x, y;
                if (!plan(out_lane(b0), bay_geo[size_t(b0)].u_out, setup.bays[wb].aisle + 2, bay_geo[wb].u_in, x) ||
                    !plan(out_lane(int(wb)), bay_geo[wb].u_out, setup.bays[size_t(b0)].aisle + 2, bay_geo[size_t(b0)].u_in, y)) { bay_user[wb] = -2; ++wbad; continue; }
                ++wn[std::clamp(setup.bays[wb].work, 0, 3)];
            }
            for (int w = 1; w < 4; ++w) { work_bays[w] = wn[w]; if (wn[w] > 0 || (w == 1 && wbad > 0)) log << "[commute] place " << w << " (the shopping centre): " << wn[w] << " bays a car can drive to and leave, " << wbad << " given up\n"; }
        }
        // (the graph, for the log)
        log << "[commute] graph: " << lanes.size() << " lanes, " << links.size() << " joins, " << nodes.size() << " nodes, " << good_bays << " bays" << (ok ? "" : " - NOT USABLE") << '\n';
        for (size_t l = 2; l < lanes.size(); ++l) {
            const Lane& L = lanes[l];
            log << "[commute]   lane " << L.name << ": " << int(L.len) << " m, from " << (L.start_parent >= 0 ? lanes[size_t(L.start_parent)].name : std::string("-"))
                << " to " << (L.end_target >= 0 ? lanes[size_t(L.end_target)].name : std::string("-"));
            if (!L.conf.empty()) { log << ", gives way to"; for (const auto& c : L.conf) log << ' ' << lanes[size_t(c.lane)].name << "@" << int(c.u_mine); }
            log << '\n';
        }
        return ok;
    }

    // ------------------------------------------------------------ NAVIGATION: Dijkstra over the junctions
    // (ban_lane, ban_u: a place on a lane no route may pass - what a car that turns round is turning away from)
    mutable int ban_lane = -1; mutable float ban_u = 0.0f;
    bool plan(int la, float ua, int lb, float ub, std::vector<Seg>& out) const {
        out.clear();
        if (la < 0 || lb < 0) return false;
        const Lane& A = lanes[size_t(la)]; const Lane& B = lanes[size_t(lb)];
        auto fwd_dist = [](const Lane& L, float a, float b) { return L.ring ? (b >= a ? b - a : L.len - a + b) : (b >= a ? b - a : 1e9f); };
        auto banned = [&](int lane, float a, float b) {
            auto in = [&](float u) { return b >= a ? (u > a - 0.5f && u < b + 0.5f) : (lanes[size_t(lane)].ring && (u > a - 0.5f || u < b + 0.5f)); };
            if (lane == ban_lane && in(ban_u)) return true;
            for (const Block& B : blocks) if (B.lane == lane && in(B.lu)) return true;      // (a closed road: no new route passes it)
            return false;
        };
        float best = 1e30f; int best_node = -2;
        if (la == lb && fwd_dist(A, ua, ub) < 1e8f && !banned(la, ua, ub)) { best = fwd_dist(A, ua, ub) / A.v_max; best_node = -1; }
        std::vector<float> dist(nodes.size(), 1e30f); std::vector<int> from(nodes.size(), -1);
        typedef std::pair<float, int> QE;
        std::priority_queue<QE, std::vector<QE>, std::greater<QE>> q;
        for (int n : lane_nodes[size_t(la)]) {
            const float d = fwd_dist(A, ua, nodes[size_t(n)].u);
            if (d > 1e8f || banned(la, ua, nodes[size_t(n)].u)) continue;
            const float c = d / A.v_max;
            if (c < dist[size_t(n)]) { dist[size_t(n)] = c; from[size_t(n)] = -1; q.push({ c, n }); }
            if (!A.ring) break;                       // (the next node along suffices)
        }
        if (A.ring) {      // (on a closed lane: only the next node along)
            int bn = -1; float bd = 1e30f;
            for (int n : lane_nodes[size_t(la)]) { const float d = fwd_dist(A, ua, nodes[size_t(n)].u); if (d < bd) { bd = d; bn = n; } }
            while (!q.empty()) q.pop();
            std::fill(dist.begin(), dist.end(), 1e30f);
            if (bn >= 0 && !banned(la, ua, nodes[size_t(bn)].u)) { dist[size_t(bn)] = bd / A.v_max; q.push({ dist[size_t(bn)], bn }); }
        }
        while (!q.empty()) {
            const QE e = q.top(); q.pop();
            if (e.first > dist[size_t(e.second)] || e.first > best) continue;
            const Node& nd = nodes[size_t(e.second)];
            if (nd.lane == lb) {
                const float d = fwd_dist(B, nd.u, ub);
                if (d < 1e8f && !banned(lb, nd.u, ub) && e.first + d / B.v_max < best) { best = e.first + d / B.v_max; best_node = e.second; }
            }
            for (const auto& [m, c] : adj[size_t(e.second)]) {
                if (nodes[size_t(m)].lane == nd.lane && banned(nd.lane, nd.u, nodes[size_t(m)].u)) continue;
                const float nc = e.first + c;
                if (nc < dist[size_t(m)]) { dist[size_t(m)] = nc; from[size_t(m)] = e.second; q.push({ nc, m }); }
            }
        }
        if (best_node == -2) return false;
        if (best_node == -1) { out.push_back({ la, ua, ub }); return true; }
        std::vector<int> chain;
        for (int n = best_node; n >= 0; n = from[size_t(n)]) chain.push_back(n);
        std::reverse(chain.begin(), chain.end());
        // segments: from (la, ua) to the first node, then along each lane, links between
        int cl = la; float cu = ua;
        for (int n : chain) {
            const Node& nd = nodes[size_t(n)];
            if (nd.lane == cl) { if (std::abs(nd.u - cu) > 0.01f) out.push_back({ cl, cu, nd.u }); cu = nd.u; }
            else { cl = nd.lane; cu = nd.u; }        // (a link: the same place on another lane)
        }
        if (std::abs(ub - cu) > 0.01f || out.empty()) out.push_back({ lb, cu, ub });
        return true;
    }
    // The path of a route (and what is added after it: into a bay), with its speeds and places to give way.
    std::shared_ptr<Path> make_path(const std::vector<Seg>& segs, const std::vector<glm::vec3>& tail, float factor, bool rev = false) const {
        auto P = std::make_shared<Path>();
        P->rev = rev;
        auto add = [&](glm::vec3 p, int lane, float lu, float cs) {
            if (!P->pts.empty() && glm::distance(P->pts.back().p, p) < 0.25f) return;
            // THE WAY NEVER GOES BACK (2026-12-02): a lane that begins beside the one before it, short of its end (the
            // left turn out of the tower's road begins 3 m before that road's lane ends), put its first point BEHIND
            // the last: a fold. A car ran over it, found its target behind it, swung round on full lock and stood
            // across the junction, off its way for good - the jam at the tower. The points past the new lane's
            // beginning are taken off.
            if (!rev && lane >= 0 && !P->pts.empty() && lane != P->pts.back().lane)
                while (P->pts.size() >= 2) {
                    const glm::vec2 a = xz(P->pts.back().p) - xz(P->pts[P->pts.size() - 2].p), b = xz(p) - xz(P->pts.back().p);
                    if (glm::dot(a, b) >= 0.0f) break;
                    P->pts.pop_back();
                }
            P->pts.push_back({ p, 0.0f, 0.0f, lane, lu, cs });
        };
        std::ostringstream r;
        for (const Seg& sg : segs) {
            const Lane& L = lanes[size_t(sg.lane)];
            const float span = L.ring ? (sg.b >= sg.a ? sg.b - sg.a : L.len - sg.a + sg.b) : sg.b - sg.a;
            const int n = std::max(1, int(std::ceil(span / kStepPts)));
            for (int k = 0; k <= n; ++k) {
                const float u = lwrap(L, sg.a + span * float(k) / float(n));
                float cs = -1.0f; const glm::vec3 p = lane_at(L, u, nullptr, L.cdir ? &cs : nullptr);
                add(p, sg.lane, u, cs);
            }
            r << (r.tellp() > 0 ? " > " : "") << L.name << " (" << int(span) << " m)";
        }
        for (const glm::vec3& p : tail) add(p, -1, 0.0f, -1.0f);
        if (P->pts.size() < 2) return nullptr;
        for (size_t i = 1; i < P->pts.size(); ++i) P->pts[i].s = P->pts[i - 1].s + glm::distance(xz(P->pts[i].p), xz(P->pts[i - 1].p));
        P->len = P->pts.back().s;
        // speeds: the lane's (as this driver drives), the bends', slow into and out of a bay
        for (PathPt& q : P->pts) q.v = q.lane >= 0 ? lanes[size_t(q.lane)].v_max * factor : kParkV;
        if (rev) for (PathPt& q : P->pts) q.v = kParkV;
        const size_t n = P->pts.size();
        std::vector<float> vb(n);
        for (size_t i = 0; i < n; ++i) {
            vb[i] = P->pts[i].v;
            if (i == 0 || i + 1 == n) continue;
            const glm::vec2 a = xz(P->pts[i].p) - xz(P->pts[i - 1].p), b = xz(P->pts[i + 1].p) - xz(P->pts[i].p);
            const float la = glm::length(a), lb = glm::length(b);
            if (la < 1e-3f || lb < 1e-3f) continue;
            const float ang = std::acos(std::clamp(glm::dot(a, b) / (la * lb), -1.0f, 1.0f));
            const float kappa = ang / (0.5f * (la + lb));
            if (kappa > 1e-4f) vb[i] = std::min(vb[i], std::max(std::sqrt(kSide / kappa), 2.0f));
        }
        for (size_t i = 0; i < n; ++i) { float m = vb[i]; for (size_t k = (i > 2 ? i - 2 : 0); k < std::min(n, i + 3); ++k) m = std::min(m, vb[k]); P->pts[i].v = m; }
        // places to give way: on a lane that gives way, where it meets another
        float s0 = 0.0f;
        size_t pi = 0;
        for (const Seg& sg : segs) {
            const Lane& L = lanes[size_t(sg.lane)];
            const float span = L.ring ? (sg.b >= sg.a ? sg.b - sg.a : L.len - sg.a + sg.b) : sg.b - sg.a;
            if (L.minor && !L.ring)
                for (const auto& c : L.conf)
                    if (c.u_mine >= sg.a - 0.1f && c.u_mine <= sg.b + 0.1f) {
                        const float sc = s0 + (c.u_mine - sg.a);
                        const float ss = c.u_stop >= 0.0f ? s0 + (c.u_stop - sg.a) : sc - 5.0f;      // (where it waits: stop_clear)
                        P->ev.push_back({ std::max(0.0f, std::min(ss, sc - 5.0f)), sc, c.lane, c.u_other });
                    }
            s0 += span;
            (void)pi;
        }
        std::sort(P->ev.begin(), P->ev.end(), [](const Event& a, const Event& b) { return a.s_conf < b.s_conf; });
        P->route = r.str();
        return P;
    }
    // to work: from the home's way out to the bay (nose in)
    std::shared_ptr<Path> path_to_bay(const Car& c, int bay, float from_u = 0.0f, int from_lane = -1) const {
        const CommuteSetup::Bay& B = setup.bays[size_t(bay)];
        const int al = B.aisle + 2;
        std::vector<Seg> segs;
        const int ol = from_lane >= 0 ? from_lane : setup.homes[size_t(c.home)].out_lane + 2;
        if (!plan(ol, from_u, al, bay_geo[size_t(bay)].u_in, segs)) return nullptr;
        glm::vec2 ta; const glm::vec3 a = lane_at(lanes[size_t(al)], bay_geo[size_t(bay)].u_in, &ta);
        auto tail = hermite(a, ta, B.p, fwd_of(B.yaw), 0.5f);
        return make_path(segs, tail, c.factor);
    }
    // out of the bay, backwards, to the aisle
    std::shared_ptr<Path> path_out_of_bay(int bay) const {
        const CommuteSetup::Bay& B = setup.bays[size_t(bay)];
        const int al = out_lane(bay);
        glm::vec2 ta; const glm::vec3 a = lane_at(lanes[size_t(al)], bay_geo[size_t(bay)].u_out, &ta);
        auto pts = hermite(B.p, -fwd_of(B.yaw), a, -ta, 0.5f);
        return make_path({}, pts, 1.0f, true);
    }
    // home: from the aisle to the garage
    std::shared_ptr<Path> path_home(const Car& c, int bay) const {
        const CommuteSetup::Bay& B = setup.bays[size_t(bay)];
        const int il = setup.homes[size_t(c.home)].in_lane + 2;
        std::vector<Seg> segs;
        if (!plan(out_lane(bay), bay_geo[size_t(bay)].u_out, il, lanes[size_t(il)].len, segs)) return nullptr;
        return make_path(segs, {}, c.factor);
    }

    // ------------------------------------------------------------ THE BRAIN (npc/brain.h)
    // Driven as a car (the bicycle model, pure pursuit): FULL because a player is near - not a car that is FULL only
    // because of what it is doing (a manoeuvre far off is driven along its plan either way), and nobody when nobody
    // has said where the players are (tests: moved along their paths, as before the brain). The brain switched
    // off: the rule it replaced (a player within 400 m).
    bool car_like(const Car& c) const {
        if (!brain || c.slot < 0) return false;
        if (!brain->on()) return brain->watched(c.pos, 400.0f);
        return brain->level(c.slot) == Lod::Full && brain->dist(c.slot) <= brain->config().rule[size_t(Brain::Kind::Car)].full_out;
    }
    // Nothing of what a car does that needs a decision more than once a second: on its way, forward, no manoeuvre,
    // no queue, no road closed anywhere (a closed road is turned away from a kilometre before it: step_drive). And on the
    // OPEN ROAD only: in a car park's ways and a station's aisle (slower than 6.5 m/s) a car is steered between parked
    // cars and people on foot - five times a second at least (stepped twice a second there, one stood "wedged against
    // something" at the station and asked the planner for a way back: 5 ms in one frame).
    bool far_plain(const Car& c) const {
        return space && c.path && !c.path->rev && c.path->pts[path_idx(*c.path, c.s)].v > 6.5f && (c.phase == ToWork || c.phase == ToHome) && !c.dead && !c.turning && !c.man.on && !c.man_ticket && !c.man_again
            && !c.man_pend && !c.passing && c.back_left <= 0.0f && c.yield_t <= 0.0f && !c.boxed && !c.at_hole && !c.waiting && c.shaken <= 0.0f && !c.was_struck
            && glm::dot(c.knock, c.knock) < 1e-4f && std::abs(c.knock_w) < 1e-3f && std::abs(c.yl) < 0.05f && c.stand <= 0.0f && c.far_hold <= 0.0f && blocks.empty();
    }
    // Where each commuter is and what its state allows (World::step, before Brain::begin_step).
    void brain_place() {
        if (!brain) return;
        for (Car& c : cars) {
            if (c.slot < 0) c.slot = brain->add(Brain::Kind::Car);
            c.stepped = false;
            Lod floor = Lod::Far, ceil = Lod::Full;
            glm::vec3 at = c.pos;
            switch (c.phase) {
            case Home: at = c.present ? c.pos : lanes[size_t(setup.homes[size_t(c.home)].out_lane + 2)].p.front(); ceil = Lod::Far; break;      // (in the garage: a timer)
            case Inside: ceil = Lod::Far; break;                                                                         // (at work: a timer)
            case AtGarage: ceil = Lod::Medium; break;                                                                    // (waits to leave the world unseen)
            case Alight: case Board: case WalkIn: case WalkOut: at = c.p_hidden ? c.pos : c.p_pos; floor = Lod::Medium; break;      // (on foot: decisions a few times a second at least)
            case ToWork: case ToHome: case BackOut: {
                const bool manoeuvre = !c.path || c.path->rev || c.turning || c.man.on || c.man_pend || c.passing || c.back_left > 0.0f || c.yield_t > 0.0f || c.shaken > 0.0f
                    || c.was_struck || glm::dot(c.knock, c.knock) > 1e-4f || std::abs(c.knock_w) > 1e-3f;
                floor = manoeuvre ? Lod::Full : far_plain(c) ? Lod::Far : Lod::Medium;
                break; }
            }
            brain->place(c.slot, at, floor, ceil);
        }
    }
    // The speed its way allows where it is: the way's own speeds, braking in good time for the slower ones ahead
    // and for its end.
    float path_speed(const Path& P, float s, float v) const {
        float vt = 1e9f;
        size_t i = path_idx(P, s);
        const float reach = v * v / (2.0f * kPlanBrake) + 25.0f;
        for (; i < P.pts.size(); ++i) {
            const float d = P.pts[i].s - s;
            if (d > reach) break;
            vt = std::min(vt, std::sqrt(P.pts[i].v * P.pts[i].v + 2.0f * kPlanBrake * std::max(d - 1.0f, 0.0f)));
        }
        const float left = P.len - s;
        vt = std::min(vt, std::sqrt(2.0f * kPlanBrake * std::max(left - 0.15f, 0.0f)) + 0.1f);
        if (left < 0.3f) vt = 0.0f;
        return vt;
    }
    // CARRIED ALONG ITS WAY (FAR: once a second, `dt` the time since its last step). Only a car with nothing to decide
    // within reach: no place to give way, not the end of its way, no siren about, and NOTHING of the one space of all
    // vehicles on its way as far as it drives in dt and can brake in, and 40 m. Then: along its path at the path's
    // speeds, a tenth of a second at a time (no steering, no look, no rules) - and THE GUARD every three metres of the
    // way, so that a second's drive passes through nothing that came onto it meanwhile. False: not such a car now -
    // the caller drives it the whole way's rules, in fifths of a second.
    bool far_drive(Car& c, float dt) {
        const Path& P = *c.path;
        const float reach = c.v * dt + kAccel * dt * dt + c.v * c.v / (2.0f * kPlanBrake) + 40.0f;
        if (P.len - c.s < reach) return false;
        if (c.ev < P.ev.size() && P.ev[c.ev].s_stop - c.s < reach) return false;
        if (space->siren_near(xz(c.pos), 250.0f, key_of(c))) return false;
        const float s0 = c.s;
        {   // (PEOPLE FIRST: anybody on foot near the stretch it would drive - the way's whole rules look out for him)
            glm::vec2 fd; path_at(P, c.s, &fd);
            space->around(xz(c.pos) + fd * (0.5f * reach), 0.5f * reach + 25.0f, far_nb);
            for (const VBox* o : far_nb) if (o->flags & kVsPerson) return false;
        }
        const VehicleSpace::Hit h = space->sweep(box_of(c), [&](float d, glm::vec2& mid, float& yaw) {
            if (s0 + d > P.len) return false;
            glm::vec2 dir; const glm::vec3 p = path_at(P, s0 + d, &dir);
            mid = xz(p); yaw = yaw_of(dir);
            return true;
        }, reach, 3.0f, 0.0f, nullptr, 2.0f);
        if (h.hit) return false;
        const float hl = kCarKind[car_kind(c.look)].half_l * kVsBodyL, hw = kCarKind[car_kind(c.look)].half_w * kVsBodyW;
        float s = c.s, v = c.v, ok_s = c.s, ok_v = c.v, since_guard = 0.0f;
        bool held = false;
        const int steps = std::max(1, int(dt / 0.1f + 0.5f));
        const float h_dt = dt / float(steps);
        for (int i = 0; i < steps && !held; ++i) {
            const float vt = path_speed(P, s, v);
            v = std::max(0.0f, v + std::clamp(vt - v, -kBrake * h_dt, kAccel * h_dt));
            s = std::min(s + v * h_dt, P.len);
            since_guard += v * h_dt;
            if (since_guard >= 3.0f || i + 1 == steps) {
                since_guard = 0.0f;
                glm::vec2 d; const glm::vec3 p = path_at(P, s, &d);
                if (space->may_move(vs_box(key_of(c), p, yaw_of(d), hl, hw, v), &c.gblock)) { ok_s = s; ok_v = v; }
                else held = true;
            }
        }
        if (held) { s = ok_s; v = 0.0f; c.far_hold = 3.0f; } else { s = ok_s; v = ok_v; }
        c.s = s; c.v = v;
        glm::vec2 d; c.pos = path_at(P, c.s, &d);
        c.yaw = yaw_of(d);
        const glm::vec2 f = fwd_of(c.yaw);
        c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f); c.steer = 0.0f; c.near_ = false; c.yl = 0.0f;
        space->note_blocked(key_of(c), held, dt);
        if (glm::distance(xz(c.pos), xz(c.still_p)) > 2.0f) { c.still_p = c.pos; c.still_t = 0.0f; } else c.still_t += dt;
        publish(c);
        return true;
    }
    // One step of a car on its way, at the level the brain gave it: every step and every fifth of a second the
    // way's whole rules (step_drive); a second at once - carried along if it is a case for that (far_drive), else
    // the rules in fifths of a second (the rules were written for short steps: a second's move in one piece would
    // carry a car past a stop line).
    bool drive_lod(Car& c, int k, float dt) {
        c.far_hold = std::max(0.0f, c.far_hold - dt);
        if (dt <= 0.25f) return step_drive(c, k, dt);
        if (far_plain(c) && far_drive(c, dt)) { ++n_carried; return false; }
        ++n_ruled;
        // (a car that is FAR and has only somebody before it or a junction ahead: twice a second - moved along its path,
        //  the guard every three metres of the way; anything more than that and it is no longer FAR: brain_place)
        const int n = int(std::ceil(dt / (far_plain(c) ? 0.5f : 0.2f) - 1e-3f));
        bool end = false;
        for (int i = 0; i < n && !end && c.path && (c.phase == ToWork || c.phase == ToHome || c.phase == BackOut); ++i) end = step_drive(c, k, dt / float(n));
        return end;
    }

    // ------------------------------------------------------------ the day
    // (a player within r; a player who could SEE p - the brain's, one rule for every system: npc/brain.h. The garages
    //  asked `watched` until 2026-12-01 - see below.)
    bool watched(glm::vec3 p, float r) const { return brain && brain->watched(p, r); }
    // A player who could SEE p (2026-12-01): within r and either right beside it (14 m) or looking its way
    // (within 75 degrees of his view). The garages asked `watched` - anybody within 160 m - so with a player
    // anywhere at the service station no car that came home there ever left the world: it stood at the end
    // of the way in, the next ones queued behind it and, "stuck", drove on THROUGH each other (the owner:
    // "huge traffic jams ... a van driving through cars"). A car may come and go behind a player's back.
    bool seen(glm::vec3 p, float r) const { return brain && brain->seen(p, r); }
    bool night() const { return !ignore_tod && (hours < 5.5f || hours > 21.0f); }
    float home_stay() { float t = rng.range(240.0f, 900.0f); if (night()) t *= 4.0f; if (!ignore_tod && hours > 6.0f && hours < 10.0f) t *= 0.5f; return t; }
    float work_stay() { float t = rng.range(360.0f, 1200.0f); if (!ignore_tod && hours > 15.0f && hours < 19.0f) t *= 0.5f; if (night()) t *= 0.5f; return t; }
    // A car of look `look` in bay b: does it stay clear of the cars in the bays about it (parked there, or on their
    // way to them)? (2026-12-01: the bays nose to nose are 5 m apart - a pickup and a saloon facing each other
    // stood 0.15 m into each other: npc/vehicle_space.h counts that as an overlap.)
    bool bay_fits(int b, uint8_t look) const {
        const CommuteSetup::Bay& B = setup.bays[size_t(b)];
        const VBox me = vs_box(0, B.p, B.yaw, kCarKind[car_kind(look)].half_l * kVsBodyL, kCarKind[car_kind(look)].half_w * kVsBodyW);
        for (size_t o = 0; o < bay_user.size(); ++o) {
            if (int(o) == b || bay_user[o] < 0 || size_t(bay_user[o]) >= cars.size()) continue;
            const CommuteSetup::Bay& O = setup.bays[o];
            if (glm::distance(xz(O.p), xz(B.p)) > 9.0f) continue;
            const uint8_t ol = cars[size_t(bay_user[o])].look;
            if (vs_gap(me, vs_box(1, O.p, O.yaw, kCarKind[car_kind(ol)].half_l * kVsBodyL, kCarKind[car_kind(ol)].half_w * kVsBodyW)) < 0.05f) return false;
        }
        return true;
    }
    // (may the car in bay c.bay back out now? Not while another backs out within 11 m, nor while one drives the aisle within
    //  12 m of where it would back to: it waits in its bay for the gap - LOOK BEFORE YOU BACK OUT, 2026-12-07)
    bool backing_near(const Car& c) const {
        glm::vec3 to = c.pos;
        if (c.bay >= 0 && size_t(c.bay) < setup.bays.size() && setup.bays[size_t(c.bay)].aisle >= 0) to = lane_at(lanes[size_t(out_lane(c.bay))], bay_geo[size_t(c.bay)].u_out);
        for (const Car& o : cars) {
            if (&o == &c || !o.present || o.dead) continue;
            if (o.phase == BackOut && glm::distance(xz(o.pos), xz(c.pos)) < 11.0f) return true;
            if ((o.phase == ToWork || o.phase == ToHome) && glm::distance(xz(o.pos), xz(to)) < 12.0f) return true;
        }
        return false;
    }
    bool home_bay(int b) const { return b >= 0 && size_t(b) < setup.bays.size() && setup.bays[size_t(b)].home >= 0; }
    bool has_own_park(int home) const { for (size_t b = 0; b < setup.bays.size(); ++b) if (setup.bays[b].home == home && bay_user[b] != -2) return true; return false; }
    // home -1: a bay of the tower's car park; else one of that home's own (unseen: where nobody sees a car put)
    int pick_bay(int look = -1, int home = -1, bool unseen = false, int work = 0) {
        // (of three free bays, the one nearest the lobby: most park near the door)
        int best = -1; float bd = 1e30f;
        const glm::vec3 lobby = setup.walk.empty() ? glm::vec3(0.0f) : setup.walk.back();
        std::vector<int> free_b;
        for (size_t b = 0; b < bay_user.size(); ++b)
            if (bay_user[b] == -1 && setup.bays[b].home == home && (home >= 0 || setup.bays[b].work == work) && (look < 0 || bay_fits(int(b), uint8_t(look))) && (!unseen || !seen(setup.bays[b].p, kWatch))) free_b.push_back(int(b));
        if (free_b.empty()) return -1;
        // (2026-12-01, the stuck log: a car turning into a bay between two parked ones swept them - the tower's aisles are
        //  5.5 m wide, the bays 2.5 m: the guard held it there. So a bay with NOBODY either side of it is taken while there
        //  is one - parked or on the way to it; the car park fills every other bay first)
        if (look >= 0) {
            std::vector<int> roomy;
            for (int b : free_b) {
                bool alone = true;
                for (size_t o = 0; o < bay_user.size() && alone; ++o)
                    if (int(o) != b && bay_user[o] >= 0 && glm::distance(xz(setup.bays[o].p), xz(setup.bays[size_t(b)].p)) < 3.2f) alone = false;
                if (alone) roomy.push_back(b);
            }
            // (2026-12-12: ONLY such a bay in a HOME'S OWN car park. The airfield's staff car park has 46 bays for some 150 people:
            //  always full, so every car was given a bay beside a parked one, swept that one's tail turning in and stood, held by
            //  the guard, 40 s and more - three in one run, the aisle's queue behind them back over its zebra. None roomy: no bay,
            //  and he drives on to the garage as when the car park is full. The tower's and the shopping centre's as before.)
            if (home >= 0 && roomy.empty()) return -1;
            if (!roomy.empty()) free_b.swap(roomy);
        }
        for (int k = 0; k < 3; ++k) {
            const int b = free_b[size_t(rng.pick(int(free_b.size())))];
            const float d = glm::distance(setup.bays[size_t(b)].p, (home >= 0 || work > 0) && !bay_geo[size_t(b)].walk.empty() ? bay_geo[size_t(b)].walk.back() : lobby);
            if (d < bd) { bd = d; best = b; }
        }
        return best;
    }
    void log_plan(int k, const Car& c, const Path& P, const char* what) {
        ++n_plans;
        if (plans_logged < 16 || n_plans % 50 == 0) {
            ++plans_logged;
            char b[160]; std::snprintf(b, sizeof(b), "[commute] car %d (%s) plans %s, bay %d: %.0f m, %zu places to give way: ", k, setup.homes[size_t(c.home)].name.c_str(), what, c.bay, double(P.len), P.ev.size());
            log << b << P.route << '\n';
        }
    }
    void begin_walk(Car& c, bool in) {
        const BayGeo& g = bay_geo[size_t(c.bay)];
        c.walk = g.walk;
        if (!in) std::reverse(c.walk.begin(), c.walk.end());
        c.walk_s = 0.0f; c.walk_len = 0.0f; c.p_side = 0.0f;
        for (size_t i = 1; i < c.walk.size(); ++i) c.walk_len += glm::distance(c.walk[i - 1], c.walk[i]);
        c.p_pos = c.walk.front(); c.p_hidden = false; c.p_in_car = false;
    }
    // (A ZEBRA - npc/crossing.h: he asks before he steps off the kerb, waits there when it is not his, and crosses briskly)
    bool walk_on(Car& c, float dt) {
        const bool zebra = crossings && crossings->on_road(c.p_pos);
        const float v = c.scared > 0.0f ? 4.2f : zebra ? kCxWalk : 1.35f;      // (frightened: it runs the rest of the way)
        if (crossings && c.scared <= 0.0f && c.walk.size() >= 2) {
            float d = c.walk_s + std::max(v * dt, 0.35f); glm::vec3 np = c.walk.back();
            for (size_t i = 1; i < c.walk.size(); ++i) { const float l = glm::distance(c.walk[i - 1], c.walk[i]); if (d <= l) { np = glm::mix(c.walk[i - 1], c.walk[i], d / std::max(l, 1e-4f)); break; } d -= l; }
            if (!crossings->may_step(0x20000u + uint32_t(&c - cars.data()), c.p_pos - glm::vec3(-fwd_of(c.p_yaw).y, 0.0f, fwd_of(c.p_yaw).x) * c.p_side, np)) { c.p_v = 0.0f; return false; }
        }
        c.scared = std::max(0.0f, c.scared - dt);
        c.walk_s += v * dt; c.p_v = v;
        float d = c.walk_s;
        for (size_t i = 1; i < c.walk.size(); ++i) {
            const float l = glm::distance(c.walk[i - 1], c.walk[i]);
            if (d <= l) {
                const glm::vec3 dir = l > 1e-4f ? (c.walk[i] - c.walk[i - 1]) / l : glm::vec3(0.0f, 0.0f, -1.0f);
                c.p_pos = c.walk[i - 1] + dir * d;
                if (glm::length(glm::vec2(dir.x, dir.z)) > 0.1f) c.p_yaw = yaw_of(glm::vec2(dir.x, dir.z));
                return false;
            }
            d -= l;
        }
        c.p_pos = c.walk.back(); c.p_v = 0.0f;
        return true;
    }
    // (on foot he walks into no vehicle: one in his way, he goes round it - a step to the side, as far as it takes,
    //  back onto his line once past - and where there is no way round he waits on the spot until it has gone:
    //  npc/vehicle_space.h. His own car - at whose door the walk begins and ends - excepted. A parked one he may
    //  brush past, 4 cm. Waiting for a car that waited for him was the car park's jam - the stuck log, 2026-12-01.)
    bool walk_on_clear(Car& c, float dt) {
        if (!space) return walk_on(c, dt);
        const float s0 = c.walk_s, sc0 = c.scared; const glm::vec3 p0 = c.p_pos; const float y0 = c.p_yaw, side0 = c.p_side;
        const glm::vec3 raw0 = p0 - glm::vec3(-fwd_of(y0).y, 0.0f, fwd_of(y0).x) * side0;      // (where on his line he was)
        const bool done = walk_on(c, dt);
        const glm::vec3 raw = c.p_pos;
        const glm::vec2 wf = fwd_of(c.p_yaw), wr(-wf.y, wf.x);
        std::vector<const VBox*> nb;
        space->around(glm::vec2(raw.x, raw.z), 11.0f, nb);
        auto in_one = [&](glm::vec3 p, const VBox* o) { return vs_gap(vs_box(0, p, c.p_yaw, 0.22f, 0.22f), *o) < ((o->flags & kVsParked) ? -0.04f : 0.05f); };
        auto clear_at = [&](glm::vec3 p) { for (const VBox* o : nb) if (!(o->flags & kVsPerson) && vs_sys(o->key) != VSys::None && o->key != key_of(c) && in_one(p, o)) return false; return true; };      // (VSys::None: a bar that holds cars - a red light's, a zebra's: nothing to somebody on foot)
        // (the side he wants: the nearest to his line that is clear - kept to the side he took)
        float want = 0.0f;
        if (!clear_at(raw)) {
            want = side0;
            const float sgn = side0 < 0.0f ? -1.0f : 1.0f;
            for (float s : { 0.5f, 1.0f, 1.5f, 2.0f, 2.5f }) {
                if (clear_at(raw + glm::vec3(wr.x, 0.0f, wr.y) * (sgn * s))) { want = sgn * s; break; }
                if (clear_at(raw - glm::vec3(wr.x, 0.0f, wr.y) * (sgn * s))) { want = -sgn * s; break; }
            }
        }
        c.p_side = side0 + std::clamp(want - side0, -1.5f * dt, 1.5f * dt);
        c.p_pos = raw + glm::vec3(wr.x, 0.0f, wr.y) * c.p_side;
        for (const VBox* o : nb) {
            if ((o->flags & kVsPerson) || vs_sys(o->key) == VSys::None || o->key == key_of(c) || !in_one(c.p_pos, o)) continue;
            if (vs_gap(vs_box(0, c.p_pos, c.p_yaw, 0.22f, 0.22f), *o) < vs_gap(vs_box(0, p0, y0, 0.22f, 0.22f), *o) - 1e-4f) {      // (only deeper into it: out of one is no harm)
                c.walk_s = s0; c.scared = sc0; c.p_yaw = y0; c.p_v = 0.0f;
                c.p_side = side0 + std::clamp(want - side0, -1.5f * dt, 1.5f * dt);      // (stood on his line: a step to the side at least)
                c.p_pos = raw0 + glm::vec3(-fwd_of(y0).y, 0.0f, fwd_of(y0).x) * c.p_side;
                // (2026-12-02: the step to the side is taken unless it goes DEEPER into a vehicle. It used to need a
                //  place clear of everything - and a car that had crept up to him, nose at his knees, left none along
                //  its bumper: he stood, the car stood, the aisle behind it filled up.)
                bool deeper = false;
                for (const VBox* q : nb) {
                    if ((q->flags & kVsPerson) || vs_sys(q->key) == VSys::None || q->key == key_of(c) || !in_one(c.p_pos, q)) continue;
                    if (vs_gap(vs_box(0, c.p_pos, c.p_yaw, 0.22f, 0.22f), *q) < vs_gap(vs_box(0, p0, y0, 0.22f, 0.22f), *q) - 1e-4f) { deeper = true; break; }
                }
                if (deeper) { c.p_side = side0; c.p_pos = p0; }
                return false;
            }
        }
        return done;                     // (at the end of his walk - the door, the lobby - whatever is beside him: a car waiting there for him to go waited for good)
    }
    uint32_t person_key(const Car& c) const { return vs_key(VSys::People, 100000u + uint32_t(&c - cars.data())); }
    void publish_person(const Car& c) {
        if (!space) return;
        const bool on_foot = c.present ? (c.phase == WalkIn || c.phase == WalkOut || c.abandoned) : (c.phase == WalkIn);
        if (on_foot && !c.p_hidden && !c.pdead) { VBox b = vs_box(person_key(c), c.p_pos, c.p_yaw, 0.22f, 0.22f, c.p_v, kVsPerson); b.owner = key_of(c); space->put(b); }
        else space->drop(person_key(c));
    }
    void park_at_bay(Car& c) {
        const CommuteSetup::Bay& B = setup.bays[size_t(c.bay)];
        c.pos = B.p; c.yaw = B.yaw; c.v = 0.0f; c.steer = 0.0f;
        const glm::vec2 f = fwd_of(c.yaw); c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f);
    }
    // SQUARED UP IN A BAY (2026-12-10; a visitor stood across a bay line at the shopping centre): onto the bay's own place and
    // heading when nothing else stands there. False: it stays as it is (and square_t asks again in a while).
    bool square_into(Car& c, int b) {
        if (b < 0 || size_t(b) >= setup.bays.size()) return false;
        const CommuteSetup::Bay& B = setup.bays[size_t(b)];
        if (glm::distance(xz(c.pos), xz(B.p)) < 0.03f && std::abs(std::remainder(c.yaw - B.yaw, 6.2831853f)) < 0.01f) return true;
        const glm::vec3 p0 = c.pos, r0 = c.rear; const float y0 = c.yaw;
        c.pos = B.p; c.yaw = B.yaw; c.v = 0.0f; c.steer = 0.0f;
        const glm::vec2 f = fwd_of(c.yaw); c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f);
        if (space && !space->may_move(box_of(c))) { c.pos = p0; c.rear = r0; c.yaw = y0; return false; }
        publish(c);
        return true;
    }
    void drop_park_bay(Car& c, int k) { if (c.park_bay >= 0 && size_t(c.park_bay) < bay_user.size() && bay_user[size_t(c.park_bay)] == k) bay_user[size_t(c.park_bay)] = -1; c.park_bay = -1; }
    void go_home(Car& c, bool count_trip) {
        if (c.bay >= 0 && bay_user[size_t(c.bay)] == int(&c - cars.data())) bay_user[size_t(c.bay)] = -1;
        if (c.bay2 >= 0 && bay_user[size_t(c.bay2)] == int(&c - cars.data())) bay_user[size_t(c.bay2)] = -1;
        drop_park_bay(c, int(&c - cars.data())); c.square_t = 0.0f;
        c.bay2 = -1;
        c.bay = -1; c.present = false; c.phase = Home; c.timer = home_stay(); c.path.reset(); c.next.reset();
        c.p_hidden = true; c.p_in_car = false; c.act = Act::None; c.dead = c.pdead = false; c.v = 0.0f; c.ghost = 0.0f; c.stand = 0.0f;
        c.abandoned = false; c.jl_backed = false; c.jl_room = false; c.jl_no_turn = c.jl_no_back = c.jl_no_park = 0.0f; c.jl_said = 0; c.jl_park_fail = c.jl_park_try = 0;
        c.rr_slow = c.rr_cool = 0.0f; c.rr_n = 0; c.q_by = -1;
        if (count_trip) ++n_trips;
    }
    void start_path(Car& c, std::shared_ptr<Path> P, float s = 0.0f) {
        if (man) { if (c.man_ticket) man->cancel(c.man_ticket); if (c.man.on) man->show(key_of(c), nullptr); }
        c.man_ticket = 0; c.man_pend.reset(); c.man_roll = false; c.man.end(); c.man_again = 0; c.man_rev = false; c.man_fail = 0; c.still_t = 0.0f;
        c.path = std::move(P); c.s = s; c.ev = 0; c.committed = false; c.stand = 0.0f; c.off_logged = c.wrong_logged = false; c.wrong_t = 0.0f;
        c.boxed = false; c.round_said = false; c.back_left = 0.0f; c.back_fail = false; c.pass_fail = 0;
        while (c.ev < c.path->ev.size() && c.path->ev[c.ev].s_conf < s) ++c.ev;
        const glm::vec3 p0 = c.pos, r0 = c.rear; const float y0 = c.yaw;
        glm::vec2 d; c.pos = path_at(*c.path, s, &d);
        c.yaw = yaw_of(c.path->rev ? -d : d);
        const glm::vec2 f = fwd_of(c.yaw); c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f); c.steer = 0.0f;
        // (a car already in the world is not put onto its new path's start if that is in another vehicle - it stood a
        //  little off its bay, squared up would be in the next one: it drives off from where it is - npc/vehicle_space.h)
        if (space && c.present && space->get(key_of(c)) && glm::distance(p0, c.pos) < 3.0f && !space->may_move(box_of(c))) { c.pos = p0; c.rear = r0; c.yaw = y0; }
    }
    void populate(uint32_t seed, int count) {
        rng.s = seed ? seed : 1u;
        cars.clear(); settled = false;
        for (int& u : bay_user) if (u >= 0) u = -1;
        if (!ok) return;
        count = std::clamp(count, 0, kMaxCommuters);
        float share = 0.0f; for (const auto& h : setup.homes) share += std::max(h.share, 0.0f);
        cars.resize(size_t(count));
        // (half the stays: the day already under way)
        for (int k = 0; k < count; ++k) {
            Car& c = cars[size_t(k)];
            float r = rng.uni() * share; c.home = 0;
            for (size_t h = 0; h < setup.homes.size(); ++h) { r -= std::max(setup.homes[h].share, 0.0f); if (r <= 0.0f) { c.home = int(h); break; } }
            c.work = 0;
            if (setup.work_share.size() > 1) {
                float tot = 0.0f; for (size_t w = 0; w < setup.work_share.size() && w < 4; ++w) if (w == 0 || work_bays[w] > 0) tot += setup.work_share[w];
                float wr = rng.uni() * tot;
                for (size_t w = 0; w < setup.work_share.size() && w < 4; ++w) { if (w > 0 && work_bays[w] <= 0) continue; wr -= setup.work_share[w]; if (wr <= 0.0f) { c.work = int(w); break; } }
            }
            int kind = car_kind_pick(rng.uni());
            if (kind == kTruck) kind = kSaloon;                   // (not into a bay)
            c.look = car_look(kind, uint8_t(rng.pick(256)));
            const uint8_t dress = rng.uni() < 0.6f ? 4 : 2;      // (npc.h Dress: Office, Civilian)
            c.plook = uint8_t((rng.pick(256) & 0x8F) | (dress << 4));
            c.factor = rng.range(0.86f, 1.06f); c.gap_t = rng.range(1.2f, 1.8f);
            const float roll = rng.uni();
            if (roll < 0.38f) {                                   // at work, the car in its bay
                c.bay = pick_bay(c.look, -1, false, c.work);
                if (c.bay < 0) { go_home(c, false); continue; }
                bay_user[size_t(c.bay)] = k;
                c.present = true; park_at_bay(c);
                c.phase = Inside; c.timer = rng.range(0.0f, work_stay() * (c.work > 0 ? 0.4f : 1.0f)); c.p_hidden = true;
            } else if (roll < 0.62f) {
                go_home(c, false); c.timer = rng.range(0.0f, c.timer * 0.6f);
                // (home has a car park of its own: half of those at home have their car standing there)
                if (has_own_park(c.home) && rng.uni() < 0.5f) {
                    const int hb = pick_bay(c.look, c.home);
                    if (hb >= 0) { c.bay = hb; bay_user[size_t(hb)] = k; c.present = true; park_at_bay(c); }
                }
            } else {                                              // on the way, somewhere along its route
                c.bay = pick_bay(c.look, -1, false, c.work);
                if (c.bay < 0) { go_home(c, false); continue; }
                bay_user[size_t(c.bay)] = k;
                const bool to_work = roll < 0.81f;
                const int hb = !to_work && has_own_park(c.home) ? pick_bay(c.look, c.home) : -1;
                auto P = to_work ? path_to_bay(c, c.bay) : hb >= 0 ? path_to_bay(c, hb, bay_geo[size_t(c.bay)].u_out, out_lane(c.bay)) : path_home(c, c.bay);
                if (!P) { go_home(c, false); continue; }
                if (hb >= 0) { bay_user[size_t(c.bay)] = -1; c.bay = hb; bay_user[size_t(hb)] = k; }
                // (not on top of a car put there already: further back along the way)
                float s = rng.range(0.05f, 0.85f) * P->len;
                bool placed = false;
                for (int t = 0; t < 12 && !placed; ++t, s -= 17.0f) {
                    if (s < 5.0f) break;
                    const glm::vec3 p = path_at(*P, s);
                    placed = true;
                    for (int o = 0; o < k && placed; ++o) if (cars[size_t(o)].present && glm::distance(cars[size_t(o)].pos, p) < 14.0f) placed = false;
                }
                if (!placed) { go_home(c, false); continue; }
                c.present = true; c.p_hidden = true; c.p_in_car = true;
                c.phase = to_work ? ToWork : ToHome;
                if (!to_work && hb < 0) { /* (it has left its bay already) */ bay_user[size_t(c.bay)] = -1; }
                start_path(c, P, s);
                c.v = std::min(10.0f, P->pts[path_idx(*P, s)].v);
                log_plan(k, c, *P, to_work ? "home -> tower" : "tower -> home");
            }
        }
    }

    // ------------------------------------------------------------ DRIVING
    struct Body { glm::vec3 p; glm::vec2 vel; float hl, hw; int car; bool walker; bool hole = false; };
    std::function<bool(glm::vec3, float)> solid;      // (set_solid)
    std::vector<Body> bodies;
    std::unordered_map<int64_t, std::vector<int>> grid;
    static int64_t gkey(int x, int z) { return (int64_t(x) << 32) ^ int64_t(uint32_t(z)); }
    static constexpr float kCell = 24.0f;
    std::vector<std::vector<std::pair<float, float>>> occ;       // per lane: (u, speed) of the commuters on it
    const std::vector<Commute::Other>* others = nullptr;

    // Where the body b lies on car c's path ahead (within `range`): metres along (centre to centre), or < 0.
    float on_path(const Car& c, glm::vec3 bp, float thr, float range, float* lat = nullptr) const {
        const Path& P = *c.path;
        size_t i = path_idx(P, c.s);
        float best_d = 1e9f, best_along = -1.0f;
        for (; i + 1 < P.pts.size(); ++i) {
            const PathPt& a = P.pts[i]; const PathPt& b = P.pts[i + 1];
            if (a.s - c.s > range) break;
            if (std::abs(a.p.y - bp.y) > 3.0f && std::abs(b.p.y - bp.y) > 3.0f) continue;
            const glm::vec2 qa = xz(a.p), ab = xz(b.p) - qa;
            const float t = std::clamp(glm::dot(xz(bp) - qa, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
            const float d = glm::length(xz(bp) - (qa + ab * t));
            if (d < best_d) { best_d = d; best_along = a.s + t * (b.s - a.s) - c.s; }
        }
        if (lat) *lat = best_d;
        return best_d < thr ? best_along : -1.0f;
    }
    // Where bp lies by car c's path ahead (within `range`): metres along (centre to centre) and metres to the RIGHT
    // of it. False when it is not beside the path's next `range` metres.
    bool by_path(const Car& c, glm::vec3 bp, float range, float& along, float& lat) const {
        const Path& P = *c.path;
        float best_d = 1e9f; bool got = false;
        for (size_t i = path_idx(P, c.s); i + 1 < P.pts.size(); ++i) {
            const PathPt& a = P.pts[i]; const PathPt& b = P.pts[i + 1];
            if (a.s - c.s > range) break;
            if (std::abs(a.p.y - bp.y) > 3.0f && std::abs(b.p.y - bp.y) > 3.0f) continue;
            const glm::vec2 qa = xz(a.p), ab = xz(b.p) - qa;
            const float l2 = glm::dot(ab, ab);
            if (l2 < 1e-6f) continue;
            const float t = std::clamp(glm::dot(xz(bp) - qa, ab) / l2, 0.0f, 1.0f);
            const glm::vec2 off = xz(bp) - (qa + ab * t);
            const float d = glm::length(off);
            if (d < best_d) { best_d = d; along = a.s + t * (b.s - a.s) - c.s; lat = glm::dot(off, glm::vec2(-ab.y, ab.x)) / std::sqrt(l2); got = true; }
        }
        return got;
    }
    // Does this body stand for good - a wreck, a car nobody sits in? (A commuter's: it is dead. Anything else: it
    // stands, and the one space of all vehicles has it as parked - not a bar of a red light or a gate: those are no vehicles.)
    bool stands_for_good(const Body& b) const {
        if (b.walker) return false;
        if (b.hole) return true;
        if (b.car >= 0) return cars[size_t(b.car)].dead;
        if (glm::length(b.vel) > 0.3f || !space) return false;
        std::vector<const VBox*> at;
        space->around(xz(b.p), 1.5f, at);
        for (const VBox* v : at) if ((v->flags & kVsParked) && !(v->flags & kVsPerson) && vs_sys(v->key) != VSys::None) return true;
        return fallen_at(b.p);
    }
    // Somebody LYING on the road (2026-12-03; the engine puts the fallen in the space as people with keys from 300000:
    // car_hits.cpp): he will not step aside. A car stops for him and - having stood three seconds - goes round him as
    // round a wreck (it waited behind him until the ambulance had been: a queue the length of the highway).
    bool fallen_at(glm::vec3 p) const {
        if (!space) return false;
        std::vector<const VBox*> at;
        space->around(xz(p), 1.5f, at);
        for (const VBox* v : at) if (vs_sys(v->key) == VSys::People && vs_index(v->key) >= 300000u) return true;
        return false;
    }
    // May car c go round what stands ahead in the strip `off` metres right of its path (left: < 0), over the next
    // `len` metres? Nothing in that strip, and nothing coming toward it down the strip within 110 m more.
    // (`hole`: the way round a hole, taken IN TURN - a car that moves the same way ahead in the strip is followed, not
    //  waited for: a file goes round, not one car at a time; and nobody swings out while another is on its way out
    //  between the line and the strip just ahead or beside: the head of a queue was passed on the verge by the cars
    //  behind it, boxed in, and carried to the hole's edge - where it could neither go round nor turn.)
    // (`mover`: told whether what takes the strip MOVES - a strip taken by something that stands is no strip at all)
    bool strip_free(const Car& c, float off, float len, float hw, bool hole = false, bool* mover = nullptr) const {
        if (mover) *mover = false;
        if (!space) return false;
        glm::vec2 pd; const glm::vec3 mid = path_at(*c.path, std::min(c.s + len * 0.5f, c.path->len), &pd);
        const float hl_me = kCarKind[car_kind(c.look)].half_l;
        std::vector<const VBox*> at;
        space->around(xz(mid), len * 0.5f + 125.0f, at);
        for (const VBox* v : at) {
            if (v->key == key_of(c) || (v->flags & kVsPerson) || vs_sys(v->key) == VSys::None) continue;
            float a = 0.0f, l = 0.0f;
            if (!by_path(c, glm::vec3(v->c.x, v->y, v->c.y), len + 115.0f, a, l)) continue;
            if (std::abs(l - off) > hw + v->hw + 0.5f) {
                if (hole && vs_sys(v->key) != VSys::Hazard && !(v->flags & kVsParked) && a > -2.0f && a < 12.0f &&
                    l > std::min(0.0f, off) - hw - v->hw && l < std::max(0.0f, off) + hw + v->hw && glm::length(v->vel) > 0.2f) { if (mover) *mover = true; return false; }      // (on its way out)
                continue;
            }
            if (hole && a > hl_me + v->hl + 2.5f && a < len + 6.0f) {                        // (ahead in the strip, the same way: followed)
                glm::vec2 d; path_at(*c.path, std::min(c.s + a, c.path->len), &d);
                if (glm::dot(v->vel, d) > 0.5f) continue;
            }
            if (a > -3.0f && a < len + 6.0f) { if (mover) *mover = glm::length(v->vel) > 0.3f; return false; }      // (in the strip)
            if (a >= len + 6.0f && a < len + 110.0f) {                                       // (coming down it)
                glm::vec2 d; path_at(*c.path, std::min(c.s + a, c.path->len), &d);
                if (glm::dot(v->vel, d) < -1.0f) { if (mover) *mover = true; return false; }
            }
        }
        return true;
    }
    // TURNING ROUND WHEN NO SIDE EVER CLEARS (2026-12-03; npc/turn_round.h; the item left open on 2026-12-02). A car
    // that has stood kTurnAfter seconds at something that stands for good - a wreck, a hole, a body - and found no strip
    // beside it free does what a driver does:
    //   1. it looks for the lane that runs the other way beside it (opposite_lane; none - a ramp, a one-way lane - or the
    //      two together narrower than a turn needs: it waits, and is taken off the road once nobody sees it, as before);
    //   2. it plans its NEW way from that lane before it moves: to where it was going, by a route that does not pass the
    //      place it is turning away from (plan's ban) - else back to where it came from (on its way to work: home; on its
    //      way home: a bay at work). No way either: it waits;
    //   3. it turns in three moves within the two lanes' width (turn_step; the guard refuses any move into anything) -
    //      or, where no player is near to see it, is simply on its new way;
    //   4. it drives the new way.
    static constexpr float kTurnAfter = 24.0f;
    const char* turn_why = "";            // (why begin_turn said no: the stuck log)
    bool turn_token_wait = false;            // (begin_turn said no only because another vehicle turns there now)
    bool opposite_lane(glm::vec3 p, glm::vec2 dir, float reach, int& lane, float& u) const {
        float best = reach; bool got = false;
        for (size_t j = 0; j < lanes.size(); ++j) {
            const Lane& L = lanes[j];
            for (size_t i = 0; i + 1 < L.p.size(); ++i) {
                if (std::abs(L.p[i].x - p.x) > 80.0f || std::abs(L.p[i].z - p.z) > 80.0f || std::abs(L.p[i].y - p.y) > 3.0f) continue;
                const glm::vec2 a = xz(L.p[i]), ab = xz(L.p[i + 1]) - a;
                const float l2 = glm::dot(ab, ab);
                if (l2 < 1e-6f || glm::dot(ab, dir) > -0.7f * std::sqrt(l2)) continue;
                const float t = std::clamp(glm::dot(xz(p) - a, ab) / l2, 0.0f, 1.0f);
                const float d = glm::distance(xz(p), a + ab * t);
                if (d < best) { best = d; lane = int(j); u = L.u[i] + t * std::sqrt(l2); got = true; }
            }
        }
        return got;
    }
    bool begin_turn(Car& c, int k, glm::vec3 held_at) {
        const Path& P = *c.path;
        turn_why = "not on a trip";
        if (c.phase != ToWork && c.phase != ToHome) return false;
        // (THE TURN TOKEN, npc/jam_ladder.h: one vehicle turns at a time within 30 m, of any system and either direction -
        //  the others give way and turn after it; turning out of a queue does not become the next deadlock)
        turn_why = "another vehicle turns here - it gives way";
        turn_token_wait = plans() && !man->turns().ask(key_of(c), xz(c.pos), man->now());
        if (turn_token_wait) return false;
        glm::vec2 d; const glm::vec3 on = path_at(P, c.s, &d);
        int ol = -1; float ou = 0.0f;
        turn_why = "no lane back beside it";
        if (!opposite_lane(on, d, 9.0f, ol, ou)) return false;
        glm::vec2 od; const glm::vec3 op = lane_at(lanes[size_t(ol)], ou, &od);
        const float half = 0.5f * glm::distance(xz(op), xz(on)) + 2.3f;
        turn_why = "the road too narrow for its length";
        if (!turn_fits(2.0f * half, 2.0f * kCarKind[car_kind(c.look)].half_l)) return false;
        // (the place it turns away from, on its own lane)
        float a2 = 0.0f, l2 = 0.0f;
        if (!by_path(c, held_at, 90.0f, a2, l2)) a2 = 10.0f;
        const PathPt& hp = P.pts[path_idx(P, std::min(c.s + std::max(a2, 0.0f), P.len))];
        ban_lane = hp.lane; ban_u = hp.lu;
        std::shared_ptr<Path> np; Phase ph = c.phase; int bay = c.bay; const char* what = "";
        const int il = setup.homes[size_t(c.home)].in_lane + 2;
        auto home_way = [&]() { std::vector<Seg> segs; return plan(ol, ou, il, lanes[size_t(il)].len, segs) ? make_path(segs, {}, c.factor) : nullptr; };
        if (c.phase == ToWork) {
            if (c.bay >= 0) np = path_to_bay(c, c.bay, ou, ol);
            what = "another way to work";
            if (!np) { np = home_way(); ph = ToHome; bay = -1; what = "back home"; }
        } else {
            if (home_bay(c.bay)) np = path_to_bay(c, c.bay, ou, ol);      // (to its bay in home's own car park)
            if (!np) { np = home_way(); bay = -1; }
            what = "another way home";
            if (!np) {
                const int b = pick_bay(c.look, -1, false, c.work);
                if (b >= 0) { np = path_to_bay(c, b, ou, ol); ph = ToWork; bay = b; what = "back to work"; }
            }
        }
        ban_lane = -1;
        turn_why = "no way to anywhere from the lane back";
        if (!np || np->pts.size() < 2) return false;
        c.turn_path = np; c.turn_phase = ph; c.turn_bay = bay;
        // (2026-12-03, the planner: seen, the turn is a PLAN - from where it stands, round the cars before and behind
        //  it, onto the lane that leads back; several moves by its own turning circle. No room: no turn, it waits.)
        if (plans() && c.near_) {
            bool no_goal = false;
            turn_why = "no free place on the lane back for its plan";
            if (!ask_plan(c, k, *np, 5.0f, kManTurn, 0, &no_goal)) { c.turn_path.reset(); return false; }
            c.passing = false; c.v = 0.0f;
            if (!c.turn_said) {
                c.turn_said = true; ++n_turned;
                char b[240]; std::snprintf(b, sizeof(b), "[commute] car %d turns round at (%.0f, %.0f): no way past what stands at (%.0f, %.0f) - %s (%.0f m); it plans its turn", k, double(c.pos.x), double(c.pos.z), double(held_at.x), double(held_at.z), what, double(np->len));
                log << b << '\n';
            }
            return true;
        }
        c.turn_p = 0.5f * (xz(op) + xz(on)); c.turn_d = d; c.turn_half = half;
        c.turning = true; c.turn_rev = false; c.turn_blocked = false; c.turn_adv = 0.0f; c.passing = false; c.v = 0.0f;
        c.turn.begin(yaw_of(-d), -1);
        if (!c.turn_said) {                    // (told once: a turn the guard held up and that is begun again is the same turn)
            c.turn_said = true; ++n_turned;
            char b[220]; std::snprintf(b, sizeof(b), "[commute] car %d turns round at (%.0f, %.0f): no way round what stands at (%.0f, %.0f) - %s (%.0f m)", k, double(c.pos.x), double(c.pos.z), double(held_at.x), double(held_at.z), what, double(np->len));
            log << b << '\n';
        }
        if (!c.near_) end_turn(c, k, true);          // (nobody near: it is on its new way)
        return true;
    }
    void end_turn(Car& c, int k, bool put) {
        c.turning = false; c.turn.on = false; c.block_t = 0.0f; c.v = 0.0f;
        c.turn_said = false; c.fail_said = false; c.pass_fail = 0; c.last_t = 0.0f; c.back_left = 0.0f; c.back_fail = false;
        std::shared_ptr<Path> np = std::move(c.turn_path); c.turn_path.reset();
        if (!np) return;
        if (c.turn_bay != c.bay) {
            if (c.bay >= 0 && bay_user[size_t(c.bay)] == k) bay_user[size_t(c.bay)] = -1;
            c.bay = c.turn_bay;
            if (c.bay >= 0) bay_user[size_t(c.bay)] = k;
        }
        c.phase = c.turn_phase;
        const glm::vec3 p0 = c.pos, r0 = c.rear; const float y0 = c.yaw, st = c.steer;
        start_path(c, np);
        c.yl = 0.0f; c.passing = false; c.ghost = 0.0f;
        // (seen: it drives on to its new way from where its turn left it - not put on the way's first point)
        if (!put) { c.pos = p0; c.rear = r0; c.yaw = y0; c.steer = st; }
    }
    // Is nothing behind this car on its lane within 16 m - is it the last of its queue?
    // (movers_only, 2026-12-05: only what can itself move away counts - a parked car or a wreck behind is a wall, not a
    //  queue that will drain: jam_leave asks it)
    bool last_in_queue(const Car& c, bool movers_only = false) const {
        glm::vec2 d; path_at(*c.path, c.s, &d);
        const glm::vec2 me = xz(c.pos);
        std::vector<const VBox*> at;
        space->around(me - d * 9.0f, 10.0f, at);
        for (const VBox* v : at) {
            if (v->key == key_of(c) || (v->flags & kVsPerson) || vs_sys(v->key) == VSys::None || vs_sys(v->key) == VSys::Hazard) continue;
            if (movers_only && (v->flags & kVsParked)) continue;
            const glm::vec2 r = v->c - me;
            const float a = glm::dot(r, d), l = glm::dot(r, glm::vec2(-d.y, d.x));
            if (a < -1.0f && a > -16.0f && std::abs(l) < 2.8f) return false;
        }
        return true;
    }
    // The head of a queue found no way round what stands at `at`: the road is closed there (once per place).
    //  (2026-12-03, round 4: once per place AND LANE. It was once per place: a crater across both lanes closed the lane of
    //   whoever came first, the other direction's lane never - its trips went on being planned through it, drove up,
    //   queued and turned. That was the queue that never drained.)
    //  (round 5 - CLOSED TOO EAGERLY: at a small crater one car's failed plan closed the lane, 58 turned back and 11
    //   went round. A lane is closed only when no way was found by THREE different cars, or for a minute by
    //   fewer (the head of a queue that cannot leave), AND nobody - of any system - got round there in the last
    //   minute (Manoeuvre::since_round). Until then the car that found none may turn round for itself (own_none).
    //   Somebody gets round a closed place: it is open again at once.)
    void note_block(const Car& c, glm::vec3 at) {
        const Path& P = *c.path;
        float a2 = 0.0f, l2 = 0.0f;
        if (!by_path(c, at, 90.0f, a2, l2)) a2 = 10.0f;
        const float bs = std::min(c.s + std::max(a2, 0.0f), P.len);
        const PathPt& hp = P.pts[path_idx(P, bs)];
        if (hp.lane < 0) return;
        for (const Block& B : blocks) if (!B.soft && B.lane == hp.lane && glm::distance(xz(B.pos), xz(at)) < 5.0f) return;
        { glm::vec2 dd; path_at(P, bs, &dd); if (man && man->since_round(xz(at), 15.0f, dd) < 600) return; }
        const int me = int(&c - cars.data());
        size_t di = doubts.size();
        for (size_t i = 0; i < doubts.size(); ++i) if (doubts[i].lane == hp.lane && glm::distance(xz(doubts[i].pos), xz(at)) < 5.0f) { di = i; break; }
        if (di == doubts.size()) {
            Doubt D; D.lane = hp.lane; D.lu = hp.lu; D.pos = at; D.t0 = D.t_last = clock; path_at(P, bs, &D.dir); doubts.push_back(D);
            char b[200]; std::snprintf(b, sizeof(b), "[commute] car %d finds no way round what stands at (%.0f, %.0f) on %s: not closed yet - others try, it may turn for itself", me, double(at.x), double(at.z), lanes[size_t(hp.lane)].name.c_str());
            log << b << '\n';
        }
        Doubt& D = doubts[di];
        D.t_last = clock;
        if (std::find(D.cars.begin(), D.cars.end(), me) == D.cars.end()) D.cars.push_back(me);
    }
    // (looked at every step: three cars found none over ten seconds, or a minute has gone by since the first did - and nobody got
    //  round in that time, or the doubt would be gone: went_round)
    void close_doubts() {
        for (size_t i = doubts.size(); i-- > 0;) {
            const Doubt& D = doubts[i];
            if (clock - D.t_last > 120.0f) { doubts.erase(doubts.begin() + long(i)); continue; }
            if (!(D.cars.size() >= 3 && clock - D.t0 >= 10.0f) && clock - D.t0 < 60.0f) continue;
            if (man && man->since_round(xz(D.pos), 15.0f, D.dir) < 600) { doubts.erase(doubts.begin() + long(i)); continue; }
            const int voters = int(D.cars.size()); const float over = clock - D.t0;
            Block B; B.lane = D.lane; B.lu = D.lu; B.pos = D.pos; B.dir = D.dir;
            doubts.erase(doubts.begin() + long(i));
            bool have = false;
            for (size_t j = blocks.size(); j-- > 0;) if (blocks[j].lane == B.lane && glm::distance(xz(blocks[j].pos), xz(B.pos)) < 12.0f) { if (blocks[j].soft) blocks.erase(blocks.begin() + long(j)); else have = true; }
            if (have) continue;
            blocks.push_back(B);
            if (centre) centre->close_road(glm::vec2(B.pos.x, B.pos.z), lanes[size_t(B.lane)].name);
            if (space) space->close_lane(xz(B.pos), B.dir, 1);
            char b[280]; std::snprintf(b, sizeof(b), "[commute] road closed at (%.0f, %.0f) on %s: no way round what stands there (%d cars found none over %.0f s, nobody got round) - new trips go another way or wait, the queue turns round from its back", double(B.pos.x), double(B.pos.z), lanes[size_t(B.lane)].name.c_str(), voters, double(over));
            log << b << '\n';
        }
    }
    void open_block(size_t i, const char* why) {
        char b[200]; std::snprintf(b, sizeof(b), "[commute] road open again at (%.0f, %.0f)%s", double(blocks[i].pos.x), double(blocks[i].pos.z), why);
        log << b << '\n';
        if (centre) centre->open_road(glm::vec2(blocks[i].pos.x, blocks[i].pos.z));
        if (space) space->open_lane(xz(blocks[i].pos), blocks[i].dir, 1);
        blocks.erase(blocks.begin() + long(i));
    }
    // This car got round what stood in its way: told to everybody (no lane is closed there for a minute), the doubts gone.
    void went_round(Car& c) {
        c.own_none = false;
        // (2026-12-05: the place of what it went round and the way it drove past it - Manoeuvre::note_round; only the
        //  doubts about THAT place in THAT direction go)
        const glm::vec2 at = (glm::dot(c.box_at, c.box_at) > 0.0f && glm::distance(xz(c.box_at), xz(c.pos)) < 70.0f) ? xz(c.box_at) : xz(c.pos);
        const glm::vec2 fw = fwd_of(c.yaw);
        if (man) man->note_round(at, fw);
        for (size_t i = doubts.size(); i-- > 0;) if (glm::distance(xz(doubts[i].pos), at) < 15.0f && glm::dot(doubts[i].dir, fw) > 0.5f) doubts.erase(doubts.begin() + long(i));
        ++n_round;
    }
    // ------------------------------------------------------------ THE JAM LADDER (npc/jam_ladder.h, 2026-12-05)
    // BACK: the place on its own way behind it where a turn in the road fits (a lane back beside it, wide enough) -
    // `along` metres behind; false: none within 90 m.
    // (2026-12-05, follow-up: and when no turn fits within 90 m but the searches for a place off the lane HERE failed -
    //  forest both sides of the road - it backs 25 m to look again from there: a car is left in the lane only when it
    //  truly cannot move. `room_only`: that second answer.)
    bool back_spot(const Car& c, float& along, bool* room_only = nullptr) const {
        const Path& P = *c.path;
        if (room_only) *room_only = false;
        for (float a = 15.0f; a <= 90.0f && c.s - a > 1.0f; a += 5.0f) {
            glm::vec2 d; const glm::vec3 on = path_at(P, c.s - a, &d);
            int ol = -1; float ou = 0.0f;
            if (!opposite_lane(on, d, 9.0f, ol, ou)) continue;
            const glm::vec3 op = lane_at(lanes[size_t(ol)], ou);
            if (!turn_fits(glm::distance(xz(op), xz(on)) + 4.6f, 2.0f * kCarKind[car_kind(c.look)].half_l)) continue;
            along = a; return true;
        }
        if (c.jl_park_fail >= 2 && c.s > 12.0f) { along = std::min(25.0f, c.s - 1.0f); if (room_only) *room_only = true; return true; }
        return false;
    }
    // How far p is from the middle of the nearest lane at about its height (Commute::lane_dist).
    float lane_dist(glm::vec3 p) const {
        float best = 1e9f;
        for (const Lane& L : lanes) {
            const size_t n = L.p.size();
            for (size_t i = 0; i + 1 < n; ++i) {
                const glm::vec3& a = L.p[i]; const glm::vec3& b = L.p[i + 1];
                if (std::abs(a.x - p.x) > 40.0f || std::abs(a.z - p.z) > 40.0f || std::abs(a.y - p.y) > 4.0f) continue;
                const glm::vec2 ab = xz(b) - xz(a); const float l2 = glm::dot(ab, ab);
                const float t = l2 > 1e-6f ? std::clamp(glm::dot(xz(p) - xz(a), ab) / l2, 0.0f, 1.0f) : 0.0f;
                best = std::min(best, glm::distance(xz(p), xz(a) + ab * t));
            }
        }
        return best;
    }
    // PARK: a free place off the lane - right of its way, the car's middle 3.6 - 5.8 m from its lane's, on ground a car
    // may stand on (the planner's square: the land as drawn, slopes, water, colliders, everything that stands) - and a
    // plan to drive there. False: none.
    bool ask_park(Car& c, int k) {
        if (!man->may_build()) return false;
        const Path& P = *c.path; const CarGeom g = geom_of(c);
        // IN A CAR PARK (2026-12-10: a commuter stood across a bay line at the shopping centre - a place "off the lane" there
        // is a row of bays, and the rung parked along the aisle over two of them): only a free bay, on its own place and
        // heading. None free near: no park (the ladder's other rungs).
        {
            bool in_park = false;
            for (size_t b = 0; b < setup.bays.size() && !in_park; ++b)
                in_park = bay_user[b] != -2 && setup.bays[b].aisle >= 0 && std::abs(setup.bays[b].p.y - c.pos.y) < 3.0f && glm::distance(xz(setup.bays[b].p), xz(c.pos)) < 30.0f;
            if (in_park) {
                int best = -1; float bd = 40.0f;
                for (size_t b = 0; b < setup.bays.size(); ++b) {
                    if (bay_user[b] != -1 || std::abs(setup.bays[b].p.y - c.pos.y) > 3.0f) continue;
                    const float d = glm::distance(xz(setup.bays[b].p), xz(c.pos));
                    if (d < bd && d > 3.0f) { bd = d; best = int(b); }
                }
                if (best < 0) return false;
                const CommuteSetup::Bay& B = setup.bays[size_t(best)];
                const CarPose goal{ xz(B.p), B.yaw };
                auto G = paint(c, xz(c.pos), goal.p, false);
                if (!G->inside(goal.p) || !G->free(goal, g, 0.2f) || !space->free(vs_box(key_of(c), B.p, B.yaw, g.hl, g.hw, 0.0f), 0.3f)) return false;
                PlanRequest rq; rq.car = g; rq.start = CarPose{ xz(c.pos), c.yaw }; rq.goal = goal; rq.max_nodes = 16000;
                rq.end_any_gear = true; rq.tol_yaw = 0.12f;      // (squarely in the bay: square_into puts it on the bay's own place at the end)
                c.man_ticket = man->ask(G, rq); c.man_kind = kManPark; c.man_goal_s = c.s; c.man_key = 0;
                bay_user[size_t(best)] = k; c.park_bay = best;
                if (man->logging()) { char b[200]; std::snprintf(b, sizeof(b), "[plan] commuter %d at (%.1f, %.1f) asks a way into the free bay %d at (%.1f, %.1f): ticket %d", k, double(c.pos.x), double(c.pos.z), best, double(goal.p.x), double(goal.p.y), c.man_ticket); man->say(b); }
                return true;
            }
        }
        auto G = paint(c, xz(c.pos), xz(path_at(P, std::min(c.s + 14.0f, P.len))), false);
        // (the places it may try, in order; a search that found no way to one moves the start on - jl_park_try - so the
        //  next ask tries the next place: until 2026-12-05 the same unreachable place was asked every few seconds)
        static const float kAlong[] = { 4.0f, 9.0f, 0.0f, 14.0f, -5.0f, 19.0f, -10.0f, 24.0f, -15.0f };
        const float kOff[] = { 3.8f, 4.8f, 5.8f, 7.0f, -3.8f - 2.0f * lane_off, -5.0f - 2.0f * lane_off, -6.4f - 2.0f * lane_off };
        constexpr int kNA = 9, kNO = 7, kN = kNA * kNO;
        for (int i = 0; i < kN; ++i) {
            const int j = (i + int(c.jl_park_try)) % kN;
            const float a = kAlong[j / kNO], off = kOff[j % kNO];
            const float s = c.s + a;
            if (s < 0.0f || s > P.len) continue;
            glm::vec2 d; const glm::vec3 p = path_at(P, s, &d);
            if (std::abs(p.y - c.pos.y) > 3.0f) continue;
            {   // (right of its way first; then beyond the lane on its left - beyond the other direction's lane too)
                const CarPose goal{ xz(p) + glm::vec2(-d.y, d.x) * off, yaw_of(d) };
                if (!G->inside(goal.p) || !G->free(goal, g, 0.3f)) continue;
                if (lane_dist(glm::vec3(goal.p.x, p.y, goal.p.y)) < 3.6f) continue;      // (off EVERY lane: not in another road's lane beside it)
                if (!space->free(vs_box(key_of(c), glm::vec3(goal.p.x, p.y, goal.p.y), goal.yaw, g.hl, g.hw, 0.0f), 0.4f)) continue;
                c.jl_park_try = uint8_t((j + 1) % kN);      // (a failure asks the next one)
                PlanRequest rq; rq.car = g; rq.start = CarPose{ xz(c.pos), c.yaw }; rq.goal = goal; rq.max_nodes = 16000;
                rq.end_any_gear = true; rq.tol_yaw = 0.5f;      // (parked is parked: backed in, or a little askew)
                c.man_ticket = man->ask(G, rq); c.man_kind = kManPark; c.man_goal_s = c.s; c.man_key = 0;
                if (man->logging()) { char b[200]; std::snprintf(b, sizeof(b), "[plan] commuter %d at (%.1f, %.1f) asks a way to park off the lane at (%.1f, %.1f): ticket %d", k, double(c.pos.x), double(c.pos.z), double(goal.p.x), double(goal.p.y), c.man_ticket); man->say(b); }
                return true;
            }
        }
        return false;
    }
    // Parked off the lane: the driver gets out and walks away along the verge, the way he came; the car stands there
    // (parked in the space: the guard keeps everybody out of it, it holds nobody's lane) until nobody sees it.
    // in_lane: the car could not move at all (no place off the lane it could reach, search after search): it is left
    // where it stands as a wreck (c.dead) - the others pass it as a wreck, the recovery trucks tow it (works_world).
    void begin_on_foot(Car& c, int k, bool in_lane = false) {
        c.abandoned = true; c.v = 0.0f; c.passing = false; c.turning = false;
        if (in_lane) { c.dead = true; c.gone_t = 0.0f; }
        if (!in_lane && c.park_bay >= 0) square_into(c, c.park_bay);      // (the park rung in a car park: squarely in the bay it was given)
        if (in_lane) drop_park_bay(c, k);
        if (c.bay >= 0 && bay_user[size_t(c.bay)] == k) bay_user[size_t(c.bay)] = -1;
        c.bay = -1;
        const glm::vec2 f = fwd_of(c.yaw), left(f.y, -f.x);
        c.p_pos = c.pos + glm::vec3(left.x, 0.0f, left.y) * 1.35f; c.p_hidden = false; c.p_in_car = false; c.p_v = 1.3f;
        c.walk.clear(); c.walk.push_back(c.p_pos);
        const glm::vec2 right(-f.y, f.x);
        c.walk.push_back(c.pos + glm::vec3(right.x, 0.0f, right.y) * 2.2f - glm::vec3(f.x, 0.0f, f.y) * 4.0f);      // (round its back to the verge side)
        const Path& P = *c.path;
        for (float a = 10.0f; a <= 120.0f && c.s - a > 0.0f; a += 10.0f) { glm::vec2 d; const glm::vec3 q = path_at(P, c.s - a, &d); c.walk.push_back(q + glm::vec3(-d.y, 0.0f, d.x) * 5.0f); }
        c.walk_s = 0.0f;
        ++n_parked;
        char b[220]; std::snprintf(b, sizeof(b), in_lane ? "[jam] car %d at (%.0f, %.0f) cannot move at all after %.0f s - its driver leaves it as a wreck for the recovery truck and walks" : "[jam] car %d parked off the lane at (%.0f, %.0f) after %.0f s - its driver gets out and walks", k, double(c.pos.x), double(c.pos.z), double(c.still_t)); log << b << '\n';
        publish(c); publish_person(c);
    }
    void step_on_foot(Car& c, int k, float dt) {
        (void)k;
        c.v = 0.0f;
        if (!c.p_hidden && c.walk.size() >= 2) {
            c.walk_s += c.p_v * dt;
            float s = c.walk_s; size_t i = 0;
            while (i + 1 < c.walk.size() && s > glm::distance(xz(c.walk[i]), xz(c.walk[i + 1]))) { s -= glm::distance(xz(c.walk[i]), xz(c.walk[i + 1])); ++i; }
            if (i + 1 >= c.walk.size()) c.p_hidden = true;      // (gone off on foot)
            else {
                const glm::vec2 seg = xz(c.walk[i + 1]) - xz(c.walk[i]);
                const float L = std::max(glm::length(seg), 1e-3f);
                const glm::vec3 np = glm::mix(c.walk[i], c.walk[i + 1], s / L);
                c.p_pos = glm::vec3(np.x, c.walk[i].y + (c.walk[i + 1].y - c.walk[i].y) * (s / L), np.z);
                c.p_yaw = yaw_of(seg / L);
            }
        }
        publish(c); publish_person(c);
        if (c.p_hidden && !seen(c.pos, 300.0f)) go_home(c, false);      // (nobody sees it: the car is gone too - collected)
    }
    int n_parked = 0, n_backed = 0, n_ladder_turn = 0;
    static constexpr float kJamLeaveBoxed = 300.0f;      // (THE JAM LADDER: a car that cannot move, with movers behind it, is left after this)
    // The closed place on this car's way, on the LANE its way takes there (a place closed in the lane beside it - a hole
    // in the other direction's lane - is not on its way), within `range` ahead; `along`: how far.
    const Block* block_ahead(const Car& c, float range, float* along = nullptr, bool soft_too = false) const {
        const Path& P = *c.path;
        for (const Block& b : blocks) {
            if (b.soft && !soft_too) continue;
            float a = 0.0f, l = 0.0f;
            if (!by_path(c, b.pos, range, a, l) || a <= 0.0f || std::abs(l) >= 4.0f) continue;
            if (P.pts[path_idx(P, std::min(c.s + a, P.len))].lane != b.lane) continue;
            if (along) *along = a;
            return &b;
        }
        return nullptr;
    }
    // One step of the turn (true never: it is not at its way's end).
    void step_turn(Car& c, int k, float dt) {
        const float hl = kCarKind[car_kind(c.look)].half_l, hw = kCarKind[car_kind(c.look)].half_w;
        const TurnCmd t = turn_step(c.turn, xz(c.pos), c.yaw, c.turn_p, c.turn_d, -c.turn_half, c.turn_half, hl, hw, kMaxSteer, c.turn_blocked, c.turn_adv, dt);
        if (t.done || t.failed) {
            if (t.failed) { c.turning = false; c.turn.on = false; c.turn_path.reset(); c.block_t = -40.0f; c.v = 0.0f; if (!c.fail_said) { c.fail_said = true; log << "[commute] car " << k << " could not turn round where it stands: waits\n"; } }
            else end_turn(c, k, false);
            return;
        }
        if (t.reverse != c.turn_rev) { c.v = 0.0f; c.turn_rev = t.reverse; }
        const glm::vec3 g_pos = c.pos, g_rear = c.rear; const float g_yaw = c.yaw;
        float sp = c.v;
        sp = std::max(0.0f, sp + std::clamp(t.v - sp, -kBrake * dt, kAccel * dt));
        c.steer += std::clamp(t.steer - c.steer, -kSteerRate * dt, kSteerRate * dt);
        const float v = t.reverse ? -sp : sp;
        c.yaw = wrap_pi(c.yaw + v / kWheelbase * std::tan(c.steer) * dt);
        const glm::vec2 f = fwd_of(c.yaw);
        c.rear.x += f.x * v * dt; c.rear.z += f.y * v * dt; c.v = sp;
        c.pos.x = c.rear.x + f.x * kWheelbase * 0.5f; c.pos.z = c.rear.z + f.y * kWheelbase * 0.5f;
        bool ok = true;
        if (space) {
            ok = space->may_move(box_of(c), &c.gblock);
            space->note_blocked(key_of(c), !ok, dt);
            if (!ok) { c.pos = g_pos; c.rear = g_rear; c.yaw = g_yaw; c.v = 0.0f; }
        }
        c.turn_blocked = !ok; c.turn_adv = glm::distance(xz(c.pos), xz(g_pos));
    }
    // ------------------------------------------------------------ A PLANNED MANOEUVRE (2026-12-03; npc/manoeuvre.h)
    // The way round what stands, the turn in the road and the way back onto its route are PLANS: a path the car can
    // really drive - by its own turning circle, forward and backward, clear of everything that stands - from where it
    // is to a pose on its route beyond the thing (a car that turns off at a junction: on the road it turns into), or
    // onto the lane that leads back. The planner is the one all vehicle systems share (World's); a plan is asked for
    // (ask_plan), comes a few ticks later (the budget), is driven by step_man with the car's own bicycle model, and
    // THE GUARD keeps the last word at every step. No plan: the old rule (the sideways distance) is not used any
    // more - the place counts toward "the road is closed here", and the queue turns round.
    // VIBE_NO_PLAN=1: as before the planner. VIBE_LOG_PLAN=1: every plan asked, found, driven, given up.
    Manoeuvre* man = nullptr; PlanLand land;
    int n_pushed = 0;
    std::vector<int> cleared;                     // wrecks taken off the road unseen since last asked (their view numbers: 2 k) - Commute::wrecks_cleared
    int n_round = 0, n_turn_own = 0;                 // (ways round driven to their end; cars that turned for themselves at a place not closed)
    static inline const bool kNoPlan = std::getenv("VIBE_NO_PLAN") != nullptr;
    enum : uint8_t { kManRound = 1, kManTurn = 2, kManFree = 3, kManBack = 4, kManPark = 5 };      // (Back, Park: THE JAM LADDER's rungs)
    bool plans() const { return man && space && !kNoPlan; }
    CarGeom geom_of(const Car& c) const {
        CarGeom g; g.wheelbase = kWheelbase; g.max_steer = kMaxSteer;
        g.hl = kCarKind[car_kind(c.look)].half_l * kVsBodyL; g.hw = kCarKind[car_kind(c.look)].half_w * kVsBodyW;
        return g;
    }
    // The square of ground a plan is made on: every lane near as asphalt (3.7 m each side of its line: its own
    // width and the lane beside it), 1.6 m of verge, the grass out to where a car may go to get round a hole
    // (npc/hazard.h kOffRoad) - nothing beyond; then the land (what stands, slopes, water) and everything that
    // stands in the one space of all vehicles.
    static constexpr uint64_t kWideKey = 0x8000000000000000ull;      // (a place's name with this bit: the WIDE square was tried there - look_round)
    std::shared_ptr<PlanGrid> paint(const Car& c, glm::vec2 a, glm::vec2 b, bool wide) const {
        auto G = std::make_shared<PlanGrid>();
        const glm::vec2 mid = 0.5f * (a + b);
        const float half = std::clamp(0.5f * glm::distance(a, b) + 20.0f, 26.0f, 46.0f);
        G->reset(mid, half, 0.4f, kSurfNoGo);
        const float reach = half + kOffRoad + 11.0f;
        for (const Lane& L : lanes) {
            glm::vec2 wide_at(1e9f);
            for (size_t i = 0; i + 1 < L.p.size(); ++i) {
                const glm::vec3& p = L.p[i];
                if (std::abs(p.x - mid.x) > reach || std::abs(p.z - mid.y) > reach || std::abs(p.y - c.pos.y) > 3.0f) continue;
                G->lay_disc(xz(p), kOffRoad - 1.9f, kSurfGrass);
                // (and rough ground as far again: a crater that takes the whole road and both verges is passed over the
                //  field beside it, where the land lets a car drive at all - paint_land: no steep bank, no water, nothing that stands)
                if (wide && glm::distance(xz(p), wide_at) > 6.0f) { wide_at = xz(p); G->lay_disc(wide_at, kOffRoad + 11.0f, kSurfRough); }
                const glm::vec2 q0 = xz(p), q1 = xz(L.p[i + 1]);
                const int n = std::max(1, int(std::ceil(glm::distance(q0, q1) / 1.2f)));
                for (int j = 0; j < n; ++j) {
                    const glm::vec2 q = glm::mix(q0, q1, float(j) / float(n));
                    G->lay_disc(q, 5.3f, kSurfVerge);
                    G->lay_disc(q, 3.7f, kSurfRoad);
                }
            }
        }
        PlanLand L = land;
        if (!L.boxes && !L.solid && solid) L.solid = solid;
        paint_land(*G, L, c.pos.y);
        G->block_space(*space, key_of(c), c.pos.y);
        // (the holes as the commuters are told them - out to the foot of the rim; the same ones the space has, where it has them)
        for (const Body& b : bodies) {
            if (!b.hole || std::abs(b.p.x - mid.x) > half + 8.0f || std::abs(b.p.z - mid.y) > half + 8.0f || std::abs(b.p.y - c.pos.y) > 3.0f) continue;
            G->cost_disc(xz(b.p), std::max(b.hl, b.hw) * 1.5f, kSurfRough);
            G->block_box(xz(b.p), 0.0f, b.hl, b.hw);
        }
        const CarGeom g = geom_of(c);
        G->free_box(xz(c.pos), c.yaw, g.hl + 0.2f, g.hw + 0.1f);
        G->finish();
        return G;
    }
    // Asks for a way from where the car stands to a pose on `to` - its own path, or the path it drives after a turn -
    // at least `from_s` along it (the first place there that is free). False: no square may be painted this tick
    // (ask again), or there is no free place to come out at (`no_goal`).
    // (`from`: the pose the plan begins at when that is not where the car is now - it still rolls up to the thing and
    //  will be THERE when the plan has come: look_round, "WITHOUT A STOP")
    bool ask_plan(Car& c, int k, const Path& to, float from_s, uint8_t kind, uint64_t key, bool* no_goal = nullptr, const CarPose* from = nullptr) {
        if (no_goal) *no_goal = false;
        if (!plans() || !man->may_build()) return false;
        const CarGeom g = geom_of(c);
        const CarPose start = from ? *from : CarPose{ xz(c.pos), c.yaw };
        const glm::vec3 far_p = path_at(to, std::min(from_s + 14.0f, to.len));
        const auto t0 = std::chrono::steady_clock::now();
        auto G = paint(c, start.p, xz(far_p), (key & kWideKey) != 0);
        if (from) { G->free_box(start.p, start.yaw, g.hl + 0.2f, g.hw + 0.1f); G->finish(); }
        const double paint_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        man->painted(paint_ms);
        // VIBE_DUMP_PLAN=<n>: the squares painted for a way round after the first n (twelve of them), as letters in the
        // log with the ticket: # no-go, . asphalt, : verge, , grass, ~ rough; C the car, G the goal asked (none: no free
        // place to come out at); the middles of what stands in the space: t traffic, c commuter, q lorry, B a bar, p on foot, H a hole
        static const int kDump = std::getenv("VIBE_DUMP_PLAN") ? std::atoi(std::getenv("VIBE_DUMP_PLAN")) : -1; static int dumped = 0;
        auto dump = [&](const CarPose* goal, int ticket) {
            if (kDump < 0 || kind != kManRound) return;
            if (++dumped <= kDump || dumped > kDump + 12) return;
            char b[220]; std::snprintf(b, sizeof(b), "[plan] the square of commuter %d (ticket %d, %s) round (%.1f, %.1f), half %.1f m, 0.8 m a letter (x to the right, z down), car at (%.1f, %.1f) yaw %.2f:", k, ticket, goal ? "goal G" : "NO GOAL", double(G->centre().x), double(G->centre().y), double(G->half()), double(c.pos.x), double(c.pos.z), double(c.yaw)); log << b << '\n';
            std::vector<const VBox*> nb; space->around(G->centre(), G->half() * 1.5f, nb);
            for (int z = 0; z < G->n(); z += 2) {
                std::string row;
                for (int x = 0; x < G->n(); x += 2) {
                    const uint8_t sf = G->cell(x, z);
                    const glm::vec2 q = G->cell_at(x, z);
                    char ch = sf == kSurfNoGo ? '#' : sf <= kSurfRoad ? '.' : sf <= kSurfVerge ? ':' : sf <= kSurfGrass ? ',' : '~';
                    for (const VBox* o : nb) if (o->key != key_of(c) && glm::distance(q, o->c) < 0.6f) { const VSys sy = vs_sys(o->key); ch = (o->flags & kVsPerson) ? 'p' : sy == VSys::Traffic ? 't' : sy == VSys::Commute ? 'c' : sy == VSys::Quarry ? 'q' : sy == VSys::None ? 'B' : sy == VSys::Hazard ? 'H' : 'v'; }
                    if (goal && glm::distance(q, goal->p) < 0.6f) ch = 'G';
                    if (glm::distance(q, xz(c.pos)) < 0.6f) ch = 'C';
                    row += ch;
                }
                log << "[plan] " << row << '\n';
            }
        };
        for (float more : { 0.0f, 4.0f, 9.0f, 15.0f, 23.0f, 33.0f }) {
            const float s = from_s + more;
            if (s > to.len - 1.0f) break;
            glm::vec2 d; const glm::vec3 p = path_at(to, s, &d);
            if (std::abs(p.y - c.pos.y) > 3.0f) continue;
            const CarPose goal{ xz(p), yaw_of(d) };
            if (!G->free(goal, g, 0.25f)) continue;
            PlanRequest rq; rq.car = g; rq.start = start; rq.goal = goal; rq.max_nodes = 16000;
            // (FURTHER GOALS, 2026-12-04: the free poses 4, 9 and 15 m further along the same way - the first free pose
            //  behind a hole is often too close behind it to swing back onto the line in one sweep: npc/manoeuvre.h)
            for (float fm : { 4.0f, 9.0f, 15.0f }) {
                if (kind == kManTurn || kind == kManBack) break;      // (a turn in the road - or a backing up to turn - ends where it was asked to: not a loop over the grass to a pose further on)
                const float s2 = s + fm;
                if (s2 > to.len - 1.0f) break;
                glm::vec2 d2; const glm::vec3 p2 = path_at(to, s2, &d2);
                if (std::abs(p2.y - c.pos.y) > 3.0f || !G->inside(xz(p2))) continue;
                const CarPose g2{ xz(p2), yaw_of(d2) };
                if (!G->free(g2, g, 0.25f)) continue;
                c.man_alt_s[rq.n_alt] = s2; rq.alt[rq.n_alt++] = g2;
            }
            c.man_ticket = man->ask(G, rq); c.man_kind = kind; c.man_goal_s = s; c.man_key = key;
            dump(&goal, c.man_ticket);
            if (man->logging()) {
                char b[240]; std::snprintf(b, sizeof(b), "[plan] commuter %d at (%.1f, %.1f) asks a way %s to (%.1f, %.1f), %.0f m on: ticket %d (the square painted in %.2f ms)", k, double(c.pos.x), double(c.pos.z),
                                           kind == kManTurn ? "round in the road" : kind == kManFree ? "back onto its route" : "round what stands", double(p.x), double(p.z), double(glm::distance(xz(p), xz(c.pos))), c.man_ticket, paint_ms);
                man->say(b);
            }
            return true;
        }
        dump(nullptr, 0);
        if (no_goal) *no_goal = true;
        return false;
    }
    int n_planned = 0, n_plan_fail = 0, n_plan_end = 0, n_rerouted = 0, n_early = 0;
    int n_queue_reroute = 0;      // (ANOTHER ROUTE OUT OF A LONG QUEUE)
    int n_chose_wait = 0;                        // (cars that weighed another route against a busy passage's queue and stayed)
    int n_reassessed = 0, n_joined = 0;          // (plans changed for the direct way while driven; plans begun without a stop)
    static inline const bool kNoReassess = std::getenv("VIBE_NO_REASSESS") != nullptr;      // (VIBE_NO_REASSESS=1: a plan is driven as it was made, and asked standing - for a count without)
    static inline const bool kNoLadder = std::getenv("VIBE_NO_LADDER") != nullptr;      // VIBE_NO_LADDER=1: the jam ladder off (turn / back up / park and walk by patience) - for a count without it
    // Does something come along the way that ends at `p` heading `dir` - within `range` behind p, in that lane?
    bool coming(glm::vec2 p, glm::vec2 dir, float range, uint32_t self) const {
        std::vector<const VBox*> at;
        space->around(p - dir * (range * 0.5f), range * 0.5f + 4.0f, at);
        for (const VBox* v : at) {
            if (v->key == self || (v->flags & (kVsPerson | kVsParked)) || vs_sys(v->key) == VSys::None) continue;
            const glm::vec2 r = p - v->c;
            const float a = glm::dot(r, dir), l = std::abs(glm::dot(r, glm::vec2(-dir.y, dir.x)));
            if (a > -2.0f && a < range && l < 2.6f && glm::dot(v->vel, dir) > 1.5f && a < glm::dot(v->vel, dir) * 6.0f + 12.0f) return true;
        }
        return false;
    }
    // A plan has come (or a proven one is taken from `join`): the car drives it from now. False: it is not where
    // the plan begins any more (it was moved up meanwhile) - asked again.
    bool begin_man(Car& c, int k, std::shared_ptr<const Plan> pl, int join, bool proven) {
        const PlanPt& q = pl->pts[size_t(join)];
        if (glm::distance(q.mid, xz(c.pos)) > 1.0f || std::abs(wrap_pi(q.yaw - c.yaw)) > 0.35f) { c.man_look = 0.5f; return false; }
        const glm::vec2 f = fwd_of(c.yaw); c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f);
        if (!c.near_) c.steer = 0.0f;
        if (!proven && pl->goal_i >= 1 && pl->goal_i <= 3) c.man_goal_s = c.man_alt_s[pl->goal_i - 1];      // (it ends at one of the further goals)
        c.man.begin(pl, join); c.man_rev = q.rev; c.man_blocked = false; c.man_held = 0.0f; c.man_again = 0; c.man_brake = false;
        c.man_re = 0.3f; c.man_fresh = 1.5f; c.man_pend.reset();
        c.passing = false; c.back_left = 0.0f; c.back_hold = 0.0f; c.yl = 0.0f; c.stand = 0.0f;
        man->show(key_of(c), pl, c.man_kind == kManRound);      // (a way round is its own while it is driven: the bar across the other lane)
        if (c.man_kind == kManRound && c.man_key) man->prove(c.man_key & ~kWideKey, pl);      // (the queue behind takes the same way; forgotten again if it cannot be driven)
        ++n_planned;
        if (!c.man_said || man->logging()) {
            c.man_said = true;
            static const char* kWhat[] = { "", "round what stands", "round in the road", "back onto its route" };
            char b[260]; std::snprintf(b, sizeof(b), "[commute] car %d at (%.0f, %.0f) drives a planned way %s: %.1f m, %.1f m of it backing, %d changes of gear%s", k, double(c.pos.x), double(c.pos.z),
                                       kWhat[std::min<int>(c.man_kind, 3)], double(pl->length - q.s), double(pl->backed), pl->cusps, proven ? " (the way the car before it proved)" : "");
            log << b << '\n';
        }
        return true;
    }
    // The plan is over: driven to its end (ok), or given up where the car stands.
    void end_man(Car& c, int k, bool ok, const char* why = "") {
        man->show(key_of(c), nullptr);
        const uint8_t kind = c.man_kind;
        c.man.end(); c.man_rev = false; c.man_blocked = false; c.man_held = 0.0f; c.man_brake = false;
        if (!ok) {
            // (given up half way - out on the grass, or across the road: it asks again from where it stands, to the same end)
            ++n_plan_fail; ++c.man_fail; c.v = 0.0f; c.man_again = kind; c.man_look = 1.0f;
            if (kind == kManRound && c.man_key) man->forget(c.man_key & ~kWideKey);
            if (man->logging()) { char b[200]; std::snprintf(b, sizeof(b), "[plan] commuter %d gives its plan up at (%.1f, %.1f): %s", k, double(c.pos.x), double(c.pos.z), why); man->say(b); }
            return;
        }
        ++n_plan_end;
        const float gs = c.man_goal_s;
        if (kind == kManTurn) end_turn(c, k, false);
        else if (kind == kManPark) { begin_on_foot(c, k); return; }
        else if (kind == kManBack) { c.jl_backed = true; c.jl_no_turn = 0.0f; man->turns().drop(key_of(c)); }
        else if (kind == kManRound) { went_round(c); for (HoleGate& G : gates) if (glm::distance(xz(G.p), xz(c.pos)) < 80.0f) { ++G.passed; break; } }
        const Path& P = *c.path;
        c.s = std::min(gs, P.len);
        while (c.ev < P.ev.size() && P.ev[c.ev].s_conf < c.s) ++c.ev;
        c.committed = false; c.pass_fail = 0; c.man_fail = 0; c.man_again = 0; c.block_t = 0.0f; c.stand = 0.0f; c.man_said = false;
        c.boxed = false; c.round_said = false; c.back_fail = false; c.yl = 0.0f; c.passing = false; c.stuck_said = 0;
    }
    // One step of a planned manoeuvre.
    void step_man(Car& c, int k, float dt) {
        const CarGeom g = geom_of(c);
        if (c.man_kind == kManRound) man->passages().hold(key_of(c));
        // what stands or moves on the plan ahead (of any system): followed, stopped for
        float v_cap = 1e9f; bool held_still = false;
        { const ManLook lk = man_look(*space, box_of(c), c.man, c.v); v_cap = lk.cap; held_still = lk.held_still; }      // (people first: npc/manoeuvre.h man_look)
        // (something has come to stand on its plan: after 4 s the plan is given up and made again round it)
        c.man_held = (held_still && c.v < 0.2f) ? c.man_held + dt : std::max(0.0f, c.man_held - dt);
        if (c.man_held > 4.0f) { end_man(c, k, false, "something stands on it now"); publish(c); return; }
        // THE PLAN IS LOOKED AT AGAIN WHILE IT IS DRIVEN (2026-12-04, the owner: "assess the situation more often";
        // npc/manoeuvre.h man_reassess): three times a second, a car whose plan still has a stop and a move backward in
        // it asks whether there is a direct way to the plan's end from where it is NOW - on the plan's square, and
        // every second and a half on a freshly painted one (what stood there when the plan was made may have gone) -
        // clear of everything that is in the one space now. Then it drives that, forward, without the stop.
        if (c.man_kind != kManTurn && (c.man_re -= dt) <= 0.0f) {
            c.man_re = 0.3f;
            c.man_fresh -= 0.3f;
            if (man_cusp_ahead(c.man) && !kNoReassess) {
                const VBox me = box_of(c);
                const auto clear_now = [&](const Plan& np) {
                    ManFollow tmp; tmp.begin(std::make_shared<const Plan>(np));
                    const VehicleSpace::Hit h = space->sweep(me, [&](float d, glm::vec2& q, float& yaw) { return man_ahead(tmp, d, q, yaw); }, np.length, 1.2f, 0.0f,
                        [&](const VBox& o) { return vs_gap(me, o) < 0.0f || vs_sys(o.key) == VSys::None; }, 0.6f);
                    return !h.hit;
                };
                bool changed = man_reassess(c.man, xz(c.pos), c.yaw, c.v, clear_now);
                if (!changed && c.man_fresh <= 0.0f && !(c.man_rev && c.v > 0.2f) && man->may_build()) {
                    c.man_fresh = 1.5f;
                    const auto t0 = std::chrono::steady_clock::now();
                    const auto G = paint(c, xz(c.pos), c.man.plan->pts.back().mid, (c.man_key & kWideKey) != 0);
                    man->painted(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
                    changed = man_reassess(c.man, xz(c.pos), c.yaw, c.v, clear_now, G);
                }
                if (changed) {
                    ++n_reassessed;
                    if (c.man_rev) { c.v = 0.0f; c.man_rev = false; }
                    man->show(key_of(c), c.man.plan, c.man_kind == kManRound);
                    if (c.man_kind == kManRound && c.man_key) man->forget(c.man_key & ~kWideKey);      // (the way with the step backward is nobody's proven way)
                    char b[220]; std::snprintf(b, sizeof(b), "[commute] car %d at (%.0f, %.0f) looks again: the way ahead is free - it drives on, %.1f m forward, and leaves out the step backward of its plan", k, double(c.pos.x), double(c.pos.z), double(c.man.plan->length));
                    log << b << '\n';
                }
            }
        }
        const ManCmd m = man_step(c.man, xz(c.pos), c.yaw, c.v, g, c.man_blocked, dt);
        if (m.done) { end_man(c, k, true); publish(c); return; }
        if (m.failed) {
            // (who the guard refused it for, and how far apart: the forest jam's endless give-ups were two cars in each other's corners)
            std::string why = "the guard refused it, or it came off it";
            if (c.man_blocked && c.gblock) {
                const VBox* o = space->get(c.gblock); char b[96];
                std::snprintf(b, sizeof(b), " (the guard: %s, gap %.2f m)", VehicleSpace::name(c.gblock).c_str(), o ? double(vs_gap(box_of(c), *o)) : 0.0);
                why += b;
            }
            end_man(c, k, false, why.c_str()); publish(c); return;
        }
        if (m.reverse != c.man_rev) { c.v = 0.0f; c.man_rev = m.reverse; }
        c.man_brake = m.braking || v_cap < c.v - 0.2f;
        const glm::vec3 g_pos = c.pos, g_rear = c.rear; const float g_yaw = c.yaw, g_steer = c.steer;
        const float vw = std::min(m.v, v_cap);
        float sp = c.v;
        sp = std::max(0.0f, sp + std::clamp(vw - sp, -(vw < sp - 3.0f ? 7.0f : kBrake) * dt, kAccel * dt));
        c.steer += std::clamp(m.steer - c.steer, -kSteerRate * dt, kSteerRate * dt);
        const float v = m.reverse ? -sp : sp;
        c.yaw = wrap_pi(c.yaw + v / kWheelbase * std::tan(c.steer) * dt);
        const glm::vec2 f = fwd_of(c.yaw);
        c.rear.x += f.x * v * dt; c.rear.z += f.y * v * dt; c.v = sp;
        c.pos.x = c.rear.x + f.x * kWheelbase * 0.5f; c.pos.z = c.rear.z + f.y * kWheelbase * 0.5f;
        if (land.ground) c.pos.y = land.ground(c.pos.x, c.pos.z);
        const bool ok = space->may_move(box_of(c), &c.gblock);
        space->note_blocked(key_of(c), !ok, dt);
        if (!ok) { c.pos = g_pos; c.rear = g_rear; c.yaw = g_yaw; c.steer = g_steer; c.v = 0.0f; }
        c.man_blocked = !ok;
        publish(c);
    }
    // No way was found for the plan it asked.
    void plan_none(Car& c, int k) {
        ++n_plan_fail; ++c.man_fail;
        if (c.man_again) { c.man_look = 3.0f; return; }             // (half way through a manoeuvre: asked again in a while - step_drive)
        if (c.man_kind == kManTurn) {
            c.turn_path.reset(); c.block_t = -25.0f; c.turn_said = false;
            if (!c.fail_said) { c.fail_said = true; char b[160]; std::snprintf(b, sizeof(b), "[commute] car %d at (%.0f, %.0f) finds no room to turn round where it stands: waits", k, double(c.pos.x), double(c.pos.z)); log << b << '\n'; }
        } else if (c.man_kind == kManRound) { man->passages().yield(key_of(c)); man->no_way(c.man_key, 100); ++c.pass_fail;      // (round 5: 10 s, not a minute - a search fails for what stands or drives there NOW, and the whole queue waited out the minute: 25 cars round a small crater in 20 minutes)
          c.pass_look = 3.0f + float(k % 3); c.hole_why = 4; }
        else if (c.man_kind == kManBack) { c.jl_no_back = 30.0f; man->turns().drop(key_of(c)); }      // (THE JAM LADDER: no way back there - another rung)
        else if (c.man_kind == kManPark) { c.jl_no_park = 10.0f; if (c.jl_park_fail < 255) ++c.jl_park_fail; drop_park_bay(c, k); }      // (the next place, soon - ask_park)
        else c.stuck_look = 12.0f;
    }
    // A red light's bar or a boom at that place (the one space has them under no system)?
    bool bar_at(glm::vec3 p) const {
        if (!space) return false;
        std::vector<const VBox*> at;
        space->around(xz(p), 2.5f, at);
        for (const VBox* v : at) if (vs_sys(v->key) == VSys::None) return true;
        return false;
    }
    // Does it stand in a hole (a bomb fell beside it)?
    bool in_hole(const Car& c) const {
        std::vector<const VBox*> at;
        space->around(xz(c.pos), kVsMaxHalf + 3.0f, at);
        const VBox me = box_of(c);
        for (const VBox* v : at) if (vs_sys(v->key) == VSys::Hazard && vs_index(v->key) < 0x800000u && vs_gap(me, *v) < -0.3f) return true;
        return false;
    }
    // THE WAY ROUND WHAT STANDS FOR GOOD, as a plan. Called twice a second by the car that stands at it.
    //  - only the HEAD of the queue asks (nothing that will move again between it and the thing): the others move up;
    //  - at a hole both directions take turns (HoleGate), and it sets out only into a gap where its way gives way;
    //  - a way the car before it has driven from here is taken as it is (the planner's proven ways), when nothing
    //    has come to stand on it; else a plan is asked: from its pose to the first free pose on its OWN route beyond
    //    the thing - for a car that turns off there, on the road it turns into;
    //  - no free place beyond it: the look counts toward "the road is closed here".
    void look_round(Car& c, int k, glm::vec3 held_at, float held_along, float held_hl, float held_hw, bool held_hole, float first_along, glm::vec3 first_at, float held_gap) {
        const Path& P = *c.path;
        const float hl = kCarKind[car_kind(c.look)].half_l;
        c.hole_first = first_at;
        if (first_along < held_along - 1.0f) { c.hole_why = 1; return; }
        glm::vec2 gd; path_at(P, c.s, &gd);
        int gi = 0; HoleGate* G = nullptr;
        if (held_hole) {
            G = &gate_at(held_at, gd); gi = glm::dot(gd, G->dir) >= 0.0f ? 0 : 1;
            G->want[gi] = 3.0f;
            { const PathPt& hp = P.pts[path_idx(P, std::min(c.s + std::max(held_along, 0.0f), P.len))]; if (hp.lane >= 0) { G->ln[gi] = hp.lane; G->lnu[gi] = hp.lu; G->lnd[gi] = gd; } }      // (the lane this direction comes by: A BUSY PASSAGE)
            // (2026-12-04, traced: the gate's own "four cars, then hold back 8 s" ran BESIDE the passage's turns - the side
            //  that held the passage held itself back every fourth car, and returned here before it asked the passage, so
            //  the passage never heard that it waited: a car every 18 s. With plans the PASSAGE alone decides the turns.)
        }
        const float from_s = c.s + held_along + held_hl + hl + 5.0f;
        c.box_at = held_at;      // (what it goes round: went_round tells the planner THAT place)
        for (size_t j = c.ev; j < P.ev.size() && P.ev[j].s_conf < from_s + 33.0f; ++j) if (!clear(c, P.ev[j])) { c.hole_why = 3; return; }
        // (THE PASSAGE: one direction at a time, of every system - npc/traffic_centre.h TcPassages)
        {
            float pa = 0.0f, pl = 0.0f;
            const bool both = by_path(c, held_at, 90.0f, pa, pl) ? tc_both(pl + lane_off, std::max(held_hw, held_hl)) : true;      // (its path is its lane's middle: lane_off right of the centre line)
            if (!man->passages().ask(xz(held_at), gd, key_of(c), both)) { c.hole_why = 2; return; }
        }
        const auto took = [&]() {
            c.hole_why = 6; c.block_t = std::min(c.block_t, 0.0f);
            if (!G) return;
            if (G->last == gi) ++G->run; else { G->last = gi; G->run = 1; }
        };
        // (the proven way's name: the place, the lane it stands on, the lane the way leads onto)
        const int l0 = P.pts[path_idx(P, c.s)].lane + 2, l1 = P.pts[path_idx(P, std::min(from_s, P.len))].lane + 2;
        const uint64_t key = (uint64_t(uint32_t(int(std::floor(held_at.x / 4.0f)) & 0xFFFFF)) << 44) ^ (uint64_t(uint32_t(int(std::floor(held_at.z / 4.0f)) & 0xFFFFF)) << 24) ^ (uint64_t(uint32_t(l0) & 0xFFFu) << 12) ^ uint64_t(uint32_t(l1) & 0xFFFu);
        int join = 0;
        if (std::shared_ptr<const Plan> pl = man->proven(key, CarPose{ xz(c.pos), c.yaw }, geom_of(c), &join)) {
            ManFollow tmp; tmp.begin(pl, join);
            const VBox me = box_of(c);
            const VehicleSpace::Hit h = space->sweep(me, [&](float d, glm::vec2& q, float& yaw) { return man_ahead(tmp, d, q, yaw); }, pl->length, 1.2f, 0.0f,
                [&](const VBox& o) { return vs_gap(me, o) < 0.0f || vs_sys(o.key) == VSys::None || (!(o.flags & kVsParked) && glm::length(o.vel) > 0.5f); }, 0.6f);
            float a = 0.0f, l = 0.0f;
            if (!h.hit && by_path(c, glm::vec3(pl->goal.p.x, c.pos.y, pl->goal.p.y), 140.0f, a, l) && a > 0.0f && std::abs(l) < 1.0f) {
                c.man_kind = kManRound; c.man_key = key; c.man_goal_s = c.s + a;
                if (begin_man(c, k, pl, join, true)) { took(); return; }
            }
        }
        // (no way was found round this place a moment ago, by this car or the one before it: not searched again yet)
        //  FIRST the road, its verges and the grass beside it (npc/hazard.h kOffRoad); no way there: the WIDE square, with
        //  the field beyond as far again - the land painted on it costs twice the time, so it is the second try)
        const bool narrow_none = man->known_none(key);
        // (2026-12-04, traced in the passage's log: the head of the side that HELD the passage knew there was no way
        //  for it - and went on asking for the passage twice a second, and was let in each time: the other side stood
        //  for the rest of the turn, 40 s and more, again and again. Knowing none, it gives the turn up.)
        if (narrow_none && man->known_none(key | kWideKey)) { man->passages().yield(key_of(c)); c.hole_why = 4; if (c.block_t >= 0.0f) c.block_t += 0.5f; return; }
        const uint64_t ask_key = narrow_none ? (key | kWideKey) : key;
        bool no_goal = false;
        // WITHOUT A STOP (2026-12-04, the owner: "if the way ahead is free it carries on smoothly"). Until now a car
        // came to a stand before the thing, then asked, then waited for its plan: every car stopped at every hole,
        // on an empty road too. A car that still rolls asks for the plan from the pose it will have in a second
        // (on its own way, no further than where it would stop) and drives on; the plan has come by then and it
        // takes it up as it passes that place (step_drive: man_pend) - or, if not, stops and asks as before.
        if (c.v >= 0.5f) {
            const float stop_s = c.s + held_gap - 3.0f;      // (where it would come to a stand: follow())
            const float s0 = std::min(c.s + c.v * 1.0f + 1.5f, stop_s);
            if (s0 < c.s + 1.0f || std::abs(c.yl) > 0.05f) return;      // (all but stopped, or making way: it asks standing)
            glm::vec2 d0; const glm::vec3 p0 = path_at(P, s0, &d0);
            const CarPose from{ xz(p0), yaw_of(d0) };
            if (ask_plan(c, k, P, from_s, kManRound, ask_key, &no_goal, &from)) { c.man_roll = true; took(); }
            return;
        }
        if (ask_plan(c, k, P, from_s, kManRound, ask_key, &no_goal)) { took(); return; }
        if (no_goal) { man->passages().yield(key_of(c)); man->no_way(ask_key, 100); c.hole_why = 4; if (c.block_t >= 0.0f) c.block_t += 0.5f; }
    }

    float follow(const Car& c, float gap, float vl) const {
        const float room = gap - (vl < 1.0f ? 3.0f : 2.0f);
        float v1 = room > 0.0f ? std::sqrt(vl * vl + 2.0f * 2.4f * room) : 0.0f;
        if (gap < 12.0f + 2.5f * c.v) v1 = std::min(v1, std::max(0.0f, vl + (room - c.gap_t * std::max(vl, 0.0f)) * 0.5f));
        return v1;
    }
    // May c go past the place to give way e? (nothing on the lane it meets near, or coming within the gap)
    static inline const bool kOldGive = std::getenv("VIBE_OLD_GIVEWAY") != nullptr;
    static constexpr float kOneGo = 14.0f;
    struct GiveWhy { float d = 0.0f, v = 0.0f; uint8_t who = 0; };
    bool clear(const Car& c, const Event& e, GiveWhy* why = nullptr) const {
        // (a siren near the place: it holds at the line until the emergency vehicle is through - npc/vehicle_space.h)
        if (space && c.path && !space->in_way(key_of(c)) && space->siren_near(xz(path_at(*c.path, e.s_conf)), 90.0f, key_of(c))) { if (why) why->who = 4; return false; }
        const Lane& O = lanes[size_t(e.lane)];
        const float d_me = std::max(e.s_conf - c.s, 0.0f);
        // (until its TAIL is across, 2026-12-02: its own length on top - at "until its nose is there" a car crawling
        //  out of a turn took a gap that closed on it while it stood across the lane)
        const float t_me = (d_me + (kOldGive ? 0.0f : 4.5f)) / std::max(c.v, 3.0f) + 0.5f;
        auto test = [&](float d, float v) {
            if (d < -8.0f || d > 300.0f) return true;
            if (why) { why->d = d; why->v = v; }
            if (d < 4.0f) return false;                     // (on the place itself, or just past it)
            const float t = d / std::max(v, 0.1f);
            if (t < t_me + kGapT) return false;
            return true;
        };
        for (const auto& [u, v] : occ[size_t(e.lane)]) {
            float d = e.u_other - u;
            if (O.ring) { d = std::fmod(d, O.len); if (d > 0.5f * O.len) d -= O.len; if (d < -0.5f * O.len) d += O.len; }
            if (!test(d, v)) { if (why) why->who = 1; return false; }
        }
        if (O.cdir != 0 && others) {
            float cs = 0.0f; lane_at(O, e.u_other, nullptr, &cs);
            const float road_len = O.len;              // (the course lane's length is the road's, near enough)
            for (const Commute::Other& o : *others) {
                if (!o.course || std::abs(o.goff * float(O.cdir) - lane_off) > 1.6f) continue;
                float d = (cs - o.s) * float(O.cdir);
                d = std::fmod(d, road_len); if (d > 0.5f * road_len) d -= road_len; if (d < -0.5f * road_len) d += road_len;
                if (!test(d, o.v_s * float(O.cdir))) { if (why) why->who = 2; return false; }
            }
        }
        // WHATEVER ELSE DRIVES THAT LANE (2026-12-02, the owner: "huge traffic jam at the entrance of the
        // skyscraper"): the look above knows the commuters and the world's traffic on the course - not a quarry
        // lorry, an ambulance or a player's car on the south highway. A car turning left out of the tower's road
        // pulled out in front of a loaded lorry; the guard stopped both, nose to nose, for good, and the highway
        // and the car park filled up behind them. Now every vehicle in the shared space that is on the lane it
        // meets, going its way, within 120 m before the place, is given way to as well. VIBE_OLD_GIVEWAY=1: as before.
        if (space && !kOldGive) {
            glm::vec2 dir0;
            const glm::vec2 pc = xz(lane_at(O, e.u_other, &dir0));
            static thread_local std::vector<const VBox*> near_v;
            space->around(pc, 126.0f, near_v);
            for (const VBox* b : near_v) {
                const VSys sy = vs_sys(b->key);
                if (sy == VSys::Commute || sy == VSys::Walker || sy == VSys::People || (b->flags & (kVsParked | kVsPerson))) continue;
                if (sy == VSys::Traffic && O.cdir != 0) continue;            // (the course's own traffic: counted above)
                for (float d = -6.0f; d <= 120.0f; d += 3.0f) {
                    const float u = e.u_other - d;
                    if (!O.ring && (u < 0.0f || u > O.len)) continue;
                    glm::vec2 dl;
                    const glm::vec2 q = xz(lane_at(O, u, &dl));
                    if (glm::distance(q, b->c) > 2.4f) continue;
                    if (glm::dot(b->fwd(), dl) < 0.3f) break;                // (crossing it or coming the other way: not this lane's)
                    if (!test(d, glm::dot(b->vel, dl))) { if (why) why->who = 3; return false; }
                    break;
                }
            }
        }
        return true;
    }
    // One step of the bicycle model (npc.cpp "HOW A CAR MOVES"): steer at target, come to v_want.
    void drive(Car& c, glm::vec3 target, float v_want, float dt, bool rev, bool hard) {
        const glm::vec2 right(std::cos(c.yaw), std::sin(c.yaw));
        const glm::vec2 to(target.x - c.rear.x, target.z - c.rear.z);
        float kappa = 2.0f * glm::dot(to, right) / std::max(glm::dot(to, to), 0.25f);
        const glm::vec2 fw = fwd_of(c.yaw);
        if (glm::dot(to, fw) * (rev ? -1.0f : 1.0f) < 0.0f) {
            kappa = (glm::dot(to, right) >= 0.0f ? 1.0f : -1.0f) * std::tan(kMaxSteer) / kWheelbase * (rev ? -1.0f : 1.0f);
            v_want = std::min(v_want, 1.6f);
        }
        if (std::abs(kappa) > 1e-3f) v_want = std::min(v_want, std::sqrt(kSide / std::abs(kappa)));
        float sp = std::abs(c.v);
        sp = std::max(0.0f, sp + std::clamp(v_want - sp, -(hard ? 7.0f : kBrake) * dt, kAccel * dt));
        const float steer_want = std::clamp(std::atan(kWheelbase * kappa), -kMaxSteer, kMaxSteer);
        c.steer += std::clamp(steer_want - c.steer, -kSteerRate * dt, kSteerRate * dt);
        const float v = rev ? -sp : sp;
        c.yaw = wrap_pi(c.yaw + v / kWheelbase * std::tan(c.steer) * dt);
        const glm::vec2 f = fwd_of(c.yaw);
        c.rear.x += f.x * v * dt; c.rear.z += f.y * v * dt;
        c.v = sp;
        c.pos.x = c.rear.x + f.x * kWheelbase * 0.5f; c.pos.z = c.rear.z + f.y * kWheelbase * 0.5f;
    }
    // A car on its path: how fast it may go (the path, what is on it, where it gives way), then it moves.
    // True when it has come to the end of its path.
    // VIBE_TRACE_CAR=<n>: ONE car followed through the log - every change of what it is doing (drives, stands, at a
    // hole and why, waits for a plan, drives a plan forward / backward / stands at a change of gear, backs for room,
    // turns), with where and how fast. =-2: the first car that begins a planned way round something.
    static inline int kTraceCar = std::getenv("VIBE_TRACE_CAR") ? std::atoi(std::getenv("VIBE_TRACE_CAR")) : -1;
    void trace(Car& c, int k) {
        if (kTraceCar == -2 && (c.man.on || c.man_ticket) && c.man_kind == kManRound) kTraceCar = k;
        if (kTraceCar == -3 && c.man_roll && clock > 120.0f) kTraceCar = k;      // (=-3: the first that asks for its way round while it still rolls, two minutes in)
        if (k != kTraceCar) return;
        uint8_t st = 0;
        if (c.turning) st = 10;
        else if (c.man.on) st = c.man.pause > 0.0f ? 7 : c.man_rev ? 6 : 5;
        else if (c.man_pend) st = 4;
        else if (c.man_ticket) st = c.man_roll ? 4 : 3;
        else if (c.man_again) st = 9;
        else if (c.back_left > 0.0f) st = 8;
        else if (c.passing) st = 11;
        else if (c.v < 0.2f) st = c.at_hole ? uint8_t(20 + std::min<int>(c.hole_why, 6)) : 1;
        if (st == c.trace_st) return;
        c.trace_st = st;
        static const char* kWhat[] = { "drives", "stands", "", "stands and waits for its plan", "rolls on while its plan is made", "drives its plan forward", "drives its plan BACKWARD", "stands at a change of gear", "backs up for room", "stands: asks a plan again from where it is", "turns round (the drill)", "goes round by the sideways rule" };
        static const char* kWhy[] = { "not looked yet", "not its turn - a vehicle before it", "the other direction's turn", "the strip beside it is taken", "no strip to drive", "backing for room", "going round" };
        char b[260];
        if (st >= 20) std::snprintf(b, sizeof(b), "[trace] car %d t %.1f at (%.1f, %.1f) %.1f m/s: stands at a hole (%s)", k, double(clock), double(c.pos.x), double(c.pos.z), double(c.v), kWhy[st - 20]);
        else std::snprintf(b, sizeof(b), "[trace] car %d t %.1f at (%.1f, %.1f) %.1f m/s: %s%s", k, double(clock), double(c.pos.x), double(c.pos.z), double(c.v), kWhat[st], c.man.on && c.man.plan ? (c.man.plan->cusps ? " (a plan with changes of gear)" : " (a plan in one sweep)") : "");
        log << b << '\n';
    }
    bool step_drive(Car& c, int k, float dt) {
        if (kTraceCar != -1) trace(c, k);
        if (c.abandoned) { step_on_foot(c, k, dt); return false; }      // (THE JAM LADDER's last rung: parked off the lane, the driver walks)
        if (plans() && (c.turning || (c.man_ticket && c.man_kind == kManTurn) || (c.man.on && (c.man_kind == kManTurn || c.man_kind == kManBack || c.man_kind == kManPark)))) man->turns().hold(key_of(c), man->now());      // (its turn token, while it turns)
        // STRUCK (Commute::push): it slides and turns, less and less - never into anything (the guard); what it was
        // doing is over (a plan, a turn); its driver stays on the brake `shaken` seconds; then it asks the planner
        // for a way back onto its route from where it was left.
        if (glm::dot(c.knock, c.knock) > 1e-4f || std::abs(c.knock_w) > 1e-3f) {
            if (c.man.on) end_man(c, k, false, "struck");
            if (c.man_ticket) { man->cancel(c.man_ticket); c.man_ticket = 0; }
            c.man_again = 0; c.man_pend.reset(); c.man_roll = false; c.passing = false; c.turning = false;
            const glm::vec3 p0 = c.pos; const float y0 = c.yaw;
            c.pos.x += c.knock.x * dt; c.pos.z += c.knock.y * dt;
            c.yaw = wrap_pi(c.yaw + c.knock_w * dt);
            if (space && !space->may_move(box_of(c))) { c.pos = p0; c.yaw = y0; c.knock = glm::vec2(0.0f); c.knock_w = 0.0f; }
            const glm::vec2 f = fwd_of(c.yaw);
            c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f);
            car_slide::step(c.knock, c.knock_w, f, c.knock_loose, dt);      // (rolls along its axis while its brakes are let go, scrubs across)
            c.v = std::max(0.0f, c.v - 7.0f * dt);
            // (2026-12-11, "the cars are ... suddenly somewhere else": how far along its way it is follows where the blow
            //  slid it - back along its way too. It kept the s of the blow, and the step after the slide measured the car
            //  against that point: thrown back 40 m by a head-on blow it was "lost" and PUT back there.)
            if (c.path) c.s = car_slide::nearest_s(c.s, 40.0f, 0.5f, c.path->len, [&](float s) { return path_at(*c.path, s); }, c.pos);
            publish(c);
            return false;
        }
        if (c.shaken > 0.0f) {
            c.shaken -= dt; c.v = std::max(0.0f, c.v - 7.0f * dt);
            if (c.v > 0.0f) { const glm::vec2 f = fwd_of(c.yaw); const glm::vec3 p0 = c.pos; c.pos += glm::vec3(f.x, 0.0f, f.y) * (c.v * dt); if (space && !space->may_move(box_of(c))) { c.pos = p0; c.v = 0.0f; } c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f); }
            publish(c);
            return false;
        }
        if (c.was_struck) {
            c.was_struck = false;
            if (plans() && !c.dead) { c.man_again = kManFree; c.man_look = 0.3f; }
            char b[160]; std::snprintf(b, sizeof(b), "[commute] car %d was struck: it stands at (%.0f, %.0f)%s", k, double(c.pos.x), double(c.pos.z), c.dead ? " - a wreck" : ", and finds its way back onto its route");
            log << b << '\n';
        }
        // A WRECK THAT STANDS stays where it came to rest (2026-12-11): it is not driven, not measured against its way and
        // never put back onto it - the recovery truck takes it from there (the caller clears it far from everybody).
        if (c.dead && c.v < 0.05f) { c.v = 0.0f; publish(c); return false; }
        if (c.turning) { step_turn(c, k, dt); return false; }      // (TURNING ROUND WHEN NO SIDE EVER CLEARS)
        // A PLANNED MANOEUVRE (npc/manoeuvre.h): the plan it asked for has come; the plan it drives; the plan it gave up
        // half way and asks again
        if (plans()) {
            if (c.man_ticket) {
                std::shared_ptr<const Plan> pl;
                const Manoeuvre::St st = man->poll(c.man_ticket, pl);
                if (st != Manoeuvre::St::Wait) {
                    c.man_ticket = 0;
                    if (st == Manoeuvre::St::Done && pl) {
                        // (a turn begins in a gap: nothing coming down the lane it turns into)
                        if (c.man_kind == kManTurn && coming(pl->pts.back().mid, fwd_of(pl->pts.back().yaw), 55.0f, key_of(c))) { c.man_again = kManTurn; c.man_look = 2.0f; }
                        else if (!begin_man(c, k, pl, 0, false)) {
                            // (asked while it rolled up: it is not there yet - it takes the plan up when it is)
                            const PlanPt& q0 = pl->pts[0]; const glm::vec2 f0 = fwd_of(q0.yaw);
                            if (c.man_roll && glm::dot(q0.mid - xz(c.pos), f0) > -0.5f && glm::distance(q0.mid, xz(c.pos)) < 16.0f) { c.man_pend = pl; c.man_pend_t = 0.0f; }
                            else c.man_again = c.man_kind;
                        } else if (c.man_roll) ++n_joined;
                    } else { const bool roll = c.man_roll; c.man_roll = false; plan_none(c, k); if (roll) c.pass_look = 0.5f; }
                    c.man_roll = false;
                }
            }
            if (c.man_pend && !c.man.on) {
                const Plan& pp = *c.man_pend;
                c.man_pend_t += dt;
                int j = -1; float best = 0.7f;
                for (size_t i = 0; i + 7 < pp.pts.size() && i < 14 && !pp.pts[i].rev; ++i) {
                    const float d = glm::distance(pp.pts[i].mid, xz(c.pos));
                    if (d < best && std::abs(wrap_pi(pp.pts[i].yaw - c.yaw)) < 0.3f) { best = d; j = int(i); }
                }
                const glm::vec2 f0 = fwd_of(pp.pts[0].yaw);
                if (j >= 0 && c.v < 5.5f) { const std::shared_ptr<const Plan> pl = c.man_pend; c.man_pend.reset(); if (begin_man(c, k, pl, j, false)) ++n_joined; }
                else if (c.man_pend_t > 8.0f || glm::dot(pp.pts[0].mid - xz(c.pos), f0) < -4.0f) c.man_pend.reset();      // (past it, or never got there: it stops and asks as before)
            }
            if (c.man.on) { step_man(c, k, dt); return false; }
            if (c.man_again && !c.man_ticket) {
                c.man_look -= dt;
                if (c.man_look <= 0.0f) {
                    c.man_look = 0.5f;
                    const uint8_t kind = c.man_again;
                    const Path* to = kind == kManTurn ? c.turn_path.get() : c.path.get();
                    bool no_goal = false;
                    if (!to) c.man_again = 0;
                    else if (c.man_fail > 6) {
                        // (no way from here, again and again: it waits where it is - and is taken off the road once unseen)
                        c.man_again = 0; c.man_fail = 0; c.block_t = -40.0f;
                        if (kind == kManTurn) c.turn_path.reset();
                        char b[160]; std::snprintf(b, sizeof(b), "[commute] car %d at (%.0f, %.0f) finds no way on from where its manoeuvre left it: waits", k, double(c.pos.x), double(c.pos.z)); log << b << '\n';
                    }
                    else if (kind == kManPark) { c.man_again = 0; drop_park_bay(c, k); }      // (a parking place lost half way: the ladder looks again)
                    else if (ask_plan(c, k, *to, kind == kManTurn ? 5.0f : kind == kManBack ? c.man_goal_s : std::max(c.man_goal_s, c.s + 6.0f), kind, c.man_key, &no_goal)) {}
                    else if (no_goal) { ++c.man_fail; c.man_look = 3.0f; }
                }
            }
        }
        const Path& P = *c.path;
        const float hl = kCarKind[car_kind(c.look)].half_l, hw = kCarKind[car_kind(c.look)].half_w;
        // the path's speeds, braking in good time
        float vt = path_speed(P, c.s, c.v);
        // PEOPLE FIRST (2026-12-03, round 4). The strikes the game counted were none of them a planned manoeuvre: they
        // were commuters in the station's car park at 17 km/h, into people who stepped off the kerb beside them - the
        // look along the path sees who is ON it, not who is about to be. Five times a second: anybody on foot within
        // 8 m ahead of it and 4 m to the side - a brisk walk (2 m/s) at most; one of them on its path within the next
        // 7 m now or in two seconds at the pace he walks - it stops for him.
        if (space && (c.v > 0.3f || vt > 0.3f)) {
            const float pc = people_step(c.ppl_look, c.ppl_cap, c.ppl_held, *space, box_of(c), P.rev ? -fwd_of(c.yaw) : fwd_of(c.yaw), c.v, dt);      // (the one rule of every system: npc/manoeuvre.h)
            if (pc < vt) vt = pc < 0.1f ? 0.0f : pc;
        }
        const float v_path = vt;
        // A ROAD CLOSED FURTHER ON (2026-12-03, round 4; the owner's wish for fewer arrivals at a closed road). A car on
        // its way whose route passes a closed place more than 120 m ahead does not drive up to the queue: every two
        // seconds it asks for ANOTHER way from the lane it is on (the routes know the closed places: plan) - found, it
        // drives that from here and leaves the road at the junction before the closure; none, it stops where it is and
        // turns round (begin_turn: back to where it came from), as the last of the queue would. Five tries without a
        // way to turn (a ramp, a one-way lane): it drives on, and looks again in a minute.
        if (!blocks.empty() && space && !c.dead && !P.rev && !c.passing && !c.man.on && (c.phase == ToWork || c.phase == ToHome)) {
            if ((c.re_look -= dt) <= 0.0f) {
                c.re_look = 2.0f + 0.1f * float(k % 10);
                c.early_cool = std::max(0.0f, c.early_cool - 2.0f);
                float ba = 0.0f;
                const Block* B = block_ahead(c, 1500.0f, &ba, true);
                if (!B || ba <= 120.0f) c.turn_early = false;
                else if (c.early_cool <= 0.0f && !c.turn_early) {
                    const PathPt& hp = P.pts[path_idx(P, c.s)];
                    std::shared_ptr<Path> np;
                    if (hp.lane >= 0) {
                        if (c.phase == ToWork && c.bay >= 0) np = path_to_bay(c, c.bay, hp.lu, hp.lane);
                        else if (c.phase == ToHome && home_bay(c.bay)) np = path_to_bay(c, c.bay, hp.lu, hp.lane);
                        else if (c.phase == ToHome) { const int il = setup.homes[size_t(c.home)].in_lane + 2; std::vector<Seg> segs; if (plan(hp.lane, hp.lu, il, lanes[size_t(il)].len, segs)) np = make_path(segs, {}, c.factor); }
                    }
                    glm::vec2 nd(0.0f); if (np && np->pts.size() >= 2) path_at(*np, 0.0f, &nd);
                    // THE CHOICE (2026-12-04, npc/way_choice.h): at a place that is only BUSY the other route is weighed against
                    // the queue - the cars before it there times what a car takes to get through, as measured at the passage -
                    // and taken only when it is the quicker. (Before: every car that had another way took it, a detour of
                    // kilometres for a queue of a minute.) A place closed for good is not waited for: the other route, or the turn.
                    bool better = true;
                    if (np && np->pts.size() >= 2 && B->soft) {
                        WayIn wi; wi.reach_right = wi.reach_left = 0.0f; wi.contraflow = true; wi.queue_moves = true;
                        wi.queue_ahead = kBusyOn; wi.per_car = 8.0f;
                        for (const HoleGate& G : gates) if (glm::distance(xz(G.p), xz(B->pos)) < 12.0f) { wi.queue_ahead = std::max(G.most, 1); wi.per_car = G.per_car; wi.queue_moves = G.per_car < 25.0f; }
                        wi.route_detour = std::max(0.0f, (np->len - (P.len - c.s)) / 13.0f);
                        const WayOut wo = way_choose(wi);
                        better = wo.best == Way::Reroute;
                        if (man && man->logging()) { char b[260]; std::snprintf(b, sizeof(b), "[choice] commuter %d, %.0f m before the busy passage at (%.0f, %.0f): the queue %.0f s (%d before it, %.0f s each%s), another route %.0f s more - %s", k, double(ba), double(B->pos.x), double(B->pos.z), double(float(wi.queue_ahead) * wi.per_car), wi.queue_ahead, double(wi.per_car), wi.queue_moves ? "" : ", nobody gets through", double(wi.route_detour), way_name(wo.best)); man->say(b); }
                        if (!better) { c.early_cool = 30.0f; ++n_chose_wait; }
                    }
                    if (better && np && np->pts.size() >= 2 && glm::distance(xz(np->pts[0].p), xz(c.pos)) < 1.2f && glm::dot(nd, fwd_of(c.yaw)) > 0.95f) {
                        const float v0 = c.v, st0 = c.steer;
                        ++n_rerouted;
                        char b[220]; std::snprintf(b, sizeof(b), "[commute] car %d at (%.0f, %.0f) takes another way: the road is closed at (%.0f, %.0f), %.0f m on (%.0f m by the new way)", k, double(c.pos.x), double(c.pos.z), double(B->pos.x), double(B->pos.z), double(ba), double(np->len)); log << b << '\n';
                        start_path(c, np); c.v = v0; c.steer = st0;
                        return false;
                    }
                    if (B->soft) c.early_cool = std::max(c.early_cool, 20.0f);      // (only busy there: no other way from here, or the queue is the quicker - it drives on and queues)
                    else { c.turn_early = true; c.early_at = B->pos; c.early_fail = 0; c.early_t = 0.0f; }
                }
            }
            if (c.turn_early && !c.man_ticket && !c.man_again) {
                vt = 0.0f;
                if (c.v < 0.2f && (c.early_t += dt) > 1.0f) {
                    c.early_t = 0.0f;
                    c.near_ = car_like(c);
                    if (!plans() || man->can_build()) {
                        if (begin_turn(c, k, c.early_at)) { c.turn_early = false; ++n_early; return false; }
                        if (++c.early_fail >= 5) { c.turn_early = false; c.early_cool = 60.0f; }
                    }
                }
            }
        } else c.turn_early = false;
        // ANOTHER ROUTE OUT OF A LONG QUEUE (2026-12-09, npc/queue_reroute.h; the owner: "cars waiting in a long queue still
        // don't plan an alternative route"). Above, a car takes another way only round a place KNOWN closed or busy. Here a
        // car that has stood 25 s (x its driver's patience) in a queue of any cause - or crawled 40 s behind six or more -
        // looks every 15 s for a route to its goal that does not pass where the queue is held: the head of the chain of
        // commuters it follows (q_by), else 30 m before itself. The road graph's plan with that place banned (plan's
        // ban_lane / ban_u) leaves at a junction before it - a legal turn-off, given way at as any join; no U-turn here
        // (the turn in the road is the jam ladder's). Taken when the detour is quicker than the wait (reroute_take), at
        // most three times a trip. The cars before it still stand where they stand: it follows them to the junction.
        // VIBE_NO_REROUTE=1: off.
        static const bool kNoReroute = std::getenv("VIBE_NO_REROUTE") != nullptr;      // VIBE_NO_REROUTE=1: commuters in a long queue never look for another route (the behaviour before 2026-12-09)
        if (!kNoReroute && space && !c.dead && !P.rev && !c.passing && !c.turning && !c.man.on && !c.man_ticket && !c.man_again && !c.turn_early && !c.waiting &&
            (c.phase == ToWork || c.phase == ToHome)) {
            const PathPt& me_pt = P.pts[path_idx(P, c.s)];
            const bool on_road = me_pt.lane >= 0 && me_pt.v > kParkV + 1.5f;
            c.rr_slow = (on_road && c.v < 3.0f && v_path > 5.0f) ? c.rr_slow + dt : 0.0f;
            c.rr_cool = std::max(0.0f, c.rr_cool - dt);
            if (on_road && c.rr_cool <= 0.0f) {
                RerouteSeen rs;
                int head = -1;
                for (int h = c.q_by, n = 0, was = k; h >= 0 && size_t(h) < cars.size() && h != k && n < 60; ++n) {
                    const Car& o = cars[size_t(h)];
                    if (!o.present || o.v > 3.0f) break;
                    ++rs.queue; head = h;
                    if (o.q_by == was) break;      // (two that hold each other - tow_rule.h's mutual hold: counted once each, not thirty times round, which made the wait eight minutes and any detour worth it)
                    was = h; h = o.q_by;
                }
                rs.stood = c.still_t; rs.slow = c.rr_slow; rs.tries = c.rr_n;
                rs.patience = jam_patience(uint32_t(k) * 7919u + 13u);
                if (reroute_look(rs)) {
                    c.rr_cool = 15.0f;
                    // (where the queue is held: the head's place on its own path ahead; nobody before it - 30 m before itself)
                    const glm::vec3 hp = head >= 0 ? cars[size_t(head)].pos : path_at(P, std::min(c.s + 30.0f, P.len));
                    float hs = c.s, hd = 1e9f;
                    for (float s = c.s; s <= std::min(c.s + 800.0f, P.len); s += 3.0f) { const float d = glm::distance(xz(path_at(P, s)), xz(hp)); if (d < hd) { hd = d; hs = s; } }
                    hs = std::min(hs + 4.0f, P.len);
                    const PathPt& at = P.pts[path_idx(P, hs)];
                    std::shared_ptr<Path> np;
                    if (at.lane >= 0 && hd < 12.0f) {
                        ban_lane = at.lane; ban_u = at.lu;
                        if (c.phase == ToWork && c.bay >= 0) np = path_to_bay(c, c.bay, me_pt.lu, me_pt.lane);
                        else if (c.phase == ToHome && home_bay(c.bay)) np = path_to_bay(c, c.bay, me_pt.lu, me_pt.lane);
                        else if (c.phase == ToHome) { const int il = setup.homes[size_t(c.home)].in_lane + 2; std::vector<Seg> segs; if (plan(me_pt.lane, me_pt.lu, il, lanes[size_t(il)].len, segs)) np = make_path(segs, {}, c.factor); }
                        ban_lane = -1;
                    }
                    glm::vec2 nd(0.0f); if (np && np->pts.size() >= 2) path_at(*np, 0.0f, &nd);
                    const bool joins = np && np->pts.size() >= 2 && glm::distance(xz(np->pts[0].p), xz(c.pos)) < 1.2f + std::abs(c.yl) && glm::dot(nd, fwd_of(c.yaw)) > 0.95f;
                    rs.detour_s = joins ? std::max(0.0f, (np->len - (P.len - c.s)) / 13.0f) : -1.0f;
                    rs.head_moves = head < 0 || cars[size_t(head)].still_t < 20.0f;
                    const bool take = reroute_take(rs);
                    char b[300]; std::snprintf(b, sizeof(b), "[reroute] commuter %d at (%.0f, %.0f), stood %.0f s, crawled %.0f s, %d before it (head at (%.0f, %.0f)%s): %s", k, double(c.pos.x), double(c.pos.z), double(c.still_t), double(c.rr_slow), rs.queue, double(hp.x), double(hp.z), rs.head_moves ? "" : ", not moving",
                                                   !np ? "no other route from here" : !joins ? "the other route does not begin where it stands" : take ? "takes another route" : "waits - the queue is the quicker");
                    if (take || c.rr_said != uint8_t(np ? (joins ? 3 : 2) : 1)) { c.rr_said = uint8_t(np ? (joins ? 3 : 2) : 1); log << b << '\n'; }
                    if (take) {
                        char d[120]; std::snprintf(d, sizeof(d), "[reroute]   %.0f s more by the new way (%.0f m), the wait %.0f s", double(rs.detour_s), double(np->len), double(reroute_wait(rs))); log << d << '\n';
                        const float v0 = c.v, st0 = c.steer;
                        ++n_queue_reroute; ++c.rr_n; c.rr_cool = 60.0f; c.rr_slow = 0.0f;
                        start_path(c, np); c.v = v0; c.steer = st0;
                        return false;
                    }
                }
            }
        }
        if (c.back_hold > 0.0f) c.back_hold -= dt;
        if (c.dead || c.back_left > 0.0f || c.back_hold > 0.0f || (c.man_ticket && !c.man_roll) || c.man_again) vt = 0.0f;      // (... or it waits for its plan - standing; one asked while it rolls up is driven up to)
        // (how long since it last made two metres: what "a long while in a queue" is measured by - c.stand runs down
        //  only slowly while a queue creeps)
        if (glm::distance(xz(c.pos), xz(c.still_p)) > 2.0f) { c.still_p = c.pos; c.still_t = 0.0f; } else c.still_t += dt;
        float first_along = 1e9f;      // (the nearest vehicle on its way that will move again: with one before it, it is not its turn at a hole)
        glm::vec3 first_at(0.0f);
        if (P.rev && c.yield_t > 0.0f) vt = 0.0f;      // (back into its bay for a moment: see BACKING OUT MAKES WAY)
        // what is on the path ahead
        bool held_wreck = false, held_hole = false; float held_hl = 0.0f, held_hw = 0.0f, held_along = 0.0f;
        int held_by = -1; float held_gap = 0.0f; int held_kind = 0; glm::vec3 held_at(0.0f);      // (held_kind: 1 a commuter, 2 another vehicle - the world's, a player's -, 3 somebody on foot)
        c.q_by = -1;      // (set below to the commuter it follows: ANOTHER ROUTE OUT OF A LONG QUEUE walks the chain)
        if (c.ghost <= 0.0f) {
            const float range = std::min(14.0f + c.v * 2.5f + c.v * c.v / (2.0f * 2.4f), 140.0f);
            const bool slow_pt = P.pts[path_idx(P, c.s)].v <= kParkV + 0.1f || P.rev;
            const int cx0 = int(std::floor((c.pos.x - range) / kCell)), cx1 = int(std::floor((c.pos.x + range) / kCell));
            const int cz0 = int(std::floor((c.pos.z - range) / kCell)), cz1 = int(std::floor((c.pos.z + range) / kCell));
            for (int gz = cz0; gz <= cz1; ++gz) for (int gx = cx0; gx <= cx1; ++gx) {
                auto it = grid.find(gkey(gx, gz));
                if (it == grid.end()) continue;
                for (int bi : it->second) {
                    const Body& b = bodies[size_t(bi)];
                    if (b.car == k) continue;
                    // (2026-12-04, traced with VIBE_TRACE_CAR: a car that stands looks 14 m ahead - less than the room it is to keep
                    //  before a hole: every other step the hole was "not there", it crept on, and stood 20 m from the hole's middle
                    //  whatever room the rule asked for - nose to nose with the lorry that came round the other way. A hole is seen
                    //  from as far as the room it asks for.)
                    const float range_b = range + (b.hole ? 38.0f : 0.0f);
                    if (glm::distance(xz(b.p), xz(c.pos)) > range_b + 6.0f) continue;
                    if (b.walker && space && c.stand > 5.0f) continue;      // (waited 5 s for somebody on foot - who may be waiting for it: it creeps on, the guard stops it at him and he goes round)
                    const float thr = b.walker ? 1.6f : (slow_pt ? 1.45f : hw + b.hw + 0.3f);
                    float along = on_path(c, b.p, thr, range_b);
                    if (c.passing) {
                        // (going round a wreck: what counts is what lies in the strip it drives in, not on its line)
                        float a2 = 0.0f, l2 = 0.0f;
                        const bool beside = by_path(c, b.p, range, a2, l2);
                        // (another wreck on its line just past this one: round both)
                        if (along > 0.0f && c.s + along < c.pass_end + 16.0f && stands_for_good(b)) c.pass_end = std::max(c.pass_end, c.s + along + b.hl + hl + 4.0f);
                        along = beside && a2 > 0.0f && std::abs(l2 - c.pass_yl) < thr ? a2 : -1.0f;
                    }
                    if (along <= 0.0f) continue;
                    if (!b.walker && !b.hole && !(b.car >= 0 && cars[size_t(b.car)].dead) && along < first_along) { first_along = along; first_at = b.p; }
                    // (two cars each on the other's path: the one nearer the place goes first)
                    if (b.car >= 0) {
                        const Car& o = cars[size_t(b.car)];
                        if (o.path && o.present) {
                            const float back = on_path(o, c.pos, hw + b.hw + 0.3f, 60.0f);
                            if (back > 0.0f && (back < along - 0.5f || (std::abs(back - along) <= 0.5f && b.car < k))) {}      // (it goes first: I keep behind)
                            else if (back > 0.0f) continue;                                                                       // (I go first)
                        }
                    }
                    float gap = along - hl - b.hl - (b.walker ? 2.5f : 0.0f);
                    // (a wreck: it stops 9 m further back than behind a car that waits - room to pull out round it)
                    const bool wreck = !c.passing && !slow_pt && gap < 45.0f && stands_for_good(b);
                    // (2026-12-04, A CONTRAFLOW: 38 m (a lorry steers back over 25 m) - whoever comes round it the other way needs the room between the hole and
                    //  this car's nose to swing back into his own lane; at 12 m two cars stood nose to nose there: traced)
                    if (wreck) gap -= b.hole ? (plans() && man->passages().contraflow(xz(b.p)) ? 38.0f : 12.0f) : 9.0f;      // (a hole: further still - the way round it is further out)
                    // (ROOM BEHIND THE HEAD OF A QUEUE AT A HOLE: the car behind the one that stands at the hole keeps 7 m
                    //  more - the head may have to back up before it can swing out)
                    if (b.car >= 0 && cars[size_t(b.car)].at_hole && !c.passing) gap -= 7.0f;
                    // (HEADWAY IN A QUEUE THAT STANDS, 2026-12-03: behind a car that has not moved for 6 s on the open
                    //  road it stops a metre and a half further back - room for either to pull out and turn round)
                    else if (plans() && b.car >= 0 && !slow_pt && cars[size_t(b.car)].still_t > 6.0f && !cars[size_t(b.car)].waiting) gap -= 1.5f;
                    glm::vec2 pd; path_at(P, c.s + along, &pd);
                    const float vl = std::max(0.0f, glm::dot(b.vel, P.rev ? -pd : pd));
                    const float v1 = follow(c, gap, vl);
                    if (v1 < vt) { vt = v1; held_by = b.car; held_gap = gap; held_kind = b.walker ? 3 : b.car >= 0 ? 1 : 2; held_at = b.p; held_wreck = wreck; held_hl = b.hl; held_hw = b.hw; held_along = along; held_hole = b.hole; }
                }
            }
            // where it gives way
            // TWO PLACES CLOSE TOGETHER ARE ONE DECISION (2026-12-02): a left turn out of a side road crosses the
            // near lane and joins the far one 3 m on. Taken one after the other, a car crossed the near lane when
            // THAT was free and stopped for the far lane - standing across the near one, where the next vehicle down
            // the highway met it nose to side: the jam at the tower's junction. Places within kOneGo metres of each
            // other along the way are gone through in one go - all of them clear, or it waits before the first.
            while (c.ev < P.ev.size() && c.s > P.ev[c.ev].s_conf + 3.0f) {
                const bool same_go = !kOldGive && c.ev + 1 < P.ev.size() && P.ev[c.ev + 1].s_conf - P.ev[c.ev].s_conf < kOneGo;
                ++c.ev; if (!same_go) c.committed = false;
            }
            c.waiting = false;
            if (c.ev < P.ev.size()) {
                const Event& e = P.ev[c.ev];
                if (!c.committed && e.s_conf - c.s < 140.0f) {
                    GiveWhy gw;
                    bool all_clear = clear(c, e, &gw);
                    if (!all_clear) c.give_lane = e.lane;
                    if (!kOldGive) for (size_t j = c.ev + 1; all_clear && j < P.ev.size() && P.ev[j].s_conf - P.ev[j - 1].s_conf < kOneGo; ++j) { all_clear = clear(c, P.ev[j], &gw); if (!all_clear) c.give_lane = P.ev[j].lane; }
                    if (!all_clear) { c.give_d = gw.d; c.give_v = gw.v; c.give_who = gw.who; }
                    if (!all_clear) {
                        const float to_stop = e.s_stop - c.s;
                        if (to_stop > -1.0f) {
                            const float vs = to_stop > 0.3f ? std::sqrt(2.0f * 2.5f * to_stop) : 0.0f;
                            if (vs < vt) { vt = vs; c.waiting = vs < 3.0f; }
                        } else { c.committed = true; }
                    } else if (c.s > e.s_stop - 1.0f) { c.committed = true; }
                }
            }
        }
        // BEHIND A CAR THAT IS BOXED IN AT A HOLE (2026-12-03, round 2 - the second look at ONE stuck car: it had been
        // by the hole when the bomb fell, 2.5 m from where a car stops for a hole; the queue closed up behind it; it
        // could not back for room nor swing out from there, and - being no wreck - nobody went round it: 30 cars stood).
        // ROOM FOR THE HEAD TO BACK UP: the car behind the head of a queue at a hole keeps 7 m more (at_hole, above).
        // (Tried in the game and thrown out, both worse than the fault: letting the cars behind go round the boxed car
        //  from where they stood - seven at once on the grass, each in the other's way; and asking the queue to back up
        //  car by car - the whole queue stood holding for one another.)
        c.at_hole = held_hole && held_wreck && !c.passing && !P.rev;
        c.q_by = held_kind == 1 ? held_by : -1;
        // A SIREN (npc/vehicle_space.h): an emergency vehicle behind it on its way, or coming toward it - over to
        // the right (c.yl) and slowly, stopped once it is close and the car is over; then on again. (Not backing
        // out of a bay, nor where the path is slow: the car park.) It does not STOP while it is still in the siren's
        // way (the ambulance's look met it: in_way) - it rolls on, moving over - nor for a siren that stands itself
        // (held up somewhere): everybody stopped round a stopped ambulance was a jam nobody could leave.
        float yl_to = 0.0f;
        if (space && !c.dead && !P.rev && v_path > 4.0f) {
            float ss = 0.0f;
            const float sd = space->siren_for(box_of(c), 120.0f, 6.0f, nullptr, &ss);
            if (sd > 0.0f) {
                yl_to = 1.2f;
                const bool stop = sd < 45.0f && ss > 1.0f && !space->in_way(key_of(c)) && std::abs(c.yl - yl_to) < 0.15f;
                vt = std::min(vt, stop ? 0.0f : 5.0f);
                // (A QUEUE OPENS A LANE: a car that stands behind another still moves over - it creeps up the room it has
                //  before the one ahead, steering to the edge; the guard keeps them apart)
                if (!stop && c.v < 0.3f && vt < 1.0f && held_kind != 0 && held_kind != 3 && held_gap > 1.2f && std::abs(c.yl - yl_to) > 0.15f && !c.waiting && !c.passing) vt = 1.0f;
            }
        }
        // PASSING WHAT STANDS FOR GOOD (2026-12-02, the owner: "when a car explodes, let other cars move around it or
        // turn around. Make it part of the behavioural system"). A wreck on its line - a dead commuter, a car left
        // standing - is not followed for ever: once it is what limits the car (within 45 m), the car looks whether the
        // strip beside it is free - left first (the other lane), then right (the verge): nothing in it past the wreck,
        // nothing coming down it within 110 m - and if so moves over (c.yl, as it does for a siren, the other way) and
        // drives round at 5 m/s; past it (4 m clear) it comes back to its line. Not free: it waits 12 m short of
        // the wreck and looks again, twice a second. The guard stays what it is: it touches nothing on the way.
        // (the traced car: WHAT holds it, each time that changes while it stands)
        if (k == kTraceCar && c.v < 0.2f) {
            const int sig = held_kind * 8 + (held_wreck ? 4 : 0) + int(held_at.x * 0.5f) * 16 + int(held_at.z * 0.5f) * 4096;
            if (sig != c.trace_held) {
                c.trace_held = sig;
                char b[240]; std::snprintf(b, sizeof(b), "[trace] car %d t %.1f at (%.1f, %.1f): held by %s %d at (%.1f, %.1f), gap %.1f m%s; it may do %.1f m/s", k, double(clock), double(c.pos.x), double(c.pos.z),
                    held_kind == 1 ? "commuter" : held_kind == 2 ? "another vehicle" : held_kind == 3 ? "somebody on foot" : "nothing on its path", held_by, double(held_at.x), double(held_at.z), double(held_gap), held_wreck ? " (it stands for good)" : "", double(vt));
                log << b;
                if (space && held_kind == 2) { std::vector<const VBox*> at; space->around(xz(held_at), 2.0f, at); for (const VBox* o : at) if (o->key != key_of(c)) log << " [in the space there: system " << int(vs_sys(o->key)) << " index " << vs_index(o->key) << " flags " << int(o->flags) << ", " << glm::length(o->vel) << " m/s, " << o->hl * 2.0f << " x " << o->hw * 2.0f << " m]"; }
                log << '\n';
            }
        }
        if (c.passing) {
            if (c.s > c.pass_end || P.rev) {
                c.passing = false;
                if (c.pass_hole && !P.rev) { went_round(c); c.boxed = false; c.round_said = false; c.pass_fail = 0; for (HoleGate& G : gates) if (glm::distance(xz(G.p), xz(c.pos)) < 80.0f) { ++G.passed; break; } }      // (round it)
            }
            else { yl_to = c.pass_yl; vt = std::min(vt, std::abs(c.yl - c.pass_yl) > 0.5f ? (c.pass_hole ? 1.5f : 3.0f) : (c.pass_hole ? kHoleSpeed : 5.0f)); }
        } else if (space && !c.dead && !P.rev && held_wreck && v_path > 2.5f && (c.stand > 3.0f || !fallen_at(held_at))) {
            c.pass_look -= dt;
            if (c.pass_look <= 0.0f) {
                c.pass_look = 0.5f;
                float a = 0.0f, l = 0.0f;
                // (2026-12-03, the planner: the way round is a PLAN from where it stands to its own route beyond the thing)
                if (plans()) { if ((c.v < 0.5f || (!kNoReassess && c.v < 5.5f && held_gap < 16.0f)) && !c.man_ticket && !c.man_again && !c.man_pend) look_round(c, k, held_at, held_along, held_hl, held_hw, held_hole, first_along, first_at, held_gap); }
                else if (by_path(c, held_at, 60.0f, a, l)) {
                    const float len = held_along + held_hl + hl + 4.0f;
                    // A HOLE IN THE ROAD (npc/hazard.h): round it on the side that takes the car least far over, the right
                    // first, and off the asphalt - over the verge and the grass - where nothing stands (set_solid).
                    if (held_hole) {
                        // IN TURN (2026-12-03, second look): only the car that has nobody before it on its way goes
                        // round; the others move up. Where both directions want the same strip they take turns (HoleGate).
                        glm::vec2 gd; path_at(P, c.s, &gd);
                        HoleGate& G = gate_at(held_at, gd);
                        const int gi = glm::dot(gd, G.dir) >= 0.0f ? 0 : 1;
                        bool busy = false;
                        PassRound pr;
                        // (2026-12-03, later the same day - measured in the game and taken back: "only the car with nobody
                        //  before it goes round, a file follows it in the strip". With ONE car boxed in at the hole's edge
                        //  everybody behind it was "not first" and stood: 11 cars round in four minutes where 107 had gone
                        //  before. So: whoever is held by the hole and finds the strip free goes, as before; what is new
                        //  stays - the directions take turns at a shared strip, a car too near backs up for room, the car
                        //  behind the head keeps 7 m more, a way round that makes no way is begun again, not turned from.)
                        if (G.hold[gi] <= 0.0f) pr = pass_round(0.0f, hw, l, held_hw, 3.6f, kOffRoad - 1.9f, kHoleClear, [&](float off) {
                            bool mv = false;
                            if (!strip_free(c, off, len, hw, false, &mv)) { if (mv) busy = true; return false; }
                            if (solid)
                                for (float a2 = 0.0f; a2 <= len; a2 += 4.0f) {
                                    glm::vec2 d; const glm::vec3 q = path_at(P, std::min(c.s + a2, P.len), &d) + glm::vec3(-d.y, 0.0f, d.x) * off;
                                    if (solid(q, hw + 0.5f)) return false;
                                }
                            return true;
                        }, true);
                        // (room to swing out: from its nose to the hole's edge. Too near - it came up behind one that
                        //  went round - it backs up first, as far as the car behind lets it)
                        const float room = held_along - held_hl - hl, room_need = 0.7f * std::abs(pr.lat) + 2.0f;
                        c.box_at = held_at; c.box_hl = held_hl; c.box_hw = held_hw;
                        c.hole_why = G.hold[gi] > 0.0f ? 2 : !pr.ok ? (busy ? 3 : 4) : (room < room_need && !c.back_fail) ? 5 : 6;
                        c.hole_first = first_at;
                        if (!pr.ok && busy) G.want[gi] = 3.0f;
                        // (no strip at all - not one that is merely taken: time toward "the road is closed here")
                        if (!pr.ok && !busy && first_along > held_along - 1.0f && c.block_t >= 0.0f) c.block_t += 0.5f;
                        if (pr.ok && std::abs(pr.lat) > 0.05f && room < room_need && !c.back_fail) c.back_left = std::min(room_need - room + 0.5f, 6.0f);
                        else if (pr.ok && std::abs(pr.lat) > 0.05f) {
                            c.block_t = 0.0f; c.back_fail = false;
                            if (G.last == gi) ++G.run; else { G.last = gi; G.run = 1; }
                            if (G.run >= kHoleRun && G.want[1 - gi] > 0.0f) { G.hold[gi] = 8.0f; G.run = 0; }
                            c.passing = true; c.pass_hole = true; c.pass_yl = pr.lat; c.pass_end = c.s + len;
                            if (!c.round_said) {      // (told once: begun again after it made no way, it is the same way round)
                                c.round_said = true;
                                char b[200]; std::snprintf(b, sizeof(b), "[commute] car %d goes round a hole at (%.0f, %.0f): %.1f m %s of its line%s", k, double(held_at.x), double(held_at.z), double(std::abs(pr.lat)), pr.lat < 0.0f ? "left" : "right", pr.off_road ? ", off the asphalt" : "");
                                log << b << '\n';
                            }
                        }
                    } else
                    {
                    // (a wreck with no side to pass on - none that is merely taken by something that moves: time toward
                    //  "the road is closed here", as at a hole)
                    bool any = false, mover = false;
                    for (float side : { -1.0f, 1.0f }) {
                        const float off = l + side * (held_hw + hw + 0.8f);
                        bool mv = false;
                        if (std::abs(off) <= 5.0f && strip_free(c, off, len, hw, false, &mv)) any = true;
                        mover = mover || mv;
                    }
                    if (!any && !mover && first_along > held_along - 1.0f && c.block_t >= 0.0f) c.block_t += 0.5f;
                    }
                    for (float side : { -1.0f, 1.0f }) {
                        const float off = l + side * (held_hw + hw + 0.8f);
                        if (std::abs(off) > 5.0f || !strip_free(c, off, len, hw)) continue;
                        c.passing = true; c.pass_hole = false; c.pass_yl = off; c.pass_end = c.s + len;
                        char b[200]; std::snprintf(b, sizeof(b), "[commute] car %d goes round a wreck at (%.0f, %.0f): %.1f m %s of its line", k, double(held_at.x), double(held_at.z), double(std::abs(off)), off < 0.0f ? "left" : "right");
                        log << b << '\n';
                        break;
                    }
                }
            }
        }
        // (TURNING ROUND WHEN NO SIDE EVER CLEARS: stood kTurnAfter seconds at what stands for good, no strip free)
        // (... or half way out round a hole and held there: what comes the other way round the same hole is a stream
        //  with no gap - the head of a queue stood nose out for minutes, 25 cars behind it. That is "no side clears" too.)
        // (Out round a hole it may WANT to move all the while and be refused by the guard - its speed is not nought, it
        //  makes no way: so there the measure is the way made, a metre and a half in the time.)
        if (c.passing && c.pass_hole) {
            if (glm::distance(c.pos, c.prog_p) > 1.5f) { c.prog_p = c.pos; c.prog_t = 0.0f; } else c.prog_t += dt;
        } else { c.prog_p = c.pos; c.prog_t = 0.0f; }
        // (2026-12-03, second look - ONE stuck car traced: it stood at the hole's edge, its way round begun too near,
        //  and went "round" and "turned round" in a loop for minutes with the queue behind it. Out round a hole and no
        //  way made in 6 s: the way round is given up, it backs up to get room and begins again. Three times: for this
        //  car there is no way round - the road is closed, see below.)
        if (space && !c.dead && !P.rev && c.passing && c.pass_hole && c.prog_t > 6.0f) {
            c.prog_t = 0.0f; c.prog_p = c.pos; c.passing = false; c.back_left = 3.0f; c.back_fail = false; ++c.pass_fail; c.pass_look = 2.0f;
        }
        // THE ROAD IS CLOSED HERE: the head of the queue has stood kTurnAfter seconds at what stands for good and found
        // no way round. It does not turn at once (a turn in the middle of a full road was a second jam): the place is
        // marked (blocks), new trips plan round it or wait where they are, and the queue is taken down from its BACK.
        if (space && !c.dead && !P.rev && c.v < 0.2f && v_path > 2.5f && held_wreck && !c.passing) {
            // (at a hole the time counts only while no strip exists at all - see the look above; a strip that is taken
            //  by those who go round the other way is a wait, not a closed road)
            // (the same for a wreck: only the looks that found no side at all count)
            if (c.block_t < 0.0f) c.block_t = std::min(0.0f, c.block_t + dt);
            // (... or its way round has failed three times: for ITS way there is none. Seen at the crater by the tower's
            //  junction: the cars that turn in there go round "11 m right of their line", a line that bends across the
            //  hole - the guard refuses them every time, and without this the one car held everybody for good.)
            if (c.block_t > kTurnAfter || c.pass_fail >= 3) { note_block(c, held_at); c.own_none = true; }
        } else if (!held_wreck && c.block_t > 0.0f) c.block_t = std::max(0.0f, c.block_t - 2.0f * dt);
        else if (c.block_t < 0.0f) c.block_t = std::min(0.0f, c.block_t + dt);
        // THE LAST CAR OF THE QUEUE TURNS ROUND: stood 6 s before a closed place on its way, nothing behind it within
        // 16 m - for a few seconds, so that the one that is just turning behind it is gone. Then the next is the last.
        // (2026-12-03, the planner - the owner: "when car is in a long queue for a long while, let them make a u turn":
        //  with a plan ANY car of the queue may turn, from wherever there is room - the plan is made round the cars
        //  before and behind it, and begun only when nothing comes down the other lane. The last still goes first;
        //  the others after 30 s without two metres made with the road known closed ahead, or two minutes behind a
        //  queue of which nothing is known - stuck_decide's numbers. Not at a red light, a boom, a place where it gives way.)
        const bool long_queue = plans() && !c.man_ticket && !c.man_again && (held_kind == 1 || held_kind == 2) && !c.waiting && !held_wreck && c.still_t > 120.0f + 9.0f * float(k % 7) && !bar_at(held_at);
        if (!held_wreck) c.own_none = false;
        if (space && (!blocks.empty() || long_queue || c.own_none) && !c.dead && !P.rev && !c.passing && c.v < 0.2f && v_path > 2.5f && c.stand > 6.0f && c.block_t >= 0.0f && c.back_left <= 0.0f && !c.man_ticket && !c.man_again) {
            c.q_look -= dt;
            if (c.q_look <= 0.0f) {
                c.q_look = 1.0f;
                const Block* B = block_ahead(c, 700.0f);
                const bool may = B ? (last_in_queue(c) || (plans() && c.still_t > 30.0f + 5.0f * float(k % 7))) : (long_queue || (c.own_none && c.still_t > 45.0f));      // (own_none: no way round for ITSELF at a place that is not closed)
                if (may && plans() && !man->can_build()) c.q_look = 0.2f;      // (no square to be painted this tick: in a moment)
                else if (may) {
                    c.last_t += 1.0f;
                    if (c.last_t >= 3.0f + float(k % 3)) {
                        c.last_t = 0.0f;
                        c.near_ = car_like(c);
                        const glm::vec3 bp = B ? B->pos : held_at;
                        if (begin_turn(c, k, bp)) { if (c.own_none && !B) ++n_turn_own; c.own_none = false; return false; }
                        c.block_t = turn_token_wait ? -3.0f : -30.0f;      // (no way to turn or nowhere to go: it looks again in a while; it gave way to another's turn: in a moment)
                        if (!c.fail_said) { c.fail_said = true; char b[200]; std::snprintf(b, sizeof(b), "[commute] car %d at (%.0f, %.0f) cannot turn round here (%s): waits", k, double(c.pos.x), double(c.pos.z), turn_why); log << b << '\n'; }
                    }
                } else c.last_t = 0.0f;
            }
        }
        // THE JAM LADDER (2026-12-05, npc/jam_ladder.h; the owner: "a huge traffic jam, all waiting for a hole in the
        // road ... make sure people don't remain in traffic forever"). Traced at a bomb's hole on the link road by the
        // interchange (forest both sides, no way round): the heads of both queues stood for good - "cannot turn round
        // here (no lane back beside it)" - and only the cars that happened to be last turned. What the rules above leave
        // standing, its driver's patience decides (jam_patience: 0.6 - 1.6 on every wait): a turn where one fits (the
        // turn token: one at a time), else back up along its way to where a turn fits (only the last of a queue can),
        // else - after the longest wait - park off the lane and walk. Never in the lane, never through anything.
        c.jl_no_turn = std::max(0.0f, c.jl_no_turn - dt); c.jl_no_back = std::max(0.0f, c.jl_no_back - dt); c.jl_no_park = std::max(0.0f, c.jl_no_park - dt);
        if (c.still_t < 5.0f) { c.jl_park_fail = 0; c.jl_park_try = 0; }      // (it moved: the failed searches were for another place)
        if (c.v > 3.0f && !c.man.on) c.jl_room = false;
        // (2026-12-05, follow-up: a car WAITING BY THE RULES at a give-way into a road that is jammed for good - the forest test's
        //  commuter 206 on the ramp, 569 s and counting, never asked by any rung - is on the ladder too once it has stood a minute)      // (driving on again: what it backed for is over)
        if (plans() && !kNoLadder && !c.dead && !P.rev && !c.passing && !c.turning && !c.man.on && !c.man_ticket && !c.man_again && c.v < 0.2f && v_path > 2.5f && (!c.waiting || c.still_t > 60.0f) && held_kind != 3 &&
            !(held_kind == 2 && bar_at(held_at)) && (c.still_t + ((c.jl_backed || c.jl_room) ? 1000.0f : 0.0f)) > 20.0f && P.pts[path_idx(P, c.s)].v > kParkV + 1.5f) {
            c.jl_look -= dt;
            if (c.jl_look <= 0.0f && man->can_build()) {
                c.jl_look = 2.0f;
                const Block* Bk = block_ahead(c, 700.0f, nullptr, true);
                JamSeen s;
                s.stood = c.still_t + ((c.jl_backed || c.jl_room) ? 1000.0f : 0.0f);      // (jl_room: it backed to look for a place - it looks at once, not after another wait)
                s.patience = jam_patience(uint32_t(k) * 7919u + 13u);
                s.forgood = held_wreck || Bk != nullptr;
                s.can_turn = c.jl_no_turn <= 0.0f;
                float back_a = 0.0f;
                bool back_room = false;      // (no turn behind it: it backs only to look for a place off the lane from further back)
                s.can_back = c.jl_no_back <= 0.0f && !c.jl_backed && last_in_queue(c) && back_spot(c, back_a, &back_room);
                s.can_park = c.jl_no_park <= 0.0f;
                const JamRung r = jam_choose(s);
                auto say = [&](const char* what) {
                    if (c.jl_said == uint8_t(r)) return;
                    c.jl_said = uint8_t(r);
                    char b[240]; std::snprintf(b, sizeof(b), "[jam] car %d at (%.0f, %.0f), stood %.0f s (patience %.2f), %s: %s", k, double(c.pos.x), double(c.pos.z), double(c.still_t), double(s.patience), s.forgood ? "the road blocked ahead" : "a queue", what);
                    log << b << '\n';
                };
                if (r == JamRung::Turn) {
                    c.near_ = car_like(c);
                    const glm::vec3 bp = Bk ? Bk->pos : held_at;
                    c.jl_backed = false;
                    if (begin_turn(c, k, bp)) { ++n_ladder_turn; say("turns round"); return false; }
                    if (!turn_token_wait) { c.jl_no_turn = 30.0f; man->turns().drop(key_of(c)); }
                    else c.jl_look = 0.5f;
                } else if (r == JamRung::Back) {
                    if (man->turns().ask(key_of(c), xz(c.pos), man->now())) {
                        bool no_goal = false;
                        if (ask_plan(c, k, P, std::max(0.5f, c.s - back_a), kManBack, 0, &no_goal)) { ++n_backed; c.jl_room = back_room; say(back_room ? "backs up 25 m to look for a place off the lane from there" : "backs up along its way to where a turn fits"); }
                        else { c.jl_no_back = 30.0f; man->turns().drop(key_of(c)); }
                    } else c.jl_look = 0.5f;
                } else if (r == JamRung::Park) {
                    // (no place off the lane it can reach, search after search, long past the park wait: it cannot
                    //  move at all - the car is left as a wreck, the recovery truck tows it; the driver walks)
                    //  (2026-12-05, follow-up: ONLY WHEN TRULY BOXED IN - nothing that could move away stands behind it (the one
                    //   behind has rungs of its own; when it has gone this one may back) and no way back is left to try. A car
                    //   in the middle of a queue in the forest waits; the last of it backs, parks or is left - then the next.)
                    //   Only the head of a queue that keeps growing behind it - a one-way ramp, trees both sides, the hole ahead -
                    //   is boxed in for good with movers behind it: it is left after kJamLeaveBoxed, 300 s.)
                    if (jam_leave(s.stood, s.patience, c.jl_park_fail, 6) && !s.can_back && (last_in_queue(c, true) || c.still_t >= kJamLeaveBoxed)) { say("cannot move at all"); begin_on_foot(c, k, true); return false; }
                    if (ask_park(c, k)) { c.jl_room = false; say("parks off the lane - the driver will walk"); }
                    else { c.jl_no_park = 10.0f; c.jl_park_fail = uint8_t(std::min(255, c.jl_park_fail + 1)); }
                }
            }
        }
        // THE TOW RULE (2026-12-09, npc/tow_rule.h; the owner: "also tow NPC cars that block the road with people inside and
        // are stuck"): the HEAD of what stands - held by nothing it follows (the guard, a car of another system across its
        // way), not behind a queue, not behind a wreck - that has stood four minutes in a lane where it should drive, not
        // by the rules: its people get out and walk (begin_on_foot), the car is a wreck for the recovery truck, which takes
        // it to the tow yard. Two that hold each other: the lower number goes. (Out of sight it was taken off the road long
        // before: the rule matters where somebody sees it.)
        if (!c.dead && !P.rev && !c.passing && !c.turning && !c.man.on && !c.man_ticket && !c.man_again) {
            TowSeen ts;
            ts.stood = c.still_t;
            ts.in_lane = c.v < 0.2f && v_path > 2.5f && P.pts[path_idx(P, c.s)].v > kParkV + 1.5f;
            ts.by_rule = c.waiting || held_kind == 3 || (held_kind == 2 && bar_at(held_at));
            ts.behind_wreck = held_wreck;
            const bool mutual = held_kind == 1 && held_by >= 0 && size_t(held_by) < cars.size() && cars[size_t(held_by)].q_by == k;
            ts.behind_queue = !held_wreck && (held_kind == 2 || (held_kind == 1 && (!mutual || held_by < k)));
            if (tow_stuck(ts)) {
                char b[220]; std::snprintf(b, sizeof(b), "[tow] commuter %d stuck in its lane at (%.0f, %.0f) for %.0f s, the head of what stands: its people get out, the car is towed", k, double(c.pos.x), double(c.pos.z), double(c.still_t)); log << b << '\n';
                begin_on_foot(c, k, true);
                return false;
            }
        }
        // (stood where it should drive: nothing may stand for good - but nothing drives THROUGH anything either.
        //  Until 2026-12-01 a car that stood 40 s (90 s in sight) "drove on through" whatever held it, for 6 s:
        //  the owner, "no ghosting. Never." Now a car that has stood 40 s is taken off the road when no player
        //  can see it (step: back home), and in sight it waits - the guard keeps everything apart.)
        if (c.v < 0.2f && v_path > 0.5f && !c.dead) c.stand += dt;
        else c.stand = std::max(0.0f, c.stand - dt);
        if (c.stand > 40.0f && c.stand - dt <= 40.0f) {
            ++n_stuck;
            // (what holds it - VIBE_LOG_COMMUTE: the guard and whom it would have touched, what it follows, a place where it gives way, or nothing)
            static const char* kHeld[] = { "nothing it follows", "a commuter", "another vehicle", "somebody on foot" };
            std::string what = c.waiting ? std::string("giving way") : std::string(kHeld[held_kind]);
            if (c.waiting && c.give_lane >= 0) {      // (to whom: the lane, and what its last look found there)
                static const char* kWho[] = { "?", "a commuter", "the course's traffic", "another vehicle", "a siren" };
                char w4[160]; std::snprintf(w4, sizeof(w4), " on %s to %s %.1f m before the place at %.1f m/s", lanes[size_t(c.give_lane)].name.c_str(), kWho[std::min<int>(c.give_who, 4)], double(c.give_d), double(c.give_v));
                what += w4;
            }
            if (space && space->blocked_for(key_of(c)) > 1.0f) {
                what = "the guard (" + VehicleSpace::name(c.gblock) + ")";
                // (a commuter: what that one is doing and where, and both cars' bays - a car turning into a bay that is not free shows here)
                if (vs_sys(c.gblock) == VSys::Commute && vs_index(c.gblock) < cars.size()) {
                    const Car& o = cars[vs_index(c.gblock)];
                    char w5[160]; std::snprintf(w5, sizeof(w5), " [it: %s at (%.1f, %.1f), bay %d; my bay %d, I am at (%.1f, %.1f)]", kPhaseName[o.phase], double(o.pos.x), double(o.pos.z), o.bay, c.bay, double(c.pos.x), double(c.pos.z));
                    what += w5;
                }
            }
            // (WHAT the other vehicle is: the one space's name for what stands there - a lorry, an ambulance, a bar, a player's car)
            if (space && held_kind == 2) {
                std::vector<const VBox*> at; space->around(xz(held_at), 2.5f, at);
                for (const VBox* v : at) { char w3[120]; std::snprintf(w3, sizeof(w3), " = %s%s, %.1f m/s", VehicleSpace::name(v->key).c_str(), (v->flags & kVsParked) ? " (parked)" : "", double(glm::length(v->vel))); what += w3; break; }
            }
            if (held_hole) {
                static const char* kWhy[] = { "not looked", "not its turn - a vehicle before it", "the other direction's turn", "the strip beside it is taken", "no strip to drive", "backing for room", "going round" };
                char w2[160]; std::snprintf(w2, sizeof(w2), " [at a hole: %s; before it (%.0f, %.0f); way round failed %d times]", kWhy[std::min<int>(c.hole_why, 6)], double(c.hole_first.x), double(c.hole_first.z), c.pass_fail);
                what += w2;
            }
            char b[560]; std::snprintf(b, sizeof(b), "[commute] car %d stuck %s at (%.0f, %.0f) on %s, held by %s %d at (%.0f, %.0f) (gap %.1f): waits, off the road once nobody sees it", k, kPhaseName[c.phase], double(c.pos.x), double(c.pos.z),
                                       P.pts[path_idx(P, c.s)].lane >= 0 ? lanes[size_t(P.pts[path_idx(P, c.s)].lane)].name.c_str() : "a bay", what.c_str(), held_by, double(held_at.x), double(held_at.z), double(held_gap));
            log << b << '\n';
        }
        // GETTING UNSTUCK (2026-12-03, the planner; npc/manoeuvre.h stuck_decide - one decision for every system): stood
        // eight seconds where it should drive, it works out WHY - waiting by the rules (a light, a boom, giving way,
        // somebody on foot), a queue that moves, a queue that does not, something that stands for good, the guard holding
        // it against something (wedged), off its way, in a hole - and acts: waits, or asks the planner for a way back
        // onto its route from where it stands (which backs and corrects as far as it must). Round what stands for good
        // and the turn in a long queue are taken above (look_round, the queue's turn) - by the same numbers.
        if (plans() && !c.dead && !P.rev && !c.man_ticket && !c.man_again && c.stand > 8.0f && v_path > 0.5f) {
            c.stuck_look -= dt;
            if (c.stuck_look <= 0.0f) {
                c.stuck_look = 2.0f;
                StuckIn in;
                in.stood = c.still_t;
                in.waits_by_rule = c.waiting || held_kind == 3 || (held_kind == 2 && bar_at(held_at)) || (space->blocked_for(key_of(c)) > 1.0f && (vs_sys(c.gblock) == VSys::None || vs_sys(c.gblock) == VSys::People || vs_sys(c.gblock) == VSys::Walker));
                in.ahead = held_kind == 1 || held_kind == 2;
                in.ahead_for_good = held_wreck;
                in.ahead_moved = held_by >= 0 && cars[size_t(held_by)].still_t < 12.0f;
                in.behind = !last_in_queue(c);
                in.guard_s = space->blocked_for(key_of(c));
                { const glm::vec3 on = path_at(P, c.s); in.off_path = glm::distance(xz(on), xz(c.pos)) - std::abs(c.yl); }
                in.in_hole = in_hole(c);
                in.closed_ahead = block_ahead(c, 700.0f) != nullptr;
                const StuckOut o = stuck_decide(in);
                if (o.why != StuckWhy::Moving && c.stuck_said != uint8_t(o.why) + 1 && (man->logging() || (o.act == StuckDo::BackAndCorrect && P.pts[path_idx(P, c.s)].v > kParkV + 1.5f))) {
                    c.stuck_said = uint8_t(o.why) + 1;
                    static const char* kDo[] = { "nothing", "waits", "plans a way round", "backs and corrects: plans a way back onto its route", "turns round when it can" };
                    char b[240]; std::snprintf(b, sizeof(b), "[commute] car %d stands at (%.0f, %.0f) for %.0f s: %s - %s", k, double(c.pos.x), double(c.pos.z), double(c.still_t), stuck_name(o.why), kDo[std::min<int>(int(o.act), 4)]);
                    log << b << '\n';
                }
                // (not in the car park's aisles and bays: there it eases back onto its line by itself, below)
                if (o.act == StuckDo::BackAndCorrect && man->can_build() && P.pts[path_idx(P, c.s)].v > kParkV + 1.5f) {
                    bool no_goal = false;
                    if (!ask_plan(c, k, P, c.s + 7.0f, kManFree, 0, &no_goal)) c.stuck_look = no_goal ? 10.0f : 0.3f;
                }
            }
        } else if (c.stand < 1.0f) c.stuck_said = 0;
        const bool hard = vt < c.v - 3.0f;
        // move (THE GUARD after it: npc/vehicle_space.h - a move into anything is undone, the car stands)
        const glm::vec3 g_pos = c.pos, g_rear = c.rear; const float g_yaw = c.yaw, g_s = c.s, g_steer = c.steer, g_yl = c.yl;
        { const float yr = (c.passing && c.pass_hole ? 2.2f : c.passing || c.yl < 0.0f ? 1.3f : 0.6f) * dt; if (c.v > 0.2f || yl_to < c.yl) c.yl += std::clamp(yl_to - c.yl, -yr, yr); }
        bool near_now = car_like(c);
        // (2026-12-11: the coarse step below PUTS the car on its way. One off its way - slid there by a blow - with a
        //  player near drives back onto it instead: nothing near a player is put anywhere)
        if (!near_now && watched(c.pos, kPutAway)) {
            glm::vec2 d; const glm::vec3 on = path_at(P, c.s, &d);
            near_now = glm::distance(xz(on) + glm::vec2(-d.y, d.x) * c.yl, xz(c.pos)) > 1.0f;
        }
        if (near_now && !c.near_) { const glm::vec2 f = fwd_of(c.yaw); c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f); c.steer = 0.0f; }
        c.near_ = near_now;
        if (c.near_) {
            float look = P.rev ? 2.2f : std::clamp(c.v * 0.75f, 3.0f, 25.0f);
            // (2026-12-01: shorter in a turn - a far target across a T's corner pulls the car over the verge: the look
            //  is cut so the path turns no more than ~17 degrees between here and the target)
            if (!P.rev && look > 3.0f) {
                glm::vec2 d0, d1;
                path_at(P, c.s, &d0); path_at(P, std::min(c.s + look, P.len), &d1);
                const float turn = std::acos(std::clamp(glm::dot(d0, d1), -1.0f, 1.0f));
                if (turn > 0.3f) look = std::max(3.0f, look * 0.3f / turn);
            }
            glm::vec3 tgt = path_at(P, std::min(c.s + look, P.len));
            if (c.s + look > P.len) { glm::vec2 d; path_at(P, P.len, &d); tgt += glm::vec3(d.x, 0.0f, d.y) * (c.s + look - P.len); }
            if (std::abs(c.yl) > 0.01f) { glm::vec2 d; path_at(P, std::min(c.s + look, P.len), &d); tgt += glm::vec3(-d.y, 0.0f, d.x) * c.yl; }      // (making way: right of its path; round a wreck: left of it)
            drive(c, tgt, vt, dt, P.rev, hard);
            // (how far along: the nearest point ahead, never back)
            for (int it = 0; it < 120 && c.s < P.len; ++it) {
                const glm::vec3 a = path_at(P, c.s), b = path_at(P, std::min(c.s + 0.25f, P.len));
                if (glm::dot(xz(b - c.pos), xz(b - c.pos)) >= glm::dot(xz(a - c.pos), xz(a - c.pos))) break;
                c.s = std::min(c.s + 0.25f, P.len);
            }
            // (a route may step back a little where one lane hands over to the next - the walk above stops there for
            //  good, the car drives on off its route and stands. So: the nearest point within the next 5 m, if nearer.)
            {
                const glm::vec3 a = path_at(P, c.s);
                float best = glm::dot(xz(a - c.pos), xz(a - c.pos)), bs = c.s;
                for (float ds = 0.5f; ds <= 5.0f && c.s + ds <= P.len; ds += 0.5f) {
                    const glm::vec3 q = path_at(P, c.s + ds);
                    const float d2 = glm::dot(xz(q - c.pos), xz(q - c.pos));
                    if (d2 < best - 0.01f) { best = d2; bs = c.s + ds; }
                }
                c.s = bs;
            }
            glm::vec2 d; const glm::vec3 on = path_at(P, c.s, &d);
            c.pos.y = on.y;
            const float off = glm::distance(xz(on) + glm::vec2(-d.y, d.x) * c.yl, xz(c.pos));      // (from where it means to be)
            if (off > 2.5f && !c.off_logged) {
                c.off_logged = true; ++n_off;
                char b[200]; std::snprintf(b, sizeof(b), "[commute] car %d is %.1f m off its path at (%.0f, %.0f) on %s, %.1f m/s", k, double(off), double(c.pos.x), double(c.pos.z),
                                           P.pts[path_idx(P, c.s)].lane >= 0 ? lanes[size_t(P.pts[path_idx(P, c.s)].lane)].name.c_str() : "a bay", double(c.v));
                log << b << '\n';
            }
            // (2026-12-03: in sight nothing is PUT anywhere - a car that has lost its path plans its way back onto it.
            //  2026-12-11: "in sight" is anywhere a player is near, not only where he looks - a car struck and left behind
            //  his back was put back where it had been struck while he stood beside it: watched, not seen)
            if (off > 6.0f && watched(c.pos, kPutAway)) {
                if (plans() && !c.man_ticket && !c.man_again) { c.man_again = kManFree; c.man_goal_s = c.s + 8.0f; c.man_look = 0.0f; c.man_key = 0; }
            } else
            if (off > 6.0f) {          // (lost it altogether, nobody near: back on its path, where it is)
                c.pos = on; c.yaw = yaw_of(P.rev ? -d : d); const glm::vec2 f = fwd_of(c.yaw);
                c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f); c.steer = 0.0f;
            }
            if (!P.rev && c.v > 2.0f && glm::dot(fwd_of(c.yaw), d) < 0.0f) {
                c.wrong_t += dt;
                if (c.wrong_t > 1.0f && !c.wrong_logged) { c.wrong_logged = true; ++n_wrong; log << "[commute] car " << k << " faces against its way at (" << int(c.pos.x) << ", " << int(c.pos.z) << ")\n"; }
            } else c.wrong_t = 0.0f;
        } else {
            float sp = c.v;
            sp = std::max(0.0f, sp + std::clamp(vt - sp, -(hard ? 7.0f : kBrake) * dt, kAccel * dt));
            c.v = sp;
            // (a step of a fifth or half a second - THE BRAIN's MEDIUM and FAR: more than a car's length at speed. THE GUARD
            //  along the way there, every three metres: nothing is jumped over - it stops before what is on its way.)
            if (space && dt > 0.15f && sp * dt > 3.0f) {
                const int mid = int(sp * dt / 3.0f);
                for (int q = 1; q <= mid; ++q) {
                    const float sq = std::min(c.s + sp * dt * float(q) / float(mid + 1), P.len);
                    glm::vec2 dq; const glm::vec3 pq = path_at(P, sq, &dq);
                    if (space->may_move(vs_box(key_of(c), pq, yaw_of(P.rev ? -dq : dq), kCarKind[car_kind(c.look)].half_l * kVsBodyL, kCarKind[car_kind(c.look)].half_w * kVsBodyW, sp), &c.gblock)) continue;
                    sp = sp * float(q - 1) / float(mid + 1); c.v = 0.0f;      // (as far as the last place that was free)
                    break;
                }
            }
            c.s = std::min(c.s + sp * dt, P.len);
            glm::vec2 d; c.pos = path_at(P, c.s, &d);
            c.pos += glm::vec3(-d.y, 0.0f, d.x) * c.yl;          // (making way: right of its path)
            c.yaw = yaw_of(P.rev ? -d : d);
        }
        // BACKING OUT MAKES WAY (2026-12-02): a car backing out of its bay and a car coming down the aisle met tail
        // to flank - the guard held both, each in the other's way, and the aisle filled up behind them (the stuck
        // log: the car park's jam). The one backing out gives way: held 1.5 s by a vehicle, it drives back into its
        // bay for 3 s (as far as it had come), the other passes, and it backs out again.
        // (BACKING UP FOR ROOM before a hole: slowly along its way, as far as asked and as the car behind lets it)
        if (space && !P.rev && c.back_left > 0.0f) {
            const float ds = std::min(c.s, 1.2f * dt);
            bool moved = false;
            if (ds > 1e-4f && c.v < 0.3f) {
                glm::vec2 d; const glm::vec3 bp = path_at(P, c.s - ds, &d);
                const float by = yaw_of(d);
                uint32_t blk = 0;
                if (space->may_move(vs_box(key_of(c), bp, by, kCarKind[car_kind(c.look)].half_l * kVsBodyL, kCarKind[car_kind(c.look)].half_w * kVsBodyW, 0.0f), &blk)) {
                    c.pos = bp; c.yaw = by; c.s -= ds; const glm::vec2 f = fwd_of(c.yaw); c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f); c.steer = 0.0f; c.v = 0.0f; c.yl = 0.0f;
                    c.back_left -= ds; moved = true; c.back_wait = 0.0f;
                }
            } else if (c.v >= 0.3f) moved = true;      // (still rolling: it stops first)
            if (!moved) { c.back_left = 0.0f; c.back_wait = 0.0f; if (!c.back_asked) c.back_fail = true; c.back_asked = false; }      // (no room behind: it tries from where it is)
            else if (c.back_left <= 0.0f) c.back_asked = false;
        }
        if (space && P.rev && c.yield_t > 0.0f) {
            c.yield_t -= dt;
            const float ds = std::min(c.s, 1.2f * dt);
            if (ds > 1e-4f) {
                glm::vec2 d; const glm::vec3 bp = path_at(P, c.s - ds, &d);
                const float by = yaw_of(-d);
                if (space->may_move(vs_box(key_of(c), bp, by, kCarKind[car_kind(c.look)].half_l * kVsBodyL, kCarKind[car_kind(c.look)].half_w * kVsBodyW, 0.0f))) {
                    c.pos = bp; c.yaw = by; c.s -= ds; const glm::vec2 f = fwd_of(c.yaw); c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f); c.steer = 0.0f; c.v = 0.0f;
                }
            }
        }
        // THE GUARD (npc/vehicle_space.h): into something it was not in already - undone, it stands
        if (space) {
            const VBox to = box_of(c);
            const bool ok = space->may_move(to, &c.gblock);
            space->note_blocked(key_of(c), !ok, dt);
            if (P.rev && !ok && c.yield_t <= 0.0f && vs_sys(c.gblock) != VSys::People && vs_sys(c.gblock) != VSys::Walker && space->blocked_for(key_of(c)) > 1.5f) c.yield_t = 3.0f;
            if (!ok) {
                c.pos = g_pos; c.rear = g_rear; c.yaw = g_yaw; c.s = g_s; c.steer = g_steer; c.yl = g_yl; c.v = 0.0f;
                // (into a bay, out of it, in the aisles - slowly: a car that has swung off its line and would brush the next one
                //  eases back onto its line, a few centimetres a step, where that touches nothing - as a driver straightens up)
                // (somebody on foot who cannot get past it - in an aisle between parked rows, at the door it waits by: after
                //  3 s it backs up along its way, slowly, up to 4 m, to give him room; then on again)
                if (vs_sys(c.gblock) == VSys::People && space->blocked_for(key_of(c)) > 3.0f && !P.rev && c.backed < 4.0f && c.s > 0.2f) {
                    glm::vec2 d; const glm::vec3 bp = path_at(P, c.s - 0.1f, &d);
                    const float by = yaw_of(d);
                    if (space->may_move(vs_box(key_of(c), bp, by, kCarKind[car_kind(c.look)].half_l * kVsBodyL, kCarKind[car_kind(c.look)].half_w * kVsBodyW, 0.0f))) {
                        c.pos = bp; c.yaw = by; c.s -= 0.1f; c.backed += 0.1f; const glm::vec2 f = fwd_of(c.yaw); c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f); c.steer = 0.0f;
                    }
                } else if (P.pts[path_idx(P, c.s)].v <= kParkV + 1.5f && space->blocked_for(key_of(c)) > 1.0f) {
                    glm::vec2 d; const glm::vec3 on = path_at(P, c.s, &d);
                    const float yw = yaw_of(P.rev ? -d : d);
                    glm::vec3 np = c.pos; const glm::vec3 dp = on - c.pos;
                    const float L = glm::length(glm::vec2(dp.x, dp.z));
                    if (L > 1e-3f) { np.x += dp.x / L * std::min(L, 0.08f); np.z += dp.z / L * std::min(L, 0.08f); }
                    const float ny = c.yaw + std::clamp(std::remainder(yw - c.yaw, 6.2831853f), -0.04f, 0.04f);
                    if (space->may_move(vs_box(key_of(c), np, ny, kCarKind[car_kind(c.look)].half_l * kVsBodyL, kCarKind[car_kind(c.look)].half_w * kVsBodyW, 0.0f))) {
                        c.pos = np; c.yaw = ny; const glm::vec2 f = fwd_of(c.yaw); c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f); c.steer = 0.0f;
                    }
                }
            }
            else if (c.v > 1.0f) c.backed = 0.0f;
            publish(c);
        }
        // (at the end; or, driven as a car, stopped within a metre of it - pure pursuit need not put it on the last centimetre)
        return c.v < 0.35f && (c.s >= P.len - 0.35f || (P.len - c.s < 1.5f && glm::distance(xz(c.pos), xz(P.pts.back().p)) < 1.2f));
    }

    void step(float dt, const std::vector<Commute::Other>& oth, const std::vector<glm::vec3>& walkers) {
        others = &oth;
        clock += dt;
        close_doubts();
        // the bodies everybody looks for on his path, in a grid
        bodies.clear(); grid.clear();
        occ.assign(lanes.size(), {});
        for (size_t k = 0; k < cars.size(); ++k) {
            const Car& c = cars[k];
            if (!c.present) continue;
            const glm::vec2 f = fwd_of(c.yaw) * (c.path && c.path->rev ? -1.0f : 1.0f);
            const bool moving = c.path && (c.phase == ToWork || c.phase == ToHome || c.phase == BackOut);
            bodies.push_back({ c.pos, moving ? f * c.v : glm::vec2(0.0f), kCarKind[car_kind(c.look)].half_l, kCarKind[car_kind(c.look)].half_w, int(k), false });
            if (moving) { const PathPt& q = c.path->pts[path_idx(*c.path, c.s)]; if (q.lane >= 0) occ[size_t(q.lane)].push_back({ q.lu + (c.s - q.s), c.v }); }
        }
        for (const Commute::Other& o : oth) bodies.push_back({ o.pos, fwd_of(o.yaw) * o.speed, o.hl, o.hw, -1, false, o.hole });
        for (const glm::vec3& w : walkers) bodies.push_back({ w, glm::vec2(0.0f), 0.3f, 0.3f, -1, true });
        if (space)                                     // (and their own people on foot - the car park's walks cross its aisles: braked for, not met by the guard)
            for (const Car& c : cars) if ((c.phase == WalkIn || c.phase == WalkOut) && !c.p_hidden && !c.pdead) bodies.push_back({ c.p_pos, glm::vec2(0.0f), 0.3f, 0.3f, -1, true });
        for (size_t i = 0; i < bodies.size(); ++i) grid[gkey(int(std::floor(bodies[i].p.x / kCell)), int(std::floor(bodies[i].p.z / kCell)))].push_back(int(i));
        if (space) { std::vector<std::pair<uint32_t, uint32_t>> as; space->take_asides(100000u, 200000u, as); }      // (asked to step aside: they go round by themselves - walk_on_clear)
        for (const Car& c : cars) { publish(c); publish_person(c); }          // (where each stands now - parked, garaged, taken: npc/vehicle_space.h)
        // (the first step in a space: a car that populate put on or in another vehicle - of any system - is not there
        //  after all, it is at home; nobody has seen the world yet)
        if (space && !settled) {
            settled = true;
            int n = 0;
            for (Car& c : cars) if (c.present && !space->free(box_of(c), 0.0f)) { go_home(c, false); publish(c); ++n; }
            if (n) log << "[commute] " << n << " cars put on top of another vehicle when the world was made are at home instead\n";
        }

        // (the gates at the holes: their waits run down; every 10 s each says how long its queue is - VIBE_LOG_COMMUTE)
        for (HoleGate& G : gates) {
            for (int i = 0; i < 2; ++i) { G.hold[i] = std::max(0.0f, G.hold[i] - dt); G.want[i] = std::max(0.0f, G.want[i] - dt); }
            G.said += dt;
            if (G.said >= 10.0f) {
                G.said = 0.0f;
                int q = 0, out = 0;
                for (const Car& c : cars) {
                    if (!c.present || c.dead || (c.phase != ToWork && c.phase != ToHome) || glm::distance(xz(c.pos), xz(G.p)) > 500.0f) continue;
                    if (c.passing && c.pass_hole) ++out; else if (c.stand > 2.0f) ++q;
                }
                if (q > 0 || out > 0 || G.most > 0) {
                    char b[200]; std::snprintf(b, sizeof(b), "[commute] hole at (%.0f, %.0f): %d queued within 500 m, %d going round now, %d gone round so far", double(G.p.x), double(G.p.z), q, out, G.passed);
                    log << b;
                    // (2026-12-04: and how the passage stands, and what the car at the head of each side is doing)
                    if (man) {
                        log << "; passage: " << man->passages().state(xz(G.p)) << "; heads:";
                        static const char* kWhy[] = { "not looked", "a vehicle before it", "the other side's turn", "the strip is taken", "no strip", "backing for room", "going round" };
                        for (size_t hk = 0; hk < cars.size(); ++hk) {
                            const Car& hc = cars[hk];
                            if (!hc.present || !hc.path || glm::distance(xz(hc.pos), xz(G.p)) > 60.0f || !(hc.at_hole || hc.man.on || hc.man_ticket || hc.man_again || hc.man_pend)) continue;
                            glm::vec2 hd; path_at(*hc.path, hc.s, &hd);
                            log << " car " << hk << " (side " << man->passages().side(xz(G.p), hd) << ", " << (hc.man.on ? (hc.man_rev ? "on its plan, backing" : "on its plan") : hc.man_ticket ? "waits for a plan" : hc.man_again ? "asks again" : hc.man_pend ? "rolls up to its plan" : kWhy[std::min<int>(hc.hole_why, 6)]) << ", " << int(hc.still_t) << " s still)";
                        }
                    }
                    log << '\n';
                }
                G.most = q + out;
                { const int dn = G.passed - G.passed_last; G.passed_last = G.passed; if (q > 0) G.per_car = 0.5f * G.per_car + 0.5f * (dn > 0 ? 10.0f / float(dn) : 30.0f); }
                // A BUSY PASSAGE (Block::soft)
                if (!G.busy && q >= kBusyOn) {
                    G.busy = true; ++n_busy;
                    for (int i = 0; i < 2; ++i) {
                        if (G.ln[i] < 0) continue;
                        bool have = false;
                        for (const Block& o : blocks) if (o.lane == G.ln[i] && glm::distance(xz(o.pos), xz(G.p)) < 12.0f) have = true;
                        if (!have) { Block B; B.lane = G.ln[i]; B.lu = G.lnu[i]; B.pos = G.p; B.dir = G.lnd[i]; B.soft = true; blocks.push_back(B); }
                    }
                    char b[200]; std::snprintf(b, sizeof(b), "[commute] the passage at (%.0f, %.0f) is busy (%d queued): new trips go another way or wait until the queue is down", double(G.p.x), double(G.p.z), q);
                    log << b << '\n';
                } else if (G.busy && q <= kBusyOff) {
                    G.busy = false;
                    for (size_t i = blocks.size(); i-- > 0;) if (blocks[i].soft && glm::distance(xz(blocks[i].pos), xz(G.p)) < 12.0f) blocks.erase(blocks.begin() + long(i));
                    char b[200]; std::snprintf(b, sizeof(b), "[commute] the passage at (%.0f, %.0f) is free again (%d queued)", double(G.p.x), double(G.p.z), q);
                    log << b << '\n';
                }
            }
        }
        // (a closed road is open again when what stood there is gone - looked at every 5 s)
        block_chk -= dt;
        if (block_chk <= 0.0f && !blocks.empty()) {
            block_chk = 5.0f;
            for (size_t i = blocks.size(); i-- > 0;) {
                if (blocks[i].soft) continue;
                bool there = false;
                for (const Body& b : bodies) if (!b.walker && glm::distance(xz(b.p), xz(blocks[i].pos)) < 5.0f && stands_for_good(b)) { there = true; break; }
                // (... or somebody - a commuter, a traffic car - got round it in the last minute)
                const bool round = man && man->since_round(xz(blocks[i].pos), 15.0f, blocks[i].dir) < 600;
                if (there && !round) continue;
                open_block(i, round ? ": somebody got round" : "");
            }
        }
        // THE BRAIN (npc/brain.h): each commuter when it is due, with the time since its own last step
        for (size_t ki = 0; ki < cars.size(); ++ki) {
            Car& c = cars[ki];
            if (brain && c.slot >= 0) { if (!brain->due(c.slot)) continue; c.stepped = true; step_one(c, int(ki), brain->dt(c.slot)); }
            else { c.stepped = true; step_one(c, int(ki), dt); }
        }
    }
    void step_one(Car& c, int k, float dt) {
        {
            if (c.act != Act::None) c.act_t += dt;
            switch (c.phase) {
            case Home: {
                // HOME'S OWN CAR PARK (the airfield's staff car park): his car stands in its bay while somebody sees
                // it; unseen, it is gone (as a car at the garage)
                const bool parked_home = c.present && home_bay(c.bay);
                if (parked_home && !seen(c.pos, kWatch)) {
                    if (bay_user[size_t(c.bay)] == k) bay_user[size_t(c.bay)] = -1;
                    c.bay = -1; c.present = false; c.v = 0.0f; publish(c);
                }
                c.timer -= dt;
                if (c.timer > 0.0f) break;
                if (c.present && home_bay(c.bay)) {              // (still there: he comes out of his door to it)
                    if (pick_bay(c.look, -1, false, c.work) < 0) { c.timer = 30.0f; break; }
                    c.phase = WalkOut; begin_walk(c, false); publish_person(c);
                    break;
                }
                // (no car of his stands there any more: he leaves by the garage, as before - a car put into a free bay for him
                //  to walk out to doubled the moves in the car park's one aisle, and at the airfield's rate it locked: 2026-12-07)
                const CommuteSetup::Home& h = setup.homes[size_t(c.home)];
                const Lane& O = lanes[size_t(h.out_lane + 2)];
                const glm::vec3 at = O.p.front();
                bool free = !seen(at, kWatch);
                for (const Body& b : bodies) if (free && glm::distance(xz(b.p), xz(at)) < 11.0f) free = false;
                if (free && space && O.p.size() > 1) {         // (and nothing of any other system there: npc/vehicle_space.h)
                    const glm::vec2 od = xz(O.p[1]) - xz(O.p[0]);
                    free = space->free(vs_box(key_of(c), at, yaw_of(glm::length(od) > 1e-3f ? glm::normalize(od) : glm::vec2(0.0f, -1.0f)),
                                              kCarKind[car_kind(c.look)].half_l, kCarKind[car_kind(c.look)].half_w), 1.0f);
                }
                if (!free) { c.timer = 5.0f; break; }
                const int bay = pick_bay(c.look, -1, false, c.work);
                if (bay < 0) { c.timer = 30.0f; break; }
                c.bay = bay;
                auto P = path_to_bay(c, bay);
                if (!P) { ++n_fail; c.bay = -1; c.timer = 120.0f; break; }
                bay_user[size_t(bay)] = k;
                c.present = true; c.p_hidden = true; c.p_in_car = true; c.v = 0.0f;
                start_path(c, P); c.phase = ToWork;
                publish(c);                    // (at once: another leaving the same home in this step sees it there)
                log_plan(k, c, *P, "home -> tower");
                break; }
            case ToWork: case ToHome: case BackOut: {
                if (!c.path) { go_home(c, false); break; }
                const bool end = drive_lod(c, k, dt);
                if (c.stand > 40.0f && !c.dead && !seen(c.pos, 300.0f)) { go_home(c, false); break; }      // (stood 40 s, nobody sees it: off the road - never through what holds it)
                if (c.dead) {
                    c.gone_t += dt;
                    // (2026-12-10, npc/tow_rule.h tow_may_clear: with a player within 400 m it waits for the recovery truck; far from everybody it goes - and is told, so that it can stand in the tow yard)
                    if (c.v < 0.1f && tow_may_clear(c.gone_t, 60.0f, watched(c.pos, kTowNear))) { if (cleared.size() < 32) cleared.push_back(2 * k); go_home(c, false); }
                    break;
                }
                if (!end) break;
                if (c.phase == ToWork || (c.phase == ToHome && home_bay(c.bay))) {
                    // (squared up in its bay - unless that would put it into something that stands there: then it stays as it
                    //  came to rest, and is squared up as soon as that has gone: square_t, in the phases it stands parked)
                    c.square_t = square_into(c, c.bay) ? 0.0f : 1.0f;
                    publish(c);
                    c.phase = Alight; c.act = Act::CarExit; c.act_t = 0.0f;
                    c.p_hidden = false; c.p_in_car = true; c.p_pos = bay_geo[size_t(c.bay)].door; c.p_yaw = c.yaw;
                } else if (c.phase == BackOut) {
                    if (c.bay >= 0 && bay_user[size_t(c.bay)] == k) bay_user[size_t(c.bay)] = -1;
                    if (!c.next) { go_home(c, false); break; }
                    // (on to the bay it reserved: the tower's - it leaves home -, its home's own - or none: the garage)
                    const bool to_work = c.bay2 >= 0 && !home_bay(c.bay2);
                    c.bay = c.bay2; c.bay2 = -1;
                    start_path(c, c.next, 0.0f); c.next.reset(); c.phase = to_work ? ToWork : ToHome;
                } else {
                    c.phase = AtGarage; c.v = 0.0f; c.gone_t = 0.0f;
                }
                break; }
            case AtGarage:
                c.v = 0.0f;
                c.gone_t += dt;
                if (!seen(c.pos, kWatch)) { go_home(c, true); break; }
                // (looked at: it stands as a car that has just come home - but not in the next one's way.
                //  After 25 s, with another car come up behind it, it is taken off: nothing queues at a garage.)
                if (c.gone_t > 25.0f)
                    for (const Car& o : cars)
                        if (&o != &c && o.present && o.home == c.home && (o.phase == ToHome || o.phase == AtGarage) && o.gone_t <= c.gone_t &&
                            glm::distance(xz(o.pos), xz(c.pos)) < 14.0f) { go_home(c, true); break; }
                break;
            case Alight:
                if (c.pdead) { c.phase = Inside; c.timer = 1e9f; break; }
                if (c.square_t > 0.0f && c.bay >= 0 && (c.square_t -= dt) <= 0.0f) c.square_t = square_into(c, c.bay) ? 0.0f : 1.0f;
                if (c.act_t >= kActTime[int(Act::CarExit)]) { c.act = Act::None; c.phase = WalkIn; begin_walk(c, true); }
                break;
            case WalkIn:
                if (c.pdead) { c.phase = Inside; c.timer = 1e9f; break; }
                if (walk_on_clear(c, dt)) {
                    if (home_bay(c.bay)) { c.phase = Home; c.timer = home_stay(); ++n_trips; }      // (in at his own door: home - the car stays in its bay while seen; a trip done)
                    else { c.phase = Inside; c.timer = work_stay() * (c.work > 0 ? 0.4f : 1.0f); }      // (a visit to the shops is shorter than a day's work)
                    c.p_hidden = true;
                }
                publish_person(c);             // (at once: a car stepped after him in this step sees where he is)
                break;
            case Inside: {
                if (!c.present) { go_home(c, false); break; }      // (its car was taken by a player - Commute::take: the day goes on from home)
                if (c.square_t > 0.0f && c.bay >= 0 && (c.square_t -= dt) <= 0.0f) c.square_t = square_into(c, c.bay) ? 0.0f : 2.0f;
                if (c.pdead) {                   // (its driver was shot: the car is left; later, unseen, it is gone)
                    c.gone_t += dt;
                    if (c.gone_t > 120.0f && !watched(c.pos, 250.0f)) go_home(c, false);
                    break;
                }
                c.timer -= dt;
                if (c.timer > 0.0f) break;
                // (home's garage seen and cars waiting there: a while longer at work)
                const CommuteSetup::Home& h = setup.homes[size_t(c.home)];
                const glm::vec3 g = lanes[size_t(h.in_lane + 2)].p.back();
                int queue = 0; for (const Car& o : cars) if (o.home == c.home && o.phase == AtGarage) ++queue;
                if (queue >= 3 && watched(g, kWatch)) { c.timer = 60.0f; break; }
                c.phase = WalkOut; begin_walk(c, false);
                break; }
            case WalkOut:
                if (c.pdead) { c.phase = Inside; c.timer = 1e9f; break; }
                if (walk_on_clear(c, dt)) {
                    c.phase = Board; c.act = Act::CarEnter; c.act_t = 0.0f; c.p_in_car = true;
                    c.p_pos = bay_geo[size_t(c.bay)].door; c.p_yaw = c.yaw;
                }
                publish_person(c);
                break;
            case Board:
                if (c.act_t >= kActTime[int(Act::CarEnter)]) {
                    c.act = Act::None; c.p_hidden = true;
                    if (c.timer > 0.0f) { c.timer -= dt; break; }      // (the way home was closed: he looks again in a while)
                    // (2026-12-07, the airfield's staff car park: two cars backing out of bays across the aisle from each other met in
                    //  its middle and held each other for good - the guard lets neither move into the other. One backs out at a time
                    //  within 11 m: the next waits in its bay until the one before has gone off along the aisle.)
                    if (backing_near(c)) break;
                    if (home_bay(c.bay)) {       // (he leaves home from its own car park: to work)
                        const int tb = pick_bay(c.look, -1, false, c.work);
                        if (tb < 0) { c.timer = 30.0f; break; }
                        auto out = path_out_of_bay(c.bay);
                        auto to = path_to_bay(c, tb, bay_geo[size_t(c.bay)].u_out, out_lane(c.bay));
                        if ((!out || !to) && !blocks.empty()) { c.timer = 20.0f; break; }
                        if (!out || !to) { ++n_fail; go_home(c, false); break; }
                        bay_user[size_t(tb)] = k; c.bay2 = tb;
                        log_plan(k, c, *to, "home's car park -> tower");
                        c.next = to; start_path(c, out); c.phase = BackOut;
                        break;
                    }
                    // THE TASK: home. The whole way is planned now: out of the bay, and the route.
                    auto out = path_out_of_bay(c.bay);
                    const int hb = has_own_park(c.home) ? pick_bay(c.look, c.home) : -1;      // (home's own car park, when it has a bay free)
                    auto home = hb >= 0 ? path_to_bay(c, hb, bay_geo[size_t(c.bay)].u_out, out_lane(c.bay)) : nullptr;
                    const bool own = home != nullptr;
                    if (!own) home = path_home(c, c.bay);
                    // (the way home is closed: he waits in his car where he is and looks again - not put home)
                    if ((!out || !home) && !blocks.empty()) { c.timer = 20.0f; break; }
                    if (!out || !home) { ++n_fail; go_home(c, false); break; }
                    if (own) { bay_user[size_t(hb)] = k; c.bay2 = hb; }
                    log_plan(k, c, *home, "tower -> home");
                    c.next = home; start_path(c, out); c.phase = BackOut;
                }
                break;
            }
        }
    }
};

Commute::Commute() : d_(new Impl) {}
Commute::~Commute() = default;
bool Commute::build(const CommuteSetup& s, const Road& road, float lane) { return d_->build(s, road, lane); }
bool Commute::ready() const { return d_->ok; }
void Commute::populate(uint32_t seed, int count) { d_->populate(seed, count); }
int Commute::count() const { return int(d_->cars.size()); }

void Commute::set_brain(Brain* brain) { d_->brain = brain; }
void Commute::brain_place() { if (d_->ok) d_->brain_place(); }
int Commute::level(int k) const {
    if (k < 0 || size_t(k) >= d_->cars.size() || !d_->brain || d_->cars[size_t(k)].slot < 0) return 0;
    return int(d_->brain->level(d_->cars[size_t(k)].slot));
}
bool Commute::shown(int k, int& every) const {
    if (k < 0 || size_t(k) >= d_->cars.size()) { every = 1; return true; }
    const Car& c = d_->cars[size_t(k)];
    every = d_->brain && c.slot >= 0 ? d_->brain->every(c.slot) : 1;
    return c.stepped;
}
void Commute::set_solid(std::function<bool(glm::vec3 p, float r)> solid) { d_->solid = std::move(solid); }
void Commute::set_centre(TrafficCentre* centre) { d_->centre = centre; }
void Commute::set_crossings(Crossings* crossings) { d_->crossings = crossings; }
void Commute::set_planner(Manoeuvre* planner) { d_->man = planner; }
void Commute::set_land(const PlanLand& land) { d_->land = land; }
int  Commute::roads_closed() const { int n = 0; for (const auto& b : d_->blocks) if (!b.soft) ++n; return n; }
void Commute::set_space(VehicleSpace* space) {
    if (d_->space && d_->space != space) d_->space->drop_system(VSys::Commute);
    d_->space = space;
}
void Commute::step(float dt, const std::vector<Other>& others, const std::vector<glm::vec3>& walkers, float hours) {
    if (!d_->ok) return;
    const auto t0 = std::chrono::steady_clock::now();
    d_->hours = hours;
    d_->step(dt, others, walkers);
    for (const Car& c : d_->cars) d_->publish_person(c);      // (where its people on foot are now: npc/vehicle_space.h)
    d_->cost_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); ++d_->cost_n;
}

void Commute::views(std::vector<View>& out, int base) const {
    const auto& cars = d_->cars;
    for (size_t k = 0; k < cars.size(); ++k) {
        const Car& c = cars[k];
        View v;
        v.id = uint16_t(base + 2 * int(k)); v.kind = Kind::Car; v.look = c.look; v.hidden = !c.present;
        const bool moving = c.phase == ToWork || c.phase == ToHome || c.phase == BackOut;
        v.pose = moving && !c.dead ? Pose::Drive : Pose::Park;
        v.pos = c.present ? c.pos : glm::vec3(c.pos.x, -20000.0f, c.pos.z); v.yaw = c.yaw;
        v.speed = moving ? (c.man.on ? (c.man_rev ? -c.v : c.v) : c.turning ? (c.turn_rev ? -c.v : c.v) : (c.path && c.path->rev ? -c.v : c.v)) : 0.0f;
        out.push_back(v);
        View p;
        p.id = uint16_t(base + 2 * int(k) + 1); p.kind = Kind::Person; p.look = c.plook;
        p.hidden = c.p_hidden || c.pdead;
        const bool in_car = c.p_in_car && c.present && !c.pdead;
        p.car = in_car ? v.id : kNoCar; p.seat = 0;
        if (p.hidden && !in_car) p.car = kNoCar;
        p.pos = p.hidden ? (in_car ? c.pos : glm::vec3(c.pos.x, -20000.0f, c.pos.z)) : c.p_pos;
        p.yaw = c.p_hidden ? c.yaw : c.p_yaw;
        p.pose = (c.phase == WalkIn || c.phase == WalkOut || c.abandoned) ? (c.scared > 0.0f ? Pose::Run : Pose::Walk) : Pose::Stand;
        p.speed = p.pose != Pose::Stand ? c.p_v : 0.0f;
        if (p.pose == Pose::Run) p.mood = mood_byte(Mood::Flee, 0);
        p.act = c.act; p.act_t = c.act_t;
        if (c.act != Act::None) p.aim = c.pos;
        out.push_back(p);
    }
}

void Commute::on_course(std::vector<OnCourse>& out) const {
    const auto& cars = d_->cars;
    for (size_t k = 0; k < cars.size(); ++k) {
        const Car& c = cars[k];
        if (!c.present || !c.path || !(c.phase == ToWork || c.phase == ToHome)) continue;
        const PathPt& q = c.path->pts[path_idx(*c.path, c.s)];
        if (q.lane < 0 || q.lane > 1) continue;
        const Lane& L = d_->lanes[size_t(q.lane)];
        float cs = 0.0f; lane_at(L, q.lu + (c.s - q.s), nullptr, &cs);
        out.push_back({ cs, d_->lane_off * float(L.cdir), c.v * float(L.cdir), kCarKind[car_kind(c.look)].half_l, kCarKind[car_kind(c.look)].half_w, 200000 + int(k) });
    }
}

void Commute::beside_course(std::vector<Beside>& out) const {
    const auto& cars = d_->cars;
    for (size_t k = 0; k < cars.size(); ++k) {
        const Car& c = cars[k];
        if (!c.present || !c.path || !(c.phase == ToWork || c.phase == ToHome) || c.path->pts.empty()) continue;
        const PathPt& q = c.path->pts[path_idx(*c.path, c.s)];
        if (q.lane < 2 || size_t(q.lane) >= d_->lanes.size()) continue;
        const Lane& L = d_->lanes[size_t(q.lane)];
        if (L.cs_hint.empty()) continue;
        const size_t pk = std::min(L.cs_hint.size() - 1, size_t(std::upper_bound(L.u.begin(), L.u.end(), q.lu + (c.s - q.s)) - L.u.begin()));
        if (L.cs_hint[pk] < 0.0f) continue;
        out.push_back({ c.pos, c.yaw, c.v, kCarKind[car_kind(c.look)].half_l, kCarKind[car_kind(c.look)].half_w, L.cs_hint[pk], 200000 + int(k) });
    }
}

void Commute::cars_near(glm::vec3 p, float r, std::vector<glm::vec4>& out) const {
    for (const Car& c : d_->cars)
        if (c.present && glm::distance(xz(c.pos), xz(p)) < r) out.push_back(glm::vec4(c.pos.x, c.pos.z, c.yaw, kCarKind[car_kind(c.look)].half_l));
}

bool Commute::kill(int k) {
    if (k < 0 || size_t(k / 2) >= d_->cars.size()) return false;
    Car& c = d_->cars[size_t(k / 2)];
    const bool person = (k & 1) != 0;
    const bool driving = c.present && (c.phase == ToWork || c.phase == ToHome || c.phase == BackOut);
    if (person && !c.p_hidden && !c.pdead) { c.pdead = true; c.p_hidden = true; c.act = Act::None; c.gone_t = 0.0f; if (c.phase == Board) { c.phase = Inside; c.timer = 1e9f; } return true; }
    if (person && c.pdead) return false;                  // (shot already)
    if ((person && c.p_hidden && driving) || (!person && driving && !c.dead)) { c.dead = true; c.pdead = true; c.gone_t = 0.0f; return true; }
    // IN A CAR THAT STANDS (2026-12-04, the owner: "a car parked with dozens of people inside"): come home and
    // standing at the garage in sight (AtGarage), or in its bay waiting for a closed road to open (Board, the
    // act done). The views show him in the seat, so he can be shot there - and this said no: he stayed in the
    // seat, was drawn again the next frame, and every further shot left one more body in the car. He is gone
    // now; the car is left as one whose driver was shot beside it (Inside: later, unseen, it is gone).
    if (person && c.p_hidden && c.p_in_car && c.present) {
        c.pdead = true; c.act = Act::None; c.gone_t = 0.0f;
        if (c.phase != AtGarage) { c.phase = Inside; c.timer = 1e9f; }
        return true;
    }
    return false;
}

// TAKEN BY A PLAYER (2026-12-01, the owner: "make sure we can drive every car, also from NPCs"). Car view k
// (even) that stands or barely rolls (kTakeSpeed: parked in its bay, or stopped on the road for somebody on
// foot) leaves the commuters' world - the game makes it a players' car. Its driver, at the wheel or beside
// it, runs (the crowd's run: `scared`): from the road 25 m off to the left and is gone; at the car park back
// into the tower. One at work finds no car and goes home another way (Inside). The day goes on from home.
bool Commute::push(int k, glm::vec3 dv, float spin) {
    if (k < 0 || (k & 1) || size_t(k / 2) >= d_->cars.size() || !std::isfinite(dv.x + dv.z + spin)) return false;
    Car& c = d_->cars[size_t(k / 2)];
    if (!c.present || (c.phase != ToWork && c.phase != ToHome && c.phase != BackOut)) return false;
    glm::vec2 d(dv.x, dv.z);
    const float hit = glm::length(d);
    if (hit > 30.0f) d *= 30.0f / hit;
    const glm::vec2 f = (c.path && c.path->rev) ? -fwd_of(c.yaw) : fwd_of(c.yaw);      // (the way it moves: backing out of a bay, its tail)
    const float along = glm::dot(d, f);
    // (what goes along it is its speed - from a crawl on, and only down to a stand: past that the blow slides it,
    //  2026-12-09 - a car struck head-on is thrown back, not stopped dead; a standing one rolls, brakes let go)
    if (c.v > 1.5f && c.v + along >= 0.0f) { c.v += along; d -= f * along; }
    else { d += f * c.v; c.v = 0.0f; }                   // (its own speed and the blow, all of it a slide)
    c.knock_loose = car_slide::kLooseTime;
    c.knock += d;
    c.knock_w = std::clamp(c.knock_w + spin, -2.5f, 2.5f);
    if (hit > 3.0f) c.shaken = std::max(c.shaken, std::min(2.0f + hit * 0.4f, 7.0f));
    if (hit >= 16.0f) c.dead = true;                      // (a wreck: it stands for good where it stops, as a car whose driver was shot)
    c.was_struck = true;
    ++d_->n_pushed;
    return true;
}
int Commute::pushed() const { return d_->n_pushed; }
void Commute::wrecks(std::vector<World::Wreck>& out) const {
    for (size_t k = 0; k < d_->cars.size(); ++k) {
        const Car& c = d_->cars[k];
        if (!c.present || !c.dead || std::abs(c.v) > 0.1f || (c.phase != ToWork && c.phase != ToHome && c.phase != BackOut)) continue;
        World::Wreck r; r.view = int(2 * k); r.pos = c.pos; r.yaw = c.yaw; r.look = c.look;
        r.hl = kCarKind[car_kind(c.look)].half_l; r.hw = kCarKind[car_kind(c.look)].half_w;
        out.push_back(r);
    }
}
void Commute::lanes(std::vector<std::vector<glm::vec3>>& out) const { out.clear(); for (const Lane& L : d_->lanes) out.push_back(L.p); }
float Commute::lane_dist(glm::vec3 p) const { return d_->lane_dist(p); }
void Commute::wrecks_cleared(std::vector<int>& out) { out.insert(out.end(), d_->cleared.begin(), d_->cleared.end()); d_->cleared.clear(); }
bool Commute::tow(int k) {
    if (k < 0 || (k & 1) || size_t(k / 2) >= d_->cars.size()) return false;
    Car& c = d_->cars[size_t(k / 2)];
    if (!c.present || !c.dead) return false;
    if (d_->space) d_->space->drop(d_->key_of(c));
    d_->go_home(c, false);
    return true;
}
bool Commute::can_take(int k) const {
    if (k < 0 || (k & 1) || size_t(k / 2) >= d_->cars.size()) return false;
    const Car& c = d_->cars[size_t(k / 2)];
    return c.present && !c.dead && std::abs(c.v) <= kTakeSpeed;      // (Home with its car present: parked in home's own car park)
}
bool Commute::take(int k) {
    if (!can_take(k)) return false;
    Impl& w = *d_;
    Car& c = w.cars[size_t(k / 2)];
    const int me = k / 2;
    const bool at_bay = c.bay >= 0 && size_t(c.bay) < w.bay_geo.size() && (c.phase == Alight || c.phase == WalkIn || c.phase == Inside || c.phase == WalkOut || c.phase == Board);
    glm::vec3 lobby = c.pos;
    if (at_bay && !w.bay_geo[size_t(c.bay)].walk.empty()) lobby = w.bay_geo[size_t(c.bay)].walk.back();
    if (c.phase == Inside) {
        // (he is at work: nothing to see - he goes home when he would come out)
    } else if (at_bay) {
        const glm::vec3 from = c.p_hidden ? w.bay_geo[size_t(c.bay)].door : c.p_pos;
        c.walk = { from, lobby };
        c.phase = WalkIn; c.act = Act::None; c.act_t = 0.0f;
        c.walk_s = 0.0f; c.walk_len = glm::distance(from, lobby);
        c.p_pos = from; c.p_hidden = false; c.p_in_car = false; c.scared = 30.0f;
    } else if (!c.pdead) {
        // (out on the road: out of the driver's door and off to the left, running)
        const glm::vec2 f = fwd_of(c.yaw);
        const glm::vec3 left(f.y, 0.0f, -f.x);
        const glm::vec3 from = c.pos + left * 1.8f;
        c.walk = { from, from + left * 25.0f + glm::vec3(f.x, 0.0f, f.y) * 4.0f };
        c.phase = WalkIn; c.act = Act::None; c.act_t = 0.0f;
        c.walk_s = 0.0f; c.walk_len = glm::distance(c.walk[0], c.walk[1]);
        c.p_pos = from; c.p_yaw = c.yaw; c.p_hidden = false; c.p_in_car = false; c.scared = 30.0f;
    }
    if (c.bay >= 0 && size_t(c.bay) < w.bay_user.size() && w.bay_user[size_t(c.bay)] == me) w.bay_user[size_t(c.bay)] = -1;
    if (c.bay2 >= 0 && size_t(c.bay2) < w.bay_user.size() && w.bay_user[size_t(c.bay2)] == me) w.bay_user[size_t(c.bay2)] = -1;
    c.bay2 = -1;
    c.bay = -1; c.path.reset(); c.next.reset(); c.v = 0.0f;
    c.present = false;                   // (the car is the players' now: views hide it - npc_car_make shows the players' car in its place)
    w.log << "[commute] car " << me << " was taken by a player at (" << c.pos.x << ", " << c.pos.z << ")\n";
    return true;
}

void Commute::scare(glm::vec3 at, float r, float secs) {
    for (Car& c : d_->cars)
        if ((c.phase == WalkIn || c.phase == WalkOut) && !c.p_hidden && glm::distance(c.p_pos, at) < r) c.scared = std::max(c.scared, secs);
}
int Commute::running() const {
    int n = 0;
    for (const Car& c : d_->cars) n += (c.phase == WalkIn || c.phase == WalkOut) && !c.p_hidden && c.scared > 0.0f ? 1 : 0;
    return n;
}

std::string Commute::take_log() { std::string s = d_->log.str(); d_->log.str(""); d_->log.clear(); return s; }

World::CommuteCount Commute::counts() const {
    World::CommuteCount n;
    for (const Car& c : d_->cars) {
        ++n.total;
        switch (c.phase) {
        case Home: ++n.home; break;
        case ToWork: case ToHome: case BackOut: ++n.driving; if (c.waiting) ++n.waiting; if (c.near_) ++n.close; break;
        case AtGarage: ++n.driving; ++n.waiting; break;
        case Alight: case Board: ++n.parked; break;
        case WalkIn: case WalkOut: ++n.walking; ++n.parked; break;
        case Inside: ++n.inside; ++n.parked; break;
        }
    }
    n.stuck = d_->n_stuck; n.off_road = d_->n_off; n.wrong_way = d_->n_wrong; n.trips = d_->n_trips;
    return n;
}

std::string Commute::census() const {
    const World::CommuteCount n = counts();
    char b[560];
    int lv[3] = { 0, 0, 0 };
    for (const Car& c : d_->cars) if (c.present && d_->brain && c.slot >= 0 && (c.phase == ToWork || c.phase == ToHome || c.phase == BackOut)) ++lv[std::min(int(d_->brain->level(c.slot)), 2)];
    std::snprintf(b, sizeof(b), "[commute] %d commuters: %d at home, %d on the road (%d near a player, %d giving way or queued), %d at the tower (%d walking, %d inside); "
                  "trips done %d, routes planned %d (failed %d), stuck %d, off the path %d, wrong way %d; step %.3f ms; levels of those on the road: %d full, %d medium, %d far (carried along %d times, by the rules %d)",
                  n.total, n.home, n.driving, n.close, n.waiting, n.parked, n.walking, n.inside, n.trips, d_->n_plans, d_->n_fail, n.stuck, n.off_road, n.wrong_way,
                  d_->cost_n ? d_->cost_ms / d_->cost_n : 0.0, lv[0], lv[1], lv[2], d_->n_carried, d_->n_ruled);
    d_->cost_ms = 0.0; d_->cost_n = 0; d_->n_carried = d_->n_ruled = 0;
    return b;
}

bool Commute::route(const std::string& through, std::vector<glm::vec4>& pts) const {
    const Impl& w = *d_;
    pts.clear();
    if (!w.ok) return false;
    std::shared_ptr<Path> P;
    int b0 = -1; for (size_t b = 0; b < w.bay_user.size(); ++b) if (w.bay_user[b] != -2) { b0 = int(b); break; }
    Car probe; probe.home = 0; probe.factor = 1.0f;
    if (through == "tower" && b0 >= 0) P = w.path_to_bay(probe, b0);
    else if (through == "home" && b0 >= 0) P = w.path_home(probe, b0);
    else if (through.rfind("from:", 0) == 0 && b0 >= 0) {      // ("from:<home>": that home's commuter to the first bay - which way he is sent)
        probe.home = -1;
        for (size_t h = 0; h < w.setup.homes.size(); ++h) if (w.setup.homes[h].name == through.substr(5)) probe.home = int(h);
        if (probe.home < 0) return false;
        P = w.path_to_bay(probe, b0);
    }
    else {
        int li = -1;
        for (size_t l = 0; l < w.lanes.size(); ++l) if (w.lanes[l].name == through) li = int(l);
        if (li < 0) return false;
        const Lane& L = w.lanes[size_t(li)];
        if (L.start_parent < 0 || L.end_target < 0) return false;
        float ua = 0.0f, ub = 0.0f;
        for (const Link& k : w.links) { if (k.lb == li && k.ub < 0.5f) ua = k.ua; if (k.la == li && k.ua > L.len - 0.5f) ub = k.ub; }
        const Lane& A = w.lanes[size_t(L.start_parent)]; const Lane& B = w.lanes[size_t(L.end_target)];
        const float a0 = A.ring ? lwrap(A, ua - 300.0f) : std::max(0.0f, ua - 300.0f);
        const float b1 = B.ring ? lwrap(B, ub + 300.0f) : std::min(B.len, ub + 300.0f);
        std::vector<Seg> s1, s2;
        if (!w.plan(L.start_parent, a0, li, 0.0f, s1) || !w.plan(li, L.len, L.end_target, b1, s2)) return false;
        std::vector<Seg> all = s1; all.push_back({ li, 0.0f, L.len }); all.insert(all.end(), s2.begin(), s2.end());
        P = w.make_path(all, {}, 1.0f);
    }
    if (!P) return false;
    for (const PathPt& q : P->pts) pts.push_back(glm::vec4(q.p, q.v));
    return true;
}

}  // namespace vibe::npc
