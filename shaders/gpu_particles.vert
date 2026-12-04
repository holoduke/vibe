#version 460
// GPU particles, drawn (vk_engine/gpu_particles_gpu.cpp; gpu_particles.comp simulates and sorts them):
// six vertices a particle from the sorted list, far to near, no vertex buffer. Set 0 is the scene's,
// set 1 the particles'.
//   smoke, dust, exhaust, flame: a round puff turned to the eye, turned about the line of sight by its
//                                seed and slowly as it ages
//   spark, spray               : a streak along its motion across the view (a 1/60 s exposure),
//                                at least a pixel wide (fainter then)
//   debris                     : a small chip turned to the eye, tumbling until it rests
#extension GL_GOOGLE_include_directive : require
#define GPUP_SET 1
#include "depth_conv.glsl"
#include "scene_ubo.glsl"
#define GPUP_RO readonly
#include "gpu_particles.glsl"

layout(location = 0) out vec3 vWorld;
layout(location = 1) out vec2 vUv;
layout(location = 2) flat out vec4 vColor;      // rgb colour, a opacity / strength
layout(location = 3) flat out vec4 vData;       // x age / life, y seed, z radius, w kind + 16 flags
layout(location = 4) flat out vec3 vRight;      // the quad's axes in the world (the puff's pseudo normal)
layout(location = 5) flat out vec3 vUp;

void main() {
    uint e = uint(gl_VertexIndex) / 6u;
    const vec2 corner[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    vec2 cr = corner[gl_VertexIndex % 6];
    Particle q = parts[sorted[e]];
    int kind = gp_kind(q), fl = gp_flags(q);
    vec3 c = q.pos_size.xyz;
    float r = q.pos_size.w;
    float k = clamp(q.vel_age.w / max(q.info.x, 1e-3), 0.0, 1.0);
    vec3 eye = P.cam.xyz;
    float dist = max(distance(c, eye), 0.05);
    vec3 fw = (c - eye) / dist;
    float px = dist * P.right.w;                        // (a render pixel at its distance, m)
    float strength = q.color.a;
    vec3 ax, ay;
    if (kind == K_SPARK || kind == K_SPRAY) {
        vec3 vv = q.vel_age.xyz;
        vec3 vs = vv - fw * dot(vv, fw);
        // (2026-12-04, "sparks are sometimes too big": a spark is a 1/60 s exposure like the droplets - 1/30 s drew
        //  streaks twice as long - and a fleck thinner than a pixel keeps only its true share of the pixel's light:
        //  the floor of 15 % made a far strike a fan of bright stripes a hand wide. engine/impact_sparks.h)
        float shutter = 1.0 / 60.0;
        float sl = length(vs) * shutter;
        vec3 along = sl > 1e-4 ? vs / length(vs) : P.right.xyz;
        vec3 side = normalize(cross(along, fw) + vec3(1e-6, 0.0, 0.0));
        float w = max(r, px * 0.7);
        strength *= clamp(r / w, kind == K_SPARK ? 0.03 : 0.15, 1.0);
        float hl = 0.5 * sl + w;
        c -= along * (0.5 * sl);                         // (the streak ends at the particle)
        ax = along * hl; ay = side * w;
    } else {
        float w = r;
        if (kind == K_FLAME) w *= 1.0 - 0.45 * k;
        if (kind == K_DEBRIS) { w = max(r, px * 0.6); strength *= clamp(r / w, 0.3, 1.0); }
        float spin = (fl & 1) != 0 ? 0.0 : (kind == K_DEBRIS ? 9.0 : 0.25) * (q.info.z - 0.5);
        float ang = q.info.z * 6.2831853 + spin * q.vel_age.w;
        // (tyre smoke turns as it rolls: up to 1.3 rad/s at birth either way, dying away over a few seconds)
        if (kind == K_TYRE) ang = q.info.z * 6.2831853 + (fract(q.info.z * 7.31) - 0.5) * 2.6 * (1.0 - exp(-q.vel_age.w * 0.45)) / 0.45;
        float ca = cos(ang), sa = sin(ang);
        ax = (P.right.xyz * ca + P.up.xyz * sa) * w;
        ay = (-P.right.xyz * sa + P.up.xyz * ca) * w;
    }
    vec3 wp = c + ax * cr.x + ay * cr.y;
    vWorld = wp;
    vUv = cr;
    vColor = vec4(q.color.rgb, strength);
    vData = vec4(k, q.info.z, r, q.info.y);
    vRight = normalize(ax); vUp = normalize(ay);
    gl_Position = P.vp * vec4(wp, 1.0);
}
