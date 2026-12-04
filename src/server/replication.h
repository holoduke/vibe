// REPLICATION: what the server module tells each client, and how a client takes it in.
// (2026-12-03, the owner: "game state including positions of all cars, people, traffic lights should be
// send. also think of optimzing. we should not send info that super far away?")
//
//   AN ENTITY (Ent)    everything the world shows that changes: somebody or a car of the NPC world, a traffic
//                      light, a gate's boom, a shark, a flare on the road. A class, a number within it, and two
//                      parts: the DYNAMIC part (place, heading, speed, two bytes of the class's own) and the
//                      SLOW part (up to kSlowMax bytes of the class's own: what it looks like, what it does).
//   RELEVANCE          per client, by how far the entity is from that client's eye, by the class's own radii
//                      (rule()): NEAR - told at every step of the world; MID - a few times a second; FAR - once
//                      a second; beyond - not told at all, and the client is told to forget it. A band is left
//                      only kHyst (12 %) beyond its radius, so nothing flickers at an edge.
//   WHAT IS SENT       only what the client does not have: the server remembers, per client and entity, the
//                      dynamic and the slow part the client has ACKNOWLEDGED (the client names the packets it
//                      received; the server knows what was in each). An entity that stands is told once and
//                      then costs nothing; the slow part goes only when it changes. Nothing is relative to an
//                      earlier packet on the wire (a place is the place), so a lost packet delays, never breaks.
//   THE BUDGET         a packet has a size (kBudget bytes). What is due is sorted by how overdue it is (times
//                      its class's weight; something new, or with a change of its slow part, first) and the
//                      packet is filled from the top: in a crowd the far and the less urgent wait a little
//                      longer - nothing is lost, and the bytes a second have a ceiling.
//   THE CLIENT         (Replica) keeps the last few states of every entity with the server's time stamps and
//                      gives each at a moment a little in the past (kDelayMs when it is near): between two states -
//                      interpolated (along the curve of its heading and speed for what rolls); past the
//                      newest - carried on along its heading for a moment, then it stands. A change that is
//                      no movement (somebody sits down, a car is put somewhere) is flagged by the server and
//                      is never blended across.
// No sockets and no engine types: tests/test_server.cpp drives all of it ([net]).
#pragma once

#include "server/wire.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace vibe::server {

enum class Cls : uint8_t { View = 0,      // somebody or a car of the NPC world (npc::View; id = its number)
                           Light = 1,     // a junction's traffic lights (id = the junction)
                           Gate = 2,      // a gate's boom (id = the barrier)
                           Shark = 3,
                           Flare = 4,     // a flare on the road at a scene the police hold
                           Door = 5,      // a door (npc/door.h; id = its number in server::World::doors)
                           Count = 6 };
constexpr int kSlowMax = 16;
constexpr int kIdMax = 4096;              // ids within a class (a key on the wire: class in 4 bits, id in 12)
inline uint16_t key_of(Cls c, uint32_t id) { return uint16_t((uint32_t(c) << 12) | (id & 0xFFFu)); }
inline Cls cls_of(uint16_t key) { return Cls(key >> 12); }
inline uint16_t id_of(uint16_t key) { return uint16_t(key & 0xFFFu); }

struct Ent {
    uint16_t  id = 0;
    Cls       cls = Cls::View;
    uint8_t   sub = 0;                    // the class's own kind, for the rules (View: 0 somebody, 1 a car; Door: 1 a hangar's leaf)
    glm::vec3 at{0.0f};                   // where it counts as being (relevance); not sent
    bool      has_dyn = true;             // false: no place of its own on the wire (somebody in a car: the car's)
    bool      rolls = false;              // moves along its heading (a car, a shark): the client curves its way
    glm::vec3 pos{0.0f};
    float     yaw = 0.0f, speed = 0.0f;
    uint8_t   dyn[2] = { 0, 0 };
    uint8_t   slow[kSlowMax] = {};
    uint8_t   slow_n = 0;
    uint8_t   slow_tick = 0;              // goes with the slow part but is no change of it (an act's time so far)
    uint32_t  cut_ms = 0;                 // the server's time of its last change that is no movement
};

// How far a class is told, and how often. Distances in metres, intervals in milliseconds.
struct Rule { float near_r, mid_r, far_r; uint16_t near_ms, mid_ms, far_ms; float weight; };
const Rule& rule(Cls c, uint8_t sub);
constexpr float kHyst = 1.12f;
// 0 near, 1 mid, 2 far, 3 not told. `prev`: the band it was in (3: none).
int band_of(const Rule& r, float dist, int prev);
inline uint16_t interval_ms(const Rule& r, int band) { return band <= 0 ? r.near_ms : band == 1 ? r.mid_ms : r.far_ms; }

constexpr size_t   kBudget = 1200;        // bytes a packet (under one datagram; ten packets a second at most)
constexpr uint32_t kResendMs = 300;       // something sent and not acknowledged is sent again after this
constexpr uint32_t kDelayMs = 250;        // a client shows the world this far in the past
constexpr size_t   kDynBytes = 15;        // the dynamic part on the wire
constexpr size_t   kAckBytes = 6;

// ---------------------------------------------------------------------------------------------
// THE SERVER'S SIDE, one per client.
class ClientRep {
   public:
    struct Stats {
        uint32_t relevant = 0, band[3] = { 0, 0, 0 };   // entities this client is told about, per band
        uint32_t known = 0;                             // ... that it has acknowledged
        uint32_t sent = 0, waiting = 0, removed = 0;    // in the last packet: entities in it, due but left out (the budget), told to forget
        uint64_t bytes = 0, packets = 0, ents = 0;      // since the start
    };
    ClientRep();
    // One packet for this client: `ents` is the whole world, `eye` where the client is, `t_ms` the server's
    // time the entities are as of, `now_ms` the server's time now. False: nothing to tell (out is empty).
    bool build(const std::vector<Ent>& ents, glm::vec3 eye, uint32_t t_ms, double now_ms, std::vector<uint8_t>& out, size_t budget = kBudget);
    // The client's acknowledgement (Replica::receive wrote it). False: damaged.
    bool ack(const uint8_t* data, size_t n);
    const Stats& stats() const { return stats_; }

   private:
    struct Rec {
        uint8_t  band = 3;
        uint8_t  gen = 0;                            // counts each time it is told anew: an old packet's acknowledgement says nothing of it
        bool     known = false;
        uint32_t epoch = 0;
        uint32_t dyn_ack = 0, slow_ack = 0;          // what the client has (hashes; 0: nothing)
        uint32_t dyn_sent = 0, slow_sent = 0;        // what was last sent
        double   dyn_ms = -1e12, slow_ms = -1e12;    // ... and when
        uint32_t stamp = 0;                          // the world's time of the dynamic part last sent
    };
    struct Item { uint16_t key; uint8_t what, gen; uint32_t dyn, slow; };
    struct Sent { uint16_t seq = 0; bool live = false; std::vector<Item> items; std::vector<uint16_t> removed; };
    void acked(uint16_t seq);
    std::vector<Rec> rec_;
    std::vector<uint16_t> active_, removes_;
    Sent     ring_[64];
    uint16_t seq_ = 0;
    uint32_t epoch_ = 0;
    Stats    stats_{};
};

// ---------------------------------------------------------------------------------------------
// THE CLIENT'S SIDE.
struct Shown {
    uint16_t  id = 0;
    Cls       cls = Cls::View;
    bool      has_dyn = false;
    glm::vec3 pos{0.0f};
    float     yaw = 0.0f, speed = 0.0f;
    uint8_t   dyn[2] = { 0, 0 };
    uint8_t   slow[kSlowMax] = {};
    uint8_t   slow_n = 0, slow_tick = 0;
    float     slow_age = 0.0f;            // seconds since the slow part was told as it is (its tick: before that)
    uint8_t   band = 0;
};

class Replica {
   public:
    Replica();
    void clear();
    // A packet of ClientRep::build. `ack_out`: what to send back to the server. False: damaged (nothing taken).
    bool receive(const uint8_t* data, size_t n, std::vector<uint8_t>& ack_out);
    // Once a frame, with the server's time now: each entity's own delay follows the band it is told in (an
    // entity told once a second is shown a second in the past, so that it too moves between two states; the
    // delay changes slowly - a tenth of the time that passes - so nothing jumps when a band changes).
    void advance(double now_ms);
    // Every entity of a class as it is shown at the server's time `now_ms` (each its own delay in the past).
    void sample(double now_ms, Cls cls, std::vector<Shown>& out) const;
    size_t known() const { return live_.size(); }
    uint32_t packets() const { return packets_; }
    double newest_ms() const { return newest_; }      // the stamp of the newest packet taken in

   private:
    // (states kept per entity: a car that came from the far band - shown 1.15 s in the past - into the middle
    //  one is told every 0.3 s while its delay shrinks: five states lie between what is shown and the newest;
    //  with four kept it stood at the oldest and jumped with every arrival - seen with two instances, round 2)
    static constexpr int kSnaps = 8;
    struct Snap { double t = 0.0; glm::vec3 pos{0.0f}; float yaw = 0.0f, speed = 0.0f; uint8_t dyn[2] = { 0, 0 }; uint8_t band = 0; bool cut = false, rolls = false; };
    struct Slow { uint8_t b[kSlowMax] = {}; uint8_t n = 0, tick = 0; double t = 0.0; bool have = false; };
    struct E {
        bool live = false;
        Snap s[kSnaps]; int n = 0;        // oldest first
        Slow cur, prev;
        uint8_t band = 0, sub = 0;
        double delay = 0.0;               // ms in the past it is shown at
    };
    std::vector<E> e_;
    std::vector<uint16_t> live_;
    uint16_t last_seq_ = 0;
    uint32_t mask_ = 0;
    bool     any_ = false;
    uint32_t packets_ = 0;
    double   newest_ = 0.0, last_now_ = -1.0;
};

}  // namespace vibe::server
