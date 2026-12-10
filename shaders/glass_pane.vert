#version 460
// A cracked or broken pane (glass_pane.frag; glass.cpp): one rectangle, its corners in world
// space, uv = metres from its lower left corner.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;

layout(push_constant) uniform PC {
    mat4 vp;
    vec4 origin_w;
    vec4 uaxis_h;
    vec4 vaxis_s;
    vec4 tint_n;
    vec4 misc;
    vec4 hits[7];
} pc;

layout(location = 0) out vec3 vWorld;
layout(location = 1) out vec2 vUv;

void main() {
    // (the pane's corner and edges where it is in the chart the engine is in - glass.cpp in_chart; uv: metres from that
    //  corner. The vertex buffer of a place package's glass is kept from its package's base, so its positions are not the
    //  world's - 2026-12-10, breakable glass in any chart.)
    vWorld = pc.origin_w.xyz + pc.uaxis_h.xyz * inUv.x + pc.vaxis_s.xyz * inUv.y;
    vUv    = inUv;
    gl_Position = pc.vp * vec4(vWorld, 1.0);
}
