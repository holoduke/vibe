#version 460
// Baking a mesh-part group's impostor (vk_engine/part_impostor.cpp; part_imp.glsl): every part of the
// group is drawn once with kPiN x kPiN instances, one per baked view; each instance projects the
// part orthographically into its own tile of the group's block (the sphere round the group's middle
// fills the tile), the depth along the view in z. part_imp_bake.frag drops what falls outside the
// tile.
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(push_constant) uniform PC {
    mat4 model;        // the part's place (CastleMeshGpu::xf)
    vec4 cr;           // the group's middle, radius
    vec4 tex;          // x albedo slot (-1: none), y uv scale, z 1 = world triplanar, w kind
    vec4 color;        // rgb the part's colour (its tint, or its plain colour)
    vec4 emi;          // rgb its light at full night
} pc;
layout(location = 0) out vec3 vQ;              // the point, from the group's middle
layout(location = 1) out vec3 vN;
layout(location = 2) out vec2 vUv;
layout(location = 3) flat out ivec2 vTile;
const float kN = 8.0, kTile = 64.0;            // (part_imp.glsl kPiN, kPiTile)
vec3 pi_dir(vec2 e) {
    vec2 t = vec2(e.x + e.y, e.x - e.y) * 0.5;
    return normalize(vec3(t.x, 1.0 - abs(t.x) - abs(t.y), t.y));
}
void main() {
    int view = gl_InstanceIndex;
    ivec2 tile = ivec2(view % 8, view / 8);
    vec3 f = pi_dir(vec2(tile) / (kN - 1.0) * 2.0 - 1.0);
    vec3 rt = normalize(cross(vec3(0.0, 1.0, 0.0), f) + vec3(1e-6, 0.0, 0.0));
    vec3 up = cross(f, rt);
    vec3 wp = (pc.model * vec4(inPos, 1.0)).xyz;
    vec3 q = wp - pc.cr.xyz;
    float R = pc.cr.w;
    vec2 tp = (vec2(tile) + vec2(dot(q, rt) / (2.0 * R) + 0.5, 0.5 - dot(q, up) / (2.0 * R))) * kTile;
    vQ = q;
    vN = mat3(pc.model) * inNormal;
    vUv = inUv;
    vTile = tile;
    gl_Position = vec4(tp / (kN * kTile) * 2.0 - 1.0, clamp(0.5 - dot(q, f) / (2.0 * R), 0.0, 1.0), 1.0);
}
