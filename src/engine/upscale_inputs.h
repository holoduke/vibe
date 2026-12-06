#pragma once
// WHAT THE UPSCALERS ARE TOLD ABOUT THE PICTURE THEY GET (2026-12-06, the frame-order review;
// docs/ARCHITECTURE.md "The frame's order round the upscaler").
//
// The engine's own conventions, the same for every path:
//   - motion vector = current_uv - previous_uv, in parts of the render picture (cube.frag `outMotion`),
//     WITHOUT the sub-pixel offset of the projection (scene.restir_params.zw takes it out);
//   - the projection's offset `jitter` (FrameView::jitter, added to proj[2][0..1]) moves the picture by
//     -jitter in NDC (GLM: w = -z_view), in Vulkan's NDC (y down) on both axes.
// What each upscaler wants, written down ONCE here so that the three dispatches cannot drift apart again:
//   - FSR 2 / FSR 3 (upscale and frame generation's prepare) and DLSS all want the motion FROM the pixel
//     of this frame TO where it was in the frame before: previous - current. FSR looks its history up at
//     uv + motion * scale / size (ffx_fsr2_reproject.h). So the scale is NEGATIVE for all of them.
//     (Until this review both FSR paths were given +size: the history was looked up on the wrong side,
//      twice the motion away. Standing still it was right - every test picture was taken standing still.)
//   - the sub-pixel offset in render pixels: -jitter * 0.5 * size on both axes, for all of them.
//     (FSR 2 had +: it never settled.)
#include <cmath>

namespace vibe::upscale_inputs {

struct V2 { float x, y; };

// Motion scale for FSR 2 / FSR 3 (`motionVectorScale`): engine motion (uv) -> previous - current in render pixels.
constexpr V2 fsr_motion_scale(float render_w, float render_h) { return { -render_w, -render_h }; }
// Motion scale for DLSS (`mvecScale`): engine motion (uv) -> previous - current in parts of the picture.
constexpr V2 dlss_motion_scale() { return { -1.0f, -1.0f }; }
// The sub-pixel offset as every upscaler wants it (`jitterOffset`), in render pixels.
constexpr V2 jitter_pixels(float jitter_x, float jitter_y, float render_w, float render_h) {
    return { -jitter_x * 0.5f * render_w, -jitter_y * 0.5f * render_h };
}
// Where FSR looks for a pixel's history (uv), given the engine's motion and the scale handed over.
constexpr V2 fsr_history_uv(V2 uv, V2 engine_motion, V2 scale, float render_w, float render_h) {
    return { uv.x + engine_motion.x * scale.x / render_w, uv.y + engine_motion.y * scale.y / render_h };
}

// A CAMERA CUT: the eye is somewhere else altogether this frame (travel to another site, a respawn, the
// launch into another chart) - the upscaler must start its history again (`reset`) instead of blending
// the old place into the new one for a few frames. Told by the eye's jump alone, so nobody who moves the
// player has to remember to say so: more than 40 m in one frame AND faster than 12 km/s (the rocket in
// orbit does under 8). `had_prev` false (no frame before, or the frame code says its matrices are from
// another place): a cut.
// [2026-12-06] `height_m`: the eye's height. High up a frame's move is no cut until it is a good part of the
// height (a quarter): free flight goes faster the higher it is - 12 km/s from 18 km up, 25 km/s at 37 km - and
// was a "cut" every frame there: the history started again each frame, the picture stayed the raw low-resolution
// one, flickering, while what is seen from there hardly moves in a frame.
inline bool camera_cut(bool had_prev, float dx, float dy, float dz, float dt_s, float height_m = 0.0f) {
    if (!had_prev) return true;
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    return d > 40.0f && d > 0.25f * height_m && d > 12000.0f * (dt_s > 1e-4f ? dt_s : 1e-4f);
}

}  // namespace vibe::upscale_inputs
