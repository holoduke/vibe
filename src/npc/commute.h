#pragma once
// THE COMMUTERS (2026-12-01): a few hundred cars with their drivers who live at the airfield or by the
// service station and work in the tower. Part of the NPC world (npc.h World owns one, steps it with
// its own agents, puts its cars and people in the same views and on the same wire); no drawing,
// physics or network in it.
//
// A commuter's day, over and over (the hour of the day decides how long each stay is):
//   home      the car is in the garage at home (not in the world);
//   to work   it leaves home, drives the route to a bay of the tower's car park and parks nose first;
//   alight    the driver gets out (Act::CarExit), walks to the lobby and goes in (not in the world);
//   at work   a while;
//   back      he comes out, walks to his car, gets in (Act::CarEnter); the car backs out of the bay and
//             drives the route home, where it leaves the world as soon as nobody is near to see it.
//
// NAVIGATION UP FRONT. The roads are a GRAPH of one-way lanes (CommuteSetup in npc.h; the course's two
// directions are added from the World's road): where a lane leaves or joins another is found from the
// geometry, and the conflicts - where a lane given way on is met or crossed - too. When a commuter is
// given a task (to work / home) the whole route is planned there and then (Dijkstra over the lanes'
// junctions, by time at each lane's speed) and turned into ONE path: points along every lane it takes,
// the speed allowed at each (the lane's, the bends', a stop at the end), and the places where it must
// give way. Then it only drives that path.
//
// DRIVING. Each step (0.1 s), each car looks along its own path ahead: whatever stands or drives on it
// (another commuter, a car of the world's traffic, a player's car, a player on foot) is followed at a
// time gap and never closer than it can brake for (two cars each on the other's path - crossing - the
// one nearer the crossing goes first). Before a place where its lane gives way it looks along the lane
// it meets for what comes (commuters, and the world's traffic on the course) and goes only into a gap.
// THE LEVEL OF SIMULATION is the brain's (npc/brain.h): NEAR a player (FULL) a car is a car - the bicycle model with
// pure pursuit, as the world's traffic (npc.cpp "HOW A CAR MOVES"); further off (MEDIUM) it is moved along its path
// (no steering) five times a second, by the same rules, speeds and gaps; FAR and with nothing on its way it is
// carried along its path once a second (commute.cpp far_drive). Commuters on the course are given to the world's traffic as things on the road
// (it follows them as it follows its own), and they see the world's cars.
//
// Nothing stands for good: a car that has stood 40 s where it should drive, with nobody near to see,
// (90 s if seen) drives on through whatever holds it (logged: "stuck").
#include "npc/npc.h"

#include <memory>
#include <string>
#include <vector>

namespace vibe::npc {

class Commute {
public:
    Commute();
    ~Commute();
    // The graph (see above). `road`: the world's course; `lane`: its lanes' distance from the centre line.
    bool build(const CommuteSetup& setup, const Road& road, float lane);
    bool ready() const;
    void populate(uint32_t seed, int count);
    int  count() const;

    // What is not the commuters' (the world's cars, the players' cars): where it is, how it moves.
    // `course`: it drives the course (s: metres along it, goff: metres right of the centre line, both
    // for increasing s; v_s: its speed along increasing s).
    struct Other { glm::vec3 pos{0.0f}; float yaw = 0.0f, speed = 0.0f, hl = 2.35f, hw = 1.02f; bool course = false; float s = 0.0f, goff = 0.0f, v_s = 0.0f; bool hole = false; };      // (hole: a hole in the road, npc/hazard.h - gone round off the asphalt too)
    // THE BRAIN (npc/brain.h; the world's): every commuter has a slot in it - its level of simulation (driven as a car
    // near a player, moved along its path a few times a second further off, carried along once a second far away),
    // when it is stepped and with how much time - and it knows where the players are and look (a garage lets a car
    // come and go behind a player's back). brain_place: each step before the brain decides (World::step).
    // shown: was commuter k stepped in this step of the world, and how many steps until its next (what is shown of
    // it moves evenly over that: npc.cpp "SHOWN OVER ITS OWN INTERVAL").
    void set_brain(class Brain* brain);
    void brain_place();
    bool shown(int k, int& every) const;
    int  level(int k) const;                       // (npc::Lod of commuter k now)
    // THE SHARED SPACE (npc/vehicle_space.h; null: none): its cars are in it, never moved into anything (the
    // guard), make way for a siren and hold at a junction while one is near.
    void set_space(class VehicleSpace* space);
    // What stands off the road within r of a place (World::set_solid): going round a hole over the verge keeps out of it.
    void set_solid(std::function<bool(glm::vec3 p, float r)> solid);
    // The traffic centre (npc/traffic_centre.h): told where a road is closed - nothing gets round what stands there -
    // and when it is open again. How many such places the commuters know now.
    void set_centre(class TrafficCentre* centre);
    void set_crossings(class Crossings* crossings);      // (npc/crossing.h: a driver on foot asks before he steps on to a zebra)
    // THE MANOEUVRE PLANNER (npc/manoeuvre.h; null: none - the ways round and the turns as before it): the one all
    // vehicle systems ask, and the land it plans on (what stands off the road, the ground's height, the water).
    void set_planner(class Manoeuvre* planner);
    void set_land(const struct PlanLand& land);
    int  roads_closed() const;
    void step(float dt, const std::vector<Other>& others, const std::vector<glm::vec3>& walkers, float hours);

    // Its cars and people as views (2 a commuter, numbers base + 2k and base + 2k + 1).
    void views(std::vector<View>& out, int base) const;
    // Its cars on the course, for the world's traffic: metres along, right of the centre line, speed along
    // increasing s, half length and width.
    struct OnCourse { float s, goff, v, hl, hw; int key; };
    void on_course(std::vector<OnCourse>& out) const;
    // ... and its cars on the lanes that leave the course or join it (a turn in, a turn out - npc_world.cpp), while
    // they are within reach of it: where they are, which way they face, how fast, and the course's metres near them (a
    // hint for finding them on it, -1: none). The world's traffic did not know them: a southbound car drove up to a car
    // turning left in front of it, the guard stopped it there, and the two stood for good (2026-12-07, the airfield).
    struct Beside { glm::vec3 pos{0.0f}; float yaw = 0.0f, v = 0.0f, hl = 2.35f, hw = 1.0f, hint = -1.0f; int key = 0; };
    void beside_course(std::vector<Beside>& out) const;
    // Its cars within r of p (x, z, yaw, half length) - for the station's own cars on the site.
    void cars_near(glm::vec3 p, float r, std::vector<glm::vec4>& out) const;

    // Shot: k is a view number from base (even: a car - its driver; odd: the person).
    bool kill(int k);
    // STRUCK (round 6; World::push_car for a commuter's car): a blow from the crash solver - `dv` the speed it gives
    // the car (m/s, world), `spin` rad/s. A car on the road slides and turns with it (never into anything: the
    // guard), its driver stands on the brake and stays a few seconds, then drives on - through the planner, back
    // onto its route from wherever it was left. A blow of 16 m/s or more: it is a wreck where it stops.
    bool push(int k, glm::vec3 dv, float spin);
    // (2026-12-05) its wrecks (view: 2 k, counted from its base), and one taken by a recovery truck (npc.h World::wrecks)
    void wrecks(std::vector<World::Wreck>& out) const;
    bool tow(int k);
    void wrecks_cleared(std::vector<int>& out);        // (appends) the wrecks that went unseen since last asked: World::wrecks_cleared
    void lanes(std::vector<std::vector<glm::vec3>>& out) const;      // (every lane's points, in the order it is driven: the recovery trucks' roads)
    // How far `p` is from the middle of the nearest lane at about its height (within 4 m) - any lane, the course's too.
    // THE JAM LADDER (npc/jam_ladder.h): a car parks off the lane only where this is 3.6 m or more.
    float lane_dist(glm::vec3 p) const;
    int  pushed() const;
    // Taken by a player (k: the car's view number from base, even): one that stands or barely rolls
    // (kTakeSpeed) leaves the commuters' world, its driver runs off (commute.cpp "TAKEN BY A PLAYER").
    bool can_take(int k) const;
    bool take(int k);
    // THE CROWD (npc/crowd.h): a shot or a blast at `at`: those on foot within `r` run the rest of their
    // walk (into the tower, or to the car and in) for `secs`; they show as Mood::Flee. How many run now.
    void scare(glm::vec3 at, float r, float secs);
    int  running() const;

    std::string take_log();
    std::string census() const;
    World::CommuteCount counts() const;
    bool route(const std::string& through, std::vector<glm::vec4>& pts) const;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

}  // namespace vibe::npc
