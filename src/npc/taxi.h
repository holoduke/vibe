// AIRCRAFT THAT LIVE ON THE GROUND (2026-12-03, the owner: "make planes taxi to places").
//
// A part of the environment engine beside npc::World, npc::Medic and npc::Quarry: the aircraft of the
// airfield that nobody flies. They stand on their stands, and now and then one starts its engines,
// pulls out, taxis to a place - the hangar's doors, the fuel point, another stand, the holding point
// short of the runway and back by the runway - or lines up, takes off, flies a circuit and lands.
//
//   THE NETWORK   (TaxiNet; assets/airfield/taxi.net, written by tools/airfield/make_taxi.py beside the
//                 model, so the paint and the ways are the same lines) nodes - ways, stands, the hangar
//                 stop, the fuel point, the holding point, the runway's, the line-up point - and ONE-WAY
//                 edges with a speed. Routes are shortest ways over it (Dijkstra).
//   A WAY         (TaxiPath) the route's legs joined by arcs: at a node the corner is rounded with the
//                 node's radius, never longer along either leg than half of it. The paint is the same curve.
//   STEERING      an aircraft is a tricycle: its main wheels follow the way, its nose wheel is steered at a
//                 point ahead on it (pure pursuit), no further than max_steer and no faster than steer_rate;
//                 it turns only as fast as it rolls (yaw rate = speed x tan(steer) / wheelbase) - it cannot
//                 pivot on the spot. Its speed: the edge's, the turn's (lat_acc), braking in time for the
//                 next turn and for where it has to stop.
//   RESERVATIONS  every node and every edge is one aircraft's at a time. An aircraft claims ahead of itself -
//                 the node before it and the edge beyond, together - and waits `hold` metres short of a node it
//                 could not claim; what it has passed by `clear` metres is free again. Short edges and the
//                 runway are claimed with what follows them, so nobody stops where he would block a turn or
//                 stand on the runway. The network is one-way and its loops are longer than the fleet, so
//                 there is no nose-to-nose and no ring of aircraft waiting for each other
//                 (tests/test_taxi.cpp runs days of it).
//   THE RUNWAY    one token. An aircraft takes it before it leaves the holding point and gives it back when
//                 it is clear of the runway again (a flight gives it back once airborne and takes it again
//                 before it turns to final - or goes round). It is NOT given while the game says the runway
//                 is busy (set_runway_busy: a player's aircraft on it or on final, the field's own jets, a car
//                 or somebody on it); and the game reads runway_held() for its own aircraft.
//   THE SHARED SPACE  (npc/vehicle_space.h) every aircraft on the ground is in it (VSys::Aircraft); it looks
//                 along its way and follows or stops for whatever is there - a car, somebody on foot, a
//                 player's aircraft - and is never moved into anything (the guard).
//   A FLIGHT      kinematic, on a way in the air: the take-off roll, rotation, the climb, a left-hand circuit
//                 south of the field, the 3 degree approach, the flare, the roll-out, a turn round on the
//                 runway and back to the exit. (Not the players' flight model: nothing can go wrong in it.)
//
// Like the other systems it knows nothing of drawing, sound or the network: state structs and step(dt).
// The authority steps it; another machine apply()s what it serialize()s and follows.
// The engine side: engine/vk_engine/taxi_world.cpp. Tests: tests/test_taxi.cpp ("[taxi]").
#pragma once
#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vibe::npc {

class VehicleSpace;

enum class TaxiKind : uint8_t { Way = 0, Stand, Hangar, Fuel, Hold, Runway, LineUp };
const char* taxi_kind_name(TaxiKind k);

struct TaxiNode {
    std::string name;
    glm::vec2   p{0.0f};           // x, z
    TaxiKind    kind = TaxiKind::Way;
    float       r = 12.0f;         // the corner's radius here
};
struct TaxiEdge { int a = -1, b = -1; float vmax = 8.0f; float len = 0.0f; };

class TaxiNet {
   public:
    // `origin`: added to every x, z (the file is in the model's frame).
    bool parse(const std::string& text, glm::vec2 origin = glm::vec2(0.0f));
    bool load(const std::string& path, glm::vec2 origin = glm::vec2(0.0f));
    const std::vector<TaxiNode>& nodes() const { return nodes_; }
    const std::vector<TaxiEdge>& edges() const { return edges_; }
    int  find(const std::string& name) const;                  // -1: none
    int  edge(int a, int b) const;                             // -1: none
    const std::vector<int>& out(int n) const { return out_[size_t(n)]; }      // (edges that leave n)
    std::vector<int> route(int from, int to) const;            // nodes, both ends in it; empty: no way
    float route_length(const std::vector<int>& nodes) const;
    std::vector<int> of_kind(TaxiKind k) const;
    static bool stop_kind(TaxiKind k) { return k == TaxiKind::Stand || k == TaxiKind::Hangar || k == TaxiKind::Fuel || k == TaxiKind::Hold || k == TaxiKind::LineUp; }
    static bool runway_kind(TaxiKind k) { return k == TaxiKind::Runway || k == TaxiKind::LineUp; }
    // What is wrong with it ("" : nothing): a place an aircraft stops at whose way in and way out are not
    // in one line (it would have to turn on the spot), a stand that cannot be reached from another, ...
    std::string check() const;
    // The runway: its ends' x, its centre line's z, its half width.
    bool  has_runway = false;
    float rwy_x0 = 0.0f, rwy_x1 = 0.0f, rwy_z = 0.0f, rwy_hw = 22.5f;

   private:
    std::vector<TaxiNode> nodes_;
    std::vector<TaxiEdge> edges_;
    std::vector<std::vector<int>> out_;
};

// A way: points joined by straight legs, each inner point's corner rounded by an arc.
class TaxiPath {
   public:
    struct Pt { glm::vec2 p{0.0f}; float r = 12.0f; };
    void  build(const std::vector<Pt>& pts);
    float length() const { return len_; }
    bool  empty() const { return segs_.empty(); }
    // Where the way is s metres along it: the point, the heading (as a View's yaw: forward (sin, -cos)) and
    // the curvature (1 / m; > 0: turning right). Beyond its ends: straight on.
    void  at(float s, glm::vec2& p, float& yaw, float& curv) const;
    float corner_s(size_t i) const { return i < corner_.size() ? corner_[i] : len_; }   // where point i is passed (the middle of its arc)
    float corner_radius(size_t i) const { return i < radius_.size() ? radius_[i] : 0.0f; }   // (0: no arc there)
    // The place on the way nearest p, looked for from s0 - back to s0 + ahead.
    float project(glm::vec2 p, float s0, float back = 2.0f, float ahead = 10.0f) const;

   private:
    struct Seg { glm::vec2 a{0.0f}; float yaw = 0.0f, len = 0.0f, k = 0.0f, s0 = 0.0f; };
    std::vector<Seg> segs_;
    std::vector<float> corner_, radius_;
    float len_ = 0.0f;
};

struct TaxiParams {
    float wheelbase = 3.84f;        // the nose wheel ahead of the main wheels (m)
    float rear = 0.96f;             // the main wheels behind the aircraft's middle
    float half_len = 4.8f, half_span = 4.8f;      // its outline, about its middle
    float max_steer = 0.87f;        // rad (50 degrees)
    float steer_rate = 0.80f;       // rad / s
    float lat_acc = 1.5f;           // m/s2 across in a turn
    float accel = 0.9f, decel = 1.3f, brake = 3.2f;      // m/s2: pulling away, slowing for a turn or a stop, for something in the way
    float hold = 14.0f;             // the main wheels wait this far short of a node
    float clear = 14.0f;            // ... and have left it this far beyond
    float rwy_speed = 14.0f;        // backtracking on the runway
    // a flight
    float to_accel = 6.5f, v_rotate = 76.0f, v_lift = 84.0f, v_circuit = 105.0f, v_touch = 70.0f, v_vacate = 9.0f;
    float climb = 0.16f, glide = 0.0524f, circuit_h = 320.0f, circuit_r = 1300.0f, final_m = 3500.0f, aim_in = 300.0f, roll_decel = 4.0f;
};

struct TaxiPlane {
    enum Phase : uint8_t { Parked = 0, Startup, Taxi, Dwell, Shutdown, Takeoff, Flight, Rollout, Gone };
    enum Wait : uint8_t { Go = 0, Reserved = 1, Traffic = 2, Runway = 3 };
    enum Light : uint8_t { Beacon = 1, Nav = 2, TaxiLight = 4, Landing = 8, Strobe = 16 };
    Phase     phase = Parked;
    glm::vec3 pos{0.0f};            // its middle; y: the ground under it + how high it flies (the game adds its gear)
    float     yaw = 0.0f, pitch = 0.0f, bank = 0.0f;      // bank > 0: right wing down
    float     speed = 0.0f;
    float     steer = 0.0f;         // the nose wheel (rad, > 0 right)
    float     engine = 0.0f;        // 0 off; else the throttle (idle 0.12)
    float     burner = 0.0f;
    float     gear = 0.0f;          // 0 down .. 1 up
    float     agl = 0.0f;           // m over the ground
    uint8_t   lights = 0;
    Wait      wait = Go;
    int       at = -1;              // the node it stands on (-1: under way)
    int       goal = -1;            // where this leg ends
    int       dest = -1;            // the stand its movement ends on
    uint8_t   tour = 0;             // (TaxiSim::Tour) what it is doing
};

class TaxiSim {
   public:
    enum Tour : uint8_t { None = 0, Move, Service, RunwayLoop, Full, Fly, kTours };
    static const char* tour_name(uint8_t t);
    static constexpr int kMax = 8;

    explicit TaxiSim(const TaxiNet& net, TaxiParams p = TaxiParams());
    ~TaxiSim();
    TaxiSim(const TaxiSim&) = delete;
    TaxiSim& operator=(const TaxiSim&) = delete;

    void set_space(VehicleSpace* space);                          // (null: none)
    void set_ground(std::function<float(float, float)> height);   // the paving's top at x, z
    void set_runway_busy(bool busy);                              // the game's: somebody else has the runway
    void set_night(bool night);
    void set_fast(bool fast);                                     // movements within seconds of each other (pictures, tests)
    void set_flights(bool on);                                    // may they take off (default on)
    // n aircraft on the first n stands (the same for the same seed), their first movements spread out.
    void populate(uint32_t seed, int n);
    void step(float dt);

    const std::vector<TaxiPlane>& planes() const;
    const TaxiNet& net() const;
    const TaxiParams& params() const;
    bool runway_held() const;                  // one of these aircraft has the runway
    int  runway_owner() const;
    // A movement by hand (tests, hooks): aircraft k, parked, does `tour` now. False: it cannot (not parked, no free stand).
    bool send(int k, Tour tour);
    void set_idle(int k, float seconds);       // when aircraft k next moves by itself
    // Aircraft k is lost (shot, wrecked by the game): what it held is free; a new one stands on a free stand later.
    void lose(int k);
    // Checks (tests, logs): who holds a node / an edge (-1 nobody); how far aircraft k is off its way (m);
    // how long it has waited where it is (s).
    int   node_owner(int n) const;
    int   edge_owner(int e) const;
    float off_track(int k) const;
    float waited(int k) const;
    long  movements() const;                   // movements finished since the start
    std::string take_log();                    // what happened since the last call (a line each)
    std::string describe(int k) const;

    void serialize(std::vector<uint8_t>& out) const;
    bool apply(const uint8_t* data, size_t size);                 // makes it a replica: step() then only follows
    bool replica() const;

   private:
    struct Impl;
    Impl* d_;
};

}  // namespace vibe::npc
