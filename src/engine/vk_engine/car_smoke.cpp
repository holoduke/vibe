// CAR SMOKE, the game's side (2026-12-03; the rules: engine/car_smoke.h, tests tag [smoke]; the
// particles: engine/gpu_particles.h kind TyreSmoke, shaders/gpu_particles.*; docs/ARCHITECTURE.md
// "Car smoke: exhaust, tyres, the boost").
//
//   car_smoke_tick   every frame (jeep_after_sim): each running car's exhaust (a puff on a stab of the
//                    throttle, a change of gear, a cold start; a diesel's trail; the boost's afterfire),
//                    NPC cars that brake hard, the vortons, the small lamps that light smoke.
//   car_tyre_smoke   per wheel of a simulated car (jeep_marks): the tyre's heat from how it slides, the
//                    smoke thrown off the patch, the vortons a spinning wheel sheds.
//   car_exhaust_shimmer  the hot air at the pipe for the lens (jeep_heat_sources).
//
// Hooks: VIBE_SMOKE_QUALITY=0|1|2, VIBE_LOG_SMOKE=1 (once a second: the driven car's tyre heat, what it
// emitted, the vortons), VIBE_TEST_SMOKE_ENGINE=0|1|2 (every car's engine taken for modern / old / diesel),
// VIBE_TEST_SMOKE_COLD=1 (cold air: steam), VIBE_SHOT_SEQ=<every>,<count> (with --screenshot P.png
// --screenshot-after N: `count` more pictures P_s0.png .. before it, `every` frames apart, the last one
// `every` frames before N - a sequence to judge motion by), VIBE_TEST_BURNOUT / VIBE_TEST_JEEP_SKID /
// VIBE_TEST_JEEP_TURBO (jeep.cpp) stage a burnout, a slide, the boost; VIBE_TEST_DONUT a doughnut.
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/car_smoke.h"
#include "engine/smoke_volume.h"
#include "engine/gpu_particles.h"
#include "engine/highway.h"
#include "engine/terrain.h"
#include "engine/globe.h"
#include "engine/log.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <unordered_map>

namespace vibe {

namespace {
struct CarFx {
    car_smoke::Tyre tyre[4];
    car_smoke::Exhaust ex;
    uint64_t seen = 0;              // the frame it was last looked at
    glm::vec3 prev{0.0f};           // (NPC cars: where it was, for its speed)
    float prev_speed = 0.0f;
    bool has_prev = false, boost_was = false;
    float shimmer = 0.0f;
    float pop_t = 0.0f;             // seconds of afterfire light left
    float flame_acc = 0.0f, wake_acc = 0.0f;
    int   wake_side = 1;
    float load[4] = { 1.0f, 1.0f, 1.0f, 1.0f };      // each wheel's load against its share at rest
    float smoke_now = 0.0f;         // how hard its tyres smoke (the wake's vortons are shed only then)
    // VIBE_LOG_SMOKE
    uint32_t emitted = 0;
};
std::unordered_map<const void*, CarFx> g_fx;
std::vector<car_smoke::Vorton> g_vortons;
const void* g_air_car = nullptr;                // the car the air grid lies behind
std::vector<smokevol::Source> g_air_src;        // its smoking wheels since the last tick
glm::vec3 g_air_want{0.0f};                     // where the smoke is thought to be: the grid's middle (smokevol::focus_for)
bool g_air_have_want = false;
glm::vec3 g_air_want2{0.0f};                    // ... and the outer grid's (the cloud: further downwind, slower)
bool g_air_have_want2 = false;
glm::vec3 g_air_plane_at{0.0f};                // where the car stood when the road's plane was taken
int g_floor_missing = 0;                        // ground heights under the outer grid not yet asked for
float g_air_floor_y = 0.0f, g_air_floor_d = 0.0f;   // the road under the smoke (kept from when it was made)
glm::vec3 g_air_floor_n{0.0f, 1.0f, 0.0f};
float g_smoke_t = 1.0e9f;           // seconds since any tyre smoked
uint32_t g_rng = 0x1234ABCDu;
float r01() { g_rng = g_rng * 1664525u + 1013904223u; return float(g_rng >> 8) / 16777216.0f; }

// (jeep.cpp's rule: the sky's light on the ground by day, lux)
float day_lux(float sun_deg, float direct) {
    if (sun_deg > 0.0f) { const float s = std::sin(glm::radians(sun_deg)); return 400.0f + (100000.0f * s * (0.25f + 0.75f * direct) + 18000.0f * std::sqrt(s)); }
    if (sun_deg > -6.0f) return 3.0f * std::pow(400.0f / 3.0f, (sun_deg + 6.0f) / 6.0f);
    return std::max(0.25f, 3.0f * std::pow(0.1f, (-6.0f - sun_deg) / 6.0f));
}

car_smoke::Engine engine_of(const std::string& dir) {
    static const int force = std::getenv("VIBE_TEST_SMOKE_ENGINE") ? std::atoi(std::getenv("VIBE_TEST_SMOKE_ENGINE")) : -1;
    if (force >= 0) return car_smoke::Engine(std::clamp(force, 0, 2));
    for (const char* d : { "bus", "tipper", "truck", "van", "ambulance" }) if (dir == d) return car_smoke::Diesel;
    for (const char* d : { "muscle", "jeep" }) if (dir == d) return car_smoke::Old;
    return car_smoke::Modern;
}
}  // namespace

bool VulkanEngine::car_smoke_old() { static const bool old = std::getenv("VIBE_SMOKE_OLD") != nullptr; return old; }

float VulkanEngine::car_exhaust_shimmer(const JeepState* c) const {
    auto it = g_fx.find(c);
    return it == g_fx.end() ? 0.0f : it->second.shimmer;
}

// One wheel of a car simulated here (jeep_marks): g the contact patch, axle / up the wheel's, v the
// patch's velocity over the ground, hard: on asphalt or paving. Returns how hard it smokes (0..1).
float VulkanEngine::car_tyre_smoke(JeepState& J, int w, glm::vec3 g, glm::vec3 axle, glm::vec3 up, glm::vec3 v, float dt, bool hard) {
    if (dt <= 0.0f || w < 0 || w > 3 || car_smoke_old()) return 0.0f;
    CarFx& F = g_fx[&J];
    F.seen = frame_number_;
    const glm::mat4& B = J.st.body;
    const glm::vec3 fwd = -glm::normalize(glm::vec3(B[2]));
    glm::vec3 fw = glm::cross(up, axle);
    fw = glm::length(fw) > 1e-4f ? glm::normalize(fw) : fwd;
    if (glm::dot(fw, fwd) < 0.0f) fw = -fw;
    const glm::vec3 out = axle * ((J.wheel_pos[w].x < 0.0f ? -1.0f : 1.0f) * (glm::dot(axle, glm::vec3(B[0])) < 0.0f ? -1.0f : 1.0f));
    const float v_long = glm::dot(v, fw);
    // (the wheel turns the way the car goes, or - standing - the way the driver asks)
    const float way = std::abs(v_long) > 1.0f ? (v_long < 0.0f ? -1.0f : 1.0f) : (J.throttle_in < -0.05f ? -1.0f : 1.0f);
    float wheel_speed = std::abs(J.st.wheel_spin[w]) * J.wheel_radius;
    // THE BOOST'S LAUNCH: the push comes as an impulse on the body (jeep_tick), the physics' wheels do not
    // spin by it. What a launch on that much power looks like is shown all the same: under 65 km/h the
    // driven wheels are taken to turn up to 9 m/s faster than the road, less as the car gathers speed.
    const bool driven = w >= 2 || J.tune.front_drive > 0.05f;
    if (J.boosting && driven) {
        const float launch = 1.0f - glm::smoothstep(6.0f, 20.0f, std::abs(v_long));
        wheel_speed += 12.0f * launch;
        // (that much power lights the tyres at once: no half second of warming up, or the car has left before the smoke shows)
        if (launch > 0.2f) F.tyre[w].heat = std::max(F.tyre[w].heat, car_smoke::kSmokePoint + 5.0f * launch);
    }
    car_smoke::WheelIn in;
    in.contact = J.st.wheel_contact[w];
    in.wheel_speed = wheel_speed;
    in.v_long = std::abs(v_long);
    in.v_lat = std::abs(glm::dot(v, axle));
    // (how hard this wheel is pressed down, from its spring: in a bend the inner wheels are light and spin up,
    //  the outer ones carry the car - 60 % of the way, so that a wheel off its load still shows what it does)
    in.load = glm::mix(1.0f, car_smoke::wheel_load(J.tune.suspension_rest, J.st.suspension[w], J.tune.suspension_hz), 0.6f);
    F.load[w] = in.load;
    in.grip = J.surf_grip[w];
    in.surface = hard ? car_smoke::Asphalt : car_smoke::Earth;
    in.wet = glm::clamp(std::max(env_->wet, env_->rain * 1.5f), 0.0f, 1.0f);
    const car_smoke::TyreOut o = car_smoke::tyre_step(F.tyre[w], in, dt, gpup::on() ? gpup::smoke_quality() : 0);
    if (o.rate <= 0.0f && o.spray <= 0.0f) return o.smoke;
    F.smoke_now = std::max(F.smoke_now, o.smoke);
    g_smoke_t = 0.0f;
    glm::vec3 pos, vel;
    car_smoke::tyre_throw(fw, up, out, v, wheel_speed * way, J.wheel_radius, g, pos, vel);
    if (const uint32_t n = gpup::take_rate(F.tyre[w].acc, o.rate, dt)) {
        gpup::Burst b; b.kind = gpup::TyreSmoke; b.count = n;
        b.pos = pos; b.pos_jit = glm::vec3(0.10f, 0.04f, 0.10f) + glm::abs(axle) * (0.4f * J.wheel_width);
        // (the smoke leaves the tread slower than the tread goes - it is air, not rubber - and as puffs the size of
        //  the wheel arch: the dense core stays at the wheel instead of being thrown a car's length back)
        b.vel = vel * 0.55f; b.vel_jit = 0.35f + 0.10f * glm::length(vel);
        b.size = o.size * 1.4f; b.size_jit = 0.35f;
        b.life = o.life; b.life_jit = 0.3f;
        b.color = o.color; b.opacity = o.opacity;
        b.floor_y = g.y - 0.05f;
        gpup::emit(b);
        F.emitted += n;
    }
    if (o.spray > 0.0f) {
        static float acc[4] = {};
        if (const uint32_t n = gpup::take_rate(acc[w], o.spray, dt)) {
            gpup::Burst b; b.kind = gpup::Spray; b.count = n;
            b.pos = pos + up * 0.05f; b.pos_jit = glm::vec3(0.08f);
            b.vel = vel * 1.6f + up * 1.5f; b.vel_jit = 1.5f;
            b.size = 0.012f; b.life = 0.7f; b.color = glm::vec3(0.8f); b.opacity = 0.5f; b.floor_y = g.y - 0.05f;
            gpup::emit(b);
        }
    }
    // (the smoke volume round the car: this wheel turns in it - the tread drags the air round - and its smoke
    //  comes off the patch into it: smoke_volume.cpp, shaders/smoke_fluid.comp)
    if (o.smoke > 0.03f && (!g_air_car || g_air_car == &J) && g_air_src.size() < size_t(smokevol::kMaxSources)) {
        g_air_car = &J;
        smokevol::Source q;
        q.centre = g + up * J.wheel_radius; q.radius = J.wheel_radius;
        q.axle = smokevol::spin_axis(fw, up); q.half_width = std::max(0.5f * J.wheel_width, 0.08f);
        q.car_vel = v; q.spin = wheel_speed * way / std::max(J.wheel_radius, 0.1f);
        q.patch = pos; q.smoke = o.smoke;
        q.throw_vel = vel; q.heat = o.smoke;
        g_air_src.push_back(q);
    }
    // THE VORTONS A SLIDING TYRE SHEDS: the air dragged round by the tread turns about the axle the way
    // the tread goes over the road - behind a spinning wheel the smoke rolls up and over, backwards.
    if (o.smoke > 0.15f) {
        F.tyre[w].vort_acc += dt * (4.0f + 5.0f * o.smoke);
        if (F.tyre[w].vort_acc >= 1.0f) {
            F.tyre[w].vort_acc = 0.0f;
            const float tread = v_long - wheel_speed * way;
            car_smoke::Vorton q;
            q.p = pos + up * (0.25f + 0.2f * r01()) + glm::normalize(vel + glm::vec3(0.0f, 1e-3f, 0.0f)) * 0.3f;
            q.axis = glm::normalize(glm::cross(up, fw) * (tread > 0.0f ? -1.0f : 1.0f) + glm::vec3(r01() - 0.5f, r01() - 0.5f, r01() - 0.5f) * 0.5f);
            q.v = vel * 0.6f;
            q.gamma = glm::clamp(0.5f + 0.22f * std::abs(tread), 0.5f, 2.6f) * (0.7f + 0.6f * r01());
            q.core = 0.28f + 0.12f * r01();
            q.life = 2.5f + 1.5f * r01();
            car_smoke::vorton_add(g_vortons, q, gpup::kMaxVortons);
        }
    }
    return o.smoke;
}

void VulkanEngine::car_smoke_tick(float dt) {
    // VIBE_SHOT_SEQ=<every>,<count>: pictures before the --screenshot one, `every` frames apart
    if (static const char* sq = std::getenv("VIBE_SHOT_SEQ"); sq && !opts_.screenshot_path.empty()) {
        static int every = 0, count = 0;
        if (every == 0) { std::sscanf(sq, "%d,%d", &every, &count); every = std::max(every, 1); }
        for (int k = 0; k < count; ++k)
            if (int(frame_number_) == opts_.screenshot_after_frames - every * (count - k)) {
                std::string p = opts_.screenshot_path;
                const size_t dot = p.rfind('.');
                pending_screenshot_path_ = p.substr(0, dot) + "_s" + std::to_string(k) + (dot == std::string::npos ? std::string(".png") : p.substr(dot));
            }
    }
    if (dt <= 0.0f || !globe::current().home) { gpup::set_vortons({}); gpup::set_smoke_lamps({}); return; }
    dt = std::min(dt, 0.1f);
    gpup::set_smoke_quality(rt_.smoke_quality);
    const glm::vec3 eye = player_.eye_position();
    const int quality = gpup::on() && !car_smoke_old() ? gpup::smoke_quality() : 0;
    static const bool log_on = std::getenv("VIBE_LOG_SMOKE") != nullptr;
    static const bool test_cold = std::getenv("VIBE_TEST_SMOKE_COLD") != nullptr;
    const bool cold = test_cold || env_->temp_c < 6.0f;
    g_smoke_t += dt;

    // (a lamp against the day: as the cars' own glow is weighed - nothing at noon, all of it at night)
    const float lamp_k = std::min(1.0f, 14.0f / day_lux(env_->sun_elev > -999.0f ? env_->sun_elev : rt_.sun_pitch_deg, env_->cloud_direct));
    struct Lamp { float d; glm::vec4 a, b; };
    std::vector<Lamp> lamps;

    auto one = [&](JeepState* c, bool npc) {
        if (!c || !c->posed) return;
        const glm::mat4& B = c->st.body;
        const glm::vec3 p0(B[3]);
        const float de = glm::distance(p0, eye);
        if (de > 90.0f) return;
        CarFx& F = g_fx[c];
        F.seen = frame_number_;
        glm::vec3 vel = c->st.velocity;
        if (npc) {
            // (an NPC car has no physics: its speed from where it was)
            vel = F.has_prev ? (p0 - F.prev) / dt : glm::vec3(0.0f);
            if (glm::length(vel) > 80.0f) vel = glm::vec3(0.0f);      // (lent to another agent: a jump)
        }
        const float speed = glm::length(vel);
        const glm::vec3 fwd = -glm::normalize(glm::vec3(B[2])), up = glm::normalize(glm::vec3(B[1]));
        // ---- an NPC car that brakes as hard as its tyres allow: they slide (no physics tells it - by its loss of speed)
        if (npc && F.has_prev && quality > 0) {
            const float decel = (F.prev_speed - speed) / dt;
            const bool lock = decel > 6.0f && decel < 40.0f && speed > 5.0f;
            for (int w = 0; w < 4; ++w) {
                const glm::vec3 g(B * glm::vec4(c->wheel_pos[w].x, 0.03f, c->wheel_pos[w].z, 1.0f));
                car_smoke::WheelIn in;
                in.contact = true; in.v_long = speed; in.wheel_speed = lock ? 0.35f * speed : speed;
                in.surface = highway::on_dirt(g.x, g.z) ? car_smoke::Earth : car_smoke::Asphalt;
                in.wet = glm::clamp(std::max(env_->wet, env_->rain * 1.5f), 0.0f, 1.0f);
                const car_smoke::TyreOut o = car_smoke::tyre_step(F.tyre[w], in, dt, quality);
                if (o.rate <= 0.0f) continue;
                g_smoke_t = 0.0f;
                F.smoke_now = std::max(F.smoke_now, o.smoke);
                glm::vec3 pos, pv;
                const glm::vec3 axle = glm::normalize(glm::vec3(B[0]));
                car_smoke::tyre_throw(fwd, up, axle * (c->wheel_pos[w].x < 0.0f ? -1.0f : 1.0f), vel, in.wheel_speed, c->wheel_radius, g, pos, pv);
                if (const uint32_t n = gpup::take_rate(F.tyre[w].acc, o.rate, dt)) {
                    gpup::Burst b; b.kind = gpup::TyreSmoke; b.count = n; b.apart = true;
                    b.pos = pos; b.pos_jit = glm::vec3(0.12f, 0.04f, 0.12f);
                    b.vel = pv; b.vel_jit = 0.35f + 0.15f * glm::length(pv);
                    b.size = o.size; b.size_jit = 0.35f; b.life = o.life; b.life_jit = 0.3f;
                    b.color = o.color; b.opacity = o.opacity; b.floor_y = g.y - 0.05f;
                    gpup::emit(b);
                    static uint64_t said = 0;
                    if (log_on && frame_number_ > said + 30) { said = frame_number_; log::infof("[smoke] an NPC car (%s) brakes at %.1f m/s2 from %.0f km/h, %.0f m from the eye: its tyres smoke (%.2f)", c->dir.c_str(), double(decel), double(speed * 3.6f), double(de), double(o.smoke)); }
                }
            }
        }
        F.prev = p0; F.prev_speed = speed; F.has_prev = true;
        // ---- the exhaust
        car_smoke::ExhaustIn in;
        in.running = c->snd_running || c->driving;
        in.rpm = glm::clamp(c->snd_rpm / std::max(c->tune.engine_max_rpm, 1000.0f), 0.0f, 1.0f);
        in.load = glm::clamp(c->snd_load, 0.0f, 1.0f);
        in.gear = c->driving ? c->st.gear : c->snd_gear;
        in.speed = speed;
        in.engine = engine_of(c->dir);
        in.cold = cold;
        in.boost = c->boosting;
        const car_smoke::ExhaustOut o = car_smoke::exhaust_step(F.ex, in, dt);
        F.shimmer = o.shimmer;
        const glm::vec3 back = -fwd;
        const float tz = 0.5f * (c->tail[0].z + c->tail[1].z);
        glm::vec3 pipe[2];
        // (the pose is the last frame's here and the particles are born a frame on: led by two frames' travel, or a flame at 100 km/h starts a metre behind its pipe)
        for (int s = 0; s < 2; ++s) pipe[s] = glm::vec3(B * glm::vec4(c->tail[s].x * 0.55f, 0.30f, tz + 0.06f, 1.0f)) + vel * (npc ? dt : 2.0f * dt);
        const bool twin = in.engine == car_smoke::Old || c->boosting;       // (the old V8: a pipe each side; the others one, on the right)
        if (o.puffs > 0 && quality > 0) {
            if (log_on && c == jeep_) log::infof("[smoke] exhaust: %u puffs at frame %llu (cold %d, load %.2f, opacity %.2f, size %.2f)", o.puffs, static_cast<unsigned long long>(frame_number_), cold ? 1 : 0, double(in.load), double(o.opacity), double(o.size));
            gpup::Burst b; b.kind = gpup::Smoke; b.count = o.puffs;
            b.pos = pipe[1] + back * 0.12f; b.pos_jit = glm::vec3(0.03f);
            if (twin && r01() < 0.5f) b.pos = pipe[0] + back * 0.12f;
            // (out of the pipe backwards, and left behind: it takes a third of the car's speed - it is in the wake)
            b.vel = vel * 0.3f + back * (1.2f + 2.5f * in.load) + up * 0.15f; b.vel_jit = 0.25f + 0.04f * speed;
            b.size = o.size; b.size_jit = 0.3f; b.life = o.life; b.life_jit = 0.3f;
            b.color = o.color; b.opacity = o.opacity;
            b.floor_y = p0.y - 0.1f;
            gpup::emit(b);
            F.emitted += o.puffs;
        }
        // ---- THE BOOST: an afterfire where it comes in, at each change of gear and where it is let go; while it
        //      pushes a short flame licks out of each pipe. (The blue glow at the tail it had is gone.)
        const bool pop = !car_smoke_old() && (o.pop || (c->boosting && !F.boost_was) || (!c->boosting && F.boost_was));
        F.boost_was = c->boosting;
        if (pop && gpup::on()) {
            F.pop_t = 0.10f;
            if (log_on) log::infof("[smoke] afterfire at frame %llu (%s, %.0f km/h)", static_cast<unsigned long long>(frame_number_), c->dir.c_str(), double(speed * 3.6f));
            for (int s = twin ? 0 : 1; s < 2; ++s) {
                gpup::Burst b; b.kind = gpup::Flame; b.count = 14;
                b.pos = pipe[s] + back * 0.10f; b.pos_jit = glm::vec3(0.03f);
                b.vel = vel + back * 7.0f; b.cone = 0.92f; b.speed_jit = 0.7f; b.vel_jit = 0.3f;
                b.size = 0.11f; b.size_jit = 0.4f; b.life = 0.16f; b.life_jit = 0.4f;
                b.color = glm::vec3(1.0f, 0.6f, 0.25f); b.opacity = 1.0f; b.floor_y = p0.y - 0.1f;
                gpup::emit(b);
                gpup::Burst k; k.kind = gpup::Spark; k.count = 5;
                k.pos = pipe[s] + back * 0.10f; k.vel = vel + back * 9.0f; k.cone = 0.85f; k.speed_jit = 0.6f;
                k.size = 0.008f; k.life = 0.5f; k.life_jit = 0.5f; k.color = glm::vec3(1.0f, 0.6f, 0.2f); k.opacity = 0.6f; k.floor_y = p0.y - 0.1f;
                gpup::emit(k);
            }
        }
        if (c->boosting && gpup::on() && !car_smoke_old()) {
            if (const uint32_t n = gpup::take_rate(F.flame_acc, 70.0f, dt)) {
                for (int s = 0; s < 2; ++s) {
                    gpup::Burst b; b.kind = gpup::Flame; b.count = (n + uint32_t(s)) / 2u;
                    if (!b.count) continue;
                    b.pos = pipe[s] + back * 0.06f; b.pos_jit = glm::vec3(0.015f);
                    b.vel = vel + back * 5.0f; b.cone = 0.96f; b.speed_jit = 0.5f;
                    b.size = 0.055f; b.size_jit = 0.3f; b.life = 0.07f; b.life_jit = 0.4f;
                    b.color = glm::vec3(0.6f, 0.7f, 1.0f); b.opacity = 0.7f; b.floor_y = p0.y - 0.1f;
                    gpup::emit(b);
                }
            }
        }
        // ---- the lamps that light smoke: its tail lamps (brighter on the brake), an afterfire's flash
        F.pop_t = std::max(0.0f, F.pop_t - dt);
        if (g_smoke_t < 14.0f || F.pop_t > 0.0f) {
            const bool brake = c->braking();
            if (brake || c->lights_on)
                for (int s = 0; s < 2; ++s) {
                    const glm::vec3 lp = glm::vec3(B * glm::vec4(c->tail[s], 1.0f)) + back * 0.25f;
                    lamps.push_back({ glm::distance(lp, eye), glm::vec4(lp, brake ? 4.5f : 3.0f), glm::vec4(glm::vec3(1.0f, 0.05f, 0.03f) * ((brake ? 1.6f : 0.4f) * lamp_k), 0.0f) });
                }
            if (F.pop_t > 0.0f) lamps.push_back({ 0.0f, glm::vec4(pipe[1] + back * 0.4f, 4.0f), glm::vec4(glm::vec3(1.0f, 0.55f, 0.2f) * (30.0f * F.pop_t * std::max(lamp_k, 0.15f)), 0.0f) });
        }
        // ---- the wake: behind a car that moves through its own smoke the air turns about upright axes, one way
        //      then the other (what pulls a drift's smoke into curls behind the tail)
        if (F.smoke_now > 0.2f && speed > 4.0f) {
            F.wake_acc += dt * 3.0f;
            if (F.wake_acc >= 1.0f) {
                F.wake_acc = 0.0f; F.wake_side = -F.wake_side;
                car_smoke::Vorton q;
                q.p = p0 + back * (std::abs(tz) + 0.8f) + glm::normalize(glm::vec3(B[0])) * (0.7f * float(F.wake_side)) + up * 0.7f;
                q.axis = up * float(F.wake_side);
                q.v = vel * 0.35f;
                q.gamma = glm::clamp(0.12f * speed, 0.5f, 2.4f);
                q.core = 0.55f; q.life = 3.0f;
                car_smoke::vorton_add(g_vortons, q, gpup::kMaxVortons);
            }
        }
        F.smoke_now *= std::exp(-3.0f * dt);
        if (log_on && c == jeep_ && frame_number_ % 60 == 0) {
            log::infof("[smoke] %s: tyre heat %.1f %.1f %.1f %.1f (smokes from %.1f), smoking %.2f; exhaust shimmer %.2f, load %.2f, %.0f km/h; %u particles in the last second; %zu vortons; wheel loads %.2f %.2f %.2f %.2f",
                       c->dir.c_str(), double(F.tyre[0].heat), double(F.tyre[1].heat), double(F.tyre[2].heat), double(F.tyre[3].heat), double(car_smoke::kSmokePoint),
                       double(F.smoke_now), double(F.shimmer), double(in.load), double(speed * 3.6f), F.emitted, g_vortons.size(), double(F.load[0]), double(F.load[1]), double(F.load[2]), double(F.load[3]));
            F.emitted = 0;
        }
    };
    for (JeepState* c : jeep_all_) one(c, false);
    for (const NpcCar& nc : npc_cars_)
        if (nc.agent >= 0 && !nc.still && std::find(jeep_all_.begin(), jeep_all_.end(), nc.car) == jeep_all_.end()) one(nc.car, true);

    // (cars not looked at for a while: forgotten)
    if (frame_number_ % 600 == 0)
        for (auto it = g_fx.begin(); it != g_fx.end();) it = it->second.seen + 600 < frame_number_ ? g_fx.erase(it) : std::next(it);

    // ---- the smoke volume: where it lies (over the smoke, not on the car), the road and the body in it, the
    //      wheels that smoked since the last time, the small lamps
    {
        smokevol::Inputs& sv = smokevol::inputs();
        const JeepState* c = nullptr;
        for (const JeepState* j : jeep_all_) if (j == g_air_car) c = j;
        if (!c) g_air_car = nullptr;
        sv.volume = quality > 0 && smoke_volume_wanted();
        const float keep = sv.volume ? 45.0f : 10.0f;       // (the volume's smoke hangs on after the wheels have stopped)
        sv.on = c && c->posed && g_smoke_t < keep && quality > 0;
        sv.src.swap(g_air_src);
        g_air_src.clear();
        sv.lamps.clear();
        for (size_t i = 0; i < lamps.size() && sv.lamps.size() < size_t(smokevol::kMaxLamps); ++i)
            sv.lamps.push_back({ glm::vec3(lamps[i].a), lamps[i].a.w, glm::vec3(lamps[i].b) });
        if (sv.on) {
            const glm::mat4& B = c->st.body;
            const glm::vec3 p0(B[3]), fwd = -glm::normalize(glm::vec3(B[2])), up = glm::normalize(glm::vec3(B[1]));
            const float half_len = std::max(std::abs(0.5f * (c->tail[0].z + c->tail[1].z)), 1.2f);
            const glm::vec3 wind_h(wind_vel_.x, 0.0f, wind_vel_.z);
            if (!sv.src.empty()) {
                // where this smoke will be in a second or so: off the patches, thrown and blown
                glm::vec3 at(0.0f), thr(0.0f);
                float lowest = 1.0e9f;
                for (const smokevol::Source& s : sv.src) { at += s.patch; thr += s.throw_vel; lowest = std::min(lowest, glm::dot(up, s.patch)); }
                at /= float(sv.src.size()); thr /= float(sv.src.size());
                glm::vec3 drift = wind_h * (smokevol::kWindShareMid * 2.5f) + glm::vec3(thr.x, 0.0f, thr.z) * 0.5f;
                if (const float dl = glm::length(drift); dl > 3.5f) drift *= 3.5f / dl;
                const glm::vec3 target = at + drift;
                if (!g_air_have_want) { g_air_want = target; g_air_have_want = true; }
                else g_air_want += (target - g_air_want) * (1.0f - std::exp(-dt / 1.2f));
                g_air_want = smokevol::focus_for(g_air_want, p0, half_len + 0.4f);
                // (the road there: the car's own plane while it stands near upright, else level)
                g_air_floor_n = up.y > 0.94f ? up : glm::vec3(0.0f, 1.0f, 0.0f);
                g_air_floor_d = up.y > 0.94f ? lowest - 0.06f : p0.y;
                g_air_floor_y = p0.y;
                g_air_plane_at = p0;
            } else if (g_air_have_want) g_air_want += wind_h * (smokevol::kWindShareMid * 0.6f * dt);      // (it follows the smoke downwind, slower than the wind: the old smoke counts too)
            else { g_air_want = p0 - fwd * 2.0f; g_air_have_want = true; g_air_floor_n = glm::vec3(0.0f, 1.0f, 0.0f); g_air_floor_d = g_air_floor_y = p0.y; g_air_plane_at = p0; }
            sv.focus = g_air_want;
            // THE OUTER GRID lies over the cloud: where the smoke is, pushed downwind by what the wind carries it in
            // some seconds (no more than 14 m), followed slowly; while the car smokes it is never nearer than 10 m to one
            // of its sides. A car that has stopped smoking and drives off leaves both grids where the cloud is: the cloud
            // hangs there as it was (it does not turn into particles because its maker left).
            {
                glm::vec3 push = wind_h * (smokevol::kWindShareMid * 7.0f);
                if (const float pl = glm::length(push); pl > 14.0f) push *= 14.0f / pl;
                const glm::vec3 target2 = g_air_want + push;
                if (!g_air_have_want2) { g_air_want2 = target2; g_air_have_want2 = true; }
                else g_air_want2 += (target2 - g_air_want2) * (1.0f - std::exp(-dt / 3.0f));
                if (!sv.src.empty()) g_air_want2 = smokevol::focus_for(g_air_want2, p0, half_len + 0.4f, 10.0f, smokevol::extent_outer());
                sv.focus_outer = g_air_want2;
                sv.car = g_air_plane_at;
                // THE GROUND under it, as it is drawn from close by: a road's own surface (its crown and cross fall),
                // else the ground with its close relief; where people stand on something built (a pad), that. Asked for
                // once a lattice point, 48 a frame at most, those round the car first (engine/smoke_volume.h FloorMap).
                if (sv.volume) {
                    const glm::ivec2 first = smokevol::floor_first(smokevol::origin_cell_outer(sv.focus_outer, g_air_floor_y));
                    const bool home = globe::current().home;
                    const float wl = rt_.water_level;
                    g_floor_missing = sv.floor.fill(first.x, first.y, glm::vec2(g_air_plane_at.x, g_air_plane_at.z), 48, [&](float x, float z) {
                        float y = people_ground(x, z);
                        if (home) {
                            if (float rd = 0.0f, rh = 0.0f, rs = 0.0f; highway::nearest(x, z, 8.0f, rd, rh, rs) && rd < 5.6f) y = std::max(y, rh - highway::cross_fall(rd));
                            else { const float gh = world_ground_height(x, z, wl, 9); y = std::max(y, gh + std::max(0.0f, raymarch_ground_relief(x, z, gh, wl))); }
                        }
                        return y;
                    });
                }
            }
            sv.floor_y = g_air_floor_y; sv.floor_n = g_air_floor_n; sv.floor_d = g_air_floor_d;
            sv.box = true;
            // (the body between the wheels, from the sills up: the wheels and their arches stay outside it, so
            //  the smoke rolls round the tyres and up the car's flanks)
            float track = 0.75f;
            for (int w = 0; w < 4; ++w) track = std::max(track, std::abs(c->wheel_pos[w].x));
            sv.box_c = p0 + up * 0.80f; sv.box_x = glm::normalize(glm::vec3(B[0])); sv.box_z = fwd;
            sv.box_half = glm::vec3(std::max(track - 0.5f * c->wheel_width - 0.12f, 0.4f), 0.45f, half_len);
            sv.box_vel = c->st.velocity;
        } else if (g_smoke_t >= keep) { g_air_car = nullptr; g_air_have_want = false; g_air_have_want2 = false; }
    }
    // ---- the vortons, and what the particles are told of them
    car_smoke::vortons_step(g_vortons, wind_vel_, dt);
    std::vector<glm::vec4> pairs;
    pairs.reserve(g_vortons.size() * 2);
    for (const car_smoke::Vorton& q : g_vortons) {
        pairs.push_back(glm::vec4(q.p, q.core));
        pairs.push_back(glm::vec4(q.axis * (q.gamma * std::max(0.0f, 1.0f - q.age / q.life)), 0.0f));
    }
    gpup::set_vortons(pairs);
    std::sort(lamps.begin(), lamps.end(), [](const Lamp& a, const Lamp& b) { return a.d < b.d; });
    std::vector<glm::vec4> lp;
    for (size_t i = 0; i < lamps.size() && i < gpup::kMaxSmokeLamps; ++i) { lp.push_back(lamps[i].a); lp.push_back(lamps[i].b); }
    gpup::set_smoke_lamps(lp);
}

}  // namespace vibe

namespace vibe {
float VulkanEngine::car_boost_view() const { return jeep_ && jeep_->driving && !car_smoke_old() ? glm::clamp(jeep_->boost_k, 0.0f, 1.0f) : 0.0f; }
}  // namespace vibe
