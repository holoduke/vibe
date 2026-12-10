// The MotionBricks planner (anim/mbricks_planner.h).
#include "anim/mbricks_planner.h"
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
constexpr float  kRampIn = 0.25f, kRampOut = 0.12f;      // seconds of the blend in / out
constexpr float  kLow = 0.30f;               // ask again when less than this much is buffered past the lead
constexpr float  kHipsSlack = 0.30f;         // the model's hips kept within this of the body's origin (m)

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

Planner::Planner(const AnimationSet& set, std::string model_dir, unsigned threads)
    : set_(set), dir_(std::move(model_dir)), threads_(std::max(1u, threads)) {}

Planner::Planner(const AnimationSet& set, GenerateFn gen, bool synchronous)
    : set_(set), gen_(std::move(gen)), sync_(synchronous) {}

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

    // THE TARGETS: windows of 4 frames (30 Hz) cut from our own clips, every 0.4 s.
    windows_.clear();
    auto cut = [&](ClipId id, float t, int seat, uint32_t tags) {
        Window w;
        std::array<Transform, kJoints> wl;
        for (int k = 0; k < 4; ++k) {
            rt.sample(*ctx, 0, id, t + float(k) / float(kHz), local);
            rt.local_to_model(*ctx, local, model);
            to_request(table_, model, glm::mat4(1.0f), w.f[size_t(k)]);
        }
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
        windows_.push_back(w);
        if (w.crouch) ++stats_.windows_crouch;
    };
    // (the plain styles only: the database also holds 100STYLE's character styles - arms up, hands on the hips - and a
    //  target pose from one of those puts that arm into a plain walk)
    auto plain = [&](const std::string& n) {
        for (const char* p : { "Neutral_", "Crouched_", "cmu_", "hy_" }) if (n.rfind(p, 0) == 0) return true;
        return false;
    };
    bool any_plain = false;
    for (const MotionRange& r : set_.db.ranges()) any_plain = any_plain || plain(rt.clip(r.clip).name);
    for (const MotionRange& r : set_.db.ranges()) {
        if ((r.tags & (kTagLocomotion | kTagCrouch | kTagIdle)) == 0 || (r.tags & (kTagJump | kTagAction)) != 0) continue;
        if (any_plain && !plain(rt.clip(r.clip).name)) continue;
        const float dur = rt.clip(r.clip).duration;
        for (float t = 0.3f; t + 0.4f < dur && windows_.size() < 4000; t += 0.4f) cut(r.clip, t, -1, r.tags);
    }
    // seated poses, one clip a seat kind (0 chair, 1 bar stool): the middle of the seated loop
    const char* seat_clip[2] = { "sit_idle", "bar_sit" };
    for (int k = 0; k < 2; ++k)
        if (const ClipId id = rt.find_clip(seat_clip[k]); id >= 0) cut(id, 0.5f * rt.clip(id).duration, k, 0);
    stats_.windows = windows_.size();
    if (windows_.empty()) { if (why) *why = "no clip to cut targets from"; return false; }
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

void Planner::request(const PlannerInput& in, std::span<const glm::mat4> shown_model) {
    Job j;
    j.seq = ++seq_;
    // the context: the buffer from a little ahead of now (the call takes tens of ms), else the pose now (a cold start)
    const double want = now_ + lead();
    const long e = std::lround((want - t0_) * kHz);
    if (buf_.size() >= 4 && e >= 3 && size_t(e) < buf_.size()) {
        for (long k = e - 3; k <= e; ++k) j.ctx.insert(j.ctx.end(), buf_[size_t(k)].l.begin(), buf_[size_t(k)].l.end());
        j.t_start = t0_ + double(e) / kHz;
    } else {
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
    }
    // the target
    const glm::vec2 vw = glm::length(glm::vec2(in.desired_velocity.x, in.desired_velocity.z)) > 0.1f
                       ? glm::vec2(in.desired_velocity.x, in.desired_velocity.z) : glm::vec2(in.velocity.x, in.velocity.z);
    const glm::vec3 f(std::sin(in.facing_yaw), 0.0f, -std::cos(in.facing_yaw)), r(std::cos(in.facing_yaw), 0.0f, std::sin(in.facing_yaw));
    const glm::vec2 vl(vw.x * r.x + vw.y * r.z, vw.x * f.x + vw.y * f.z);
    const float ground = in.feet.y - origin_.y;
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
        std::fprintf(stderr, "[mbricks] t %.2f (continues at %.2f) wish %.2f %.2f crouch %d seat %d -> window v %.2f %.2f crouch %d idle %d seat %d hips %.2f\n", now_, j.t_start, vl.x, vl.y, int(in.crouch > 0.5f), int(in.seat.active), w->v.x, w->v.y, int(w->crouch), int(w->idle), w->seat, w->f[0][0].t.y);
    // the window's hips go where the body is: the window's frame-0 hips at `at` (the window's own sway kept)
    place(*w, at, yaw, ground, j.tgt);
    last_req_ = now_;
    last_v_ = vw;
    last_yaw_ = in.facing_yaw;
    last_crouch_ = in.crouch > 0.5f;
    last_seat_ = in.seat.active;
    last_leave_ = in.seat.leaving;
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

// ---- the frame ----

const BaseOverride* Planner::tick(const PlannerInput& in, std::span<const glm::mat4> shown_model) {
    const double t_in = ms_now();
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    now_ += dt;
    if (in.allowed && !started_) start();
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
            for (Frame& fr : buf_) fr.l[0].t -= o - origin_;
        else { buf_.clear(); w_ = 0.0f; }
        origin_ = o;
        have_origin_ = true;
    }
    if (!in.allowed) { if (w_ <= 0.0f) buf_.clear(); }
    // drop what is past (keeping 4 frames behind for a context)
    if (buf_.size() > 8) {
        const long past = long((now_ - t0_) * kHz) - 6;
        if (past > 0) { buf_.erase(buf_.begin(), buf_.begin() + std::min<long>(past, long(buf_.size()))); t0_ += double(past) / kHz; }
    }
    const double end = buf_.empty() ? now_ : t0_ + double(buf_.size() - 1) / kHz;
    stats_.margin = float(end - now_);
    // A SHARP CHANGE of the wish - a start, a stop, a new way by more than 60 degrees: the matcher (which answers within
    // 2 - 4 frames) has the body at once, the model's motion comes back when a call made after the change has started
    // (from the pose on screen, as a cold start; its buffer held the old wish). Measured why: docs/animation/motionbricks.md.
    {
        const glm::vec2 vw = glm::length(glm::vec2(in.desired_velocity.x, in.desired_velocity.z)) > 0.1f
                           ? glm::vec2(in.desired_velocity.x, in.desired_velocity.z) : glm::vec2(in.velocity.x, in.velocity.z);
        const float sp = glm::length(vw), sp0 = glm::length(last_v_);
        const bool sharp = (sp > 0.5f && sp0 > 0.5f && glm::dot(vw, last_v_) < 0.5f * sp * sp0) || (sp0 > 1.0f && sp < 0.3f) || (sp0 < 0.3f && sp > 1.0f);
        if (sharp && ready && in.allowed && !hold_ && seq_ > 0) {
            hold_ = true;
            hold_seq_ = seq_ + 1;                            // (the next call: made after the change - one in flight was made before it)
            ++stats_.handovers;
            buf_.clear();                                    // (the next call starts from the pose on screen - the matcher's, already turning)
            if (!in_flight_) last_req_ = -1e9;               // (ask now)
        }
    }
    // ask again?
    if (ready && in.allowed && !in_flight_) {
        const glm::vec2 vw = glm::length(glm::vec2(in.desired_velocity.x, in.desired_velocity.z)) > 0.1f
                           ? glm::vec2(in.desired_velocity.x, in.desired_velocity.z) : glm::vec2(in.velocity.x, in.velocity.z);
        const float sp = glm::length(vw), sp0 = glm::length(last_v_);
        bool changed = std::abs(sp - sp0) > 0.6f || (in.crouch > 0.5f) != last_crouch_ || in.seat.active != last_seat_ || in.seat.leaving != last_leave_;
        if (sp > 0.5f && sp0 > 0.5f && std::acos(std::clamp(glm::dot(vw, last_v_) / (sp * sp0), -1.0f, 1.0f)) > 0.35f) changed = true;
        if (std::abs(wrap(in.facing_yaw - last_yaw_)) > (sp > 0.5f ? 0.35f : 0.6f)) changed = true;
        if (stats_.margin < float(lead()) + kLow || (changed && now_ - last_req_ > 0.2) || (hold_ && hold_seq_ == seq_ + 1)) request(in, shown_model);
    }
    // this frame's pose
    std::array<Transform, kJoints> pose;
    glm::vec4 con(0.0f);
    const bool have = ready && in.allowed && !hold_ && now_ >= hold_from_ && sample(now_, pose, con);
    if (in.allowed && ready && !have && !hold_ && now_ >= hold_from_ && w_ > 0.0f) ++stats_.late;
    w_ = have ? std::min(1.0f, w_ + dt / kRampIn) : std::max(0.0f, w_ - dt / kRampOut);
    stats_.weight = w_;
    if (w_ <= 0.0f || !have) {
        stats_.tick_us = float((ms_now() - t_in) * 1000.0);
        if (w_ <= 0.0f) return nullptr;
        out_.weight = w_;              // (going out: the last pose made, fading)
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
    out_.local = out_local_;
    out_.mapped = out_mapped_;
    out_.weight = w_;
    out_.contact[0] = std::max(con.x, con.y) > 0.5f;
    out_.contact[1] = std::max(con.z, con.w) > 0.5f;
    stats_.tick_us = float((ms_now() - t_in) * 1000.0);
    return &out_;
}

}  // namespace vibe::anim::mbricks
