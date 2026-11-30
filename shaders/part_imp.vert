#version 460
// The card of a far mesh-part group (vk_engine/part_impostor.cpp; part_imp.glsl): a square facing
// the camera on the near side of the sphere the group was baked in (as veg.vert places a tree's
// card), so the depth the pixel shader writes - the baked surface's - is never nearer than the
// card. No vertex buffer: 6 vertices, one instance per card.
struct ImpInst { vec4 cr; vec4 info; };          // = PartImpState::Inst
layout(std430, set = 1, binding = 2) readonly buffer Insts { ImpInst inst[]; };
layout(push_constant) uniform PC {
    mat4 vp;
    mat4 prev_vp;
    vec4 cam;          // xyz the eye, w how much it is night
    vec4 params;       // x the frame (dither)
} pc;
layout(location = 0) out vec3 vWorldPos;
layout(location = 1) flat out vec4 vCR;
layout(location = 2) flat out vec4 vInfo;
void main() {
    const vec2 kQ[6] = vec2[6](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                               vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));
    ImpInst I = inst[gl_InstanceIndex];
    vec2  q   = kQ[gl_VertexIndex];
    vec3  mid = I.cr.xyz;
    float R   = I.cr.w;
    vec3  toc = pc.cam.xyz - mid;
    float dl  = max(length(toc), 1e-3);
    vec3  f   = toc / dl;
    vec3  rt  = normalize(cross(vec3(0.0, 1.0, 0.0), f) + vec3(1e-6, 0.0, 0.0));
    vec3  up  = cross(f, rt);
    float fwd = min(R, dl * 0.5);
    // (seen from the eye the sphere is a little wider than its radius at that plane)
    float wid = R * (dl - fwd) / sqrt(max(dl * dl - R * R, 0.25 * dl * dl));
    vec3  wp  = mid + f * fwd + (rt * q.x + up * q.y) * wid;
    vWorldPos = wp;
    vCR = I.cr;
    vInfo = I.info;
    gl_Position = pc.vp * vec4(wp, 1.0);
}
