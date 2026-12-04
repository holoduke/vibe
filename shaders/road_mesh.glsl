// road_mesh.glsl - ASPHALT ON A MESH (cube.frag; material 16; 2026-12-04, the owner: "at some exits ... there are
// still a few artifacts in the join. It must fit perfectly").
// A road is drawn by the ground (terrain_raymarch.frag: the highways, the lanes, a junction's mouth) or by a mesh
// (an apron, an access road, a car park's slab, a forecourt, a bridge's deck, a ramp). Until now a mesh's asphalt
// was "a texture laid by the mesh's own uv under a tint, lit as any mesh": at every line where the two met the
// pattern stopped, the grey differed and the ground's road mirrored the sky toward the horizon while the mesh did
// not. THE RULE: asphalt is ONE material whoever draws it. A mesh's up-facing asphalt (texture slots 32 and 38)
//   - takes its colour, grain, gloss from the SAME functions as the ground (road_field.glsl rm_hw_asphalt, the
//     scan laid in WORLD space through road_at.glsl's anti-tiling: the pattern runs on across the seam),
//   - at the place on the road the highway's field gives it (its distance from the centre line, its metres
//     along): beside a road it is that road's edge, with the same dust; the tint and uv of the mesh are not used,
//   - never the road's paint: a mesh's markings are its own,
//   - and is lit as the ground's road: cube.frag writes material 16 with the gloss in the roughness channel,
//     deferred_lighting.frag adds road_sheen (road_sheen.glsl) in place of the plain highlight.
// Far from any road (a car park 60 m off, a bridge's deck: the field says "far" there) the place is taken from
// the world's coordinates instead - the same paving, unworn, without a seam where the nearest road changes.
// `VIBE_NO_ROAD_MESH=1` (water_wet.cpp, SW_ON(524288)) draws a mesh's asphalt as before, to compare.
#ifndef ROAD_MESH_GLSL
#define ROAD_MESH_GLSL
#include "road_field.glsl"
#include "road_at.glsl"

// The roughness written to the G-buffer for a gloss (other passes read the channel as a plain roughness),
// and back (deferred_lighting.frag).
float road_gloss_to_rough(float g) { return clamp(0.70 - 0.45 * g, 0.05, 1.0); }
float road_rough_to_gloss(float r) { return clamp((0.70 - r) / 0.45, 0.0, 1.0); }

// pos: the surface point; ng: the mesh's own normal there (up-facing). Out: n the normal with the scan's
// relief, gloss as rm_hw_asphalt's. Returns the albedo.
vec3 road_mesh_surface(vec3 pos, vec3 ng, out vec3 n, out float gloss) {
    vec2  wp = pos.xz;
    float t  = distance(pos, scene.camera_pos.xyz);
    // (the scan: as terrain_rm_main_ground.glsl lays it for a highway)
    // (the mip from what a pixel really covers of the surface - the ground's formula, t * 2 / the picture's
    //  height, is for its per-pixel path and a mip and a half blunter than its baked texture, which is what one
    //  sees of the ground close by: beside it a mesh's asphalt was a smooth sheet without grain)
    vec2  fdx = dFdx(wp), fdy = dFdy(wp);
    float fp  = min(sqrt(length(fdx) * length(fdy)), t * 2.0 / max(scene.viewport.y, 1.0));
    float lod = max(log2(max(fp / TILE_CELL(2.6) * float(textureSize(u_albedo[32], 0).x), 1.0)) - 0.5, 0.0);
    RmAt  A   = rm_at(wp / TILE_CELL(2.6), lod);
    vec4  na  = rm_at_normal(32, A, lod);
    vec3  tex = rm_at_albedo(32, A, lod) * 0.50;
    // (where on which road: the field's, and a junction's own - as the ground asks)
    float near_w = 0.0, d = 64.0, s = 0.0, wk = 1.0;
    if (rm_hw_in(wp)) {
        d = rm_hw_dh(wp).x;
        near_w = 1.0 - smoothstep(14.0, 24.0, abs(d));
        near_w *= 1.0 - rm_jn_open(wp);      // (a slab a road runs up to: open paving, not that road's edge - road_field.glsl kind 7)
        if (near_w > 0.0) {
            vec2 mk;
            s = rm_hw_s(wp); wk = rm_hw_width(wp);
            rm_hw_jn_surface(wp, t, d, s, wk, mk);
        }
    }
    float gl = 0.0, lvl = 1.0, gl2 = 0.0;
    vec3  a = vec3(0.0);
    if (near_w > 0.0) a = rm_hw_asphalt(wp, d, s, t, tex, na.a, wk, vec2(-1.0, 0.0), gl, lvl) * near_w;
    // (open paving: beyond a road's edge - 9 in its measure, a place no wheel track, patch or crack is laid -,
    //  the metres along and across from the world's own axes)
    if (near_w < 1.0) a += rm_hw_asphalt(wp, 9.0 + 0.02 * wp.y, wp.x, t, tex, na.a, 1.0, vec2(-1.0, 0.0), gl2, lvl) * (1.0 - near_w);
    gloss = mix(gl2, gl, near_w);
    vec3 rn = na.xyz * 2.0 - 1.0;
    n = normalize(ng + vec3(rn.x, 0.0, -rn.y));
    return a;
}
#endif
