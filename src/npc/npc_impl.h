// npc_impl.h - the NPC engine's private half: the types of an agent and World::Impl, the struct behind npc.h's World.
// Only the npc*.cpp files of src/npc include it. The struct's functions are written in (cut out of npc.cpp, 2026-12-04):
//   npc.cpp          World's public functions; the site's file, its places, the vehicle space
//   npc_people.cpp   people: plans, the added sites, walking, the bus riders, the hikers
//   npc_traffic.cpp  cars on the road: the traffic's rules, passing, turning round, the police, routes, parking
//   npc_step.cpp     the brain's levels, a car's step, the commuters' step, what is shown, step()
//   npc_crowd.cpp    the crowd: fear, running, hiding, gathering round a body
// A function of one line stays here; a new long one: declare it here, write it in the file of its subject.
#pragma once
#include "npc/npc.h"
#include "npc/beach_cars.h"
#include "npc/beach_day.h"
#include "npc/brain.h"
#include "npc/car_kinds.h"
#include "npc/car_slide.h"
#include "npc/commute.h"
#include "npc/crossing.h"
#include "npc/cost.h"
#include "npc/vehicle_space.h"
#include "npc/hazard.h"
#include "npc/nav_query.h"
#include "npc/manoeuvre.h"
#include "npc/road_graph.h"
#include "npc/turn_round.h"
#include "npc/walk_ahead.h"
#include "npc/walk_path.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <queue>
#include <sstream>

namespace vibe::npc {
inline namespace world_impl {      // (was the unnamed namespace of npc.cpp: one set of types for every file that includes this)

constexpr float kPi = 3.14159265f;
constexpr float kWalk = 1.35f;              // m/s
constexpr float kTurnWalk = 2.0f, kTurnRun = 3.0f;      // rad/s: the most a walker's / a runner's heading turns (walk_toward, walkpath::steer_yaw)
constexpr float kLane = 1.9f;               // a lane's middle, from the centre line
constexpr float kIslandPush = 0.3f;        // (2026-12-10) ... 0.3 m further out beside an island in the middle (World::set_islands): a bus 2.5 m wide in a lane 1.9 m out passed a 1.2 m refuge with 5 cm to spare
constexpr float kIslandEase = 30.0f;       // m before (and after) the island over which the lanes move out
constexpr float kCruise = 21.0f;            // m/s on the open road
constexpr float kSiteSpeed = 4.2f;          // m/s on the site's ways
constexpr float kBeachSeen = 45.0f;        // THE BEACH: nobody on foot appears or goes with a player this near (npc_people.cpp, npc_beach.cpp)
constexpr float kBayRunUp = 8.8f;           // a bay can be turned into from the aisle when it lies this far along it (bay_curve)
constexpr float kDecide = 90.0f;            // a car makes up its mind this far before the way in

struct Rng {
    uint32_t s = 1;
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float uni() { return float(next() >> 8) * (1.0f / 16777216.0f); }
    float range(float a, float b) { return a + (b - a) * uni(); }
    int   pick(int n) { return n <= 0 ? 0 : int(next() % uint32_t(n)); }
    bool  chance(float p) { return uni() < p; }
};

inline float wrap_pi(float a) { while (a > kPi) a -= 2.0f * kPi; while (a < -kPi) a += 2.0f * kPi; return a; }
// The game's yaw of a direction (x, z): 0 looks toward -z, + turns toward +x.
inline float yaw_of(glm::vec2 d) { return std::atan2(d.x, -d.y); }

struct Node { std::string name; glm::vec3 p; std::vector<int> adj; uint8_t zone = 0; };
// A seat, a spot, a bay or a stop. `aim`: what the hands or the eyes go to there (a desk's
// keyboard, the screen pointed at, the rocket) - for the renderer (View::aim). `zone`: which
// site it belongs to (0 the first one loaded, 1.. those added with add_site).
struct Place { std::string kind; glm::vec3 p; float yaw = 0.0f; int user = -1; int node = -1; glm::vec3 aim{0.0f}; bool has_aim = false; uint8_t zone = 0; };

enum Role : uint8_t { Cashier, Cook, Server, Local, Traveller, Runner,
                      // the people of an added site (THE ADDED SITES, below)
                      Desk, Floater, Visitor, Crew,
                      // the airfield's (THE ADDED SITES): at the gate, in the briefing room
                      Guard, Pilot,
                      // soldiers at physical training on a site's "drill" spots (2026-11-29)
                      Drill, Hiker, Commuter,
                      // a police car's officer (THE POLICE ON A CALL): in the car, out of sight, until it stands at a scene
                      Officer,
                      // Shoreside's beach (npc/beach_day.h, THE BEACH): its guests, the bartender, the lifeguard
                      Bather,
                      // the spotters' viewpoint (2026-12-07): at the fence with binoculars or a camera, the caravan's vendor
                      Spotter, Vendor,
                      // the shopping centre (2026-12-10, agent mall2; its nav: "clerk" spots, "shoppers <n>"): staff at the tills, shoppers
                      Clerk, Shopper };
// What a person of a role wears (npc.h Dress, in bits 4..6 of `look`; the rest of `look` as drawn).
inline uint8_t dressed(uint8_t look, Role role) {
    const uint32_t h = (uint32_t(look) * 2654435761u) >> 24;          // (0 .. 255, of the person's own byte)
    Dress d = Dress::Civilian;
    switch (role) {
    case Runner: d = Dress::Soldier; break;
    case Crew: d = h < 190 ? Dress::Technician : Dress::Garrison; break;
    case Desk: case Floater: d = h < 150 ? Dress::Office : Dress::Garrison; break;
    case Guard: d = Dress::Soldier; break;
    case Pilot: d = Dress::Garrison; break;
    case Drill: d = Dress::Garrison; break;
    case Bather: d = Dress::Beach; break;
    case Clerk: d = Dress::Office; break;          // (the shops' staff: Dress::Office with both staff bits - npc.h is_shop_staff, below)
    // (2026-12-08: the service station's guests are mostly the garrison off duty - four locals in five, a traveller in three;
    //  one in five of both before. Drawn as the soldiers' own faces out of uniform when those are there: people_look.)
    case Local: d = h < 205 ? Dress::Garrison : Dress::Civilian; break;
    case Traveller: d = h < 90 ? Dress::Garrison : Dress::Civilian; break;
    default: d = Dress::Civilian; break;
    }
    uint8_t out = uint8_t((look & 0x8F) | (uint8_t(d) << 4));
    // (bits 7 and 3 of a garrison look: both the police - npc.h is_police, only the police cars' officers have them; bit 7
    //  alone a pilot - is_pilot, 2026-12-10; nobody else of the garrison keeps bit 7)
    if (d == Dress::Garrison) out = role == Pilot ? uint8_t((out | kLookPilot) & ~0x08u) : uint8_t(out & ~kLookPilot);
    // (the shops' staff: a clerk has both bits, no other office person - npc.h is_shop_staff)
    if (role == Clerk) out = uint8_t(out | kLookPolice);
    else if (d == Dress::Office && (out & kLookPolice) == kLookPolice) out = uint8_t(out & ~0x08u);
    return out;
}
enum TaskType : uint8_t { GoNode, GoPoint, Sit, Stand, EnterCar, DoAct };
struct Task { TaskType type; int a = -1; glm::vec3 p{0.0f}; float yaw = 0.0f; float time = 0.0f; Pose pose = Pose::Stand; uint8_t style = 0; glm::vec3 aim{0.0f}; bool has_aim = false; uint8_t step = 0; };

enum CarState : uint8_t { Cruise, Approach, OnPath, Waiting, Parked,
                          OnRoute };      // (a police car off the course, on the road graph: THE POLICE OFF THE COURSE)
enum Cls : uint8_t { Slow, Normal, Fast, Speeder, Police };      // the kinds of driver (make_driver)

struct Agent {
    Kind kind = Kind::Person; Pose pose = Pose::Stand; uint8_t look = 0; bool hidden = false;
    glm::vec3 pos{0.0f}; float yaw = 0.0f; float speed = 0.0f;
    uint8_t style = 0;                   // View::style
    uint8_t item = 0, placed = 0;        // what it carries, and what it has set down where it is (npc.h Item, WHAT PEOPLE CARRY)
    float gone = 0.0f;                   // > 0: out of the world (shot, or a car taken) for so many seconds more
    float run_s = 0.0f; int run_dir = 1; float run_side = 0.0f, run_lat = 0.0f;      // a runner: metres along the run, which way, and how far beside its line
    // ---- a person
    Role role = Local;
    std::vector<Task> tasks;             // the next is at the back
    std::vector<int> route;              // nodes still to pass, the next at the back
    int at_node = -1;
    int seat = -1, spot = -1;            // what it holds
    int home_seat = -1;
    int home_spot = -1;                  // somebody of an added site: the spot it begins on (or home_seat)
    uint8_t zone = 0;                    // ... and which site that is (0: the first site, the road)
    bool asleep = false;                 // ... nobody is near that site: it is not there
    int car = -1;                        // a traveller's car (agent index)
    int car_seat = 0;                    // which seat of it: 0 the driver's, 1 beside, 2 behind
    float timer = 0.0f;
    float walk_v = 0.0f;                 // how fast it walks now
    glm::vec2 hk_goal{0.0f};             // a hiker: where it is walking to (x, z)
    float hk_wait = 0.0f;                // ... standing still for this long (a rest, a look round)
    bool  hk_on = false;                 // ... it is somewhere in the land (not waiting to be put there)
    // a commuter (THE BUS): 0 waits at its stop, 1 walks to the bus's door, 2 rides, 3 walks to its
    // work, 4 is at work, 5 walks back to the stop
    int cm_from = -1; uint8_t cm_state = 0; int cm_stop = 0, cm_place = 0, cm_to = 0, cm_bus = -1, cm_seat = -1, cm_leg = 0; float cm_t = 0.0f; glm::vec3 cm_spot{0.0f}, cm_work{0.0f};
    // the bus itself (a car): the stop it drives to, the one it stands at (-1), how long yet, who sits where
    bool bus = false; int bus_next = 0, bus_at = -1, bus_last = -1; float bus_wait = 0.0f, bus_dwell = 0.0f, bus_held = 0.0f, bus_push = 0.0f; uint32_t bus_seats = 0u;
    float stall_t = 0.0f, stall_d = 1e9f;        // how long it has not come nearer its target, and the nearest it was
    float aside = 0.0f; glm::vec2 aside_dir{0.0f}; float aside_go = 0.0f;   // STEPPING ASIDE for a car that waits for him (step_aside): seconds yet, which way, metres still to go
    bool talk_hold = false; glm::vec3 talk_to{0.0f};   // TALKING to a player (World::hold, 2026-12-07): stands, turned to talk_to; its day waits
    // IN A FIGHT (World::fight, 2026-12-10): goes to fight_to at fight_v, crouched or not, facing fight_face; let go he walks back
    // to fight_home (fight_back) and his day goes on
    bool fight = false, fight_back = false, fight_crouch = false, fight_homed = false; glm::vec3 fight_to{0.0f}, fight_face{0.0f}, fight_home{0.0f}; float fight_v = 0.0f, fight_home_yaw = 0.0f; uint8_t fight_home_style = 0;
    uint8_t act = 0; float act_t = 0.0f; glm::vec3 aim{0.0f};      // an Act in progress (npc.h)
    glm::vec3 from{0.0f}; float settle = 1.0f;   // sitting down: where it stood, and how far down it is (0..1)
    uint8_t b_who = 0; uint16_t b_num = 0; bool b_away = false, b_leave = false;      // THE BEACH: who he is there (beachday::Who) and his number; at home; on his way home
    int b_ride = -1, b_bay = -1; bool b_car = false; uint8_t b_st = 0; float b_f0 = 0.0f, b_f1 = 0.0f;      // ... the car he comes in (an agent; -1 on foot). A CAR of the beach's guests (npc_beach.cpp): its state (BeachCarSt), the stretch of its path it may drive at road speed
    int left_seat = -1; float left_at = -1e9f;   // the seat it last got up from, and when (World clock): not sat on again for kResitGap - ONE COMMITTED STAY
    // ---- a car
    CarState cs = Cruise;
    float s = 0.0f; int dir = 1; float v_want = kCruise;
    glm::vec3 rear{0.0f}; float steer = 0.0f;   // the middle of its rear axle; its front wheels' angle (+ = to the right)
    std::vector<glm::vec3> path; float along = 0.0f; float path_len = 0.0f; bool reverse = false;
    std::vector<std::vector<glm::vec3>> legs;   // what it still has to drive on the site, the next at the back
    std::vector<uint8_t> legs_rev;
    int bay = -1, stop = -1;
    int riders[3] = { -1, -1, -1 }; int out = 0;       // its people, and how many are out of it
    float wait = 0.0f; bool decided = false; bool leaving = false; float stuck = 0.0f; float visit = 0.0f;
    bool driverless = false; float abandoned = 0.0f;   // its driver was shot: it rolls to a stop, and how long it has stood since
    // ---- a car in the traffic (THE TRAFFIC, below)
    uint8_t cls = 1;                                   // what kind of driver: Cls
    float accel = 1.8f, side = 2.6f;                   // how hard he accelerates (m/s2), and how much sideways pull he takes through a bend
    float gap_t = 1.3f, patience = 3.0f;               // the time he keeps behind the car in front (s), and how long he is held up before he looks to pass
    float lat = 1.9f, lat_cmd = 1.9f;                  // metres right of the centre line, the way it drives: where it is, and where it is steering to
    uint8_t ov = 0;                                    // 0 in its lane, 1 out and passing, 2 pulling back in
    bool ov_hole = false;                              // ... it is going round a hole, off the asphalt (npc/hazard.h)
    int ov_key = -1; float ov_lat = -1.9f;             // ... whom it has to get past (a Thing's key), and where it drives meanwhile
    float held = 0.0f, ov_cool = 0.0f, ov_t = 0.0f;
    bool siren = false; float siren_t = 0.0f;          // a police car: its siren, and the seconds until it is switched
    float yield = 0.0f;                                // it keeps to the side for a siren this long yet
    float jam = 0.0f; bool turning = false;            // seconds it has stood behind something that does not move (a jam), and turning round in the road (GIVING UP ON A JAM)
    // THE POLICE ON A CALL (police_on_call): 0 none, 1 on its way with the siren, 2 at the scene with its lights, 3 the officer
    // gets back in. Where along the road it stops, how long it holds the scene, the officer's number, and whether he is out.
    uint8_t call = 0; float call_s = 0.0f, call_t = 0.0f, call_hold = 0.0f; glm::vec3 call_pos{0.0f}; float call_rad = 0.0f; int officer = -1; bool call_out = false, lights = false;
    bool chase = false; float chase_near = 7.0f;      // (THE HUNT: World::police_chase - its officer after a player, to this far of him)                                // THE HUNT (World::police_chase): call_pos is a player it hunts - its officer runs after him
    // TURNING ROUND IN THE ROAD (npc/turn_round.h): the turn in three moves it is making; whether the guard refused its
    // last move and how far it got; the strip it turns in when that is not the course's (a point on the road's centre
    // line, the line's direction, the asphalt's half width).
    TurnRound turn; bool turn_blocked = false; float turn_adv = 0.0f; glm::vec2 turn_p{0.0f}, turn_d{0.0f, -1.0f}; float turn_half = 5.3f;
    // THE TURN AS A PLAN (turn_planned; npc/manoeuvre.h): 0 none yet, 1 asked, 2 driving it, 3 no plan here - the drill;
    // the lane it ends in (metres right of the road's middle, the way it will drive)
    float ppl_held = 0.0f;
    float ppl_look = 0.0f, ppl_cap = 1e9f;             // (PEOPLE FIRST while it only drives: npc/manoeuvre.h people_cap, five times a second)
    float turn_held = 0.0f;                            // (seconds its planned turn has stood at something that stands on it)
    int round_key = -1; float round_at_s = 0.0f;       // (what it plans its way round, and where along the road that is)
    bool round_on = false; uint8_t round_st = 0; int round_fail = 0; float round_t = 0.0f, round_cool = 0.0f, round_s = 0.0f;      // (THE WAY ROUND WHAT STANDS FOR GOOD, AS A PLAN: round_planned)
    bool park_on = false; uint8_t park_fail = 0; float park_cool = 0.0f; glm::vec3 still_p{0.0f}; float still_t = 0.0f;      // (still_*: where it last made two metres, how long ago)
       // (THE JAM LADDER's last rung, npc/jam_ladder.h: the way it plans goes off the lane, to park - then it is left there)
    ManFollow man; int man_ticket = 0; uint8_t man_st = 0; float man_look = 0.0f, man_wait = 0.0f; int man_fail = 0; bool man_blocked = false; float turn_lane = 1.9f;
    // THE POLICE OFF THE COURSE: a call to a place on another road. call_route: 0 no, 1 on the course yet, looking for
    // where its way leaves it, 2 on its way (cs OnRoute), 3 standing at its end, 4 driving back to the course, 5 turning
    // round before that, 6 backing up a road too narrow to turn in. Where it goes (a road point), how far short of the
    // way's end it stops, where it left the course, and where its officer walks to from the car (call_walks).
    uint8_t call_route = 0; int call_node = -1, route_home = -1; float call_off = 30.0f, route_look = 0.0f, route_held = 0.0f; bool call_slow = false, call_walks = false; glm::vec3 call_walk{0.0f};
    // (its way back - 2026-12-08: where its turn round could not be planned (route_back then drives on, or backs, instead
    //  of asking again for ever), the rounds of asking there, and how long it has not made 2 m on its way back: step_route)
    glm::vec2 turn_fail_p{1e9f}; uint8_t turn_tries = 0; glm::vec3 back_still_p{0.0f}; float back_still_t = 0.0f;
    // (off the course, PAST A QUEUE - step_route: metres right of its lane it drives, where it steers to, when it looks next)
    float route_lat = 0.0f, route_lat_to = 0.0f, route_pass_t = 0.0f, route_back_m = 0.0f;
    int lead_key = -1; float lead_gap = 0.0f;           // what it keeps behind in its lane and how far (logs: describe_road)
    bool hard = false;                                 // it brakes as hard as it can
    glm::vec2 knock{0.0f}; float knock_w = 0.0f;       // struck (push_car): it slides (m/s, world) and turns (rad/s); both die away
    float knock_loose = 0.0f;                          // ... its brakes let go this long yet: it rolls along its axis (npc/car_slide.h)
    float shaken = 0.0f;                               // ... and its driver stands this long yet
    // ---- a person put out of a car out on the road: stands there so many seconds more, then is gone
    float leave = 0.0f;
    bool ped = false; glm::vec3 ped_at{0.0f};      // ... somebody on foot near the road at his last step, and where he was then: the traffic brakes for him (step: `peds`)
    float far_hold = 0.0f;               // a car: seconds it is not carried along FAR (something was on its way - THE BRAIN, cruise_far)
    // ---- THE CROWD (npc/crowd.h): what it is afraid of and how it shows it
    Mood mood = Mood::Calm; uint8_t manner = 0;
    float fear = 0.0f, since = 1e9f, mood_t = 0.0f;    // fear 0..1, seconds since the last threat that held it up, seconds in this mood
    float afraid_t = 0.0f, close_t = 1e9f, stuck_t = 0.0f, numb = 0.0f;      // seconds not calm, since a close threat (crowd::worn_out), running without getting anywhere, used to it (only a close threat counts)
    // A WALK BY THE NAVMESH (World::set_nav; npc_people.cpp nav_walk): the request, the path's corners, the next one, how long
    // it has waited for the answer, and how long it has not come nearer to that corner.
    uint32_t nav_req = 0; std::vector<glm::vec3> nav_pts; uint16_t nav_i = 0; float nav_wait = 0.0f, nav_stuck = 0.0f, nav_best = 1e9f;
    bool nav_tail = false;               // ... and its last corner is the place itself, off the mesh (a seat in a booth, the sea): the site's height there
    // HIS WAY AS A CURVE (npc/walk_path.h; npc_people.cpp follow_plan, 2026-12-11): the corners of the Go* tasks at the back of his
    // list, planned into arcs with a speed along them; where along it he is; which of its marks (corners, task ends) he has
    // passed; the heading's rate of turn (bounded: walkpath::steer_yaw); whether a plan was followed in this step (not: it is
    // dropped); how long he has not got on along it. The marks: kind 0 a graph node (a.route), 1 a navmesh corner (nav_i),
    // 2 the end of a task (popped).
    walkpath::Plan wp; float wp_s = 0.0f, yaw_rate = 0.0f, wp_still = 0.0f, wp_best = 0.0f; bool wp_used = false, wp_on = false;
    struct WpMark { float s; uint8_t kind; };
    std::vector<WpMark> wp_marks; size_t wp_mi = 0; float wp_near = 0.3f; glm::vec2 wp_face{0.0f};
    // CROWD AVOIDANCE (World::Impl::crowd_pick; npc/avoid.h): one of the nearest kCrowdAgents walkers to a player - he picks
    // his velocity among the people round him (sampled velocities) instead of only being pushed off them.
    bool crowd = false;
    glm::vec3 threat{0.0f};                            // where that was
    glm::vec3 safe{0.0f}; bool free_run = false;       // fleeing: where to (along `route` first, or straight over the land)
    uint32_t body = 0; int ring = -1; float stay = 0.0f;      // gathering: round which body, at which place of its ring, how long yet
    uint32_t looked = 0;                               // the body it last stood round (it does not come back to it)
    bool taken = false;                                // the crowd's rules move it now (its tasks were dropped; it takes them up again when calm)
    bool rising = false;                               // ... and first it gets up from its seat in a hurry (the StandUp act at twice its pace)
    // ---- a car: frightened (a shot near) - its driver puts his foot down on the road, stops on the site
    float spook = 0.0f, v_base = 0.0f;
};

inline float poly_len(const std::vector<glm::vec3>& p) {
    float L = 0.0f;
    for (size_t i = 1; i < p.size(); ++i) L += glm::distance(p[i - 1], p[i]);
    return L;
}
// The point `d` metres along a polyline and the direction there.
inline glm::vec3 poly_at(const std::vector<glm::vec3>& p, float d, glm::vec3& dir) {
    for (size_t i = 1; i < p.size(); ++i) {
        const float l = glm::distance(p[i - 1], p[i]);
        if (d <= l || i + 1 == p.size()) {
            dir = l > 1e-4f ? (p[i] - p[i - 1]) / l : glm::vec3(0.0f, 0.0f, 1.0f);
            return p[i - 1] + dir * std::clamp(d, 0.0f, l);
        }
        d -= l;
    }
    dir = glm::vec3(0.0f, 0.0f, 1.0f);
    return p.empty() ? glm::vec3(0.0f) : p.back();
}
// Rounds a polyline's corners (Chaikin, twice): a car does not turn on the spot.
inline std::vector<glm::vec3> smooth(std::vector<glm::vec3> p) {
    for (int pass = 0; pass < 2 && p.size() > 2; ++pass) {
        std::vector<glm::vec3> q; q.push_back(p.front());
        for (size_t i = 0; i + 1 < p.size(); ++i) {
            q.push_back(glm::mix(p[i], p[i + 1], 0.25f)); q.push_back(glm::mix(p[i], p[i + 1], 0.75f));
        }
        q.push_back(p.back());
        p.swap(q);
    }
    return p;
}

#pragma pack(push, 1)
struct Wire { uint16_t id; uint8_t bits; uint8_t look; uint16_t car; float x, y, z; int16_t yaw; int8_t speed; uint8_t act; uint8_t act_t; int16_t aim[3]; uint8_t item; uint8_t mood; };
#pragma pack(pop)
static_assert(sizeof(Wire) == 31, "an agent on the wire is 31 bytes (two-byte numbers since the commuters, wire format 7; its mood since the crowd, 8)");
static_assert(kMaxViews < 0xFFFF, "a view's id and car are two bytes on the wire, kNoCar = none");

}  // namespace world_impl

struct World::Impl {
    // NAVMESH PATHS (World::set_nav): who asks, for the people of which sites (bit = zone), and what came of it.
    class NavQuery* nav = nullptr; uint64_t nav_zones = 0;
    World::NavCount nav_n;
    bool nav_walk(Agent& a, Task& t, float dt);           // (npc_people.cpp: false - the graph's way instead)
    glm::vec3 origin{0.0f};
    std::vector<Node> nodes;
    std::map<std::string, int> node_of;
    std::vector<Place> seats, spots, bays, stops;
    std::map<std::string, std::vector<glm::vec3>> paths;
    Road road;
    float s_in = 0.0f, s_out = 0.0f;         // where the site's way in leaves the road, and where its way out joins it
    bool site = false;
    int home_nodes = 0;                      // how many of `nodes` are the first site's (the rest: added sites')
    // THE ADDED SITES (add_site): the pavilion by the launch pad, the pad itself. Their people
    // are only there while a player is near (set_eyes): see wake_zones.
    struct Zone { glm::vec3 centre{0.0f}; float radius = 0.0f; bool awake = false; };
    std::vector<Zone> zones;
    std::vector<uint8_t> worker_zones;       // (added sites whose people all wear Dress::Worker: "dress worker")
    std::vector<uint8_t> medic_zones;        // (added sites whose people all wear Dress::Medic: "dress medic" - the hospital's staff, 2026-12-10)
    std::map<uint8_t, int> zone_shoppers;    // (added sites with shoppers: "shoppers <n>" - the shopping centre)
    std::vector<glm::vec3> eyes;             // where the players are (set_eyes)
    std::vector<glm::vec2> eye_dirs;         // where they look (set_eye_dirs)
    // THE BRAIN (npc/brain.h): every agent's level of simulation - when it is stepped and with how much time. Each
    // agent has a slot (aslot: by the agent's number), each added site one (zone_slot); the commuters have theirs
    // (npc/commute.cpp brain_place).
    Brain brain;
    std::vector<int> aslot, zone_slot;
    std::vector<const VBox*> far_nb;          // (cruise_far's look round: kept between steps - nothing is allocated)
    // SHOWN OVER ITS OWN INTERVAL (snapshot): what is shown of a view - where it was shown when it was last stepped,
    // where it is, over how many steps of the world it is shown going from one to the other and how many have passed.
    struct Shown { glm::vec3 from{0.0f}, to{0.0f}; float yaw_from = 0.0f, yaw_to = 0.0f; int16_t n = 1, k = 1, since = 0; bool have = false, hidden = false, sit = false; uint8_t act = 0; Kind kind = Kind::Person; };
    std::vector<Shown> shown;
    Rng zrng;                                // the added sites' own chances (the first site's life does not change with them)
    Rng hrng;                                // the hikers' own (likewise)
    std::function<float(float, float)> ground_h;     // the open land (set_ground)
    std::function<float(glm::vec3)> floor_top;       // the top of a solid thing under somebody's feet (set_floor)
    std::function<bool(glm::vec3, float)> solid;     // what stands off the road (set_solid): going round a hole over the verge
    RoadGraph graph; int graph_course = -1;          // every road as one network (set_road_lines; THE POLICE OFF THE COURSE), and which of its lines is the course
    std::function<bool(float, float)>  ground_ok;
    struct BusStop { float s = 0.0f; glm::vec3 kerb{0.0f}, dest{0.0f}; glm::vec2 fwd{0.0f, -1.0f}; int dir = 1, place = 0; float bay = 0.0f; };      // bay: its kerb this much further from the lane (a bus bay)
    std::vector<glm::vec3> peds, all_w;      // the commuters on foot near the road: the traffic brakes for them as for a player
    class Crossings* crossings = nullptr;              // (npc/crossing.h: asked before a step on to a zebra - cross_ok)
    bool cross_ok(const Agent& a, glm::vec3 to);
    std::vector<BusStop> bus_stops;
    std::vector<glm::vec3> bus_hint, bus_dest; int bus_n = 0;
    std::vector<std::vector<std::vector<glm::vec3>>> bus_routes;      // per place: the ways between its stops and where its riders go (World::set_bus_routes)
    std::vector<uint8_t> bus_inside;                                  // per place: at the way's end he is indoors
    const std::vector<glm::vec3>* bus_route(int place, int stop) const;      // the way of that place that begins nearest that stop, nullptr: none
    bool walk_route(Agent& a, const std::vector<glm::vec3>& R, bool forward, float dt);
    std::vector<float> bus_bay;                        // per place: the depth of its bus bay (0: the bus stops at the lane's edge)
    // ISLANDS IN THE ROAD'S MIDDLE (2026-12-10, World::set_islands: the shopping centre's refuge at its bus stop on the coast road):
    // where each lies along the road (s) and how far it reaches either way; island_push: how much further from the centre
    // line than kLane a lane runs there (kIslandPush over the island, eased in over kIslandEase before it).
    std::vector<glm::vec3> island_hint; std::vector<float> island_reach;
    std::vector<glm::vec2> islands;                    // (s, reach), laid out in populate
    float island_push(float s) const;

    std::vector<Agent> agents;
    Rng rng;
    std::vector<glm::vec3> run_path; float run_len = 0.0f;
    std::vector<glm::vec3> walkers;          // the players on foot (set_walkers): cars do not drive into them
    std::vector<Obstacle> obstacles;         // the players' cars (set_obstacles)
    // ONE SPACE FOR EVERY VEHICLE (npc/vehicle_space.h; set_space): this world's cars in it, the guard in drive()
    VehicleSpace* space = nullptr;
    std::vector<glm::vec3> vs_prev;          // (people's places before the step: keep_out_of_vehicles)
    uint32_t vs_key_of(const Agent& c) const { return vs_key(VSys::Traffic, uint32_t(&c - agents.data())); }
    VBox vs_box_of(const Agent& c) const;
    void vs_publish(const Agent& c);
    // This world's people on foot are in the space too (VSys::People: the vehicles' guard keeps out of them, and the
    // check counts a vehicle in one). Not: somebody hidden or away, getting into or out of his car (at its door), or
    // inside a bus (cm_state 6, 7: he is in its outline by right).
    void vs_publish_person(const Agent& a);
    // ... and out of every vehicle of the space that is not this world's own car (keep_apart does those): the commuters',
    // the ambulances, the lorries, the players' cars - put outside its outline (with a little room), whatever it did.
    void keep_out_of_vehicles(Agent& a);
    struct ObsAt { glm::vec3 pos{0.0f}; float s = 0.0f, goff = 0.0f; bool near_road = false; float dist = 0.0f; };      // (dist: metres from the road when it was found)
    std::map<uint32_t, ObsAt> obs_at;        // ... and where along the road each was found last
    // Everything on the road, as the traffic sees it (build_things, once a step): metres along
    // the road, metres right of the centre line and speed along it FOR INCREASING s, half its
    // length along the road and half its width across.
    struct Thing { float s, goff, v, hl, hw; int key; bool siren; bool hole = false; bool forgood = false; };      // (forgood: it will not move by itself - a hole, a body, a car whose driver is dead: A JAM)      // (hole: npc/hazard.h)
    std::vector<Thing> things;
    int n_overtakes = 0, n_given_up = 0;
    int steps = 0;
    float acc = 0.0f;
    std::vector<View> prev, cur;             // the last two states, for views()
    // THE COMMUTERS (npc/commute.h): their own simulation, stepped with this world's; their views after the agents'
    Manoeuvre planner; PlanLand land;                // THE MANOEUVRE PLANNER every vehicle system asks (npc/manoeuvre.h), and the land it plans on
    float fair = 1.0f;                       // THE BEACH: how fine the day is (set_fair_weather)
    BeachCarSetup bcars; std::vector<int> bcar_user;      // ... and the cars its guests come in (set_beach_cars; npc_beach.cpp), who stands in which of their bays
    std::unique_ptr<Commute> commute; int n_commuters = 0; float hours = 12.0f; uint32_t commute_seed = 1u;
    std::vector<Commute::Other> c_others;
    bool is_replica = false;
    float replica_gap = 0.25f;               // seconds between the last two states taken in
    // THE CROWD (npc/crowd.h, "THE CROWD" below)
    std::vector<Threat> threats_in;          // given since the last step (threat(), kill())
    std::function<float(glm::vec3, glm::vec3)> hearing;      // dB lost between a threat and an ear (set_hearing)
    struct BodyAt { uint32_t id = 0; glm::vec3 pos{0.0f}; float t0 = 0.0f, delay = 60.0f, last_shot = 0.0f, next = 0.0f; int slots = 0; bool seen = false; };
    std::vector<BodyAt> bodies;
    std::vector<glm::vec3> make_room;
    float clock = 0.0f;                      // seconds of steps
    struct Src { glm::vec3 p; float t0, full, last; };      // where threats came from lately (crowd_threats: a burst, a gun that goes on)
    std::vector<Src> srcs;
    int n_threats = 0, n_probes = 0;
    // (crowd_flee: what is between the threat and a hiding place, asked once a step per place - all who flee the same
    //  blast share it; it was asked again for each of them: 70 people at the station, 4 places each, a 25 - 33 ms frame)
    std::vector<float> flee_heard;
    glm::vec3 flee_heard_from{ 1.0e9f };
    int flee_heard_step = -1;
    // (what is between a threat and an ear: at most kProbesPerStep sound probes a step, threats and flight together -
    //  a probe is 0.07 - 0.13 ms, and a bombing wave's blasts in one step asked 48 each: 9 ms steps; 2026-12-05)
    static constexpr int kProbesPerStep = 48;
    static constexpr int kProbesForFlight = 16;   // (kept for those who flee: the threats of a step ask 32 at most)
    int probes_left = kProbesPerStep;
    std::vector<std::pair<glm::vec3, float>> falls;      // where kill() made a Fall lately, and when (a body found there then is not one more)
    Rng crng;                                // the crowd's own chances (a world nobody shoots in is step for step what it was)
    std::ostringstream clog;

    // ---------------------------------------------------------------- the site
    int nearest_node(glm::vec3 p, int zone = -1) const;
    // The nodes from `a` to `b`, `b` first (so that the next to walk to is at the back).
    std::vector<int> route(int a, int b) const;
    // `zone` 0: the site (everything there was is dropped). 1..: a site ADDED to it - its nodes,
    // seats and spots join the same lists (a link may name a node of a site read before it).
    bool parse(std::istream& in, uint8_t zone = 0);
    // Where along the road a point of the site lies nearest.
    float road_s_of(glm::vec3 p) const;
    void link_road();

    // ---------------------------------------------------------------- places
    int free_place(std::vector<Place>& v, const char* kind, bool random = true);
    void release(Agent& a);
    static constexpr int kSeatKept = 1 << 30;     // a Place::user that is nobody: the stool is kept free (World::keep_stools) - taken for every choice, nobody's own
    static constexpr int kSeatPlayer = kSeatKept + 1;      // ... a player sits on it or is on his way to it (World::set_player_seats)
    glm::vec3 keep_at{0.0f}; float keep_r = 0.0f;

    // ---------------------------------------------------------------- people
    // Queues (in the order done) a walk to a seat or a spot and the stay there.
    void plan_stay(Agent& a, std::vector<Task>& plan, bool is_seat, int idx, float time, Pose pose);
    // Where somebody stands to sit down on a seat, and gets up to: in front of it, toward the
    // way that leads there. A chair pushed in at a desk or a table has no room in front: beside
    // it, on the side the way comes from.
    glm::vec3 seat_stand_point(int idx) const;
    // ---------------------------------------------------------------- THE ADDED SITES
    // The pavilion by the launch pad and the pad itself (add_site: assets/office/office.nav from
    // tools/office/make_office.py, assets/rocket/site.nav). Who lives there:
    //   Desk     somebody with a desk of his own (seat kind "desk", or a chair at the meeting
    //            table): works there most of the time; now and then gets up - to a colleague's
    //            desk to point at the screen ("point": only beside somebody who sits), to the
    //            kitchen ("coffee"), to the glass to look at the pad ("window"), to the wall of
    //            screens ("wall"), to a sofa - and comes back.
    //   Floater  somebody who is on the way most of the time: from one of those places to
    //            another, up the stair to the rail of the mezzanine ("rail"), out on the terrace.
    //   Visitor  outside: in a small group that talks ("group"), looking up at the rocket
    //            ("watch"), at the apron's edge ("edge"); moves on after a minute or two.
    //   Crew     the technicians: from one thing to see to ("tech": a tank, the pump house,
    //            the tower's foot, the mount, the control house) to the next, busy there a while.
    // THEY ARE ONLY THERE WHILE A PLAYER IS NEAR (wake_zones): nobody near, they are hidden and
    // not stepped; when a player comes within reach they begin again at their places. Their
    // chances come from a generator of their own (zrng), so the first site's life - the service
    // station, the traffic - is step for step what it is without them.
    int free_in_zone(std::vector<Place>& v, const char* kind, uint8_t zone);
    // How somebody stands on a spot of that kind (View::style), and whether he is busy with his hands.
    static void spot_manner(const Place& pl, Task& st, Rng& r);
    bool zone_stand(Agent& a, std::vector<Task>& plan, const char* kind, float t0, float t1);
    bool zone_sit(Agent& a, std::vector<Task>& plan, int seat, float t0, float t1);
    void think_zone(Agent& a, std::vector<Task>& plan);
    // Somebody of an added site at the place it begins on (when its site wakes, and when
    // somebody new takes the place of one who was shot).
    void zone_start(Agent& a);
    // A site's people are there while a player is within reach of it (430 m from its edge; they
    // go when the last player is 560 m away - bodies are drawn to 150 m, so nobody sees either).
    // (2026-12-04: the brain's rule - npc/brain.h Kind::Site; the site has a slot there.)
    void wake_zones();
    // THE BEACH (npc/beach_day.h; a site with "sunbed" seats): its people keep hours. Who is not there is at
    // home - hidden, at the site's `bch_town` node, where he comes from when his hour comes and where he
    // walks to when it is over (first ending what he does: a sitter gets up, nobody vanishes on the sand).
    bool beach_here(const Agent& a) const;
    int beach_town(uint8_t zone) const;
    void beach_away(Agent& a);
    bool beach_step(Agent& a);               // (step_person: true = he is at home, nothing more to do)
    void think_beach(Agent& a, std::vector<Task>& plan);
    bool beach_bar_stand(Agent& a, std::vector<Task>& plan, const char* kind, float t0, float t1);      // (THE EVENING: a spot at the bar, not on the pier or the wet sand)
    // THE BEACH GUESTS' CARS (npc_beach.cpp; npc/beach_cars.h): a guest with a car (Agent::b_ride) is brought by it and
    // leaves in it; the others walk in from the quarter's street and out again (beach_gate: where nobody sees them
    // appear or go - never at the car park).
    int beach_gate(uint8_t zone) const;
    bool beach_car_ok(const Agent& c) const;                 // (the car is there to be used: not taken, not wrecked)
    bool beach_car_brings(const Agent& a) const;             // (he is at home and his car will bring him)
    bool beach_car_takes(Agent& a, std::vector<Task>& plan); // (his hours are over: the way to his car's door and in)
    bool beach_car_step(Agent& c, float dt);                 // (step_car: true = nothing more to do this step)
    void beach_car_end(Agent& c);                            // (at the end of its path: in its bay, or up at the highway)
    void beach_car_home(Agent& c);                           // (out of the world, its people at home)
    void beach_car_stand(Agent& c, int bay);                 // (in its bay, its people on the beach - the site woke)
    void beach_cars_wake(uint8_t zone, bool awake);
    float beach_car_speed(const Agent& c) const;
    void set_plan(Agent& a, std::vector<Task>& plan);
    bool hold_seat(Agent& a, const char* kind);
    bool hold_spot(Agent& a, const char* kind);
    // WHAT PEOPLE CARRY. Where a seat's sitter sets a thing down (npc.h item_place: the same rule the
    // renderer draws it by), and what somebody takes along from a place it stood at: a coffee from
    // the pavilion's kitchen, a bag or a coffee from the shop's till or shelves.
    glm::vec3 seat_place(int idx, glm::vec3 p, float yaw) const;
    void fetched(Agent& a, const Task& t);
    // ONE COMMITTED STAY (step_person, Sit): at the end of a stay on `seat`, would this person's next
    // plan be to sit on it again? Then it stays (`more`: for how much longer) instead of getting up and
    // sitting straight down. The same chances think() / think_zone() give that choice - drawn from a hash of the
    // person and the step, not the world's generators, so the rest of the world's chances stay as they were.
    static constexpr float kResitGap = 30.0f;      // seconds: a seat got up from is not sat on again before
    bool stays_on(Agent& a, int seat, float& more);
    // What a person does next, once it has nothing to do.
    void think(Agent& a);
    void think_plan(Agent& a);
    // A traveller gets out: what it came for.
    void errand(Agent& a, bool at_pump, bool driver, int group_seat_kind);
    // HOW A PERSON WALKS. It goes the way it faces: it turns toward where it is going no faster
    // than a person turns (and gently into the last of the turn), walks slower through a turn
    // and all but stands to turn right round, picks its speed up and lets it go over half a
    // second, and cuts a corner of its way instead of touching it. Until 2026-11-25 it moved
    // straight at its target at full speed from the first step while its body swung round
    // behind (it slid sideways), stopped dead, and turned its corners on a point.
    //   near: how near counts as there - a corner on the way (0.4 m) or a place to stand (0.1 m).
    // NOBODY WALKS THROUGH ANYTHING. Two things keep a walker out of a car and out of another
    // person. It steers: whoever or whatever is close and in the way pushes its heading away
    // and round (people pass each other on the right; a car is gone round by the side nearer
    // where the walker is going). And it cannot: after every step it is put outside every car's
    // outline and half a metre from everybody else - whatever the steering did. Its own car is
    // not in its way (it has to reach the door). (Until 2026-11-26 neither existed: a walker
    // went straight along the site's graph, through a car parked across it.)
    static constexpr float kCarHalfW = 1.02f, kCarHalfL = 2.35f, kBody = 0.34f;
    // From a car's outline to a point: the way out (unit, world) and how far outside it is
    // (negative: inside by so much).
    float car_gap(const Agent& car, glm::vec2 p, glm::vec2& out) const;
    glm::vec2 steer_clear(const Agent& a, glm::vec2 want, bool people = true) const;
    // CROWD AVOIDANCE (npc_people.cpp; npc/avoid.h): who are the nearest kCrowdAgents people to a player (every few steps),
    // and the velocity one of them walks at among the people round him. What it costs: crowd_ns over crowd_steps.
    void crowd_pick();
    glm::vec2 crowd_avoid(const Agent& a, glm::vec2 v_des, float v_max);
    int crowd_n = 0; double crowd_ns = 0.0; int crowd_steps = 0, crowd_calls = 0;
    // After a step: outside every car, clear of everybody.
    void keep_apart(Agent& a);
    // (run > 0: it runs, at that many m/s - THE CROWD's flight)
    // near_ < 0: following a plan (follow_plan) - the target is a point ahead on it, never "arrived"; v_plan: the plan's speed here.
    void walk_toward(Agent& a, glm::vec3 target, float dt, bool& arrived, float near_, float run = 0.0f, float v_plan = 1e9f);
    // HIS WAY AS A CURVE (npc/walk_path.h, 2026-12-11; npc_people.cpp): plan the Go* tasks at the back of his list from where he
    // is (`first`: the current GoNode's corners after his place - graph nodes, mark kind 0, or navmesh corners, kind 1; none for
    // a GoPoint), follow it, pass its marks, drop it; publish what lies ahead (WalkAhead, npc/walk_ahead.h).
    void plan_walk(Agent& a, const std::vector<glm::vec3>& first, uint8_t first_kind);
    bool follow_plan(Agent& a, float dt);                 // (false: no plan - the caller walks as before)
    bool pass_mark(Agent& a, uint8_t kind);
    bool car_on(const Agent& a, glm::vec2 p) const;      // (a car - not his own - is within 2.5 m of that point)
    std::vector<uint32_t> cars_now;                       // (the cars in the world at this step: car_on looks only at them)
    static void drop_plan(Agent& a);
    void publish_ahead(size_t i);
    std::unique_ptr<WalkAheadSlot[]> ahead_slots{ new WalkAheadSlot[kMaxAgents] };
    std::vector<uint8_t> ahead_set;                        // (a slot holds a plan now: cleared once when he has none)
    double walk_ns = 0.0; int walk_plans = 0, walk_calls = 0;      // (what planning and following cost: World::nav_count)

    // Standing: round to `yaw`, eased. True once it faces that way.
    bool turn_to(Agent& a, float yaw, float dt);
    // A soldier on the run: along the path at a steady pace, in two files, there and back.
    void step_runner(Agent& a, float dt);
    void respawn(Agent& a);
    // HIKERS (2026-11-29, the owner: "add random hikers in the environment"). People who walk the
    // open land, not a site: no nav graph, no seats, no tasks. One is put on walkable ground 140
    // to 320 m from a player, out of sight more often than not, with somewhere to walk to a few
    // hundred metres on; it walks there over the ground as it lies (its height from set_ground),
    // turning aside from water, cliffs, roads and roofs, stops now and then to rest and look
    // round, and takes a new way when it arrives. Left 460 m behind by every player it is taken
    // away and put down again near one. Shot, another comes after a while. They are made last and
    // have their own chances (hrng): the sites' life is what it was.
    // THE BUS (2026-11-29, the owner: "add bus where +20 people can go inside ... make the bus go
    // from airfield to launchpad ... people must really have a goal ... bus stop with people
    // waiting"). A bus is a car of the traffic (the rules of the road are its own: it follows,
    // is passed) that halts at every stop on its side of the road - doors open - for twenty
    // seconds and as long as somebody is still getting in or out. Buses run BOTH ways round
    // the course, so each place has a stop on either side of the road. A COMMUTER has two
    // places of work, one by each place: he waits at the stop on the side whose bus has the
    // short way to the other place, walks to the door when the bus stands, climbs in, sits
    // down (he is seen through the glass), rides, stands up at the other place, climbs out,
    // walks to his work there (the traffic brakes for him if he must cross), stays a minute or
    // two, and walks to the stop for the way back.
    static constexpr int kBusSeats = 24;
    glm::vec3 bus_point(const Agent& b, float right, float fwd, float up) const;
    glm::vec3 bus_seat(const Agent& b, int k) const;      // (tools/bus/make_bus.py: six rows of 2 + 2)
    // where a rider stands in the aisle to sit down on seat k and gets up to: beside its row, on its side
    glm::vec3 bus_aisle(const Agent& b, int k) const { return bus_point(b, k % 4 < 2 ? -0.2f : 0.2f, 2.2f - 0.8f * float(k / 4), 0.62f); }
    glm::vec3 bus_door_out(const Agent& b) const { return bus_point(b, 1.85f, 2.65f, 0.0f); }
    glm::vec3 bus_door_in(const Agent& b) const { return bus_point(b, 0.55f, 2.65f, 0.62f); }
    int bus_stop_of(int place, int dir) const { return place * 2 + (dir > 0 ? 0 : 1); }
    // the stop at `place` whose bus has the short way to the place `other` (2026-12-03: any number of places -
    // a rider goes from where he is to one of the others, cm_to; there were two, and "the other" was 1 - place)
    int bus_places() const { return int(bus_stops.size() / 2); }
    int bus_stop_to_leave(int place, int other) const;
    // the bus's speed for what the road allows (`v`): down to a halt at its next stop, standing there
    // A BUS ALWAYS GOES ON (2026-12-01, the owner: "3 buses at the bus stop, waiting but never
    // leaving ... traffic behind is also stuck"). It stands kBusDwell seconds, a second more while
    // somebody is still on the step, but never more than kBusDwellMax in all: then whoever is
    // still on his way to the door stays behind, whoever is on the step is in (or out), and it
    // goes. Held short of its stop (another bus there, a car in the bay) for kBusHeldStop seconds
    // it opens its doors where it stands. Stood anywhere else for kBusStuck seconds with nobody near
    // to see it, it drives on through whatever holds it, slowly (as the commuters' cars do);
    // standing at a stop it is no car in a queue for those behind: they go round it (queued()).
    static constexpr float kBusDwell = 20.0f, kBusDwellMax = 35.0f, kBusHeldStop = 6.0f, kBusStuck = 40.0f;
    static constexpr float kBusTakenFor = 300.0f;      // a bus taken by a player: this long until a new one joins the road (bus_taken)
    int n_bus_left_behind = 0, n_bus_pushed = 0;
    bool bus_holder(const Agent& o, int bus) const { return o.role == Commuter && o.cm_bus == bus && o.gone <= 0.0f && (o.cm_state == 1 || o.cm_state == 6 || o.cm_state == 7); }
    // TAKEN BY A PLAYER (2026-12-01, "drive every car"): the bus stands (World::can_take_car), so everybody on it
    // gets off by the door now - at a stop as at the end of his ride (on to his work), elsewhere back on foot to
    // his stop for the next bus; one still walking to the door stays. The bus is gone kBusTakenFor seconds (the
    // service runs one fewer), then a new one joins the road (respawn keeps it a bus).
    void bus_taken(Agent& c);
    void bus_depart(Agent& c);
    float bus_speed(Agent& c, float v, float dt, float& lat_want);
    // on foot over the open ground, straight to `to` (x, z)
    bool walk_ground(Agent& a, glm::vec3 to, float dt, float v = 1.3f);
    // On a bus stop's paved strip (make_bus.py stop(): 9 m along the kerb, 3.4 m deep, its top
    // 0.14 m above the ground at the kerb's middle) the feet are on the strip, not the ground under it.
    float stop_floor(glm::vec2 p, float h) const;
    // a step or two inside the standing bus: straight to `to` (its height too - the step up)
    bool walk_in_bus(Agent& a, glm::vec3 to, float dt);
    void commuter_plan(Agent& a);      // (he has arrived at cm_place: where his work is there, and where he waits afterwards)
    void step_commuter(Agent& a, float dt);
    void step_hiker(Agent& a, float dt);
    void step_person(Agent& a, float dt);

    // ---------------------------------------------------------------- cars
    // HOW A CAR MOVES. It is a car, not a point on a line: it has a rear axle, a wheelbase and
    // front wheels that steer, and each step it goes where its wheels take it (the bicycle
    // model). It steers at a point of its line some way ahead (pure pursuit), the wheel turns
    // no faster than a driver turns it, the speed changes no faster than an engine and brakes
    // do, and it is no faster through a bend than the sideways pull allows. So it swings into
    // the station from its lane, straightens up at the pump, backs out of a bay on an arc and
    // pulls out on to the road - and nowhere is it put somewhere: it only ever drives there.
    // (Until 2026-11-25 it was a point slid along the line with its nose eased round: it
    // jumped two metres sideways where the way in left the lane, and turned on the spot.)
    static constexpr float kWheelbase = 2.7f, kMaxSteer = 0.60f, kSteerRate = 1.5f;
    static constexpr float kAccel = 1.8f, kBrake = 3.2f, kSideways = 2.6f;
    float wrap_s(float s) const { if (road.length <= 0.0f) return 0.0f; s = std::fmod(s, road.length); return s < 0.0f ? s + road.length : s; }
    // The middle of the car's lane `s` along the road, and the way it runs for this car.
    // (`lat`: so far right of the centre line instead - a car that passes another drives on the left)
    bool lane_at(const Agent& c, float s, glm::vec3& p, glm::vec2& fwd, float lat = kLane) const;

    // ---------------------------------------------------------------- THE TRAFFIC
    // Every driver is somebody (make_driver): a slow one in a loaded pickup, most at about the
    // same pace, some in a hurry, and now and then one who drives twice as fast as the rest.
    // The police patrol at the common pace and sometimes put the siren on and go.
    //
    // Each step everything on the road is put in one list (build_things): this world's cars
    // and the players' (set_obstacles) alike, each with its place along the road, how far right
    // of the centre line it is, and its speed along the road. From that list a car
    //   FOLLOWS   whatever is ahead in the strip of road it drives on: it comes no nearer than
    //             its driver's time gap, and is never faster than it can still brake from
    //             (2.4 m/s2 planned, 7 when it must). What stands - a car left on the road -
    //             it stops well short of.
    //   PASSES    when it has been held up for longer than its driver's patience: the cars to
    //             get past are counted (up to three nose to tail), the time that takes at the
    //             speed it would pass at is worked out, and it pulls out only if nothing comes
    //             the other way within that time and a margin, nobody is beside or coming up
    //             behind in the other lane, the road ahead is straight enough to have seen all
    //             that, and it is not by the station's ways in and out. Out, it drives on the
    //             left until it is clear of the last of them and the lane has room, and pulls
    //             back in.
    //   GIVES UP  when, out there, somebody comes after all: it drops back in behind if it is
    //             not yet alongside, pushes on if it is all but past, and otherwise brakes
    //             until there is room behind the car it is beside. Whoever meets a car in his
    //             own lane brakes too, and keeps right.
    //   MAKES WAY for a siren: to the edge of the road and slower, so that the police car can
    //             go down the middle.
    //   A JAM     (2026-11-27) Something that stands in the lane - a car left there, a car whose
    //             driver was shot, a body - is gone round from the HEAD of the queue only: a
    //             car whose way is held by a car that itself waits in the queue does not pull
    //             out (it waits its turn; can_pass). Round something that stands it goes slowly
    //             (kPastStanding), only as far out as it must, and also near the station's
    //             mouths (not within 60 m of them). Who comes the other way meets it on his
    //             shoulder (`meets`). Beside something that stands, a passer that sees somebody
    //             coming pushes on - braking there would leave it in the other lane.
    //             Nobody can get round (both lanes shut, a long queue): after a long wait
    //             (kJamTurn + 4 x patience) a driver turns round in the road where it is straight
    //             and the other lane is free, and drives back; a car that has stood for
    //             kJamLeave with nobody near to see it (and nobody in it) is taken off the road
    //             (the traffic gets another). Nothing stands in a jam for good.
    static constexpr float kShoulder = 3.15f;     // how far right of the centre line a car goes to make way
    static constexpr float kPastStanding = 11.0f; // m/s at most past something that stands
    static constexpr float kJamTurn = 60.0f;      // seconds stood behind something that stands before a driver thinks of turning round
    static constexpr float kJamForGood = 19.0f;   // ... behind something that stands for good (Thing::forgood)
    // THE COURSE CLOSED AT A PLACE (2026-12-03, round 4): where a car found no planned way round something that stands
    // for good. For 90 s (kept up by every car that fails there again; gone at once when the thing is) a car of that
    // direction that comes within 260 m slows and turns round where the road lets it (can_turn), instead of driving
    // up to the queue. Nobody comes by: the 90 s run out, the next car looks for itself.
    // (round 5: not at the first failure - when three cars found none, or two over half a minute, and nobody got
    //  round there in the last minute (Manoeuvre::since_round); `on` then, and in the one list of closed lanes
    //  (VehicleSpace::close_lane) for the lorries. Somebody gets round: gone at once. `ext`: the lanes the OTHER
    //  systems closed - the commuters' - where they lie on this course.)
    struct Closed { int key; float s; int dir; float t; int fails = 1; int car = -1; float age = 0.0f; bool on = false; glm::vec2 p{0.0f}, d{0.0f}; };
    std::vector<Closed> closed;
    struct ExtClosed { float s; int dir; };
    std::vector<ExtClosed> ext_closed; float ext_look = 0.0f;
    int n_turned_early = 0;
    int n_rounded = 0;                            // cars that drove a planned way round something that stands for good (round_planned)
    int n_turned = 0;                             // cars that turned round in the road so far (describe_road)
    int n_parked = 0;                             // cars that parked off the lane and were left (THE JAM LADDER)
    std::vector<int> cleared_wrecks;              // wrecks (views) taken off the road unseen since last asked: World::wrecks_cleared
    mutable const char* turn_no = "";             // (why can_turn said no last: the jam's log)
    static constexpr float kJamLeave = 150.0f;    // ... and before a car nobody sees is taken off the road
    bool watched(glm::vec3 p, float r) const { return brain.watched(p, r); }      // (a player within r: the brain's, one rule for every system)
    // A car of this world that stands in the queue itself (it would drive if it could): not the
    // blockage, a car waiting for it.
    bool queued(int key) const;
    float sdiff(float a, float b) const;      // a - b along the road, the short way round
    void make_driver(Agent& c, int cls = -1);
    // Where along the road a point is, and how far right of the centre line (for increasing s).
    // `hint`: near there if it is given (>= 0), else the whole road is looked through.
    bool locate(glm::vec3 p, float hint, float& s_out_, float& goff, float& dist) const;
    void build_things();
    // THE PASSAGE round what stands at `s` on the course: may this car set out now (npc/traffic_centre.h TcPassages)?
    bool pass_ask(const Agent& c, const Thing& t);
    // What one of the things is to this car: metres ahead of it (centre to centre; behind: < 0),
    // metres right of the centre line and speed, both the way this car drives.
    struct Rel { float gc, lat, v, gap; };
    Rel rel_of(const Agent& c, const Thing& t) const;
    // How long it takes to gain `D` metres on something it is `rel0` m/s faster than now, speeding
    // up at `a` until it is `dv` m/s faster.
    static float pass_time(float rel0, float D, float dv, float a);
    // GOING ROUND A HOLE OFF THE ROAD: may a car drive with its middle `lat` metres right of the centre line (the way
    // it drives) from where it is to `ahead` metres on? The ground there must be about level with the road (no bank,
    // no cutting, no water: within a metre and a quarter per four metres out) and nothing may stand there (set_solid).
    bool strip_drivable(const Agent& c, float lat, float ahead) const;
    // THE POLICE ON A CALL (2026-12-03; World::police_send, the security centre's order - npc/security.h). The car
    // drives to the place with its siren on - turning round in the road when the place is behind it - and stops
    // `stand_off` metres short of it on the paved strip beyond the edge line (kCallLat), clear of the lane. There
    // the siren goes off and the lights stay on; its officer gets out and stands on the verge beside it
    // (step_officer) for as long as the scene is held; then he gets back in and the car drives on, its own again.
    static constexpr float kCallLat = 4.4f;
    float police_on_call(Agent& c, float dt, float v, float& lat_want);
    // ... and its officer: 0 in the car (hidden), 1 getting out, 2 walking to his post, 3 at it, 4 walking back,
    // 5 getting in (cm_state; cm_place is his car). His post is on the verge two metres right of the car and
    // three ahead of its nose - nobody's way, neither the lane's nor of those who go round the hole further on.
    void step_officer(Agent& a, float dt);
    // May this car pull out now to get past what holds it up? `want`: the speed it would
    // drive if it could. Gives whom it has to get past (`key`) and where it would drive (`lat_p`).
    bool can_pass(const Agent& c, float want, int& key, float& lat_p) const;
    // May this car, stood in a jam, turn round here (A JAM)? The road straight, not by the
    // station's mouths, and the other lane free: nothing in it within 25 m, nothing coming
    // along it within eight seconds.
    bool can_turn(const Agent& c) const;
    bool turn_token(const Agent& c);      // (THE TURN TOKEN, npc/jam_ladder.h: one vehicle of any system turns at a time within 30 m)
    // TURNING ROUND IN THE ROAD (2026-12-03; npc/turn_round.h). A car that gives up on a jam (traffic(), A JAM) or a
    // police car called to a place behind it turned round on ONE arc at full lock: 12 m across for a car in a road
    // 11 m wide - over the far verge, into the rail if there was one, where the guard left it standing across the
    // road. Now it turns in three moves within the asphalt: forward to the far edge, back, forward. Its `dir` is the
    // new one from the start (the others see it as a car of that direction); turn_step says which way to steer and
    // whether to back, steer_move moves it - the guard's refusal ends a move, it does not let it through.
    static constexpr float kTurnHalf = 5.3f;      // how far from the centre line a turning car's corners may go (the asphalt is 5.5)
    void begin_turn(Agent& c);
    bool steer_move(Agent& c, float steer_want, float v_want, bool rev, float dt);      // (false: the guard refused the move)
    // THE TURN AS A PLAN (2026-12-03; npc/manoeuvre.h - the owner: "make sure cars can reverse and correct ... maybe
    // make a uturn in some cases ... emergency vehicles can always get out again"). turn_step's drill knows the road's
    // two edges and nothing else: with a queue beside the car, something parked on the verge, or the car standing
    // askew on the verge itself (a police car at a scene) its moves are refused by the guard one after another. The
    // planner makes the turn round what really stands there: from the car's pose to a pose in the lane that leads
    // back, as many moves as it takes, by the car's own turning circle; begun when nothing comes down that lane.
    // 1: it waits for its plan or drives it; 2: round; 0: no plan to be had here - the drill (turn_step) as before.
    static inline const bool kNoPlan = std::getenv("VIBE_NO_PLAN") != nullptr;
    CarGeom geom_of(const Agent& c) const;
    bool lane_coming(glm::vec2 p, glm::vec2 dir, float range, uint32_t self) const;
    // THE WAY ROUND WHAT STANDS FOR GOOD, AS A PLAN (2026-12-03; npc/manoeuvre.h - the owner: "when bomb blocks the
    // road. cars can drive arround. but it not always happens. cars get stuck then"). The course's own rule (can_pass:
    // a strip beside the thing, the car moved over while it rolls) has a car that cannot roll - stopped 8 m short of a
    // hole - stand for good with its wheels turned: it needs 9 m to be clear of the hole's corner by the time it is
    // there. A car that has stood three seconds at something that will never move asks the planner instead: from
    // its pose to a pose in its own lane beyond the thing - over the other lane, the verge, the grass, the field,
    // whatever the land lets a car drive on; backing first where it stands too close. It sets out when nothing
    // comes down the other lane (if its way goes there), drives the plan with its own steering (steer_move: the
    // guard as ever) and is a car of the course again at the plan's end.
    // 1: it waits for its plan or drives it; 2: round; 0: no way to be had (the jam's rule: it turns round).
    int round_planned(Agent& c, float dt);
    int turn_planned(Agent& c, glm::vec2 line_p, float half, float dt);
    // One step of the turn in the strip given. True while it is still turning.
    bool turn_on(Agent& c, glm::vec2 line_p, glm::vec2 line_d, float half, float dt);

    // THE POLICE OFF THE COURSE (2026-12-03, the owner: "let police come"; until now the police drove the course
    // only and an incident on the south highway, in Shoreside, at the mine road was closed unanswered). Every road
    // is one network (npc/road_graph.h, set_road_lines: the lines the ambulances and the lorries plan on) and a
    // police car may drive any of it:
    //   * police_send to a place whose nearest road point is not the course's: the car keeps to the course (siren)
    //     while its way runs along it - turning round if the short way is behind it - and where the way leaves the
    //     course it leaves the traffic: cs OnRoute, a way of points on the right-hand lanes (lane_points);
    //   * it drives that way as a car is driven here (drive: the bicycle model, pure pursuit), braking for the bends
    //     ahead and for whatever the one space of all vehicles has on its way (sweep), never moved into anything;
    //   * it stops call_off short of the way's end - the road point nearest the place - a little toward the verge,
    //     lights on; its officer gets out, and where the place lies off the road within 90 m and nothing stands
    //     between he WALKS there (call_walk), else he stands by the car;
    //   * the scene held, he comes back, and the car drives back to where it left the course (turning round in the
    //     road first - on a road too narrow for that it backs up to the first place wide enough) and is one of the
    //     traffic again.
    // A way it cannot finish (held 45 s by something that stands) ends where it is: the scene is held from there.
    void route_set(Agent& c, const std::vector<glm::vec3>& pts, size_t from, float cut, bool ease);
    // On the course, called to a place off it: 1 it leaves the course now, 0 not yet, 2 its way sets out behind it, -1 no way.
    int route_off_course(Agent& c);
    // Sent again while it is off the course (to something worse, or - on its way back - to the next call): from where it is.
    bool route_retarget(Agent& c, glm::vec3 pos, float hold_s, float stand_off);
    // The call is over (or dropped): back to where it left the course.
    void route_back(Agent& c);
    // The call's own story while the car is off the course (on it: police_on_call).
    void route_call(Agent& c, float dt);
    void step_route(Agent& c, float dt);

    // One step of a car on the road among the others: the speed it may drive, and (lat_want)
    // how far right of the centre line it wants to be.
    float traffic(Agent& c, float dt, float& lat_want);
    void car_on_road(Agent& c);      // (put there: only when the world is made)
    // One step: steer at `target`, come to `v_want` (m/s, never negative; `reverse` says which way).
    // `straighten`: added to the wheel's angle (+ = to the right) - coming to rest on a line, a
    // driver also turns the car to lie along it, not only to reach it.
    void drive(Agent& c, glm::vec3 target, float v_want, float dt, float straighten = 0.0f);
    // A point `d` metres along a line; past its end, straight on the way it ended.
    glm::vec3 line_at(const std::vector<glm::vec3>& p, float d, float len) const;
    void begin_leg(Agent& c);
    void push_leg(Agent& c, std::vector<glm::vec3> pts, bool rev = false) { c.legs.insert(c.legs.begin(), smooth(std::move(pts))); c.legs_rev.insert(c.legs_rev.begin(), rev ? 1 : 0); }
    // The curve from the aisle into a bay (nose in), as driven forward.
    std::vector<glm::vec3> bay_curve(const Place& b, const std::vector<glm::vec3>& aisle) const;
    void plan_visit(Agent& c);
    void arrive(Agent& c);
    // A CAR THAT IS ITS PEOPLE'S NO LONGER (a player took it, or its driver was shot). Whoever
    // sits in it is put out beside it - the driver on the left, the others on the right and
    // behind - and nobody belongs to it any more. At the site they go about as the locals do;
    // out on the road, far from anywhere one can walk, they stand there a while and are gone.
    void put_out(Agent& c);
    // ... and the car itself leaves the world for `gone` seconds (then another joins the traffic).
    void car_leaves(Agent& c, float gone);
    // How fast a car may be `ahead` metres before somebody on foot it must not drive into: it
    // stands six metres short, braking no harder than a driver does who saw it in time.
    static float walker_speed(float ahead) { return std::sqrt(2.0f * 2.6f * std::max(ahead - 6.0f, 0.0f)); }
    // ---------------------------------------------------------------- THE BRAIN (npc/brain.h): what each agent's state allows
    // A car with nothing to decide more than once a second: cruising in its lane, nobody's siren, no overtaking, no jam.
    bool far_plain(const Agent& c) const;
    void car_need(const Agent& c, Lod& floor, Lod& ceil) const;
    // Somebody who only has a timer running (sits, stands, works) may be FAR; who walks or is in the middle of an act
    // is stepped a few times a second at least; who is afraid, steps aside for a car or is an officer on a call, every step.
    void person_need(const Agent& a, Lod& floor, Lod& ceil, glm::vec3& at) const;
    // Where everybody is and what his state allows; then the brain decides (step).
    void brain_place();
    // A person's step with the time the brain gave: a second at once is for somebody who rests (his timers); whoever
    // moves by then is stepped in fifths of a second (how a person walks and acts is written for short steps).
    void step_person_at(Agent& a, float dt);
    // CARRIED ALONG THE COURSE (FAR: once a second, `dt` the time since its last step). Only a car that is ALONE on
    // its stretch: nothing of the road's things in its lane or coming at it in it from 40 m behind to as far ahead as
    // it drives in dt and brakes in, and 100 m; no siren within 300 m; nobody on foot near; not about to decide on
    // the service station; no road closed ahead. Then: along its lane at the speed it wants, slower for the bends, a
    // tenth of a second at a time (no steering, no rules of the road) - and THE GUARD every four metres of the way, so
    // that a second's drive passes through nothing that came onto the road meanwhile. False: not such a car now - the
    // caller steps it by the whole rules, in fifths of a second.
    bool cruise_far(Agent& c, float dt);
    void step_car(Agent& c, float dt);

    // ---------------------------------------------------------------- THE COMMUTERS (npc/commute.h)
    // They see this world's cars (on the course: where along it and in which lane) and the players'.
    void step_commute();
    // ---------------------------------------------------------------- THE CROWD (npc/crowd.h)
    // The rules are crowd.h's; here they are applied. Each step: the threats given since the last one
    // are heard (crowd_threats), fear spreads from those who run and falls with time, moods change
    // (crowd_tick), the curious are sent to the bodies (crowd_gather); then step_person lets crowd_step
    // move whoever the crowd has taken - running along the site's graph or over the land, crouched,
    // looking, standing in a ring - and when calm again it is given back its day (crowd_resume).
    static const char* role_name(Role r);
    // Who the crowd's rules are for: somebody on foot who is there (not asleep, gone, in a car or on the
    // bus), and not a soldier at his duty - the runners, the guards, the drill squad keep their own.
    bool crowd_can(const Agent& a) const;
    const BodyAt* body_of(uint32_t id) const { for (const BodyAt& b : bodies) if (b.id == id) return &b; return nullptr; }
    void crowd_set(Agent& a, Mood m);
    // Taken from what it was doing: up from a seat, the place given up, the tasks dropped.
    void crowd_take(Agent& a);
    // Calm again: its day goes on - the site's people think afresh (back to the till, the desk, the
    // car), a bus rider walks back to the stop, a hiker on to where he was going.
    void crowd_resume(Agent& a);
    // WHERE TO RUN. On a site (a node of it within 12 m): to a node further from the threat than it is
    // now, not past the threat, 6 - 90 m off; the best by how much further from the threat it is, how
    // little running it takes and how near the straight way from the threat it lies (each person with an
    // angle of his own off that way - a group spreads); of the four best, the one most out of the
    // threat's line (the hearing probe: behind a building, inside) wins. On the open land: 35 - 55 m
    // away over the land (crowd_run_free steers round what cannot be crossed - roads, water, cliffs).
    // Nowhere to go: it hides where it is.
    void crowd_flee(Agent& a);
    float run_speed(const Agent& a) const { return 3.4f + 1.3f * crowd::hash01(a.look, 7u); }
    // Over the land at a run, round what cannot be crossed (as a hiker steers). True: there (or cornered).
    bool crowd_run_free(Agent& a, glm::vec3 to, float dt, float v);
    // The person's step while the crowd has it. False: not the crowd's (step_person goes on as ever).
    bool crowd_step(Agent& a, float dt);
    // The threats given since the last step, heard by everybody near.
    void crowd_threats();
    // Fear spreads, falls; moods follow.
    void crowd_tick(float dt);
    // THE CURIOUS: once a second, a body whose time has come gets one more of those near it.
    void crowd_gather();
    // ---------------------------------------------------------------- the step
    // SHOWN OVER ITS OWN INTERVAL (THE BRAIN, npc/brain.h). An agent that is stepped every second moves a second's way
    // in one step of the world. What is SHOWN of it (the views, the state the host sends) goes that way evenly, over
    // as many steps as the stretch stood for - it is shown a little in the past, as every view already is between two
    // steps. A level changes only when the agent is stepped, and then what is shown starts from where it is shown
    // NOW: nothing ever jumps when an agent is promoted - shown behind where it is, it catches up at a quarter more
    // than its speed. An agent stepped every step is shown where it is (as before the brain). A change that is no
    // movement (hidden, an act begun, sat down, put somewhere) is shown at once.
    void show(View& v, size_t i, bool stepped, int every);
    void snapshot(std::vector<View>& out);
    void step();
};

}  // namespace vibe::npc
