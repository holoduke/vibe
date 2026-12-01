// quarry_region.glsl - THE SANDSTONE QUARRY's ground (2026-12-01): an open pit with benches, a ramp
// and a level works yard in the white sandstone west of the castle. CPU twin: src/engine/quarry.h
// (quarry::ground, haul, the constants) - KEEP THE TWO IN STEP.
//   qr_ground(h, wp)   the natural ground h -> the ground with the quarry (world_map.glsl wm_height,
//                      terrain_rm_noise_road.glsl rm_world_h)
//   qr_haul(wp)        0 .. 1: the quarry's working ground (floor, yard, ramp) - compacted dust and
//                      tyre tracks (terrain_rm_shading_helpers.glsl getMaterial)
//   qr_fresh(wp)       0 .. 1: inside the cut (fresh faces: no varnish, drill marks -
//                      sandstone_region.glsl sand_strata_key)
#ifndef QUARRY_REGION_GLSL
#define QUARRY_REGION_GLSL
const float QR_F = 92.0;
const vec4  QR_PIT  = vec4(-590.0, 400.0, -480.0, 470.0);
const vec4  QR_YARD = vec4(-475.0, 355.0, -340.0, 420.0);
const vec4  QR_BOX  = vec4(-680.0, 300.0, -300.0, 560.0);
bool  qr_in(vec2 p) { return p.x > QR_BOX.x && p.x < QR_BOX.z && p.y > QR_BOX.y && p.y < QR_BOX.w; }
float qr_out(vec2 p, vec4 r) { return length(max(max(r.xy - p, p - r.zw), vec2(0.0))); }
float qr_sstep(float a, float b, float x) { float t = clamp((x - a) / (b - a), 0.0, 1.0); return t * t * (3.0 - 2.0 * t); }
float qr_bench(float e) {
    if (e <= 0.0) return QR_F;
    float k = floor(e / 9.0);
    if (k >= 7.0) return QR_F + 42.0 + (e - 63.0) * 3.0;
    return QR_F + k * 6.0 + 6.0 * qr_sstep(0.0, 2.0, e - k * 9.0);
}
float qr_ramp_h(float x) { return QR_F + 12.0 * clamp((-482.0 - x) / 90.0, 0.0, 1.0); }
float qr_ground(float h, vec2 wp) {
    if (!qr_in(wp)) return h;
    float ep = qr_out(wp, QR_PIT);
    float g = min(h, qr_bench(ep));
    if (h < QR_F) g = max(g, QR_F + (h - QR_F) * qr_sstep(0.0, 20.0, ep));
    float ey = qr_out(wp, QR_YARD);
    if (ey < 30.0) g = QR_F + (g - QR_F) * qr_sstep(0.0, 30.0, ey);
    if (wp.x < -480.0 && wp.x > -606.0) {
        float r = qr_ramp_h(wp.x);
        float wx = 1.0 - qr_sstep(-482.0, -480.0, wp.x);
        if (wp.y < 471.0) g = max(g, r - (471.0 - wp.y) * 1.4 - (1.0 - wx) * 50.0);
        float wz = qr_sstep(470.0, 471.0, wp.y) * (1.0 - qr_sstep(481.0, 482.0, wp.y)) * wx;
        g += (r - g) * wz;
    }
    return g;
}
float qr_haul(vec2 wp) {
    if (!qr_in(wp)) return 0.0;
    float w = 1.0 - qr_sstep(0.0, 2.0, min(qr_out(wp, QR_PIT), qr_out(wp, QR_YARD)));
    if (wp.x < -480.0 && wp.x > -606.0 && wp.y > 470.0 && wp.y < 482.0) w = 1.0;
    return w;
}
// THE WORKING GROUND'S COLOUR (2026-12-01, polish: "too white - tan / buff dusty sandstone grit"): crushed
// sandstone driven hard. Buff grit wandering at three scales between a pale tan and a darker brown; the
// lorries' lanes (the yard's in-lane z 388 and out-lane z 400, the floor's way to the face) as two darker,
// smoother wheel paths each; damp patches (darker, cooler) where the ground lies low; oil stains round the
// plant, the loader's bay, the fuel tank and the weighbridge; fine grain close by. d: metres from the eye.
float qr_h21(vec2 p) { vec3 p3 = fract(vec3(p.xyx) * 0.1031); p3 += dot(p3, p3.yzx + 33.33); return fract((p3.x + p3.y) * p3.z); }
float qr_vn(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(qr_h21(i), qr_h21(i + vec2(1.0, 0.0)), f.x), mix(qr_h21(i + vec2(0.0, 1.0)), qr_h21(i + vec2(1.0, 1.0)), f.x), f.y);
}
float qr_paths(vec2 p) {          // 0 .. 1: on a wheel path
    float w = 0.0;
    float wob = 0.5 * (qr_vn(p * 0.11) - 0.5);
    if (p.x > -476.0 && p.x < -338.0) {
        for (int k = 0; k < 2; ++k) {
            float zc = (k == 0 ? 388.0 : 400.0) + wob;
            float a = abs(abs(p.y - zc) - 0.95);                 // (two wheels 1.9 m apart)
            w = max(w, 1.0 - smoothstep(0.25, 0.65, a));
        }
    }
    // the floor's way from the yard to the excavator at the south-west face
    if (p.x < -470.0 && p.x > -560.0 && p.y > 395.0 && p.y < 470.0) {
        float zc = 400.0 + (-470.0 - p.x) * 0.66 + wob;
        float a = abs(abs(p.y - zc) - 1.2);
        w = max(w, (1.0 - smoothstep(0.3, 0.8, a)) * 0.8);
    }
    return w;
}
vec3 qr_grit(vec2 p, float d) {
    float n1 = qr_vn(p * 0.045), n2 = qr_vn(p * 0.21 + 7.1), n3 = qr_vn(p * 1.3 + 3.3);
    vec3 buff = vec3(0.36, 0.28, 0.19), tan_ = vec3(0.43, 0.35, 0.25), brown = vec3(0.29, 0.22, 0.15);
    vec3 c = mix(buff, tan_, smoothstep(0.35, 0.8, n1));
    c = mix(c, brown, smoothstep(0.55, 0.85, n2) * 0.6);
    c *= mix(0.9, 1.08, n3 * (1.0 - smoothstep(20.0, 60.0, d)) + 0.5 * smoothstep(20.0, 60.0, d));
    float path = qr_paths(p);
    c = mix(c, c * vec3(0.76, 0.75, 0.76), path);                                 // compacted, darker, a little greyer
    float damp = smoothstep(0.66, 0.80, qr_vn(p * 0.06 + 11.0)) * (1.0 - 0.5 * path);
    c = mix(c, c * vec3(0.62, 0.62, 0.66), damp);
    float oil = 0.0;
    const vec2 spots[5] = vec2[5](vec2(-462.0, 372.0), vec2(-445.0, 404.0), vec2(-410.0, 366.0), vec2(-363.0, 400.0), vec2(-480.0, 372.0));
    for (int i = 0; i < 5; ++i) {
        float r = length(p - spots[i]);
        if (r < 14.0) oil = max(oil, (1.0 - smoothstep(4.0, 14.0, r)) * smoothstep(0.62, 0.72, qr_vn(p * 0.7 + float(i) * 5.3)));
    }
    c = mix(c, vec3(0.07, 0.06, 0.05), oil * 0.75);
    return c;
}
// Inside the cut: within the benches' reach of the floor (the natural ground decides where they end).
float qr_fresh(vec2 wp) {
    if (!qr_in(wp)) return 0.0;
    return 1.0 - qr_sstep(60.0, 72.0, qr_out(wp, QR_PIT));
}
// A fresh cut face's key (sand_strata_key's): no varnish (it is weeks old, not centuries), and the
// half-barrels of the drill holes - vertical grooves every 0.75 m along the face, a 6 m bench high,
// a little darker (the drill's dust and the shadow in them) - and the blast's broken lip at the top.
float qr_face_key(vec3 p, vec3 n, float key, float px) {
    float w = qr_fresh(p.xz);
    if (w <= 0.0) return key;
    float steep = 1.0 - smoothstep(0.30, 0.65, abs(n.y));
    if (steep <= 0.0) return key;
    float k = mix(key, min(key, 0.45), steep * w);                       // (fresh: the varnish taken off)
    float u = abs(n.x) > abs(n.z) ? p.z : p.x;
    float hole = abs(fract(u / 0.75) - 0.5) * 2.0;                        // 0 in a groove .. 1 between
    float groove = (1.0 - smoothstep(0.08, 0.22, hole)) * (1.0 - smoothstep(0.05, 0.25, px));
    return mix(k, 0.62, groove * steep * w * 0.85);
}
#endif
