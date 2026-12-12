// The MotionBricks planner (anim/mbricks_planner.h).
#include "anim/mbricks_planner.h"
#include "anim/asset.h"
#include "anim/character_animator.h"
#include "anim/mbricks_model.h"
#include "anim/runtime.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace vibe::anim::mbricks {

namespace {
constexpr double kHz = 30.0;                 // the model's rate
constexpr float  kAhead = 1.0f;              // the target horizon (the repo's demo: 0.8 s): where the wish puts the body this far on
constexpr float  kRampIn = 0.25f, kRampOut = 0.20f;      // seconds of the blend in / out (out: 0.12 until 2026-12-11 - a leg swapped to the matcher's phase in 7 frames)
constexpr double kXfade = 0.20;              // seconds: a late call's motion crossfaded in from the one shown (splice)
constexpr float  kLow = 0.30f;               // ask again when less than this much is buffered past the lead
constexpr float  kHipsSlack = 0.30f;         // the model's hips kept within this of the body's origin (m)
constexpr float  kMaxArmLift = 65.0f;       // degrees: a walking target with an upper arm lifted more than this from hanging is left out (prepare)
constexpr float  kArmGuard = 1.31f;         // radians (75 degrees): an upper arm of the model's output held at most this far from hanging (tick)
constexpr float  kGroundStep = 0.35f;       // m: a target's ground at most this far over or under its context's (request)
constexpr float  kVaultLandAfter = 0.70f;   // the vault's second key: this long after the crossing (the run on; a call writes 0.6 s at least)
constexpr float  kHardLanding = 10.5f;     // m/s down at touchdown: a landing from about 2.2 m (the game's own jump lands at 8.5) - the model gets the deep landing pose
constexpr float  kVeryHard = 14.0f;        // ... from about 4 m: a crouch
constexpr float  kLandAsk = 0.50f;         // ask for the landing this long before the predicted touchdown

double ms_now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
float wrap(float a) { return std::remainder(a, 6.2831853f); }
glm::quat yaw_turn(float d) { return glm::angleAxis(-d, glm::vec3(0.0f, 1.0f, 0.0f)); }     // (turns game yaw y into y + d)
Transform lerp(const Transform& a, const Transform& b, float k) {
    glm::quat q = b.r;
    if (glm::dot(a.r, q) < 0.0f) q = -q;
    return Transform{ glm::mix(a.t, b.t, k), glm::normalize(glm::slerp(a.r, q, k)) };
}
}  // namespace

unsigned Planner::default_threads() {
    if (const char* e = std::getenv("VIBE_MBRICKS_THREADS")) { const int n = std::atoi(e); if (n > 0) return unsigned(n); }   // VIBE_MBRICKS_THREADS=<n>: GGML's threads for the player's MotionBricks calls (default min(4, cores / 4), at least 1)
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    return std::max(1u, std::min(4u, hw / 4u));
}

Planner::Planner(const AnimationSet& set, std::string model_dir, unsigned threads, std::string targets)
    : set_(set), dir_(std::move(model_dir)), targets_path_(std::move(targets)), threads_(std::max(1u, threads)) {}

Planner::Planner(const AnimationSet& set, GenerateFn gen, bool synchronous, std::string targets)
    : set_(set), targets_path_(std::move(targets)), gen_(std::move(gen)), sync_(synchronous) {}

Planner::~Planner() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        quit_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

// ---- the worker ----

bool Planner::prepare(std::string* why) {
    const IAnimationRuntime& rt = *set_.runtime;
    const SkeletonDef& sk = rt.skeleton();
    const int J = sk.size();
    canon_parents_.assign(sk.parents.begin(), sk.parents.end());
    auto ctx = rt.create_context(1);
    std::vector<Transform> local(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    rt.rest_pose(local);
    local[0] = Transform{};
    rt.local_to_model(*ctx, local, model);
    if (!make_table(sk, model, table_, why)) return false;
    for (int s = 0; s < 2; ++s) {                   // (the arm guard: tick)
        arm_[s].arm = sk.find(s == 0 ? "LeftArm" : "RightArm");
        arm_[s].fore = sk.find(s == 0 ? "LeftForeArm" : "RightForeArm");
        if (arm_[s].arm >= 0 && arm_[s].fore >= 0 && glm::length(local[size_t(arm_[s].fore)].t) > 1e-4f) arm_[s].bone = glm::normalize(local[size_t(arm_[s].fore)].t);
        else arm_[s].arm = -1;
    }

    // THE TARGETS: windows of 4 frames (30 Hz) cut from our own clips, every 0.4 s.
    windows_.clear();
    // (2026-12-11, step 2: ARMS. A walking target whose upper arm is lifted more than kMaxArmLift from hanging is left out: the
    //  generated runs and sprints (`hy_*`) pump the arms up to 100 - 115 degrees, a window cut at such a moment put an arm
    //  at shoulder height into the target and the model's in-between swung it over the head - 150 degrees in the offline
    //  run: step 1's "arm lifting at the seams" in third person. Seated windows keep theirs.)
    const int arm_j[2][2] = { { sk.find("LeftArm"), sk.find("LeftForeArm") }, { sk.find("RightArm"), sk.find("RightForeArm") } };
    int arms_out = 0;
    auto cut = [&](ClipId id, float t, int seat, uint32_t tags) {
        Window w;
        std::array<Transform, kJoints> wl;
        float lift = 0.0f;
        for (int k = 0; k < 4; ++k) {
            rt.sample(*ctx, 0, id, t + float(k) / float(kHz), local);
            rt.local_to_model(*ctx, local, model);
            to_request(table_, model, glm::mat4(1.0f), w.f[size_t(k)]);
            for (const auto& a : arm_j) {
                if (a[0] < 0 || a[1] < 0) continue;
                const glm::vec3 u = glm::vec3(model[size_t(a[1])][3]) - glm::vec3(model[size_t(a[0])][3]);
                const float l = glm::length(u);
                if (l > 1e-4f) lift = std::max(lift, glm::degrees(std::acos(std::clamp(-u.y / l, -1.0f, 1.0f))));
            }
        }
        if (seat < 0 && lift > kMaxArmLift) { ++arms_out; return; }
        request_fk(w.f[0], wl);
        w.yaw = request_yaw(wl);
        // the pace: the clip's own travel (its root) over half a second about the window, in the window's facing frame
        const float a = std::max(0.0f, t - 0.2f), b = std::min(rt.clip(id).duration, t + 0.3f);
        if (b > a + 0.1f) {
            const Transform m = rt.root_motion(*ctx, id, a, b);
            rt.sample(*ctx, 0, id, a, local);
            const glm::vec3 d = local[0].r * m.t / (b - a);                   // (root frame -> clip model frame)
            const glm::vec3 f(std::sin(w.yaw), 0.0f, -std::cos(w.yaw)), r(std::cos(w.yaw), 0.0f, std::sin(w.yaw));
            w.v = glm::vec2(glm::dot(d, r), glm::dot(d, f));
        }
        w.crouch = (tags & kTagCrouch) != 0;
        w.idle = (tags & kTagIdle) != 0 || (glm::length(w.v) < 0.15f && seat < 0);
        w.seat = seat;
        w.clip = id; w.at = t;
        windows_.push_back(w);
        if (w.crouch) ++stats_.windows_crouch;
    };
    // (the plain styles only: the database also holds 100STYLE's character styles - arms up, hands on the hips - and a
    //  target pose from one of those puts that arm into a plain walk)
    auto plain = [&](const std::string& n) {
        for (const char* p : { "Neutral_", "Crouched_", "cmu_", "hy_", "lafan_", "loco_" })      // (lafan_: LaFAN1, the base locomotion since 2026-12-11 when it is cooked; loco_: the clean backbone, 9e489dd8)
            if (n.rfind(p, 0) == 0) return true;
        return false;
    };
    bool any_plain = false;
    for (const MotionRange& r : set_.db.ranges()) any_plain = any_plain || plain(rt.clip(r.clip).name);
    for (const MotionRange& r : set_.db.ranges()) {
        if ((r.tags & (kTagLocomotion | kTagCrouch | kTagIdle)) == 0 || (r.tags & (kTagJump | kTagAction | kTagArmed)) != 0) continue;      // (armed: LaFAN1's aimed takes - the rifle up in both hands, not a target for a plain walk)
        if (any_plain && !plain(rt.clip(r.clip).name)) continue;
        const float dur = rt.clip(r.clip).duration;
        for (float t = 0.3f; t + 0.4f < dur && windows_.size() < 4000; t += 0.4f) cut(r.clip, t, -1, r.tags);
    }
    // seated poses, one clip a seat kind (0 chair, 1 bar stool): the middle of the seated loop
    const char* seat_clip[2] = { "sit_idle", "bar_sit" };
    for (int k = 0; k < 2; ++k)
        if (const ClipId id = rt.find_clip(seat_clip[k]); id >= 0) cut(id, 0.5f * rt.clip(id).duration, k, 0);
    stats_.windows = windows_.size();
    stats_.windows_arms_out = arms_out;
    if (windows_.empty()) { if (why) *why = "no clip to cut targets from"; return false; }
    std::string twhy;
    stats_.targets_extra = prepare_targets(&twhy);
    if (!stats_.targets_extra && !targets_path_.empty()) std::fprintf(stderr, "[mbricks] no vault / landing targets (%s): %s\n", targets_path_.c_str(), twhy.c_str());
    return true;
}

// THE VAULT'S AND THE LANDING'S TARGETS (docs/animation/motionbricks.md section 6c): poses of two generated
// clips of our own (`vault`: a run, a hand on a waist-high rail, the legs swung over, the run on; `land_hard`: a drop from
// a ledge onto bent knees), cooked onto the canonical skeleton like every clip (vibe_animcook "-" ... --actions), in their
// own small asset so the game's set is not cooked again for two clips. The vault's crossing is found in the clip (the
// frame its lower foot is highest), so is the landing's deepest pose (its hips lowest).
bool Planner::prepare_targets(std::string* why) {
    if (targets_path_.empty()) { if (why) *why = "none named"; return false; }
    AnimAsset a;
    if (!a.load(targets_path_.c_str(), why)) return false;
    trt_ = create_runtime(a, why);
    if (!trt_) return false;
    const IAnimationRuntime& rt = *trt_;
    const SkeletonDef& sk = rt.skeleton();
    if (sk.rig_id() != set_.runtime->skeleton().rig_id()) { if (why) *why = "another skeleton than the game's set"; trt_.reset(); return false; }
    auto ctx = rt.create_context(1);
    std::vector<Transform> local(static_cast<size_t>(sk.size()));
    std::vector<glm::mat4> model(local.size());
    const int lf = sk.find("LeftFoot"), rf = sk.find("RightFoot"), hp = sk.find("Hips");
    if (lf < 0 || rf < 0 || hp < 0) { if (why) *why = "no feet"; return false; }
    auto pose_at = [&](ClipId id, float t) { rt.sample(*ctx, 0, id, t, local); rt.local_to_model(*ctx, local, model); };
    auto cut = [&](ClipId id, float t) {
        Window w;
        std::array<Transform, kJoints> wl;
        t = std::clamp(t, 0.0f, std::max(0.0f, rt.clip(id).duration - 4.0f / float(kHz)));
        for (int k = 0; k < 4; ++k) { pose_at(id, t + float(k) / float(kHz)); to_request(table_, model, glm::mat4(1.0f), w.f[size_t(k)]); }
        request_fk(w.f[0], wl);
        w.yaw = request_yaw(wl);
        w.seat = -2;                                   // (never picked for walking: pick() takes seat == -1 only)
        return w;
    };
    if (const ClipId v = rt.find_clip("vault"); v >= 0) {
        const float dur = rt.clip(v).duration;
        float best = -1.0f, bt = 0.0f;
        for (float t = 0.0f; t < dur; t += 1.0f / float(kHz)) {
            pose_at(v, t);
            const float y = std::min(model[size_t(lf)][3].y, model[size_t(rf)][3].y);
            if (y > best) { best = y; bt = t; }
        }
        vault_clear_ = best;
        vault_cross_ = cut(v, bt - 1.5f / float(kHz));
        vault_land_ = cut(v, bt + kVaultLandAfter - 1.5f / float(kHz));
        have_vault_ = best > 0.3f;
    }
    if (const ClipId l = rt.find_clip("land_hard"); l >= 0) {
        const float dur = rt.clip(l).duration;
        float low = 1e9f, lt = 0.0f;
        for (float t = 0.0f; t < dur; t += 1.0f / float(kHz)) { pose_at(l, t); if (model[size_t(hp)][3].y < low) { low = model[size_t(hp)][3].y; lt = t; } }
        land_hard_ = cut(l, lt - 1.5f / float(kHz));
        have_land_ = true;
    }
    if (!have_vault_ && !have_land_) { if (why) *why = "neither a 'vault' nor a 'land_hard' clip"; return false; }
    return true;
}

bool Planner::run_job(const Job& j, Result& r) {
    const double t0 = ms_now();
    r.ok = gen_(j.ctx, j.tgt, j.tokens, r.out, r.con) && r.out.size() >= size_t(2 * kJoints);
    r.ms = float(ms_now() - t0);
    r.t_start = j.t_start;
    r.seq = j.seq;
    return r.ok;
}

void Planner::worker_main() {
    // load on first need: the model, the table and the targets, then one warm-up call (GGML's first graph)
    std::string why;
    const double t0 = ms_now();
    auto model = std::make_shared<Model>();
    bool ok = prepare(&why);
    if (ok && !gen_) {
        ok = Model::files_present(dir_) || (why = "the weights are not in " + dir_ + " (tools/anim/mbricks_weights.sh fetches them)", false);
        ok = ok && model->load(dir_, threads_, &why) && model->set_skeleton(table_, &why);
        if (ok) gen_ = [model](std::span<const Transform> c, std::span<const Transform> t, uint32_t n, std::vector<Transform>& o, std::vector<glm::vec4>& k) {
            return model->generate(c, t, n, o, k, nullptr);
        };
    }
    load_ms_ = float(ms_now() - t0);
    if (ok) {
        Job warm;
        for (int k = 0; k < 4; ++k) warm.ctx.insert(warm.ctx.end(), table_.reference.begin(), table_.reference.end());
        warm.tgt = std::vector<Transform>(table_.reference.begin(), table_.reference.end());
        Result r;
        const double w0 = ms_now();
        ok = run_job(warm, r) || (why = "the warm-up call failed", false);
        warm_ms_ = float(ms_now() - w0);
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        why_ = why;
    }
    state_ = ok ? PlannerStats::Ready : PlannerStats::Failed;
    if (!ok) return;
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return quit_ || have_job_; });
            if (quit_) return;
            j = std::move(job_);
            have_job_ = false;
        }
        Result r;
        run_job(j, r);
        {
            std::lock_guard<std::mutex> lk(mu_);
            result_ = std::move(r);
            have_result_ = true;
        }
    }
}

void Planner::start() {
    started_ = true;
    state_ = PlannerStats::Loading;
    if (sync_) {
        std::string why;
        const bool ok = prepare(&why) && gen_;
        why_ = why;
        state_ = ok ? PlannerStats::Ready : PlannerStats::Failed;
        return;
    }
    thread_ = std::thread([this] { worker_main(); });       // (normal priority: below the frame, the jobs and the physics)
}

// ---- the buffer ----

void Planner::splice(const Result& r) {
    if (!r.ok || (hold_ && r.seq < hold_seq_)) return;      // (a call made before a sharp change: its motion is the old wish)
    const size_t frames = r.out.size() / kJoints;
    // a result that starts before now (the call took longer than the lead): what is shown now is the OLD motion - the new one
    // comes in by a crossfade from now (sample), never as a jump
    if (r.t_start < now_ + 0.5 / kHz && buf_.size() >= 2 && now_ >= t0_ && now_ <= t0_ + double(buf_.size() - 1) / kHz) {
        old_ = buf_; old_t0_ = t0_; xf_from_ = now_;
        xf_len_ = std::min(kXfade, t0_ + double(buf_.size() - 1) / kHz - now_);      // (no longer than the old motion lasts: past its end the rest of the fade was a jump)
        ++stats_.late_splices;
    }
    // the buffer is kept up to the result's first frame (the context's last pose), the result goes on from there
    if (buf_.empty() || r.t_start < t0_ - 0.5 / kHz) { buf_.clear(); t0_ = r.t_start; }
    const long keep = std::max(0L, std::lround((r.t_start - t0_) * kHz));
    if (size_t(keep) < buf_.size()) buf_.resize(size_t(keep));
    else if (size_t(keep) > buf_.size()) { buf_.clear(); t0_ = r.t_start; }
    for (size_t f = 0; f < frames; ++f) {
        Frame fr;
        for (int j = 0; j < kJoints; ++j) fr.l[size_t(j)] = r.out[f * kJoints + size_t(j)];
        fr.c = f < r.con.size() ? r.con[f] : glm::vec4(1.0f);
        buf_.push_back(fr);
    }
    if (hold_ && r.seq >= hold_seq_) { hold_ = false; hold_from_ = r.t_start; }      // (the first motion made after a sharp change)
    ++stats_.calls;
    stats_.last_ms = r.ms;
    sum_ms_ += r.ms;
    stats_.mean_ms = float(sum_ms_ / double(stats_.calls));
    slow_ms_ = std::max(r.ms, slow_ms_ * 0.85f + r.ms * 0.15f);       // (a slow call counts at once, a fast one slowly)
    stats_.max_ms = std::max(stats_.max_ms, r.ms);
}

bool Planner::sample(double t, std::array<Transform, kJoints>& out, glm::vec4& con) const {
    if (buf_.size() < 2) return false;
    const double f = (t - t0_) * kHz;
    if (f < 0.0 || f > double(buf_.size() - 1)) return false;
    const size_t i = std::min(size_t(f), buf_.size() - 2);
    const float k = float(f - double(i));
    for (int j = 0; j < kJoints; ++j) out[size_t(j)] = lerp(buf_[i].l[size_t(j)], buf_[i + 1].l[size_t(j)], k);
    con = glm::mix(buf_[i].c, buf_[i + 1].c, k);
    // (the crossfade from the motion that was shown when a late call landed: splice)
    if (t < xf_from_ + xf_len_ && xf_len_ > 0.5 / kHz && old_.size() >= 2) {
        const double g = (t - old_t0_) * kHz;
        if (g >= 0.0 && g <= double(old_.size() - 1)) {
            const size_t a = std::min(size_t(g), old_.size() - 2);
            const float ka = float(g - double(a));
            const float u = std::clamp(float((t - xf_from_) / xf_len_), 0.0f, 1.0f);
            const float s = u * u * (3.0f - 2.0f * u);                   // (smoothstep: no kink at either end)
            for (int j = 0; j < kJoints; ++j) out[size_t(j)] = lerp(lerp(old_[a].l[size_t(j)], old_[a + 1].l[size_t(j)], ka), out[size_t(j)], s);
            con = glm::mix(glm::mix(old_[a].c, old_[a + 1].c, ka), con, s);
        }
    }
    return true;
}

// ---- targets ----

const Planner::Window* Planner::pick(glm::vec2 v, bool crouch, int seat) const {
    const Window* best = nullptr;
    float bc = 1e30f;
    const bool still = glm::length(v) < 0.3f;
    for (const Window& w : windows_) {
        if ((seat >= 0) != (w.seat >= 0) || (seat >= 0 && w.seat != seat)) continue;
        float c = glm::dot(w.v - v, w.v - v);
        if (w.crouch != crouch) c += 9.0f;
        if (still && !w.idle) c += 4.0f;
        if (c < bc) { bc = c; best = &w; }
    }
    return best;
}

void Planner::place(const Window& w, glm::vec3 at, float yaw, float ground, std::vector<Transform>& tgt) const {
    const glm::quat q = yaw_turn(wrap(yaw - w.yaw));
    const glm::vec3 base = w.f[0][0].t;
    tgt.clear();
    for (int k = 0; k < 4; ++k) {
        for (int j = 0; j < kJoints; ++j) {
            Transform t = w.f[size_t(k)][size_t(j)];
            if (j == 0) {
                const glm::vec3 d = q * glm::vec3(t.t.x - base.x, 0.0f, t.t.z - base.z);
                t.t = glm::vec3(at.x + d.x, t.t.y + ground, at.z + d.z);
                t.r = glm::normalize(q * t.r);
            }
            tgt.push_back(t);
        }
    }
}

bool Planner::context(Job& j, const PlannerInput& in, std::span<const glm::mat4> shown_model, double want, bool from_end) const {
    j.ctx.clear();
    const long e = from_end ? long(buf_.size()) - 1 : std::lround((want - t0_) * kHz);
    if (!cold_next_ && buf_.size() >= 4 && e >= 3 && size_t(e) < buf_.size()) {
        for (long k = e - 3; k <= e; ++k) j.ctx.insert(j.ctx.end(), buf_[size_t(k)].l.begin(), buf_[size_t(k)].l.end());
        j.t_start = t0_ + double(e) / kHz;
        return true;
    }
    std::array<Transform, kJoints> now_pose;
    glm::mat4 wm = in.world_from_model;
    wm[3] -= glm::vec4(origin_, 0.0f);
    to_request(table_, shown_model, wm, now_pose);
    for (int k = 0; k < 4; ++k) {
        std::array<Transform, kJoints> p = now_pose;
        p[0].t -= glm::vec3(in.velocity.x, 0.0f, in.velocity.z) * float(3 - k) / float(kHz);
        j.ctx.insert(j.ctx.end(), p.begin(), p.end());
    }
    j.t_start = now_;
    return false;
}

void Planner::submit(Job&& j) {
    if (sync_) {
        Result res;
        run_job(j, res);
        splice(res);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        job_ = std::move(j);
        have_job_ = true;
    }
    in_flight_ = true;
    cv_.notify_one();
}

// STAIRS AND SLOPES: a target stands on the ground under it, not on the body's (the model then climbs or goes down in its
// own motion; the feet's ground fit puts each foot on its tread). The ground is followed from the feet to the target in
// steps of 0.3 m, each at most a stair's riser (0.45 m) over or under the one before: a flight is climbed, a wall or a box in the
// way is not a floor (the ground under and past it is taken).
float Planner::ground_at(const PlannerInput& in, glm::vec3 at) const {
    const float own = in.feet.y - origin_.y;
    if (!in.ground) return own;
    const glm::vec2 a(in.feet.x, in.feet.z), b(at.x + origin_.x, at.z + origin_.z);
    const int n = std::clamp(int(glm::length(b - a) / 0.3f), 1, 40);
    float g = own;
    for (int k = 1; k <= n; ++k) {
        const glm::vec2 p = glm::mix(a, b, float(k) / float(n));
        const float gk = in.ground(in.ground_user, p.x, p.y, g - own + 0.45f) - origin_.y;
        if (gk < g - 0.45f) break;              // (a drop deeper than a riser: a ledge - the target stays on this side; offline the model dived
                                                //  head first off a 2.6 m ledge toward a target on the ground below)
        g = gk;
    }
    return g;
}

// THE MODEL'S FLOOR IS AT HEIGHT 0: it reads the root's height as height over its floor (its training data stands on y = 0).
// The planner's world was fixed at the body's height where it was made, so a long flight or slope took the context and
// the targets metres under (or over) that floor - in the game, running down the beach stairway, the body flipped head
// over heels and crawled (2026-12-11, agent "mbcheck"; offline: 60 treads down at a run, the trunk's tilt from upright
// mean 49 / max 165 degrees). Every call now moves the planner's world up or down so that its context stands at 0
// (called only with no call in flight: what is in the buffer moves with it).
void Planner::floor_at(float g) {
    if (std::abs(g) < 1e-4f) return;
    for (Frame& fr : buf_) fr.l[0].t.y -= g;
    for (Frame& fr : old_) fr.l[0].t.y -= g;
    origin_.y += g;
    last_ground_ -= g;
}

namespace {
// the token count (and its bit) for a call whose target window begins `seconds` after its context: a call writes 4 x tokens - 6
// frames and its last 4 are the target (measured offline: the vault's crossing pose came 0.1 - 0.2 s early when the target
// was taken for the call's end)
uint32_t tokens_for(double seconds) {
    const int n = std::clamp(int(std::lround((seconds * kHz + 10.0) / 4.0)), 6, 16);
    return 1u << (n - 6);
}
float yaw_of(glm::vec2 d) { return std::atan2(d.x, -d.y); }
}  // namespace

void Planner::request(const PlannerInput& in, std::span<const glm::mat4> shown_model) {
    Job j;
    j.seq = ++seq_;
    // the context: the buffer from a little ahead of now (the call takes tens of ms), else the pose now (a cold start)
    const bool warm = context(j, in, shown_model, now_ + lead(), false);
    cold_next_ = false;
    const float floor_g = warm ? last_ground_ : in.feet.y - origin_.y;      // (the context's ground becomes the model's floor)
    floor_at(floor_g);
    for (size_t k = 0; k < j.ctx.size(); k += kJoints) j.ctx[k].t.y -= floor_g;
    // the target
    const glm::vec2 vw = glm::length(glm::vec2(in.desired_velocity.x, in.desired_velocity.z)) > 0.1f
                       ? glm::vec2(in.desired_velocity.x, in.desired_velocity.z) : glm::vec2(in.velocity.x, in.velocity.z);
    const glm::vec3 f(std::sin(in.facing_yaw), 0.0f, -std::cos(in.facing_yaw)), r(std::cos(in.facing_yaw), 0.0f, std::sin(in.facing_yaw));
    const glm::vec2 vl(vw.x * r.x + vw.y * r.z, vw.x * f.x + vw.y * f.z);
    float ground = in.feet.y - origin_.y;
    const glm::vec3 feet = in.feet - origin_;
    const Window* w = nullptr;
    glm::vec3 at = feet;
    float yaw = in.facing_yaw;
    if (in.seat.active && !in.seat.leaving && in.seat.kind <= 1 && (w = pick(glm::vec2(0.0f), false, in.seat.kind)) != nullptr) {
        at = in.seat.pos - origin_;
        yaw = in.seat.yaw;
    } else {
        const float lead = float(j.t_start - now_);
        const bool moving = glm::length(vw) > 0.3f;
        at = feet + glm::vec3(vw.x, 0.0f, vw.y) * (lead + (moving ? kAhead : 0.15f));
        if (in.seat.active && in.seat.leaving) { at = in.seat.pos - origin_ + glm::vec3(std::sin(in.seat.yaw), 0.0f, -std::cos(in.seat.yaw)) * 0.45f; yaw = in.seat.yaw; }
        else {
            // (a call's ground at most kGroundStep from its context's: on the beach stairway at a run the target 1 s ahead was 2.3 m
            //  lower or higher and the model DIVED down and crawled up the flight, the body flat over the treads - the in-game run;
            //  the model does not know stairs. Its world may then lag the body's height on a long flight: the hook's hips band
            //  holds the hips at the matcher's height, the feet's ground fit puts the feet on the treads)
            const float base = warm ? last_ground_ : in.feet.y - origin_.y;
            ground = std::clamp(ground_at(in, at), base - kGroundStep, base + kGroundStep);
        }
        w = pick(vl, in.crouch > 0.5f, -1);
        // moving, the target is kAhead past the context's end: the model may only take about that long to get there
        // (frames = 4 x tokens - 6; 1.0 s = 30 frames: 8 - 10 tokens), or it walks slower or faster than the body goes
        if (moving && !in.seat.active) {
            const int n = std::clamp(int(std::lround((kAhead * kHz + 7.0) / 4.0)), 7, 15);
            j.tokens = (7u << (n - 1 - 6)) & 0x7FFu;
        }
    }
    if (!w) return;
    if (static const bool kDbg = std::getenv("VIBE_DEBUG_MBRICKS") != nullptr; kDbg)      // VIBE_DEBUG_MBRICKS=1: every call of the player's MotionBricks planner on stderr (wish, the target window picked)
        std::fprintf(stderr, "[mbricks] t %.2f (continues at %.2f) wish %.2f %.2f crouch %d seat %d -> window v %.2f %.2f crouch %d idle %d seat %d hips %.2f ground %+.2f clip %s at %.1f\n", now_, j.t_start, vl.x, vl.y, int(in.crouch > 0.5f), int(in.seat.active), w->v.x, w->v.y, int(w->crouch), int(w->idle), w->seat, w->f[0][0].t.y, ground - (in.feet.y - origin_.y), w->clip >= 0 ? set_.runtime->clip(w->clip).name.c_str() : "-", double(w->at));
    // the window's hips go where the body is: the window's frame-0 hips at `at` (the window's own sway kept)
    place(*w, at, yaw, ground, j.tgt);
    last_ground_ = ground;
    last_req_ = now_;
    last_v_ = vw;
    last_yaw_ = in.facing_yaw;
    last_crouch_ = in.crouch > 0.5f;
    last_seat_ = in.seat.active;
    last_leave_ = in.seat.leaving;
    submit(std::move(j));
}

// JUMPING: the model has no air control - the flight is the matcher's (its air pose follows the controller's vertical speed:
// anim/airborne.h). The LANDING is asked for before the feet touch down: the context is the pose on screen moved to where
// the feet will touch, falling at the speed they will have; the motion starts at the predicted touchdown. Its target reads
// the fall: from the game's own jump or a low drop (under kHardLanding) the run or the stand as wished; from about 2.2 m the
// landing clip's deepest pose (knees bent, hands low); from about 4 m a crouch. The animator's landing dip (by the impact)
// comes on top, as for the matcher.
void Planner::request_landing(const PlannerInput& in, std::span<const glm::mat4> shown_model) {
    Job j;
    j.seq = ++seq_;
    floor_at(in.air.land_at.y - origin_.y);              // (the ground it lands on: the model's floor)
    const glm::vec3 lv = in.air.land_velocity;
    std::array<Transform, kJoints> now_pose;
    glm::mat4 wm = in.world_from_model;
    wm[3] += glm::vec4(in.air.land_at - in.feet - origin_, 0.0f);
    to_request(table_, shown_model, wm, now_pose);
    for (int k = 0; k < 4; ++k) {
        std::array<Transform, kJoints> p = now_pose;
        p[0].t -= lv * float(3 - k) / float(kHz);
        j.ctx.insert(j.ctx.end(), p.begin(), p.end());
    }
    j.t_start = now_ + double(in.air.time_to_contact);
    land_until_ = j.t_start + 0.9;
    const float impact = std::max(0.0f, -lv.y);
    const glm::vec2 vh(lv.x, lv.z);
    const glm::vec2 vw = glm::length(glm::vec2(in.desired_velocity.x, in.desired_velocity.z)) > 0.1f ? glm::vec2(in.desired_velocity.x, in.desired_velocity.z) : vh;
    const glm::vec3 f(std::sin(in.facing_yaw), 0.0f, -std::cos(in.facing_yaw)), r(std::cos(in.facing_yaw), 0.0f, std::sin(in.facing_yaw));
    const glm::vec2 vl(vw.x * r.x + vw.y * r.z, vw.x * f.x + vw.y * f.z);
    const glm::vec3 land = in.air.land_at - origin_;
    const Window* w = nullptr;
    glm::vec3 at = land;
    const bool slow = glm::length(vw) < 3.0f;
    if (impact >= kVeryHard && slow) { w = pick(glm::vec2(0.0f), true, -1); at = land + glm::vec3(vh.x, 0.0f, vh.y) * 0.1f; j.tokens = tokens_for(0.6); }
    else if (impact >= kHardLanding && slow && have_land_) { w = &land_hard_; at = land + glm::vec3(vh.x, 0.0f, vh.y) * 0.1f; j.tokens = tokens_for(0.6); }
    else {
        w = pick(vl, in.crouch > 0.5f, -1);
        const bool moving = glm::length(vw) > 0.3f;
        at = land + glm::vec3(vw.x, 0.0f, vw.y) * (moving ? kAhead : 0.15f);
        j.tokens = moving ? tokens_for(kAhead) : 0x7FFu;
    }
    if (!w) return;
    place(*w, at, in.facing_yaw, land.y, j.tgt);
    last_ground_ = land.y;
    ++stats_.landings;
    if (static const bool kDbg = std::getenv("VIBE_DEBUG_MBRICKS") != nullptr; kDbg)
        std::fprintf(stderr, "[mbricks] t %.2f landing at %.2f (in %.2f s), impact %.1f m/s -> %s\n", now_, j.t_start, double(in.air.time_to_contact), double(impact), w == &land_hard_ ? "the landing clip's deep pose" : w->crouch ? "a crouch" : "the wish");
    last_req_ = now_;
    last_v_ = vw;
    last_yaw_ = in.facing_yaw;
    last_crouch_ = in.crouch > 0.5f;
    submit(std::move(j));
}

// VAULTING (game/vault.h): two keys, the repo's way for its vault (poses of a vault clip placed over the obstacle): the
// clip's CROSSING pose (a hand on the top, the legs swung over) over the box's middle at the time the path is there, its
// hips raised or lowered by the box's height against the clip's; then the clip's run-on pose kVaultLandAfter later on the
// far side. Each a call (a call writes 0.6 - 1.9 s: the vault begins at least 0.7 s before its crossing - game/vault.h).
void Planner::request_vault_key(const PlannerInput& in, std::span<const glm::mat4> shown_model) {
    const VaultIn& v = vault_;
    const double t_cross = vault_t0_ + 0.5 * double(v.near_d + v.far_d) / double(std::max(v.speed, 0.1f));
    const float yaw = yaw_of(v.dir);
    Job j;
    j.seq = ++seq_;
    floor_at(v.feet0.y - origin_.y);                     // (the ground the vault began on: the model's floor - the buffer moves with it)
    if (vault_stage_ == 1) {
        // (a short lead: the crossing is only 0.85 s off - a call later than this joins its motion a little late, which is
        //  better than no crossing pose at all)
        context(j, in, shown_model, now_ + std::min(lead(), 0.25), false);
        const double dt = t_cross - 1.5 / kHz - j.t_start;
        if (dt < 0.45) { vault_stage_ = 2; --seq_; return; }        // (too late for the crossing: its run-on only)
        const float s = 0.5f * (v.near_d + v.far_d);
        const glm::vec3 at = v.feet0 - origin_ + glm::vec3(v.dir.x * s, 0.0f, v.dir.y * s);
        // the clip's lower foot (ankle) at its crossing was vault_clear_ up; ours is put 0.35 m over the box's top (the in-between
        // passes a little under its target: at 0.15 m the ankles went 1 - 16 cm into the top, offline)
        const float lift = v.top + 0.35f - vault_clear_;
        place(vault_cross_, at, yaw, v.feet0.y - origin_.y + lift, j.tgt);
        j.tokens = tokens_for(dt);
        ++stats_.vaults;
    } else {
        context(j, in, shown_model, now_ + lead(), buf_.size() >= 4);
        const double t_key = t_cross + kVaultLandAfter - 1.5 / kHz;
        const double dt = std::max(0.6, t_key - j.t_start);
        const float s = float(t_key - vault_t0_) * v.speed;
        const glm::vec3 at = v.feet0 - origin_ + glm::vec3(v.dir.x * s, 0.0f, v.dir.y * s);
        last_ground_ = std::clamp(ground_at(in, at), v.feet0.y - origin_.y - kGroundStep, v.feet0.y - origin_.y + kGroundStep);
        place(vault_land_, at, yaw, last_ground_, j.tgt);
        j.tokens = tokens_for(dt);
    }
    if (static const bool kDbg = std::getenv("VIBE_DEBUG_MBRICKS") != nullptr; kDbg)
        std::fprintf(stderr, "[mbricks] t %.2f vault %d key %d: continues at %.2f, crossing at %.2f, tokens mask %x\n", now_, v.seq, vault_stage_, j.t_start, t_cross, j.tokens);
    vault_stage_ = vault_stage_ == 1 ? 2 : 0;
    last_req_ = now_;
    last_v_ = glm::vec2(v.dir.x, v.dir.y) * v.speed;
    last_yaw_ = in.facing_yaw;
    submit(std::move(j));
}

// ---- the frame ----

const BaseOverride* Planner::tick(const PlannerInput& in, std::span<const glm::mat4> shown_model) {
    const double t_in = ms_now();
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    now_ += dt;
    if ((in.allowed || in.preload) && !started_) start();
    stats_.state = PlannerStats::State(state_.load());
    if (stats_.state == PlannerStats::Failed && stats_.why.empty()) { std::lock_guard<std::mutex> lk(mu_); stats_.why = why_; }
    stats_.load_ms = load_ms_; stats_.warm_ms = warm_ms_;
    if (in_flight_) {                                       // a finished call: into the buffer
        Result r;
        bool got = false;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (have_result_) { r = std::move(result_); have_result_ = false; got = true; }
        }
        if (got) { in_flight_ = false; splice(r); }
    }
    const bool ready = stats_.state == PlannerStats::Ready;
    // the planner's world: near the body (floats), moved with it
    if (!have_origin_ || in.teleported || glm::length(in.feet - origin_) > 400.0f) {
        const glm::vec3 o = in.feet;
        if (have_origin_ && !in.teleported)
            { for (Frame& fr : buf_) fr.l[0].t -= o - origin_; for (Frame& fr : old_) fr.l[0].t -= o - origin_; last_ground_ -= o.y - origin_.y; }
        else { buf_.clear(); w_ = 0.0f; }
        origin_ = o;
        have_origin_ = true;
    }
    if (!in.air.active) land_req_ = false;
    if (!in.allowed && !land_req_) { if (w_ <= 0.0f) buf_.clear(); }      // (in the air with the landing asked for: its motion waits for the touchdown)
    // drop what is past (keeping 4 frames behind for a context)
    if (buf_.size() > 8) {
        const long past = long((now_ - t0_) * kHz) - 6;
        if (past > 0) { buf_.erase(buf_.begin(), buf_.begin() + std::min<long>(past, long(buf_.size()))); t0_ += double(past) / kHz; }
    }
    const double end = buf_.empty() ? now_ : t0_ + double(buf_.size() - 1) / kHz;
    stats_.margin = float(end - now_);
    // A VAULT (game/vault.h): its two keys instead of the wish's targets (request_vault_key)
    if (in.vault.active && in.vault.seq != vault_seen_) {
        vault_seen_ = in.vault.seq;
        if (have_vault_ && ready) { vault_ = in.vault; vault_t0_ = now_ - double(in.vault.t); vault_stage_ = 1; hold_ = false; }
    }
    const bool vaulting = in.vault.active || vault_stage_ != 0;
    // A LANDING (request_landing): asked for kLandAsk before the predicted touchdown
    if (ready && in.air.active && !in.vault.active && !land_req_ && !in_flight_ && in.air.time_to_contact < kLandAsk && in.air.time_to_contact > 0.08f) {
        land_req_ = true;
        hold_ = false;
        request_landing(in, shown_model);
    }
    // A SHARP CHANGE of the wish - a start, a stop, a new way by more than 60 degrees: the matcher (which answers within
    // 2 - 4 frames) has the body at once, the model's motion comes back when a call made after the change has started
    // (from the pose on screen, as a cold start; its buffer held the old wish). Measured why: docs/animation/motionbricks.md.
    {
        const glm::vec2 vw = glm::length(glm::vec2(in.desired_velocity.x, in.desired_velocity.z)) > 0.1f
                           ? glm::vec2(in.desired_velocity.x, in.desired_velocity.z) : glm::vec2(in.velocity.x, in.velocity.z);
        const float sp = glm::length(vw), sp0 = glm::length(last_v_);
        const bool sharp = (sp > 0.5f && sp0 > 0.5f && glm::dot(vw, last_v_) < 0.5f * sp * sp0) || (sp0 > 1.0f && sp < 0.3f) || (sp0 < 0.3f && sp > 1.0f);
        if (sharp && ready && in.allowed && !hold_ && seq_ > 0 && !vaulting) {
            hold_ = true;
            hold_seq_ = seq_ + 1;                            // (the next call: made after the change - one in flight was made before it)
            ++stats_.handovers;
            cold_next_ = true;                               // (the next call starts from the pose on screen - the matcher's, already turning;
                                                             //  the buffer is still SAMPLED while the weight goes out: until 2026-12-11 it was
                                                             //  cleared here and the fading pose stood frozen - the legs stopped mid-stride)
            if (!in_flight_) last_req_ = -1e9;               // (ask now)
        }
    }
    // ask again?
    if (ready && in.allowed && !in_flight_ && vault_stage_ != 0) request_vault_key(in, shown_model);
    else if (ready && in.allowed && !in_flight_) {
        const glm::vec2 vw = glm::length(glm::vec2(in.desired_velocity.x, in.desired_velocity.z)) > 0.1f
                           ? glm::vec2(in.desired_velocity.x, in.desired_velocity.z) : glm::vec2(in.velocity.x, in.velocity.z);
        const float sp = glm::length(vw), sp0 = glm::length(last_v_);
        bool changed = std::abs(sp - sp0) > 0.6f || (in.crouch > 0.5f) != last_crouch_ || in.seat.active != last_seat_ || in.seat.leaving != last_leave_;
        if (sp > 0.5f && sp0 > 0.5f && std::acos(std::clamp(glm::dot(vw, last_v_) / (sp * sp0), -1.0f, 1.0f)) > 0.35f) changed = true;
        if (std::abs(wrap(in.facing_yaw - last_yaw_)) > (sp > 0.5f ? 0.35f : 0.6f)) changed = true;
        if (vaulting) changed = false;      // (the vault's keys hold until it is over)
        if (stats_.margin < float(lead()) + kLow || (changed && now_ - last_req_ > 0.2) || (hold_ && hold_seq_ == seq_ + 1)) request(in, shown_model);
    }
    // this frame's pose
    std::array<Transform, kJoints> pose;
    glm::vec4 con(0.0f);
    // (sampled also while the weight goes out - a hand-over, the air: a frozen pose fading out read as a leg flicked)
    const bool sampled = ready && (in.allowed || w_ > 0.0f) && sample(now_, pose, con);
    const bool have = sampled && in.allowed && !hold_ && now_ >= hold_from_;
    if (in.allowed && ready && !have && !hold_ && now_ >= hold_from_ && w_ > 0.0f) ++stats_.late;
    w_ = have ? std::min(1.0f, w_ + dt / kRampIn) : std::max(0.0f, w_ - dt / kRampOut);
    stats_.weight = w_;
    if (w_ <= 0.0f || !sampled) {
        stats_.tick_us = float((ms_now() - t_in) * 1000.0);
        if (w_ <= 0.0f) return nullptr;
        out_.weight = w_;              // (going out with nothing buffered for now: the last pose made, fading)
        return &out_;
    }
    const size_t J = size_t(set_.runtime->skeleton().size());
    out_local_.resize(J);
    out_mapped_.assign(J, 0);
    glm::mat4 wm = in.world_from_model;
    wm[3] -= glm::vec4(origin_, 0.0f);
    to_canonical(table_, pose, glm::inverse(wm), canon_parents_, out_local_, out_mapped_);
    // the model's body kept over the body's origin (its path and the player's drift apart between calls)
    Transform& hips = out_local_[size_t(table_.canon_hips)];
    const glm::vec2 h(hips.t.x, hips.t.z);
    const float slack = in.seat.active ? 0.45f : kHipsSlack;      // (a seat: the body's origin stands 0.30 m in front of where the hips go)
    if (glm::length(h) > slack) { const glm::vec2 c = h * (slack / glm::length(h)); hips.t.x = c.x; hips.t.z = c.y; }
    // THE ARM GUARD (2026-12-11, step 2): the model's in-between can swing an arm far up - a strafe at the run (4 m/s sideways,
    // faster than any side-step target: 2.2 m/s) put both upper arms at 110 - 150 degrees from hanging in the offline run,
    // over the head. Outside a vault or a seat an upper arm is held at most kArmGuard from hanging, turned down in its own
    // swing plane (the forearm and the hand go with it).
    if (!in.vault.active && vault_stage_ == 0 && !in.seat.active) {
        for (const ArmGuard& a : arm_) {
            if (a.arm < 0 || !out_mapped_[size_t(a.arm)]) continue;
            glm::quat gp(1.0f, 0.0f, 0.0f, 0.0f);       // (the arm's parent in model space: the chain from the root)
            for (int p = canon_parents_[size_t(a.arm)]; p >= 0; p = canon_parents_[size_t(p)]) gp = out_local_[size_t(p)].r * gp;
            const glm::quat ga = gp * out_local_[size_t(a.arm)].r;
            const glm::vec3 d = glm::normalize(ga * a.bone);
            const float lift = std::acos(std::clamp(-d.y, -1.0f, 1.0f));
            if (lift <= kArmGuard) continue;
            const glm::vec3 axis = glm::cross(d, glm::vec3(0.0f, -1.0f, 0.0f));
            if (glm::length(axis) < 1e-4f) continue;
            const glm::quat down = glm::angleAxis(lift - kArmGuard, glm::normalize(axis));
            out_local_[size_t(a.arm)].r = glm::normalize(glm::inverse(gp) * down * ga);
            ++stats_.arm_guarded;
        }
    }
    out_.local = out_local_;
    out_.mapped = out_mapped_;
    out_.weight = w_;
    // (walking, the hips within 0.12 m under and 0.10 m over the matcher's height - stairs: anim/mbricks_hook.h; free over a
    //  box, in a landing, on a seat, crouching)
    const bool free_hips = in.vault.active || vault_stage_ != 0 || now_ < land_until_ || in.seat.active || in.crouch > 0.3f;
    out_.hips_below = free_hips ? 1e9f : 0.12f;
    out_.hips_above = free_hips ? 1e9f : 0.10f;
    out_.contact[0] = std::max(con.x, con.y) > 0.5f;
    out_.contact[1] = std::max(con.z, con.w) > 0.5f;
    stats_.tick_us = float((ms_now() - t_in) * 1000.0);
    return &out_;
}

}  // namespace vibe::anim::mbricks
