// METAL FINISHES ON MESHES (2026-12-03): brushed stainless steel (a kitchen's worktops, hoods, fridge
// doors), the bright cladding of a storage vessel, a vessel's glossy paint - and the soot round the
// launch mount. The writer's side (cube.frag); metal_finish_light.glsl is the lighting pass's.
//
// A mesh part asks for one by its texture index (rocket.cpp kMats):
//   -21  brushed steel, the brush along the uv's V on level faces, along U (level) on upright ones
//   -22  brushed steel, the brush along U everywhere
//   -23  brushed steel, turned: circles round the uv's origin on level faces (a lid, a round plate)
//   -24  a vessel's metal jacket: sheets with lapped seams (2.4 m courses, 3 m sheets, from the uv in
//        metres: u round the shell, v up it), the mill's finish round the shell, run-off under the
//        seams, dust at the foot
//   -25  a vessel's paint over its insulation: glossy, not a metal; bands, run-off, grime underneath
// Brushed metal is MATERIAL 15 in the G-buffer: gbuffer1.b = class * 256 + the brush's direction (its
// angle round the STORED normal, 8 bits over half a turn - people_gbuf.glsl's frame). The class picks
// the two roughnesses (along the brush, across it): 0 the vessel's jacket, 1 a kitchen's steel.
// Read as a plain roughness by a pass that does not know it, it is 0 .. 0.5.
// The brush direction comes from the uv's screen derivatives: no tangents in the vertex format.
#ifndef VIBE_METAL_FINISH_GLSL
#define VIBE_METAL_FINISH_GLSL
#include "people_gbuf.glsl"

bool mf_any(int i)     { return i <= -21 && i >= -25; }
bool mf_brushed(int i) { return i <= -21 && i >= -24; }

float mf_hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float mf_noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mf_hash(i), mf_hash(i + vec2(1.0, 0.0)), f.x), mix(mf_hash(i + vec2(0.0, 1.0)), mf_hash(i + vec2(1.0, 1.0)), f.x), f.y);
}

vec3 g_mf_T = vec3(0.0);       // the brush's direction in the world (zero: none found - a plain metal then)
int  g_mf_class = 1;

// Fine lines along the brush: s metres along it, c across; fw = metres of `c` a pixel covers
// (lines finer than a pixel are left out - they would only shimmer).
float mf_lines(float s, float c, float fw) {
    float k = 0.0;
    k += (mf_noise(vec2(s * 5.0, c * 1500.0)) - 0.5) * 0.50 * (1.0 - smoothstep(0.35, 1.0, fw * 1500.0));
    k += (mf_noise(vec2(s * 2.0, c * 300.0)) - 0.5) * 0.35 * (1.0 - smoothstep(0.35, 1.0, fw * 300.0));
    k += (mf_noise(vec2(s * 0.7, c * 45.0)) - 0.5) * 0.15 * (1.0 - smoothstep(0.35, 1.0, fw * 45.0));
    return k;
}

void mf_surface(int idx, vec3 wp, vec2 uv, inout vec3 N, inout vec3 albedo) {
    // the directions of growing u and v in the surface
    vec3 dpx = dFdx(wp), dpy = dFdy(wp);
    vec2 dux = dFdx(uv), duy = dFdy(uv);
    vec3 tu = dpx * duy.y - dpy * dux.y;
    vec3 tv = dpy * dux.x - dpx * duy.x;
    tu -= N * dot(tu, N); tv -= N * dot(tv, N);
    float lu = length(tu), lv = length(tv);
    if (lu < 1e-12 || lv < 1e-12) { g_mf_T = vec3(0.0); return; }
    tu /= lu; tv /= lv;
    bool level = abs(N.y) > 0.7;
    if (idx == -25) {
        // PAINT over insulation: bands every 2.4 m along the vessel, the rain's run-off down its
        // sides, grime where it faces the ground.
        float band = abs(fract(uv.y / 2.4 + 0.5) - 0.5) * 2.4;
        float fwb = max(fwidth(uv.y), 1e-4);
        albedo *= 1.0 - 0.35 * (1.0 - smoothstep(0.012, 0.012 + 1.5 * fwb, band)) * clamp(0.03 / fwb, 0.0, 1.0);
        float side = 1.0 - abs(N.y);
        float run = mf_noise(vec2(dot(wp.xz, vec2(0.71, 0.70)) * 7.0, wp.y * 0.45)) * 0.65 + mf_noise(vec2(dot(wp.xz, vec2(-0.70, 0.71)) * 19.0, wp.y * 0.9)) * 0.35;
        float low = smoothstep(0.35, -0.75, N.y);
        albedo = mix(albedo, albedo * vec3(0.62, 0.55, 0.44), smoothstep(0.52, 0.80, run) * side * (0.18 + 0.30 * low));
        albedo = mix(albedo, albedo * vec3(0.45, 0.44, 0.42), smoothstep(-0.25, -0.95, N.y) * (0.35 + 0.3 * mf_noise(wp.xz * 1.3)));
        albedo *= 0.94 + 0.10 * mf_noise(wp.xz * 0.33 + wp.y * 0.21);
        g_mf_T = vec3(0.0);
        return;
    }
    vec3 T = tu;
    float s = uv.x, c = uv.y;
    if (idx == -21 && level) { T = tv; s = uv.y; c = uv.x; }
    if (idx == -23 && level) {
        float r = length(uv);
        if (r > 1e-4) { T = normalize(tu * (-uv.y) + tv * uv.x); s = atan(uv.y, uv.x) * 0.35; c = r; }
    }
    vec3 B = cross(N, T);
    float fw = max(fwidth(c), 1e-6);
    float k = mf_lines(s, c, fw);
    if (idx == -24) {
        g_mf_class = 0;
        // THE JACKET: courses of sheet, each sheet a little out of flat (the broken mirror of thin
        // cladding), lapped seams, what ran down from them, dust up from the ground.
        float up = abs(tv.y);                                   // (1: v runs up the vessel)
        float row = floor(uv.y / 2.4), fv = fract(uv.y / 2.4);
        float uo = uv.x + (mod(row, 2.0) > 0.5 ? 1.5 : 0.0);
        float colm = floor(uo / 3.0), fu = fract(uo / 3.0);
        float sheet = mf_hash(vec2(row, colm));
        float fwu = max(fwidth(uv.x), 1e-4), fwv = max(fwidth(uv.y), 1e-4);
        float dv = min(fv, 1.0 - fv) * 2.4, du = min(fu, 1.0 - fu) * 3.0;
        float seam = max((1.0 - smoothstep(0.006, 0.006 + 1.5 * fwv, dv)) * clamp(0.02 / fwv, 0.0, 1.0),
                         (1.0 - smoothstep(0.006, 0.006 + 1.5 * fwu, du)) * clamp(0.02 / fwu, 0.0, 1.0));
        float flat_k = clamp(0.25 / max(fwu, fwv), 0.0, 1.0);    // (far off the sheets' tilt would only be noise)
        N = normalize(N + (tu * ((fu - 0.5) * 0.050 + (sheet - 0.5) * 0.030) + tv * ((fv - 0.5) * 0.040)) * flat_k + B * (0.05 * k));
        albedo *= (0.95 + 0.10 * sheet) * (1.0 + 0.12 * k);
        albedo *= 1.0 - 0.55 * seam;
        float below = (1.0 - fv) * 2.4;                          // (metres under the seam above)
        float run = smoothstep(0.50, 0.85, mf_noise(vec2(uv.x * 5.0, row * 7.3))) * exp(-below * 1.1) * up;
        albedo = mix(albedo, albedo * vec3(0.52, 0.47, 0.40), run * 0.45);
        float dust = (1.0 - smoothstep(0.0, 2.6, uv.y)) * up * (0.45 + 0.55 * mf_noise(uv * vec2(1.7, 0.9)));
        albedo = mix(albedo, vec3(0.36, 0.33, 0.28), dust * 0.55);
        albedo *= mix(vec3(1.0), vec3(1.03, 1.0, 0.95), mf_noise(uv * 0.21 + 3.0));
        B = cross(N, T);
        T = normalize(cross(B, N));
    } else {
        g_mf_class = 1;
        albedo *= 1.0 + 0.20 * k;
        N = normalize(N + B * (0.085 * k));
        T = normalize(T - N * dot(T, N));
    }
    g_mf_T = T;
}

// gbuffer1 of a brushed-metal pixel (material 15): the normal quantised as the target stores it,
// and class * 256 + the brush's angle in .b.
vec4 mf_gbuf1(vec2 oct, float flags) {
    vec2 e = round(clamp(oct, 0.0, 1.0) * 1023.0) / 1023.0;
    vec3 nq = people_octa_decode(e);
    vec3 b1, b2; people_frame(nq, b1, b2);
    float a = atan(dot(g_mf_T, b2), dot(g_mf_T, b1));
    int code = int(fract(a * 0.31830989 + 1.0) * 256.0) & 255;
    return vec4(e, float(g_mf_class * 256 + code) / 1023.0, flags);
}

// SOOT AND TYRES on the launch apron's concrete (slot 24), from the place in the world: the mount's
// exhaust leaves through the deflector to the east (tools/rocket/pad_kit.py), and what comes in from
// the car park turns in at the north edge. The pad's centre: terrain.h kLaunchSiteX / kLaunchSiteZ.
vec3 mf_pad_marks(vec3 albedo, vec3 wp) {
    vec2 p = wp.xz - vec2(1500.0, 830.0);
    float r = length(p);
    if (r > 75.0) return albedo;
    float n = mf_noise(vec2(atan(p.y, p.x) * 11.0, r * 0.22)) * 0.6 + mf_noise(p * 0.9) * 0.4;
    float east = smoothstep(0.55, 0.97, p.x / max(r, 1e-3));
    float plume = east * (1.0 - smoothstep(12.0, 46.0, r)) * 1.3;
    float ring = (1.0 - smoothstep(8.0, 24.0, r)) * 0.95;
    float soot = clamp(max(plume, ring) * (0.45 + 1.1 * n), 0.0, 1.0);
    albedo = mix(albedo, albedo * vec3(0.20, 0.19, 0.18), soot * 0.88);
    // tyre marks: two lanes from the car park's side (north, x 32 and 37), fading toward the tower
    float fade = smoothstep(-22.0, -50.0, p.y) * (0.4 + 0.6 * mf_noise(vec2(p.x * 0.7, p.y * 0.08)));
    if (fade > 0.01) {
        float lane = min(abs(abs(p.x - 32.0) - 0.82), abs(abs(p.x - 37.3 - 0.6 * sin(p.y * 0.07)) - 0.82));
        float tyre = (1.0 - smoothstep(0.08, 0.15, lane)) * (0.5 + 0.5 * mf_noise(vec2(p.x * 9.0, p.y * 0.6)));
        albedo *= 1.0 - 0.42 * tyre * fade;
    }
    return albedo;
}
#endif
