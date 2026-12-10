#pragma once
// THE PLAYER ON A SEAT (2026-12-10; the owner: "the player can sit on a beach sunbed, a chair or a bar stool with his own
// character"). What the game side (vk_engine/player/seat.cpp: the prompt, the key, the root moved, the camera, the
// reservation, the network) tells the body (the clips and the pose: player_body.cpp / src/anim). Read it with
// VulkanEngine::player_seat(); another player's with seat_from_net(MpAvatar::st).
//
// seat_pos follows the NPC world's convention for somebody seated (npc::View::pos with Pose::Sit): the seat's top at the seat
// point - on a chair or a stool where the pelvis rests, on a sunbed or a towel the seat point on the mattress that
// engine/lying_pose.h lying::pose(seat_pos, fwd, right, towel, ...) takes (the hips 0.13 m head-ward of it). seat_yaw: the way
// the seated person faces (on a sunbed or a towel: toward the feet). The player's root (his feet, Player::position minus
// the half height) is moved by the game: from where he stood to game/seat_choice.h seated_root over the approach, and to a free
// place beside the seat while he gets up.
#include <glm/glm.hpp>

#include <cstdint>

namespace vibe {

struct PlayerSeat {
    bool active = false;
    int kind = 0;          // 0 chair, 1 bar stool, 2 sunbed (lying), 3 towel
    glm::vec3 seat_pos{};  // where the pelvis rests
    float seat_yaw = 0;    // the direction the seated person faces (yaw as usual: forward = (sin, ., -cos))
    float phase = 0;       // 0..1 approach + turn + sit down, then 1 = seated
    bool leaving = false;  // stand-up running
    float leave_phase = 0; // 0..1
};

// ON THE WIRE (protocol 53; net::PlayerState seat, seat_t, seat_x/y/z, seat_yaw): another player's seat as his machine has it.
// `State`: net::PlayerState (a template: this header stays free of the net code).
constexpr uint8_t kSeatOn = 0x80, kSeatLeaving = 0x40, kSeatKindMask = 0x03;      // net::PlayerState::seat bits
template <class State>
inline PlayerSeat seat_from_net(const State& s) {
    PlayerSeat o;
    o.active = (s.seat & kSeatOn) != 0;
    if (!o.active) return o;
    o.kind = int(s.seat & kSeatKindMask);
    o.seat_pos = glm::vec3(s.seat_x, s.seat_y, s.seat_z);
    o.seat_yaw = s.seat_yaw;
    o.leaving = (s.seat & kSeatLeaving) != 0;
    o.phase = o.leaving ? 1.0f : s.seat_t;
    o.leave_phase = o.leaving ? s.seat_t : 0.0f;
    return o;
}

}  // namespace vibe
