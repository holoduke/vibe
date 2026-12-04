#version 460
// THE SMOKE VOLUME, DRAWN (vk_engine/smoke_volume.cpp; the simulation is smoke_fluid.comp). A ray per
// pixel of a half-size picture through the grid round the smoking car:
//   * the density from the grid, faded towards the grid's faces (the particles take over there), with
//     fine lumps and wisps from a noise looked up WHERE THE AIR CAME FROM (the grid carries that), so
//     the detail travels and curls with the smoke;
//   * each step lit by the sun through the smoke that lies towards it (the light volume: the lit flank
//     and the dark hollow of a billow), a forward lobe (the bright rim against the sun), light scattered
//     many times (dense white smoke is never black inside), the sky from above through the smoke above,
//     the road's bounce from below, the fog volume's lamps (head lamps, street lamps) and its shadows
//     (the car's own, trees), and the small lamps (tail, brake, an afterfire);
//   * stopped at the scene's depth, soft where it meets it; steps jittered per pixel and frame;
//   * where the ray ends on the road or the car inside the grid: the smoke's SHADOW there.
// Out: 0 premultiplied colour + coverage (smoke_up.frag brings it up), 1 what the upsample and the
// motion vectors need (x the smoke's own coverage, y its mean distance, z the depth it was drawn against).
#extension GL_GOOGLE_include_directive : require
#include "depth_conv.glsl"
#include "scene_ubo.glsl"
layout(set = 0, binding = 29) uniform sampler2D u_scene_depth;
#include "fx_fog.glsl"
#include "smoke_volume.glsl"

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outAux;

float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }

vec3 g_ext;

// the density at a world place (and the light's lookup place)
float sv_density(vec3 p, out vec3 q, bool fine) {
    q = (p - SV.org.xyz) / g_ext;
    vec4 d = textureLod(u_sv_dye, q, 0.0);
    float dens = d.x * sv_fade(q);
    if (dens <= 0.002) return 0.0;
    // fine detail: round lumps (what makes the cauliflower), then wisps - eaten out of the thin end, so a
    // dense billow keeps its body and its EDGE breaks up
    vec3 np = p - SV.wind_int.xyz - d.yzw;
    vec4 n1 = textureLod(u_sv_noise, np * 0.40, 0.0);
    float lump = n1.r;
    // TAKEN OFF, not scaled: a fixed amount of density goes where the noise is low. A dense billow's edge
    // (where the density falls steeply) is moved in and out by it - lumps with a sharp outline -, thin
    // smoke is left as faint shreds, never as a solid blob.
    // ... but never more than most of what is there: the thin smoke far downwind stays a haze with soft
    // lumps in it (taken off whole, it was gone metres before the grid's end, and the particles that take
    // over there began after a gap).
    float cut = min(SV.look.x, dens * 0.85) * (1.0 - lump);
    if (fine) cut += min(SV.look.z, dens * 0.5) * (1.0 - textureLod(u_sv_noise, np * 1.20 + 0.31, 0.0).g);
    return max(dens - cut, 0.0) * SV.look.y;
}

void main() {
    ivec2 hp = ivec2(gl_FragCoord.xy);
    ivec2 fp = hp * 2;
    ivec2 fs = textureSize(u_scene_depth, 0);
    // of the four depths under this pixel: the nearest on one half of a chequerboard, the farthest on the
    // other - so that at the car's edge the upsample finds, among a pixel's four half-size neighbours,
    // one that was marched against ITS side of the edge (nearest only: blocks of missing smoke beside the car)
    bool far_one = ((hp.x + hp.y) & 1) == 1;
    float vd = 1e9, vd_far = 0.0;
    for (int i = 0; i < 4; ++i) {
        float raw = texelFetch(u_scene_depth, min(fp + ivec2(i & 1, i >> 1), fs - 1), 0).r;
        float v1 = dz_std(raw) < 0.9999999 ? scene.lp_params.x / (dz_std(raw) + scene.lp_params.y) : 1e9;
        vd = min(vd, v1); vd_far = max(vd_far, v1);
    }
    if (far_one) vd = vd_far;
    outColor = vec4(0.0);
    outAux = vec4(0.0, 0.0, vd, 0.0);
    vec2 uv = (vec2(fp) + 1.0) * scene.viewport.zw;
    vec4 wp = SV.inv_vp * vec4(uv * 2.0 - 1.0, dz_buf(0.5), 1.0);
    vec3 ro = scene.camera_pos.xyz;
    vec3 rd = normalize(wp.xyz / wp.w - ro);
    float cosv = max(dot(rd, SV.fwd.xyz), 0.05);
    float t_scene = vd / cosv;
    g_ext = SV.ext.xyz;
    // the grid's box
    vec3 inv = 1.0 / (abs(rd) + 1e-6) * sign(rd + 1e-9);
    vec3 a0 = (SV.org.xyz - ro) * inv, a1 = (SV.org.xyz + g_ext - ro) * inv;
    vec3 lo = min(a0, a1), hi = max(a0, a1);
    float t0 = max(max(lo.x, lo.y), max(lo.z, 0.05)), t1 = min(min(hi.x, hi.y), hi.z);
    bool hit_scene = t_scene < t1;
    t1 = min(t1, t_scene);
    if (t1 <= t0) return;

    // Long steps through clear air, short ones in the smoke: a long step that lands in smoke is taken
    // back and gone over in short ones, and the short ones last until the air has been clear for a while.
    const int kIter = 110;
    float span = t1 - t0;
    float fine = max(SV.look.w, span / 150.0);
    float coarse = fine * 4.0;
    float jit = fract(ign(vec2(hp)) + SV.par.y * 0.61803399);
    float t = t0 + coarse * jit;

    vec3 sun = scene.sun_color.rgb * scene.sun_color.a;
    vec3 L = normalize(scene.sun_direction.xyz);
    // (the sky's light in the smoke has been scattered many times: half of its colour is gone - at a low sun
    //  the shaded side of the smoke was a strong blue)
    vec3 sky = mix(vec3(dot(scene.sky_color.rgb, vec3(0.2126, 0.7152, 0.0722))), scene.sky_color.rgb, 0.45);
    float mu = dot(rd, L);
    const float g1 = 0.50;
    float hg = (1.0 - g1 * g1) / pow(1.0 + g1 * g1 - 2.0 * g1 * mu, 1.5) * 0.25;   // (0.3 at right angles, 1.5 into the sun)
    float kx = SV.par.x;
    vec3 alb = SV.albedo.rgb;

    float T = 1.0, mean_t = 0.0, wsum = 0.0;
    vec3 col = vec3(0.0);
    float fvis = 1.0; vec3 flocal = vec3(0.0);
    int since = 99, clear_n = 99;
    bool in_fine = false;
    for (int i = 0; i < kIter && t < t1; ++i) {
        vec3 p = ro + rd * t;
        vec3 q;
        float ds = in_fine ? fine : coarse;
        float d = sv_density(p, q, in_fine);
        if (!in_fine) {
            if (d > 0.004) { in_fine = true; clear_n = 0; t = max(t - coarse + fine * jit, t0); continue; }
            t += coarse; ++since;
            continue;
        }
        if (d <= 0.004) {
            if (++clear_n > 5) in_fine = false;
            t += fine; ++since;
            continue;
        }
        clear_n = 0;
        // (the fog volume's light - the car's shadow, the head lamps - changes slowly along the ray: every few steps of smoke)
        if (since >= 6) { fxf_light(p, rd, fvis, flocal); since = 0; }
        ++since;
        vec4 li = textureLod(u_sv_light, q, 0.0);
        float od_sky = textureLod(u_sv_light2, q, 0.0).x;
        // the lumps' own shade: the light volume is coarse (0.2 m) and knows nothing of the fine lumps, so
        // the smoke a hand's width towards the sun is looked at too - denser there: this side of a lump is the dark one
        vec3 q2;
        float d_sun = sv_density(p + L * SV.look2.x, q2, false);
        float od = li.a + max(d_sun * 1.6 - d * 0.6, 0.0) * kx * SV.look2.x * SV.look2.y;
        // the sun: straight through the smoke towards it, and what comes round by many scatterings
        float direct = exp(-od);
        float multi = SV.look2.z * (0.62 * exp(-0.30 * od) + 0.38 * exp(-0.07 * od));
        vec3 S = sun * fvis * ((0.42 + 0.34 * hg) * direct + multi);
        // the sky from above, the road's bounce from below (more near the road)
        float open = 0.62 * exp(-0.55 * od_sky) + 0.28 * exp(-0.12 * od_sky) + 0.10;
        S += sky * (SV.look2.w * open);
        float low = exp(-max(p.y - SV.fwd.w, 0.0) * 1.3);
        S += (sun * fvis * max(L.y, 0.0) * 0.16 + sky * 0.10) * SV.albedo.a * low * exp(-0.4 * od);
        // lamps: the fog volume's (a knee: smoke in a beam at arm's length is bright, not a white screen), the small ones
        S += flocal * (1.1 / (1.0 + 0.5 * max(flocal.r, max(flocal.g, flocal.b))));
        S += li.rgb * (0.6 + 0.9 * pow(max(dot(rd, normalize(SV.lamp_dir.xyz - p)), 0.0), 3.0));
        S += 0.010;
        float a = 1.0 - exp(-d * kx * ds);
        col += T * a * S * alb;
        mean_t += T * a * t; wsum += T * a;
        T *= 1.0 - a;
        if (T < 0.015) { T = 0.0; break; }
        t += fine;
    }
    float alpha = 1.0 - T;
    // THE SMOKE'S SHADOW on what the ray ends on inside the grid (the road, the car): the sun's share that
    // the smoke above takes away there; the sky's share too, less.
    float shade = 0.0;
    if (hit_scene && SV.par.w > 0.0) {
        vec3 ps = ro + rd * (t_scene - 0.06);
        vec3 q = (ps - SV.org.xyz) / g_ext;
        if (all(greaterThan(q, vec3(0.0))) && all(lessThan(q, vec3(1.0)))) {
            float od = textureLod(u_sv_light, q + vec3(0.0, 0.6 / 48.0, 0.0), 0.0).a;
            float od_sky = textureLod(u_sv_light2, q + vec3(0.0, 0.6 / 48.0, 0.0), 0.0).x;
            float f = sv_fade(vec3(q.x, 0.5, q.z));
            // (the sun's share of the light on the ground there, and whether the sun reaches it at all)
            const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
            float sl = dot(sun, kL) * max(L.y, 0.0), kl = dot(sky, kL);
            float fs = sl / (sl + kl + 1e-4);
            float gv; vec3 gl;
            fxf_light(ps, rd, gv, gl);
            shade = SV.par.w * (0.92 * fs * gv * (1.0 - exp(-od)) + 0.5 * (1.0 - fs * gv) * (1.0 - exp(-0.5 * od_sky))) * f;
        }
    }
    if (alpha <= 0.002 && shade <= 0.004) return;
    float mt = wsum > 1e-5 ? mean_t / wsum : t0;
    // fogged for its own distance (fx_fog.glsl fxf_fog, for this picture's pixel)
    if (fxf_on() && alpha > 0.0) {
        float maxd = pfx_fx.d.fog1.w;
        float d_bg = min(vd < 1e8 ? t_scene : maxd, maxd);
        if (mt < d_bg) {
            vec4 f0 = fxf_integ(uv, mt), fb = fxf_integ(uv, d_bg);
            // (the haze between the smoke and what lies behind is taken off again, colour by colour; where that would go
            //  under zero - shaded smoke before a low sun's orange haze - the colour is greyed until it does not, or the
            //  one colour left over shows: the smoke's shaded side was a strong blue)
            vec3 c = (col * f0.a + alpha * (f0.rgb - fb.rgb)) / max(fb.a, 0.05);
            float lo = min(c.r, min(c.g, c.b));
            if (lo < 0.0) { float l = max(dot(c, vec3(0.2126, 0.7152, 0.0722)), 0.0); c = mix(vec3(l), c, clamp(l / (l - lo), 0.0, 1.0)); }
            col = max(c, vec3(0.0));
        }
    }
    float Tall = T * (1.0 - shade);
    outColor = vec4(col, 1.0 - Tall);
    outAux = vec4(alpha, mt, vd, shade);
}
