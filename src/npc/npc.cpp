// The NPC engine: see npc.h.
#include "npc/npc.h"
#include "npc/brain.h"
#include "npc/car_kinds.h"
#include "npc/commute.h"
#include "npc/cost.h"
#include "npc/vehicle_space.h"
#include "npc/hazard.h"
#include "npc/manoeuvre.h"
#include "npc/road_graph.h"
#include "npc/turn_round.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <queue>
#include <sstream>

namespace vibe::npc {
namespace {

constexpr float kPi = 3.14159265f;
constexpr float kWalk = 1.35f;              // m/s
constexpr float kLane = 1.9f;               // a lane's middle, from the centre line
constexpr float kCruise = 21.0f;            // m/s on the open road
constexpr float kSiteSpeed = 4.2f;          // m/s on the site's ways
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

float wrap_pi(float a) { while (a > kPi) a -= 2.0f * kPi; while (a < -kPi) a += 2.0f * kPi; return a; }
// The game's yaw of a direction (x, z): 0 looks toward -z, + turns toward +x.
float yaw_of(glm::vec2 d) { return std::atan2(d.x, -d.y); }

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
                      Officer };
// What a person of a role wears (npc.h Dress, in bits 4..6 of `look`; the rest of `look` as drawn).
static uint8_t dressed(uint8_t look, Role role) {
    const uint32_t h = (uint32_t(look) * 2654435761u) >> 24;          // (0 .. 255, of the person's own byte)
    Dress d = Dress::Civilian;
    switch (role) {
    case Runner: d = Dress::Soldier; break;
    case Crew: d = h < 190 ? Dress::Technician : Dress::Garrison; break;
    case Desk: case Floater: d = h < 150 ? Dress::Office : Dress::Garrison; break;
    case Guard: d = Dress::Soldier; break;
    case Pilot: d = Dress::Garrison; break;
    case Drill: d = Dress::Garrison; break;
    case Local: case Traveller: d = h < 50 ? Dress::Garrison : Dress::Civilian; break;
    default: d = Dress::Civilian; break;
    }
    return uint8_t((look & 0x8F) | (uint8_t(d) << 4));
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
    uint8_t cm_state = 0; int cm_stop = 0, cm_place = 0, cm_to = 0, cm_bus = -1, cm_seat = -1, cm_leg = 0; float cm_t = 0.0f; glm::vec3 cm_spot{0.0f}, cm_work{0.0f};
    // the bus itself (a car): the stop it drives to, the one it stands at (-1), how long yet, who sits where
    bool bus = false; int bus_next = 0, bus_at = -1, bus_last = -1; float bus_wait = 0.0f, bus_dwell = 0.0f, bus_held = 0.0f, bus_push = 0.0f; uint32_t bus_seats = 0u;
    float stall_t = 0.0f, stall_d = 1e9f;        // how long it has not come nearer its target, and the nearest it was
    float aside = 0.0f; glm::vec2 aside_dir{0.0f}; float aside_go = 0.0f;   // STEPPING ASIDE for a car that waits for him (step_aside): seconds yet, which way, metres still to go
    uint8_t act = 0; float act_t = 0.0f; glm::vec3 aim{0.0f};      // an Act in progress (npc.h)
    glm::vec3 from{0.0f}; float settle = 1.0f;   // sitting down: where it stood, and how far down it is (0..1)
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
    uint8_t call = 0; float call_s = 0.0f, call_t = 0.0f, call_hold = 0.0f; glm::vec3 call_pos{0.0f}; int officer = -1; bool call_out = false, lights = false;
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
    ManFollow man; int man_ticket = 0; uint8_t man_st = 0; float man_look = 0.0f, man_wait = 0.0f; int man_fail = 0; bool man_blocked = false; float turn_lane = 1.9f;
    // THE POLICE OFF THE COURSE: a call to a place on another road. call_route: 0 no, 1 on the course yet, looking for
    // where its way leaves it, 2 on its way (cs OnRoute), 3 standing at its end, 4 driving back to the course, 5 turning
    // round before that, 6 backing up a road too narrow to turn in. Where it goes (a road point), how far short of the
    // way's end it stops, where it left the course, and where its officer walks to from the car (call_walks).
    uint8_t call_route = 0; int call_node = -1, route_home = -1; float call_off = 30.0f, route_look = 0.0f, route_held = 0.0f; bool call_slow = false, call_walks = false; glm::vec3 call_walk{0.0f};
    // (off the course, PAST A QUEUE - step_route: metres right of its lane it drives, where it steers to, when it looks next)
    float route_lat = 0.0f, route_lat_to = 0.0f, route_pass_t = 0.0f, route_back_m = 0.0f;
    int lead_key = -1; float lead_gap = 0.0f;           // what it keeps behind in its lane and how far (logs: describe_road)
    bool hard = false;                                 // it brakes as hard as it can
    glm::vec2 knock{0.0f}; float knock_w = 0.0f;       // struck (push_car): it slides (m/s, world) and turns (rad/s); both die away
    float shaken = 0.0f;                               // ... and its driver stands this long yet
    // ---- a person put out of a car out on the road: stands there so many seconds more, then is gone
    float leave = 0.0f;
    bool ped = false; glm::vec3 ped_at{0.0f};      // ... somebody on foot near the road at his last step, and where he was then: the traffic brakes for him (step: `peds`)
    float far_hold = 0.0f;               // a car: seconds it is not carried along FAR (something was on its way - THE BRAIN, cruise_far)
    // ---- THE CROWD (npc/crowd.h): what it is afraid of and how it shows it
    Mood mood = Mood::Calm; uint8_t manner = 0;
    float fear = 0.0f, since = 1e9f, mood_t = 0.0f;    // fear 0..1, seconds since the last threat that held it up, seconds in this mood
    float afraid_t = 0.0f, close_t = 1e9f, stuck_t = 0.0f, numb = 0.0f;      // seconds not calm, since a close threat (crowd::worn_out), running without getting anywhere, used to it (only a close threat counts)
    glm::vec3 threat{0.0f};                            // where that was
    glm::vec3 safe{0.0f}; bool free_run = false;       // fleeing: where to (along `route` first, or straight over the land)
    uint32_t body = 0; int ring = -1; float stay = 0.0f;      // gathering: round which body, at which place of its ring, how long yet
    uint32_t looked = 0;                               // the body it last stood round (it does not come back to it)
    bool taken = false;                                // the crowd's rules move it now (its tasks were dropped; it takes them up again when calm)
    bool rising = false;                               // ... and first it gets up from its seat in a hurry (the StandUp act at twice its pace)
    // ---- a car: frightened (a shot near) - its driver puts his foot down on the road, stops on the site
    float spook = 0.0f, v_base = 0.0f;
};

float poly_len(const std::vector<glm::vec3>& p) {
    float L = 0.0f;
    for (size_t i = 1; i < p.size(); ++i) L += glm::distance(p[i - 1], p[i]);
    return L;
}
// The point `d` metres along a polyline and the direction there.
glm::vec3 poly_at(const std::vector<glm::vec3>& p, float d, glm::vec3& dir) {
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
std::vector<glm::vec3> smooth(std::vector<glm::vec3> p) {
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

}  // namespace

struct World::Impl {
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
    std::function<bool(glm::vec3, float)> solid;     // what stands off the road (set_solid): going round a hole over the verge
    RoadGraph graph; int graph_course = -1;          // every road as one network (set_road_lines; THE POLICE OFF THE COURSE), and which of its lines is the course
    std::function<bool(float, float)>  ground_ok;
    struct BusStop { float s = 0.0f; glm::vec3 kerb{0.0f}, dest{0.0f}; glm::vec2 fwd{0.0f, -1.0f}; int dir = 1, place = 0; float bay = 0.0f; };      // bay: its kerb this much further from the lane (a bus bay)
    std::vector<glm::vec3> peds, all_w;      // the commuters on foot near the road: the traffic brakes for them as for a player
    std::vector<BusStop> bus_stops;
    std::vector<glm::vec3> bus_hint, bus_dest; int bus_n = 0;
    std::vector<float> bus_bay;                        // per place: the depth of its bus bay (0: the bus stops at the lane's edge)

    std::vector<Agent> agents;
    Rng rng;
    std::vector<glm::vec3> run_path; float run_len = 0.0f;
    std::vector<glm::vec3> walkers;          // the players on foot (set_walkers): cars do not drive into them
    std::vector<Obstacle> obstacles;         // the players' cars (set_obstacles)
    // ONE SPACE FOR EVERY VEHICLE (npc/vehicle_space.h; set_space): this world's cars in it, the guard in drive()
    VehicleSpace* space = nullptr;
    std::vector<glm::vec3> vs_prev;          // (people's places before the step: keep_out_of_vehicles)
    uint32_t vs_key_of(const Agent& c) const { return vs_key(VSys::Traffic, uint32_t(&c - agents.data())); }
    VBox vs_box_of(const Agent& c) const {
        return vs_box(vs_key_of(c), c.pos, c.yaw, kCarKind[car_kind(c.look)].half_l * kVsBodyL, kCarKind[car_kind(c.look)].half_w * kVsBodyW, c.speed,
                      uint8_t((c.siren ? kVsSiren : 0) | (c.pose == Pose::Park ? kVsParked : 0)));
    }
    void vs_publish(const Agent& c) {
        if (!space || c.kind != Kind::Car) return;
        if (c.gone > 0.0f || c.hidden || c.pos.y < -1000.0f) space->drop(vs_key_of(c));
        else space->put(vs_box_of(c));
    }
    // This world's people on foot are in the space too (VSys::People: the vehicles' guard keeps out of them, and the
    // check counts a vehicle in one). Not: somebody hidden or away, getting into or out of his car (at its door), or
    // inside a bus (cm_state 6, 7: he is in its outline by right).
    void vs_publish_person(const Agent& a) {
        if (!space || a.kind != Kind::Person) return;
        const uint32_t key = vs_key(VSys::People, uint32_t(&a - agents.data()));
        // (2026-12-04: ... or SEATED in it, cm_state 2 - he was in the space with speed 0 while the bus drove at 19 m/s, and a
        //  car whose next step reached into the bus's tail "struck" two riders at 69 km/h, 3 km from anybody on foot)
        const bool in_bus = a.role == Commuter && (a.cm_state == 2 || a.cm_state == 6 || a.cm_state == 7);
        const bool at_door = a.car >= 0 && (a.act == uint8_t(Act::CarEnter) || a.act == uint8_t(Act::CarExit));
        if (a.hidden || a.gone > 0.0f || a.asleep || in_bus || at_door || a.pos.y < -1000.0f) space->drop(key);
        else {
            VBox b = vs_box(key, a.pos, a.yaw, 0.22f, 0.22f, a.speed, kVsPerson);
            b.owner = a.cm_bus >= 0 ? vs_key(VSys::Traffic, uint32_t(a.cm_bus)) : a.car >= 0 ? vs_key(VSys::Traffic, uint32_t(a.car)) : 0u;      // (the bus he boards, the car he came in)
            space->put(b);
        }
    }
    // ... and out of every vehicle of the space that is not this world's own car (keep_apart does those): the commuters',
    // the ambulances, the lorries, the players' cars - put outside its outline (with a little room), whatever it did.
    void keep_out_of_vehicles(Agent& a) {
        if (!space) return;
        std::vector<const VBox*> nb;
        space->around(glm::vec2(a.pos.x, a.pos.z), 10.0f, nb);
        // (out of one can be into the next: two cars a metre apart, or nose to tail with a hand's breadth between - out of
        //  one by its end is into the other: after three rounds he is put out by their SIDES, past the row)
        for (int pass = 0; pass < 6; ++pass)
        for (const VBox* o : nb) {
            if ((o->flags & kVsPerson) || (vs_sys(o->key) == VSys::Traffic && a.pose == Pose::Walk) || (o->key == vs_key(VSys::Traffic, uint32_t(a.car < 0 ? 0xFFFFFF : a.car))) || (a.cm_bus >= 0 && o->key == vs_key(VSys::Traffic, uint32_t(a.cm_bus))) || std::abs(o->y - a.pos.y) > kVsHeight) continue;      // (this world's cars: keep_apart does that for walkers - not for runners; his own car and the bus he boards excepted)
            const glm::vec2 f = o->fwd(), r = o->right(), d = glm::vec2(a.pos.x, a.pos.z) - o->c;
            const float lx = glm::dot(d, r), lz = glm::dot(d, f), hw = o->hw + 0.30f, hl = o->hl + 0.30f;      // (his half width 0.22 and a little: between two cars parked 2.8 m apart there is room for him)
            if (std::abs(lx) >= hw || std::abs(lz) >= hl) continue;
            const glm::vec2 out = (pass >= 3 || hw - std::abs(lx) < hl - std::abs(lz)) ? r * ((lx < 0.0f ? -1.0f : 1.0f) * (hw - std::abs(lx)))
                                                                         : f * ((lz < 0.0f ? -1.0f : 1.0f) * (hl - std::abs(lz)));
            a.pos.x += out.x; a.pos.z += out.y;
        }
        // (no room there - a gap between cars too narrow for him: he does not go in, he stays where he was before this step;
        //  his own ways round - the stall rule - take him on another way)
        auto in_any = [&](glm::vec3 p) { for (const VBox* o : nb) if (!(o->flags & kVsPerson) && o->key != vs_key(VSys::Traffic, uint32_t(a.car < 0 ? 0xFFFFFF : a.car)) && !(a.cm_bus >= 0 && o->key == vs_key(VSys::Traffic, uint32_t(a.cm_bus))) && vs_gap(vs_box(0, p, a.yaw, 0.22f, 0.22f), *o) < -0.04f) return true; return false; };
        const size_t i = size_t(&a - agents.data());
        if (in_any(a.pos) && i < vs_prev.size() && !in_any(vs_prev[i])) { a.pos.x = vs_prev[i].x; a.pos.z = vs_prev[i].z; a.speed = 0.0f; a.walk_v = 0.0f; }
    }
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
    std::vector<std::pair<glm::vec3, float>> falls;      // where kill() made a Fall lately, and when (a body found there then is not one more)
    Rng crng;                                // the crowd's own chances (a world nobody shoots in is step for step what it was)
    std::ostringstream clog;

    // ---------------------------------------------------------------- the site
    int nearest_node(glm::vec3 p, int zone = -1) const {
        int best = -1; float bd = 1e30f;
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (zone >= 0 && int(nodes[i].zone) != zone) continue;
            const float d = glm::distance(nodes[i].p, p);
            if (d < bd) { bd = d; best = int(i); }
        }
        return best;
    }
    // The nodes from `a` to `b`, `b` first (so that the next to walk to is at the back).
    std::vector<int> route(int a, int b) const {
        std::vector<int> out;
        if (a < 0 || b < 0) return out;
        if (a == b) { out.push_back(b); return out; }
        std::vector<float> dist(nodes.size(), 1e30f); std::vector<int> from(nodes.size(), -1);
        typedef std::pair<float, int> QE;
        std::priority_queue<QE, std::vector<QE>, std::greater<QE>> q;
        dist[size_t(a)] = 0.0f; q.push({ 0.0f, a });
        while (!q.empty()) {
            const QE e = q.top(); q.pop();
            if (e.first > dist[size_t(e.second)]) continue;
            if (e.second == b) break;
            for (int n : nodes[size_t(e.second)].adj) {
                const float nd = e.first + glm::distance(nodes[size_t(e.second)].p, nodes[size_t(n)].p);
                if (nd < dist[size_t(n)]) { dist[size_t(n)] = nd; from[size_t(n)] = e.second; q.push({ nd, n }); }
            }
        }
        if (from[size_t(b)] < 0) return out;
        for (int n = b; n != a; n = from[size_t(n)]) out.push_back(n);
        return out;
    }
    // `zone` 0: the site (everything there was is dropped). 1..: a site ADDED to it - its nodes,
    // seats and spots join the same lists (a link may name a node of a site read before it).
    bool parse(std::istream& in, uint8_t zone = 0) {
        if (zone == 0) { nodes.clear(); node_of.clear(); seats.clear(); spots.clear(); bays.clear(); stops.clear(); paths.clear(); zones.clear(); worker_zones.clear(); }
        const size_t node0 = nodes.size();
        std::string line;
        std::vector<std::pair<std::string, std::string>> links;
        while (std::getline(in, line)) {
            std::istringstream ls(line);
            std::string kw; ls >> kw;
            if (kw.empty() || kw[0] == '#') continue;
            if (kw == "node") {
                Node n; ls >> n.name >> n.p.x >> n.p.y >> n.p.z; n.p += origin; n.zone = zone;
                node_of[n.name] = int(nodes.size()); nodes.push_back(n);
            } else if (kw == "link") {
                std::string a, b; ls >> a >> b; links.push_back({ a, b });
            } else if (kw == "seat" || kw == "spot" || kw == "stop") {
                Place p; ls >> p.kind >> p.p.x >> p.p.y >> p.p.z >> p.yaw; p.p += origin; p.zone = zone;
                // (and, for some, the point the hands or the eyes go to there)
                if (glm::vec3 q; ls >> q.x >> q.y >> q.z) { p.aim = q + origin; p.has_aim = true; }
                (kw == "seat" ? seats : kw == "spot" ? spots : stops).push_back(p);
            } else if (kw == "bay") {
                Place p; p.kind = "bay"; ls >> p.p.x >> p.p.y >> p.p.z >> p.yaw; p.p += origin; bays.push_back(p);
            } else if (kw == "path") {
                std::string nm; glm::vec3 p; ls >> nm >> p.x >> p.y >> p.z; paths[nm].push_back(p + origin);
            } else if (kw == "dress") {             // ("dress worker": everybody of this site in high-vis and a hard hat - the quarry)
                std::string d; ls >> d; if (d == "worker" && zone > 0) worker_zones.push_back(zone);
            }
        }
        for (const auto& l : links) {
            auto a = node_of.find(l.first), b = node_of.find(l.second);
            if (a == node_of.end() || b == node_of.end()) continue;
            nodes[size_t(a->second)].adj.push_back(b->second); nodes[size_t(b->second)].adj.push_back(a->second);
        }
        for (auto* v : { &seats, &spots, &bays, &stops })
            for (Place& p : *v) if (p.zone == zone) p.node = nearest_node(p.p, zone);
        // (a pump's stop and the spot of the same name: the driver's place beside the car)
        for (Place& p : stops) { auto it = node_of.find(p.kind); if (it != node_of.end()) p.node = it->second; }
        if (zone == 0) { site = !nodes.empty(); home_nodes = int(nodes.size()); return site; }
        // An added site. Which way somebody stands on a spot: toward what is looked at from
        // there, and in a group toward its middle (the spots of a group within 2.5 m).
        for (Place& p : spots) {
            if (p.zone != zone) continue;
            glm::vec2 to(0.0f);
            if (p.kind == "group") {
                glm::vec2 c(0.0f); int n = 0;
                for (const Place& o : spots) if (o.zone == zone && o.kind == "group" && glm::distance(o.p, p.p) < 2.5f) { c += glm::vec2(o.p.x, o.p.z); ++n; }
                if (n > 1) to = c / float(n) - glm::vec2(p.p.x, p.p.z);
            } else if (p.has_aim) to = glm::vec2(p.aim.x - p.p.x, p.aim.z - p.p.z);
            if (glm::dot(to, to) > 1e-4f) p.yaw = yaw_of(to);
        }
        // Where it is and how far it reaches: its people are there while a player is near.
        if (nodes.size() > node0) {
            Zone z;
            for (size_t i = node0; i < nodes.size(); ++i) z.centre += nodes[i].p;
            z.centre /= float(nodes.size() - node0);
            for (size_t i = node0; i < nodes.size(); ++i) z.radius = std::max(z.radius, glm::distance(nodes[i].p, z.centre));
            if (zones.size() < size_t(zone)) zones.resize(size_t(zone));
            zones[size_t(zone) - 1] = z;
        }
        return nodes.size() > node0;
    }
    // Where along the road a point of the site lies nearest.
    float road_s_of(glm::vec3 p) const {
        if (!road.at || road.length <= 0.0f) return 0.0f;
        float best = 0.0f, bd = 1e30f;
        for (float s = 0.0f; s < road.length; s += 4.0f) {
            glm::vec3 q; glm::vec2 d;
            if (!road.at(s, q, d)) continue;
            const float dd = glm::distance(glm::vec2(q.x, q.z), glm::vec2(p.x, p.z));
            if (dd < bd) { bd = dd; best = s; }
        }
        return best;
    }
    void link_road() {
        auto in = paths.find("in13"), out = paths.find("out13");
        if (in == paths.end() || out == paths.end() || in->second.empty() || out->second.empty()) return;
        s_in = road_s_of(in->second.front());
        s_out = road_s_of(out->second.back());
    }

    // ---------------------------------------------------------------- places
    int free_place(std::vector<Place>& v, const char* kind, bool random = true) {
        std::vector<int> c;
        for (size_t i = 0; i < v.size(); ++i) if (v[i].user < 0 && (!kind || v[i].kind == kind)) c.push_back(int(i));
        if (c.empty()) return -1;
        return c[size_t(random ? rng.pick(int(c.size())) : 0)];
    }
    void release(Agent& a) {
        const int me = int(&a - agents.data());
        if (a.seat >= 0 && seats[size_t(a.seat)].user == me) seats[size_t(a.seat)].user = -1;
        if (a.spot >= 0 && spots[size_t(a.spot)].user == me) spots[size_t(a.spot)].user = -1;
        a.seat = a.spot = -1;
    }

    // ---------------------------------------------------------------- people
    // Queues (in the order done) a walk to a seat or a spot and the stay there.
    void plan_stay(Agent& a, std::vector<Task>& plan, bool is_seat, int idx, float time, Pose pose) {
        const Place& pl = is_seat ? seats[size_t(idx)] : spots[size_t(idx)];
        Task go; go.type = GoNode; go.a = pl.node; plan.push_back(go);
        Task ap; ap.type = GoPoint; ap.p = pl.p; if (is_seat) ap.p = seat_stand_point(idx); plan.push_back(ap);
        Task st; st.type = is_seat ? Sit : Stand; st.a = idx; st.p = pl.p; st.yaw = pl.yaw; st.time = time; st.pose = pose; plan.push_back(st);
        (void)a;
    }
    // Where somebody stands to sit down on a seat, and gets up to: in front of it, toward the
    // way that leads there. A chair pushed in at a desk or a table has no room in front: beside
    // it, on the side the way comes from.
    glm::vec3 seat_stand_point(int idx) const {
        const Place& pl = seats[size_t(idx)];
        const glm::vec3 np = nodes[size_t(std::max(pl.node, 0))].p;
        if (pl.kind != "desk" && pl.kind != "meet") return glm::mix(np, pl.p, 0.55f);
        const glm::vec3 right(std::cos(pl.yaw), 0.0f, std::sin(pl.yaw)), fwd(std::sin(pl.yaw), 0.0f, -std::cos(pl.yaw));
        const float side = glm::dot(np - pl.p, right) < 0.0f ? -1.0f : 1.0f;
        glm::vec3 p = pl.p + right * (side * 0.56f) - fwd * 0.12f;
        p.y = np.y;
        return p;
    }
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
    int free_in_zone(std::vector<Place>& v, const char* kind, uint8_t zone) {
        std::vector<int> c;
        for (size_t i = 0; i < v.size(); ++i) if (v[i].user < 0 && v[i].zone == zone && v[i].kind == kind) c.push_back(int(i));
        return c.empty() ? -1 : c[size_t(zrng.pick(int(c.size())))];
    }
    // How somebody stands on a spot of that kind (View::style), and whether he is busy with his hands.
    static void spot_manner(const Place& pl, Task& st, Rng& r) {
        if (pl.kind == "tech") { st.pose = Pose::Work; st.style = 0; }
        else if (pl.kind == "point") st.style = 5;
        else if (pl.kind == "wall") st.style = r.chance(0.5f) ? 5 : 7;
        else if (pl.kind == "group" || pl.kind == "coffee") st.style = 6;
        else if (pl.kind == "sweep") st.style = 9;                                  // (a broom: the renderer's clip and the tool in the hands)
        else if (pl.kind == "rake") st.style = 10;
        else if (pl.kind == "marshal") st.style = 11;                               // (hand signals with two wands, at an aircraft's stand)
        else if (pl.kind == "drill") st.style = 8;                                  // (physical training: the renderer's exercise clips)
        else if (pl.kind == "guard") st.style = r.chance(0.5f) ? 1 : 4;          // (the airfield's gate: arms crossed, or looking down the road)
        else st.style = 7;                                   // (window, terrace, rail, watch, edge: looks at what is there)
        st.aim = pl.aim; st.has_aim = pl.has_aim;
    }
    bool zone_stand(Agent& a, std::vector<Task>& plan, const char* kind, float t0, float t1) {
        int i = -1;
        if (std::string(kind) == "point") {
            // (only beside a colleague who sits at that desk)
            std::vector<int> c;
            for (size_t k = 0; k < spots.size(); ++k) {
                if (spots[k].user >= 0 || spots[k].zone != a.zone || spots[k].kind != "point") continue;
                for (const Place& s : seats)
                    if (s.user >= 0 && s.kind == "desk" && glm::distance(s.p, spots[k].p) < 1.2f && agents[size_t(s.user)].pose == Pose::Sit) { c.push_back(int(k)); break; }
            }
            if (!c.empty()) i = c[size_t(zrng.pick(int(c.size())))];
        } else if (std::string(kind) == "group") {
            // (rather where somebody stands already: a group, not three people each alone)
            std::vector<int> c;
            for (size_t k = 0; k < spots.size(); ++k) {
                if (spots[k].user >= 0 || spots[k].zone != a.zone || spots[k].kind != "group") continue;
                for (const Place& o : spots)
                    if (o.user >= 0 && o.kind == "group" && glm::distance(o.p, spots[k].p) < 2.5f) { c.push_back(int(k)); break; }
            }
            i = c.empty() ? free_in_zone(spots, kind, a.zone) : c[size_t(zrng.pick(int(c.size())))];
        } else i = free_in_zone(spots, kind, a.zone);
        if (i < 0) return false;
        spots[size_t(i)].user = int(&a - agents.data()); a.spot = i;
        plan_stay(a, plan, false, i, zrng.range(t0, t1), Pose::Stand);
        spot_manner(spots[size_t(i)], plan.back(), zrng);
        return true;
    }
    bool zone_sit(Agent& a, std::vector<Task>& plan, int seat, float t0, float t1) {
        if (seat < 0 || seats[size_t(seat)].user >= 0) return false;
        seats[size_t(seat)].user = int(&a - agents.data()); a.seat = seat;
        plan_stay(a, plan, true, seat, zrng.range(t0, t1), Pose::Sit);
        return true;
    }
    void think_zone(Agent& a, std::vector<Task>& plan) {
        const float r = zrng.uni();
        switch (a.role) {
        case Desk: case Pilot: {
            const bool meeting = a.home_seat >= 0 && (seats[size_t(a.home_seat)].kind == "meet" || seats[size_t(a.home_seat)].kind == "brief");
            if (r < (meeting ? 0.86f : 0.66f) && zone_sit(a, plan, a.home_seat, 50.0f, 190.0f)) break;
            if (r < 0.80f && zone_stand(a, plan, "point", 14.0f, 36.0f)) break;
            if (r < 0.88f && zone_stand(a, plan, "coffee", 20.0f, 55.0f)) break;
            if (r < 0.93f && zone_stand(a, plan, "window", 15.0f, 40.0f)) break;
            if (r < 0.97f && zone_stand(a, plan, "wall", 12.0f, 30.0f)) break;
            if (zone_sit(a, plan, free_in_zone(seats, "sofa", a.zone), 40.0f, 120.0f)) break;
            zone_sit(a, plan, a.home_seat, 50.0f, 190.0f);
            break; }
        case Floater: {
            static const char* kinds[6] = { "rail", "window", "coffee", "wall", "terrace", "point" };
            for (int tries = 0; tries < 4 && plan.empty(); ++tries) zone_stand(a, plan, kinds[zrng.pick(6)], 7.0f, 20.0f);
            break; }
        case Visitor:
            if (r < 0.50f && zone_stand(a, plan, "group", 50.0f, 160.0f)) break;
            if (r < 0.82f && zone_stand(a, plan, "watch", 30.0f, 100.0f)) break;
            if (zone_stand(a, plan, "edge", 30.0f, 90.0f)) break;
            zone_stand(a, plan, "group", 50.0f, 160.0f);
            break;
        case Crew:
            if (r < 0.14f && zone_stand(a, plan, "group", 20.0f, 50.0f)) break;
            // (a site with brooms, rakes and a marshaller's place: somebody is at each most of the time)
            if (r < 0.32f && zone_stand(a, plan, "sweep", 40.0f, 110.0f)) break;
            if (r < 0.44f && zone_stand(a, plan, "rake", 40.0f, 110.0f)) break;
            if (r < 0.56f && zone_stand(a, plan, "marshal", 30.0f, 70.0f)) break;
            zone_stand(a, plan, "tech", 12.0f, 34.0f);
            break;
        case Drill:          // (stays on the square: a few minutes on one of its places, then another)
            zone_stand(a, plan, "drill", 120.0f, 300.0f);
            break;
        case Guard:          // (the airfield's gate: at the barrier and the road, now and then in the guard house)
            if (r < 0.80f && zone_stand(a, plan, "guard", 40.0f, 120.0f)) break;
            if (r < 0.93f && zone_sit(a, plan, free_in_zone(seats, "guardseat", a.zone), 30.0f, 90.0f)) break;
            zone_stand(a, plan, "guard", 40.0f, 120.0f);
            break;
        default: break;
        }
        if (plan.empty()) { Task st; st.type = Stand; st.p = a.pos; st.yaw = a.yaw; st.time = zrng.range(3.0f, 8.0f); plan.push_back(st); }
    }
    // Somebody of an added site at the place it begins on (when its site wakes, and when
    // somebody new takes the place of one who was shot).
    void zone_start(Agent& a) {
        const int me = int(&a - agents.data());
        release(a);
        a.tasks.clear(); a.route.clear(); a.act = 0; a.act_t = 0.0f; a.hidden = false; a.asleep = false; a.gone = 0.0f;
        a.speed = a.walk_v = 0.0f; a.stall_t = 0.0f; a.stall_d = 1e9f; a.style = 0; a.pose = Pose::Stand; a.from = glm::vec3(0.0f);
        {   // (what they go about with: the crew a toolbox or a tablet, those on the way a clipboard, a tablet, a coffee or a phone, some visitors a phone)
            const uint32_t h = (uint32_t(a.look) * 2246822519u + uint32_t(me) * 3266489917u) >> 24;
            a.placed = 0;
            a.item = a.role == Crew ? uint8_t(h < 150 ? Item::Toolbox : Item::Tablet)
                   : a.role == Floater ? uint8_t(h < 70 ? Item::Clipboard : h < 130 ? Item::Tablet : h < 190 ? Item::Cup : Item::Phone)
                   : a.role == Visitor ? uint8_t(h < 90 ? Item::Phone : Item::None)
                   : a.role == Desk ? uint8_t(h < 40 ? Item::Clipboard : Item::None)
                   : a.role == Pilot ? uint8_t(h < 60 ? Item::Clipboard : h < 100 ? Item::Tablet : Item::None) : uint8_t(Item::None);
        }
        if (a.home_seat >= 0 && seats[size_t(a.home_seat)].user < 0) {
            const Place& s = seats[size_t(a.home_seat)];
            seats[size_t(a.home_seat)].user = me; a.seat = a.home_seat;
            a.pos = s.p; a.yaw = s.yaw; a.pose = Pose::Sit; a.at_node = s.node;
            Task st; st.type = Sit; st.a = a.home_seat; st.p = s.p; st.yaw = s.yaw; st.time = zrng.range(15.0f, 190.0f);
            a.tasks.push_back(st);
        } else if (a.home_spot >= 0 && spots[size_t(a.home_spot)].user < 0) {
            const Place& s = spots[size_t(a.home_spot)];
            spots[size_t(a.home_spot)].user = me; a.spot = a.home_spot;
            a.pos = s.p; a.yaw = s.yaw; a.at_node = s.node;
            Task st; st.type = Stand; st.a = a.home_spot; st.p = s.p; st.yaw = s.yaw; st.time = zrng.range(10.0f, 120.0f);
            spot_manner(s, st, zrng);
            if (st.pose == Pose::Work) st.time = zrng.range(6.0f, 30.0f);
            a.tasks.push_back(st);
        } else {
            std::vector<int> c;
            for (size_t i = 0; i < nodes.size(); ++i) if (nodes[i].zone == a.zone) c.push_back(int(i));
            if (!c.empty()) { a.at_node = c[size_t(zrng.pick(int(c.size())))]; a.pos = nodes[size_t(a.at_node)].p; }
        }
    }
    // A site's people are there while a player is within reach of it (430 m from its edge; they
    // go when the last player is 560 m away - bodies are drawn to 150 m, so nobody sees either).
    // (2026-12-04: the brain's rule - npc/brain.h Kind::Site; the site has a slot there.)
    void wake_zones() {
        for (size_t z = 0; z < zones.size(); ++z) {
            Zone& zn = zones[z];
            const bool near_ = z < zone_slot.size() && brain.awake(zone_slot[z]);
            if (near_ == zn.awake) continue;
            zn.awake = near_;
            for (Agent& a : agents) {
                if (a.kind != Kind::Person || int(a.zone) != int(z) + 1) continue;
                if (near_) zone_start(a);
                else { release(a); a.tasks.clear(); a.route.clear(); a.act = 0; a.hidden = true; a.asleep = true; a.speed = a.walk_v = 0.0f; a.pose = Pose::Stand; }
            }
        }
    }
    void set_plan(Agent& a, std::vector<Task>& plan) {
        a.tasks.assign(plan.rbegin(), plan.rend());
    }
    bool hold_seat(Agent& a, const char* kind) {
        const int i = free_place(seats, kind);
        if (i < 0) return false;
        seats[size_t(i)].user = int(&a - agents.data()); a.seat = i; return true;
    }
    bool hold_spot(Agent& a, const char* kind) {
        const int i = free_place(spots, kind);
        if (i < 0) return false;
        spots[size_t(i)].user = int(&a - agents.data()); a.spot = i; return true;
    }
    // WHAT PEOPLE CARRY. Where a seat's sitter sets a thing down (npc.h item_place: the same rule the
    // renderer draws it by), and what somebody takes along from a place it stood at: a coffee from
    // the pavilion's kitchen, a bag or a coffee from the shop's till or shelves.
    glm::vec3 seat_place(int idx, glm::vec3 p, float yaw) const {
        if (idx < 0) return item_place(p, yaw, 3);
        const std::string& k = seats[size_t(idx)].kind;
        if (k == "desk") return item_place(p, yaw, 2, seats[size_t(idx)].aim);
        if (k == "booth" || k == "chair" || k == "picnic" || k == "stool" || k == "meet") return item_place(p, yaw, 1);
        return item_place(p, yaw, 3);
    }
    void fetched(Agent& a, const Task& t) {
        if (a.item || t.a < 0 || size_t(t.a) >= spots.size() || t.type != Stand) return;
        const std::string& k = spots[size_t(t.a)].kind;
        Rng& R = a.zone ? zrng : rng;
        if (k == "coffee" && (a.role == Desk || a.role == Floater || a.role == Visitor) && R.chance(0.8f)) a.item = uint8_t(Item::Cup);
        else if ((k == "pay" || k == "browse") && a.role == Traveller) { const float r = R.uni(); a.item = uint8_t(r < 0.55f ? Item::Bag : r < 0.75f ? Item::Cup : r < 0.85f ? Item::Box : Item::None); }
        else if (k == "browse" && a.role == Local && R.chance(0.35f)) a.item = uint8_t(Item::Cup);
    }
    // ONE COMMITTED STAY (step_person, Sit): at the end of a stay on `seat`, would this person's next
    // plan be to sit on it again? Then it stays (`more`: for how much longer) instead of getting up and
    // sitting straight down. The same chances think() / think_zone() give that choice - drawn from a hash of the
    // person and the step, not the world's generators, so the rest of the world's chances stay as they were.
    static constexpr float kResitGap = 30.0f;      // seconds: a seat got up from is not sat on again before
    bool stays_on(Agent& a, int seat, float& more) {
        if (seat != a.home_seat) return false;
        const uint32_t me = uint32_t(&a - agents.data()), at = uint32_t(steps);
        const float r = crowd::hash01(me * 7919u + 1u, at), r2 = crowd::hash01(me * 7919u + 2u, at);
        if (a.zone && (a.role == Desk || a.role == Pilot)) {
            const bool meeting = seats[size_t(seat)].kind == "meet" || seats[size_t(seat)].kind == "brief";
            if (r >= (meeting ? 0.86f : 0.66f)) return false;
            more = 50.0f + 140.0f * r2;
            return true;
        }
        if (!a.zone && a.role == Local) {
            if (r >= 0.45f) return false;
            more = 60.0f + 180.0f * r2;
            return true;
        }
        return false;
    }
    // What a person does next, once it has nothing to do.
    void think(Agent& a) {
        // (the seat it got up from a moment ago is not chosen again: held for the planning by itself)
        const int me = int(&a - agents.data());
        release(a);
        const int resit = (a.left_seat >= 0 && size_t(a.left_seat) < seats.size() && clock - a.left_at < kResitGap && seats[size_t(a.left_seat)].user < 0) ? a.left_seat : -1;
        if (resit >= 0) seats[size_t(resit)].user = me;
        think_plan(a);
        if (resit >= 0 && seats[size_t(resit)].user == me && a.seat != resit) seats[size_t(resit)].user = -1;
    }
    void think_plan(Agent& a) {
        std::vector<Task> plan;
        if (a.zone) { think_zone(a, plan); set_plan(a, plan); return; }      // (the pavilion's and the pad's people: THE ADDED SITES)
        switch (a.role) {
        default: break;
        case Cashier:
            if (hold_spot(a, "cashier")) plan_stay(a, plan, false, a.spot, rng.range(120.0f, 400.0f), Pose::Work);
            break;
        case Cook:
            if (hold_spot(a, "cook")) plan_stay(a, plan, false, a.spot, rng.range(15.0f, 45.0f), Pose::Work);
            break;
        case Server: {
            // to a table where somebody sits (or any), a word there, back behind the bar
            std::vector<int> busy;
            for (size_t i = 0; i < seats.size(); ++i) if (seats[i].user >= 0 && (seats[i].kind == "booth" || seats[i].kind == "chair" || seats[i].kind == "stool")) busy.push_back(int(i));
            if (!busy.empty() && rng.chance(0.7f)) {
                const Place& s = seats[size_t(busy[size_t(rng.pick(int(busy.size())))])];
                Task go; go.type = GoNode; go.a = s.node; plan.push_back(go);
                Task st; st.type = Stand; st.a = -1; st.p = nodes[size_t(s.node)].p; st.yaw = yaw_of(glm::vec2(s.p.x - nodes[size_t(s.node)].p.x, s.p.z - nodes[size_t(s.node)].p.z)); st.time = rng.range(4.0f, 9.0f); st.pose = Pose::Stand; plan.push_back(st);
            }
            if (hold_spot(a, "serve")) plan_stay(a, plan, false, a.spot, rng.range(8.0f, 22.0f), Pose::Work);
            break; }
        case Local: {
            const float r = rng.uni();
            if (r < 0.45f && a.home_seat >= 0 && seats[size_t(a.home_seat)].user < 0) {
                seats[size_t(a.home_seat)].user = int(&a - agents.data()); a.seat = a.home_seat;
                plan_stay(a, plan, true, a.seat, rng.range(60.0f, 240.0f), Pose::Sit);
            } else if (r < 0.70f && hold_spot(a, "browse")) {
                plan_stay(a, plan, false, a.spot, rng.range(10.0f, 28.0f), Pose::Stand);
            } else if (r < 0.85f && hold_seat(a, rng.chance(0.5f) ? "booth" : "stool")) {
                plan_stay(a, plan, true, a.seat, rng.range(90.0f, 260.0f), Pose::Sit);
            } else if (hold_seat(a, rng.chance(0.5f) ? "picnic" : "bench")) {
                plan_stay(a, plan, true, a.seat, rng.range(40.0f, 160.0f), Pose::Sit);
            } else {
                Task go; go.type = GoNode; go.a = rng.pick(home_nodes); plan.push_back(go);
                Task st; st.type = Stand; st.p = nodes[size_t(go.a)].p; st.yaw = rng.range(-kPi, kPi); st.time = rng.range(5.0f, 20.0f); plan.push_back(st);
            }
            break; }
        case Traveller: {
            // Its errand is done (or never began): back to the car.
            if (a.car < 0) break;
            const Agent& c = agents[size_t(a.car)];
            const int n = c.stop >= 0 ? stops[size_t(c.stop)].node : c.bay >= 0 ? bays[size_t(c.bay)].node : nearest_node(c.pos);
            Task go; go.type = GoNode; go.a = n; plan.push_back(go);
            if (a.item) {
                // (what it bought goes into the boot: behind the car, facing it)
                const glm::vec3 cf(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
                Task bt; bt.type = GoPoint; bt.p = c.pos - cf * 2.75f; plan.push_back(bt);
                Task pd; pd.type = DoAct; pd.a = int(Act::PutDown); pd.p = c.pos - cf * 2.15f + glm::vec3(0.0f, 0.72f, 0.0f); pd.yaw = c.yaw; plan.push_back(pd);
            }
            Task ap; ap.type = GoPoint; ap.p = c.pos + glm::vec3(std::cos(c.yaw), 0.0f, std::sin(c.yaw)) * -1.2f; plan.push_back(ap);
            { Task da; da.type = DoAct; da.a = int(Act::CarEnter); da.p = c.pos; da.yaw = c.yaw; plan.push_back(da); }
            Task en; en.type = EnterCar; plan.push_back(en);
            break; }
        }
        if (plan.empty()) { Task st; st.type = Stand; st.p = a.pos; st.yaw = a.yaw; st.time = rng.range(3.0f, 8.0f); plan.push_back(st); }
        // (how it stands there: a cashier is a cashier; who waits a while stands some way of his own)
        for (Task& t : plan) if (t.type == Stand) {
            if (t.pose == Pose::Work) t.style = a.role == Cashier ? 1 : 0;
            else if (t.time > 6.0f) t.style = uint8_t(rng.pick(5));
        }
        set_plan(a, plan);
    }
    // A traveller gets out: what it came for.
    void errand(Agent& a, bool at_pump, bool driver, int group_seat_kind) {
        std::vector<Task> plan;
        release(a);
        const Agent& c = agents[size_t(a.car)];
        { Task da; da.type = DoAct; da.a = int(Act::CarExit); da.p = c.pos; da.yaw = c.yaw; plan.push_back(da); }
        if (at_pump && driver) {
            // fill up, standing at the pump
            const Place& stp = stops[size_t(c.stop)];
            Task ap; ap.type = GoPoint; ap.p = nodes[size_t(stp.node)].p; plan.push_back(ap);
            Task st; st.type = Stand; st.p = ap.p; st.yaw = wrap_pi(c.yaw + kPi * 0.5f); st.time = rng.range(14.0f, 26.0f); st.pose = Pose::Work; st.style = 2; plan.push_back(st);
            if (rng.chance(0.75f)) {
                if (rng.chance(0.45f) && hold_spot(a, "browse")) { plan_stay(a, plan, false, a.spot, rng.range(8.0f, 20.0f), Pose::Stand); }
                const int pay = free_place(spots, "pay", false);
                if (pay >= 0) plan_stay(a, plan, false, pay, rng.range(5.0f, 10.0f), Pose::Stand);     // (not held: people queue on one spot)
            }
        } else {
            const char* kind = group_seat_kind == 0 ? "booth" : group_seat_kind == 1 ? "stool" : "picnic";
            if (rng.chance(0.85f) && hold_seat(a, kind)) plan_stay(a, plan, true, a.seat, rng.range(80.0f, 220.0f), Pose::Sit);
            else if (hold_spot(a, "browse")) plan_stay(a, plan, false, a.spot, rng.range(12.0f, 30.0f), Pose::Stand);
        }
        // (then think() sends it back to the car)
        if (plan.empty()) { Task st; st.type = Stand; st.p = a.pos; st.yaw = a.yaw; st.time = 2.0f; plan.push_back(st); }
        set_plan(a, plan);
    }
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
    float car_gap(const Agent& car, glm::vec2 p, glm::vec2& out) const {
        const glm::vec2 f(std::sin(car.yaw), -std::cos(car.yaw)), r(std::cos(car.yaw), std::sin(car.yaw));
        const glm::vec2 d(p.x - car.pos.x, p.y - car.pos.z);
        const float lx = glm::dot(d, r), lz = glm::dot(d, f);
        const float hw = std::max(kCarHalfW, kCarKind[car_kind(car.look)].half_w), hl = std::max(kCarHalfL, kCarKind[car_kind(car.look)].half_l);      // (its kind's outline, never smaller than it was)
        const float cx = std::clamp(lx, -hw, hw), cz = std::clamp(lz, -hl, hl);
        const glm::vec2 q(lx - cx, lz - cz);
        const float dist = glm::length(q);
        if (dist > 1e-4f) { out = r * (q.x / dist) + f * (q.y / dist); return dist; }
        // inside: out through the nearer side
        const float px = hw - std::abs(lx), pz = hl - std::abs(lz);
        if (px < pz) { out = r * (lx < 0.0f ? -1.0f : 1.0f); return -px; }
        out = f * (lz < 0.0f ? -1.0f : 1.0f); return -pz;
    }
    glm::vec2 steer_clear(const Agent& a, glm::vec2 want) const {
        const int me = int(&a - agents.data());
        const glm::vec2 p(a.pos.x, a.pos.z), mine_right(-want.y, want.x);
        glm::vec2 push(0.0f);
        for (size_t i = 0; i < agents.size(); ++i) {
            const Agent& o = agents[i];
            if (int(i) == me) continue;
            if (o.kind == Kind::Person) {
                if (o.hidden) continue;
                const glm::vec2 d(p.x - o.pos.x, p.y - o.pos.z);
                const float dist = glm::length(d), R = 1.25f;
                if (dist >= R || dist < 1e-3f) continue;
                const float w = (R - dist) / R;
                const glm::vec2 n = d / dist;
                push += n * (w * 1.3f);
                if (glm::dot(-n, want) > 0.2f) push += mine_right * (w * 1.1f);       // (ahead of me: round it, to my right)
            } else {
                if (int(i) == a.car) continue;
                if (std::abs(o.pos.x - p.x) > 5.5f || std::abs(o.pos.z - p.y) > 5.5f) continue;
                glm::vec2 n;
                const float gap = car_gap(o, p, n), R = 1.3f;
                if (gap >= R) continue;
                const float w = std::clamp((R - gap) / R, 0.0f, 1.0f);
                push += n * (w * 1.8f);
                glm::vec2 t(-n.y, n.x);                                             // (along its side: the way that goes on toward where I am going)
                if (glm::dot(t, want) < 0.0f) t = -t;
                if (glm::dot(-n, want) > 0.0f) push += t * (w * 1.6f);
            }
        }
        const glm::vec2 dir = want + push;
        const float l = glm::length(dir);
        return l > 1e-3f ? dir / l : want;
    }
    // After a step: outside every car, clear of everybody.
    void keep_apart(Agent& a) {
        const int me = int(&a - agents.data());
        // (several rounds: stepping clear of one body can be a step into the next - three in a doorway)
        for (int pass = 0; pass < 6; ++pass)
            for (size_t i = 0; i < agents.size(); ++i) {
                const Agent& o = agents[i];
                if (int(i) == me || o.gone > 0.0f) continue;
                glm::vec2 p(a.pos.x, a.pos.z);
                if (o.kind == Kind::Person) {
                    if (o.hidden) continue;
                    const glm::vec2 d(p.x - o.pos.x, p.y - o.pos.z);
                    const float dist = glm::length(d), R = o.pose == Pose::Sit ? 0.36f : 2.0f * kBody - 0.14f;
                    if (dist >= R) continue;
                    const glm::vec2 n = dist > 1e-3f ? d / dist : glm::vec2(std::cos(float(me)), std::sin(float(me)));
                    p += n * (R - dist);                               // (whoever moves steps back out, the whole way)
                } else {
                    if (int(i) == a.car) continue;
                    if (std::abs(o.pos.x - p.x) > 4.5f || std::abs(o.pos.z - p.y) > 4.5f) continue;
                    glm::vec2 n;
                    const float gap = car_gap(o, p, n);
                    if (gap >= kBody) continue;
                    p += n * (kBody - gap);
                }
                a.pos.x = p.x; a.pos.z = p.y;
            }
    }
    // (run > 0: it runs, at that many m/s - THE CROWD's flight)
    void walk_toward(Agent& a, glm::vec3 target, float dt, bool& arrived, float near_, float run = 0.0f) {
        dt = std::min(dt, 0.2f);               // (how it turns is written for short steps: somebody who rested and sets off within a second's step - THE BRAIN)
        const glm::vec2 d(target.x - a.pos.x, target.z - a.pos.z);
        const float dist = glm::length(d);
        const bool stop_there = near_ < 0.2f;
        if (dist <= near_) { arrived = true; a.stall_t = 0.0f; a.stall_d = 1e9f; if (stop_there) { a.walk_v = 0.0f; a.speed = 0.0f; } return; }
        arrived = false;
        // (A place it cannot get to - somebody stands on it, a car is parked over it: after four
        //  seconds without coming nearer, this is as near as it gets.)
        if (dist < a.stall_d - 0.03f) { a.stall_d = dist; a.stall_t = 0.0f; }
        else if ((a.stall_t += dt) > 4.0f) { arrived = true; a.stall_t = 0.0f; a.stall_d = 1e9f; a.walk_v = 0.0f; a.speed = 0.0f; return; }
        const glm::vec2 want = steer_clear(a, d / dist);
        const float err = wrap_pi(yaw_of(want) - a.yaw);
        a.yaw = wrap_pi(a.yaw + std::clamp(err * 5.0f, -3.0f, 3.0f) * dt);
        // (everybody has a pace of his own: npc.h kPace - the renderer plays the walk that goes with it)
        float v = (run > 0.0f ? run : kWalk * kPace[a.look % 8]) * std::clamp(1.0f - (std::abs(err) - 0.25f) / 1.1f, 0.10f, 1.0f);
        if (stop_there) v = std::min(v, 0.22f + dist * 1.7f);
        a.walk_v += std::clamp(v - a.walk_v, -3.0f * dt, (run > 0.0f ? 5.0f : 2.2f) * dt);
        // (the last steps: straight to the place - it need not circle it)
        const glm::vec2 dir = dist < 0.45f ? d / dist : glm::vec2(std::sin(a.yaw), -std::cos(a.yaw));
        const float stepd = std::min(a.walk_v * dt, dist);
        a.pos.x += dir.x * stepd; a.pos.z += dir.y * stepd;
        a.pos.y += (target.y - a.pos.y) * std::min(1.0f, stepd / std::max(dist, 1e-3f));
        keep_apart(a);
        a.speed = a.walk_v; a.pose = run > 0.0f && a.walk_v > 2.0f ? Pose::Run : Pose::Walk;
    }
    // Standing: round to `yaw`, eased. True once it faces that way.
    bool turn_to(Agent& a, float yaw, float dt) {
        const float err = wrap_pi(yaw - a.yaw);
        a.yaw = wrap_pi(a.yaw + std::clamp(err * 3.5f, -2.4f, 2.4f) * dt);
        return std::abs(err) < 0.12f;
    }
    // A soldier on the run: along the path at a steady pace, in two files, there and back.
    void step_runner(Agent& a, float dt) {
        if (run_len <= 1.0f) return;
        const float v = 3.4f;
        a.run_s += float(a.run_dir) * v * dt;
        if (a.run_s > run_len - 2.0f) { a.run_s = run_len - 2.0f; a.run_dir = -1; }
        if (a.run_s < 2.0f) { a.run_s = 2.0f; a.run_dir = 1; }
        glm::vec3 dir, d2;
        const glm::vec3 p = poly_at(run_path, a.run_s, dir);
        // (the way the path goes here: over four metres of it - a corner of the line is a bend to them)
        { const glm::vec3 pa = poly_at(run_path, std::max(a.run_s - 2.0f, 0.0f), d2), pb = poly_at(run_path, std::min(a.run_s + 2.0f, run_len), d2); if (glm::distance(pa, pb) > 0.5f) dir = glm::normalize(pb - pa); }
        const glm::vec2 f = glm::normalize(glm::vec2(dir.x, dir.z) + glm::vec2(1e-6f, 0.0f)) * float(a.run_dir);
        // (keeps to the right of its line, the way it is going)
        // (beside the line, on the right of the way it runs; turning back at an end it crosses over
        //  at a walk's pace sideways - it is not put on the other side)
        const glm::vec2 pd = glm::normalize(glm::vec2(dir.x, dir.z) + glm::vec2(1e-6f, 0.0f));
        const float lat_want = a.run_side * float(a.run_dir);
        a.run_lat += std::clamp(lat_want - a.run_lat, -1.2f * dt, 1.2f * dt);
        if (dt <= 0.0f) a.run_lat = lat_want;
        a.pos = p + glm::vec3(-pd.y, 0.0f, pd.x) * a.run_lat;
        const float want = yaw_of(f);
        a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(want - a.yaw), -3.0f * dt, 3.0f * dt));
        a.speed = v; a.pose = Pose::Run; a.style = 0;
    }
    void respawn(Agent& a) {
        // somebody new: a local, walking on to the site
        const uint8_t look = uint8_t(rng.pick(256));
        const Kind k = a.kind;
        const bool police = k == Kind::Car && a.cls == Police;      // (the road keeps its police)
        const bool speeder = k == Kind::Car && a.cls == Speeder;    // (... and its one who is far too fast)
        const bool was_bus = k == Kind::Car && a.bus;             // (a bus taken by a player: a new bus - bus_taken)
        a = Agent();
        a.kind = k; a.look = look;
        if (k == Kind::Person) a.look = dressed(look, Local);
        if (k == Kind::Person) {
            a.role = Local;
            if (home_nodes > 0) { const int nd = rng.pick(home_nodes); a.pos = nodes[size_t(nd)].p; a.at_node = nd; }
        } else {
            a.cs = Cruise; a.pose = Pose::Drive; a.dir = rng.chance(0.5f) ? 1 : -1;
            a.s = rng.range(0.0f, std::max(road.length, 1.0f)); make_driver(a, police ? int(Police) : speeder ? int(Speeder) : -1); a.speed = a.v_want;
            if (was_bus) { a.bus = true; a.look = car_look(kTruck, look); a.cls = Slow; a.v_want = 15.0f; a.accel = 1.1f; a.side = 2.0f; a.gap_t = 1.9f; a.patience = 1e9f; a.speed = 0.0f; }
            // (not on top of the site, nor of another car)
            bool placed = false;
            for (int tries = 0; tries < 8 && !placed; ++tries) {
                bool clear = !(site && std::abs(wrap_s(a.s - s_in + 0.5f * road.length) - 0.5f * road.length) < 400.0f);
                for (const Agent& o : agents) if (&o != &a && o.kind == Kind::Car && o.gone <= 0.0f && o.cs == Cruise && std::abs(wrap_s(o.s - a.s + 0.5f * road.length) - 0.5f * road.length) < 40.0f) clear = false;
                if (clear && space) {                    // (nor on anything of another system's, nor where a player can see it appear: npc/vehicle_space.h)
                    glm::vec3 p; glm::vec2 fw;
                    if (lane_at(a, a.s, p, fw)) clear = !space->seen(p, 400.0f) && space->free(vs_box(vs_key_of(a), p, yaw_of(fw), 3.2f, 1.1f), 20.0f);
                }
                if (clear) { placed = true; break; }
                a.s = rng.range(0.0f, std::max(road.length, 1.0f));
            }
            car_on_road(a);
            if (!placed && space) { a.gone = 3.0f; a.hidden = true; a.pos.y -= 20000.0f; a.rear.y -= 20000.0f; }      // (no free place out of sight now: a little later)
        }
    }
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
    glm::vec3 bus_point(const Agent& b, float right, float fwd, float up) const {
        const glm::vec3 f(std::sin(b.yaw), 0.0f, -std::cos(b.yaw)), r(std::cos(b.yaw), 0.0f, std::sin(b.yaw));
        return b.pos + r * right + f * fwd + glm::vec3(0.0f, up, 0.0f);
    }
    glm::vec3 bus_seat(const Agent& b, int k) const {          // (tools/bus/make_bus.py: six rows of 2 + 2)
        static const float kX[4] = { -0.85f, -0.40f, 0.40f, 0.85f };
        return bus_point(b, kX[k % 4], 2.2f - 0.8f * float(k / 4), 1.06f);
    }
    // where a rider stands in the aisle to sit down on seat k and gets up to: beside its row, on its side
    glm::vec3 bus_aisle(const Agent& b, int k) const { return bus_point(b, k % 4 < 2 ? -0.2f : 0.2f, 2.2f - 0.8f * float(k / 4), 0.62f); }
    glm::vec3 bus_door_out(const Agent& b) const { return bus_point(b, 1.85f, 2.65f, 0.0f); }
    glm::vec3 bus_door_in(const Agent& b) const { return bus_point(b, 0.55f, 2.65f, 0.62f); }
    int bus_stop_of(int place, int dir) const { return place * 2 + (dir > 0 ? 0 : 1); }
    // the stop at `place` whose bus has the short way to the place `other` (2026-12-03: any number of places -
    // a rider goes from where he is to one of the others, cm_to; there were two, and "the other" was 1 - place)
    int bus_places() const { return int(bus_stops.size() / 2); }
    int bus_stop_to_leave(int place, int other) const {
        float best = 1e18f; int at = bus_stop_of(place, 1);
        for (int dir : { 1, -1 }) {
            const float d = wrap_s((bus_stops[size_t(bus_stop_of(other, dir))].s - bus_stops[size_t(bus_stop_of(place, dir))].s) * float(dir));
            if (d < best) { best = d; at = bus_stop_of(place, dir); }
        }
        return at;
    }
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
    void bus_taken(Agent& c) {
        const int me = int(&c - agents.data());
        for (Agent& a : agents) {
            if (a.role != Commuter || a.cm_bus != me || a.gone > 0.0f) continue;
            if (a.cm_state != 1) {
                const glm::vec3 d = bus_door_out(c);
                a.pos = glm::vec3(d.x, ground_h ? ground_h(d.x, d.z) : c.pos.y, d.z);
                a.act = uint8_t(Act::None); a.act_t = 0.0f; a.pose = Pose::Stand; a.hidden = false;
            }
            const bool at_stop = c.bus_at >= 0 && a.cm_state != 1;
            if (at_stop) a.cm_place = bus_stops[size_t(c.bus_at)].place;
            a.cm_bus = -1; a.cm_seat = -1; a.cm_leg = 0;
            if (at_stop) { a.cm_state = 3; commuter_plan(a); } else a.cm_state = 5;
        }
        c.bus_seats = 0u; c.bus_last = c.bus_at; c.bus_at = -1; c.bus_wait = 0.0f; c.bus_dwell = 0.0f;
    }
    void bus_depart(Agent& c) {
        const int me = int(&c - agents.data());
        for (Agent& a : agents) {
            if (!bus_holder(a, me)) continue;
            if (a.cm_state == 1) {                                  // (not at the door yet: he stays, and waits for the next)
                c.bus_seats &= ~(1u << a.cm_seat); a.cm_bus = -1; a.cm_seat = -1; a.cm_state = 5; ++n_bus_left_behind;
            } else if (a.cm_state == 7) {                           // (on the step: in, and in his seat)
                a.cm_leg = 0; a.cm_state = 2; a.cm_t = 0.0f; a.act = uint8_t(Act::None); a.act_t = 0.0f;
                a.pos = bus_seat(c, a.cm_seat); a.yaw = c.yaw; a.pose = Pose::Sit;
            } else {                                                // (on his way out: out, by the door)
                const glm::vec3 d = bus_door_out(c);
                a.pos = glm::vec3(d.x, ground_h ? ground_h(d.x, d.z) : c.pos.y, d.z);
                a.act = uint8_t(Act::None); a.act_t = 0.0f; a.pose = Pose::Stand;
                c.bus_seats &= ~(1u << a.cm_seat);
                a.cm_place = bus_stops[size_t(c.bus_at >= 0 ? c.bus_at : a.cm_stop)].place;
                a.cm_bus = -1; a.cm_seat = -1; a.cm_leg = 0; a.cm_state = 3;
                commuter_plan(a);
            }
        }
        c.bus_last = c.bus_at; c.bus_at = -1; c.bus_wait = 0.0f; c.bus_dwell = 0.0f;
    }
    float bus_speed(Agent& c, float v, float dt, float& lat_want) {
        if (bus_stops.empty()) return v;
        const int me = int(&c - agents.data());
        if (c.bus_wait > 0.0f) {
            c.bus_wait -= dt; c.bus_dwell += dt;
            if (c.bus_wait <= 0.0f && c.bus_dwell < kBusDwellMax)
                for (const Agent& o : agents) if (bus_holder(o, me)) { c.bus_wait = 1.0f; break; }
            // (in a BAY it stands out of the lane: before it pulls out it lets by whoever comes up the lane behind it -
            //  within three seconds' drive - or is alongside; not for ever: twenty seconds over its longest stay)
            const float bay = c.bus_at >= 0 ? bus_stops[size_t(c.bus_at)].bay : 0.0f;
            if (c.bus_wait <= 0.0f && bay > 0.0f && c.bus_dwell < kBusDwellMax + 20.0f)
                for (const Agent& o : agents) {
                    if (&o == &c || o.kind != Kind::Car || o.gone > 0.0f || o.dir != c.dir || (o.cs != Cruise && o.cs != Approach) || o.lat > c.lat - 1.5f) continue;
                    const float back = wrap_s((c.s - o.s) * float(c.dir));
                    if (back < 14.0f + 3.0f * std::max(o.speed, 0.0f) || back > road.length - 14.0f) { c.bus_wait = 0.5f; break; }
                }
            if (c.bus_wait <= 0.0f) bus_depart(c);
            lat_want = kLane + 1.0f + bay;
            c.bus_held = 0.0f;
            return 0.0f;
        }
        float to = 1e18f; int next = -1;
        for (size_t i = 0; i < bus_stops.size(); ++i) {
            if (bus_stops[i].dir != c.dir || int(i) == c.bus_last) continue;
            float d = wrap_s((bus_stops[i].s - c.s) * float(c.dir));
            if (d > road.length - 12.0f) d = 0.0f;                  // (a little past it: here will do)
            if (d < to) { to = d; next = int(i); }
        }
        // (how long it has stood where it would drive: short of its stop, or anywhere)
        c.bus_held = std::abs(c.speed) < 0.3f && v < 0.5f ? c.bus_held + dt : 0.0f;
        if (next >= 0 && (to < 1.5f || (to < 40.0f && c.bus_held > kBusHeldStop)) && std::abs(c.speed) < 0.8f) {
            c.bus_wait = kBusDwell; c.bus_dwell = 0.0f; c.bus_at = next; c.bus_held = 0.0f;
            lat_want = kLane + 1.0f + bus_stops[size_t(next)].bay;
            return 0.0f;
        }
        // (2026-12-01, "no ghosting. Never.": it no longer drives on THROUGH what holds it. Stood kBusStuck s with
        //  nobody near, it is put on along its lane past the hold-up, where there is room and nobody can see; in
        //  sight it waits - the traffic's own rules and the guard (npc/vehicle_space.h) clear the way)
        if (c.bus_held > kBusStuck && !watched(c.pos, 250.0f)) {
            for (float d = 20.0f; d < 600.0f; d += 10.0f) {
                glm::vec3 p; glm::vec2 fw;
                if (!lane_at(c, c.s + d * float(c.dir), p, fw)) break;
                if (watched(p, 250.0f)) continue;
                bool room = true;
                if (space) room = space->free(vs_box(vs_key_of(c), p, yaw_of(fw), kCarKind[car_kind(c.look)].half_l, kCarKind[car_kind(c.look)].half_w), 1.5f);
                else for (const Agent& o : agents) if (&o != &c && o.kind == Kind::Car && o.gone <= 0.0f && glm::distance(o.pos, p) < 14.0f) room = false;
                if (!room) continue;
                c.s = wrap_s(c.s + d * float(c.dir)); car_on_road(c);
                c.lat = c.lat_cmd = kLane; c.speed = 0.0f; c.ov = 0; c.bus_held = 0.0f; ++n_bus_pushed;
                vs_publish(c);
                break;
            }
        }
        if (next < 0) return v;
        lat_want = kLane + 1.0f * (1.0f - std::clamp((to - 15.0f) / 50.0f, 0.0f, 1.0f));      // (in to the kerb)
        // (a bay: across into it as its taper begins - 24 m before the stop, the bus's nose 6 m ahead of its middle -,
        //  asked all the way in 12 m out: it steers at a point ahead of it and is slow by then, the last metres add little)
        if (const float bay = bus_stops[size_t(next)].bay; bay > 0.0f) lat_want = kLane + (1.0f + bay) * (1.0f - std::clamp((to - 12.0f) / 26.0f, 0.0f, 1.0f));
        return std::min(v, std::sqrt(2.0f * 1.1f * std::max(to - 0.6f, 0.0f)) + 0.35f);
    }
    // on foot over the open ground, straight to `to` (x, z)
    bool walk_ground(Agent& a, glm::vec3 to, float dt, float v = 1.3f) {
        glm::vec2 p(a.pos.x, a.pos.z);
        const glm::vec2 d = glm::vec2(to.x, to.z) - p;
        const float dl = glm::length(d);
        if (dl < 0.25f) { a.speed = 0.0f; a.walk_v = 0.0f; a.pose = Pose::Stand; return true; }
        a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(yaw_of(d / dl) - a.yaw), -3.5f * dt, 3.5f * dt));
        a.walk_v += std::clamp(std::min(v, 0.4f + dl * 1.5f) - a.walk_v, -3.0f * dt, 2.2f * dt);
        p += glm::vec2(std::sin(a.yaw), -std::cos(a.yaw)) * (a.walk_v * dt);
        a.pos = glm::vec3(p.x, stop_floor(p, ground_h ? ground_h(p.x, p.y) : to.y), p.y);
        a.speed = a.walk_v; a.pose = Pose::Walk; a.style = 0;
        return false;
    }
    // On a bus stop's paved strip (make_bus.py stop(): 9 m along the kerb, 3.4 m deep, its top
    // 0.14 m above the ground at the kerb's middle) the feet are on the strip, not the ground under it.
    float stop_floor(glm::vec2 p, float h) const {
        for (const BusStop& st : bus_stops) {
            const glm::vec2 q = p - glm::vec2(st.kerb.x, st.kerb.z);
            const float along = glm::dot(q, st.fwd), back = glm::dot(q, glm::vec2(-st.fwd.y, st.fwd.x));
            if (std::abs(along) < 4.5f && back > -0.1f && back < 3.4f) h = std::max(h, st.kerb.y + 0.14f);
        }
        return h;
    }
    // a step or two inside the standing bus: straight to `to` (its height too - the step up)
    bool walk_in_bus(Agent& a, glm::vec3 to, float dt) {
        const glm::vec3 d = to - a.pos;
        const float dl = glm::length(d);
        if (dl < 0.08f) { a.pos = to; a.speed = 0.0f; return true; }
        const float st = std::min(0.85f * dt, dl);
        a.pos += d / dl * st;
        if (glm::length(glm::vec2(d.x, d.z)) > 0.05f) a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(yaw_of(glm::vec2(d.x, d.z)) - a.yaw), -4.0f * dt, 4.0f * dt));
        a.speed = 0.85f; a.pose = Pose::Walk; a.style = 0;
        return false;
    }
    void commuter_plan(Agent& a) {          // (he has arrived at cm_place: where his work is there, and where he waits afterwards)
        if (bus_places() > 2) { a.cm_to = int(hrng.pick(uint32_t(bus_places() - 1))); if (a.cm_to >= a.cm_place) ++a.cm_to; } else a.cm_to = 1 - a.cm_place;
        const int st = bus_stop_to_leave(a.cm_place, a.cm_to);
        const BusStop& ns = bus_stops[size_t(st)];
        const float ang = hrng.range(0.0f, 2.0f * kPi), rr = hrng.range(1.0f, 7.0f);
        a.cm_work = ns.dest + glm::vec3(std::cos(ang) * rr, 0.0f, std::sin(ang) * rr);
        a.cm_stop = st;
        // Where he waits: on the stop's paved strip (tools/bus/make_bus.py stop(): its top 0.14 m
        // above the ground at the kerb's middle - he stood sunk in it at the ground's height), in
        // front of the shelter or under its roof clear of the bench, the glass ends at 2 m either
        // side, the bin and the sign post (both 2.9 .. 3.2 m along).
        // (not in another's body: a few tries for a spot 0.75 m from those who wait there already)
        for (int k = 0; k < 12; ++k) {
            const float back = hrng.range(0.5f, 2.1f), along = hrng.range(-1.0f, 1.0f) * (back > 1.35f ? 1.75f : 2.6f);
            a.cm_spot = ns.kerb + glm::vec3(ns.fwd.x, 0.0f, ns.fwd.y) * along + glm::vec3(-ns.fwd.y, 0.0f, ns.fwd.x) * back;
            bool clear = true;
            for (const Agent& o : agents)
                if (&o != &a && o.role == Commuter && o.cm_stop == st && glm::distance(glm::vec2(o.cm_spot.x, o.cm_spot.z), glm::vec2(a.cm_spot.x, a.cm_spot.z)) < 0.75f) { clear = false; break; }
            if (clear) break;
        }
        a.cm_spot.y = stop_floor(glm::vec2(a.cm_spot.x, a.cm_spot.z), ground_h ? ground_h(a.cm_spot.x, a.cm_spot.z) : ns.kerb.y);
    }
    void step_commuter(Agent& a, float dt) {
        if (bus_stops.size() < 4) { a.hidden = true; return; }
        const int me = int(&a - agents.data());
        if (a.gone > 0.0f) {                                    // (shot: after a while somebody new waits at that stop)
            a.gone -= dt;
            if (a.gone <= 0.0f) { if (a.cm_bus >= 0 && a.cm_seat >= 0) agents[size_t(a.cm_bus)].bus_seats &= ~(1u << a.cm_seat); a.cm_bus = -1; a.cm_seat = -1; a.look = dressed(uint8_t(hrng.pick(256)), Commuter); a.cm_state = 0; a.pos = a.cm_spot; a.hidden = false; a.act = uint8_t(Act::None); }
            return;
        }
        const BusStop& st = bus_stops[size_t(a.cm_stop)];
        switch (a.cm_state) {
        case 0: {       // waiting: looking up the road the bus comes down
            a.pose = Pose::Stand; a.speed = 0.0f; a.walk_v = 0.0f; a.style = 0;
            a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(yaw_of(-st.fwd + glm::vec2(-st.fwd.y, st.fwd.x) * -0.5f) - a.yaw), -2.0f * dt, 2.0f * dt));
            for (size_t b = 0; b < agents.size(); ++b) {
                Agent& bus = agents[b];
                if (!bus.bus || bus.bus_at != a.cm_stop || bus.bus_wait < 4.0f || bus.bus_dwell > kBusDwellMax - 12.0f || bus.gone > 0.0f) continue;      // (not when it is about to go)
                for (int k = 0; k < kBusSeats; ++k) {
                    if (k % 4 >= 2 && k / 4 == 0) continue;                 // (the door's place has no seats)
                    if (bus.bus_seats & (1u << k)) continue;
                    bus.bus_seats |= 1u << k; a.cm_bus = int(b); a.cm_seat = k; a.cm_state = 1; a.cm_t = 0.9f * float(me % 7);
                    break;
                }
                break;
            }
            break; }
        case 1: {       // to the door (each a moment after the last)
            Agent& bus = agents[size_t(a.cm_bus)];
            if (!bus.bus || bus.bus_at != a.cm_stop) { bus.bus_seats &= ~(1u << a.cm_seat); a.cm_state = 5; a.cm_bus = -1; break; }      // (it left without him)
            { a.ped = true; a.ped_at = a.pos; }
            if (a.cm_t > 0.0f) { a.cm_t -= dt; break; }
            // (at the door is within 0.9 m of it: several make for the same point there and keep_apart
            //  holds them a body's width from each other - "within 0.25 m" left some circling it for
            //  good, and the bus waited for them, and the buses behind it)
            {
                const glm::vec3 door = bus_door_out(bus);
                if (glm::distance(glm::vec2(a.pos.x, a.pos.z), glm::vec2(door.x, door.z)) < 0.9f || walk_ground(a, door, dt)) { a.cm_state = 7; a.cm_leg = 0; }
            }
            break; }
        case 7: {       // up the step and in, along the aisle to his row, then down on the seat
            Agent& bus = agents[size_t(a.cm_bus)];
            const glm::vec3 row = bus_aisle(bus, a.cm_seat);
            if (a.cm_leg == 0) { if (walk_in_bus(a, bus_door_in(bus), dt)) a.cm_leg = 1; }
            else if (a.cm_leg == 1) { if (walk_in_bus(a, row, dt)) { a.cm_leg = 0; a.cm_state = 2; a.cm_t = 0.0f; a.act = uint8_t(Act::SitDown); a.act_t = 0.0f; a.pos = bus_aisle(bus, a.cm_seat); a.aim = bus_seat(bus, a.cm_seat); a.yaw = bus.yaw; a.pose = Pose::Stand; } }
            break; }
        case 2: {       // riding: in his seat, carried
            Agent& bus = agents[size_t(a.cm_bus)];
            a.yaw = bus.yaw; a.style = 0; a.speed = 0.0f; a.walk_v = 0.0f;
            // (sitting down as at the station - 2026-12-02: the act was played with the body already ON the seat in the
            //  seat pose and View::aim stale, so the renderer showed the seat pose at once - the body put 0.4 - 0.85 m
            //  sideways into the seat in one frame - and warped the clip to wherever aim pointed: standing in the aisle
            //  beside the row, the seat aimed at, then on it)
            if (a.act == uint8_t(Act::SitDown)) {
                a.pos = bus_aisle(bus, a.cm_seat); a.aim = bus_seat(bus, a.cm_seat); a.pose = Pose::Stand;
                a.act_t += dt;
                if (a.act_t >= kActTime[int(Act::SitDown)]) { a.act = uint8_t(Act::None); a.act_t = 0.0f; a.pose = Pose::Sit; a.pos = a.aim; }
                break;
            }
            a.pos = bus_seat(bus, a.cm_seat); a.pose = Pose::Sit;
            if (bus.bus_at >= 0 && bus_stops[size_t(bus.bus_at)].place == a.cm_to) {
                a.cm_t += dt;
                if (a.cm_t > 0.6f + 1.1f * float(a.cm_seat / 4)) { a.cm_state = 6; a.cm_leg = 0; a.act = uint8_t(Act::StandUp); a.act_t = 0.0f; a.aim = a.pos; a.pos = bus_aisle(bus, a.cm_seat); a.pose = Pose::Stand; }       // (the front rows first)
            } else a.cm_t = 0.0f;
            break; }
        case 6: {       // up from the seat, along the aisle, down the step and out
            Agent& bus = agents[size_t(a.cm_bus)];
            if (a.act == uint8_t(Act::StandUp)) {
                a.pos = bus_aisle(bus, a.cm_seat); a.aim = bus_seat(bus, a.cm_seat); a.yaw = bus.yaw; a.pose = Pose::Stand;
                a.act_t += dt;
                if (a.act_t >= kActTime[int(Act::StandUp)]) { a.act = uint8_t(Act::None); a.act_t = 0.0f; }
                break;
            }
            if (a.cm_leg == 0) { if (walk_in_bus(a, bus_door_in(bus), dt)) a.cm_leg = 1; }
            else if (walk_in_bus(a, bus_door_out(bus) + glm::vec3(0.0f, (ground_h ? ground_h(bus_door_out(bus).x, bus_door_out(bus).z) : bus.pos.y) - bus.pos.y, 0.0f), dt)) {
                bus.bus_seats &= ~(1u << a.cm_seat);
                a.cm_place = bus_stops[size_t(bus.bus_at >= 0 ? bus.bus_at : a.cm_stop)].place;
                a.cm_bus = -1; a.cm_seat = -1; a.cm_leg = 0; a.cm_state = 3;
                commuter_plan(a);
            }
            break; }
        case 3:         // to his work at this end
            { a.ped = true; a.ped_at = a.pos; }
            if (walk_ground(a, a.cm_work, dt)) { a.cm_state = 4; a.cm_t = hrng.range(50.0f, 140.0f); a.style = (me & 1) ? 6 : 0; }
            break;
        case 4:         // at work
            a.pose = Pose::Stand; a.speed = 0.0f; a.cm_t -= dt;
            if (a.cm_t <= 0.0f) { a.cm_state = 5; a.style = 0; }
            break;
        default:        // to the stop for the way back
            { a.ped = true; a.ped_at = a.pos; }
            if (walk_ground(a, a.cm_spot, dt)) a.cm_state = 0;
            break;
        }
    }
    void step_hiker(Agent& a, float dt) {

        if (a.gone > 0.0f) { a.gone -= dt; if (a.gone <= 0.0f) { a.hk_on = false; a.look = dressed(uint8_t(hrng.pick(256)), Hiker); } return; }
        if (!ground_h || eyes.empty()) { a.hidden = true; a.hk_on = false; return; }
        auto ok = [&](float x, float z) { return !ground_ok || ground_ok(x, z); };
        float dn = 1e9f;
        for (const glm::vec3& e : eyes) dn = std::min(dn, glm::distance(glm::vec2(e.x, e.z), glm::vec2(a.pos.x, a.pos.z)));
        if (!a.hk_on || dn > 460.0f) {
            a.hidden = true; a.hk_on = false; a.speed = 0.0f; a.walk_v = 0.0f; a.pose = Pose::Stand;
            a.hk_wait -= dt;
            if (a.hk_wait > 0.0f) return;
            a.hk_wait = 1.5f;                      // (one try now and then: no searching every step)
            const glm::vec3& e = eyes[size_t(hrng.pick(int(eyes.size())))];
            const float ang = hrng.range(0.0f, 2.0f * kPi), r = hrng.range(110.0f, 280.0f);
            const float x = e.x + std::cos(ang) * r, z = e.z + std::sin(ang) * r;
            if (!ok(x, z)) return;
            // (its first way leads past the player, within a hundred metres: a hiker is somebody one meets)
            const float pa = hrng.range(0.0f, 2.0f * kPi), pr = hrng.range(15.0f, 100.0f);
            a.pos = glm::vec3(x, ground_h(x, z), z);
            a.hk_goal = glm::vec2(e.x + std::cos(pa) * pr, e.z + std::sin(pa) * pr);
            a.yaw = yaw_of(a.hk_goal - glm::vec2(x, z));
            a.hk_on = true; a.hidden = false; a.hk_wait = 0.0f; a.style = 0; a.item = 0;
            return;
        }
        if (a.hk_wait > 0.0f) {                    // (a rest: standing, looking round)
            a.hk_wait -= dt; a.pose = Pose::Stand; a.speed = 0.0f; a.walk_v = 0.0f;
            a.pos.y = ground_h(a.pos.x, a.pos.z);
            return;
        }
        glm::vec2 p(a.pos.x, a.pos.z);
        const glm::vec2 to = a.hk_goal - p;
        const float dl = glm::length(to);
        if (dl < 4.0f) {
            const float ga = hrng.range(0.0f, 2.0f * kPi);
            a.hk_goal = p + glm::vec2(std::cos(ga), std::sin(ga)) * hrng.range(250.0f, 700.0f);
            a.hk_wait = hrng.range(4.0f, 14.0f);
            return;
        }
        const glm::vec2 want = to / dl;
        // (the way ahead barred: the nearest heading to either side that is not, up to 1.5 rad off)
        glm::vec2 d = want; bool found = false;
        for (int k = 0; k < 7 && !found; ++k) {
            const float t = k == 0 ? 0.0f : 0.5f * float((k + 1) / 2) * ((k & 1) ? 1.0f : -1.0f);
            const glm::vec2 c(want.x * std::cos(t) - want.y * std::sin(t), want.x * std::sin(t) + want.y * std::cos(t));
            if (ok(p.x + c.x * 2.5f, p.y + c.y * 2.5f) && ok(p.x + c.x * 7.0f, p.y + c.y * 7.0f)) { d = c; found = true; }
        }
        if (!found) { a.hk_goal = p - want * hrng.range(200.0f, 500.0f); a.hk_wait = 2.0f; return; }      // (a dead end: back the way it came)
        a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(yaw_of(d) - a.yaw), -2.5f * dt, 2.5f * dt));
        const float v = 1.25f * (0.9f + 0.2f * float(a.look & 7u) / 7.0f);
        a.walk_v += std::clamp(v - a.walk_v, -3.0f * dt, 2.2f * dt);
        p += glm::vec2(std::sin(a.yaw), -std::cos(a.yaw)) * (a.walk_v * dt);
        a.pos = glm::vec3(p.x, ground_h(p.x, p.y), p.y);
        a.speed = a.walk_v; a.pose = Pose::Walk; a.style = 0;
        if (hrng.chance(dt / 90.0f)) a.hk_wait = hrng.range(5.0f, 18.0f);
    }
    void step_person(Agent& a, float dt) {
        if (a.asleep) return;                  // (of an added site nobody is near: not there)
        if (a.aside > 0.0f) {                  // (STEPPING ASIDE for a car that waits: off its way, a moment there, then on with what it did)
            a.aside -= dt;
            if (a.aside_go > 0.0f && a.act == 0 && a.pose != Pose::Sit) {
                const float d = std::min(1.3f * dt, a.aside_go);
                a.pos.x += a.aside_dir.x * d; a.pos.z += a.aside_dir.y * d; a.aside_go -= d;
                a.yaw = yaw_of(a.aside_dir); a.pose = Pose::Walk; a.speed = 1.3f; a.walk_v = 1.3f;
                return;
            }
            if (a.pose == Pose::Walk) { a.pose = Pose::Stand; a.speed = 0.0f; a.walk_v = 0.0f; }
            if (a.aside > 0.0f) return;
        }
        if (a.role == Officer) { step_officer(a, dt); return; }      // (THE POLICE ON A CALL)
        if (crowd_step(a, dt)) return;         // (THE CROWD has it: running, hiding, looking, standing round a body)
        if (a.role == Hiker) { step_hiker(a, dt); return; }
        if (a.role == Commuter) { step_commuter(a, dt); return; }
        if (a.zone && a.gone > 0.0f) {         // (shot: after a while somebody new is at that place)
            a.gone -= dt;
            if (a.gone <= 0.0f) { a.look = dressed(uint8_t(zrng.pick(256)), a.role); a.pos.y += 20000.0f; zone_start(a); }
            return;
        }
        if (a.gone > 0.0f) { a.gone -= dt; if (a.gone <= 0.0f) respawn(a); return; }
        if (a.leave > 0.0f) {                  // (put out of a car out on the road - put_out: there is nowhere to walk to)
            a.leave -= dt; a.pose = Pose::Stand; a.speed = 0.0f;
            if (a.leave <= 0.0f) { a.hidden = true; a.gone = 45.0f; a.pos.y -= 20000.0f; }
            return;
        }
        if (a.role == Runner) { step_runner(a, dt); return; }
        if (a.hidden) { if (a.car >= 0) { a.pos = agents[size_t(a.car)].pos; a.yaw = agents[size_t(a.car)].yaw; } return; }
        if (a.tasks.empty()) think(a);
        if (a.tasks.empty()) return;
        Task& t = a.tasks.back();
        switch (t.type) {
        case GoNode: {
            if (a.route.empty()) {
                if (a.at_node < 0) a.at_node = nearest_node(a.pos);
                if (a.at_node == t.a || t.a < 0) { a.tasks.pop_back(); break; }
                a.route = route(a.at_node, t.a);
                if (a.route.empty()) { a.tasks.pop_back(); break; }      // (no way there: give it up)
                // (not standing on the graph: first to the node it is nearest)
                if (glm::distance(a.pos, nodes[size_t(a.at_node)].p) > 0.5f) a.route.push_back(a.at_node);
            }
            bool arrived = false;
            walk_toward(a, nodes[size_t(a.route.back())].p, dt, arrived, 0.4f);
            if (arrived) { a.at_node = a.route.back(); a.route.pop_back(); if (a.route.empty()) a.tasks.pop_back(); }
            break; }
        case GoPoint: {
            bool arrived = false;
            walk_toward(a, t.p, dt, arrived, 0.1f);
            if (arrived) a.tasks.pop_back();
            break; }
        case Sit: {
            // Sitting down: round to the way the seat faces, then the act of sitting down (the
            // renderer plays it: it stands where it stood and the body goes back and down on
            // to the seat), then it sits. Getting up: the act of standing up, back at the place
            // it sat down from.
            if (a.pose != Pose::Sit && a.act != uint8_t(Act::StandUp) && a.act != uint8_t(Act::PickUp)) {
                a.walk_v = 0.0f; a.speed = 0.0f; a.pose = Pose::Stand;
                if (a.act == 0 || a.act == uint8_t(Act::PutDown)) {
                    if (a.act == 0 && !turn_to(a, t.yaw, dt)) break;
                    // (what it carries first goes on the table, the desk or the bench beside it)
                    if (a.act == 0 && a.item) { a.act = uint8_t(Act::PutDown); a.act_t = 0.0f; a.aim = seat_place(t.a, t.p, t.yaw); }
                    if (a.act == uint8_t(Act::PutDown)) {
                        a.yaw = t.yaw; a.act_t += dt;
                        if (a.act_t < kActTime[int(Act::PutDown)]) break;
                        a.placed = a.item; a.item = 0;
                    }
                    a.act = uint8_t(Act::SitDown); a.act_t = 0.0f; a.from = a.pos; a.aim = t.p;
                }
                a.yaw = t.yaw;
                a.act_t += dt;
                if (a.act_t < kActTime[int(Act::SitDown)]) break;
                a.act = 0; a.act_t = 0.0f;
                a.pose = Pose::Sit; a.pos = t.p;
            }
            // (how it sits: at the bar on a stool; at a table eating or talking; plain on a bench)
            if (a.pose == Pose::Sit && t.a >= 0) {
                const std::string& k = seats[size_t(t.a)].kind;
                a.style = k == "stool" ? 1 : (k == "booth" || k == "chair" || k == "picnic") ? uint8_t(2 + ((a.look >> 3) & 1)) : k == "desk" ? 4 : k == "meet" ? 3 : 0;
                // (at a desk: where its keyboard is - the renderer puts the hands there)
                if (a.act == 0 && seats[size_t(t.a)].has_aim) a.aim = seats[size_t(t.a)].aim;
            }
            if (a.act == uint8_t(Act::PickUp)) {                   // (up, and what it set down taken again)
                a.pose = Pose::Stand; a.pos = a.from; a.yaw = t.yaw; a.speed = 0.0f;
                a.act_t += dt;
                if (a.act_t < kActTime[int(Act::PickUp)]) break;
                a.act = 0; a.act_t = 0.0f; a.item = a.placed; a.placed = 0;
                if (a.seat >= 0 && seats[size_t(a.seat)].user == int(&a - agents.data())) seats[size_t(a.seat)].user = -1;
                a.seat = -1;
                a.tasks.pop_back();
                if (a.tasks.empty()) release(a);
                break;
            }
            if (a.act == uint8_t(Act::StandUp)) {
                a.pose = Pose::Stand; a.pos = a.from; a.yaw = t.yaw; a.speed = 0.0f;
                a.act_t += dt;
                if (a.act_t < kActTime[int(Act::StandUp)]) break;
                a.act = 0; a.act_t = 0.0f;
                if (a.placed && (a.zone ? zrng : rng).chance(0.75f)) { a.act = uint8_t(Act::PickUp); a.act_t = 0.0f; a.aim = seat_place(t.a, t.p, t.yaw); break; }
                a.placed = 0;
                if (a.seat >= 0 && seats[size_t(a.seat)].user == int(&a - agents.data())) seats[size_t(a.seat)].user = -1;
                a.seat = -1;
                a.tasks.pop_back();
                if (a.tasks.empty()) release(a);
                break;
            }
            a.pos = t.p; a.yaw = t.yaw; a.speed = 0.0f;
            t.time -= dt;
            // ONE COMMITTED STAY (2026-12-02, the owner: "somebody sitting down twice"). What comes next is
            // decided BEFORE getting up: somebody whose next choice would be this same seat again (a local's
            // own seat, a desk worker's desk) stays on it - before, half of all sit-downs at the station and
            // the pavilion were somebody who had just got up sitting straight down again on the same seat
            // (tests/test_npc.cpp "[transitions]"). Who does get up does not sit on it again for kResitGap.
            if (t.time <= 0.0f && a.tasks.size() == 1 && t.a >= 0) {
                float more = 0.0f;
                if (stays_on(a, t.a, more)) t.time = more;
            }
            if (t.time <= 0.0f) {
                a.left_seat = t.a; a.left_at = clock;
                // (where it gets up to: where it sat down from - or, if it began the world seated, in front of the seat)
                if (t.a >= 0 && glm::distance(a.from, t.p) > 1.6f) {
                    const glm::vec3 np = nodes[size_t(std::max(seats[size_t(t.a)].node, 0))].p;
                    a.from = seat_stand_point(t.a); a.from.y = np.y;
                }
                if (t.a >= 0) a.at_node = seats[size_t(t.a)].node;
                a.act = uint8_t(Act::StandUp); a.act_t = 0.0f; a.aim = t.p;
                // (on its feet at the place it gets up to in the SAME step, as every act has it - 2026-12-02: for one step
                //  the view said "seated, getting up", which the renderer showed as the bare seat pose between the seat's
                //  clip and the getting-up clip: the body dropped into the seat and back, hips at 13 - 32 m/s)
                a.pose = Pose::Stand; a.pos = a.from; a.yaw = t.yaw;
            }
            break; }
        case DoAct: {
            // (getting out of a car, or into one: it stands by the door meanwhile)
            if (a.act != uint8_t(t.a)) { a.act = uint8_t(t.a); a.act_t = 0.0f; a.aim = t.p; }
            a.pose = Pose::Stand; a.walk_v = 0.0f; a.speed = 0.0f; a.yaw = t.yaw;
            a.act_t += dt;
            if (a.act_t >= kActTime[t.a]) { if (t.a == int(Act::PutDown)) a.item = 0; a.act = 0; a.act_t = 0.0f; a.tasks.pop_back(); }
            break; }
        case Stand: {
            // WHAT PEOPLE CARRY (npc.h Item): somebody busy at a machine sets the toolbox down
            // beside it first and takes it up again when done (the acts; the renderer plays them).
            if (a.act == uint8_t(Act::PutDown) || a.act == uint8_t(Act::PickUp)) {
                a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f;
                a.act_t += dt;
                if (a.act_t < kActTime[a.act]) break;
                if (a.act == uint8_t(Act::PutDown)) { a.placed = a.item; a.item = 0; a.act = 0; a.act_t = 0.0f; t.step = 1; }
                else { a.item = a.placed; a.placed = 0; a.act = 0; a.act_t = 0.0f; a.tasks.pop_back(); if (a.tasks.empty()) release(a); break; }
            }
            if (t.step == 0 && t.pose == Pose::Work && (a.item == uint8_t(Item::Toolbox) || a.item == uint8_t(Item::Box))) {
                if (!turn_to(a, t.yaw, dt)) { a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; break; }
                a.act = uint8_t(Act::PutDown); a.act_t = 0.0f; a.aim = item_place(a.pos, t.yaw, 0); t.step = 1;
                a.pose = Pose::Stand; break;
            }
            a.pose = t.pose; a.style = t.style;
            if (t.has_aim) a.aim = t.aim;      // (what is pointed or looked at from here)
            turn_to(a, t.yaw, dt);
            a.walk_v = 0.0f; a.speed = 0.0f;
            t.time -= dt;
            if (t.time <= 0.0f) {
                if (a.placed && t.pose == Pose::Work) { a.act = uint8_t(Act::PickUp); a.act_t = 0.0f; a.aim = item_place(a.pos, t.yaw, 0); a.pose = Pose::Stand; break; }
                fetched(a, t);
                a.tasks.pop_back();
                if (a.tasks.empty()) release(a);
            }
            break; }
        case EnterCar: {
            a.tasks.pop_back();
            if (a.car >= 0) { a.hidden = true; a.pose = Pose::Stand; a.speed = 0.0f; a.item = a.placed = 0; release(a); --agents[size_t(a.car)].out; }
            break; }
        }
    }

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
    bool lane_at(const Agent& c, float s, glm::vec3& p, glm::vec2& fwd, float lat = kLane) const {
        glm::vec2 d;
        if (!road.at || !road.at(wrap_s(s), p, d)) return false;
        fwd = d * float(c.dir);
        p += glm::vec3(-fwd.y, 0.0f, fwd.x) * lat;
        return true;
    }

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
    static constexpr float kJamLeave = 150.0f;    // ... and before a car nobody sees is taken off the road
    bool watched(glm::vec3 p, float r) const { return brain.watched(p, r); }      // (a player within r: the brain's, one rule for every system)
    // A car of this world that stands in the queue itself (it would drive if it could): not the
    // blockage, a car waiting for it.
    bool queued(int key) const {
        if (key < 0 || key >= int(agents.size())) return false;
        const Agent& o = agents[size_t(key)];
        return o.kind == Kind::Car && !o.driverless && o.shaken <= 0.0f && o.gone <= 0.0f && (o.cs == Cruise || o.cs == Approach)
            && !(o.bus && o.bus_wait > 0.0f);                       // (a bus at its stop is not in the queue: it is gone round - A BUS ALWAYS GOES ON)
    }
    float sdiff(float a, float b) const {         // a - b along the road, the short way round
        if (road.length <= 0.0f) return 0.0f;
        float d = std::fmod(a - b, road.length);
        if (d > 0.5f * road.length) d -= road.length;
        if (d < -0.5f * road.length) d += road.length;
        return d;
    }
    void make_driver(Agent& c, int cls = -1) {
        if (cls < 0) { const float r = rng.uni(); cls = r < 0.16f ? Slow : r < 0.74f ? Normal : r < 0.965f ? Fast : Speeder; }
        c.cls = uint8_t(cls);
        // (the kind of car: by the shares of car_kinds.h, from the look it was given - no draw of
        //  the generator. Slow drivers are in a pickup, a van or a truck; the police in a saloon)
        int kind = car_kind_pick(float((uint32_t(c.look) * 2654435761u) >> 24 & 255u) / 256.0f);
        switch (cls) {
        case Slow:    c.v_want = kCruise * rng.range(0.60f, 0.74f); c.accel = 1.2f; c.side = 2.2f; c.gap_t = rng.range(1.5f, 2.0f); c.patience = rng.range(6.0f, 12.0f); kind = (c.look % 3) == 0 ? int(kVan) : (c.look % 3) == 1 ? int(kTruck) : int(kPickup); break;
        case Fast:    c.v_want = kCruise * rng.range(1.14f, 1.34f); c.accel = 2.4f; c.side = 3.4f; c.gap_t = rng.range(0.9f, 1.2f); c.patience = rng.range(1.0f, 2.5f); break;
        case Speeder: c.v_want = kCruise * rng.range(1.75f, 2.0f);  c.accel = 3.6f; c.side = 6.0f; c.gap_t = rng.range(0.6f, 0.8f); c.patience = rng.range(0.3f, 0.8f); kind = int(kSportsCar); break;
        case Police:  c.v_want = kCruise * rng.range(0.92f, 1.0f);  c.accel = 2.2f; c.side = 3.0f; c.gap_t = 1.3f; c.patience = 3.0f; c.siren_t = rng.range(20.0f, 70.0f); kind = int(kSaloon); break;
        default:      c.v_want = kCruise * rng.range(0.86f, 1.08f); c.accel = 1.8f; c.side = 2.6f; c.gap_t = rng.range(1.2f, 1.6f); c.patience = rng.range(2.5f, 6.0f); break;
        }
        // (a van and a truck are slow whoever drives: they want no more than their kind allows)
        if (cls != Police && cls != Speeder) { c.v_want = std::min(c.v_want, kCruise * kCarKind[kind].v_max); c.accel = std::min(c.accel, kCarKind[kind].accel); }
        c.look = car_look(kind, c.look);
        c.lat = c.lat_cmd = kLane;
    }
    // Where along the road a point is, and how far right of the centre line (for increasing s).
    // `hint`: near there if it is given (>= 0), else the whole road is looked through.
    bool locate(glm::vec3 p, float hint, float& s_out_, float& goff, float& dist) const {
        if (!road.at || road.length <= 0.0f) return false;
        float best = 0.0f, bd = 1e30f;
        auto probe = [&](float s) {
            glm::vec3 q; glm::vec2 d;
            if (!road.at(wrap_s(s), q, d)) return;
            const float dd = glm::distance(glm::vec2(q.x, q.z), glm::vec2(p.x, p.z));
            if (dd < bd) { bd = dd; best = s; }
        };
        if (hint >= 0.0f) for (float s = hint - 48.0f; s <= hint + 48.0f; s += 6.0f) probe(s);
        if (hint < 0.0f || bd > 40.0f) for (float s = 0.0f; s < road.length; s += 10.0f) probe(s);
        const float mid = best;
        for (float s = mid - 5.0f; s <= mid + 5.0f; s += 1.0f) probe(s);
        glm::vec3 q; glm::vec2 d;
        if (!road.at(wrap_s(best), q, d)) return false;
        const glm::vec2 rel(p.x - q.x, p.z - q.z);
        s_out_ = wrap_s(best + glm::dot(rel, d));
        goff = glm::dot(rel, glm::vec2(-d.y, d.x));
        dist = bd;
        return true;
    }
    void build_things() {
        things.clear();
        for (size_t i = 0; i < agents.size(); ++i) {
            const Agent& a = agents[i];
            if (a.kind != Kind::Car || a.gone > 0.0f || (a.cs != Cruise && a.cs != Approach)) continue;
            things.push_back({ a.s, a.lat * float(a.dir), a.speed * float(a.dir), kCarKind[car_kind(a.look)].half_l, kCarKind[car_kind(a.look)].half_w, int(i), a.siren });      // (each kind its own length: car_kinds.h)
            things.back().forgood = a.driverless;
        }
        // The players' cars. Finding one on a long road costs a look along all of it, so where
        // each was found is kept: one that has moved is looked for near there, one that stands
        // away from the road is not looked for again until it moves.
        std::map<uint32_t, ObsAt> seen;
        for (const Obstacle& o : obstacles) {
            ObsAt at; bool have = false;
            if (auto it = obs_at.find(o.id); it != obs_at.end()) { at = it->second; have = true; }
            const float moved = have ? glm::distance(at.pos, o.pos) : 1e9f;
            // (2026-12-03: one that is AWAY from the road was looked for along all of it again whenever it had moved
            //  3 m - a lorry in the quarry, an ambulance on another road, an aircraft taxiing: a look along the whole
            //  course every third step, 5 - 10 ms each, the drive's frames over 16.7 ms. It cannot be within 30 m of
            //  the road before it has moved its distance less those 30 m (and 10 m for the coarse look): until then
            //  nothing is looked for. tests/test_npc_obstacles.cpp)
            const float far_free = std::max(3.0f, at.dist - 40.0f);
            if (!have || (at.near_road ? moved > 0.02f : moved > far_free)) {
                float s = 0.0f, g = 0.0f, d = 1e9f;
                if (!locate(o.pos, have && at.near_road && moved <= 60.0f ? at.s : -1.0f, s, g, d)) continue;
                at.pos = o.pos; at.s = s; at.goff = g; at.near_road = d < 30.0f; at.dist = d;
            }
            seen[o.id] = at;
            if (!at.near_road || std::abs(at.goff) > 7.5f + (o.hole ? o.half_w : 0.0f)) continue;
            glm::vec3 q; glm::vec2 d;
            if (!road.at(wrap_s(at.s), q, d)) continue;
            // (as it lies on the road: across it a car is 4.7 m wide and 2 m long)
            const glm::vec2 f(std::sin(o.yaw), -std::cos(o.yaw));
            const float ca = std::abs(glm::dot(f, d)), sa = std::sqrt(std::max(0.0f, 1.0f - ca * ca));
            things.push_back({ at.s, at.goff, glm::dot(glm::vec2(o.vel.x, o.vel.z), d), ca * o.half_l + sa * o.half_w, ca * o.half_w + sa * o.half_l, 1000 + int(o.id % 100000u), false, o.hole });
            things.back().forgood = o.hole || (o.id >= 50000u && o.id < 60000u);      // (a hole; a body lying on the road: jeep.cpp npc_feed_obstacles)
        }
        obs_at.swap(seen);
        // (THE COURSE CLOSED AT A PLACE: open again when the thing is gone, or nobody has failed there for 90 s)
        for (size_t i = closed.size(); i-- > 0;) {
            Closed& cl = closed[i];
            bool there = false;
            for (const Thing& t : things) if (t.key == cl.key) { there = true; break; }
            cl.t -= kStep; cl.age += kStep;
            const bool round = planner.since_round(cl.p, 60.0f) < 600;
            if (!there || cl.t <= 0.0f || round) { if (cl.on && space) space->open_lane(cl.p, cl.d, 2); closed.erase(closed.begin() + long(i)); continue; }
            if (!cl.on && (cl.fails >= 3 || (cl.fails >= 2 && cl.age > 30.0f))) { cl.on = true; if (space) space->close_lane(cl.p, cl.d, 2); }
        }
        // (the lanes the commuters closed, on this course: looked up once a second)
        if (space && (ext_look -= kStep) <= 0.0f) {
            ext_look = 1.0f; ext_closed.clear();
            for (const VehicleSpace::Closure& k : space->closures()) {
                if (k.by == 2) continue;
                const float s = road_s_of(glm::vec3(k.p.x, 0.0f, k.p.y));
                glm::vec3 q; glm::vec2 d;
                if (!road.at(wrap_s(s), q, d) || glm::distance(glm::vec2(q.x, q.z), k.p) > 9.0f) continue;
                const float along = glm::dot(d, k.d);
                if (std::abs(along) > 0.5f) ext_closed.push_back({ s, along > 0.0f ? 1 : -1 });
            }
        }
        // (the commuters' cars on the course: followed and passed as this world's own)
        if (commute) { std::vector<Commute::OnCourse> oc; commute->on_course(oc); for (const auto& t : oc) things.push_back({ t.s, t.goff, t.v, t.hl, t.hw, t.key, false }); }
    }
    // THE PASSAGE round what stands at `s` on the course: may this car set out now (npc/traffic_centre.h TcPassages)?
    bool pass_ask(const Agent& c, const Thing& t) {
        glm::vec3 q; glm::vec2 d;
        if (!road.at(wrap_s(t.s), q, d)) return true;
        return planner.passages().ask(glm::vec2(q.x, q.z), d * float(c.dir), vs_key_of(c), tc_both(t.goff * float(c.dir), std::max(t.hw, t.hl)));
    }
    // What one of the things is to this car: metres ahead of it (centre to centre; behind: < 0),
    // metres right of the centre line and speed, both the way this car drives.
    struct Rel { float gc, lat, v, gap; };
    Rel rel_of(const Agent& c, const Thing& t) const {
        Rel r;
        r.gc = sdiff(t.s, c.s) * float(c.dir);
        r.lat = t.goff * float(c.dir); r.v = t.v * float(c.dir);
        r.gap = std::abs(r.gc) - t.hl - kCarKind[car_kind(c.look)].half_l;      // bumper to bumper
        return r;
    }
    // How long it takes to gain `D` metres on something it is `rel0` m/s faster than now, speeding
    // up at `a` until it is `dv` m/s faster.
    static float pass_time(float rel0, float D, float dv, float a) {
        if (D <= 0.0f) return 0.0f;
        const float t_a = std::max(dv - rel0, 0.0f) / a;
        const float gained = rel0 * t_a + 0.5f * a * t_a * t_a;
        if (gained >= D) return (-rel0 + std::sqrt(std::max(rel0 * rel0 + 2.0f * a * D, 0.0f))) / a;
        return t_a + (D - gained) / std::max(dv, 0.5f);
    }
    // GOING ROUND A HOLE OFF THE ROAD: may a car drive with its middle `lat` metres right of the centre line (the way
    // it drives) from where it is to `ahead` metres on? The ground there must be about level with the road (no bank,
    // no cutting, no water: within a metre and a quarter per four metres out) and nothing may stand there (set_solid).
    bool strip_drivable(const Agent& c, float lat, float ahead) const {
        if (std::abs(lat) < 5.5f - kCarHalfW) return true;          // (on the asphalt)
        for (float a = 0.0f; a <= ahead; a += 4.0f) {
            glm::vec3 p; glm::vec2 d;
            if (!road.at(wrap_s(c.s + a * float(c.dir)), p, d)) return false;
            const glm::vec2 r = glm::vec2(-d.y, d.x) * float(c.dir);
            const glm::vec3 q(p.x + r.x * lat, p.y, p.z + r.y * lat);
            if (ground_h) {
                const float out = std::max(std::abs(lat) - 5.5f, 0.0f);
                if (std::abs(ground_h(q.x, q.z) - p.y) > 0.6f + 0.3f * out) return false;
            }
            if (solid && solid(q, kCarHalfW + 0.5f)) return false;
        }
        return true;
    }
    // THE POLICE ON A CALL (2026-12-03; World::police_send, the security centre's order - npc/security.h). The car
    // drives to the place with its siren on - turning round in the road when the place is behind it - and stops
    // `stand_off` metres short of it on the paved strip beyond the edge line (kCallLat), clear of the lane. There
    // the siren goes off and the lights stay on; its officer gets out and stands on the verge beside it
    // (step_officer) for as long as the scene is held; then he gets back in and the car drives on, its own again.
    static constexpr float kCallLat = 4.4f;
    float police_on_call(Agent& c, float dt, float v, float& lat_want) {
        c.call_t += dt;
        const float ahead = sdiff(c.call_s, c.s) * float(c.dir);       // metres to the stopping place, the way it drives (behind: < 0)
        if (c.driverless) { c.call = 0; c.call_route = 0; c.siren = false; c.lights = false; c.call_out = false; return v; }
        // THE POLICE OFF THE COURSE: the place is on another road - it drives the course until its way leaves it
        if (c.call == 1 && c.call_route == 1) {
            c.siren = true; c.lights = false;
            c.route_look -= dt;
            if (c.route_look <= 0.0f && !c.turning && c.ov == 0 && c.cs == Cruise) {
                c.route_look = 1.0f;
                const int r = route_off_course(c);
                if (r == 1) return v;                                    // (it has left the course: cs OnRoute from the next step)
                if (r == 2) { if (std::abs(c.speed) < 9.0f && can_turn(c)) { begin_turn(c); return 0.0f; } c.call_slow = true; }
                if (r < 0) { c.call = 0; c.call_route = 0; c.siren = false; c.siren_t = 120.0f; return v; }      // (no way there: the call is dropped - the centre sees it)
            }
            if (c.call_t > 900.0f) { c.call = 0; c.call_route = 0; c.siren = false; c.siren_t = 120.0f; }
            return c.call_slow ? std::min(v, 9.0f) : v;
        }
        if (c.call == 1) {
            c.siren = true; c.lights = false;
            if (ahead < -25.0f && !c.turning) {
                // (behind it: round in the road where that can be done - can_turn - slowly until then)
                if (c.ov == 0 && std::abs(c.speed) < 9.0f && can_turn(c)) { begin_turn(c); return 0.0f; }
                return std::min(v, 8.0f);
            }
            if (ahead < 90.0f) {
                if (ahead < 45.0f) lat_want = kCallLat;
                v = std::min(v, std::sqrt(2.0f * 2.2f * std::max(ahead, 0.0f)));
                if (ahead < 1.5f && std::abs(c.speed) < 0.5f) { c.call = 2; c.call_t = 0.0f; c.siren = false; c.lights = true; }
            }
            if (c.call_t > 900.0f) { c.call = 0; c.siren = false; c.siren_t = 120.0f; }      // (it never got there: the call is dropped - the centre sends again)
            return v;
        }
        c.siren = false; c.lights = true; lat_want = kCallLat;
        if (c.call == 2 && c.call_t > c.call_hold) { c.call = 3; c.call_t = 0.0f; }
        const bool in_car = c.officer < 0 || agents[size_t(c.officer)].cm_state == 0 || agents[size_t(c.officer)].gone > 0.0f;
        c.call_out = !in_car;
        if (c.call == 3 && in_car && c.call_t > 1.0f) { c.call = 0; c.lights = false; c.call_out = false; c.siren_t = rng.range(60.0f, 170.0f); c.held = 0.0f; c.jam = 0.0f; }
        return 0.0f;
    }
    // ... and its officer: 0 in the car (hidden), 1 getting out, 2 walking to his post, 3 at it, 4 walking back,
    // 5 getting in (cm_state; cm_place is his car). His post is on the verge two metres right of the car and
    // three ahead of its nose - nobody's way, neither the lane's nor of those who go round the hole further on.
    void step_officer(Agent& a, float dt) {
        if (a.cm_place < 0 || size_t(a.cm_place) >= agents.size()) return;
        Agent& c = agents[size_t(a.cm_place)];
        if (a.gone > 0.0f) { a.gone -= dt; if (a.gone <= 0.0f) { a.cm_state = 0; a.hidden = true; a.car = -1; a.act = 0; a.pos = c.pos; } return; }      // (shot: another officer is in the car the next time)
        const glm::vec3 right(std::cos(c.yaw), 0.0f, std::sin(c.yaw)), fwd(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
        const auto on_ground = [&](glm::vec3 p) { p.y = ground_h ? ground_h(p.x, p.z) : c.pos.y; return p; };
        const glm::vec3 door = on_ground(c.pos - right * 1.2f);
        const auto walk = [&](glm::vec3 to) {
            const glm::vec2 d(to.x - a.pos.x, to.z - a.pos.z);
            const float l = glm::length(d);
            if (l < 0.15f) { a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; return true; }
            const float st = std::min(1.4f * dt, l);
            a.pos = on_ground(a.pos + glm::vec3(d.x, 0.0f, d.y) * (st / l));
            a.yaw = yaw_of(d / l); a.pose = Pose::Walk; a.speed = a.walk_v = 1.4f;
            return false;
        };
        switch (a.cm_state) {
        case 0:
            a.hidden = true; a.car = -1; a.pos = c.pos; a.yaw = c.yaw;
            if (c.call == 2 && c.call_t > 1.5f && std::abs(c.speed) < 0.05f && c.gone <= 0.0f) {
                a.cm_state = 1; a.hidden = false; a.pos = door; a.yaw = c.yaw; a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f;
                a.car = a.cm_place; a.car_seat = 0; a.act = uint8_t(Act::CarExit); a.act_t = 0.0f; a.aim = c.pos;
            }
            break;
        case 1:
            a.act_t += dt;
            if (a.act_t >= kActTime[int(Act::CarExit)]) { a.act = 0; a.act_t = 0.0f; a.car = -1; a.cm_state = 2; a.cm_leg = 0; }
            break;
        case 2: {
            // (round the front of the car: first a point ahead of its nose, then the post)
            // (off the course, the place away from the road: he walks to it - route_off_course)
            const glm::vec3 nose = on_ground(c.pos + fwd * 3.6f - right * 0.4f), post = on_ground(c.call_walks ? c.call_walk : c.pos + fwd * 5.4f + right * 3.0f);
            if (a.cm_leg == 0) { if (walk(nose)) a.cm_leg = 1; }
            else if (walk(post)) { a.cm_state = 3; a.yaw = wrap_pi(c.yaw + 3.14159265f - 0.9f); }      // (looking back up the road, at who comes)
            break; }
        case 3:
            a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f;
            if (c.call != 2) { a.cm_state = 4; a.cm_leg = 0; a.cm_t = 0.0f; }
            break;
        case 4: {
            const glm::vec3 nose = on_ground(c.pos + fwd * 3.6f - right * 0.4f);
            // (a minute on his way back and not at the door: something stands where he would walk - he is said, once)
            a.cm_t += dt;
            if (a.cm_t > 60.0f && a.cm_t - dt <= 60.0f) clog << "officer " << int(&a - agents.data()) << " of unit " << a.cm_place << " is not back at his car after a minute: leg " << a.cm_leg << ", at (" << a.pos.x << ", " << a.pos.z << "), the door at (" << door.x << ", " << door.z << "), the nose at (" << nose.x << ", " << nose.z << ")\n";
            if (a.cm_leg == 0) { if (walk(nose) || glm::distance(glm::vec2(a.pos.x, a.pos.z), glm::vec2(nose.x, nose.z)) < 0.7f) a.cm_leg = 1; }
            else if (walk(door) || glm::distance(glm::vec2(a.pos.x, a.pos.z), glm::vec2(door.x, door.z)) < 0.6f) { a.cm_state = 5; a.yaw = c.yaw; a.car = a.cm_place; a.car_seat = 0; a.act = uint8_t(Act::CarEnter); a.act_t = 0.0f; a.aim = c.pos; }
            break; }
        default:
            a.act_t += dt; a.pose = Pose::Stand;
            if (a.act_t >= kActTime[int(Act::CarEnter)]) { a.act = 0; a.act_t = 0.0f; a.car = -1; a.hidden = true; a.cm_state = 0; }
            break;
        }
    }
    // May this car pull out now to get past what holds it up? `want`: the speed it would
    // drive if it could. Gives whom it has to get past (`key`) and where it would drive (`lat_p`).
    bool can_pass(const Agent& c, float want, int& key, float& lat_p) const {
        const int me = int(&c - agents.data());
        const float me_v = std::abs(c.speed);
        // ---- the cars to get past: the one in front and whoever is nose to tail with it
        const float w0 = kCarHalfW + 0.35f;
        const Thing* line[4] = { nullptr, nullptr, nullptr, nullptr }; Rel lr[4]{}; int n = 0;
        for (;;) {
            const Thing* next = nullptr; Rel nr{};
            for (const Thing& t : things) {
                if (t.key == me) continue;
                const Rel r = rel_of(c, t);
                if (r.gc <= 0.0f || r.v < -0.5f || std::abs(r.lat - kLane) >= t.hw + w0) continue;
                if (n > 0 && r.gc <= lr[n - 1].gc) continue;
                if (!next || r.gc < nr.gc) { next = &t; nr = r; }
            }
            if (!next) break;
            if (n > 0 && nr.gc - lr[n - 1].gc - next->hl - line[n - 1]->hl > 20.0f + 0.9f * std::max(nr.v, 0.0f)) break;      // (room to pull in behind that one)
            if (n == 3) return false;                              // (a longer queue than can be passed in one go)
            if (queued(next->key) && (nr.v < 1.0f || agents[size_t(next->key)].ov)) return false;    // (a jam: it waits its turn behind a car that waits, or is pulling out itself - A JAM)
            line[n] = next; lr[n] = nr; ++n;
        }
        if (n == 0) return false;
        float v_ref = 0.0f, lat_min = 1e9f, hw_max = 0.0f;
        for (int i = 0; i < n; ++i) { v_ref = std::max(v_ref, lr[i].v); lat_min = std::min(lat_min, lr[i].lat); hw_max = std::max(hw_max, line[i]->hw); }
        const bool standing = v_ref < 1.0f;
        bool hole = false;                                         // (a hole in the road is in the line: npc/hazard.h)
        for (int i = 0; i < n; ++i) hole |= line[i]->hole;
        // (not by the station: cars turn in and pull out there - round something that stands,
        //  slowly, only not right at its mouths)
        if (site && sdiff(c.s, s_in) > (standing ? -60.0f : -230.0f) && sdiff(c.s, s_out) < (standing ? 60.0f : 230.0f)) return false;
        const float v_pass = hole ? std::min(kHoleSpeed, want) : standing ? std::min(kPastStanding, want) : std::min(want * 1.10f + 1.0f, want + 5.0f);
        const float dv = v_pass - v_ref;
        if (dv < 2.5f) return false;
        // ---- how long it takes: up to the passing speed, then at it, until clear of the last
        const float D = lr[n - 1].gc + line[n - 1]->hl + kCarHalfL + 6.0f + 0.5f * v_ref;
        const float a = c.siren ? 3.4f : std::max(c.accel, 2.6f);
        const float t_a = std::max(v_pass - me_v, 0.0f) / a;
        float secs = pass_time(std::min(me_v - v_ref, dv), D, dv, a);
        secs += 3.0f;                                              // (out, and back in)
        if (secs > (hole ? 45.0f : 18.0f)) return false;
        const float travel = 0.5f * (me_v + v_pass) * std::min(secs, t_a) + v_pass * std::max(secs - t_a, 0.0f);
        // ---- a straight enough road to have seen it all
        {
            glm::vec3 p0, p1; glm::vec2 d0, d1;
            if (!road.at(wrap_s(c.s), p0, d0) || !road.at(wrap_s(c.s + travel * float(c.dir)), p1, d1)) return false;
            if (glm::dot(d0, d1) < 0.90f) return false;
        }
        // ---- where it drives meanwhile: the other lane - past something that stands, only as
        //      far out as it must; with the siren on, down the middle if they have made way
        const float need = lat_min - (hw_max + kCarHalfW + 0.85f);
        lat_p = v_ref < 1.0f ? need : c.siren ? std::max(need, -kLane) : std::min(need, -kLane);
        // A HOLE (npc/hazard.h): round it on whichever side takes the car least far over - the right-hand side
        // first, so that the two directions do not meet - and off the asphalt, over the verge and the grass, as
        // far as kOffRoad from the centre line where the ground lets a car drive (strip_drivable).
        if (hole) {
            float lo = 1e9f, hi = -1e9f;
            for (int i = 0; i < n; ++i) if (lr[i].v < 1.0f) { lo = std::min(lo, lr[i].lat - line[i]->hw); hi = std::max(hi, lr[i].lat + line[i]->hw); }
            const float far_end = lr[n - 1].gc + line[n - 1]->hl + kCarHalfL + 6.0f;
            const PassRound pr = pass_round(kLane, kCarHalfW, 0.5f * (lo + hi), 0.5f * (hi - lo), 5.5f, kOffRoad, kHoleClear,
                                            [&](float lat) { return strip_drivable(c, lat, far_end); }, true);
            if (!pr.ok) return false;
            lat_p = pr.lat;
        }
        // (a siren down the middle past somebody who has not made way: only where a car coming
        //  the other way still fits beside it on its shoulder - else it waits until they have.
        //  2026-11-27: a police car out at -1.1 m met a van that had made way, and the two stood
        //  2.2 m apart, centre to centre. The margin was 0.5 m: one met a car still 15 cm short of
        //  its shoulder 2.45 m apart - now 0.8 m, so they pass 2.7 m apart or more)
        if (!hole && c.siren && v_ref >= 1.0f && lat_p < -(kShoulder - 2.0f * kCarHalfW - 0.8f)) return false;
        if (!hole && lat_p < -3.4f) return false;
        // ---- and that strip free for as long as it takes
        for (const Thing& t : things) {
            if (t.key == me) continue;
            const Rel r = rel_of(c, t);
            if (std::abs(r.lat - lat_p) >= t.hw + w0) continue;
            if (r.v < -0.5f) {                                     // coming the other way
                if (r.gc > 0.0f ? r.gap < (v_pass - r.v) * (secs + 3.5f) : r.gc > -12.0f) return false;
            } else if (r.gc > 0.0f) {                              // in that lane ahead, going my way or standing
                if (r.gap < (r.v < 1.0f ? travel + 30.0f : D + 40.0f)) return false;
            } else if (r.gc > -(10.0f + std::max(r.v - me_v, 0.0f) * 5.0f + std::max(r.v - me_v, 0.0f) * std::max(r.v - me_v, 0.0f) / 5.0f)) return false;      // beside, or coming up behind
        }
        key = line[n - 1]->key;
        return true;
    }
    // May this car, stood in a jam, turn round here (A JAM)? The road straight, not by the
    // station's mouths, and the other lane free: nothing in it within 25 m, nothing coming
    // along it within eight seconds.
    bool can_turn(const Agent& c) const {
        const int me = int(&c - agents.data());
        if (site && (std::abs(sdiff(c.s, s_in)) < 80.0f || std::abs(sdiff(c.s, s_out)) < 80.0f)) return false;
        glm::vec3 p0, p1; glm::vec2 d0, d1;
        if (!road.at(wrap_s(c.s - 15.0f), p0, d0) || !road.at(wrap_s(c.s + 15.0f), p1, d1) || glm::dot(d0, d1) < 0.97f) return false;
        const float w0 = kCarHalfW + 0.85f;
        for (const Thing& t : things) {
            if (t.key == me) continue;
            const Rel r = rel_of(c, t);
            if (std::abs(r.lat + kLane) >= t.hw + w0) continue;
            if (std::abs(r.gc) < (std::abs(r.v) < 1.0f ? 11.0f : 25.0f)) return false;      // (the arc reaches some 6 m ahead of its nose)
            if (r.v < -0.5f && r.gc > 0.0f && r.gc < 25.0f - 8.0f * r.v) return false;      // (coming toward it)
            if (r.v > 0.5f && r.gc < 0.0f && -r.gc < 25.0f + 8.0f * r.v) return false;      // (coming up behind, passing the queue)
        }
        return true;
    }
    // TURNING ROUND IN THE ROAD (2026-12-03; npc/turn_round.h). A car that gives up on a jam (traffic(), A JAM) or a
    // police car called to a place behind it turned round on ONE arc at full lock: 12 m across for a car in a road
    // 11 m wide - over the far verge, into the rail if there was one, where the guard left it standing across the
    // road. Now it turns in three moves within the asphalt: forward to the far edge, back, forward. Its `dir` is the
    // new one from the start (the others see it as a car of that direction); turn_step says which way to steer and
    // whether to back, steer_move moves it - the guard's refusal ends a move, it does not let it through.
    static constexpr float kTurnHalf = 5.3f;      // how far from the centre line a turning car's corners may go (the asphalt is 5.5)
    void begin_turn(Agent& c) {
        if (c.round_on) { c.round_on = false; c.round_st = 0; if (c.man.on) { planner.show(vs_key_of(c), nullptr); c.man.end(); } if (c.man_ticket) { planner.cancel(c.man_ticket); c.man_ticket = 0; } }
        c.dir = -c.dir; c.lat_cmd = kLane; c.turning = true; c.jam = 0.0f; c.held = 0.0f; c.decided = true; c.ov = 0;
        glm::vec3 lp; glm::vec2 lf;
        if (lane_at(c, c.s, lp, lf)) { c.turn.begin(yaw_of(lf), -1); c.turn_blocked = false; c.turn_adv = 0.0f; c.turn_lane = kLane; c.man_st = 0; c.man_fail = 0; c.man_look = 0.0f; }
    }
    bool steer_move(Agent& c, float steer_want, float v_want, bool rev, float dt) {      // (false: the guard refused the move)
        if (rev != c.reverse || (rev ? c.speed > 0.0f : c.speed < 0.0f)) c.speed = 0.0f;
        c.reverse = rev;
        float sp = std::abs(c.speed);
        sp = std::max(0.0f, sp + std::clamp(v_want - sp, -kBrake * dt, kAccel * dt));
        c.steer += std::clamp(steer_want - c.steer, -kSteerRate * dt, kSteerRate * dt);
        const float v = rev ? -sp : sp;
        const glm::vec3 g_pos = c.pos, g_rear = c.rear; const float g_yaw = c.yaw;
        c.yaw = wrap_pi(c.yaw + v / kWheelbase * std::tan(c.steer) * dt);
        const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
        c.rear.x += f.x * v * dt; c.rear.z += f.y * v * dt; c.speed = v;
        c.pos.x = c.rear.x + f.x * kWheelbase * 0.5f; c.pos.z = c.rear.z + f.y * kWheelbase * 0.5f;
        bool ok = true;
        if (space) {
            ok = space->may_move(vs_box_of(c));
            space->note_blocked(vs_key_of(c), !ok, dt);
            if (!ok) { c.pos = g_pos; c.rear = g_rear; c.yaw = g_yaw; c.speed = 0.0f; }
            vs_publish(c);
        }
        c.turn_adv = glm::distance(glm::vec2(c.pos.x, c.pos.z), glm::vec2(g_pos.x, g_pos.z));
        return ok;
    }
    // THE TURN AS A PLAN (2026-12-03; npc/manoeuvre.h - the owner: "make sure cars can reverse and correct ... maybe
    // make a uturn in some cases ... emergency vehicles can always get out again"). turn_step's drill knows the road's
    // two edges and nothing else: with a queue beside the car, something parked on the verge, or the car standing
    // askew on the verge itself (a police car at a scene) its moves are refused by the guard one after another. The
    // planner makes the turn round what really stands there: from the car's pose to a pose in the lane that leads
    // back, as many moves as it takes, by the car's own turning circle; begun when nothing comes down that lane.
    // 1: it waits for its plan or drives it; 2: round; 0: no plan to be had here - the drill (turn_step) as before.
    static inline const bool kNoPlan = std::getenv("VIBE_NO_PLAN") != nullptr;
    CarGeom geom_of(const Agent& c) const {
        CarGeom g; g.wheelbase = kWheelbase; g.max_steer = kMaxSteer;
        const VBox b = vs_box_of(c); g.hl = b.hl; g.hw = b.hw;      // (the outline the guard knows: a bus is as long as a bus)
        return g;
    }
    bool lane_coming(glm::vec2 p, glm::vec2 dir, float range, uint32_t self) const {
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
    int round_planned(Agent& c, float dt) {
        const CarGeom g = geom_of(c);
        const glm::vec2 me(c.pos.x, c.pos.z);
        const uint32_t key = vs_key_of(c);
        const float fd = float(c.dir);
        if (c.round_st == 0) {
            if (std::abs(c.speed) > 0.3f) { steer_move(c, 0.0f, 0.0f, false, dt); return 1; }
            if ((c.man_look -= dt) > 0.0f || !planner.may_build()) return 1;
            c.man_look = 1.5f;
            const float ahead = std::clamp(sdiff(c.round_s, c.s) * fd, 8.0f, 70.0f);
            glm::vec3 mp; glm::vec2 mf;
            if (!lane_at(c, c.s + 0.5f * ahead * fd, mp, mf, 0.0f)) return 0;
            auto G = std::make_shared<PlanGrid>();
            const float half = std::clamp(0.5f * ahead + 20.0f, 26.0f, 46.0f);
            G->reset(glm::vec2(mp.x, mp.z), half, 0.4f, kSurfNoGo);
            for (float a = -half - 6.0f; a <= ahead + half + 6.0f; a += 1.2f) {
                glm::vec3 q3; glm::vec2 qf;
                if (!lane_at(c, c.s + a * fd, q3, qf, 0.0f)) continue;
                const glm::vec2 q(q3.x, q3.z);
                if (int(std::floor(a / 6.0f)) != int(std::floor((a - 1.2f) / 6.0f))) { G->lay_disc(q, kOffRoad + 11.0f, kSurfRough); G->lay_disc(q, kOffRoad, kSurfGrass); }
                G->lay_disc(q, 5.5f + 1.4f, kSurfVerge);
                G->lay_disc(q, 5.5f, kSurfRoad);
            }
            PlanLand L = land;
            if (!L.boxes && !L.solid && solid) L.solid = solid;
            paint_land(*G, L, c.pos.y);
            G->block_space(*space, key, c.pos.y);
            for (const Obstacle& o : obstacles) if (o.hole && std::abs(o.pos.y - c.pos.y) < 3.0f) { G->cost_disc(glm::vec2(o.pos.x, o.pos.z), std::max(o.half_l, o.half_w) * 1.5f, kSurfRough); G->block_box(glm::vec2(o.pos.x, o.pos.z), o.yaw, o.half_l, o.half_w); }
            G->free_box(me, c.yaw, g.hl + 0.2f, g.hw + 0.1f);
            G->finish();
            for (float more : { 0.0f, 4.0f, 9.0f, 15.0f, 23.0f }) {
                glm::vec3 gp; glm::vec2 gf;
                if (!lane_at(c, c.round_s + more * fd, gp, gf)) continue;
                const CarPose goal{ glm::vec2(gp.x, gp.z), yaw_of(gf) };
                if (!G->free(goal, g, 0.25f)) continue;
                PlanRequest rq; rq.car = g; rq.start = CarPose{ me, c.yaw }; rq.goal = goal; rq.max_nodes = 16000;
                // (FURTHER GOALS, 2026-12-04: the free poses further along its lane - the plan comes back onto the lane where
                //  the car's circle lets it, instead of a step backward behind the hole: npc/manoeuvre.h PlanRequest::alt)
                for (float fm : { 4.0f, 9.0f, 15.0f }) {
                    glm::vec3 ap; glm::vec2 af;
                    if (!lane_at(c, c.round_s + (more + fm) * fd, ap, af)) continue;
                    const CarPose g2{ glm::vec2(ap.x, ap.z), yaw_of(af) };
                    if (G->inside(g2.p) && G->free(g2, g, 0.25f)) rq.alt[rq.n_alt++] = g2;
                }
                c.man_ticket = planner.ask(G, rq); c.round_st = 1;
                if (planner.logging()) { char b[220]; std::snprintf(b, sizeof(b), "[plan] %s at (%.1f, %.1f) asks a way round what stands to (%.1f, %.1f), %.0f m on: ticket %d", VehicleSpace::name(key).c_str(), double(me.x), double(me.y), double(goal.p.x), double(goal.p.y), double(glm::distance(goal.p, me)), c.man_ticket); planner.say(b); }
                return 1;
            }
            if (++c.round_fail >= 2) return 0;
            c.man_look = 4.0f;
            return 1;
        }
        if (c.round_st == 1) {
            std::shared_ptr<const Plan> pl;
            const Manoeuvre::St st = planner.poll(c.man_ticket, pl);
            if (st == Manoeuvre::St::Wait) return 1;
            c.man_ticket = 0;
            if (st == Manoeuvre::St::Done && pl) { c.man.begin(pl); c.round_st = 2; c.man_blocked = false; c.man_wait = 0.0f; planner.show(key, pl, true); return 1; }
            if (++c.round_fail >= 2) return 0;
            c.round_st = 0; c.man_look = 4.0f;
            return 1;
        }
        // (begun in a gap, when its way crosses the middle of the road: nothing coming down the other lane - 20 s at most,
        //  then the plan is made anew: by then something else may stand there)
        if (c.man.i == 0 && std::abs(c.speed) < 0.1f && c.man.plan) {
            glm::vec3 cp; glm::vec2 cf;
            if (lane_at(c, c.s, cp, cf, 0.0f)) {
                const glm::vec2 rt(-cf.y, cf.x);
                bool over = false;
                for (const PlanPt& q : c.man.plan->pts) if (glm::dot(q.mid - glm::vec2(cp.x, cp.z), rt) < 0.9f) { over = true; break; }
                if (over && lane_coming(glm::vec2(cp.x, cp.z) - rt * kLane, -cf, 60.0f, key)) {
                    c.man_wait += dt;
                    if (c.man_wait > 20.0f) { planner.show(key, nullptr); c.man.end(); c.round_st = 0; c.man_look = 0.5f; }
                    return 1;
                }
            }
        }
        const ManLook lk = man_look(*space, vs_box_of(c), c.man, std::abs(c.speed));      // (people first: npc/manoeuvre.h man_look)
        const float cap = lk.cap; const bool held_still = lk.held_still;
        // (something has come to stand on its way: after 4 s the plan is made again round it, from where it is)
        c.man_wait = (held_still && std::abs(c.speed) < 0.2f) ? c.man_wait + dt : std::max(0.0f, c.man_wait - dt);
        const ManCmd m = man_step(c.man, me, c.yaw, std::abs(c.speed), g, c.man_blocked, dt);
        if (m.done) { planner.show(key, nullptr); c.man.end(); c.round_st = 0; return 2; }
        if (m.failed || c.man_wait > 4.0f) {
            planner.show(key, nullptr); c.man.end(); c.round_st = 0; c.man_look = 1.0f; c.man_wait = 0.0f; c.speed = 0.0f;
            if (++c.round_fail >= 4) return 0;
            // (from where it is now, to the same place beyond)
            return 1;
        }
        c.man_blocked = !steer_move(c, m.steer, std::min(m.v, cap), m.reverse, dt);
        return 1;
    }
    int turn_planned(Agent& c, glm::vec2 line_p, float half, float dt) {
        const CarGeom g = geom_of(c);
        const glm::vec2 me(c.pos.x, c.pos.z);
        const glm::vec2 gd(std::sin(c.turn.goal), -std::cos(c.turn.goal)), gr(-gd.y, gd.x);
        const uint32_t key = vs_key_of(c);
        if (c.man_st == 0) {
            if (std::abs(c.speed) > 0.3f) { steer_move(c, 0.0f, 0.0f, c.reverse, dt); return 1; }      // (it stops first)
            if ((c.man_look -= dt) > 0.0f || !planner.may_build()) return 1;
            c.man_look = 1.0f;
            auto G = std::make_shared<PlanGrid>();
            G->reset(me, 28.0f, 0.4f, kSurfNoGo);
            const float a0 = glm::dot(me - line_p, gd);
            for (float t = -46.0f; t <= 46.0f; t += 1.2f) {
                const glm::vec2 q = line_p + gd * (a0 + t);
                G->lay_disc(q, half + 1.2f, kSurfGrass);
                G->lay_disc(q, half, kSurfRoad);
            }
            // (where it stands is ground it can drive on, whatever the strip says: a car on the verge at a scene)
            G->lay_disc(me, g.hl + 1.5f, kSurfGrass);
            for (float t = 0.0f; t <= 1.0f; t += 0.1f) G->lay_disc(glm::mix(me, line_p + gd * a0, t), g.hw + 1.6f, kSurfGrass);
            PlanLand L = land;
            if (!L.boxes && !L.solid && solid) L.solid = solid;
            paint_land(*G, L, c.pos.y);
            G->block_space(*space, key, c.pos.y);
            for (const Obstacle& o : obstacles) if (o.hole && std::abs(o.pos.y - c.pos.y) < 3.0f) G->block_box(glm::vec2(o.pos.x, o.pos.z), o.yaw, o.half_l, o.half_w);
            G->free_box(me, c.yaw, g.hl + 0.2f, g.hw + 0.1f);
            G->finish();
            for (float a : { 6.0f, 10.0f, 3.0f, 15.0f, 0.0f, 22.0f }) {
                const CarPose goal{ line_p + gd * (a0 + a) + gr * c.turn_lane, c.turn.goal };
                if (!G->free(goal, g, 0.2f)) continue;
                PlanRequest rq; rq.car = g; rq.start = CarPose{ me, c.yaw }; rq.goal = goal; rq.max_nodes = 16000;
                c.man_ticket = planner.ask(G, rq); c.man_st = 1;
                if (planner.logging()) { char b[200]; std::snprintf(b, sizeof(b), "[plan] %s at (%.1f, %.1f) asks a turn in the road to (%.1f, %.1f): ticket %d", VehicleSpace::name(key).c_str(), double(me.x), double(me.y), double(goal.p.x), double(goal.p.y), c.man_ticket); planner.say(b); }
                return 1;
            }
            if (++c.man_fail >= 3) { c.man_st = 3; c.man_fail = 0; return 0; }
            c.man_look = 3.0f;
            return 1;
        }
        if (c.man_st == 1) {
            std::shared_ptr<const Plan> pl;
            const Manoeuvre::St st = planner.poll(c.man_ticket, pl);
            if (st == Manoeuvre::St::Wait) return 1;
            c.man_ticket = 0;
            if (st == Manoeuvre::St::Done && pl) { c.man.begin(pl); c.man_st = 2; c.man_blocked = false; c.man_wait = 0.0f; planner.show(key, pl); return 1; }
            if (++c.man_fail >= 3) { c.man_st = 3; c.man_fail = 0; return 0; }
            c.man_st = 0; c.man_look = 3.0f;
            return 1;
        }
        // (begun in a gap: nothing coming down the lane it turns into. Only the police car off the course waits here,
        //  12 s at most - then it sets out and the others brake for it: it can always get out. A car that turns out
        //  of a jam was let go by can_turn a moment ago; stood here waiting again it held up everybody behind it.)
        if (c.call_route == 5 && c.man.i == 0 && std::abs(c.speed) < 0.1f && c.man.plan && c.man_wait < 12.0f && lane_coming(c.man.plan->pts.back().mid, gd, 55.0f, key)) {
            c.man_wait += dt;
            return 1;
        }
        const ManLook lk = man_look(*space, vs_box_of(c), c.man, std::abs(c.speed));      // (people first: npc/manoeuvre.h man_look)
        const float cap = lk.cap;
        // (something has come to stand on its turn: after 6 s the plan is made again from where it is)
        c.turn_held = (lk.held_still && std::abs(c.speed) < 0.2f) ? c.turn_held + dt : std::max(0.0f, c.turn_held - dt);
        const ManCmd m = man_step(c.man, me, c.yaw, std::abs(c.speed), g, c.man_blocked, dt);
        if (m.done) { planner.show(key, nullptr); c.man.end(); c.man_st = 0; c.man_fail = 0; c.turn_held = 0.0f; return 2; }
        if (m.failed || c.turn_held > 6.0f) {
            c.turn_held = 0.0f;
            planner.show(key, nullptr); c.man.end(); c.man_st = 0; c.man_look = 1.0f;
            if (++c.man_fail >= 4) { c.man_st = 3; c.man_fail = 0; return 0; }
            return 1;
        }
        c.man_blocked = !steer_move(c, m.steer, std::min(m.v, cap), m.reverse, dt);
        return 1;
    }
    // One step of the turn in the strip given. True while it is still turning.
    bool turn_on(Agent& c, glm::vec2 line_p, glm::vec2 line_d, float half, float dt) {
        static const bool kNoPlanTurn = std::getenv("VIBE_NO_PLAN_TURN") != nullptr;      // (the drill for traffic and police only; commuters still plan)
        if (space && !kNoPlan && !kNoPlanTurn && c.man_st != 3 && c.turn.on) {
            const int r = turn_planned(c, line_p, half, dt);
            if (r == 1) { c.pose = Pose::Drive; return true; }
            // (2026-12-04, traced: the police car that left a scene at a crater found no planned turn - a queue stood beside
            //  it -, fell back on the drill, came to a stand in the lane half way through it and was the plug at the head of
            //  thirty cars for the rest of the run. Off the course it waits where it stands, off the lane, and plans again.)
            if (r == 0 && c.call_route == 5) { c.man_st = 0; c.man_fail = 0; c.man_look = 4.0f; c.pose = Pose::Drive; return true; }
            if (r == 2) { c.turn.on = false; c.reverse = false; c.turn_blocked = false; c.turn_adv = 0.0f; c.man_st = 0; return false; }
        }
        const float hl = kCarKind[car_kind(c.look)].half_l, hw = kCarKind[car_kind(c.look)].half_w;
        const TurnCmd k = turn_step(c.turn, glm::vec2(c.pos.x, c.pos.z), c.yaw, line_p, line_d, -half, half, hl, hw, kMaxSteer, c.turn_blocked, c.turn_adv, dt);
        if (k.done || k.failed) { c.turn.on = false; c.reverse = false; c.speed = 0.0f; c.turn_blocked = false; c.turn_adv = 0.0f; c.man_st = 0; return false; }
        c.turn_blocked = !steer_move(c, k.steer, k.v, k.reverse, dt);
        c.pose = Pose::Drive;
        return true;
    }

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
    void route_set(Agent& c, const std::vector<glm::vec3>& pts, size_t from, float cut, bool ease) {
        std::vector<glm::vec3> p; p.push_back(c.pos);
        for (size_t i = from; i < pts.size(); ++i) if (glm::distance(glm::vec2(pts[i].x, pts[i].z), glm::vec2(p.back().x, p.back().z)) > 1.5f) p.push_back(pts[i]);
        // (it stops `cut` short of the end - but drives 12 m of it at least)
        float len = poly_len(p);
        const float keep = std::max(len - cut, std::min(len, 12.0f));
        while (p.size() > 2 && len > keep) {
            const float last = glm::distance(p[p.size() - 2], p.back());
            if (len - last < keep) { p.back() = glm::mix(p[p.size() - 2], p.back(), (keep - (len - last)) / std::max(last, 1e-3f)); break; }
            len -= last; p.pop_back();
        }
        // (the last 18 m ease a metre and a half toward the verge: clear of the middle of its lane)
        if (ease && p.size() >= 2) {
            const float L = poly_len(p); float at = 0.0f;
            std::vector<glm::vec3> q = p;
            for (size_t i = 1; i < p.size(); ++i) {
                at += glm::distance(p[i - 1], p[i]);
                const float t = std::clamp((at - (L - 18.0f)) / 18.0f, 0.0f, 1.0f);
                const glm::vec2 d = glm::normalize(glm::vec2(p[i].x - p[i - 1].x, p[i].z - p[i - 1].z) + glm::vec2(1e-6f, 0.0f));
                q[i] += glm::vec3(-d.y, 0.0f, d.x) * (1.5f * t * t);
            }
            p.swap(q);
        }
        c.path = std::move(p); c.path_len = poly_len(c.path); c.along = 0.0f;
        c.cs = OnRoute; c.reverse = false; c.ov = 0; c.turning = false; c.turn.on = false; c.route_held = 0.0f; c.stuck = 0.0f;
        c.route_lat_to = 0.0f; c.route_pass_t = 0.0f;
    }
    // On the course, called to a place off it: 1 it leaves the course now, 0 not yet, 2 its way sets out behind it, -1 no way.
    int route_off_course(Agent& c) {
        glm::vec3 ap; glm::vec2 af;
        if (graph.empty() || !lane_at(c, c.s + 25.0f * float(c.dir), ap, af)) return -1;
        const int from = graph.nearest(ap);
        std::vector<int> path; bool partial = false;
        if (from < 0 || c.call_node < 0 || !graph.route_toward(from, c.call_node, path, partial) || path.size() < 2) return -1;
        size_t k = 0;
        while (k < path.size() && graph.node(path[k]).line == graph_course) ++k;
        const std::vector<glm::vec3> pts = graph.lane_points(path);
        if (pts.size() != path.size()) return -1;
        if (k >= path.size()) {
            // (its way ends on the course after all: the call as it is on the course)
            float s = 0.0f, g = 0.0f, d = 1e9f;
            if (!locate(pts.back(), -1.0f, s, g, d)) return -1;
            c.call_route = 0;
            const float ahead = sdiff(s, c.s) * float(c.dir);
            c.call_s = wrap_s(s - float(ahead >= -25.0f ? c.dir : -c.dir) * c.call_off);
            return 0;
        }
        float on_course = 0.0f;
        for (size_t i = 1; i < k; ++i) on_course += glm::distance(pts[i - 1], pts[i]);
        const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw)), me(c.pos.x, c.pos.z);
        const size_t j = std::min<size_t>(2, pts.size() - 1);
        const bool back = k > 1 && glm::dot(glm::vec2(pts[j].x - pts[0].x, pts[j].z - pts[0].z), f) < 0.0f;
        size_t first = 0;
        if (back) {
            // (the way sets out against it: the turn-off lies between it and the point 25 m ahead - or behind it)
            first = k - 1;
            if (on_course > 24.0f || glm::dot(glm::vec2(pts[first].x, pts[first].z) - me, f) < 2.0f) return 2;
        } else {
            c.call_slow = on_course < 140.0f;
            if (on_course > 30.0f) return 0;
        }
        c.route_home = graph.nearest(c.pos);
        // (the place in the road itself - a hole: it stops well short of it; beside the road: at the nearest road point)
        const float off_road = glm::distance(glm::vec2(graph.node(c.call_node).p.x, graph.node(c.call_node).p.z), glm::vec2(c.call_pos.x, c.call_pos.z));
        route_set(c, pts, first, off_road < 9.0f ? c.call_off : 6.0f, true);
        c.call_route = 2; c.call_slow = false;
        // (where the officer walks to: toward the place, 7 m short of it, when it is off the road and nothing is between)
        c.call_walks = false;
        if (!c.path.empty()) {
            const glm::vec3 e = c.path.back();
            const glm::vec2 to(c.call_pos.x - e.x, c.call_pos.z - e.z);
            const float l = glm::length(to);
            if (l > 14.0f && l < 90.0f) {
                bool clear = true; float gy = ground_h ? ground_h(e.x, e.z) : e.y;
                for (float a = 3.0f; a <= l - 7.0f && clear; a += 2.0f) {
                    const glm::vec3 q(e.x + to.x / l * a, 0.0f, e.z + to.y / l * a);
                    const float y = ground_h ? ground_h(q.x, q.z) : e.y;
                    if (std::abs(y - gy) > 1.3f || (solid && solid(glm::vec3(q.x, y, q.z), 0.5f))) clear = false;
                    gy = y;
                }
                if (clear) { c.call_walks = true; c.call_walk = glm::vec3(e.x + to.x / l * (l - 7.0f), e.y, e.z + to.y / l * (l - 7.0f)); }
            }
        }
        return 1;
    }
    // Sent again while it is off the course (to something worse, or - on its way back - to the next call): from where it is.
    bool route_retarget(Agent& c, glm::vec3 pos, float hold_s, float stand_off) {
        const int from = graph.empty() ? -1 : graph.nearest(c.pos), tn = graph.empty() ? -1 : graph.nearest(pos);
        std::vector<int> path; bool partial = false;
        if (from < 0 || tn < 0 || !graph.route_toward(from, tn, path, partial) || path.size() < 2) return false;
        const std::vector<glm::vec3> pts = graph.lane_points(path);
        c.call = 1; c.call_t = 0.0f; c.call_pos = pos; c.call_hold = hold_s; c.call_node = tn; c.call_off = std::max(stand_off, 8.0f);
        c.siren = true; c.lights = false; c.call_out = false; c.call_walks = false;
        const float off_road = glm::distance(glm::vec2(graph.node(tn).p.x, graph.node(tn).p.z), glm::vec2(pos.x, pos.z));
        route_set(c, pts, 0, off_road < 9.0f ? c.call_off : 6.0f, true);
        c.call_route = 2;
        return true;
    }
    // The call is over (or dropped): back to where it left the course.
    void route_back(Agent& c) {
        c.call_walks = false; c.siren = false; c.lights = false; c.call_out = false; c.call = 0; c.siren_t = 120.0f;
        std::vector<int> path; bool partial = false;
        const int from = graph.empty() ? -1 : graph.nearest(c.pos);
        if (from < 0 || c.route_home < 0 || !graph.route_toward(from, c.route_home, path, partial) || path.size() < 2) { c.call_route = 0; car_leaves(c, 30.0f); return; }
        const std::vector<glm::vec3> pts = graph.lane_points(path);
        const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
        const size_t j = std::min<size_t>(2, pts.size() - 1);
        const glm::vec2 d0 = glm::normalize(glm::vec2(pts[j].x - pts[0].x, pts[j].z - pts[0].z) + glm::vec2(1e-6f, 0.0f));
        if (glm::dot(d0, f) > 0.2f) { route_set(c, pts, 0, 0.0f, false); c.call_route = 4; return; }
        // (it faces away from its way back: round in the road where that is wide enough - a lane each way and a little -
        //  else backwards along the way until it is)
        const RoadGraph::Node& n = graph.node(from);
        c.turn_p = glm::vec2(n.p.x, n.p.z); c.turn_d = f; c.turn_half = n.lane + 2.3f;
        if (turn_fits(2.0f * c.turn_half, 2.0f * kCarKind[car_kind(c.look)].half_l)) {
            c.turn.begin(yaw_of(d0), -1); c.turn_blocked = false; c.turn_adv = 0.0f; c.call_route = 5; c.cs = OnRoute; c.speed = 0.0f;
            c.turn_lane = n.lane; if (c.man_st == 3) c.man_st = 0;
            return;
        }
        route_set(c, pts, 0, 0.0f, false);
        c.reverse = true; c.speed = 0.0f; c.call_route = 6; c.route_look = 2.0f;
    }
    // The call's own story while the car is off the course (on it: police_on_call).
    void route_call(Agent& c, float dt) {
        c.call_t += dt;
        if (c.driverless) { c.call = 0; c.call_route = 0; c.siren = false; c.lights = false; c.call_out = false; return; }
        if (c.call == 1) {
            c.siren = true; c.lights = false;
            if (c.call_t > 900.0f) route_back(c);
            return;
        }
        if (c.call == 0) return;
        c.siren = false; c.lights = true;
        if (c.call == 2 && c.call_t > c.call_hold) { c.call = 3; c.call_t = 0.0f; }
        const bool in_car = c.officer < 0 || agents[size_t(c.officer)].cm_state == 0 || agents[size_t(c.officer)].gone > 0.0f;
        c.call_out = !in_car;
        if (c.call == 3 && in_car && c.call_t > 1.0f) route_back(c);
    }
    void step_route(Agent& c, float dt) {
        if (c.call) route_call(c, dt);
        if (c.cs != OnRoute) return;                                   // (taken off the road: no way back)
        if (c.call_route == 5) {                                       // turning round before the way back
            if (!turn_on(c, c.turn_p, c.turn_d, c.turn_half, dt)) route_back(c);      // (round - or as far as it got: route_back looks again)
            return;
        }
        if (c.call_route == 6) {                                       // backing up a narrow road
            c.route_look -= dt;
            if (c.route_look <= 0.0f) {
                c.route_look = 1.0f;
                const int nn = graph.nearest(c.pos);
                if (nn >= 0 && graph.node(nn).lane > 0.5f && c.along > 12.0f) { c.speed = 0.0f; c.reverse = false; route_back(c); return; }
            }
        }
        const bool rev = c.reverse;
        const glm::vec3 ref = rev ? c.rear : c.pos;
        for (int k = 0; k < 240 && c.along < c.path_len; ++k) {
            glm::vec3 d0;
            const glm::vec3 a = poly_at(c.path, c.along, d0), b = poly_at(c.path, std::min(c.along + 0.25f, c.path_len), d0);
            const glm::vec2 da(a.x - ref.x, a.z - ref.z), db(b.x - ref.x, b.z - ref.z);
            if (glm::dot(db, db) >= glm::dot(da, da)) break;
            c.along = std::min(c.along + 0.25f, c.path_len);
        }
        const float left = c.path_len - c.along, sp = std::abs(c.speed);
        float v = rev ? 2.6f : c.call == 1 ? 19.0f : 13.0f;
        if (c.call >= 2 || c.call_route == 3) v = 0.0f;                // (at the scene)
        // (the bends ahead: down to the speed each can be taken at, in good time)
        if (!rev) {
            glm::vec3 d0; poly_at(c.path, c.along, d0);
            for (float d : { 8.0f, 16.0f, 26.0f, 40.0f, 60.0f, 85.0f }) {
                if (c.along + d > c.path_len || d > 30.0f + sp * sp / 4.4f) break;
                glm::vec3 d1; poly_at(c.path, c.along + d, d1);
                const float turn = std::acos(std::clamp(d0.x * d1.x + d0.z * d1.z, -1.0f, 1.0f));
                if (turn > 0.03f) v = std::min(v, std::sqrt(3.4f * d / turn + 2.0f * 2.2f * std::max(d - 8.0f, 0.0f)));
            }
        }
        v = std::min(v, std::sqrt(2.0f * 2.0f * std::max(left - 0.3f, 0.0f)) + (left > 0.6f ? 0.3f : 0.0f));
        // (whatever is on its way, of any system: followed, stopped for)
        bool queued = false;                                           // ... it stands behind something on its way
        // (a place `d` metres on along its way, `lat` metres right of its lane)
        auto route_pt = [&](float d, float lat) {
            glm::vec3 dir; poly_at(c.path, std::min(std::max(c.along + d, 0.0f), c.path_len), dir);
            return line_at(c.path, c.along + d, c.path_len) + glm::vec3(-dir.z, 0.0f, dir.x) * lat;
        };
        if (space && v > 0.0f) {
            const VBox me = vs_box_of(c);
            const float range = std::min(12.0f + sp * 1.5f + sp * sp / (2.0f * 2.4f), 110.0f);
            auto skip = [&](const VBox& o) { return vs_gap(me, o) < 0.0f; };
            // (what is in the strip it would drive: from where it is over to `lat` within 12 m, then along it)
            auto look_along = [&](float lat, float rng) {
                return space->sweep(me, [&](float d, glm::vec2& q, float& yaw) {
                    if (c.along + d > c.path_len + 3.0f) return false;
                    glm::vec3 dir; poly_at(c.path, std::min(c.along + d, c.path_len), dir);
                    const glm::vec3 p = route_pt(d, c.route_lat + (lat - c.route_lat) * std::clamp(d / 12.0f, 0.0f, 1.0f));
                    q = glm::vec2(p.x, p.z); yaw = yaw_of(rev ? -glm::vec2(dir.x, dir.z) : glm::vec2(dir.x, dir.z));
                    return true; }, rng, 1.5f, rev ? 0.0f : 1.0f, skip, 0.5f);
            };
            const VehicleSpace::Hit h = look_along(c.route_lat_to, range);
            if (h.hit) v = std::min(v, follow_speed(h.d, std::max(h.v_along, 0.0f), 1.2f));
            queued = h.hit;
            // PAST A QUEUE, OFF THE COURSE TOO (2026-12-03, second look). On its way to a call with the siren on, held
            // up by something slow or standing, it does what the ambulance does (medic.cpp): down the MIDDLE where the
            // others have made way, else in the OTHER LANE where nothing is in it, else over the VERGE where the ground
            // lets it (set_solid) - whichever strip its look finds free for 45 m; and back to its lane as soon as that
            // is free beside it. Never through anything: the look says where, the guard has the last word. Before:
            // it stood in the commuters' queue 140 m short of a crater until the call ran out.
            if (h.hit && c.siren) space->mark_in_way(h.key);          // (who is in its way clears out instead of stopping for it)
            const bool on_call = c.siren && c.call == 1 && c.call_route == 2 && !rev;
            const int nn = on_call ? graph.nearest(c.pos) : -1;
            const float lane = nn >= 0 ? graph.node(nn).lane : 0.0f;
            const float verge = lane > 1.6f ? 5.0f : lane > 0.5f ? 4.1f : 3.6f;      // (its middle on the verge, right of its lane)
            auto ground_ok = [&](float lat) {
                if (!solid || std::abs(lat) < 3.0f) return true;
                for (float d = 4.0f; d <= 46.0f; d += 6.0f) if (solid(route_pt(d, lat), 1.3f)) return false;
                return true;
            };
            if (!on_call) c.route_lat_to = 0.0f;
            else if ((c.route_pass_t -= dt) <= 0.0f) {
                c.route_pass_t = 0.5f;
                if (c.route_lat_to == 0.0f) {
                    if (h.hit && h.d < 60.0f && h.v_along < 3.0f && left > 30.0f) {
                        // (the verge first: past a long queue it keeps off the road, and it ends on the verge at the scene)
                        const float cand[4] = { verge, -lane, -2.0f * lane, lane > 0.5f ? 0.0f : -verge };
                        for (float lat : cand) {
                            if (std::abs(lat) < 0.5f || !ground_ok(lat)) continue;
                            if (look_along(lat, 45.0f).hit) continue;
                            c.route_lat_to = lat;
                            if (h.d < 8.0f) c.route_back_m = 8.0f - h.d;      // (close behind the last of the queue: back a little, for room to pull out)
                            break;
                        }
                    } else if (left < 45.0f && ground_ok(verge) && !look_along(verge, std::max(left, 8.0f)).hit) c.route_lat_to = verge;      // (at the scene it stands on the verge, clear of the lane)
                } else if (left < 45.0f && c.route_lat_to != verge && ground_ok(verge) && !look_along(verge, std::max(left, 8.0f)).hit) c.route_lat_to = verge;      // (... also when it came up the middle past a queue: not left standing in the road)
                else if (left >= 45.0f && !look_along(0.0f, 28.0f).hit) c.route_lat_to = 0.0f;      // (its lane is free again)
                else if (h.hit && h.d < 12.0f && h.v_along < 0.5f && left > 30.0f) {
                    // (the strip it took has closed before it: another one, if there is)
                    const float cand[3] = { verge, -lane, -2.0f * lane };
                    for (float lat : cand) if (std::abs(lat) > 0.5f && std::abs(lat - c.route_lat_to) > 0.5f && ground_ok(lat) && !look_along(lat, 45.0f).hit) { c.route_lat_to = lat; break; }
                }
            }
            if (std::abs(c.route_lat) > 0.3f || c.route_lat_to != 0.0f) v = std::min(v, std::abs(c.route_lat_to) > 3.0f || std::abs(c.route_lat) > 3.0f ? 8.0f : 12.0f);
        }
        if (space && c.route_back_m > 0.0f && !rev) {
            v = 0.0f;
            if (sp < 0.3f) {
                const glm::vec3 p0 = c.pos, r0 = c.rear;
                const glm::vec3 f(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
                const float ds = 1.2f * dt;
                c.pos -= f * ds; c.rear -= f * ds;
                if (space->may_move(vs_box_of(c))) { c.route_back_m -= ds; c.along = std::max(0.0f, c.along - ds); }
                else { c.pos = p0; c.rear = r0; c.route_back_m = 0.0f; }
            }
        }
        if (sp > 0.3f || c.route_back_m > 0.0f) { const float rate = std::min(0.4f + 0.2f * sp, 1.8f) * dt; c.route_lat += std::clamp(c.route_lat_to - c.route_lat, -rate, rate); }
        c.hard = v < sp - 3.0f;
        const float look = rev ? 2.2f : std::clamp(sp * 0.7f, 2.5f, 14.0f);
        drive(c, route_pt(look, rev ? 0.0f : c.route_lat), v, dt);
        c.hard = false;
        { glm::vec3 d0; c.pos.y = poly_at(c.path, c.along, d0).y; }
        c.pose = (c.driverless || c.call_out) ? Pose::Park : Pose::Drive;
        // (held where it should drive: after 45 s the way ends here)
        // (2026-12-03: not on its way to a call behind a queue. A crater on the commuters' road had 25 cars before it;
        //  the police car stood 45 s at the queue's tail, called that the scene - 215 m short - and parked in the lane
        //  for the hold, the queue behind it. In a queue it stays one of the queue and gets there with it.)
        const bool in_queue = queued && c.call_route == 2 && c.call == 1;
        c.route_held = (std::abs(c.speed) < 0.2f && left > 1.5f && c.call_route != 3 && !in_queue) ? c.route_held + dt : std::max(0.0f, c.route_held - 2.0f * dt);
        const bool there = (left <= 0.7f && std::abs(c.speed) < 0.3f) || c.route_held > 45.0f;
        if (c.call_route == 2 && c.call == 1 && there) { c.call = 2; c.call_t = 0.0f; c.siren = false; c.lights = true; c.call_route = 3; c.speed = 0.0f; if (c.route_held > 45.0f) c.call_walks = false; }
        else if (c.call_route == 6 && there) { c.reverse = false; c.speed = 0.0f; route_back(c); }
        else if (c.call_route == 4) {
            // (back at the course: one of the traffic again, the way it now drives)
            float s = 0.0f, g = 0.0f, d = 1e9f;
            if ((left < 12.0f || c.route_held > 45.0f) && locate(c.pos, -1.0f, s, g, d) && (d < 6.5f || c.route_held > 45.0f)) {
                glm::vec3 rp; glm::vec2 rd;
                if (road.at(wrap_s(s), rp, rd)) {
                    c.dir = glm::dot(rd, glm::vec2(std::sin(c.yaw), -std::cos(c.yaw))) >= 0.0f ? 1 : -1;
                    c.s = s; c.lat = g * float(c.dir); c.lat_cmd = std::clamp(c.lat, -kLane, kLane + 2.0f);
                    c.cs = Cruise; c.call_route = 0; c.decided = true; c.reverse = false; c.ov = 0; c.held = 0.0f; c.jam = 0.0f; c.path.clear();
                    c.siren_t = rng.range(60.0f, 170.0f);
                    if (d > 6.5f) car_leaves(c, 30.0f);                // (it never got back: off the road, another joins later)
                }
            }
        }
    }

    // One step of a car on the road among the others: the speed it may drive, and (lat_want)
    // how far right of the centre line it wants to be.
    float traffic(Agent& c, float dt, float& lat_want) {
        const int me = int(&c - agents.data());
        const float me_v = std::abs(c.speed);
        // (the police: the siren goes on and off)
        if (c.cls == Police && !c.driverless && c.call == 0) {
            c.siren_t -= dt;
            if (c.siren_t <= 0.0f) { c.siren = !c.siren; c.siren_t = c.siren ? rng.range(45.0f, 100.0f) : rng.range(60.0f, 170.0f); }
        } else if (c.driverless) c.siren = false;
        const float want = c.siren ? kCruise * 1.75f : c.v_want;
        const float v_pass = std::min(want * 1.10f + 1.0f, want + 5.0f);
        float v = c.ov == 1 ? v_pass : want;
        const float w0 = kCarHalfW + 0.35f;
        // ---- what is ahead in the strip it drives on (from where it is to where it steers)
        const Thing* lead = nullptr; Rel lead_r{};                 // the nearest ahead in its own lane, going its way or standing
        const Thing* target = nullptr; Rel target_r{};             // whom it is getting past (ov_key)
        bool home_clear = true, danger = false, make_way = false, meets = false;
        float beside_v = 1e9f;
        const float range = 70.0f + me_v * me_v / (2.0f * 2.4f);
        for (const Thing& t : things) {
            if (t.key == me) continue;
            const Rel r = rel_of(c, t);
            if (c.turning && r.lat < 0.0f && r.v > -0.5f) continue;     // (turning round: the queue it leaves is not in its way)
            if (c.ov && t.key == c.ov_key) { target = &t; target_r = r; }
            const float w = t.hw + w0;
            // (a siren: behind and going my way, or coming toward me)
            if (t.siren && !c.siren && ((r.v > 0.5f && r.gc < 0.0f && r.gc > -160.0f) || (r.v < -0.5f && r.gc > 0.0f && r.gc < 260.0f))) make_way = true;
            // (its own lane, about where it is: is there room to be in it?)
            if (std::abs(r.lat - kLane) < w) {
                // (room for whoever comes up behind to slow to my speed, room for me to slow to his in front)
                const float faster = std::max(r.v - me_v, 0.0f), slower = std::max(me_v - r.v, 0.0f);
                if (r.gc > -(t.hl + kCarHalfL + 4.0f + 0.4f * std::max(r.v, 0.0f) + faster * faster / 5.0f) && r.gc < t.hl + kCarHalfL + 3.0f + slower + slower * slower / 5.0f) { home_clear = false; beside_v = std::min(beside_v, r.v); }
                if (r.gc > 0.0f && r.v >= -0.5f && (!lead || r.gc < lead_r.gc)) { lead = &t; lead_r = r; }
            }
            if (r.gc <= 0.0f || r.gap > range) continue;
            // (where it will be across the road by the time it gets there)
            const float reach = c.ov ? std::clamp(0.35f * std::max(r.gap, 0.0f), 0.0f, std::abs(c.lat_cmd - c.lat)) : 0.0f;
            const float lat_then = c.lat + (c.lat_cmd > c.lat ? reach : -reach);
            if (r.lat < std::min(lat_then, c.lat_cmd) - w || r.lat > std::max(lat_then, c.lat_cmd) + w) continue;
            if (r.v >= -0.5f) {
                // going my way, or standing: no nearer than the time gap, never too fast to stop
                const float room = r.gap - (r.v < 1.0f ? 8.0f : 2.5f);
                float vl = room > 0.0f ? std::sqrt(r.v * r.v + 2.0f * 2.4f * room) : 0.0f;
                if (r.gap < 12.0f + 2.5f * me_v) vl = std::min(vl, std::max(0.0f, r.v + (room - (c.ov ? 0.5f : c.gap_t) * std::max(r.v, 0.0f)) * 0.5f));
                v = std::min(v, vl);
            } else {
                // coming at me in the strip I drive on
                const float ttc = r.gap / std::max(me_v - r.v, 0.1f);
                if (ttc < 5.0f) meets = true;
                if (ttc < 3.2f) v = 0.0f;
            }
        }
        // (any siren of the shared space - an ambulance, another system's: npc/vehicle_space.h - behind it on its way or
        //  coming toward it: it makes way as for the police, and close by it all but stops on its shoulder)
        if (space && !c.siren && !c.driverless) {
            bool behind = false;
            float ss = 0.0f;
            const float sd = space->siren_for(vs_box_of(c), 120.0f, 6.0f, &behind, &ss);
            // (not stopped while still in its way, nor for a siren that itself stands: npc/commute.cpp A SIREN)
            const bool stop = behind && ss > 1.0f && c.lat > kShoulder - 0.3f && !space->in_way(vs_key_of(c));
            if (sd > 0.0f) { make_way = true; if (sd < 45.0f) v = std::min(v, stop ? 0.0f : behind ? 4.0f : 5.0f); }
        }
        c.yield = make_way ? 2.5f : std::max(0.0f, c.yield - dt);
        c.lead_key = lead ? lead->key : -1; c.lead_gap = lead ? lead_r.gap : 0.0f;
        c.ov_cool = std::max(0.0f, c.ov_cool - dt);
        const bool may = c.cs == Cruise && !c.driverless && c.shaken <= 0.0f;
        if (c.ov == 1 && target && target_r.v < 1.0f) v = std::min(v, target->hole ? kHoleSpeed : kPastStanding);      // (slowly past what stands; over the grass round a hole, slower)
        // ---- A JAM: how long it has stood behind something that does not move; turning round
        {
            // (creeping up the queue is still the jam: the time is kept while it rolls slower than a walk)
            const bool jammed = may && c.ov == 0 && !c.turning && me_v < 4.0f && lead && lead_r.v < 1.0f && lead_r.gap < 40.0f;
            c.jam = jammed ? c.jam + dt : std::max(0.0f, c.jam - 4.0f * dt);
            if (c.turning) {
                glm::vec3 lp; glm::vec2 lf;
                if (!lane_at(c, c.s, lp, lf) || std::abs(wrap_pi(c.yaw - yaw_of(lf))) < 0.25f) c.turning = false;
                lat_want = kLane;
                return std::min(v, 2.0f);
            }
            // (2026-12-03: behind something that stands FOR GOOD - a hole, a body, a car whose driver is dead - with no
            //  way round, a driver gives up after kJamForGood + 2 x patience, about 25 s; behind anything else - a queue,
            //  a red light's bar, a car that may drive on - after a minute and more, as before. Nothing longer than the
            //  road is wide turns: a bus waits.)
            // (stood at something that will never move: a planned way round it, before it thinks of turning - round_planned)
            c.round_cool = std::max(0.0f, c.round_cool - dt);
            const bool at_forgood = may && me_v < 0.3f && lead && lead->forgood && lead_r.gap < 25.0f;
            c.round_t = at_forgood ? c.round_t + dt : 0.0f;
            if (space && !kNoPlan && at_forgood && c.round_t > 3.0f && c.round_cool <= 0.0f && pass_ask(c, *lead)) {
                c.round_on = true; c.round_st = 0; c.round_fail = 0; c.man_look = 0.0f; c.ov = 0;
                c.round_key = lead->key; c.round_at_s = lead->s;
                c.round_s = wrap_s(c.s + (lead_r.gc + lead->hl + kCarHalfL + 6.0f) * float(c.dir));
                lat_want = c.lat;
                return 0.0f;
            }
            // (THE COURSE CLOSED AT A PLACE further on: it turns round before the queue)
            // (round 5: the buses too - where a bus's length can turn -, and for the lanes the commuters closed)
            if (space && !kNoPlan && may && c.ov == 0 && !c.siren && !c.call && (!closed.empty() || !ext_closed.empty())) {
                bool ahead = false;
                for (const Closed& cl : closed) { if (!cl.on || cl.dir != c.dir) continue; const float d = sdiff(cl.s, c.s) * float(c.dir); if (d >= 70.0f && d <= 260.0f) { ahead = true; break; } }
                for (const ExtClosed& cl : ext_closed) { if (ahead || cl.dir != c.dir) continue; const float d = sdiff(cl.s, c.s) * float(c.dir); if (d >= 70.0f && d <= 260.0f) ahead = true; }
                if (ahead) {
                    const float len = c.bus ? 2.0f * vs_box_of(c).hl : 2.0f * kCarKind[car_kind(c.look)].half_l;
                    if (turn_fits(2.0f * kTurnHalf, len)) {
                        v = std::min(v, 4.0f);
                        if (me_v < 5.0f && can_turn(c)) { begin_turn(c); ++n_turned; ++n_turned_early; lat_want = kLane; return 0.0f; }
                    }
                }
            }
            const float jam_wait = lead && lead->forgood ? kJamForGood + 2.0f * c.patience : kJamTurn + 4.0f * c.patience;
            if (jammed && me_v < 0.3f && c.jam > jam_wait && turn_fits(2.0f * kTurnHalf, 2.0f * kCarKind[car_kind(c.look)].half_l) && can_turn(c)) {
                begin_turn(c);
                ++n_turned;
                lat_want = kLane;
                return 0.0f;
            }
        }
        if (c.ov == 0) {
            // ---- held up? then, patience gone, out if the way is free
            const bool slow = lead && lead_r.v < want - std::max(2.5f, 0.12f * want) &&
                              lead_r.gap < 20.0f + 1.6f * me_v + std::max(me_v * me_v - lead_r.v * lead_r.v, 0.0f) / 4.8f;      // (near enough to be braking for it)
            c.held = slow ? c.held + dt : std::max(0.0f, c.held - 2.0f * dt);
            int key = -1; float lat_p = -kLane;
            if (may && slow && c.held > (c.siren ? 0.3f : c.patience) && c.ov_cool <= 0.0f && can_pass(c, want, key, lat_p)) {
                c.ov = 1; c.ov_key = key; c.ov_lat = lat_p; c.ov_t = 0.0f; c.held = 0.0f;
                c.ov_hole = lat_p > kLane + 2.0f || lat_p < -3.5f;      // (off the asphalt: only ever round a hole)
                ++n_overtakes;
            }
        } else if (c.ov == 1) {
            c.ov_t += dt;
            const bool past = !target || target_r.gc < -(target->hl + kCarHalfL + 5.0f + 0.45f * std::max(target_r.v, 0.0f));
            // ---- does somebody come after all? (in the strip it passes on, within the time it still needs)
            const float d_rem = target ? target_r.gc + target->hl + kCarHalfL + 5.0f + 0.45f * std::max(target_r.v, 0.0f) : 0.0f;
            const float v_t = target ? std::max(target_r.v, 0.0f) : 0.0f;
            const float t_rem = pass_time(std::min(me_v - v_t, v_pass - v_t), d_rem, std::max(v_pass - v_t, 1.0f), c.siren ? 3.4f : std::max(c.accel, 2.6f)) + 1.5f;
            if (!past)
                for (const Thing& t : things) {
                    if (t.key == me) continue;
                    const Rel r = rel_of(c, t);
                    if (r.gc > 0.0f && r.v < -0.5f && std::abs(r.lat - c.ov_lat) < t.hw + w0 && r.gap < (me_v - r.v) * (t_rem + 1.0f)) danger = true;
                }
            if ((past || danger || c.ov_t > 45.0f || !may) && home_clear) {
                c.ov = 2;
                if (!past) ++n_given_up;
            } else if (danger && d_rem > 10.0f && beside_v < 1e8f && v_t >= 1.0f) {      // (beside something that stands: on, not back)
                v = std::min(v, std::max(0.0f, beside_v - 5.0f));  // (beside somebody, and no time to get past: back behind him)
            }
        }
        if (c.ov == 2) {
            if (std::abs(c.lat - kLane) < 0.45f) { c.ov = 0; c.ov_cool = 3.0f; c.held = 0.0f; }
            // (the room it was pulling in to has gone - somebody braked, somebody came up: out
            //  again while it is still mostly out, and back in when there is room)
            else if (!home_clear && c.lat_cmd < 0.4f) c.ov = 1;
        }
        lat_want = c.ov == 1 ? c.ov_lat : kLane;
        if (c.ov == 1 && c.ov_hole && std::abs(c.lat_cmd - c.ov_lat) > 0.6f) v = std::min(v, 1.6f);      // (round a hole: over first, at a crawl - then past it)
        if (c.ov == 0) c.ov_hole = false;
        if (c.ov == 0 && !c.siren) {
            if (c.yield > 0.0f) { lat_want = kShoulder; v = std::min(v, want * 0.6f); }
            else if (meets) lat_want = kShoulder;
        }
        return v;
    }
    void car_on_road(Agent& c) {                   // (put there: only when the world is made)
        glm::vec3 p; glm::vec2 fwd;
        if (!lane_at(c, c.s, p, fwd)) return;
        c.pos = p; c.yaw = yaw_of(fwd); c.steer = 0.0f;
        c.rear = p - glm::vec3(fwd.x, 0.0f, fwd.y) * (kWheelbase * 0.5f);
    }
    // One step: steer at `target`, come to `v_want` (m/s, never negative; `reverse` says which way).
    // `straighten`: added to the wheel's angle (+ = to the right) - coming to rest on a line, a
    // driver also turns the car to lie along it, not only to reach it.
    void drive(Agent& c, glm::vec3 target, float v_want, float dt, float straighten = 0.0f) {
        const glm::vec2 right(std::cos(c.yaw), std::sin(c.yaw));
        const glm::vec2 to(target.x - c.rear.x, target.z - c.rear.z);
        float kappa = 2.0f * glm::dot(to, right) / std::max(glm::dot(to, to), 0.25f);             // of the circle through the target; + = to the right
        {   // (The target behind it - it overshot a turn it could not make: full lock toward
            //  it, at a crawl. Without this the circle through a point behind is nearly a
            //  straight line, and the car drove on across the country.)
            const glm::vec2 fw(std::sin(c.yaw), -std::cos(c.yaw));
            if (glm::dot(to, fw) * (c.reverse ? -1.0f : 1.0f) < 0.0f) {
                kappa = (glm::dot(to, right) >= 0.0f ? 1.0f : -1.0f) * std::tan(kMaxSteer) / kWheelbase * (c.reverse ? -1.0f : 1.0f);
                v_want = std::min(v_want, 1.6f);
            }
        }
        // (each driver his own: how hard he accelerates and how fast he takes a bend - make_driver)
        const float accel = c.siren ? 3.4f : c.ov == 1 ? std::max(c.accel, 2.6f) : c.accel;
        const float side = c.siren ? std::max(c.side, 5.0f) : c.side;
        const float brake = c.hard ? 7.0f : kBrake;
        if (std::abs(kappa) > 1e-3f) v_want = std::min(v_want, std::sqrt(side / std::abs(kappa)));
        float sp = std::abs(c.speed);
        sp = std::max(0.0f, sp + std::clamp(v_want - sp, -brake * dt, accel * dt));
        const float steer_want = std::clamp(std::atan(kWheelbase * kappa) + straighten, -kMaxSteer, kMaxSteer);
        c.steer += std::clamp(steer_want - c.steer, -kSteerRate * dt, kSteerRate * dt);
        const float v = c.reverse ? -sp : sp;
        const glm::vec3 g_pos = c.pos, g_rear = c.rear; const float g_yaw = c.yaw;
        c.yaw = wrap_pi(c.yaw + v / kWheelbase * std::tan(c.steer) * dt);
        const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
        c.rear.x += f.x * v * dt; c.rear.z += f.y * v * dt;
        c.speed = v;
        c.pos.x = c.rear.x + f.x * kWheelbase * 0.5f; c.pos.z = c.rear.z + f.y * kWheelbase * 0.5f;
        // THE GUARD (npc/vehicle_space.h): a move into anything it is not in already is undone - it stands.
        // (Nothing of this world's driving may take a car through another vehicle of any system, a player's
        //  car or a player on foot - the rules of the road above keep that from being what stops it.)
        if (space) {
            bool ok = space->may_move(vs_box_of(c));
            // (a step of a fifth of a second - THE BRAIN's MEDIUM: at speed that is more than a car's length. The way
            //  there too, every 2.5 m: nothing is jumped over.)
            if (ok && dt > 0.15f) {
                const glm::vec3 to = c.pos; const float to_yaw = c.yaw;
                const int mid = int(glm::distance(glm::vec2(g_pos.x, g_pos.z), glm::vec2(to.x, to.z)) / 2.5f);
                for (int k = 1; k <= mid && ok; ++k) {
                    const float t = float(k) / float(mid + 1);
                    c.pos = glm::mix(g_pos, to, t); c.yaw = wrap_pi(g_yaw + wrap_pi(to_yaw - g_yaw) * t);
                    ok = space->may_move(vs_box_of(c));
                }
                c.pos = to; c.yaw = to_yaw;
            }
            space->note_blocked(vs_key_of(c), !ok, dt);
            if (!ok) { c.pos = g_pos; c.rear = g_rear; c.yaw = g_yaw; c.speed = 0.0f; }
            vs_publish(c);
        }
    }
    // A point `d` metres along a line; past its end, straight on the way it ended.
    glm::vec3 line_at(const std::vector<glm::vec3>& p, float d, float len) const {
        glm::vec3 dir;
        if (d <= len) return poly_at(p, d, dir);
        const glm::vec3 e = poly_at(p, len, dir);
        return e + dir * (d - len);
    }
    void begin_leg(Agent& c) {
        c.path = c.legs.back(); c.reverse = c.legs_rev.back() != 0;
        c.legs.pop_back(); c.legs_rev.pop_back();
        c.path_len = poly_len(c.path); c.along = 0.0f; c.cs = OnPath;
        if (c.reverse != (c.speed < 0.0f)) c.speed = 0.0f;
    }
    void push_leg(Agent& c, std::vector<glm::vec3> pts, bool rev = false) { c.legs.insert(c.legs.begin(), smooth(std::move(pts))); c.legs_rev.insert(c.legs_rev.begin(), rev ? 1 : 0); }
    // The curve from the aisle into a bay (nose in), as driven forward.
    std::vector<glm::vec3> bay_curve(const Place& b, const std::vector<glm::vec3>& aisle) const {
        const float ax = aisle.empty() ? b.p.x + 4.5f : aisle.front().x;
        const float sgn = aisle.size() > 1 && aisle.back().z < aisle.front().z ? -1.0f : 1.0f;     // the way the aisle is driven
        // (As a driver does it: out to the far side of the aisle first, then round and in, the
        //  last metre and a half straight. Turned straight off the aisle's line a car cannot
        //  come round in the room there is, and stood 35 degrees askew in its bay.)
        // A swing out, a quarter circle of 4.6 m (a car turns in 4), and the rest straight in.
        const float R = 4.6f, xs = ax + 1.8f, y = b.p.y, z = b.p.z;
        std::vector<glm::vec3> p = { glm::vec3(ax, y, z - sgn * (R + 4.1f)), glm::vec3(ax + 0.35f, y, z - sgn * (R + 2.7f)), glm::vec3(ax + 1.2f, y, z - sgn * (R + 1.2f)) };
        for (float a = 0.0f; a <= 90.1f; a += 15.0f) {
            const float r = a * 0.0174533f;
            p.push_back(glm::vec3(xs - R * (1.0f - std::cos(r)), y, z - sgn * (R - R * std::sin(r))));
        }
        if (xs - R > b.p.x + 0.3f) p.push_back(glm::vec3(0.5f * (xs - R + b.p.x), y, z));
        p.push_back(b.p);
        return p;
    }
    void plan_visit(Agent& c) {
        const int me = int(&c - agents.data());
        c.legs.clear(); c.legs_rev.clear(); c.bay = c.stop = -1;
        const bool want_pump = rng.chance(0.6f);
        int stop = -1;
        if (want_pump) {
            // The far stop of a lane first, so that a second car can pull up behind - but only
            // while the near one is free: the way to the far stop runs through it. (A car that
            // took the far stop while one stood at the near stop never got there, and the one
            // at the near stop waited for the far stop to clear: both stood for good.)
            auto taken = [&](const std::string& nm) { for (const Place& p : stops) if (p.kind == nm) return p.user >= 0; return true; };
            for (const char* lane : { "13", "20" }) {
                const std::string a = std::string("pump") + lane + "a", b = std::string("pump") + lane + "b";
                const std::string pickn = !taken(a) && !taken(b) ? b : !taken(a) ? a : std::string();
                if (pickn.empty()) continue;
                for (size_t i = 0; i < stops.size(); ++i) if (stops[i].kind == pickn) { stop = int(i); break; }
                if (stop >= 0) break;
            }
        }
        if (stop >= 0) {
            const std::string lane = stops[size_t(stop)].kind.substr(4, 2);
            const bool far = stops[size_t(stop)].kind.back() == 'b';
            // (the stop in front must be free to drive through to the far one - and to leave by)
            std::vector<glm::vec3> in = paths["in" + lane];
            if (far) { const auto& mid = paths["mid" + lane]; in.insert(in.end(), mid.begin() + 1, mid.end()); }
            std::vector<glm::vec3> out;
            if (!far) { const auto& mid = paths["mid" + lane]; out.insert(out.end(), mid.begin(), mid.end() - 1); }
            const auto& o = paths["out" + lane]; out.insert(out.end(), o.begin(), o.end());
            push_leg(c, in); push_leg(c, out);
            stops[size_t(stop)].user = me; c.stop = stop;
        } else {
            std::vector<int> free;
            const auto& aisle = paths["aisle"];
            for (size_t i = 0; i < bays.size(); ++i)
                if (bays[i].user < 0 && !aisle.empty() && bays[i].p.z > std::min(aisle.front().z, aisle.back().z) + kBayRunUp && bays[i].p.z < std::max(aisle.front().z, aisle.back().z) - 1.0f) free.push_back(int(i));
            if (free.empty()) { c.decided = true; return; }
            const int b = free[size_t(rng.pick(int(free.size())))];
            const Place& bay = bays[size_t(b)];
            std::vector<glm::vec3> in = paths["inpark"];
            const std::vector<glm::vec3> curve = bay_curve(bay, aisle);
            in.insert(in.end(), curve.begin(), curve.end());
            push_leg(c, in);
            std::vector<glm::vec3> back(curve.rbegin(), curve.rend());
            push_leg(c, back, true);                                   // out of the bay backwards, the way it came in
            std::vector<glm::vec3> out; out.push_back(curve.front());
            out.push_back(aisle.back());
            const auto& o = paths["outpark"]; out.insert(out.end(), o.begin(), o.end());
            push_leg(c, out);
            bays[size_t(b)].user = me; c.bay = b;
        }
        c.cs = Approach;
    }
    void arrive(Agent& c) {
        c.cs = Waiting; c.speed = 0.0f; c.pose = Pose::Park; c.wait = 3.0f; c.out = 0;
        const bool at_pump = c.stop >= 0;
        const int group = rng.pick(3);
        bool first = true;
        for (int r : c.riders) {
            if (r < 0) continue;
            Agent& p = agents[size_t(r)];
            if (at_pump && !first && rng.chance(0.6f)) { first = false; continue; }      // (passengers mostly stay in the car at a pump)
            p.hidden = false; p.car = int(&c - agents.data());
            const float side = first ? -1.0f : 1.0f;               // the driver's door is on the left
            const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
            p.pos = c.pos + glm::vec3(f.y * side * -1.3f, 0.0f, -f.x * side * -1.3f) + glm::vec3(f.x, 0.0f, f.y) * (first ? 0.3f : -0.3f);
            p.yaw = c.yaw; p.at_node = -1; p.route.clear();
            errand(p, at_pump, first, group);
            ++c.out; first = false;
        }
    }
    // A CAR THAT IS ITS PEOPLE'S NO LONGER (a player took it, or its driver was shot). Whoever
    // sits in it is put out beside it - the driver on the left, the others on the right and
    // behind - and nobody belongs to it any more. At the site they go about as the locals do;
    // out on the road, far from anywhere one can walk, they stand there a while and are gone.
    void put_out(Agent& c) {
        const glm::vec3 right(std::cos(c.yaw), 0.0f, std::sin(c.yaw)), fwd(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
        for (int& r : c.riders) {
            if (r < 0) continue;
            Agent& p = agents[size_t(r)];
            if (p.hidden && p.gone <= 0.0f) {
                const float side = p.car_seat == 1 ? 1.0f : -1.0f;
                p.pos = c.pos + right * (side * 1.75f) + fwd * (p.car_seat == 2 ? -1.1f : 0.1f);
                p.yaw = wrap_pi(c.yaw - side * 1.5708f);          // (looking at the car that was theirs)
                p.hidden = false; p.pose = Pose::Stand; p.style = 0; p.speed = 0.0f; p.walk_v = 0.0f; p.act = 0; p.act_t = 0.0f;
                p.tasks.clear(); p.route.clear(); p.at_node = -1;
                const int nd = nodes.empty() ? -1 : nearest_node(p.pos);
                if (nd < 0 || glm::distance(p.pos, nodes[size_t(nd)].p) > 45.0f) p.leave = 40.0f;
            }
            p.car = -1; p.role = Local; r = -1;
        }
        c.out = 0;
    }
    // ... and the car itself leaves the world for `gone` seconds (then another joins the traffic).
    void car_leaves(Agent& c, float gone) {
        const int me = int(&c - agents.data());
        if (c.stop >= 0 && stops[size_t(c.stop)].user == me) stops[size_t(c.stop)].user = -1;
        if (c.bay >= 0 && bays[size_t(c.bay)].user == me) bays[size_t(c.bay)].user = -1;
        // (2026-12-04: whoever is still its rider goes with it. A car taken off the road with people in it - knocked
        //  off the course and never back - left them "in car <its number>" for good: the next car given that number
        //  drove with them in its seats beside its own.)
        for (int& r : c.riders) {
            if (r < 0) continue;
            Agent& p = agents[size_t(r)];
            if (p.car == me) {
                p.car = -1; p.tasks.clear(); p.route.clear(); p.act = 0; p.at_node = -1;
                if (p.hidden) { p.gone = std::max(gone, 1.0f); p.pos.y -= 20000.0f; } else { p.role = Local; }
            }
            r = -1;
        }
        c.stop = c.bay = -1; c.out = 0; c.legs.clear(); c.legs_rev.clear(); c.path.clear();
        c.cs = Parked; c.pose = Pose::Park; c.speed = 0.0f; c.hidden = true; c.gone = gone;
        c.driverless = false; c.abandoned = 0.0f;
        c.pos.y -= 20000.0f; c.rear.y -= 20000.0f;
    }
    // How fast a car may be `ahead` metres before somebody on foot it must not drive into: it
    // stands six metres short, braking no harder than a driver does who saw it in time.
    static float walker_speed(float ahead) { return std::sqrt(2.0f * 2.6f * std::max(ahead - 6.0f, 0.0f)); }
    // ---------------------------------------------------------------- THE BRAIN (npc/brain.h): what each agent's state allows
    // A car with nothing to decide more than once a second: cruising in its lane, nobody's siren, no overtaking, no jam.
    bool far_plain(const Agent& c) const {
        return c.cs == Cruise && c.gone <= 0.0f && !c.bus && c.cls != Police && !c.siren && c.ov == 0 && c.yield <= 0.0f && c.spook <= 0.0f && c.jam <= 0.0f && c.held <= 0.0f
            && c.far_hold <= 0.0f && std::abs(c.lat - kLane) < 0.4f && std::abs(c.lat_cmd - kLane) < 0.05f && !c.driverless && c.shaken <= 0.0f && !c.turning && !c.round_on
            && !c.man.on && !c.man_ticket && c.call == 0 && c.call_route == 0;
    }
    void car_need(const Agent& c, Lod& floor, Lod& ceil) const {
        if (c.gone > 0.0f) { ceil = Lod::Far; return; }                                       // (not in the world: a timer)
        if (glm::dot(c.knock, c.knock) > 1e-4f || std::abs(c.knock_w) > 1e-3f) { floor = Lod::Full; return; }      // (struck: it slides)
        switch (c.cs) {
        case Parked: ceil = Lod::Far; return;
        case Waiting: ceil = Lod::Medium; return;                                             // (at a pump, in a bay: it waits for its people)
        case OnPath: case OnRoute: floor = Lod::Full; return;                                 // (on the site's ways, a police car off the course: to the decimetre)
        default: break;
        }
        if (c.driverless) { if (std::abs(c.speed) < 0.05f) ceil = Lod::Far; else floor = Lod::Full; return; }
        // (a manoeuvre, a call, a bus at its stop with people at its door: every step)
        if (c.cs == Approach || c.turning || c.round_on || c.man.on || c.man_ticket || c.call || c.call_route || c.shaken > 0.0f || (c.bus && (c.bus_wait > 0.0f || c.bus_at >= 0))) { floor = Lod::Full; return; }
        floor = far_plain(c) ? Lod::Far : Lod::Medium;
    }
    // Somebody who only has a timer running (sits, stands, works) may be FAR; who walks or is in the middle of an act
    // is stepped a few times a second at least; who is afraid, steps aside for a car or is an officer on a call, every step.
    void person_need(const Agent& a, Lod& floor, Lod& ceil, glm::vec3& at) const {
        if (a.asleep || a.gone > 0.0f) { ceil = Lod::Far; return; }
        if (a.mood != Mood::Calm || a.fear > 0.0f || a.taken || a.aside > 0.0f || a.role == Officer) { floor = Lod::Full; return; }
        if (a.hidden) {                                                                       // (in a car: where the car is)
            if (a.car >= 0 && size_t(a.car) < agents.size()) at = agents[size_t(a.car)].pos;
            if (a.role == Commuter) floor = Lod::Medium;
            return;
        }
        if (a.role == Commuter || a.role == Runner || (a.role == Hiker && a.hk_on) || a.leave > 0.0f) { floor = Lod::Medium; return; }
        if (a.act != 0 || a.pose == Pose::Walk || a.pose == Pose::Run || !a.route.empty() || a.walk_v > 0.01f) floor = Lod::Medium;
    }
    // Where everybody is and what his state allows; then the brain decides (step).
    void brain_place() {
        brain.set_eyes(eyes, eye_dirs);
        while (aslot.size() < agents.size()) aslot.push_back(brain.add(agents[aslot.size()].kind == Kind::Car ? Brain::Kind::Car : Brain::Kind::Person));
        while (zone_slot.size() < zones.size()) zone_slot.push_back(brain.add(Brain::Kind::Site));
        for (size_t z = 0; z < zones.size(); ++z) brain.place(zone_slot[z], zones[z].centre, Lod::Far, Lod::Full, zones[z].radius);
        for (size_t i = 0; i < agents.size(); ++i) {
            const Agent& a = agents[i];
            Lod floor = Lod::Far, ceil = Lod::Full;
            glm::vec3 at = a.pos;
            if (a.kind == Kind::Car) car_need(a, floor, ceil); else person_need(a, floor, ceil, at);
            brain.place(aslot[i], at, floor, ceil);
        }
        if (commute) commute->brain_place();
    }
    // A person's step with the time the brain gave: a second at once is for somebody who rests (his timers); whoever
    // moves by then is stepped in fifths of a second (how a person walks and acts is written for short steps).
    void step_person_at(Agent& a, float dt) {
        a.ped = false;
        if (dt <= 0.25f) { step_person(a, dt); return; }
        const bool moving = a.act != 0 || a.pose == Pose::Walk || a.pose == Pose::Run || !a.route.empty() || a.walk_v > 0.01f || a.role == Commuter || a.role == Runner
            || a.role == Hiker || a.role == Officer || a.taken || a.aside > 0.0f || a.leave > 0.0f;
        if (!moving) { step_person(a, dt); return; }
        const int n = int(std::ceil(dt / 0.2f - 1e-3f));
        for (int k = 0; k < n; ++k) step_person(a, dt / float(n));
    }
    // CARRIED ALONG THE COURSE (FAR: once a second, `dt` the time since its last step). Only a car that is ALONE on
    // its stretch: nothing of the road's things in its lane or coming at it in it from 40 m behind to as far ahead as
    // it drives in dt and brakes in, and 100 m; no siren within 300 m; nobody on foot near; not about to decide on
    // the service station; no road closed ahead. Then: along its lane at the speed it wants, slower for the bends, a
    // tenth of a second at a time (no steering, no rules of the road) - and THE GUARD every four metres of the way, so
    // that a second's drive passes through nothing that came onto the road meanwhile. False: not such a car now - the
    // caller steps it by the whole rules, in fifths of a second.
    bool cruise_far(Agent& c, float dt) {
        const int me = int(&c - agents.data());
        glm::vec3 lp; glm::vec2 lf;
        if (!lane_at(c, c.s, lp, lf, 0.0f)) return false;
        {   // (where along the road it is - as the whole step does)
            const glm::vec2 rel(c.pos.x - lp.x, c.pos.z - lp.z);
            c.s = wrap_s(c.s + glm::dot(rel, lf) * float(c.dir));
            c.lat = glm::dot(rel, glm::vec2(-lf.y, lf.x));
        }
        const float me_v = std::abs(c.speed);
        const float reach = me_v * dt + c.accel * dt * dt + me_v * me_v / (2.0f * 2.4f) + 100.0f;
        for (const Thing& t : things) {
            if (t.key == me) continue;
            const Rel r = rel_of(c, t);
            if (t.siren && std::abs(r.gc) < 300.0f) return false;
            if (r.gc < -40.0f || r.gc > reach) continue;
            if (r.lat > -0.4f - t.hw) return false;                    // (on my side of the middle, or over it: mine to deal with)
        }
        for (const glm::vec3& wk : all_w) if (std::abs(wk.x - c.pos.x) < reach && std::abs(wk.z - c.pos.z) < reach) return false;
        for (const Closed& cl : closed) { const float d = sdiff(cl.s, c.s) * float(c.dir); if (cl.dir == c.dir && d > -10.0f && d < reach + 260.0f) return false; }
        for (const ExtClosed& cl : ext_closed) { const float d = sdiff(cl.s, c.s) * float(c.dir); if (cl.dir == c.dir && d > -10.0f && d < reach + 260.0f) return false; }
        if (space && space->siren_near(glm::vec2(c.pos.x, c.pos.z), 300.0f, vs_key_of(c))) return false;
        if (space) {                                                   // (PEOPLE FIRST: anybody on foot near the stretch it would drive - the whole rules look out for him)
            const glm::vec2 mid = glm::vec2(c.pos.x, c.pos.z) + glm::vec2(lf.x, lf.y) * (0.5f * reach);
            space->around(mid, 0.5f * reach + 25.0f, far_nb);
            for (const VBox* o : far_nb) if (o->flags & kVsPerson) return false;
        }
        if (c.dir > 0 && site) {                                       // (the service station: the whole step makes up its mind, kDecide before the way in)
            float to_in = (s_in - c.s) * float(c.dir);
            if (to_in < 0.0f) to_in += road.length;
            if (to_in > kDecide + 30.0f && to_in < road.length - 30.0f) c.decided = false;
            if (!c.decided && to_in < kDecide + reach) return false;
        }
        // the timers of the whole step that run while it cruises
        c.ov_cool = std::max(0.0f, c.ov_cool - dt); c.round_cool = std::max(0.0f, c.round_cool - dt);
        c.visit = 0.0f; c.lead_key = -1; c.lead_gap = 0.0f; c.round_t = 0.0f; c.hard = false; c.reverse = false;
        float s = c.s, sp = me_v, ok_s = c.s, ok_sp = me_v, since_guard = 0.0f;
        bool held = false;
        const glm::vec3 g_pos = c.pos, g_rear = c.rear; const float g_yaw = c.yaw;
        glm::vec3 p = c.pos; glm::vec2 f = lf;
        const int steps = std::max(1, int(dt / 0.1f + 0.5f));
        const float h = dt / float(steps);
        for (int i = 0; i < steps && !held; ++i) {
            float v = c.v_want;
            // (a bend ahead: down to the speed it can be taken at, in good time - as the whole step)
            for (float d : { 25.0f, 50.0f, 80.0f, 120.0f, 170.0f, 230.0f, 300.0f }) {
                if (d > 40.0f + sp * sp / 4.4f) break;
                glm::vec3 p0, p1; glm::vec2 d0, d1;
                if (!road.at(wrap_s(s + (d - 8.0f) * float(c.dir)), p0, d0) || !road.at(wrap_s(s + (d + 8.0f) * float(c.dir)), p1, d1)) break;
                const float kappa = std::abs(d0.x * d1.y - d0.y * d1.x) / 16.0f;
                if (kappa < 1e-4f) continue;
                v = std::min(v, std::sqrt(c.side / kappa + 2.0f * 2.2f * std::max(d - 14.0f, 0.0f)));
            }
            sp = std::max(0.0f, sp + std::clamp(v - sp, -kBrake * h, c.accel * h));
            s = wrap_s(s + sp * h * float(c.dir));
            since_guard += sp * h;
            if (since_guard >= 4.0f || i + 1 == steps) {
                since_guard = 0.0f;
                if (!lane_at(c, s, p, f, kLane)) { held = true; break; }
                c.pos = p; c.yaw = yaw_of(f);
                if (!space || space->may_move(vs_box_of(c))) { ok_s = s; ok_sp = sp; }
                else held = true;
            }
        }
        if (held) { sp = 0.0f; c.far_hold = 3.0f; } else sp = ok_sp;
        if (!lane_at(c, ok_s, p, f, kLane)) { c.pos = g_pos; c.rear = g_rear; c.yaw = g_yaw; return false; }
        c.s = ok_s; c.pos = p; c.yaw = yaw_of(f); c.speed = sp; c.steer = 0.0f;
        c.lat = c.lat_cmd = kLane;
        c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f);
        c.pose = Pose::Drive;
        if (space) { space->note_blocked(vs_key_of(c), held, dt); vs_publish(c); }
        return true;
    }
    void step_car(Agent& c, float dt) {
        // THE BRAIN (npc/brain.h): a second at once (FAR) - carried along if it is alone on its stretch (cruise_far), else
        // the whole rules in fifths of a second (they are written for short steps: a second's move in one piece is
        // further than the car looks ahead). A fifth (MEDIUM) and a tenth (FULL): the whole rules as they are.
        if (dt > 0.25f && c.gone <= 0.0f && (c.cs == Cruise || c.cs == Approach || c.cs == OnPath || c.cs == OnRoute)) {
            c.far_hold = std::max(0.0f, c.far_hold - dt);
            if (far_plain(c) && cruise_far(c, dt)) return;
            const int n = int(std::ceil(dt / 0.2f - 1e-3f));
            for (int k = 0; k < n; ++k) step_car(c, dt / float(n));
            c.far_hold = std::max(c.far_hold, 3.0f);
            return;
        }
        if (dt <= 0.25f) c.far_hold = std::max(0.0f, c.far_hold - dt);
        if (c.gone > 0.0f) { c.gone -= dt; if (c.gone <= 0.0f) { respawn(c); c.hidden = c.gone > 0.0f; } return; }
        if (c.spook > 0.0f) { c.spook -= dt; if (c.spook <= 0.0f && c.v_base > 0.0f) { c.v_want = c.v_base; c.v_base = 0.0f; } }      // (THE CROWD: a shot near - for a while faster on the road)
        const int me = int(&c - agents.data());
        // Struck (push_car): it slides and turns, less and less.
        if (glm::dot(c.knock, c.knock) > 1e-4f || std::abs(c.knock_w) > 1e-3f) {
            c.pos.x += c.knock.x * dt; c.pos.z += c.knock.y * dt;
            c.yaw = wrap_pi(c.yaw + c.knock_w * dt);
            const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
            c.rear = c.pos - glm::vec3(f.x, 0.0f, f.y) * (kWheelbase * 0.5f);
            const float k = glm::length(c.knock);
            c.knock = k > 5.0f * dt ? c.knock * ((k - 5.0f * dt) / k) : glm::vec2(0.0f);
            c.knock_w = std::abs(c.knock_w) > 3.0f * dt ? c.knock_w - (c.knock_w > 0.0f ? 3.0f : -3.0f) * dt : 0.0f;
        }
        // Its driver was shot (World::kill): it rolls to a stop where it is going (the branches
        // below, with no speed asked for); once it stands the others get out, and two minutes
        // later it is cleared away - nothing may stand for good.
        if (c.driverless && (std::abs(c.speed) < 0.05f || c.cs == Waiting || c.cs == Parked)) {
            c.speed = 0.0f; c.pose = Pose::Park;
            if (c.abandoned <= 0.0f) put_out(c);
            c.abandoned += dt;
            if (c.abandoned > 120.0f) car_leaves(c, 20.0f);
            return;
        }
        c.visit = (c.cs == OnPath || c.cs == Waiting) ? c.visit + dt : 0.0f;
        // (A JAM: stood for long, nobody near to see it and nobody in it - off the road; the traffic gets another)
        if (c.cs == Cruise && !c.bus && (c.jam > kJamLeave || (space && space->blocked_for(vs_key_of(c)) > 60.0f)) && !watched(c.pos, 250.0f) && c.riders[0] < 0 && c.riders[1] < 0 && c.riders[2] < 0) { car_leaves(c, 40.0f); return; }
        switch (c.cs) {
        case Parked: c.speed = 0.0f; c.pose = Pose::Park; break;
        case Cruise: case Approach: {
            // Where along the road it is: the place on its lane beside it (its own wheels took it
            // there - round the inside of a bend that is fewer metres than round the outside).
            // (and how far right of the centre line)
            glm::vec3 lp; glm::vec2 lf;
            if (!lane_at(c, c.s, lp, lf, 0.0f)) break;
            {
                const glm::vec2 rel(c.pos.x - lp.x, c.pos.z - lp.z);
                c.s = wrap_s(c.s + glm::dot(rel, lf) * float(c.dir));
                c.lat = glm::dot(rel, glm::vec2(-lf.y, lf.x));
            }
            // the others on the road: behind the one in front, past it when that can be done (THE TRAFFIC)
            // (turning round in the road: three moves within the asphalt - TURNING ROUND IN THE ROAD)
            if (c.round_on) {                                      // (THE WAY ROUND WHAT STANDS FOR GOOD, AS A PLAN)
                const int r = c.turning ? 0 : round_planned(c, dt);
                if (r == 1) planner.passages().hold(vs_key_of(c));
                if (r == 1) { c.pos.y = lp.y; c.pose = Pose::Drive; break; }
                if (c.man.on) { planner.show(vs_key_of(c), nullptr); c.man.end(); }
                if (c.man_ticket) { planner.cancel(c.man_ticket); c.man_ticket = 0; }
                if (r == 0) planner.passages().yield(vs_key_of(c));
                if (r == 0 && !c.turning && c.round_key >= 0) {
                    bool have = false;
                    const int me_i = int(&c - agents.data());
                    for (Closed& cl : closed) if (cl.key == c.round_key && cl.dir == c.dir) { cl.t = 90.0f; if (cl.car != me_i) { ++cl.fails; cl.car = me_i; } have = true; }
                    if (!have) {
                        Closed cl{ c.round_key, c.round_at_s, c.dir, 90.0f }; cl.car = me_i;
                        glm::vec3 q; glm::vec2 qd;
                        if (road.at(wrap_s(c.round_at_s), q, qd)) { cl.p = glm::vec2(q.x, q.z); cl.d = qd * float(c.dir); closed.push_back(cl); }
                    }
                }
                c.round_on = false; c.round_st = 0; c.round_t = 0.0f; c.round_cool = r == 2 ? 5.0f : 45.0f; c.ov = 0; c.held = 0.0f; c.lat_cmd = c.lat; c.reverse = false;
                if (r == 2) { c.jam = 0.0f; ++n_rounded; planner.note_round(glm::vec2(c.pos.x, c.pos.z)); }
            }
            if (c.turning && c.turn.on) {
                glm::vec3 cp; glm::vec2 cd;
                if (road.at(wrap_s(c.s), cp, cd) && turn_on(c, glm::vec2(cp.x, cp.z), cd * float(c.dir), kTurnHalf, dt)) { c.pos.y = lp.y; break; }
                c.turning = false; c.turn.on = false;
            }
            float lat_want = kLane;
            float v = traffic(c, dt, lat_want);
            if (c.call) v = police_on_call(c, dt, v, lat_want);      // (THE POLICE ON A CALL)
            if (c.bus) v = bus_speed(c, v, dt, lat_want);
            // (PEOPLE FIRST. Until 2026-12-04 not for a car with its siren on, "whom everybody hears" - and twice in two
            //  runs a police car at 20 m/s went through the people who walk from the bus to their work across the highway
            //  at (1675, 720): two and three struck at once. A siren clears CARS out of the way; for people it brakes.)
            if (space) {
                // (at the station's mouths and on its way in: slower for them, never stopped by this rule - there its own people
                //  stand at its doors and those of the car behind, and the site's look makes them step aside; stopped here it
                //  stood for good among them with the whole course behind it)
                const bool mouth = c.cs != Cruise || (site && (std::abs(sdiff(c.s, s_in)) < 40.0f || std::abs(sdiff(c.s, s_out)) < 40.0f));
                v = std::min(v, std::max(people_step(c.ppl_look, c.ppl_cap, c.ppl_held, *space, vs_box_of(c), glm::vec2(std::sin(c.yaw), -std::cos(c.yaw)), std::abs(c.speed), dt), mouth ? 1.2f : 0.0f));
            }
            float to_in = (s_in - c.s) * float(c.dir);
            if (to_in < 0.0f) to_in += road.length;
            if (c.dir > 0 && site) {
                if (to_in > kDecide + 30.0f && to_in < road.length - 30.0f) c.decided = false;
                if (!c.decided && c.cs == Cruise && to_in < kDecide) {
                    c.decided = true;
                    // (not the police, and nobody who is out passing somebody)
                    if (c.cls != Police && !c.bus && c.ov == 0 && rng.chance(0.38f) && kCarKind[car_kind(c.look)].station) plan_visit(c);      // (a truck does not fit)
                }
                // (off the throttle and on the brake in good time: 7 m/s where it turns in)
                if (c.cs == Approach) v = std::min(v, std::sqrt(49.0f + 2.0f * 1.9f * to_in));
            }
            if (c.cs == Approach && !c.driverless && (to_in <= std::abs(c.speed) * dt + 0.5f || to_in > road.length - 20.0f)) { begin_leg(c); break; }
            // (nor into a player who stands on its lane: it brakes in good time, and waits)
            for (const glm::vec3& wk : all_w) {
                if (std::abs(wk.x - c.pos.x) > 95.0f || std::abs(wk.z - c.pos.z) > 95.0f || std::abs(wk.y - c.pos.y) > 4.0f) continue;
                for (float a = 0.0f; a <= 90.0f; a += 3.0f) {
                    glm::vec3 q; glm::vec2 qf;
                    if (!lane_at(c, c.s + a * float(c.dir), q, qf, c.lat_cmd)) break;
                    if (glm::distance(glm::vec2(q.x, q.z), glm::vec2(wk.x, wk.z)) < 2.3f) { v = std::min(v, walker_speed(a)); break; }
                }
            }
            // (a bend ahead: down to the speed it can be taken at, in good time - the faster the
            //  driver, the further he has to look)
            {
                const float side = c.siren ? std::max(c.side, 5.0f) : c.side, sp = std::abs(c.speed);
                for (float d : { 25.0f, 50.0f, 80.0f, 120.0f, 170.0f, 230.0f, 300.0f }) {
                    if (d > 40.0f + sp * sp / 4.4f) break;
                    glm::vec3 p0, p1; glm::vec2 d0, d1;
                    if (!road.at(wrap_s(c.s + (d - 8.0f) * float(c.dir)), p0, d0) || !road.at(wrap_s(c.s + (d + 8.0f) * float(c.dir)), p1, d1)) break;
                    const float kappa = std::abs(d0.x * d1.y - d0.y * d1.x) / 16.0f;
                    if (kappa < 1e-4f) continue;
                    v = std::min(v, std::sqrt(side / kappa + 2.0f * 2.2f * std::max(d - 14.0f, 0.0f)));
                }
            }
            if (c.driverless || c.shaken > 0.0f) v = 0.0f;
            c.shaken = std::max(0.0f, c.shaken - dt);
            c.hard = !c.driverless && v < std::abs(c.speed) - 3.0f;                 // (far too fast for what is ahead: everything the brakes have)
            // (where it steers to moves across the road no faster than a driver changes lanes)
            {
                const float rate = (c.ov == 1 && c.ov_hole) ? 2.2f : c.ov ? std::clamp(0.6f + 0.07f * std::abs(c.speed), 1.0f, 1.7f) : std::clamp(0.3f + 0.06f * std::abs(c.speed), 0.4f, 1.3f);
                // (a bus into or out of its bay steers across as briskly as a bus does: the bay is only so long)
                const float rate_b = (c.bus && std::abs(lat_want - c.lat_cmd) > 1.2f) ? std::max(rate, 1.2f) : rate;
                c.lat_cmd += std::clamp(lat_want - c.lat_cmd, -rate_b * dt, rate_b * dt);
            }
            // (it looks further ahead the faster it goes: at 40 m/s seventeen metres is under half a second)
            const float look = std::clamp(std::abs(c.speed) * 0.75f, 5.0f, 30.0f);
            glm::vec3 tp; glm::vec2 tf;
            if (!lane_at(c, c.s + look * float(c.dir), tp, tf, c.lat_cmd)) break;
            c.reverse = false;
            drive(c, tp, v, dt);
            c.hard = false;
            c.pos.y = lp.y + (tp.y - lp.y) * std::min(1.0f, std::abs(c.speed) * dt / look);
            c.pose = (c.driverless || c.call_out) ? Pose::Park : Pose::Drive;      // (a police car whose officer is out at a scene: nobody at the wheel)
            break; }
        case OnPath: {
            // How far along its line it is: the nearest point of it, never backwards.
            const glm::vec3 ref = c.reverse ? c.rear : c.pos;
            for (int k = 0; k < 60 && c.along < c.path_len; ++k) {
                glm::vec3 d0;
                const glm::vec3 a = poly_at(c.path, c.along, d0), b = poly_at(c.path, std::min(c.along + 0.2f, c.path_len), d0);
                const glm::vec2 da(a.x - ref.x, a.z - ref.z), db(b.x - ref.x, b.z - ref.z);
                if (glm::dot(db, db) >= glm::dot(da, da)) break;
                c.along = std::min(c.along + 0.2f, c.path_len);
            }
            const float left = c.path_len - c.along;
            const bool last = c.leaving && c.legs.empty();          // the way out to the road: it does not stop at its end
            float v = c.reverse ? 1.8f : kSiteSpeed;
            if (last) v = std::min(9.0f, kSiteSpeed + std::max(0.0f, 14.0f - left) * 0.35f);
            else v = std::min(v, std::sqrt(2.0f * 1.2f * std::max(left, 0.0f)) + 0.25f);
            if (c.spook > 0.0f && c.v_base <= 0.0f) v = 0.0f;      // (THE CROWD: a shot near - it stops where it is, the driver ducks)
            // (nor into somebody on foot: it waits - a car's people excepted, they are at its doors)
            // (2026-12-01, "no ghosting. Never.": somebody it has waited for three seconds steps off its way, to the side he
            //  is nearer, clear of its outline - step_person "STEPPING ASIDE". After 20 s this rough look - a straight 8 m box
            //  ahead, which also meets people beside a curving way, sat on a bench - gives way to the exact one: THE GUARD
            //  (npc/vehicle_space.h; this world's people are in the space) lets it roll only where its outline touches nobody.
            //  Until then it drove on THROUGH whoever stood there.)
            for (Agent& o : agents) {
                if (o.kind != Kind::Person || o.hidden || o.car == me) continue;
                const glm::vec2 to(o.pos.x - c.pos.x, o.pos.z - c.pos.z);
                const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw)), r(std::cos(c.yaw), std::sin(c.yaw));
                const float ahead = glm::dot(to, f) * (c.reverse ? -1.0f : 1.0f);
                if (ahead > 0.0f && ahead < 8.0f && std::abs(to.x * f.y - to.y * f.x) < 1.55f && c.stuck < 20.0f) {
                    v = std::min(v, std::max(0.0f, (ahead - 3.6f) * 0.9f));
                    if (std::abs(c.speed) < 0.2f && c.stuck > 3.0f && o.aside <= 0.0f && o.pose != Pose::Sit && o.act == 0 && o.gone <= 0.0f) {
                        const float lat = glm::dot(to, r);
                        o.aside_dir = lat >= 0.0f ? r : -r;
                        o.aside_go = std::max(0.0f, 1.55f + 0.5f - std::abs(lat));
                        o.aside = 6.0f;
                    }
                }
            }
            // (nor into a player on foot: the same - after 20 s the guard, the players on foot being in the space)
            for (const glm::vec3& wk : all_w) {
                if (std::abs(wk.y - c.pos.y) > 4.0f) continue;
                const glm::vec2 to(wk.x - c.pos.x, wk.z - c.pos.z);
                const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
                const float ahead = glm::dot(to, f) * (c.reverse ? -1.0f : 1.0f);
                if (ahead > 0.0f && ahead < 8.0f && std::abs(to.x * f.y - to.y * f.x) < 1.55f && c.stuck < 20.0f)
                    v = std::min(v, std::max(0.0f, (ahead - 3.6f) * 0.9f));
            }
            if (c.driverless) v = 0.0f;
            // (not into another car on the site)
            for (const Agent& o : agents) {
                if (&o == &c || o.kind != Kind::Car || o.cs == Cruise || o.cs == Approach || o.cs == Parked) continue;
                const glm::vec2 to(o.pos.x - c.pos.x, o.pos.z - c.pos.z);
                const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
                const float ahead = glm::dot(to, f) * (c.reverse ? -1.0f : 1.0f);
                const float side = std::abs(to.x * f.y - to.y * f.x);
                const bool yield = o.cs == OnPath ? int(&o - agents.data()) < me && side < 1.7f : side < 1.2f;
                if (ahead > 0.5f && ahead < 8.0f && yield && c.stuck < 20.0f)
                    v = std::min(v, std::max(0.0f, (ahead - 5.5f) * 1.0f));
            }
            // (nor into a commuter's car: they use the station's parking aisle too - npc/commute.h)
            if (commute) {
                std::vector<glm::vec4> cn; commute->cars_near(c.pos, 10.0f, cn);
                const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
                for (const glm::vec4& o : cn) {
                    const glm::vec2 to(o.x - c.pos.x, o.y - c.pos.z);
                    const float ahead = glm::dot(to, f) * (c.reverse ? -1.0f : 1.0f);
                    if (ahead > 0.5f && ahead < 8.0f && std::abs(to.x * f.y - to.y * f.x) < 1.7f && c.stuck < 20.0f) v = std::min(v, std::max(0.0f, (ahead - 5.5f) * 1.0f));
                }
            }
            // (out on to the road: not in front of a car that is nearly there)
            if (last && left < 16.0f && left > 5.0f && c.stuck < 20.0f) {
                for (const Agent& o : agents) {
                    if (o.kind != Kind::Car || (o.cs != Cruise && o.cs != Approach) || o.dir <= 0) continue;
                    float gap = s_out - o.s;
                    if (gap < -25.0f) gap += road.length;
                    if (gap > -25.0f && gap < std::abs(o.speed) * 4.0f + 10.0f) v = std::min(v, std::max(0.0f, (left - 6.0f) * 0.8f));
                }
            }
            // (stood for twenty seconds: it goes, whoever is there - nothing may stand for good)
            c.stuck = std::abs(c.speed) < 0.15f && left > 0.5f ? c.stuck + dt : std::max(0.0f, c.stuck - dt * 4.0f);
            const float look = c.reverse ? 2.0f : std::clamp(std::abs(c.speed) * 0.7f, 1.9f, 8.0f);
            float straighten = 0.0f;
            if (!last && !c.reverse && left < 7.0f) {              // (the last metres to where it will stand)
                glm::vec3 d1;
                poly_at(c.path, std::min(c.along + 0.8f, c.path_len), d1);
                straighten = std::clamp(1.1f * wrap_pi(yaw_of(glm::vec2(d1.x, d1.z)) - c.yaw), -0.35f, 0.35f) * (1.0f - left / 7.0f);
            }
            drive(c, line_at(c.path, c.along + look, c.path_len), v, dt, straighten);
            { glm::vec3 d0; c.pos.y = poly_at(c.path, c.along, d0).y; }
            c.pose = c.driverless ? Pose::Park : Pose::Drive;
            if (!c.driverless && left <= (last ? 0.6f : 0.12f)) {
                if (!c.leaving) { arrive(c); }
                else if (!c.legs.empty()) { begin_leg(c); }
                else {                                   // back on the road
                    c.cs = Cruise; c.s = s_out; c.leaving = false; c.decided = true; c.reverse = false;
                    c.lat = c.lat_cmd = kLane; c.ov = 0; c.held = 0.0f;
                    if (c.stop >= 0) stops[size_t(c.stop)].user = -1;
                    if (c.bay >= 0) bays[size_t(c.bay)].user = -1;
                    c.stop = c.bay = -1;
                }
            }
            break; }
        case OnRoute: step_route(c, dt); break;       // (THE POLICE OFF THE COURSE)
        case Waiting: {
            c.speed = 0.0f; c.pose = Pose::Park;
            c.wait -= dt;
            if (c.out <= 0 && c.wait <= 0.0f) {
                // (a car at the near stop of a lane waits for the far stop to clear)
                bool blocked = false;
                if (c.stop >= 0 && stops[size_t(c.stop)].kind.back() == 'a') {
                    std::string far = stops[size_t(c.stop)].kind; far.back() = 'b';
                    for (const Place& s : stops) if (s.kind == far && s.user >= 0 && s.user != me && agents[size_t(s.user)].cs == Waiting) blocked = true;
                }
                if (!blocked && !c.legs.empty()) { c.leaving = true; begin_leg(c); }
                else if (c.legs.empty()) { c.cs = Parked; }
            }
            break; }
        }
    }

    // ---------------------------------------------------------------- THE COMMUTERS (npc/commute.h)
    // They see this world's cars (on the course: where along it and in which lane) and the players'.
    void step_commute() {
        { cost::Scope cs_(cost::Planner); planner.tick(); }      // (the plans that wait: so many nodes a step, in turn)
        if (!commute || commute->count() == 0) return;
        c_others.clear();
        for (const Agent& a : agents) {
            if (a.kind != Kind::Car || a.gone > 0.0f || a.hidden) continue;
            Commute::Other o; o.pos = a.pos; o.yaw = a.yaw; o.speed = a.speed;
            o.hl = kCarKind[car_kind(a.look)].half_l; o.hw = kCarKind[car_kind(a.look)].half_w;
            if (a.cs == Cruise || a.cs == Approach) { o.course = true; o.s = a.s; o.goff = a.lat * float(a.dir); o.v_s = a.speed * float(a.dir); }
            c_others.push_back(o);
        }
        for (const Obstacle& ob : obstacles) {
            Commute::Other o; o.pos = ob.pos; o.yaw = ob.yaw; o.speed = glm::length(glm::vec2(ob.vel.x, ob.vel.z)); o.hl = ob.half_l; o.hw = ob.half_w; o.hole = ob.hole;
            c_others.push_back(o);
        }
        commute->set_brain(&brain);
        commute->set_space(space);
        commute->set_planner(&planner);
        commute->step(kStep, c_others, walkers, hours);
    }
    // ---------------------------------------------------------------- THE CROWD (npc/crowd.h)
    // The rules are crowd.h's; here they are applied. Each step: the threats given since the last one
    // are heard (crowd_threats), fear spreads from those who run and falls with time, moods change
    // (crowd_tick), the curious are sent to the bodies (crowd_gather); then step_person lets crowd_step
    // move whoever the crowd has taken - running along the site's graph or over the land, crouched,
    // looking, standing in a ring - and when calm again it is given back its day (crowd_resume).
    static const char* role_name(Role r) {
        static const char* k[] = { "cashier", "cook", "server", "local", "traveller", "runner", "desk", "floater", "visitor", "crew", "guard", "pilot", "drill", "hiker", "bus rider" };
        return uint8_t(r) < sizeof(k) / sizeof(k[0]) ? k[r] : "?";
    }
    // Who the crowd's rules are for: somebody on foot who is there (not asleep, gone, in a car or on the
    // bus), and not a soldier at his duty - the runners, the guards, the drill squad keep their own.
    bool crowd_can(const Agent& a) const {
        if (a.kind != Kind::Person || a.asleep || a.gone > 0.0f || a.hidden || a.leave > 0.0f) return false;
        if (a.role == Runner || a.role == Guard || a.role == Drill || a.role == Officer) return false;
        if (a.role == Hiker && !a.hk_on) return false;
        if (a.role == Commuter && !(a.cm_state == 0 || a.cm_state == 1 || a.cm_state == 3 || a.cm_state == 4 || a.cm_state == 5)) return false;
        return true;
    }
    const BodyAt* body_of(uint32_t id) const { for (const BodyAt& b : bodies) if (b.id == id) return &b; return nullptr; }
    void crowd_set(Agent& a, Mood m) {
        if (m == a.mood) return;
        const int me = int(&a - agents.data());
        clog << "person " << me << " (" << role_name(a.role) << ") " << mood_name(a.mood) << " -> " << mood_name(m) << " fear " << int(a.fear * 100.0f + 0.5f) << "%\n";
        a.mood = m; a.mood_t = 0.0f; a.manner = 0;
        if (m == Mood::Flee && a.taken) crowd_flee(a);
        if (m != Mood::Gather) { a.body = 0; a.ring = -1; }
    }
    // Taken from what it was doing: up from a seat, the place given up, the tasks dropped.
    void crowd_take(Agent& a) {
        if (a.pose == Pose::Sit || a.act == uint8_t(Act::SitDown) || a.act == uint8_t(Act::StandUp)) {
            if (a.seat >= 0) { const glm::vec3 sp = seat_stand_point(a.seat); a.pos = (glm::distance(a.from, sp) < 1.6f) ? a.from : sp; }
            else if (glm::dot(a.from, a.from) > 1.0f && glm::distance(a.from, a.pos) < 1.6f) a.pos = a.from;
        }
        a.act = 0; a.act_t = 0.0f; a.placed = 0;               // (what it had set down stays where it was)
        release(a);
        a.tasks.clear(); a.route.clear();
        a.pose = Pose::Stand; a.style = 0; a.stall_t = 0.0f; a.stall_d = 1e9f;
        if (a.role == Commuter && a.cm_state == 1) {           // (the seat on the bus it was walking to: given up)
            if (a.cm_bus >= 0 && a.cm_seat >= 0) agents[size_t(a.cm_bus)].bus_seats &= ~(1u << a.cm_seat);
            a.cm_bus = -1; a.cm_seat = -1; a.cm_state = 5;
        }
        a.taken = true;
    }
    // Calm again: its day goes on - the site's people think afresh (back to the till, the desk, the
    // car), a bus rider walks back to the stop, a hiker on to where he was going.
    void crowd_resume(Agent& a) {
        a.taken = false; a.body = 0; a.ring = -1; a.free_run = false;
        a.tasks.clear(); a.route.clear(); a.at_node = -1;
        a.pose = Pose::Stand; a.style = 0; a.speed = a.walk_v = 0.0f; a.aim = glm::vec3(0.0f);
        if (a.role == Commuter && a.cm_state == 0) a.cm_state = 5;
        if (a.role == Hiker) a.hk_wait = 0.0f;
    }
    // WHERE TO RUN. On a site (a node of it within 12 m): to a node further from the threat than it is
    // now, not past the threat, 6 - 90 m off; the best by how much further from the threat it is, how
    // little running it takes and how near the straight way from the threat it lies (each person with an
    // angle of his own off that way - a group spreads); of the four best, the one most out of the
    // threat's line (the hearing probe: behind a building, inside) wins. On the open land: 35 - 55 m
    // away over the land (crowd_run_free steers round what cannot be crossed - roads, water, cliffs).
    // Nowhere to go: it hides where it is.
    void crowd_flee(Agent& a) {
        const int me = int(&a - agents.data());
        a.route.clear(); a.free_run = false; a.safe = a.pos;
        const glm::vec2 p(a.pos.x, a.pos.z), th(a.threat.x, a.threat.z);
        glm::vec2 away = p - th; const float dthr = glm::length(away);
        away = dthr > 0.1f ? away / dthr : glm::vec2(-std::sin(a.yaw), std::cos(a.yaw));
        const float off = (crowd::hash01(uint32_t(me), uint32_t(n_threats)) - 0.5f) * 1.3f;
        const glm::vec2 way(away.x * std::cos(off) - away.y * std::sin(off), away.x * std::sin(off) + away.y * std::cos(off));
        const int here = nearest_node(a.pos, a.zone ? int(a.zone) : -1);
        if (here >= 0 && glm::distance(glm::vec2(nodes[size_t(here)].p.x, nodes[size_t(here)].p.z), p) < 12.0f) {
            const uint8_t z = nodes[size_t(here)].zone;
            std::vector<std::pair<float, int>> cand;
            for (size_t i = 0; i < nodes.size(); ++i) {
                if (nodes[i].zone != z) continue;
                const glm::vec2 q(nodes[i].p.x, nodes[i].p.z);
                const float dn = glm::distance(q, p);
                if (dn < 6.0f || dn > 90.0f) continue;
                const float dq = glm::distance(q, th);
                if (dq < dthr + 6.0f) continue;
                const glm::vec2 dir = (q - p) / dn;
                if (glm::dot(dir, away) < -0.1f) continue;
                cand.push_back({ dq - 0.5f * dn + 8.0f * glm::dot(dir, way), int(i) });
            }
            std::sort(cand.begin(), cand.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
            if (cand.size() > 4) cand.resize(4);
            if (hearing) for (auto& c : cand) { c.first += 0.8f * std::min(hearing(a.threat, nodes[size_t(c.second)].p + glm::vec3(0.0f, 1.6f, 0.0f)), 30.0f); ++n_probes; }
            std::sort(cand.begin(), cand.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
            for (const auto& c : cand) {
                std::vector<int> r = route(here, c.second);
                if (r.empty()) continue;
                a.route = r;
                if (glm::distance(a.pos, nodes[size_t(here)].p) > 0.5f) a.route.push_back(here);
                a.safe = nodes[size_t(c.second)].p;
                return;
            }
            return;                                            // (nowhere: hides where it is)
        }
        if (!ground_h) return;
        a.free_run = true;
        const float r = crowd::hash01(uint32_t(me), 91u) * 20.0f + 35.0f;
        a.safe = glm::vec3(p.x + way.x * r, a.pos.y, p.y + way.y * r);
    }
    float run_speed(const Agent& a) const { return 3.4f + 1.3f * crowd::hash01(a.look, 7u); }
    // Over the land at a run, round what cannot be crossed (as a hiker steers). True: there (or cornered).
    bool crowd_run_free(Agent& a, glm::vec3 to, float dt, float v) {
        auto ok = [&](float x, float z) { return !ground_ok || ground_ok(x, z); };
        glm::vec2 p(a.pos.x, a.pos.z);
        const glm::vec2 d = glm::vec2(to.x, to.z) - p;
        const float dl = glm::length(d);
        if (dl < (v > 2.0f ? 1.5f : 0.35f)) { a.speed = a.walk_v = 0.0f; a.pose = Pose::Stand; return true; }
        const glm::vec2 want = d / dl;
        glm::vec2 dir = want; bool found = false;
        for (int k = 0; k < 7 && !found; ++k) {
            const float t = k == 0 ? 0.0f : 0.5f * float((k + 1) / 2) * ((k & 1) ? 1.0f : -1.0f);
            const glm::vec2 c(want.x * std::cos(t) - want.y * std::sin(t), want.x * std::sin(t) + want.y * std::cos(t));
            if (ok(p.x + c.x * 2.5f, p.y + c.y * 2.5f) && ok(p.x + c.x * 6.0f, p.y + c.y * 6.0f)) { dir = c; found = true; }
        }
        if (!found) { a.speed = a.walk_v = 0.0f; a.pose = Pose::Stand; return true; }
        a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(yaw_of(dir) - a.yaw), -4.0f * dt, 4.0f * dt));
        a.walk_v += std::clamp(std::min(v, 0.4f + dl * 1.5f) - a.walk_v, -4.0f * dt, 5.0f * dt);
        p += glm::vec2(std::sin(a.yaw), -std::cos(a.yaw)) * (a.walk_v * dt);
        a.pos = glm::vec3(p.x, ground_h ? stop_floor(p, ground_h(p.x, p.y)) : a.pos.y, p.y);
        a.speed = a.walk_v; a.pose = a.walk_v > 2.0f ? Pose::Run : Pose::Walk; a.style = 0;
        { a.ped = true; a.ped_at = a.pos; }                            // (the traffic brakes for somebody running near the road)
        return false;
    }
    // The person's step while the crowd has it. False: not the crowd's (step_person goes on as ever).
    bool crowd_step(Agent& a, float dt) {
        if (a.mood == Mood::Calm || !crowd_can(a)) { a.rising = false; return false; }
        if (!a.taken) {
            // (somebody who only looks up from a seat or a job stays at it; getting into or out of a car or
            //  a seat is finished first)
            if (a.mood == Mood::Alert && (a.pose == Pose::Sit || a.pose == Pose::Work || a.act != 0)) return false;
            if (a.act == uint8_t(Act::CarEnter) || a.act == uint8_t(Act::CarExit)) return false;
            // UP FROM THE SEAT FIRST (2026-12-02): somebody sitting, or sitting down, who runs, hides or goes to
            // look was put on his feet beside the seat in one step - the seat pose to a standing run in a frame.
            // Now he gets up: the StandUp act at twice its pace (a sit-down under way turns round where it is),
            // then the crowd has him.
            if (!a.rising && ((a.pose == Pose::Sit && a.act == 0) || a.act == uint8_t(Act::SitDown))) {
                const glm::vec3 seat = a.act == uint8_t(Act::SitDown) ? a.aim : a.pos;
                if (a.seat >= 0 && (glm::dot(a.from, a.from) < 1.0f || glm::distance(a.from, seat) > 1.6f)) {
                    a.from = seat_stand_point(a.seat); a.from.y = nodes[size_t(std::max(seats[size_t(a.seat)].node, 0))].p.y;
                }
                const float u = a.act == uint8_t(Act::SitDown) ? std::clamp(a.act_t / kActTime[int(Act::SitDown)], 0.0f, 1.0f) : 1.0f;
                if (glm::dot(a.from, a.from) > 1.0f && glm::distance(a.from, seat) < 1.6f) {
                    a.act = uint8_t(Act::StandUp); a.act_t = (1.0f - u) * kActTime[int(Act::StandUp)];
                    a.aim = seat; a.pos = a.from; a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; a.rising = true;
                }
            }
            if (a.rising && a.act != uint8_t(Act::StandUp)) a.rising = false;
            if (a.rising) {
                a.act_t += 2.0f * dt;
                if (a.act_t < kActTime[int(Act::StandUp)]) return true;
                a.rising = false;
            }
            crowd_take(a);
            if (a.mood == Mood::Flee) crowd_flee(a);
        }
        const glm::vec2 to_th(a.threat.x - a.pos.x, a.threat.z - a.pos.z);
        switch (a.mood) {
        case Mood::Alert:              // (stops, turns to the sound, looks; the first seconds startled)
            a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; a.style = 0;
            a.manner = a.mood_t < 3.0f ? 1 : 0;
            if (glm::dot(to_th, to_th) > 0.01f) turn_to(a, yaw_of(to_th), dt);
            break;
        case Mood::Hide:               // (down where it is, the back to the threat)
            a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; a.style = 0; a.manner = 0;
            if (glm::dot(to_th, to_th) > 0.01f) turn_to(a, yaw_of(-to_th), dt);
            break;
        case Mood::Flee: {
            const float v = run_speed(a);
            bool there = false;
            if (!a.route.empty()) {
                bool arrived = false;
                walk_toward(a, nodes[size_t(a.route.back())].p, dt, arrived, 0.8f, v);
                if (arrived) { a.at_node = a.route.back(); a.route.pop_back(); there = a.route.empty(); }
            } else if (a.free_run) there = crowd_run_free(a, a.safe, dt, v);
            else there = true;
            // (held up - a car, a wall, a crowd in a doorway - for kFleeStuck s: it hides where it is)
            a.stuck_t = a.speed < 0.4f ? a.stuck_t + dt : 0.0f;
            if (a.stuck_t > crowd::kFleeStuck) { there = true; clog << "person " << int(&a - agents.data()) << " cannot run on: hides where it is\n"; }
            if (there) { a.speed = a.walk_v = 0.0f; a.pose = Pose::Stand; a.route.clear(); a.free_run = false; a.stuck_t = 0.0f; crowd_set(a, Mood::Hide); }
            break; }
        case Mood::Gather: {
            const BodyAt* b = body_of(a.body);
            if (!b) { a.stay = 0.0f; a.pose = Pose::Stand; a.speed = 0.0f; break; }
            glm::vec2 room(0.0f); float rd = crowd::kMakeRoom;
            for (const glm::vec3& m : make_room) { const float d = glm::distance(glm::vec2(m.x, m.z), glm::vec2(b->pos.x, b->pos.z)); if (d < rd) { rd = d; room = glm::vec2(m.x - b->pos.x, m.z - b->pos.z); } }
            if (glm::dot(room, room) > 1e-6f) room = glm::normalize(room);
            glm::vec3 slot = crowd::ring_slot(b->pos, a.ring, b->id, room);
            const float r = glm::distance(glm::vec2(slot.x, slot.z), glm::vec2(b->pos.x, b->pos.z));
            a.manner = crowd::ring_manner(a.ring, b->id, r, glm::dot(room, room) > 0.0f);
            const bool on_land = a.role == Hiker || a.role == Commuter || nearest_node(a.pos, a.zone ? int(a.zone) : -1) < 0
                              || glm::distance(nodes[size_t(nearest_node(a.pos, a.zone ? int(a.zone) : -1))].p, a.pos) > 15.0f;
            slot.y = on_land && ground_h ? stop_floor(glm::vec2(slot.x, slot.z), ground_h(slot.x, slot.z)) : a.pos.y;
            bool arrived = false;
            if (glm::distance(glm::vec2(slot.x, slot.z), glm::vec2(a.pos.x, a.pos.z)) > 0.45f) {
                if (on_land) arrived = crowd_run_free(a, slot, dt, 1.3f);
                else walk_toward(a, slot, dt, arrived, 0.1f);
            } else arrived = true;
            if (arrived) {
                const glm::vec2 to_b(b->pos.x - a.pos.x, b->pos.z - a.pos.z);
                a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f;
                if (glm::dot(to_b, to_b) > 0.01f) turn_to(a, yaw_of(to_b), dt);
                a.style = a.manner == kRingWatch ? 7 : a.manner == kRingPhone ? 3 : a.manner == kRingPoint ? 5 : 0;
                a.aim = b->pos + glm::vec3(0.0f, 0.2f, 0.0f);
            }
            break; }
        default: break;
        }
        return true;
    }
    // The threats given since the last step, heard by everybody near.
    void crowd_threats() {
        for (const Threat& t : threats_in) {
            ++n_threats;
            const bool gun = t.kind == ThreatKind::Shot || t.kind == ThreatKind::Blast;
            if (gun) for (BodyAt& b : bodies) if (glm::distance(b.pos, t.pos) < 200.0f) b.last_shot = clock;
            // WHERE IT COMES FROM (one source: the same place within 10 m, heard again within 3 s). A burst's next
            // rounds within 0.8 s of the last full hearing only keep the fear up - no new hearing for each - and a
            // source that has gone on for kBurstHold s frightens only those it is close to (kFlee): got used to.
            Src* src = nullptr;
            for (Src& s : srcs) if (glm::distance(s.p, t.pos) < 10.0f && clock - s.last < 3.0f) { src = &s; break; }
            if (!src) { srcs.push_back({ t.pos, clock, -1e9f, clock }); src = &srcs.back(); }
            src->last = clock;
            const bool old_burst = clock - src->t0 > crowd::kBurstHold;
            if (t.kind == ThreatKind::Shot && clock - src->full < 0.8f) {
                if (!old_burst)
                    for (Agent& a : agents) if (a.kind == Kind::Person && a.fear > 0.05f && glm::distance(a.threat, t.pos) < 12.0f) { a.since = 0.0f; a.fear = std::min(1.0f, a.fear + 0.02f); }
                continue;
            }
            src->full = clock;
            // (a blast high in the sky - flak, a rocket's stage - makes people look up, not run)
            const bool air = t.kind == ThreatKind::Blast && ground_h && t.pos.y - ground_h(t.pos.x, t.pos.z) > crowd::kAirBurst;
            const float reach = t.kind == ThreatKind::Blast ? 2500.0f : t.kind == ThreatKind::Shot ? 1200.0f : t.kind == ThreatKind::Crash ? 300.0f : 80.0f;
            std::vector<std::pair<float, int>> near;
            for (size_t i = 0; i < agents.size(); ++i) {
                const Agent& a = agents[i];
                if (!crowd_can(a)) continue;
                const float d = glm::distance(a.pos, t.pos);
                if (d < reach) near.push_back({ d, int(i) });
            }
            std::sort(near.begin(), near.end());
            int heard = 0, probes = 0;
            for (size_t k = 0; k < near.size(); ++k) {
                Agent& a = agents[size_t(near[k].second)];
                const glm::vec3 ear = a.pos + glm::vec3(0.0f, 1.6f, 0.0f);
                // (the nearest 48 are asked what is between; further ones are taken as half hidden)
                const float loss = !hearing ? 0.0f : k < 48 ? (++probes, hearing(t.pos, ear)) : 10.0f;
                float f = crowd::fear_of(t.kind, t.loud, glm::distance(ear, t.pos), loss);
                if (air) f = std::min(f, crowd::kCrashMax);
                if (old_burst && f < crowd::kFlee) continue;          // (a gun that has gone on for long: only who it is close to is frightened anew)
                if (f < 0.01f || !crowd::rearms(a.fear, f) || (a.numb > 0.0f && f < crowd::kFlee)) continue;      // (much weaker than the fear it has, or worn out lately: got used to)
                ++heard;
                const glm::vec3 was = a.threat;
                a.fear = crowd::add_fear(a.fear, f); a.since = 0.0f; a.threat = t.pos;
                if (f >= crowd::kFlee) { a.close_t = 0.0f; a.numb = 0.0f; }      // (close: it counts, used to it or not)
                const Mood m = crowd::react(a.fear, a.mood == Mood::Gather ? Mood::Calm : a.mood);
                if (m != a.mood && !(a.mood == Mood::Gather && m == Mood::Calm)) crowd_set(a, m);
                else if (a.mood == Mood::Flee && a.taken && glm::distance(was, t.pos) > 15.0f) crowd_flee(a);      // (from somewhere else now)
            }
            n_probes += probes;
            // the drivers: on the road the foot goes down; on the site they stop and duck
            int spooked = 0;
            if (gun) {
                const float cr = t.kind == ThreatKind::Blast ? 400.0f : 150.0f;
                for (Agent& c : agents) {
                    if (c.kind != Kind::Car || c.gone > 0.0f || c.driverless || c.hidden || glm::distance(c.pos, t.pos) > cr) continue;
                    if (c.cs == Cruise || c.cs == Approach) { if (c.spook <= 0.0f) { c.v_base = c.v_want; c.v_want = c.v_base * 1.3f; } c.spook = 20.0f; ++spooked; }
                    else if (c.cs == OnPath) { if (c.v_base > 0.0f) c.v_want = c.v_base; c.spook = 15.0f; c.v_base = 0.0f; ++spooked; }
                }
                if (commute) commute->scare(t.pos, t.kind == ThreatKind::Blast ? 500.0f : 180.0f, 25.0f);
            }
            static const char* kKind[4] = { "shot", "blast", "crash", "fall" };
            clog << "threat " << kKind[int(t.kind) & 3] << " at (" << int(t.pos.x) << ", " << int(t.pos.z) << "): " << near.size() << " within " << int(reach) << " m, " << heard << " frightened, " << probes << " probes, " << spooked << " drivers spooked\n";
        }
        threats_in.clear();
        srcs.erase(std::remove_if(srcs.begin(), srcs.end(), [&](const Src& s) { return clock - s.last > 3.0f; }), srcs.end());
    }
    // Fear spreads, falls; moods follow.
    void crowd_tick(float dt) {
        clock += dt;
        // (who sees somebody run takes on part of his fear - twice a second)
        if (steps % 5 == 0) {
            std::vector<int> run;
            for (size_t i = 0; i < agents.size(); ++i) if (agents[i].mood == Mood::Flee && agents[i].taken && agents[i].fear > 0.3f && agents[i].speed > 1.5f) run.push_back(int(i));
            for (int r : run)
                for (Agent& o : agents) {
                    if (&o == &agents[size_t(r)] || o.mood == Mood::Flee || o.mood == Mood::Hide || !crowd_can(o) || o.numb > 0.0f) continue;
                    const float d = glm::distance(o.pos, agents[size_t(r)].pos);
                    const float f = crowd::spread(agents[size_t(r)].fear, d);
                    if (f <= o.fear + 0.05f) continue;
                    o.fear = f; o.since = 0.0f; o.threat = agents[size_t(r)].threat;
                    const Mood m = crowd::react(o.fear, o.mood == Mood::Gather ? Mood::Calm : o.mood);
                    if (m != o.mood && !(o.mood == Mood::Gather && m == Mood::Calm)) { clog << "  (seen running: person " << r << ")\n"; crowd_set(o, m); }
                }
        }
        for (Agent& a : agents) {
            if (a.kind != Kind::Person) continue;
            if (a.mood == Mood::Calm && a.fear <= 0.0f) { a.numb = std::max(0.0f, a.numb - dt); a.afraid_t = 0.0f; continue; }
            if (!crowd_can(a)) { a.mood = Mood::Calm; a.fear = 0.0f; a.taken = false; a.body = 0; a.ring = -1; continue; }
            a.since += dt; a.mood_t += dt; a.close_t += dt; a.numb = std::max(0.0f, a.numb - dt);
            a.afraid_t = (a.mood == Mood::Calm || a.mood == Mood::Gather) ? 0.0f : a.afraid_t + dt;
            a.fear = crowd::decay(a.fear, dt, a.since);
            if (a.fear < 0.01f) a.fear = 0.0f;
            Mood n = crowd::next_mood(a.mood, a.fear, a.mood_t, false);
            // (WORN OUT: afraid long enough with nothing close - calm, whatever else it still hears)
            if (crowd::worn_out(a.afraid_t, a.close_t)) {
                clog << "person " << int(&a - agents.data()) << " (" << role_name(a.role) << ") worn out after " << int(a.afraid_t) << " s " << mood_name(a.mood) << ": calm\n";
                a.fear = 0.0f; n = Mood::Calm; a.numb = crowd::kNumb;
            }
            if (a.mood == Mood::Gather) { a.stay -= dt; if (a.stay <= 0.0f || !body_of(a.body)) { n = Mood::Calm; a.looked = a.body; } }      // (looked: it does not come back to the same body)
            if (n != a.mood) {
                crowd_set(a, n);
                if (n == Mood::Calm && a.taken) crowd_resume(a);
            }
        }
    }
    // THE CURIOUS: once a second, a body whose time has come gets one more of those near it.
    void crowd_gather() {
        if (steps % 10 != 0) return;
        for (BodyAt& b : bodies) {
            const int lim = crowd::gather_limit(clock - b.t0, b.delay, clock - b.last_shot);
            if (lim <= 0 || clock < b.next) continue;
            int have = 0;
            for (const Agent& a : agents) have += (a.kind == Kind::Person && a.mood == Mood::Gather && a.body == b.id) ? 1 : 0;
            if (have >= lim) continue;
            int best = -1; float bd = crowd::kGatherReach;
            for (size_t i = 0; i < agents.size(); ++i) {
                const Agent& a = agents[i];
                if (!crowd_can(a) || a.fear > 0.15f || !(a.mood == Mood::Calm || a.mood == Mood::Alert) || a.looked == b.id) continue;
                if (a.act == uint8_t(Act::CarEnter) || a.act == uint8_t(Act::CarExit) || (a.role == Commuter && a.cm_state == 1)) continue;
                const float d = glm::distance(a.pos, b.pos);
                if (d < bd) { bd = d; best = int(i); }
            }
            if (best < 0) continue;
            Agent& a = agents[size_t(best)];
            a.fear = 0.0f;
            crowd_set(a, Mood::Gather);
            a.body = b.id; a.ring = b.slots++; a.stay = crng.range(crowd::kStayMin, crowd::kStayMax);
            b.next = clock + crng.range(2.0f, 6.0f);
            clog << "person " << best << " (" << role_name(a.role) << ") comes to look at body " << b.id << " (" << int(bd) << " m off, place " << a.ring << ", " << (have + 1) << " of " << lim << " now)\n";
        }
    }
    // ---------------------------------------------------------------- the step
    // SHOWN OVER ITS OWN INTERVAL (THE BRAIN, npc/brain.h). An agent that is stepped every second moves a second's way
    // in one step of the world. What is SHOWN of it (the views, the state the host sends) goes that way evenly, over
    // as many steps as the stretch stood for - it is shown a little in the past, as every view already is between two
    // steps. A level changes only when the agent is stepped, and then what is shown starts from where it is shown
    // NOW: nothing ever jumps when an agent is promoted - shown behind where it is, it catches up at a quarter more
    // than its speed. An agent stepped every step is shown where it is (as before the brain). A change that is no
    // movement (hidden, an act begun, sat down, put somewhere) is shown at once.
    void show(View& v, size_t i, bool stepped, int every) {
        if (shown.size() <= i) shown.resize(i + 1);
        Shown& s = shown[i];
        const bool sit = v.pose == Pose::Sit;
        ++s.since;
        const bool moved = v.pos != s.to || v.yaw != s.yaw_to;
        if (stepped || moved || !s.have) {
            const float f0 = std::min(1.0f, float(s.k) / float(std::max<int>(s.n, 1)));
            const glm::vec3 now = glm::mix(s.from, s.to, f0);
            const float yaw_now = wrap_pi(s.yaw_from + wrap_pi(s.yaw_to - s.yaw_from) * f0);
            const float dt_own = float(std::max<int>(s.since, 1)) * kStep;
            const float jump = std::max(8.0f, std::abs(v.speed) * dt_own * 1.5f + 2.0f);
            const bool cut = !s.have || v.hidden || s.hidden || v.kind != s.kind || (v.kind == Kind::Person && (uint8_t(v.act) != s.act || sit != s.sit)) || glm::distance(v.pos, s.to) > jump;
            const bool lag = s.k < s.n;                            // (what is shown had not arrived where the agent was)
            if (cut || (every <= 1 && s.since <= 1 && !lag)) { s.from = s.to = v.pos; s.yaw_from = s.yaw_to = v.yaw; s.n = 1; s.k = 1; }
            else {
                int n = std::max(every, int(s.since));
                if (lag) n = std::max(n, int(std::ceil(glm::distance(now, v.pos) / (1.25f * std::max(std::abs(v.speed), 0.5f) * kStep + 0.05f))));
                s.from = now; s.yaw_from = yaw_now; s.to = v.pos; s.yaw_to = v.yaw;
                s.n = int16_t(std::clamp(n, 1, 60)); s.k = 1;
            }
            if (stepped || !s.have) s.since = 0;
            s.have = true;
        } else if (s.k < s.n) ++s.k;
        s.hidden = v.hidden; s.kind = v.kind; s.act = uint8_t(v.act); s.sit = sit;
        if (s.n > 1) {
            const float f = std::min(1.0f, float(s.k) / float(s.n));
            v.pos = glm::mix(s.from, s.to, f);
            v.yaw = wrap_pi(s.yaw_from + wrap_pi(s.yaw_to - s.yaw_from) * f);
        }
    }
    void snapshot(std::vector<View>& out) {
        out.resize(agents.size());
        for (size_t i = 0; i < agents.size(); ++i) {
            const Agent& a = agents[i];
            View& v = out[i];
            v.id = uint16_t(i); v.kind = a.kind; v.pose = a.pose; v.look = a.look; v.hidden = a.hidden;
            v.pos = a.pos; v.yaw = a.yaw; v.speed = a.speed;
            v.car = (a.kind == Kind::Person && a.car >= 0) ? uint16_t(a.car) : kNoCar; v.seat = uint8_t(a.car_seat);
            v.act = Act(a.act); v.act_t = a.act_t; v.aim = a.aim; v.style = a.style;
            v.item = uint8_t((a.item & 15) | (a.placed << 4));
            v.mood = a.kind == Kind::Person ? mood_byte(a.mood, a.manner) : 0;
            if (a.kind == Kind::Car) v.style = uint8_t((a.cls == Police ? kCarPolice : 0) | (a.siren ? kCarSiren : 0) | (a.ov ? kCarOvertaking : 0) | (a.bus ? kCarBus : 0) | (a.bus && a.bus_wait > 0.0f ? kCarBusDoors : 0) | (a.lights ? kCarLights : 0));
        }
        // (the commuters: from number kMaxAgents on, the numbers between unused - hidden)
        if (commute && commute->count() > 0) {
            View none; none.hidden = true; none.pos = glm::vec3(0.0f, -20000.0f, 0.0f);
            for (size_t i = out.size(); i < size_t(kMaxAgents); ++i) { none.id = uint16_t(i); out.push_back(none); }
            out.resize(size_t(kMaxAgents));
            commute->views(out, kMaxAgents);
        }
        // (what is shown of each: over its own interval)
        for (size_t i = 0; i < out.size(); ++i) {
            if (i < agents.size()) show(out[i], i, i < aslot.size() && brain.due(aslot[i]), i < aslot.size() ? brain.every(aslot[i]) : 1);
            else if (i >= size_t(kMaxAgents) && commute) { int every = 1; const bool st = commute->shown(int(i - size_t(kMaxAgents)) / 2, every); show(out[i], i, st, every); }
        }
    }
    void step() {
        cost::note_step();
        {   // THE BRAIN: where everybody is and what his state allows; who is stepped in this step, and with how much time
            cost::Scope cs_(cost::Brain);
            brain_place();
            brain.begin_step();
            if (cost::on()) { const Brain::Counts& bc = brain.counts(); cost::note_levels(bc.level[0], bc.level[1], bc.level[2], bc.level[3], bc.full_unseen); }
        }
        { cost::Scope cs_(cost::Space);
        build_things();
        peds.clear();                                             // (those on foot near the road, as each said at his own last step - THE BRAIN: not everybody is stepped in every step)
        for (const Agent& a : agents) if (a.kind == Kind::Person && a.ped) peds.push_back(a.ped_at);
        all_w = walkers; all_w.insert(all_w.end(), peds.begin(), peds.end());
        for (const Agent& a : agents) vs_publish(a);              // (where each car stands now: npc/vehicle_space.h)
        if (space) {                                              // (somebody the guard kept a vehicle - any system's - from touching steps off its way)
            std::vector<std::pair<uint32_t, uint32_t>> as;
            space->take_asides(0u, uint32_t(agents.size()), as);
            for (const auto& [pk, vk] : as) {
                Agent& o = agents[vs_index(pk)];
                const VBox* v = space->get(vk);
                if (!v || o.kind != Kind::Person || o.hidden || o.aside > 0.0f || o.pose == Pose::Sit || o.act != 0) continue;
                const float lat = glm::dot(glm::vec2(o.pos.x, o.pos.z) - v->c, v->right());
                o.aside_dir = lat >= 0.0f ? v->right() : -v->right();
                o.aside_go = std::max(0.0f, v->hw + 0.7f - std::abs(lat));
                o.aside = 5.0f;
            }
        }
        }
        { cost::Scope cs_(cost::Traffic);
        for (size_t i = 0; i < agents.size(); ++i) { Agent& a = agents[i]; if (a.kind == Kind::Car && brain.due(aslot[i])) { step_car(a, brain.dt(aslot[i])); vs_publish(a); } }
        }
        { cost::Scope cs_(cost::Commuters); step_commute(); }
        wake_zones();
        if (space) { vs_prev.resize(agents.size()); for (size_t i = 0; i < agents.size(); ++i) vs_prev[i] = agents[i].pos; }      // (where everybody stood before this step: keep_out_of_vehicles)
        { cost::Scope cs_(cost::Crowd); crowd_threats(); crowd_tick(kStep); crowd_gather(); }      // (THE CROWD)
        cost::Scope cs_(cost::People);
        for (size_t i = 0; i < agents.size(); ++i) { Agent& a = agents[i]; if (a.kind == Kind::Person && brain.due(aslot[i])) step_person_at(a, brain.dt(aslot[i])); }
        // (and once more when everybody has moved: somebody who got up from a seat, or out of a
        //  car, stands where a walker was passing - the walker steps clear)
        for (size_t i = 0; i < agents.size(); ++i) { Agent& a = agents[i]; if (a.kind == Kind::Person && brain.due(aslot[i]) && !a.hidden && a.gone <= 0.0f && a.pose == Pose::Walk && !(a.role == Commuter && (a.cm_state == 6 || a.cm_state == 7))) keep_apart(a); }      // (not those inside a bus: they would be put out of its outline)
        if (space) {                               // (the other systems' vehicles too, and then where everybody stands: npc/vehicle_space.h)
            for (size_t i = 0; i < agents.size(); ++i) if (Agent& a = agents[i]; brain.due(aslot[i]))
                if (a.kind == Kind::Person && !a.hidden && a.gone <= 0.0f && !a.asleep && a.pose != Pose::Sit && (a.act == 0 || a.act == uint8_t(Act::PutDown) || a.act == uint8_t(Act::PickUp)) && !(a.role == Commuter && (a.cm_state == 6 || a.cm_state == 7))) keep_out_of_vehicles(a);
            for (const Agent& a : agents) vs_publish_person(a);
        }
        ++steps;
    }
};

World::World() : d_(new Impl) {}
World::~World() { delete d_; }

bool World::load_site(const std::string& nav_file, glm::vec3 origin) {
    std::ifstream f(nav_file);
    if (!f) return false;
    d_->origin = origin;
    const bool ok = d_->parse(f);
    d_->link_road();
    if (ok) { source_.sites.clear(); source_.sites.push_back({ nav_file, origin }); }
    return ok;
}
bool World::load_site_text(const std::string& text, glm::vec3 origin) {
    std::istringstream f(text);
    d_->origin = origin;
    const bool ok = d_->parse(f);
    d_->link_road();
    return ok;
}
bool World::add_site(const std::string& nav_file, glm::vec3 origin) {
    std::ifstream f(nav_file);
    if (!f || d_->zones.size() >= 250) return false;
    const glm::vec3 keep = d_->origin;
    d_->origin = origin;
    const bool ok = d_->parse(f, uint8_t(d_->zones.size() + 1));
    d_->origin = keep;
    if (ok) source_.sites.push_back({ nav_file, origin });
    return ok;
}
bool World::add_site_text(const std::string& text, glm::vec3 origin) {
    std::istringstream f(text);
    if (d_->zones.size() >= 250) return false;
    const glm::vec3 keep = d_->origin;
    d_->origin = origin;
    const bool ok = d_->parse(f, uint8_t(d_->zones.size() + 1));
    d_->origin = keep;
    return ok;
}
void World::set_eyes(const std::vector<glm::vec3>& at) { d_->eyes = at; d_->eye_dirs.clear(); }
void World::set_eye_dirs(const std::vector<glm::vec2>& fwd) { d_->eye_dirs = fwd; }
Brain& World::brain() { return d_->brain; }
int World::level(int id) const {
    const Impl& w = *d_;
    if (id >= 0 && size_t(id) < w.aslot.size()) return int(w.brain.level(w.aslot[size_t(id)]));
    if (id >= kMaxAgents && w.commute) return w.commute->level((id - kMaxAgents) / 2);
    return 0;
}
void World::set_road(Road road) { d_->road = std::move(road); d_->link_road(); }
const Road& World::road() const { return d_->road; }

void World::populate(uint32_t seed, int traffic) {
    Impl& w = *d_;
    w.rng.s = seed ? seed : 1u;
    w.agents.clear(); w.steps = 0; w.acc = 0.0f; w.is_replica = false;
    w.brain.clear(); w.aslot.clear(); w.zone_slot.clear(); w.shown.clear();      // (THE BRAIN: everybody's slot anew - the commuters' with them, Commute::populate)
    w.n_overtakes = w.n_given_up = 0; w.obs_at.clear(); w.things.clear();
    for (auto* v : { &w.seats, &w.spots, &w.bays, &w.stops }) for (Place& p : *v) p.user = -1;
    auto person = [&](Role role) -> Agent* {
        if (int(w.agents.size()) >= kMaxAgents) return nullptr;
        Agent a; a.kind = Kind::Person; a.role = role; a.look = dressed(uint8_t(w.rng.pick(256)), role);
        w.agents.push_back(a); return &w.agents.back();
    };
    if (w.site) {
        // ---- the staff, at their places from the start
        for (Role r : { Cashier, Cook, Cook, Server }) {
            Agent* a = person(r); if (!a) break;
            const char* kind = r == Cashier ? "cashier" : r == Cook ? "cook" : "serve";
            const int s = w.free_place(w.spots, kind);
            if (s >= 0) { a->pos = w.spots[size_t(s)].p; a->yaw = w.spots[size_t(s)].yaw; a->at_node = w.spots[size_t(s)].node; }
        }
        // ---- the locals: each has a seat outside that is "his", and starts on a seat somewhere
        for (int i = 0; i < 14; ++i) {
            Agent* a = person(Local); if (!a) break;
            const int me = int(a - w.agents.data());
            a->home_seat = w.free_place(w.seats, i % 2 ? "picnic" : "bench");
            const char* kinds[4] = { "booth", "stool", "picnic", "chair" };
            const int s = w.free_place(w.seats, kinds[i % 4]);
            if (s >= 0) {
                w.seats[size_t(s)].user = me; a->seat = s;
                a->pos = w.seats[size_t(s)].p; a->yaw = w.seats[size_t(s)].yaw; a->pose = Pose::Sit; a->at_node = w.seats[size_t(s)].node;
                Task st; st.type = Sit; st.a = s; st.p = a->pos; st.yaw = a->yaw; st.time = w.rng.range(20.0f, 200.0f);
                a->tasks.push_back(st);
            } else if (!w.nodes.empty()) {
                const int n = w.rng.pick(w.home_nodes);
                a->pos = w.nodes[size_t(n)].p; a->at_node = n;
            }
        }
        // ---- cars that stand parked (in the bays the visiting cars do not use)
        const auto aisle = w.paths.find("aisle");
        int parked = 0;
        for (size_t i = 0; i < w.bays.size() && parked < 5; ++i) {
            const bool visitors = aisle != w.paths.end() && !aisle->second.empty() &&
                                  w.bays[i].p.z > std::min(aisle->second.front().z, aisle->second.back().z) + kBayRunUp &&
                                  w.bays[i].p.z < std::max(aisle->second.front().z, aisle->second.back().z) - 1.0f;
            if (visitors || i % 2 == 0) continue;          // (the bays visitors can turn into are left to them)
            if (int(w.agents.size()) >= kMaxAgents) break;
            Agent c; c.kind = Kind::Car; c.cs = Parked; c.pose = Pose::Park; c.look = uint8_t(w.rng.pick(256));
            { int k = car_kind_pick(float((uint32_t(c.look) * 2654435761u) >> 24 & 255u) / 256.0f); if (!kCarKind[k].station) k = kPickup; c.look = car_look(k, c.look); }      // (the traffic's mix; nothing too long for a bay)
            c.pos = w.bays[i].p; c.yaw = w.bays[i].yaw; c.bay = int(i);
            c.rear = c.pos - glm::vec3(std::sin(c.yaw), 0.0f, -std::cos(c.yaw)) * 1.35f;
            w.bays[i].user = int(w.agents.size());
            w.agents.push_back(c); ++parked;
        }
    }
    // ---- the traffic: spread round the course, half each way; those that pass the site on
    //      their right carry people who may get out there
    if (w.road.at && w.road.length > 100.0f) {
        const int n = std::max(traffic, 0);
        for (int i = 0; i < n && int(w.agents.size()) < kMaxAgents; ++i) {
            Agent c; c.kind = Kind::Car; c.cs = Cruise; c.pose = Pose::Drive; c.look = uint8_t(w.rng.pick(256));
            c.dir = i % 2 ? -1 : 1;
            c.s = w.road.length * (float(i) + w.rng.range(0.1f, 0.9f)) / float(n);
            // (who drives it: two of them are the police, one is always somebody far too fast,
            //  the rest as it falls - make_driver)
            w.make_driver(c, i == 5 || i == 12 ? int(Police) : i == 8 ? int(Speeder) : -1); c.speed = c.v_want;
            w.agents.push_back(c);
            const int ci = int(w.agents.size()) - 1;
            if (c.dir > 0 && w.site && c.cls != Police) {
                const int riders = 1 + (w.rng.chance(0.5f) ? 1 : 0) + (w.rng.chance(0.2f) ? 1 : 0);
                for (int r = 0; r < riders; ++r) {
                    Agent* p = person(Traveller); if (!p) break;
                    p->hidden = true; p->car = ci; p->car_seat = r;
                    w.agents[size_t(ci)].riders[r] = int(p - w.agents.data());
                }
            }
            w.car_on_road(w.agents[size_t(ci)]);
        }
    }
    // ---- the soldiers on the run: two squads of six, two abreast, apart on the way
    if (w.run_len > 60.0f) {
        for (int q = 0; q < 2; ++q)
            for (int i = 0; i < 6; ++i) {
                Agent* a = person(Runner); if (!a) break;
                a->run_dir = q ? -1 : 1;
                a->run_s = std::clamp(w.run_len * (q ? 0.72f : 0.18f) - float(a->run_dir) * float(i / 2) * 1.9f, 3.0f, w.run_len - 3.0f);
                a->run_side = (i % 2) ? 1.25f : 0.35f;
                a->pose = Pose::Run;
                w.step_runner(*a, 0.0f);
                glm::vec3 dir; poly_at(w.run_path, a->run_s, dir);
                a->yaw = yaw_of(glm::vec2(dir.x, dir.z) * float(a->run_dir));
            }
    }
    // ---- the police cars' officers (THE POLICE ON A CALL): hidden in their cars. Made BEFORE the added sites'
    //      people (they were made after them, 2026-12-03: an added site then gave every officer another number,
    //      which is what "npc: an added site's people ..." in tests/test_npc.cpp caught).
    for (size_t i = 0, n0 = w.agents.size(); i < n0 && int(w.agents.size()) < kMaxAgents; ++i) {
        if (w.agents[i].kind != Kind::Car || w.agents[i].cls != Police) continue;
        Agent a; a.kind = Kind::Person; a.role = Officer; a.hidden = true; a.cm_place = int(i); a.cm_state = 0;
        a.look = uint8_t(((uint32_t(i) * 2654435761u >> 24) & 0x8Fu) | (uint32_t(Dress::Garrison) << 4));
        a.pos = w.agents[i].pos;
        w.agents[i].officer = int(w.agents.size());
        w.agents.push_back(a);
    }
    // ---- the people of the added sites (THE ADDED SITES): made last, so that everybody else
    //      has the number he had without them; asleep until a player comes near (wake_zones).
    w.zrng.s = (seed ? seed : 1u) * 2654435761u + 0x51ED270Bu; if (!w.zrng.s) w.zrng.s = 1u;
    for (Impl::Zone& z : w.zones) z.awake = false;
    for (size_t zi = 0; zi < w.zones.size(); ++zi) {
        const uint8_t zone = uint8_t(zi + 1);
        auto of_kind = [&](std::vector<Place>& v, const char* kind) {
            std::vector<int> c;
            for (size_t i = 0; i < v.size(); ++i) if (v[i].zone == zone && v[i].kind == kind) c.push_back(int(i));
            return c;
        };
        auto shuffled = [&](std::vector<int> c) {
            for (size_t i = c.size(); i > 1; --i) std::swap(c[i - 1], c[size_t(w.zrng.pick(int(i)))]);
            return c;
        };
        auto add = [&](Role role, int seat, int spot) {
            if (int(w.agents.size()) >= kMaxAgents) return;
            Agent a; a.kind = Kind::Person; a.role = role; a.look = dressed(uint8_t(w.zrng.pick(256)), role);
            if (std::find(w.worker_zones.begin(), w.worker_zones.end(), zone) != w.worker_zones.end()) a.look = uint8_t((a.look & 0x8F) | (uint8_t(Dress::Worker) << 4));
            a.zone = zone; a.home_seat = seat; a.home_spot = spot; a.hidden = true; a.asleep = true;
            a.pos = w.zones[zi].centre;
            w.agents.push_back(a);
        };
        // at the desks: rather more than half of them taken; three round the meeting table; two on the way
        const std::vector<int> desks = shuffled(of_kind(w.seats, "desk")), meet = shuffled(of_kind(w.seats, "meet"));
        for (size_t i = 0; i < desks.size() && i < (desks.size() * 11 + 10) / 20; ++i) add(Desk, desks[i], -1);
        for (size_t i = 0; i < meet.size() && i < 3; ++i) add(Desk, meet[i], -1);
        if (!desks.empty()) for (int i = 0; i < 2; ++i) add(Floater, -1, -1);
        // outside: every group but one, most of those who look up, half of the apron's edge, half of the things to see to
        const std::vector<int> group = of_kind(w.spots, "group"), watch = shuffled(of_kind(w.spots, "watch")),
                               edge = shuffled(of_kind(w.spots, "edge")), tech = shuffled(of_kind(w.spots, "tech"));
        // (an airbase - a site with guards - has no visitors: its groups are ground crew who talk)
        const std::vector<int> guard = of_kind(w.spots, "guard");
        const bool base = !guard.empty();
        for (size_t i = 0; i < group.size(); ++i) if (i / 3 != 2) add(base ? Crew : Visitor, -1, group[i]);
        for (size_t i = 0; i < watch.size() && i < (watch.size() * 2 + 2) / 3; ++i) add(Visitor, -1, watch[i]);
        for (size_t i = 0; i < edge.size() && i < edge.size() / 2; ++i) add(Visitor, -1, edge[i]);
        for (size_t i = 0; i < tech.size() && i < tech.size() / 2; ++i) add(Crew, -1, tech[i]);
        // the airfield: a guard at each of the gate's posts but one; pilots in a third of the
        // briefing room's seats (a briefing on); two more on the way between the buildings
        for (size_t i = 0; i + 1 < guard.size(); ++i) add(Guard, -1, guard[i]);
        const std::vector<int> brief = shuffled(of_kind(w.seats, "brief"));
        for (size_t i = 0; i < brief.size() && i < brief.size() / 3; ++i) add(Pilot, brief[i], -1);
        if (base) for (int i = 0; i < 2; ++i) add(Floater, -1, -1);
        // a squad at physical training: one on every "drill" spot
        for (int sp : of_kind(w.spots, "drill")) add(Drill, -1, sp);
    }
    // THE BUS: its stops laid out on the road - at each place one on either side (the point of the
    // course nearest the hint; the kerb 3.4 m right of the lane's middle as that side's bus
    // drives, on the verge); `bus_n` buses each way, spread round the course; the commuters
    // half at each place to begin with, at the stop for their way.
    w.bus_stops.clear();
    if (w.road.at && w.road.length > 200.0f && w.bus_n > 0 && w.bus_hint.size() >= 2) {
        w.hrng.s = (seed ? seed : 1u) * 2891336453u + 747796405u;
        for (size_t i = 0; i < w.bus_hint.size(); ++i) {
            float best = 1e18f, bs = 0.0f; glm::vec3 bp(0.0f); glm::vec2 bd(0.0f, -1.0f);
            for (float s = 0.0f; s < w.road.length; s += 2.0f) {
                glm::vec3 p; glm::vec2 d;
                if (!w.road.at(s, p, d)) continue;
                const float q = (p.x - w.bus_hint[i].x) * (p.x - w.bus_hint[i].x) + (p.z - w.bus_hint[i].z) * (p.z - w.bus_hint[i].z);
                if (q < best) { best = q; bs = s; bp = p; bd = d; }
            }
            for (int dir : { 1, -1 }) {
                Impl::BusStop st; st.dir = dir; st.place = int(i);
                st.fwd = bd * float(dir);
                // (the two stops of a place stand 24 m apart along the road: each a little before the place as its bus comes)
                st.s = w.wrap_s(bs - 12.0f * float(dir));
                glm::vec3 p = bp; glm::vec2 d = bd;
                w.road.at(st.s, p, d);
                st.fwd = d * float(dir);
                st.bay = i < w.bus_bay.size() ? std::max(w.bus_bay[i], 0.0f) : 0.0f;
                st.kerb = p + glm::vec3(-st.fwd.y, 0.0f, st.fwd.x) * (kLane + 1.0f + 2.4f + st.bay);
                if (w.ground_h) st.kerb.y = w.ground_h(st.kerb.x, st.kerb.z);
                st.dest = i < w.bus_dest.size() ? w.bus_dest[i] : st.kerb;
                w.bus_stops.push_back(st);
            }
        }
        for (int i = 0; i < 2 * w.bus_n && int(w.agents.size()) < kMaxAgents; ++i) {
            Agent c; c.kind = Kind::Car; c.cs = Cruise; c.pose = Pose::Drive; c.dir = i % 2 ? -1 : 1; c.bus = true;
            c.look = car_look(kTruck, uint8_t(w.hrng.pick(256)));
            c.cls = Slow; c.v_want = 15.0f; c.accel = 1.1f; c.side = 2.0f; c.gap_t = 1.9f; c.patience = 1e9f;
            // (the first of each way begins just short of the first place's stop: a bus soon after the game starts)
            c.s = w.wrap_s(w.bus_stops[size_t(w.bus_stop_of(0, c.dir))].s - float(c.dir) * (30.0f + w.road.length * float(i / 2) / float(w.bus_n)));
            c.speed = 0.0f;
            w.car_on_road(c);
            w.agents.push_back(c);
        }
        for (int i = 0; i < 7 * int(w.bus_hint.size()) && int(w.agents.size()) < kMaxAgents; ++i) {
            Agent a; a.kind = Kind::Person; a.role = Commuter; a.look = dressed(uint8_t(w.hrng.pick(256)), Commuter);
            a.cm_place = i % int(w.bus_hint.size());
            w.commuter_plan(a);
            a.pos = a.cm_spot; a.yaw = yaw_of(-w.bus_stops[size_t(a.cm_stop)].fwd);
            w.agents.push_back(a);
        }
    }
    // The hikers (step_hiker): made LAST, with their own chances; not there until a player is.
    if (w.ground_h) {
        w.hrng.s = (seed ? seed : 1u) * 747796405u + 2891336453u;
        for (int i = 0; i < 14 && int(w.agents.size()) < kMaxAgents; ++i) {
            Agent a; a.kind = Kind::Person; a.role = Hiker; a.look = dressed(uint8_t(w.hrng.pick(256)), Hiker);
            a.hidden = true; a.hk_wait = 0.7f * float(i); a.pos = glm::vec3(0.0f, -20000.0f, 0.0f);
            w.agents.push_back(a);
        }
    }
    // The commuters (npc/commute.h): their own generator; the rest of the world is step for step what it is without them.
    if (w.commute) w.commute->populate((seed ? seed : 1u) * 2246822519u + 3266489917u, w.n_commuters);
    w.snapshot(w.cur); w.prev = w.cur;
}

bool World::set_commute(const CommuteSetup& setup, int commuters) {
    Impl& w = *d_;
    w.commute.reset(); w.n_commuters = 0;
    if (commuters <= 0 || !w.road.at) return false;
    // (a lane with no points named "site:a+b": the site's own ways of those names, one after the other)
    CommuteSetup s = setup;
    for (CommuteLane& L : s.lanes) {
        if (!L.pts.empty() || L.name.rfind("site:", 0) != 0) continue;
        std::string rest = L.name.substr(5);
        for (size_t at = 0; at <= rest.size();) {
            const size_t plus = rest.find('+', at);
            const std::string nm = rest.substr(at, plus == std::string::npos ? std::string::npos : plus - at);
            auto it = w.paths.find(nm);
            if (it != w.paths.end()) L.pts.insert(L.pts.end(), it->second.begin(), it->second.end());
            if (plus == std::string::npos) break;
            at = plus + 1;
        }
    }
    // (a lane with no points named "site-turn:a": a left turn into the site's way `a` from the road's far lane -
    //  across the near one; the site's ways are made for the near lane only)
    for (CommuteLane& L : s.lanes) {
        if (!L.pts.empty() || L.name.rfind("site-turn:", 0) != 0) continue;
        auto it = w.paths.find(L.name.substr(10));
        if (it == w.paths.end() || it->second.size() < 3) continue;
        std::vector<glm::vec3> P = it->second;
        float sp = 0.0f, goff = 0.0f, dist = 0.0f;
        if (!w.locate(P[0], -1.0f, sp, goff, dist) || dist > 12.0f) continue;
        const int opp = goff > 0.0f ? -1 : 1;                  // (the path begins on the near side: the far lane drives the other way)
        glm::vec3 c0; glm::vec2 d0;
        if (!w.road.at(w.wrap_s(sp - float(opp) * 30.0f), c0, d0)) continue;
        const glm::vec2 f0 = d0 * float(opp);
        const glm::vec3 a = c0 + glm::vec3(-f0.y, 0.0f, f0.x) * kLane;
        // (into the path a few metres in, the way it runs there)
        float u = 0.0f; size_t k = 1;
        for (; k + 1 < P.size(); ++k) { u += glm::distance(P[k - 1], P[k]); if (u > 14.0f) break; }      // (where the way has turned off the road: its direction there is the smoothed lane's)
        const glm::vec3 b = P[k];
        const glm::vec2 tb = glm::normalize(glm::vec2(P[k + 1 < P.size() ? k + 1 : k].x - P[k - 1].x, P[k + 1 < P.size() ? k + 1 : k].z - P[k - 1].z));
        const float len = glm::distance(glm::vec2(a.x, a.z), glm::vec2(b.x, b.z));
        for (int i = 0; i <= 24; ++i) {
            const float x = float(i) / 24.0f, x2 = x * x, x3 = x2 * x;
            const glm::vec2 q = (2.0f * x3 - 3.0f * x2 + 1.0f) * glm::vec2(a.x, a.z) + (x3 - 2.0f * x2 + x) * f0 * len + (-2.0f * x3 + 3.0f * x2) * glm::vec2(b.x, b.z) + (x3 - x2) * tb * len;
            L.pts.push_back(glm::vec3(q.x, glm::mix(a.y, b.y, x), q.y));
        }
    }
    auto c = std::make_unique<Commute>();
    const bool ok = c->build(s, w.road, kLane);
    w.commute = std::move(c);                 // (kept even when not usable: its log says why)
    w.commute->set_land(w.land);
    if (w.solid) w.commute->set_solid(w.solid);
    w.n_commuters = ok ? std::min(commuters, kMaxCommuters) : 0;
    return ok;
}
void World::set_time_of_day(float hours) { d_->hours = hours; }
std::string World::commute_log() { return d_->commute ? d_->commute->take_log() : std::string(); }
std::string World::commute_census() const { return d_->commute ? d_->commute->census() : std::string(); }
World::CommuteCount World::commute_count() const { return d_->commute ? d_->commute->counts() : CommuteCount{}; }
bool World::commute_route(const std::string& through, std::vector<glm::vec4>& pts) const { return d_->commute && d_->commute->route(through, pts); }

void World::set_bus(std::vector<glm::vec3> stops, std::vector<glm::vec3> dests, int buses, std::vector<float> bays) { d_->bus_hint = std::move(stops); d_->bus_dest = std::move(dests); d_->bus_n = buses; d_->bus_bay = std::move(bays); }
bool World::bus_stop(int i, glm::vec3& kerb, float& yaw) const {
    if (i < 0 || size_t(i) >= d_->bus_stops.size()) return false;
    kerb = d_->bus_stops[size_t(i)].kerb; yaw = yaw_of(d_->bus_stops[size_t(i)].fwd);
    return true;
}
std::string World::bus_census() const {
    std::ostringstream o;
    o.setf(std::ios::fixed); o.precision(1);
    const auto& ag = d_->agents;
    o << "[bus] left behind at the door " << d_->n_bus_left_behind << ", put on past a hold-up out of sight " << d_->n_bus_pushed << '\n';
    for (size_t i = 0; i < ag.size(); ++i) {
        const Agent& b = ag[i];
        if (!b.bus) continue;
        int seated = 0; for (int k = 0; k < 32; ++k) seated += (b.bus_seats >> k) & 1u;
        o << "[bus] " << i << " s " << b.s << " dir " << b.dir << " v " << b.speed << " cs " << int(b.cs) << " at " << b.bus_at << " wait " << b.bus_wait
          << " dwell " << b.bus_dwell << " last " << b.bus_last << " seats " << seated << " lead " << b.lead_key << " gap " << b.lead_gap << " jam " << b.jam << " gone " << b.gone;
        for (size_t j = 0; j < ag.size(); ++j) {
            const Agent& p = ag[j];
            if (p.role == Commuter && p.cm_bus == int(i) && (p.cm_state == 1 || p.cm_state == 6 || p.cm_state == 7))
                o << " | holds " << j << " st " << int(p.cm_state) << " t " << p.cm_t << " gone " << p.gone << (p.hidden ? " hidden" : "") << " door " << glm::distance(p.pos, d_->bus_door_out(b));
        }
        o << '\n';
    }
    return o.str();
}
void World::set_ground(std::function<float(float, float)> height, std::function<bool(float, float)> walkable) { d_->ground_h = std::move(height); d_->ground_ok = std::move(walkable); }

void World::set_run_path(
std::vector<glm::vec3> pts) { source_.run = pts; d_->run_path = std::move(pts); d_->run_len = poly_len(d_->run_path); }

bool World::kill(int id) {
    Impl& w = *d_;
    if (!w.is_replica && w.commute && id >= kMaxAgents) { const bool ok = w.commute->kill(id - kMaxAgents); if (ok) w.snapshot(w.cur); return ok; }
    if (w.is_replica || id < 0 || size_t(id) >= w.agents.size()) return false;
    Agent& a = w.agents[size_t(id)];
    if (a.gone > 0.0f) return false;
    if (a.kind == Kind::Car) {
        // The driver of a car that has nobody of this world at its wheel (the traffic the other
        // way). One with a driver of its own: that one is shot under his own number.
        if (a.driverless || a.pose != Pose::Drive) return false;
        for (int r : a.riders) if (r >= 0 && w.agents[size_t(r)].hidden && w.agents[size_t(r)].car_seat == 0) return false;
        a.driverless = true; a.abandoned = 0.0f; a.pose = Pose::Park;
        w.snapshot(w.cur);
        return true;
    }
    if (a.hidden && a.car < 0) return false;
    w.release(a);
    if (a.car >= 0) {
        Agent& c = w.agents[size_t(a.car)];
        if (a.hidden) {
            // (in the car: with its driver dead it rolls to a stop - step_car)
            for (int& r : c.riders) if (r == id) r = -1;
            if (a.car_seat == 0 && !c.driverless) { c.driverless = true; c.abandoned = 0.0f; c.pose = Pose::Park; }
        } else {
            // (its car does not wait for it)
            for (int& r : c.riders) if (r == id) { r = -1; if (c.out > 0) --c.out; }
        }
    }
    const bool runner = a.role == Runner;
    // (THE CROWD: who sees him fall is frightened - a Fall where he stood)
    if (!a.hidden) { Threat t; t.pos = a.pos; t.loud = crowd::kFallDb; t.kind = ThreatKind::Fall; w.threats_in.push_back(t); w.falls.push_back({ a.pos, w.clock }); }
    a.mood = Mood::Calm; a.fear = 0.0f; a.taken = false; a.body = 0; a.ring = -1; a.rising = false;
    a.tasks.clear(); a.route.clear(); a.act = 0; a.car = -1; a.hidden = true; a.speed = 0.0f;
    a.gone = runner ? 1e9f : 75.0f;                // (a soldier who fell is not replaced)
    a.pos.y -= 20000.0f;                           // (out of everybody's way)
    w.snapshot(w.cur);
    return true;
}

bool World::can_take_car(int id) const {
    const Impl& w = *d_;
    // (a commuter's car: its view number from kMaxAgents - npc/commute.h can_take)
    if (!w.is_replica && id >= kMaxAgents && id < kMaxViews) return w.commute && w.commute->can_take(id - kMaxAgents);
    if (w.is_replica || id < 0 || size_t(id) >= w.agents.size()) return false;
    const Agent& c = w.agents[size_t(id)];
    // (whatever it is doing and whoever sits in it: a car that stands, or barely rolls - the shuttle bus too: bus_taken)
    return c.kind == Kind::Car && c.gone <= 0.0f && std::abs(c.speed) <= kTakeSpeed;
}

void World::set_walkers(const std::vector<glm::vec3>& feet) { d_->walkers = feet; }
void World::set_obstacles(const std::vector<Obstacle>& obs) { d_->obstacles = obs; }
void World::set_space(VehicleSpace* space) {
    if (d_->space && d_->space != space) d_->space->drop_system(VSys::Traffic);
    d_->space = space;
    d_->planner.set_space(space);
}

bool World::push_car(int id, glm::vec3 dv, float spin) {
    Impl& w = *d_;
    if (w.is_replica || id < 0) return false;
    if (id >= kMaxAgents) return w.commute ? w.commute->push(id - kMaxAgents, dv, spin) : false;      // (a commuter's car: views from kMaxAgents on)
    if (size_t(id) >= w.agents.size()) return false;
    Agent& c = w.agents[size_t(id)];
    if (c.kind != Kind::Car || c.gone > 0.0f || !std::isfinite(dv.x + dv.z + spin)) return false;
    glm::vec2 d(dv.x, dv.z);
    const float hit = glm::length(d);
    if (hit > 30.0f) d *= 30.0f / hit;
    const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
    if (c.cs == Cruise || c.cs == Approach || c.cs == OnPath || c.cs == OnRoute) {
        // (what goes along it is its speed; a car that reverses is not thrown forward)
        const float along = glm::dot(d, f);
        c.speed = c.reverse ? std::min(0.0f, c.speed + along) : std::max(0.0f, c.speed + along);
        d -= f * along;
    }
    c.knock += d;
    c.knock_w = std::clamp(c.knock_w + spin, -2.5f, 2.5f);
    if (hit > 3.0f && (c.cs == Cruise || c.cs == Approach)) c.shaken = std::max(c.shaken, std::min(2.0f + hit * 0.4f, 7.0f));
    if (c.ov == 1) c.ov = 2;
    return true;
}

// THE POLICE ON A CALL (npc.h).
void World::set_solid(std::function<bool(glm::vec3, float)> solid) { d_->solid = std::move(solid); if (d_->commute) d_->commute->set_solid(d_->solid); }
Manoeuvre& World::planner() { return d_->planner; }
void World::set_land(const PlanLand& land) { d_->land = land; d_->planner.set_land(land); if (d_->commute) d_->commute->set_land(land); }
void World::set_traffic_centre(TrafficCentre* centre) { if (d_->commute) d_->commute->set_centre(centre); }
int  World::roads_closed() const { return d_->commute ? d_->commute->roads_closed() : 0; }
void World::set_road_lines(const std::vector<RoadGraph::LineIn>& lines) {
    Impl& w = *d_;
    w.graph.build(lines);
    w.graph_course = -1;
    for (size_t i = 0; i < lines.size(); ++i) if (lines[i].closed) { w.graph_course = int(i); break; }
}
void World::police_units(std::vector<PoliceUnit>& out) const {
    out.clear();
    const Impl& w = *d_;
    for (size_t i = 0; i < w.agents.size(); ++i) {
        const Agent& a = w.agents[i];
        if (a.kind != Kind::Car || a.cls != Police) continue;
        PoliceUnit u; u.id = int(i); u.pos = a.pos; u.state = a.call;
        u.able = a.gone <= 0.0f && !a.driverless && !a.hidden && (a.cs == Cruise || a.cs == Approach || a.cs == OnRoute);
        out.push_back(u);
    }
}
bool World::police_send(int id, glm::vec3 pos, float hold_s, float stand_off) {
    Impl& w = *d_;
    if (w.is_replica || id < 0 || size_t(id) >= w.agents.size()) return false;
    Agent& c = w.agents[size_t(id)];
    if (c.kind != Kind::Car || c.cls != Police || c.gone > 0.0f || c.driverless || (c.call != 0 && c.call != 1)) return false;
    float s = 0.0f, g = 0.0f, d = 1e9f;
    const bool near_course = w.locate(pos, -1.0f, s, g, d) && d <= 600.0f;
    // THE POLICE OFF THE COURSE (2026-12-03): the road point nearest the place, on the whole network. Another road's
    // (and clearly nearer than the course): the car drives there by the roads - Impl::route_off_course.
    if (c.cs == OnRoute) return w.route_retarget(c, pos, hold_s, stand_off);      // (off the course already - on a call, or on its way back: from where it is)
    if (c.cs == Cruise && !w.graph.empty()) {
        float dn = 1e9f;
        const int tn = w.graph.nearest(pos, &dn);
        if (tn >= 0 && dn < 700.0f && w.graph.node(tn).line != w.graph_course && (!near_course || dn + 15.0f < d)) {
            c.call = 1; c.call_t = 0.0f; c.call_pos = pos; c.call_hold = hold_s; c.siren = true; c.lights = false;
            c.call_route = 1; c.call_node = tn; c.call_off = std::max(stand_off, 8.0f); c.route_look = 0.0f; c.call_slow = false;
            return true;
        }
    }
    if (!near_course) return false;                                        // (nowhere near a road it can drive now)
    c.call_route = 0;
    // (it stops `stand_off` short of the place, from whichever side it comes: the place is ahead of it one way or the other)
    const float ahead = w.sdiff(s, c.s) * float(c.dir);
    const int dir_then = ahead >= -25.0f ? c.dir : -c.dir;
    c.call = 1; c.call_t = 0.0f; c.call_pos = pos; c.call_hold = hold_s;
    c.call_s = w.wrap_s(s - float(dir_then) * std::max(stand_off, 8.0f));
    c.siren = true; c.lights = false;
    return true;
}
void World::police_release(int id) {
    Impl& w = *d_;
    if (w.is_replica || id < 0 || size_t(id) >= w.agents.size()) return;
    Agent& c = w.agents[size_t(id)];
    if (c.kind != Kind::Car || c.cls != Police || c.call == 0) return;
    if (c.call == 1) { c.call = 0; c.siren = false; c.siren_t = 90.0f; if (c.cs == OnRoute) w.route_back(c); else c.call_route = 0; }
    else if (c.call == 2) { c.call = 3; c.call_t = 0.0f; }
}

void World::set_sirens(bool on) {
    for (Agent& a : d_->agents) if (a.kind == Kind::Car && a.cls == Police) { a.siren = on; a.siren_t = 1e9f; }
}

int World::add_car(float s, int dir, float cruise, uint8_t style) {
    Impl& w = *d_;
    if (w.is_replica || int(w.agents.size()) >= kMaxAgents || !w.road.at) return -1;
    Agent c; c.kind = Kind::Car; c.cs = Cruise; c.pose = Pose::Drive; c.look = uint8_t(w.agents.size() * 7u);
    c.dir = dir < 0 ? -1 : 1; c.s = w.wrap_s(s); c.decided = true;
    w.make_driver(c, (style & kCarPolice) ? int(Police) : int(Normal));
    c.v_want = cruise; c.speed = cruise; c.patience = 1.5f;
    if (cruise > kCruise * 1.6f) { c.cls = Speeder; c.accel = 3.6f; c.side = 6.0f; c.gap_t = 0.7f; c.patience = 0.5f; }
    if (style & kCarSiren) { c.siren = true; c.siren_t = 1e9f; } else if (c.cls == Police) c.siren_t = 1e9f;
    w.agents.push_back(c);
    w.car_on_road(w.agents.back());
    w.snapshot(w.cur); w.prev = w.cur;
    return int(w.agents.size()) - 1;
}

World::Traffic World::traffic() const {
    const Impl& w = *d_;
    Traffic t; t.overtakes = w.n_overtakes; t.given_up = w.n_given_up;
    for (const Agent& a : w.agents) {
        if (a.kind != Kind::Car || a.gone > 0.0f || (a.cs != Cruise && a.cs != Approach)) continue;
        t.overtaking += a.ov ? 1 : 0; t.slow += a.cls == Slow ? 1 : 0; t.speeders += a.cls == Speeder ? 1 : 0;
        t.police += a.cls == Police ? 1 : 0; t.sirens += a.siren ? 1 : 0;
        t.fastest = std::max(t.fastest, std::abs(a.speed));
    }
    return t;
}

bool World::take_car(int id) {
    if (!can_take_car(id)) return false;
    Impl& w = *d_;
    if (id >= kMaxAgents) { const bool ok = w.commute->take(id - kMaxAgents); w.snapshot(w.cur); return ok; }      // (a commuter's car)
    Agent& c = w.agents[size_t(id)];
    if (c.bus) w.bus_taken(c);      // (the shuttle: its riders out by the door now; the service runs one bus fewer until it comes back)
    w.put_out(c);
    // (a car taken from its people frightens them and those near - THE CROWD: they run from it; 2026-12-01 "drive every car")
    { Threat t; t.pos = c.pos; t.kind = ThreatKind::Crash; t.loud = 120.0f; w.threats_in.push_back(t); }
    w.car_leaves(c, c.bus ? w.kBusTakenFor : 150.0f);
    w.snapshot(w.cur);
    return true;
}

void World::update(float frame_dt) {
    Impl& w = *d_;
    w.acc += std::clamp(frame_dt, 0.0f, 0.5f);
    if (w.is_replica) return;
    while (w.acc >= kStep) {
        w.acc -= kStep;
        w.prev = w.cur;
        w.step();
        { cost::Scope cs_(cost::Space); w.snapshot(w.cur); }
    }
}

void World::views(std::vector<View>& out) const {
    const Impl& w = *d_;
    out = w.cur;
    const float gap = w.is_replica ? std::max(w.replica_gap, 0.05f) : kStep;
    const float t = std::clamp(w.acc / gap, 0.0f, 1.0f);
    for (size_t i = 0; i < out.size() && i < w.prev.size(); ++i) {
        const View& a = w.prev[i]; View& b = out[i];
        // (appeared, or moved in one go: no blend. 2026-12-01: what a car drives in one gap is no jump - a
        //  replica's gap is a quarter second, and a speeder at 47 m/s drives 12 m in it: it went in steps)
        const float jump = std::max(8.0f, std::abs(b.speed) * gap * 1.5f + 2.0f);
        if (a.kind != b.kind || a.hidden != b.hidden || glm::distance(a.pos, b.pos) > jump) continue;
        // (a person who begins or ends an act, or sits down or gets up, is not blended between the two: the place a
        //  view gives means something else on each side - where it stands, the seat - and the renderer's clip and
        //  warp follow the act. Blended, a body that had just sat down slid from where it stood on to the seat with
        //  the seat's clip on it, hips at 10 - 28 m/s - 2026-12-02, VIBE_LOG_NPC_ANIM)
        if (b.kind == Kind::Person && (a.act != b.act || (a.pose == Pose::Sit) != (b.pose == Pose::Sit))) continue;
        b.pos = glm::mix(a.pos, b.pos, t);
        b.yaw = wrap_pi(a.yaw + wrap_pi(b.yaw - a.yaw) * t);
        b.speed = a.speed + (b.speed - a.speed) * t;
        if (a.act == b.act && b.act != Act::None) b.act_t = a.act_t + (b.act_t - a.act_t) * t;
    }
}

void World::serialize(std::vector<uint8_t>& out) const {
    const Impl& w = *d_;
    // (wire format 7, 2026-12-01: numbers in two bytes; a view that is not in the world - a car not out, somebody not
    //  there and in no car - is not sent: the header says how many views there are and how many follow)
    auto absent = [](const View& v) { return v.hidden && (v.kind == Kind::Car || v.car == kNoCar); };
    size_t sent = 0; for (const View& v : w.cur) sent += absent(v) ? 0 : 1;
    out.assign(7 + sent * sizeof(Wire), 0);
    out[0] = 'N'; out[1] = 'P'; out[2] = 8;
    out[3] = uint8_t(w.cur.size() & 255); out[4] = uint8_t(w.cur.size() >> 8); out[5] = uint8_t(sent & 255); out[6] = uint8_t(sent >> 8);
    size_t at = 0;
    for (size_t i = 0; i < w.cur.size(); ++i) {
        const View& v = w.cur[i];
        if (absent(v)) continue;
        Wire r;
        r.id = v.id; r.bits = uint8_t(uint8_t(v.kind) | (uint8_t(v.pose) << 1) | ((v.seat & 3) << 4) | (v.hidden ? 0x80 : 0)); r.look = v.look; r.car = v.car;
        r.act = uint8_t(uint8_t(v.act) | (v.style << 3)); r.act_t = uint8_t(std::clamp(std::lround(v.act_t * 20.0f), 0L, 255L));
        for (int k = 0; k < 3; ++k) r.aim[k] = int16_t(std::clamp(std::lround((v.aim[k] - v.pos[k]) * 100.0f), -32000L, 32000L));      // (centimetres from where it stands)
        r.x = v.pos.x; r.y = v.pos.y; r.z = v.pos.z;
        r.item = v.item; r.mood = v.mood;
        r.yaw = int16_t(std::lround(wrap_pi(v.yaw) * 10000.0f));
        r.speed = int8_t(std::clamp(std::lround(v.speed * 2.0f), -127L, 127L));      // (halves of a m/s: to 63 m/s - a speeder passing drives 47)
        std::memcpy(out.data() + 7 + (at++) * sizeof(Wire), &r, sizeof(Wire));
    }
}

bool World::apply(const uint8_t* data, size_t size) {
    Impl& w = *d_;
    if (!data || size < 7 || data[0] != 'N' || data[1] != 'P' || data[2] != 8) return false;
    const size_t n = size_t(data[3]) | (size_t(data[4]) << 8), sent = size_t(data[5]) | (size_t(data[6]) << 8);
    if (n > size_t(kMaxViews) || sent > n || size != 7 + sent * sizeof(Wire)) return false;
    std::vector<View> in(n);
    for (size_t i = 0; i < n; ++i) { in[i].id = uint16_t(i); in[i].hidden = true; in[i].pos = glm::vec3(0.0f, -20000.0f, 0.0f); }      // (those not sent: not in the world)
    for (size_t k = 0; k < sent; ++k) {
        Wire r; std::memcpy(&r, data + 7 + k * sizeof(Wire), sizeof(Wire));
        if (r.id >= n) return false;
        View& v = in[r.id];
        v.id = r.id; v.kind = Kind(r.bits & 1); v.pose = Pose((r.bits >> 1) & 7); v.hidden = (r.bits & 0x80) != 0; v.look = r.look; v.car = r.car; v.seat = uint8_t((r.bits >> 4) & 3);
        v.act = Act((r.act & 7) <= uint8_t(Act::PickUp) ? (r.act & 7) : 0); v.item = r.item; v.mood = r.mood; v.style = uint8_t(r.act >> 3); v.act_t = float(r.act_t) * 0.05f;
        v.pos = glm::vec3(r.x, r.y, r.z); v.yaw = float(r.yaw) * 0.0001f; v.speed = float(r.speed) * 0.5f;
        v.aim = v.pos + glm::vec3(float(r.aim[0]), float(r.aim[1]), float(r.aim[2])) * 0.01f;
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z) || uint8_t(v.pose) > uint8_t(Pose::Run)) return false;
    }
    if (!w.is_replica) { w.is_replica = true; w.agents.clear(); w.prev = in; }
    else {
        std::vector<View> now; views(now);          // (carry on from where the blend stands)
        w.prev = now.size() == in.size() ? now : in;
        w.replica_gap = std::clamp(w.acc, 0.05f, 1.0f);
    }
    w.cur = std::move(in);
    w.acc = 0.0f;
    return true;
}

void World::show(const std::vector<View>& now) {
    Impl& w = *d_;
    if (!w.is_replica) { w.is_replica = true; w.agents.clear(); }
    w.cur = now; w.prev = now; w.acc = 0.0f;
}

const std::vector<View>& World::state() const { return d_->cur; }
bool World::replica() const { return d_->is_replica; }
int World::agent_count() const { return int(d_->cur.size()); }
int World::step_count() const { return d_->steps; }

World::Census World::census() const {
    Census c;
    for (const View& v : d_->cur) {
        if (v.kind == Kind::Person) {
            ++c.people;
            if (v.hidden) ++c.hidden;
            else if (v.pose == Pose::Sit) ++c.sitting;
            else if (v.pose == Pose::Walk) ++c.walking;
        } else {
            ++c.cars;
            if (v.pose == Pose::Drive) ++c.cars_moving;
        }
    }
    for (const Agent& a : d_->agents) if (a.kind == Kind::Car && (a.cs == OnPath || a.cs == Waiting || a.cs == Parked)) { ++c.cars_at_site; c.longest_visit = std::max(c.longest_visit, a.visit); }
    for (const Agent& a : d_->agents) if (a.kind == Kind::Person && a.asleep) { ++c.asleep; --c.hidden; }
    return c;
}

std::string World::describe_site() const {
    std::ostringstream o;
    const char* names[5] = { "cruise", "approach", "on-path", "waiting", "parked" };
    for (size_t i = 0; i < d_->agents.size(); ++i) {
        const Agent& a = d_->agents[i];
        if (a.kind != Kind::Car || a.cs == Cruise) continue;
        o << "car " << i << " " << names[a.cs] << " at (" << a.pos.x << ", " << a.pos.z << ") v " << a.speed << " along " << a.along << "/" << a.path_len
          << " legs " << a.legs.size() << " out " << a.out << " stop " << a.stop << " bay " << a.bay << " stuck " << a.stuck << (a.leaving ? " leaving" : "") << (a.reverse ? " reverse" : "") << '\n';
    }
    return o.str();
}

bool World::sane() const {
    const Impl& w = *d_;
    for (const View& v : w.cur)
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z) || !std::isfinite(v.yaw) || !std::isfinite(v.speed)) return false;
    // (a held place is held by the agent that says so)
    for (size_t i = 0; i < w.agents.size(); ++i) {
        const Agent& a = w.agents[i];
        if (a.seat >= 0 && w.seats[size_t(a.seat)].user != int(i)) return false;
        if (a.kind == Kind::Car && a.stop >= 0 && w.stops[size_t(a.stop)].user != int(i)) return false;
        if (a.kind == Kind::Car && a.bay >= 0 && w.bays[size_t(a.bay)].user != int(i)) return false;
    }
    std::vector<int> seen;
    for (const Place& s : w.seats) if (s.user >= 0) { if (std::find(seen.begin(), seen.end(), s.user) != seen.end()) return false; seen.push_back(s.user); }
    return int(w.cur.size()) <= kMaxViews;
}

}  // namespace vibe::npc

namespace vibe::npc {
std::string World::describe_road() const {
    std::ostringstream o;
    const Impl& w = *d_;
    for (const auto& [id, at] : w.obs_at) {
        o << "obstacle " << id << " at (" << at.pos.x << ", " << at.pos.z << ") s " << at.s << " right of the centre " << at.goff << (at.near_road ? "" : " (off the road)") << '\n';
        if (!at.near_road) continue;
        for (size_t i = 0; i < w.agents.size(); ++i) {
            const Agent& a = w.agents[i];
            if (a.kind != Kind::Car || a.gone > 0.0f || (a.cs != Cruise && a.cs != Approach) || std::abs(w.sdiff(a.s, at.s)) > 300.0f) continue;
            o << "  car " << i << " s " << a.s << " dir " << a.dir << " right " << a.lat << " v " << a.speed << " lead " << a.lead_key << " gap " << a.lead_gap
              << " held " << a.held << " jam " << a.jam << " out " << int(a.ov) << (a.turning ? " turning" : "") << '\n';
        }
    }
    return o.str();
}
}  // namespace vibe::npc

// ---------------------------------------------------------------- THE CROWD: the world's side (npc/crowd.h)
namespace vibe::npc {
void World::threat(const Threat& t) {
    if (d_->is_replica || !std::isfinite(t.pos.x + t.pos.y + t.pos.z + t.loud)) return;
    d_->threats_in.push_back(t);
}
void World::set_hearing(std::function<float(glm::vec3, glm::vec3)> loss_db) { d_->hearing = std::move(loss_db); }
void World::set_bodies(const std::vector<Body>& in) {
    Impl& w = *d_;
    if (w.is_replica) return;
    w.falls.erase(std::remove_if(w.falls.begin(), w.falls.end(), [&](const auto& f) { return w.clock - f.second > 40.0f; }), w.falls.end());
    for (Impl::BodyAt& b : w.bodies) b.seen = false;
    for (const Body& n : in) {
        if (!std::isfinite(n.pos.x + n.pos.y + n.pos.z)) continue;
        Impl::BodyAt* hit = nullptr;
        for (Impl::BodyAt& b : w.bodies) if (b.id == n.id) { hit = &b; break; }
        if (hit) { hit->pos = n.pos; hit->seen = true; continue; }
        Impl::BodyAt b; b.id = n.id; b.pos = n.pos; b.t0 = w.clock; b.delay = crowd::gather_delay(n.id); b.last_shot = w.clock; b.next = 0.0f; b.seen = true;
        w.bodies.push_back(b);
        // (somebody fell: who sees it is frightened - unless kill() said so already for this one)
        bool told = false;
        for (const auto& f : w.falls) if (glm::distance(glm::vec2(f.first.x, f.first.z), glm::vec2(n.pos.x, n.pos.z)) < 6.0f) { told = true; break; }
        if (!told) { Threat t; t.pos = n.pos; t.loud = crowd::kFallDb; t.kind = ThreatKind::Fall; w.threats_in.push_back(t); }
        w.clog << "body " << n.id << " at (" << int(n.pos.x) << ", " << int(n.pos.z) << "): the curious come after " << int(b.delay) << " s of quiet\n";
    }
    for (const Impl::BodyAt& b : w.bodies)
        if (!b.seen) {
            int n = 0;
            for (const Agent& a : w.agents) n += (a.mood == Mood::Gather && a.body == b.id) ? 1 : 0;
            w.clog << "body " << b.id << " taken away: " << n << " who stood round it go back to their day\n";
        }
    w.bodies.erase(std::remove_if(w.bodies.begin(), w.bodies.end(), [](const Impl::BodyAt& b) { return !b.seen; }), w.bodies.end());
}
void World::set_make_room(const std::vector<glm::vec3>& pts) { d_->make_room = pts; }
World::CrowdCount World::crowd_count() const {
    const Impl& w = *d_;
    CrowdCount c;
    if (w.is_replica) {
        for (const View& v : w.cur) {
            if (v.kind != Kind::Person || v.hidden) continue;
            switch (mood_of(v.mood)) { case Mood::Calm: ++c.calm; break; case Mood::Alert: ++c.alert; break; case Mood::Flee: ++c.fleeing; break; case Mood::Hide: ++c.hiding; break; case Mood::Gather: ++c.gathering; break; }
        }
        return c;
    }
    for (const Agent& a : w.agents) {
        if (a.kind == Kind::Car) { c.cars_spooked += a.spook > 0.0f && a.gone <= 0.0f ? 1 : 0; continue; }
        if (a.hidden || a.asleep || a.gone > 0.0f) continue;
        switch (a.mood) { case Mood::Calm: ++c.calm; break; case Mood::Alert: ++c.alert; break; case Mood::Flee: ++c.fleeing; break; case Mood::Hide: ++c.hiding; break; case Mood::Gather: ++c.gathering; break; }
    }
    c.bodies = int(w.bodies.size()); c.threats = w.n_threats;
    c.commuters_running = w.commute ? w.commute->running() : 0;
    return c;
}
std::string World::crowd_log() { std::string s = d_->clog.str(); d_->clog.str(""); d_->clog.clear(); return s; }
}  // namespace vibe::npc
