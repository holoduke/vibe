#version 460
#extension GL_GOOGLE_include_directive : require
#include "depth_conv.glsl"

// Skinned characters (the soldier: the local body, other players, the fallen). The rest-pose
// mesh and its bone indices / weights are static buffers; the pose is a palette of 3x4 matrices
// (model space, rest -> posed) in one storage buffer, written once a frame for every drawn
// character (player_body.cpp: body_push_pose). pc.grass_params.y = this character's first row;
// .z = 1 + its first row of the frame before (0 = none): where the vertex was, for the motion vector.
// Same outputs as cube.vert: the fragment shaders do not know the difference.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
// Second stream, packed as floats in a Vertex: (bone0, bone1, bone2), (bone3, weight0, weight1), (weight2, weight3)
layout(location = 3) in vec3 inSkinA;
layout(location = 4) in vec3 inSkinB;
layout(location = 5) in vec2 inSkinC;

layout(push_constant) uniform PC {
    mat4 mvp;
    mat4 model;
    mat4 prev_mvp;
    vec4 color;
    vec4 emissive;
    vec4 tex_params;
    vec4 grass_params;
} pc;

#include "scene_ubo.glsl"

layout(set = 0, binding = 33, std430) readonly buffer BonePalette {
    vec4 bone_rows[];          // three rows per bone
};
// THE FACE SHAPES (2026-12-07; people/face_morph.cpp, face_morph.comp): per vertex of a shaped full-detail head three
// vec4 - position delta, normal delta, last frame's position delta - from pc.grass_params.w - 1 (0: not shaped).
layout(set = 0, binding = 77, std430) readonly buffer FaceMorph {
    vec4 face_morph[];
};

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

void main() {
    const int base = int(pc.grass_params.y + 0.5);
    const float bone[4] = float[4](inSkinA.x, inSkinA.y, inSkinA.z, inSkinB.x);
    const float weight[4] = float[4](inSkinB.y, inSkinB.z, inSkinC.x, inSkinC.y);
    vec4 rest = vec4(inPosition, 1.0);
    vec3 rest_n = inNormal;
    // (inside the mouth: the normal is stored 1 + 4 c long, c how deep - make_people.py mouth_cavity; carried to people.glsl
    //  as vObjectNormal's length - its other readers normalise it)
    const float cavity = clamp((length(inNormal) - 1.0) * 0.25, 0.0, 1.0);
    vec4 rest_prev = rest;          // (last frame's rest pose: a shaped face moved in it - the motion vectors)
    int fm = int(pc.grass_params.w + 0.5) - 1;
    // A SHAPED METAHUMAN'S FACIAL HAIR (2026-12-08, stage 5; state/face_morph.h "FACIAL HAIR"): pc.grass_params.w =
    // 2^22 + region + 16 x table. The table (at the buffer's start, as u32) holds the hair file's first facial-hair vertex,
    // then per such vertex the two head vertices it follows and how far (engine/face_morph_data.h FaceBind): it takes the
    // head's deltas there, from the head's region of this frame (kBindVec4 + region x kMaxVerts x 3 - keep in step).
    uint fh = 0xFFFFFFFFu;
    if (pc.grass_params.w > 4194303.5) {
        const uint v = uint(pc.grass_params.w - 4194304.0 + 0.5), tb = v >> 4u;
        const uint first = floatBitsToUint(face_morph[tb >> 2u][tb & 3u]);
        fm = -1;
        if (uint(gl_VertexIndex) >= first) {
            const uint e = tb + 1u + uint(gl_VertexIndex) - first;
            fh = floatBitsToUint(face_morph[e >> 2u][e & 3u]);
            if (fh != 0xFFFFFFFFu) fm = 65536 + int(v & 15u) * (12288 * 3);
        }
    }
    if (fm >= 0 && fh != 0xFFFFFFFFu) {
        // a card: mix(its own skin vertex's delta, its root's) - the normal stays (the cards are lit by the head's shell)
        const int b0 = fm + int(fh & 16383u) * 3, b1 = fm + int((fh >> 14u) & 16383u) * 3;
        const float t = float(fh >> 28u) / 15.0;
        rest.xyz += mix(face_morph[b0].xyz, face_morph[b1].xyz, t);
        rest_prev.xyz += mix(face_morph[b0 + 2].xyz, face_morph[b1 + 2].xyz, t);
    } else if (fm >= 0) {
        // a shaped face: its deltas, in the drawn mesh's metres (face_morph.comp), then skinned as everything else.
        // The hand-made pushes below are left out for it: the shapes have the expression.
        const int b = fm + gl_VertexIndex * 3;
        rest.xyz += face_morph[b].xyz;
        rest_n += face_morph[b + 1].xyz;
        rest_prev.xyz += face_morph[b + 2].xyz;
    }
    // (The two reshapings below are written in the MODEL's metres - make_people.py's. The mesh
    //  is drawn at the soldier's scale, player_body.cpp body_scale_ = the player's eye height /
    //  the model's = 0.904: into the model's metres here, back after them. Keep in step.)
    const float kBodyScale = 0.904;
    rest.xyz /= kBodyScale;
    // (A woman's build was the men's outfits reshaped here until 2026-11-30; women are bodies of
    //  their own now, on joints of their own - make_people.py BUILDS, player_body.cpp body_push_pose.)
    // THE FACE'S EXPRESSION (2026-11-29; pc.grass_params.x negative: npc_world.cpp face_toward packs
    // it). The mouth, the cheeks and the brows' inner ends, reshaped in the head's rest pose round
    // landmarks every face shares (make_people.py puts all heads on one neck; metres, y up, the
    // face toward -z): the mouth's corners at (+-0.027, 1.699, -0.158), the cheeks, the wings of
    // the nose, the upper lip, the brows' inner ends at (+-0.014, 1.795, -0.165). Each is a soft
    // push that dies away within two or three centimetres. Jaw, lids and brows' height are bones.
    if (fm < 0 && pc.grass_params.x < -0.5 && rest.y > 1.62 && rest.y < 1.86 && rest.z < -0.085) {
        float v = -pc.grass_params.x - 1.0;
        float f0 = mod(v, 64.0), f1 = mod(floor(v / 64.0), 64.0), f2 = mod(floor(v / 4096.0), 64.0), f3 = floor(v / 262144.0);
        float smile = f0 / 31.5 - 1.0, wide = f1 / 31.5 - 1.0, furrow = f2 / 31.5 - 1.0;
        float cheek = mod(f3, 8.0) / 7.0, nose = floor(f3 / 8.0) / 7.0;
        float sx = rest.x < 0.0 ? -1.0 : 1.0, ax = abs(rest.x);
        vec3 q = vec3(ax, rest.y, rest.z), d = vec3(0.0);                 // (d.x: outward)
        {   // the mouth's corners: up and back for a smile, down for its opposite; out or in
            vec3 c = q - vec3(0.027, 1.699, -0.158);
            float g = exp(-dot(c, c) / (0.021 * 0.021));
            d += g * vec3(0.0055 * max(smile, 0.0) + 0.0075 * wide, 0.0095 * max(smile, 0.0) + 0.0075 * min(smile, 0.0), 0.0045 * abs(smile) - 0.0030 * min(wide, 0.0));
            // pursed: the lips' middle comes forward
            vec3 m = q - vec3(0.0, 1.699, -0.169);
            d.z -= exp(-dot(m, m) / (0.016 * 0.016)) * 0.0045 * max(-wide, 0.0);
        }
        {   // the cheeks: lifted (and the lower lid with them)
            vec3 c = q - vec3(0.047, 1.742, -0.150);
            d += exp(-dot(c, c) / (0.026 * 0.026)) * cheek * vec3(0.0015, 0.0060, -0.0030);
        }
        {   // the nose's wings and the upper lip: drawn up
            vec3 c = q - vec3(0.016, 1.741, -0.168);
            d.y += exp(-dot(c, c) / (0.015 * 0.015)) * nose * 0.0045;
            vec3 u = q - vec3(0.0, 1.709, -0.172);
            d.y += exp(-dot(u, u) / (0.018 * 0.018)) * nose * 0.0040;
        }
        {   // the brows' inner ends: down and together (anger), or up (worry, grief)
            vec3 c = q - vec3(0.014, 1.795, -0.165);
            float g = exp(-dot(c, c) / (0.017 * 0.017));
            d += g * vec3(-0.0055 * max(furrow, 0.0), -0.0080 * max(furrow, 0.0) - 0.0090 * min(furrow, 0.0), 0.0);
        }
        rest.xyz += vec3(sx * d.x, d.y, d.z);
    }
    // PEOPLE2-3: HAIR CARDS LIT AS ONE HEAD OF HAIR (2026-12-07, round two: "dark gaps at the crown between the card
    // layers, streaky hair"). A card's own normal is a flat triangle's at any angle to the head - each card, each layer
    // a tone of its own, the ones seen from behind facing INTO the head (nearly black: the drawn side is not turned),
    // and the strand highlight a different band on every card. The normal a card is lit with is now mostly the head's
    // shell's: out from the skull (an ellipsoid round the head's rest place, model metres - the heads all sit on one
    // neck, make_people.py) and, for long hair below it, out from an upright line down the back - a fifth of the card's
    // own left in for some variation. Region 5 (u in 20..24); VIBE_OLD_PEOPLE_LIGHT=1 (people_info.y 0.25): as before.
    // (2026-12-08: a MetaHuman's hair cards too - region 20, people.glsl people_mh_surface; its head is on the soldier's scale)
    const bool mh_hair = inUv.x >= 80.0 && inUv.x < 84.0;
    if (((inUv.x >= 20.0 && inUv.x < 24.0) || mh_hair) && scene.people_info.y < 0.125) {
        const vec3  q = rest.xyz;                                         // (model metres here)
        const vec3  c = vec3(0.0, clamp(q.y, 1.30, 1.775), -0.045);
        const vec3  e = (q - c) / vec3(0.095 * 0.095, 0.11 * 0.11, 0.11 * 0.11);
        if (dot(e, e) > 1e-8) {
            const vec3 shell = normalize(e);
            rest_n = normalize(mix(dot(rest_n, shell) < 0.0 ? -rest_n : rest_n, shell, 0.8));
        }
    }
    rest.xyz *= kBodyScale;
    if (fm < 0) rest_prev = rest;
    vec3 p = vec3(0.0), n = vec3(0.0);
    for (int k = 0; k < 4; ++k) {

        const float w = weight[k];
        if (w <= 0.0) continue;
        const int r = base + int(bone[k] + 0.5) * 3;
        const vec4 r0 = bone_rows[r], r1 = bone_rows[r + 1], r2 = bone_rows[r + 2];
        p += vec3(dot(r0, rest), dot(r1, rest), dot(r2, rest)) * w;
        n += vec3(dot(r0.xyz, rest_n), dot(r1.xyz, rest_n), dot(r2.xyz, rest_n)) * w;
    }
    n = normalize(n);
    // The same vertex in last frame's pose: a moving arm has motion of its own, not only the body's.
    vec3 p_prev = p;
    if (pc.grass_params.z > 0.5) {
        const int pbase = int(pc.grass_params.z - 0.5);
        p_prev = vec3(0.0);
        for (int k = 0; k < 4; ++k) {
            const float w = weight[k];
            if (w <= 0.0) continue;
            const int r = pbase + int(bone[k] + 0.5) * 3;
            p_prev += vec3(dot(bone_rows[r], rest_prev), dot(bone_rows[r + 1], rest_prev), dot(bone_rows[r + 2], rest_prev)) * w;
        }
    }

    gl_Position = pc.mvp * vec4(p, 1.0);
    const vec4 wp = pc.model * vec4(p, 1.0);
    vWorldPos = wp.xyz;
    vShellBase = wp.xyz;
    vNormal = mat3(pc.model) * n;
    vColor = pc.color.rgb;
    vEmissive = pc.emissive;
    vUv = inUv;
    vTexParams = pc.tex_params;
    vObjectPos = p;
    vObjectNormal = n * (1.0 + 4.0 * cavity);
    vVegInfo = vec4(0.0);
    vPrevClip = pc.prev_mvp * vec4(p_prev, 1.0);
}
