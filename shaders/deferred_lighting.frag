#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require
#ifdef VIBE_LP_POSFETCH
#extension GL_EXT_ray_tracing_position_fetch : require
#endif
#include "depth_conv.glsl"

// Deferred lighting pass (Phases 3-6 of the deferred-render migration).
//
// Reads gbuffer0 (albedo + material_id), gbuffer1 (octahedral normal +
// roughness + metallic), depth, the scene UBO + TLAS, and the
// sun-shadow map. Computes the same shading cube.frag's forward path
// produces:
//   - Sun direct (Lambert + half-Lambert wrap)
//   - PCSS-style variable-cone soft shadow via inline RT
//   - RTAO short-ray ambient occlusion
//   - Sky-vis-attenuated ambient + sky bounce
//   - Material-id branching (stone, wood, metal, terrain, grass, voxel)
//   - Per-light point-light loop (lanterns + muzzle flash)
//
// ReSTIR temporal-reservoir GI is the Phase 7 follow-on; the rest of
// the lighting is here. compose.frag picks scene_color (forward) vs
// staging_color (deferred) via the deferred_lighting_active_ runtime
// toggle.

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 23) uniform sampler2D u_cloud_shadow;   // sunlight through the cloud layer (clouds.comp)
#define CLOUD_SHADOW_MAP u_cloud_shadow
#include "scene_ubo.glsl"
#include "road_sheen.glsl"      // what asphalt mirrors: the ground's road and a mesh's asphalt (material 16) alike
float road_rough_to_gloss_d(float r) { return clamp((0.70 - r) / 0.45, 0.0, 1.0); }      // (road_mesh.glsl road_gloss_to_rough, back)
#include "sun_horizon.glsl"
layout(set = 0, binding = 24) uniform sampler2D u_skyview;       // the sky-view LUT (ground_haze.glsl: what the haze fades into)
// The sky in a direction, as the ground's shader reads it (terrain_raymarch.frag sample_sky_atmosphere - KEEP IN
// STEP): for asphalt on a mesh, which is lit as the ground's road (the wet road's mirror, the bounce of an open road).
vec3 road_sky(vec3 d) {
    if (scene.atmo_params.x > 0.5) {
        vec3  s = normalize(scene.sun_direction.xyz);
        float e = asin(clamp(d.y, -1.0, 1.0)) / 1.5707963;
        float az = (dot(d.xz, d.xz) > 1e-8 && dot(s.xz, s.xz) > 1e-8) ? acos(clamp(dot(normalize(d.xz), normalize(s.xz)), -1.0, 1.0)) : 0.0;
        return textureLod(u_skyview, vec2(az / 3.14159265, 0.5 + 0.5 * sign(e) * sqrt(abs(e))), 0.0).rgb * scene.sun_color.rgb * (scene.sun_color.a * scene.atmo_params.y);
    }
    return mix(scene.sky_color.rgb * 0.55 + scene.sun_color.rgb * 0.10, scene.sky_color.rgb, sqrt(clamp(d.y, 0.0, 1.0)));
}
#include "ground_haze.glsl"
#include "sandstone_region.glsl"   // where the white sandstone is: the bounce off its sand ground (sand_ground)
#include "contact_shadow.glsl"
layout(set = 0, binding = 20) uniform sampler2D u_sun_horizon;   // far-mountain sun shadow
layout(set = 0, binding = 21) uniform sampler2D u_lawn_height;   // baked terrain height (blade roots)
layout(set = 0, binding = 22) uniform sampler2D u_grass_mask;    // where the lawn grows
#include "grass_blades.glsl"
#include "ground_decals.glsl"   // deferred box decals with height-aware blending (binding 30: ground_fx.cpp)

layout(set = 0, binding = 1) uniform accelerationStructureEXT topLevelAS;
layout(set = 0, binding = 2) uniform sampler2D u_gbuffer0;
layout(set = 0, binding = 3) uniform sampler2D u_gbuffer1;
layout(set = 0, binding = 4) uniform sampler2D u_depth;
layout(set = 0, binding = 5) uniform sampler2D u_sun_shadow;
// scene_color from the forward pass — used at sky pixels (depth=1) and
// at pixels that aren't covered by the G-buffer write (particles,
// decals, projectiles, anything drawn after cube.frag without a
// G-buffer output). Lets the deferred path pass them through unmodified
// instead of overwriting with reconstructed sky.
layout(set = 0, binding = 6) uniform sampler2D u_scene_color;
// Baked terrain shadow texture — cube.frag uses this to put castle
// shadows on the terrain plateau. It's a 2048m-wide top-down texture
// of the shadow factor sampled at vWorldPos.xz / 2048 + 0.5. Only
// sampled when material_id == 3 (terrain receiver).
layout(set = 0, binding = 7) uniform sampler2D u_terrain_shadow;
// Raw GI image cube.frag writes (material-aware multi-bounce path-trace
// via the materials buffer + voxel marcher). Sampling it lets the
// deferred shader use a HIGHER-QUALITY GI than its own 4-ray loop can
// produce. The image is in VK_IMAGE_LAYOUT_GENERAL (storage layout)
// when cube.frag runs imageStore; sampler2D reads from GENERAL are
// permitted by the spec for STORAGE+SAMPLED images.
layout(set = 0, binding = 8) uniform sampler2D u_svgf_gi;

// GI temporal-denoise history ping-pong (AAA GI denoiser). .rgb =
// accumulated raw GI irradiance (pre-gi_strength), .a = sample count M.
// Frame parity picks read/write slots; the 2-frame fence overlap makes
// per-frame barriers unnecessary (same contract as cube.frag's pair).
layout(set = 0, binding = 9,  rgba16f) uniform image2D u_gi_hist0;
layout(set = 0, binding = 10, rgba16f) uniform image2D u_gi_hist1;
// Per-pixel screen-space motion (current_uv - prev_uv) from the world
// pass — includes DYNAMIC OBJECT motion that camera reprojection can't
// see. The GI accumulator shortens history on/near moving pixels.
layout(set = 0, binding = 11) uniform sampler2D u_motion;
// Fast (3-frame EMA) GI luminance history — the ReBLUR/Lumen anti-lag
// pattern. When it diverges from the slow accumulator, the LIGHTING
// changed (e.g. a crate's shadow moved off a floor pixel, where no
// motion vector exists): rescale the slow history to the fast
// luminance and shorten it. Negative = no history yet.
layout(set = 0, binding = 12, r16f) uniform image2D u_gi_fast0;
layout(set = 0, binding = 13, r16f) uniform image2D u_gi_fast1;
// Small-object sun shadow map (flowers / ferns / clutter rocks only).
layout(set = 0, binding = 14) uniform sampler2DArray u_clutter_shadow;   // layer 0 = 64 m, 1 = 16 m near
// Terrain aux bake: .g = horizon sky visibility (same texture cube.frag
// binding 26 reads) - valley floors see less sky dome.
layout(set = 0, binding = 15) uniform sampler2D u_terrain_aux;

layout(push_constant) uniform PC {
    mat4 inv_vp;
    // Previous frame's view-proj — reprojects world_pos into last
    // frame's screen for the GI history fetch.
    mat4 prev_vp;
    // Per-frame point lights. .xyz = world position, .w = radius (m).
    // Per-light colour comes in light_colors with .a = intensity. Up to
    // 4 active lights — overflow lights drop. Inactive slots set radius
    // to 0 so the early-out gate culls them at no cost.
    vec4 light_pos[4];
    vec4 light_col[4];
} pc;

// Procedural sky — verbatim port of cube.frag's sample_sky so deferred
// sky pixels match the forward output exactly.
vec3 sample_sky(vec3 dir) {
    vec3 L = normalize(scene.sun_direction.xyz);
    float up = clamp(dir.y, 0.0, 1.0);
    vec3 horizon = scene.sky_color.rgb * 0.55 + scene.sun_color.rgb * 0.10;
    vec3 zenith  = scene.sky_color.rgb;
    vec3 sky = mix(horizon, zenith, sqrt(up));
    float h1 = max(dot(dir, L), 0.0);
    float h2 = h1 * h1;
    float h4 = h2 * h2;
    float halo = h4 * h4;
    sky += scene.sun_color.rgb * scene.sun_color.a * 0.08 * halo;
    return sky;
}

#include "light_vis_common.glsl"   // octa_decode; the visibility pass's rules (which pixels are lit here, the records of light_vis.comp)

// Inline-RT any-hit shadow ray. Mask parameter selects which BLAS
// instances participate: 0x01 = brushes (default), 0x02 = terrain-only
// shadow casters (cube.frag uses 0x02 when receiver is_terrain_pre so
// castle walls don't shadow the open terrain plateau). 0xFF = both.
layout(set = 0, binding = 19) uniform sampler2D u_leaf_atlas;
#define LEAF_ATLAS u_leaf_atlas
#include "dl_rays.glsl"      // the leaf cards' cut-out, any_hit / closest_hit, pcg3d / rand, kVogel
#define WX_RAYS
#include "weather_surface.glsl"      // weather on surfaces over time: wetness, streams, the ray up (wx_*)

// ---- True colour at a bounce / reflection hit (scene.lp_flags bit 8; light_port.cpp) ----
// The TLAS instances' materials table (rt.cpp: three vec4 a slot, the slot is the instance's
// custom index; the merged static castle carries a sentinel and its brush is primitive / 12),
// and the albedo textures, read at their smallest mip for a texture's mean colour.
struct LpMaterial { vec4 color; vec4 emissive; vec4 tex; };
layout(set = 0, binding = 25, std430) readonly buffer LpMaterials { LpMaterial lp_mats[]; };
// Every local light near the player and its grid of cell lists (lights.cpp; scene.lp_flags bit 16):
// binding 26.
#define VL_SET 0
#define VL_BINDING 26
#define VL_REUSE_BINDING 31          // (the light tree's neighbour reuse: last frame's picks - lights.cpp light_reuse_buffer)
#include "light_list.glsl"
#define LP_TEX_COUNT 60
layout(set = 0, binding = 27) uniform sampler2D u_lp_albedo[LP_TEX_COUNT];
vec3 lp_hit_albedo(vec3 guess) {
    if ((scene.lp_flags.x & 8) == 0 || g_rq_inst < 0 || g_rq_inst == scene.lp_flags.z) return guess;   // (the ground: the guess - its colour is the terrain shader's)
    int idx = (g_rq_inst == 0xFFFFFF) ? g_rq_prim / 12 : g_rq_inst;
    LpMaterial m = lp_mats[idx];
    vec3 c = m.color.rgb;
    int ti = int(m.tex.x + 0.5);
    if (m.tex.x >= 0.0 && ti < LP_TEX_COUNT) c *= textureLod(u_lp_albedo[nonuniformEXT(ti)], vec2(0.5), 14.0).rgb;
    return clamp(c, vec3(0.0), vec3(0.95));
}
vec3 lp_hit_normal(vec3 dir) {
    return ((scene.lp_flags.x & 8) != 0 && g_rq_ng_ok) ? g_rq_ng : -dir;
}
// A self-lit hit (the table's colour.a: rt.cpp's full_emissive - a sign, a lamp's lens, a lit window band):
// its light as cube.frag draws it, colour x its texture's mean + emissive, unlit. False: a lit surface.
bool lp_hit_glow(out vec3 rad) {
    rad = vec3(0.0);
    if ((scene.lp_flags.x & 8) == 0 || g_rq_inst < 0 || g_rq_inst == scene.lp_flags.z) return false;
    LpMaterial m = lp_mats[(g_rq_inst == 0xFFFFFF) ? g_rq_prim / 12 : g_rq_inst];
    if (m.color.a < 0.5) return false;
    vec3 c = m.color.rgb;
    int ti = int(m.tex.x + 0.5);
    if (m.tex.x >= 0.0 && ti < LP_TEX_COUNT) c *= textureLod(u_lp_albedo[nonuniformEXT(ti)], vec2(0.5), 14.0).rgb;
    rad = c + m.emissive.rgb;
    return true;
}


// ---------------------------------------------------------------
//  World-space radiance cache (SHaRC-style hash grid, see
//  radiance_cache.cpp). Cell size doubles every octave of camera
//  distance from 0.5 m; 6 buckets per cell by dominant normal axis.
// ---------------------------------------------------------------
#define IC_BIND_KEYS 16
#define IC_BIND_ACC  17
#define IC_BIND_RES  18
#define IC_SALT 977u
#include "irradiance_cache.glsl"      // the buffers, rc_pcg, and the irradiance entries (ic_lookup / ic_store)
// The cache round of 2026-12-03: switches in scene.lp_flags.x (light_port.cpp gi_cache_bits; settings
// gi_cache_*; VIBE_GI_OPT=<bits 1 2 4 8 16>, VIBE_GI_DEBUG=1 / 2 leaves only / 3 all but leaves).
const int kGiDbg = 65536;          // the picture of who traces (below, g_gi_dbg)
const int kGiBlocks = 131072;      // the tracing share by 8 x 8 blocks in turn (ic_feeds_block)
const int kGiFeed1 = 262144;       // a pixel that traces only to feed a settled cell takes one ray
const int kGiCoarse = 524288;      // coarse cells stand in for a cell without a value
const int kGiEarly = 1048576;      // a cell whose samples agree is used from 8 samples on
const int kGiLeafCoarse = 2097152; // a leaf's cell is one level coarser
const int kGiDbgLeaf = 4194304, kGiDbgSolid = 8388608;
const int kGiFar = 256;            // the cache is asked to 1600 m, not 400
// (bit 512: the GROUND's bounce light takes the cache too - terrain_rm_main_gi.glsl, 2026-12-04)
const int kGiCalm = 8192;          // only a calm cell is fed at the long period (bits 24..30), the others one frame in 17
// Who traces bounce rays, and why (VIBE_GI_DEBUG): green = the cell's value, no ray; blue = the
// cell's value, and this pixel traces to feed it; cyan = a coarse cell's value, no ray; violet =
// a coarse cell's value, traces; red = traces, no entry for its cell; yellow = traces, the cell
// has too few samples; magenta = traces, the cell was not fed for 4 s; orange = traces, the
// cache is not asked (off, or beyond 400 m). Grey = no bounce rays here (ground, sky, self-lit).
vec3 g_gi_dbg = vec3(0.04);
int rc_axis(vec3 n) {
    vec3 a = abs(n);
    if (a.x >= a.y && a.x >= a.z) return n.x > 0.0 ? 0 : 1;
    if (a.y >= a.z) return n.y > 0.0 ? 2 : 3;
    return n.z > 0.0 ? 4 : 5;
}
// Returns the (slot hash, check key) pair for a surface point.
uvec2 rc_hash(vec3 p, vec3 n) {
    int ax = rc_axis(n);
    vec3 an = vec3(0.0);
    an[ax >> 1] = (ax & 1) == 0 ? 1.0 : -1.0;
    float d = distance(p, scene.camera_pos.xyz);
    int lvl = clamp(int(floor(log2(max(d, 1.0) / 8.0))) + 1, 0, 9);
    float cell = 0.5 * exp2(float(lvl));
    ivec3 ip = ivec3(floor((p + an * 0.05) / cell));
    uint h = rc_pcg(uint(ip.x) + rc_pcg(uint(ip.y) + rc_pcg(uint(ip.z) +
             rc_pcg(uint(lvl * 8 + ax)))));
    uint k = (rc_pcg(h ^ 0x9E3779B9u) & ~3u) | 1u;      // (bit 0: never 0; bit 1: 0 = radiance, 1 = irradiance - rc_resolve.comp)
    return uvec2(h, k);
}
void rc_store(vec3 p, vec3 n, vec3 radiance) {
    uvec2 hk = rc_hash(p, n);
    for (int i = 0; i < kRcProbe; ++i) {
        uint s = (hk.x + uint(i)) & (kRcEntries - 1u);
        uint prev = atomicCompSwap(rc_keys[s], 0u, hk.y);
        if (prev == 0u || prev == hk.y) {
            uvec3 q = uvec3(clamp(radiance, vec3(0.0), vec3(64.0)) * 256.0 + 0.5);
            atomicAdd(rc_acc[2u * s].x, q.x);
            atomicAdd(rc_acc[2u * s].y, q.y);
            atomicAdd(rc_acc[2u * s].z, q.z);
            atomicAdd(rc_acc[2u * s].w, 1u);
            return;
        }
    }
}
bool rc_lookup(vec3 p, vec3 n, out vec3 radiance) {
    uvec2 hk = rc_hash(p, n);
    for (int i = 0; i < kRcProbe; ++i) {
        uint s = (hk.x + uint(i)) & (kRcEntries - 1u);
        if (rc_keys[s] == hk.y) {
            vec4 r = rc_res[2u * s];
            // valid = resolved at least once and seen within ~4 s
            if (r.w > 0.5 && r.w < 240.0) { radiance = r.rgb; return true; }
            return false;
        }
    }
    return false;
}

bool closest_hit(vec3 origin, vec3 dir, float t_max, out float out_t) {
    return closest_hit_m(origin, dir, t_max, 0x01u, out_t);
}

// ---- Screen march before the hardware ray (scene.lp_flags bit 32; light_port.cpp) ----
// The reference game marches 16 steps over the depth picture before it traces a ray; where the
// march hits, the light there is last frame's lit picture at that point. What the traced
// scene lacks - grass, small plants, the screen-space-displaced relief - shows in reflections
// and bounce light that way, and the ray is saved. The march skips its first 3 pixels (the
// surface it starts on) and a hit must lie in front of the march by less than 1.5 steps'
// change of depth (+ 1 % of the distance).
// ---- Light thrown up by the water: reflected caustics (water_sim.cpp's cascades, binding 29) ----
// The reference game splats them: from every sunlit water pixel it reflects (and refracts) the sun
// at the water's normal, marches the ray against the depth buffer and adds energy where it lands
// (half resolution, quarter rate, a temporal resolve). Here they are GATHERED where they land:
// a surface above water facing down or sideways (a bridge's arch and piers, a quay or the castle's
// wall by the lake, a boulder) is lit by the sun's mirror image in the water at the point W where
// the reflected ray toward it leaves the surface - no splat, no atomics, no loss where the water is
// off the screen (under an arch looking up). The waves' curvature focuses it: the light reaching
// a point is 1 / |det(I - 2 t Hessian(h))| (t: the way from the water up to the point; the
// reflected ray tilts by twice the slope), so it lies in moving lines and patches. Its strength:
// the Fresnel of the sun's incidence (F0 0.02) x the sun x the receiver's cosine, faded over the
// reference's range of 8 m ((1 - (t/8)^4)), in the sun's shadow at W (one ray) and the cloud's.
// Strongest on calm, sunny water near the surface. VIBE_NO_REFL_CAUSTICS=1: off.
layout(set = 0, binding = 29) uniform sampler2DArray u_ww_grad;
#define WW_GRAD u_ww_grad
#include "water_waves.glsl"
vec3 refl_caustic(vec3 P, vec3 N, vec3 L) {
    if (scene.water_flags.y < 0.5 || scene.water_params.x < 0.5 || L.y < 0.06 || scene.water_fft.x < 0.5) return vec3(0.0);
    vec3  R = vec3(-L.x, L.y, -L.z);                 // the sun's light off level water
    float cosr = dot(N, -R);
    if (cosr <= 0.02) return vec3(0.0);
    float wy = scene.water_params.y;
    float hgt = P.y - wy;
    if (hgt < 0.03 || hgt > 24.0 * R.y) return vec3(0.0);      // (24 m, not the reference's 8 - its range serves its screen march; light reflected off level water does not fade with distance. The stone bridge's arch crowns stand ~10 m over the river: 15 - 20 m along the reflected ray at an afternoon sun - with 8, then 14, the debug view showed the pier faces lit and the arches dark)
    float t = hgt / R.y;
    vec3  W = P - R * t;
    vec2  uv = W.xz / 2048.0 + 0.5;
    if (any(lessThan(uv, vec2(0.001))) || any(greaterThan(uv, vec2(0.999)))) return vec3(0.0);     // (the home tile's ground only: the lakes, the river)
    float depth = wy - textureLod(u_lawn_height, uv, 0.0).r;
    if (depth < 0.08) return vec3(0.0);
    // the cascades a stretch of river or lake has (water_waves.glsl ww_fetch_w), never quite still
    float amp = 0.30 + 0.35 * smoothstep(2.0, 10.0, scene.water_wind.z);
    vec4  w = ww_fetch_w(60.0) * amp * vec4(0.0, 1.0, 1.0, 0.0);      // (the 13.7 and 4.4 m cascades: the shortest would alias over metres)
    const float e = 0.06;
    const vec2 gx = vec2(0.01, 0.0), gy = vec2(0.0, 0.01);
    vec2  s0 = ww_fft_slope(W.xz, gx, gy, w).xy;
    vec2  sx = ww_fft_slope(W.xz + vec2(e, 0.0), gx, gy, w).xy;
    vec2  sz = ww_fft_slope(W.xz + vec2(0.0, e), gx, gy, w).xy;
    mat2  Hs = mat2((sx - s0) / e, (sz - s0) / e);
    mat2  J = mat2(1.0) - 2.0 * t * Hs;
    float I = min(1.0 / max(abs(determinant(J)), 0.12), 5.0);
    // (the weight: the reference's splat energy 0.96 - 0.96 (1 - N.L)^2, x 0.25 - with the bare Fresnel
    //  of level water (3 - 4 % at an afternoon sun) the pattern did not show even on a shaded face)
    float F = max(0.02 + 0.98 * pow(1.0 - L.y, 5.0), 0.25 * (0.96 - 0.96 * (1.0 - L.y) * (1.0 - L.y)));
    float fade = 1.0 - pow(clamp(t / 24.0, 0.0, 1.0), 4.0);
    float vis = cloud_shadow(W) * scene.water_sun.x * (any_hit(W + vec3(0.0, 0.05, 0.0), L, 200.0) ? 0.0 : 1.0);
    return scene.sun_color.rgb * scene.sun_color.a * (F * cosr * I * fade * vis * smoothstep(0.08, 0.4, depth));
}
layout(set = 0, binding = 28) uniform sampler2D u_lp_prev_lit;
bool lp_screen_march(vec3 ro, vec3 rd, float len, float jit, out vec3 rad) {
    rad = vec3(0.0);
    vec4 c0 = scene.lp_vp * vec4(ro, 1.0);
    vec4 c1 = scene.lp_vp * vec4(ro + rd * len, 1.0);
    const float kNear = 0.06;
    if (c0.w < kNear) return false;
    if (c1.w < kNear) c1 = mix(c0, c1, (c0.w - kNear) / (c0.w - c1.w));
    vec2 sz = vec2(textureSize(u_depth, 0));
    vec2 s0 = (c0.xy / c0.w * 0.5 + 0.5) * sz;
    const int kSteps = 16;
    float thick = abs(c1.w - c0.w) * (1.5 / float(kSteps)) + 0.01 * c0.w;
    for (int i = 0; i < kSteps; ++i) {
        float t = (float(i) + jit) / float(kSteps);
        vec4 c = mix(c0, c1, t);
        vec2 uv = (c.xy / c.w) * 0.5 + 0.5;
        if (uv.x <= 0.0 || uv.y <= 0.0 || uv.x >= 1.0 || uv.y >= 1.0) return false;
        if (distance(uv * sz, s0) < 3.0) continue;
        float zs = dz_std(texelFetch(u_depth, ivec2(uv * sz), 0).r);
        if (zs >= 0.9999999) continue;
        float dz = c.w - lp_view_depth(zs);
        if (dz > 0.0 && dz < thick) {
            vec4 w4 = pc.inv_vp * vec4(uv * 2.0 - 1.0, dz_buf(zs), 1.0);
            vec4 pp = pc.prev_vp * vec4(w4.xyz / w4.w, 1.0);
            if (pp.w < 1e-3) return false;
            vec2 puv = (pp.xy / pp.w) * 0.5 + 0.5;
            // (2026-12-12: what was hit may move on its own - a bus's seat seen from inside the bus: where its motion vector
            //  says it was, not where that point of the world was)
            vec2 hmv = texelFetch(u_motion, ivec2(uv * sz), 0).rg;
            if (hmv != vec2(0.0)) puv = uv - hmv - scene.restir_params.zw;
            if (puv.x <= 0.0 || puv.y <= 0.0 || puv.x >= 1.0 || puv.y >= 1.0) return false;
            rad = min(textureLod(u_lp_prev_lit, puv, 0.0).rgb, vec3(64.0));
            return true;
        }
    }
    return false;
}


// Per-pixel deterministic noise — matches cube.frag's ign+rand pair so
// the deferred shader picks the SAME Vogel disk rotations and shadow
// sample sequences as the forward path. Different hash functions =
// different shadow values per pixel = scene 3 / 7 pixel-level drift.
float ign(vec2 p) {
    return fract(52.9829189 * fract(0.06711056 * p.x + 0.00583715 * p.y));
}
// ---- Physically based specular (GGX / Smith / Schlick) ----
const float kPI = 3.14159265;
float d_ggx(float NoH, float a) {               // a = roughness^2
    float a2 = a * a;
    float d = NoH * NoH * (a2 - 1.0) + 1.0;
    return a2 / (kPI * d * d + 1e-7);
}
float v_smith_ggx_correlated(float NoV, float NoL, float a) {   // Heitz 2014 (Hammon approx)
    return 0.5 / max(NoL * (NoV * (1.0 - a) + a) + NoV * (NoL * (1.0 - a) + a), 1e-5);
}
vec3 f_schlick(vec3 f0, float VoH) {
    float f = pow(1.0 - VoH, 5.0);
    return f0 + (1.0 - f0) * f;
}
// Split-sum environment BRDF, analytic fit (Karis 2014 "mobile").
vec2 env_brdf_approx(float NoV, float r) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 rr = r * c0 + c1;
    float a004 = min(rr.x * rr.x, exp2(-9.28 * NoV)) * rr.x + rr.y;
    return vec2(-1.04, 1.04) * a004 + rr.zw;
}
// Specular occlusion from diffuse AO (Lagarde & de Rousiers 2014).
float spec_occlusion(float NoV, float ao, float r) {
    return clamp(pow(NoV + ao, exp2(-16.0 * r - 1.0)) - 1.0 + ao, 0.0, 1.0);
}
#include "people_light.glsl"   // people close up: hair strands, cloth sheen (and people_gbuf.glsl: what gbuffer1.b holds for them)
#include "people_caps.glsl"    // people's capsules: the shade people give (engine/people_caps.h)
#include "people_ao.glsl"      // people's fine occlusion from the depth picture (round two, 2026-12-07)
#include "metal_finish_light.glsl"   // brushed metal (material 15): the anisotropic lobe about the brush's direction

// Distance-LOD sample reducer — same as cube.frag's lod_samples. Close
// pixels get the full requested count; far pixels collapse toward 1.
int lod_samples(int requested, float dist) {
    float lod_t = clamp((dist - scene.rt_lod.x) /
                        max(0.001, scene.rt_lod.y - scene.rt_lod.x), 0.0, 1.0);
    int n = int(round(mix(float(requested), 1.0, lod_t)));
    return max(1, n);
}
// Back-compat shim for the remaining hash12() callsites (GI, AO). Maps
// vec2 to a deterministic float via the same rand machinery so the
// random stream is consistent throughout the shader.
float hash12(vec2 p) {
    return rand(uvec3(uint(p.x), uint(p.y), 0u));
}
#include "dl_vis.glsl"       // the sun's shadow and the occlusion rays (shared with the visibility pass, light_vis.comp)

// THE VISIBILITY PASS (2026-12-05; light_vis.comp, vk_engine/render/light_vis.cpp; scene.lp_flags kLvOn): the sun's
// shadow and the occlusion rays of this pixel were traced before this pass - over the screen tiles that hold lit
// pixels, and at the quarter rate (kLvQuarter) for one pixel of each 2 x 2 a frame, joined up to every pixel by
// light_vis_join.comp. This pass stays at one run a pixel: its histories, its light reuse and its cache feeds are
// stored per pixel as before. A pixel without a record (-1) traces here, as it always did.
// Two pairs of pictures: at the quarter rate this frame's and last frame's take turns (kLvSet1).
layout(set = 0, binding = 33, rgba16f) uniform readonly image2D u_lv_a0;
layout(set = 0, binding = 34, rgba16f) uniform readonly image2D u_lv_b0;
layout(set = 0, binding = 35, rgba16f) uniform readonly image2D u_lv_a1;
layout(set = 0, binding = 36, rgba16f) uniform readonly image2D u_lv_b1;
bool lv_fetch(ivec2 px, out vec4 a, out vec4 b) {
    a = vec4(-1.0); b = vec4(0.0);
    if ((scene.lp_flags.x & kLvOn) == 0) return false;
    if ((scene.lp_flags.x & kLvSet1) != 0) { a = imageLoad(u_lv_a1, px); b = imageLoad(u_lv_b1, px); }
    else                                   { a = imageLoad(u_lv_a0, px); b = imageLoad(u_lv_b0, px); }
    return a.y >= 0.0;
}
// THE LAMPS' PICK (2026-12-05; light_vis_pick.comp): at the quarter rate the local lights are chosen (the light
// tree's walk, the sprites' sum, the neighbour reuse) for one pixel of each 2 x 2 a frame. A pixel takes the choice
// of the most alike of this frame's four traced pixels round it (lv_sel_w: depth and normal; near before far) and
// traces the lights' shadow rays itself, as before. None alike enough: it chooses for itself, as before.
layout(set = 0, binding = 42, rgba16f) uniform readonly image2D u_lv_raw_k;      // the traced pixels' view depth, frame, normal
layout(set = 0, binding = 43, rgba32ui) uniform readonly uimage2D u_lv_sel;     // their choice of lights
layout(set = 0, binding = 44, rgba16f) uniform readonly image2D u_lv_spr;       // their light sprites' sum
bool lv_sel_take(ivec2 px, vec3 world_pos, vec3 N, bool leafy, out int sh_i[4], out float sh_w[4], out int n, out vec3 spr) {
    sh_i = int[4](-1, -1, -1, -1); sh_w = float[4](1.0, 1.0, 1.0, 1.0); n = 0; spr = vec3(0.0);
    if ((scene.lp_flags.x & kLvQuarter) == 0) return false;
    int   frame = scene.rt_flags.w;
    ivec2 size = ivec2(scene.viewport.xy + 0.5);
    float key = (scene.lp_vp * vec4(world_pos, 1.0)).w;
    ivec2 q0 = lv_base(px, frame);
    ivec2 best = ivec2(-1); float bw = 0.0;
    vec3  spr_c[4]; float spr_wt[4], spr_l[4];
    for (int i = 0; i < 4; ++i) {
        ivec2 c = q0 + ivec2(i & 1, i >> 1) * 2;
        spr_wt[i] = 0.0; spr_l[i] = 0.0; spr_c[i] = vec3(0.0);
        if (c.x < 0 || c.y < 0 || c.x >= size.x || c.y >= size.y) continue;
        vec4 ck = imageLoad(u_lv_raw_k, c);
        if (!(ck.x > 0.0) || int(ck.y + 0.5) != (frame & 63)) continue;
        float w = lv_sel_w(lv_join_w(key, ck.x, leafy ? 1.0 : dot(lv_unoct(ck.zw), N)), vec2(c - px));
        if (w > bw) { bw = w; best = c; }
        spr_wt[i] = w;
        if (w > 0.0) { spr_c[i] = imageLoad(u_lv_spr, c).rgb; spr_l[i] = dot(spr_c[i], vec3(0.2126, 0.7152, 0.0722)); }
    }
    if (best.x < 0) return false;
    uvec4 r = imageLoad(u_lv_sel, best);
    if (!lv_sel_now(r.z, frame)) return false;
    n = lv_sel_count(r.z);
    int nl = vl_reg[vl_region()].head2.x;
    for (int k = 0; k < 4; ++k) {
        int id = lv_sel_id(k < 2 ? r.x : r.y, k & 1);
        if (k < n && (id < 0 || id >= nl)) return false;      // (never so: a record of another frame's list)
        sh_i[k] = id;
    }
    // (the pick of the rest: its weight was made for the traced pixel's surface - the record holds it times the
    //  light's target value there; here it is divided by the target value at this pixel, capped as vl_select caps it)
    int pk = lv_sel_pick(r.z);
    if (pk >= 0 && pk < 4) {
        float ph = vl_weight(vl_light(sh_i[pk]), world_pos, N, normalize(scene.camera_pos.xyz - world_pos));
        sh_w[pk] = ph > 0.0 ? min(uintBitsToFloat(r.w) / ph, kVlPickCap) : 0.0;
    }
    // (the light sprites' sum: the join of the alike samples round the pixel, not the one sample's. The sum is drawn
    //  by cluster - a far group of windows by one of them, scaled up -, and one sample's draw over its 2 x 2 was noise
    //  in blocks, which the denoiser kept as detail. Diffuse, unshadowed light: the join of four is the same light.)
    //  A sample far brighter than the others (lv_spr_outlier) is a rare draw scaled up: under Ray Reconstruction it
    //  stood as a speck the size of the join on the station's ceiling at night. It is left out.
    int   drop = lv_spr_outlier(spr_l, spr_wt);
    vec3  spr_s = vec3(0.0); float spr_w = 0.0;
    for (int i = 0; i < 4; ++i) if (i != drop) { spr_s += spr_c[i] * spr_wt[i]; spr_w += spr_wt[i]; }
    spr = spr_s / max(spr_w, 1e-6);
    return true;
}

// THE LAMPS' SHADOW, FILTERED (2026-12-10 "lampvis"; render/lamp_denoise.cpp, shaders/lamp_shadow_dn.comp). Each lamp's
// shadow here is ONE ray a pixel to a random point of the lamp - in a half shade, and where the picture has had no time to
// settle (motion, a surface just come into view), a stipple of hit and miss that the upscaler kept. This pass leaves, per
// pixel, the lamps' diffuse light before their shadow rays (U) and the part those rays took away (E); the filter after it
// averages E / U over the alike pixels round it and over frames (reprojected), and puts the pixel's lamp light back as
// U x (1 - that share). Only the shadow is filtered: the lamps' light, the albedo and the highlights stay this pixel's own.
// x: E.rg, y: E.b U.r, z: U.gb (halves), w: the diffuse albedo x what the haze and fog leave of it (unorm8 rgb) + the frame & 255.
// A dummy 8 x 8 picture is bound while the filter is off (VIBE_LAMP_DN=0): nothing is written then.
layout(set = 0, binding = 45, rgba32ui) uniform writeonly uimage2D u_ld_aux;

void dl_main() {
    vec2 uv = vUv;
    // seed_base — matches cube.frag exactly (FragCoord int + frame & 7
    // in z slot). All shadow + GI + AO ray jitters derive from this
    // seed via rand() so deferred lighting picks the same Vogel disk
    // rotations cube.frag picks at the same pixel.
    uvec3 seed_base = uvec3(uint(gl_FragCoord.x),
                            uint(gl_FragCoord.y),
                            uint(scene.rt_flags.w) & 7u);
    // Frame-STABLE seed for shadows + AO (no temporal accumulator backs
    // them, so per-frame seed cycling reads as flicker — same split as
    // cube.frag). GI keeps frame-varying seeds; its accumulator below
    // needs them to converge.
    uvec3 seed_stable = uvec3(uint(gl_FragCoord.x),
                              uint(gl_FragCoord.y), 0u);
    float z = dz_std(texture(u_depth, uv).r);
    // World-pos / view-direction reconstruction from depth + inverse-VP.
    vec2 ndc = uv * 2.0 - 1.0;
    // Sky / depth-cleared pixels — forward's compose pass samples an
    // equirect skybox texture we don't have bound in the deferred
    // descriptor set. Pass scene_color through so the forward sky path
    // wins at depth=1, matching cube.frag's behaviour exactly.
    if (z >= 0.9999999) {
        // Clear-colour sky pixels get the frame sky colour instead (compose
        // subtracts the same value via pc.sky_color before adding the real
        // sky): any DLSS colour-vs-alpha mismatch at silhouettes then
        // scales (sky - ~sky) instead of (sky - light-blue clear), which
        // left dotted dark pixels along every edge against the sky.
        vec3 sc = texture(u_scene_color, uv).rgb;
        if (all(lessThan(abs(sc - vec3(0.55, 0.72, 0.95)), vec3(0.004))))
            sc = scene.sky_color.rgb;
        {   // flashlight beam against the sky
            vec4 wfar = pc.inv_vp * vec4(ndc, dz_buf(1.0), 1.0);
            vec3 rd_sky = normalize(wfar.xyz / wfar.w - scene.camera_pos.xyz);
            sc += flashlight_beam(scene.camera_pos.xyz, rd_sky, 1.0e6,
                                  hash12(gl_FragCoord.xy + vec2(float(scene.rt_flags.w & 63) * 7.31, 3.7)));
        }
        outColor = vec4(sc, 1.0);
        return;
    }
    vec4 clip = vec4(ndc, dz_buf(z), 1.0);
    vec4 world4 = pc.inv_vp * clip;
    vec3 world_pos = world4.xyz / world4.w;

    // G-buffer reads.
    vec4 g0 = texture(u_gbuffer0, uv);
    vec4 g1 = texture(u_gbuffer1, uv);
    vec3 albedo = g0.rgb;
    int  material_id = int(g0.a * 255.0 + 0.5);
    // PEOPLE LOOKED FLAT (2026-12-01, the owner: "is lighting on the NPCs and our character nice? I find them
    // a bit flat" - and then "find at least 10 points to improve on ... all of them"). What was found, and
    // what each became (marked PEOPLE-1 .. 8 below; the surface's own detail: people.glsl):
    //   1 under a roof or in shade the ambient light had no direction: a body was one shade all over
    //   2 nothing where a foot meets the floor: figures stood pasted on
    //   3 the occlusion rays reach 10 cm: a crease, not an armpit or the neck under a chin
    //   4 only the six nearest bodies are in the ray-traced scene (now ten: vk_engine.h kRtBodies)
    //   5 skin in shade far brighter than what stands round it (people.glsl: its albedo)
    //   6 no light along a figure's edge to lift it off what is behind
    //   7 blotches with hard edges on faces: the sun's ray started 1.5 cm off the DRAWN face and hit
    //     the coarser copy of the body that is traced
    //   8 no light in the eyes out of the sun
    bool person = material_id == 4 || material_id == 9 || material_id == 10 || material_id == 11 || material_id == kPeoplePlain;      // (18: brow and lash cards, teeth - people_gbuf.glsl)
    float people_shade = 1.0;      // (PEOPLE-2: the shade of who stands here, on the floor)
    // (VIBE_PEOPLE_FLAT=1 - scene.people_info.y - people lit as before all of this, to compare and to measure)
    bool pfx = person && scene.people_info.y < 0.5;
    // (ROUND TWO, 2026-12-07 evening - PEOPLE2-1 .. below: fine occlusion, a lamp's shade by the capsules, the finish
    //  of skin / cloth / leather / hair. VIBE_OLD_PEOPLE_LIGHT=1 - people_info.y 0.25 - as after round one, to compare)
    bool p2 = scene.people_info.y < 0.125;
    vec3 N = octa_decode(g1.xy);
    // gbuffer1.b: terrain = POM relief sun visibility, else roughness.
    // gbuffer1.a (2 bits): 1 = foliage, 2/3 = metal, 0 = dielectric.
    float relief_vis = (material_id == 3) ? g1.b : 1.0;
    bool  leafy     = g1.a > 0.83;                          // leaves / needles
    bool  foliage   = leafy || (g1.a > 0.17 && g1.a < 0.5);  // + bark / rocks of the vegetation
    bool  bark      = foliage && !leafy;                    // trunks, branches, rocks: solid
    // VIBE_RM_SKIP bit 536870912: the G-buffer's material as a colour (r = bit 0, g = bit 1,
    // b = bit 2 of the id, +0.15 grey for 8 and up; leaves add 0.4 blue) - what a pixel is.
    if ((int(scene.globe_info.w) & 1610612736) == 536870912) {
        vec3 mc = vec3(float(material_id & 1), float((material_id >> 1) & 1), float((material_id >> 2) & 1)) * 0.6
                + vec3(0.15 * float(material_id >> 3)) + (leafy ? vec3(0.0, 0.0, 0.4) : vec3(0.0));
        outColor = vec4(mc, 1.0);
        return;
    }
    float metallic  = (g1.a > 0.5 && g1.a < 0.83) ? 1.0 : 0.0;
    float roughness = (material_id == 3)
        // terrain: snow / wet-ish rock smoother than soil and grass
        ? mix(0.92, 0.48, smoothstep(0.45, 0.75, dot(g0.rgb, vec3(0.333))))
        : clamp(g1.b, 0.05, 1.0);
    // People (people_gbuf.glsl): for hair .b is the strand's direction, for the eye its occlusion;
    // their roughness is fixed.
    vec3  hair_T = vec3(0.0, -1.0, 0.0);
    float eye_ao = 1.0;
    if (material_id == 9)  { hair_T = people_tangent_decode(N, g1.b); roughness = kPeopleHairRough; }
    if (material_id == 10) { eye_ao = g1.b; roughness = kPeopleCorneaRough; }
    if (material_id == 17) { eye_ao = g1.b; roughness = kPeopleMouthRough; }      // (the mouth's inside: its occlusion, as the eye's)
    float skin_spec = 0.5;      // (skin, 4: the specular x cavity beside its roughness - people_gbuf.glsl people_skin_pack)
    vec3  skin_spec_lit = vec3(0.0);      // (skin: the highlights of the sun, the lamps and the place, kept out of the light under the skin - "THE SKIN'S HIGHLIGHT" at the end)
    float cloth_lost = 0.0;               // (cloth: the light its shadow rays kept off, irradiance luminance - "CLOTH'S SHADOW, FILTERED" at the end)
    if (material_id == 4) { people_skin_unpack(g1.b, roughness, skin_spec); roughness = max(roughness, 0.05); }
    if (material_id == 15) roughness = bm_setup(N, g1.b);      // (brushed metal: metal_finish_light.glsl)
    // ASPHALT ON A MESH (16; road_mesh.glsl, cube.frag): lit as the road the ground draws - Lambert, and what
    // asphalt mirrors of the sun and the sky by road_sheen (the ground's own formula) in place of the plain highlight.
    bool  road_mesh = material_id == 16;
    // CAR PAINT (2026-12-01; cube.frag writes it, jeep.cpp picks the finish): two layers. On top a clear coat
    // (F0 0.04, roughness cc_r - 0.06 clean, lower wet, higher dusty or scratched; its strength cc_k falls as it
    // roughens), which takes the single reflection ray below (sharp mirror of the sky, the buildings, the other
    // cars, by Fresnel: strong at grazing angles, faint head-on) and a tight sun / lamp highlight. Under it the
    // paint: diffuse plus a broad lobe - solid (12) roughness 0.5, metallic flakes (13) 0.36 with a share of the
    // colour in its F0, darker toward grazing angles and the flakes' glints in the sun.
    // (no switch of its own: VIBE_TEST_PAINT_MATTE / _GLOSS in jeep.cpp choose the NPC cars' finish).
    bool  cpaint = material_id == 12 || material_id == 13;
    float cc_r = 0.06, cc_k = 0.0, cc_flake = 0.0;
    if (cpaint) {
        int cc_code = int(g1.b * 1023.0 + 0.5);
        cc_r = max(float(cc_code >> 5) / 31.0, 0.025);
        cc_flake = float(cc_code & 31) / 31.0;
        roughness = material_id == 13 ? 0.36 : 0.5;
    }
    // DECALS (ground_decals.glsl): moss, damp, dirt, oil, litter, cracks, mud, the gun's marks -
    // projected onto what the G-buffer holds, the surface's high points poking through. On the
    // raymarched ground (material 8, lit already) they tint the lit colour instead (gd_tint).
    vec3 gd_tint = vec3(1.0);
    if (gfx.dec.w > 0.5) {
        if (material_id == 8) {
            vec3 a8 = vec3(0.2), n8 = vec3(0.0, 1.0, 0.0);
            float r8 = 0.9, h8 = g1.b > 0.69 ? clamp((g1.b - 0.7) / 0.3, 0.0, 1.0) : 0.3;
            if (gfx_decals_apply(world_pos, ivec2(gl_FragCoord.xy), a8, n8, r8, h8) > 0.0) gd_tint = a8 / 0.2;
        } else if (cpaint) {      // (car paint: mud or dust on it dulls the coat as much as it roughens the paint)
            float r0 = roughness;
            gfx_decals_apply(world_pos, ivec2(gl_FragCoord.xy), albedo, N, roughness, 0.4);
            cc_r = max(cc_r, cc_r + (roughness - r0) * 1.5);
        } else if (material_id == 1 || material_id == 3 || material_id == 16) {
            gfx_decals_apply(world_pos, ivec2(gl_FragCoord.xy), albedo, N, roughness, 0.2 + 0.55 * smoothstep(0.15, 0.7, dot(albedo, vec3(0.333))));      // (a mesh: the brighter faces of its stones stand out)
        }
    }
    // Rain: wet surfaces are darker (water fills the pores, light is
    // trapped) and much smoother (a film of water). Mostly on faces the
    // rain can reach; leaves just get glossier.
    // WEATHER OVER TIME (2026-12-01; weather_surface.glsl, engine/weather_surface.h): the wetness is
    // the film the rain left less what has dried since, at the surface's own rate (porous and
    // upright faster, smooth slower, under a crown slower) and - once the sun's shadow is known,
    // below ("weather: the sun's share") - faster in the sun. Skin only takes a sheen, hair darkens.
    // Heavy rain runs down steep faces in streams.
    vec3  wx_alb0 = albedo;
    float wx_r0 = roughness, wx_scale = 0.0, wx_rt = 1.0, wx_st = 0.0, wx_sc = 0.0, wx_car = -1.0;
    float road_wetk = 0.0, road_open = 0.0;      // (asphalt on a mesh: how wet, how open to the rain - the wet road is made after the lighting, as the ground's)
    bool  wx_on = false;
    {
        float wx_d = distance(world_pos, scene.camera_pos.xyz);
        bool  wet_here = scene.weather.x > 0.01 && !scene_sheltered(world_pos);       // (dry under a listed roof)
        // Winter: snow on what faces up - roofs, wall tops, branches, stones.
        // (not on the player's own arms and gun: they are within a metre of the eye - they came out white)
        float sc = wx_d < 1.3 ? 0.0 : snow_cover(N, world_pos);
        // (2026-11-28, the owner: "in winter many inside places are white". Snow kept off only the listed
        //  shelters (scene_sheltered: the station, the airfield); every other roof - the office, the castle's
        //  halls, bridges, the mart's canopy - had snow on the floor under it. One ray straight up: if
        //  anything solid is over the surface within 40 m, no snow and no rain fell on it. Under a tree's
        //  crown less of either does, as in a real wood. Rain: within 150 m only.)
        // (a car carries its own wetness - wet out in the rain, drying under a roof and as it drives:
        //  jeep.cpp car_weather_tick; car_wet_at -1 = not on a listed car)
        wx_car = car_wet_at(world_pos);
        if (wx_car >= 0.0) wet_here = wx_car > 0.003;
        float canopy = 0.0;
        if (sc > 0.001 || (wet_here && wx_d < 150.0 && wx_car < 0.0)) {
            canopy = wx_sky_cover(world_pos + N * 0.05 + vec3(0.0, 0.05, 0.0));
            if (canopy >= 1.0) { sc = 0.0; wet_here = false; }
            sc *= 1.0 - canopy;
        }
        if (wet_here) {
            wx_on = true;
            float up = mix(0.35, 1.0, smoothstep(-0.2, 0.6, N.y));
            wx_scale = up * (1.0 - 0.6 * canopy);                     // (less rain gets under a crown ...)
            wx_rt = wx_rate(roughness, N) * (leafy ? 1.3 : 1.0) * (metallic > 0.5 ? 0.8 : 1.0) * mix(1.0, 0.45, canopy);   // (... and it dries slower there)
            vec3 tilt;
            wx_st = wx_streams(world_pos, N, scene.water_params.w, wx_d * 1.2 * scene.viewport.w, tilt) * (1.0 - canopy);
            if (wx_car >= 0.0) wx_st *= wx_car * step(0.03, scene.weather_b.w);      // (on a car: only while it rains on it)
            if (wx_st > 0.001) N = normalize(N + tilt * wx_st);
        }
        if (material_id == 16) { wx_rt = 1.2 * mix(1.0, 0.45, canopy); road_open = wet_here ? 1.0 - canopy : 0.0; }      // (the ground's own rate for a road: terrain_rm_main_gi.glsl wx_rain)
        wx_sc = sc;
    }
    // (the look of the weather on the surface, from its dry albedo / roughness: wet k, then snow)
    #define WX_LOOK(wk_) { \
        float wk__ = max((wk_), wx_st); \
        if (material_id == 4)      { albedo *= mix(1.0, 0.94, wk__); roughness = mix(roughness, min(roughness, 0.22), wk__); } \
        else if (material_id == 9) { albedo *= mix(1.0, 0.55, wk__); roughness = mix(roughness, min(roughness, 0.25), wk__); } \
        else if (material_id == 16) { road_wetk = wk__; }      /* (asphalt on a mesh: the roughness channel holds the road's gloss - a lower one made the sheen BRIGHTER when wet; the wet road is made after the lighting, A WET ROAD below) */ \
        else if (cpaint) { albedo *= mix(1.0, 0.93, wk__); cc_r = mix(cc_r, 0.025, wk__); }      /* (car paint: water on the coat makes it glossier still; the paint under it is sealed) */ \
        else { if (!leafy && metallic < 0.5) albedo *= mix(1.0, 0.58, wk__); \
               roughness = mix(roughness, min(roughness, wx_st > 0.3 ? 0.06 : 0.16), wk__ * 0.85); } \
        if (wx_sc > 0.001) { albedo = mix(albedo, vec3(0.86, 0.89, 0.93), wx_sc * (leafy ? 0.75 : 1.0)); roughness = mix(roughness, 0.8, wx_sc); cc_r = mix(cc_r, 0.8, wx_sc); } }
    if (wx_on || wx_sc > 0.001) WX_LOOK(wx_on ? (wx_car >= 0.0 ? wx_car : wx_wet(wx_rt, 0.5)) * wx_scale : 0.0)

    // Pre-shaded materials (5..8 = brush / voxel / water / raymarched
    // terrain) write LIT colour directly into scene_color in the
    // forward pass. G-buffer0 is R8G8B8A8_UNORM so its alpha=material_id
    // round-trips, but HDR colour clamps to [0,1] — sampling it here
    // would dim every bright pixel and break tonemap parity. Sample
    // scene_color instead so HDR is preserved bit-perfect.
    //
    // material_id 0 fall-through also reaches u_scene_color: that's
    // particles / decals / grass / viewmodel — anything drawn AFTER
    // cube.frag without G-buffer outputs. Those pixels need the forward
    // colour, not a re-shade of the geometry behind them.
    //
    // Albedo dot-product guard: alpha-discarded grass / cube.frag's
    // emissive early-return / depth-prepass rejected fragments all leave
    // gbuffer0 at the (0,0,0,0) clear. Without the dot() guard those
    // pixels classify as material_id 1 (cleared bytes round to mat 0
    // when alpha=0; but R8G8B8A8 quantisation can also produce
    // alpha=1/255 for some interpolated cases), and the lighting block
    // multiplies by zero albedo and emits true black. Treat near-zero
    // albedo as "no real gbuffer write here" and pass scene_color.
    if (!lv_lit_material(material_id) ||          // (9 hair, 10 an eye, 11 cloth, 17 the mouth's inside, 18 brows / lashes / teeth: lit here - people.glsl; 12, 13 car paint; 14 a road sign's face)
        dot(g0.rgb, vec3(1.0)) < 1e-4) {
        // alpha 0 = geometry: carries exact sky COVERAGE through DLSS
        // (sky pixels keep 1, FX multiply it down to transmittance).
        // (pre-lit terrain / emissive: only the flashlight beam in front of it is added)
        vec3 pre_to = world_pos - scene.camera_pos.xyz;
        float pre_d = length(pre_to);
        vec3 pre_beam = flashlight_beam(scene.camera_pos.xyz, pre_to / max(pre_d, 1e-3), pre_d,
                                        hash12(gl_FragCoord.xy + vec2(float(scene.rt_flags.w & 63) * 7.31, 3.7)));
        vec3 pre_c = texture(u_scene_color, uv).rgb * gd_tint;
        // A self-lit surface (5: the tower's window panes, lamps, a far card's windows) fades into the
        // same air as everything lit here (ground_haze, below). It had none: from a kilometre the
        // tower's panes kept their colour while its frames and the land round it were hazed - a
        // speckle of the haze's colour on a dark facade (2026-12-01; possible since there is one
        // haze: ground_haze.glsl ground_haze_ext).
        if (material_id == 5 && dot(g0.rgb, vec3(1.0)) >= 1e-4)
            pre_c = ((int(scene.globe_info.w) & 402653184) == 402653184)          // (VIBE_RM_SKIP=402653184: the haze's own colour - it must match the sky behind)
                  ? ground_haze_colour(pre_to / max(pre_d, 1e-3), normalize(scene.sun_direction.xyz))
                  : ground_haze(pre_c, pre_d, pre_to / max(pre_d, 1e-3), normalize(scene.sun_direction.xyz));
        if ((scene.lp_flags.x & kGiDbg) != 0) pre_c = vec3(0.25 * dot(pre_c, vec3(0.2126, 0.7152, 0.0722)));
        outColor = vec4(pre_c + pre_beam, 0.0);
        return;
    }

    // "Simplest shading": the colour, and nothing else. (alpha 0 = geometry, as above)
    if (FLAT_OBJECTS) { outColor = vec4(albedo * flat_light(), 0.0); return; }

    vec3 cam_pos = scene.camera_pos.xyz;
    vec3 view_vec = cam_pos - world_pos;
    float cam_dist = length(view_vec);
    // Depth-reconstruction error grows ~quadratically with distance (D32F,
    // near 0.05 / far 1500: ~10 cm at 200 m). Ray origins rebuilt from
    // depth then sit INSIDE the surface and every shadow / AO / GI ray
    // self-hits -> distant props and castle went near-black. Pull all ray
    // origins back toward the camera by the expected error.
    // (the ray origin pulled back toward the eye, the surface's own normal from the depth picture and the
    //  grain of the shadow / occlusion jitter: dl_vis.glsl dl_surface - one text with the visibility pass)
    DlSurf dls = dl_surface(uv, gl_FragCoord.xy, z, world_pos, N, material_id, foliage, leafy, bark, pfx);
    vec4 lv_a, lv_b;      // (the visibility pass's record of this pixel, if it has one)
    bool lv_got = lv_fetch(ivec2(gl_FragCoord.xy), lv_a, lv_b);
    vec3 wp_safe = dls.wp_safe;
    vec3 Ng = dls.Ng;
    seed_stable = dls.seed;

    // ---------------------------------------------------------------
    //  Sun direct
    // ---------------------------------------------------------------
    // sun_direction is the direction FROM the surface TO the sun (UP for
    // an overhead sun), per cube.frag convention. Lambert ndl is then
    // dot(N, L), NOT dot(N, -L). The original deferred shader had the
    // sign flipped: ndl ended up negative on floor-facing pixels, the
    // double-sided fallback flipped N downward, and the subsequent
    // shadow rays fired AWAY from the sun (into the ground) — they
    // missed real occluders and shadow stayed at 0, leaking direct sun
    // into deep interior pixels. That was the dominant scene 3 brightness
    // gap (8.3% SAD, 50% over reference). Match cube.frag exactly.
    vec3 L = normalize(scene.sun_direction.xyz);
    float ndl_raw = dot(N, L);
    float ndl = max(ndl_raw, 0.0);

    // PCSS-style soft shadow. Mirrors cube.frag's:
    //   1. Blocker search: N rays in a wide cone, take avg t.
    //   2. Penumbra estimate proportional to avg_t × softness.
    //   3. Stratified shadow rays in the size-adapted cone.
    // Cull mask: terrain receivers use 0x02 (terrain-only casters) so
    // brushes/castle don't shadow the open plateau — cube.frag's same
    // rule. Brushes/dyn props use 0x01.
    uint shadow_mask = (material_id == 3) ? 0x02u : 0x01u;
    float shadow = 0.0;
    // Leaf-coloured sun (scene.lp_flags bit 4): the hue of what the leaves on the way let through.
    bool lp_tint = (scene.lp_flags.x & 4) != 0 && scene.season.w <= 0.02;
    vec3 sun_tint = vec3(1.0), sun_vis3 = vec3(0.0);
    // Leaves are lit with wrap + transmission (below), so they need the
    // sun visibility on their far side as well.
    const float kLeafWrap = 0.5;
    bool shadow_on = scene.rt_flags.x != 0 &&
                     scene.rt_params.w > 1e-3 &&
                     (ndl_raw > 0.04 || leafy || ((material_id == 4 || material_id == 9) && ndl_raw > -0.2));      // (skin, hair: the band their wrap lights - dl_vis.glsl SKIN_BAND_RAY)
    if (shadow_on) {
        if (lv_got && lv_a.x >= 0.0) {      // (traced by the visibility pass)
            shadow = lv_a.x;
            sun_tint = lv_tint_unpack(lv_a.zw);
            g_sun_blocker_t = lv_b.w >= 5.9e4 ? 1e9 : lv_b.w;
        } else dl_sun_trace(dls, ndl_raw, shadow, sun_tint);      // (dl_vis.glsl: the blocker search and the shadow rays)
    }

    // Terrain receivers: sample the baked terrain shadow texture (covers
    // castle / static-brush shadows on the open plateau) and MAX with
    // the inline-RT result. cube.frag does the same — without this,
    // mask-0x02 RT shadows alone miss the castle and every terrain
    // pixel under the wall reads full sun. 5x5 Gaussian-ish PCF matches
    // cube.frag's blur exactly so the shadow softness lines up.
    if (material_id == 3) {
        const float kSide = 2048.0;
        vec2 uv_b = (world_pos.xz / kSide) + vec2(0.5);
        if (all(greaterThanEqual(uv_b, vec2(0.0))) &&
            all(lessThanEqual(uv_b, vec2(1.0)))) {
            // PCSS on the baked map. G stores the blocker distance along
            // the sun ray (t / 400 m). Blocker search first (3x3, 3 m
            // spacing), then a 5x5 PCF whose WORLD radius grows with the
            // average blocker distance: a tower top 60 m up casts a wide
            // soft penumbra (physically: penumbra ~ occluder distance x
            // sun angular size), a low wall stays tight and dark at its
            // base. The old constant-radius blur inverted this - big
            // shadows from tall structures pegged at full dark while
            // thin low-wall bands were blurred lighter.
            float cover = 0.0;
            float dsum  = 0.0;
            const float kSearchUv = 3.0 / kSide;
            for (int j = -1; j <= 1; ++j) {
                for (int i = -1; i <= 1; ++i) {
                    vec2 sv = texture(u_terrain_shadow,
                                      uv_b + vec2(float(i), float(j)) *
                                             kSearchUv).rg;
                    cover += sv.r;
                    dsum  += sv.g * sv.r;
                }
            }
            float sh_bake = 0.0;
            if (cover > 1e-4) {
                float avg_d = (dsum / cover) * 400.0;   // metres to blocker
                // ~6 cm of penumbra per metre of blocker distance
                // (exaggerated sun size for readability), clamped so
                // near-base shadow keeps a crisp >=0.6 m edge and far
                // tower shadows top out at an 8 m half-width.
                float half_w = clamp(avg_d * 0.06, 0.6, 8.0);
                float step_uv = (half_w * 0.5) / kSide;  // kernel = +-2 taps
                const float kW[25] = float[25](
                    0.0608, 0.1738, 0.2466, 0.1738, 0.0608,
                    0.1738, 0.4966, 0.7047, 0.4966, 0.1738,
                    0.2466, 0.7047, 1.0000, 0.7047, 0.2466,
                    0.1738, 0.4966, 0.7047, 0.4966, 0.1738,
                    0.0608, 0.1738, 0.2466, 0.1738, 0.0608);
                const float kWsum = 6.6172;
                for (int j = 0; j < 5; ++j) {
                    for (int i = 0; i < 5; ++i) {
                        vec2 off2 = vec2(float(i - 2), float(j - 2)) * step_uv;
                        sh_bake += texture(u_terrain_shadow, uv_b + off2).r *
                                   kW[j * 5 + i];
                    }
                }
                sh_bake /= kWsum;
                // Far-blocker shadows also lose a little peak density:
                // a real sun-disk umbra collapses once the occluder is
                // distant, and open ground under a tower still sees the
                // whole sky. 100 m blocker -> ~18% lighter core.
                sh_bake *= 1.0 - 0.18 * clamp(avg_d / 100.0, 0.0, 1.0);
                sh_bake *= clamp(scene.rt_params.w, 0.0, 1.0);
            }
            shadow = max(shadow, sh_bake);
        }
        // Per-pixel relief self-shadow from cube.frag's terrain POM sun
        // march, packed into gbuffer1.b (1 = fully lit) for material 3.
        // (Was applied to EVERY material with its 0.5 placeholder -> all
        // non-terrain surfaces got only half the sunlight.)
        // Floor at 0.3: a hard 0 left black single-pixel specks in the grass.
        shadow = 1.0 - (1.0 - shadow) * mix(0.3, 1.0, clamp(relief_vis, 0.0, 1.0));
        // Small-object shadows (flowers, ferns, clutter rocks): dedicated
        // depth map of ONLY those casters around the camera (light-VP in
        // the spare light slots), so the terrain receiver can't self-acne.
        mat4 cvp = mat4(pc.light_pos[2], pc.light_pos[3], pc.light_col[2], pc.light_col[3]);
        if (cvp[3].w > 0.5 && scene.rt_params.w > 1e-3) {
            vec4 lc = cvp * vec4(world_pos, 1.0);
            vec2 luv = lc.xy * 0.5 + 0.5;
            if (all(greaterThan(luv, vec2(0.002))) && all(lessThan(luv, vec2(0.998))) &&
                lc.z > 0.0 && lc.z < 1.0) {
                vec2 ts = 1.0 / vec2(textureSize(u_clutter_shadow, 0).xy);
                float occ = 0.0;
                for (int y = -1; y <= 1; ++y)
                    for (int x = -1; x <= 1; ++x) {
                        float zc = textureLod(u_clutter_shadow, vec3(luv + vec2(x, y) * ts, 0.0), 0.0).r;
                        occ += (zc < lc.z - 0.0004) ? 1.0 : 0.0;
                    }
                occ /= 9.0;
                // Near cascade (layer 1): same centre / depth, 4x finer
                // (0.8 cm texels over 16 m) so thin stems and petals cast
                // crisp shadows close by; blends to the far map at its edge.
                vec2 nndc = lc.xy * 4.0;
                float nr = max(abs(nndc.x), abs(nndc.y));
                if (nr < 0.97) {
                    vec2 nuv = nndc * 0.5 + 0.5;
                    float occ_n = 0.0;
                    for (int y = -1; y <= 1; ++y)
                        for (int x = -1; x <= 1; ++x) {
                            float zc = textureLod(u_clutter_shadow, vec3(nuv + vec2(x, y) * ts, 1.0), 0.0).r;
                            occ_n += (zc < lc.z - 0.00025) ? 1.0 : 0.0;
                        }
                    occ = mix(occ_n / 9.0, occ, smoothstep(0.80, 0.97, nr));
                }
                // Fade out toward the map edge.
                float edge = min(min(luv.x, luv.y), min(1.0 - luv.x, 1.0 - luv.y));
                occ *= smoothstep(0.0, 0.08, edge) * clamp(scene.rt_params.w, 0.0, 1.0);
                // (2026-12-11, THE LOW SUN: under ~4 degrees the small casters' map is faded out, gone at 2.6 - the rule the ground's
                //  own blade shadows keep (grass_blade_shadow: none under L.y 0.05). A turf blade's shadow then runs 20 times its
                //  height along the ground, far past what a 16 m map of centimetre blades resolves: the intro's road at a 2.6
                //  degree sun lay wholly in the turf's shadow - dark and green-brown, "the road vanished" - and came back with
                //  VIBE_NO_GRASS_SHADOW=1. Keep in step: terrain_rm_main_light.glsl, the two blocks here.)
                occ *= smoothstep(0.045, 0.075, L.y);
                shadow = max(shadow, occ * 0.9);
            }
        }
    }
    // Flowers / ferns / bushes as RECEIVERS of the small-caster map: the
    // ray-traced shadow only sees trees, rocks and buildings (the small
    // plants are not in the TLAS), so a flower under a fern or beside
    // another flower got full sun. Start a few cm toward the sun so a
    // plant does not shadow the very spot it is drawn at.
    if (leafy && scene.rt_params.w > 1e-3) {
        mat4 cvp = mat4(pc.light_pos[2], pc.light_pos[3], pc.light_col[2], pc.light_col[3]);
        if (cvp[3].w > 0.5) {
            vec4 lc = cvp * vec4(world_pos + L * 0.06, 1.0);
            vec2 luv = lc.xy * 0.5 + 0.5;
            if (all(greaterThan(luv, vec2(0.002))) && all(lessThan(luv, vec2(0.998))) &&
                lc.z > 0.0 && lc.z < 1.0) {
                vec2 ts = 1.0 / vec2(textureSize(u_clutter_shadow, 0).xy);
                vec2 nndc = lc.xy * 4.0;
                float nr = max(abs(nndc.x), abs(nndc.y));
                bool near_c = nr < 0.97;
                vec2 suv = near_c ? nndc * 0.5 + 0.5 : luv;
                float layer = near_c ? 1.0 : 0.0;
                float bias = near_c ? 0.0005 : 0.0010;
                float occ = 0.0;
                for (int y = -1; y <= 1; ++y)
                    for (int x = -1; x <= 1; ++x)
                        occ += (textureLod(u_clutter_shadow, vec3(suv + vec2(x, y) * ts, layer), 0.0).r < lc.z - bias) ? 1.0 : 0.0;
                occ /= 9.0;
                float edge = min(min(luv.x, luv.y), min(1.0 - luv.x, 1.0 - luv.y));
                occ *= smoothstep(0.0, 0.08, edge) * clamp(scene.rt_params.w, 0.0, 1.0) * smoothstep(0.045, 0.075, L.y);      // (the low sun: above)
                shadow = max(shadow, occ * 0.85);
            }
        }
    }

    // Weather: the sun's share. A surface in the sun dries faster than one in the shade (the shadow
    // of now stands for where the sun has lain); the wet look above, again, with it.
    if (wx_on && wx_car < 0.0 && scene.weather_b.x > 0.005) {
        float wx_lit = (1.0 - clamp(shadow, 0.0, 1.0)) * smoothstep(0.0, 0.3, ndl_raw);
        albedo = wx_alb0; roughness = wx_r0;
        WX_LOOK(wx_wet(wx_rt, wx_lit) * wx_scale)
    }

    // ---------------------------------------------------------------
    //  Ambient occlusion (short-ray RT, modes off / fast / full / HBAO)
    // ---------------------------------------------------------------
    // (dl_vis.glsl dl_ao_trace: the short rays, the far rays, the bent cone's sums)
    float ao; vec3 ao_bd;      // (ao_bd: the bent cone's turn, dl_bent_delta)
    if (lv_got) { ao = lv_a.y; ao_bd = lv_b.xyz; }      // (traced by the visibility pass)
    else {
        vec3 ao_open, ao_all; float ao_n_open, ao_n_all;
        dl_ao_trace(dls, ao, ao_open, ao_all, ao_n_open, ao_n_all);
        ao_bd = dl_bent_delta(ao_open, ao_all, ao_n_open, ao_n_all);
    }
    // PEOPLE'S CAPSULES (2026-12-07; people_caps.glsl, engine/people_caps.h): the shade people give the light of the
    // place - to themselves (an arm on the chest, the chin on the neck, the thighs on each other), to each other and to
    // what they stand, sit or lean on - from the capsules of this frame's pose, in closed form: smooth, steady, for
    // the twelve nearest (the occlusion rays above see only the ten traced copies, and as a hit or a miss).
    float pcap = 1.0;
    if (scene.people_info.w > 0.5 && scene.people_info.z > 0.5 && cam_dist < 32.0) {
        pcap = people_caps_ambient(world_pos + N * 0.004, N, person ? 0.9 : 0.75);
        pcap = mix(1.0, max(pcap, 0.12), 1.0 - smoothstep(22.0, 32.0, cam_dist));
        ao *= pcap;
    }
    // PEOPLE2-1: THE FORM OF A FACE IN SHADE (people_ao.glsl): the shade a person gives himself at the scale of
    // centimetres - eye sockets, the nose's sides, under the lip and the chin, the ear, the hair line, a collar, the
    // folds of a sleeve - from the depth picture as drawn. Into the occlusion (the ambient and its reflection) and the
    // capsules' factor (the sky's fill and the bounce). Within 20 m (further it is under two pixels anyway).
    float p2_fao = 1.0;
    if (pfx && p2 && cam_dist < 20.0) {
        p2_fao = people_fine_ao(world_pos, N, uv, material_id == 9 ? 0.6 : 1.0);
        ao *= p2_fao;
        pcap *= p2_fao;
    }
    // PEOPLE-2: WHERE SOMEBODY STANDS. A soft shade on the floor under everybody near (scene.people_blob:
    // feet, and how wide) - every figure, not only the few that are in the traced scene; under a roof
    // and in shade it is all that ties a figure to the ground. Floors only, within reach of the feet.
    if (!person && scene.people_info.y < 0.5 && cam_dist < 70.0 && N.y > 0.35) {
        int nb = int(scene.people_info.x + 0.5) & 63;      // (+ 64: the skin blur runs this frame - "THE SKIN'S HIGHLIGHT")
        float shade = 1.0;
        for (int i = 0; i < nb; ++i) {
            vec4 pb = scene.people_blob[i];
            vec3 d = world_pos - pb.xyz;
            // (2026-12-04, "weird shadow at the feet of player and npcs": within 0.3 m of the feet's height - it lay on a
            //  car's bonnet and a low wall beside somebody as well - and 0.42 at its middle, not 0.55)
            if (abs(d.y) > 0.30 || abs(d.x) > pb.w || abs(d.z) > pb.w) continue;
            float k = 1.0 - smoothstep(0.08, pb.w, length(d.xz));
            shade *= 1.0 - 0.42 * k * k * (1.0 - smoothstep(0.10, 0.30, abs(d.y)));
        }
        // (kept apart from the occlusion: a floor indoors is lit by bounce light and by what it mirrors, which the
        //  occlusion does not touch - as part of it the shade did not show at all)
        people_shade = mix(1.0, shade, 1.0 - smoothstep(45.0, 70.0, cam_dist));
    }
    // The bent direction: the mean open direction, as a turn of the normal away from what the
    // rays found occluded (taken against the mean of all the rays' directions, so that a fully
    // open surface keeps its normal whatever the fixed directions are).
    vec3 ao_bent = N;
    if (dot(ao_bd, ao_bd) > 0.0) ao_bent = normalize(N + 1.5 * ao_bd);

    // ---------------------------------------------------------------
    //  Path-traced GI (Phase 4b — simplified port of cube.frag's loop)
    //
    //  Fires N cosine-weighted hemisphere rays around N. Each ray
    //  closest-hits the TLAS; on a miss it accumulates the sky tint.
    //  Hit albedo uses a mid-grey approximation (the deferred path
    //  doesn't carry the materials buffer; the small albedo error gets
    //  absorbed by the sky_vis blend and the per-pixel hash).
    //
    //  sky_vis tracks the fraction of first-bounce rays that escape to
    //  sky — used below to attenuate the ambient/sky_fill terms so
    //  enclosed surfaces (castle interior) read as indoor rather than
    //  the same flat brightness as outdoors.
    // ---------------------------------------------------------------
    vec3 gi_indirect = vec3(0.0);
    float sky_vis = 1.0;
    float open_k = 1.0;        // (how much of the flat ambient this pixel gets: "A CLOSED ROOM IS DARK" below)
    float people_day_k = clamp(2.0 * dot(scene.sun_color.rgb, vec3(0.2126, 0.7152, 0.0722)) * scene.sun_color.a, 0.0, 1.0);      // (PEOPLE-11: 1 by day, 0 at night)
    vec3  gi_inj = vec3(0.0);  // (the bounce rays' flat-ambient share, gated: kept apart so the radiance cache does not hold it)
    float gi_w = 0.0;          // (gi_strength where bounce light is traced, else 0)
    int N_gi = max(0, scene.rt_flags2.x);
    if (material_id == 3) N_gi = 0;        // terrain skips GI (matches cube.frag)
    float gi_strength = clamp(scene.rt_params2.x, 0.0, 1.0);

    // Terrain sky-vis probe (cube.frag lines 3010-3030). For terrain
    // receivers within 50m of the camera, fire 4 rays in a cosine
    // hemisphere with mask 0xFD (everything EXCEPT terrain itself —
    // hits castle / brushes but not terrain) and count misses. Without
    // this, terrain near the castle wall renders with full sky-fill
    // ambient even though the castle blocks half the sky dome — scene 2
    // terrain pixels came out ~17% brighter than forward.
    if (material_id == 3 && scene.rt_flags.x != 0 &&
        gi_strength > 1e-4 && cam_dist < 50.0) {
        // FIXED cosine-distributed directions (golden-angle spiral), the
        // same for every pixel. 4 random rays per pixel made sky_vis a
        // 0 / .25 / .5 / .75 / 1 speckle under tree canopies that re-rolled
        // every frame (DLSS jitter moves the sample point) - the crawling
        // noise in shadowed ground. With shared directions sky_vis is a
        // deterministic function of world position: smooth, stable.
        const int kProbeN = 16;
        // Terrain instance mask is 0x0D (bits 0, 2, 3): 0xFD still hit it. 0xF2
        // = every bit except 0, 2 and 3 -> castle / brushes / props only.
        const uint kProbeMask = 0xF2u;
        vec3 probe_origin = world_pos + vec3(0.0, 0.10, 0.0);
        // Hemisphere around the surface normal (was world-up: on slopes
        // half the rays pointed into the hill).
        vec3 pt_u = abs(N.y) < 0.999 ? normalize(cross(vec3(0.0, 1.0, 0.0), N)) : vec3(1.0, 0.0, 0.0);
        vec3 pt_v = cross(N, pt_u);
        int probe_misses = 0;
        for (int i = 0; i < kProbeN; ++i) {
            float r1 = (float(i) + 0.5) / float(kProbeN);
            float r_h = sqrt(r1);
            float phi = 2.39996323 * float(i) + 0.7;
            vec3 dir = normalize(pt_u * (r_h * cos(phi)) + pt_v * (r_h * sin(phi)) +
                                 N * sqrt(max(0.0, 1.0 - r1)));
            // Castle / props / trees. Terrain self-occlusion comes from the
            // baked horizon visibility (u_terrain_aux.g) below - RT rays
            // against the terrain BLAS cost ~6 ms here.
            if (!any_hit_m(probe_origin, dir, 60.0, kProbeMask)) {
                probe_misses += 1;
            }
        }
        sky_vis = float(probe_misses) / float(kProbeN);
        sky_vis = mix(sky_vis, 1.0, smoothstep(35.0, 50.0, cam_dist));   // no ring at 50 m
    }
    // sky_vis must be measured even when gi_strength is 0, otherwise
    // the ambient block above receives sky_vis=1.0 (assumed open sky)
    // and pumps full ambient_sky into deep interior pixels — castle
    // interior gets ~50% brighter than forward. Run a short visibility
    // probe whenever N_gi > 0; gi_strength still gates the indirect-
    // light accumulation.
    //
    // The screen-space u_svgf_gi override is gone (it leaked other
    // surfaces' light into walls — see below), so the inner bounce
    // lighting now accumulates for EVERY material.
    bool skip_gi_inner = false;
    if (N_gi > 0) {
        // Distance-LOD scaling — match cube.frag. Close pixels get the
        // full slider, far pixels collapse toward 1. Cap at 16 in the
        // deferred path so RT bandwidth doesn't explode (cube.frag also
        // caps internally via the half-rate parity trick).
        int taken_gi = min(lod_samples(N_gi, cam_dist), 16);
        // Leaves: one ray, and no second-bounce ray (its average is added without the ray,
        // below). A leaf's own texture hides the grain, its history rarely survives the sway,
        // and under trees these pixels were most of what this pass costs (forest on an
        // RX 9070 XT: 13.1 -> 10.2 ms). scene.rt_flags.x bit 4: gi_leaf_lite.
        bool gi_leaf1 = (scene.rt_flags.x & 16) != 0 && leafy;
        if (gi_leaf1) taken_gi = 1;
        vec3 N_up  = abs(N.y) < 0.999 ? vec3(0,1,0) : vec3(1,0,0);
        vec3 N_tan = normalize(cross(N_up, N));
        vec3 N_bit = cross(N, N_tan);
        vec3 ro    = wp_safe + Ng * (bark && cam_dist < 60.0 ? 0.08 + cam_dist * 0.005 : foliage ? 0.4 : 0.02);
        float gi_radius = max(8.0, scene.rt_params2.y);
        int sky_hits = 0;
        // PEOPLE-11 (2026-12-10, "people are near black under a parasol"): what a person's pixel knows of how open its place is
        // was the share of its rays that end in the SKY. Under a parasol or a roof on posts most rays that miss the roof land on
        // sunlit sand or a sunlit deck a few metres off - counted as "closed", so the flat light of the place (the sky's fill and
        // the ground's) was cut as in a room and the form shading (PEOPLE-1) took it for one. Measured against the sun's light:
        // the flat light and the bounce 5 - 10 % each in the open, 2 - 5 % each under the beach bar's roof, 10 % together on a
        // face under a parasol. A ray that ends on something as bright as sunlit ground is as open as one that ends in the sky:
        // `lit_hits` counts each hit by its brightness against a quarter of the sun's (sand in the sun: 1; a shaded wall, a
        // lamp-lit ceiling: ~0). For people's pixels only - they trace their own ray every frame; the places' cells (the
        // irradiance cache) keep the sky's share as it was - and by day only (`people_day`: at night all of PEOPLE-11 is off).
        float lit_hits = 0.0;
        float people_day = people_day_k;
        float lit_thr = max(0.25 * dot(scene.sun_color.rgb, vec3(0.2126, 0.7152, 0.0722)) * scene.sun_color.a, 0.05);
        // Frame-cycled seed offset: the temporal accumulator below needs
        // DIFFERENT ray directions every frame to converge to the true
        // irradiance — a frame-stable seed would just freeze the grain.
        g_rq_leaf_solid = rq_leaf_mode() >= 1;      // bounce light: every ray of it (reset before the reflections)
        vec2 fseed = vec2(float(scene.rt_flags.w & 31)) * vec2(17.13, 9.71);
        // Bounce light from the cache (ic_lookup above; scene.rt_flags.x bit 5). Where the cell
        // this pixel lies in has a settled value, that value is the pixel's bounce light and no
        // ray is traced - but for one pixel in sixteen, which traces as before and feeds the cell.
        // A cell without a value (just come into view) has every pixel trace: as it was.
        // (kGiFar: to 1600 m. Beyond 400 m every pixel of a far wood traced its own rays each frame - the cells
        //  there are 32 to 128 m a side, a handful of entries)
        // (2026-12-07: not on people - a cell is a place, a person passes through it: what a body read there was the light
        //  the counter, the floor and earlier passers-by had fed it, in jittered patches on the skin that changed as he
        //  moved, and what he fed it showed on the floor after he had gone. A person's pixels trace their own.)
        // WHAT MOVES ON ITS OWN (2026-12-12, the story's shots inside the moving bus): a pixel whose motion vector says it
        // was somewhere else last frame than the same WORLD point - a seat of a bus under way, a man in it, a car, a door.
        // Two things here took the world's point for the surface's: the cells of the bounce-light cache (a place's, as for
        // people: PEOPLE, 2026-12-07) and the history below ("where was this pixel": through prev_vp). In the bus at 24 m/s
        // the eye rides along - the world point of a seat was 0.4 m away last frame, mostly off the screen - so the
        // history was never found: one or two bounce rays a pixel, new every frame, straight into the picture - the
        // dotted grain on skin, hair and cloth - and the seats read and fed the cells of the road they passed through.
        // Such a pixel traces its own ray (as a person's) and finds its history where the motion vector says it was.
        bool obj_moves = false;
        vec2 obj_puv = vec2(0.0);
        {
            vec2 mvec0 = texelFetch(u_motion, ivec2(gl_FragCoord.xy), 0).rg;
            if (mvec0 != vec2(0.0)) {
                vec2 muv = gl_FragCoord.xy / scene.viewport.xy - mvec0 - scene.restir_params.zw;
                vec4 wclip = pc.prev_vp * vec4(world_pos, 1.0);
                vec2 wuv = wclip.w > 1e-3 ? (wclip.xy / wclip.w) * 0.5 + 0.5 : vec2(-9.0);
                if (length((muv - wuv) * scene.viewport.xy) > 1.5) { obj_moves = true; obj_puv = muv; }
            }
        }
        bool ic_on = (scene.rt_flags.x & 32) != 0 && cam_dist < ((scene.lp_flags.x & kGiFar) != 0 ? 1600.0 : 400.0) &&
                     !(person && scene.people_info.w > 0.5) && !obj_moves;
        // (... with one ray a frame, the history and denoiser averaging it: the whole set on every person pixel cost 0.5 ms
        //  more at the dance seen from 3.5 m (lighting pass 0.80 -> 1.33 ms), one ray 0.3 ms; no grain seen with it)
        if (person && scene.people_info.w > 0.5) taken_gi = 1;
        if (obj_moves) taken_gi = 1;
        bool ic_hit = false, ic_trace = true, ic_coarse = false;
        int  ic_why = 1;
        int  gopt = scene.lp_flags.x;
        vec3 ic_irr = vec3(0.0);
        float ic_sv = 1.0;
        float ic_ra = hash12(gl_FragCoord.xy + fseed + vec2(311.0, 29.0));
        if (ic_on) {
            vec3 ic_j = vec3(hash12(gl_FragCoord.xy + fseed + vec2(57.0, 211.0)),
                             hash12(gl_FragCoord.xy + fseed + vec2(131.0, 5.0)),
                             hash12(gl_FragCoord.xy + fseed + vec2(7.0, 163.0)));
            g_ic_lvl_add = (gopt & kGiLeafCoarse) != 0 && leafy ? 1 : 0;
            g_ic_early = (gopt & kGiEarly) != 0;
            g_ic_coarse = (gopt & kGiCoarse) != 0;
            ic_hit = ic_lookup(world_pos, N, ic_j, ic_ra, ic_irr, ic_sv, ic_why, ic_coarse);
            if (ic_hit) {
                uvec2 fpx = uvec2(gl_FragCoord.xy);
                uint bsh = 3u + uint((gopt >> 6) & 3);      // (blocks of 8, 16, 32 or 64 pixels a side: lp_flags.x bits 6-7)
                // (a pixel on a coarse cell's value feeds its own cell one frame in 17 with ONE ray when kGiFeed1 is on -
                //  2026-12-05 "forest": it was one in 5 with the whole ray set, and while the camera moves most cells are
                //  new (a cell's level follows the distance), so a fifth of the GPU's pixel groups traced the whole set:
                //  the lighting pass 4.6 ms standing, 25 - 30 ms at 60 m/s through a wood. A cell is ~1/8 radian wide,
                //  thousands of pixels, and is used from its first fed frame on; 1 in 17 still gives it hundreds of
                //  samples, and one ray is the estimator a settled cell is fed with, so its value does not shift later.)
                if (ic_coarse) ic_trace = ic_feeds_block(fpx, uint(scene.rt_flags.w), (gopt & kGiFeed1) != 0 ? 17u : 5u, 3u);
                else if ((gopt & kGiBlocks) != 0) ic_trace = ic_feeds_block(fpx, uint(scene.rt_flags.w),
                             ((gopt & kGiCalm) != 0 && !g_ic_calm) ? 17u : uint(max((gopt >> 24) & 127, 5)), bsh);
                else ic_trace = ic_feeds(fpx, uint(scene.rt_flags.w));
                // (a ray set that only feeds a cell the picture does not wait for: one ray. The cell
                //  counts samples, not rays, and its mean is the same.)
                if (ic_trace && (gopt & kGiFeed1) != 0) taken_gi = 1;
            }
        }
        g_gi_dbg = !ic_on ? vec3(1.0, 0.45, 0.0)
                 : ic_hit ? (ic_coarse ? (ic_trace ? vec3(0.5, 0.0, 1.0) : vec3(0.0, 1.0, 1.0))
                                       : (ic_trace ? vec3(0.0, 0.25, 1.0) : vec3(0.0, 1.0, 0.0)))
                 : ic_why == 2 ? vec3(1.0, 1.0, 0.0) : ic_why == 3 ? vec3(1.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
        if (((gopt & kGiDbgLeaf) != 0 && !leafy) || ((gopt & kGiDbgSolid) != 0 && leafy)) g_gi_dbg = vec3(0.04);
        if (ic_trace) {
        for (int i = 0; i < taken_gi; ++i) {
            float r1 = hash12(gl_FragCoord.xy + fseed + vec2(i * 13.0, 73.0));
            float r2 = hash12(gl_FragCoord.xy + fseed + vec2(i * 13.0, 47.0));
            float r_h = sqrt(r1);
            float phi = 6.28318530718 * r2;
            vec3 ld = vec3(r_h * cos(phi),
                           sqrt(max(0.0, 1.0 - r1)),
                           r_h * sin(phi));
            vec3 dir = ld.x * N_tan + ld.y * N + ld.z * N_bit;
            { float dg = dot(dir, Ng); if (dg < 0.0) dir -= 2.0 * dg * Ng; }      // (not under the real surface)
            float t;
            // GI mask 0x04 = STATIC geometry only (brushes + terrain).
            // Dynamic crates (mask bit 2 cleared) are excluded so a moving
            // crate injects NO indirect light - it was the crate's GI
            // occlusion/bounce on the indoor castle floor that the
            // accumulator lagged into the "floor shadow ghost". Crates
            // keep their direct sun shadow + AO (those rays use bit 0).
            // (scene.lp_flags bit 32: a short screen march first - a hit takes last frame's light there)
            vec3 sm_rad;
            if ((scene.lp_flags.x & 32) != 0 && !skip_gi_inner &&
                lp_screen_march(ro, dir, clamp(cam_dist * 0.25, 1.0, 8.0),
                                hash12(gl_FragCoord.xy + fseed + vec2(i * 13.0, 211.0)), sm_rad)) {
                gi_indirect += sm_rad;
                lit_hits += clamp(dot(sm_rad, vec3(0.2126, 0.7152, 0.0722)) / lit_thr, 0.0, 1.0);
            } else
            if (closest_hit_m(ro, dir, gi_radius, 0x04u, t)) {
                vec3 hit_pos = ro + dir * t;
                // (the hit's own normal and colour where known - scene.lp_flags bit 8; else -dir and
                //  the two-colour guess below)
                vec3 hit_n   = lp_hit_normal(dir);
                vec3 lp_alb  = lp_hit_albedo(vec3(-1.0));
                vec3 rc_rad;
                if (!skip_gi_inner && rc_lookup(hit_pos, hit_n, rc_rad)) {
                    // Radiance cache hit: real surface colour + all
                    // bounces, no shadow / second-bounce rays needed.
                    gi_indirect += rc_rad;
                    lit_hits += clamp(dot(rc_rad, vec3(0.2126, 0.7152, 0.0722)) / lit_thr, 0.0, 1.0);
                } else if (!skip_gi_inner) {
                    // Sun-shadow at the hit point: one any-hit ray; if
                    // clear, hit gets sun + ambient; otherwise just
                    // ambient.
                    //
                    // Bounce-surface albedo proxy with directional
                    // colour: steep downward rays land on terrain/grass
                    // (cool green), everything else hits stone/brick
                    // (warm). A flat grey proxy erased all colour
                    // bleeding - the single biggest "GI looks flat" tell.
                    vec3 hit_alb = (dir.y < -0.3 && hit_pos.y < 23.5)
                                       ? vec3(0.33, 0.45, 0.27)
                                       : vec3(0.55, 0.50, 0.44);
                    if (lp_alb.x >= 0.0) hit_alb = lp_alb;
                    // (the ground in the white sandstone country is cream sand and pale rock, not the
                    //  green / stone guess: the light it throws onto the formations' shaded faces is warm.
                    //  2026-12-01 - with the guess, their big shaded faces came out grey)
                    else {
                        float sgw = sand_ground(hit_pos.xz);
                        if (sgw > 0.001) hit_alb = mix(hit_alb, vec3(0.62, 0.51, 0.37), sgw);
                    }
                    // (no flat ambient at the hit any more: it is added after the history, gated by
                    //  the light that really arrives - "A CLOSED ROOM IS DARK" below)
                    vec3 hit_light = vec3(0.0);
                    float n_dot_sun = max(dot(hit_n, L), 0.0);
                    if (n_dot_sun > 0.0 &&
                        !any_hit_m(hit_pos + hit_n * 0.01, L, 200.0, 0x04u)) {
                        hit_light += scene.sun_color.rgb *
                                      scene.sun_color.a * n_dot_sun;
                    }
                    // The flashlight spot bounces too: what the beam lights
                    // throws light back onto its surroundings.
                    {
                        vec3 gfl_dir; float gfl_dist;
                        vec3 gfl = flashlight_at(hit_pos, gfl_dir, gfl_dist);
                        float gfl_ndl = max(dot(hit_n, gfl_dir), 0.0);
                        if (gfl_ndl > 0.0 && (gfl.r + gfl.g + gfl.b) > 1e-4 &&
                            !any_hit_m(hit_pos + hit_n * 0.02, gfl_dir, max(gfl_dist - 0.05, 0.05), 0x04u))
                            hit_light += gfl * gfl_ndl;
                    }
                    // Lantern light arriving at the bounce point (with its own
                    // shadow ray): the lit road and walls under a lantern throw
                    // warm light back onto what surrounds them.
                    // With the light list (scene.lp_flags bit 16): ONE light of the hit's
                    // cell picked by weight, one shadow ray, scaled by sum / weight (light_list.glsl).
                    if (vl_on()) {
                        float vwr;
                        // (2026-12-01, "lights vibrate": the pick by a stratified value - the golden-ratio
                        //  step per frame, as the direct light's vl_select - and its scale capped at 8,
                        //  not 32: a white-noise pick x 32 left the lamp-lit road speckled)
                        int vi = vl_pick(hit_pos, hit_n, hit_n, vl_ign(gl_FragCoord.xy, scene.rt_flags.w, 11.0 + float(i) * 5.0), vwr);
                        if (vi >= 0) {
                            VlLight vL = vl_light(vi);
                            vec3 vld; float vd;
                            vec3 vc = vl_at(vL, hit_pos, vld, vd);
                            float vndl = (vl_flags(vL) & VL_FLAG_GLOW) != 0 ? max(0.3 + 0.7 * dot(hit_n, vld), 0.0) : max(dot(hit_n, vld), 0.0);
                            if (vndl > 0.0 && ((vl_flags(vL) & VL_FLAG_SHADOW) == 0 ||
                                !any_hit_m(hit_pos + hit_n * 0.02, vld, max(vd - max(2.6 * vL.col_size.w, 0.1), 0.05), 0x04u)))
                                hit_light += vc * (vndl * min(vwr, kVlPickCap));
                        }
                    } else
                    for (int li_i = 0, li_n = int(scene.lamp_info.y + 0.5); li_i < li_n; ++li_i) {
                        float lI = scene.lamp_lights[li_i].w;
                        if (lI < 1e-3) continue;
                        vec3 lto = scene.lamp_lights[li_i].xyz - hit_pos;
                        float ldist = length(lto);
                        if (ldist >= 34.0) continue;
                        vec3 ldir = lto / max(ldist, 1e-3);
                        float lndl = max(dot(hit_n, ldir), 0.0);
                        if (lndl <= 0.0) continue;
                        float lfall = 1.0 - ldist / 34.0; lfall = lfall * lfall * lfall * lfall * lfall;
                        if (!any_hit_m(hit_pos + hit_n * 0.02, ldir, max(ldist - 0.45, 0.05), 0x04u))
                            hit_light += vec3(1.0, 0.62, 0.28) * (lI * lndl * lfall);
                    }
                    // Second bounce on every other ray (x2 compensation
                    // x0.5 energy damping = net 1.0): lets a sun-lit
                    // courtyard light a room through the doorway and
                    // fills corners with soft bounced light instead of
                    // flat ambient. Near-camera only - distant pixels
                    // can't resolve the difference.
                    // RR quality mode: the bounce on EVERY ray at half weight
                    // (same energy, half the variance) and out to 80 m.
                    bool rr_gi = (scene.rt_flags.x & 2) != 0;
                    if (!gi_leaf1 && (rr_gi || (i & 1) == 0) && cam_dist < (rr_gi ? 80.0 : 40.0)) {
                        float b1 = hash12(gl_FragCoord.xy + fseed +
                                          vec2(i * 13.0, 119.0));
                        float b2 = hash12(gl_FragCoord.xy + fseed +
                                          vec2(i * 13.0, 167.0));
                        float brh  = sqrt(b1);
                        float bphi = 6.28318530718 * b2;
                        vec3 bup  = abs(hit_n.y) < 0.999 ? vec3(0,1,0)
                                                         : vec3(1,0,0);
                        vec3 btan = normalize(cross(bup, hit_n));
                        vec3 bbit = cross(hit_n, btan);
                        vec3 bdir = btan * (brh * cos(bphi)) +
                                    hit_n * sqrt(max(0.0, 1.0 - b1)) +
                                    bbit * (brh * sin(bphi));
                        vec3 bro = hit_pos + hit_n * 0.01;
                        float bt;
                        vec3 b_rad;
                        if (closest_hit_m(bro, bdir, gi_radius, 0x04u, bt)) {
                            vec3 b_pos = bro + bdir * bt;
                            vec3 b_n   = lp_hit_normal(bdir);
                            vec3 b_alb = lp_hit_albedo(vec3(0.5));
                            vec3 b_light = vec3(0.0);      // (no flat ambient: see hit_light)
                            float b_ndl = max(dot(b_n, L), 0.0);
                            if (b_ndl > 0.0 &&
                                !any_hit_m(b_pos + b_n * 0.01, L, 200.0, 0x04u)) {
                                b_light += scene.sun_color.rgb *
                                            scene.sun_color.a * b_ndl;
                            }
                            b_rad = b_alb * b_light;
                        } else {
                            float bw = clamp(bdir.y, 0.0, 1.0);
                            b_rad = scene.sky_color.rgb *
                                    (0.4 + 0.6 * bw);
                        }
                        hit_light += b_rad * (rr_gi ? 0.5 : 1.0);
                    }
                    if (gi_leaf1 && cam_dist < 40.0)
                        hit_light += 0.1 * scene.sky_color.rgb;      // (its flat-ambient half: see hit_light)
                    gi_indirect += hit_alb * hit_light;
                    lit_hits += clamp(dot(hit_alb * hit_light, vec3(0.2126, 0.7152, 0.0722)) / lit_thr, 0.0, 1.0);
                }
            } else {
                // Miss → sky. Use sky_color tinted by direction.up so
                // overhead rays brighten more than horizon ones. Skip
                // the accumulation when svgf_gi will overwrite below.
                if (!skip_gi_inner) {
                    float up_w = clamp(dir.y, 0.0, 1.0);
                    gi_indirect += scene.sky_color.rgb * (0.4 + 0.6 * up_w);
                }
                ++sky_hits;
            }
        }
        gi_indirect /= float(taken_gi);
        }
        float sv_raw = float(sky_hits) / float(taken_gi);
        if (person && ic_trace) sv_raw = min((float(sky_hits) + lit_hits * people_day) / float(taken_gi), 1.0);      // (PEOPLE-11, above)
        if (ic_on && ic_trace) ic_store(world_pos, N, ic_ra, gi_indirect, sv_raw);
        if (ic_hit) { gi_indirect = ic_irr; sv_raw = ic_sv; }
        // (under Ray Reconstruction the cell's value goes out as it is - it is settled already,
        //  and the denoiser blends the cells; without it the history below does that)
        bool ic_direct = ic_hit && (scene.rt_flags.x & 2) != 0;
        // The u_svgf_gi screen-space override that used to replace the
        // ray-loop result for non-terrain pixels is REMOVED. That image
        // is written by cube.frag with imageStore from fragments running
        // LATE-Z (the wall pipeline writes gl_FragDepth, so occluded
        // fragments still execute their stores), and the deferred read
        // happened at a plain screen UV — geometry behind a wall could
        // stamp its irradiance into the wall's pixel and the wall then
        // shaded with the OTHER surface's light. Users bisected this as
        // "all walls have some degree of transparency, appears when
        // gi_samples >= 1". The in-shader ray loop is per-pixel,
        // image-free, and immune to write-order races.
        //
        // ---- Temporal GI denoiser ----
        // Accumulate the raw irradiance across frames (EMA up to M=28,
        // ≈ effective 28× the per-frame ray count) with in-shader
        // reprojection through prev_vp and per-channel disocclusion
        // rejection — the AAA pattern: denoise the SIGNAL, never the
        // composed image.
        if (ic_direct) {
            ivec2 pix = ivec2(gl_FragCoord.xy);
            bool parity0 = (scene.rt_flags.w & 1) == 0;
            sky_vis = sv_raw;
            // (the history is kept up, for the frame this pixel has to trace again)
            vec4 storeVal = vec4(gi_indirect, 20.0 * 32.0 + floor(sv_raw * 31.0 + 0.5));
            float lumc = dot(gi_indirect, vec3(0.299, 0.587, 0.114));
            if (parity0) { imageStore(u_gi_hist0, pix, storeVal); imageStore(u_gi_fast0, pix, vec4(lumc)); }
            else         { imageStore(u_gi_hist1, pix, storeVal); imageStore(u_gi_fast1, pix, vec4(lumc)); }
        } else {
            ivec2 pix = ivec2(gl_FragCoord.xy);
            bool parity0 = (scene.rt_flags.w & 1) == 0;
            vec3  prevRgb = gi_indirect;
            float prevM   = 0.0;
            // Raw per-frame sky visibility: a 1/N-quantised binomial.
            // Accumulated below alongside the irradiance (packed into
            // history alpha) — consumed raw it steps the ambient term
            // up/down every frame ("broken light" flicker).
            float prevSv = sv_raw;
            float fast_prev = -1.0;   // negative = no fast history
            // Motion factor: 0 = camera static (history fully trusted,
            // no flicker), 1 = fast reprojection (strict rejection, no
            // ghost light "shining through" walls from stale interior
            // history). 0.75 px dead-zone absorbs the TAA jitter.
            float mv = 1.0;
            vec4 pclip = pc.prev_vp * vec4(world_pos, 1.0);
            if (pclip.w > 1e-3 || obj_moves) {
                // (what moves on its own: where its motion vector says it was - obj_moves, above)
                vec2 puv = obj_moves ? obj_puv : (pclip.xy / pclip.w) * 0.5 + 0.5;
                if (all(greaterThan(puv, vec2(0.0))) &&
                    all(lessThan(puv, vec2(1.0)))) {
                    vec2 cuv = (vec2(pix) + 0.5) / scene.viewport.xy;
                    float motion_px =
                        length((puv - cuv) * scene.viewport.xy);
                    // Dilated object motion: 5 taps of the motion-vector
                    // buffer (centre + 8 px cross). Pixels ON a moving
                    // object AND the trail it just vacated go strict, so
                    // crates / doors / debris stop dragging stale GI
                    // ("ghosting with moving objects"). Camera-only
                    // reprojection sees none of this.
                    vec2 inv_vp2 = 1.0 / scene.viewport.xy;
                    float obj_px = 0.0;
                    const vec2 kMD[5] = vec2[5](
                        vec2(0.0), vec2(8.0, 0.0), vec2(-8.0, 0.0),
                        vec2(0.0, 8.0), vec2(0.0, -8.0));
                    // (a pixel that moves on its own: its own motion only - beside a bus's window the land outside races by,
                    //  and the seat's edge is not "the trail it just vacated")
                    for (int mi = 0; mi < (obj_moves ? 1 : 5); ++mi) {
                        vec2 mvec = texture(u_motion,
                                            cuv + kMD[mi] * inv_vp2).rg;
                        obj_px = max(obj_px,
                                     length(mvec * scene.viewport.xy));
                    }
                    motion_px = max(motion_px, obj_px);
                    mv = clamp((motion_px - 0.75) / 4.0, 0.0, 1.0);
                    ivec2 ppx = clamp(ivec2(puv * scene.viewport.xy),
                                      ivec2(0),
                                      ivec2(scene.viewport.xy) - ivec2(1));
                    // ---- Edge-aware spatial gather on the history ----
                    // 5 taps (centre + plus-pattern at stride 2),
                    // weighted by depth + normal similarity from the
                    // CURRENT gbuffer. Because the gathered result is
                    // EMA-d back into history every frame, the effective
                    // kernel grows over time (progressive a-trous
                    // diffusion) while the edge weights keep light from
                    // crossing geometry - the spatial half of an
                    // SVGF-class denoiser without extra passes.
                    ivec2 vmax = ivec2(scene.viewport.xy) - ivec2(1);
                    // ---- Variance-guided spatial denoise (SVGF core) ----
                    // Diffuse GI is low-frequency, so a WIDE edge-aware
                    // gather can crush its per-frame noise without losing
                    // real detail. The kernel STRIDE scales inversely with
                    // the accumulated sample count M: a converged static
                    // pixel (high M) gathers tight and stays sharp; a
                    // freshly-reset DYNAMIC pixel (low M - exactly where the
                    // moving-crate ghost lives) gathers wide, pulling in
                    // smoother neighbour history so the diffuse smear
                    // denoises instead of shimmering. Measured: the old
                    // fixed ~2px gather left the dynamic GI noisy, so
                    // shortening temporal just traded lag for that noise.
                    float m_ctr = parity0 ? imageLoad(u_gi_hist1, ppx).a
                                          : imageLoad(u_gi_hist0, ppx).a;
                    m_ctr = floor(floor(m_ctr + 0.5) / 32.0);   // unpack M
                    float blur_stride = mix(9.0, 1.0,
                                            clamp(m_ctr / 20.0, 0.0, 1.0));
                    const vec2 kTapF[13] = vec2[13](
                        vec2(0.0, 0.0),
                        vec2(1.0, 0.0), vec2(-1.0, 0.0),
                        vec2(0.0, 1.0), vec2(0.0, -1.0),
                        vec2(1.0, 1.0), vec2(-1.0, 1.0),
                        vec2(1.0,-1.0), vec2(-1.0,-1.0),
                        vec2(2.0, 0.0), vec2(-2.0, 0.0),
                        vec2(0.0, 2.0), vec2(0.0, -2.0));
                    vec3  acc = vec3(0.0);
                    float wsum = 0.0;
                    float Mc = 0.0;
                    for (int ti = 0; ti < 13; ++ti) {
                        ivec2 off = ivec2(round(kTapF[ti] * blur_stride));
                        ivec2 tp = clamp(ppx + off, ivec2(0), vmax);
                        vec4 hv = parity0 ? imageLoad(u_gi_hist1, tp)
                                          : imageLoad(u_gi_hist0, tp);
                        // Sanitise: NaN/Inf or out-of-range history must
                        // not enter the EMA (NaN survives comparisons).
                        if (any(isnan(hv.rgb)) || any(isinf(hv.rgb)) ||
                            !(hv.a >= 0.0 && hv.a <= 1600.0) ||
                            any(greaterThan(hv.rgb, vec3(64.0)))) continue;
                        vec2 tuv = (vec2(tp) + 0.5) / scene.viewport.xy;
                        float tz = dz_std(texture(u_depth, tuv).r);
                        vec3  tn = octa_decode(texture(u_gbuffer1, tuv).rg);
                        // Edge stops: depth + normal similarity prevent the
                        // wide kernel from bleeding GI across geometry.
                        // Relative LINEAR-distance stop (raw D32 depth is so
                        // compressed past a few metres that 800*|dz| ~ 0).
                        vec4  tw4 = pc.inv_vp * vec4(tuv * 2.0 - 1.0, dz_buf(tz), 1.0);
                        float tdist = distance(tw4.xyz / tw4.w, scene.camera_pos.xyz);
                        float wz = exp(-abs(tdist - cam_dist) / (0.02 * cam_dist + 0.05));
                        float wn = pow(max(dot(tn, N), 0.0), 16.0);
                        // Spatial falloff so far taps contribute less.
                        float wd = exp(-dot(kTapF[ti], kTapF[ti]) * 0.12);
                        float w_t = (ti == 0 ? 1.0 : wd) * wz * wn;
                        // Centre-tap floor (static camera only):
                        // normal-mapped surfaces can fail the tight wn
                        // test on ALL taps, zeroing wsum -> silent
                        // history reset -> static flicker. Under motion
                        // the floor is removed so mismatched-surface
                        // history is rejected instead of ghosting.
                        if (ti == 0) w_t = max(w_t, 0.05 * (1.0 - mv));
                        acc  += hv.rgb * w_t;
                        wsum += w_t;
                        if (ti == 0) {
                            // Alpha packs (M, sky_vis): a = M*32 + sv*31,
                            // exact integers in fp16 up to 2048.
                            float ai = floor(hv.a + 0.5);
                            Mc       = floor(ai / 32.0);
                            prevSv   = clamp((ai - Mc * 32.0) / 31.0,
                                             0.0, 1.0);
                        }
                    }
                    if (wsum > 1e-3) {
                        prevRgb = acc / wsum;
                        prevM   = Mc;
                    }
                    // Fast-history fetch (same reprojected pixel).
                    float fp = parity0 ? imageLoad(u_gi_fast1, ppx).r
                                       : imageLoad(u_gi_fast0, ppx).r;
                    if (!(isnan(fp) || isinf(fp)) && fp < 64.0) {
                        fast_prev = fp;
                    }
                }
            }
            // A sudden drop of the sky's light (light_port.cpp; scene.lp_params.z < 1): the history
            // is scaled down with the caches, not left to fade over its 28 frames.
            if (scene.lp_params.z < 0.999) {
                prevRgb *= scene.lp_params.z;
                if (fast_prev >= 0.0) fast_prev *= scene.lp_params.z;
            }
            // Per-channel disocclusion: history that can't plausibly
            // belong to this surface (e.g. sky-blue irradiance on a
            // beige wall — equal LUMINANCE would fool a scalar test)
            // restarts accumulation; moderate mismatch shortens it.
            // Firefly clamp: once history is converged (M >= 8), a single
            // outlier ray bundle must not flash the pixel. Cap the fresh
            // estimate at 3x history + eps BEFORE the ratio test, so noise
            // spikes neither display nor trigger a history reset.
            if (prevM >= 8.0 && mv < 0.5) {
                gi_indirect = min(gi_indirect, prevRgb * 3.0 + vec3(0.05));
            }
            // Offset scales with the pixel's luminance: a flat +0.05 let
            // the NEAR-ZERO channel dominate the test (warm sunlit wall:
            // blue ~0.02, so routine 8-ray noise produced ratios of 4-6x
            // and pinned M at the short tier forever = the "broken light"
            // shimmer measured in the burst diffs). With eps ~ 0.5*lum a
            // dark channel can't out-vote the channels that carry the
            // energy, while a true colour swap (sky-blue vs beige at
            // equal luminance) still lands well above the thresholds.
            float plum = dot(prevRgb, vec3(0.299, 0.587, 0.114));
            vec3 eps3 = vec3(0.05 + 0.5 * plum);
            vec3 rcn = (gi_indirect + eps3) / (prevRgb + eps3);
            float ratio = max(max(max(rcn.r, 1.0 / rcn.r),
                                  max(rcn.g, 1.0 / rcn.g)),
                              max(rcn.b, 1.0 / rcn.b));
            // Motion-adaptive rejection. Static camera: deliberately
            // loose tiers (an 8-ray estimate routinely lands 2-3x off
            // the converged mean; clamping M hard on every such frame
            // held the accumulator at ~4 samples = visible flicker).
            // Moving camera: strict tiers + short history, so stale
            // interior light can't ghost onto walls/doors as fake
            // transparency while the view changes.
            // thr_lo/m_lo tightened (3.5/12 -> 2.8/8) now that the
            // luminance-scaled eps keeps dark-channel noise out of the
            // ratio: lighting CHANGES (a crate's shadow moving off a
            // floor pixel) re-converge in ~8 frames instead of dragging
            // a ghost trail for half a second.
            float thr_hi = mix(8.0, 3.0, mv);
            float thr_lo = mix(2.8, 2.0, mv);
            float m_lo   = mix(8.0, 3.0, mv);
            if (ratio > thr_hi) {
                prevRgb = gi_indirect; prevSv = sv_raw; prevM = 0.0;
            } else if (ratio > thr_lo) {
                prevM = min(prevM, m_lo);
            }
            // ---- Fast/slow divergence (anti-lag, ReBLUR-style) ----
            // The 3-frame fast EMA tracks the TRUE current lighting with
            // little lag; the slow accumulator is smooth but laggy. When
            // they disagree beyond noise, the lighting itself changed in
            // a way single-frame ratio tests can't separate from noise —
            // e.g. a crate's shadow sliding off a floor pixel (no motion
            // vector exists THERE). Rescale the slow history's luminance
            // to the fast value (keeps accumulated chroma) and shorten
            // it: ghost trails collapse in a few frames instead of
            // dragging for seconds.
            float lum_fresh = dot(gi_indirect, vec3(0.299, 0.587, 0.114));
            float fast_new = (fast_prev < 0.0)
                                 ? lum_fresh
                                 : mix(lum_fresh, fast_prev, 0.667);
            float lum_slow = dot(prevRgb, vec3(0.299, 0.587, 0.114));
            if (prevM > 6.0 && fast_prev >= 0.0) {
                float eps_d = 0.05 + 0.25 * lum_slow;
                float fl = fast_new + eps_d;
                float sl = lum_slow + eps_d;
                float divg = max(fl / sl, sl / fl);   // >= 1.0
                // Smooth, EARLY-engaging anti-lag. A hard 1.35x threshold
                // missed GRADUAL changes (a floor pixel slowly darkening
                // as a crate's shadow approaches computes ~1.1-1.3x per
                // frame), so those pixels kept full M and the GI darkening
                // LAGGED the crate by ~28 frames = the smear the user sees.
                // Ramp the cap down from 1.06: a static noisy pixel has
                // fast (3-frame EMA) ~= slow, divg ~1.0 -> keeps long M and
                // stays stable (verified: scene-3 burst px>8=0); a pixel
                // whose GI is genuinely trending gets short M -> tracks the
                // crate tightly AND (being low-M now) triggers the wide
                // variance-guided spatial gather above, which denoises the
                // shorter history. Lag-ghost + noise handled together.
                float t = clamp((divg - 1.06) / 0.34, 0.0, 1.0);
                prevM = min(prevM, mix(28.0, 3.0, t));
                if (divg > 1.30) {
                    prevRgb *= clamp(fast_new / max(lum_slow, 1e-3),
                                     0.25, 4.0);
                }
            }
            // Static cap 64: per-frame fresh-noise fraction drops to
            // ~1.5% — closeup GI stops visibly breathing. Motion cap
            // stays short so lighting still responds while moving.
            // Static cap 48: per-frame fresh-noise fraction ~2%, AND the
            // packed alpha (M*32 + sv*31, max 1567) stays an exact fp16
            // integer. Motion cap stays short for lighting response.
            // Static cap 28 (was 48): measured residual at 48 was 1 LSB,
            // so there is headroom to halve the lighting-change lag
            // (ghost trails) and stay invisible (~2 LSB).
            float Mnew = min(prevM + 1.0, mix(28.0, 12.0, mv));
            float w_h = (Mnew - 1.0) / Mnew;
            gi_indirect = mix(gi_indirect, prevRgb, w_h);
            // Accumulate sky_vis with the SAME weight as the irradiance.
            // This was THE static "broken light" flicker: burst-diffs
            // showed gi_samples=0 bit-stable and the rgb accumulator
            // fully converged (M debug view), yet frames differed by up
            // to 12% - the raw 1/N-quantised sky_vis was stepping the
            // ambient term every frame.
            float sv_acc = clamp(mix(sv_raw, prevSv, w_h), 0.0, 1.0);
            sky_vis = sv_acc;
            float a_enc = clamp(floor(Mnew + 0.5), 0.0, 48.0) * 32.0 +
                          floor(sv_acc * 31.0 + 0.5);
            vec4 storeVal = vec4(gi_indirect, a_enc);
            if (parity0) imageStore(u_gi_hist0, pix, storeVal);
            else         imageStore(u_gi_hist1, pix, storeVal);
            if (parity0) imageStore(u_gi_fast0, pix, vec4(fast_new));
            else         imageStore(u_gi_fast1, pix, vec4(fast_new));
        }
        // ---- A CLOSED ROOM IS DARK (2026-12-07, the owner: "during the day with the door closed there
        //      is still ambient light - why? It's completely shut.") ----
        // The flat ambient (scene.ambient, and the sky term's floor below) stands for light that came
        // in from outside and bounced about. It was added to every surface - and, through the radiance
        // cache, to every bounce ray's hit - whatever surrounded it, floored so that no pixel went black:
        // in a shut room by day it was half the light of the same room with its door open (castle keep,
        // picture mean: 2.4 shut, 4.5 open, 0.0 at night; now 0.6 shut - the gun -, 5.5 open).
        // The traced bounce light above is what really arrives: through the sky, off sunlit and lamp-lit
        // surfaces, off the lit room itself (the radiance cache) - and it no longer holds any flat ambient.
        // Its accumulated brightness, against the sky's, says whether light gets in here at all:
        // open_k 1 where it does (anything outdoors, a room with an open door or a window), falling to 0 where nothing arrives - a shut room is dark but for its lamps. The flat
        // ambient (ambient_strength below, so the sky floor and reflections too) and the bounce rays'
        // share of it are scaled by open_k. Where no bounce light is traced (terrain, gi_samples 0)
        // open_k stays 1, as before. kOpenLo / kOpenHi: measured, docs/ARCHITECTURE.md "A closed room is dark".
        {
            const vec3  kLumO = vec3(0.2126, 0.7152, 0.0722);
            const float kOpenLo = 1e-4, kOpenHi = 1e-3;      // (shut keep: < 5e-5; its open door lights the far walls 2e-4 .. 1e-3; outdoors > 0.1)
            float o_ratio = dot(gi_indirect, kLumO) / max(dot(scene.sky_color.rgb, kLumO), 1e-6);
            open_k = smoothstep(0.0, 1.0, log2(max(o_ratio, 1e-8) / kOpenLo) / log2(kOpenHi / kOpenLo));      // (on a log scale: a doorway's little light already counts)
        }
        // PEOPLE-11b: THE BOUNCE ON PEOPLE. The bounce strength (0.3 as shipped) thins the traced bounce for every surface and the
        // flat light of the place makes up for it - but in shade beside sunlit ground the flat part is small by design (the sky
        // is hidden) and the thinned bounce is most of what there is: measured under a beach parasol, 10 % of the sun's light
        // on skin where the sand's bounce and the sky from the sides bring about twice that - with the picture's contrast, a
        // face near black beside shaded sand that reads well. A person's pixels take the bounce in full where their
        // place is open (the openness above: sky and sunlit hits), as set where it is not (a room keeps its look).
        gi_indirect *= person ? mix(gi_strength, 1.0, smoothstep(0.0, 0.5, sky_vis) * people_day) : gi_strength;
        gi_w = gi_strength;      // (the flat share, gi_inj, is added below once the ambient is known)
        // sky_vis was assigned the ACCUMULATED value inside the temporal
        // block above; never consume the raw per-frame ray count here.
    }

    // ---------------------------------------------------------------
    //  Ambient + sky bounce — mirrors cube.frag's ambient_ground +
    //  ambient_sky split. ambient_ground is the "windowless room
    //  reflection" constant that AO can darken but never fully kills;
    //  ambient_sky is the open-sky contribution that fades when sky_vis
    //  drops (deep crevices). Without the split, per-pixel PCSS
    //  collapsing to shadow=1 + RTAO collapsing to ao=0 zeroes BOTH
    //  ambient and sun → pure black pixels (the scattered-black bug).
    // ---------------------------------------------------------------
    // (the bent direction of the AO, when on: sky light from the open side of a corner)
    float up = clamp(ao_bent.y * 0.5 + 0.5, 0.0, 1.0);
    // Warm-bias the ambient sky tint (12 % sun colour). See the matching
    // block in cube.frag — the raw saturated Rayleigh blue reads as
    // steel-blue on pure-shadow surfaces; bounce light off warm
    // geometry tonally lifts real shadows toward neutral.
    // ---- PBR surface terms (shared by sun, ambient and point lights) ----
    vec3  Vv  = normalize(view_vec);
    float NoV = clamp(dot(N, Vv), 1e-4, 1.0);
    vec3  F0  = mix(vec3(0.04), albedo, metallic);
    if (material_id == 10) F0 = vec3(0.025);          // (the cornea: n 1.376)
    if (material_id == 4)  F0 = vec3(people_skin_f0(skin_spec));      // (skin: ~0.028, less in the cavities - the map's specular)
    vec3  diff_albedo = albedo * (1.0 - metallic);
    // (CAR PAINT's base: metallic flakes give part of the colour back as a mirror and the paint darkens and
    //  deepens toward grazing angles - the colour's "flop"; the coat's strength by its roughness)
    if (cpaint) {
        cc_k = 1.0 - smoothstep(0.12, 0.6, cc_r);
        if (material_id == 13) {
            float flop = sqrt(NoV);
            vec3  deep = albedo * albedo / max(max(albedo.r, max(albedo.g, albedo.b)), 0.02);      // (more saturated)
            albedo = mix(deep * 0.6, albedo * 1.12, flop);
            F0 = mix(vec3(0.04), albedo, 0.30);
            diff_albedo = albedo * 0.70;
        }
    }
    float a_r = max(roughness * roughness, 0.002);
    // Leaves / blades: the G-buffer normal is the crown's (a blob's, a little jittered per leaf),
    // but the pixel is a mass of small leaves turned every which way. At the crown's outline that
    // normal is edge-on, and the split-sum Fresnel there (0.2 at N.V 0.05 against 0.03 face-on)
    // made the sky's reflection four times the leaves' own ambient light: a pale, sky-coloured
    // rim round every bush and crown, day and night (the owner's "light border"). The leaves'
    // reflection is taken at their mean facing instead, |cos| >= 0.5.
    vec2  dfg = env_brdf_approx(leafy ? max(NoV, 0.5) : NoV, roughness);
    // Multi-scatter energy compensation (Fdez-Aguera 2019 / Kulla-Conty):
    // single-scatter GGX loses energy on rough surfaces.
    vec3  ms_comp = 1.0 + F0 * (1.0 / max(dfg.x + dfg.y, 1e-3) - 1.0);
    vec3  F_env = F0 * dfg.x + dfg.y;
    // (CAR PAINT's coat: its share of the light from the surroundings - Fresnel 0.04 face-on toward 1 at
    //  grazing - and what it leaves the paint under it)
    float cc_a = max(cc_r * cc_r, 0.0006);
    float cc_Fe = 0.0;
    if (cpaint) { vec2 cdfg = env_brdf_approx(NoV, cc_r); cc_Fe = (0.04 * cdfg.x + cdfg.y) * cc_k; }
    vec3 sky_tint = mix(scene.sky_color.rgb, scene.sun_color.rgb, 0.12);
    float ambient_strength = clamp(scene.rt_params.z, 0.0, 1.0) * open_k;      // (open_k: "A CLOSED ROOM IS DARK" above)
    // ambient.a is `terrain_ao_punch` on the C++ side (descriptors.cpp line
    // 341 packs it there), NOT a strength multiplier. cube.frag does
    // `ambient.rgb * rt_params.z` only — multiplying by `ambient.a` here
    // (as the earlier port did) zeroed the entire ambient term whenever
    // terrain_ao_punch was 0, producing literal black on castle walls.
    vec3 ambient_ground = scene.ambient.rgb * ambient_strength;
    vec3 ambient_sky    = sky_tint * 0.45 * ambient_strength;
    if (material_id == 3) {   // baked horizon AO, as cube.frag (was missing here)
        vec2 aux_uv = clamp(world_pos.xz / 2048.0 + 0.5, vec2(0.0), vec2(1.0));
        // Baked terrain horizon visibility (hills / gullies / slopes
        // occluding their own sky). Was floored at 0.45, so a deep gully
        // lost at most 55 % of its sky light - narrow ground stayed far
        // too bright. Near-full range now (0.08 floor).
        float hv = textureLod(u_terrain_aux, aux_uv, 0.0).g;
        // The bake covers the home tile only. Read clamped beyond it, its edge
        // row was drawn out as dark ruled lines over the land east / west /
        // north / south of home: fade to open sky over the tile's last metres.
        vec2 aq = abs(world_pos.xz);
        hv = mix(hv, 1.0, smoothstep(1024.0 - 40.0, 1024.0 - 4.0, max(aq.x, aq.y)));
        ambient_sky *= mix(0.08, 1.0, hv * hv * (3.0 - 2.0 * hv));
    }
    // sky_factor: cube.frag uses smoothstep(0, 0.6, sky_vis) floored at
    // 0.10. Same here so deep cracks still pick up a tiny sky leakage.
    // 0.70 upper edge (was 0.60) + lower 0.06 floor: partially enclosed
    // areas (corners, doorways, under-arches) read noticeably darker
    // while open ground keeps full sky ambient.
    // (a person by day: sky_vis is the openness of PEOPLE-11 - a third of the rays open is an open-sided shelter, not a room)
    float sky_factor   = mix(0.06, 1.0, smoothstep(0.0, person ? mix(0.7, 0.45, people_day_k) : 0.7, sky_vis));
    // Non-terrain receivers attenuate the ground term too (else interior
    // brick reads as bright as exterior), but with a 0.25 floor so we
    // never collapse to true black.
    // (2026-11-28, the owner: rocks close by "very dark and noisy". A face turned DOWN - the underside of a
    //  ledge, an overhang - sees no sky, so the ground's bounce was cut to 18 % and the occlusion squared on
    //  top: near black, and the occlusion's noise squared with it. What lights such a face is the ground's
    //  bounce under it: for faces turned down the floor is 40 % and the occlusion's response linear.)
    float face_down = 1.0 - smoothstep(-0.25, 0.3, N.y);
    float ground_atten = (material_id == 3) ? 1.0
                                            : mix(mix(0.18, 0.40, face_down), 1.0, sky_factor);
    vec3 ambient_combined = mix(ambient_ground * ground_atten,
                                 ambient_sky    * sky_factor, up);
    // THE LIGHT IN A CROWN IS NOT THE SKY'S BLUE (2026-11-30, "blue tint on distant forest"): the shaded side of
    // a wood, lit by the sky alone, came out teal - blue light on green leaves. What reaches a leaf in shade has
    // mostly come through and off other leaves, which take the blue out of it and put green in: the same
    // brightness, two thirds of the way to the hue of leaf-filtered light.
    // PEOPLE-1: THE AMBIENT LIGHT HAS A DIRECTION. Indoors and in shade the sky's share is gone and what is
    // left is one tone from every side - a shirt was a flat patch of its colour. Light in a room comes
    // from above (the ceiling, the lamps, the upper windows) and what faces the floor gets the floor's
    // bounce only: 1.25 for what faces up, 0.55 for what faces down, most where the sky is hidden
    // (out in the open the sky / ground mix above does this already).
    // ... and from ONE SIDE: a standing body is mostly upright faces, which a top-to-bottom change
    // leaves alone (measured: 2 % on a shirt). The light of a place is strongest from where the sun is
    // - the brighter half of the sky, the sunlit ground and walls on that side, the windows that let it
    // in - so the side of a figure turned that way is the lit one and the other falls off: a direction
    // fixed in the world (it does not swim with the camera), half-wrapped so that the far side is
    // darker, not black.
    if (pfx) {
        float upk = smoothstep(-1.0, 1.0, N.y);
        vec3  key = normalize(vec3(L.x, 0.0, L.z) * 0.85 + vec3(0.0, 0.55, 0.0));
        float side = pow(clamp(dot(N, key) * 0.5 + 0.5, 0.0, 1.0), 1.35);
        float form = mix(0.62, 1.18, upk) * mix(0.50, 1.50, side);
        ambient_combined *= mix(1.0, form, 1.0 - 0.45 * sky_factor);
    }
    if (leafy) {
        float al = dot(ambient_combined, vec3(0.2126, 0.7152, 0.0722));

        ambient_combined = mix(ambient_combined, al * vec3(0.95, 1.06, 0.60), 0.66);
    }
    // AO multiplies the combined term. 0.08 floor matches the residual
    // brightness forward shows in deeply-shadowed pixels (tiny GI bounce
    // + temporal-smoothed RTAO). Empirical sweep: removing the floor
    // regresses all scenes 0.03-0.05% mean SAD even though cube.frag has
    // no floor of its own — likely because forward's SVGF temporal
    // smoothing averages the per-pixel collapses out where mine can't.
    // Quadratic AO response: open areas (ao ~1) keep their brightness,
    // but occluded corners get pushed much darker before the floor —
    // the "dark where it should be dark" contact look. Floor lowered
    // 0.08 -> 0.05 (still above the scattered-black-pixel regime).
    // (the game's rule for its foliage: occlusion only comes in with distance - close by a
    // crown's leaves would speckle each other)
    // (all its foliage ids, so also the scatter's plants - flowers, ferns, bushes: material 1 with
    //  the leaf flag; their feet get their shade from the paste in scatter.frag instead)
    if (material_id == 2 || leafy) ao = mix(1.0, ao, clamp(cam_dist * 0.005, 0.0, 1.0));
    float ao_floored = mix(0.05, 1.0, mix(ao * ao, ao, 0.7 * face_down));
    // Diffuse ambient keeps the energy the specular lobe did not take.
    vec3 ambient_term = diff_albedo * (1.0 - F_env) * ambient_combined * ao_floored;
    // PEOPLE-9: THE LIGHT FROM BELOW (2026-12-09, "peoplelit"). Under a roof all light comes from above, so a face turned
    // to the ground - the chin's underside, a cheek bulging over a smile, cloth tucked in under the bust - had the floor's
    // 40 %, times the form's 0.62, times its own and the fine occlusion squared: a black line under the jaw. What lights
    // it is the floor and the body under it, lit by the same place: a floor of a quarter of what a level face here
    // gets (ground albedo ~0.25 - 0.35), not occluded further (the neck and chest it faces are lit skin themselves).
    if (pfx) {
        float below = 1.0 - smoothstep(-0.6, 0.05, N.y);
        vec3  level = mix(ambient_ground * mix(0.18, 1.0, sky_factor), ambient_sky * sky_factor, 0.5);
        ambient_term = max(ambient_term, diff_albedo * (1.0 - F_env) * level * (0.28 * below));
    }
    // The bounce rays' share of the flat ambient (A CLOSED ROOM IS DARK, above), as it was traced before - a hit
    // of albedo ~0.5 took 0.6 x scene.ambient, half the rays a second bounce of the same: ~0.35 per ray that
    // hits - now gated by open_k. (Taken from this pixel's own ambient_combined instead, the shaded walls
    // outdoors came out 3 % darker than before: measured, docs/ARCHITECTURE.md "A closed room is dark".)
    gi_inj = (1.0 - sky_vis) * 0.35 * open_k * scene.ambient.rgb * gi_w;
    gi_indirect += gi_inj;
    // Specular ambient: sky / ground radiance in the reflection direction
    // through the split-sum env BRDF, occluded by sky visibility + AO.
    vec3 spec_ambient;
    {
        vec3  Rr   = reflect(-Vv, N);
        float up_r = smoothstep(-0.15, 0.35, Rr.y);
        vec3  env  = mix(ambient_ground * ground_atten, sky_tint * ambient_strength * sky_factor, up_r);
        float rr_r = cpaint ? cc_r : roughness, rr_a = cpaint ? cc_a : a_r;      // (the lobe the ray takes: car paint's coat)
        float so   = spec_occlusion(NoV, ao_floored * sky_factor, rr_r);
        // Specular occlusion by the bent cone (scene.lp_flags bit 2): the open cone has the
        // aperture cos = sqrt(1 - ao) about the bent direction; a reflection leaving outside it
        // is occluded, in proportion to how occluded the surface is.
        if ((scene.lp_flags.x & 2) != 0 && ao < 0.999) {
            float cos_c = sqrt(max(1.0 - ao, 0.0));
            so *= mix(1.0, smoothstep(cos_c - 0.3, cos_c + 0.2, dot(ao_bent, Rr)), 1.0 - ao);
        }
        vec3  env_g = env;      // (the sky / ground gradient and its occlusion, before the ray: car paint's base lobe)
        float so_g  = so;
        // Ray-traced glossy reflections (roughness < 0.6, < 60 m): one
        // GGX-sampled ray per pixel (frame-varying; TAA / DLSS integrate it).
        // Hit = the GI's sun-visibility-lit surface estimate, miss = sky.
        // Ray Reconstruction quality mode (rt_flags.x bit 1): RR resolves a
        // 1-ray lobe cleanly, so rougher surfaces and far ones are traced
        // too (roughness < 0.85, < 150 m, 300 m rays) instead of falling
        // back to the sky / ground gradient.
        g_rq_leaf_solid = false;
        bool  rr_q = (scene.rt_flags.x & 2) != 0;
        float rt_w = rr_q
            ? (1.0 - smoothstep(0.55, 0.85, rr_r)) * (1.0 - smoothstep(110.0, 150.0, cam_dist))
            : (1.0 - smoothstep(0.35, 0.6, rr_r)) * (1.0 - smoothstep(40.0, 60.0, cam_dist));
        if (rt_w > 0.01 && scene.rt_flags.x != 0 && !foliage && material_id != 9) {      // (hair: from the strands, below - no ray)
            vec2 fs = vec2(float(scene.rt_flags.w & 63)) * vec2(0.618, 0.382);
            float u1 = hash12(gl_FragCoord.xy + fs * 37.0);
            float u2 = hash12(gl_FragCoord.xy * 1.37 + fs * 91.0 + 5.0);
            // GGX half-vector sample around N (Walter 2007).
            float a2s = rr_a * rr_a;
            float cth = sqrt((1.0 - u1) / max(1.0 + (a2s - 1.0) * u1, 1e-5));
            float sth = sqrt(max(0.0, 1.0 - cth * cth));
            float ph  = 6.2831853 * u2;
            vec3 tup = abs(N.y) < 0.99 ? vec3(0, 1, 0) : vec3(1, 0, 0);
            vec3 tx  = normalize(cross(tup, N)), ty = cross(N, tx);
            vec3 Hs  = normalize(tx * (sth * cos(ph)) + ty * (sth * sin(ph)) + N * cth);
            if (material_id == 15) Hs = bm_sample_h(N, u1, ph);      // (brushed metal: its own lobe)
            vec3 rd  = reflect(-Vv, Hs);
            if (dot(rd, N) > 0.01) {
                vec3 ro = wp_safe + N * 0.03;
                float th;
                vec3 refl;
                // (scene.lp_flags bit 32: a short screen march first - a hit takes last frame's light there)
                vec3 sm_rad;
                if ((scene.lp_flags.x & 32) != 0 &&
                    lp_screen_march(ro, rd, clamp(cam_dist * 0.5, 4.0, 40.0),
                                    hash12(gl_FragCoord.xy + fs * 53.0 + 17.0), sm_rad)) {
                    refl = sm_rad;
                } else
                if (closest_hit_m(ro, rd, rr_q ? 300.0 : 120.0, 0x08u, th)) {      // (0x08: the reflection mask - far small instances are out of it, rt.cpp kRtMaskGiRefl)
                    vec3 hp = ro + rd * th;
                    vec3 hn = lp_hit_normal(rd);
                    // THE LIGHT AT A REFLECTION HIT (2026-12-10, "the mall's polished floor at night barely mirrors the
                    // lit shop windows and signs"): it had only the flat ambient and the sun - goods behind a shop
                    // window were lit by a black night sky, and signs and lamp lenses were not in the structure at all.
                    // Now: a self-lit hit shows its own light (rt.cpp puts them in the reflection mask); a lit hit gets
                    // the irradiance cache's light where its cell has one (the room's bounce light: lamps, lit walls),
                    // the flat ambient only by that cell's sky share, ONE lamp picked from the light list with one
                    // shadow ray, and the sun's ray only when there is a sun to speak of. (The specular path: none of
                    // this goes through the lamp-shadow denoiser's diffuse split.)
                    if (!lp_hit_glow(refl)) {
                        vec3 halb = (rd.y < -0.3 && hp.y < 23.5) ? vec3(0.33, 0.45, 0.27)
                                                                 : vec3(0.55, 0.50, 0.44);
                        halb = lp_hit_albedo(halb);
                        vec3 hl = scene.ambient.rgb * ambient_strength * 0.8;
                        vec3 h_irr; float h_sv;
                        if ((scene.rt_flags.x & 32) != 0 && ic_read(ic_hash(hp, ic_axis(hn, 0.5), vec3(0.0), 0), h_irr, h_sv))
                            hl = hl * h_sv + h_irr;
                        if (scene.sun_color.a * max(scene.sun_color.r, scene.sun_color.g) > 0.02 &&
                            !any_hit_m(hp + hn * 0.02, L, 200.0, 0x01u))
                            hl += scene.sun_color.rgb * scene.sun_color.a * 0.6;
                        if (vl_on()) {
                            float vwr;
                            int vi = vl_pick(hp, hn, -rd, vl_ign(gl_FragCoord.xy, scene.rt_flags.w, 41.0), vwr);
                            if (vi >= 0) {
                                VlLight vL = vl_light(vi);
                                vec3 vld; float vd;
                                vec3 vc = vl_at(vL, hp, vld, vd);
                                float vndl = (vl_flags(vL) & VL_FLAG_GLOW) != 0 ? max(0.3 + 0.7 * dot(hn, vld), 0.0) : max(dot(hn, vld), 0.0);
                                if (vndl > 0.0 && ((vl_flags(vL) & VL_FLAG_SHADOW) == 0 ||
                                    !any_hit_m(hp + hn * 0.02, vld, max(vd - max(2.6 * vL.col_size.w, 0.1), 0.05), 0x01u)))
                                    hl += vc * (vndl * min(vwr, kVlPickCap));
                            }
                        }
                        refl = halb * hl;
                    }
                } else {
                    refl = mix(ambient_ground, sky_tint * ambient_strength, smoothstep(-0.15, 0.35, rd.y));
                    // (car paint's coat is a mirror: the sky it shows is the drawn sky's own - the sky-view LUT
                    //  in that direction, pale at the horizon, deep overhead, bright toward the sun - so a
                    //  car's flank carries the horizon's line; as ground_haze.glsl reads it)
                    if (cpaint && scene.atmo_params.x > 0.5 && rd.y > -0.05) {
                        float e_c  = max(asin(clamp(rd.y, 0.0, 1.0)), 0.025);
                        float az_c = (dot(rd.xz, rd.xz) > 1e-8 && dot(L.xz, L.xz) > 1e-8)
                                   ? acos(clamp(dot(normalize(rd.xz), normalize(L.xz)), -1.0, 1.0)) : 0.0;
                        vec3 sky_c = textureLod(u_skyview, vec2(az_c / 3.14159265, 0.5 + 0.5 * sqrt(e_c / 1.5707963)), 0.0).rgb
                                   * scene.sun_color.rgb * (scene.sun_color.a * scene.atmo_params.y * max(scene.atmo_params.w, 0.0));
                        refl = mix(refl, sky_c, smoothstep(-0.05, 0.03, rd.y));
                    }
                }
                float so_rt = spec_occlusion(NoV, ao_floored, rr_r);
                if (material_id == 15) refl *= mix(sky_factor, 1.0, 0.2);      // (brushed metal under a roof: what it mirrors there is lit by the room's lamps, not by the sky - the lamp loop adds that)
                env = mix(env, refl, rt_w);
                so  = mix(so, so_rt, rt_w);
                spec_ambient = env * F_env * ms_comp * so;
            } else {
                spec_ambient = env * F_env * ms_comp * so;
            }
        } else {
            spec_ambient = env * F_env * ms_comp * so;
        }
        // (car paint: the base's broad lobe from the gradient, under the coat; the coat's mirror - the ray's - on top)
        if (cpaint) spec_ambient = env_g * F_env * ms_comp * so_g * (1.0 - cc_Fe) + env * cc_Fe * so;
    }
    // An eye (material 10): the lids and the corners hold back the sky and its reflection
    // (people.glsl people_eye: the occlusion in gbuffer1.b).
    // PEOPLE-12 (2026-12-10, "black eyes in the shade"): an eye sits in its socket, where the fine occlusion and the capsules
    // leave 0.3 - 0.5 - squared like a crease of skin, times the lids' own (eye_ao): 5 - 10 % of the place's light on the white
    // of an eye, a black hole in a shaded face. A globe is wet and translucent - light from the cheek, the nose and the lids
    // goes into it and round: its occlusion counts once and never under 0.55.
    if (material_id == 10) {
        spec_ambient *= eye_ao;
        ambient_term = diff_albedo * (1.0 - F_env) * ambient_combined * (mix(0.55, 1.0, ao) * eye_ao);
    }
    // The mouth's inside (17, people.glsl people_in_mouth): only what comes in through the lips - the sky's light and
    // its reflection (twice: the reflection needs the open sky in one direction)
    if (material_id == 17) { spec_ambient *= eye_ao * eye_ao; ambient_term *= eye_ao; }
    if (cpaint) ambient_term *= 1.0 - cc_Fe;      // (car paint: what the coat reflects does not reach the paint)
    // Cloth (11): the sky's and the ground's light as a sheen instead of the plain reflection -
    // the sheen colour (people_light.glsl) times the lobe's directional albedo, which rises toward
    // the grazing rim (a fit of mine, 0.15 + 0.6 (1 - N.V)^3; the reference's table is not read).
    if (material_id == 11) {
        vec3  Rr  = reflect(-Vv, N);
        vec3  env = mix(ambient_ground * ground_atten, sky_tint * ambient_strength * sky_factor, smoothstep(-0.15, 0.35, Rr.y));
        float x = 1.0 - NoV;
        spec_ambient = env * people_sheen_colour(diff_albedo) * (0.15 + 0.6 * x * x * x) * ao_floored;
    }
    // Hair (9): the sky's and the ground's light off the strands, not off the head's shell (people_light.glsl
    // people_hair_env - HAIRLIT 2026-12-09: as a glossy shell it took the shell's grazing Fresnel all round the crown: a
    // pale wet sheen with the sun anywhere, or none).
    if (material_id == 9) {
        vec3  Rc;
        float A = people_hair_env(hair_T, N, Vv, Rc);
        vec3  env = mix(ambient_ground * ground_atten, sky_tint * ambient_strength * sky_factor, smoothstep(-0.15, 0.35, Rc.y));
        spec_ambient = env * A * spec_occlusion(NoV, ao_floored * sky_factor, roughness);
    }
    // sky_fill drops out as a separate term — it's been folded into
    // ambient_sky above. Zero it so the addition below stays valid.
    vec3 sky_fill = vec3(0.0);

    // Lawn blades shade whatever stands in them: the foot of a wall, a
    // rock, a post, a crate. Only for surface points inside the blade layer
    // and near the camera (further out the blades are sub-pixel).
    float lawn_gy = 0.0;
    bool  lawn_rx = false;
    // (THE HOME TILE ONLY, 2026-12-12: u_lawn_height is the home tile's ground, 2048 m. Beyond it the read was clamped to
    //  the tile's edge - the height of a place a kilometre off - and wherever a surface happened to lie within a blade's
    //  height of THAT, it was shaded by blades that are not there: a circle of dark streaks 18 m round the eye on the
    //  airfield's apron (x 1300) and a stipple on the launch apron, the office's wall and the gun in the hand (x 1500).)
    vec2 lawn_uv = world_pos.xz / 2048.0 + 0.5;
    bool lawn_in = all(greaterThan(lawn_uv, vec2(0.001))) && all(lessThan(lawn_uv, vec2(0.999)));
    if (lawn_in && cam_dist > 1.0 && cam_dist < 18.0 && material_id != 3 && scene.grass_rm_params2.y > 0.5) {
        lawn_gy = textureLod(u_lawn_height, clamp(lawn_uv, 0.0, 1.0), 0.0).r;
        float lawn_bh = clamp(scene.grass_rm_params.x, 0.05, 3.0) * 0.36;
        lawn_rx = world_pos.y < lawn_gy + lawn_bh * 1.05 && world_pos.y > lawn_gy - 0.3;
    }
    vec3 lawn_p = world_pos + N * 0.012;
    if (lawn_rx && ndl > 0.0 && shadow < 0.98)
        shadow = 1.0 - (1.0 - shadow) * mix(1.0, grass_blade_vis(lawn_p, lawn_gy, L, 0.02), 0.7);

    // Screen-space contact shadow (contact_shadow.glsl; scene.lp_flags bit 1): what the traced
    // shadow does not see - grass, flowers, relief, far tree cards, people - throws a short
    // shadow where it stands. Leaves as blockers let some light by (the reference weighs a
    // foliage blocker by its brightness); leaves on leaves count half (a crown or a lawn would
    // otherwise go dark all through).
    if ((scene.lp_flags.x & 1) != 0 && (ndl_raw > 0.0 || leafy) && shadow < 0.995 && cam_dist < 400.0 &&
        scene.rt_params.w > 1e-3) {
        float cs_len = max(mix(0.2, 1.2, abs(Ng.y)), min(cam_dist * 0.03, 8.0));
        vec3  cs_p = wp_safe + Ng * clamp(cam_dist * 0.002, 0.005, 0.5);
        float cs_j = ign(gl_FragCoord.xy + vec2(float(scene.rt_flags.w & 63) * 5.588238));
        vec2  cs_uv;
        float cs_occ = contact_shadow(u_depth, cs_p, L, cs_len, cs_j, cs_uv);
        if (cs_occ > 0.0) {
            vec4 cs_g1 = textureLod(u_gbuffer1, cs_uv, 0.0);
            bool cs_leaf = cs_g1.a > 0.83;
            if (cs_leaf) {
                vec3 cs_alb = textureLod(u_gbuffer0, cs_uv, 0.0).rgb;
                cs_occ *= clamp(1.0 - dot(cs_alb, vec3(0.2126, 0.7152, 0.0722)) * 0.875, 0.0, 1.0);
                if (leafy) cs_occ *= 0.5;
            }
            shadow = 1.0 - (1.0 - shadow) * (1.0 - cs_occ * clamp(scene.rt_params.w, 0.0, 1.0));
        }
    }

    // Sun term.
    // No shadow rays below N.L 0.04: fade the (untested) sun to 0 there
    // instead of letting up to 4 % leak into shadowed terminator areas.
    float term_fade = (ndl_raw > 0.04) ? 1.0 : smoothstep(0.0, 0.04, ndl_raw);
    // Sun hidden behind a far mountain (sun_horizon.glsl) and cloud shadow:
    // one factor for EVERY direct-sun term below (Lambert, specular, and the
    // leaf wrap / transmission lobes).
    float sun_gate = cloud_shadow(world_pos) * sun_horizon_lit(u_sun_horizon, world_pos);
    vec3 sun_rad = scene.sun_color.rgb * scene.sun_color.a * ndl * term_fade * (1.0 - shadow) * sun_gate * sun_tint;
    vec3 sun_term;
    {
        vec3  H   = normalize(L + Vv);
        float NoH = clamp(dot(N, H), 0.0, 1.0);
        float VoH = clamp(dot(Vv, H), 0.0, 1.0);
        vec3  F   = f_schlick(F0, VoH);
        // Engine convention: diffuse = albedo * E * N.L (the 1/pi folded
        // into E), so the specular BRDF is scaled by pi to match.
        vec3 spec = d_ggx(NoH, a_r) * v_smith_ggx_correlated(NoV, max(ndl, 1e-4), a_r) * F * ms_comp * kPI;
        if (material_id == 15) spec = bm_d(N, H, NoH, a_r) * v_smith_ggx_correlated(NoV, max(ndl, 1e-4), a_r) * F * ms_comp * kPI;
        sun_term = (diff_albedo * (1.0 - F) + spec) * sun_rad;
        // (car paint: the coat's tight highlight - its lobe no narrower than the sun's disc, 0.27 degrees - over
        //  the paint, which gets what the coat lets through; metallic flakes that face the sun's mirror glint)
        if (cpaint) {
            float a_s = max(cc_a, 0.0045);
            float Fc  = (0.04 + 0.96 * pow(1.0 - VoH, 5.0)) * cc_k;
            float sc  = d_ggx(NoH, a_s) * v_smith_ggx_correlated(NoV, max(ndl, 1e-4), a_s) * Fc * kPI;
            sun_term = sun_term * (1.0 - Fc) + sc * sun_rad;
            if (material_id == 13) sun_term += cc_flake * 9.0 * mix(albedo, vec3(dot(albedo, vec3(0.333))), 0.4) / max(dot(albedo, vec3(0.333)), 0.08) * sun_rad;
        }
    }
    // ASPHALT ON A MESH (16): LIT AS THE GROUND LIGHTS ITS ROAD (2026-12-04). The ground has a light of its own
    // (terrain_rm_main_ground.glsl part 3, terrain_rm_main_gi.glsl - KEEP IN STEP): the sun by a wrapped cosine
    // with the "terrain contrast" power, taken from the surface without its grain as the sun gets low; the sky
    // as a fill of 0.75 (down to 0.30 of it in an object's shadow) plus a quarter of it by Fresnel; and the
    // road's sheen (road_sheen.glsl). A mesh lit by this pass's own rules beside it was a shade darker in the
    // sun and a third brighter in the shade: a line at every join. The surface without its grain: the depth
    // picture's own slope (the G-buffer's normal carries the grain).
    vec3  prb_sun = sun_term / max(diff_albedo, vec3(1e-4)), prb_sheen = spec_ambient; float prb_ao = ao_floored;      // (road_probe.glsl)
    vec3  road_nm = vec3(0.0, 1.0, 0.0);      // (asphalt on a mesh: the surface without its grain, for the sun and the lamps)
    if (road_mesh) {
        float rgl = road_rough_to_gloss_d(roughness);
        vec3  nm = cross(dFdy(world_pos), dFdx(world_pos));
        nm = dot(nm, nm) > 1e-18 ? normalize(nm) : vec3(0.0, 1.0, 0.0);
        if (nm.y < 0.0) nm = -nm;
        if (nm.y < 0.6) nm = vec3(0.0, 1.0, 0.0);              // (a pixel on the mesh's edge: its neighbour is something else)
        road_nm = nm;
        float wf = smoothstep(0.08, 0.45, L.y) * (1.0 - smoothstep(40.0, 160.0, cam_dist));
        vec3  ns = normalize(mix(nm, N, wf));
        float rdif = clamp((dot(ns, L) + 0.12) / 1.12, 0.0, 1.0) * smoothstep(-0.03, 0.05, dot(nm, L));
        rdif = pow(rdif, max(0.25, scene.terrain_extra.x));
        vec3  rsun = scene.sun_color.rgb * (scene.sun_color.a * (1.0 - shadow) * sun_gate) * sun_tint;
        float rao = pow(ao, max(scene.ambient.w, 0.5));
        float rfre = clamp(1.0 - dot(Vv, N), 0.0, 1.0);
        sun_term = diff_albedo * rdif * rsun + road_sheen(N, Vv, L, rgl, rsun, vec3(0.0));
        ambient_term = diff_albedo * scene.sky_color.rgb * (rao * (0.75 * (0.5 + 0.5 * N.y) * mix(1.0, 0.30, shadow) + 0.25 * rfre * rfre));
        spec_ambient = road_sheen(N, Vv, L, rgl, vec3(0.0), scene.sky_color.rgb * rao);
        prb_sun = rdif * rsun; prb_sheen = spec_ambient + road_sheen(N, Vv, L, rgl, rsun, vec3(0.0)); prb_ao = rao;
    }
    // Leaves and needles: scattering instead of plain Lambert.
    //  * wrap diffuse + a warm band at the light/shadow transition
    //    (GPU Gems 1 ch. 16, 'Real-Time Approximations to Subsurface
    //    Scattering'): light bleeds past the terminator of the crown;
    //  * transmission: sun through the leaf when it is lit from behind,
    //    plus a forward-scattering lobe when looking toward the sun
    //    (The Witness' cloud / vegetation shading), thinned where the
    //    surface is edge-on to the light. The shadow ray stands in for
    //    the thickness: more canopy between leaf and sun -> less glow.
    if (leafy) {
        vec3  sunE  = scene.sun_color.rgb * scene.sun_color.a * sun_gate * sun_tint;
        float lit   = 1.0 - shadow;
        float nw    = max(0.0, (ndl_raw + kLeafWrap) / (1.0 + kLeafWrap));
        const float kSw = 0.30;
        float band  = smoothstep(0.0, kSw, nw) * smoothstep(kSw * 2.0, kSw, nw);
        // Light filtered by the leaf: green tissue passes yellow-green,
        // petals pass their own colour.
        float green = clamp((diff_albedo.g - max(diff_albedo.r, diff_albedo.b)) * 8.0, 0.0, 1.0);
        // Petals (non-green, often near white) let far less light through
        // than thin green tissue: their shade side was glowing as bright as
        // the sunlit side.
        vec3  tcol  = diff_albedo * mix(vec3(0.45), vec3(1.75, 1.95, 0.45), green);
        float back  = clamp((0.25 - ndl_raw) / 1.25, 0.0, 1.0);
        float fwd   = pow(clamp(dot(-Vv, L), 0.0, 1.0), 3.0) * clamp(1.25 - abs(ndl_raw), 0.0, 1.0);
        float thin  = mix(0.08, 1.0, lit);
        // Leaves / flowers in shadow sit under a canopy: less sky reaches them.
        // (Only when the blocker is near - a crown within a few metres. In a hill's shadow the
        // grass was darkened to dusk while the ground beside it kept its sky light.
        // VIBE_LEAF_SHADE_OLD=1 -> scene.lp_flags bit 1024: the old rule, in any shadow.)
        float canopy = (scene.lp_flags.x & 1024) != 0 ? 1.0
                     : 1.0 - smoothstep(4.0, 12.0, g_sun_blocker_t);
        ambient_term *= mix(mix(1.0, 0.45, canopy), 1.0, lit);
        vec3  spec_keep = sun_term - diff_albedo * sun_rad;          // specular part computed above
        // (a leaf card is not a glossy sheet: seen toward the sun its highlight turned whole
        // sprays of needles white)
        sun_term = max(spec_keep, vec3(0.0)) * 0.15 +
                   sunE * lit * (diff_albedo * nw * 0.9 + tcol * band * 0.30) +
                   sunE * tcol * (back * 0.40 + fwd * 0.85) * thin;
        if (material_id == 2) {
            // Grass (scatter.frag) and the leaves of trees and bushes (cube.frag): the light through
            // the leaf as the reference game adds it for its
            // foliage shading ids (diffuse lighting shader lighting pass, read
            // from the compiled shader) instead of the lobes above: on the faces turned from the
            // sun, diffuse += max(0, 0.3 - N.L) * 0.2319069 * the (coloured) shadow term - no
            // phase, no thickness. (0.2319069 is against a Lambert term with its 1/pi: x pi here.
            // That it is multiplied by the albedo like the rest of the diffuse is assumed.)
            float trans = max(0.0, 0.3 - ndl_raw) * 0.2319069 * 3.14159265;
            // (The highlight: 0.03, was 0.15. It is worked out with the crown's smooth normal, so a whole
            //  bough facing the sun's mirror direction lit up as one pale grey patch - from a distance
            //  the crown read as a few flat blobs instead of leaves.)
            sun_term = max(spec_keep, vec3(0.0)) * 0.03 + sunE * lit * diff_albedo * (nw * 0.9 + trans);
            // AGAINST THE SUN (2026-11-29, the owner: "leaves are a bit grayish in front of blue
            // sky when looking against the sun"). A crown seen toward the sun is mostly in its own
            // shade, and what is in shade here had only the sky's blue light: grey-green. A real
            // crown glows there - sunlight comes THROUGH the leaves, once and again, yellow-green
            // and saturated. So, looking toward the sun (fwd), a leaf gets light let through its
            // neighbours even where the shadow ray is blocked (thinner the deeper it is: 0.3 of it
            // in full shade), coloured as leaf tissue passes it.
            {
                float toward = pow(clamp(dot(-Vv, L), 0.0, 1.0), 2.0);
                vec3  through = diff_albedo * mix(vec3(1.0), vec3(1.10, 1.50, 0.22), green);   // deep leaf green: the paler tint washed the crown out
                sun_term += sunE * through * toward * mix(0.30, 0.55, lit) * 0.38;
                // UNDER A CROWN, AND INSIDE ONE (2026-12-10; a park tree in Shoreside seen from under its crown in
                // full sun: its leaf pixels 0, 0, 0). The pass's values written out over that view: no NaN, a
                // sound normal, the leaf material, the light of the place and the bounce light as anywhere in
                // shade (open_k 1) - and an albedo several times darker than the same trees' seen from outside, because
                // from underneath one looks at the crown's INSIDE, where the leaves' colour has been darkened for
                // their depth in the crown (veg.vert inner_k, cube.frag crown and the photo's gaps: right from
                // outside, where it stands for the shade the light meets on its way in). In there the shadow ray
                // ends on the next leaf, so the sun's term is nothing; the light let through went only to who
                // looks TOWARD the sun; and the ambient light on such an albedo is under one step of 8 bits.
                // But a crown's inside is lit by what comes THROUGH its leaves: a leaf lit from its far side
                // glows on this one, whichever way one looks at it. So a leaf seen from its far side - from
                // inside the crown (its outward normal turned from the eye) or from underneath (it faces down
                // and the eye looks up at it) - in the shade of something NEAR (canopy: its own crown; a hill's
                // or a house's shade lets nothing through) gets the light let through: half the sun's, in the
                // leaf's colour. From outside a crown's visible leaves face the eye: next to nothing changes
                // there. Not under a roof (a house plant stands in the roof's shade).
                // Seen: build/trshot/tree_d2_3.png (before) and tree_d2_4.png (after), the same minute.
                if (!scene_sheltered(world_pos)) {
                    float inside = smoothstep(0.0, 0.4, -dot(N, Vv));
                    float under  = smoothstep(0.0, 0.5, -N.y) * smoothstep(0.25, 0.6, -Vv.y);
                    sun_term += sunE * through * (max(inside, under) * canopy * (1.0 - lit) * (1.0 - toward) * 0.5);
                }
            }
        }
    }
    // PEOPLE (people.glsl writes them): SKIN (material 4) and HAIR (9).
    //  * Skin: the oil on it is two lobes - most of the highlight a little sharper than the
    //    surface's roughness, a sixth of it broad (F0 0.028); the diffuse light reaches past the
    //    terminator, red furthest (light that went under the skin; the screen-space blur of
    //    skin_blur.frag does the rest, over the lit picture).
    //  * Hair (2026-12-01): strands, not a surface - the reference's three-lobe strand model
    //    (people_light.glsl people_hair_spec: R, TT, TRT) about each pixel's own strand direction
    //    (gbuffer1.b, people_gbuf.glsl), and a wrapped multiple-scattering term (people_hair_multi).
    //  * An eye (10): the cornea's sharp highlight (its occlusion holds it back in the corners), a
    //    soft wrapped diffuse for the white (light goes into it). The iris was read through the
    //    cornea already (people.glsl people_eye).
    //  * Cloth (11): the reference's cloth sheen (people_cloth_spec) in place of the plain highlight.
    if (material_id == 11) {
        sun_term = (diff_albedo + people_cloth_spec(N, Vv, L, diff_albedo, roughness) * kPI) * sun_rad;
        cloth_lost += dot(scene.sun_color.rgb, vec3(0.2126, 0.7152, 0.0722)) * scene.sun_color.a * ndl * term_fade * shadow * sun_gate;
    }
    if (material_id == 10) {
        vec3  sunE = scene.sun_color.rgb * scene.sun_color.a * sun_gate * sun_tint;
        float lit  = 1.0 - shadow;
        vec3  He   = normalize(L + Vv);
        // (the sun's glint on the cornea - the catch-light: its lobe spread to alpha 0.06, the same
        //  energy, so that it is a dot of 2 - 3 pixels close up instead of a sub-pixel spark the
        //  temporal filter averages away; about 3x the brightness of the sunlit skin round it)
        float ae   = max(a_r, 0.06);
        float Fe   = f_schlick(vec3(0.025), clamp(dot(Vv, He), 0.0, 1.0)).x;
        float spec = d_ggx(clamp(dot(N, He), 0.0, 1.0), ae) * v_smith_ggx_correlated(NoV, max(ndl, 1e-4), ae);
        vec3  wk   = vec3(0.26, 0.20, 0.17);
        vec3  wrap = clamp((vec3(ndl_raw) + wk) / (1.0 + wk), 0.0, 1.0);
        sun_term = sunE * lit * (diff_albedo * (1.0 - Fe) * wrap * mix(1.0, eye_ao, 0.5) +
                                 vec3(spec * Fe * kPI * ndl * term_fade * eye_ao));
    }
    // (the sun into the mouth: the traced copy of a head has its mouth shut and is looked through so close to the face -
    //  nothing shadows the inside, it stood in full sun beside a shaded cheek. Only what the opening lets in, cubed)
    if (material_id == 17) sun_term *= eye_ao * eye_ao * eye_ao;
    if (material_id == 4 || material_id == 9) {
        vec3  sunE = scene.sun_color.rgb * scene.sun_color.a * sun_gate * sun_tint;
        float lit  = 1.0 - shadow;
        vec3  Hs   = normalize(L + Vv);
        float NoHs = clamp(dot(N, Hs), 0.0, 1.0), VoHs = clamp(dot(Vv, Hs), 0.0, 1.0);
        if (material_id == 4) {
            // (2026-12-08 "skinlit": the lobes and the wrap in people_light.glsl people_skin_spec / people_skin_wrap - the
            //  lamps and the hand lamp use them too; F0 from the map's specular x cavity instead of a fixed 0.028)
            float Fs;
            float lobe = people_skin_spec(N, Vv, L, NoV, roughness, F0.x, Fs);
            // (2026-12-07: 0.32 0.15 0.10 - with skin_blur.frag spreading the light under the skin as well, a thin
            //  ear lit from the side glowed red twice over)
            vec3  wrap = people_skin_wrap(ndl_raw);
            vec3  sp_s = sunE * lit * vec3(lobe * kPI * ndl * term_fade);
            sun_term = sunE * lit * diff_albedo * (1.0 - Fs) * wrap + sp_s;
            skin_spec_lit += sp_s;
        } else {
            // (the multiple-scattering share: the reference keeps it per material - kPeopleHairScatter here, people_light.glsl)
            // (HAIRLIT 2026-12-09: the light that reaches a strand on the shell's side away from the sun had to cross the head
            //  and the hair - it was lit in full. HAIR2 2026-12-09: people_hair_sun, the lobes and the scattering each
            //  with its own width of step into shade, in place of a hard exp(-32 (-N.L)) on both)
            vec2 hs = people_hair_sun(ndl_raw);
            sun_term = sunE * lit *
                       (people_hair_spec(hair_T, Vv, L, diff_albedo, roughness) * kPI * hs.x +
                        people_hair_multi(hair_T, Vv, L, diff_albedo, lit) * kPeopleHairScatter * hs.y);
        }
    }
    // Light thrown up by the water onto what stands over it and faces it (refl_caustic above).
    {
        vec3 rc = leafy ? vec3(0.0) : refl_caustic(world_pos, N, L);
        sun_term += diff_albedo * rc;
        // VIBE_DEBUG_REFL_CAUSTICS=1: its contribution in magenta, x 20 (water_flags.y = 2)
        if (scene.water_flags.y > 1.5) sun_term += vec3(1.0, 0.0, 1.0) * (20.0 * dot(rc, vec3(0.2126, 0.7152, 0.0722)) / max(scene.sun_color.a, 1e-3));
    }

    // ---------------------------------------------------------------
    //  Material-id tweaks
    // ---------------------------------------------------------------
    // Per-material tweaks (Phase 5):
    //   2 (wood)    — no change (default Lambert reads right)
    //   3 (terrain) — boosted ambient to match the open-sky shading
    //                 cube.frag does on terrain pixels
    //   4 (a person's skin since 2026-11-27: see PEOPLE above; was grass, unused)
    //   5 (emissive) — pass albedo through unchanged (brushes already
    //                  baked emissive colour into albedo)
    if (material_id == 3) {
        ambient_term *= 1.3;
        sky_fill     *= 1.2;
    } else if (material_id == 5) {
        sun_term     += albedo;       // emissive pass-through
    }

    // ---------------------------------------------------------------
    //  Point lights — variable list driven by push constant. Muzzle
    //  flash, lanterns, future fires all share this loop; the CPU
    //  packs up to 4 active lights per frame.
    // ---------------------------------------------------------------
    vec3 point_term = vec3(0.0);
    float p2_lamp_shade = 1.0;      // (the least a lamp kept by the capsules here - VIBE_PEOPLE_CAPS_DEBUG=4)
    for (int i = 0; i < 2; ++i) {   // slots 2-3 carry the clutter shadow matrix
        float radius = pc.light_pos[i].w;
        if (radius < 1e-3) continue;
        vec3 lp = pc.light_pos[i].xyz;
        vec3 to = lp - world_pos;
        float d2 = dot(to, to);
        float r2 = radius * radius;
        if (d2 >= r2) continue;
        vec3 ld = to * inversesqrt(d2);
        float pndl = max(dot(N, ld), 0.0);
        if (pndl <= 0.0) continue;
        float fall = 1.0 - clamp(sqrt(d2) / radius, 0.0, 1.0);
        fall = fall * fall;
        vec3 Hp = normalize(ld + Vv);
        vec3 Fp = f_schlick(F0, clamp(dot(Vv, Hp), 0.0, 1.0));
        vec3 sp = d_ggx(clamp(dot(N, Hp), 0.0, 1.0), a_r) *
                  v_smith_ggx_correlated(NoV, pndl, a_r) * Fp * ms_comp * kPI;
        if (material_id == 11) sp = people_cloth_spec(N, Vv, ld, diff_albedo, roughness) * kPI;
        if (road_mesh) { sp = vec3(0.0); Fp = vec3(0.0); }      // (a road takes local lights as the ground does: no highlight of its own)
        point_term += (diff_albedo * (1.0 - Fp) + sp) * pc.light_col[i].rgb *
                      pc.light_col[i].a * pndl * fall;
    }

    // Local lights: lanterns, street lamps, rooms, candles, the cars' lights, floodlights, the
    // glow lights (gun flashes, bolts, tracers). Diffuse + specular, and a shadow ray toward a
    // random point of the light each frame - the temporal filter turns that into a soft-edged
    // shadow that sharpens toward the object casting it.
    // The light list (scene.lp_flags bit 16; lights.cpp, light_list.glsl - the reference game's
    // many-light sampling): this pixel's grid cell lists every light whose reach touches it (at
    // most 64, the strongest first). Each is weighed here (luminance x falloff x cone x N.L x a
    // glossy lobe: vl_weight); the strongest K are shaded exactly (K = lp_params.w, else 1 with
    // Ray Reconstruction and 2 without - the path without RR has only the history filter to
    // clean the noise), and of the rest ONE is picked by weighted reservoir sampling (kept with
    // probability w / sum) and shaded scaled by sum / w (at most 32: a firefly cap). One shadow
    // ray each: at most K + 1 rays whatever the number of lights. The temporal filter averages
    // the picks. Off (VIBE_OLD_LIGHTS=1): the 24 slots of the scene block, all looped.
    // (ld_u / ld_e: the shadowed lamps' diffuse light before the shadow rays, and what they took - THE LAMPS' SHADOW, FILTERED)
    vec3 ld_u = vec3(0.0), ld_e = vec3(0.0);
    bool ld_on = !pfx && !road_mesh && imageSize(u_ld_aux).x >= int(scene.viewport.x + 0.5);
    {
        vec2 lseed = vec2(float(scene.rt_flags.w & 31)) * vec2(17.13, 9.71);
        bool vl = vl_on();
        int   sh_i[4] = int[4](-1, -1, -1, -1);
        float sh_w[4] = float[4](1.0, 1.0, 1.0, 1.0);
        int   n_shade = 0;
        int   vl_pk = -1;                     // (which of sh_i is the pick of the rest, for the neighbour reuse)
        bool  vl_pk_vis = true;
        float vl_pk_M = 1.0;
        bool  vl_ru_on = vl && vl_reuse_on();
        vec3  vl_spr_t;
        if (vl && lv_sel_take(ivec2(gl_FragCoord.xy), world_pos, N, leafy, sh_i, sh_w, n_shade, vl_spr_t)) {
            // (chosen by the visibility pass for this 2 x 2 - lv_sel_take; it also kept the pick for the reuse)
            point_term += diff_albedo * vl_spr_t;
            vl_ru_on = false;
        } else if (vl) {
            // (all exactly when at most four reach here; else the strongest K + one stratified pick:
            //  light_list.glsl vl_select; with the light tree - every light of the world - also the
            //  light sprites, summed: vl_select_ex)
            int K = vl_K();
            if (K < 0) K = (scene.rt_flags.x & 2) != 0 ? 1 : 2;
            vec3 vl_spr; float vl_ws, vl_pp;
            n_shade = vl_select_ex(world_pos, N, Vv, K, vl_ign(gl_FragCoord.xy, scene.rt_flags.w, 0.0),
                                   vl_ign(gl_FragCoord.xy, scene.rt_flags.w * 5, 23.0), sh_i, sh_w, vl_spr, vl_pk, vl_ws, vl_pp);
            point_term += diff_albedo * vl_spr;
            if (vl_pk >= 0 && vl_ru_on) {
                // the neighbour reuse: this pick against 32 of last frame's round where this pixel was
                vec4 pclip = pc.prev_vp * vec4(world_pos, 1.0);
                vec2 ppx = pclip.w > 1e-3 ? ((pclip.xy / pclip.w) * 0.5 + 0.5) * scene.viewport.xy : gl_FragCoord.xy;
                float W_r;
                int y = vl_reuse(world_pos, N, Vv, ppx, sh_i[vl_pk], vl_pp, vl_ws, sh_i, vl_pk,
                                 vl_ign(gl_FragCoord.xy, scene.rt_flags.w * 7, 29.0), vl_ign(gl_FragCoord.xy, scene.rt_flags.w * 11, 31.0), W_r, vl_pk_M);
                if (y >= 0) { sh_i[vl_pk] = y; sh_w[vl_pk] = W_r; }
            }
        } else {
            n_shade = int(scene.lamp_info.y + 0.5);
        }
        for (int s = 0; s < n_shade; ++s) {
            VlLight Lr;
            float wmul = 1.0;
            if (vl) { Lr = vl_light(sh_i[min(s, 3)]); wmul = sh_w[min(s, 3)]; }
            else {
                // (the old slot: w < 0 a candle - a small flame, short reach)
                vec4 lamp = scene.lamp_lights[s];
                bool candle = lamp.w < 0.0;
                Lr.pos_reach = vec4(lamp.xyz, candle ? 3.2 : 34.0);
                Lr.col_size  = vec4(vec3(1.0, 0.62, 0.28) * abs(lamp.w), candle ? 0.025 : 0.17);
                Lr.dir_cos   = vec4(0.0, 0.0, 0.0, -2.0);
                Lr.info      = vec4(candle ? 2.0 : 5.0, float(s), 1.0, 1.0);
            }
            vec3 ld; float d;
            vec3 lc = vl_at(Lr, world_pos, ld, d);
            if (dot(lc, lc) <= 1e-12) continue;
            int   lfl = vl_flags(Lr);
            float lrad = Lr.col_size.w;
            if ((lfl & VL_FLAG_GLOW) != 0) {
                // A glow light (gun flash, bolt, tracer): wrapped N.L, no highlight.
                float w = max(0.3 + 0.7 * dot(N, ld), 0.0);
                if (w <= 0.0) continue;
                g_rq_body_faces = pfx;      // (PEOPLE-10, below)
                bool glow_hit = (lfl & VL_FLAG_SHADOW) != 0 && any_hit_m(wp_safe + N * (pfx ? 0.025 : 0.06), ld, max(d - 0.3, 0.05), 0x01u);
                g_rq_body_faces = false;
                if (glow_hit) { if (s == vl_pk) vl_pk_vis = false; continue; }
                if (lawn_rx) w *= mix(1.0, grass_blade_vis(lawn_p, lawn_gy, ld, 0.02), 0.7);
                point_term += diff_albedo * lc * (w * wmul);
                continue;
            }
            float pndl_raw = dot(N, ld);
            float pndl = max(pndl_raw, 0.0);
            // (ASPHALT ON A MESH: a lamp that grazes the road - terrain_rm_main_gi.glsl "LIGHT THAT GRAZES THE GROUND",
            //  KEEP IN STEP: the cosine of the surface without its grain as the light gets low)
            if (road_mesh) pndl = max(road_graze_ndl(dot(N, ld), dot(road_nm, ld), cam_dist), 0.0);      // (road_sheen.glsl: the ground's own rule)
            // (skin: its diffuse reaches past the terminator - people_skin_wrap - so the band just behind it is lit too)
            // (2026-12-10: ... and up to N.L 0.32 by a per-pixel pick, as for the sun - dl_vis.glsl THE HARD EDGE DOWN THE NOSE)
            bool skin_band = material_id == 4 && (pndl_raw <= 0.04 ||
                             vl_ign(gl_FragCoord.xy, scene.rt_flags.w * 13, 37.0 + float(s) * 3.0) < 1.0 - smoothstep(0.04, 0.32, pndl_raw));
            if (pndl <= 0.0 && !(material_id == 4 && pndl_raw > -0.2)) continue;
            vec3 lpos = Lr.pos_reach.xyz;
            vec3 to = lpos - world_pos;
            bool lamp_blk = false;      // (the shadow ray was blocked; with the filter on, its light is still worked out - for E)
            if ((lfl & VL_FLAG_SHADOW) != 0) {
                float tsh;      // (a point on the lamp's disc, the ray ending clear of its fixture: light_list.glsl vl_shadow_ray)
                vec3 dsh = vl_shadow_ray(world_pos, lpos, lrad, vl_ign(gl_FragCoord.xy, scene.rt_flags.w, 1.0 + float(s) * 3.0),
                                         vl_ign(gl_FragCoord.xy, scene.rt_flags.w * 3, 2.0 + float(s) * 3.0), tsh);
                // (skin behind its terminator: the ray from the surface would go through the person's own head - it asks
                //  whether the lamp reaches the person at all, from a point a hand's breadth toward it: SKIN_BAND_RAY)
                // PEOPLE-10 (2026-12-09, "peoplelit"): from a person's own pixel a body's traced copy counts by its FACE, as for
                // the sun (dl_rays.glsl g_rq_body_faces): met from behind, the ray started inside the coarse copy and goes on;
                // met from the front it is a limb or a chin in the way, however close. Before, every copy within 15 cm of the
                // start was looked through and anything further cast: the bar's lamps (lit by day) over a bowed head gave the
                // neck and shoulders a stippled shade that came and went ray by ray at about 15 cm. The start: 2.5 cm off the
                // skin, near the sun's (6 cm put it past a chin over the neck).
                // (2026-12-11, liz2: VL_FLAG_FINE - a light set over small things starts its ray 8 mm off the surface. From
                //  6 cm a ray on the stone's top began ABOVE the 3 cm lizard lying there: the story's lights laid no shadow
                //  of it at all - "the lizard doesn't cast shadows". Only for lights that ask: 6 cm is what keeps a lamp's
                //  ray clear of the coarse traced copies of the world's own things.)
                vec3 o_sh = skin_band ? wp_safe + N * 0.02 + dsh * 0.25 : wp_safe + N * (pfx ? 0.025 : (lfl & VL_FLAG_FINE) != 0 ? 0.008 : 0.06);
                g_rq_body_faces = pfx;
                bool lamp_hit = any_hit_m(o_sh, dsh, max(tsh - (skin_band ? 0.25 : 0.0), 0.05), 0x01u);
                g_rq_body_faces = false;
                if (lamp_hit) {
                    if (s == vl_pk) vl_pk_vis = false;
                    if (material_id == 11) cloth_lost += dot(lc, vec3(0.2126, 0.7152, 0.0722)) * pndl * wmul;      // (CLOTH'S SHADOW, FILTERED)
                    if (!ld_on) continue;
                    lamp_blk = true;
                }
            }
            // A lamp is not a point (2026-11-27): its highlight is taken from the point of the lamp
            // (a sphere of its radius - a lantern's 17 cm, a candle's 2.5) nearest the reflected ray,
            // and normalised by how much the lamp's size widens the lobe (a sphere light, (a / a')^2).
            // As a point, its highlight on a smooth surface was hundreds of times the lamp itself: a
            // chrome stool foot under the diner's ceiling lamps went a glowing white blob, an eye a star.
            vec3  Rl = reflect(-Vv, N);
            vec3  ctr = dot(to, Rl) * Rl - to;
            vec3  lsp = normalize(to + ctr * clamp(lrad / max(length(ctr), 1e-4), 0.0, 1.0));
            float a_l = clamp(a_r + lrad / (2.0 * max(d, 0.05)), 0.0, 1.0);
            float lnorm = (a_r / a_l) * (a_r / a_l);
            vec3 Hl = normalize(lsp + Vv);
            vec3 Fl = f_schlick(F0, clamp(dot(Vv, Hl), 0.0, 1.0));
            vec3 sl = d_ggx(clamp(dot(N, Hl), 0.0, 1.0), a_r) * lnorm *
                      v_smith_ggx_correlated(NoV, pndl, a_r) * Fl * ms_comp * kPI;
            // (people: cloth's sheen and the hair's strand lobes under lamps too - people_light.glsl)
            if (material_id == 11) sl = people_cloth_spec(N, Vv, lsp, diff_albedo, roughness) * kPI;
            if (material_id == 9)  sl = people_hair_spec(hair_T, Vv, lsp, diff_albedo, roughness) * kPI / max(pndl, 0.05);
            // (skin: its two lobes, widened by the lamp's size as above; the diffuse wrapped past the terminator - the
            //  factor below is N.L, so the wrap goes in as wrap / N.L)
            vec3 skin_dw = vec3(1.0);
            if (material_id == 4) {
                float Fsk;
                sl = vec3(people_skin_spec(N, Vv, lsp, NoV, sqrt(a_l), F0.x, Fsk) * lnorm * kPI);
                Fl = vec3(Fsk);
                pndl = max(pndl, 1e-3);
                skin_dw = people_skin_wrap(pndl_raw) / pndl;
                if (pndl_raw <= 0.0) sl = vec3(0.0);
            }
            // (brushed metal: the lamp's highlight drawn out across the brush; and a share of the lamp's light as what the
            //  room round it throws back - a reflection ray's hit is lit by the sun and the sky alone, so steel in a lit
            //  room mirrored a dark one)
            if (material_id == 15) sl = bm_d(N, Hl, clamp(dot(N, Hl), 0.0, 1.0), a_r) * lnorm * v_smith_ggx_correlated(NoV, pndl, a_r) * Fl * ms_comp * kPI + F0 * 0.50;
            float lamp_pv = 1.0;
            int slot = int(floor(Lr.info.y + 0.5));
            if (slot >= 0 && slot < 24) LAMP_PLANT_VIS(u_clutter_shadow, world_pos + N * 0.03, slot, lamp_pv)
            if (foliage) lamp_pv = mix(1.0, lamp_pv, 0.35);   // plants: gentle self-shadow
            if (lawn_rx) lamp_pv *= mix(1.0, grass_blade_vis(lawn_p, lawn_gy, ld, 0.02), 0.7);
            // PEOPLE2-2: A LAMP'S SHADE FROM PEOPLE (people_caps.glsl people_caps_light): the shadow ray above sees only the
            // ten traced bodies; the capsules of the others shade the lamp too - an arm on the chest, one dancer on the
            // next, the floor at the feet. The cone: the lamp's own size, never under 6 degrees (soft, steady).
            if (p2 && scene.people_info.w > 0.5 && scene.people_info.z > 0.5 && cam_dist < 32.0) {
                float pcl = people_caps_light(world_pos + N * 0.01, ld, d, max(atan(lrad / max(d, 0.05)), 0.10));
                lamp_pv *= pcl;
                p2_lamp_shade = min(p2_lamp_shade, pcl);
            }
            // (the colour is the light's: a lantern's warm glass, a room's neutral white of about
            //  4000 K - the offices were lit orange -, a car's head lamp, a red tail light)
            // (car paint: the coat's own small sharp image of the lamp - the sphere light at its roughness - on top)
            if (cpaint) {
                float a_lc = clamp(cc_a + lrad / (2.0 * max(d, 0.05)), 0.0, 1.0);
                float Flc  = (0.04 + 0.96 * pow(1.0 - clamp(dot(Vv, Hl), 0.0, 1.0), 5.0)) * cc_k;
                vec3  slc  = vec3(d_ggx(clamp(dot(N, Hl), 0.0, 1.0), cc_a) * (cc_a / a_lc) * (cc_a / a_lc) *
                                  v_smith_ggx_correlated(NoV, pndl, cc_a) * Flc * kPI);
                sl = sl * (1.0 - Flc) + slc;
                Fl = 1.0 - (1.0 - Fl) * (1.0 - Flc);
            }
            // [retro] A road sign's face (material 14) is retroreflective sheeting: it throws a lamp's light back TOWARD THE
            // LAMP - seen from near the lamp (a driver over his own head lamps) many times what paint gives, from the side
            // nothing more. The lobe: 14 x the diffuse at 0 degrees between lamp and eye, half by 5.
            if (material_id == 14) sl += diff_albedo * (14.0 * pow(max(dot(ld, Vv), 0.0), 180.0));
            if (road_mesh) { sl = vec3(0.0); Fl = vec3(0.0); }
            // (2026-12-11, liz3: VL_FLAG_MATTE - a set light from BEHIND the subject, toward the lens. At a few degrees over a
            //  surface its highlight is the whole surface: the stone's top went a white sheet. Such a light is there for its
            //  shadow and its rim, so it lights without a highlight.)
            if ((lfl & VL_FLAG_MATTE) != 0) { sl = vec3(0.0); Fl = vec3(0.0); }
            if (ld_on && (lfl & VL_FLAG_SHADOW) != 0) {
                vec3 ld_i = (1.0 - Fl) * skin_dw * lc * (pndl * lamp_pv * wmul);
                ld_u += ld_i;
                if (lamp_blk) { ld_e += ld_i; continue; }
            }
            point_term += (diff_albedo * (1.0 - Fl) * skin_dw + sl) * lc * (pndl * lamp_pv * wmul);
            if (material_id == 4) skin_spec_lit += sl * lc * (pndl * lamp_pv * wmul);
        }
        // (this pixel's pick for the next frame's neighbours: its weight, 0 when its shadow ray was blocked)
        if (vl_ru_on)
            vl_reuse_store(ivec2(gl_FragCoord.xy), world_pos, N, vl_pk >= 0 ? sh_i[vl_pk] : -1,
                           vl_pk >= 0 && vl_pk_vis ? sh_w[vl_pk] : 0.0, vl_pk_M);
    }
    // Hand flashlight: a spot light with a shadow ray, diffuse + specular.
    {
        vec3 fl_dir; float fl_dist;
        vec3 fl = flashlight_at(world_pos, fl_dir, fl_dist);
        // (2026-12-05, headlights in the rain: a car's beam keeps nearly its whole strength over its first 20 m
        //  (flashlight_at's law, so the road far ahead is lit) - a white kerb, wall or barrier a few metres before
        //  a car took the hot spot at full and burnt out white along 10 m. What stands in the first metres gets
        //  under half of it, the road beyond 30 m all of it.)
        if (scene.flash_col.w > 1.5) fl *= mix(0.40, 1.0, smoothstep(3.0, 30.0, fl_dist));
        float fl_ndl = max(dot(N, fl_dir), 0.0);
        if (road_mesh) fl_ndl = max(road_graze_ndl(dot(N, fl_dir), dot(road_nm, fl_dir), cam_dist), 0.0);      // (asphalt on a mesh: the beam grazes it as it grazes the ground's road)
        bool fl_lit = fl_ndl > 0.0 && (fl.r + fl.g + fl.b) > 1e-4;
        if (fl_lit) {      // (PEOPLE-10: from a person, a body's copy counts by its face - the lamps, above)
            g_rq_body_faces = pfx;
            fl_lit = !any_hit_m(wp_safe + N * (pfx ? 0.025 : 0.06), fl_dir, max(fl_dist - 0.05, 0.05), 0x01u);
            g_rq_body_faces = false;
        }
        if (fl_lit) {
            vec3 Hf = normalize(fl_dir + Vv);
            vec3 Ff = f_schlick(F0, clamp(dot(Vv, Hf), 0.0, 1.0));
            vec3 sf = d_ggx(clamp(dot(N, Hf), 0.0, 1.0), a_r) *
                      v_smith_ggx_correlated(NoV, fl_ndl, a_r) * Ff * ms_comp * kPI;
            if (scene.flash_col.w > 1.5) {      // (a car's lamp is a lens ~12 cm across, not a point: its highlight on wet glossy faces as the list's lamps', above)
                float a_l = clamp(a_r + 0.12 / (2.0 * max(fl_dist, 0.05)), 0.0, 1.0);
                sf *= (a_r / a_l) * (a_r / a_l);
            }
            if (material_id == 11) sf = people_cloth_spec(N, Vv, fl_dir, diff_albedo, roughness) * kPI;
            if (material_id == 9)  sf = people_hair_spec(hair_T, Vv, fl_dir, diff_albedo, roughness) * kPI / max(fl_ndl, 0.05);
            if (material_id == 4) { float Fsk; sf = vec3(people_skin_spec(N, Vv, fl_dir, NoV, roughness, F0.x, Fsk) * kPI); Ff = vec3(Fsk); }      // (skin: its two lobes)
            float plant_vis;
            FLASH_PLANT_VIS(u_clutter_shadow, world_pos + N * 0.03, plant_vis)
            // (plants themselves: only a gentle self-shadow, they are thin)
            if (foliage) plant_vis = mix(1.0, plant_vis, 0.35);
            if (lawn_rx) plant_vis *= mix(1.0, grass_blade_vis(lawn_p, lawn_gy, fl_dir, 0.02), 0.7);
            if (material_id == 14) sf += diff_albedo * (14.0 * pow(max(dot(fl_dir, Vv), 0.0), 180.0));      // ([retro], as above: the hand lamp is at the eye)
            if (road_mesh) { sf = vec3(0.0); Ff = vec3(0.0); }
            point_term += (diff_albedo * (1.0 - Ff) + sf) * fl * (fl_ndl * plant_vis);
            if (material_id == 4) skin_spec_lit += sf * fl * (fl_ndl * plant_vis);
        }
    }
    if (!vl_on()) point_term += diff_albedo * fx_lights_diffuse(world_pos, N);   // tracers (no shadows; in the light list when it is on)
    // Laser bolts and gun flashes: the same sphere lights, with a shadow ray.
    {
        int fxn = vl_on() ? 0 : int(scene.ripple_info.w + 0.5);     // (in the light list when it is on)
        for (int i = 0; i < fxn; ++i) {
            if (scene.fx_light_col[i].a < 0.5) continue;
            vec3 to = scene.fx_lights[i].xyz - world_pos;
            float r = scene.fx_lights[i].w;
            float d2 = dot(to, to);
            if (d2 >= r * r) continue;
            float d = sqrt(d2);
            vec3 ld = to / max(d, 1e-3);
            float w = max(0.3 + 0.7 * dot(N, ld), 0.0);
            if (w <= 0.0) continue;
            float fall = 1.0 - d / r; fall *= fall;
            if (any_hit_m(wp_safe + N * 0.06, ld, max(d - 0.3, 0.05), 0x01u)) continue;
            if (lawn_rx) fall *= mix(1.0, grass_blade_vis(lawn_p, lawn_gy, ld, 0.02), 0.7);
            point_term += diff_albedo * scene.fx_light_col[i].rgb * (fall * w);
        }
    }
    // (2026-12-04: the shade under somebody is the light of the PLACE he keeps off the floor - the sky's, the bounce.
    //  The sun and the lamps have shadows of their own, traced: with the shade over them as well everybody under a
    //  lamp stood in a dark disc next to his shadow.)
    // ASPHALT ON A MESH: THE BOUNCE OF AN OPEN ROAD. The ground's road gets its bounce from the ground's own tracer
    // (terrain_rm_main_gi.glsl: rays that leave out the land - on an open road the sky - blended toward the sky in
    // the normal's direction by the softener, times the occlusion); this pass's bounce counts the lit land as well.
    // Under a low sun that was twice the ground's (the ruler, 2026-12-04: 0.120 beside 0.063) - a mesh road glowed
    // pink beside a dark one. A mesh's asphalt takes the ground's estimate; what stands near it is in the occlusion.
    if (road_mesh) gi_indirect = road_sky(N) * (pow(ao, max(scene.ambient.w, 0.5)) * scene.rt_params2.x);
    // (the mouth's inside, 17: the sky's fill, the bounce and the lamps, too, only as far as they come in through the lips)
    if (material_id == 17) { sky_fill *= eye_ao; gi_indirect *= eye_ao; point_term *= eye_ao; }
    // (people's capsules, pcap: the bounce rays and the sky's fill see no person - they are traced against what stands still)
    vec3 lit = sun_term + point_term +
               (ambient_term + spec_ambient + (sky_fill + diff_albedo * gi_indirect) * pcap) * people_shade;
    if (material_id == 4) skin_spec_lit += spec_ambient * people_shade;
    // ASPHALT ON A MESH: the ground's last two steps (terrain_rm_main_gi.glsl "Final-colour AO multiplier" and
    // "Contrast" - KEEP IN STEP): the occlusion on the whole pixel by the 'AO final strength', then the raymarched
    // ground's contrast curve about the brightness of average ground under this sun and sky.
    // A WET ROAD (terrain_rm_main_gi.glsl "Rain" - KEEP IN STEP; the puddles' share: road_sheen.glsl road_puddle):
    // the soaked sheet darker, standing water in its hollows darker still and a mirror of the sky toward the
    // horizon, a glint of the sun. A mesh's asphalt had only "darker and smoother" - and the smoothness went into
    // the channel that holds the road's gloss: wet, a mesh road was BRIGHTER than dry and the ground's road beside
    // it a dark mirror (the join tool, 2026-12-04: +85 .. +147 % at every mesh join).
    if (road_mesh && (road_wetk > 0.01 || (road_open > 0.0 && wx_puddle() > 0.01)) && cam_dist < 400.0) {
        float rpl = wx_puddle() * road_open;
        float rpn = tile_noise2(world_pos.xz, 0.33, vec2(0.0)) * 0.65 + tile_noise2(world_pos.xz, 1.21, vec2(7.0)) * 0.35;
        float rpud = road_puddle(rpn, rpl, 0.18, N.y);           // (0.18: the ground's asphalt sheet as the displacement has it, 3.4 cm of 20)
        vec3  rpn_n = normalize(mix(N, vec3(0.0, 1.0, 0.0), max(0.8 * rpud, 0.5 * road_wetk)));
        vec3  rrr = reflect(-Vv, rpn_n);
        rrr.y = max(rrr.y, 0.03); rrr = normalize(rrr);
        float rom = 1.0 - clamp(dot(Vv, rpn_n), 0.0, 1.0), rom2 = rom * rom;
        float rFw = 0.02 + 0.98 * rom2 * rom2 * rom;
        vec3  rsky = road_sky(rrr);
        float rsun_vis = (1.0 - clamp(shadow, 0.0, 1.0)) * sun_gate;
        rsky *= mix(1.0, rsun_vis, 0.9 * smoothstep(0.70, 0.97, dot(rrr, L)));
        rsky = mix(rsky, vec3(dot(rsky, vec3(0.2126, 0.7152, 0.0722))), scene.crater_info.y);
        float rfilm = max(rpud, 0.11 * road_wetk * smoothstep(0.5, 0.95, N.y));
        lit *= mix(1.0, 0.68, road_wetk) * mix(1.0, 0.55, rpud);
        lit += rsky * rFw * rfilm * pow(ao, max(scene.ambient.w, 0.5));
        float rsg = max(dot(rrr, L), 0.0);
        lit += scene.sun_color.rgb * (scene.sun_color.a * pow(rsg, 128.0) * rsun_vis * max(rpud, 0.12 * rfilm) * 1.5);
    }
    if (road_mesh) {
        lit *= mix(1.0 - clamp(scene.terrain_rt_extra.z, 0.0, 1.0), 1.0, pow(ao, max(scene.ambient.w, 0.5)));

        float rm_con = scene.grass_rm_params2.w;
        if (abs(rm_con - 1.0) > 0.005) {
            const vec3 kLumR = vec3(0.2126, 0.7152, 0.0722);
            float piv = 0.12 * dot(scene.sun_color.rgb * scene.sun_color.a * 0.45 + scene.sky_color.rgb * 0.35, kLumR);
            // (2026-12-11, PAINT ON A MESH'S ASPHALT: the curve is about the LIGHT, measured on asphalt's own brightness.
            //  Taken on the lit colour itself, white paint (albedo ~0.8, 6 x asphalt's) sat far above the pivot and was
            //  raised up to 2 x more - zebras on the airfield's road glared in the sun. Above asphalt's albedo (0.15)
            //  the brightness is counted as asphalt's under the same light: the paint gets the factor the road beside
            //  it gets - as on the raymarched ground, where paint tints the road's finished colour.)
            float alb_l = dot(diff_albedo, kLumR);
            float rel = max(dot(lit, kLumR), 1e-5) * min(1.0, 0.15 / max(alb_l, 1e-4)) / max(piv, 1e-4);
            lit *= clamp(pow(rel, (rm_con - 1.0) * (rel < 1.0 ? 0.3 : 1.0)), 0.15, 4.0);
        }
    }
    if (pfx) {
        const vec3 kYp = vec3(0.2126, 0.7152, 0.0722);
        float amb_l = dot(ambient_combined, kYp);
        if (material_id == 10) {
            // PEOPLE-8: A LIGHT IN THE EYE. Out of the sun the cornea had nothing to mirror (the ambient
            // light has no bright spot): a dead eye. The brightest thing a wet eye shows is the sky or the
            // lamps above and in front of the face - one soft spot there, as bright as the light around.
            vec3  key = normalize(vec3(0.0, 0.85, 0.0) + Vv * 0.55);
            float c = pow(max(dot(reflect(-Vv, N), key), 0.0), 220.0);
            // (2026-12-10, PEOPLE-12: ... as bright as the brighter of the flat light and the bounce - under a roof the bounce off
            //  the sunlit ground outside is what a wet eye shows - and round it a faint, broad sheen of the same in the sky's tint)
            float eye_l = max(amb_l, dot(gi_indirect, kYp));
            float c2 = pow(max(dot(reflect(-Vv, N), key), 0.0), 10.0);
            lit += (vec3(c) * (3.0 * eye_l + 0.02) + sky_tint * (c2 * 0.15 * eye_l)) * eye_ao;
        } else if (material_id != kPeoplePlain) {      // (brow cards and teeth: no edge light, as before they were a person's pixels)
            // PEOPLE-6: THE EDGE. Skin, cloth and hair are lit along their outline by what is behind and
            // above them (the fine hairs and fibres there scatter it forward): the light of the place, and
            // the sun's when it stands behind the figure. It lifts a figure off what is behind it.
            float rim = pow(1.0 - NoV, 3.0) * smoothstep(-0.35, 0.45, N.y + 0.25);
            float back = clamp(dot(-Vv, L), 0.0, 1.0);
            vec3  sun_e = scene.sun_color.rgb * scene.sun_color.a * sun_gate * sun_tint * (1.0 - shadow);
            vec3  tint = mix(vec3(1.0), diff_albedo * 1.6, material_id == 4 ? 0.35 : 0.6);
            // (2026-12-08, the MetaHumans' hair - "grey hair": light through hair comes out in the hair's own colour, deepened
            //  by every strand it crossed - not 40 % white. A bob's crown and sides are all edge seen face-on; with white in the
            //  tint a brown head of hair read light grey in daylight; with its colour's square root still a light dun.)
            if (material_id == 9) tint = diff_albedo * 1.6;
            // (2026-12-07: skin takes less of it - its edge is no fibre, and an ear, all outline, glowed by it)
            lit += tint * rim * (ambient_combined * 2.4 + sun_e * 0.30 * back * back) * mix(0.6, 1.0, ao) * pcap * pcap * (material_id == 4 ? 0.4 : 1.0);   // (pcap: no edge light in the hollows people make - between the thighs, under an arm)
        }
    }
    // VIBE_PEOPLE_CAPS_DEBUG=1 / 2 / 3 (people_info.w = 1 + it): the occlusion with the capsules / the capsules alone / the
    // bounce light (x 4), grey
    // (round two: 4 = the lamps' shade by the capsules, the least of this pixel's lamps; 5 = the fine occlusion alone)
    if (scene.people_info.w > 1.5) {
        float dv = scene.people_info.w > 5.5 ? p2_fao : scene.people_info.w > 4.5 ? p2_lamp_shade
                 : scene.people_info.w > 3.5 ? dot(gi_indirect, vec3(0.2126, 0.7152, 0.0722)) * 4.0 : scene.people_info.w > 2.5 ? pcap : ao;
        outColor = vec4(vec3(dv), 1.0);
        return;
    }
    // VIBE_RM_SKIP bit 1073741824: this pass's light terms - r the sun's visibility (1 - shadow),
    // g the sky visibility, b the AO; with 536870912 as well: r sun term, g ambient term,
    // b bounce + sky fill + specular ambient (luminance x 8).
    if ((int(scene.globe_info.w) & 1073741824) != 0) {
        if ((int(scene.globe_info.w) & 268435456) != 0) { outColor = vec4(road_probe(gl_FragCoord.xy, lit, diff_albedo, prb_sun, ambient_term / max(diff_albedo, vec3(1e-4)), gi_indirect, prb_sheen, prb_ao, point_term / max(diff_albedo, vec3(1e-4))), 1.0); return; }
        const vec3 kY = vec3(0.2126, 0.7152, 0.0722);
        outColor = (int(scene.globe_info.w) & 536870912) != 0
            ? vec4(8.0 * dot(sun_term, kY), 8.0 * dot(ambient_term, kY), 8.0 * dot(diff_albedo * gi_indirect + sky_fill + spec_ambient, kY), 1.0)
            : vec4(1.0 - shadow, sky_vis, ao, 1.0);
        return;
    }

    // Terrain sky-bounce wrap (cube.frag lines 3322-3331). Back-facing
    // terrain pixels (-N·L > 0) pick up a sky-tinted lift to model
    // atmospheric scattering bouncing onto the shadow side of slopes.
    // Without this, the back of distant ridges in scene 5 / 7 reads as
    // a flat dark patch where forward has a 30% sky-tint contribution.
    if (material_id == 3) {
        float wrap_amt = clamp(scene.terrain_params.y, 0.0, 1.0);
        float back     = max(0.0, -dot(N, L));
        lit += albedo * scene.sky_color.rgb * back * 0.30 * wrap_amt;
    }

    // Radiance cache scatter: ~1 in 8 pixels (rotating per frame) writes
    // its diffuse outgoing radiance into the world-space hash grid that
    // GI rays read back (rc_lookup above). Without the flat ambient (ambient_term and the bounce rays'
    // gi_inj): the cache holds only light that really arrived, so the bounce light read from it says
    // whether light gets in ("A CLOSED ROOM IS DARK") - with the ambient in it, a room whose door was
    // shut kept lighting itself (measured: picture mean 4.2 a minute after, against 0.6 shut from the start).
    {
        uvec2 px = uvec2(gl_FragCoord.xy);
        uint sel = rc_pcg(px.x * 1973u + px.y * 9277u + uint(scene.rt_flags.w) * 26699u);
        if ((sel & 7u) == 0u && cam_dist < 400.0)
            rc_store(world_pos, N, max(lit - spec_ambient - (ambient_term + diff_albedo * gi_inj) * people_shade, vec3(0.0)));
    }

    // ---------------------------------------------------------------
    //  Atmospheric distance fog (verbatim port of cube.frag's exp²
    //  fog block with Henyey-Greenstein Mie scattering forward halo).
    //  Master gate on dfog_col.a so the menu's fog-strength slider
    //  controls it the same way for both renderers.
    // ---------------------------------------------------------------
    // ---------------------------------------------------------------
    //  Dynamic point light: muzzle flash OR the brightest explosion
    //  (CPU picks one per frame into muzzle_pos/colour). One RT shadow
    //  ray so blasts don't light through walls.
    // ---------------------------------------------------------------
    // cam_dist > 1.5: the first-person gun sits ~0.3 m from the muzzle
    // light and was blown out to white (+ bloom haze) on every shot.
    if (scene.muzzle_pos.w > 0.0 && cam_dist > 1.5) {
        vec3  lv = scene.muzzle_pos.xyz - world_pos;
        float d  = length(lv);
        float r  = max(scene.muzzle_color.w, 0.1);
        if (d < r) {
            vec3  Lp  = lv / max(d, 1e-3);
            float att = 1.0 - d / r;
            att *= att;
            float ndl = max(dot(N, Lp), 0.0) * 0.85 + 0.15;
            if (att * scene.muzzle_pos.w > 0.01) {
                bool occl = any_hit_m(wp_safe + N * 0.06, Lp,
                                      max(d - 0.8, 0.05), 0x01u);
                if (!occl) {
                    vec3  Hm = normalize(Lp + Vv);
                    float nl = max(dot(N, Lp), 1e-4);
                    vec3  Fm = f_schlick(F0, clamp(dot(Vv, Hm), 0.0, 1.0));
                    vec3  sm = d_ggx(clamp(dot(N, Hm), 0.0, 1.0), a_r) *
                               v_smith_ggx_correlated(NoV, nl, a_r) * Fm * ms_comp * kPI * nl;
                    lit += (diff_albedo * (1.0 - Fm) * ndl + sm) * scene.muzzle_color.rgb *
                           (scene.muzzle_pos.w * att);
                }
            }
        }
    }

    // The haze of distance, as on the raymarched ground (ground_haze.glsl): a far tree or
    // building fades into the same air as the hill it stands on. It had none of its own -
    // far forests stood out dark and saturated against hazed slopes.
    lit = ground_haze(lit, cam_dist, normalize(world_pos - cam_pos), normalize(scene.sun_direction.xyz));
    float ld_fog = 0.0;      // (what the fog below takes of the surface's light: THE LAMPS' SHADOW, FILTERED)

    {
        vec4 dfog_col = scene.distance_fog_color;
        vec4 dfog_par = scene.distance_fog_params;
        vec3 view_dir = normalize(world_pos - cam_pos);
        float fog_t   = 0.0;
        vec3  fog_rgb = dfog_col.rgb;
        if (dfog_col.a > 1e-3) {
            float density = max(0.0, dfog_par.x);
            float start_d = max(0.0, dfog_par.y);
            float h_top   = dfog_par.z;
            float max_a   = clamp(dfog_par.w, 0.0, 1.0);
            float d_raw   = max(0.0, cam_dist - start_d);
            float dx      = d_raw * density;
            float fog     = 1.0 - exp(-dx * dx);
            if (h_top > 0.5) {
                float h_w = 1.0 - smoothstep(0.0, h_top, world_pos.y);
                fog *= h_w;
            }
            fog_t = clamp(fog * dfog_col.a, 0.0, max_a);
            vec3  Lf  = scene.sun_direction.xyz;
            float mu  = clamp(dot(view_dir, Lf), -1.0, 1.0);
            const float g  = 0.76;
            const float g2 = g * g;
            float hg_d = max(0.0001, 1.0 + g2 - 2.0 * g * mu);
            float hg   = (1.0 - g2) / (12.566 * hg_d * sqrt(hg_d));
            float mie  = clamp(hg * 0.40, 0.0, 1.5);
            vec3  sun_tint = scene.sun_color.rgb * scene.sun_color.a;
            fog_rgb = mix(dfog_col.rgb,
                          dfog_col.rgb * 0.7 + sun_tint * 0.55,
                          clamp(mie, 0.0, 1.0));
        }
        if (fog_t > 1e-4) lit = mix(lit, fog_rgb, fog_t);
        ld_fog = fog_t;
    }

    {   // flashlight beam in the air in front of this surface
        vec3 fb_to = world_pos - scene.camera_pos.xyz;
        float fb_d = length(fb_to);
        lit += flashlight_beam(scene.camera_pos.xyz, fb_to / max(fb_d, 1e-3), fb_d,
                               hash12(gl_FragCoord.xy + vec2(float(scene.rt_flags.w & 63) * 7.31, 3.7)));
    }
    if ((scene.lp_flags.x & kGiDbg) != 0) {       // (VIBE_GI_DEBUG: who traces bounce rays, and why - g_gi_dbg)
        const vec3 kYd = vec3(0.2126, 0.7152, 0.0722);
        lit = g_gi_dbg * clamp(2.0 * dot(lit, kYd), 0.5 * dot(scene.ambient.rgb + scene.sky_color.rgb, kYd) + 1e-3, 4.0);
    }
    // THE LAMPS' SHADOW, FILTERED (above, before dl_main): this pixel's record for the filter - only where shadowed lamps
    // reach it (a pixel without a record of this frame is neither filtered nor a neighbour's sample).
    if (ld_on && dot(ld_u, vec3(0.2126, 0.7152, 0.0722)) > 1e-6) {
        vec3 ld_d = diff_albedo * ground_haze_ext(cam_dist) * (1.0 - ld_fog);
        float ld_st = float(scene.rt_flags.w & 255) / 255.0;
        imageStore(u_ld_aux, ivec2(gl_FragCoord.xy),
                   uvec4(packHalf2x16(min(ld_e.rg, vec2(60000.0))), packHalf2x16(min(vec2(ld_e.b, ld_u.r), vec2(60000.0))),
                         packHalf2x16(min(ld_u.gb, vec2(60000.0))), packUnorm4x8(vec4(clamp(ld_d, 0.0, 1.0), ld_st))));
    }
    // THE SKIN'S HIGHLIGHT (2026-12-08 "skinlit"): the light under the skin (skin_blur.frag) spreads the DIFFUSE light,
    // not the oil's highlight on top - blurred with it, the sheen and every pore's glint were smeared, and red more than
    // the rest (a pinkish haze over the highlight instead of a sharp one). While the blur runs this frame (people_info.x
    // + 64: descriptors.cpp, skin_blur.cpp) a skin pixel hands it the light WITHOUT its highlight and the highlight's
    // luminance in alpha; the blur's second pass puts it back after spreading the rest and writes alpha 0 as always.
    if (material_id == 4 && int(scene.people_info.x + 0.5) >= 64) {
        vec3  sp = min(skin_spec_lit, lit);
        float sl = dot(sp, vec3(0.2126, 0.7152, 0.0722));
        outColor = vec4(lit - sp, max(sl, 0.0));
        return;
    }
    // CLOTH'S SHADOW, FILTERED (2026-12-09 "hairlit"). A person's shade on his own clothes - an arm on the side of a top under
    // a lamp, a hand on the belly in the sun - is one shadow ray a pixel against the traced copy of the body (under Ray
    // Reconstruction one for the sun too), the temporal filter's to smooth; on somebody who moves it never settles, and on
    // cloth (skin has its blur) it stayed a stipple of hit and miss. While the blur runs, a cloth pixel hands it the light its
    // shadow rays kept off (irradiance luminance, the sun's and the lamps'); skin_blur.frag puts back this pixel's own share
    // and takes away its neighbours' average over 3 pixels of the same cloth: only the noise of the shadow is filtered,
    // the cloth's own light and detail (weave, folds, sheen) stay sharp. Alpha 0 again after it. Cost: within the noise
    // of the GPU marks (the blur's two passes already ran for skin).
    if (material_id == 11 && pfx && int(scene.people_info.x + 0.5) >= 64) {
        outColor = vec4(lit, max(cloth_lost, 0.0));
        return;
    }
    outColor = vec4(lit, 0.0);   // alpha 0 = geometry (sky coverage, see above)
}


// THE WATER OVER AN OBJECT (2026-12-01; terrain_rm_main_water.glsl): where an object stands in the water
// the water pass draws nothing and leaves its own light (rgb) and what of the object comes through it
// in the terrain hit record, stamped with the frame: y = -1 - n (x z w the light), n = (frame & 15) + 16 x T (8 bits) + 4096 x the water's distance (dm). Here the lit object
// is seen through it - a blend, not the old per-pixel random cut-out the upscalers could not average.
layout(set = 0, binding = 32, rgba32f) uniform readonly image2D u_terrain_hit;
void main() {
    dl_main();
    ivec2 px = ivec2(gl_FragCoord.xy);
    ivec2 hs = imageSize(u_terrain_hit);
    if (px.x >= hs.x || px.y >= hs.y) return;
    vec4 h = imageLoad(u_terrain_hit, px);
    if (!(h.y < -0.5)) return;
    uint n = uint(-h.y - 1.0 + 0.5);
    if ((n & 15u) != (uint(scene.rt_flags.w) & 15u)) return;      // (another frame's - or no water pass ran)
    float T = float((n >> 4) & 255u) / 255.0;
    float t_w = float(n >> 12) * 0.1;
    // (only what lies behind the water's surface: the gun or anything drawn in front of it keeps its own colour)
    float zd = dz_std(texture(u_depth, vUv).r);
    vec4  wp = pc.inv_vp * vec4(vUv * 2.0 - 1.0, dz_buf(zd), 1.0);
    if (distance(wp.xyz / wp.w, scene.camera_pos.xyz) < t_w - 0.3) return;
    outColor.rgb = outColor.rgb * T + h.xzw;
    if (scene.water_fft.y > 2.5) outColor.rgb = mix(outColor.rgb, vec3(1.0, 0.0, 1.0), 0.6);      // (VIBE_DEBUG_WATER_OVER=1)
}
