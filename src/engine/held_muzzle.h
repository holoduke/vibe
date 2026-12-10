#pragma once
// WHERE A HELD GUN'S MUZZLE IS (2026-12-10, agent "cops"; docs/ARCHITECTURE.md "NPCs' weapon hold"). A gun in somebody's
// hands is drawn in its WEAPON FRAME: the body's view frame (`view_inv`, world) times the animator's offset for the gun
// (`weapon_offset`: the low ready, the shouldered aim, the recoil - CharacterAnimator::weapon_offset). The muzzle is a point of
// that frame (props.cpp load_gun: rifle_muzzle_ / viewmodel_muzzle_, the same point the animator's WeaponDef::muzzle holds) and
// the bore runs along the frame's -z. Pure math: the engine's npc_muzzle and the tests [muzzle].
#include <glm/glm.hpp>

namespace held {

inline void muzzle_world(const glm::mat4& view_inv, const glm::mat4& weapon_offset, glm::vec3 muzzle,
                         glm::vec3& pos, glm::vec3& dir) {
    const glm::mat4 W = view_inv * weapon_offset;
    pos = glm::vec3(W * glm::vec4(muzzle, 1.0f));
    const glm::vec3 d = glm::mat3(W) * glm::vec3(0.0f, 0.0f, -1.0f);
    const float l = glm::length(d);
    dir = l > 1e-6f ? d / l : glm::vec3(0.0f, 0.0f, -1.0f);
}

}  // namespace held
