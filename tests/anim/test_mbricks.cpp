// MotionBricks at the model's edge (anim/mbricks_table.h) and the planner's fallback (anim/mbricks_planner.h).
// The model itself is not needed: the planner is given a stand-in generator.
#include "anim/character_animator.h"
#include "anim/mbricks_hook.h"
#include "anim/mbricks_planner.h"
#include "anim/mbricks_policy.h"
#include "anim/mbricks_table.h"
#include "anim/runtime.h"

#include <catch2/catch_test_macros.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>
#include <string>
#include <vector>

using namespace vibe;
using namespace vibe::anim;

namespace {
bool load_set(AnimationSet& set) {
    std::string why;
    if (!set.load((std::string(VIBE_SOURCE_DIR) + "/assets/character/soldier.qanim").c_str(), &why)) {
        WARN("assets/character/soldier.qanim not loaded (" << why << "): skipped");
        return false;
    }
    return true;
}
float angle(glm::quat a, glm::quat b) { return 2.0f * std::acos(std::min(1.0f, std::abs(glm::dot(glm::normalize(a), glm::normalize(b))))); }
}  // namespace

TEST_CASE("mbricks table: unit turns, the model's 30 joints in parent order, five made joints", "[anim][mbricks]") {
    int made = 0;
    for (int i = 0; i < mbricks::kJoints; ++i) {
        REQUIRE(mbricks::kParents[i] < i);
        if (i == 0) REQUIRE(mbricks::kParents[i] == -1);
    }
    REQUIRE(std::string(mbricks::kSomaNames[mbricks::kLeftLeg]) == "LeftLeg");
    REQUIRE(std::string(mbricks::kSomaNames[mbricks::kRightLeg]) == "RightLeg");
    AnimationSet set;
    if (!load_set(set)) return;
    const IAnimationRuntime& rt = *set.runtime;
    const int J = rt.skeleton().size();
    std::vector<Transform> local(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    auto ctx = rt.create_context(1);
    rt.rest_pose(local);
    local[0] = Transform{};
    rt.local_to_model(*ctx, local, model);
    mbricks::Table t;
    std::string why;
    REQUIRE(mbricks::make_table(rt.skeleton(), model, t, &why));
    for (int i = 0; i < mbricks::kJoints; ++i) {
        CHECK(std::abs(glm::length(t.turn[size_t(i)]) - 1.0f) < 1e-4f);
        if (t.canon[size_t(i)] < 0) ++made;
    }
    CHECK(made == 5);
    // the model's heading of the rest pose is the canonical facing (forward -z: game yaw 0)
    std::array<Transform, mbricks::kJoints> w;
    mbricks::request_fk(t.reference, w);
    CHECK(std::abs(mbricks::request_yaw(w)) < 0.05f);
    // the rest pose's Hips in the model's frame are upright (SOMA's spine runs along its hips' +x: up)
    CHECK(glm::dot(w[0].r * glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)) > 0.95f);
}

TEST_CASE("mbricks table: canonical -> model -> canonical gives the pose back, in any body frame", "[anim][mbricks][asset]") {
    AnimationSet set;
    if (!load_set(set)) return;
    const IAnimationRuntime& rt = *set.runtime;
    const int J = rt.skeleton().size();
    std::vector<Transform> local(static_cast<size_t>(J)), back(static_cast<size_t>(J));
    std::vector<glm::mat4> model(static_cast<size_t>(J));
    std::vector<uint8_t> mapped(size_t(J), 0);
    auto ctx = rt.create_context(1);
    rt.rest_pose(local);
    local[0] = Transform{};
    rt.local_to_model(*ctx, local, model);
    mbricks::Table t;
    REQUIRE(mbricks::make_table(rt.skeleton(), model, t));
    const ClipId clip = rt.find_clip("walk_relaxed") >= 0 ? rt.find_clip("walk_relaxed") : 0;
    rt.sample(*ctx, 0, clip, 0.7f, local);
    local[0] = Transform{};
    rt.local_to_model(*ctx, local, model);
    // the body somewhere in the world, turned and scaled as the player's is drawn
    const glm::mat4 wm = glm::translate(glm::mat4(1.0f), glm::vec3(120.0f, 31.0f, -48.0f)) *
                         glm::rotate(glm::mat4(1.0f), 2.1f, glm::vec3(0.0f, 1.0f, 0.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(1.012f));
    std::array<Transform, mbricks::kJoints> req;
    mbricks::to_request(t, model, wm, req);
    std::vector<int> parents(rt.skeleton().parents.begin(), rt.skeleton().parents.end());
    back = local;
    mbricks::to_canonical(t, req, glm::inverse(wm), parents, back, mapped);
    int n = 0;
    for (int j = 0; j < J; ++j) {
        if (!mapped[size_t(j)]) continue;
        ++n;
        CHECK(angle(back[size_t(j)].r, local[size_t(j)].r) < 1e-3f);
    }
    CHECK(n == 25);
    const int hips = t.canon_hips;
    CHECK(glm::length(back[size_t(hips)].t - local[size_t(hips)].t) < 1e-3f);
}

TEST_CASE("mbricks planner: waits for the model, blends in, falls back to motion matching when it has nothing", "[anim][mbricks][asset]") {
    AnimationSet set;
    if (!load_set(set)) return;
    bool fail = false;
    int calls = 0;
    // a stand-in model: holds the last context pose, then moves to the first target over 24 frames
    auto gen = [&](std::span<const Transform> c, std::span<const Transform> tg, uint32_t, std::vector<Transform>& out, std::vector<glm::vec4>& con) {
        ++calls;
        if (fail) return false;
        out.clear();
        for (int f = 0; f < 24; ++f)
            for (int j = 0; j < mbricks::kJoints; ++j) {
                const Transform& a = c[size_t(3 * mbricks::kJoints + j)];
                const Transform& b = tg[size_t(j)];
                const float k = float(f) / 23.0f;
                out.push_back(Transform{ glm::mix(a.t, b.t, k), glm::normalize(glm::slerp(a.r, glm::dot(a.r, b.r) < 0.0f ? -b.r : b.r, k)) });
            }
        con.assign(24, glm::vec4(1.0f));
        return true;
    };
    mbricks::Planner p(set, gen, true);
    const IAnimationRuntime& rt = *set.runtime;
    std::vector<Transform> local(static_cast<size_t>(rt.skeleton().size()));
    std::vector<glm::mat4> shown(local.size());
    auto ctx = rt.create_context(1);
    rt.rest_pose(local);
    local[0] = Transform{};
    rt.local_to_model(*ctx, local, shown);
    mbricks::PlannerInput in;
    in.dt = 1.0f / 60.0f;
    in.feet = glm::vec3(10.0f, 2.0f, 5.0f);
    in.world_from_model = glm::translate(glm::mat4(1.0f), in.feet);
    // not allowed: nothing, and the model is not even loaded
    CHECK(p.tick(in, shown) == nullptr);
    CHECK(p.stats().state == mbricks::PlannerStats::Off);
    // allowed: ready, a call, and the weight comes up over a quarter of a second (a blend, never a jump)
    in.allowed = true;
    const BaseOverride* o = p.tick(in, shown);
    CHECK(p.stats().state == mbricks::PlannerStats::Ready);
    CHECK(calls == 1);
    REQUIRE(o != nullptr);
    CHECK(o->weight > 0.0f);
    CHECK(o->weight < 0.2f);
    for (int k = 0; k < 30; ++k) o = p.tick(in, shown);
    REQUIRE(o != nullptr);
    CHECK(o->weight == 1.0f);
    int mapped = 0;
    for (uint8_t m : o->mapped) mapped += m;
    CHECK(mapped == 25);
    // the model fails from now on: once the buffer is used up the weight goes down and motion matching has the body
    fail = true;
    for (int k = 0; k < 200; ++k) o = p.tick(in, shown);
    CHECK(o == nullptr);
    CHECK(p.stats().weight == 0.0f);
    // and back: a working model blends in again
    fail = false;
    for (int k = 0; k < 40; ++k) o = p.tick(in, shown);
    REQUIRE(o != nullptr);
    CHECK(o->weight == 1.0f);
    // not allowed any more (a seat, a car, the air): out within the ramp
    in.allowed = false;
    for (int k = 0; k < 20; ++k) o = p.tick(in, shown);
    CHECK(o == nullptr);
}

TEST_CASE("mbricks planner: threads for GGML", "[anim][mbricks]") {
    CHECK(mbricks::Planner::default_threads() >= 1u);
    CHECK(mbricks::Planner::default_threads() <= 4u);
}

TEST_CASE("mbricks planner: a sharp change of the wish goes to motion matching at once, the model comes back after", "[anim][mbricks][asset]") {
    AnimationSet set;
    if (!load_set(set)) return;
    auto gen = [&](std::span<const Transform> c, std::span<const Transform> tg, uint32_t, std::vector<Transform>& out, std::vector<glm::vec4>& con) {
        out.clear();
        for (int f = 0; f < 30; ++f)
            for (int j = 0; j < mbricks::kJoints; ++j) {
                const Transform& a = c[size_t(3 * mbricks::kJoints + j)];
                const Transform& b = tg[size_t(j)];
                const float k = float(f) / 29.0f;
                out.push_back(Transform{ glm::mix(a.t, b.t, k), glm::normalize(glm::slerp(a.r, glm::dot(a.r, b.r) < 0.0f ? -b.r : b.r, k)) });
            }
        con.assign(30, glm::vec4(1.0f));
        return true;
    };
    mbricks::Planner p(set, gen, true);
    const IAnimationRuntime& rt = *set.runtime;
    std::vector<Transform> local(static_cast<size_t>(rt.skeleton().size()));
    std::vector<glm::mat4> shown(local.size());
    auto ctx = rt.create_context(1);
    rt.rest_pose(local);
    local[0] = Transform{};
    rt.local_to_model(*ctx, local, shown);
    mbricks::PlannerInput in;
    in.dt = 1.0f / 60.0f;
    in.allowed = true;
    in.desired_velocity = in.velocity = glm::vec3(0.0f, 0.0f, -1.8f);      // forward
    const BaseOverride* o = nullptr;
    for (int k = 0; k < 60; ++k) { in.feet += in.velocity * in.dt; in.world_from_model = glm::translate(glm::mat4(1.0f), in.feet); o = p.tick(in, shown); }
    REQUIRE(o != nullptr);
    CHECK(o->weight == 1.0f);
    in.desired_velocity = glm::vec3(0.0f, 0.0f, 1.8f);                      // the S key: straight back
    o = p.tick(in, shown);
    CHECK(p.stats().handovers == 1);
    // (a synchronous stand-in answers at once: the new motion, from the pose on screen, is there in the same tick - in the
    //  game the matcher has the body for the call's time)
    const int calls_after = p.stats().calls;
    CHECK(calls_after >= 2);
    bool came_back = false;
    for (int k = 0; k < 60; ++k) { in.velocity = in.desired_velocity; o = p.tick(in, shown); if (o && o->weight == 1.0f) came_back = true; }
    CHECK(came_back);
}

// (2026-12-11, agent "mbfix": the owner's "walks like a drunk, legs flying" - docs/animation/motionbricks.md section 6d)
TEST_CASE("mbricks policy: one table - selective gives the model the vault, the landing, stairs and the seat only", "[anim][mbricks]") {
    using mbricks::Loco;
    for (int s = 0; s < int(Loco::Count); ++s) {
        CHECK_FALSE(mbricks::uses_model(Loco(s), mbricks::kOff));
        CHECK(mbricks::uses_model(Loco(s), mbricks::kAll));
        CHECK(mbricks::kPolicy[s].state == Loco(s));        // (rows in the enum's order)
    }
    for (Loco s : { Loco::Vault, Loco::Landing, Loco::Stairs, Loco::Seat }) CHECK(mbricks::uses_model(s, mbricks::kSelective));
    for (Loco s : { Loco::Idle, Loco::Walk, Loco::Run, Loco::Strafe, Loco::Backpedal, Loco::Crouch }) CHECK_FALSE(mbricks::uses_model(s, mbricks::kSelective));
    // the classifier: the wish in the facing's frame
    mbricks::LocoIn in;
    CHECK(mbricks::classify(in) == Loco::Idle);
    in.wish_fwd = 1.8f;                          CHECK(mbricks::classify(in) == Loco::Walk);
    in.wish_fwd = 4.0f;                          CHECK(mbricks::classify(in) == Loco::Run);
    in.wish_fwd = 2.8f; in.wish_right = 2.8f;    CHECK(mbricks::classify(in) == Loco::Strafe);      // (diagonal)
    in.wish_fwd = 0.0f; in.wish_right = -1.8f;   CHECK(mbricks::classify(in) == Loco::Strafe);
    in.wish_fwd = -1.8f; in.wish_right = 0.3f;   CHECK(mbricks::classify(in) == Loco::Backpedal);
    in.crouch = true;                            CHECK(mbricks::classify(in) == Loco::Crouch);
    in.stairs = true;                            CHECK(mbricks::classify(in) == Loco::Stairs);
    in.landing = true;                           CHECK(mbricks::classify(in) == Loco::Landing);
    in.vaulting = true;                          CHECK(mbricks::classify(in) == Loco::Vault);
    in.seat = true;                              CHECK(mbricks::classify(in) == Loco::Seat);
    // the gate: in at once, out only kHold after the last frame that wanted it
    mbricks::PolicyGate g;
    CHECK_FALSE(g.update(false, 0.1f));
    CHECK(g.update(true, 0.1f));
    CHECK(g.update(false, 0.25f));
    CHECK(g.update(false, 0.25f));
    CHECK_FALSE(g.update(false, 0.15f));
}

TEST_CASE("mbricks planner: a call that lands late is crossfaded in, never a jump", "[anim][mbricks][asset]") {
    AnimationSet set;
    if (!load_set(set)) return;
    std::atomic<int> calls{0}, entered{0};
    std::atomic<bool> release{false};
    // a stand-in model on the planner's own worker: the warm-up and the first call answer at once; the second waits for `release`
    // and its motion turns every joint 70 degrees away from the context after its first frame (a jump if spliced as it is)
    auto gen = [&](std::span<const Transform> c, std::span<const Transform>, uint32_t, std::vector<Transform>& out, std::vector<glm::vec4>& con) {
        const int n = calls++;
        if (n == 2) { entered = 1; while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        const glm::quat turn = glm::angleAxis(glm::radians(n == 2 ? 70.0f : 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
        out.clear();
        for (int f = 0; f < 30; ++f)
            for (int j = 0; j < mbricks::kJoints; ++j) {
                Transform t = c[size_t(3 * mbricks::kJoints + j)];
                if (f > 0 && j > 0) t.r = glm::normalize(turn * t.r);
                out.push_back(t);
            }
        con.assign(30, glm::vec4(1.0f));
        return true;
    };
    mbricks::Planner p(set, gen, false);
    const IAnimationRuntime& rt = *set.runtime;
    std::vector<Transform> local(static_cast<size_t>(rt.skeleton().size()));
    std::vector<glm::mat4> shown(local.size());
    auto ctx = rt.create_context(1);
    rt.rest_pose(local);
    local[0] = Transform{};
    rt.local_to_model(*ctx, local, shown);
    mbricks::PlannerInput in;
    in.dt = 1.0f / 60.0f;
    in.allowed = true;
    std::vector<Transform> last;
    float worst = 0.0f;
    bool late = false;
    for (int k = 0; k < 400; ++k) {
        if (entered && !release && p.stats().margin < 0.25f) release = true;      // (held until well past its start)
        const BaseOverride* o = p.tick(in, shown);
        if (o && o->weight > 0.0f && !last.empty() && o->local.size() == last.size())
            for (size_t j = 0; j < last.size(); ++j) if (o->mapped[j]) worst = std::max(worst, angle(o->local[j].r, last[j].r));
        if (o) last.assign(o->local.begin(), o->local.end()); else last.clear();
        if (p.stats().late_splices > 0) late = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(release ? 2 : 1));
        if (late && k > 300) break;
    }
    release = true;
    REQUIRE(late);
    CHECK(glm::degrees(worst) < 20.0f);                 // (spliced as it is: 70 degrees in one frame)
}

// (2026-12-12, agent "gait": "our player is drunk" again - the stairs probe took every hillside for stairs)
TEST_CASE("mbricks policy: a hill is not stairs, a flight and a really steep slope are", "[anim][mbricks]") {
    const float d = mbricks::kStairsProbe;
    auto rise = [&](float deg) { return d * std::tan(deg * 3.14159265f / 180.0f); };
    CHECK_FALSE(mbricks::stairs_ahead(0.0f, rise(11.0f)));       // (the old 0.12 m: an 11-degree hillside was "stairs")
    CHECK_FALSE(mbricks::stairs_ahead(5.0f, 5.0f - rise(18.0f)));    // (down a steep hill: still the matcher's walk)
    CHECK(mbricks::stairs_ahead(0.0f, 2.0f * 0.18f));                // (two treads of a flight within the probe)
    CHECK(mbricks::stairs_ahead(1.0f, 1.0f - 2.0f * 0.17f));         // (down a flight)
    CHECK(mbricks::stairs_ahead(0.0f, rise(28.0f)));
}
