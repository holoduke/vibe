// MotionBricks for the player's own body (player/mbricks_player.h).
#include "engine/vk_engine/player/mbricks_player.h"
#include "engine/log.h"
#include "engine/window.h"
#include "anim/skeleton_def.h"
#include "engine/vk_engine/state/player_seat.h"

#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace vibe::mbricks_player {

namespace {
std::unique_ptr<anim::mbricks::Planner> planner;     // the local player's (made on first need)
bool mbricks_off() { static const bool off = std::getenv("VIBE_NO_MBRICKS") != nullptr; return off; }      // VIBE_NO_MBRICKS=1: the player's body on motion matching alone (no MotionBricks, the model never loaded)
}  // namespace

bool drives_seat(const PlayerSeat& s, bool body_ok) {
    if (mbricks_off() || !body_ok || !planner || planner->stats().state != anim::mbricks::PlannerStats::Ready) return false;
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

bool test_keys(InputFrame& in, float& yaw, float& pitch, uint64_t frame) {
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
    static const bool kLog = std::getenv("VIBE_LOG_MBRICKS") != nullptr;     // VIBE_LOG_MBRICKS=1: once a second what the player's MotionBricks does (state, weight, buffered seconds, call times, frame-thread cost)
    if (kOff || !set.ok()) return nullptr;
    const bool allowed = want.body_ok && want.on_foot && !test_before(frame);
    if (!planner && !allowed) return nullptr;                 // (made on first need, not at start-up)
    if (!planner) {
        const unsigned threads = anim::mbricks::Planner::default_threads();
        planner = std::make_unique<anim::mbricks::Planner>(set, std::string("assets/mbricks"), threads);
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
    pi.teleported = in.teleported;
    pi.seat = want.seat;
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
            log::infof("[mbricks] ready: model + %zu target windows in %.0f ms, warm-up call %.0f ms", st.windows, double(st.load_ms), double(st.warm_ms));
        else if (st.state == anim::mbricks::PlannerStats::Failed)
            log::infof("[mbricks] not available (%s): the player stays on motion matching", st.why.c_str());
    }
    if (kLog && frame % 60 == 0)
        log::infof("[mbricks] w %.2f margin %.2f s, calls %d (late %d), call %.1f ms mean %.1f max %.1f, frame thread %.1f us, allowed %d",
                   double(st.weight), double(st.margin), st.calls, st.late, double(st.last_ms), double(st.mean_ms), double(st.max_ms),
                   double(st.tick_us), int(allowed));
    return o;
}

}  // namespace vibe::mbricks_player
