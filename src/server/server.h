// THE SERVER MODULE (2026-12-03, the owner: "we dont have server logic. maybe include server logic in the
// client anyway. so later we can move this to a backend. for now its just part of the client. this server
// logic should have the npc simulations, behavior things, weather etc").
//
// The one place where the world is DECIDED. It owns the one space of all vehicles, the traffic centre and
// its lights, the gates' booms, the security centre, the sharks and the world's clock, and it steps the NPC
// world, the ambulances and the quarry's lorries that the level's loader made and handed to it (attach) -
// in one step(dt), in the one order that keeps them out of each other. Nothing in this folder draws,
// plays a sound, opens a socket or includes anything of the engine: it links against vibe_core alone
// (the `vibe_server` program runs a world with no window - tools/server/server_main.cpp).
//
//   IN     where the players are and what they drive (set_players, set_cars), what else stands on the roads
//          (set_obstacles), and commands (report: an incident for the police).
//   STEP   step(dt).
//   OUT    the world as entities (entities(): replication.h turns them into each client's packets, by
//          distance and under a budget), the shared state the presentation reads (world()), and events
//          (take_bites, take_log).
//
// WHO RUNS IT. A machine that plays alone, and the host of a LAN game: the game makes one, feeds it and
// reads world() directly - no packet, no delay. A client that has joined makes none: it has a Replica
// (replication.h) of what the host's server tells it and draws from that. Tomorrow's backend: the same
// class in a process without a window, every player a client (docs/ARCHITECTURE.md "The server module").
#pragma once

#include "npc/brain.h"
#include "npc/medic.h"
#include "npc/npc.h"
#include "npc/quarry.h"
#include "npc/security.h"
#include "npc/shark.h"
#include "npc/taxi.h"
#include "npc/vehicle_space.h"
#include "npc/works.h"
#include "server/replication.h"
#include "server/views.h"
#include "server/world.h"

#include <functional>
#include <string>
#include <vector>

namespace vibe::server {

// A player, as the server needs to know him.
struct PlayerIn {
    uint32_t  id = 0;
    glm::vec3 eye{0.0f};              // where he is (on foot or not)
    glm::vec2 look{0.0f};             // the way he looks (x, z; zero: not known)
    glm::vec3 vel{0.0f};
    bool      on_foot = false;        // ... then `feet`: nothing drives into him
    glm::vec3 feet{0.0f};
    bool      in_water = false;       // the sharks' prey
};
// A players' car: its outline on the ground.
struct CarIn {
    uint32_t  index = 0;              // its number in the list of players' cars
    glm::vec3 c{0.0f};
    float     yaw = 0.0f, half_l = 2.35f, half_w = 1.02f;
    glm::vec2 vel{0.0f};
};
// A shark bit somebody.
struct Bite { uint32_t player = 0, shark = 0; float damage = 0.0f; glm::vec3 at{0.0f}; };

class Server {
   public:
    explicit Server(World& w);
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // ---- THE WORLD'S PARTS the level's loader made (null: none; may be given again later) ----
    void attach(npc::World* w) { npc_ = w; }
    void attach(npc::Medic* m) { medic_ = m; }
    void attach(npc::Quarry* q) { quarry_ = q; }
    void attach(npc::TaxiSim* t) { taxi_ = t; }
    void attach(npc::Works* w) { works_ = w; }
    // The height a car stands on at (x, z) (the flares are laid on it). Without: the incident's own height.
    void set_ground(std::function<float(float, float)> car_ground) { ground_ = std::move(car_ground); }
    // The sea the sharks swim in (none: no sharks).
    void set_sea(const npc::shark::Sea& sea, bool on) { sea_ = sea; sea_on_ = on; }
    npc::shark::StreamRule& shark_rule() { return shark_rule_; }
    // Switches (tests): the one space of all vehicles off (every system for itself), no dispatch of the police.
    void set_space_on(bool on) { space_on_ = on; }
    void set_security_on(bool on) { security_on_ = on; }

    World& world() { return w_; }
    npc::VehicleSpace& space() { return space_; }
    npc::VehicleSpace* space_ptr() { return space_on_ ? &space_ : nullptr; }
    npc::SecurityCentre& security() { return security_; }
    // THE BRAIN (npc/brain.h; the NPC world's - null: no world attached): the one scheduler of every agent's level of
    // simulation. It decides from the players given to this server (set_players: all of them, a host's clients too).
    npc::Brain* brain() { return npc_ ? &npc_->brain() : nullptr; }

    // ---- IN ----
    void set_players(std::vector<PlayerIn> p) { players_ = std::move(p); }
    void set_cars(std::vector<CarIn> c) { cars_ = std::move(c); }
    // What else stands on or by the roads, as the host process knows it (a body, a hole, the ambulances and the
    // lorries as the traffic sees them): the bars of the red lights and the booms are added here.
    void set_obstacles(std::vector<npc::Obstacle> obs) { obstacles_ = std::move(obs); }
    void set_time_of_day(float hours) { hour_ = hours; }
    // An incident for the security centre (npc/security.h): THE ONE WAY IN. 0: not taken.
    uint32_t report(npc::IncidentKind kind, glm::vec3 pos, float severity, float radius = 0.0f);

    // ---- STEP ---- (`fast`: the NPC systems run that many times as fast - tests)
    void step(float dt, float fast = 1.0f);
    // The same in parts, for a host process that has work of its own between them (the game: its ambulances'
    // and lorries' set-up and test hooks sit between the NPC world's step and theirs).
    void step_roads(float dt, float fast);        // players into the space, the booms, the lights, the bars, the NPC world
    void step_npc(float dt);                      // the NPC world alone, in its steps of a tenth (step_roads does this last)
    void step_medic(float dt);                    // the ambulances (dt: theirs - 0 holds them)
    void step_quarry(float dt);                   // the lorries
    void step_works(float dt);                    // the road works' teams (npc/works.h)
    void step_taxi(float dt);                     // the aircraft that taxi on the airfield
    void step_services(float dt);                 // the security centre, the sharks

    // ---- OUT ----
    // Everything that is replicated, as it is now. `now_ms`: the server's clock.
    void entities(std::vector<Ent>& out, uint32_t now_ms);
    // The server's time the NPC world's last step stands for (a step is npc::kStep long, whenever in a frame it ran).
    uint32_t stamp_ms(uint32_t now_ms);
    std::vector<Bite> take_bites() { std::vector<Bite> b; b.swap(bites_); return b; }
    std::string take_log() { std::string s; s.swap(log_); return s; }       // lines for the host process's log
    const std::vector<npc::World::PoliceUnit>& police() const { return police_; }
    int steps() const { return steps_; }                                    // step() calls so far

    // (step_roads' own parts, for a host process that fills the space itself between them - the game:
    //  vk_engine/gates.cpp and signals.cpp call them at their place in vspace_tick)
    void step_gates(float dt);
    // The doors (npc/door.h): every leaf's step - who stands at an automatic one, who of the NPC world comes to a
    // door on his way, who stands in a leaf's way. use_door: a press of the key at door k (a client's comes as an event).
    void step_doors(float dt, const std::vector<glm::vec3>* feet = nullptr);       // feet: the players on foot (the game gives them; else those of set_players)
    door::Use use_door(size_t k);
    void step_lights(float dt);

   private:
    void step_security(float dt);
    void step_sharks(float dt);
    void say(const std::string& line) { log_ += line; log_ += '\n'; }

    World& w_;
    float door_scan_ = 0.0f;
    float light_acc_ = 0.0f;               // (the lights are stepped ten times a second: step_lights)
    npc::World*  npc_ = nullptr;
    npc::Medic*  medic_ = nullptr;
    npc::TaxiSim* taxi_ = nullptr;
    npc::Quarry* quarry_ = nullptr;
    npc::Works*  works_ = nullptr;
    npc::VehicleSpace   space_;
    npc::SecurityCentre security_;
    std::function<float(float, float)> ground_;
    npc::shark::Sea sea_{};
    npc::shark::StreamRule shark_rule_{};
    bool sea_on_ = false, space_on_ = true, security_on_ = true;
    std::vector<PlayerIn> players_;
    std::vector<CarIn> cars_;
    std::vector<npc::Obstacle> obstacles_;
    std::vector<npc::World::PoliceUnit> police_;
    float hour_ = 12.0f;
    float sec_acc_ = 0.0f;
    uint32_t flares_for_ = 0;
    std::vector<Bite> bites_;
    std::string log_;
    int steps_ = 0;
    // the NPC world's steps on the server's clock
    int    npc_steps_ = -1;
    double anchor_ms_ = 0.0;
    bool   anchored_ = false;
    std::vector<ViewCut> cut_;
};

}  // namespace vibe::server
