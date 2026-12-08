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
    vec4 fade;          // x the side fade (m), y the top fade (m): from the inner grid to the outer; zw the outer grid's (to nothing: the particles)
    vec4 org2;          // xyz the OUTER grid's corner (world), w its cell (m)
    vec4 ext2;          // xyz its size (m), w the march's shortest step in it (m)
    vec4 misc;          // x render pixels a pixel of the marched picture, each way (1 or 2), y the march's steps times this (the quality), z the marbling (a crease's grey), w the detail left in smoke whose air has come to rest (0..1)
    vec4 org3;          // xyz the FIELD's corner (the third, widest grid; engine/smoke_volume.h), w its cell (m)
    vec4 ext3;          // xyz its size (m), w the march's shortest step in it (m)
    vec4 fade3;         // x, y the field's fade to nothing at its sides and top (m)
    vec4 seed;          // x the simulation's clock (s), yzw the three grids' periods of the carried detail (engine/smoke_volume.h seed_phase)
    vec4 look3;         // x how far the carried noise eats the smoke into lobes, y the grey of thin smoke beside thick, z the lobes' own shade
    vec4 torg;          // THE PARTICLE LAYER's box (ninth round; vk_engine/smoke_tracers.cpp): xyz its corner, w 1 = live
    vec4 text;          // xyz its size (m), w its cell (m)
    vec4 kinds;         // THE KINDS OF SMOKE (2026-12-04; engine/smoke_volume.h KindTune): x 1 = the grids may hold dust, soot or flame, z the flame's glow (FlameTune::glow)
    vec4 dust_col;      // rgb dust's albedo
    vec4 soot_col;      // rgb soot's albedo
    vec4 cab_c[4];      // THE CARS' BODIES (smoke_volume.cpp, kMaxBoxes): xyz the middle, w the half width in its lowest 0.32 m (between the wheels)
    vec4 cab_x[4];      // xyz its right, w its half width
    vec4 cab_z[4];      // xyz its back, w its half length (w 0: no car)
    vec4 cab_y[4];      // xyz its up, w its half height
} SV;
layout(set = 1, binding = 6) uniform sampler2D u_sv_half;    // the marched picture (premultiplied colour, coverage)
layout(set = 1, binding = 7) uniform sampler2D u_sv_aux;     // x the smoke's coverage, y its mean distance, z the view depth it was drawn against, w the ground's shade
layout(set = 1, binding = 8) uniform sampler3D u_sv_dye2;    // the OUTER grid (engine/smoke_volume.h): its smoke,
layout(set = 1, binding = 9) uniform sampler3D u_sv_lightB;  // ... its light (a: optical depth towards the sun),
layout(set = 1, binding = 10) uniform sampler3D u_sv_light2B; // ... towards the sky,
layout(set = 1, binding = 11) uniform sampler3D u_sv_vel2;   // ... its air
layout(set = 1, binding = 12) uniform sampler3D u_sv_dye3;   // the FIELD: its smoke,
layout(set = 1, binding = 13) uniform sampler3D u_sv_lightC; // ... its light (a: optical depth towards the sun),
layout(set = 1, binding = 14) uniform sampler3D u_sv_light2C; // ... towards the sky
layout(set = 1, binding = 15) uniform sampler3D u_sv_e;      // the three grids' second carried pattern (xyz: how far the air has come since ITS start; dye.yzw is the first's)
layout(set = 1, binding = 16) uniform sampler3D u_sv_e2;     // ... and w how turbulent the air is
layout(set = 1, binding = 17) uniform sampler3D u_sv_e3;
layout(set = 1, binding = 18) uniform sampler3D u_sv_trc;    // the particle layer's density in its box (smoke_tracers.comp pass 6)
layout(set = 1, binding = 19) uniform sampler3D u_sv_trcL;   // ... the optical depth towards the sun through it (pass 7)
layout(set = 1, binding = 20) uniform sampler3D u_sv_kind;   // the three grids' dust (x), soot (y) and flame (z), times the density (smoke_fluid.comp t0)
layout(set = 1, binding = 21) uniform sampler3D u_sv_kind2;
layout(set = 1, binding = 22) uniform sampler3D u_sv_kind3;

// 1 inside the grid, 0 at its side faces and its top (engine/smoke_volume.h inside_weight). q: 0..1.
float sv_fade(vec3 q) {
    if (any(lessThanEqual(q, vec3(0.0))) || any(greaterThanEqual(q, vec3(1.0)))) return 0.0;
    float sx = min(q.x, 1.0 - q.x) * SV.ext.x / SV.fade.x, sz = min(q.z, 1.0 - q.z) * SV.ext.z / SV.fade.x;
    float sy = (1.0 - q.y) * SV.ext.y / SV.fade.y;
    float t = clamp(min(sx, min(sy, sz)), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
// the same for the outer grid: its share against the field's (engine/smoke_volume.h outer_weight)
float sv_fade2(vec3 q) {
    if (any(lessThanEqual(q, vec3(0.0))) || any(greaterThanEqual(q, vec3(1.0)))) return 0.0;
    float sx = min(q.x, 1.0 - q.x) * SV.ext2.x / SV.fade.z, sz = min(q.z, 1.0 - q.z) * SV.ext2.z / SV.fade.z;
    float sy = (1.0 - q.y) * SV.ext2.y / SV.fade.w;
    float t = clamp(min(sx, min(sy, sz)), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
// the same for the field: the volume's share against nothing (engine/smoke_volume.h field_weight)
float sv_fade3(vec3 q) {
    if (any(lessThanEqual(q, vec3(0.0))) || any(greaterThanEqual(q, vec3(1.0)))) return 0.0;
    float sx = min(q.x, 1.0 - q.x) * SV.ext3.x / SV.fade3.x, sz = min(q.z, 1.0 - q.z) * SV.ext3.z / SV.fade3.x;
    float sy = (1.0 - q.y) * SV.ext3.y / SV.fade3.y;
    float t = clamp(min(sx, min(sy, sz)), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
// the air's velocity at a world place (m/s, against the day's wind): the inner grid's where it lies, else the outer's
vec3 sv_air(vec3 p) {
    vec3 q1 = (p - SV.org.xyz) / SV.ext.xyz;
    float w1 = sv_fade(q1);
    vec3 v = textureLod(u_sv_vel2, (p - SV.org2.xyz) / SV.ext2.xyz, 0.0).xyz;
    if (w1 > 0.0) v = mix(v, textureLod(u_sv_vel, q1, 0.0).xyz, w1);
    return v;
}
#endif
