#pragma once
// THE BRAIN: the one scheduler that owns every NPC agent's LEVEL OF SIMULATION (2026-12-04, the owner:
// "optimise the NPC intelligence system: central, optimised, not everything in full detail when NPCs are
// far away").
//
// Before it every system had its own distance rule (the commuters' kNear, the added sites' wake radius, each
// system's own "does a player see this") and everything else ran in full detail ten times a second wherever
// it was: a car 5 km off steered its bicycle model round a bend nobody saw.
//
// WHAT IT DECIDES. Each agent (a person, a car; a site as a whole) has a SLOT. Every step of the NPC world
// its system says where the agent is and what its state allows (place); begin_step then gives each slot
//   * a LEVEL - from the distance to the NEAREST player of ALL players (a host's clients too), weighted by
//     whether that player looks its way (behind his back counts as `behind` times further; right beside him
//     never), with hysteresis (entered at one radius, left at another), and held between what the agent's
//     state allows:
//       FULL    every step: physics-like motion (the cars' bicycle model), the planner, everything.
//       MEDIUM  every `medium_every`-th step with the time that passed: kinematic on its lane or path with
//               gap keeping, decisions a few times a second.
//       FAR     every `far_every`-th step: carried along its route (or only its timers), no physics.
//       ASLEEP  a SITE nobody is near: its people are not there.
//   * whether it is DUE this step, and the time since its own last step (dt) - its system steps it with
//     that, or leaves it alone. Who is due when is spread over the steps by slot (no step has all of a
//     level's agents), under a budget per step: what does not fit waits a step (the wait adds to its dt:
//     nobody starves, no time is lost).
//
// WHAT THE AGENT'S STATE ALLOWS (place's floor and ceil). floor: the least detail it may have now - a car
// in the middle of a planned manoeuvre says FULL and is stepped every step wherever it is; a car that
// follows a queue says MEDIUM. ceil: the most detail worth having - a parked car, somebody inside a
// building: FAR (its timers, once a second), however near a player is.
//
// PROMOTION IS SEAMLESS. A level changes only when the agent is due - at the end of the stretch it was last
// stepped over - so what is shown of it (the NPC world shows every agent moving evenly over its own
// interval: npc.cpp "SHOWN OVER ITS OWN INTERVAL") has just arrived where the agent is. The state is the
// agent's own at every level (the same struct, the same place on its lane): a queue that formed far away is
// that queue when a player arrives. An agent whose state demands FULL (struck, a manoeuvre begun), or that
// a player is suddenly close to, is promoted at once.
//
// NO PLAYERS GIVEN (tests, tools): everybody FULL, every step - the world as it was. set_on(false): the
// same with players (VIBE_NPC_BRAIN=0: the before of a before/after). Sites sleep by their rule either way.
//
// It also holds WHERE THE PLAYERS ARE AND LOOK for every system's "may this happen unseen" (seen, watched):
// one rule, not one per system.
//
// Data: flat arrays by slot, nothing allocated in a step. One thread (the thread that steps the world).
// Tests: tests/test_npc_brain.cpp. Rules for adding a system: docs/ARCHITECTURE.md "The brain".
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace vibe::npc {

enum class Lod : uint8_t { Full = 0, Medium = 1, Far = 2, Asleep = 3 };

class Brain {
public:
    enum class Kind : uint8_t { Person = 0, Car = 1, Site = 2 };
    // Metres to the nearest player, weighted (see above). FULL inside full_in, left beyond full_out; FAR
    // beyond far_in, left inside far_out. A site: asleep beyond sleep_in from its edge, awake inside sleep_out.
    struct Rule { float full_in, full_out, far_in, far_out, sleep_in, sleep_out; };
    struct Config {
        Rule  rule[3] = {
            {  80.0f, 100.0f, 170.0f, 150.0f, 1e9f, 1e9f },      // a person (bodies are drawn to 150 m; replicated at 10/s to 50 m, 3/s to 120 m)
            { 230.0f, 270.0f, 480.0f, 430.0f, 1e9f, 1e9f },      // a car (replicated at 10/s to 120 m, 4/s to 350 m, 1/s to 900 m)
            {   0.0f,   0.0f,   0.0f,   0.0f, 560.0f, 430.0f },  // a site (its people go when the last player is 560 m from its edge, come at 430 m)
        };
        int   medium_every = 2, far_every = 10;      // steps of the NPC world (0.1 s) between an agent's own steps
        int   medium_budget = 96, far_budget = 24;   // agents of that level stepped in one step at most
        float behind = 1.6f;                         // a player who looks away counts as this many times further off ...
        float beside = 30.0f;                        // ... unless he is this near
    };
    static constexpr float kStep = 0.1f;             // (npc::kStep)

    Brain();
    Config& config() { return cfg_; }
    const Config& config() const { return cfg_; }
    void set_on(bool on) { on_ = on; }
    bool on() const { return on_; }

    // ---- the agents
    void clear();
    int  add(Kind k);                                  // a slot (they are never given back: an agent that is gone is placed with ceil FAR)
    int  size() const { return int(kind_.size()); }

    // ---- the players (every step, before begin_step): where each is and which way he looks (x, z unit; zero or missing: all round)
    void set_eyes(const std::vector<glm::vec3>& at, const std::vector<glm::vec2>& dirs);
    const std::vector<glm::vec3>& eyes() const { return eyes_; }
    const std::vector<glm::vec2>& eye_dirs() const { return dirs_; }
    bool watched(glm::vec3 p, float r) const;          // a player within r of p
    bool seen(glm::vec3 p, float r) const;             // a player could SEE p: within r and right beside it (14 m) or looking its way (75 degrees)
    float distance(glm::vec3 p) const;                 // the weighted distance to the nearest player (1e9: none)
    // THE RULE of "a player could see p", for whoever holds the players' places himself (the one space of all vehicles:
    // npc/vehicle_space.h seen - the ambulances, the lorries and the road works ask it there).
    static bool sees(const std::vector<glm::vec3>& eyes, const std::vector<glm::vec2>& dirs, glm::vec3 p, float r);

    // ---- each step
    // Where the agent is and what its state allows now: `floor` the least detail, `ceil` the most (see above).
    // `radius`: a site's (the distance is taken from its edge).
    void place(int slot, glm::vec3 pos, Lod floor = Lod::Far, Lod ceil = Lod::Full, float radius = 0.0f);
    void begin_step();

    bool  due(int slot) const { return due_[size_t(slot)] != 0; }
    float dt(int slot) const { return float(dt_steps_[size_t(slot)]) * kStep; }      // (meaningful when due)
    int   every(int slot) const { return every_[size_t(slot)]; }                      // steps to its next own step, as planned now
    Lod   level(int slot) const { return Lod(level_[size_t(slot)]); }
    float dist(int slot) const { return dist_[size_t(slot)]; }
    bool  awake(int slot) const { return Lod(level_[size_t(slot)]) != Lod::Asleep; }  // (a site)

    struct Counts {
        int level[4] = { 0, 0, 0, 0 };     // people and cars per level (sites: [3] counts those asleep)
        int due[3] = { 0, 0, 0 };          // stepped in this step, per level
        int deferred = 0;                  // due but over the budget: next step
        int full_unseen = 0;               // FULL only because their state demands it, beyond where a player would make them FULL
    };
    const Counts& counts() const { return counts_; }
    int steps() const { return steps_; }

private:
    Config cfg_;
    bool   on_ = true;
    int    steps_ = 0;
    std::vector<glm::vec3> eyes_;
    std::vector<glm::vec2> dirs_;
    void serve(size_t i, int want, int by_dist);
    std::vector<uint8_t>  kind_, level_, floor_, ceil_, due_, want_;
    std::vector<uint32_t> cand_[2];                  // (those due at MEDIUM, at FAR, in this step: kept between steps - nothing is allocated)
    std::vector<int16_t>  wait_, since_, dt_steps_, every_;
    std::vector<float>    x_, z_, radius_, dist_;
    Counts counts_;
};

}  // namespace vibe::npc
