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
//
// 2026-12-04: a damaged ENGINE's smoke and a wheel's DUST off unmade ground go into the same smoke volume as the tyres' (each
// its own kind: engine/smoke_volume.h Kind, KindTune) - particles only where the volume does not reach or is off.
// VIBE_TEST_ENGINE_SMOKE=<health> makes the driven car's engine smoke as at that health.
//
// 2026-12-05: THE DUST is the particle layer's too (smoke_tracers.comp dust tracers) and comes off EVERY car on loose ground - the
// driven one and remote players' (car_tyre_smoke), traffic (car_smoke_tick, `one`), the quarry's lorries (smokevol::feed_dust) - by
// the ground's looseness and colour (car_smoke.h ground_dust), thrown as dust_throw says. Particles (gpup::Dust) only where the
// volume does not reach - outside its field (about 100 m round the smoke it holds) or with the volume off - and within kDustReach.
// VIBE_DUST_SPRITES=1: the old way, every wheel's dust as particles (to compare).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/car_damage.h"
#include "engine/car_smoke.h"
#include "engine/car_crashfx.h"
#include "engine/smoke_volume.h"
#include "engine/gpu_particles.h"
#include "engine/highway.h"
#include "engine/terrain.h"
#include "engine/globe.h"
#include "engine/log.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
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
    glm::vec3 prev_fwd{0.0f};       // (its nose a frame ago: its turning, for the smoke's grids - smokevol::Box::spin)
    float spin = 0.0f;              // (that turning, rad/s about up, smoothed over a few frames)
    float shimmer = 0.0f;
    float pop_t = 0.0f;             // seconds of afterfire light left
    float flame_acc = 0.0f, wake_acc = 0.0f;
    int   wake_side = 1;
    float load[4] = { 1.0f, 1.0f, 1.0f, 1.0f };      // each wheel's load against its share at rest
    float dust_acc[4] = {};         // (an NPC car's dust as particles, where the volume does not reach)
    float smoke_now = 0.0f;         // how hard its tyres smoke (the wake's vortons are shed only then)
    float mass_now = 0.0f;          // the most smoke mass one of its tyres gave off this second (VIBE_LOG_SMOKE)
    // VIBE_LOG_SMOKE
    uint32_t emitted = 0;
};
std::unordered_map<const void*, CarFx> g_fx;
std::vector<car_smoke::Vorton> g_vortons;
const void* g_air_car = nullptr;                // the car the finest smoke grid serves (the driven one if it smokes, else the smoking car nearest the eye)
struct Src { const void* car; smokevol::Source q; glm::vec3 col{0.0f}; };      // (col: a dust source's ground colour)
std::vector<Src> g_srcs;                        // every smoking wheel since the last tick, of any car
bool g_feed_ok = false;                         // the volume takes smoke now (car_smoke_tick: on, quality > 0)
glm::vec3 g_dust_col{0.0f};                     // the dust's colour the volume draws: its ground's, followed over a second
constexpr float kDustReach = 300.0f;            // dust as particles where the volume does not reach - no further from the eye than this
bool dust_sprites_only() { static const bool v = std::getenv("VIBE_DUST_SPRITES") != nullptr; return v; }      // VIBE_DUST_SPRITES=1: every wheel's dust as GPU particles (the way before 2026-12-04), not into the volume
// Dust as GPU particles (where the volume does not take it): a burst along the throw
void dust_particles(float& acc, const car_smoke::DustOut& du, glm::vec3 pos, glm::vec3 vel, glm::vec3 col, float floor_y, float dt) {
    if (const uint32_t n = gpup::take_rate(acc, du.rate, dt)) {
        gpup::Burst b; b.kind = gpup::Dust; b.count = n;
        b.pos = pos; b.pos_jit = glm::vec3(0.18f, 0.06f, 0.18f);
        b.vel = vel * 0.6f; b.vel_jit = 0.8f + 1.2f * du.roll;
        b.size = du.size; b.size_jit = 0.35f;
        b.life = du.life; b.life_jit = 0.35f;
        b.color = col * 0.85f;
        b.opacity = du.opacity;
        b.floor_y = floor_y;
        gpup::emit(b);
    }
}
struct Seen { const void* car; smokevol::Box box; glm::vec3 p0, up; float half_len, d_eye; };
std::vector<Seen> g_seen;                       // the cars looked at this tick (their bodies stand in the smoke's grids)
float g_prim_t = 1.0e9f;                        // seconds since that car smoked
glm::vec3 g_air_p0{0.0f};                       // where that car was last seen
float g_air_half_len = 2.0f;
bool g_air_have_p0 = false;
glm::vec3 g_air_want3{0.0f};                    // the field's middle
bool g_air_have_want3 = false;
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
    for (const char* d : { "muscle", "jeep", "banger" }) if (dir == d) return car_smoke::Old;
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
    if (dt <= 0.0f || w < 0 || w > 3 || (car_smoke_old() && hard)) return 0.0f;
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
    // DUST OFF UNMADE GROUND (2026-12-04; it was jeep_marks' own particles): into the smoke volume as its own kind - tan, heavy,
    // it settles and is gone sooner (engine/smoke_volume.h KindTune) -; particles where the volume does not reach or is off
    // (2026-12-05: by the ground's looseness and colour, the ground's wetness too; thrown as dust_throw says - the rooster tail -; the
    //  particle layer's tracers carry it near the wheels: smoke_volume.cpp, smoke_tracers.comp)
    if (!hard) {
        const int sk = J.surf_kind[w] != 0 ? J.surf_kind[w] : 4;      // (not hard but not told: a remote player's car - its ground is not simulated here)
        const car_smoke::GroundDust gd = car_smoke::ground_dust(sk, highway::on_dirt(g.x, g.z), J.water_depth);
        const car_smoke::DustOut du = car_smoke::dust_step(in, in.wet, gd.loose);
        if (du.mass > 0.01f) {
            glm::vec3 dpos, dvel;
            car_smoke::dust_throw(fw, up, out, v, wheel_speed * way, J.wheel_radius, g, du.roll, du.slide, dpos, dvel);
            const bool held = !dust_sprites_only() && smokevol::feed_dust(&J, dpos, g + up * J.wheel_radius, smokevol::spin_axis(fw, up), J.wheel_radius, v, dvel, du.mass, gd.color);
            if (held) { g_srcs.back().q.half_width = std::max(0.5f * J.wheel_width, 0.08f); g_srcs.back().q.spin = wheel_speed * way / std::max(J.wheel_radius, 0.1f); }
            else if (gpup::on() && glm::distance(g, glm::vec3(current_frame_view_.inv_view[3])) < kDustReach)
                dust_particles(J.dust_acc[w], du, dpos, dvel, gd.color, g.y - 0.05f, dt);
        }
    }
    if (car_smoke_old()) return 0.0f;
    const car_smoke::TyreOut o = car_smoke::tyre_step(F.tyre[w], in, dt, gpup::on() ? gpup::smoke_quality() : 0);
    if (o.rate <= 0.0f && o.spray <= 0.0f && o.mass <= 0.01f) return o.smoke;      // (mass without rate: a hot tyre that no longer slides still fumes into the volume)
    F.smoke_now = std::max(F.smoke_now, o.smoke);
    g_smoke_t = 0.0f;
    glm::vec3 pos, vel;
    car_smoke::tyre_throw(fw, up, out, v, wheel_speed * way, J.wheel_radius, g, pos, vel);
    // WHERE THE SMOKE GOES: into the simulated volume (smoke_volume.cpp) - any car's, at any place the grids hold.
    // Particles only where the volume is switched off, or for a wheel the grids do not reach (a second car smoking
    // 150 m from the first): those are not hidden (`apart`).
    const bool vol = smoke_volume_wanted();
    const glm::vec4 field = smokevol::field_corner();
    const bool held = vol && g_srcs.size() < size_t(smokevol::kMaxSources) && (field.w < 0.5f || smokevol::in_field(pos, field));
    if (const uint32_t n = held ? 0u : gpup::take_rate(F.tyre[w].acc, o.rate, dt)) {
        gpup::Burst b; b.kind = gpup::TyreSmoke; b.count = n; b.apart = vol;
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
    // (the smoke volume: this wheel turns in it - the tread drags the air round - and its smoke comes off the patch
    //  into it, by the MASS the tyre model gives: smoke_volume.cpp, shaders/smoke_fluid.comp)
    if (o.mass > 0.01f && (held || !vol) && g_srcs.size() < size_t(smokevol::kMaxSources)) {
        smokevol::Source q;
        q.centre = g + up * J.wheel_radius; q.radius = J.wheel_radius;
        q.axle = smokevol::spin_axis(fw, up); q.half_width = std::max(0.5f * J.wheel_width, 0.08f);
        q.car_vel = v; q.spin = wheel_speed * way / std::max(J.wheel_radius, 0.1f);
        q.patch = pos; q.smoke = vol ? o.mass : o.smoke;
        q.throw_vel = vel; q.heat = std::min(1.0f, 0.4f + 0.6f * o.smoke);
        g_srcs.push_back({ &J, q });
        F.mass_now = std::max(F.mass_now, o.mass);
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
    // VIBE_SHOT_AT="<s>,<s>,...": pictures by the CLOCK - seconds since the driver took the wheel (the clock
    // VIBE_TEST_KEYS goes by): P_t0.png, P_t1.png ...; the last time is the --screenshot picture itself and ends
    // the run (so a series shows the same moments whatever the frame rate; give --frames a large number).
    if (static const char* sa = std::getenv("VIBE_SHOT_AT"); sa && !opts_.screenshot_path.empty() && jeep_ && jeep_->driving) {      // VIBE_SHOT_AT="<s>,<s>,...": pictures P_t0.png .. by seconds at the wheel; the last is the --screenshot one and ends the run
        static std::vector<float> at; static size_t next = 0; static float tt = 0.0f;
        if (at.empty()) for (const char* q = sa; q && *q; q = std::strchr(q, ','), q = q ? q + 1 : q) at.push_back(float(std::atof(q)));
        tt += dt;
        if (next < at.size() && tt >= at[next]) {
            if (next + 1 == at.size()) {
                opts_.screenshot_after_frames = int(frame_number_) + 1;
                if (opts_.max_frames >= 0) opts_.max_frames = opts_.screenshot_after_frames + 20;
            } else {
                std::string p = opts_.screenshot_path;
                const size_t dot = p.rfind('.');
                pending_screenshot_path_ = p.substr(0, dot) + "_t" + std::to_string(next) + (dot == std::string::npos ? std::string(".png") : p.substr(dot));
            }
            ++next;
        }
    }
    if (dt <= 0.0f || !globe::current().home) { gpup::set_vortons({}); gpup::set_smoke_lamps({}); return; }
    dt = std::min(dt, 0.1f);
    gpup::set_smoke_quality(rt_.smoke_quality);
    g_seen.clear();
    const bool vol_on = smoke_volume_wanted();
    // (the eye: the picture's own - at the wheel the player's body is not where the view is)
    const glm::vec3 eye = frame_number_ > 2 ? glm::vec3(current_frame_view_.inv_view[3]) : player_.eye_position();
    const int quality = gpup::on() && !car_smoke_old() ? gpup::smoke_quality() : 0;
    static const bool log_on = std::getenv("VIBE_LOG_SMOKE") != nullptr;
    static const bool test_cold = std::getenv("VIBE_TEST_SMOKE_COLD") != nullptr;
    const bool cold = test_cold || env_->temp_c < 6.0f;
    g_smoke_t += dt;
    g_feed_ok = quality > 0 && vol_on;

    // (a lamp against the day: as the cars' own glow is weighed - nothing at noon, all of it at night)
    const float lamp_k = std::min(1.0f, 14.0f / day_lux(env_->sun_elev > -999.0f ? env_->sun_elev : rt_.sun_pitch_deg, env_->cloud_direct));
    struct Lamp { float d; glm::vec4 a, b; glm::vec3 dir{0.0f}; };     // dir: the way it shines (0: all ways)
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
                if (o.rate <= 0.0f && o.mass <= 0.01f) continue;
                g_smoke_t = 0.0f;
                F.smoke_now = std::max(F.smoke_now, o.smoke);
                glm::vec3 pos, pv;
                const glm::vec3 axle = glm::normalize(glm::vec3(B[0]));
                car_smoke::tyre_throw(fwd, up, axle * (c->wheel_pos[w].x < 0.0f ? -1.0f : 1.0f), vel, in.wheel_speed, c->wheel_radius, g, pos, pv);
                // (into the volume, as any car's - above; particles where the grids do not reach)
                const glm::vec4 field = smokevol::field_corner();
                const bool held = vol_on && g_srcs.size() < size_t(smokevol::kMaxSources) && (field.w < 0.5f || smokevol::in_field(pos, field));
                if (held && o.mass > 0.01f) {
                    smokevol::Source q;
                    q.centre = g + up * c->wheel_radius; q.radius = c->wheel_radius;
                    q.axle = smokevol::spin_axis(fwd, up); q.half_width = std::max(0.5f * c->wheel_width, 0.08f);
                    q.car_vel = vel; q.spin = in.wheel_speed / std::max(c->wheel_radius, 0.1f);
                    q.patch = pos; q.smoke = o.mass; q.throw_vel = pv; q.heat = std::min(1.0f, 0.4f + 0.6f * o.smoke);
                    g_srcs.push_back({ c, q });
                    F.mass_now = std::max(F.mass_now, o.mass);
                    static uint64_t said = 0;
                    if (log_on && frame_number_ > said + 30) { said = frame_number_; log::infof("[smoke] an NPC car (%s) brakes at %.1f m/s2 from %.0f km/h, %.0f m from the eye: its tyres smoke into the volume (mass %.2f)", c->dir.c_str(), double(decel), double(speed * 3.6f), double(de), double(o.mass)); }
                }
                if (const uint32_t n = held ? 0u : gpup::take_rate(F.tyre[w].acc, o.rate, dt)) {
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
        // ---- AN NPC CAR ON A DIRT ROAD (2026-12-05: traffic made no dust at all): each side's dust - front and rear wheel as one source,
        //      at the rear one - by its speed, and much more while it brakes so hard its wheels lock; into the volume, particles beyond it
        if (npc && F.has_prev && quality > 0 && speed > 1.5f) {
            const float decel = (F.prev_speed - speed) / dt;
            const bool lock = decel > 6.0f && decel < 40.0f && speed > 5.0f;
            const glm::vec3 axle = glm::normalize(glm::vec3(B[0]));
            for (int w = 2; w < 4; ++w) {
                const glm::vec3 g(B * glm::vec4(c->wheel_pos[w].x, 0.03f, c->wheel_pos[w].z, 1.0f));
                if (!highway::on_dirt(g.x, g.z)) continue;
                car_smoke::WheelIn in;
                in.contact = true; in.v_long = speed; in.wheel_speed = lock ? 0.35f * speed : speed; in.surface = car_smoke::Earth;
                const car_smoke::GroundDust gd = car_smoke::ground_dust(4, true);
                car_smoke::DustOut du = car_smoke::dust_step(in, glm::clamp(std::max(env_->wet, env_->rain * 1.5f), 0.0f, 1.0f), gd.loose);
                du.mass *= 1.7f; du.rate *= 1.7f;      // (the front wheel's too)
                if (du.mass <= 0.01f) continue;
                const glm::vec3 out = axle * (c->wheel_pos[w].x < 0.0f ? -1.0f : 1.0f);
                glm::vec3 dpos, dvel;
                car_smoke::dust_throw(fwd, up, out, vel, in.wheel_speed, c->wheel_radius, g, du.roll, du.slide, dpos, dvel);
                if (dust_sprites_only() || !smokevol::feed_dust(c, dpos, g + up * c->wheel_radius, smokevol::spin_axis(fwd, up), c->wheel_radius, vel, dvel, du.mass, gd.color))
                    dust_particles(F.dust_acc[w], du, dpos, dvel, gd.color, g.y - 0.05f, dt);
                else { g_srcs.back().q.half_width = std::max(0.5f * c->wheel_width, 0.08f); g_srcs.back().q.spin = in.wheel_speed / std::max(c->wheel_radius, 0.1f); }
                static uint64_t said = 0;
                if (log_on && frame_number_ > said + 60) { said = frame_number_; log::infof("[smoke] an NPC car (%s) on dirt at %.0f km/h, %.0f m from the eye: dust %.2f%s", c->dir.c_str(), double(speed * 3.6f), double(de), double(du.mass), lock ? " (locked)" : ""); }
            }
        }
        F.prev = p0; F.prev_speed = speed; F.has_prev = true;
        {   // (its body, for the smoke's grids: between the wheels, from the sills up - the wheels and their arches stay
            //  outside it, so the smoke rolls round the tyres and up the car's flanks)
            Seen sn;
            sn.car = c; sn.p0 = p0; sn.up = up; sn.d_eye = de;
            sn.half_len = std::max(std::abs(0.5f * (c->tail[0].z + c->tail[1].z)), 1.2f);
            float track = 0.75f;
            for (int w = 0; w < 4; ++w) track = std::max(track, std::abs(c->wheel_pos[w].x));
            // (2026-12-08, "smoke ... should never be inside cars": up to the ROOF - the top of its collision boxes -, not to
            //  1.25 m: smoke went through the cabin over the doors' sills and was drawn behind the windows)
            float top = 1.25f;
            for (const auto& bx : c->boxes) top = std::max(top, bx.center.y + bx.half_extents.y);
            top = std::min(top, 4.0f);
            sn.box.c = p0 + up * (0.5f * (0.35f + top)); sn.box.x = glm::normalize(glm::vec3(B[0])); sn.box.z = fwd;
            // (eighth round: as wide as the body from the arches up - smoke inside the panels was hidden and the body showed
            //  through the cloud in patches -, between the wheels in its lowest part: engine/smoke_volume.h Box)
            sn.box.inner = std::max(track - 0.5f * c->wheel_width - 0.12f, 0.4f);
            sn.box.half = glm::vec3(std::max(track + 0.5f * c->wheel_width + 0.03f, sn.box.inner), 0.5f * (top - 0.35f), sn.half_len);
            sn.box.vel = vel;
            // (its turning: a car going round in a doughnut stirs the air - and the smoke - round with it)
            if (F.has_prev && glm::dot(F.prev_fwd, F.prev_fwd) > 0.5f) F.spin += (smokevol::yaw_rate(F.prev_fwd, fwd, dt) - F.spin) * std::min(1.0f, dt * 12.0f);
            F.prev_fwd = fwd;
            sn.box.spin = std::clamp(F.spin, -6.0f, 6.0f);
            g_seen.push_back(sn);
        }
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
                    lamps.push_back({ glm::distance(lp, eye), glm::vec4(lp, brake ? 4.5f : 3.0f), glm::vec4(glm::vec3(1.0f, 0.05f, 0.03f) * ((brake ? 1.6f : 0.4f) * lamp_k), 0.0f), back });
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
            log::infof("[smoke] %s: tyre heat %.1f %.1f %.1f %.1f (smokes from %.1f), smoking %.2f, mass %.2f; exhaust shimmer %.2f, load %.2f, %.0f km/h; %u particles in the last second; %zu vortons; wheel loads %.2f %.2f %.2f %.2f",
                       c->dir.c_str(), double(F.tyre[0].heat), double(F.tyre[1].heat), double(F.tyre[2].heat), double(F.tyre[3].heat), double(car_smoke::kSmokePoint),
                       double(F.smoke_now), double(F.mass_now), double(F.shimmer), double(in.load), double(speed * 3.6f), F.emitted, g_vortons.size(), double(F.load[0]), double(F.load[1]), double(F.load[2]), double(F.load[3]));
            F.emitted = 0; F.mass_now = 0.0f;
        }
    };
    // ---- A DAMAGED ENGINE SMOKES (2026-12-04; it was jeep_after_sim's billboards - those stay only where the GPU particles are off):
    //      below 75 % of its health, from under the bonnet, into the smoke volume as its own kind - hot, so it climbs; pale grey
    //      at first, black when the engine is nearly gone (engine/car_smoke.h engine_smoke) -; GPU particles where the volume
    //      does not reach or is off. For every car within 250 m of the eye: a crashed car left standing goes on smoking.
    if (cdmg_ && gpup::on())
        for (JeepState* c : jeep_all_) {
            if (!c || !c->posed) continue;
            // VIBE_TEST_ENGINE_SMOKE=<health 0..1>[,<frame>:<health>...]: the driven car's engine smokes as at that health (0.6 pale, 0.3 grey, 0.05 a black column); from each <frame> on the next health (1 = none: the dust alone)
            static const char* force_s = std::getenv("VIBE_TEST_ENGINE_SMOKE");
            float force = force_s ? float(std::atof(force_s)) : -1.0f;
            for (const char* s = force_s ? std::strchr(force_s, ',') : nullptr; s; s = std::strchr(s + 1, ',')) {
                int fr = 0; float hv = 0.0f;
                if (std::sscanf(s + 1, "%d:%f", &fr, &hv) == 2 && frame_number_ >= uint64_t(std::max(fr, 0))) force = hv;
            }
            auto it = cdmg_->cars.find(c);
            CarDamageState::Car* Cp = it != cdmg_->cars.end() ? it->second.get() : (force >= 0.0f && c == jeep_ ? cdmg_->car(*c, true) : nullptr);
            if (!Cp) continue;
            const glm::mat4& B = c->st.body;
            if (glm::distance(glm::vec3(B[3]), eye) > 250.0f) continue;
            const float health = force >= 0.0f && c == jeep_ ? force : car_engine_health(*c);
            car_smoke::EngineSmoke es = car_smoke::engine_smoke(health);
            float fire_rk = 1.0f;      // (an engine fire's smoke: thick and black, wider - car_crashfx.cpp car_fire_smoke)
            car_fire_smoke(*c, es.mass, es.soot, es.heat, es.rise, es.rate, es.bright, fire_rk);
            if (es.mass <= 0.0f) continue;
            CarDamageState::Car& C = *Cp;
            const glm::vec3 lo = C.model ? C.model->shape.lo : glm::vec3(-0.9f, 0.2f, -2.2f);
            const glm::vec3 hi = C.model ? C.model->shape.hi : glm::vec3(0.9f, 1.4f, 2.2f);
            const float by = C.model && C.model->shape.bonnet_y > 0.0f ? C.model->shape.bonnet_y : lo.y + 0.55f * (hi.y - lo.y);
            const glm::vec3 up = glm::normalize(glm::vec3(B[1])), side = glm::normalize(glm::vec3(B[0]));
            const glm::vec3 at(B * glm::vec4(0.0f, by + 0.03f, lo.z + 0.25f * (hi.z - lo.z), 1.0f));        // (the front is -z: over the engine, behind the grille)
            const glm::vec3 vel = c->st.velocity;
            const glm::vec4 field = smokevol::field_corner();
            const bool held = quality > 0 && vol_on && g_srcs.size() < size_t(smokevol::kMaxSources) && (field.w < 0.5f || smokevol::in_field(at, field));
            if (held) {
                g_smoke_t = 0.0f;
                smokevol::Source q;
                q.kind = smokevol::KEngine; q.soot = es.soot;
                q.centre = at; q.radius = glm::clamp(0.22f * (hi.x - lo.x), 0.30f, 0.55f) * fire_rk;
                q.axle = side; q.half_width = 0.35f * (hi.x - lo.x);
                q.car_vel = vel; q.spin = 0.0f;
                q.patch = at; q.smoke = es.mass;
                // (out of the gaps round the bonnet, up; on a moving car it is left behind and streams back over the roof)
                q.throw_vel = vel * 0.3f + up * (2.0f * es.rise); q.heat = es.heat;
                g_srcs.push_back({ c, q });
                const size_t eng_i = g_srcs.size() - 1;
                // THE FIRE'S FLAMES IN THE SAME FLUID (2026-12-07; the owner: "can fire be the same particle simulation as our advanced
                // smoke?"): burning gas (smokevol::KFlame) out of the bonnet's gaps - a bay with its bonnet gone burns open, bigger - and,
                // a total wreck, out of the cabin. It burns out into the soot above it within a fraction of a second, and its heat lifts
                // the column (engine/smoke_volume.h FlameTune). car_crashfx.cpp then draws no flame sprites for this car (flame_vol_frame);
                // its light, the shimmer and the embers stay.
                static const bool fire_sprites = std::getenv("VIBE_FIRE_SPRITES") != nullptr;      // VIBE_FIRE_SPRITES=1: a burning car's flames as sprites again (car_crashfx.cpp), not burning gas in the smoke volume (before 2026-12-07)
                if (cdmg_ && !fire_sprites && Cp->st.fire != crashfx::kNoFire) {
                    const crashfx::FireLook fl = crashfx::fire_look(Cp->st.fire_age, Cp->st.fire_total);
                    const bool bonnet_gone = (Cp->st.lost & (1u << car_damage::kBonnet)) != 0;
                    const float len = hi.z - lo.z, wid = hi.x - lo.x;
                    auto flame = [&](glm::vec3 lc, float r, float mass, float rise) {
                        if (g_srcs.size() >= size_t(smokevol::kMaxSources) || mass <= 0.0f) return;
                        smokevol::Source f;
                        f.kind = smokevol::KFlame; f.soot = 0.0f;
                        f.centre = glm::vec3(B * glm::vec4(lc, 1.0f)); f.radius = r;
                        f.axle = side; f.half_width = 0.5f * r;
                        f.car_vel = vel; f.patch = f.centre; f.smoke = mass;
                        f.throw_vel = vel * 0.2f + up * rise; f.heat = 3.0f;
                        g_srcs.push_back({ c, f });
                        Cp->flame_vol_frame = frame_number_;
                    };
                    if (fl.flame > 0.01f) {
                        if (bonnet_gone) flame(glm::vec3(0.0f, by - 0.05f, lo.z + 0.17f * len), glm::clamp(0.22f * wid, 0.30f, 0.50f), 0.9f * fl.flame, 1.4f + 1.4f * fl.flame);
                        else {
                            flame(glm::vec3(0.0f, by + 0.02f, lo.z + 0.30f * len), 0.30f, 0.55f * fl.flame, 1.2f + 1.4f * fl.flame);      // (the bonnet's back edge, at the windscreen)
                            flame(glm::vec3(0.0f, by - 0.05f, lo.z + 0.05f * len), 0.30f, 0.35f * fl.flame, 1.0f + 1.0f * fl.flame);      // (the grille)
                        }
                    }
                    // (the flames' own smoke is the soot they burn into: the engine's black lump is then a third of what it was, or
                    //  it wrapped the flames in an opaque ball)
                    if (fl.flame > 0.01f || fl.cabin > 0.01f) g_srcs[eng_i].q.smoke *= 0.35f;
                    if (fl.cabin > 0.01f) flame(glm::vec3(0.0f, lo.y + 0.55f * (hi.y - lo.y), lo.z + 0.55f * len), glm::clamp(0.3f * wid, 0.45f, 0.70f), 1.2f * fl.cabin, 2.2f);
                }
            } else if (const uint32_t n = gpup::take_rate(C.smoke_acc, es.rate, dt)) {
                const float k = glm::smoothstep(car_smoke::kEngineSmokes, 0.08f, health);
                gpup::Burst b; b.kind = gpup::Smoke; b.count = n; b.hot = true;
                b.pos = at; b.pos_jit = glm::abs(side) * (0.25f * (hi.x - lo.x)) + glm::vec3(0.05f);
                b.vel = vel * 0.3f + up * es.rise; b.vel_jit = 0.25f;
                b.size = 0.22f + 0.35f * k; b.size_jit = 0.3f;
                b.life = 2.2f + 2.5f * k; b.life_jit = 0.3f;
                b.color = glm::vec3(es.bright); b.opacity = 0.35f + 0.25f * k;
                b.floor_y = glm::vec3(B[3]).y - 0.1f;
                gpup::emit(b);
            }
        }
    for (JeepState* c : jeep_all_) one(c, false);
    for (const NpcCar& nc : npc_cars_)
        if (nc.agent >= 0 && !nc.still && std::find(jeep_all_.begin(), jeep_all_.end(), nc.car) == jeep_all_.end()) one(nc.car, true);

    // (cars not looked at for a while: forgotten)
    if (frame_number_ % 600 == 0)
        for (auto it = g_fx.begin(); it != g_fx.end();) it = it->second.seen + 600 < frame_number_ ? g_fx.erase(it) : std::next(it);

    // ---- THE SMOKE VOLUME: which car the finest grid serves, where the three grids lie (over the smoke, not on the
    //      car: smokevol::place_cascade), the ground and the cars' bodies in them, every wheel that smoked since the
    //      last time, the small lamps
    {
        smokevol::Inputs& sv = smokevol::inputs();
        sv.volume = quality > 0 && vol_on;
        const float keep = sv.volume ? smokevol::clear_after(glm::length(smokevol::test_wind(wind_vel_))) : 10.0f;       // (the volume's smoke hangs on until diluted away)
        // the car the finest grid serves: kept while it smokes; when it has not for a second and a half and another
        // car does, the driven car if it is one of those, else the one nearest the eye
        g_prim_t += dt;
        for (const Src& q : g_srcs) if (q.car == g_air_car) g_prim_t = 0.0f;
        if (!g_srcs.empty() && (!g_air_car || g_prim_t > 1.5f)) {
            const void* best = nullptr; float bd = 1.0e9f;
            for (const Src& q : g_srcs) { const float d = q.car == jeep_ ? -1.0f : glm::distance(q.q.patch, eye); if (d < bd) { bd = d; best = q.car; } }
            if (best != g_air_car) { g_air_car = best; g_air_have_want = false; g_air_have_p0 = false; }
            g_prim_t = 0.0f;
        }
        {   // (the dust's colour: its ground's - the served car's dust, else any - followed over a second)
            glm::vec3 cs(0.0f); float nd = 0.0f;
            for (const Src& q : g_srcs) if (q.q.kind == smokevol::KDust) { const float k = q.car == g_air_car ? 10.0f : 1.0f; cs += q.col * k; nd += k; }
            if (nd > 0.0f) g_dust_col = glm::dot(g_dust_col, g_dust_col) > 0.0f ? g_dust_col + (cs / nd - g_dust_col) * (1.0f - std::exp(-dt)) : cs / nd;
            sv.dust_col = g_dust_col;
        }
        sv.src.clear();
        // (that car's wheels first - they are the solid, turning ones in the finest grid -, its engine's smoke after them)
        for (const Src& q : g_srcs) if (q.car == g_air_car && q.q.kind != smokevol::KEngine && q.q.kind != smokevol::KFlame) sv.src.push_back(q.q);
        for (const Src& q : g_srcs) if (q.car == g_air_car && (q.q.kind == smokevol::KEngine || q.q.kind == smokevol::KFlame)) sv.src.push_back(q.q);
        sv.wheels = int(sv.src.size());
        for (const Src& q : g_srcs) if (q.car != g_air_car && sv.src.size() < size_t(smokevol::kMaxSources)) sv.src.push_back(q.q);
        g_srcs.clear();
        const Seen* c = nullptr;
        for (const Seen& sn : g_seen) if (sn.car == g_air_car) c = &sn;
        if (c) { g_air_p0 = c->p0; g_air_half_len = c->half_len; g_air_have_p0 = true; }
        else if (!g_air_have_p0 && sv.wheels > 0) { g_air_p0 = sv.src[0].centre; g_air_half_len = 2.0f; g_air_have_p0 = true; }
        sv.on = g_air_have_p0 && g_smoke_t < keep && quality > 0;
        sv.lamps.clear();
        for (size_t i = 0; i < lamps.size() && sv.lamps.size() < size_t(smokevol::kMaxLamps); ++i)
            sv.lamps.push_back({ glm::vec3(lamps[i].a), lamps[i].a.w, glm::vec3(lamps[i].b), lamps[i].dir });
        sv.boxes.clear();
        if (sv.on) {
            const glm::vec3 p0 = g_air_p0;
            const float half_len = g_air_half_len;
            const glm::vec3 wind_t = smokevol::test_wind(wind_vel_), wind_h(wind_t.x, 0.0f, wind_t.z);
            const bool anchored = sv.wheels > 0 || g_prim_t < 1.0f;      // (that car is smoking: the finer grids hold on to it)
            if (sv.wheels > 0) {
                // where this smoke will be in a second or so: off the patches, thrown and blown
                const glm::vec3 up = c ? c->up : glm::vec3(0.0f, 1.0f, 0.0f);
                glm::vec3 at(0.0f), thr(0.0f);
                float lowest = 1.0e9f;
                for (int i = 0; i < sv.wheels; ++i) { const smokevol::Source& q = sv.src[size_t(i)]; at += q.patch; thr += q.throw_vel; if (q.kind != smokevol::KEngine) lowest = std::min(lowest, glm::dot(up, q.patch)); }
                at /= float(sv.wheels); thr /= float(sv.wheels);
                if (lowest > 1.0e8f) lowest = glm::dot(up, p0) + 0.03f;        // (only its engine smokes: the road is under the car's origin, at its wheels' feet)
                glm::vec3 drift = wind_h * (smokevol::kWindShareMid * 2.5f) + glm::vec3(thr.x, 0.0f, thr.z) * 0.5f;
                if (const float dl = glm::length(drift); dl > 3.5f) drift *= 3.5f / dl;
                const glm::vec3 target = at + drift;
                if (!g_air_have_want) { g_air_want = target; g_air_have_want = true; }
                else g_air_want += (target - g_air_want) * (1.0f - std::exp(-dt / 1.2f));
                // (the road there: the car's own plane while it stands near upright, else level)
                g_air_floor_n = up.y > 0.94f ? up : glm::vec3(0.0f, 1.0f, 0.0f);
                g_air_floor_d = up.y > 0.94f ? lowest - 0.06f : p0.y;
                g_air_floor_y = p0.y;
                g_air_plane_at = p0;
            } else if (g_air_have_want) g_air_want += wind_h * (smokevol::kWindShareMid * 0.6f * dt);      // (it follows the smoke downwind, slower than the wind: the old smoke counts too)
            else { g_air_want = p0; g_air_have_want = true; g_air_floor_n = glm::vec3(0.0f, 1.0f, 0.0f); g_air_floor_d = g_air_floor_y = p0.y; g_air_plane_at = p0; }
            // THE CLOUD GRID lies over the cloud: where the smoke is, pushed downwind by what the wind carries it in
            // some seconds (no more than 14 m), followed slowly. THE FIELD follows that more slowly still, and is
            // only pulled along when the cloud grid comes near one of its sides (smokevol::place_cascade): a car that
            // has stopped smoking and drives off leaves all three where the smoke is - it hangs there as it was.
            glm::vec3 push = wind_h * (smokevol::kWindShareMid * 7.0f);
            if (const float pl = glm::length(push); pl > 14.0f) push *= 14.0f / pl;
            const glm::vec3 target2 = g_air_want + push;
            if (!g_air_have_want2) { g_air_want2 = target2; g_air_have_want2 = true; }
            else g_air_want2 += (target2 - g_air_want2) * (1.0f - std::exp(-dt / 3.0f));
            if (!g_air_have_want3) { g_air_want3 = g_air_want2 + push; g_air_have_want3 = true; }
            else g_air_want3 += (g_air_want2 + push - g_air_want3) * (1.0f - std::exp(-dt / 12.0f));
            const smokevol::Cascade cs = smokevol::place_cascade(g_air_want, g_air_want2, g_air_want3, p0, half_len + 0.4f, anchored);
            g_air_want = cs.focus[0]; g_air_want2 = cs.focus[1]; g_air_want3 = cs.focus[2];
            sv.focus = cs.focus[0]; sv.focus_outer = cs.focus[1]; sv.focus_field = cs.focus[2];
            sv.car = g_air_plane_at;
            // THE GROUND under them, as it is drawn from close by: a road's own surface (its crown and cross fall),
            // else the ground with its close relief; where people stand on something built (a pad), that; and what
            // stands on it up to 3 m high (a wall, a parked lorry's bed: the physics' static world, looked at from
            // above) - the smoke flows round it. Asked for once a lattice point, 48 a frame at most for the cloud grid
            // (those round the car first), 24 for the field (engine/smoke_volume.h FloorMap).
            if (sv.volume) {
                const bool home = globe::current().home;
                const float wl = rt_.water_level;
                static const bool no_walls = std::getenv("VIBE_SMOKE_NO_WALLS") != nullptr;      // VIBE_SMOKE_NO_WALLS=1: the smoke's ground is the land alone, nothing that stands on it
                auto ground_at = [&](float x, float z) {
                    float y = people_ground(x, z);
                    if (home) {
                        if (float rd = 0.0f, rh = 0.0f, rs = 0.0f; highway::nearest(x, z, 8.0f, rd, rh, rs) && rd < 5.6f) y = std::max(y, rh - highway::cross_fall(rd));
                        else { const float gh = world_ground_height(x, z, wl, 9); y = std::max(y, gh + std::max(0.0f, raymarch_ground_relief(x, z, gh, wl))); }
                    }
                    if (physics_ && !no_walls) {
                        const auto r = physics_->raycast_static(glm::vec3(x, y + 3.0f, z), glm::vec3(0.0f, -1.0f, 0.0f), 2.7f);
                        if (r.hit && r.distance > 0.02f) y = std::max(y, r.position.y);
                    }
                    return y;
                };
                const glm::ivec2 first = smokevol::floor_first(smokevol::origin_cell_outer(sv.focus_outer, g_air_floor_y));
                g_floor_missing = sv.floor.fill(first.x, first.y, glm::vec2(g_air_plane_at.x, g_air_plane_at.z), 48, ground_at);
                const glm::ivec2 first3 = smokevol::floor_first_field(smokevol::origin_cell_field(sv.focus_field, g_air_floor_y));
                sv.floor_field.fill(first3.x, first3.y, glm::vec2(g_air_plane_at.x, g_air_plane_at.z), 24, ground_at);
            }
            sv.floor_y = g_air_floor_y; sv.floor_n = g_air_floor_n; sv.floor_d = g_air_floor_d;
            // the cars' bodies in the grids: that car's first, then those nearest the cloud grid's middle (32 m)
            if (c) sv.boxes.push_back(c->box);
            std::sort(g_seen.begin(), g_seen.end(), [&](const Seen& a, const Seen& b) { return glm::distance(a.p0, sv.focus_outer) < glm::distance(b.p0, sv.focus_outer); });
            for (const Seen& sn : g_seen)
                if (sn.car != g_air_car && sv.boxes.size() < size_t(smokevol::kMaxBoxes) && glm::distance(sn.p0, sv.focus_outer) < 32.0f) sv.boxes.push_back(sn.box);
        } else if (g_smoke_t >= keep) { g_air_car = nullptr; g_air_have_want = false; g_air_have_want2 = false; g_air_have_want3 = false; g_air_have_p0 = false; }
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

namespace vibe::smokevol {
bool feed_dust(const void* key, glm::vec3 patch, glm::vec3 centre, glm::vec3 axle, float radius, glm::vec3 car_vel, glm::vec3 throw_vel, float mass, glm::vec3 color) {
    if (!g_feed_ok || dust_sprites_only() || mass <= 0.01f || g_srcs.size() >= size_t(kMaxSources)) return false;
    const glm::vec4 field = field_corner();
    if (field.w > 0.5f && !in_field(patch, field)) return false;      // (the field is live elsewhere: beyond its reach)
    g_smoke_t = 0.0f;
    Source q;
    q.kind = KDust;
    q.centre = centre; q.radius = radius; q.axle = axle; q.half_width = 0.12f;
    q.car_vel = car_vel; q.spin = glm::length(car_vel) / std::max(radius, 0.1f);
    q.patch = patch; q.smoke = mass; q.throw_vel = throw_vel; q.heat = 0.0f;
    g_srcs.push_back({ key, q, color });
    return true;
}
}  // namespace vibe::smokevol

namespace vibe {
float VulkanEngine::car_boost_view() const { return jeep_ && jeep_->driving && !car_smoke_old() ? glm::clamp(jeep_->boost_k, 0.0f, 1.0f) : 0.0f; }
}  // namespace vibe
