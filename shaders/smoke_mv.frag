#version 460
// THE SMOKE VOLUME'S OWN MOTION for the temporal upscaler (vk_engine/smoke_volume.cpp smoke_volume_motion,
// after the FX pass): where the smoke covers more than half of a pixel, the pixel's motion vector is
// the SMOKE's - where its middle (the mean distance along the ray, smoke_march.frag) was a frame ago,
// by the air's velocity there and the camera's move - instead of the road's or the car's behind it.
// Without it the upscaler drags the history of the surface behind through the smoke on a pan (a smear).
// The same convention as the scene's (cube.frag): this pixel's uv minus where it was, minus the jitter's step.
#extension GL_GOOGLE_include_directive : require
#include "depth_conv.glsl"
#include "scene_ubo.glsl"
layout(set = 0, binding = 29) uniform sampler2D u_scene_depth;
#include "smoke_volume.glsl"

layout(location = 0) out vec2 outMotion;

void main() {
    ivec2 hs = textureSize(u_sv_aux, 0);
    vec2 uv = gl_FragCoord.xy * scene.viewport.zw;
    vec4 aux = textureLod(u_sv_aux, uv, 0.0);       // (a nearest-texel sampler)
    if (aux.x < 0.85) discard;      // (eighth round: was 0.5 - over the car the coverage of thin smoke went above and below a half from pixel to pixel, and the upscaler took the history half from the smoke, half from the body: a fine hatch on the body through the cloud. Smoke you can see through keeps the surface's motion)
    // (the half-size texel was marched against ONE of the depths under it: a pixel of another surface - the car's
    //  edge, a roll bar - keeps its own motion, or the upscaler shows the half-size texels as blocks round the car)
    float raw = texelFetch(u_scene_depth, ivec2(gl_FragCoord.xy), 0).r;
    float dp = dz_std(raw) >= 0.9999999 ? 1e6 : scene.lp_params.x / (dz_std(raw) + scene.lp_params.y);
    if (abs(min(aux.z, 1e6) - dp) > 0.08 * dp) discard;
    vec4 wp = SV.inv_vp * vec4(uv * 2.0 - 1.0, dz_buf(0.5), 1.0);
    vec3 ro = scene.camera_pos.xyz;
    vec3 rd = normalize(wp.xyz / wp.w - ro);
    vec3 p = ro + rd * aux.y;
    vec3 v = sv_air(p) + SV.wind.xyz;
    vec4 pc = SV.prev_vp * vec4(p - v * SV.par.z, 1.0);
    if (pc.w <= 0.0) discard;
    vec2 prev_uv = pc.xy / pc.w * 0.5 + 0.5;
    outMotion = (uv - prev_uv) - scene.restir_params.zw;
}
