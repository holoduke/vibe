// ground_sun_cache.glsl - part of terrain_raymarch.frag: the ground's cached sun visibility.
//
// Beyond the soft-shadow band round the camera the terrain pass traced one hard shadow ray per
// pixel toward the sun, every frame, for the shadows of trees, rocks and buildings on far ground
// (rm_rt_sun_shadow, "far field"). Those objects stand still and the sun turns slowly, so the
// answer is kept instead (vk_engine/ground_sun.cpp): one ray per texel of the far levels of the
// ground's pictures (terrain_rm_bake.glsl: the same windows round the camera, a texel's place its
// world index modulo kBakeSize), against the still objects only (TLAS mask 0x40, rt.cpp), made
// again when the sun has turned a little, the camera has gone far or a while has passed. What
// moves (cars, people, props) is not in it: on far ground its shadow comes from the contact
// shadow (contact_shadow.glsl, out to 400 m) - as the reference game keeps static shadow
// cascades cached and draws the moving casters per frame.
//
// One R8 layer per level from kGscL0 up: 0 = not made here (outside the ring of distances it was
// made for, or not yet made - the pass then traces its ray as before), else 1/255 (shadowed) .. 1
// (lit). Read with one gather per pixel; a texel of 0 among the four means "trace".
#ifndef VIBE_GROUND_SUN_CACHE_GLSL
#define VIBE_GROUND_SUN_CACHE_GLSL

const int kGscL0 = 4;           // (vk_engine/state/ground_sun.h kL0 - keep them the same)

#ifdef VIBE_SUN_CACHE
// The making build (main(), VIBE_BAKE + VIBE_SUN_CACHE): any hit against the still objects.
bool gsc_any_hit(vec3 o, vec3 d, float t_max) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, topLevelAS,
                          gl_RayFlagsTerminateOnFirstHitEXT | (g_rq_leaf_solid ? gl_RayFlagsOpaqueEXT : 0u),
                          0x40u, o, 0.001, d, t_max);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
            leaf_card_hit(rq)) rayQueryConfirmIntersectionEXT(rq);
    }
    return rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionTriangleEXT;
}
#endif

#if !defined(VIBE_WATER) && !defined(VIBE_BAKE) && !defined(VIBE_MARCH_ONLY) && !defined(VIBE_LITE)
#define VIBE_GSC_READ 1
layout(set = 0, binding = 67) uniform sampler2DArray u_ground_sun;
// Set by the ground's material (terrain_rm_main_ground.glsl): this pixel's material came from the
// baked pictures - so it is not a steep face, not under the water, not the castle's floor.
bool g_rm_sun_cache_ok = false;
// The still objects' sun visibility at `pos`, `t` from the eye (0 shadowed .. 1 lit), or -1: not
// there - the caller traces its ray.
float gsc_read(vec3 pos, float t) {
    if (!g_rm_sun_cache_ok || g_bake_t0 <= 0.0) return -1.0;
    float lf = log2(max(t / g_bake_t0, 1.0));
    float l  = clamp(floor(lf + 0.5), float(kGscL0), float(kBakeLevels - 1));
    float span = float(kBakeSize) * kBakeTexel0 * exp2(l);
    // (inside the level's window: it is +- half a picture round the camera, snapped by 16 texels)
    if (max(abs(pos.x - scene.camera_pos.x), abs(pos.z - scene.camera_pos.z)) > 0.47 * span) return -1.0;
    vec2 uv = pos.xz / span;
    vec4 g = textureGather(u_ground_sun, vec3(uv, l - float(kGscL0)), 0);
    if (min(min(g.x, g.y), min(g.z, g.w)) < 0.5 / 255.0) return -1.0;
    vec2 f = fract(uv * float(kBakeSize) - 0.5);
    float v = mix(mix(g.w, g.z, f.x), mix(g.x, g.y, f.x), f.y);     // (gather: x = (0,1), y = (1,1), z = (1,0), w = (0,0))
    return clamp((v * 255.0 - 1.0) / 254.0, 0.0, 1.0);
}
#endif

#endif
