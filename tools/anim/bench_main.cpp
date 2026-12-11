// vibe_animbench: what animation costs on this machine, for 1 .. 1000 characters.
//
//   vibe_animbench <soldier.qanim> [seconds per case]
//   vibe_animbench <soldier.qanim> builds [out.md] [filter]          (per build: feet, seats, hands, limbs, sizes - MetaHumans too)
//   vibe_animbench <soldier.qanim> audit [out.md] [filter]           (every clip: feet, joint ranges, pops, seams, shake, limbs)
//   vibe_animbench <soldier.qanim> limits                            (the run-time joint clamp's cost per person: anim/joint_limits.h)
//   vibe_animbench <soldier.qanim> sheet <clip> <out.png> [frames] [seconds]   (a contact sheet of stick figures)
//   vibe_animbench <soldier.qanim> poses <out.txt>                   (the clothes' test poses: tools/character/clip_check.py)
//   vibe_animbench <soldier.qanim> lying                             (somebody lying on a sunbed / a towel, every build, the hands step by step)
//   vibe_animbench <a.qanim> video <b.qanim> <out dir or -> [parts]     (a and b side by side through one script of keys: stick figures + foot slide)
//   vibe_animbench <soldier.qanim> aimfit                            (the aimed rifle: shoulders against rest, collarbones, butt to the shoulder pocket; aim_data 1 / 0)
//
// Every character is a CharacterAnimator on the real asset, driven by the real character
// controller with its own scripted input (running, strafing, turning, jumping, firing). Measured:
// CPU time of the animation update per frame (not skinning, not drawing: those are the
// renderer's, see the [anim] line in vibe.log), at each level of detail, for a mix of levels as
// a client would have, on one thread and spread over all cores; memory; heap allocations made
// inside the update. Prints a table for docs/animation/performance.md.
#include "anim/anim_lod.h"
#include "anim/clip_audit.h"
#include "anim/joint_limits.h"
#include "anim/limb_guard.h"
#include "anim/character_animator.h"
#include "game/player.h"
#include "engine/mh_people.h"
#include "engine/build_fit.h"
#include "engine/lying_pose.h"
#include "engine/hold_probe.h"
#include "engine/people_caps.h"

#include <algorithm>
#include <map>
#include <array>
#include <cctype>
#include <span>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <random>
#include <thread>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include <stb_image_write.h>      // (tinygltf's copy: the contact sheet)

using namespace vibe;

static std::atomic<long long> g_allocs{0};
static std::atomic<bool> g_count{false};
void* operator new(std::size_t n) {
    if (g_count.load(std::memory_order_relaxed)) g_allocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

float flat(void*, float, float) { return 0.0f; }

struct Actor {
    game::Player p;
    std::unique_ptr<anim::CharacterAnimator> anim;
    std::mt19937 rng;
    game::PlayerInput pin;
    float until = 0.0f, yaw_rate = 0.0f;
    uint32_t shots = 0;
    int lod = 0;
};

double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void drive(Actor& a, float t, float dt, const std::vector<collision::AABB>& world) {
    if (t >= a.until) {
        std::uniform_real_distribution<float> u(0.0f, 1.0f);
        a.pin = game::PlayerInput{};
        a.pin.fwd = u(a.rng) < 0.6f; a.pin.back = !a.pin.fwd && u(a.rng) < 0.3f;
        a.pin.left = u(a.rng) < 0.25f; a.pin.right = !a.pin.left && u(a.rng) < 0.25f;
        a.pin.sprint = u(a.rng) < 0.4f; a.pin.crawl = u(a.rng) < 0.08f;
        a.pin.jump = u(a.rng) < 0.25f;
        a.yaw_rate = (u(a.rng) - 0.5f) * 5.0f;
        a.until = t + 0.2f + u(a.rng) * 1.2f;
        if (u(a.rng) < 0.5f) a.shots += 3;
    }
    a.p.yaw += a.yaw_rate * dt;
    game::update_player(a.p, a.pin, world, dt);
}

// SLIDE_NPC=<m/s>: the slide table at a pace of the NPC engine's (a stroll 1.35, a run 3.4) - the
// character is carried at that speed and asks for no more, as npc_world.cpp does.
float g_npc_speed = 0.0f;
// BENCH_TUNE="name=value,...": tuning for a comparison (slide and moves tables). Names:
// lockmax (foot_lock_max_speed), lockbreak, turn (turn_in_place 0/1), turnstart, turnrate,
// steptrig, steptime, halflife (inertial_halflife).
void bench_tune(anim::CharacterAnimator& an) {
    const char* e = std::getenv("BENCH_TUNE");
    if (!e) return;
    std::string s(e);
    size_t p = 0;
    while (p < s.size()) {
        size_t q = s.find(',', p); if (q == std::string::npos) q = s.size();
        const std::string kv = s.substr(p, q - p);
        const size_t eq = kv.find('=');
        if (eq != std::string::npos) {
            const std::string k = kv.substr(0, eq);
            const float v = float(std::atof(kv.c_str() + eq + 1));
            anim::AnimTuning& t = an.tuning;
            if (k == "lockmax") t.foot_lock_max_speed = v;
            else if (k == "lockbreak") t.foot_lock_break = v;
            else if (k == "turn") t.turn_in_place = v != 0.0f;
            else if (k == "turnstart") t.turn_start = v;
            else if (k == "turnrate") t.turn_rate = v;
            else if (k == "steptrig") t.step_trigger = v;
            else if (k == "steptime") t.step_time = v;
            else if (k == "halflife") t.inertial_halflife = v;
            else if (k == "release") t.foot_release_halflife = v;
            else if (k == "lockfast") t.foot_lock_break_fast = v;
            else if (k == "warpgate") t.lock_max_warp_rate = v;
            else if (k == "rtime") t.recover_step_time = v;
            else if (k == "rmin") t.recover_step_min = v;
            else if (k == "lockaccel") t.foot_lock_max_accel = v;
            else if (k == "handik") t.hand_ik = v != 0.0f;
            else if (k == "chestkeep") t.chest_keep = v;
            else if (k == "posture") t.posture_tp = v != 0.0f;
            else if (k == "strafespeed") t.strafe_run_speed = v;
            else if (k == "hipswarp") t.max_hips_warp = v;
            else if (k == "pivotbreak") t.pivot_break = v;
            else if (k == "pivotaccel") t.pivot_accel = v;
            else if (k == "lockreach") t.lock_reach = v;
            else if (k == "pivotmin") t.pivot_step_min = v;
            else if (k == "pivotwarp") t.pivot_warp_rate = v;
            else if (k == "touchdown") t.touchdown = v != 0.0f;
            else if (k == "tdshare") t.touchdown_share = v;
            else if (k == "rspeed") t.recover_step_speed = v;
            else if (k == "reachkeep") t.reach_keep = v != 0.0f;
            else if (k == "counter") t.counter_rotation = v;
            else if (k == "steadykeep") t.matcher.steady_keep_ratio = v;
            else if (k == "steadytime") t.matcher.steady_time = v;
            else if (k == "mwalk") t.matcher.walk_speed = v;
            else if (k == "mrun") t.matcher.run_speed = v;
            else if (k == "maxstride") t.max_stride = v;
            else if (k == "maxrate") t.max_rate = v;
        }
        p = q + 1;
    }
}

// moves table: a ramp under the character (rise per metre forward, toward -z), 0 = flat
float g_ramp = 0.0f;
float ramp(void*, float, float z) { return -g_ramp * z; }
void animate(Actor& a, float dt) {
    anim::CharacterAnimationInput in;
    in.dt = dt;
    in.position = a.p.position - glm::vec3(0.0f, 0.9f, 0.0f);
    if (g_ramp != 0.0f) in.position.y += ramp(nullptr, in.position.x, in.position.z);
    in.velocity = a.p.velocity;
    const glm::vec3 f(std::sin(a.p.yaw), 0.0f, -std::cos(a.p.yaw)), r(std::cos(a.p.yaw), 0.0f, std::sin(a.p.yaw));
    glm::vec3 wish(0.0f);
    if (a.pin.fwd) wish += f;
    if (a.pin.back) wish -= f;
    if (a.pin.right) wish += r;
    if (a.pin.left) wish -= r;
    if (glm::dot(wish, wish) > 0.0f) in.desired_velocity = glm::normalize(wish) * game::kPlayerMove.max_walk_speed * game::pace_mult(a.pin.sprint, a.pin.crawl, a.pin.aiming);
    if (g_npc_speed > 0.0f) in.desired_velocity = in.velocity;
    in.facing_yaw = a.p.yaw;
    in.grounded = a.p.on_ground;
    in.wants_jump = a.pin.jump;
    in.crouch = a.p.crouch_factor;
    in.eye_local = glm::vec3(0.0f, 0.9f + a.p.eye_offset_y(), -0.11f) / game::Player::kBodyScale;      // (model units: the player's soldier is kBodyScale of the model)
    in.stand_eye_height = game::Player::kBodyEyeHeight;
    in.shot_seq = a.shots;
    in.ground_height = g_ramp != 0.0f ? ramp : flat;
    in.lod = a.lod;
    a.anim->update(in);
}

struct Stat { double p50, p95, p99, mean; long long allocs; };

// lod_of(i, n): the level of character i of n. threads: 1 = on the calling thread.
Stat run_case(const anim::AnimationSet& set, int n, float seconds, int (*lod_of)(int, int), unsigned threads) {
    std::vector<collision::AABB> world{ { glm::vec3(-1e5f, -1.0f, -1e5f), glm::vec3(1e5f, 0.0f, 1e5f) } };
    std::vector<Actor> actors(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        Actor& a = actors[size_t(i)];
        a.p.position = glm::vec3(float(i % 40) * 3.0f, 0.9f, float(i / 40) * 3.0f);
        a.p.on_ground = true;
        a.rng.seed(unsigned(i) * 7919u + 13u);
        a.anim = std::make_unique<anim::CharacterAnimator>(set);
        a.lod = lod_of(i, n);
    }
    const float dt = 1.0f / 60.0f;
    std::vector<double> ms;
    float t = 0.0f;
    long long allocs = 0;
    for (int frame = 0; t < seconds + 1.0f; ++frame, t += dt) {
        for (Actor& a : actors) { drive(a, t, dt * 0.5f, world); drive(a, t, dt * 0.5f, world); }      // the controller: 120 Hz
        const bool measured = t >= 1.0f;                                                                // first second: warm-up
        if (measured) { g_allocs = 0; g_count = true; }
        const double t0 = now_ms();
        if (threads <= 1) {
            for (Actor& a : actors) animate(a, dt);
        } else {
            g_count = false;                                                                            // (thread start-up allocates)
            std::vector<std::thread> pool;
            std::atomic<int> next{0};
            for (unsigned k = 0; k < threads; ++k)
                pool.emplace_back([&] { for (int i; (i = next.fetch_add(8)) < n;) for (int j = i; j < std::min(i + 8, n); ++j) animate(actors[size_t(j)], dt); });
            for (auto& th : pool) th.join();
        }
        const double t1 = now_ms();
        g_count = false;
        if (measured) { ms.push_back(t1 - t0); allocs += g_allocs.load(); }
    }
    std::sort(ms.begin(), ms.end());
    double sum = 0.0;
    for (double v : ms) sum += v;
    auto pct = [&](double q) { return ms[std::min(ms.size() - 1, size_t(q * double(ms.size())))]; };
    return { pct(0.50), pct(0.95), pct(0.99), sum / double(ms.size()), threads <= 1 ? allocs : -1 };
}

int all0(int, int) { return 0; }
int all1(int, int) { return 1; }
int all2(int, int) { return 2; }
int all3(int, int) { return 3; }
// What one client has in a crowd: a few close, some at mid range, many small, the rest not in view.
int mixed(int i, int) { return i < 8 ? 0 : i < 32 ? 1 : i < 96 ? 2 : 3; }

// How far the feet slide. The real controller is held on one key combination over flat ground
// until its speed is steady; then, whenever the capture has a foot on the ground (its contact
// flag), that foot moving over the ground is slide (0 = planted), and a foot the animator has
// lifted off the ground meanwhile is counted as not standing ("on the ground" < 100 %).
void slide_table(const anim::AnimationSet& set) {
    const anim::Rig& rig = set.runtime->rig();
    const int foot[2] = { rig[anim::Role::LeftFoot], rig[anim::Role::RightFoot] };
    struct Dir { const char* name; bool f, b, r; };
    const Dir dirs[] = { { "forward", true, false, false }, { "diagonal", true, false, true }, { "sideways", false, false, true }, { "backward", false, true, false } };
    struct Pace { const char* name; bool sprint, crawl; };
    const Pace paces[] = { { "crawl key", false, true }, { "walk", false, false }, { "sprint", true, false } };
    std::printf("pace the capture sustains (m/s), forward / sideways / backward: standing %.2f / %.2f / %.2f, crouched %.2f / %.2f / %.2f\n\n",
                double(set.db.cruise_speed(false, 0)), double(set.db.cruise_speed(false, 1)), double(set.db.cruise_speed(false, 2)),
                double(set.db.cruise_speed(true, 0)), double(set.db.cruise_speed(true, 1)), double(set.db.cruise_speed(true, 2)));
    std::printf("| pace | direction | speed m/s | clip | clip speed | rate | stride | slide m/s while down | share of speed | foot on the ground while down | locked | fastest joint rad/s |\n");
    std::printf("|---|---|---:|---|---:|---:|---:|---:|---:|---:|---:|---|\n");
    if (const char* e = std::getenv("SLIDE_NPC")) g_npc_speed = float(std::atof(e));
    const float dt = 1.0f / 60.0f;
    std::vector<collision::AABB> world{ { glm::vec3(-1e5f, -1.0f, -1e5f), glm::vec3(1e5f, 0.0f, 1e5f) } };
    static const char* kTraceEnv = std::getenv("SLIDE_TRACE");
    static const float trace_from = std::getenv("SLIDE_TRACE_T") ? float(std::atof(std::getenv("SLIDE_TRACE_T"))) : 4.0f;
    for (const Pace& pc : paces) {
        for (const Dir& d : dirs) {
            Actor a;
            a.p.position = glm::vec3(0.0f, 0.9f, 0.0f);
            a.p.on_ground = true;
            a.anim = std::make_unique<anim::CharacterAnimator>(set);
            bench_tune(*a.anim);
            if (const char* off = std::getenv("SLIDE_OFF")) {            // comparison: switch layers off
                const std::string o(off);
                if (o.find("stride") != std::string::npos) a.anim->tuning.stride_warp = false;
                if (o.find("orient") != std::string::npos) a.anim->tuning.orient_warp = false;
                if (o.find("lock") != std::string::npos) a.anim->tuning.foot_lock = false;
                if (o.find("footik") != std::string::npos) a.anim->tuning.foot_ik = false;
                if (o.find("hand") != std::string::npos) a.anim->tuning.hand_ik = false;
                if (o.find("lean") != std::string::npos) a.anim->tuning.lean_strength = 0.0f;
                if (o.find("rate") != std::string::npos) a.anim->tuning.max_rate = 1.0f;
            }
            if (const char* e = std::getenv("SLIDE_STRIDE")) a.anim->tuning.max_stride = float(std::atof(e));
            if (const char* e = std::getenv("SLIDE_LEG")) a.anim->tuning.stride_leg = float(std::atof(e));
            if (const char* e = std::getenv("SLIDE_REACH")) a.anim->tuning.stride_reach = float(std::atof(e));
            if (const char* e = std::getenv("SLIDE_DROP")) a.anim->tuning.max_stride_drop = float(std::atof(e));
            a.pin.fwd = d.f; a.pin.back = d.b; a.pin.right = d.r;
            a.pin.sprint = pc.sprint; a.pin.crawl = pc.crawl;
            std::vector<glm::vec3> track[2];
            std::vector<char> on[2];
            std::string clip;
            double clip_speed = 0.0, rate = 0.0, stride = 0.0, locked = 0.0, speed = 0.0;
            float rest_y[2] = { 1e9f, 1e9f };
            std::vector<anim::Transform> prev;
            float worst_rate = 0.0f, worst_t = 0.0f;
            std::string worst_joint;
            int n = 0;
            for (float t = 0.0f; t < 9.0f; t += dt) {
                if (g_npc_speed > 0.0f) {
                    glm::vec3 w(d.r ? 1.0f : 0.0f, 0.0f, d.f ? -1.0f : d.b ? 1.0f : 0.0f);
                    a.p.velocity = glm::normalize(w) * g_npc_speed; a.p.position += a.p.velocity * dt; a.p.on_ground = true;
                } else {
                    game::update_player(a.p, a.pin, world, dt * 0.5f);
                    game::update_player(a.p, a.pin, world, dt * 0.5f);
                }
                animate(a, dt);
                if (t < 2.0f) continue;
                {
                    const auto loc = a.anim->local();
                    if (!prev.empty())
                        for (size_t j = 1; j < loc.size(); ++j) {
                            const glm::quat dq = glm::inverse(prev[j].r) * loc[j].r;
                            const float ang = 2.0f * std::asin(std::min(glm::length(glm::vec3(dq.x, dq.y, dq.z)), 1.0f)) / dt;
                            const std::string& jn = set.runtime->skeleton().names[j];
                            if (jn == "LeftHand" || jn == "RightHand") continue;
                            if (ang > worst_rate) { worst_rate = ang; worst_t = t; worst_joint = set.runtime->skeleton().names[j]; }
                        }
                    prev.assign(loc.begin(), loc.end());
                }
                const anim::AnimDebug& g = a.anim->debug();
                clip_speed += g.anim_speed; rate += g.rate; stride += g.stride;
                speed += glm::length(glm::vec2(a.p.velocity.x, a.p.velocity.z));
                locked += 0.5 * (double(g.locked[0]) + double(g.locked[1]));
                ++n;
                for (int k = 0; k < 2; ++k) {
                    const glm::vec3 w = a.p.position - glm::vec3(0.0f, 0.9f, 0.0f) + glm::vec3(a.anim->model()[size_t(foot[k])][3]);     // yaw 0: model = world axes
                    track[k].push_back(w);
                    on[k].push_back(g.contact[k] ? 1 : 0);
                    rest_y[k] = std::min(rest_y[k], w.y);
                }
                if (g.clip >= 0) clip = set.runtime->clip(g.clip).name;
                if (kTraceEnv && std::string(kTraceEnv) == std::string(pc.name) + "/" + d.name && t > trace_from && t < trace_from + 0.5f) {
                    // per leg: how far the foot is from the hip joint as a share of the leg's length, its height, the knee's rate
                    static std::vector<anim::Transform> tp;
                    const auto loc = a.anim->local();
                    const auto m = a.anim->model();
                    std::printf("  t %.3f %s @ %.2f%s stride %.2f |", double(t), clip.c_str(), double(g.clip_time), g.mirrored ? " m" : "", double(g.stride));
                    for (int k = 0; k < 2; ++k) {
                        const int up = rig[k == 0 ? anim::Role::LeftUpLeg : anim::Role::RightUpLeg], lo = rig[k == 0 ? anim::Role::LeftLeg : anim::Role::RightLeg];
                        const glm::vec3 pu(m[size_t(up)][3]), pl(m[size_t(lo)][3]), pf(m[size_t(foot[k])][3]);
                        const float len = glm::length(pl - pu) + glm::length(pf - pl);
                        float kr = 0.0f;
                        if (!tp.empty()) {
                            const glm::quat dq = glm::inverse(tp[size_t(lo)].r) * loc[size_t(lo)].r;
                            kr = 2.0f * std::asin(std::min(glm::length(glm::vec3(dq.x, dq.y, dq.z)), 1.0f)) / dt;
                        }
                        std::printf(" %c c%d ext %.3f z %+.3f y %.3f knee %5.1f |", k == 0 ? 'L' : 'R', int(g.contact[k]), double(glm::length(pf - pu) / len),
                                    double(pf.z - pu.z), double(pf.y), double(kr));
                    }
                    {
                        // right arm: reach as a share of its length, rates of the shoulder, upper arm and forearm
                        const int sh = rig[anim::Role::RightShoulder], ua = rig[anim::Role::RightArm], fa = rig[anim::Role::RightForeArm], hd = rig[anim::Role::RightHand];
                        const glm::vec3 p0(m[size_t(ua)][3]), p1(m[size_t(fa)][3]), p2(m[size_t(hd)][3]);
                        auto rate = [&](int j) {
                            if (tp.empty()) return 0.0f;
                            const glm::quat dq = glm::inverse(tp[size_t(j)].r) * loc[size_t(j)].r;
                            return 2.0f * std::asin(std::min(glm::length(glm::vec3(dq.x, dq.y, dq.z)), 1.0f)) / dt;
                        };
                        std::printf(" arm ext %.3f sh %5.1f ua %5.1f fa %5.1f  warp %.2f", double(glm::length(p2 - p0) / (glm::length(p1 - p0) + glm::length(p2 - p1))),
                                    double(rate(sh)), double(rate(ua)), double(rate(fa)), double(g.warp));
                    }
                    std::printf("\n");
                    tp.assign(loc.begin(), loc.end());

                }
            }
            double slid = 0.0;
            int down = 0, standing = 0;
            for (int k = 0; k < 2; ++k) {
                for (size_t i = 1; i < track[k].size(); ++i) {
                    if (!on[k][i] || !on[k][i - 1]) continue;
                    ++down;
                    if (track[k][i].y > rest_y[k] + 0.03f) continue;          // lifted: in the air, not sliding
                    ++standing;
                    const glm::vec3 dv = track[k][i] - track[k][i - 1];
                    slid += double(std::sqrt(dv.x * dv.x + dv.z * dv.z)) / double(dt);
                }
            }
            const double s = standing ? slid / standing : 0.0;
            speed /= n;
            std::printf("| %s | %s | %.1f | %s | %.2f | %.2f | %.2f | %.2f | %.0f %% | %.0f %% | %.0f %% | %.0f %s at %.2f s |\n", pc.name, d.name, speed, clip.c_str(), clip_speed / n, rate / n,
                        stride / n, s, 100.0 * s / std::max(speed, 1e-3), down ? 100.0 * standing / down : 0.0, 100.0 * locked / n,
                        double(worst_rate), worst_joint.c_str(), double(worst_t));
        }
    }
}

// TRANSITIONS (vibe_animbench <asset> moves): the real controller through one change of input each
// - a start, a stop, a reversal, a turn at a sprint, turns in place, a jump, a slope - and what the
// pose does in the 1.2 s after it, against the second before it:
//   peak joint rate (rad/s, hands and fingers left out): a pop is a spike over the steady gait's;
//   planted slide (m/s): a foot the capture has on the ground, not lifted, moving over the ground;
//   foot error (cm): on the ramp, how far a planted foot is above or under the ground under it;
//   response (s): a start / stop - until the played clip's own speed is past half of the way.
void moves_table(const anim::AnimationSet& set) {
    const anim::Rig& rig = set.runtime->rig();
    const int foot[2] = { rig[anim::Role::LeftFoot], rig[anim::Role::RightFoot] };
    const auto& names = set.runtime->skeleton().names;
    std::vector<char> skip(names.size(), 0);
    for (size_t j = 0; j < names.size(); ++j)       // (hands and fingers: fitted to the weapon; the face: a blink is fast by nature)
        for (const char* s : { "Hand", "Lid", "Eye", "Brow", "Jaw" })
            if (names[j].find(s) != std::string::npos) skip[j] = 1;
    struct Move {
        const char* name;
        float ramp;
        // the input at time t (event at 2.0 s)
        void (*input)(float t, game::PlayerInput& pin, float& yaw_rate);
        int  response;      // 0 none, 1 a start (speed up past half), 2 a stop (down past half)
    };
    const Move moves[] = {
        { "start (stand -> walk)", 0.0f, [](float t, game::PlayerInput& p, float&) { p.fwd = t >= 2.0f; }, 1 },
        { "stop (walk -> stand)", 0.0f, [](float t, game::PlayerInput& p, float&) { p.fwd = t < 2.0f; }, 2 },
        { "reverse (walk fwd -> back)", 0.0f, [](float t, game::PlayerInput& p, float&) { p.fwd = t < 2.0f; p.back = t >= 2.0f; }, 0 },
        { "strafe flip (left -> right)", 0.0f, [](float t, game::PlayerInput& p, float&) { p.left = t < 2.0f; p.right = t >= 2.0f; }, 0 },
        { "sprint 180 (pi in 0.35 s)", 0.0f, [](float t, game::PlayerInput& p, float& yr) { p.fwd = true; p.sprint = true; yr = (t >= 2.0f && t < 2.35f) ? 8.976f : 0.0f; }, 0 },
        { "turn in place 90 (fast)", 0.0f, [](float t, game::PlayerInput&, float& yr) { yr = (t >= 2.0f && t < 2.25f) ? 6.283f : 0.0f; }, 0 },
        { "turn in place 180 (slow)", 0.0f, [](float t, game::PlayerInput&, float& yr) { yr = (t >= 2.0f && t < 3.0f) ? 3.1416f : 0.0f; }, 0 },
        { "turn in place 30 (small)", 0.0f, [](float t, game::PlayerInput&, float& yr) { yr = (t >= 2.0f && t < 2.2f) ? 2.618f : 0.0f; }, 0 },
        { "jump from a walk", 0.0f, [](float t, game::PlayerInput& p, float&) { p.fwd = true; p.jump = t >= 2.0f && t < 2.05f; }, 0 },
        { "walk up a 20 deg ramp", 0.364f, [](float, game::PlayerInput& p, float&) { p.fwd = true; }, 0 },
        { "stand on a 20 deg ramp", 0.364f, [](float, game::PlayerInput&, float&) {}, 0 },
        { "walk across a 20 deg ramp", 0.364f, [](float, game::PlayerInput& p, float&) { p.right = true; }, 0 },
        { "crouch walk (crawl key)", 0.0f, [](float, game::PlayerInput& p, float&) { p.fwd = true; p.crawl = true; }, 0 },
        { "crouch still", 0.0f, [](float, game::PlayerInput& p, float&) { p.crawl = true; }, 0 },
        { "sprint start (stand -> sprint)", 0.0f, [](float t, game::PlayerInput& p, float&) { p.fwd = t >= 2.0f; p.sprint = true; }, 1 },
        { "sprint stop", 0.0f, [](float t, game::PlayerInput& p, float&) { p.fwd = t < 2.0f; p.sprint = true; }, 2 },
    };
    std::printf("| move | peak joint rate before | peak after (rad/s) | joint | planted slide before | after (m/s) | worst planted slide (m/s) | foot error, planted (cm, mean / worst) | response (s) | stance twist at the end (deg) |\n");
    std::printf("|---|---:|---:|---|---:|---:|---:|---|---:|---:|\n");
    const float dt = 1.0f / 60.0f;
    std::vector<collision::AABB> world{ { glm::vec3(-1e5f, -1.0f, -1e5f), glm::vec3(1e5f, 0.0f, 1e5f) } };
    const float foot_h = set.runtime->skeleton().rest_pos[size_t(foot[0])].y;    // the ankle over the sole at rest
    for (const Move& mv : moves) {
        g_ramp = mv.ramp;
        Actor a;
        a.p.position = glm::vec3(0.0f, 0.9f, 0.0f);
        a.p.on_ground = true;
        a.anim = std::make_unique<anim::CharacterAnimator>(set);
        bench_tune(*a.anim);
        std::vector<anim::Transform> prev;
        float rate_b = 0.0f, rate_a = 0.0f; std::string rate_j;
        double sl_b = 0.0, sl_a = 0.0, sl_worst = 0.0; int n_b = 0, n_a = 0;
        double ferr = 0.0, ferr_worst = 0.0; int n_f = 0;
        glm::vec3 last[2]{}; bool have_last = false;
        float response = -1.0f;
        float twist = 0.0f;
        float rest_y[2] = { 1e9f, 1e9f };
        for (float t = 0.0f; t < 4.0f; t += dt) {
            a.pin = game::PlayerInput{};
            float yr = 0.0f;
            mv.input(t, a.pin, yr);
            a.p.yaw += yr * dt;
            game::update_player(a.p, a.pin, world, dt * 0.5f);
            game::update_player(a.p, a.pin, world, dt * 0.5f);
            animate(a, dt);
            const auto loc = a.anim->local();
            const anim::AnimDebug& g = a.anim->debug();
            const bool after = t >= 2.0f;
            if (t >= 1.0f && !prev.empty()) {
                for (size_t j = 1; j < loc.size(); ++j) {
                    if (skip[j]) continue;
                    const glm::quat dq = glm::inverse(prev[j].r) * loc[j].r;
                    const float ang = 2.0f * std::asin(std::min(glm::length(glm::vec3(dq.x, dq.y, dq.z)), 1.0f)) / dt;
                    if (after) { if (ang > rate_a) { rate_a = ang; rate_j = names[j]; if (std::getenv("MOVES_PEAK")) std::printf("  peak %.0f rad/s %s at t %.3f clip %s @ %.2f step %d%d locked %d%d\n", double(ang), names[j].c_str(), double(t), g.clip >= 0 ? set.runtime->clip(g.clip).name.c_str() : "-", double(g.clip_time), int(a.anim->stepping(0)), int(a.anim->stepping(1)), int(g.locked[0]), int(g.locked[1])); } }
                    else rate_b = std::max(rate_b, ang);
                }
            }
            prev.assign(loc.begin(), loc.end());
            glm::vec3 w[2];
            const glm::vec3 origin = a.p.position - glm::vec3(0.0f, 0.9f, 0.0f) + glm::vec3(0.0f, ramp(nullptr, a.p.position.x, a.p.position.z) * (g_ramp != 0.0f ? 1.0f : 0.0f), 0.0f);
            const float s = std::sin(a.p.yaw), c = std::cos(a.p.yaw);
            for (int k = 0; k < 2; ++k) {
                const glm::vec3 m(a.anim->model()[size_t(foot[k])][3]);
                w[k] = origin + glm::vec3(c * m.x - s * m.z, m.y, s * m.x + c * m.z);
                const float above = w[k].y - (g_ramp != 0.0f ? ramp(nullptr, w[k].x, w[k].z) : 0.0f);
                if (t > 0.5f) rest_y[k] = std::min(rest_y[k], above);
                if (t < 1.0f || !have_last) continue;
                const bool planted = g.contact[k] && above < rest_y[k] + 0.03f && a.p.on_ground;
                if (!planted) continue;
                const glm::vec3 dv = w[k] - last[k];
                const double sp = double(std::sqrt(dv.x * dv.x + dv.z * dv.z)) / double(dt);
                if (after && t < 3.2f) { sl_a += sp; ++n_a; sl_worst = std::max(sl_worst, sp); } else if (!after) { sl_b += sp; ++n_b; }
                // MOVES_TRACE_MOVE=<start of a move's name>: every planted frame of that move after the change
                if (const char* tm = std::getenv("MOVES_TRACE_MOVE"); tm && std::string(mv.name).rfind(tm, 0) == 0 && after && t < 3.2f)
                    std::printf("  t %.3f foot %d slide %.2f m/s  clip %s @ %.2f  speed %.2f anim %.2f rate %.2f stride %.2f  locked %d step %d broken %d warp %.2f\n", double(t), k, sp,
                                g.clip >= 0 ? set.runtime->clip(g.clip).name.c_str() : "-", double(g.clip_time), double(g.speed), double(g.anim_speed),
                                double(g.rate), double(g.stride), int(g.locked[k]), int(a.anim->stepping(k)), int(a.anim->lock_broken(k)), double(g.warp));
                if (std::getenv("MOVES_TRACE") && g_ramp != 0.0f && std::fmod(t, 0.5f) < dt)
                    std::printf("  t %.2f foot %d world %.3f %.3f %.3f above %.3f origin %.3f %.3f %.3f\n", double(t), k, double(w[k].x), double(w[k].y), double(w[k].z), double(above), double(origin.x), double(origin.y), double(origin.z));
                if (t >= 1.0f) { const double e = std::abs(double(above - foot_h)) * 100.0; ferr += e; ferr_worst = std::max(ferr_worst, e); ++n_f; }
            }
            last[0] = w[0]; last[1] = w[1]; have_last = true;
            if (after && response < 0.0f) {
                if (mv.response == 1 && g.anim_speed > 1.6f) response = t - 2.0f;
                if (mv.response == 2 && g.anim_speed < 1.6f) response = t - 2.0f;
            }
        }
        {   // the stance at the end: the line from the left foot to the right against the hips' right (0 = square)
            const auto m = a.anim->model();
            const glm::vec3 st = glm::vec3(m[size_t(foot[1])][3]) - glm::vec3(m[size_t(foot[0])][3]);
            const glm::vec3 hr = glm::mat3(m[size_t(rig[anim::Role::Hips])]) * glm::vec3(1.0f, 0.0f, 0.0f);
            twist = std::abs(std::atan2(st.z * hr.x - st.x * hr.z, st.x * hr.x + st.z * hr.z)) * 57.29578f;
        }
        char resp[32] = "-";
        if (mv.response) std::snprintf(resp, sizeof resp, "%.2f", double(response));
        char fe[48] = "-";
        if (n_f) std::snprintf(fe, sizeof fe, "%.1f / %.1f", n_f ? ferr / n_f : 0.0, ferr_worst);
        std::printf("| %s | %.0f | %.0f | %s | %.2f | %.2f | %.2f | %s | %s | %.0f |\n", mv.name, double(rate_b), double(rate_a), rate_j.c_str(),
                    n_b ? sl_b / n_b : 0.0, n_a ? sl_a / n_a : 0.0, sl_worst, fe, resp, double(twist));
    }
    g_ramp = 0.0f;
}

// POSTURE (vibe_animbench <asset> posture): the player's body as others see it (third person: the
// rifle at the low ready, `sight_aim`, the crosshair 30 m ahead) held on one input for 9 s, measured
// over the last 6 - what a viewer judges a gait by:
//   lean: the trunk (hips -> neck) forward of vertical, degrees, mean;
//   hips / head bob: height range (5th - 95th percentile), cm; head turn: rms angular rate of the
//   head in the world, rad/s (a stable head is low);
//   pelvis / chest yaw: range of each one's yaw about its mean, degrees, and their correlation
//   (negative = the shoulders counter-rotate to the hips, as in a human gait);
//   rifle: range of the muzzle's yaw and height against the chest's (a rifle that moves with the body
//   has a range near the chest's; a rifle fixed to the view has none);
//   stride: metres between two plants of the same foot; cadence: steps a second;
//   slide: planted foot over the ground, m/s; peak joint: rad/s (hands and face left out);
//   switches: clip changes a second; legs: the hips' mean yaw from the facing, degrees.
void posture_table(const anim::AnimationSet& set) {
    const anim::Rig& rig = set.runtime->rig();
    const auto& names = set.runtime->skeleton().names;
    std::vector<char> skip(names.size(), 0);
    for (size_t j = 0; j < names.size(); ++j)
        for (const char* s : { "Hand", "Lid", "Eye", "Brow", "Jaw", "Thumb", "Index", "Middle", "Ring", "Pinky" })
            if (names[j].find(s) != std::string::npos) skip[j] = 1;
    struct Case { const char* name; float ax, ay; bool sprint, aiming, crawl; };
    const Case cases[] = {
        { "idle", 0, 0, false, false, false },
        { "walk (stick 0.4)", 0, 0.4f, false, false, false },
        { "run", 0, 1, false, false, false },
        { "sprint", 0, 1, true, false, false },
        { "run diagonal", 0.7071f, 0.7071f, false, false, false },
        { "strafe run", 1, 0, false, false, false },
        { "backpedal", 0, -1, false, false, false },
        { "aimed walk", 0, 1, false, true, false },
        { "aimed strafe", 1, 0, false, true, false },
        { "crouch walk", 0, 1, false, false, true },
    };
    std::printf("| gait | speed | clip | lean deg | hips bob cm | head bob cm | head turn rad/s | pelvis yaw deg | chest yaw deg | pelvis-chest corr | rifle yaw deg | rifle bob cm | stride m | cadence /s | slide m/s | peak joint rad/s | switches /s | legs deg |\n");
    std::printf("|---|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|---:|---:|\n");
    const float dt = 1.0f / 60.0f;
    std::vector<collision::AABB> world{ { glm::vec3(-1e5f, -1.0f, -1e5f), glm::vec3(1e5f, 0.0f, 1e5f) } };
    const int H = rig[anim::Role::Hips], NK = rig[anim::Role::Neck], HD = rig[anim::Role::Head], S2 = rig[anim::Role::Spine2];
    const int LA = rig[anim::Role::LeftArm], RA = rig[anim::Role::RightArm];
    const int foot[2] = { rig[anim::Role::LeftFoot], rig[anim::Role::RightFoot] };
    auto yaw_of = [](glm::vec3 right) { return std::atan2(right.z, right.x); };          // a right axis's turn from +x (radians, + = turned right... about -y)
    auto range = [](std::vector<float> v) {
        if (v.size() < 4) return 0.0f;
        std::sort(v.begin(), v.end());
        return v[v.size() * 95 / 100] - v[v.size() * 5 / 100];
    };
    auto corr = [](const std::vector<float>& a, const std::vector<float>& b) {
        double ma = 0, mb = 0;
        for (size_t i = 0; i < a.size(); ++i) { ma += a[i]; mb += b[i]; }
        ma /= double(a.size()); mb /= double(b.size());
        double sab = 0, saa = 0, sbb = 0;
        for (size_t i = 0; i < a.size(); ++i) { sab += (a[i] - ma) * (b[i] - mb); saa += (a[i] - ma) * (a[i] - ma); sbb += (b[i] - mb) * (b[i] - mb); }
        return saa > 1e-12 && sbb > 1e-12 ? float(sab / std::sqrt(saa * sbb)) : 0.0f;
    };
    std::vector<glm::quat> rest_q;
    {
        std::vector<anim::Transform> rp(names.size());
        std::vector<glm::mat4> rm(names.size());
        set.runtime->rest_pose(rp);
        auto ctx = set.runtime->create_context(1);
        set.runtime->local_to_model(*ctx, rp, rm);
        for (const glm::mat4& x : rm) rest_q.push_back(glm::quat_cast(glm::mat3(x)));
    }
    auto joint_yaw = [&](std::span<const glm::mat4> m, int j) {      // the joint's turn from its rest, as the yaw of the forward it turns
        const glm::vec3 f = (glm::quat_cast(glm::mat3(m[size_t(j)])) * glm::inverse(rest_q[size_t(j)])) * glm::vec3(0.0f, 0.0f, -1.0f);
        return std::atan2(f.x, -f.z);
    };
    for (const Case& c : cases) {
        Actor a;
        a.p.position = glm::vec3(0.0f, 0.9f, 0.0f);
        a.p.on_ground = true;
        a.anim = std::make_unique<anim::CharacterAnimator>(set);
        bench_tune(*a.anim);
        {   // the third-person weapon style (tps.cpp tps_weapon_style)
            anim::WeaponDef& w = a.anim->weapon;
            w.ready_shift = glm::vec3(0.02f, -0.25f, 0.09f); w.ready_pitch = -0.52f; w.ready_yaw = 0.22f;
            w.hip_fire_hold = 0.4f; w.recoil_duration = 0.12f; w.eye_relief = 0.09f;
        }
        a.pin = game::PlayerInput{};
        a.pin.ax = c.ax; a.pin.ay = c.ay; a.pin.sprint = c.sprint; a.pin.aiming = c.aiming; a.pin.crawl = c.crawl;
        std::vector<float> hips_y, head_y, pel_yaw, chest_yaw, rifle_yaw, rifle_y, lean, legs;
        double head_rate2 = 0.0; int nhr = 0;
        glm::quat head_prev{1, 0, 0, 0}; bool have_head = false;
        std::vector<anim::Transform> prev;
        float peak = 0.0f, peak_t = 0.0f; std::string peak_j;
        static const float kTraceT = std::getenv("POSTURE_TRACE_T") ? float(std::atof(std::getenv("POSTURE_TRACE_T"))) : 3.0f;
        double slid = 0.0, spd = 0.0; int nslid = 0, n = 0;
        std::vector<glm::vec3> plants[2];
        bool was_on[2] = { false, false };
        glm::vec3 lastw[2]{};
        uint32_t sw0 = 0;
        std::string clip;
        for (float t = 0.0f; t < 9.0f; t += dt) {
            game::update_player(a.p, a.pin, world, dt * 0.5f);
            game::update_player(a.p, a.pin, world, dt * 0.5f);
            anim::CharacterAnimationInput in;
            in.dt = dt;
            in.position = a.p.position - glm::vec3(0.0f, 0.9f, 0.0f);
            in.velocity = a.p.velocity;
            const glm::vec2 mv = a.pin.move_axis();
            const glm::vec3 wish(mv.x, 0.0f, -mv.y);
            if (glm::dot(wish, wish) > 1e-6f) in.desired_velocity = wish * game::kPlayerMove.max_walk_speed * game::pace_mult(c.sprint, c.crawl, c.aiming);
            in.facing_yaw = 0.0f;
            in.grounded = a.p.on_ground;
            in.crouch = a.p.crouch_factor;
            in.eye_local = glm::vec3(0.0f, 0.9f + a.p.eye_offset_y(), -0.11f) / game::Player::kBodyScale;      // (model units: the player's soldier is kBodyScale of the model)
            in.stand_eye_height = game::Player::kBodyEyeHeight;
            in.ground_height = flat;
            in.first_person = false;
            in.sight_aim = true;
            in.aiming = c.aiming;
            in.has_aim_point = true;
            in.aim_point = in.eye_local + glm::vec3(0.0f, 0.0f, -30.0f);
            a.anim->update(in);
            if (t < 3.0f) { sw0 = a.anim->debug().switches; continue; }
            const auto m = a.anim->model();
            const auto loc = a.anim->local();
            const anim::AnimDebug& g = a.anim->debug();
            if (g.clip >= 0) clip = set.runtime->clip(g.clip).name;
            ++n;
            spd += glm::length(glm::vec2(a.p.velocity.x, a.p.velocity.z));
            const glm::vec3 ph(m[size_t(H)][3]), pn(m[size_t(NK)][3]);
            hips_y.push_back(ph.y * 100.0f);
            if (const char* tr = std::getenv("POSTURE_TRACE"); tr && std::string(c.name).rfind(tr, 0) == 0 && t >= kTraceT && t < kTraceT + 0.6f)
                std::printf("  t %.3f %s @ %.2f%s rate %.2f stride %.2f warp %.2f hips y %.3f drop %.3f contact %d%d locked %d%d\n", double(t), clip.c_str(), double(g.clip_time),
                            g.mirrored ? " m" : "", double(g.rate), double(g.stride), double(g.warp), double(ph.y), double(g.pelvis_offset), int(g.contact[0]), int(g.contact[1]),
                            int(g.locked[0]), int(g.locked[1]));
            head_y.push_back(m[size_t(HD)][3].y * 100.0f);
            lean.push_back(std::atan2(-(pn.z - ph.z), pn.y - ph.y) * 57.29578f);
            const float py = joint_yaw(m, H);
            const glm::vec3 sl = glm::vec3(m[size_t(RA)][3]) - glm::vec3(m[size_t(LA)][3]);
            const float cy = joint_yaw(m, S2); (void)sl;
            pel_yaw.push_back(py * 57.29578f);
            chest_yaw.push_back(cy * 57.29578f);
            legs.push_back(py * 57.29578f);
            {
                const glm::vec3 md = a.anim->muzzle_direction();
                rifle_yaw.push_back(std::atan2(md.x, -md.z) * 57.29578f);
                rifle_y.push_back(a.anim->muzzle_position().y * 100.0f);
            }
            {
                const glm::quat hq = glm::quat_cast(glm::mat3(m[size_t(HD)]));
                if (have_head) {
                    const glm::quat dq = glm::inverse(head_prev) * hq;
                    const float ang = 2.0f * std::asin(std::min(glm::length(glm::vec3(dq.x, dq.y, dq.z)), 1.0f)) / dt;
                    head_rate2 += double(ang) * ang; ++nhr;
                }
                head_prev = hq; have_head = true;
            }
            if (!prev.empty())
                for (size_t j = 1; j < loc.size(); ++j) {
                    if (skip[j]) continue;
                    const glm::quat dq = glm::inverse(prev[j].r) * loc[j].r;
                    const float ang = 2.0f * std::asin(std::min(glm::length(glm::vec3(dq.x, dq.y, dq.z)), 1.0f)) / dt;
                    if (ang > peak) { peak = ang; peak_j = names[j]; peak_t = t; }
                }
            prev.assign(loc.begin(), loc.end());
            for (int k = 0; k < 2; ++k) {
                const glm::vec3 w = in.position + glm::vec3(m[size_t(foot[k])][3]);
                const bool on = g.contact[k] && w.y < 0.16f;
                if (on && was_on[k]) {
                    const glm::vec3 dv = w - lastw[k];
                    slid += double(std::sqrt(dv.x * dv.x + dv.z * dv.z)) / double(dt); ++nslid;
                }
                if (on && !was_on[k]) plants[k].push_back(w);
                was_on[k] = on; lastw[k] = w;
            }
        }
        double stride = 0.0; int ns = 0, steps = 0;
        for (int k = 0; k < 2; ++k) {
            steps += int(plants[k].size());
            for (size_t i = 1; i < plants[k].size(); ++i) {
                const glm::vec3 d = plants[k][i] - plants[k][i - 1];
                stride += std::sqrt(double(d.x * d.x + d.z * d.z)); ++ns;
            }
        }
        double mlean = 0, mlegs = 0;
        for (float v : lean) mlean += v;
        for (float v : legs) mlegs += v;
        const float secs = float(n) * dt;
        std::printf("| %s | %.1f | %s | %.1f | %.1f | %.1f | %.2f | %.1f | %.1f | %+.2f | %.1f | %.1f | %.2f | %.2f | %.2f | %.0f %s at %.1f s | %.2f | %.0f |\n",
                    c.name, spd / std::max(n, 1), clip.c_str(), mlean / std::max<size_t>(lean.size(), 1), double(range(hips_y)), double(range(head_y)),
                    std::sqrt(head_rate2 / std::max(nhr, 1)), double(range(pel_yaw)), double(range(chest_yaw)), double(corr(pel_yaw, chest_yaw)),
                    double(range(rifle_yaw)), double(range(rifle_y)), ns ? stride / ns : 0.0, double(steps) / double(secs),
                    nslid ? slid / nslid : 0.0, double(peak), peak_j.c_str(), double(peak_t), double(a.anim->debug().switches - sw0) / double(secs), mlegs / std::max<size_t>(legs.size(), 1));
    }
}

// CONTACT SHEET (vibe_animbench <asset> sheet <clip> <out.png> [frames] [seconds]; 2026-12-07): a clip as stick figures at
// `frames` evenly spaced moments over its length (or the first `seconds`) - front view above, side view (facing left)
// below, the floor and the place the root started marked, the left side blue, the right red, the ghost of the frame
// half a step earlier in grey. Motion cannot be judged in a still; this shows what a clip does without the game.
void sheet(const anim::AnimationSet& set, const char* clip_name, const char* out, int frames, float seconds) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const anim::ClipId id = rt.find_clip(clip_name);
    if (id < 0) { std::fprintf(stderr, "no clip %s\n", clip_name); return; }
    const float dur = seconds > 0.0f ? std::min(seconds, rt.clip(id).duration) : rt.clip(id).duration;
    const auto& sk = rt.skeleton();
    const int J = sk.size();
    auto ctx = rt.create_context(1);
    std::vector<anim::Transform> local(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    const int PW = 220, PH = 300, W = PW * frames, H = PH * 2;
    std::vector<uint8_t> img(size_t(W) * size_t(H) * 3, 0);
    for (size_t i = 0; i < img.size(); i += 3) { img[i] = 246; img[i + 1] = 244; img[i + 2] = 238; }
    auto put = [&](int x, int y, const uint8_t* c) {
        if (x < 0 || y < 0 || x >= W || y >= H) return;
        uint8_t* p = &img[(size_t(y) * size_t(W) + size_t(x)) * 3];
        p[0] = c[0]; p[1] = c[1]; p[2] = c[2];
    };
    auto line = [&](float x0, float y0, float x1, float y1, const uint8_t* c, int th) {
        const int n = int(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0))) + 1;
        for (int i = 0; i <= n; ++i) {
            const float t = float(i) / float(n);
            const int x = int(x0 + (x1 - x0) * t), y = int(y0 + (y1 - y0) * t);
            for (int a = -th; a <= th; ++a) for (int b = -th; b <= th; ++b) put(x + a, y + b, c);
        }
    };
    const uint8_t kL[3] = { 40, 90, 200 }, kR[3] = { 200, 50, 40 }, kC[3] = { 40, 40, 40 }, kG[3] = { 200, 200, 200 }, kF[3] = { 120, 110, 90 }, kSep[3] = { 180, 180, 180 };
    const float scale = 120.0f;      // pixels a metre
    auto side_of = [&](int j) { const std::string& n = sk.names[size_t(j)]; return n.rfind("Left", 0) == 0 ? 0 : n.rfind("Right", 0) == 0 ? 1 : 2; };
    auto skip = [&](int j) {
        const std::string& n = sk.names[size_t(j)];
        for (const char* s : { "Index", "Middle", "Ring", "Pinky", "Thumb", "Lid", "Eye", "Brow", "Jaw" }) if (n.find(s) != std::string::npos) return true;
        return false;
    };
    for (int f = 0; f < frames; ++f) {
        for (int ghost = 1; ghost >= 0; --ghost) {
            const float t = dur * float(f) / float(frames) - (ghost ? dur / float(frames) * 0.5f : 0.0f);
            rt.sample(*ctx, 0, id, t < 0.0f ? t + rt.clip(id).duration : t, local);
            rt.local_to_model(*ctx, local, model);
            for (int view = 0; view < 2; ++view) {
                const float ox = float(f * PW + PW / 2), oy = float(view * PH + PH - 24);
                if (!ghost) {
                    line(float(f * PW + 8), oy, float(f * PW + PW - 8), oy, kF, 0);
                    line(ox, oy - 4, ox, oy + 4, kF, 0);
                    if (f) line(float(f * PW), float(view * PH), float(f * PW), float(view * PH + PH - 1), kSep, 0);
                }
                auto P = [&](int j, float& x, float& y) {
                    const glm::vec3 p(model[size_t(j)][3]);
                    x = ox + (view == 0 ? -p.x : p.z) * scale;      // (front: seen from in front, his right on the left)
                    y = oy - p.y * scale;
                };
                for (int j = 1; j < J; ++j) {
                    const int par = sk.parents[size_t(j)];
                    if (par <= 0 || skip(j)) continue;
                    float x0, y0, x1, y1;
                    P(par, x0, y0); P(j, x1, y1);
                    const int sd = side_of(j);
                    line(x0, y0, x1, y1, ghost ? kG : sd == 0 ? kL : sd == 1 ? kR : kC, ghost ? 0 : 1);
                }
                const int hd = rt.rig()[anim::Role::Head];
                if (hd >= 0 && !ghost) {
                    float x, y; P(hd, x, y);
                    for (int a = 0; a < 24; ++a) { const float w = 6.2831853f * float(a) / 24.0f; line(x + 11.0f * std::cos(w), y - 9.0f + 11.0f * std::sin(w), x + 11.0f * std::cos(w + 0.27f), y - 9.0f + 11.0f * std::sin(w + 0.27f), kC, 0); }
                }
            }
        }
    }
    if (!stbi_write_png(out, W, H, 3, img.data(), W * 3)) std::fprintf(stderr, "could not write %s\n", out);
    else std::printf("%s: %d frames over %.2f s of %s (%.2f s long)\n", out, frames, double(dur), clip_name, double(rt.clip(id).duration));
}

// THE CLOTHES' TEST POSES (vibe_animbench <asset> poses <out.txt>; 2026-12-10, agent "clip"): a fixed set of moments of
// the game's own clips - walking, running, sitting, leaning on the counter, arms up, bowing, talking, shrugging - as the
// canonical skeleton's model turns and places, for tools/character/clip_check.py (skin through clothes, measured in the
// cook without the game). The file is in the repo (tools/character/clip_poses.txt); make it again when the clips change.
// Format: "clippose 1", "joints <n>", per joint "j <name> <parent> <rest x y z>", then per pose "pose <clip> <seconds>"
// and n lines "<qx qy qz qw> <x y z>" (model turn from the rest, model place; the root's x / z at 0).
int clip_poses(const anim::AnimationSet& set, const char* out) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const auto& sk = rt.skeleton();
    const int J = sk.size();
    auto ctx = rt.create_context(1);
    std::vector<anim::Transform> local(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    FILE* f = std::fopen(out, "wb");
    if (!f) { std::fprintf(stderr, "poses: cannot write %s\n", out); return 1; }
    std::fprintf(f, "clippose 1\njoints %d\n", J);
    rt.rest_pose(local);
    rt.local_to_model(*ctx, local, model);
    for (int j = 0; j < J; ++j)
        std::fprintf(f, "j %s %d %.5f %.5f %.5f\n", sk.names[size_t(j)].c_str(), sk.parents[size_t(j)], double(model[size_t(j)][3].x), double(model[size_t(j)][3].y), double(model[size_t(j)][3].z));
    // (clip, moments over its length): what a person in the game does most, and what stretches clothes most
    static const std::pair<const char*, int> kSet[] = {
        { "walk_relaxed", 4 }, { "walk_brisk", 2 }, { "walk_pockets", 2 }, { "hy_sprint_s23", 3 }, { "hy_run_start_s23", 2 },
        { "sit_idle", 2 }, { "sit_down", 2 }, { "bar_sit", 2 }, { "table_eat", 2 }, { "table_talk", 2 },
        { "bar_idle", 2 }, { "bar_talk", 2 }, { "cashier", 2 }, { "wk_mix", 2 }, { "till", 1 },
        { "st_stretch_yawn", 4 }, { "dance_clap_overhead", 3 }, { "ex_jacks", 3 }, { "st_wave", 2 },
        { "st_bow", 3 }, { "wk_pickup", 3 },
        { "grp_talk_a", 3 }, { "grp_talk_b", 3 }, { "grp_laugh", 2 }, { "st_shrug", 5 }, { "st_shrug_b", 3 },
        { "look_crossed", 2 }, { "look_phone", 1 }, { "st_handshake", 2 }, { "drive", 1 } };
    int n = 0;
    for (const auto& [name, k] : kSet) {
        const anim::ClipId id = rt.find_clip(name);
        if (id < 0) { std::fprintf(stderr, "poses: no clip %s (left out)\n", name); continue; }
        const float dur = rt.clip(id).duration;
        for (int i = 0; i < k; ++i) {
            const float t = dur * (float(i) + 0.5f) / float(k);
            rt.sample(*ctx, 0, id, t, local);
            local[0].t.x = local[0].t.z = 0.0f;
            rt.local_to_model(*ctx, local, model);
            std::fprintf(f, "pose %s %.3f\n", name, double(t));
            for (int j = 0; j < J; ++j) {
                const glm::quat q = glm::normalize(glm::quat_cast(glm::mat3(model[size_t(j)])));
                std::fprintf(f, "%.6f %.6f %.6f %.6f %.5f %.5f %.5f\n", double(q.x), double(q.y), double(q.z), double(q.w),
                             double(model[size_t(j)][3].x), double(model[size_t(j)][3].y), double(model[size_t(j)][3].z));
            }
            ++n;
        }
    }
    std::fclose(f);
    std::printf("%s: %d poses of %d joints\n", out, n, J);
    return 0;
}

// THE CLIP AUDIT (vibe_animbench <asset> audit [out.md] [name filter]; 2026-12-08, anim/clip_audit.h): every clip
// sampled frame by frame, measured (feet, joint ranges, pops, seams, shake, shoulders) and the limbs tested against
// the body of every build (the limb guard's shapes fitted to each build's mesh, as people/limb_guard.cpp does in the
// game - the pose put on a build's joints as body_push_pose does). Prints the ranked table (worst first) and a
// summary per source; `out.md` gets the same table.
struct QcharFile { std::vector<std::string> names; std::vector<int> parents; std::vector<glm::vec3> head, tail, pos; std::vector<uint8_t> bone; };
bool read_qchar(const std::string& path, float scale, QcharFile& q) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> b;
    uint8_t buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) b.insert(b.end(), buf, buf + n);
    std::fclose(f);
    if (b.size() < 16 || std::memcmp(b.data(), "QCH1", 4) != 0) return false;
    uint32_t nb = 0, nv = 0;
    std::memcpy(&nb, b.data() + 4, 4);
    std::memcpy(&nv, b.data() + 8, 4);
    if (b.size() < 16 + size_t(nb) * 60 + size_t(nv) * 40) return false;
    for (uint32_t i = 0; i < nb; ++i) {
        const uint8_t* p = b.data() + 16 + size_t(i) * 60;
        char name[33]{};
        std::memcpy(name, p, 32);
        std::string s = name;
        if (const size_t c = s.find(':'); c != std::string::npos) s = s.substr(c + 1);
        int32_t par;
        float h[3], t[3];
        std::memcpy(&par, p + 32, 4); std::memcpy(h, p + 36, 12); std::memcpy(t, p + 48, 12);
        q.names.push_back(s); q.parents.push_back(par);
        q.head.push_back(glm::vec3(h[0], h[1], h[2]) * scale); q.tail.push_back(glm::vec3(t[0], t[1], t[2]) * scale);
    }
    const size_t at = 16 + size_t(nb) * 60;
    for (uint32_t i = 0; i < nv; ++i) {
        const uint8_t* v = b.data() + at + size_t(i) * 40;
        float p[3];
        std::memcpy(p, v, 12);
        q.pos.push_back(glm::vec3(p[0], p[1], p[2]) * scale);
        const uint8_t* bi = v + 32; const uint8_t* w = v + 36;
        int best = 0;
        for (int k = 1; k < 4; ++k) if (w[k] > w[best]) best = k;
        q.bone.push_back(bi[best]);
    }
    return true;
}

std::string source_of(const anim::ClipInfo& c) {
    const std::string& p = c.provenance;
    if (p.rfind("100STYLE", 0) == 0) return "100STYLE";
    if (p.rfind("CMU", 0) == 0) return (c.tags & anim::kTagAction) ? "CMU actions" : "CMU runs";
    if (c.name.rfind("dance_", 0) == 0) return "generated dance";
    if (p.find("loop") != std::string::npos) return "generated loops";
    if (c.name.rfind("hy_", 0) == 0) return "generated loco";
    if (c.name.rfind("bar_", 0) == 0 || c.name == "wk_mix" || c.name == "wk_slice") return "generated (bar, 2nd model)";
    return "generated actions";
}

// THE BUILDS' BODIES (state/people.h kPeopleBuilds): 0 the soldier, 1 slim, 2 heavy, 3..5 women, 6 an average man - the
// barest outfit and a head of the sex, as people/limb_guard.cpp measures them - and 7, 8 the MetaHuman man and woman
// (assets/people_mh, git-ignored: missing in a public clone; engine/mh_people.h). A MetaHuman's own joints (twists,
// metacarpals, the spine's and neck's between) count as the canonical joint they ride on, as in the game.
constexpr int kBenchBuilds = 9;
struct BuildSet {
    anim::limb::BodySpec spec;
    anim::limb::Body limb[kBenchBuilds];
    std::vector<glm::vec3> g[kBenchBuilds];          // the build's canonical joints at rest
    QcharFile body[kBenchBuilds];                     // its body mesh at rest (bone = the strongest, on a canonical joint)
    std::string label[kBenchBuilds];
    int n = 0;
};
// (the two MetaHumans loaded as builds 7 and 8: the shoulders table puts each identity of the cast in turn into 8)
std::string g_bench_mh[2] = { "mh_man", "mh_woman" };
bool g_bench_only_8 = false;      // (the shoulders table: the soldier and build 8 only)
void load_builds(const anim::IAnimationRuntime& rt, std::span<const glm::vec3> rest, BuildSet& bs) {
    const int J = rt.skeleton().size();
    std::string text, why;
    if (FILE* f = std::fopen("assets/character/limb_guard.txt", "rb")) {
        char buf[4096];
        for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, n);
        std::fclose(f);
    }
    QcharFile sold;
    const int hips = rt.rig()[anim::Role::Hips];
    if (text.empty() || !anim::limb::parse_spec(text, bs.spec, &why) || !read_qchar("assets/character/soldier_fp.qchar", 1.0f, sold) || hips < 0) {
        std::fprintf(stderr, "builds: no limb spec / soldier file (run from the repo root): no bodies\n");
        return;
    }
    const float scale = rest[size_t(hips)].y / std::max(sold.head[size_t(hips)].y, 0.1f);
    static const char* kLabel[kBenchBuilds] = { "soldier", "slim", "heavy", "woman", "slender", "curvy", "average man", "MH man", "MH woman" };
    for (int b = 0; b < kBenchBuilds; ++b) {
        bs.label[b] = kLabel[b];
        if (g_bench_only_8 && b > 0 && b < 8) continue;
        const bool woman = (b >= 3 && b < 6) || b == 8;
        const int mh = b >= 7 ? b - 7 : -1;
        const std::string dir = mh >= 0 ? "assets/people_mh/" : "assets/character/";
        const std::string who = mh >= 0 ? g_bench_mh[mh] : std::string();
        const std::string body = mh >= 0 ? who + "_body_lod1.qchar" : b == 0 ? "soldier_fp_lod1.qchar" : std::string("people_body_") + (woman ? "bikini" : "swim") + "_b" + std::to_string(b) + "_lod1.qchar";
        const std::string head = mh >= 0 ? who + "_head_lod1.qchar" : woman ? "people_head_8_lod1.qchar" : "soldier_head_lod1.qchar";
        QcharFile qb, qh;
        if (!read_qchar(dir + body, scale, qb) || !read_qchar(dir + head, scale, qh) || int(qb.head.size()) < J) {
            std::fprintf(stderr, "builds: build %d not read (%s%s)\n", b, dir.c_str(), body.c_str());
            continue;
        }
        if (mh >= 0) {
            mhp::Rig rig;
            std::string rt_text;
            if (FILE* f = std::fopen((dir + who + ".rig").c_str(), "rb")) {
                char buf[4096];
                for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) rt_text.append(buf, n);
                std::fclose(f);
            }
            if (!mhp::parse_rig(rt_text, rig, &why)) { std::fprintf(stderr, "builds: %s.rig: %s\n", who.c_str(), why.c_str()); continue; }
            for (QcharFile* q : { &qb, &qh })
                for (uint8_t& v : q->bone) {
                    if (v < J) continue;
                    int to = 44;      // (Head)
                    for (const mhp::Extra& e : rig.extras) if (e.row == int(v)) { to = e.kind == mhp::Kind::Slerp && e.t > 0.5f ? e.b : e.a; break; }
                    v = uint8_t(to);
                }
            for (QcharFile* q : { &qb, &qh }) { q->names.resize(size_t(J)); q->parents.resize(size_t(J)); q->head.resize(size_t(J)); q->tail.resize(size_t(J)); }
            // (the files' tails are their heads: the soldier's bone directions, as the game's limb guard takes them)
            for (int j = 0; j < J; ++j) qb.tail[size_t(j)] = qb.head[size_t(j)] + (sold.tail[size_t(j)] - sold.head[size_t(j)]) * scale;
        } else if (int(qb.head.size()) != J) { std::fprintf(stderr, "builds: build %d: %zu bones\n", b, qb.head.size()); continue; }
        const anim::limb::MeshView mv[2] = { { qb.pos, qb.bone }, { qh.pos, qh.bone } };
        const anim::limb::Skeleton lsk{ qb.names, qb.parents, qb.head, qb.tail };
        if (!anim::limb::fit_body(bs.spec, mv, lsk, bs.limb[b], &why)) { std::fprintf(stderr, "builds: build %d: %s\n", b, why.c_str()); continue; }
        bs.g[b] = qb.head;
        bs.body[b] = std::move(qb);
        ++bs.n;
        std::vector<glm::mat3> I(static_cast<size_t>(J), glm::mat3(1.0f));
        std::fprintf(stderr, "builds: %d %-11s at rest: deepest %.1f cm\n", b, kLabel[b], double(anim::limb::deepest(bs.limb[b], I, bs.g[b], anim::limb::World{})) * 100.0);
    }
}

// The pose of the canonical skeleton (R, P: model rotation from rest and position) put on a build's joints g, as
// player_body.cpp body_push_pose does: each joint carried by its parent's turn along the build's own bone.
void pose_on_build(std::span<const int> parents, std::span<const glm::vec3> rest, std::span<const glm::vec3> g, std::span<const glm::mat3> R,
                   std::span<const glm::vec3> P, std::span<glm::vec3> Pb) {
    for (size_t j = 0; j < P.size(); ++j) {
        const int p = parents[j];
        if (p < 0) { Pb[j] = P[j] + R[j] * (g[j] - rest[j]); continue; }
        const glm::vec3 beyond = P[j] - P[size_t(p)] - R[size_t(p)] * (rest[j] - rest[size_t(p)]);
        Pb[j] = Pb[size_t(p)] + R[size_t(p)] * (g[j] - g[size_t(p)]) + beyond;
    }
}

// THE BUILDS TABLE (vibe_animbench <asset> builds [out.md] [name filter]; 2026-12-08, agent "mh2": MetaHuman stage 2):
// every clip on every build's own body, measured per BUILD - what changes with the body, not with the clip:
//   feet      a foot near the floor in the clip (ankle < 5 cm over its rest height): how far the build's ankle is over
//             (+) or under (-) where the clip has it, against its own rest height (leg proportions) - cm, mean |e|, p95
//   seat      seated (hips low, trunk upright): the lowest point of the build's pelvis and thighs against the
//             soldier's in the same pose (+ the build hovers over the seat, - it sinks into it)
//   lying     trunk level: the lowest point of the back against the soldier's
//   hands     hands of the bar / carry / hold / box / drive clips: the wrist away from the clip's (cm, 3-D; what reaches a
//             counter, a box, a wheel the clip was made for)
//   limbs     the limb guard's depth (any limb in the body), mean over clips and clips > 1 cm
//   sizes     the limb guard's measured flesh (chest, upper arm, thigh) and the share of the skin inside the light's
//             capsules (engine/people_caps.h with the build's girth: a capsule poking out of the skin)
// THE TWISTS (vibe_animbench <asset> twist; 2026-12-08, agent "mh2"): how far each limb bone is turned about its own axis
// against its parent over all clips (mean and 95th percentile of |twist|, degrees) - where the clips keep the forearm's
// roll (in the forearm against the upper arm, or in the hand against the forearm) decides how a body with twist joints
// (the MetaHumans: engine/mh_people.h) has to share it out.
void twist_table(const anim::AnimationSet& set) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const anim::SkeletonDef& sk = rt.skeleton();
    const int J = sk.size();
    auto ctx = rt.create_context(1);
    std::vector<anim::Transform> local(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    std::vector<glm::vec3> rest(static_cast<size_t>(J));
    rt.rest_pose(local);
    rt.local_to_model(*ctx, local, model);
    for (int j = 0; j < J; ++j) rest[size_t(j)] = glm::vec3(model[size_t(j)][3]);
    auto bone = [&](const char* n) { for (int j = 0; j < J; ++j) if (sk.names[size_t(j)] == n) return j; return -1; };
    struct T { const char* name; int b, child; std::vector<float> v; };
    T ts[] = { { "LeftArm", bone("LeftArm"), bone("LeftForeArm"), {} }, { "LeftForeArm", bone("LeftForeArm"), bone("LeftHand"), {} },
               { "LeftHand (on the forearm's axis)", bone("LeftHand"), bone("LeftHand"), {} }, { "LeftUpLeg", bone("LeftUpLeg"), bone("LeftLeg"), {} },
               { "LeftLeg", bone("LeftLeg"), bone("LeftFoot"), {} }, { "LeftFoot (on the shin's axis)", bone("LeftFoot"), bone("LeftFoot"), {} },
               { "Neck", bone("Neck"), bone("Head"), {} }, { "Head (on the neck's axis)", bone("Head"), bone("Head"), {} } };
    for (int c = 0; c < rt.num_clips(); ++c) {
        const anim::ClipInfo& ci = rt.clip(c);
        const int F = std::max(2, int(std::lround(ci.duration * ci.sample_rate)) + 1);
        for (int f = 0; f < F; f += 2) {
            rt.sample(*ctx, 0, c, std::min(float(f) / ci.sample_rate, ci.duration), local);
            rt.local_to_model(*ctx, local, model);
            for (T& t : ts) {
                const int p = sk.parents[size_t(t.b)];
                // (a hand / foot / head: about its parent's bone - the roll it adds there)
                const glm::vec3 ax = t.child != t.b ? rest[size_t(t.child)] - rest[size_t(t.b)] : rest[size_t(t.b)] - rest[size_t(p)];
                const glm::quat rel = glm::quat_cast(glm::transpose(glm::mat3(model[size_t(p)])) * glm::mat3(model[size_t(t.b)]));
                float sw = 0.0f, tw = 0.0f;
                anim::audit::swing_twist(rel, glm::normalize(ax), sw, tw);
                t.v.push_back(std::fabs(tw));
            }
        }
    }
    std::printf("| bone | mean |twist| deg | p95 | p99 |\n|---|---:|---:|---:|\n");
    for (T& t : ts) {
        std::sort(t.v.begin(), t.v.end());
        double s = 0; for (float x : t.v) s += x;
        std::printf("| %s | %.1f | %.1f | %.1f |\n", t.name, s / double(t.v.size()), double(t.v[t.v.size() * 95 / 100]), double(t.v[t.v.size() * 99 / 100]));
    }
}

int builds_table(const anim::AnimationSet& set, const char* out_md, const char* filter, bool fit) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const anim::SkeletonDef& sk = rt.skeleton();
    const int J = sk.size();
    auto ctx = rt.create_context(1);
    std::vector<anim::Transform> local(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    std::vector<glm::vec3> rest(static_cast<size_t>(J));
    rt.rest_pose(local);
    rt.local_to_model(*ctx, local, model);
    for (int j = 0; j < J; ++j) rest[size_t(j)] = glm::vec3(model[size_t(j)][3]);
    BuildSet bs;
    load_builds(rt, rest, bs);
    if (!bs.n || !bs.limb[0].ok) { std::fprintf(stderr, "builds: the soldier's body is needed\n"); return 1; }
    auto bone = [&](const char* n) { for (int j = 0; j < J; ++j) if (sk.names[size_t(j)] == n) return j; return -1; };
    const int hips = bone("Hips"), neck = bone("Neck"), foot[2] = { bone("LeftFoot"), bone("RightFoot") }, hand[2] = { bone("LeftHand"), bone("RightHand") };
    std::vector<uint8_t> low_bone(static_cast<size_t>(J), 0), back_bone(static_cast<size_t>(J), 0);
    for (const char* n : { "Hips", "LeftUpLeg", "RightUpLeg" }) low_bone[size_t(bone(n))] = 1;
    for (const char* n : { "Hips", "Spine", "Spine1", "Spine2", "Neck" }) back_bone[size_t(bone(n))] = 1;
    struct Acc {
        std::vector<float> foot, seat, lie, hands, limb, guard_move, guard_left;      // (guard_move: how far the limb guard takes the wrists, the frame's larger)
        int limb_bad = 0;
        std::map<std::string, int> what;
        std::string foot_worst, seat_worst, hands_worst, limb_worst; float fw = 0, sw = 0, hw = 0, lw = 0;
    } acc[kBenchBuilds];
    std::vector<glm::mat3> R(static_cast<size_t>(J));
    std::vector<glm::vec3> P(static_cast<size_t>(J));
    std::vector<std::vector<glm::vec3>> Pb(kBenchBuilds, std::vector<glm::vec3>(static_cast<size_t>(J)));
    std::vector<std::vector<glm::mat3>> Rb(kBenchBuilds);
    const build_fit::Limb legs[2] = { { bone("LeftUpLeg"), bone("LeftLeg"), foot[0] }, { bone("RightUpLeg"), bone("RightLeg"), foot[1] } };
    const build_fit::Limb arms[2] = { { bone("LeftArm"), bone("LeftForeArm"), hand[0] }, { bone("RightArm"), bone("RightForeArm"), hand[1] } };
    std::vector<int> below[4];
    for (int j = 0; j < J; ++j)
        for (int k = 0; k < 4; ++k) {
            const int e = k < 2 ? legs[k].end : arms[k - 2].end;
            for (int x = sk.parents[size_t(j)]; x >= 0; x = sk.parents[size_t(x)]) if (x == e) { below[k].push_back(j); break; }
        }
    build_fit::Limbs fl{ { legs[0], legs[1] }, { arms[0], arms[1] }, { below[0], below[1], below[2], below[3] } };
    // (a free arm round each body's own trunk - build_fit.h Trunk, as player_body.cpp body_push_pose; VIBE_NO_ARM_CLEAR=1: without)
    std::vector<build_fit::Trunk> trunks(kBenchBuilds);
    const bool arm_clear = !std::getenv("VIBE_NO_ARM_CLEAR");
    fl.spine = bone("Spine"); fl.chest = bone("Spine2");
    for (int b = 0; b < kBenchBuilds; ++b) {
        if (!bs.limb[b].ok || bs.limb[b].parts < 3 || fl.spine < 0 || fl.chest < 0) continue;
        glm::vec3 c[3]; float hw[3], hd[3];
        for (int i = 0; i < 3; ++i) { c[i] = bs.limb[b].rest[i].c; hw[i] = bs.limb[b].rest[i].h[0] + bs.limb[b].rest[i].r; hd[i] = bs.limb[b].rest[i].r; }
        trunks[size_t(b)] = build_fit::trunk_of(c, hw, hd, bs.g[b][size_t(hips)], bs.g[b][size_t(fl.spine)], bs.g[b][size_t(fl.chest)], bs.g[b][size_t(neck)]);
    }
    int clips = 0;
    for (int c = 0; c < rt.num_clips(); ++c) {
        const anim::ClipInfo& ci = rt.clip(c);
        if (filter && ci.name.find(filter) == std::string::npos) continue;
        ++clips;
        const bool contact_hands = ci.name.find("bar") != std::string::npos || ci.name.find("carry") != std::string::npos || ci.name.find("hold") != std::string::npos ||
                                   ci.name.find("box") != std::string::npos || ci.name.find("drive") != std::string::npos || ci.name.find("wheel") != std::string::npos;
        const int F = std::max(2, int(std::lround(ci.duration * ci.sample_rate)) + 1);
        float clip_limb[kBenchBuilds] = {};
        std::string clip_what[kBenchBuilds];
        for (int f = 0; f < F; ++f) {
            rt.sample(*ctx, 0, c, std::min(float(f) / ci.sample_rate, ci.duration), local);
            local[0].t.x = local[0].t.z = 0.0f;
            rt.local_to_model(*ctx, local, model);
            for (int j = 0; j < J; ++j) { R[size_t(j)] = glm::mat3(model[size_t(j)]); P[size_t(j)] = glm::vec3(model[size_t(j)][3]); }
            const glm::vec3 up_v = P[size_t(neck)] - P[size_t(hips)];
            const float upright = up_v.y / std::max(glm::length(up_v), 1e-4f);
            const bool seated = P[size_t(hips)].y < 0.72f * rest[size_t(hips)].y && upright > 0.6f;
            const bool lying = upright < 0.35f && P[size_t(hips)].y < 0.6f * rest[size_t(hips)].y;
            float low0 = 0.0f;
            for (int b = 0; b < kBenchBuilds; ++b) {
                if (!bs.limb[b].ok) continue;
                pose_on_build(sk.parents, rest, bs.g[b], R, P, Pb[size_t(b)]);
                std::vector<glm::mat3>& Rq = Rb[size_t(b)];
                Rq = R;
                if (fit) {
                    const float hw[2] = { contact_hands ? 1.0f : 0.0f, contact_hands ? 1.0f : 0.0f };
                    build_fit::Limbs flb = fl;
                    if (arm_clear && b > 0) { flb.trunk_clip = &trunks[0]; flb.trunk_own = &trunks[size_t(b)]; }
                    build_fit::fit_pose(Rq, Pb[size_t(b)], P, rest, bs.g[b], flb, hw);
                }
                const std::vector<glm::vec3>& g = bs.g[b];
                const std::vector<glm::vec3>& Q = Pb[size_t(b)];
                Acc& a = acc[b];
                for (int s = 0; s < 2; ++s) {
                    const float hc = P[size_t(foot[s])].y - rest[size_t(foot[s])].y;
                    if (hc > 0.05f) continue;
                    const float e = (Q[size_t(foot[s])].y - g[size_t(foot[s])].y) - hc;
                    a.foot.push_back(e);
                    if (std::fabs(e) > a.fw) { a.fw = std::fabs(e); a.foot_worst = ci.name; }
                }
                if (seated || lying) {
                    const std::vector<uint8_t>& sel = seated ? low_bone : back_bone;
                    float low = 1e9f;
                    const QcharFile& m = bs.body[b];
                    for (size_t v = 0; v < m.pos.size(); ++v) {
                        const int bb = m.bone[v];
                        if (bb >= J || !sel[size_t(bb)]) continue;
                        low = std::min(low, (Rq[size_t(bb)] * (m.pos[v] - g[size_t(bb)]) + Q[size_t(bb)]).y);
                    }
                    if (b == 0) low0 = low;
                    else {
                        const float d = low - low0;
                        (seated ? a.seat : a.lie).push_back(d);
                        if (seated && std::fabs(d) > a.sw) { a.sw = std::fabs(d); a.seat_worst = ci.name; }
                    }
                }
                if (contact_hands)
                    for (int s = 0; s < 2; ++s) {
                        const float d = glm::distance(Q[size_t(hand[s])], P[size_t(hand[s])]);
                        a.hands.push_back(d);
                        if (d > a.hw) { a.hw = d; a.hands_worst = ci.name; }
                    }
                {      // the guard's own work on this pose: how far it moves the wrists (a crossing it has to undo lifts them)
                    float mv = 0.0f;
                    if (anim::limb::deepest(bs.limb[b], Rq, Q, anim::limb::World{}) > 0.002f) {
                        std::vector<glm::mat3> R2 = Rq; std::vector<glm::vec3> P2 = Q;
                        anim::limb::guard_pose(bs.limb[b], R2, P2, anim::limb::World{});
                        for (int s = 0; s < 2; ++s) mv = std::max(mv, glm::distance(P2[size_t(hand[s])], Q[size_t(hand[s])]));
                        a.guard_left.push_back(anim::limb::deepest(bs.limb[b], R2, P2, anim::limb::World{}));
                    }
                    a.guard_move.push_back(mv);
                }
                if (const float dl = anim::limb::deepest(bs.limb[b], Rq, Q, anim::limb::World{}); dl > clip_limb[b]) {
                    clip_limb[b] = dl;
                    if (dl > 0.01f) {      // (what is in what, at the deepest)
                        std::vector<glm::mat3> R2 = Rq; std::vector<glm::vec3> P2 = Q;
                        anim::limb::Stats st;
                        anim::limb::guard_pose(bs.limb[b], R2, P2, anim::limb::World{}, &st);
                        static const char* kLimb[4] = { "arm L", "arm R", "leg L", "leg R" };
                        clip_what[b] = std::string(st.what_limb >= 0 && st.what_limb < 4 ? kLimb[st.what_limb] : "?") + " in " +
                                       (st.what_in >= 0 && size_t(st.what_in) < bs.spec.parts.size() ? bs.spec.parts[size_t(st.what_in)].name : std::string("?"));
                    }
                }
            }
        }
        for (int b = 0; b < kBenchBuilds; ++b) {
            if (!bs.limb[b].ok) continue;
            acc[b].limb.push_back(clip_limb[b]);
            acc[b].limb_bad += clip_limb[b] > 0.01f;
            if (clip_limb[b] > 0.01f) acc[b].what[clip_what[b]]++;
            if (clip_limb[b] > acc[b].lw) { acc[b].lw = clip_limb[b]; acc[b].limb_worst = ci.name; }
        }
    }
    auto mean_abs = [](const std::vector<float>& v) { double s = 0; for (float x : v) s += std::fabs(x); return v.empty() ? 0.0 : s / double(v.size()); };
    auto mean = [](const std::vector<float>& v) { double s = 0; for (float x : v) s += x; return v.empty() ? 0.0 : s / double(v.size()); };
    auto p95 = [](std::vector<float> v) { for (float& x : v) x = std::fabs(x); if (v.empty()) return 0.0; std::sort(v.begin(), v.end()); return double(v[v.size() * 95 / 100]); };
    std::string md;
    char line[1400];
    std::snprintf(line, sizeof(line), "%d clips%s\n\n| build | feet: ankle off cm, mean abs / p95 / worst (clip) | seat: low point vs soldier cm, mean / p95 abs (worst clip) | lying: back vs soldier cm, mean | contact hands off cm, mean / p95 (worst clip) | limb in body: mean cm / clips > 1 cm (worst clip, cm) |\n|---|---|---|---|---|---|\n",
                  clips, filter ? (std::string(" matching ") + filter).c_str() : "");
    md += line;
    for (int b = 0; b < kBenchBuilds; ++b) {
        const Acc& a = acc[b];
        if (!bs.limb[b].ok) continue;
        std::snprintf(line, sizeof(line), "| %d %s | %.1f / %.1f / %.1f (%s) | %+.1f / %.1f (%s) | %+.1f | %.1f / %.1f (%s) | %.2f / %d (%s, %.1f) |\n", b, bs.label[b].c_str(),
                      mean_abs(a.foot) * 100.0, p95(a.foot) * 100.0, double(a.fw) * 100.0, a.foot_worst.c_str(), mean(a.seat) * 100.0, p95(a.seat) * 100.0, a.seat_worst.c_str(),
                      mean(a.lie) * 100.0, mean_abs(a.hands) * 100.0, p95(a.hands) * 100.0, a.hands_worst.c_str(), mean(a.limb) * 100.0, a.limb_bad, a.limb_worst.c_str(), double(a.lw) * 100.0);
        md += line;
    }
    // sizes: the limb guard's flesh, the light's capsules
    md += "\n| build | chest w x d cm | belly w x d cm | upper arm r cm | forearm r | thigh r | shin r | girth | skin inside the light's capsules % |\n|---|---|---|---:|---:|---:|---:|---:|---:|\n";
    namespace pk = people_caps;
    for (int b = 0; b < kBenchBuilds; ++b) {
        const anim::limb::Body& B = bs.limb[b];
        if (!B.ok) continue;
        std::array<glm::vec3, pk::kJoints> jt{};
        const std::vector<glm::vec3>& g = bs.g[b];
        for (int k = 0; k < pk::kJoints; ++k) {
            const int j = bone(std::string(pk::kJointBone[k]).c_str());
            jt[size_t(k)] = k == pk::HeadTop ? bs.body[0].tail[size_t(j)] : g[size_t(j)];      // (the head's top: the soldier's, as people_caps.cpp)
        }
        const auto caps = pk::capsules(jt, pk::girth(b));
        int in = 0;
        const QcharFile& m = bs.body[b];
        for (const glm::vec3& v : m.pos)
            for (const pk::Capsule& cp : caps) {
                const glm::vec3 ab = cp.b - cp.a;
                const float t = glm::dot(ab, ab) > 1e-10f ? std::clamp(glm::dot(v - cp.a, ab) / glm::dot(ab, ab), 0.0f, 1.0f) : 0.0f;
                if (glm::distance(v, cp.a + ab * t) < cp.r) { ++in; break; }
            }
        std::snprintf(line, sizeof(line), "| %d %s | %.0f x %.0f | %.0f x %.0f | %.1f | %.1f | %.1f | %.1f | %.2f | %.1f |\n", b, bs.label[b].c_str(),
                      200.0 * (B.rest[2].h[0] + B.rest[2].r), 200.0 * B.rest[2].r, 200.0 * (B.rest[1].h[0] + B.rest[1].r), 200.0 * B.rest[1].r,
                      100.0 * B.rest[5].r, 100.0 * B.rest[6].r, 100.0 * B.rest[11].r, 100.0 * B.rest[12].r, double(pk::girth(b)), 100.0 * double(in) / double(std::max<size_t>(m.pos.size(), 1)));
        md += line;
    }
    md += "\n| build | the limb guard moves the wrists (every frame): mean / p95 / max cm | a limb left in after it (frames it worked on): mean / p95 cm |\n|---|---|---|\n";
    for (int b = 0; b < kBenchBuilds; ++b) {
        if (!bs.limb[b].ok) continue;
        std::vector<float> v = acc[b].guard_move, lv = acc[b].guard_left;
        std::sort(v.begin(), v.end());
        std::sort(lv.begin(), lv.end());
        std::snprintf(line, sizeof(line), "| %d %s | %.1f / %.1f / %.1f | %.0f / %.0f | %.2f / %.1f |\n", b, bs.label[b].c_str(), mean(v) * 100.0,
                      v.empty() ? 0.0 : double(v[v.size() * 95 / 100]) * 100.0, v.empty() ? 0.0 : double(v.back()) * 100.0,
                      mean(lv) * 100.0, lv.empty() ? 0.0 : double(lv[lv.size() * 95 / 100]) * 100.0);
        md += line;
    }
    md += "\n| build | limb in body > 1 cm: in what (clips) |\n|---|---|\n";
    for (int b = 0; b < kBenchBuilds; ++b) {
        if (!bs.limb[b].ok) continue;
        std::vector<std::pair<int, std::string>> w;
        for (const auto& [k, v] : acc[b].what) w.push_back({ v, k });
        std::sort(w.rbegin(), w.rend());
        std::string s;
        for (size_t i = 0; i < w.size() && i < 6; ++i) s += (i ? ", " : "") + w[i].second + " (" + std::to_string(w[i].first) + ")";
        md += "| " + std::to_string(b) + " " + bs.label[b] + " | " + s + " |\n";
    }
    std::printf("%s", md.c_str());
    if (out_md) if (FILE* f = std::fopen(out_md, "wb")) { std::fwrite(md.data(), 1, md.size(), f); std::fclose(f); }
    return 0;
}

int audit_table(const anim::AnimationSet& set, const char* out_md, const char* filter) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const anim::SkeletonDef& sk = rt.skeleton();
    const int J = sk.size();
    auto ctx = rt.create_context(1);
    std::vector<anim::Transform> local(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    std::vector<glm::vec3> rest(static_cast<size_t>(J));
    {
        rt.rest_pose(local);
        rt.local_to_model(*ctx, local, model);
        for (int j = 0; j < J; ++j) rest[size_t(j)] = glm::vec3(model[size_t(j)][3]);
    }
    // ---- the builds' bodies for the limb test ----
    BuildSet bs;
    load_builds(rt, rest, bs);
    anim::limb::Body (&bodies)[kBenchBuilds] = bs.limb;
    std::vector<glm::vec3> (&build_joints)[kBenchBuilds] = bs.g;
    const int nbodies = bs.n;
    const anim::limb::BodySpec& spec = bs.spec;
    // ---- every clip ----
    std::vector<anim::audit::ClipAudit> rows;
    std::vector<std::string> srcs;
    std::vector<glm::mat3> R(static_cast<size_t>(J));
    std::vector<glm::vec3> Pb(static_cast<size_t>(J));
    for (int c = 0; c < rt.num_clips(); ++c) {
        const anim::ClipInfo& ci = rt.clip(c);
        if (filter && ci.name.find(filter) == std::string::npos) continue;
        anim::audit::PoseTrack tr;
        tr.rate = ci.sample_rate;
        const int F = std::max(2, int(std::lround(ci.duration * ci.sample_rate)) + 1);
        float limb = 0.0f; int limb_frames = 0, limb_build = -1;
        std::string limb_what;
        for (int f = 0; f < F; ++f) {
            rt.sample(*ctx, 0, c, std::min(float(f) / ci.sample_rate, ci.duration), local);
            rt.local_to_model(*ctx, local, model);
            tr.push(model);
            if (!nbodies) continue;
            for (int j = 0; j < J; ++j) R[size_t(j)] = glm::mat3(model[size_t(j)]);
            float deep = 0.0f; int db = -1;
            for (int b = 0; b < kBenchBuilds; ++b) {
                if (!bodies[b].ok) continue;
                const std::vector<glm::vec3>& g = build_joints[b];
                for (int j = 0; j < J; ++j) {      // (the soldier's pose on this build's joints: body_push_pose)
                    const int p = sk.parents[size_t(j)];
                    const glm::vec3 P = glm::vec3(model[size_t(j)][3]);
                    if (p < 0) { Pb[size_t(j)] = P + R[size_t(j)] * (g[size_t(j)] - rest[size_t(j)]); continue; }
                    const glm::vec3 beyond = P - glm::vec3(model[size_t(p)][3]) - R[size_t(p)] * (rest[size_t(j)] - rest[size_t(p)]);
                    Pb[size_t(j)] = Pb[size_t(p)] + R[size_t(p)] * (g[size_t(j)] - g[size_t(p)]) + beyond;
                }
                const float d = anim::limb::deepest(bodies[b], R, Pb, anim::limb::World{});
                if (d > deep) { deep = d; db = b; }
                if (d > limb && d > 0.01f) {      // (what is in what, at the deepest)
                    std::vector<glm::mat3> R2 = R; std::vector<glm::vec3> P2 = Pb;
                    anim::limb::Stats st;
                    anim::limb::guard_pose(bodies[b], R2, P2, anim::limb::World{}, &st);
                    static const char* kLimb[4] = { "arm L", "arm R", "leg L", "leg R" };
                    limb_what = std::string(st.what_limb >= 0 && st.what_limb < 4 ? kLimb[st.what_limb] : "?") + " in " +
                                (st.what_in >= 0 && size_t(st.what_in) < spec.parts.size() ? spec.parts[size_t(st.what_in)].name : std::string("?"));
                }
            }
            if (deep > limb) { limb = deep; limb_build = db; }
            limb_frames += deep > 0.01f;
        }
        anim::audit::ClipAudit a = anim::audit::audit_track(tr, rt.rig(), sk.parents, rest);
        a.name = ci.name;
        a.limb_cm = limb * 100.0f;
        a.limb_share = float(limb_frames) / float(F);
        a.limb_build = limb_build;
        a.limb_what = limb_what;
        a.loop_played = (ci.tags & anim::kTagAction) && !anim::audit::played_once(ci.name);
        anim::audit::score(a);
        if (!a.pop_joint.empty() && a.pop_joint[0] == 'j') {
            const int j = std::atoi(a.pop_joint.c_str() + 1);
            const size_t at = a.pop_joint.find(' ');
            a.pop_joint = sk.names[size_t(j)] + (at == std::string::npos ? std::string() : a.pop_joint.substr(at));
        }
        rows.push_back(a);
        srcs.push_back(source_of(ci));
    }
    std::vector<size_t> order(rows.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t x, size_t y) { return rows[x].score > rows[y].score; });
    std::string md;
    char line[1024];
    std::snprintf(line, sizeof(line), "| # | clip | source | score | worst | skate cm/s (p95) | sink cm | hover %% | joint past range (%% frames) | pops (deg, where) | seam deg/cm | jitter hips/head mm | shrug cm | T/A %% | limb in body cm (%% frames, build) | lean deg | turn deg |\n"
                                      "|---:|---|---|---:|---|---|---:|---:|---|---|---|---|---:|---:|---|---:|---:|\n");
    md += line;
    int rank = 0;
    for (size_t i : order) {
        const anim::audit::ClipAudit& a = rows[i];
        std::snprintf(line, sizeof(line), "| %d | %s | %s | %.2f | %s | %.1f (%.1f) | %.1f | %.0f | %s (%.0f) | %d (%.0f %s) | %s%.0f / %.1f | %.2f / %.2f | %.1f | %.0f | %.1f (%.0f, b%d %s) | %.0f | %.0f |\n",
                      ++rank, a.name.c_str(), srcs[i].c_str(), double(a.score), a.worst.empty() ? "-" : a.worst.c_str(), double(a.skate_cms), double(a.skate_p95_cms),
                      double(a.sink_cm), double(a.float_share * 100.0f), a.worst_limit.empty() ? "-" : a.worst_limit.c_str(), double(a.limit_share * 100.0f), a.pops,
                      double(a.pop_deg), a.pop_joint.c_str(), a.loop_played ? "" : "(once) ", double(a.seam_deg), double(a.seam_cm), double(a.hips_jitter_mm),
                      double(a.head_jitter_mm), double(a.shrug_cm), double(a.tpose_share * 100.0f), double(a.limb_cm), double(a.limb_share * 100.0f), a.limb_build, a.limb_what.c_str(),
                      double(a.lean_deg), double(a.turn_deg));
        md += line;
    }
    // per source: means, and how many clips have each defect
    struct Sum { int n = 0, bad = 0, skate = 0, ranges = 0, pops = 0, seam = 0, limb = 0, shrug = 0, sink = 0, hover = 0, pop_n = 0; double score = 0, sk = 0, lb = 0, jh = 0, jd = 0, rf = 0; };
    std::vector<std::pair<std::string, Sum>> sums;
    for (size_t i = 0; i < rows.size(); ++i) {
        auto it = std::find_if(sums.begin(), sums.end(), [&](const auto& s) { return s.first == srcs[i]; });
        if (it == sums.end()) { sums.push_back({ srcs[i], Sum{} }); it = sums.end() - 1; }
        Sum& s = it->second;
        const anim::audit::ClipAudit& a = rows[i];
        ++s.n; s.score += a.score; s.sk += a.skate_cms; s.lb += a.limb_cm;
        s.pop_n += a.pops; s.jh += a.hips_jitter_mm; s.jd += a.head_jitter_mm; s.rf += a.limit_share;
        s.bad += a.score >= 1.0f; s.skate += a.planted_share > 0.05f && a.skate_cms > 3.0f; s.ranges += a.limit_share > 0.0f; s.pops += a.pops > 0;
        s.seam += a.loop_played && (a.seam_deg > 6.0f || a.seam_cm > 2.0f); s.limb += a.limb_cm > 1.0f; s.shrug += a.shrug_cm > 3.0f;
        s.sink += a.sink_cm > 2.0f; s.hover += a.float_share > 0.0f;
    }
    md += "\n| source | clips | mean score | score >= 1 | skate > 3 cm/s | joint past range | pops | loop seam | limb in body > 1 cm | shrug > 3 cm | sink > 2 cm | hovers | mean skate cm/s | mean limb cm | pops (all) | mean frames past range % | mean jitter hips / head mm |\n|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
    for (const auto& [name, s] : sums) {
        std::snprintf(line, sizeof(line), "| %s | %d | %.2f | %d | %d | %d | %d | %d | %d | %d | %d | %d | %.1f | %.1f | %d | %.1f | %.2f / %.2f |\n", name.c_str(), s.n, s.score / s.n, s.bad, s.skate, s.ranges,
                      s.pops, s.seam, s.limb, s.shrug, s.sink, s.hover, s.sk / s.n, s.lb / s.n, s.pop_n, 100.0 * s.rf / s.n, s.jh / s.n, s.jd / s.n);
        md += line;
    }
    std::printf("%s", md.c_str());
    std::printf("\n%zu clips, %d build bodies for the limb test\n", rows.size(), nbodies);
    if (out_md) {
        if (FILE* f = std::fopen(out_md, "wb")) { std::fwrite(md.data(), 1, md.size(), f); std::fclose(f); }
    }
    return 0;
}

// THE RUN-TIME JOINT CLAMP'S COST (vibe_animbench <asset> limits; 2026-12-08, anim/joint_limits.h): every frame of every clip
// put on each build's joints and clamped as player_body.cpp body_push_pose does it (model mat3 -> quaternions, the clamp
// with the run-time table, back to mat3 when it changed) - microseconds per person and how many poses it changed.
int limits_cost(const anim::AnimationSet& set) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const anim::SkeletonDef& sk = rt.skeleton();
    const int J = sk.size();
    auto ctx = rt.create_context(1);
    std::vector<anim::Transform> local(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    std::vector<glm::vec3> rest(static_cast<size_t>(J));
    rt.rest_pose(local);
    rt.local_to_model(*ctx, local, model);
    for (int j = 0; j < J; ++j) rest[size_t(j)] = glm::vec3(model[size_t(j)][3]);
    BuildSet bs;
    load_builds(rt, rest, bs);
    const anim::limits::Joints jt = anim::limits::joints_of(rt.rig());
    const anim::limits::Table T = anim::limits::runtime_table();
    anim::limits::Scratch scratch;
    std::vector<glm::mat3> R(static_cast<size_t>(J)), R0(static_cast<size_t>(J));
    std::vector<glm::vec3> P(static_cast<size_t>(J)), Pb(static_cast<size_t>(J));
    std::vector<glm::quat> q(static_cast<size_t>(J));
    double us = 0.0, us_changed = 0.0;
    long poses = 0, changed = 0, body_n[kBenchBuilds] = {}, body_ch[kBenchBuilds] = {}, big = 0;
    double fix_sum = 0.0;
    for (int c = 0; c < rt.num_clips(); ++c) {
        const anim::ClipInfo& ci = rt.clip(c);
        const int F = std::max(2, int(std::lround(ci.duration * ci.sample_rate)) + 1);
        for (int f = 0; f < F; f += 2) {
            rt.sample(*ctx, 0, c, std::min(float(f) / ci.sample_rate, ci.duration), local);
            rt.local_to_model(*ctx, local, model);
            for (int j = 0; j < J; ++j) { R0[size_t(j)] = glm::mat3(model[size_t(j)]); P[size_t(j)] = glm::vec3(model[size_t(j)][3]); }
            for (int b = 0; b < kBenchBuilds; ++b) {
                if (b > 0 && !bs.limb[b].ok) continue;
                if (b == 0 || bs.g[b].empty()) Pb = P;
                else pose_on_build(sk.parents, rest, bs.g[b], R0, P, Pb);
                R = R0;
                const auto t0 = std::chrono::steady_clock::now();
                for (int j = 0; j < J; ++j) q[size_t(j)] = glm::normalize(glm::quat_cast(R[size_t(j)]));
                anim::limits::Stats st;
                const bool ch = anim::limits::clamp_pose(q, Pb, sk.parents, jt, T, scratch, &st);
                if (ch) for (int j = 0; j < J; ++j) R[size_t(j)] = glm::mat3_cast(q[size_t(j)]);
                const double d = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
                us += d; ++poses;
                if (ch) { us_changed += d; ++changed; fix_sum += st.worst_deg; big += st.worst_deg > 2.0f; ++body_ch[b]; }
                ++body_n[b];
            }
        }
    }
    std::printf("run-time joint clamp: %ld poses (every 2nd frame of %d clips on %d bodies), %.2f us per person mean, "
                "%.1f %% of poses changed (%.2f us each)\n", poses, rt.num_clips(), std::max(bs.n, 1), us / double(std::max(poses, 1L)),
                100.0 * double(changed) / double(std::max(poses, 1L)), us_changed / double(std::max(changed, 1L)));
    std::printf("  the largest correction in a changed pose: %.2f deg mean; %.2f %% of all poses corrected by more than 2 deg\n  changed per body:",
                fix_sum / double(std::max(changed, 1L)), 100.0 * double(big) / double(std::max(poses, 1L)));
    for (int b = 0; b < kBenchBuilds; ++b) if (body_n[b]) std::printf(" %s %.1f %%", bs.label[b].empty() ? "soldier" : bs.label[b].c_str(), 100.0 * double(body_ch[b]) / double(body_n[b]));
    std::printf("\n");
    return 0;
}

// ARMS OVER THE SHOULDERS (vibe_animbench <asset> arms [filter]; 2026-12-09, the owner: "many NPCs are waving with their arms
// or pointing in the air"): every clip, the highest a wrist comes over its own shoulder joint (cm) and the share of the clip's
// frames a wrist is more than 5 cm over it - the clips that raise an arm, for the NPC choice lists (npc_world.cpp).
int arms_table(const anim::AnimationSet& set, const char* filter) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const anim::SkeletonDef& sk = rt.skeleton();
    const int J = sk.size();
    auto find = [&](const char* n) { for (int j = 0; j < J; ++j) if (sk.names[size_t(j)] == n) return j; return -1; };
    const int sh[2] = { find("LeftArm"), find("RightArm") }, wr[2] = { find("LeftHand"), find("RightHand") };
    if (sh[0] < 0 || sh[1] < 0 || wr[0] < 0 || wr[1] < 0) { std::fprintf(stderr, "no arm joints\n"); return 1; }
    auto ctx = rt.create_context(1);
    std::vector<anim::Transform> local(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    struct Row { std::string name; float top_cm; float share; };
    std::vector<Row> rows;
    for (int c = 0; c < rt.num_clips(); ++c) {
        const anim::ClipInfo& ci = rt.clip(c);
        if (filter && (filter[0] == '=' ? ci.name != filter + 1 : ci.name.find(filter) == std::string::npos)) continue;
        const int F = std::max(2, int(std::lround(ci.duration * ci.sample_rate)) + 1);
        float top = -1e9f; int over = 0;
        float hip_hi = -1e9f, hip_lo = 1e9f, hip_v = 0.0f, hip_vup = 0.0f; glm::vec3 hp0(0.0f), hprev(0.0f); float go = 0.0f;
        const int hips = find("Hips");
        for (int f = 0; f < F; ++f) {
            rt.sample(*ctx, 0, c, std::min(float(f) / ci.sample_rate, ci.duration), local);
            rt.local_to_model(*ctx, local, model);
            if (hips >= 0 && filter) {      // (with a filter: the hips too - how high, how far, how fast: the shot reactions)
                const glm::vec3 h(model[size_t(hips)][3]);
                if (f == 0) hp0 = h;
                else { const glm::vec3 d = (h - hprev) * ci.sample_rate; hip_v = std::max(hip_v, glm::length(d)); hip_vup = std::max(hip_vup, d.y); }
                if (filter[0] == '=' && f % std::max(1, int(ci.sample_rate * 0.1f)) == 0)      // ("=name": that clip's hips every 0.1 s)
                    std::printf("  %s %.2f s: hips (%+.2f %.2f %+.2f)\n", ci.name.c_str(), double(float(f) / ci.sample_rate), double(h.x - hp0.x), double(h.y), double(h.z - hp0.z));
                hprev = h; hip_hi = std::max(hip_hi, h.y); hip_lo = std::min(hip_lo, h.y);
                go = std::max(go, glm::length(glm::vec2(h.x - hp0.x, h.z - hp0.z)));
            }
            float hi = -1e9f;
            for (int s = 0; s < 2; ++s) hi = std::max(hi, model[size_t(wr[s])][3].y - model[size_t(sh[s])][3].y);
            top = std::max(top, hi);
            over += hi > 0.05f;
        }
        rows.push_back({ ci.name, top * 100.0f, float(over) / float(F) });
        if (hips >= 0 && filter)
            std::printf("%s: %.2f s, hips %.2f .. %.2f m (start %.2f), at most %.2f m along the ground from the start, fastest %.1f m/s, up %.1f m/s\n", ci.name.c_str(), double(ci.duration),
                        double(hip_lo), double(hip_hi), double(hp0.y), double(go), double(hip_v), double(hip_vup));
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.top_cm > b.top_cm; });
    std::printf("| clip | wrist over its shoulder, most (cm) | frames with a wrist > 5 cm over it (%%) |\n|---|---:|---:|\n");
    for (const Row& r : rows) std::printf("| %s | %.0f | %.0f |\n", r.name.c_str(), double(r.top_cm), double(r.share * 100.0f));
    return 0;
}

// THE SHOULDERS TABLE (vibe_animbench <asset> shoulders [clip]; 2026-12-10, agent "shoulder"; the owner: "With some NPCs the
// shoulders are too low as well. Not natural. Some of the older women."). Every identity of the MetaHuman cast
// (assets/people_mh/cast.txt) as build 8, on its own joints as the game draws a free-handed body (pose_on_build +
// build_fit::fit_pose, no hand held). Per identity: at REST the shoulder joint (Left/RightArm) under the neck joint (cm) and
// the collarbone's elevation (root -> shoulder joint, degrees); the CLIP (stand_idle, its frames averaged) the same in the
// chest's frame (Spine2: a lean of the trunk is no drop) and the drop against rest; and A STANDING PERSON as the game poses
// one (the animator: stand, nothing held, its own posture at individuality 1 - anim/person_style.h) for 24 people: the
// lower shoulder's drop (cm), mean and worst, with the floors off (as before 2026-12-10) and on. The soldier first.
int shoulders_table(const anim::AnimationSet& set, const char* clip_name) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const anim::SkeletonDef& sk = rt.skeleton();
    const int J = sk.size();
    auto ctx = rt.create_context(1);
    std::vector<anim::Transform> local(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    std::vector<glm::vec3> rest(static_cast<size_t>(J));
    rt.rest_pose(local);
    rt.local_to_model(*ctx, local, model);
    for (int j = 0; j < J; ++j) rest[size_t(j)] = glm::vec3(model[size_t(j)][3]);
    auto bone = [&](const char* n) { for (int j = 0; j < J; ++j) if (sk.names[size_t(j)] == n) return j; return -1; };
    const int neck = bone("Neck"), chest = bone("Spine2"), clav[2] = { bone("LeftShoulder"), bone("RightShoulder") }, arm[2] = { bone("LeftArm"), bone("RightArm") };
    const anim::ClipId cid = rt.find_clip(clip_name ? clip_name : "stand_idle");
    if (cid < 0 || neck < 0 || chest < 0 || clav[0] < 0 || arm[0] < 0) { std::fprintf(stderr, "shoulders: no clip '%s' or joints\n", clip_name ? clip_name : "stand_idle"); return 1; }
    const anim::ClipInfo& ci = rt.clip(cid);
    const int F = std::max(2, int(std::lround(ci.duration * ci.sample_rate)) + 1);
    std::vector<std::string> who{ "" };       // ("" = the soldier)
    if (FILE* f = std::fopen("assets/people_mh/cast.txt", "rb")) {
        char line[256];
        while (std::fgets(line, sizeof(line), f)) { char w[64]; int id, tile; if (std::sscanf(line, "mh %d %63s %d", &id, w, &tile) == 3) who.push_back(w); }
        std::fclose(f);
    }
    g_bench_only_8 = true;
    std::printf("clip %s, %d frames; cm and degrees, drop + = lower than at rest (the clip: both sides averaged)\n", ci.name.c_str(), F);
    std::printf("| identity | rest: shoulder joint under the neck (cm) | rest: collarbone up (deg) | clip: under the neck (cm) | clip: collarbone up (deg) | clip: drop (cm) | clip: drop (deg) "
                "| standing person, lower shoulder's drop before: mean / worst (cm) | now: mean / worst (cm) |\n|---|---:|---:|---:|---:|---:|---:|---:|---:|\n");
    std::vector<glm::mat3> R(static_cast<size_t>(J));
    std::vector<glm::vec3> P(static_cast<size_t>(J)), Pb(static_cast<size_t>(J));
    std::vector<int> below[4];
    const build_fit::Limb legs[2] = { { bone("LeftUpLeg"), bone("LeftLeg"), bone("LeftFoot") }, { bone("RightUpLeg"), bone("RightLeg"), bone("RightFoot") } };
    const build_fit::Limb arms[2] = { { arm[0], bone("LeftForeArm"), bone("LeftHand") }, { arm[1], bone("RightForeArm"), bone("RightHand") } };
    for (int j = 0; j < J; ++j)
        for (int k = 0; k < 4; ++k) {
            const int e = k < 2 ? legs[k].end : arms[k - 2].end;
            for (int x = sk.parents[size_t(j)]; x >= 0; x = sk.parents[size_t(x)]) if (x == e) { below[k].push_back(j); break; }
        }
    const build_fit::Limbs fl{ { legs[0], legs[1] }, { arms[0], arms[1] }, { below[0], below[1], below[2], below[3] } };
    // (the pose R, P put on the build g and fitted as the game does: Pb, and the chest's turn)
    auto on_build = [&](const std::vector<glm::vec3>& g) {
        pose_on_build(sk.parents, rest, g, R, P, Pb);
        std::vector<glm::mat3> Rq = R;
        const float hw[2] = { 0.0f, 0.0f };
        build_fit::fit_pose(Rq, Pb, P, rest, g, fl, hw);
        return glm::transpose(Rq[size_t(chest)]);
    };
    for (const std::string& w : who) {
        std::vector<glm::vec3> g = rest;
        if (!w.empty()) {
            g_bench_mh[1] = "mh_" + w;
            BuildSet bs;
            load_builds(rt, rest, bs);
            if (!bs.limb[8].ok) { std::printf("| %s | (not read) | | | | | | | |\n", w.c_str()); continue; }
            g = bs.g[8];
        }
        double rh = 0, re = 0, dh = 0, de = 0;
        for (int s = 0; s < 2; ++s) {
            rh += 100.0 * (g[size_t(neck)].y - g[size_t(arm[s])].y) / 2.0;
            re += glm::degrees(anim::girdle::elevation(g[size_t(arm[s])] - g[size_t(clav[s])])) / 2.0;
        }
        for (int f = 0; f < F; ++f) {
            rt.sample(*ctx, 0, cid, std::min(float(f) / ci.sample_rate, ci.duration), local);
            local[0].t.x = local[0].t.z = 0.0f;
            rt.local_to_model(*ctx, local, model);
            for (int j = 0; j < J; ++j) { R[size_t(j)] = glm::mat3(model[size_t(j)]); P[size_t(j)] = glm::vec3(model[size_t(j)][3]); }
            const glm::mat3 Ci = on_build(g);
            for (int s = 0; s < 2; ++s) {
                dh += 100.0 * (Ci * (Pb[size_t(neck)] - Pb[size_t(arm[s])])).y / (2.0 * F);
                de += glm::degrees(anim::girdle::elevation(Ci * (Pb[size_t(arm[s])] - Pb[size_t(clav[s])]))) / (2.0 * F);
            }
        }
        double mo[2] = { 0, 0 }, wo[2] = { -1e9, -1e9 };
        for (int now = 0; now < 2; ++now)
            for (uint32_t v = 1; v <= 24; ++v) {
                anim::CharacterAnimator a(set);
                if (!now) a.tuning.clav_drop_max = -1.0f;
                anim::CharacterAnimationInput in;
                in.dt = 1.0f / 30.0f;
                in.ground_height = [](void*, float, float) { return 0.0f; };
                in.variation = v * 7919u;
                in.individuality = 1.0f;
                in.held = anim::HeldItem::None;
                for (int i = 0; i < 60; ++i) a.update(in);
                const std::span<const glm::mat4> m = a.model();
                for (int j = 0; j < J; ++j) { R[size_t(j)] = glm::mat3(m[size_t(j)]); P[size_t(j)] = glm::vec3(m[size_t(j)][3]); }
                const glm::mat3 Ci = on_build(g);
                double d = -1e9;
                for (int s = 0; s < 2; ++s) d = std::max(d, 100.0 * ((Ci * (Pb[size_t(neck)] - Pb[size_t(arm[s])])).y - (g[size_t(neck)].y - g[size_t(arm[s])].y)));
                mo[now] += d / 24.0;
                wo[now] = std::max(wo[now], d);
            }
        std::printf("| %s | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f / %.1f | %.0f / %.0f | %.1f / %.1f |\n", w.empty() ? "(soldier)" : w.c_str(), rh, re, dh, de, dh - rh, re - de,
                    mo[0], wo[0], mo[1], wo[1]);
    }
    return 0;
}

// LYING (vibe_animbench <asset> lying; 2026-12-10, agent "sunbed"; the owner: "people on beach chairs are lying, but some
// have their hands half in the air"). Somebody lying on a sunbed or a towel as npc_world.cpp poses him (the seat pose
// tipped back: engine/lying_pose.h), on every build's own body, through the steps of the drawn pose (player_body.cpp
// body_push_pose): the animator's pose, on the build and on the seat, the build's fit, the limb guard with the bed
// as the engine gives it, the joint ranges. Per step the elbows and wrists in the BED's frame - x to the lying
// person's right, y over the mattress (the towel) where the hips are, z toward the feet from the seat point - cm.
int lying_table(const anim::AnimationSet& set) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const anim::SkeletonDef& sk = rt.skeleton();
    const int J = sk.size();
    auto ctx = rt.create_context(1);
    std::vector<anim::Transform> local(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    std::vector<glm::vec3> rest(static_cast<size_t>(J));
    rt.rest_pose(local);
    rt.local_to_model(*ctx, local, model);
    for (int j = 0; j < J; ++j) rest[size_t(j)] = glm::vec3(model[size_t(j)][3]);
    BuildSet bs;
    load_builds(rt, rest, bs);
    if (!bs.n || !bs.limb[0].ok) { std::fprintf(stderr, "lying: the soldier's body is needed\n"); return 1; }
    auto bone = [&](const char* n) { for (int j = 0; j < J; ++j) if (sk.names[size_t(j)] == n) return j; return -1; };
    const int hips = bone("Hips"), neck = bone("Neck");
    const build_fit::Limb legs[2] = { { bone("LeftUpLeg"), bone("LeftLeg"), bone("LeftFoot") }, { bone("RightUpLeg"), bone("RightLeg"), bone("RightFoot") } };
    const build_fit::Limb arms[2] = { { bone("LeftArm"), bone("LeftForeArm"), bone("LeftHand") }, { bone("RightArm"), bone("RightForeArm"), bone("RightHand") } };
    std::vector<int> below[4];
    for (int j = 0; j < J; ++j)
        for (int k = 0; k < 4; ++k) {
            const int e = k < 2 ? legs[k].end : arms[k - 2].end;
            for (int x = sk.parents[size_t(j)]; x >= 0; x = sk.parents[size_t(x)]) if (x == e) { below[k].push_back(j); break; }
        }
    build_fit::Limbs fl{ { legs[0], legs[1] }, { arms[0], arms[1] }, { below[0], below[1], below[2], below[3] } };
    fl.spine = bone("Spine"); fl.chest = bone("Spine2");
    std::vector<build_fit::Trunk> trunks(kBenchBuilds);
    for (int b = 0; b < kBenchBuilds; ++b) {
        if (!bs.limb[b].ok || bs.limb[b].parts < 3) continue;
        glm::vec3 c[3]; float hw[3], hd[3];
        for (int i = 0; i < 3; ++i) { c[i] = bs.limb[b].rest[i].c; hw[i] = bs.limb[b].rest[i].h[0] + bs.limb[b].rest[i].r; hd[i] = bs.limb[b].rest[i].r; }
        trunks[size_t(b)] = build_fit::trunk_of(c, hw, hd, bs.g[b][size_t(hips)], bs.g[b][size_t(fl.spine)], bs.g[b][size_t(fl.chest)], bs.g[b][size_t(neck)]);
    }
    const anim::limits::Joints jt = anim::limits::joints_of(rt.rig());
    const anim::limits::Table T = anim::limits::runtime_table();
    anim::limits::Scratch scratch;
    const bool no_guard = std::getenv("VIBE_NO_LIMB_GUARD") != nullptr, no_clear = std::getenv("VIBE_NO_ARM_CLEAR") != nullptr;
    const char* only = std::getenv("LYING_ONLY");      // LYING_ONLY=<build>: one build, every step
    const bool old = std::getenv("LYING_OLD") != nullptr;      // LYING_OLD=1: the hands' fixed places of before 2026-12-10 (engine/lying_pose.h), to compare
    std::vector<glm::mat3> R(static_cast<size_t>(J));
    std::vector<glm::vec3> P(static_cast<size_t>(J)), Pb(static_cast<size_t>(J));
    for (int towel = 0; towel < 2; ++towel)
        for (int belly = 0; belly < 2; ++belly) {
            // (the place: the seat point at the origin, facing -z, as wide as it is drawn)
            const glm::vec3 pos(0.0f), fwd(0.0f, 0.0f, -1.0f), right(1.0f, 0.0f, 0.0f), up(0.0f, 1.0f, 0.0f);
            const lying::Pose lp = lying::pose(pos, fwd, right, towel != 0, belly != 0, 0.0f, !old);
            const glm::mat4 M = lp.hip * glm::translate(glm::mat4(1.0f), -rest[size_t(hips)]), Mi = glm::inverse(M);
            anim::CharacterAnimator a(set);
            anim::CharacterAnimationInput in;
            in.dt = 1.0f / 60.0f;
            in.seated = true; in.held = anim::HeldItem::None;
            in.individuality = 1.0f; in.life_on_clip = true;
            in.seat_hand_l = glm::vec3(Mi * glm::vec4(lp.hand[0], 1.0f)); in.seat_hand_r = glm::vec3(Mi * glm::vec4(lp.hand[1], 1.0f));
            in.seat_legs = 1.0f; in.seat_back = lp.back; in.seat_feet = true;
            in.seat_lie_l = lp.lie[0]; in.seat_lie_r = lp.lie[1];
            in.seat_fingers_l = glm::mat3(Mi) * lp.fingers[0]; in.seat_fingers_r = glm::mat3(Mi) * lp.fingers[1];
            in.seat_palm_l = glm::mat3(Mi) * lp.palm[0]; in.seat_palm_r = glm::mat3(Mi) * lp.palm[1];
            in.seat_heel_l = glm::vec3(Mi * glm::vec4(lp.heel[0], 1.0f)); in.seat_ball_l = glm::vec3(Mi * glm::vec4(lp.ball[0], 1.0f));
            in.seat_heel_r = glm::vec3(Mi * glm::vec4(lp.heel[1], 1.0f)); in.seat_ball_r = glm::vec3(Mi * glm::vec4(lp.ball[1], 1.0f));
            for (int i = 0; i < 120; ++i) a.update(in);
            const std::span<const glm::mat4> m = a.model();
            std::printf("\n%s, the hands %s (the animator's hand targets: left %.0f %.0f %.0f, right %.0f %.0f %.0f cm)\n", towel ? "TOWEL" : "SUNBED", belly ? "on the belly" : "beside the hips",
                        lp.hand[0].x * 100.0, lp.hand[0].y * 100.0, -lp.hand[0].z * 100.0, lp.hand[1].x * 100.0, lp.hand[1].y * 100.0, -lp.hand[1].z * 100.0);
            std::printf("| build | drawn | step | left elbow x y z | left wrist x y z | right elbow x y z | right wrist x y z | wrist over what is under it: left / right (cm) |\n|---|---:|---|---|---|---|---|---:|\n");
            for (int b = 0; b < kBenchBuilds; ++b) {
                if (!bs.limb[b].ok || (only && std::atoi(only) != b)) continue;
                for (float drawn : { 1.0f, 0.93f }) {
                    if (drawn != 1.0f && !(b >= 3 && b != 6 && b != 7)) continue;      // (the women are drawn smaller)
                    for (int j = 0; j < J; ++j) { R[size_t(j)] = glm::mat3(m[size_t(j)]); P[size_t(j)] = glm::vec3(m[size_t(j)][3]); }
                    const glm::mat4 W = M * glm::scale(glm::mat4(1.0f), glm::vec3(drawn));
                    const limbworld::Into to{ glm::inverse(W) };
                    anim::limb::World lw;
                    lw.free_feet = true; lw.drawn = drawn; lw.settle = lp.settle;
                    lw.down = glm::normalize(glm::mat3(to.Mi) * glm::vec3(0.0f, -1.0f, 0.0f));
                    lying::boxes(lw, to, pos, fwd, right, towel != 0);
                    // (the air under a hand: how far it could still come straight down - its wrist, palm and knuckles as the limb guard
                    //  has them - before one of them lies on something under it: the bed, this body's trunk and legs. 0 = it rests.)
                    auto over = [&](const std::vector<glm::vec3>& Q, const std::vector<glm::mat3>& Rq, int s) {
                        const anim::limb::Body& B = bs.limb[b];
                        anim::limb::Shape sh[anim::limb::World::kMax + anim::limb::kMaxParts], part[anim::limb::kMaxParts];
                        int n = 0;
                        for (int i = 0; i < lw.n; ++i) sh[n++] = lw.shape[i];
                        for (int i = 0; i < B.parts; ++i) {
                            part[i] = B.rest[i];
                            const int bj = B.bone[i];
                            part[i].c = Rq[size_t(bj)] * (part[i].c - B.rest_head[size_t(bj)]) + Q[size_t(bj)];
                            for (glm::vec3& u : part[i].u) u = Rq[size_t(bj)] * u;
                            const anim::limb::Group gr = B.group[i];
                            if (gr == anim::limb::Group::Trunk || gr == anim::limb::Group::LegL || gr == anim::limb::Group::LegR) sh[n++] = part[i];
                        }
                        const anim::limb::Body::Chain* ch = nullptr;
                        for (int ci = 0; ci < B.chains; ++ci) if (!B.chain[ci].leg && B.chain[ci].group == (s == 0 ? anim::limb::Group::ArmL : anim::limb::Group::ArmR)) ch = &B.chain[ci];
                        if (!ch) return 0.0f;
                        const anim::limb::Shape& hs = part[ch->part[2]];
                        const glm::vec3 ea = hs.c - hs.u[1] * hs.h[1], eb = hs.c + hs.u[1] * hs.h[1];
                        const struct { glm::vec3 p; float r; } smp[4] = { { Q[size_t(arms[s].end)], part[ch->part[1]].r * 0.9f }, { ea, hs.r }, { (ea + eb) * 0.5f, hs.r }, { eb, hs.r } };
                        float fall = 0.6f;
                        for (const auto& sm : smp) {
                            float t = 0.0f;
                            for (int it = 0; it < 48 && t < fall; ++it) {
                                float step = fall - t;
                                bool lies = false;
                                for (int i = 0; i < n; ++i) {
                                    glm::vec3 dv;
                                    const float d = anim::limb::distance(sh[i], sm.p + lw.down * t, dv) - sm.r;
                                    if (glm::dot(dv, lw.down) > -0.35f) continue;
                                    if (d <= 1e-3f) { lies = true; break; }
                                    step = std::min(step, d);
                                }
                                if (lies) break;
                                t += step;
                            }
                            fall = std::min(fall, t);
                        }
                        return fall * drawn * 100.0f;
                    };
                    auto row = [&](const char* step, const std::vector<glm::vec3>& Q, const std::vector<glm::mat3>& Rq) {
                        glm::vec3 q[4];
                        const int js[4] = { arms[0].mid, arms[0].end, arms[1].mid, arms[1].end };
                        for (int i = 0; i < 4; ++i) q[i] = glm::vec3(W * glm::vec4(Q[size_t(js[i])], 1.0f)) * 100.0f;
                        float fe[2];
                        for (int s = 0; s < 2; ++s) fe[s] = glm::degrees(std::asin(glm::clamp(glm::normalize(glm::mat3(M) * (Rq[size_t(arms[s].end)] * set.hand[s].a0)).y, -1.0f, 1.0f)));
                        std::printf("| %s | %.2f | %s | %.0f %.0f %.0f | %.0f %.0f %.0f | %.0f %.0f %.0f | %.0f %.0f %.0f | %.1f / %.1f | %.0f / %.0f |\n", bs.label[b].c_str(), double(drawn), step,
                                    q[0].x, q[0].y, -q[0].z, q[1].x, q[1].y, -q[1].z, q[2].x, q[2].y, -q[2].z, q[3].x, q[3].y, -q[3].z, double(over(Q, Rq, 0)), double(over(Q, Rq, 1)), double(fe[0]), double(fe[1]));
                    };
                    std::vector<glm::mat3> Rq = R;
                    if (only) row("animator", P, Rq);
                    pose_on_build(sk.parents, rest, bs.g[b], R, P, Pb);
                    const glm::vec3 d = build_fit::seat_shift(P[size_t(hips)], Pb[size_t(hips)], drawn, 1.0f);
                    for (glm::vec3& p : Pb) p += d;
                    if (only) row("on the seat", Pb, Rq);
                    build_fit::Limbs flb = fl;
                    if (!no_clear && b > 0) { flb.trunk_clip = &trunks[0]; flb.trunk_own = &trunks[size_t(b)]; }
                    const float hw[2] = { a.hand_pin(0), a.hand_pin(1) };
                    build_fit::fit_pose(Rq, Pb, P, rest, bs.g[b], flb, hw, drawn, 1.0f);
                    if (only) row("fit", Pb, Rq);
                    if (!no_guard) anim::limb::guard_pose(bs.limb[b], Rq, Pb, lw);
                    if (only) row("limb guard", Pb, Rq);
                    std::vector<glm::quat> q(static_cast<size_t>(J));
                    for (int j = 0; j < J; ++j) q[size_t(j)] = glm::normalize(glm::quat_cast(Rq[size_t(j)]));
                    if (anim::limits::clamp_pose(q, Pb, sk.parents, jt, T, scratch))
                        for (int j = 0; j < J; ++j) Rq[size_t(j)] = glm::mat3_cast(q[size_t(j)]);
                    row("drawn", Pb, Rq);
                }
            }
        }
    return 0;
}

// THE HOLDS TABLE (vibe_animbench <asset> holds [who,who..]; 2026-12-10, agent "guns2"): a held gun AS DRAWN on each body -
// engine/hold_probe.h, the game's own chain after the animator. Per body (the soldier, then the cast or the names given),
// gun (0 the laser rifle, 2 the machine gun), view (own / outside) and stance (ready / aimed): the palm centres off their
// grip points (cm, support / trigger), both wrists' bends (degrees), the collarbones' drop (degrees).
// (HOLDS_SET="name=value,..": the hold's numbers tried without a rebuild - WeaponDef / AnimTuning fields by name)
void holds_set(anim::CharacterAnimator& a) {
    const char* e = std::getenv("HOLDS_SET");
    if (!e) return;
    std::string s = e; size_t p = 0;
    while (p < s.size()) {
        const size_t c = s.find(',', p), q = s.find('=', p);
        if (q == std::string::npos) break;
        const std::string k = s.substr(p, q - p); const float v = float(std::atof(s.c_str() + q + 1));
        anim::WeaponDef& w = a.weapon; anim::AnimTuning& t = a.tuning;
        if (k == "l_follow") w.l_follow = v; else if (k == "l_roll") w.l_roll = v; else if (k == "l_along_min") w.l_along_min = v; else if (k == "l_along_max") w.l_along_max = v;
        else if (k == "r_follow") w.r_follow = v; else if (k == "r_inline") w.r_inline = v; else if (k == "r_elbow_top") w.r_elbow_top = v; else if (k == "l_elbow_top") w.l_elbow_top = v;
        else if (k == "fp_follow") w.fp_follow = v; else if (k == "fp_shoulder_move") w.fp_shoulder_move = v;
        else if (k == "fp_pron_l") w.fp_pron_l = v; else if (k == "fp_pron_r") w.fp_pron_r = v; else if (k == "fp_elbow_under") w.fp_elbow_under = v;
        else if (k == "fp_aim_view") w.fp_aim_view = v; else if (k == "fp_pron_l_aimed") w.fp_pron_l_aimed = v; else if (k == "fp_shoulder_move_aimed") w.fp_shoulder_move_aimed = v;
        else if (k == "l_roll_twist") w.l_roll_twist = v; else if (k == "l_inline") w.l_inline = v;
        else if (k == "gun_turn_max") t.gun_turn_max = v; else if (k == "gun_move_max") t.gun_move_max = v; else if (k == "gun_arm_reach") t.gun_arm_reach = v;
        else if (k == "gun_near") t.gun_near = v; else if (k == "gun_slide") t.gun_slide = v; else if (k == "gun_girdle") t.gun_girdle = v; else if (k == "gun_to_arms") t.gun_to_arms = v > 0.5f;
        else if (k == "ready_y") w.ready_shift.y = v; else if (k == "ready_z") w.ready_shift.z = v; else if (k == "ready_x") w.ready_shift.x = v; else if (k == "ready_pitch") w.ready_pitch = v; else if (k == "ready_yaw") w.ready_yaw = v;
        else std::fprintf(stderr, "HOLDS_SET: no '%s'\n", k.c_str());
        if (c == std::string::npos) break;
        p = c + 1;
    }
}
int holds_table(const anim::AnimationSet& set, const char* only) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const anim::SkeletonDef& sk = rt.skeleton();
    const int hips = rt.rig()[anim::Role::Hips];
    std::vector<glm::vec3> sold;
    if (!hold_probe::read_joints("assets/character/soldier_fp.qchar", 1.0f, sold) || hips < 0) { std::fprintf(stderr, "holds: no soldier file (run from the repo root)\n"); return 1; }
    const float scale = sk.rest_pos[size_t(hips)].y / std::max(sold[size_t(hips)].y, 0.1f);
    std::vector<std::string> who{ "" };
    if (only) { std::string s = only; size_t p = 0; while (p <= s.size()) { const size_t e = s.find(',', p); who.push_back(s.substr(p, e == std::string::npos ? e : e - p)); if (e == std::string::npos) break; p = e + 1; } }
    else if (FILE* f = std::fopen("assets/people_mh/cast.txt", "rb")) {
        char line[256];
        while (std::fgets(line, sizeof(line), f)) { char w[64]; int id, tile; if (std::sscanf(line, "mh %d %63s %d", &id, w, &tile) == 3) who.push_back(w); }
        std::fclose(f);
    }
    std::printf("| body | gun | view | stance | palm off grip: support / trigger (cm) | wrist: support / trigger (deg) | collarbone drop l / r (deg) | arm (cm) |\n|---|---|---|---|---:|---:|---:|---:|\n");
    const float S = game::Player::kBodyScale;
    for (const std::string& w : who) {
        std::vector<glm::vec3> g;
        if (!w.empty() && (!hold_probe::read_joints("assets/people_mh/mh_" + w + "_body_lod1.qchar", scale, g) || int(g.size()) < sk.size())) { std::printf("| %s | (not read) |\n", w.c_str()); continue; }
        g.resize(w.empty() ? 0 : size_t(sk.size()));
        for (int gun = 0; gun < 2; ++gun)
            for (int view = 0; view < 2; ++view)
                for (int aimed = 0; aimed < 2; ++aimed) {
                    anim::CharacterAnimator a(set);
                    hold_probe::weapon_as_game(a.weapon, gun == 1, view == 1);
                    holds_set(a);
                    anim::CharacterAnimationInput in;
                    in.dt = 1.0f / 60.0f;
                    in.ground_height = [](void*, float, float) { return 0.0f; };
                    in.eye_local = glm::vec3(0.0f, game::Player::kBodyEyeHeight, -(view == 0 ? 0.04f : 0.11f) / S);
                    in.held = anim::HeldItem::Rifle;
                    in.first_person = view == 0;
                    in.aiming = aimed != 0;
                    in.sight_aim = view == 1;
                    in.body_rest = g;
                    if (view == 1 && aimed) { in.has_aim_point = true; in.aim_point = in.eye_local + glm::vec3(0.0f, 0.0f, -30.0f); }
                    for (int i = 0; i < 150; ++i) a.update(in);
                    const hold_probe::Out o = hold_probe::drawn(set, a, g, view == 0);
                    const int ua = rt.rig()[anim::Role::LeftArm], fa = rt.rig()[anim::Role::LeftForeArm], hd = rt.rig()[anim::Role::LeftHand];
                    const std::span<const glm::vec3> gg = g.empty() ? std::span<const glm::vec3>(sk.rest_pos) : std::span<const glm::vec3>(g);
                    std::printf("| %s | %d | %s | %s | %.1f / %.1f | %.0f / %.0f | %.1f / %.1f | %.1f | %.0f / %.0f | %.0f | %.0f %.0f | pron %.0f / %.0f | upper %.0f / %.0f | skin %.0f / %.0f |\n", w.empty() ? "(soldier)" : w.c_str(), gun == 1 ? 2 : 0, view == 0 ? "own" : "outside",
                                aimed ? "aimed" : "ready", 100.0 * o.palm_off[0], 100.0 * o.palm_off[1], double(o.wrist_deg[0]), double(o.wrist_deg[1]), double(o.clav_drop_deg[0]), double(o.clav_drop_deg[1]),
                                100.0 * double(glm::distance(gg[size_t(ua)], gg[size_t(fa)]) + glm::distance(gg[size_t(fa)], gg[size_t(hd)])),
                                100.0 * double(glm::distance(o.P[size_t(ua)], o.P[size_t(hd)])), 100.0 * double(glm::distance(o.P[size_t(rt.rig()[anim::Role::RightArm])], o.P[size_t(rt.rig()[anim::Role::RightHand])])),
                                double(glm::degrees(std::acos(std::clamp(glm::dot(glm::normalize(o.R[size_t(hd)] * set.hand[0].a0), a.muzzle_direction()), -1.0f, 1.0f)))),
                                double(glm::degrees(std::asin(std::clamp(a.muzzle_direction().y, -1.0f, 1.0f)))), double(glm::degrees(std::atan2(-a.muzzle_direction().x, -a.muzzle_direction().z))),
                                double(o.pron_deg[0]), double(o.pron_deg[1]), double(o.upper_twist_deg[0]), double(o.upper_twist_deg[1]), double(o.wrist_twist_deg[0]), double(o.wrist_twist_deg[1]));
                }
    }
    // THE STANCE seen from outside (the same chain): standing with empty hands and at the ready, the view level and a little
    // up / down - the trunk's lean (hips -> neck against the vertical, + backward), the knees' bend, each arm's angle off the
    // vertical (shoulder -> wrist) and the wrists' distance out from the hip joints (cm, + outward)
    std::printf("\n| body | hands | view pitch (deg) | trunk lean back (deg) | head forward of hips (cm) | knees bent l / r (deg) | arms off vertical l / r (deg) | wrists outside the hip joints l / r (cm) | wrists forward of hips l / r (cm) |\n|---|---|---:|---:|---:|---:|---:|---:|---:|\n");
    for (const std::string& w : who) {
        std::vector<glm::vec3> g;
        if (!w.empty() && (!hold_probe::read_joints("assets/people_mh/mh_" + w + "_body_lod1.qchar", scale, g) || int(g.size()) < sk.size())) continue;
        g.resize(w.empty() ? 0 : size_t(sk.size()));
        for (int held = 0; held < 2; ++held)
            for (float pitch : { -0.25f, 0.0f, 0.25f }) {
                anim::CharacterAnimator a(set);
                hold_probe::weapon_as_game(a.weapon, false, true);
                holds_set(a);
                anim::CharacterAnimationInput in;
                in.dt = 1.0f / 60.0f;
                in.ground_height = [](void*, float, float) { return 0.0f; };
                in.eye_local = glm::vec3(0.0f, game::Player::kBodyEyeHeight, -0.11f / S);
                in.held = held ? anim::HeldItem::Rifle : anim::HeldItem::None;
                in.aim_pitch = pitch;
                in.sight_aim = true;
                in.body_rest = g;
                for (int i = 0; i < 240; ++i) a.update(in);
                const hold_probe::Out o = hold_probe::drawn(set, a, g, false);
                using anim::Role;
                const anim::Rig& rig = rt.rig();
                auto P = [&](Role r) { return o.P[size_t(rig[r])]; };
                const glm::vec3 up = P(Role::Neck) - P(Role::Hips);
                auto knee = [&](Role a1, Role b1, Role c1) { return 180.0 - double(glm::degrees(std::acos(std::clamp(glm::dot(glm::normalize(P(a1) - P(b1)), glm::normalize(P(c1) - P(b1))), -1.0f, 1.0f)))); };
                auto arm = [&](Role s1, Role h1) { const glm::vec3 d = glm::normalize(P(h1) - P(s1)); return double(glm::degrees(std::acos(std::clamp(-d.y, -1.0f, 1.0f)))); };
                std::printf("| %s | %s | %.0f | %.1f | %.1f | %.0f / %.0f | %.0f / %.0f | %.1f / %.1f | %.1f / %.1f |\n", w.empty() ? "(soldier)" : w.c_str(), held ? "rifle, ready" : "empty", double(glm::degrees(pitch)),
                            double(glm::degrees(std::atan2(up.z, up.y))), 100.0 * double(P(Role::Hips).z - P(Role::Head).z),
                            knee(Role::LeftUpLeg, Role::LeftLeg, Role::LeftFoot), knee(Role::RightUpLeg, Role::RightLeg, Role::RightFoot),
                            arm(Role::LeftArm, Role::LeftHand), arm(Role::RightArm, Role::RightHand),
                            100.0 * double(P(Role::LeftUpLeg).x - P(Role::LeftHand).x), 100.0 * double(P(Role::RightHand).x - P(Role::RightUpLeg).x),
                            100.0 * double(P(Role::Hips).z - P(Role::LeftHand).z), 100.0 * double(P(Role::Hips).z - P(Role::RightHand).z));
            }
    }
    return 0;
}

// SIDE BY SIDE (vibe_animbench <a.qanim> video <b.qanim> <out dir> [segments]; 2026-12-11, agent "lafan"): the real controller
// and animator on both assets through one script of key input - standing, an aimed walk, the run (forward, diagonal,
// sideways, backward), sharp turns, stop and go, jumps, the sprint - drawn as stick figures, a on the left, b on the right,
// seen from behind and above at 3/4 with a floor grid that moves under them (a foot that slides is seen sliding against it),
// planted feet ringed. Writes <out dir>/f_00000.png ... (30 a second; ffmpeg makes the video) and prints, per part of the
// script and asset, the planted-foot slide (m/s while the capture has the foot down and it is not lifted) and the fastest
// joint. `segments`: a comma list of part names to run (default all).
struct VidPart { const char* name; float secs; bool f, b, l, r, sprint, aim, jump; float yaw_rate; float yaw_snap; };
int video_table(const anim::AnimationSet& A, const anim::AnimationSet& B, const char* out_dir, const char* only) {
    const VidPart parts[] = {
        { "stand",        1.5f, false, false, false, false, false, false, false, 0.0f, 0.0f },
        { "walk_aimed",   3.0f, true,  false, false, false, false, true,  false, 0.0f, 0.0f },
        { "jog",          3.0f, true,  false, false, false, false, false, false, 0.0f, 0.0f },
        { "strafe_diag",  3.0f, true,  false, false, true,  false, false, false, 0.0f, 0.0f },
        { "strafe_side",  3.0f, false, false, false, true,  false, false, false, 0.0f, 0.0f },
        { "strafe_aimed", 3.0f, false, false, true,  false, false, true,  false, 0.0f, 0.0f },
        { "backpedal",    3.0f, false, true,  false, false, false, false, false, 0.0f, 0.0f },
        { "turn_90",      1.2f, true,  false, false, false, false, false, false, 0.0f, 1.5708f },
        { "turn_90b",     1.2f, true,  false, false, false, false, false, false, 0.0f, -1.5708f },
        { "turn_180",     1.6f, true,  false, false, false, false, false, false, 0.0f, 3.1416f },
        { "arc",          3.0f, true,  false, false, false, false, false, false, 1.6f, 0.0f },
        { "stop",         1.2f, false, false, false, false, false, false, false, 0.0f, 0.0f },
        { "go",           1.2f, true,  false, false, false, false, false, false, 0.0f, 0.0f },
        { "stop2",        1.2f, false, false, false, false, false, false, false, 0.0f, 0.0f },
        { "go2",          1.2f, true,  false, false, false, false, false, false, 0.0f, 0.0f },
        { "jump_run",     2.0f, true,  false, false, false, false, false, true,  0.0f, 0.0f },
        { "stop3",        1.0f, false, false, false, false, false, false, false, 0.0f, 0.0f },
        { "jump_stand",   2.0f, false, false, false, false, false, false, true,  0.0f, 0.0f },
        { "sprint",       3.0f, true,  false, false, false, true,  false, false, 0.0f, 0.0f },
        { "stop4",        1.5f, false, false, false, false, false, false, false, 0.0f, 0.0f },
    };
    const anim::AnimationSet* sets[2] = { &A, &B };
    Actor act[2];
    for (int s = 0; s < 2; ++s) {
        act[s].p.position = glm::vec3(0.0f, 0.9f, 0.0f);
        act[s].p.on_ground = true;
        act[s].anim = std::make_unique<anim::CharacterAnimator>(*sets[s]);
    }
    std::vector<collision::AABB> world{ { glm::vec3(-1e5f, -1.0f, -1e5f), glm::vec3(1e5f, 0.0f, 1e5f) } };
    const float dt = 1.0f / 60.0f;
    const int PW = 640, PH = 540, W = PW * 2, H = PH;
    std::vector<uint8_t> img(size_t(W) * size_t(H) * 3);
    auto put = [&](int x, int y, const uint8_t* c) {
        if (x < 0 || y < 0 || x >= W || y >= H) return;
        uint8_t* p = &img[(size_t(y) * size_t(W) + size_t(x)) * 3];
        p[0] = c[0]; p[1] = c[1]; p[2] = c[2];
    };
    auto line = [&](float x0, float y0, float x1, float y1, const uint8_t* c, int th, int xmin, int xmax) {
        const int n = int(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0))) + 1;
        for (int i = 0; i <= n; ++i) {
            const float t = float(i) / float(n);
            const int x = int(x0 + (x1 - x0) * t), y = int(y0 + (y1 - y0) * t);
            for (int a = -th; a <= th; ++a) for (int b = -th; b <= th; ++b) if (x + a >= xmin && x + a < xmax) put(x + a, y + b, c);
        }
    };
    // 5x7 digits / capitals for the labels
    auto text = [&](int x, int y, const char* s, const uint8_t* c) {
        static const char* kGlyph = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_.:/%-";
        static const uint8_t kBits[][7] = {
            {0,0,0,0,0,0,0},{14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{31,2,4,2,1,17,14},{2,6,10,18,31,2,2},{31,16,30,1,1,17,14},{6,8,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},{14,17,17,15,1,2,12},
            {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},{28,18,17,17,17,18,28},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},{14,17,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},{7,2,2,2,2,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},{17,27,21,21,17,17,17},{17,17,25,21,19,17,17},{14,17,17,17,17,17,14},{30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},{17,17,10,4,4,4,4},{31,1,2,4,8,16,31},
            {0,0,0,0,0,0,31},{0,0,0,0,0,12,12},{0,12,12,0,12,12,0},{1,1,2,4,8,16,16},{24,25,2,4,8,19,3},{0,0,0,31,0,0,0} };
        for (int i = 0; s[i]; ++i) {
            const char ch = char(std::toupper(static_cast<unsigned char>(s[i])));
            const char* at = std::strchr(kGlyph, ch);
            const int g = at ? int(at - kGlyph) : 0;
            for (int r = 0; r < 7; ++r) for (int b = 0; b < 5; ++b)
                if (kBits[g][r] & (16 >> b)) for (int a = 0; a < 2; ++a) for (int d = 0; d < 2; ++d) put(x + i * 12 + b * 2 + a, y + r * 2 + d, c);
        }
    };
    const uint8_t kBg[3] = { 246, 244, 238 }, kGrid[3] = { 205, 200, 190 }, kL[3] = { 40, 90, 200 }, kR[3] = { 200, 50, 40 }, kC[3] = { 40, 40, 40 },
                  kLock[3] = { 30, 160, 60 }, kSep[3] = { 120, 120, 120 }, kTxt[3] = { 30, 30, 30 };
    struct Acc { double slid = 0.0; int standing = 0; float peak = 0.0f; std::string peak_j; };
    std::map<std::string, Acc> acc[2];
    std::vector<anim::Transform> prev[2];
    glm::vec3 last_foot[2][2];
    bool have_last[2][2] = {};
    float ground_y[2][2] = { { 1e9f, 1e9f }, { 1e9f, 1e9f } };
    int frame = 0, step = 0;
    char path[512];
    for (const VidPart& pt : parts) {
        if (only && std::string(only).find(pt.name) == std::string::npos) continue;
        for (int s = 0; s < 2; ++s) {
            act[s].pin = game::PlayerInput{};
            act[s].pin.fwd = pt.f; act[s].pin.back = pt.b; act[s].pin.left = pt.l; act[s].pin.right = pt.r;
            act[s].pin.sprint = pt.sprint; act[s].pin.aiming = pt.aim;
            act[s].p.yaw += pt.yaw_snap;           // a sharp turn: the view swung at once, as a flick of the mouse
        }
        for (float t = 0.0f; t < pt.secs; t += dt, ++step) {
            for (int s = 0; s < 2; ++s) {
                Actor& a = act[s];
                a.pin.jump = pt.jump && t < 0.1f;
                a.p.yaw += pt.yaw_rate * dt;
                game::update_player(a.p, a.pin, world, dt * 0.5f);
                game::update_player(a.p, a.pin, world, dt * 0.5f);
                anim::CharacterAnimationInput in;
                in.dt = dt;
                in.position = a.p.position - glm::vec3(0.0f, 0.9f, 0.0f);
                in.velocity = a.p.velocity;
                const glm::vec3 f(std::sin(a.p.yaw), 0.0f, -std::cos(a.p.yaw)), r(std::cos(a.p.yaw), 0.0f, std::sin(a.p.yaw));
                glm::vec3 wish(0.0f);
                if (a.pin.fwd) wish += f;
                if (a.pin.back) wish -= f;
                if (a.pin.right) wish += r;
                if (a.pin.left) wish -= r;
                if (glm::dot(wish, wish) > 0.0f) in.desired_velocity = glm::normalize(wish) * game::kPlayerMove.max_walk_speed * game::pace_mult(a.pin.sprint, a.pin.crawl, a.pin.aiming);
                in.facing_yaw = a.p.yaw;
                in.grounded = a.p.on_ground;
                in.wants_jump = a.pin.jump;
                in.crouch = a.p.crouch_factor;
                in.eye_local = glm::vec3(0.0f, 0.9f + a.p.eye_offset_y(), -0.11f) / game::Player::kBodyScale;
                in.stand_eye_height = game::Player::kBodyEyeHeight;
                in.aiming = pt.aim;
                in.held = anim::HeldItem::Rifle;
                in.ground_height = flat;
                a.anim->update(in);
                // numbers
                const anim::Rig& rig = sets[s]->runtime->rig();
                const int foot[2] = { rig[anim::Role::LeftFoot], rig[anim::Role::RightFoot] };
                const anim::AnimDebug& g = a.anim->debug();
                const glm::quat yq = anim::quat_yaw(-a.p.yaw);
                Acc& ac = acc[s][pt.name];
                for (int k = 0; k < 2; ++k) {
                    const glm::vec3 w = in.position + yq * glm::vec3(a.anim->model()[size_t(foot[k])][3]);
                    ground_y[s][k] = std::min(ground_y[s][k], w.y);
                    if (g.contact[k] && have_last[s][k] && w.y < ground_y[s][k] + 0.03f && a.p.on_ground) {
                        const glm::vec3 dv = w - last_foot[s][k];
                        ac.slid += double(std::sqrt(dv.x * dv.x + dv.z * dv.z)) / double(dt);
                        ++ac.standing;
                    }
                    last_foot[s][k] = w;
                    have_last[s][k] = true;
                }
                const auto loc = a.anim->local();
                if (!prev[s].empty())
                    for (size_t j = 1; j < loc.size(); ++j) {
                        const std::string& jn = sets[s]->runtime->skeleton().names[j];
                        if (jn.find("Hand") != std::string::npos || jn.find("Eye") != std::string::npos || jn.find("Lid") != std::string::npos || jn.find("Jaw") != std::string::npos || jn.find("Brow") != std::string::npos) continue;
                        const glm::quat dq = glm::inverse(prev[s][j].r) * loc[j].r;
                        const float ang = 2.0f * std::asin(std::min(glm::length(glm::vec3(dq.x, dq.y, dq.z)), 1.0f)) / dt;
                        if (ang > ac.peak) { ac.peak = ang; ac.peak_j = jn; }
                    }
                prev[s].assign(loc.begin(), loc.end());
            }
            if (!out_dir || (step & 1)) continue;            // (pictures at 30 a second)
            for (size_t i = 0; i < img.size(); i += 3) { img[i] = kBg[0]; img[i + 1] = kBg[1]; img[i + 2] = kBg[2]; }
            for (int s = 0; s < 2; ++s) {
                const Actor& a = act[s];
                const int x0 = s * PW, x1 = x0 + PW;
                // camera: behind the facing, turned 35 degrees, looking down 25 degrees; follows the body
                const float cy = a.p.yaw + 0.61f, ce = 0.42f, scale = 150.0f;
                const glm::vec3 c0 = a.p.position - glm::vec3(0.0f, 0.9f, 0.0f);
                auto proj = [&](glm::vec3 w, float& sx, float& sy) {
                    const glm::vec3 d = w - c0;
                    const float rx = d.x * std::cos(cy) + d.z * std::sin(cy);
                    const float rz = -d.x * std::sin(cy) + d.z * std::cos(cy);      // + toward the camera
                    sx = float(x0 + PW / 2) + rx * scale;
                    sy = float(PH * 0.72f) - (d.y * std::cos(ce) - rz * std::sin(ce)) * scale;
                };
                // floor grid, 0.5 m, world-fixed
                const float gx = std::floor(c0.x / 0.5f) * 0.5f, gz = std::floor(c0.z / 0.5f) * 0.5f;
                for (int i = -8; i <= 8; ++i) {
                    float ax, ay, bx, by;
                    proj(glm::vec3(gx + 0.5f * float(i), 0.0f, gz - 4.0f), ax, ay); proj(glm::vec3(gx + 0.5f * float(i), 0.0f, gz + 4.0f), bx, by);
                    line(ax, ay, bx, by, kGrid, 0, x0, x1);
                    proj(glm::vec3(gx - 4.0f, 0.0f, gz + 0.5f * float(i)), ax, ay); proj(glm::vec3(gx + 4.0f, 0.0f, gz + 0.5f * float(i)), bx, by);
                    line(ax, ay, bx, by, kGrid, 0, x0, x1);
                }
                const auto& sk = sets[s]->runtime->skeleton();
                const auto model = a.anim->model();
                const glm::quat yq = anim::quat_yaw(-a.p.yaw);
                auto W3 = [&](int j) { return c0 + yq * glm::vec3(model[size_t(j)][3]); };
                for (int j = 1; j < sk.size(); ++j) {
                    const int par = sk.parents[size_t(j)];
                    const std::string& n = sk.names[size_t(j)];
                    if (par <= 0) continue;
                    bool skip = false;
                    for (const char* q : { "Index", "Middle", "Ring", "Pinky", "Thumb", "Lid", "Eye", "Brow", "Jaw" }) if (n.find(q) != std::string::npos) skip = true;
                    if (skip) continue;
                    float ax, ay, bx, by;
                    proj(W3(par), ax, ay); proj(W3(j), bx, by);
                    line(ax, ay, bx, by, n.rfind("Left", 0) == 0 ? kL : n.rfind("Right", 0) == 0 ? kR : kC, 1, x0, x1);
                }
                const anim::Rig& rig = sets[s]->runtime->rig();
                const anim::AnimDebug& g = a.anim->debug();
                for (int k = 0; k < 2; ++k)
                    if (g.locked[k] > 0.5f) {
                        float x, y;
                        proj(W3(rig[k == 0 ? anim::Role::LeftFoot : anim::Role::RightFoot]), x, y);
                        for (int q = 0; q < 20; ++q) { const float w0 = 6.2832f * float(q) / 20.0f, w1 = 6.2832f * float(q + 1) / 20.0f; line(x + 9.0f * std::cos(w0), y + 5.0f * std::sin(w0), x + 9.0f * std::cos(w1), y + 5.0f * std::sin(w1), kLock, 0, x0, x1); }
                    }
                char lab[160];
                std::snprintf(lab, sizeof(lab), "%s", s == 0 ? "BEFORE: SHIPPED DATABASE" : "AFTER: LAFAN1 BASE");
                text(x0 + 14, 12, lab, kTxt);
                std::snprintf(lab, sizeof(lab), "%s  %.1f M/S", pt.name, double(glm::length(glm::vec2(a.p.velocity.x, a.p.velocity.z))));
                text(x0 + 14, 34, lab, kTxt);
                if (g.clip >= 0) { std::snprintf(lab, sizeof(lab), "%s", sets[s]->runtime->clip(g.clip).name.c_str()); text(x0 + 14, PH - 26, lab, kSep); }
            }
            line(float(PW), 0.0f, float(PW), float(PH - 1), kSep, 0, 0, W);
            std::snprintf(path, sizeof(path), "%s/f_%05d.png", out_dir, frame++);
            stbi_write_png(path, W, H, 3, img.data(), W * 3);
        }
    }
    std::printf("| part | before: slide m/s | before: fastest joint | after: slide m/s | after: fastest joint |\n|---|---:|---|---:|---|\n");
    for (const VidPart& pt : parts) {
        if (!acc[0].count(pt.name)) continue;
        const Acc& a = acc[0][pt.name];
        const Acc& b = acc[1][pt.name];
        std::printf("| %s | %.2f | %.0f %s | %.2f | %.0f %s |\n", pt.name, a.standing ? a.slid / a.standing : 0.0, double(a.peak), a.peak_j.c_str(),
                    b.standing ? b.slid / b.standing : 0.0, double(b.peak), b.peak_j.c_str());
    }
    if (out_dir) std::printf("%d pictures in %s\n", frame, out_dir);
    return 0;
}

// THE AIM'S SHOULDER (vibe_animbench <asset> aimfit; 2026-12-11, agent "lafan"): the rifle aimed, standing, seen from outside
// and in the own view, with the captured aim's upper body (aim_data 1) and without it (0): where each shoulder joint is against
// its rest (up, forward - in the root's frame, cm), the collarbone's elevation (degrees), the butt against the shoulder pocket
// and against the shoulder joint (cm), the trunk's turn against the facing (degrees).
int aimfit_table(const anim::AnimationSet& set) {
    const anim::IAnimationRuntime& rt = *set.runtime;
    const anim::Rig& rig = rt.rig();
    const auto& sk = rt.skeleton();
    const bool has = rt.find_clip("lafan_aim_stand") >= 0;
    std::printf("lafan_aim_stand: %s\n\n", has ? "in the set" : "NOT in the set (aim_data does nothing)");
    std::printf("| view | aim_data | R shoulder up / fwd cm | L shoulder up / fwd cm | R collarbone elev deg | L collarbone elev deg | butt to pocket cm | butt to shoulder joint cm | chest turn deg |\n|---|---:|---|---|---:|---:|---:|---:|---:|\n");
    for (int view = 0; view < 2; ++view)
        for (int ad = 1; ad >= 0; --ad) {
            anim::CharacterAnimator a(set);
            a.tuning.aim_data = float(ad);
            if (const char* e = std::getenv("AIMFIT_BLADE")) a.tuning.aim_blade = float(std::atof(e));
            anim::CharacterAnimationInput in;
            in.dt = 1.0f / 60.0f;
            in.grounded = true;
            in.held = anim::HeldItem::Rifle;
            in.aiming = true;
            in.first_person = view == 0;
            in.sight_aim = view == 1;
            in.eye_local = glm::vec3(0.0f, game::Player::kBodyEyeHeight, -(view == 0 ? 0.04f : 0.11f) / game::Player::kBodyScale);
            in.stand_eye_height = game::Player::kBodyEyeHeight;
            in.ground_height = flat;
            if (view == 1) { in.has_aim_point = true; in.aim_point = in.eye_local + glm::vec3(0.0f, 0.0f, -30.0f); }
            double up[2] = {}, fw[2] = {}, el[2] = {}, bp = 0.0, bj = 0.0, turn = 0.0;
            int n = 0;
            for (int i = 0; i < 180; ++i) {
                a.update(in);
                if (i < 90) continue;
                const auto m = a.model();
                for (int s = 0; s < 2; ++s) {
                    const int sh = rig[s == 0 ? anim::Role::RightArm : anim::Role::LeftArm], cl = rig[s == 0 ? anim::Role::RightShoulder : anim::Role::LeftShoulder];
                    const glm::vec3 p(m[size_t(sh)][3]), r = sk.rest_pos[size_t(sh)], c(m[size_t(cl)][3]);
                    up[s] += (p.y - r.y) * 100.0; fw[s] += -(p.z - r.z) * 100.0;
                    const glm::vec3 d = p - c;
                    el[s] += glm::degrees(std::atan2(d.y, glm::length(glm::vec2(d.x, d.z))));
                }
                bp += a.butt_to_shoulder() * 100.0; bj += a.butt_to_shoulder_joint() * 100.0;
                const int ch = rig[anim::Role::Spine2];
                const glm::vec3 f = glm::mat3(m[size_t(ch)]) * glm::vec3(0, 0, -1);
                turn += glm::degrees(std::atan2(f.x, -f.z));
                ++n;
            }
            std::printf("| %s | %d | %+.1f / %+.1f | %+.1f / %+.1f | %.1f | %.1f | %.1f | %.1f | %+.1f |\n", view == 0 ? "own view" : "outside", ad,
                        up[0] / n, fw[0] / n, up[1] / n, fw[1] / n, el[0] / n, el[1] / n, bp / n, bj / n, turn / n);
        }
    {
        // the rest pose's collarbones, for reference
        for (int s = 0; s < 2; ++s) {
            const int sh = rig[s == 0 ? anim::Role::RightArm : anim::Role::LeftArm], cl = rig[s == 0 ? anim::Role::RightShoulder : anim::Role::LeftShoulder];
            const glm::vec3 d = sk.rest_pos[size_t(sh)] - sk.rest_pos[size_t(cl)];
            std::printf("rest: %s collarbone elevation %.1f deg\n", s == 0 ? "right" : "left", double(glm::degrees(std::atan2(d.y, glm::length(glm::vec2(d.x, d.z))))));
        }
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 2 && std::string(argv[2]) == "aimfit") {      // (2026-12-11, agent "lafan": the aim's shoulder - aimfit_table)
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        return aimfit_table(sset);
    }
    if (argc > 4 && std::string(argv[2]) == "video") {      // (2026-12-11, agent "lafan": two assets side by side - video_table)
        anim::AnimationSet sa, sb;
        std::string swhy;
        if (!sa.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        if (!sb.load(argv[3], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[3], swhy.c_str()); return 1; }
        return video_table(sa, sb, std::string(argv[4]) == "-" ? nullptr : argv[4], argc > 5 ? argv[5] : nullptr);
    }
    if (argc > 2 && std::string(argv[2]) == "holds") {      // (2026-12-10: a held gun as drawn on each body - engine/hold_probe.h)
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        return holds_table(sset, argc > 3 ? argv[3] : nullptr);
    }
    if (argc > 2 && std::string(argv[2]) == "arms") {
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        return arms_table(sset, argc > 3 ? argv[3] : nullptr);
    }
    if (argc > 2 && std::string(argv[2]) == "shoulders") {      // (2026-12-10: each identity's shoulder height, rest against drawn)
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        return shoulders_table(sset, argc > 3 ? argv[3] : nullptr);
    }
    if (argc > 2 && std::string(argv[2]) == "lying") {      // (2026-12-10: somebody lying on a sunbed / a towel, every build, step by step)
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        return lying_table(sset);
    }
    if (argc > 2 && std::string(argv[2]) == "twist") {
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        twist_table(sset);
        return 0;
    }
    if (argc > 2 && (std::string(argv[2]) == "builds" || std::string(argv[2]) == "builds_fit")) {      // (builds_fit: with engine/build_fit.h, contact hands held)
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        return builds_table(sset, argc > 3 && std::string(argv[3]) != "-" ? argv[3] : nullptr, argc > 4 ? argv[4] : nullptr, std::string(argv[2]) == "builds_fit");
    }
    if (argc > 2 && std::string(argv[2]) == "limits") {
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        return limits_cost(sset);
    }
    if (argc > 2 && std::string(argv[2]) == "audit") {
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        return audit_table(sset, argc > 3 && std::string(argv[3]) != "-" ? argv[3] : nullptr, argc > 4 ? argv[4] : nullptr);
    }
    if (argc < 2) { std::fprintf(stderr, "usage: vibe_animbench <soldier.qanim> [seconds per case | slide]\n"); return 2; }
    if (argc > 2 && std::string(argv[2]) == "slide") {
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        slide_table(sset);
        return 0;
    }
    if (argc > 2 && std::string(argv[2]) == "posture") {
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        posture_table(sset);
        return 0;
    }
    if (argc > 4 && std::string(argv[2]) == "sheet") {
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        sheet(sset, argv[3], argv[4], argc > 5 ? std::max(1, std::atoi(argv[5])) : 6, argc > 6 ? float(std::atof(argv[6])) : 0.0f);
        return 0;
    }
    if (argc > 3 && std::string(argv[2]) == "poses") {
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        return clip_poses(sset, argv[3]);
    }
    if (argc > 2 && std::string(argv[2]) == "moves") {
        anim::AnimationSet sset;
        std::string swhy;
        if (!sset.load(argv[1], &swhy)) { std::fprintf(stderr, "%s: %s\n", argv[1], swhy.c_str()); return 1; }
        moves_table(sset);
        return 0;
    }
    const float seconds = argc > 2 ? float(std::atof(argv[2])) : 4.0f;
    anim::AnimationSet set;
    std::string why;
    if (!set.load(argv[1], &why)) { std::fprintf(stderr, "%s: %s\n", argv[1], why.c_str()); return 1; }
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    std::printf("asset: %d clips, %.2f MB compressed clips, motion database %u frames %.2f MB; %u hardware threads\n",
                set.runtime->num_clips(), double(set.runtime->clip_bytes()) / 1048576.0, set.db.frames(),
                double(set.db.memory_bytes()) / 1048576.0, cores);
    // per-character memory: build one and count its buffers by allocation
    {
        const size_t joints = size_t(set.runtime->skeleton().size());
        const size_t pose = joints * (5 * sizeof(anim::Transform) + 2 * sizeof(glm::mat4) + 4 * sizeof(glm::vec3));
        std::printf("per character: about %.1f kB of pose buffers (%zu joints) plus the runtime's sampling caches\n", double(pose) / 1024.0, joints);
    }
    std::printf("\n| characters | levels | threads | ms / frame p50 | p95 | p99 | us / character (mean) | allocations in update |\n");
    std::printf("|---:|---|---:|---:|---:|---:|---:|---:|\n");
    struct Case { const char* name; int (*lod)(int, int); };
    const Case cases[] = { { "all 0 (full)", all0 }, { "all 1", all1 }, { "all 2", all2 }, { "all 3 (unseen)", all3 }, { "mix 8/24/64/rest", mixed } };
    for (int n : { 1, 8, 16, 32, 64, 128, 256, 512, 1000 }) {
        for (const Case& c : cases) {
            if (c.lod == mixed && n < 128) continue;
            if ((c.lod == all1 || c.lod == all2 || c.lod == all3) && n != 64 && n != 1000) continue;
            const Stat s = run_case(set, n, seconds, c.lod, 1);
            std::printf("| %d | %s | 1 | %.3f | %.3f | %.3f | %.2f | %lld |\n", n, c.name, s.p50, s.p95, s.p99, s.mean * 1000.0 / double(n), s.allocs);
            std::fflush(stdout);
        }
        if (n >= 64) {
            const Stat s = run_case(set, n, seconds, all0, cores);
            std::printf("| %d | all 0 (full) | %u | %.3f | %.3f | %.3f | %.2f | - |\n", n, cores, s.p50, s.p95, s.p99, s.mean * 1000.0 / double(n));
            std::fflush(stdout);
        }
    }
    {
        const double looked = double(set.db.rows_looked_at()), skipped = double(set.db.rows_skipped());
        std::printf("\npose searches looked at %.0f %% of the rows they could have (whole blocks skipped by their bounds)\n",
                    100.0 * looked / std::max(looked + skipped, 1.0));
    }
    return 0;
}
