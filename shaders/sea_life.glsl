// sea_life.glsl - the sea's life drawn by scatter.vert / scatter.frag (2026-12-01): sea grass and kelp
// swaying with the waves' ORBITAL motion (not the wind), fish milling in shoals, gulls circling over
// the shore, kelp rafts riding the waves. Placed on the GPU by tuft_place.comp ("THE SEA"); meshes in
// engine/scatter_sea_meshes.inl (parts 31..35). Needs scene_ubo.glsl. Our own rules - the reference
// game moves its plants by the wind only (notes outside the repo: dev/cd-shaders/seashore/REPORT.md).

const float kSeaGrassH = 0.9, kKelpH = 1.6;       // the plants' heights at scale 1 (scatter_sea_meshes.inl)

// The open sea's level (water_level.glsl: 1 m under the datum, plus the tide) - where the weed grows.
float sl_sea_level() { return scene.water_params.y + (SW_ON(8192) ? -1.0 + scene.water_sw2.z : 0.0); }
float sl_hash(float n) { return fract(sin(n) * 43758.5453); }

// THE WAVES AT THE BED. Linear wave theory: under a wave of height H, period T over water d deep, a
// water particle at zb over the bed moves to and fro along the wave's way by
//     xi = (H / 2) cosh(k zb) / sinh(k d) * sin(k x - w t)
// k from the dispersion relation (Eckart's approximation). The waves: the surf's height for the
// wind (water_surf.glsl su_h0: 0.013 W^2, 0.35 - 1.8 m; never over 0.78 d - they have broken by
// then), the period growing with the wind (5 - 11 s), plus a shorter wind sea at a third of it.
// dir: the way the waves run (toward the shore: tuft_place.comp turns the plants to face it).
// Returns the excursion (m) along dir at zb, and in `vel` its rate (m/s).
float sl_orbital(vec2 xz, vec2 dir, float d, float zb, float t, out float vel) {
    float W  = max(scene.water_wind.z, scene.water_sun.z);
    float dd = max(d, 0.3);
    float H  = min(clamp(0.013 * W * W, 0.35, 1.8), 0.78 * dd);
    float T  = clamp(5.0 + 0.3 * W, 5.0, 11.0);
    float xi = 0.0;
    vel = 0.0;
    for (int i = 0; i < 2; ++i) {
        float Ti = i == 0 ? T : T * 0.43;
        float Hi = i == 0 ? H : 0.3 * H;
        float w  = 6.2831853 / Ti;
        float k0 = w * w / 9.81;
        float k  = k0 / sqrt(max(tanh(k0 * dd), 1e-3));
        vec2  di = i == 0 ? dir : normalize(dir + vec2(-dir.y, dir.x) * 0.6);
        float A  = 0.5 * Hi * cosh(k * min(zb, dd)) / max(sinh(k * dd), 1e-3);
        float ph = k * dot(xz, di) - w * t + float(i) * 1.7;
        xi  += A * sin(ph);
        vel -= A * w * cos(ph);
    }
    return clamp(xi, -1.5, 1.5);
}

// A plant bent by the water: its stem a circular arc that turns by `a` (rad) from root to tip (its
// length kept), every point carried with the stem's frame. rel = the vertex about the root (world
// axes, scaled and turned), L = the plant's height, dir = the sway's way (unit, xz). The normal turns
// with it.
vec3 sl_bend(vec3 rel, inout vec3 n, vec2 dir, float L, float a, float flutter) {
    float y  = max(rel.y, 0.0);
    float s  = clamp(y / max(L, 1e-3), 0.0, 1.2);
    vec2  pp = vec2(-dir.y, dir.x);
    float o  = dot(rel.xz, dir), q = dot(rel.xz, pp);
    float as = a * s;
    float cx = abs(a) < 1e-3 ? 0.5 * a * s * s * L : L * (1.0 - cos(as)) / a;
    float cy = abs(a) < 1e-3 ? y : L * sin(as) / a;
    float ca = cos(as), sa = sin(as);
    float u  = o * ca, v = -o * sa;
    vec3  P  = vec3(dir.x * (cx + u), cy + v, dir.y * (cx + u)) + vec3(pp.x, 0.0, pp.y) * (q + flutter * s * s);
    float nd = dot(n.xz, dir), nq = dot(n.xz, pp);
    float nd2 = nd * ca + n.y * sa, ny2 = -nd * sa + n.y * ca;
    n = normalize(vec3(dir.x * nd2 + pp.x * nq, ny2, dir.y * nd2 + pp.y * nq));
    return P;
}

// SEA GRASS (part 31) and KELP (32): rooted at `base` on the bed, turned by `rot` to face the shore.
vec3 sl_weed(vec3 lp, inout vec3 n, vec3 base, float scale, float rot, bool kelp, float t) {
    float c = cos(rot), s = sin(rot);
    mat3  R = mat3(vec3(c, 0, s), vec3(0, 1, 0), vec3(-s, 0, c));
    vec3  rel = R * (lp * scale);
    n = R * n;
    vec2  dir = vec2(c, s);
    float L = (kelp ? kKelpH : kSeaGrassH) * scale;
    float d = sl_sea_level() - base.y;
    // (each blade a little out of step with its neighbours: the phase shifts with the blade's root)
    float jit = dot(lp.xz, vec2(9.1, 5.3)) * 0.35 + sl_hash(dot(base.xz, vec2(0.71, 1.37))) * 0.8;
    float vel;
    float xi = sl_orbital(base.xz, dir, d, 0.7 * L, t + jit, vel);
    // the lean: the tip follows the water's excursion (kelp, buoyant and stiffer, a little less);
    // the drag of the flow bends it further while the water moves fast
    float a = clamp((xi * (kelp ? 1.1 : 1.4) + 0.25 * vel) / max(L, 0.1), -1.3, 1.3);
    float flut = (kelp ? 0.06 : 0.03) * L * sin(3.1 * t + 9.0 * lp.y + jit * 4.0) * (0.3 + abs(vel));
    return base + sl_bend(rel, n, dir, L, a, flut);
}

// A FISH of a shoal (part 33): every fish of the mesh is built at the origin (x forward); its number
// (uv.y) gives it a place on a ring round the shoal's centre, which wanders slowly; the shoal mills
// one way (tint.r), each fish at its own radius, height and speed, the tail beating.
vec3 sl_fish(vec3 lp, inout vec3 n, float along, float idx, vec3 base, float scale, float rot, vec3 tint, float t) {
    vec3  ctr = base + vec3(2.4 * sin(0.11 * t + rot), 0.3 * sin(0.07 * t + 2.0 * rot), 2.4 * sin(0.083 * t + 1.7 * rot + 1.0));
    float h1 = sl_hash(idx * 7.13 + rot * 3.1), h2 = sl_hash(idx * 3.71 + 1.9 + rot), h3 = sl_hash(idx * 5.3 + 4.2 + rot * 2.0);
    float sg = tint.r > 0.5 ? 1.0 : -1.0;
    float rr = (0.45 + 0.95 * h1) * scale;
    float sp = 0.45 + 0.3 * h2;
    float ang = sg * (sp / rr) * t + 6.2831853 * h3;
    vec3  p = ctr + vec3(cos(ang) * rr, (h2 - 0.5) * 0.8 * scale + 0.06 * sin(1.3 * t + 6.0 * h3), sin(ang) * rr * 0.8);
    vec3  fwd = normalize(vec3(-sin(ang), 0.0, cos(ang) * 0.8) * sg);
    vec3  up = vec3(0.0, 1.0, 0.0);
    vec3  side = normalize(cross(fwd, up));
    // the tail's beat: a travelling wave, strongest at the tail (along -1)
    float tail = pow(clamp((0.3 - along) / 1.3, 0.0, 1.0), 1.5);
    float beat = sin(16.0 * t * (0.8 + 0.4 * h2) - 4.0 * along + 6.2831853 * h1);
    vec3  q = lp;
    q.z += 0.035 * tail * beat;
    n = normalize(fwd * n.x + up * n.y + side * n.z);
    return p + (fwd * q.x + up * q.y + side * q.z) * scale;
}

// A GULL (part 34): circling the place it was put at (the circle's middle), 10 - 26 m across, banked
// into the turn, gliding with bursts of wing beats; the outer wing bends further in a beat.
vec3 sl_gull(vec3 lp, inout vec3 n, float span, vec3 base, float scale, float rot, vec3 tint, float t) {
    float sg = tint.g > 0.5 ? 1.0 : -1.0;
    float R  = 10.0 + 16.0 * tint.r;
    float v  = 8.0 + 2.0 * tint.b;
    float ang = sg * (v / R) * t + rot;
    vec3  p = base + vec3(cos(ang) * R, 1.5 * sin(0.13 * t + rot * 2.0), sin(ang) * R);
    vec3  fwd = normalize(vec3(-sin(ang), 0.0, cos(ang)) * sg);
    vec3  inw = -normalize(vec3(cos(ang), 0.0, sin(ang)));      // (toward the circle's middle)
    float bank = 0.38;
    vec3  up = normalize(vec3(0.0, 1.0, 0.0) * cos(bank) + inw * sin(bank));
    vec3  side = normalize(cross(fwd, up));
    // wing beats in bursts, else a glide with the wings a little raised
    float burst = smoothstep(0.55, 0.85, sin(0.37 * t + rot * 3.0));
    float flap = burst * 0.6 * sin(6.2831853 * 2.7 * t + rot) + 0.07;
    vec3  q = lp;
    if (span > 0.01) {
        float th = flap * (1.0 + 0.7 * smoothstep(0.5, 1.0, span));
        float z0 = abs(q.z), sz = sign(q.z);
        q = vec3(q.x, q.y + z0 * sin(th), sz * z0 * cos(th));
        n = normalize(vec3(n.x, n.y * cos(th) - sz * sin(th) * 0.0, -sz * sin(th) * n.y + n.z * cos(th)));
    }
    n = normalize(fwd * n.x + up * n.y + side * n.z);
    return p + (fwd * q.x + up * q.y + side * q.z) * scale;
}
