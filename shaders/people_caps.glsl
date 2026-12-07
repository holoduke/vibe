// PEOPLE'S CAPSULES: the shade people give (2026-12-07). The rule, why, and its test: src/engine/people_caps.h
// (KEEP IN STEP: pc_occlusion is people_caps::occlusion). The capsules: scene.people_caps (two rows each: a.xyz r,
// b.xyz), 18 a person, scene.people_info.z people, a sphere round each in scene.people_cbound.
// Needs scene_ubo.glsl.
#ifndef VIBE_PEOPLE_CAPS_GLSL
#define VIBE_PEOPLE_CAPS_GLSL

const int kPcCaps = 18;

// The share of the light from the hemisphere over (p, n) one capsule keeps off (cosine-weighted).
float pc_occlusion(vec3 p, vec3 n, vec3 a, vec3 b, float r) {
    vec3  ba = b - a;
    float t = clamp(dot(p + n * r - a, ba) / max(dot(ba, ba), 1e-8), 0.0, 1.0);
    vec3  di = a + ba * t - p;
    float l = max(length(di), 1e-5);
    float nl = dot(n, di) / l;
    float h = max(l / r, 1.002), h2 = h * h;
    float k2 = 1.0 - h2 * nl * nl;
    float res = max(nl, 0.0) / h2;
    if (k2 > 0.001) {
        float s = clamp(-nl * sqrt((h2 - 1.0) / max(1.0 - nl * nl, 1e-6)), -1.0, 1.0);
        res = nl * acos(s) - sqrt(k2 * (h2 - 1.0));
        res = res / h2 + atan(sqrt(k2 / (h2 - 1.0)));
        res *= 0.31830989;
    }
    return clamp(res, 0.0, 1.0);
}

// What is left of the light of the place (sky, bounce, ambient) at (p, n) with the people near: 1 = nothing in
// the way. k: strength. A capsule further than 5 radii off (under 4 %) or behind the surface is not counted.
float people_caps_ambient(vec3 p, vec3 n, float k) {
    int np = int(scene.people_info.z + 0.5);
    float v = 1.0;
    for (int q = 0; q < np; ++q) {
        vec4 bs = scene.people_cbound[q];
        if (distance(p, bs.xyz) > abs(bs.w) + 0.55) continue;      // (w < 0: one of the ray-traced bodies - people_caps_light)
        for (int i = 0; i < kPcCaps; ++i) {
            vec4 A = scene.people_caps[(q * kPcCaps + i) * 2];
            vec4 B = scene.people_caps[(q * kPcCaps + i) * 2 + 1];
            // (quick rejects: wholly behind the surface's plane - it gives nothing -, or further than 5 radii - under
            //  4 % -; the capsules cost ~0.03 ms at the dance from 3.5 m, 2026-12-07)
            if (max(dot(n, A.xyz - p), dot(n, B.xyz - p)) < -A.w) continue;
            vec3 m = (A.xyz + B.xyz) * 0.5;
            if (distance(p, m) - 0.5 * distance(A.xyz, B.xyz) > A.w * 5.0) continue;
            v *= 1.0 - k * pc_occlusion(p, n, A.xyz, B.xyz, A.w);
        }
    }
    return v;
}

// A LAMP'S SHADOW FROM PEOPLE (2026-12-07, round two; the owner's "missing shadows" at the party at night). A lamp's
// shadow ray sees only the ten bodies in the ray-traced scene (vk_engine.h kRtBodies); everybody else let the lamps
// through - no arm on the chest, no dancer on the next, no shade on the floor at the feet. The capsules of the
// people who are NOT traced (scene.people_cbound[q].w < 0 marks a traced one - people/people_caps.cpp) shade the
// light from direction ld as a cone of half-angle `cone` (the lamp's size, softened): each capsule counts as the
// sphere at its point nearest the ray, the share of the cone it covers taken in closed form (two discs on the sky,
// the usual overlap ramp). Reaches at most kPcLampReach along the ray (contact shade, not long shadows).
// KEEP IN STEP: engine/people_caps.h cone_occlusion / light_left.
const float kPcLampReach = 3.0;
float pc_cone_occ(vec3 p, vec3 ld, float reach, vec3 a, vec3 b, float r, float cone) {
    vec3  d2 = b - a, w0 = p - a;
    float e = max(dot(d2, d2), 1e-8), bb = dot(ld, d2), c = dot(ld, w0), f = dot(d2, w0);
    float den = e - bb * bb;
    float s = den > 1e-8 ? clamp((bb * f - c * e) / den, 0.0, reach) : 0.0;
    float t = (bb * s + f) / e;
    if (t < 0.0) { t = 0.0; s = clamp(-c, 0.0, reach); }
    else if (t > 1.0) { t = 1.0; s = clamp(bb - c, 0.0, reach); }
    vec3  w = a + d2 * t - p;
    float l = length(w);
    if (l < r * 1.15) return 0.0;              // (the point is on this capsule: its own limb - N.L does that)
    float along = dot(w, ld);
    if (along <= 0.0) return 0.0;
    float ts = asin(clamp(r / l, 0.0, 1.0));
    float al = acos(clamp(along / l, -1.0, 1.0));
    float o = clamp((ts + cone - al) / (2.0 * min(ts, cone)), 0.0, 1.0) * min(1.0, (ts * ts) / (cone * cone));
    return o * (1.0 - smoothstep(reach * 0.6, reach, along));
}
// What is left of a lamp's light at p (toward the lamp ld, dist metres off; cone: its half-angle, radians), 0..1.
float people_caps_light(vec3 p, vec3 ld, float dist, float cone) {
    int   np = int(scene.people_info.z + 0.5);
    float reach = min(dist - 0.05, kPcLampReach);
    if (reach <= 0.05) return 1.0;
    vec3  mid = p + ld * (reach * 0.5);
    float v = 1.0;
    for (int q = 0; q < np; ++q) {
        vec4 bs = scene.people_cbound[q];
        if (bs.w < 0.0 || distance(mid, bs.xyz) > bs.w + reach * 0.5 + 0.05) continue;
        for (int i = 0; i < kPcCaps; ++i) {
            vec4 A = scene.people_caps[(q * kPcCaps + i) * 2];
            vec4 B = scene.people_caps[(q * kPcCaps + i) * 2 + 1];
            v *= 1.0 - 0.9 * pc_cone_occ(p, ld, reach, A.xyz, B.xyz, A.w, cone);
        }
    }
    return v;
}

#endif
