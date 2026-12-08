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
vec3 g_tint = vec3(1.0);      // the shade of the smoke at the last density looked up: its MARBLING (eighth round), or VIBE_SMOKE_STRIPES' bands
vec3 g_L;

// Where a world place lies in the three grids (0..1 each) and each finer grid's share there.
struct At { vec3 q1, q2, q3; float w1, w2, w3; };

// THE CARRIED DETAIL (sixth round, 2026-12-04; engine/smoke_volume.h seed_phase, detail_bands). Each grid carries,
// per cell, how far the air there has come since two moments in the past (dye.yzw, e.xyz); the noise is looked up
// where the air WAS at those moments, so its lumps travel, turn and are drawn out with the smoke; the two are started
// afresh in turn and blended so that the one about to start has no weight. Per grid: xy the two weights, z what
// keeps the blend's contrast; the two patterns' own places in the noise (new at every start).
vec3 g_sd[3];
vec3 g_oa[3], g_ob[3];
float g_pix;        // the width of a pixel of this picture at one metre
vec3 sv_hash3(float n) { return fract(sin(vec3(n * 12.9898, n * 78.233 + 1.7, n * 37.719 + 4.1)) * 43758.5453); }
void sv_seed_init() {
    for (int l = 0; l < 3; ++l) {
        float T = max(SV.seed[1 + l], 0.1);
        float x = SV.seed.x / T;
        float ph = fract(x);
        float wa = 1.0 - abs(2.0 * ph - 1.0), wb = 1.0 - wa;
        g_sd[l] = vec3(wa, wb, inversesqrt(wa * wa + wb * wb));
        g_oa[l] = sv_hash3(floor(x) * 2.0 + 17.0 * float(l)) * 23.0;
        g_ob[l] = sv_hash3(floor(x + 0.5) * 2.0 + 1.0 + 17.0 * float(l)) * 23.0;
    }
}
// which sizes of detail a place gets (engine/smoke_volume.h detail_bands: keep in step). `grain`: the smallest thing
// that can be told apart there - a pixel's width, or a share of the march's step when that is longer (lumps finer
// than the steps that look at them come out as a hatch from pixel to pixel, not as lumps).
vec4 sv_bands(float s0, float s1, float s2, float grain) {
    vec4 w = s0 * vec4(0.45, 0.55, 0.0, 0.0) + s1 * vec4(0.20, 0.45, 0.35, 0.0) + s2 * vec4(0.0, 0.20, 0.45, 0.35);
    vec3 seen = clamp(vec3(0.03, 0.12, 0.5) / max(grain, 1e-5) - 0.5, 0.0, 1.0);
    w.xyz *= seen;
    return w / max(w.x + w.y + w.z + w.w, 1e-5);
}

// THE KINDS' COLOUR against burnt rubber's (engine/smoke_volume.h kind_albedo: keep in step): f.x the dust's share, f.y the soot's -
// soot darkens out of proportion to its share (a little greys a whole plume).
bool g_want_kind = false;
float g_flame = 0.0;           // (the FLAME's share of the smoke at the last density looked up - 2026-12-07: a fire burns in the same fluid)
vec3 g_kind = vec3(1.0);       // (the kinds' colour at the last density looked up: sv_density lays it over g_tint after the particle layer's)
vec3 sv_kind_tint(vec2 f) {
    if (SV.kinds.y > 0.5) return vec3(f.x, f.y, 1.0 - max(f.x, f.y)) * 2.0;     // (VIBE_SMOKE_KIND_VIEW: red dust, green soot, blue neither)
    vec3 a = mix(SV.albedo.rgb, SV.dust_col.rgb, f.x);
    a = mix(a, SV.soot_col.rgb, pow(f.y, 0.6));
    return a / max(SV.albedo.rgb, vec3(1e-3));
}
// THE FLAME'S LIGHT (2026-12-07; engine/smoke_volume.h flame_colour: keep in step): x the flame's share of the smoke - 1 burning gas just
// come off the fire (yellow-white), orange as it burns, a dull red as it goes out; the share is how long it has burnt, which is how
// hot it still is. Radiance (HDR) the step adds per its opacity.
vec3 sv_flame(float x) {
    x = clamp(x, 0.0, 1.0);
    vec3 c = mix(vec3(0.55, 0.06, 0.01), vec3(1.0, 0.36, 0.07), smoothstep(0.05, 0.45, x));
    c = mix(c, vec3(1.0, 0.78, 0.42), smoothstep(0.55, 0.95, x));
    return c * (SV.kinds.z * x * sqrt(x));
}

// The density at a world place. Three grids (engine/smoke_volume.h): the finest round the wheels, the cloud,
// the field; w1 is the finest grid's share there against the cloud's, w2 the cloud's against the field's, w3 the
// field's against nothing. `grain`: see sv_bands. `smooth_d`: the density as the grids hold it, before the detail.
float sv_density_grid(vec3 p, float grain, out At A, out float smooth_d) {
    g_tint = vec3(1.0); g_kind = vec3(1.0); g_flame = 0.0;
    smooth_d = 0.0;
    A.q3 = (p - SV.org3.xyz) / g_ext3;
    A.q2 = (p - SV.org2.xyz) / g_ext2;
    A.q1 = (p - SV.org.xyz) / g_ext;
    A.w1 = 0.0; A.w2 = 0.0;
    A.w3 = sv_fade3(A.q3);
    if (A.w3 <= 0.0) return 0.0;
    A.w2 = sv_fade2(A.q2);
    vec4 d3 = A.w2 < 1.0 ? textureLod(u_sv_dye3, A.q3, 0.0) : vec4(0.0), d2 = vec4(0.0), d1 = vec4(0.0);
    float dx = d3.x;
    if (A.w2 > 0.0) {
        A.w1 = sv_fade(A.q1);
        if (A.w1 < 1.0) d2 = textureLod(u_sv_dye2, A.q2, 0.0);
        if (A.w1 > 0.0) d1 = textureLod(u_sv_dye, A.q1, 0.0);
        dx = mix(dx, mix(d2.x, d1.x, A.w1), A.w2);
    }
    float dens = dx * A.w3;
    if (dens <= 0.002) return 0.0;
    smooth_d = dens * SV.look.y;
    // whose carried patterns: the grid that holds most of the smoke here
    float s0 = A.w1 * A.w2, s1 = (1.0 - A.w1) * A.w2, s2 = 1.0 - A.w2;
    vec3 ca, cb, sd; float turb;
    if (s0 >= max(s1, s2)) { vec4 e = textureLod(u_sv_e, A.q1, 0.0); ca = p - d1.yzw + g_oa[0]; cb = p - e.xyz + g_ob[0]; sd = g_sd[0]; turb = e.w; }
    else if (s1 >= s2)     { vec4 e = textureLod(u_sv_e2, A.q2, 0.0); ca = p - d2.yzw + g_oa[1]; cb = p - e.xyz + g_ob[1]; sd = g_sd[1]; turb = e.w; }
    else                   { vec4 e = textureLod(u_sv_e3, A.q3, 0.0); ca = p - d3.yzw + g_oa[2]; cb = p - e.xyz + g_ob[2]; sd = g_sd[2]; turb = e.w; }
    // THE LOBES: round lumps on the sizes this place gets, the two carried patterns blended. b: 0 a crease .. 1 a crown.
    vec4 bw = sv_bands(s0, s1, s2, grain);
    const vec4 kFr = vec4(1.0 / 0.36, 1.0 / 1.44, 1.0 / 5.76, 1.0 / 23.04);
    float b = 0.0, w2s = 0.0;
    int kwarp = s1 >= s2 ? 2 : 3;
    vec3 wv = vec3(0.0);
    for (int k = 0; k < 4; ++k) {
        if (bw[k] < 0.05) continue;
        vec3 na = sd.x > 0.02 ? textureLod(u_sv_noise, ca * kFr[k], 0.0).rgb : vec3(0.5);
        vec3 nb = sd.y > 0.02 ? textureLod(u_sv_noise, cb * kFr[k] + 0.37, 0.0).rgb : vec3(0.5);
        vec3 n = ((na - 0.5) * sd.x + (nb - 0.5) * sd.y) * sd.z;
        b += bw[k] * n.r;
        w2s += bw[k] * bw[k];
        if (k == kwarp) wv = n;
    }
    b = clamp(0.5 + 0.95 * b * inversesqrt(max(w2s, 1e-4)), 0.0, 1.0);
    // THE MARBLING (eighth round, 2026-12-04). Smoke as opaque as a tyre's shows nothing of what goes on inside it: a roll of
    // one even smoke turns invisibly, and thick and thin sheets wound into it are all opaque alike (tested: density cut to nothing
    // in bands 0.16 m apart did not show at all). What the eye follows on real smoke is its SURFACE: sheets of smoke made at
    // different moments, of different thickness and soot, wound round each other - greyer and whiter streaks that turn with the
    // roll. So the carried lumps (they turn with the air: smoke_fluid.comp pass 1) also shade the smoke where it is seen, a crease
    // greyer than a crown, the more the fresher (more turbulent) the smoke; calm old haze is left even.
    g_tint = vec3(1.0 - SV.misc.z * smoothstep(0.62, 0.12, b) * (0.35 + 0.65 * clamp(turb, 0.0, 1.0)));
    // (VIBE_SMOKE_STRIPES: level stripes 0.16 m apart where the air WAS at the pattern's start - they turn as the air does)
    //  coloured: red and blue bands 0.3 m apart - colour is seen at the smoke's surface however opaque it is behind)
    if (SV.look3.w > 0.5) { float sa = step(0.5, fract(ca.y / 0.3)), sb = step(0.5, fract(cb.y / 0.3)); g_tint = mix(vec3(1.0, 0.25, 0.2), vec3(0.2, 0.35, 1.0), sd.x * sa + sd.y * sb); }
    // THE KINDS OF SMOKE (2026-12-04): what share of the smoke here is a wheel's dust and an engine's soot - the grids carry both
    // times the density (smoke_fluid.comp t0), read where and as the density was - colours it (only on the look that is drawn)
    if (g_want_kind && (SV.kinds.x > 0.5 || SV.kinds.y > 0.5)) {
        vec3 kx = A.w2 < 1.0 ? textureLod(u_sv_kind3, A.q3, 0.0).xyz : vec3(0.0);
        if (A.w2 > 0.0) {
            vec3 k2 = A.w1 < 1.0 ? textureLod(u_sv_kind2, A.q2, 0.0).xyz : vec3(0.0);
            vec3 k1 = A.w1 > 0.0 ? textureLod(u_sv_kind, A.q1, 0.0).xyz : vec3(0.0);
            kx = mix(kx, mix(k2, k1, A.w1), A.w2);
        }
        vec3 ks = clamp(kx / max(dx, 1e-4), 0.0, 1.0);
        g_kind = sv_kind_tint(ks.xy);
        g_flame = ks.z;
    }
    // THE COARSER GRIDS' SMOKE IS MOVED by the same carried noise (their widest lumps) before it is looked up, by a
    // good half of a cell: a grid of 0.4 m or 1.6 m cells read between its cells has flat faces and straight edges,
    // which the eating below then cut out as facets - a cloud of broken glass. Moved about, the faces bulge.
    if (s0 < 0.98) {
        vec3 pw = p + wv * (2.4 * mix(SV.org3.w, SV.org2.w, A.w2) * (1.0 - s0));
        float x3 = A.w2 < 1.0 ? textureLod(u_sv_dye3, (pw - SV.org3.xyz) / g_ext3, 0.0).x : 0.0;
        float x2 = A.w2 > 0.0 && A.w1 < 1.0 ? textureLod(u_sv_dye2, (pw - SV.org2.xyz) / g_ext2, 0.0).x : 0.0;
        dens = mix(x3, mix(x2, d1.x, A.w1), A.w2) * A.w3;
        smooth_d = dens * SV.look.y;
        if (dens <= 0.002) return 0.0;
    }
    // EATEN INTO LOBES. Where the lumps' noise is low the smoke is taken away below a density that goes from a few
    // hundredths (a crown: all of it stays) to several units (a crease: only the thickest core stays) - on a scale of
    // powers, because smoke as opaque as a tyre's has its outline where the density is a few hundredths and its
    // body at several units: a fixed amount taken off (the rounds before) moved the outline by a finger's width and
    // left a fog bank. The more TURBULENT the air (the grid carries that), the deeper. Never all of it: thin smoke
    // with clean holes shows what is bright behind as blotches.
    float tc = clamp(turb, 0.0, 1.0);
    float g = SV.look3.x * mix(SV.misc.w, 1.0, tc);
    // (the density the eating turns about: fresh smoke is thick, smoke that has hung for a while is thin all through -
    //  eaten about the same density it was cut into rags; so it falls with the turbulence too, and the calmer the
    //  smoke the more of it is left in a hole)
    float thr = mix(0.07, 0.30, tc) * exp2(g * 8.0 * (0.5 - b));
    float keep = smoothstep(0.5 * thr, 1.5 * thr, dens);
    // (and all through the body the smoke is thicker in a lobe and thinner between two - by 2.5 either way: that is
    //  what the light then shades, also in a cloud that has hung for a while and has no thin edge left to eat)
    return dens * mix(mix(0.45, 0.14, tc), 1.0, keep) * exp2(2.6 * g * (b - 0.5)) * SV.look.y;
}

// THE PARTICLE LAYER (ninth round, 2026-12-04; vk_engine/smoke_tracers.cpp, engine/smoke_tracers.h box_weight: keep in step).
// Where its box lies the smoke is what the tracers splatted - they carry the shape, every streak and curl turns with the air -
// and the grid's (with its carried noise) only towards the box's sides and top, where the grid takes over. Both are the
// same smoke: the tracers are made with the mass the finest grid's source puts in and thinned by the same dilution.
float g_trc_w = 0.0; vec3 g_trc_q = vec3(0.0);     // (the box's share and place at the last density looked up)
float sv_trc_w(vec3 p, out vec3 q) {
    q = (p - SV.torg.xyz) / SV.text.xyz;
    if (SV.torg.w < 0.5 || any(lessThanEqual(q, vec3(0.0))) || any(greaterThanEqual(q, vec3(1.0)))) return 0.0;
    float s = min(min(min(q.x, 1.0 - q.x) * SV.text.x, min(q.z, 1.0 - q.z) * SV.text.z), (1.0 - q.y) * SV.text.y) / 0.5;
    float t = clamp(s, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
// Inside a car's body (2026-12-08; engine/smoke_volume.h in_body: keep in step): no smoke - the simulation keeps it
// out, this takes what the grids' interpolation and the particle layer still put through a cabin's windows.
bool sv_in_car(vec3 p) {
    for (int b = 0; b < 4; ++b) {
        if (SV.cab_z[b].w <= 0.0) continue;
        vec3 d = p - SV.cab_c[b].xyz;
        float h = dot(d, SV.cab_y[b].xyz);
        float hw = h < -SV.cab_y[b].w + 0.32 ? SV.cab_c[b].w : SV.cab_x[b].w;
        if (abs(dot(d, SV.cab_x[b].xyz)) < hw && abs(dot(d, SV.cab_z[b].xyz)) < SV.cab_z[b].w && abs(h) < SV.cab_y[b].w) return true;
    }
    return false;
}
float sv_density(vec3 p, float grain, out At A, out float smooth_d) {
    float d = sv_density_grid(p, grain, A, smooth_d);
    if (sv_in_car(p)) { smooth_d = 0.0; return 0.0; }
    vec3 q;
    float wt = sv_trc_w(p, q);
    g_trc_w = wt; g_trc_q = q;
    if (wt <= 0.0) { g_tint *= g_kind; return d; }
    vec2 tr = textureLod(u_sv_trc, q, 0.0).xy;      // (x the tracers' density, y the dust's share of it - 2026-12-05: a wheel's dust is tracers too)
    float dt = tr.x * SV.look.y;
    // (the grid's smoke stays as a floor at half its density: tracers are dropped after 8 s and when they leave the box, the
    //  grid keeps what is left - so the cloud does not thin where the tracers end, and its life is the grid's)
    smooth_d = mix(smooth_d, max(dt, 0.5 * smooth_d), wt);
    g_tint = mix(g_tint, vec3(1.0) - 0.3 * (vec3(1.0) - g_tint), wt);
    // (the kinds after that: the grid's part of what is drawn here by the grid's kinds, the tracers' part by their own dust)
    float dg = max(max(dt, 0.5 * d), 1e-5);
    vec3 trk = g_want_kind && (SV.kinds.x > 0.5 || SV.kinds.y > 0.5) ? sv_kind_tint(vec2(clamp(tr.y / max(tr.x, 1e-6), 0.0, 1.0), 0.0)) : vec3(1.0);
    g_tint *= mix(g_kind, mix(trk, g_kind, clamp(0.5 * d / dg, 0.0, 1.0)), wt);
    g_flame *= mix(1.0, clamp(d / dg, 0.0, 1.0), wt);      // (the tracers carry no flame)
    return mix(d, max(dt, 0.5 * d), wt);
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
    return 0.25 * ph * exp(-od) + SV.look2.z * (0.45 * exp(-0.30 * od) + 0.30 * exp(-0.07 * od) + 0.25 * exp(-0.012 * od));
}
// (the two parts apart: x turned once, y turned many times)
vec2 sv_sun2(float mu, float od) {
    float ph = min(0.75 * hg1(mu, 0.55) + 0.25 * hg1(mu, -0.25), 4.0);
    return vec2(0.25 * ph * exp(-od), SV.look2.z * (0.45 * exp(-0.30 * od) + 0.30 * exp(-0.07 * od) + 0.25 * exp(-0.012 * od)));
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
    {   // (a pixel's width at one metre: the next pixel's ray against this one's)
        vec4 wq = SV.inv_vp * vec4((uv + vec2(0.0, float(D)) * scene.viewport.zw) * 2.0 - 1.0, dz_buf(0.5), 1.0);
        g_pix = length(normalize(wq.xyz / wq.w - ro) - rd);
    }
    sv_seed_init();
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
    // (ninth round: in the particle layer's box the shortest step is its cell - 4 cm - so the splatted streaks are not stepped over)
    vec3 tb0 = (SV.torg.xyz - ro) * inv, tb1 = (SV.torg.xyz + SV.text.xyz - ro) * inv;
    float tt0 = SV.torg.w > 0.5 ? max(max(min(tb0.x, tb1.x), min(tb0.y, tb1.y)), min(tb0.z, tb1.z)) : 1e9;
    float tt1 = SV.torg.w > 0.5 ? min(min(max(tb0.x, tb1.x), max(tb0.y, tb1.y)), max(tb0.z, tb1.z)) : -1e9;
    #define STEP_AT(t_) (sq * ((t_) > tt0 && (t_) < tt1 ? max(min(SV.look.w, SV.text.w * 1.1), (t_) * 0.004) : (t_) > ti0 && (t_) < ti1 ? max(SV.look.w, (t_) * 0.005) : (t_) > tm0 && (t_) < tm1 ? max(SV.ext2.w, (t_) * 0.008) : max(SV.ext3.w, (t_) * 0.012)))
    float t = t0 + 4.0 * STEP_AT(t0) * jit;

    vec3 sun = scene.sun_color.rgb * scene.sun_color.a;
    vec3 L = normalize(scene.sun_direction.xyz);
    g_L = L;
    // (the sky's light in the smoke has been scattered many times: half of its colour is gone - at a low sun
    //  the shaded side of the smoke was a strong blue; seventh round: 0.45 -> 0.7 with less light turned many times -
    //  the shaded side grey-blue, not bright white)
    vec3 sky = mix(vec3(dot(scene.sky_color.rgb, vec3(0.2126, 0.7152, 0.0722))), scene.sky_color.rgb, 0.7);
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
        float sm0;
        float grain = max(t * g_pix, 0.5 * (closely ? fine : coarse));
        g_want_kind = true;
        float d = sv_density(p, grain, A, sm0);
        g_want_kind = false;
        vec3 tint0 = g_tint;
        float fl0 = g_flame;
        float trc_w0 = g_trc_w; vec3 trc_q0 = g_trc_q;
        // (soft where it meets what is solid: the last few centimetres before the road, the car, a wall thin out.
        //  Seventh round: was 0.18 m - the dense smoke that hugs a car's tail was taken away for a hand's width, more
        //  at a grazing view, and the body showed through it in patches)
        d *= clamp((t_scene - t) / 0.05, 0.0, 1.0);
        // (thin by the smoke BEFORE its lobes: where that is next to nothing no lump can hide, whatever the step)
        bool thin = sm0 * kx * coarse < 0.03;
        float st;
        if (thin) {
            if (fine_n > 0) { --fine_n; st = fine; } else { st = coarse; was_thin = true; }
            // (eighth round: THE LAST STRETCH BEFORE A SURFACE in short steps. A long step whose end lay beyond the car's
            //  flank or the road ended the march before the smoke that hugs them was ever looked at - the taking back of a
            //  long step that lands in smoke never came, the loop had already run out. By the jitter, pixel by pixel: the
            //  body showed through the cloud in patches with a fine hatch.)
            if (t + st > t1 && st > fine) { st = fine; was_thin = false; }
            if (d * kx * st < 0.002) { last = st; t += st; ++since; continue; }
        } else {
            if (was_thin && fine_n == 0 && last > fine * 1.5) {
                t = max(t - last + fine * jit, t0);
                fine_n = int(last / fine) + 2; was_thin = false;
                continue;
            }
            st = clamp(0.20 / (max(d, 0.4 * sm0) * kx), fine, coarse);
            was_thin = false;
        }
        last = st;
        // (the fog volume's light - the car's shadow, the head lamps - changes slowly along the ray: every few steps of smoke)
        if (since >= 6) { fxf_light(p, rd, fvis, flocal); since = 0; }
        ++since;
        float od, od_sky; vec3 lamps;
        sv_light(p, A, od, od_sky, lamps);
        // (ninth round: in the particle layer's box the way to the sun through ITS smoke, at 8 cm - a roll's lit rim and dark
        //  core -, and a share of the grids' for what lies beyond the box)
        if (trc_w0 > 0.0) od = mix(od, textureLod(u_sv_trcL, trc_q0, 0.0).x * SV.look.y + 0.35 * od, trc_w0);
        // THE LOBES' OWN SHADE. The light volumes are coarse (0.2 m, 0.8 m, 3.2 m) and know the smoke only as the grids
        // hold it, without its lobes. So the smoke is looked at twice on the way to the sun - a lobe's width and three
        // of them - WITH its lobes, and what is there more or less than the smooth smoke the light volume counted is
        // added to or taken off the way to the sun: behind a lobe it is darker, where a crease opens towards the sun
        // the light comes in. That is what makes a crown bright and a crease grey.
        At As; float sm1;
        float ce = A.w2 * mix(SV.ext2.w * 1.8, SV.look2.x, A.w1) + (1.0 - A.w2) * SV.ext3.w * 2.0;
        float d1 = sv_density(p + L * (ce * 1.5), max(grain, 0.10 * ce / 0.12), As, sm1);
        float od_more = (0.5 * (d + d1) - 0.5 * (sm0 + sm1)) * (ce * 3.0) * kx * SV.look3.z;
        // (held: one look is a rough measure; and a hole takes off no more than two thirds of the way to the sun - the
        //  top of a column that had left the finest grid stood there blown out white)
        od_more = 3.5 * od_more * inversesqrt(12.25 + od_more * od_more);
        od = max(od + od_more, 0.34 * od);
        od_sky = max(od_sky + 0.5 * od_more, 0.34 * od_sky);
        vec2 s2 = sv_sun2(mu, od);
        // (thin smoke scatters the light fewer times than thick smoke does: the veil in a crease and at a lobe's rim is
        //  greyer than the crown beside it - by how much smoke lies within a hand's width)
        float body = 1.0 - exp(-(d + 0.5 * (d1 + sm0)) * kx * 0.16);
        vec3 S = sun * fvis * (s2.x + s2.y * mix(1.0, 0.35 + 0.65 * body, SV.look3.y));
        // the sky from above, the road's bounce from below (more near the road)
        float open = 0.62 * exp(-0.55 * od_sky) + 0.28 * exp(-0.12 * od_sky) + 0.10;
        // (the sky is not only overhead: the smoke the eye meets FIRST along its ray lies open to the half of the sky on
        //  the eye's side, whatever is above it - T is how open. Without this a cloud as opaque as tyre smoke, out of the
        //  sun, was lit by a tenth of the sky: near black against a low sun, 2026-12-04)
        //  (sixth round: times the lobes' own shade - a crease sees less sky than a crown)
        open = max(open, 0.72 * T * mix(1.0, 0.45 + 0.55 * exp(-0.35 * max(od_more, 0.0)), SV.look3.z > 0.0 ? 1.0 : 0.0));
        S += sky * (SV.look2.w * open);
        float low = exp(-max(p.y - SV.fwd.w, 0.0) * 1.3);
        S += (sun * fvis * max(L.y, 0.0) * 0.16 + sky * 0.10) * SV.albedo.a * low * exp(-0.4 * od);
        // lamps: the fog volume's (a knee: smoke in a beam at arm's length is bright, not a white screen), the small ones
        // (the fog volume knows nothing of the smoke: its lamps - mostly overhead - are shaded as the sky is, by the smoke
        //  above, so a billow under a street lamp has a lit top and a darker underside instead of one flat colour)
        S += flocal * (1.1 / (1.0 + 0.5 * max(flocal.r, max(flocal.g, flocal.b)))) * (0.30 + 0.70 * open);
        S += lamps * (0.30 + 0.45 * pow(max(dot(rd, normalize(SV.lamp_dir.xyz - p)), 0.0), 3.0));
        S += 0.010;
        // (FLAME - 2026-12-07: burning gas is mostly light - a fifth of the smoke's extinction - lit by itself, sv_flame)
        float a = 1.0 - exp(-d * kx * st * (1.0 - 0.8 * fl0));
        col += T * a * (S * alb * tint0 * (1.0 - fl0) + (fl0 > 0.002 ? sv_flame(fl0) : vec3(0.0)));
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
