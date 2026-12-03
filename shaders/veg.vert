#version 460
#extension GL_GOOGLE_include_directive : require
#include "depth_conv.glsl"
// GPU-driven vegetation / rock instances (vegetation.cpp). Draws come from
// vkCmdDrawIndexedIndirect buckets (archetype x LOD) written by
// veg_cull.comp; gl_InstanceIndex (incl. firstInstance) indexes the
// compacted visible list -> instance record. Output interface matches
// cube.vert exactly so cube.frag / cube_gbuf.frag shade it like any
// static mesh (push constants: grass_params = (0, 1, 1, -1) -> mesh mode,
// world triplanar). Per-vertex material id (uv.y) picks colour / texture.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;      // .x wind weight, .y material

layout(push_constant) uniform PC {
    mat4 mvp;        // view-proj (instances are in world space)
    mat4 model;
    mat4 prev_mvp;   // prev view-proj
    vec4 color;
    vec4 emissive;
    vec4 tex_params;
    vec4 grass_params;
} pc;

#include "scene_ubo.glsl"

struct VegInstance { vec4 pos_scale; vec4 rot_arch_phase; };
layout(std430, set = 1, binding = 0) readonly buffer Instances { VegInstance inst[]; };
layout(std430, set = 1, binding = 1) readonly buffer Visible   { uint visible[]; };
layout(std430, set = 1, binding = 3) readonly buffer ArchInfo  { vec4 arch[]; };   // radius, half height, impostor, species
layout(std430, set = 1, binding = 5) readonly buffer Fade      { float fade[]; };

layout(set = 0, binding = 41) uniform sampler2D u_trail;       // where people and cars have just been (grass_trail.cpp)
layout(set = 0, binding = 43) uniform sampler2D u_trail_h;     // ... and between which heights they stood
layout(set = 0, binding = 45) uniform sampler3D u_wind;        // the wind field round the camera (wind_fluid.cpp)
#include "veg_wind.glsl"

layout(location = 0) out vec3 vNormal;
layout(location = 1) flat out vec3 vColor;
layout(location = 2) out vec3 vWorldPos;
layout(location = 3) flat out vec4 vEmissive;
layout(location = 4) out vec2 vUv;
layout(location = 5) flat out vec4 vTexParams;
layout(location = 6) out vec3 vObjectPos;
layout(location = 7) out vec3 vObjectNormal;
layout(location = 8) out vec4 vPrevClip;
layout(location = 9) out vec3 vShellBase;
layout(location = 10) flat out vec4 vVegInfo;

invariant gl_Position;      // the depth pre-pass and the colour pass must agree to the bit (colour pass tests EQUAL)

// EVERY TREE ITS OWN GREEN (2026-11-29). A wood was one green with a slight drift: every tree a
// little warmer or cooler than the next, nothing more. Real stands differ in three ways, and all
// three come from the tree's own number and from where it stands:
//   * its own brightness - a tree in full leaf beside one that is thin or in a neighbour's shade;
//   * its kind of green - from a dark blue-green to a yellow-green; whole stands lean one way
//     (a 180 m pattern over the land: the same species grow together), each tree a little off it;
//   * now and then (6 in 100) one that is dry or turning: yellowed, a little brown.
// `needles`: conifers keep to the dark, blue end and are never yellow-green.
float veg_vn(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    #define VH(q) fract(sin(dot(q, vec2(127.1, 311.7))) * 43758.5453)
    float v = mix(mix(VH(i), VH(i + vec2(1.0, 0.0)), f.x), mix(VH(i + vec2(0.0, 1.0)), VH(i + vec2(1.0, 1.0)), f.x), f.y);
    #undef VH
    return v;
}
vec3 veg_tree_tint(float hj, vec2 at, bool needles) {
    float h2 = fract(hj * 7.31 + 0.17), h3 = fract(hj * 13.73 + 0.61);
    vec3 t = mix(vec3(0.85, 1.05, 0.8), vec3(1.15, 0.95, 1.1), hj);
    t *= mix(0.74, 1.20, h2);
    float stand = veg_vn(at / 180.0) * 0.65 + veg_vn(at / 47.0 + 9.3) * 0.35;
    float k = clamp(stand + (h3 - 0.5) * 0.8, 0.0, 1.0);
    t *= needles ? mix(vec3(0.82, 0.94, 1.08), vec3(1.08, 1.04, 0.86), k)
                 : mix(vec3(0.78, 0.93, 1.10), vec3(1.24, 1.08, 0.60), k);
    if (!needles && h3 > 0.94) t *= vec3(1.30, 1.02, 0.58);
    return t;
}

void main() {
    uint  ve = visible[gl_InstanceIndex];
    VegInstance I = inst[ve & 0x0FFFFFFFu];
    float fdp = fade[gl_InstanceIndex];
    // (x 1024: the share of the plant that is hidden, in 32 steps - veg_cull.comp; the pixel shaders
    //  drop that share of its pixels: veg_leaf.glsl veg_fade_cut)
    float hide = floor(fdp / 1024.0);
    fdp -= hide * 1024.0;
    float detail = floor(fdp) / 1023.0;          // continuous LOD: fraction of the tree drawn
    float fd = fract(fdp) / 0.99;                // mesh <-> billboard cross-fade
    int   matRaw = int(inUv.y + 0.5);
    int   mat0 = matRaw;
    vec3  Pl = inPosition, Nl = inNormal;
    float windW = inUv.x;
    vec3  card_uvk = vec3(0.0);
    vec3  card_org = vec3(0.0);      // a leaf card: the point it grows from (the pivot of its tumble)
    // Continuous-LOD tree elements (eztree.h). Each carries a priority; it
    // is drawn when priority <= detail and grows from nothing just above
    // that, so branches and leaves fade in and out instead of popping.
    if (matRaw == 7 || matRaw >= 9) {            // leaf card
        float q = floor(inUv.x * 0.25);
        float corner = inUv.x - 4.0 * q;
        float prio = q / 1023.0;
        float g = clamp((detail - prio) / (0.03 + 0.25 * prio), 0.0, 1.0);
        // Fewer leaves -> larger ones, so the crown keeps its cover.
        float comp = inversesqrt(max(detail, 0.03));   // leaf count ~ detail -> area kept
        vec3 origin = inPosition - inNormal;
        float tone = fract(sin(dot(origin, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
        // Winter: the leaf trees stand bare. Every leaf lets go at its own
        // moment as winter comes in (and they come back the same way).
        if (arch[uint(I.rot_arch_phase.y + 0.5)].w > 0.5 && arch[uint(I.rot_arch_phase.y + 0.5)].w < 1.5)
            g *= 1.0 - smoothstep(tone * 0.6, tone * 0.6 + 0.4, scene.season.w);
        // A leaf the tree's detail leaves out (or that has fallen): its four corners all get
        // g = 0, so the card is a point. Out of the view at once - the wind, the crown's
        // normal and the colours below were worked out for nothing, in both passes.
        if (g <= 0.0) { gl_Position = vec4(2.0, 2.0, dz_buf(2.0), 1.0); return; }
        Pl = origin + inNormal * (g * comp);
        card_org = origin;
        card_uvk = vec3(mod(corner, 2.0), floor(corner * 0.5 + 0.01), (matRaw == 7 ? 0.0 : float(matRaw - 8)) + 0.05 + 0.9 * tone);   // z = atlas cell + tone
        Nl = vec3(0.0, 1.0, 0.0);
        mat0 = 7;
    } else if (matRaw == 8) {                    // branch tube: thins to nothing
        float q = floor(inUv.x);
        float r = inUv.x - q;
        float prio = q / 1023.0;
        float g = clamp((detail - prio) / (0.03 + 0.25 * prio), 0.0, 1.0);
        // A twig thinner than a pixel is not drawn: it came out as single dark pixels scattered
        // round the crown against the sky - the grey fringe of every tree from a distance.
        {
            float pxm = distance(scene.camera_pos.xyz, I.pos_scale.xyz) * 2.0 * scene.viewport.w;      // ~metres a pixel
            g *= smoothstep(0.45, 1.0, 2.0 * r * I.pos_scale.w / max(pxm, 1e-5));
        }
        Pl = inPosition - inNormal * (r * (1.0 - g));
        mat0 = 0;
    }
    // Rock: a real mesh (world_props.cpp builds it from rock_sdf.glsl's
    // shape function). The tag carries the variant so cube.frag can add the
    // fine detail of the same function per pixel.
    float rock_tag = 0.0;
    if (matRaw == 4) {
        windW = 0.0;                              // (its u is a texture coordinate, not a wind weight)
        vec4 air = arch[uint(I.rot_arch_phase.y + 0.5)];
        if (air.z < -0.5) rock_tag = air.z;
    }
    if (matRaw >= 7) {                           // wind weight from the position in the tree

        float Hl = max(arch[uint(I.rot_arch_phase.y + 0.5)].y * 2.0, 0.5);
        float hh = clamp(Pl.y / Hl, 0.0, 1.0);
        windW = clamp(0.85 * hh * hh + 0.25 * clamp(length(Pl.xz) / (0.35 * Hl), 0.0, 1.0), 0.0, 1.0);
    }
    float s   = I.pos_scale.w;
    float ysq = I.rot_arch_phase.w > 0.0 ? I.rot_arch_phase.w : 1.0;
    float c = cos(I.rot_arch_phase.x), sn = sin(I.rot_arch_phase.x);
    vec3 lp = Pl * vec3(s, s * ysq, s);
    vec3 ln = Nl / vec3(1.0, ysq, 1.0);
    // (a rock: tilted about its own x by .z - its beds dip with the region's bedding, world_props.cpp;
    //  cube.frag's rock branch undoes it for its object-space detail, rt.cpp traces the same)
    if (rock_tag < -0.5 && I.rot_arch_phase.z != 0.0) {
        float ct = cos(I.rot_arch_phase.z), st = sin(I.rot_arch_phase.z);
        lp = vec3(lp.x, ct * lp.y - st * lp.z, st * lp.y + ct * lp.z);
        ln = vec3(ln.x, ct * ln.y - st * ln.z, st * ln.y + ct * ln.z);
    }
    vec3 wp = vec3(c * lp.x - sn * lp.z, lp.y, sn * lp.x + c * lp.z) + I.pos_scale.xyz;
    vec3 N  = normalize(vec3(c * ln.x - sn * ln.z, ln.y, sn * ln.x + c * ln.z));
    // Impostor card (LOD 4, material 5): cylindrical billboard facing the
    // camera. inPosition = (u * half_width, v * height, kind).
    vec2 imp_uv = vec2(0.0);
    vec3 imp_info = vec3(0.0);
    if (mat0 == 5) {
        // inPosition = (u, v, the baked sphere's radius), inNormal = (its middle's height, kind, 0).
        // A square facing the camera, on the near side of that sphere (the depth the pixel
        // shader writes is the tree's own, never nearer than the card): veg_leaf.glsl.
        // Far away a tree is drawn larger: it stands for the ones the distance has thinned out
        // round it (veg_stream.cpp), so a far wood keeps its cover. (veg_cull.comp has the same
        // line for its bounds - keep in step. The pixel shader gets the larger size as the tree's.)
        if (arch[uint(I.rot_arch_phase.y + 0.5)].w < 1.5)
            s *= 1.0 + 0.35 * smoothstep(1500.0, 3200.0, distance(scene.camera_pos.xyz, I.pos_scale.xyz + vec3(0.0, arch[uint(I.rot_arch_phase.y + 0.5)].y * s * ysq, 0.0)));
        vec3  mid = I.pos_scale.xyz + vec3(0.0, inNormal.x * s * ysq, 0.0);
        float Rw  = inPosition.z * s * max(ysq, 1.0);
        vec3  toc = scene.camera_pos.xyz - mid;
        float dl  = max(length(toc), 1e-3);
        vec3  f   = toc / dl;
        vec3  rt  = normalize(cross(vec3(0.0, 1.0, 0.0), f) + vec3(1e-6, 0.0, 0.0));
        vec3  up  = cross(f, rt);
        // Beyond 300 m the card stands in the plane through the tree's middle and its pixels keep
        // the card's own depth (the sign of the radius below tells the pixel shaders). Up close the
        // baked depth matters - the card cuts into the ground and its neighbours like the tree.
        // Far away it is a fraction of the depth buffer's step, and the colour pass (depth EQUAL)
        // lost every pixel where its own sum for that depth came out one step away from the
        // pre-pass's: far trees were drawn as holes in the colour of the cleared picture.
        bool  far_card = dl > 300.0;
        float fwd = far_card ? 0.0 : min(Rw, dl * 0.5);
        // (seen from the eye the sphere is a little wider than its radius at that plane)
        float wid = Rw * (dl - fwd) / sqrt(max(dl * dl - Rw * Rw, 0.25 * dl * dl));
        wp = mid + f * fwd + (rt * inPosition.x + up * inPosition.y) * wid;
        N = f;
        imp_uv = vec2(inPosition.x, inPosition.y * 0.5 + 0.5);
        imp_info = vec3(arch[uint(I.rot_arch_phase.y + 0.5)].z - 1.0, far_card ? -inPosition.z : inPosition.z, inNormal.x);
    }

    const vec3 rest_wp = wp;   // pre-sway position: anchors the leaf cut-out pattern
    // Crown-level normals (The Witness' vegetation / cloud shading): each
    // leaf clump is its own little ball, so with its own normals every
    // clump gets a lit top and a dark underside and the crown reads as a
    // pile of balls. Bending the normals toward the direction from the
    // crown centre gives one smooth field across the whole crown - it
    // then shades as a single soft volume, with the clumps as detail.
    if ((mat0 >= 1 && mat0 <= 3) || mat0 == 6 || mat0 == 7) {
        vec4  ai = arch[uint(I.rot_arch_phase.y + 0.5)];
        float H  = ai.y * 2.0 * s * ysq;
        vec3  base = I.pos_scale.xyz;
        vec3  dc;
        if (mat0 == 1 || (mat0 == 7 && mod(floor(card_uvk.z), 2.0) > 0.5)) {   // conifer: outward from the trunk, a little up
            vec2 o = wp.xz - base.xz;
            dc = normalize(vec3(o.x, 0.45 * length(o) + 0.05, o.y));
        } else {
            dc = normalize(wp - (base + vec3(0.0, H * (mat0 == 3 ? 0.40 : 0.68), 0.0)));
        }
        N = normalize(mix(N, dc, mat0 == 7 ? 0.8 : (mat0 == 1 ? 0.45 : (mat0 == 6 ? 0.4 : 0.6))));
    }
    // Wind: trunk base still, crown sways; per-instance phase. The previous
    // frame's pose (time - 0.016, the CPU step) feeds the motion vector so
    // swaying crowns reproject correctly in TAA.
    float w = windW;
    vec3 wp_prev = wp;
    // (a house plant indoors stands still: its phase is under -2.5 - garden_world.cpp)
    if ((w > 0.001 || (mat0 != 4 && mat0 != 5 && pc.emissive.w > 0.5)) && !(I.rot_arch_phase.z < -2.5 && rock_tag > -0.5)) {
        // The game's foliage motion (veg_wind.glsl): branches, leaves, the wind field, and low
        // plants leaning away from who walks through them.
        float Hw = max(arch[uint(I.rot_arch_phase.y + 0.5)].y * 2.0 * s * ysq, 0.3);
        bool  lf = matRaw == 7 || matRaw >= 9;
        vec3  ol = card_org * vec3(s, s * ysq, s);
        vec3  pv = vec3(c * ol.x - sn * ol.z, ol.y, sn * ol.x + c * ol.z) + I.pos_scale.xyz;
        vec3  rest = wp, n0 = N, n1 = N;
        wp      = veg_wind(rest, I.pos_scale.xyz, Hw, w, lf, pv, I.rot_arch_phase.z, scene.grass_rm_params.z, pc.emissive, n0);
        wp_prev = veg_wind(rest, I.pos_scale.xyz, Hw, w, lf, pv, I.rot_arch_phase.z, scene.grass_rm_params.z - 0.016, pc.emissive, n1);
    }

    int mat = mat0;
    // Materials: 0 bark (rock tex, brown), 1 needles, 2 leaves, 3 bush,
    // 4 rock (rock tex). Foliage untextured -> cube.frag procedural tint.
    vec3  col = vec3(0.075, 0.16, 0.08);
    float inner_k = 1.0;
    vec4  tp  = vec4(-1.0, -1.0, 1.0, 0.0);
    if (mat == 0)      { col = vec3(0.95, 0.90, 0.84); tp = vec4(16.0, 16.0, 0.55, 0.0); }   // bark texture
    else if (mat == 2) { col = vec3(0.16, 0.28, 0.07); }
    else if (mat == 3) { col = vec3(0.14, 0.24, 0.08); }
    else if (mat == 7) {            // leaf card: needles darker and bluer than broad leaves
        float tone = fract(card_uvk.z);
        // Darker toward the inside of the crown / bush: leaves there see
        // little sky and almost no direct sun. Analytic, so it is stable
        // where the ray-traced occlusion is too coarse to resolve it.
        {
            vec4  ai2 = arch[uint(I.rot_arch_phase.y + 0.5)];
            float Hc = max(ai2.y * 2.0 * s * ysq, 0.3);
            vec3  rel = rest_wp - I.pos_scale.xyz;
            float rr;
            if (mod(floor(card_uvk.z), 2.0) > 0.5) {          // conifer: distance from the trunk
                float rad = max(0.34 * Hc * (1.0 - clamp(rel.y / Hc, 0.0, 0.95)), 0.25);
                rr = length(rel.xz) / rad;
            } else {                                           // broadleaf / bush: from the crown centre
                float cy = Hc * (ai2.w > 1.5 ? 0.45 : 0.66);
                rr = length(vec3(rel.x, (rel.y - cy) * 1.25, rel.z)) / max(0.36 * Hc, 0.3);
            }
            tone = tone;   // (kept: per-leaf tone)
            inner_k = mix(0.42, 1.0, smoothstep(0.15, 0.85, rr));
        }
        col = (mod(floor(card_uvk.z), 2.0) > 0.5 ? (card_uvk.z >= 4.0 ? vec3(0.52, 0.62, 0.46) : vec3(0.62, 0.80, 0.63)) : (floor(card_uvk.z) == 2.0 ? vec3(0.46, 0.52, 0.40) : card_uvk.z >= 4.0 ? vec3(0.50, 0.54, 0.44) : vec3(0.60, 0.64, 0.50))) * (0.80 + 0.40 * tone) * inner_k;   // tint over the atlas
    }
    else if (mat == 6) {            // leaf blade (real geometry): each leaf its own tone
        float lv = fract(sin(dot(floor(rest_wp * 2.3), vec3(12.9898, 78.233, 37.719))) * 43758.5453);
        col = vec3(0.17, 0.31, 0.07) * (0.78 + 0.44 * lv);
    }
    else if (mat == 4) { col = vec3(1.4, 1.34, 1.27); tp = vec4(7.0, 7.0, 0.22, 0.0); }
    // Per-instance hue jitter so a forest isn't one green.
    float hj = fract(I.rot_arch_phase.z * 0.6180339);
    bool needles = mat == 1 || (mat == 7 && mod(floor(card_uvk.z), 2.0) > 0.5) || (mat0 == 5 && arch[uint(I.rot_arch_phase.y + 0.5)].w < 0.5);
    vec3 tree_tint = veg_tree_tint(hj, I.pos_scale.xz, needles);
    if ((mat >= 1 && mat <= 3) || mat == 6 || mat == 7) col *= tree_tint;

    gl_Position = pc.mvp * vec4(wp, 1.0);
    vPrevClip   = pc.prev_mvp * vec4(wp_prev, 1.0);
    vWorldPos   = wp;
    vShellBase  = wp;
    vObjectPos  = rest_wp;
    vObjectNormal = (mat0 == 7) ? card_uvk : N;
    vNormal     = N;
    vColor      = col;
    vEmissive   = vec4(0.0);
    // Seasons (cube.frag season_leaf): leaves of broadleaf trees and bushes carry their
    // tree's own number in .a (0.05 .. 0.45; 0 = no seasonal colour: conifers, bark, rocks).
    {
        float species = arch[uint(I.rot_arch_phase.y + 0.5)].w;
        // (garden plants - phase under -0.5, garden_world.cpp - are evergreen: no seasonal colour)
        if (species > 0.5 && species < 2.5 && I.rot_arch_phase.z > -0.5 && (matRaw == 2 || matRaw == 3 || matRaw == 5 || matRaw == 7 || matRaw >= 9))
            vEmissive.a = 0.05 + 0.40 * fract(sin(dot(I.pos_scale.xz, vec2(12.9898, 78.233))) * 43758.5453);
    }
    vUv         = vec2(windW, float(mat0));
    if (matRaw == 4) vUv = inUv;                  // rocks: (atlas u, 4 + 0.45 * atlas v) - baked rocks only, else (0, 4)
    vTexParams  = tp;
    // The far card: the colour comes from its baked atlas (cube.frag); here only this tree's
    // own hue, the same one its mesh has.
    // (2026-12-03: x (0.86, 0.93, 0.89) - measured: the same wood 400 m off drawn all as thinned meshes
    //  and all as cards, VIBE_VEG_FORCE_LOD=3 / 4, mean linear colour of the crowns 0.055 0.133 0.065
    //  against 0.064 0.143 0.073: the cards were a little lighter and greyer, so the wood changed
    //  tone where the trees hand over to their cards)
    if (mat0 == 5) { vUv = imp_uv; vColor = tree_tint * vec3(0.86, 0.93, 0.89); vObjectNormal = imp_info; vObjectPos = I.pos_scale.xyz; vShellBase = vec3(s, ysq, I.rot_arch_phase.x); }
    // VIBE_VEG_LOD_COLOURS (veg_cull.comp): red the whole tree, orange, yellow, green the thinned
    // levels, blue the card; white where two levels blend, magenta a plant fading in or out.
    {
        uint dbg = (ve >> 28) & 7u;
        if (dbg != 0u) {
            const vec3 kc[7] = vec3[7](vec3(1.0, 0.1, 0.1), vec3(1.0, 0.5, 0.05), vec3(0.9, 0.9, 0.1), vec3(0.1, 0.9, 0.1),
                                       vec3(0.15, 0.3, 1.0), vec3(1.0), vec3(1.0, 0.1, 1.0));
            // (self-lit: the colour as it is, whatever the light - cube.frag's emissive branch; darker
            //  toward the inside of the crown so the tree keeps a shape)
            vColor = kc[dbg - 1u] * 0.55 * (mat0 == 0 ? 0.5 : inner_k);
            vEmissive = vec4(0.0, 0.0, 0.0, 1.0);
            vTexParams = vec4(-1.0, -1.0, 1.0, 0.0);
        }
    }
    vVegInfo = vec4(fd, ((ve & 0x80000000u) != 0u ? 1.0 : 0.0) + 2.0 * hide,
                    mat0 == 5 ? inNormal.y : rock_tag, I.rot_arch_phase.z);
    if (rock_tag < -0.5) {      // object-space surface point + the instance transform (per-pixel detail)
        vObjectPos    = Pl;
        vShellBase    = I.pos_scale.xyz;
        vObjectNormal = vec3(s, ysq, I.rot_arch_phase.x);
    }
}
