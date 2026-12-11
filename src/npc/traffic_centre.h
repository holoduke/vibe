// THE TRAFFIC CENTRE (2026-12-02, the owner: "some kind of traffic intelligence centre, responsible for all
// traffic in our land. It controls traffic lights in a smart way, knows the traffic and takes measures").
//
// One place that watches the road and runs every traffic light. It knows the traffic from the one space of
// all vehicles (vehicle_space.h: commuters, traffic, lorries, ambulances, players' cars - whoever drives), so
// it needs nothing from the systems themselves and a new kind of vehicle is seen the day it is put there.
//
//   WHAT IT MEASURES   per approach of a junction (the lane up to its stop line): how many stand in the queue,
//                      whether anybody is coming, a siren, how many went through and how long they waited;
//                      and the junction's box: who is still in the middle.
//   HOW IT DECIDES     each junction has phases (streams that may go together). A green lasts at least
//                      kMinGreen, and as long as it is used: it ends when the stream has run empty (nobody
//                      near for kGap s) or at its longest - set from the queue it started with - but only when
//                      another stream waits. Nobody waiting anywhere: the main stream (phase 0) rests on green.
//   ITS MEASURES       - the box is cleared before the next green: all red until nobody is in the middle
//                        (a car caught there when the lights changed is not driven into; kBoxWait at most);
//                      - a siren coming: its stream gets green at once and keeps it till the vehicle is through;
//                      - a long queue gets a longer green (up to kMaxGreen), a short one a short green.
//   WHAT IT SAYS       report(): a line per junction - lights, queues, through-put, the mean wait, the measures
//                      taken (the engine logs it: VIBE_LOG_TRAFFIC=1).
// It only DECIDES; the lights' models, and the bar that holds vehicles at a red light, are the engine's
// (engine/vk_engine/signals.cpp). No engine types here: tests/test_traffic_centre.cpp drives it bare.
#pragma once
#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace vibe::npc {

class VehicleSpace;

struct TcApproach {
    std::string name;
    glm::vec2 stop{0.0f};      // the lane's middle at the stop line
    glm::vec2 dir{0.0f, 1.0f}; // the way its traffic drives
    int       phase = 0;       // the phase that gives it green
    uint32_t  also = 0;        // ... and the other phases it has green in (a bit a phase; 2026-12-10: the main road's both ways go together in
                               // phase 0, and the way whose turn into the side road crosses the oncoming lane goes ALONE in `turn` -
                               // the protected turn)
    int       turn = -1;       // the phase that is called for it when its queue STANDS at a green light (somebody at its head waits to
                               // turn across the oncoming traffic and holds the lane): -1 none
    float     half = 2.2f;     // its lane's half width at the line (a lane and a slip lane beside it: both)
    // KEEP THE BOX CLEAR (2026-12-10; the zebras' rule, npc/crossing.h, at a junction): with `keep_clear` its traffic is
    // held at the line - its green or not - while the lane straight on beyond the middle is full (a vehicle stands
    // there with less than a car's length behind it before the box's edge) and its first car can still stop.
    bool      keep_clear = false;
    bool      kc = false;      // (measured) held for that now: the light's bar goes down at green
    float     blocked = 0.0f;  // (measured) seconds its queue has stood at green
    // measured (tick)
    int   queued = 0;          // stand or crawl before the line
    bool  present = false;     // somebody close to the line, or coming
    bool  siren = false;
    int   passed = 0;          // through since the last report
    float delay = 0.0f;        // vehicle-seconds stood since the last report
    std::vector<uint32_t> near_;
};
struct TcJunction {
    std::string name;
    glm::vec2 centre{0.0f};
    float     box_r = 10.0f;   // the middle: nobody in it before the next green
    int       n_phase = 2;
    std::vector<TcApproach> app;
    // state
    int   phase = 0, next = 0;
    int   stage = 0;           // 0 green, 1 amber, 2 all red
    float t = 0.0f, gap = 0.0f, max_green = 20.0f;
    int   box = 0;             // vehicles in the middle
    float box_stand = 0.0f;    // seconds somebody has stood in the middle at green
    int   walkers = 0;         // people on the junction's zebras (npc/crossing.h tells it: TrafficCentre::ped) - the all-red waits for them
    bool  ped_wait = false;    // ... and somebody waits at one for the walkers' green
    uint32_t ped_call = 0;     // ... the phases they call (a bit a phase: a zebra over a side road calls phase 0, one over the main road a side road's)
    glm::vec2 box_dir{0.0f};   // (measured) the way the vehicle that stands in the middle faces (its turn's phase is called: tick)
    std::vector<float> waited; // (measured) seconds each phase has had somebody waiting for it without green (TrafficCentre::kAge)
    int   n_green = 0, n_siren = 0, n_box = 0, n_long = 0;      // since the last report: greens given, measures taken
    const char* why = "start";
};

// THE PASSAGE AT A BLOCKAGE (2026-12-03, round 6; traced with VIBE_DUMP_PLAN: at a crater the one strip beside the
// hole was entered from both ends at once - two cars nose to nose in it, both gave their plans up, and every search
// of the queues behind them ran out of nodes against the car that stood in the strip. 42 of 74 searches failed.)
// A small contraflow controller per place where something stands for good and vehicles drive round it over the
// other side's ground. ONE direction holds the passage: its vehicles are let in one after the other (ask), each
// keeps its place in it while it drives its way round (hold, every step); the other direction waits where it
// stands. The turn ends when kRun vehicles went in or kTurn seconds passed AND the other side waits - then nobody
// new is let in, and when the last one is out (its hold not renewed for kOut seconds; one that was let in and has not set out yet - its way is being searched - keeps its place kAsked seconds) the other direction has it.
// Nobody waits on the other side: the direction keeps it. Any system: the vehicle's key and the way it drives.
// It only decides who may set out; the ways are the planner's (npc/manoeuvre.h), which carries the one instance.
// Does a thing whose middle lies `off` metres right of the road's centre line (as the asker drives) and is `hw` wide
// each way take more than 1.5 m of the asker's lane AND of the other one (lanes 3.8 m)?
inline bool tc_both(float off, float hw) {
    const float lo = off - hw, hi = off + hw;
    const float mine = std::min(hi, 3.8f) - std::max(lo, 0.0f), other = std::min(hi, 0.0f) - std::max(lo, -3.8f);
    return mine > 1.5f && other > 1.5f;
}

class TcPassages {
   public:
    // (kRun 8, was 5 until 2026-12-04: cars now follow one another through without a stop - a file of eight is through
    //  in the time five took one by one)
    static constexpr int   kRun = 8;
    static constexpr float kTurn = 40.0f, kOut = 2.5f, kAsked = 6.0f, kWaits = 5.0f, kMoveUp = 12.0f, kNear = 30.0f;
    // May this vehicle set out round what stands at `p` now? Asked by the head of each queue as long as it stands
    // there (that is how the other side is known to wait).
    // `both`: what stands there takes ground of BOTH directions' lanes (tc_both). A thing in one lane only is no
    // passage: the other direction drives by in its own lane, and whoever goes round it over that lane sets out in
    // a gap as ever - nobody is held (traced in a test: a hole 0.3 m into the other lane made a contraflow of a
    // ring road, and the ring stood).
    bool ask(glm::vec2 p, glm::vec2 dir, uint32_t key, bool both = true) {
        Place& P = at(p, dir);
        const int d = glm::dot(dir, P.ax) >= 0.0f ? 0 : 1;
        P.wait[d] = 0.0f; P.idle = 0.0f;
        if (both) P.both = true;
        if (!P.both) return true;
        if (P.holder < 0) { P.holder = d; P.held = 0.0f; P.run = 0; ++switches_; note(P, "first come"); }
        const bool closing = P.wait[1 - d] < kWaits && (P.run >= kRun || P.held > kTurn);
        In* mine = nullptr;
        for (In& i : P.in) if (i.key == key) mine = &i;
        if (P.holder != d || (closing && !(mine && mine->driving))) {
            if (mine && !mine->driving) P.in.erase(P.in.begin() + (mine - P.in.data()));
            ++refused_;
            return false;
        }
        if (mine) mine->age = 0.0f; else { P.in.push_back({ key, 0.0f, false }); ++P.run; ++granted_; ++P.let; }
        return true;
    }
    // (the direction that holds it is given kMoveUp seconds without anybody asking before the other side gets it: the
    //  next car of the queue has to move up to the hole first - seen in the game: one car a turn, a car every 100 s)
    // It was let in and found NO way: its direction gives the turn up at once (the other side may have one) -
    // instead of holding the passage for the rest of its turn.
    void yield(uint32_t key) {
        for (Place& P : places_) for (size_t i = P.in.size(); i-- > 0;) if (P.in[i].key == key && !P.in[i].driving) { P.in.erase(P.in.begin() + long(i)); P.run = kRun; P.held = kTurn + 1.0f; }
    }
    // It drives its way round now: every step, until it is back in its lane.
    void hold(uint32_t key) { for (Place& P : places_) for (In& i : P.in) if (i.key == key) { i.age = 0.0f; i.driving = true; } }
    void tick(float dt) {
        for (size_t k = places_.size(); k-- > 0;) {
            Place& P = places_[k];
            P.held += dt; P.idle += dt; P.wait[0] += dt; P.wait[1] += dt;
            for (size_t i = P.in.size(); i-- > 0;) { P.in[i].age += dt; if (P.in[i].age > (P.in[i].driving ? kOut : kAsked)) { if (P.in[i].driving) { ++P.through; ++through_; } P.in.erase(P.in.begin() + long(i)); } }
            if (P.in.empty() && P.holder >= 0 && P.wait[1 - P.holder] < kWaits && (P.wait[P.holder] >= kMoveUp || P.run >= kRun || P.held > kTurn)) {
                const char* why = P.wait[P.holder] >= kMoveUp ? "nobody of its side came" : P.run >= kRun ? "its file is through" : "its time is up";
                P.holder = 1 - P.holder; note(P, why); P.held = 0.0f; P.run = 0; P.let = 0; P.through = 0; ++switches_;
            }
            if (P.idle > 120.0f) places_.erase(places_.begin() + long(k));
        }
    }
    int places() const { return int(places_.size()); }
    // Is there a passage at p that is a contraflow (the thing takes both directions' lanes)?
    bool contraflow(glm::vec2 p) const { for (const Place& P : places_) if (glm::distance(P.p, p) < kNear) return P.both; return false; }
    // ... and how it stands, in words (the queue's log line)
    std::string state(glm::vec2 p) const {
        for (const Place& P : places_) if (glm::distance(P.p, p) < kNear) {
            if (!P.both) return "no contraflow";
            int drv = 0; for (const In& i : P.in) if (i.driving) ++drv;
            return "side " + std::to_string(P.holder) + " has it for " + std::to_string(int(P.held)) + " s, " + std::to_string(P.in.size()) + " let in (" + std::to_string(drv) + " driving), file " + std::to_string(P.run) + ", last asked " + std::to_string(int(std::min(P.wait[0], 999.0f))) + " / " + std::to_string(int(std::min(P.wait[1], 999.0f))) + " s ago";
        }
        return "no passage";
    }
    int side(glm::vec2 p, glm::vec2 dir) const { for (const Place& P : places_) if (glm::distance(P.p, p) < kNear) return glm::dot(dir, P.ax) >= 0.0f ? 0 : 1; return -1; }
    int inside(glm::vec2 p) const { for (const Place& P : places_) if (glm::distance(P.p, p) < kNear) return int(P.in.size()); return 0; }
    int holder(glm::vec2 p) const { for (const Place& P : places_) if (glm::distance(P.p, p) < kNear) return P.holder; return -1; }
    int granted() const { return granted_; }
    int refused() const { return refused_; }
    int switches() const { return switches_; }
    int through() const { return through_; }         // vehicles that drove their way round to its end, everywhere
    // THE PASSAGE'S OWN LOG (VIBE_LOG_PLAN; Manoeuvre::tick takes it): every change of direction - who has it now, why
    // the other gave it up, how many it had let in and how many of those got through, in how long.
    void set_log(bool on) { log_on_ = on; }
    std::string take_log() { std::string s; s.swap(log_); return s; }

   private:
    struct In { uint32_t key; float age; bool driving; };
    struct Place { bool both = false; glm::vec2 p{0.0f}, ax{0.0f, 1.0f}; int holder = -1, run = 0; float held = 0.0f, idle = 0.0f, wait[2] = { 1e9f, 1e9f }; std::vector<In> in; int let = 0, through = 0; };
    void note(const Place& P, const char* why) {
        if (!log_on_) return;
        const glm::vec2 d = P.holder == 0 ? P.ax : -P.ax;
        log_ += "[passage] at (" + std::to_string(int(P.p.x)) + ", " + std::to_string(int(P.p.y)) + "): the direction (" + std::to_string(int(std::round(d.x * 10.0f))) + ", " + std::to_string(int(std::round(d.y * 10.0f))) + ")/10 has it now - " + why + "; the other side let " + std::to_string(P.let) + " in and " + std::to_string(P.through) + " got through in " + std::to_string(int(P.held)) + " s\n";
    }
    bool log_on_ = false; std::string log_; int through_ = 0;
    Place& at(glm::vec2 p, glm::vec2 dir) {
        for (Place& P : places_) if (glm::distance(P.p, p) < kNear) return P;
        Place P; P.p = p; P.ax = dir; places_.push_back(P);
        return places_.back();
    }
    std::vector<Place> places_;
    int granted_ = 0, refused_ = 0, switches_ = 0;
};

class TrafficCentre {
   public:
    static constexpr float kMinGreen = 6.0f, kMaxGreen = 50.0f, kAmber = 3.0f, kAllRed = 2.0f, kBoxWait = 15.0f, kGap = 2.5f, kTurnCall = 4.0f, kTurnGreen = 12.0f, kAge = 10.0f;
    static bool green_in(const TcApproach& A, int phase) { return A.phase == phase || (phase >= 0 && phase < 32 && (A.also >> phase & 1u)); }
    // The crossings' word (npc/crossing.h): how many walk on junction j's zebras now, whether somebody waits at one for
    // a green he does not have, and which phases those who wait call (a bit a phase; 1: the main road's, phase 0).
    void ped(int j, int on, bool waiting, uint32_t call = 1u) { if (j >= 0 && j < int(j_.size())) { j_[size_t(j)].walkers = on; j_[size_t(j)].ped_wait = waiting; j_[size_t(j)].ped_call = waiting ? call : 0u; } }
    int  add(TcJunction j) { j_.push_back(std::move(j)); return int(j_.size()) - 1; }
    void tick(float dt, const VehicleSpace& V);
    // 0 green, 1 amber, 2 red
    int  light(int j, int approach) const;
    // Is that approach held at its line though its light is not red (the box's exit is full: TcApproach::keep_clear)?
    bool keep_clear(int j, int approach) const {
        if (j < 0 || j >= int(j_.size()) || approach < 0 || approach >= int(j_[size_t(j)].app.size())) return false;
        return j_[size_t(j)].app[size_t(approach)].kc;
    }
    const std::vector<TcJunction>& junctions() const { return j_; }
    // A copy of another machine's centre (server/views.h show): that junction's lights as they were told.
    void set(int j, int phase, int stage) { if (j >= 0 && j < int(j_.size()) && stage >= 0 && stage <= 2) { j_[size_t(j)].phase = phase; j_[size_t(j)].stage = stage; } }
    std::string report(float seconds);      // (and starts the counts again)
    // ROADS CLOSED (2026-12-03): where something stands for good on a lane and nothing gets round it. Whoever finds
    // such a place tells the centre (the commuters: commute.cpp note_block), whoever plans a trip may ask it; the
    // place is opened again when the thing is gone. The report lists them.
    struct Closure { glm::vec2 p{0.0f}; std::string road; };
    void close_road(glm::vec2 p, const std::string& road) { for (const Closure& c : closed_) if (glm::distance(c.p, p) < 5.0f) return; closed_.push_back({ p, road }); }
    void open_road(glm::vec2 p) { for (size_t i = closed_.size(); i-- > 0;) if (glm::distance(closed_[i].p, p) < 5.0f) closed_.erase(closed_.begin() + long(i)); }
    bool road_closed(glm::vec2 p, float r) const { for (const Closure& c : closed_) if (glm::distance(c.p, p) < r) return true; return false; }
    const std::vector<Closure>& closures() const { return closed_; }

   private:
    void measure(TcJunction& J, const VehicleSpace& V, float dt);
    std::vector<TcJunction> j_;
    std::vector<Closure> closed_;
};

}  // namespace vibe::npc
