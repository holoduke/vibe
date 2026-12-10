// The posture of the body seen from outside (anim/posture.h, CharacterAnimator::posture_steady, the trunk's
// lean in pelvis_and_warp, the rifle following the chest in arms) and the cook's cutting of sideways gallops
// (raw_clip.h gallop_free_spans). Pure helpers first; then the real asset, skipped when it is not there.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "anim/character_animator.h"
#include "anim/offline/raw_clip.h"
#include "anim/posture.h"
#include "fixtures.h"
#include "game/player.h"

#include <algorithm>
#include <cmath>

using namespace vibe;
using namespace vibe::anim;
using namespace vibe::anim::offline;
using Catch::Matchers::WithinAbs;

TEST_CASE("posture: the trunk's lean grows with the pace, less going sideways or backward", "[anim][posture]") {
    const TrunkLean p;
    CHECK(trunk_lean_target(p, 0.0f, 0.0f) == 0.0f);
    CHECK_THAT(trunk_lean_target(p, p.walk_speed, p.walk_speed), WithinAbs(p.walk, 1e-5));
    CHECK_THAT(trunk_lean_target(p, p.run_speed, p.run_speed), WithinAbs(p.run, 1e-5));
    CHECK_THAT(trunk_lean_target(p, p.sprint_speed, p.sprint_speed), WithinAbs(p.sprint, 1e-5));
    float last = 0.0f;
    for (float s = 0.25f; s < 8.0f; s += 0.25f) {                 // never less at a faster pace, and capped
        const float l = trunk_lean_target(p, s, s);
        CHECK(l >= last);
        CHECK(l < 0.3f);
        last = l;
    }
    CHECK_THAT(trunk_lean_target(p, 4.0f, 0.0f), WithinAbs(p.run * p.side_share, 1e-5));        // sideways
    CHECK_THAT(trunk_lean_target(p, 4.0f, -4.0f), WithinAbs(p.run * p.side_share, 1e-5));       // backward
}

TEST_CASE("posture: the high pass keeps a gait's swing and lets a held turn go", "[anim][posture]") {
    const float dt = 1.0f / 60.0f;
    // a held turn: after a second nothing of it is left in the fast part
    glm::quat lp(1.0f, 0.0f, 0.0f, 0.0f);
    const glm::quat held = quat_yaw(0.5f);
    glm::quat h{};
    for (int i = 0; i < 60; ++i) h = high_pass(lp, held, dt, 0.25f);
    CHECK(std::abs(yaw_of_turn(h)) < 0.01f);
    // a swing of 0.2 rad at 1.5 Hz (a stride): most of it is in the fast part
    lp = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    float top = 0.0f;
    for (int i = 0; i < 240; ++i) {
        const float a = 0.2f * std::sin(6.2831853f * 1.5f * float(i) * dt);
        h = high_pass(lp, quat_yaw(a), dt, 0.25f);
        if (i > 120) top = std::max(top, std::abs(yaw_of_turn(h)));
    }
    CHECK(top > 0.15f);
    CHECK(top < 0.21f);
    // a share of a turn, the short way round
    CHECK_THAT(yaw_of_turn(turn_share(quat_yaw(-0.4f), 0.5f)), WithinAbs(0.2f, 1e-4));       // (quat_yaw(+a) turns left: yaw -a)
    CHECK_THAT(yaw_of_turn(turn_share(-quat_yaw(-0.4f), 0.5f)), WithinAbs(0.2f, 1e-4));
}

TEST_CASE("cook: a sideways gallop is cut out of a take, a walk and a forward run's flights are not", "[anim][posture][cook]") {
    const SkeletonDef s = fx::make_skeleton();
    const float rate = 30.0f;
    // a sidestep: feet down, root going sideways (+x)
    RawClip walk = fx::make_move_clip(s, "side", 150, rate, glm::vec2(1.0f, 0.0f), kTagLocomotion);
    std::fill(walk.contact.begin(), walk.contact.end(), uint8_t(1));        // (a foot always down: no flight)
    const auto w = gallop_free_spans(s, walk);
    REQUIRE(w.size() == 1);
    CHECK(w[0] == std::pair<int, int>(0, 150));
    // the same with both feet off the ground over frames 70..77: cut with its margin, both ends kept
    RawClip gal = walk;
    for (int f = 70; f < 78; ++f) gal.contact[size_t(f) * 2] = gal.contact[size_t(f) * 2 + 1] = 0;
    const auto g = gallop_free_spans(s, gal);
    REQUIRE(g.size() == 2);
    CHECK(g[0].first == 0);
    CHECK(g[0].second <= 70 - 10);
    CHECK(g[1].first >= 78 + 10);
    CHECK(g[1].second == 150);
    // a forward run's flight is a run, not a gallop
    RawClip run = fx::make_move_clip(s, "run", 150, rate, glm::vec2(0.0f, -3.0f), kTagLocomotion);
    std::fill(run.contact.begin(), run.contact.end(), uint8_t(1));
    for (int f = 70; f < 78; ++f) run.contact[size_t(f) * 2] = run.contact[size_t(f) * 2 + 1] = 0;
    CHECK(gallop_free_spans(s, run).size() == 1);
    // a piece starts its travel at the origin and keeps its frames and contacts
    const RawClip pc = sub_clip(gal, g[1].first, g[1].second);
    CHECK(pc.frames == g[1].second - g[1].first);
    CHECK(pc.contact.size() == size_t(pc.frames) * 2);
    CHECK_THAT(pc.at(0, 0).t.x, WithinAbs(0.0f, 1e-5));
    CHECK_THAT(pc.at(0, 0).t.z, WithinAbs(0.0f, 1e-5));
    CHECK_THAT(pc.at(pc.frames - 1, 0).t.x, WithinAbs(gal.at(g[1].second - 1, 0).t.x - gal.at(g[1].first, 0).t.x, 1e-5));
}

namespace {

float flat0(void*, float, float) { return 0.0f; }

struct Run {
    float head_rms = 0.0f, lean = 0.0f, rifle_yaw_range = 0.0f, chest_yaw_range = 0.0f;
};

// The real controller held on a key, the body seen from outside with the rifle at the ready (third person)
Run run_gait(const AnimationSet& set, bool posture, bool sprint) {
    CharacterAnimator a(set);
    a.tuning.posture_tp = posture;
    if (!posture) a.tuning.gun_to_arms = false;      // ("off": the rifle where the view alone puts it - not brought to the arms either, guns2)
    game::Player p;
    p.position = glm::vec3(0.0f, 0.9f, 0.0f);
    p.on_ground = true;
    game::PlayerInput pin;
    pin.fwd = true; pin.sprint = sprint;
    std::vector<collision::AABB> world{ { glm::vec3(-1e5f, -1.0f, -1e5f), glm::vec3(1e5f, 0.0f, 1e5f) } };
    const float dt = 1.0f / 60.0f;
    const Rig& rig = set.runtime->rig();
    const int head = rig[Role::Head], hips = rig[Role::Hips], neck = rig[Role::Neck];
    glm::quat prev{};
    bool have = false;
    double r2 = 0.0, lean = 0.0;
    int n = 0;
    float rlo = 1e9f, rhi = -1e9f;
    for (float t = 0.0f; t < 6.0f; t += dt) {
        game::update_player(p, pin, world, dt);
        CharacterAnimationInput in;
        in.dt = dt;
        in.position = p.position - glm::vec3(0.0f, 0.9f, 0.0f);
        in.velocity = p.velocity;
        in.desired_velocity = glm::vec3(0.0f, 0.0f, -1.0f) * game::kPlayerMove.max_walk_speed * game::pace_mult(sprint, false, false);
        in.grounded = p.on_ground;
        in.eye_local = glm::vec3(0.0f, 0.9f + p.eye_offset_y(), -0.11f) / game::Player::kBodyScale;      // (model units: the player's soldier is kBodyScale of the model)
        in.stand_eye_height = game::Player::kBodyEyeHeight;
        in.ground_height = flat0;
        in.first_person = false;
        in.sight_aim = true;
        in.aiming = false;
        a.update(in);
        if (t < 3.0f) continue;
        const auto m = a.model();
        const glm::quat hq = glm::quat_cast(glm::mat3(m[size_t(head)]));
        if (have) {
            const glm::quat dq = glm::inverse(prev) * hq;
            const float ang = 2.0f * std::asin(std::min(glm::length(glm::vec3(dq.x, dq.y, dq.z)), 1.0f)) / dt;
            r2 += double(ang) * ang;
        }
        prev = hq; have = true;
        const glm::vec3 ph(m[size_t(hips)][3]), pn(m[size_t(neck)][3]);
        lean += std::atan2(-(pn.z - ph.z), pn.y - ph.y);
        const glm::vec3 md = a.muzzle_direction();
        const float ry = std::atan2(md.x, -md.z);
        rlo = std::min(rlo, ry); rhi = std::max(rhi, ry);
        ++n;
    }
    Run r;
    r.head_rms = float(std::sqrt(r2 / std::max(n - 1, 1)));
    r.lean = float(lean / std::max(n, 1));
    r.rifle_yaw_range = rhi - rlo;
    return r;
}

}  // namespace

TEST_CASE("real asset: seen from outside, the head is steadier, the trunk leans with the pace, the rifle moves with the body", "[anim][posture][asset]") {
    AnimationSet set;
    std::string why;
    if (!set.load((std::string(VIBE_SOURCE_DIR) + "/assets/character/soldier.qanim").c_str(), &why)) {
        WARN("assets/character/soldier.qanim not loaded (" << why << "): skipped");
        return;
    }
    const Run off = run_gait(set, false, false), on = run_gait(set, true, false), sprint = run_gait(set, true, true);
    // the head: the gait's swing mostly taken out (measured 1.25 -> 0.45 rad/s rms at the run)
    CHECK(on.head_rms < 0.7f * off.head_rms);
    // the lean of the pace: about 8.6 degrees at the run, more at the sprint (the takes: 5.7 and 18)
    CHECK(on.lean > 0.10f);
    CHECK(on.lean < 0.20f);
    CHECK(sprint.lean > on.lean);
    CHECK(sprint.lean < 0.32f);
    // the rifle at the ready is no longer fixed in the view's direction: it swings with the chest, a little
    CHECK(off.rifle_yaw_range < 0.01f);
    CHECK(on.rifle_yaw_range > 0.03f);
    CHECK(on.rifle_yaw_range < 0.25f);
}

TEST_CASE("controller: a slow pace gets going (a wish under 1.5 m/s stood at 0.1 m/s against friction)", "[anim][posture][game]") {
    std::vector<collision::AABB> world{ { glm::vec3(-1e5f, -1.0f, -1e5f), glm::vec3(1e5f, 0.0f, 1e5f) } };
    for (float amount : { 0.2f, 0.3f, 0.4f }) {         // 0.8 / 1.2 / 1.6 m/s: a stick pushed a little
        game::Player p;
        p.position = glm::vec3(0.0f, 0.9f, 0.0f);
        p.on_ground = true;
        game::PlayerInput pin;
        pin.ay = amount;
        for (int i = 0; i < 120; ++i) game::update_player(p, pin, world, 1.0f / 60.0f);
        const float v = glm::length(glm::vec2(p.velocity.x, p.velocity.z));
        CHECK(v > 0.75f * amount * game::kPlayerMove.max_walk_speed);
        CHECK(v <= amount * game::kPlayerMove.max_walk_speed + 1e-3f);
    }
}

TEST_CASE("real asset: a steady walk plays a walk - no start or stop take, no clip hopping", "[anim][posture][asset]") {
    AnimationSet set;
    std::string why;
    if (!set.load((std::string(VIBE_SOURCE_DIR) + "/assets/character/soldier.qanim").c_str(), &why)) {
        WARN("assets/character/soldier.qanim not loaded (" << why << "): skipped");
        return;
    }
    CharacterAnimator a(set);
    game::Player p;
    p.position = glm::vec3(0.0f, 0.9f, 0.0f);
    p.on_ground = true;
    game::PlayerInput pin;
    pin.ay = 0.4f;                                      // 1.6 m/s (it played a jog start, 3.5 clip changes a second)
    std::vector<collision::AABB> world{ { glm::vec3(-1e5f, -1.0f, -1e5f), glm::vec3(1e5f, 0.0f, 1e5f) } };
    const float dt = 1.0f / 60.0f;
    uint32_t sw0 = 0;
    int transition_frames = 0, frames = 0;
    std::string seq;                                    // (the clips it played, in order: said when it fails)
    int last_clip = -2;
    for (float t = 0.0f; t < 9.0f; t += dt) {
        game::update_player(p, pin, world, dt);
        CharacterAnimationInput in;
        in.dt = dt;
        in.position = p.position - glm::vec3(0.0f, 0.9f, 0.0f);
        in.velocity = p.velocity;
        in.desired_velocity = glm::vec3(0.0f, 0.0f, -1.0f) * game::kPlayerMove.max_walk_speed * 0.4f;
        in.grounded = p.on_ground;
        in.eye_local = glm::vec3(0.0f, 0.9f + p.eye_offset_y(), -0.11f) / game::Player::kBodyScale;      // (model units: the player's soldier is kBodyScale of the model)
        in.stand_eye_height = game::Player::kBodyEyeHeight;
        in.ground_height = flat0;
        in.first_person = false;
        in.sight_aim = true;
        a.update(in);
        if (t < 3.0f) { sw0 = a.debug().switches; continue; }
        ++frames;
        if (a.debug().clip >= 0 && (set.runtime->clip(a.debug().clip).tags & kTagTransition)) ++transition_frames;
        if (a.debug().clip != last_clip) { last_clip = a.debug().clip; seq += std::string(" ") + (last_clip >= 0 ? set.runtime->clip(last_clip).name : std::string("-")); }
    }
    INFO("clips played:" << seq);
    CHECK(float(a.debug().switches - sw0) / 6.0f < 2.0f);
    // (an asset cooked before kTagTransition has none tagged: this part then says nothing)
    CHECK(transition_frames < frames / 10);
}

TEST_CASE("posture: standing tall straightens the back and keeps the eyes level", "[anim][posture]") {
    const Upright none = upright_turns(0.0f), full = upright_turns(1.0f), over = upright_turns(3.0f);
    CHECK(none.spine == 0.0f);
    CHECK(none.head == 0.0f);
    CHECK(none.shoulders_back == 0.0f);
    // the back and the neck go back, each joint a few degrees: far inside a spine's 25 - 30 degrees of extension
    const float back = full.spine + full.spine1 + full.spine2;
    CHECK(back > glm::radians(8.0f));
    CHECK(back < glm::radians(15.0f));
    for (float a : { full.spine, full.spine1, full.spine2, full.neck }) { CHECK(a > 0.0f); CHECK(a < glm::radians(6.0f)); }
    // the head comes down again by what they gave: what is left is the chin, a little up (1 - 4 degrees) - the look stays level
    const float chin = back + full.neck + full.head;
    CHECK(chin > glm::radians(1.0f));
    CHECK(chin < glm::radians(4.0f));
    CHECK(full.shoulders_back > glm::radians(3.0f));
    CHECK(full.shoulders_back < glm::radians(10.0f));
    // no more than all of it
    CHECK(over.spine1 == full.spine1);
    CHECK(std::abs(upright_turns(0.5f).spine2 - 0.5f * full.spine2) < 1e-6f);
}
