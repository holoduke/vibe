#version 460
#extension GL_GOOGLE_include_directive : require
#include "depth_conv.glsl"
// A far mesh-part group's card, colour pass (vk_engine/part_impostor.cpp; part_imp.glsl): writes
// what cube.frag writes for a mesh part - the G-buffer (albedo + material, normal + roughness), the
// motion, and a plain lit colour for the forward path - from the baked atlas. Self-lit texels
// (lamps, lit windows at night) are material 5 with their light in the colour, as cube.frag does.
// The depth is the baked surface's. The cards are drawn in the colour pass only (with depth write,
// LESS_OR_EQUAL), not in the depth pre-pass: one computation of that depth, so no pre-pass / colour
// pass pair that must agree to the bit (what made the far tree cards drop pixels).
#ifdef VIBE_REVZ
layout(depth_less) out float gl_FragDepth;
#else
layout(depth_greater) out float gl_FragDepth;
#endif
layout(location = 0) in vec3 vWorldPos;
layout(location = 1) flat in vec4 vCR;
layout(location = 2) flat in vec4 vInfo;
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outMotion;
layout(location = 2) out vec4 outGBuffer0;
layout(location = 3) out vec4 outGBuffer1;
#include "scene_ubo.glsl"
#include "part_imp.glsl"
#include "interior_window.glsl"
layout(push_constant) uniform PC {
    mat4 vp;
    mat4 prev_vp;
    vec4 cam;          // xyz the eye, w how much it is night
    vec4 params;       // x the frame (dither)
} pc;

vec2 octa_encode(vec3 n) {                       // (cube.frag's)
    n /= (abs(n.x) + abs(n.y) + abs(n.z));
    vec2 e = (n.z >= 0.0) ? n.xy : ((1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0));
    return e * 0.5 + 0.5;
}
float pi_hash(vec3 p) { return fract(sin(dot(p, vec3(12.9898, 78.233, 37.719))) * 43758.5453); }

void main() {
    gl_FragDepth = gl_FragCoord.z;
    if (pi_dither_out(vInfo.w, uint(pc.params.x))) discard;
    float px = max(length(dFdx(vWorldPos)), length(dFdy(vWorldPos)));
    vec3 col, nrm, surf; float kind;
    if (!pi_sample(vWorldPos, pc.cam.xyz, vCR, vInfo, px, col, nrm, kind, surf)) discard;
    precise vec4 sc = pc.vp * vec4(surf, 1.0);
    precise float z = sc.z / sc.w;
    gl_FragDepth = dz_farther(gl_FragCoord.z, z);

    // Motion: the group stands still.
    {
        vec2 cur = gl_FragCoord.xy * scene.viewport.zw;
        vec4 pcl = pc.prev_vp * vec4(surf, 1.0);
        outMotion = pcl.w > 0.0 ? (cur - (pcl.xy / pcl.w * 0.5 + 0.5)) - scene.restir_params.zw : vec2(0.0);
    }
    float night = pc.cam.w;
    // The kind: 0 plain, 1/4 window pane, 2/4 a light lit at night, 3/4 a PICTURE lit at night, 1 self-lit always (blended
    // at the edges). By day a part lit at night shows as the mesh shows it (castle_mesh.cpp): its light at 0.12, its own
    // colour - a sign's picture - at 0.45. Until 2026-12-12 the card had one kind for both and showed a picture at 0.12:
    // a self-lit sign (the shopping centre's 17 m pylon) went dark by day where its card took over.
    vec3 e = vec3(0.0);
    float rough = 0.8;
    if (kind > 0.875) e = col * 8.0;
    else if (kind > 0.625) e = col * 8.0 * mix(0.45, 1.0, night);
    else if (kind > 0.375) e = col * 8.0 * mix(0.12, 1.0, night);
    else if (kind > 0.125) {
        // A window with a room behind it (the tower's panes, material -7: interior_window.glsl draws
        // the room and the glass over it, self-lit): what it gives from afar - the rooms' average
        // (interior_window_room_mean, the same the mesh fades to), the sky mirrored by the angle.
        vec3  V = normalize(pc.cam.xyz - surf);
        // (the glass and what it mirrors as the mesh has them: interior_window.glsl iw_glass)
        e = iw_glass(interior_window_room_mean(night, nrm), -V, nrm, night, 0.0) + 1e-4;
    }
    // (VIBE_PART_IMP_DEBUG=1: the baked colour unlit, 2: the normal, 3: the sun on the normal)
    if (pc.params.y > 0.5) e = pc.params.y > 2.5 ? vec3(max(dot(nrm, normalize(scene.sun_direction.xyz)), 0.0) * 0.8 + 0.05)
                             : pc.params.y > 1.5 ? nrm * 0.5 + 0.5 : col + 1e-4;
    if (dot(e, e) > 0.0) {
        outColor = vec4(e, 1.0);
        outGBuffer0 = vec4(clamp(e, vec3(0.0), vec3(1.0)), 5.0 / 255.0);
        outGBuffer1 = vec4(octa_encode(nrm), 1.0, 0.0);
        return;
    }
    vec3 L = normalize(scene.sun_direction.xyz);
    outColor = vec4(col * (scene.sun_color.rgb * scene.sun_color.a * max(dot(nrm, L), 0.0) +
                           scene.sky_color.rgb * 0.35 * (0.5 + 0.5 * nrm.y)), 1.0);
    outGBuffer0 = vec4(clamp(col, vec3(0.0), vec3(1.0)), 1.0 / 255.0);
    // (.a 1/3: "solid vegetation" to the lighting - lit as a solid surface, but its shadow and
    //  ambient rays start well outside it, as a far tree card's do: the card's surface lies within a
    //  texel of the parts' own surface, which the ray-tracing structure still holds, and rays from
    //  there hit the parts they were baked from - the cards came out in shadow)
    outGBuffer1 = vec4(octa_encode(nrm), rough, 0.3333);
}
