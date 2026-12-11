// npc_people.cpp - The NPC engine's people: plans and errands, the added sites' life, walking, the bus riders, the hikers.
// (World::Impl's functions of this subject; the struct, its state and the map of the files: npc/npc_impl.h.)
#include "npc/npc_impl.h"
#include "npc/avoid.h"
#include "npc/foot_height.h"

#include <algorithm>
#include <chrono>

#include <cstdlib>

namespace vibe::npc {

// VIBE_TEST_RESIT=<s>: people on seats get up after <s> seconds and sit straight down again on the same seat (captures)
static const float kResit = std::getenv("VIBE_TEST_RESIT") ? float(std::atof(std::getenv("VIBE_TEST_RESIT"))) : 0.0f;

void World::Impl::plan_stay(Agent& a, std::vector<Task>& plan, bool is_seat, int idx, float time, Pose pose) {
    const Place& pl = is_seat ? seats[size_t(idx)] : spots[size_t(idx)];
    Task go; go.type = GoNode; go.a = pl.node; plan.push_back(go);
    Task ap; ap.type = GoPoint; ap.p = pl.p; if (is_seat) ap.p = seat_stand_point(idx); plan.push_back(ap);
    Task st; st.type = is_seat ? Sit : Stand; st.a = idx; st.p = pl.p; st.yaw = pl.yaw; st.time = time; st.pose = pose; plan.push_back(st);
    (void)a;
}

glm::vec3 World::Impl::seat_stand_point(int idx) const {
    const Place& pl = seats[size_t(idx)];
    const glm::vec3 np = nodes[size_t(std::max(pl.node, 0))].p;
    if (pl.kind != "desk" && pl.kind != "meet") return glm::mix(np, pl.p, 0.55f);
    const glm::vec3 right(std::cos(pl.yaw), 0.0f, std::sin(pl.yaw)), fwd(std::sin(pl.yaw), 0.0f, -std::cos(pl.yaw));
    const float side = glm::dot(np - pl.p, right) < 0.0f ? -1.0f : 1.0f;
    glm::vec3 p = pl.p + right * (side * 0.56f) - fwd * 0.12f;
    p.y = np.y;
    return p;
}

int World::Impl::free_in_zone(std::vector<Place>& v, const char* kind, uint8_t zone) {
    std::vector<int> c;
    for (size_t i = 0; i < v.size(); ++i) if (v[i].user < 0 && v[i].zone == zone && v[i].kind == kind) c.push_back(int(i));
    return c.empty() ? -1 : c[size_t(zrng.pick(int(c.size())))];
}

void World::Impl::spot_manner(const Place& pl, Task& st, Rng& r) {
    if (pl.kind == "tech") { st.pose = Pose::Work; st.style = 0; }
    else if (pl.kind == "point") st.style = 5;
    else if (pl.kind == "wall") { (void)r.chance(0.5f); st.style = 7; }       // (2026-12-09: was half of them style 5 - an arm that points at the wall's aim every 6.5 s, into the air: "pointing in the air". The draw stays: everybody else's plans are as they were)
    else if (pl.kind == "group" || pl.kind == "coffee") st.style = 6;
    else if (pl.kind == "sweep") st.style = 9;                                  // (a broom: the renderer's clip and the tool in the hands)
    else if (pl.kind == "rake") st.style = 10;
    else if (pl.kind == "marshal") st.style = 11;                               // (hand signals with two wands, at an aircraft's stand)
    else if (pl.kind == "drill") st.style = 8;                                  // (physical training: the renderer's exercise clips)
    else if (pl.kind == "barman") st.style = 12;                               // (THE BEACH: mixing, slicing, at the till - the renderer's clips)
    else if (pl.kind == "warmup") st.style = 8;                                // (... warming up on the volleyball court: the exercise clips)
    else if (pl.kind == "dance") st.style = 13;                               // (... THE EVENING: dancing to the bar's beat - the renderer's, engine/beach_party.h dance_pose)
    else if (pl.kind == "dj") st.style = 14;                                  // (... the DJ at the decks)
    else if (pl.kind == "roof") st.style = 6;                                 // (... talking under the thatch)
    else if (pl.kind == "queue") st.style = 0;                                // (... waiting for a drink)
    else if (pl.kind == "lifeguard") st.style = 4;                             // (... looking out over the water)
    else if (pl.kind == "guard") { (void)r.chance(0.5f); st.style = kStyleGuard; }          // (a checkpoint's post: at alert, the rifle at low ready - npc.h ARMED GUARDS; arms crossed or looking down the road until 2026-12-09)
    else if (pl.kind == "spotter" || pl.kind == "spotter_hi") st.style = 4;      // (the spotters' viewpoint: looking far, at the runway)
    else if (pl.kind == "vendor") st.style = 12;                               // (... the caravan's vendor: at the machine, slicing, at the till)
    else if (pl.kind == "counter") st.style = 0;                               // (... waiting at the hatch)
    else if (pl.kind == "clerk") st.style = 12;                                // (the shopping centre: at the till, serving - the vendor's clips)
    else if (pl.kind == "browse") st.style = 7;                                // (... looking at the goods: its aim)
    else st.style = 7;                                   // (window, terrace, rail, watch, edge: looks at what is there)
    st.aim = pl.aim; st.has_aim = pl.has_aim;
}

bool World::Impl::zone_stand(Agent& a, std::vector<Task>& plan, const char* kind, float t0, float t1) {
    int i = -1;
    if (std::string(kind) == "point") {
        // (only beside a colleague who sits at that desk)
        std::vector<int> c;
        for (size_t k = 0; k < spots.size(); ++k) {
            if (spots[k].user >= 0 || spots[k].zone != a.zone || spots[k].kind != "point") continue;
            for (const Place& s : seats)
                if (s.user >= 0 && s.user < int(agents.size()) && s.kind == "desk" && glm::distance(s.p, spots[k].p) < 1.2f && agents[size_t(s.user)].pose == Pose::Sit) { c.push_back(int(k)); break; }
        }
        if (!c.empty()) i = c[size_t(zrng.pick(int(c.size())))];
    } else if (std::string(kind) == "group") {
        // (rather where somebody stands already: a group, not three people each alone)
        std::vector<int> c;
        for (size_t k = 0; k < spots.size(); ++k) {
            if (spots[k].user >= 0 || spots[k].zone != a.zone || spots[k].kind != "group") continue;
            for (const Place& o : spots)
                if (o.user >= 0 && o.kind == "group" && glm::distance(o.p, spots[k].p) < 2.5f) { c.push_back(int(k)); break; }
        }
        i = c.empty() ? free_in_zone(spots, kind, a.zone) : c[size_t(zrng.pick(int(c.size())))];
    } else i = free_in_zone(spots, kind, a.zone);
    if (i < 0) return false;
    spots[size_t(i)].user = int(&a - agents.data()); a.spot = i;
    plan_stay(a, plan, false, i, zrng.range(t0, t1), Pose::Stand);
    spot_manner(spots[size_t(i)], plan.back(), zrng);
    return true;
}

bool World::Impl::zone_sit(Agent& a, std::vector<Task>& plan, int seat, float t0, float t1) {
    if (seat < 0 || seats[size_t(seat)].user >= 0) return false;
    seats[size_t(seat)].user = int(&a - agents.data()); a.seat = seat;
    plan_stay(a, plan, true, seat, zrng.range(t0, t1), Pose::Sit);
    return true;
}

void World::Impl::think_zone(Agent& a, std::vector<Task>& plan) {
    const float r = zrng.uni();
    switch (a.role) {
    case Desk: case Pilot: {
        const bool meeting = a.home_seat >= 0 && (seats[size_t(a.home_seat)].kind == "meet" || seats[size_t(a.home_seat)].kind == "brief");
        if (r < (meeting ? 0.86f : 0.66f) && zone_sit(a, plan, a.home_seat, 50.0f, 190.0f)) break;
        if (r < 0.80f && zone_stand(a, plan, "point", 14.0f, 36.0f)) break;
        if (r < 0.88f && zone_stand(a, plan, "coffee", 20.0f, 55.0f)) break;
        if (r < 0.93f && zone_stand(a, plan, "window", 15.0f, 40.0f)) break;
        if (r < 0.97f && zone_stand(a, plan, "wall", 12.0f, 30.0f)) break;
        if (zone_sit(a, plan, free_in_zone(seats, "sofa", a.zone), 40.0f, 120.0f)) break;
        zone_sit(a, plan, a.home_seat, 50.0f, 190.0f);
        break; }
    case Floater: {
        static const char* kinds[6] = { "rail", "window", "coffee", "wall", "terrace", "point" };
        for (int tries = 0; tries < 4 && plan.empty(); ++tries) zone_stand(a, plan, kinds[zrng.pick(6)], 7.0f, 20.0f);
        break; }
    case Visitor:
        if (r < 0.50f && zone_stand(a, plan, "group", 50.0f, 160.0f)) break;
        if (r < 0.82f && zone_stand(a, plan, "watch", 30.0f, 100.0f)) break;
        if (zone_stand(a, plan, "edge", 30.0f, 90.0f)) break;
        zone_stand(a, plan, "group", 50.0f, 160.0f);
        break;
    case Crew:
        if (r < 0.14f && zone_stand(a, plan, "group", 20.0f, 50.0f)) break;
        // (a site with brooms, rakes and a marshaller's place: somebody is at each most of the time)
        if (r < 0.32f && zone_stand(a, plan, "sweep", 40.0f, 110.0f)) break;
        if (r < 0.44f && zone_stand(a, plan, "rake", 40.0f, 110.0f)) break;
        if (r < 0.56f && zone_stand(a, plan, "marshal", 30.0f, 70.0f)) break;
        zone_stand(a, plan, "tech", 12.0f, 34.0f);
        break;
    case Spotter:        // (the spotters' viewpoint: at the fence or up a ladder most of the time; a coffee at the caravan, a seat, a word)
        if (r < 0.38f && zone_stand(a, plan, "spotter_hi", 90.0f, 300.0f)) break;
        if (r < 0.74f && zone_stand(a, plan, "spotter", 60.0f, 240.0f)) break;
        if (r < 0.84f && zone_stand(a, plan, "counter", 20.0f, 45.0f)) break;
        if (r < 0.94f && zone_sit(a, plan, free_in_zone(seats, "spotseat", a.zone), 50.0f, 160.0f)) break;
        if (zone_stand(a, plan, "group", 30.0f, 90.0f)) break;
        zone_stand(a, plan, "spotter", 60.0f, 240.0f);
        break;
    case Clerk:          // (the shopping centre: at his till - the spot he was made on - most of the day; now and then a minute on the floor)
        if (r < 0.88f && a.home_spot >= 0 && size_t(a.home_spot) < spots.size() && spots[size_t(a.home_spot)].user < 0) {
            spots[size_t(a.home_spot)].user = int(&a - agents.data()); a.spot = a.home_spot;
            plan_stay(a, plan, false, a.home_spot, zrng.range(120.0f, 420.0f), Pose::Stand);
            spot_manner(spots[size_t(a.home_spot)], plan.back(), zrng);
            break;
        }
        if (zone_stand(a, plan, "browse", 15.0f, 40.0f)) { plan.back().style = 6; break; }      // (tidying a shelf, a word with a shopper)
        break;
    case Shopper:        // (the shopping centre: from shop to shop - goods to look at, a shop window, a queue at a till, a seat in the food court or on a bench)
        if (r < 0.46f && zone_stand(a, plan, "browse", 12.0f, 45.0f)) break;
        if (r < 0.58f && zone_stand(a, plan, "window", 8.0f, 25.0f)) break;
        if (r < 0.70f && zone_stand(a, plan, "queue", 20.0f, 60.0f)) break;
        if (r < 0.84f && zone_sit(a, plan, free_in_zone(seats, "chair", a.zone), 40.0f, 150.0f)) break;
        if (r < 0.92f && zone_sit(a, plan, free_in_zone(seats, "bench", a.zone), 30.0f, 100.0f)) break;
        if (zone_stand(a, plan, "group", 20.0f, 60.0f)) break;
        zone_stand(a, plan, "browse", 12.0f, 45.0f);
        break;
    case Vendor:         // (in the caravan, at the hatch)
        zone_stand(a, plan, "vendor", 400.0f, 900.0f);
        break;
    case Drill:          // (stays on the square: a few minutes on one of its places, then another)
        zone_stand(a, plan, "drill", 120.0f, 300.0f);
        break;
    case Bather: think_beach(a, plan); break;      // (THE BEACH, below)
    case Guard:          // (a checkpoint: AT HIS POST - npc.h ARMED GUARDS, 2026-12-09. Each guard has his own spot (the one he was made
                         //  on) and goes back to it; nobody leaves a post for the guard house any more - so every gate is manned)
        if (a.home_spot >= 0 && size_t(a.home_spot) < spots.size() && spots[size_t(a.home_spot)].user < 0) {
            spots[size_t(a.home_spot)].user = int(&a - agents.data()); a.spot = a.home_spot;
            plan_stay(a, plan, false, a.home_spot, zrng.range(240.0f, 600.0f), Pose::Stand);
            spot_manner(spots[size_t(a.home_spot)], plan.back(), zrng);
            break;
        }
        zone_stand(a, plan, "guard", 120.0f, 300.0f);
        break;
    default: break;
    }
    if (plan.empty()) { Task st; st.type = Stand; st.p = a.pos; st.yaw = a.yaw; st.time = zrng.range(3.0f, 8.0f); plan.push_back(st); }
}

void World::Impl::zone_start(Agent& a) {
    const int me = int(&a - agents.data());
    release(a);
    a.tasks.clear(); a.route.clear(); a.act = 0; a.act_t = 0.0f; a.hidden = false; a.asleep = false; a.gone = 0.0f;
    a.speed = a.walk_v = 0.0f; a.stall_t = 0.0f; a.stall_d = 1e9f; a.style = 0; a.pose = Pose::Stand; a.from = glm::vec3(0.0f);
    {   // (what they go about with: the crew a toolbox or a tablet, those on the way a clipboard, a tablet, a coffee or a phone, some visitors a phone)
        const uint32_t h = (uint32_t(a.look) * 2246822519u + uint32_t(me) * 3266489917u) >> 24;
        a.placed = 0;
        a.item = a.role == Crew ? uint8_t(h < 150 ? Item::Toolbox : Item::Tablet)
               : a.role == Floater ? uint8_t(h < 70 ? Item::Clipboard : h < 130 ? Item::Tablet : h < 190 ? Item::Cup : Item::Phone)
               : a.role == Visitor ? uint8_t(h < 90 ? Item::Phone : Item::None)
               : a.role == Desk ? uint8_t(h < 40 ? Item::Clipboard : Item::None)
               : a.role == Pilot ? uint8_t(h < 60 ? Item::Clipboard : h < 100 ? Item::Tablet : Item::None) 
               : a.role == Spotter ? uint8_t(h < 110 ? Item::Binoculars : h < 215 ? Item::Camera : Item::Cup)      // (the spotters: binoculars, a camera, now and then a coffee)
               : a.role == Shopper ? uint8_t(h < 70 ? Item::Bag : h < 110 ? Item::Phone : h < 135 ? Item::Cup : Item::None)      // (the shopping centre's shoppers: a bag, a phone, a coffee)
               : uint8_t(Item::None);
    }
    a.b_away = a.b_leave = false;
    if (a.role == Bather && !beach_here(a)) { beach_away(a); return; }      // (THE BEACH: not his hours - he is at home)
    // (THE BEACH'S EVENING: its guests and the DJ are where they would be by now - on the floor, at the counter, at the
    //  rail - not each on a stool or at a node somewhere on the sand; half of the guests with a glass)
    if (a.role == Bather && (a.b_who == uint8_t(beachday::Evening) || a.b_who == uint8_t(beachday::Dj))) {
        if (a.b_who == uint8_t(beachday::Evening) && ((uint32_t(me) * 2654435761u) >> 24) < 128u) a.item = uint8_t(Item::Cup);
        std::vector<Task> plan; think_beach(a, plan);
        for (const Task& t : plan) {
            if (t.type != Sit && t.type != Stand) continue;
            const bool sit = t.type == Sit;
            if (t.a < 0 || size_t(t.a) >= (sit ? seats.size() : spots.size())) break;
            const Place& s = sit ? seats[size_t(t.a)] : spots[size_t(t.a)];
            a.pos = s.p; a.yaw = s.yaw; a.pose = sit ? Pose::Sit : Pose::Stand; a.at_node = s.node;
            a.tasks.push_back(t);
            return;
        }
        release(a);
    }
    if (a.home_seat >= 0 && seats[size_t(a.home_seat)].user < 0) {
        const Place& s = seats[size_t(a.home_seat)];
        seats[size_t(a.home_seat)].user = me; a.seat = a.home_seat;
        a.pos = s.p; a.yaw = s.yaw; a.pose = Pose::Sit; a.at_node = s.node;
        Task st; st.type = Sit; st.a = a.home_seat; st.p = s.p; st.yaw = s.yaw; st.time = zrng.range(15.0f, 190.0f);
        a.tasks.push_back(st);
    } else if (a.home_spot >= 0 && spots[size_t(a.home_spot)].user < 0) {
        const Place& s = spots[size_t(a.home_spot)];
        spots[size_t(a.home_spot)].user = me; a.spot = a.home_spot;
        a.pos = s.p; a.yaw = s.yaw; a.at_node = s.node;
        Task st; st.type = Stand; st.a = a.home_spot; st.p = s.p; st.yaw = s.yaw; st.time = zrng.range(10.0f, 120.0f);
        spot_manner(s, st, zrng);
        if (st.pose == Pose::Work) st.time = zrng.range(6.0f, 30.0f);
        a.tasks.push_back(st);
    } else {
        std::vector<int> c;
        for (size_t i = 0; i < nodes.size(); ++i) if (nodes[i].zone == a.zone) c.push_back(int(i));
        if (!c.empty()) { a.at_node = c[size_t(zrng.pick(int(c.size())))]; a.pos = nodes[size_t(a.at_node)].p; }
    }
}

// ---------------------------------------------------------------------------------------------
// THE BEACH (2026-12-06; npc/beach_day.h is its rule, tests/test_beach.cpp): Shoreside's beach has people by
// day, the bar its guests until late, nobody at night. Each has hours of his own (beachday::hours_of) and on a
// bad day most stay at home (beachday::comes, set_fair_weather).
//   * Who is not there is AT HOME: hidden, out of the world.
//   * When his hour comes he COMES: by car with the two he shares it with (THE BEACH GUESTS' CARS, npc_beach.cpp:
//     down the quarter's road, into a bay, out of the car, to the stairs), or on foot from the quarter's street
//     (beach_gate: the far end of its north street - and only while no player is within kBeachSeen of it; he
//     lives there). Or, when the site wakes because a player came near, he is where he would be by then (zone_start).
//   * When his hours are over he first ENDS WHAT HE DOES - a sitter stays seated a little longer and gets up
//     as anybody does, somebody standing turns to go - and goes the way he came: up the stairs, to his car and
//     off in it, or on along the street until nobody sees him go. Nobody appears or vanishes on the sand or at
//     the car park; nobody sits down and gets straight up (a seat he has just taken he keeps for 15 - 40 s).
// The guests' day: the own sunbed most of the time (ONE COMMITTED STAY: stays_on), now and then a stool at the
// bar, a table on the deck, the water's edge, a group on the wet sand, the court, the pier's rail.
bool World::Impl::beach_here(const Agent& a) const { return beachday::present(beachday::Who(a.b_who), a.b_num, hours, fair); }
int World::Impl::beach_town(uint8_t zone) const {
    for (size_t i = 0; i < nodes.size(); ++i) if (nodes[i].zone == zone && nodes[i].name == "bch_town") return int(i);
    return -1;
}
void World::Impl::beach_away(Agent& a) {
    release(a);
    a.tasks.clear(); a.route.clear(); a.act = 0; a.act_t = 0.0f; a.speed = a.walk_v = 0.0f; a.pose = Pose::Stand; a.style = 0;
    a.hidden = true; a.b_away = true; a.b_leave = false; a.car = -1; a.b_st = 0;
    if (const int town = beach_gate(a.zone); town >= 0) { a.at_node = town; a.pos = nodes[size_t(town)].p; }
}
bool World::Impl::beach_step(Agent& a) {
    if (a.b_away) {
        if (!beach_here(a)) return true;
        if (beach_car_brings(a)) return true;                           // (his car brings him: beach_car_step)
        const int gate = beach_gate(a.zone);
        // (on foot he comes down the road to the quarter's gate: he appears up the road, out of the quarter's sight - bcars.walk)
        const bool far = gate >= 0 && bcars.walk.size() >= 2;
        if (gate >= 0 && watched(far ? bcars.walk.back() : nodes[size_t(gate)].p, kBeachSeen)) return true;      // (not while somebody would see him appear)
        a.b_away = false; a.b_leave = false; a.hidden = false;        // (his hour: he is in the street, on his way to the stairs)
        a.tasks.clear(); a.route.clear(); a.pose = Pose::Stand; a.left_seat = -1; a.car = -1;
        if (gate >= 0) { a.at_node = gate; a.pos = nodes[size_t(gate)].p; }
        if (far) { a.pos = bcars.walk.back(); a.b_st = 2; }
        return false;
    }
    if (a.hidden && a.car >= 0) return false;                           // (in his car, coming or going: step_person keeps him with it)
    const bool here = beach_here(a);
    if (a.b_leave && here) a.b_leave = false;                         // (the weather cleared: he stays after all)
    if (!a.b_leave && !here) {
        a.b_leave = true;
        if (!a.tasks.empty()) {
            Task cur = a.tasks.back();
            if (cur.type == Sit) { cur.time = std::min(cur.time, zrng.range(15.0f, 40.0f)); a.tasks.assign(1, cur); }
            else if (cur.type == Stand) { cur.time = std::min(cur.time, zrng.range(2.0f, 12.0f)); a.tasks.assign(1, cur); }
            else if (a.act == 0) { a.tasks.clear(); a.route.clear(); }      // (on his way to something: he turns for home at the next node)
        }
    }
    return false;
}
// A free spot of a kind AT THE BAR (within kBar of the DJ's place - the beach has rails on its pier and groups on
// its wet sand too, which are the day's): for a "group" rather one beside somebody who stands there already.
bool World::Impl::beach_bar_stand(Agent& a, std::vector<Task>& plan, const char* kind, float t0, float t1) {
    constexpr float kBar = 30.0f;
    glm::vec3 stage(0.0f); bool have = false;
    for (const Place& s : spots) if (s.zone == a.zone && s.kind == "dj") { stage = s.p; have = true; break; }
    if (!have) return zone_stand(a, plan, kind, t0, t1);
    const bool group = std::string(kind) == "group";
    std::vector<int> c, beside;
    for (size_t k = 0; k < spots.size(); ++k) {
        if (spots[k].user >= 0 || spots[k].zone != a.zone || spots[k].kind != kind || glm::distance(spots[k].p, stage) > kBar) continue;
        c.push_back(int(k));
        if (group) for (const Place& o : spots) if (o.user >= 0 && o.kind == "group" && glm::distance(o.p, spots[k].p) < 2.5f) { beside.push_back(int(k)); break; }
    }
    const std::vector<int>& from = beside.empty() ? c : beside;
    if (from.empty()) return false;
    const int i = from[size_t(zrng.pick(int(from.size())))];
    spots[size_t(i)].user = int(&a - agents.data()); a.spot = i;
    plan_stay(a, plan, false, i, zrng.range(t0, t1), Pose::Stand);
    spot_manner(spots[size_t(i)], plan.back(), zrng);
    return true;
}
void World::Impl::think_beach(Agent& a, std::vector<Task>& plan) {
    // ON THE ROAD beyond the gate (bcars.walk, from the gate up; b_st 1 = he went up it, 2 = he has to come down it):
    // the points of it from where he is, up or down.
    auto road = [&](bool up) {
        const std::vector<glm::vec3>& W = bcars.walk;
        size_t k = 0; float best = 1e30f;
        for (size_t i = 0; i < W.size(); ++i) { const float d = glm::distance(W[i], a.pos); if (d < best) { best = d; k = i; } }
        if (up) for (size_t i = k; i < W.size(); ++i) { Task t; t.type = GoPoint; t.p = W[i]; plan.push_back(t); }
        else for (size_t i = k + 1; i-- > 0;) { Task t; t.type = GoPoint; t.p = W[i]; plan.push_back(t); }
    };
    const bool has_road = bcars.walk.size() >= 2;
    if (a.b_leave || !beach_here(a)) {                 // home: up the stairs - to his car, or on along the street and up the road until nobody sees him go
        if (beach_car_takes(a, plan)) return;
        const int gate = beach_gate(a.zone);
        Task st; st.type = Stand; st.p = a.pos; st.yaw = a.yaw; st.time = 1.0f;
        if (gate < 0) { beach_away(a); plan.push_back(st); }
        else if (a.b_st != 0 && has_road) {
            if (glm::distance(a.pos, bcars.walk.back()) > 2.5f) { a.b_st = 1; road(true); }
            else if (watched(a.pos, kBeachSeen)) { st.time = zrng.range(5.0f, 9.0f); st.style = 3; plan.push_back(st); }
            else { beach_away(a); plan.push_back(st); }
        }
        else if (a.at_node != gate) { Task go; go.type = GoNode; go.a = gate; plan.push_back(go); }
        else if (has_road) { a.b_st = 1; road(true); }
        else if (watched(a.pos, kBeachSeen)) { st.time = zrng.range(5.0f, 9.0f); st.style = 3; plan.push_back(st); }      // (somebody is near: he stands there with his phone a moment longer)
        else { beach_away(a); plan.push_back(st); }
        return;
    }
    if (a.b_st != 0) {                                 // (up the road: down it to the gate first)
        a.b_st = 0;
        if (has_road) { road(false); return; }
    }
    const float r = zrng.uni();
    auto seat_of = [&](const char* kind) { return free_in_zone(seats, kind, a.zone); };
    switch (beachday::Who(a.b_who)) {
    case beachday::Barman:          // behind the counter: from one place of work to the next
        zone_stand(a, plan, "barman", 18.0f, 50.0f);
        break;
    case beachday::Lifeguard:       // on the tower's porch
        zone_stand(a, plan, "lifeguard", 120.0f, 300.0f);
        break;
    case beachday::Dj:              // at the decks, the whole set
        zone_stand(a, plan, "dj", 200.0f, 400.0f);
        break;
    case beachday::Evening: {       // THE EVENING (third pass): the bar's guests gather round the bar and the stage
        // Everything they do is at the bar (within kBar of the stage): the counter for a drink, the dance floor
        // while the DJ plays (beachday::dance_share of them, by the hour), a stool, a table, a group turned to the
        // stage, the rail, the thatch, the fire bowls on the sand. In the rain: under the roof only. Each stay is
        // one committed thing (a walk there, the stay, the next choice) - nobody changes his mind on the way.
        const bool wet = fair < 0.35f;
        const float r2 = zrng.uni();
        if (a.item == uint8_t(Item::Cup) && zrng.chance(0.25f)) a.item = uint8_t(Item::None);      // (the glass is empty: it stays on the counter)
        if (!a.item && r2 < 0.5f && beach_bar_stand(a, plan, "order", 12.0f, 24.0f)) break;       // (a drink first: fetched() puts it in his hand)
        if (!wet && r < beachday::dance_share(hours) && beach_bar_stand(a, plan, "dance", beachday::kDanceFrom, beachday::kDanceTo)) break;
        if (wet) {
            if (r2 < 0.45f && zone_sit(a, plan, a.home_seat >= 0 && seats[size_t(a.home_seat)].user < 0 ? a.home_seat : seat_of("stool"), 70.0f, 170.0f)) break;
            if (beach_bar_stand(a, plan, "roof", 50.0f, 130.0f)) break;
            if (zone_sit(a, plan, seat_of("stool"), 70.0f, 170.0f)) break;
            beach_bar_stand(a, plan, "queue", 20.0f, 50.0f);
            break;
        }
        const bool fires = hours >= 18.75f;
        if (r2 < 0.16f && zone_sit(a, plan, a.home_seat >= 0 && seats[size_t(a.home_seat)].user < 0 ? a.home_seat : seat_of("stool"), 60.0f, 150.0f)) break;
        if (r2 < 0.30f && zone_sit(a, plan, seat_of("chair"), 60.0f, 150.0f)) break;
        if (r2 < 0.44f && beach_bar_stand(a, plan, "rail", 30.0f, 80.0f)) break;
        if (r2 < 0.56f && fires && beach_bar_stand(a, plan, "fire", 40.0f, 110.0f)) break;
        if (r2 < 0.68f && beach_bar_stand(a, plan, "roof", 40.0f, 100.0f)) break;
        if (beach_bar_stand(a, plan, "group", 40.0f, 110.0f)) break;
        if (beach_bar_stand(a, plan, "roof", 40.0f, 100.0f)) break;
        if (beach_bar_stand(a, plan, "rail", 30.0f, 80.0f)) break;
        if (zone_sit(a, plan, seat_of("stool"), 60.0f, 150.0f)) break;
        zone_sit(a, plan, seat_of("chair"), 60.0f, 150.0f);
        break; }
    default:                     // the day's guests
        if (r < 0.42f && zone_sit(a, plan, a.home_seat >= 0 && seats[size_t(a.home_seat)].user < 0 ? a.home_seat : seat_of("sunbed"), 70.0f, 180.0f)) break;
        if (r < 0.52f && zone_sit(a, plan, seat_of("stool"), 50.0f, 110.0f)) break;
        if (r < 0.58f && zone_sit(a, plan, seat_of("chair"), 60.0f, 130.0f)) break;
        if (r < 0.74f && zone_stand(a, plan, "paddle", 25.0f, 70.0f)) break;
        if (r < 0.84f && zone_stand(a, plan, "group", 30.0f, 90.0f)) break;
        if (r < 0.90f && zone_stand(a, plan, "warmup", 40.0f, 90.0f)) break;
        if (r < 0.95f && zone_stand(a, plan, "rail", 20.0f, 60.0f)) break;
        if (zone_stand(a, plan, "watch", 20.0f, 60.0f)) break;
        if (zone_sit(a, plan, seat_of("bench"), 40.0f, 100.0f)) break;
        zone_stand(a, plan, "paddle", 25.0f, 70.0f);
        break;
    }
}

void World::Impl::wake_zones() {

    for (size_t z = 0; z < zones.size(); ++z) {
        Zone& zn = zones[z];
        const bool near_ = z < zone_slot.size() && brain.awake(zone_slot[z]);
        if (near_ == zn.awake) continue;
        zn.awake = near_;
        for (Agent& a : agents) {
            if (a.kind != Kind::Person || int(a.zone) != int(z) + 1) continue;
            if (near_) zone_start(a);
            else { release(a); a.tasks.clear(); a.route.clear(); a.act = 0; a.hidden = true; a.asleep = true; a.speed = a.walk_v = 0.0f; a.pose = Pose::Stand; }
        }
        beach_cars_wake(uint8_t(z + 1), near_);      // (THE BEACH GUESTS' CARS: in their bays while their people are there - npc_beach.cpp)
    }
}

void World::Impl::set_plan(Agent& a, std::vector<Task>& plan) {
    a.tasks.assign(plan.rbegin(), plan.rend());
}

bool World::Impl::hold_seat(Agent& a, const char* kind) {
    const int i = free_place(seats, kind);
    if (i < 0) return false;
    seats[size_t(i)].user = int(&a - agents.data()); a.seat = i; return true;
}

bool World::Impl::hold_spot(Agent& a, const char* kind) {
    const int i = free_place(spots, kind);
    if (i < 0) return false;
    spots[size_t(i)].user = int(&a - agents.data()); a.spot = i; return true;
}

glm::vec3 World::Impl::seat_place(int idx, glm::vec3 p, float yaw) const {
    if (idx < 0) return item_place(p, yaw, 3);
    const std::string& k = seats[size_t(idx)].kind;
    if (k == "desk") return item_place(p, yaw, 2, seats[size_t(idx)].aim);
    if (k == "booth" || k == "chair" || k == "picnic" || k == "stool" || k == "meet") return item_place(p, yaw, 1);
    return item_place(p, yaw, 3);
}

void World::Impl::fetched(Agent& a, const Task& t) {
    if (a.item || t.a < 0 || size_t(t.a) >= spots.size() || t.type != Stand) return;
    const std::string& k = spots[size_t(t.a)].kind;
    Rng& R = a.zone ? zrng : rng;
    if (k == "order" && a.role == Bather) { a.item = uint8_t(Item::Cup); return; }      // (THE BEACH'S EVENING: a drink from the bar)
    if (k == "coffee" && (a.role == Desk || a.role == Floater || a.role == Visitor) && R.chance(0.8f)) a.item = uint8_t(Item::Cup);
    else if ((k == "pay" || k == "browse") && a.role == Traveller) { const float r = R.uni(); a.item = uint8_t(r < 0.55f ? Item::Bag : r < 0.75f ? Item::Cup : r < 0.85f ? Item::Box : Item::None); }
    else if (k == "browse" && a.role == Local && R.chance(0.35f)) a.item = uint8_t(Item::Cup);
}

bool World::Impl::stays_on(Agent& a, int seat, float& more) {
    if (seat != a.home_seat) return false;
    const uint32_t me = uint32_t(&a - agents.data()), at = uint32_t(steps);
    const float r = crowd::hash01(me * 7919u + 1u, at), r2 = crowd::hash01(me * 7919u + 2u, at);
    if (a.role == Bather) {          // (THE BEACH: his own sunbed or stool - half the time he stays on; never when it is time to go)
        if (a.b_leave || !beach_here(a) || r >= 0.5f) return false;
        more = 40.0f + 90.0f * r2;
        return true;
    }
    if (a.zone && (a.role == Desk || a.role == Pilot)) {
        const bool meeting = seats[size_t(seat)].kind == "meet" || seats[size_t(seat)].kind == "brief";
        if (r >= (meeting ? 0.86f : 0.66f)) return false;
        more = 50.0f + 140.0f * r2;
        return true;
    }
    if (!a.zone && a.role == Local) {
        if (r >= 0.45f) return false;
        more = 60.0f + 180.0f * r2;
        return true;
    }
    return false;
}

void World::Impl::think(Agent& a) {
    // (the seat it got up from a moment ago is not chosen again: held for the planning by itself)
    const int me = int(&a - agents.data());
    release(a);
    const int resit = (a.left_seat >= 0 && size_t(a.left_seat) < seats.size() && clock - a.left_at < kResitGap && seats[size_t(a.left_seat)].user < 0) ? a.left_seat : -1;
    if (resit >= 0) seats[size_t(resit)].user = me;
    think_plan(a);
    if (resit >= 0 && seats[size_t(resit)].user == me && a.seat != resit) seats[size_t(resit)].user = -1;
}

void World::Impl::think_plan(Agent& a) {
    std::vector<Task> plan;
    if (a.zone) { think_zone(a, plan); set_plan(a, plan); return; }      // (the pavilion's and the pad's people: THE ADDED SITES)
    switch (a.role) {
    default: break;
    case Cashier:
        if (hold_spot(a, "cashier")) plan_stay(a, plan, false, a.spot, rng.range(120.0f, 400.0f), Pose::Work);
        break;
    case Cook:
        if (hold_spot(a, "cook")) plan_stay(a, plan, false, a.spot, rng.range(15.0f, 45.0f), Pose::Work);
        break;
    case Server: {
        // to a table where somebody sits (or any), a word there, back behind the bar
        std::vector<int> busy;
        for (size_t i = 0; i < seats.size(); ++i) if (seats[i].user >= 0 && (seats[i].kind == "booth" || seats[i].kind == "chair" || seats[i].kind == "stool")) busy.push_back(int(i));
        if (!busy.empty() && rng.chance(0.7f)) {
            const Place& s = seats[size_t(busy[size_t(rng.pick(int(busy.size())))])];
            Task go; go.type = GoNode; go.a = s.node; plan.push_back(go);
            Task st; st.type = Stand; st.a = -1; st.p = nodes[size_t(s.node)].p; st.yaw = yaw_of(glm::vec2(s.p.x - nodes[size_t(s.node)].p.x, s.p.z - nodes[size_t(s.node)].p.z)); st.time = rng.range(4.0f, 9.0f); st.pose = Pose::Stand; plan.push_back(st);
        }
        if (hold_spot(a, "serve")) plan_stay(a, plan, false, a.spot, rng.range(8.0f, 22.0f), Pose::Work);
        break; }
    case Local: {
        const float r = rng.uni();
        if (r < 0.45f && a.home_seat >= 0 && seats[size_t(a.home_seat)].user < 0) {
            seats[size_t(a.home_seat)].user = int(&a - agents.data()); a.seat = a.home_seat;
            plan_stay(a, plan, true, a.seat, rng.range(60.0f, 240.0f), Pose::Sit);
        } else if (r < 0.70f && hold_spot(a, "browse")) {
            plan_stay(a, plan, false, a.spot, rng.range(10.0f, 28.0f), Pose::Stand);
        } else if (r < 0.85f && hold_seat(a, rng.chance(0.5f) ? "booth" : "stool")) {
            plan_stay(a, plan, true, a.seat, rng.range(90.0f, 260.0f), Pose::Sit);
        } else if (hold_seat(a, rng.chance(0.5f) ? "picnic" : "bench")) {
            plan_stay(a, plan, true, a.seat, rng.range(40.0f, 160.0f), Pose::Sit);
        } else {
            Task go; go.type = GoNode; go.a = rng.pick(home_nodes); plan.push_back(go);
            Task st; st.type = Stand; st.p = nodes[size_t(go.a)].p; st.yaw = rng.range(-kPi, kPi); st.time = rng.range(5.0f, 20.0f); plan.push_back(st);
        }
        break; }
    case Traveller: {
        // Its errand is done (or never began): back to the car.
        if (a.car < 0) break;
        const Agent& c = agents[size_t(a.car)];
        const int n = c.stop >= 0 ? stops[size_t(c.stop)].node : c.bay >= 0 ? bays[size_t(c.bay)].node : nearest_node(c.pos);
        Task go; go.type = GoNode; go.a = n; plan.push_back(go);
        if (a.item) {
            // (what it bought goes into the boot: behind the car, facing it)
            const glm::vec3 cf(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
            Task bt; bt.type = GoPoint; bt.p = c.pos - cf * 2.75f; plan.push_back(bt);
            Task pd; pd.type = DoAct; pd.a = int(Act::PutDown); pd.p = c.pos - cf * 2.15f + glm::vec3(0.0f, 0.72f, 0.0f); pd.yaw = c.yaw; plan.push_back(pd);
        }
        Task ap; ap.type = GoPoint; ap.p = c.pos + glm::vec3(std::cos(c.yaw), 0.0f, std::sin(c.yaw)) * -1.2f; plan.push_back(ap);
        { Task da; da.type = DoAct; da.a = int(Act::CarEnter); da.p = c.pos; da.yaw = c.yaw; plan.push_back(da); }
        Task en; en.type = EnterCar; plan.push_back(en);
        break; }
    }
    if (plan.empty()) { Task st; st.type = Stand; st.p = a.pos; st.yaw = a.yaw; st.time = rng.range(3.0f, 8.0f); plan.push_back(st); }
    // (how it stands there: a cashier is a cashier; who waits a while stands some way of his own)
    for (Task& t : plan) if (t.type == Stand) {
        if (t.pose == Pose::Work) t.style = a.role == Cashier ? 1 : 0;
        else if (t.time > 6.0f) t.style = uint8_t(rng.pick(5));
    }
    set_plan(a, plan);
}

void World::Impl::errand(Agent& a, bool at_pump, bool driver, int group_seat_kind) {
    std::vector<Task> plan;
    release(a);
    const Agent& c = agents[size_t(a.car)];
    { Task da; da.type = DoAct; da.a = int(Act::CarExit); da.p = c.pos; da.yaw = c.yaw; plan.push_back(da); }
    if (at_pump && driver) {
        // fill up, standing at the pump
        const Place& stp = stops[size_t(c.stop)];
        Task ap; ap.type = GoPoint; ap.p = nodes[size_t(stp.node)].p; plan.push_back(ap);
        Task st; st.type = Stand; st.p = ap.p; st.yaw = wrap_pi(c.yaw + kPi * 0.5f); st.time = rng.range(14.0f, 26.0f); st.pose = Pose::Work; st.style = 2; plan.push_back(st);
        if (rng.chance(0.75f)) {
            if (rng.chance(0.45f) && hold_spot(a, "browse")) { plan_stay(a, plan, false, a.spot, rng.range(8.0f, 20.0f), Pose::Stand); }
            const int pay = free_place(spots, "pay", false);
            if (pay >= 0) plan_stay(a, plan, false, pay, rng.range(5.0f, 10.0f), Pose::Stand);     // (not held: people queue on one spot)
        }
    } else {
        const char* kind = group_seat_kind == 0 ? "booth" : group_seat_kind == 1 ? "stool" : "picnic";
        if (rng.chance(0.85f) && hold_seat(a, kind)) plan_stay(a, plan, true, a.seat, rng.range(80.0f, 220.0f), Pose::Sit);
        else if (hold_spot(a, "browse")) plan_stay(a, plan, false, a.spot, rng.range(12.0f, 30.0f), Pose::Stand);
    }
    // (then think() sends it back to the car)
    if (plan.empty()) { Task st; st.type = Stand; st.p = a.pos; st.yaw = a.yaw; st.time = 2.0f; plan.push_back(st); }
    set_plan(a, plan);
}

float World::Impl::car_gap(const Agent& car, glm::vec2 p, glm::vec2& out) const {
    const glm::vec2 f(std::sin(car.yaw), -std::cos(car.yaw)), r(std::cos(car.yaw), std::sin(car.yaw));
    const glm::vec2 d(p.x - car.pos.x, p.y - car.pos.z);
    const float lx = glm::dot(d, r), lz = glm::dot(d, f);
    const float hw = std::max(kCarHalfW, kCarKind[car_kind(car.look)].half_w), hl = std::max(kCarHalfL, kCarKind[car_kind(car.look)].half_l);      // (its kind's outline, never smaller than it was)
    const float cx = std::clamp(lx, -hw, hw), cz = std::clamp(lz, -hl, hl);
    const glm::vec2 q(lx - cx, lz - cz);
    const float dist = glm::length(q);
    if (dist > 1e-4f) { out = r * (q.x / dist) + f * (q.y / dist); return dist; }
    // inside: out through the nearer side
    const float px = hw - std::abs(lx), pz = hl - std::abs(lz);
    if (px < pz) { out = r * (lx < 0.0f ? -1.0f : 1.0f); return -px; }
    out = f * (lz < 0.0f ? -1.0f : 1.0f); return -pz;
}

glm::vec2 World::Impl::steer_clear(const Agent& a, glm::vec2 want, bool people) const {
    const int me = int(&a - agents.data());
    const glm::vec2 p(a.pos.x, a.pos.z), mine_right(-want.y, want.x);
    glm::vec2 push(0.0f);
    for (size_t i = 0; i < agents.size(); ++i) {
        const Agent& o = agents[i];
        if (int(i) == me) continue;
        if (o.kind == Kind::Person) {
            if (o.hidden || !people) continue;      // (one of the crowd's: avoid_velocity has the people)
            const glm::vec2 d(p.x - o.pos.x, p.y - o.pos.z);
            const float dist = glm::length(d), R = 1.25f;
            if (dist >= R || dist < 1e-3f) continue;
            const float w = (R - dist) / R;
            const glm::vec2 n = d / dist;
            push += n * (w * 1.3f);
            if (glm::dot(-n, want) > 0.2f) push += mine_right * (w * 1.1f);       // (ahead of me: round it, to my right)
        } else {
            if (int(i) == a.car) continue;
            if (std::abs(o.pos.x - p.x) > 5.5f || std::abs(o.pos.z - p.y) > 5.5f) continue;
            glm::vec2 n;
            const float gap = car_gap(o, p, n), R = 1.3f;
            if (gap >= R) continue;
            const float w = std::clamp((R - gap) / R, 0.0f, 1.0f);
            push += n * (w * 1.8f);
            glm::vec2 t(-n.y, n.x);                                             // (along its side: the way that goes on toward where I am going)
            if (glm::dot(t, want) < 0.0f) t = -t;
            if (glm::dot(-n, want) > 0.0f) push += t * (w * 1.6f);
        }
    }
    const glm::vec2 dir = want + push;
    const float l = glm::length(dir);
    return l > 1e-3f ? dir / l : want;
}

void World::Impl::keep_apart(Agent& a) {
    const int me = int(&a - agents.data());
    // (several rounds: stepping clear of one body can be a step into the next - three in a doorway)
    for (int pass = 0; pass < 6; ++pass)
        for (size_t i = 0; i < agents.size(); ++i) {
            const Agent& o = agents[i];
            if (int(i) == me || o.gone > 0.0f) continue;
            glm::vec2 p(a.pos.x, a.pos.z);
            if (o.kind == Kind::Person) {
                if (o.hidden) continue;
                const glm::vec2 d(p.x - o.pos.x, p.y - o.pos.z);
                const float dist = glm::length(d), R = o.pose == Pose::Sit ? 0.36f : 2.0f * kBody - 0.14f;
                if (dist >= R) continue;
                const glm::vec2 n = dist > 1e-3f ? d / dist : glm::vec2(std::cos(float(me)), std::sin(float(me)));
                p += n * (R - dist);                               // (whoever moves steps back out, the whole way)
            } else {
                if (int(i) == a.car) continue;
                if (std::abs(o.pos.x - p.x) > 4.5f || std::abs(o.pos.z - p.y) > 4.5f) continue;
                glm::vec2 n;
                const float gap = car_gap(o, p, n);
                if (gap >= kBody) continue;
                p += n * (kBody - gap);
            }
            a.pos.x = p.x; a.pos.z = p.y;
        }
}

void World::Impl::walk_toward(Agent& a, glm::vec3 target, float dt, bool& arrived, float near_, float run, float v_plan) {
    dt = std::min(dt, 0.2f);               // (how it turns is written for short steps: somebody who rested and sets off within a second's step - THE BRAIN)
    const glm::vec2 d(target.x - a.pos.x, target.z - a.pos.z);
    const float dist = std::max(glm::length(d), 1e-4f);
    const bool along = near_ < 0.0f;       // (following his planned way: the target is a point ahead on it, never reached)
    const bool stop_there = !along && near_ < 0.2f;
    if (!along && dist <= near_) { arrived = true; a.stall_t = 0.0f; a.stall_d = 1e9f; if (stop_there) { a.walk_v = 0.0f; a.speed = 0.0f; a.yaw_rate = 0.0f; } return; }
    arrived = false;
    // (A place it cannot get to - somebody stands on it, a car is parked over it: after four
    //  seconds without coming nearer, this is as near as it gets. Along a plan follow_plan watches the progress.)
    if (along) { a.stall_t = 0.0f; a.stall_d = 1e9f; }
    else if (dist < a.stall_d - 0.03f) { a.stall_d = dist; a.stall_t = 0.0f; }
    else if ((a.stall_t += dt) > 4.0f) { arrived = true; a.stall_t = 0.0f; a.stall_d = 1e9f; a.walk_v = 0.0f; a.speed = 0.0f; return; }
    glm::vec2 want = steer_clear(a, d / dist, !a.crowd);
    float v_cap = 1e9f;
    const float pace = std::min(run > 0.0f ? run : kWalk * kPace[a.look % 8], v_plan);
    if (a.crowd && dist > 0.45f) {                         // (one of the crowd: his velocity among the people round him - npc/avoid.h)
        const float vp = std::max(pace, 0.2f);
        const glm::vec2 v = crowd_avoid(a, want * vp, vp * 1.15f);
        const float lv = glm::length(v);
        if (lv > 0.05f) want = v / lv;
        v_cap = lv;
    }
    // THE HEADING (2026-12-11): turned at a bounded rate with a bounded change of rate (walkpath::steer_yaw). Before, it swung
    // at up to 3 rad/s from the first step of a turn and stopped turning dead at its end.
    const float err = wrap_pi(yaw_of(want) - a.yaw);
    static const bool kOldTurns = std::getenv("VIBE_OLD_TURNS") != nullptr;      // VIBE_OLD_TURNS=1: as before 2026-12-11 (to compare)
    if (kOldTurns) a.yaw = wrap_pi(a.yaw + std::clamp(err * 5.0f, -3.0f, 3.0f) * dt); else
    a.yaw = walkpath::steer_yaw(a.yaw, a.yaw_rate, yaw_of(want), dt, run > 0.0f ? kTurnRun : kTurnWalk, run > 0.0f ? 10.0f : 7.0f);
    // (everybody has a pace of his own: npc.h kPace - the renderer plays the walk that goes with it. On a plan no faster than
    //  it says: slower into a bend, down to a stop)
    float v = pace * std::clamp(1.0f - (std::abs(err) - 0.25f) / 1.1f, 0.10f, 1.0f);
    if (stop_there) v = std::min(v, 0.22f + dist * 1.7f);
    v = std::min(v, v_cap + 0.05f);
    a.walk_v += std::clamp(v - a.walk_v, -3.0f * dt, (run > 0.0f ? 5.0f : 2.2f) * dt);
    // (the last steps: straight to the place - it need not circle it)
    const glm::vec2 dir = (!along && dist < 0.45f) ? d / dist : glm::vec2(std::sin(a.yaw), -std::cos(a.yaw));
    float stepd = along ? a.walk_v * dt : std::min(a.walk_v * dt, dist);
    // (A ZEBRA - npc/crossing.h: asked before the step off the kerb; not his now: he stands there, and that is no stall. On it: briskly.)
    if (crossings && run <= 0.0f) {
        const float look = std::min(std::max(stepd, 0.35f), dist);
        if (!cross_ok(a, a.pos + glm::vec3(dir.x, 0.0f, dir.y) * look)) { a.walk_v = 0.0f; a.speed = 0.0f; a.pose = Pose::Stand; a.stall_t = 0.0f; return; }
        if (crossings->on_road(a.pos)) { a.walk_v = std::max(a.walk_v, std::min(kCxWalk, dist / std::max(dt, 1e-3f))); stepd = std::min(a.walk_v * dt, dist); }
    }
    a.pos.x += dir.x * stepd; a.pos.z += dir.y * stepd;
    a.pos.y += (target.y - a.pos.y) * std::min(1.0f, stepd / std::max(dist, 1e-3f));
    keep_apart(a);
    a.speed = a.walk_v; a.pose = run > 0.0f && a.walk_v > 2.0f ? Pose::Run : Pose::Walk;
}

bool World::Impl::turn_to(Agent& a, float yaw, float dt) {
    const float err = wrap_pi(yaw - a.yaw);
    a.yaw_rate = std::clamp(err * 3.5f, -2.4f, 2.4f);      // (turning: the brain keeps him stepped until he is round - npc_step.cpp person_need)
    a.yaw = wrap_pi(a.yaw + a.yaw_rate * dt);
    if (std::abs(err) < 0.12f) a.yaw_rate = 0.0f;
    return std::abs(err) < 0.12f;
}

void World::Impl::step_runner(Agent& a, float dt) {
    if (run_len <= 1.0f) return;
    const float v = 3.4f;
    a.run_s += float(a.run_dir) * v * dt;
    if (a.run_s > run_len - 2.0f) { a.run_s = run_len - 2.0f; a.run_dir = -1; }
    if (a.run_s < 2.0f) { a.run_s = 2.0f; a.run_dir = 1; }
    glm::vec3 dir, d2;
    const glm::vec3 p = poly_at(run_path, a.run_s, dir);
    // (the way the path goes here: over four metres of it - a corner of the line is a bend to them)
    { const glm::vec3 pa = poly_at(run_path, std::max(a.run_s - 2.0f, 0.0f), d2), pb = poly_at(run_path, std::min(a.run_s + 2.0f, run_len), d2); if (glm::distance(pa, pb) > 0.5f) dir = glm::normalize(pb - pa); }
    const glm::vec2 f = glm::normalize(glm::vec2(dir.x, dir.z) + glm::vec2(1e-6f, 0.0f)) * float(a.run_dir);
    // (keeps to the right of its line, the way it is going)
    // (beside the line, on the right of the way it runs; turning back at an end it crosses over
    //  at a walk's pace sideways - it is not put on the other side)
    const glm::vec2 pd = glm::normalize(glm::vec2(dir.x, dir.z) + glm::vec2(1e-6f, 0.0f));
    const float lat_want = a.run_side * float(a.run_dir);
    a.run_lat += std::clamp(lat_want - a.run_lat, -1.2f * dt, 1.2f * dt);
    if (dt <= 0.0f) a.run_lat = lat_want;
    a.pos = p + glm::vec3(-pd.y, 0.0f, pd.x) * a.run_lat;
    const float want = yaw_of(f);
    a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(want - a.yaw), -3.0f * dt, 3.0f * dt));
    a.speed = v; a.pose = Pose::Run; a.style = 0;
}

void World::Impl::respawn(Agent& a) {
    // somebody new: a local, walking on to the site
    const uint8_t look = uint8_t(rng.pick(256));
    const Kind k = a.kind;
    const bool police = k == Kind::Car && a.cls == Police;      // (the road keeps its police)
    const bool speeder = k == Kind::Car && a.cls == Speeder;    // (... and its one who is far too fast)
    const bool was_bus = k == Kind::Car && a.bus;             // (a bus taken by a player: a new bus - bus_taken)
    const int officer = police ? a.officer : -1;              // (... and its officer: made once, in populate)
    a = Agent();
    if (officer >= 0 && size_t(officer) < agents.size()) {
        // (THE POLICE ON A CALL: the new car has the same officer - in it. It was lost here: a police car taken, towed or
        //  jammed came back without one, drove off from its next scene and left him walking after it. 2026-12-05 review)
        a.officer = officer;
        Agent& o = agents[size_t(officer)];
        if (o.gone <= 0.0f) { o.cm_state = 0; o.hidden = true; o.car = -1; o.act = 0; o.act_t = 0.0f; }
    }
    a.kind = k; a.look = look;
    if (k == Kind::Person) a.look = dressed(look, Local);
    if (k == Kind::Person) {
        a.role = Local;
        if (home_nodes > 0) { const int nd = rng.pick(home_nodes); a.pos = nodes[size_t(nd)].p; a.at_node = nd; }
    } else {
        a.cs = Cruise; a.pose = Pose::Drive; a.dir = rng.chance(0.5f) ? 1 : -1;
        a.s = rng.range(0.0f, std::max(road.length, 1.0f)); make_driver(a, police ? int(Police) : speeder ? int(Speeder) : -1); a.speed = a.v_want;
        if (was_bus) { a.bus = true; a.look = car_look(kTruck, look); a.cls = Slow; a.v_want = 15.0f; a.accel = 1.1f; a.side = 2.0f; a.gap_t = 1.9f; a.patience = 1e9f; a.speed = 0.0f; }
        // (not on top of the site, nor of another car)
        bool placed = false;
        for (int tries = 0; tries < 8 && !placed; ++tries) {
            bool clear = !(site && std::abs(wrap_s(a.s - s_in + 0.5f * road.length) - 0.5f * road.length) < 400.0f);
            for (const Agent& o : agents) if (&o != &a && o.kind == Kind::Car && o.gone <= 0.0f && o.cs == Cruise && std::abs(wrap_s(o.s - a.s + 0.5f * road.length) - 0.5f * road.length) < 40.0f) clear = false;
            if (clear && space) {                    // (nor on anything of another system's, nor where a player can see it appear: npc/vehicle_space.h)
                glm::vec3 p; glm::vec2 fw;
                if (lane_at(a, a.s, p, fw)) clear = !space->seen(p, 400.0f) && space->free(vs_box(vs_key_of(a), p, yaw_of(fw), 3.2f, 1.1f), 20.0f);
            }
            if (clear) { placed = true; break; }
            a.s = rng.range(0.0f, std::max(road.length, 1.0f));
        }
        car_on_road(a);
        if (!placed && space) { a.gone = 3.0f; a.hidden = true; a.pos.y -= 20000.0f; a.rear.y -= 20000.0f; }      // (no free place out of sight now: a little later)
    }
}

glm::vec3 World::Impl::bus_point(const Agent& b, float right, float fwd, float up) const {
    const glm::vec3 f(std::sin(b.yaw), 0.0f, -std::cos(b.yaw)), r(std::cos(b.yaw), 0.0f, std::sin(b.yaw));
    return b.pos + r * right + f * fwd + glm::vec3(0.0f, up, 0.0f);
}

glm::vec3 World::Impl::bus_seat(const Agent& b, int k) const {      // (tools/bus/make_bus.py: six rows of 2 + 2)
    static const float kX[4] = { -0.85f, -0.40f, 0.40f, 0.85f };
    return bus_point(b, kX[k % 4], 2.2f - 0.8f * float(k / 4), 1.06f);
}

int World::Impl::bus_stop_to_leave(int place, int other) const {
    float best = 1e18f; int at = bus_stop_of(place, 1);
    for (int dir : { 1, -1 }) {
        const float d = wrap_s((bus_stops[size_t(bus_stop_of(other, dir))].s - bus_stops[size_t(bus_stop_of(place, dir))].s) * float(dir));
        if (d < best) { best = d; at = bus_stop_of(place, dir); }
    }
    return at;
}

void World::Impl::bus_taken(Agent& c) {
    const int me = int(&c - agents.data());
    for (Agent& a : agents) {
        if (a.role != Commuter || a.cm_bus != me || a.gone > 0.0f) continue;
        if (a.cm_state != 1) {
            const glm::vec3 d = bus_door_out(c);
            a.pos = glm::vec3(d.x, ground_h ? ground_h(d.x, d.z) : c.pos.y, d.z);
            a.act = uint8_t(Act::None); a.act_t = 0.0f; a.pose = Pose::Stand; a.hidden = false;
        }
        const bool at_stop = c.bus_at >= 0 && a.cm_state != 1;
        if (at_stop) a.cm_place = bus_stops[size_t(c.bus_at)].place;
        a.cm_bus = -1; a.cm_seat = -1; a.cm_leg = 0;
        if (at_stop) { a.cm_state = 3; commuter_plan(a); } else a.cm_state = 5;
    }
    c.bus_seats = 0u; c.bus_last = c.bus_at; c.bus_at = -1; c.bus_wait = 0.0f; c.bus_dwell = 0.0f;
}

void World::Impl::bus_depart(Agent& c) {
    const int me = int(&c - agents.data());
    for (Agent& a : agents) {
        if (!bus_holder(a, me)) continue;
        if (a.cm_state == 1) {                                  // (not at the door yet: he stays, and waits for the next)
            c.bus_seats &= ~(1u << a.cm_seat); a.cm_bus = -1; a.cm_seat = -1; a.cm_state = 5; ++n_bus_left_behind;
        } else if (a.cm_state == 7) {                           // (on the step: in, and in his seat)
            a.cm_leg = 0; a.cm_state = 2; a.cm_t = 0.0f; a.act = uint8_t(Act::None); a.act_t = 0.0f;
            a.pos = bus_seat(c, a.cm_seat); a.yaw = c.yaw; a.pose = Pose::Sit;
        } else {                                                // (on his way out: out, by the door)
            const glm::vec3 d = bus_door_out(c);
            a.pos = glm::vec3(d.x, ground_h ? ground_h(d.x, d.z) : c.pos.y, d.z);
            a.act = uint8_t(Act::None); a.act_t = 0.0f; a.pose = Pose::Stand;
            c.bus_seats &= ~(1u << a.cm_seat);
            a.cm_place = bus_stops[size_t(c.bus_at >= 0 ? c.bus_at : a.cm_stop)].place;
            a.cm_bus = -1; a.cm_seat = -1; a.cm_leg = 0; a.cm_state = 3;
            commuter_plan(a);
        }
    }
    c.bus_last = c.bus_at; c.bus_at = -1; c.bus_wait = 0.0f; c.bus_dwell = 0.0f;
}

float World::Impl::bus_speed(Agent& c, float v, float dt, float& lat_want) {
    if (bus_stops.empty()) return v;
    const int me = int(&c - agents.data());
    if (c.bus_wait > 0.0f) {
        c.bus_wait -= dt; c.bus_dwell += dt;
        if (c.bus_wait <= 0.0f && c.bus_dwell < kBusDwellMax)
            for (const Agent& o : agents) if (bus_holder(o, me)) { c.bus_wait = 1.0f; break; }
        // (in a BAY it stands out of the lane: before it pulls out it lets by whoever comes up the lane behind it -
        //  within three seconds' drive - or is alongside; not for ever: twenty seconds over its longest stay)
        const float bay = c.bus_at >= 0 ? bus_stops[size_t(c.bus_at)].bay : 0.0f;
        if (c.bus_wait <= 0.0f && bay > 0.0f && c.bus_dwell < kBusDwellMax + 20.0f)
            for (const Agent& o : agents) {
                if (&o == &c || o.kind != Kind::Car || o.gone > 0.0f || o.dir != c.dir || (o.cs != Cruise && o.cs != Approach) || o.lat > c.lat - 1.5f) continue;
                const float back = wrap_s((c.s - o.s) * float(c.dir));
                if (back < 14.0f + 3.0f * std::max(o.speed, 0.0f) || back > road.length - 14.0f) { c.bus_wait = 0.5f; break; }
            }
        if (c.bus_wait <= 0.0f) bus_depart(c);
        lat_want = kLane + 1.0f + bay;
        c.bus_held = 0.0f;
        return 0.0f;
    }
    float to = 1e18f; int next = -1;
    for (size_t i = 0; i < bus_stops.size(); ++i) {
        if (bus_stops[i].dir != c.dir || int(i) == c.bus_last) continue;
        float d = wrap_s((bus_stops[i].s - c.s) * float(c.dir));
        if (d > road.length - 12.0f) d = 0.0f;                  // (a little past it: here will do)
        if (d < to) { to = d; next = int(i); }
    }
    // (how long it has stood where it would drive: short of its stop, or anywhere)
    c.bus_held = std::abs(c.speed) < 0.3f && v < 0.5f ? c.bus_held + dt : 0.0f;
    if (next >= 0 && (to < 1.5f || (to < 40.0f && c.bus_held > kBusHeldStop)) && std::abs(c.speed) < 0.8f) {
        c.bus_wait = kBusDwell; c.bus_dwell = 0.0f; c.bus_at = next; c.bus_held = 0.0f;
        lat_want = kLane + 1.0f + bus_stops[size_t(next)].bay;
        return 0.0f;
    }
    // (2026-12-01, "no ghosting. Never.": it no longer drives on THROUGH what holds it. Stood kBusStuck s with
    //  nobody near, it is put on along its lane past the hold-up, where there is room and nobody can see; in
    //  sight it waits - the traffic's own rules and the guard (npc/vehicle_space.h) clear the way)
    if (c.bus_held > kBusStuck && !watched(c.pos, 250.0f)) {
        for (float d = 20.0f; d < 600.0f; d += 10.0f) {
            glm::vec3 p; glm::vec2 fw;
            if (!lane_at(c, c.s + d * float(c.dir), p, fw)) break;
            if (watched(p, 250.0f)) continue;
            bool room = true;
            if (space) room = space->free(vs_box(vs_key_of(c), p, yaw_of(fw), kCarKind[car_kind(c.look)].half_l, kCarKind[car_kind(c.look)].half_w), 1.5f);
            else for (const Agent& o : agents) if (&o != &c && o.kind == Kind::Car && o.gone <= 0.0f && glm::distance(o.pos, p) < 14.0f) room = false;
            if (!room) continue;
            c.s = wrap_s(c.s + d * float(c.dir)); car_on_road(c);
            c.lat = c.lat_cmd = kLane; c.speed = 0.0f; c.ov = 0; c.bus_held = 0.0f; ++n_bus_pushed;
            vs_publish(c);
            break;
        }
    }
    if (next < 0) return v;
    lat_want = kLane + 1.0f * (1.0f - std::clamp((to - 15.0f) / 50.0f, 0.0f, 1.0f));      // (in to the kerb)
    // (a bay: across into it as its taper begins - 24 m before the stop, the bus's nose 6 m ahead of its middle -,
    //  asked all the way in 12 m out: it steers at a point ahead of it and is slow by then, the last metres add little)
    if (const float bay = bus_stops[size_t(next)].bay; bay > 0.0f) lat_want = kLane + (1.0f + bay) * (1.0f - std::clamp((to - 12.0f) / 26.0f, 0.0f, 1.0f));
    return std::min(v, std::sqrt(2.0f * 1.1f * std::max(to - 0.6f, 0.0f)) + 0.35f);
}

bool World::Impl::walk_ground(Agent& a, glm::vec3 to, float dt, float v) {
    glm::vec2 p(a.pos.x, a.pos.z);
    const glm::vec2 d = glm::vec2(to.x, to.z) - p;
    const float dl = glm::length(d);
    if (dl < 0.25f) { a.speed = 0.0f; a.walk_v = 0.0f; a.pose = Pose::Stand; return true; }
    a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(yaw_of(d / dl) - a.yaw), -3.5f * dt, 3.5f * dt));
    a.walk_v += std::clamp(std::min(v, 0.4f + dl * 1.5f) - a.walk_v, -3.0f * dt, 2.2f * dt);
    if (crossings) {      // (a zebra: npc/crossing.h)
        const glm::vec2 f(std::sin(a.yaw), -std::cos(a.yaw));
        if (!cross_ok(a, a.pos + glm::vec3(f.x, 0.0f, f.y) * std::max(a.walk_v * dt, 0.35f))) { a.walk_v = 0.0f; a.speed = 0.0f; a.pose = Pose::Stand; return false; }
        if (crossings->on_road(a.pos)) a.walk_v = std::max(a.walk_v, std::min(kCxWalk, 0.4f + dl * 1.5f));
    }
    p += glm::vec2(std::sin(a.yaw), -std::cos(a.yaw)) * (a.walk_v * dt);
    a.pos = glm::vec3(p.x, stop_floor(p, ground_h ? ground_h(p.x, p.y) : to.y), p.y);
    a.speed = a.walk_v; a.pose = Pose::Walk; a.style = 0;
    return false;
}

bool World::Impl::cross_ok(const Agent& a, glm::vec3 to) {
    return !crossings || crossings->may_step(0x10000u + uint32_t(&a - agents.data()), a.pos, to);
}

float World::Impl::stop_floor(glm::vec2 p, float h) const {
    for (const BusStop& st : bus_stops) {
        const glm::vec2 q = p - glm::vec2(st.kerb.x, st.kerb.z);
        const float along = glm::dot(q, st.fwd), back = glm::dot(q, glm::vec2(-st.fwd.y, st.fwd.x));
        if (std::abs(along) < 4.5f && back > -0.1f && back < 3.4f) h = std::max(h, st.kerb.y + 0.14f);
    }
    return h;
}

bool World::Impl::walk_in_bus(Agent& a, glm::vec3 to, float dt) {
    const glm::vec3 d = to - a.pos;
    const float dl = glm::length(d);
    if (dl < 0.08f) { a.pos = to; a.speed = 0.0f; return true; }
    const float st = std::min(0.85f * dt, dl);
    a.pos += d / dl * st;
    if (glm::length(glm::vec2(d.x, d.z)) > 0.05f) a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(yaw_of(glm::vec2(d.x, d.z)) - a.yaw), -4.0f * dt, 4.0f * dt));
    a.speed = 0.85f; a.pose = Pose::Walk; a.style = 0;
    return false;
}

// The way of a place that begins nearest a stop of it (bus_routes), and walking it: point after point, forward (to where he
// goes) or back (to the stop). True at its end.
const std::vector<glm::vec3>* World::Impl::bus_route(int place, int stop) const {
    if (place < 0 || size_t(place) >= bus_routes.size() || stop < 0 || size_t(stop) >= bus_stops.size()) return nullptr;
    const std::vector<glm::vec3>* best = nullptr; float bd = 1e30f;
    for (const auto& r : bus_routes[size_t(place)]) {
        if (r.size() < 2) continue;
        const float d = glm::distance(glm::vec2(r.front().x, r.front().z), glm::vec2(bus_stops[size_t(stop)].kerb.x, bus_stops[size_t(stop)].kerb.z));
        if (d < bd) { bd = d; best = &r; }
    }
    return best;
}
bool World::Impl::walk_route(Agent& a, const std::vector<glm::vec3>& R, bool forward, float dt) {
    const int n = int(R.size());
    if (a.cm_leg <= 0) {      // (begun from wherever he is: the way's point nearest him - one whom the bus left behind is at the stop, not at the doors)
        a.cm_leg = 0; float bd = 1e30f;
        for (int k = 0; k < n; ++k) { const glm::vec3& w = R[size_t(forward ? k : n - 1 - k)]; const float d = glm::distance(glm::vec2(w.x, w.z), glm::vec2(a.pos.x, a.pos.z)); if (d < bd) { bd = d; a.cm_leg = k; } }
        a.cm_leg = std::max(a.cm_leg, 1);
    }
    while (a.cm_leg < n) {
        const glm::vec3& w = R[size_t(forward ? a.cm_leg : n - 1 - a.cm_leg)];
        const float d = glm::distance(glm::vec2(w.x, w.z), glm::vec2(a.pos.x, a.pos.z));
        if (d < (a.cm_leg + 1 < n ? 1.1f : 0.4f)) { ++a.cm_leg; continue; }
        walk_ground(a, w, dt, 1.4f);
        return false;
    }
    return true;
}

void World::Impl::commuter_plan(Agent& a) {      // (he has arrived at cm_place: where his work is there, and where he waits afterwards)
    if (bus_places() > 2) { a.cm_to = int(hrng.pick(uint32_t(bus_places() - 1))); if (a.cm_to >= a.cm_place) ++a.cm_to; } else a.cm_to = 1 - a.cm_place;
    const int st = bus_stop_to_leave(a.cm_place, a.cm_to);
    const BusStop& ns = bus_stops[size_t(st)];
    const float ang = hrng.range(0.0f, 2.0f * kPi), rr = hrng.range(1.0f, 7.0f);
    a.cm_work = ns.dest + glm::vec3(std::cos(ang) * rr, 0.0f, std::sin(ang) * rr);
    a.cm_stop = st;
    // Where he waits: on the stop's paved strip (tools/bus/make_bus.py stop(): its top 0.14 m
    // above the ground at the kerb's middle - he stood sunk in it at the ground's height), in
    // front of the shelter or under its roof clear of the bench, the glass ends at 2 m either
    // side, the bin and the sign post (both 2.9 .. 3.2 m along).
    // (not in another's body: a few tries for a spot 0.75 m from those who wait there already)
    for (int k = 0; k < 12; ++k) {
        const float back = hrng.range(0.5f, 2.1f), along = hrng.range(-1.0f, 1.0f) * (back > 1.35f ? 1.75f : 2.6f);
        a.cm_spot = ns.kerb + glm::vec3(ns.fwd.x, 0.0f, ns.fwd.y) * along + glm::vec3(-ns.fwd.y, 0.0f, ns.fwd.x) * back;
        bool clear = true;
        for (const Agent& o : agents)
            if (&o != &a && o.role == Commuter && o.cm_stop == st && glm::distance(glm::vec2(o.cm_spot.x, o.cm_spot.z), glm::vec2(a.cm_spot.x, a.cm_spot.z)) < 0.75f) { clear = false; break; }
        if (clear) break;
    }
    a.cm_spot.y = stop_floor(glm::vec2(a.cm_spot.x, a.cm_spot.z), ground_h ? ground_h(a.cm_spot.x, a.cm_spot.z) : ns.kerb.y);
}

void World::Impl::step_commuter(Agent& a, float dt) {
    if (bus_stops.size() < 4) { a.hidden = true; return; }
    const int me = int(&a - agents.data());
    if (a.gone > 0.0f) {                                    // (shot: after a while somebody new waits at that stop)
        a.gone -= dt;
        if (a.gone <= 0.0f) { if (a.cm_bus >= 0 && a.cm_seat >= 0) agents[size_t(a.cm_bus)].bus_seats &= ~(1u << a.cm_seat); a.cm_bus = -1; a.cm_seat = -1; a.look = dressed(uint8_t(hrng.pick(256)), Commuter); a.cm_state = 0; a.pos = a.cm_spot; a.hidden = false; a.act = uint8_t(Act::None); }
        return;
    }
    const BusStop& st = bus_stops[size_t(a.cm_stop)];
    switch (a.cm_state) {
    case 0: {       // waiting: looking up the road the bus comes down
        a.pose = Pose::Stand; a.speed = 0.0f; a.walk_v = 0.0f; a.style = 0;
        a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(yaw_of(-st.fwd + glm::vec2(-st.fwd.y, st.fwd.x) * -0.5f) - a.yaw), -2.0f * dt, 2.0f * dt));
        for (size_t b = 0; b < agents.size(); ++b) {
            Agent& bus = agents[b];
            if (!bus.bus || bus.bus_at != a.cm_stop || bus.bus_wait < 4.0f || bus.bus_dwell > kBusDwellMax - 12.0f || bus.gone > 0.0f) continue;      // (not when it is about to go)
            for (int k = 0; k < kBusSeats; ++k) {
                if (k % 4 >= 2 && k / 4 == 0) continue;                 // (the door's place has no seats)
                if (bus.bus_seats & (1u << k)) continue;
                bus.bus_seats |= 1u << k; a.cm_bus = int(b); a.cm_seat = k; a.cm_state = 1; a.cm_t = 0.9f * float(me % 7);
                break;
            }
            break;
        }
        break; }
    case 1: {       // to the door (each a moment after the last)
        Agent& bus = agents[size_t(a.cm_bus)];
        if (!bus.bus || bus.bus_at != a.cm_stop) { bus.bus_seats &= ~(1u << a.cm_seat); a.cm_state = 5; a.cm_bus = -1; break; }      // (it left without him)
        { a.ped = true; a.ped_at = a.pos; }
        if (a.cm_t > 0.0f) { a.cm_t -= dt; break; }
        // (at the door is within 0.9 m of it: several make for the same point there and keep_apart
        //  holds them a body's width from each other - "within 0.25 m" left some circling it for
        //  good, and the bus waited for them, and the buses behind it)
        {
            const glm::vec3 door = bus_door_out(bus);
            if (glm::distance(glm::vec2(a.pos.x, a.pos.z), glm::vec2(door.x, door.z)) < 0.9f || walk_ground(a, door, dt)) { a.cm_state = 7; a.cm_leg = 0; }
        }
        break; }
    case 7: {       // up the step and in, along the aisle to his row, then down on the seat
        Agent& bus = agents[size_t(a.cm_bus)];
        const glm::vec3 row = bus_aisle(bus, a.cm_seat);
        if (a.cm_leg == 0) { if (walk_in_bus(a, bus_door_in(bus), dt)) a.cm_leg = 1; }
        else if (a.cm_leg == 1) { if (walk_in_bus(a, row, dt)) { a.cm_leg = 0; a.cm_state = 2; a.cm_t = 0.0f; a.act = uint8_t(Act::SitDown); a.act_t = 0.0f; a.pos = bus_aisle(bus, a.cm_seat); a.aim = bus_seat(bus, a.cm_seat); a.yaw = bus.yaw; a.pose = Pose::Stand; } }
        break; }
    case 2: {       // riding: in his seat, carried
        Agent& bus = agents[size_t(a.cm_bus)];
        a.yaw = bus.yaw; a.style = 0; a.speed = 0.0f; a.walk_v = 0.0f;
        // (sitting down as at the station - 2026-12-02: the act was played with the body already ON the seat in the
        //  seat pose and View::aim stale, so the renderer showed the seat pose at once - the body put 0.4 - 0.85 m
        //  sideways into the seat in one frame - and warped the clip to wherever aim pointed: standing in the aisle
        //  beside the row, the seat aimed at, then on it)
        if (a.act == uint8_t(Act::SitDown)) {
            a.pos = bus_aisle(bus, a.cm_seat); a.aim = bus_seat(bus, a.cm_seat); a.pose = Pose::Stand;
            a.act_t += dt;
            if (a.act_t >= kActTime[int(Act::SitDown)]) { a.act = uint8_t(Act::None); a.act_t = 0.0f; a.pose = Pose::Sit; a.pos = a.aim; }
            break;
        }
        a.pos = bus_seat(bus, a.cm_seat); a.pose = Pose::Sit;
        if (bus.bus_at >= 0 && bus_stops[size_t(bus.bus_at)].place == a.cm_to) {
            a.cm_t += dt;
            if (a.cm_t > 0.6f + 1.1f * float(a.cm_seat / 4)) { a.cm_state = 6; a.cm_leg = 0; a.act = uint8_t(Act::StandUp); a.act_t = 0.0f; a.aim = a.pos; a.pos = bus_aisle(bus, a.cm_seat); a.pose = Pose::Stand; }       // (the front rows first)
        } else a.cm_t = 0.0f;
        break; }
    case 6: {       // up from the seat, along the aisle, down the step and out
        Agent& bus = agents[size_t(a.cm_bus)];
        if (a.act == uint8_t(Act::StandUp)) {
            a.pos = bus_aisle(bus, a.cm_seat); a.aim = bus_seat(bus, a.cm_seat); a.yaw = bus.yaw; a.pose = Pose::Stand;
            a.act_t += dt;
            if (a.act_t >= kActTime[int(Act::StandUp)]) { a.act = uint8_t(Act::None); a.act_t = 0.0f; }
            break;
        }
        if (a.cm_leg == 0) { if (walk_in_bus(a, bus_door_in(bus), dt)) a.cm_leg = 1; }
        else if (walk_in_bus(a, bus_door_out(bus) + glm::vec3(0.0f, (ground_h ? ground_h(bus_door_out(bus).x, bus_door_out(bus).z) : bus.pos.y) - bus.pos.y, 0.0f), dt)) {
            bus.bus_seats &= ~(1u << a.cm_seat);
            a.cm_place = bus_stops[size_t(bus.bus_at >= 0 ? bus.bus_at : a.cm_stop)].place;
            a.cm_from = bus.bus_at >= 0 ? bus.bus_at : a.cm_stop;
            a.cm_bus = -1; a.cm_seat = -1; a.cm_leg = 0; a.cm_state = 3;
            commuter_plan(a);
        }
        break; }
    case 3:         // to his work at this end
        { a.ped = true; a.ped_at = a.pos; }
        // (a place with a way of its own - the shopping centre: along the pavement and over the zebras to its doors, and in)
        if (const std::vector<glm::vec3>* R = bus_route(a.cm_place, a.cm_from)) {
            if (walk_route(a, *R, true, dt)) { a.cm_state = 4; a.cm_leg = 0; a.cm_t = hrng.range(90.0f, 240.0f); a.style = 0; if (size_t(a.cm_place) < bus_inside.size() && bus_inside[size_t(a.cm_place)]) a.hidden = true; }
            break;
        }
        if (walk_ground(a, a.cm_work, dt)) { a.cm_state = 4; a.cm_t = hrng.range(50.0f, 140.0f); a.style = (me & 1) ? 6 : 0; }
        break;
    case 4:         // at work
        a.pose = Pose::Stand; a.speed = 0.0f; a.cm_t -= dt;
        if (a.cm_t <= 0.0f) { a.cm_state = 5; a.style = 0; a.cm_leg = 0; a.hidden = false; }
        break;
    default:        // to the stop for the way back
        { a.ped = true; a.ped_at = a.pos; }
        if (const std::vector<glm::vec3>* R = bus_route(a.cm_place, a.cm_stop); R && a.cm_leg >= 0) {
            if (!walk_route(a, *R, false, dt)) break;
            a.cm_leg = -1;      // (off the way's end: the last steps to his place at the stop)
        }
        if (walk_ground(a, a.cm_spot, dt)) { a.cm_state = 0; a.cm_leg = 0; }
        break;
    }
}

void World::Impl::step_hiker(Agent& a, float dt) {

    if (a.gone > 0.0f) { a.gone -= dt; if (a.gone <= 0.0f) { a.hk_on = false; a.look = dressed(uint8_t(hrng.pick(256)), Hiker); } return; }
    if (!ground_h || eyes.empty()) { a.hidden = true; a.hk_on = false; return; }
    auto ok = [&](float x, float z) { return !ground_ok || ground_ok(x, z); };
    float dn = 1e9f;
    for (const glm::vec3& e : eyes) dn = std::min(dn, glm::distance(glm::vec2(e.x, e.z), glm::vec2(a.pos.x, a.pos.z)));
    if (!a.hk_on || dn > 460.0f) {
        a.hidden = true; a.hk_on = false; a.speed = 0.0f; a.walk_v = 0.0f; a.pose = Pose::Stand;
        a.hk_wait -= dt;
        if (a.hk_wait > 0.0f) return;
        a.hk_wait = 1.5f;                      // (one try now and then: no searching every step)
        const glm::vec3& e = eyes[size_t(hrng.pick(int(eyes.size())))];
        const float ang = hrng.range(0.0f, 2.0f * kPi), r = hrng.range(110.0f, 280.0f);
        const float x = e.x + std::cos(ang) * r, z = e.z + std::sin(ang) * r;
        if (!ok(x, z)) return;
        // (its first way leads past the player, within a hundred metres: a hiker is somebody one meets)
        const float pa = hrng.range(0.0f, 2.0f * kPi), pr = hrng.range(15.0f, 100.0f);
        a.pos = glm::vec3(x, ground_h(x, z), z);
        a.hk_goal = glm::vec2(e.x + std::cos(pa) * pr, e.z + std::sin(pa) * pr);
        a.yaw = yaw_of(a.hk_goal - glm::vec2(x, z));
        a.hk_on = true; a.hidden = false; a.hk_wait = 0.0f; a.style = 0; a.item = 0;
        return;
    }
    if (a.hk_wait > 0.0f) {                    // (a rest: standing, looking round)
        a.hk_wait -= dt; a.pose = Pose::Stand; a.speed = 0.0f; a.walk_v = 0.0f;
        a.pos.y = ground_h(a.pos.x, a.pos.z);
        return;
    }
    glm::vec2 p(a.pos.x, a.pos.z);
    const glm::vec2 to = a.hk_goal - p;
    const float dl = glm::length(to);
    if (dl < 4.0f) {
        const float ga = hrng.range(0.0f, 2.0f * kPi);
        a.hk_goal = p + glm::vec2(std::cos(ga), std::sin(ga)) * hrng.range(250.0f, 700.0f);
        a.hk_wait = hrng.range(4.0f, 14.0f);
        return;
    }
    const glm::vec2 want = to / dl;
    // (the way ahead barred: the nearest heading to either side that is not, up to 1.5 rad off)
    glm::vec2 d = want; bool found = false;
    for (int k = 0; k < 7 && !found; ++k) {
        const float t = k == 0 ? 0.0f : 0.5f * float((k + 1) / 2) * ((k & 1) ? 1.0f : -1.0f);
        const glm::vec2 c(want.x * std::cos(t) - want.y * std::sin(t), want.x * std::sin(t) + want.y * std::cos(t));
        if (ok(p.x + c.x * 2.5f, p.y + c.y * 2.5f) && ok(p.x + c.x * 7.0f, p.y + c.y * 7.0f)) { d = c; found = true; }
    }
    if (!found) { a.hk_goal = p - want * hrng.range(200.0f, 500.0f); a.hk_wait = 2.0f; return; }      // (a dead end: back the way it came)
    a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(yaw_of(d) - a.yaw), -2.5f * dt, 2.5f * dt));
    const float v = 1.25f * (0.9f + 0.2f * float(a.look & 7u) / 7.0f);
    a.walk_v += std::clamp(v - a.walk_v, -3.0f * dt, 2.2f * dt);
    p += glm::vec2(std::sin(a.yaw), -std::cos(a.yaw)) * (a.walk_v * dt);
    a.pos = glm::vec3(p.x, ground_h(p.x, p.y), p.y);
    a.speed = a.walk_v; a.pose = Pose::Walk; a.style = 0;
    if (hrng.chance(dt / 90.0f)) a.hk_wait = hrng.range(5.0f, 18.0f);
}

void World::Impl::step_person(Agent& a, float dt) {
    if (a.asleep) return;                  // (of an added site nobody is near: not there)
    if (a.fight || a.fight_back) {         // (IN A FIGHT - World::fight: where the fight sends him; let go, back to where it took him from)
        const glm::vec3 to = a.fight ? a.fight_to : a.fight_home;
        const float v = a.fight ? a.fight_v : 1.3f;
        const glm::vec2 d(to.x - a.pos.x, to.z - a.pos.z);
        const float dist = glm::length(d);
        a.act = 0;
        if (v > 0.0f && dist > 0.25f) {
            const glm::vec2 u = d / dist;
            const float st = std::min(v * dt, dist);
            glm::vec3 next = a.pos + glm::vec3(u.x, 0.0f, u.y) * st;
            // (on the open land: its height, no climbing more than a step; on a floor - away from the land's height - level)
            bool ok = true;
            if (ground_h) {
                const float g0 = ground_h(a.pos.x, a.pos.z), g1 = ground_h(next.x, next.z);
                if (std::abs(g0 - a.pos.y) < 0.5f) { next.y = g1; ok = std::abs(g1 - a.pos.y) <= 1.0f + 0.4f * st; }      // (a step: as an officer's, npc/officer_scene.h kOfficerStep)
            }
            if (ok && solid && solid(next, 0.35f)) ok = false;
            if (ok) { a.pos = next; a.pose = v > 2.2f ? Pose::Run : Pose::Walk; a.speed = a.walk_v = v; a.yaw = yaw_of(u); }
            else { a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; if (!a.fight) { a.fight_back = false; a.style = a.fight_home_style; } }      // (on his way back and barred: his day goes on from here)
        } else {
            a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f;
            if (a.fight) {
                const glm::vec2 f(a.fight_face.x - a.pos.x, a.fight_face.z - a.pos.z);
                if (glm::dot(f, f) > 0.01f) a.yaw += std::clamp(std::remainder(yaw_of(f) - a.yaw, 6.2831853f), -4.0f * dt, 4.0f * dt);
            } else { a.yaw = a.fight_home_yaw; a.style = a.fight_home_style; a.fight_back = false; }      // (home: his day goes on)
        }
        // (a soldier who stands in the fight holds his rifle at the ready as a guard at his post: the renderer's kStyleGuard)
        if (a.fight && dress_of(a.look) == Dress::Soldier) a.style = a.pose == Pose::Stand ? kStyleGuard : uint8_t(0);
        a.mood = a.fight && a.fight_crouch && a.pose == Pose::Stand ? Mood::Hide : Mood::Calm;
        a.manner = 0;
        return;
    }
    if (a.talk_hold) {                     // (TALKING to a player - World::hold: where it is, turned to him at a person's pace; what it was doing waits)
        a.pose = Pose::Stand; a.speed = 0.0f; a.walk_v = 0.0f;
        const glm::vec2 d(a.talk_to.x - a.pos.x, a.talk_to.z - a.pos.z);
        if (glm::dot(d, d) > 0.01f) a.yaw += std::clamp(std::remainder(yaw_of(d) - a.yaw, 6.2831853f), -2.6f * dt, 2.6f * dt);
        return;
    }
    if (a.aside > 0.0f) {                // (STEPPING ASIDE for a car that waits: off its way, a moment there, then on with what it did)
        a.aside -= dt;
        if (a.aside_go > 0.0f && a.act == 0 && a.pose != Pose::Sit) {
            const float d = std::min(1.3f * dt, a.aside_go);
            a.pos.x += a.aside_dir.x * d; a.pos.z += a.aside_dir.y * d; a.aside_go -= d;
            // (turned toward it at the walkers' rate - walkpath::steer_yaw - not swung round in one step; 2026-12-11)
            static const bool kOldAside = std::getenv("VIBE_OLD_TURNS") != nullptr;      // VIBE_OLD_TURNS=1: as before 2026-12-11 (to compare)
            if (kOldAside) a.yaw = yaw_of(a.aside_dir); else
            a.yaw = walkpath::steer_yaw(a.yaw, a.yaw_rate, yaw_of(a.aside_dir), std::min(dt, 0.2f), kTurnRun, 10.0f); a.pose = Pose::Walk; a.speed = 1.3f; a.walk_v = 1.3f;
            return;
        }
        if (a.pose == Pose::Walk) { a.pose = Pose::Stand; a.speed = 0.0f; a.walk_v = 0.0f; }
        if (a.aside > 0.0f) return;
    }
    if (a.role == Officer) { step_officer(a, dt); return; }      // (THE POLICE ON A CALL)
    if (crowd_step(a, dt)) return;         // (THE CROWD has it: running, hiding, looking, standing round a body)
    if (a.role == Hiker) { step_hiker(a, dt); return; }
    if (a.role == Commuter) { step_commuter(a, dt); return; }
    if (a.zone && a.gone > 0.0f) {         // (shot: after a while somebody new is at that place)
        a.gone -= dt;
        if (a.gone <= 0.0f) {
            a.look = dressed(uint8_t(zrng.pick(256)), a.role);
            // (the site's own dress, as when he was made - a quarry worker's successor came back a visitor in plain clothes)
            if (std::find(worker_zones.begin(), worker_zones.end(), a.zone) != worker_zones.end()) a.look = uint8_t((a.look & 0x8F) | (uint8_t(Dress::Worker) << 4));
            if (std::find(medic_zones.begin(), medic_zones.end(), a.zone) != medic_zones.end()) a.look = uint8_t((a.look & 0x8F) | (uint8_t(Dress::Medic) << 4));
            a.pos.y += 20000.0f; zone_start(a);
        }
        return;
    }
    if (a.gone > 0.0f) { a.gone -= dt; if (a.gone <= 0.0f) respawn(a); return; }
    if (a.leave > 0.0f) {                  // (put out of a car out on the road - put_out: there is nowhere to walk to)
        a.leave -= dt; a.pose = Pose::Stand; a.speed = 0.0f;
        if (a.leave <= 0.0f) { a.hidden = true; a.gone = 45.0f; a.pos.y -= 20000.0f; }
        return;
    }
    if (a.role == Runner) { step_runner(a, dt); return; }
    if (a.role == Bather && !a.asleep && beach_step(a)) return;      // (THE BEACH: at home until his hour comes)
    if (a.hidden) { if (a.car >= 0) { a.pos = agents[size_t(a.car)].pos; a.yaw = agents[size_t(a.car)].yaw; } return; }
    if (a.tasks.empty()) think(a);
    if (a.tasks.empty()) return;
    Task& t = a.tasks.back();
    switch (t.type) {
    case GoNode: {
        // (the people of a site that walks by the navmesh: World::set_nav, nav_walk below - unless it gave no way)
        if (nav && t.step != 9 && a.zone < 64 && ((nav_zones >> a.zone) & 1u) && a.route.empty()) { if (nav_walk(a, t, dt)) break; }
        if (a.route.empty()) {
            if (a.at_node < 0) a.at_node = nearest_node(a.pos);
            if (a.at_node == t.a || t.a < 0) { a.tasks.pop_back(); break; }
            a.route = route(a.at_node, t.a);
            if (a.route.empty()) { a.tasks.pop_back(); break; }      // (no way there: give it up)
            // (not standing on the graph: first to the node it is nearest)
            if (glm::distance(a.pos, nodes[size_t(a.at_node)].p) > 0.5f) a.route.push_back(a.at_node);
            drop_plan(a);
        }
        // (the graph's way as a curve through its nodes - npc/walk_path.h: no stop and turn at every node)
        if (!a.wp_on) {
            std::vector<glm::vec3> c;
            for (size_t i = a.route.size(); i-- > 0;) c.push_back(nodes[size_t(a.route[i])].p);
            plan_walk(a, c, 0);
        }
        if (!follow_plan(a, dt)) {      // (no curve to be made of it - he stands on the node: as before, straight at it)
            bool arrived = false;
            walk_toward(a, nodes[size_t(a.route.back())].p, dt, arrived, 0.4f);
            if (arrived) { a.at_node = a.route.back(); a.route.pop_back(); if (a.route.empty()) a.tasks.pop_back(); }
        }
        break; }
    case GoPoint: {
        if (!a.wp_on) plan_walk(a, {}, 0);
        if (!follow_plan(a, dt)) {      // (no curve to be made of it: straight at it, as before)
            bool arrived = false;
            walk_toward(a, t.p, dt, arrived, 0.1f);
            if (arrived) a.tasks.pop_back();
        }
        break; }
    case Sit: {
        // Sitting down: round to the way the seat faces, then the act of sitting down (the
        // renderer plays it: it stands where it stood and the body goes back and down on
        // to the seat), then it sits. Getting up: the act of standing up, back at the place
        // it sat down from.
        if (a.pose != Pose::Sit && a.act != uint8_t(Act::StandUp) && a.act != uint8_t(Act::PickUp)) {
            a.walk_v = 0.0f; a.speed = 0.0f; a.pose = Pose::Stand;
            if (a.act == 0 || a.act == uint8_t(Act::PutDown)) {
                if (a.act == 0 && !turn_to(a, t.yaw, dt)) break;
                // (what it carries first goes on the table, the desk or the bench beside it)
                if (a.act == 0 && a.item) { a.act = uint8_t(Act::PutDown); a.act_t = 0.0f; a.aim = seat_place(t.a, t.p, t.yaw); }
                if (a.act == uint8_t(Act::PutDown)) {
                    a.yaw = t.yaw; a.act_t += dt;
                    if (a.act_t < kActTime[int(Act::PutDown)]) break;
                    a.placed = a.item; a.item = 0;
                }
                a.act = uint8_t(Act::SitDown); a.act_t = 0.0f; a.from = a.pos; a.aim = t.p;
            }
            a.yaw = t.yaw;
            a.act_t += dt;
            if (a.act_t < kActTime[int(Act::SitDown)]) break;
            a.act = 0; a.act_t = 0.0f;
            a.pose = Pose::Sit; a.pos = t.p;
        }
        // (how it sits: at the bar on a stool; at a table eating or talking; plain on a bench)
        if (a.pose == Pose::Sit && t.a >= 0) {
            const std::string& k = seats[size_t(t.a)].kind;
            a.style = k == "sunbed" ? 5 : k == "towel" ? 6 : k == "stool" ? 1 :(k == "booth" || k == "chair" || k == "picnic") ? uint8_t(2 + ((a.look >> 3) & 1)) : k == "desk" ? 4 : k == "meet" ? 3 : 0;
            // (at a desk: where its keyboard is - the renderer puts the hands there)
            if (a.act == 0 && seats[size_t(t.a)].has_aim) a.aim = seats[size_t(t.a)].aim;
        }
        if (a.act == uint8_t(Act::PickUp)) {                   // (up, and what it set down taken again)
            a.pose = Pose::Stand; a.pos = a.from; a.yaw = t.yaw; a.speed = 0.0f;
            a.act_t += dt;
            if (a.act_t < kActTime[int(Act::PickUp)]) break;
            a.act = 0; a.act_t = 0.0f; a.item = a.placed; a.placed = 0;
            if (a.seat >= 0 && seats[size_t(a.seat)].user == int(&a - agents.data())) seats[size_t(a.seat)].user = -1;
            a.seat = -1;
            a.tasks.pop_back();
            if (a.tasks.empty()) release(a);
            break;
        }
        if (a.act == uint8_t(Act::StandUp)) {
            a.pose = Pose::Stand; a.pos = a.from; a.yaw = t.yaw; a.speed = 0.0f;
            a.act_t += dt;
            if (a.act_t < kActTime[int(Act::StandUp)]) break;
            a.act = 0; a.act_t = 0.0f;
            // VIBE_TEST_RESIT=<s>: whoever gets up sits straight down again on the same seat and gets up after <s> seconds
            // seated, over and over (captures of sitting down and getting up - 2026-12-08)
            if (kResit > 0.0f && t.a >= 0) { t.time = kResit; break; }
            if (a.placed && (a.zone ? zrng : rng).chance(0.75f)) { a.act = uint8_t(Act::PickUp); a.act_t = 0.0f; a.aim = seat_place(t.a, t.p, t.yaw); break; }
            a.placed = 0;
            if (a.seat >= 0 && seats[size_t(a.seat)].user == int(&a - agents.data())) seats[size_t(a.seat)].user = -1;
            a.seat = -1;
            a.tasks.pop_back();
            if (a.tasks.empty()) release(a);
            break;
        }
        a.pos = t.p; a.yaw = t.yaw; a.speed = 0.0f;
        t.time -= dt;
        if (kResit > 0.0f) t.time = std::min(t.time, kResit);
        // ONE COMMITTED STAY (2026-12-02, the owner: "somebody sitting down twice"). What comes next is
        // decided BEFORE getting up: somebody whose next choice would be this same seat again (a local's
        // own seat, a desk worker's desk) stays on it - before, half of all sit-downs at the station and
        // the pavilion were somebody who had just got up sitting straight down again on the same seat
        // (tests/test_npc.cpp "[transitions]"). Who does get up does not sit on it again for kResitGap.
        if (t.time <= 0.0f && a.tasks.size() == 1 && t.a >= 0 && kResit <= 0.0f) {
            float more = 0.0f;
            if (stays_on(a, t.a, more)) t.time = more;
        }
        if (t.time <= 0.0f) {
            a.left_seat = t.a; a.left_at = clock;
            // (where it gets up to: where it sat down from - or, if it began the world seated, in front of the seat)
            if (t.a >= 0 && glm::distance(a.from, t.p) > 1.6f) {
                const glm::vec3 np = nodes[size_t(std::max(seats[size_t(t.a)].node, 0))].p;
                a.from = seat_stand_point(t.a); a.from.y = np.y;
            }
            if (t.a >= 0) a.at_node = seats[size_t(t.a)].node;
            a.act = uint8_t(Act::StandUp); a.act_t = 0.0f; a.aim = t.p;
            // (on its feet at the place it gets up to in the SAME step, as every act has it - 2026-12-02: for one step
            //  the view said "seated, getting up", which the renderer showed as the bare seat pose between the seat's
            //  clip and the getting-up clip: the body dropped into the seat and back, hips at 13 - 32 m/s)
            a.pose = Pose::Stand; a.pos = a.from; a.yaw = t.yaw;
        }
        break; }
    case DoAct: {
        // (getting out of a car, or into one: it stands by the door meanwhile)
        if (a.act != uint8_t(t.a)) { a.act = uint8_t(t.a); a.act_t = 0.0f; a.aim = t.p; }
        a.pose = Pose::Stand; a.walk_v = 0.0f; a.speed = 0.0f; a.yaw = t.yaw;
        a.act_t += dt;
        if (a.act_t >= kActTime[t.a]) { if (t.a == int(Act::PutDown)) a.item = 0; a.act = 0; a.act_t = 0.0f; a.tasks.pop_back(); }
        break; }
    case Stand: {
        // WHAT PEOPLE CARRY (npc.h Item): somebody busy at a machine sets the toolbox down
        // beside it first and takes it up again when done (the acts; the renderer plays them).
        if (a.act == uint8_t(Act::PutDown) || a.act == uint8_t(Act::PickUp)) {
            a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f;
            a.act_t += dt;
            if (a.act_t < kActTime[a.act]) break;
            if (a.act == uint8_t(Act::PutDown)) { a.placed = a.item; a.item = 0; a.act = 0; a.act_t = 0.0f; t.step = 1; }
            else { a.item = a.placed; a.placed = 0; a.act = 0; a.act_t = 0.0f; a.tasks.pop_back(); if (a.tasks.empty()) release(a); break; }
        }
        if (t.step == 0 && t.pose == Pose::Work && (a.item == uint8_t(Item::Toolbox) || a.item == uint8_t(Item::Box))) {
            if (!turn_to(a, t.yaw, dt)) { a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; break; }
            a.act = uint8_t(Act::PutDown); a.act_t = 0.0f; a.aim = item_place(a.pos, t.yaw, 0); t.step = 1;
            a.pose = Pose::Stand; break;
        }
        a.pose = t.pose; a.style = t.style;
        if (t.has_aim) a.aim = t.aim;      // (what is pointed or looked at from here)
        turn_to(a, t.yaw, dt);
        a.walk_v = 0.0f; a.speed = 0.0f;
        t.time -= dt;
        if (t.time <= 0.0f) {
            if (a.placed && t.pose == Pose::Work) { a.act = uint8_t(Act::PickUp); a.act_t = 0.0f; a.aim = item_place(a.pos, t.yaw, 0); a.pose = Pose::Stand; break; }
            fetched(a, t);
            a.tasks.pop_back();
            if (a.tasks.empty()) release(a);
        }
        break; }
    case EnterCar: {
        a.tasks.pop_back();
        if (a.car >= 0) { a.hidden = true; a.pose = Pose::Stand; a.speed = 0.0f; a.item = a.placed = 0; release(a); --agents[size_t(a.car)].out; }
        break; }
    }
}

}  // namespace vibe::npc

namespace vibe::npc {
// A WALK BY THE NAVMESH (World::set_nav; docs/ARCHITECTURE.md "Navigation"). Where the walk ends: the place it is for -
// the stand point of the GoPoint that follows the GoNode (a seat's, a spot's) - or the node itself. t.step: 0 to ask,
// 1 waiting for the answer (standing), 2 walking its corners, 9 the graph's way (no answer within a second, or none).
// True: this step is done here; false: the graph's way from now on (t.step 9).
bool World::Impl::nav_walk(Agent& a, Task& t, float dt) {
    if (t.a < 0 || size_t(t.a) >= nodes.size()) return false;
    if (t.step == 0) {
        glm::vec3 to = nodes[size_t(t.a)].p;
        if (a.tasks.size() >= 2 && &a.tasks.back() == &t && a.tasks[a.tasks.size() - 2].type == GoPoint) to = a.tasks[a.tasks.size() - 2].p;
        if (glm::distance(a.pos, to) < 0.5f) { a.at_node = t.a; a.tasks.pop_back(); return true; }
        a.nav_req = nav->request_path(a.pos, to, kBody);
        a.nav_pts.clear(); a.nav_i = 0; a.nav_wait = 0.0f;
        drop_plan(a);
        t.step = 1;
    }
    if (t.step == 1) {
        // (the answer takes a step or two: somebody who was walking - from one node on to the next - runs out his step
        //  instead of stopping dead; 2026-12-11)
        if (a.walk_v > 0.05f && a.pose == Pose::Walk) {
            const float d = std::min(dt, 0.2f);
            a.walk_v = std::max(0.0f, a.walk_v - 2.5f * d);
            a.pos += glm::vec3(std::sin(a.yaw), 0.0f, -std::cos(a.yaw)) * (a.walk_v * d);
            a.speed = a.walk_v; a.yaw_rate *= 0.5f;
            keep_apart(a);
        } else { a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; a.yaw_rate = 0.0f; }
        std::vector<glm::vec3> pts;
        if (!nav->path_ready(a.nav_req, pts)) {
            a.nav_wait += std::min(dt, 0.2f);                                   // (a far walker steps seldom: at least five looks)
            if (a.nav_wait < 1.0f) return true;
            ++nav_n.late; t.step = 9; a.nav_req = 0; return false;          // (no answer: the graph's way)
        }
        a.nav_req = 0;
        if (pts.size() < 2) { ++nav_n.no_way; t.step = 9; return false; }
        ++nav_n.paths;
        // (a path that ends short of the place - the sea for a swimmer, a seat inside a booth: the last steps straight, as the graph went)
        glm::vec3 to = nodes[size_t(t.a)].p;
        if (a.tasks.size() >= 2 && a.tasks[a.tasks.size() - 2].type == GoPoint) to = a.tasks[a.tasks.size() - 2].p;
        a.nav_tail = glm::length(glm::vec2(pts.back().x - to.x, pts.back().z - to.z)) > 0.6f;
        if (a.nav_tail) pts.push_back(to);
        a.nav_pts = std::move(pts); a.nav_i = 1; a.nav_stuck = 0.0f; a.nav_best = 1e9f;
        t.step = 2;
    }
    // walking: along the corners as a curve (npc/walk_path.h), with the walker's own steering (walk_toward: round people and cars)
    if (a.nav_i >= a.nav_pts.size()) { a.nav_pts.clear(); a.at_node = -1; a.tasks.pop_back(); drop_plan(a); return true; }
    const bool last = a.nav_i + 1u >= a.nav_pts.size();
    if (!a.wp_on) {
        std::vector<glm::vec3> c(a.nav_pts.begin() + a.nav_i, a.nav_pts.end());
        // (the mesh's height is the floor's; the walker's is the site's - path_height below puts his feet on the floor)
        for (glm::vec3& q : c) q.y = a.pos.y + glm::clamp(q.y - a.pos.y, -0.5f, 0.5f);
        plan_walk(a, c, 1);
    }
    const float y_was = a.pos.y;
    if (!follow_plan(a, dt)) {     // (passes the corners - nav_i -, pops the task at the end, asks a new way when held up: t.step 0)
        ++a.nav_i;                 // (no curve to be made of it - he stands on that corner: the next)
        if (a.nav_i >= a.nav_pts.size()) { a.nav_pts.clear(); a.at_node = -1; a.tasks.pop_back(); }
    }
    // THE FEET ON THE FLOOR AS IT IS (npc/foot_height.h path_height): the path's height says which level; his own is what
    // lies under him where he is now - after his steering and the crowd's moved him. Not on the last bit off the mesh.
    static const bool no_floor = std::getenv("VIBE_NO_PATH_FLOOR") != nullptr;      // (as before 2026-12-10, to compare)
    if (ground_h && !no_floor && !(last && a.nav_tail))
        a.pos.y = path_height(a.pos.y, stop_floor(glm::vec2(a.pos.x, a.pos.z), ground_h(a.pos.x, a.pos.z)), floor_top ? floor_top(a.pos) : kNoSolid, y_was);
    return true;
}
}  // namespace vibe::npc

namespace vibe::npc {
// HIS WAY AS A CURVE (2026-12-11; npc/walk_path.h - what and why; docs/ARCHITECTURE.md "Navigation", "Turning corners").
// THE PLAN covers the Go* tasks at the back of his list: the current one's corners (`first`; a GoPoint: its point), then
// each GoPoint that follows. What comes after them says how it ends: a seat, a spot, an act (a car door) - a stop, facing
// the way the task faces; another GoNode or nothing - a GoPoint's end a stop, a node's not (he walks on to his next way).
void World::Impl::plan_walk(Agent& a, const std::vector<glm::vec3>& first, uint8_t first_kind) {
    const auto t0 = std::chrono::steady_clock::now();
    drop_plan(a);
    if (a.tasks.empty()) return;
    std::vector<glm::vec3> c; c.reserve(first.size() + 4);
    c.push_back(a.pos);
    a.wp_marks.clear();
    size_t j = a.tasks.size() - 1;
    const Task& cur = a.tasks[j];
    if (cur.type == GoNode) {
        for (size_t i = 0; i < first.size(); ++i) { c.push_back(first[i]); a.wp_marks.push_back({ 0.0f, first_kind }); }
        if (first.empty()) return;
    } else if (cur.type == GoPoint) { c.push_back(cur.p); a.wp_marks.push_back({ 0.0f, 2 }); }
    else return;
    TaskType last = cur.type;
    while (j-- > 0 && a.tasks[j].type == GoPoint) { c.push_back(a.tasks[j].p); a.wp_marks.push_back({ 0.0f, 2 }); last = GoPoint; }
    const Task* after = (j < a.tasks.size()) ? &a.tasks[j] : nullptr;          // (j wrapped round: nothing after)
    walkpath::Params P;
    P.v_cruise = kWalk * kPace[a.look % 8];
    P.v_start = a.walk_v;
    P.stop_end = after ? (after->type != GoNode) : (last == GoPoint);
    P.shift = first_kind == 1 ? 1.0f : 0.5f;       // (a navmesh's corner is the inside of the bend; a graph's node lies in the open)
    a.wp_face = (after && (after->type == Sit || after->type == Stand || after->type == DoAct)) ? walkpath::dir_of_yaw(after->yaw) : glm::vec2(0.0f);
    a.wp_near = last == GoPoint ? (P.stop_end ? 0.1f : 0.3f) : (first_kind == 1 ? 0.3f : 0.4f);
    walkpath::Walkable ok;
    if (nav) ok = [this](glm::vec3 p, glm::vec3 q) { return nav->raycast_walkable(p, q); };
    walkpath::build(a.wp, c, P, ok);
    if (!a.wp.valid()) { drop_plan(a); return; }
    for (size_t i = 0; i < a.wp_marks.size(); ++i) a.wp_marks[i].s = a.wp.corner_s[i + 1];
    a.wp_on = true; a.wp_s = 0.0f; a.wp_best = 0.0f; a.wp_still = 0.0f; a.wp_mi = 0;
    ++walk_plans;
    walk_ns += double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
}

void World::Impl::drop_plan(Agent& a) {
    a.wp_on = false; a.wp.pts.clear(); a.wp.len = 0.0f; a.wp_marks.clear(); a.wp_mi = 0; a.wp_s = 0.0f; a.wp_still = 0.0f; a.wp_best = 0.0f;
}

// One mark of the plan passed: a graph node (kind 0), a navmesh corner (1), a GoPoint's end (2). False: his list is not what
// the plan was made for (it is dropped and made again).
bool World::Impl::pass_mark(Agent& a, uint8_t kind) {
    if (a.tasks.empty()) return false;
    Task& t = a.tasks.back();
    switch (kind) {
    case 0:
        if (t.type != GoNode || a.route.empty()) return false;
        a.at_node = a.route.back(); a.route.pop_back();
        if (a.route.empty()) a.tasks.pop_back();
        return true;
    case 1:
        if (t.type != GoNode || a.nav_pts.empty()) return false;
        ++a.nav_i; a.nav_best = 1e9f; a.nav_stuck = 0.0f;
        if (a.nav_i >= a.nav_pts.size()) { a.nav_pts.clear(); a.at_node = -1; a.tasks.pop_back(); }
        return true;
    default:
        if (t.type != GoPoint) return false;
        a.tasks.pop_back();
        return true;
    }
}

bool World::Impl::car_on(const Agent& a, glm::vec2 p) const {      // (within 2.5 m of a car's outline)
    for (size_t i = 0; i < agents.size(); ++i) {
        const Agent& o = agents[i];
        if (o.kind != Kind::Car || int(i) == a.car || o.hidden || o.gone > 0.0f) continue;
        if (std::abs(o.pos.x - p.x) > 5.5f || std::abs(o.pos.z - p.y) > 5.5f) continue;
        glm::vec2 n;
        if (car_gap(o, p, n) < 2.5f) return true;
    }
    return false;
}

bool World::Impl::follow_plan(Agent& a, float dt) {
    static const bool kOld = std::getenv("VIBE_OLD_TURNS") != nullptr;      // VIBE_OLD_TURNS=1: walkers go corner to corner and turn as before 2026-12-11 (to compare)
    if (kOld) { drop_plan(a); return false; }
    if (!a.wp_on) return false;
    const auto t0 = std::chrono::steady_clock::now();
    a.wp_used = true;
    a.wp_s = walkpath::project(a.wp, glm::vec2(a.pos.x, a.pos.z), a.wp_s);
    // (the marks passed on the way - not the last: that one is arriving)
    while (a.wp_mi + 1 < a.wp_marks.size() && a.wp_s >= a.wp_marks[a.wp_mi].s - 0.25f) {
        if (!pass_mark(a, a.wp_marks[a.wp_mi].kind)) { drop_plan(a); return true; }
        ++a.wp_mi;
    }
    float v_here = 0.0f, v_on = 0.0f;
    walkpath::at(a.wp, a.wp_s, nullptr, &v_here);
    walkpath::at(a.wp, std::min(a.wp_s + 0.4f, a.wp.len), nullptr, &v_on);
    const float v_plan = std::max({ v_here, v_on, 0.25f });
    const float L = walkpath::lookahead(std::max(v_here, 0.3f));
    // (the point he steers at: L ahead. With a car close by - standing on his way, waiting for him - the next corner of his
    //  way, as before 2026-12-11: steer_clear then takes him round the car's side toward where his way goes on; a point a
    //  metre ahead beside the car pulled him back into its push and he edged round it at a crawl while it waited for him)
    float s_aim = a.wp_s + L;
    if (car_on(a, glm::vec2(a.pos.x, a.pos.z)) && a.wp_mi < a.wp_marks.size()) s_aim = std::max(s_aim, a.wp_marks[a.wp_mi].s);
    const bool end = a.wp.len - a.wp_s <= L || s_aim >= a.wp.len;
    const glm::vec3 target = end ? a.wp.pts.back().p : walkpath::at(a.wp, s_aim);
    bool arrived = false;
    walk_toward(a, target, dt, arrived, end ? a.wp_near : -1.0f, 0.0f, end ? 1e9f : v_plan);
    // (held up - somebody stands on his way, a car parked over it: four seconds without getting on along it)
    // (half a metre on along it within four seconds - a crawl round a car that stands on his way and waits for him is no
    //  progress: the car waits, he edges round it, for ever)
    if (a.wp_s > a.wp_best + 0.5f) { a.wp_best = a.wp_s; a.wp_still = 0.0f; } else if (!end) a.wp_still += std::min(dt, 0.2f);
    if (arrived) {
        while (a.wp_mi < a.wp_marks.size()) { if (!pass_mark(a, a.wp_marks[a.wp_mi].kind)) break; ++a.wp_mi; }
        drop_plan(a);
    } else if (a.wp_still > 4.0f && !a.tasks.empty()) {
        Task& t = a.tasks.back();
        if (t.type == GoNode && !a.nav_pts.empty()) { t.step = 0; a.nav_pts.clear(); }      // (a new way from here)
        else if (a.wp_mi < a.wp_marks.size()) pass_mark(a, a.wp_marks[a.wp_mi].kind);      // (as near as it gets: on to the next)
        drop_plan(a);
    }
    walk_ns += double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    ++walk_calls;
    return true;
}

// What lies ahead of walker i (npc/walk_ahead.h), after his step: the six samples and the stop; a slot cleared once when he
// has no plan.
void World::Impl::publish_ahead(size_t i) {
    if (i >= size_t(kMaxAgents)) return;
    if (ahead_set.size() < agents.size()) ahead_set.resize(agents.size(), 0);
    const Agent& a = agents[i];
    if (!a.wp_on || a.hidden || a.gone > 0.0f) {
        if (ahead_set[i]) { ahead_slots[i].clear(); ahead_set[i] = 0; }
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    WalkAhead wa; WalkStop st;
    const glm::vec2 here(a.pos.x, a.pos.z);
    walkpath::ahead(a.wp, walkpath::project(a.wp, here, a.wp_s), a.walk_v, a.wp_face, wa, st, &here);
    st.step = uint32_t(steps);
    ahead_slots[i].write(wa, st);
    ahead_set[i] = 1;
    walk_ns += double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
}
}  // namespace vibe::npc

namespace vibe::npc {
// CROWD AVOIDANCE (2026-12-10, navigation round 2; npc/avoid.h). THE BUDGET: the kCrowdAgents people nearest to a player
// (on foot, not sitting, not in a car) pick their velocity among the people round them; everybody else keeps the simple
// push of steer_clear. Picked again every kCrowdEvery steps; nobody when no player is given (the tests' worlds).
namespace { constexpr size_t kCrowdAgents = 64; constexpr int kCrowdEvery = 8; constexpr float kCrowdReach = 120.0f; }

void World::Impl::crowd_pick() {
    if (steps % kCrowdEvery != 0) return;
    std::vector<std::pair<float, uint32_t>> near;
    for (size_t i = 0; i < agents.size(); ++i) {
        Agent& a = agents[i];
        a.crowd = false;
        if (a.kind != Kind::Person || a.hidden || a.gone > 0.0f || walkers.empty()) continue;
        float d = 1e30f;
        for (const glm::vec3& w : walkers) d = std::min(d, glm::length(glm::vec2(w.x - a.pos.x, w.z - a.pos.z)));
        if (d < kCrowdReach) near.push_back({ d, uint32_t(i) });
    }
    if (near.size() > kCrowdAgents) { std::nth_element(near.begin(), near.begin() + long(kCrowdAgents), near.end()); near.resize(kCrowdAgents); }
    for (const auto& n : near) agents[n.second].crowd = true;
    crowd_n = int(near.size());
}

glm::vec2 World::Impl::crowd_avoid(const Agent& a, glm::vec2 v_des, float v_max) {
    const auto t0 = std::chrono::steady_clock::now();
    AvoidNb nb[kAvoidNb]; float nd[kAvoidNb]; int n = 0;
    const glm::vec2 p(a.pos.x, a.pos.z);
    for (const Agent& o : agents) {
        if (&o == &a || o.kind != Kind::Person || o.hidden || o.gone > 0.0f) continue;
        const glm::vec2 q(o.pos.x, o.pos.z);
        const float d = glm::length(q - p);
        if (d > kAvoidRange || std::abs(o.pos.y - a.pos.y) > 1.5f) continue;
        AvoidNb b;
        b.p = q; b.r = o.pose == Pose::Sit ? 0.30f : kBody;
        if (o.pose == Pose::Walk || o.pose == Pose::Run) b.v = glm::vec2(std::sin(o.yaw), -std::cos(o.yaw)) * o.speed;
        int k = n < kAvoidNb ? n++ : (nd[kAvoidNb - 1] > d ? kAvoidNb - 1 : -1);     // (the nearest kAvoidNb, kept in order)
        if (k < 0) continue;
        while (k > 0 && nd[k - 1] > d) { nb[k] = nb[k - 1]; nd[k] = nd[k - 1]; --k; }
        nb[k] = b; nd[k] = d;
    }
    const glm::vec2 v_cur = glm::vec2(std::sin(a.yaw), -std::cos(a.yaw)) * a.walk_v;
    const glm::vec2 v = avoid_velocity(p, v_cur, v_des, kBody, v_max, nb, n);
    crowd_ns += double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    ++crowd_calls;
    return v;
}
}  // namespace vibe::npc
