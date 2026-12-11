// paint.glsl - painted markings' layout (vk_engine/render/paint.cpp, state/paint.h GpuPaintRec - keep the layouts the
// same; the file and the bake: engine/paint.h). Used by paint.vert / paint.frag.
#ifndef PAINT_GLSL
#define PAINT_GLSL

// One box, projected straight down, 96 bytes.
//   c.xyz its middle, c.w half its height        u.xyz the axis along (unit), u.w half its length
//   v.xyz the axis across (unit), v.w half its width
//   s  rect: dash on, dash off, the dashes' metres at -u.w (on 0: solid); tile: the hatch's normal in (u, v), its
//      spacing, its stripes' width (spacing 0: filled)
//   k  x the rise per metre along u (a stripe on a slope), y wear 0..1, z seed
//   p  x shape (0 rect, 1 tile) | 256 `surface any`; y colour RGBA8 (linear); z atlas layer | tile slot << 16
struct PaintRec { vec4 c; vec4 u; vec4 v; vec4 s; vec4 k; uvec4 p; };

layout(std430, set = 0, binding = 0) readonly buffer PaintRecs { PaintRec r[]; } paint_recs;

layout(push_constant) uniform PaintPC {
    mat4 vp;
    mat4 inv_vp;
    vec4 screen;        // x width, y height, z 1 / width, w 1 / height
    vec4 params;        // x the pre-lit ground's albedo the paint is measured against, y the roughness factor at full paint
} pc;

const float kPaintSdfRange = 6.0;      // = paint.h kSdfRange
const float kPaintTile = 64.0;         // = paint.h kTile
const float kPaintTilesAcross = 8.0;   // = PaintState::kLayerSide / kTile

#endif
