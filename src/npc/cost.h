#pragma once
// WHAT THE NPC WORLD COSTS, PER SYSTEM (2026-12-04, the owner: "optimise the NPC intelligence system").
// A permanent meter: every system's step sits in a cost::Scope; the host process calls end_frame() once a
// frame and logs the line it gives now and then (`[npc-cost]`, the game: VIBE_LOG_NPC_COST=1, every 600
// frames; the headless server the same). Off: a Scope is one predictable branch.
//
// Times are EXCLUSIVE: a scope inside another (the planner's tick inside the commuters' step) takes its time
// out of the outer one, so the columns add up to the total. One thread only (the thread that steps the world).
//
// The line: per system the mean per frame and the worst frame of the window, in microseconds; then the total -
// mean per frame, mean per frame THAT RAN A STEP of the NPC world (it steps ten times a second, so most
// frames run none), and the worst frame.
#include <cstdint>
#include <string>

namespace vibe::npc::cost {

enum Sys : int {
    People = 0,     // the NPC world's people (step_person, keeping apart, out of vehicles)
    Crowd,          // threats heard, fear, the curious
    Traffic,        // the NPC world's cars (the course, the station, the police, the buses)
    Commuters,      // npc/commute.cpp
    Planner,        // the manoeuvre planner's tick (npc/manoeuvre.cpp)
    Space,          // publishing to the one space of all vehicles, things on the road, zones, the snapshot
    Hits,           // cars that strike people and cars (the host process's hit physics)
    Security,       // the security centre, flares
    Taxi,           // the aircraft that taxi
    Sharks,
    Works,          // the road works' teams
    Doors,
    Lights,         // the traffic centre, the lights' bars, the gates' booms
    Medic,          // the ambulances
    Quarry,         // the lorries
    Replication,    // the world as entities, each client's packets
    Brain,          // the scheduler itself (npc/brain.h)
    kCount
};
const char* name(Sys s);

void enable(bool on);
bool on();

struct Scope {
    explicit Scope(Sys s);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
private:
    int      sys_;
    int      parent_;
    int64_t  t0_;
    int64_t  child_;
    int64_t* prev_child_ = nullptr;
};

// The NPC world ran a step in this frame (World::update says so).
void note_step();
// Agents by level of simulation, as the brain has them now (for the line).
void note_levels(int full, int medium, int far_, int asleep, int full_unseen);
// Once a frame. True every `every` frames with the window's line in `line` (and the window starts anew).
bool end_frame(std::string& line, int every = 600);

// The last finished window's figures (tests, the before/after table).
struct Window { int frames = 0, step_frames = 0; double mean_us = 0.0, mean_step_us = 0.0, worst_us = 0.0; double sys_mean_us[kCount] = {}, sys_worst_us[kCount] = {}; };
const Window& last();

}  // namespace vibe::npc::cost
