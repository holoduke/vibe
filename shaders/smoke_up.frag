#version 460
// The marched smoke volume (smoke_march.frag, half size) brought up over the lit picture in the FX pass
// (blend ONE, ONE_MINUS_SRC_ALPHA). A joint bilateral upsample as gpu_particles_up.frag: the four
// half-size texels round the pixel, each weighted by the bilinear weight and by how close the depth it
// was marched against is to this pixel's - no smoke bleeding over the car's edge, no half-size fringe.
#extension GL_GOOGLE_include_directive : require
#include "depth_conv.glsl"
#include "scene_ubo.glsl"
layout(set = 0, binding = 29) uniform sampler2D u_scene_depth;
#include "smoke_volume.glsl"

layout(location = 0) out vec4 outColor;

void main() {
    ivec2 fp = ivec2(gl_FragCoord.xy);
    ivec2 hs = textureSize(u_sv_half, 0);
    float raw = texelFetch(u_scene_depth, fp, 0).r;
    float dp = dz_std(raw) >= 0.9999999 ? 1e9 : scene.lp_params.x / (dz_std(raw) + scene.lp_params.y);
    vec2 hpos = gl_FragCoord.xy / SV.misc.x - 0.5;       // (the marched picture: half the render size, or the whole of it)
    ivec2 b = ivec2(floor(hpos));
    vec2 f = hpos - vec2(b);
    vec4 sum = vec4(0.0);
    float wsum = 0.0;
    for (int i = 0; i < 4; ++i) {
        ivec2 o = ivec2(i & 1, i >> 1);
        ivec2 h = clamp(b + o, ivec2(0), hs - 1);
        float wb = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        float dr = texelFetch(u_sv_aux, h, 0).z;
        float rel = abs(min(dr, 1e6) - min(dp, 1e6)) / max(min(dp, 1e6), 1e-3);
        // (a road seen flat changes its depth by a few per cent from texel to texel: that must not count as an edge, or
        //  thin smoke over it shows the half-size texels as blocks; the car's edge is tens of per cent)
        float r4 = rel / 0.05; r4 *= r4; r4 *= r4;
        float w = (wb + 1e-3) / (1.0 + r4);
        sum += texelFetch(u_sv_half, h, 0) * w;
        wsum += w;
    }
    vec4 c = sum / max(wsum, 1e-6);
    if (c.a <= 1e-4 && dot(c.rgb, vec3(1.0)) <= 1e-5) discard;
    outColor = c;
}
