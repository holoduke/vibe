// From a replicated player state to what that player's animator is told. One function, used by
// the game (vk_engine/multiplayer.cpp) and by the tests, so what is tested is what runs.
//
// Everything here comes from the network state of THAT player: nothing of the local player's
// camera or input is involved, and nothing is sent back.
#pragma once

#include "anim/character_animator.h"
#include "engine/net/net_state.h"
#include "game/player.h"

#include <glm/glm.hpp>

namespace vibe::net {

struct RemoteFrame {
    glm::mat4 model{1.0f};        // the body's model matrix (model space: +X right, +Y up, -Z forward)
    glm::mat4 view_inv{1.0f};     // their camera: what they carry and their head are drawn from it
    glm::vec3 eye{0.0f};
};

// How far the eye sits in front of the neck (the body is stood back by this much so a first
// person view is not inside the chest; the same rule places every player's body).
inline float eye_back_offset(float pitch, float crouch) {
    return 0.11f + 0.17f * glm::smoothstep(0.15f, 1.25f, -pitch) + 0.25f * glm::clamp(crouch, 0.0f, 1.0f);
}

// A PLAYER'S BODY IS SMALLER THAN THE MODEL (2026-12-07): the meshes and the cooked animation are
// made for an eye at game::Player::kBodyEyeHeight (the NPC world's size); a player's soldier is
// kBodyScale of that, so its eyes are at its camera's (the player's eye, kEyeOffsetStand). The scale
// is in the body's model matrix - everything drawn or placed from it (the mesh, its shadow and ray-
// traced copy, the gun in its hands, a ragdoll) is the smaller body - and the animator works in the
// model's own units: model-space inputs are divided by it (eye_local here), world-space ones by
// VulkanEngine::pose_update_all (PoseJob::scale).
inline glm::mat4 player_body_frame(const glm::mat4& rigid, float scale = game::Player::kBodyScale) {
    return rigid * glm::mat4(glm::vec4(scale, 0.0f, 0.0f, 0.0f), glm::vec4(0.0f, scale, 0.0f, 0.0f), glm::vec4(0.0f, 0.0f, scale, 0.0f), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
}

// What the animator gives in the view's frame (weapon_offset, weapon_fire_offset: what is carried is
// drawn at view * this) is in the model's units: its place, for a body drawn at `scale`, in metres.
inline glm::mat4 held_offset_scaled(glm::mat4 off, float scale = game::Player::kBodyScale) {
    off[3] = glm::vec4(glm::vec3(off[3]) * scale, 1.0f);
    return off;
}

// Fills position, motion, aim, stance, what is held, the shot counter and the movement the
// player wants. The caller adds dt, level of detail, reload sequence and the ground probe.
// `scale`: the body's size against the model's (a player's soldier kBodyScale - the default; the
// NPC world's people 1, their own height is their look's). f.model carries it (player_body_frame);
// the eye is kBodyEyeHeight x scale over the feet (a player's: kEyeOffsetStand over the capsule's middle).
inline RemoteFrame remote_animation_input(const PlayerState& s, anim::CharacterAnimationInput& in, float scale = game::Player::kBodyScale) {
    RemoteFrame f;
    const float yaw = s.yaw, pitch = s.pitch, crouch = glm::clamp(s.crouch, 0.0f, 1.0f);
    const glm::vec3 fwd(std::sin(yaw), 0.0f, -std::cos(yaw)), right(std::cos(yaw), 0.0f, std::sin(yaw));
    const float eye_h = (game::Player::kBodyEyeHeight + (game::Player::kBodyCrawlEyeHeight - game::Player::kBodyEyeHeight) * crouch) * scale;
    const float eye_off = eye_h - game::Player::kHalfExtents.y;
    f.eye = glm::vec3(s.px, s.py, s.pz) + glm::vec3(0.0f, eye_off, 0.0f);
    const float back = eye_back_offset(pitch, crouch);
    const glm::vec3 feet = f.eye - glm::vec3(0.0f, eye_h, 0.0f) - fwd * back;
    f.model = player_body_frame(glm::mat4(glm::vec4(right, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-fwd, 0.0f), glm::vec4(feet, 1.0f)), scale);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const glm::vec3 look(fwd.x * cp, sp, fwd.z * cp), up = glm::cross(right, look);
    f.view_inv = glm::mat4(glm::vec4(right, 0.0f), glm::vec4(up, 0.0f), glm::vec4(-look, 0.0f), glm::vec4(f.eye, 1.0f));

    in.position = feet;
    in.velocity = glm::vec3(s.vx, s.vy, s.vz);
    in.facing_yaw = yaw;
    in.aim_pitch = pitch;
    in.grounded = (s.flags & kFlagGround) != 0 && !(s.flags & kFlagSwim);
    in.swimming = (s.flags & kFlagSwim) != 0;
    in.wants_jump = (s.move & kMoveJump) != 0;
    in.crouch = crouch;
    in.eye_local = glm::vec3(0.0f, eye_h, -back) / scale;            // (model space: the model's units)
    in.stand_eye_height = game::Player::kBodyEyeHeight;
    in.first_person = false;
    glm::vec3 wish(0.0f);
    if (s.move & kMoveFwd) wish += fwd;
    if (s.move & kMoveBack) wish -= fwd;
    if (s.move & kMoveRight) wish += right;
    if (s.move & kMoveLeft) wish -= right;
    in.desired_velocity = glm::vec3(0.0f);
    if (glm::dot(wish, wish) > 1e-6f)
        in.desired_velocity = glm::normalize(wish) * game::kPlayerMove.max_walk_speed * game::pace_mult((s.move & kMoveSprint) != 0, (s.move & kMoveCrawl) != 0, (s.flags & kFlagAim) != 0);
    // (a torch is not drawn in other players' hands: they are shown with what they carry besides it)
    in.held = s.weapon == 3 ? anim::HeldItem::None : s.weapon == 1 ? anim::HeldItem::Tablet : anim::HeldItem::Rifle;      // (3: empty hands - game/weapon_select.h)
    in.shot_seq = s.shot_seq;
    in.reloading = (s.flags & kFlagReload) != 0;
    in.aiming = (s.flags & kFlagAim) != 0;
    // (sprinting on the ground, not aiming: the rifle carried low across the body, not held at the ready)
    in.carry = ((s.move & kMoveSprint) && (s.flags & kFlagGround) && !(s.flags & kFlagAim)) ? 1.0f : 0.0f;
    return f;
}

// The local player's state as it is sent (the same fields a remote animator will be given).
inline uint8_t move_bits(const game::PlayerInput& p) {
    return uint8_t((p.fwd ? kMoveFwd : 0) | (p.back ? kMoveBack : 0) | (p.left ? kMoveLeft : 0) | (p.right ? kMoveRight : 0) |
                   (p.sprint ? kMoveSprint : 0) | (p.jump ? kMoveJump : 0) | (p.crawl ? kMoveCrawl : 0));
}

}  // namespace vibe::net
