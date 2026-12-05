#version 460
#include "depth_conv.glsl"
// Glass (fx.cpp render_fx, "glass"; glass.cpp): window panes and windscreens, the pieces of a
// broken pane, and the lenses of the weapons' sights - drawn after the lighting.
//
// What is seen THROUGH the pane is the lit scene behind it, read from a copy of the frame made
// just before (u_scene_copy) - bent as the pane bends it (the line of sight is displaced
// sideways, more the flatter one looks along the glass), tinted by the glass it passed
// through. What is seen ON the pane is the sky and the ground mirrored in it, little head-on
// (4 %) and nearly all at a grazing angle (Fresnel), and the sun's glint.
//
// (It was a pattern of opaque dots - cube.frag - which neither upscaler blended: the panes
// boiled, and the monitors behind them flickered.)
//
// pc.emissive.w says what is drawn:
//   0  a pane (a static-mesh part with material -3)
//   1  a shard: a flying piece of a broken pane (uv = its corners (0,0) (1,0) (0,1); color.a = how much is left of it)
//   2  a lens of a sight on a held weapon. Positions are RELATIVE TO THE EYE here (the weapon is
//      drawn that way: props.cpp draw_viewmodel), prev_mvp takes them to clip space.
//      emissive.xyz = the lens's centre, tex_params = its axis (xyz) and radius (w),
//      grass_params = (aiming 0..1, magnification when aiming, reticle 0/1, 0)
// A cracked or broken pane has its own shader: glass_pane.frag.

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec2 vUv;
layout(location = 0) out vec4 outColor;

layout(push_constant) uniform PC {
    mat4 mvp;
    mat4 model;
    mat4 prev_mvp;      // here: the view-projection (world -> clip)
    vec4 color;         // rgb: the glass's own tint (dark = clear), a: a shard's size left
    vec4 emissive;      // w: what is drawn (above)
    vec4 tex_params;
    vec4 grass_params;
} pc;

#include "scene_ubo.glsl"

layout(set = 0, binding = 29) uniform sampler2D u_scene_depth;
#ifdef LENS_HR
// (glass_lens_hr.frag.spv, 2026-12-01, "make the aim visor sharp": the lenses drawn AFTER the
//  upscaler, at the output's resolution - glass.cpp glass_draw_lenses_hr. What is seen through
//  is then a copy of the upscaled picture, the reticle is drawn at full resolution, and the
//  upscaler never sees the magnified view, whose motion it could not follow.)
layout(set = 1, binding = 0) uniform sampler2D u_scene_copy;
#else
layout(set = 0, binding = 38) uniform sampler2D u_scene_copy;
#endif

#include "glass_common.glsl"
#include "weather_surface.glsl"      // rain drops on the glass (wx_glass_drops)

// A sight's lens: clear, coated glass in a dark housing. The scene is seen through it (a little
// larger while aiming), a coloured sheen and the sun's glint lie on its curve toward the rim.
vec4 lens(vec2 uv) {
    vec3 P = vWorld;                                   // relative to the eye
    float dist = length(P);
    vec3 V = -P / max(dist, 1e-5);
    vec3 ax = normalize(pc.tex_params.xyz);
    // (the lens faces along its axis: the model's own normals are smoothed over the disc's edge)
    vec3 N = dot(ax, V) < 0.0 ? -ax : ax;
    float R = max(pc.tex_params.w, 1e-4);
    vec3 c = pc.emissive.xyz;
    vec3 d = P - c; d -= ax * dot(d, ax);              // from the axis, in the lens's plane
    float rr = length(d) / R;                          // 0 centre .. 1 rim
    float aim = clamp(pc.grass_params.x, 0.0, 1.0);

    // through it: about the lens's own centre on the screen, enlarged while aiming, and pulled
    // in a little more toward the rim (the curve of the glass)
    vec4 cc = pc.prev_mvp * vec4(c, 1.0);
    vec2 uv_c = cc.w > 1e-4 ? (cc.xy / cc.w) * 0.5 + 0.5 : uv;
    float mag = mix(1.0, max(pc.grass_params.y, 1.0), aim);
    vec2 uv_s = uv_c + (uv - uv_c) / mag * (1.0 - 0.07 * rr * rr);
    uv_s = clamp(uv_s, vec2(0.001), vec2(0.999));
    if (dz_std(textureLod(u_scene_depth, uv_s, 0.0).r) < dz_std(gl_FragCoord.z) - 1e-6) uv_s = uv;     // (not the gun's own parts in front of it)
    vec4 behind = textureLod(u_scene_copy, uv_s, 0.0);
    vec3 col = behind.rgb * mix(vec3(0.93, 0.97, 0.95), vec3(0.80, 0.90, 0.88), rr * rr);       // a subtle tint, deeper where the glass is thick

    // on it: the lens bulges - its normal leans outward toward the rim, so the sky's sheen
    // gathers there (and the coating colours it)
    vec3 radial = length(d) > 1e-6 ? d / length(d) : vec3(0.0);
    vec3 Nl = normalize(N + radial * (0.55 * rr * rr));
    float ndv = clamp(dot(Nl, V), 0.0, 1.0);
    float fres = 0.02 + 0.75 * pow(1.0 - ndv, 4.0);
    vec3 Rl = reflect(-V, Nl);
    vec3 coat = mix(vec3(0.70, 0.95, 1.25), vec3(1.15, 0.80, 1.20), smoothstep(0.3, 1.0, rr));   // blue-green to violet: an anti-reflection coating
    vec3 sheen = glass_mirror(Rl) * coat;
    col = mix(col, sheen, clamp(fres + 0.07 * smoothstep(0.60, 0.95, rr), 0.0, 0.6));
    col += glass_glint(Rl, 260.0, 14.0, 20.0, 0.10);

    // the reticle, etched in the glass and lit: a fine cross open in the middle, a dot, ticks
    if (pc.grass_params.z > 0.5 && pc.grass_params.z < 1.5) {
        vec3 e1 = cross(ax, vec3(0.0, 1.0, 0.0));
        e1 = dot(e1, e1) > 1e-4 ? normalize(e1) : vec3(1.0, 0.0, 0.0);
        vec3 e2 = cross(ax, e1);
        vec2 q = vec2(dot(d, e1), dot(d, e2)) / R;
        float px = max(length(dFdx(q)), length(dFdy(q)));
        float w = max(0.010, px * 0.9);
        vec2 aq = abs(q);
        float ln = 0.0;
        ln = max(ln, (1.0 - smoothstep(w * 0.5, w, aq.x)) * step(0.14, aq.y) * step(aq.y, 0.80));
        ln = max(ln, (1.0 - smoothstep(w * 0.5, w, aq.y)) * step(0.14, aq.x) * step(aq.x, 0.80));
        ln = max(ln, 1.0 - smoothstep(0.022, 0.022 + max(w, 0.012), length(q)));
        for (int k = 1; k <= 2; ++k) {                 // range ticks under the centre
            float y = -0.24 * float(k);
            ln = max(ln, (1.0 - smoothstep(w * 0.5, w, abs(q.y - y))) * step(aq.x, 0.10 - 0.03 * float(k)));
        }
        vec3 glow = max(pc.color.rgb, vec3(0.02)) / max(max(pc.color.r, pc.color.g), max(pc.color.b, 0.02));
        col = mix(col, glow * 2.6, ln * (0.25 + 0.75 * aim) * (1.0 - smoothstep(0.80, 0.86, rr)));
    }
    // a sight's dot (grass_params.z = 2; only after the upscaler: the model's own glowing part is
    // then left out - props.cpp sight_dot): the lit tip on the lens's axis (color.a: how far along
    // it from the lens's centre), seen through the glass - enlarged with it about its centre.
    // grass_params.w: its angular radius; color.rgb: its light.
    if (pc.grass_params.z > 1.5) {
        vec3 fwd = normalize(c + ax * pc.color.a);
        vec3 dv = P / max(dist, 1e-5);
        vec3 cd = normalize(c);
        dv = normalize(cd + (dv - cd) / mag);
        float a = length(cross(dv, fwd)) * step(0.0, dot(dv, fwd));
        float px = max(length(dFdx(dv)), length(dFdy(dv)));
        float r = max(pc.grass_params.w, px * 0.8);
        float core = 1.0 - smoothstep(r - px * 0.5, r + px * 0.5, a);
        vec3 dc = max(pc.color.rgb, vec3(0.0)) / max(max(pc.color.r, pc.color.g), max(pc.color.b, 0.02));
        float inside = 1.0 - smoothstep(0.80, 0.86, rr);
        col = mix(col, dc * 3.2, core * inside);
        col += dc * 0.10 * exp(-a / (2.0 * r)) * inside;
    }

    // the housing: the tube's shadow inside the rim, and a thin dark edge
    col *= 1.0 - 0.32 * smoothstep(0.70, 0.94, rr);
    col = mix(col, vec3(0.004, 0.004, 0.005) + sheen * 0.02, smoothstep(0.915, 0.97, rr));
    return vec4(col, behind.a);
}

// A CAR'S CRACKED PANE (2026-12-05; vk_engine/car_crashfx.cpp car_glass_crack, the rules engine/car_crashfx.h).
// tex_params = where it was first struck (world xyz) and how far the crack has gone (w, 0..1); grass_params.z =
// 1 + seed: laminated (a windscreen - a web round the blow, radial cracks kinked every few cm, broken rings between
// them, a crushed white star where it was struck; it stays in), 3 + seed: toughened (a side or rear window - its
// whole sheet crazed into small cells before it crumbles). The cracks scatter light: pale lines over the view.
float ck_h(float x) { return fract(sin(x * 127.1) * 43758.5453); }
vec2  ck_h2(vec2 p) { return fract(sin(vec2(dot(p, vec2(127.1, 311.7)), dot(p, vec2(269.5, 183.3)))) * 43758.5453); }
float ck_kink(float x) { float i = floor(x); return mix(ck_h(i), ck_h(i + 1.0), x - i); }
vec3 car_crack(vec3 col, vec3 N, float px) {
    float code = pc.grass_params.z;
    if (code < 0.9 || pc.emissive.w > 0.5) return col;
    const float TAU = 6.2831853;
    bool tempered = code > 2.5;
    float s = fract(code);
    float level = clamp(pc.tex_params.w, 0.0, 1.0);
    vec3 d3 = vWorld - pc.tex_params.xyz;
    vec3 T = normalize(abs(N.y) < 0.9 ? cross(N, vec3(0.0, 1.0, 0.0)) : cross(N, vec3(1.0, 0.0, 0.0)));
    vec3 Bv = cross(N, T);
    vec2 d = vec2(dot(d3, T), dot(d3, Bv));
    float rho = length(d);
    float w = max(0.0008, px * 0.9);
    float reach = tempered ? mix(0.12, 1.6, level) : mix(0.14, 0.95, level);
    if (rho > reach * 1.1) return col;
    float line = 0.0, star = 0.0;
    if (!tempered) {
        float K = 9.0 + floor(ck_h(s * 37.0 + 1.3) * 7.0);
        float a = (atan(d.y, d.x) / TAU + 0.5 + s) * K;
        float j0 = floor(a);
        for (int k = -1; k <= 2; ++k) {
            float j = j0 + float(k);
            float jm = mod(j, K);
            float len = reach * (0.35 + 0.65 * ck_h(jm * 3.17 + s * 71.0));
            if (rho > len) continue;
            float aj = j + (ck_h(jm * 7.31 + s * 113.0) - 0.5) * 0.5 + (ck_kink(rho * 14.0 + jm * 5.7 + s * 29.0) - 0.5) * 0.32 * smoothstep(0.0, 0.04, rho);
            float dl = abs(a - aj) / K * TAU * rho;
            line = max(line, (1.0 - smoothstep(0.0, w, dl)) * mix(0.3, 1.0, 1.0 - smoothstep(0.55 * len, len, rho)));
        }
        // the rings: short straight breaks across a sector, at a few distances
        float smd = mod(j0, K);
        for (int m = 1; m <= 3; ++m) {
            float r = reach * (0.13 * float(m) + 0.06 * (ck_h(smd * 9.7 + float(m) * 3.3 + s * 41.0) - 0.5));
            if (ck_h(smd * 5.1 + float(m) * 7.7 + s * 19.0) > 0.85 - 0.12 * float(m) || r > 0.02 + 0.55 * reach * level) continue;
            float rr = rho * (1.0 + 0.08 * (fract(a) - 0.5) * (ck_h(smd + float(m)) - 0.5));
            line = max(line, 1.0 - smoothstep(0.0, w, abs(rr - r)));
        }
        // the crushed star where it was struck: white, a ragged edge
        float rs = 0.012 + 0.035 * level;
        star = 1.0 - smoothstep(rs * 0.7, rs, rho * (0.8 + 0.4 * ck_kink(a * 2.3 + s * 17.0)));
    } else {
        // crazing: the toughened sheet broken into cells of ~1.5 cm (the gaps between Voronoi cells), densest at the blow
        float cs = 0.016;
        vec2 g = d / cs, gi = floor(g), gf = g - gi;
        float f1 = 8.0, f2 = 8.0;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                vec2 o = vec2(float(x), float(y));
                vec2 c = o + ck_h2(gi + o + s * 57.0) - gf;
                float dd = dot(c, c);
                if (dd < f1) { f2 = f1; f1 = dd; } else if (dd < f2) f2 = dd;
            }
        float e = (sqrt(f2) - sqrt(f1)) * 0.5 * cs;
        line = (1.0 - smoothstep(0.0, w * 0.8, e)) * (1.0 - smoothstep(0.6 * reach, reach, rho)) * 0.75;
        star = (1.0 - smoothstep(0.01, 0.03 + 0.03 * level, rho)) * 0.8;
        // (a few long cracks run out ahead of the crazing)
        float a = (atan(d.y, d.x) / TAU + 0.5 + s) * 6.0;
        float aj = floor(a) + 0.5 + (ck_kink(rho * 9.0 + floor(a) * 4.1) - 0.5) * 0.6;
        line = max(line, (1.0 - smoothstep(0.0, w, abs(a - aj) / 6.0 * TAU * rho)) * (1.0 - smoothstep(0.8 * reach, 1.1 * reach, rho)));
    }
    // (fine lines go grey with distance: a crack thinner than a pixel scatters less of the pixel)
    float thin = clamp(0.0012 / w, 0.25, 1.0);
    vec3 pale = (scene.sky_color.rgb * 0.75 + glass_sunlight() * 0.25) * vec3(0.92, 0.98, 0.96);
    return mix(col, pale, clamp(line * 0.85 * thin + star * 0.92, 0.0, 1.0));
}

void main() {
#ifdef LENS_HR
    {
        vec2 uvh = gl_FragCoord.xy / vec2(textureSize(u_scene_copy, 0));
        // (the gun's own parts in front of the glass: the scene's depth is the render resolution's)
        ivec2 dsz = textureSize(u_scene_depth, 0);
        ivec2 dp = clamp(ivec2(uvh * vec2(dsz)), ivec2(0), dsz - 1);
        bool hidden = dz_std(texelFetch(u_scene_depth, dp, 0).r) < dz_std(gl_FragCoord.z) - 1e-6;
        outColor = lens(uvh);                          // (before the discard: it takes derivatives)
        if (hidden) discard;
        return;
    }
#endif
    vec2 uv = gl_FragCoord.xy * scene.viewport.zw;
    if (pc.emissive.w > 1.5) { outColor = lens(uv); return; }
    bool shard = pc.emissive.w > 0.5;

    vec3 V = normalize(scene.camera_pos.xyz - vWorld);
    vec3 N = normalize(vNormal);
    if (dot(N, V) < 0.0) N = -N;
    float ndv = clamp(dot(N, V), 0.0, 1.0);
    float dist = distance(scene.camera_pos.xyz, vWorld);

    // IN A CAR (grass_params.y, fx.cpp: a car's glass with the eye in or right by the car;
    // 2026-11-27, "the windows distort the view too much from the inside"): a windscreen is
    // raked, so it is looked through at a flat angle, where a window's bend and mirror grow
    // large. A car's glass is laminated and thin and made to be driven behind: nearly clear -
    // a twentieth of a window's shift, a faint tint, the cabin mirrored only at a grazing angle.
    if (!shard && pc.grass_params.y > 0.5) {
        // (rain drops on the outside: each bends what is seen through it and catches the sky)
        vec4 drops = wx_glass_drops(vWorld, N, dist * 1.2 * scene.viewport.w, car_wet_at(vWorld));
        vec3 Nd = normalize(N + drops.xyz);
        vec4 thru = glass_through_k(vWorld, N, V, pc.prev_mvp, uv, dz_std(gl_FragCoord.z), dist, -drops.xyz * dist * 0.12, 0.05);
        vec3 c = thru.rgb * mix(vec3(0.965, 0.98, 0.975), vec3(0.90, 0.945, 0.935), pow(1.0 - ndv, 2.0));
        vec3 Rc = reflect(-V, Nd);
        float fc = 0.015 + 0.35 * pow(1.0 - clamp(dot(Nd, V), 0.0, 1.0), 6.0) + 0.10 * drops.w;
        c = mix(c, glass_reflection(vWorld, Rc, pc.prev_mvp, uv, 0.0), fc);
        c = car_crack(c, N, dist * 1.2 * scene.viewport.w);
        outColor = vec4(c, thru.a);
        return;
    }

    // ---- through it ----
    // (rain drops on it, weather_surface.glsl: lenses that bend the view behind and mirror the sky)
    vec4 drops = shard ? vec4(0.0) : wx_glass_drops(vWorld, N, dist * 1.2 * scene.viewport.w, car_wet_at(vWorld));
    vec4 behind = glass_through(vWorld, N, V, pc.prev_mvp, uv, dz_std(gl_FragCoord.z), dist, -drops.xyz * dist * 0.12);
    vec3 col = behind.rgb * glass_absorb(ndv);
    // Tinted (privacy) glass (grass_params.w, internal.h glass_shade; the bus's windows): lets a
    // sixth of the light through, a cool grey - the inside reads dim, the reflections stay.
    col *= mix(vec3(1.0), vec3(0.15, 0.17, 0.18), clamp(pc.grass_params.w, 0.0, 1.0));

    // ---- on it ----
    float fres = glass_fresnel(ndv);
    vec3 R = reflect(-V, N);
    vec3 sky = scene.sky_color.rgb;
    vec3 env = glass_mirror(R);
    if (shard) {
        // A tumbling piece flashes as it turns through the sun, and its broken edge is pale green.
        env += glass_glint(R, 220.0, 26.0, 12.0, 0.35);
        col *= vec3(0.80, 0.93, 0.88);                         // (a piece is seen edge-on as often as not: greener than a pane)
        col = mix(col, env, clamp(fres + 0.14, 0.0, 1.0));
        float e = min(min(vUv.x, vUv.y), 1.0 - vUv.x - vUv.y);
        float edge = 1.0 - smoothstep(0.0, 0.085, e);
        col = mix(col, (sky * 0.75 + glass_sunlight() * 0.22) * vec3(0.80, 1.0, 0.93), edge * 0.7);
        outColor = vec4(col, behind.a);
        return;
    }
    // (the scene mirrored where it is on the screen; else the room - eye indoors, grass_params.x -
    //  or the sky, the ground and the sun: glass_common.glsl glass_reflection)
    vec3 Nd = normalize(N + drops.xyz);
    vec3 Rd = reflect(-V, Nd);
    env = glass_reflection(vWorld, Rd, pc.prev_mvp, uv, pc.grass_params.x);
    col = mix(col, env, clamp(glass_fresnel(clamp(dot(Nd, V), 0.0, 1.0)) + 0.08 * drops.w, 0.0, 1.0));
    col += glass_glint(Rd, 260.0, 14.0, 20.0, 0.10) * drops.w;          // (a drop's spark of sun)
    // A window is never spotless: a breath of dust, seen where the light rakes it.
    float dust = fract(sin(dot(floor(vUv * 37.0), vec2(12.9898, 78.233))) * 43758.5453);
    col += sky * 0.012 * dust * (0.4 + 0.6 * (1.0 - ndv));
    col = car_crack(col, N, dist * 1.2 * scene.viewport.w);
    outColor = vec4(col, behind.a);
}
