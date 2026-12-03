// BRUSHED METAL in the lighting pass (material 15; metal_finish.glsl writes it, the rules are there).
// An anisotropic GGX lobe about the brush's direction: smooth along the brush, rough across it, so a
// lamp's highlight is drawn out into a streak ACROSS the brush lines and what the surface mirrors is
// smeared the same way (the reflection ray's half vector is drawn from this lobe).
// Include after d_ggx and people_gbuf.glsl.
#ifndef VIBE_METAL_FINISH_LIGHT_GLSL
#define VIBE_METAL_FINISH_LIGHT_GLSL

vec3 g_bm_T = vec3(0.0);       // the brush's direction
vec2 g_bm_a = vec2(0.0);       // GGX alpha along it, across it (x <= 0: not a brushed pixel)

// Reads gbuffer1.b of a material-15 pixel; gives the roughness the other terms use.
float bm_setup(vec3 N, float g1b) {
    int code = int(g1b * 1023.0 + 0.5);
    vec3 b1, b2; people_frame(N, b1, b2);
    float a = float(code & 255) * (3.14159265 / 256.0);
    g_bm_T = normalize(b1 * cos(a) + b2 * sin(a));
    vec2 r = (code >> 8) == 0 ? vec2(0.12, 0.26) : vec2(0.12, 0.40);      // the vessel's jacket / a kitchen's steel
    g_bm_a = r * r;
    return sqrt(r.x * r.y);
}
// The distribution term: the plain one, or the brushed pixel's.
float bm_d(vec3 N, vec3 H, float NoH, float a) {
    if (g_bm_a.x <= 0.0) return d_ggx(NoH, a);
    float th = dot(g_bm_T, H) / g_bm_a.x, bh = dot(cross(N, g_bm_T), H) / g_bm_a.y;
    float d = th * th + bh * bh + NoH * NoH;
    return 1.0 / (3.14159265 * g_bm_a.x * g_bm_a.y * d * d + 1e-7);
}
// A half vector drawn from the brushed lobe (u1, and ph = 2 pi u2).
vec3 bm_sample_h(vec3 N, float u1, float ph) {
    float r = sqrt(u1 / max(1.0 - u1, 1e-4));
    return normalize(g_bm_T * (g_bm_a.x * r * cos(ph)) + cross(N, g_bm_T) * (g_bm_a.y * r * sin(ph)) + N);
}
#endif
