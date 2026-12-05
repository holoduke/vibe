// THE FLOWN AIRCRAFT'S SYSTEMS AND WEAPONS, AND THE ANTI-AIRCRAFT FIRE AT IT (2026-12-04; the owner: "make
// sure we can retract gear in airplane. also mapping for controller", "how can I activate after burner on
// airplane. doesn't seem to work", "make shooting and dropping bombs on the airplane possible. big bombs
// without parachute that create craters", "make anti aircraft shooting player airplane. when missile is
// fired show warning. red flash and a sound", "make possible to throw flares from airplane").
// The numbers are engine/air_weapons.h's (tested); the flight model's gear, flaps and belly landing are
// engine/flight_model.h's; pilot.cpp calls in here (air_input, air_airframe, air_after_fly, air_hud) and
// so do aa.cpp (air_tick, the AA's targets, its rounds and missiles at a players' aircraft), fx.cpp (air_fx)
// and multiplayer.cpp (air_net_event).
//
//   THE CONTROLS     keyboard and mouse                 controller
//     throttle       W / S                              left stick up / down
//     rudder         A / D                              left stick left / right
//     pitch, roll    the mouse (a stick that springs)   right stick
//     afterburner    Shift (held: full throttle + AB)    left stick pressed (on until pressed again or the
//                                                       throttle is pulled back)
//     gun            left mouse (held)                  RT (held)
//     bomb           right mouse or B                   LT
//     flares         X or Ctrl                          B
//     gear           R                                  X
//     flaps          F (up, take-off, landing, up)      D-pad up / down
//     brakes         Space                              A
//     lights         L                                  D-pad left
//     view           C / middle mouse                   Back
//     get out        E (stopped on the ground)          Y
//   (the controller's buttons are those of walking and driving: RT fires, LT aims - here it drops -, X
//    reloads - here the gear -, B crouches - here the flares -, A jumps - here the brakes.)
//
//   THE GUN          kGunRps rounds a second from the nose, with the aircraft's own velocity; every round a
//                    tracer. A round stops on what a bolt stops on (the physics: buildings, terrain), a car
//                    (car_shot_apply), somebody (npc_bolt_hits / mp_bolt_hits - the shooter's machine
//                    decides and tells), the ground, the water; it damages the AA vehicles, the patrol
//                    aircraft and another player's aircraft (told to its owner).
//   BOMBS            free fall (no parachute) with the aircraft's velocity; fx.cpp's bombs_ draws and
//                    explodes them (size kBombSize: a crater ~9.6 m across, dug even when the eye is far);
//                    the machine that dropped it throws people (npc_blast), wrecks AA vehicles and tells
//                    other players' aircraft.
//   FLARES           kFlaresPerPress a press into aa.cpp's flares_ (drawn by fx.cpp), with a smoke trail here.
//   THE AA           aa.cpp's guns and launchers, and five more by the airfield and the launch site (placed
//                    here once), fire at a players' aircraft that is a TARGET: it fired or bombed within
//                    kHostileAfterShots s, or flew into restricted air (low over the castle or the launch
//                    site; 30 s after it leaves). A launcher's missile at it is guided here (proportional
//                    navigation, an infrared seeker with a gimbal limit, the flares' odds - air_weapons.h);
//                    the machine that flies the aircraft decides hits and decoys and tells the others.
//   WARNINGS         a launcher locking on: amber LOCK and a beeping tone; a missile in the air at it: red
//                    MISSILE, a red flash at the screen's edges and a warbling tone, an arrow to the missile.
//   DAMAGE           hp 100: AA rounds, missiles' blasts, another player's gun, a belly landing; less power
//                    and control, smoke, fire; at 0 it goes down (pilot_fly's crash).
//   THE NETWORK      net::Event::Air (net_state.h): what | plane << 8 | id << 16.
//
// Hooks: VIBE_TEST_AIR=<frame>:<what>[<n>],... with what g (the gun for n s), b (a bomb), f (flares), a (the
// afterburner for n s), u (the gear up), p (flaps a notch down), h (a target for the AA), m (a missile at it now),
// w (the camera held 75 m short of the last bomb's impact, looking at it) - for test runs with
// VIBE_TEST_PILOT; VIBE_AA_HUNT=1 every players' aircraft in the air is a target; VIBE_LOG_AIR=1 logs it all.
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/net/join_state.h"
#include "engine/air_weapons.h"
#include "engine/flight_model.h"
#include "engine/airfield.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/gpu_particles.h"
#include "engine/terrain.h"
#include "npc/npc.h"

#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>

namespace vibe {

namespace {
using namespace airw;
bool a_log() { static const bool b = std::getenv("VIBE_LOG_AIR") != nullptr; return b; }      // VIBE_LOG_AIR=1: the gun, bombs, flares, missiles, damage, the AA sites
bool aa_hunt() { static const bool b = std::getenv("VIBE_AA_HUNT") != nullptr; return b; }    // VIBE_AA_HUNT=1: every players' aircraft in the air is the AA's target
constexpr int kPlanes = 4;
enum AirEv : uint32_t { EvGun = 1, EvBomb, EvFlares, EvMslLaunch, EvMslEnd, EvMslDecoy, EvPlaneHit, EvPlaneHp, EvHostile, EvAaDown };
enum MslEnd : int { EndHit = 0, EndDecoyed = 1, EndLost = 2, EndGround = 3 };
constexpr uint32_t kMslMark = 0xFFFE0000u;       // a SamMissile's target_id: ours (the low 16 bits: its key)
constexpr float kAaHp = 45.0f;                   // an AA vehicle: 15 rounds of the gun, or a bomb within 18 m

struct PlaneSys {
    uint32_t flight = 0;                         // the flight these are of (a new aircraft on its stand: all new)
    float hp = 100.0f, hp_sent = 100.0f, hp_send_t = 0.0f, hit_flash = 0.0f, pending_dmg = 0.0f, pending_t = 0.0f;
    int   rounds = kGunAmmo, bombs = kBombs, flares = kFlares;
    float flaps = 0.0f, flaps_cmd = 0.0f;
    Burner burner;
    bool  firing = false; float gun_acc = 1.0f, muzzle_t = 0.0f, gun_net_t = 0.0f; int gun_net_n = 0;
    float remote_fire_t = 0.0f;
    float hostile_t = 0.0f, hostile_remote_t = 0.0f, hostile_send_t = 0.0f; bool hostile_was = false;
    bool  restricted = false, near_restricted = false;
    float bomb_cool = 0.0f, flare_cool = 0.0f;
    bool  prev_bomb = false, prev_flare = false, prev_flapkey = false, prev_l3 = false, prev_dup = false, prev_ddn = false, prev_dleft = false;
    bool  belly_hit = false; float scrape_snd = 0.0f, wreck_t = 0.0f;
    float smoke_acc = 0.0f; std::deque<glm::vec4> smoke;        // xyz, birth (the session's clock)
};
PlaneSys g_ps[kPlanes];
struct Round { glm::vec3 p{0.0f}, prev{0.0f}, v{0.0f}; float t = 0.0f; int plane = -1; bool mine = false, dead = false; };
std::vector<Round> g_rounds;
struct BombRec { glm::vec3 p{0.0f}, v{0.0f}; float t = 0.0f, tag = 0.0f; bool mine = false; int plane = 0; };
std::vector<BombRec> g_bombs;
int g_bomb_tag = 0;
struct Msl {
    Missile m; int plane = 0; bool mine = false, dead = false, lost = false;
    uint32_t flight = 0, from = 0, decoy = 0; uint16_t remote_key = 0;
    glm::vec3 decoy_at{0.0f}; bool decoy_pos = false;
    std::vector<uint32_t> rolled;
    float tgo = 1e9f, lost_t = 0.0f;
};
std::unordered_map<uint16_t, Msl> g_msl;
uint16_t g_msl_next = 1;
struct FlareRec { int plane = 0; float born = 0.0f, acc = 0.0f; std::deque<glm::vec4> trail; };
std::unordered_map<uint32_t, FlareRec> g_flares;
std::vector<float> g_aa_hp;
std::vector<uint8_t> g_aa_dead;
// (2026-12-05 review: an AA vehicle is known by WHERE it stands - its place in aa_ is no key: the castle's are placed
//  again when the chart comes back, a late joiner may place the sites after the host's word. Every one destroyed this
//  session is kept by its place and marked again whenever the list changes.)
std::vector<glm::vec3> g_aa_down_at;
size_t g_aa_down_marked = 0;
float g_join_hp[kPlanes] = { -1.0f, -1.0f, -1.0f, -1.0f };      // (a late joiner: an aircraft's damage as the host had it, given when it is seen)
template <class V> int aa_near(const V& aa, glm::vec3 p, float reach, int kind = -1) {
    int best = -1; float bd = reach;
    for (size_t i = 0; i < aa.size(); ++i) {
        if (kind >= 0 && aa[i].kind != kind) continue;
        const float d = glm::distance(glm::vec2(aa[i].pos.x, aa[i].pos.z), glm::vec2(p.x, p.z));
        if (d < bd) { bd = d; best = int(i); }
    }
    return best;
}
bool g_sites_done = false; size_t g_sites_from = 0, g_sites_n = 0;
double g_clock = 0.0;
uint32_t g_rng = 0x51A7E5u;
// the warning
bool g_lock = false, g_msl_up = false; float g_flash = 0.0f, g_msl_bearing = 0.0f, g_msl_dist = 0.0f;
uint32_t g_msl_seen_n = 0;
// sound
std::unique_ptr<CockpitTones> g_tones; uint32_t g_tones_snd = 0;
std::unique_ptr<CockpitTones> g_gun_syn[kPlanes]; uint32_t g_gun_snd[kPlanes] = {};
size_t tones_read(void* u, float* out, size_t n) { return static_cast<CockpitTones*>(u)->read(out, n); }
// test hook actions
struct TestAct { int frame; char what; float n; bool done; };
std::vector<TestAct> g_test;
float g_test_gun = 0.0f, g_test_ab = 0.0f;
bool g_test_msl = false;                         // (m: a missile at the aircraft now, from the launcher nearest 1.5 km off)
int g_tcam = 0; glm::vec3 g_tcam_eye(0.0f), g_tcam_at(0.0f), g_last_bomb_p(0.0f), g_last_bomb_v(0.0f);      // (w: the camera held where it is, on the last bomb's impact)

bool online(const net::Session* s) { return s && (s->role() == net::Role::Host || s->role() == net::Role::Client); }
uint32_t my_id(const net::Session* s) { return online(s) ? s->id() : 1u; }
template <class F> bool is_mine(const F& f, const net::Session* s) { return f.owner == 0 || f.owner == my_id(s); }
template <class F> PlaneSys& ps_of(const F& f) {
    PlaneSys& P = g_ps[std::clamp(f.plane, 0, kPlanes - 1)];
    if (P.flight != f.id) { P = PlaneSys{}; P.flight = f.id; }      // (a new aircraft: full tanks, racks, a whole hull)
    return P;
}
float rnd() { return frand(g_rng); }
glm::vec3 sphere_hit(glm::vec3 a, glm::vec3 b, glm::vec3 c, float r, bool& hit) {
    const glm::vec3 ab = b - a;
    const float l2 = glm::dot(ab, ab);
    const float t = l2 > 1e-8f ? std::clamp(glm::dot(c - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
    const glm::vec3 q = a + ab * t;
    hit = glm::distance(q, c) < r;
    return q;
}
}  // namespace

// ---------------------------------------------------------------------------------------------
// The network: one event for everything (what | plane << 8 | id << 16)
// ---------------------------------------------------------------------------------------------
#define AIR_SEND(W_, P_, I_, A, B, V) do { if (online(net_)) { net::Event e_{}; e_.kind = net::Event::Air; e_.from = net_->id(); \
    e_.to = uint32_t(W_) | (uint32_t((P_) & 0xFF) << 8) | (uint32_t((I_) & 0xFFFF) << 16); \
    const glm::vec3 a_ = (A), b_ = (B); for (int k_ = 0; k_ < 3; ++k_) { e_.a[k_] = a_[k_]; e_.b[k_] = b_[k_]; } e_.v = float(V); net_->send_event(e_); } } while (0)

// ---------------------------------------------------------------------------------------------
// The controls (pilot_tick, before it takes the inputs away from the walker)
// ---------------------------------------------------------------------------------------------
void VulkanEngine::air_input(InputFrame& in, SpacejetFlight& f, float dt) {
    PlaneSys& P = ps_of(f);
    GLFWwindow* w = window_ ? window_->handle() : nullptr;
    // the controller, read here for the buttons the walker's bindings do not have (the D-pad, the left stick pressed)
    GLFWgamepadstate st{};
    bool pad = false;
    if (input_.pad_enabled)
        for (int j = GLFW_JOYSTICK_1; j <= GLFW_JOYSTICK_LAST && !pad; ++j)
            if (glfwJoystickIsGamepad(j) && glfwGetGamepadState(j, &st)) pad = true;
    auto btn = [&](int b) { return pad && st.buttons[b] == GLFW_PRESS; };
    auto key = [&](int k) { return w && glfwGetKey(w, k) == GLFW_PRESS; };
    // VIBE_TEST_AIR=<frame>:<what>[<n>],... (header)
    {
        static bool init = false;
        if (!init) {
            init = true;
            for (const char* p = std::getenv("VIBE_TEST_AIR"); p && *p;) {      // VIBE_TEST_AIR=<frame>:<what>[<n>],...: g gun n s, b bomb, f flares, a afterburner n s, u gear up, p flaps notch, h AA target, m a missile at it, w camera on the bomb's impact (with VIBE_TEST_PILOT)
                TestAct t{}; char c = 0; float n = 0.0f;
                const int k = std::sscanf(p, "%d:%c%f", &t.frame, &c, &n);
                if (k >= 2) { t.what = c; t.n = k >= 3 ? n : 1.0f; g_test.push_back(t); }
                p = std::strchr(p, ','); if (p) ++p;
            }
        }
    }
    bool t_bomb = false, t_flare = false;
    for (TestAct& t : g_test) {
        if (t.done || int(frame_number_) < t.frame) continue;
        t.done = true;
        if (t.what == 'g') g_test_gun = t.n;
        else if (t.what == 'a') g_test_ab = t.n;
        else if (t.what == 'b') t_bomb = true;
        else if (t.what == 'f') t_flare = true;
        else if (t.what == 'u') pilot_gear_ = false;
        else if (t.what == 'p') P.flaps_cmd = flaps_notch(P.flaps_cmd, 1);
        else if (t.what == 'h') P.hostile_t = kHostileAfterShots;
        else if (t.what == 'm') g_test_msl = true;
        else if (t.what == 'w') g_tcam = 1;
        log::infof("[air] test: %c %.1f at frame %llu", t.what, double(t.n), (unsigned long long)frame_number_);
    }
    g_test_gun = std::max(0.0f, g_test_gun - dt);
    const bool t_ab = g_test_ab > 0.0f;
    g_test_ab = std::max(0.0f, g_test_ab - dt);
    const bool dead = P.hp <= 0.0f || f.fm.belly;
    // THE AFTERBURNER (air_weapons.h burner_step): Shift held, or the left stick pressed (a latch)
    const bool l3 = btn(GLFW_GAMEPAD_BUTTON_LEFT_THUMB);
    const float thr_in = (in.fwd ? 1.0f : 0.0f) - (in.back ? 1.0f : 0.0f) + in.move_y;
    float thr = pilot_throttle_;
    burner_step(P.burner, (in.sprint && !in.using_pad) || t_ab, l3 && !P.prev_l3, thr_in, thr);
    P.prev_l3 = l3;
    if (dead) P.burner = Burner{};
    pilot_throttle_ = thr;
    f.fc.throttle = thr;
    f.fc.afterburner = P.burner.lit;
    // FLAPS: F round the notches; the D-pad up / down a notch (F is the torch's on foot: not here)
    const bool fk = in.flashlight;
    if (fk && !P.prev_flapkey) P.flaps_cmd = flaps_notch(P.flaps_cmd, 0);
    P.prev_flapkey = fk;
    in_flashlight_ = false;
    const bool dup = btn(GLFW_GAMEPAD_BUTTON_DPAD_UP), ddn = btn(GLFW_GAMEPAD_BUTTON_DPAD_DOWN), dleft = btn(GLFW_GAMEPAD_BUTTON_DPAD_LEFT);
    if (dup && !P.prev_dup) P.flaps_cmd = flaps_notch(P.flaps_cmd, -1);
    if (ddn && !P.prev_ddn) P.flaps_cmd = flaps_notch(P.flaps_cmd, 1);
    if (dleft && !P.prev_dleft) pilot_lights_ = !pilot_lights_;      // (L on the keyboard: pilot.cpp)
    P.prev_dup = dup; P.prev_ddn = ddn; P.prev_dleft = dleft;
    P.flaps = flaps_step(P.flaps, P.flaps_cmd, glm::length(f.fm.vel), dt);
    // THE GUN: held
    P.firing = (in.fire_held || g_test_gun > 0.0f) && P.rounds > 0 && !dead;
    // A BOMB: the right mouse button, B, LT - one a press
    const bool bomb = in.alt_fire_held || key(GLFW_KEY_B) || t_bomb;
    P.bomb_cool = std::max(0.0f, P.bomb_cool - dt);
    P.flare_cool = std::max(0.0f, P.flare_cool - dt);
    const glm::vec3 right = glm::normalize(glm::cross(f.fwd, f.up));
    if (bomb && !P.prev_bomb && P.bombs > 0 && P.bomb_cool <= 0.0f && !f.fm.on_ground && !dead) {
        --P.bombs; P.bomb_cool = 0.35f;
        const glm::vec3 pos = f.fm.pos - f.up * 1.4f, vel = f.fm.vel - f.up * 2.5f;
        g_bomb_tag = g_bomb_tag % 190 + 1;
        Bomb b{}; b.pos = pos; b.prev_pos = pos; b.vel = vel; b.size = kBombSize + 0.001f * float(g_bomb_tag);
        bombs_.push_back(b);
        g_bombs.push_back({ pos, vel, 0.0f, b.size, true, f.plane });
        g_last_bomb_p = pos; g_last_bomb_v = vel;
        AIR_SEND(EvBomb, f.plane, g_bomb_tag, pos, vel, g_bomb_tag);
        P.hostile_t = kHostileAfterShots;
        if (g_tones) g_tones->clunks.fetch_add(1);
        if (a_log()) log::infof("[air] bomb away from aircraft %d at (%.0f, %.0f, %.0f), %.0f m/s; %d left", f.plane, pos.x, pos.y, pos.z, double(glm::length(vel)), P.bombs);
    }
    P.prev_bomb = bomb;
    // FLARES: X, Ctrl, B on the controller - kFlaresPerPress a press
    const bool flare = in.crawl || key(GLFW_KEY_X) || t_flare;
    if (flare && !P.prev_flare && P.flares > 0 && P.flare_cool <= 0.0f && !dead) {
        const int n = std::min(kFlaresPerPress, P.flares);
        P.flares -= n; P.flare_cool = 0.3f;
        const float L = 6.4f * spacejet_->base_scale * f.scale;
        const glm::vec3 base = f.fm.pos - f.fwd * (L * 0.55f) - f.up * 0.6f;
        for (int k = 0; k < n; ++k) {
            Flare fl{};
            const float side = (k & 1) ? 1.0f : -1.0f;
            fl.pos = base + right * (0.8f * side);
            fl.vel = f.fm.vel * 0.92f - f.up * (16.0f + 6.0f * rnd()) + right * (side * (9.0f + 6.0f * rnd()));
            fl.life = kFlareLife;
            fl.id = flare_next_id_++;
            flares_.push_back(fl);
            g_flares[fl.id] = FlareRec{ f.plane, float(g_clock), 0.0f, {} };
        }
        AIR_SEND(EvFlares, f.plane, 0, base, f.fm.vel, n);
        if (g_tones) g_tones->pops.fetch_add(1);
        if (a_log()) log::infof("[air] %d flares from aircraft %d; %d left", n, f.plane, P.flares);
    }
    P.prev_flare = flare;
}

// ---------------------------------------------------------------------------------------------
// Into the flight model's step, and out of it (pilot_fly)
// ---------------------------------------------------------------------------------------------
void VulkanEngine::air_airframe(SpacejetFlight& f, flight::Airframe& a) {
    PlaneSys& P = ps_of(f);
    f.fc.flaps = P.flaps;
    f.fc.gear_ext = 1.0f - std::clamp(f.gear_up, 0.0f, 1.0f);      // (the gear's travel: pilot_fly moves gear_up over 3 s)
    if (f.fm.belly) { f.fc.gear_ext = 0.0f; f.fc.gear_down = false; }
    const float ek = (P.hp <= 0.0f || f.fm.belly) ? 0.0f : engine_power(P.hp);
    a.thrust *= ek; a.thrust_ab *= ek;
    const float ck = control_power(P.hp);
    a.max_roll *= ck; a.max_pitch *= ck;
    a.cd0 += 0.012f * (1.0f - std::clamp(P.hp, 0.0f, 100.0f) / 100.0f);      // (holes, a panel off)
}

void VulkanEngine::air_after_fly(SpacejetFlight& f, float dt) {
    PlaneSys& P = ps_of(f);
    // ON ITS BELLY: the scrape (flight_model.h) - sparks and dust where it slides, the cost of it once, the sound
    if (f.fm.scrape > 0.5f && !f.fm.crashed) {
        if (!P.belly_hit) {
            P.belly_hit = true;
            const float d = belly_damage(f.fm.scrape);
            P.hp -= d; P.hit_flash = 0.6f;
            if (g_tones) g_tones->clunks.fetch_add(1);
            log::infof("[air] aircraft %d landed on its belly at %.0f m/s: %.0f damage, hp %.0f", f.plane, double(f.fm.scrape), double(d), double(P.hp));
            if (P.hp <= 0.0f) P.hp = 1.0f;          // (a belly landing alone does not blow it up: it is written off)
        }
        const glm::vec3 under = f.fm.pos - glm::vec3(0.0f, 0.5f, 0.0f);
        if (gpup::on()) {
            gpup::Burst s; s.kind = gpup::Spark; s.count = uint32_t(std::clamp(f.fm.scrape * 0.4f, 2.0f, 30.0f));
            s.pos = under; s.pos_jit = glm::vec3(1.2f, 0.1f, 1.2f);
            s.vel = -f.fm.vel * 0.4f + glm::vec3(0.0f, 2.5f, 0.0f); s.vel_jit = 4.0f;
            s.size = 0.012f; s.life = 0.7f; s.life_jit = 0.5f; s.color = glm::vec3(1.0f, 0.6f, 0.25f);
            s.floor_y = car_ground(under.x, under.z) - 0.02f;
            gpup::emit(s);
            gpup::Burst d = s; d.kind = gpup::Dust; d.count = 2; d.size = 0.6f; d.life = 3.0f; d.color = glm::vec3(0.45f, 0.40f, 0.33f); d.opacity = 0.6f; d.vel = glm::vec3(0.0f, 1.0f, 0.0f); d.vel_jit = 1.0f;
            gpup::emit(d);
        }
        if ((P.scrape_snd -= dt) <= 0.0f && world_sound_) { P.scrape_snd = 0.28f; world_sound_->play_at(ClipID::CarScrape, under, std::clamp(f.fm.scrape / 40.0f, 0.3f, 1.4f)); }
    }
    if (f.fm.belly) { f.gear_up = 1.0f; f.fc.gear_down = false; }
    // SHOT DOWN: the hull is gone - it is a crash where it is (pilot_fly does the rest)
    if (P.hp <= 0.0f && !f.fm.crashed) {
        f.fm.crashed = true; f.fm.impact = 0.0f;
        log::infof("[air] aircraft %d shot down at (%.0f, %.0f, %.0f)", f.plane, f.fm.pos.x, f.fm.pos.y, f.fm.pos.z);
    }
}

// ---------------------------------------------------------------------------------------------
// The AA's questions (aa.cpp)
// ---------------------------------------------------------------------------------------------
bool VulkanEngine::air_aa_target(const SpacejetFlight& f, bool missile) const {
    if (!f.flyable || f.dead || f.destroying || f.fm.on_ground || f.plane < 0 || f.plane >= kPlanes) return false;
    const PlaneSys& P = g_ps[f.plane];
    if (P.flight != f.id) return aa_hunt() && !missile;
    if (!(aa_hunt() || P.hostile_t > 0.0f || P.hostile_remote_t > 0.0f)) return false;
    if (missile) {
        if (!is_mine(f, net_)) return false;                  // (the machine that flies it launches at it, and tells)
        for (const auto& kv : g_msl) if (!kv.second.dead && kv.second.mine && kv.second.plane == f.plane) return false;      // (one at a time)
    }
    return true;
}

bool VulkanEngine::air_aa_off(const AaVehicle& v) const {
    const size_t i = size_t(&v - aa_.data());
    return i < g_aa_dead.size() && g_aa_dead[i] != 0;
}

bool VulkanEngine::air_round_hit(SpacejetFlight& f, glm::vec3 a, glm::vec3 b) {
    if (f.fm.on_ground) return false;
    bool hit = false;
    const glm::vec3 q = sphere_hit(a, b, f.pos, 3.0f, hit);
    if (!hit) return false;
    f.hit_flash_t = 0.1f;
    if (is_mine(f, net_)) {
        PlaneSys& P = ps_of(f);
        P.hp -= kAaRoundDamage; P.hit_flash = std::max(P.hit_flash, 0.25f);
        if (a_log()) log::infof("[air] an AA round hit aircraft %d: hp %.0f", f.plane, double(P.hp));
    }
    if (gpup::on()) {
        gpup::Burst s; s.kind = gpup::Spark; s.count = 8; s.pos = q; s.pos_jit = glm::vec3(0.3f);
        s.vel = f.fm.vel * 0.8f; s.vel_jit = 8.0f; s.size = 0.015f; s.life = 0.5f; s.color = glm::vec3(1.0f, 0.65f, 0.3f);
        gpup::emit(s);
    }
    return true;
}

// A launcher fired at a players' aircraft (on the machine that flies it - air_aa_target): ours from now on.
void VulkanEngine::air_sam_launched(SamMissile& s, const AaVehicle& v, int rail) {
    if (!spacejet_) return;
    const SpacejetFlight* tf = nullptr;
    for (const auto& f : spacejet_->flights) if (f.id == s.target_id && f.flyable) tf = &f;
    if (!tf) return;
    uint16_t key = g_msl_next++;
    while (key == 0 || g_msl.count(key)) key = g_msl_next++;
    Msl M; M.plane = tf->plane; M.mine = true; M.flight = tf->id;
    M.m.pos = s.pos; M.m.vel = s.dir * std::max(s.speed, 20.0f); M.m.t = 0.0f;
    g_msl[key] = M;
    s.target_id = kMslMark | key;
    const int site = int(&v - aa_.data());
    AIR_SEND(EvMslLaunch, tf->plane, key, s.pos, s.dir, site * 4 + rail);
    log::infof("[air] a missile from AA vehicle %d at aircraft %d, %.0f m off", site, tf->plane, double(glm::distance(s.pos, tf->pos)));
}

// A missile at a players' aircraft (tick_sam hands every one of ours here).
bool VulkanEngine::air_missile(SamMissile& s, float dt) {
    if ((s.target_id & 0xFFFF0000u) != kMslMark || s.target_id == 0xFFFFFFFFu) return false;
    auto prune = [&] {
        size_t keep = 0;
        while (keep < s.trail.size() && s.t - s.trail[keep].w > 8.0f) ++keep;
        if (keep) s.trail.erase(s.trail.begin(), s.trail.begin() + std::ptrdiff_t(keep));
    };
    prune();
    auto it = g_msl.find(uint16_t(s.target_id & 0xFFFFu));
    if (it == g_msl.end()) { s.dead = true; return true; }
    Msl& M = it->second;
    if (s.dead || M.dead) { s.dead = true; return true; }
    SpacejetFlight* tf = nullptr;
    for (auto& f : spacejet_->flights) if (f.flyable && !f.dead && f.plane == M.plane && f.id == M.flight) tf = &f;
    // what it steers at: the flare that drew it, or the aircraft while its seeker sees it
    glm::vec3 tp(0.0f), tv(0.0f); bool have = false;
    if (M.decoy) {
        for (const auto& fl : flares_) if (fl.id == M.decoy) { tp = fl.pos; tv = fl.vel; have = true; }
    } else if (M.decoy_pos) {
        tp = M.decoy_at; have = true;
    } else if (tf) {
        tp = M.mine ? tf->fm.pos : tf->pos; tv = tf->fm.vel;
        have = seeker_sees(M.m.pos, M.m.vel, tp);
    }
    // THE FLARES (the flying machine's): each of this aircraft's flares, bright and in the seeker's view, is one roll
    if (M.mine && tf && !M.decoy && have) {
        for (const auto& fl : flares_) {
            auto fr = g_flares.find(fl.id);
            if (fr == g_flares.end() || fr->second.plane != M.plane) continue;
            if (std::find(M.rolled.begin(), M.rolled.end(), fl.id) != M.rolled.end()) continue;
            const float age = float(g_clock) - fr->second.born;
            if (age < 0.15f || !seeker_sees(M.m.pos, M.m.vel, fl.pos)) continue;
            M.rolled.push_back(fl.id);
            const float tgo = time_to_go(M.m.pos, M.m.vel, tp, tv);
            const float aspect = glm::dot(-glm::normalize(tf->fm.fwd), glm::normalize(M.m.pos - tp + glm::vec3(1e-4f)));
            const float p = flare_decoy_odds(tgo, aspect, tf->fc.afterburner, age);
            const bool drawn = rnd() < p;
            if (a_log()) log::infof("[air] missile %u sees flare %u: time to go %.1f s, aspect %.2f, afterburner %d, age %.2f s -> odds %.2f: %s",
                                    unsigned(it->first), fl.id, double(tgo), double(aspect), int(tf->fc.afterburner), double(age), double(p), drawn ? "DRAWN OFF" : "not fooled");
            if (drawn) {
                M.decoy = fl.id; tp = fl.pos; tv = fl.vel;
                AIR_SEND(EvMslDecoy, M.plane, it->first, fl.pos, fl.vel, 0);
                break;
            }
        }
    }
    const glm::vec3 m0 = M.m.pos;
    missile_step(M.m, have, tp, tv, dt);
    s.pos = M.m.pos; s.dir = glm::normalize(M.m.vel); s.speed = glm::length(M.m.vel);
    s.trail_acc += dt;
    if (s.trail_acc >= 0.03f) { s.trail_acc = 0.0f; s.trail.push_back(glm::vec4(s.pos, s.t)); }
    M.tgo = have && !M.decoy && !M.decoy_pos ? time_to_go(M.m.pos, M.m.vel, tp, tv) : 1e9f;
    if (!have) M.lost_t += dt; else M.lost_t = 0.0f;
    auto end = [&](int kind, glm::vec3 at) {
        s.dead = true; M.dead = true;
        spawn_explosion(at, kind == EndGround ? 0.5f : 0.6f, kind == EndGround);
        if (M.mine) AIR_SEND(EvMslEnd, M.plane, it->first, at, glm::vec3(0.0f), kind);
    };
    const float gh = std::max(car_ground(M.m.pos.x, M.m.pos.z), rt_.water_level);
    if (M.mine) {
        if (have) {
            float at = 0.0f;
            const float miss = closest_approach(m0, M.m.pos, tp - tv * dt, tp, &at);
            if (miss < kMslFuse) {
                const glm::vec3 bp = glm::mix(m0, M.m.pos, at);
                if (M.decoy || M.decoy_pos || !tf) { end(EndDecoyed, bp); return true; }
                PlaneSys& P = ps_of(*tf);
                const float d = missile_damage(miss);
                P.hp -= d; P.hit_flash = 1.0f; tf->hit_flash_t = 0.2f;
                log::infof("[air] missile %u burst %.1f m from aircraft %d: %.0f damage, hp %.0f", unsigned(it->first), double(miss), M.plane, double(d), double(P.hp));
                end(EndHit, bp);
                return true;
            }
        }
        if (M.m.pos.y < gh) { end(EndGround, glm::vec3(M.m.pos.x, gh, M.m.pos.z)); return true; }
        if (M.m.t > kMslLife || M.lost_t > 2.5f) {
            if (a_log()) log::infof("[air] missile %u at aircraft %d %s", unsigned(it->first), M.plane, M.lost_t > 2.5f ? "lost it: self-destructs" : "burnt out: self-destructs");
            end(EndLost, M.m.pos); return true;
        }
    } else {
        // another machine's word decides; on its own only the ground or a long overstay ends it
        if (M.m.pos.y < gh) { end(EndGround, glm::vec3(M.m.pos.x, gh, M.m.pos.z)); return true; }
        if (M.m.t > kMslLife + 4.0f) { end(EndLost, M.m.pos); return true; }
    }
    return true;
}

// ---------------------------------------------------------------------------------------------
// Every frame (tick_aa, the simulation's step)
// ---------------------------------------------------------------------------------------------
void VulkanEngine::air_tick(float dt) {
    if (!spacejet_ || dt <= 0.0f) return;
    g_clock += double(dt);
    const uint32_t me = my_id(net_);
    // ---- THE AA SITES by the airfield and the launch site (once, when both are there) ----
    if (g_sites_done && (aa_.size() < g_sites_from + g_sites_n)) { g_sites_done = false; }      // (the castle's were placed again: ours too)
    if (!g_sites_done && globe::current().home && airfield_ && launch_site_placed_ && !aa_.empty()) {
        g_sites_done = true;
        g_sites_from = aa_.size();
        const float wl = rt_.water_level;
        auto clear = [&](float x, float z, float& y) {
            float lo = 1e9f, hi = -1e9f;
            for (int k = 0; k < 9; ++k) {
                const float a = float(k) * 0.785f, r = k == 8 ? 0.0f : 4.5f;
                const float h = car_ground(x + std::cos(a) * r, z + std::sin(a) * r);
                lo = std::min(lo, h); hi = std::max(hi, h);
            }
            if (hi - lo > 0.9f || lo < wl + 1.5f) return false;
            if (world_highway_distance(x, z) < 16.0f) return false;
            if (airfield::in_box(x, z) && airfield::paved_sd(x, z) < 22.0f) return false;
            for (const auto& b : world_.aabbs) if (x > b.min.x - 10.0f && x < b.max.x + 10.0f && z > b.min.z - 10.0f && z < b.max.z + 10.0f) return false;
            for (const auto& b : airfield_colliders()) if (x > b.min.x - 12.0f && x < b.max.x + 12.0f && z > b.min.z - 12.0f && z < b.max.z + 12.0f) return false;
            for (const auto& o : aa_) if (glm::distance(glm::vec2(o.pos.x, o.pos.z), glm::vec2(x, z)) < 40.0f) return false;
            y = 0.5f * (lo + hi);
            return true;
        };
        const glm::vec2 lp(launch_pad_.x, launch_pad_.z);
        const float rmid = 0.5f * (airfield::kRwyX0 + airfield::kRwyX1);
        struct Want { glm::vec2 p; int kind; };
        const Want wants[] = {
            { { airfield::kRwyX0 + 220.0f, airfield::kRwyZ + 150.0f }, 0 },      // the airfield: a gun at each end, a launcher north of the middle
            { { airfield::kRwyX1 - 220.0f, airfield::kRwyZ - 150.0f }, 0 },
            { { rmid, airfield::kRwyZ - 260.0f }, 1 },
            { lp + glm::vec2(380.0f, 120.0f), 0 },                               // the launch site: a gun either side, a launcher behind
            { lp + glm::vec2(-360.0f, 200.0f), 0 },
            { lp + glm::vec2(60.0f, -420.0f), 1 },
        };
        for (const Want& wn : wants) {
            bool placed = false;
            for (float r = 0.0f; r <= 330.0f && !placed; r += 12.0f)
                for (int k = 0; k < (r == 0.0f ? 1 : 16) && !placed; ++k) {
                    const float a = float(k) * 0.3927f;
                    const float x = wn.p.x + std::cos(a) * r, z = wn.p.y + std::sin(a) * r;
                    float y = 0.0f;
                    if (!clear(x, z, y)) continue;
                    AaVehicle v{};
                    v.kind = wn.kind; v.pos = glm::vec3(x, y, z);
                    v.body_yaw = frand_range(g_rng, 0.0f, 6.2831853f);
                    v.turret_yaw = frand_range(g_rng, -3.0f, 3.0f);
                    v.gun_pitch = wn.kind == 1 ? 0.12f : 0.3f;
                    v.cooldown = wn.kind == 1 ? frand_range(g_rng, 3.0f, 9.0f) : 0.0f;
                    v.radar_spin = frand_range(g_rng, 0.0f, 6.28f);
                    v.prev_turret_yaw = v.turret_yaw; v.prev_gun_pitch = v.gun_pitch; v.prev_radar_spin = v.radar_spin;
                    aa_.push_back(v);
                    placed = true;
                    log::infof("[air] AA %s placed at (%.0f, %.1f, %.0f)", wn.kind == 1 ? "missile launcher" : "gun vehicle", x, y, z);
                }
            if (!placed) log::warnf("[air] no clear ground for an AA vehicle near (%.0f, %.0f)", wn.p.x, wn.p.y);
        }
        g_sites_n = aa_.size() - g_sites_from;
    }
    if (g_aa_hp.size() != aa_.size()) { g_aa_hp.assign(aa_.size(), kAaHp); g_aa_dead.assign(aa_.size(), 0); g_aa_down_marked = 0; }
    for (; g_aa_down_marked < g_aa_down_at.size(); ++g_aa_down_marked) {      // (those destroyed before, by their place: quietly)
        const int i = aa_near(aa_, g_aa_down_at[g_aa_down_marked], 6.0f);
        if (i < 0 || g_aa_dead[size_t(i)]) continue;
        AaVehicle& v = aa_[size_t(i)];
        g_aa_dead[size_t(i)] = 1; g_aa_hp[size_t(i)] = 0.0f;
        v.rails = 0; v.lock_t = 0.0f; v.rounds_left = 0; v.gun_pitch = v.prev_gun_pitch = -0.04f;
    }
    auto aa_down = [&](size_t i, bool tell) {
        if (i >= aa_.size() || g_aa_dead[i]) return;
        g_aa_dead[i] = 1; g_aa_hp[i] = 0.0f;
        AaVehicle& v = aa_[i];
        g_aa_down_at.push_back(v.pos);
        v.rails = 0; v.lock_t = 0.0f; v.rounds_left = 0; v.gun_pitch = -0.04f; v.prev_gun_pitch = v.gun_pitch;
        spawn_explosion(v.pos + glm::vec3(0.0f, 1.2f, 0.0f), 1.1f, true);
        if (gpup::on()) gpup::add_fire(v.pos + glm::vec3(0.0f, 1.0f, 0.0f), 1.4f, 150.0f, v.pos.y);
        log::infof("[air] AA vehicle %zu destroyed at (%.0f, %.0f, %.0f)", i, v.pos.x, v.pos.y, v.pos.z);
        if (tell) AIR_SEND(EvAaDown, 0xFF, 0, v.pos, glm::vec3(0.0f), i);
    };
    auto aa_damage = [&](size_t i, float d) {
        if (i >= aa_.size() || g_aa_dead[i]) return;
        g_aa_hp[i] -= d;
        if (g_aa_hp[i] <= 0.0f) aa_down(i, true);
    };
    // ---- the restricted air ----
    Restricted zones[2];
    int nz = 0;
    if (globe::current().home) {
        zones[nz++] = Restricted{ 0.0f, 0.0f, 320.0f, 450.0f };                              // (the castle, low)
        if (launch_site_placed_) zones[nz++] = Restricted{ launch_pad_.x, launch_pad_.z, 650.0f, 1200.0f };      // (the launch site)
    }
    // ---- every players' aircraft ----
    const glm::vec3 eye = player_.eye_position();
    for (auto& f : spacejet_->flights) {
        if (!f.flyable || f.plane < 0 || f.plane >= kPlanes) continue;
        if (f.dead) continue;
        PlaneSys& P = ps_of(f);
        const bool mine = is_mine(f, net_);
        if (g_join_hp[f.plane] >= 0.0f) { P.hp = g_join_hp[f.plane]; P.hp_sent = P.hp; g_join_hp[f.plane] = -1.0f; }      // (joined late: air_join_apply)
        P.hit_flash = std::max(0.0f, P.hit_flash - dt);
        P.muzzle_t = std::max(0.0f, P.muzzle_t - dt);
        P.remote_fire_t = std::max(0.0f, P.remote_fire_t - dt);
        P.hostile_remote_t = std::max(0.0f, P.hostile_remote_t - dt);
        const float L = 6.4f * spacejet_->base_scale * f.scale;
        const glm::vec3 fpos = mine ? f.fm.pos : f.pos;
        if (mine) {
            P.hostile_t = std::max(0.0f, P.hostile_t - dt);
            const float agl = fpos.y - std::max(car_ground(fpos.x, fpos.z), rt_.water_level);
            P.restricted = f.pilot == 1 && !f.fm.on_ground && in_restricted(fpos, agl, zones, nz);
            P.near_restricted = f.pilot == 1 && !f.fm.on_ground && !P.restricted && in_restricted(fpos, agl, zones, nz, 1.35f);
            if (P.restricted) P.hostile_t = std::max(P.hostile_t, 30.0f);
            const bool hostile = P.hostile_t > 0.0f;
            P.hostile_send_t -= dt;
            const bool changed = hostile != P.hostile_was;
            if (changed || (hostile && P.hostile_send_t <= 0.0f)) {
                P.hostile_was = hostile; P.hostile_send_t = 4.0f;
                AIR_SEND(EvHostile, f.plane, 0, fpos, glm::vec3(0.0f), hostile ? P.hostile_t : 0.0f);
                if (a_log() && changed) log::infof("[air] aircraft %d is %s", f.plane, hostile ? "a target for the AA" : "no longer a target");
            }
            // damage told to the others (4 a second at most), and what our gun did to another's aircraft
            P.hp_send_t -= dt;
            if (std::abs(P.hp - P.hp_sent) > 0.5f && P.hp_send_t <= 0.0f) { P.hp_sent = P.hp; P.hp_send_t = 0.25f; AIR_SEND(EvPlaneHp, f.plane, 0, fpos, glm::vec3(0.0f), std::max(P.hp, 0.0f)); }
            // A BELLY-LANDED WRECK nobody sits in burns out and goes (made again on its stand)
            if (f.fm.belly && f.pilot == 0 && glm::length(f.fm.vel) < 0.5f) {
                if ((P.wreck_t += dt) > 25.0f) {
                    spawn_explosion(f.pos, 2.3f, true);
                    if (online(net_)) {
                        net::PlaneState s; s.plane = uint8_t(f.plane); s.flags = net::kPlaneCrashed;
                        for (int k = 0; k < 3; ++k) { s.p[k] = f.pos[k]; s.fwd[k] = f.fwd[k]; s.up[k] = f.up[k]; }
                        net_->send_plane(s);
                    }
                    f.dead = true;
                    pilot_respawn_t_[f.plane] = 20.0f;
                    log::infof("[air] the belly-landed aircraft %d burnt out", f.plane);
                    continue;
                }
            } else P.wreck_t = 0.0f;
            // THE GUN: kGunRps rounds a second from the nose
            if (P.firing && f.pilot == 1) {
                const glm::vec3 right = glm::normalize(glm::cross(f.fwd, f.up));
                const glm::vec3 muzzle = f.fm.pos + f.fwd * (L * 0.85f) + right * 0.55f + f.up * 0.15f;
                const glm::vec3 rv = f.fm.vel + f.fwd * kGunSpeed;
                P.gun_acc += dt * kGunRps;
                while (P.gun_acc >= 1.0f && P.rounds > 0) {
                    P.gun_acc -= 1.0f; --P.rounds;
                    Round r; r.mine = true; r.plane = f.plane;
                    // (a round fired earlier in this frame is further on: no clumps at a low frame rate)
                    const float age = P.gun_acc / kGunRps;
                    const float sx = (rnd() - 0.5f) * 0.003f, sy = (rnd() - 0.5f) * 0.003f;
                    r.v = rv + (right * sx + f.up * sy) * kGunSpeed;
                    r.p = muzzle + r.v * age; r.prev = muzzle;
                    g_rounds.push_back(r);
                    ++P.gun_net_n;
                }
                P.muzzle_t = 0.06f;
                P.hostile_t = kHostileAfterShots;
                P.gun_net_t -= dt;
                if (P.gun_net_t <= 0.0f && P.gun_net_n > 0) { P.gun_net_t = 0.1f; AIR_SEND(EvGun, f.plane, 0, muzzle, rv, P.gun_net_n); P.gun_net_n = 0; }
                static float threat_t = 0.0f;
                if ((threat_t -= dt) <= 0.0f && npc_) { threat_t = 0.3f; npc_->threat(npc::Threat{ muzzle, npc::crowd::kShotDb + 6.0f, npc::ThreatKind::Shot }); }
            } else { P.gun_acc = 1.0f; P.gun_net_t = 0.0f; }
            // another player's aircraft struck by our gun: told to its owner (10 a second)
            for (int k = 0; k < kPlanes; ++k) {
                PlaneSys& Q = g_ps[k];
                Q.pending_t -= dt;
                if (Q.pending_dmg > 0.0f && Q.pending_t <= 0.0f) { Q.pending_t = 0.1f; AIR_SEND(EvPlaneHit, k, 0, glm::vec3(0.0f), glm::vec3(0.0f), std::min(Q.pending_dmg, 100.0f)); Q.pending_dmg = 0.0f; }
            }
        }
        // ITS SMOKE: damaged, a trail from the tail (every aircraft: its hp is told)
        if (smoking(P.hp) && !f.fm.on_ground) {
            P.smoke_acc += dt;
            if (P.smoke_acc >= 0.05f) { P.smoke_acc = 0.0f; P.smoke.push_back(glm::vec4(f.pos - f.fwd * (L * 0.9f), float(g_clock))); }
        }
        while (!P.smoke.empty() && float(g_clock) - P.smoke.front().w > 5.0f) P.smoke.pop_front();
        (void)eye;
    }
    // ---- ROUNDS ----
    {
        const float wl = rt_.water_level;
        int impacts = 0;
        for (Round& r : g_rounds) {
            if (r.dead) continue;
            r.prev = r.p;
            round_step(r.p, r.v, dt);
            r.t += dt;
            if (r.t > kGunLife) { r.dead = true; continue; }
            const glm::vec3 seg = r.p - r.prev;
            const float len = glm::length(seg);
            if (len < 1e-4f) continue;
            const glm::vec3 dir = seg / len;
            float best = len; glm::vec3 n(0.0f, 1.0f, 0.0f); int what = 0;      // 1 solid, 2 ground, 3 water, 4 somebody, 5 car, 6 metal (a vehicle, an aircraft)
            if (physics_) { const auto rh = physics_->raycast_shot(r.prev, dir, len); if (rh.hit && rh.distance < best) { best = rh.distance; n = rh.normal; what = 1; } }
            {   // the ground (and the water) as the cars have it: past the physics' cells too
                const float g0 = car_ground(r.prev.x, r.prev.z), g1 = car_ground(r.p.x, r.p.z);
                const float s0 = r.prev.y - std::max(g0, wl), s1 = r.p.y - std::max(g1, wl);
                if (s1 < 0.0f && s0 >= 0.0f) {
                    const float k = s0 / std::max(s0 - s1, 1e-4f);
                    if (k * len < best) { best = k * len; what = std::max(g1, g0) < wl ? 3 : 2; n = glm::vec3(0.0f, 1.0f, 0.0f); }
                } else if (s1 < 0.0f && s0 < 0.0f && best == len) { best = 0.0f; what = g1 < wl ? 3 : 2; }
            }
            glm::vec3 end = r.prev + dir * best;
            // what only the shooter's machine decides: people, cars, the AA, other aircraft
            if (r.mine) {
                glm::vec3 h;
                if (npc_bolt_hits(r.prev, end, h)) { end = h; best = glm::distance(r.prev, h); what = 4; }
                else if (online(net_) && mp_bolt_hits(r.prev, end, h)) { end = h; best = glm::distance(r.prev, h); what = 4; }
                JeepState* car = nullptr; glm::vec3 ch, cn;
                if (what != 4 && car_shot_find(r.prev, end, ch, cn, car) && car) { car_shot_apply(*car, ch, dir, true); end = ch; n = cn; what = 5; }
                for (size_t i = 0; i < aa_.size(); ++i) {
                    if (i < g_aa_dead.size() && g_aa_dead[i]) continue;
                    bool hit = false;
                    const glm::vec3 q = sphere_hit(r.prev, end, aa_[i].pos + glm::vec3(0.0f, 1.4f, 0.0f), 3.0f, hit);
                    if (hit) { aa_damage(i, 3.0f); end = q; n = -dir; what = 6; break; }
                }
                for (auto& f : spacejet_->flights) {
                    if (!f.flyable || f.dead || f.plane == r.plane || is_mine(f, net_) || f.plane < 0 || f.plane >= kPlanes) continue;
                    bool hit = false;
                    const glm::vec3 q = sphere_hit(r.prev, end, f.pos, 4.5f, hit);
                    if (hit) { g_ps[f.plane].pending_dmg += kGunOnPlane; f.hit_flash_t = 0.1f; end = q; n = -dir; what = 6; break; }
                }
            }
            // the patrol aircraft (every machine: they are flown on every machine alike, as the AA's rounds strike them)
            for (auto& f : spacejet_->flights) {
                if (f.flyable || f.dead || f.destroying || f.strike || f.taxi >= 0 || f.on_wheels) continue;
                bool hit = false;
                const glm::vec3 q = sphere_hit(r.prev, end, f.pos, 3.6f * f.scale, hit);
                if (!hit) continue;
                f.hit_flash_t = 0.12f; end = q; n = -dir; what = 6;
                f.aa_hits += 3;
                if (f.aa_hits >= 32) {
                    f.hp = 0; f.destroying = true; f.destroy_t = 0.0f;
                    spawn_explosion(f.pos, 0.55f, false);
                    log::infof("[air] patrol aircraft %u shot down by aircraft %d's gun", f.id, r.plane);
                }
                break;
            }
            if (what == 0) continue;
            r.dead = true; r.p = end;
            // THE IMPACT: sparks off metal and stone, earth thrown up from the ground, a splash on the water
            ++impacts;
            if (what == 3) { if (impacts % 2 == 0) spawn_water_splash(end, 1.1f); continue; }
            if (what == 4) continue;                      // (blood: npc_hit's)
            if (gpup::on()) {
                if (what == 2) {
                    gpup::Burst d; d.kind = gpup::Dust; d.count = 3; d.pos = end; d.pos_jit = glm::vec3(0.4f, 0.1f, 0.4f);
                    d.vel = glm::vec3(0.0f, 5.0f, 0.0f) - dir * 2.0f; d.vel_jit = 2.5f; d.size = 0.35f; d.size_jit = 0.5f; d.life = 2.2f;
                    d.color = glm::vec3(0.40f, 0.34f, 0.26f); d.opacity = 0.75f; d.floor_y = end.y - 0.05f;
                    gpup::emit(d);
                    gpup::Burst c = d; c.kind = gpup::Debris; c.count = 4; c.size = 0.03f; c.vel = glm::vec3(0.0f, 7.0f, 0.0f); c.vel_jit = 4.0f; c.life = 2.5f; c.color = glm::vec3(0.28f, 0.23f, 0.17f); c.opacity = 1.0f;
                    gpup::emit(c);
                } else {
                    spawn_hit_particles(end, glm::reflect(dir, n), dir);
                }
            }
            if (what == 1 && impacts % 3 == 0) spawn_impact_decal(end, dir, &n);
        }
        g_rounds.erase(std::remove_if(g_rounds.begin(), g_rounds.end(), [](const Round& r) { return r.dead; }), g_rounds.end());
    }
    // ---- BOMBS: our record of each, beside fx.cpp's bombs_ (which draws and explodes it) ----
    for (auto it = g_bombs.begin(); it != g_bombs.end();) {
        BombRec& b = *it;
        bomb_step(b.p, b.v, dt);
        b.t += dt;
        bool twin = false;
        for (const Bomb& o : bombs_) if (o.size == b.tag) twin = true;
        if (twin && b.t < 60.0f) { ++it; continue; }
        // gone: it went off (where fx.cpp found something in its way: the ground, a roof)
        glm::vec3 at = b.p;
        const float g = std::max(car_ground(at.x, at.z), rt_.water_level);
        if (at.y < g + 4.0f) at.y = g;
        if (b.mine && !twin) {
            // what the blast does that only one machine may decide: people thrown (and told), AA wrecked, aircraft
            npc_blast(at, 30.0f, 26.0f);
            for (size_t i = 0; i < aa_.size(); ++i) if (glm::distance(aa_[i].pos, at) < 18.0f) aa_down(i, true);
            for (auto& f : spacejet_->flights) {
                if (!f.flyable || f.dead || is_mine(f, net_) || f.plane < 0 || f.plane >= kPlanes) continue;
                const float d = glm::distance(f.pos, at);
                if (d < 30.0f) g_ps[f.plane].pending_dmg += 100.0f * (1.0f - d / 30.0f);
            }
            // the crater even when the eye is far up (spawn_explosion digs only within 380 m of it)
            if (glm::distance(at, player_.eye_position()) >= 380.0f && at.y <= g + 0.5f && at.y > rt_.water_level + 0.3f) make_crater(at, kBombSize);
            if (a_log()) log::infof("[air] bomb of aircraft %d went off at (%.0f, %.0f, %.0f) after %.1f s", b.plane, at.x, at.y, at.z, double(b.t));
        }
        it = g_bombs.erase(it);
    }
    // ---- FLARES: their smoke trails; forgotten when they burnt out ----
    for (auto it = g_flares.begin(); it != g_flares.end();) {
        const Flare* fl = nullptr;
        for (const auto& o : flares_) if (o.id == it->first) fl = &o;
        FlareRec& R = it->second;
        while (!R.trail.empty() && float(g_clock) - R.trail.front().w > 3.0f) R.trail.pop_front();
        if (!fl) { if (R.trail.empty()) { it = g_flares.erase(it); continue; } ++it; continue; }
        R.acc += dt;
        if (R.acc >= 0.04f) { R.acc = 0.0f; R.trail.push_back(glm::vec4(fl->pos, float(g_clock))); }
        ++it;
    }
    // ---- MISSILES no longer in the list ----
    for (auto it = g_msl.begin(); it != g_msl.end();) {
        bool there = false;
        for (const auto& s : sam_missiles_) if ((s.target_id & 0xFFFFu) == it->first && (s.target_id & 0xFFFF0000u) == kMslMark) there = true;
        if (!there) it = g_msl.erase(it); else ++it;
    }
    // ---- TEST (VIBE_TEST_AIR m): a missile at the aircraft flown here now, from the launcher nearest 1.5 km off ----
    if (g_test_msl) {
        g_test_msl = false;
        SpacejetFlight* tf = pilot_plane();
        int best = -1; float bd = 1e9f;
        for (size_t i = 0; tf && i < aa_.size(); ++i) {
            if (aa_[i].kind != 1 || (i < g_aa_dead.size() && g_aa_dead[i])) continue;
            const float d = std::abs(glm::distance(aa_[i].pos, tf->fm.pos) - 1500.0f);
            if (d < bd) { bd = d; best = int(i); }
        }
        if (best >= 0) {
            const AaVehicle& v = aa_[size_t(best)];
            SamMissile s{};
            s.pos = s.prev_pos = v.pos + glm::vec3(0.0f, 3.0f, 0.0f);
            s.dir = s.prev_dir = glm::normalize(glm::normalize(tf->fm.pos - s.pos) + glm::vec3(0.0f, 0.3f, 0.0f));
            s.speed = 20.0f; s.target_id = tf->id;
            sam_missiles_.push_back(std::move(s));
            air_sam_launched(sam_missiles_.back(), v, 0);
        }
    }
    // ---- THE WARNING: a launcher locking on the aircraft this player flies; a missile in the air at it ----
    SpacejetFlight* mf = pilot_plane();
    g_lock = false; g_msl_up = false;
    uint32_t n_msl = 0;
    if (mf) {
        for (const auto& v : aa_) if (v.kind == 1 && v.lock_id == mf->id && v.lock_t > 0.15f) g_lock = true;
        float bestd = 1e9f;
        for (const auto& kv : g_msl) {
            const Msl& M = kv.second;
            if (M.dead || M.plane != mf->plane || M.flight != mf->id) continue;
            ++n_msl;
            const float d = glm::distance(M.m.pos, mf->fm.pos);
            if (d < bestd) {
                bestd = d; g_msl_dist = d;
                const glm::vec3 to = M.m.pos - mf->fm.pos;
                const glm::vec3 fh = glm::normalize(glm::vec3(mf->fm.fwd.x, 0.0f, mf->fm.fwd.z) + glm::vec3(1e-5f, 0.0f, 0.0f));
                const glm::vec3 rh(-fh.z, 0.0f, fh.x);
                g_msl_bearing = std::atan2(glm::dot(to, rh), glm::dot(to, fh));
            }
        }
        g_msl_up = n_msl > 0;
        if (n_msl > g_msl_seen_n) { g_flash = 1.0f; log::infof("[air] MISSILE LAUNCH at the aircraft flown here: warning"); }
    }
    g_msl_seen_n = n_msl;
    g_flash = std::max(0.0f, g_flash - dt * 1.6f);
    // ---- SOUND: the cockpit's tones (at the ear), the guns of the others' aircraft (where they are) ----
    if (audio_ && audio_->ok() && world_sound_) {
        if (!g_tones) g_tones = std::make_unique<CockpitTones>();
        const bool want = mf != nullptr;
        if (want && !g_tones_snd) g_tones_snd = world_sound_->stream_start("cockpit tones", tones_read, g_tones.get(), CockpitTones::kRate, sound_space::Shape{ 4.0f, 12000.0f });
        if (g_tones_snd) {
            g_tones->mode.store(g_msl_up ? CockpitTones::Launch : g_lock ? CockpitTones::Lock : CockpitTones::Off);
            g_tones->gun.store(mf && g_ps[std::clamp(mf->plane, 0, kPlanes - 1)].firing);
            world_sound_->stream_update(g_tones_snd, eye, glm::vec3(0.0f), want ? 0.9f : 0.0f, 12000.0f);
            if (!want && g_tones->mode.load() == CockpitTones::Off) { world_sound_->stream_stop(g_tones_snd); g_tones_snd = 0; }
        }
        for (auto& f : spacejet_->flights) {
            if (!f.flyable || f.dead || f.plane < 0 || f.plane >= kPlanes || (mf && &f == mf)) continue;
            PlaneSys& P = g_ps[f.plane];
            const bool firing = P.remote_fire_t > 0.0f || (P.firing && is_mine(f, net_) && f.pilot == 1);
            if (firing && !g_gun_snd[f.plane]) {
                if (!g_gun_syn[f.plane]) g_gun_syn[f.plane] = std::make_unique<CockpitTones>();
                g_gun_snd[f.plane] = world_sound_->stream_start("aircraft gun", tones_read, g_gun_syn[f.plane].get(), CockpitTones::kRate, sound_space::Shape{ 25.0f, 9000.0f, 2500.0f });
            }
            if (g_gun_snd[f.plane]) {
                g_gun_syn[f.plane]->gun.store(firing);
                const auto h = world_sound_->stream_update(g_gun_snd[f.plane], f.pos + f.fwd * 6.0f, f.fm.vel, firing ? 2.5f : 0.0f);
                if (!firing && h.gain < sound_space::kFloor) { world_sound_->stream_stop(g_gun_snd[f.plane]); g_gun_snd[f.plane] = 0; }
            }
        }
    }
}

// The test camera (VIBE_TEST_AIR w; pilot_after): held 75 m short of where the last bomb lands, 30 m up, looking at it.
bool VulkanEngine::air_test_cam(glm::vec3& eye, glm::vec3& look) {
    if (g_tcam == 0) return false;
    if (g_tcam == 1) {
        g_tcam = 2;
        const Impact im = bomb_impact(g_last_bomb_p, g_last_bomb_v, [this](float x, float z) { return std::max(car_ground(x, z), rt_.water_level); }, 0.02f, 60.0f);
        g_tcam_at = im.hit ? im.at : g_last_bomb_p;
        glm::vec3 back(g_last_bomb_p.x - g_tcam_at.x, 0.0f, g_last_bomb_p.z - g_tcam_at.z);
        back = glm::length(back) > 1.0f ? glm::normalize(back) : glm::vec3(0.0f, 0.0f, 1.0f);
        g_tcam_eye = g_tcam_at + back * 75.0f + glm::vec3(0.0f, 30.0f, 0.0f);      // (75 m short of it, 30 m up)
        g_tcam_eye.y = std::max(g_tcam_eye.y, car_ground(g_tcam_eye.x, g_tcam_eye.z) + 8.0f);
        log::infof("[air] test camera at (%.0f, %.0f, %.0f) on the bomb's impact (%.0f, %.0f, %.0f) in %.1f s", g_tcam_eye.x, g_tcam_eye.y, g_tcam_eye.z, g_tcam_at.x, g_tcam_at.y, g_tcam_at.z, double(im.t));
    }
    eye = g_tcam_eye;
    look = glm::normalize(g_tcam_at - eye + glm::vec3(0.0f, 1e-4f, 0.0f));
    return true;
}

// ---------------------------------------------------------------------------------------------
// From the network
// ---------------------------------------------------------------------------------------------
void VulkanEngine::air_net_event(const net::Event& e) {
    if (!spacejet_) return;
    const uint32_t what = e.to & 0xFFu;
    const int plane = int((e.to >> 8) & 0xFFu);
    const uint16_t id = uint16_t(e.to >> 16);
    const glm::vec3 A(e.a[0], e.a[1], e.a[2]), B(e.b[0], e.b[1], e.b[2]);
    auto flight_of = [&](int p) -> SpacejetFlight* {
        for (auto& f : spacejet_->flights) if (f.flyable && !f.dead && f.plane == p) return &f;
        return nullptr;
    };
    if (what == EvAaDown) {
        // (by its place - a = where it stood; e.v, the sender's number, is no key: g_aa_down_at)
        if (!std::isfinite(A.x + A.y + A.z)) return;
        g_aa_down_at.push_back(A);
        const int k = aa_near(aa_, A, 6.0f);
        const size_t i = k < 0 ? aa_.size() : size_t(k);
        if (i < aa_.size() && i < g_aa_dead.size() && !g_aa_dead[i]) {
            g_aa_dead[i] = 1; g_aa_hp[i] = 0.0f;
            AaVehicle& v = aa_[i]; v.rails = 0; v.lock_t = 0.0f; v.rounds_left = 0; v.gun_pitch = v.prev_gun_pitch = -0.04f;
            spawn_explosion(v.pos + glm::vec3(0.0f, 1.2f, 0.0f), 1.1f, true);
            if (gpup::on()) gpup::add_fire(v.pos + glm::vec3(0.0f, 1.0f, 0.0f), 1.4f, 150.0f, v.pos.y);
        }
        return;
    }
    if (plane < 0 || plane >= kPlanes) return;
    SpacejetFlight* f = flight_of(plane);
    PlaneSys* P = f ? &ps_of(*f) : nullptr;
    switch (what) {
    case EvGun: {
        const int n = std::clamp(int(e.v), 0, 12);
        const float sp = glm::length(B);
        if (n == 0 || sp < 100.0f || sp > 3000.0f) return;
        for (int k = 0; k < n; ++k) {
            Round r; r.mine = false; r.plane = plane;
            r.v = B; r.p = A + B * (float(k) / kGunRps); r.prev = A; r.t = float(k) / kGunRps;
            g_rounds.push_back(r);
        }
        if (P) { P->remote_fire_t = 0.18f; P->muzzle_t = 0.12f; }
        break;
    }
    case EvBomb: {
        if (glm::length(B) > 2000.0f) return;
        g_bomb_tag = g_bomb_tag % 190 + 1;
        Bomb b{}; b.pos = A; b.prev_pos = A; b.vel = B; b.size = kBombSize + 0.001f * float(g_bomb_tag);
        bombs_.push_back(b);
        g_bombs.push_back({ A, B, 0.0f, b.size, false, plane });
        break;
    }
    case EvFlares: {
        const int n = std::clamp(int(e.v), 0, 4);
        const glm::vec3 up = f ? f->up : glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 right = f ? glm::normalize(glm::cross(f->fwd, f->up)) : glm::vec3(1.0f, 0.0f, 0.0f);
        for (int k = 0; k < n; ++k) {
            Flare fl{};
            const float side = (k & 1) ? 1.0f : -1.0f;
            fl.pos = A + right * (0.8f * side);
            fl.vel = B * 0.92f - up * (16.0f + 6.0f * rnd()) + right * (side * (9.0f + 6.0f * rnd()));
            fl.life = kFlareLife; fl.id = flare_next_id_++;
            flares_.push_back(fl);
            g_flares[fl.id] = FlareRec{ plane, float(g_clock), 0.0f, {} };
        }
        break;
    }
    case EvMslLaunch: {
        if (!f) return;
        uint16_t key = g_msl_next++;
        while (key == 0 || g_msl.count(key)) key = g_msl_next++;
        Msl M; M.plane = plane; M.mine = false; M.flight = f->id; M.from = e.from; M.remote_key = id;
        const glm::vec3 d = glm::normalize(B + glm::vec3(0.0f, 1e-5f, 0.0f));
        M.m.pos = A; M.m.vel = d * 20.0f;
        g_msl[key] = M;
        SamMissile s{};
        s.pos = s.prev_pos = A; s.dir = s.prev_dir = d; s.speed = 20.0f; s.target_id = kMslMark | key;
        sam_missiles_.push_back(std::move(s));
        const int site = aa_near(aa_, A, 15.0f, 1), rail = std::clamp(int(e.v), 0, 1023) % 4;      // (the launcher by its place: the missile leaves its rails)
        if (site >= 0) aa_[size_t(site)].rails &= ~(1u << rail);
        queue_distant_sound(int(ClipID::SamLaunch), A, 0.0f, 2.2f, false);
        break;
    }
    case EvMslEnd: case EvMslDecoy: {
        for (auto& kv : g_msl) {
            Msl& M = kv.second;
            if (M.mine || M.from != e.from || M.remote_key != id || M.dead) continue;
            if (what == EvMslDecoy) { M.decoy_pos = true; M.decoy_at = A; break; }
            M.dead = true;
            for (auto& s : sam_missiles_) if (s.target_id == (kMslMark | kv.first)) s.dead = true;
            spawn_explosion(A, int(e.v) == EndGround ? 0.5f : 0.6f, int(e.v) == EndGround);
            break;
        }
        break;
    }
    case EvPlaneHit: {
        if (f && P && is_mine(*f, net_) && e.v > 0.0f && e.v <= 100.0f) { P->hp -= e.v; P->hit_flash = std::max(P->hit_flash, 0.4f); f->hit_flash_t = 0.1f; }
        break;
    }
    case EvPlaneHp: {
        if (f && P && !is_mine(*f, net_)) P->hp = std::clamp(e.v, 0.0f, 100.0f);
        break;
    }
    case EvHostile: {
        if (P) P->hostile_remote_t = std::clamp(e.v, 0.0f, 120.0f);
        break;
    }
    default: break;
    }
}

// A LATE JOINER (2026-12-05 review; engine/net/join_state.h, protocol 39): the AA vehicles destroyed before he came
// (by their place) and every aircraft's damage as the host knows it (EvPlaneHp is sent only when it changes).
void VulkanEngine::air_join_collect(join_state::Extra& x) const {
    for (const glm::vec3& p : g_aa_down_at) x.aa_down.push_back(p);
    if (!spacejet_) return;
    for (const auto& f : spacejet_->flights) {
        if (!f.flyable || f.dead || f.plane < 0 || f.plane >= kPlanes || g_ps[f.plane].flight != f.id) continue;
        if (g_ps[f.plane].hp >= 99.5f) continue;
        join_state::Plane p; p.plane = uint8_t(f.plane); p.hp = std::max(g_ps[f.plane].hp, 0.0f);
        x.planes.push_back(p);
    }
}
void VulkanEngine::air_join_apply(const join_state::Extra& x) {
    for (const glm::vec3& p : x.aa_down) if (std::isfinite(p.x + p.y + p.z)) g_aa_down_at.push_back(p);      // (marked by air_tick, now or when they are placed)
    for (const join_state::Plane& p : x.planes) if (p.plane < kPlanes) g_join_hp[p.plane] = std::clamp(p.hp, 0.0f, 100.0f);
    log::infof("[air] joined late: %zu AA vehicles destroyed, %zu aircraft damaged in this session", x.aa_down.size(), x.planes.size());
}

// ---------------------------------------------------------------------------------------------
// Drawn (fx.cpp's ribbons): tracers, the muzzle, the flares' smoke, a damaged aircraft's smoke and fire
// ---------------------------------------------------------------------------------------------
void VulkanEngine::air_fx(const std::function<void(glm::vec3, glm::vec3, float, float, float, glm::vec3, int)>& seg,
                          const std::function<void(glm::vec3, float, float, glm::vec3)>& pt, float now) {
    if (!spacejet_) return;
    for (const Round& r : g_rounds) {
        const float burn = 1.0f - glm::smoothstep(1.4f, 1.8f, r.t);
        if (burn <= 0.0f) continue;
        const float sp = glm::length(r.v);
        const glm::vec3 d = r.v / std::max(sp, 1.0f);
        const float len = std::min({ 14.0f, sp * 0.016f, glm::distance(r.p, r.prev) + 6.0f });
        seg(r.p - d * len, r.p, 0.07f, 1.3f, 1.6f * burn, glm::vec3(1.0f, 0.58f, 0.18f), 1);
    }
    for (const auto& f : spacejet_->flights) {
        if (!f.flyable || f.dead || f.plane < 0 || f.plane >= kPlanes) continue;
        const PlaneSys& P = g_ps[f.plane];
        if (P.flight != f.id) continue;
        const float L = 6.4f * spacejet_->base_scale * f.scale;
        const glm::vec3 right = glm::normalize(glm::cross(f.fwd, f.up));
        if (P.muzzle_t > 0.0f && !(f.hidden && f.id == pilot_id_ && pilot_cam_ == 0)) {
            const float flick = 0.7f + 0.3f * std::sin(now * 97.0f + float(f.id));
            const glm::vec3 m = f.pos + f.fwd * (L * 0.85f) + right * 0.55f + f.up * 0.15f;
            pt(m + f.fwd * 0.4f, 0.55f * flick, 1.5f, glm::vec3(1.0f, 0.72f, 0.35f) * 4.0f);
            seg(m, m + f.fwd * (1.6f * flick), 0.25f, 1.2f, 2.0f, glm::vec3(1.0f, 0.6f, 0.2f), 1);
        }
        // damage: a trail of smoke from the tail, dark when it burns; and the fire itself
        if (P.smoke.size() >= 2) {
            const bool fire = burning(P.hp);
            for (size_t i = 0; i + 1 < P.smoke.size(); ++i) {
                const glm::vec3 a(P.smoke[i]), b(P.smoke[i + 1]);
                const float age = float(g_clock) - P.smoke[i].w;
                const float k = glm::clamp(1.0f - age / 5.0f, 0.0f, 1.0f);
                const glm::vec3 c = fire ? glm::vec3(0.07f) : glm::vec3(0.35f);
                seg(a + wind_vel_ * (0.3f * age), b + wind_vel_ * (0.3f * age), 0.6f + 2.2f * std::sqrt(age), 1.0f, 0.55f * k * k, c, 0);
            }
            if (fire) {
                const glm::vec3 t = f.pos - f.fwd * (L * 0.85f);
                const float flick = 0.75f + 0.25f * std::sin(now * 31.0f + float(f.id) * 2.0f);
                seg(t, t - f.fwd * (3.5f * flick) + glm::vec3(0.0f, 0.4f, 0.0f), 0.8f, 1.2f, 2.2f * flick, glm::vec3(1.0f, 0.45f, 0.1f), 1);
            }
        }
    }
    // the flares' smoke: white, widening as it hangs behind
    for (const auto& kv : g_flares) {
        const auto& T = kv.second.trail;
        for (size_t i = 0; i + 1 < T.size(); ++i) {
            const float age = float(g_clock) - T[i].w;
            const float k = glm::clamp(1.0f - age / 3.0f, 0.0f, 1.0f);
            seg(glm::vec3(T[i]) + wind_vel_ * (0.25f * age), glm::vec3(T[i + 1]) + wind_vel_ * (0.25f * age), 0.25f + 1.2f * std::sqrt(age), 1.0f, 0.45f * k, glm::vec3(0.92f), 0);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// The HUD (pilot_hud, while flying): weapons, flaps, the hull; the aiming marks; the warnings
// ---------------------------------------------------------------------------------------------
void VulkanEngine::air_hud() {
    SpacejetFlight* f = pilot_plane();
    if (!f || !imgui_initialized_) return;
    PlaneSys& P = ps_of(*f);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float k = disp.y / 1080.0f, cx = 0.5f * disp.x, cy = 0.5f * disp.y;
    const float now = float(g_clock);
    const ImU32 G = IM_COL32(120, 255, 150, 230), Gd = IM_COL32(120, 255, 150, 140), R = IM_COL32(255, 70, 50, 245), Am = IM_COL32(255, 185, 50, 245);
    const bool blink = std::fmod(now, 0.5f) < 0.28f;
    const glm::mat4 vp = current_frame_view_.proj * glm::rotate(glm::mat4(1.0f), pilot_view_roll(), glm::vec3(0.0f, 0.0f, 1.0f)) * player_.view_matrix();
    auto proj = [&](glm::vec3 w, ImVec2& o) {
        const glm::vec4 c = vp * glm::vec4(w, 1.0f);
        if (c.w < 0.1f) return false;
        o = ImVec2((c.x / c.w * 0.5f + 0.5f) * disp.x, (c.y / c.w * 0.5f + 0.5f) * disp.y);
        return o.x > -50.0f && o.x < disp.x + 50.0f && o.y > -50.0f && o.y < disp.y + 50.0f;
    };
    char b[96];
    // THE STORES AND SYSTEMS, under the throttle and g
    std::snprintf(b, sizeof(b), "GUN %d   BOMB %d   FLR %d", P.rounds, P.bombs, P.flares);
    dl->AddText(nullptr, 20.0f * k, ImVec2(cx - 340.0f * k, cy + 166.0f * k), G, b);
    const char* fl = P.flaps_cmd < 0.25f ? "UP" : P.flaps_cmd < 0.75f ? "T/O" : "LDG";
    std::snprintf(b, sizeof(b), "FLAPS %s%s", fl, std::abs(P.flaps - P.flaps_cmd) > 0.02f ? " ..." : "");
    dl->AddText(nullptr, 20.0f * k, ImVec2(cx + 250.0f * k, cy + 166.0f * k), P.flaps > 0.02f ? G : Gd, b);
    std::snprintf(b, sizeof(b), "HULL %3.0f%%", std::max(P.hp, 0.0f));
    dl->AddText(nullptr, 20.0f * k, ImVec2(cx - 340.0f * k, cy + 190.0f * k), P.hp < 30.0f ? R : P.hp < 65.0f ? Am : G, b);
    if (f->fc.afterburner) {      // (what the engine does: the key, the latch - or the test autopilot)
        const ImVec2 p0(cx - 345.0f * k, cy + 214.0f * k), p1(cx - 175.0f * k, cy + 242.0f * k);
        dl->AddRectFilled(p0, p1, IM_COL32(255, 150, 30, 90), 4.0f * k);
        dl->AddRect(p0, p1, Am, 4.0f * k, 0, 2.0f * k);
        dl->AddText(nullptr, 22.0f * k, ImVec2(p0.x + 8.0f * k, p0.y + 3.0f * k), IM_COL32(255, 220, 140, 255), "AFTERBURNER");
    }
    if (burning(P.hp) && blink) dl->AddText(nullptr, 30.0f * k, ImVec2(cx - 95.0f * k, cy - 250.0f * k), R, "ENGINE FIRE");
    else if (smoking(P.hp)) dl->AddText(nullptr, 24.0f * k, ImVec2(cx - 50.0f * k, cy - 250.0f * k), Am, "DAMAGE");
    if (f->fm.belly) dl->AddText(nullptr, 28.0f * k, ImVec2(cx - 115.0f * k, cy - 215.0f * k), Am, "ON ITS BELLY - E: OUT");
    // the gear: up, low, slow and coming down
    const float agl = f->fm.pos.y - std::max(car_ground(f->fm.pos.x, f->fm.pos.z), rt_.water_level);
    if (!f->fc.gear_down && !f->fm.on_ground && agl < 150.0f && glm::length(f->fm.vel) < 100.0f && f->fm.vel.y < -1.0f && blink)
        dl->AddText(nullptr, 34.0f * k, ImVec2(cx - 45.0f * k, cy + 50.0f * k), R, "GEAR");
    // restricted air: the AA's
    if (P.restricted) dl->AddText(nullptr, 22.0f * k, ImVec2(cx - 150.0f * k, cy - 330.0f * k), R, "RESTRICTED AIRSPACE - AA WILL FIRE");
    else if (P.near_restricted) dl->AddText(nullptr, 20.0f * k, ImVec2(cx - 120.0f * k, cy - 330.0f * k), Am, "RESTRICTED AIRSPACE AHEAD");
    if (aa_hunt() || P.hostile_t > 0.0f) {
        std::snprintf(b, sizeof(b), "AA TARGET %2.0f", aa_hunt() ? 99.0 : double(P.hostile_t));
        dl->AddText(nullptr, 18.0f * k, ImVec2(cx + 250.0f * k, cy + 190.0f * k), Am, b);
    }
    if (!f->fm.on_ground) {
        // THE BOMB'S MARK: where one released now lands (when there are bombs), and how long it falls
        if (P.bombs > 0) {
            const Impact im = bomb_impact(f->fm.pos - f->up * 1.4f, f->fm.vel, [this](float x, float z) { return std::max(car_ground(x, z), rt_.water_level); }, 0.05f, 40.0f);
            ImVec2 s;
            if (im.hit && proj(im.at, s)) {
                dl->AddCircle(s, 13.0f * k, G, 24, 2.0f * k);
                dl->AddCircleFilled(s, 2.5f * k, G);
                std::snprintf(b, sizeof(b), "%.1f s", double(im.t));
                dl->AddText(nullptr, 16.0f * k, ImVec2(s.x + 16.0f * k, s.y - 8.0f * k), Gd, b);
            }
        }
        // THE GUN'S MARK: where its rounds are 600 m out
        if (P.rounds > 0) {
            const glm::vec3 right = glm::normalize(glm::cross(f->fwd, f->up));
            const float L = 6.4f * spacejet_->base_scale * f->scale;
            glm::vec3 p = f->fm.pos + f->fwd * (L * 0.85f) + right * 0.55f, v = f->fm.vel + f->fwd * kGunSpeed;
            const glm::vec3 p0 = p;
            for (int i = 0; i < 120 && glm::distance(p, p0) < 600.0f; ++i) round_step(p, v, 1.0f / 120.0f);
            ImVec2 s;
            if (proj(p, s)) {
                dl->AddCircle(s, 18.0f * k, Gd, 24, 1.5f * k);
                dl->AddLine(ImVec2(s.x - 4.0f * k, s.y), ImVec2(s.x + 4.0f * k, s.y), G, 2.0f * k);
                dl->AddLine(ImVec2(s.x, s.y - 4.0f * k), ImVec2(s.x, s.y + 4.0f * k), G, 2.0f * k);
            }
        }
    }
    // THE WARNINGS: a lock (amber, beeping), a missile (red, the edges of the screen flash, warbling)
    if (g_lock && !g_msl_up && blink) dl->AddText(nullptr, 34.0f * k, ImVec2(cx - 40.0f * k, cy - 175.0f * k), Am, "LOCK");
    const float edge = std::max(g_flash, g_msl_up ? 0.45f + 0.35f * std::sin(now * 12.0f) : 0.0f);
    const float hurt = std::clamp(P.hit_flash, 0.0f, 1.0f) * 0.7f;
    const float red = std::max(edge, hurt);
    if (red > 0.01f) {
        const int a = int(std::clamp(red, 0.0f, 1.0f) * 200.0f);
        const ImU32 c = IM_COL32(255, 20, 10, a), z = IM_COL32(255, 20, 10, 0);
        const float bw = disp.x * 0.16f, bh = disp.y * 0.18f;
        dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(disp.x, bh), c, c, z, z);
        dl->AddRectFilledMultiColor(ImVec2(0, disp.y - bh), ImVec2(disp.x, disp.y), z, z, c, c);
        dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(bw, disp.y), c, z, z, c);
        dl->AddRectFilledMultiColor(ImVec2(disp.x - bw, 0), ImVec2(disp.x, disp.y), z, c, c, z);
    }
    if (g_msl_up) {
        if (blink) {
            const char* t = "MISSILE";
            dl->AddText(nullptr, 48.0f * k, ImVec2(cx - 95.0f * k, cy - 190.0f * k), R, t);
        }
        std::snprintf(b, sizeof(b), "%.0f m   X / B: FLARES", double(g_msl_dist));
        dl->AddText(nullptr, 20.0f * k, ImVec2(cx - 95.0f * k, cy - 135.0f * k), R, b);
        // an arrow on a ring round the middle, toward the missile (bearing from the nose, seen from above)
        const float rr = 150.0f * k, a = g_msl_bearing;
        const ImVec2 tip(cx + std::sin(a) * (rr + 22.0f * k), cy - std::cos(a) * (rr + 22.0f * k));
        const ImVec2 l(cx + std::sin(a - 0.09f) * rr, cy - std::cos(a - 0.09f) * rr), r2(cx + std::sin(a + 0.09f) * rr, cy - std::cos(a + 0.09f) * rr);
        dl->AddTriangleFilled(tip, l, r2, R);
    }
}

}  // namespace vibe
