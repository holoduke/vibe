// The smoke volume's draw side (smoke_march.frag, smoke_up.frag, smoke_mv.frag): what
// vk_engine/smoke_volume.cpp binds at set 1 (set 0 is the scene's), and how the volume fades towards
// its faces. Keep in step with smoke_volume.cpp `MarchU` and engine/smoke_volume.h.
#ifndef SMOKE_VOLUME_GLSL
#define SMOKE_VOLUME_GLSL

layout(set = 1, binding = 0) uniform sampler3D u_sv_dye;     // x density, yzw how far the air has come (m)
layout(set = 1, binding = 1) uniform sampler3D u_sv_light;   // rgb the small lamps' light, a optical depth towards the sun
layout(set = 1, binding = 2) uniform sampler3D u_sv_light2;  // x optical depth towards the sky
layout(set = 1, binding = 3) uniform sampler3D u_sv_noise;   // r round lumps, g wisps (tiles)
layout(set = 1, binding = 4) uniform sampler3D u_sv_vel;     // xyz the air against the wind (m/s), w heat
layout(std140, set = 1, binding = 5) uniform MarchU {
    mat4 inv_vp;        // this frame's view-projection, inverted (as the depth was drawn)
    mat4 prev_vp;       // the frame before's
    vec4 org;           // xyz the grid's corner (world), w a cell (m)
    vec4 ext;           // xyz the grid's size (m), w 1 = there is smoke to draw
    vec4 fwd;           // xyz the view's forward axis, w the road's height under the car
    vec4 par;           // x extinction per density (1/m), y the frame's number (wrapped), z the frame's dt (s), w the shadow on the ground: the sun's share
    vec4 look;          // x the density the lumps take off, y what is left times this, z the density the wisps take off, w the shortest step (m)
    vec4 look2;         // x how far towards the sun the lumps' own shade is looked for (m), y its strength, z light scattered many times, w the sky's light
    vec4 wind_int;      // xyz the wind's travel so far (m, wrapped at the noise's period)
    vec4 wind;          // xyz the day's wind (m/s)
    vec4 albedo;        // rgb the smoke's colour, a the road's brightness under it (its bounce)
    vec4 sun_k;         // x the shadow on the ground: the sky's share
    vec4 lamp_dir;      // xyz the middle of the small lamps (their forward lobe)
    vec4 fade;          // x the side fade (m), y the top fade (m)
} SV;
layout(set = 1, binding = 6) uniform sampler2D u_sv_half;    // the marched picture (premultiplied colour, coverage)
layout(set = 1, binding = 7) uniform sampler2D u_sv_aux;     // x the smoke's coverage, y its mean distance, z the view depth it was drawn against, w the ground's shade

// 1 inside the grid, 0 at its side faces and its top (engine/smoke_volume.h inside_weight). q: 0..1.
float sv_fade(vec3 q) {
    if (any(lessThanEqual(q, vec3(0.0))) || any(greaterThanEqual(q, vec3(1.0)))) return 0.0;
    float sx = min(q.x, 1.0 - q.x) * SV.ext.x / SV.fade.x, sz = min(q.z, 1.0 - q.z) * SV.ext.z / SV.fade.x;
    float sy = (1.0 - q.y) * SV.ext.y / SV.fade.y;
    float t = clamp(min(sx, min(sy, sz)), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
#endif
