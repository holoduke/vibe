// THE SERVER MODULE - see server.h.
#include "server/server.h"

#include "npc/cost.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace vibe::server {

namespace sk = npc::shark;

Server::Server(World& w) : w_(w) {}

uint32_t Server::report(npc::IncidentKind kind, glm::vec3 pos, float severity, float radius) {
    if (!security_on_ || !npc_ || npc_->replica()) return 0;
    if (int(kind) < 0 || int(kind) >= int(npc::IncidentKind::kCount) || !std::isfinite(pos.x + pos.y + pos.z)) return 0;
    const uint32_t id = security_.report(kind, pos, severity, radius);
    log_ += security_.take_log();
    return id;
}

void Server::step(float dt, float fast) {
    step_roads(dt, fast);
    step_medic(dt * fast);
    step_quarry(dt * fast);
    step_works(dt * fast);
    step_taxi(std::min(dt, 0.05f));
    step_services(dt);
}

// ---- the gates' booms (npc/gate.h): every barrier's step, its bar on the lane ----
void Server::step_gates(float dt) {
    npc::cost::Scope cs_(npc::cost::Lights);
    npc::VehicleSpace& V = space_;
    // (what each one sees, and the locks, as the step began)
    std::vector<bool> down(w_.gates.size());
    for (size_t k = 0; k < w_.gates.size(); ++k) down[k] = w_.gates[k].g.st == npc::GateBarrier::Down;
    for (size_t k = 0; k < w_.gates.size(); ++k) {
        GateBar& b = w_.gates[k];
        const int was = int(b.g.st), was_through = b.g.through;
        const npc::GateSeen s = npc::gate_look(b.g, V);
        npc::gate_step(b.g, s, b.g.after < 0 || size_t(b.g.after) >= down.size() || down[size_t(b.g.after)], dt);
        if (b.g.through != was_through) say("[gates] " + b.name + ": through, " + std::to_string(b.g.through));
        if (int(b.g.st) != was) {
            static const char* nm[5] = { "down", "checking", "rising", "up", "falling" };
            say("[gates] " + b.name + ": " + nm[int(b.g.st)]);
        }
        const uint32_t key = npc::vs_key(npc::VSys::None, kGateBarKey + uint32_t(k));
        const npc::VBox box = npc::vs_box(key, b.bar, b.yaw, 0.3f, 0.6f, 0.0f, npc::kVsParked);
        if (!b.g.blocks()) b.barred = false;
        else if (!b.barred) b.barred = V.free(box, 0.3f);      // (down only where nothing stands)
        if (b.barred) V.put(box); else V.drop(key);
    }
}

// ---- the traffic centre and the bars of its red lights ----
void Server::step_lights(float dt) {
    if (w_.lights.empty() && w_.crossings.count() == 0) return;
    npc::cost::Scope cs_(npc::cost::Lights);
    // (2026-12-04, the cost meter: the centre counted the vehicles at every approach and laid every bar anew in EVERY
    //  frame - 14 us a frame at 140 frames a second for lights that change every few seconds. Ten times a second, with
    //  the time that passed: the NPC world's own step.)
    light_acc_ += dt;
    if (light_acc_ < 0.1f) return;
    dt = light_acc_; light_acc_ = 0.0f;
    npc::VehicleSpace& V = space_;
    // THE CENTRE: it sees the space as the last step left it (every system's vehicles; the bars are no vehicles)
    w_.centre.tick(dt, V);
    for (size_t k = 0; k < w_.lights.size(); ++k) {
        LightHead& s = w_.lights[k];
        const uint32_t key = npc::vs_key(npc::VSys::None, kLightBarKey + uint32_t(k));
        const npc::VBox b = npc::vs_box(key, s.bar, s.yaw, 0.35f, s.half_w, 0.0f, npc::kVsParked);
        // (red, or the box's exit is full and its first car can still stop: npc/traffic_centre.h TcApproach::keep_clear)
        const bool red = w_.light(s) == 2 || w_.centre.keep_clear(s.junction, s.approach);
        if (!red) s.barred = false;
        else if (!s.barred) s.barred = V.free(b, 0.4f);        // (down only when nothing is on the line)
        if (s.barred) V.put(b); else V.drop(key);
    }
    // THE CROSSINGS (npc/crossing.h): who may step off the kerb, and the bars before the zebras
    if (w_.crossings.count() > 0 && (!npc_ || !npc_->replica())) { w_.crossings.tick(dt, V, &w_.centre); log_ += w_.crossings.take_log(); }
}

// ---- the doors (npc/door.h) ----
// Who is near is looked up five times a second (a door is slow; the people are many); the leaves move every step.
void Server::step_doors(float dt, const std::vector<glm::vec3>* feet) {
    if (w_.doors.empty()) return;
    npc::cost::Scope cs_(npc::cost::Doors);
    door_scan_ -= dt;
    if (door_scan_ <= 0.0f) {
        door_scan_ = 0.2f;
        std::vector<glm::vec3> folk, players;
        if (feet) players = *feet;
        else for (const PlayerIn& p : players_) if (p.on_foot) players.push_back(p.feet);
        if (npc_)
            for (const npc::View& v : npc_->state())
                if (v.kind == npc::Kind::Person && !v.hidden) folk.push_back(v.pos);
        for (DoorEnt& d : w_.doors) {
            d.at_it = false; d.blocked = false;
            if (d.def.flags & door::kLocked) continue;
            const bool autom = (d.def.flags & door::kAuto) != 0, npc_opens = (d.def.flags & door::kNpcOpens) != 0;
            const bool moving_shut = !d.st.want && d.st.open > 0.0f;
            if (!autom && !npc_opens && !moving_shut && d.st.open < 1.0f) continue;
            const float r_auto = door::kNearAuto + 0.5f * d.def.width, r_npc = (autom ? door::kNearAuto : door::kNpcOpen) + 0.5f * d.def.width;
            auto at = [&](const glm::vec3& p, float r) {
                const float dx = p.x - d.mid.x, dz = p.z - d.mid.z;
                return dx * dx + dz * dz < r * r && p.y > d.mid.y - 1.2f && p.y < d.mid.y + 1.6f;
            };
            for (const glm::vec3& p : folk) {
                if (!at(p, std::max(r_npc, d.def.width + 0.6f))) continue;
                if ((autom || npc_opens) && at(p, r_npc)) d.at_it = true;
                if (door::in_way(d.def, d.st.open, p, 0.3f)) d.blocked = true;
            }
            for (const glm::vec3& p : players) {
                if (!at(p, std::max(r_auto, d.def.width + 0.6f))) continue;
                if (autom && at(p, r_auto)) d.at_it = true;
                if (door::in_way(d.def, d.st.open, p, 0.35f)) d.blocked = true;
            }
        }
    }
    for (DoorEnt& d : w_.doors) {
        const bool rest = !d.at_it && ((!d.st.want && d.st.open <= 0.0f) || (d.st.want && d.st.open >= 1.0f && d.def.close_after <= 0.0f && !d.st.by_npc && !(d.def.flags & door::kAuto)));
        if (rest) continue;
        door::step(d.def, d.st, dt, d.blocked, d.at_it);
    }
}
door::Use Server::use_door(size_t k) {
    if (k >= w_.doors.size()) return door::Use::Locked;
    return door::use(w_.doors[k].def, w_.doors[k].st);
}

void Server::step_roads(float dt, float fast) {
    ++steps_;
    npc::VehicleSpace* S = space_ptr();
    std::vector<glm::vec3> feet, eyes;
    std::vector<glm::vec2> dirs;
    for (const PlayerIn& p : players_) {
        eyes.push_back(p.eye); dirs.push_back(p.look);
        if (p.on_foot) feet.push_back(p.feet);
    }
    const bool mine = npc_ && !npc_->replica();
    if (mine) {
        npc_->set_walkers(feet);
        npc_->set_eyes(eyes);
        npc_->set_eye_dirs(dirs);
        npc_->set_space(S);
        // what stands on the roads: the host process's list, and the bars as the last step left them
        std::vector<npc::Obstacle> obs = obstacles_;
        for (size_t k = 0; k < w_.gates.size(); ++k) {
            const GateBar& b = w_.gates[k];
            if (!b.barred) continue;
            npc::Obstacle o;
            o.id = kGateBarObstacle + uint32_t(k); o.pos = b.bar; o.yaw = b.yaw; o.half_w = 0.6f; o.half_l = 0.3f;
            obs.push_back(o);
        }
        for (size_t k = 0; k < w_.lights.size(); ++k) {
            const LightHead& s = w_.lights[k];
            if (!s.barred) continue;
            npc::Obstacle o;
            o.id = kLightBarObstacle + uint32_t(k); o.pos = s.bar; o.yaw = s.yaw; o.half_w = s.half_w; o.half_l = 0.35f;
            obs.push_back(o);
        }
        for (size_t k = 0; k < w_.crossings.bars().size(); ++k) {
            const npc::CrossingBar& s = w_.crossings.bars()[k];
            if (!s.down) continue;
            npc::Obstacle o;
            o.id = kCrossBarObstacle + uint32_t(k); o.pos = s.pos; o.yaw = s.yaw; o.half_w = s.half_w; o.half_l = 0.35f;
            obs.push_back(o);
        }
        npc_->set_obstacles(obs);
    }
    if (medic_ && !medic_->replica()) { medic_->set_space(S); medic_->set_planner(npc_ ? &npc_->planner() : nullptr); }
    if (quarry_ && !quarry_->replica()) quarry_->set_space(S);
    if (works_ && !works_->replica()) works_->set_space(S);
    if (S) {
        S->set_eyes(eyes, dirs);
        S->drop_system(npc::VSys::Player);
        for (const CarIn& c : cars_) {
            if (!std::isfinite(c.c.x + c.c.z) || c.c.y < -1000.0f) continue;
            npc::VBox b = npc::vs_box(npc::vs_key(npc::VSys::Player, c.index), c.c, c.yaw, c.half_l, c.half_w, 0.0f, npc::kVsPhysical);
            if (std::isfinite(c.vel.x + c.vel.y)) b.vel = c.vel;
            S->put(b);
        }
        step_gates(dt * fast);
        step_doors(dt * fast);
        step_lights(dt * fast);
        S->drop_system(npc::VSys::Walker);
        for (size_t i = 0; i < feet.size(); ++i)
            S->put(npc::vs_box(npc::vs_key(npc::VSys::Walker, uint32_t(i)), feet[i], 0.0f, 0.35f, 0.35f, 0.0f, npc::kVsPerson));
    }
    step_npc(dt * fast);
}

void Server::step_npc(float dt) {
    if (!npc_) return;
    npc_->set_time_of_day(hour_);
    for (float left = dt; left > 1e-5f; left -= 0.1f) npc_->update(std::min(left, 0.1f));
}

void Server::step_medic(float dt) { if (medic_) { npc::cost::Scope cs_(npc::cost::Medic); medic_->update(dt); } }
void Server::step_taxi(float dt) { if (taxi_) { npc::cost::Scope cs_(npc::cost::Taxi); taxi_->step(dt); } }
void Server::step_quarry(float dt) { if (quarry_) { npc::cost::Scope cs_(npc::cost::Quarry); quarry_->update(dt); } }
void Server::step_works(float dt) { if (works_) { npc::cost::Scope cs_(npc::cost::Works); works_->update(dt); log_ += works_->take_log(); } }

void Server::step_services(float dt) {
    step_security(dt);
    step_sharks(dt);
}

// ---- the security centre (npc/security.h): dispatch, and the flares before a scene that is held ----
void Server::step_security(float dt) {
    if (!security_on_ || !npc_ || npc_->replica() || dt <= 0.0f) return;
    npc::cost::Scope cs_(npc::cost::Security);
    sec_acc_ += dt;
    if (sec_acc_ < 0.2f) return;
    const float step = sec_acc_; sec_acc_ = 0.0f;
    police_.clear();
    npc_->police_units(police_);
    std::vector<npc::SecUnit> units;
    for (const auto& u : police_) { npc::SecUnit s; s.id = u.id; s.pos = u.pos; s.state = u.state; s.able = u.able; units.push_back(s); }
    std::vector<npc::SecOrder> orders;
    security_.tick(step, units, orders);
    for (const npc::SecOrder& o : orders) {
        if (o.what == npc::SecOrder::Release) { npc_->police_release(o.unit); continue; }
        if (!npc_->police_send(o.unit, o.pos, o.hold_s, o.stand_off)) security_.cannot(o.incident);
    }
    log_ += security_.take_log();
    // a line of flares across the unit's side of the hole
    const npc::Incident* held = nullptr;
    for (const npc::Incident& i : security_.incidents()) if (i.state == npc::Incident::OnScene && (!held || i.severity > held->severity)) held = &i;
    if (!held) { w_.flares.clear(); flares_for_ = 0; }
    else if (flares_for_ != held->id) {
        flares_for_ = held->id; w_.flares.clear();
        glm::vec3 up(0.0f);
        for (const auto& u : police_) if (u.id == held->unit) up = u.pos;
        glm::vec2 to(held->pos.x - up.x, held->pos.z - up.z);
        const float l = glm::length(to);
        if (l > 1.0f) {
            to /= l;
            const glm::vec2 side(-to.y, to.x);
            auto lay = [&](glm::vec2 q) { w_.flares.push_back(glm::vec3(q.x, (ground_ ? ground_(q.x, q.y) : held->pos.y) + 0.05f, q.y)); };
            // (a row across the lane the car came up, two thirds of the way to the hole, and one by the car)
            const float along = std::max(l - held->radius - 7.0f, 6.0f);
            for (float s : { -2.6f, -0.4f, 1.8f }) lay(glm::vec2(up.x, up.z) + to * (along + 1.2f * std::abs(s)) + side * (s + 2.5f));
            lay(glm::vec2(up.x, up.z) - to * 9.0f + side * 1.5f);
            char b[96]; std::snprintf(b, sizeof(b), "[security] incident %u: %zu flares set out on the road", held->id, w_.flares.size());
            say(b);
        }
    }
}

// ---- the sharks (npc/shark.h): streamed round every player, every player in the water is prey ----
void Server::step_sharks(float dt) {
    if (!sea_on_ || !sea_.top || !sea_.bed) return;
    npc::cost::Scope cs_(npc::cost::Sharks);
    std::vector<glm::vec3> eyes;
    std::vector<sk::Prey> prey;
    for (const PlayerIn& p : players_) {
        eyes.push_back(p.eye);
        sk::Prey q; q.pos = p.eye; q.vel = p.vel; q.in_water = p.in_water;
        prey.push_back(q);
    }
    if (eyes.empty()) return;
    sk::stream(w_.sharks, sea_, eyes.data(), int(eyes.size()), dt, shark_rule_);
    sk::Events ev;
    sk::step(w_.sharks, sea_, prey.data(), int(prey.size()), dt, ev);
    for (const sk::Bite& b : ev.bites)
        if (b.prey >= 0 && size_t(b.prey) < players_.size()) bites_.push_back({ players_[size_t(b.prey)].id, b.shark, b.damage, b.at });
}

uint32_t Server::stamp_ms(uint32_t now_ms) {
    const int s = npc_ ? npc_->step_count() : 0;
    const double ideal = double(s) * double(npc::kStep) * 1000.0;
    if (!anchored_ || s < npc_steps_ || std::abs(anchor_ms_ + ideal - double(now_ms)) > 400.0) { anchor_ms_ = double(now_ms) - ideal; anchored_ = true; }
    else if (s != npc_steps_) {
        // (the step ran in this frame: its moment is now, give or take a frame. The anchor follows slowly, so a
        //  world that runs a little faster or slower than the clock does not walk away from it.)
        const double err = double(now_ms) - (anchor_ms_ + ideal);
        anchor_ms_ += std::clamp(err - 8.0, -2.0, 2.0);
    }
    npc_steps_ = s;
    return uint32_t(std::max(anchor_ms_ + ideal, 1.0));
}

void Server::entities(std::vector<Ent>& out, uint32_t now_ms) {
    npc::cost::Scope cs_(npc::cost::Replication);
    const uint32_t stamp = stamp_ms(now_ms);
    if (npc_ && !npc_->replica()) views_to_ents(npc_->state(), stamp, cut_, out);
    world_to_ents(w_, out);
}

}  // namespace vibe::server
