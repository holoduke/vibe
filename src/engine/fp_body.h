#pragma once
// WHICH BODY OF THE PLAYER IS DRAWN (2026-12-10, agent "guns2"; the coordinator: "the full body must be drawn whenever the
// camera is not the player's own eyes"). A MetaHuman player has two body meshes: the one everybody sees, and one for his
// own eyes whose sleeves end short of the wrists (mh_<who>_body_fp_lod0, commit 0c21e9f2). The choice, as one pure
// function (player_body.cpp draw_player_body is its only caller; tests "[fpbody]"):
//   own_eyes     the body is drawn for the local player's own view (no head, no hair: draw_player_body's `own_view`)
//   as_avatar    it is drawn as somebody seen from outside - third person, a talk's film camera, another player, an NPC
//                (mp_->draw is set: tps.cpp tps_draw_body, multiplayer, npc_world)
// The own-eyes body only when BOTH say so: the camera is the player's eyes and nothing draws him as an avatar.
// Mirrors, reflections and shadows are ray traced against the bodies' own copies (state/body_rt_kinds.h), never this mesh.
namespace vibe::fpbody {

inline bool use_own_eyes_body(bool own_eyes, bool as_avatar, bool has_mesh, bool other_outfit, bool switched_off) {
    return own_eyes && !as_avatar && has_mesh && !other_outfit && !switched_off;
}

// A talk's film camera may stand close behind the player's shoulder: his body is left out only when the camera is in
// his head (tps.cpp tps_draw_body) - in play, when a wall has pulled the third-person camera in to it.
constexpr float kHideBodyPlay = 0.45f, kHideBodyTalk = 0.22f;      // metres from the eye
inline bool body_hidden_by_camera(float eye_to_camera, bool talk) { return eye_to_camera < (talk ? kHideBodyTalk : kHideBodyPlay); }

}  // namespace vibe::fpbody
