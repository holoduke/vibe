// A player's body on a seat (engine/vk_engine/player/seat_body.h): what plays at each moment, by the seat's kind - with and
// without MotionBricks; and the animator takes it (a seated pose, no NaN) on the real asset.
#include "engine/vk_engine/player/seat_body.h"
#include "anim/runtime.h"
#include "game/seat_choice.h"

#include <catch2/catch_test_macros.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <string>

using namespace vibe;

namespace {
bool load(anim::AnimationSet& set) {
    std::string why;
    if (!set.load((std::string(VIBE_SOURCE_DIR) + "/assets/character/soldier.qanim").c_str(), &why)) {
        WARN("assets/character/soldier.qanim not loaded (" << why << "): skipped");
        return false;
    }
    return true;
}
std::string clip_of(const anim::AnimationSet& set, const anim::CharacterAnimationInput& in) {
    return in.action_clip >= 0 ? set.runtime->clip(in.action_clip).name : std::string("-");
}
}  // namespace

TEST_CASE("seat body: a chair - walk up, sit down, the seated loop, get up; MotionBricks takes the sitting down", "[seatbody][asset]") {
    anim::AnimationSet set;
    if (!load(set)) return;
    const anim::IAnimationRuntime& rt = *set.runtime;
    const glm::vec3 hips(0.0f, 0.95f, 0.0f);
    PlayerSeat s;
    s.active = true; s.kind = 0; s.seat_pos = glm::vec3(3.0f, 0.46f, 2.0f); s.seat_yaw = 1.0f;
    seat_body::Loop loop;
    auto run = [&](float phase, bool leaving, float leave, bool mb) {
        s.phase = phase; s.leaving = leaving; s.leave_phase = leave;
        anim::CharacterAnimationInput in;
        glm::mat4 m = glm::translate(glm::mat4(1.0f), glm::vec3(3.0f, 0.0f, 2.5f));
        seat_body::apply(s, rt, hips, loop, 1.0f / 60.0f, mb, m, in);
        return in;
    };
    CHECK(clip_of(set, run(0.3f, false, 0.0f, false)) == "-");                 // (walking up: locomotion)
    CHECK(clip_of(set, run(0.8f, false, 0.0f, false)) == "sit_down");
    CHECK(clip_of(set, run(0.8f, false, 0.0f, true)) == "-");                  // (MotionBricks has the sitting down)
    const anim::CharacterAnimationInput seated = run(1.0f, false, 0.0f, false);
    CHECK(clip_of(set, seated) == "sit_idle");
    CHECK(seated.action_warp);
    CHECK(clip_of(set, run(1.0f, true, 0.3f, false)) == "stand_up");
    CHECK(clip_of(set, run(1.0f, true, 0.8f, false)) == "-");                  // (up: locomotion again)
    s.kind = 1;
    const anim::CharacterAnimationInput stool = run(1.0f, false, 0.0f, false);
    CHECK(clip_of(set, stool) == "bar_sit");
    CHECK(stool.action_feet_up);
}

TEST_CASE("seat body: a sunbed - the lying pose, its frame blended in from standing", "[seatbody][asset]") {
    anim::AnimationSet set;
    if (!load(set)) return;
    const anim::IAnimationRuntime& rt = *set.runtime;
    PlayerSeat s;
    s.active = true; s.kind = 2; s.seat_pos = glm::vec3(0.0f, 0.43f, 0.0f); s.seat_yaw = 0.0f;
    seat_body::Loop loop;
    const glm::mat4 stand = glm::translate(glm::mat4(1.0f), glm::vec3(0.8f, 0.0f, 0.0f));
    auto run = [&](float phase, glm::mat4& m) {
        s.phase = phase;
        anim::CharacterAnimationInput in;
        m = stand;
        seat_body::apply(s, rt, glm::vec3(0.0f, 0.95f, 0.0f), loop, 1.0f / 60.0f, false, m, in);
        return in;
    };
    glm::mat4 m0, m1, m2;
    CHECK_FALSE(run(0.3f, m0).seated);                                          // (still walking up)
    const anim::CharacterAnimationInput half = run(0.75f, m1);
    const anim::CharacterAnimationInput down = run(1.0f, m2);
    CHECK(half.seated);
    CHECK(down.seated);
    CHECK(down.seat_feet);
    // the frame goes from standing to lying: half way it is between the two
    const float d01 = glm::length(glm::vec3(m1[3]) - glm::vec3(stand[3])), d02 = glm::length(glm::vec3(m2[3]) - glm::vec3(stand[3]));
    CHECK(d01 > 0.01f);
    CHECK(d01 < d02);

    // the animator takes the lying input: a finite pose
    anim::CharacterAnimator an(set);
    for (int k = 0; k < 30; ++k) an.update(down);
    for (const glm::mat4& q : an.model()) REQUIRE(std::isfinite(q[3].x + q[3].y + q[3].z));
    CHECK(an.debug().invalid_poses == 0);
}
