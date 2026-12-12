#include "anim/gait_harness.h"

#include "anim/mbricks_policy.h"
#include "game/animlab_script.h"
#include "game/player.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vibe::anim::gait {

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kDeg = 57.2957795f;

float wrap_pi(float a) { return std::remainder(a, 2.0f * kPi); }

// tps.cpp's springs (critically damped, by half-life)
void spring(float& x, float& v, float target, float halflife, float dt) {
    const float y = 2.0f * 0.69314718f / std::max(halflife, 1e-4f);
    const float j0 = x - target, j1 = v + j0 * y;
    const float e = std::exp(-y * dt);
    x = e * (j0 + j1 * dt) + target;
    v = e * (v - j1 * y * dt);
}
void spring_angle(float& x, float& v, float target, float halflife, float dt) {
    spring(x, v, x + wrap_pi(target - x), halflife, dt);
    x = wrap_pi(x);
}

float ramp(float t, float a, float b) { return std::clamp((t - a) / std::max(b - a, 1e-4f), 0.0f, 1.0f); }

// ---- the scenarios ----
// (paces: the stick at 0.45 is the 1.8 m/s walk the test scripts use; a key is the 4 m/s run; sprint 6.8; aiming caps at 1.8)
Keys k_walk(float) { Keys k; k.ay = 0.45f; return k; }
Keys k_run(float) { Keys k; k.ay = 1.0f; return k; }
Keys k_sprint(float) { Keys k; k.ay = 1.0f; k.sprint = true; return k; }
Keys k_start_stop(float t) { Keys k; if (t >= 1.0f && t < 4.0f) k.ay = 0.45f; return k; }
Keys k_run_start_stop(float t) { Keys k; if (t >= 1.0f && t < 3.5f) k.ay = 1.0f; return k; }
Keys k_turn90(float t) { Keys k; k.ay = 0.45f; k.view_yaw = 0.5f * kPi * ramp(t, 1.0f, 1.4f); return k; }
Keys k_turn180(float t) { Keys k; k.ay = 0.45f; k.view_yaw = kPi * ramp(t, 1.0f, 1.5f) * 0.999f; return k; }
Keys k_strafe(float t) { Keys k; k.ax = t < 3.0f ? 0.45f : -0.45f; return k; }
Keys k_strafe_run(float t) { Keys k; k.ax = t < 3.0f ? 1.0f : -1.0f; return k; }
Keys k_aim_walk(float t) { Keys k; k.aiming = true; k.ay = t < 3.0f ? 1.0f : -1.0f; return k; }
Keys k_slope(float) { Keys k; k.ay = 0.45f; return k; }

std::vector<Scenario> make_scenarios() {
    std::vector<Scenario> s = {
        { "walk",           2.0f, 6.0f, 0.0f, k_walk },
        { "run",            2.0f, 4.0f, 0.0f, k_run },
        { "sprint",         2.0f, 4.0f, 0.0f, k_sprint },
        { "start_stop",     1.0f, 6.0f, 0.0f, k_start_stop },
        { "run_start_stop", 1.0f, 5.0f, 0.0f, k_run_start_stop },
        { "turn90",         2.0f, 4.0f, 0.0f, k_turn90 },
        { "turn180",        2.0f, 4.0f, 0.0f, k_turn180 },
        { "strafe",         2.0f, 6.0f, 0.0f, k_strafe },
        { "strafe_run",     2.0f, 6.0f, 0.0f, k_strafe_run },
        { "aim_walk",       2.0f, 6.0f, 0.0f, k_aim_walk },
        { "slope",          2.0f, 6.0f, 8.0f, k_slope },
    };
    // the animation lab's scripts (game/animlab_script.h), those on flat ground, after its settling second standing
    for (const game::animlab::Scenario& ls : game::animlab::scenarios()) {
        const std::string n = ls.name;
        if (n.rfind("ramp", 0) == 0 || n == "stairs") continue;
        const game::animlab::Scenario* lp = &ls;
        s.push_back({ "lab_" + n, game::animlab::kSettle, game::animlab::duration(ls), 0.0f, [lp](float t) {
            const game::animlab::Cmd c = game::animlab::sample(*lp, t);
            Keys k; k.ax = c.ax; k.ay = c.ay; k.sprint = c.sprint; k.aiming = c.aim; k.view_yaw = c.yaw;
            return k;
        } });
    }
    return s;
}

struct Ground { float tan_slope; };
float ground_fn(void* u, float, float z) { return -z * static_cast<const Ground*>(u)->tan_slope; }

void apply_tune(AnimTuning& tu, const std::string& k, float v) {      // (a few switches to find a cause: vibe_animgait --tune.<name>=<v>)
    if (k == "foot_lock") tu.foot_lock = v != 0.0f;
    else if (k == "foot_ik") tu.foot_ik = v != 0.0f;
    else if (k == "stride_warp") tu.stride_warp = v != 0.0f;
    else if (k == "orient_warp") tu.orient_warp = v != 0.0f;
    else if (k == "touchdown") tu.touchdown = v != 0.0f;
    else if (k == "reach_keep") tu.reach_keep = v != 0.0f;
    else if (k == "lean") tu.lean_strength = v;
    else if (k == "foot_release_halflife") tu.foot_release_halflife = v;
    else if (k == "foot_lock_break") tu.foot_lock_break = v;
    else if (k == "lock_reach") tu.lock_reach = v;
    else if (k == "stride_leg") tu.stride_leg = v;
    else if (k == "stride_reach") tu.stride_reach = v;
    else if (k == "counter_rotation") tu.counter_rotation = v;
    else if (k == "leg_soft") tu.leg_soft = v;
    else if (k == "pivot_break") tu.pivot_break = v;
    else if (k == "recover_step_min") tu.recover_step_min = v;
    else if (k == "lock_max_warp_rate") tu.lock_max_warp_rate = v;
    else std::fprintf(stderr, "gait: unknown tuning %s\n", k.c_str());
}

}  // namespace

const std::vector<Scenario>& scenarios() { static const std::vector<Scenario> s = make_scenarios(); return s; }

const Scenario* find_scenario(const std::string& name) {
    for (const Scenario& s : scenarios()) if (name == s.name) return &s;
    return nullptr;
}

Metrics run(const AnimationSet& set, const Scenario& sc, std::vector<Frame>* frames, const Options& opt) {
    const IAnimationRuntime& rt = *set.runtime;
    const SkeletonDef& sk = rt.skeleton();
    const Rig& rig = rt.rig();
    const float dt = 1.0f / 60.0f;
    Ground gr{ std::tan(sc.slope_deg / kDeg) };
    game::Player p;
    p.position = glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
    p.on_ground = true;
    const std::vector<collision::AABB> world{ { glm::vec3(-1e5f, -1.0f, -1e5f), glm::vec3(1e5f, 0.0f, 1e5f) } };
    CharacterAnimator an(set);
    if (opt.matcher) an.tuning.matcher = *opt.matcher;
    if (opt.inertial_halflife > 0.0f) an.tuning.inertial_halflife = opt.inertial_halflife;
    an.tuning.predict_slow_push = opt.slow_push;
    for (const auto& [k, v] : opt.tune) apply_tune(an.tuning, k, v);
    {   // the third-person weapon style (tps.cpp tps_weapon_style), as vibe_animbench posture
        WeaponDef& w = an.weapon;
        w.ready_shift = glm::vec3(0.02f, -0.25f, 0.09f); w.ready_pitch = -0.52f; w.ready_yaw = 0.22f;
        w.hip_fire_hold = 0.4f; w.recoil_duration = 0.12f; w.eye_relief = 0.09f;
    }
    // tps.cpp tps_body_frame: the aim springs after the view; the body after the aim (aiming, or third_person_strafe) or
    // after its travel (face_travel: the default since 2026-12-12)
    float aim_yaw = 0.0f, aim_v = 0.0f, body_yaw = 0.0f, body_v = 0.0f;
    bool turning = false;
    float aim_w = opt.face_travel ? 0.0f : 1.0f, aim_w_v = 0.0f, view_rate = 0.0f, last_view = 0.0f;
    PaceSync pace;
    mbricks::PolicyGate gate;
    GaitMeter meter(rt);
    bool mb_on = false;
    uint32_t last_sw = 0;

    const int n_pre = int(std::lround(sc.preroll / dt)), n = int(std::lround(sc.seconds / dt));
    for (int i = -n_pre; i < n; ++i) {
        const float t = float(i) * dt;
        const Keys k = sc.keys(std::max(t, 0.0f));
        game::PlayerInput pin{};
        pin.ax = k.ax; pin.ay = k.ay; pin.sprint = k.sprint; pin.aiming = k.aiming;
        p.yaw = k.view_yaw;
        game::update_player(p, pin, world, dt * 0.5f);      // (the game's 120 Hz physics)
        game::update_player(p, pin, world, dt * 0.5f);
        // the body frame
        spring_angle(aim_yaw, aim_v, k.view_yaw, 0.035f, dt);
        const glm::vec2 hv(p.velocity.x, p.velocity.z);
        const bool keys = std::abs(k.ax) > 0.0f || std::abs(k.ay) > 0.0f;
        const bool moving = keys && glm::dot(hv, hv) > 0.36f;
        const bool aim = !opt.face_travel || k.aiming;      // (tps.cpp: third_person_strafe, or the right mouse)
        const float twist = wrap_pi(aim_yaw - body_yaw);
        float target = body_yaw, half = 0.12f;
        if (aim) {
            if (moving) { target = aim_yaw; half = 0.08f; turning = false; }
            else {
                if (std::abs(twist) > 1.13f) turning = true;
                if (turning) { target = aim_yaw; half = 0.10f; if (std::abs(twist) < 0.07f) turning = false; }
            }
        } else {
            turning = false;
            if (moving) target = std::atan2(hv.x, -hv.y);
        }
        spring_angle(body_yaw, body_v, target, half, dt);
        spring(aim_w, aim_w_v, aim ? 1.0f : 0.0f, aim ? 0.05f : 0.12f, dt);
        aim_w = std::clamp(aim_w, 0.0f, 1.0f);
        view_rate += (std::clamp(wrap_pi(k.view_yaw - last_view) / dt, -12.0f, 12.0f) - view_rate) * (1.0f - std::exp(-dt * 10.0f));
        last_view = k.view_yaw;
        const glm::vec3 fwd(std::sin(body_yaw), 0.0f, -std::cos(body_yaw)), right(std::cos(body_yaw), 0.0f, std::sin(body_yaw));
        const glm::vec2 mv = pin.move_axis();
        const glm::vec3 vf(std::sin(k.view_yaw), 0.0f, -std::cos(k.view_yaw)), vr(std::cos(k.view_yaw), 0.0f, std::sin(k.view_yaw));
        const glm::vec3 wish = vf * mv.y + vr * mv.x;
        glm::vec3 desired(0.0f);
        if (glm::dot(wish, wish) > 1e-6f) desired = glm::normalize(wish) * game::kPlayerMove.max_walk_speed * game::pace_mult(k.sprint, false, k.aiming) * std::min(glm::length(mv), 1.0f);
        glm::vec3 feet = p.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f) - fwd * 0.11f;
        // the drawn root's human pace and soft sync (pace_sync.h; player_body.cpp)
        const glm::vec2 drawn = pace.update(glm::vec2(feet.x, feet.z), hv, glm::vec2(desired.x, desired.z), opt.pace_params, dt, opt.pace);
        if (opt.pace_sync) { feet.x = drawn.x; feet.z = drawn.y; }
        feet.y = ground_fn(&gr, feet.x, feet.z);

        CharacterAnimationInput in;
        in.dt = dt;
        in.position = feet;
        in.velocity = p.velocity;
        if (opt.pace) {
            if (opt.pace_sync) in.velocity = glm::vec3(pace.drawn_vel.x, 0.0f, pace.drawn_vel.y);
            in.pace = true;
            in.pace_vel = glm::vec3(pace.vel.x, 0.0f, pace.vel.y);
            in.pace_acc = glm::vec3(pace.acc.x, 0.0f, pace.acc.y);
            in.pace_start_time = opt.pace_params.start_time; in.pace_stop_time = opt.pace_params.stop_time; in.pace_turn_rate = opt.pace_params.turn_rate;
        }
        in.face_travel = opt.face_travel && !aim;
        in.view_yaw_rate = view_rate;
        if (gr.tan_slope != 0.0f) in.velocity.y = -in.velocity.z * gr.tan_slope;
        in.desired_velocity = desired;
        in.facing_yaw = body_yaw;
        in.aim_yaw = std::clamp(wrap_pi(aim_yaw - body_yaw), -1.55f, 1.55f) * aim_w;
        in.grounded = p.on_ground;
        in.crouch = 0.0f;
        const float S = game::Player::kBodyScale;
        in.eye_local = glm::vec3(0.0f, game::Player::kHalfExtents.y + p.eye_offset_y(), -0.11f) / S;
        in.stand_eye_height = game::Player::kBodyEyeHeight;
        in.first_person = false;
        in.sight_aim = true;
        in.aiming = k.aiming;
        in.held = HeldItem::Rifle;
        in.has_aim_point = true;
        in.aim_point = in.eye_local + glm::vec3(std::sin(in.aim_yaw) * 30.0f, 0.0f, -std::cos(in.aim_yaw) * 30.0f);
        if (gr.tan_slope != 0.0f) { in.ground_height = ground_fn; in.ground_user = &gr; }
        an.update(in);

        // the MotionBricks policy (selective), as mbricks_player.cpp classifies the player
        {
            mbricks::LocoIn li;
            const glm::vec3 v = glm::length(glm::vec2(in.desired_velocity.x, in.desired_velocity.z)) > 0.1f ? in.desired_velocity : in.velocity;
            li.wish_fwd = glm::dot(v, fwd);
            li.wish_right = glm::dot(v, right);
            if (glm::length(glm::vec2(v.x, v.z)) > 0.3f) {
                const glm::vec2 d = glm::normalize(glm::vec2(v.x, v.z)) * mbricks::kStairsProbe;
                li.stairs = mbricks::stairs_ahead(ground_fn(&gr, feet.x, feet.z), ground_fn(&gr, feet.x + d.x, feet.z + d.y));
            }
            const bool on = gate.update(mbricks::uses_model(mbricks::classify(li), mbricks::kSelective), dt);
            mb_on = on;
        }

        // ---- measures ----
        const auto model = an.model();
        const AnimDebug& g = an.debug();
        meter.frame(model, an.local(), feet, body_yaw, g, glm::length(hv), dt, i >= 0, t, gr.tan_slope != 0.0f ? ground_fn : nullptr, &gr, mb_on);
        const bool sw = g.switches != last_sw;
        last_sw = g.switches;
        if (static const char* tr = std::getenv("VIBE_GAIT_TRACE"); tr && i >= 0 && (*tr == '*' || sc.name == tr)) {      // VIBE_GAIT_TRACE=<scenario|*>: every frame of the harness's run on stdout
            float ext[2] = {};      // (each leg's hip-to-ankle distance as a share of its length: 0.998 is the IK's stop)
            for (int s = 0; s < 2; ++s) {
                const int u = rig[s == 0 ? Role::LeftUpLeg : Role::RightUpLeg], l = rig[s == 0 ? Role::LeftLeg : Role::RightLeg], f = rig[s == 0 ? Role::LeftFoot : Role::RightFoot];
                const glm::vec3 pu(model[size_t(u)][3]), pl(model[size_t(l)][3]), pf(model[size_t(f)][3]);
                ext[s] = glm::length(pf - pu) / (glm::length(pl - pu) + glm::length(pf - pl));
            }
            const int pj = meter.last_pop_joint();
            std::printf("  t %.3f pop %5.1f %-12s turn %5.1f | %s %.2f%s%s | lock %d%d contact %d%d lag %.3f %.3f ext %.3f %.3f knee %.1f | rate %.2f stride %.2f warp %.2f | v %.2f anim %.2f e %.3f\n",
                        double(t), double(meter.last_pop()), pj >= 0 ? sk.names[size_t(pj)].c_str() : "-", double(meter.last_turn()), g.clip >= 0 ? rt.clip(g.clip).name.c_str() : "-",
                        double(g.clip_time), g.mirrored ? " M" : "", sw ? " SWITCH" : "", int(g.locked[0]), int(g.locked[1]), int(g.contact[0]), int(g.contact[1]),
                        double(g.lock_lag[0]), double(g.lock_lag[1]), double(ext[0]), double(ext[1]), double(meter.last_knee()),
                        double(g.rate), double(g.stride), double(g.warp), double(g.speed),
                        double(g.anim_speed), double(g.inertial_energy));
        }
        if (frames && i >= 0) {
            Frame f;
            f.model.resize(model.size());
            for (size_t j = 0; j < model.size(); ++j) f.model[j] = glm::vec3(model[j][3]);
            f.feet = feet;
            f.yaw = body_yaw;
            f.mirrored = g.mirrored;
            f.switched = sw;
            frames->push_back(std::move(f));
        }
    }
    return meter.result();
}

}  // namespace vibe::anim::gait
