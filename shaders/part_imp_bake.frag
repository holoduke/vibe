#version 460
// Baking a mesh-part group's impostor (vk_engine/part_impostor.cpp; part_imp.glsl): the part's
// colour as cube.frag gives it before lighting (its texture by its uv or by world triplanar, times
// its colour; a self-lit part's light / 8; a window pane dark glass), the normal in the view's own
// axes, the depth along the view, the kind - premultiplied by coverage (1 here: the mips average).
#extension GL_EXT_nonuniform_qualifier : enable
layout(location = 0) in vec3 vQ;
layout(location = 1) in vec3 vN;
layout(location = 2) in vec2 vUv;
layout(location = 3) flat in ivec2 vTile;
layout(location = 0) out vec4 outCol;
layout(location = 1) out vec4 outAux;
layout(set = 0, binding = 3) uniform sampler2D u_albedo[60];      // (cube.frag kTextureCount)
layout(push_constant) uniform PC {
    mat4 model;
    vec4 cr;
    vec4 tex;          // x albedo slot (-1: none), y uv scale, z 1 = world triplanar, w kind (0 plain, 1 window, 2 a light lit at night, 3 a picture lit at night, 4 lit always)
    vec4 color;
    vec4 emi;          // rgb its light at full night, w the tile's size in the rendered block (px)
} pc;
const float kN = 8.0, kTile = 64.0;
vec3 pi_dir(vec2 e) {
    vec2 t = vec2(e.x + e.y, e.x - e.y) * 0.5;
    return normalize(vec3(t.x, 1.0 - abs(t.x) - abs(t.y), t.y));
}
void main() {
    if (ivec2(floor(gl_FragCoord.xy / pc.emi.w)) != vTile) discard;  // (another view's tile; .w its size in the rendered block)
    vec3 f = pi_dir(vec2(vTile) / (kN - 1.0) * 2.0 - 1.0);
    vec3 rt = normalize(cross(vec3(0.0, 1.0, 0.0), f) + vec3(1e-6, 0.0, 0.0));
    vec3 up = cross(f, rt);
    vec3 n = normalize(vN + vec3(0.0, 1e-6, 0.0));
    if (dot(n, f) < 0.0) n = -n;                  // (a face seen from behind: lit from this side)
    int ai = int(pc.tex.x + 0.5);
    vec3 c = pc.color.rgb;
    if (pc.tex.x > -0.5 && ai < 60) {
        float s = max(pc.tex.y, 0.001);
        if (pc.tex.z > 0.5) {
            vec3 wp = (vQ + pc.cr.xyz) * s;
            vec3 b = abs(n); b *= b; b *= b; b /= max(b.x + b.y + b.z, 1e-3);
            c *= texture(u_albedo[ai], wp.zy).rgb * b.x + texture(u_albedo[ai], wp.xz).rgb * b.y + texture(u_albedo[ai], wp.xy).rgb * b.z;
        } else {
            c *= texture(u_albedo[ai], vUv * s).rgb;
        }
    }
    int kind = int(pc.tex.w + 0.5);
    if (kind == 1) c = vec3(0.045, 0.055, 0.065);                              // (a pane with a room behind it: dark glass)
    else if (kind >= 2) c = clamp((c + pc.emi.rgb) / 8.0, vec3(0.0), vec3(1.0)); // (its light, / 8)
    outCol = vec4(c, 1.0);
    outAux = vec4(dot(n, rt), dot(n, up), dot(vQ, f) / pc.cr.w, float(kind) / 4.0);
}
