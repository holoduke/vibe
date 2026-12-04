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

vec3 g_ext, g_ext2, g_ext3;
vec3 g_L;

// Where a world place lies in the three grids (0..1 each) and each finer grid's share there.
struct At { vec3 q1, q2, q3; float w1, w2, w3; };

// The density at a world place. Three grids (engine/smoke_volume.h): the finest round the wheels, the cloud,
// the field; w1 is the finest grid's share there against the cloud's, w2 the cloud's against the field's, w3 the
// field's against nothing.
float sv_density(vec3 p, bool fine, out At A) {
    A.q3 = (p - SV.org3.xyz) / g_ext3;
    A.q2 = (p - SV.org2.xyz) / g_ext2;
    A.q1 = (p - SV.org.xyz) / g_ext;
    A.w1 = 0.0; A.w2 = 0.0;
    A.w3 = sv_fade3(A.q3);
    if (A.w3 <= 0.0) return 0.0;
    A.w2 = sv_fade2(A.q2);
    vec4 d = A.w2 < 1.0 ? textureLod(u_sv_dye3, A.q3, 0.0) : vec4(0.0);
    if (A.w2 > 0.0) {
        A.w1 = sv_fade(A.q1);
        vec4 d2 = A.w1 < 1.0 ? textureLod(u_sv_dye2, A.q2, 0.0) : vec4(0.0);
        if (A.w1 > 0.0) d2 = mix(d2, textureLod(u_sv_dye, A.q1, 0.0), A.w1);
        d = mix(d, d2, A.w2);
    }
    float dens = d.x * A.w3;
    if (dens <= 0.002) return 0.0;
    // fine detail: round lumps (what makes the cauliflower), then wisps - eaten out of the thin end, so a
    // dense billow keeps its body and its EDGE breaks up. The noise is looked up WHERE THE AIR CAME FROM (d.yzw:
    // the grid carries it), so the lumps and wisps travel and curl with the smoke.
    vec3 np = p - SV.wind_int.xyz - d.yzw;
    vec4 n1 = textureLod(u_sv_noise, np * 0.40, 0.0);
    float lump = n1.r;
    // TAKEN OFF, not scaled: a fixed amount of density goes where the noise is low. A dense billow's edge
    // (where the density falls steeply) is moved in and out by it - lumps with a sharp outline -, thin
    // smoke is left as faint shreds, never as a solid blob; but never more than about half of what is there
    // (thin smoke with holes showed what was bright behind it as blotches).
    float cut = min(SV.look.x, dens * 0.55) * (1.0 - lump);
    float wisp = fine ? textureLod(u_sv_noise, np * 1.20 + 0.31, 0.0).g : 0.5;
    if (fine) cut += min(SV.look.z, dens * 0.30) * (1.0 - wisp);
    // THE EDGE (2026-12-04: the billows had the outline of cotton wool - the grid's density falls off smoothly, and
    // with smoke as opaque as a tyre's the outline is where the density is a few hundredths: far under what the
    // cut above reaches). Where the smoke is thin it is TIMES the noise, from a sixth to twice: the outline breaks
    // into lumps the size of a fist and shreds between them, and never into clean holes.
    float edge = 1.0 - smoothstep(0.15, 1.6, dens);
    float nn = 0.55 * lump + 0.45 * wisp;
    float brk = mix(1.0, 0.16 + 2.1 * nn * nn, edge * SV.misc.z);
    // (the coarser grids' cells are 0.4 m and 1.6 m: the cloud out there would be one soft mass. Billows a few metres
    //  across are cut into it by the same noise looked up three times as wide, and in the field nine times)
    if (A.w1 < 1.0) cut = min(cut + dens * 0.5 * (1.0 - textureLod(u_sv_noise, np * 0.13 + 0.17, 0.0).r) * (1.0 - A.w1), dens * 0.88);
    if (A.w2 < 1.0) cut = min(cut + dens * 0.45 * (1.0 - textureLod(u_sv_noise, np * 0.045 + 0.41, 0.0).r) * (1.0 - A.w2), dens * 0.90);
    return max(dens - cut, 0.0) * brk * SV.look.y;
}

// THE LIGHT at a place: the optical depth towards the sun and towards the sky, the small lamps' light.
// Each grid's light volume looks 86.9 of its cells towards the sun and 41.6 up (smoke_fluid.comp pass 9: 14
// and 7 growing steps): 8.7 m / 4.2 m in the finest, 34.8 m / 16.6 m in the cloud's. What lies beyond is the next
// grid's, read where this one's look ends.
void sv_light(vec3 p, At A, out float od, out float od_sky, out vec3 lamps) {
    od = textureLod(u_sv_lightC, A.q3, 0.0).a;
    od_sky = textureLod(u_sv_light2C, A.q3, 0.0).x;
    lamps = vec3(0.0);
    if (A.w2 > 0.0) {
        vec4 l2 = textureLod(u_sv_lightB, A.q2, 0.0);
        float od2 = l2.a + textureLod(u_sv_lightC, (p + g_L * 34.76 - SV.org3.xyz) / g_ext3, 0.0).a;
        float sky2 = textureLod(u_sv_light2B, A.q2, 0.0).x + textureLod(u_sv_light2C, (p + vec3(0.0, 16.64, 0.0) - SV.org3.xyz) / g_ext3, 0.0).x;
        vec3 lm2 = l2.rgb;
        if (A.w1 > 0.0) {
            vec4 l1 = textureLod(u_sv_light, A.q1, 0.0);
            vec3 pf = p + g_L * 8.69;
            float od_far = textureLod(u_sv_lightB, (pf - SV.org2.xyz) / g_ext2, 0.0).a + textureLod(u_sv_lightC, (pf + g_L * 34.76 - SV.org3.xyz) / g_ext3, 0.0).a;
            float far_sky = textureLod(u_sv_light2B, (p + vec3(0.0, 4.16, 0.0) - SV.org2.xyz) / g_ext2, 0.0).x;
            od2 = mix(od2, l1.a + od_far, A.w1);
            sky2 = mix(sky2, textureLod(u_sv_light2, A.q1, 0.0).x + far_sky, A.w1);
            lm2 = mix(lm2, l1.rgb, A.w1);
        }
        od = mix(od, od2, A.w2);
        od_sky = mix(od_sky, sky2, A.w2);
        lamps = lm2 * A.w2;
    }
}

// THE SUN'S LIGHT a place in the smoke sends to the eye, as a share of what a white wall facing the sun
// would (engine/smoke_volume.h sun_share: keep in step): turned once - by the angle, two lobes that
// keep the light's sum, the forward peak held - after the smoke towards the sun; and turned many times,
// which reaches deeper and has no direction. Bounded: smoke against a low sun has a bright rim, no white-out.
float hg1(float mu, float g) { return (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * mu, 1e-4), 1.5); }
float sv_sun(float mu, float od) {
    float ph = min(0.75 * hg1(mu, 0.55) + 0.25 * hg1(mu, -0.25), 4.0);
    return 0.25 * ph * exp(-od) + SV.look2.z * (0.6 * exp(-0.12 * od) + 0.4 * exp(-0.02 * od));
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
    g_ext = SV.ext.xyz; g_ext2 = SV.ext2.xyz; g_ext3 = SV.ext3.xyz;
    // the field's box (all the smoke is in it), and the two finer grids' inside it (shorter steps there)
    vec3 inv = 1.0 / (abs(rd) + 1e-6) * sign(rd + 1e-9);
    vec3 a0 = (SV.org3.xyz - ro) * inv, a1 = (SV.org3.xyz + g_ext3 - ro) * inv;
    vec3 lo = min(a0, a1), hi = max(a0, a1);
    float t0 = max(max(lo.x, lo.y), max(lo.z, 0.05)), t1 = min(min(hi.x, hi.y), hi.z);
    bool hit_scene = t_scene < t1;
    t1 = min(t1, t_scene);
    if (t1 <= t0) return;
    a0 = (SV.org.xyz - ro) * inv; a1 = (SV.org.xyz + g_ext - ro) * inv;
    lo = min(a0, a1); hi = max(a0, a1);
    float ti0 = max(max(lo.x, lo.y), lo.z) - 0.3, ti1 = min(min(hi.x, hi.y), hi.z) + 0.3;
    a0 = (SV.org2.xyz - ro) * inv; a1 = (SV.org2.xyz + g_ext2 - ro) * inv;
    lo = min(a0, a1); hi = max(a0, a1);
    float tm0 = max(max(lo.x, lo.y), lo.z) - 1.0, tm1 = min(min(hi.x, hi.y), hi.z) + 1.0;

    // Long steps through clear air, short ones in the smoke: a long step that lands in smoke is taken
    // back and gone over in short ones, and the short ones last until the air has been clear for a while.
    // The steps grow with the distance (a step is never much less than a pixel is wide there).
    const int kIter = 220;
    float jit = fract(ign(vec2(hp)) + SV.par.y * 0.61803399);
    float sq = SV.misc.y;
    #define STEP_AT(t_) (sq * ((t_) > ti0 && (t_) < ti1 ? max(SV.look.w, (t_) * 0.005) : (t_) > tm0 && (t_) < tm1 ? max(SV.ext2.w, (t_) * 0.008) : max(SV.ext3.w, (t_) * 0.012)))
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
    int since = 99, fine_n = 0;
    bool was_thin = true;
    float last = 0.0;
    // THE STEPS (2026-12-04). A step is as long as the smoke there allows: one that takes about a fifth of the light,
    // never shorter than the grid's finest step there, never longer than four of them. Through clear air and thin haze
    // the long step; a long step that lands in thick smoke is taken back and gone over in short ones. (Until now
    // every step in ANY smoke was the shortest: a ray through fifteen metres of haze too thin to see used up all its
    // steps before it reached the cloud behind - holes in the cloud, in lines where the haze began.)
    for (int i = 0; i < kIter && t < t1; ++i) {
        vec3 p = ro + rd * t;
        At A;
        float fine = STEP_AT(t), coarse = fine * 4.0;
        bool closely = fine_n > 0 || !was_thin;
        float d = sv_density(p, closely, A);
        // (soft where it meets what is solid: the last hand's width before the road, the car, a wall thins out)
        d *= clamp((t_scene - t) / 0.18, 0.0, 1.0);
        bool thin = d * kx * coarse < 0.03;
        float st;
        if (thin) {
            if (fine_n > 0) { --fine_n; st = fine; } else { st = coarse; was_thin = true; }
            if (d * kx * st < 0.002) { last = st; t += st; ++since; continue; }
        } else {
            if (was_thin && fine_n == 0 && last > fine * 1.5) {
                t = max(t - last + fine * jit, t0);
                fine_n = int(last / fine) + 2; was_thin = false;
                continue;
            }
            st = clamp(0.22 / (d * kx), fine, coarse);
            was_thin = false;
        }
        last = st;
        // (the fog volume's light - the car's shadow, the head lamps - changes slowly along the ray: every few steps of smoke)
        if (since >= 6) { fxf_light(p, rd, fvis, flocal); since = 0; }
        ++since;
        float od, od_sky; vec3 lamps;
        sv_light(p, A, od, od_sky, lamps);
        // the lumps' own shade: the light volumes are coarse (0.2 m, 0.8 m) and know nothing of the fine lumps, so
        // the smoke a hand's width towards the sun is looked at too - denser there: this side of a lump is the dark one
        At As;
        float sd = SV.look2.x * (A.w1 > 0.5 ? 1.0 : A.w2 > 0.5 ? 2.5 : 8.0);
        float d_sun = sv_density(p + L * sd, false, As);
        od += max(d_sun * 1.6 - d * 0.6, 0.0) * kx * sd * SV.look2.y;
        vec3 S = sun * fvis * sv_sun(mu, od);
        // the sky from above, the road's bounce from below (more near the road)
        float open = 0.62 * exp(-0.55 * od_sky) + 0.28 * exp(-0.12 * od_sky) + 0.10;
        // (the sky is not only overhead: the smoke the eye meets FIRST along its ray lies open to the half of the sky on
        //  the eye's side, whatever is above it - T is how open. Without this a cloud as opaque as tyre smoke, out of the
        //  sun, was lit by a tenth of the sky: near black against a low sun, 2026-12-04)
        open = max(open, 0.72 * T);
        S += sky * (SV.look2.w * open);
        float low = exp(-max(p.y - SV.fwd.w, 0.0) * 1.3);
        S += (sun * fvis * max(L.y, 0.0) * 0.16 + sky * 0.10) * SV.albedo.a * low * exp(-0.4 * od);
        // lamps: the fog volume's (a knee: smoke in a beam at arm's length is bright, not a white screen), the small ones
        // (the fog volume knows nothing of the smoke: its lamps - mostly overhead - are shaded as the sky is, by the smoke
        //  above, so a billow under a street lamp has a lit top and a darker underside instead of one flat colour)
        S += flocal * (1.1 / (1.0 + 0.5 * max(flocal.r, max(flocal.g, flocal.b)))) * (0.30 + 0.70 * open);
        S += lamps * (0.30 + 0.45 * pow(max(dot(rd, normalize(SV.lamp_dir.xyz - p)), 0.0), 3.0));
        S += 0.010;
        float a = 1.0 - exp(-d * kx * st);
        col += T * a * S * alb;
        mean_t += T * a * t; wsum += T * a;
        T *= 1.0 - a;
        if (T < 0.015) { T = 0.0; break; }
        t += st;
    }
    #undef STEP_AT
    float alpha = 1.0 - T;
    // THE SMOKE'S SHADOW on what the ray ends on inside the grid (the road, the car): the sun's share that
    // the smoke above takes away there; the sky's share too, less.
    float shade = 0.0;
    if (hit_scene && SV.par.w > 0.0) {
        vec3 ps = ro + rd * (t_scene - 0.06);
        vec3 q3 = (ps - SV.org3.xyz) / g_ext3;
        if (all(greaterThan(q3, vec3(0.0))) && all(lessThan(q3, vec3(1.0)))) {
            // (a little over the ground: the light volume's cell that holds the ground itself is half in it)
            float w2 = sv_fade2((ps - SV.org2.xyz) / g_ext2);
            float w1 = w2 > 0.0 ? sv_fade((ps - SV.org.xyz) / g_ext) : 0.0;
            vec3 pl = ps + vec3(0.0, mix(mix(1.2, 0.30, w2), 0.06, w1), 0.0);
            At B;
            B.q1 = (pl - SV.org.xyz) / g_ext; B.q2 = (pl - SV.org2.xyz) / g_ext2; B.q3 = (pl - SV.org3.xyz) / g_ext3;
            B.w1 = w1; B.w2 = w2; B.w3 = 1.0;
            float od, od_sky; vec3 lamps;
            sv_light(pl, B, od, od_sky, lamps);
            float f = sv_fade3(vec3(q3.x, 0.3, q3.z));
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
