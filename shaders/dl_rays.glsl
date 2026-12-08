// The rays of the lighting: the leaf cards' cut-out, "is anything that way" and "what is that way, how far",
// the hash and the sample disc they are aimed with. One text for the deferred lighting pass
// (deferred_lighting.frag) and the visibility pass before it (light_vis.comp, 2026-12-05), so that a
// ray traced in either is the same ray.
// Before the include: `scene` (scene_ubo.glsl), `topLevelAS`, and LEAF_ATLAS (the foliage atlas' sampler).
#ifndef DL_RAYS_GLSL
#define DL_RAYS_GLSL

// 32-tap Vogel disk — same one cube.frag uses for PCSS sample placement.
const vec2 kVogel[32] = vec2[32](
    vec2( 0.176,  0.000), vec2(-0.272,  0.198),
    vec2( 0.034, -0.401), vec2( 0.353,  0.353),
    vec2(-0.604, -0.044), vec2( 0.486, -0.420),
    vec2( 0.084,  0.689), vec2(-0.621,  0.395),
    vec2( 0.787,  0.057), vec2(-0.605, -0.567),
    vec2( 0.094, -0.866), vec2( 0.633,  0.659),
    vec2(-0.949,  0.179), vec2( 0.787, -0.591),
    vec2(-0.144,  0.991), vec2(-0.663,  0.769),
    vec2( 0.988, -0.151), vec2(-0.849, -0.601),
    vec2( 0.176, -1.022), vec2( 0.776,  0.785),
    vec2(-1.097,  0.156), vec2( 0.853, -0.766),
    vec2(-0.197,  1.121), vec2(-0.747,  0.913),
    vec2( 1.158, -0.197), vec2(-0.969, -0.769),
    vec2( 0.221, -1.213), vec2( 0.926,  0.917),
    vec2(-1.249,  0.197), vec2( 0.997, -0.918),
    vec2(-0.243,  1.297), vec2(-0.901,  1.046)
);

// PCG3D hash (Jarzynski & Olano 2020). The previous IGN-of-shifted-pixel
// "rand" made every sample at a pixel a near-copy of its neighbours' (seed
// offsets only shifted the IGN lattice), so shadow / AO jitter was strongly
// correlated and printed a fixed diagonal hatch into soft shadows.
uvec3 pcg3d(uvec3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return v;
}
float rand(uvec3 seed) {
    return float(pcg3d(seed).x) * (1.0 / 4294967296.0);
}

// Leaf-card cut-out for shadow rays. The vegetation BLAS keeps its leaf
// cards in a non-opaque geometry (two triangles per card, corners in a
// fixed order), so the card uv follows from the triangle's parity and the
// barycentrics; the instance's SBT offset carries the atlas cell + 1.
// (the atlas texel the candidate hit lies on: rgb = the leaf's colour, a = coverage; a solid
//  card without an atlas cell reads as fully covered and black)
vec4 leaf_card_sample(rayQueryEXT rq) {
    uint cell1 = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(rq, false);
    if (cell1 == 0u) return vec4(0.0, 0.0, 0.0, 1.0);
    vec2 b = rayQueryGetIntersectionBarycentricsEXT(rq, false);
    vec2 uv = ((rayQueryGetIntersectionPrimitiveIndexEXT(rq, false) & 1) == 0) ? vec2(b.x + b.y, b.y)
                                                                              : vec2(b.x, b.x + b.y);
    float cell = float(cell1 - 1u);
    vec2 auv = vec2((floor(cell * 0.25) + mod(cell, 2.0) * 0.5 + clamp(uv.x, 0.006, 0.994) * 0.5) * 0.5,
                    (mod(cell, 4.0) >= 2.0 ? 0.5 : 0.0) + (1.0 - clamp(uv.y, 0.006, 0.994)) * 0.5);
    vec4 s = textureLod(LEAF_ATLAS, auv, 1.5);
    if (cell1 >= 100u) s.rgb = vec3(0.0);     // (bare in winter: no tint)
    return s;
}
bool leaf_card_hit(rayQueryEXT rq) {
    return leaf_card_sample(rq).a > 0.33;
}
// Leaf-coloured sun shadows (scene.lp_flags bit 4; the reference game writes the leaf's colour
// into a shadow colour map). While g_rq_leaf_tint is set, a ray that meets a leaf is not stopped:
// the leaf lets a part of the light by, in its own hue - 25 % at the leaf's brightest channel -
// and g_rq_T keeps the product of what all the leaves on the way let through. Below 3 % the
// ray counts as blocked. Solid geometry stops it as always.
bool g_rq_leaf_tint = false;
// Distance to what blocks the sun (the blocker search of the sun shadow; 1e9 = none found).
// A near blocker over a leaf is its own crown / a canopy (less sky too); a far one is a hill or
// a building - open-sky shade, the leaf / grass keeps the sky light the ground beside it gets.
float g_sun_blocker_t = 1e9;
vec3 g_rq_T = vec3(1.0);
bool leaf_tint_candidate(rayQueryEXT rq) {      // true: confirm (the ray is blocked)
    vec4 s = leaf_card_sample(rq);
    if (s.a <= 0.33) return false;
    float m = max(max(s.r, s.g), s.b);
    if (m < 1e-3) return true;
    g_rq_T *= s.rgb * (0.25 / m);
    // (0.07: blocked at the SECOND leaf - at most 6 % of the light, 5 % of its luminance, passes two leaves; it was 0.03,
    //  the third leaf, and the ray went on through the crown for it: ground pass -0.2 ms in the densest wood,
    //  the picture's mean the same to 0.1 of 255. 2026-12-06 forest2. Same rule in terrain_raymarch.frag / dl_rays.glsl.)
    return max(max(g_rq_T.r, g_rq_T.g), g_rq_T.b) < 0.07;
}
// Leaf cards as solid cards for the rays traced while this is set (settings: 'foliage rays').
// A ray through a tree crown otherwise stops at EVERY card on its way to ask the leaf
// texture whether it hit a leaf or a gap - in a forest that is most of the cost of the
// lighting, and on a Radeon nearly all of it. Rays that only need "is there foliage that
// way, and about how far" (bounce light, ambient occlusion, the search for a shadow's
// blocker, shadows far from the camera) take the first card as the answer. The sun's
// shadow close by keeps the exact leaf shapes.
bool g_rq_leaf_solid = false;
// Foliage ray mode (rt_flags.x bits 2-3): 0 exact everywhere, 1 as described above,
// 2 solid cards for every ray. Not in winter: bare trees keep their cards in the BLAS and
// only the per-leaf test knows they are gone.
int rq_leaf_mode() { return scene.season.w > 0.02 ? 0 : ((scene.rt_flags.x >> 2) & 3); }
// Set for a solid receiver (not terrain, not foliage): a ray that leaves it and at once meets
// a surface FROM BEHIND started inside the receiver's own traced shape - walls with relief are
// drawn with their depth pushed into the stone (cube.frag), up to some 20 cm behind the traced
// face, by an amount that follows the texture and changes with the view. Such a ray is
// carried on from that face. Without this the face counted as an occluder: ambient occlusion
// and shadow in the pattern of the texture, flickering with every step of the camera.
bool g_rq_from_solid = false;
bool g_rq_body = false;        // (the last hit was a person's traced copy - rt.cpp tags it with record offset 1)
// THE SUN ON A PERSON (2026-12-08, "the hand's shadow on the body is speckled"): set by dl_sun_trace for a person's own
// pixels. A body's copy then counts by its FACE, not by its distance: met from behind, the ray started inside the coarse
// copy (where it stands out of the drawn skin or cloth) and is carried on from that face; met from the front it is a
// limb in the way - a hand, an arm - however close. The rays find the NEAREST hit for that (a first-found hit could be
// the far side of the hand). Before, every body hit within 15 cm of the start was looked through: a hand or arm a few cm
// off the belly cast nothing, or - at about 15 cm, ray by ray - a dither of hit and miss.
bool g_rq_body_faces = false;
bool any_hit_once(vec3 origin, vec3 dir, float t_max, uint mask, out float t_hit, out bool from_behind) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, topLevelAS,
                          (g_rq_body_faces ? 0u : gl_RayFlagsTerminateOnFirstHitEXT) | (g_rq_leaf_solid ? gl_RayFlagsOpaqueEXT : 0u),
                          mask, origin, 0.001, dir, t_max);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
            (g_rq_leaf_tint ? leaf_tint_candidate(rq) : leaf_card_hit(rq))) rayQueryConfirmIntersectionEXT(rq);
    }
    t_hit = 0.0; from_behind = false; g_rq_body = false;
    if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionTriangleEXT) return false;
    t_hit = rayQueryGetIntersectionTEXT(rq, true);
    from_behind = !rayQueryGetIntersectionFrontFaceEXT(rq, true);
    g_rq_body = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(rq, true) == 1u;
    return true;
}
bool any_hit_m(vec3 origin, vec3 dir, float t_max, uint mask) {
    float t; bool behind;
    if (g_rq_body_faces) {      // (a person's pixel, the sun: see g_rq_body_faces)
        vec3 T0 = g_rq_T;
        for (int k = 0; k < 3; ++k) {      // (a shoulder's copy inside the chest's: up to three faces from behind)
            if (!any_hit_once(origin, dir, t_max, mask, t, behind)) return false;
            if (!(behind && t < 0.30 && (g_rq_body || g_rq_from_solid))) return true;
            origin += dir * (t + 0.004); t_max = max(t_max - t - 0.004, 0.01);
            g_rq_T = T0;                   // (the leaves are counted again by the ray carried on)
        }
        return any_hit_once(origin, dir, t_max, mask, t, behind);
    }
    if (!any_hit_once(origin, dir, t_max, mask, t, behind)) return false;
    // (2026-11-29, the owner: "black patches sometimes" on people. A person is traced as its coarsest level
    //  (body_rt.cpp) while drawn finer, with clothes: where the coarse copy stands out of the drawn skin a
    //  ray leaving the skin met it at once, front or back - dark blotches that moved with the pose. A body's
    //  copy met within 15 cm of the ray's start is looked through; further off it still casts.)
    if (g_rq_body && t < 0.15)
        return any_hit_once(origin + dir * (t + 0.004), dir, max(t_max - t - 0.004, 0.01), mask, t, behind) && !(g_rq_body && t < 0.15);
    if (!(g_rq_from_solid && behind && t < 0.30)) return true;
    // (carried on from the receiver's own face)
    return any_hit_once(origin + dir * (t + 0.004), dir, max(t_max - t - 0.004, 0.01), mask, t, behind);
}

bool any_hit(vec3 origin, vec3 dir, float t_max) {
    return any_hit_m(origin, dir, t_max, 0x01u);
}

// What the last closest hit was (closest_hit_once): its instance slot, primitive and - with
// position fetch - the world normal of the triangle, turned toward the ray's origin.
int  g_rq_inst = -1, g_rq_prim = 0;
vec3 g_rq_ng = vec3(0.0);
bool g_rq_ng_ok = false;

// Closest-hit with t-value — used by the PCSS blocker search.
bool closest_hit_once(vec3 origin, vec3 dir, float t_max, uint mask, out float out_t, out bool from_behind) {
    from_behind = false;
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, topLevelAS, g_rq_leaf_solid ? gl_RayFlagsOpaqueEXT : gl_RayFlagsNoneEXT,
                          mask, origin, 0.001, dir, t_max);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
            leaf_card_hit(rq)) rayQueryConfirmIntersectionEXT(rq);
    }
    g_rq_inst = -1; g_rq_ng_ok = false;
    if (rayQueryGetIntersectionTypeEXT(rq, true) ==
        gl_RayQueryCommittedIntersectionTriangleEXT) {
        out_t = rayQueryGetIntersectionTEXT(rq, true);
        from_behind = !rayQueryGetIntersectionFrontFaceEXT(rq, true);
        g_rq_inst = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
        g_rq_prim = rayQueryGetIntersectionPrimitiveIndexEXT(rq, true);
        g_rq_body = rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(rq, true) == 1u;
#ifdef VIBE_LP_POSFETCH
        if ((scene.lp_flags.x & 8) != 0) {
            vec3 v[3];
            rayQueryGetIntersectionTriangleVertexPositionsEXT(rq, true, v);
            mat4x3 o2w = rayQueryGetIntersectionObjectToWorldEXT(rq, true);
            vec3 w0 = o2w * vec4(v[0], 1.0), w1 = o2w * vec4(v[1], 1.0), w2 = o2w * vec4(v[2], 1.0);
            vec3 n = cross(w1 - w0, w2 - w0);
            float nl = dot(n, n);
            if (nl > 1e-20) {
                n *= inversesqrt(nl);
                g_rq_ng = dot(n, dir) > 0.0 ? -n : n;
                g_rq_ng_ok = true;
            }
        }
#endif
        return true;
    }
    return false;
}
bool closest_hit_m(vec3 origin, vec3 dir, float t_max, uint mask, out float out_t) {
    bool behind;
    g_rq_body = false;
    if (!closest_hit_once(origin, dir, t_max, mask, out_t, behind)) return false;
    if (g_rq_body_faces) {      // (a person's pixel, the sun: a body's copy counts by its face - g_rq_body_faces)
        float tb = 0.0;
        for (int k = 0; k < 3 && behind && out_t < 0.30 && (g_rq_body || g_rq_from_solid); ++k) {
            tb += out_t + 0.004;
            if (!closest_hit_once(origin + dir * tb, dir, max(t_max - tb, 0.01), mask, out_t, behind)) return false;
        }
        out_t += tb;
        return true;
    }
    if (g_rq_body && out_t < 0.15) {      // (a person's coarse traced copy at the ray's start: looked through - any_hit_m)
        float tb = out_t + 0.004, tn;
        if (!closest_hit_once(origin + dir * tb, dir, max(t_max - tb, 0.01), mask, tn, behind) || (g_rq_body && tn < 0.15)) return false;
        out_t = tb + tn;
        return true;
    }
    if (!(g_rq_from_solid && behind && out_t < 0.30)) return true;
    // (started inside the receiver's own traced shape - see g_rq_from_solid: carried on from its face)
    float t0 = out_t + 0.004, t1;
    if (!closest_hit_once(origin + dir * t0, dir, max(t_max - t0, 0.01), mask, t1, behind)) return false;
    out_t = t0 + t1;
    return true;
}

#endif
