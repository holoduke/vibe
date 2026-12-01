#version 460
// gpu_decal_write.frag - the decals' result into the G-buffer and the scene colour
// (vk_engine/gpu_decals.cpp): a pixel the apply pass changed takes its values; any other is left
// as it was (discarded).
#define GD_READONLY
#include "gpu_decal.glsl"

layout(location = 0) flat in uint v_k;
layout(location = 0) out vec4 o_scene;
layout(location = 1) out vec4 o_g0;
layout(location = 2) out vec4 o_g1;

float from_srgb(float c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }

void main() {
    uint tile = gd_ctl.tiles[v_k];
    uint ntx = uint(pc.screen.z);
    ivec2 loc = ivec2(gl_FragCoord.xy) - ivec2(int(tile % ntx), int(tile / ntx)) * int(kGdTile);
    uint li = uint(loc.y) * kGdTile + uint(loc.x);
    if ((gd_out.bits[v_k * 8u + (li >> 5)] & (1u << (li & 31u))) == 0u) discard;
    uvec4 v = gd_out.px[v_k * 256u + li];
    o_scene = vec4(unpackHalf2x16(v.z), unpackHalf2x16(v.w));
    o_g0 = vec4(from_srgb(float(v.x & 255u) / 255.0), from_srgb(float((v.x >> 8) & 255u) / 255.0),
                from_srgb(float((v.x >> 16) & 255u) / 255.0), float(v.x >> 24) / 255.0);
    o_g1 = vec4(float(v.y & 1023u) / 1023.0, float((v.y >> 10) & 1023u) / 1023.0,
                float((v.y >> 20) & 1023u) / 1023.0, float(v.y >> 30) / 3.0);
}
