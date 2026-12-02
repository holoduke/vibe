#pragma once
// Inertialisation (Bollo, GDC 2018; the spring form of Holden): when playback jumps from one
// motion to another, the difference between what was shown and the new motion - in pose AND
// in rate of change - is carried on as an offset that decays like a critically damped spring.
// Nothing blends two clips; the new motion is followed exactly once the offset has died.
//
// Rotations are handled as rotation vectors of the difference quaternion taken the short way
// round, so the q / -q double cover cannot cause a spin. Translations (the hips) likewise as
// plain vector offsets. The character's root is not touched: the controller owns it.
#include "anim/types.h"

namespace vibe::anim {

class Inertializer {
public:
    void reset(int joints);
    // Playback is about to continue from `dst` instead of what apply() last produced.
    // `dst_next` is the new motion `dst_dt` seconds later (its rate of change).
    void transition(std::span<const Transform> dst, std::span<const Transform> dst_next, float dst_dt);
    // The same motion goes on, only drawn differently from now (a level of detail that adds or drops a
    // layer): what was shown is carried over as an offset with NO rate of its own - the motion's own
    // speed is already in the new pose, and carrying it again would overshoot.
    void transition_still(std::span<const Transform> dst);
    // THE ROOT CARRIED IN ITS CHILDREN (2026-12-02). The root (joint 0) is the controller's and is never
    // offset; but when a transition changes it - one clip's travel for another's, or the character's frame
    // moved under it (rebase) - the hips jumped with it. `joints` (the root's children) take that jump into
    // their own offsets: what was shown of them is measured from the NEW root.
    void set_fold(std::vector<int> joints) { fold_ = std::move(joints); }
    // The character's frame moved: `s` is the old frame in the new one. What was shown is kept where it was.
    void rebase(const Transform& s);
    // Something laid over the last pose after apply() (a warp of the hips) is gone from the new one: carried too.
    void add_offset(size_t joint, glm::vec3 t) { if (joint < tx_.size()) tx_[joint] += t; }
    // out = the source pose plus what is left of the offsets, which decay by dt.
    void apply(std::span<const Transform> src, float dt, float halflife, std::span<Transform> out);
    bool  active() const { return energy_ > 1e-5f; }
    float energy() const { return energy_; }           // sum of offset magnitudes (rad + m), for debug views

private:
    std::vector<glm::vec3> rx_, rv_, tx_, tv_;         // rotation / translation offsets and their rates
    std::vector<Transform> last_, prev_;               // what apply() produced last and the time before
    std::vector<int> fold_;                            // the root's children (set_fold)
    bool folds(size_t j) const;
    Transform shown(const std::vector<Transform>& p, size_t j, const Transform& root) const;      // p[j] as seen from `root`
    float last_dt_ = 0.0f;
    int   have_ = 0;                                   // how many outputs exist (0, 1, 2+)
    float energy_ = 0.0f;
};

}  // namespace vibe::anim
