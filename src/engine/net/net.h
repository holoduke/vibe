// LAN multiplayer: discovery, automatic host election, state replication.
//
// How it works (the model of Half-Life / Source, sized for a LAN):
//  - Every instance starts as a host with nobody connected ("solo") and
//    broadcasts a small beacon on the local network twice a second.
//  - Two solo instances that see each other: the one with the LOWER random
//    id stays host, the other connects to it. A solo instance that sees a
//    host with players joins that host. When the host goes away the clients
//    fall back to solo and the same rule elects a new host.
//  - Each client simulates its own player (so its own movement is instant:
//    "client-side prediction" with nothing to correct) and sends its state
//    30 times a second, stamped with the shared session clock. The host
//    relays everyone's latest state as snapshots.
//  - Remote players are drawn ~100 ms in the past, interpolated between two
//    received states ("entity interpolation"), so motion is smooth even
//    when packets arrive unevenly or one is lost; short gaps are bridged by
//    extrapolating along the last velocity.
//  - Shots and hits are reliable events. A hit is decided on the shooter's
//    machine against what the shooter sees ("favour the shooter", the result
//    lag compensation gives).
//
// Transport: ENet (reliable + unreliable-sequenced channels over UDP).
// No Vulkan / engine types in here: see vk_engine/multiplayer.cpp for the
// game side.
#pragma once

#include "engine/net/net_state.h"

#include <glm/vec3.hpp>

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace vibe::net {

constexpr uint16_t kDiscoveryPort = 47777;
constexpr uint16_t kGamePort      = 47778;   // first choice; the next free one of 8 is taken
constexpr int      kMaxPlayers    = 8;
constexpr double   kSendInterval  = 1.0 / 30.0;

#pragma pack(push, 1)
// Shared world state: weather + clock. A client that changes it sends a
// request to the host; the host applies it and sends it to everybody (and
// again once a second, so a late joiner and any drift are brought in line).
struct WorldState {
    uint8_t request;           // 1 = a client asks the host to apply this
    uint8_t weather_on, day_night;
    int8_t  preset;            // weather type (-1 = none)
    int8_t  season;            // 0 spring .. 3 winter
    float   transition_s;      // seconds a change takes
    float   manual, time_of_day, day_len_min, change_min;
    float   tgt[9];            // weather target amounts (host -> clients)
    float   cur[9];            // weather current amounts (host -> clients)
};
#pragma pack(pop)
// (net.cpp drops a world state that is not: a NaN clock or weather amount, sent by one machine,
//  was taken by the host and passed to all - the sun and sky NaN on every screen)
inline bool world_is_sane(const WorldState& w) {
    auto fin = [](float f, float lo, float hi) { return std::isfinite(f) && f >= lo && f <= hi; };
    if (!fin(w.time_of_day, 0.0f, 24.0f) || !fin(w.transition_s, 0.0f, 1e4f) || !fin(w.manual, -1e3f, 1e3f) ||
        !fin(w.day_len_min, 0.05f, 1e5f) || !fin(w.change_min, 0.0f, 1e5f)) return false;
    if (w.season < 0 || w.season > 3 || w.preset < -1 || w.preset > 63) return false;
    for (int i = 0; i < 9; ++i) if (!fin(w.tgt[i], -10.0f, 10.0f) || !fin(w.cur[i], -10.0f, 10.0f)) return false;
    return true;
}
// WHAT A CLIENT TAKES OF THE HOST'S WORLD (2026-12-05; the owner: "stars and moon brightness not working in
// multiplayer"; docs/ARCHITECTURE.md "Multiplayer: whose settings"). The world is the host's: the weather (on,
// type, amounts, season, how long a change takes, how often it changes) and the clock - but the clock only while
// the host HAS a running one (day and night on). A host without one stands at its own fixed sun, which is not
// sent: a client that took "day and night off" from it stood at ITS fixed sun (by day, as a rule), and the moon
// and the stars - which only the running clock brings (environment.cpp, lens_fx.cpp) - never showed there,
// whatever their sliders said. Then the client keeps its own clock. The moon's brightness and phase, the stars,
// the sun's colour and strength, the clouds' and the fog's look are each machine's own settings: WorldState has
// no field for them.
// (net_state.h host_clock_taken: the rule, tested)
static_assert(sizeof(WorldState) == 1 + 2 + 1 + 1 + 5 * 4 + 18 * 4, "the host's world state is the weather and the clock, nothing of the sky's look");
struct WorldTake { bool weather = false, clock = false; };
inline WorldTake world_take(bool client, const WorldState& host) {
    WorldTake t;
    t.weather = true;
    t.clock = host_clock_taken(client, host.day_night != 0);
    return t;
}

struct RemotePlayer {
    uint32_t    id = 0;
    std::string name;
    PlayerState state{};       // interpolated to the render time (see Session::update)
    bool        fresh = false; // has at least one state and is not stale
    bool        teleported = false; // this frame's state is a jump from the last (respawn): no blending across it
    // internal
    SnapBuffer  buf;
    double last_rx = 0.0;
    double last_now_ms = 0.0;      // (the session's time at the last interpolate: SnapBuffer::present)
    double shown_ms = 0.0;         // the session time it is shown at (its shots wait for it: take_events)
};

// A car somebody else tells us about (net_state.h, "Cars").
struct RemoteCar {
    uint8_t   car = 0;                   // (the sender's number: a hint - net_state.h car_index_for)
    uint16_t  key = 0;             // the car's key (net_state.h car_key_*): one entry per key
    uint32_t  sender = 0;          // who simulates it (the last player to send a state for it)
    CarState  state{};             // at the render time
    bool      fresh = false;       // has a state
    bool      teleported = false;  // this frame's state is a jump from the last
    double    age = 0.0;           // seconds since a state for it last arrived
    double    shown_ms = 0.0;      // the session time it is shown at (diagnostics)
    bool      extrapolated = false; // ... which is past its newest state
    // internal
    CarBuffer buf;
    double    last_rx = 0.0;
    double    last_now_ms = 0.0;
};

enum class Role { Off, Solo, Connecting, Client, Host };

class Session {
public:
    Session();
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    bool start(const std::string& player_name);
    void stop();

    // Once per frame. `now` = monotonic seconds. Sends the local state at
    // kSendInterval, receives, runs discovery / election, and interpolates
    // every remote player to the current render time.
    void update(double now, const PlayerState& local);

    void send_event(Event e);                 // reliable, to everybody else; stamped with the session clock and a sequence number
    std::vector<Event> take_events();         // events whose moment the picture has reached (a shot: its shooter as shown - the present)
    // Traffic since start(): payload bytes and packets, for bandwidth figures.
    struct Stats { uint64_t tx_bytes = 0, rx_bytes = 0, tx_packets = 0, rx_packets = 0; uint32_t duplicate_events = 0, dropped_states = 0, dropped_events = 0;
                   uint64_t tx_kind[16]{};      // (bytes sent by kind of message - net.cpp kMsg...: what the traffic is made of, VIBE_LOG_NET)
    };
    const Stats& stats() const { return stats_; }
    uint32_t render_time_ms() const { return render_t_; }   // the session time remote players are shown at
    // A car this machine simulates, as it is at `now` (the same clock update() is given): sent
    // with the next update(), stamped with that moment - not with the moment it is sent.
    // The caller decides how often (30 times a second while it moves, once a second parked).
    void queue_car(const CarState& c, double now);
    const std::vector<RemoteCar>& cars() const { return cars_; }
    void send_world(const WorldState& w);     // host: to all clients; client: request to the host
    bool take_world(WorldState& out);         // the newest world state received since the last call
    // THE SERVER MODULE'S PACKETS (src/server/replication.h; protocol 26): the people and cars that live their
    // own life, the traffic lights, the booms, the sharks. The host tells EACH client its own packet - what is
    // near that client, under a budget - unreliable; the client acknowledges what it received. The session only
    // carries the bytes. (Until protocol 25 the whole NPC world went to everybody as one block four times a
    // second - and since the commuters made that block larger than this session's largest packet it was never
    // sent at all: every machine showed a world of its own.)
    static constexpr size_t kMaxSnapshotBytes = 1400;
    void send_snapshot(uint32_t to, const uint8_t* data, size_t size);       // host: to that client
    bool take_snapshot(std::vector<uint8_t>& out);                           // client: one at a time, oldest first
    void send_snapshot_ack(const uint8_t* data, size_t size);                // client: to the host
    bool take_snapshot_ack(uint32_t& from, std::vector<uint8_t>& out);       // host: one at a time
    // THE AMBULANCES (npc/medic.h), THE QUARRY'S LORRIES (npc/quarry.h), THE AIRCRAFT THAT TAXI (npc/taxi.h): the
    // host's, each as its own bytes (serialize), unreliable (the next one replaces a lost one). `to`: that
    // client only (0: every client) - the game tells a client that is far from them less often.
    static constexpr size_t kMaxMedicBytes = 2048;
    void send_medic(const uint8_t* data, size_t size, uint32_t to = 0);
    bool take_medic(std::vector<uint8_t>& out);
    void send_quarry(const uint8_t* data, size_t size, uint32_t to = 0);
    bool take_quarry(std::vector<uint8_t>& out);
    void send_works(const uint8_t* data, size_t size, uint32_t to = 0);      // (the road works' teams: npc/works.h)
    bool take_works(std::vector<uint8_t>& out);
    void send_taxi(const uint8_t* data, size_t size, uint32_t to = 0);
    bool take_taxi(std::vector<uint8_t>& out);
    // WHAT SOMEBODY WHO JOINS LATE HAS MISSED (the craters): the host's bytes to that client, reliable.
    static constexpr size_t kMaxJoinBytes = 8192;
    void send_join_state(uint32_t to, const uint8_t* data, size_t size);
    bool take_join_state(std::vector<uint8_t>& out);
    // The session's clock now, in milliseconds (a client: the host's, as it knows it - false until it does).
    double session_ms() const;
    bool   clock_known() const;
    // A CAR'S DAMAGE (engine/car_damage.h encode): told by the machine that simulates the car, when it
    // changes and now and then (late joiners); reliable. The host passes a client's on to the others.
    static constexpr size_t kMaxCarDamageBytes = 512;
    // (protocol 37: the car is named by its key - net_state.h car_key_* - beside the bytes; the host's "who drives
    //  it" is kept by key too)
    void send_car_damage(uint16_t key, const uint8_t* data, size_t size);
    bool take_car_damage(std::vector<uint8_t>& out, uint16_t& key);          // one at a time, oldest first
    // THE AIRCRAFT PLAYERS FLY (net_state.h PlaneState): the machine that flies one sends its state (unreliable;
    // the caller decides how often); the host passes a client's on. take_plane: one received state at a time,
    // oldest first, with the machine it is about (its flyer).
    void send_plane(const PlaneState& s);
    bool take_plane(PlaneState& out, uint32_t& from);

    const std::vector<RemotePlayer>& players() const { return players_; }
    Role        role() const { return role_; }
    uint32_t    id() const { return id_; }
    const char* role_name() const;
    std::string name_of(uint32_t id) const;
    uint32_t    ping_ms() const;              // client: round trip to the host

private:
    struct Impl;
    Impl* d_ = nullptr;
    uint32_t id_ = 0;
    Role role_ = Role::Off;
    std::string name_;
    std::vector<RemotePlayer> players_;
    std::vector<RemoteCar> cars_;
    struct QueuedCar { CarState s; double t_ms; };
    std::vector<QueuedCar> car_queue_;
    void add_car(uint32_t sender, double t, const CarState& s, double now);
    EventGate gate_;
    Stats stats_{};
    uint32_t render_t_ = 0;
    uint16_t event_seq_ = 0;
    WorldState world_{};
    bool world_new_ = false;
    std::deque<std::vector<uint8_t>> snaps_in_, joins_in_;
    struct InAck { uint32_t from; std::vector<uint8_t> data; };
    std::deque<InAck> acks_in_;
    std::vector<uint8_t> medic_;
    bool medic_new_ = false;
    std::vector<uint8_t> quarry_;
    bool quarry_new_ = false;
    std::vector<uint8_t> works_;
    bool works_new_ = false;
    std::vector<uint8_t> taxi_;
    bool taxi_new_ = false;
    std::deque<std::vector<uint8_t>> car_dmg_in_;
    struct InPlane { PlaneState s; uint32_t from; };
    std::deque<InPlane> planes_in_;

    RemotePlayer& player(uint32_t id);
    void remove_player(uint32_t id);
    void add_snap(uint32_t id, uint32_t t, const PlayerState& s, double now);
    void interpolate(double session_now, double now);
    void to_solo(const char* why);
};

}  // namespace vibe::net
