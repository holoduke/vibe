// terrain_rm_ground_relief.glsl - part of terrain_raymarch.frag (included there after the shading helpers; not a
// shader of its own). THE OPEN GROUND CLOSE UP (2026-12-12, agent "ground"; docs/ARCHITECTURE.md "The open ground close
// up: hummocks, cracks, holes, outcrops").
//
// The owner: "the ground terrain can we make it more detailed. Specially the green where there is no grass. More
// variation in height on a small level. Cracks, holes, rocks etc."
//
// Between the turf's clumps and where none grows the ground was the palette's green with the forest-floor scan as a
// tint and its stones as a few cm of displacement - an even, smooth sheet from standing height. The reference game's
// ground close up is material layers with their own height maps blended by height, displaced in screen space, plus
// placed stones. This adds, by formula (no texture, nothing to ship), what a field's ground has that the scan does not:
//   hummocks   the sward's small rises and dips, up to ~4 cm over 0.3 - 2.5 m, everywhere (the grass stands on the
//              marched surface and is depth-tested against the raised one: more would bury the turf's roots);
//   and BARE FEATURES, where the grass gives way (ground_relief_cells.glsl grc_bare - the placement, tuft_place.comp,
//   drops its clumps there, so these are real bare spots):
//   worn earth patches where the sward is broken and the soil shows, lying low (a third of the clumps stay);
//   dry mud    level patches of clay dried into plates 15 - 35 cm across, the cracks between them, the plates' edges
//              curled up a little;
//   mole hills heaps of fresh dark earth 35 - 65 cm across, 6 - 11 cm high;
//   burrows    holes 10 - 20 cm across with the spoil banked round them (the hole is the marched surface; its rim and
//              the ground round it stand higher);
//   outcrops   rock breaking the surface, 0.9 - 2.7 m across, 4 - 13 cm proud, faceted (terrain_rm_pebbles.glsl
//              peb_shape - the loose stones' shape at a larger size), more on sloping ground; the debris lays stones
//              and grit round their foot.
// One height function (gr_height) gives the screen-space displacement's height (metres; it only ever RAISES the ground
// over the marched surface - the RT shadow's rule: the base BLAS stays under the drawn surface), and by three taps the
// lighting's normal. The colour (gr_colour): light and dark with the hummocks everywhere; the hue only on the bare
// features - where no clump stands, so grass_ground.glsl (the blades' colour at their foot) needs nothing new. Worked
// out where the ground's material is: in the baked ground texture (terrain_rm_bake.glsl - once per texel as the camera
// moves; the relief shadow rm_bake_relief_shadow reads the bake's height) and for the pixels worked out per frame.
// Within kGrReach only; every feature gone once it is smaller than about two texels / pixels.
// Switch: scene rm_perf.x bit 4096 (VIBE_NO_GROUND_RELIEF=1 off; in the bake's key). The placement's side has its own
// (P_COL1.w ... see tuft_place.comp "THE OPEN GROUND'S BARE FEATURES").
#if !defined(VIBE_WATER) && !defined(VIBE_LITE)
#include "ground_relief_cells.glsl"   // where the bare features are (shared with the plants' placement)
#define GND_RELIEF ((int(scene.rm_perf.x) & 4096) != 0)
const float kGrReach = 40.0;            // the height and the normal (the displacement reaches 48 m)
const float kGrColReach = 80.0;         // the bare features' colour (where the grass gives way: tuft_place.comp fades its cut out by then)
const int   kGrEarth = 44;              // the bare earth's scan: dry silt with grit and grass bits (Ground083, the water bed's silt set - loaded already)
const float kGrEarthK = 0.9;            // its repeats a metre
const float kGrHumLight = 2.6;          // the hummocks' slope in the light, against their height (gr_slope)
#define GR_DEBUG ((int(scene.rm_perf.x) & 8192) != 0)     // VIBE_TEST_GROUND_RELIEF=1: the features in false colours (gr_colour)

// What the relief needs to know about the place - worked out once per pixel (slow fields), not per tap.
struct GrSite {
    float amp;      // the hummocks' share (less on steep ground)
    float dry;      // the dried-mud patches' share
    float worn;     // the worn-earth patches' share
    float stony;    // how likely a cell's outcrop
    float ny;       // the ground's normal's y
    float fpx;      // metres per pixel (or per baked texel) - what is finer fades
};
// The height's parts at one point (the colour reads them at the pixel itself).
struct GrPt {
    float h;        // metres over the marched surface
    float hum;      // the hummocks' own height (light and dark)
    float worn;     // 1 on worn earth (its ragged edge in)
    float crack;    // 1 in a crack
    float plate;    // 1 on a mud plate
    float heap;     // 1 on a mole hill's loose earth
    float hole;     // 1 down a burrow
    float rim;      // the spoil round it
    float rock;     // 1 on an outcrop
    float rk_id;    // the outcrop's own random number (a mud plate's, on the mud)
};

GrSite gr_site(vec3 pos, vec3 nor, float t) {
    GrSite S;
    S.ny    = nor.y;
    S.amp   = mix(0.6, 1.0, smoothstep(0.80, 0.95, nor.y));
    S.dry   = grc_dry(pos.xz, nor.y);
    S.worn  = grc_worn(pos.xz) * (1.0 - S.dry);
    S.stony = grc_stony(pos.xz, nor.y);
    S.fpx   = t * 2.0 * scene.viewport.w;
    return S;
}

// The height at p (metres, >= 0) and its parts.
float gr_height(vec2 p, GrSite S, out GrPt P) {
    P.h = 0.0; P.hum = 0.0; P.worn = 0.0; P.crack = 0.0; P.plate = 0.0; P.heap = 0.0; P.hole = 0.0; P.rim = 0.0; P.rock = 0.0; P.rk_id = 0.0;
    float f = S.fpx;
    // HUMMOCKS: three sizes, each gone before it is under ~3 pixels across
    float hum = 0.022 * smoothstep(0.25, 0.95, tile_noise2(p, 0.45, vec2(3.0)))
              + 0.018 * tile_noise2(p, 1.3, vec2(17.0)) * (1.0 - smoothstep(0.10, 0.25, f))
              + 0.012 * tile_noise2(p, 3.7, vec2(41.0)) * (1.0 - smoothstep(0.035, 0.09, f));
    hum *= S.amp;
    float h = hum;
    P.hum = hum;
    // WORN EARTH: it lies low, with its own grain (the silt scan's height - crumbs, small stones - and clods a hand
    // across); the sod's edge stands proud round it
    float wv = S.worn > 0.01 ? S.worn * smoothstep(0.25, 0.65, grc_worn_fray(p) * 0.7 + 0.3 * S.worn) : 0.0;
    P.worn = wv;
    if (wv > 0.01) {
        float lodE = log2(max(f * kGrEarthK * 1024.0, 1.0));
        RmAt  A = rm_at(p * kGrEarthK + vec2(0.31, 0.77), lodE);
        float eh = rm_at_normal(kGrEarth, A, lodE).a;
        float clod = smoothstep(0.55, 0.9, tile_noise2(p, 8.0, vec2(37.0))) * (1.0 - smoothstep(0.03, 0.08, f));
        h = mix(h, 0.004 + 0.016 * eh + 0.014 * clod + 0.3 * hum, wv);
        h += 0.024 * 4.0 * wv * (1.0 - wv) * (1.0 - smoothstep(0.08, 0.2, f));
    }
    // DRY MUD: plates of a Voronoi pattern, cracks between them; the plates' edges curl up (further off the patch's
    // pale tone only)
    P.plate = S.dry;
    if (S.dry > 0.01 && f < 0.03) {
        float kC = grc_cell_size(0.26), nC = grc_cells(0.26);
        vec2 pw = p + (vec2(tile_noise2(p, 2.6, vec2(1.0)), tile_noise2(p, 2.6, vec2(8.0))) - 0.5) * 0.10;     // (the cracks wander: no straight edges)
        vec2 q = pw / kC, iq = floor(q), fq = q - iq;
        float d1 = 8.0, d2 = 8.0; vec2 g1 = vec2(0.0);
        for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
            vec2 g = vec2(float(i), float(j));
            vec2 o = g + vec2(grc_cell(iq + g, nC, 1.0), grc_cell(iq + g, nC, 2.0)) - fq;
            float d = dot(o, o);
            if (d < d1) { d2 = d1; d1 = d; g1 = g; } else if (d < d2) d2 = d;
        }
        float e = (sqrt(d2) - sqrt(d1)) * 0.5 * kC;           // metres to the plate's edge (about)
        float cw = 0.006 + 0.010 * smoothstep(0.03, 0.0, abs(tile_noise2(p, 2.1, vec2(9.0)) - 0.5));     // (some cracks open wider)
        float cr = 1.0 - smoothstep(cw * 0.6, cw + f, e);
        float fade = S.dry * (1.0 - smoothstep(0.012, 0.03, f));
        float pid = grc_cell(iq + g1, nC, 3.0);                       // (the plate's own number: its height and tone)
        float plate = 0.020 + 0.010 * (1.0 - smoothstep(0.01, 0.05, e)) + 0.008 * pid;
        h = mix(h, mix(plate, 0.002, cr), fade);
        P.crack = cr * fade; P.rk_id = pid;
        P.hum *= 1.0 - fade;
    }
    // MOLE HILLS and BURROWS (the earth's colour as far as the colour reaches; the shape while it is a few pixels)
    {
        vec2 c; float R, H;
        int k = grc_heap(p, 1.0, c, R, H);
        float d = length(p - c);
        if (k == 1) {
            float u = clamp(1.0 - d * d / (R * R), 0.0, 1.0);
            float crumb = 0.016 * tile_noise2(p, 6.0, vec2(5.0)) * (1.0 - smoothstep(0.02, 0.05, f));
            h = max(h, (H * u * sqrt(u) + crumb * u) * (1.0 - smoothstep(0.08, 0.16, f)));
            P.heap = smoothstep(R * 1.12, R * 0.80, d);
            P.hum *= 1.0 - P.heap;
        } else if (k == 2) {
            float near = 1.0 - smoothstep(0.03, 0.06, f);
            float rim = 0.035 * exp(-(d - 1.5 * R) * (d - 1.5 * R) / (0.36 * R * R));
            float inside = smoothstep(R * 1.05, R * 0.75, d);
            h = mix(max(h, rim * near + 0.6 * h), h * (1.0 - near), inside);
            P.hole = inside * smoothstep(R * 1.05, R * 0.35, d) * mix(0.5, 1.0, near);
            P.rim = smoothstep(0.004, 0.02, rim) * (1.0 - inside);
        }
    }
    // OUTCROPS (to ~0.4 m a pixel: they are 0.9 - 2.7 m across)
    if (f < 0.40) {
        vec2 c; vec3 rr; float a, H;
        float R = grc_outcrop(p, S.stony, c, rr, a, H);
        if (R > 0.0) {
            vec2 u = mat2(cos(a), sin(a), -sin(a), cos(a)) * (p - c) / R;
            if (dot(u, u) < 2.0) {
                float k; vec2 g;
                float sh = peb_shape(u * vec2(1.0, mix(1.0, 1.6, rr.z)), rr, k, g);
                float grain = 0.012 * tile_noise2(p, 6.0, vec2(19.0)) * (1.0 - smoothstep(0.02, 0.05, f));
                float hr = H * peb_soil(sh) / (1.0 - kPebBury) + grain * step(0.0, k);
                h = max(h, hr);
                P.rock = smoothstep(-0.02, 0.04, k) * step(0.004, hr);
                P.rk_id = rr.y;
                P.hum *= 1.0 - P.rock;
            }
        }
    }
    P.h = h;
    return h;
}

// The relief's slope (dh/dx, dh/dz) at the pixel, and its height and parts there.
vec2 gr_slope(vec3 pos, GrSite S, out GrPt P) {
    float e = clamp(S.fpx * 0.75, 0.003, 0.05);
    GrPt Q, R;
    float h0 = gr_height(pos.xz, S, P);
    float hx = gr_height(pos.xz + vec2(e, 0.0), S, Q);
    float hz = gr_height(pos.xz + vec2(0.0, e), S, R);
    // (the hummocks' slope counts kGrHumLight times in the light: their height is held low for the grass's roots -
    //  the blades stand on the marched surface - but a sward's rises and dips must read under the sun)
    vec2 g = (vec2(hx - h0, hz - h0) + (kGrHumLight - 1.0) * vec2(Q.hum - P.hum, R.hum - P.hum)) / e;
    float gl = length(g);
    if (gl > 1.6) g *= 1.6 / gl;                                // (a crack's wall: steep, not a cliff in the light)
    return g;
}

// The colour: what the relief shows over the ground's own colour `col`.
vec3 gr_colour(vec3 col, vec3 pos, GrSite S, GrPt P) {
    // light and dark with the hummocks (under the clumps too: brightness only)
    col *= mix(0.82, 1.08, smoothstep(0.004, 0.04, P.hum));
    // THE FLOOR BETWEEN THE CLUMPS: the matted-grass scan's light and dark (slot 8, the lawn's floor - the ground layers'
    // turf, terrain_rm_main_ground.glsl), brightness only, while a pixel resolves it. The wider world's turf colour was an
    // even, saturated green there - the owner's "green where there is no grass".
    float fl_w = 0.75 * (1.0 - smoothstep(0.04, 0.12, S.fpx)) * (1.0 - max(max(P.worn, P.plate), max(P.heap, P.rock)));
    if (fl_w > 0.01) {
        vec4 nT; vec3 aT;
        rm_det_sample(8, pos.xz * 0.42 + vec2(7.1, 4.4), log2(max(S.fpx * 0.42 * float(textureSize(u_albedo[8], 0).x), 1.0)), nT, aT);
        float lT = dot(aT / max(textureLod(u_albedo[8], vec2(0.5), 12.0).rgb, vec3(0.02)), vec3(0.299, 0.587, 0.114));
        col *= mix(1.0, pow(clamp(lT, 0.35, 2.0), 1.4), fl_w);
    }
    // the bare features: the hue (no clump stands there - grc_bare). The earth: the silt scan's grain (its light and
    // dark and its specks round its own mean) in a brown loam's tone - the reference's way of a scan under the land's
    // colour; the tone a little toward the palette's dry earth, so the region's palette still says what soil it is.
    vec3 dry  = scene.rm_ground_dry.rgb;
    vec3 loam = mix(vec3(0.150, 0.108, 0.070), dry * vec3(0.85, 0.72, 0.58), 0.30);
    vec4 nE; vec3 aE;
    float lodE = log2(max(S.fpx * kGrEarthK * float(textureSize(u_albedo[kGrEarth], 0).x), 1.0));
    rm_det_sample(kGrEarth, pos.xz * kGrEarthK + vec2(0.31, 0.77), lodE, nE, aE);
    vec3 grain = clamp(aE / max(textureLod(u_albedo[kGrEarth], vec2(0.5), 12.0).rgb, vec3(0.02)), vec3(0.35), vec3(2.2));
    grain = mix(vec3(dot(grain, vec3(0.299, 0.587, 0.114))), grain, 0.45);          // (its hue only a little: the scan is olive)
    vec3 earth = loam * grain * mix(0.85, 1.12, tile_noise2(pos.xz, 0.7, vec2(7.0)));
    // worn patches: the loam through a broken sward, ragged (grc_worn_fray: the clumps thin by the same)
    col = mix(col, earth, P.worn * 0.9);
    // dried mud: pale grey-brown plates with the scan's grain, dark cracks
    if (P.plate > 0.001) {
        vec3 mud = vec3(0.31, 0.262, 0.200) * mix(vec3(1.0), grain, 0.6) * mix(0.80, 1.10, P.rk_id) * mix(0.90, 1.06, tile_noise2(pos.xz, 4.0, vec2(23.0)));      // (each plate its own tone: dried at its own pace)
        col = mix(col, mud, P.plate * 0.92);
        col = mix(col, earth * 0.30, P.crack);
    }
    // fresh earth on a mole hill and round a burrow (darker, damp); the burrow's dark
    col = mix(col, earth * 0.58, max(P.heap, P.rim * 0.8));
    col = mix(col, earth * 0.10, P.hole);
    // the outcrop: the rock scan's light and dark (not its moss's green) in the palette's rock tone, lichen in patches
    if (P.rock > 0.001) {
        const vec3 kLum = vec3(0.299, 0.587, 0.114);
        vec3 mK = max(textureLod(u_albedo[45], vec2(0.5), 12.0).rgb, vec3(0.02));
        float lod = log2(max(S.fpx * 0.5 * float(textureSize(u_albedo[45], 0).x), 1.0));
        vec3 sc = textureLod(u_albedo[45], pos.xz * 0.5 + vec2(3.7, 1.9) + P.rk_id * 7.0, lod).rgb;
        vec3 rk = scene.rm_rock.rgb * clamp(dot(sc, kLum) / dot(mK, kLum), 0.35, 2.0) * mix(0.80, 1.20, P.rk_id);
        float lich = smoothstep(0.55, 0.75, tile_noise2(pos.xz, 3.3, vec2(51.0))) * 0.6;
        rk = mix(rk, vec3(0.36, 0.37, 0.31) * mix(0.8, 1.1, P.rk_id), lich);
        col = mix(col, rk, P.rock);
    }
    if (GR_DEBUG) {      // (VIBE_TEST_GROUND_RELIEF=1: worn yellow, mud blue, cracks dark blue, mole hills / burrows magenta, outcrops red)
        col = mix(col, vec3(0.8, 0.7, 0.0), P.worn); col = mix(col, vec3(0.0, 0.3, 0.9), P.plate); col = mix(col, vec3(0.0, 0.0, 0.2), P.crack);
        col = mix(col, vec3(0.8, 0.0, 0.8), max(max(P.heap, P.hole), P.rim)); col = mix(col, vec3(0.9, 0.0, 0.0), P.rock);
    }
    return col;
}
#endif
