// SKIN, AN EYE AND A FIELD STONE ON MESHES (2026-12-11; cube.frag, after thatch_finish.glsl): the story's lizard and
// its stone (tools/story/make_lizard.py). A mesh part asks for one by its texture index (rocket.cpp kMats, the l_* rows).
// Since the third lizard (2026-12-11, agent "lizard") the lizard, its stone and the ground round it read the STORY'S
// ATLAS (scene binding 79, story/story_atlas.cpp - not a texture slot; loaded when a story scene first wants it):
//   -37  the skin: its own painted atlas (2048 px: scales by region, the pattern by whole scales, a normal map with
//        every scale, roughness, occlusion) at the part's uv
//   -38  the field stone: a scanned rock (ambientCG Rock047, CC0), tri-planar in the stone's own space, 0.62 m a repeat
//   -39  pebbles and gravel: the same scan at 0.25 m, each part from its own place in it
// The older procedural finishes below (-34 skin, -36 stone) stay for any model that asks for them; -35 is the eye:
//   -34  REPTILE SKIN. The uv is the lizard's own: u the way round the body (0 / 1 the belly's middle, 0.5 the spine),
//        v metres along it (head < -0.05 < trunk < 0.026 < tail; limbs and toes from 1.0 on). Scales by region:
//        small granular scales on the back (a cell noise), broad rectangular plates in rows on the belly, rings of
//        keeled scales round the tail, big shields on the head. Each scale is a dome (the normal from the height by the
//        surface's own derivatives: no tangents in the vertex format), the crevices between darker and rougher. The
//        colour: a sandy brown back with a row of dark blotches either side, each with a pale centre, flanks mottled
//        olive and grey, a paler belly; every scale its own tone. Layers finer than a pixel fade out (no shimmer).
//   -35  A LIZARD'S EYE: wet and glossy (it catches the light); its uv.y is the cosine from the eye's axis - a black
//        pupil, a golden-brown iris with radial streaks, a dark rim.
//   -36  A WEATHERED FIELD STONE, from the place in the world (it does not move): a pale granite with dark and light
//        grains, broad tone changes, pits, crusts of grey-green and a few orange lichen, earthier on its underside;
//        its relief from the same functions.
// Out: the colour and the normal in place; g_kit_rm (gse_kit.glsl: roughness, metal).
#ifndef VIBE_SKIN_FINISH_GLSL
#define VIBE_SKIN_FINISH_GLSL

layout(set = 0, binding = 79) uniform sampler2DArray u_story;      // (story/story_atlas.cpp: layers 0, 1 the skin, 2, 3 the stone)

bool sk_any(int i) { return i <= -34 && i >= -39; }

// A tangent-space normal nt (x along +u, y along +v of the uv) laid on the surface. The frame comes from the OBJECT-space
// position's derivatives (a few centimetres from the part's origin: exact - the world position at kilometres has a
// quarter-millimetre step, and the lizard's scales are a tenth of that across a pixel) and goes into the world by
// the part's own rotation (pc.model).
vec3 sk_nmap(vec3 Nw, vec2 uv, vec3 nt) {
    vec3 on = normalize(vObjectNormal);
    vec3 dpx = dFdx(vObjectPos), dpy = dFdy(vObjectPos);
    vec2 dux = dFdx(uv), duy = dFdy(uv);
    vec3 tu = dpx * duy.y - dpy * dux.y;
    vec3 tv = dpy * dux.x - dpx * duy.x;
    tu -= on * dot(tu, on); tv -= on * dot(tv, on);
    float lu = length(tu), lv = length(tv);
    if (lu < 1e-24 || lv < 1e-24) return Nw;
    float sg = (dux.x * duy.y - dux.y * duy.x) < 0.0 ? -1.0 : 1.0;
    vec3 no = tu / lu * (sg * nt.x) + tv / lv * (sg * nt.y) + on * nt.z;
    vec3 nw = normalize(mat3(pc.model) * no);
    return dot(nw, Nw) < 0.0 ? -nw : nw;
}

// The scan on the stone and the pebbles: tri-planar in the object's own space (its planes: x -> (z, y), y -> (x, z),
// z -> (x, y); tools/story/make_lizard.py tri_height lays the scan's relief into the stone's mesh the same way).
void sk_rock(vec3 Nw, float tile, vec3 off, out vec3 col, out vec3 N, out float rough, out float ao) {
    vec3 on = normalize(vObjectNormal);
    vec3 p = vObjectPos / tile + off;
    vec3 w = pow(abs(on), vec3(4.0)); w /= (w.x + w.y + w.z);
    vec4 cx = texture(u_story, vec3(p.zy, 2.0)), cy = texture(u_story, vec3(p.xz, 2.0)), cz = texture(u_story, vec3(p.xy, 2.0));
    vec4 nx = texture(u_story, vec3(p.zy, 3.0)), ny = texture(u_story, vec3(p.xz, 3.0)), nz = texture(u_story, vec3(p.xy, 3.0));
    vec4 c = cx * w.x + cy * w.y + cz * w.z;
    vec2 tx = nx.xy * 2.0 - 1.0, ty = ny.xy * 2.0 - 1.0, tz = nz.xy * 2.0 - 1.0;
    vec3 no = normalize(on + w.x * vec3(0.0, -tx.y, tx.x) * sign(on.x) + w.y * vec3(ty.x, 0.0, -ty.y) * sign(on.y) + w.z * vec3(tz.x, -tz.y, 0.0) * sign(on.z));
    vec3 nw = normalize(mat3(pc.model) * no);
    N = dot(nw, Nw) < 0.0 ? -nw : nw;
    col = pow(c.rgb, vec3(2.2));
    rough = c.a;
    ao = nx.b * w.x + ny.b * w.y + nz.b * w.z;
}

float sk_hash3(vec3 p) { return fract(sin(dot(p, vec3(127.1, 311.7, 74.7))) * 43758.5453); }
float sk_noise3(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = mix(mix(sk_hash3(i), sk_hash3(i + vec3(1, 0, 0)), f.x), mix(sk_hash3(i + vec3(0, 1, 0)), sk_hash3(i + vec3(1, 1, 0)), f.x), f.y);
    float b = mix(mix(sk_hash3(i + vec3(0, 0, 1)), sk_hash3(i + vec3(1, 0, 1)), f.x), mix(sk_hash3(i + vec3(0, 1, 1)), sk_hash3(i + vec3(1, 1, 1)), f.x), f.y);
    return mix(a, b, f.z);
}

// Four octaves, each turned against the last (a value noise alone shows its grid as square patches).
float sk_fbm3(vec3 p) {
    const mat3 R = mat3(0.00, 0.80, 0.60, -0.80, 0.36, -0.48, -0.60, -0.48, 0.64);
    float a = 0.5, s = 0.0;
    for (int i = 0; i < 4; ++i) { s += a * sk_noise3(p); p = R * p * 2.03 + 1.7; a *= 0.5; }
    return s / 0.9375;
}

// Cells: x the distance to the nearest centre, y to the second, z the nearest's id (0..1).
vec3 sk_cells(vec2 p, float jit) {
    vec2 ip = floor(p), fp = fract(p);
    float d1 = 9.0, d2 = 9.0, id = 0.0;
    for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
        vec2 o = vec2(float(i), float(j));
        vec2 c = o + 0.5 + (vec2(mf_hash(ip + o), mf_hash(ip + o + 17.3)) - 0.5) * jit;
        float d = length(c - fp);
        if (d < d1) { d2 = d1; d1 = d; id = mf_hash(ip + o + 5.1); }
        else if (d < d2) d2 = d;
    }
    return vec3(d1, d2, id);
}

// The normal bent by a height field h (metres) over the surface: the surface-gradient form, from screen derivatives.
vec3 sk_bump(vec3 N, vec3 wp, float h) {
    vec3 dpx = dFdx(wp), dpy = dFdy(wp);
    float hx = dFdx(h), hy = dFdy(h);
    vec3 r1 = cross(dpy, N), r2 = cross(N, dpx);
    float det = dot(dpx, r1);
    if (abs(det) < 1e-14) return N;
    vec3 grad = sign(det) * (hx * r1 + hy * r2);
    return normalize(abs(det) * N - grad);
}

void sk_surface(int idx, vec3 wp, vec2 uv, inout vec3 N, inout vec3 albedo) {
    if (idx == -37) {
        // the skin's atlas (make_lizard.py paint_atlas): colour + roughness, normal + occlusion
        vec4 c = texture(u_story, vec3(uv, 0.0));
        vec4 n = texture(u_story, vec3(uv, 1.0));
        vec2 d = n.xy * 2.0 - 1.0;
        N = sk_nmap(N, uv, vec3(d, sqrt(max(1.0 - dot(d, d), 0.0))));
        albedo *= pow(c.rgb, vec3(2.2)) * mix(0.45, 1.0, n.b);
        g_kit_rm = vec2(clamp(c.a, 0.05, 1.0), 0.0);
        return;
    }
    if (idx == -38 || idx == -39) {
        // the stone (-38, a repeat of 0.62 m: make_lizard.py stone) and the pebbles and gravel (-39, 0.25 m, each
        // part from its own place in the scan)
        vec3 off = idx == -39 ? fract(pc.model[3].xyz * vec3(0.731, 0.0, 0.517)) * 3.0 : vec3(0.0);
        vec3 col, Nr; float r, ao;
        sk_rock(N, idx == -38 ? 0.62 : 0.25, off, col, Nr, r, ao);
        N = Nr;
        if (idx == -38) {
            // (2026-12-11, liz5: THE STONE'S TOP IS PALER THAN ITS SIDES - the scan's dark moss lay in blotches over the top,
            //  and the lizard's shadow on it could not be told from them. On faces that look up the colour goes two fifths of the way
            //  to the scan's pale stone, its own light and dark kept at a quarter; the sides keep their moss.)
            float up = smoothstep(0.55, 0.90, normalize(vObjectNormal).y);
            float lum = dot(col, vec3(0.3, 0.6, 0.1));
            col = mix(col, vec3(0.50, 0.45, 0.36) * clamp(lum / 0.25, 0.75, 1.25), 0.4 * up);
        }
        albedo *= col * mix(0.5, 1.0, ao);
        g_kit_rm = vec2(clamp(r, 0.3, 1.0), 0.0);
        return;
    }
    if (idx == -35) {
        float c = uv.y;
        float streak = mf_noise(vec2(uv.x * 60.0, c * 6.0));
        vec3 rim = vec3(0.030, 0.024, 0.018);
        vec3 iris = mix(vec3(0.34, 0.20, 0.06), vec3(0.62, 0.44, 0.16), streak) * (0.75 + 0.25 * smoothstep(0.72, 0.88, c));
        vec3 col = mix(rim, iris, smoothstep(0.66, 0.74, c));
        col = mix(col, vec3(0.006), smoothstep(0.915, 0.935, c));      // the pupil
        albedo = col;
        g_kit_rm = vec2(0.05, 0.0);
        return;
    }
    if (idx == -36) {
        // the stone: grains, tones, pits and lichen from the world position (cm scale)
        vec3 p = wp * 9.0;
        float big = sk_fbm3(p * 0.4);
        float grain = sk_noise3(wp * 260.0);
        float fine = sk_noise3(wp * 70.0);
        vec3 col = mix(vec3(0.36, 0.33, 0.29), vec3(0.55, 0.51, 0.45), big);
        col *= 0.86 + 0.28 * fine;
        col *= 0.90 + 0.20 * grain;                                                                  // grains: a fine salt and pepper, no specks
        // lichen: grey-green crusts on the upper faces, a few orange rosettes
        float up = smoothstep(-0.2, 0.6, N.y);
        float lich = smoothstep(0.60, 0.68, sk_fbm3(p * 1.6 + 11.0) * 0.8 + sk_noise3(wp * 120.0) * 0.2) * up;
        col = mix(col, vec3(0.53, 0.55, 0.45) * (0.85 + 0.3 * fine), lich * 0.7);
        float orange = smoothstep(0.80, 0.83, sk_noise3(p * 5.0 + 31.0)) * smoothstep(0.55, 0.7, sk_noise3(p * 0.7 + 3.0)) * up;
        col = mix(col, vec3(0.58, 0.40, 0.16), orange * 0.65);
        // earth on its underside, where it meets the ground
        col = mix(col, vec3(0.20, 0.16, 0.11), smoothstep(0.1, -0.6, N.y) * 0.65);
        // relief: broad undulation, grains, pits
        vec3 cp = sk_cells(wp.xz * 130.0 + wp.y * 40.0, 1.0);
        float pit = (1.0 - smoothstep(0.0, 0.22, cp.x)) * step(0.82, cp.z);
        float fw = length(fwidth(wp)) * 130.0;
        float kf = 1.0 - smoothstep(0.3, 1.0, fw);
        float h = big * 0.006 + fine * 0.0006 * (1.0 - smoothstep(0.3, 1.0, length(fwidth(wp)) * 70.0)) + (grain * 0.00012 - pit * 0.0006) * kf + lich * 0.00015;
        N = sk_bump(N, wp, h);
        albedo = col * mix(1.0, 0.7, pit * kf);
        g_kit_rm = vec2(mix(0.78, 0.9, lich), 0.0);
        return;
    }
    // ---- -34: reptile skin
    float d = abs(fract(uv.x) - 0.5) * 2.0;           // 0 on the spine, 1 the belly's middle
    float v = uv.y;
    bool limb = v > 0.6;
    bool tail = !limb && v > 0.026;
    bool headp = !limb && v < -0.050;
    float tail_k = tail ? clamp((v - 0.026) / 0.17, 0.0, 1.0) : 0.0;
    float belly = limb ? 0.0 : smoothstep(0.66, 0.80, d);
    // the scales: (around, along) counts per unit of u and metres of v
    vec2 q; float jit; bool rows = false;
    if (limb)        { q = vec2(uv.x * 18.0, v / 0.0011); jit = 0.9; }
    else if (headp)  { q = vec2(uv.x * (d < 0.45 ? 16.0 : 30.0), v / (d < 0.45 ? 0.0034 : 0.0018)); jit = 0.6; }
    else if (tail)   { q = vec2(uv.x * 30.0, v / 0.0024); jit = 0.0; rows = true; }
    else if (belly > 0.5) { q = vec2(uv.x * 26.0, v / 0.0030); jit = 0.0; rows = true; }
    else             { q = vec2(uv.x * 56.0, v / 0.0016); jit = 0.9; }
    float fwq = max(length(fwidth(q)), 1e-5);
    float k = 1.0 - smoothstep(0.30, 0.85, fwq);       // (fewer than ~2 pixels a scale: faded out)
    float edge, sid;
    if (rows) {
        // rectangular plates in rows, every row half a scale along from the last
        float r = floor(q.y);
        vec2 f = vec2(fract(q.x + 0.5 * mod(r, 2.0)), fract(q.y));
        sid = mf_hash(vec2(floor(q.x + 0.5 * mod(r, 2.0)), r));
        // (the scale overlaps the next: its back edge high, its front edge tucked under - a sawtooth along)
        edge = min(min(f.x, 1.0 - f.x) * 2.2, min(f.y * 3.0, (1.0 - f.y) * 1.2));
        edge = clamp(edge, 0.0, 1.0);
    } else {
        vec3 c = sk_cells(q, jit);
        sid = c.z;
        edge = clamp((c.y - c.x) * 1.9, 0.0, 1.0);
    }
    float dome = sqrt(edge) * (rows ? 0.75 + 0.25 * smoothstep(0.0, 1.0, fract(q.y)) : 1.0);
    // ---- colour
    vec3 back = vec3(0.35, 0.27, 0.17);
    vec3 flank = mix(vec3(0.29, 0.265, 0.185), vec3(0.34, 0.33, 0.30), mf_noise(vec2(uv.x * 7.0, v * 55.0)));
    vec3 bel = vec3(0.60, 0.57, 0.47);
    float dors = 1.0 - smoothstep(0.26, 0.42, d);
    vec3 col = mix(flank, back, dors);
    col = mix(col, bel, belly);
    if (limb) col = mix(vec3(0.28, 0.26, 0.18), vec3(0.36, 0.33, 0.27), mf_noise(vec2(uv.x * 5.0, v * 300.0)));
    // mottling: broad patches of olive, brown and grey over everything but the belly
    float m1 = mf_noise(vec2(uv.x * 11.0, v * 140.0)), m2 = mf_noise(vec2(uv.x * 23.0 + 3.0, v * 320.0));
    col *= mix(1.0, 0.78 + 0.44 * m1, 1.0 - belly);
    col = mix(col, col * vec3(0.95, 0.99, 0.86), smoothstep(0.55, 0.75, m2) * (1.0 - belly));      // olive cast
    col = mix(col, vec3(0.33, 0.32, 0.30) * (0.8 + 0.4 * m2), smoothstep(0.62, 0.80, m1) * 0.45 * (1.0 - belly));      // grey patches
    // the dark blotches either side of the spine (two rows), each with a pale centre; along the tail they fade
    if (!limb && !headp) {
        for (int s = 0; s < 2; ++s) {
            float lane = s == 0 ? 0.30 : 0.52;                    // (in d: dorsolateral, and lower on the flank)
            float along = v / (s == 0 ? 0.0105 : 0.0090) + float(s) * 0.5 + (uv.x > 0.5 ? 0.37 : 0.0);
            float jl = mf_hash(vec2(floor(along), float(s) + (uv.x > 0.5 ? 9.0 : 0.0)));
            vec2 bp = vec2((d - lane - (jl - 0.5) * 0.08) * 4.6, (fract(along) - 0.5) * (0.8 + 0.5 * jl));
            // (ragged: the edge wanders with a noise of its own, some blotches run into the next)
            float rag = mf_noise(vec2(uv.x * 90.0, v * 900.0)) - 0.5;
            float rb = length(bp * vec2(1.0, 1.1)) + 0.22 * rag + 0.12 * (m1 - 0.5);
            float blot = (1.0 - smoothstep(0.26, 0.40, rb)) * step(0.22, jl) * (1.0 - 0.85 * tail_k);
            float eye_s = (1.0 - smoothstep(0.05, 0.11, rb + 0.08 * rag)) * step(0.62, jl);
            col = mix(col, vec3(0.115, 0.088, 0.058), blot * 0.62);
            col = mix(col, vec3(0.50, 0.46, 0.37), eye_s * blot * 0.35);
        }
        // a pale line along the back's middle, broken
        col = mix(col, col * 1.25 + 0.02, (1.0 - smoothstep(0.03, 0.07, d)) * step(0.4, mf_noise(vec2(v * 220.0, 1.0))) * (1.0 - tail_k));
    }
    // every scale its own tone, a dark one here and there (salt and pepper); the crevices dark
    col *= mix(1.0, (0.82 + 0.36 * sid) * mix(1.0, 0.45, (1.0 - belly) * step(sid, 0.10)), k);
    col *= mix(1.0, mix(0.55, 1.0, smoothstep(0.0, 0.35, edge)), k);
    albedo = col;
    // ---- relief: each scale a dome about a fifth of a millimetre high
    float scale_m = limb ? 0.0011 : (tail ? 0.0024 : (headp ? 0.003 : (belly > 0.5 ? 0.003 : 0.0016)));
    float h = dome * scale_m * 0.16 * k;
    N = sk_bump(N, wp, h);
    g_kit_rm = vec2(mix(0.72, 0.42, smoothstep(0.1, 0.6, edge) * k), 0.0);
}
#endif
