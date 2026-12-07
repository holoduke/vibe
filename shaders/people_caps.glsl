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
        if (distance(p, bs.xyz) > bs.w + 0.55) continue;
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

#endif
