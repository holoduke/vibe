#pragma once
// A BUILD'S LIMBS FITTED TO WHAT THE CLIP TOUCHES (2026-12-08, agent "mh2": MetaHuman stage 2; docs/ARCHITECTURE.md
// "MetaHuman people, stage 2"). A pose is made on the canonical skeleton (the soldier's proportions) and put on a
// build's joints by turning each bone as the clip does (player_body.cpp body_push_pose): limbs of another length end
// somewhere else. Where that matters - a foot on the floor, a hand on a grip, a counter, a box - the build's own
// limb is bent to reach the clip's point:
//   feet   the ankle as high over the build's own rest height as the clip's is over the soldier's (legs shorter
//          or longer than his: seated, crouched or kneeling the build's feet sank into the floor or hung over it -
//          the MetaHuman man's legs are 4 cm shorter, the women's thighs 2.5 cm)
//   hands  the wrist where the clip's is, by the animator's weight of a hand held to something (a weapon's grip, a
//          carried thing, a counter): CharacterAnimator::hand_pin
// Two bones, the elbow / knee kept on its side; the end joint keeps its turn, what hangs from it goes along.
// No Vulkan, no engine: tests/test_build_fit.cpp "[buildfit]".
#include <glm/glm.hpp>

#include <span>

namespace vibe::build_fit {

struct Limb { int root = -1, mid = -1, end = -1; };

// Bends the limb (R: model rotations from rest, P: model positions - the build's joints) so its end comes `w` of the
// way to `target` (as far as the limb reaches). `below`: the joints under the end (fingers, toes), moved with it.
// Returns how far the end moved.
float reach(std::span<glm::mat3> R, std::span<glm::vec3> P, const Limb& l, glm::vec3 target, float w, std::span<const int> below);

// The foot's target: the build's ankle (Pb_end) at the height over its own rest height (g_y) that the clip's ankle
// has over the soldier's (clip_y - rest_y); the correction is at most `most` metres (a limb never jumps).
inline glm::vec3 foot_target(glm::vec3 Pb_end, float g_y, float clip_y, float rest_y, float most = 0.08f) {
    const float e = (g_y + (clip_y - rest_y)) - Pb_end.y;
    return glm::vec3(Pb_end.x, Pb_end.y + glm::clamp(e, -most, most), Pb_end.z);
}

// The whole pose: both legs to their feet's targets, both arms to the clip's wrists by hand_w[side] (0 = free).
// R, Pb: the build's pose (in place); P, rest: the clip's joints and the soldier's at rest; g: the build's at rest.
// legs / arms: {hip, knee, ankle} / {shoulder, elbow, wrist}; below[0..1] the joints under the ankles, [2..3] under
// the wrists. Returns the largest move (m).
struct Limbs { Limb legs[2], arms[2]; std::span<const int> below[4]; };
float fit_pose(std::span<glm::mat3> R, std::span<glm::vec3> Pb, std::span<const glm::vec3> P, std::span<const glm::vec3> rest,
               std::span<const glm::vec3> g, const Limbs& L, const float hand_w[2]);

}  // namespace vibe::build_fit
