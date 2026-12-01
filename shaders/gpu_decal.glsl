// gpu_decal.glsl - the GPU decal store's layout and push constants (vk_engine/gpu_decals.cpp,
// state/gpu_decals.h GpuDecalRec / GpuDecalCtl - keep the layouts the same). Used by
// gpu_decal_cull.comp, gpu_decal_bin.comp, gpu_decal_apply.comp, gpu_decal_write.vert/.frag.
#ifndef GPU_DECAL_GLSL
#define GPU_DECAL_GLSL

// (the draw stages only read: GD_READONLY before the include - no stores from a vertex shader)
#ifdef GD_READONLY
#define GD_RW readonly
#else
#define GD_RW
#endif

// One decal, 80 bytes. A box: centre c, three half axes (world metres): ax and az lie in the
// surface, ay is the projection axis (out of the surface).
//   c.w  birth time (s, the store's clock; in the future = not shown yet)
//   ax.w life (s; 0 = for ever)        ay.w fade-in (s)        az.w fade-out (s, the end of its life)
//   p.x  look (bits 0-7, decal_looks.glsl) | channel flags << 8 (kGdc*)
//   p.y  seed (float bits)   p.z tint RGBA8 (a = 0: none)   p.w packHalf2x16(strength, height ratio)
struct GpuDecal { vec4 c; vec4 ax; vec4 ay; vec4 az; uvec4 p; };

const uint kGdcAlbedo = 1u, kGdcNormal = 2u, kGdcRough = 4u, kGdcWet = 8u,
           kGdcOmni = 16u,          // takes any face (else only faces turned to +ay)
           kGdcVehicles = 32u,      // also on metal (the cars' bodies); else not
           kGdcPeople = 64u;        // also on skin and hair; else not

const uint kGdMaxVis   = 1024u;     // visible decals a frame (32 words of bits a tile)
const uint kGdTile     = 16u;       // pixels a tile side
const uint kGdMaxTiles = 8192u;     // tiles a frame that can take decals (the result buffer's room)

layout(std430, set = 0, binding = 0) readonly buffer GdStore { GpuDecal decals[]; } gd_store;

// The control block: counters, indirect commands, the lists.
layout(std430, set = 0, binding = 1) GD_RW buffer GdCtl {
    uint  vis_count;            // decals that passed the cull (may exceed kGdMaxVis)
    uint  tile_count;           // tiles that got a decal (may exceed kGdMaxTiles)
    uint  tested, pad0;
    uvec4 bin_args;             // VkDispatchIndirectCommand: a group per visible decal (x <= kGdMaxVis)
    uvec4 apply_args;           // VkDispatchIndirectCommand: a group per listed tile
    uvec4 draw_args;            // VkDrawIndirectCommand: 6 vertices, an instance per listed tile
    uint  vis[kGdMaxVis];       // store slots of the visible decals
    uvec2 rect[kGdMaxVis];      // their tile rectangles: (x0 | y0 << 16, x1 | y1 << 16)
    uint  tiles[kGdMaxTiles];   // listed tiles (ty * tiles_x + tx)
} gd_ctl;

// Per tile of the screen: [0, ntiles) a flag word (listed already), then 32 words of bits a tile.
layout(std430, set = 0, binding = 2) GD_RW buffer GdMask { uint w[]; } gd_mask;

// The apply pass's result per listed tile: 256 pixels (g0 sRGB bytes, g1 10:10:10:2, scene colour
// as halves), then per tile 8 words of bits: which pixels changed.
layout(std430, set = 0, binding = 3) GD_RW buffer GdOut { uvec4 px[kGdMaxTiles * 256u]; uint bits[]; } gd_out;

layout(push_constant) uniform GdPC {
    mat4 vp;
    mat4 inv_vp;
    vec4 planes[4];     // the side planes (left, right, bottom, top)
    vec4 eye;           // xyz eye, w now (s)
    vec4 screen;        // x width, y height, z tiles across, w tiles down
    vec4 params;        // x slots to test, y max distance (m), z pixels a metre covers at 1 m, w the smallest size (px)
    uvec4 ring;         // x first ring slot, y ring size, z the ring's oldest slot (the next written), w 1 = the ring has wrapped
} pc;

#endif
