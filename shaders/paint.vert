#version 460
// paint.vert - one painted box an instance (vk_engine/render/paint.cpp): its back faces (36 vertices, no buffer), so
// each pixel it covers gets one fragment, the eye inside it or not. A little larger than the box: the fragment tests the
// real one against the depth.
#extension GL_GOOGLE_include_directive : enable
#include "paint.glsl"

layout(location = 0) flat out uint v_i;

// corners: bit 0 along u, bit 1 up, bit 2 along v; faces wound counter-clockwise seen from outside (u, up, v right-handed)
const int kIdx[36] = int[36](0, 4, 6, 0, 6, 2,   1, 3, 7, 1, 7, 5,   0, 1, 5, 0, 5, 4,
                             2, 6, 7, 2, 7, 3,   0, 2, 3, 0, 3, 1,   4, 5, 7, 4, 7, 6);

void main() {
    PaintRec d = paint_recs.r[gl_InstanceIndex];
    int k = kIdx[gl_VertexIndex];
    vec3 up = vec3(0.0, 1.0, 0.0);
    float sx = (k & 1) != 0 ? 1.0 : -1.0, sy = (k & 2) != 0 ? 1.0 : -1.0, sz = (k & 4) != 0 ? 1.0 : -1.0;
    if (dot(cross(d.u.xyz, up), d.v.xyz) < 0.0) sx = -sx;      // (a left-handed box: mirrored, so the winding stays)
    float hu = d.u.w * 1.02 + 0.05, hv = d.v.w * 1.02 + 0.05, hy = d.c.w + 0.05;
    vec3 p = d.c.xyz + d.u.xyz * (sx * hu) + d.v.xyz * (sz * hv) + up * (sy * hy + d.k.x * sx * hu);
    gl_Position = pc.vp * vec4(p, 1.0);
    v_i = uint(gl_InstanceIndex);
}
