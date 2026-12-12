#include "anim/character_animator.h"
#include "anim/aim_grid.h"
#include "anim/arm_swivel.h"
#include "anim/pace_sync.h"
#include "anim/shoulder_girdle.h"

#include "game/player.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace vibe::anim {

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kDipHalflife = 0.13f;      // seconds: how quickly the pelvis gives under a landing and comes back (0.10 until the knees took it, 2026-12-01)

float smooth01(float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }

glm::quat rot_x(float a) { return glm::angleAxis(a, glm::vec3(1.0f, 0.0f, 0.0f)); }

// The kick of a shot: quickly back to the full stroke, then forward again.
float recoil_curve(float t_remaining, float duration) {
    if (t_remaining <= 0.0f || duration <= 0.0f) return 0.0f;
    const float t = 1.0f - t_remaining / duration;
    if (t < 0.30f) return smooth01(t / 0.30f);
    return std::cos((t - 0.30f) / 0.70f * 1.57079632f);
}

glm::vec3 model_to_world_vec(glm::vec3 m, float yaw) {
    const float s = std::sin(yaw), c = std::cos(yaw);
    return glm::vec3(c * m.x - s * m.z, m.y, s * m.x + c * m.z);        // right * x + up * y - forward * z
}
glm::vec3 world_to_model_vec(glm::vec3 w, float yaw) {
    const float s = std::sin(yaw), c = std::cos(yaw);
    return glm::vec3(c * w.x + s * w.z, w.y, -s * w.x + c * w.z);
}

double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

const WeaponDef& default_rifle() {
    static const WeaponDef w{};
    return w;
}

bool AnimationSet::load(const char* path, std::string* why) {
    AnimAsset asset;
    if (!asset.load(path, why)) return false;
    if (!init(asset, why)) return false;
    asset_bytes = asset.skeleton_blob.size() + asset.motion_blob.size();
    for (const auto& b : asset.clip_blobs) asset_bytes += b.size();
    return true;
}

bool AnimationSet::init(const AnimAsset& asset, std::string* why) {
    runtime.reset();
    db = MotionDatabase{};
    std::unique_ptr<IAnimationRuntime> rt = create_runtime(asset, why);
    if (!rt) return false;
    if (!db.load(asset.motion_blob.data(), asset.motion_blob.size(), asset.skeleton.rig_id(), why)) return false;
    for (const MotionRange& r : db.ranges())
        if (r.clip < 0 || r.clip >= rt->num_clips()) { if (why) *why = "motion database names a clip the asset does not have"; db = MotionDatabase{}; return false; }
    if (!rt->rig().complete()) { if (why) *why = "the skeleton lacks a joint the animation needs"; db = MotionDatabase{}; return false; }
    const SkeletonDef& s = rt->skeleton();
    face = Face{};
    face.jaw = s.find("Jaw");
    for (int side = 0; side < 2; ++side) {
        const std::string S = side == 0 ? "Left" : "Right";
        face.eye[side] = s.find(S + "Eye");
        face.lid_up[side] = s.find(S + "UpperLid");
        face.lid_lo[side] = s.find(S + "LowerLid");
        face.brow[side] = s.find(S + "Brow");
    }
    face.ok = face.eye[0] >= 0 && face.eye[1] >= 0 && face.lid_up[0] >= 0 && face.lid_up[1] >= 0;
    static const char* const kFingers[4] = { "Index", "Middle", "Ring", "Pinky" };
    for (int side = 0; side < 2; ++side) {
        const std::string S = side == 0 ? "LeftHand" : "RightHand";
        Hand& h = hand[side];
        for (int f = 0; f < 4; ++f)
            for (int j = 0; j < 3; ++j) h.finger[f][j] = s.find(S + kFingers[f] + char('1' + j));
        for (int j = 0; j < 3; ++j) h.thumb[j] = s.find(S + "Thumb" + char('1' + j));
        const int hd = s.find(S), i1 = h.finger[0][0], m1 = h.finger[1][0], p1 = h.finger[3][0];
        h.ok = hd >= 0 && i1 >= 0 && m1 >= 0 && p1 >= 0;
        if (h.ok) {
            h.a0 = glm::normalize(s.rest_pos[size_t(m1)] - s.rest_pos[size_t(hd)]);
            h.n0 = glm::normalize(glm::cross(h.a0, s.rest_pos[size_t(i1)] - s.rest_pos[size_t(p1)]));
            if (h.n0.y > 0.0f) h.n0 = -h.n0;                       // palms face down in the rest pose
            h.b0 = glm::cross(h.a0, h.n0);
            h.palm = glm::length(s.rest_pos[size_t(m1)] - s.rest_pos[size_t(hd)]);
            h.index_side = glm::dot(h.b0, s.rest_pos[size_t(i1)] - s.rest_pos[size_t(p1)]) < 0.0f ? 1.0f : -1.0f;
            for (int f = 0; f < 4; ++f) {           // (the last bone's length: its tail, else as long as the bone before it)
                const int l = h.finger[f][2], m = h.finger[f][1];
                if (l < 0) continue;
                glm::vec3 t = size_t(l) < s.rest_tail.size() ? s.rest_tail[size_t(l)] - s.rest_pos[size_t(l)] : glm::vec3(0.0f);
                const glm::vec3 prev = m >= 0 ? s.rest_pos[size_t(l)] - s.rest_pos[size_t(m)] : h.a0 * 0.02f;
                if (glm::length(t) < 1e-4f || glm::length(t) > 2.0f * glm::length(prev)) t = prev * 0.85f;
                h.tip[f] = t;
            }
        }
    }
    // Standing height of the hips: the median over the idle captures.
    std::vector<float> ys;
    for (const MotionRange& r : db.ranges())
        if ((r.tags & kTagIdle) && (r.tags & kTagLocomotion))
            for (uint32_t f = r.first; f < r.first + r.count; f += 4) ys.push_back(db.info(f).hips_y);
    stand_hips = s.rest_pos[size_t(rt->rig()[Role::Hips])].y;
    if (!ys.empty()) { std::nth_element(ys.begin(), ys.begin() + ptrdiff_t(ys.size() / 2), ys.end()); stand_hips = ys[ys.size() / 2]; }
    runtime = std::move(rt);
    build_masks();
    return true;
}

CharacterAnimator::CharacterAnimator(const AnimationSet& set) : set_(set) {
    tuning.move = game::kPlayerMove;
    const size_t n = size_t(set_.runtime->skeleton().size());
    ctx_ = set_.runtime->create_context(3);       // (0: what plays, 1: where it goes next, 2: the clip layer)
    {   // (the root's children carry a jump of the root in their blends: Inertializer::set_fold)
        const SkeletonDef& sk = set_.runtime->skeleton();
        for (int j = 1; j < sk.size(); ++j) if (sk.parents[size_t(j)] == 0) root_children_.push_back(j);
    }
    pose_.resize(n); src_.resize(n); next_.resize(n); scratch_.resize(n); good_.resize(n);
    model_.resize(n); good_model_.resize(n);
    reset();
}

void CharacterAnimator::reset() {
    const IAnimationRuntime& rt = *set_.runtime;
    rt.rest_pose(pose_);
    rt.local_to_model(*ctx_, pose_, model_);
    inert_.reset(rt.skeleton().size());
    post_.reset(rt.skeleton().size()); post_lod_ = -1; warp_had_ = false; warp_carry_ = glm::vec3(0.0f);
    inert_.set_fold(root_children_); post_.set_fold(root_children_);
    match_ = MatcherState{};
    air_ = AirborneState{};
    cur_ = MatcherOutput{};
    started_ = have_good_ = false;
    gun_init_ = l_roll_init_ = false; pole_prev_ok_[0] = pole_prev_ok_[1] = false; stow_w_ = stow_v_ = 0.0f;      // (the weapon holds' eased choices: arms())
    gun_mov_s_ = gun_mov_v_ = gun_rot_s_ = gun_rot_v_ = glm::vec3(0.0f); l_roll_s_ = l_roll_v_ = 0.0f;
    imp_on_ = false; imp_th_.clear(); imp_w_.clear();
    yaw_rate_ = prev_yaw_ = time_ = reload_u_ = 0.0f;
    prev_vel_ = glm::vec3(0.0f);
    shot_seq_ = reload_seq_ = 0;
    held_ = HeldItem::Rifle;
    muzzle_pos_ = glm::vec3(0.0f);
    muzzle_dir_ = glm::vec3(0.0f, 0.0f, -1.0f);
    accel_ = glm::vec3(0.0f);
    rate_ = stride_ = 1.0f;
    warp_ = hips_warp_ = foot_warp_ = lean_roll_ = lean_roll_v_ = lean_pitch_ = lean_pitch_v_ = 0.0f;
    snap_axis_ = 0.0f;
    snap_on_ = strafe_run_ = false;
    flinch_pitch_ = flinch_pitch_v_ = flinch_roll_ = flinch_roll_v_ = 0.0f;
    mag_visible_ = false;
    dip_ = dip_v_ = pelvis_ik_ = pelvis_ik_v_ = 0.0f;
    for (Lock& l : lock_) l = Lock{};
    legs_yaw_ = dyaw_ = still_t_ = 0.0f; legs_turning_ = false;
    posture_init_ = false; chest_swing_ = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    prev_pitch_ = pitch_rate_ = 0.0f;
    fp_sway_ = fp_sway_v_ = glm::vec2(0.0f); fp_lag_ = fp_lag_v_ = fp_hips_mean_ = glm::vec3(0.0f);
    fp_sprint_ = fp_sprint_v_ = fp_air_ = fp_air_v_ = 0.0f; fp_land_ = fp_land_v_ = 0.0f; fp_init_ = false; cam_bob_ = cam_bob_v_ = glm::vec4(0.0f); cam_contact_[0] = cam_contact_[1] = false;
    recoil_t_ = 0.0f; reload_t_ = -1.0f; reload_w_ = 0.0f; equip_t_ = 1.0f;
    aim_w_ = 1.0f; since_shot_ = 1e9f; carry_w_ = 0.0f;
    rng_ = 0x9E3779B9u; rng_seeded_ = false;
    gaze_mode_ = 0; gaze_left_ = 0.0f; gaze_yaw_t_ = gaze_pitch_t_ = 0.0f;
    gaze_half_ = 0.45f; gaze_sweep_ = gaze_sweep_to_ = 0.0f;
    gaze_yaw_ = gaze_yaw_v_ = gaze_pitch_ = gaze_pitch_v_ = gaze_w_ = 0.0f;
    shift_left_ = 3.0f; shift_t_ = shift_ = shift_v_ = 0.0f;
    blink_left_ = 2.0f; blink_t_ = -1.0f; lid_ = 0.0f; blinks_ = 0;
    eye_yaw_ = eye_pitch_ = dart_yaw_ = dart_pitch_ = 0.0f; dart_left_ = 1.0f;
    jaw_ = jaw_v_ = brow_ = brow_v_ = 0.0f; gaze_want_yaw_ = gaze_want_pitch_ = 0.0f;
    style_ = PersonStyle{}; style_of_ = 0; action_mirror_ = false;
    layer_clip_ = kNoClip; layer_mask_ = LayerMask::UpperBody; layer_t_ = layer_w_ = layer_wv_ = layer_eff_ = 0.0f;
    gest_ = Gesture::None; gest_side_ = 1; gest_t_ = gest_dur_ = gest_w_ = 0.0f; fidget_left_ = 6.0f;
    gesture_seq_ = look_id_ = 0; gest_look_yaw_ = gest_look_pitch_ = hips_shift_ = 0.0f; sit_w_ = -1.0f;
    hlook_w_ = hlook_wv_ = hlook_yaw_ = hlook_yaw_v_ = hlook_pitch_ = hlook_pitch_v_ = hlook_eye_yaw_ = hlook_eye_pitch_ = 0.0f; hlook_set_ = false;
    layer_prev_eff_ = gest_prev_w_ = 0.0f;
    layer_pa_.assign(pose_.size(), glm::quat(1.0f, 0.0f, 0.0f, 0.0f)); layer_pb_ = layer_pa_;
    weapon_fire_offset_ = glm::mat4(1.0f);
    stand_hips_ = set_.stand_hips;
    weapon_offset_ = glm::mat4(1.0f);
    dbg_ = AnimDebug{};
}

glm::quat CharacterAnimator::model_rotation(int joint) const {
    const std::vector<int>& par = set_.runtime->skeleton().parents;
    glm::quat q = pose_[size_t(joint)].r;
    for (int p = par[size_t(joint)]; p >= 0; p = par[size_t(p)]) q = pose_[size_t(p)].r * q;
    return q;
}

void CharacterAnimator::rotate_in_model(int joint, const glm::quat& q) {
    const int p = set_.runtime->skeleton().parents[size_t(joint)];
    const glm::quat P = p >= 0 ? model_rotation(p) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    pose_[size_t(joint)].r = glm::normalize(glm::inverse(P) * q * P * pose_[size_t(joint)].r);
}

float CharacterAnimator::ground_at(const CharacterAnimationInput& in, glm::vec3 m) const {
    if (!in.ground_height) return 0.0f;
    const glm::vec3 w = in.position + model_to_world_vec(m, in.facing_yaw);
    const float g = in.ground_height(in.ground_user, w.x, w.z) - in.position.y;
    return std::isfinite(g) ? g : 0.0f;
}

// Joints a -> b -> c: c goes to `target` as far as the limb reaches. Each bone is turned the
// shortest way from where it pointed to where the solution puts it, so the twist the pose had
// along the bones is kept (no rolled thighs or forearms); c keeps its orientation. The middle
// joint bends toward `pole` (model space), or the way it already bends if none is given.
void CharacterAnimator::fit_limb(int a, int b, int c, glm::vec3 target, const glm::vec3* pole, bool from_rest, float soft) {
    const glm::vec3 pa(model_[size_t(a)][3]), pb0(model_[size_t(b)][3]), pc0(model_[size_t(c)][3]);
    const float l1 = glm::length(pb0 - pa), l2 = glm::length(pc0 - pb0);
    if (l1 < 1e-5f || l2 < 1e-5f) return;
    glm::vec3 d = target - pa;
    float dist = glm::length(d);
    if (dist < 1e-4f) return;
    const glm::vec3 dir = d / dist;
    if (soft > 0.0f) {      // (soft IK: within `soft` of full length the reach eases off - no dead stop, no snap out of it)
        const float L = l1 + l2, s = soft * L, ds = L - s;
        if (dist > ds) dist = ds + s * (1.0f - std::exp(-(dist - ds) / s));
    }
    dist = std::clamp(dist, std::abs(l1 - l2) + 0.01f, (l1 + l2) * 0.998f);
    const float ca = std::clamp((l1 * l1 + dist * dist - l2 * l2) / (2.0f * l1 * dist), -1.0f, 1.0f);
    glm::vec3 pp = pole ? *pole : (pb0 - pa);
    pp -= dir * glm::dot(pp, dir);
    if (glm::dot(pp, pp) < 1e-8f) {
        pp = glm::vec3(0.0f, 0.0f, -1.0f) - dir * glm::dot(glm::vec3(0.0f, 0.0f, -1.0f), dir);
        if (glm::dot(pp, pp) < 1e-8f) pp = glm::vec3(1.0f, 0.0f, 0.0f) - dir * dir.x;
    }
    pp = glm::normalize(pp);
    const glm::vec3 pb = pa + dir * (l1 * ca) + pp * (l1 * std::sqrt(std::max(0.0f, 1.0f - ca * ca)));
    const glm::vec3 pc = pa + dir * dist;
    const glm::quat Ra = glm::quat_cast(glm::mat3(model_[size_t(a)])), Rb = glm::quat_cast(glm::mat3(model_[size_t(b)])),
                    Rc = glm::quat_cast(glm::mat3(model_[size_t(c)]));
    const SkeletonDef& sk = set_.runtime->skeleton();
    const int par = sk.parents[size_t(a)];
    const glm::quat P = par >= 0 ? glm::quat_cast(glm::mat3(model_[size_t(par)])) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    glm::quat Ra2, Rb2;
    if (from_rest) {
        // A limb placed from scratch (an arm on a weapon): turned from its rest pose on the body,
        // not from where the capture has it. A running arm swings far behind the body, and the
        // shortest turn from there to the weapon goes over the top one frame and under the next.
        Ra2 = quat_from_to(P * glm::normalize(sk.rest_local(b)), glm::normalize(pb - pa)) * P;
        Rb2 = quat_from_to(Ra2 * glm::normalize(sk.rest_local(c)), glm::normalize(pc - pb)) * Ra2;
    } else {
        // A limb adjusted (a foot moved a little): the capture's own pose, turned the least.
        Ra2 = quat_from_to(glm::normalize(pb0 - pa), glm::normalize(pb - pa)) * Ra;
        Rb2 = quat_from_to(glm::normalize(pc0 - pb0), glm::normalize(pc - pb)) * Rb;
    }
    pose_[size_t(a)].r = glm::normalize(glm::inverse(P) * Ra2);
    pose_[size_t(b)].r = glm::normalize(glm::inverse(Ra2) * Rb2);
    pose_[size_t(c)].r = glm::normalize(glm::inverse(Rb2) * Rc);
    set_.runtime->local_to_model(*ctx_, pose_, model_, a);
}

void CharacterAnimator::update(const CharacterAnimationInput& in) {
    const double t0 = now_ms();
    const IAnimationRuntime& rt = *set_.runtime;
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    time_ += dt;
    dbg_.lod = in.lod;
    dbg_.search_ms = 0.0f;
    grip_pin_[0] = grip_pin_[1] = 0.0f;
    inline_w_[0] = inline_w_[1] = 0.0f;
    wrap_w_ = 0.0f;
    // THE FRAME MOVED under the character (CharacterAnimationInput::frame_shift): what was shown is taken into
    // the new frame, and whatever makes this pose blends from there.
    frame_jump_ = false;
    if (in.frame_shift_on && started_ && !in.teleported) {
        glm::mat3 R(in.frame_shift);
        for (int k = 0; k < 3; ++k) R[k] = glm::normalize(R[k]);
        Transform s; s.r = glm::normalize(glm::quat_cast(R)); s.t = glm::vec3(in.frame_shift[3]);
        inert_.rebase(s); post_.rebase(s);
        warp_last_ = s.r * warp_last_;
        for (int k = 0; k < 2; ++k) { hold_grip_[k] = s.r * hold_grip_[k] + s.t; hold_fingers_[k] = s.r * hold_fingers_[k]; hold_palm_[k] = s.r * hold_palm_[k]; }      // (the kept grips, in the new frame)
        frame_jump_ = true;
    }

    // ---- how the controller moves ----
    if (!started_ || in.teleported) {
        prev_yaw_ = in.facing_yaw;
        prev_vel_ = in.velocity;
        yaw_rate_ = 0.0f;
        accel_ = glm::vec3(0.0f);
        for (Lock& l : lock_) l = Lock{};
        posture_init_ = false;
        legs_yaw_ = 0.0f; legs_turning_ = false;
        prev_pitch_ = in.aim_pitch; pitch_rate_ = 0.0f; fp_init_ = false;
        // (2026-12-01: a body handed to somebody else - the NPC bodies are lent to whoever is nearest -
        //  kept the blend still running from the one before: the new person's arms swung from the old
        //  one's pose at 4 - 9 m/s for a tenth of a second. A new place is a new start.)
        if (started_ && in.teleported) { inert_.reset(set_.runtime->skeleton().size()); post_.reset(set_.runtime->skeleton().size()); post_lod_ = -1; warp_had_ = false; warp_carry_ = glm::vec3(0.0f); calm_blend_ = 0.0f; for (int s = 0; s < 2; ++s) { rest_blend_[s].on = false; for (auto& b : hold_blend_[s]) b.on = false; } }
        if (!started_) { shot_seq_ = in.shot_seq; reload_seq_ = in.reload_seq; hit_seq_ = in.hit_seq; impact_seq_ = in.impact_seq; held_ = in.held; gesture_seq_ = in.gesture_seq; look_id_ = in.look_id; }
    }
    dyaw_ = wrap_angle(in.facing_yaw - prev_yaw_);
    if (dt > 1e-4f) {
        // (the view's pitch rate: the first-person weapon lags behind a look up or down)
        const float pr = std::clamp((in.aim_pitch - prev_pitch_) / dt, -12.0f, 12.0f);
        pitch_rate_ += (pr - pitch_rate_) * (1.0f - std::exp(-dt * 10.0f));
    }
    prev_pitch_ = in.aim_pitch;
    if (dt > 1e-4f) {
        const float yr = std::clamp(wrap_angle(in.facing_yaw - prev_yaw_) / dt, -12.0f, 12.0f);
        yaw_rate_ += (yr - yaw_rate_) * (1.0f - std::exp(-dt * 10.0f));
        const glm::vec3 a = (in.velocity - prev_vel_) / dt;
        accel_ += (a - accel_) * (1.0f - std::exp(-dt * 12.0f));
    }
    prev_yaw_ = in.facing_yaw;
    prev_vel_ = in.velocity;
    const glm::vec2 v_local = world_to_facing(glm::vec2(in.velocity.x, in.velocity.z), in.facing_yaw);
    const glm::vec2 a_local = world_to_facing(glm::vec2(accel_.x, accel_.z), in.facing_yaw);
    const float speed = glm::length(v_local);
    dbg_.speed = speed;

    // ---- weapon timers run at every level of detail: events are never lost ----
    if (in.shot_seq != shot_seq_) { shot_seq_ = in.shot_seq; recoil_t_ = weapon.recoil_duration; since_shot_ = 0.0f; }
    since_shot_ += dt;
    if (!started_) aim_w_ = in.aiming ? 1.0f : 0.0f;
    // (up to the aim quickly, down from it at ease)
    aim_w_ += ((in.aiming ? 1.0f : 0.0f) - aim_w_) * (1.0f - std::exp(-dt / (in.aiming ? 0.07f : 0.14f)));
    {   // the low carry: wanted, not aiming, no fresh shot from the hip, no reload
        const float want = in.held == HeldItem::Rifle && !in.aiming && since_shot_ > weapon.hip_fire_hold && reload_t_ < 0.0f
                         ? std::clamp(in.carry, 0.0f, 1.0f) : 0.0f;
        if (!started_) carry_w_ = want;
        carry_w_ += (want - carry_w_) * (1.0f - std::exp(-dt / (want > carry_w_ ? 0.22f : 0.08f)));
    }
    recoil_t_ = std::max(0.0f, recoil_t_ - dt);
    if (in.reload_seq != reload_seq_) { reload_seq_ = in.reload_seq; reload_t_ = 0.0f; }
    if (reload_t_ >= 0.0f) {
        if (!in.reloading || in.held != HeldItem::Rifle) reload_t_ = -1.0f;            // interrupted
        else {
            reload_t_ += dt;
            reload_u_ = std::clamp(reload_t_ / std::max(weapon.reload_time, 0.1f), 0.0f, 1.0f);
            if (reload_t_ >= weapon.reload_time) reload_t_ = -1.0f;
        }
    }
    reload_w_ += ((reload_t_ >= 0.0f ? 1.0f : 0.0f) - reload_w_) * (1.0f - std::exp(-dt * 14.0f));
    if (in.held != held_) { held_ = in.held; equip_t_ = 0.0f; }
    equip_t_ = std::min(equip_t_ + dt / 0.22f, 1.0f);

    if (in.lod >= 3) {
        // Not seen: no pose. The playback position keeps moving so the pose is coherent when it is needed again.
        if (match_.frame >= 0 && set_.db.ok()) {
            const MotionRange& r = set_.db.range_of(uint32_t(match_.frame));
            match_.frac += dt * set_.db.sample_rate() * rate_;
            const int whole = int(std::floor(match_.frac));
            match_.frame = std::min(match_.frame + whole, int(r.first + r.count) - 2);
            match_.frac -= float(whole);
            match_.since_search += dt;
            match_.since_switch += dt;
        }
        air_.phase = (!in.grounded && !in.swimming) ? air_.phase : AirPhase::Ground;
        dbg_.mode = "culled";
        post_lod_ = 3;
        posture_init_ = false;
        dbg_.update_ms = float(now_ms() - t0);
        return;
    }

    if (in.seated || (in.action_clip >= 0 && in.action_clip < rt.num_clips())) { legs_yaw_ = 0.0f; legs_turning_ = false; posture_init_ = false; }
    if (in.seated || (in.action_clip >= 0 && in.action_clip < rt.num_clips())) base_w_ = 0.0f;
    if (in.seated) seated(in);
    else if (in.action_clip >= 0 && in.action_clip < rt.num_clips()) action(in);
    else {
    float ground_dist = 1e9f;
    if (!in.grounded && in.ground_height) ground_dist = std::max(0.0f, -ground_at(in, glm::vec3(0.0f)));

    lower_body(in, v_local, speed, yaw_rate_, ground_dist);
    base_w_ = 0.0f;
    if (in.base_override) apply_base_override(*in.base_override);      // (MotionBricks: anim/mbricks_hook.cpp)
    pelvis_and_warp(in, v_local, speed, yaw_rate_, a_local);
    if (base_w_ < 0.5f) turn_in_place(in, speed);
    else { legs_yaw_ = 0.0f; legs_turning_ = false; }                 // (the model turns the body itself)
    aim_data_layer(in);                  // (2026-12-11: a captured aim's upper body under the aim - LaFAN1)
    upper_body(in);
    rt.local_to_model(*ctx_, pose_, model_);
    if (tuning.foot_ik && in.lod <= 1) feet(in, v_local, speed, glm::length(a_local));
    arms(in);
    rt.local_to_model(*ctx_, pose_, model_);
    }
    rest_layer(in);                       // (forearms on a counter in front: hold_layer.cpp)
    hold_layer(in, dt);                   // (hands on what is carried: hold_layer.cpp)
    impact_layer(in, dt);                 // (a bullet's push: below)
    // A CHANGE OF THE LEVEL OF DETAIL (post_): carried over, not popped. (From level 3 there is nothing
    // shown to carry over from.)
    if (started_ && post_lod_ >= 0 && post_lod_ < 3 && post_lod_ != in.lod && !in.teleported) post_.transition_still(pose_);
    post_.apply(pose_, dt, tuning.lod_halflife, pose_);
    if (post_.active()) rt.local_to_model(*ctx_, pose_, model_);
    post_lod_ = in.lod;

    // A pose that is not finite is never handed on: the last good one stands in, and it is counted.
    if (!pose_is_valid(pose_) || !pose_is_valid(model_)) {
        ++dbg_.invalid_poses;
        if (have_good_) { pose_ = good_; model_ = good_model_; }
        else { rt.rest_pose(pose_); rt.local_to_model(*ctx_, pose_, model_); }
        inert_.reset(rt.skeleton().size());
        post_.reset(rt.skeleton().size());
    } else {
        good_ = pose_;
        good_model_ = model_;
        have_good_ = true;
    }
    dbg_.inertial_energy = inert_.energy();
    dbg_.update_ms = float(now_ms() - t0);
}

// On a seat (CharacterAnimationInput::seated): from the rest pose. Where the car says where its
// things are (seat_wheel, seat_feet, seat_back - jeep.cpp reads them from the car's file, which
// has them measured from its model) the body is fitted to THEM: the back against the backrest,
// the heels on the floor and the right foot on the accelerator, the hands round the rim.
// Without them: the thighs forward, the shins down, the wrists where the caller says.
void CharacterAnimator::seated(const CharacterAnimationInput& in) {
    const IAnimationRuntime& rt = *set_.runtime;
    const Rig& rig = rt.rig();
    const SkeletonDef& sk = rt.skeleton();
    rt.rest_pose(pose_);
    rt.local_to_model(*ctx_, pose_, model_);
    const glm::vec3 X(1.0f, 0.0f, 0.0f), Y(0.0f, 1.0f, 0.0f);
    const int hands[2] = { rig[Role::LeftHand], rig[Role::RightHand] };
    glm::vec3 fingers[2]{};
    glm::quat rest_rot[2]{};
    for (int s = 0; s < 2; ++s) {
        if (hands[s] < 0) continue;
        const glm::vec3 d = sk.rest_tail[size_t(hands[s])] - sk.rest_pos[size_t(hands[s])];
        fingers[s] = glm::dot(d, d) > 1e-8f ? glm::normalize(d) : glm::vec3(s == 0 ? -1.0f : 1.0f, 0.0f, 0.0f);
        rest_rot[s] = model_rotation(hands[s]);
    }
    auto turn = [&](Role r, float deg, const glm::vec3& axis) {
        const int j = rig[r];
        if (j >= 0) rotate_in_model(j, glm::angleAxis(glm::radians(deg), axis));
    };
    // (about +X a bone that hangs down swings forward, one that stands up leans back)
    const float legs = std::clamp(in.seat_legs, 0.0f, 1.0f);
    const float thigh = glm::mix(78.0f, 84.0f, legs), shin = glm::mix(-62.0f, -30.0f, legs);
    float back = in.seat_back >= 0.0f ? in.seat_back : glm::mix(9.0f, 22.0f, legs);
    const Role arm[2][3] = { { Role::LeftArm, Role::LeftForeArm, Role::LeftHand }, { Role::RightArm, Role::RightForeArm, Role::RightHand } };
    const Role leg[2][3] = { { Role::LeftUpLeg, Role::LeftLeg, Role::LeftFoot }, { Role::RightUpLeg, Role::RightLeg, Role::RightFoot } };
    // The feet at rest: how high the ankle stands over the sole, which way the sole points.
    glm::quat foot_rest[2]{};
    glm::vec3 sole0[2]{};
    float ankle_h[2] = { 0.09f, 0.09f };
    for (int s = 0; s < 2; ++s) {
        const int f = rig[leg[s][2]];
        if (f < 0) continue;
        foot_rest[s] = model_rotation(f);
        ankle_h[s] = std::clamp(model_[size_t(f)][3].y, 0.05f, 0.16f);
        glm::vec3 d = sk.rest_tail[size_t(f)] - sk.rest_pos[size_t(f)];
        d.y = 0.0f;
        sole0[s] = glm::dot(d, d) > 1e-8f ? glm::normalize(d) : glm::vec3(0.0f, 0.0f, -1.0f);
    }
    // WHERE THE HANDS GO. On a wheel (seat_wheel): the palm on the outside of the rim, the
    // knuckles along it, the fingers forward round it - the wrist is worked back from there, as
    // for a weapon's grip (arms()). Otherwise the caller's points are the wrists (on the knees).
    glm::vec3 wrist[2] = { in.seat_hand_l, in.seat_hand_r }, a1[2]{}, n1[2]{};
    bool grip[2] = { false, false };
    if (in.seat_wheel && glm::dot(in.seat_axis, in.seat_axis) > 1e-6f) {
        const glm::vec3 ax = glm::normalize(in.seat_axis);
        for (int s = 0; s < 2; ++s) {
            const AnimationSet::Hand& H = set_.hand[s];
            if (!H.ok) continue;
            const glm::vec3 P = s == 0 ? in.seat_hand_l : in.seat_hand_r;
            glm::vec3 er = (P - in.seat_hub) - ax * glm::dot(P - in.seat_hub, ax);
            if (glm::dot(er, er) < 1e-8f) continue;
            er = glm::normalize(er);
            glm::vec3 up = glm::cross(ax, er);                  // (along the rim, the way that goes up)
            if (up.y < 0.0f) up = -up;
            a1[s] = glm::normalize(-ax + up * 0.30f);
            n1[s] = glm::normalize(-er - a1[s] * glm::dot(-er, a1[s]));
            wrist[s] = P + er * 0.016f - a1[s] * (H.palm * 0.80f) - n1[s] * 0.028f;
            grip[s] = true;
        }
    }
    // THE TRUNK: against the backrest - unless the arms then do not reach the wheel with the
    // elbows still bent: then it comes forward off the backrest as far as it takes (a driver
    // whose wheel is far away sits up to it). Twice is enough: the reach changes little.
    auto trunk = [&](float lean) {
        rt.rest_pose(pose_);
        rt.local_to_model(*ctx_, pose_, model_);
        turn(Role::Spine, lean, X);
        rt.local_to_model(*ctx_, pose_, model_);
    };
    trunk(back);
    for (int it = 0; it < 3 && (grip[0] || grip[1]); ++it) {
        float short_by = 0.0f, lever = 0.4f;
        for (int s = 0; s < 2; ++s) {
            const int a = rig[arm[s][0]], b = rig[arm[s][1]], c = rig[arm[s][2]], sp = rig[Role::Spine];
            if (!grip[s] || a < 0 || b < 0 || c < 0) continue;
            const glm::vec3 pa(model_[size_t(a)][3]);
            const float reach = (glm::length(glm::vec3(model_[size_t(b)][3]) - pa) + glm::length(glm::vec3(model_[size_t(c)][3]) - glm::vec3(model_[size_t(b)][3]))) * 0.95f;
            short_by = std::max(short_by, glm::length(wrist[s] - pa) - reach);
            if (sp >= 0) lever = std::max(pa.y - model_[size_t(sp)][3].y, 0.2f);
        }
        if (short_by < 0.004f) break;
        const float fwd = glm::degrees(short_by / lever) * 1.15f;
        const float to = std::max(back - fwd, -8.0f);
        if (to >= back - 0.05f) break;
        back = to;
        trunk(back);
    }
    const float ph = float(in.variation % 1024u) * 0.0061f;
    // Somebody who sits somewhere (not at a wheel) and stays: the life layers - the posture of
    // this person, breathing, the look (life_layers.cpp). At a wheel: as it was.
    const bool alive = in.life_on_clip && !in.seat_wheel;
    if (alive) {
        // the head stays level - but somebody LYING (seat_lie_*) lets it rest back with the trunk (held level it was
        // craned off the backrest: a sit-up)
        turn(Role::Neck, -back * (in.seat_feet && in.seat_lie_l + in.seat_lie_r > 0.0f ? 0.25f : 0.8f), X);
        life_layers(in, 1);
        face_layer(in);
    } else {
    turn(Role::Spine1, 0.5f * std::sin(time_ * 1.6f + ph), X);                 // breathing
    turn(Role::Neck, -back * 0.8f, X);                                         // the head stays level
    // (the head: into the bend with the wheel, and never quite still)
    turn(Role::Neck, -in.seat_steer * 7.0f + 1.5f * std::sin(time_ * 0.31f + ph), Y);
    turn(Role::Head, -in.seat_steer * 11.0f + 2.5f * std::sin(time_ * 0.23f + ph * 2.0f), Y);
    turn(Role::Head, 1.2f * std::sin(time_ * 0.41f + ph * 3.0f), X);
    }
    rt.local_to_model(*ctx_, pose_, model_);
    // THE LEGS. Where the feet have places (seat_feet): the heel on the floor, the sole from
    // there to where the ball of the foot presses, the knee up between. A leg too short for
    // its pedal keeps its heel on the floor and stops short of it (never a straight leg).
    if (in.seat_feet) {
        for (int s = 0; s < 2; ++s) {
            const int a = rig[leg[s][0]], b = rig[leg[s][1]], c = rig[leg[s][2]];
            if (a < 0 || b < 0 || c < 0) continue;
            const glm::vec3 heel = s == 0 ? in.seat_heel_l : in.seat_heel_r, ball = s == 0 ? in.seat_ball_l : in.seat_ball_r;
            glm::vec3 f1 = ball - heel;
            f1 = glm::dot(f1, f1) > 1e-8f ? glm::normalize(f1) : glm::vec3(0.0f, 0.0f, -1.0f);
            glm::vec3 up = glm::cross(X, f1);
            up = glm::dot(up, up) > 1e-8f ? glm::normalize(up) : Y;
            if (up.y < 0.0f) up = -up;
            glm::vec3 ankle = heel + f1 * 0.055f + up * ankle_h[s];
            const glm::vec3 pa(model_[size_t(a)][3]);
            const float len = glm::length(glm::vec3(model_[size_t(b)][3]) - pa) + glm::length(glm::vec3(model_[size_t(c)][3]) - glm::vec3(model_[size_t(b)][3]));
            const float most = len * 0.965f;
            const float lie = s == 0 ? in.seat_lie_l : in.seat_lie_r;
            if (lie > 0.0f && glm::length(ankle - pa) > 1e-3f) {
                // (lying: the leg out along its line, as far as this body's own leg goes)
                ankle = pa + glm::normalize(ankle - pa) * (len * std::clamp(lie, 0.5f, 0.98f));
            } else if (glm::length(ankle - pa) > most) {
                const float dx = ankle.x - pa.x, dy = ankle.y - pa.y;
                ankle.z = pa.z - std::sqrt(std::max(most * most - dx * dx - dy * dy, 0.01f));      // (forward is -z)
            }
            const glm::vec3 pole(s == 0 ? -0.22f : 0.22f, 1.0f, -0.10f);
            fit_limb(a, b, c, ankle, &pole);
            rt.local_to_model(*ctx_, pose_, model_);
            const glm::mat3 F0(sole0[s], Y, glm::cross(sole0[s], Y)), F1(f1, up, glm::cross(f1, up));
            const glm::quat want = glm::quat_cast(F1 * glm::transpose(F0)) * foot_rest[s];
            pose_[size_t(c)].r = glm::normalize(glm::inverse(model_rotation(b)) * want);
            rt.local_to_model(*ctx_, pose_, model_);
        }
    } else {
        // (how this person places the feet: wider or closer, out in front or tucked under the seat)
        const float own = std::clamp(in.individuality, 0.0f, 1.0f);
        const float apart = 7.0f + std::clamp(style_.feet_apart * 130.0f, -5.0f, 6.0f) * own;
        const float out = std::clamp(style_.feet_fwd * 150.0f, -11.0f, 15.0f) * own;
        turn(Role::LeftUpLeg, thigh, X);  turn(Role::RightUpLeg, thigh, X);
        turn(Role::LeftUpLeg, apart, Y);  turn(Role::RightUpLeg, -apart, Y);       // knees a little apart
        rt.local_to_model(*ctx_, pose_, model_);
        turn(Role::LeftLeg, shin + out, X); turn(Role::RightLeg, shin + out * 0.8f, X);
        rt.local_to_model(*ctx_, pose_, model_);
        turn(Role::LeftFoot, -(thigh + shin) * 0.6f, X); turn(Role::RightFoot, -(thigh + shin) * 0.6f, X);
        rt.local_to_model(*ctx_, pose_, model_);
    }
    // THE ARMS: the elbows down and out.
    for (int s = 0; s < 2; ++s) {
        const int a = rig[arm[s][0]], b = rig[arm[s][1]], c = rig[arm[s][2]];
        if (a < 0 || b < 0 || c < 0) continue;
        const glm::vec3 pole(s == 0 ? -0.55f : 0.55f, -1.0f, 0.25f);
        // (an arm a clip layer has - somebody on a bench with a phone - belongs to the layer, not to the knee)
        const float layered = grip[s] ? 0.0f : layer_eff_ * set_.mask[int(layer_mask_)][size_t(a)];
        const glm::quat la = pose_[size_t(a)].r, lb = pose_[size_t(b)].r, lc = pose_[size_t(c)].r;
        fit_limb(a, b, c, wrist[s], &pole, grip[s]);
        rt.local_to_model(*ctx_, pose_, model_);
        if (grip[s]) grip_pin_[s] = 1.0f;          // (a hand on the wheel: every build's own arm reaches this wrist - engine/build_fit.h)
        if (grip[s]) {
            // The hand round the rim (its rest frame on to the grip's, as arms() does), the fingers closed.
            const AnimationSet::Hand& H = set_.hand[s];
            const glm::mat3 F0(H.a0, H.n0, H.b0), F1(a1[s], n1[s], glm::cross(a1[s], n1[s]));
            pose_[size_t(c)].r = glm::normalize(glm::inverse(glm::quat_cast(glm::mat3(model_[size_t(b)]))) * glm::quat_cast(F1 * glm::transpose(F0)));
            if (in.lod < 2) {
                static const float kCurl[3] = { 1.10f, 1.35f, 0.85f };
                for (int f = 0; f < 4; ++f)
                    for (int j = 0; j < 3; ++j)
                        if (H.finger[f][j] >= 0) pose_[size_t(H.finger[f][j])].r = glm::angleAxis(kCurl[j], H.b0);
                const float sx = s == 0 ? -1.0f : 1.0f;
                for (int j = 0; j < 3; ++j)
                    if (H.thumb[j] >= 0) pose_[size_t(H.thumb[j])].r = glm::angleAxis(-sx * (j == 0 ? 0.85f : 0.0f), H.a0) * glm::angleAxis(j == 0 ? 0.35f : 0.55f, H.b0);
            }
        } else {
            // A hand that lies somewhere (a knee): its fingers forward, down a little and inward.
            // (a hand whose lie is given - lying on a sunbed: the fingers along seat_fingers_*, the palm on seat_palm_*)
            const glm::vec3 lay_a = s == 0 ? in.seat_fingers_l : in.seat_fingers_r, lay_n = s == 0 ? in.seat_palm_l : in.seat_palm_r;
            if (const AnimationSet::Hand& HL = set_.hand[s]; HL.ok && glm::dot(lay_a, lay_a) > 1e-6f && glm::dot(lay_n, lay_n) > 1e-6f) {
                const glm::vec3 fa = glm::normalize(lay_a);
                glm::vec3 fn = lay_n - fa * glm::dot(lay_n, fa);
                if (glm::dot(fn, fn) > 1e-8f) {
                    fn = glm::normalize(fn);
                    const glm::mat3 F0(HL.a0, HL.n0, HL.b0), F1(fa, fn, glm::cross(fa, fn));
                    pose_[size_t(c)].r = glm::normalize(glm::inverse(glm::quat_cast(glm::mat3(model_[size_t(b)]))) * glm::quat_cast(F1 * glm::transpose(F0)));
                    // (the fingers a little bent, as a hand at rest has them)
                    if (in.lod < 2)
                        for (int fi = 0; fi < 4; ++fi)
                            for (int j = 0; j < 3; ++j)
                                if (HL.finger[fi][j] >= 0) pose_[size_t(HL.finger[fi][j])].r = glm::angleAxis(j == 0 ? 0.16f : 0.24f, HL.b0);
                }
            } else {
            const glm::vec3 cur = glm::normalize(model_rotation(c) * glm::inverse(rest_rot[s]) * fingers[s]);
            const glm::vec3 want = in.seat_desk ? glm::normalize(glm::vec3(s == 0 ? 0.20f : -0.20f, -0.10f, -0.97f))
                                 : in.seat_wheel || in.seat_feet ? glm::normalize(glm::vec3(s == 0 ? 0.22f : -0.22f, -0.20f, -0.95f))
                                                                 : glm::normalize(glm::vec3(s == 0 ? 0.22f : -0.22f, -0.28f, -0.93f));      // (lying on the thigh: forward, down along it, a little inward - it was up and forward, a hand held out)
            const glm::vec3 ax = glm::cross(cur, want);
            const float sl = glm::length(ax), cl = glm::dot(cur, want);
            if (sl > 1e-5f) rotate_in_model(c, glm::angleAxis(std::atan2(sl, cl), ax / sl));
            }
            // At a desk: the fingers a little bent over the keys - and, typing, each going down
            // and up at its own moment, in bursts (a pause now and then, as somebody thinks).
            const AnimationSet::Hand& H = set_.hand[s];
            if (in.seat_desk && H.ok && in.lod < 2) {
                const float busy = std::clamp(in.seat_typing, 0.0f, 1.0f) * (0.5f + 0.5f * std::sin(time_ * 0.9f + ph * 5.0f) > 0.22f ? 1.0f : 0.0f);
                for (int f = 0; f < 4; ++f) {
                    const float tap = busy * std::max(0.0f, std::sin(time_ * (9.0f + 2.3f * float(f)) + float(f) * 1.9f + float(s) * 2.6f + ph * 3.0f));
                    for (int j = 0; j < 3; ++j)
                        if (H.finger[f][j] >= 0) pose_[size_t(H.finger[f][j])].r = glm::angleAxis((j == 0 ? 0.22f + 0.30f * tap : 0.34f + 0.10f * tap), H.b0);
                }
            }
        }
        if (layered > 1e-3f) {
            pose_[size_t(a)].r = glm::normalize(glm::slerp(pose_[size_t(a)].r, la, layered));
            pose_[size_t(b)].r = glm::normalize(glm::slerp(pose_[size_t(b)].r, lb, layered));
            pose_[size_t(c)].r = glm::normalize(glm::slerp(pose_[size_t(c)].r, lc, layered));
        }
        rt.local_to_model(*ctx_, pose_, model_);
    }
    // (a hand to the head, a look at the wrist: over the arms as they were just placed)
    if (alive && in.lod <= 1) gesture_layer(in, std::clamp(in.dt, 0.0f, 0.1f), in.dying <= 0.0f, true, false);
    // (through the inertialiser: no pop from the end of "sitting down" into this, or out of it)
    src_ = pose_;
    if ((last_mode_ != 1 || frame_jump_) && started_ && !in.teleported) {
        inert_.transition(src_, src_, 0.0f);
        // (the hips' warp of the clip before - sitting down - was over the pose that was shown: carried too)
        const int hp = set_.runtime->rig()[Role::Hips];
        if (last_mode_ == 2 && warp_had_ && hp >= 0) inert_.add_offset(size_t(hp), glm::inverse(src_[0].r) * warp_last_);
        warp_had_ = false; warp_carry_ = glm::vec3(0.0f);
    }
    last_mode_ = 1;
    inert_.apply(src_, std::clamp(in.dt, 0.0f, 0.1f), tuning.inertial_halflife, pose_);
    started_ = true;
    rt.local_to_model(*ctx_, pose_, model_);
    dbg_.mode = "seated";
}

// An action clip (CharacterAnimationInput::action_clip): sampled at the caller's time, with its
// own travel from its first frame; inertialised in; the hips warped to where they must end.
void CharacterAnimator::action(const CharacterAnimationInput& in) {
    const IAnimationRuntime& rt = *set_.runtime;
    const Rig& rig = rt.rig();
    const SkeletonDef& sk = rt.skeleton();
    const ClipInfo& ci = rt.clip(in.action_clip);
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    const float last = std::max(ci.duration - 1e-3f, 0.0f);
    // (2026-12-01, "a man at the bus stop with his arms held straight out": the CMU database's takes all
    //  begin with one frame of the performer's calibration T-pose - measured on all 69 action takes, frame 0
    //  is 50 - 110 degrees off the take at both shoulders, frame 1 is the motion. Sampled from 0, every start
    //  and every loop of such a clip blended through the T (and the inertialiser took its 40 rad/s jump as
    //  the motion's speed). The first two cooked frames of a CMU clip were never played.)
    // (2026-12-08, the clip audit: the cook drops those frames now - offline/bvh.cpp parse_bvh, "A CALIBRATION FRAME" -
    //  and closes the loops' seams on frame 0, so every frame is played again - skipping two would put a two-frame jump at every wrap of a closed loop.)
    const float lead = 0.0f;
    const float t = std::clamp(in.action_time, lead, last);
    const int hips = rig[Role::Hips];
    auto sample_at = [&](int slot, float tt, std::vector<Transform>& p) {
        rt.sample(*ctx_, slot, in.action_clip, tt, p);
        p[0] = rt.root_motion(*ctx_, in.action_clip, lead, tt);          // (the clip's travel since its first frame - its first played one)
        if (in.action_mirror) mirror_pose(rig, p, scratch_);             // (left for right, its travel too)
        if (in.action_in_place) p[0] = Transform{};
    };
    sample_at(0, t, src_);
    const float u = ci.duration > 0.05f ? t / ci.duration : 1.0f;
    if (in.action_end_at_origin) {
        const Transform all = rt.root_motion(*ctx_, in.action_clip, lead, last);
        const float k = smooth01(u);
        src_[0].t.x -= (in.action_mirror ? -all.t.x : all.t.x) * k; src_[0].t.z -= all.t.z * k;
    }
    const bool looped = last_mode_ == 2 && action_clip_ == in.action_clip && t < action_last_t_ - 0.25f;
    action_last_t_ = t;
    // (2026-12-01, the owner: "still people weirdly waving their arms when waiting". Measured
    //  (VIBE_LOG_NPC_ARMS): at each change of a waiting person's clip - every 13 s - and at each loop
    //  of it the hands went from one pose to the other at 6 - 20 m/s: the 85 ms half-life made for
    //  the motion-matched walk snapped the arms over. Somebody who stays (life_on_clip) changes over
    //  a 0.3 s half-life for 1.5 s - the hands at under 2 m/s.)
    const bool calm = in.life_on_clip;
    if (looped && started_) { inert_.transition(src_, src_, 0.0f); if (calm) calm_blend_ = 1.5f; }
    const bool from_action = last_mode_ == 2;
    const bool new_clip = last_mode_ != 2 || action_clip_ != in.action_clip || action_mirror_ != in.action_mirror;
    if (new_clip || frame_jump_) {
        action_mirror_ = in.action_mirror;
        const float h = 1.0f / 30.0f;
        sample_at(1, std::min(t + h, last), next_);
        if (started_ && !in.teleported) { inert_.transition(src_, next_, h); if (calm) calm_blend_ = 1.5f; }
        action_clip_ = in.action_clip;
        last_mode_ = 2;
        if (hips >= 0) {
            sample_at(1, in.action_warp_from_start ? lead : last, next_);
            rt.local_to_model(*ctx_, next_, model_);
            action_ref_hips_ = glm::vec3(model_[size_t(hips)][3]);
        }
    }
    inert_.apply(src_, dt, calm_blend_ > 0.0f ? std::max(tuning.inertial_halflife, 0.3f) : tuning.inertial_halflife, pose_);
    calm_blend_ = std::max(0.0f, calm_blend_ - dt);
    started_ = true;
    rt.local_to_model(*ctx_, pose_, model_);
    // The feet as the clip has them, before anything moves the hips: a foot that stands (an
    // ankle near the ground) stays there through the shifts of weight of the life layers and
    // through the warp.
    const Role leg[2][3] = { { Role::LeftUpLeg, Role::LeftLeg, Role::LeftFoot }, { Role::RightUpLeg, Role::RightLeg, Role::RightFoot } };
    glm::vec3 foot[2]{};
    bool stands[2] = { false, false };
    for (int s = 0; s < 2; ++s) {
        const int f = rig[leg[s][2]];
        if (f < 0) continue;
        foot[s] = glm::vec3(model_[size_t(f)][3]);
        stands[s] = foot[s].y < 0.30f;
    }
    // THE HANDS. The action clips come from a body without fingers (22 joints): as sampled,
    // every hand is the rest pose's - flat, the fingers straight and spread, a doll's hand on a
    // body that walks. A hand that holds nothing hangs with its fingers a little curled (as a
    // free arm's does in arms()); a gesture then does what it likes with its own hand.
    if (in.held == HeldItem::None && in.lod < 2) {
        for (int side = 0; side < 2; ++side) {
            const AnimationSet::Hand& H = set_.hand[side];
            if (!H.ok) continue;
            const float sx = side == 0 ? -1.0f : 1.0f;
            static const float kCurl[3] = { 0.38f, 0.48f, 0.32f };
            for (int f = 0; f < 4; ++f)
                for (int j = 0; j < 3; ++j)
                    if (H.finger[f][j] >= 0) pose_[size_t(H.finger[f][j])].r = glm::angleAxis(kCurl[j] * (1.0f + 0.12f * float(f)), H.b0);
            for (int j = 0; j < 3; ++j)
                if (H.thumb[j] >= 0)
                    pose_[size_t(H.thumb[j])].r = glm::angleAxis(-sx * (j == 0 ? 0.35f : 0.0f), H.a0) * glm::angleAxis(sx * (j == 0 ? 0.10f : 0.30f) * 0.3f, H.n0);
        }
    }
    // The life layers (life_layers.cpp): posture always; the rest for somebody who stays.
    life_layers(in, 2);
    if (in.life_on_clip || hlook_w_ > 1e-3f) face_layer(in);      // (a held look moves the eyes too: hold_look)
    rt.local_to_model(*ctx_, pose_, model_);
    glm::vec3 delta(0.0f);
    const bool warp = in.action_warp && hips >= 0;
    if (warp) {
        float w = smooth01(u);
        if (in.action_warp_from_start) w = 1.0f - w;
        if (in.action_warp_full) w = 1.0f;
        delta = (in.action_hips - action_ref_hips_) * w;
        // ON A SEAT FOR GOOD (action_warp_full, 2026-12-02): the hips are held on it where they are now, not
        // where the clip has them at its end - a seated clip that wanders (its travel and its hips drift by
        // decimetres over a loop) slid the body about the seat and back at every wrap, and getting up began
        // half a metre off the seat. The clip's own up and down is kept.
        if (in.action_warp_full) {
            const glm::vec3 now(model_[size_t(hips)][3]);
            delta = glm::vec3(in.action_hips.x - now.x, in.action_hips.y - action_ref_hips_.y, in.action_hips.z - now.z);
        }
        // (2026-12-02) The warp of the clip before is carried into this one and let go: two clips' hips stand
        // apart at their reference frames, and at every change of a seated person's clip (every 15 s) the hips
        // jumped by that difference (2.5 - 2.9 m/s for a frame; VIBE_LOG_NPC_ANIM).
        // It is let go as a critically damped spring from rest, x0 (1 + w t) e^(-w t) (half at the halflife):
        // let go at once (x0 e^(-t/T)) the hips set off at their fastest in the first frame - 1.3 m/s from
        // standing still on the seat as getting up began (2026-12-02).
        if ((new_clip || frame_jump_) && from_action && warp_had_ && started_) { warp_carry_ = warp_last_ - delta; warp_carry_t_ = 0.0f; }
        else warp_carry_t_ += dt;
        {
            const float x = warp_carry_t_ * 1.6783f / std::max(calm ? 0.3f : tuning.inertial_halflife, 1e-3f);
            delta += warp_carry_ * ((1.0f + x) * std::exp(-x));
        }
        warp_last_ = delta; warp_had_ = true;
        const int par = sk.parents[size_t(hips)];
        const glm::mat3 P = par >= 0 ? glm::mat3(model_[size_t(par)]) : glm::mat3(1.0f);
        pose_[size_t(hips)].t += glm::transpose(P) * delta;
        rt.local_to_model(*ctx_, pose_, model_);
    }
    if (!warp) { warp_had_ = false; warp_carry_ = glm::vec3(0.0f); }
    if (warp || (std::abs(hips_shift_) > 1e-4f && !in.action_in_place)) {
        // (on a seat for good: how this person places the feet)
        const float own = in.action_warp_full ? std::clamp(in.individuality, 0.0f, 1.0f) : 0.0f;
        for (int s = 0; s < 2; ++s) {
            const int a = rig[leg[s][0]], b = rig[leg[s][1]], c = rig[leg[s][2]];
            if (!stands[s] || a < 0 || b < 0 || c < 0) continue;
            // (A foot stays where the clip put it while the hips are moved a little - sitting
            //  down on a chair a hand further back. Moved far - into a car seat a metre to
            //  the side - the feet go with the body: pinned, a leg stayed outside the car,
            //  through the door.)
            const float go = glm::smoothstep(0.18f, 0.55f, glm::length(glm::vec2(delta.x, delta.z)));
            const glm::vec3 place((s == 0 ? -1.0f : 1.0f) * style_.feet_apart * own, 0.0f, -style_.feet_fwd * own);
            // (how much it stands: eased from 0.18 to 0.30 m up - a foot counted as standing or not by one
            //  height switched the leg's fitting on and off as the clip's ankle passed it: the knee jumped
            //  25 - 29 rad/s while getting up, 2026-12-02)
            const float pin = 1.0f - glm::smoothstep(0.18f, 0.30f, foot[s].y);
            // (the knee: the way the clip bends it, and a little forward - getting up, the foot held while the
            //  hips rise straightens the leg, and a straight leg's own bend is a few millimetres that change
            //  sides: the leg rolled half a turn in a frame, 111 rad/s at 1.9 s of stand_up; 2026-12-02. Forward
            //  is the body's, not the toes': a foot lifted points its toes down and their way flat swings.)
            const glm::vec3 pa(model_[size_t(a)][3]), pb(model_[size_t(b)][3]);
            const glm::vec3 knee_pole = (pb - pa) + glm::vec3(0.0f, 0.0f, -0.06f);
            glm::vec3 held = foot[s] + delta * go + place;
            if (in.action_feet_up && in.action_warp_full) held.y = foot[s].y + delta.y;      // (a stool: the feet up with the hips, on its ring - action_feet_up)
            fit_limb(a, b, c, glm::mix(foot[s] + delta, held, pin), &knee_pole);
            rt.local_to_model(*ctx_, pose_, model_);
        }
    }
    dbg_.mode = "action";
    dbg_.clip = in.action_clip;
    dbg_.clip_time = t;
}

// An action clip's travel from its first frame to `t` (for whoever places the model: how far
// it goes, and how far it turns).
Transform CharacterAnimator::action_root(ClipId clip, float t) const {
    return set_.runtime->root_motion(*ctx_, clip, 0.0f, t);
}

void CharacterAnimator::lower_body(
const CharacterAnimationInput& in, glm::vec2 v_local, float speed, float yaw_rate, float ground_dist) {

    const IAnimationRuntime& rt = *set_.runtime;
    const MotionDatabase& db = set_.db;
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    const bool airborne = !in.grounded && !in.swimming;
    const glm::vec2 wish(in.desired_velocity.x, in.desired_velocity.z);
    // Game speeds are mapped onto what the capture sustains in the direction of travel (its
    // back-pedal is slower than its run): asking for more finds single fast moments, never a
    // whole step, and the search would jump back to that moment for ever.
    MatcherParams mp = tuning.matcher;
    {
        const float ang = std::atan2(v_local.x, v_local.y);                    // 0 = backward, pi = forward
        const float a = std::abs(snap_on_ ? snap_axis_ : ang);
        const int axis = a > 2.36f ? 0 : a > 0.79f ? 1 : 2;
        const float cruise = db.cruise_speed(in.crouch > 0.5f, axis);
        if (cruise > 0.0f) {
            mp.run_speed = cruise;
            // (2026-12-01: the game's paces are a human's now - asked for 1:1 up to 90 % of what the
            //  capture sustains, eased toward it above. Was 0.6 x: at 8 / 12 m/s everything had to be squeezed.)
            mp.walk_speed = 0.9f * cruise;
        }
    }
    const float k = speed > 1e-3f ? capture_speed(speed, mp) / speed : 1.0f;

    AirborneInput ai;
    ai.dt = dt;
    ai.airborne = airborne && tuning.airborne_pose_strength > 0.0f;
    ai.vertical_speed = in.velocity.y;
    ai.ground_distance = ground_dist;
    ai.gravity = in.gravity;
    ai.velocity = v_local;
    ai.wants_move = in.wants_jump || glm::length(wish) > 1.0f;
    const AirborneOutput ao = update_airborne(db, air_, ai, tuning.air, k);
    dbg_.air_phase = air_.phase;
    dbg_.time_to_contact = air_.time_to_contact;
    dbg_.flights = air_.flights;

    bool switched = false;
    if (ao.landed) {
        // The pelvis gives under the landing: a visual dip only, the controller is not slowed.
        const float peak = std::min(ao.impact * tuning.land_dip, tuning.max_land_dip);
        const float y = 4.0f * 0.69314718f / kDipHalflife * 0.5f;
        dip_v_ += peak * y * 2.7182818f;
        fp_land_v_ -= std::min(ao.impact * 0.11f, 2.0f);            // (the first-person weapon drops with the landing: fp_weapon_motion)
        dbg_.impact = ao.impact;
    }
    if (ao.active) {
        switched = ao.started;
        match_.frame = ao.frame;
        match_.frac = ao.frac;
        match_.mirrored = ao.mirrored;
        cur_ = matcher_output(db, match_);
        stand_hips_ = ao.stand_hips;
        dbg_.mode = air_.phase == AirPhase::Land ? "land" : "air";
    } else {
        TrajectoryInput ti;
        ti.velocity = glm::vec2(in.velocity.x, in.velocity.z);
        ti.desired_velocity = wish;
        ti.facing_yaw = in.facing_yaw;
        ti.yaw_rate = yaw_rate;
        ti.grounded = !airborne;
        if (in.pace) {      // (anim/pace_sync.h: the drawn body's human pace, not the capsule's)
            ti.pace = true;
            ti.velocity = glm::vec2(in.pace_vel.x, in.pace_vel.z);
            ti.pace_acc = glm::vec2(in.pace_acc.x, in.pace_acc.z);
            ti.pace_y_start = pace_y(in.pace_start_time);
            ti.pace_y_stop = pace_y(in.pace_stop_time);
            ti.pace_turn_rate = in.pace_turn_rate;
        }
        ti.slow_push = tuning.predict_slow_push;
        ti.face_travel = in.face_travel;
        ti.face_halflife = in.face_halflife;
        ti.view_yaw_rate = in.view_yaw_rate;
        const float hz[MotionSchema::kHorizons] = { db.horizon(0), db.horizon(1), db.horizon(2) };
        MatcherInput mi;
        mi.traj = in.has_future ? in.future : predict_trajectory(ti, tuning.move, hz);      // (the caller's way ahead: anim/future_path.h)
        mi.velocity = v_local;
        // Diagonals: the capture has forward, sideways and backward takes and nothing in between.
        // A request in between is turned onto the nearest of those for the search; the orientation
        // warp then turns the legs back to the way the character really goes. The direction in use
        // is kept until the request is well past the middle (W+D is exactly the middle).
        if (tuning.orient_warp && speed > 1.0f) {
            const float kQuarter = 1.57079633f;
            const float ang = std::atan2(v_local.x, v_local.y);
            float axis = std::round(ang / kQuarter) * kQuarter;
            if (snap_on_ && std::abs(wrap_angle(ang - snap_axis_)) < 0.96f) axis = snap_axis_;       // 55 degrees
            // A fast sidestep is not something legs do: the capture's sidestep is 1.4 m/s, and at
            // 8 the feet would have to cross four times a second, a stride each. At speed the
            // character runs instead, on legs turned the way it goes, the torso twisted back
            // onto the aim (forward when it goes sideways or ahead, backward otherwise).
            strafe_run_ = in.crouch < 0.5f && speed > (strafe_run_ ? tuning.strafe_run_speed - 1.0f : tuning.strafe_run_speed);
            if (strafe_run_ && std::abs(std::abs(axis) - kQuarter) < 0.1f) axis = std::abs(ang) > kQuarter - 0.09f ? 2.0f * kQuarter : 0.0f;
            snap_axis_ = axis;
            snap_on_ = true;
            const float w = wrap_angle(ang - axis), c = std::cos(-w), sn = std::sin(-w);
            auto turn = [&](glm::vec2 v) { return glm::vec2(v.x * c + v.y * sn, -v.x * sn + v.y * c); };
            mi.velocity = turn(mi.velocity);
            mi.traj.vel_end = turn(mi.traj.vel_end);
            for (int h = 0; h < MotionSchema::kHorizons; ++h) mi.traj.pos[h] = turn(mi.traj.pos[h]);
        } else {
            snap_on_ = false;
            strafe_run_ = false;
        }
        mi.require_tags = in.crouch > 0.5f ? uint32_t(kTagCrouch) : uint32_t(kTagLocomotion);
        // Standing still with no input is the idle, nothing else: a walk frozen in mid-step is not standing.
        if (speed < 0.25f && glm::length(wish) < 0.1f && !in.swimming) mi.require_tags |= kTagIdle;
        // (2026-12-11) LaFAN1's aimed takes (a rifle up in both hands) only for a character aiming a long gun.
        if (!(in.aiming && in.held == HeldItem::Rifle)) mi.exclude_tags |= kTagArmed;
        mi.rate = rate_;
        mi.force_search = ao.finished;
        if (in.lod == 1) { mp.search_interval *= 3.0f; mp.change_interval *= 3.0f; }
        else if (in.lod >= 2) { mp.search_interval = 0.5f; mp.change_interval = 0.25f; }
        const double s0 = now_ms();
        cur_ = update_matcher(db, match_, mi, mp, dt);
        if (cur_.searched) dbg_.search_ms = float(now_ms() - s0);
        switched = cur_.switched || ao.finished;
        dbg_.traj = mi.traj;
        dbg_.mode = in.swimming ? "swim" : "ground";
    }
    dbg_.clip = cur_.clip;
    dbg_.clip_time = cur_.time;
    dbg_.mirrored = cur_.mirrored;
    dbg_.match = match_.last_match;
    dbg_.current_cost = match_.last_current_cost;
    dbg_.fallback = match_.last_fallback;
    dbg_.searches = match_.searches;
    dbg_.switches = match_.switches;
    dbg_.contact[0] = cur_.contact[0];
    dbg_.contact[1] = cur_.contact[1];
    if (cur_.clip < 0) { rt.rest_pose(pose_); return; }

    const int hips = rt.rig()[Role::Hips];
    const bool jump_clip = match_.frame >= 0 && (db.range_of(uint32_t(match_.frame)).tags & kTagJump) != 0;
    auto prepare = [&](std::vector<Transform>& p) {
        if (cur_.mirrored) mirror_pose(rt.rig(), p, scratch_);
        p[0] = Transform{};                                     // the controller owns where the character is and faces
        // In a captured jump the performer really leaves the ground. The controller already
        // carries the body through the flight, so the capture's own rise is taken out: the hips
        // stay at standing height and keep half of the dip of the push-off and the landing.
        if (jump_clip) p[size_t(hips)].t.y = set_.stand_hips + 0.5f * std::min(p[size_t(hips)].t.y - stand_hips_, 0.0f);
    };
    rt.sample(*ctx_, 0, cur_.clip, cur_.time, src_);
    prepare(src_);
    const bool from_warp = last_mode_ == 2 && warp_had_;
    if (frame_jump_) switched = true;
    if (last_mode_ != 0) { switched = true; if (last_mode_ == 2 && in.life_on_clip) calm_blend_ = 1.5f; last_mode_ = 0; action_clip_ = kNoClip; }      // (back from a seat or an action; somebody who stays: slowly - action())
    if (switched && started_) {
        const float h = 1.0f / db.sample_rate();
        if (ao.active) inert_.transition(src_, src_, 0.0f);     // (a scrubbed flight has no pace of its own)
        else {
            rt.sample(*ctx_, 1, cur_.clip, cur_.time + h, next_);
            prepare(next_);
            inert_.transition(src_, next_, h / std::max(rate_, 0.1f));
        }
        // (the hips' warp of the action before was over the pose that was shown: carried too)
        if (from_warp && hips >= 0) inert_.add_offset(size_t(hips), glm::inverse(src_[0].r) * warp_last_);
    }
    if (from_warp) { warp_had_ = false; warp_carry_ = glm::vec3(0.0f); }
    inert_.apply(src_, dt, calm_blend_ > 0.0f ? std::max(tuning.inertial_halflife, 0.3f) : tuning.inertial_halflife, pose_);
    calm_blend_ = std::max(0.0f, calm_blend_ - dt);
    started_ = true;

    // ---- how the capture is fitted to the real speed and direction ----
    const float as = glm::length(cur_.root_vel);
    float rate_t = 1.0f, stride_t = 1.0f, warp_t = 0.0f;
    if (!ao.active && speed > 0.3f && as > 0.3f) {
        rate_t = std::clamp(speed / as, tuning.min_rate, tuning.max_rate);
        stride_t = std::clamp(speed / (as * rate_t), tuning.min_stride, tuning.max_stride);
        warp_t = std::clamp(wrap_angle(std::atan2(v_local.x, v_local.y) - std::atan2(cur_.root_vel.x, cur_.root_vel.y)),
                            -tuning.max_orient_warp, tuning.max_orient_warp);
    }
    // (stopping, the stride and rate come back to the capture's at once: easing them out under feet that
    //  already stand moved those feet over the ground - 0.2 - 0.7 m/s after a stop, 2026-12-01)
    const float e = 1.0f - std::exp(-dt * (speed < 0.5f && glm::length(wish) < 0.1f ? 30.0f : 10.0f));      // (stopping only: a start is as it was)
    rate_ += (rate_t - rate_) * e;
    stride_ += ((tuning.stride_warp ? stride_t : 1.0f) - stride_) * e;
    const float warp_was = hips_warp_;
    warp_ += ((tuning.orient_warp ? warp_t : 0.0f) - warp_) * (1.0f - std::exp(-dt * 10.0f));
    // (2026-12-02) The hips and legs take the warp up to max_hips_warp; what is beyond it the FEET take
    // (feet(): their offsets from the hips turned by foot_warp_, so they step along the way the body really
    // goes - a crossover - while the hips stay within a human twist of the chest; was: the legs turned 83
    // degrees under a chest kept on the aim)
    hips_warp_ = std::clamp(warp_, -tuning.max_hips_warp, tuning.max_hips_warp);
    foot_warp_ = warp_ - hips_warp_;
    warp_rate_ = dt > 1e-4f ? (hips_warp_ - warp_was) / dt : 0.0f;
    dbg_.rate = rate_;
    dbg_.stride = stride_;
    dbg_.warp = warp_;
    dbg_.anim_speed = as;
}

void CharacterAnimator::pelvis_and_warp(const CharacterAnimationInput& in, glm::vec2 v_local, float speed, float, glm::vec2 a_local) {
    const Rig& rig = set_.runtime->rig();
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    const int hips = rig[Role::Hips];
    const bool airborne = !in.grounded && !in.swimming;
    const bool crouch_clip = match_.frame >= 0 && (set_.db.range_of(uint32_t(match_.frame)).tags & kTagCrouch) != 0;

    // Crouch depth beyond what the capture has, and the dip of a landing.
    const float drop = std::max(in.stand_eye_height - in.eye_local.y, 0.0f) * (crouch_clip ? 0.50f : 0.62f);
    decay_spring(dip_, dip_v_, kDipHalflife, dt);
    // (2026-12-01) The hips go down by bending the knees: feet() puts the feet back on the ground by
    // this much (pelvis_drop_). Never lower than a deep squat (hips 0.42 m up) - the legs cannot fold
    // further, and below that the feet had gone into the ground (the crawl: 0.5 m under it).
    const float total_drop = std::min(drop + std::max(dip_, 0.0f), std::max(pose_[size_t(hips)].t.y - 0.42f, 0.0f));
    pelvis_drop_ = airborne ? 0.0f : total_drop;
    pose_[size_t(hips)].t.y -= total_drop;
    pose_[size_t(hips)].t.z += 0.10f * std::clamp(in.crouch, 0.0f, 1.0f);
    dbg_.pelvis_offset = -total_drop;
    if (in.dying > 0.0f) {
        const float d = std::clamp(in.dying, 0.0f, 1.0f);
        // (2026-12-04: by the knees, as a crouch's drop - feet() puts the feet back on the ground. The feet went
        //  down with the hips: a dying body stood up to 38 cm IN the ground, and the ragdoll that took the pose
        //  over kept its shins under the ground - ragdoll.cpp "THE CAUSE OF BODIES SINK")
        const float dd = std::min(0.38f * d * d, std::max(pose_[size_t(hips)].t.y - 0.42f, 0.0f));    // (slow to start, then it goes)
        pose_[size_t(hips)].t.y -= dd;
        if (!airborne) pelvis_drop_ += dd;
        pose_[size_t(hips)].t.z += 0.10f * d;
    }

    // Orientation warp: hips and legs turn to the way the character really goes; the spine
    // turns back in three steps so the chest stays on the aim.
    if (std::abs(hips_warp_) > 1e-4f) {
        const glm::quat w = quat_yaw(hips_warp_);
        pose_[size_t(hips)].t = glm::vec3((w * glm::vec3(pose_[size_t(hips)].t.x, 0.0f, pose_[size_t(hips)].t.z)).x, pose_[size_t(hips)].t.y,
                                          (w * glm::vec3(pose_[size_t(hips)].t.x, 0.0f, pose_[size_t(hips)].t.z)).z);
        rotate_in_model(hips, w);
        const glm::quat back = quat_yaw(-hips_warp_ / 3.0f);
        for (Role r : { Role::Spine, Role::Spine1, Role::Spine2 }) rotate_in_model(rig[r], back);
    }

    // Lean: into acceleration (turning at speed included) and a little into the direction of
    // travel. Visual only; from the base of the spine up, so the feet stay where they are.
    // (seen from outside the trunk's lean with the pace comes from trunk_lean below, and the lean spring is put on
    //  AFTER the chest is brought over the feet - before, that step took 65 % of it straight out again)
    const bool tp = tuning.posture_tp && !in.first_person && !in.swimming;
    float roll_t = 0.0f, pitch_t = 0.0f;
    if (tuning.lean_strength > 0.0f && !in.swimming) {
        const float g = airborne ? 0.4f : 1.0f;
        roll_t = -(a_local.x * tuning.accel_lean + v_local.x * tuning.speed_lean) * g;
        if (in.has_future && !airborne && speed > 0.3f) {
            // THE TURN THAT IS COMING (2026-12-11): the sideways acceleration of the way ahead over its first horizon - speed x
            // the rate the facing turns there - leans the trunk in before the body turns (a person leans into a corner as
            // he enters it; leaning only on what the velocity does now came a step late and was 2 degrees at a walk)
            const float h0 = std::max(set_.db.ok() ? set_.db.horizon(0) : 1.0f / 3.0f, 0.05f);
            const float turn = std::atan2(in.future.dir[0].x, -in.future.dir[0].y);       // (+ right; the frame's forward is -z)
            const float a_ahead = std::clamp(speed * turn / h0, -6.0f, 6.0f);
            roll_t = glm::mix(roll_t, -a_ahead * tuning.turn_lean_ahead, std::clamp(tuning.turn_lean_mix, 0.0f, 1.0f));
        }
        pitch_t = (a_local.y * tuning.accel_lean + (tp ? 0.0f : v_local.y * tuning.speed_lean)) * g;
        roll_t = std::clamp(roll_t * tuning.lean_strength, -tuning.max_lean, tuning.max_lean);
        pitch_t = std::clamp(pitch_t * tuning.lean_strength, -tuning.max_lean, tuning.max_lean);
    }
    if (in.swimming) pitch_t = -std::min(0.12f * speed, 0.7f);              // stretched out along the stroke
    spring_to(lean_roll_, lean_roll_v_, roll_t, 0.12f, dt);
    spring_to(lean_pitch_, lean_pitch_v_, pitch_t, 0.12f, dt);
    auto put_lean = [&] {
        if (std::abs(lean_roll_) + std::abs(lean_pitch_) > 1e-4f)
            rotate_in_model(rig[Role::Spine], glm::angleAxis(lean_roll_, glm::vec3(0.0f, 0.0f, 1.0f)) * rot_x(lean_pitch_));
    };
    if (!tp) put_lean();
    // The chest stays near its place over the feet. What is carried hangs in the view, which
    // does not lean: a captured run leans the torso far enough forward to put the shoulder on
    // the weapon's grip, and an arm with no room folds to nothing and flips. Most of the lean
    // is taken back out at the base of the spine (the hips and legs keep theirs).
    if (tuning.chest_keep < 1.0f && !in.swimming) {
        const IAnimationRuntime& rt = *set_.runtime;
        rt.local_to_model(*ctx_, pose_, model_, hips);
        const int base = rig[Role::Spine], neck = rig[Role::Neck];
        const SkeletonDef& sk = rt.skeleton();
        const glm::vec3 pn(model_[size_t(neck)][3]), pb(model_[size_t(base)][3]);
        const float h = std::max(pn.y - pb.y, 0.15f);
        const float ex = pn.x - sk.rest_pos[size_t(neck)].x;
        const float ez = pn.z - (sk.rest_pos[size_t(neck)].z + 0.10f * std::clamp(in.crouch, 0.0f, 1.0f));
        const float k = (1.0f - std::clamp(tuning.chest_keep, 0.0f, 1.0f)) / h;
        float fwd_turn = std::clamp(-ez * k, -0.6f, 0.6f);
        if (tp) {
            // THE LEAN OF THE PACE (posture.h): the clip's trunk lean (base of the spine -> neck, + forward) eased
            // over 0.3 s, and that slow part moved onto trunk_lean_target - the takes lean 9 - 48 degrees at the
            // same pace; the step-to-step rocking on top of it stays the capture's. Moving, on the ground, not crouched.
            // (the trunk as seen: hips -> neck; turned at the base of the spine, which is above the hips - the
            //  turn is scaled up by how much longer the whole line is than the part above that joint)
            const glm::vec3 ph(model_[size_t(hips)][3]);
            const float L = std::atan2(-(pn.z - ph.z), std::max(pn.y - ph.y, 0.05f));
            const float gain = std::clamp(glm::length(pn - ph) / std::max(glm::length(pn - pb), 0.05f), 1.0f, 1.6f);
            if (!posture_init_) lean_lp_ = L;
            lean_lp_ += (L - lean_lp_) * (1.0f - std::exp(-dt / 0.3f));
            const float w = airborne ? 0.0f : smooth01((speed - 0.3f) / 0.9f) * (1.0f - smooth01((in.crouch - 0.1f) / 0.4f));
            const float want = (trunk_lean_target(tuning.trunk_lean, speed, -v_local.y) - lean_lp_) * gain;
            fwd_turn = glm::mix(fwd_turn, std::clamp(-want, -0.8f, 0.8f), w);         // (rot_x(-a) leans forward by a)
        }
        rotate_in_model(base, glm::angleAxis(std::clamp(ex * k, -0.6f, 0.6f), glm::vec3(0.0f, 0.0f, 1.0f)) * rot_x(fwd_turn));
    }
    if (tp) put_lean();
    dbg_.lean_roll = lean_roll_;

    dbg_.lean_pitch = lean_pitch_;

    // A long fall is not a still picture: the limbs keep working a little, more the longer it lasts.
    if (airborne && air_.air_time > 0.35f && tuning.air_sway > 0.0f) {
        const float a = tuning.air_sway * 0.10f * std::min((air_.air_time - 0.35f) * 0.8f, 1.0f);
        for (int side = 0; side < 2; ++side) {
            const float ph = side == 0 ? 0.0f : kPi;
            const int up = rig[side == 0 ? Role::LeftUpLeg : Role::RightUpLeg], lo = rig[side == 0 ? Role::LeftLeg : Role::RightLeg];
            pose_[size_t(up)].r = glm::normalize(pose_[size_t(up)].r * rot_x(a * std::sin(time_ * 5.1f + ph)));
            pose_[size_t(lo)].r = glm::normalize(pose_[size_t(lo)].r * rot_x(a * 0.8f * (1.0f + std::sin(time_ * 4.3f + ph + 0.7f))));
        }
        rotate_in_model(rig[Role::Spine1], glm::angleAxis(a * 0.35f * std::sin(time_ * 3.1f), glm::vec3(0.0f, 0.0f, 1.0f)));
    }
}

// TURN IN PLACE. Standing, a turn of the facing (the view, the aim, an NPC's new heading) is first
// taken by the spine: the hips and legs stay as they face in the world (legs_yaw_, + right of the
// facing). Past turn_start, or a smaller twist held while the body is still, the hips turn after
// it at turn_rate (easing in the last quarter radian), and feet() steps each foot that falls
// behind its place. Moving, the motion matcher and the orientation warp have the legs again: the
// twist is let go within a tenth of a second.
void CharacterAnimator::turn_in_place(const CharacterAnimationInput& in, float speed) {
    const Rig& rig = set_.runtime->rig();
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    const glm::vec2 wish(in.desired_velocity.x, in.desired_velocity.z);
    const bool standing = tuning.turn_in_place && in.grounded && !in.swimming && speed < 0.6f &&
                          glm::length(wish) < 0.1f && in.dying <= 0.0f && air_.phase == AirPhase::Ground;
    if (std::abs(dyaw_) > 1e-4f || speed > 0.2f) still_t_ = 0.0f;
    else still_t_ += dt;
    if (!standing) {
        legs_turning_ = false;
        legs_yaw_ *= std::exp(-dt * 0.69314718f / 0.08f);
    } else {
        legs_yaw_ = wrap_angle(legs_yaw_ - dyaw_);
        const float a = std::abs(legs_yaw_);
        if (a > (in.turn_start >= 0.0f ? in.turn_start : tuning.turn_start) || (a > 0.15f && still_t_ > 0.5f)) legs_turning_ = true;
        if (legs_turning_) {
            const float s = std::min(a, tuning.turn_rate * dt * std::clamp(a / 0.25f, 0.35f, 1.0f));
            legs_yaw_ -= std::copysign(s, legs_yaw_);
            if (std::abs(legs_yaw_) < 0.02f) legs_turning_ = false;
        }
        legs_yaw_ = std::clamp(legs_yaw_, -tuning.turn_max, tuning.turn_max);
    }
    if (std::abs(legs_yaw_) < 1e-4f) return;
    const int hips = rig[Role::Hips];
    const glm::quat q = quat_yaw(-legs_yaw_);
    const glm::vec3 h = q * glm::vec3(pose_[size_t(hips)].t.x, 0.0f, pose_[size_t(hips)].t.z);
    pose_[size_t(hips)].t.x = h.x;
    pose_[size_t(hips)].t.z = h.z;
    rotate_in_model(hips, q);
    const glm::quat back = quat_yaw(legs_yaw_ / 3.0f);
    for (Role r : { Role::Spine, Role::Spine1, Role::Spine2 }) rotate_in_model(rig[r], back);
}

float CharacterAnimator::rnd() {
    rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
    return float(rng_ & 0xFFFFFFu) / float(0x1000000);
}

// POSTURE SEEN FROM OUTSIDE (posture.h), on the locomotion pose before the aim is put on it:
//   the chest's twist under a rifle held in both hands - a captured run swings the shoulders 19 - 40
//   degrees with free arms; holding a rifle a soldier keeps the chest on the way he faces: carry_twist_damp
//   of its yaw from the facing is taken out (over the two upper spine joints);
//   the chest's swing that is left (its fast part) is kept for arms(): the rifle at the ready moves with it;
//   the head steadied: head_steady of its fast swing taken out while moving (the gaze stays level, as a
//   runner's does - it was 1.2 - 1.5 rad/s rms at a run).
void CharacterAnimator::posture_steady(const CharacterAnimationInput& in) {
    const IAnimationRuntime& rt = *set_.runtime;
    const Rig& rig = rt.rig();
    const int s1 = rig[Role::Spine1], s2 = rig[Role::Spine2], head = rig[Role::Head];
    if (s1 < 0 || s2 < 0 || head < 0) return;
    if (rest_model_q_.size() != pose_.size()) {
        std::vector<Transform> rp(pose_.size());
        std::vector<glm::mat4> rm(model_.size());
        rt.rest_pose(rp);
        rt.local_to_model(*ctx_, rp, rm);
        rest_model_q_.resize(rm.size());
        for (size_t j = 0; j < rm.size(); ++j) rest_model_q_[j] = glm::normalize(glm::quat_cast(glm::mat3(rm[j])));
    }
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    const bool tp = tuning.posture_tp && !in.first_person && !in.swimming;
    const float moving = smooth01((dbg_.speed - 0.3f) / 0.9f);
    if (tp && held_ == HeldItem::Rifle && tuning.carry_twist_damp > 0.0f) {
        const float yaw = yaw_of_turn(model_rotation(s2) * glm::inverse(rest_model_q_[size_t(s2)]));
        const float k = std::clamp(tuning.carry_twist_damp, 0.0f, 1.0f) * smooth01(equip_t_) * (1.0f - smooth01(std::clamp(in.dying, 0.0f, 1.0f)));
        const glm::quat q = quat_yaw(0.5f * k * yaw);            // (+ turns left: back toward the facing)
        rotate_in_model(s1, q);
        rotate_in_model(s2, q);
    }
    // COUNTER-ROTATION (round 3, 2026-12-02): in a run the shoulders turn AGAINST the hips' swing. The CMU run the player
    // plays turns them together (pelvis-chest correlation +0.90, vibe_animbench posture), the generated sprint already
    // against. So the take is MEASURED as it plays: beta = how much of the hips' fast swing (high-passed yaw) the chest
    // follows (running regression over ~0.6 s), and only (beta + counter_rotation) of that swing is taken out of the chest,
    // which leaves the chest at -counter_rotation of the hips' swing; a take that already counters is left alone.
    if (const int hips = rig[Role::Hips]; hips >= 0) {
        const auto wrap = [](float a) { return std::remainder(a, 2.0f * kPi); };
        const float py = yaw_of_turn(model_rotation(hips) * glm::inverse(rest_model_q_[size_t(hips)]));
        const float cy = yaw_of_turn(model_rotation(s2) * glm::inverse(rest_model_q_[size_t(s2)]));
        if (!posture_init_) { pelvis_yaw_lp_ = py; chest_yaw_lp_ = cy; swing_hh_ = 0.0f; swing_ch_ = 0.0f; }
        const float a = 1.0f - std::exp(-dt / std::max(tuning.chest_swing_tau, 1e-3f));
        pelvis_yaw_lp_ = wrap(pelvis_yaw_lp_ + wrap(py - pelvis_yaw_lp_) * a);
        chest_yaw_lp_ = wrap(chest_yaw_lp_ + wrap(cy - chest_yaw_lp_) * a);
        const float hh = wrap(py - pelvis_yaw_lp_), ch = wrap(cy - chest_yaw_lp_);
        const float b = 1.0f - std::exp(-dt / 0.6f);
        swing_hh_ += (hh * hh - swing_hh_) * b;
        swing_ch_ += (ch * hh - swing_ch_) * b;
        const float beta = swing_ch_ / std::max(swing_hh_, 1e-4f);
        const float run = smooth01((dbg_.speed - 1.5f) / 1.5f);
        const float w = tp && tuning.counter_rotation > 0.0f ? run * (1.0f - smooth01(std::clamp(in.dying, 0.0f, 1.0f))) : 0.0f;
        const float take = w * std::clamp(beta + std::clamp(tuning.counter_rotation, 0.0f, 1.0f), 0.0f, 1.5f);
        if (take > 1e-3f) {   // half on each of Spine1 / Spine2 (Spine2 gets both); quat_yaw turns the other way to yaw_of_turn
            const glm::quat q = quat_yaw(0.5f * take * hh);
            rotate_in_model(s1, q);
            rotate_in_model(s2, q);
        }
    }
    const glm::quat cd = glm::normalize(model_rotation(s2) * glm::inverse(rest_model_q_[size_t(s2)]));
    const glm::quat hq = glm::normalize(model_rotation(head));
    if (!posture_init_) { chest_lp_ = cd; head_lp_ = hq; }
    chest_swing_ = high_pass(chest_lp_, cd, dt, tuning.chest_swing_tau);
    const glm::quat hs = high_pass(head_lp_, hq, dt, tuning.head_steady_tau);
    const float w = tp ? std::clamp(tuning.head_steady, 0.0f, 1.0f) * moving : 0.0f;
    if (w > 1e-3f) rotate_in_model(head, turn_share(glm::inverse(hs), w));
    posture_init_ = true;
}

// THE CAPTURED AIM (2026-12-11, agent "lafan"; the owner: "use LaFAN1's aim posture as the base for holding / aiming the
// gun - the current aim pose still has a wrong shoulder position"). Aiming a long gun, the upper body is first put in the
// pose of a real aim - lafan_aim_stand, a performer standing with a rifle shouldered (anim/offline/lafan.cpp aim_stand_span,
// cooked on this machine) - and then arms() fits the hands to the grips as before: the collarbones and so the shoulders' place
// come from the capture, the hands (and with them the arms) from the gun. The spine is taken in the root's frame with the capture's gun line turned
// onto the facing (the performer's chest is bladed against the gun as a shooter's is; the aim's pitch and yaw are added
// after, in upper_body); collarbones against the chest as captured. Not the spine in first person (the camera
// is the controller's eye: a bladed chest would bring the collar into the picture). Weight: the aim's own ease.
void CharacterAnimator::aim_data_layer(const CharacterAnimationInput& in) {
    const IAnimationRuntime& rt = *set_.runtime;
    const Rig& rig = rt.rig();
    if (aim_clip_ == -2) {
        aim_clip_ = rt.find_clip("lafan_aim_stand");
        if (aim_clip_ >= 0) {
            // the gun line: from the trigger hand to the support hand, across the clip (its mean, so it does not wobble)
            aim_src_.resize(pose_.size());
            aim_model_.resize(pose_.size());
            glm::vec2 sum(0.0f);
            const float dur = rt.clip(aim_clip_).duration;
            for (int i = 0; i < 8; ++i) {
                rt.sample(*ctx_, 2, aim_clip_, dur * float(i) / 8.0f, aim_src_);
                aim_src_[0] = Transform{};
                rt.local_to_model(*ctx_, aim_src_, aim_model_);
                const glm::vec3 d = glm::vec3(aim_model_[size_t(rig[Role::LeftHand])][3]) - glm::vec3(aim_model_[size_t(rig[Role::RightHand])][3]);
                const float l = std::sqrt(d.x * d.x + d.z * d.z);
                if (l > 1e-4f) sum += glm::vec2(d.x, d.z) / l;
            }
            aim_delta_ = glm::length(sum) > 1e-3f ? std::atan2(sum.x, -sum.y) : 0.0f;
        }
    }
    if (aim_clip_ < 0 || held_ != HeldItem::Rifle) return;
    const float w = std::clamp(tuning.aim_data, 0.0f, 1.0f) * smooth01(aim_w_) * smooth01(equip_t_) * (1.0f - reload_w_) * std::clamp(weapon.stock, 0.0f, 1.0f);
    if (w < 1e-3f) return;
    const float dur = std::max(rt.clip(aim_clip_).duration, 0.1f);
    aim_clip_t_ = std::fmod(aim_clip_t_ + std::clamp(in.dt, 0.0f, 0.1f), dur);
    rt.sample(*ctx_, 2, aim_clip_, aim_clip_t_, aim_src_);
    aim_src_[0] = Transform{};
    auto mix = [&](int j, const glm::quat& to, float k) {
        if (j < 0 || k <= 0.0f) return;
        glm::quat t = to;
        if (glm::dot(t, pose_[size_t(j)].r) < 0.0f) t = -t;
        pose_[size_t(j)].r = glm::normalize(glm::slerp(pose_[size_t(j)].r, t, k));
    };
    if (!in.first_person) {
        // the spine in the root's frame, the capture's gun line turned onto the facing
        rt.local_to_model(*ctx_, aim_src_, aim_model_);
        const glm::quat C = quat_yaw(aim_delta_);
        for (Role r : { Role::Spine, Role::Spine1, Role::Spine2 }) {
            const int j = rig[r];
            if (j < 0) continue;
            glm::quat want = C * glm::normalize(glm::quat_cast(glm::mat3(aim_model_[size_t(j)])));
            // the blade (the joint's turn about the vertical against the gun line) at tuning.aim_blade of the capture's: the
            // performer's 30 degrees bent the wrists 26 - 32 degrees on the grips (the [hold] test's bound is 25)
            const glm::vec3 fj = want * glm::vec3(0.0f, 0.0f, -1.0f);
            if (fj.x * fj.x + fj.z * fj.z > 1e-6f) want = quat_yaw((1.0f - std::clamp(tuning.aim_blade, 0.0f, 1.0f)) * std::atan2(fj.x, -fj.z)) * want;
            const int p = rt.skeleton().parents[size_t(j)];
            mix(j, glm::inverse(model_rotation(p)) * want, w);
        }
    }
    // the collarbones against the chest as captured (the arms below them are fitted to the grips by arms(): taken from the capture
    // too, their twist bent the wrists 26 - 32 degrees on the grips - the hands come from the gun)
    for (Role r : { Role::LeftShoulder, Role::RightShoulder })
        mix(rig[r], aim_src_[size_t(rig[r])].r, w);
}

void CharacterAnimator::upper_body(const CharacterAnimationInput& in) {
    const Rig& rig = set_.runtime->rig();
    posture_steady(in);
    const bool crouch_clip = match_.frame >= 0 && (set_.db.range_of(uint32_t(match_.frame)).tags & kTagCrouch) != 0;
    const float pitch_all = std::clamp(in.aim_pitch, -tuning.aim_pitch_down, tuning.aim_pitch_up);
    const float share = in.first_person ? tuning.spine_pitch_share_fp : tuning.spine_pitch_share;
    // The aim's pitch over the spine (and neck and head for those who see the character from
    // outside); folded forward when crouched; a shot rocks the chest back a little.
    // AIM OFFSET: the aim's yaw from the hips (in.aim_yaw) twists the spine by the same weights;
    // the pitch is then about the TURNED chest's right axis (with yaw 0 this is rot_x, as before).
    const float yaw_all = std::clamp(in.aim_yaw, -tuning.aim_yaw_max, tuning.aim_yaw_max);
    // THE AIM POSE GRID (anim/aim_grid.h, 2026-12-12): a rifle shouldered and aimed, seen from outside, takes the authored
    // upper body for the part of the aim the grid covers (+-60 degrees), by the aim's own weight (eased: no pop in or out);
    // the procedural spread below is left what the grid does not take - all of it at the ready, in the own view, beyond
    // the grid. arms() then fits the rifle to the eye and the butt to the shoulder, and puts the barrel on the aim point.
    grid_w_ = 0.0f;
    if (!in.first_person && in.sight_aim && held_ == HeldItem::Rifle && tuning.aim_grid > 0.0f)
        grid_w_ = std::clamp(tuning.aim_grid, 0.0f, 1.0f) * smooth01(aim_w_) * smooth01(equip_t_) * (1.0f - reload_w_) *
                  (1.0f - smooth01(stow_w_)) * (1.0f - smooth01(carry_w_)) * (1.0f - smooth01(std::clamp(in.dying, 0.0f, 1.0f))) *
                  std::clamp(weapon.stock, 0.0f, 1.0f);
    const float grid_pitch = aimgrid::covered_pitch(pitch_all), grid_yaw = aimgrid::covered_yaw(yaw_all);
    const float pitch = pitch_all - grid_w_ * grid_pitch, yaw = yaw_all - grid_w_ * grid_yaw;      // (the procedural spread's part)
    if (grid_w_ > 1e-4f) {
        const aimgrid::Pose gp = aimgrid::sample(grid_pitch, grid_yaw, grid_w_);
        for (int j = 0; j < aimgrid::kJoints; ++j)
            if (const int jj = rig[aimgrid::kRole[j]]; jj >= 0) rotate_in_model(jj, aimgrid::increment(gp, j));
    }
    const glm::vec3 ax = quat_yaw(-yaw_all) * glm::vec3(1.0f, 0.0f, 0.0f), az = quat_yaw(-yaw_all) * glm::vec3(0.0f, 0.0f, 1.0f);
    auto pitch_q = [&](float a) { return glm::angleAxis(a, ax); };
    const float kick = recoil_curve(recoil_t_, weapon.recoil_duration);
    const float crouch_bend = (crouch_clip ? 0.25f : 0.55f) * std::clamp(in.crouch, 0.0f, 1.0f);
    {
        const Role spine[3] = { Role::Spine, Role::Spine1, Role::Spine2 };
        const float* w = tuning.spine_aim_weights;
        const float wsum = std::max(w[0] + w[1] + w[2], 1e-3f);
        if (std::abs(yaw) > 1e-5f)
            for (int i = 0; i < 3; ++i) rotate_in_model(rig[spine[i]], quat_yaw(-yaw * w[i] / wsum));
        for (int i = 0; i < 3; ++i) rotate_in_model(rig[spine[i]], pitch_q(share * pitch * w[i] / wsum - crouch_bend / 3.0f));
    }
    if (kick > 0.0f && held_ == HeldItem::Rifle) rotate_in_model(rig[Role::Spine2], pitch_q(0.02f * kick));
    if (!in.first_person) {
        rotate_in_model(rig[Role::Neck], pitch_q(0.20f * pitch));
        rotate_in_model(rig[Role::Head], pitch_q(0.30f * pitch));
        // Aiming a rifle, the head leans over to the stock and down to the sights.
        // (shouldered - in.sight_aim - the head stays nearly upright: arms() brings the rifle to the eye)
        const float sight = held_ == HeldItem::Rifle ? tuning.head_to_sights * smooth01(equip_t_) * (1.0f - reload_w_) * smooth01(aim_w_) * (in.sight_aim ? 0.0f : 1.0f) : 0.0f;
        if (sight > 1e-3f) {
            rotate_in_model(rig[Role::Neck], glm::angleAxis(-0.10f * sight, az));
            rotate_in_model(rig[Role::Head], glm::angleAxis(-0.12f * sight, az) * pitch_q(-0.07f * sight));
        }
    }
    // Not aiming, a character is not a statue: its own posture, breathing, the weight from one
    // leg to the other, a hand to the head, the head looking about (life_layers.cpp). All of it
    // stops the moment the aim comes up or a shot is fired.
    life_layers(in, 0);
    if (in.dying > 0.0f) {
        const float d = smooth01(std::clamp(in.dying, 0.0f, 1.0f));
        glm::vec2 hd(in.hit_dir.x, in.hit_dir.z);
        const float hl = glm::length(hd);
        hd = hl > 1e-4f ? hd / hl : glm::vec2(0.0f, -1.0f);
        // (shot from the front: over backward; from behind: folding forward; from a side: toward the other)
        const glm::quat fold = glm::angleAxis(-0.30f * hd.x * d, glm::vec3(0.0f, 0.0f, 1.0f)) * rot_x((hd.y > 0.0f ? 0.42f : -0.60f) * std::abs(hd.y) * d - 0.12f * d);
        rotate_in_model(rig[Role::Spine], glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), fold, 0.5f));
        rotate_in_model(rig[Role::Spine2], glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), fold, 0.5f));
        rotate_in_model(rig[Role::Neck], rot_x(-0.25f * d));
        rotate_in_model(rig[Role::Head], rot_x(-0.35f * d) * glm::angleAxis(0.20f * hd.x * d, glm::vec3(0.0f, 0.0f, 1.0f)));
    }
    // A hit: the torso gives the way the shot went and comes back (a look only: the controller
    // is not moved, the aim is not thrown).
    {
        const float dt = std::clamp(in.dt, 0.0f, 0.1f);
        if (in.hit_seq != hit_seq_) {
            hit_seq_ = in.hit_seq;
            const float kHalf = 0.09f;
            const float peak = tuning.flinch * std::clamp(in.hit_power, 0.2f, 2.0f);
            const float kickv = peak * (4.0f * 0.69314718f / kHalf * 0.5f) * 2.7182818f;
            glm::vec2 d(in.hit_dir.x, in.hit_dir.z);
            const float dl = glm::length(d);
            d = dl > 1e-4f ? d / dl : glm::vec2(0.0f, 1.0f);
            flinch_pitch_v_ = std::clamp(flinch_pitch_v_ + d.y * kickv, -3.0f * kickv, 3.0f * kickv);
            flinch_roll_v_ = std::clamp(flinch_roll_v_ + d.x * kickv, -3.0f * kickv, 3.0f * kickv);
            dip_v_ += 0.03f * (4.0f * 0.69314718f / kDipHalflife * 0.5f) * 2.7182818f;
        }
        decay_spring(flinch_pitch_, flinch_pitch_v_, 0.09f, dt);
        decay_spring(flinch_roll_, flinch_roll_v_, 0.09f, dt);
        if (std::abs(flinch_pitch_) + std::abs(flinch_roll_) > 1e-4f) {
            const float share = in.first_person ? 0.35f : 1.0f;          // (from the player's own eyes: a nudge of the arms, not a lurch)
            const glm::quat q = glm::angleAxis(-flinch_roll_ * share, glm::vec3(0.0f, 0.0f, 1.0f)) * rot_x(flinch_pitch_ * share);
            rotate_in_model(rig[Role::Spine1], q);
            if (!in.first_person) rotate_in_model(rig[Role::Head], glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), q, 0.6f));
        }
    }
    face_layer(in);
}

// A BULLET'S IMPACT (2026-11-30, the owner: "more bullet effect when hitting someone, like real
// physics"). Where it struck and which way it went: the bone it struck and those it hangs from
// are each given a turn about their own joint as a body takes a blow - the angular impulse r x J
// (r from the joint to where the bullet struck) over that joint's reach (its moment of inertia,
// which grows with r squared), less the further up the chain (more of the body to move): a shot
// to the head snaps it back, one to a shoulder twists the trunk, one low on a leg buckles the
// knee, one in the chest bends the spine at every vertebra a little. Then each springs back as
// muscles hold it - quickly, a little past and back - or, dying, hardly: the blow goes on into
// the fall (npc_dying_pose hands the parts' motion on to the ragdoll). In every mode, last of all.
void CharacterAnimator::impact_layer(const CharacterAnimationInput& in, float dt) {
    const IAnimationRuntime& rt = *set_.runtime;
    const SkeletonDef& sk = rt.skeleton();
    const size_t nb = size_t(sk.size());
    if (imp_th_.size() != nb) { imp_th_.assign(nb, glm::vec3(0.0f)); imp_w_.assign(nb, glm::vec3(0.0f)); imp_on_ = false; }
    if (in.impact_seq != impact_seq_) {
        impact_seq_ = in.impact_seq;
        const float dl = glm::length(in.impact_dir);
        if (in.impact_power > 0.0f && dl > 1e-4f && model_.size() == nb) {
            const glm::vec3 P = in.impact_point, d = in.impact_dir / dl;
            // the bone struck: the one whose span (its joint to a child's) passes nearest
            int best = -1;
            float bd = 1e9f;
            for (size_t c = 0; c < nb; ++c) {
                const int p = sk.parents[c];
                if (p < 0) continue;
                const glm::vec3 a(model_[size_t(p)][3]), ab = glm::vec3(model_[c][3]) - a;
                const float l2 = glm::dot(ab, ab);
                if (l2 < 0.03f * 0.03f) continue;                       // (fingers, the face's small bones)
                const float t = std::clamp(glm::dot(P - a, ab) / l2, 0.0f, 1.0f);
                const float dd = glm::length(P - (a + ab * t));
                if (dd < bd) { bd = dd; best = p; }
            }
            if (best >= 0) {
                // (J: a rifle bullet's push, as a game shows it - the momentum itself, 3.6 N s,
                //  would hardly be seen; the bones' "reach" is in m^2 plus a stiffness at the joint)
                const glm::vec3 J = d * (3.0f * std::min(in.impact_power, 3.0f));
                float share = 1.0f;
                for (int j = best, depth = 0; j >= 0 && depth < 6; j = sk.parents[size_t(j)], ++depth) {
                    const glm::vec3 r = P - glm::vec3(model_[size_t(j)][3]);
                    imp_w_[size_t(j)] += share * glm::cross(r, J) / (glm::dot(r, r) + 0.02f);
                    share *= 0.45f;
                }
                imp_on_ = true;
            }
        }
    }
    if (!imp_on_) return;
    // the hold: 2.2 Hz a little under critical damping (one small swing back); dying, 1.4 Hz and
    // damped (no hold, but the clip and then the ragdoll carry it - a looser spring bent the trunk
    // double and a tight shirt let the skin through)
    const float f = in.impact_limp ? 1.4f : 2.2f, zeta = in.impact_limp ? 0.9f : 0.55f;
    const float w0 = 2.0f * kPi * f, K = w0 * w0, C = 2.0f * zeta * w0;
    const float h = dt * 0.25f;
    float energy = 0.0f;
    for (size_t j = 0; j < nb; ++j) {
        glm::vec3& th = imp_th_[j];
        glm::vec3& w = imp_w_[j];
        if (glm::dot(th, th) + glm::dot(w, w) < 1e-10f) continue;
        for (int s = 0; s < 4; ++s) { w += (-K * th - C * w) * h; th += w * h; }
        const float a = glm::length(th);
        if (a > 0.6f) { th *= 0.6f / a; const glm::vec3 u = th / 0.6f; w -= u * glm::dot(w, u); }      // (35 degrees at a joint at most)
        energy += a + 0.05f * glm::length(w);
    }
    if (energy < 1e-4f) {
        std::fill(imp_th_.begin(), imp_th_.end(), glm::vec3(0.0f));
        std::fill(imp_w_.begin(), imp_w_.end(), glm::vec3(0.0f));
        imp_on_ = false;
        return;
    }
    for (size_t j = 0; j < nb; ++j) {
        const float a = glm::length(imp_th_[j]);
        if (a > 1e-5f) rotate_in_model(int(j), glm::angleAxis(a, imp_th_[j] / a));
    }
    rt.local_to_model(*ctx_, pose_, model_);
}

// The face: blinks, eyes that get where the head is going before it does and dart about a little
// in between, a jaw that drops when hit or out of breath, brows that go up with a hit. Seen from
// outside at full detail only; the joints are optional (AnimationSet::face).
void CharacterAnimator::face_layer(const CharacterAnimationInput& in) {
    const AnimationSet::Face& F = set_.face;
    if (!F.ok || in.first_person || in.lod > 0 || tuning.face <= 0.0f) return;
    if (!rng_seeded_) return;                                   // (the idle layer seeds the sequence)
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    const float dying = std::clamp(in.dying, 0.0f, 1.0f);
    // ---- blinking: every few seconds, a tenth of a second; sometimes twice; with a turn of the eyes ----
    blink_left_ -= dt;
    if (blink_left_ <= 0.0f && blink_t_ < 0.0f) {
        blink_t_ = 0.0f;
        ++blinks_;
        blink_left_ = rnd() < 0.15f ? 0.30f + 0.15f * rnd() : 2.0f + 4.5f * rnd();
    }
    float shut = 0.0f;
    if (blink_t_ >= 0.0f) {
        blink_t_ += dt;
        const float kDown = 0.055f, kUp = 0.11f;                 // (down faster than up)
        shut = blink_t_ < kDown ? blink_t_ / kDown : 1.0f - (blink_t_ - kDown) / kUp;
        if (blink_t_ >= kDown + kUp) { blink_t_ = -1.0f; shut = 0.0f; }
        shut = smooth01(std::clamp(shut, 0.0f, 1.0f));
    }
    shut = std::max({ shut, smooth01(dying) * 0.85f, std::clamp(tuning.blink_hold, 0.0f, 1.0f) });
    lid_ = shut;
    // ---- eyes: at the target at once (the head follows), and small darts while nothing is looked at ----
    dart_left_ -= dt;
    if (dart_left_ <= 0.0f) {
        dart_left_ = 0.5f + 2.2f * rnd();
        dart_yaw_ = (rnd() - 0.5f) * 0.16f;
        dart_pitch_ = (rnd() - 0.5f) * 0.07f;
    }
    float ey = (gaze_want_yaw_ - gaze_yaw_) + dart_yaw_ * gaze_w_ + hlook_eye_yaw_;      // (+ the held look's share: hold_look)
    float ep = (gaze_want_pitch_ - gaze_pitch_) + dart_pitch_ * gaze_w_ + hlook_eye_pitch_;
    ey = std::clamp(ey + tuning.eyes_hold, -0.55f, 0.55f);
    ep = std::clamp(ep, -0.35f, 0.30f);
    // (an eye moves in a few hundredths of a second: no easing to speak of)
    const float ke = 1.0f - std::exp(-dt / 0.025f);
    eye_yaw_ += (ey - eye_yaw_) * ke;
    eye_pitch_ += (ep - eye_pitch_) * ke;
    // ---- jaw and brows: a hit, dying, out of breath ----
    const float hurt = std::clamp((std::abs(flinch_pitch_) + std::abs(flinch_roll_)) / std::max(tuning.flinch, 1e-3f), 0.0f, 1.0f);
    const float speed = glm::length(glm::vec2(in.velocity.x, in.velocity.z));
    const float breath = speed > 9.5f ? 0.035f + 0.02f * std::sin(time_ * 6.0f) : 0.0f;
    spring_to(jaw_, jaw_v_, std::max({ 0.16f * hurt, 0.22f * smooth01(dying), breath, tuning.jaw_hold, in.face_jaw }), 0.06f, dt);
    spring_to(brow_, brow_v_, std::max(hurt, 0.6f * smooth01(dying)) + in.face_brow, 0.06f, dt);
    spring_to(face_lid_, face_lid_v_, std::clamp(in.face_lid, -1.0f, 1.0f), 0.10f, dt);

    const float k = std::clamp(tuning.face, 0.0f, 1.0f);
    const glm::vec3 kY(0.0f, 1.0f, 0.0f);
    for (int side = 0; side < 2; ++side) {
        // (+yaw looks right: about -Y; +pitch looks up: about +X; a lid comes down about -X)
        rotate_in_model(F.eye[side], glm::angleAxis(-eye_yaw_ * k, kY) * rot_x(eye_pitch_ * k));
        // the lids go with the eye's height, and shut
        // (the expression's lids: narrowed - the upper down, the lower up -, or wide: the upper lifted)
        const float el = face_lid_ > 0.0f ? 0.62f * face_lid_ : 0.30f * face_lid_;
        const float lu = std::max(lid_, el), ll = std::max(lid_, std::max(face_lid_, 0.0f) * 1.6f);
        rotate_in_model(F.lid_up[side], rot_x((0.6f * eye_pitch_ - 0.50f * lu) * k));
        if (F.lid_lo[side] >= 0) rotate_in_model(F.lid_lo[side], rot_x((0.3f * eye_pitch_ + 0.10f * ll) * k));
        if (F.brow[side] >= 0) pose_[size_t(F.brow[side])].t.y += 0.0045f * brow_ * k;
    }
    if (F.jaw >= 0) rotate_in_model(F.jaw, rot_x(-jaw_ * k));
}


void CharacterAnimator::feet(const CharacterAnimationInput& in, glm::vec2 v_local, float speed, float accel) {
    const IAnimationRuntime& rt = *set_.runtime;
    const Rig& rig = rt.rig();
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    const bool on_ground = in.grounded && !in.swimming;
    const bool full = in.lod == 0;
    const int hips = rig[Role::Hips];
    const glm::vec3 hipP(model_[size_t(hips)][3]);
    const glm::vec2 mdir = speed > 0.3f ? v_local / speed : glm::vec2(0.0f, -1.0f);
    const float w = std::clamp(tuning.foot_ik_weight, 0.0f, 1.0f);
    glm::vec3 target[2];
    float slope[2] = { 0.0f, 0.0f }, roll[2] = { 0.0f, 0.0f };
    float lowest = 0.0f;
    bool  any_planted = false;
    for (int side = 0; side < 2; ++side) {
        const int ft = rig[side == 0 ? Role::LeftFoot : Role::RightFoot];
        glm::vec3 base(model_[size_t(ft)][3]);
        base.y += pelvis_drop_;                // (the crouch's and the landing's hips drop is taken by the knees, not the feet)
        glm::vec3 t = base;
        // Stride warp: the feet reach further along the way the character goes, so a foot on the
        // ground travels back under the body as fast as the ground does. A leg is only so long:
        // where the stride asks for more, the foot leaves the ground (it rises on the circle the
        // leg can reach) instead of being dragged over it. Contact gets shorter and the step gets a
        // flight, which is what running faster is. The hips come down a little to lengthen it.
        glm::vec2 rel(t.x - hipP.x, t.z - hipP.z);
        if (std::abs(foot_warp_) > 1e-4f) {           // (the warp beyond the hips': the feet step along the real way - lower_body)
            const glm::vec3 r3 = quat_yaw(foot_warp_) * glm::vec3(rel.x, 0.0f, rel.y);
            rel = glm::vec2(r3.x, r3.z);
        }
        if (stride_ > 1.0f) {
            const int up = rig[side == 0 ? Role::LeftUpLeg : Role::RightUpLeg], lo = rig[side == 0 ? Role::LeftLeg : Role::RightLeg];
            const glm::vec3 pu = glm::vec3(model_[size_t(up)][3]) + glm::vec3(0.0f, pelvis_ik_, 0.0f);
            const float reach = (glm::length(glm::vec3(model_[size_t(lo)][3]) - glm::vec3(model_[size_t(up)][3])) +
                                 glm::length(base - glm::vec3(model_[size_t(lo)][3]))) * 0.985f;
            // (measured from under the foot's own hip joint: the width of the stance is not stride)
            rel += mdir * (glm::dot(glm::vec2(t.x - pu.x, t.z - pu.z), mdir) * (stride_ - 1.0f));
            glm::vec2 d(hipP.x + rel.x - pu.x, hipP.z + rel.y - pu.z);
            float dl = glm::length(d);
            const float cap = tuning.stride_reach * reach;
            if (dl > cap) {
                d *= cap / dl;
                rel = glm::vec2(pu.x + d.x - hipP.x, pu.z + d.y - hipP.z);
                dl = cap;
            }
            // (the circle of a leg that keeps a bend in the knee - a leg driven to its full length
            // snaps straight and back - or of the leg as long as the capture has it at this moment)
            const float own = std::min(glm::length(base - glm::vec3(model_[size_t(up)][3])), reach);
            const float allow = std::max(tuning.stride_leg * reach, own);
            t.y = std::max(t.y, pu.y - std::sqrt(std::max(allow * allow - dl * dl, 0.0f)));
        }
        t.x = hipP.x + rel.x;
        t.z = hipP.z + rel.y;
        // Foot lock: a foot the capture has on the ground stays where it stands in the world
        // (on what it stands on, if that moves); let go, the difference eases away. Never in
        // the air, at speed, or through a hard start or stop: that would pull like rubber.
        Lock& lk = lock_[side];
        // (a pivot: the body accelerating hard - see pivot_break below)
        const float pivot = smooth01((accel - tuning.pivot_accel) / std::max(tuning.pivot_accel, 1e-3f));
        const bool want = full && tuning.foot_lock && cur_.contact[side] && on_ground && air_.phase == AirPhase::Ground &&
                          speed < tuning.foot_lock_max_speed && accel < tuning.foot_lock_max_accel &&
                          std::abs(warp_rate_) < glm::mix(tuning.lock_max_warp_rate, std::max(tuning.pivot_warp_rate, tuning.lock_max_warp_rate), pivot);
        const glm::vec3 tw = in.position + model_to_world_vec(t, in.facing_yaw);
        // STEPS (standing: a turn in place, a shift of the stance): a held foot that has fallen
        // behind its place is not dragged there - it is lifted and set down at it, one foot at a
        // time. The lift comes first and the foot travels while it is up.
        const bool standing = full && on_ground && tuning.foot_lock && speed < 1.0f && air_.phase == AirPhase::Ground && in.dying <= 0.0f;
        float lift = 0.0f;
        if (lk.step >= 0.0f) {
            lk.step += dt / std::max(lk.quick ? std::max(tuning.recover_step_time, glm::length(lk.step_from) / std::max(tuning.recover_step_speed, 0.1f)) : tuning.step_time, 0.05f);   // (a long way back takes longer: round 3)
            const float s = std::min(lk.step, 1.0f);
            // (the foot holds its place in the world until it lifts, then travels: measured from the held
            //  point each frame - a fixed offset carried it along with the pose for the first frames)
            glm::vec3 hold = lk.world - tw;
            hold.y = 0.0f;
            lk.off = hold * (1.0f - smooth01((s - 0.12f) / 0.72f));
            lk.off_v = glm::vec3(0.0f);
            lift = std::min(tuning.step_height, 0.025f + 0.45f * glm::length(lk.step_from)) * std::sin(kPi * s);
            if (lk.step >= 1.0f || (!standing && !lk.quick) || !on_ground) { lk.step = -1.0f; lk.quick = false; }      // (done; or the body moves off: the offset eases away below)
        } else {
        // (a lock given up because the body turned or was pushed away is taken up again where the
        // foot now stands, once the body is at rest)
        if (!want || (speed < 0.2f && std::abs(yaw_rate_) < 0.3f && glm::length(lk.off) < 0.02f)) lk.broken = false;
        if (lk.on) lk.world += in.ground_velocity * dt;
        if (want && !lk.on && !lk.broken) {
            lk.on = true; lk.world = tw + lk.off; lk.off_v = glm::vec3(0.0f);
            // TOUCHDOWN (round 3, 2026-12-02): held where it was drawn the frame before - the pose's foot often still moves on the
            // frame the capture sets it down (after a clip change, a warp), and that frame was the worst planted slide of a
            // strafe flip, 2.6 m/s. The difference (a few cm) is the offset, eased away when the foot lifts.
            // (at most touchdown_share of what the lock may lag at this pace: a whole frame at a sprint is 11 cm, past the
            //  lock's own limit there - it let go, and the steady sprint slid 0.55 m/s)
            if (tuning.touchdown && lk.have_drawn) {
                glm::vec3 d = lk.drawn - lk.world;
                d.y = 0.0f;
                const float dl = glm::length(d);
                const float most = tuning.touchdown_share * glm::mix(tuning.foot_lock_break, tuning.foot_lock_break_fast, std::clamp((speed - 2.5f) / 3.0f, 0.0f, 1.0f));
                if (dl > 1e-5f) lk.world += d * (std::min(dl, most) / dl);
            }
        }
        if (lk.on) {
            lk.off = lk.world - tw;
            lk.off.y = 0.0f;
            // (standing, a foot steps long before it would be let go: the far limit is for a push)
            const float brk0 = standing && tuning.turn_in_place ? std::max(tuning.foot_lock_break, 0.40f)
                             : glm::mix(tuning.foot_lock_break, tuning.foot_lock_break_fast, std::clamp((speed - 2.5f) / 3.0f, 0.0f, 1.0f));
            // (2026-12-02) THE PLANT OF A CHANGE OF DIRECTION: while the body is turned round hard (a strafe flip,
            // a reversal, a cut at a run) the foot on the ground is the one it pushes off from - held up to
            // pivot_break instead of the short break of a steady gait, then a recovery step if still far behind.
            const float brk = std::max(brk0, tuning.pivot_break * pivot);
            // (and a held foot goes no further from its hip than a leg reaches: held past it the knee snapped
            //  straight and round - 86 rad/s through a sprint reversal, vibe_animbench moves)
            bool overreach = false;
            if (tuning.lock_reach > 0.0f) {
                const int up = rig[side == 0 ? Role::LeftUpLeg : Role::RightUpLeg], lo = rig[side == 0 ? Role::LeftLeg : Role::RightLeg];
                const glm::vec3 pu = glm::vec3(model_[size_t(up)][3]);
                const float leg = glm::length(glm::vec3(model_[size_t(lo)][3]) - pu) + glm::length(base - glm::vec3(model_[size_t(lo)][3]));
                const glm::vec3 held = t + world_to_model_vec(lk.off, in.facing_yaw);
                overreach = glm::length(glm::vec2(held.x - pu.x, held.z - pu.z)) > tuning.lock_reach * leg;
            }
            if (!want || glm::length(lk.off) > brk || overreach) {
                lk.on = false; lk.broken = want && speed < 0.2f;     // (moving: taken up again at once - or the recovery step below)
                // RECOVERY STEP (2026-12-01): a held foot let go far from where the pose has it (a clip
                // switch, a hard stop or reversal) is lifted and set down there, not slid over the ground
                // (the release spring dragged it at up to 6 m/s through a stop).
                // (through a pivot even a short lag is stepped out: let slide back, it showed as 2 m/s skates)
                const float rmin = glm::mix(tuning.recover_step_min, tuning.pivot_step_min, pivot);
                if (full && on_ground && cur_.contact[side] && glm::length(lk.off) > rmin) {
                    lk.step = 0.0f; lk.step_from = lk.off; lk.quick = true; lk.broken = false;
                }
            }
        }
        if (lk.on && standing && tuning.turn_in_place && lock_[side ^ 1].step < 0.0f) {
            const float trig = legs_turning_ ? 0.045f : still_t_ > 0.6f ? 0.06f : tuning.step_trigger;
            if (glm::length(lk.off) > trig) { lk.on = false; lk.broken = false; lk.step = 0.0f; lk.step_from = lk.off; }
        }
        if (!lk.on && lk.step < 0.0f) decay_spring(lk.off, lk.off_v, tuning.foot_release_halflife, dt);
        }
        // (round 3) A FOOT NOT HELD STAYS WITHIN REACH: stepping back from a lag, or easing back after a let-go, the offset keeps
        // the foot within lock_reach of its hip (or no further than the pose has it). Held in the world through the first of a
        // recovery step while the body ran on, the leg was stretched to 1.26 times its length and the knee snapped as the foot
        // came back, 44 - 49 rad/s through a start (vibe_animbench moves, real-asset test).
        // (not the let-go feet of a sprint, from 5 m/s: their stride is longer than that - pulled in, a steady sprint slid
        //  0.18 m/s; only in the air - the swing - or only in a recovery step, the sideways sprint's knee went 52 - 78 rad/s)
        if (tuning.reach_keep && !lk.on && (speed < 5.0f || (lk.step >= 0.0f && !cur_.contact[side])) && tuning.lock_reach > 0.0f && glm::dot(lk.off, lk.off) > 1e-8f) {
            const int up = rig[side == 0 ? Role::LeftUpLeg : Role::RightUpLeg], lo = rig[side == 0 ? Role::LeftLeg : Role::RightLeg];
            const glm::vec3 pu = glm::vec3(model_[size_t(up)][3]);
            const float leg = glm::length(glm::vec3(model_[size_t(lo)][3]) - pu) + glm::length(base - glm::vec3(model_[size_t(lo)][3]));
            const glm::vec3 held = t + world_to_model_vec(lk.off, in.facing_yaw);
            const glm::vec2 h(held.x - pu.x, held.z - pu.z), a(t.x - pu.x, t.z - pu.z);
            const float most = std::max(tuning.lock_reach * leg, glm::length(a)), hl = glm::length(h);
            if (hl > most) {
                const glm::vec2 e = h * (1.0f - most / hl);      // (at once: eased in over 1/15 s the knee went 78 rad/s)
                lk.off -= model_to_world_vec(glm::vec3(e.x, 0.0f, e.y), in.facing_yaw);
            }
        }
        lk.drawn = tw + lk.off;            // (TOUCHDOWN above: where it was drawn)
        dbg_.lock_lag[side] = glm::length(lk.off);
        lk.have_drawn = true;
        t += world_to_model_vec(lk.off, in.facing_yaw) * w;
        t.y += lift * w;
        // The ground under the foot: up a step or a slope, down into a dip, within reach.
        float g = 0.0f;
        if (full && on_ground && in.ground_height) {
            // (ground further away than a leg can follow is a drop or a wall beside the foot, not
            // something to stand on: the foot stays level with the body)
            g = ground_at(in, t);
            if (std::abs(g) > tuning.foot_ground_range) g = 0.0f;
            else if (cur_.contact[side]) {
                const float gt = ground_at(in, t + glm::vec3(0.0f, 0.0f, -0.16f));
                if (std::abs(gt) <= tuning.foot_ground_range) slope[side] = std::clamp(std::atan2(gt - g, 0.16f), -0.5f, 0.5f);
                // (and across: a foot on a side slope rolls with it, the sole flat on the ground)
                const float gs = ground_at(in, t + glm::vec3(0.10f, 0.0f, 0.0f));
                if (std::abs(gs) <= tuning.foot_ground_range) roll[side] = std::clamp(std::atan2(gs - g, 0.10f), -0.4f, 0.4f);
            }
        }
        spring_to(lk.ground, lk.ground_v, g, 0.05f, dt);
        // (the sole's tilt eased too: it came and went with the capture's contact flag in one frame
        //  - 50 rad/s at the ankle running up a 20 degree slope, vibe_animbench moves)
        spring_to(lk.pitch, lk.pitch_v, slope[side], 0.05f, dt);
        spring_to(lk.roll, lk.roll_v, roll[side], 0.05f, dt);
        slope[side] = lk.pitch;
        roll[side] = lk.roll;
        t.y += lk.ground * w;
        // (the hips follow the lower of the feet that STAND - a swinging foot over a slope is no reason to
        //  drop them: running up a 20 degree ramp the hips went down and up 20 cm a step, 48 rad/s at the knee)
        if (cur_.contact[side] || speed < 1.0f) { lowest = std::min(lowest, lk.ground * w); any_planted = true; }
        target[side] = t;
        dbg_.locked[side] = lk.on;
        dbg_.foot_target[side] = t;
    }
    // Pelvis compensation: when a foot has to go down, the hips go with it so the other leg is not
    // stretched; and a long stride is taken lower.
    if (!any_planted) lowest = pelvis_ik_target_;            // (both feet in the air: as it was)
    pelvis_ik_target_ = lowest;
    if (on_ground) lowest -= std::clamp((stride_ - 1.0f) * tuning.stride_drop, 0.0f, tuning.max_stride_drop);
    spring_to(pelvis_ik_, pelvis_ik_v_, lowest, 0.08f, dt);
    if (std::abs(pelvis_ik_) > 1e-4f) {
        pose_[size_t(hips)].t.y += pelvis_ik_;
        rt.local_to_model(*ctx_, pose_, model_, hips);
    }
    for (int side = 0; side < 2; ++side) {
        const int up = rig[side == 0 ? Role::LeftUpLeg : Role::RightUpLeg], lo = rig[side == 0 ? Role::LeftLeg : Role::RightLeg],
                  ft = rig[side == 0 ? Role::LeftFoot : Role::RightFoot];
        // Which way the knee points: as the capture has it while its leg is bent; a leg the capture
        // has (nearly) straight says nothing about that - its knee lies on the line from hip to
        // foot, and whatever is left over swings round from frame to frame once the foot is moved.
        // There the knee points where the hips face.
        const glm::vec3 pa(model_[size_t(up)][3]), pk(model_[size_t(lo)][3]), pf(model_[size_t(ft)][3]);
        const float leg = glm::length(pk - pa) + glm::length(pf - pk);
        const float straight = smooth01((glm::length(pf - pa) / std::max(leg, 1e-4f) - 0.90f) / 0.07f);
        const glm::vec3 fwd = glm::mat3(model_[size_t(hips)]) * glm::vec3(0.0f, 0.0f, -1.0f);
        glm::vec3 own = pk - (pa + pf) * 0.5f;
        const float own_len = glm::length(own);
        own = own_len > 1e-4f ? own / own_len : fwd;
        const glm::vec3 knee = glm::mix(own, fwd, straight);
        fit_limb(up, lo, ft, target[side], &knee, false, tuning.leg_soft);
        if (std::abs(slope[side]) + std::abs(roll[side]) > 1e-3f) {      // the sole follows the slope
            rotate_in_model(ft, rot_x(slope[side] * w) * glm::angleAxis(roll[side] * w, glm::vec3(0.0f, 0.0f, 1.0f)));
            rt.local_to_model(*ctx_, pose_, model_, ft);
        }
    }
}

// FIRST-PERSON WEAPON MOTION: the player's own weapon is not nailed to the camera. A view-space
// transform put before the weapon's offset (the hands are fitted to the result, so they go with it):
//   look lag   - turning the view, the weapon trails behind (a turn about a point behind the grip)
//   inertia    - speeding up, slowing down, side to side: it lags the body's acceleration
//   bob        - the hips' own rise and sway in the played gait, high-passed: in step with the feet
//   strafe     - canted a little into a sideways run
//   sprint     - at a sprint, not aiming: turned in across the chest, muzzle down
//   air / land - lower going up, higher coming down; the landing's pelvis dip pushes it down
// Aiming takes most of it away (the sights stay on the crosshair). Critically damped springs: no
// pop, no oscillation. tuning.fp_motion scales everything (0 = none).
glm::mat4 CharacterAnimator::fp_weapon_motion(const CharacterAnimationInput& in) {
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    const float k = std::clamp(tuning.fp_motion, 0.0f, 2.0f);
    const int hips = set_.runtime->rig()[Role::Hips];
    const glm::vec3 hp(model_[size_t(hips)][3]);
    if (!fp_init_) { fp_hips_mean_ = hp; fp_init_ = true; }
    fp_hips_mean_ += (hp - fp_hips_mean_) * (1.0f - std::exp(-dt / 0.22f));
    const glm::vec3 bob = hp - fp_hips_mean_;
    const glm::vec2 v = world_to_facing(glm::vec2(in.velocity.x, in.velocity.z), in.facing_yaw);     // (x right, y back)
    const glm::vec2 a = world_to_facing(glm::vec2(accel_.x, accel_.z), in.facing_yaw);
    const float speed = glm::length(v);
    const bool ground = in.grounded && !in.swimming;
    const float steady = 1.0f - 0.80f * smooth01(aim_w_);              // aiming: a fifth of it
    // look lag (radians): behind the turn, both ways
    const glm::vec2 sway_t = glm::clamp(glm::vec2(yaw_rate_, pitch_rate_) * 0.022f, glm::vec2(-0.09f), glm::vec2(0.09f));
    spring_to(fp_sway_.x, fp_sway_v_.x, sway_t.x, 0.07f, dt);
    spring_to(fp_sway_.y, fp_sway_v_.y, sway_t.y, 0.07f, dt);
    // inertia (metres, view space): opposite to the acceleration; the air's vertical speed
    glm::vec3 lag_t(-a.x * 0.0011f, 0.0f, -a.y * 0.0011f);
    lag_t = glm::clamp(lag_t, glm::vec3(-0.025f), glm::vec3(0.025f));
    spring_to(fp_lag_, fp_lag_v_, lag_t, 0.09f, dt);
    spring_to(fp_air_, fp_air_v_, ground ? 0.0f : std::clamp(-in.velocity.y * 0.0030f, -0.025f, 0.025f), 0.10f, dt);
    // sprint: fast on the ground, not aiming, not firing or reloading, a rifle in the hands
    const bool sprint = ground && speed > 6.0f && !in.aiming && held_ == HeldItem::Rifle && since_shot_ > 0.4f && reload_t_ < 0.0f;
    spring_to(fp_sprint_, fp_sprint_v_, sprint ? 1.0f : 0.0f, sprint ? 0.12f : 0.06f, dt);
    const float sp = std::clamp(fp_sprint_, 0.0f, 1.0f);
    // CAMERA BOB from the foot plants: a foot the capture sets down (its contact flag rises) on the
    // ground, at a pace, kicks the camera down, toward that foot and into a hair of roll; critically
    // damped springs (0.12 s) bring it back. About 1 cm down at the run (4 m/s), 2 at the sprint.
    {
        const float kb = std::clamp(tuning.fp_camera_bob, 0.0f, 2.0f) * (1.0f - 0.8f * smooth01(aim_w_));
        for (int side = 0; side < 2; ++side) {
            const bool c = cur_.contact[side];
            if (c && !cam_contact_[side] && ground && air_.phase == AirPhase::Ground && speed > 0.8f && kb > 0.0f) {
                const float s = std::min(speed, 8.0f);
                const float toward = side == 0 ? -1.0f : 1.0f;          // (0 left foot: the camera goes a little left)
                cam_bob_v_ += glm::vec4(0.028f * s * toward, -0.085f * s, 0.0f, 0.030f * s * -toward) * kb;
            }
            cam_contact_[side] = c;
        }
        for (int i = 0; i < 4; ++i) decay_spring(cam_bob_[i], cam_bob_v_[i], 0.12f, dt);
        if (kb <= 0.0f) cam_bob_ = cam_bob_v_ = glm::vec4(0.0f);
        cam_bob_ = glm::clamp(cam_bob_, glm::vec4(-0.03f, -0.04f, -0.03f, -0.02f), glm::vec4(0.03f, 0.04f, 0.03f, 0.02f));
    }
    // (the bob is the GAIT's: standing, the hips' breathing, a flinch or a landing are not steps)
    const float ground_w = (ground ? 1.0f : 0.3f) * smooth01((speed - 0.5f) / 2.0f);
    decay_spring(fp_land_, fp_land_v_, 0.10f, dt);               // (a landing only: a hit dips the pelvis too, but the weapon stays on the view)
    const float dip = std::max(-fp_land_, 0.0f);
    // translation (view space: x right, y up, z back)
    glm::vec3 tr = fp_lag_ * steady;
    tr.x += (bob.x * 0.30f) * steady * ground_w;
    tr.y += (bob.y * 0.35f * ground_w - dip * 1.0f + fp_air_) * steady;
    tr += glm::vec3(-0.035f, -0.030f, 0.025f) * sp;
    // rotation about the right hand's grip
    const float roll = std::clamp(-v.x * 0.0055f, -0.06f, 0.06f) * steady + bob.x * 0.6f * steady * ground_w - 0.30f * sp;
    const float yaw = fp_sway_.x * steady + 0.38f * sp;                     // (+ = muzzle to the left)
    const float pitch = -fp_sway_.y * steady - dip * 1.2f * steady - 0.16f * sp;
    const glm::vec3 pv = weapon.grip_r;
    const glm::quat q = quat_yaw(yaw * k) * rot_x(pitch * k) * glm::angleAxis(roll * k, glm::vec3(0.0f, 0.0f, 1.0f));
    return glm::translate(glm::mat4(1.0f), tr * k) * glm::translate(glm::mat4(1.0f), pv) * glm::mat4_cast(q) * glm::translate(glm::mat4(1.0f), -pv);
}

void CharacterAnimator::arms(const CharacterAnimationInput& in) {
    const IAnimationRuntime& rt = *set_.runtime;
    const Rig& rig = rt.rig();
    // THE COLLARBONES' FLOOR (anim/shoulder_girdle.h): each collarbone's elevation as the pose has it before any reach, less
    // tuning.clav_drop_max - the shouldered pose and the girdle below turn it forward and up, never further down than that
    float clav_floor[2] = { girdle::kNoFloor, girdle::kNoFloor };
    for (int s = 0; s < 2; ++s) {
        const int c = rig[s == 0 ? Role::LeftShoulder : Role::RightShoulder], u = rig[s == 0 ? Role::LeftArm : Role::RightArm];
        dbg_.clav_e0[s] = 0.0f;
        if (c < 0 || u < 0) continue;
        dbg_.clav_e0[s] = girdle::elevation(glm::vec3(model_[size_t(u)][3]) - glm::vec3(model_[size_t(c)][3]));
        if (tuning.clav_drop_max >= 0.0f) clav_floor[s] = dbg_.clav_e0[s] - tuning.clav_drop_max;
    }
    // THE BODY THIS POSE IS DRAWN ON (2026-12-10, agent "guns2"; in.body_rest). The pose is made on the canonical skeleton
    // and then put on a build's own joints (player_body.cpp body_push_pose): its shoulder joints stand elsewhere, its arms
    // and palms have other lengths. Everything below that asks "can the arm reach this" or "where does the forearm come
    // from" asks it of THAT body: own_pos (a joint as body_push_pose will place it), own_arm (upper arm, forearm) and
    // own_palm (its palm against the canonical one). Empty: the canonical skeleton's own.
    const SkeletonDef& skd = rt.skeleton();
    const std::span<const glm::vec3> own = in.body_rest.size() >= model_.size() ? in.body_rest : std::span<const glm::vec3>();
    auto own_pos = [&](int j) {
        if (own.empty() || j < 0) return glm::vec3(model_[size_t(std::max(j, 0))][3]);
        int chain[40]; int n = 0;
        for (int x = j; x >= 0 && n < 40; x = skd.parents[size_t(x)]) chain[n++] = x;
        glm::vec3 pb(0.0f);
        for (int i = n - 1; i >= 0; --i) {
            const size_t c = size_t(chain[i]);
            const int p = skd.parents[c];
            const glm::vec3 pc(model_[c][3]);
            if (p < 0) { pb = pc + glm::mat3(model_[c]) * (own[c] - skd.rest_pos[c]); continue; }
            const glm::mat3 Rp(model_[size_t(p)]);
            pb += Rp * (own[c] - own[size_t(p)]) + (pc - glm::vec3(model_[size_t(p)][3]) - Rp * (skd.rest_pos[c] - skd.rest_pos[size_t(p)]));
        }
        return pb;
    };
    float own_l1[2], own_l2[2], own_palm[2];
    for (int s = 0; s < 2; ++s) {
        const int ua = rig[s == 0 ? Role::LeftArm : Role::RightArm], fa = rig[s == 0 ? Role::LeftForeArm : Role::RightForeArm], hd = rig[s == 0 ? Role::LeftHand : Role::RightHand];
        const std::span<const glm::vec3> g = own.empty() ? std::span<const glm::vec3>(skd.rest_pos) : own;
        own_l1[s] = ua >= 0 && fa >= 0 ? glm::distance(g[size_t(ua)], g[size_t(fa)]) : 0.28f;
        own_l2[s] = fa >= 0 && hd >= 0 ? glm::distance(g[size_t(fa)], g[size_t(hd)]) : 0.26f;
        const int k = set_.hand[s].finger[1][0];
        own_palm[s] = 1.0f;
        if (!own.empty() && k >= 0 && hd >= 0) {
            const float c = glm::distance(skd.rest_pos[size_t(k)], skd.rest_pos[size_t(hd)]);
            if (c > 1e-4f) own_palm[s] = std::clamp(glm::distance(own[size_t(k)], own[size_t(hd)]) / c, 0.7f, 1.5f);
        }
    }
    // (the wrist that puts a hand's palm centre on `grip`: 0.8 of this body's palm back along the hand, 2.8 cm out of the palm)
    auto wrist_at = [&](int s, glm::vec3 grip, glm::vec3 a1, glm::vec3 n1) { return grip - a1 * (set_.hand[s].palm * own_palm[s] * 0.80f) - n1 * 0.028f; };
    // (a two-bone arm's elbow: shoulder, wrist, the two lengths, bent toward `pole`)
    auto elbow_of = [](glm::vec3 s, glm::vec3 w, float l1, float l2, glm::vec3 pole) {
        glm::vec3 d = w - s;
        float dist = glm::length(d);
        if (dist < 1e-4f) return s;
        const glm::vec3 u = d / dist;
        dist = std::clamp(dist, std::abs(l1 - l2) + 0.01f, (l1 + l2) * 0.998f);
        const float ca = std::clamp((l1 * l1 + dist * dist - l2 * l2) / (2.0f * l1 * dist), -1.0f, 1.0f);
        glm::vec3 pp = pole - u * glm::dot(pole, u);
        if (glm::dot(pp, pp) < 1e-8f) return s + u * (l1 * ca);
        return s + u * (l1 * ca) + glm::normalize(pp) * (l1 * std::sqrt(std::max(0.0f, 1.0f - ca * ca)));
    };
    // THE RIFLE'S TWO HANDS ON IT (weapon frame -> model by Wm): the grip point, the hand's long axis and the palm's normal.
    // The grip leaves a hand some freedom and the wrist uses it (2026-12-10, agent "guns2"; the owner: "The wrist for the
    // machine gun is still wrong. Too much bent"): `along` is where the forearm comes from (elbow -> wrist, model space; zero:
    // the nominal hand).
    //   the support hand may go ROUND the fore-end (the palm stays on its surface, facing its axis; up to l_roll from the
    //   nominal place under it) and point more or less ALONG it (between l_along_min and l_along_max from the bore toward
    //   the muzzle) - so its long axis is the forearm's as nearly as a hand round a fore-end can be;
    //   the trigger hand turns on the pistol grip about its palm's normal, at most r_follow.
    struct RifleHand { glm::vec3 grip, a1, n1; };
    float l_roll_now = 0.0f;      // (the support hand's place round the fore-end, radians about the bore from l_palm's - chosen below)
    bool  l_roll_set = false;
    auto rifle_hand = [&](int s, const glm::mat4& Wm, glm::vec3 along, float k) {
        const glm::mat3 R(Wm);
        auto pt = [&](glm::vec3 v) { return glm::vec3(Wm * glm::vec4(v, 1.0f)); };
        RifleHand h;
        if (s == 1) {
            h.grip = pt(weapon.grip_r);
            h.a1 = glm::normalize(R * weapon.r_fingers);
            h.n1 = glm::normalize(R * weapon.r_palm);
            h.n1 = glm::normalize(h.n1 - h.a1 * glm::dot(h.n1, h.a1));
            glm::vec3 t = along - h.n1 * glm::dot(along, h.n1);
            if (k > 1e-3f && weapon.r_follow > 0.0f && glm::dot(t, t) > 1e-6f) {
                t = glm::normalize(t);
                const float ang = std::atan2(glm::dot(glm::cross(h.a1, t), h.n1), glm::dot(h.a1, t));
                h.a1 = glm::angleAxis(std::clamp(ang, -weapon.r_follow, weapon.r_follow) * k, h.n1) * h.a1;
            }
            return h;
        }
        const glm::vec3 zb = glm::normalize(R * glm::vec3(0.0f, 0.0f, 1.0f));          // (the bore, toward the butt)
        glm::vec3 n = glm::normalize(R * weapon.l_palm);
        n = glm::normalize(n - zb * glm::dot(n, zb));                                  // (radial: from the palm to the axis)
        glm::vec3 a = glm::normalize(R * weapon.l_fingers);
        a = glm::normalize(a - n * glm::dot(a, n));
        if (l_roll_set) { const glm::quat q = glm::angleAxis(l_roll_now, zb); n = q * n; a = q * a; }
        if (k > 1e-3f && weapon.l_follow > 0.0f && glm::dot(along, along) > 1e-6f) {
            // round the fore-end: where the choice below put it (an arm a person has); without one, the palm's normal square
            // to the forearm as far as l_roll allows
            glm::vec3 want = glm::cross(zb, along);
            if (!l_roll_set && glm::dot(want, want) > 1e-4f) {
                want = glm::normalize(want);
                if (glm::dot(want, n) < 0.0f) want = -want;
                const float ang = std::atan2(glm::dot(glm::cross(n, want), zb), glm::dot(n, want));
                const glm::quat q = glm::angleAxis(std::clamp(ang, -weapon.l_roll, weapon.l_roll) * k * weapon.l_follow, zb);
                n = q * n; a = q * a;
            }
            // along it: the hand's axis toward the forearm's line in the palm's plane, between the two limits from the bore
            const glm::vec3 fwd = -zb, across = glm::normalize(glm::cross(n, fwd)) * (glm::dot(glm::cross(n, fwd), a) >= 0.0f ? 1.0f : -1.0f);
            glm::vec3 t = along - n * glm::dot(along, n);
            if (glm::dot(t, t) > 1e-6f) {
                const float now = std::atan2(glm::dot(a, across), glm::dot(a, fwd));
                const float to = std::clamp(std::atan2(glm::dot(t, across), glm::dot(t, fwd)), weapon.l_along_min, weapon.l_along_max);
                const float g = glm::mix(now, to, k * weapon.l_follow);
                a = glm::normalize(fwd * std::cos(g) + across * std::sin(g));
            }
        }
        const glm::vec3 axis_pt = pt(weapon.grip_l + glm::vec3(0.0f, weapon.fore_r, 0.0f));
        h.grip = weapon.fore_r > 0.0f ? axis_pt - n * weapon.fore_r : pt(weapon.grip_l);
        h.a1 = a; h.n1 = n;
        return h;
    };
    // STOWED (in.stow; 2026-12-10, agent "guns2"): eased; the left arm as the layers below have it is kept, to be given back
    spring_to(stow_w_, stow_v_, in.stow && held_ != HeldItem::None ? 1.0f : 0.0f, tuning.stow_halflife, std::clamp(in.dt, 0.0f, 0.1f));
    stow_w_ = std::clamp(stow_w_, 0.0f, 1.0f);
    const float stow = smooth01(stow_w_);
    if (left_arm_.empty() && rig[Role::LeftShoulder] >= 0)
        for (int j = 0; j < skd.size(); ++j)
            for (int x = j; x >= 0; x = skd.parents[size_t(x)]) if (x == rig[Role::LeftShoulder]) { left_arm_.push_back(j); break; }
    thread_local std::vector<Transform> left_clip;
    if (stow > 1e-3f) { left_clip.resize(left_arm_.size()); for (size_t i = 0; i < left_arm_.size(); ++i) left_clip[i] = pose_[size_t(left_arm_[i])]; }
    // ---- the weapon's frame: the view frame (gameplay aim), moved by recoil, reload and equip ----
    const float kick = held_ == HeldItem::Rifle ? recoil_curve(recoil_t_, weapon.recoil_duration) : 0.0f;
    const float lowered = std::max(1.0f - smooth01(equip_t_), smooth01(std::clamp(in.dying, 0.0f, 1.0f)));
    const float tilt = held_ == HeldItem::Rifle ? reload_w_ * smooth01(std::min(reload_u_ / 0.12f, (1.0f - reload_u_) / 0.12f)) : 0.0f;
    // (the turn is about the right hand's grip, so the hand stays on it)
    const glm::vec3 pivot = weapon.grip_r;
    auto offset_for = [&](float k) {
        glm::mat4 o(1.0f);
        o[3] = glm::vec4(0.0f, -0.22f * lowered - 0.03f * tilt, k * weapon.recoil_stroke, 1.0f);
        const glm::quat rq = rot_x(k * weapon.recoil_pitch - 0.5f * lowered + 0.22f * tilt) * glm::angleAxis(0.45f * tilt, glm::vec3(0.0f, 0.0f, 1.0f));
        return o * glm::translate(glm::mat4(1.0f), pivot) * glm::mat4_cast(rq) * glm::translate(glm::mat4(1.0f), -pivot);
    };
    glm::mat4 off = offset_for(kick);
    // Aiming or at the ready. `ready`: how far the weapon is down from the aim; `sunk`: how far
    // its muzzle hangs (not while a shot from the hip is fresh, a reload runs or it is being drawn).
    const float ready = held_ == HeldItem::Rifle ? (1.0f - smooth01(aim_w_)) * (1.0f - lowered) : 0.0f;
    // (a shot from the hip snaps the weapon level - a quick spring, so it is a snap and not a jump)
    spring_to(level_s_, level_v_, 1.0f - smooth01(std::clamp((since_shot_ - weapon.hip_fire_hold) / 0.35f, 0.0f, 1.0f)), 0.03f, std::clamp(in.dt, 0.0f, 0.1f));
    level_s_ = std::clamp(level_s_, 0.0f, 1.0f);
    const float level = level_s_;
    const float sunk = ready * (1.0f - level) * (1.0f - reload_w_);
    auto about = [](glm::vec3 p, const glm::quat& q) {
        return glm::translate(glm::mat4(1.0f), p) * glm::mat4_cast(q) * glm::translate(glm::mat4(1.0f), -p);
    };
    const glm::vec3 kUp(0.0f, 1.0f, 0.0f), kBack(0.0f, 0.0f, 1.0f);
    // (the player's own view, aiming: to the middle of the screen)
    const float ads = in.first_person && held_ == HeldItem::Rifle ? smooth01(aim_w_) * (1.0f - lowered) * (1.0f - reload_w_) : 0.0f;
    if (ads > 1e-4f) off = glm::translate(glm::mat4(1.0f), weapon.ads_shift_fp * ads) * off;
    if (ready > 1e-4f) {
        if (in.first_person) {
            off = glm::translate(glm::mat4(1.0f), weapon.ready_shift_fp * ready) * off *
                  about(weapon.grip_r, glm::angleAxis(weapon.ready_yaw_fp * sunk, kUp) * rot_x(weapon.ready_pitch_fp * sunk) *
                                       glm::angleAxis(weapon.ready_roll_fp * ready, kBack));
        } else {
            // (2026-12-04, "the gun sticks inside the body": a rifle that hangs at the ready takes half of a look up
            //  or down, between 52 degrees down and 14 up - it followed all of it, and with a look down stood on
            //  its muzzle inside the belly; crouched it hangs less, clear of the thighs)
            const float hang = std::clamp(0.5f * in.aim_pitch + weapon.ready_pitch * (1.0f - 0.8f * std::clamp(in.crouch, 0.0f, 1.0f)), -0.9f, 0.25f) - in.aim_pitch;
            off = off * about(weapon.butt, glm::angleAxis(weapon.ready_yaw * sunk, kUp) * rot_x(hang * sunk));
        }
    }
    dbg_.recoil = kick;
    dbg_.reload = reload_t_ >= 0.0f ? reload_u_ : 0.0f;
    dbg_.equip = lowered;

    // (carried low: across the body whatever the head does - the view's pitch is not followed)
    const float carry = held_ == HeldItem::Rifle && !in.first_person ? smooth01(carry_w_) * (1.0f - lowered) : 0.0f;
    if (carry > 1e-4f)
        off = off * about(weapon.butt, glm::angleAxis(weapon.carry_yaw * carry, kUp) * rot_x(weapon.carry_pitch * carry) *
                                       glm::angleAxis(weapon.carry_roll * carry, kBack));
    // (level whatever the view's pitch: the view frame is the one the weapon is drawn in, so the pitch is taken out here)
    if (carry > 1e-4f) off = glm::mat4_cast(rot_x(-in.aim_pitch * carry)) * off;
    // (the player's own weapon moves with his body: lag, bob, sprint, landing - fp_weapon_motion)
    // (stowed, the player's own view: down out of the picture, the muzzle dropped - the hands go with it)
    if (in.first_person && stow > 1e-3f && held_ != HeldItem::Torch)
        off = glm::translate(glm::mat4(1.0f), glm::vec3(0.02f, -0.42f, 0.06f) * stow) * off * about(weapon.grip_r, rot_x(-0.95f * stow));
    if (in.first_person && tuning.fp_motion > 0.0f) off = fp_weapon_motion(in) * off;
    // The view frame in model space: the aim's pitch, and its yaw from the hips (in.aim_yaw; the
    // caller's view frame is facing_yaw + aim_yaw, so what it draws at view * weapon_offset agrees).
    const glm::mat4 V = glm::translate(glm::mat4(1.0f), in.eye_local) *
                        glm::mat4_cast(quat_yaw(-std::clamp(in.aim_yaw, -tuning.aim_yaw_max, tuning.aim_yaw_max)) * rot_x(in.aim_pitch));
    glm::mat4 W = V * off;
    const glm::mat3 ready_frame(glm::mat3_cast(quat_yaw(-std::clamp(in.aim_yaw, -tuning.aim_yaw_max, tuning.aim_yaw_max))));      // (the view's frame without its pitch)
    // Seen from outside, a rifle is held into the shoulder. The frame above is the one the
    // player sees his own weapon in: beside and below the eye, which on a body is a rifle
    // floating in front of the face at arm's length. For everybody else the weapon keeps its
    // direction (the aim) and is moved so that its butt sits in the right shoulder.
    if (!in.first_person && held_ == HeldItem::Rifle && tuning.shoulder_weapon) {
        const glm::vec3 shoulder(model_[size_t(rig[Role::RightArm])][3]);
        // (2026-12-04: the ready's shift in the body's LEVEL frame turned to the aim - in the view's frame a look
        //  down carried the butt back through the chest: 23 cm under the shoulder became 18 cm behind it)
        const glm::vec3 anchor = shoulder + glm::mat3(V) * (weapon.shoulder_offset + weapon.carry_shift * carry) + ready_frame * (weapon.ready_shift * ready * (1.0f - carry));
        // (where the butt is without the recoil: the kick still drives the weapon back from there)
        const glm::vec3 butt(V * offset_for(0.0f) * glm::vec4(weapon.butt, 1.0f));
        W[3] += glm::vec4(anchor - butt, 0.0f);
        // (2026-12-02) ... and it moves with the chest: the chest's swing of the gait (posture_steady) turns
        // it about its butt - rifle_follow of it while it hangs at the ready or is carried low; none aimed or
        // fired from the hip (on the aim, as before). It hung fixed in the view's
        // direction while the chest swung 19 - 40 degrees under it: a rifle floating, the arms absorbing all.
        if (tuning.posture_tp && tuning.rifle_follow > 0.0f && posture_init_) {
            const float f = tuning.rifle_follow * std::max(sunk, carry) * (1.0f - lowered);
            if (f > 1e-3f) {
                W = about(glm::vec3(W * glm::vec4(weapon.butt, 1.0f)), turn_share(chest_swing_, f)) * W;
            }
        }
        off = glm::inverse(V) * W;
    }
    // The tablet likewise: seen from outside it is held in front of the chest, not at the eye.
    if (!in.first_person && held_ == HeldItem::Tablet && tuning.shoulder_weapon) {
        const glm::vec3 anchor = glm::vec3(model_[size_t(rig[Role::Neck])][3]) + weapon.tablet_chest;
        W[3] += glm::vec4(anchor - glm::vec3(W * glm::vec4(weapon.tablet_centre, 1.0f)), 0.0f);
        off = glm::inverse(V) * W;
    }
    // ON THE AIM POINT: the rifle turned about its butt until its bore (through the muzzle, along
    // the weapon frame's -z) passes through in.aim_point - three fixed-point steps (the muzzle moves
    // as the rifle turns; at 2 m and beyond the third step is below a hundredth of a degree). As
    // much as the rifle is up: not while it hangs at the ready, is carried low, drawn or reloaded.
    // (2026-12-10, the owner: "the machine gun is also not pointed to where we shoot to") IN THE PLAYER'S OWN VIEW too: the
    // weapon was drawn parallel to the view, 20 - 25 cm right of and below the eye, so its bore passed the point the shot
    // goes to (the view ray's first hit) by that much at every distance - the tracer leaving the muzzle at an angle to the
    // barrel. Now the bore converges on that point (the caller keeps it 4 m out at least: a wall at the nose turns the gun
    // by 3.5 degrees at most). Not while aiming down the sight: there the sight is on the crosshair, as it was.
    glm::mat4 corr(1.0f);
    if (in.has_aim_point && held_ == HeldItem::Rifle) {
        const float w = in.first_person ? (1.0f - lowered) * (1.0f - reload_w_) * (1.0f - ads)
                                        : (in.aim_point_always ? 1.0f : 1.0f - sunk) * (1.0f - lowered) * (1.0f - reload_w_) * (1.0f - carry);
        const glm::vec3 pivot_m(W * glm::vec4(weapon.butt, 1.0f));
        glm::quat C(1.0f, 0.0f, 0.0f, 0.0f);
        bool ok = w > 1e-3f;
        for (int it = 0; it < 3 && ok; ++it) {
            const glm::mat4 Wc = about(pivot_m, C) * W;
            const glm::vec3 m(Wc * glm::vec4(weapon.muzzle, 1.0f));
            const glm::vec3 d = glm::normalize(glm::mat3(Wc) * glm::vec3(0.0f, 0.0f, -1.0f));
            const glm::vec3 to = in.aim_point - m;
            if (glm::dot(to, d) < 0.5f) { ok = false; break; }
            C = glm::normalize(quat_from_to(d, glm::normalize(to)) * C);
        }
        if (ok) {
            // (never more than 20 degrees: a point that far off the aim is not what the aim is on)
            const float ang = 2.0f * std::acos(std::clamp(std::abs(C.w), 0.0f, 1.0f));
            if (ang < 0.35f) {
                corr = about(pivot_m, glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), C, w));
                W = corr * W;
                off = glm::inverse(V) * W;
            }
        }
    }
    // THE SHOULDERED POSE (in.sight_aim and aiming, seen from outside) - a modern upright stance,
    // the rifle brought UP to the eye, not the head down to the rifle. A small chain:
    //   a  the chest square to the target, the upper body leaning forward a little (about 8 degrees);
    //   b  the head nearly upright: down about 9 degrees and a touch toward the stock;
    //   c  the rifle: its rear sight eye_relief in front of the right eye, its line of sight
    //      (along -z through weapon.sight) from the eye through the aim point;
    //   d  the shoulder comes up to the butt: the collarbone turns (up to 0.9 rad) to bring the
    //      shoulder's pocket (weapon.shoulder_pocket) under it - the KICKED butt, so the shoulder
    //      takes the recoil while the head stays still;
    //   e  what the shoulder cannot reach, the rifle slides toward the pocket (at most 5 cm, the eye
    //      relief gives);
    //   f  the arms fitted to the rifle (below): the right elbow down and out, the support elbow down.
    // A critically damped spring blends it with the hip pose (sight_halflife): no pop either way.
    glm::mat4 W_sight0(1.0f);
    float sw = 0.0f;
    auto blend_frames = [](const glm::mat4& a, const glm::mat4& b, float k) {     // (rigid frames: turn and place)
        const glm::quat q = glm::slerp(glm::quat_cast(glm::mat3(a)), glm::quat_cast(glm::mat3(b)), k);
        glm::mat4 m = glm::mat4_cast(q);
        m[3] = glm::vec4(glm::mix(glm::vec3(a[3]), glm::vec3(b[3]), k), 1.0f);
        return m;
    };
    {
        const float dts = std::clamp(in.dt, 0.0f, 0.1f);
        const bool can = in.sight_aim && !in.first_person && held_ == HeldItem::Rifle && !in.stow;
        spring_to(sight_w_, sight_w_v_, can && in.aiming ? 1.0f : 0.0f, tuning.sight_halflife, dts);
        sight_w_ = std::clamp(sight_w_, 0.0f, 1.0f);
        if (!can) { sight_w_ = 0.0f; sight_w_v_ = 0.0f; }
        sw = smooth01(sight_w_) * (1.0f - lowered) * (1.0f - reload_w_) * (1.0f - carry);
        eye_sight_ = butt_shoulder_ = eye_line_ = butt_joint_ = eye_side_ = eye_up_ = 0.0f;
        if (sw > 1e-3f) {
            const int ej = set_.face.eye[1], shj = rig[Role::RightArm], neck = rig[Role::Neck], head = rig[Role::Head];
            auto eye_now = [&]() {
                return ej >= 0 ? glm::vec3(model_[size_t(ej)][3])
                               : glm::vec3(model_[size_t(head)][3]) + glm::mat3(V) * glm::vec3(0.03f, 0.07f, -0.08f);
            };
            const glm::vec3 axr = glm::normalize(glm::mat3(V) * glm::vec3(1.0f, 0.0f, 0.0f)), axf = glm::normalize(glm::mat3(V) * glm::vec3(0.0f, 0.0f, -1.0f));
            // a: square chest (no turn toward the gun), the upper body a little forward
            const float stock = std::clamp(weapon.stock, 0.0f, 1.0f);      // (0: a pistol - no butt in the shoulder)
            rotate_in_model(rig[Role::Spine1], glm::angleAxis(-0.07f * sw * (0.5f + 0.5f * stock), axr));
            rotate_in_model(rig[Role::Spine2], glm::angleAxis(-0.07f * sw * (0.5f + 0.5f * stock), axr));
            rt.local_to_model(*ctx_, pose_, model_, rig[Role::Spine1]);
            // b: the head nearly upright - down a little, a touch toward the stock
            if (neck >= 0) rotate_in_model(neck, glm::angleAxis(-0.03f * sw, axr));
            if (head >= 0) rotate_in_model(head, glm::angleAxis(0.12f * sw * stock, axf) * glm::angleAxis(-0.06f * sw, axr));      // (a cant of about 7 degrees over to the stock, a little down)
            if (neck >= 0) rt.local_to_model(*ctx_, pose_, model_, neck);
            // the aim point (other players' copies: 60 m along their aim)
            const glm::vec3 eye0 = eye_now();
            const glm::vec3 T = in.has_aim_point && glm::length(in.aim_point - eye0) > 1.0f ? in.aim_point
                                                                                           : eye0 + glm::mat3(V) * glm::vec3(0.0f, 0.0f, -60.0f);
            // c: the rifle up to the eye: the rear sight eye_relief in front of it, the line of sight through T
            const glm::vec3 d = glm::normalize(T - eye0);
            glm::vec3 r = glm::cross(d, glm::vec3(0.0f, 1.0f, 0.0f));
            r = glm::length(r) > 1e-4f ? glm::normalize(r) : glm::vec3(1.0f, 0.0f, 0.0f);
            const glm::vec3 u = glm::cross(r, d);
            glm::mat4 A(glm::vec4(r, 0.0f), glm::vec4(u, 0.0f), glm::vec4(-d, 0.0f), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
            A[3] = glm::vec4(eye0 + d * weapon.eye_relief - glm::mat3(A) * weapon.sight, 1.0f);
            const glm::vec3 shoulder(model_[size_t(shj)][3]);
            glm::vec3 shoulder_now = shoulder;
            // d: the shoulder up to the (kicked) butt
            const glm::vec3 butt_k(A * offset_for(kick) * glm::vec4(weapon.butt, 1.0f));
            const int clav = rig[Role::RightShoulder];
            if (clav >= 0 && stock > 1e-3f) {
                const glm::vec3 want_joint = butt_k - glm::mat3(A) * weapon.shoulder_pocket;
                const glm::vec3 pc(model_[size_t(clav)][3]), a = shoulder - pc, b = want_joint - pc;
                if (glm::dot(a, a) > 1e-6f && glm::dot(b, b) > 1e-6f) {
                    const glm::quat q = quat_from_to(glm::normalize(a), glm::normalize(b));
                    const float ang = 2.0f * std::acos(std::clamp(std::abs(q.w), 0.0f, 1.0f));
                    // (up and forward to the butt, never down more than girdle::kMaxDrop: anim/shoulder_girdle.h)
                    rotate_in_model(clav, glm::normalize(glm::quat_cast(girdle::turn(a, b, std::min(ang, 0.9f) * sw * stock, clav_floor[1]))));
                    rt.local_to_model(*ctx_, pose_, model_, clav);
                }
                shoulder_now = glm::vec3(model_[size_t(shj)][3]);
            }
            // e: what the raised shoulder does not reach, the rifle goes to: the butt seated in the
            //    pocket (at most 7 cm of slide) ...
            {
                glm::vec3 gap = (shoulder_now + glm::mat3(A) * weapon.shoulder_pocket) - butt_k;
                const float gl = glm::length(gap);
                if (gl > 0.07f) gap *= 0.07f / gl;
                A[3] += glm::vec4(gap * sw, 0.0f);
            }
            // f: ... and the eye onto the line of sight: neck and head turned a little (at most 0.10 and
            //    0.14 rad) to bring the right eye eye_relief behind the rear sight
            {
                const glm::vec3 s_now(A * glm::vec4(weapon.sight, 1.0f));
                const glm::vec3 want_eye = s_now - d * weapon.eye_relief;
                auto turn_to = [&](int j, float limit) {
                    if (j < 0) return;
                    const glm::vec3 pj(model_[size_t(j)][3]), e = eye_now();
                    const glm::vec3 a = e - pj, b = want_eye - pj;
                    if (glm::dot(a, a) < 1e-6f || glm::dot(b, b) < 1e-6f) return;
                    const glm::quat q = quat_from_to(glm::normalize(a), glm::normalize(b));
                    const float ang = 2.0f * std::acos(std::clamp(std::abs(q.w), 0.0f, 1.0f));
                    rotate_in_model(j, glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), q, std::min(1.0f, ang > 1e-5f ? limit / ang : 1.0f) * sw));
                    rt.local_to_model(*ctx_, pose_, model_, j);
                };
                turn_to(head, 0.16f);          // (the head alone: the neck would add pitch)
            }
            // g: what is left of the eye's offset from the line of sight, by its direction in the
            //    rifle's frame: SIDEWAYS a roll at the base of the neck about the line (at most 0.13 rad,
            //    the head leaned over to the stock - no pitch); UP / DOWN the rifle itself (its butt with
            //    it, at most 2 cm of give in the pocket).
            {
                const glm::vec3 rr = glm::normalize(glm::mat3(A) * glm::vec3(1.0f, 0.0f, 0.0f)), uu = glm::normalize(glm::mat3(A) * glm::vec3(0.0f, 1.0f, 0.0f));
                auto eye_off = [&]() {
                    const glm::vec3 sp(A * glm::vec4(weapon.sight, 1.0f));
                    glm::vec3 v = eye_now() - sp;
                    return v - d * glm::dot(v, d);
                };
                if (neck >= 0) {
                    const float lat = glm::dot(eye_off(), rr);
                    const float h = std::max(glm::length(eye_now() - glm::vec3(model_[size_t(neck)][3])), 0.05f);
                    const float ang = std::clamp(lat / h, -0.13f, 0.13f) * sw;
                    rotate_in_model(neck, glm::angleAxis(ang, d));
                    rt.local_to_model(*ctx_, pose_, model_, neck);
                    if (std::abs(glm::dot(eye_off(), rr)) > std::abs(lat)) {            // (the other way round)
                        rotate_in_model(neck, glm::angleAxis(-2.0f * ang, d));
                        rt.local_to_model(*ctx_, pose_, model_, neck);
                    }
                }
                const float up = std::clamp(glm::dot(eye_off(), uu), -0.02f, 0.02f);
                A[3] += glm::vec4(uu * (up * sw), 0.0f);
            }
            line_pitch_ = std::asin(std::clamp(d.y, -1.0f, 1.0f));
            if (head >= 0) {         // (where the head looks: its rotation from the rest pose, applied to the model's forward)
                if (!rest_head_ok_) {
                    std::vector<Transform> rp(pose_.size());
                    std::vector<glm::mat4> rm(model_.size());
                    rt.rest_pose(rp);
                    rt.local_to_model(*ctx_, rp, rm);
                    rest_head_q_ = glm::quat_cast(glm::mat3(rm[size_t(head)]));
                    rest_head_ok_ = true;
                }
                const glm::quat rel = glm::quat_cast(glm::mat3(model_[size_t(head)])) * glm::inverse(rest_head_q_);
                const glm::vec3 hf = glm::normalize(rel * glm::vec3(0.0f, 0.0f, -1.0f));
                head_pitch_ = std::asin(std::clamp(hf.y, -1.0f, 1.0f));
            }
            W = blend_frames(W, A * offset_for(kick), sw);
            off = glm::inverse(V) * W;
            W_sight0 = A * offset_for(0.0f);             // (no recoil: where a shot leaves)
            const glm::vec3 e = eye_now(), sw_pt(W * glm::vec4(weapon.sight, 1.0f)), dl = glm::normalize(glm::mat3(W) * glm::vec3(0.0f, 0.0f, -1.0f));
            eye_sight_ = glm::distance(e, sw_pt);
            eye_line_ = glm::length((e - sw_pt) - dl * glm::dot(e - sw_pt, dl));
            {   // (... sideways, + to the rifle's right, and up, + above its line)
                const glm::vec3 off = (e - sw_pt) - dl * glm::dot(e - sw_pt, dl);
                eye_side_ = glm::dot(off, glm::normalize(glm::mat3(W) * glm::vec3(1.0f, 0.0f, 0.0f)));
                eye_up_ = glm::dot(off, glm::normalize(glm::mat3(W) * glm::vec3(0.0f, 1.0f, 0.0f)));
            }
            // (the pocket of the shoulder where it is now - the collarbone may have raised it)
            butt_shoulder_ = glm::distance(glm::vec3(W * glm::vec4(weapon.butt, 1.0f)), shoulder_now + glm::mat3(A) * weapon.shoulder_pocket);
            butt_joint_ = glm::distance(glm::vec3(W * glm::vec4(weapon.butt, 1.0f)), shoulder_now);
        }
    }
    // THE GUN COMES TO THE ARMS (2026-12-10, agent "guns2"; the owner's tour: every guard's rifle hung in front of the body
    // with the left hand open beside it). Seen from outside the gun's place came from the right shoulder alone (the butt's
    // anchor) - whether the arms of the body that is drawn could hold it there was nobody's question: the collarbone used to
    // be swung down to it (the shoulders sank out of the clothes: anim/shoulder_girdle.h), and since that is forbidden the
    // support hand stopped short of the fore-end. Now, by this body's own shoulder joints and arm lengths (in.body_rest):
    //   the support hand out of reach - at the ready or carried the gun TURNS about its butt toward that shoulder (the
    //   muzzle comes up and across, at most gun_turn_max), then MOVES toward it (at most gun_move_max);
    //   the trigger hand out of reach, or folded onto its own shoulder (nearer than gun_near) - the gun moves to / from it.
    // Shouldered (on the sight's line) it does neither: there the support hand slides back along the fore-end (below).
    // (the answer is EASED - gun_halflife: a shot's kick is not undone by it, the arms' swing of a walk does not wag the gun; and a
    //  gun that does not hang at the ready - ready_pitch and ready_yaw 0: it points where the view does - is moved, never turned)
    glm::vec3 gun_shift(0.0f);
    const bool gun_solve = !in.first_person && held_ == HeldItem::Rifle && tuning.hand_ik && tuning.gun_to_arms && tuning.shoulder_weapon && in.lod < 3;
    if (!gun_solve) gun_init_ = false;
    if (gun_solve) {
        const glm::mat4 W0 = W;
        const bool hangs = std::abs(weapon.ready_pitch) + std::abs(weapon.ready_yaw) > 1e-3f;
        // (only a gun that is down - at the ready, carried: aimed, its butt is in the shoulder and stays there; not while it is drawn or put away)
        const float free = (1.0f - sw) * (1.0f - reload_w_) * (1.0f - lowered) * std::max(ready, carry), turn_w = free * std::max(hangs ? sunk : 0.0f, carry);
        const int ual = rig[Role::LeftArm], uar = rig[Role::RightArm];
        for (int it = 0; it < 3 && free > 1e-3f && ual >= 0 && uar >= 0; ++it) {
            {   // the support hand
                const RifleHand h = rifle_hand(0, W, glm::vec3(0.0f), 0.0f);
                // (the hand may slide gun_slide back along the fore-end and the shoulder comes forward a little - both happen below;
                //  only what is short beyond those is the gun's to make up)
                const glm::vec3 back = glm::normalize(glm::mat3(W) * glm::vec3(0.0f, 0.0f, 1.0f));
                const glm::vec3 wr = wrist_at(0, h.grip, h.a1, h.n1) + back * tuning.gun_slide, S = own_pos(ual), B(W * glm::vec4(weapon.butt, 1.0f));
                const float L = (own_l1[0] + own_l2[0]) * tuning.gun_arm_reach + tuning.gun_girdle;
                if (glm::distance(wr, S) > L) {
                    const glm::vec3 p = wr - B, s = S - B;
                    const float r = glm::length(p), d = glm::length(s);
                    if (turn_w > 1e-3f && r > 0.05f && d > 0.05f) {
                        const float c = std::clamp((r * r + d * d - L * L) / (2.0f * r * d), -1.0f, 1.0f);
                        const float th = std::acos(std::clamp(glm::dot(p, s) / (r * d), -1.0f, 1.0f)), need = th - std::acos(c);
                        const glm::vec3 ax = glm::cross(p, s);
                        if (need > 1e-4f && glm::dot(ax, ax) > 1e-10f)
                            W = about(B, glm::angleAxis(std::min(need, tuning.gun_turn_max) * turn_w, glm::normalize(ax))) * W;
                    }
                    const RifleHand h2 = rifle_hand(0, W, glm::vec3(0.0f), 0.0f);
                    const glm::vec3 w2 = wrist_at(0, h2.grip, h2.a1, h2.n1) + glm::normalize(glm::mat3(W) * glm::vec3(0.0f, 0.0f, 1.0f)) * tuning.gun_slide;
                    const float ex = glm::distance(w2, S) - L;
                    if (ex > 0.0f) W[3] -= glm::vec4(glm::normalize(w2 - S) * (std::min(ex, tuning.gun_move_max) * free), 0.0f);
                }
            }
            {   // the trigger hand
                const RifleHand h = rifle_hand(1, W, glm::vec3(0.0f), 0.0f);
                const glm::vec3 wr = wrist_at(1, h.grip, h.a1, h.n1), S = own_pos(uar);
                const float L = (own_l1[1] + own_l2[1]) * tuning.gun_arm_reach, dist = glm::distance(wr, S);
                if (dist > L) W[3] -= glm::vec4((wr - S) / dist * (std::min(dist - L, tuning.gun_move_max) * free), 0.0f);
                else if (dist < tuning.gun_near && dist > 1e-3f) {
                    // (away from the shoulder, level and forward: never up into the face or down)
                    glm::vec3 out = glm::mat3(V) * glm::vec3(0.0f, 0.0f, -1.0f);
                    out.y = 0.0f;
                    if (glm::dot(out, out) > 1e-6f) W[3] += glm::vec4(glm::normalize(out) * (std::min(tuning.gun_near - dist, tuning.gun_move_max) * free), 0.0f);
                }
            }
        }
        {
            const glm::vec3 B0(W0 * glm::vec4(weapon.butt, 1.0f));
            const glm::vec3 mov = glm::vec3(W * glm::vec4(weapon.butt, 1.0f)) - B0;
            const glm::vec3 rot = quat_to_scaled_axis(glm::normalize(glm::quat_cast(glm::mat3(W) * glm::transpose(glm::mat3(W0)))));
            if (!gun_init_ || in.teleported) { gun_mov_s_ = mov; gun_rot_s_ = rot; gun_mov_v_ = gun_rot_v_ = glm::vec3(0.0f); gun_init_ = true; }
            const float dts = std::clamp(in.dt, 0.0f, 0.1f);
            if (kick < 1e-3f) {          // (a shot's kick is the gun's own: the answer waits for it to be over)
                spring_to(gun_mov_s_, gun_mov_v_, mov, tuning.gun_halflife, dts);
                spring_to(gun_rot_s_, gun_rot_v_, rot, tuning.gun_halflife, dts);
            }
            const float ra = glm::length(gun_rot_s_);
            const glm::quat q = ra > 1e-6f ? glm::angleAxis(ra, gun_rot_s_ / ra) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
            W = glm::translate(glm::mat4(1.0f), gun_mov_s_) * about(B0, q) * W0;
            gun_shift = gun_mov_s_;
        }
        off = glm::inverse(V) * W;
    }
    // STOWED, seen from outside (2026-12-10, agent "guns2"; the owner's tour: in a talk the player held his gun level at the
    // bartender): the rifle hangs at the right side in the trigger hand - the arm nearly straight down from this body's own
    // shoulder, the hand's line along the forearm, the muzzle to the ground just in front of the foot, the gun's top forward.
    // The support arm is given back to the clip below.
    if (!in.first_person && stow > 1e-3f && held_ == HeldItem::Rifle && rig[Role::RightArm] >= 0) {
        const glm::quat q = quat_yaw(-0.10f) * rot_x(-1.62f);
        glm::mat4 A = glm::mat4_cast(q);
        const glm::vec3 a1 = glm::normalize(q * weapon.r_fingers);
        glm::vec3 n1 = glm::normalize(q * weapon.r_palm);
        n1 = glm::normalize(n1 - a1 * glm::dot(n1, a1));
        const glm::vec3 wrist = own_pos(rig[Role::RightArm]) + glm::vec3(0.055f, -(own_l1[1] + own_l2[1]) * 0.95f, -0.035f);
        const glm::vec3 grip = wrist + a1 * (set_.hand[1].palm * own_palm[1] * 0.80f) + n1 * 0.028f;
        A[3] = glm::vec4(grip - q * weapon.grip_r, 1.0f);
        W = blend_frames(W, A, stow);
        off = glm::inverse(V) * W;
    }
    weapon_offset_ = off;
    // Where a shot leaves from: this stance, level, before the recoil. (A weapon at the ready is
    // level by the time the shot shows: the shot itself brings it up.)
    {
        glm::mat4 f = offset_for(0.0f);
        if (ads > 1e-4f) f = glm::translate(glm::mat4(1.0f), weapon.ads_shift_fp * ads) * f;
        if (ready > 1e-4f && in.first_person)
            f = glm::translate(glm::mat4(1.0f), weapon.ready_shift_fp * ready) * f * about(weapon.grip_r, glm::angleAxis(weapon.ready_roll_fp * ready, kBack));
        glm::mat4 Wf = V * f;
        if (!in.first_person && held_ == HeldItem::Rifle && tuning.shoulder_weapon) {
            const glm::vec3 shoulder(model_[size_t(rig[Role::RightArm])][3]);
            const glm::vec3 anchor = shoulder + glm::mat3(V) * weapon.shoulder_offset + ready_frame * (weapon.ready_shift * ready);
            Wf[3] += glm::vec4(anchor - glm::vec3(V * offset_for(0.0f) * glm::vec4(weapon.butt, 1.0f)), 0.0f);
        }
        Wf[3] += glm::vec4(gun_shift, 0.0f);      // (where the arms hold it: THE GUN COMES TO THE ARMS)
        Wf = corr * Wf;                     // (on the aim point too)
        if (sw > 1e-3f) Wf = blend_frames(Wf, W_sight0, sw);      // (and through the sight)
        weapon_fire_offset_ = glm::inverse(V) * Wf;
    }
    mag_visible_ = false;
    const glm::mat3 Wr(W), Vr(V);
    weapon_frame_ = W;
    auto wpt =[&](glm::vec3 v) { return glm::vec3(W * glm::vec4(v, 1.0f)); };
    muzzle_pos_ = wpt(weapon.muzzle);
    muzzle_dir_ = glm::normalize(Wr * glm::vec3(0.0f, 0.0f, -1.0f));
    if (!tuning.hand_ik || in.lod >= 3) return;

    for (int side = 0; side < 2; ++side) {
        const AnimationSet::Hand& H = set_.hand[side];
        const int sh = rig[side == 0 ? Role::LeftShoulder : Role::RightShoulder], ua = rig[side == 0 ? Role::LeftArm : Role::RightArm],
                  fa = rig[side == 0 ? Role::LeftForeArm : Role::RightForeArm], hd = rig[side == 0 ? Role::LeftHand : Role::RightHand];
        if (!H.ok) continue;
        const float sx = side == 0 ? -1.0f : 1.0f;
        glm::vec3 grip(0.0f), a1(0.0f, 0.0f, -1.0f), n1(0.0f, -1.0f, 0.0f);
        glm::vec3 pole(sx * 0.9f, -1.0f, 0.5f);
        // (shouldered: the right elbow down and out - about 40 degrees - the support elbow down, not winged)
        if (sw > 1e-3f && held_ == HeldItem::Rifle) pole = glm::mix(pole, side == 1 ? glm::vec3(0.8f, -0.75f, 0.3f) : glm::vec3(-0.45f, -1.0f, 0.25f), sw);
        float curl[3] = { 0.9f, 1.15f, 0.8f };
        float index_curl = 1.0f;
        bool free_arm = false, grip_thumb = false, flat_hand = false;
        glm::quat hand_q(1.0f, 0.0f, 0.0f, 0.0f);
        glm::vec3 hand_p(0.0f);
        const HandPose* hp = nullptr;                          // (the fingers one by one, where what is held has a pose for them)
        if (held_ == HeldItem::Torch && side == 1) {
            // Fist round the torch body, thumb forward along it.
            const glm::vec3 f = glm::normalize(in.torch_fwd), r = glm::normalize(in.torch_right), u = glm::cross(r, f);
            grip = in.torch_pos - f * 0.030f + r * 0.012f;
            pole = glm::vec3(0.30f, -1.0f, 0.85f);
            a1 = glm::normalize(f * 0.80f - u * 0.60f);
            n1 = -r;
            curl[0] = 1.15f; curl[1] = 1.35f; curl[2] = 0.9f;
        } else if (held_ == HeldItem::Rifle && side == 1) {
            // Right hand on the pistol grip, index finger on the trigger.
            const RifleHand h0 = rifle_hand(1, W, glm::vec3(0.0f), 0.0f);
            grip = h0.grip; a1 = h0.a1; n1 = h0.n1;
            index_curl = 0.45f;
            hp = &weapon.pose_r;
        } else if (held_ == HeldItem::Rifle && side == 0) {
            // Left hand round the fore-end; during a reload it goes to the magazine and back.
            // (the palm's centre on the fore-end's surface, facing its axis: grip_l is the middle of its underside)
            const glm::vec3 lp = glm::normalize(weapon.l_palm);
            const glm::vec3 on_gun = weapon.fore_r > 0.0f ? weapon.grip_l + glm::vec3(0.0f, weapon.fore_r, 0.0f) - lp * weapon.fore_r : weapon.grip_l;
            const RifleHand h0 = rifle_hand(0, W, glm::vec3(0.0f), 0.0f);
            grip = h0.grip;
            if (reload_w_ > 1e-3f) {
                const glm::vec3 a = on_gun, m = weapon.reload_hand, d = m + glm::vec3(0.0f, -0.12f, 0.02f);
                const float u = reload_u_;
                glm::vec3 path;
                if (u < 0.25f) path = glm::mix(a, m, smooth01(u / 0.25f));
                else if (u < 0.45f) path = glm::mix(m, d, smooth01((u - 0.25f) / 0.20f));
                else if (u < 0.75f) path = glm::mix(d, m, smooth01((u - 0.45f) / 0.30f));
                else path = glm::mix(m, a, smooth01((u - 0.75f) / 0.25f));
                grip = glm::mix(grip, wpt(path), reload_w_);
                // (the magazine: out with the hand on its way down, a fresh one back up with it)
                mag_visible_ = reload_w_ > 0.5f && u >= 0.25f && u <= 0.75f;
                mag_pos_ = path;
            }
            a1 = h0.a1;
            n1 = h0.n1;
            curl[0] = 1.05f; curl[1] = 1.30f; curl[2] = 0.85f;
            grip_thumb = true;
            hp = &weapon.pose_l;
        } else if (held_ == HeldItem::Tablet && side == 1) {
            // The tablet lies on the right hand.
            // (2026-12-10, guns2: the fingers lie flat under it - curled 14 - 17 degrees their tips came up through the screen: "loose
            //  fingertip blobs ... with no hand attached" in the player's own view; the hand a finger's thickness lower)
            grip = wpt(weapon.tablet_centre + glm::vec3(0.015f, -0.047f, 0.025f));
            a1 = glm::normalize(Vr * glm::vec3(-0.35f, 0.55f, -0.75f));
            n1 = glm::normalize(Vr * glm::vec3(-0.25f, 0.70f, 0.65f));
            if (weapon.tablet_roll != 0.0f) n1 = glm::angleAxis(weapon.tablet_roll, a1) * n1;
            curl[0] = 0.04f; curl[1] = 0.05f; curl[2] = 0.03f;
            flat_hand = true;
        } else {
            free_arm = true;                                    // swings as the capture has it
            pole_prev_ok_[side] = false;
            curl[0] = 0.35f; curl[1] = 0.45f; curl[2] = 0.3f;
        }
        if (!free_arm) {
            n1 = glm::normalize(n1 - a1 * glm::dot(n1, a1));
            glm::vec3 wrist = wrist_at(side, grip, a1, n1);
            // (the arm that has to reach it: the drawn body's own - its shoulder joint, its lengths)
            const float reach = (own_l1[side] + own_l2[side]) * 0.985f;
            // THE HAND IN LINE WITH THE FOREARM (2026-12-10, agent "guns2"): a rifle's hand takes the turn on its grip that
            // the forearm asks for (rifle_hand above) - the forearm as this body's arm will come to it, its elbow where
            // anim/arm_swivel.h puts it. Two rounds: the hand's turn moves the wrist, which moves the forearm a little.
            const bool rifle_grip = held_ == HeldItem::Rifle && (side == 1 || weapon.fore_r > 0.0f);
            const float follow_k = rifle_grip ? (side == 1 ? 1.0f : 1.0f - reload_w_) * (1.0f - lowered) : 0.0f;      // (the trigger hand stays as it is through a reload)
            const float turn_k = follow_k * (in.first_person ? weapon.fp_follow : 1.0f);      // (how far the hand turns on its grip: less in the own view, where the shoulder does it)
            const float elbow_top = side == 0 ? weapon.l_elbow_top : weapon.r_elbow_top, inline_k = side == 0 ? weapon.l_inline : weapon.r_inline;
            // (an arm a person has - anim/arm_swivel.h arm_pole: the forearm's pronation and the upper arm's twist inside their ranges)
            float fp_top_y = 1e9f;      // (the own view: the support elbow's top, model y - under the picture, set with the shoulder below)
            const int chest_j = rig[Role::Spine2];
            const glm::mat3 chest_r = chest_j >= 0 ? glm::mat3(model_[size_t(chest_j)]) : glm::mat3(1.0f);
            // (the player's own view: the shoulder joint is where the view needs it - its twist against the chest is nobody's to see)
            const glm::vec3 arm_a0 = in.first_person ? glm::vec3(0.0f) : own.empty() ? skd.rest_pos[size_t(fa)] - skd.rest_pos[size_t(ua)] : own[size_t(fa)] - own[size_t(ua)];
            // (of two places as good, the one the elbow had last frame: no flip between them from frame to frame)
            const glm::vec3 pole_hint = pole_prev_ok_[side] && held_ == HeldItem::Rifle ? pole_prev_[side] : pole;
            auto arm_pole = [&](glm::vec3 s, glm::vec3 w, glm::vec3 hand, glm::vec3 palm) {
                if (!(held_ == HeldItem::Rifle && inline_k > 0.0f)) return pole;
                const glm::vec3 p_in = swivel::arm_pole(s, w, own_l1[side], own_l2[side], hand, palm, sx, chest_r, arm_a0, pole_hint, std::min(s.y + elbow_top, fp_top_y));
                return glm::mix(pole, p_in * glm::length(pole), inline_k);
            };
            // IN THE PLAYER'S OWN VIEW THE SHOULDER GOES WHERE THE FOREARM NEEDS IT (2026-12-10, agent "guns2"). The view decides
            // where the gun is - the trigger hand's wrist 6 - 12 cm from its own shoulder joint at the ready: an arm folded
            // double, the forearm coming from anywhere but along the hand (the trigger wrist 25 - 48 degrees on the builds).
            // Nobody sees his own shoulder joint: it is moved (at most fp_shoulder_move) to where an elbow one forearm behind
            // the wrist, along the hand, is one upper arm away - then the forearm IS the hand's line and the hand keeps the
            // turn on its grip that the owner approved.
            if (in.first_person && follow_k > 1e-3f && weapon.fp_shoulder_move > 0.0f) {
                const glm::vec3 s = own_pos(ua);
                glm::vec3 e = wrist - a1 * own_l2[side];
                if (side == 0) {
                    // (the support elbow stays UNDER the picture - the owner, grip5: "Lower arm is too high" -: in the view's
                    //  frame no higher than fp_elbow_under of its distance out below the eye's line, the forearm rising to the hand)
                    const glm::mat4 Vi = glm::inverse(V);
                    glm::vec3 ev(Vi * glm::vec4(e, 1.0f));
                    const glm::vec3 wv(Vi * glm::vec4(wrist, 1.0f));
                    const float top = std::min(-weapon.fp_elbow_under * glm::mix(1.0f, weapon.fp_aim_view, ads) * std::max(-ev.z, 0.0f), wv.y - 0.03f);      // (aimed the view is narrower: its lower edge nearer the eye line - fp_aim_view)
                    if (ev.y > top) {
                        ev.y = top;
                        e = glm::vec3(V * glm::vec4(ev, 1.0f));
                        const glm::vec3 d = e - wrist;
                        if (glm::dot(d, d) > 1e-8f) e = wrist + glm::normalize(d) * own_l2[side];
                    }
                    fp_top_y = e.y + 0.02f;
                }
                // ... and where the FOREARM can hold the hand so (the owner: "an impossible rotation of the arm"): the upper arm is
                // laid in the plane that gives the forearm a pronation it has (fp_pron: the support hand supinated, palm up and
                // in; the trigger hand near the neutral) - anim/arm_swivel.h arm_twist read backward: the hinge from the palm's
                // normal, then the upper arm bent back from the forearm about it by the flexion that moves the joint least.
                {
                    const glm::vec3 f = glm::normalize(wrist - e);
                    glm::vec3 p = n1 - f * glm::dot(n1, f);
                    if (glm::dot(p, p) > 1e-6f) {
                        p = glm::normalize(p);
                        const float t = glm::radians(side == 0 ? glm::mix(weapon.fp_pron_l, weapon.fp_pron_l_aimed, ads) : weapon.fp_pron_r);
                        const glm::vec3 m = glm::angleAxis(sx * t, f) * p, h = -sx * m;
                        glm::vec3 best_s = s; float bd = 1e9f;
                        for (int i = 0; i <= 10; ++i) {
                            const float th = glm::radians(40.0f + 10.0f * float(i));
                            const glm::vec3 a = glm::angleAxis(-th, h) * f;
                            const glm::vec3 sc = e - a * own_l1[side];
                            // (the shoulder over its elbow rather than under, and BEHIND the eye: in front of it the upper arm lay
                            //  across the lower left of the picture - seen in the first run)
                            const float sz = glm::vec3(glm::inverse(V) * glm::vec4(sc, 1.0f)).z;
                            const float dd = glm::distance(sc, s) + (sc.y < e.y ? 2.0f * (e.y - sc.y) : 0.0f) + (sz < 0.04f ? 4.0f * (0.04f - sz) : 0.0f);
                            if (dd < bd) { bd = dd; best_s = sc; }
                        }
                        glm::vec3 d = best_s - s;
                        const float dl = glm::length(d);
                        const float move_max = glm::mix(weapon.fp_shoulder_move, weapon.fp_shoulder_move_aimed, ads);
                        if (dl > move_max) d *= move_max / dl;
                        pose_[size_t(ua)].t += glm::inverse(model_rotation(sh)) * (d * follow_k);
                        rt.local_to_model(*ctx_, pose_, model_, sh);
                    }
                }
            }
            glm::vec3 grip_base = follow_k > 1e-3f ? rifle_hand(side, W, glm::vec3(0.0f), 0.0f).grip : grip;
            // THE SUPPORT HAND'S PLACE ROUND THE FORE-END, CHOSEN FOR AN ARM A PERSON HAS (2026-12-10, agent "guns2"; the owner: the
            // support arm "weirdly twisted, like an impossible rotation of the arm"). Palm up under the gun is a forearm turned
            // right over (supination -90): held so with the elbow out at the side it is past what a forearm turns, and the
            // skin showed it. Thirteen places round the fore-end are tried (l_roll_twist either way of l_palm's); for each the elbow
            // is put by anim/arm_swivel.h arm_pole (coarse) and the hand laid along the forearm as far as it may; the place
            // with the least wrist bend AND the forearm's pronation and the upper arm's twist inside a person's ranges is
            // taken, a place near l_palm's preferred. Eased over time (a choice among thirteen would step).
            if (side == 0 && follow_k > 1e-3f && weapon.fore_r > 0.0f && weapon.l_roll_twist > 0.0f && in.lod == 0 && !in.first_person) {
                const glm::vec3 s = own_pos(ua);
                float best = 0.0f, bc = 1e30f;
                for (int i = 0; i < 13; ++i) {
                    l_roll_set = true; l_roll_now = weapon.l_roll_twist * (float(i) - 6.0f) / 6.0f;
                    RifleHand h = rifle_hand(0, W, glm::vec3(0.0f), 1.0f);
                    glm::vec3 wr = wrist_at(0, h.grip, h.a1, h.n1), e = s;
                    for (int it = 0; it < 2; ++it) {
                        const glm::vec3 p = inline_k > 0.0f ? swivel::arm_pole(s, wr, own_l1[0], own_l2[0], h.a1, h.n1, sx, chest_r, arm_a0, pole_hint, s.y + elbow_top, 24, false) : pole;
                        e = elbow_of(s, wr, own_l1[0], own_l2[0], p);
                        if (glm::distance(wr, e) < 1e-4f) break;
                        h = rifle_hand(0, W, glm::normalize(wr - e), turn_k);
                        wr = wrist_at(0, h.grip, h.a1, h.n1);
                    }
                    const float bend = glm::degrees(std::acos(std::clamp(glm::dot(glm::normalize(wr - e), h.a1), -1.0f, 1.0f)));
                    const swivel::ArmTwist t = swivel::arm_twist(s, e, wr, h.n1, sx, chest_r, arm_a0);
                    const float pe = std::max({ 0.0f, t.pron - (swivel::kPronMax - swivel::kTwistEase), (swivel::kPronMin + swivel::kTwistEase) - t.pron }), ue = std::max(0.0f, std::abs(t.upper) - (swivel::kUpperTwistMax - swivel::kTwistEase));
                    const float c = bend * bend + 6.0f * pe * pe + 6.0f * ue * ue + 0.02f * glm::degrees(l_roll_now) * glm::degrees(l_roll_now);
                    if (c < bc) { bc = c; best = l_roll_now; }
                }
                if (!l_roll_init_ || in.teleported) { l_roll_s_ = best; l_roll_v_ = 0.0f; l_roll_init_ = true; }
                spring_to(l_roll_s_, l_roll_v_, best, 0.10f, std::clamp(in.dt, 0.0f, 0.1f));
                l_roll_now = l_roll_s_ * follow_k; l_roll_set = true;
            } else if (side == 0) { l_roll_set = false; l_roll_init_ = false; }
            if (follow_k > 1e-3f)
                for (int it = 0; it < 2; ++it) {
                    const glm::vec3 s = own_pos(ua);
                    const glm::vec3 e = elbow_of(s, wrist, own_l1[side], own_l2[side], arm_pole(s, wrist, a1, n1));
                    if (glm::distance(wrist, e) < 1e-4f) break;
                    const RifleHand h = rifle_hand(side, W, glm::normalize(wrist - e), turn_k);
                    grip += (h.grip - grip_base) * (1.0f - reload_w_);      // (the palm's place goes round the fore-end with it)
                    grip_base = h.grip;
                    a1 = h.a1; n1 = h.n1;
                    wrist = wrist_at(side, grip, a1, n1);
                }
            // The shoulder girdle goes a little of the way toward a far reach.
            // and as far as it takes (within what a shoulder can do) when the arm alone is too short.
            float budget = 0.55f;
            if (side == 1 && held_ == HeldItem::Rifle) budget *= 1.0f - sw * std::clamp(weapon.stock, 0.0f, 1.0f);      // (shouldered: the butt is in this shoulder - it stays where it is)
            for (int it = 0; it < 3 && budget > 1e-3f; ++it) {
                const glm::vec3 ps(model_[size_t(sh)][3]), pa(model_[size_t(ua)][3]);
                const glm::vec3 d0 = pa - ps, d1 = wrist - ps;
                if (glm::dot(d0, d0) < 1e-8f || glm::dot(d1, d1) < 1e-8f) break;
                const glm::vec3 full = quat_to_scaled_axis(quat_from_to(glm::normalize(d0), glm::normalize(d1)));
                const float full_len = glm::length(full);
                if (full_len < 1e-4f) break;
                const float deficit = glm::length(wrist - own_pos(ua)) - reach;
                float ang = it == 0 ? 0.18f * full_len : 0.0f;
                if (deficit > 0.0f) ang = std::max(ang, 1.3f * deficit / glm::length(d0));
                ang = std::min({ ang, full_len, budget });
                if (ang < 1e-4f) break;
                budget -= ang;
                // (forward toward the wrist, never DOWN to it: anim/shoulder_girdle.h - at the low ready the hands are well
                //  under the shoulder, and a straight turn sank the shoulder out from under the jacket and vest)
                rotate_in_model(sh, glm::normalize(glm::quat_cast(girdle::turn(d0, d1, ang, clav_floor[side]))));
                rt.local_to_model(*ctx_, pose_, model_, sh);
                if (deficit <= 0.0f) break;
            }
            // (2026-12-10, grip3: the support hand slides BACK along the fore-end - never off it - by what the arm still
            //  cannot reach, up to 6 cm: seen from outside at the low ready the hand stopped 5 cm short of its grip in
            //  the air. The fingers close on the same fore-end wherever the hand is along it.)
            if (side == 0 && held_ == HeldItem::Rifle && weapon.fore_r > 0.0f && reload_w_ < 1.0f) {
                // (2026-12-10, guns2: this body's own shoulder and arm; shouldered - the gun stays on the sight's line, it cannot
                //  come to the arm - up to 12 cm)
                const glm::vec3 pa = own_pos(ua), back = glm::normalize(Wr * glm::vec3(0.0f, 0.0f, 1.0f));
                const float most = 0.09f + 0.03f * sw;
                float s = 0.0f;
                while (s < most && glm::length(wrist + back * s - pa) > reach) s += 0.005f;
                s *= 1.0f - reload_w_;
                wrist += back * s;
                grip += back * s;
            }
            // (2026-12-04, the player's own view: what the arm still cannot reach - crouched, the body stands a
            //  quarter of a metre behind the eye; a look up lifts the weapon away over the shoulders - the
            //  shoulder joint itself goes to. Nobody sees his own shoulder; a hand that hangs short of the
            //  weapon, its fingers closed on air, is in the middle of the picture.)
            if (in.first_person) {
                const glm::vec3 pa = own_pos(ua);
                const float far = glm::length(wrist - pa) - reach;
                if (far > 0.0f) {
                    pose_[size_t(ua)].t += glm::inverse(model_rotation(sh)) * (glm::normalize(wrist - pa) * far);
                    rt.local_to_model(*ctx_, pose_, model_, sh);
                }
            }
            // (2026-12-10, grip5: the support elbow round the shoulder-wrist line to where the forearm is in line with the
            //  hand, no higher than the shoulder - anim/arm_swivel.h. A fixed "down and out" pole made the forearm rise
            //  steeply into a hand that points across the fore-end: the wrist bent 63 degrees in the player's own view.)
            // (2026-12-10, guns2: the trigger arm too, and by the drawn body's own shoulder and lengths; on that body the elbow is
            //  put there again as drawn - engine/build_fit.h inline_elbow)
            pole = arm_pole(own_pos(ua), wrist, a1, n1);
            if (held_ == HeldItem::Rifle && glm::dot(pole, pole) > 1e-8f) {
                // (the elbow goes round at an arm's pace - 6 rad/s at most: where two places are as good and the body's sway tips the
                //  choice from one to the other - a sprint - the forearm snapped across in a frame, 96 rad/s)
                const glm::vec3 pn = glm::normalize(pole);
                glm::vec3 to = pn;
                if (pole_prev_ok_[side]) {
                    const float ang = std::acos(std::clamp(glm::dot(pole_prev_[side], pn), -1.0f, 1.0f)), most = 6.0f * std::clamp(in.dt, 0.0f, 0.1f);
                    if (ang > most && ang > 1e-4f) {
                        glm::vec3 ax = glm::cross(pole_prev_[side], pn);
                        if (glm::dot(ax, ax) < 1e-10f) ax = glm::cross(pole_prev_[side], glm::normalize(wrist - own_pos(ua)));
                        if (glm::dot(ax, ax) > 1e-10f) to = glm::angleAxis(most, glm::normalize(ax)) * pole_prev_[side];
                    }
                }
                pole = to * glm::length(pole);
                pole_prev_[side] = to; pole_prev_ok_[side] = !in.teleported;
            }
            inline_w_[side] = held_ == HeldItem::Rifle ? inline_k * (1.0f - reload_w_) : 0.0f;
            inline_top_[side] = std::min(elbow_top, fp_top_y - own_pos(ua).y);      // (over the shoulder joint as it is now: the drawn body's rule)
            fit_limb(ua, fa, hd, wrist, &pole, true);
            // The hand's orientation: its rest frame (fingers, palm) onto the grip's.
            const glm::mat3 F0(H.a0, H.n0, H.b0), F1(a1, n1, glm::cross(a1, n1));
            const glm::quat G = glm::quat_cast(F1 * glm::transpose(F0));
            const glm::quat Rf = glm::quat_cast(glm::mat3(model_[size_t(fa)]));
            pose_[size_t(hd)].r = glm::normalize(glm::inverse(Rf) * G);
            hand_q = G;
            hand_p = glm::vec3(model_[size_t(hd)][3]);
            dbg_.hand_target[side] = wrist;
            dbg_.grip_point[side] = grip;
            grip_pin_[side] = 1.0f;
        } else {
            dbg_.hand_target[side] = glm::vec3(model_[size_t(hd)][3]);
            dbg_.grip_point[side] = dbg_.hand_target[side];
        }
        if (in.lod >= 2) continue;
        if (hp) {
            // THE SUPPORT FINGERS CLOSE ON THE FORE-END (2026-12-10, grip3; one curl per finger since grip4): each finger curls
            // (weapon.wrap_share) until its tip lies on the fore-end's surface (its axis through grip_l + fore_r up, along the
            // bore; weapon.finger_r off it) or a joint rests on it - a thin gun is gripped as tightly as a thick one, whatever
            // this skeleton's finger lengths (a build's own are closed again as drawn: engine/build_fit.h wrap_fingers). The
            // pose's curl while the hand is away for a reload or the gun is lowered.
            const float close = side == 0 && held_ == HeldItem::Rifle && weapon.fore_r > 0.0f && !free_arm ? (1.0f - reload_w_) * (1.0f - lowered) : 0.0f;
            const glm::vec3 ax_p = wpt(weapon.grip_l + glm::vec3(0.0f, weapon.fore_r, 0.0f)), ax_d = glm::normalize(Wr * glm::vec3(0.0f, 0.0f, 1.0f));
            const wrap::Cyl cyl{ ax_p, ax_d, weapon.fore_r + weapon.finger_r, weapon.fore_r + 0.3f * weapon.finger_r };      // (the tip on the surface; a joint may lie on it, pressed in)
            if (side == 0 && close > 1e-3f) { wrap_cyl_ = cyl; wrap_w_ = close; }
            // THE FINGERS GO ROUND, THE HAND MAY LIE ALONG (2026-12-10, agent "guns2"): the hand now takes the forearm's line and may
            // point 35 - 45 degrees off the bore; fingers that go with it lie along the fore-end and cannot close on it (a
            // finger laid along a rod has nowhere to curl: they came out straight - "pointing"). All four are turned at the
            // knuckle (as fingers spread) toward ACROSS the gun, up to wrap_fan, so that they point wrap_across off the bore
            // as they did when the hand itself lay so.
            float fan_all = 0.0f;
            if (side == 0 && close > 1e-3f && weapon.wrap_fan > 0.0f) {
                const glm::vec3 ha = glm::normalize(hand_q * H.a0);
                const float along = std::acos(std::clamp(std::abs(glm::dot(ha, ax_d)), 0.0f, 1.0f));
                const float g = std::clamp(weapon.wrap_across - along, 0.0f, weapon.wrap_fan) * close;
                if (g > 1e-3f) {
                    const float up = std::abs(glm::dot(glm::normalize(hand_q * (glm::angleAxis(g, H.n0) * H.a0)), ax_d));
                    const float dn = std::abs(glm::dot(glm::normalize(hand_q * (glm::angleAxis(-g, H.n0) * H.a0)), ax_d));
                    fan_all = up < dn ? g : -g;
                }
            }
            for (int f = 0; f < 4; ++f) {
                const float fan = hp->spread[f] * (f <= 1 ? 1.0f : -1.0f) * H.index_side;
                const glm::quat base = glm::angleAxis(fan + fan_all, H.n0);
                // (2026-12-10, grip4: ONE curl per finger - its bends in the shares weapon.wrap_share, scaled together until the
                //  tip, a joint or a bone touches the fore-end (anim/finger_wrap.h). Was each joint by itself, its bone laid on
                //  the surface: the index came out straight along the gun - "pointing" - the others bent at the knuckle only.)
                float bend[3] = { hp->curl[f][0], hp->curl[f][1], hp->curl[f][2] };
                const bool whole = H.finger[f][0] >= 0 && H.finger[f][1] >= 0 && H.finger[f][2] >= 0;
                if (close > 1e-3f && whole) {
                    wrap::Finger F;
                    F.parent = glm::mat3_cast(hand_q);
                    F.knuckle = hand_p + hand_q * pose_[size_t(H.finger[f][0])].t;
                    F.pre[0] = base;
                    F.b = H.b0;
                    for (int j = 0; j < 3; ++j) { F.c[j] = 0.0f; F.share[j] = weapon.wrap_share[j]; }
                    F.bone[0] = pose_[size_t(H.finger[f][1])].t; F.bone[1] = pose_[size_t(H.finger[f][2])].t; F.bone[2] = H.tip[f];
                    const float s = wrap::close(F, cyl, 0.0f, 0.0f, 1.6f);
                    for (int j = 0; j < 3; ++j) bend[j] = glm::mix(bend[j], wrap::bend_at(F, j, s), close);
                }
                for (int j = 0; j < 3; ++j)
                    if (H.finger[f][j] >= 0) pose_[size_t(H.finger[f][j])].r = (j == 0 ? base : glm::quat(1.0f, 0.0f, 0.0f, 0.0f)) * glm::angleAxis(bend[j], H.b0);
            }
            for (int j = 0; j < 3; ++j)
                if (H.thumb[j] >= 0)
                    pose_[size_t(H.thumb[j])].r = glm::angleAxis(-sx * (j == 0 ? hp->thumb[0] : 0.0f), H.a0) * glm::angleAxis(j == 0 ? hp->thumb[1] : hp->thumb[2], H.b0);
            // THE SUPPORT HAND'S THUMB ALONG THE FORE-END (2026-12-10; the owner: "the hand is not holding the gun properly").
            // The turns above are about the hand's own axes from the skeleton's rest thumb, which stands well out of the palm:
            // it stood straight up beside the fore-end - an open hand, plain to see on a bare hand (the soldier's glove hid
            // it). The thumb's first bone is turned (the smallest turn, at most 70 degrees) to lie along the weapon toward
            // the muzzle (weapon.l_thumb, weapon frame), whatever the skeleton's rest thumb is; its outer joints as the pose.
            if (side == 0 && held_ == HeldItem::Rifle && H.thumb[0] >= 0 && H.thumb[1] >= 0) {
                const float k = (1.0f - reload_w_) * (1.0f - lowered);
                const glm::vec3 cur = model_rotation(H.thumb[0]) * pose_[size_t(H.thumb[1])].t;
                if (k > 1e-3f && glm::dot(cur, cur) > 1e-10f) {
                    const glm::quat q = quat_from_to(glm::normalize(cur), glm::normalize(Wr * weapon.l_thumb));
                    const float ang = 2.0f * std::acos(std::clamp(std::abs(q.w), 0.0f, 1.0f));
                    rotate_in_model(H.thumb[0], glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), q, k * std::min(1.0f, ang > 1e-5f ? 1.22f / ang : 1.0f)));
                }
            }
            continue;
        }
        // Fingers close round the grip; the thumb swings in over them.
        for (int f = 0; f < 4; ++f) {
            const float k = f == 0 ? index_curl : 1.0f;
            for (int j = 0; j < 3; ++j)
                if (H.finger[f][j] >= 0) pose_[size_t(H.finger[f][j])].r = glm::angleAxis(curl[j] * k, H.b0);
        }
        for (int j = 0; j < 3; ++j) {
            if (H.thumb[j] < 0) continue;
            if (flat_hand) { pose_[size_t(H.thumb[j])].r = glm::angleAxis(sx * (j == 0 ? weapon.tablet_thumb : 0.0f), H.a0) * glm::angleAxis(weapon.tablet_thumb_bend * (j == 0 ? 0.6f : 1.0f), H.b0); continue; }
            pose_[size_t(H.thumb[j])].r = grip_thumb
                ? glm::angleAxis(-sx * (j == 0 ? 0.85f : 0.0f), H.a0) * glm::angleAxis(j == 0 ? 0.35f : 0.55f, H.b0)
                : glm::angleAxis(-sx * (j == 0 ? 0.35f : 0.0f), H.a0) * glm::angleAxis(sx * (j == 0 ? 0.10f : 0.30f) * (free_arm ? 0.3f : flat_hand ? 0.5f : 1.0f), H.n0);
        }
    }
    // STOWED: the support arm - collarbone to fingertips - back to what the layers below had, as far as the rifle is stowed;
    // it is no longer held to the fore-end (the drawn body's hold, finger wrap and elbow rule let go with it)
    if (stow > 1e-3f && held_ == HeldItem::Rifle && !in.first_person && !left_arm_.empty() && left_clip.size() == left_arm_.size()) {
        for (size_t i = 0; i < left_arm_.size(); ++i) {
            Transform& t = pose_[size_t(left_arm_[i])];
            t.r = glm::normalize(glm::slerp(t.r, glm::dot(t.r, left_clip[i].r) < 0.0f ? -left_clip[i].r : left_clip[i].r, stow));
            t.t = glm::mix(t.t, left_clip[i].t, stow);
        }
        rt.local_to_model(*ctx_, pose_, model_, left_arm_[0]);
        grip_pin_[0] *= 1.0f - stow; wrap_w_ *= 1.0f - stow; inline_w_[0] *= 1.0f - stow;
        dbg_.hand_target[0] = dbg_.grip_point[0] = glm::vec3(model_[size_t(rig[Role::LeftHand])][3]);
    }
}

}  // namespace vibe::anim
