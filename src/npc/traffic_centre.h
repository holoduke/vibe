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
    int   n_green = 0, n_siren = 0, n_box = 0, n_long = 0;      // since the last report: greens given, measures taken
    const char* why = "start";
};

class TrafficCentre {
   public:
    static constexpr float kMinGreen = 6.0f, kMaxGreen = 50.0f, kAmber = 3.0f, kAllRed = 2.0f, kBoxWait = 15.0f, kGap = 2.5f;
    int  add(TcJunction j) { j_.push_back(std::move(j)); return int(j_.size()) - 1; }
    void tick(float dt, const VehicleSpace& V);
    // 0 green, 1 amber, 2 red
    int  light(int j, int approach) const;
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
