#version 460
// The big puffs drawn at half resolution (gpu_particles_gpu.cpp: premultiplied colour, coverage in a),
// brought up to full resolution over the lit picture in the FX pass (blend ONE, ONE_MINUS_SRC_ALPHA).
// A joint bilateral upsample: the four half-resolution texels round the pixel, each weighted by the
// bilinear weight and by how close its depth (the nearest of the four full-resolution depths it was
// drawn against) is to this pixel's - so smoke does not bleed over the edge of a nearer wall or leave
// a half-resolution fringe round it. After the reference game's off-screen particle composite (it picks
// between the bilinear and the nearest-depth sample by an edge measure; notes outside the repo).
#extension GL_GOOGLE_include_directive : require
#define GPUP_SET 1
#include "depth_conv.glsl"
#include "scene_ubo.glsl"
layout(set = 0, binding = 29) uniform sampler2D u_scene_depth;
layout(set = 1, binding = 14) uniform sampler2D u_half;

layout(location = 0) out vec4 outColor;

float vdepth(ivec2 p) {
    float raw = texelFetch(u_scene_depth, p, 0).r;
    return dz_std(raw) >= 0.9999999 ? 1e6 : scene.lp_params.x / (dz_std(raw) + scene.lp_params.y);
}

void main() {
    ivec2 fp = ivec2(gl_FragCoord.xy);
    ivec2 fs = textureSize(u_scene_depth, 0);
    ivec2 hs = textureSize(u_half, 0);
    float dp = vdepth(fp);
    vec2 hpos = gl_FragCoord.xy * 0.5 - 0.5;                 // (in half texels, centres at integers)
    ivec2 b = ivec2(floor(hpos));
    vec2 f = hpos - vec2(b);
    vec4 sum = vec4(0.0);
    float wsum = 0.0;
    for (int i = 0; i < 4; ++i) {
        ivec2 o = ivec2(i & 1, i >> 1);
        ivec2 h = clamp(b + o, ivec2(0), hs - 1);
        float wb = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        ivec2 q = min(h * 2, fs - 2);
        float dr = min(min(vdepth(q), vdepth(q + ivec2(1, 0))), min(vdepth(q + ivec2(0, 1)), vdepth(q + ivec2(1, 1))));
        float rel = abs(dr - dp) / max(dp, 1e-3);
        float w = (wb + 1e-3) / (1e-3 + rel * rel * 400.0 + rel * 4.0);
        sum += texelFetch(u_half, h, 0) * w;
        wsum += w;
    }
    vec4 c = sum / max(wsum, 1e-6);
    if (c.a <= 1e-4 && dot(c.rgb, vec3(1.0)) <= 1e-5) discard;
    outColor = c;
}
