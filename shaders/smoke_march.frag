#version 460
// THE SMOKE VOLUME, DRAWN (vk_engine/smoke_volume.cpp; the simulation is smoke_fluid.comp). A ray per
// pixel of a half-size picture (or a whole-size one: SV.misc.x) through the two grids round the smoking car:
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

vec3 g_ext, g_ext2;
vec3 g_L;

// The density at a world place. Two grids (engine/smoke_volume.h): the inner one round the wheels and
// the outer one, the cloud; w1 is the inner grid's share there (q1, q2: the place in each, 0..1).
float sv_density(vec3 p, bool fine, out vec3 q1, out vec3 q2, out float w1) {
    q2 = (p - SV.org2.xyz) / g_ext2;
    q1 = (p - SV.org.xyz) / g_ext;
    w1 = 0.0;
    float w2 = sv_fade2(q2);
    if (w2 <= 0.0) return 0.0;
    w1 = sv_fade(q1);
    vec4 d = w1 < 1.0 ? textureLod(u_sv_dye2, q2, 0.0) : vec4(0.0);
    if (w1 > 0.0) d = mix(d, textureLod(u_sv_dye, q1, 0.0), w1);
    float dens = d.x * w2;
    if (dens <= 0.002) return 0.0;
    // fine detail: round lumps (what makes the cauliflower), then wisps - eaten out of the thin end, so a
    // dense billow keeps its body and its EDGE breaks up
    vec3 np = p - SV.wind_int.xyz - d.yzw;
    vec4 n1 = textureLod(u_sv_noise, np * 0.40, 0.0);
    float lump = n1.r;
    // TAKEN OFF, not scaled: a fixed amount of density goes where the noise is low. A dense billow's edge
    // (where the density falls steeply) is moved in and out by it - lumps with a sharp outline -, thin
    // smoke is left as faint shreds, never as a solid blob.
    // ... but never more than about half of what is there (0.55 by the lumps, 0.25 by the wisps): thin smoke stays a
    // haze with soft lumps in it. (Until 2026-12-04 up to all of it went: thin smoke had HOLES, and what was bright
    // behind it - a tail lamp, the lamp's red pool on the road, the car - showed through them as blotches: the
    // "red blotches" of the night pictures. look1_n3.png against look2_n4.png, the same smoke without the noise.)
    float cut = min(SV.look.x, dens * 0.55) * (1.0 - lump);
    if (fine) cut += min(SV.look.z, dens * 0.25) * (1.0 - textureLod(u_sv_noise, np * 1.20 + 0.31, 0.0).g);
    // (the outer grid's cells are 0.4 m: the cloud out there would be one soft mass. Billows a few metres across are
    //  cut into it by the same noise looked up three times as wide - big gaps between billows, not pin holes)
    if (w1 < 1.0) cut = min(cut + dens * 0.5 * (1.0 - textureLod(u_sv_noise, np * 0.13 + 0.17, 0.0).r) * (1.0 - w1), dens * 0.88);
    return max(dens - cut, 0.0) * SV.look.y;
}

// THE LIGHT at a place: the optical depth towards the sun and towards the sky, the small lamps' light.
// The inner grid's light volume looks 7.9 m towards the sun and 4.2 m up (smoke_fluid.comp pass 9: 12
// and 7 growing steps of its cells); what lies beyond is the outer grid's, read where the inner's look ends.
void sv_light(vec3 p, vec3 q1, vec3 q2, float w1, out float od, out float od_sky, out vec3 lamps) {
    od = textureLod(u_sv_lightB, q2, 0.0).a;
    od_sky = textureLod(u_sv_light2B, q2, 0.0).x;
    lamps = vec3(0.0);
    if (w1 > 0.0) {
        vec4 l1 = textureLod(u_sv_light, q1, 0.0);
        float od_far = textureLod(u_sv_lightB, (p + g_L * 7.86 - SV.org2.xyz) / g_ext2, 0.0).a;
        float far_sky = textureLod(u_sv_light2B, (p + vec3(0.0, 4.16, 0.0) - SV.org2.xyz) / g_ext2, 0.0).x;
        od = mix(od, l1.a + od_far, w1);
        od_sky = mix(od_sky, textureLod(u_sv_light2, q1, 0.0).x + far_sky, w1);
        lamps = l1.rgb * w1;
    }
}

// THE SUN'S LIGHT a place in the smoke sends to the eye, as a share of what a white wall facing the sun
// would (engine/smoke_volume.h sun_share: keep in step): turned once - by the angle, two lobes that
// keep the light's sum, the forward peak held - after the smoke towards the sun; and turned many times,
// which reaches deeper and has no direction. Bounded: smoke against a low sun has a bright rim, no white-out.
float hg1(float mu, float g) { return (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * mu, 1e-4), 1.5); }
float sv_sun(float mu, float od) {
    float ph = min(0.75 * hg1(mu, 0.55) + 0.25 * hg1(mu, -0.25), 4.0);
    return 0.25 * ph * exp(-od) + SV.look2.z * (0.5 * exp(-0.25 * od) + 0.5 * exp(-0.05 * od));
}

void main() {
    ivec2 hp = ivec2(gl_FragCoord.xy);
    int D = int(SV.misc.x + 0.5);
    ivec2 fp = hp * D;
    ivec2 fs = textureSize(u_scene_depth, 0);
    // of the depths under this pixel: the nearest on one half of a chequerboard, the farthest on the
    // other - so that at the car's edge the upsample finds, among a pixel's four neighbours here,
    // one that was marched against ITS side of the edge (nearest only: blocks of missing smoke beside the car)
    bool far_one = ((hp.x + hp.y) & 1) == 1;
    float vd = 1e9, vd_far = 0.0;
    for (int i = 0; i < D * D; ++i) {
        float raw = texelFetch(u_scene_depth, min(fp + ivec2(i % D, i / D), fs - 1), 0).r;
        float v1 = dz_std(raw) < 0.9999999 ? scene.lp_params.x / (dz_std(raw) + scene.lp_params.y) : 1e9;
        vd = min(vd, v1); vd_far = max(vd_far, v1);
    }
    if (far_one) vd = vd_far;
    outColor = vec4(0.0);
    outAux = vec4(0.0, 0.0, vd, 0.0);
    vec2 uv = (vec2(fp) + 0.5 * float(D)) * scene.viewport.zw;
    vec4 wp = SV.inv_vp * vec4(uv * 2.0 - 1.0, dz_buf(0.5), 1.0);
    vec3 ro = scene.camera_pos.xyz;
    vec3 rd = normalize(wp.xyz / wp.w - ro);
    float cosv = max(dot(rd, SV.fwd.xyz), 0.05);
    float t_scene = vd / cosv;
    g_ext = SV.ext.xyz; g_ext2 = SV.ext2.xyz;
    // the outer grid's box (all the smoke is in it), and the inner grid's inside it (short steps there)
    vec3 inv = 1.0 / (abs(rd) + 1e-6) * sign(rd + 1e-9);
    vec3 a0 = (SV.org2.xyz - ro) * inv, a1 = (SV.org2.xyz + g_ext2 - ro) * inv;
    vec3 lo = min(a0, a1), hi = max(a0, a1);
    float t0 = max(max(lo.x, lo.y), max(lo.z, 0.05)), t1 = min(min(hi.x, hi.y), hi.z);
    bool hit_scene = t_scene < t1;
    t1 = min(t1, t_scene);
    if (t1 <= t0) return;
    a0 = (SV.org.xyz - ro) * inv; a1 = (SV.org.xyz + g_ext - ro) * inv;
    lo = min(a0, a1); hi = max(a0, a1);
    float ti0 = max(max(lo.x, lo.y), lo.z) - 0.3, ti1 = min(min(hi.x, hi.y), hi.z) + 0.3;

    // Long steps through clear air, short ones in the smoke: a long step that lands in smoke is taken
    // back and gone over in short ones, and the short ones last until the air has been clear for a while.
    // The steps grow with the distance (a step is never much less than a pixel is wide there).
    const int kIter = 200;
    float jit = fract(ign(vec2(hp)) + SV.par.y * 0.61803399);
    #define STEP_AT(t_) ((t_) > ti0 && (t_) < ti1 ? max(SV.look.w, (t_) * 0.005) : max(SV.ext2.w, (t_) * 0.008))
    float t = t0 + 4.0 * STEP_AT(t0) * jit;

    vec3 sun = scene.sun_color.rgb * scene.sun_color.a;
    vec3 L = normalize(scene.sun_direction.xyz);
    g_L = L;
    // (the sky's light in the smoke has been scattered many times: half of its colour is gone - at a low sun
    //  the shaded side of the smoke was a strong blue)
    vec3 sky = mix(vec3(dot(scene.sky_color.rgb, vec3(0.2126, 0.7152, 0.0722))), scene.sky_color.rgb, 0.45);
    float mu = dot(rd, L);
    float kx = SV.par.x;
    vec3 alb = SV.albedo.rgb;

    float T = 1.0, mean_t = 0.0, wsum = 0.0;
    vec3 col = vec3(0.0);
    float fvis = 1.0; vec3 flocal = vec3(0.0);
    int since = 99, clear_n = 99;
    bool in_fine = false;
    for (int i = 0; i < kIter && t < t1; ++i) {
        vec3 p = ro + rd * t;
        vec3 q1, q2; float w1;
        float fine = STEP_AT(t), coarse = fine * 4.0;
        float d = sv_density(p, in_fine, q1, q2, w1);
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
        float od, od_sky; vec3 lamps;
        sv_light(p, q1, q2, w1, od, od_sky, lamps);
        // the lumps' own shade: the light volumes are coarse (0.2 m, 0.8 m) and know nothing of the fine lumps, so
        // the smoke a hand's width towards the sun is looked at too - denser there: this side of a lump is the dark one
        vec3 q1s, q2s; float w1s;
        float sd = SV.look2.x * (w1 > 0.5 ? 1.0 : 2.5);
        float d_sun = sv_density(p + L * sd, false, q1s, q2s, w1s);
        od += max(d_sun * 1.6 - d * 0.6, 0.0) * kx * sd * SV.look2.y;
        vec3 S = sun * fvis * sv_sun(mu, od);
        // the sky from above, the road's bounce from below (more near the road)
        float open = 0.62 * exp(-0.55 * od_sky) + 0.28 * exp(-0.12 * od_sky) + 0.10;
        S += sky * (SV.look2.w * open);
        float low = exp(-max(p.y - SV.fwd.w, 0.0) * 1.3);
        S += (sun * fvis * max(L.y, 0.0) * 0.16 + sky * 0.10) * SV.albedo.a * low * exp(-0.4 * od);
        // lamps: the fog volume's (a knee: smoke in a beam at arm's length is bright, not a white screen), the small ones
        // (the fog volume knows nothing of the smoke: its lamps - mostly overhead - are shaded as the sky is, by the smoke
        //  above, so a billow under a street lamp has a lit top and a darker underside instead of one flat colour)
        S += flocal * (1.1 / (1.0 + 0.5 * max(flocal.r, max(flocal.g, flocal.b)))) * (0.30 + 0.70 * open);
        S += lamps * (0.6 + 0.9 * pow(max(dot(rd, normalize(SV.lamp_dir.xyz - p)), 0.0), 3.0));
        S += 0.010;
        float a = 1.0 - exp(-d * kx * fine);
        col += T * a * S * alb;
        mean_t += T * a * t; wsum += T * a;
        T *= 1.0 - a;
        if (T < 0.015) { T = 0.0; break; }
        t += fine;
    }
    #undef STEP_AT
    float alpha = 1.0 - T;
    // THE SMOKE'S SHADOW on what the ray ends on inside the grid (the road, the car): the sun's share that
    // the smoke above takes away there; the sky's share too, less.
    float shade = 0.0;
    if (hit_scene && SV.par.w > 0.0) {
        vec3 ps = ro + rd * (t_scene - 0.06);
        vec3 q2 = (ps - SV.org2.xyz) / g_ext2;
        if (all(greaterThan(q2, vec3(0.0))) && all(lessThan(q2, vec3(1.0)))) {
            // (a little over the ground: the light volume's cell that holds the ground itself is half in it)
            vec3 q1 = (ps - SV.org.xyz) / g_ext;
            float w1 = sv_fade(q1);
            vec3 pl = ps + vec3(0.0, mix(0.30, 0.06, w1), 0.0);
            float od, od_sky; vec3 lamps;
            sv_light(pl, (pl - SV.org.xyz) / g_ext, (pl - SV.org2.xyz) / g_ext2, w1, od, od_sky, lamps);
            float f = sv_fade2(vec3(q2.x, 0.3, q2.z));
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
