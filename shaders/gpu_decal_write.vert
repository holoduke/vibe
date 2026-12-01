#version 460
// gpu_decal_write.vert - one quad a listed tile (vk_engine/gpu_decals.cpp; instances: draw_args).
// The apply pass's result is copied into the G-buffer and the scene colour by gpu_decal_write.frag.
#define GD_READONLY
#include "gpu_decal.glsl"

layout(location = 0) flat out uint v_k;

void main() {
    uint k = uint(gl_InstanceIndex);
    uint tile = gd_ctl.tiles[k];
    uint ntx = uint(pc.screen.z);
    const vec2 corner[6] = vec2[6](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(0, 0), vec2(1, 1), vec2(0, 1));
    vec2 p = (vec2(float(tile % ntx), float(tile / ntx)) + corner[gl_VertexIndex]) * float(kGdTile);
    p = min(p, pc.screen.xy);
    gl_Position = vec4(p / pc.screen.xy * 2.0 - 1.0, 0.0, 1.0);
    v_k = k;
}
