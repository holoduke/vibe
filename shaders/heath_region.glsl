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

// THE RACE TRACK'S OWN GROUND (second pass, 2026-12-06): the lap's line (assets/world/home.track: its 33 points, a
// closed loop), the access road and the paddock. No heath on the track, its run-off, the earth banks, the pit or
// among what stands along the lap (engine/track_dress.h: cones, drums, bales, hoardings, marshals' posts - all
// within 16 m of the line): 0 within 21 m of the line (the chords here lie up to 3 m off the curve between its
// points), all of it from 32 m. engine/heath.h race_clear: KEEP IN STEP (tests `[heath]` hold it against the real
// line and the real list of things).
const int  kHeathRaceN = 33;
const vec2 kHeathRace[33] = vec2[33](
    vec2(1346.0, 2335.0), vec2(1339.0, 2270.0), vec2(1336.0, 2210.0), vec2(1326.0, 2172.0), vec2(1300.0, 2150.0), vec2(1262.0, 2142.0),
    vec2(1225.0, 2140.0), vec2(1188.0, 2141.0), vec2(1150.0, 2146.0), vec2(1115.0, 2160.0), vec2(1092.0, 2190.0), vec2(1078.0, 2225.0),
    vec2(1060.0, 2252.0), vec2(1032.0, 2260.0), vec2(1000.0, 2250.0), vec2(974.0, 2266.0), vec2(976.0, 2300.0), vec2(1006.0, 2318.0),
    vec2(1040.0, 2340.0), vec2(1052.0, 2375.0), vec2(1044.0, 2412.0), vec2(1022.0, 2445.0), vec2(1028.0, 2486.0), vec2(1062.0, 2516.0),
    vec2(1108.0, 2520.0), vec2(1150.0, 2498.0), vec2(1180.0, 2465.0), vec2(1215.0, 2440.0), vec2(1252.0, 2420.0), vec2(1284.0, 2406.0),
    vec2(1316.0, 2398.0), vec2(1338.0, 2392.0), vec2(1350.0, 2370.0));
float heath_race_clear(vec2 p) {
    float d = 1e9;
    for (int i = 0; i < kHeathRaceN; ++i) d = min(d, hr_seg(p, kHeathRace[i], kHeathRace[(i + 1) % kHeathRaceN]));
    float k = smoothstep(21.0, 32.0, d);
    k *= smoothstep(14.0, 24.0, hr_seg(p, vec2(1346.0, 2258.0), vec2(1556.0, 2262.0)));                  // the access road
    k *= smoothstep(13.0, 24.0, distance(p, vec2(1013.0, 2286.0)));                                      // the wreck and the drums in the hairpin's infield
    vec2 q = max(max(vec2(1356.0, 2215.0) - p, p - vec2(1440.0, 2300.0)), vec2(0.0));                    // the paddock
    return k * smoothstep(12.0, 24.0, length(q));
}

// THE AIRFIELD'S HILLS (2026-12-07; the owner: "around the airfield also make purple grass like at the dirt road ...
// the grass goes higher altitude than the green one"). Drawn by hand as the hill track's are: a band along the foot of
// the northern hills (behind the runway and the base, round the base's north side), the big hill's lower flank north
// of the hangar, a band on the southern slope under the saddle, the saddle round the plane spotters' viewpoint, the
// hill at the runway's west end, a knoll east of the base and the far side of the valley east of the saddle. They
// reach up the slopes to where the snow starts (the cap of 76 - 86 m does not hold here: the placement's snow rule and
// terrain_rm_main_light.glsl's end them - higher on the sunny faces), above the green grass, which ends at 52 - 75 m.
// heath_air_clear keeps them off what is built: the airfield's terrace (every runway, taxiway, apron, road, car park
// and floor lies on it) and the viewpoint, with a frayed margin, and fades them out toward the box's sides. The
// paving's own masks (the lawn, the near ground's bake: engine/airfield.h grass_free) cut them as they cut all grass.
// engine/heath.h: KEEP IN STEP (tests `[heath][airfield]` hold the rectangles against engine/airfield.h and the
// viewpoint's package).
const vec4 kHeathAirBox = vec4(-80.0, -800.0, 1530.0, -20.0);             // x0, z0, x1, z1
const vec4 kHeathAirTerrace[3] = vec4[3](vec4(100.0, -410.0, 1455.0, -250.0), vec4(1030.0, -625.0, 1455.0, -410.0), vec4(1455.0, -444.0, 1510.0, -420.0));
const vec4 kHeathSpot = vec4(1052.5, -198.0, 1088.0, -165.5);             // assets/places/spotting/spotting.places
const int  kHeathAirNN = 9;                                               // the foot of the northern hills
const vec2 kHeathAirN[9] = vec2[9](vec2(60.0, -465.0), vec2(300.0, -470.0), vec2(560.0, -465.0), vec2(800.0, -470.0), vec2(990.0, -500.0),
                                   vec2(1000.0, -650.0), vec2(1150.0, -665.0), vec2(1300.0, -670.0), vec2(1420.0, -655.0));
const int  kHeathAirSN = 6;                                               // the southern slope under the saddle
const vec2 kHeathAirS[6] = vec2[6](vec2(40.0, -225.0), vec2(300.0, -215.0), vec2(600.0, -212.0), vec2(900.0, -208.0), vec2(1040.0, -205.0), vec2(1160.0, -215.0));
float hr_rect_out(vec2 p, vec4 r) { return length(max(max(r.xy - p, p - r.zw), vec2(0.0))); }
bool  heath_in_air(vec2 p) { return p.x > kHeathAirBox.x && p.x < kHeathAirBox.z && p.y > kHeathAirBox.y && p.y < kHeathAirBox.w; }
float heath_air_clear(vec2 p) {
    float d = min(min(hr_rect_out(p, kHeathAirTerrace[0]), hr_rect_out(p, kHeathAirTerrace[1])), hr_rect_out(p, kHeathAirTerrace[2]));
    d += 12.0 * (hr_vn(p * (1.0 / 37.0) + vec2(2.3, 6.1)) - 0.5);
    float k = smoothstep(11.0, 30.0, d);
    k *= smoothstep(8.0, 18.0, hr_rect_out(p, kHeathSpot) + 4.0 * (hr_vn(p * (1.0 / 11.0) + vec2(4.4, 0.7)) - 0.5));
    vec2  e = min(p - kHeathAirBox.xy, kHeathAirBox.zw - p);
    return k * smoothstep(10.0, 90.0, min(e.x, e.y) + 40.0 * (hr_vn(p * (1.0 / 47.0) + vec2(8.8, 3.3)) - 0.5));
}
// The regions as drawn (0..1), before what is built is kept clear.
float heath_air_region(vec2 p) {
    float dn = 1e9, ds = 1e9;
    for (int i = 0; i + 1 < kHeathAirNN; ++i) dn = min(dn, hr_seg(p, kHeathAirN[i], kHeathAirN[i + 1]));
    for (int i = 0; i + 1 < kHeathAirSN; ++i) ds = min(ds, hr_seg(p, kHeathAirS[i], kHeathAirS[i + 1]));
    float w = 34.0 * (hr_vn(p * (1.0 / 41.0) + vec2(5.2, 1.4)) - 0.5);
    float r = 40.0 * (hr_vn(p * (1.0 / 90.0) + vec2(0.6, 7.7)) - 0.5);
    float o = 0.88 * (1.0 - smoothstep(30.0, 95.0, dn + w));
    o = max(o, 0.90 * (1.0 - smoothstep(25.0, 85.0, ds + w)));
    o = max(o, 0.95 * hr_blob(p, vec2(930.0, -570.0), 140.0 + r, 70.0));     // the big hill's lower flank, north of the hangar
    o = max(o, 0.95 * hr_blob(p, vec2(1010.0, -140.0), 110.0 + r, 60.0));    // the saddle, west of the viewpoint
    o = max(o, 0.85 * hr_blob(p, vec2(1140.0, -110.0), 90.0 + r, 50.0));     // ... and east of it, above the valley
    o = max(o, 0.80 * hr_blob(p, vec2(1400.0, -140.0), 70.0 + r, 40.0));     // the valley's far side
    o = max(o, 0.90 * hr_blob(p, vec2(20.0, -310.0), 120.0 + r, 60.0));      // the hill at the runway's west end
    o = max(o, 0.80 * hr_blob(p, vec2(1480.0, -615.0), 65.0, 40.0));         // the knoll east of the base
    return o;
}
float heath_air_open(vec2 p) { float o = heath_air_region(p); return o > 0.004 ? o * heath_air_clear(p) : 0.0; }
// THE SNOW GIVES WAY TO IT (second step, same day: round the airfield the snow line lies at 65 - 75 m, right at the
// terrace's edge - the hills were white from the cut slopes' foot and there was no room for heath above the green).
// Where these regions are drawn the snow starts up to 22 m higher: the snow line of the ground's material
// (terrain_rm_shading_helpers.glsl getMaterial), of the placement (tuft_place.comp step 4) and of the heath's ground
// (terrain_rm_main_light.glsl) all add this. Smooth in x, z (the regions' outline, not the drifts), 0 outside the box.
float heath_snow_lift(vec2 p) {
    if (!heath_in_air(p)) return 0.0;
    vec2 e = min(p - kHeathAirBox.xy, kHeathAirBox.zw - p);
    return 22.0 * smoothstep(0.05, 0.55, heath_air_region(p)) * smoothstep(0.0, 60.0, min(e.x, e.y));
}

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
        if (o > 0.004) o *= heath_race_clear(p);
    } else if (heath_in_air(p)) {
        o = heath_air_open(p);           // THE AIRFIELD'S HILLS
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
    // (second pass: the band was 0.17 of the noise wide; now 0.215, the added part on the outside - the outer two thirds
    //  of that are the FRINGE, heath_want / heath_size / heath_turf_drop / heath_ground below)
    return smoothstep(th - 0.13, th + 0.085, n) * smoothstep(0.0, 0.12, open);
}

// (`open`: heath_open(p), for a caller that has it already)
float heath_cover_open(vec2 p, float open, float h, vec3 n, float water) {
    if (open <= 0.004) return 0.0;
    float steep = 1.0 - n.y;
    bool air = heath_in_air(p);
    // (heather takes the slopes and the sunny faces before the level ground)
    open = clamp(open + 0.26 * smoothstep(0.01, 0.07, steep) * (0.35 + 0.65 * smoothstep(-0.25, 0.25, n.z)) - 0.08, 0.0, 1.0);
    float k = heath_drift(p, open);
    k *= smoothstep(water + 2.5, water + 6.0, h) * (1.0 - (air ? smoothstep(112.0, 122.0, h) : smoothstep(76.0, 86.0, h)));      // (the airfield's hills: on to the snow line)
    k *= 1.0 - (air ? smoothstep(0.18, 0.26, steep) : smoothstep(0.13, 0.20, steep));      // (the airfield's hills: heather on their banks to ~40 degrees)
    return k;
}
float heath_cover(vec2 p, float h, vec3 n, float water) { return heath_cover_open(p, heath_open(p), h, n, water); }

// THE FRINGE (second pass, 2026-12-06: "drifts end in a hard line"). A drift thins out over several metres: in its
// outer part the clumps are fewer and smaller and stand in the ordinary grass, a few outliers beyond them, and the
// ground's colour follows. One set of rules for the placement, the turf and the ground (engine/heath.h: twins).
//   heath_thin(k, edge)   the cover next to ground that is cleared (a track's bed, its banks, paving): `edge` is the
//                         grass mask averaged over 4 m (1 = grass all round, 0.5 = at the mask's edge) - the heath
//                         frays out toward a verge as it does toward the open grass.
//   heath_want(kind, k)   the share of a kind's candidates that stand in cover k (kind 1 plume grass, 2 heather, 3 the
//                         rusty tussocks): heather is the drift's body and a tenth of it strays into the fringe;
//                         the plume grass reaches further out; the tussocks are the fringe's own plant.
//   heath_size(k)         a clump's size there (half size at the very edge).
//   heath_turf_drop(k)    the share of the turf that gives way (none in the outer fringe: grass and heath mix).
//   heath_ground(k)       how much of the heath's colour the ground has.
float heath_thin(float k, float edge) { return k * mix(0.15, 1.0, smoothstep(0.50, 0.90, edge)); }
float heath_want(int kind, float k) {
    if (kind == 1) return 0.10 * smoothstep(0.02, 0.20, k) + 0.90 * smoothstep(0.18, 0.62, k);
    if (kind == 2) return 0.10 * smoothstep(0.03, 0.22, k) + 0.90 * smoothstep(0.26, 0.82, k);
    return 0.25 * k + 0.75 * 4.0 * k * (1.0 - k);
}
float heath_size(float k)      { return mix(0.50, 1.0, smoothstep(0.08, 0.78, k)); }
float heath_turf_drop(float k) { return 0.72 * smoothstep(0.30, 0.86, k); }
float heath_ground(float k)    { return smoothstep(0.20, 0.82, k); }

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

// THE HEATH FROM AFAR (2026-12-07): what the far ground's heath colour is multiplied by, so that the ground alone
// (where the plants have thinned away or ended) has the colour the planted heath has in the picture. A clump's albedo
// on flat ground is brighter and pinker than the clump: the plant shades itself. Measured, not guessed
// (terrain_rm_main_light.glsl THE HEATH; docs/ARCHITECTURE.md "The heath from afar"): re-measure when the clumps'
// colours, cards or shading change.
const vec3 kHeathFarLit    = vec3(0.63, 0.82, 0.57);
// ... and what the plume grass's pale heads add to that from 120 - 150 m, where they alone still stand (the ground
// takes it over as they dissolve at their range's end, engine/heath.h kPlumeRange).
const vec3 kHeathPlumeLift = vec3(1.17, 1.38, 1.10);
#endif
