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
    bool vaulting = false;       // a vault under way (game/vault.h): the model has the body over the box (`vault`)
    anim::mbricks::VaultIn vault;
    anim::mbricks::Air air;      // in the air (a jump, a fall): where it lands, for the landing's motion
    float (*ground)(void*, float, float, float) = nullptr;    // the ground under a target (stairs, slopes): PlannerInput::ground
    void* ground_user = nullptr;
    int mode = 1;                // settings player_mbricks: 0 never the model, 1 selective (anim/mbricks_policy.h kPolicy), 2 every state on foot
};

// The policy's state this frame (anim/mbricks_policy.h) and whether the model was let in - for logs and the test hooks.
struct PolicyNow { int state = 0; bool model = false; };
PolicyNow policy_now();

const anim::BaseOverride* tick(const anim::AnimationSet& set, const anim::CharacterAnimationInput& in,
                               const anim::CharacterAnimator& shown, const glm::mat4& body_model, Want want, uint64_t frame);

// VIBE_TEST_MBRICKS: the scripted keys, view and seat (tps.cpp calls it with the frame's input); false = no script
bool test_keys(InputFrame& in, float& yaw, float& pitch, uint64_t frame);
// VIBE_TEST_MBRICKS2=<f>,mall: the frame the script puts the player at the beach stairway (pos: his centre, yaw)
bool test_teleport(uint64_t frame, glm::vec3& pos, float& yaw);
// VIBE_TEST_MBRICKS2=<f>,check: the view the script wants (third person; first person for its last part); false = none
bool test_view(uint64_t frame, bool& third);
// the scripted seat, and whether this pass is "before" (motion matching alone)
bool test_seat(anim::mbricks::Seat& seat, glm::vec3 feet, float yaw, uint64_t frame);
bool test_before(uint64_t frame);

// Whether MotionBricks has the local player's approach and sitting down on this seat (a chair or a stool, before he is down):
// then player/seat_body.cpp plays no "sit_down" clip. Only once the model is loaded and warm.
bool drives_seat(const PlayerSeat& s, bool body_ok);

// After the pose (VIBE_LOG_MBRICKS_HIPS): the drawn hips against the wish, every frame.
void after_pose(const anim::AnimationSet& set, const anim::CharacterAnimator& shown, const glm::mat4& body_model, glm::vec3 wish, uint64_t frame);

}  // namespace vibe::mbricks_player
