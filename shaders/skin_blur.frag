#version 460
#include "depth_conv.glsl"
// Light under the skin (skin_blur.cpp): one direction of the separable blur over the skin's
// pixels (G-buffer material 4). Every other pixel is discarded - left as it was.
// The light is blurred, not the colour: lit / albedo, blurred, x the albedo again.
// Per colour its own width: red goes furthest under the skin, blue least.
// THE HIGHLIGHT STAYS SHARP (2026-12-08 "skinlit"): the deferred pass hands a skin pixel's light without the oil's
// highlight, and the highlight's luminance in alpha (deferred_lighting.frag "THE SKIN'S HIGHLIGHT"). The first pass
// (across) carries that alpha along untouched; the second (down) puts the highlight back - in the hue of the light that
// reaches the pixel (the blurred diffuse over the albedo) - and writes alpha 0 (geometry), as every pixel has it.
// A skin pixel too far for the blur (under a pixel wide) is passed through by both, for the same reason.

layout(set = 0, binding = 0) uniform sampler2D u_src;
layout(set = 0, binding = 1) uniform sampler2D u_g0;
layout(set = 0, binding = 2) uniform sampler2D u_depth;
layout(push_constant) uniform PC {
    vec4 dir;      // xy: the direction (1, 0) or (0, 1)
    vec4 proj;     // x, y: depth -> metres (P[2][2], P[3][2]); z: pixels a metre covers at 1 m; w: the width, metres
} pc;
layout(location = 0) out vec4 o_color;

float metres(float d) { return pc.proj.y / (d + pc.proj.x); }

// The second pass's output: the blurred light, the highlight added back in the light's hue, alpha 0.
vec4 finish(vec3 diff, float spec_l, vec3 alb) {
    if (pc.dir.y < 0.5) return vec4(diff, spec_l);           // (first pass: the highlight rides along in alpha)
    vec3  irr = diff / alb;
    float il = dot(irr, vec3(0.2126, 0.7152, 0.0722));
    vec3  hue = il > 1e-5 ? irr / il : vec3(1.0);
    hue = min(hue, vec3(4.0));
    return vec4(diff + hue * spec_l, 0.0);
}

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy);
    vec4 g0 = texelFetch(u_g0, px, 0);
    if (int(g0.a * 255.0 + 0.5) != 4) discard;
    vec4 src0 = texelFetch(u_src, px, 0);
    vec3 alb0 = max(g0.rgb, vec3(0.02));
    float z0 = abs(metres(dz_std(texelFetch(u_depth, px, 0).r)));
    float wpx = min(pc.proj.w * pc.proj.z / max(z0, 0.05), 40.0);
    if (wpx < 0.75) { o_color = finish(src0.rgb, src0.a, alb0); return; }      // (far off: less than a pixel - nothing to spread)
    vec3 irr0 = src0.rgb / alb0;
    const vec3 kSigma = vec3(0.50, 0.24, 0.15);       // of wpx: red widest
    vec3 sum = irr0, wsum = vec3(1.0);
    ivec2 lim = textureSize(u_src, 0) - 1;
    for (int i = 1; i <= 12; ++i) {
        float off = float(i) / 12.0 * wpx;
        vec3 g = exp(-0.5 * (off / (kSigma * wpx)) * (off / (kSigma * wpx)));
        if (g.r < 1e-3) break;
        for (int s = -1; s <= 1; s += 2) {
            ivec2 q = clamp(px + ivec2(round(pc.dir.xy * off * float(s))), ivec2(0), lim);
            vec4 gq = texelFetch(u_g0, q, 0);
            vec3 irr = irr0;                          // (off the skin: as if it were the centre - the light is not taken from cloth or air)
            float k = 1.0;
            if (int(gq.a * 255.0 + 0.5) == 4) {
                float dz = abs(metres(dz_std(texelFetch(u_depth, q, 0).r))) - z0;
                k = exp(-(dz * dz) / (0.012 * 0.012));      // (held to the surface: a step of a centimetre or more counts little)
                irr = mix(irr0, texelFetch(u_src, q, 0).rgb / max(gq.rgb, vec3(0.02)), k);
            }
            sum += irr * g;
            wsum += g;
        }
    }
    o_color = finish(sum / wsum * alb0, src0.a, alb0);
}
