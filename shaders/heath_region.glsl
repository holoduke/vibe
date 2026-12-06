// heath_region.glsl - WHERE THE HEATH GROWS (2026-12-06): the red and purple grassland by the dirt
// tracks - plume grass whose seed heads stand as a pink haze, heather cushions, rusty tussocks.
// One rule for the placement (tuft_place.comp), for the ground under it and its colour from afar
// (terrain_rm_main_light.glsl) and for the turf that stands in it. Home coordinates, as
// sandstone_region.glsl. CPU twin: engine/heath.h (tests `[heath]`) - KEEP THE TWO IN STEP
// (constants, hashes, order of operations).
//
//   heath_open(xz)   0..1, places only: how much of the land the heath may take there -
//                    along the hill track (its verges and the land above and below it, fading
//                    out by 60 m), round its pull-out, the showpiece hillside inside and round
//                    the track's loop below the valley's head, a sweep on the slope east of the
//                    pull-out; and at the dirt race track: its infield and the land round it.
//                    0 everywhere else (two boxes are tested first: nothing is worked out
//                    away from them).
//   heath_cover(xz, h, n, water)
//                    0..1: the heath itself - DRIFTS AND BANDS, not a carpet: a warped noise
//                    in three sizes (bands some 40 m long and half as wide, lobes of 13 m,
//                    a frayed edge of 4 m) cut by a threshold that `open` lowers; denser on
//                    ground that slopes 8 degrees and more and on the faces turned to the midday sun (+z), none
//                    within 2.5 m of the water's level, on ground steeper than ~33 degrees,
//                    or from 76 - 86 m up (the snow's country; the placement's own snow rule
//                    thins it before that).
#ifndef HEATH_REGION_GLSL
#define HEATH_REGION_GLSL
float hr_h21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float hr_vn(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hr_h21(i), hr_h21(i + vec2(1.0, 0.0)), f.x), mix(hr_h21(i + vec2(0.0, 1.0)), hr_h21(i + vec2(1.0, 1.0)), f.x), f.y);
}
float hr_seg(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a, ba = b - a;
    return length(pa - ba * clamp(dot(pa, ba) / dot(ba, ba), 0.0, 1.0));
}
float hr_blob(vec2 p, vec2 c, float r, float soft) { return 1.0 - smoothstep(r - soft, r, distance(p, c)); }

// The hill track's line (highway.cpp build_hill_track: its points every 60 m, from the first one
// north of the river to the last below the snow - `[hilltrack]` in the log).
const int  kHeathTrackN = 17;
const vec2 kHeathTrack[17] = vec2[17](
    vec2(948.0, 369.0), vec2(912.0, 321.0), vec2(926.0, 270.0), vec2(984.0, 269.0), vec2(1031.0, 302.0), vec2(1087.0, 305.0),
    vec2(1134.0, 272.0), vec2(1110.0, 220.0), vec2(1068.0, 179.0), vec2(1012.0, 158.0), vec2(967.0, 125.0), vec2(1000.0, 81.0),
    vec2(1059.0, 81.0), vec2(1100.0, 122.0), vec2(1137.0, 165.0), vec2(1175.0, 129.0), vec2(1149.0, 78.0));

float heath_open(vec2 p) {
    float o = 0.0;
    if (p.x > 840.0 && p.x < 1260.0 && p.y > -10.0 && p.y < 440.0) {
        // THE HILL TRACK: its verges and the slopes it crosses
        float d = 1e9;
        for (int i = 0; i + 1 < kHeathTrackN; ++i) d = min(d, hr_seg(p, kHeathTrack[i], kHeathTrack[i + 1]));
        d += 26.0 * (hr_vn(p * (1.0 / 31.0) + vec2(4.7, 2.2)) - 0.5);
        o = 0.60 * (1.0 - smoothstep(12.0, 62.0, d));
        // the showpiece: the hillside inside and round the loop below the valley's head
        o = max(o, hr_blob(p, vec2(1052.0, 126.0), 150.0 + 50.0 * (hr_vn(p * (1.0 / 90.0) + vec2(1.9, 8.3)) - 0.5), 80.0));
        // a sweep on the slope east of the pull-out, and the pull-out itself
        o = max(o, 0.80 * hr_blob(p, vec2(1078.0, 258.0), 88.0, 60.0));
        o = max(o, 0.85 * hr_blob(p, vec2(978.0, 267.0), 52.0, 36.0));
    } else if (p.x > 900.0 && p.x < 1440.0 && p.y > 2060.0 && p.y < 2600.0) {
        // THE DIRT RACE TRACK: its infield and the land round it (the track's own bed, banks and
        // paddock are cleared where the grass's masks are made)
        float e = 60.0 * (hr_vn(p * (1.0 / 80.0) + vec2(6.1, 3.4)) - 0.5);
        o = 0.78 * hr_blob(p, vec2(1168.0, 2330.0), 140.0 + e, 90.0);
        o = max(o, 0.50 * hr_blob(p, vec2(1168.0, 2330.0), 255.0 + e, 80.0));
    }
    return o;
}

// The drifts' pattern alone (0..1), for a share `open` of the land.
float heath_drift(vec2 p, float open) {
    if (open <= 0.004) return 0.0;
    vec2 w = vec2(hr_vn(p * (1.0 / 64.0) + vec2(3.1, 7.7)), hr_vn(p * (1.0 / 64.0) + vec2(9.4, 1.3))) - 0.5;
    vec2 q = p + w * 44.0;
    // (bands: the first noise is stretched 2 : 1 along a line turned 30 degrees off the x axis)
    vec2 qb = vec2(0.866 * q.x + 0.5 * q.y, -0.5 * q.x + 0.866 * q.y) * vec2(1.0 / 44.0, 1.0 / 21.0);
    float n = 0.58 * hr_vn(qb) + 0.28 * hr_vn(q * (1.0 / 13.0) + vec2(5.5, 0.9)) + 0.14 * hr_vn(p * (1.0 / 4.3) + vec2(2.4, 6.6));
    float th = mix(0.80, 0.42, clamp(open, 0.0, 1.0));
    return smoothstep(th - 0.085, th + 0.085, n) * smoothstep(0.0, 0.12, open);
}

// (`open`: heath_open(p), for a caller that has it already)
float heath_cover_open(vec2 p, float open, float h, vec3 n, float water) {
    if (open <= 0.004) return 0.0;
    float steep = 1.0 - n.y;
    // (heather takes the slopes and the sunny faces before the level ground)
    open = clamp(open + 0.26 * smoothstep(0.01, 0.07, steep) * (0.35 + 0.65 * smoothstep(-0.25, 0.25, n.z)) - 0.08, 0.0, 1.0);
    float k = heath_drift(p, open);
    k *= smoothstep(water + 2.5, water + 6.0, h) * (1.0 - smoothstep(76.0, 86.0, h));
    k *= 1.0 - smoothstep(0.13, 0.20, steep);
    return k;
}
float heath_cover(vec2 p, float h, vec3 n, float water) { return heath_cover_open(p, heath_open(p), h, n, water); }

// A CLUMP'S COLOUR (linear albedo of what flowers on it). kind: 0 the plume grass's seed heads,
// 1 heather, 2 the rusty tussocks. `hue` 0..1 runs wine red -> magenta -> violet (the placement
// mixes a slow noise into it, so a drift has zones of one shade); `pale` over 0.90: one of the
// bleached, straw-coloured ones (heather: spent brown bells); `v`: its own brightness.
vec3 heath_clump_colour(int kind, float hue, float pale, float v) {
    vec3 c;
    if (kind == 0) {
        c = hue < 0.5 ? mix(vec3(0.230, 0.050, 0.085), vec3(0.310, 0.090, 0.190), hue * 2.0)
                      : mix(vec3(0.310, 0.090, 0.190), vec3(0.200, 0.095, 0.250), hue * 2.0 - 1.0);
        if (pale > 0.90) c = vec3(0.33, 0.27, 0.16);
    } else if (kind == 1) {
        c = hue < 0.5 ? mix(vec3(0.150, 0.040, 0.072), vec3(0.185, 0.055, 0.135), hue * 2.0)
                      : mix(vec3(0.185, 0.055, 0.135), vec3(0.125, 0.058, 0.160), hue * 2.0 - 1.0);
        if (pale > 0.90) c = vec3(0.13, 0.085, 0.058);
    } else {
        c = mix(vec3(0.200, 0.075, 0.028), vec3(0.275, 0.135, 0.042), hue);
        if (pale > 0.90) c = vec3(0.29, 0.23, 0.10);
    }
    return c * (0.82 + 0.36 * v);
}
#endif
