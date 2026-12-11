#version 460
#include "depth_conv.glsl"
#include "finite.glsl"

// Compose pass:
//   1. Sample HDR history (post-TAA, post-à-trous).
//   2. If this pixel had no geometry (depth ≈ 1.0), replace its color with a
//      procedural sky: gradient horizon→zenith, plus a sun halo + sharp sun
//      disc when the view ray points near the sun direction. Bloom natur-
//      ally glares the bright disc into a lens-flare-feel halo.
//   3. Spiral-tap bloom on the (possibly sky-augmented) HDR.
//   4. ACES Fitted tonemap → sRGB encode → swapchain.

layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D history_color;
layout(set = 0, binding = 1) uniform sampler2D history_depth;
// Equirectangular LDR sky panorama (sRGB sampler → linear in shader).
layout(set = 0, binding = 2) uniform sampler2D u_skybox;
// Adapted log2 scene luminance from shaders/exposure.comp.
layout(std430, set = 0, binding = 4) readonly buffer Exposure {
    float log_avg; float valid; float cur_log; float pad;
    vec4 planet;         // xy: the camera's place on the map (km), z: water level (m), w: snow on the ground 0..1 (written by the CPU every frame)
    vec4 hl0;            // the landscape's height layers (m): sand->grass start, end, grass->dirt start, end
    vec4 hl1;            // dirt->rock start, end, rock->snow start, end
    vec4 misc;           // x: top of the local cloud layer (m), y: cloud coverage, z: cloud size, w: metres the wind has carried the clouds
    vec4 misc2;          // x: base of the local cloud layer (m), y: the hour angle (radians, 0 at noon): how far the sky has turned (stars); z, w and sun_land.w: the second site's place on the planet (unit vector x, y, z; all 0 = none)
    vec4 sun_land;       // rgb: the sunlight on the landscape (scene.sun_color.rgb x intensity)
    // The globe (engine/globe.h): the frame at the camera's ground point - the planet-frame
    // directions of the view's east (x), up (y) and south (z) - and the landscape FBM's lattice
    // at that point (world_map.glsl wm_shape3).
    vec4 gf0; vec4 gf1; vec4 gf2;
    ivec4 gcell[12];
    vec4  gfrac[12];
} u_exposure;
// Mip 0 of the bloom chain (Karis-prefiltered downsample → upsample). The
// engine runs run_bloom_chain between TAA and compose; we sample it here at
// the same resolution as history_color and add it back additively. Replaces
// the per-pixel spiral_bloom that used to live in this shader.
layout(set = 0, binding = 3) uniform sampler2D u_bloom;

layout(push_constant) uniform ComposePC {
    vec4 viewport;       // x: w, y: h, z: 1/w, w: 1/h
    vec4 bloom_params;   // x: strength, y: threshold, z: radius_px, w: enabled
    vec4 sun_dir;        // xyz: normalized toward-sun
    vec4 sun_color;      // rgb + intensity in .a
    vec4 sky_color;      // rgb
    // Lens flare (Chapman-style screen-space):
    //   x: strength      (0..2, multiplier on the additive contribution)
    //   y: threshold     (HDR luminance below which a pixel doesn't seed flare)
    //   z: ghost dispersal (0..1, spacing between ghosts along the light axis)
    //   w: halo width    (0..0.5, distance from center of the halo ring)
    vec4 flare_params;
    // x: ghost count (int packed in float), y: chromatic aberration strength,
    // z: enabled (>0.5), w: spare
    vec4 flare_params2;
    // Screen-space sun position (xy: uv if z > 0; z: visibility 0/1 — 0 means
    // sun is behind the camera; w: spare). Used to gate lens flare so only
    // the sun seeds it — emissive lanterns and any other bright pixel won't.
    vec4 sun_screen;
    // Post-TAA unsharp mask. x: strength (0=off, ~0.5 typical, >1 punchy);
    // y..w: spare. The compose pass runs a 5-tap (center + 4 cardinal)
    // unsharp filter on history_color to recover detail that taa.frag's
    // 5x5 cross-bilateral à-trous blurred away. Cheap (5 extra texelFetches).
    vec4 sharpen_params;
    // Brush size indicator. xy = brush world XZ, z = radius (m),
    // w = enabled (>0.5 draws the ring). compose reconstructs the
    // pixel's world XZ from depth + inv_view_proj and tints near the
    // ring band so the radius shows on whatever surface the brush hit.
    vec4 brush_indicator;
    mat4 inv_view_proj;  // for view-ray reconstruction
    vec4 atmo;           // x sky_mode (1 = physical), y intensity, z camera radius (km), w AP max km
    vec4 tone;           // x tonemap mode: 0 ACES fitted, 1 AgX, 2 Khronos PBR Neutral
} pc;

#include "atmosphere.glsl"
// Physical atmosphere (atmosphere.comp, GENERAL layout).
layout(set = 0, binding = 5) uniform sampler2D u_atmo_trans;
layout(set = 0, binding = 6) uniform sampler2D u_atmo_sky;
layout(set = 0, binding = 7) uniform sampler3D u_atmo_ap;
// Volumetric cloud layer (clouds.comp, premultiplied: rgb in-scatter, a = coverage).
layout(set = 0, binding = 8) uniform sampler2D u_clouds;
// Froxel volumetric fog, integrated (rgb in-scatter, a transmittance).
layout(set = 0, binding = 9) uniform sampler3D u_fog;
// Post-processing parameters + the metered exposure (vk_engine/post_fx.cpp, shaders/post_fx.glsl).
#include "post_fx.glsl"
layout(std430, set = 0, binding = 10) readonly buffer PostFxB { PostFxData d; } pfx;
// Local tone mapping: the guided fit (a, b) of the fused luma against the luma, low resolution (ltm_guide.comp).
layout(set = 0, binding = 11) uniform sampler2D u_ltm;
#include "tonemap.glsl"
// Camera weather, heat and the moon (vk_engine/lens_fx.cpp, shaders/lens_fx.comp): the water
// on the lens (r thickness), the heat-shimmer offsets (uv), and their block.
layout(set = 0, binding = 12) uniform sampler2D u_lens;
layout(set = 0, binding = 13) uniform sampler2D u_shimmer;
layout(std430, set = 0, binding = 14) readonly buffer LensFx {
    vec4 moon_dir;     // xyz toward the moon, w radiance scale (0 = not drawn)
    vec4 sun_true;     // xyz toward the real sun, w 1 = pc.sun_dir is not the sun (no sun disc there)
    vec4 moon_misc;    // x angular radius (rad), y earthshine share
    vec4 lens;         // x rain on the lens shown, y shimmer drawn, z time (s), w frame
    vec4 rain;
    vec4 cam;
    mat4 inv_vp;
    vec4 sh_info;
    vec4 src[32];
} lfx;

vec3 atmo_sun_illum() {
    // x pi: the engine folds 1/pi into its sun intensity (diffuse =
    // albedo * E * N.L), Hillaire LUTs are per unit PHYSICAL illuminance.
    return pc.sun_color.rgb * pc.sun_color.a * pc.atmo.y * 3.14159265;
}
// How much of the aerial-perspective volume an object gets on top of the ground haze it already has
// (ground_haze.glsl): none near the ground - one haze there - all of it from 4 km up, where the
// ground haze has thinned to the clear air and the volume is the real atmosphere (aerial_scale eases
// to 1 over the same heights: atmosphere.cpp).
float aerial_obj_w() { return smoothstep(0.3, 4.0, pc.atmo.z - 6360.0); }
// Sky radiance from the sky-view LUT + a transmittance-tinted sun disc.
// ---- The planet, seen from high up -----------------------------------
// Below about a kilometre nothing here is used (the sky is exactly what it
// was). Above it, a view ray that leaves the local landscape and meets the
// planet's sphere is shaded as the planet's surface: land, sea, snow and
// cloudless day / night, under the same physical atmosphere (the sky-view
// LUT already holds the light scattered in on the way down; the
// transmittance LUT gives how much of the surface comes through).
// This is the far field only - the landscape you walk on is still the
// 2 km tile; see docs/ARCHITECTURE.md "Leaving the planet".
float pl_hash(vec3 p) { p = fract(p * 0.3183099 + 0.1); p *= 17.0; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float pl_noise(vec3 x) {
    vec3 i = floor(x), f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(pl_hash(i), pl_hash(i + vec3(1, 0, 0)), f.x), mix(pl_hash(i + vec3(0, 1, 0)), pl_hash(i + vec3(1, 1, 0)), f.x), f.y),
               mix(mix(pl_hash(i + vec3(0, 0, 1)), pl_hash(i + vec3(1, 0, 1)), f.x), mix(pl_hash(i + vec3(0, 1, 1)), pl_hash(i + vec3(1, 1, 1)), f.x), f.y), f.z);
}
float pl_fbm(vec3 p) {
    float a = 0.5, s = 0.0;
    for (int i = 0; i < 6; ++i) { s += a * pl_noise(p); p = p * 2.03 + 11.7; a *= 0.5; }
    return s;
}
// The landscape's own height formula (terrain_rm_heightfield.glsl terrainM,
// without the castle plateau and the editor's sculpting), with as many
// octaves as the view from up here resolves. This is what makes the ground
// seen from an aircraft the same country as the one walked on: the same
// mountains, the same lakes.
float pl_h21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 19.19);
    return fract((p3.x + p3.y) * p3.z);
}
vec3 pl_noised(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f), du = 6.0 * f * (1.0 - f);
    float a = pl_h21(i), b = pl_h21(i + vec2(1.0, 0.0)), c = pl_h21(i + vec2(0.0, 1.0)), d = pl_h21(i + vec2(1.0, 1.0));
    return vec3(a + (b - a) * u.x + (c - a) * u.y + (a - b - c + d) * u.x * u.y,
                du * (vec2(b - a, c - a) + (a - b - c + d) * u.yx));
}
// The shape of the world: shaders/world_map.glsl, the same text the raymarched landscape uses.
#define WM_NOISE(p) pl_noised(p).x
#define WM_CELL(i) u_exposure.gcell[i].xyz
#define WM_FRAC(i) u_exposure.gfrac[i].xyz
#define WM_NO_LEVEL_GROUND      // (no scene constants here: the planet from space shows the formula's ground)
#include "world_map.glsl"
float g_pl_dd = 0.0;      // (the FBM's slope term, for the octaves left out)
float pl_shape2(vec2 wp, float octf) {
    vec2 p = wp * 0.003;
    float a = 0.0, b = 1.0;
    vec2 d = vec2(0.0);
    for (int i = 0; i < 6; ++i) {
        float w = clamp(octf - float(i), 0.0, 1.0);
        if (w <= 0.0) break;
        vec3 n = pl_noised(p);
        d += n.yz * w;
        a += w * b * n.x / (1.0 + dot(d, d));
        b *= 0.5;
        p = mat2(0.8, -0.6, 0.6, 0.8) * p * 2.0;
    }
    // The octaves too fine to see from here still lift the ground: add what
    // they add on average, or the height layers (snow line, lakes) would
    // shift with distance.
    float rest = 0.0, bb = 1.0;
    for (int i = 0; i < 6; ++i) { rest += bb * (1.0 - clamp(octf - float(i), 0.0, 1.0)); bb *= 0.5; }
    a += rest * 0.42 / (1.0 + dot(d, d));
    return a;
}
// Ground height at a point of the planet: `hp` its home coordinates (m), `Nf` the point (unit,
// planet frame), `D` its offset (m, planet frame) from the camera's ground point.
float pl_terrain(vec2 hp, vec3 Nf, vec3 D, float octf) {
    float dh = length(hp);
    float wT = smoothstep(wm_blend0, wm_blend1, dh);
    float a = wT < 1.0 ? pl_shape2(hp, octf) : 0.0;
    if (wT > 0.0) {
        float a3 = wm_shape3(D, min(octf, 6.0));
        float rest = 0.0, bb = 1.0;
        for (int i = 0; i < 6; ++i) { rest += bb * (1.0 - clamp(octf - float(i), 0.0, 1.0)); bb *= 0.5; }
        a3 += rest * 0.42 * 0.6;
        a = mix(a, a3, wT);
    }
    return dh < 100000.0 ? wm_height(a, hp, u_exposure.planet.z) : wm_height_globe(a, hp, Nf, u_exposure.planet.z);
}
vec4 atmo_aerial(vec2 uv, float d_km);
// ---- One weather map for every view of the clouds ---------------------
// The volumetric clouds (clouds.comp) grow where a 2D weather field says
// so. This is that same field (same hash, same cells, same wind drift), so
// the clouds painted on the land from high up and on the planet from space
// stand where the real ones are found on the way down.
float wm_hash(vec2 i) {
    uvec3 q = uvec3(ivec3(vec3(i, 7.0))) * uvec3(1597334673u, 3812015801u, 2798796415u);
    q = (q.x ^ q.y ^ q.z) * uvec3(1597334673u, 3812015801u, 2798796415u);
    return float(q.x) * (1.0 / 4294967295.0);
}
float wm_value(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(wm_hash(i), wm_hash(i + vec2(1, 0)), f.x), mix(wm_hash(i + vec2(0, 1)), wm_hash(i + vec2(1, 1)), f.x), f.y);
}
// How much cloud there is over world point `wxz` (m), 0..1, seen from above; `foot`: metres under a pixel.
float weather_cloud(vec2 wxz, float foot) {
    float size = max(u_exposure.misc.z, 0.2), cov = clamp(u_exposure.misc.y, 0.0, 1.0);
    vec2 wp = (wxz + vec2(1.0, 0.35) * u_exposure.misc.w) / (6500.0 * size);
    float wn = wm_value(wp) * 0.7 + wm_value(wp * 2.17 + 13.0) * 0.3;
    float map_cov = smoothstep(0.2, 0.8, clamp(smoothstep(0.2, 0.8, wn) + (cov - 0.5) * 1.5, 0.0, 1.0));
    if (map_cov <= 0.01) return 0.0;
    // The cloud shapes inside a weather cell (the volumetric ones come from a 3D noise): broken into
    // clumps while the view resolves them, their average beyond.
    float lump = wm_value(wp * 6.3 + 3.1) * 0.6 + wm_value(wp * 14.7 + 9.0) * 0.4;
    float res = 1.0 - smoothstep(0.15, 0.6, foot / (6500.0 * size / 6.3));
    float shape = mix(0.55, smoothstep(0.62 - 0.45 * map_cov, 0.80 - 0.30 * map_cov, lump), res);
    float deck = smoothstep(0.68, 0.92, cov);                 // bad weather: a closed sheet
    return clamp(max(map_cov * shape, deck * (0.70 + 0.28 * mix(0.5, lump, res))), 0.0, 1.0);   // (a deck has thicker and thinner parts)
}
// 0 while the volumetric clouds are what is drawn, 1 once they have faded (atmosphere.cpp: 4 - 14 km above their top).
float weather_paint_w() {
    float alt_m = (pc.atmo.z - 6360.0) * 1000.0;
    return smoothstep(u_exposure.misc.x + 4000.0, u_exposure.misc.x + 14000.0, alt_m);
}

// Returns the planet's contribution in rgb and how much it replaces the sky's below-horizon colour in a.
vec4 planet_surface(vec3 dir, vec3 sun) {
    const float Rg = 6360.0;                                   // km
    float r = pc.atmo.z;                                       // camera distance from the planet centre (km)
    float alt = r - Rg;
    float k = smoothstep(0.10, 0.22, alt);
    if (k <= 0.0 || dir.y >= 0.0) return vec4(0.0);
    // Ray from (0, r, 0) against the sphere.
    float b = r * dir.y;
    float disc = b * b - (r - Rg) * (r + Rg);                 // (not r*r - Rg*Rg: that loses the altitude in rounding low down)
    if (disc < 0.0) return vec4(0.0);
    float t = -b - sqrt(disc);
    if (t <= 0.0) return vec4(0.0);
    vec3 P = vec3(0.0, r, 0.0) + dir * t;                      // on the sphere, km, in the camera's frame (up = y)
    vec3 N = P / Rg;
    // The same point in the planet's own frame: the camera has travelled
    // over the map, which is that far round the sphere. Home (the map's
    // origin) is the planet's top; `m` is the place on the flat map (km).
    // (the frame at the camera's ground point, from the engine: the planet is a real sphere and
    // the camera may be anywhere on it)
    mat3 gF = mat3(u_exposure.gf0.xyz, u_exposure.gf1.xyz, u_exposure.gf2.xyz);
    vec3 Nf = normalize(gF * N);
    float sth = length(Nf.xz);
    float th = (Nf.y > 0.0) ? asin(min(sth, 1.0)) : 3.14159265 - asin(min(sth, 1.0));
    vec2 m = Rg * Nf.xz * (sth > 1e-5 ? th / sth : 1.0);
    vec3 Pf = Nf * Rg;
    // The map: continents from noise on the sphere; the place we stand on is land.
    vec3 q = Nf * 3.2 + vec3(1.7, 0.0, 4.1);
    float cont = pl_fbm(q) * 0.62 + pl_fbm(Nf * 15.0 + 2.0) * 0.28 + pl_fbm(Nf * 70.0) * 0.10;
    float home = exp(-dot(m, m) / (900.0 * 900.0));              // the place we stand on is land (not a peak: its height stays the map's)
    float wm_v = wm_continent_globe(m, Nf);                      // the world map: > 0 land, < 0 sea
    float land = smoothstep(-0.012, 0.012, wm_v) * 1.0;         // (`cont` below only shapes the land's look)
    land = mix(1.0, land, smoothstep(1.45, 1.9, length(m)));     // (home itself is the landscape, lakes and all)
    float high = wm_ranges_globe(m, Nf) * smoothstep(2.6, 6.0, length(m));    // the world map's high ranges (home's own mountains: the landscape)
    float lat = abs(Nf.z);                                     // a pole along z: ice caps
    float detail = pl_fbm(Nf * 60.0);
    vec3 forest = mix(vec3(0.045, 0.085, 0.030), vec3(0.090, 0.110, 0.045), detail);
    vec3 dry    = vec3(0.21, 0.17, 0.10);
    vec3 rock   = vec3(0.16, 0.15, 0.14);
    // Country-sized and field-sized variation (visible from an aircraft's height).
    float region = pl_fbm(Pf * 0.045 + 3.0), field = pl_fbm(Pf * 0.55 + 9.0);
    forest *= 0.70 + 0.75 * field;
    vec3 col = mix(forest, dry * (0.75 + 0.5 * field), smoothstep(0.42, 0.70, 0.5 * pl_noise(Nf * 9.0 + 3.0) + 0.5 * region) * (1.0 - high));
    col = mix(col, rock, high * 0.8);
    float snow = max(high * high * 0.55 * smoothstep(0.40, 0.80, detail + 0.3 * high), smoothstep(0.80, 0.90, lat + 0.08 * detail));   // on the ranges; and the polar caps
    col = mix(col, vec3(0.80, 0.83, 0.88), snow);
    vec3 sea = mix(vec3(0.010, 0.035, 0.075), vec3(0.030, 0.105, 0.120), smoothstep(-0.07, 0.0, wm_v));   // deep; shallows along the coast
    // The middle distance: the country around home, from the landscape's own
    // heights (out to some 50 km, and only while the view resolves them).
    vec3 nl = N;                                               // the ground's normal for the sunlight
    float md = length(m);
    float foot = t * 1.2 / max(dot(N, -dir), 0.08);            // metres of ground under one pixel
    float octf = clamp(log2(333.0 / max(2.0 * foot, 1e-3)) + 1.0, 0.0, 6.0);
    // (the home country reaches far: from the heights where its edge would be in view the
    // raymarched landscape must not end in a different-looking planet)
    float w_home = 1.0 - smoothstep(350.0, 900.0, md);
    // (anywhere on the planet: the land's own heights wherever the view resolves them)
    float w_mid = smoothstep(0.3, 2.0, octf);
    vec3 tXc = vec3(1.0, 0.0, 0.0), tZc = vec3(0.0, 0.0, 1.0);    // the map's east and south at the point, in the view's frame
    if (w_mid > 0.0) {
        vec2 wp = m * 1000.0;
        float e = max(foot, 3.0);
        vec3 tXp = abs(Nf.x) < 0.95 ? normalize(vec3(1.0, 0.0, 0.0) - Nf * Nf.x) : normalize(vec3(0.0, 0.0, 1.0) - Nf * Nf.z);
        vec3 tZp = cross(tXp, Nf);
        tXc = tXp * gF; tZc = tZp * gF;
        vec3 Dp = gF * ((P - vec3(0.0, Rg, 0.0)) * 1000.0);
        float h0 = pl_terrain(wp, Nf, Dp, octf);
        float hx = pl_terrain(wp + vec2(e, 0.0), Nf, Dp + tXp * e, octf), hz = pl_terrain(wp + vec2(0.0, e), Nf, Dp + tZp * e, octf);
        vec3 tn = normalize(vec3(h0 - hx, e, h0 - hz));
        // Away from home the country varies by region: lowlands (greener, more water) and highlands (more snow).
        // (Nothing within 120 km of home: that is where the raymarched landscape is seen and cross-fades into this -
        // with other heights here the two did not line up, and hollows and snow hopped as the fade band moved.)
        float wl = u_exposure.planet.z, gsnow = u_exposure.planet.w;
        float patchn = pl_noise(vec3(wp * 0.004, 1.3)), fine = pl_noise(vec3(wp * 0.05, 4.1));
        // The landscape's own height layers: sand, grass (wooded), dirt, rock, snow.
        vec4 ha = u_exposure.hl0, hb = u_exposure.hl1;
        float hn = h0 + (fine - 0.5) * 5.0;                                                 // ragged borders
        vec3 g = mix(vec3(0.030, 0.055, 0.026), vec3(0.070, 0.092, 0.040), patchn) * (0.75 + 0.5 * fine);
        vec3 rockc = vec3(0.17, 0.16, 0.145) * (0.8 + 0.4 * fine);
        vec3 mc = mix(vec3(0.30, 0.26, 0.18), g, smoothstep(ha.x, ha.y, hn));
        mc = mix(mc, mix(g, vec3(0.16, 0.125, 0.085), 0.30), smoothstep(ha.z, ha.w, hn));    // (the dirt band is wooded too)
        mc = mix(mc, rockc, max(smoothstep(hb.x, hb.y, hn), smoothstep(0.16, 0.40, 1.0 - tn.y)));
        mc = mix(mc, vec3(0.80, 0.83, 0.88), smoothstep(hb.z, hb.w, hn) * smoothstep(0.45, 0.75, tn.y));
        mc = mix(vec3(0.30, 0.26, 0.18), mc, smoothstep(wl + 0.4, wl + 2.5, h0));          // the sand at the water's edge
        mc = mix(mc, vec3(0.80, 0.83, 0.88), gsnow * smoothstep(0.55, 0.85, tn.y));         // snow lying on it
        float wet = 1.0 - smoothstep(wl - 0.3, wl + 0.3, h0);
        vec3 lake = mix(vec3(0.012, 0.045, 0.060), vec3(0.62, 0.70, 0.76), smoothstep(0.5, 0.9, gsnow));   // frozen in winter
        mc = mix(mc, lake, wet);
        col = mix(col, mc, w_mid);
        sea = mix(sea, lake, w_mid);
        land = mix(land, 1.0 - wet * (1.0 - smoothstep(0.5, 0.9, gsnow)), w_mid);
        nl = normalize(N + (tXc * tn.x + tZc * tn.z) * (w_mid * (1.0 - wet)));
    }
    // Where the view no longer resolves those heights (shallow, far): the same country's average look, not the generic map.
    {
        float w_avg = w_home * (1.0 - smoothstep(0.3, 2.0, octf));
        // how much of it lies above the snow line: most of home, little of the low country beyond
        float snow_share = mix(smoothstep(160.0, 40.0, u_exposure.hl1.z) * mix(1.0, 0.18, smoothstep(1.5, 4.0, md)), 1.0, u_exposure.planet.w);
        // (the land's own colours from above, with the share of snow it has - not a flat grey: from
        // orbit the home country stood out as a pale block against the rest of the continent)
        vec3 avg = mix(col, vec3(0.80, 0.83, 0.88), snow_share * 0.92);
        col = mix(col, avg, w_avg);               // (the land's colour; where there is sea is the sea map's to say)
    }
    col = mix(sea, col, land);
    // The sites (engine/globe.h Site), so that they can be told from high up and from orbit.
    // Seawatch is an island the map above does not have - the landscape formula raises it only
    // near by (terrain.cpp site_ground): drawn here as it looks from the air, a meadow top, a
    // ring of woods on its slopes, a beach. And both sites show their lanterns at night.
    float site_glow = 0.0;
    {
        float lamp_km = max(0.35, 0.003 * foot);                 // (never under about three pixels wide)
        vec3 sg = vec3(u_exposure.misc2.z, u_exposure.misc2.w, u_exposure.sun_land.w);
        if (dot(sg, sg) > 0.5) {
            float dk = Rg * length(Nf - sg);                     // km from its centre
            if (dk < 6.0) {
                vec3 isle = mix(vec3(0.085, 0.135, 0.045), vec3(0.040, 0.075, 0.028), smoothstep(0.30, 0.36, dk));
                isle = mix(isle, vec3(0.30, 0.26, 0.18), smoothstep(1.12, 1.22, dk));
                col = mix(col, isle, 1.0 - smoothstep(1.24, 1.32, dk));
                col = mix(col, vec3(0.030, 0.105, 0.120), (1.0 - smoothstep(1.32, 1.9, dk)) * smoothstep(1.24, 1.32, dk) * 0.7);   // the shallows round it
                site_glow = exp(-dk * dk / (lamp_km * lamp_km));
            }
        }
        site_glow = max(site_glow, exp(-dot(m, m) / (lamp_km * lamp_km)));       // home: the castle and its road
    }
    // Weather systems: broad swirls of cloud over it.
    float cl = smoothstep(0.56, 0.76, pl_fbm(Nf * 7.0 + vec3(0.0, 0.0, 0.31 * pl_fbm(Nf * 3.0))) * 0.65 + pl_fbm(Nf * 38.0 + 5.0) * 0.35);
    // (...while the local layer is what you see: from 25 km up, where the raymarched land and its
    // clouds hand over to this far field, the painted weather lies over home as well)
    cl *= 1.0 - 0.9 * exp(-dot(m, m) / (350.0 * 350.0));
    {
        // Over the home country: the same clouds as the ones found on the way down (where the
        // ray passes the layer, about half its top's height above the ground).
        float lay_km = 0.0005 * u_exposure.misc.x;
        vec2 mc_km = m - dir.xz * (lay_km / max(dot(N, -dir), 0.08));
        float home_cl = weather_cloud(mc_km * 1000.0, foot) * weather_paint_w();
        cl = max(cl, home_cl * (1.0 - smoothstep(250.0, 700.0, md)));
    }           // fair weather over home (the local cloud layer is drawn separately)
    col = mix(col, vec3(0.86), cl * 0.8);
    nl = normalize(mix(nl, N, cl * 0.8));
    // Sunlight on the ground, through the atmosphere above that spot.
    float ndl = dot(N, sun);
    vec3 t_sun = textureLod(u_atmo_trans, trans_uv(Rg + 0.02, clamp(ndl, -0.15, 1.0)), 0.0).rgb;
    // The land is lit exactly as the raymarched landscape is (terrain_raymarch.frag), at every
    // altitude: the same sunlight (scene.sun_color), the same sky fill (scene.sky_color x 0.75 x
    // (0.5 + 0.5 up)), and the share the far ground keeps without its occlusion terms (0.74).
    // Around the planet the sun's light changes with the local sun height, RELATIVE to home
    // (that light already has home's atmosphere in it); so does the sky fill.
    vec3 t_home = textureLod(u_atmo_trans, trans_uv(Rg + 0.02, clamp(sun.y, -0.15, 1.0)), 0.0).rgb;
    vec3 t_rel = clamp(t_sun / max(t_home, vec3(2e-3)), 0.0, 1.6);
    float day_rel = clamp(smoothstep(-0.15, 0.10, ndl) / max(smoothstep(-0.15, 0.10, sun.y), 0.06), 0.0, 1.0);
    vec3 lit = col * (u_exposure.sun_land.rgb * t_rel * max(dot(nl, sun), 0.0) +
                      pc.sky_color.rgb * (0.75 * (0.5 + 0.5 * dot(nl, N)) * day_rel)) * 0.74;
    // (the sites' lanterns: lit where it is night at that spot, hidden by cloud)
    // (pc.sun_dir is the moon at night: go by how much light there is)
    lit += vec3(1.0, 0.62, 0.28) * (site_glow * (1.0 - smoothstep(0.05, 0.6, dot(atmo_sun_illum(), vec3(0.2126, 0.7152, 0.0722)))) * (1.0 - cl) * 0.9);
    // Sea glint.
    vec3 hv = normalize(sun - dir);
    lit += (1.0 - land) * (1.0 - cl) * t_sun * pow(max(dot(N, hv), 0.0), 220.0) * 0.05 * atmo_sun_illum();
    // What of it reaches the eye: T(eye -> ground) = T(ground -> space, back along the ray) / T(eye -> space, the same way).
    vec3 t_g = textureLod(u_atmo_trans, trans_uv(Rg + 0.02, max(dot(N, -dir), 0.02)), 0.0).rgb;
    vec3 t_c = textureLod(u_atmo_trans, trans_uv(r, max(-dir.y, 0.02)), 0.0).rgb;
    vec3 T = clamp(t_g / max(t_c, vec3(1e-4)), 0.0, 1.0);
    // (comes in with distance: the raymarched landscape in front of this has none of it, and the two must join)
    T = mix(vec3(1.0), T, smoothstep(60.0, 350.0, t));
    // (the light lost on the way is mostly scattered back in as the blue veil, not gone: without
    // that share the snow country was beige from orbit)
    T = mix(T, vec3(dot(T, vec3(0.2126, 0.7152, 0.0722))), 0.85);
    // The same haze the real landscape below gets (the aerial-perspective volume, to its far end).
    // (as the raymarched landscape in front of it gets it: the volume over the first 1.5 km, then the
    // slow ground haze of terrain_raymarch.frag rm_haze_dist, toward the colour of fully hazed air)
    vec2 uvh = gl_FragCoord.xy * pc.viewport.zw;
    vec4 ap = mix(vec4(0.0, 0.0, 0.0, 1.0), atmo_aerial(uvh, min(t, 1.2)), aerial_obj_w());     // (one haze near the ground: aerial_obj_w)
    // (the haze colour of terrain_raymarch.frag: grey by day, dark at night)
    // (pc.sun_dir is the moon at night: go by how much light there is)
    // (2026-11-23: the sky just over the horizon that way, as ground_haze.glsl has it now -
    //  it was a fixed grey, lighter than the sky at night)
    vec3 hazed;
    {
        vec3 hs = normalize(pc.sun_dir.xyz);
        float haz = 0.0;
        if (dot(dir.xz, dir.xz) > 1e-8 && dot(hs.xz, hs.xz) > 1e-8)
            haz = acos(clamp(dot(normalize(dir.xz), normalize(hs.xz)), -1.0, 1.0));
        haz = max(haz, 0.70);            // (as ground_haze.glsl: not the glow round the sun)
        hazed = textureLod(u_atmo_sky, skyview_uv(0.03, haz), 0.0).rgb * atmo_sun_illum();
    }
    float tm = t * 1000.0 * min(1.0, 2.5 / max(alt, 0.001));         // the part of the ray in the hazy air near the ground
    vec3 ext = exp(-((tm > 1500.0) ? 1500.0 + (tm - 1500.0) * 0.004 : tm) * vec3(0.00019, 0.000213, 0.000247));      // (ground_haze.glsl kGroundHazeClear: keep in step; clear weather - compose has not the weather's haze_k)
    ext = mix(ext, vec3(1.0), smoothstep(20.0, 80.0, alt));          // from space: the veil in atmo_sky is the air
    vec3 seen = lit * T * ap.a + ap.rgb * atmo_sun_illum();
    return vec4(seen * ext + hazed * (1.0 - ext), k);
}

// ---- The moon: a sphere lit by the sun ------------------------------
// Where it stands and where the real sun stands come from environment.cpp (lens_fx.cpp hands
// them over), so the phase is the geometry's: the sunlit half of a ball seen from here. The
// surface scatters as dust does (Lommel-Seeliger: an evenly bright full disc, a soft
// terminator), a little darker toward the limb; the dark part gets earthshine (most at new
// moon, when the earth seen from the moon is full); the maria are darker patches in the
// disc's own frame. Through the atmosphere's transmittance (redder low down); the clouds and
// the fog are laid over it by the caller as over the rest of the sky.
float moon_maria(vec2 q) {
    const vec4 m[7] = vec4[7](vec4(-0.30, 0.42, 0.28, 0.9), vec4(0.14, 0.40, 0.18, 0.8), vec4(0.30, 0.12, 0.22, 0.8),
                              vec4(0.66, 0.30, 0.12, 0.9), vec4(0.48, -0.18, 0.16, 0.7), vec4(-0.16, -0.40, 0.18, 0.6),
                              vec4(-0.58, 0.05, 0.34, 0.7));
    float s = 0.0;
    for (int i = 0; i < 7; ++i) { vec2 d = q - m[i].xy; s += m[i].w * exp(-dot(d, d) / (m[i].z * m[i].z)); }
    float n = sin(q.x * 23.0 + 1.3) * sin(q.y * 19.0 - 0.7) * 0.5 + sin(q.x * 51.0 - q.y * 37.0) * 0.25;
    return clamp(s + 0.12 * n, 0.0, 1.0);
}
vec3 atmo_moon(vec3 dir) {
    float k = lfx.moon_dir.w;
    if (k <= 0.0 || dir.y < -0.02) return vec3(0.0);
    vec3 M = normalize(lfx.moon_dir.xyz);
    float r = lfx.moon_misc.x;
    if (dot(dir, M) < cos(r * 1.15)) return vec3(0.0);
    vec3 rt = normalize(cross(M, abs(M.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    vec3 up = cross(rt, M);
    vec2 q = vec2(dot(dir, rt), dot(dir, up)) / r;
    float q2 = dot(q, q);
    float edge = 1.0 - smoothstep(0.90, 1.0, sqrt(q2));
    if (edge <= 0.0) return vec3(0.0);
    vec3 n = q.x * rt + q.y * up - sqrt(max(1.0 - q2, 0.0)) * M;      // the sphere's normal (toward us)
    vec3 S = normalize(lfx.sun_true.xyz);
    float mu0 = dot(n, S), mu = max(dot(n, -dir), 0.0);
    float lit = mu0 > 0.0 ? 2.0 * mu0 / (mu0 + mu + 1e-3) : 0.0;
    lit *= 0.78 + 0.22 * mu;                                            // (limb darkening)
    float earth = lfx.moon_misc.y * 0.5 * (1.0 + dot(S, M)) * (0.4 + 0.6 * mu);
    float alb = 1.0 - 0.42 * moon_maria(q);
    vec3 ts = textureLod(u_atmo_trans, trans_uv(pc.atmo.z, dir.y), 0.0).rgb;
    return vec3(1.0, 0.97, 0.92) * (alb * (lit + earth) * edge * k) * ts;
}

vec3 atmo_sky(vec3 dir) {
    vec3 sun = normalize(pc.sun_dir.xyz);
    float elev = asin(clamp(dir.y, -1.0, 1.0));
    vec2 dxz = dir.xz, sxz = sun.xz;
    float az = 0.0;
    if (dot(dxz, dxz) > 1e-8 && dot(sxz, sxz) > 1e-8)
        az = acos(clamp(dot(normalize(dxz), normalize(sxz)), -1.0, 1.0));
    vec3 L = textureLod(u_atmo_sky, skyview_uv(elev, az), 0.0).rgb;
    // Sun disc (0.27 deg radius, soft limb), dimmed by the atmosphere and
    // hidden below the horizon.
    float c = dot(dir, sun);
    float disc = smoothstep(0.99996, 0.999985, c);
    // (only when the light is the sun: at night pc.sun_dir is the moon or the glow under the
    //  horizon - the moon is drawn as itself below)
    if (disc > 0.0 && dir.y > -0.02 && lfx.sun_true.w < 0.5) {
        vec3 ts = textureLod(u_atmo_trans, trans_uv(pc.atmo.z, dir.y), 0.0).rgb;
        L += ts * disc * 60.0;
    }
    vec3 sky = L * atmo_sun_illum() + atmo_moon(dir);
    // From high up: the planet below (0 at ground level - nothing changes there).
    vec4 pl = planet_surface(dir, sun);
    // Above the atmosphere the sky-view LUT no longer applies (it is made for a
    // camera inside the air): space is black, the air is a thin blue shell
    // seen from outside - a veil over the day side and a glow along the limb.
    float space = smoothstep(40.0, 110.0, pc.atmo.z - 6360.0);
    // (rays that reach the ground get the same treatment from a few km up: the LUT's
    // below-horizon value is a generic lit ground under haze, which hid the surface)
    float w_hit = max(space, pl.a);
    if (space > 0.0 || pl.a > 0.0) {
        const float Rg = 6360.0;
        float r = pc.atmo.z;
        float bq = r * dir.y;
        float d_min = sqrt(max(r * r - bq * bq, 0.0));            // closest the ray comes to the centre
        vec3  air = vec3(0.20, 0.42, 1.0) * atmo_sun_illum();
        vec3  veil = vec3(0.0);
        if (pl.a > 0.0) {
            // looking at the ground: more air toward the limb
            vec3 Pn = normalize(vec3(0.0, r, 0.0) + dir * (-bq - sqrt(max(bq * bq - (r * r - Rg * Rg), 0.0))));
            float slant = 1.0 / max(dot(Pn, -dir), 0.08);
            veil = air * 0.010 * min(slant, 9.0) * smoothstep(-0.12, 0.25, dot(Pn, sun)) * (1.0 - exp(-(r - Rg) / 8.0));   // only the air below the eye
        } else if (bq < 0.0) {
            vec3 Pl = normalize(vec3(0.0, r, 0.0) - dir * bq);
            veil = air * 0.11 * exp(-max(d_min - Rg, 0.0) / 14.0) * smoothstep(-0.25, 0.2, dot(Pl, sun));
        }
        sky = mix(sky, veil, pl.a > 0.0 ? w_hit : space);
    }
    if (pl.a > 0.0) sky += pl.rgb * pl.a;
    return sky;
}

// ---- Stars ----------------------------------------------------------
// Drawn in the final (output-resolution) pass, never through the upscaler:
// a star is about one screen pixel wide whatever the resolution. Each star
// lives in a cell of an octahedral map of the upper hemisphere (three
// layers: a thousand bright ones, some fifteen thousand medium, tens of
// thousands faint - denser along the Milky Way band); its disc is a
// Gaussian of the ANGLE to the star, with the pixel's angular size as the
// radius, so it stays a crisp point and keeps its brightness when the
// resolution changes. Twinkle grows toward the horizon.
vec3 st_hash3(vec2 p) {
    return fract(sin(vec3(dot(p, vec2(127.1, 311.7)), dot(p, vec2(269.5, 183.3)), dot(p, vec2(419.2, 371.9)))) * 43758.5453);
}
vec3 st_oct_dir(vec2 e) { return normalize(vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y)); }
// px = angular size of a pixel (rad), t = clock (s), cover = cloud cover 0..1.
// `ldir`: the view direction here (for the horizon and the air's dimming); `dir`: the same
// direction in the sky's own frame (star_sky_dir) - where on the star map it points.
// The stars are fixed to the sky, not to the place the camera stands. A view direction is
// first carried into the planet's frame (the globe frame at the camera: travelling round the
// planet turns the sky overhead, and on the far side other stars are up), then turned back
// about the celestial pole by the hour angle - the sky wheels through the night with the
// clock, at the rate the sun and the moon cross it (environment.cpp).
vec3 star_sky_dir(vec3 ldir) {
    mat3 gF = mat3(u_exposure.gf0.xyz, u_exposure.gf1.xyz, u_exposure.gf2.xyz);
    vec3 pd = gF * ldir;
    const vec3 P = vec3(0.0, 0.731354, -0.681998);       // the pole: 47 deg north at home (x east, y up, z south)
    float H = u_exposure.misc2.y;
    float c = cos(H), s = sin(H);
    return normalize(pd * c + cross(P, pd) * s + P * (dot(P, pd) * (1.0 - c)));
}
vec3 star_field(vec3 ldir, vec3 dir, float px, float t, float cover) {
    // (below the REAL horizon only - see the end of this function)
    if (ldir.y < -0.01 - sqrt(max(1.0 - (6360.0 * 6360.0) / (pc.atmo.z * pc.atmo.z), 0.0))) return vec3(0.0);
    // The star map covers the upper half of the sky. Below the horizontal (seen from high up: the
    // space between it and the planet's rim) the lower half gets its own stars from the same map,
    // mirrored and re-seeded - there was a ring without stars around the planet.
    float hemi = (dir.y < 0.0) ? 1.0 : 0.0;
    vec3 dq = vec3(dir.x, abs(dir.y), dir.z);
    vec3 ad = abs(dir);
    vec2 e = dir.xz / (ad.x + ad.y + ad.z);
    const vec3 pole = vec3(0.4170, 0.5097, -0.7526);            // normal of the Milky Way plane
    float off = dot(dir, pole);
    float band = exp(-off * off * 14.0);
    vec3 sum = vec3(0.0);
    for (int L = 0; L < 3; ++L) {
        float N = (L == 0) ? 48.0 : (L == 1 ? 150.0 : 420.0);
        vec2 id = floor(e * N);
        vec3 h = st_hash3(id + float(L) * 71.0 + hemi * 133.0);
        float dens = (L == 0) ? 0.25 : (L == 1 ? 0.35 : 0.16 + 0.50 * band);
        if (h.x > dens) continue;
        vec3 h2 = st_hash3(id * 1.37 + 17.0 + float(L) * 3.0 + hemi * 57.0);
        vec3 sd = st_oct_dir((id + 0.2 + 0.6 * h.yz) / N);
        float d = length(dq - sd);
        float m = h2.x;
        float flux = (L == 0) ? mix(0.55, 3.2, m * m * m) : (L == 1 ? mix(0.10, 0.60, m * m) : mix(0.015, 0.13, m * m));
        // Thin cloud / haze swallows the faint ones first.
        flux = max(flux - cover * cover * 0.22, 0.0);
        if (flux <= 0.0) continue;
        float r = px * ((L == 0) ? 0.95 : 0.78);
        float core = exp(-d * d / (r * r));
        float glow = (L == 0) ? 0.06 * m * exp(-d / (px * 3.0)) : 0.0;
        float low = 1.0 - clamp(ldir.y * 2.5, 0.0, 1.0);
        float tw = 1.0 + (0.10 + 0.45 * low) * sin(t * (4.0 + 9.0 * h2.y) + h2.z * 40.0);
        vec3 tint = mix(vec3(1.0, 0.76, 0.58), vec3(0.68, 0.81, 1.0), h2.y);
        sum += mix(vec3(1.0), tint, 0.7) * (flux * tw * (core + glow));
    }
    // The band's unresolved glow.
    sum += vec3(0.50, 0.58, 0.78) * (band * band * 0.0035);
    // Extinction: dimmer near the horizon, but visible right down to it.
    // (measured from the real horizon: from high up it lies well below the horizontal, and with a
    // fixed cut at the horizontal there was a ring without stars around the planet)
    float y_hor = -sqrt(max(1.0 - (6360.0 * 6360.0) / (pc.atmo.z * pc.atmo.z), 0.0));
    float y_rel = ldir.y - y_hor;
    return sum * mix(0.40, 1.0, smoothstep(0.0, 0.35, y_rel)) * smoothstep(-0.01, 0.015, y_rel);
}
// Aerial perspective at world distance d_km: rgb in-scatter (unit sun),
// a = transmittance. Slices are quadratic in distance (atmosphere.comp).
vec4 atmo_aerial(vec2 uv, float d_km) {
    float s = sqrt(clamp(d_km / pc.atmo.w, 0.0, 1.0));
    float w = s * 32.0 - 1.0;
    if (w < 0.0) {
        vec4 a0 = textureLod(u_atmo_ap, vec3(uv, 0.5 / 32.0), 0.0);
        float f = clamp(s * 32.0, 0.0, 1.0);
        return vec4(a0.rgb * f, mix(1.0, a0.a, f));
    }
    return textureLod(u_atmo_ap, vec3(uv, (w + 0.5) / 32.0), 0.0);
}

// (the tone curves - AgX with its look, PBR Neutral, ACES fitted - are in tonemap.glsl)

// Exact piecewise sRGB OETF (the old pow(1/2.2) lifted near-black:
// linear 0.01 -> 0.123 instead of 0.0998, which washed out shadows).
vec3 to_srgb(vec3 x) {
    x = clamp(x, 0.0, 1.0);
    vec3 lo = x * 12.92;
    vec3 hi = 1.055 * pow(x, vec3(1.0 / 2.4)) - 0.055;
    return mix(lo, hi, step(vec3(0.0031308), x));
}
float lum(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

// Synthetic "feature buffer" for the sun. The bloom mip chain doesn't see the
// sun: bloom_chain runs before compose, and the procedural sky (which paints
// the sun's bright disc onto background pixels) only happens inside compose.
// So sampling u_bloom returns zero at the sun's location — flare ended up
// only catching emissive geometry like lanterns.
//
// Building a synthetic sun spot from sun_screen gives the algorithm exactly
// what it needs (a bright source at the sun's screen position) AND makes
// lens flare sun-only by construction: nothing else writes into this
// function's output, so lanterns / muzzle flash / sparks can never seed
// ghosts.
// Per-ghost color tint LUT. Real lenses produce an alternating warm/cool
// palette as different anti-reflective coatings reflect different
// wavelengths preferentially. The Chapman article uses a 1D texture for
// this; we just hardcode a plausible 8-entry sequence.
vec3 ghost_tint(int idx) {
    if (idx == 0) return vec3(1.00, 0.85, 0.55);  // warm orange
    if (idx == 1) return vec3(0.55, 0.80, 1.10);  // cool blue
    if (idx == 2) return vec3(1.05, 0.70, 0.80);  // pink
    if (idx == 3) return vec3(0.70, 1.05, 0.85);  // green
    if (idx == 4) return vec3(1.10, 0.95, 0.65);  // yellow
    if (idx == 5) return vec3(0.65, 0.75, 1.05);  // pale blue
    if (idx == 6) return vec3(0.95, 0.85, 1.05);  // lavender
    return vec3(1.00, 0.90, 0.75);                // soft white
}

// Soft circular ghost. Uses anisotropic-along-axis radii (bigger across
// than along the optical axis would be more accurate, but for this scene
// a circular Gaussian reads well). Per-channel offset gives chromatic
// fringes. Returns the brightness per RGB channel at this output pixel.
vec3 ghost_blob(vec2 uv, vec2 center, vec2 axis_norm,
                float radius, float aberration) {
    float inv_r2 = 1.0 / max(radius * radius, 1e-6);
    vec2 d = uv - center;
    // Squared-distance reject — most pixels are far from any ghost
    // center; their exp() is below noise (~1e-4). Skip the 3 transcendentals
    // when the green channel's normalised distance² > 8 (exp(-8) ≈ 3e-4).
    if (dot(d, d) * inv_r2 > 8.0) return vec3(0.0);
    vec2 ab = axis_norm * aberration;
    float dr2 = dot(d + ab, d + ab);
    float dg2 = dot(d,      d);
    float db2 = dot(d - ab, d - ab);
    // Vectorize the three chromatic exp() into one vec3 call — the
    // compiler emits a single SIMD exp instruction on most GPUs.
    // (2026-11-29: a Gaussian blob read as a patch of FOG on whatever it fell on - over a tree's
    //  crown the leaves looked smeared. A real ghost is the image of the aperture: a disc with
    //  a clean edge, faint inside and a little brighter toward its rim - seen as glass, not as
    //  haze.)
    vec3 t = vec3(dr2, dg2, db2) * inv_r2;
    return (1.0 - smoothstep(0.55, 1.0, t)) * (0.28 + 0.40 * t * t);
}


// Pseudo-lens-flare (John Chapman, 2017). Screen-space, no optical model:
//
//   1. Reflect uv around screen center → bright sources end up on the
//      opposite side of the image.
//   2. March along that reflected vector toward (and past) the center,
//      sampling the (luminance-thresholded) HDR history at each step. Each
//      step is a "ghost" — a faded, scaled, possibly inverted-color copy
//      of every bright source on the matching axis.
//   3. Add a halo: one extra sample at a fixed offset along the same axis,
//      gives the bright ring around the center.
//   4. Chromatic aberration on every sample, biased toward the center —
//      that's what makes flares look prismatic.
// 0..1 visibility of the sun: 1 = fully visible, 0 = fully occluded by
// geometry. Samples history_depth in a 5-tap cross around sun_screen — if
// any of the taps reads near the far plane (depth ≈ 1), at least part of the
// sun's disc is unblocked. Without this the flare keeps showing when the
// player walks behind a wall / pillar with the sun on the far side.
float sun_visibility() {
    if (pc.sun_screen.z < 0.5) return 0.0;
    vec2 c = pc.sun_screen.xy;
    if (c.x < 0.0 || c.x > 1.0 || c.y < 0.0 || c.y > 1.0) return 0.0;
    const float kFar = 0.9999999;
    // 5 taps in a small cross — covers the sun's apparent disc on screen
    // for typical FOVs. Each tap counts as "sun visible there" if its
    // depth is beyond kFar (no geometry occluding).
    float vis = 0.0;
    const float r = 0.012;
    // Clamp UVs so the cross taps near screen edges don't sample past the
    // [0,1] range and pick up CLAMP_TO_EDGE results that read as "sky"
    // (depth ≈ 1.0) → false-positive flare visibility at corners.
    vis += float(dz_std(texture(history_depth, c).r)                                            >= kFar);
    vis += float(dz_std(texture(history_depth, clamp(c + vec2( r, 0), vec2(0.0), vec2(1.0))).r) >= kFar);
    vis += float(dz_std(texture(history_depth, clamp(c + vec2(-r, 0), vec2(0.0), vec2(1.0))).r) >= kFar);
    vis += float(dz_std(texture(history_depth, clamp(c + vec2(0,  r), vec2(0.0), vec2(1.0))).r) >= kFar);
    vis += float(dz_std(texture(history_depth, clamp(c + vec2(0, -r), vec2(0.0), vec2(1.0))).r) >= kFar);
    // A cloud in front of the sun takes the glare, shafts and flare with it.
    float cl = textureLod(u_clouds, c, 0.0).a;
    return vis * 0.2 * (1.0 - 0.85 * smoothstep(0.15, 0.85, cl));  // 0/5 .. 5/5
}

// Direct-render lens flare: ghosts are placed at known positions on screen
// (along the line from the sun's mirror through the screen center) and
// each is drawn as a per-channel Gaussian blob with its own size and color
// tint. No feature-buffer sampling — eliminates the "merging-into-one-blob"
// and "tiny-dot" failure modes of the indirect approach by giving each
// ghost direct control over its on-screen radius.
vec3 lens_flare(vec2 uv) {
    if (pc.flare_params2.z < 0.5) return vec3(0.0);
    if (pc.sun_screen.z < 0.5)    return vec3(0.0);
    float vis = sun_visibility();
    if (vis <= 0.0) return vec3(0.0);

    float strength  = pc.flare_params.x;
    float dispersal = pc.flare_params.z;
    float halo_w    = pc.flare_params.w;
    int   ghost_n   = clamp(int(pc.flare_params2.x), 1, 8);
    float aberr     = pc.flare_params2.y;

    vec2 sun_uv = pc.sun_screen.xy;
    // The optical axis on screen runs through the sun and the image center.
    // Ghosts appear OPPOSITE the sun (flipped around center), then fall in
    // toward and past center. axis_dir points from the sun's mirror toward
    // center.
    vec2 mirror   = vec2(1.0) - sun_uv;
    vec2 to_centr = vec2(0.5) - mirror;
    float axis_len = max(length(to_centr), 1e-4);
    vec2 axis_dir = to_centr / axis_len;

    // Bright color we'll modulate per ghost. Sun's HDR color works directly.
    vec3 sun_hot = pc.sun_color.rgb * pc.sun_color.a;

    vec3 ghosts = vec3(0.0);
    for (int i = 0; i < ghost_n; ++i) {
        // Ghost i sits along the axis from `mirror` toward center+beyond.
        // Negative dispersal would put it behind the mirror; we step
        // forward toward center.
        vec2 g_pos = mirror + to_centr * dispersal * float(i);
        // Skip ghosts that walk off-screen — they look broken when half-
        // clipped at an edge.
        if (g_pos.x < -0.05 || g_pos.x > 1.05 ||
            g_pos.y < -0.05 || g_pos.y > 1.05) continue;

        // Radius grows modestly per ghost, tracking the article's reference.
        // 0.030 ≈ 38 px on a 1280×720 screen — a clear soft disc.
        float radius = 0.030 + 0.014 * float(i);
        // Intensity falls off both with ghost index (later ghosts are
        // dimmer in real lenses) and with on-screen distance from center
        // (corner ghosts are dim, central ghosts are punchy).
        float index_fade = 1.0 / (1.0 + 0.5 * float(i));
        float edge_fade  = 1.0 - smoothstep(0.0, 0.8,
                                             length(g_pos - 0.5) * 2.0);
        // Chromatic fringe: R/G/B sampled at small offsets along the axis.
        // The amount of aberration grows slightly per ghost so the outer
        // ghosts read as more "rainbowed" than the punchy ones near the sun.
        vec3 rgb_w = ghost_blob(uv, g_pos, axis_dir, radius,
                                aberr * (1.0 + 0.5 * float(i)));

        ghosts += sun_hot * ghost_tint(i) * rgb_w * index_fade * edge_fade;
    }

    // Halo ring: a single soft disc at fixed distance from `mirror` along
    // axis_dir. Per-channel chromatic offset gives the rainbow-edged ring.
    vec3 halo_rgb = vec3(0.0);
    if (halo_w > 0.001) {
        vec2 halo_pos = mirror + axis_dir * halo_w;
        if (halo_pos.x > -0.05 && halo_pos.x < 1.05 &&
            halo_pos.y > -0.05 && halo_pos.y < 1.05) {
            float halo_r = 0.06;
            vec3 hw = ghost_blob(uv, halo_pos, axis_dir, halo_r, aberr * 1.5);
            float halo_edge = 1.0 - smoothstep(0.0, 0.9,
                                                length(halo_pos - 0.5) * 2.0);
            halo_rgb = sun_hot * vec3(1.0, 0.9, 0.85) * hw * 0.6 * halo_edge;
        }
    }

    return (ghosts + halo_rgb) * strength * vis * 0.4;
}

// Equirect → UV. Inverse of the loader's UV → direction mapping:
//   longitude (yaw) = atan2(dir.x, dir.z) ∈ [-π, π]   → u ∈ [0, 1]
//   latitude  (pitch) = asin(dir.y)        ∈ [-π/2, π/2] → v ∈ [0, 1] (flipped)
vec2 equirect_uv(vec3 dir) {
    float lon = atan(dir.x, dir.z);
    float lat = asin(clamp(dir.y, -1.0, 1.0));
    return vec2(lon / (2.0 * 3.14159265) + 0.5,
                0.5 - lat / 3.14159265);
}

// Sky from a loaded equirect panorama. The skybox texture format determines
// the path the engine took on the C++ side: an HDR EXR keeps real sun
// radiance, an LDR JPG clamps it. We detect at runtime by sampling — if any
// channel exceeds 1 the source must be HDR (sRGB JPGs always decode ≤1).
//
// On HDR, the sun pixel is bright enough to feed the bloom mip chain on
// its own and the procedural disc/halo overlay would double up. On LDR we
// keep the overlay so the sun reads as bright after ACES squishes it.
vec3 sample_sky(vec3 dir) {
    vec2 uv = equirect_uv(normalize(dir));
    vec3 sky = texture(u_skybox, uv).rgb;
    // Per-image flag (was a per-pixel >1.5 test: HDR sky regions below 1.5
    // took the LDR lift / halo / 40x disc path -> contour lines, double sun).
    bool is_hdr = pc.flare_params2.w >= 1.0;   // (the fraction carries the star strength)

    if (!is_hdr) {
        // LDR lift so the sky doesn't look flat once ACES squashes the scene.
        sky *= 1.4;
    }

    vec3 L = normalize(pc.sun_dir.xyz);
    float sd = max(dot(normalize(dir), L), 0.0);
    // Procedural overlay scales down hard when the source is already HDR —
    // a faint shimmer at the matched sun direction, not a full disc.
    float overlay = is_hdr ? 0.10 : 1.0;
    // pow(sd,32) = ((sd^2)^2)^2)^2)^2 ; pow(sd,8) = ((sd^2)^2)^2 — 5 squarings
    // total instead of two exp/log pairs. sd is the same input so the chain
    // shares the lower powers.
    float sd2  = sd * sd;
    float sd4  = sd2 * sd2;
    float sd8  = sd4 * sd4;
    float sd16 = sd8 * sd8;
    float sd32 = sd16 * sd16;
    float halo = sd32 * 0.5 + sd8 * 0.10;
    sky += pc.sun_color.rgb * pc.sun_color.a * halo * overlay;
    float disc = smoothstep(0.99975, 0.99995, sd);
    sky += pc.sun_color.rgb * pc.sun_color.a * disc * (is_hdr ? 1.0 : 40.0);

    return sky;
}

// Reconstruct the world-space view ray for this pixel.
//
// Important: NO `ndc.y *= -1` here. The engine's projection matrix already has
// `proj[1][1] *= -1` (Vulkan Y-flip), and inv_view_proj inverts that. An extra
// flip would double-invert and mirror the sky vertically — which is the bug
// you saw where the sun "moved down" when you looked up.
//
// (TAA's reprojection has a flip on both sides — world is "wrong" but the
// round-trip cancels — so it works there. Sky doesn't round-trip; it uses
// the raw world direction, so the flip must be omitted here.)
// =====================================================================
// FSR1 — Edge-Adaptive Spatial Upsampling (EASU) + Robust Contrast-
// Adaptive Sharpening (RCAS). Fresh GLSL implementation following the
// algorithm described in AMD's FidelityFX-FSR1 reference (MIT, 2021).
// AMD's reference shader: https://github.com/GPUOpen-Effects/FidelityFX-FSR
// Original GLSL port for mpv (also MIT, by agyild) was used as an
// algorithm cross-check. Both upstream sources retain their copyright
// notices; this port is a clean reimplementation of the same
// well-documented algorithm. © 2021 Advanced Micro Devices, Inc., MIT.
// =====================================================================

// EASU helper: weight = (1.25 * dist^2 - dist^2) * (clamp(...))
// computes the FSR1 base lobe profile around a tap distance from
// the output sample location. This is the "lanczos-2 like" core
// before edge-direction biasing.
float easu_lobe(float dist2) {
    // AMD FsrEasuTap: base = 25/16*(2/5*x - 1)^2 - (25/16 - 1),
    // window = (lob*x - 1)^2, lob = 1/4 (clip at x = 4). The previous
    // version had both factors' signs wrong: every weight was <= 0, the
    // sum hit the 1e-4 floor and the 2x2 clamp returned the darkest tap
    // (whole image eroded ~1 px, dark rims on every edge).
    float d = clamp(dist2, 0.0, 4.0);
    float wB = 0.4 * d - 1.0;
    float wA = 0.25 * d - 1.0;
    return ((25.0 / 16.0) * wB * wB - (25.0 / 16.0 - 1.0)) * (wA * wA);
}

// EASU directional weight — given the surface gradient direction
// (dir) and the per-tap offset, returns how strongly this tap
// contributes along the edge. Edges along the gradient get a long
// elliptical lobe; perpendicular gets a short one. This is the
// edge-aware part that makes EASU sharper than Lanczos.
float easu_direction(vec2 dir, vec2 off, float len) {
    // Project off onto dir → scalar tap distance along the edge.
    // dist2 is the "stretched" distance used by easu_lobe; len
    // controls how much the edge stretches the lobe.
    vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x)));
    v *= vec2(1.0 + (len - 1.0) * 0.5,    // stretch along edge
              1.0 / max(0.5, 1.0 - (len - 1.0) * 0.5));  // squash across
    return easu_lobe(dot(v, v));
}

// EASU 12-tap upscale — the heart of FSR1's spatial reconstruction.
// Samples a 4×4 neighbourhood of source texels (corners are zero-
// weighted, leaving 12 effective taps), computes the local gradient
// from luma differences in the centre 2×2, and weights each tap by
// (lobe × direction). Output is clamped to the local 2×2 luma min/
// max to suppress ringing.
vec3 fsr1_easu(sampler2D tex, vec2 uv, vec2 src_size) {
    vec2 inv_src = 1.0 / src_size;
    // Source position centred between pixels (the "phase").
    vec2 pp     = uv * src_size - 0.5;
    vec2 pp_f   = floor(pp);
    vec2 pp_fract = pp - pp_f;

    // Sample the 4×4 neighbourhood. Corner taps (b,c,r,s) get zero
    // direct weight — they only feed the gradient estimate. The
    // centre 2×2 (h,i,k,l) is the "primary" tap group.
    //   a b
    //   c d e f
    //   g h i j   <- centre row at pp_f.y..pp_f.y+1
    //   k l m n
    //     o p
    // (read order is row-major across the 4×4 minus corners)
    vec2 base = (pp_f + 0.5) * inv_src;
    vec3 b = texture(tex, base + vec2( 0.0, -1.0) * inv_src).rgb;
    vec3 c = texture(tex, base + vec2( 1.0, -1.0) * inv_src).rgb;
    vec3 d = texture(tex, base + vec2(-1.0,  0.0) * inv_src).rgb;
    vec3 e = texture(tex, base + vec2( 0.0,  0.0) * inv_src).rgb;
    vec3 f = texture(tex, base + vec2( 1.0,  0.0) * inv_src).rgb;
    vec3 g = texture(tex, base + vec2( 2.0,  0.0) * inv_src).rgb;
    vec3 h = texture(tex, base + vec2(-1.0,  1.0) * inv_src).rgb;
    vec3 i = texture(tex, base + vec2( 0.0,  1.0) * inv_src).rgb;
    vec3 j = texture(tex, base + vec2( 1.0,  1.0) * inv_src).rgb;
    vec3 k = texture(tex, base + vec2( 2.0,  1.0) * inv_src).rgb;
    vec3 o = texture(tex, base + vec2( 0.0,  2.0) * inv_src).rgb;
    vec3 p = texture(tex, base + vec2( 1.0,  2.0) * inv_src).rgb;

    // Luma proxy — perceptual greyscale.
    #define _L(c) dot((c), vec3(0.5, 1.0, 0.5))
    float lE = _L(e), lF = _L(f), lI = _L(i), lJ = _L(j);

    // Gradient from the centre 2×2: horizontal & vertical luma
    // differences. The dominant axis becomes the edge direction.
    vec2 dir = vec2((lF + lJ) - (lE + lI),
                     (lI + lJ) - (lE + lF));
    float dir_len = length(dir);
    // Normalise; fall back to (1,0) on flat regions.
    if (dir_len < 1e-4) dir = vec2(1.0, 0.0);
    else                dir /= dir_len;
    // "Length" feature — strength of the edge, drives lobe stretch.
    float len = clamp(dir_len * 4.0, 0.0, 1.0);
    len = 1.0 + len * 0.5;       // 1.0 (no stretch) → 1.5 (long lobe)

    // Per-tap weight = lobe(dist²) × direction(off).
    // Tap offsets are relative to the output sample position pp_fract.
    vec3 sum = vec3(0.0);
    float w_tot = 0.0;
    #define TAP(c, ox, oy) { \
        vec2 off = vec2(ox, oy) - pp_fract; \
        float w = easu_direction(dir, off, len); \
        sum += (c) * w; w_tot += w; \
    }
    TAP(b,  0.0, -1.0)
    TAP(c,  1.0, -1.0)
    TAP(d, -1.0,  0.0)
    TAP(e,  0.0,  0.0)
    TAP(f,  1.0,  0.0)
    TAP(g,  2.0,  0.0)
    TAP(h, -1.0,  1.0)
    TAP(i,  0.0,  1.0)
    TAP(j,  1.0,  1.0)
    TAP(k,  2.0,  1.0)
    TAP(o,  0.0,  2.0)
    TAP(p,  1.0,  2.0)
    #undef TAP

    vec3 result = (abs(w_tot) > 1e-5) ? sum / w_tot : e;

    // Local 2×2 luma min/max box — clamp output to suppress any
    // overshoot/undershoot ringing from the directional weights.
    vec3 mn = min(min(e, f), min(i, j));
    vec3 mx = max(max(e, f), max(i, j));
    return clamp(result, mn, mx);

    #undef _L
}

// RCAS — Robust Contrast-Adaptive Sharpening. Operates on the EASU-
// upscaled image (or any image) and adds adaptive sharpness without
// ringing. Algorithm: sample centre + 4 cardinals, compute min/max,
// derive a "lobe" weight from local contrast (smaller for noisy
// regions), apply (lobe × blur + center) / (1 + 4×lobe).
//
// `sharpness` is in [0, 1]. 0 = no sharpening, 1 = max strength.
vec3 fsr1_rcas(vec3 c, vec3 n, vec3 s, vec3 e, vec3 w, float sharpness) {
    // AMD FsrRcasF on values compressed to [0,1) (x = c / (1 + c); the
    // input is still HDR here) - the previous version's (mn-1)/mx lobe
    // was almost always pinned at -0.1875, i.e. not contrast adaptive.
    vec3 C = c / (1.0 + c), N = n / (1.0 + n), S = s / (1.0 + s),
         E = e / (1.0 + e), W = w / (1.0 + w);
    vec3 mn4 = min(min(N, S), min(E, W));
    vec3 mx4 = max(max(N, S), max(E, W));
    vec3 hit_min = mn4 / max(4.0 * mx4, vec3(1e-4));
    vec3 hit_max = (1.0 - mx4) / min(4.0 * mn4 - 4.0, vec3(-1e-4));
    vec3 lobe_rgb = max(-hit_min, hit_max);
    float lobe = max(-0.1875, min(max(lobe_rgb.r, max(lobe_rgb.g, lobe_rgb.b)), 0.0)) * sharpness;
    vec3 R = (lobe * (N + S + E + W) + C) / (4.0 * lobe + 1.0);
    R = clamp(R, vec3(0.0), vec3(0.999));
    return R / (1.0 - R);
}

// 9-tap Catmull-Rom bicubic upscale (Jorge Jimenez / Filmic AA — the
// standard "sharper than bilinear, no halos" filter used by most TAA
// implementations for history reconstruction). Collapses 16 corner
// taps to 9 bilinear-filtered taps via the offset-into-tap-group
// trick. Significantly crisper than plain bilinear at low render
// scales without the ringing artefacts you get from a naive bicubic.
//
// Final result is clamped to the local 2×2 min/max box to suppress
// any negative-weight overshoots near hard edges.
vec3 sample_catmull_rom(sampler2D tex, vec2 uv, vec2 src_size) {
    vec2 sample_pos = uv * src_size;
    vec2 tex_pos_1  = floor(sample_pos - 0.5) + 0.5;
    vec2 f          = sample_pos - tex_pos_1;

    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);

    vec2 w12     = w1 + w2;
    vec2 off12   = w2 / w12;

    vec2 tp0  = (tex_pos_1 - 1.0) / src_size;
    vec2 tp3  = (tex_pos_1 + 2.0) / src_size;
    vec2 tp12 = (tex_pos_1 + off12) / src_size;

    vec3 result = vec3(0.0);
    result += texture(tex, vec2(tp0.x,  tp0.y)).rgb  * (w0.x  * w0.y);
    result += texture(tex, vec2(tp12.x, tp0.y)).rgb  * (w12.x * w0.y);
    result += texture(tex, vec2(tp3.x,  tp0.y)).rgb  * (w3.x  * w0.y);
    result += texture(tex, vec2(tp0.x,  tp12.y)).rgb * (w0.x  * w12.y);
    result += texture(tex, vec2(tp12.x, tp12.y)).rgb * (w12.x * w12.y);
    result += texture(tex, vec2(tp3.x,  tp12.y)).rgb * (w3.x  * w12.y);
    result += texture(tex, vec2(tp0.x,  tp3.y)).rgb  * (w0.x  * w3.y);
    result += texture(tex, vec2(tp12.x, tp3.y)).rgb  * (w12.x * w3.y);
    result += texture(tex, vec2(tp3.x,  tp3.y)).rgb  * (w3.x  * w3.y);

    // Local 2×2 box for overshoot clamp (kills the bicubic ringing
    // halos that show up near hard edges).
    vec2 inv = 1.0 / src_size;
    vec3 mn = vec3(1e10), mx = vec3(0.0);
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 2; ++i) {
            vec3 c = texture(tex, (tex_pos_1 + vec2(i, j)) * inv).rgb;
            mn = min(mn, c);
            mx = max(mx, c);
        }
    }
    return clamp(result, mn, mx);
}

vec3 view_ray(vec2 uv) {
    vec4 ndc_far  = vec4(uv * 2.0 - 1.0, dz_buf(1.0), 1.0);
    vec4 ndc_near = vec4(uv * 2.0 - 1.0, dz_buf(0.0), 1.0);
    vec4 world_far_h  = pc.inv_view_proj * ndc_far;
    vec4 world_near_h = pc.inv_view_proj * ndc_near;
    vec3 world_far    = world_far_h.xyz  / world_far_h.w;
    vec3 world_near   = world_near_h.xyz / world_near_h.w;
    return normalize(world_far - world_near);
}

// Eye distance (m) of NDC depth d at screen uv.
float eye_dist(vec2 uv, float d) {
    vec4 wp = pc.inv_view_proj * vec4(uv * 2.0 - 1.0, dz_buf(d), 1.0);
    vec4 ep = pc.inv_view_proj * vec4(uv * 2.0 - 1.0, dz_buf(0.0), 1.0);
    return distance(wp.xyz / wp.w, ep.xyz / ep.w);
}

// Froxel fog (in-scatter rgb, transmittance a) between the eye and dm
// metres along the pixel ray. Depth-aware upsample of the 160x90 grid: a
// froxel column whose centre ray hits geometry NEARER than dm carries fog
// from inside / behind that object (sun rays from there are blocked ->
// unlit fog); it is weighted out so it can't darken neighbours.
vec4 fog_at(vec2 uvp, float dm) {
    float s = sqrt(dm / pc.tone.y) * 64.0 - 1.0;   // slice k stores [0, d(k+1)]
    float wz = (max(s, 0.0) + 0.5) / 64.0;
    if (lfx.sh_info.z > 0.5) {          // (test: plain trilinear - VIBE_FOG_PLAIN_UPSAMPLE=1, lens_fx.cpp)
        vec4 fq = textureLod(u_fog, vec3(uvp, wz), 0.0);
        return (s < 0.0) ? mix(vec4(0.0, 0.0, 0.0, 1.0), fq, clamp(s + 1.0, 0.0, 1.0)) : fq;
    }
    vec3 fdim = vec3(textureSize(u_fog, 0));
    vec2 fp = uvp * fdim.xy - 0.5;
    vec2 f0 = floor(fp), ff = fp - f0;
    ivec2 dsz = textureSize(history_depth, 0);
    // A froxel column whose centre ray hits geometry NEARER than this pixel's depth carries,
    // beyond that hit, fog from inside / behind the object (lit by nothing: the object shades
    // it) - it must not be used for a pixel whose ray passes the object. The 2x2 columns round
    // the pixel first; where none of them sees as far as the pixel (the background just beside
    // a silhouette), the 4x4 block round it, the nearer columns weighing more; where none of
    // those either, each column's fog only up to its own hit (what lies in front of the
    // object). Before 2026-11-26 the hidden columns were averaged in that case: a dark outline
    // round everything in front of brightly lit fog (the lamps' and car beams' halos).
    vec4 acc = vec4(0.0); float wsum = 0.0;
    vec4 acc_c = vec4(0.0); float wsum_c = 0.0;
    for (int k = 0; k < 4; ++k) {
        vec2 o = vec2(k & 1, k >> 1);
        vec2 cuv = clamp((f0 + o + 0.5) / fdim.xy, vec2(0.0), vec2(1.0));
        float cd = dz_std(texelFetch(history_depth, clamp(ivec2(cuv * vec2(dsz)), ivec2(0), dsz - 1), 0).r);
        float cdist = (cd < 0.9999999) ? eye_dist(cuv, cd) : 1e9;
        float bw = (o.x > 0.5 ? ff.x : 1.0 - ff.x) * (o.y > 0.5 ? ff.y : 1.0 - ff.y);
        if (cdist >= dm * 0.85 - 1.0) {
            acc += textureLod(u_fog, vec3(cuv, wz), 0.0) * bw;
            wsum += bw;
        } else {
            float sc = sqrt(min(cdist, dm) / pc.tone.y) * 64.0 - 1.0;
            vec4 v = textureLod(u_fog, vec3(cuv, (max(sc, 0.0) + 0.5) / 64.0), 0.0);
            if (sc < 0.0) v = mix(vec4(0.0, 0.0, 0.0, 1.0), v, clamp(sc + 1.0, 0.0, 1.0));
            acc_c += v * (bw + 1e-4);
            wsum_c += bw + 1e-4;
        }
    }
    vec4 fs;
    if (wsum > 0.02) {
        fs = acc / wsum;
    } else {
        vec4 acc2 = vec4(0.0); float w2 = 0.0;
        for (int j = -1; j <= 2; ++j)
            for (int i = -1; i <= 2; ++i) {
                if (i >= 0 && i <= 1 && j >= 0 && j <= 1) continue;     // (the 2x2 above)
                vec2 cuv = clamp((f0 + vec2(i, j) + 0.5) / fdim.xy, vec2(0.0), vec2(1.0));
                float cd = dz_std(texelFetch(history_depth, clamp(ivec2(cuv * vec2(dsz)), ivec2(0), dsz - 1), 0).r);
                float cdist = (cd < 0.9999999) ? eye_dist(cuv, cd) : 1e9;
                if (cdist < dm * 0.85 - 1.0) continue;
                vec2 dd = vec2(i, j) - ff;
                float w = exp(-dot(dd, dd));
                acc2 += textureLod(u_fog, vec3(cuv, wz), 0.0) * w;
                w2 += w;
            }
        if (w2 > 1e-4) fs = (acc + acc2) / (wsum + w2);
        else if (wsum_c > 0.0) return (wsum > 1e-6) ? (acc + acc_c) / (wsum + wsum_c) : acc_c / wsum_c;
        else fs = textureLod(u_fog, vec3(uvp, wz), 0.0);
    }
    return (s < 0.0) ? mix(vec4(0.0, 0.0, 0.0, 1.0), fs, clamp(s + 1.0, 0.0, 1.0)) : fs;
}

// Underwater caustic pattern (tileable iterated sin/cos network, after
// Dave Hoskins' "Tileable Water Caustic"): thin bright lines, ~0..1.
float uw_caustic(vec2 uv, float t) {
    const float TAU = 6.28318530718;
    vec2 p = mod(uv * TAU, TAU) - 250.0;
    vec2 i = p;
    float c = 1.0;
    const float inten = 0.005;
    for (int n = 0; n < 4; ++n) {
        float tt = t * (1.0 - (3.5 / float(n + 1)));
        i = p + vec2(cos(tt - i.x) + sin(tt + i.y), sin(tt - i.y) + cos(tt + i.x));
        c += 1.0 / length(vec2(p.x / (sin(i.x + tt) / inten), p.y / (cos(i.y + tt) / inten)));
    }
    c /= 4.0;
    c = 1.17 - pow(c, 1.4);
    return clamp(pow(abs(c), 8.0), 0.0, 1.5);
}

#ifdef SKY_FILL
// Sky fill (render resolution, before DLSS). Blend state: colour +=
// src * dst.alpha (dst.alpha = this pixel's sky coverage x FX transmittance,
// written by deferred lighting / FX at the same jittered positions as the
// colour), alpha untouched. Adds (real sky - placeholder) so the scene
// colour holds the finished sky and DLSS upscales it with the geometry -
// no post-upscale reconstruction at silhouettes (the dark rim).
layout(location = 1) out vec2 outSkyMotion;
void main() {
    float d = dz_std(texelFetch(history_depth, ivec2(gl_FragCoord.xy), 0).r);
    if (d < 0.9999999) discard;
    vec2 uv = gl_FragCoord.xy * pc.viewport.zw;
    vec3 dir = view_ray(uv);
    // Where this piece of sky was on screen last frame (the camera turned):
    // last frame's view-projection applied to the direction (frame.cpp packs
    // its columns 0..2 into three fields this variant does not use).
    {
        vec4 pclip = pc.bloom_params * dir.x + pc.sharpen_params * dir.y + pc.brush_indicator * dir.z;
        outSkyMotion = pclip.w > 1e-6 ? uv - (pclip.xy / pclip.w * 0.5 + 0.5) : vec2(0.0);
    }
    vec3 sky_rad = (pc.atmo.x > 0.5) ? atmo_sky(dir) : sample_sky(dir);
    if (pc.atmo.x > 0.5) {
        vec4 cl = textureLod(u_clouds, uv, 0.0);
        sky_rad = sky_rad * (1.0 - cl.a) + cl.rgb;
    }
    vec3 X = (pc.sky_color.w > 0.5) ? pc.sky_color.rgb : vec3(0.55, 0.72, 0.95);
    outColor = vec4(sky_rad - X, 0.0);
}
#elif defined(CLOUDS_OVER)
// The cloud layer in front of the land, at render resolution before the
// upscaler (premultiplied blend: colour = cloud + land x (1 - alpha)). Only
// where clouds.comp rendered them over geometry: camera above the layer's
// base, far geometry (not the weapon in the hand, not the sky - the sky fill
// has done that).
void main() {
    float alt_m = (pc.atmo.z - 6360.0) * 1000.0;
    float depth = dz_std(texelFetch(history_depth, ivec2(gl_FragCoord.xy), 0).r);
    // (from below the layer too: clouds.comp marches them in front of land that stands above the cloud base)
    if (depth <= 0.9995 || depth >= 0.9999999) discard;
    vec2 cuv = gl_FragCoord.xy * pc.viewport.zw;
    // From below the layer only land that stands up into it has cloud in front (clouds.comp's own rule).
    // The layer is half-resolution and read with a filter: without this test the sky's cloud beside a far
    // tree, post or ridge was laid over that object's edge pixels - a white haze round it against the sky,
    // a layer texel wide (4 screen pixels in a small window).
    if (alt_m < u_exposure.misc2.x) {
        vec3 dir = view_ray(cuv);
        float t = eye_dist(cuv, depth);
        float land_alt = alt_m + dir.y * t + t * t * (1.0 - dir.y * dir.y) / (2.0 * 6.36e6);
        if (land_alt < u_exposure.misc2.x + 20.0) discard;
    }
    vec4 cl = textureLod(u_clouds, cuv, 0.0);
    if (alt_m > u_exposure.misc.x) {
        // From above the layer its far clouds come out of the march in coarse blocks: a small
        // tent filter here (inside the layer the clouds are near and need none).
        vec2 ts = 1.5 / vec2(textureSize(u_clouds, 0));
        cl *= 4.0;
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i)
                if (i != 0 || j != 0) cl += textureLod(u_clouds, cuv + vec2(i, j) * ts, 0.0) * ((i == 0 || j == 0) ? 2.0 : 1.0);
        cl /= 16.0;
    }
    if (cl.a <= 0.0) discard;
    outColor = cl;
}
#elif defined(SUN_SHAFTS)
// Sun shafts at render resolution, before the upscaler (additive). The same
// accumulation as in the full compose below; the geometry test is exact here
// (this pixel's own depth) and the upscaler resolves the outline over time.
// pc.flare_params.x = frame number (the tap offset changes every frame so the
// 24 taps average out to a smooth ray instead of a fixed grain).
void main() {
    float depth = dz_std(texelFetch(history_depth, ivec2(gl_FragCoord.xy), 0).r);
    if (depth >= 0.9999999 || pc.sun_dir.w <= 0.001 || pc.sun_screen.z < 0.5) discard;
    vec2  uv_here = gl_FragCoord.xy * pc.viewport.zw;
    vec2  d_total = uv_here - pc.sun_screen.xy;
    const int   kN     = 24;
    const float kDecay = 0.94;
    vec2 d_step = d_total / float(kN);
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))) + 0.61803399 * pc.flare_params.x);
    vec2 uv_t = uv_here - d_step * jitter;
    float w = 1.0, occ = 0.0;
    for (int i = 0; i < kN; ++i) {
        uv_t -= d_step;
        if (dz_std(texture(history_depth, uv_t).r) >= 0.9999999) occ += w;
        w *= kDecay;
    }
    const float kNorm = (1.0 - 0.2272278) / (1.0 - kDecay);
    float radial_fade = exp(-length(d_total) * 1.8);
    outColor = vec4(pc.sun_color.rgb * pc.sun_color.a * (occ / kNorm) * radial_fade * pc.sun_dir.w, 0.0);
}
#else
void main() {
    ivec2 ip = ivec2(gl_FragCoord.xy);
    // texelFetch indexes by integer texel coords, not UVs. When the
    // history image is at render_extent (LR) and compose runs at
    // swapchain (HR), texelFetch(history_color, ip) reads beyond the
    // LR texture for HR pixels past the LR size — producing the
    // "image is LR-pixel-sized in the top-left of the HR window"
    // artifact at non-100% render scale. Use bilinear sampling at
    // the proper HR UV instead — this also upscales the LR data to
    // fill the full window.
    vec2 sample_uv = gl_FragCoord.xy * pc.viewport.zw;
    // Camera under water (brush_indicator.w = -1: x = eye depth below the
    // surface (m), y = time, z = turbidity). The image swims a little:
    // slow refraction wobble, stronger toward the screen edge.
    bool uw = pc.brush_indicator.w < -0.5;
    if (uw) {
        float ut = pc.brush_indicator.y;
        vec2 q = sample_uv * vec2(pc.viewport.w / pc.viewport.z, 1.0);
        vec2 wob = vec2(sin(q.y * 9.0 + ut * 1.7) + 0.5 * sin(q.y * 23.0 - ut * 2.3),
                        cos(q.x * 8.0 + ut * 1.3) + 0.5 * cos(q.x * 19.0 + ut * 2.1));
        vec2 cq = sample_uv - 0.5;
        sample_uv = clamp(sample_uv + wob * (0.0016 + 0.006 * dot(cq, cq)), vec2(0.002), vec2(0.998));
    }
    // Rain on the lens and heat shimmer (lens_fx.cpp): the picture is looked up through the
    // water's surface on the glass (its slope bends the view) and through the hot air's offsets.
    // The highlight and the drops' dark rims are added further down (after the fog).
    float lens_spec = 0.0, lens_rim = 0.0;
    if (!uw && lfx.lens.x > 0.5) {
        vec2 luv = gl_FragCoord.xy * pc.viewport.zw;
        vec2 lt = 1.0 / vec2(textureSize(u_lens, 0));
        float h0 = textureLod(u_lens, luv, 0.0).r;
        if (h0 > 0.02) {
            vec2 sl = vec2(textureLod(u_lens, luv + vec2(lt.x, 0.0), 0.0).r - textureLod(u_lens, luv - vec2(lt.x, 0.0), 0.0).r,
                           textureLod(u_lens, luv + vec2(0.0, lt.y), 0.0).r - textureLod(u_lens, luv - vec2(0.0, lt.y), 0.0).r) * 0.5;
            // (a full drop is a strong lens: what lies behind it is seen shifted by about its size)
            vec2 loff = -sl * 0.22;
            loff *= min(1.0, 0.035 / max(length(loff), 1e-5));
            sample_uv = clamp(sample_uv + loff - vec2(0.0, 0.006) * min(h0, 1.0), vec2(0.001), vec2(0.999));
            vec3 ln = normalize(vec3(-sl * 7.0, 1.0));
            lens_spec = pow(max(dot(ln, normalize(vec3(-0.30, -0.55, 0.78))), 0.0), 16.0) * smoothstep(0.05, 0.3, h0);
            lens_rim = clamp(length(sl) * 5.0, 0.0, 1.0) * smoothstep(0.02, 0.2, h0);
        }
    }
    if (!uw && lfx.lens.y > 0.5)
        sample_uv = clamp(sample_uv + textureLod(u_shimmer, gl_FragCoord.xy * pc.viewport.zw, 0.0).rg, vec2(0.001), vec2(0.999));
    // FSR1 EASU upscale for the colour history — edge-adaptive 12-tap
    // reconstruction that's much sharper than bilinear or Catmull-Rom
    // at non-100 % render scale, with no ringing halos.
    vec2 src_size = vec2(textureSize(history_color, 0));
    vec3 hdr   = fsr1_easu(history_color, sample_uv, src_size);
    // Chromatic aberration REMOVED. Tried it as cinematic polish but
    // produced three real artifacts the user immediately noticed:
    // (a) purple haze on object silhouettes against the sun,
    // (b) purple fringe inside shadows at lit/shadow edges,
    // (c) compounded with the sun glare to make looking-into-sun nasty.
    // All three are the standard CA failure mode: at high-contrast
    // edges R+B shift the same direction while G stays put → purple
    // (red+blue) fringe on one side. Vignette below stays, it's clean.
    float depth = dz_std(texture(history_depth, sample_uv).r);

    // Sky: per-texel classification of the 4 bilinear taps instead of a
    // bilinearly-filtered depth test. Filtered depth at a silhouette is
    // "not quite far", so edge pixels used to keep the plain clear colour
    // (a dark rim around everything against the sky, worse at < 100 %
    // render scale). Now each sky tap contributes (sky - clear) * T with
    // its bilinear weight, so the clear colour mixed into the edge is
    // replaced by real sky exactly in proportion.
        // FX (smoke / fireballs / contrails) were blended over the sky
        // pixels on top of the scene clear colour, leaving the remaining
        // sky transmittance in alpha: swap that clear colour for the real
        // sky. T = 1 (no FX) reproduces the plain sky exactly.
        // Same (bilinear) filter for colour and alpha here - EASU sharpening
        // on the colour alone drew a dark rim around smoke silhouettes.
    // Silhouette split: sky fraction of this pixel (bilinear weight of the
    // sky taps), its sky radiance part, and the depth of the non-sky taps.
    // Aerial perspective + fog act on the object part at the OBJECT depth
    // and on the sky part as sky - applying them at the filtered "almost
    // far" depth extinguished the sky share of every edge pixel twice
    // (the sky radiance already contains the atmosphere): a dark rim
    // around everything in front of the sky, worst looking into the sun.
    float edge_w = (depth >= 0.9999999) ? 1.0 : 0.0;
    vec3  edge_sky = vec3(0.0);
    float obj_depth = depth;
    {
        vec2 dsz = vec2(textureSize(history_depth, 0));
        vec2 pp  = sample_uv * dsz - 0.5;
        vec2 f   = fract(pp);
        vec4 dg  = dz_std(textureGather(history_depth, sample_uv, 0));   // (i0,j1)(i1,j1)(i1,j0)(i0,j0)
        vec4 ag  = textureGather(history_color, sample_uv, 3);
        vec4 bw  = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
        vec4 sky_m = vec4(greaterThanEqual(dg, vec4(0.9999999)));
        float sky_w = dot(bw, sky_m);
        if (pc.tone.x > 15.5) {
            // FSR 3 output with the sky already in it (sky-fill pass before the upscaler).
            // FSR carries no coverage in alpha, and the depth taps are the jittered low-
            // resolution ones - so nothing is rebuilt or split here: the colour stands as
            // it is. A pixel is sky only where all four taps are; any other is treated as
            // the object in it (haze and fog at that object's depth).
            hdr = texture(history_color, sample_uv).rgb;
            edge_w = (sky_w >= 0.999) ? 1.0 : 0.0;
            if (edge_w < 1.0) {
                float ow = dot(bw, 1.0 - sky_m);
                obj_depth = (ow > 1e-4) ? dot(bw * (1.0 - sky_m), dg) / ow : 0.9999;
            }
        } else if (pc.tone.x > 7.5) {
            // DLSS output: alpha is the upscaled sky COVERAGE x FX
            // transmittance (deferred writes geometry alpha 0), aligned
            // with the colour by construction. The depth taps come from
            // the JITTERED render-res depth - classifying silhouettes with
            // them put sky on roof pixels (dark rim) and missed it on sky
            // pixels (light rim), shifting every frame.
            float a = clamp(texture(history_color, sample_uv).a, 0.0, 1.0);
            if (a > 0.002) {
                vec2 uv = gl_FragCoord.xy * pc.viewport.zw;
                vec3 dir = view_ray(uv);
                vec3 kClear = (pc.sky_color.w > 0.5) ? pc.sky_color.rgb : vec3(0.55, 0.72, 0.95);   // what deferred left in sky pixels
                vec3 base = texture(history_color, sample_uv).rgb;
                vec3 sky_rad = (pc.atmo.x > 0.5) ? atmo_sky(dir) : sample_sky(dir);
                if (pc.atmo.x > 0.5) {
                    vec4 cl = textureLod(u_clouds, sample_uv, 0.0);
                    sky_rad = sky_rad * (1.0 - cl.a) + cl.rgb;
                }
                // The sky is already in the colour (sky-fill pass before
                // DLSS); alpha only splits sky / object for haze + fog.
                hdr = base;
                if (sky_w < 0.999) {
                    edge_w = a;
                    edge_sky = sky_rad * a;
                }
            } else {
                edge_w = 0.0;             // DLSS says geometry (whatever the depth taps say)
            }
            if (edge_w < 1.0) {
                float ow = dot(bw, 1.0 - sky_m);
                obj_depth = (ow > 1e-4) ? dot(bw * (1.0 - sky_m), dg) / ow : 0.9999;
            }
        } else if (sky_w > 0.0) {
            vec2 uv = gl_FragCoord.xy * pc.viewport.zw;
            vec3 dir = view_ray(uv);
            float T = dot(bw * sky_m, ag);
            vec3 kClear = (pc.sky_color.w > 0.5) ? pc.sky_color.rgb : vec3(0.55, 0.72, 0.95);   // what deferred left in sky pixels
            // Bilinear colour whenever a sky tap is involved: T uses the
            // bilinear weights, so only a bilinear base cancels the clear
            // colour exactly (EASU weights left light / dark edge dots).
            vec3 base = texture(history_color, sample_uv).rgb;
            vec3 sky_rad = (pc.atmo.x > 0.5) ? atmo_sky(dir) : sample_sky(dir);
            if (pc.atmo.x > 0.5) {   // clouds over the physical sky
                vec4 cl = textureLod(u_clouds, sample_uv, 0.0);
                sky_rad = sky_rad * (1.0 - cl.a) + cl.rgb;
            }
            hdr = base + (sky_rad - kClear) * T;
            if (sky_w < 0.999) {
                edge_w = sky_w;
                edge_sky = sky_rad * T;
                float ow = dot(bw, 1.0 - sky_m);
                obj_depth = dot(bw * (1.0 - sky_m), dg) / max(ow, 1e-6);
            }
        }
    }
    // FSR1 RCAS — robust contrast-adaptive sharpening on the EASU-
    // upscaled colour. Sharpens texture detail without ringing on
    // edges. Sharpness slider [0..2] is clamped to RCAS's [0..1]
    // range with a 0.5 mid-point so the existing UI defaults still
    // make sense.
    // Runs on the RAW colour, before aerial perspective / fog: the 4
    // neighbours are read raw from history, so sharpening a fogged centre
    // against unfogged neighbours drew a dark outline along every edge
    // in haze (worst looking into the sun).
    if (depth < 0.9999999 && pc.sharpen_params.x > 0.0) {
        vec2 hr_step = pc.viewport.zw;
        vec2 uN = sample_uv + vec2(0.0,  hr_step.y), uS = sample_uv - vec2(0.0, hr_step.y);
        vec2 uE = sample_uv + vec2(hr_step.x, 0.0),  uW = sample_uv - vec2(hr_step.x, 0.0);
        // Never sharpen against the sky: the history holds the CLEAR
        // colour there (the real sky is reconstructed above, per pixel),
        // so the negative lobe pulled every silhouette pixel toward black
        // - the dark contour against the sky, worst while moving.
        vec4 g4 = max(max(dz_std(textureGather(history_depth, uN, 0)), dz_std(textureGather(history_depth, uS, 0))),
                      max(dz_std(textureGather(history_depth, uE, 0)), dz_std(textureGather(history_depth, uW, 0))));
        g4 = max(g4, dz_std(textureGather(history_depth, sample_uv, 0)));
        float dmax = max(max(g4.x, g4.y), max(g4.z, g4.w));
        if (dmax < 0.9999999) {
            vec3 sN = texture(history_color, uN).rgb;
            vec3 sS = texture(history_color, uS).rgb;
            vec3 sE = texture(history_color, uE).rgb;
            vec3 sW = texture(history_color, uW).rgb;
            float sharpness = clamp(pc.sharpen_params.x * 0.5, 0.0, 1.0);
            hdr = fsr1_rcas(hdr, sN, sS, sE, sW, sharpness);
        }
    }

    // Object / sky parts of this pixel (pure sky: all sky; pure object:
    // all object).
    vec3 hdr_sky = (edge_w >= 1.0) ? hdr : edge_sky;
    vec3 hdr_obj = (edge_w >= 1.0) ? vec3(0.0) : hdr - edge_sky;
    float obj_w  = 1.0 - edge_w;

    // Aerial perspective (physical sky): in-scatter + extinction between
    // the camera and every geometry pixel - the distance haze that ties
    // far mountains / forests into the sky colour. Object part only, at
    // the object's own depth (the sky radiance already contains it).
    vec2 uvp = gl_FragCoord.xy * pc.viewport.zw;
    float obj_dist = (obj_w > 0.0) ? eye_dist(uvp, obj_depth) : 0.0;
    if (!uw && pc.atmo.x > 0.5 && obj_w > 0.0) {
        // (no further than the terrain's depth reaches on the ground, ~1.2 km: above 1 km altitude the
        // far plane moves out and the same clamped depth meant three times the distance - the land
        // turned bluer in a step there)
        // (2026-11-30: a far landmark - a tower 10 km off - takes the same capped haze as the mountains behind it.
        //  By its real distance it was gone altogether at the haze the player has set, lit windows and all, while
        //  the mountains at the same distance stood clear: the two are seen side by side and must agree.)
        // (ONE HAZE, 2026-12-01: near the ground every object already has its haze - ground_haze.glsl, in the
        //  deferred pass and the raymarched ground, which carries this volume's share now. Laid on again here it
        //  counted the same air twice. It eases in from 300 m up, where the ground haze thins: aerial_obj_w.)
        vec4 ap = mix(vec4(0.0, 0.0, 0.0, 1.0), atmo_aerial(uvp, min(obj_dist, 1200.0) * 0.001), aerial_obj_w());
        hdr_obj = hdr_obj * ap.a + ap.rgb * atmo_sun_illum() * obj_w;
    }
    // From the air: the raymarched landscape hands over to the planet's far
    // field behind it by a cross-fade over the outer half of its range
    // (terrain_rm_heightfield.glsl rm_far_limit - keep the two in step), so
    // there is no edge where it ends. The distance is that of the ground
    // under this pixel's ray, which is what the far march hits.
    {
        float alt_m = (pc.atmo.z - 6360.0) * 1000.0;
        // Not for an object in the air in front of the land (the rocket, seen from beside it): a
        // pixel with a real depth (not the far ground's clamped one) that lies well short of
        // where its ray first reaches the ground.
        bool in_air = obj_depth < 0.99998 && view_ray(uvp).y < -1e-4 &&
                      obj_dist < 0.6 * max(alt_m - 220.0, 0.0) / max(-view_ray(uvp).y, 1e-4);
        in_air = in_air || (obj_depth < 0.99998 && view_ray(uvp).y >= -1e-4 && alt_m > 3000.0);
        // Higher still the volumetric clouds have faded: the same weather map, painted on
        // the land (planet_surface does the same for the far field behind it).
        if (!uw && !in_air && pc.atmo.x > 0.5 && alt_m > u_exposure.misc.x && obj_w > 0.0 && obj_depth > 0.9995) {
            float pw = weather_paint_w();
            vec3 cdir = view_ray(uvp);
            if (pw > 0.0 && cdir.y < -1e-4) {
                float tc = (alt_m - 0.5 * u_exposure.misc.x) / (-cdir.y);
                vec2 cxz = u_exposure.planet.xy * 1000.0 + cdir.xz * tc;
                float ca = weather_cloud(cxz, tc * 0.0012 / max(-cdir.y, 0.08)) * pw * 0.8;
                vec3 csun = normalize(pc.sun_dir.xyz);
                vec3 ccol = vec3(0.86) * (u_exposure.sun_land.rgb * max(csun.y, 0.0) + pc.sky_color.rgb * 0.75) * 0.74;   // (lit as planet_surface lights its clouds)
                hdr_obj = mix(hdr_obj, ccol * obj_w, ca);
            }
        }
        if (!uw && !in_air && pc.atmo.x > 0.5 && alt_m > 100.0 && obj_w > 0.0 && obj_depth > 0.9995) {
            vec3 pdir = view_ray(uvp);
            if (pdir.y < -1e-4) {
                float fl = clamp(1500.0 + alt_m * 100.0, 1500.0, 80000.0) * (1.0 - smoothstep(25000.0, 60000.0, alt_m));
                // The distance at which this ray can FIRST meet land: where it passes below the
                // highest ground there is (terrainMaxHeight, ~200 m). Not where it meets the plain:
                // from low down a nearby mountain against the horizon lies on a ray that reaches the
                // plain tens of km away, and was faded out as if it were that far (a white band
                // for a distance between 100 and 300 m up).
                float tp = max(alt_m - 220.0, 0.0) / (-pdir.y);
                float wf = smoothstep(0.45 * fl, 0.92 * fl, tp);
                if (wf > 0.0) {
                    // Into the far field's LAND, and only as far as that has come in (100 - 220 m: on the
                    // ground the landscape ends as it always did). Not into atmo_sky() while it is coming
                    // in: the rest of that is the sky model's below-horizon value, a bright white - the
                    // distance washed out to a white band between 100 and 300 m.
                    vec4 plc = planet_surface(pdir, normalize(pc.sun_dir.xyz));
                    // (blended in over the next few hundred metres of climb. This was a switch the
                    // moment the far field had fully come in, at ~220 m: the far distance changed
                    // colour from one frame to the next - a sudden blue haze on the way up.)
                    vec3 tgt = plc.rgb;
                    if (plc.a >= 0.999) tgt = mix(plc.rgb, atmo_sky(pdir), smoothstep(220.0, 700.0, alt_m));
                    hdr_obj = mix(hdr_obj, tgt * obj_w, wf * plc.a);
                }
            }
        }
        // (The volumetric clouds in front of the land are in the colour already: the CLOUDS_OVER
        // pass before the upscaler.)
    }

    // Stars, at output resolution, on the sky share of the pixel: only where
    // the sky itself is dark (night, not the twilight glow), hidden by the
    // clouds in front of them and thinned by the overall cloud cover.
    if (!uw && pc.atmo.x > 0.5 && edge_w > 0.0) {
        float star_k = fract(pc.flare_params2.w) / 0.45;
        if (star_k > 0.002) {
            vec3 sdir = view_ray(uvp);
            float sky_l = dot(atmo_sky(sdir), vec3(0.2126, 0.7152, 0.0722));
            float night_k = 1.0 - smoothstep(0.004, 0.05, sky_l);
            if (night_k > 0.0) {
                float cla = textureLod(u_clouds, sample_uv, 0.0).a;
                float px = length(view_ray(uvp + vec2(pc.viewport.z, 0.0)) - sdir);
                float cover = clamp((pc.atmo.x - 1.0) / 0.4, 0.0, 1.0);
                float tclock = fract(pc.sky_color.w) / 0.49 * 64.0;
                vec3 st = star_field(sdir, star_sky_dir(sdir), px, tclock, cover);
                hdr_sky += st * (0.11 * star_k * night_k * edge_w * (1.0 - cla) * (1.0 - cla));
            }
        }
    }

    // Froxel volumetric fog (sun shafts / ground fog), after the aerial
    // perspective (fog is the nearer medium): object part to its depth,
    // sky part over the full fog range.
    if (!uw && pc.tone.y > 0.0) {
        if (obj_w > 0.0) {
            vec4 fo = fog_at(uvp, min(obj_dist, pc.tone.y));
            hdr_obj = hdr_obj * fo.a + fo.rgb * obj_w;
        }
        if (edge_w > 0.0) {
            vec4 fsk = fog_at(uvp, pc.tone.y);
            hdr_sky = hdr_sky * fsk.a + fsk.rgb * edge_w;
            // (2026-12-11, a story scene's low sun - lens_fx.cpp moon_misc.z, `look sun_disc`: the disc through the haze.
            //  The froxel haze is one medium out to its far end and took the low sun's disc whole - a glow and no sun. Real
            //  haze in front of a sun 3 degrees up leaves a reddened disc that can be looked at: that share of the disc
            //  atmo_sky drew is given back here, after the haze, with its limb darkened.)
            if (lfx.moon_misc.z > 0.0 && pc.atmo.x > 0.5 && lfx.sun_true.w < 0.5) {
                vec3  sdir = normalize(pc.sun_dir.xyz);
                float c = dot(view_ray(uvp), sdir);
                float disc = smoothstep(0.99996, 0.999985, c);
                if (disc > 0.0) {
                    float mu = clamp((c - 0.99996) / (1.0 - 0.99996), 0.0, 1.0);          // (0 at the limb, 1 in the middle)
                    vec3  ts = textureLod(u_atmo_trans, trans_uv(pc.atmo.z, max(sdir.y, 0.0)), 0.0).rgb;
                    hdr_sky += ts * (disc * (0.55 + 0.45 * sqrt(mu)) * 60.0 * (1.0 - fsk.a) * lfx.moon_misc.z * edge_w) * atmo_sun_illum();
                }
            }
        }
    }
    hdr = hdr_obj + hdr_sky;
    // Rain on the lens: the drops' rims bend light away (darker), their tops catch a highlight.
    if (lens_spec + lens_rim > 0.0) {
        float hl = dot(hdr, vec3(0.2126, 0.7152, 0.0722));
        hdr = hdr * (1.0 - 0.45 * lens_rim) + vec3(lens_spec) * (1.5 * hl + 0.03);
    }

    // ---- Underwater ----
    // Water absorbs red within a few metres and green / blue more slowly,
    // and scatters the daylight coming down from the surface back at the
    // eye: everything fades into a blue-green veil with distance. On top:
    // caustics (the wave-focused sun pattern) on lit surfaces and soft
    // light shafts in the water itself.
    if (uw) {
        float cam_d = max(pc.brush_indicator.x, 0.0);
        float ut    = pc.brush_indicator.y;
        float turb  = max(pc.brush_indicator.z, 0.05);
        vec4  eh    = pc.inv_view_proj * vec4(uvp * 2.0 - 1.0, dz_buf(0.0), 1.0);
        vec3  eye   = eh.xyz / eh.w;
        vec3  dir   = view_ray(uvp);
        float dist  = (depth < 0.9999999) ? eye_dist(sample_uv, depth) : 600.0;
        float water_y = eye.y + cam_d;
        float t_surf = (dir.y > 1e-3) ? cam_d / dir.y : 1e9;      // where the ray leaves the water
        float dw = min(dist, t_surf);
        vec3  sun = normalize(pc.sun_dir.xyz);
        float sun_up = clamp(sun.y * 1.4, 0.0, 1.0);
        vec3  sunc = pc.sun_color.rgb * pc.sun_color.a;
        vec3  sig = vec3(0.30, 0.095, 0.060) * turb;              // extinction per metre
        vec2  sun_slope = sun.xz / max(sun.y, 0.25);
        if (depth < 0.9999999 && dist < t_surf) {
            vec3  P  = eye + dir * dist;
            float pd = max(water_y - P.y, 0.0);                    // depth of the surface point
            float c  = uw_caustic((P.xz + sun_slope * pd) * 0.42, ut * 0.9 + 23.0);
            float ck = sun_up * exp(-pd * 0.16) * exp(-dist * 0.05) * smoothstep(0.0, 0.25, pd);
            hdr *= 1.0 + (c * 2.4 - 0.30) * ck;
            hdr *= exp(-sig * pd * 0.5);                           // daylight filtered on the way down
        }
        // Veil: daylight scattered in the water column, dimmer the deeper
        // the eye is.
        vec3 amb = sunc * 0.22 * sun_up + pc.sky_color.rgb * 0.30;
        vec3 veil = vec3(0.07, 0.36, 0.44) * amb * exp(-sig * cam_d * 0.45);
        // Light shafts: the caustic pattern extruded down the sun direction.
        if (sun_up > 0.02) {
            float smax = min(dw, 22.0);
            float acc = 0.0;
            float jit = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
            for (int k = 0; k < 8; ++k) {
                float sk = smax * (float(k) + jit) / 8.0;
                vec3  q  = eye + dir * sk;
                float qd = max(water_y - q.y, 0.0);
                acc += uw_caustic((q.xz + sun_slope * qd) * 0.11, ut * 0.45 + 7.0) * exp(-qd * 0.10) * exp(-sk * 0.07);
            }
            veil *= 1.0 + acc * (1.0 / 8.0) * 3.0 * sun_up * clamp(smax / 6.0, 0.0, 1.0);
        }
        vec3 T = exp(-sig * dw);
        hdr = hdr * T + veil * (1.0 - T);
        // SUSPENDED SEDIMENT (2026-12-01, "marine snow"; brush_indicator.w -2 = off: VIBE_NO_SEA_LIFE):
        // motes fixed in the water, drifting with it and sinking slowly. The view ray crosses slabs
        // 0.45 m apart across the axis it runs most along (world-fixed planes, so the motes keep their
        // place as the eye moves); in each slab a cell of 0.32 m holds a mote by a hash - a speck of
        // 1 - 4 mm lit by the water's light (forward-scattered sun), soft at its pixel's footprint,
        // fogged by the water in front of it. The first 12 slabs (to ~5 m).
        if (pc.brush_indicator.w > -1.5) {
            vec3  drift = vec3(0.25 * sin(0.21 * ut), -0.012 * ut, 0.25 * cos(0.17 * ut + 1.0)) + vec3(0.06 * sin(0.9 * ut), 0.03 * sin(0.7 * ut + 2.0), 0.06 * cos(1.1 * ut));
            vec3  ad = abs(dir);
            int   ax = ad.x > ad.y ? (ad.x > ad.z ? 0 : 2) : (ad.y > ad.z ? 1 : 2);
            float dax = dir[ax];
            vec3  e0 = eye - drift;
            const float S = 0.45, C = 0.32;
            float first = dax > 0.0 ? (floor(e0[ax] / S) + 1.0) * S : (ceil(e0[ax] / S) - 1.0) * S;
            float pix = max(length(fwidth(dir)), 1e-5);                       // (the angle a pixel spans)
            float mote = 0.0;
            float hg = 1.0 + 1.6 * max(dot(dir, sun), 0.0);                    // (forward scattering: brighter looking toward the sun)
            for (int i = 0; i < 12; ++i) {
                float plane = first + sign(dax) * S * float(i);
                float tt = (plane - e0[ax]) / dax;
                if (tt > dw || tt <= 0.05) { if (tt > dw) break; continue; }
                vec3  q = e0 + dir * tt;
                vec2  uv2 = ax == 0 ? q.yz : (ax == 1 ? q.xz : q.xy);
                vec2  cid = floor(uv2 / C);
                vec3  hsh = fract(sin(vec3(dot(cid, vec2(127.1, 311.7)), dot(cid, vec2(269.5, 183.3)), dot(cid, vec2(419.2, 371.9))) + plane * 17.13) * 43758.5453);
                if (hsh.z > 0.38) continue;
                vec2  mp = (cid + 0.15 + 0.7 * hsh.xy) * C;
                float r  = 0.001 + 0.002 * hsh.z / 0.38;
                float d  = length(uv2 - mp);
                float fp = pix * tt * 0.7;
                float cov = (1.0 - smoothstep(r, r + fp, d)) * min(1.0, (r * r) / max(fp * fp, 1e-12));
                mote += cov * exp(-0.12 * tt);
            }
            vec3 mlight = (sunc * 0.25 * sun_up * hg + pc.sky_color.rgb * 0.25) * exp(-sig * cam_d * 0.5) * vec3(0.75, 0.95, 0.9);
            hdr += mlight * clamp(mote, 0.0, 1.0);
        }
        vec2 vq = uvp - 0.5;
        hdr *= 1.0 - 0.9 * dot(vq, vq);                            // mask-like vignette
    }

    // Screen-space sun shafts (crepuscular rays). 24 fixed taps along
    // the line from this pixel toward the sun's screen position; each
    // tap contributes the sun colour iff the tap is a sky pixel (depth
    // sentinel ≥ 0.99999). Geometry occluders along the line silhouette
    // the rays — the classic god-ray look. Cheap: 24 sky-gated depth
    // fetches, no extra colour samples. Gated on the user's sun_shaft
    // intensity slider (pc.sun_dir.w) and the sun being in front of the
    // camera (pc.sun_screen.z > 0.5 — same flag the lens-flare uses).
    // Runs BEFORE bloom so the brightened shaft pixels pick up bloom's
    // soft halo for free.
    // Gate on current pixel NOT being sky — without this the shaft
    // accumulation piles full sun-color on top of the sun itself when
    // the user looks into it (every tap is sky, occ saturates to 1).
    // Shafts are a "light streaks through silhouettes onto geometry"
    // effect; the sky already has its own sun disc + bloom + halo.
    if (pc.sun_dir.w > 0.001 && pc.sun_screen.z > 0.5 && depth < 0.9999999) {
        vec2  uv_here = gl_FragCoord.xy * pc.viewport.zw;
        vec2  uv_sun  = pc.sun_screen.xy;
        vec2  d_total = uv_here - uv_sun;
        const int   kN     = 24;
        const float kStep  = 1.0 / float(kN);
        const float kDecay = 0.94;
        vec2 d_step = d_total * kStep;
        // Per-pixel sub-step jitter. Without it the 24 fixed tap
        // positions visibly band into squares/stripes whenever the line
        // crosses small sky openings (castle windows): every pixel's
        // taps land in the same relative slots so the discretisation
        // shows. The hash offsets the starting position by ∈ [0, kStep),
        // turning the band pattern into per-pixel noise that TAA's
        // history blend integrates into smooth continuous rays.
        // (compose runs AFTER TAA, so nothing averages this: interleaved-
        // gradient noise instead of a sin-hash - structured, far less
        // visible as static grain.)
        float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
        vec2 uv_t   = uv_here - d_step * jitter;
        float w = 1.0;
        float occ = 0.0;
        for (int i = 0; i < kN; ++i) {
            uv_t -= d_step;
            float dz = dz_std(texture(history_depth, uv_t).r);
            if (dz >= 0.9999999) occ += w;
            w *= kDecay;
        }
        // Σ w_i = (1 − decay^N) / (1 − decay); divide so shaft ∈ [0,1].
        const float kNorm  = (1.0 - 0.2272278) / (1.0 - kDecay); // pow(0.94,24)≈0.227
        float shaft        = occ / kNorm;
        // Radial falloff away from the sun. Without it shafts wash the
        // whole frame uniformly whenever the sun is visible at all.
        float r            = length(d_total);
        float radial_fade  = exp(-r * 1.8);
        vec3 shaft_col     = pc.sun_color.rgb * pc.sun_color.a *
                             shaft * radial_fade * pc.sun_dir.w;
        // Silhouette pixels (filtered depth < far but partly sky) only get
        // their geometry fraction - no bright rim against the sun.
        // (weighted like a bilinear fetch: the depth is at render resolution,
        // and an unweighted 2x2 count showed as stair steps one render pixel
        // high along every outline against the sky)
        vec4 sg = dz_std(textureGather(history_depth, sample_uv, 0));   // (i0,j1)(i1,j1)(i1,j0)(i0,j0)
        vec2 sf = fract(sample_uv * vec2(textureSize(history_depth, 0)) - 0.5);
        vec4 sw = vec4((1.0 - sf.x) * sf.y, sf.x * sf.y, sf.x * (1.0 - sf.y), (1.0 - sf.x) * (1.0 - sf.y));
        shaft_col *= smoothstep(0.15, 0.85, dot(vec4(lessThan(sg, vec4(0.9999999))), sw));
        // A shaft is sunlight scattered by the AIR between the eye and the surface: none of it
        // lies in front of a leaf ten metres away. (2026-11-29: without this every crown seen
        // toward the sun wore a pale veil - "leaves greyish in front of blue sky".)
        shaft_col *= 1.0 - exp(-eye_dist(uv_here, depth) / 140.0);
        hdr += shaft_col;
    }

    // Bloom and lens flare apply on every pixel — including sky. Bloom is
    // one texture() fetch (no more 24-tap spiral); lens-flare early-outs on
    // "sun behind camera" so most non-flare frames exit cheap. Gating on
    // `!is_sky` here used to save fetches on the old shader, but it also
    // hard-cut the lantern's bloom at sky edges — looked like bloom was
    // drawn on the wall and stopped at the sky.
    if (pc.bloom_params.w > 0.5) {
        // No `+ 0.5`: gl_FragCoord.xy is already the pixel center (X.5, Y.5),
        // so `gl_FragCoord.xy * inv_size` is the pixel-center UV. The earlier
        // `+0.5` introduced a half-pixel offset that made bloom appear shifted
        // to the bottom-right of bright sources (= "objects' bloom looks
        // off-set top-left"). Linear sampling on the half-res bloom mip
        // upsamples cleanly with the correct UV.
        vec2 bloom_uv = gl_FragCoord.xy * pc.viewport.zw;
        vec3 bloom = texture(u_bloom, bloom_uv).rgb;
        // Bloom uses additive blending across 7 mip-up passes — each
        // pass adds another mip's contribution to the destination, so
        // the largest mip reads can sum to ~6 × (mip_count) per channel
        // (with the bloom-down cap at 6). Compose's `hdr += bloom *
        // strength` would then add ~8 per channel screen-wide on top
        // of the (TAA-bounded ≤16) hdr — ACES rolls that off to a
        // sky-tinted near-white wash that alternates with the normal
        // frame as RT GI samples land bright vs dim. Cap the bloom
        // contribution per pixel so the additive chain has a hard
        // ceiling regardless of how the chain accumulated.
        // (finite.glsl: min() hands a NaN back as the cap on some drivers - a glow - so by its bits)
        bloom = finite_clamp(bloom, 4.0);
        hdr += bloom * pc.bloom_params.x;
    }
    // Lens flare is gated at call-site too: even though lens_flare's
    // first line returns early when disabled, hoisting the test out of
    // the function avoids any driver inlining quirks and makes the
    // disabled-path absolutely free (no function-call setup, no register
    // pressure for the unused locals).
    if (pc.flare_params2.z >= 0.5 && pc.sun_screen.z >= 0.5) {
        vec2 flare_uv = gl_FragCoord.xy * pc.viewport.zw;
        hdr += lens_flare(flare_uv);
    }

    // Auto-exposure (eye adaptation). The smallest bloom mip is
    // textureLod-sampled at uv=(0.5, 0.5) — that pixel is roughly the
    // average of the bright-source signal across the screen, which
    // correlates with overall scene brightness (interiors low, open
    // sky high). Compute exposure = pow(target / avg, k) and scale hdr
    // before tonemap. Bloom and lens flare ride along since they're
    // already added; bright-outdoor bloom thus blooms HARDER once the
    // exposure has lifted to compensate for indoor darkness.
    //
    // sharpen_params.y carries auto_exposure_strength (0 = off, 1 =
    // full adaptation). 0.5 default is enough to get the "step out
    // into sun and squint" effect without flattening contrast.
    // (2026-11-26: the metering is a 256-bin histogram in exposure.comp - percentiles, sky
    // weighted 1 : 4, the dark-scene curve and the indoor term; see post_fx.cpp. The old
    // centre-weighted average and its 0.7 - 1.6 clamp are gone. Strength 0 = off: only the
    // manual compensation applies.)
    hdr *= pfx_exposure(pfx.d);

    // NaN / inf guard — any single corrupt pixel before tonemap (e.g. a
    // path-traced bounce that happened to land on a sun-disk halo and
    // compounded to inf) propagates through bloom, eventually painting
    // the whole frame and triggering surface flicker. Clamp finite
    // values defensively.
    hdr = finite_clamp(hdr, 64.0);       // (by its bits - finite.glsl)

    int tm = int(pc.tone.x + 0.5) & 7;
    vec3 mapped = tone_curve(hdr, tm, pfx.d.look.x, pfx_look_L(pfx.d), pfx.d.look.y);
    // Local tone mapping (exposure fusion, ltm_*.comp): the low-resolution guided fit of the
    // fused luma against this luma gives the gain for this pixel (post_fx.glsl).
    // (2026-11-30) The fit's coefficients are AVERAGED over a window before use - the guided
    // filter's second step (mean a, mean b), which was missing: neighbouring low-resolution
    // texels can fit very different slopes, and bilinear blending of those alone showed as
    // hard-edged rectangles of gain wherever the picture is bright and flat (lamp halos in fog
    // at night). Four bilinear taps one texel out on the diagonals = a 4x4 tent mean; the
    // slope is kept >= 0 (a negative one would invert local contrast).
    if (pfx.d.ltm.x > 0.0 && pfx.d.ltm2.y > 0.5) {
        // (2026-12-07, the edge-aware path: ltm_base.comp) the gain of the 4 x 4 nearest low-resolution texels, each by a tent
        // two texels wide and by how near its luma is to this pixel's - a sky pixel beside a dark roof takes the sky's gain.
        // (2 x 2 was too few: where all four held some of the edge, a sky pixel took their gain - darker squares by the twigs)
        vec2 lsz = vec2(textureSize(u_ltm, 0));
        vec2 st = gl_FragCoord.xy * pc.viewport.zw * lsz - 0.5;
        ivec2 i0 = ivec2(floor(st)) - 1; vec2 fr = st - vec2(i0);
        // (the pixel's brightness as the tone mapping's texels saw it - the history, exposed, in stops (ltm_base.comp) - not the
        //  colour here, which compose has hazed, bloomed and flared since: by that the texels were matched wrongly, in blocks)
        vec3 lsrc = textureLod(history_color, gl_FragCoord.xy * pc.viewport.zw, 0.0).rgb;
        if (pfx.d.expo3.z < 0.5 && depth >= 0.9999999) lsrc = vec3(pfx.d.expo3.y);      // (ltm_lum.comp: the sky not in the history)
        float lp = log2(max(dot(clamp(lsrc, vec3(0.0), vec3(64.0)), vec3(0.2126, 0.7152, 0.0722)) * pfx_exposure(pfx.d), 1e-5)), gs = 0.0, ws = 0.0;
        for (int k = 0; k < 16; ++k) {
            ivec2 o = ivec2(k & 3, k >> 2);
            vec2 q = texelFetch(u_ltm, clamp(i0 + o, ivec2(0), ivec2(lsz) - 1), 0).xy;
            vec2 dd = max(2.0 - abs(fr - vec2(o)), 0.0);
            float dl = (q.y - lp) / 0.4;      // (0.4 of a stop)
            float wq = dd.x * dd.y * (exp(-0.5 * dl * dl) + 1e-4);
            gs += wq * q.x; ws += wq;
        }
        mapped = pfx_ltm_apply_gain(mapped, gs / max(ws, 1e-6), pfx.d.ltm.x);
    } else if (pfx.d.ltm.x > 0.0) {
        vec2 luv = gl_FragCoord.xy * pc.viewport.zw;
        vec2 lt = 1.0 / vec2(textureSize(u_ltm, 0));
        vec2 lab = 0.25 * (textureLod(u_ltm, luv + vec2(-lt.x, -lt.y), 0.0).xy + textureLod(u_ltm, luv + vec2(lt.x, -lt.y), 0.0).xy
                         + textureLod(u_ltm, luv + vec2(-lt.x,  lt.y), 0.0).xy + textureLod(u_ltm, luv + vec2(lt.x,  lt.y), 0.0).xy);
        lab.x = max(lab.x, 0.0);
        mapped = pfx_ltm_apply(mapped, lab, pfx.d.ltm.x);
    }
    // Tone controls applied post-tonemap, pre-sRGB. Order: brightness
    // (linear scale) -> contrast (pivot around 0.5) -> gamma curve.
    float brightness = max(pc.sharpen_params.w, 0.001);
    float contrast   = max(pc.sharpen_params.z, 0.001);
    float gamma_v    = max(pc.sun_screen.w,    0.001);
    mapped *= brightness;
    mapped = clamp((mapped - 0.5) * contrast + 0.5, 0.0, 1.0);
    mapped = pow(mapped, vec3(1.0 / gamma_v));

    // ---- Colour grading (display-linear). Controls are packed four 6-bit
    // values per float in pc.viewport.xy (see frame.cpp). ----
    vec4 gA, gB;
    {
        float a = pc.viewport.x, b = pc.viewport.y;
        gA = vec4(mod(a, 64.0), mod(floor(a / 64.0), 64.0), mod(floor(a / 4096.0), 64.0), floor(a / 262144.0));
        gB = vec4(mod(b, 64.0), mod(floor(b / 64.0), 64.0), mod(floor(b / 4096.0), 64.0), floor(b / 262144.0));
    }
    float g_temp  = gA.x / 62.0 * 2.0 - 1.0;
    float g_sat   = gA.y / 62.0 * 2.0;
    float g_vib   = gA.z / 62.0;
    float g_frame = gA.w;
    float g_split = gB.x / 62.0, g_grain = gB.y / 62.0, g_vig = gB.z / 62.0;
    {
        const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
        // White balance: scale red against blue, luminance preserved.
        vec3 wb = vec3(1.0 + 0.16 * g_temp, 1.0, 1.0 - 0.20 * g_temp);
        mapped *= wb / dot(wb, kL);
        // Split toning: cool shadows, warm highlights (the classic film look).
        float Y = dot(mapped, kL);
        vec3 sh = vec3(0.90, 1.00, 1.10), hi = vec3(1.08, 1.00, 0.88);
        vec3 tone = mix(sh / dot(sh, kL), hi / dot(hi, kL), smoothstep(0.15, 0.75, Y));
        mapped *= mix(vec3(1.0), tone, g_split);
        // Saturation, then vibrance (lifts muted colours, leaves vivid ones).
        Y = dot(mapped, kL);
        mapped = mix(vec3(Y), mapped, g_sat);
        float mx = max(mapped.r, max(mapped.g, mapped.b)), mn = min(mapped.r, min(mapped.g, mapped.b));
        float cs = (mx - mn) / max(mx, 1e-4);
        mapped = mix(vec3(Y), mapped, 1.0 + g_vib * (1.0 - cs) * 0.8);
        mapped = clamp(mapped, 0.0, 1.0);
    }

    // Brush size indicator. Drawn in tonemapped LDR (post-aces) so the
    // ring colour reads the same in any lighting. Reconstruct this
    // pixel's world position from its depth value, compare its world
    // XZ distance to the brush radius, and tint pixels within a thin
    // band on either side of the radius. Skipped for background
    // pixels (depth ≈ 1) so the ring doesn't draw on the sky.
    if (pc.brush_indicator.w > 0.5 && depth < 0.9999999) {
        vec2 uv = gl_FragCoord.xy * pc.viewport.zw;
        // NDC for this pixel - same convention as view_ray(): the
        // projection already carries the Vulkan Y flip, so ndc.y = 2uv-1
        // (the old 1-2uv mirrored the ring). Vulkan z range is [0,1].
        vec4 ndc = vec4(uv * 2.0 - 1.0, dz_buf(depth), 1.0);
        vec4 wp_h = pc.inv_view_proj * ndc;
        vec3 world = wp_h.xyz / wp_h.w;
        float d = length(world.xz - pc.brush_indicator.xy);
        float radius   = pc.brush_indicator.z;
        float ring_w   = max(0.04, radius * 0.025);
        // Smooth triangular band around the radius — fully tinted at
        // |d - radius| = 0, falling off to 0 at |d - radius| = ring_w.
        float band = 1.0 - clamp(abs(d - radius) / ring_w, 0.0, 1.0);
        // Soft inner fill so the brush footprint reads at a glance —
        // 8% strength inside the ring; ring itself is the bright edge.
        float fill = (d < radius) ? 0.08 : 0.0;
        vec3 ring_color = vec3(0.2, 0.95, 1.0);   // cyan, reads on any terrain
        mapped = mix(mapped, ring_color, clamp(band * 0.85 + fill, 0.0, 1.0));
    }

    // Subtle cinematic vignette. Radial darkening from screen centre —
    // ~8% drop at the corners, zero through the centre 60% of the frame.
    // Cheap (1 length, 1 smoothstep) and always on; deliberately mild so
    // it reads as atmosphere not as a black border.
    {
        vec2 ndc = gl_FragCoord.xy * pc.viewport.zw * 2.0 - 1.0;
        float r  = length(ndc);
        float vig = 1.0 - 0.60 * g_vig * smoothstep(0.6, 1.4, r);
        mapped *= vig;
    }

    // Output dither. Triangular distribution (the sum of two uniform
    // randoms, +-1 LSB): unlike a +-0.5 LSB uniform dither it leaves no
    // stripes of alternately noisy and clean pixels along the quantisation
    // steps of a dark gradient. Independent per colour channel (no coloured
    // bands), white rather than interleaved-gradient noise (that one has a
    // visible diagonal weave in near-black areas), and re-seeded every
    // frame so the eye averages it away.
    // Colour-blind filter (accessibility setting): a 3x3 matrix in display-linear (post_fx.glsl).
    if (pfx.d.look.w > 0.5) mapped = pfx_colorblind(mapped, int(pfx.d.look.w + 0.5));
    vec3 dith;
    {
        uvec2 dp = uvec2(gl_FragCoord.xy);
        uint ds = dp.x * 1973u + dp.y * 9277u + uint(fract(pc.sky_color.w) * 131072.0) * 26699u;
        vec3 a, b;
        ds = ds * 747796405u + 2891336453u; ds = ((ds >> ((ds >> 28u) + 4u)) ^ ds) * 277803737u; a.x = float((ds >> 22u) ^ ds) / 4294967295.0;
        ds = ds * 747796405u + 2891336453u; ds = ((ds >> ((ds >> 28u) + 4u)) ^ ds) * 277803737u; b.x = float((ds >> 22u) ^ ds) / 4294967295.0;
        ds = ds * 747796405u + 2891336453u; ds = ((ds >> ((ds >> 28u) + 4u)) ^ ds) * 277803737u; a.y = float((ds >> 22u) ^ ds) / 4294967295.0;
        ds = ds * 747796405u + 2891336453u; ds = ((ds >> ((ds >> 28u) + 4u)) ^ ds) * 277803737u; b.y = float((ds >> 22u) ^ ds) / 4294967295.0;
        ds = ds * 747796405u + 2891336453u; ds = ((ds >> ((ds >> 28u) + 4u)) ^ ds) * 277803737u; a.z = float((ds >> 22u) ^ ds) / 4294967295.0;
        ds = ds * 747796405u + 2891336453u; ds = ((ds >> ((ds >> 28u) + 4u)) ^ ds) * 277803737u; b.z = float((ds >> 22u) ^ ds) / 4294967295.0;
        dith = a + b - 1.0;                       // -1 .. 1, triangular
        // Film grain: one more triangular random (same for the three channels).
        // Its size is set in PERCEPTUAL terms and converted to linear with the
        // slope of the display curve at this brightness: strongest in the
        // midtones, fading to nothing in black and white. (It used to be a
        // fixed linear amount with a floor, which the display encoding blew
        // up in the shadows: black areas came out as coarse noise several
        // steps tall.)
        if (g_grain > 0.0) {
            float ga, gb;
            ds = ds * 747796405u + 2891336453u; ds = ((ds >> ((ds >> 28u) + 4u)) ^ ds) * 277803737u; ga = float((ds >> 22u) ^ ds) / 4294967295.0;
            ds = ds * 747796405u + 2891336453u; ds = ((ds >> ((ds >> 28u) + 4u)) ^ ds) * 277803737u; gb = float((ds >> 22u) ^ ds) / 4294967295.0;
            float Yg = clamp(dot(mapped, vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
            float e = pow(Yg, 0.4545);                                   // perceptual brightness
            float shape = 4.0 * e * (1.0 - e) * 0.85 + 0.15 * smoothstep(0.0, 0.12, e) * (1.0 - smoothstep(0.9, 1.0, e));
            float slope = 2.2 * pow(max(Yg, 1e-5), 0.5455);              // d(linear) / d(perceptual)
            mapped = max(mapped + (ga + gb - 1.0) * g_grain * 0.035 * shape * slope, vec3(0.0));
        }
    }
    if (pc.tone.z > 0.0) {
        // HDR10 output. `mapped` is the SDR display-linear image (same
        // look as SDR); expand only its highlights toward the display
        // peak with y / (1 - a*y^4) on luminance (slope 1 and identity
        // through the midtones, f(1) = peak / paper), then BT.709 ->
        // BT.2020, scale to nits and PQ-encode (SMPTE ST 2084).
        float P = max(pc.tone.w / pc.tone.z, 1.0);
        float Y = dot(mapped, vec3(0.2126, 0.7152, 0.0722));
        float y = clamp(Y, 0.0, 1.0);
        float y4 = y * y; y4 *= y4;
        float Yh = y / max(1.0 - (1.0 - 1.0 / P) * y4, 1.0 / P);
        vec3 lin = mapped * (Yh / max(Y, 1e-5));
        const mat3 to2020 = mat3(0.6274, 0.0691, 0.0164,
                                 0.3293, 0.9195, 0.0880,
                                 0.0433, 0.0114, 0.8956);
        vec3 nits = max(to2020 * lin, vec3(0.0)) * pc.tone.z;
        vec3 Lp = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(0.1593017578125));
        vec3 pq = pow((0.8359375 + 18.8515625 * Lp) / (1.0 + 18.6875 * Lp),
                      vec3(78.84375));
        outColor = vec4(pq + dith / 1023.0, 1.0);
        return;
    }
    // 8-bit output: dithered after encoding so dark gradients don't band.
    vec3 enc = to_srgb(mapped);
    enc += dith / 255.0;
    outColor = vec4(enc, 1.0);
}
#endif  // SKY_FILL
