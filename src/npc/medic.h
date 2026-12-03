#pragma once
// THE AMBULANCE SERVICE (2026-12-01): a part of the environment engine beside npc::World. A fleet of
// ten ambulances stands ready in the hospital's station (tools/hospital/make_hospital.py: its bays and
// ways). Whenever somebody dies or is wounded - a player, a person of the NPC world, a soldier - the
// game reports it (report()); the DISPATCHER gives the case to the nearest free ambulance, which
//   1. plans its whole way up front on the road graph (npc/road_graph.h): out of its bay, over the
//      apron to the gate, along the roads to the road point nearest the body, and pulls over there;
//   2. drives it with the siren on and the light bar flashing (fast on the roads, slowly on the plot,
//      braking for every bend in time: the speed along the way is planned with the way);
//   3. stops; two paramedics get out at the back with a stretcher and walk to the body carrying it;
//   4. load it (the body is taken away: take_done() tells the game which, it removes the ragdoll) -
//      or, for somebody wounded, treat him there (take_done(): treated; the game lets him go);
//   5. carry it back, stow it, drive back without the siren - to the stop under the canopy, carry the
//      stretcher in through the emergency doors, come out again;
//   6. drive on to the apron, back into its bay, and it is ready again.
// A case nobody can take now waits until an ambulance is free (one on its way home empty counts as
// free and turns round). A case whose body is gone (cancel()) sends its ambulance home.
//
// Like npc::World it knows nothing of drawing, physics or the network: fixed steps of 0.1 s; the
// authority steps it, the other machines apply() what it serialize()s and blend between two states.
// Its ambulances and paramedics are shown as NPC cars and people (vk_engine/medic_world.cpp).
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "npc/npc.h"
#include "npc/road_graph.h"

namespace vibe::npc {

class VehicleSpace;

// The hospital's ways, in world coordinates (hospital.col's `bay`, `out`, `in`, `stop`, `door`, `apron`).
struct MedicSite {
    std::vector<glm::vec4> bays;       // where each ambulance stands (the middle of its wheelbase, on the ground) and its yaw (facing out)
    std::vector<glm::vec3> out;        // from the apron to the gate - the last point is out on the road
    std::vector<glm::vec3> in;         // from the road through the gate to the lane under the canopy
    glm::vec4 stop{0.0f};              // where it stands under the canopy, and its yaw
    std::vector<glm::vec3> apron;      // from the stop on to the apron
    glm::vec3 door{0.0f};              // the emergency department's doors
    glm::vec4 plot{0.0f};              // the plot's rectangle (x0, z0, x1, z1): slow inside
};

class Medic {
public:
    static constexpr int kFleet = 10;
    enum class Phase : uint8_t {
        Ready = 0,      // in its bay, nobody to be seen
        Out,            // on its way to a case, siren and lights
        CrewOut,        // stopped; the paramedics carry the stretcher to the body
        Work,           // at the body: loading it / treating him
        CrewBack,       // carrying the stretcher back
        Stow,           // putting it in at the back
        Home,           // driving back to the hospital
        Unload,         // under the canopy: carrying the stretcher to the doors
        Inside,         // in the building
        OutDoor,        // coming back with the empty stretcher
        Stow2,          // putting it in
        Apron,          // driving on to the apron
        Reverse,        // backing into the bay
        kCount
    };
    enum class CaseKind : uint8_t { Dead = 0, Wounded = 1 };
    struct Person { bool shown = false; glm::vec3 pos{0.0f}; float yaw = 0.0f; Pose pose = Pose::Stand; float speed = 0.0f; };
    struct Stretcher { bool shown = false, loaded = false; glm::vec3 pos{0.0f}; float yaw = 0.0f; };
    struct Unit {
        Phase     phase = Phase::Ready;
        glm::vec3 pos{0.0f};           // the middle of the wheelbase, on the road
        float     yaw = 0.0f;          // as View::yaw
        float     speed = 0.0f;        // m/s, negative backing
        bool      siren = false, lights = false;
        Person    crew[2];
        Stretcher stretcher;
    };
    // A case closed: a body taken away (Dead) or somebody treated (Wounded).
    struct Done { uint32_t id = 0; glm::vec3 pos{0.0f}; CaseKind kind = CaseKind::Dead; };

    Medic();
    ~Medic();
    Medic(const Medic&) = delete;
    Medic& operator=(const Medic&) = delete;

    // The hospital (before populate). False: not a usable site (no bays, no ways).
    bool set_site(const MedicSite& site);
    // The roads (npc/road_graph.h). The site's gate must be within reach of one of them.
    void set_roads(const std::vector<RoadGraph::LineIn>& lines);
    // The ground's height (where the paramedics walk).
    void set_ground(std::function<float(float, float)> height);
    // What stands in the way OFF the road (a tree, a rock, a rail, a wall) within r of a place: an
    // ambulance that goes round a standing queue over the verge keeps out of it (drive_step, THE
    // VERGE). Unset: only the ground's level is looked at.
    void set_solid(std::function<bool(glm::vec3 p, float r)> solid);
    // The fleet in its bays, all ready.
    void populate();
    // THE SHARED SPACE (npc/vehicle_space.h; null: none - the ambulances see nothing, as tests may want):
    // the ambulances are in it, follow whatever is on their way, go past it down the middle or in the other
    // lane when that is free (siren on), and are never moved into anything (the guard).
    void set_space(VehicleSpace* space);
    // The planner every vehicle system asks (npc/manoeuvre.h; null: none - an ambulance held up stands, as before it).
    void set_planner(class Manoeuvre* planner);
    int  planned() const;              // ways round it has driven as plans, since the start

    // THE AUTHORITY'S. A new case at `pos`; its number (> 0), or 0 when there is no service.
    uint32_t report(glm::vec3 pos, CaseKind kind);
    void     move_case(uint32_t id, glm::vec3 pos);     // the body slid: where it lies now
    void     cancel(uint32_t id);                       // the body is gone: nothing to fetch
    bool     open_case(uint32_t id) const;              // still to be dealt with
    // THE AUTHORITY'S. Ambulance k taken by a player (it stands or barely rolls: kTakeSpeed): its case goes
    // back to the dispatcher, it is out of the service for kTakenFor s - then a new one stands in its bay.
    static constexpr float kTakenFor = 300.0f;
    bool     can_take(int k) const;
    bool     take(int k);

    // Authority: steps in fixed steps. Replica: moves its clock (views blend).
    void update(float dt);
    void units(std::vector<Unit>& out) const;
    // The cases closed since the last call (on every machine: a replica learns them from apply()).
    std::vector<Done> take_done();

    void serialize(std::vector<uint8_t>& out) const;
    bool apply(const uint8_t* data, size_t size);
    bool replica() const;

    // For logs and tests.
    int  ready() const;                // ambulances in their bays
    int  waiting() const;              // cases nobody has taken yet
    std::string describe() const;      // a line an ambulance that is out
    const RoadGraph& roads() const;
    // The way an ambulance was given last (tests, the log): its points and its length.
    const std::vector<glm::vec3>& last_way() const;

private:
    struct Impl;
    Impl* d_;
};

const char* medic_phase_name(Medic::Phase p);

}  // namespace vibe::npc
