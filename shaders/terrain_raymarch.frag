#version 460
// ONE source for two passes:
//   * terrain_raymarch.frag.spv - procedural ray-marched terrain (default)
//   * water.frag.spv            - water surface, compiled with -DVIBE_WATER=1
//     (see CMakeLists.txt). The two used to be ~3100-line near-copies;
//     the pass-specific parts are the VIBE_WATER blocks below.
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_control_flow_attributes : require   // ([[dont_unroll]]: loops that keep one copy of a large function in the code)
// [forest 2026-12-05] The ground pass proper shares its sun-shadow rays across each 2 x 2 quad of pixels
// (rm_rt_sun_shadow, RM_QUAD_SHARE): not in the bake, cache, low-resolution, water or hit builds.
#if !defined(VIBE_WATER) && !defined(VIBE_BAKE) && !defined(VIBE_MARCH_ONLY) && !defined(VIBE_LITE) && !defined(VIBE_WATER_PASS) && !defined(VIBE_HIT)
#define RM_QUAD_SHARE 1
#extension GL_KHR_shader_subgroup_ballot : require
#extension GL_KHR_shader_subgroup_quad : require
#extension GL_EXT_demote_to_helper_invocation : require      // (main: a pixel that is not the ground's stays for its quad's derivatives and traces nothing)
#endif
#include "depth_conv.glsl"
#define RM_ONE_COPY [[dont_unroll]]

// Procedural FBM heightfield ray-marched terrain — selectable alternate
// to the chunked rasterised terrain. Implements the technique from
// MiniMax-AI/skills shader-dev terrain-rendering reference: 2D Value
// Noise with analytical derivatives, FBM with derivative-erosion
// suppression, adaptive-step heightfield ray march, soft shadows,
// height/slope material blend, atmospheric extinction.
//
// Runs as a fullscreen triangle AFTER the rasterised cubes / castle /
// dyn-props have written depth. gl_FragDepth at the ray hit lets the
// rasterised geometry occlude correctly. Misses (sky) discard so the
// compose pass's sky still shows through.

layout(location = 0) in vec2 vNDC;
layout(location = 1) in vec4 vWNear;
layout(location = 2) in vec4 vWFar;
#ifdef VIBE_WATER
// Perspective-correct world position of the water surface at this
// pixel, output by water.vert from the actual plane mesh vertices.
// Replaces the per-frame inv(view_proj) reconstruction below — that
// was the source of the "water orientation drifts with camera" wobble.
layout(location = 3) in vec3 vWPos;
#endif /* VIBE_WATER */

layout(location = 0) out vec4 outColor;
#ifdef VIBE_MARCH_ONLY
// The low-resolution build (main: VIBE_MARCH_ONLY) writes the sun-shadow terms of its hit
// here: x self-shadow, y object shadow (both 0 lit .. 1 shadowed), z distance of the hit,
// w 1 = valid.
layout(location = 1) out vec4 outShadeLo;
#define outMotion outShadeLo.xy
#else
layout(location = 1) out vec2 outMotion;
#endif
#ifndef VIBE_WATER
// G-buffer dual writes (deferred migration). Raymarched terrain
// pixels carry material_id 8 = pre-shaded pass-through.
#else /* VIBE_WATER */
// G-buffer dual writes — Phase 2/5 of the deferred-render migration.
// Water pixels get material_id 7 so the deferred lighting pass sees the
// already-shaded water colour and passes it through unmodified.
#endif /* VIBE_WATER */
layout(location = 2) out vec4 outGBuffer0;
layout(location = 3) out vec4 outGBuffer1;

// Same push-constant layout as cube.frag's PushConstants. We use
//   mvp           — view_proj for gl_FragDepth at the hit point
//   model         — inverse(view_proj) for world-ray reconstruction
//   color.xy      — plateau centre (world XZ)
//   color.z       — plateau half-extent (m)
//   color.w       — plateau height
//   emissive.x    — march step factor (0.4..0.8)
//   tex_params.x  — march step count
//   tex_params.y  — shadow ray steps
//   tex_params.z  — march FBM octaves
//   tex_params.w  — normal FBM octaves
//   grass_params.x — fog strength multiplier (0 = off)
//   grass_params.y — relaxation flag (>0.5 = use relaxation step)
//   grass_params.z — fog god-ray flag (>0.5 = self-shadowed fog)
// The remaining fields are unused by this shader.
layout(push_constant) uniform PC {
    mat4 mvp;
    mat4 model;
    mat4 prev_mvp;
    vec4 color;
    vec4 emissive;
    vec4 tex_params;
    vec4 grass_params;
} pc;

// Heightmap delta texture (R32F). Stores `current_height -
// procedural_baseline_height` per cell, so sculpt edits + plateau
// noise + disk-loaded overlays appear on top of the shader's GLSL
// FBM. Uploaded once at level load and re-uploaded after sculpt /
// noise edits. World XZ → UV maps via the gameplay-plateau push
// constants (pc.color.xy = origin, pc.color.z is plateau-extent
// — we don't have the heightmap origin/side here, so use the well-
// known engine layout: terrain centred at origin, side = 2048 m).
layout(set = 0, binding = 8) uniform sampler2D u_terrain_height;
// FULL baked terrain height (NOT the delta) — the exact array the
// CDLOD mesh + physics are built from. The water path samples this in
// mesh-terrain mode so its shore / showthrough / reflection /
// self-shadow follow the real rasterised mesh surface with zero
// procedural FBM evaluation. Same dim+1 / 2048 m layout as binding 8.
layout(set = 0, binding = 17) uniform sampler2D u_terrain_height_full;
// Grass eligibility mask. R8 1024² covering the same 2048 m square as
// u_terrain_height. CPU-baked once at level load (presence + slope from
// the same FBM the GLSL terrain uses, then sample_terrain_height for an
// accurate slope finite-difference). Both this shader and
// grass_raymarch.frag sample binding 13 — single source of truth for
// "is there grass here", and avoids the per-step 9-cell noised() storm
// in the grass map() loop.
layout(set = 0, binding = 13) uniform sampler2D u_grass_mask;
// Depth pre-pass copy (objects, vegetation, rocks, castle): pixels they
// cover never need the terrain marched behind them.
layout(set = 0, binding = 27) uniform sampler2D u_prepass_depth;
// The stop depth (binding 75; state/plants_first.h, frame.cpp "Pass 0.1"): the pre-pass depth AND the small plants
// drawn before the ground - stones, flowers, ferns, the grass. Read by the hit search only: the ground and the
// water are not shaded under a plant. (Binding 27 stays without them: contact shadows, things under the water.)
layout(set = 0, binding = 75) uniform sampler2D u_stop_depth;
// The low-resolution march (binding 34, R32F): for each block of pixels, how far a ray can
// go before the ground comes near (terrain_rm_heightfield.glsl raymarch_lo).
layout(set = 0, binding = 34) uniform sampler2D u_march_lo;
// ... and the sun-shadow terms at those blocks' hits (binding 35, RGBA16F; see outShadeLo).
layout(set = 0, binding = 35) uniform sampler2D u_shade_lo;
#if defined(VIBE_GROUND) || defined(VIBE_WATER_PASS) || defined(VIBE_HIT)
// The surface's hit, handed from the hit pass (VIBE_HIT) to the ground pass (VIBE_GROUND) and the
// water pass (VIBE_WATER_PASS) - binding 64, RGBA32F, written for every pixel by the hit pass;
// vk_engine/terrain_water_pass.cpp. y = 0: no surface (sky, or an object in front); y = 3: the
// ground, x = its distance; y = 1 (lake, river, sea) or 2 (the stream): the water, x = the distance
// to its surface, z = the swell's scale there (wt_sw_k), w = the distance to the coast (wt_shore_d).
layout(set = 0, binding = 64, rgba32f) uniform image2D u_water_hit;
#endif
#ifdef VIBE_HIT
#define RM_NO_SURFACE { imageStore(u_water_hit, ivec2(gl_FragCoord.xy), vec4(0.0)); return; }
#else
#define RM_NO_SURFACE discard
#endif
#ifndef VIBE_WATER
// The patch renderer's depth picture (binding 11, the low-resolution terrain's depth target, which
// is free while the patches are drawn): terrain_rm_heightfield.glsl rm_patch_hit.
layout(set = 0, binding = 11) uniform sampler2D u_patch_depth;
#endif
// Fog wisp pattern (R8 256², REPEAT). One textureLod() replaces the
// 3-octave noise2() weighted sum the fog density + godray probe
// loops used to compute per-tap. UV maps q→texture as `q / 16.0` so
// the texture tiles every 16 q-units (≈800 m of world space).
layout(set = 0, binding = 14) uniform sampler2D u_fog_wisp;
#ifndef VIBE_WATER
// Small-object (flowers / ferns / clutter rocks) sun shadow map, D32.
layout(set = 0, binding = 28) uniform sampler2DArray u_clutter_shadow;   // layer 0 = 64 m, 1 = 16 m near
// Smooth 3x3 PCF on one layer of the small-caster shadow map: the edge
// taps are weighted by the sub-texel position (4x4 fetches), so the
// result changes continuously across a texel instead of in texel-sized
// steps - without it close shadows look like stacked blocks.
float clutterOcc(vec2 uv, int layer, float zref) {
    vec2 st = uv * vec2(textureSize(u_clutter_shadow, 0).xy) - 0.5;
    ivec2 b = ivec2(floor(st));
    vec2 fr = st - vec2(b);
    float occ = 0.0;
    for (int y = -1; y <= 2; ++y) {
        float wy = (y == -1) ? 1.0 - fr.y : (y == 2 ? fr.y : 1.0);
        for (int x = -1; x <= 2; ++x) {
            float wx = (x == -1) ? 1.0 - fr.x : (x == 2 ? fr.x : 1.0);
            float zc = texelFetch(u_clutter_shadow, ivec3(b + ivec2(x, y), layer), 0).r;
            occ += (zc < zref) ? wx * wy : 0.0;
        }
    }
    return occ / 9.0;
}
#endif /* ! VIBE_WATER */
#include "terrain_rm_height_tex.glsl"   // sampleHeightDelta, meshHeight, meshNormal (shared with terrain_patch.vert)

// === The open sea's wave field ======================================
// (the sea's wave field - sea_map - is further down, after scene_ubo.glsl: it reads the scene buffer)

// raymarchMesh / raymarchReflectMesh / calcShadowMesh are defined
// after the Scene UBO block (they read scene.terrain_local_info.y for
// the air early-out) — see below, just after raymarchReflect().

// Sun shadow map (single-cascade ortho D32). Rendered each frame
// from the light's POV with castle, dyn-props and terrain chunks
// as casters. Sampled here for water-surface shadow occlusion.
layout(set = 0, binding = 7) uniform sampler2DShadow u_sun_shadow_map;

// TLAS — castle, dyn-props, terrain BLAS, etc. We fire shadow rays
// against it with cull-mask 0x02 so the terrain BLAS (instance
// mask 0x01) is excluded — terrain self-shadow is handled by
// calcShadow() against the FBM, and the rasterised terrain mesh sits
// below the BLAS detail anyway. With the mask, each ray only finds
// real dynamic-occluder hits (castle, boxes).
layout(set = 0, binding = 1) uniform accelerationStructureEXT topLevelAS;

// Materials buffer — same layout cube.frag reads. Path-traced GI on
// the raymarched terrain looks up the BRDF colour at each bounce hit
// from this buffer using the closest-hit's instance custom index
// (with the kStaticBlasSentinel branch for the merged static BLAS).
struct Material {
    vec4 color;
    vec4 emissive;
    vec4 tex;       // x: albedo idx, y: normal idx, z: uv scale, w: spare
};
layout(set = 0, binding = 2, std430) readonly buffer Materials {
    Material materials[];
};
// Sentinel matching kStaticBlasInstSentinel in src/engine/vk_engine/rt.cpp
// — the merged-static castle BLAS uses this in instanceCustomIndex; the
// shader recovers the per-brush material via primitive_id / 12.
const int kStaticBlasSentinel = 0xFFFFFF;
const int kCubeTrisPerBox     = 12;

bool leaf_card_hit(rayQueryEXT rq);   // defined after the texture arrays
// Leaf cards as solid cards for the rays traced while this is set (as in
// deferred_lighting.frag, settings 'foliage rays'): the search for a shadow's blocker and
// the single far shadow ray do not need the leaf texture asked at every card they cross.
bool g_rq_leaf_solid = false;
// [forest3 2026-12-06] This pixel is not the ground's (main, the ground build: demoted, it only keeps its quad's
// derivatives whole): it traces no ray. Before, such a pixel went on as the quad's helper and traced every ray set
// of the lighting from a place that is not on the ground - seen by nobody, paid in full.
bool g_rm_dead = false;
// Leaf-coloured sun shadows (scene.lp_flags bit 4; as deferred_lighting.frag g_rq_leaf_tint):
// while set, a leaf lets 25 % of the light by in its own hue and g_rq_T keeps the product.
bool g_rq_leaf_tint = false;
vec3 g_rq_T = vec3(1.0);
bool leaf_tint_candidate(rayQueryEXT rq);   // defined after the texture arrays
// Mask 0x02 = "anything except the terrain BLAS instance".
bool any_hit_no_terrain(vec3 origin, vec3 dir, float t_max) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, topLevelAS,
                          gl_RayFlagsTerminateOnFirstHitEXT | (g_rq_leaf_solid ? gl_RayFlagsOpaqueEXT : 0u),
                          0x02, origin, 0.001, dir, t_max);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
            (g_rq_leaf_tint ? leaf_tint_candidate(rq) : leaf_card_hit(rq))) rayQueryConfirmIntersectionEXT(rq);
    }
    return rayQueryGetIntersectionTypeEXT(rq, true) ==
           gl_RayQueryCommittedIntersectionTriangleEXT;
}

// Closest-hit variant for the PCSS blocker search — returns the hit
// distance so we can size the penumbra cone.
bool closest_hit_no_terrain(vec3 origin, vec3 dir, float t_max,
                             out float out_t) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, topLevelAS, g_rq_leaf_solid ? gl_RayFlagsOpaqueEXT : gl_RayFlagsNoneEXT,
                          0x02, origin, 0.001, dir, t_max);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
            leaf_card_hit(rq)) rayQueryConfirmIntersectionEXT(rq);
    }
    if (rayQueryGetIntersectionTypeEXT(rq, true) !=
        gl_RayQueryCommittedIntersectionTriangleEXT) {
        return false;
    }
    out_t = rayQueryGetIntersectionTEXT(rq, true);
    return true;
}

// Closest-hit + material lookup (mask 0x10 — terrain BLAS skipped; was 0x02,
// the same set less the far small instances: rt.cpp kRtMaskGiRefl).
// Used by the path-traced GI loop to find castle / dyn-prop bounce
// hits and look up their albedo for the throughput tint, and by the
// water's reflection.
bool closest_hit_material_no_terrain(vec3 origin, vec3 dir, float t_max,
                                     out float out_t,
                                     out int out_inst,
                                     out int out_prim) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, topLevelAS, g_rq_leaf_solid ? gl_RayFlagsOpaqueEXT : gl_RayFlagsNoneEXT,
                          0x10, origin, 0.001, dir, t_max);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
            leaf_card_hit(rq)) rayQueryConfirmIntersectionEXT(rq);
    }
    if (rayQueryGetIntersectionTypeEXT(rq, true) !=
        gl_RayQueryCommittedIntersectionTriangleEXT) {
        return false;
    }
    out_t   = rayQueryGetIntersectionTEXT(rq, true);
    out_inst = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
    out_prim = rayQueryGetIntersectionPrimitiveIndexEXT(rq, true);
    return true;
}

// Shadow-caster mask 0x01 — used FROM the GI bounce hit point on a
// castle / dyn-prop surface to test sun visibility. Includes the
// terrain BLAS (which IS marked 0x01) so a bounce hit deep in a
// valley is correctly shadowed by the surrounding terrain. NOT used
// for the primary terrain receiver shadow — that's the no-terrain
// mask above to avoid procedural-vs-BLAS LOD self-hits.
bool any_hit_shadow_caster(vec3 origin, vec3 dir, float t_max) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, topLevelAS,
                          gl_RayFlagsTerminateOnFirstHitEXT | (g_rq_leaf_solid ? gl_RayFlagsOpaqueEXT : 0u),
                          0x01, origin, 0.001, dir, t_max);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
            leaf_card_hit(rq)) rayQueryConfirmIntersectionEXT(rq);
    }
    return rayQueryGetIntersectionTypeEXT(rq, true) ==
           gl_RayQueryCommittedIntersectionTriangleEXT;
}

// Build a cosine-weighted sample direction in the hemisphere around
// `n`. With this distribution the Lambertian estimator simplifies to
// `albedo * Li` per sample (the cos(θ) and BRDF/π factors cancel
// against the pdf), which matches cube.frag's GI formulation.
vec3 cos_hemi(float u1, float u2, vec3 n) {
    float r   = sqrt(u1);
    float phi = 6.28318530718 * u2;
    vec3  d   = vec3(r * cos(phi), sqrt(max(0.0, 1.0 - u1)), r * sin(phi));
    vec3 up_a = abs(n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 t    = normalize(cross(up_a, n));
    vec3 b    = cross(n, t);
    return d.x * t + d.y * n + d.z * b;
}

// Sample-with-precomputed-basis variant. The tangent frame around `n`
// only depends on `n`, which is constant across an N-sample GI/AO
// loop — caller computes the basis once outside the loop and we
// avoid the cross+normalize+cross per sample.
vec3 cos_hemi_basis(float u1, float u2, vec3 n, vec3 t, vec3 b) {
    float r   = sqrt(u1);
    float phi = 6.28318530718 * u2;
    vec3  d   = vec3(r * cos(phi), sqrt(max(0.0, 1.0 - u1)), r * sin(phi));
    return d.x * t + d.y * n + d.z * b;
}

// Tiny xorshift32 hash — deterministic per-pixel jitter for the
// stratified shadow rays.
// Interleaved Gradient Noise — same dither pattern cube.frag uses
// for PCSS / RTAO. xorshift hashes (the previous rmRand) produce
// row-banding correlations that read as moving "lines in shadows"
// even with TAA. IGN is designed for stochastic rendering: low
// perceptual structure across pixels, well-distributed across the
// sample-index axis when you offset the input position.
float ignBase(vec2 p) {
    return fract(52.9829189 * fract(0.06711056 * p.x + 0.00583715 * p.y));
}
// PCG3D hash (Jarzynski & Olano 2020), same as deferred_lighting.frag.
// The previous IGN-based version put a sample's two coordinates on one
// 1D curve (diagonal hatching in penumbrae / AO) and lost float
// precision once the raw frame counter in seed.z grew large.
uvec3 rm_pcg3d(uvec3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return v;
}
float rmRand(uvec3 seed) {
    return float(rm_pcg3d(seed).x) * (1.0 / 4294967296.0);
}

// Scene UBO — same layout as cube.frag's binding 0. Only a handful of
// fields are read here (camera, sun, sky); the rest are unused.
layout(set = 0, binding = 32) uniform sampler2D u_cloud_shadow;   // sunlight through the cloud layer (clouds.comp)
#define CLOUD_SHADOW_MAP u_cloud_shadow
#include "scene_ubo.glsl"
#define WX_SHELTER_MAP                 // (scene binding 66: what is over the ground - weather_shelter.cpp)
#include "weather_surface.glsl"   // weather on surfaces over time: wetness, puddle level, streams (terrain_rm_main_gi.glsl)
#define VL_SET 0
#define VL_BINDING 65
#include "light_list.glsl"       // every local light near the player (lights.cpp): the ground's lamps (terrain_rm_main_gi.glsl)
#include "contact_shadow.glsl"   // (the ground's contact shadow against the pre-pass depth: terrain_rm_main_light.glsl)
// THE GROUND'S BOUNCE LIGHT FROM THE CACHE (2026-12-04; terrain_rm_main_gi.glsl): the world-space cache the objects'
// lighting pass keeps (radiance_cache.cpp; scene bindings 69..71 are its three buffers), with a salt of the
// ground's own - the ground's bounce light is not the objects' quantity. Only the ground pass proper: the
// first-start variant, the bake and the water passes trace as before or not at all.
#if defined(VIBE_GROUND) && !defined(VIBE_LITE) && !defined(VIBE_BAKE)
#define RM_GI_CACHE 1
#define IC_BIND_KEYS 69
#define IC_BIND_ACC  70
#define IC_BIND_RES  71
#define IC_SALT 4513u
#include "irradiance_cache.glsl"
#endif

#include "atmosphere.glsl"
#include "sun_horizon.glsl"

// After "Seascape" by Alexander Alekseev (TDM), shadertoy.com/view/Ms2SD1
// (CC BY-NC-SA 3.0): each octave is a sheet of sharp-crested waves made
// from |sin| and |cos| of a noise-bent coordinate, raised to a "choppy"
// power; two copies run against each other, and every octave is turned,
// 3.8x finer, 0.22x lower and a little less choppy than the last.
// Here it is evaluated on the water plane (metres) for the surface normal
// and the crest tint; an octave fades out where a pixel no longer resolves
// it (`foot`: metres per pixel there).
// The octave's coordinate comes in twice, for the same point: `uvn` for the noise lattice
// (with `cell0`, the lattice cell of the local origin) and `uvt` for the sines. Both are
// small numbers - see scene_ubo.glsl sea_a / sea_b: far from the world's origin the plain
// coordinate (up to 34 x the distance) left a float too few digits, and the surface cracked
// along the lattice.
float sea_hash(ivec2 c) {
    uvec2 q = uvec2(c & 4095);
    uint h = q.x * 1597334677u ^ q.y * 3812015801u;
    h *= 0x9E3779B1u; h ^= h >> 15; h *= 0x85EBCA6Bu; h ^= h >> 13;
    return float(h >> 8) * (1.0 / 16777216.0);
}
float sea_noise(vec2 x, ivec2 cell0) {
    vec2 fl = floor(x);
    vec2 f = x - fl;
    ivec2 c = ivec2(fl) + cell0;
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(sea_hash(c), sea_hash(c + ivec2(1, 0)), u.x),
               mix(sea_hash(c + ivec2(0, 1)), sea_hash(c + ivec2(1, 1)), u.x), u.y);
}
float sea_octave(vec2 uvn, vec2 uvt, ivec2 cell0, float choppy) {
    vec2 uv = uvt + (sea_noise(uvn, cell0) * 2.0 - 1.0);
    vec2 wv  = 1.0 - abs(sin(uv));
    vec2 swv = abs(cos(uv));
    wv = mix(wv, swv, wv);
    return pow(1.0 - pow(wv.x * wv.y, 0.65), choppy);
}
// `p`: the point on the water, in metres FROM scene.sea_org.xy.
float sea_map(vec2 p, float tm, float foot) {
    float freq = 0.16, amp = 0.6, choppy = 4.0, wlen = 19.6, h = 0.0;
    vec2 uv = vec2(p.x * 0.75, p.y);
    for (int i = 0; i < 5; ++i) {
        float keep = 1.0 - smoothstep(0.25, 0.7, foot / wlen);
        if (keep <= 0.0) break;
        vec4  A = scene.sea_a[i];
        ivec2 N = ivec2(scene.sea_b[i].xy);
        vec2  lp = (uv + tm) * freq, lm = (uv - tm) * freq;
        float d = sea_octave(A.zw + lp, A.xy + lp, N, choppy) + sea_octave(A.zw + lm, A.xy + lm, N, choppy);
        h += d * amp * keep;
        uv = mat2(1.6, 1.2, -1.2, 1.6) * uv;
        freq *= 1.9; amp *= 0.22; wlen /= 3.8;
        choppy = mix(choppy, 1.0, 0.2);
    }
    return h;
}
layout(set = 0, binding = 31) uniform sampler2D u_sun_horizon;   // far-mountain sun shadow
// Atmosphere sky-view LUT (atmosphere.comp; GENERAL layout).
layout(set = 0, binding = 30) uniform sampler2D u_skyview;

// Material texture arrays (same set-0 slots as cube.frag): only the castle
// road cobbles are sampled here - the rest of this terrain is procedural.
const int kRmTextureCount = 55;   // = cube.frag kTextureCount
const int kRmMatRoad = 14;        // = cube.frag kMatRoad (PavingStones131)
const int kRmMatAsphalt = 32;     // the highway's asphalt (Asphalt031)
const int kRmMatGravel  = 33;     // its verge (Gravel040)
layout(set = 0, binding = 3) uniform sampler2D u_albedo[kRmTextureCount];
layout(set = 0, binding = 4) uniform sampler2D u_normal[kRmTextureCount];
#define LEAF_ATLAS u_albedo[15]
// Leaf-card cut-out for shadow rays. The vegetation BLAS keeps its leaf
// cards in a non-opaque geometry (two triangles per card, corners in a
// fixed order), so the card uv follows from the triangle's parity and the
// barycentrics; the instance's SBT offset carries the atlas cell + 1.
bool leaf_card_hit(rayQueryEXT rq) {
    uint cell1 = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(rq, false);
    if (cell1 == 0u) return true;
    vec2 b = rayQueryGetIntersectionBarycentricsEXT(rq, false);
    vec2 uv = ((rayQueryGetIntersectionPrimitiveIndexEXT(rq, false) & 1) == 0) ? vec2(b.x + b.y, b.y)
                                                                              : vec2(b.x, b.x + b.y);
    float cell = float(cell1 - 1u);
    vec2 auv = vec2((floor(cell * 0.25) + mod(cell, 2.0) * 0.5 + clamp(uv.x, 0.006, 0.994) * 0.5) * 0.5,
                    (mod(cell, 4.0) >= 2.0 ? 0.5 : 0.0) + (1.0 - clamp(uv.y, 0.006, 0.994)) * 0.5);
    return textureLod(LEAF_ATLAS, auv, 1.5).a > 0.33;
}
bool leaf_tint_candidate(rayQueryEXT rq) {      // true: confirm (the ray is blocked)
    uint cell1 = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(rq, false);
    if (cell1 == 0u || cell1 >= 100u) return leaf_card_hit(rq);
    vec2 b = rayQueryGetIntersectionBarycentricsEXT(rq, false);
    vec2 uv = ((rayQueryGetIntersectionPrimitiveIndexEXT(rq, false) & 1) == 0) ? vec2(b.x + b.y, b.y)
                                                                              : vec2(b.x, b.x + b.y);
    float cell = float(cell1 - 1u);
    vec2 auv = vec2((floor(cell * 0.25) + mod(cell, 2.0) * 0.5 + clamp(uv.x, 0.006, 0.994) * 0.5) * 0.5,
                    (mod(cell, 4.0) >= 2.0 ? 0.5 : 0.0) + (1.0 - clamp(uv.y, 0.006, 0.994)) * 0.5);
    vec4 s = textureLod(LEAF_ATLAS, auv, 1.5);
    if (s.a <= 0.33) return false;
    float m = max(max(s.r, s.g), s.b);
    if (m < 1e-3) return true;
    g_rq_T *= s.rgb * (0.25 / m);
    // (0.07: blocked at the SECOND leaf - at most 6 % of the light, 5 % of its luminance, passes two leaves; it was 0.03,
    //  the third leaf, and the ray went on through the crown for it: ground pass -0.2 ms in the densest wood,
    //  the picture's mean the same to 0.1 of 255. 2026-12-06 forest2. Same rule in terrain_raymarch.frag / dl_rays.glsl.)
    return max(max(g_rq_T.r, g_rq_T.g), g_rq_T.b) < 0.07;
}
// The hue of the sun the leaves let by, at this pixel (rm_rt_sun_shadow; luminance 1, white
// where no leaf was crossed).
vec3 g_rm_sun_tint = vec3(1.0);
// How far off the sun's blocker is, at this pixel (rm_rt_sun_shadow: the blocker search's mean
// distance, or the far ray's hit; -1 = not known - the low-resolution pass, the cached far ground).
// It says whether the shadow is a CANOPY that also covers the sky (terrain_rm_main_gi.glsl, the sky
// fill) or the shadow of something far off - a crag 50 m up the slope - that covers none of it.
float g_rm_block_t = -1.0;

#ifndef VIBE_WATER
// Slab-test ray vs AABB. Used to check sun occlusion through the voxel
// castle AABB (voxels aren't in the TLAS — see voxel_origin comment).
bool ray_aabb_hit(vec3 ro, vec3 rd, vec3 bmin, vec3 bmax) {
    vec3 inv = 1.0 / rd;
    vec3 a = (bmin - ro) * inv;
    vec3 b = (bmax - ro) * inv;
    vec3 lo = min(a, b);
    vec3 hi = max(a, b);
    float t0 = max(max(lo.x, lo.y), lo.z);
    float t1 = min(min(hi.x, hi.y), hi.z);
    return t1 > max(t0, 0.0);
}
#endif /* ! VIBE_WATER */
// Voxel brickmap atlas + shape directory. Shared with cube.frag at the
// same binding slots — both shaders live in the same descriptor set.
// Suffixed _w so glslang doesn't see a block-name conflict if both
// shaders ever end up linked into one compilation unit.
struct VoxBrickW { uint occ[128]; uint pal[1024]; };
layout(set = 0, binding = 24, std430) readonly buffer VoxBrickAtlas_w {
    VoxBrickW vox_bricks[];
};
layout(set = 0, binding = 25, std430) readonly buffer VoxShapeDir_w {
    uint vox_entries[];
};
const uint kVoxEmptyW = 0xFFFFFFFFu;

// Voxel brickmap DDA for water reflections. The voxel tower lives
// OUTSIDE the TLAS (it's a raster pipeline + per-pixel DDA), so the
// closest-hit ray queries on `topLevelAS` miss it entirely. This march
// gives the water reflection path a way to see the tower as a mirror
// reflection. Disabled gate (scene.voxel_origin.w < 0.5) so the whole
// feature is near-zero cost when no voxel shape is live.
bool water_vox_march(vec3 origin_w, vec3 dir_w, float t_max,
                     out float out_t, out uint out_pal) {
    out_t = t_max; out_pal = 0u;
    if (scene.voxel_origin.w < 0.5) return false;

    vec3 lo = origin_w - scene.voxel_origin.xyz;
    vec3 ld = dir_w;
    float vs = scene.voxel_dims.w;
    float bs = scene.voxel_grid.w;
    ivec3 brick_dim = ivec3(scene.voxel_grid.xyz + 0.5);
    ivec3 voxel_dim = brick_dim * 16;
    vec3  shape_max = scene.voxel_dims.xyz;

    vec3 invd = 1.0 / max(abs(ld), vec3(1e-20)) * sign(ld);
    vec3 a = (vec3(0.0) - lo) * invd;
    vec3 b = (shape_max - lo) * invd;
    vec3 lov = min(a, b);
    vec3 hiv = max(a, b);
    float t0 = max(max(lov.x, lov.y), lov.z);
    float t1 = min(min(hiv.x, hiv.y), hiv.z);
    if (t1 <= max(t0, 0.0)) return false;
    float t = max(t0, 0.0) + 1e-4;
    if (t >= t_max) return false;

    vec3  pe = lo + t * ld;
    ivec3 vc = clamp(ivec3(floor(pe / vs)), ivec3(0), voxel_dim - ivec3(1));
    ivec3 stp = ivec3(ld.x >= 0.0 ? 1 : -1,
                      ld.y >= 0.0 ? 1 : -1,
                      ld.z >= 0.0 ? 1 : -1);
    vec3 abs_inv = vec3(
        (abs(ld.x) > 1e-8) ? 1.0 / abs(ld.x) : 1e30,
        (abs(ld.y) > 1e-8) ? 1.0 / abs(ld.y) : 1e30,
        (abs(ld.z) > 1e-8) ? 1.0 / abs(ld.z) : 1e30);
    vec3 tDelta = vs * abs_inv;
    vec3 face = (vec3(vc) + max(vec3(stp), 0.0)) * vs;
    vec3 tMax = vec3(
        (ld.x != 0.0) ? (face.x - lo.x) / ld.x : 1e30,
        (ld.y != 0.0) ? (face.y - lo.y) / ld.y : 1e30,
        (ld.z != 0.0) ? (face.z - lo.z) / ld.z : 1e30);

    const int max_steps = 96;
    for (int i = 0; i < max_steps; ++i) {
        if (t > t_max) return false;
        if (any(lessThan(vc, ivec3(0))) ||
            any(greaterThanEqual(vc, voxel_dim))) return false;

        ivec3 bc = vc >> 4;
        int   dir_i = (bc.z * brick_dim.y + bc.y) * brick_dim.x + bc.x;
        uint  bp = vox_entries[dir_i];
        if (bp == kVoxEmptyW) {
            vec3 brickFace = (vec3(bc) + max(vec3(stp), 0.0)) * bs;
            vec3 bMax = vec3(
                (ld.x != 0.0) ? (brickFace.x - lo.x) / ld.x : 1e30,
                (ld.y != 0.0) ? (brickFace.y - lo.y) / ld.y : 1e30,
                (ld.z != 0.0) ? (brickFace.z - lo.z) / ld.z : 1e30);
            t = min(min(bMax.x, bMax.y), bMax.z) + 1e-4;
            vec3 pn = lo + t * ld;
            vc = ivec3(floor(pn / vs));
            face = (vec3(vc) + max(vec3(stp), 0.0)) * vs;
            tMax = vec3(
                (ld.x != 0.0) ? (face.x - lo.x) / ld.x : 1e30,
                (ld.y != 0.0) ? (face.y - lo.y) / ld.y : 1e30,
                (ld.z != 0.0) ? (face.z - lo.z) / ld.z : 1e30);
            continue;
        }
        ivec3 lv = vc & ivec3(15);
        int   li = (lv.z * 256) + (lv.y * 16) + lv.x;
        if ((vox_bricks[bp].occ[li >> 5] & (1u << (li & 31))) != 0u) {
            int word = li >> 2;
            int shift = (li & 3) * 8;
            out_pal = (vox_bricks[bp].pal[word] >> shift) & 0xFFu;
            out_t = t;
            return true;
        }
        if (tMax.x < tMax.y && tMax.x < tMax.z) {
            t = tMax.x; vc.x += stp.x; tMax.x += tDelta.x;
        } else if (tMax.y < tMax.z) {
            t = tMax.y; vc.y += stp.y; tMax.y += tDelta.y;
        } else {
            t = tMax.z; vc.z += stp.z; tMax.z += tDelta.z;
        }
    }
    return false;
}

// Max terrain height of the 64 m cell containing world XZ. Branch-free
// clamp + packed-vec4 unpack. kHeightmapSide is the 2048 m world span.
float cellMaxHeight(vec2 wp) {
    vec2 uv = (wp / kHeightmapSide) + vec2(0.5);
    ivec2 c = clamp(ivec2(uv * 32.0), ivec2(0), ivec2(31));
    int idx = c.y * 32 + c.x;                  // 0..1023
    return scene.terrain_max_grid[idx >> 2][idx & 3];
}

// Standard exponential² distance fog. Returns 0..1 mix weight toward
// `distance_fog_color.rgb`. Caller does the actual mix so it can
// run AFTER all atmospheric / specular passes.
//   p_world: shaded point in world space
//   cam:     camera position
// The ground haze is tuned for the 1500 m seen from the ground. Beyond that
// (only reached from the air, looking down through thinner air) it grows slowly.
// And only the part of the ray inside the hazy air near the ground (2.5 km) counts:
// from high up most of the way down is through clear air.
// (ground_haze.glsl: shared with the lit geometry in deferred_lighting.frag)
#include "ground_haze.glsl"
float rm_haze_dist(float t) { return ground_haze_dist(t); }
// 0: the look of the land on the ground (occlusion terms, contrast curve). 1: its look from the air.
// By distance beyond the range of those terms - and by the camera's height, so that from the air
// the land right below is not a brighter, harder patch in the middle of the rest: the whole view
// goes from one look to the other between 250 and 1200 m up, and is one thing from there to space.
float rm_air_look(float t) {
    return max(smoothstep(1500.0, 3500.0, t), smoothstep(250.0, 1200.0, scene.camera_pos.y - scene.water_params.y));
}
float distanceFogAmount(vec3 p_world, vec3 cam) {
    float strength = scene.distance_fog_color.a;
    if (strength < 1e-3) return 0.0;
    float density   = clamp(scene.distance_fog_params.x, 0.0, 0.1);
    float start_d   = scene.distance_fog_params.y;
    float height_top = scene.distance_fog_params.z;
    float max_alpha  = scene.distance_fog_params.w;
    float d_cam = rm_haze_dist(length(p_world - cam));   // (from the air: less)
    float d_raw = max(0.0, d_cam - start_d);
    // Exp² falloff — natural-looking atmospheric fog. Cheaper than
    // Beer-Lambert with no visible difference at typical density.
    float dx = d_raw * density;
    float fog = 1.0 - exp(-dx * dx);
    if (height_top > 0.5) {
        // Optional height fog: thin out above height_top so mountain
        // peaks stay visible above the fog layer.
        float h_w = 1.0 - smoothstep(0.0, height_top, p_world.y);
        fog *= h_w;
    }
    return clamp(fog * strength, 0.0, max_alpha);
}

// Cheap directional sky model — horizon -> zenith ramp around the
// scene's sky colour, with a small sun-tinted lift near the horizon.
// Used as the "no-noise" reference for the GI softener and as the
// sample value for hemisphere rays that miss any occluder.
// Physical sky (sky-view LUT, scene binding 30) when sky_mode is on.
vec3 phys_sky(vec3 dir) {
    vec3 sun = normalize(scene.sun_direction.xyz);
    float elev = asin(clamp(dir.y, -1.0, 1.0));
    float az = 0.0;
    if (dot(dir.xz, dir.xz) > 1e-8 && dot(sun.xz, sun.xz) > 1e-8)
        az = acos(clamp(dot(normalize(dir.xz), normalize(sun.xz)), -1.0, 1.0));
    return textureLod(u_skyview, skyview_uv(elev, az), 0.0).rgb *
           scene.sun_color.rgb * scene.sun_color.a * scene.atmo_params.y;
}
vec3 sample_sky_atmosphere(vec3 dir) {
    if (scene.atmo_params.x > 0.5) return phys_sky(dir);
    float up = clamp(dir.y, 0.0, 1.0);
    vec3 horizon = scene.sky_color.rgb * 0.55 + scene.sun_color.rgb * 0.10;
    vec3 zenith  = scene.sky_color.rgb;
    return mix(horizon, zenith, sqrt(up));   // pow(up, 0.45) approx
}

// Sky sample WITH the sun halo — used for path-traced GI rays that
// miss into the open. A bounce ray that points near the sun should
// pick up the disk's intensity (that's a sun-direct contribution
// without firing a separate sun ray). The halo is bounded by the
// pow(8) cosine and the 0.08 multiplier so it doesn't spike on
// near-grazing samples; matches cube.frag's path-trace estimator.
vec3 sample_sky(vec3 dir) {
    if (scene.atmo_params.x > 0.5) return phys_sky(dir);
    vec3  L = normalize(scene.sun_direction.xyz);
    float up = clamp(dir.y, 0.0, 1.0);
    vec3 horizon = scene.sky_color.rgb * 0.55 + scene.sun_color.rgb * 0.10;
    vec3 zenith  = scene.sky_color.rgb;
    vec3 sky = mix(horizon, zenith, sqrt(up));   // pow(up, 0.45) approx
    // pow(x, 8) → 3 squarings instead of exp/log.
    float h1 = max(dot(dir, L), 0.0);
    float h2 = h1 * h1;
    float h4 = h2 * h2;
    float halo = h4 * h4;
    sky += scene.sun_color.rgb * scene.sun_color.a * 0.08 * halo;
    return sky;
}

#include "terrain_rm_noise_road.glsl"   // Noise, plateau weight, road distance
#include "road_paving.glsl"           // the castle road's paving colour (shared with the stone bridge's deck, cube.frag)
#include "terrain_rm_pebbles.glsl"   // Procedural pebbles, lake-bed stones, foam cells
#include "terrain_rm_heightfield.glsl"   // Terrain height (FBM + ground relief) and the ray march against it
#include "terrain_rm_shading_helpers.glsl"   // Normal, terrain / grass shadows, road weights, ground material, reflection marches
#include "terrain_rm_ground_relief.glsl"   // the open ground close up: hummocks, worn earth, dry mud, mole hills, burrows, outcrops
#include "terrain_rm_water.glsl"   // Water: flow, normals, foam pattern, ripples
#include "water_level.glsl"   // the water's level: the datum, the sea 1 m under it, the river falling between (wl_at)
#include "water_surf.glsl"    // the surf on the sea's beaches: fronts that shoal, break, run up the sand and drain back (su_at)
// The water's simulation (vk_engine/water_sim.cpp): the wind sea's FFT cascades, the ripple field.
layout(set = 0, binding = 51) uniform sampler2DArray u_ww_grad;
layout(set = 0, binding = 52) uniform sampler2DArray u_ww_disp;
layout(set = 0, binding = 53) uniform sampler2D u_ww_rip;
#define WW_GRAD u_ww_grad
#define WW_DISP u_ww_disp
#define WW_RIP u_ww_rip
#include "water_waves.glsl"   // the one set of wave functions every water body uses
// The local shallow-water solver round the camera (vk_engine/water_solver.cpp): its gradient, current and foam.
layout(set = 0, binding = 54) uniform sampler2D u_ws_r;
#define WS_TEX u_ws_r
#include "water_solver.glsl"
#include "water_relief.glsl"         // the stream's surface in relief: humps over stones, standing waves, pillows (wr_stream_surface)
#define SW_TERRAIN
#include "shore_wet.glsl"          // materials at the water: the wet band, wet albedo, growth, the bed's tint (water_wet.cpp)
#include "water_bed.glsl"          // the bed under the water from scanned sets (slots 43..46)
// The froxel fog volume's injected light (post_fx.cpp; as fx_fog.glsl reads it - last frame's,
// its view-projection pfx_trk.d.fog_vp): the light INSIDE clear water, terrain_rm_main_water.glsl.
layout(set = 0, binding = 57) uniform sampler3D u_wfx_inj0;
layout(set = 0, binding = 58) uniform sampler3D u_wfx_inj1;
// The sun's visibility at p (the fog's own shadow rays: trees, buildings, piers, the cloud shadow)
// and the local lights' light there (lamps, car beams; engine units). vis = 1, local = 0 where the
// volume has nothing.
float wfx_light(vec3 p, out vec3 local) {
    local = vec3(0.0);
    if (pfx_trk.d.fog2.w < 0.5) return 1.0;
    vec4 c = pfx_trk.d.fog_vp * vec4(p, 1.0);
    if (c.w < 1e-4) return 1.0;
    vec2 uv = clamp(c.xy / c.w * 0.5 + 0.5, vec2(0.0), vec2(1.0));
    float far_d = max(pfx_trk.d.fog1.w, 1.0);
    float dist = distance(p, pfx_trk.d.fog2.xyz);
    if (dist > far_d * 0.95) return 1.0;
    vec3 fc = vec3(uv, sqrt(clamp(dist / far_d, 0.0, 1.0)));
    vec4 v = (textureLod(u_wfx_inj0, fc, 0.0) + textureLod(u_wfx_inj1, fc, 0.0)) * 0.5;
    if (!(v.a > 1e-6)) return 1.0;
    vec3 X = v.rgb / v.a;
    float g = pfx_trk.d.fog0.w;
    float cs = dot(normalize(p - pfx_trk.d.fog2.xyz), normalize(scene.sun_direction.xyz));
    float ph = (1.0 - g * g) / (12.566371 * pow(max(1.0 + g * g - 2.0 * g * cs, 1e-4), 1.5));
    vec3 Sp = pfx_trk.d.fog0.rgb * ph;
    vec3 A = pfx_trk.d.fog1.rgb * (4.0 / 12.566371);
    const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
    float vis = clamp(dot(X - A, kL) / max(dot(Sp, kL), 1e-6), 0.0, 1.0);
    local = max(X - A - Sp * vis, vec3(0.0)) * 4.0;
    return vis;
}
// The open sea's projected grid (water_grid.cpp; water_grid.vert): its depth picture - reversed,
// depth = kWgNear / distance along the view axis, 0 = no sea. The sea's hit along this pixel's ray
// (m), or -1. The picture is at the render size; this pass may run at a lower one, so the place is
// found by projecting the ray (pc.mvp: this frame's view-projection, as the grid's).
layout(set = 0, binding = 62) uniform sampler2D u_sea_grid;
const float kWgNear = 0.05;
float wg_hit(vec3 ro, vec3 rd) {
    vec4 c = pc.mvp * vec4(ro + rd, 1.0);
    if (c.w <= 1e-5) return -1.0;
    vec2 uv = c.xy / c.w * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return -1.0;
    ivec2 sz = textureSize(u_sea_grid, 0);
    float zg = texelFetch(u_sea_grid, clamp(ivec2(uv * vec2(sz)), ivec2(0), sz - 1), 0).r;
    if (zg <= 0.0) return -1.0;
    // BETWEEN the picture's texels (2026-12-01): the nearest texel alone gave every pixel that fell in it
    // one distance - a wave's face seen from the front, where the distance changes fast from texel to
    // texel, stood in flat patches with hard edges ("banding"). The stored value (near / distance) is
    // linear on the screen for a flat piece of surface, so the four texels round the place are blended -
    // where all four are sea and of about one distance (not across a crest's outline against far water).
    {
        vec2 f = uv * vec2(sz) - 0.5;
        ivec2 i0 = ivec2(floor(f));
        vec2 w = f - vec2(i0);
        float a = texelFetch(u_sea_grid, clamp(i0, ivec2(0), sz - 1), 0).r;
        float b = texelFetch(u_sea_grid, clamp(i0 + ivec2(1, 0), ivec2(0), sz - 1), 0).r;
        float c2 = texelFetch(u_sea_grid, clamp(i0 + ivec2(0, 1), ivec2(0), sz - 1), 0).r;
        float d = texelFetch(u_sea_grid, clamp(i0 + ivec2(1, 1), ivec2(0), sz - 1), 0).r;
        float lo = min(min(a, b), min(c2, d)), hi = max(max(a, b), max(c2, d));
        if (lo > 0.0 && hi < lo * 1.12) zg = mix(mix(a, b, w.x), mix(c2, d, w.x), w.y);
    }
    return (kWgNear / zg) / max(dot(vec3(pc.mvp[0][3], pc.mvp[1][3], pc.mvp[2][3]), rd), 1e-4);
}
// The foam's lift on the open sea (m, for the cascades' weight 1): up to water_grid.y where the
// two long cascades fold over (whitecaps), as water_grid.vert lifts the grid.
float wt_foam_lift(vec2 p, float foot) {
    if (scene.water_grid.y <= 0.0) return 0.0;
    float fold = 0.0;
    for (int i = 0; i < 2; ++i) {
        float L = scene.water_fft_L[i];
        float k = 1.0 - smoothstep(0.03, 0.12, foot / L);
        if (k > 0.001) fold += k * textureLod(u_ww_grad, vec3(p / L, float(i)), 0.0).z;
    }
    float f = clamp(fold, 0.0, 1.0);
    return scene.water_grid.y * f * f * (3.0 - 2.0 * f);      // (a rounded swelling, as water_grid.vert: the fourth power stood in points)
}
#include "terrain_rm_bake.glsl"   // The baked ground texture: its pictures and the read of them
#include "ground_sun_cache.glsl"  // the ground's cached sun visibility: still objects' shadows on far ground (ground_sun.cpp)
#include "ground_fx.glsl"         // the ground effects' block (ground_fx.cpp)
#include "ground_lsd.glsl"        // the far ground's colour of placed objects (terrain_rm_main_light.glsl)
#include "rock_breaker.glsl"      // the breaker pattern and the colour strip of steep rock, shared with the rock formations (terrain_rm_main_ground.glsl)
// ---- The sun's shadow on the ground, as two functions ----
// They are called for every pixel by the full pass, or - settings: 'sun shadows at low
// resolution' - once per block of pixels by the low-resolution build, whose results the full
// pass then reads back (main: u_shade_lo). Both return 0 lit .. 1 shadowed.
// Terrain self-shadow: the walk over the baked heights, then the FBM march.
float rm_self_shadow_base(vec3 pos, vec3 nor, vec3 sunDir) {
    float self_shadow = 1.0;
    {
        float lit_g = 1.0;
#ifndef VIBE_WATER
        // (at home calcShadow walks the same baked heights itself now - this walk only for
        //  receivers outside it whose ray crosses the home tile, and for the comparison bit)
        if (distance(pos, scene.camera_pos.xyz) < 220.0 &&
            (RMDBG(16384) || any(greaterThan(abs(pos.xz), vec2(kHeightmapSide * 0.5 - 2.0))))) {
            float tg = 0.10;
            float g_top = terrainMaxHeight();
            for (int i = 0; i < 30; ++i) {
                vec3 q = pos + sunDir * tg;
                if (q.y > g_top) break;
                if (any(greaterThan(abs(q.xz), vec2(kHeightmapSide * 0.5 - 2.0)))) break;
                float hg = q.y - meshHeight(q.xz);
                lit_g = min(lit_g, smoothstep(-(0.10 + 0.02 * tg), -(0.02 + 0.004 * tg), hg));
                if (lit_g < 0.01) break;
                tg *= (i < 14) ? 1.5 : 1.22;
            }
        }
#endif /* ! VIBE_WATER */
        // The FBM self-shadow march (the most expensive part of terrain
        // shading) only where the heightmap walk left the point lit.
        self_shadow = 1.0 - lit_g;
        if (lit_g > 0.01)
            self_shadow = max(self_shadow, 1.0 - calcShadow(pos + nor * 0.05, sunDir));
    }
    return self_shadow;
}
#ifdef RM_QUAD_SHARE
// [forest 2026-12-05] THE SUN'S SHADOW RAYS SHARED IN 2 x 2 QUADS (the FSR / native path; scene.lp_flags bit
// 33554432, setting `terrain_quad_share`, light_port.cpp). Without Ray Reconstruction the soft shadow below takes
// 4 blocker rays and up to 8 shadow rays a pixel with a seed fixed to the ground (no temporal denoiser to average
// fewer): through the leaf cards of a wood that was 9 of the ground pass's 11 ms (1280 x 720, the densest cell).
// Here each pixel of a quad traces one quarter of that set - blocker ray q and shadow rays q, q+4, .. - and the
// four quarters are handed round with quad broadcasts, so every pixel still gets the whole set's answer, traced
// from four places one pixel apart (a 2 x 2 box over the shadow; the seed's cell is 2 - 4 pixels wide, so the
// four usually ARE one set split in four). A quarter whose pixel lies on another surface (view distance off by
// more than 20 % - a ridge's edge against the land behind; 4 % failed every vertical pair beyond some 40 m at the
// eye's grazing angle) or wants no rays is traced by the pixel itself. No history, no lag: it is this frame's rays.
// Used only when the four lanes are all here (rm_quad_share_on's ballot) - else the pixel traces all, as before.
bool rm_quad_lone();      // (below)
bool rm_quad_share_on() {
    if ((scene.rt_flags.x & 2) != 0 || (scene.lp_flags.x & 33554432) == 0) return false;
    uvec4 b = subgroupBallot(true);
    uint id = gl_SubgroupInvocationID & ~3u;
    return ((b[id >> 5u] >> (id & 31u)) & 15u) == 15u;      // (the same answer in all four lanes of a quad)
}
// Blocker ray i of the set (the PCSS search: what is toward the sun, how far); -1: nothing.
float rm_blocker_ray(vec3 origin, uvec3 seed_base, int i, float base_softness, vec3 tan_u, vec3 tan_v, vec3 sunDir) {
    float br1 = rmRand(seed_base + uvec3(i, 91u, 13u));
    float br2 = rmRand(seed_base + uvec3(i, 19u, 71u));
    float r   = sqrt(br1) * base_softness * 4.0;
    float ph  = 6.28318530718 * br2;
    vec3 d    = normalize(sunDir + (cos(ph) * tan_u + sin(ph) * tan_v) * r);
    float t_b;
    return closest_hit_no_terrain(origin, d, 100.0, t_b) ? t_b : -1.0;
}
// The shadow rays q, q+4, q+8 .. of the N_s stratified set: x = their blocked sum, yzw = the light let by.
vec4 rm_shadow_quarter(vec3 origin, uvec3 seed_base, int q, int N_s, float penumbra, vec3 tan_u, vec3 tan_v, vec3 sunDir) {
    int strata = int(ceil(sqrt(float(N_s))));
    float inv = 1.0 / float(strata);
    bool tint_on = (scene.lp_flags.x & 4) != 0 && scene.season.w <= 0.02;
    vec4 acc = vec4(0.0);
    for (int taken = q; taken < N_s; taken += 4) {
        int sx = taken % strata, sy = taken / strata;
        float r1 = rmRand(seed_base + uvec3(taken, 11u, 47u));
        float r2 = rmRand(seed_base + uvec3(taken, 53u, 23u));
        float r  = sqrt((float(sx) + r1) * inv) * penumbra;
        float ph = 6.28318530718 * (float(sy) + r2) * inv;
        vec3 d   = normalize(sunDir + (cos(ph) * tan_u + sin(ph) * tan_v) * r);
        g_rq_leaf_tint = tint_on; g_rq_T = vec3(1.0);
        if (any_hit_no_terrain(origin, d, 100.0)) acc.x += 1.0;
        else { acc.x += 1.0 - dot(g_rq_T, vec3(0.2126, 0.7152, 0.0722)); acc.yzw += g_rq_T; }
        g_rq_leaf_tint = false;
    }
    return acc;
}
// Called by all four lanes of the quad together (no lane may be inside a branch the others are not in).
float rm_sun_shadow_quad(bool want, vec3 origin, uvec3 seed_base, float base_softness, vec3 tan_u, vec3 tan_v,
                         vec3 sunDir, int N_s, float cam_d) {
    int q = int(gl_SubgroupInvocationID & 3u);
    // 1. the blocker search: this lane's ray, then the quad's four
    float bt = want ? rm_blocker_ray(origin, seed_base, q, base_softness, tan_u, tan_v, sunDir) : -1.0;
    float wd = want ? cam_d : -1.0;
    float pd[4], pb[4];
    pd[0] = subgroupQuadBroadcast(wd, 0u); pd[1] = subgroupQuadBroadcast(wd, 1u);
    pd[2] = subgroupQuadBroadcast(wd, 2u); pd[3] = subgroupQuadBroadcast(wd, 3u);
    pb[0] = subgroupQuadBroadcast(bt, 0u); pb[1] = subgroupQuadBroadcast(bt, 1u);
    pb[2] = subgroupQuadBroadcast(bt, 2u); pb[3] = subgroupQuadBroadcast(bt, 3u);
    float sum_t = 0.0;
    int hits = 0;
    // (a quad with a lane that is not the ground's - rm_quad_lone: the others trace their own quarters only,
    //  no stand-in rays for the missing one)
    bool part = rm_quad_lone() && min(min(pd[0], pd[1]), min(pd[2], pd[3])) <= 0.0;
    if (want) {
        for (int k = 0; k < 4; ++k) {
            bool ok = k == q || (pd[k] > 0.0 && abs(pd[k] - cam_d) < 0.2 * cam_d);
            if (!ok && part) continue;
            float t = ok ? pb[k] : rm_blocker_ray(origin, seed_base, k, base_softness, tan_u, tan_v, sunDir);
            if (t >= 0.0) { sum_t += t; ++hits; }
        }
    }
    // 2. the penumbra from the mean blocker distance (as the unshared path), then this lane's quarter
    bool on = want && hits > 0;
    float penumbra = 0.0;
    if (on) {
        g_rm_block_t = sum_t / float(hits);
        float scale = pow(max(sum_t / float(hits) * 0.1, 0.0), mix(1.0, 3.0, clamp(scene.rt_params2.w, 0.0, 1.0)));
        penumbra = clamp(base_softness * scale * 0.6, base_softness * 0.25, base_softness * 6.0);
    }
    vec4 mine = on ? rm_shadow_quarter(origin, seed_base, q, N_s, penumbra, tan_u, tan_v, sunDir) : vec4(0.0);
    float od = on ? cam_d : -1.0;
    float po[4]; vec4 pm[4];
    po[0] = subgroupQuadBroadcast(od, 0u); po[1] = subgroupQuadBroadcast(od, 1u);
    po[2] = subgroupQuadBroadcast(od, 2u); po[3] = subgroupQuadBroadcast(od, 3u);
    pm[0] = subgroupQuadBroadcast(mine, 0u); pm[1] = subgroupQuadBroadcast(mine, 1u);
    pm[2] = subgroupQuadBroadcast(mine, 2u); pm[3] = subgroupQuadBroadcast(mine, 3u);
    if (!on) return 0.0;
    vec4 all4 = vec4(0.0);
    float n_rays = 0.0;
    for (int k = 0; k < 4; ++k) {
        bool ok = k == q || (po[k] > 0.0 && abs(po[k] - cam_d) < 0.2 * cam_d);
        if (!ok && part) continue;
        all4 += ok ? pm[k] : rm_shadow_quarter(origin, seed_base, k, N_s, penumbra, tan_u, tan_v, sunDir);
        n_rays += float(k < N_s ? (N_s - k + 3) / 4 : 0);
    }
    if (n_rays < 0.5) {      // (fewer rays than lanes, and the lanes that had them are not there)
        all4 = rm_shadow_quarter(origin, seed_base, q % N_s, N_s, penumbra, tan_u, tan_v, sunDir);
        n_rays = float((N_s - q % N_s + 3) / 4);
    }
    float sh_raw = all4.x / n_rays;
    if (sh_raw < 0.999) g_rm_sun_tint = mix(vec3(1.0), (all4.yzw / n_rays) / (1.0 - sh_raw), clamp(scene.rt_params.w, 0.0, 1.0));
    return sh_raw * scene.rt_params.w;
}
// [forest3 2026-12-06] A pixel whose quad is NOT whole - the ground's edge against a trunk or a stone, the ground between
// grass blades now that the small plants are drawn before it (state/plants_first.h) - used to trace the whole set alone:
// four times a shared pixel's rays, on the pixels that show least of the ground. It traces its own quarter only, the
// one its place in the 2 x 2 gives it (lp_flags.x bit 67108864; VIBE_RM_QUAD_LONE=0: the whole set as before). The
// seed's cell is 2 - 4 pixels wide, so neighbours trace different quarters of one set.
bool rm_quad_lone() {
    return (scene.rt_flags.x & 2) == 0 && (scene.lp_flags.x & (33554432 | 67108864)) == (33554432 | 67108864);
}
int rm_lone_q() { return (int(gl_FragCoord.x) & 1) | ((int(gl_FragCoord.y) & 1) << 1); }
float rm_sun_shadow_lone(vec3 origin, uvec3 seed_base, float base_softness, vec3 tan_u, vec3 tan_v, vec3 sunDir, int N_s) {
    int q = rm_lone_q();
    float bt = rm_blocker_ray(origin, seed_base, q, base_softness, tan_u, tan_v, sunDir);
    if (bt < 0.0) return 0.0;
    g_rm_block_t = bt;
    float scale = pow(max(bt * 0.1, 0.0), mix(1.0, 3.0, clamp(scene.rt_params2.w, 0.0, 1.0)));
    float penumbra = clamp(base_softness * scale * 0.6, base_softness * 0.25, base_softness * 6.0);
    int q_s = q % clamp(N_s, 1, 4);
    vec4 a = rm_shadow_quarter(origin, seed_base, q_s, N_s, penumbra, tan_u, tan_v, sunDir);
    float cnt = float((N_s - q_s + 3) / 4);
    float sh_raw = a.x / cnt;
    if (sh_raw < 0.999) g_rm_sun_tint = mix(vec3(1.0), (a.yzw / cnt) / (1.0 - sh_raw), clamp(scene.rt_params.w, 0.0, 1.0));
    return sh_raw * scene.rt_params.w;
}
#endif
// Ray-traced shadow of objects (trees, castle, rocks): soft near the camera, one hard ray
// further out. `self_shadow`: the ground's own shadow there (where that is full, no far ray).
float rm_rt_sun_shadow(vec3 pos, vec3 nor, vec3 sunDir, float self_shadow) {
    float dyn_shadow = 0.0;
    float cam_dist_pos = distance(pos, scene.camera_pos.xyz);
    // Smooth-fade RT contributions across the LOD band rather than
    // leaving a visible cliff. lod_far comes from the user slider
    // (fog_band.w); lod_near is 60% of that. Effect ramps from 1.0
    // inside lod_near, to 0.0 at lod_far. Far pixels early-out.
    float lod_far  = max(50.0, scene.fog_band.w);
    float lod_near = lod_far * 0.6;
    float rt_lod_t = 1.0 - smoothstep(lod_near, lod_far, cam_dist_pos);
    bool do_rt = rt_lod_t > 0.005 && !RMDBG(32);

    // Gate on shadow_strength too — if the user dialled it to 0,
    // dyn_shadow gets multiplied by 0 at line ~2082 anyway, so the
    // 4 blocker rays + N_s shadow rays were burning BVH for nothing.
    bool rt_want = scene.rt_flags.x != 0 && do_rt && scene.rt_params.w > 1e-3 && !g_rm_dead;
    // [forest 2026-12-05] Quad sharing (rm_quad_share_on): the whole 2 x 2 quad comes in together, a pixel that
    // wants no rays only lends its lane (its quarter is then traced by the others themselves).
    bool qs = false;
#ifdef RM_QUAD_SHARE
    qs = rm_quad_share_on();
#endif
    if (rt_want || qs) {
        // base_softness from the global Shadow softness slider,
        // scaled by the terrain-specific scale (terrain_params.w).
        float base_softness = scene.rt_params.x;
        if (scene.terrain_params.w > 0.0) {
            base_softness *= max(0.05, scene.terrain_params.w);
        }
        // Sample count from global Shadow samples slider × near
        // multiplier, but capped to 6 for the terrain shader. PCSS
        // on terrain at the user's full slider (13+) was the dominant
        // per-frame RT shadow cost and pushed total per-frame work
        // over the GPU TDR threshold once the TLAS grew with streamed
        // dyn-props. cube.frag PCSS still uses the full slider.
        float near_mult = max(1.0, scene.terrain_extra.y);
        int N_s_cap = max(2, int(scene.terrain_rt_extra.x));
        // Under DLSS Ray Reconstruction (rt_flags.x bit 1) the seed changes every frame and the
        // denoiser averages over time: one shadow ray a frame is enough (as deferred_lighting.frag).
        bool rr_denoise = (scene.rt_flags.x & 2) != 0;
        int N_s = clamp(int(ceil(float(scene.rt_flags.y) * near_mult)),
                        rr_denoise ? 1 : 2, N_s_cap);
        if (rr_denoise) N_s = max(1, N_s / 2);     // (half the budget a frame, the other half next frame: deferred_lighting.frag does the same)

        vec3 ref_l = abs(sunDir.y) < 0.999 ? vec3(0.0, 1.0, 0.0)
                                            : vec3(1.0, 0.0, 0.0);
        vec3 tan_u = normalize(cross(ref_l, sunDir));
        vec3 tan_v = cross(sunDir, tan_u);
        // Bias along sun direction (NOT surface normal) — the FBM
        // normal varies high-frequency per pixel; using it offsets
        // each pixel's shadow cone slightly and produces dither.
        // (2026-12-11, intro3: "the lizard doesn't cast shadows": 10 cm toward the sun began the ray PAST a small caster -
        //  the ground within 10 cm of a 3 cm lizard, on the sun's side of its shadow, saw none of it, and at a low sun the
        //  shadow stood off its feet. Near the eye 2.5 cm and 2 mm up; the terrain is not in these rays' mask, so the ground
        //  itself cannot be met - only what stands on it, as it should.)
        vec3 origin = pos + sunDir * mix(0.025, 0.1, smoothstep(8.0, 30.0, cam_dist_pos)) + vec3(0.0, 0.002, 0.0);
        // Per-pixel + per-frame seed — TAA averages noisy samples.
#ifndef VIBE_WATER
        // World-anchored seed. The per-pixel + per-frame seed relied on
        // TAA to average it, but DLSS keeps it as detail: under tree
        // canopies (wide penumbra, every pixel partly lit) the ground was
        // a speckle that re-rolled every frame and crawled with the camera.
        // Hash the ground position on a grid matched to the pixel
        // footprint instead (power-of-two cell): the grain stays put on
        // the ground like texture.
        float rm_cell = exp2(ceil(log2(max(cam_dist_pos * 2.0 * scene.viewport.w, 1e-4))));
        ivec3 rm_q = ivec3(floor((pos + vec3(0.0, 0.25 * rm_cell, 0.0)) / rm_cell));
        uvec3 seed_base = rm_pcg3d(uvec3(rm_q) +
                                   uvec3(0u, 0u, uint(int(log2(rm_cell)) + 64) * 7919u));
        seed_base.z = 0u;
        // ...except under DLSS Ray Reconstruction (rt_flags.x bit 1): a
        // temporal denoiser needs noise that changes every frame; the
        // frozen grain read as texture and stayed as a blocky speckle.
        if ((scene.rt_flags.x & 2) != 0) seed_base = uvec3(gl_FragCoord.xy, scene.rt_flags.w);
#else /* VIBE_WATER */
        uvec3 seed_base = uvec3(gl_FragCoord.xy, scene.rt_flags.w);
#endif /* VIBE_WATER */

        // 1. Blocker search (4 rays, 4× softness cone).
        // (Ray Reconstruction: 2 blocker rays a frame estimate the same mean distance as 4 - and a
        // single one when the softness is so low that the rays are all but parallel anyway)
        // (One, whatever the softness - 2026-11-24. Here the search also decides whether any
        // shadow ray is traced at all: with one ray instead of two a pixel at the very rim of a
        // shadow finds its blocker half as often, in a frame - over the frames RR averages, the
        // rim is a little lighter. On open ground, where both rays missed, it halves the cost.)
#ifdef RM_QUAD_SHARE
        if (qs) {
            dyn_shadow = rm_sun_shadow_quad(rt_want, origin, seed_base, base_softness, tan_u, tan_v, sunDir, N_s, cam_dist_pos);
        } else if (rt_want && rm_quad_lone()) {
            dyn_shadow = rm_sun_shadow_lone(origin, seed_base, base_softness, tan_u, tan_v, sunDir, N_s);
        } else
#endif
        if (rt_want) {
        int kBlocker = rr_denoise ? 1 : 4;
        float sum_t = 0.0;
        int   hits  = 0;
        for (int i = 0; i < kBlocker; ++i) {
            float br1 = rmRand(seed_base + uvec3(i, 91u, 13u));
            float br2 = rmRand(seed_base + uvec3(i, 19u, 71u));
            float r   = sqrt(br1) * base_softness * 4.0;
            float ph  = 6.28318530718 * br2;
            vec3 j    = (cos(ph) * tan_u + sin(ph) * tan_v) * r;
            vec3 d    = normalize(sunDir + j);
            float t_b;
            // (exact leaf test here: with solid cards nearly every ray under a tree "finds a blocker"
            // and the full set of shadow rays is then traced for all those pixels - slower, not faster)
            if (closest_hit_no_terrain(origin, d, 100.0, t_b)) {
                sum_t += t_b;
                ++hits;
            }
        }
        if (hits > 0) {
            // 2. Penumbra estimate (cube.frag formulation).
            float avg_t = sum_t / float(hits);
            g_rm_block_t = avg_t;
            float t_norm = avg_t * 0.1;
            float curve_exp = mix(1.0, 3.0,
                                   clamp(scene.rt_params2.w, 0.0, 1.0));
            float scale = pow(max(t_norm, 0.0), curve_exp);
            float penumbra = clamp(base_softness * scale * 0.6,
                                    base_softness * 0.25,
                                    base_softness * 6.0);

            // 3. Stratified shadow rays.
            int strata = int(ceil(sqrt(float(N_s))));
            float inv = 1.0 / float(strata);
            int taken = 0;
            float blocked = 0.0;
            vec3 vis3 = vec3(0.0);
            bool tint_on = (scene.lp_flags.x & 4) != 0 && scene.season.w <= 0.02;
            for (int sy = 0; sy < strata && taken < N_s; ++sy) {
                for (int sx = 0; sx < strata && taken < N_s; ++sx) {
                    float r1 = rmRand(seed_base + uvec3(taken, 11u, 47u));
                    float r2 = rmRand(seed_base + uvec3(taken, 53u, 23u));
                    float u1 = (float(sx) + r1) * inv;
                    float u2 = (float(sy) + r2) * inv;
                    float r  = sqrt(u1) * penumbra;
                    float ph = 6.28318530718 * u2;
                    vec3 j   = (cos(ph) * tan_u + sin(ph) * tan_v) * r;
                    vec3 d   = normalize(sunDir + j);
                    g_rq_leaf_tint = tint_on; g_rq_T = vec3(1.0);
                    if (any_hit_no_terrain(origin, d, 100.0)) blocked += 1.0;
                    else { blocked += 1.0 - dot(g_rq_T, vec3(0.2126, 0.7152, 0.0722)); vis3 += g_rq_T; }
                    g_rq_leaf_tint = false;
                    ++taken;
                }
            }
            float sh_raw = blocked / float(taken);
            if (sh_raw < 0.999) g_rm_sun_tint = mix(vec3(1.0), (vis3 / float(taken)) / (1.0 - sh_raw), clamp(scene.rt_params.w, 0.0, 1.0));
            dyn_shadow = sh_raw * scene.rt_params.w;
        }
        }
    }
    // 4. Max-combine: the FBM self-shadow is the analogue of
    //    cube.frag's heightmap bake — clean, no noise. Where the
    //    surface is in self-shadow, we take that value verbatim.
    //    Where it's lit, the RT cone fills in castle / cube
    //    contributions. Result reads identical to the rasterised
    //    terrain shadow path.
    // Far field: beyond the soft RT shadow band (RT LOD distance) the object
    // shadows (trees, castle, rocks) used to stop dead. Out to ~900 m one
    // hard shadow ray per pixel keeps them - a penumbra is sub-pixel there
    // anyway - blended in across the band.
    if (scene.rt_flags.x != 0 && scene.rt_params.w > 1e-3 &&
        rt_lod_t < 0.999 && cam_dist_pos < 900.0 && self_shadow < 0.99 && !RMDBG(32) && !g_rm_dead) {
        float far_w = 1.0 - smoothstep(700.0, 900.0, cam_dist_pos);
        // (the still objects' part from the ground's cached sun visibility where it is made -
        //  ground_sun_cache.glsl; what moves casts through the contact shadow there)
        float far_v = -1.0;
#ifdef VIBE_GSC_READ
        far_v = gsc_read(pos, cam_dist_pos);
#endif
        float far_sh;
        if (far_v >= 0.0) far_sh = (1.0 - far_v) * scene.rt_params.w * far_w;
        else {
        vec3  fo = pos + nor * (0.15 + cam_dist_pos * 0.002) + sunDir * (0.3 + cam_dist_pos * 0.002);
        g_rq_leaf_solid = scene.season.w <= 0.02 && ((scene.rt_flags.x >> 2) & 3) >= 1;
        // (the nearest hit, not the first found: its distance tells a canopy from a far crag - g_rm_block_t)
        float far_t;
        far_sh = closest_hit_no_terrain(fo, sunDir, 220.0, far_t) ? scene.rt_params.w * far_w : 0.0;
        if (far_sh > 0.0 && g_rm_block_t < 0.0) g_rm_block_t = far_t;
        g_rq_leaf_solid = false;
        }
        dyn_shadow = mix(far_sh, dyn_shadow, rt_lod_t);
    }
    return dyn_shadow;
}

// The "first start" build of this shader (terrain_raymarch_lite.frag.spv). The full shader is so
// large that a graphics driver needs a minute or more to compile it the first time; the game
// does not wait for that. It starts on this build - the same ground, found by the same march,
// so everything standing on it is where it belongs - shaded in the simplest way (slope and
// height give the colour, sun and sky the light, flat water), and switches to the full shader
// the moment the driver has it ready (finish_terrain_raymarch_pipeline).
// (Also in the full build: the shading test's flat water. Not in the water-plane build, which must not write depth.)
#ifndef VIBE_WATER
void lite_out(vec3 p, vec3 col) {
    vec4 clip = pc.mvp * vec4(p, 1.0);
    gl_FragDepth = dz_cap(clip.z / max(clip.w, 1e-4), 0.999989);
    if (!FLAT_GROUND) col = mix(col, scene.distance_fog_color.rgb, distanceFogAmount(p, scene.camera_pos.xyz));
    outColor = vec4(col, 1.0);
    outGBuffer0 = vec4(clamp(col, vec3(0.0), vec3(1.0)), 8.0 / 255.0);
    outGBuffer1 = vec4(0.5, 0.5, 0.7, 0.0);
    vec4 prev_clip = pc.prev_mvp * vec4(p, 1.0);
    outMotion = (clip.w > 0.0 && prev_clip.w > 0.0)
        ? (clip.xy / clip.w - prev_clip.xy / prev_clip.w) * 0.5 - scene.restir_params.zw : vec2(0.0);
}
#endif

void main() {
    g_far_chart = scene.globe_info.x > 0.5;
    nf_setup();
    foot_bounds_init();      // footprints in the snow (winter)
#ifndef VIBE_WATER
    // Ray reconstruction: vWNear / vWFar (relative to the camera) were computed in the vert
    // shader (pc.model × ndc-near / ndc-far) and interpolated. Per
    // pixel we just need the homogeneous divide + subtract + normalize
    // — the matrix multiplies that used to dominate this stub are gone.
#else /* VIBE_WATER */
    // World position of the water surface at this pixel comes directly
    // from the rasterised plane's vertex interpolation (vWPos). The old
    // inv(view_proj) reconstruction (`pc.model * ndc...`) drifted by
    // µm-mm per frame as camera moved — the user saw this as the
    // shoreline orientation shifting with every camera move. Perspective-
    // correct interp of fixed vertex positions is bit-stable per camera
    // pose and matches the rasterised depth exactly. Ray dir & ray-t
    // are derived from (vWPos - camera) so reflection helpers below see
    // the same world geometry.
#endif /* VIBE_WATER */
#ifdef VIBE_BAKE
    // The bake build (terrain_rm_bake.glsl; vk_engine/terrain_bake.cpp): this fragment is a texel of
    // one level of the baked ground texture. model[0] = the window's first world index (x, z),
    // the texel's size, and the distance the level is made for. The texel's world index is the
    // one inside the window that falls on this place in the picture; the eye stands straight
    // above it at the level's distance. No footprints (they change from step to step).
    g_foot_r2 = -1.0;
    ivec2 bake_w0 = ivec2(pc.model[0].xy);
    ivec2 bake_i  = bake_w0 + ((ivec2(gl_FragCoord.xy) - bake_w0) & (kBakeSize - 1));
    vec2  bake_xz = (vec2(bake_i) + 0.5) * pc.model[0].z;
    float t = pc.model[0].w;
    g_bake_cam_d = t;
#ifdef VIBE_SUN_CACHE
    // The ground's cached sun visibility (ground_sun_cache.glsl; vk_engine/ground_sun.cpp): this
    // texel's ground, one ray toward the sun against the still objects - the far ray of
    // rm_rt_sun_shadow, from the same place. model[1].xy: the distances from the eye this level is
    // made for (outside them: 0, "not made" - the terrain pass traces there itself).
    {
        float v = 0.0;
        vec2  dxz = bake_xz - scene.camera_pos.xz;
        if (dot(dxz, dxz) <= pc.model[1].y * pc.model[1].y && scene.sun_direction.y > 0.0) {
            vec3  sp = vec3(bake_xz.x, rm_patch_height(bake_xz, t, false), bake_xz.y);
            float d3 = distance(sp, scene.camera_pos.xyz);
            if (d3 >= pc.model[1].x && d3 <= pc.model[1].y) {
                float e  = max(pc.model[0].z, 0.25);
                float hx = rm_patch_height(bake_xz + vec2(e, 0.0), t, false);
                float hz = rm_patch_height(bake_xz + vec2(0.0, e), t, false);
                vec3  nr = normalize(vec3(sp.y - hx, e, sp.y - hz));
                vec3  L  = scene.sun_direction.xyz;
                vec3  fo = sp + nr * (0.15 + d3 * 0.002) + L * (0.3 + d3 * 0.002);
                g_rq_leaf_solid = scene.season.w <= 0.02 && ((scene.rt_flags.x >> 2) & 3) >= 1;
                v = gsc_any_hit(fo, L, 220.0) ? 1.0 / 255.0 : 1.0;
                if (pc.model[1].z > 0.5) v = 1.0 / 255.0;      // (VIBE_TEST_GROUND_SUN=1: all "shadowed" - to see where it is read)
            }
        }
        outColor = vec4(v, 0.0, 0.0, 1.0);
        return;
    }
#endif
    vec3  rd = vec3(0.0, -1.0, 0.0);
    vec3  ro = vec3(bake_xz.x, rm_patch_height(bake_xz, t, false) + t, bake_xz.y);
    bool  water_on = scene.water_params.x > 0.5, water_only = false;
    float water_y = scene.water_params.y, t_water = -1.0, t_water_plane = -1.0;
#else
    vec3 ro = scene.camera_pos.xyz;
#ifndef VIBE_WATER
    vec3 rd = normalize(vWFar.xyz / vWFar.w - vWNear.xyz / vWNear.w);
#else /* VIBE_WATER */
    vec3 _to_surf = vWPos - ro;
    vec3 rd = normalize(_to_surf);
#endif /* VIBE_WATER */

    // Water plane intersection FIRST — its `t` gives us a max distance
    // for the heightfield march: terrain past the water plane can't be
    // visible above water anyway (water is opaque-ish). Used as the
    // raymarch's t_max so far rays aren't wasted on terrain hidden
    // beneath water.
    bool water_on = scene.water_params.x > 0.5;
    float water_y = scene.water_params.y;
#ifndef VIBE_WATER
    float t_water_plane = -1.0;
    if (water_on && abs(rd.y) > 1e-4) {
        // (the level is not one number: the open sea stands 1 m under the datum and the river falls
        //  to it down its course - water_level.glsl. From the level at the eye, three steps of the
        //  fixed point t = (level(P(t)) - y) / rd.y: the level changes by a metre over kilometres)
        float wy0 = water_y;
        if (SW_ON(8192)) {
            float lv = wl_at(ro.xz);
            for (int i = 0; i < 5; ++i) {      // (5: the rapids' face and jump - water_level.glsl wl_jump - converge slower than the gentle fall)
                float tw = (lv - ro.y) / rd.y;
                if (tw <= 0.0) break;
                lv = wl_at(ro.xz + rd.xz * min(tw, 3.0e4));
            }
            water_y = lv;
        }
        float tw = (water_y - ro.y) / rd.y;
        if (tw > 0.0) t_water_plane = tw;
        else water_y = wy0;
    }
    // From high up (flying out): the water plane is the local lake, not an ocean to
    // the horizon - beyond the landscape the planet itself is drawn (compose.frag).
    // (No further than the terrain march reaches: past that there is no shore to bound it,
    // and from above 1.5 km it was a pale disc of "sea" under the camera.)
    // (The cut comes in from the horizon: at 220 m it lies beyond it and closes in to the march's
    // range by 1200 m. It used to drop to that range the moment the camera passed 220 m - all
    // the sea between 23 km and the horizon turned into the far field's colour in one frame.)
    if (ro.y > 220.0 && t_water_plane > rm_far_limit(ro.y) * mix(3.0, 1.0, smoothstep(220.0, 1200.0, ro.y))) t_water_plane = -1.0;
#else /* VIBE_WATER */
    // Distance to the water plane is just |vWPos - camera|. Replaces the
    // analytic ray-vs-plane intersection (which was algebraically equal
    // but numerically drifted with inv_vp, same root cause as wpos drift).
    float t_water_plane = water_on ? length(_to_surf) : -1.0;
#endif /* VIBE_WATER */

    // Water-only mode: the mesh terrain path already rasterised the
    // ground (with depth) this frame, so we must NOT raymarch terrain
    // again — just produce the water surface. scene.terrain_local_info.x
    // is 1.0 when the engine runs this pass purely for water on top of
    // mesh terrain. t = -1 (no terrain hit) makes the resolve below
    // treat the water plane as the surface; non-water pixels discard,
    // letting the rasterised mesh show, and the water fragment's
    // gl_FragDepth (written at the water surface) is hardware depth-
    // tested against the mesh depth so hills correctly occlude water.
    // Skips the expensive terrain march entirely — only the water
    // plane + the existing full water shading (all styles, foam,
    // showthrough, reflection) run. Identical water to the FBM path.
#ifndef VIBE_WATER
    bool water_only = scene.terrain_local_info.x > 0.5;
#else /* VIBE_WATER */
    // This shader is ONLY ever bound by the rasterised water-plane
    // pipeline, so water-only is unconditional — the mesh terrain
    // already owns the ground this frame; we just shade water.
    bool water_only = true;
#endif /* VIBE_WATER */
#ifdef VIBE_MARCH_ONLY
    {
        // This build IS the low-resolution march: one distance per block of pixels, nothing else.
        bool  air_lo = ro.y > terrainMaxHeight() + 60.0;
        // No further than the nearest object that covers the WHOLE block (the farthest of the
        // depth pre-pass's pixels under it): the full pass does not march behind trees, rocks
        // or walls either - without this the block's ray walked on to the ground behind them.
        float t_lim = t_water_plane;
        float t_obj_far = 1e9;
        {
            float dv = scene.rm_perf.y;
            vec2 c = gl_FragCoord.xy * dv * scene.viewport.zw;            // the block's centre
            vec2 o = (dv > 2.5 ? 0.25 * dv : 0.0) * scene.viewport.zw;     // (wider blocks: four gathers)
            vec4 g0 = dz_std(textureGather(u_prepass_depth, c - o, 0));
            float zf = max(max(g0.x, g0.y), max(g0.z, g0.w));
            if (dv > 2.5) {
                vec4 g1 = dz_std(textureGather(u_prepass_depth, c + o, 0)), g2 = dz_std(textureGather(u_prepass_depth, c + vec2(o.x, -o.y), 0)),
                     g3 = dz_std(textureGather(u_prepass_depth, c + vec2(-o.x, o.y), 0));
                zf = max(max(zf, max(max(g1.x, g1.y), max(g1.z, g1.w))),
                         max(max(max(g2.x, g2.y), max(g2.z, g2.w)), max(max(g3.x, g3.y), max(g3.z, g3.w))));
            }
            if (zf < 0.9999999) {
                vec4 Pp = mix(vWNear, vWFar, zf);
                t_obj_far = length(Pp.xyz / Pp.w) * 1.02 + 0.3;
                if (t_lim < 0.0 || t_obj_far < t_lim) t_lim = t_obj_far;
            }
        }
        float tg = 0.0;
        float r = (water_only || air_lo) ? 0.0
                : raymarch_lo(ro, rd, t_lim, 1.68 * scene.viewport.w * scene.rm_perf.y * 0.75, tg);
        // (stopped at an object, or at the water: the grass may still stand in front of it)
        if (tg > 1e8 && t_lim > 0.0) tg = 0.0;
        outColor = vec4(r, tg, 0.0, 0.0);
        // The sun's shadow at this block's hit (rm_perf.x bit 4): march on to the ground, and
        // unless something stands in front of it there, work out the two shadow terms once
        // for the whole block.
        outShadeLo = vec4(0.0);
        // (Not where an object stands in front of the ground - trees, rocks, the castle: the
        // full pass does not shade the ground there either. The depth pre-pass tells, before
        // any marching is done.)
        bool  hidden = t_obj_far < r;
        // (rm_perf.x bit 8, "start from the low-resolution hit": the hit alone is kept, w = 0.25)
        if ((int(scene.rm_perf.x) & 12) != 0 && r > 0.0 && r < 1e8 && !hidden) {
            g_rm_no_relief = true;
            float th = raymarch(ro, rd, min(t_lim > 0.0 ? t_lim : 1400.0, 1400.0), r);
            g_rm_no_relief = false;
            if (th > 0.0 && th < 1400.0 && (t_water_plane < 0.0 || th < t_water_plane)) {
                vec3 sun = scene.sun_direction.xyz;
                outShadeLo = vec4(0.0, 0.0, th, 0.25);
                if ((int(scene.rm_perf.x) & 4) != 0) {
                    // (the baked landscape's normal: enough to tell which way the ground faces
                    // and to lift the shadow rays off it; the point itself a little above the
                    // relief-free hit, where the drawn ground is)
                    vec3 ph = ro + rd * th + vec3(0.0, 0.12 * (1.0 - smoothstep(10.0, 26.0, th)), 0.0);
                    vec3 nh = all(lessThan(abs(ph.xz), vec2(kHeightmapSide * 0.5 - 2.0))) ? meshNormal(ph.xz) : vec3(0.0, 1.0, 0.0);
                    // (well turned from the sun: left to the pixels themselves - none of them
                    // that is lit after all may inherit a block's "no light")
                    if (dot(nh, sun) > -0.30) {
                        float ss = RMDBG(4) ? 0.0 : rm_self_shadow_base(ph, nh, sun);
                        float ds = rm_rt_sun_shadow(ph, nh, sun, ss);
                        outShadeLo = vec4(ss, ds, th, 1.0);
                    }
                }
            }
        }
        return;
    }
#endif
    // The FBM heightfield IS the mesh terrain (the CDLOD mesh is baked
    // from this exact noise), so the water's FBM-driven shore depth,
    // showthrough and reflection all agree with the rasterised ground.
    // We still run the real terrain march here so water shades ONLY
    // where it is genuinely the closest surface — identical cost and
    // behaviour to the proven-stable FBM path (no t=-1 overdraw TDR).
    // In water-only mode the FBM terrain itself is never SHADED (the
    // mesh owns the ground); terrain-hit pixels are discarded below so
    // the rasterised mesh shows through.
#if defined(VIBE_WATER_PASS) || defined(VIBE_GROUND)
    // THE GROUND PASS AND THE WATER PASS (vk_engine/terrain_water_pass.cpp): the hit pass before them
    // (VIBE_HIT) found this pixel's surface and left it at binding 64. Everything the shading takes
    // from the search is rebuilt from it here, with the same expressions the search used.
    vec4  wrec = imageLoad(u_water_hit, ivec2(gl_FragCoord.xy));
#ifdef VIBE_GROUND
#ifdef RM_QUAD_SHARE
    {
        // (sky, an object or a plant in front, or water: not the ground's. A quad with no ground at all is dropped;
        //  in a quad that has some, the pixel without is DEMOTED - it stays for the derivatives of the others and
        //  traces nothing, g_rm_dead. On every upscaler path, Ray Reconstruction too: its one ray a pixel was
        //  traced by the helpers as well. lp_flags.x bit 67108864, VIBE_RM_QUAD_LONE=0: the plain discard as before.)
        bool mine = wrec.y >= 2.5;
        if ((scene.lp_flags.x & 67108864) != 0) {
            bool any = subgroupQuadBroadcast(mine, 0u) || subgroupQuadBroadcast(mine, 1u) ||
                       subgroupQuadBroadcast(mine, 2u) || subgroupQuadBroadcast(mine, 3u);
            if (!any) discard;
            // (the demoted pixel shades at the distance of the quad's ground, not at the eye: at distance 0 it ran the
            //  dearest, close-up material for nothing, and the others' derivatives were taken against the eye)
            float t_mine = mine ? wrec.x : 0.0;
            float t_quad = max(max(subgroupQuadBroadcast(t_mine, 0u), subgroupQuadBroadcast(t_mine, 1u)),
                               max(subgroupQuadBroadcast(t_mine, 2u), subgroupQuadBroadcast(t_mine, 3u)));
            if (!mine) { g_rm_dead = true; wrec = vec4(t_quad, 3.0, 0.0, 0.0); demote; }
        } else if (!mine) discard;
    }
#else
    if (wrec.y < 2.5) discard;                       // (sky, an object in front, or water: not the ground's)
#endif
#else
    if (wrec.y < 0.5 || wrec.y > 2.5) discard;       // (not water)
#endif
    bool  air = !water_only && ro.y > terrainMaxHeight() + 60.0;
    bool  patch_mode = pc.tex_params.x < 0.0 && !water_only && !air;
    g_bake_t0 = patch_mode ? pc.grass_params.y : (air && pc.grass_params.y < 0.0) ? -pc.grass_params.y : 0.0;
    if (RMDBG(1073741824) && RMDBG(268435456) && RMDBG(134217728)) g_bake_t0 = 0.0;      // (road_probe.glsl: the ground per pixel)
    g_bake_lmin = floor(g_bake_t0 / 8.0);
    g_bake_t0 -= 8.0 * g_bake_lmin;
    if (g_bake_t0 >= 4.0) { g_bake_t0 -= 4.0; g_bake_top = 6.0; }       // (no far levels: VIBE_NO_GROUND_VT=1 - terrain_rm_bake.glsl)
#ifdef VIBE_GROUND
    float t = wrec.x;                                // (the ground's hit)
    g_patch_steep = clamp((wrec.y - 3.0) * 2.0, 0.0, 1.0);      // (the weight of the patch mesh over the formula: terrain_rm_heightfield.glsl rm_patch_hit)
    float t_water = -1.0;
    if (SW_ON(2048) && wrec.z > 0.5) {
        // VIBE_DEBUG_STREAM_EDGE=1: the rule that left this ground dry beside the stream (the hit
        // pass's wt_dbg_r): blue beyond the reach, green ground above the surface, cyan the same in
        // the sinking margin, yellow the walk back began under water, magenta an edge crossing;
        // darker on odd segments.
        int rr = int(wrec.z + 0.5);
        vec3 dc = rr == 1 ? vec3(0.1, 0.2, 1.0) : rr == 2 ? vec3(0.1, 0.8, 0.1) : rr == 3 ? vec3(0.0, 0.9, 0.9) : rr == 4 ? vec3(1.0, 0.9, 0.0) : vec3(1.0, 0.0, 1.0);
        dc *= (int(wrec.w - 1.0) & 1) != 0 ? 0.55 : 1.0;
        vec4 cd = pc.mvp * vec4(ro + rd * t, 1.0);
        gl_FragDepth = dz_cap(cd.z / max(cd.w, 1e-4), 0.999989);
        outColor = vec4(dc * 0.3, 1.0);
        outMotion = vec2(0.0);
        outGBuffer0 = vec4(dc * 0.3, 8.0 / 255.0);
        outGBuffer1 = vec4(0.5, 0.5, 0.7, 0.0);
        return;
    }
#else
    float t = -1.0;                                  // (the ground behind: not used by the water's shading)
    float t_water = wrec.x;
    float wt_stream_y = wrec.y > 1.5 ? wrec.z : -1e9;      // (the stream's surface as the hit found it: z holds it for the stream)
    float wt_sw_k = wrec.y > 1.5 ? 0.0 : wrec.z;
    vec2  wt_sw_g = wt_sw_k > 1e-4 ? wt_sw_k * wt_swell((ro + rd * t_water).xz, scene.water_params.w).yz : vec2(0.0);
    float wt_shore_d = wrec.w;
    float wt_fft_k = wrec.y > 1.5 ? 0.0 : clamp((wrec.y - 1.0) / 0.4, 0.0, 1.0);      // (the hit's cascade weight)
    bool  wt_sea_new = scene.water_fft.y > 1.5;
#endif
#else
#ifndef VIBE_WATER
    // Stop at the nearest pre-pass surface (full-resolution pass only: the
    // depth copy matches this target pixel for pixel). The depth test
    // already rejected the terrain behind trees / rocks / the castle - but
    // only after the whole march and the shading had been paid for. Not
    // when the water plane is nearer than the object (things standing in
    // the water are seen through it).
    float t_stop = t_water_plane;
    bool  obj_stop = false;
    float t_obj_end = -1.0;     // (the object's own distance, unpadded: the stream's search ends there)
    if (pc.emissive.x < 0.0 && !water_only) {
        float zpre = dz_std(texelFetch(u_prepass_depth, ivec2(gl_FragCoord.xy), 0).r);
        if (zpre < 0.9999999) {
            vec4 Pp = mix(vWNear, vWFar, zpre);
            Pp.xyz += ro * Pp.w;                 // (vWNear / vWFar are relative to the camera)
            t_obj_end = distance(Pp.xyz / Pp.w, ro);
            float t_obj = t_obj_end * 1.02 + 0.3;
            // Inside the castle: camera and surface both stand on the flat
            // plateau (a square, so the whole sight line does too) - the
            // ground cannot be in front of that surface. Without this every
            // courtyard pixel marched along just above the hidden ground.
            {
                vec3 Po = Pp.xyz / Pp.w;
                vec2 e  = vec2(pc.color.z);
                if (all(lessThan(abs(ro.xz - pc.color.xy), e)) && all(lessThan(abs(Po.xz - pc.color.xy), e)) &&
                    ro.y > pc.color.w + 0.02 && Po.y > pc.color.w + 0.02 &&
                    sampleHeightDelta(Po.xz) < 0.015 && sampleHeightDelta(0.5 * (Po.xz + ro.xz)) < 0.015)
                    RM_NO_SURFACE;
            }
            if (t_water_plane < 0.0 || t_obj < t_water_plane) { t_stop = t_obj; obj_stop = true; }
        }
        // [forest3 2026-12-06] A small plant in front (the stop depth is nearer than the pre-pass): the ground is
        // looked for no further than the plant - 0.3 % and 4 cm past it, not the objects' 2 % and 30 cm (ground
        // is always that near behind a blade of grass; a plant has no base the relief could rise through).
        float zstop = dz_std(texelFetch(u_stop_depth, ivec2(gl_FragCoord.xy), 0).r);
        if (zstop < zpre) {
            vec4 Ps = mix(vWNear, vWFar, zstop);
            float t_plant = length(Ps.xyz / Ps.w) * 1.003 + 0.04;
            if ((t_water_plane < 0.0 || t_plant < t_water_plane) && (!obj_stop || t_plant < t_stop)) { t_stop = t_plant; obj_stop = true; }
        }
    }
    // From the air (the eye well above the highest ground) the whole landscape is found by
    // the far march: a careful walk made for the full-detail heights. The normal march takes
    // long strides at distance, counting on the smoothed far LOD - with the detail kept from
    // the air it stepped over thin ridges and left cracks and slivers in the land.
    // The same anywhere outside the home tile: the normal march leans on that tile's baked
    // heights to skip empty space, and without them lost the land beyond a hundred metres
    // (the water plane showed instead).
    // (Outside the home tile on the ground the normal march is used again: it lost the land there
    // only through the empty-space bug fixed in terrain_rm_heightfield.glsl, and the far march for
    // every pixel cost five times as much.)
    bool air = !water_only && ro.y > terrainMaxHeight() + 60.0;
    // The patch renderer (settings 'terrain_patches'; vk_engine/terrain_patches.cpp): the ground
    // within the march's reach was rasterised as a mesh into a depth picture of its own before
    // this pass, and this pixel reads its distance there instead of marching for it
    // (tex_params.x, the march's step count, is negative then). Everything else - what stands in
    // front, the water, the far march, the shading - is as it was. Not from the air.
    bool patch_mode = pc.tex_params.x < 0.0 && !water_only && !air;
    // Where the low-resolution march got to: the nearest of the four blocks round this
    // pixel (each is clear to there by more than its own width). 1e9: no ground in range.
    // (The low-resolution terrain pass - pc.emissive.x > 0, rm_perf.x bit 32 - starts there too.
    //  Not for speed: a ray that skims ground falling away from the camera creeps along it in
    //  ever smaller steps and, started at the eye, was taken for a hit a hundred metres out -
    //  a strip of far field drawn in FRONT of the wood beyond it, over the trunks. Started
    //  where the low-resolution march got to, it has those steps left for the ground it is
    //  really going to. Its pixels are not the picture's: the place is taken from vNDC.)
    float t_start = 0.0;
    bool  lr_start = pc.emissive.x > 0.0 && (int(scene.rm_perf.x) & 32) != 0;
    if ((int(scene.rm_perf.x) & 1) != 0 && (pc.emissive.x < 0.0 || lr_start) && !water_only && !air) {
        vec2 mpx = lr_start ? (vNDC * 0.5 + 0.5) / scene.viewport.zw : gl_FragCoord.xy;      // in the picture's pixels
        vec4 g4 = textureGather(u_march_lo, mpx / (scene.rm_perf.y * vec2(textureSize(u_march_lo, 0))), 0);
        t_start = min(min(g4.x, g4.y), min(g4.z, g4.w));
        // "Start from the low-resolution hit" (rm_perf.x bit 8): that march went on to the
        // ground itself (without the close relief). Where the four blocks round this pixel
        // agree on how far it is - one unbroken slope, no edge between them - this pixel
        // starts a little short of the nearest of them and has only the last steps to do.
        // Checked: the starting point has to be clear of the ground, relief included.
        if ((int(scene.rm_perf.x) & 8) != 0 && t_start > 0.0 && t_start < 1e8) {
            vec2 suv = gl_FragCoord.xy / (scene.rm_perf.y * vec2(textureSize(u_shade_lo, 0)));
            vec4 h4 = textureGather(u_shade_lo, suv, 2), v4 = textureGather(u_shade_lo, suv, 3);
            if (min(min(v4.x, v4.y), min(v4.z, v4.w)) > 0.1) {
                float h_lo = min(min(h4.x, h4.y), min(h4.z, h4.w)), h_hi = max(max(h4.x, h4.y), max(h4.z, h4.w));
                if (h_hi - h_lo < 0.02 * h_lo + 0.5) {
                    float tc = h_lo - (0.6 / clamp(-rd.y, 0.1, 1.0) + 0.006 * h_lo);
                    if (tc > t_start) {
                        vec3 pc0 = ro + rd * tc;
                        if (pc0.y - terrainM_lod(pc0.xz, tc) > 0.34) t_start = tc;
                    }
                }
            }
        }
    }
    g_bake_t0 = patch_mode ? pc.grass_params.y : (air && pc.grass_params.y < 0.0) ? -pc.grass_params.y : 0.0;       // (the baked ground texture: with the patches only - terrain_rm_bake.glsl)
    if (RMDBG(1073741824) && RMDBG(268435456) && RMDBG(134217728)) g_bake_t0 = 0.0;      // (road_probe.glsl with 134217728 as well: the ground worked out per pixel, not from its baked texture)
    g_bake_lmin = floor(g_bake_t0 / 8.0);                   // (its first level in use rides in the eights)
    g_bake_t0 -= 8.0 * g_bake_lmin;
    if (g_bake_t0 >= 4.0) { g_bake_t0 -= 4.0; g_bake_top = 6.0; }   // (4 more: no far levels, VIBE_NO_GROUND_VT=1)
    float t = water_only ? raymarchMesh(ro, rd, t_water_plane)
                         : (air ? -1.0 : patch_mode ? rm_patch_hit(ro, rd, t_stop)
                                : (t_start > 1e8 ? -1.0 : raymarch(ro, rd, t_stop, t_start)));
    // An object owns this pixel - unless it stands in the stream with its seen point under the
    // stream's surface (2026-11-28, the owner: "the rocks in the little river are completely visible
    // even when the water is in front of it"). The stream lies above the sea's plane, so the plane
    // test above never put the water in front; without a ground hit the stream's search below never
    // ran and the boulders showed dry. Now the search runs to the object and the water is recorded.
    bool obj_stream = false;
    if (!air && obj_stop && t < 0.0) {
#ifdef VIBE_HIT
        if (scene.stream_info.x > 1.5 && t_obj_end > 0.0) {
            vec3 Po = ro + rd * t_obj_end;
            obj_stream = wr_stream_surface(Po.xz) > Po.y + 0.002;
        }
#endif
        if (!obj_stream) RM_NO_SURFACE;
    }
    // From the air (above 1 km): the landscape beyond the normal march's reach.
    if (t < 0.0 && !water_only && (air || !obj_stop)) {
        float fl = rm_far_limit(ro.y);
        t = raymarch_far(ro, rd, (t_stop > 0.0) ? min(fl, t_stop) : fl, air);     // (t_stop: the water plane or an object in front)
        if (obj_stop && t < 0.0) RM_NO_SURFACE;
    }

#if !defined(VIBE_WATER) && !defined(VIBE_LITE) && !defined(VIBE_HIT)
    if (RMDBG(64)) {
        // Profiling (VIBE_RM_SKIP bit 64): the march alone. Nothing is shaded; the picture
        // shows how many steps each pixel's march took (black 0 .. white 64, red beyond).
        if (t < 0.0) discard;
        vec4 cd = pc.mvp * vec4(ro + rd * t, 1.0);
        gl_FragDepth = dz_cap(cd.z / max(cd.w, 1e-4), 0.999989);
        float sc = float(g_rm_steps) / 64.0;
        outColor = vec4(sc > 1.0 ? vec3(1.0, 0.0, 0.0) * min(sc - 1.0, 1.0) + vec3(0.0, 0.0, 0.2) : vec3(sc), 1.0);
        outMotion = vec2(0.0);
        outGBuffer0 = vec4(clamp(outColor.rgb, vec3(0.0), vec3(1.0)), 8.0 / 255.0);
        outGBuffer1 = vec4(0.5, 0.5, 0.7, 0.0);
        return;
    }
#endif
    // Resolve water vs terrain ordering for the rest of the shader.
    float t_water = -1.0;
    // (not behind an object standing in the stream: the plane lies beyond it - obj_stop says so - and
    //  the stream's search below must start at the object, not out there behind it)
    if (t_water_plane > 0.0 && !obj_stream && (t < 0.0 || t_water_plane < t)) {
        t_water = t_water_plane;
    }
    // The eye UNDER the stream's surface (diving in one of its pools): the ray leaves the water
    // where it crosses the surface from below - found back from where it ends (the ground, or
    // 60 m: rays to the sky too) if it is out of the water there. The water's shading then draws
    // the surface from underneath (Snell's window: cam_under, water_swell.x being the stream's
    // surface at the eye - water_fx.cpp water_surface_y).
    float wt_under_t = -1.0, wt_under_y = -1e9;
    if (scene.stream_info.x > 1.5 && wr_stream_surface(ro.xz) > ro.y) {
        float te = t > 0.0 ? t : 60.0;
        vec3  Pe = ro + rd * te;
        if (Pe.y > wr_stream_surface(Pe.xz)) {
            float ta = 0.0, tb = te;
            for (int i = 0; i < 14; ++i) {
                float tm = 0.5 * (ta + tb);
                vec3  Pm = ro + rd * tm;
                if (Pm.y > wr_stream_surface(Pm.xz)) tb = tm; else ta = tm;
            }
            vec3  Pc = ro + rd * tb;
            float Sc = wr_stream_surface(Pc.xz);
            if (abs(Pc.y - Sc) < 0.08) { wt_under_t = tb; wt_under_y = Sc; t_water = tb; }
        }
    }
    // THE SWASH OVER THE SAND (water_surf.glsl): on a sea beach the surf's sheet runs up over ground
    // that stands above the sea's level - the ray met that ground, but the sheet's surface lies over
    // it: back along the ray to where it crossed the sheet (bisection; the bed's height along the
    // ray taken from its slope here - the sheet is a few metres long and follows the ground).
    bool wt_swash_hit = false;
    float wt_swash_d = 1e4;
#if !defined(VIBE_LITE) && !defined(VIBE_BAKE) && !defined(VIBE_MARCH_ONLY)
    if (t_water < 0.0 && t > 0.0 && water_on && !water_only && su_on() && rd.y < -0.004) {
        vec3  Pg = ro + rd * t;
        float lv = SW_ON(8192) ? wl_at(Pg.xz) : scene.water_params.y;
        float W  = su_wind();
        float z0 = Pg.y - lv;
        // (2026-12-01: the sheet's height x the surf's weight - it was on above a weight of 0.5 and off below, a
        //  hard edge along the weight's contour; now it reaches less far up the sand as the weight fades)
        float swk = wt_sea_k(Pg.xz) * wt_surf_k(Pg.xz);
        if (z0 > -0.05 && z0 < 1.4 * su_h0(W) * swk + 0.05 && swk > 0.02) {      // (wt_surf_k: not on the river mouth's banks)
            float b0 = terrainM_lod(Pg.xz, t);
            vec2  g  = vec2(terrainM_lod(Pg.xz + vec2(1.0, 0.0), t) - b0, terrainM_lod(Pg.xz + vec2(0.0, 1.0), t) - b0);
            float be = length(g);
            SuPl  pl = su_place(Pg.xz);
            float tw_t = scene.water_params.w;
            SuAt  S  = su_at(z0, be, tw_t, pl, W);
            if (swk * S.eta > z0 + 0.004) {
                float ta = max(0.0, t - (swk * S.eta - z0 + 0.3) / -rd.y), tb = t;
                for (int i = 0; i < 9; ++i) {
                    float tm = 0.5 * (ta + tb);
                    vec3  Pm = ro + rd * tm;
                    float zm = z0 + dot(g, Pm.xz - Pg.xz);
                    if (Pm.y - lv > swk * su_at(zm, be, tw_t, pl, W).eta) ta = tm; else tb = tm;
                }
                t_water = tb;
                wt_swash_hit = true;
                wt_swash_d = -z0 / max(be, 0.004);
            }
        }
    }
#endif

    if (t < 0.0 && t_water < 0.0 && !obj_stream) {
        // Sky — let the existing compose-pass sky handle this pixel.
#else /* VIBE_WATER */
    // RASTERISED WATER PLANE: this shader is only ever bound by the
    // water-plane pipeline. The terrain mesh already wrote its depth
    // this frame, so occlusion (terrain in front of water) is a
    // pixel-exact HARDWARE depth test on real geometry. We must NOT
    // re-decide water-vs-land from the heightmap here: raymarchMesh()
    // disagrees with the rasterised+displaced terrain silhouette by a
    // few px, so discarding "land" punched a thin shore/far band that
    // neither water nor terrain filled → cleared sky bled through and
    // crawled as the camera moved. Always shade the water plane; the
    // depth test hides it wherever terrain is nearer. (Also drops the
    // expensive per-pixel terrain march from the water pass.)
    float t = -1.0;
    float t_water = t_water_plane;
    if (t_water <= 0.0) {
        // Ray never crosses the water plane (degenerate / looking away)
        // — nothing to shade. Plane geometry rarely produces these.
#endif /* VIBE_WATER */
        RM_NO_SURFACE;
    }

    // The sea's swell (terrain_rm_water.glsl wt_swell): the surface has real height. The ray is
    // followed from where it passes the crests' tops to where it is under the troughs: six
    // steps (closer together near the eye) find the first crossing - a near crest hides what is
    // behind it - and four of regula falsi the point. wt_sw_k: the swell's scale here (0 on
    // lakes, the river and at the shore: wt_sea_k, wt_swell_shore). The mesh terrain's water
    // plane (VIBE_WATER) is drawn flat: there the swell is in the normal only.
    float wt_sw_k = 0.0;
    vec2  wt_sw_g = vec2(0.0);
    // The stream (water_course.glsl): water ABOVE the sea, with its own surface height along its
    // course. Its channel is carved into the ground formula, so the march finds the bed; if that
    // bed lies under the stream's surface, the ray passed the water on the way: back along it to
    // where it crossed the surface (bisection), and the water is drawn there.
    float wt_stream_y = -1e9;
#ifndef VIBE_WATER
    // (Also where the ray met the river's plane first: the stream's last metres run down into the
    //  river above its level, over a bed that is already under it - there the stream's surface is
    //  the one met first; without this it ended in a cut over the river's flat water.)
    float t_wend = obj_stream ? t_obj_end : (t_water > 0.0 ? t_water : t);
    if (wt_under_y > -1e8) { t_water = wt_under_t; wt_stream_y = wt_under_y; }      // (the eye under the stream's surface: found above, before the sky's pixels were let go)
    else if (t_wend > 0.0 && scene.stream_info.x > 1.5) {
        vec3 Pb = ro + rd * t_wend;
        float Sb = wr_stream_surface(Pb.xz);
        // (the eye need not be above THIS point's surface - looking up at a fall from its foot,
        //  the face stands above the eye; the walk back below starts above the water, or no water)
        if (Sb > Pb.y + 0.002) {
            float ta = max(0.0, t_wend - (Sb - Pb.y + 2.0) / max(-rd.y, 0.04)), tb = t_wend;
            float ta0 = ta;
            vec3  Pa = ro + rd * ta;
            if (Pa.y > wr_stream_surface(Pa.xz)) {
                for (int i = 0; i < 10; ++i) {
                    float tm = 0.5 * (ta + tb);
                    vec3  Pm = ro + rd * tm;
                    if (Pm.y > wr_stream_surface(Pm.xz)) ta = tm; else tb = tm;
                }
                // (a crossing at the edge of the stream's water - where its surface stops - is no
                //  surface: the ray came in from the side under a bank. No water drawn there.)
                vec3  Pc = ro + rd * tb;
                float Sc = wr_stream_surface(Pc.xz);
                if (abs(Pc.y - Sc) < 0.08) { t_water = tb; wt_stream_y = Sc; }
                else {
                    // (2026-11-27, the owner's straight edge by the rapid: VIBE_DEBUG_STREAM_EDGE painted these
                    //  pixels magenta - the bed lies under the water, but the search ended on a JUMP in the
                    //  surface (where the segment holding a point changes, the reach's sinking margin differs
                    //  between them) and the water was dropped: a cut edge along the seam. Now the water is
                    //  drawn at the bed's own surface height Sb, where the ray crosses it: the edge is where
                    //  the ground rises out of that water.)
                    float tp = t_wend - (Sb - Pb.y) / max(-rd.y, 1e-3);
                    if (tp > ta0 && tp < t_wend) { t_water = tp; wt_stream_y = Sb; }
                }
            }
        }
    }
    if (obj_stream && t_water < 0.0) RM_NO_SURFACE;     // (no stream found in front of the object after all: it owns the pixel)
#endif
    // The open sea's surface also moves with the wind sea's FFT cascades (water_waves.glsl
    // ww_fft_height; CPU twin water_sim.cpp), and both fade toward the coast by the distance to it
    // (ww_shore_dist: from the depth and the bed's slope - two more taps of the ground, near a
    // coast only) as well as by the depth (a trough never reaches the bed).
    float wt_shore_d = 1e4;     // the distance to the coast (m), the open sea near a coast only
    float wt_fft_k = 0.0;
    bool  wt_sea_new = scene.water_fft.y > 1.5;     // (2026-12-01 the choppy sea seen right: refined hit, shading at the undisplaced place, slope variance; water_sim.cpp, VIBE_OLD_SEA=1: off)
    // (the surf near a sea beach, water_surf.glsl: the bed's height over the sea's level at the hit, its
    //  slope and the place's numbers - the search below takes the bed along the ray from its slope)
    bool  wt_su = false;
    float wt_su_z0 = 0.0, wt_su_b = 0.0, wt_su_W = 0.0, wt_su_k = 1.0;      // (wt_su_k: the sea's weight - the estuary fades the surf in, wt_sea_k)
    vec2  wt_su_g = vec2(0.0), wt_su_p0 = vec2(0.0);
    SuPl  wt_su_pl = SuPl(0.0, 0.0, 1.0, vec4(0.0), vec4(0.0), vec4(1.0));      // (su_place: 2026-12-08 a struct)
#ifndef VIBE_LITE
    if ((scene.water_wind.w > 1e-4 || scene.water_fft.y > 0.5) && t_water > 0.0 && wt_stream_y < -1e8) {      // (water pixels only; not the stream)
        float tw_t = scene.water_params.w;
        vec3  pw = ro + rd * t_water;
        float sk = wt_sea_k(pw.xz);
        if (sk > 0.0) {
            // (the bed here and two steps aside, in one loop: one copy of the ground's height in the code)
            const float e = 2.0;
            float bed0 = 0.0, bx = 0.0, bz = 0.0, dep = 0.0;
            RM_ONE_COPY for (int i = 0; i < 3; ++i) {
                vec2 q = pw.xz + (i == 1 ? vec2(e, 0.0) : i == 2 ? vec2(0.0, e) : vec2(0.0));
                float b = water_only ? meshHeight(q) : terrainM_lod(q, t_water);
                if (i == 0) { bed0 = b; dep = water_y - bed0; if (!(scene.water_flags.z > 0.5 && dep < 60.0)) break; }
                else if (i == 1) bx = b; else bz = b;
            }
            float dk = 1.0;
            if (scene.water_flags.z > 0.5 && dep < 60.0) {
                wt_shore_d = ww_shore_dist(max(dep, 0.0), vec2(bx - bed0, bz - bed0) / e);
                dk = smoothstep(0.0, 1.0, wt_shore_d / 150.0);      // (the swell and the wind sea die out over the last 150 m)
                // (2026-12-07: and by the depth - 25 .. 55 m down the swell no longer feels the coast. depth / slope is the coast's
                //  distance only on an even slope: where the bed bends (a beach's shelf meeting the deep, a steep coast) it jumped,
                //  and at the 60 m cut above dk went from a fraction to 1 at once - calm water with a HARD OUTLINE round a beach.
                //  Keep in step: water_grid.vert, water_fx.cpp water_swell_height)
                dk = max(dk, smoothstep(25.0, 55.0, dep));
            }
            if (su_on() && scene.water_flags.z > 0.5 && dep < 60.0) {
                wt_su_W = su_wind();
                if (wt_shore_d < su_reach(wt_su_W) + 12.0) {
                    wt_su = true; wt_su_k = sk * wt_surf_k(pw.xz); wt_su_z0 = bed0 - water_y; wt_su_g = vec2(bx - bed0, bz - bed0) / e;
                    wt_su_b = length(wt_su_g); wt_su_pl = su_place(pw.xz); wt_su_p0 = pw.xz;
                }
            }
            wt_sw_k = scene.water_wind.w * sk * min(dk, wt_swell_shore(dep, scene.water_wind.w));
            if (scene.water_fft.y > 0.5) wt_fft_k = sk * min(dk, smoothstep(0.0, 1.0, dep / (0.5 + 3.0 * scene.water_fft.z)));
        }
#ifndef VIBE_WATER
        // (the sea's height along the ray: the swell and the cascades - each cascade faded where a
        //  pixel is wider than its waves)
        //  + the foam's lift: where the cascades fold over the surface stands up to water_grid.y m
        //  higher - a whitecap is a body of foam, for the hit as for the colour)
        // (2026-12-01: the cascades' height at the DISPLACED place - water_waves.glsl ww_fft_height_at undoes the
        //  choppy sideways motion, so the hit meets the surface the grid draws; VIBE_OLD_SEA=1: at the place itself)
        #define WT_FFT_FOOT(tt) (max(tt, 1.0) * 0.0025 / max(abs(rd.y), 0.12))
        #define WT_FFT_H(tt) (wt_sea_new ? ww_fft_height_at(ro.xz + rd.xz * (tt), WT_FFT_FOOT(tt), wt_fft_k) : wt_fft_k * ww_fft_height(ro.xz + rd.xz * (tt), WT_FFT_FOOT(tt), vec4(1.0)))
        #define WT_SEA_H(tt) (wt_sw_k * wt_swell(ro.xz + rd.xz * (tt), tw_t).x + (wt_fft_k > 1e-4 ? WT_FFT_H(tt) + wt_fft_k * wt_foam_lift(ro.xz + rd.xz * (tt), WT_FFT_FOOT(tt)) : 0.0) + WT_SU_H(tt))
        // (+ the surf: its fronts' height near a beach, the bed along the ray from its slope at the hit)
        #define WT_SU_H(tt) (wt_su ? wt_su_k * su_at(wt_su_z0 + dot(wt_su_g, ro.xz + rd.xz * (tt) - wt_su_p0), wt_su_b, tw_t, wt_su_pl, wt_su_W).eta : 0.0)
        // THE SEA'S PROJECTED GRID (water_grid.cpp, water_grid.vert): the surface - swell, the
        // cascades with their horizontal displacement, the foam's lift - rasterised into a depth
        // picture of its own; the hit is read there instead of searched for along the ray.
        bool wt_grid_done = false;
        // (the swash's sheet over the sand was found above, along the ray: kept as it is)
        if (wt_swash_hit) { wt_grid_done = true; wt_su = false; wt_shore_d = wt_swash_d; }
        if (!wt_grid_done && scene.water_grid.x > 0.5 && (wt_sw_k > 1e-4 || wt_fft_k > 1e-4 || wt_su) && ro.y > water_y + scene.water_swell.x && rd.y < 0.05) {
            float tg = wg_hit(ro, rd);
            // (2026-12-01, the owner's "spiky patterns close by": the grid's 8 px triangles ARE the surface
            //  it draws - a surf front's steep face and the folds of the choppy cascades were cut into saw
            //  teeth along the cells. Near the camera the grid's hit is now only the start: three secant
            //  steps on the surface's own height along the ray (WT_SEA_H: swell, the cascades at the
            //  displaced place, the foam's lift, the surf) put the hit on the smooth surface; far out a
            //  cell is a pixel or less and the grid stays. VIBE_OLD_SEA=1: the grid's hit as it is.)
            if (tg > 0.0 && wt_sea_new && tg < 150.0) {
                float ta = tg, fa = ro.y + rd.y * ta - water_y - WT_SEA_H(ta);
                float tb = tg * (fa > 0.0 ? 1.03 : 0.97) + (fa > 0.0 ? 0.05 : -0.05);
                float fb = ro.y + rd.y * tb - water_y - WT_SEA_H(tb);
                for (int i = 0; i < 3; ++i) {
                    float dfd = fb - fa;
                    if (abs(dfd) < 1e-6) break;
                    float tn = clamp(tb - fb * (tb - ta) / dfd, tg * 0.8 - 0.3, tg * 1.25 + 0.3);
                    ta = tb; fa = fb;
                    tb = tn; fb = ro.y + rd.y * tb - water_y - WT_SEA_H(tb);
                }
                // (kept where it converged; where it did not - a surf bore's near-vertical face, a fold - the
                //  grid's triangles would cut it into teeth again: the bracketing search below takes the pixel)
                if (abs(fb) < 0.05 && tb > 0.0) tg = tb; else tg = -1.0;
            }
            if (tg > 0.0) {
                wt_grid_done = true;
                t_water = (t > 0.0 && tg > t) ? -1.0 : tg;      // (ground in front of the sea: the ground)
            }
        }
        if (!wt_grid_done && (wt_sw_k > 1e-4 || wt_fft_k > 1e-4 || wt_su) && ro.y > water_y + scene.water_swell.x && rd.y < -1e-4) {
            float hi = 0.70 * 32.5 * wt_sw_k + wt_fft_k * (scene.water_fft.z + scene.water_grid.y), lo = 0.44 * 32.5 * wt_sw_k + wt_fft_k * scene.water_fft.z;
            hi += wt_su ? 1.9 * su_h0(wt_su_W) + 0.2 : 0.0;
            float ta = max((water_y + hi - ro.y) / rd.y, 0.0);
            float tb = min((water_y - lo - ro.y) / rd.y, t_water * 3.0 + 300.0);
            float t0 = ta;
            float f0 = ro.y + rd.y * ta - water_y - WT_SEA_H(ta);
            float t1 = -1.0, f1 = 0.0;
            if (f0 >= 0.0) {
                for (int i = 1; i <= 6; ++i) {
                    float u = float(i) / 6.0;
                    float ti = mix(ta, tb, u * u);
                    float fi = ro.y + rd.y * ti - water_y - WT_SEA_H(ti);
                    if (fi < 0.0) { t1 = ti; f1 = fi; break; }
                    t0 = ti; f0 = fi;
                }
            }
            if (t1 > 0.0) {
                for (int i = 0; i < 4; ++i) {
                    float tm = t0 - f0 * (t1 - t0) / min(f1 - f0, -1e-6);
                    float fm = ro.y + rd.y * tm - water_y - WT_SEA_H(tm);
                    if (fm < 0.0) { t1 = tm; f1 = fm; } else { t0 = tm; f0 = fm; }
                }
                float th = t0 - f0 * (t1 - t0) / min(f1 - f0, -1e-6);
                // (a trough behind ground that stands in front: the ground shows)
                t_water = (t > 0.0 && th > t) ? -1.0 : th;
            }
        }
#endif /* ! VIBE_WATER */
        if (wt_sw_k > 1e-4 && t_water > 0.0) wt_sw_g = wt_sw_k * wt_swell((ro + rd * t_water).xz, tw_t).yz;
    }
#endif /* ! VIBE_LITE */
#ifdef VIBE_HIT
    // VIBE_DEBUG_STREAM_EDGE=1 (water_wet bit 2048): for a ground pixel near the stream, WHICH RULE
    // left it dry, into z (the ground pass paints it): 1 beyond the wet reach + 1.5 m, 2 the ground
    // stands above the surface inside the reach, 3 the same in the sinking 1.5 m past the reach,
    // 4 the surface stands over the ground but the walk back started under the water, 5 the
    // crossing was found at the water's edge (|y - surface| >= 8 cm). w = the holding segment.
    float wt_dbg_r = 0.0, wt_dbg_s = 0.0;
    if (SW_ON(2048) && t_water <= 0.0 && t > 0.0 && scene.stream_info.x > 1.5) {
        vec3 Pd = ro + rd * t;
        WcAt Ad = wc_stream_at(Pd.xz);
        if (Ad.on) {
            float over = Ad.dist - wc_wet_reach(Ad);
            wt_dbg_s = Ad.seg + 1.0;
            if (over >= 1.5) wt_dbg_r = 1.0;
            else {
                float Sd = wr_stream_surface(Pd.xz);      // (with its relief, as the search sees it)
                if (Sd <= Pd.y + 0.002) wt_dbg_r = over > 0.0 ? 3.0 : 2.0;
                else {
                    float ta = max(0.0, t - (Sd - Pd.y + 2.0) / max(-rd.y, 0.04));
                    vec3 Pa = ro + rd * ta;
                    wt_dbg_r = Pa.y > wr_stream_surface(Pa.xz) ? 5.0 : 4.0;
                }
            }
        }
    }
    // The hit pass's result (binding 64): the water's hit, or the ground's (y = 3).
    // (y 1 .. 1.4 the lake / river / sea: + 0.4 x the cascades' weight wt_fft_k, which the water pass needs to
    //  undo the choppy motion as the hit did - 2026-12-01; 2 the stream)
    if (t_water > 0.0) imageStore(u_water_hit, ivec2(gl_FragCoord.xy), vec4(t_water, wt_stream_y > -1e8 ? 2.0 : 1.0 + 0.4 * clamp(wt_fft_k, 0.0, 1.0), wt_stream_y > -1e8 ? wt_stream_y : wt_sw_k, wt_shore_d));
    else               imageStore(u_water_hit, ivec2(gl_FragCoord.xy), vec4(t, 3.0 + 0.5 * g_patch_steep, wt_dbg_r, wt_dbg_s));     // (y 3 .. 3.5: how far a face the patch mesh cannot follow - rm_patch_hit)
    return;
#endif
#endif /* ! VIBE_WATER_PASS && ! VIBE_GROUND */

#ifndef VIBE_HIT
#include "terrain_rm_main_water.glsl"   // main(), continued: the water surface: waves, refraction, reflection, foam, the bed seen through it
#endif /* ! VIBE_HIT */
#endif /* ! VIBE_BAKE */
#if defined(VIBE_WATER_PASS) || defined(VIBE_HIT)
    discard;     // (a record without water cannot happen: the water's shading above returns)
#else

// The ground's material and its lighting are two files, each in two parts that are included
// in this order (RM_PART): the material's normal and heights (ground, 1), its colour (light, 2) -
// those two are skipped for a pixel that reads the baked ground texture, and are all the
// bake build runs -, then the sun's term (ground, 3) and the lighting (light, 4).
#define RM_PART 1
#include "terrain_rm_main_ground.glsl"   // main(), continued: the ground's material: road and path, the close-up detail, wetness
#undef RM_PART
#define RM_PART 2
#include "terrain_rm_main_light.glsl"   // main(), continued: the material's colour
#undef RM_PART
#ifdef VIBE_BAKE
    {
        // (steep goes by the LANDSCAPE's slope under the texel - a picture from above has too few texels
        //  down a wall -, not by the material's own normal: a pebble's or a clod's steep side made single
        //  texels unusable and left speckles and whole banks to the per-pixel path)
        // (the slope of the surface the patch mesh draws, over a metre or two texels)
        float land_ny;
        {
            float le = max(pc.model[0].z * 2.0, 0.5);
            float lx = rm_patch_height(bake_xz + vec2(le, 0.0), pc.model[0].w, false) - rm_patch_height(bake_xz - vec2(le, 0.0), pc.model[0].w, false);
            float lz = rm_patch_height(bake_xz + vec2(0.0, le), pc.model[0].w, false) - rm_patch_height(bake_xz - vec2(0.0, le), pc.model[0].w, false);
            land_ny = 2.0 * le * inversesqrt(4.0 * le * le + lx * lx + lz * lz);
        }
        bool use = land_ny > 0.6 && !(water_on && pos.y < water_y + 0.05) && !(abs(pos.x) < 11.3 && abs(pos.z) < 11.3);
        // (VIBE_TEST_GROUND_VT=1, model[1].x: the far levels - texels of 0.96 m and more - tinted magenta)
        if (pc.model[1].x > 0.5 && pc.model[0].z > 0.9) mate = mix(mate, vec3(0.6, 0.0, 0.6), 0.6);
        outColor = vec4(sqrt(clamp(mate, vec3(0.0), vec3(1.0))), clamp(g_gnd_ssdm_h / kGndSsdmMax, 0.0, 1.0));
        outMotion = nor.xz * 0.5 + 0.5;
        // (ground under the water: 0.5 - not for the ground pass, but the bed seen through the water
        //  reads it, so the bed under the shallows is the same material as the bank beside it)
        bool use_bed = !use && land_ny > 0.6 && water_on && pos.y < water_y + 0.05 && !(abs(pos.x) < 11.3 && abs(pos.z) < 11.3);
        outGBuffer0 = vec4(hw_pave, sand_cov, hw_gloss, use ? 1.0 : (use_bed ? 0.5 : 0.0));
        outGBuffer1 = vec4(0.0);
    }
#else
#define RM_PART 3
#include "terrain_rm_main_ground.glsl"   // main(), continued: the sun on the surface
#undef RM_PART
#define RM_PART 4
#include "terrain_rm_main_light.glsl"   // main(), continued: direct light: the sun's shadows (terrain, objects, clutter), ambient occlusion, sky light
#undef RM_PART
#include "terrain_rm_main_gi.glsl"   // main(), continued: bounce light (path-traced GI), the lamps and other local lights, the final colour
#include "terrain_rm_main_fog.glsl"   // main(), continued: the ground fog (ray-marched) and the haze of distance
    // The castle floor brushes are 0.5 m thin slabs sitting ~5 cm above
    // plateau height. terrain_raymarch traces the FBM (which is mixed
    // to a flat plateau_height inside the plateau), and the marched hit
    // depth at a floor pixel is essentially equal to the floor brush's
    // rasterised depth — sub-pixel TAA jitter + float precision tips
    // the LESS_OR_EQUAL test one way or the other per frame, so the
    // raymarched ground colour bleeds through as "gray flicker on the
    // castle floor" when the camera moves. Discard inside the castle
    // footprint and let the cube floor brushes own those pixels. The
    // castle is centred at origin with half-extent cr = 11 m
    // (level.cpp); a small +0.05 margin matches the floor brush's
    // in_ext = cr*2 - 0.05 extent so the discard region exactly covers
    // the floor brush footprint.
    const float kCastleHalfExtent = 11.05;
    if (abs(pos.x) < kCastleHalfExtent && abs(pos.z) < kCastleHalfExtent) {
        discard;
    }

    // Write the hit-point depth so rasterised geometry that wrote
    // depth earlier in the same pass occludes the terrain correctly.
    // Cap below 0.9999 — the compose pass treats depth >= 0.99999 as
    // a sky pixel and paints `sample_sky(dir)`. For terrain hits past
    // ~800 m the projected depth crosses the threshold and compose
    // overwrites our colour with the skybox sampled below the horizon
    // (which is black for typical HDRIs). Result: distant raymarch
    // terrain renders as pure black. Capping keeps compose's sky-
    // detection from misfiring on far terrain hits.
#ifdef VIBE_WATER
    // Terrain branch is DEAD in water.frag (water_only is forced true →
    // discarded long before here). `clip` is still needed by the motion
    // block below, but we deliberately write NO gl_FragDepth anywhere in
    // this shader so it is not depth-replacing — the rasterised water
    // plane's hardware depth is used as-is (pixel-exact shoreline).
#endif /* VIBE_WATER */
    vec4 clip = pc.mvp * vec4(pos, 1.0);
#ifndef VIBE_WATER
    gl_FragDepth = dz_cap(clip.z / max(clip.w, 1e-4), 0.999989);
#endif /* ! VIBE_WATER */

    // Distance fog — final atmospheric mix, after all the other
    // shading, GI, water, volumetric fog and grass-shadow work.
    {
        float fa = distanceFogAmount(pos, scene.camera_pos.xyz);
        col = mix(col, scene.distance_fog_color.rgb, fa);
    }
#if !defined(VIBE_WATER)
    // (VIBE_RM_SKIP views of the material, unlit - to compare the baked ground texture with the per-pixel
    //  path, VIBE_TERRAIN_BAKE=0. Every bit is taken: 256 + 262144 = 262400 the albedo (x 2), + 8192 =
    //  270592 the normal, + 4096 = 266496 asphalt share, sand cover, gloss)
    if (RMDBG(256) && RMDBG(262144))
        col = RMDBG(4096) ? g_dbg_mat : RMDBG(8192) ? g_dbg_nor * 0.5 + 0.5 : g_dbg_mate * 2.0;
#endif
    outColor = vec4(col, 1.0);
#ifndef VIBE_WATER
    outGBuffer0 = vec4(clamp(col, vec3(0.0), vec3(1.0)), 8.0 / 255.0);
    // (.b: 0.7 = the full-resolution ground, plus how far the material stands out of it - the
    //  screen-space displacement reads it there: shaders/ssdm_ground.frag)
    outGBuffer1 = vec4(0.5, 0.5, 0.7 + 0.3 * clamp(g_gnd_ssdm_h / kGndSsdmMax, 0.0, 1.0), 0.0);
#else /* VIBE_WATER */
    // G-buffer pass-through. Water is already fully shaded; material_id 7
    // tells the deferred lighting pass to use albedo unmodified.
    outGBuffer0 = vec4(clamp(col, vec3(0.0), vec3(1.0)), 7.0 / 255.0);
    outGBuffer1 = vec4(0.5, 0.5, 0.2, 0.0);   // placeholder normal+rough
#endif /* VIBE_WATER */
    // Screen-space motion vector for TAA. World position is stationary
    // — only the camera moves — so prev_uv comes from prev_view_proj
    // applied to the same world hit point. Without this, TAA cannot
    // reproject and per-frame PCSS / fog jitter shows up as moving
    // square dither artefacts.
    {
        // clip-space derivation (resolution-independent) — see the
        // matching block in the water branch above.
        vec4 prev_clip = pc.prev_mvp * vec4(pos, 1.0);
        if (clip.w > 0.0 && prev_clip.w > 0.0) {
            vec2 cur_uv  = clip.xy      / clip.w      * 0.5 + 0.5;
            vec2 prev_uv = prev_clip.xy / prev_clip.w * 0.5 + 0.5;
            outMotion = (cur_uv - prev_uv) - scene.restir_params.zw;
        } else {
            outMotion = vec2(0.0);
        }
    }
#endif /* ! VIBE_BAKE */
#endif /* ! VIBE_WATER_PASS && ! VIBE_HIT */
}
