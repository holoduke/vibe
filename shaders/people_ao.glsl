// PEOPLE'S FINE OCCLUSION (2026-12-07, round two of the owner's "the lighting on the people is not nice ... faces flat
// in shade ... not enough detail"). The shade a face, a hand or a garment gives ITSELF at the scale of centimetres -
// the eye sockets, the sides of the nose, under the lower lip, the ear's folds, the hair line, a collar on the neck,
// the folds of a sleeve, the inside of a hand round a cup - in shade, where the sun's shadow says nothing, is what
// gives a face its form. Nothing had it: the traced occlusion rays run against the coarse copy of the body (1.2 cm in,
// 10 cm long since round one), the capsules (people_caps.glsl) are limbs, not faces.
// Here: from the depth picture round the pixel, as the drawn surface is (an alchemy-style screen-space estimate): 12
// taps in a disc of kPaoRadius metres about the pixel on screen, each the cosine-weighted share of the hemisphere over
// (P, N) its point takes, faded out past the radius (what stands well in front of the face is not its own cavity).
// The disc turns every frame (the temporal filter averages it). People's pixels only (deferred_lighting.frag); the
// result is a visibility 0..1 that multiplies the light of the place on them (the ambient, the sky, the bounce) and
// the reflection of it - not the sun or the lamps, which have shadows of their own.
// Needs u_depth, pc.inv_vp, pc.prev_vp, scene (viewport, camera_pos, rt_flags), dz_std / dz_buf.
#ifndef VIBE_PEOPLE_AO_GLSL
#define VIBE_PEOPLE_AO_GLSL

const float kPaoRadius = 0.09;     // m: an eye socket, the nose's side, a collar; not a limb (the capsules are)
const int   kPaoTaps   = 12;

float pao_ign(vec2 px, float salt) { return fract(52.9829189 * fract(dot(px + salt, vec2(0.06711056, 0.00583715)))); }

// The visibility of the place's light at P (normal N, screen uv), 0..1; 1 where the disc is under 2 pixels.
// strength: how much of the estimate is taken (1 = all).
float people_fine_ao(vec3 P, vec3 N, vec2 uv, float strength) {
    vec3  V = normalize(scene.camera_pos.xyz - P);
    vec3  side = normalize(cross(V, abs(V.y) < 0.95 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    vec4  c0 = pc.prev_vp * vec4(P, 1.0), c1 = pc.prev_vp * vec4(P + side * kPaoRadius, 1.0);
    if (c0.w <= 1e-3 || c1.w <= 1e-3) return 1.0;
    float rpx = length((c1.xy / c1.w - c0.xy / c0.w) * 0.5 * scene.viewport.xy);
    if (rpx < 2.0) return 1.0;
    rpx = min(rpx, 96.0);          // (closer than ~15 cm a disc of 96 pixels is plenty)
    float f   = float(scene.rt_flags.w & 63);
    float rot = 6.2831853 * pao_ign(gl_FragCoord.xy, f * 5.588238);
    float jit = pao_ign(gl_FragCoord.xy + 17.0, f * 3.141 + 7.0);
    float occ = 0.0;
    for (int i = 0; i < kPaoTaps; ++i) {
        float t = (float(i) + jit) / float(kPaoTaps);
        float a = rot + float(i) * 2.3999632;
        vec2  suv = uv + vec2(cos(a), sin(a)) * (rpx * t) / scene.viewport.xy;
        if (any(lessThan(suv, vec2(0.0))) || any(greaterThan(suv, vec2(1.0)))) continue;
        float zs = dz_std(textureLod(u_depth, suv, 0.0).r);
        if (zs >= 0.9999999) continue;
        vec4  w4 = pc.inv_vp * vec4(suv * 2.0 - 1.0, dz_buf(zs), 1.0);
        vec3  v  = w4.xyz / w4.w - P;
        float l  = length(v);
        if (l < 1e-4) continue;
        // (cosine-weighted: what rises over the surface's plane near the pixel; the plane itself and a slight
        //  curve - a cheek - give nothing: bias 0.12)
        float c = dot(v, N) / l;
        occ += max(c - 0.12, 0.0) * (1.0 - smoothstep(kPaoRadius * 0.7, kPaoRadius * 1.3, l));
    }
    occ *= 3.6 / float(kPaoTaps);
    return clamp(1.0 - strength * occ, 0.0, 1.0);
}

#endif
