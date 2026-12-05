// LASER SHOTS AT CARS (2026-12-01, the owner: "I cannot damage cars with the laser"). The laser is a
// straight ray now (combat.cpp: hitscan); here is what it meets of the cars and what it does to them.
//
//   finding      every car shown - the players' (jeep_all_) and the NPC world's (npc_cars_: traffic,
//                commuters, parked ones, ambulances, tippers) - as two boxes in its own frame: the body
//                below the windows and the cabin between the windscreen and the rear window, and a box
//                round each wheel. A ray that enters through a window goes on (the glass is
//                car_glass_ray's; whoever sits inside is npc_bolt_hits').
//   the damage   car_damage::shot (engine/car_damage.h): a scorch and a small dent where it lands, a tyre
//                blown, a piece whose hinge it lands next to loosened, heat in the engine bay or the fuel
//                tank - the engine's health follows the heat (car_engine_health), it smokes, then burns
//                (flames from the bonnet), and a burning car blows up by itself about 16 s later or when
//                shot again: car_explode_fx - the blast (fx.cpp spawn_explosion: fireball, debris, a fire
//                on the ground, the crowd's threat), every piece and window gone, two wheels off, the body
//                charred, cars near it hit and heated, people near it killed, its driver too.
//   a flat tyre  drawn squashed onto its rim (car_wheel_m), sparks off the rim while the car rolls; the
//                car simulated here loses grip and drags on that wheel (jeep.cpp: it pulls to that side).
//   NPC drivers  a shot car brakes to a stop (npc::World::push_car - the host's; a client sends
//                Event::NpcCarPush), the people round hear it (a threat).
//   the network  the shot itself is replayed on every machine (a remote laser shot is the same ray), and
//                a players' car's owner sends its damage (format 4 of the wire: tyres, burn, blown up).
//
// Hooks: VIBE_LOG_CAR_DAMAGE=1 (every shot at a car), VIBE_TEST_CAR_SHOOT=<car>,<frame>,<what>,<n>
// (the player turns to that car - jeep_all_ index, or -1: the nearest NPC car - and fires n laser
// shots 8 frames apart at what: 0 its front left tyre, 1 its engine bay, 2 its fuel tank; ,0 at the end: the
// player does not turn - the shot goes off to the side of the view, for a picture of the beam).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/car_damage.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/car_damage.h"
#include "engine/gpu_particles.h"
#include "engine/net/net.h"
#include "engine/log.h"
#include "npc/npc.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace vibe {

namespace {
bool g_log() { static const bool b = std::getenv("VIBE_LOG_CAR_DAMAGE") != nullptr; return b; }
bool g_off() { static const bool b = std::getenv("VIBE_NO_CAR_DAMAGE") != nullptr; return b; }
// The segment la + t ld (t 0..1) against a box: where it enters (t) and the face's normal. False: missed, or it starts inside.
bool seg_box(glm::vec3 la, glm::vec3 ld, glm::vec3 lo, glm::vec3 hi, float& t, glm::vec3& n, float& t_out) {
    float t0 = 0.0f, t1 = 1.0f;
    int ax = -1; float sg = 0.0f;
    for (int k = 0; k < 3; ++k) {
        if (std::abs(ld[k]) < 1e-8f) { if (la[k] < lo[k] || la[k] > hi[k]) return false; continue; }
        float ta = (lo[k] - la[k]) / ld[k], tb = (hi[k] - la[k]) / ld[k];
        float s = -1.0f;
        if (ta > tb) { std::swap(ta, tb); s = 1.0f; }
        if (ta > t0) { t0 = ta; ax = k; sg = s; }
        t1 = std::min(t1, tb);
        if (t0 > t1) return false;
    }
    if (ax < 0) return false;                 // (inside it from the start: the car the shooter sits in)
    t = t0; t_out = t1; n = glm::vec3(0.0f); n[ax] = sg;
    return true;
}
}  // namespace

bool VulkanEngine::car_tyre_flat(const JeepState& J, int w) const {
    if (!cdmg_ || w < 0 || w > 3) return false;
    auto it = cdmg_->cars.find(&J);
    return it != cdmg_->cars.end() && it->second && (it->second->st.flat & (1u << w));
}

bool VulkanEngine::car_shot_find(glm::vec3 a, glm::vec3 b, glm::vec3& hit, glm::vec3& n_out, JeepState*& car) {
    car = nullptr;
    if (!cdmg_ || g_off()) return false;
    const glm::vec3 ab = b - a;
    const float L2 = std::max(glm::dot(ab, ab), 1e-8f);
    float best = 2.0f;
    auto test = [&](JeepState* c) {
        if (!c || !c->posed || !c->loaded) return;
        const glm::vec3 cc(c->st.body[3]);
        const float tc = std::clamp(glm::dot(cc - a, ab) / L2, 0.0f, 1.0f);
        if (glm::distance(a + ab * tc, cc) > 9.0f) return;
        glm::vec3 lo(-0.9f, 0.2f, -2.2f), hi(0.9f, 1.5f, 2.2f);
        float hx = 0.9f;
        if (auto mit = cdmg_->models.find(c->dir); mit != cdmg_->models.end() && mit->second && mit->second->shape.hi.y > mit->second->shape.lo.y) {
            lo = mit->second->shape.lo; hi = mit->second->shape.hi; hx = mit->second->shape.hull_x;
        } else { float z0, z1; c->body_box(hx, z0, z1); lo = { -hx, 0.2f, z0 }; hi = { hx, 1.5f, z1 }; }
        hx = std::clamp(hx, 0.3f, std::max(std::abs(lo.x), std::abs(hi.x)));
        // the windows: the belt line (the side windows' foot) and the cabin's length
        float belt = hi.y, cz0 = 1e9f, cz1 = -1e9f;
        bool any_win = false;
        for (int w = 0; w < car_damage::kWindows; ++w) {
            if (!c->n_win[w]) continue;
            any_win = true;
            if (w >= car_damage::kWinDoorL) belt = std::min(belt, c->win_lo[w].y);
            cz0 = std::min(cz0, c->win_lo[w].z); cz1 = std::max(cz1, c->win_hi[w].z);
        }
        if (!any_win || cz0 > cz1) { cz0 = lo.z; cz1 = hi.z; }
        const glm::mat4 inv = glm::inverse(c->st.body);
        const glm::vec3 la(inv * glm::vec4(a, 1.0f)), ld = glm::vec3(inv * glm::vec4(b, 1.0f)) - la;
        float t_car = 2.0f, t_exit = 2.0f; glm::vec3 n_car(0.0f);
        int which = -1;                                   // 0 the body below the windows, 1 the cabin, 2 a wheel
        auto box = [&](glm::vec3 bl, glm::vec3 bh, int kind) {
            float t, t1; glm::vec3 n;
            if (bh.y > bl.y && seg_box(la, ld, bl, bh, t, n, t1) && t < t_car) { t_car = t; t_exit = t1; n_car = n; which = kind; }
        };
        box({ -hx, lo.y, lo.z }, { hx, belt, hi.z }, 0);
        if (belt < hi.y - 0.05f) box({ -hx * 0.92f, belt, cz0 }, { hx * 0.92f, hi.y, cz1 }, 1);
        for (int w = 0; w < 4; ++w) {
            const glm::vec3 wc = c->wheel_pos[w], e(0.5f * c->wheel_width, c->wheel_radius, c->wheel_radius);
            box(wc - e, wc + e, 2);
        }
        if (t_car > 1.0f || t_car >= best) return;
        // (in through a window - the cabin's face within a window's box: the glass is car_glass_ray's, whoever sits
        //  there npc_bolt_hits'; the shot goes on 0.8 m into the car - the seats, the dashboard, the bulkhead - and lands there)
        if (which == 1) {
            const glm::vec3 lp = la + ld * t_car;
            for (int w = 0; w < car_damage::kWindows; ++w)
                if (c->n_win[w] && glm::all(glm::greaterThanEqual(lp, c->win_lo[w] - glm::vec3(0.06f))) && glm::all(glm::lessThanEqual(lp, c->win_hi[w] + glm::vec3(0.06f)))) {
                    t_car = std::min(t_car + 0.8f / std::max(glm::length(ld), 1e-3f), std::max(t_car, t_exit - 0.01f));
                    break;
                }
            if (t_car > 1.0f || t_car >= best) return;
        }
        best = t_car;
        car = c;
        n_out = glm::normalize(glm::vec3(c->st.body * glm::vec4(n_car, 0.0f)));
    };
    for (JeepState* c : jeep_all_) test(c);
    for (const NpcCar& nc : npc_cars_) if (nc.agent >= 0) test(nc.car);
    if (!car) return false;
    hit = a + ab * best;
    return true;
}

void VulkanEngine::car_shot_apply(JeepState& J, glm::vec3 hit, glm::vec3 dir, bool ours) {
    if (!cdmg_ || g_off()) return;
    auto* C = cdmg_->car(J, true);
    if (!C || !C->model) return;
    const glm::mat4 inv = glm::inverse(J.st.body);
    const glm::vec3 lp(inv * glm::vec4(hit, 1.0f)), ld(inv * glm::vec4(dir, 0.0f));
    const float burn0 = C->st.burn;
    const car_damage::ShotOut o = car_damage::shot(C->st, C->model->pieces, lp, ld, C->model->toughness);
    ++C->changes; C->placed_dirty = true;
    if (cdmg_->bangs.size() < 32) cdmg_->bangs.push_back({ hit, 2.0f, 0.0f });       // (a knock where it hit: CarDamageState::sound)
    // sparks off the metal (a tyre: a puff of rubber dust instead)
    if (gpup::on()) {
        gpup::Burst s; s.kind = o.tyre >= 0 ? gpup::Smoke : gpup::Spark;
        s.count = o.tyre >= 0 ? 6 : 10;
        s.pos = hit - dir * 0.03f; s.pos_jit = glm::vec3(0.02f);
        s.vel = glm::reflect(dir, glm::normalize(-dir + glm::vec3(0.0f, 0.3f, 0.0f))) * (o.tyre >= 0 ? 1.5f : 6.0f); s.cone = 0.5f; s.speed_jit = 0.6f; s.vel_jit = 1.0f;
        s.size = o.tyre >= 0 ? 0.10f : 0.0016f; s.life = o.tyre >= 0 ? 1.2f : 0.3f; s.life_jit = 0.4f;      // (steel's flecks: engine/impact_sparks.h, 2026-12-04)
        s.color = o.tyre >= 0 ? glm::vec3(0.3f) : glm::vec3(1.0f, 0.6f, 0.25f); s.opacity = o.tyre >= 0 ? 0.5f : 1.0f;
        s.floor_y = car_ground(hit.x, hit.z) - 0.02f;
        gpup::emit(s);
    }
    // the NPC world: people hear it; its car brakes to a stop (a blown tyre, a hot engine: at once; else it may drive on)
    int agent = -1;
    for (const NpcCar& nc : npc_cars_) if (nc.car == &J) agent = nc.agent;
    if (npc_ && ours) {
        npc_->threat(npc::Threat{ hit, npc::crowd::kShotDb - 6.0f, npc::ThreatKind::Shot });
        if (agent >= 0 && agent < int(npc_views_.size()) && (o.tyre >= 0 || C->st.burn > 0.25f)) {
            const npc::View& v = npc_views_[size_t(agent)];
            const glm::vec3 dv = -glm::vec3(std::sin(v.yaw), 0.0f, -std::cos(v.yaw)) * v.speed;
            if (glm::length(dv) > 0.3f) {
                if (!npc_->replica()) npc_->push_car(agent, dv, 0.0f);
                else if (net_) {
                    net::Event e{};
                    e.kind = net::Event::NpcCarPush; e.from = net_->id(); e.to = uint32_t(agent);
                    e.a[0] = dv.x; e.a[2] = dv.z; e.b[0] = 0.0f;
                    net_->send_event(e);
                }
            }
        }
    }
    if (g_log() || std::getenv("VIBE_LOG_BOLT"))
        log::infof("[car shot] %s%s at (%.2f, %.2f, %.2f) of the car: %s%s%s, burn %.2f -> %.2f%s",
                   J.dir.c_str(), agent >= 0 ? " (NPC)" : "", double(lp.x), double(lp.y), double(lp.z),
                   o.tyre >= 0 ? "a tyre blown" : o.bay ? "the engine bay" : o.tank ? "the fuel tank" : "the body",
                   o.off ? ", a piece off" : "", o.tyre >= 0 ? (o.tyre == 0 ? " (front left)" : o.tyre == 1 ? " (front right)" : o.tyre == 2 ? " (rear left)" : " (rear right)") : "",
                   double(burn0), double(C->st.burn), o.blew_up ? ": IT BLEW UP" : "");
}

void VulkanEngine::car_damage_reset(JeepState& J) {
    if (!cdmg_) return;
    auto it = cdmg_->cars.find(&J);
    if (it == cdmg_->cars.end() || !it->second || !it->second->model) return;
    CarDamageState::Car& C = *it->second;
    if (C.st.gen == 0 && C.st.marks.empty() && !C.blackened) return;
    for (int p = 1; p < car_damage::kPieces; ++p) if (C.debris[p] && physics_) { physics_->remove_body(C.debris[p]); C.debris[p] = 0; }
    for (int w = 0; w < 4; ++w) if (C.wdebris[w] && physics_) { physics_->remove_body(C.wdebris[w]); C.wdebris[w] = 0; }
    if (C.blackened)
        for (size_t i = 0; i < C.tint0.size() && J.draw_first + i < jeep_draw_.size(); ++i) {
            CastleMeshGpu& g = jeep_draw_[J.draw_first + i];
            g.tint = C.tint0[i]; g.fallback = C.fallback0[i];
            if (i < C.tex0.size()) g.tex_albedo = g.tex_normal = C.tex0[i];
        }
    const uint16_t g = C.st.gen;
    C.st.reset(C.model->cage);
    C.st.gen = uint16_t(g + 1);
    C.lost_seen = 0; C.windows_seen = 0; C.exploded_seen = false; C.blackened = false; C.blasted = 0;
    C.engine = 1.0f; C.engine_gen = 0xFFFFFFFFu;
    C.fire_acc = C.spark_acc = C.since_blast = 0.0f;
    C.morph_pending = false;       // (a blow's dent not yet handed to the simulated cage is no longer the car's shape)
    // (the crash spectacle's: car_crashfx.cpp)
    for (int w = 0; w < 4; ++w) { C.wthrow_set[w] = false; C.wbody_hh[w] = 0.0f; }
    C.fire_light = C.scrape_light = 0.0f; C.fire_decided = false; C.fire_check_t = 0.0f; C.last_closing = 0.0f;
    C.fx_wheels_sent = 0; for (uint8_t& k : C.fx_crack_sent) k = 0; C.fx_windows_sent = 0; C.fx_fire_sent = 0;
    ++C.changes; C.placed_dirty = true;
}

void VulkanEngine::car_explode_fx(JeepState& J) {
    if (!cdmg_) return;
    auto it = cdmg_->cars.find(&J);
    if (it == cdmg_->cars.end() || !it->second) return;
    CarDamageState::Car& C = *it->second;
    const glm::vec3 lo = C.model ? C.model->shape.lo : glm::vec3(-0.9f, 0.2f, -2.2f), hi = C.model ? C.model->shape.hi : glm::vec3(0.9f, 1.5f, 2.2f);
    const glm::mat4& B = J.st.body;
    const glm::vec3 centre(B * glm::vec4(0.0f, lo.y + 0.45f * (hi.y - lo.y), 0.5f * (lo.z + hi.z), 1.0f));
    const glm::vec3 up = glm::normalize(glm::vec3(B[1]));
    // the blast: fireball, debris, a fire left burning on the ground under it, the windows round it, the crowd
    spawn_explosion(centre, 0.8f, true);
    C.since_blast = 0.0f; C.blasted = 0;
    // the body charred: every part of it drawn near black (kept to be put back if the model is lent again)
    if (!C.blackened) {
        const size_t n = J.n_parts();
        C.tint0.resize(n); C.fallback0.resize(n); C.tex0.resize(n);
        for (size_t i = 0; i < n && J.draw_first + i < jeep_draw_.size(); ++i) {
            CastleMeshGpu& g = jeep_draw_[J.draw_first + i];
            C.tint0[i] = g.tint; C.fallback0[i] = g.fallback; C.tex0[i] = g.tex_albedo;
            g.tint = g.tint * 0.10f + glm::vec3(0.012f); g.fallback = g.fallback * 0.10f + glm::vec3(0.012f);
            if (g.tex_albedo == -6 || g.tex_albedo == -13 || g.tex_albedo == -14 || g.tex_albedo == -15) g.tex_albedo = g.tex_normal = -1;      // (burnt paint: no clear coat, matt)
        }
        C.blackened = true;
    }
    // the car itself thrown: the one simulated here up and over a little; an NPC car shoved
    const float mass = std::max(J.tune.mass, 600.0f);
    if (&J == jeep_ && J.spawned && physics_ && physics_->vehicle_exists()) {
        physics_->vehicle_impulse(up * (mass * 5.5f), centre + glm::vec3(B * glm::vec4(0.4f, 0.0f, -0.6f, 0.0f)));
        if (cdmg_->self_bending == &J) C.morph_pending = true;      // (the simulated cage takes the blown shape)
    }
    int agent = -1;
    for (const NpcCar& nc : npc_cars_) if (nc.car == &J) agent = nc.agent;
    if (npc_ && agent >= 0 && agent < int(npc_views_.size())) {
        // whoever sits in it dies, the car rolls to a stop (npc_hit: the host's world takes them out)
        bool someone = false;
        for (size_t i = 0; i < npc_views_.size(); ++i)
            if (npc_views_[i].kind == npc::Kind::Person && npc_views_[i].hidden && int(npc_views_[i].car) == agent) { npc_hit(int(i), centre, up); someone = true; }
        if (!someone && npc_views_[size_t(agent)].pose == npc::Pose::Drive) npc_hit(agent, centre, up);
    }
    // people near it (6 m), the cars near it (8 m: struck from the blast's side, and heated - a burning car may follow)
    // (2026-12-03: THROWN by it - car_hits.cpp npc_blast, npc/hit_physics.h: away from the blast and up, 11 m/s right
    //  at it falling to nothing at 7 m; within 6 m it kills. Was a shot's reaction: they sank where they stood.)
    npc_blast(centre, 7.0f, 11.0f);
    auto near_car = [&](JeepState* c) {
        if (!c || c == &J || !c->posed) return;
        const glm::vec3 cc(c->st.body[3]);
        const float d = glm::distance(cc, centre);
        if (d > 8.0f) return;
        const glm::vec3 to = glm::normalize(centre - cc + glm::vec3(0.0f, 1e-3f, 0.0f));
        const float k = 1.0f - d / 8.0f;
        cdmg_->hit(*c, cc + to * 1.0f + glm::vec3(0.0f, 0.5f, 0.0f), to, 4.0f + 12.0f * k, 0.0f, "a car blew up beside it");
        if (auto* O = cdmg_->car(*c, true); O && !O->st.exploded) { O->st.burn = std::min(0.97f, O->st.burn + 0.45f * k); ++O->st.gen; ++O->changes; }
    };
    for (JeepState* c : jeep_all_) near_car(c);
    for (const NpcCar& nc : npc_cars_) if (nc.agent >= 0) near_car(nc.car);
    log::infof("[car shot] %s blew up at (%.1f, %.1f, %.1f)", J.dir.c_str(), double(centre.x), double(centre.y), double(centre.z));
}

void VulkanEngine::car_shot_tick(float dt) {
    if (!cdmg_ || g_off()) return;
    const glm::vec3 eye = player_.eye_position();
    // VIBE_TEST_CAR_SHOOT=<car>,<frame>,<what>,<n>: real laser shots from the eye, 8 frames apart
    if (static const char* ts = std::getenv("VIBE_TEST_CAR_SHOOT"); ts) {
        int car = 0, at = 150, what = 0, n = 1, turn = 1;
        std::sscanf(ts, "%d,%d,%d,%d,%d", &car, &at, &what, &n, &turn);
        const int f = int(frame_number_) - at;
        if (f >= 0 && f % 8 == 0 && f / 8 < n) {
            JeepState* J = nullptr;
            if (car >= 0) J = size_t(car) < jeep_all_.size() ? jeep_all_[size_t(car)] : nullptr;
            else {
                float bd = 1e9f;
                for (const NpcCar& nc : npc_cars_)
                    if (nc.agent >= 0 && nc.car->posed) { const float d = glm::distance(glm::vec3(nc.car->st.body[3]), eye); if (d < bd) { bd = d; J = nc.car; } }
            }
            if (J && J->posed) {
                glm::vec3 lo(-0.9f, 0.2f, -2.2f), hi(0.9f, 1.5f, 2.2f);
                if (auto mit = cdmg_->models.find(J->dir); mit != cdmg_->models.end() && mit->second) { lo = mit->second->shape.lo; hi = mit->second->shape.hi; }
                const float len = hi.z - lo.z;
                glm::vec3 l = what == 0 ? J->wheel_pos[0] + glm::vec3(-0.5f * J->wheel_width, 0.0f, 0.0f)
                            : what == 1 ? glm::vec3(0.0f, lo.y + 0.45f * (hi.y - lo.y), lo.z + 0.04f * len)
                                        : glm::vec3(lo.x * 0.95f, lo.y + 0.30f * (hi.y - lo.y), lo.z + 0.80f * len);
                const glm::vec3 p(J->st.body * glm::vec4(l, 1.0f));
                const glm::vec3 d = glm::normalize(p - eye);
                if (turn) { player_.yaw = std::atan2(d.x, -d.z); player_.pitch = std::asin(glm::clamp(d.y, -1.0f, 1.0f)); }
                fire_projectile(eye, d, false);
                log::infof("[car shot] test: shot %d of %d at %s of %s at (%.1f, %.1f, %.1f), %.1f m away (eye %.1f %.1f %.1f)", f / 8 + 1, n, what == 0 ? "the front left tyre" : what == 1 ? "the engine bay" : "the fuel tank", J->dir.c_str(), double(p.x), double(p.y), double(p.z), double(glm::distance(p, eye)), double(eye.x), double(eye.y), double(eye.z));
            }
        }
    }
    for (auto& kv : cdmg_->cars) {
        JeepState& J = *const_cast<JeepState*>(static_cast<const JeepState*>(kv.first));
        CarDamageState::Car& C = *kv.second;
        if (!C.model) continue;
        C.since_blast += dt;
        // a burning car burns on to the blast (~16 s from the first flames)
        if (!C.st.exploded && C.st.burn >= 0.6f) {
            C.st.burn = std::min(1.0f, C.st.burn + dt * 0.025f);
            if (C.st.burn >= 1.0f) { car_damage::explode(C.st, C.model->pieces); ++C.changes; C.placed_dirty = true; }
        }
        if (C.st.exploded && !C.exploded_seen) {
            C.exploded_seen = true;
            if (J.posed && glm::distance(glm::vec3(J.st.body[3]), eye) < 1500.0f) car_explode_fx(J);
        }
        if (!J.posed || glm::distance(glm::vec3(J.st.body[3]), eye) > 300.0f || !gpup::on()) continue;
        const glm::vec3& lo = C.model->shape.lo;
        const glm::vec3& hi = C.model->shape.hi;
        const glm::mat4& B = J.st.body;
        // the pieces the blast tore off are thrown out hard (they were made by car_damage_tick this frame or the last)
        if (C.st.exploded && C.since_blast < 0.5f && physics_)
            for (int p = 1; p < car_damage::kPieces; ++p)
                if (C.debris[p] && !(C.blasted & (1u << p))) {
                    C.blasted |= uint16_t(1u << p);
                    const glm::vec3 h = glm::max(C.model->pieces.h[p], glm::vec3(0.03f));
                    const float mass = 350.0f * 8.0f * h.x * h.y * h.z;
                    glm::vec3 out(B * glm::vec4(C.model->pieces.c[p].x, 0.0f, C.model->pieces.c[p].z, 0.0f));
                    out = glm::length(out) > 1e-3f ? glm::normalize(out) : glm::vec3(0.0f);
                    physics_->apply_impulse(C.debris[p], (out * 7.0f + glm::vec3(0.0f, 9.0f, 0.0f)) * mass);
                }
        // flames: from the bonnet while it burns, from the whole wreck for a minute after the blast
        const bool burning = !C.st.exploded ? C.st.burn >= 0.6f : C.since_blast < 60.0f;
        if (burning) {
            const float k = C.st.exploded ? 1.0f - glm::smoothstep(40.0f, 60.0f, C.since_blast) : glm::smoothstep(0.6f, 0.9f, C.st.burn);
            if (const uint32_t nf = gpup::take_rate(C.fire_acc, (C.st.exploded ? 70.0f : 35.0f) * (0.3f + 0.7f * k), dt)) {
                const glm::vec3 lc = C.st.exploded ? glm::vec3(0.0f, lo.y + 0.55f * (hi.y - lo.y), 0.5f * (lo.z + hi.z))
                                                   : glm::vec3(0.0f, lo.y + 0.60f * (hi.y - lo.y), lo.z + 0.15f * (hi.z - lo.z));
                gpup::Burst b; b.kind = gpup::Flame; b.count = nf;
                b.pos = glm::vec3(B * glm::vec4(lc, 1.0f)); b.pos_jit = glm::vec3(0.5f * (hi.x - lo.x) * 0.6f, 0.15f, C.st.exploded ? 0.35f * (hi.z - lo.z) : 0.3f);
                b.vel = J.st.velocity + glm::vec3(0.0f, 1.4f, 0.0f); b.vel_jit = 0.5f;
                b.size = C.st.exploded ? 0.45f : 0.30f; b.size_jit = 0.4f; b.life = 0.7f; b.life_jit = 0.35f;
                b.color = glm::vec3(1.0f, 0.55f, 0.2f); b.opacity = 0.85f;
                b.floor_y = car_ground(b.pos.x, b.pos.z);
                gpup::emit(b);
            }
        }
        // a flat tyre's rim on the road: sparks while the car rolls
        const float v = glm::length(J.st.velocity);
        if ((C.st.flat & 0x0F) && v > 3.0f)
            if (const uint32_t ns = gpup::take_rate(C.spark_acc, std::min(60.0f, 4.0f * v), dt))
                for (int w = 0; w < 4; ++w) {
                    if (!(C.st.flat & (1u << w)) || (C.st.lost & (1u << (car_damage::kWheelBit + w)))) continue;
                    gpup::Burst s; s.kind = gpup::Spark; s.count = ns;
                    s.pos = glm::vec3(B * glm::vec4(J.wheel_pos[w] - glm::vec3(0.0f, 0.78f * J.wheel_radius, 0.0f), 1.0f)); s.pos_jit = glm::vec3(0.04f);
                    s.vel = -J.st.velocity * 0.35f + glm::vec3(0.0f, 1.5f, 0.0f); s.cone = 0.6f; s.speed_jit = 0.6f; s.vel_jit = 1.5f;
                    s.size = 0.008f; s.life = 0.5f; s.life_jit = 0.4f; s.color = glm::vec3(1.0f, 0.62f, 0.25f);
                    s.floor_y = car_ground(s.pos.x, s.pos.z) - 0.02f;
                    gpup::emit(s);
                }
    }
}

}  // namespace vibe
