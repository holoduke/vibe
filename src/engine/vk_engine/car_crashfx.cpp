// CRASH SPECTACLE, the engine's side (2026-12-05; the rules: engine/car_crashfx.h; docs/ARCHITECTURE.md "Crash
// spectacle"). The owner: "wheels breaking off, glass shattering out of a crashed car, sparks off scraping metal, fire
// and smoke from a wrecked engine".
//
//   loose wheels  a wheel torn off (car_damage hit / corner_landing: the bit in State::lost) is a rubber tyre on its rim:
//                 PhysicsWorld::add_tyre_stack with one tyre (the race track's tyre walls' body: linear-cast, gyroscopic,
//                 the mass and inertia of crashfx::wheel_body), spinning as it rolled, thrown out along its axle. The car
//                 drops onto that corner (cage_car.h wheel_off: no spring, tyre or drive there) and its hub scrapes.
//   glass         a pane's crack is drawn by glass.frag round where it was first struck (car_glass_crack hands fx.cpp the
//                 place and the web's size); a toughened pane that goes crumbles into dice (car_glass_burst: small square
//                 pieces that fall, bounce, settle and lie on the road for half a minute, glinting).
//   sparks        every players' car that moves is probed at its body's corners, its roof and the hubs of wheels it has
//                 lost against the ground as drawn (car_ground): where steel touches, sparks at crashfx::spark_rate by
//                 how fast it slides and how hard it is pressed - dust on dirt, grass, sand (the same rule of the ground as
//                 the wheels' grip, jeep.cpp "THE GROUND UNDER EACH WHEEL"); the simulated car's own contacts with walls,
//                 rails and cars too. A hard blow throws a shower (CarDamageState::fx_hits). A scrape lights what is near
//                 it, flickering (car_crashfx_lights).
//   fire          a destroyed engine catches fire (crashfx: a chance, decided once by the machine that speaks for the car
//                 - every machine alike for an NPC car -, always after a front hit of 86 km/h): black smoke, then flames
//                 out of the bonnet's gaps growing over 8 s, a flickering light, thick black smoke into the smoke volume
//                 (car_fire_smoke, read by car_smoke.cpp); out after ~95 s, or - a total wreck - into the cabin after 40 s,
//                 the body charred, out after ~3 minutes. It does not blow up by itself.
//   the network   Event::CarFx (protocol 41): the machine that speaks for a players' car tells each wheel that came off
//                 (how it was thrown), each pane's crack and burst, the fire's start and stage; the host passes it on
//                 unless somebody else drives that car. A late joiner gets it all in the car's damage (format 6).
//
// Hooks: VIBE_LOG_CRASHFX=1 (every event, the cost every 300 frames), VIBE_NO_CRASHFX=1 (no sparks, no fire; the
// glass and wheels as the damage says), VIBE_TEST_CRASHFX="<s>:<what>;<s>:<what>..." (by the seconds at the wheel -
// VIBE_TEST_KEYS's clock - or since the start when nobody drives; for the simulated car): wheel<w> a blow on that wheel's
// face at 24 m/s (it comes off), roof (turned over onto its roof, keeping its speed), roll (thrown into a sideways roll),
// crack<w> / smash<w> a blow at that window at 7 / 15 m/s, engine (a 26 m/s blow on its nose: a dead engine on fire),
// fire (it burns now), total (the fire spreads to the whole car), age<s> (the fire that many seconds on), push<km/h>
// (shoved forward to that speed).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/car_damage.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/car_crashfx.h"
#include "engine/car_damage.h"
#include "engine/car_smoke.h"
#include "engine/gpu_particles.h"
#include "engine/highway.h"
#include "engine/terrain.h"
#include "engine/net/net.h"
#include "engine/log.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace vibe {

namespace {
using Clock = std::chrono::steady_clock;
bool fx_log() { static const bool b = std::getenv("VIBE_LOG_CRASHFX") != nullptr; return b; }      // every crash-spectacle event (wheel off, pane, fire), the cost every 300 frames
bool fx_off() { static const bool b = std::getenv("VIBE_NO_CRASHFX") != nullptr; return b; }       // no scrape sparks, no engine fires (the damage's glass and wheels stay)
int lost_pieces(uint16_t lost) { int n = 0; for (int p = 1; p < car_damage::kPieces; ++p) if (lost & (1u << p)) ++n; return n; }
uint32_t g_fx_rng = 0x6A09E667u;
float r01() { return frand_range(g_fx_rng, 0.0f, 1.0f); }
double g_ms = 0.0; int g_frames = 0; uint64_t g_sparks = 0, g_flames = 0;
}  // namespace

glm::vec3 VulkanEngine::cam_eye() const {
    return frame_number_ > 2 ? glm::vec3(current_frame_view_.inv_view[3]) : player_.eye_position();
}

// ---------------------------------------------------------------------------------------------- the loose wheel
void VulkanEngine::car_crashfx_wheel_spawn(JeepState& J, int w) {
    if (!cdmg_ || !physics_ || w < 0 || w > 3) return;
    auto* C = cdmg_->car(J, false);
    if (!C) return;
    const glm::mat4& B = J.st.body;
    const glm::vec3 up = glm::normalize(glm::vec3(B[1]));
    const glm::vec3 axle = glm::normalize(glm::vec3(B[0])) * (J.wheel_pos[w].x < 0.0f ? -1.0f : 1.0f);
    const crashfx::WheelBody wb = crashfx::wheel_body(J.wheel_radius, J.wheel_width, J.tune.mass);
    // (born clear of its arch, out along the axle: a body born inside the car's outline is thrown hard)
    const glm::vec3 c = glm::vec3(B * glm::vec4(J.wheel_pos[w], 1.0f)) + axle * (wb.hh + 0.12f) + up * 0.03f;
    const glm::vec3 v = C->wthrow_set[w] ? C->wthrow_v[w] : crashfx::throw_velocity(J.st.velocity, axle, up, C->last_closing);
    // (rolling as it was, and a little wobble about the car's up - it leans and weaves as it runs off)
    const glm::vec3 spin = C->wthrow_set[w] ? C->wthrow_w[w] : crashfx::rolling_spin(J.st.velocity, up, wb.r) + up * (r01() * 3.0f - 1.5f);
    const glm::quat q = glm::rotation(glm::vec3(0.0f, 1.0f, 0.0f), axle);
    const glm::vec3 foot = c - axle * wb.hh;
    const uint32_t id = physics_->add_tyre_stack(1, wb.r, wb.hh, foot, q, wb.mass, wb.inertia, wb.restitution, wb.friction, v, spin, true);
    if (id) {
        C->wdebris[w] = id; C->wdebris_t[w] = 0.0f; C->wbody_hh[w] = wb.hh;
        C->wdebris_xf[w] = glm::translate(glm::mat4(1.0f), c) * glm::mat4_cast(q);
    }
    // (sparks where the hub let go)
    if (gpup::on() && !fx_off()) {
        gpup::Burst s; s.kind = gpup::Spark; s.count = 40;
        s.pos = glm::vec3(B * glm::vec4(J.wheel_pos[w], 1.0f)); s.pos_jit = glm::vec3(0.08f);
        s.vel = J.st.velocity * 0.7f + axle * 3.0f + up * 2.0f; s.vel_jit = 4.0f;
        s.size = 0.007f; s.life = 0.45f; s.life_jit = 0.5f; s.color = glm::vec3(1.0f, 0.62f, 0.25f); s.opacity = 1.0f;
        s.floor_y = car_ground(s.pos.x, s.pos.z) - 0.02f;
        gpup::emit(s);
    }
    // the machine that speaks for the car tells how it was thrown (the others' wheel then leaves the same way)
    if (net_ && (J.net_mine || (&J == jeep_ && J.spawned)) && J.net_key) {
        net::Event e{};
        e.kind = net::Event::CarFx; e.from = net_->id();
        e.to = crashfx::pack_to(J.net_key, crashfx::kWheelOff, w, 1);
        e.a[0] = v.x; e.a[1] = v.y; e.a[2] = v.z; e.b[0] = spin.x; e.b[1] = spin.y; e.b[2] = spin.z;
        net_->send_event(e);
        C->fx_wheels_sent |= uint16_t(1u << (car_damage::kWheelBit + w));
    }
    if (fx_log()) log::infof("[crashfx] %s: wheel %d off - a %.0f kg tyre on its rim, thrown at %.1f m/s, spinning %.1f rad/s%s", J.dir.c_str(), w, double(wb.mass), double(glm::length(v)), double(glm::length(spin)), C->wthrow_set[w] ? " (as its owner told)" : "");
}

// ---------------------------------------------------------------------------------------------- the panes' webs
bool VulkanEngine::car_glass_crack(const CastleMeshGpu* gp, glm::vec4& at, float& code) const {
    if (!cdmg_ || jeep_draw_.empty() || gp < jeep_draw_.data() || gp >= jeep_draw_.data() + jeep_draw_.size()) return false;
    const size_t idx = size_t(gp - jeep_draw_.data());
    for (const auto& kv : cdmg_->cars) {
        const CarDamageState::Car& C = *kv.second;
        bool any = false;
        for (int w = 0; w < car_damage::kWindows; ++w) any = any || (C.st.crack[w] && !(C.st.windows & (1u << w)));
        if (!any) continue;
        const JeepState& J = *static_cast<const JeepState*>(kv.first);
        size_t base = J.draw_first + J.n_body + 4 * J.n_wheel + J.n_steer + J.n_door[0] + J.n_door[1];
        for (int p = 3; p < car_damage::kPieces; ++p) base += J.n_piece[p];
        for (int p = 0; p < car_damage::kPieces; ++p) base += J.n_cap[p];
        if (idx < base || idx >= J.draw_first + J.n_parts()) continue;
        for (int w = 0; w < car_damage::kWindows; ++w) {
            if (idx >= base && idx < base + J.n_win[w]) {
                const uint8_t k = C.st.crack[w];
                if (!k || (C.st.windows & (1u << w))) return false;
                const glm::vec3 lo = J.win_lo[w], hi = J.win_hi[w], d = hi - lo;
                const float u = float(C.st.crack_uv[w][0]) / 255.0f, v = float(C.st.crack_uv[w][1]) / 255.0f;
                glm::vec3 lp;
                if (w >= car_damage::kWinDoorL) lp = { 0.5f * (lo.x + hi.x), lo.y + v * d.y, lo.z + u * d.z };
                else if (w == car_damage::kWinFront) lp = { lo.x + u * d.x, lo.y + v * d.y, lo.z + v * d.z };      // (its foot ahead: it leans back)
                else lp = { lo.x + u * d.x, lo.y + v * d.y, hi.z - v * d.z };
                at = glm::vec4(glm::vec3(gp->xf * glm::vec4(lp, 1.0f)), float(k) / 255.0f);
                code = (crashfx::pane_kind(w) == crashfx::Pane::Tempered ? 3.0f : 1.0f) + float(C.st.crack_seed[w]) / 256.0f;
                return true;
            }
            base += J.n_win[w];
        }
        return false;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------- the fire's smoke
bool VulkanEngine::car_fire_smoke(const JeepState& J, float& mass, float& soot, float& heat, float& rise, float& rate, float& bright, float& radius_k) const {
    if (!cdmg_ || fx_off()) return false;
    auto it = cdmg_->cars.find(&J);
    if (it == cdmg_->cars.end() || !it->second) return false;
    const car_damage::State& s = it->second->st;
    if (s.fire == crashfx::kNoFire) return false;
    const crashfx::FireLook f = crashfx::fire_look(s.fire_age, s.fire_total);
    if (f.out) return false;
    // (a fire's smoke is soot: black, hot - it climbs fast and high; thicker than a dead engine's plume, which was kept
    //  thin on purpose: car_smoke.h engine_smoke "a plume, not a wall")
    mass = std::max(mass, 0.12f + 0.20f * f.smoke);
    soot = 1.0f;
    heat = std::max(heat, 2.5f + 2.5f * std::max(f.flame, f.cabin));
    rise = std::max(rise, 2.0f + 1.5f * std::max(f.flame, f.cabin));
    rate = std::max(rate, 10.0f + 30.0f * f.smoke);
    bright = 0.06f;
    radius_k = 1.0f + 0.6f * f.flame + 1.4f * f.cabin;
    return true;
}

// ---------------------------------------------------------------------------------------------- lights
void VulkanEngine::car_crashfx_lights(std::vector<glm::vec4>& out) const {
    if (!cdmg_ || fx_off()) return;
    const float t = float(frame_number_) / 60.0f;
    for (const auto& kv : cdmg_->cars) {
        const CarDamageState::Car& C = *kv.second;
        if (C.fire_light > 0.01f) {
            const float k = C.fire_light * crashfx::flicker(t, uint32_t(reinterpret_cast<uintptr_t>(kv.first) >> 4));
            out.push_back(glm::vec4(C.fire_at, 7.0f + 7.0f * C.fire_light));
            out.push_back(glm::vec4(glm::vec3(1.0f, 0.46f, 0.16f) * (1.6f * k), 0.0f));      // (as an afterburner's: airfield_exhaust_lights)
        }
        if (C.scrape_light > 0.01f) {
            out.push_back(glm::vec4(C.scrape_at, 5.0f));
            out.push_back(glm::vec4(glm::vec3(1.0f, 0.70f, 0.38f) * (1.1f * C.scrape_light), 0.0f));
        }
    }
}

// the hot air over the flames shimmers (lens_fx.cpp; the same pairs as airfield_heat_sources): above the fire, where it is clear gas
void VulkanEngine::car_crashfx_heat(std::vector<glm::vec4>& out, glm::vec3 eye) const {
    if (!cdmg_ || fx_off()) return;
    for (const auto& kv : cdmg_->cars) {
        const CarDamageState::Car& C = *kv.second;
        if (C.fire_light < 0.05f || glm::distance(C.fire_at, eye) > 120.0f) continue;
        const float cabin = C.st.fire_total ? 1.0f : 0.0f;
        out.push_back(glm::vec4(C.fire_at + glm::vec3(0.0f, 1.3f + 0.6f * cabin, 0.0f), 0.9f + 0.8f * cabin));
        out.push_back(glm::vec4(0.35f * C.fire_light, 0.4f, 0.6f, 6.0f));
    }
}

// ---------------------------------------------------------------------------------------------- Event::CarFx
void VulkanEngine::car_crashfx_event(const net::Event& e) {
    if (!cdmg_ || e.kind != net::Event::CarFx) return;
    const crashfx::Unpacked u = crashfx::unpack_to(e.to);
    if (!crashfx::event_ok(u)) return;
    JeepState* J = nullptr;
    for (JeepState* c : jeep_all_) if (c && c->net_key == u.key) J = c;
    if (!J || J->net_mine || (J == jeep_ && J->spawned)) return;      // (ours: we say what it is)
    auto* C = cdmg_->car(*J, true);
    if (!C) return;
    car_damage::State& s = C->st;
    if (u.what == crashfx::kWheelOff) {
        const uint16_t bit = uint16_t(1u << (car_damage::kWheelBit + u.index));
        const glm::vec3 v(e.a[0], e.a[1], e.a[2]), w(e.b[0], e.b[1], e.b[2]);
        if (glm::length(v) < 80.0f && glm::length(w) < 200.0f) { C->wthrow_v[u.index] = v; C->wthrow_w[u.index] = w; C->wthrow_set[u.index] = true; }
        if (!(s.lost & bit)) { s.lost |= bit; s.wheel_hp[u.index] = 0.0f; ++s.gen; ++C->changes; C->placed_dirty = true; }
    } else if (u.what == crashfx::kPane) {
        const int w = u.index;
        if (s.crack[w] == 0) { s.crack_uv[w][0] = uint8_t(std::clamp(e.a[0], 0.0f, 255.0f)); s.crack_uv[w][1] = uint8_t(std::clamp(e.a[1], 0.0f, 255.0f)); s.crack_seed[w] = uint8_t(std::clamp(e.a[2], 0.0f, 255.0f)); }
        s.crack[w] = std::max(s.crack[w], u.value);
        s.win_hp[w] = std::min(s.win_hp[w], crashfx::hp_of_crack(w, s.crack[w]));
        if (e.v > 0.5f && !(s.windows & (1u << w))) { s.windows |= uint8_t(1u << w); s.win_hp[w] = 0.0f; }
        ++s.gen; ++C->changes; C->placed_dirty = true;
    } else if (u.what == crashfx::kFire) {
        s.fire = u.value; s.fire_age = std::clamp(e.v, -60.0f, 400.0f); s.fire_total = e.b[0] > 0.5f;
        ++s.gen; ++C->changes;
    }
    if (fx_log()) log::infof("[crashfx] told: %s %s %d value %u", J->dir.c_str(), u.what == crashfx::kWheelOff ? "wheel off" : u.what == crashfx::kPane ? "pane" : "fire", u.index, unsigned(u.value));
}

// ---------------------------------------------------------------------------------------------- once a frame
void VulkanEngine::car_crashfx_tick(float dt) {
    if (!cdmg_ || !physics_ || dt <= 0.0f) return;
    const auto t0 = Clock::now();
    CarDamageState& X = *cdmg_;
    const glm::vec3 eye = cam_eye();
    const bool fx = gpup::on() && !fx_off();

    // ---- staged crashes (the file's head)
    if (static const char* tc = std::getenv("VIBE_TEST_CRASHFX"); tc && jeep_ && jeep_->spawned && jeep_->posed && physics_->vehicle_exists()) {      // VIBE_TEST_CRASHFX="<s>:<what>;...": crashes staged on the simulated car by the seconds at the wheel - wheel<w>, roof, roll, crack<w>, smash<w>, engine, fire, total, age<s>, push<km/h>
        static float tt = 0.0f; static size_t done = 0;
        if (jeep_->driving || !std::getenv("VIBE_TEST_JEEP")) tt += dt;
        size_t k = 0;
        for (const char* q = tc; q && *q; ++k) {
            const float s = float(std::atof(q));
            const char* c = std::strchr(q, ':');
            if (!c) break;
            const char* semi = std::strchr(c, ';');
            const std::string what(c + 1, semi ? size_t(semi - c - 1) : std::strlen(c + 1));
            q = semi ? semi + 1 : nullptr;
            if (k < done || tt < s) continue;
            done = k + 1;
            JeepState& J = *jeep_;
            const glm::mat4& B = J.st.body;
            const glm::vec3 up = glm::normalize(glm::vec3(B[1])), right = glm::normalize(glm::vec3(B[0])), fwd = -glm::normalize(glm::vec3(B[2]));
            auto* C = X.car(J, true);
            if (!C) break;
            log::infof("[crashfx] test: %s at %.1f s (%s, %.0f km/h)", what.c_str(), double(tt), J.dir.c_str(), double(3.6f * glm::length(J.st.velocity)));
            if (what.rfind("wheel", 0) == 0) {
                const int w = std::clamp(std::atoi(what.c_str() + 5), 0, 3);
                const float sx = J.wheel_pos[w].x < 0.0f ? -1.0f : 1.0f;
                const glm::vec3 p(B * glm::vec4(J.wheel_pos[w] + glm::vec3(sx * 0.5f * J.wheel_width, 0.0f, 0.0f), 1.0f));
                X.hit(J, p, right * sx, 24.0f, 0.0f, "test: a blow on a wheel's face");
            } else if (what == "roof" || what == "roll") {
                PhysicsWorld::VehicleState vs;
                if (physics_->vehicle_state(vs)) {
                    const glm::vec3 v = vs.velocity;
                    const glm::vec3 o(vs.body[3]);
                    const float yaw = std::atan2(-fwd.x, -fwd.z);
                    if (what == "roof") {
                        physics_->vehicle_teleport(o + glm::vec3(0.0f, 1.6f, 0.0f), yaw, 3.14159265f);
                        physics_->vehicle_push(glm::vec3(v.x, 0.0f, v.z) * J.tune.mass);
                    } else {
                        const float I = J.tune.mass * (1.8f * 1.8f + 1.4f * 1.4f) / 12.0f * 1.3f;
                        physics_->vehicle_push(up * (J.tune.mass * 4.5f));
                        physics_->vehicle_angular_impulse(fwd * (I * 7.0f));
                    }
                    X.blow_skip = 3;
                }
            } else if (what.rfind("crack", 0) == 0 || what.rfind("smash", 0) == 0) {
                const int w = std::clamp(std::atoi(what.c_str() + 5), 0, car_damage::kWindows - 1);
                if (J.n_win[w]) {
                    const glm::vec3 mid = 0.5f * (J.win_lo[w] + J.win_hi[w]);
                    glm::vec3 nl = w >= car_damage::kWinDoorL ? glm::vec3(mid.x < 0.0f ? -1.0f : 1.0f, 0.0f, 0.0f) : w == car_damage::kWinFront ? glm::normalize(glm::vec3(0.0f, 0.6f, -1.0f)) : glm::normalize(glm::vec3(0.0f, 0.6f, 1.0f));
                    // (off the middle a little: the web is not drawn dead centre)
                    const glm::vec3 lp = mid + glm::vec3(w >= car_damage::kWinDoorL ? 0.0f : 0.18f * (J.win_hi[w].x - mid.x), -0.15f * (J.win_hi[w].y - mid.y), w >= car_damage::kWinDoorL ? 0.2f * (J.win_hi[w].z - mid.z) : 0.0f);
                    X.hit(J, glm::vec3(B * glm::vec4(lp, 1.0f)), glm::normalize(glm::vec3(B * glm::vec4(nl, 0.0f))), what[0] == 'c' ? 7.0f : 15.0f, 0.0f, "test: a blow at a window");
                }
            } else if (what == "engine") {
                float hx, z0, z1; J.body_box(hx, z0, z1);
                X.hit(J, glm::vec3(B * glm::vec4(0.1f, 0.6f, z0, 1.0f)), fwd, 26.0f, 0.0f, "test: a blow on the nose");
            } else if (what == "fire") {
                car_damage::start_fire(C->st, 0.0f); ++C->changes;
            } else if (what == "total") {
                C->st.fire_total = true; ++C->st.gen; ++C->changes;
            } else if (what.rfind("age", 0) == 0) {
                C->st.fire_age = float(std::atof(what.c_str() + 3)); if (C->st.fire == crashfx::kNoFire) C->st.fire = crashfx::kBurning; ++C->st.gen; ++C->changes;
            } else if (what.rfind("push", 0) == 0) {
                PhysicsWorld::VehicleState vs;
                if (physics_->vehicle_state(vs)) {
                    const float want = float(std::atof(what.c_str() + 4)) / 3.6f;
                    physics_->vehicle_push(fwd * (J.tune.mass * std::max(0.0f, want - glm::dot(vs.velocity, fwd))));
                    X.blow_skip = 3;
                }
            }
        }
    }

    // which cars the NPC world lends (every machine works their damage out alike: no events for them)
    static std::vector<const JeepState*> npc;
    npc.clear();
    for (const NpcCar& nc : npc_cars_) if (nc.agent >= 0 && nc.car) npc.push_back(nc.car);
    const float t_now = float(frame_number_) / 60.0f;

    for (auto& kv : X.cars) {
        JeepState& J = *const_cast<JeepState*>(static_cast<const JeepState*>(kv.first));
        CarDamageState::Car& C = *kv.second;
        if (!C.model) continue;
        car_damage::State& S = C.st;
        const bool is_npc = std::find(npc.begin(), npc.end(), &J) != npc.end();
        // (this machine decides for this car: it simulates it, or nobody does - alone, or the host for a car nobody owns)
        const bool speak = J.net_mine || (&J == jeep_ && J.spawned) || !net_ || (J.net_owner == 0 && net_->role() == net::Role::Host);
        C.last_closing *= std::exp(-4.0f * dt);
        // THE TUMBLE (car_damage hit: panes cost more while the car turns over): over past 70 degrees, or turning fast about a level axis
        if (J.posed) {
            const glm::vec3 up(J.st.body[1]);
            S.tumble = (glm::normalize(up).y < 0.35f) ? 1.0f : 0.0f;
        }
        // ---- FIRE
        if (!fx_off()) {
            // (a destroyed engine: its chance once - the machine that speaks for the car; an NPC car on every machine alike)
            if (S.fire == crashfx::kNoFire && !C.fire_decided && (speak || is_npc) && J.posed) {
                C.fire_check_t -= dt;
                if (C.fire_check_t <= 0.0f) {
                    C.fire_check_t = 0.5f;
                    if (car_engine_health(J) <= crashfx::kFireDeadHealth) {
                        C.fire_decided = true;
                        const uint32_t seed = uint32_t(S.gen) * 2654435761u ^ uint32_t(J.net_key) * 40503u ^ uint32_t(S.marks.size()) * 977u;
                        if (crashfx::fire_from_dead_engine(seed)) {
                            car_damage::start_fire(S, crashfx::ignite_delay(seed));
                            ++C.changes;
                            if (fx_log()) log::infof("[crashfx] %s: the destroyed engine catches fire in %.1f s", J.dir.c_str(), double(-S.fire_age));
                        } else if (fx_log()) log::infof("[crashfx] %s: the engine is destroyed - it does not catch fire", J.dir.c_str());
                    }
                }
            }
            if (S.fire != crashfx::kNoFire && S.fire_age < crashfx::fire_end(S.fire_total) + crashfx::kSmokeAfter) {      // (its last smoke too)
                S.fire_age += dt;
                // (a total wreck spreads into the cabin: decided by the one that speaks for it, upgraded only)
                if (!S.fire_total && (speak || is_npc) && S.fire_age < crashfx::kSpreadAt &&
                    crashfx::total_wreck(lost_pieces(S.lost), car_damage::max_displacement(S.cage), S.exploded)) { S.fire_total = true; ++S.gen; ++C.changes; }
                const crashfx::FireLook f = crashfx::fire_look(S.fire_age, S.fire_total);
                if (uint8_t(f.stage) != S.fire) { S.fire = uint8_t(f.stage); ++S.gen; ++C.changes; if (fx_log()) log::infof("[crashfx] %s: the fire %s", J.dir.c_str(), f.stage == crashfx::kBurning ? "burns" : "is out"); }
                C.fire_light = 0.0f;
                if (f.charred && !C.blackened) {      // (the paint burnt off: the wreck's char, as a blast leaves it - car_explode_fx)
                    const size_t n = J.n_parts();
                    C.tint0.resize(n); C.fallback0.resize(n); C.tex0.resize(n);
                    for (size_t i = 0; i < n && J.draw_first + i < jeep_draw_.size(); ++i) {
                        CastleMeshGpu& g = jeep_draw_[J.draw_first + i];
                        C.tint0[i] = g.tint; C.fallback0[i] = g.fallback; C.tex0[i] = g.tex_albedo;
                        g.tint = g.tint * 0.10f + glm::vec3(0.012f); g.fallback = g.fallback * 0.10f + glm::vec3(0.012f);
                        if (g.tex_albedo == -6 || g.tex_albedo == -13 || g.tex_albedo == -14 || g.tex_albedo == -15) g.tex_albedo = g.tex_normal = -1;
                    }
                    C.blackened = true;
                }
                if (J.posed && fx && glm::distance(glm::vec3(J.st.body[3]), eye) < 400.0f) {
                    const glm::mat4& B = J.st.body;
                    const glm::vec3& lo = C.model->shape.lo;
                    const glm::vec3& hi = C.model->shape.hi;
                    const float len = hi.z - lo.z, wid = hi.x - lo.x;
                    const float by = C.model->shape.bonnet_y > 0.0f ? C.model->shape.bonnet_y : lo.y + 0.55f * (hi.y - lo.y);
                    const bool bonnet_gone = (S.lost & (1u << car_damage::kBonnet)) != 0;
                    const glm::vec3 vel = J.st.velocity;
                    const float floor_y = car_ground(B[3].x, B[3].z);
                    const glm::vec3 wup(0.0f, 1.0f, 0.0f);
                    // the bay's flames: out of the bonnet's gaps - its back edge at the windscreen, the grille - and under
                    // the nose; a bay with no bonnet burns open, bigger
                    // (2026-12-07: when the smoke volume holds them - car_smoke.cpp, flame_vol_frame - the flames are burning gas in the fluid, not sprites)
                    const bool in_vol = C.flame_vol_frame + 3 >= frame_number_;
                    if (f.flame > 0.01f && !in_vol) {
                        if (const uint32_t n = gpup::take_rate(C.ff_flame, (bonnet_gone ? 45.0f : 30.0f) * f.flame, dt)) {
                            const int spot = int(r01() * 3.0f);
                            glm::vec3 lc(0.0f, by + 0.02f, lo.z + 0.30f * len);           // (the bonnet's back edge)
                            if (spot == 1) lc = glm::vec3(0.0f, by - 0.05f, lo.z + 0.05f * len);       // (the grille)
                            if (spot == 2) lc = glm::vec3(0.0f, lo.y + 0.20f, lo.z + 0.18f * len);     // (under the nose: burning oil drips)
                            if (bonnet_gone) lc = glm::vec3(0.0f, by - 0.05f, lo.z + 0.17f * len);
                            gpup::Burst b; b.kind = gpup::Flame; b.count = n;
                            b.pos = glm::vec3(B * glm::vec4(lc, 1.0f));
                            b.pos_jit = glm::vec3(0.30f * wid * (0.4f + 0.6f * f.flame), 0.06f, bonnet_gone ? 0.12f * len : 0.16f);
                            b.vel = vel + wup * (1.2f + 1.4f * f.flame); b.vel_jit = 0.45f;
                            b.size = (bonnet_gone ? 0.24f : 0.16f) * (0.5f + 0.7f * f.flame); b.size_jit = 0.4f;
                            b.life = 0.55f + 0.35f * f.flame; b.life_jit = 0.35f;
                            b.color = glm::vec3(1.0f, 0.50f, 0.17f); b.opacity = 0.42f;      // (dim: a tongue of flame is drawn as light, and they overlap) b.floor_y = floor_y;
                            gpup::emit(b); g_flames += n;
                        }
                    }
                    // the whole car: out of its windows and from under it
                    if (f.cabin > 0.01f && !in_vol) {
                        if (const uint32_t n = gpup::take_rate(C.ff_ember, 70.0f * f.cabin, dt)) {
                            const glm::vec3 lc(0.0f, lo.y + 0.55f * (hi.y - lo.y), lo.z + (0.35f + 0.45f * r01()) * len);
                            gpup::Burst b; b.kind = gpup::Flame; b.count = n;
                            b.pos = glm::vec3(B * glm::vec4(lc, 1.0f)); b.pos_jit = glm::vec3(0.35f * wid, 0.25f, 0.25f * len);
                            b.vel = vel + wup * 2.2f; b.vel_jit = 0.6f;
                            b.size = 0.45f; b.size_jit = 0.45f; b.life = 0.85f; b.life_jit = 0.35f;
                            b.color = glm::vec3(1.0f, 0.50f, 0.17f); b.opacity = 0.5f; b.floor_y = floor_y;
                            gpup::emit(b); g_flames += n;
                        }
                    }
                    // embers, and - for a car the smoke volume does not take (the NPC world's) - its black smoke as particles
                    if (const float burn = std::max(f.flame, f.cabin); burn > 0.05f && r01() < dt * 6.0f * burn) {
                        gpup::Burst k; k.kind = gpup::Spark; k.count = 3 + uint32_t(6.0f * burn);
                        k.pos = glm::vec3(B * glm::vec4(0.0f, by + 0.1f, lo.z + 0.25f * len, 1.0f)); k.pos_jit = glm::vec3(0.3f, 0.1f, 0.3f);
                        k.vel = vel + wup * 3.5f; k.vel_jit = 1.5f; k.size = 0.006f; k.life = 1.4f; k.life_jit = 0.5f;
                        k.color = glm::vec3(1.0f, 0.45f, 0.12f); k.opacity = 0.8f; k.floor_y = floor_y;
                        gpup::emit(k);
                    }
                    if (is_npc) {
                        if (const uint32_t n = gpup::take_rate(C.ff_smoke, 6.0f + 22.0f * f.smoke, dt)) {
                            gpup::Burst s; s.kind = gpup::Smoke; s.count = n; s.hot = true;
                            s.pos = glm::vec3(B * glm::vec4(0.0f, by + 0.25f, lo.z + (f.cabin > 0.3f ? 0.5f : 0.25f) * len, 1.0f)); s.pos_jit = glm::vec3(0.3f * wid, 0.1f, 0.2f * len);
                            s.vel = vel * 0.3f + wup * (1.8f + 1.5f * f.smoke); s.vel_jit = 0.3f;
                            s.size = 0.4f + 0.4f * f.smoke; s.size_jit = 0.3f; s.life = 4.0f + 3.0f * f.smoke; s.life_jit = 0.3f;
                            s.color = glm::vec3(0.06f); s.opacity = 0.55f + 0.3f * f.smoke; s.floor_y = floor_y;
                            gpup::emit(s);
                        }
                    }
                    C.fire_light = f.light;
                    C.fire_at = glm::vec3(B * glm::vec4(0.0f, by + 0.45f + 0.3f * f.cabin, lo.z + (0.22f + 0.28f * f.cabin) * len, 1.0f));
                }
            } else C.fire_light = 0.0f;
        }
        // ---- THE NETWORK: what the machine that speaks for a players' car tells (NPC cars: every machine works it out)
        if (net_ && !is_npc && J.net_key && speak) {
            auto send = [&](crashfx::What what, int index, uint8_t value, glm::vec3 a, glm::vec3 b, float v) {
                net::Event e{};
                e.kind = net::Event::CarFx; e.from = net_->id(); e.to = crashfx::pack_to(J.net_key, what, index, value);
                e.a[0] = a.x; e.a[1] = a.y; e.a[2] = a.z; e.b[0] = b.x; e.b[1] = b.y; e.b[2] = b.z; e.v = v;
                net_->send_event(e);
            };
            // (a wheel that came off far from the eye has no body here: it is told all the same)
            for (int w = 0; w < 4; ++w) {
                const uint16_t bit = uint16_t(1u << (car_damage::kWheelBit + w));
                if ((S.lost & bit) && !(C.fx_wheels_sent & bit)) { C.fx_wheels_sent |= bit; send(crashfx::kWheelOff, w, 1, crashfx::throw_velocity(J.st.velocity, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.0f), glm::vec3(0.0f), 0.0f); }
            }
            for (int w = 0; w < car_damage::kWindows; ++w) {
                const bool gone = (S.windows & (1u << w)) != 0;
                // (in steps of 32 of the crack's 255, and when it goes)
                if ((S.crack[w] >> 5) != (C.fx_crack_sent[w] >> 5) || (gone && !(C.fx_windows_sent & (1u << w)))) {
                    C.fx_crack_sent[w] = S.crack[w];
                    if (gone) C.fx_windows_sent |= uint8_t(1u << w);
                    send(crashfx::kPane, w, S.crack[w], glm::vec3(S.crack_uv[w][0], S.crack_uv[w][1], S.crack_seed[w]), glm::vec3(0.0f), gone ? 1.0f : 0.0f);
                }
            }
            const uint8_t fs = uint8_t(S.fire | (S.fire_total ? 0x10 : 0));
            if (fs != C.fx_fire_sent) { C.fx_fire_sent = fs; send(crashfx::kFire, 0, S.fire, glm::vec3(0.0f), glm::vec3(S.fire_total ? 1.0f : 0.0f, 0.0f, 0.0f), S.fire_age); }
        }
    }

    // ---- SPARKS OFF SCRAPING STEEL: the players' cars that move, probed against the ground as drawn
    if (fx) {
        // (the ground is hard where the wheels find it so: jeep.cpp "THE GROUND UNDER EACH WHEEL" - the road, paving, a deck)
        auto hard_at = [&](float x, float z, float g) {
            if (highway::on_dirt(x, z)) return false;
            return highway::distance(x, z) < 5.7f || g > world_ground_height(x, z, rt_.water_level, 9) + 0.15f;
        };
        for (JeepState* jp : jeep_all_) {
            if (!jp || !jp->posed) continue;
            JeepState& J = *jp;
            const glm::vec3 o(J.st.body[3]);
            const glm::vec3 vel = J.st.velocity;
            const float speed = glm::length(glm::vec2(vel.x, vel.z));
            auto* C = X.car(J, false);
            if (C) C->scrape_light *= std::exp(-14.0f * dt);
            if (speed < crashfx::kScrapeMin || glm::distance(o, eye) > 220.0f) continue;
            const glm::mat4& B = J.st.body;
            float hx, z0, z1; J.body_box(hx, z0, z1);
            float roof = 1.2f;
            for (const auto& b : J.boxes) roof = std::max(roof, b.center.y + b.half_extents.y);
            const float ylo = C && C->model ? C->model->shape.lo.y + 0.06f : 0.25f;
            const float zm = 0.5f * (z0 + z1);
            glm::vec3 pts[20]; int np = 0;
            for (float sx : { -1.0f, 1.0f }) {
                pts[np++] = { 0.85f * hx * sx, ylo, z0 + 0.15f }; pts[np++] = { 0.85f * hx * sx, ylo, z1 - 0.15f };      // (the sills' ends, the bumpers' corners)
                pts[np++] = { 0.70f * hx * sx, roof, zm - 0.5f }; pts[np++] = { 0.70f * hx * sx, roof, zm + 0.5f };    // (the roof)
                pts[np++] = { hx * sx, 0.5f * (ylo + roof), zm };                                                  // (the flank, on its side)
            }
            pts[np++] = { 0.0f, ylo, z0 + 0.05f }; pts[np++] = { 0.0f, ylo, z1 - 0.05f };      // (a bumper's middle: dragging)
            if (C) for (int w = 0; w < 4; ++w)
                if (C->st.lost & (1u << (car_damage::kWheelBit + w))) pts[np++] = J.wheel_pos[w] - glm::vec3(0.0f, 0.13f, 0.0f);      // (a hub with no wheel on it)
            float total = 0.0f; glm::vec3 lit(0.0f); float lit_w = 0.0f;
            for (int i = 0; i < np; ++i) {
                const glm::vec3 wp(B * glm::vec4(pts[i], 1.0f));
                const float g = car_ground(wp.x, wp.z);
                const float gap = wp.y - g;
                if (gap > 0.05f || gap < -0.6f) continue;
                const float press = std::clamp((0.05f - gap) / 0.12f, 0.15f, 1.0f);
                const float rate = crashfx::spark_rate(speed, press);
                if (rate <= 0.0f) continue;
                const glm::vec3 at(wp.x, g + 0.02f, wp.z);
                if (!C) C = X.car(J, true);
                if (!C) break;
                if (hard_at(wp.x, wp.z, g)) {
                    if (const uint32_t n = gpup::take_rate(C->ff_scrape, rate, dt)) {
                        gpup::Burst s; s.kind = gpup::Spark; s.count = n;
                        s.pos = at; s.pos_jit = glm::vec3(0.06f, 0.01f, 0.06f);
                        s.vel = vel * 0.8f + glm::vec3(0.0f, 1.0f + 0.05f * speed, 0.0f); s.vel_jit = 1.2f + 0.12f * speed;
                        s.size = 0.0065f; s.size_jit = 0.4f; s.life = 0.30f; s.life_jit = 0.6f;
                        s.color = glm::vec3(1.0f, 0.66f, 0.30f); s.opacity = 1.0f; s.floor_y = g;
                        gpup::emit(s); g_sparks += n;
                    }
                    total += rate; lit += at * rate; lit_w += rate;
                } else if (const uint32_t n = gpup::take_rate(C->ff_dust, 0.12f * rate, dt)) {      // (dirt, grass, sand: dust)
                    gpup::Burst d; d.kind = gpup::Dust; d.count = n;
                    d.pos = at; d.pos_jit = glm::vec3(0.15f, 0.02f, 0.15f);
                    d.vel = vel * 0.3f + glm::vec3(0.0f, 0.8f, 0.0f); d.vel_jit = 0.8f;
                    d.size = 0.25f; d.size_jit = 0.4f; d.life = 1.8f; d.life_jit = 0.4f;
                    d.color = glm::vec3(0.42f, 0.36f, 0.29f); d.opacity = 0.5f; d.floor_y = g;
                    gpup::emit(d);
                }
            }
            // the simulated car's own contacts with what stands: walls, rails, other cars
            if (&J == jeep_ && J.spawned)
                for (const auto& c : X.contacts) {
                    if (c.slide < crashfx::kScrapeMin || std::abs(c.normal.y) > 0.6f) continue;
                    const float rate = crashfx::spark_rate(c.slide, 0.5f);
                    if (!C) C = X.car(J, true);
                    if (!C) break;
                    if (const uint32_t n = gpup::take_rate(C->ff_scrape, rate, dt)) {
                        gpup::Burst s; s.kind = gpup::Spark; s.count = n;
                        s.pos = c.point; s.pos_jit = glm::vec3(0.04f);
                        s.vel = vel * 0.75f - c.normal * 1.0f + glm::vec3(0.0f, 1.2f, 0.0f); s.vel_jit = 1.2f + 0.1f * c.slide;
                        s.size = 0.0065f; s.size_jit = 0.4f; s.life = 0.30f; s.life_jit = 0.6f;
                        s.color = glm::vec3(1.0f, 0.66f, 0.30f); s.opacity = 1.0f; s.floor_y = car_ground(c.point.x, c.point.z);
                        gpup::emit(s); g_sparks += n;
                    }
                    total += rate; lit += c.point * rate; lit_w += rate;
                }
            if (C && lit_w > 0.0f) {
                // (flickering: each frame's sparks are a few, bright for a moment)
                C->scrape_light = std::max(C->scrape_light, crashfx::spark_light(total) * (0.55f + 0.45f * r01()));
                C->scrape_at = lit / lit_w + glm::vec3(0.0f, 0.15f, 0.0f);
            }
        }
        // a hard blow: a shower (steel on steel or stone); on soft ground, dust
        for (const CarDamageState::FxHit& h : X.fx_hits) {
            const int n = crashfx::shower_count(h.closing);
            if (n <= 0 || glm::distance(h.p, eye) > 250.0f) continue;
            const float g = car_ground(h.p.x, h.p.z);
            const bool soft = h.p.y - g < 0.15f && !hard_at(h.p.x, h.p.z, g);
            gpup::Burst s; s.kind = soft ? gpup::Dust : gpup::Spark; s.count = uint32_t(soft ? n / 3 + 1 : n);
            s.pos = h.p; s.pos_jit = glm::vec3(0.1f);
            s.vel = h.n_out * 2.5f + glm::vec3(0.0f, 2.0f, 0.0f); s.vel_jit = soft ? 1.5f : 3.0f + 0.15f * h.closing;
            s.size = soft ? 0.3f : 0.007f; s.size_jit = 0.4f; s.life = soft ? 1.6f : 0.45f; s.life_jit = 0.5f;
            s.color = soft ? glm::vec3(0.42f, 0.36f, 0.29f) : glm::vec3(1.0f, 0.66f, 0.30f); s.opacity = soft ? 0.5f : 1.0f; s.floor_y = g;
            gpup::emit(s);
            if (!soft) g_sparks += uint64_t(n);
        }
    }
    X.fx_hits.clear();

    // ---- cost (VIBE_LOG_CRASHFX)
    g_ms += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (++g_frames >= 300) {
        if (fx_log()) {
            int burning = 0, cracked = 0, wheels = 0;
            for (const auto& kv : X.cars) {
                const car_damage::State& S = kv.second->st;
                burning += (S.fire == crashfx::kSmoulder || S.fire == crashfx::kBurning) ? 1 : 0;
                for (int w = 0; w < car_damage::kWindows; ++w) cracked += S.crack[w] ? 1 : 0;
                for (int w = 0; w < 4; ++w) wheels += kv.second->wdebris[w] ? 1 : 0;
            }
            log::infof("[crashfx] cost over 300 frames: %.4f ms a frame (%zu damaged cars, %d fires, %d cracked panes, %d loose wheels; %llu sparks, %llu flames emitted)",
                       g_ms / 300.0, X.cars.size(), burning, cracked, wheels, static_cast<unsigned long long>(g_sparks), static_cast<unsigned long long>(g_flames));
        }
        g_ms = 0.0; g_frames = 0; g_sparks = g_flames = 0;
    }
    (void)t_now;
}

}  // namespace vibe
