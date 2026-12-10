// npc_traffic.cpp - The NPC engine's cars on the road: lanes, the traffic's rules, passing, turning round, the police, routes, driving and parking.
// (World::Impl's functions of this subject; the struct, its state and the map of the files: npc/npc_impl.h.)
#include "npc/npc_impl.h"
#include "npc/officer_scene.h"
#include "npc/tow_rule.h"

namespace vibe::npc {

bool World::Impl::lane_at(const Agent& c, float s, glm::vec3& p, glm::vec2& fwd, float lat) const {
    glm::vec2 d;
    if (!road.at || !road.at(wrap_s(s), p, d)) return false;
    fwd = d * float(c.dir);
    p += glm::vec3(-fwd.y, 0.0f, fwd.x) * lat;
    return true;
}

bool World::Impl::queued(int key) const {
    if (key < 0 || key >= int(agents.size())) return false;
    const Agent& o = agents[size_t(key)];
    return o.kind == Kind::Car && !o.driverless && o.shaken <= 0.0f && o.gone <= 0.0f && (o.cs == Cruise || o.cs == Approach)
        && !(o.bus && o.bus_wait > 0.0f);                       // (a bus at its stop is not in the queue: it is gone round - A BUS ALWAYS GOES ON)
}

float World::Impl::sdiff(float a, float b) const {      // a - b along the road, the short way round
    if (road.length <= 0.0f) return 0.0f;
    float d = std::fmod(a - b, road.length);
    if (d > 0.5f * road.length) d -= road.length;
    if (d < -0.5f * road.length) d += road.length;
    return d;
}

void World::Impl::make_driver(Agent& c, int cls) {
    if (cls < 0) { const float r = rng.uni(); cls = r < 0.16f ? Slow : r < 0.74f ? Normal : r < 0.965f ? Fast : Speeder; }
    c.cls = uint8_t(cls);
    // (the kind of car: by the shares of car_kinds.h, from the look it was given - no draw of
    //  the generator. Slow drivers are in a pickup, a van or a truck; the police in a saloon)
    int kind = car_kind_pick(float((uint32_t(c.look) * 2654435761u) >> 24 & 255u) / 256.0f);
    switch (cls) {
    case Slow:    c.v_want = kCruise * rng.range(0.60f, 0.74f); c.accel = 1.2f; c.side = 2.2f; c.gap_t = rng.range(1.5f, 2.0f); c.patience = rng.range(6.0f, 12.0f); kind = (c.look % 3) == 0 ? int(kVan) : (c.look % 3) == 1 ? int(kTruck) : int(kPickup); break;
    case Fast:    c.v_want = kCruise * rng.range(1.14f, 1.34f); c.accel = 2.4f; c.side = 3.4f; c.gap_t = rng.range(0.9f, 1.2f); c.patience = rng.range(1.0f, 2.5f); break;
    case Speeder: c.v_want = kCruise * rng.range(1.75f, 2.0f);  c.accel = 3.6f; c.side = 6.0f; c.gap_t = rng.range(0.6f, 0.8f); c.patience = rng.range(0.3f, 0.8f); kind = int(kSportsCar); break;
    case Police:  c.v_want = kCruise * rng.range(0.92f, 1.0f);  c.accel = 2.2f; c.side = 3.0f; c.gap_t = 1.3f; c.patience = 3.0f; c.siren_t = rng.range(20.0f, 70.0f); kind = int(kSaloon); break;
    default:      c.v_want = kCruise * rng.range(0.86f, 1.08f); c.accel = 1.8f; c.side = 2.6f; c.gap_t = rng.range(1.2f, 1.6f); c.patience = rng.range(2.5f, 6.0f); break;
    }
    // (a van and a truck are slow whoever drives: they want no more than their kind allows)
    if (cls != Police && cls != Speeder) { c.v_want = std::min(c.v_want, kCruise * kCarKind[kind].v_max); c.accel = std::min(c.accel, kCarKind[kind].accel); }
    c.look = car_look(kind, c.look);
    c.lat = c.lat_cmd = kLane;
}

bool World::Impl::locate(glm::vec3 p, float hint, float& s_out_, float& goff, float& dist) const {
    if (!road.at || road.length <= 0.0f) return false;
    float best = 0.0f, bd = 1e30f;
    auto probe = [&](float s) {
        glm::vec3 q; glm::vec2 d;
        if (!road.at(wrap_s(s), q, d)) return;
        const float dd = glm::distance(glm::vec2(q.x, q.z), glm::vec2(p.x, p.z));
        if (dd < bd) { bd = dd; best = s; }
    };
    if (hint >= 0.0f) for (float s = hint - 48.0f; s <= hint + 48.0f; s += 6.0f) probe(s);
    if (hint < 0.0f || bd > 40.0f) for (float s = 0.0f; s < road.length; s += 10.0f) probe(s);
    const float mid = best;
    for (float s = mid - 5.0f; s <= mid + 5.0f; s += 1.0f) probe(s);
    glm::vec3 q; glm::vec2 d;
    if (!road.at(wrap_s(best), q, d)) return false;
    const glm::vec2 rel(p.x - q.x, p.z - q.z);
    s_out_ = wrap_s(best + glm::dot(rel, d));
    goff = glm::dot(rel, glm::vec2(-d.y, d.x));
    dist = bd;
    return true;
}

void World::Impl::build_things() {
    things.clear();
    for (size_t i = 0; i < agents.size(); ++i) {
        const Agent& a = agents[i];
        if (a.kind != Kind::Car || a.gone > 0.0f || (a.cs != Cruise && a.cs != Approach)) continue;
        things.push_back({ a.s, a.lat * float(a.dir), a.speed * float(a.dir), kCarKind[car_kind(a.look)].half_l, kCarKind[car_kind(a.look)].half_w, int(i), a.siren });      // (each kind its own length: car_kinds.h)
        things.back().forgood = a.driverless;
    }
    // The players' cars. Finding one on a long road costs a look along all of it, so where
    // each was found is kept: one that has moved is looked for near there, one that stands
    // away from the road is not looked for again until it moves.
    std::map<uint32_t, ObsAt> seen;
    for (const Obstacle& o : obstacles) {
        ObsAt at; bool have = false;
        if (auto it = obs_at.find(o.id); it != obs_at.end()) { at = it->second; have = true; }
        const float moved = have ? glm::distance(at.pos, o.pos) : 1e9f;
        // (2026-12-03: one that is AWAY from the road was looked for along all of it again whenever it had moved
        //  3 m - a lorry in the quarry, an ambulance on another road, an aircraft taxiing: a look along the whole
        //  course every third step, 5 - 10 ms each, the drive's frames over 16.7 ms. It cannot be within 30 m of
        //  the road before it has moved its distance less those 30 m (and 10 m for the coarse look): until then
        //  nothing is looked for. tests/test_npc_obstacles.cpp)
        const float far_free = std::max(3.0f, at.dist - 40.0f);
        if (!have || (at.near_road ? moved > 0.02f : moved > far_free)) {
            float s = 0.0f, g = 0.0f, d = 1e9f;
            if (!locate(o.pos, have && at.near_road && moved <= 60.0f ? at.s : -1.0f, s, g, d)) continue;
            at.pos = o.pos; at.s = s; at.goff = g; at.near_road = d < 30.0f; at.dist = d;
        }
        seen[o.id] = at;
        if (!at.near_road || std::abs(at.goff) > 7.5f + (o.hole ? o.half_w : 0.0f)) continue;
        glm::vec3 q; glm::vec2 d;
        if (!road.at(wrap_s(at.s), q, d)) continue;
        // (as it lies on the road: across it a car is 4.7 m wide and 2 m long)
        const glm::vec2 f(std::sin(o.yaw), -std::cos(o.yaw));
        const float ca = std::abs(glm::dot(f, d)), sa = std::sqrt(std::max(0.0f, 1.0f - ca * ca));
        things.push_back({ at.s, at.goff, glm::dot(glm::vec2(o.vel.x, o.vel.z), d), ca * o.half_l + sa * o.half_w, ca * o.half_w + sa * o.half_l, 1000 + int(o.id % 100000u), false, o.hole });
        things.back().forgood = o.hole || (o.id >= 50000u && o.id < 60000u);      // (a hole; a body lying on the road: jeep.cpp npc_feed_obstacles)
    }
    obs_at.swap(seen);
    // (THE COURSE CLOSED AT A PLACE: open again when the thing is gone, or nobody has failed there for 90 s)
    for (size_t i = closed.size(); i-- > 0;) {
        Closed& cl = closed[i];
        bool there = false;
        for (const Thing& t : things) if (t.key == cl.key) { there = true; break; }
        cl.t -= kStep; cl.age += kStep;
        const bool round = planner.since_round(cl.p, 15.0f, cl.d) < 600;      // (somebody got round THIS thing in THIS direction: Manoeuvre::note_round)
        if (!there || cl.t <= 0.0f || round) { if (cl.on && space) space->open_lane(cl.p, cl.d, 2); closed.erase(closed.begin() + long(i)); continue; }
        if (!cl.on && (cl.fails >= 3 || (cl.fails >= 2 && cl.age > 30.0f))) { cl.on = true; if (space) space->close_lane(cl.p, cl.d, 2); }
    }
    // (the lanes the commuters closed, on this course: looked up once a second)
    if (space && (ext_look -= kStep) <= 0.0f) {
        ext_look = 1.0f; ext_closed.clear();
        for (const VehicleSpace::Closure& k : space->closures()) {
            if (k.by == 2) continue;
            const float s = road_s_of(glm::vec3(k.p.x, 0.0f, k.p.y));
            glm::vec3 q; glm::vec2 d;
            if (!road.at(wrap_s(s), q, d) || glm::distance(glm::vec2(q.x, q.z), k.p) > 9.0f) continue;
            const float along = glm::dot(d, k.d);
            if (std::abs(along) > 0.5f) ext_closed.push_back({ s, along > 0.0f ? 1 : -1 });
        }
    }
    // (the commuters' cars on the course: followed and passed as this world's own)
    if (commute) { std::vector<Commute::OnCourse> oc; commute->on_course(oc); for (const auto& t : oc) things.push_back({ t.s, t.goff, t.v, t.hl, t.hw, t.key, false }); }
    // (... and those on a lane that leaves or joins it - a turn in or out: where they stand on it, as the obstacles are found)
    if (commute) {
        std::vector<Commute::Beside> bc; commute->beside_course(bc);
        for (const Commute::Beside& b : bc) {
            float s = 0.0f, g = 0.0f, d = 1e9f;
            if (!locate(b.pos, b.hint, s, g, d) || d > 12.0f || std::abs(g) > 7.5f) continue;
            glm::vec3 q; glm::vec2 dd;
            if (!road.at(wrap_s(s), q, dd)) continue;
            const glm::vec2 f(std::sin(b.yaw), -std::cos(b.yaw));
            const float ca = std::abs(glm::dot(f, dd)), sa = std::sqrt(std::max(0.0f, 1.0f - ca * ca));
            things.push_back({ s, g, glm::dot(f, dd) * b.v, ca * b.hl + sa * b.hw, ca * b.hw + sa * b.hl, b.key, false });
        }
    }
}

bool World::Impl::pass_ask(const Agent& c, const Thing& t) {
    glm::vec3 q; glm::vec2 d;
    if (!road.at(wrap_s(t.s), q, d)) return true;
    return planner.passages().ask(glm::vec2(q.x, q.z), d * float(c.dir), vs_key_of(c), tc_both(t.goff * float(c.dir), std::max(t.hw, t.hl)));
}

auto World::Impl::rel_of(const Agent& c, const Thing& t) const -> Rel {
    Rel r;
    r.gc = sdiff(t.s, c.s) * float(c.dir);
    r.lat = t.goff * float(c.dir); r.v = t.v * float(c.dir);
    r.gap = std::abs(r.gc) - t.hl - kCarKind[car_kind(c.look)].half_l;      // bumper to bumper
    return r;
}

float World::Impl::pass_time(float rel0, float D, float dv, float a) {
    if (D <= 0.0f) return 0.0f;
    const float t_a = std::max(dv - rel0, 0.0f) / a;
    const float gained = rel0 * t_a + 0.5f * a * t_a * t_a;
    if (gained >= D) return (-rel0 + std::sqrt(std::max(rel0 * rel0 + 2.0f * a * D, 0.0f))) / a;
    return t_a + (D - gained) / std::max(dv, 0.5f);
}

bool World::Impl::strip_drivable(const Agent& c, float lat, float ahead) const {
    if (std::abs(lat) < 5.5f - kCarHalfW) return true;          // (on the asphalt)
    for (float a = 0.0f; a <= ahead; a += 4.0f) {
        glm::vec3 p; glm::vec2 d;
        if (!road.at(wrap_s(c.s + a * float(c.dir)), p, d)) return false;
        const glm::vec2 r = glm::vec2(-d.y, d.x) * float(c.dir);
        const glm::vec3 q(p.x + r.x * lat, p.y, p.z + r.y * lat);
        if (ground_h) {
            const float out = std::max(std::abs(lat) - 5.5f, 0.0f);
            if (std::abs(ground_h(q.x, q.z) - p.y) > 0.6f + 0.3f * out) return false;
        }
        if (solid && solid(q, kCarHalfW + 0.5f)) return false;
    }
    return true;
}

float World::Impl::police_on_call(Agent& c, float dt, float v, float& lat_want) {
    c.call_t += dt;
    const float ahead = sdiff(c.call_s, c.s) * float(c.dir);       // metres to the stopping place, the way it drives (behind: < 0)
    if (c.driverless) { c.call = 0; c.call_route = 0; c.siren = false; c.lights = false; c.call_out = false; return v; }
    // THE POLICE OFF THE COURSE: the place is on another road - it drives the course until its way leaves it
    if (c.call == 1 && c.call_route == 1) {
        c.siren = true; c.lights = false;
        c.route_look -= dt;
        if (c.route_look <= 0.0f && !c.turning && c.ov == 0 && c.cs == Cruise) {
            c.route_look = 1.0f;
            const int r = route_off_course(c);
            if (r == 1) return v;                                    // (it has left the course: cs OnRoute from the next step)
            if (r == 2) { if (std::abs(c.speed) < 9.0f && can_turn(c)) { begin_turn(c); return 0.0f; } c.call_slow = true; }
            if (r < 0) { c.call = 0; c.call_route = 0; c.siren = false; c.siren_t = 120.0f; return v; }      // (no way there: the call is dropped - the centre sees it)
        }
        if (c.call_t > 900.0f) { c.call = 0; c.call_route = 0; c.siren = false; c.siren_t = 120.0f; }
        return c.call_slow ? std::min(v, 9.0f) : v;
    }
    if (c.call == 1) {
        c.siren = true; c.lights = false;
        if (ahead < -25.0f && !c.turning) {
            // (behind it: round in the road where that can be done - can_turn - slowly until then)
            if (c.ov == 0 && std::abs(c.speed) < 9.0f && can_turn(c)) { begin_turn(c); return 0.0f; }
            return std::min(v, 8.0f);
        }
        if (ahead < 90.0f) {
            if (ahead < 45.0f) lat_want = kCallLat;
            v = std::min(v, std::sqrt(2.0f * 2.2f * std::max(ahead, 0.0f)));
            if (ahead < 1.5f && std::abs(c.speed) < 0.5f) { c.call = 2; c.call_t = 0.0f; c.siren = false; c.lights = true; }
        }
        if (c.call_t > 900.0f) { c.call = 0; c.siren = false; c.siren_t = 120.0f; }      // (it never got there: the call is dropped - the centre sends again)
        return v;
    }
    c.siren = false; c.lights = true; lat_want = kCallLat;
    if (c.call == 2 && c.call_t > c.call_hold) { c.call = 3; c.call_t = 0.0f; }
    const bool in_car = c.officer < 0 || agents[size_t(c.officer)].cm_state == 0 || agents[size_t(c.officer)].gone > 0.0f;
    c.call_out = !in_car;
    if (c.call == 3 && in_car && c.call_t > 1.0f) { c.call = 0; c.lights = false; c.call_out = false; c.siren_t = rng.range(60.0f, 170.0f); c.held = 0.0f; c.jam = 0.0f; }
    // (OFF THE LANE BEFORE IT STANDS - npc/officer_scene.h call_pull_over: still partly in the lane, it creeps on over
    //  to the shoulder; what is ahead still stops it - `v`, the traffic's rules)
    if (c.call == 2) { const float pv = call_pull_over(c.lat, kCallLat, ahead, in_car); if (pv > 0.0f) return std::min(v, pv); }
    return 0.0f;
}

void World::Impl::step_officer(Agent& a, float dt) {
    if (a.cm_place < 0 || size_t(a.cm_place) >= agents.size()) return;
    Agent& c = agents[size_t(a.cm_place)];
    if (a.gone > 0.0f) { a.gone -= dt; if (a.gone <= 0.0f) { a.cm_state = 0; a.hidden = true; a.car = -1; a.act = 0; a.pos = c.pos; } return; }      // (shot: another officer is in the car the next time)
    const glm::vec3 right(std::cos(c.yaw), 0.0f, std::sin(c.yaw)), fwd(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
    const auto on_ground = [&](glm::vec3 p) { p.y = ground_h ? ground_h(p.x, p.z) : c.pos.y; return p; };
    const glm::vec3 door = on_ground(c.pos - right * 1.2f);
    // (the place on the door's side, past the door: straight there; else round the nose - or the tail, when the place lies behind the car)
    const auto door_side = [&]() { return glm::dot(glm::vec2(c.call_pos.x - c.pos.x, c.call_pos.z - c.pos.z), -glm::vec2(right.x, right.z)) > 1.6f; };
    const auto via_pt = [&]() { return glm::dot(glm::vec2(c.call_pos.x - c.pos.x, c.call_pos.z - c.pos.z), glm::vec2(fwd.x, fwd.z)) < -1.0f ? c.pos - fwd * 3.6f - right * 0.4f : c.pos + fwd * 3.6f - right * 0.4f; };
    const auto walk = [&](glm::vec3 to) {
        const glm::vec2 d(to.x - a.pos.x, to.z - a.pos.z);
        const float l = glm::length(d);
        if (l < 0.15f) { a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; return true; }
        const float st = std::min(1.4f * dt, l);
        a.pos = on_ground(a.pos + glm::vec3(d.x, 0.0f, d.y) * (st / l));
        a.yaw = yaw_of(d / l); a.pose = Pose::Walk; a.speed = a.walk_v = 1.4f;
        return false;
    };
    switch (a.cm_state) {
    case 0:
        a.hidden = true; a.car = -1; a.pos = c.pos; a.yaw = c.yaw;
        if (c.call == 2 && c.call_t > 1.5f && std::abs(c.speed) < 0.05f && c.gone <= 0.0f) {
            a.cm_state = 1; a.hidden = false; a.pos = door; a.yaw = c.yaw; a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f;
            a.car = a.cm_place; a.car_seat = 0; a.act = uint8_t(Act::CarExit); a.act_t = 0.0f; a.aim = c.pos;
        }
        break;
    case 1:
        a.act_t += dt;
        if (a.act_t >= kActTime[int(Act::CarExit)]) {
            a.act = 0; a.act_t = 0.0f; a.car = -1; a.cm_state = 2; a.cm_leg = 0;
            // THE PLACE ITSELF (npc/officer_scene.h; 2026-12-05 - it was a post fixed to the car, 5 m ahead of it on the
            // verge, 25 - 40 m from what happened): round the car's nose (or its tail, when the place lies behind it),
            // then the straight line to the place, as far as it can be walked, kOfficerStandOff short of it.
            const glm::vec3 via = door_side() ? door : via_pt();
            a.cm_spot = on_ground(officer_goal(via, c.call_pos, c.call_rad, [&](glm::vec3 p, glm::vec3 prev) {
                const float y = ground_h ? ground_h(p.x, p.z) : p.y, y0 = ground_h ? ground_h(prev.x, prev.z) : prev.y;
                if (std::abs(y - y0) > kOfficerStep) return false;
                return !(solid && solid(glm::vec3(p.x, y, p.z), 0.35f));
            }));
            clog << "officer " << int(&a - agents.data()) << " of unit " << a.cm_place << " walks to the scene: (" << int(a.cm_spot.x) << ", " << int(a.cm_spot.z) << "), "
                 << int(glm::distance(glm::vec2(a.cm_spot.x, a.cm_spot.z), glm::vec2(c.call_pos.x, c.call_pos.z)) * 10.0f) / 10.0f << " m from the place, "
                 << int(glm::distance(glm::vec2(a.cm_spot.x, a.cm_spot.z), glm::vec2(c.pos.x, c.pos.z))) << " m from the car\n";
        }
        break;
    case 2: {
        const glm::vec3 via = on_ground(via_pt());
        if (a.cm_leg == 0) { if (walk(via) || door_side()) a.cm_leg = 1; }
        else if (walk(a.cm_spot)) { a.cm_state = 3; a.cm_t = 0.0f; }
        break; }
    case 3: {
        a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f;
        if (c.call != 2) { a.cm_state = 4; a.cm_leg = 0; a.cm_t = 0.0f; a.mood = Mood::Calm; a.manner = 0; a.item = 0; break; }
        if (c.chase) {
            // THE HUNT (World::police_chase): after the player, at a run, to chase_near of him (2 m to arrest, 7 to fire); there he stands and faces
            // him (his rifle: npc/armed.h armed_now). Over ground a person can walk and round nothing solid: what stops him stops him.
            a.cm_t += dt;
            a.mood = Mood::Calm; a.manner = 0; a.item = 0; a.style = 0;
            const glm::vec2 to(c.call_pos.x - a.pos.x, c.call_pos.z - a.pos.z);
            const float dist = glm::length(to);
            const float kChaseNear = c.chase_near; constexpr float kChaseRun = 3.4f;
            if (dist > kChaseNear + 0.5f) {
                const glm::vec2 u = to / dist;
                const float st = std::min(kChaseRun * dt, dist - kChaseNear);
                const glm::vec3 next = on_ground(a.pos + glm::vec3(u.x, 0.0f, u.y) * st);
                const bool ok = std::abs(next.y - a.pos.y) <= kOfficerStep + 0.4f * st && !(solid && solid(next, 0.35f));
                if (ok) { a.pos = next; a.pose = Pose::Run; a.speed = a.walk_v = kChaseRun; }
                else { a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; }
                a.yaw = yaw_of(u);
            } else {
                a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f;
                if (dist > 0.05f) turn_to(a, yaw_of(to / dist), dt);
            }
            break;
        }
        // AT THE SCENE: looks round it, down on a knee at a body, the phone, points (officer_beat)
        a.cm_t += dt;
        const glm::vec2 to(c.call_pos.x - a.pos.x, c.call_pos.z - a.pos.z);
        const float dist = glm::length(to);
        const bool kneel = c.call_rad < kOfficerKneelR && dist < kOfficerStandOff + c.call_rad + 0.6f;
        const OfficerBeat b = officer_beat(a.cm_t, uint32_t(&a - agents.data()), kneel);
        a.mood = Mood::Gather; a.manner = b.manner;
        a.item = b.phone ? uint8_t(Item::Phone) : uint8_t(0);
        a.style = b.manner == kRingWatch ? 7 : b.manner == kRingPhone ? 3 : b.manner == kRingPoint ? 5 : 0;
        a.aim = c.call_pos + glm::vec3(0.0f, 0.2f, 0.0f);
        if (dist > 0.05f) turn_to(a, wrap_pi(yaw_of(to / dist) + b.look), dt);
        break; }
    case 4: {
        const glm::vec3 nose = on_ground(via_pt());
        // (a minute on his way back and not at the door: something stands where he would walk - he is said, once)
        a.cm_t += dt;
        if (a.cm_t > 60.0f && a.cm_t - dt <= 60.0f) clog << "officer " << int(&a - agents.data()) << " of unit " << a.cm_place << " is not back at his car after a minute: leg " << a.cm_leg << ", at (" << a.pos.x << ", " << a.pos.z << "), the door at (" << door.x << ", " << door.z << "), the nose at (" << nose.x << ", " << nose.z << ")\n";
        if (a.cm_leg == 0) { if (door_side() || walk(nose) || glm::distance(glm::vec2(a.pos.x, a.pos.z), glm::vec2(nose.x, nose.z)) < 0.7f) a.cm_leg = 1; }
        else if (walk(door) || glm::distance(glm::vec2(a.pos.x, a.pos.z), glm::vec2(door.x, door.z)) < 0.6f) { a.cm_state = 5; a.yaw = c.yaw; a.car = a.cm_place; a.car_seat = 0; a.act = uint8_t(Act::CarEnter); a.act_t = 0.0f; a.aim = c.pos; }
        break; }
    default:
        a.act_t += dt; a.pose = Pose::Stand;
        if (a.act_t >= kActTime[int(Act::CarEnter)]) { a.act = 0; a.act_t = 0.0f; a.car = -1; a.hidden = true; a.cm_state = 0; }
        break;
    }
}

bool World::Impl::can_pass(const Agent& c, float want, int& key, float& lat_p) const {
    const int me = int(&c - agents.data());
    const float me_v = std::abs(c.speed);
    // ---- the cars to get past: the one in front and whoever is nose to tail with it
    const float w0 = kCarHalfW + 0.35f;
    const Thing* line[4] = { nullptr, nullptr, nullptr, nullptr }; Rel lr[4]{}; int n = 0;
    for (;;) {
        const Thing* next = nullptr; Rel nr{};
        for (const Thing& t : things) {
            if (t.key == me) continue;
            const Rel r = rel_of(c, t);
            if (r.gc <= 0.0f || r.v < -0.5f || std::abs(r.lat - kLane) >= t.hw + w0) continue;
            if (n > 0 && r.gc <= lr[n - 1].gc) continue;
            if (!next || r.gc < nr.gc) { next = &t; nr = r; }
        }
        if (!next) break;
        if (n > 0 && nr.gc - lr[n - 1].gc - next->hl - line[n - 1]->hl > 20.0f + 0.9f * std::max(nr.v, 0.0f)) break;      // (room to pull in behind that one)
        if (n == 3) return false;                              // (a longer queue than can be passed in one go)
        if (queued(next->key) && (nr.v < 1.0f || agents[size_t(next->key)].ov)) return false;    // (a jam: it waits its turn behind a car that waits, or is pulling out itself - A JAM)
        line[n] = next; lr[n] = nr; ++n;
    }
    if (n == 0) return false;
    float v_ref = 0.0f, lat_min = 1e9f, hw_max = 0.0f;
    for (int i = 0; i < n; ++i) { v_ref = std::max(v_ref, lr[i].v); lat_min = std::min(lat_min, lr[i].lat); hw_max = std::max(hw_max, line[i]->hw); }
    const bool standing = v_ref < 1.0f;
    bool hole = false;                                         // (a hole in the road is in the line: npc/hazard.h)
    for (int i = 0; i < n; ++i) hole |= line[i]->hole;
    // (not by the station: cars turn in and pull out there - round something that stands,
    //  slowly, only not right at its mouths)
    if (site && sdiff(c.s, s_in) > (standing ? -60.0f : -230.0f) && sdiff(c.s, s_out) < (standing ? 60.0f : 230.0f)) return false;
    const float v_pass = hole ? std::min(kHoleSpeed, want) : standing ? std::min(kPastStanding, want) : std::min(want * 1.10f + 1.0f, want + 5.0f);
    const float dv = v_pass - v_ref;
    if (dv < 2.5f) return false;
    // ---- how long it takes: up to the passing speed, then at it, until clear of the last
    const float D = lr[n - 1].gc + line[n - 1]->hl + kCarHalfL + 6.0f + 0.5f * v_ref;
    const float a = c.siren ? 3.4f : std::max(c.accel, 2.6f);
    const float t_a = std::max(v_pass - me_v, 0.0f) / a;
    float secs = pass_time(std::min(me_v - v_ref, dv), D, dv, a);
    secs += 3.0f;                                              // (out, and back in)
    if (secs > (hole ? 45.0f : 18.0f)) return false;
    const float travel = 0.5f * (me_v + v_pass) * std::min(secs, t_a) + v_pass * std::max(secs - t_a, 0.0f);
    // ---- a straight enough road to have seen it all
    {
        glm::vec3 p0, p1; glm::vec2 d0, d1;
        if (!road.at(wrap_s(c.s), p0, d0) || !road.at(wrap_s(c.s + travel * float(c.dir)), p1, d1)) return false;
        if (glm::dot(d0, d1) < 0.90f) return false;
    }
    // ---- where it drives meanwhile: the other lane - past something that stands, only as
    //      far out as it must; with the siren on, down the middle if they have made way
    const float need = lat_min - (hw_max + kCarHalfW + 0.85f);
    lat_p = v_ref < 1.0f ? need : c.siren ? std::max(need, -kLane) : std::min(need, -kLane);
    // A HOLE (npc/hazard.h): round it on whichever side takes the car least far over - the right-hand side
    // first, so that the two directions do not meet - and off the asphalt, over the verge and the grass, as
    // far as kOffRoad from the centre line where the ground lets a car drive (strip_drivable).
    if (hole) {
        float lo = 1e9f, hi = -1e9f;
        for (int i = 0; i < n; ++i) if (lr[i].v < 1.0f) { lo = std::min(lo, lr[i].lat - line[i]->hw); hi = std::max(hi, lr[i].lat + line[i]->hw); }
        const float far_end = lr[n - 1].gc + line[n - 1]->hl + kCarHalfL + 6.0f;
        const PassRound pr = pass_round(kLane, kCarHalfW, 0.5f * (lo + hi), 0.5f * (hi - lo), 5.5f, kOffRoad, kHoleClear,
                                        [&](float lat) { return strip_drivable(c, lat, far_end); }, true);
        if (!pr.ok) return false;
        lat_p = pr.lat;
    }
    // (a siren down the middle past somebody who has not made way: only where a car coming
    //  the other way still fits beside it on its shoulder - else it waits until they have.
    //  2026-11-27: a police car out at -1.1 m met a van that had made way, and the two stood
    //  2.2 m apart, centre to centre. The margin was 0.5 m: one met a car still 15 cm short of
    //  its shoulder 2.45 m apart - now 0.8 m, so they pass 2.7 m apart or more)
    if (!hole && c.siren && v_ref >= 1.0f && lat_p < -(kShoulder - 2.0f * kCarHalfW - 0.8f)) return false;
    if (!hole && lat_p < -3.4f) return false;
    // ---- and that strip free for as long as it takes
    for (const Thing& t : things) {
        if (t.key == me) continue;
        const Rel r = rel_of(c, t);
        if (std::abs(r.lat - lat_p) >= t.hw + w0) continue;
        if (r.v < -0.5f) {                                     // coming the other way
            if (r.gc > 0.0f ? r.gap < (v_pass - r.v) * (secs + 3.5f) : r.gc > -12.0f) return false;
        } else if (r.gc > 0.0f) {                              // in that lane ahead, going my way or standing
            if (r.gap < (r.v < 1.0f ? travel + 30.0f : D + 40.0f)) return false;
        } else if (r.gc > -(10.0f + std::max(r.v - me_v, 0.0f) * 5.0f + std::max(r.v - me_v, 0.0f) * std::max(r.v - me_v, 0.0f) / 5.0f)) return false;      // beside, or coming up behind
    }
    key = line[n - 1]->key;
    return true;
}

bool World::Impl::can_turn(const Agent& c) const {
    const int me = int(&c - agents.data());
    turn_no = "by the station's mouths";
    if (site && (std::abs(sdiff(c.s, s_in)) < 80.0f || std::abs(sdiff(c.s, s_out)) < 80.0f)) return false;
    glm::vec3 p0, p1; glm::vec2 d0, d1;
    turn_no = "the road bends there";
    if (!road.at(wrap_s(c.s - 15.0f), p0, d0) || !road.at(wrap_s(c.s + 15.0f), p1, d1) || glm::dot(d0, d1) < 0.97f) return false;
    turn_no = "something in the other lane";
    const float w0 = kCarHalfW + 0.85f;
    for (const Thing& t : things) {
        if (t.key == me) continue;
        const Rel r = rel_of(c, t);
        if (std::abs(r.lat + kLane) >= t.hw + w0) continue;
        if (std::abs(r.gc) < (std::abs(r.v) < 1.0f ? 11.0f : 25.0f)) return false;      // (the arc reaches some 6 m ahead of its nose)
        if (r.v < -0.5f && r.gc > 0.0f && r.gc < 25.0f - 8.0f * r.v) return false;      // (coming toward it)
        if (r.v > 0.5f && r.gc < 0.0f && -r.gc < 25.0f + 8.0f * r.v) return false;      // (coming up behind, passing the queue)
    }
    return true;
}

bool World::Impl::turn_token(const Agent& c) {
    if (!space || kNoPlan) return true;
    if (planner.turns().ask(vs_key_of(c), glm::vec2(c.pos.x, c.pos.z), planner.now())) return true;
    turn_no = "another vehicle turns here - it gives way";
    return false;
}

void World::Impl::begin_turn(Agent& c) {
    if (c.round_on) { c.round_on = false; c.round_st = 0; if (c.man.on) { planner.show(vs_key_of(c), nullptr); c.man.end(); } if (c.man_ticket) { planner.cancel(c.man_ticket); c.man_ticket = 0; } }
    c.dir = -c.dir; c.lat_cmd = kLane; c.turning = true; c.jam = 0.0f; c.held = 0.0f; c.decided = true; c.ov = 0;
    glm::vec3 lp; glm::vec2 lf;
    if (lane_at(c, c.s, lp, lf)) { c.turn.begin(yaw_of(lf), -1); c.turn_blocked = false; c.turn_adv = 0.0f; c.turn_lane = kLane; c.man_st = 0; c.man_fail = 0; c.man_look = 0.0f; }
}

bool World::Impl::steer_move(Agent& c, float steer_want, float v_want, bool rev, float dt) {      // (false: the guard refused the move)
    if (rev != c.reverse || (rev ? c.speed > 0.0f : c.speed < 0.0f)) c.speed = 0.0f;
    c.reverse = rev;
    float sp = std::abs(c.speed);
    sp = std::max(0.0f, sp + std::clamp(v_want - sp, -kBrake * dt, kAccel * dt));
    c.steer += std::clamp(steer_want - c.steer, -kSteerRate * dt, kSteerRate * dt);
    const float v = rev ? -sp : sp;
    const glm::vec3 g_pos = c.pos, g_rear = c.rear; const float g_yaw = c.yaw;
    c.yaw = wrap_pi(c.yaw + v / kWheelbase * std::tan(c.steer) * dt);
    const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
    c.rear.x += f.x * v * dt; c.rear.z += f.y * v * dt; c.speed = v;
    c.pos.x = c.rear.x + f.x * kWheelbase * 0.5f; c.pos.z = c.rear.z + f.y * kWheelbase * 0.5f;
    bool ok = true;
    if (space) {
        ok = space->may_move(vs_box_of(c));
        space->note_blocked(vs_key_of(c), !ok, dt);
        if (!ok) { c.pos = g_pos; c.rear = g_rear; c.yaw = g_yaw; c.speed = 0.0f; }
        vs_publish(c);
    }
    c.turn_adv = glm::distance(glm::vec2(c.pos.x, c.pos.z), glm::vec2(g_pos.x, g_pos.z));
    return ok;
}

CarGeom World::Impl::geom_of(const Agent& c) const {
    CarGeom g; g.wheelbase = kWheelbase; g.max_steer = kMaxSteer;
    const VBox b = vs_box_of(c); g.hl = b.hl; g.hw = b.hw;      // (the outline the guard knows: a bus is as long as a bus)
    return g;
}

bool World::Impl::lane_coming(glm::vec2 p, glm::vec2 dir, float range, uint32_t self) const {
    std::vector<const VBox*> at;
    space->around(p - dir * (range * 0.5f), range * 0.5f + 4.0f, at);
    for (const VBox* v : at) {
        if (v->key == self || (v->flags & (kVsPerson | kVsParked)) || vs_sys(v->key) == VSys::None) continue;
        const glm::vec2 r = p - v->c;
        const float a = glm::dot(r, dir), l = std::abs(glm::dot(r, glm::vec2(-dir.y, dir.x)));
        if (a > -2.0f && a < range && l < 2.6f && glm::dot(v->vel, dir) > 1.5f && a < glm::dot(v->vel, dir) * 6.0f + 12.0f) return true;
    }
    return false;
}

int World::Impl::round_planned(Agent& c, float dt) {
    const CarGeom g = geom_of(c);
    const glm::vec2 me(c.pos.x, c.pos.z);
    const uint32_t key = vs_key_of(c);
    const float fd = float(c.dir);
    if (c.round_st == 0) {
        if (std::abs(c.speed) > 0.3f) { steer_move(c, 0.0f, 0.0f, false, dt); return 1; }
        if ((c.man_look -= dt) > 0.0f || !planner.may_build()) return 1;
        c.man_look = 1.5f;
        const float ahead = std::clamp(sdiff(c.round_s, c.s) * fd, 8.0f, 70.0f);
        glm::vec3 mp; glm::vec2 mf;
        if (!lane_at(c, c.s + 0.5f * ahead * fd, mp, mf, 0.0f)) return 0;
        auto G = std::make_shared<PlanGrid>();
        const float half = std::clamp(0.5f * ahead + 20.0f, 26.0f, 46.0f);
        G->reset(glm::vec2(mp.x, mp.z), half, 0.4f, kSurfNoGo);
        for (float a = -half - 6.0f; a <= ahead + half + 6.0f; a += 1.2f) {
            glm::vec3 q3; glm::vec2 qf;
            if (!lane_at(c, c.s + a * fd, q3, qf, 0.0f)) continue;
            const glm::vec2 q(q3.x, q3.z);
            if (int(std::floor(a / 6.0f)) != int(std::floor((a - 1.2f) / 6.0f))) { G->lay_disc(q, kOffRoad + 11.0f, kSurfRough); G->lay_disc(q, kOffRoad, kSurfGrass); }
            G->lay_disc(q, 5.5f + 1.4f, kSurfVerge);
            G->lay_disc(q, 5.5f, kSurfRoad);
        }
        PlanLand L = land;
        if (!L.boxes && !L.solid && solid) L.solid = solid;
        paint_land(*G, L, c.pos.y);
        G->block_space(*space, key, c.pos.y);
        for (const Obstacle& o : obstacles) if (o.hole && std::abs(o.pos.y - c.pos.y) < 3.0f) { G->cost_disc(glm::vec2(o.pos.x, o.pos.z), std::max(o.half_l, o.half_w) * 1.5f, kSurfRough); G->block_box(glm::vec2(o.pos.x, o.pos.z), o.yaw, o.half_l, o.half_w); }
        G->free_box(me, c.yaw, g.hl + 0.2f, g.hw + 0.1f);
        G->finish();
        static const float kMore[5] = { 0.0f, 4.0f, 9.0f, 15.0f, 23.0f };
        static const float kParkLat[4] = { kLane + 3.6f, kLane + 5.2f, -kLane - 3.6f, -kLane - 5.2f };
        // (parking - THE JAM LADDER: a place beside the road, either side, 19 m behind to 14 m ahead; 2026-12-05 follow-up:
        //  the two places furthest back added - in the forest the places beside it were trees, and the car was left)
        static const float kParkAlong[7] = { -9.0f, -5.0f, 0.0f, 6.0f, 14.0f, -14.0f, -19.0f };
        for (int gi = 0; gi < (c.park_on ? 28 : 5); ++gi) {
            const float more = c.park_on ? kParkAlong[gi % 7] : kMore[gi];
            glm::vec3 gp; glm::vec2 gf;
            if (!lane_at(c, c.round_s + more * fd, gp, gf, c.park_on ? kParkLat[gi / 7] : kLane)) continue;
            const CarPose goal{ glm::vec2(gp.x, gp.z), yaw_of(gf) };
            if (!G->free(goal, g, 0.25f)) continue;
            if (c.park_on && commute && commute->lane_dist(gp) < 3.6f) continue;      // (parking: off EVERY lane - the commuters' ramps run beside the course)
            PlanRequest rq; rq.car = g; rq.start = CarPose{ me, c.yaw }; rq.goal = goal; rq.max_nodes = 16000;
            // (FURTHER GOALS, 2026-12-04: the free poses further along its lane - the plan comes back onto the lane where
            //  the car's circle lets it, instead of a step backward behind the hole: npc/manoeuvre.h PlanRequest::alt)
            for (float fm : { 4.0f, 9.0f, 15.0f }) {
                if (c.park_on) break;
                glm::vec3 ap; glm::vec2 af;
                if (!lane_at(c, c.round_s + (more + fm) * fd, ap, af)) continue;
                const CarPose g2{ glm::vec2(ap.x, ap.z), yaw_of(af) };
                if (G->inside(g2.p) && G->free(g2, g, 0.25f)) rq.alt[rq.n_alt++] = g2;
            }
            c.man_ticket = planner.ask(G, rq); c.round_st = 1;
            if (planner.logging()) { char b[220]; std::snprintf(b, sizeof(b), "[plan] %s at (%.1f, %.1f) asks a way round what stands to (%.1f, %.1f), %.0f m on: ticket %d", VehicleSpace::name(key).c_str(), double(me.x), double(me.y), double(goal.p.x), double(goal.p.y), double(glm::distance(goal.p, me)), c.man_ticket); planner.say(b); }
            return 1;
        }
        if (++c.round_fail >= 2) return 0;
        c.man_look = 4.0f;
        return 1;
    }
    if (c.round_st == 1) {
        std::shared_ptr<const Plan> pl;
        const Manoeuvre::St st = planner.poll(c.man_ticket, pl);
        if (st == Manoeuvre::St::Wait) return 1;
        c.man_ticket = 0;
        if (st == Manoeuvre::St::Done && pl) { c.man.begin(pl); c.round_st = 2; c.man_blocked = false; c.man_wait = 0.0f; planner.show(key, pl, true); return 1; }
        if (++c.round_fail >= 2) return 0;
        c.round_st = 0; c.man_look = 4.0f;
        return 1;
    }
    // (begun in a gap, when its way crosses the middle of the road: nothing coming down the other lane - 20 s at most,
    //  then the plan is made anew: by then something else may stand there)
    if (c.man.i == 0 && std::abs(c.speed) < 0.1f && c.man.plan) {
        glm::vec3 cp; glm::vec2 cf;
        if (lane_at(c, c.s, cp, cf, 0.0f)) {
            const glm::vec2 rt(-cf.y, cf.x);
            bool over = false;
            for (const PlanPt& q : c.man.plan->pts) if (glm::dot(q.mid - glm::vec2(cp.x, cp.z), rt) < 0.9f) { over = true; break; }
            if (over && lane_coming(glm::vec2(cp.x, cp.z) - rt * kLane, -cf, 60.0f, key)) {
                c.man_wait += dt;
                if (c.man_wait > 20.0f) { planner.show(key, nullptr); c.man.end(); c.round_st = 0; c.man_look = 0.5f; }
                return 1;
            }
        }
    }
    const ManLook lk = man_look(*space, vs_box_of(c), c.man, std::abs(c.speed));      // (people first: npc/manoeuvre.h man_look)
    const float cap = lk.cap; const bool held_still = lk.held_still;
    // (something has come to stand on its way: after 4 s the plan is made again round it, from where it is)
    c.man_wait = (held_still && std::abs(c.speed) < 0.2f) ? c.man_wait + dt : std::max(0.0f, c.man_wait - dt);
    const ManCmd m = man_step(c.man, me, c.yaw, std::abs(c.speed), g, c.man_blocked, dt);
    if (m.done) { planner.show(key, nullptr); c.man.end(); c.round_st = 0; return 2; }
    if (m.failed || c.man_wait > 4.0f) {
        planner.show(key, nullptr); c.man.end(); c.round_st = 0; c.man_look = 1.0f; c.man_wait = 0.0f; c.speed = 0.0f;
        if (++c.round_fail >= 4) return 0;
        // (from where it is now, to the same place beyond)
        return 1;
    }
    c.man_blocked = !steer_move(c, m.steer, std::min(m.v, cap), m.reverse, dt);
    return 1;
}

int World::Impl::turn_planned(Agent& c, glm::vec2 line_p, float half, float dt) {
    const CarGeom g = geom_of(c);
    const glm::vec2 me(c.pos.x, c.pos.z);
    const glm::vec2 gd(std::sin(c.turn.goal), -std::cos(c.turn.goal)), gr(-gd.y, gd.x);
    const uint32_t key = vs_key_of(c);
    if (c.man_st == 0) {
        if (std::abs(c.speed) > 0.3f) { steer_move(c, 0.0f, 0.0f, c.reverse, dt); return 1; }      // (it stops first)
        if ((c.man_look -= dt) > 0.0f || !planner.may_build()) return 1;
        c.man_look = 1.0f;
        auto G = std::make_shared<PlanGrid>();
        G->reset(me, 28.0f, 0.4f, kSurfNoGo);
        const float a0 = glm::dot(me - line_p, gd);
        for (float t = -46.0f; t <= 46.0f; t += 1.2f) {
            const glm::vec2 q = line_p + gd * (a0 + t);
            G->lay_disc(q, half + 1.2f, kSurfGrass);
            G->lay_disc(q, half, kSurfRoad);
        }
        // (where it stands is ground it can drive on, whatever the strip says: a car on the verge at a scene)
        G->lay_disc(me, g.hl + 1.5f, kSurfGrass);
        for (float t = 0.0f; t <= 1.0f; t += 0.1f) G->lay_disc(glm::mix(me, line_p + gd * a0, t), g.hw + 1.6f, kSurfGrass);
        PlanLand L = land;
        if (!L.boxes && !L.solid && solid) L.solid = solid;
        paint_land(*G, L, c.pos.y);
        G->block_space(*space, key, c.pos.y);
        for (const Obstacle& o : obstacles) if (o.hole && std::abs(o.pos.y - c.pos.y) < 3.0f) G->block_box(glm::vec2(o.pos.x, o.pos.z), o.yaw, o.half_l, o.half_w);
        G->free_box(me, c.yaw, g.hl + 0.2f, g.hw + 0.1f);
        G->finish();
        for (float a : { 6.0f, 10.0f, 3.0f, 15.0f, 0.0f, 22.0f }) {
            const CarPose goal{ line_p + gd * (a0 + a) + gr * c.turn_lane, c.turn.goal };
            if (!G->free(goal, g, 0.2f)) continue;
            PlanRequest rq; rq.car = g; rq.start = CarPose{ me, c.yaw }; rq.goal = goal; rq.max_nodes = 16000;
            c.man_ticket = planner.ask(G, rq); c.man_st = 1;
            if (planner.logging()) { char b[200]; std::snprintf(b, sizeof(b), "[plan] %s at (%.1f, %.1f) asks a turn in the road to (%.1f, %.1f): ticket %d", VehicleSpace::name(key).c_str(), double(me.x), double(me.y), double(goal.p.x), double(goal.p.y), c.man_ticket); planner.say(b); }
            return 1;
        }
        if (++c.man_fail >= 3) { c.man_st = 3; c.man_fail = 0; return 0; }
        c.man_look = 3.0f;
        return 1;
    }
    if (c.man_st == 1) {
        std::shared_ptr<const Plan> pl;
        const Manoeuvre::St st = planner.poll(c.man_ticket, pl);
        if (st == Manoeuvre::St::Wait) return 1;
        c.man_ticket = 0;
        if (st == Manoeuvre::St::Done && pl) { c.man.begin(pl); c.man_st = 2; c.man_blocked = false; c.man_wait = 0.0f; planner.show(key, pl); return 1; }
        if (++c.man_fail >= 3) { c.man_st = 3; c.man_fail = 0; return 0; }
        c.man_st = 0; c.man_look = 3.0f;
        return 1;
    }
    // (begun in a gap: nothing coming down the lane it turns into. Only the police car off the course waits here,
    //  12 s at most - then it sets out and the others brake for it: it can always get out. A car that turns out
    //  of a jam was let go by can_turn a moment ago; stood here waiting again it held up everybody behind it.)
    if (c.call_route == 5 && c.man.i == 0 && std::abs(c.speed) < 0.1f && c.man.plan && c.man_wait < 12.0f && lane_coming(c.man.plan->pts.back().mid, gd, 55.0f, key)) {
        c.man_wait += dt;
        return 1;
    }
    const ManLook lk = man_look(*space, vs_box_of(c), c.man, std::abs(c.speed));      // (people first: npc/manoeuvre.h man_look)
    const float cap = lk.cap;
    // (something has come to stand on its turn: after 6 s the plan is made again from where it is)
    c.turn_held = (lk.held_still && std::abs(c.speed) < 0.2f) ? c.turn_held + dt : std::max(0.0f, c.turn_held - dt);
    const ManCmd m = man_step(c.man, me, c.yaw, std::abs(c.speed), g, c.man_blocked, dt);
    if (m.done) { planner.show(key, nullptr); c.man.end(); c.man_st = 0; c.man_fail = 0; c.turn_held = 0.0f; return 2; }
    if (m.failed || c.turn_held > 6.0f) {
        c.turn_held = 0.0f;
        planner.show(key, nullptr); c.man.end(); c.man_st = 0; c.man_look = 1.0f;
        if (++c.man_fail >= 4) { c.man_st = 3; c.man_fail = 0; return 0; }
        return 1;
    }
    c.man_blocked = !steer_move(c, m.steer, std::min(m.v, cap), m.reverse, dt);
    return 1;
}

bool World::Impl::turn_on(Agent& c, glm::vec2 line_p, glm::vec2 line_d, float half, float dt) {
    static const bool kNoPlanTurn = std::getenv("VIBE_NO_PLAN_TURN") != nullptr;      // (the drill for traffic and police only; commuters still plan)
    if (space && !kNoPlan && !kNoPlanTurn && c.man_st != 3 && c.turn.on) {
        const int r = turn_planned(c, line_p, half, dt);
        if (r == 1) { c.pose = Pose::Drive; return true; }
        // (2026-12-04, traced: the police car that left a scene at a crater found no planned turn - a queue stood beside
        //  it -, fell back on the drill, came to a stand in the lane half way through it and was the plug at the head of
        //  thirty cars for the rest of the run. Off the course it waits where it stands, off the lane, and plans again.)
        // (2026-12-08, traced: a police car leaving a scene by the tower's entrance asked for its turn 120 times in ten
        //  minutes - "no way" every time, commuters queued round it - and stood in the road with nothing on, the owner's
        //  "police cars ... don't drive and are doing nothing". Two rounds of asking here; then route_back drives on to a
        //  road point ahead and home from there, or backs up the way to where the road is wider.)
        if (r == 0 && c.call_route == 5) {
            if (++c.turn_tries < 2) { c.man_st = 0; c.man_fail = 0; c.man_look = 4.0f; c.pose = Pose::Drive; return true; }
            c.turn_tries = 0; c.turn_fail_p = glm::vec2(c.pos.x, c.pos.z);
            c.turn.on = false; c.reverse = false; c.turn_blocked = false; c.turn_adv = 0.0f; c.man_st = 0; c.man_fail = 0;
            if (planner.logging()) { char b[160]; std::snprintf(b, sizeof(b), "[plan] %s at (%.0f, %.0f): no turn round here - drives on or backs up instead", VehicleSpace::name(vs_key_of(c)).c_str(), double(c.pos.x), double(c.pos.z)); planner.say(b); }
            return false;
        }
        if (r == 2) { c.turn.on = false; c.reverse = false; c.turn_blocked = false; c.turn_adv = 0.0f; c.man_st = 0; return false; }
    }
    const float hl = kCarKind[car_kind(c.look)].half_l, hw = kCarKind[car_kind(c.look)].half_w;
    const TurnCmd k = turn_step(c.turn, glm::vec2(c.pos.x, c.pos.z), c.yaw, line_p, line_d, -half, half, hl, hw, kMaxSteer, c.turn_blocked, c.turn_adv, dt);
    if (k.done || k.failed) { c.turn.on = false; c.reverse = false; c.speed = 0.0f; c.turn_blocked = false; c.turn_adv = 0.0f; c.man_st = 0; return false; }
    c.turn_blocked = !steer_move(c, k.steer, k.v, k.reverse, dt);
    c.pose = Pose::Drive;
    return true;
}

void World::Impl::route_set(Agent& c, const std::vector<glm::vec3>& pts, size_t from, float cut, bool ease) {
    std::vector<glm::vec3> p; p.push_back(c.pos);
    for (size_t i = from; i < pts.size(); ++i) if (glm::distance(glm::vec2(pts[i].x, pts[i].z), glm::vec2(p.back().x, p.back().z)) > 1.5f) p.push_back(pts[i]);
    // (it stops `cut` short of the end - but drives 12 m of it at least)
    float len = poly_len(p);
    const float keep = std::max(len - cut, std::min(len, 12.0f));
    while (p.size() > 2 && len > keep) {
        const float last = glm::distance(p[p.size() - 2], p.back());
        if (len - last < keep) { p.back() = glm::mix(p[p.size() - 2], p.back(), (keep - (len - last)) / std::max(last, 1e-3f)); break; }
        len -= last; p.pop_back();
    }
    // (the last 18 m ease a metre and a half toward the verge: clear of the middle of its lane)
    if (ease && p.size() >= 2) {
        const float L = poly_len(p); float at = 0.0f;
        std::vector<glm::vec3> q = p;
        for (size_t i = 1; i < p.size(); ++i) {
            at += glm::distance(p[i - 1], p[i]);
            const float t = std::clamp((at - (L - 18.0f)) / 18.0f, 0.0f, 1.0f);
            const glm::vec2 d = glm::normalize(glm::vec2(p[i].x - p[i - 1].x, p[i].z - p[i - 1].z) + glm::vec2(1e-6f, 0.0f));
            q[i] += glm::vec3(-d.y, 0.0f, d.x) * (1.5f * t * t);
        }
        p.swap(q);
    }
    c.path = std::move(p); c.path_len = poly_len(c.path); c.along = 0.0f;
    c.cs = OnRoute; c.reverse = false; c.ov = 0; c.turning = false; c.turn.on = false; c.route_held = 0.0f; c.stuck = 0.0f;
    c.route_lat_to = 0.0f; c.route_pass_t = 0.0f;
}

int World::Impl::route_off_course(Agent& c) {
    glm::vec3 ap; glm::vec2 af;
    if (graph.empty() || !lane_at(c, c.s + 25.0f * float(c.dir), ap, af)) return -1;
    const int from = graph.nearest(ap);
    std::vector<int> path; bool partial = false;
    if (from < 0 || c.call_node < 0 || !graph.route_toward(from, c.call_node, path, partial) || path.size() < 2) return -1;
    size_t k = 0;
    while (k < path.size() && graph.node(path[k]).line == graph_course) ++k;
    const std::vector<glm::vec3> pts = graph.lane_points(path);
    if (pts.size() != path.size()) return -1;
    if (k >= path.size()) {
        // (its way ends on the course after all: the call as it is on the course)
        float s = 0.0f, g = 0.0f, d = 1e9f;
        if (!locate(pts.back(), -1.0f, s, g, d)) return -1;
        c.call_route = 0;
        const float ahead = sdiff(s, c.s) * float(c.dir);
        c.call_s = wrap_s(s - float(ahead >= -25.0f ? c.dir : -c.dir) * c.call_off);
        return 0;
    }
    float on_course = 0.0f;
    for (size_t i = 1; i < k; ++i) on_course += glm::distance(pts[i - 1], pts[i]);
    const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw)), me(c.pos.x, c.pos.z);
    const size_t j = std::min<size_t>(2, pts.size() - 1);
    const bool back = k > 1 && glm::dot(glm::vec2(pts[j].x - pts[0].x, pts[j].z - pts[0].z), f) < 0.0f;
    size_t first = 0;
    if (back) {
        // (the way sets out against it: the turn-off lies between it and the point 25 m ahead - or behind it)
        first = k - 1;
        if (on_course > 24.0f || glm::dot(glm::vec2(pts[first].x, pts[first].z) - me, f) < 2.0f) return 2;
    } else {
        c.call_slow = on_course < 140.0f;
        if (on_course > 30.0f) return 0;
    }
    c.route_home = graph.nearest(c.pos);
    // (the place in the road itself - a hole: it stops well short of it; beside the road: at the nearest road point)
    const float off_road = glm::distance(glm::vec2(graph.node(c.call_node).p.x, graph.node(c.call_node).p.z), glm::vec2(c.call_pos.x, c.call_pos.z));
    route_set(c, pts, first, off_road < 9.0f ? c.call_off : 6.0f, true);
    c.call_route = 2; c.call_slow = false;
    // (where the officer walks to: toward the place, 7 m short of it, when it is off the road and nothing is between)
    c.call_walks = false;
    if (!c.path.empty()) {
        const glm::vec3 e = c.path.back();
        const glm::vec2 to(c.call_pos.x - e.x, c.call_pos.z - e.z);
        const float l = glm::length(to);
        if (l > 14.0f && l < 90.0f) {
            bool clear = true; float gy = ground_h ? ground_h(e.x, e.z) : e.y;
            for (float a = 3.0f; a <= l - 7.0f && clear; a += 2.0f) {
                const glm::vec3 q(e.x + to.x / l * a, 0.0f, e.z + to.y / l * a);
                const float y = ground_h ? ground_h(q.x, q.z) : e.y;
                if (std::abs(y - gy) > 1.3f || (solid && solid(glm::vec3(q.x, y, q.z), 0.5f))) clear = false;
                gy = y;
            }
            if (clear) { c.call_walks = true; c.call_walk = glm::vec3(e.x + to.x / l * (l - 7.0f), e.y, e.z + to.y / l * (l - 7.0f)); }
        }
    }
    return 1;
}

bool World::Impl::route_retarget(Agent& c, glm::vec3 pos, float hold_s, float stand_off) {
    const int from = graph.empty() ? -1 : graph.nearest(c.pos), tn = graph.empty() ? -1 : graph.nearest(pos);
    std::vector<int> path; bool partial = false;
    if (from < 0 || tn < 0 || !graph.route_toward(from, tn, path, partial) || path.size() < 2) return false;
    const std::vector<glm::vec3> pts = graph.lane_points(path);
    c.call = 1; c.call_t = 0.0f; c.call_pos = pos; c.call_hold = hold_s; c.call_node = tn; c.call_off = std::max(stand_off, 8.0f);
    c.siren = true; c.lights = false; c.call_out = false; c.call_walks = false;
    const float off_road = glm::distance(glm::vec2(graph.node(tn).p.x, graph.node(tn).p.z), glm::vec2(pos.x, pos.z));
    route_set(c, pts, 0, off_road < 9.0f ? c.call_off : 6.0f, true);
    c.call_route = 2;
    return true;
}

void World::Impl::route_back(Agent& c) {
    c.call_walks = false; c.siren = false; c.lights = false; c.call_out = false; c.call = 0; c.siren_t = 120.0f;
    std::vector<int> path; bool partial = false;
    const int from = graph.empty() ? -1 : graph.nearest(c.pos);
    if (from < 0 || c.route_home < 0 || !graph.route_toward(from, c.route_home, path, partial) || path.size() < 2) { c.call_route = 0; car_leaves(c, 30.0f); return; }
    const std::vector<glm::vec3> pts = graph.lane_points(path);
    const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
    const size_t j = std::min<size_t>(2, pts.size() - 1);
    const glm::vec2 d0 = glm::normalize(glm::vec2(pts[j].x - pts[0].x, pts[j].z - pts[0].z) + glm::vec2(1e-6f, 0.0f));
    if (glm::dot(d0, f) > 0.2f) { route_set(c, pts, 0, 0.0f, false); c.call_route = 4; return; }
    // (2026-12-08: its turn round could not be planned here - turn_on. Not asked again in the same place: it DRIVES ON
    //  to a road point ahead and takes the way home from there, when that way goes on forwards; else it backs up its
    //  way to where the road is wider, as on a narrow road)
    if (glm::distance(glm::vec2(c.pos.x, c.pos.z), c.turn_fail_p) < 10.0f) {
        const int ahead = graph.nearest(c.pos + glm::vec3(f.x, 0.0f, f.y) * 25.0f);
        std::vector<int> fw; bool fw_partial = false;
        if (ahead >= 0 && ahead != from && graph.route_toward(ahead, c.route_home, fw, fw_partial) && fw.size() >= 2) {
            const std::vector<glm::vec3> q = graph.lane_points(fw);
            const size_t j2 = std::min<size_t>(2, q.size() - 1);
            const glm::vec2 to0(q[0].x - c.pos.x, q[0].z - c.pos.z), on(q[j2].x - q[0].x, q[j2].z - q[0].z);
            if (q.size() == fw.size() && glm::dot(to0, f) > 3.0f && glm::dot(on, f) > 0.0f) {
                route_set(c, q, 0, 0.0f, false); c.call_route = 4;
                if (planner.logging()) { char b[160]; std::snprintf(b, sizeof(b), "[plan] %s at (%.0f, %.0f) drives on: home by a way ahead of it (%zu road points)", VehicleSpace::name(vs_key_of(c)).c_str(), double(c.pos.x), double(c.pos.z), q.size()); planner.say(b); }
                return;
            }
        }
        route_set(c, pts, 0, 0.0f, false);
        c.reverse = true; c.speed = 0.0f; c.call_route = 6; c.route_look = 2.0f;
        if (planner.logging()) { char b[160]; std::snprintf(b, sizeof(b), "[plan] %s at (%.0f, %.0f) backs up its way: no turn round here, no way on ahead", VehicleSpace::name(vs_key_of(c)).c_str(), double(c.pos.x), double(c.pos.z)); planner.say(b); }
        return;
    }
    // (it faces away from its way back: round in the road where that is wide enough - a lane each way and a little -
    //  else backwards along the way until it is)
    const RoadGraph::Node& n = graph.node(from);
    c.turn_p = glm::vec2(n.p.x, n.p.z); c.turn_d = f; c.turn_half = n.lane + 2.3f;
    if (turn_fits(2.0f * c.turn_half, 2.0f * kCarKind[car_kind(c.look)].half_l)) {
        c.turn.begin(yaw_of(d0), -1); c.turn_blocked = false; c.turn_adv = 0.0f; c.call_route = 5; c.cs = OnRoute; c.speed = 0.0f;
        c.turn_lane = n.lane; if (c.man_st == 3) c.man_st = 0;
        return;
    }
    route_set(c, pts, 0, 0.0f, false);
    c.reverse = true; c.speed = 0.0f; c.call_route = 6; c.route_look = 2.0f;
}

void World::Impl::route_call(Agent& c, float dt) {
    c.call_t += dt;
    if (c.driverless) { c.call = 0; c.call_route = 0; c.siren = false; c.lights = false; c.call_out = false; return; }
    if (c.call == 1) {
        c.siren = true; c.lights = false;
        if (c.call_t > 900.0f) route_back(c);
        return;
    }
    if (c.call == 0) return;
    c.siren = false; c.lights = true;
    if (c.call == 2 && c.call_t > c.call_hold) { c.call = 3; c.call_t = 0.0f; }
    const bool in_car = c.officer < 0 || agents[size_t(c.officer)].cm_state == 0 || agents[size_t(c.officer)].gone > 0.0f;
    c.call_out = !in_car;
    if (c.call == 3 && in_car && c.call_t > 1.0f) route_back(c);
}

void World::Impl::step_route(Agent& c, float dt) {
    if (c.call) route_call(c, dt);
    if (c.cs != OnRoute) return;                                   // (taken off the road: no way back)
    // (2026-12-08: ON ITS WAY BACK and not 2 m on in 90 s - whatever holds it: it looks for its way again from where it
    //  stands, turning not asked for here; out of everybody's sight it is taken off the road instead, and the road gets
    //  its police car back later - never left standing in a lane for good)
    if (c.call == 0 && c.call_route >= 4) {
        if (glm::distance(c.pos, c.back_still_p) > 2.0f) { c.back_still_p = c.pos; c.back_still_t = 0.0f; }
        else if ((c.back_still_t += dt) > 90.0f) {
            c.back_still_t = 0.0f;
            if (c.man.on) { planner.show(vs_key_of(c), nullptr); c.man.end(); }
            if (c.man_ticket) { planner.cancel(c.man_ticket); c.man_ticket = 0; }
            if (planner.logging()) { char b[160]; std::snprintf(b, sizeof(b), "[plan] %s at (%.0f, %.0f) has not got on its way back for 90 s (route %d)%s", VehicleSpace::name(vs_key_of(c)).c_str(), double(c.pos.x), double(c.pos.z), int(c.call_route), watched(c.pos, 250.0f) ? "" : ": taken off the road"); planner.say(b); }
            if (!watched(c.pos, 250.0f)) { c.call_route = 0; c.turn.on = false; c.reverse = false; car_leaves(c, 30.0f); return; }
            c.turn.on = false; c.reverse = false; c.man_st = 0; c.turn_fail_p = glm::vec2(c.pos.x, c.pos.z);
            route_back(c);
            return;
        }
    } else c.back_still_t = 0.0f;
    if (c.call_route == 5) {                                       // turning round before the way back
        if (!turn_on(c, c.turn_p, c.turn_d, c.turn_half, dt)) route_back(c);      // (round - or as far as it got: route_back looks again)
        return;
    }
    if (c.call_route == 6) {                                       // backing up a narrow road
        c.route_look -= dt;
        if (c.route_look <= 0.0f) {
            c.route_look = 1.0f;
            const int nn = graph.nearest(c.pos);
            if (nn >= 0 && graph.node(nn).lane > 0.5f && c.along > 12.0f) { c.speed = 0.0f; c.reverse = false; route_back(c); return; }
        }
    }
    const bool rev = c.reverse;
    const glm::vec3 ref = rev ? c.rear : c.pos;
    for (int k = 0; k < 240 && c.along < c.path_len; ++k) {
        glm::vec3 d0;
        const glm::vec3 a = poly_at(c.path, c.along, d0), b = poly_at(c.path, std::min(c.along + 0.25f, c.path_len), d0);
        const glm::vec2 da(a.x - ref.x, a.z - ref.z), db(b.x - ref.x, b.z - ref.z);
        if (glm::dot(db, db) >= glm::dot(da, da)) break;
        c.along = std::min(c.along + 0.25f, c.path_len);
    }
    const float left = c.path_len - c.along, sp = std::abs(c.speed);
    float v = rev ? 2.6f : c.call == 1 ? 19.0f : 13.0f;
    if (c.call >= 2 || c.call_route == 3) v = 0.0f;                // (at the scene)
    // (the bends ahead: down to the speed each can be taken at, in good time)
    if (!rev) {
        glm::vec3 d0; poly_at(c.path, c.along, d0);
        for (float d : { 8.0f, 16.0f, 26.0f, 40.0f, 60.0f, 85.0f }) {
            if (c.along + d > c.path_len || d > 30.0f + sp * sp / 4.4f) break;
            glm::vec3 d1; poly_at(c.path, c.along + d, d1);
            const float turn = std::acos(std::clamp(d0.x * d1.x + d0.z * d1.z, -1.0f, 1.0f));
            if (turn > 0.03f) v = std::min(v, std::sqrt(3.4f * d / turn + 2.0f * 2.2f * std::max(d - 8.0f, 0.0f)));
        }
    }
    v = std::min(v, std::sqrt(2.0f * 2.0f * std::max(left - 0.3f, 0.0f)) + (left > 0.6f ? 0.3f : 0.0f));
    // (whatever is on its way, of any system: followed, stopped for)
    bool queued = false;                                           // ... it stands behind something on its way
    // (a place `d` metres on along its way, `lat` metres right of its lane)
    auto route_pt = [&](float d, float lat) {
        glm::vec3 dir; poly_at(c.path, std::min(std::max(c.along + d, 0.0f), c.path_len), dir);
        return line_at(c.path, c.along + d, c.path_len) + glm::vec3(-dir.z, 0.0f, dir.x) * lat;
    };
    if (space && v > 0.0f) {
        const VBox me = vs_box_of(c);
        const float range = std::min(12.0f + sp * 1.5f + sp * sp / (2.0f * 2.4f), 110.0f);
        auto skip = [&](const VBox& o) { return vs_gap(me, o) < 0.0f; };
        // (what is in the strip it would drive: from where it is over to `lat` within 12 m, then along it)
        auto look_along = [&](float lat, float rng) {
            return space->sweep(me, [&](float d, glm::vec2& q, float& yaw) {
                if (c.along + d > c.path_len + 3.0f) return false;
                glm::vec3 dir; poly_at(c.path, std::min(c.along + d, c.path_len), dir);
                const glm::vec3 p = route_pt(d, c.route_lat + (lat - c.route_lat) * std::clamp(d / 12.0f, 0.0f, 1.0f));
                q = glm::vec2(p.x, p.z); yaw = yaw_of(rev ? -glm::vec2(dir.x, dir.z) : glm::vec2(dir.x, dir.z));
                return true; }, rng, 1.5f, rev ? 0.0f : 1.0f, skip, 0.5f);
        };
        const VehicleSpace::Hit h = look_along(c.route_lat_to, range);
        if (h.hit) v = std::min(v, follow_speed(h.d, std::max(h.v_along, 0.0f), 1.2f));
        queued = h.hit;
        // PAST A QUEUE, OFF THE COURSE TOO (2026-12-03, second look). On its way to a call with the siren on, held
        // up by something slow or standing, it does what the ambulance does (medic.cpp): down the MIDDLE where the
        // others have made way, else in the OTHER LANE where nothing is in it, else over the VERGE where the ground
        // lets it (set_solid) - whichever strip its look finds free for 45 m; and back to its lane as soon as that
        // is free beside it. Never through anything: the look says where, the guard has the last word. Before:
        // it stood in the commuters' queue 140 m short of a crater until the call ran out.
        if (h.hit && c.siren) space->mark_in_way(h.key);          // (who is in its way clears out instead of stopping for it)
        const bool on_call = c.siren && c.call == 1 && c.call_route == 2 && !rev;
        const int nn = on_call ? graph.nearest(c.pos) : -1;
        const float lane = nn >= 0 ? graph.node(nn).lane : 0.0f;
        const float verge = lane > 1.6f ? 5.0f : lane > 0.5f ? 4.1f : 3.6f;      // (its middle on the verge, right of its lane)
        auto ground_ok = [&](float lat) {
            if (!solid || std::abs(lat) < 3.0f) return true;
            for (float d = 4.0f; d <= 46.0f; d += 6.0f) if (solid(route_pt(d, lat), 1.3f)) return false;
            return true;
        };
        if (!on_call) c.route_lat_to = 0.0f;
        else if ((c.route_pass_t -= dt) <= 0.0f) {
            c.route_pass_t = 0.5f;
            if (c.route_lat_to == 0.0f) {
                if (h.hit && h.d < 60.0f && h.v_along < 3.0f && left > 30.0f) {
                    // (the verge first: past a long queue it keeps off the road, and it ends on the verge at the scene)
                    const float cand[4] = { verge, -lane, -2.0f * lane, lane > 0.5f ? 0.0f : -verge };
                    for (float lat : cand) {
                        if (std::abs(lat) < 0.5f || !ground_ok(lat)) continue;
                        if (look_along(lat, 45.0f).hit) continue;
                        c.route_lat_to = lat;
                        if (h.d < 8.0f) c.route_back_m = 8.0f - h.d;      // (close behind the last of the queue: back a little, for room to pull out)
                        break;
                    }
                } else if (left < 45.0f && ground_ok(verge) && !look_along(verge, std::max(left, 8.0f)).hit) c.route_lat_to = verge;      // (at the scene it stands on the verge, clear of the lane)
            } else if (left < 45.0f && c.route_lat_to != verge && ground_ok(verge) && !look_along(verge, std::max(left, 8.0f)).hit) c.route_lat_to = verge;      // (... also when it came up the middle past a queue: not left standing in the road)
            else if (left >= 45.0f && !look_along(0.0f, 28.0f).hit) c.route_lat_to = 0.0f;      // (its lane is free again)
            else if (h.hit && h.d < 12.0f && h.v_along < 0.5f && left > 30.0f) {
                // (the strip it took has closed before it: another one, if there is)
                const float cand[3] = { verge, -lane, -2.0f * lane };
                for (float lat : cand) if (std::abs(lat) > 0.5f && std::abs(lat - c.route_lat_to) > 0.5f && ground_ok(lat) && !look_along(lat, 45.0f).hit) { c.route_lat_to = lat; break; }
            }
        }
        if (std::abs(c.route_lat) > 0.3f || c.route_lat_to != 0.0f) v = std::min(v, std::abs(c.route_lat_to) > 3.0f || std::abs(c.route_lat) > 3.0f ? 8.0f : 12.0f);
    }
    if (space && c.route_back_m > 0.0f && !rev) {
        v = 0.0f;
        if (sp < 0.3f) {
            const glm::vec3 p0 = c.pos, r0 = c.rear;
            const glm::vec3 f(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
            const float ds = 1.2f * dt;
            c.pos -= f * ds; c.rear -= f * ds;
            if (space->may_move(vs_box_of(c))) { c.route_back_m -= ds; c.along = std::max(0.0f, c.along - ds); }
            else { c.pos = p0; c.rear = r0; c.route_back_m = 0.0f; }
        }
    }
    if (sp > 0.3f || c.route_back_m > 0.0f) { const float rate = std::min(0.4f + 0.2f * sp, 1.8f) * dt; c.route_lat += std::clamp(c.route_lat_to - c.route_lat, -rate, rate); }
    c.hard = v < sp - 3.0f;
    const float look = rev ? 2.2f : std::clamp(sp * 0.7f, 2.5f, 14.0f);
    drive(c, route_pt(look, rev ? 0.0f : c.route_lat), v, dt);
    c.hard = false;
    { glm::vec3 d0; c.pos.y = poly_at(c.path, c.along, d0).y; }
    c.pose = (c.driverless || c.call_out) ? Pose::Park : Pose::Drive;
    // (held where it should drive: after 45 s the way ends here)
    // (2026-12-03: not on its way to a call behind a queue. A crater on the commuters' road had 25 cars before it;
    //  the police car stood 45 s at the queue's tail, called that the scene - 215 m short - and parked in the lane
    //  for the hold, the queue behind it. In a queue it stays one of the queue and gets there with it.)
    const bool in_queue = queued && c.call_route == 2 && c.call == 1;
    c.route_held = (std::abs(c.speed) < 0.2f && left > 1.5f && c.call_route != 3 && !in_queue) ? c.route_held + dt : std::max(0.0f, c.route_held - 2.0f * dt);
    const bool there = (left <= 0.7f && std::abs(c.speed) < 0.3f) || c.route_held > 45.0f;
    if (c.call_route == 2 && c.call == 1 && there) { c.call = 2; c.call_t = 0.0f; c.siren = false; c.lights = true; c.call_route = 3; c.speed = 0.0f; if (c.route_held > 45.0f) c.call_walks = false; }
    else if (c.call_route == 6 && there) { c.reverse = false; c.speed = 0.0f; route_back(c); }
    else if (c.call_route == 4) {
        // (back at the course: one of the traffic again, the way it now drives)
        float s = 0.0f, g = 0.0f, d = 1e9f;
        if ((left < 12.0f || c.route_held > 45.0f) && locate(c.pos, -1.0f, s, g, d) && (d < 6.5f || c.route_held > 45.0f)) {
            glm::vec3 rp; glm::vec2 rd;
            if (road.at(wrap_s(s), rp, rd)) {
                c.dir = glm::dot(rd, glm::vec2(std::sin(c.yaw), -std::cos(c.yaw))) >= 0.0f ? 1 : -1;
                c.s = s; c.lat = g * float(c.dir); c.lat_cmd = std::clamp(c.lat, -kLane, kLane + 2.0f);
                c.cs = Cruise; c.call_route = 0; c.decided = true; c.reverse = false; c.ov = 0; c.held = 0.0f; c.jam = 0.0f; c.path.clear();
                c.siren_t = rng.range(60.0f, 170.0f);
                if (d > 6.5f) car_leaves(c, 30.0f);                // (it never got back: off the road, another joins later)
            }
        }
    }
}

float World::Impl::traffic(Agent& c, float dt, float& lat_want) {
    const int me = int(&c - agents.data());
    const float me_v = std::abs(c.speed);
    // (the police: the siren goes on and off)
    if (c.cls == Police && !c.driverless && c.call == 0) {
        c.siren_t -= dt;
        if (c.siren_t <= 0.0f) { c.siren = !c.siren; c.siren_t = c.siren ? rng.range(45.0f, 100.0f) : rng.range(60.0f, 170.0f); }
    } else if (c.driverless) c.siren = false;
    const float want = c.siren ? kCruise * 1.75f : c.v_want;
    const float v_pass = std::min(want * 1.10f + 1.0f, want + 5.0f);
    float v = c.ov == 1 ? v_pass : want;
    const float w0 = kCarHalfW + 0.35f;
    // ---- what is ahead in the strip it drives on (from where it is to where it steers)
    const Thing* lead = nullptr; Rel lead_r{};                 // the nearest ahead in its own lane, going its way or standing
    const Thing* target = nullptr; Rel target_r{};             // whom it is getting past (ov_key)
    bool home_clear = true, danger = false, make_way = false, meets = false;
    float beside_v = 1e9f;
    const float range = 70.0f + me_v * me_v / (2.0f * 2.4f);
    for (const Thing& t : things) {
        if (t.key == me) continue;
        const Rel r = rel_of(c, t);
        if (c.turning && r.lat < 0.0f && r.v > -0.5f) continue;     // (turning round: the queue it leaves is not in its way)
        if (c.ov && t.key == c.ov_key) { target = &t; target_r = r; }
        const float w = t.hw + w0;
        // (a siren: behind and going my way, or coming toward me)
        if (t.siren && !c.siren && ((r.v > 0.5f && r.gc < 0.0f && r.gc > -160.0f) || (r.v < -0.5f && r.gc > 0.0f && r.gc < 260.0f))) make_way = true;
        // (its own lane, about where it is: is there room to be in it?)
        if (std::abs(r.lat - kLane) < w) {
            // (room for whoever comes up behind to slow to my speed, room for me to slow to his in front)
            const float faster = std::max(r.v - me_v, 0.0f), slower = std::max(me_v - r.v, 0.0f);
            if (r.gc > -(t.hl + kCarHalfL + 4.0f + 0.4f * std::max(r.v, 0.0f) + faster * faster / 5.0f) && r.gc < t.hl + kCarHalfL + 3.0f + slower + slower * slower / 5.0f) { home_clear = false; beside_v = std::min(beside_v, r.v); }
            if (r.gc > 0.0f && r.v >= -0.5f && (!lead || r.gc < lead_r.gc)) { lead = &t; lead_r = r; }
        }
        if (r.gc <= 0.0f || r.gap > range) continue;
        // (where it will be across the road by the time it gets there)
        const float reach = c.ov ? std::clamp(0.35f * std::max(r.gap, 0.0f), 0.0f, std::abs(c.lat_cmd - c.lat)) : 0.0f;
        const float lat_then = c.lat + (c.lat_cmd > c.lat ? reach : -reach);
        if (r.lat < std::min(lat_then, c.lat_cmd) - w || r.lat > std::max(lat_then, c.lat_cmd) + w) continue;
        if (r.v >= -0.5f) {
            // going my way, or standing: no nearer than the time gap, never too fast to stop
            const float room = r.gap - (r.v < 1.0f ? 8.0f : 2.5f);
            float vl = room > 0.0f ? std::sqrt(r.v * r.v + 2.0f * 2.4f * room) : 0.0f;
            if (r.gap < 12.0f + 2.5f * me_v) vl = std::min(vl, std::max(0.0f, r.v + (room - (c.ov ? 0.5f : c.gap_t) * std::max(r.v, 0.0f)) * 0.5f));
            v = std::min(v, vl);
        } else {
            // coming at me in the strip I drive on
            const float ttc = r.gap / std::max(me_v - r.v, 0.1f);
            if (ttc < 5.0f) meets = true;
            if (ttc < 3.2f) v = 0.0f;
        }
    }
    // (any siren of the shared space - an ambulance, another system's: npc/vehicle_space.h - behind it on its way or
    //  coming toward it: it makes way as for the police, and close by it all but stops on its shoulder)
    if (space && !c.siren && !c.driverless) {
        bool behind = false;
        float ss = 0.0f;
        const float sd = space->siren_for(vs_box_of(c), 120.0f, 6.0f, &behind, &ss);
        // (not stopped while still in its way, nor for a siren that itself stands: npc/commute.cpp A SIREN)
        const bool stop = behind && ss > 1.0f && c.lat > kShoulder - 0.3f && !space->in_way(vs_key_of(c));
        if (sd > 0.0f) { make_way = true; if (sd < 45.0f) v = std::min(v, stop ? 0.0f : behind ? 4.0f : 5.0f); }
    }
    c.yield = make_way ? 2.5f : std::max(0.0f, c.yield - dt);
    c.lead_key = lead ? lead->key : -1; c.lead_gap = lead ? lead_r.gap : 0.0f;
    c.ov_cool = std::max(0.0f, c.ov_cool - dt);
    const bool may = c.cs == Cruise && !c.driverless && c.shaken <= 0.0f;
    if (c.ov == 1 && target && target_r.v < 1.0f) v = std::min(v, target->hole ? kHoleSpeed : kPastStanding);      // (slowly past what stands; over the grass round a hole, slower)
    // ---- A JAM: how long it has stood behind something that does not move; turning round
    {
        // (creeping up the queue is still the jam: the time is kept while it rolls slower than a walk)
        const bool jammed = may && c.ov == 0 && !c.turning && me_v < 4.0f && lead && lead_r.v < 1.0f && lead_r.gap < 40.0f;
        if (glm::distance(c.pos, c.still_p) > 2.0f) { c.still_p = c.pos; c.still_t = 0.0f; c.park_fail = 0; } else c.still_t += dt;      // (THE JAM LADDER: how long since it last made two metres)
        if (planner.logging() && c.still_t >= 200.0f && c.still_t - dt < 200.0f) {      // (VIBE_LOG_PLAN: what a car that stood 200 s is held by)
            char b[260]; std::snprintf(b, sizeof(b), "[jam] traffic %d at (%.0f, %.0f) has stood 200 s: cs %d ov %d lead %s (v %.1f gap %.1f%s) jammed %d turning %d round %d bus %d siren %d call %d park_cool %.0f fails %d guard %.0f s",
                int(&c - agents.data()), double(c.pos.x), double(c.pos.z), int(c.cs), int(c.ov), lead ? "yes" : "none", lead ? double(lead_r.v) : 0.0, lead ? double(lead_r.gap) : 0.0, lead && lead->forgood ? ", for good" : "",
                int(jammed), int(c.turning), int(c.round_on), int(c.bus), int(c.siren), int(c.call), double(c.park_cool), int(c.park_fail), space ? double(space->blocked_for(vs_key_of(c))) : 0.0);
            planner.say(b);
        }
        c.jam = jammed ? c.jam + dt : std::max(0.0f, c.jam - 4.0f * dt);
        if (c.turning) {
            glm::vec3 lp; glm::vec2 lf;
            if (!lane_at(c, c.s, lp, lf) || std::abs(wrap_pi(c.yaw - yaw_of(lf))) < 0.25f) c.turning = false;
            lat_want = kLane;
            return std::min(v, 2.0f);
        }
        // (2026-12-03: behind something that stands FOR GOOD - a hole, a body, a car whose driver is dead - with no
        //  way round, a driver gives up after kJamForGood + 2 x patience, about 25 s; behind anything else - a queue,
        //  a red light's bar, a car that may drive on - after a minute and more, as before. Nothing longer than the
        //  road is wide turns: a bus waits.)
        // (stood at something that will never move: a planned way round it, before it thinks of turning - round_planned)
        c.round_cool = std::max(0.0f, c.round_cool - dt);
        const bool at_forgood = may && me_v < 0.3f && lead && lead->forgood && lead_r.gap < 25.0f;
        c.round_t = at_forgood ? c.round_t + dt : 0.0f;
        if (space && !kNoPlan && at_forgood && c.round_t > 3.0f && c.round_cool <= 0.0f && pass_ask(c, *lead)) {
            c.round_on = true; c.round_st = 0; c.round_fail = 0; c.man_look = 0.0f; c.ov = 0;
            c.round_key = lead->key; c.round_at_s = lead->s;
            c.round_s = wrap_s(c.s + (lead_r.gc + lead->hl + kCarHalfL + 6.0f) * float(c.dir));
            lat_want = c.lat;
            return 0.0f;
        }
        // (THE COURSE CLOSED AT A PLACE further on: it turns round before the queue)
        // (round 5: the buses too - where a bus's length can turn -, and for the lanes the commuters closed)
        if (space && !kNoPlan && may && c.ov == 0 && !c.siren && !c.call && (!closed.empty() || !ext_closed.empty())) {
            bool ahead = false;
            for (const Closed& cl : closed) { if (!cl.on || cl.dir != c.dir) continue; const float d = sdiff(cl.s, c.s) * float(c.dir); if (d >= 70.0f && d <= 260.0f) { ahead = true; break; } }
            for (const ExtClosed& cl : ext_closed) { if (ahead || cl.dir != c.dir) continue; const float d = sdiff(cl.s, c.s) * float(c.dir); if (d >= 70.0f && d <= 260.0f) ahead = true; }
            if (ahead) {
                const float len = c.bus ? 2.0f * vs_box_of(c).hl : 2.0f * kCarKind[car_kind(c.look)].half_l;
                if (turn_fits(2.0f * kTurnHalf, len)) {
                    v = std::min(v, 4.0f);
                    if (me_v < 5.0f && can_turn(c) && turn_token(c)) { begin_turn(c); ++n_turned; ++n_turned_early; lat_want = kLane; return 0.0f; }
                }
            }
        }
        const float jam_wait = lead && lead->forgood ? kJamForGood + 2.0f * c.patience : kJamTurn + 4.0f * c.patience;
        if (jammed && me_v < 0.3f && c.jam > jam_wait && turn_fits(2.0f * kTurnHalf, 2.0f * kCarKind[car_kind(c.look)].half_l) && can_turn(c) && turn_token(c)) {
            begin_turn(c);
            ++n_turned;
            lat_want = kLane;
            return 0.0f;
        }
        // THE JAM LADDER (2026-12-05, npc/jam_ladder.h): no turn here and no way round - after its driver's patience
        // runs out (jam_patience x JamTimes::park, 90 - 240 s) it plans a way OFF the lane, parks there and is left
        // (driverless: whoever rides gets out; taken away out of sight or by the recovery truck). Never in the lane.
        static const bool kNoLadder = std::getenv("VIBE_NO_LADDER") != nullptr;
        // (held by what is not a lead of its own list - the guard, a commuter at a join: "jammed" is false there, and
        //  2026-12-05's test had one stand 370 s and counting, half way back into its lane (ov 2) with nothing ahead
        //  in its list; the ladder takes it too once it stood twice the wait)
        const bool held_other = may && c.ov != 1 && !c.turning && me_v < 0.3f && c.still_t > 2.0f * jam_wait;
        if (space && !kNoPlan && !kNoLadder && (jammed || held_other) && me_v < 0.3f && c.still_t > jam_wait && !c.bus && !c.siren && !c.call && !c.round_on && (c.park_cool -= dt) <= 0.0f) {
            JamSeen js; js.stood = c.still_t; js.patience = jam_patience(vs_key_of(c)); js.forgood = lead && lead->forgood; js.can_park = true;
            // (2026-12-05, follow-up: left only when TRULY BOXED IN - nothing that could move away stands behind it in its lane:
            //  the one behind has rungs of its own, and when it has gone this one has room to plan from)
            bool mover_behind = false;
            {
                const glm::vec2 me2(c.pos.x, c.pos.z), fw(std::sin(c.yaw), -std::cos(c.yaw));
                std::vector<const VBox*> at;
                space->around(me2 - fw * 9.0f, 10.0f, at);
                for (const VBox* v : at) {
                    if (v->key == vs_key_of(c) || (v->flags & (kVsPerson | kVsParked)) || vs_sys(v->key) == VSys::None || vs_sys(v->key) == VSys::Hazard) continue;
                    const glm::vec2 r = v->c - me2;
                    if (glm::dot(r, fw) < -1.0f && glm::dot(r, fw) > -16.0f && std::abs(glm::dot(r, glm::vec2(-fw.y, fw.x))) < 2.8f) { mover_behind = true; break; }
                }
            }
            if (jam_choose(js) == JamRung::Park && jam_leave(js.stood, js.patience, c.park_fail, 2) && (!mover_behind || c.still_t >= 300.0f)) {      // (movers behind: after 300 s - the head of a queue that only grows)
                // (search after search found no way off the lane - in 2026-12-05's test a car the bomb fell beside, its
                //  nose in the crater's edge: the planner could not even begin. Its driver leaves it as a wreck where it
                //  stands; the recovery truck tows it - npc/works.h - or it is taken away out of sight. The driver walks.)
                c.driverless = true; c.speed = 0.0f; c.park_fail = 0; ++n_parked;
                if (planner.logging()) { char b[200]; std::snprintf(b, sizeof(b), "[jam] traffic %d at (%.0f, %.0f) cannot move at all after %.0f s - left as a wreck for the recovery truck", int(&c - agents.data()), double(c.pos.x), double(c.pos.z), double(c.still_t)); planner.say(b); }
                lat_want = c.lat;
                return 0.0f;
            }
            if (jam_choose(js) == JamRung::Park) {
                c.round_on = true; c.park_on = true; c.round_st = 0; c.round_fail = 0; c.man_look = 0.0f; c.ov = 0;
                c.round_key = -1; c.round_at_s = lead ? lead->s : c.s; c.round_s = c.s;
                if (planner.logging()) { char b[220]; std::snprintf(b, sizeof(b), "[jam] traffic %d at (%.0f, %.0f) stood %.0f s (patience %.2f), no turn here (%s): plans a place off the lane to park", int(&c - agents.data()), double(c.pos.x), double(c.pos.z), double(c.still_t), double(js.patience), turn_no); planner.say(b); }
                lat_want = c.lat;
                return 0.0f;
            }
        }
        // THE TOW RULE (2026-12-09, npc/tow_rule.h; the owner: "also tow NPC cars that block the road with people inside and
        // are stuck"): the head of what stands - no queue close before it, no wreck (that is towed first) - four minutes
        // in its lane: left as a wreck where it stands (driverless: whoever rides gets out, npc_step.cpp), the recovery
        // truck takes it to the tow yard. Never the police (route_back has its own way out), never a bus.
        {
            TowSeen ts;
            ts.stood = c.still_t;
            ts.in_lane = may && c.ov != 1 && !c.turning && !c.round_on && me_v < 0.3f;
            ts.behind_wreck = lead && lead->forgood && lead_r.gap < 25.0f;
            ts.behind_queue = lead && !lead->forgood && lead_r.gap < 15.0f;
            ts.exempt = c.bus || c.cls == Police || c.siren || c.call;
            if (tow_stuck(ts)) {
                c.driverless = true; c.speed = 0.0f; c.park_fail = 0;
                clog << "[tow] traffic " << int(&c - agents.data()) << " stuck in its lane at (" << int(c.pos.x) << ", " << int(c.pos.z) << ") for " << int(c.still_t) << " s, the head of what stands: its people get out, the car is towed\n";
                lat_want = c.lat;
                return 0.0f;
            }
        }
    }
    if (c.ov == 0) {
        // ---- held up? then, patience gone, out if the way is free
        const bool slow = lead && lead_r.v < want - std::max(2.5f, 0.12f * want) &&
                          lead_r.gap < 20.0f + 1.6f * me_v + std::max(me_v * me_v - lead_r.v * lead_r.v, 0.0f) / 4.8f;      // (near enough to be braking for it)
        c.held = slow ? c.held + dt : std::max(0.0f, c.held - 2.0f * dt);
        int key = -1; float lat_p = -kLane;
        if (may && slow && c.held > (c.siren ? 0.3f : c.patience) && c.ov_cool <= 0.0f && can_pass(c, want, key, lat_p)) {
            c.ov = 1; c.ov_key = key; c.ov_lat = lat_p; c.ov_t = 0.0f; c.held = 0.0f;
            c.ov_hole = lat_p > kLane + 2.0f || lat_p < -3.5f;      // (off the asphalt: only ever round a hole)
            ++n_overtakes;
        }
    } else if (c.ov == 1) {
        c.ov_t += dt;
        const bool past = !target || target_r.gc < -(target->hl + kCarHalfL + 5.0f + 0.45f * std::max(target_r.v, 0.0f));
        // ---- does somebody come after all? (in the strip it passes on, within the time it still needs)
        const float d_rem = target ? target_r.gc + target->hl + kCarHalfL + 5.0f + 0.45f * std::max(target_r.v, 0.0f) : 0.0f;
        const float v_t = target ? std::max(target_r.v, 0.0f) : 0.0f;
        const float t_rem = pass_time(std::min(me_v - v_t, v_pass - v_t), d_rem, std::max(v_pass - v_t, 1.0f), c.siren ? 3.4f : std::max(c.accel, 2.6f)) + 1.5f;
        if (!past)
            for (const Thing& t : things) {
                if (t.key == me) continue;
                const Rel r = rel_of(c, t);
                if (r.gc > 0.0f && r.v < -0.5f && std::abs(r.lat - c.ov_lat) < t.hw + w0 && r.gap < (me_v - r.v) * (t_rem + 1.0f)) danger = true;
            }
        if ((past || danger || c.ov_t > 45.0f || !may) && home_clear) {
            c.ov = 2;
            if (!past) ++n_given_up;
        } else if (danger && d_rem > 10.0f && beside_v < 1e8f && v_t >= 1.0f) {      // (beside something that stands: on, not back)
            v = std::min(v, std::max(0.0f, beside_v - 5.0f));  // (beside somebody, and no time to get past: back behind him)
        }
    }
    if (c.ov == 2) {
        if (std::abs(c.lat - kLane) < 0.45f) { c.ov = 0; c.ov_cool = 3.0f; c.held = 0.0f; }
        // (the room it was pulling in to has gone - somebody braked, somebody came up: out
        //  again while it is still mostly out, and back in when there is room)
        else if (!home_clear && c.lat_cmd < 0.4f) c.ov = 1;
    }
    lat_want = c.ov == 1 ? c.ov_lat : kLane;
    if (c.ov == 1 && c.ov_hole && std::abs(c.lat_cmd - c.ov_lat) > 0.6f) v = std::min(v, 1.6f);      // (round a hole: over first, at a crawl - then past it)
    if (c.ov == 0) c.ov_hole = false;
    if (c.ov == 0 && !c.siren) {
        if (c.yield > 0.0f) { lat_want = kShoulder; v = std::min(v, want * 0.6f); }
        else if (meets) lat_want = kShoulder;
    }
    return v;
}

void World::Impl::car_on_road(Agent& c) {      // (put there: only when the world is made)
    glm::vec3 p; glm::vec2 fwd;
    if (!lane_at(c, c.s, p, fwd)) return;
    c.pos = p; c.yaw = yaw_of(fwd); c.steer = 0.0f;
    c.rear = p - glm::vec3(fwd.x, 0.0f, fwd.y) * (kWheelbase * 0.5f);
}

void World::Impl::drive(Agent& c, glm::vec3 target, float v_want, float dt, float straighten) {
    const glm::vec2 right(std::cos(c.yaw), std::sin(c.yaw));
    const glm::vec2 to(target.x - c.rear.x, target.z - c.rear.z);
    float kappa = 2.0f * glm::dot(to, right) / std::max(glm::dot(to, to), 0.25f);             // of the circle through the target; + = to the right
    {   // (The target behind it - it overshot a turn it could not make: full lock toward
        //  it, at a crawl. Without this the circle through a point behind is nearly a
        //  straight line, and the car drove on across the country.)
        const glm::vec2 fw(std::sin(c.yaw), -std::cos(c.yaw));
        if (glm::dot(to, fw) * (c.reverse ? -1.0f : 1.0f) < 0.0f) {
            kappa = (glm::dot(to, right) >= 0.0f ? 1.0f : -1.0f) * std::tan(kMaxSteer) / kWheelbase * (c.reverse ? -1.0f : 1.0f);
            v_want = std::min(v_want, 1.6f);
        }
    }
    // (each driver his own: how hard he accelerates and how fast he takes a bend - make_driver)
    const float accel = c.siren ? 3.4f : c.ov == 1 ? std::max(c.accel, 2.6f) : c.accel;
    const float side = c.siren ? std::max(c.side, 5.0f) : c.side;
    const float brake = c.hard ? 7.0f : kBrake;
    if (std::abs(kappa) > 1e-3f) v_want = std::min(v_want, std::sqrt(side / std::abs(kappa)));
    float sp = std::abs(c.speed);
    sp = std::max(0.0f, sp + std::clamp(v_want - sp, -brake * dt, accel * dt));
    const float steer_want = std::clamp(std::atan(kWheelbase * kappa) + straighten, -kMaxSteer, kMaxSteer);
    c.steer += std::clamp(steer_want - c.steer, -kSteerRate * dt, kSteerRate * dt);
    const float v = c.reverse ? -sp : sp;
    const glm::vec3 g_pos = c.pos, g_rear = c.rear; const float g_yaw = c.yaw;
    c.yaw = wrap_pi(c.yaw + v / kWheelbase * std::tan(c.steer) * dt);
    const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
    c.rear.x += f.x * v * dt; c.rear.z += f.y * v * dt;
    c.speed = v;
    c.pos.x = c.rear.x + f.x * kWheelbase * 0.5f; c.pos.z = c.rear.z + f.y * kWheelbase * 0.5f;
    // THE GUARD (npc/vehicle_space.h): a move into anything it is not in already is undone - it stands.
    // (Nothing of this world's driving may take a car through another vehicle of any system, a player's
    //  car or a player on foot - the rules of the road above keep that from being what stops it.)
    if (space) {
        bool ok = space->may_move(vs_box_of(c));
        // (a step of a fifth of a second - THE BRAIN's MEDIUM: at speed that is more than a car's length. The way
        //  there too, every 2.5 m: nothing is jumped over.)
        if (ok && dt > 0.15f) {
            const glm::vec3 to = c.pos; const float to_yaw = c.yaw;
            const int mid = int(glm::distance(glm::vec2(g_pos.x, g_pos.z), glm::vec2(to.x, to.z)) / 2.5f);
            for (int k = 1; k <= mid && ok; ++k) {
                const float t = float(k) / float(mid + 1);
                c.pos = glm::mix(g_pos, to, t); c.yaw = wrap_pi(g_yaw + wrap_pi(to_yaw - g_yaw) * t);
                ok = space->may_move(vs_box_of(c));
            }
            c.pos = to; c.yaw = to_yaw;
        }
        space->note_blocked(vs_key_of(c), !ok, dt);
        if (!ok) { c.pos = g_pos; c.rear = g_rear; c.yaw = g_yaw; c.speed = 0.0f; }
        vs_publish(c);
    }
}

glm::vec3 World::Impl::line_at(const std::vector<glm::vec3>& p, float d, float len) const {
    glm::vec3 dir;
    if (d <= len) return poly_at(p, d, dir);
    const glm::vec3 e = poly_at(p, len, dir);
    return e + dir * (d - len);
}

void World::Impl::begin_leg(Agent& c) {
    c.path = c.legs.back(); c.reverse = c.legs_rev.back() != 0;
    c.legs.pop_back(); c.legs_rev.pop_back();
    c.path_len = poly_len(c.path); c.along = 0.0f; c.cs = OnPath;
    if (c.reverse != (c.speed < 0.0f)) c.speed = 0.0f;
}

std::vector<glm::vec3> World::Impl::bay_curve(const Place& b, const std::vector<glm::vec3>& aisle) const {
    const float ax = aisle.empty() ? b.p.x + 4.5f : aisle.front().x;
    const float sgn = aisle.size() > 1 && aisle.back().z < aisle.front().z ? -1.0f : 1.0f;     // the way the aisle is driven
    // (As a driver does it: out to the far side of the aisle first, then round and in, the
    //  last metre and a half straight. Turned straight off the aisle's line a car cannot
    //  come round in the room there is, and stood 35 degrees askew in its bay.)
    // A swing out, a quarter circle of 4.6 m (a car turns in 4), and the rest straight in.
    const float R = 4.6f, xs = ax + 1.8f, y = b.p.y, z = b.p.z;
    std::vector<glm::vec3> p = { glm::vec3(ax, y, z - sgn * (R + 4.1f)), glm::vec3(ax + 0.35f, y, z - sgn * (R + 2.7f)), glm::vec3(ax + 1.2f, y, z - sgn * (R + 1.2f)) };
    for (float a = 0.0f; a <= 90.1f; a += 15.0f) {
        const float r = a * 0.0174533f;
        p.push_back(glm::vec3(xs - R * (1.0f - std::cos(r)), y, z - sgn * (R - R * std::sin(r))));
    }
    if (xs - R > b.p.x + 0.3f) p.push_back(glm::vec3(0.5f * (xs - R + b.p.x), y, z));
    p.push_back(b.p);
    return p;
}

void World::Impl::plan_visit(Agent& c) {
    const int me = int(&c - agents.data());
    c.legs.clear(); c.legs_rev.clear(); c.bay = c.stop = -1;
    const bool want_pump = rng.chance(0.6f);
    int stop = -1;
    if (want_pump) {
        // The far stop of a lane first, so that a second car can pull up behind - but only
        // while the near one is free: the way to the far stop runs through it. (A car that
        // took the far stop while one stood at the near stop never got there, and the one
        // at the near stop waited for the far stop to clear: both stood for good.)
        auto taken = [&](const std::string& nm) { for (const Place& p : stops) if (p.kind == nm) return p.user >= 0; return true; };
        for (const char* lane : { "13", "20" }) {
            const std::string a = std::string("pump") + lane + "a", b = std::string("pump") + lane + "b";
            const std::string pickn = !taken(a) && !taken(b) ? b : !taken(a) ? a : std::string();
            if (pickn.empty()) continue;
            for (size_t i = 0; i < stops.size(); ++i) if (stops[i].kind == pickn) { stop = int(i); break; }
            if (stop >= 0) break;
        }
    }
    if (stop >= 0) {
        const std::string lane = stops[size_t(stop)].kind.substr(4, 2);
        const bool far = stops[size_t(stop)].kind.back() == 'b';
        // (the stop in front must be free to drive through to the far one - and to leave by)
        std::vector<glm::vec3> in = paths["in" + lane];
        if (far) { const auto& mid = paths["mid" + lane]; in.insert(in.end(), mid.begin() + 1, mid.end()); }
        std::vector<glm::vec3> out;
        if (!far) { const auto& mid = paths["mid" + lane]; out.insert(out.end(), mid.begin(), mid.end() - 1); }
        const auto& o = paths["out" + lane]; out.insert(out.end(), o.begin(), o.end());
        push_leg(c, in); push_leg(c, out);
        stops[size_t(stop)].user = me; c.stop = stop;
    } else {
        std::vector<int> free;
        const auto& aisle = paths["aisle"];
        for (size_t i = 0; i < bays.size(); ++i)
            if (bays[i].user < 0 && !aisle.empty() && bays[i].p.z > std::min(aisle.front().z, aisle.back().z) + kBayRunUp && bays[i].p.z < std::max(aisle.front().z, aisle.back().z) - 1.0f) free.push_back(int(i));
        if (free.empty()) { c.decided = true; return; }
        const int b = free[size_t(rng.pick(int(free.size())))];
        const Place& bay = bays[size_t(b)];
        std::vector<glm::vec3> in = paths["inpark"];
        const std::vector<glm::vec3> curve = bay_curve(bay, aisle);
        in.insert(in.end(), curve.begin(), curve.end());
        push_leg(c, in);
        std::vector<glm::vec3> back(curve.rbegin(), curve.rend());
        push_leg(c, back, true);                                   // out of the bay backwards, the way it came in
        std::vector<glm::vec3> out; out.push_back(curve.front());
        out.push_back(aisle.back());
        const auto& o = paths["outpark"]; out.insert(out.end(), o.begin(), o.end());
        push_leg(c, out);
        bays[size_t(b)].user = me; c.bay = b;
    }
    c.cs = Approach;
}

void World::Impl::arrive(Agent& c) {
    c.cs = Waiting; c.speed = 0.0f; c.pose = Pose::Park; c.wait = 3.0f; c.out = 0;
    const bool at_pump = c.stop >= 0;
    const int group = rng.pick(3);
    bool first = true;
    for (int r : c.riders) {
        if (r < 0) continue;
        Agent& p = agents[size_t(r)];
        if (at_pump && !first && rng.chance(0.6f)) { first = false; continue; }      // (passengers mostly stay in the car at a pump)
        p.hidden = false; p.car = int(&c - agents.data());
        const float side = first ? -1.0f : 1.0f;               // the driver's door is on the left
        const glm::vec2 f(std::sin(c.yaw), -std::cos(c.yaw));
        p.pos = c.pos + glm::vec3(f.y * side * -1.3f, 0.0f, -f.x * side * -1.3f) + glm::vec3(f.x, 0.0f, f.y) * (first ? 0.3f : -0.3f);
        p.yaw = c.yaw; p.at_node = -1; p.route.clear();
        errand(p, at_pump, first, group);
        ++c.out; first = false;
    }
}

void World::Impl::put_out(Agent& c) {
    const glm::vec3 right(std::cos(c.yaw), 0.0f, std::sin(c.yaw)), fwd(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
    for (int& r : c.riders) {
        if (r < 0) continue;
        Agent& p = agents[size_t(r)];
        if (p.hidden && p.gone <= 0.0f) {
            const float side = p.car_seat == 1 ? 1.0f : -1.0f;
            p.pos = c.pos + right * (side * 1.75f) + fwd * (p.car_seat == 2 ? -1.1f : 0.1f);
            p.yaw = wrap_pi(c.yaw - side * 1.5708f);          // (looking at the car that was theirs)
            p.hidden = false; p.pose = Pose::Stand; p.style = 0; p.speed = 0.0f; p.walk_v = 0.0f; p.act = 0; p.act_t = 0.0f;
            p.tasks.clear(); p.route.clear(); p.at_node = -1;
            const int nd = nodes.empty() ? -1 : nearest_node(p.pos);
            if (nd < 0 || glm::distance(p.pos, nodes[size_t(nd)].p) > 45.0f) p.leave = 40.0f;
        }
        p.car = -1; if (p.role != Bather) p.role = Local; r = -1;      // (a beach guest stays one: he walks home - npc_beach.cpp)
    }
    c.out = 0;
}

void World::Impl::car_leaves(Agent& c, float gone) {
    const int me = int(&c - agents.data());
    if (c.stop >= 0 && stops[size_t(c.stop)].user == me) stops[size_t(c.stop)].user = -1;
    if (c.bay >= 0 && bays[size_t(c.bay)].user == me) bays[size_t(c.bay)].user = -1;
    // (2026-12-04: whoever is still its rider goes with it. A car taken off the road with people in it - knocked
    //  off the course and never back - left them "in car <its number>" for good: the next car given that number
    //  drove with them in its seats beside its own.)
    for (int& r : c.riders) {
        if (r < 0) continue;
        Agent& p = agents[size_t(r)];
        if (p.car == me) {
            p.car = -1; p.tasks.clear(); p.route.clear(); p.act = 0; p.at_node = -1;
            if (p.role == Bather) { if (p.hidden) beach_away(p); }      // (a beach guest in it is at home; one outside walks - npc_beach.cpp)
            else if (p.hidden) { p.gone = std::max(gone, 1.0f); p.pos.y -= 20000.0f; } else { p.role = Local; }
        }
        r = -1;
    }
    c.stop = c.bay = -1; c.out = 0; c.legs.clear(); c.legs_rev.clear(); c.path.clear();
    c.cs = Parked; c.pose = Pose::Park; c.speed = 0.0f; c.hidden = true; c.gone = gone;
    c.driverless = false; c.abandoned = 0.0f;
    c.pos.y -= 20000.0f; c.rear.y -= 20000.0f;
}

}  // namespace vibe::npc
