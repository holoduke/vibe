// THE SECURITY CENTRE (2026-12-03, the owner: "when a hole is made by a bomb on the road ... let police come
// (make it part of central security system)").
//
// One place every incident in the land is reported to, and that sends the police. It stands beside the
// traffic centre (traffic_centre.h): that one runs the lights, this one answers what goes wrong.
//
//   AN INCIDENT       a kind (below), a place, the time, how bad (severity 0..1) and how big (radius, m).
//                     Reported through ONE function - report() - by whoever notices it: the blast code for a
//                     bomb and its crater today; shots fired, a wrecked car, somebody run over are kinds that
//                     exist and need only the call. Two reports of the same place (within kMerge of an
//                     incident still dealt with) are one incident - it takes the worse kind's severity and
//                     the bigger radius - so a bomb and the hole it leaves bring one car, not two.
//   DISPATCH          tick(): the worst incident nobody is on its way to gets the nearest unit that can go
//                     (free, or - for something worse than what it is driving to - one still on its way to
//                     a lesser call, which goes back to waiting). The order says where to stop: clear of the
//                     incident's radius (stand_off), and how long to hold the scene (by kind and severity).
//   THE UNIT'S STORY  the centre only reads what each unit says of itself each tick (free / on its way / at
//                     the scene / leaving): an incident is "on scene" when its unit says so, and closed when
//                     the unit has left again. A unit that stops answering a call it was given (taken by a
//                     player, its driver shot, lost) puts the incident back to waiting.
//   NOTHING WAITS FOR EVER   an incident nobody could be sent to for kGiveUp seconds is closed unanswered.
//
// It only DECIDES. The units are whatever the engine has that can drive there - today the two police cars
// of the traffic (npc.h World::police_units / police_send / police_release); the engine carries the orders
// out (engine/vk_engine/security_world.cpp), puts the lights on the car and the flares on the road. No
// engine types here: tests/test_security.cpp drives it bare.
#pragma once
#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace vibe::npc {

enum class IncidentKind : uint8_t {
    Explosion = 0,     // a blast (a bomb, a wreck's fuel)
    RoadCrater = 1,    // a hole in a road that traffic cannot cross
    ShotsFired = 2,    // gunfire heard near people
    CarWreck = 3,      // a car wrecked or burning on or by a road
    PersonHit = 4,     // somebody run over or struck by a car
    kCount
};
const char* incident_name(IncidentKind k);

struct Incident {
    enum State : uint8_t { Waiting = 0, Assigned = 1, OnScene = 2, Closed = 3 };
    uint32_t     id = 0;
    IncidentKind kind = IncidentKind::Explosion;
    glm::vec3    pos{0.0f};
    float        radius = 0.0f;       // how big the thing is (a crater's rim): a unit stops clear of it
    float        severity = 0.5f;     // 0..1
    double       time = 0.0;          // the centre's clock when it was reported
    State        state = Waiting;
    int          unit = -1;           // who is on it
    float        t_state = 0.0f;      // seconds in this state
    bool         answered = false;    // a unit reached it
};

// A unit as it reports itself each tick (npc.h World::PoliceUnit is the same story).
struct SecUnit {
    int       id = -1;
    glm::vec3 pos{0.0f};
    uint8_t   state = 0;       // 0 free (on patrol), 1 on its way to a call, 2 at the scene, 3 leaving it
    bool      able = true;     // can be sent at all now (it drives, somebody is at its wheel)
};

struct SecOrder {
    enum What : uint8_t { Send = 0, Release = 1 };
    What      what = Send;
    int       unit = -1;
    uint32_t  incident = 0;
    glm::vec3 pos{0.0f};
    float     hold_s = 60.0f;      // how long to hold the scene
    float     stand_off = 20.0f;   // how far short of `pos` to stop
    float     radius = 0.0f;       // how big the thing is (a crater's rim): the officer stops clear of it on foot
};

class SecurityCentre {
   public:
    static constexpr float kMerge = 60.0f;       // reports this near an incident being dealt with are that incident
    static constexpr float kGiveUp = 600.0f;     // nobody could be sent for so long: closed unanswered
    static constexpr float kKeepClosed = 90.0f;  // a closed incident stays in the list this long (the log, the HUD)
    static constexpr int   kMax = 32;            // incidents kept; a new one beyond that pushes out the least bad that waits

    // THE ONE WAY IN. Returns the incident's number (an existing one's when the report was merged into it).
    uint32_t report(IncidentKind kind, glm::vec3 pos, float severity, float radius = 0.0f);
    // What a kind asks of a unit: how long the scene is held (s).
    static float hold_seconds(IncidentKind kind, float severity);
    // Once a step: reads the units, moves each incident's story on, gives orders (appended to `out`).
    void tick(float dt, const std::vector<SecUnit>& units, std::vector<SecOrder>& out);

    // The unit could not take the order (the place is nowhere near a road it drives): the incident is closed
    // unanswered rather than ordered again every tick.
    void cannot(uint32_t incident);

    const std::vector<Incident>& incidents() const { return inc_; }
    const Incident* find(uint32_t id) const;
    int  open() const;                     // incidents not closed
    double clock() const { return clock_; }
    std::string take_log();                // what happened since the last call (a line each)
    std::string report_line() const;       // one line: how many wait / are driven to / are held

   private:
    void say(const char* fmt, ...);
    std::vector<Incident> inc_;
    uint32_t next_id_ = 1;
    double   clock_ = 0.0;
    std::string log_;
};

}  // namespace vibe::npc
