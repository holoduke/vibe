#version 460
// BLOOD AS A FLUID ON THE GROUND, shaded (2026-12-03; the flow: engine/blood_fluid.h; the game's side:
// vk_engine/blood_fluid_gpu.cpp). Each pool is a grid laid on the floor: a layer of u_blood holds per
// cell the liquid's depth (mm), the floor's height above the grid's reference (m), the stain (0..1) and
// how dry the surface is (0..1). Drawn in the FX pass over the LIT picture, like the burn marks: each
// pixel's world position is rebuilt from the scene's depth, so the blood lies on whatever the floor is
// as drawn - paving joints, the road's camber, the ground's relief - and only on the floor it flowed
// on (a pixel more than a hand above or below it - a body, a car, a wall - is left alone).
//   the liquid: a wet, dark, glossy layer - the height field's slope is its normal (steep at the rim: the
//     meniscus), the sun's highlight and the sky mirrored in it, darker the deeper it stands;
//   the film it leaves and what has dried: a thin stain, dull, brown, darkest along its edge.
// Premultiplied (rgb, a).
#extension GL_GOOGLE_include_directive : require
#include "depth_conv.glsl"
#include "scene_ubo.glsl"
layout(set = 0, binding = 29) uniform sampler2D u_scene_depth;
#include "fx_fog.glsl"
layout(set = 1, binding = 0) uniform sampler2DArray u_blood;

layout(push_constant) uniform PC {
    mat4 inv_vp;
    vec4 org;       // xyz the grid's corner (y: the floor values' reference), w its size (m)
    vec4 par;       // x layer, y cells a side, z fade (1 .. 0 as a grid is given up), w -
} pc;

layout(location = 0) out vec4 outColor;

float h21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float vnoise(vec2 x) {
    vec2 i = floor(x), f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(h21(i), h21(i + vec2(1, 0)), f.x), mix(h21(i + vec2(0, 1)), h21(i + vec2(1, 1)), f.x), f.y);
}

// The cells, smoothly: a bicubic (B-spline) read of the layer from four bilinear taps - at 3 cm a cell
// the bilinear read shows the grid as facets in the highlight.
vec4 cells(vec2 uv) {
    float n = pc.par.y;
    vec2 st = uv * n - 0.5;
    vec2 i = floor(st), f = st - i;
    vec2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0;
    vec2 w1 = (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0;
    vec2 w2 = (1.0 + 3.0 * f + 3.0 * f * f - 3.0 * f * f * f) / 6.0;
    vec2 w3 = f * f * f / 6.0;
    vec2 g0 = w0 + w1, g1 = w2 + w3;
    vec2 h0 = (i - 0.5 + w1 / g0) / n, h1 = (i + 1.5 + w3 / g1) / n;
    float l = pc.par.x;
    return (textureLod(u_blood, vec3(h0.x, h0.y, l), 0.0) * g0.x + textureLod(u_blood, vec3(h1.x, h0.y, l), 0.0) * g1.x) * g0.y +
           (textureLod(u_blood, vec3(h0.x, h1.y, l), 0.0) * g0.x + textureLod(u_blood, vec3(h1.x, h1.y, l), 0.0) * g1.x) * g1.y;
}

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    float zs = dz_std(texelFetch(u_scene_depth, px, 0).r);
    if (zs >= 0.9999999) discard;
    vec2 suv = gl_FragCoord.xy * scene.viewport.zw;
    vec4 wp4 = pc.inv_vp * vec4(suv * 2.0 - 1.0, dz_buf(zs), 1.0);
    vec3 P = wp4.xyz / wp4.w;
    vec3 d = P - pc.org.xyz;
    vec2 uv = d.xz / pc.org.w;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) discard;
    vec4 c = cells(uv);
    if (abs(d.y - c.g) > 0.11) discard;                 // (not the floor this pool lies on)
    float depth = c.r;                                  // mm
    float stain = c.b, dry = clamp(c.a, 0.0, 1.0);
    if (depth <= 0.01 && stain <= 0.02) discard;

    // a ragged edge finer than the cells: the liquid's rim and the stain's follow the floor's grain
    float grain = vnoise(P.xz * 70.0) * 0.6 + vnoise(P.xz * 190.0) * 0.4;
    float liq = smoothstep(0.22 + 0.20 * grain, 0.60 + 0.20 * grain, depth);
    float smear = smoothstep(0.10 + 0.45 * grain, 0.45 + 0.45 * grain, stain);
    float a = max(liq * 0.97, smear * mix(0.80, 0.62, dry)) * pc.par.z;
    if (a <= 0.004) discard;

    // the surface's normal from the depth field (m a m, drawn up: a millimetre-high rim would not show otherwise)
    float e = 1.0 / pc.par.y;
    float hx = cells(uv + vec2(e, 0.0)).r - cells(uv - vec2(e, 0.0)).r;
    float hz = cells(uv + vec2(0.0, e)).r - cells(uv - vec2(0.0, e)).r;
    float cell_m = pc.org.w / pc.par.y;
    vec2 slope = vec2(hx, hz) * 0.001 / (2.0 * cell_m) * 9.0;
    // (a faint ripple of its own so that a wide pool is not a flat mirror)
    slope += (vec2(vnoise(P.xz * 23.0), vnoise(P.xz * 23.0 + 7.3)) - 0.5) * 0.05 * liq;
    vec3 N = normalize(vec3(-slope.x, 1.0, -slope.y) * vec3(liq, 1.0, liq) + vec3(0.0, 1e-3, 0.0));

    vec3 V = normalize(scene.camera_pos.xyz - P);
    float dist = distance(scene.camera_pos.xyz, P);
    vec3 L = normalize(scene.sun_direction.xyz);
    vec3 sun = scene.sun_color.rgb * scene.sun_color.a;
    float fvis; vec3 flocal;
    fxf_light(P + vec3(0.0, 0.05, 0.0), -V, fvis, flocal);

    // colour: thin blood bright red, deep blood nearly black; dried: dull brown, darkest at the rim (where it dried last)
    float deep = smoothstep(0.3, 3.0, depth);
    vec3 fresh = mix(vec3(0.150, 0.005, 0.004), vec3(0.030, 0.0012, 0.0012), deep);
    float rim = smoothstep(0.75, 0.25, stain) * smear;
    vec3 old = mix(vec3(0.040, 0.011, 0.007), vec3(0.016, 0.005, 0.0035), rim);
    vec3 alb = mix(fresh, old, dry * (1.0 - 0.6 * liq));
    float wet = max(liq, 0.35 * smear) * (1.0 - 0.9 * dry * (1.0 - liq));
    float ndl = max(dot(N, L), 0.0);
    vec3 lit = alb * (sun * fvis * ndl * 0.9 + scene.sky_color.rgb * 0.45 + flocal * 0.6 + 0.01);
    // the gloss: the sun's highlight, the sky mirrored more the flatter the view
    vec3 H = normalize(L + V);
    float nh = max(dot(N, H), 0.0), nv = max(dot(N, V), 0.0);
    float fres = 0.035 + 0.965 * pow(1.0 - nv, 5.0);
    vec3 spec = sun * fvis * (pow(nh, 260.0) * 6.0 + pow(nh, 40.0) * 0.25) * ndl + scene.sky_color.rgb * min(fres, 0.45) * 0.32 + flocal * fres * 0.8;   // (the sky's mirror held down: at a flat view a full mirror turned the pool pink-white)
    lit += spec * wet;
    outColor = vec4(fxf_fog(lit * a, a, dist), a);
}
