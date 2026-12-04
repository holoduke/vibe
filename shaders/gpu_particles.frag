#version 460
// GPU particles, shaded (gpu_particles.vert builds the quads). Premultiplied alpha into the lit HDR
// picture (blend ONE, ONE_MINUS_SRC_ALPHA; alpha 0 = light added). Smoke, dust and exhaust are lit
// from the froxel fog volume as the FX smoke is (fx_fog.glsl: the sun's visibility at the particle -
// shadows of trees, buildings and clouds - and the lamps' light) and fogged for their own distance;
// all are soft where they meet the scene behind them (the scene's depth) and fade near the lens.
#extension GL_GOOGLE_include_directive : require
#define GPUP_SET 1
#include "depth_conv.glsl"
#include "scene_ubo.glsl"
#include "gpu_particles.glsl"
layout(set = 0, binding = 29) uniform sampler2D u_scene_depth;
#include "fx_fog.glsl"

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec2 vUv;
layout(location = 2) flat in vec4 vColor;
layout(location = 3) flat in vec4 vData;
layout(location = 4) flat in vec3 vRight;
layout(location = 5) flat in vec3 vUp;
layout(location = 0) out vec4 outColor;
layout(push_constant) uniform DPC { ivec4 d; } dpc;   // x 1 = this is the half-resolution pass (gpu_particles_gpu.cpp)

// The full-resolution pixel this fragment stands for (the half pass: the top-left of its 2 x 2).
vec2 g_fpx;
// fx_fog.glsl fxf_fog for that pixel (fxf_fog reads gl_FragCoord, which is the half picture's in the half pass).
vec3 gp_fog(vec3 c, float a, float d_p) {
    if (!fxf_on()) return c;
    vec2 uv = (g_fpx + (dpc.d.x == 1 ? 1.0 : 0.5)) * scene.viewport.zw;
    float zs = dz_std(texelFetch(u_scene_depth, ivec2(g_fpx), 0).r);
    float maxd = pfx_fx.d.fog1.w;
    float d_bg = maxd;
    if (zs < 0.9999999) {
        vec4 wf = pfx_fx.d.cur_rot_ivp * vec4(uv * 2.0 - 1.0, dz_buf(1.0), 1.0);
        vec3 rdir = normalize(wf.xyz / wf.w);
        d_bg = pfx_lin_depth(pfx_fx.d, zs) / max(dot(rdir, pfx_fx.d.fog3.xyz), 0.05);
    }
    d_bg = min(d_bg, maxd);
    if (d_p >= d_bg) return c;
    vec4 fp = fxf_integ(uv, d_p), fb = fxf_integ(uv, d_bg);
    float tb = max(fb.a, 0.05);
    return max((c * fp.a + a * (fp.rgb - fb.rgb)) / tb, vec3(0.0));
}

float h3(vec3 p) {
    p = fract(p * 0.3183099 + 0.1);
    p *= 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}
float vnoise(vec3 x) {
    vec3 i = floor(x), f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(h3(i), h3(i + vec3(1,0,0)), f.x), mix(h3(i + vec3(0,1,0)), h3(i + vec3(1,1,0)), f.x), f.y),
               mix(mix(h3(i + vec3(0,0,1)), h3(i + vec3(1,0,1)), f.x), mix(h3(i + vec3(0,1,1)), h3(i + vec3(1,1,1)), f.x), f.y), f.z);
}

void main() {
    int   kind = int(vData.w + 0.5) & 15;
    int   fl   = int(vData.w + 0.5) >> 4;
    float k    = vData.x, seed = vData.y, r = vData.z;
    vec3  V    = scene.camera_pos.xyz - vWorld;
    float dist = length(V);
    V /= max(dist, 1e-4);
    // soft against the scene behind (view depths: the scene's from its depth, this fragment's from w;
    // the half pass: the nearest of the four full-resolution depths under it)
    bool half_pass = dpc.d.x == 1;
    g_fpx = half_pass ? floor(gl_FragCoord.xy) * 2.0 : floor(gl_FragCoord.xy);
    float d_scene = 1e9;
    for (int i = 0; i < (half_pass ? 4 : 1); ++i) {
        float raw = texelFetch(u_scene_depth, ivec2(g_fpx) + ivec2(i & 1, i >> 1), 0).r;
        if (dz_std(raw) < 0.9999999) d_scene = min(d_scene, scene.lp_params.x / (dz_std(raw) + scene.lp_params.y));
    }
    float d_here = 1.0 / max(gl_FragCoord.w, 1e-6);
    vec3 sun = scene.sun_color.rgb * scene.sun_color.a;
    vec3 L = normalize(scene.sun_direction.xyz);

    if (kind == K_SPARK) {
        // a hot fleck of metal: white-yellow, cooling to orange and red; light only (additive)
        float a = exp(-vUv.y * vUv.y * 3.0) * smoothstep(1.0, 0.55, abs(vUv.x));
        float cool = smoothstep(0.0, 1.0, k);
        vec3 c = mix(vec3(1.0, 0.86, 0.55) * 9.0, vec3(1.0, 0.28, 0.05) * 2.2, cool) * (1.0 - smoothstep(0.75, 1.0, k));
        c *= (fl & 1) != 0 ? 0.6 : 1.0;
        outColor = vec4(gp_fog(c * a * vColor.a, 0.0, dist), 0.0);
        return;
    }
    if (kind == K_SPRAY) {
        // a droplet's streak: a bright bead (the sky and the sun in it), soft across
        float a = exp(-vUv.y * vUv.y * 3.5) * smoothstep(1.0, 0.4, abs(vUv.x)) * (1.0 - k * k) * vColor.a * 0.8;
        float fvis; vec3 flocal;
        fxf_light(vWorld, -V, fvis, flocal);
        vec3 lit = sun * 0.30 * fvis + scene.sky_color.rgb * 0.55 + flocal * 0.3 + 0.02;
        a = clamp(a, 0.0, 1.0);
        outColor = vec4(gp_fog(lit * a, a, dist), a);
        return;
    }
    if (kind == K_DEBRIS) {
        // a chip of stone, earth or wood: a ragged flake with a flat facet turned by its seed
        float n = vnoise(vec3(vUv * 2.2, seed * 31.0));
        float rr = length(vUv) + (n - 0.5) * 0.7;
        if (rr > 0.85) discard;
        vec3 hn = normalize(vec3(fract(seed * 13.7) - 0.5, fract(seed * 7.31) - 0.5, fract(seed * 3.17) - 0.5) + vec3(0.0, 0.0, 0.0001));
        vec3 N = normalize(V * 0.8 + hn);
        float fvis; vec3 flocal;
        fxf_light(vWorld, -V, fvis, flocal);
        vec3 alb = vColor.rgb * (0.75 + 0.5 * n);
        vec3 lit = alb * (sun * fvis * max(dot(N, L), 0.0) * 0.9 + scene.sky_color.rgb * 0.5 + flocal * 0.6 + 0.02);
        float a = clamp(vColor.a * (1.0 - smoothstep(0.8, 1.0, k)), 0.0, 1.0);
        outColor = vec4(gp_fog(lit * a, a, dist), a);
        return;
    }
    // ---- puffs: smoke, dust, exhaust, flame
    float r2 = dot(vUv, vUv);
    if (r2 > 1.0) discard;
    vec3 q = vWorld * (1.4 / max(r, 0.2)) * 0.5 + vec3(seed * 40.0, -k * 1.5, seed * 17.0);
    float n = vnoise(q) * 0.6 + vnoise(q * 2.7) * 0.4;
    float body = exp(-r2 * 2.2) * smoothstep(0.12, 0.75, n + 0.55 * (1.0 - r2));
    body *= 1.0 - smoothstep(0.65, 1.0, r2);
    // (in over the first tenth of its life, out over the last 45 %)
    float life_a = smoothstep(0.0, 0.08, k) * (1.0 - smoothstep(0.55, 1.0, k));
    float soft = smoothstep(0.0, 0.15 + 0.6 * r, d_scene - d_here);
    float near = smoothstep(0.3 + 0.6 * r, 1.0 + 1.6 * r, d_here);
    if (kind == K_FLAME) {
        // flame: light (additive with a little cover), yellow core to orange-red edges, dying to dull red
        float hot = (1.0 - k) * (1.0 - k);
        vec3 c = mix(vec3(1.0, 0.30, 0.05), vec3(1.0, 0.72, 0.30), clamp(body * 1.6 * hot, 0.0, 1.0)) * (6.0 * hot + 0.4);
        float a = body * life_a * soft * near * vColor.a;
        outColor = vec4(gp_fog(c * a, 0.0, dist), a * 0.12);
        return;
    }
    if (kind == K_TYRE) {
        // TYRE SMOKE (2026-12-03): a billow, not a disc. The density is a 3-D noise field fixed to the
        // particle (its uv turns with it - gpu_particles.vert - and the third coordinate creeps with its
        // age, so the lumps evolve instead of sliding), warped by a second field so the lumps curl; it is
        // eaten away from the thin end as the particle ages (what a baked flipbook's later frames do).
        // Lit as a volume would be, without one: the sun through the density that lies towards it (one
        // more density tap along the sun's direction in the quad: the lit side bright, the far side and
        // the hollows dark - the job of a six-way light map), a forward-scattering lobe against the sun,
        // the sky from above, the fog volume's lamps and shadow (car beams, street lamps, the car's own
        // shadow as far as the froxels resolve it) and the listed small lamps (tail and brake lights).
        if (P.fluid2.x > 0.5) {
            // THE FLIPBOOK (second round; smoke_volume.cpp, tools/smoke/make_flipbook.py): a puff baked from a
            // fluid simulation, 64 frames over the particle's life, two of them blended along the baked
            // motion. Six pictures of it lit from right / above / front and left / below / behind: each
            // light - the sun, the sky, the ground's bounce, every lamp - weighs them by where it stands as
            // seen from the particle (its axes turn with it), so a lump keeps a lit flank and a dark hollow.
            bool mir = fract(seed * 13.7) > 0.5;
            float fr = 2.0 + clamp(k, 0.0, 1.0) * 60.99;
            float f0 = floor(fr), ft = fr - f0, f1 = min(f0 + 1.0, 63.0);
            vec2 uv = vUv * 0.5 + 0.5;
            uv.y = 1.0 - uv.y;
            if (mir) uv.x = 1.0 - uv.x;
            #define BOOK(f_, uv_, l_) textureLod(u_book, vec3((vec2(mod(f_, 8.0), floor(f_ / 8.0)) + clamp(uv_, vec2(0.006), vec2(0.994))) * 0.125, l_), 0.0)
            vec2 m0 = vec2(0.0), m1 = vec2(0.0);
            if (P.field.z > 1.5) {
                m0 = (BOOK(f0, uv, 2.0).rg - 0.5) * vec2(0.125, -0.125);
                m1 = (BOOK(f1, uv, 2.0).rg - 0.5) * vec2(0.125, -0.125);
            }
            vec2 ua = uv - m0 * ft, ub = uv + m1 * (1.0 - ft);
            vec4 A0 = mix(BOOK(f0, ua, 0.0), BOOK(f1, ub, 0.0), ft);
            vec4 A1 = mix(BOOK(f0, ua, 1.0), BOOK(f1, ub, 1.0), ft);
            #undef BOOK
            // (dense where it is young - the core at the wheel - and thinning fast to a haze that hangs)
            float la = smoothstep(0.0, 0.03, k) * (0.45 * (1.0 - k) + 0.55 * pow(1.0 - k, 2.5));
            float a = clamp(A0.a * la * soft * near * vColor.a * 2.8, 0.0, 0.97);
            // (inside the smoke volume the smoke is the volume's: the particle shows where the grid ends - smoke_volume.cpp)
            if (P.fluid2.y > 0.5 && (int(vData.w + 0.5) & 64) == 0) a *= 0.45 * (1.0 - sv_inside(vWorld));   // (0.45: what leaves the grid has thinned)   // (64: flag 4, another car's smoke)
            if (a <= 0.003) discard;
            vec3 Rx = mir ? -vRight : vRight;
            #define SIX(d_) (dot(A0.rgb, max(vec3(dot(d_, Rx), dot(d_, vUp), dot(d_, V)), 0.0) * max(vec3(dot(d_, Rx), dot(d_, vUp), dot(d_, V)), 0.0)) + dot(A1.rgb, max(-vec3(dot(d_, Rx), dot(d_, vUp), dot(d_, V)), 0.0) * max(-vec3(dot(d_, Rx), dot(d_, vUp), dot(d_, V)), 0.0)))
            float fvis; vec3 flocal;
            fxf_light(vWorld, -V, fvis, flocal);
            float mu = dot(-V, L);
            const float g = 0.5;
            float hg = (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * mu, 1.5) * 0.25;
            float all6 = (A0.r + A0.g + A0.b + A1.r + A1.g + A1.b) / 6.0;
            vec3 lamps = vec3(0.0);
            for (int i = 0; i < int(P.field.y + 0.5); ++i) {
                vec3 d = P.lamp[2 * i].xyz - vWorld;
                float dd = dot(d, d), R = P.lamp[2 * i].w;
                float att = max(1.0 - dd / (R * R), 0.0);
                vec3 dn = d * inversesqrt(max(dd, 1e-4));
                // (a glow in the smoke round the lamp: by the lit side towards it and a forward lobe, no hot point at the lamp itself)
                float ph = 0.6 + 0.8 * pow(max(dot(-V, dn), 0.0), 3.0);
                lamps += P.lamp[2 * i + 1].rgb * (att * att / (1.0 + 2.0 * max(dd, 0.6))) * (0.35 * all6 + 0.65 * SIX(dn)) * ph;
            }
            vec3 up3 = vec3(0.0, 1.0, 0.0);
            vec3 lit = vColor.rgb * (sun * fvis * SIX(L) * (0.50 + 0.7 * hg)
                                     + scene.sky_color.rgb * (0.42 * SIX(up3) + 0.08 * all6)
                                     + (sun * fvis * max(L.y, 0.0) * 0.10 + scene.sky_color.rgb * 0.05) * SIX(-up3)
                                     + flocal * (0.85 / (1.0 + 0.5 * max(flocal.r, max(flocal.g, flocal.b)))) * (0.4 + 0.6 * all6)
                                     + lamps + 0.012);
            #undef SIX
            outColor = vec4(gp_fog(lit * a, a, dist), a);
            return;
        }
        float q2 = P.field.z;                                   // (quality: 1 low - no warp, one density tap)
        float zc = seed * 31.0 + k * 2.2;
        vec2 uvw = vUv;
        if (q2 > 1.5) uvw += (vec2(vnoise(vec3(vUv * 1.1 + seed * 9.0, zc * 1.3)), vnoise(vec3(vUv * 1.1 + 17.0 + seed * 5.0, zc * 1.3))) - 0.5) * 0.55;
        float erode = mix(0.30, 0.66, k * k);
        #define TY_DENS(p_) (pow(max(1.0 - dot(p_, p_), 0.0), 1.3) * smoothstep(erode, erode + 0.26, vnoise(vec3((p_) * 1.9 + seed * 23.0, zc)) * 0.55 + vnoise(vec3((p_) * 4.6 - seed * 11.0, zc * 1.7)) * 0.30 + vnoise(vec3((p_) * 10.5 + seed * 3.0, zc * 2.3)) * 0.15 + 0.5 * (1.0 - dot(p_, p_))))
        float dens = TY_DENS(uvw);
        if (dens <= 0.002) discard;
        vec2 l2 = vec2(dot(L, vRight), dot(L, vUp));
        float toward = q2 > 1.5 ? TY_DENS(uvw + l2 * 0.28) : dens * (0.6 + 0.4 * max(1.0 - r2, 0.0));
        #undef TY_DENS
        // in fast, a long tail out; thinner as it has spread
        float la = smoothstep(0.0, 0.035, k) * pow(1.0 - k, 1.6);
        float a = clamp(dens * la * soft * near * vColor.a * 1.5, 0.0, 0.96);
        // the sun: what is left after the smoke that lies towards it, and after this particle's own depth
        float along = dot(V, L);                                // (> 0: the sun is behind the viewer - the near side is lit)
        float thick = sqrt(max(1.0 - r2, 0.0)) * dens;
        float shadow = exp(-2.4 * toward * vColor.a * 2.0) * mix(exp(-1.5 * thick * vColor.a * 2.0), 1.0, clamp(along * 0.5 + 0.5, 0.0, 1.0));
        float lump = clamp((dens - toward) * 1.6 + 0.5, 0.0, 1.0);           // (the density's slope towards the sun: a lump's lit flank)
        vec3 Np = normalize(vRight * vUv.x + vUp * vUv.y + V * sqrt(max(1.0 - r2, 0.0)));
        float fvis; vec3 flocal;
        fxf_light(vWorld, -V, fvis, flocal);
        float mu = dot(-V, L);
        const float g = 0.55;
        float hg = (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * mu, 1.5) * 0.25;
        float wrap = clamp(dot(Np, L) * 0.5 + 0.5, 0.0, 1.0);
        vec3 lamps = vec3(0.0);
        for (int i = 0; i < int(P.field.y + 0.5); ++i) {
            vec3 d = P.lamp[2 * i].xyz - vWorld;
            float dd = dot(d, d), R = P.lamp[2 * i].w;
            float att = max(1.0 - dd / (R * R), 0.0);
            lamps += P.lamp[2 * i + 1].rgb * (att * att / (1.0 + 4.0 * dd));
        }
        // (the sky's light reaches the lumps' outsides, less their hollows and the middle of a thick puff)
        // (white smoke scatters the light many times: its shaded side is never black - under 0.45 of the lit side it does not go)
        float open = 1.0 - 0.35 * dens * (1.0 - 0.5 * lump);
        vec3 lit = vColor.rgb * (sun * fvis * (0.45 + 0.55 * shadow) * (0.26 * wrap + 0.44 * lump + 0.75 * hg)
                                 + scene.sky_color.rgb * (0.30 + 0.20 * Np.y) * open
                                 + flocal * (0.85 / (1.0 + 0.5 * max(flocal.r, max(flocal.g, flocal.b)))) + lamps + 0.015);   // (a knee: a puff in a head lamp's beam at arm's length is bright, not a white screen)
        outColor = vec4(gp_fog(lit * a, a, dist), a);
        return;
    }
    // lit: a rounded puff (a normal from the quad's corner and the eye), the sun through the fog
    // volume's visibility with a forward-scattering lobe, the sky from above more than below
    vec3 Np = normalize(vRight * vUv.x + vUp * vUv.y + V * sqrt(max(1.0 - r2, 0.0)));
    float fvis; vec3 flocal;
    fxf_light(vWorld, -V, fvis, flocal);
    float mu = dot(-V, L);
    const float g = 0.35;
    float hg = (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * mu, 1.5) * 0.25;
    float wrap = clamp(dot(Np, L) * 0.5 + 0.5, 0.0, 1.0);
    vec3 alb = vColor.rgb;
    vec3 lit = alb * (sun * fvis * (0.55 * wrap + 0.6 * hg) + scene.sky_color.rgb * (0.42 + 0.18 * Np.y) + flocal * 0.75 + 0.02);
    // embers in young smoke from a fire (flag 2): a dull glow from inside early on
    if ((fl & 2) != 0) lit += vec3(1.0, 0.32, 0.06) * (2.5 * exp(-k * 14.0) * body);
    float a = clamp(body * life_a * soft * near * vColor.a, 0.0, 1.0);
    outColor = vec4(gp_fog(lit * a, a, dist), a);
}
