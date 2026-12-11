#version 460
// paint.frag - a painted marking onto what the G-buffer holds (vk_engine/render/paint.cpp; engine/paint.h).
// The pixel's depth -> its world position -> the box's own frame; the shape there (a stripe, its dashes, a zebra's bars:
// worked out here; a polygon, a letter, an arrow, a symbol: a tile of signed distance in the atlas; a hatch: the tile
// and stripes), its edge smoothed over one pixel. Only paint changes: the colour (blended over the G-buffer's), the
// roughness a little lower, a faint wear. Nothing else: no normal, no height, no shadow.
// What takes paint (the G-buffer's copies: material id, normal): meshes 1, the mesh terrain 3, the voxel tower 6, a
// mesh's asphalt 16, the raymarched ground 8 (lit already: its lit colour is tinted, as the decals do); faces turned
// up (normal.y > 0.7) unless `surface any`. Never people (4, 9, 10, 11, 17, 18), car paint (12, 13), metal, leaves
// and grass (2, the foliage flag), self-lit (5), water (7, and 8's water).
#extension GL_GOOGLE_include_directive : enable
#include "paint.glsl"

layout(set = 0, binding = 1) uniform sampler2D u_depth;
layout(set = 0, binding = 2) uniform sampler2D u_g0c;          // (copies made just before this pass)
layout(set = 0, binding = 3) uniform sampler2D u_g1c;
layout(set = 0, binding = 4) uniform sampler2DArray u_atlas;

layout(location = 0) flat in uint v_i;
layout(location = 0) out vec4 o_scene;      // multiplied in (the pre-lit ground's tint; 1 elsewhere)
layout(location = 1) out vec4 o_g0;         // blended over the colour (alpha: how much paint)
layout(location = 2) out vec4 o_g1;         // its blue: paint's roughness over the surface's (alpha: how much paint)

vec3 octa_decode(vec2 e) {
    e = e * 2.0 - 1.0;
    vec3 n = vec3(e.x, e.y, 1.0 - abs(e.x) - abs(e.y));
    float t = max(-n.z, 0.0);
    n.x += (n.x > 0.0) ? -t : t;
    n.y += (n.y > 0.0) ? -t : t;
    return normalize(n);
}
float hash12(vec2 p) { vec3 p3 = fract(vec3(p.xyx) * 0.1031); p3 += dot(p3, p3.yzx + 33.33); return fract((p3.x + p3.y) * p3.z); }
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash12(i), hash12(i + vec2(1, 0)), f.x), mix(hash12(i + vec2(0, 1)), hash12(i + vec2(1, 1)), f.x), f.y);
}
// how much of a pixel a signed distance (> 0 outside) covers, w its change over one pixel
float cover(float d, float w) { return clamp(0.5 - d / max(w, 1e-5), 0.0, 1.0); }
// FAR PAINT (2026-12-11, per-box draw range up to kilometres): how much of a pixel `w` wide (box filter) a band |x| < h
// covers. Unlike `cover` on the distance it keeps the paint's AMOUNT when the band is thinner than a pixel: a 0.9 m
// line 1.5 km off is a faint line one pixel wide, steady under the jitter of TAA / RR, not bright dots that crawl.
float band(float x, float h, float w) {
    w = max(w, 1e-5);
    return clamp((min(x + 0.5 * w, h) - max(x - 0.5 * w, -h)) / w, 0.0, 1.0);
}
// a repeat (period `per`, `on` of it painted, x from the middle of a painted part) seen through a pixel `w` wide: the
// band near, its average (on / per) once a pixel spans the period - no beating between the bars and the pixels
float repeat_band(float x, float on, float per, float w) {
    float q = x - per * round(x / per);
    return mix(band(q, 0.5 * on, w), on / per, smoothstep(0.35, 0.9, w / per));
}

void main() {
    PaintRec d = paint_recs.r[v_i];
    ivec2 ip = ivec2(gl_FragCoord.xy);
    float zb = texelFetch(u_depth, ip, 0).r;
    vec2 uv = gl_FragCoord.xy * pc.screen.zw;
    vec4 w4 = pc.inv_vp * vec4(uv * 2.0 - 1.0, zb, 1.0);
    vec3 wp = w4.xyz / w4.w;
    vec3 r = wp - d.c.xyz;
    float lu = dot(r, d.u.xyz), lv = dot(r, d.v.xyz);
    float ly = r.y - d.k.x * lu;
    float wu = fwidth(lu), wv = fwidth(lv);

    // the shape (derivatives first: every pixel of the quad takes them)
    uint shape = d.p.x & 255u;
    float a;
    if (shape == 0u) {
        a = band(lu, d.u.w, wu) * band(lv, d.v.w, wv);
        if (d.s.x > 0.0) {      // dashes / a zebra's bars along u (x measured from the first dash's middle)
            float per = d.s.x + d.s.y;
            a *= repeat_band(lu + d.u.w + d.s.z - 0.5 * d.s.x, d.s.x, per, wu);
        }
    } else {
        vec2 t = clamp(vec2(lu / d.u.w, lv / d.v.w) * 0.5 + 0.5, vec2(0.5 / kPaintTile), vec2(1.0 - 0.5 / kPaintTile));
        uint slot = d.p.z >> 16;
        vec2 cell = vec2(float(slot % 8u), float(slot / 8u));
        float sd = textureLod(u_atlas, vec3((cell + t) / kPaintTilesAcross, float(d.p.z & 0xFFFFu)), 0.0).r;
        float dt = (0.5 - sd) * 2.0 * kPaintSdfRange;
        float tw = fwidth(dt);
        a = cover(dt, tw);
        // (a glyph's strokes are ~6 texels across: once a pixel spans more, the stroke's share of it, not the edge's 0.5)
        if ((d.p.z & 0xFFFFu) == 0u) a = min(a, 6.0 / max(tw, 1e-3));
        if (abs(lu) > d.u.w || abs(lv) > d.v.w) a = 0.0;
        if (d.s.z > 0.0) {      // a hatch: stripes across its normal
            float q = dot(vec2(lu, lv), d.s.xy);
            a *= repeat_band(q, d.s.w, d.s.z, fwidth(q));
        }
    }
    if (abs(ly) > d.c.w) a = 0.0;
    if (a <= 0.002) discard;

    // what lies there
    vec4 g0 = texelFetch(u_g0c, ip, 0);
    vec4 g1 = texelFetch(u_g1c, ip, 0);
    int mat = int(g0.a * 255.0 + 0.5);
    bool pre = mat == 8;
    bool metal = g1.a > 0.5 && g1.a < 0.83;
    bool foliage = !pre && (g1.a > 0.83 || (g1.a > 0.17 && g1.a < 0.5));
    bool water = pre && abs(g1.b - 0.66) < 0.015;
    if (!(mat == 1 || mat == 3 || mat == 6 || mat == 8 || mat == 16) || metal || foliage || water) discard;
    vec3 N = pre ? vec3(0.0, 1.0, 0.0) : octa_decode(g1.xy);
    if ((d.p.x & 256u) == 0u && N.y <= 0.7) discard;

    // wear: patches where the paint is thinner, a little everywhere
    float wear = d.k.y;
    float n = vnoise(wp.xz * 1.7 + d.k.z) * 0.6 + vnoise(wp.xz * 9.0 - d.k.z) * 0.4;
    a *= 1.0 - wear * (0.3 + 0.7 * smoothstep(0.35, 0.8, n));

    vec3 col = unpackUnorm4x8(d.p.y).rgb;
    if (pre) {
        // the raymarched ground is lit already: its lit colour tinted by paint against the ground's own (pc.params.x)
        o_scene = vec4(mix(vec3(1.0), min(col / pc.params.x, vec3(8.0)), a), 1.0);
        o_g0 = vec4(col, 0.0);
        o_g1 = vec4(0.0);      // (alpha 0: the roughness kept)
    } else {
        o_scene = vec4(1.0);
        o_g0 = vec4(col, a);
        // PAINT'S ROUGHNESS (2026-12-11): an absolute range, road paint is fairly rough - the surface's own, held to
        // pc.params.y .. z (0.55 .. 0.8). Was "x 0.8 of the surface": on a smooth surface that made a mirror. A mesh's
        // asphalt (16) keeps its gloss in this channel as a roughness (road_mesh.glsl 0.70 - 0.45 gloss): the same
        // range there is a dull road sheen (gloss <= 0.33). Not the mesh terrain's blue (3: the relief's light).
        float r0 = g1.b;
        o_g1 = vec4(1.0, 1.0, clamp(r0, pc.params.y, pc.params.z), (mat == 1 || mat == 6 || mat == 16) ? a : 0.0);
    }
}
