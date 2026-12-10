// terrain_rm_noise_road.glsl - part of terrain_raymarch.frag (included there, in place; not a standalone shader).
// Noise, plateau weight, road distance
// The castle road's paving: metres per repeat of its texture. The scan (old cobbles) covers
// about 2.7 m - 1.6 x the ground materials' repeat, so a stone is 13 - 16 cm across, not 9.
#define RM_ROAD_TILE (max(scene.spom_params.z, 0.25) * 1.6)

#include "road_field.glsl"      // noise, the highway's field and junctions, the asphalt's surface (shared with cube.frag: a mesh's asphalt)
// The castle road's hand-laid look: the paving's rows wander and bulge - two scales of domain warp
// added to its uv (in repeats of the scan) at world point `wq`. EVERY reader of the paving scan
// adds it - the colour and normal (terrain_rm_main_ground.glsl) and the stones marched as relief
// round the eye (terrain_rm_heightfield.glsl) - or the raised stones and the drawn ones part
// (2026-12-01: the march left it out; the stones stood up to 40 cm off their colours).
vec2 rm_road_warp(vec2 wq) {
    return vec2(noise2(wq * 0.31) - 0.5, noise2(wq * 0.31 + 17.7) - 0.5) * 0.24 +
           vec2(noise2(wq * 1.13 + 5.3) - 0.5, noise2(wq * 1.13 + 41.1) - 0.5) * 0.08;
}
// noised() for octave `oct` of the flat FBM: at home as it is; from another chart with that
// octave's lattice cell and position added (cells wrapped to +-2^22: exact in a float, and
// the same cell for a place from whichever chart it is seen).
vec3 rm_noised_i(vec2 p, int oct) {
    if (scene.ring_info.x < 0.5) return noised(p);
    vec4 lc = scene.ring_cell[min(oct, 23)];
    p += lc.xy;
    vec2 i = floor(p) + lc.zw;
    i -= 8388608.0 * floor(i / 8388608.0 + 0.5);
    vec2 f = fract(p);
    vec2 u  = f * f * (3.0 - 2.0 * f);
    vec2 du = 6.0 * f * (1.0 - f);
    float a = hash21(i + vec2(0.0, 0.0));
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    float value = a + (b - a) * u.x + (c - a) * u.y + (a - b - c + d) * u.x * u.y;
    vec2  deriv = du * (vec2(b - a, c - a) + (a - b - c + d) * u.yx);
    return vec3(value, deriv);
}

// rm_noised_i with the second derivatives as well (hxx, hyy, hxy): what the landscape's slope
// needs to be worked out in the same pass as its height (terrainB_slope).
vec3 rm_noised_h(vec2 p, int oct, out vec3 hess) {
    vec2 i;
    if (scene.ring_info.x < 0.5) i = floor(p);
    else {
        vec4 lc = scene.ring_cell[min(oct, 23)];
        p += lc.xy;
        i = floor(p) + lc.zw;
        i -= 8388608.0 * floor(i / 8388608.0 + 0.5);
    }
    vec2 f = fract(p);
    vec2 u   = f * f * (3.0 - 2.0 * f);
    vec2 du  = 6.0 * f * (1.0 - f);
    vec2 ddu = 6.0 - 12.0 * f;
    float a = hash21(i + vec2(0.0, 0.0));
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    float k = a - b - c + d;
    vec2 lin = vec2(b - a, c - a) + k * u.yx;
    hess = vec3(ddu * lin, du.x * du.y * k);
    return vec3(a + (b - a) * u.x + (c - a) * u.y + k * u.x * u.y, du * lin);
}

// Per-octave ~37° rotation breaks axis-aligned banding. Unit
// determinant = pure rotation, no scaling.
const mat2 m2 = mat2(0.8, -0.6, 0.6, 0.8);

const float TERRAIN_SCALE  = 0.003;
const float TERRAIN_HEIGHT = 120.0;

// The shape of the world: shaders/world_map.glsl (shared with the planet's far field in
// compose.frag). Every height the landscape formula makes passes through it.
#define WM_NOISE(p) noise2(p)
#define WM_CELL(i) scene.globe_cell[i].xyz
#define WM_FRAC(i) scene.globe_frac[i].xyz
#include "world_map.glsl"
#include "water_course.glsl"     // the stream: water above the sea, its channel (wc_stream_carve in rm_world_h)
#ifndef RM_WATER_LEVEL
#define RM_WATER_LEVEL scene.water_params.y
#endif
// The globe (world_map.glsl, engine/globe.h). World positions here are the engine's chart
// coordinates: in home's chart they are home coordinates and everything is as it always was;
// in a far chart (another part of the planet) the world is made from the point on the sphere.
bool rm_far_chart() { return scene.globe_info.x > 0.5; }
// Home's flat landscape formula from a chart that is not home's (engine/globe.h Ring): the
// formula is a function of home coordinates, which are large out there - so they are never
// formed for its FBM. The FBM runs on the offset from the chart's anchor (small) and takes
// the anchor's share per octave as a lattice cell and a position in it (scene.ring_cell).
bool rm_ring() { return scene.ring_info.x > 0.5; }
vec2 rm_ring_l(vec2 wp) { vec2 l = wp - scene.ring_info.yz; return vec2(dot(scene.ring_j.xy, l), dot(scene.ring_j.zw, l)); }
// Home coordinates of a chart point (for the formula's slow parts: continents, ranges, woods).
vec2 rm_ring_hp(vec2 wp) { return scene.ring_h0.xy + rm_ring_l(wp); }
// Where the flat FBM starts for the point wp: home's scaled coordinates at home, the scaled
// offset from the anchor elsewhere.
vec2 rm_flat_p0(vec2 wp) { return (rm_far_chart() ? rm_ring_l(wp) : wp) * 0.003; }
// Whether the flat FBM is worked out here at all (home, or a chart within its reach).
bool rm_flat_on() { return !rm_far_chart() || rm_ring(); }
// Profiling: VIBE_RM_SKIP=<mask> leaves a section of this shader out at run time (a real
// branch on a uniform, so the compiler cannot fold the rest away - cutting the shader short
// with an early return measures nothing: what no longer reaches the output is removed).
//   1 close-up ground textures   2 stones in the normal      4 the ground's own sun shadow
//   8 grass blade shadows       16 small plants' shadow map  32 ray-traced object shadows
// 512 screen-space normal      1024 close-range ground relief   32768 stones in the march
// 128 the relief left out of the march (before any of its work)
// 65536 object shadows only where the ground faces the sun (as before 2026-11-24)
// 131072 water flat (the shading test)
// 524288 the normal's relief from the main rills alone   1048576 one tap of the relief in the normal, not three
// 2097152 view: the cloud shadow map on the ground (white = open sky)
// 4194304 no ground material (one colour, no road or highway surface; with 1 + 2 + 512: what the light alone costs)
// 134217728 view: red where the ground's material was worked out per pixel (by reason, terrain_rm_main_light.glsl) (not read from the baked ground texture)
// 8388608 view: the running water's white (r: round rocks and piers, g: all white water, b: the fast-water term B)
// 16777216 view: the running water's carried ripple pattern (its normal's x red, z green), to measure how fast it moves
// 33554432 view: what the water mirrors (before the Fresnel); 92274688 (= 67108864 + 25165824): the running water's pattern frame (r: fract of metres down the course / 12.5, g: across / 2.2) and streak noise (b)
#ifdef VIBE_LITE
// The "first start" build of this shader (see VIBE_LITE in terrain_raymarch.frag): the sections
// in VIBE_LITE_MASK are compiled out for good.
#define RMDBG(bit) (((VIBE_LITE_MASK) & (bit)) != 0)
#else
#define RMDBG(bit) ((int(scene.globe_info.w) & (bit)) != 0)
#endif
// The hit pass's height formula in parts, to measure them (VIBE_PROF_SWEEP_ONLY=height, gfx_quality.cpp): bit 8388608
// and the part's number in bits 4 / 16 / 256. The hit pass's build only - the other builds are as they were.
#if defined(VIBE_HIT) && !defined(VIBE_LITE)
#define HSKIP(n) (RMDBG(8388608) && ((RMDBG(4) ? 1 : 0) + (RMDBG(16) ? 2 : 0) + (RMDBG(256) ? 4 : 0)) == (n))
#endif
// Distance from home for the rules that tell home's lakes from the open sea (a far chart is far).
float rm_home_dist(vec2 wp) { return rm_far_chart() ? (scene.ring_info.x > 0.5 ? length(scene.ring_h0.xy + vec2(dot(scene.ring_j.xy, wp - scene.ring_info.yz), dot(scene.ring_j.zw, wp - scene.ring_info.yz))) : 1.0e9) : length(wp); }
// A chart position's ground point, as an offset (m) from the chart origin's ground point, in
// the chart's frame (east, up, south): the chart unrolls the sphere, this rolls it back.
vec3 rm_chart_local(vec2 wp) {
    vec2 l = vec2(wp.x - scene.globe_info.y, wp.y - scene.ring_info.w);
    float d = length(l);
    if (d < 1.0) return vec3(l.x, 0.0, l.y);
    float th = d / wm_R, sh = sin(0.5 * th), k = wm_R * sin(th) / d;
    return vec3(l.x * k, -2.0 * wm_R * sh * sh, l.y * k);
}
vec3 rm_planet_G(vec2 wp) { return normalize(mat3(scene.globe_frame) * (rm_chart_local(wp) + vec3(0.0, wm_R, 0.0))); }
// The landscape FBM's value: `a` as the flat formula made it, handed over to the sphere's
// between 40 and 90 km from home (a far chart is all sphere).
float rm_shape(float a, vec2 wp, float oct_f) {
    if (rm_far_chart()) {
        if (!rm_ring()) return wm_shape3(mat3(scene.globe_frame) * rm_chart_local(wp), oct_f);
        float rd2 = length(rm_ring_hp(wp));                 // (within reach of home's flat formula: `a` is that)
        if (rd2 < wm_blend0) return a;
        return mix(a, wm_shape3(mat3(scene.globe_frame) * rm_chart_local(wp), oct_f), smoothstep(wm_blend0, wm_blend1, rd2));
    }
    float d2 = dot(wp, wp);
    if (d2 < wm_blend0 * wm_blend0) return a;
    return mix(a, wm_shape3(mat3(scene.globe_frame) * rm_chart_local(wp), oct_f), smoothstep(wm_blend0, wm_blend1, sqrt(d2)));
}
// A site's ground (engine/globe.h SiteShape; terrain.cpp site_ground - keep in step): level
// round its centre at `rise` above the water, sloping to the natural ground by `slope`.
float rm_site_ground(float h, vec2 wp) {
    if (scene.site_ground.z < 0.5) return h;
    float r = distance(wp, scene.site_ground.xy);
    if (r >= scene.site_shape.y) return h;
    return mix(h, RM_WATER_LEVEL + scene.site_shape.z, 1.0 - smoothstep(scene.site_shape.x, scene.site_shape.y, r));
}
// The ground: h the land, hr the highway's shelf on it (the field's), xh metres from the highway.
float rm_jn_ground(int r, float h, float hr, float xh, vec2 uv) {
    float u = uv.x, av = abs(uv.y), k = scene.hw_jn[4 * r + 1].y;
    float hh = mix(hr, h, smoothstep(25.0, 29.0, u) * (1.0 - smoothstep(16.0, 20.0, av)));
    float res = hh;
    float adl = av / k;
    if (u > 0.0 && adl < 30.0) {
        // (nothing of the side road inside the highway's asphalt, all of it 8 m beyond: one surface)
        float m = u > 20.0 ? 1.0 : smoothstep(5.5, 13.5, xh);
        float fall = 0.02 * min(adl, 5.5) + 0.05 * clamp(adl - 5.5, 0.0, 2.5);
        res = mix(hh, rm_jn_lane_h(r, u) - fall, (1.0 - smoothstep(8.0, 30.0, adl)) * m);
    }
    return u > 41.0 ? mix(res, hr, min((u - 41.0) / 5.0, 1.0)) : res;
}
// [hill track 2026-12-04] A CUT TRACK's cross-section (highway.h kCutK 0.33; engine/cut_track.h carve - KEEP IN STEP,
// the numbers are its): a crowned bed (4 %, 8 % over the shoulder), beyond the shoulder where the land stands higher a
// ditch (1.2 m, 35 cm) and the cut bank at 1 : 1.5 up to the land, where it lies lower the fill at 1 : 1.5 down to it;
// the cut's top and the fill's toe rounded; back to the land over 72 .. 96 % of the field's reach.
// h: the land, hr: the road's centre line height, ad: the field's distance (the road's measure), k: its width class.
float rm_cut_smin(float a, float b, float r) {
    if (r <= 1e-5) return min(a, b);
    float q = clamp(0.5 + 0.5 * (b - a) / r, 0.0, 1.0);
    return b + (a - b) * q - r * q * (1.0 - q);
}
float rm_cut_carve(float h, float hr, float ad, float k) {
    float x = ad * k, bed = 5.5 * k, verge = 8.0 * k;
    float fallv = 0.04 * min(x, bed) + 0.08 * clamp(x - bed, 0.0, verge - bed);
    if (x <= verge) return hr - fallv;
    float edge = hr - fallv;
    float xo = x - verge, c = h - edge, t = xo / 1.2;
    float ditch = t < 1.0 ? 4.0 * t * (1.0 - t) : 0.0;
    float hc = edge + max(xo - 1.2, 0.0) * (1.0 / 1.5) - 0.35 * smoothstep(0.05, 0.6, c) * ditch;
    float r = 0.35 * smoothstep(0.0, 2.0, xo);
    float g_cut = rm_cut_smin(h, hc, r);
    float g_fill = -rm_cut_smin(-h, -(edge - xo * (1.0 / 1.5)), r);
    float g = mix(g_fill, g_cut, smoothstep(-0.15, 0.15, c));
    return mix(g, h, smoothstep(0.72 * 64.0 * k, 0.96 * 64.0 * k, x));
}
// The ground with the road's shelf: level to the verge (8 m), met by the natural ground at 30 m
// (highway.cpp ground() - keep in step).
float rm_highway(float h, vec2 wp) {
    if (!rm_hw_in(wp)) return h;
    vec2 dh = rm_hw_dh(wp);
#ifdef HSKIP
    // FAR FROM EVERY ROAD (2026-12-10; the hit pass's march from the air, where this function was 1.6 of its 3.8 ms):
    // the field reads "far" over most of the land, and all that follows - the bays' and the junctions' records, 32 of
    // them walked twice, the width's look-up - was worked out to hand h back. Far, no shelf reaches (30, a bay a few
    // metres more), no cut track (63.9), not the station's ramp (60); a lane's junction lies within 55 m of the road it
    // leaves, which the field then holds - unless that road is a narrow one or a bridge's "far" lies over it:
    // hw_info.z is 2 only when the level's junctions were checked for that (highway.h far_is_plain).
    if (abs(dh.x) >= 63.9 && scene.hw_info.z > 1.5 && !HSKIP(6)) return h;
#endif
    // (a cut track - the hill track: its own cross-section, out to the field's reach; highway.cpp ground_but)
    if (abs(dh.x) < 63.9) { float wk = rm_hw_width(wp); if (abs(wk - 0.33) < 0.006) return rm_cut_carve(h, dh.y, rm_bay_ad(abs(dh.x), rm_bay_w(wp)), 0.33); }      // (its pull-out: a bus bay's rule)
    // (a bus bay: the shelf moves out with the paving, the 2 % fall runs on over the bay - highway.cpp ground_but)
    float ad = abs(dh.x);
    float bay_e = ad - rm_bay_ad(ad, rm_bay_w(wp)), adb = ad - bay_e;
    float w = 1.0 - smoothstep(8.0, 30.0, adb);
    // (the crown: 2 % from the centre line to the asphalt's edge, 5 % over the verge - highway.cpp cross_fall)
    float fall = 0.02 * min(adb, 5.5) + 0.02 * bay_e + 0.05 * clamp(adb - 5.5, 0.0, 2.5);
    float hr = w <= 0.0 ? h : mix(h, dh.y - fall, w);
    // Beside the service station (terrain.h kStationEdge; highway.cpp ground() - keep in step) the
    // shelf's 22 m of cut and fill would run through the forecourt. There the ground is the
    // terrace up to the plot's edge, and from that edge a straight ramp to the road's verge.
    // (Not where there is no road in the ground - under the bridge south of the station the
    //  distance reads "far": the ramp was then drawn toward a road 64 m off, a sunken flat
    //  with walls, while the CPU's ground had none: grass and stones hung over the hole. And
    //  the rule ends before the bridge begins (z 565..573; the span starts at 577).)
    if (wp.y > 503.0 && wp.y < 573.0 && wp.x < 1654.0 && ad > 8.0 && ad < 60.0) {
        float a = wp.x - 1642.6, b = ad - 8.0;
        float k = a <= 0.0 ? 0.0 : smoothstep(0.0, 1.0, a / (a + b));
        float hz = a <= 0.0 ? h : mix(41.825, dh.y - fall, k);
        hr = mix(hr, hz, smoothstep(503.0, 509.0, wp.y) * (1.0 - smoothstep(565.0, 573.0, wp.y)));
    }
    for (int r = 0; r < RM_JN_MAX; ++r) {
        int kd1 = rm_jn_kind(r);
        if (kd1 == 0) break;
        if (kd1 != 1) continue;           // (a mouth's ground is its model's terrace)
        vec2 uv = rm_jn_uv(r, wp);
        if (uv.x > -8.0 && uv.x < 46.0 && abs(uv.y) < 24.0) hr = rm_jn_ground(r, h, hr, abs(dh.x), uv);
    }
    return hr;
}
// Land or sea (.x, wm_continent's value) and the ranges (.y) at a chart position, as the
// height formula reads them - from the formula itself.
vec2 rm_world_vr_f(vec2 wp) {
    if (!rm_far_chart()) return vec2(wm_continent(wp * 0.001), wm_ranges(wp * 0.001));
    vec3 G = rm_planet_G(wp);
    vec2 mk = (rm_ring() ? rm_ring_hp(wp) : wm_az(G)) * 0.001;
    return vec2(wm_continent_globe(mk, G), wm_ranges_globe(mk, G));
}
// The same from the two pictures drawn round the camera (vk_engine/wm_cache.cpp: 4 m a texel
// out to 4 km, 160 m a texel out to 82 km, both made by rm_world_vr_f). Both fields change
// over hundreds of metres; the formula is 23 to 31 noise look-ups, and it was paid at every
// step of the march and three times for the normal. This shader no longer holds it.
// The four texels are summed here, not by the sampler: a filtered read moves in 1/256 steps
// of a texel, and the normal takes its slope over 2 cm.
#ifdef WM_CACHE_BAKE
vec2 rm_world_vr(vec2 wp) { return rm_world_vr_f(wp); }
#else
layout(set = 0, binding = 39) uniform sampler2D u_wm_cache;
layout(set = 0, binding = 40) uniform sampler2D u_wm_cache1;
vec2 rm_wm_tex(sampler2D s, vec4 c, vec2 wp) {
    vec2  q = clamp((wp - c.xy) * c.z, vec2(0.0), vec2(c.w - 1.001));
    ivec2 i = ivec2(q);
    vec2  f = q - vec2(i);
    vec2 a = texelFetch(s, i, 0).rg, b = texelFetch(s, i + ivec2(1, 0), 0).rg;
    vec2 d = texelFetch(s, i + ivec2(0, 1), 0).rg, e = texelFetch(s, i + ivec2(1, 1), 0).rg;
    return mix(mix(a, b, f.x), mix(d, e, f.x), f.y);
}
vec2 rm_world_vr(vec2 wp) {
    // (how many texels inside the near picture's edge; over its last 64 - 256 m - the far
    // picture is blended in, so the two meet without a step)
    vec2  q = (wp - scene.wm_cache.xy) * scene.wm_cache.z;
    float edge = min(min(q.x, q.y), scene.wm_cache.w - 1.0 - max(q.x, q.y));
    if (edge > 65.0) return rm_wm_tex(u_wm_cache, scene.wm_cache, wp);
    vec2 far = rm_wm_tex(u_wm_cache1, scene.wm_cache1, wp);
    if (edge <= 1.0) return far;
    return mix(far, rm_wm_tex(u_wm_cache, scene.wm_cache, wp), (edge - 1.0) / 64.0);
}
#endif
// (wm_height and wm_height_globe of world_map.glsl, with the two slow fields from rm_world_vr)
float rm_world_h(float a, vec2 wp) {
    if (!rm_far_chart()) {
        float h = a * 120.0;
        float w = smoothstep(1450.0, 1900.0, length(wp));     // (as wm_height_land: home's own formula within)
        if (w > 0.0) { vec2 vr = rm_world_vr(wp); h = wm_height_core(h, a, w, vr.y, vr.x, RM_WATER_LEVEL); }
#ifdef HSKIP
        // (1 the ground shapes, 2 the river, 3 the streams, 4 the roads, 5 all four: left out - never by an early return;
        //  6: the roads worked out in full far from them, as before 2026-12-10)
        if (!(HSKIP(1) || HSKIP(5))) h = wm_stamps(h, wp);
        if (!(HSKIP(2) || HSKIP(5))) h = wm_river(h, wp, RM_WATER_LEVEL);
        if (!(HSKIP(3) || HSKIP(5))) h = wc_stream_carve(h, wp);
        if (!(HSKIP(4) || HSKIP(5))) h = rm_highway(h, wp);
        return h;
#else
        return rm_highway(wc_stream_carve(wm_river(wm_stamps(h, wp), wp, RM_WATER_LEVEL), wp), wp);      // (CPU: terrain.cpp world_ground_height_impl, rm_terrain; the airfield: world_map.glsl wm_airfield)
#endif
    }
    vec2 vr = rm_world_vr(wp);
    float hg = wm_height_core(a * 120.0, a, 1.0, vr.y, vr.x, RM_WATER_LEVEL);
    hg = wm_stamps_l(hg, wm_gs_chart(wp));       // (the level's ground shapes in ANY chart that is not home's, 2026-12-10: the windows are round the camera, the chart point goes to their own small coordinates - world_map.glsl wm_gs_chart; until then only within the ring round home, through home coordinates in a float. Home's branch above is untouched.)
    return rm_site_ground(rm_highway(hg, wp), wp);
}
float rm_continent(vec2 wp) { return rm_world_vr(wp).x; }
float rm_forest(vec2 wp, float h, float ny, float wl) {
    bool far = rm_far_chart();
    if (far && scene.site_ground.z > 0.5 && distance(wp, scene.site_ground.xy) < scene.site_shape.w) return 0.0;   // (a site's own ground: no woods)
    vec2 hpf = (far && rm_ring()) ? rm_ring_hp(wp) : wp;
    // (the level's places take their woods away: asked with the point in the ground shapes' own coordinates - home's
    //  as they are, another chart's through world_map.glsl wm_gs_chart, 2026-12-10)
    vec2 lpf = far ? wm_gs_chart(wp) : hpf;
    if ((!far || rm_ring()) && dot(hpf, hpf) < wm_blend0 * wm_blend0) return wm_forest_at(hpf, lpf, h, ny, wl);
    vec3 G = rm_planet_G(wp);
    return wm_forest_globe_at((far && !rm_ring()) ? wm_az(G) : hpf, lpf, G, h, ny, wl);
}


// High-frequency FBM-eroded noise used by sampleHeightDelta to paint
// procedural detail onto user-brushed cells. Same n.x / (1 + |∇d|²)
// erosion recipe as terrainM, but with a much higher base scale (0.05
// vs 0.003) so meter-scale ridges actually appear within the brush
// footprint. Centred ≈ 0 so it adds equal positive/negative variation
// — doesn't shift the mean brushed height. Forward-declared above
// sampleHeightDelta; the body lives here so it can use the noise
// helpers + m2 declared above.
float terrainDetailNoise(vec2 worldXZ) {
    vec2 p = worldXZ * 0.05;   // 20 m base; ≤ 30 cm at 6 octaves
    float a = 0.0, b = 1.0;
    vec2 d = vec2(0.0);
    for (int i = 0; i < 6; i++) {
        vec3 n = noised(p);
        d += n.yz;
        a += b * n.x / (1.0 + dot(d, d));
        b *= 0.5;
        p = m2 * p * 2.0;
    }
    return a - 0.5;
}

// Plateau blend factor — 1 inside the gameplay plateau region, 0
// outside, smooth ramp across `kPlateauBlend` metres so the FBM
// surroundings ease into the flat castle pad. Mirrors what
// generate_heightmap() does in the rasterised path so the visible
// terrain shape matches what physics / castle assume.
const float kPlateauBlend = 20.0;  // smooth ramp from castle-flat to FBM mountains
float plateauWeight(vec2 worldXZ) {
    if (rm_far_chart()) return 0.0;                      // (home's castle site: not in another part of the planet)
    vec2 c = pc.color.xy;
    float ext = pc.color.z;
    vec2 d = abs(worldXZ - c) - vec2(ext);
    float dout = max(max(d.x, 0.0), max(d.y, 0.0));
    return 1.0 - smoothstep(0.0, kPlateauBlend, dout);
}

// Plateau ground-detail noise. The macro terrain FBM uses scales
// 0.003 → 0.096 (333 m → 10 m wavelengths) — its SMALLEST feature is
// ~10 m, so scaling it down for plateau use gives invisibly-small
// "detail" (a few cm). What the player perceives as "rocky ground"
// on the surrounding mountains is those 10 m ridges seen from far
// away; on the flat plateau they're not there at all.
//
// This separate noise fires AT FINER SCALES (2.5 m → 1.25 m
// wavelengths — safely above the ~0.8 m march-step alias floor)
// and adds visible "ground texture" to plateau cells without
// affecting anything outside. 2 octaves of plain noise (no
// derivative erosion damper — we WANT the high freqs to contribute
// fully). m2 (per-octave rotation declared further down) can't be
// forward-referenced — inlined.
float plateauGroundDetail(vec2 wp) {
    // 50/50 mix of plain noise (rolling) + soft ridge (1 - |2n-1|)
    // — gives natural rock character without the glass-flat smoothness
    // of pure FBM or the spike-needle look of multifractal-weighted
    // ridges. No squaring, no weight gating. 2 octaves at safe
    // wavelengths (2.5 m + 1.25 m).
    float a = 0.0, b = 1.0;
    vec2 p = wp * 0.4;
    for (int i = 0; i < 2; ++i) {
        float n = noised(p).x;
        float ridge  = 1.0 - abs(2.0 * n - 1.0);     // ∈ [0, 1]
        float smooth_n = n;                            // ∈ [0, 1]
        a += b * (mix(smooth_n, ridge, 0.5) - 0.5);  // re-centre on 0
        b *= 0.5;
        vec2 q = vec2( 0.8 * p.x - 0.6 * p.y,
                       0.6 * p.x + 0.8 * p.y);
        p = q * 2.0;
    }
    return a;
}

// Medium-detail FBM — used by the ray march. Derivative-erosion term
// `1/(1+dot(d,d))` suppresses high-frequency layers on steep slopes,
// producing realistic ridge/valley structure instead of fractal noise.
// Octave count is the per-frame quality knob (pc.tex_params.z, 4..9):
// last 3 of 9 contribute ~1.5 % of total amplitude so dropping them
// barely changes the shape but cuts ~30 % of the inner work.
// Close-range GEOMETRIC ground detail (real displacement of the marched
// surface, not a normal trick): erosion rills carved between raised
// ground, a finer second set, the scanned soil relief, lumps, and wind
// ripples on sand. Always >= 0 (the rendered surface must never drop
// below the baked heightmap that shadows / objects use) and faded out by
// 34 m, where it is sub-pixel anyway.
float rm_road_dist(vec2 q) {         // distance to the road centreline (1e9 outside its bounds)
    if (scene.road_info.x < 1.5) return 1e9;        // (no road in this chart)
    int rn = int(scene.road_info.x + 0.5);
    if (rn < 2 || any(lessThan(q, scene.road_bbox.xy)) || any(greaterThan(q, scene.road_bbox.zw))) return 1e9;
    float best = 1e9;
    for (int i = 0; i + 1 < rn && i < 63; ++i) {
        vec2 a = scene.road_pts[i].xz, ab = scene.road_pts[i + 1].xz - a;
        vec2 dv = q - (a + ab * clamp(dot(q - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0));
        best = min(best, dot(dv, dv));
    }
    return sqrt(best);
}
// Per-pixel cache: road distance is 1-Lipschitz, so d(q) >= d(q0) - |q - q0|.
// Callers only need the exact value below `thr`:
//  * far from the road: anything provably >= thr skips the loop;
//  * near / on the road (the eye standing on it: every near-ground march
//    step used to run all 63 segments): only the window of segments around
//    the last nearest one is tested. That is exact as long as it beats
//    the Lipschitz lower bound of every segment outside the window
//    (g_rd_out - |q - q0|); otherwise the full loop runs and re-anchors.
vec2  g_rd_q = vec2(1e9);
float g_rd_v = -1e9;
int   g_rd_i = -1;          // nearest segment at g_rd_q
float g_rd_out = 0.0;       // min distance at g_rd_q to segments outside the window
float rm_road_seg_d2(vec2 q, int i) {
    vec2 a = scene.road_pts[i].xz, ab = scene.road_pts[i + 1].xz - a;
    vec2 dv = q - (a + ab * clamp(dot(q - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0));
    return dot(dv, dv);
}
float rm_road_dist_thr(vec2 q, float thr) {
    if (scene.road_info.x < 1.5) return 1e9;        // (no road in this chart)
    float moved = length(q - g_rd_q);
    float lb = g_rd_v - moved;
    if (lb >= thr) return lb;
    int rn = int(scene.road_info.x + 0.5);
    const int kWin = 2;
    if (g_rd_i >= 0) {
        float d2 = 1e18;
        for (int i = max(g_rd_i - kWin, 0); i <= min(g_rd_i + kWin, rn - 2); ++i) d2 = min(d2, rm_road_seg_d2(q, i));
        float dl = sqrt(d2);
        if (dl <= g_rd_out - moved) return dl;        // provably the true nearest
    }
    g_rd_i = -1;
    if (rn < 2 || any(lessThan(q, scene.road_bbox.xy)) || any(greaterThan(q, scene.road_bbox.zw))) {
        // Outside the bbox: cache the distance to the box, a valid lower
        // bound for re-entry.
        vec2 ob = max(max(scene.road_bbox.xy - q, q - scene.road_bbox.zw), vec2(0.0));
        g_rd_q = q; g_rd_v = length(ob);
        return 1e9;
    }
    float best = 1e18; int bi = 0;
    for (int i = 0; i + 1 < rn && i < 63; ++i) {
        float d2 = rm_road_seg_d2(q, i);
        if (d2 < best) { best = d2; bi = i; }
    }
    float outd = 1e18;
    for (int i = 0; i + 1 < rn && i < 63; ++i)
        if (abs(i - bi) > kWin) outd = min(outd, rm_road_seg_d2(q, i));
    g_rd_q = q; g_rd_v = sqrt(best); g_rd_i = bi; g_rd_out = sqrt(outd);
    return g_rd_v;
}
float g_rm_ray_y = -1e9;   // see terrainM_lod


// Winter: where snow lies on the paving (0..1; irregular patches).
float snow_road_patch(vec2 wp) {
    float pn = noise2(wp * 0.8 + 4.0) * 0.55 + noise2(wp * 2.7 + 11.0) * 0.30 + noise2(wp * 9.0) * 0.15;
    return smoothstep(0.40, 0.56, pn);
}

