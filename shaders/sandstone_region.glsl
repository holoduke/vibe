// sandstone_region.glsl - WHERE THE WHITE SANDSTONE IS (2026-12-01): 0..1 at a place (x, z),
// home coordinates. The ground there turns sandy cream (terrain_rm_shading_helpers.glsl
// getMaterial) and the sandstone formations stand on it (src/engine/vk_engine/rock_sandstone.cpp
// places them by the same rule). CPU twin: rockf::sand_ground (rock_sandstone.cpp) - KEEP THE TWO
// IN STEP (constants, hashes and order of operations).
//   * THE SANDSTONE COUNTRY: a lobe round (830, 240), about 230 m across its radius, its edge bent
//     by +-70 m of a 150 m noise, faded over 60 m - the lower valley of the stream and the slopes
//     north of the river there;
//   * THE RIVER'S BANKS: 16 - 70 m from the river's course line, in stretches (a slow noise along
//     the course decides which), not by the castle's lake (s < 450 m) nor by the mouth (s > 2050 m);
//   * broken up by a 28 m noise (patches of plain ground between).
#ifndef SANDSTONE_REGION_GLSL
#define SANDSTONE_REGION_GLSL
// (the river's course: river_line.glsl's wm_riv / kRivCum, copied under names of its own - some
//  shaders that include this one define those names themselves without the include guard)
const vec2 sg_riv[26] = vec2[26](vec2(62.0, 36.0), vec2(86.0, 70.0), vec2(100.0, 112.0), vec2(96.0, 170.0), vec2(74.0, 228.0), vec2(56.0, 290.0), vec2(22.0, 350.0), vec2(48.0, 406.0), vec2(150.0, 412.0), vec2(248.0, 470.0), vec2(344.0, 536.0), vec2(410.0, 628.0), vec2(504.0, 634.0), vec2(600.0, 570.0), vec2(696.0, 536.0), vec2(792.0, 474.0), vec2(888.0, 456.0), vec2(984.0, 456.0), vec2(1080.0, 410.0), vec2(1176.0, 410.0), vec2(1272.0, 486.0), vec2(1368.0, 552.0), vec2(1464.0, 584.0), vec2(1600.0, 604.0), vec2(1752.0, 616.0), vec2(1950.0, 620.0));
const float sg_cum[26] = float[26](0.0, 41.6, 85.9, 144.0, 206.1, 270.6, 339.6, 401.3, 503.5, 617.4, 733.9, 847.1, 941.3, 1056.7, 1158.5, 1272.8, 1370.5, 1466.5, 1572.9, 1668.9, 1791.4, 1907.9, 2009.1, 2146.5, 2299.0, 2497.0);

float sg_h21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float sg_vn(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(sg_h21(i), sg_h21(i + vec2(1.0, 0.0)), f.x), mix(sg_h21(i + vec2(0.0, 1.0)), sg_h21(i + vec2(1.0, 1.0)), f.x), f.y);
}
float sand_ground(vec2 p) {
    // (far from both: nothing - the course runs x 22 .. 1950, z 36 .. 634)
    if (p.x < -120.0 || p.x > 2150.0 || p.y < -150.0 || p.y > 800.0) return 0.0;
    float r = length(p - vec2(830.0, 240.0));
    float e = 230.0 + 140.0 * (sg_vn(p * (1.0 / 150.0) + vec2(5.3, 1.7)) - 0.5);
    float A = 1.0 - smoothstep(e - 60.0, e, r);
    float best = 1e9, s = 0.0;
    for (int i = 0; i < 25; ++i) {
        vec2 a = sg_riv[i], b = sg_riv[i + 1], ab = b - a;
        float t = clamp(dot(p - a, ab) / dot(ab, ab), 0.0, 1.0);
        float d = length(p - a - ab * t);
        if (d < best) { best = d; s = sg_cum[i] + t * (sg_cum[i + 1] - sg_cum[i]); }
    }
    float dr = best + 20.0 * (sg_vn(p * (1.0 / 40.0) + vec2(2.2, 8.1)) - 0.5);
    float band = smoothstep(14.0, 22.0, best) * (1.0 - smoothstep(50.0, 75.0, dr));
    float stretch = smoothstep(0.42, 0.58, sg_vn(vec2(s * (1.0 / 260.0), 3.7))) * smoothstep(400.0, 500.0, s) * (1.0 - smoothstep(1950.0, 2050.0, s));
    float w = max(A, band * stretch);
    return clamp(w * mix(0.62, 1.0, sg_vn(p * (1.0 / 28.0) + vec2(11.1, 4.2))), 0.0, 1.0);
}

// THE SANDSTONE'S COLOUR KEY -> colour (the formations' scale of albedo; rock_form.glsl rf_sand_colour
// and the terrain's cliffs here take it). 0 .. 0.55 the beds: cream-white, warm cream, pale pink,
// ochre; 0.6 .. 1 desert varnish, the dark streaks down a face.
// (2026-12-01, third pass - "pale grey-cream in the middle distance": the second pass's colours had
//  almost no chroma (blue / red 0.80 for the cream), and under the sky's blue fill a shaded face of
//  them came out a neutral grey. The same lightness, the warmth of real cream sandstone: blue / red
//  0.69 for the cream-white, the pink and the ochre a little stronger.)
vec3 sand_key_colour(float t) {
    if (t < 0.15) return mix(vec3(0.84, 0.74, 0.58), vec3(0.82, 0.68, 0.50), t / 0.15);
    if (t < 0.32) return mix(vec3(0.82, 0.68, 0.50), vec3(0.82, 0.62, 0.52), (t - 0.15) / 0.17);
    if (t < 0.55) return mix(vec3(0.82, 0.62, 0.52), vec3(0.78, 0.54, 0.32), (t - 0.32) / 0.23);
    if (t < 0.60) return mix(vec3(0.78, 0.54, 0.32), vec3(0.66, 0.50, 0.36), (t - 0.55) / 0.05);
    float v = (t - 0.6) / 0.4;
    return mix(vec3(0.66, 0.50, 0.36), vec3(0.30, 0.20, 0.13), v * v * 0.85);
}
// The mean of the beds' colours (what bounce light and the far picture take): sand_key_colour's
// average over the formations' keys.
const vec3 kSandMeanColour = vec3(0.80, 0.66, 0.50);

// A KEY FROM LEVEL STRATA in the world, for sandstone surfaces with no baked key - the terrain's own
// steep faces and the cliff walls standing in the sandstone country (normal index -12): level beds
// 0.8 - 2 m thick whose line wanders a little, each its own tone (mostly cream, some pink, now and
// then ochre), laminae inside a bed, a thin iron band at the foot of some beds, and on faces that
// stand up the varnish hanging in streaks. `px`: metres a pixel covers - the fine lines fade out
// before they are smaller than a pixel, the beds before they alias.
float sand_strata_key(vec3 p, vec3 n, float px) {
    float y  = p.y + 1.4 * (sg_vn(p.xz * (1.0 / 41.0) + vec2(1.3, 7.7)) - 0.5) + 0.4 * (sg_vn(p.xz * (1.0 / 9.0) + vec2(3.1, 0.4)) - 0.5);
    float b  = y / 1.35;
    float bi = floor(b), bf = b - bi;
    float hs = sg_h21(vec2(bi, 17.0));
    float key = 0.52 * hs * hs;                                           // (mostly cream, a few pink, the odd ochre bed)
    float fine = 1.0 - smoothstep(0.06, 0.25, px);
    key += 0.05 * (fract(bf * 5.0 + 0.3 * sg_vn(p.xz * 0.5)) - 0.5) * fine;                 // laminae
    key = mix(key, 0.50, step(0.78, sg_h21(vec2(bi, 41.0))) * (1.0 - smoothstep(0.0, 0.07, bf)) * fine);   // an iron band
    key = mix(key, 0.12, smoothstep(0.4, 1.2, px));                       // (far: the beds' mean)
    float steep = 1.0 - smoothstep(0.35, 0.7, abs(n.y));
    float u  = abs(n.x) > abs(n.z) ? p.z : p.x;
    float s  = sg_vn(vec2(u * 0.33, p.y * 0.045 + 5.0)) * 0.7 + sg_vn(vec2(u * 1.1, p.y * 0.12)) * 0.3;
    float varnish = smoothstep(0.66, 0.88, s) * steep;
    return clamp(mix(key, 0.62 + 0.3 * s, varnish * mix(0.45, 0.8, fine)), 0.0, 1.0);
}
#endif
