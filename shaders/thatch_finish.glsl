// THATCH ON MESHES (2026-12-06; cube.frag, after gse_kit.glsl): the beach bar's straw roof
// (tools/beach/bar_roof.py). No texture and no texture slot: the stalks are worked out from the uv in
// metres - u ACROSS the stalks, v ALONG them - so they are sharp from as close as a player gets and
// cost no memory. A mesh part asks for one by its texture index (places/beach.cpp kBMats):
//   -30  THATCH seen from the side: stalks about 4 mm thick in bundles of 2 cm, each stalk its own
//        tone between weathered grey-brown, the part's tint and sun-bleached pale; dark slits between
//        stalks, a normal that follows each stalk's round back (the frame from the uv's screen
//        derivatives - no tangents in the vertex format), damp streaks that run down the slope.
//        Every layer fades out before it is finer than a pixel (it would only shimmer).
//   -31  PACKED STRAW SEEN END-ON (the eave's cut face, a roll's end): the stalks' cut ends, some hollow.
//   -32  A SINGLE HANGING STALK (the eave's fringe, a `sway_` part: its uv is cube.vert's sway weight
//        in x and the stalk's own key in y): one tone per stalk, darker at its root under the eave.
//        Flagged as foliage in the G-buffer, so deferred lighting gives it the leaves' wrap and the
//        light that comes THROUGH a thin stalk seen against the sun.
//   -33  -30 on a COURSE of the roof: v is the metres above the bundle's lower edge + 2, in a 16 m cell of
//        its own - the tips are sun-bleached, and toward where the next course lies over it the straw
//        is darker and greyer (what makes a thatched roof read as bands from afar).
// Out: the colour and the normal in place; g_kit_rm (gse_kit.glsl: roughness, metal); g_th_leaf.
#ifndef VIBE_THATCH_FINISH_GLSL
#define VIBE_THATCH_FINISH_GLSL

bool th_any(int i) { return i <= -30 && i >= -33; }

bool g_th_leaf = false;

void th_surface(int idx, vec3 wp, vec2 uv, inout vec3 N, inout vec3 albedo) {
    if (idx == -32) {
        float k = mf_hash(vec2(floor(uv.y * 8.0), 3.0));
        vec3 c = mix(vec3(0.85), vec3(1.15, 1.12, 1.02), smoothstep(0.60, 1.0, k));
        c = mix(c, vec3(0.42, 0.37, 0.30), smoothstep(0.40, 0.0, k));
        albedo *= c * mix(0.70, 1.0, smoothstep(0.0, 0.10, uv.x));
        g_kit_rm = vec2(0.55, 0.0);
        g_th_leaf = true;
        return;
    }
    if (idx == -31) {
        vec2 p = uv * 120.0;
        float fw = max(fwidth(p.x), fwidth(p.y));
        float fade = 1.0 - smoothstep(0.30, 0.90, fw);
        float pat = 0.62, id = 0.5;
        if (fade > 0.0) {
            vec2 ip = floor(p), fp = fract(p);
            float d = 9.0;
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
                vec2 o = vec2(float(i), float(j));
                vec2 c = o + vec2(mf_hash(ip + o), mf_hash(ip + o + 17.3));
                float dd = length(c - fp);
                if (dd < d) { d = dd; id = mf_hash(ip + o + 5.1); }
            }
            float ring = 1.0 - smoothstep(0.38, 0.56, d);                    // a stalk's cut end; between ends: dark
            float hole = (1.0 - smoothstep(0.08, 0.20, d)) * step(0.4, id);   // most are hollow
            pat = mix(0.62, mix(0.50, 1.0, ring) * mix(1.0, 0.55, hole) * (0.75 + 0.5 * id), fade);
        }
        albedo *= pat * (0.88 + 0.24 * mf_noise(uv * 28.0));
        albedo = mix(albedo, albedo * vec3(0.60, 0.57, 0.52), smoothstep(0.55, 0.85, mf_noise(uv * vec2(3.0, 9.0) + 4.0)) * 0.6);
        g_kit_rm = vec2(0.78, 0.0);
        return;
    }
    // the directions of growing u and v in the surface
    vec3 dpx = dFdx(wp), dpy = dFdy(wp);
    vec2 dux = dFdx(uv), duy = dFdy(uv);
    vec3 tu = dpx * duy.y - dpy * dux.y;
    tu -= N * dot(tu, N);
    float lu = length(tu);
    float c = uv.x, s = uv.y;
    float fwc = max(fwidth(c), 1e-6);
    // (stalks do not lie ruler-straight: the across coordinate wanders along them)
    float cw = c + 0.014 * (mf_noise(vec2(c * 13.0, s * 6.0)) - 0.5) + 0.05 * (mf_noise(vec2(c * 4.0, s * 0.8)) - 0.5);
    float x1 = cw * 240.0, i1 = floor(x1), f1 = fract(x1);
    float k1 = 1.0 - smoothstep(0.22, 0.75, fwc * 240.0);
    float seg1 = floor(s * 2.3 + mf_hash(vec2(i1, 1.0)) * 7.0);             // (a stalk shows for 0.4 m, then another)
    float h1 = mf_hash(vec2(i1, seg1));
    float prof1 = 1.0 - abs(f1 - 0.5) * 2.0;                                // 0 in the slit, 1 on the stalk's back
    float x2 = cw * 46.0 + 3.7, i2 = floor(x2), f2 = fract(x2);
    float k2 = 1.0 - smoothstep(0.22, 0.75, fwc * 46.0);
    float h2 = mf_hash(vec2(i2, floor(s * 1.1 + mf_hash(vec2(i2, 2.0)) * 5.0) + 40.0));
    float prof2 = 1.0 - abs(f2 - 0.5) * 2.0;
    // clumps of stalks, 7 cm: what is seen of the straw from ten to forty metres
    float x3 = cw * 15.0 + 1.3, i3 = floor(x3), f3 = fract(x3);
    float k3 = 1.0 - smoothstep(0.22, 0.75, fwc * 15.0);
    float h3 = mf_hash(vec2(i3, floor(s * 0.8 + mf_hash(vec2(i3, 3.0)) * 4.0) + 80.0));
    float prof3 = 1.0 - abs(f3 - 0.5) * 2.0;
    float thin = step(0.22, h1);                                             // (one stalk in five lies deeper: a gap)
    if (lu > 1e-12) {
        tu /= lu;
        float tilt = (f1 - 0.5) * 1.5 * k1 * thin + (f2 - 0.5) * 0.65 * k2 + (f3 - 0.5) * 0.40 * k3;
        N = normalize(N + tu * tilt);
    }
    float v = mix(0.5, h1, k1) * 0.62 + mix(0.5, h2, k2) * 0.38;
    vec3 dark = albedo * vec3(0.46, 0.43, 0.38), pale = albedo * vec3(1.26, 1.28, 1.26) + 0.015;
    vec3 col = mix(dark, albedo, smoothstep(0.05, 0.42, v));
    col = mix(col, pale, smoothstep(0.58, 0.95, v));
    float slit = (1.0 - smoothstep(0.0, 0.42, prof1)) * k1;
    col *= 1.0 - 0.60 * slit;
    col *= mix(1.0, 0.30, (1.0 - thin) * k1);
    col *= mix(1.0, 0.66 + 0.46 * smoothstep(0.0, 0.6, prof2), k2);
    col *= mix(1.0, (0.70 + 0.60 * h3) * (0.80 + 0.20 * smoothstep(0.0, 0.3, prof3)), k3);
    // the weather: grey-brown damp streaks down the slope; broad paler and darker patches
    float damp = smoothstep(0.52, 0.80, mf_noise(vec2(c * 2.2, s * 0.35)) * 0.7 + mf_noise(vec2(c * 9.0, s * 1.2)) * 0.3);
    col = mix(col, col * vec3(0.55, 0.52, 0.48), damp * 0.6);
    col *= 0.88 + 0.24 * mf_noise(vec2(c * 0.7 + 5.0, s * 0.6));
    if (idx == -33) {
        // every bundle its own tone: golden, sun-bleached, or weathered and damp
        float hk = mf_hash(vec2(floor(uv.y / 16.0), 7.0));
        col *= mix(mix(vec3(1.0), vec3(1.10, 1.22, 1.50), smoothstep(0.42, 0.62, hk)), vec3(0.62, 0.65, 0.74), smoothstep(0.76, 0.84, hk));
        float d = mod(uv.y, 16.0) - 2.0 + 0.10 * (mf_noise(vec2(c * 40.0, floor(uv.y / 16.0))) - 0.5);      // (the line is ragged: every stalk ends elsewhere)
        col = mix(col, col * vec3(1.22, 1.24, 1.26) + 0.02, 0.55 * (1.0 - smoothstep(0.0, 0.13, d)));
        col *= mix(vec3(1.0), vec3(0.50, 0.47, 0.44), smoothstep(0.15, 0.40, d));
    }
    albedo = col;
    g_kit_rm = vec2(mix(0.66, 0.50, prof1 * k1 * thin), 0.0);
}
#endif
