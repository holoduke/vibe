#version 460
// Small-object shadow map (flowers, ferns, scatter rocks). Same instance
// layout, placement, distance fade and wind sway as scatter.vert, depth-only
// from the sun, so the shadows match exactly what the colour pass draws.
// Only instances within `radius` of the camera are kept; the rest collapse.
layout(location = 0) in vec3 inPos;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inPosScale;
layout(location = 4) in vec4 inRotTint;
layout(push_constant) uniform PC {
    mat4 light_vp;
    vec4 cam;        // .xyz camera, .w radius
    vec4 p;          // .x wind time, .y plant (sway) flag, .z colour-pass draw distance, .w raymarched-terrain lift
    vec4 lamp;       // .w > 0: point-light map for a lantern at .xyz with range .w (fisheye, see scene_ubo.glsl)
} pc;
void main() {
    // Leaf blades (part 3) pack sway base + along-leaf coordinate in uv.y.
    float plant_sway = inUv.y;
    if (int(inUv.x + 0.5) == 8 || int(inUv.x + 0.5) == 10) plant_sway = fract(inUv.y * 32.0) / 0.98;        // grass blade: free tip
    else if (int(inUv.x + 0.5) >= 3) plant_sway = floor(inUv.y * 32.0) / 32.0 + 0.25 * fract(inUv.y * 32.0) / 0.98;
    vec3 base = inPosScale.xyz;
    float s = inPosScale.w;
    vec2 d = base.xz - pc.cam.xz;
    if (dot(d, d) > pc.cam.w * pc.cam.w || s < 0.05) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }
    // Distance fade (scatter.vert): shrink over the last 25 % of reach.
    float dist = distance(base, pc.cam.xyz);
    // Shadow-caster cut (the sun's two maps: lamp.w -1 = the 64 m map, -2 = the 16 m near map;
    // clutter_shadow.cpp sets it, VIBE_NO_SHADOW_CUT=1 leaves it 0). lamp.x = the mesh's box
    // diagonal at scale 1, .y = the least size kept (8 texels of this map, m), .z = from what
    // distance that size rule applies.
    if (pc.lamp.w < 0.0) {
        float diag = pc.lamp.x * s;
        bool cut = (diag < pc.lamp.y && dist >= pc.lamp.z) ||                       // under 8 texels
                   (diag <= 1.0 && dist >= 16.0 && diag <= 0.015 * dist);          // small and far
        // The 64 m map is not read where the near map has full weight (|ndc| < 0.80 / 4:
        // deferred_lighting.frag, terrain_rm_main_light.glsl): a caster whose whole shadow
        // falls there is drawn into the near map only. (32 m: kClutterHalf; + 2 texels of PCF
        // and the sway as margin.)
        if (pc.lamp.w > -1.5) {
            vec4 lc0 = pc.light_vp * vec4(base, 1.0);
            cut = cut || max(abs(lc0.x), abs(lc0.y)) + (diag + 0.1) / 32.0 + 0.002 < 0.2;      // (every point of it lies within diag of its base)
        }
        if (cut) {
            gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
            return;
        }
    }
    float max_d = max(pc.p.z, 10.0);
    float reach = max_d * clamp(s * 2.2 + 0.22, 0.22, 0.85);
    if (pc.p.y < 0.5 && inRotTint.x > 12.5) reach = max_d * 0.85;      // (scree: seen to the full range, scatter.vert)
    float fade = 1.0 - smoothstep(reach * 0.75, reach, dist);
    if (pc.p.y > 0.5 && pc.p.w > 0.5)   // ground-relief lift (scatter.vert)
        base.y += floor(inRotTint.x / 6.2831853) * 0.004 * (1.0 - smoothstep(10.0, 26.0, dist));
    if (fade < 0.03) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }
    float c = cos(inRotTint.x), sn = sin(inRotTint.x);
    mat3 R = mat3(vec3(c, 0, sn), vec3(0, 1, 0), vec3(-sn, 0, c));
    // Stones (not plants): the unit sphere, centred 0.30 above the base like
    // scatter.vert's shaped stone (close enough for a pebble's shadow).
    vec3 lp = pc.p.y > 0.5 ? inPos : vec3(0.0, 0.30, 0.0) + normalize(inPos);
    if (pc.p.y < 0.5 && inRotTint.x > 25.0) lp = inPos;                // (an angular scree mesh of its own: drawn as it is)
    vec3 world = R * (lp * s * fade) + base;
    if (pc.p.y > 0.5 && plant_sway > 0.0) {   // plant wind sway (scatter.vert)
        float t = pc.p.x;
        float ph = dot(base.xz, vec2(0.37, 0.23));
        vec2 wd = normalize(vec2(0.8, 0.45));
        float w = sin(t * 2.1 + ph) * 0.7 + sin(t * 4.7 + ph * 1.9) * 0.3 + 0.25;
        world.xz += wd * (w * 0.06 * s * plant_sway * plant_sway);
        world.y  -= abs(w) * 0.015 * s * plant_sway;
    }
    if (pc.lamp.w > 0.0) {
        // Equidistant fisheye about straight down, depth = distance / range.
        vec3 d = world - pc.lamp.xyz;
        float dist = length(d);
        float theta = acos(clamp(-d.y / max(dist, 1e-4), -1.0, 1.0));
        vec2 xy = normalize(d.xz + vec2(1e-6)) * (theta / 1.75) * 0.96;
        gl_Position = vec4(xy, clamp(dist / pc.lamp.w, 0.0, 1.0), 1.0);
        return;
    }
    gl_Position = pc.light_vp * vec4(world, 1.0);
}
