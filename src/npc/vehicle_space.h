#pragma once
// ONE SPACE FOR EVERY VEHICLE (2026-12-01, the owner: "Ambulances can drive through cars. Let other cars
// move out of the way. And no ghosting. Never.").
//
// Several systems move vehicles: the world's traffic and its station cars and buses (npc.cpp), the
// commuters (commute.cpp), the ambulances (medic.cpp), the quarry's lorries (quarry.cpp), and the players
// drive physical cars (the engine). Each kept to its own and passed through the others. Now every one of
// them registers its vehicles here - an outline on the ground (a box: middle, heading, half length and
// width, height, velocity) under a key that names the system and the vehicle - and every one asks the
// same space three things:
//
//   THE GUARD  (may_move) before a vehicle is moved: would the new outline overlap anything it does not
//              overlap now, or go deeper into something it does? Then it does not move (it stands, speed
//              0). That is the rule itself - nothing passes through anything - whatever a system's own
//              driving thinks; the driving below is there so that the guard is seldom what stops a car.
//   THE LOOK   (sweep) along its own way ahead: the first place where its outline would touch another
//              (a moving one swept along its velocity over `horizon` seconds): the gap it follows at
//              (follow_speed), and whether a strip beside its lane is free to pass in.
//   SIRENS     (siren_for) an emergency vehicle with its siren on behind a vehicle on its way, or coming
//              toward it: the vehicle makes way (to the right-hand shoulder, slowly or stopped) until it
//              has passed; the ambulance goes past down the middle or in the other lane when that strip is
//              free, never through anything.
//
// It also knows where the players are and look (seen): a vehicle that cannot go on for a long time may
// only be taken away or put further on where no player can see it - never visibly.
//
// Heights: two outlines more than kVsHeight apart in y never touch (a bridge over a road).
// Nothing here knows any system's rules: tests/test_vehicle_space.cpp.
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

namespace vibe::npc {

enum class VSys : uint8_t { None = 0, Traffic = 1, Commute = 2, Medic = 3, Quarry = 4, Player = 5, Walker = 6, People = 7, Hazard = 8, Aircraft = 9, Works = 10 };      // (Works: the road works' vehicles under 1000, their cones from 1000 - npc/works.h)
//      // (Walker: the players on foot; People: the NPC systems' people on foot; Hazard: a hole in the road - npc/hazard.h; Aircraft: on the ground - npc/taxi.h's under 100, the game's own and the players' from 100)
constexpr uint8_t kVsSiren = 1;      // an emergency vehicle with its siren on: the others make way
constexpr uint8_t kVsPhysical = 2;   // a player's car (the physics moves it, never the guard)
constexpr uint8_t kVsParked = 4;     // stands (nobody at the wheel, or parked)
constexpr uint8_t kVsPerson = 8;     // somebody on foot (a player, an NPC): not a vehicle, but nothing drives into him
constexpr float   kVsHeight = 3.0f;
constexpr float   kVsMaxHalf = 7.0f; // no outline longer than 2 x this (a bus is 12 m)
// A car's outline in the space is its body: car_kinds.h's half sizes are the traffic's margins (never under 2.35 x
// 1.02 - "the traffic's margins were tuned on it"), a little more than the models. With them, cars nosing into the
// tower's car park between two parked ones touched them (bays 2.5 m apart) and the guard stopped them.
constexpr float   kVsBodyL = 0.97f, kVsBodyW = 0.92f;

constexpr uint32_t vs_key(VSys s, uint32_t i) { return (uint32_t(s) << 24) | (i & 0xFFFFFFu); }
inline VSys vs_sys(uint32_t key) { return VSys(key >> 24); }
inline uint32_t vs_index(uint32_t key) { return key & 0xFFFFFFu; }

struct VBox {
    glm::vec2 c{0.0f};         // the middle on the ground (x, z)
    float     y = 0.0f;        // the height of the ground under it
    float     yaw = 0.0f;      // as a View's: forward (sin yaw, -cos yaw)
    float     hl = 2.35f, hw = 1.02f;
    glm::vec2 vel{0.0f};       // m/s (x, z)
    uint32_t  key = 0;
    uint8_t   flags = 0;
    uint32_t  owner = 0;       // somebody on foot: the vehicle he belongs to (his car, its crew's ambulance, the bus he boards) -
                               // he may be at its door, in its outline: neither the guard nor the check counts that pair
    glm::vec2 fwd() const;
    glm::vec2 right() const;   // (cos yaw, sin yaw)
};
VBox vs_box(uint32_t key, glm::vec3 pos, float yaw, float hl, float hw, float speed = 0.0f, uint8_t flags = 0);

// How far apart two outlines are on the ground (separating axes; < 0: how deep in each other along the
// shallowest axis). More than kVsHeight apart in height: 1e9.
float vs_gap(const VBox& a, const VBox& b);
inline bool vs_overlap(const VBox& a, const VBox& b, float margin = 0.0f) { return vs_gap(a, b) < margin; }

// The speed a vehicle may drive `gap` metres (bumper to bumper) behind something moving `v_lead` m/s its
// way: never faster than it can still stop in (`decel` m/s2, `stand_off` m short), and near, closing on
// the time gap `time_gap` (s). (The rule the traffic and the commuters follow: npc.cpp, commute.cpp.)
float follow_speed(float gap, float v_lead, float time_gap, float decel = 2.4f, float stand_off = 2.0f);

class VehicleSpace {
public:
    // ---- registering (each system for its own vehicles, every step)
    void put(const VBox& b);
    void drop(uint32_t key);
    void drop_system(VSys s);
    const VBox* get(uint32_t key) const;
    size_t size() const { return live_n_; }
    void clear();

    // ---- the players: where they are and which way they look (x, z unit; zero: all round)
    void set_eyes(const std::vector<glm::vec3>& at, const std::vector<glm::vec2>& dirs);
    // A player could see p: within r and right beside it (14 m) or looking its way (75 degrees).
    bool seen(glm::vec3 p, float r) const;

    // ---- THE GUARD: may `to` (its key's vehicle, at its new place) be there? `blocker`: what is in the way.
    // `skip`: what it may overlap (a works crew's own cones, its filled hole, the wreck on its winch) - passed in, so that
    // whatever ELSE overlaps is still found (an exemption checked on the returned blocker let a works vehicle into a
    // car whenever the exempt box was met first: 2026-12-05 review).
    bool may_move(const VBox& to, uint32_t* blocker = nullptr, const std::function<bool(const VBox&)>& skip = nullptr) const;
    // Is that outline free of everything (a vehicle put somewhere: spawned, parked, put further on)?
    bool free(const VBox& b, float margin = 0.3f) const;
    // How long the guard has kept each vehicle from moving (a system notes it each step: blocked or not).
    void  note_blocked(uint32_t key, bool blocked, float dt);
    float blocked_for(uint32_t key) const;

    // ---- THE LOOK along a way. `at(d, c, yaw)`: where the vehicle's middle is d metres on and which way it
    // faces (false: past the way's end - the look stops there). Sampled every `step` m from `from` up to
    // `range`; the outline is `self` (its half sizes; its key is never met). `horizon` > 0: others that
    // move are swept along their velocity over so many seconds. `skip`: whom not to see (null: nobody).
    struct Hit { float d = 1e9f; float v_along = 0.0f; uint32_t key = 0; uint8_t flags = 0; bool hit = false; };
    Hit sweep(const VBox& self, const std::function<bool(float, glm::vec2&, float&)>& at, float range, float step = 1.5f,
              float horizon = 0.0f, const std::function<bool(const VBox&)>& skip = nullptr, float from = 0.0f) const;

    // ---- SIRENS: the nearest emergency vehicle with its siren on that `me` should make way for - behind it
    // and going its way (on its line: within `lat` metres of its heading line), or ahead and coming toward
    // it - within `range`. Its distance, centre to centre, and (if asked) whether it comes from behind.
    // < 0: none.
    float siren_for(const VBox& me, float range = 120.0f, float lat = 6.0f, bool* behind = nullptr, float* siren_speed = nullptr) const;
    // Any siren within r of p (a vehicle about to pull out at a junction holds).
    bool siren_near(glm::vec2 p, float r, uint32_t self = 0) const;
    // IN A SIREN'S WAY: an emergency vehicle marks what its look along its way met (mark_in_way); that vehicle
    // does not hold for the siren (at a junction it would hold in its way for good) but clears out. The marks
    // are made anew each step of the ambulances (clear_marks: npc/medic.cpp).
    void mark_in_way(uint32_t key) { in_way_.insert(key); }
    bool in_way(uint32_t key) const { return in_way_.count(key) != 0; }
    void clear_marks() { in_way_.clear(); }
    // STEP ASIDE: somebody on foot the guard kept a vehicle from touching is asked to step off its way (the guard
    // notes it: may_move). Each system takes the asks for its own people (keys from vs_key(People, lo) to below hi):
    // (the person's key, the vehicle's key).
    void take_asides(uint32_t lo, uint32_t hi, std::vector<std::pair<uint32_t, uint32_t>>& out);

    // STRUCK (2026-12-03, the owner: "make it possible to hit people with a car. use proper physics"; npc/hit_physics.h).
    // The guard stops a vehicle dead in front of somebody on foot - right for a car that creeps, wrong for one that
    // could not have stopped: with its driver on the brake over the gap that is left (8 m/s2), is it still faster than
    // a knock (2.5 m/s) when it reaches him? Then it STRIKES him: may_move notes it (who, by what, how fast, where)
    // and - somebody of the NPC systems - no longer counts him: he is a body now (the game makes the ragdoll and takes
    // him out of his world; until then he is not put in the space again). A player on foot is struck once and still
    // stops the vehicle. Off until set_strikes(true) (the game's; tests of the guard alone keep the old rule).
    // Who can be struck: the players and the people with keys under `people_limit` (the paramedics above it are not).
    struct Strike { uint32_t person = 0, vehicle = 0; glm::vec2 at{0.0f}; float y = 0.0f; glm::vec2 vel{0.0f}; float closing = 0.0f; };
    void set_strikes(bool on, uint32_t people_limit = 200000u) { strikes_on_ = on; strike_limit_ = people_limit; }
    void take_strikes(std::vector<Strike>& out) { out.swap(strikes_); strikes_.clear(); }
    // (every strike once more, for whoever keeps count of WHO struck - security_world.cpp, VIBE_LOG_PLAN; kept to 64)
    void take_strike_notes(std::vector<Strike>& out) { out.swap(notes_); notes_.clear(); }
    void unstrike(uint32_t person);             // he stands again (he could not be made a body), or enough time has passed (a player)
    bool struck(uint32_t person) const { return struck_.count(person) != 0; }

    // ---- CLOSED LANES (round 5): the one list every vehicle system reads. A system that found a lane closed (no way
    // round what stands there, for several vehicles, nobody got round: npc/commute.cpp note_block, npc/npc.cpp Closed)
    // puts the place and the way the closed lane runs; it takes its own away again. Whoever drives (commuters,
    // traffic, buses, lorries, police not on a call) asks whether one is on its way: on_way.
    struct Closure { glm::vec2 p{0.0f}, d{0.0f}; uint8_t by = 0; };
    void close_lane(glm::vec2 p, glm::vec2 d, uint8_t by) { for (const Closure& c : closures_) if (c.by == by && glm::distance(c.p, p) < 5.0f && glm::dot(c.d, d) > 0.5f) return; closures_.push_back({ p, d, by }); event({ true, p, d, by }); }
    void open_lane(glm::vec2 p, glm::vec2 d, uint8_t by) { for (size_t i = closures_.size(); i-- > 0;) if (closures_[i].by == by && glm::distance(closures_[i].p, p) < 5.0f && glm::dot(closures_[i].d, d) > 0.5f) { event({ false, closures_[i].p, closures_[i].d, by }); closures_.erase(closures_.begin() + long(i)); } }
    void open_lanes(uint8_t by) { for (size_t i = closures_.size(); i-- > 0;) if (closures_[i].by == by) { event({ false, closures_[i].p, closures_[i].d, by }); closures_.erase(closures_.begin() + long(i)); } }
    // THE ROAD'S EVENTS (2026-12-04): every lane closed and every lane open again, once each, in the order it happened -
    // for whoever acts on it (the engine's log now; a repair team that is sent out, a coarse traffic model far away
    // later). take_road_events empties the list (the last 64 are kept until then).
    struct RoadEvent { bool closed = false; glm::vec2 p{0.0f}, d{0.0f}; uint8_t by = 0; };
    void take_road_events(std::vector<RoadEvent>& out) { out.clear(); out.swap(events_); }
    // THE ROAD IS MADE GOOD at p (what stood there is gone: towed, filled in): every lane closed within r of it is
    // open again at once, whoever closed it. How many. (Each system drops its own note of the place when it next
    // looks and finds the thing gone - this is so that nobody has to wait for that look.)
    int road_repaired(glm::vec2 p, float r) { int n = 0; for (size_t i = closures_.size(); i-- > 0;) if (glm::distance(closures_[i].p, p) < r) { event({ false, closures_[i].p, closures_[i].d, closures_[i].by }); closures_.erase(closures_.begin() + long(i)); ++n; } return n; }
    const std::vector<Closure>& closures() const { return closures_; }
    // THE PASSAGES AT BLOCKAGES (npc/traffic_centre.h TcPassages; the planner's one instance, given here by
    // Manoeuvre::set_space) - for a system that has the space and not the planner (the quarry's lorries). Null: none.
    void set_passages(class TcPassages* p) { passages_ = p; }
    class TcPassages* passages() const { return passages_; }
    // (is a closed place at `q`, for one who drives `d` there? within `r` of it, the lane's way its own)
    bool closed_at(glm::vec2 q, glm::vec2 d, float r = 6.0f) const { for (const Closure& c : closures_) if (glm::distance(c.p, q) < r && glm::dot(c.d, d) > 0.5f) return true; return false; }

    // ---- checks: every pair of vehicles (not people) whose outlines overlap deeper than `depth`.
    int overlaps(std::vector<std::pair<uint32_t, uint32_t>>* out = nullptr, float depth = 0.05f) const;
    static std::string name(uint32_t key);      // "traffic 12", "ambulance 3", ...

    // All whose middle lies within r of p.
    void around(glm::vec2 p, float r, std::vector<const VBox*>& out) const;

private:
    static int64_t cell(glm::vec2 p);
    void unlink(int slot);
    void link(int slot);
    std::vector<VBox> box_;
    std::vector<int64_t> cell_;
    std::vector<uint8_t> live_;
    std::vector<int> free_;
    size_t live_n_ = 0;
    std::unordered_map<uint32_t, int> slot_;
    std::unordered_map<int64_t, std::vector<int>> grid_;
    std::unordered_map<uint32_t, float> blocked_;
    std::unordered_set<uint32_t> in_way_;
    mutable std::unordered_map<uint32_t, uint32_t> asides_;      // (person -> the vehicle he is in the way of)
    mutable std::vector<Strike> strikes_, notes_;
    mutable std::unordered_set<uint32_t> struck_;
    bool strikes_on_ = false; uint32_t strike_limit_ = 200000u;
    std::vector<Closure> closures_;
    std::vector<RoadEvent> events_;
    class TcPassages* passages_ = nullptr;
    void event(const RoadEvent& e) { if (events_.size() >= 64) events_.erase(events_.begin()); events_.push_back(e); }
    std::vector<glm::vec3> eyes_;
    std::vector<glm::vec2> eye_dirs_;
};

}  // namespace vibe::npc
