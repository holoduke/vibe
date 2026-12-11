// The base pose override (anim/mbricks_hook.h): CharacterAnimator's one hook for MotionBricks.
#include "anim/character_animator.h"
#include "anim/mbricks_hook.h"

#include <algorithm>

namespace vibe::anim {

void CharacterAnimator::apply_base_override(const BaseOverride& o) {
    const float w = std::clamp(o.weight, 0.0f, 1.0f);
    if (w <= 0.0f || o.local.size() < pose_.size() || o.mapped.size() < pose_.size()) return;
    const int hips = set_.runtime->rig()[Role::Hips];
    for (size_t j = 0; j < pose_.size(); ++j) {
        if (!o.mapped[j]) continue;
        glm::quat q = o.local[j].r;
        if (glm::dot(q, pose_[j].r) < 0.0f) q = -q;
        pose_[j].r = glm::normalize(glm::slerp(pose_[j].r, q, w));
        if (int(j) == hips) {
            glm::vec3 t = o.local[j].t;
            t.y = std::clamp(t.y, pose_[j].t.y - o.hips_below, pose_[j].t.y + o.hips_above);
            pose_[j].t = glm::mix(pose_[j].t, t, w);
        }
    }
    // (legs only - the player's own view, mbricks_player.cpp: the hips, the trunk, the head and the arms stay the matcher's, which
    //  keep the chest under the camera; turning in place and the crouch's depth then stay the matcher's too)
    base_w_ = hips >= 0 && o.mapped[size_t(hips)] ? w : 0.0f;
    if (w >= 0.5f) {
        cur_.contact[0] = o.contact[0];
        cur_.contact[1] = o.contact[1];
        dbg_.contact[0] = o.contact[0];
        dbg_.contact[1] = o.contact[1];
        dbg_.mode = "mbricks";
    }
    // (the matcher's fitting of ITS clip to the real speed and way: not for a pose that already goes that way)
    hips_warp_ *= 1.0f - w;
    foot_warp_ *= 1.0f - w;
    stride_ = glm::mix(stride_, 1.0f, w);
}

}  // namespace vibe::anim
