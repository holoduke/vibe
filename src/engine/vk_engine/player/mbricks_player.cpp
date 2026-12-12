// MotionBricks for the player's own body (player/mbricks_player.h).
#include "engine/vk_engine/player/mbricks_player.h"
#include "engine/log.h"
#include "engine/window.h"
#include "anim/skeleton_def.h"
#include "anim/mbricks_policy.h"
#include "engine/vk_engine/state/player_seat.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace vibe::mbricks_player {

namespace {
std::unique_ptr<anim::mbricks::Planner> planner;     // the local player's (made on first need)
PolicyNow policy;                                    // (this frame's: policy_now)
int mode_now = 1;                                     // (settings player_mbricks, as the last tick had it: drives_seat)
constexpr float kLandHold = 0.9f;                    // s after the touchdown the landing stays the model's (its motion: Planner::request_landing, 0.9 s)
bool mbricks_off() { static const bool off = std::getenv("VIBE_NO_MBRICKS") != nullptr; return off; }      // VIBE_NO_MBRICKS=1: the player's body on motion matching alone (no MotionBricks, the model never loaded)
}  // namespace

PolicyNow policy_now() { return policy; }

bool drives_seat(const PlayerSeat& s, bool body_ok) {
    if (mbricks_off() || !anim::mbricks::uses_model(anim::mbricks::Loco::Seat, mode_now) || !body_ok || !planner || planner->stats().state != anim::mbricks::PlannerStats::Ready) return false;
    return s.active && s.kind <= 1 && !s.leaving && s.phase < 1.0f;
}

namespace {
constexpr int kPass = 840;                     // frames a pass of the test script (14 s at 60)
int test_from() {
    static const int f = std::getenv("VIBE_TEST_MBRICKS") ? std::atoi(std::getenv("VIBE_TEST_MBRICKS")) : -1;   // VIBE_TEST_MBRICKS=<frame>: the scripted walk / turn / stop / turn on the spot / sit, passes alternating motion matching and MotionBricks (player/mbricks_player.h)
    return f;
}
// seconds into the current pass, the pass number (-1: no script)
float pass_time(uint64_t frame, int& pass) {
    const int f0 = test_from();
    if (f0 < 0 || int(frame) < f0) { pass = -1; return 0.0f; }
    pass = (int(frame) - f0) / kPass;
    return float((int(frame) - f0) % kPass) / 60.0f;
}
}  // namespace

bool test_before(uint64_t frame) {
    int pass = -1;
    pass_time(frame, pass);
    return pass >= 0 && (pass % 2) == 0;
}

// VIBE_TEST_MBRICKS2=<frame>,<mall|beach> (step 2: docs/animation/motionbricks.md section 6c): from that frame the keys by the
// clock. mall (stand on the shopping centre's plaza, x 1328.4 z 1686, facing -z): run, a sudden strafe right, a backpedal, a
// stop, a start to the left (the response times: VIBE_LOG_MBRICKS_HIPS), a standing jump, a running jump, a sprint at the
// 0.75 m planter 4.3 m ahead (a vault); at 14 s put at the beach stairway, and from 22.5 s as `beach`. beach (the top of the beach stairway, x 1966 z 2667, facing +x): down the flight
// at a walk then a run, turned round, up at a run then a walk.
namespace {
constexpr float kBeachAt = 14.0f;      // (mall: at this second the jump to the beach stairway)
struct Script2 { int from = -1; char scene = 0; };
const Script2& script2() {
    static const Script2 s = [] {
        Script2 r;
        if (const char* e = std::getenv("VIBE_TEST_MBRICKS2")) {      // VIBE_TEST_MBRICKS2=<frame>,<mall|beach>: step 2's scripted keys - mall: run / strafe / backpedal / stop / jumps / a sprint into a vault over the planter, then on to the beach stairway; beach: down and up the beach stairway; check: the vault from 10 m, the stairway at a run, a stop and strafes on the sand, a first-person walk; walk: plain walking, running, strafing, a circle and stop-go, a pass with every move on the model then a pass selective (player_mbricks 2 then 1) - VIBE_TEST_REALTIME=1 puts it on the wall clock (player/mbricks_player.cpp)
            r.from = std::atoi(e);
            const char* c = std::strchr(e, ',');
            r.scene = c ? c[1] : 'm';
        }
        return r;
    }();
    return s;
}
}  // namespace

namespace {
// The script's clock, seconds from its first frame: frames / 60 (the fixed step of a --frames run) - or, with
// VIBE_TEST_REALTIME=1 (the game on the wall clock), the wall clock's seconds, so the keys come at the times written
// whatever the frame rate (scene `check`: videos recorded from the screen at the game's own rate).
float script_s(uint64_t frame) {
    const Script2& sc = script2();
    static const bool kReal = std::getenv("VIBE_TEST_REALTIME") != nullptr;
    if (!kReal) return float(int(frame) - sc.from) / 60.0f;
    using clk = std::chrono::steady_clock;
    static clk::time_point t0;
    static bool started = false;
    static uint64_t last_frame = ~0ull;
    static float last_s = 0.0f;
    if (frame == last_frame) return last_s;
    if (!started) { started = true; t0 = clk::now(); }
    last_frame = frame;
    last_s = std::chrono::duration<float>(clk::now() - t0).count();
    return last_s;
}
constexpr float kCheckBeach = 8.5f;      // (scene check: the beach part's clock begins this long after the jump there)
constexpr float kWalkSettle = 8.0f, kWalkPass = 31.0f;      // (scene walk: seconds to stream in, seconds a pass)
// scene walk: the mode its pass wants (pass 0: 2 every move the model's; pass 1: 1 selective), -1: no such script
int test_mode(uint64_t frame) {
    const Script2& sc = script2();
    if (sc.from < 0 || sc.scene != 'w' || int(frame) < sc.from) return -1;
    const float u = script_s(frame) - kWalkSettle;
    return u < kWalkPass ? 2 : 1;
}
}  // namespace

bool test_view(uint64_t frame, bool& third) {
    const Script2& sc = script2();
    if (sc.from < 0 || sc.scene != 'c' || int(frame) < sc.from) return false;
    third = script_s(frame) < kBeachAt + kCheckBeach + 35.5f;      // (the last part, walking and turning, in first person)
    return true;
}

bool test_teleport(uint64_t frame, glm::vec3& pos, float& yaw) {
    const Script2& sc = script2();
    if (sc.scene == 'c') {
        static bool done = false;
        if (done || sc.from < 0 || int(frame) < sc.from || script_s(frame) < kBeachAt) return false;
        done = true;
        pos = glm::vec3(1966.0f, 49.6f, 2667.0f);
        yaw = 1.5707963f;
        return true;
    }
    if (sc.from < 0 || sc.scene != 'm' || int(frame) != sc.from + int(kBeachAt * 60.0f)) return false;
    pos = glm::vec3(1966.0f, 49.6f, 2667.0f);      // (the head of the beach stairway, facing down it: +x)
    yaw = 1.5707963f;
    return true;
}

bool test_keys(InputFrame& in, float& yaw, float& pitch, uint64_t frame) {
    if (const Script2& sc = script2(); sc.from >= 0) {
        if (int(frame) < sc.from) return false;
        const float s = script_s(frame);
        static float yaw0 = 1e9f;
        if (yaw0 > 1e8f) yaw0 = yaw;
        in.fwd = in.back = in.left = in.right = in.sprint = in.crawl = in.jump = false;
        in.move_x = in.move_y = 0.0f;
        pitch = -0.15f;
        auto at = [&](float a, float b) { return s >= a && s < b; };
        if (sc.scene == 'w') {
            // walk (2026-12-11, agent "mbfix"; the owner's "walks like a drunk"): plain walking, running, strafing, turning and
            // stop-go, twice - pass 0 with every move on the model (player_mbricks 2), pass 1 selective (1, the default:
            // these moves are motion matching's) - each ending in a standing jump (the landing: the model's in both). The
            // moves come back to where they began (forward then back, right then left).
            const float u = s - kWalkSettle;
            if (u < 0.0f) { yaw = yaw0; return true; }
            const float v = std::fmod(u, kWalkPass);
            auto bt = [&](float a, float b) { return v >= a && v < b; };
            if (bt(1.0f, 4.0f)) in.move_y = 0.45f;                     // walk forward (1.8 m/s)
            if (bt(4.0f, 7.0f)) in.move_y = -0.45f;                    // ... and back
            in.right = bt(7.0f, 9.0f) || bt(11.0f, 13.0f) || bt(13.0f, 15.0f);      // strafe right at a walk then a run, diagonal
            if (bt(7.0f, 9.0f)) { in.right = false; in.move_x = 0.45f; }
            in.left = bt(9.0f, 11.0f) || bt(15.0f, 17.0f);
            in.fwd = bt(13.0f, 15.0f) || (bt(17.0f, 23.0f)) || (bt(23.0f, 27.0f) && std::fmod(v - 23.0f, 1.3f) < 0.7f);
            in.back = bt(15.0f, 17.0f);
            if (bt(17.0f, 23.0f)) { in.fwd = false; in.move_y = 0.45f; }      // (a walk in a circle: the mouse turns 60 degrees a second)
            in.jump = bt(28.0f, 28.1f);
            yaw = yaw0 + glm::radians(60.0f) * std::clamp(v - 17.0f, 0.0f, 6.0f);
            return true;
        }
        if (sc.scene == 'c') {
            // check (2026-12-11, agent "mbcheck"): on the plaza (start x 1328.4 z 1692 facing -z, the 0.75 m planter's near
            // face ~10 m ahead) stand 8 s, sprint at it 4.5 s (a vault) and stop; at 14 s to the head of the beach stairway;
            // from 8.5 s later: run down the flight and on, stop, a run and a sharp strafe right then left, stop, turned round,
            // run up, stop, then first person: a walk with a 90 degree turn.
            if (s < kBeachAt) {
                in.fwd = in.sprint = at(8.0f, 12.5f);
                yaw = yaw0;
                return true;
            }
            const float b = s - kBeachAt - kCheckBeach;
            static float yaw_c = 1e9f;
            if (yaw_c > 1e8f && s >= kBeachAt + 0.1f) yaw_c = yaw;
            const auto bt = [&](float a, float e) { return b >= a && b < e; };
            in.fwd = bt(1.0f, 14.0f) || bt(15.5f, 16.5f) || bt(21.0f, 34.5f);
            in.right = bt(16.5f, 17.8f);
            in.left = bt(17.8f, 19.1f);
            in.move_y = bt(36.5f, 41.5f) ? 0.45f : 0.0f;
            if (b >= 35.5f) pitch = -0.35f;
            if (yaw_c < 1e8f) yaw = yaw_c + 3.14159265f * std::clamp(b - 20.0f, 0.0f, 1.0f) + 1.5707963f * std::clamp((b - 38.0f) / 2.0f, 0.0f, 1.0f);
            return true;
        }
        if (sc.scene == 'm' && s < kBeachAt) {
            in.fwd = at(1.0f, 1.8f) || at(10.3f, 13.0f);
            in.right = at(1.8f, 2.8f) || at(7.8f, 8.8f);
            in.back = at(2.8f, 3.6f);
            in.left = at(4.6f, 5.6f) || at(8.8f, 9.8f);
            in.jump = at(6.6f, 6.7f) || at(8.2f, 8.3f);
            in.sprint = at(10.3f, 13.0f);
            yaw = yaw0;
        } else {
            const float b = sc.scene == 'm' ? s - kBeachAt - 8.5f : s;      // (after the jump to the beach: 8.5 s for it to stream in)
            static float yaw_b = 1e9f;
            if (yaw_b > 1e8f && (sc.scene != 'm' || s >= kBeachAt + 0.1f)) yaw_b = yaw;
            in.move_y = (b >= 0.0f && (b < 8.0f || (b >= 24.0f && b < 30.0f))) ? 0.45f : 0.0f;      // (a walk, 1.8 m/s)
            in.fwd = (b >= 8.0f && b < 16.0f) || (b >= 18.0f && b < 24.0f);                      // (the run, 4 m/s)
            if (yaw_b < 1e8f) yaw = yaw_b + 3.14159265f * std::clamp(b - 16.5f, 0.0f, 1.0f);       // (turned round at the bottom)
        }
        return true;
    }
    int pass = -1;
    const float s = pass_time(frame, pass);
    if (pass < 0) return false;
    static float yaw0 = 0.0f;
    static int last_pass = -1;
    if (pass != last_pass) { last_pass = pass; yaw0 = yaw; }      // (each pass from the way it ended - turned back to it below)
    in.fwd = in.back = in.left = in.right = in.sprint = in.crawl = false;
    in.move_x = in.move_y = 0.0f;
    const float kDeg = 0.017453293f;
    if (s >= 1.0f && s < 6.0f) in.move_y = 0.45f;                 // walk (1.8 m/s)
    float turn = 0.0f;
    if (s >= 4.0f) turn += 100.0f * std::min(s - 4.0f, 2.0f) / 2.0f;          // turning while walking, 100 degrees over 2 s
    if (s >= 7.5f) turn += 90.0f * std::min((s - 7.5f) / 0.5f, 1.0f);         // turning on the spot, 90 degrees in half a second
    if (s >= 13.0f) turn -= 190.0f * std::min((s - 13.0f) / 0.8f, 1.0f);      // (turned back for the next pass)
    yaw = yaw0 + turn * kDeg;
    pitch = pass >= 2 ? -0.6f : -0.1f;                           // (passes 2, 3 - first person with VIBE_TEST_STAGES: looking down at the legs)
    return true;
}

bool test_seat(anim::mbricks::Seat& seat, glm::vec3 feet, float yaw, uint64_t frame) {
    int pass = -1;
    const float s = pass_time(frame, pass);
    static anim::mbricks::Seat placed;
    static int placed_pass = -1;
    if (pass < 0 || s < 9.0f || s >= 13.0f) { seat = {}; return pass >= 0; }
    if (placed_pass != pass) {      // the chair 0.5 m ahead of where he stands, its seat facing him (he turns and sits)
        placed_pass = pass;
        placed.active = true; placed.kind = 0;
        placed.pos = feet + glm::vec3(std::sin(yaw), 0.0f, -std::cos(yaw)) * 0.5f;
        placed.yaw = yaw + 3.14159265f;
    }
    seat = placed;
    seat.leaving = s >= 12.0f;
    return true;
}

const anim::BaseOverride* tick(const anim::AnimationSet& set, const anim::CharacterAnimationInput& in,
                               const anim::CharacterAnimator& shown, const glm::mat4& body_model, Want want, uint64_t frame) {
    const bool kOff = mbricks_off();
    if (const int tm = test_mode(frame); tm >= 0) want.mode = tm;      // (VIBE_TEST_MBRICKS2 scene walk: its passes)
    static const bool kLog = std::getenv("VIBE_LOG_MBRICKS") != nullptr;     // VIBE_LOG_MBRICKS=1: once a second what the player's MotionBricks does (state, weight, buffered seconds, call times, frame-thread cost)
    mode_now = want.mode;
    if (kOff || !set.ok() || want.mode <= anim::mbricks::kOff) { policy = {}; return nullptr; }
    const bool body = want.body_ok && (want.on_foot || want.vaulting) && !test_before(frame);
    // THE POLICY (anim/mbricks_policy.h): which of the moves on foot are the model's (selective: the vault, the landing, stairs and slopes, the seat)
    anim::mbricks::LocoIn li;
    li.seat = want.seat.active;
    li.vaulting = want.vaulting;
    li.crouch = in.crouch > 0.5f;
    {
        static bool in_air = false;
        static int landings0 = 0;
        static float land_left = 0.0f;
        const int asked = planner ? planner->stats().landings : 0;
        if (want.air.active && !in_air) landings0 = asked;      // (took off)
        if (!want.air.active && in_air && asked > landings0) land_left = kLandHold;      // (down, with the landing's motion asked for)
        in_air = want.air.active;
        land_left = std::max(0.0f, land_left - std::max(in.dt, 0.0f));
        li.landing = (want.air.active && asked > landings0) || land_left > 0.0f;
    }
    {
        const glm::vec3 v = glm::length(glm::vec2(in.desired_velocity.x, in.desired_velocity.z)) > 0.1f ? in.desired_velocity : in.velocity;
        const glm::vec3 f(std::sin(in.facing_yaw), 0.0f, -std::cos(in.facing_yaw)), r(std::cos(in.facing_yaw), 0.0f, std::sin(in.facing_yaw));
        li.wish_fwd = v.x * f.x + v.z * f.z;
        li.wish_right = v.x * r.x + v.z * r.z;
        // (stairs: only looked for when the table gives them to the model - one ground probe kStairsProbe ahead on the wish, mbricks_policy.h)
        if (want.ground && glm::length(glm::vec2(v.x, v.z)) > 0.3f && anim::mbricks::uses_model(anim::mbricks::Loco::Stairs, want.mode)) {
            const glm::vec2 d = glm::normalize(glm::vec2(v.x, v.z)) * anim::mbricks::kStairsProbe;
            const float g = want.ground(want.ground_user, in.position.x + d.x, in.position.z + d.y, 0.45f);
            const float g0 = want.ground(want.ground_user, in.position.x, in.position.z, 0.45f);      // (against the ground under the feet, not the drawn feet: the controller smooths its steps)
            li.stairs = anim::mbricks::stairs_ahead(g0, g);
        }
    }
    const anim::mbricks::Loco state = anim::mbricks::classify(li);
    static anim::mbricks::PolicyGate gate;
    const bool allowed = body && gate.update(anim::mbricks::uses_model(state, want.mode), in.dt);
    policy = PolicyNow{ int(state), allowed };
    // (made on first need - the first frame on foot, not at start-up - and loaded then even when this state is the matcher's, so
    //  the model is warm for the first vault, landing or seat)
    if (!planner && !body) return nullptr;
    if (!planner) {
        const unsigned threads = anim::mbricks::Planner::default_threads();
        planner = std::make_unique<anim::mbricks::Planner>(set, std::string("assets/mbricks"), threads, std::string("assets/character/mbricks_targets.qanim"));
        log::infof("[mbricks] the player's MotionBricks: loading assets/mbricks on its own worker, %u GGML threads", threads);
    }
    anim::mbricks::PlannerInput pi;
    pi.dt = in.dt;
    pi.world_from_model = body_model;
    pi.feet = in.position;
    pi.facing_yaw = in.facing_yaw;
    pi.velocity = in.velocity;
    pi.desired_velocity = in.desired_velocity;
    pi.crouch = in.crouch;
    pi.allowed = allowed;
    pi.preload = body;
    pi.teleported = in.teleported;
    pi.seat = want.seat;
    if (want.vaulting) pi.vault = want.vault;
    if (want.body_ok && !test_before(frame)) pi.air = want.air;
    pi.ground = want.ground;
    pi.ground_user = want.ground_user;
    const anim::BaseOverride* o = planner->tick(pi, shown.model());
    // THE PLAYER'S OWN VIEW: the model's legs only. Its whole body put the trunk where the model has it - leaning, turning
    // with its steps, 0.3 m from the body's origin - and in first person the camera is at the eye: the first run showed
    // the sweater's collar and a trouser leg across the picture. The matcher's hips, trunk, head and arms keep the chest
    // under the camera (as before); the model's legs step under them.
    static anim::BaseOverride legs;
    static std::vector<uint8_t> legs_mask;
    if (o && in.first_person) {
        const anim::SkeletonDef& sk = set.runtime->skeleton();
        legs_mask.assign(o->mapped.begin(), o->mapped.end());
        for (int j = 0; j < sk.size() && size_t(j) < legs_mask.size(); ++j) {
            const std::string& nm = sk.names[size_t(j)];
            const bool leg = nm.find("UpLeg") != std::string::npos || nm.find("Leg") != std::string::npos || nm.find("Foot") != std::string::npos || nm.find("Toe") != std::string::npos;
            if (!leg) legs_mask[size_t(j)] = 0;
        }
        legs = *o;
        legs.mapped = legs_mask;
        o = &legs;
    }
    const anim::mbricks::PlannerStats& st = planner->stats();
    static anim::mbricks::PlannerStats::State logged = anim::mbricks::PlannerStats::Off;
    if (st.state != logged) {
        logged = st.state;
        if (st.state == anim::mbricks::PlannerStats::Ready)
            log::infof("[mbricks] ready: model + %zu target windows in %.0f ms, warm-up call %.0f ms; vault / landing targets %s", st.windows, double(st.load_ms), double(st.warm_ms), st.targets_extra ? "loaded" : "missing (the matcher's air pose, no vault motion)");
        else if (st.state == anim::mbricks::PlannerStats::Failed)
            log::infof("[mbricks] not available (%s): the player stays on motion matching", st.why.c_str());
    }
    if (kLog && frame % 60 == 0)
        log::infof("[mbricks] w %.2f margin %.2f s, calls %d (late %d), call %.1f ms mean %.1f max %.1f, frame thread %.1f us, allowed %d, handovers %d, vaults %d, landings %d, state %d (model %d)",
                   double(st.weight), double(st.margin), st.calls, st.late, double(st.last_ms), double(st.mean_ms), double(st.max_ms),
                   double(st.tick_us), int(allowed), st.handovers, st.vaults, st.landings, policy.state, int(policy.model));
    return o;
}

}  // namespace vibe::mbricks_player

namespace vibe::mbricks_player {

// VIBE_LOG_MBRICKS_HIPS=<file>: every frame the time, the wish (x, z), the drawn body's hips (world x, z) and the model's
// weight - the response to the keys in the game, worked out by scratch tools (docs/animation/motionbricks.md section 6c).
void after_pose(const anim::AnimationSet& set, const anim::CharacterAnimator& shown, const glm::mat4& body_model, glm::vec3 wish, uint64_t frame) {
    static const char* kPath = std::getenv("VIBE_LOG_MBRICKS_HIPS");      // VIBE_LOG_MBRICKS_HIPS=<file>: every frame the time, the wish, the drawn body's hips (world) and MotionBricks' weight and hand-overs, for the response times
    if (!kPath || !set.ok()) return;
    static FILE* f = std::fopen(kPath, "w");
    if (!f) return;
    static const int hips = set.runtime->skeleton().find("Hips");
    if (hips < 0 || size_t(hips) >= shown.model().size()) return;
    const glm::vec3 h = glm::vec3(body_model * shown.model()[size_t(hips)][3]);
    const anim::mbricks::PlannerStats* st = planner ? &planner->stats() : nullptr;
    std::fprintf(f, "%llu %.4f %.3f %.3f %.4f %.4f %.4f %.3f %d %d %d\n", (unsigned long long)frame, double(frame) / 60.0, double(wish.x), double(wish.z),
                 double(h.x), double(h.y), double(h.z), st ? double(st->weight) : 0.0, st ? st->handovers : 0, st ? st->vaults : 0, st ? st->landings : 0);
    if (frame % 120 == 0) std::fflush(f);
}

}  // namespace vibe::mbricks_player
