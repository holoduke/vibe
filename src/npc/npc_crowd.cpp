// npc_crowd.cpp - The NPC engine's crowd: fear, running, hiding, gathering round a body.
// (World::Impl's functions of this subject; the struct, its state and the map of the files: npc/npc_impl.h.)
#include "npc/npc_impl.h"

namespace vibe::npc {

const char* World::Impl::role_name(Role r) {
    static const char* k[] = { "cashier", "cook", "server", "local", "traveller", "runner", "desk", "floater", "visitor", "crew", "guard", "pilot", "drill", "hiker", "bus rider" };
    return uint8_t(r) < sizeof(k) / sizeof(k[0]) ? k[r] : "?";
}

bool World::Impl::crowd_can(const Agent& a) const {
    if (a.kind != Kind::Person || a.asleep || a.gone > 0.0f || a.hidden || a.leave > 0.0f) return false;
    if (a.role == Runner || a.role == Guard || a.role == Drill || a.role == Officer) return false;
    if (a.role == Hiker && !a.hk_on) return false;
    if (a.role == Commuter && !(a.cm_state == 0 || a.cm_state == 1 || a.cm_state == 3 || a.cm_state == 4 || a.cm_state == 5)) return false;
    return true;
}

void World::Impl::crowd_set(Agent& a, Mood m) {
    if (m == a.mood) return;
    const int me = int(&a - agents.data());
    clog << "person " << me << " (" << role_name(a.role) << ") " << mood_name(a.mood) << " -> " << mood_name(m) << " fear " << int(a.fear * 100.0f + 0.5f) << "%\n";
    a.mood = m; a.mood_t = 0.0f; a.manner = 0;
    if (m == Mood::Flee && a.taken) crowd_flee(a);
    if (m != Mood::Gather) { a.body = 0; a.ring = -1; }
}

void World::Impl::crowd_take(Agent& a) {
    if (a.pose == Pose::Sit || a.act == uint8_t(Act::SitDown) || a.act == uint8_t(Act::StandUp)) {
        if (a.seat >= 0) { const glm::vec3 sp = seat_stand_point(a.seat); a.pos = (glm::distance(a.from, sp) < 1.6f) ? a.from : sp; }
        else if (glm::dot(a.from, a.from) > 1.0f && glm::distance(a.from, a.pos) < 1.6f) a.pos = a.from;
    }
    a.act = 0; a.act_t = 0.0f; a.placed = 0;               // (what it had set down stays where it was)
    release(a);
    a.tasks.clear(); a.route.clear();
    a.pose = Pose::Stand; a.style = 0; a.stall_t = 0.0f; a.stall_d = 1e9f;
    if (a.role == Commuter && a.cm_state == 1) {           // (the seat on the bus it was walking to: given up)
        if (a.cm_bus >= 0 && a.cm_seat >= 0) agents[size_t(a.cm_bus)].bus_seats &= ~(1u << a.cm_seat);
        a.cm_bus = -1; a.cm_seat = -1; a.cm_state = 5;
    }
    a.taken = true;
}

void World::Impl::crowd_resume(Agent& a) {
    a.taken = false; a.body = 0; a.ring = -1; a.free_run = false;
    a.tasks.clear(); a.route.clear(); a.at_node = -1;
    a.pose = Pose::Stand; a.style = 0; a.speed = a.walk_v = 0.0f; a.aim = glm::vec3(0.0f);
    if (a.role == Commuter && a.cm_state == 0) a.cm_state = 5;
    if (a.role == Hiker) a.hk_wait = 0.0f;
}

void World::Impl::crowd_flee(Agent& a) {
    const int me = int(&a - agents.data());
    a.route.clear(); a.free_run = false; a.safe = a.pos;
    const glm::vec2 p(a.pos.x, a.pos.z), th(a.threat.x, a.threat.z);
    glm::vec2 away = p - th; const float dthr = glm::length(away);
    away = dthr > 0.1f ? away / dthr : glm::vec2(-std::sin(a.yaw), std::cos(a.yaw));
    const float off = (crowd::hash01(uint32_t(me), uint32_t(n_threats)) - 0.5f) * 1.3f;
    const glm::vec2 way(away.x * std::cos(off) - away.y * std::sin(off), away.x * std::sin(off) + away.y * std::cos(off));
    const int here = nearest_node(a.pos, a.zone ? int(a.zone) : -1);
    if (here >= 0 && glm::distance(glm::vec2(nodes[size_t(here)].p.x, nodes[size_t(here)].p.z), p) < 12.0f) {
        const uint8_t z = nodes[size_t(here)].zone;
        std::vector<std::pair<float, int>> cand;
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].zone != z) continue;
            const glm::vec2 q(nodes[i].p.x, nodes[i].p.z);
            const float dn = glm::distance(q, p);
            if (dn < 6.0f || dn > 90.0f) continue;
            const float dq = glm::distance(q, th);
            if (dq < dthr + 6.0f) continue;
            const glm::vec2 dir = (q - p) / dn;
            if (glm::dot(dir, away) < -0.1f) continue;
            cand.push_back({ dq - 0.5f * dn + 8.0f * glm::dot(dir, way), int(i) });
        }
        std::sort(cand.begin(), cand.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
        if (cand.size() > 4) cand.resize(4);
        if (hearing) {
            // (one probe per place and threat a step, shared: npc_impl.h flee_heard)
            if (flee_heard_step != steps || flee_heard_from != a.threat || flee_heard.size() != nodes.size()) {
                flee_heard.assign(nodes.size(), -1.0f); flee_heard_from = a.threat; flee_heard_step = steps;
            }
            for (auto& c : cand) {
                float& heard = flee_heard[size_t(c.second)];
                if (heard < 0.0f && probes_left > 0) { heard = hearing(a.threat, nodes[size_t(c.second)].p + glm::vec3(0.0f, 1.6f, 0.0f)); ++n_probes; --probes_left; }
                if (heard > 0.0f) c.first += 0.8f * std::min(heard, 30.0f);      // (none left this step: chosen by the way alone)
            }
        }
        std::sort(cand.begin(), cand.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
        for (const auto& c : cand) {
            std::vector<int> r = route(here, c.second);
            if (r.empty()) continue;
            a.route = r;
            if (glm::distance(a.pos, nodes[size_t(here)].p) > 0.5f) a.route.push_back(here);
            a.safe = nodes[size_t(c.second)].p;
            return;
        }
        return;                                            // (nowhere: hides where it is)
    }
    if (!ground_h) return;
    a.free_run = true;
    const float r = crowd::hash01(uint32_t(me), 91u) * 20.0f + 35.0f;
    a.safe = glm::vec3(p.x + way.x * r, a.pos.y, p.y + way.y * r);
}

bool World::Impl::crowd_run_free(Agent& a, glm::vec3 to, float dt, float v) {
    auto ok = [&](float x, float z) { return !ground_ok || ground_ok(x, z); };
    glm::vec2 p(a.pos.x, a.pos.z);
    const glm::vec2 d = glm::vec2(to.x, to.z) - p;
    const float dl = glm::length(d);
    if (dl < (v > 2.0f ? 1.5f : 0.35f)) { a.speed = a.walk_v = 0.0f; a.pose = Pose::Stand; return true; }
    const glm::vec2 want = d / dl;
    glm::vec2 dir = want; bool found = false;
    for (int k = 0; k < 7 && !found; ++k) {
        const float t = k == 0 ? 0.0f : 0.5f * float((k + 1) / 2) * ((k & 1) ? 1.0f : -1.0f);
        const glm::vec2 c(want.x * std::cos(t) - want.y * std::sin(t), want.x * std::sin(t) + want.y * std::cos(t));
        if (ok(p.x + c.x * 2.5f, p.y + c.y * 2.5f) && ok(p.x + c.x * 6.0f, p.y + c.y * 6.0f)) { dir = c; found = true; }
    }
    if (!found) { a.speed = a.walk_v = 0.0f; a.pose = Pose::Stand; return true; }
    a.yaw = wrap_pi(a.yaw + std::clamp(wrap_pi(yaw_of(dir) - a.yaw), -4.0f * dt, 4.0f * dt));
    a.walk_v += std::clamp(std::min(v, 0.4f + dl * 1.5f) - a.walk_v, -4.0f * dt, 5.0f * dt);
    p += glm::vec2(std::sin(a.yaw), -std::cos(a.yaw)) * (a.walk_v * dt);
    a.pos = glm::vec3(p.x, ground_h ? stop_floor(p, ground_h(p.x, p.y)) : a.pos.y, p.y);
    a.speed = a.walk_v; a.pose = a.walk_v > 2.0f ? Pose::Run : Pose::Walk; a.style = 0;
    { a.ped = true; a.ped_at = a.pos; }                            // (the traffic brakes for somebody running near the road)
    return false;
}

bool World::Impl::crowd_step(Agent& a, float dt) {
    if (a.mood == Mood::Calm || !crowd_can(a)) { a.rising = false; return false; }
    if (!a.taken) {
        // (somebody who only looks up from a seat or a job stays at it; getting into or out of a car or
        //  a seat is finished first)
        if (a.mood == Mood::Alert && (a.pose == Pose::Sit || a.pose == Pose::Work || a.act != 0)) return false;
        if (a.act == uint8_t(Act::CarEnter) || a.act == uint8_t(Act::CarExit)) return false;
        // UP FROM THE SEAT FIRST (2026-12-02): somebody sitting, or sitting down, who runs, hides or goes to
        // look was put on his feet beside the seat in one step - the seat pose to a standing run in a frame.
        // Now he gets up: the StandUp act at twice its pace (a sit-down under way turns round where it is),
        // then the crowd has him.
        if (!a.rising && ((a.pose == Pose::Sit && a.act == 0) || a.act == uint8_t(Act::SitDown))) {
            const glm::vec3 seat = a.act == uint8_t(Act::SitDown) ? a.aim : a.pos;
            if (a.seat >= 0 && (glm::dot(a.from, a.from) < 1.0f || glm::distance(a.from, seat) > 1.6f)) {
                a.from = seat_stand_point(a.seat); a.from.y = nodes[size_t(std::max(seats[size_t(a.seat)].node, 0))].p.y;
            }
            const float u = a.act == uint8_t(Act::SitDown) ? std::clamp(a.act_t / kActTime[int(Act::SitDown)], 0.0f, 1.0f) : 1.0f;
            if (glm::dot(a.from, a.from) > 1.0f && glm::distance(a.from, seat) < 1.6f) {
                a.act = uint8_t(Act::StandUp); a.act_t = (1.0f - u) * kActTime[int(Act::StandUp)];
                a.aim = seat; a.pos = a.from; a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; a.rising = true;
            }
        }
        if (a.rising && a.act != uint8_t(Act::StandUp)) a.rising = false;
        if (a.rising) {
            a.act_t += 2.0f * dt;
            if (a.act_t < kActTime[int(Act::StandUp)]) return true;
            a.rising = false;
        }
        crowd_take(a);
        if (a.mood == Mood::Flee) crowd_flee(a);
    }
    const glm::vec2 to_th(a.threat.x - a.pos.x, a.threat.z - a.pos.z);
    switch (a.mood) {
    case Mood::Alert:              // (stops, turns to the sound, looks; the first seconds startled)
        a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; a.style = 0;
        a.manner = a.mood_t < 3.0f ? 1 : 0;
        if (glm::dot(to_th, to_th) > 0.01f) turn_to(a, yaw_of(to_th), dt);
        break;
    case Mood::Hide:               // (down where it is, the back to the threat)
        a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f; a.style = 0; a.manner = 0;
        if (glm::dot(to_th, to_th) > 0.01f) turn_to(a, yaw_of(-to_th), dt);
        break;
    case Mood::Flee: {
        const float v = run_speed(a);
        bool there = false;
        if (!a.route.empty()) {
            bool arrived = false;
            walk_toward(a, nodes[size_t(a.route.back())].p, dt, arrived, 0.8f, v);
            if (arrived) { a.at_node = a.route.back(); a.route.pop_back(); there = a.route.empty(); }
        } else if (a.free_run) there = crowd_run_free(a, a.safe, dt, v);
        else there = true;
        // (held up - a car, a wall, a crowd in a doorway - for kFleeStuck s: it hides where it is)
        a.stuck_t = a.speed < 0.4f ? a.stuck_t + dt : 0.0f;
        if (a.stuck_t > crowd::kFleeStuck) { there = true; clog << "person " << int(&a - agents.data()) << " cannot run on: hides where it is\n"; }
        if (there) { a.speed = a.walk_v = 0.0f; a.pose = Pose::Stand; a.route.clear(); a.free_run = false; a.stuck_t = 0.0f; crowd_set(a, Mood::Hide); }
        break; }
    case Mood::Gather: {
        const BodyAt* b = body_of(a.body);
        if (!b) { a.stay = 0.0f; a.pose = Pose::Stand; a.speed = 0.0f; break; }
        glm::vec2 room(0.0f); float rd = crowd::kMakeRoom;
        for (const glm::vec3& m : make_room) { const float d = glm::distance(glm::vec2(m.x, m.z), glm::vec2(b->pos.x, b->pos.z)); if (d < rd) { rd = d; room = glm::vec2(m.x - b->pos.x, m.z - b->pos.z); } }
        if (glm::dot(room, room) > 1e-6f) room = glm::normalize(room);
        glm::vec3 slot = crowd::ring_slot(b->pos, a.ring, b->id, room);
        const float r = glm::distance(glm::vec2(slot.x, slot.z), glm::vec2(b->pos.x, b->pos.z));
        a.manner = crowd::ring_manner(a.ring, b->id, r, glm::dot(room, room) > 0.0f);
        const bool on_land = a.role == Hiker || a.role == Commuter || nearest_node(a.pos, a.zone ? int(a.zone) : -1) < 0
                          || glm::distance(nodes[size_t(nearest_node(a.pos, a.zone ? int(a.zone) : -1))].p, a.pos) > 15.0f;
        slot.y = on_land && ground_h ? stop_floor(glm::vec2(slot.x, slot.z), ground_h(slot.x, slot.z)) : a.pos.y;
        bool arrived = false;
        if (glm::distance(glm::vec2(slot.x, slot.z), glm::vec2(a.pos.x, a.pos.z)) > 0.45f) {
            if (on_land) arrived = crowd_run_free(a, slot, dt, 1.3f);
            else walk_toward(a, slot, dt, arrived, 0.1f);
        } else arrived = true;
        if (arrived) {
            const glm::vec2 to_b(b->pos.x - a.pos.x, b->pos.z - a.pos.z);
            a.pose = Pose::Stand; a.speed = a.walk_v = 0.0f;
            if (glm::dot(to_b, to_b) > 0.01f) turn_to(a, yaw_of(to_b), dt);
            a.style = a.manner == kRingWatch ? 7 : a.manner == kRingPhone ? 3 : a.manner == kRingPoint ? 5 : 0;
            a.aim = b->pos + glm::vec3(0.0f, 0.2f, 0.0f);
        }
        break; }
    default: break;
    }
    return true;
}

void World::Impl::crowd_threats() {
    probes_left = kProbesPerStep;          // (a new step: npc_impl.h)
    for (const Threat& t : threats_in) {
        ++n_threats;
        const bool gun = t.kind == ThreatKind::Shot || t.kind == ThreatKind::Blast;
        if (gun) for (BodyAt& b : bodies) if (glm::distance(b.pos, t.pos) < 200.0f) b.last_shot = clock;
        // WHERE IT COMES FROM (one source: the same place within 10 m, heard again within 3 s). A burst's next
        // rounds within 0.8 s of the last full hearing only keep the fear up - no new hearing for each - and a
        // source that has gone on for kBurstHold s frightens only those it is close to (kFlee): got used to.
        Src* src = nullptr;
        for (Src& s : srcs) if (glm::distance(s.p, t.pos) < 10.0f && clock - s.last < 3.0f) { src = &s; break; }
        if (!src) { srcs.push_back({ t.pos, clock, -1e9f, clock }); src = &srcs.back(); }
        src->last = clock;
        const bool old_burst = clock - src->t0 > crowd::kBurstHold;
        if (t.kind == ThreatKind::Shot && clock - src->full < 0.8f) {
            if (!old_burst)
                for (Agent& a : agents) if (a.kind == Kind::Person && a.fear > 0.05f && glm::distance(a.threat, t.pos) < 12.0f) { a.since = 0.0f; a.fear = std::min(1.0f, a.fear + 0.02f); }
            continue;
        }
        src->full = clock;
        // (a blast high in the sky - flak, a rocket's stage - makes people look up, not run)
        const bool air = t.kind == ThreatKind::Blast && ground_h && t.pos.y - ground_h(t.pos.x, t.pos.z) > crowd::kAirBurst;
        const float reach = t.kind == ThreatKind::Blast ? 2500.0f : t.kind == ThreatKind::Shot ? 1200.0f : t.kind == ThreatKind::Crash ? 300.0f : 80.0f;
        std::vector<std::pair<float, int>> near;
        for (size_t i = 0; i < agents.size(); ++i) {
            const Agent& a = agents[i];
            if (!crowd_can(a)) continue;
            const float d = glm::distance(a.pos, t.pos);
            if (d < reach) near.push_back({ d, int(i) });
        }
        std::sort(near.begin(), near.end());
        int heard = 0, probes = 0;
        for (size_t k = 0; k < near.size(); ++k) {
            Agent& a = agents[size_t(near[k].second)];
            const glm::vec3 ear = a.pos + glm::vec3(0.0f, 1.6f, 0.0f);
            // (the nearest 48 are asked what is between while the step's probes for threats last - npc_impl.h kProbesPerStep; further ones are taken as half hidden)
            const float loss = !hearing ? 0.0f : (k < 48 && probes_left > kProbesForFlight) ? (++probes, --probes_left, hearing(t.pos, ear)) : 10.0f;
            float f = crowd::fear_of(t.kind, t.loud, glm::distance(ear, t.pos), loss);
            if (air) f = std::min(f, crowd::kCrashMax);
            if (old_burst && f < crowd::kFlee) continue;          // (a gun that has gone on for long: only who it is close to is frightened anew)
            if (f < 0.01f || !crowd::rearms(a.fear, f) || (a.numb > 0.0f && f < crowd::kFlee)) continue;      // (much weaker than the fear it has, or worn out lately: got used to)
            ++heard;
            const glm::vec3 was = a.threat;
            a.fear = crowd::add_fear(a.fear, f); a.since = 0.0f; a.threat = t.pos;
            if (f >= crowd::kFlee) { a.close_t = 0.0f; a.numb = 0.0f; }      // (close: it counts, used to it or not)
            const Mood m = crowd::react(a.fear, a.mood == Mood::Gather ? Mood::Calm : a.mood);
            if (m != a.mood && !(a.mood == Mood::Gather && m == Mood::Calm)) crowd_set(a, m);
            else if (a.mood == Mood::Flee && a.taken && glm::distance(was, t.pos) > 15.0f) crowd_flee(a);      // (from somewhere else now)
        }
        n_probes += probes;
        // the drivers: on the road the foot goes down; on the site they stop and duck
        int spooked = 0;
        if (gun) {
            const float cr = t.kind == ThreatKind::Blast ? 400.0f : 150.0f;
            for (Agent& c : agents) {
                if (c.kind != Kind::Car || c.gone > 0.0f || c.driverless || c.hidden || glm::distance(c.pos, t.pos) > cr) continue;
                if (c.cs == Cruise || c.cs == Approach) { if (c.spook <= 0.0f) { c.v_base = c.v_want; c.v_want = c.v_base * 1.3f; } c.spook = 20.0f; ++spooked; }
                else if (c.cs == OnPath) { if (c.v_base > 0.0f) c.v_want = c.v_base; c.spook = 15.0f; c.v_base = 0.0f; ++spooked; }
            }
            if (commute) commute->scare(t.pos, t.kind == ThreatKind::Blast ? 500.0f : 180.0f, 25.0f);
        }
        static const char* kKind[4] = { "shot", "blast", "crash", "fall" };
        clog << "threat " << kKind[int(t.kind) & 3] << " at (" << int(t.pos.x) << ", " << int(t.pos.z) << "): " << near.size() << " within " << int(reach) << " m, " << heard << " frightened, " << probes << " probes, " << spooked << " drivers spooked\n";
    }
    threats_in.clear();
    srcs.erase(std::remove_if(srcs.begin(), srcs.end(), [&](const Src& s) { return clock - s.last > 3.0f; }), srcs.end());
}

void World::Impl::crowd_tick(float dt) {
    clock += dt;
    // (who sees somebody run takes on part of his fear - twice a second)
    if (steps % 5 == 0) {
        std::vector<int> run;
        for (size_t i = 0; i < agents.size(); ++i) if (agents[i].mood == Mood::Flee && agents[i].taken && agents[i].fear > 0.3f && agents[i].speed > 1.5f) run.push_back(int(i));
        for (int r : run)
            for (Agent& o : agents) {
                if (&o == &agents[size_t(r)] || o.mood == Mood::Flee || o.mood == Mood::Hide || !crowd_can(o) || o.numb > 0.0f) continue;
                const float d = glm::distance(o.pos, agents[size_t(r)].pos);
                const float f = crowd::spread(agents[size_t(r)].fear, d);
                if (f <= o.fear + 0.05f) continue;
                o.fear = f; o.since = 0.0f; o.threat = agents[size_t(r)].threat;
                const Mood m = crowd::react(o.fear, o.mood == Mood::Gather ? Mood::Calm : o.mood);
                if (m != o.mood && !(o.mood == Mood::Gather && m == Mood::Calm)) { clog << "  (seen running: person " << r << ")\n"; crowd_set(o, m); }
            }
    }
    for (Agent& a : agents) {
        if (a.kind != Kind::Person) continue;
        if (a.mood == Mood::Calm && a.fear <= 0.0f) { a.numb = std::max(0.0f, a.numb - dt); a.afraid_t = 0.0f; continue; }
        if (!crowd_can(a)) { if (a.role != Officer) { a.mood = Mood::Calm; a.fear = 0.0f; a.taken = false; a.body = 0; a.ring = -1; } continue; }      // (an officer at a scene stands as the crowd does round a body: his own - npc_traffic.cpp step_officer)
        a.since += dt; a.mood_t += dt; a.close_t += dt; a.numb = std::max(0.0f, a.numb - dt);
        a.afraid_t = (a.mood == Mood::Calm || a.mood == Mood::Gather) ? 0.0f : a.afraid_t + dt;
        a.fear = crowd::decay(a.fear, dt, a.since);
        if (a.fear < 0.01f) a.fear = 0.0f;
        Mood n = crowd::next_mood(a.mood, a.fear, a.mood_t, false);
        // (WORN OUT: afraid long enough with nothing close - calm, whatever else it still hears)
        if (crowd::worn_out(a.afraid_t, a.close_t)) {
            clog << "person " << int(&a - agents.data()) << " (" << role_name(a.role) << ") worn out after " << int(a.afraid_t) << " s " << mood_name(a.mood) << ": calm\n";
            a.fear = 0.0f; n = Mood::Calm; a.numb = crowd::kNumb;
        }
        if (a.mood == Mood::Gather) { a.stay -= dt; if (a.stay <= 0.0f || !body_of(a.body)) { n = Mood::Calm; a.looked = a.body; } }      // (looked: it does not come back to the same body)
        if (n != a.mood) {
            crowd_set(a, n);
            if (n == Mood::Calm && a.taken) crowd_resume(a);
        }
    }
}

void World::Impl::crowd_gather() {
    if (steps % 10 != 0) return;
    for (BodyAt& b : bodies) {
        const int lim = crowd::gather_limit(clock - b.t0, b.delay, clock - b.last_shot);
        if (lim <= 0 || clock < b.next) continue;
        int have = 0;
        for (const Agent& a : agents) have += (a.kind == Kind::Person && a.mood == Mood::Gather && a.body == b.id) ? 1 : 0;
        if (have >= lim) continue;
        int best = -1; float bd = crowd::kGatherReach;
        for (size_t i = 0; i < agents.size(); ++i) {
            const Agent& a = agents[i];
            if (!crowd_can(a) || a.fear > 0.15f || !(a.mood == Mood::Calm || a.mood == Mood::Alert) || a.looked == b.id) continue;
            if (a.act == uint8_t(Act::CarEnter) || a.act == uint8_t(Act::CarExit) || (a.role == Commuter && a.cm_state == 1)) continue;
            const float d = glm::distance(a.pos, b.pos);
            if (d < bd) { bd = d; best = int(i); }
        }
        if (best < 0) continue;
        Agent& a = agents[size_t(best)];
        a.fear = 0.0f;
        crowd_set(a, Mood::Gather);
        a.body = b.id; a.ring = b.slots++; a.stay = crng.range(crowd::kStayMin, crowd::kStayMax);
        b.next = clock + crng.range(2.0f, 6.0f);
        clog << "person " << best << " (" << role_name(a.role) << ") comes to look at body " << b.id << " (" << int(bd) << " m off, place " << a.ring << ", " << (have + 1) << " of " << lim << " now)\n";
    }
}

}  // namespace vibe::npc
