// water_surf.glsl - the surf on the sea's beaches (2026-11-27; after the reference game's surf,
// survey notes outside the repo: dev/cd-shaders/survey/SURF.md - its cycle, its four staggered
// fronts and their mask along the coast, the coast distance as the fronts' road; the shoaling,
// breaking, swash and backwash below are ours, the reference does those with its shallow-water
// solver). A front comes in from the surf zone's outer edge, slows as the water gets shallow,
// rises and steepens (shoaling), breaks where the depth is under 1.28 x its height and runs on as
// a bore of white water; at the shoreline it throws a thin sheet of foamy water up the beach
// (the swash), which stops and drains back (the backwash), leaving the sand dark and glossy.
// One function, su_at, for every user: the hit (terrain_raymarch.frag: the sea's search and the
// swash over the sand), the sea's grid (water_grid.vert), the water's shading
// (terrain_rm_main_water.glsl: normal, foam), the wet sand (shore_wet.glsl sw_terrain_band).
// CPU twin (height only): engine/surf_wave.h surf::eta (water_fx.cpp surf_eta) - keep the constants and the clock in step.
// Needs scene_ubo.glsl (tile_noise2, tile_h21). Off with VIBE_NO_SURF=1 (water_wet bit 16384).
#ifndef VIBE_WATER_SURF_GLSL
#define VIBE_WATER_SURF_GLSL

struct SuAt {
    float eta;    // the water's surface over the sea's level (m); the place is under water where eta > z0
    float foam;   // the foam LEFT BEHIND 0..1 (an amount: thick just behind a front, lace and streaks a few metres on)
    float roll;   // 0..1: the white water itself - the breaking crest's line, the bore's tumbling face, the swash's leading edge
    float edge;   // how high up the beach the swash's edge stands now (m over the sea's level; 0 = none)
    float peak;   // the high-water mark of this swash (m): the sand below it is soaked
    float film;   // 0..1: sand the backwash has just left (a film of water draining away over ~4 s)
    float crest;  // 0..1: the back and top of a rising wave (thin water the light comes through: lighter)
    float face;   // 0..1: its steep front face, just before it breaks (darker)
};

const float kSuIn    = 11.0;    // s: a front's run from the surf zone's outer edge to the shoreline
const float kSuSwash = 8.0;     // s: the swash's run-up (30 %) and backwash (70 %); 1 s of the 20 s cycle is calm
// (the four fronts of the reference's 20 s cycle all run at every place, 5 s apart - two or three
//  crests in the surf zone at once; the reference's 44 m noise says which of them is the big one here)

bool  su_on()  { return SW_ON(16384); }
// The open sea's wind (environment.cpp sea_wind: a breeze at least).
float su_wind() { return max(scene.water_wind.z, scene.water_sun.z); }
// The height of the waves that reach the surf zone (m): 0.6 of a fully developed sea's
// Hs = 0.21 U^2 / g, 0.35 .. 1.8 m (0.8 m in clear weather's sea breeze of 7.9 m/s, 1.8 m in a gale).
float su_h0(float W) { return clamp(0.013 * W * W, 0.35, 1.8); }
// The surf zone's width (m, out from the shoreline along the distance to the coast).
float su_reach(float W) { return 20.0 + 2.0 * W; }
// EACH WAVE ITS OWN CREST, AND SETS (2026-12-08, agent "water"; the owner at the beach bar: "sometimes waves connect
// suddenly over a wide area. also the sides have a hard border"). A front was one crest along the whole coast, the same
// height everywhere (but for the four fronts' 0.6 - 1 pick), so it rose out of the sea and broke along all its length in
// the same moment, and it ended where the shelf ended. Now each wave - n its cycle, j its front - has
//  - its place in a SET: one wave every 5 s (m = 4 n + j), in groups of seven: three or four big ones, then smaller ones
//    (the swell's groups);
//  - its own CREST along the coast: a value noise of ~90 m cells with an offset of its own, cut at a level its set picks -
//    a set's waves are long crests with few gaps, a lull's short pieces; where a crest ends the wave tapers to a seventh
//    over 20 - 40 m, irregularly, instead of stopping;
//  - its own outer edge: the front rises out of the sea 0.8 - 1.2 x the zone's width out, not on one line.
// Along a crest the height now varies, so it breaks first where it is highest (in deeper water: hb = H / 0.78) and the
// break runs along it toward its ends as it comes in - it PEELS, as a wave does on a real beach.
// x: the wave's height factor here (0.08 .. 1.15), y: its outer edge's factor. CPU twin: engine/surf_wave.h wave().
vec2 su_wave(float n, int j, vec2 xz) {
    float m = 4.0 * n + float(j);
    float setk = clamp(0.5 + 0.5 * cos(6.2831853 * m / 7.0) + 0.35 * (tile_h21(vec2(m, 3.0)) - 0.5), 0.0, 1.0);
    vec2  off = vec2(tile_h21(vec2(m, 31.0)), tile_h21(vec2(m, 43.0))) * 97.0;
    float lo = mix(0.58, 0.15, setk);
    float env = smoothstep(lo, lo + 0.30, tile_noise2(xz, 0.011, off));
    return vec2(mix(0.55, 1.15, setk) * mix(0.15, 1.0, env), 0.8 + 0.4 * tile_noise2(xz, 0.017, off.yx + 5.3));
}
// The deep water's limit for the fronts (below) wanders along the coast: x 0.7 .. 1.3 (no straight end where a shelf sinks away).
float su_deep_k(vec2 xz) { return 0.7 + 0.6 * tile_noise2(xz, 0.035, vec2(11.3, 4.1)); }

// THE PLACE'S NUMBERS, once a pixel (2026-12-08): which of the four fronts is the big one here (the reference's 44 m noise,
// drifting with the wind), the phase's jitter (the fronts come in at an angle, not ruled), the deep water's limit, and per
// front j the wave now running (its cycle n by the water's clock scene.water_params.w - every su_at caller passes that same
// clock): its height factor (the pick x its own size x su_wave), the one before it (its swash's soaked mark), its outer edge.
// Worked out here and not in su_at, which the hit's search calls many times a pixel at the same place.
struct SuPl { float pick; float jit; float dk; vec4 hv; vec4 hp; vec4 rw; };
SuPl su_place(vec2 xz) {
    SuPl p;
    p.pick = tile_noise2(xz, 0.0225, scene.water_swell.yz * 0.03);
    p.jit  = (tile_noise2(xz, 0.021, vec2(3.7)) - 0.5) * 0.25;
    p.dk   = su_deep_k(xz);
    for (int j = 0; j < 4; ++j) {
        float c = (float(j) + 0.5) * 0.25;
        // (every front runs everywhere; the one the noise picks here at full height, the others at 0.6 -
        //  so the crests rise and fall along the coast and no front ends in a cut)
        float msk = 0.6 + 0.4 * (1.0 - smoothstep(0.03, 0.25, abs(p.pick - c)));
        float n = floor(0.05 * scene.water_params.w + p.jit + c);
        vec2  wv = su_wave(n, j, xz);
        p.hv[j] = msk * (0.75 + 0.5 * tile_h21(vec2(n, float(j) + 17.0))) * wv.x;
        p.hp[j] = msk * (0.75 + 0.5 * tile_h21(vec2(n - 1.0, float(j) + 17.0))) * su_wave(n - 1.0, j, xz).x;
        p.rw[j] = wv.y;
    }
    return p;
}

// The surf at a place: z0 = the ground's height over the sea's level there (m, < 0 under water),
// beta = the ground's slope there (|grad|), t = the water's clock (scene.water_params.w),
// pl = su_place(xz) (made with the same clock t), W = su_wind().
SuAt su_at(float z0, float beta, float t, SuPl pl, float W) {
    SuAt s;
    s.eta = 0.0; s.foam = 0.0; s.roll = 0.0; s.edge = 0.0; s.peak = 0.0; s.film = 0.0; s.crest = 0.0; s.face = 0.0;
    float H0 = su_h0(W), R = su_reach(W);
    float b = max(beta, 0.004);
    float D = -z0 / b;                 // the distance to the coast (m; < 0 up the beach)
    float h = max(-z0, 0.0);           // the depth
    if (D > 1.2 * R + 12.0) return s;
    // (2026-12-07: NO FRONTS IN DEEP WATER - a wave shoals and breaks where the water is a few of its heights deep. The surf zone
    //  is found by depth / slope, and where the bed bends - a beach's shelf, a steep coast - that put fronts over 10 - 50 m of water,
    //  in rings along the bend. Faded out from 3 H0 + 1 to 6 H0 + 2 m down. CPU twin: engine/surf_wave.h)
    // (2026-12-08: the limit wanders along the coast - su_deep_k)
    float kd = 1.0 - smoothstep((3.0 * H0 + 1.0) * pl.dk, (6.0 * H0 + 2.0) * pl.dk, h);
    if (kd <= 0.0) return s;
    for (int j = 0; j < 4; ++j) {
        float c = (float(j) + 0.5) * 0.25;
        float cyc = 0.05 * t + pl.jit + c;
        float n = floor(cyc);
        float tau = 20.0 * (cyc - n);
        // (each wave of a set its own height; 2026-12-08: and its own crest along the coast, su_wave)
        float hv = H0 * pl.hv[j];
        float ws = smoothstep(0.10, 0.40, hv);       // (a small wave - a crest's tapering end, a lull's - breaks with little white)
        float Rw = R * pl.rw[j];
        // its run-up (m, vertically): 1.1 x the wave's height, but on a flat beach no further than
        // 6 m + 10 x its height up the sand (friction and the sand drinking it stop it there)
        float Rv = min(1.1 * hv, b * (6.0 + 10.0 * hv));
        if (tau < kSuIn) {
            // THE FRONT COMES IN: D_f = R (1 - u)^2 - its speed goes as sqrt(distance), i.e. as
            // sqrt(g h) on an even slope: it slows as the water gets shallow.
            float u = tau / kSuIn;
            float Df = Rw * (1.0 - u) * (1.0 - u);
            float d = D - Df;                                      // metres behind the front (+ seaward)
            // (the swash before this one: its mark stays soaked and dries as this front comes in)
            float hp = H0 * pl.hp[j];
            s.peak = max(s.peak, min(1.1 * hp, b * (6.0 + 10.0 * hp)) * (1.0 - u));
            if (h <= 0.0 || d < -6.0 || d > 16.0) continue;
            float k_in = smoothstep(Rw, 0.8 * Rw, Df);               // (it rises out of the sea at the zone's edge)
            // shoaling (Green's law, from a depth of 3 x its height in)
            float Hs = hv * clamp(pow(3.0 * hv / max(h, 0.05), 0.25), 1.0, 1.5);
            float hb = Hs / 0.78;                                  // the depth it breaks at
            float bk = smoothstep(1.15 * hb, 0.85 * hb, h);        // 0: a rising wave, 1: broken (a bore of white water)
            float sp = smoothstep(0.45, 1.0, hb / max(h, 0.01));   // how near the break: its face steepens
            float wb = clamp(1.0 + 1.2 * h, 1.0, 5.0), wf = wb * mix(0.9, 0.16, sp);
            float yu = exp(-(d * d) / (d >= 0.0 ? wb * wb : wf * wf));
            float lt = clamp(0.8 + 1.5 * h, 0.8, 3.0);
            float yb = d >= 0.0 ? (1.0 - exp(-d / 0.12)) * exp(-d / lt) : 0.0;     // the bore: a step of white water, a tail behind
            float Hc = mix(Hs, min(Hs, h * (0.55 + 0.23 * h / hb)), bk);
            s.eta = max(s.eta, k_in * Hc * mix(yu, yb, bk));
            float big = k_in * smoothstep(0.1, 0.5, Hc);
            s.crest = max(s.crest, big * (1.0 - bk) * (d >= 0.0 ? yu : 0.4 * yu));
            s.face  = max(s.face,  big * (1.0 - bk) * sp * (d < 0.0 ? yu : 0.0));
            // WHITE WATER (2026-12-03, sea round 3; it was one amount: a band of 1 held for 1.5 - 3 m behind the
            // front and a tail of 0.5 over 8 m - with four fronts in the zone a broad white belt, the bore one
            // plate). Two things now. The ROLL: the crest's thin line as it spills (0.7 m), and once broken the
            // tumbling face and top of the bore, 0.45 - 0.95 m. The FOAM it leaves: thick right behind the roll,
            // a third of that 3 m on, a trace at 8 m - an amount the shading turns into lace and streaks.
            float fw = 0.45 + 0.5 * min(h, 1.0);
            float rl = smoothstep(0.7, 1.0, hb / max(h, 0.01)) * (1.0 - bk) * (1.0 - smoothstep(0.15, 0.55, abs(d)))
                     + bk * (d >= 0.0 ? (1.0 - smoothstep(0.4 * fw, fw, d)) * smoothstep(0.0, 0.06, d) : 0.0);
            float f = bk * (d >= 0.0 ? smoothstep(0.0, 0.3, d) * (0.62 * exp(-d / 2.2) + 0.20 * exp(-d / 7.0)) : 0.0);
            s.roll = max(s.roll, k_in * ws * min(rl, 1.0));
            s.foam = max(s.foam, k_in * ws * min(f, 1.0));
        } else {
            // THE SWASH: the bore, reaching the shoreline, throws a sheet up the beach - up fast and
            // slowing (thrown up the slope), then back down faster and faster (the backwash).
            float v = (tau - kSuIn) / kSuSwash;                    // 0..1 the swash, > 1 calm
            float ze = 0.0;
            if (v < 0.3)      { float a = 1.0 - v / 0.3; ze = Rv * (1.0 - a * a); }
            else if (v < 1.0) { float a = (v - 0.3) / 0.7; ze = Rv * (1.0 - a * a); }
            s.edge = max(s.edge, ze);
            s.peak = max(s.peak, v < 0.3 ? ze : Rv);
            if (ze > 0.0 && z0 < ze && z0 > -0.5) {      // (from half a metre deep up to its edge)
                // the sheet: thicker toward the sea, a few cm at the edge, thinning as it drains
                float th = min(mix(0.28, 0.12, clamp((v - 0.3) / 0.7, 0.0, 1.0)) * (ze - max(z0, 0.0)), 0.18);
                float y = z0 >= 0.0 ? z0 + th : th * clamp(1.0 + z0 / 0.5, 0.0, 1.0);
                s.eta = max(s.eta, y);
                float xe = (ze - z0) / b;                          // metres behind its edge
                // (2026-12-03, sea round 3: the sheet is thin water the sand shows through. A roll of foam at its
                //  edge, 0.3 m - going up; coming back the edge carries little. Behind it foam that thins within
                //  metres - 0.36 at the roll, 0.15 three metres back - and thins again as the sheet drains: lace,
                //  then streaks, then wet sand. It was a 1 m roll and 0.55 over the whole sheet.)
                float rl = (v < 0.3 ? 1.0 : 0.55 * (1.0 - smoothstep(0.3, 0.8, v))) * (1.0 - smoothstep(0.10, 0.38, xe));
                float f = mix(0.36, 0.08, smoothstep(0.05, 0.8, v)) * (0.30 + 0.70 * exp(-xe / 2.5));
                float wsw = mix(0.4, 1.0, ws);
                s.roll = max(s.roll, wsw * rl * clamp(1.0 + z0 / 0.5, 0.0, 1.0));
                s.foam = max(s.foam, wsw * f * clamp(1.0 + z0 / 0.5, 0.0, 1.0));
            }
            // sand the backwash has just left: soaked, with a film draining away over ~4 s
            if (v > 0.3 && z0 >= ze && z0 < Rv) {
                float vx = 0.3 + 0.7 * sqrt(clamp(1.0 - z0 / max(Rv, 1e-3), 0.0, 1.0));   // when the edge went down past z0
                s.film = max(s.film, clamp(1.0 - (v - vx) * kSuSwash / 4.0, 0.0, 1.0));
            }
        }
    }
    s.eta *= kd; s.foam *= kd; s.roll *= kd; s.crest *= kd; s.face *= kd;
    return s;
}


#endif
