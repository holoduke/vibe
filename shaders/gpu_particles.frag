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
