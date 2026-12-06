// THE BEACH GUESTS' CARS (2026-12-06, second pass; the owner: "guests vanish at the car park. Make them really
// leave: parked cars in Shoreside's car park belonging to beach guests, who get in and drive off ... in the
// evening, and arrive by car in the morning"). npc/beach_cars.h is the geometry, npc/beach_day.h says who shares
// which car and its hours, npc_people.cpp "THE BEACH" is the people's side. Tests: tests/test_beach.cpp, [beach].
//
// A car of the beach's guests is an agent of this world as every car (drawn, on the wire, in the vehicles' one
// space, to be taken by a player) with `b_car` set and a state of its own:
//   Home      not in the world, its people at home;
//   Coming    its hours have come and no player is within kCarSeen of where the quarter's road leaves the
//             highway: it is put there with its people in it and drives the way in - the road at road speed,
//             the street and the aisle at the site's pace - and nose first into a free bay (OnPath, the rules
//             every car on a site drives by: it waits for people and other cars);
//   Standing  in its bay: its people get out (Act::CarExit) and walk by the aisle to the stairs. It stands
//             there as long as they are on the beach. When their hours are over they come back (think_beach
//             -> beach_car_takes), get in (Act::CarEnter), and when the last door is shut
//   Leaving   it backs out of the bay, its tail toward the aisle's dead end, and drives the way out;
//   AtEnd     where the road meets the highway it waits - until no player is within kCarSeen: then it is Home.
// When the site wakes because a player came near (wake_zones) a car whose people are on the beach stands in
// a bay. A car taken by a player or cleared away is Home again later; its people walk meanwhile (beach_gate).
#include "npc/npc_impl.h"

namespace vibe::npc {

namespace {
enum BeachCarSt : uint8_t { BcHome = 0, BcComing = 1, BcStanding = 2, BcLeaving = 3, BcAtEnd = 4 };
constexpr float kCarSeen = 110.0f;       // no car appears or goes with a player this near
constexpr float kRoadSpeed = 8.5f;       // m/s on the quarter's road (two narrow lanes down a slope)
}

// Where those on foot come from and go to: the far end of the quarter's north street (shoreside.nav `w0`),
// found over the link the beach's file makes from `bch_pk` into the quarter. Without it: the car park's node.
int World::Impl::beach_gate(uint8_t zone) const {
    const int town = beach_town(zone);
    if (town < 0) return -1;
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].zone != zone || nodes[i].name != "bch_pk") continue;
        for (int j : nodes[i].adj) {
            const uint8_t zq = nodes[size_t(j)].zone;
            if (zq == zone) continue;
            for (size_t k = 0; k < nodes.size(); ++k) if (nodes[k].zone == zq && nodes[k].name == "w0") return int(k);
            return j;
        }
    }
    return town;
}

bool World::Impl::beach_car_ok(const Agent& c) const { return c.kind == Kind::Car && c.b_car && c.gone <= 0.0f && !c.driverless; }

bool World::Impl::beach_car_brings(const Agent& a) const {
    if (a.b_ride < 0) return false;
    const Agent& c = agents[size_t(a.b_ride)];
    const int me = int(&a - agents.data());
    if (!beach_car_ok(c) || (c.riders[0] != me && c.riders[1] != me && c.riders[2] != me)) return false;
    return c.b_st == BcHome || c.b_st == BcComing;
}

// His hours are over and his car stands in its bay: up the stairs, round the end of the row into the aisle,
// along it to his door, in.
bool World::Impl::beach_car_takes(Agent& a, std::vector<Task>& plan) {
    if (a.b_ride < 0) return false;
    const Agent& c = agents[size_t(a.b_ride)];
    const int me = int(&a - agents.data());
    if (!beach_car_ok(c) || c.b_st != BcStanding || c.hidden || (c.riders[0] != me && c.riders[1] != me && c.riders[2] != me)) return false;
    const beachcars::Park park{ bcars.mouth, bcars.into, bcars.length };
    const glm::vec3 d = beachcars::door(c.pos, c.yaw, a.car_seat);
    int via = beach_town(a.zone);
    for (size_t i = 0; i < nodes.size(); ++i) if (nodes[i].zone == a.zone && nodes[i].name == "bch_pk") via = int(i);
    if (via >= 0 && glm::distance(a.pos, d) > 9.0f) { Task go; go.type = GoNode; go.a = via; plan.push_back(go); }
    { Task t; t.type = GoPoint; t.p = beachcars::at(park, 1.5f, 0.0f, park.mouth.y); plan.push_back(t); }
    { Task t; t.type = GoPoint; t.p = beachcars::aisle_beside(park, d); plan.push_back(t); }
    { Task t; t.type = GoPoint; t.p = d; plan.push_back(t); }
    { Task t; t.type = DoAct; t.a = int(Act::CarEnter); t.p = c.pos; t.yaw = c.yaw; plan.push_back(t); }
    { Task t; t.type = EnterCar; plan.push_back(t); }
    a.car = a.b_ride;
    return true;
}

float World::Impl::beach_car_speed(const Agent& c) const {
    return kSiteSpeed + std::clamp(std::min(c.along - c.b_f0, c.b_f1 - c.along) * 0.3f, 0.0f, kRoadSpeed - kSiteSpeed);
}

void World::Impl::beach_car_home(Agent& c) {
    const int me = int(&c - agents.data());
    if (c.b_bay >= 0 && size_t(c.b_bay) < bcar_user.size() && bcar_user[size_t(c.b_bay)] == me) bcar_user[size_t(c.b_bay)] = -1;
    c.b_bay = -1; c.b_st = BcHome; c.hidden = true; c.cs = Parked; c.pose = Pose::Park; c.speed = 0.0f; c.steer = 0.0f;
    c.legs.clear(); c.legs_rev.clear(); c.path.clear(); c.leaving = false; c.reverse = false; c.out = 0; c.stuck = 0.0f;
    c.driverless = false; c.abandoned = 0.0f; c.knock = glm::vec2(0.0f); c.knock_w = 0.0f;
    if (c.pos.y > -1000.0f) { c.pos.y -= 20000.0f; c.rear.y -= 20000.0f; }
    // its people: whoever is in it is at home; and they are its people again (a car cleared away loses them: car_leaves)
    c.riders[0] = c.riders[1] = c.riders[2] = -1;
    for (size_t i = 0; i < agents.size(); ++i) {
        Agent& p = agents[i];
        if (p.kind != Kind::Person || p.b_ride != me || p.role != Bather) continue;
        if (p.car_seat >= 0 && p.car_seat < 3) c.riders[p.car_seat] = int(i);
        if (p.car == me) { if (p.hidden && !p.asleep) beach_away(p); else p.car = -1; }
    }
}

void World::Impl::beach_car_stand(Agent& c, int bay) {
    const int me = int(&c - agents.data());
    const glm::vec4& B = bcars.bays[size_t(bay)];
    if (bcar_user.size() != bcars.bays.size()) bcar_user.assign(bcars.bays.size(), -1);
    bcar_user[size_t(bay)] = me; c.b_bay = bay;
    c.pos = glm::vec3(B); c.yaw = B.w; c.rear = c.pos - glm::vec3(std::sin(c.yaw), 0.0f, -std::cos(c.yaw)) * (kWheelbase * 0.5f);
    c.hidden = false; c.cs = Parked; c.pose = Pose::Park; c.speed = 0.0f; c.steer = 0.0f; c.b_st = BcStanding; c.wait = 2.0f;
    c.legs.clear(); c.legs_rev.clear(); c.path.clear(); c.leaving = false; c.reverse = false;
}

// The site wakes or goes to sleep: a car whose people are on the beach now stands in a bay (they were put
// where they would be: zone_start); every other one is at home.
void World::Impl::beach_cars_wake(uint8_t zone, bool awake) {
    if (bcar_user.size() != bcars.bays.size()) bcar_user.assign(bcars.bays.size(), -1);
    const beachcars::Park park{ bcars.mouth, bcars.into, bcars.length };
    for (Agent& c : agents) {
        if (c.kind != Kind::Car || !c.b_car || c.zone != zone || c.gone > 0.0f) continue;
        const int me = int(&c - agents.data());
        beach_car_home(c);
        if (!awake || !beachday::present(beachday::Who(c.b_who), c.b_num, hours, fair)) continue;
        int n = 0;
        for (int r : c.riders) if (r >= 0 && !agents[size_t(r)].b_away && !agents[size_t(r)].asleep) ++n;
        if (!n) continue;
        for (size_t b = 0; b < bcars.bays.size(); ++b) {
            const size_t k = (b + size_t(c.b_num)) % bcars.bays.size();
            if (bcar_user[k] >= 0 || !beachcars::guest_bay(park, bcars.bays, k)) continue;
            beach_car_stand(c, int(k));
            for (int r : c.riders) if (r >= 0 && !agents[size_t(r)].b_away) agents[size_t(r)].car = me;
            break;
        }
    }
}

bool World::Impl::beach_car_step(Agent& c, float dt) {
    const int me = int(&c - agents.data());
    if (c.gone > 0.0f) {                 // taken by a player, or cleared away: later it is at home again
        c.gone -= dt;
        if (c.gone <= 0.0f) { c.gone = 0.0f; beach_car_home(c); }
        return true;
    }
    if (c.driverless) return false;      // (its driver was shot: it rolls out, its people get out, it is cleared away - step_car)
    const bool here = beachday::present(beachday::Who(c.b_who), c.b_num, hours, fair);
    const beachcars::Park park{ bcars.mouth, bcars.into, bcars.length };
    switch (BeachCarSt(c.b_st)) {
    case BcHome: {
        c.hidden = true; c.cs = Parked; c.speed = 0.0f;
        if (!here || c.zone == 0 || size_t(c.zone) > zones.size() || !zones[size_t(c.zone) - 1].awake) return true;
        if (bcars.way_in.size() < 2 || bcars.way_out.size() < 2) return true;
        int n = 0;
        for (int r : c.riders) {
            if (r < 0) continue;
            const Agent& p = agents[size_t(r)];
            if (p.role != Bather || p.gone > 0.0f) continue;
            if (!p.b_away || p.asleep) return true;      // (one of them is still on his way home, or came on foot)
            ++n;
        }
        if (!n) return true;
        if (bcar_user.size() != bcars.bays.size()) bcar_user.assign(bcars.bays.size(), -1);
        int bay = -1;
        for (size_t b = 0; b < bcars.bays.size() && bay < 0; ++b) {
            const size_t k = (b + size_t(c.b_num)) % bcars.bays.size();
            if (bcar_user[k] < 0 && beachcars::guest_bay(park, bcars.bays, k)) bay = int(k);
        }
        if (bay < 0) return true;
        const glm::vec3 start = bcars.way_in.front();
        if (watched(start, kCarSeen)) return true;
        for (const Agent& o : agents) if (&o != &c && o.kind == Kind::Car && !o.hidden && o.gone <= 0.0f && glm::distance(o.pos, start) < 30.0f) return true;
        // on its way: the road, the street, the aisle, the turn into the bay
        std::vector<glm::vec3> path = bcars.way_in;
        float road = 0.0f;
        for (size_t i = 1; i < path.size(); ++i) road += glm::distance(path[i - 1], path[i]);
        const std::vector<glm::vec3> in = beachcars::bay_in(park, glm::vec3(bcars.bays[size_t(bay)]));
        path.insert(path.end(), in.begin(), in.end());
        bcar_user[size_t(bay)] = me; c.b_bay = bay;
        const glm::vec3 d0 = glm::normalize(path[1] - path[0]);
        c.pos = start; c.yaw = yaw_of(glm::vec2(d0.x, d0.z)); c.rear = c.pos - glm::vec3(d0.x, 0.0f, d0.z) * (kWheelbase * 0.5f);
        c.hidden = false; c.speed = kSiteSpeed; c.steer = 0.0f; c.stuck = 0.0f; c.leaving = false; c.out = 0;
        c.legs.clear(); c.legs_rev.clear();
        push_leg(c, path); begin_leg(c);
        c.b_f0 = 0.0f; c.b_f1 = road - 22.0f; c.b_st = BcComing; c.pose = Pose::Drive;
        for (int r : c.riders) {
            if (r < 0) continue;
            Agent& p = agents[size_t(r)];
            if (p.role != Bather || p.gone > 0.0f) continue;
            release(p);
            p.b_away = false; p.b_leave = false; p.hidden = true; p.car = me; p.tasks.clear(); p.route.clear(); p.act = 0; p.at_node = -1;
            p.pose = Pose::Stand; p.speed = p.walk_v = 0.0f; p.left_seat = -1; p.pos = c.pos; p.yaw = c.yaw;
        }
        return true; }
    case BcComing: case BcLeaving: return false;       // (driving: OnPath)
    case BcStanding: {
        c.cs = Parked; c.speed = 0.0f; c.pose = Pose::Park; c.hidden = false;
        int out = 0, in = 0;
        for (int& r : c.riders) {
            if (r < 0) continue;
            Agent& p = agents[size_t(r)];
            if (p.role != Bather || p.gone > 0.0f) { if (p.car == me && p.role == Bather) p.car = -1; r = -1; continue; }      // (shot: not its rider any more)
            if (p.hidden && p.car == me) {
                ++in;
                if (here) {              // (the day turned fine again while he sat in the car: out he gets)
                    p.hidden = false; p.pos = beachcars::door(c.pos, c.yaw, p.car_seat); p.yaw = c.yaw; p.at_node = -1; p.b_leave = false;
                    std::vector<Task> plan;
                    { Task t; t.type = DoAct; t.a = int(Act::CarExit); t.p = c.pos; t.yaw = c.yaw; plan.push_back(t); }
                    set_plan(p, plan);
                }
            } else ++out;
        }
        c.out = out;
        if (here || out > 0) { c.wait = 2.0f; return true; }
        if (in == 0) { if (!watched(c.pos, kCarSeen)) beach_car_home(c); return true; }      // (nobody left to drive it: gone when nobody sees)
        c.wait -= dt;
        if (c.wait > 0.0f || c.b_bay < 0) return true;
        // ONE AT A TIME: not while another of the guests' cars moves in the car park or is about to come into it (within
        // 100 m of its mouth) - two cars backing at once, or one backing into the way of one coming in, stood there for good
        for (const Agent& o : agents)
            if (&o != &c && o.b_car && !o.hidden && (o.b_st == BcComing || o.b_st == BcLeaving) && glm::distance(o.pos, park.mouth) < 100.0f) { c.wait = 1.0f; return true; }
        // the last door is shut: backwards out of the bay, then the way out
        const glm::vec3 bay(bcars.bays[size_t(c.b_bay)]);
        const std::vector<glm::vec3> back = beachcars::bay_back(park, bay);
        std::vector<glm::vec3> way;
        way.push_back(back.back());
        const float u_end = beachcars::along(park, back.back()).x;
        if (u_end > 5.0f) way.push_back(beachcars::at(park, 3.5f, 0.0f, park.mouth.y));
        float aisle = glm::distance(way.front(), bcars.way_out.front());
        way.insert(way.end(), bcars.way_out.begin(), bcars.way_out.end());
        c.legs.clear(); c.legs_rev.clear();
        push_leg(c, back, true); push_leg(c, way);
        c.leaving = true; c.stuck = 0.0f; begin_leg(c);
        c.b_f0 = aisle + 14.0f; c.b_f1 = 1e9f; c.b_st = BcLeaving; c.wait = 2.0f;
        if (c.b_bay >= 0 && size_t(c.b_bay) < bcar_user.size()) { bcar_user[size_t(c.b_bay)] = -1; c.b_bay = -1; }
        return false; }
    case BcAtEnd:
        c.cs = Parked; c.speed = 0.0f;
        if (!watched(c.pos, kCarSeen)) beach_car_home(c);
        return true;
    }
    return false;
}

// At the end of its path: in its bay - its people get out - or up where the road meets the highway.
void World::Impl::beach_car_end(Agent& c) {
    const int me = int(&c - agents.data());
    if (c.b_st != BcComing) { c.b_st = BcAtEnd; c.cs = Parked; c.speed = 0.0f; c.leaving = false; return; }
    const beachcars::Park park{ bcars.mouth, bcars.into, bcars.length };
    if (c.b_bay >= 0) beach_car_stand(c, c.b_bay);
    else { c.cs = Parked; c.pose = Pose::Park; c.speed = 0.0f; c.b_st = BcStanding; }
    for (int r : c.riders) {
        if (r < 0) continue;
        Agent& p = agents[size_t(r)];
        if (p.role != Bather || p.gone > 0.0f || p.car != me) continue;
        const glm::vec3 d = beachcars::door(c.pos, c.yaw, p.car_seat);
        p.hidden = false; p.pos = d; p.yaw = c.yaw; p.at_node = -1; p.route.clear();
        std::vector<Task> plan;
        { Task t; t.type = DoAct; t.a = int(Act::CarExit); t.p = c.pos; t.yaw = c.yaw; plan.push_back(t); }
        { Task t; t.type = GoPoint; t.p = beachcars::aisle_beside(park, d); plan.push_back(t); }
        { Task t; t.type = GoPoint; t.p = beachcars::at(park, 1.5f, 0.0f, park.mouth.y); plan.push_back(t); }
        set_plan(p, plan);
    }
}

}  // namespace vibe::npc
