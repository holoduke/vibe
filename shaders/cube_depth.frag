#version 460
#extension GL_GOOGLE_include_directive : require
#ifdef VIBE_PART_BATCH
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "part_batch.glsl"
// cube_depth_batch.frag: the batched mesh parts' pre-pass - the level cross-fade's dither, the same
// pixels as the colour pass keeps (part_batch.glsl part_lod_dither_drop).
layout(location = 11) flat in uint vPartInst;
#endif

// Depth-only fragment shader. The depth pre-pass writes z but doesn't need a
// color output — the rasterizer fills the depth buffer using the vertex
// shader's gl_Position alone, and this stub keeps the pipeline valid.
//
// Subsequent color pass binds a pipeline with depth_compare=LESS_OR_EQUAL +
// depth_write=false, so the GPU's hierarchical early-Z kicks in and only
// runs the expensive cube.frag for fragments that match the pre-pass z.
// REVERSED DEPTH (depth_conv.glsl): the colour pass (cube.frag) writes gl_FragDepth = gl_FragCoord.z and is drawn
// against this pass's depth (EQUAL for the trees). The rasteriser's own depth and gl_FragCoord.z agree to the
// last bit only by the luck of a coarse buffer; now that the buffer is fine, this pass writes it the same way.
#ifdef VIBE_REVZ
layout(depth_less) out float gl_FragDepth;
#endif
// A crater through paving that is a mesh (crater_cut.glsl, 2026-12-04): the same pixels as cube.frag drops. Not the mesh
// terrain's pre-pass (terrain.vert, vTexParams.w 2): that is the ground the crater is dug in.
#include "depth_conv.glsl"
#include "scene_ubo.glsl"
#include "crater_cut.glsl"
layout(location = 2) in vec3 vWorldPos;
layout(location = 5) flat in vec4 vTexParams;
void main() {
#ifdef VIBE_PART_BATCH
    part_batch_load(vPartInst);
    if (part_lod_dither_drop(vPartInst, gl_FragCoord.xy)) discard;
#endif
    if (vTexParams.w < 1.5 && scene.crater_info.x > 0.5 && crater_cut(vWorldPos, abs(normalize(cross(dFdx(vWorldPos), dFdy(vWorldPos))).y))) discard;
#ifdef VIBE_REVZ
    gl_FragDepth = gl_FragCoord.z;
#endif
}
