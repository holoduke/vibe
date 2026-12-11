#pragma once
// THE ROAD FIELD'S WINDOW AND WHAT WAS DRAWN FROM IT (2026-12-11, agent "roadfix").
//
// The road field (engine/highway.h bake, vk_engine/places/highway_field.cpp) is a window of kFieldSide metres round
// the eye, baked again when the eye is 600 m from its middle - on a worker, the old window serving meanwhile. Whatever
// KEEPS what it read from the field (the baked ground texture: terrain_bake.cpp, whose hash by rule does not hold
// where a streamed window stands) has kept "no road" for every place the window of that moment did not hold:
//   * after a jump (fast travel, a test camera's move) the old window does not hold the new place at all - the ground's
//     pictures were filled in the frames before the new field came, without a road in them, and stayed so: the
//     tower's, the hospital's, Shoreside's roads and the highway itself drawn as grass for the rest of the run;
//   * the far levels of those pictures reach further than the field (3.9 km against 2 km): their far strips never
//     had a road.
// The rule: WHEN A NEW WINDOW IS TAKEN, THE GROUND IT HOLDS ROAD IN AND THE OLD WINDOW DID NOT HOLD IS DRAWN AGAIN.
// This header says which ground that is (no engine types: tests/test_road_field_window.cpp `[roadfield]`).
#include <glm/glm.hpp>

#include <algorithm>

namespace vibe::road_field_window {

// WHEN THE WINDOW IS MADE AGAIN, AND HOW. The eye kRebake from the window's middle: a new one, on a worker - the old one
// has 1448 m left round the eye and serves meanwhile. The eye kJump or more from it in one go (a fast travel, a test
// camera's move, a start far from where the first window was made): the old window may not hold the place at all, and a
// worker on a machine that is busy streaming the new place can take many frames - so the new window is made at once,
// on the frame's own thread (tens of milliseconds, in a frame that is a hitch anyway).
constexpr float kRebake = 600.0f, kJump = 1000.0f;
enum class Step { Keep, Worker, Now };
inline Step step(bool valid, float dist) { return !valid || dist >= kJump ? Step::Now : dist >= kRebake ? Step::Worker : Step::Keep; }

// A window's outermost texels are its border (the shaders read inside hw_bbox, clamped to the window): what lies
// within kEdge of the old window's side is taken as not held.
constexpr float kEdge = 8.0f;

// The boxes (min x, min z, max x, max z) to draw again when the window round `was` (side `side`; was_valid false:
// there was none) is replaced by one whose road lies in `bbox` (the new window's hw_bbox: where there is road in it).
// At most four, not overlapping; returns their number. Nothing when the new window has no road or the old one held
// all of it.
inline int redo_boxes(bool was_valid, glm::vec2 was, float side, glm::vec4 bbox, glm::vec4 out[4]) {
    if (!(bbox.z > bbox.x) || !(bbox.w > bbox.y)) return 0;
    if (!was_valid) { out[0] = bbox; return 1; }
    const float h = 0.5f * side - kEdge;
    const glm::vec4 old(was.x - h, was.y - h, was.x + h, was.y + h);
    // (the part of bbox inside the old window)
    const float ix0 = (std::max)(bbox.x, old.x), iz0 = (std::max)(bbox.y, old.y), ix1 = (std::min)(bbox.z, old.z), iz1 = (std::min)(bbox.w, old.w);
    if (ix1 <= ix0 || iz1 <= iz0) { out[0] = bbox; return 1; }      // (a jump: nothing of it was held)
    int n = 0;
    if (bbox.y < iz0) out[n++] = glm::vec4(bbox.x, bbox.y, bbox.z, iz0);      // the strip below (all of x)
    if (bbox.w > iz1) out[n++] = glm::vec4(bbox.x, iz1, bbox.z, bbox.w);      // the strip above
    if (bbox.x < ix0) out[n++] = glm::vec4(bbox.x, iz0, ix0, iz1);            // left, between them
    if (bbox.z > ix1) out[n++] = glm::vec4(ix1, iz0, bbox.z, iz1);            // right
    return n;
}

}  // namespace vibe::road_field_window
