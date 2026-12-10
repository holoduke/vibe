#pragma once
// A PLAYER'S BODY ON A SEAT (2026-12-10, agent "mbricks"; docs/animation/motionbricks.md "On a seat"). What the body does
// while state/player_seat.h says he sits - for the local player (player_body.cpp) and every remote player
// (net/multiplayer.cpp, seat_from_net), with or without MotionBricks: the NPC world's own seated paths, by the seat's kind.
//   chair / bar stool: the "sit_down" clip over the last 40 % of the approach (phase 0.6 .. 1), the hips carried to the
//       seat (motion warping); then the seated loop ("sit_idle" on a chair, "bar_sit" on a stool, the feet up on the
//       stool's ring - action_feet_up); getting up: "stand_up" over the first 60 % of leave_phase from the seat. When
//       MotionBricks drives the local player (mb_drives) the approach and the sitting down are the model's (its target
//       is the seat), and only the seated loop and getting up are the clips'.
//   sunbed / towel: the lying pose (engine/lying_pose.h, as the beach's people lie) on the seat, the body's frame blended
//       from standing to lying as game/seat_choice.h down() goes (the pose itself blends by the inertialiser), the limb
//       guard's boxes and settle (guard()).
// Every change of what plays is the animator's inertialised switch: no pop.
#include "anim/character_animator.h"
#include "engine/lying_pose.h"
#include "engine/vk_engine/state/player_seat.h"

#include <glm/glm.hpp>

namespace vibe::anim::limb { struct World; }

namespace vibe::seat_body {

struct Loop { float t = 0.0f; };           // a body's place in its seated loop

struct Result {
    bool posed = false;                     // the body is posed seated / lying (the eye can follow its head: seat_pose_eye)
    bool lying = false;
    lying::Pose lp;                         // (lying)
    glm::vec3 fwd{0.0f}, right{0.0f};
};

// `model`: the body's frame (in: standing, as drawn; out: the frame to draw - lying: blended to the bed). `hips_rest`: the
// canonical rest hips (the lying frame puts them on the bed).
Result apply(const PlayerSeat& s, const anim::IAnimationRuntime& rt, glm::vec3 hips_rest, Loop& loop, float dt, bool mb_drives,
             glm::mat4& model, anim::CharacterAnimationInput& in);
// The limb guard round somebody lying: the bed or the towel under the body, the resting arms settled onto it.
void guard(const Result& r, const PlayerSeat& s, const glm::mat4& model, anim::limb::World& lw);

}  // namespace vibe::seat_body
