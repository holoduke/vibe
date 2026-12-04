#pragma once
// THE ROAD WORKS (2026-12-04; the owner: "a hole in the road gets a repair team - a dump truck with sand, a
// road roller, construction workers; a construction yard with an office near the big highway intersection
// from which the teams are dispatched").
//
// A part of the environment engine beside npc::World, npc::Medic and npc::Quarry. The depot
// (engine/works_depot.h, tools/works/make_depot.py) has kTeams teams, each a crew van, a tipper with a load
// of fill and a road roller, standing in its bays. A hole in a road is REPORTED (report(): the game does it
// for every crater that reaches a road's asphalt); it waits in the JOB QUEUE; the worst job - by the road's
// class, the queue of traffic behind it, how long it waits - goes to a free team, which
//   1. drives out by road (npc/road_graph.h), beacons on, the tipper first, the roller, the van last;
//   2. stops before the hole in its own lane: the van furthest back as a rear guard;
//   3. the crew gets out and sets a row of cones from the lane's edge in to the centre line and along it;
//   4. the tipper turns in the road (three legs) and backs up to the hole's edge, a man guiding it;
//   5. tips its load into the hole (the hole fills in kFillSteps visible steps: take_events FillStep);
//   6. the tipper drives home for the next load; the crew rakes the fill level (the last step);
//   7. the roller rolls over the patch, forward and back, three lanes of it; the patch is made (Repaired:
//      the game restores the ground, lays fresh asphalt, and the hole's record goes);
//   8. the roller and the van turn round, the crew collects the cones, VehicleSpace::road_repaired opens
//      every lane closed there, and they drive home - or on to the next job, where the tipper meets them
//      with a new load from the depot;
//   9. at home each backs into its bay.
// Among the others: every vehicle is in the one space of all vehicles (npc/vehicle_space.h, VSys::Works),
// follows whatever is on its way, brakes for people (people_step), is never moved into anything (the
// guard); the crew on foot is in the space as people (nobody drives into them) and so are the cones (the
// traffic goes round the closed lane as round anything that stands). Something that cannot go on for
// kStuck seconds gives its step up and the work goes on without it (logged) - nothing waits for ever.
//
// Like the others it knows nothing of drawing, physics or the network: fixed steps of 0.1 s; the authority
// steps it (server::Server::step_works), the other machines apply() what it serialize()s and blend between
// two states. Shown by vk_engine/works_world.cpp. Tests: tests/test_works.cpp.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "npc/npc.h"
#include "npc/road_graph.h"

namespace vibe::npc {

class VehicleSpace;

// ---------------------------------------------------------------------------------------------------
// THE JOB QUEUE: pure numbers (tests "[works][queue]").
// ---------------------------------------------------------------------------------------------------
struct WorksJob {
    enum State : uint8_t { Waiting = 0, Assigned = 1, Done = 2, Dropped = 3 };
    uint32_t  id = 0;            // the job's own number
    uint32_t  hole = 0;          // whose it is (the game's crater id; 0: none)
    glm::vec3 pos{0.0f};         // the hole's middle, on the ground that was
    float     radius = 4.0f;     // out to the foot of its rim
    uint8_t   road_class = 1;    // 3 a highway, 2 a side road, 1 a lane or a dirt road
    uint16_t  queue = 0;         // vehicles waiting at it (the traffic's count, when somebody gives it)
    float     age = 0.0f;        // seconds since it was reported
    float     hold = 0.0f;       // not to be given out for so long yet (no way there was found)
    State     state = Waiting;
    int       team = -1;
};
// What a job weighs: the road's class first (a highway before a lane), then the queue behind it (a vehicle
// counts as 20 s of waiting), then how long it has waited.
inline float works_priority(const WorksJob& j) { return 1000.0f * float(j.road_class) + 20.0f * float(j.queue) + j.age; }

class WorksQueue {
   public:
    static constexpr float kMerge = 6.0f;      // a report this near a job still open is that job (the bigger radius)
    static constexpr int   kMax = 48;
    // A new job, or the open one it was merged into. 0: not taken (the list is full of open jobs).
    uint32_t report(glm::vec3 pos, float radius, int road_class, uint32_t hole = 0);
    void set_queue(uint32_t id, int vehicles);
    void tick(float dt);
    // The heaviest waiting job (not held back); among equals the nearest to `from`. Null: none.
    WorksJob* next(glm::vec3 from);
    WorksJob* find(uint32_t id);
    const WorksJob* find(uint32_t id) const;
    void assign(uint32_t id, int team);
    void done(uint32_t id);
    void put_back(uint32_t id, float hold);    // its team could not get there: waits again, held back `hold` s
    void drop(uint32_t id);                    // the hole is gone by itself
    int  waiting() const;
    int  open() const;                         // waiting or assigned
    const std::vector<WorksJob>& jobs() const { return jobs_; }
   private:
    std::vector<WorksJob> jobs_;
    uint32_t next_id_ = 1;
};

// ---------------------------------------------------------------------------------------------------
// THE DEPOT'S WAYS, in world coordinates (depot.col's `bay`, `gate`).
// ---------------------------------------------------------------------------------------------------
struct WorksSite {
    std::vector<glm::vec4> bays;       // where each vehicle stands (the middle, on the ground) and its yaw (nose to the yard)
    glm::vec3 gate{0.0f};              // the gate's middle
    glm::vec3 road{0.0f};              // a point on the depot's road outside the gate (the road graph is joined there)
    float     drive_z = 0.0f;          // unused when 0: the driveway's line through the yard is the gate's z
    glm::vec4 yard{0.0f};              // the yard's rectangle (x0, z0, x1, z1): slow inside
};

class Works {
   public:
    static constexpr int kTeams = 2, kVehicles = 3, kCrew = 3, kCones = 12, kFillSteps = 4, kPatches = 16;
    enum Vehicle : uint8_t { Tipper = 0, Roller = 1, Van = 2 };
    enum class Phase : uint8_t {
        Ready = 0,      // in its bays
        Out,            // on its way to a job
        Cones,          // stopped before the hole: the crew sets the cones
        Turn,           // the tipper turns in the road
        Back,           // ... and backs up to the hole
        Tip,            // the load goes in
        Rake,           // the crew rakes it level; the tipper leaves
        Roll,           // the roller goes over it
        Clear,          // the roller and the van turn, the cones are collected
        Home,           // driving home
        kCount
    };
    struct Person { bool shown = false; glm::vec3 pos{0.0f}; float yaw = 0.0f; Pose pose = Pose::Stand; float speed = 0.0f; uint8_t tool = 0; };   // tool: 0 none, 1 a cone carried, 2 a rake, 3 a shovel
    struct Car {
        glm::vec3 pos{0.0f}; float yaw = 0.0f, speed = 0.0f;
        bool  beacon = false, parked = true;
        float load = 0.0f, tip = 0.0f;      // (the tipper)
        float bend = 0.0f;                  // (the roller: its articulation, radians, + to the right)
    };
    struct Unit {
        Phase     phase = Phase::Ready;
        uint32_t  job = 0;
        glm::vec3 hole{0.0f}; float radius = 0.0f;
        float     fill = 0.0f;              // 0 the hole as it was .. 1 level (the roller makes the patch)
        Car       car[kVehicles];
        Person    crew[kCrew];
        uint16_t  cones = 0;                // which of cone[] stand on the road
        glm::vec3 cone[kCones];
    };
    struct Patch { glm::vec3 pos{0.0f}; float radius = 0.0f; float yaw = 0.0f; };
    // What the game has to do to the world (the authority's; a replica works its own out from the states).
    struct Event {
        enum What : uint8_t { FillStep = 0, Repaired = 1 };
        What what = FillStep; uint32_t job = 0, hole = 0; glm::vec3 pos{0.0f}; float radius = 0.0f; float fill = 0.0f; float yaw = 0.0f;
    };

    Works();
    ~Works();
    Works(const Works&) = delete;
    Works& operator=(const Works&) = delete;

    bool set_site(const WorksSite& site);                        // false: not a usable site
    void set_roads(const std::vector<RoadGraph::LineIn>& lines);
    void set_ground(std::function<float(float, float)> height);
    void set_space(VehicleSpace* space);
    // How fast the WORK goes (cones, tipping, raking, rolling: 1 real; VIBE_WORKS_FAST - the driving is not changed).
    void set_pace(float k);
    void populate(int teams = kTeams);

    // THE AUTHORITY'S. A hole in a road (the one way in). 0: not taken.
    uint32_t report(glm::vec3 pos, float radius, int road_class, uint32_t hole = 0);
    void     set_queue(uint32_t job, int vehicles);
    void     cancel_hole(uint32_t hole);                         // the hole is gone by other means

    void update(float dt);
    void units(std::vector<Unit>& out) const;
    void patches(std::vector<Patch>& out) const;                 // the last kPatches patches laid (every machine)
    std::vector<Event> take_events();

    void serialize(std::vector<uint8_t>& out) const;
    bool apply(const uint8_t* data, size_t size);
    bool replica() const;

    const WorksQueue& queue() const;
    const RoadGraph& roads() const;
    int  repaired() const;             // jobs done since the start
    int  gave_up() const;              // steps given up because something could not go on
    std::string describe() const;      // a line a team that is out, and the queue
    std::string take_log();            // what happened since the last call
    // Tests: team t's vehicles put `metres` short of where they stop at their job (it must be on its way).
    void test_near_job(int t, float metres);

   private:
    struct Impl;
    Impl* d_;
};

const char* works_phase_name(Works::Phase p);

}  // namespace vibe::npc
