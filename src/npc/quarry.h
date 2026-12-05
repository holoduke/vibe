#pragma once
// THE QUARRY'S LORRIES (2026-12-01): a part of the environment engine beside npc::World and
// npc::Medic. A fleet of tippers runs loads of sand and stone out of the sandstone quarry
// (engine/quarry.h, vk_engine/quarry.cpp) on the road network, for ever:
//   1. in by road to the quarry's gate, along the yard's in-lane, round at its west end and up the
//      out-lane to the loading bay - behind whoever is there already (they queue: a lorry keeps
//      its distance to the one ahead of it on its way, standing or moving);
//   2. loaded by the wheel loader: four buckets, the heap rising in the body (Unit::load);
//   3. on over the weighbridge (a stop to be weighed) and out of the gate;
//   4. by road to a drop (the places the game gives: the end of the tower's road, the far end of
//      the south highway - building works), pulled over on the verge;
//   5. tipped there (Unit::tip: the body up and down, the load poured out);
//   6. back by road to the quarry: 1. again.
// Every drive is planned up front when it begins - the road graph (npc/road_graph.h: Dijkstra over
// the highway lines, the haul road among them) between the yard's own ways - smoothed, with the
// speed planned along it (bends, the yard, braking back from every slower point), as the ambulances
// do (npc/medic.h). Some lorries begin in the yard, the rest spread along their drives.
//
// Like npc::World it knows nothing of drawing, physics or the network: fixed steps of 0.1 s; the
// authority steps it, the other machines apply() what it serialize()s and blend between two states.
// Its lorries are shown as NPC cars of the kind kTipper (vk_engine/quarry.cpp).
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "npc/road_graph.h"

namespace vibe::npc {

// The quarry's ways, in world coordinates (engine/quarry.h: the yard's lanes).
struct QuarrySite {
    std::vector<glm::vec3> in;         // from the road's in-lane at the gate along the yard to the loading bay (its last point)
    std::vector<glm::vec3> out;        // from the loading bay to the weighbridge (its last point)
    std::vector<glm::vec3> exit;       // from the weighbridge out of the gate onto the road's out-lane
    glm::vec4 yard{0.0f};              // the yard's rectangle (x0, z0, x1, z1): slow inside
    std::vector<glm::vec3> drops;      // where loads go (near a road: the lorry stops on the verge beside the road point nearest it)
    // The ONE-LANE roads (the castle lane): their centre lines. Two lorries that meet on one pass with each
    // keeping to its right-hand shoulder (the game gives such a road a lane 1.5 m right of its middle), the
    // empty one waiting where it is - a passing place wherever they meet - and the loaded one going by slowly.
    std::vector<std::vector<glm::vec3>> narrow;
};

class Quarry {
public:
    static constexpr int kFleet = 10;
    enum class Phase : uint8_t {
        In = 0,         // by road to the quarry, through the yard to the loading bay (or the queue for it)
        Load,           // at the loading bay: the buckets come
        Weigh,          // to the weighbridge and stopped on it
        Haul,           // out of the gate, by road to the drop
        Tip,            // at the drop: the body up, the load out, the body down - then a three-point turn (In)
        kCount
    };
    struct Unit {
        Phase     phase = Phase::In;
        glm::vec3 pos{0.0f};           // the middle of the wheelbase, on the road
        float     yaw = 0.0f;          // as View::yaw
        float     speed = 0.0f;        // m/s
        float     load = 0.0f;         // 0 empty .. 1 full (the heap in the body)
        float     tip = 0.0f;          // 0 down .. 1 the body fully up
        uint8_t   drop = 0;            // which drop it runs to
    };

    Quarry();
    ~Quarry();
    Quarry(const Quarry&) = delete;
    Quarry& operator=(const Quarry&) = delete;

    bool set_site(const QuarrySite& site);                       // false: not a usable site
    void set_roads(const std::vector<RoadGraph::LineIn>& lines);
    void set_ground(std::function<float(float, float)> height);  // (the three-point turn off the road)
    // THE SHARED SPACE (npc/vehicle_space.h; null: none): the lorries are in it, follow whatever is on their
    // way, make way for a siren, and are never moved into anything (the guard).
    void set_space(class VehicleSpace* space);
    // The fleet, spread over the loop (the same for the same seed): a lorry loading, two queued,
    // one on the weighbridge, the rest on their drives. `n`: how many (at most kFleet).
    void populate(uint32_t seed, int n = kFleet);

    // THE AUTHORITY'S. Lorry k taken by a player (it stands or barely rolls): out of the fleet kTakenFor s -
    // then a new one comes in by the yard's in-lane.
    static constexpr float kTakenFor = 300.0f;
    bool can_take(int k) const;
    bool take(int k);

    void update(float dt);                                      // authority: fixed steps; replica: its clock
    void units(std::vector<Unit>& out) const;

    void serialize(std::vector<uint8_t>& out) const;
    bool apply(const uint8_t* data, size_t size);
    bool replica() const;

    std::string describe() const;      // a line a lorry
    std::string take_log();            // (2026-12-05) a lorry step that took over 2 ms: which, its phase before and after, why - the frame-stall meter
    const RoadGraph& roads() const;
    int  loads_out() const;            // loads tipped since the start (logs)
    int  turned_away() const;          // lorries that turned round at a hole with no way round, since the start
    // The length of each lorry's present drive and how far along it is (tests, logs).
    float drive_left(int k) const;
    // Tests (VIBE_QUARRY_TEST_TIP): lorry k, out with a load, put `metres` short of its drop.
    void test_near_drop(int k, float metres);

private:
    struct Impl;
    Impl* d_;
};

const char* quarry_phase_name(Quarry::Phase p);

}  // namespace vibe::npc
