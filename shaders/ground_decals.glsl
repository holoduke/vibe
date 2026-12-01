// ground_decals.glsl - deferred box decals, after the reference game's (its deferred decal
// shader, read from the compiled code): a box in the world, projected onto what the G-buffer
// holds inside it - colour, normal, roughness - with HEIGHT-AWARE blending,
// `alpha *= 1 - saturate(30 h^2 (1 - ratio))`: what stands out of the surface (the stones of
// a wall, the clods and pebbles of the ground) pokes through the mud, the moss, the litter;
// `ratio` 1 covers everything. Included by deferred_lighting.frag (its set: binding 30, the
// ground effects' block - vk_engine/ground_fx.cpp fills the list, culls it and bins it into
// 32-pixel tiles, a bit per decal, so a pixel tests only the decals that reach its tile).
//
// THE OLD ROUTE (2026-12-01): the GPU decal store (vk_engine/gpu_decals.cpp, gpu_decal_apply.comp)
// now takes these decals and writes them into the G-buffer before the lighting; ground_fx.cpp then
// sends none here (gfx.dec.w = 0). This route is what VIBE_NO_GPU_DECALS=1 runs.
//
// The looks are in decal_looks.glsl (shared with the GPU route). +16 on the kind: the decal
// ignores which way the surface faces (a box laid round a bridge's end, whose faces are not known).
//
// The height h of the surface: the raymarched ground writes how far its material stands out
// into G-buffer 1 blue (0.7 + 0.3 h); for a mesh it is taken from the colour's brightness.
// The ground's pixels are lit already (material 8): there the decal tints the lit colour.
#ifndef GROUND_DECALS_GLSL
#define GROUND_DECALS_GLSL
#define GFX_BINDING 30
#include "ground_fx.glsl"
#include "decal_looks.glsl"

// Applies every decal that reaches this pixel. wp: world position; N, albedo, rough: the
// G-buffer's, changed in place; h: the surface's height 0..1. Returns how much was covered.
float gfx_decals_apply(vec3 wp, ivec2 pix, inout vec3 albedo, inout vec3 N, inout float rough, float h) {
    if (gfx.dec.w < 0.5) return 0.0;
    int tx = pix.x / kGfxTile, ty = pix.y / kGfxTile;
    int ntx = int(gfx.dec.y), nty = int(gfx.dec.z);
    if (tx >= ntx || ty >= nty) return 0.0;
    int base = (ty * ntx + tx) * 8;
    float covered = 0.0;
    for (int w = 0; w < 8; ++w) {
        uint bits = gfx.tiles[base + w];
        while (bits != 0u) {
            int b = findLSB(bits);
            bits &= bits - 1u;
            GfxDecal d = gfx.decals[w * 32 + b];
            vec3 r = wp - d.c.xyz;
            vec3 l = vec3(dot(r, d.ax.xyz) / dot(d.ax.xyz, d.ax.xyz), dot(r, d.ay.xyz) / dot(d.ay.xyz, d.ay.xyz), dot(r, d.az.xyz) / dot(d.az.xyz, d.az.xyz));
            if (any(greaterThan(abs(l), vec3(1.0)))) continue;
            int kind = int(d.c.w + 0.5);
            bool omni = kind >= 16;
            kind = kind & 15;
            GdLook o = gd_look(kind, omni, l, r, normalize(d.ax.xyz), normalize(d.ay.xyz), normalize(d.az.xyz),
                               d.ax.w, d.ay.w, d.az.w, albedo, N, rough, h);
            if (o.a <= 0.002) continue;
            albedo = mix(albedo, o.col, o.a);
            rough  = mix(rough, o.rgh, o.a);
            N      = normalize(mix(N, o.nn, o.a));
            covered = max(covered, o.a);
        }
    }
    return covered;
}
#endif
