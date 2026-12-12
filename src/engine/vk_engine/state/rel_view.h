// DRAWN RELATIVE TO THE EYE (2026-12-12, the story's shots inside the moving bus): the frame's view for what stands close
// to the eye and has a place of its own - a body, a vehicle's parts.
//
// Why: a float world position three kilometres from the chart's middle is a quarter of a millimetre coarse, and
// "view-projection x model" lets the two big numbers meet: the result is off by up to a millimetre, another way every
// frame while the thing moves. Seen from afar that is nothing. From inside a bus at 24 m/s - the eye a metre from the
// seats and the man in them, all riding together - every part trembled by up to a pixel a frame against the screen and
// against the others, and a body's "where was I last frame" (worked out the absolute way, while the body itself was
// drawn relative) was wrong by as much: no temporal filter can settle on that - the low-ray light stayed a dotted grain
// on skin and cloth, edges smeared.
//
// The rule: such a thing is drawn as  (projection x the view's rotation) x (its place - the eye) - the subtraction of two
// floats that lie close together is exact, and nothing big is left to cancel. Last frame's side of the motion vector is
// made the same way from last frame's rotation and eye, so it is exactly what was drawn then.
//   - bodies: draw_viewmodel (props.cpp) / draw_player_body (player_body.cpp);
//   - mesh parts with a transform of their own (the bus, the cars, the aircraft's parts): draw_castle_meshes
//     (castle_mesh.cpp) and the batched draw (mesh_part_cull.cpp part_batch_draw, shaders/part_batch.glsl).
// Parts without a transform (the static world, its vertices in world coordinates) stay as they were.
#pragma once

#include <cstdint>

#include <glm/glm.hpp>

namespace vibe {

struct RelView {
    glm::mat4 vp{1.0f}, prev_vp{1.0f};          // projection x the view's rotation: this frame's, last frame's
    glm::vec3 cam{0.0f}, prev_cam{0.0f};        // the eye they are relative to
    bool      prev_ok = false;                  // last frame's are there (the frame before this one, the eye not moved to another place)
};

// This frame's (the first call of a frame makes it; `frame` the frame's number, the rest the frame's view).
// The eye: the view matrix's own (its inverse's translation). `eye_exact`: `eye` is the very point the view was made
// from (a story scene's camera) - then that one, when the two agree: the matrix holds it rounded (its translation is
// -rotation x eye, thousands of metres), another way every frame, and what rides with the eye would tremble by that.
inline const RelView& rel_view(uint64_t frame, const glm::mat4& proj, const glm::mat4& view, const glm::mat4& inv_view, const glm::vec3& eye, bool eye_exact) {
    static RelView R;
    static uint64_t at = ~0ull;
    if (frame != at) {
        const bool next = at + 1 == frame;
        R.prev_vp = R.vp; R.prev_cam = R.cam;
        at = frame;
        R.vp = glm::mat4(glm::dmat4(proj) * glm::dmat4(glm::dmat3(view)));
        const glm::vec3 own(inv_view[3]);
        R.cam = eye_exact && glm::distance(own, eye) < 2e-3f ? eye : own;
        R.prev_ok = next && glm::distance(R.cam, R.prev_cam) < 100.0f;      // (not across a jump: fast travel, a chart's shift)
    }
    return R;
}

}  // namespace vibe
