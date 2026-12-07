#version 460
#extension GL_GOOGLE_include_directive : require
#include "depth_conv.glsl"
// FX ribbons / billboards, premultiplied-alpha output (blend ONE,
// ONE_MINUS_SRC_ALPHA): alpha = 0 output is purely additive (glows).
//   pc.color.x = kind: 0 smoke trail, 1 glow beam (laser / afterburner),
//                      2 radial flash billboard
//   pc.color.y = global intensity, pc.color.z = time (s)

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vTint;
layout(location = 2) in vec2 vUv;
layout(location = 0) out vec4 outColor;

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
layout(set = 0, binding = 29) uniform sampler2D u_scene_depth;
// Light and fog from the froxel fog volume (post_fx.cpp; the setting particle_fog_light).
#include "fx_fog.glsl"

float h3(vec3 p) {
    p = fract(p * 0.3183099 + 0.1);
    p *= 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}
float vnoise(vec3 x) {
    vec3 i = floor(x), f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(h3(i), h3(i + vec3(1,0,0)), f.x),
                   mix(h3(i + vec3(0,1,0)), h3(i + vec3(1,1,0)), f.x), f.y),
               mix(mix(h3(i + vec3(0,0,1)), h3(i + vec3(1,0,1)), f.x),
                   mix(h3(i + vec3(0,1,1)), h3(i + vec3(1,1,1)), f.x), f.y), f.z);
}

void main() {
    int   kind  = int(pc.color.x + 0.5);
    float inten = pc.color.y;
    if (pc.color.w > 0.5) {
        // Mirrored draw (reflection in the water): keep it only where the
        // visible surface is the water plane, dimmed like a reflection and
        // broken up a little by the ripples.
        float zs = dz_std(texelFetch(u_scene_depth, ivec2(gl_FragCoord.xy), 0).r);
        if (zs >= 0.9999999) discard;
        vec2 suv = gl_FragCoord.xy * scene.viewport.zw;
        vec4 wp  = pc.prev_mvp * vec4(suv * 2.0 - 1.0, zs, 1.0);
        vec3 sp  = wp.xyz / wp.w;
        float sd = distance(sp, scene.camera_pos.xyz);
        if (abs(sp.y - scene.water_params.y) > 0.12 + 0.004 * sd) discard;
        float rip = 0.75 + 0.25 * sin(sp.x * 3.1 + pc.color.z * 1.7) * sin(sp.z * 2.7 - pc.color.z * 1.3);
        inten *= 0.55 * rip;
    }
    float time  = pc.color.z;
    if (kind == 0) {
        // Smoke / vapour trail: soft gaussian cross-section, broken up by
        // drifting noise so it reads as billowing vapour, lit by sun + sky.
        // The cross-section falls to nothing at the strip's border (it used to end there at a
        // tenth of its strength: on a trail hundreds of metres wide that drew an outline
        // against the sky). The border itself is eaten away by the noise - large billows,
        // smaller ones on them - so the edge of the smoke is a ragged cloud, not a line.
        float y2   = vUv.y * vUv.y;
        float prof = (1.0 - y2) * (1.0 - y2) * exp(-y2 * 1.1);
        vec3  q = vWorld * 0.22 + vec3(0.0, time * 0.25, time * 0.1);
        float n = vnoise(q * 0.21) * 0.45 + vnoise(q) * 0.36 + vnoise(q * 2.7) * 0.19;
        float a = vUv.x * prof * smoothstep(0.10, 0.85, n * 0.9 + 0.75 * prof);
        // Soft where it meets the ground or anything else: fades out over the last metres
        // in front of the surface behind it (a flat strip cut the terrain along a hard line).
        {
            float zs = dz_std(texelFetch(u_scene_depth, ivec2(gl_FragCoord.xy), 0).r);
            float d_scene = 0.05 / max(1.0 - zs, 1e-7), d_here = 0.05 / max(1.0 - dz_std(gl_FragCoord.z), 1e-7);
            a *= smoothstep(0.0, 3.0 + 0.03 * d_here, d_scene - d_here);
        }
        vec3 sun = scene.sun_color.rgb * scene.sun_color.a;
        // (the sun's visibility and the lamps' light from the fog volume; its own fog: fx_fog.glsl)
        float fvis; vec3 flocal;
        vec3 rdv = normalize(vWorld - scene.camera_pos.xyz);
        fxf_light(vWorld, rdv, fvis, flocal);
        vec3 lit = vTint * (sun * 0.75 * fvis + scene.sky_color.rgb * 0.55 + 0.05 + flocal * 0.75);
        a = clamp(a * inten, 0.0, 1.0);
        outColor = vec4(fxf_fog(lit * a, a, distance(vWorld, scene.camera_pos.xyz)), a);
    } else if (kind == 1) {
        // Glow beam: white-hot core + coloured halo, additive.
        float v = vUv.y;
        float core = exp(-v * v * 26.0);
        float halo = exp(-v * v * 3.0);
        // Strongly saturated tints (red AA tracers) keep a coloured core.
        vec3  corec = (vTint.g < 0.1) ? vec3(1.0, 0.35, 0.25) : vec3(1.0, 0.95, 1.0);
        vec3  c = vTint * (halo * 1.4) + corec * core * 3.2;
        outColor = vec4(c * vUv.x * inten, 0.0);
    } else if (kind == 9) {
        // A jet's afterburner (airfield.cpp airfield_jet_fx): a soft-edged translucent body with a
        // thin bright core, additive; capped so the glare pass takes only a little of it (the plain
        // glow beam's x3.2 core made a round ball of the whole plume).
        float v = vUv.y;
        float body = exp(-v * v * 3.2) * (1.0 - smoothstep(0.75, 1.0, abs(v)));
        float core = exp(-v * v * 28.0);
        vec3  c = vTint * body * 0.85 + mix(vTint, vec3(1.0, 0.95, 0.9), 0.55) * core * 0.75;
        outColor = vec4(min(c * vUv.x * inten, vec3(2.0)), 0.0);
    } else if (kind == 13) {
        // A puff of a jet's flame (airfield.cpp airfield_jet_fx): a round soft blob turned to the eye,
        // additive - the plume is a dense chain of them along the engine's axis, so it is a solid body from
        // every side (ribbons along the axis, seen from behind, turned edge-on and zig-zagged). vTint: the
        // colour times its strength; uv: the quad's corners. Hotter, whiter in its middle.
        float r2 = dot(vUv, vUv);
        float body = exp(-r2 * 3.0) * (1.0 - smoothstep(0.7, 1.0, sqrt(r2)));
        float core = exp(-r2 * 12.0);
        vec3  c = vTint * body + mix(vTint, vec3(length(vTint)) * vec3(1.0, 0.94, 0.86), 0.5) * core * 0.6;
        outColor = vec4(min(c * inten, vec3(3.0)), 0.0);
    } else if (kind == 16) {
        // A POWER LINE'S WIRE (places/power_lines.cpp power_lines_fx): a ribbon along the catenary, turned to the
        // eye, never narrower than a pixel and a quarter. vUv.x: the wire's true width over the ribbon's - what
        // of the pixels it covers is wire. Weathered aluminium in the sun and the sky's light; the haze of its own
        // distance. So a wire far off is a faint, even line and not a row of dots that crawl.
        vec3  sun = scene.sun_color.rgb * scene.sun_color.a;
        float fvis; vec3 flocal;
        fxf_light(vWorld, normalize(vWorld - scene.camera_pos.xyz), fvis, flocal);
        float rnd = 0.62 + 0.38 * (1.0 - vUv.y * vUv.y);          // (a round wire: darker toward its edges)
        vec3  lit = vTint * rnd * (sun * (0.42 * fvis) + scene.sky_color.rgb * 0.22 + flocal * 0.5 + 0.012);      // (2026-12-07: sky 0.50 -> 0.22 - a far wire read as a pale grey band, lighter than the land behind it)
        // (a ribbon wider than the wire: a tent across it - no hard edge for the raster to break into dots -,
        //  twice as dense in the middle so that the whole carries what vUv.x says; a wire as wide as its ribbon: solid)
        float k = clamp(vUv.x, 0.0, 1.0);
        float a = min(1.0, k * mix(2.0 * (1.0 - abs(vUv.y)), 1.0, smoothstep(0.6, 1.0, k))) * inten;
        outColor = vec4(fxf_fog(lit * a, a, distance(vWorld, scene.camera_pos.xyz)), a);
    } else if (kind == 15) {
        // A BEAM OF LIGHT IN THE AIR (places/beach.cpp beach_party_fx: the beach bar's moving heads and washes):
        // a card along the lamp's cone, turned to the eye, additive. Soft across (no core line: it is lit haze,
        // not a laser), a little uneven along it as the haze drifts, and it fades out over the last decimetres in
        // front of whatever it meets - people, the floor, a post - and close to the eye, so it never shows an edge.
        float v = vUv.y;
        float body = exp(-v * v * 2.6) * (1.0 - smoothstep(0.6, 1.0, abs(v)));
        float haze = 0.72 + 0.56 * vnoise(vWorld * 1.3 + vec3(time * 0.22, -time * 0.1, time * 0.17));
        float zs = dz_std(texelFetch(u_scene_depth, ivec2(gl_FragCoord.xy), 0).r);
        float d_scene = 0.05 / max(1.0 - zs, 1e-7), d_here = 0.05 / max(1.0 - dz_std(gl_FragCoord.z), 1e-7);
        float soft = smoothstep(0.0, 0.6, d_scene - d_here) * smoothstep(0.3, 1.6, d_here);
        outColor = vec4(min(vTint * (body * haze * soft * vUv.x * inten), vec3(1.6)), 0.0);
    } else if (kind == 14 && vTint.z > 1.5 && vTint.z < 2.5) {
        // A splash at a fall's foot (water_spray.cpp, after the reference's splash sheets): a crown of white
        // water thrown up where the curtain plunges. vTint = (age 0..1, seed, 2), uv = (-1..1 across, 0..1
        // up). Its top bursts up fast and sinks back; the sheet tears into drops from the top down as it ages.
        float k = vTint.x, sd = vTint.y, x = vUv.x, y = vUv.y;
        float hx = (1.0 - x * x) * (0.5 + 0.5 * vnoise(vec3(x * 3.2, sd, 1.0)));
        float top = hx * smoothstep(0.0, 0.3, k) * (1.0 - 0.45 * smoothstep(0.45, 1.0, k));
        float body = 1.0 - smoothstep(top - 0.18, top + 0.02, y);
        float n = vnoise(vec3(x * 7.0, y * 6.0 - k * 3.0, sd)) * 0.6 + vnoise(vec3(x * 17.0, y * 14.0 - k * 6.0, sd + 4.0)) * 0.4;
        float keep = 0.75 - 0.55 * smoothstep(0.25, 1.0, k) - 0.25 * y / max(top, 0.05);      // (whole at the base, in drops higher and later)
        float a = body * smoothstep(0.42, 0.62, n + keep * 0.6) * (1.0 - smoothstep(0.6, 1.0, k)) * (1.0 - smoothstep(0.7, 1.0, abs(x)));
        {
            float zs = dz_std(texelFetch(u_scene_depth, ivec2(gl_FragCoord.xy), 0).r);
            float d_scene = 0.05 / max(1.0 - zs, 1e-7), d_here = 0.05 / max(1.0 - dz_std(gl_FragCoord.z), 1e-7);
            a *= smoothstep(0.0, 0.35, d_scene - d_here);
        }
        vec3 V = normalize(scene.camera_pos.xyz - vWorld);
        float mu = dot(-V, normalize(scene.sun_direction.xyz));
        float fvis; vec3 flocal;
        fxf_light(vWorld, -V, fvis, flocal);
        vec3 sun = scene.sun_color.rgb * scene.sun_color.a;
        vec3 lit = vec3(0.93, 0.96, 0.98) * (sun * (0.28 + 0.25 * max(mu, 0.0)) * fvis + scene.sky_color.rgb * 0.55 + flocal * 0.25 + 0.02);
        a = clamp(a * 0.85 * inten, 0.0, 1.0);
        outColor = vec4(fxf_fog(lit * a, a, distance(vWorld, scene.camera_pos.xyz)), a);
    } else if (kind == 14) {
        // A WATERFALL'S SHEET (water_spray.cpp water_fall_curtains, 2026-11-29 rebuilt): the falling water itself,
        // thrown off its lip at v0 = 2 m/s. vTint = (seconds since the lip - 0 on the roll-over, metres across,
        // 3 + 0.9 x the flow's angle / 2 pi), uv = (0..1 across, -0.3 .. 0 the roll-over on the water, 0..1 down).
        //  - the normal from the throw's curve: along it (v0 dir, -g t), across it the flow's side - smooth over
        //    the triangles, turned to the eye (the sheet is seen from both sides);
        //  - the pattern in the time since the lip (c = now - t: one parcel keeps its c as it falls, so the
        //    strands run down at the water's own speed and draw out as it speeds up), ropes across;
        //  - glassy green water for the first ~0.15 s over the lip, torn to white froth below; solid, ragged at
        //    its sides, rolling in over the water above the lip, sinking softly into the pool.
        const float v0 = 2.0;
        float tt = vTint.x, t = max(tt, 0.0), lat = vTint.y;      // (tt < 0 on the bend before the lip: the strands' clock, which keeps running there)
        float ang = (vTint.z - 3.0) / 0.9 * 6.2831853;
        vec3  D = vec3(cos(ang), 0.0, sin(ang)), S = vec3(-D.z, 0.0, D.x);
        vec3  T = normalize(D * v0 + vec3(0.0, -9.81 * t, 0.0));
        vec3  N = normalize(cross(S, T));
        vec3  V = normalize(scene.camera_pos.xyz - vWorld);
        float c = time - tt;
        float s1 = vnoise(vec3(lat * 3.6, c * 2.2, 0.0)), s2 = vnoise(vec3(lat * 10.0, c * 5.5, 3.0)), s3 = vnoise(vec3(lat * 26.0, c * 13.0, 7.0));
        float s4 = vnoise(vec3(lat * 64.0, c * 30.0, 11.0));      // (fine streaks: the sheet is never smooth)
        float st = s1 * 0.45 + s2 * 0.29 + s3 * 0.16 + s4 * 0.10;
        N = normalize(N + S * ((s2 - 0.5) * 0.5) + T * ((s3 - 0.5) * 0.25));
        if (dot(N, V) < 0.0) N = -N;
        float air = smoothstep(0.0, 0.14, t + (st - 0.5) * 0.10);           // (torn to air: 0 on the lip, 1 a seventh of a second down)
        // (white ropes with darker, glassier water between them - torn wider apart the further it falls)
        float rope = smoothstep(0.38 - 0.08 * air, 0.62, st);
        float white = air * mix(0.35, 1.0, rope);
        float x = min(vUv.x, 1.0 - vUv.x);
        float a = smoothstep(0.0, 0.05, x + (st - 0.5) * 0.05);               // (ragged sides)
        // (rolling in over the water - v = -0.1 per metre before the lip: fading in from 3 m, slowly at first, solid from
        //  0.6 m before it, the streaks ahead of the rest; solid before the lip - the clear water there showed what lies under the bend)
        { float fi = smoothstep(-0.3, -0.06, vUv.y + (st - 0.5) * 0.08); a *= fi * fi; }
        a *= mix(0.9, 1.0, air);
        {
            float zs = dz_std(texelFetch(u_scene_depth, ivec2(gl_FragCoord.xy), 0).r);
            float d_scene = 0.05 / max(1.0 - zs, 1e-7), d_here = 0.05 / max(1.0 - dz_std(gl_FragCoord.z), 1e-7);
            a *= mix(1.0, smoothstep(0.0, 0.25, d_scene - d_here), smoothstep(0.55, 0.85, vUv.y));      // (sinking into the pool only: higher up a rock just behind the sheet showed through it)
        }
        vec3  L = normalize(scene.sun_direction.xyz);
        float fvis; vec3 flocal;
        fxf_light(vWorld, -V, fvis, flocal);
        vec3  sun = scene.sun_color.rgb * scene.sun_color.a * fvis;
        float NL = dot(N, L);
        // the froth: as the water's own foam is lit (terrain_rm_main_water.glsl), a little sun through it from behind
        vec3  froth = mix(vec3(0.70, 0.75, 0.78), vec3(0.92, 0.94, 0.96), white) *
                      (sun * (max(NL, 0.0) * 0.85 + 0.12) * 0.62 + scene.sky_color.rgb * 0.45 * (0.65 + 0.35 * clamp(N.y, 0.0, 1.0)) + flocal * 0.3);
        froth += sun * 0.10 * max(-NL, 0.0) * pow(max(dot(-V, L), 0.0), 4.0);
        // the glassy water over the lip: its dark green body and the sky in it
        float NV = clamp(dot(N, V), 0.0, 1.0);
        float F = 0.04 + 0.96 * pow(1.0 - NV, 5.0);
        // (2026-11-29: it was a mirror here - Fresnel sky and a sharp sun - and where the sheet folds over a stone its
        //  normal turns edge-on to the eye and the mirror went chrome. Now lit as the froth is, a dark green body with
        //  only a little sky in it: no angle makes it a mirror.)
        vec3  glass = vec3(0.16, 0.27, 0.25) * (sun * (max(NL, 0.0) * 0.85 + 0.12) * 0.62 + scene.sky_color.rgb * 0.45 + flocal * 0.3)
                    + min(F, 0.25) * scene.sky_color.rgb * 0.3;
        // (the glassy water on the bend streams too: its ropes lighter, thin white lines along them - as the falling part)
        glass *= 0.75 + 0.55 * smoothstep(0.3, 0.7, st);
        glass += froth * 0.35 * smoothstep(0.62, 0.8, st);
        vec3  lit = mix(glass, froth, clamp(white + 0.15 * smoothstep(0.55, 0.8, st), 0.0, 1.0));
        lit *= 0.82 + 0.3 * s4;      // (the fine streaks in its light)
        a = clamp(a * inten, 0.0, 1.0);
        outColor = vec4(fxf_fog(lit * a, a, distance(vWorld, scene.camera_pos.xyz)), a);
        // (debug view VIBE_RM_SKIP=268435456: the sheet solid, red on the bend, green to blue down the fall)
        if ((int(scene.globe_info.w) & 268435456) != 0)
            outColor = vec4(vUv.y < 0.0 ? vec3(1.0, 0.0, 0.0) : mix(vec3(0.0, 1.0, 0.0), vec3(0.0, 0.0, 1.0), vUv.y), 1.0);
    } else if (kind == 6) {
        // Tyre mark (jeep.cpp): rubber laid on the road - a dark band lying on the ground,
        // soft at its edges, streaked along its length. uv = (strength, across).
        float edge = 1.0 - smoothstep(0.55, 1.0, abs(vUv.y));
        float streak = 0.70 + 0.30 * vnoise(vec3(vWorld.x * 7.0, vUv.y * 5.0, vWorld.z * 7.0));
        float a = clamp(vUv.x * edge * streak * inten, 0.0, 0.92);
        outColor = vec4(vec3(0.010, 0.010, 0.011) * a, a);
    } else if (kind == 4) {

        // Water droplet streak: a bright bead (droplets act as tiny lenses:
        // they show the sky and a sun glint), soft across, tapering back.
        float a = vUv.x * exp(-vUv.y * vUv.y * 3.5);
        vec3 sun = scene.sun_color.rgb * scene.sun_color.a;
        vec3 lit = sun * 0.30 + scene.sky_color.rgb * 0.55 + 0.02;
        a = clamp(a * inten, 0.0, 1.0) * 0.8;
        outColor = vec4(lit * a, a);
    } else if (kind == 5) {
        // Spray mist puff (uv in [-1,1]^2): soft ball eroded by noise so the
        // edge is ragged; forward-scattering white, lit by sun + sky.
        float r2 = dot(vUv, vUv);
        if (r2 > 1.0) discard;
        vec3  q = vWorld * 2.6 + vec3(vTint.z, -time * 1.3, vTint.z * 0.37);
        float n = vnoise(q) * 0.6 + vnoise(q * 2.9) * 0.4;
        float a = vTint.x * exp(-r2 * 2.4) * smoothstep(0.15, 0.7, n + 0.55 * (1.0 - r2));
        a *= 1.0 - smoothstep(0.7, 1.0, r2);
        vec3 sun = scene.sun_color.rgb * scene.sun_color.a;
        float fvis; vec3 flocal;
        fxf_light(vWorld, normalize(vWorld - scene.camera_pos.xyz), fvis, flocal);
        vec3 lit = vec3(0.95, 0.97, 1.0) * (sun * 0.20 * fvis + scene.sky_color.rgb * 0.42 + 0.02 + flocal * 0.2) * vTint.y;
        a = clamp(a * inten, 0.0, 1.0);
        outColor = vec4(fxf_fog(lit * a, a, distance(vWorld, scene.camera_pos.xyz)), a);
    } else if (kind == 8) {
        // Spray mist over a fall, a rock, a breaking crest (water_spray.cpp; uv in [-1,1]^2, tint =
        // alpha, brightness, seed): a soft thin sheet of droplets. It scatters the sun forward -
        // looking toward the sun through it, it glows (a Henyey-Greenstein lobe, g 0.6, with a
        // little back-scatter) - and the sky's light all round.
        float r2 = dot(vUv, vUv);
        if (r2 > 1.0) discard;
        vec3  q = vWorld * 1.7 + vec3(vTint.z, -time * 0.9, vTint.z * 0.61);
        float n = vnoise(q) * 0.55 + vnoise(q * 2.7) * 0.30 + vnoise(q * 6.3) * 0.15;
        float a = vTint.x * exp(-r2 * 2.0) * smoothstep(0.25, 0.75, n + 0.45 * (1.0 - r2));
        a *= 1.0 - smoothstep(0.75, 1.0, r2);
        vec3  rdv = normalize(vWorld - scene.camera_pos.xyz);
        float mu = dot(rdv, normalize(scene.sun_direction.xyz));
        float g = 0.6;
        float hg = (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * mu, 1.5) * 0.25 + 0.12;
        float fvis; vec3 flocal;
        fxf_light(vWorld, rdv, fvis, flocal);
        vec3 sun = scene.sun_color.rgb * scene.sun_color.a;
        vec3 lit = vec3(0.96, 0.98, 1.0) * (sun * hg * fvis + scene.sky_color.rgb * 0.40 + flocal * 0.2) * vTint.y;
        a = clamp(a * inten, 0.0, 1.0);
        outColor = vec4(fxf_fog(lit * a, a, distance(vWorld, scene.camera_pos.xyz)), a);
    } else if (kind == 7) {
        // Blood (npc_hits.cpp, drawn by fx.cpp; uv in [-1,1]^2). vTint.y says what it is: 0.5 a thin red
        // mist; 1 a flying droplet; 2 .. 9 a splat or pool lying on what it hit (2 + its stretch);
        // >= 10 the trail of a splat that ran down a wall (10 + length / width). vTint.x alpha, z seed
        // (+ how dry it is, in the fraction, for what lies).
        // 2026-12-01 ("low res ... like a fluid"): the droplets are lit spheres and what lies is a wet
        // liquid surface - its thickness as a bump (a meniscus round the edge), the sun's highlight and
        // the sky's reflection in it while it is wet, drying dull - instead of flat-shaded discs.
        vec3  V = normalize(scene.camera_pos.xyz - vWorld);
        vec3  L = normalize(scene.sun_direction.xyz);
        float fvis; vec3 flocal;
        fxf_light(vWorld, -V, fvis, flocal);
        vec3  sun = scene.sun_color.rgb * scene.sun_color.a;
        vec3  sunv = sun * fvis;
        // (the quad's own frame in the world from the screen derivatives: dP/du, dP/dv)
        vec3  dpx = dFdx(vWorld), dpy = dFdy(vWorld);
        vec2  dux = dFdx(vUv), duy = dFdy(vUv);
        float det = dux.x * duy.y - duy.x * dux.y;
        vec3  Tu = (dpx * duy.y - dpy * dux.y) / (abs(det) > 1e-12 ? det : 1e-12);
        vec3  Tv = (dpy * dux.x - dpx * duy.x) / (abs(det) > 1e-12 ? det : 1e-12);
        // the wet surface's light: a little diffuse body colour, a sharp sun highlight, the sky at grazing angles
        #define BLOOD_SHADE(N_, alb_, wet_) { \
            vec3  H_ = normalize(L + V); \
            float NL_ = max(dot(N_, L), 0.0), NV_ = clamp(dot(N_, V), 0.0, 1.0); \
            float F_ = 0.03 + 0.97 * pow(1.0 - NV_, 5.0); \
            float sp_ = pow(max(dot(N_, H_), 0.0), mix(24.0, 600.0, wet_)) * mix(0.2, 14.0, wet_); \
            lit = alb_ * (sunv * (NL_ * 0.75 + 0.08) + scene.sky_color.rgb * 0.40 + flocal * 0.6 + 0.02) \
                + (sunv * sp_ * NL_ + scene.sky_color.rgb * F_ * 0.55 + flocal * F_ * 0.3) * wet_; }
        vec3 lit = vec3(0.0);
        if (vTint.y >= 2.0) {
            float seed = floor(vTint.z), dry = fract(vTint.z);
            vec2  p = vUv;
            float m, rim = 0.0, n;
            if (vTint.y >= 10.0) {
                // A TRAIL down a wall: a thin line, wavering, a bead where it stopped (+u)
                float k = vTint.y - 10.0;                       // (half length / half width)
                float uw = p.x * k;                             // (along, in widths; 0 at the middle)
                n = vnoise(vec3(uw * 0.35, seed, 1.0));
                float endw = k - 1.0;                           // (the bead's middle, in widths)
                float w = (0.45 + 0.25 * n) * (0.75 + 0.25 * smoothstep(-k, endw, uw));
                float line = (uw < endw) ? 1.0 - smoothstep(w * 0.7, w, abs(p.y + (n - 0.5) * 0.25)) : 0.0;
                float bead = 1.0 - smoothstep(0.75, 0.98, length(vec2(uw - endw, p.y)));
                m = max(line, bead);
                rim = 1.0 - smoothstep(0.2, 0.6, m);
            } else {
                // A SPLAT (2026-11-28, "more realistic blood spatters"): the quad is drawn out along the
                // way the drop was going (fx.cpp: y = 2 + that stretch). A slanting drop leaves a
                // teardrop - the round body where it struck, a tail that tapers the way it went (+u) -
                // and droplets thrown round it; a straight one a round splash with a crown of droplets.
                float stretch = vTint.y - 2.0;
                float tail_k = smoothstep(1.3, 2.6, stretch);
                n = vnoise(vec3(p * 3.1, seed)) * 0.6 + vnoise(vec3(p * 8.3, seed + 3.0)) * 0.4;
                float fine = vnoise(vec3(p * 23.0, seed + 7.0));
                vec2  q = p - vec2(-0.28 * tail_k, 0.0);
                float br = length(q) / 0.6 + (n - 0.5) * 0.35 + (fine - 0.5) * 0.05;     // (the body: 1 at its edge)
                float aa = max(fwidth(br), 1e-4);
                float body = 1.0 - smoothstep(1.0 - aa * 1.5, 1.0, br);
                float w = 0.30 * clamp(1.0 - (p.x + 0.05) / 0.95, 0.0, 1.0) * tail_k;
                float ty = abs(p.y + (n - 0.5) * 0.06);
                float tail = p.x > -0.1 ? 1.0 - smoothstep(w - max(fwidth(ty), 1e-4) * 1.5, w, ty) : 0.0;
                // the droplets: in a 6 x 6 grid over the quad, one in a cell now and then, outside the body
                vec2  gc = floor((p * 0.5 + 0.5) * 6.0);
                float hh = fract(sin(dot(gc + seed, vec2(12.9898, 78.233))) * 43758.5453);
                vec2  cc = (gc + 0.25 + 0.5 * vec2(fract(hh * 7.1), fract(hh * 13.7))) / 6.0 * 2.0 - 1.0;
                float sr = 0.025 + 0.05 * fract(hh * 31.3);
                float ds = length(p - cc);
                float sat = (hh < 0.30 && br > 1.05) ? 1.0 - smoothstep(sr - max(fwidth(ds), 1e-4) * 1.5, sr, ds) : 0.0;
                m = max(max(body, tail), sat);
                rim = smoothstep(0.65, 0.97, br) * body;
            }
            // the surface: the plane, bent by the liquid's thickness (a bead's height ~6 % of its
            // radius in the middle, falling to nothing at the edge: the meniscus catches the light)
            vec3  Np = normalize(cross(dpx, dpy));
            if (dot(Np, V) < 0.0) Np = -Np;
            float wet = 1.0 - smoothstep(0.05, 0.9, dry);
            float hw = (m * m * (3.0 - 2.0 * m)) * 0.06 * min(length(Tu), length(Tv)) * (0.3 + 0.7 * wet);
            vec3  R1 = cross(dpy, Np), R2 = cross(Np, dpx);
            float dd = dot(dpx, R1);
            vec3  sg = sign(dd) * (dFdx(hw) * R1 + dFdy(hw) * R2);
            vec3  N = normalize(abs(dd) * Np - sg);
            if (m < 0.01) discard;                              // (after the derivatives: they need the whole pixel quad)
            vec3  fresh = vec3(0.30, 0.008, 0.007), dried = vec3(0.10, 0.022, 0.016);
            vec3  alb = mix(fresh, dried, smoothstep(0.0, 1.0, dry)) * (1.0 - 0.45 * rim) * (0.85 + 0.3 * n);
            BLOOD_SHADE(N, alb, wet)
            float a = clamp(vTint.x * m * inten, 0.0, 1.0);
            outColor = vec4(fxf_fog(lit * a, a, distance(vWorld, scene.camera_pos.xyz)), a);
        } else if (vTint.y > 0.75) {
            // A DROPLET: a sphere (an ellipsoid when drawn out along its motion), its normal from where on the
            // quad this is; red light through it from the sun behind; a sharp edge, smoothed over one pixel.
            float r2 = dot(vUv, vUv);
            float r = sqrt(r2);
            float aa = max(fwidth(r), 1e-4);
            if (r > 1.0 + aa) discard;
            vec3  nu = normalize(Tu), nv = normalize(Tv);
            vec3  N = normalize(vUv.x * nu + vUv.y * nv + sqrt(max(1.0 - r2, 0.0)) * V);
            vec3  alb = vec3(0.26, 0.006, 0.005);
            BLOOD_SHADE(N, alb, 1.0)
            lit += sunv * vec3(0.55, 0.03, 0.02) * pow(max(dot(-V, L), 0.0), 6.0) * (1.0 - r2);      // (the sun through it)
            float a = clamp(vTint.x * (1.0 - smoothstep(1.0 - aa, 1.0 + aa, r)) * inten, 0.0, 1.0);
            outColor = vec4(fxf_fog(lit * a, a, distance(vWorld, scene.camera_pos.xyz)), a);
        } else {
            // the mist: a soft disc with a ragged edge
            float r2 = dot(vUv, vUv);
            if (r2 > 1.0) discard;
            float n = vnoise(vec3(vUv * 2.3, vTint.z)) * 0.6 + vnoise(vec3(vUv * 6.1, vTint.z + 3.0)) * 0.4;
            float a = vTint.x * (1.0 - smoothstep(0.30, 1.0, r2 + (n - 0.5) * 0.7));
            lit = vec3(0.34, 0.008, 0.006) * (sunv * 0.55 + scene.sky_color.rgb * 0.45 + flocal * 0.5 + 0.03);
            a = clamp(a * inten, 0.0, 1.0);
            outColor = vec4(fxf_fog(lit * a, a, distance(vWorld, scene.camera_pos.xyz)), a);
        }
        #undef BLOOD_SHADE
    } else if (kind == 3) {
        // Cloth flag: flat normal from screen derivatives, two-sided
        // Lambert + sun shining THROUGH the cloth when back-lit (thin
        // fabric translucency) + sky fill. Procedural heraldry.
        vec3 Nf = normalize(cross(dFdx(vWorld), dFdy(vWorld)));
        vec3 V  = normalize(scene.camera_pos.xyz - vWorld);
        if (dot(Nf, V) < 0.0) Nf = -Nf;
        vec3 L  = normalize(scene.sun_direction.xyz);
        float ndl = dot(Nf, L);
        vec3 sun = scene.sun_color.rgb * scene.sun_color.a;
        int design = int(vTint.x + 0.5);
        vec2 uv = vUv;
        vec3 base, accent;
        if (design == 0) { base = vec3(0.42, 0.03, 0.03); accent = vec3(0.85, 0.62, 0.12); }
        else             { base = vec3(0.04, 0.10, 0.36); accent = vec3(0.86, 0.84, 0.78); }
        vec3 alb = base;
        if (design == 2) {
            // Parachute canopy: alternating orange / off-white gores, darker
            // seams along the radial tapes and the hem (uv.x = gore, uv.y = crown->skirt).
            float gore = fract(uv.x * 8.0);
            alb = mix(vec3(0.80, 0.78, 0.72), vec3(0.85, 0.30, 0.05), step(0.5, gore));
            float seam = 1.0 - smoothstep(0.0, 0.035, min(fract(uv.x * 16.0), 1.0 - fract(uv.x * 16.0)));
            alb *= 1.0 - 0.35 * seam;
            alb *= 1.0 - 0.3 * smoothstep(0.94, 1.0, uv.y);
            alb *= 1.0 - 0.35 * (1.0 - smoothstep(0.0, 0.03, uv.y));      // vent band
            // Inside of the canopy (seen from below): shaded, cloth lit from behind.
            if (!gl_FrontFacing) alb *= 0.62;
            base = alb;
        } else if (design == 3) {
            alb = vec3(0.10, 0.09, 0.08);          // suspension line
        } else if (design == 0) {
            // Gold cross (Nordic offset) + fly-end swallowtail fringe.
            float cx = step(abs(uv.x - 0.36), 0.07), cy = step(abs(uv.y - 0.5), 0.09);
            alb = mix(alb, accent, max(cx, cy));
        } else {
            // Bend + diamond charge.
            float bend = step(abs((uv.x - uv.y * 1.6) + 0.3), 0.12);
            float dia  = step(abs(uv.x - 0.6) * 1.6 + abs(uv.y - 0.5), 0.22);
            alb = mix(alb, accent, max(bend, dia));
        }
        // Woven-fabric grain + soft dirt toward the fly end.
        float weave = 0.9 + 0.1 * sin(uv.x * 420.0) * sin(uv.y * 260.0);
        alb *= weave * (design >= 2 ? 1.0 : mix(1.0, 0.8, uv.x * uv.x));
        vec3 lit = alb * (sun * max(ndl, 0.0) * 1.05 +
                          sun * max(-ndl, 0.0) * 0.45 * (0.6 + 0.4 * base) +   // translucency
                          scene.sky_color.rgb * 0.45 + 0.03);
        outColor = vec4(lit, 1.0);
    } else {
        // Radial flash billboard (uv in [-1,1]^2), additive.
        float r2 = dot(vUv, vUv);
        float f = (exp(-r2 * 5.0) + 0.35 * exp(-r2 * 1.4)) * (1.0 - smoothstep(0.55, 1.0, sqrt(r2)));
        outColor = vec4(vTint * f * inten, 0.0);
    }
}
