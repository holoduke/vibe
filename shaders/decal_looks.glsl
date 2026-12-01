// decal_looks.glsl - what a box decal looks like where it lands: the one table of decal looks
// (the "atlas" - generated here, Vibe has no decal textures). Used by both decal routes:
//   * ground_decals.glsl (the CPU-culled list read in deferred_lighting.frag; VIBE_NO_GPU_DECALS=1),
//   * gpu_decal_apply.comp (the GPU decal store, culled and binned on the GPU; vk_engine/gpu_decals.cpp).
//
// Looks (kind): 1 moss, 2 damp streaks, 3 dirt, 4 oil, 5 leaf litter, 6 cracks, 7 mud, 8 scorch
// (the gun's marks on the still world), 9 a bullet's hole, 10 dried blood, 11 tyre rubber (a
// skid / brake mark: the box's x axis along the travel), 12 crater earth (scorched, thrown soil),
// 13 a wet patch (wetness only). The box: three half axes, ax and az in the surface, ay the
// projection axis (out of the surface); l = the point in box units (-1..1 each way).
//
// The reference game's HEIGHT-AWARE blend `alpha *= 1 - saturate(30 h^2 (1 - ratio))`: what
// stands out of the surface (stones of a wall, clods of the ground; h = the surface's height
// 0..1 above 0.4) pokes through; ratio 1 covers everything.
#ifndef DECAL_LOOKS_GLSL
#define DECAL_LOOKS_GLSL

float gd_h21(vec2 p) { vec3 p3 = fract(vec3(p.xyx) * 0.1031); p3 += dot(p3, p3.yzx + 33.33); return fract((p3.x + p3.y) * p3.z); }
float gd_vn(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(gd_h21(i), gd_h21(i + vec2(1.0, 0.0)), f.x), mix(gd_h21(i + vec2(0.0, 1.0)), gd_h21(i + vec2(1.0, 1.0)), f.x), f.y);
}
float gd_fbm(vec2 p) { return gd_vn(p) * 0.55 + gd_vn(p * 2.3 + 7.1) * 0.30 + gd_vn(p * 5.1 + 3.3) * 0.15; }

const int kGdMoss = 1, kGdDamp = 2, kGdDirt = 3, kGdOil = 4, kGdLitter = 5, kGdCrack = 6, kGdMud = 7,
          kGdScorch = 8, kGdHole = 9, kGdBlood = 10, kGdTyre = 11, kGdCrater = 12, kGdWet = 13;

// a: how much the decal covers this point (0 = nothing); col / rgh / nn: what it puts there;
// wet: how wet it makes the surface (darker, smoother - applied by the caller where allowed).
struct GdLook { float a; vec3 col; float rgh; vec3 nn; float wet; };

// kind: the look; omni: takes any face (else only faces turned to +ay); l: the point in box units;
// r: the point minus the box's centre (metres); axn / an / azn: the box's unit axes;
// strength 0..1, seed, ratio (height-aware blend); albedo / N / rough / h: the surface as it is.
GdLook gd_look(int kind, bool omni, vec3 l, vec3 r, vec3 axn, vec3 an, vec3 azn,
               float strength, float seed, float ratio, vec3 albedo, vec3 N, float rough, float h) {
    GdLook o;
    o.a = 0.0; o.col = albedo; o.rgh = rough; o.nn = N; o.wet = 0.0;
    float facing = omni ? 1.0 : smoothstep(0.15, 0.5, dot(N, an));
    if (facing <= 0.0) return o;
    vec2 uv = l.xz;                                   // -1..1 across the box
    vec2 wuv = vec2(dot(r, axn), dot(r, azn));        // metres in the box's plane
    float shape = gd_fbm(wuv * 0.9 + seed * 17.0);
    // the box's edges: ragged, not square
    // (moss and damp on a wall reach right down to its foot: their box is not faded at the bottom;
    //  a tyre mark's strip is only faded across - its pieces overlap along the way it went)
    float edge;
    if (kind == kGdTyre) edge = (1.0 - smoothstep(0.62, 1.0, abs(uv.y))) * (1.0 - smoothstep(0.55, 1.0, abs(uv.x)));
    else edge = 1.0 - smoothstep(0.55 + 0.25 * shape, 1.0, max(abs(uv.x), (kind == kGdMoss || kind == kGdDamp) ? max(uv.y, 0.0) : abs(uv.y)));
    float proj = 1.0 - smoothstep(0.7, 1.0, abs(l.y));
    float a = strength * edge * proj * facing;
    vec3  col = albedo; float rgh = rough; vec3 nn = N;
    float foot = 0.0;                                 // (moss: how much is the closed band at the ground)
    float wet = 0.0;
    if (kind == kGdMoss) {          // moss: green clumps, thickest low down (uv.y = up the wall: -1 at the foot)
        // a closed band at the ground, ragged on top; above it patches that keep to the joints
        // (the height-aware blend below: near the foot the stones are covered too)
        float up = uv.y * 0.5 + 0.5;                          // 0 at the foot, 1 at the box's top
        float band = 1.0 - smoothstep(0.48, 0.70, up + 0.25 * (gd_fbm(vec2(wuv.x * 1.7, seed * 3.0)) - 0.5));
        float patches = smoothstep(0.50, 0.66, gd_fbm(wuv * 3.1 + seed * 5.0)) * (1.0 - smoothstep(0.6, 1.0, up));
        a *= max(band, patches);
        foot = band;
        col = mix(vec3(0.045, 0.080, 0.022), vec3(0.10, 0.14, 0.040), gd_vn(wuv * 11.0 + seed)) * mix(0.8, 1.15, gd_vn(wuv * 37.0));
        rgh = 0.9;
    } else if (kind == kGdDamp) {   // damp: dark streaks running down, wettest at the foot
        float s = smoothstep(0.35, 0.75, gd_vn(vec2(wuv.x * 2.4 + seed * 9.0, wuv.y * 0.25)));
        a *= mix(0.55, 1.0, s) * (1.0 - smoothstep(-0.4, 1.0, uv.y + 0.3 * (s - 0.5)));      // (a damp zone, streaks running up out of it)
        col = albedo * vec3(0.52, 0.55, 0.52);
        rgh = rough * 0.55;
    } else if (kind == kGdDirt) {   // dirt: a grey-brown film in patches
        a *= smoothstep(0.35, 0.65, shape) * 0.8;
        col = mix(albedo, vec3(0.13, 0.11, 0.085), 0.7);
        rgh = min(1.0, rough + 0.15);
    } else if (kind == kGdOil) {    // oil: a dark stain, a darker ring, glossy
        float rr = length(uv * vec2(1.0, 1.0 + 0.3 * seed)) + 0.25 * (shape - 0.5);
        a *= 1.0 - smoothstep(0.55, 0.85, rr);
        col = albedo * mix(0.30, 0.18, smoothstep(0.45, 0.7, rr));
        // a faint rainbow sheen in the stain (thin-film colours by a slow noise), dull - at a
        // gloss of 0.28 it was a mirror of the sun
        float film = gd_fbm(wuv * 1.7 + seed * 7.0) * 6.2832;
        col *= 1.0 + 0.35 * (1.0 - smoothstep(0.2, 0.6, rr)) * (vec3(cos(film), cos(film - 2.094), cos(film + 2.094)) * 0.5);
        rgh = 0.75;                 // (at a grazing view lower read as a pale disc of sky)
    } else if (kind == kGdLitter) { // leaf litter: single leaves, autumn colours, thicker at the foot of the wall
        vec2 cell = floor(wuv * 7.0);
        float lh = gd_h21(cell + seed * 31.0);
        vec2 fp = fract(wuv * 7.0) - 0.5;
        float leaf = 1.0 - smoothstep(0.18, 0.34, length(fp * vec2(1.0, 1.7)));
        a *= leaf * step(0.35, lh) * smoothstep(0.3, 0.6, shape + 0.3 * (-uv.y));
        col = mix(vec3(0.30, 0.13, 0.035), vec3(0.42, 0.30, 0.07), gd_h21(cell + 3.1)) * mix(0.6, 1.0, lh);
        rgh = 0.85;
        nn = normalize(N + vec3(fp.x, 0.0, fp.y) * 0.6 * leaf);
    } else if (kind == kGdCrack) {  // cracks: dark thin lines along a noise's zero
        float cn = gd_fbm(wuv * 1.3 + seed * 4.0);
        float line = 1.0 - smoothstep(0.0, 0.018, abs(cn - 0.5));
        a *= line * smoothstep(0.3, 0.6, gd_vn(wuv * 0.8 + 2.0));
        col = albedo * 0.35;
        rgh = rough;
    } else if (kind == kGdMud) {    // mud: dark, wet, flat
        a *= smoothstep(0.30, 0.55, shape);
        col = mix(vec3(0.075, 0.058, 0.040), vec3(0.11, 0.085, 0.055), gd_vn(wuv * 5.0));
        rgh = mix(0.35, 0.75, gd_vn(wuv * 2.0 + 9.0));
        nn = normalize(mix(N, an, 0.6));
    } else if (kind == kGdScorch) { // scorch: soot, densest in the middle
        float rr = length(uv) + 0.3 * (shape - 0.5);
        a *= 1.0 - smoothstep(0.25, 0.95, rr);
        col = albedo * 0.12;
        rgh = 0.95;
    } else if (kind == kGdHole) {   // a bullet's hole: a dark pit and a pale chipped ring
        float rr = length(uv);
        float pit = 1.0 - smoothstep(0.18, 0.28, rr), ring = smoothstep(0.2, 0.32, rr) * (1.0 - smoothstep(0.4, 0.7, rr));
        col = mix(albedo * 1.25, vec3(0.03), pit);
        a *= max(pit, ring * 0.5);
        rgh = 0.9;
    } else if (kind == kGdBlood) {  // dried blood: a dark red-brown blot with a darker rim, satellite drops round it
        float rr = length(uv) + 0.35 * (gd_fbm(uv * 2.5 + seed * 13.0) - 0.5);
        float blot = 1.0 - smoothstep(0.55, 0.75, rr);
        vec2 sc = floor(uv * 6.0);
        float sat = step(0.86, gd_h21(sc + seed * 7.0)) * (1.0 - smoothstep(0.18, 0.32, length(fract(uv * 6.0) - 0.5)));
        a *= max(blot, sat * (1.0 - smoothstep(0.7, 1.0, length(uv))));
        float rim = smoothstep(0.35, 0.65, rr);
        col = mix(vec3(0.115, 0.018, 0.012), vec3(0.060, 0.010, 0.008), rim) * mix(0.85, 1.1, gd_vn(wuv * 30.0 + seed));
        rgh = mix(0.45, 0.7, rim);
    } else if (kind == kGdTyre) {   // tyre rubber: a dark strip with the tread's ribs, a little glossy
        float across = uv.y;
        float ribs = 0.72 + 0.28 * smoothstep(-0.2, 0.6, sin(across * 11.0 + seed * 3.0));
        float smear = 0.75 + 0.25 * gd_vn(vec2(wuv.x * 0.7 + seed * 5.0, across * 2.0));
        a *= ribs * smear;
        col = albedo * 0.22 + vec3(0.008);
        rgh = rough * 0.8;
    } else if (kind == kGdCrater) { // crater earth: burnt soil in the bowl, thrown dark earth round it
        float rr = length(uv) + 0.25 * (shape - 0.5);
        a *= 1.0 - smoothstep(0.62, 1.0, rr);
        float burnt = 1.0 - smoothstep(0.15, 0.55, rr);
        col = mix(vec3(0.09, 0.070, 0.050), vec3(0.025, 0.021, 0.018), burnt) * mix(0.75, 1.2, gd_vn(wuv * 3.0 + seed));
        rgh = 0.95;
        nn = normalize(mix(N, an, 0.3));
    } else if (kind == kGdWet) {    // a wet patch: only wetness (a spill, a puddle's edge)
        a *= smoothstep(0.3, 0.6, shape);
        wet = 1.0;
    }
    // HEIGHT-AWARE: the surface's high points poke through
    float hx = max(h - 0.40, 0.0);
    a *= 1.0 - clamp(30.0 * hx * hx * (1.0 - max(ratio, 0.85 * foot)), 0.0, 1.0);
    o.a = clamp(a, 0.0, 1.0);
    o.col = col; o.rgh = rgh; o.nn = nn; o.wet = wet;
    return o;
}
#endif
