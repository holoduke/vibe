// The world, as one formula at every zoom level.
//
// Included by terrain_rm_noise_road.glsl (the raymarched landscape) and by
// compose.frag (the planet seen from high up and from space). It is the
// SAME text in both, so what is seen from orbit is what is found on the way
// down - there is no second map to keep in step.
//
// The includer defines WM_NOISE(p): 2D value noise 0..1 (both use the same
// hash).
//
// Zoom levels, coarse to fine:
//   continents and oceans      wm_continent: a warped fractal, 2400 .. 150 km
//   coasts, bays, capes        the same function's detail band, 90 .. 5 km
//   coastal plain / sea bed    wm_height: how the land meets the water
//   hills and mountain ranges  wm_height: where the land is low or high
//   the landscape itself       the caller's height formula `a` (0..1):
//                              ridges, valleys, down to metres
//
// Map position: km from home (east = +x). Near home the map is flat; on the
// planet it is the azimuthal map around home (compose.frag makes that).

float wm_fbm(vec2 p) {
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 5; ++i) {
        s += a * WM_NOISE(p);
        p = mat2(0.8, -0.6, 0.6, 0.8) * p * 2.03 + 17.1;
        a *= 0.5;
    }
    return s / 0.96875;                                        // 0..1
}

float wm_fbm3(vec2 p) {
    return (0.5 * WM_NOISE(p) + 0.25 * WM_NOISE(mat2(0.8, -0.6, 0.6, 0.8) * p * 2.03 + 17.1) +
            0.125 * WM_NOISE(p * 4.1 - 9.4)) / 0.875;
}

// > 0: land, < 0: sea. The size says how far inland / out to sea, in
// "continent units" (0.01 is roughly a kilometre near a coast).
float wm_continent(vec2 mk) {
    // Continents: a fractal with its coordinates bent by a second noise, which
    // is what gives coastlines their peninsulas and gulfs instead of blobs.
    vec2 q = mk * 0.00042;
    vec2 bend = vec2(WM_NOISE(q * 2.3 + 5.2), WM_NOISE(q * 2.3 + 91.7)) - 0.5;
    float v = wm_fbm(q + bend * 0.55 + 21.3) - 0.5;
    // Home lies inside a continent (its heart is 600 km to the west), on its east coast:
    // the ocean begins just behind home's mountains, under 2 km east, and runs on for hundreds of km. Both are
    // laid out on a bent copy of the map (a few km of bend near home, tens of km far
    // away), or that coast would be a ruled line on the planet.
    vec2 wq = mk + (vec2(wm_fbm3(mk * 0.013 + 3.3), wm_fbm3(mk * 0.013 + 47.9)) - 0.5) * mix(3.0, 60.0, smoothstep(4.0, 90.0, length(mk)));
    // (broad and gentle, so the continent keeps the fractal's own outline)
    v += 0.20 * (1.0 - smoothstep(250.0, 1600.0, length(wq - vec2(-600.0, 0.0))));
    // (a round basin 650 km across whose rim passes just east of home - round, so that from orbit
    // it is a sea among the fractal's own, not a box)
    // Away from home its outline wanders by tens of km and its rim is broad: from orbit it is
    // an irregular sea, not a punched disc. At home the rim is where it was, and sharp.
    float dh = length(mk);
    vec2 wq2 = wq + (vec2(wm_fbm3(mk * 0.0035 + 13.1), wm_fbm3(mk * 0.0035 + 71.4)) - 0.5) * 170.0 * smoothstep(15.0, 250.0, dh);
    // Around home the land is firmly land (the fractal alone left it at the water's level
    // for kilometres: one flat sand table, home an island in it). The coast east of home is
    // then made by the basin alone, and its bays by the coast detail below.
    v = mix(v, max(v, 0.16), 1.0 - smoothstep(5.0, 25.0, dh));
    // (near home the shore wanders by a few hundred metres - bays and points a kilometre or
    // so across - instead of running dead straight behind the mountains)
    wq2.x += ((WM_NOISE(mk * 0.9 + 31.7) - 0.5) * 0.9 + (WM_NOISE(mk * 2.7 + 5.1) - 0.5) * 0.35) * (1.0 - smoothstep(8.0, 40.0, dh));
    float rim = mix(1.5, 45.0, smoothstep(10.0, 300.0, dh));
    v -= 0.46 * (1.0 - smoothstep(327.0 - rim, 327.0 + rim, length(wq2 - vec2(329.2, 0.0))));   // (its shore: about 1.9 km east of home, behind the mountains)
    // Far inland and far out to sea the coast's detail (at most 0.105) changes nothing that
    // is read from this value (everything saturates by 0.25): skip its eight noise lookups.
    if (abs(v) > 0.37) return v;
    // Coasts: bays, capes, islands (90 km down to 5 km).
    v += (wm_fbm(mk * 0.011 + 8.9) - 0.5) * 0.16;
    // The shoreline itself: coves and points (3 km down to 700 m).
    v += (wm_fbm3(mk * 0.35 + 61.0) - 0.5) * 0.05;
    return v;
}

// Where the high ranges stand (0 = low country, 1 = a range), at map position mk (km).
float wm_ranges(vec2 mk) {
    return smoothstep(0.60, 0.78, WM_NOISE(mk * 0.08 + 7.3) * 0.65 + WM_NOISE(mk * 0.21 + 3.1) * 0.35);
}

// The river: home's lake (the water around the castle) drains to the sea. Its course is laid
// through the low ground that was already there - past the chapel's east side, down the valley
// south of the castle, then east through two low passes - and the land is cut down to it: a
// channel below the water level, banks, and valley sides that open up where the ground is high.
// Bends: the course itself, and a slow sideways wander of the whole channel.
// (src/engine/terrain.cpp has the same course: keep the two in step.)
const vec2 wm_riv[26] = vec2[26](vec2(62.0, 36.0), vec2(86.0, 70.0), vec2(100.0, 112.0), vec2(96.0, 170.0), vec2(74.0, 228.0), vec2(56.0, 290.0), vec2(22.0, 350.0), vec2(48.0, 406.0), vec2(150.0, 412.0), vec2(248.0, 470.0), vec2(344.0, 536.0), vec2(410.0, 628.0), vec2(504.0, 634.0), vec2(600.0, 570.0), vec2(696.0, 536.0), vec2(792.0, 474.0), vec2(888.0, 456.0), vec2(984.0, 456.0), vec2(1080.0, 410.0), vec2(1176.0, 410.0), vec2(1272.0, 486.0), vec2(1368.0, 552.0), vec2(1464.0, 584.0), vec2(1600.0, 604.0), vec2(1752.0, 616.0), vec2(1950.0, 620.0));
const vec4 wm_riv_box[5] = vec4[5](vec4(-69.0, -89.0, 225.0, 415.0), vec4(-103.0, 165.0, 469.0, 661.0), vec4(219.0, 349.0, 917.0, 759.0), vec4(667.0, 285.0, 1397.0, 611.0), vec4(1147.0, 361.0, 2075.0, 745.0));     // (five stretches of five reaches, with the valley's reach around them)
// (2026-11-27) The river's water falls 1 m from the datum to the sea down its course
// (water_level.glsl wl_profile, water_fx.cpp river_level_profile - keep the three in step); its
// channel is cut that much deeper with it, so the lower river keeps its depth. Metres down the
// course to each point of wm_riv (terrain_rm_water.glsl kRivCum: the same numbers).
const float wm_riv_cum[26] = float[26](0.0, 41.6, 85.9, 144.0, 206.1, 270.6, 339.6, 401.3, 503.5, 617.4, 733.9, 847.1, 941.3, 1056.7, 1158.5, 1272.8, 1370.5, 1466.5, 1572.9, 1668.9, 1791.4, 1907.9, 2009.1, 2146.5, 2299.0, 2497.0);
float wm_riv_drop(float s) {
    float g = clamp((s - 350.0) / 2050.0, 0.0, 1.0);
    // (2026-11-27, second round: the bed steps down 0.31 m over 3 m at each rapid - a ledge under the
    //  water's 6 m face; 0.07 m evenly - water_level.glsl wl_drop)
    float r = smoothstep(698.5, 701.5, s) + smoothstep(1248.5, 1251.5, s) + smoothstep(1798.5, 1801.5, s);
    return 0.07 * g + 0.31 * r;
}
// The river's natural channel (2026-11-27; src/engine/terrain.cpp river_section / river_profile -
// the reasons are written there; keep in step): the curvature of the channel's world centre line
// (1/km, every 8 m of the course), pools and riffles, the deepest line pushed to the outside of a
// bend, cut banks there and point bars on the inside, a constant discharge (U, Dm).
const float wm_riv_kappa[314] = float[314](
    10.5, 13.6, 4.2, -2.9, -0.5, 22.2, 35.1, 35.7, 24.7, 4.8, -9.3, -15.8, -14.8, -5.6, 2.9, 1.9, -5.5, -14.0, -18.2, -3.8, 25.5, 36.1, 33.8, 20.5, 5.2, -5.1,
    -10.1, -10.2, -5.7, 2.3, 9.9, 14.4, 15.2, 9.8, -9.7, -25.4, -20.3, -10.6, -0.6, 4.8, 0.4, -16.1, -33.1, -38.7, -23.9, -1.2, 15.5, 19.6, 5.5, -12.9, -26.0, -25.9,
    -18.6, -10.1, -6.4, -14.3, -24.3, -23.9, -14.9, -2.1, 8.1, 11.8, 7.8, -1.3, -9.0, -10.0, -3.9, 7.5, 19.1, 26.8, 28.0, 21.3, 11.5, 2.1, -6.4, -13.4, -13.5, -5.7,
    4.3, 3.3, -12.0, -20.9, -24.4, -21.6, -14.0, -3.9, 5.5, 11.5, 12.5, 9.1, 9.2, 18.0, 29.4, 37.8, 40.6, 35.7, 14.5, -23.0, -35.0, -35.1, -27.9, -15.4, 0.2, 10.2,
    5.5, -5.0, -21.2, -17.5, -8.1, -0.2, 4.9, -0.1, -21.4, -28.9, -29.4, -27.8, -25.3, -21.5, -15.6, -4.9, 9.2, 11.1, 4.9, -2.4, -8.2, -10.2, -7.6, -1.0, 8.5, 19.5,
    26.9, 26.3, 19.3, 6.4, -10.3, -23.1, -27.3, -20.3, 3.7, 2.7, -5.1, -12.2, -4.8, 5.7, 13.7, 19.7, 21.2, 16.9, 8.5, -1.2, -8.7, -11.4, -7.5, 1.8, 8.4, 8.3,
    3.6, -3.5, -10.7, -15.8, -17.5, -14.9, -10.0, -4.3, 1.8, 8.1, 14.0, 17.6, 15.0, 7.6, 0.4, -1.0, 8.8, 24.1, 29.6, 27.8, 21.1, 8.4, -14.8, -21.5, -16.5, -11.4,
    -8.1, -7.5, -8.8, -10.6, -12.4, -13.9, -11.5, 10.7, 20.2, 21.5, 17.0, 9.6, 3.0, 1.1, 6.5, 16.5, 22.7, 22.5, 15.3, -2.1, -22.5, -31.3, -28.8, -15.6, 4.8, 23.4,
    31.2, 25.9, 11.7, -1.1, -4.8, -1.2, 6.3, 14.4, 20.4, 22.2, 19.7, 14.0, 6.0, -5.0, -0.7, 5.8, 9.7, 10.4, 7.1, 0.2, -10.8, -21.5, -21.9, -16.0, -7.2, 2.9,
    12.0, 18.2, 17.5, 6.6, -5.8, -12.4, -13.6, -9.9, -1.3, 9.6, 17.0, 19.9, 19.8, 17.0, 11.4, -0.6, -25.3, -27.2, -19.1, -7.5, 2.3, 5.7, 0.3, -10.3, -17.4, -16.4,
    -7.5, 5.2, 17.7, 26.9, 29.9, 19.4, -3.7, -11.0, -7.2, 1.3, 9.5, 12.5, 7.4, -6.6, -24.8, -31.6, -27.6, -16.3, 1.1, 13.6, 13.3, 5.6, -3.6, -8.2, -3.5, 10.2,
    22.9, 28.0, 24.2, 12.0, -4.0, -17.4, -17.4, -9.7, -0.7, 5.1, 2.5, -12.3, -24.9, -27.0, -23.0, -13.1, 5.5, 22.9, 24.8, 17.3, 5.7, -3.5, -5.5, 0.4, 10.8, 20.3,
    27.1, 27.7
);
float wm_riv_kap(float s) {
    float f = clamp(s * 0.125, 0.0, 312.999);
    int i = int(f);
    return mix(wm_riv_kappa[i], wm_riv_kappa[i + 1], f - float(i)) * 0.001;
}
// s: metres down the course (weighted); hw: the old flat bed's half width.
// x = W (the waterline's half width), y = Dt (the deepest line's depth), z = P (pool 1 / riffle 0), w = b (bend)
vec4 wm_riv_sec(float s, float hw) {
    float b = clamp(wm_riv_kap(s) * 40.0, -1.0, 1.0);
    float ab = abs(b);
    float n = 0.6 * sin(0.057 * s + 1.1) + 0.4 * sin(0.0213 * s + 4.0);
    float rap = max(max(1.0 - smoothstep(25.0, 60.0, abs(s - 700.0)), 1.0 - smoothstep(25.0, 60.0, abs(s - 1250.0))),
                    1.0 - smoothstep(25.0, 60.0, abs(s - 1800.0)));
    float P = clamp(0.2 + 0.85 * ab + 0.35 * n, 0.0, 1.0) * (1.0 - 0.9 * rap);
    float mouth = clamp((hw - 7.0) / 9.0, 0.0, 1.0);
    float W = (hw + 5.33) * (1.0 + 0.10 * (1.0 - P) - 0.06 * P + 0.05 * sin(0.031 * s + 2.2));
    float Dt = mix(1.35, 3.1, P) * (1.0 + 0.2 * mouth);
    return vec4(W, Dt, P, b);
}
// The section's mean depth (x) and speed (y, m/s) - a constant discharge through it.
vec2 wm_riv_flow(vec4 c) {
    float ab = abs(c.w);
    float pin = mix(2.2, 1.25, ab), pout = mix(2.2, 4.5, ab);
    float Dm = c.y * (c.x * (1.0 + 0.42 * ab) * pin / (pin + 1.0) + c.x * (1.0 - 0.42 * ab) * pout / (pout + 1.0)) / (2.0 * c.x);
    return vec2(Dm, clamp(40.0 / (2.0 * c.x * Dm), 0.45, 2.2));
}
// The channel's height over (under) the water at y across it (bent metres, + = left of the flow).
float wm_riv_profile(vec4 c, float y) {
    float ab = abs(c.w);
    float yt = -c.w * 0.42 * c.x;
    bool inner = (y - yt) * c.w > 0.0;
    float span = c.x * (inner ? 1.0 + 0.42 * ab : 1.0 - 0.42 * ab);
    float a = abs(y - yt);
    float lift = inner ? 0.4 * ab : 0.0;          // (the point bar stands out of the water: terrain.cpp)
    if (a <= span) return -c.y * (1.0 - pow(a / span, inner ? mix(2.2, 1.25, ab) : mix(2.2, 4.5, ab))) + lift * smoothstep(0.5, 1.0, a / span);
    float d = a - span;
    float Hc = mix(0.4, 1.5, ab * (0.5 + 0.5 * c.z)), kc = mix(0.5, 1.8, ab);
    if (!inner) return Hc * (1.0 - exp(-d * kc / Hc)) + 0.10 * d;
    float plain = 0.4 * (1.0 - exp(-d * 1.25)) + 0.10 * d;
    float x = d - 1.5 - 6.0 * ab;
    float bar = 0.045 * d + 0.15 * (sqrt(x * x + 1.0) + x);
    return mix(plain, bar, ab) + lift;
}

float wm_river(float h, vec2 wp, float wl) {
    if (wp.x < -85.0 || wp.x > 2095.0 || wp.y < -110.0 || wp.y > 780.0) return h;
    float bed = wl - 2.4;
    if (h <= bed - 5.0) return h;
    vec2 q = wp + 12.0 * vec2(sin(wp.y * 0.043 + 1.3), sin(wp.x * 0.037 + 0.4)) + 5.0 * vec2(sin(wp.y * 0.113), sin(wp.x * 0.097 + 2.0));
    // Under the stone bridge the river is a pool: its channel lies 6 m further across (along
    // the bridge), it is 4 m wider each side, and its banks are steep - so the water stands
    // under two of the arches instead of one, and the road's end on the near bank is not cut.
    float pool = 1.0 - smoothstep(22.0, 55.0, distance(wp, vec2(43.4, 297.4)));
    q -= pool * 6.0 * vec2(0.719, 0.695);
    float d2 = 1e12;
    float along = 0.0, side = 1.0, fw = 1e-9, fal = 0.0;
    for (int c = 0; c < 5; ++c) {
        vec4 b = wm_riv_box[c];
        if (q.x < b.x || q.y < b.y || q.x > b.z || q.y > b.w) continue;
        for (int i = c * 5; i < c * 5 + 5; ++i) {
            vec2 a = wm_riv[i], ab = wm_riv[i + 1] - a;
            float u = clamp(dot(q - a, ab) / dot(ab, ab), 0.0, 1.0);
            vec2 dv = q - (a + ab * u);
            float e2 = dot(dv, dv);
            float al = wm_riv_cum[i] + u * length(ab);
            if (e2 < d2) { d2 = e2; along = al; side = ab.x * (q - a).y - ab.y * (q - a).x >= 0.0 ? 1.0 : -1.0; }
            float wq = 1.0 / (1.0 + e2 * (1.0 / 400.0)), w4 = wq * wq * wq * wq;      // (as wt_river's frame)
            fw += w4; fal += w4 * al;
        }
    }
    if (d2 > 120.0 * 120.0) return h;
    float drop = wm_riv_drop(along);
    bed -= drop;
    float hw = 7.0 + 9.0 * smoothstep(1450.0, 1900.0, wp.x) + 4.0 * pool;
    float e = max(sqrt(d2) - hw, 0.0);      // (wider toward its mouth)
    // (The valley's sides were 0.8 to 40 m out and 1.3 beyond, met by the land in a 4 m
    //  rounding: where the land is high - at the mouth, along the lower river - that left a
    //  rock ledge a few metres wide running along the valley's rim. Now one even slope and a
    //  12 m rounding: a valley's shoulder.)
    // (The cut ends 120 m from the channel. Whatever stood higher than the valley's side
    //  there was sliced off along that line - a wall in the mountain, with the uncut land
    //  overhanging it. From 70 m out the side now climbs ever faster, so that by 120 m it is
    //  above any mountain and the cut has run out into the land as it is.)
    float rim = max(e - 70.0, 0.0);
    float cap = bed + mix(e * 0.45 + max(e - 8.0, 0.0) * 0.35 + rim * rim * 0.15,
                          min(e, 6.0) * 0.45 + max(e - 6.0, 0.0) * 1.3, pool);
    float kr = mix(12.0, 4.0, pool);                                                      // smooth minimum: 12 m (4 at the pool)
    // The natural channel (wm_riv_sec): not in the stone bridge's pool nor on home's lake; the land
    // meets it in a 1.5 m rounding by the water (the 12 m one dug up to 3 m under both and drowned
    // the banks' shape), widening to the valley's 12 m further out. (terrain.cpp river: the same)
    float sw = fal / fw;
    float kn = (1.0 - pool) * smoothstep(40.0, 90.0, sw);
    if (kn > 0.0) {
        vec4 c = wm_riv_sec(sw, hw);
        float r = sqrt(d2);
        float cn = wl - drop + wm_riv_profile(c, side * r);
        cn = mix(cn, cap, smoothstep(c.x + 5.0, c.x + 16.0, r));
        cap = mix(cap, cn, kn);
        kr = mix(kr, mix(1.5, kr, smoothstep(c.x + 3.0, c.x + 25.0, r)), kn);
    }
    float t = clamp(0.5 + 0.5 * (cap - h) / kr, 0.0, 1.0);
    return mix(cap, h, t) - kr * t * (1.0 - t);
}

// Ground height (m) at world position wp (m from home) for the landscape
// formula's value `a` (0..1) there. `wl`: the water level.
// (`w`: how far the home formula has handed over, `rng`: the ranges there, `v`: land / sea)
float wm_height_core(float h, float a, float w, float rng, float v, float wl) {
    // Hills and ranges: beyond home the land is low (under the snow line), with a
    // high range only where a slow noise says so. Scaled about 30 m.
    float hl = 30.0 + (h - 30.0) * mix(0.42, 1.12, rng);
    // The coastal plain: toward the sea the land comes down to a beach just above the water.
    // (its hills keep half their height: dunes and low rises, not a table)
    hl = mix(wl + 0.7 + max(hl - 24.0, 0.0) * 0.5, hl, smoothstep(0.0, 0.03, v));
    // (and the ground climbs away from the beach: a few metres within the first few hundred)
    hl += 9.0 * smoothstep(0.0, 0.05, v) * (1.0 - smoothstep(0.05, 0.25, v));
    // The sea bed: shallows along the coast, a shelf, then the deep.
    float bed = wl - 1.5 - 7.0 * a - 14.0 * (1.0 - smoothstep(-0.012, 0.0, v)) - 45.0 * (1.0 - smoothstep(-0.09, -0.01, v));
    return mix(h, mix(bed, hl, smoothstep(-0.012, 0.012, v)), w);
}
float wm_height_land(float a, vec2 wp, float wl) {
    float h = a * 120.0;
    // Home: the landscape and its ring of white mountains, as the formula has it.
    float w = smoothstep(1450.0, 1900.0, length(wp));     // (from beyond the home tile's corners: the tile's bake is the home formula alone)
    if (w <= 0.0) return h;
    return wm_height_core(h, a, w, wm_ranges(wp * 0.001), wm_continent(wp * 0.001), wl);
}
// The launch site: a level terrace on the coast east of home (the rocket's pad stands on it;
// src/engine/terrain.cpp wm::pad and kLaunchSite* in terrain.h - keep in step).
#include "quarry_region.glsl"   // (the sandstone quarry: its pit, benches, ramp, yard - src/engine/quarry.h; a `ground feature`, number 1)
#include "beach_shore.glsl"     // (Shoreside beach's shoreface: its bed curves away into the deep - src/engine/beach.h shore_ground; a `ground feature`, number 2)
// THE LEVEL'S GROUND SHAPES (src/engine/world_places.h; assets/world/home.places `ground`):
// the terraces a level's places lay over the formula - the launch site's, the tower's and the
// hospital's were functions here (wm_pad, wm_tower) with their numbers typed in. Now the
// numbers come from the level's file through a storage buffer (GroundShapes below), and this is the
// one rule: level at hb.x on the shape's outlines (boxes with rounded corners), the ground
// under it back hb.y metres out. places::Registry::ground is the CPU's twin - KEEP IN STEP.
// A shape is exact at any distance: there is nothing coarser to make for a far view.
// (WM_NO_LEVEL_GROUND: a shader without the scene constants - the planet seen from space,
//  compose.frag - shows the formula's ground; a terrace is far under a pixel from there.)
#ifndef WM_NO_LEVEL_GROUND
// THE BROKEN EDGE of a terrace (`rough <m>`): src/engine/world_places.h ground_rough - KEEP IN STEP.
// x: how far of `rough` the level reaches out here, y: the blend 0.6 - 1.4 x.
vec2 wm_rough(vec2 p) {
    float n1 = 0.5 + 0.5 * (0.5 * sin(p.x * 0.0389 + p.y * 0.0225 + 1.3) + 0.3 * sin(p.x * -0.0437 + p.y * 0.0671 + 4.1) +
                            0.2 * sin(p.x * 0.1193 + p.y * -0.0910 + 2.2));
    float n2 = 0.5 + 0.5 * (0.5 * sin(p.x * -0.0178 + p.y * 0.0243 + 0.7) + 0.3 * sin(p.x * 0.0616 + p.y * 0.0333 + 5.3) +
                            0.2 * sin(p.x * -0.0771 + p.y * -0.0920 + 3.6));
    return vec2(n1, n2);
}
// THE SHAPES BY CELL (2026-12-09; src/engine/world_places.h GpuGround - the same words, KEEP IN STEP). They were a
// list in the scene constants walked whole at every height. Now a height asks ONE cell of a window round the camera
// for the few shapes whose box touches it: the fine window's (64 m cells) when the point is in it, else the coarse
// one's (512 m cells, out to 26 km and more); beyond both the formula's ground. A cell's word: where its list starts
// in v (counted in floats) << 8 | how many. A list entry: its record's place in v. A record: the box, hb (level,
// blend, first outline's place in v, outlines), p0, p1, then two vec4 an outline (middle and half-sizes; radius, rough).
const int kGsWin = 128;         // = places::kGgWin
layout(std430, set = 0, binding = 78) readonly buffer GroundShapes {
    ivec4 org[2];               // xy: the window's first cell (from the windows' origin); zw: that origin, in cells of 512 m (home coordinates; 0 in home's chart)
    vec4  lvl[2];               // x: 1 / the cell's size (0: no such window); yzw: a row of chart point -> local point (wm_gs_chart)
    uint  cell[2 * 128 * 128];
    vec4  v[];
} u_gs;
uint wm_gs_cell(vec2 wp) {
    for (int l = 0; l < 2; ++l) {
        ivec2 c = ivec2(floor(wp * u_gs.lvl[l].x)) - u_gs.org[l].xy;
        if (c.x < 0 || c.y < 0 || c.x >= kGsWin || c.y >= kGsWin) continue;
        return u_gs.cell[(l * kGsWin + c.y) * kGsWin + c.x];
    }
    return 0u;
}
float wm_stamps(float h, vec2 wp) {
    uint cw = wm_gs_cell(wp);
    uint n = cw & 255u, f = cw >> 8;
    for (uint k = 0u; k < n; ++k) {
        uint e = f + k;
        int i = int(u_gs.v[e >> 2][e & 3u]);
        vec4 b = u_gs.v[i];
        if (wp.x < b.x || wp.y < b.y || wp.x > b.z || wp.y > b.w) continue;
        vec4 hb = u_gs.v[i + 1], p0 = u_gs.v[i + 2];
        if (p0.x > 3.5) {              // a feature: ground by a rule of its own, known by its number (places::Registry::feature)
            if (int(p0.y + 0.5) == 1) h = qr_ground(h, wp);
            else if (int(p0.y + 0.5) == 2) h = bs_ground(h, wp);
            continue;
        }
        if (p0.x > 2.5) continue;      // (a `woods` entry: wm_level_woods)
        int s0 = int(hb.z), s1 = s0 + 2 * int(hb.w);
        if (p0.x > 1.5) {       // a sink: the ground hb.x lower inside the outlines, feathered from p0.y to p0.z m from the edge
            float sd = 1e9;
            for (int s = s0; s < s1; s += 2) {
                vec4 sh = u_gs.v[s];
                vec2 q = abs(wp - sh.xy) - sh.zw;
                float m = max(q.x, q.y);
                sd = min(sd, (m > 0.0 ? length(max(q, vec2(0.0))) : m) - u_gs.v[s + 1].x);
            }
            float ts = clamp((sd - p0.y) / (p0.z - p0.y), 0.0, 1.0);
            h -= hb.x * (1.0 - ts * ts * (3.0 - 2.0 * ts));
            continue;
        }
        float o = 1e9, t;
        vec4 p1 = u_gs.v[i + 3];
        if (p0.x < 0.5 && p1.x > 0.0) {      // (a flat ground whose blend differs by side - rects only: 1 / the blend toward w, e, n, s)
            for (int s = s0; s < s1; s += 2) {
                vec4 sh = u_gs.v[s];
                vec2 q = max(abs(wp - sh.xy) - sh.zw, vec2(0.0));
                o = min(o, length(q * vec2(wp.x > sh.x ? p1.y : p1.x, wp.y > sh.y ? p1.w : p1.z)));
            }
            t = clamp(o, 0.0, 1.0);
        } else {
            for (int s = s0; s < s1; s += 2) {
                vec4 sh = u_gs.v[s];
                o = min(o, max(length(max(abs(wp - sh.xy) - sh.zw, vec2(0.0))) - u_gs.v[s + 1].x, 0.0));
            }
            float rough = u_gs.v[s0 + 1].y;      // (the broken edge: wm_rough)
            if (rough > 0.0) {
                vec2 nz = wm_rough(wp);
                t = clamp(max(o - rough * nz.x, 0.0) / (hb.y * (0.6 + 0.8 * nz.y)), 0.0, 1.0);
            } else t = clamp(min(o / hb.y, 1.0), 0.0, 1.0);
        }
        float lv = hb.x;
        if (p0.x > 0.5)         // a slope: from hb.x at p0.zw to p0.y along p1.xy
            lv = hb.x + (p0.y - hb.x) * clamp(dot(wp - p0.zw, p1.xy) * p1.z, 0.0, 1.0);
        h = mix(lv, h, t * t * (3.0 - 2.0 * t));
    }
    return h;
}
// How much of the formula's woods is left at wp: none on a place that wants none (its `woods`
// statement: nothing within hb.x of its outline, all back at hb.y - each side by its own
// distance, p1). places::Registry::woods is the CPU's twin - KEEP IN STEP.
float wm_level_woods(vec2 wp) {
    float w = 1.0;
    uint cw = wm_gs_cell(wp);
    uint n = cw & 255u, f = cw >> 8;
    for (uint k = 0u; k < n; ++k) {
        uint e = f + k;
        int i = int(u_gs.v[e >> 2][e & 3u]);
        vec4 b = u_gs.v[i];
        if (wp.x < b.x || wp.y < b.y || wp.x > b.z || wp.y > b.w) continue;
        vec4 p0 = u_gs.v[i + 2];
        if (p0.x < 2.5 || p0.x > 3.5) continue;
        vec4 hb = u_gs.v[i + 1], p1 = u_gs.v[i + 3];
        float o = 1e9;
        int s0 = int(hb.z), s1 = s0 + 2 * int(hb.w);
        for (int s = s0; s < s1; s += 2) {
            vec4 sh = u_gs.v[s];
            float rd = u_gs.v[s + 1].x;
            if (rd > 0.0) o = min(o, max(length(max(abs(wp - sh.xy) - sh.zw, vec2(0.0))) - rd, 0.0) * p1.x);
            else {
                vec2 q = max(abs(wp - sh.xy) - sh.zw, vec2(0.0));
                o = min(o, length(q * vec2(wp.x > sh.x ? p1.y : p1.x, wp.y > sh.y ? p1.w : p1.z)));
            }
        }
        float t = clamp((min(o, 1.0) - p0.y) / (1.0 - p0.y), 0.0, 1.0);
        w *= t * t * (3.0 - 2.0 * t);
    }
    return w;
}
// IN ANOTHER CHART THAN HOME'S (2026-12-10: ground shapes in any chart; world_places.h GpuGround). The windows are round
// the camera wherever on the planet it is, and everything in the block is counted from an origin of whole 512 m cells
// near it - small numbers. In home's chart that origin is 0 and wm_stamps / wm_level_woods above are asked with home
// coordinates, UNCHANGED (the hit pass's cost at home is theirs). In another chart a height asks the two COPIES below
// with wm_gs_chart(chart point): the point in the windows' own coordinates - never home coordinates in a float.
// KEEP THE COPIES IN STEP with the two above (the same lines; a feature and the broken edge get the origin back).
vec2 wm_gs_o() { return vec2(u_gs.org[0].zw) * 512.0; }
vec2 wm_gs_chart(vec2 p) { return vec2(dot(u_gs.lvl[0].yz, p) + u_gs.lvl[0].w, dot(u_gs.lvl[1].yz, p) + u_gs.lvl[1].w); }
float wm_stamps_l(float h, vec2 wp) {
    uint cw = wm_gs_cell(wp);
    uint n = cw & 255u, f = cw >> 8;
    for (uint k = 0u; k < n; ++k) {
        uint e = f + k;
        int i = int(u_gs.v[e >> 2][e & 3u]);
        vec4 b = u_gs.v[i];
        if (wp.x < b.x || wp.y < b.y || wp.x > b.z || wp.y > b.w) continue;
        vec4 hb = u_gs.v[i + 1], p0 = u_gs.v[i + 2];
        if (p0.x > 3.5) {              // a feature: ground by a rule of its own, known by its number (places::Registry::feature)
            if (int(p0.y + 0.5) == 1) h = qr_ground(h, wp + wm_gs_o());
            else if (int(p0.y + 0.5) == 2) h = bs_ground(h, wp + wm_gs_o());
            continue;
        }
        if (p0.x > 2.5) continue;      // (a `woods` entry: wm_level_woods)
        int s0 = int(hb.z), s1 = s0 + 2 * int(hb.w);
        if (p0.x > 1.5) {       // a sink: the ground hb.x lower inside the outlines, feathered from p0.y to p0.z m from the edge
            float sd = 1e9;
            for (int s = s0; s < s1; s += 2) {
                vec4 sh = u_gs.v[s];
                vec2 q = abs(wp - sh.xy) - sh.zw;
                float m = max(q.x, q.y);
                sd = min(sd, (m > 0.0 ? length(max(q, vec2(0.0))) : m) - u_gs.v[s + 1].x);
            }
            float ts = clamp((sd - p0.y) / (p0.z - p0.y), 0.0, 1.0);
            h -= hb.x * (1.0 - ts * ts * (3.0 - 2.0 * ts));
            continue;
        }
        float o = 1e9, t;
        vec4 p1 = u_gs.v[i + 3];
        if (p0.x < 0.5 && p1.x > 0.0) {      // (a flat ground whose blend differs by side - rects only: 1 / the blend toward w, e, n, s)
            for (int s = s0; s < s1; s += 2) {
                vec4 sh = u_gs.v[s];
                vec2 q = max(abs(wp - sh.xy) - sh.zw, vec2(0.0));
                o = min(o, length(q * vec2(wp.x > sh.x ? p1.y : p1.x, wp.y > sh.y ? p1.w : p1.z)));
            }
            t = clamp(o, 0.0, 1.0);
        } else {
            for (int s = s0; s < s1; s += 2) {
                vec4 sh = u_gs.v[s];
                o = min(o, max(length(max(abs(wp - sh.xy) - sh.zw, vec2(0.0))) - u_gs.v[s + 1].x, 0.0));
            }
            float rough = u_gs.v[s0 + 1].y;      // (the broken edge: wm_rough)
            if (rough > 0.0) {
                vec2 nz = wm_rough(wp + wm_gs_o());
                t = clamp(max(o - rough * nz.x, 0.0) / (hb.y * (0.6 + 0.8 * nz.y)), 0.0, 1.0);
            } else t = clamp(min(o / hb.y, 1.0), 0.0, 1.0);
        }
        float lv = hb.x;
        if (p0.x > 0.5)         // a slope: from hb.x at p0.zw to p0.y along p1.xy
            lv = hb.x + (p0.y - hb.x) * clamp(dot(wp - p0.zw, p1.xy) * p1.z, 0.0, 1.0);
        h = mix(lv, h, t * t * (3.0 - 2.0 * t));
    }
    return h;
}
// (wm_level_woods works on the block's own numbers only: in another chart it is asked with the local point as it is)
#else
float wm_stamps_l(float h, vec2 wp) { return h; }
vec2 wm_gs_chart(vec2 p) { return p; }
float wm_stamps(float h, vec2 wp) { return h; }
float wm_level_woods(vec2 wp) { return 1.0; }
#endif
// (wm_station, wm_airfield and their rectangles are gone: the places' ground and their "no woods"
//  are the level's file's - wm_stamps, wm_level_woods. The station's terrace is not in the drawn
//  ground at all: it stands on its own walls over the slope - `unseen` in the file.)
float wm_height(float a, vec2 wp, float wl) { return wm_river(wm_stamps(wm_height_land(a, wp, wl), wp), wp, wl); }

// Where woods grow (0 = open ground, 1 = closed forest) at world position wp (m), for ground
// height h, the ground normal's y, and the water level. One rule for the whole world: the far
// landscape is coloured by it and the trees that stand there are placed by it
// (src/engine/terrain.cpp wm::forest - keep in step), so the wood seen from the air is the wood
// found on the ground.
//   height:   from just above the shore up to a treeline (thinning out over the last 14 m)
//   slope:    not on steep ground
//   moisture: three scales of noise - woods a kilometre across, stands of a few hundred metres,
//             ragged edges - wetter low down by the water
//   country:  an 8 km pattern of wooded and open country
// (lp: the point the level's places are asked with - wp itself in home's chart; in another chart the windows' local
//  point, world_map.glsl wm_gs_chart, 2026-12-10)
float wm_forest_at(vec2 wp, vec2 lp, float h, float ny, float wl) {
    float alt  = h - wl;
    float band = smoothstep(2.0, 6.0, alt) * (1.0 - smoothstep(40.0, 54.0, alt)) * smoothstep(0.70, 0.84, ny);
    if (band <= 0.0) return 0.0;
    float m = WM_NOISE(wp * 0.0011 + 3.7) * 0.55 + WM_NOISE(wp * 0.0043 + 17.0) * 0.30 + WM_NOISE(wp * 0.017 + 5.0) * 0.15;
    m += 0.10 * (1.0 - smoothstep(4.0, 25.0, alt));
    m += (WM_NOISE(wp * 0.00013 + 41.0) - 0.5) * 0.35;
    return band * wm_level_woods(lp) * smoothstep(0.37, 0.53, m);      // (no woods on the level's places: the file's `woods`)
}
float wm_forest(vec2 wp, float h, float ny, float wl) { return wm_forest_at(wp, wp, h, ny, wl); }

// ======================================================================
// The globe.
//
// The planet is a sphere of radius wm_R. Home is its top: in the planet's own frame home is
// (0, 1, 0), east of home +x, south +z. Everything above is written on a flat map of the
// country round home ("home coordinates": metres east and south of home, which on the sphere
// are the azimuthal coordinates round home - wm_az). That map cannot go round a sphere, so
// away from home the world is made on the sphere itself, from 3D noise at the point:
//   the fine shape of the land (the FBM `a`)   40 - 90 km from home it changes over
//   continents and ranges                      1800 - 3200 km
// (src/engine/terrain.cpp + globe.cpp mirror all of it - keep in step.)
// ======================================================================
const float wm_R = 6360000.0;
const float wm_blend0 = 40000.0, wm_blend1 = 90000.0;      // (m from home: engine/globe.h kBlend0 / kBlend1)

// Home coordinates (m) of the point G (unit vector, planet frame).
vec2 wm_az(vec3 G) {
    float sth = length(G.xz);
    return wm_R * G.xz * (sth > 1e-6 ? atan(sth, G.y) / sth : 1.0);
}
float wm_hash3(ivec3 c) {
    uint h = uint(c.x) * 0x8da6b343u ^ uint(c.y) * 0xd8163841u ^ uint(c.z) * 0xcb1ab31fu;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return float(h & 0xFFFFFFu) * (1.0 / 16777216.0);
}
// 3D value noise at lattice cell `i`, position `f` in it: value and gradient.
vec4 wm_noised3(ivec3 i, vec3 f) {
    vec3 u = f * f * (3.0 - 2.0 * f), du = 6.0 * f * (1.0 - f);
    float a = wm_hash3(i), b = wm_hash3(i + ivec3(1, 0, 0)), c = wm_hash3(i + ivec3(0, 1, 0)), d = wm_hash3(i + ivec3(1, 1, 0));
    float e = wm_hash3(i + ivec3(0, 0, 1)), g = wm_hash3(i + ivec3(1, 0, 1)), k = wm_hash3(i + ivec3(0, 1, 1)), l = wm_hash3(i + ivec3(1, 1, 1));
    float v = mix(mix(mix(a, b, u.x), mix(c, d, u.x), u.y), mix(mix(e, g, u.x), mix(k, l, u.x), u.y), u.z);
    vec3 gr = vec3(mix(mix(b - a, d - c, u.y), mix(g - e, l - k, u.y), u.z),
                   mix(mix(c - a, d - b, u.x), mix(k - e, l - g, u.x), u.z),
                   mix(mix(e - a, g - b, u.x), mix(k - c, l - d, u.x), u.y));
    return vec4(v, du * gr);
}
float wm_noise3(vec3 p) {
    vec3 fl = floor(p);
    return wm_noised3(ivec3(fl), p - fl).x;
}
float wm_fbm3d(vec3 p) {
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 5; ++i) { s += a * wm_noise3(p); p = p * 2.03 + 17.1; a *= 0.5; }
    return s / 0.96875;
}
// Land (> 0) and sea (< 0) on the sphere, as wm_continent has them on the map.
float wm_continent3(vec3 G) {
    vec3 q = G * 2.6712;                                                   // (the map's 0.00042 per km)
    vec3 bend = vec3(wm_noise3(q * 2.3 + 5.2), wm_noise3(q * 2.3 + 91.7), wm_noise3(q * 2.3 + 33.1)) - 0.5;
    float v = (wm_fbm3d(q + bend * 0.55 + 21.3) - 0.5) * 1.25;             // (3D value noise is a little flatter than 2D)
    if (abs(v) > 0.37) return v;
    vec3 k = G * 6360.0;                                                   // km
    v += (wm_fbm3d(k * 0.011 + 8.9) - 0.5) * 0.16;
    v += ((0.5 * wm_noise3(k * 0.35 + 61.0) + 0.25 * wm_noise3(k * 0.71 + 78.1) + 0.125 * wm_noise3(k * 1.435 - 9.4)) / 0.875 - 0.5) * 0.05;
    return v;
}
float wm_ranges3(vec3 G) {
    vec3 k = G * 6360.0;
    return smoothstep(0.56, 0.72, wm_noise3(k * 0.08 + 7.3) * 0.65 + wm_noise3(k * 0.21 + 3.1) * 0.35);
}
// Land / sea and ranges anywhere: the map's near home, the sphere's far away.
// (`mk`: home coordinates in km)
float wm_continent_globe(vec2 mk, vec3 G) {
    float wC = smoothstep(1800.0, 3200.0, length(mk));
    float v = wC < 1.0 ? wm_continent(mk) : 0.0;
    if (wC > 0.0) v = mix(v, wm_continent3(G), wC);
    return v;
}
float wm_ranges_globe(vec2 mk, vec3 G) {
    float wC = smoothstep(1800.0, 3200.0, length(mk));
    float v = wC < 1.0 ? wm_ranges(mk) : 0.0;
    if (wC > 0.0) v = mix(v, wm_ranges3(G), wC);
    return v;
}
// Ground height beyond the home country (no river, no launch terrace out here).
float wm_height_globe(float a, vec2 hp, vec3 G, float wl) {
    vec2 mk = hp * 0.001;
    return wm_height_core(a * 120.0, a, 1.0, wm_ranges_globe(mk, G), wm_continent_globe(mk, G), wl);
}
// Woods, anywhere.
float wm_forest_globe_at(vec2 hp, vec2 lp, vec3 G, float h, float ny, float wl) {
    float wT = smoothstep(wm_blend0, wm_blend1, length(hp));
    float f2 = wT < 1.0 ? wm_forest_at(hp, lp, h, ny, wl) : 0.0;
    if (wT <= 0.0) return f2;
    float alt  = h - wl;
    float band = smoothstep(2.0, 6.0, alt) * (1.0 - smoothstep(40.0, 54.0, alt)) * smoothstep(0.70, 0.84, ny);
    float f3 = 0.0;
    if (band > 0.0) {
        vec3 P = G * wm_R;
        float m = wm_noise3(P * 0.0011 + 3.7) * 0.55 + wm_noise3(P * 0.0043 + 17.0) * 0.30 + wm_noise3(P * 0.017 + 5.0) * 0.15;
        m += 0.10 * (1.0 - smoothstep(4.0, 25.0, alt));
        m += (wm_noise3(P * 0.00013 + 41.0) - 0.5) * 0.35;
        f3 = band * smoothstep(0.37, 0.53, m);
    }
    return mix(f2, f3, wT);
}
float wm_forest_globe(vec2 hp, vec3 G, float h, float ny, float wl) { return wm_forest_globe_at(hp, hp, G, h, ny, wl); }
// The fine shape of the land on the sphere: the landscape's FBM made from 3D noise. A float
// cannot hold a position on the planet finely enough for its small octaves, so the includer
// supplies, per octave, the lattice cell and the position in it of a nearby origin
// (WM_CELL(i), WM_FRAC(i) - worked out on the CPU in double precision), and `D` is the point's
// offset from that origin in metres (planet frame).
#ifdef WM_CELL
float wm_shape3(vec3 D, float oct_f) {
    int   oct = int(ceil(oct_f));
    float fr  = 1.0 - (float(oct) - oct_f);
    float a = 0.0, b = 1.0, s = 0.003;
    vec3  d = vec3(0.0);
    for (int i = 0; i < 12; ++i) {
        if (i >= oct) break;
        vec3 c  = WM_FRAC(i) + D * s;
        vec3 fl = floor(c);
        vec4 n  = wm_noised3(WM_CELL(i) + ivec3(fl), c - fl);
        float w = (i == oct - 1) ? fr : 1.0;
        d += n.yzw * (0.8 * w);
        a += b * n.x * w / (1.0 + dot(d, d));
        b *= 0.5; s *= 2.0;
    }
    return a;
}
#endif
