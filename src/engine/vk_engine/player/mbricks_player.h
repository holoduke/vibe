#pragma once
// MOTIONBRICKS FOR THE PLAYER'S OWN BODY (2026-12-10, agent "mbricks"; docs/animation/motionbricks.md "In the game").
// The glue between player_body.cpp and the planner (anim/mbricks_planner.h): one planner for the local player, made
// on first need; its override goes into the body animator's input. Who gets it: the MetaHuman man and woman
// (player_mh 1, 2) on foot, on the ground, not swimming, seated, in a clip, lying or dying - the soldier in kit and
// everything else stay on motion matching. VIBE_NO_MBRICKS=1: never. VIBE_LOG_MBRICKS=1: a line every second.
// Test: VIBE_TEST_MBRICKS=<frame> - from that frame a scripted walk / turn / stop / turn on the spot / sit / stand up,
// 14 s (840 frames) a pass, the passes alternating motion matching alone (even) and MotionBricks (odd): before and
// after in one run (with VIBE_TEST_STAGES for first and third person, VIBE_SHOT_SEQ for the pictures).

#include "anim/character_animator.h"
#include "anim/mbricks_planner.h"

#include <cstdint>

namespace vibe { struct InputFrame; struct PlayerSeat; }

namespace vibe::mbricks_player {

struct Want {
    bool body_ok = false;        // a body the model is for (player_mh 1 or 2)
    bool on_foot = false;        // on foot and on the ground, nothing else holding the body
    anim::mbricks::Seat seat;    // the player's seat (PlayerSeat), if any
};

const anim::BaseOverride* tick(const anim::AnimationSet& set, const anim::CharacterAnimationInput& in,
                               const anim::CharacterAnimator& shown, const glm::mat4& body_model, Want want, uint64_t frame);

// VIBE_TEST_MBRICKS: the scripted keys, view and seat (tps.cpp calls it with the frame's input); false = no script
bool test_keys(InputFrame& in, float& yaw, float& pitch, uint64_t frame);
// the scripted seat, and whether this pass is "before" (motion matching alone)
bool test_seat(anim::mbricks::Seat& seat, glm::vec3 feet, float yaw, uint64_t frame);
bool test_before(uint64_t frame);

// Whether MotionBricks has the local player's approach and sitting down on this seat (a chair or a stool, before he is down):
// then player/seat_body.cpp plays no "sit_down" clip. Only once the model is loaded and warm.
bool drives_seat(const PlayerSeat& s, bool body_ok);

}  // namespace vibe::mbricks_player
