// The light list (vk_engine/lights.cpp; layout and meaning in src/engine/vk_engine/state/lights.h,
// docs/ARCHITECTURE.md "Many lights"): every local light near the player in one storage buffer
// and a grid of cell lists round the eye. Needs scene_ubo.glsl first (the region and the switch
// are in scene.lp_flags). A pass binds the buffer where it likes: define VL_SET / VL_BINDING
// before including this (default: set 0, binding 26 - the deferred pass; the scene set has it
// at 65).
//
//   vl_on()                       the list is in use (else the old 24-slot loop: VIBE_OLD_LIGHTS=1)
//   vl_cell(p, first, count)      the cell list at p (x / z)
//   vl_light(i)                   light i of this frame
//   vl_at(L, p, ld, d)            its light arriving at p (colour x falloff x cone, before N.L
//                                 and shadow); ld = unit toward the light, d = the distance
//   vl_pick(p, n, v, u, w)        ONE light of the cell's list picked by weight (weighted
//                                 reservoir sampling; -1: none); w = sum / weight of the pick,
//                                 what its light is scaled by. n = 0: no N.L (fog).

#ifndef VL_SET
#define VL_SET 0
#endif
#ifndef VL_BINDING
#define VL_BINDING 26
#endif
#define VL_MAX_LIGHTS 4096
#define VL_GRID       48
#define VL_MAX_REFS   32768

struct VlLight {
    vec4 pos_reach;   // xyz position, w reach (m)
    vec4 col_size;    // rgb colour x intensity, w the source's radius (m)
    vec4 dir_cos;     // xyz spot axis, w cos outer (< -1: all round)
    vec4 info;        // x falloff, y lamp slot or -1, z flags (1 shadow, 2 glow, 4 dipped beam, 8 skip, 16 sprite), w cos inner
};
// A node of the light tree (lights.cpp TreeBuild; state/lights.h VlNode).
struct VlNode {
    vec4  bmin_lum;   // xyz the lights' lower corner, w their summed luminance
    vec4  bmax_reach; // xyz the upper corner, w the longest reach below
    vec4  cone;       // xyz mean spot axis, w cos of the half angle holding every cone (< -1: all round)
    ivec4 kids;       // x, y children (>= 0 a node, < 0 the light -(c + 1)), z lights below
};
struct VlRegion {
    vec4    head;     // x, y the grid's corner (chart x, z), z cell side (m)
    ivec4   head2;    // x lights, y cells a side, z refs, w cap per cell
    VlLight light[VL_MAX_LIGHTS];
    uvec2   cell[VL_GRID * VL_GRID];
    uint    ref[VL_MAX_REFS];
    ivec4   head3;    // x nodes (0: the grid), y the root, z, w the reuse buffer's size (0: none)
    vec4    head4;    // x, y the sprite band (m from the eye), z reuse taps
    VlNode  node[VL_MAX_LIGHTS];
};
layout(set = VL_SET, binding = VL_BINDING, std430) readonly buffer VibeLights { VlRegion vl_reg[]; };

#define VL_FLAG_SHADOW 1
#define VL_FLAG_GLOW   2
#define VL_FLAG_DIPPED 4
#define VL_FLAG_SKIP   8
#define VL_FLAG_SPRITE 16
#define VL_FLAG_FINE   32      // a set light over small things (a story's key and fill): its shadow ray starts 8 mm off the surface, not 6 cm
#define VL_FLAG_MATTE  64      // a set light from behind its subject: no highlight (deferred_lighting.frag)

bool vl_on() { return (scene.lp_flags.x & 16) != 0 && scene.lp_flags.y > 0; }
int  vl_region() { return scene.lp_flags.w; }
int  vl_flags(VlLight L) { return int(L.info.z + 0.5); }
VlLight vl_light(int i) { return vl_reg[vl_region()].light[i]; }

bool vl_cell(vec3 p, out uint first, out uint count) {
    first = 0u; count = 0u;
    int r = vl_region();
    vec4 h = vl_reg[r].head;
    int G = vl_reg[r].head2.y;
    ivec2 c = ivec2(floor((p.xz - h.xy) / h.z));
    if (G <= 0 || any(lessThan(c, ivec2(0))) || any(greaterThanEqual(c, ivec2(G)))) return false;
    uvec2 e = vl_reg[r].cell[c.y * G + c.x];
    first = e.x; count = e.y;
    return count > 0u;
}

// Light i's index in the cell list.
int vl_ref(uint k) { return int(vl_reg[vl_region()].ref[k]); }

vec3 vl_at(VlLight L, vec3 p, out vec3 ld, out float d) {
    vec3 to = L.pos_reach.xyz - p;
    d = length(to);
    ld = to / max(d, 1e-4);
    float r = L.pos_reach.w;
    if (d >= r) return vec3(0.0);
    float f;
    if (L.info.x > 0.0) f = pow(1.0 - d / r, L.info.x);
    else {
        float q = d / r; float w = 1.0 - q * q * q * q;
        float k = d / -L.info.x;
        f = w * w / (1.0 + k * k);
    }
    if (L.dir_cos.w >= -1.0) {                       // a spot
        vec3 fwd = -ld;
        float c = dot(fwd, L.dir_cos.xyz);
        f *= smoothstep(L.dir_cos.w, max(L.info.w, L.dir_cos.w + 1e-3), c);
        if ((vl_flags(L) & VL_FLAG_DIPPED) != 0) {   // (a dipped beam: nothing above the axis - but for the kink to the kerb's side, as scene_ubo.glsl car_beam_pattern)
            float kh = dot(fwd, normalize(vec3(-L.dir_cos.z, 0.0, L.dir_cos.x)));
            f *= 1.0 - smoothstep(-0.004, 0.012, fwd.y - L.dir_cos.y - clamp(kh, 0.0, 0.13) * 0.27);
            // (2026-12-05: and less steeply down - the road and the kerb in the car's first metres get the beam's
            //  lower part, not its hot spot: no white strip along a kerb beside a passing car)
            f *= mix(1.0, 0.35, smoothstep(0.02, 0.20, L.dir_cos.y - fwd.y));
        }
    }
    return L.col_size.rgb * f;
}

// The weight a light is picked by at p (the reference game's: luminance x falloff x N.L x a
// glossy lobe of a2 = 0.09; here diffuse + a 0.04 Fresnel share of that lobe). n = 0: no N.L.
float vl_weight(VlLight L, vec3 p, vec3 n, vec3 v) {
    if ((vl_flags(L) & VL_FLAG_SKIP) != 0) return 0.0;
    vec3 ld; float d;
    vec3 c = vl_at(L, p, ld, d);
    float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
    if (lum <= 1e-6) return 0.0;
    if (dot(n, n) < 0.5) return lum;
    float ndl = dot(n, ld);
    if ((vl_flags(L) & VL_FLAG_GLOW) != 0) return lum * max(0.3 + 0.7 * ndl, 0.0);
    if (ndl <= 0.0) return 0.0;
    vec3 h = normalize(ld + v);
    float nh = max(dot(n, h), 0.0);
    float t = nh * nh * (0.09 - 1.0) + 1.0;
    float D = 0.09 / (3.14159265 * t * t);
    return lum * ndl * (0.31831 + 0.04 * D);
}

// ============================================================================================
// THE LIGHT TREE (2026-12-01; lights.cpp, docs/ARCHITECTURE.md "Light from far away"): a binary
// tree over every light of the world, no radius round the player. A point walks it as a range
// query - a node is entered when the point is within the longest reach below it of the node's
// box - so every light that can reach the point is met, wherever the eye is. A node far from the
// point for its size (a cluster seen small: its box under a quarter of its distance) with four or
// more lights is not opened: ONE of its lights is drawn by importance, child by child (the
// reference game's walk: summed luminance / distance^2 x the bounds of N.L and of the cones), and
// counts as an estimate of the whole cluster (scaled by 1 / its probability).
// Light sprites (flag 16: windows, signs) and every light seen from beyond the far band (head4,
// ~150 - 250 m from the eye, dithered across the band) are summed exactly, unshadowed, diffuse
// only: the cheap class. The rest: the strongest found shaded exactly, one of the others picked.
// ============================================================================================
bool   vl_tree()       { return vl_reg[vl_region()].head3.x > 0; }
VlNode vl_node(int i)  { return vl_reg[vl_region()].node[i]; }

struct VlWalk {
    int   tk_i[4];  float tk_w[4];      // the strongest four met exactly
    int   ndet;                         // lights met exactly with a weight
    int   sel;      float psel;         // the reservoir of the rest: its pick and the pick's own weight
    float wsum;                         // ... its summed (resampling) weight
    bool  stoch;                        // a cluster's drawn light is in it
    vec3  sprite;                       // the light sprites' sum (light at the surface x N.L; x albedo by the caller)
    float u;
};
void vl_walk_init(inout VlWalk W, float u) {
    W.tk_i = int[4](-1, -1, -1, -1); W.tk_w = float[4](0.0, 0.0, 0.0, 0.0);
    W.ndet = 0; W.sel = -1; W.psel = 0.0; W.wsum = 0.0; W.stoch = false; W.sprite = vec3(0.0); W.u = u;
}
// Weighted reservoir sampling: i (target p_hat) with resampling weight wr.
void vl_res_add(inout VlWalk W, int i, float p_hat, float wr) {
    if (wr <= 0.0) return;
    W.wsum += wr;
    float pr = wr / W.wsum;
    if (W.u < pr) { W.sel = i; W.psel = p_hat; W.u = W.u / pr; }
    else          { W.u = (W.u - pr) / max(1.0 - pr, 1e-6); }
}
float vl_box_d2(vec3 p, vec3 lo, vec3 hi) { vec3 e = p - clamp(p, lo, hi); return dot(e, e); }
// cos(max(0, theta - beta)) for cos theta = ct, beta given by its cos / sin
float vl_cos_sub(float ct, float cb, float sb) {
    if (ct >= cb) return 1.0;
    return ct * cb + sqrt(max(0.0, 1.0 - ct * ct)) * sb;
}
// What a node can give at p, as a bound: its summed luminance / distance^2, x the most N.L any of
// its box can have, x the most its cones can send toward p (0 out of reach).
float vl_node_imp(VlNode N, vec3 p, vec3 n) {
    vec3  lo = N.bmin_lum.xyz, hi = N.bmax_reach.xyz;
    vec3  c = 0.5 * (lo + hi);
    float r = 0.5 * length(hi - lo);
    vec3  to = c - p;
    float d2 = dot(to, to), d = sqrt(d2);
    if (d - r >= N.bmax_reach.w) return 0.0;
    float dd = max(d2, r * r) + 0.25;
    if (d <= r) return N.bmin_lum.w / dd;
    vec3  dir = to / d;
    float sb = r / d, cb = sqrt(max(0.0, 1.0 - sb * sb));
    float bn = 1.0;
    if (dot(n, n) > 0.5) bn = max(vl_cos_sub(dot(n, dir), cb, sb), 0.0) + 0.02;      // (+: the glow lights' wrapped N.L)
    float be = 1.0;
    if (N.cone.w >= -1.0) {
        float x = acos(clamp(dot(N.cone.xyz, -dir), -1.0, 1.0)) - acos(clamp(N.cone.w, -1.0, 1.0)) - asin(clamp(sb, 0.0, 1.0));
        be = x >= 1.5707963 ? 0.0 : cos(max(x, 0.0));
    }
    return N.bmin_lum.w * bn * be / dd;
}
float vl_leaf_imp(int i, vec3 p, vec3 n) {
    VlLight L = vl_light(i);
    int fl = vl_flags(L);
    if ((fl & VL_FLAG_SKIP) != 0) return 0.0;
    vec3 ld; float d;
    float lum = dot(vl_at(L, p, ld, d), vec3(0.2126, 0.7152, 0.0722));
    if (lum <= 0.0 || dot(n, n) < 0.5) return max(lum, 0.0);
    float ndl = dot(n, ld);
    return lum * max((fl & VL_FLAG_GLOW) != 0 ? 0.3 + 0.7 * ndl : ndl, 0.0);
}
// A light met by the walk, with scale s (1: met exactly; else 1 / the probability it was drawn
// with). mode 0: sprites (and everything when far) into the sum, the rest into the four / the
// reservoir; mode 1 (vl_pick): everything into the reservoir.
void vl_walk_leaf(inout VlWalk W, int i, float s, vec3 p, vec3 n, vec3 v, bool far_px, int mode) {
    VlLight L = vl_light(i);
    int fl = vl_flags(L);
    if ((fl & VL_FLAG_SKIP) != 0) return;
    if (mode == 0 && ((fl & VL_FLAG_SPRITE) != 0 || far_px)) {
        // THE CHEAP LIGHT (the reference's light sprites): unshadowed, diffuse only - colour x
        // falloff x N.L (the sprite's own falloff is the windowed inverse square, lights.cpp)
        vec3 ld; float d;
        vec3 c = vl_at(L, p, ld, d);
        if (dot(c, c) <= 1e-12) return;
        float ndl = dot(n, ld);
        if ((fl & VL_FLAG_GLOW) != 0) ndl = 0.3 + 0.7 * ndl;
        W.sprite += c * (max(ndl, 0.0) * s);
        return;
    }
    float w = vl_weight(L, p, n, v);
    if (w <= 0.0) return;
    if (s != 1.0 || mode == 1) { vl_res_add(W, i, w, w * s); if (s != 1.0) W.stoch = true; return; }
    ++W.ndet;
    int ci = i; float cw = w;
    for (int t = 0; t < 4; ++t)
        if (cw > W.tk_w[t]) { int ti = W.tk_i[t]; float tw = W.tk_w[t]; W.tk_i[t] = ci; W.tk_w[t] = cw; ci = ti; cw = tw; }
    if (ci >= 0 && cw > 0.0) vl_res_add(W, ci, cw, cw);       // (fell out of the four: into the pick)
}
// ONE light of a cluster, drawn child by child in proportion to their importance.
void vl_walk_cluster(inout VlWalk W, int code, vec3 p, vec3 n, vec3 v, bool far_px, int mode, float u) {
    float pdf = 1.0;
    for (int k = 0; k < 40; ++k) {
        if (code < 0) { vl_walk_leaf(W, -code - 1, 1.0 / max(pdf, 1e-6), p, n, v, far_px, mode); return; }
        VlNode N = vl_node(code);
        int a = N.kids.x, b = N.kids.y;
        float ia = a < 0 ? vl_leaf_imp(-a - 1, p, n) : vl_node_imp(vl_node(a), p, n);
        float ib = b < 0 ? vl_leaf_imp(-b - 1, p, n) : vl_node_imp(vl_node(b), p, n);
        float t = ia + ib;
        if (t <= 0.0) return;
        float pa = ia / t;
        if (u < pa) { code = a; pdf *= pa; u = u / max(pa, 1e-6); }
        else        { code = b; pdf *= 1.0 - pa; u = (u - pa) / max(1.0 - pa, 1e-6); }
        u = clamp(u, 0.0, 0.999999);
    }
}
void vl_tree_walk(inout VlWalk W, vec3 p, vec3 n, vec3 v, bool far_px, int mode, float uc) {
    int stack[32];
    int sp = 0;
    stack[sp++] = vl_reg[vl_region()].head3.y;
    int visits = 0;
    while (sp > 0 && visits < 256) {
        int code = stack[--sp];
        ++visits;
        if (code < 0) { vl_walk_leaf(W, -code - 1, 1.0, p, n, v, far_px, mode); continue; }
        VlNode N = vl_node(code);
        float rch = N.bmax_reach.w;
        if (vl_box_d2(p, N.bmin_lum.xyz, N.bmax_reach.xyz) >= rch * rch) continue;     // (out of every light's reach below)
        if (N.kids.z >= 4) {
            vec3 ext = N.bmax_reach.xyz - N.bmin_lum.xyz;
            vec3 cc = p - 0.5 * (N.bmin_lum.xyz + N.bmax_reach.xyz);
            if (dot(ext, ext) < 0.0625 * dot(cc, cc)) {           // (a cluster seen small: one drawn by importance)
                vl_walk_cluster(W, code, p, n, v, far_px, mode, uc);
                uc = fract(uc + 0.61803399);
                continue;
            }
        }
        if (sp < 31) { stack[sp++] = N.kids.y; stack[sp++] = N.kids.x; }
    }
}
// Is p beyond the band where lights turn into sprites (dithered across it by u)?
bool vl_far(vec3 p, float u) {
    vec4 h = vl_reg[vl_region()].head4;
    float b = (distance(p, scene.camera_pos.xyz) - h.x) / max(h.y - h.x, 1.0);
    return b >= 1.0 || (b > 0.0 && u < b);
}

// ONE light of the cell's list by weight: kept with probability w / sum; wratio = sum / w.
// (With the tree: of every light that reaches p, clusters by one drawn light.)
int vl_pick(vec3 p, vec3 n, vec3 v, float u, out float wratio) {
    wratio = 0.0;
    if (vl_on() && vl_tree()) {
        VlWalk W;
        vl_walk_init(W, u);
        vl_tree_walk(W, p, n, v, false, 1, fract(u * 13.7 + 0.21));
        if (W.sel >= 0) wratio = W.wsum / max(W.psel, 1e-8);
        return W.sel;
    }
    uint first, count;
    if (!vl_on() || !vl_cell(p, first, count)) return -1;
    int sel = -1; float wsum = 0.0, wsel = 0.0;
    for (uint k = 0u; k < count; ++k) {
        int i = vl_ref(first + k);
        float w = vl_weight(vl_light(i), p, n, v);
        if (w <= 0.0) continue;
        wsum += w;
        float pr = w / wsum;
        if (u < pr) { sel = i; wsel = w; u = u / pr; }
        else        { u = (u - pr) / max(1.0 - pr, 1e-6); }
    }
    if (sel >= 0) wratio = wsum / max(wsel, 1e-8);
    return sel;
}

// STABLE LIGHTS ON A SURFACE (2026-12-01, the owner: "lights seem to be vibrating"): the ground
// under a road's lamps speckled frame to frame - with K = 1 or 2 shaded exactly, every further lamp
// reaching the pixel came only through the one random pick (scaled by sum / w up to 32), so a road
// with three or four lamps overlapping was mostly noise for the history to average.
// Now: the strongest four are kept; when the cell has at most four lights that reach p, ALL are
// shaded exactly (no pick, no noise - the usual case on a road or in a room); only beyond four are
// the strongest K exact and one of the rest picked (by `u`: the caller passes a per-pixel
// interleaved-gradient value stepped by the golden ratio each frame - stratified, so the history
// converges, not white noise), its scale capped at 8. Returns how many to shade; ids in sh_i,
// scales in sh_w.
const float kVlPickCap = 8.0;
// The exact count asked for (lp_params.w: -1 = by the path) and the test switch VIBE_TEST_LAMP_STILL
// (+1000: shadow rays aim at the lamp's centre - lights.cpp).
int  vl_K()     { float w = scene.lp_params.w; return int(w > 500.0 ? w - 1000.0 : w); }
bool vl_still() { return scene.lp_params.w > 500.0; }

// THE SOFT-SHADOW RAY TOWARD A LAMP (2026-12-01, the lamp-lit road speckled frame to frame - shown
// by VIBE_TEST_LAMP_STILL, which aimed every ray at the centre and took most of it away): the ray
// went to a random point in a CUBE of 2 x radius round the lamp and stopped 2.6 radii short of that
// point - so its end could come within 0.15 m of the lamp's centre, into the lamp's own head and
// arm, and an open road was shadowed by its own street lamp in some frames and not in others. Now
// the point is on the lamp's DISC as seen from p (perpendicular to the line to its centre) and the
// ray ends `clear` short of it, so it never comes nearer the centre than `clear`: the soft edge of
// a real shadow stays, the lamp's fixture no longer shadows. u1, u2 in [0, 1).
// Returns the direction; tmax gets the ray's length.
vec3 vl_shadow_ray(vec3 p, vec3 lpos, float lrad, float u1, float u2, out float tmax) {
    vec3 tc = lpos - p;
    float dc = max(length(tc), 1e-3);
    vec3 w = tc / dc;
    vec3 t1 = normalize(cross(w, abs(w.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    vec3 t2 = cross(w, t1);
    float r = vl_still() ? 0.0 : lrad * sqrt(u1);
    float a = 6.2831853 * u2;
    vec3 tj = tc + (t1 * cos(a) + t2 * sin(a)) * r;
    float dj = max(length(tj), 1e-3);
    tmax = max(dj - max(2.6 * lrad, 0.10), 0.05);
    return tj / dj;
}
int vl_select(vec3 p, vec3 n, vec3 v, int K, float u, out int sh_i[4], out float sh_w[4]) {
    sh_i = int[4](-1, -1, -1, -1);
    sh_w = float[4](1.0, 1.0, 1.0, 1.0);
    uint first, count;
    if (!vl_on() || !vl_cell(p, first, count)) return 0;
    int   tk_i[4] = int[4](-1, -1, -1, -1);
    float tk_w[4] = float[4](0.0, 0.0, 0.0, 0.0);
    int sel = -1, ncand = 0; float wsum = 0.0, wsel = 0.0;
    for (uint k = 0u; k < count; ++k) {
        int   ci = vl_ref(first + k);
        float cw = vl_weight(vl_light(ci), p, n, v);
        if (cw <= 0.0) continue;
        ++ncand;
        for (int t = 0; t < 4; ++t)
            if (cw > tk_w[t]) { int ti = tk_i[t]; float tw = tk_w[t]; tk_i[t] = ci; tk_w[t] = cw; ci = ti; cw = tw; }
        if (ci < 0 || cw <= 0.0) continue;
        wsum += cw;                                   // (fell out of the four: into the pick)
        float pr = cw / wsum;
        if (u < pr) { sel = ci; wsel = cw; u = u / pr; }
        else        { u = (u - pr) / max(1.0 - pr, 1e-6); }
    }
    int n_out = 0;
    if (ncand <= 4) {
        for (int t = 0; t < 4; ++t) if (tk_i[t] >= 0) { sh_i[n_out] = tk_i[t]; ++n_out; }
        return n_out;
    }
    K = clamp(K, 1, 3);
    for (int t = 0; t < 4; ++t) {
        if (t < K) { sh_i[n_out] = tk_i[t]; ++n_out; continue; }
        float cw = tk_w[t];                           // (the strongest four beyond K: into the pick too)
        wsum += cw;
        float pr = cw / wsum;
        if (u < pr) { sel = tk_i[t]; wsel = cw; u = u / pr; }
        else        { u = (u - pr) / max(1.0 - pr, 1e-6); }
    }
    if (sel >= 0) { sh_i[n_out] = sel; sh_w[n_out] = min(wsum / max(wsel, 1e-8), kVlPickCap); ++n_out; }
    return n_out;
}

// vl_select with the tree (falls back to the grid's vl_select): also the light sprites' sum
// (`sprite`: light x N.L at p, to be multiplied by the albedo) and, when one light was picked of
// the rest, which of the returned it is (`pick`, else -1) with the reservoir's sum and the pick's
// own weight (the neighbour reuse starts from them). u2: a second stratified value (the far band).
int vl_select_ex(vec3 p, vec3 n, vec3 v, int K, float u, float u2, out int sh_i[4], out float sh_w[4],
                 out vec3 sprite, out int pick, out float pick_wsum, out float pick_p) {
    sprite = vec3(0.0); pick = -1; pick_wsum = 0.0; pick_p = 0.0;
    if (!vl_on() || !vl_tree()) return vl_select(p, n, v, K, u, sh_i, sh_w);
    sh_i = int[4](-1, -1, -1, -1);
    sh_w = float[4](1.0, 1.0, 1.0, 1.0);
    VlWalk W;
    vl_walk_init(W, u);
    vl_tree_walk(W, p, n, v, vl_far(p, u2), 0, fract(u2 * 7.31 + 0.37));
    sprite = W.sprite;
    int nd = 0;
    for (int t = 0; t < 4; ++t) if (W.tk_i[t] >= 0) ++nd;
    bool rest = W.ndet > 4 || W.stoch;
    int n_out = 0;
    if (!rest) {
        for (int t = 0; t < 4; ++t) if (W.tk_i[t] >= 0) { sh_i[n_out] = W.tk_i[t]; ++n_out; }
        return n_out;
    }
    int Kx = W.ndet > 4 ? clamp(K, 1, 3) : min(nd, 3);
    for (int t = 0; t < 4; ++t) {
        if (W.tk_i[t] < 0) continue;
        if (t < Kx) { sh_i[n_out] = W.tk_i[t]; ++n_out; }
        else vl_res_add(W, W.tk_i[t], W.tk_w[t], W.tk_w[t]);
    }
    if (W.sel >= 0) {
        sh_i[n_out] = W.sel; sh_w[n_out] = min(W.wsum / max(W.psel, 1e-8), kVlPickCap);
        pick = n_out; pick_wsum = W.wsum; pick_p = W.psel;
        ++n_out;
    }
    return n_out;
}

// THE NEIGHBOUR REUSE (the reference's spatial pass, 32 neighbours within 32 px; here over LAST
// frame's picks, reprojected - one light pass, no pass of its own before it). A pass that defines
// VL_REUSE_BINDING (the deferred pass: 31) keeps per half-resolution pixel the light it picked of
// "the rest", its contribution weight W after the shadow ray (0 when the ray was blocked) and how
// many samples stand behind it (M); the next frame each pixel with a rest to pick from combines its
// own fresh pick with 32 such neighbours (ReSTIR's reservoir merge: weight p_hat_here x W x M,
// neighbours on another surface - distance, normal - or whose light has moved left out), so a
// pixel under many overlapping lights draws, over the neighbourhood, the lights that are seen, and
// its picks stop flickering. VIBE_NO_LIGHT_REUSE=1: off.
#ifdef VL_REUSE_BINDING
layout(set = VL_SET, binding = VL_REUSE_BINDING, std430) buffer VibeLightReuse { uvec4 vl_ru[]; };
const float kVlReuseMCap = 8.0;
bool vl_reuse_on() { return vl_tree() && vl_reg[vl_region()].head3.z > 0 && vl_reg[vl_region()].head4.z > 0.5; }
uint vl_pos_hash(vec3 p) {
    ivec3 q = ivec3(floor(p * 4.0));
    return (uint(q.x) * 73856093u) ^ (uint(q.y) * 19349663u) ^ (uint(q.z) * 83492791u);
}
uint vl_oct8(vec3 n) {
    n /= (abs(n.x) + abs(n.y) + abs(n.z));
    vec2 e = n.y >= 0.0 ? n.xz : (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    uvec2 q = uvec2(clamp(e * 0.5 + 0.5, 0.0, 1.0) * 255.0 + 0.5);
    return q.x | (q.y << 8);
}
vec3 vl_unoct8(uint b) {
    vec2 e = vec2(float(b & 255u), float((b >> 8) & 255u)) / 255.0 * 2.0 - 1.0;
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}
// Merge: own pick (sel, its weight p_own, the reservoir's sum wsum) with the neighbours round
// prev_px (this pixel in last frame's picture, pixels). The exact lights (excl[0 .. nex-1]) are
// not taken from a neighbour (they are shaded already). Returns the light; W its contribution
// weight (capped), M the samples behind it.
int vl_reuse(vec3 p, vec3 n, vec3 v, vec2 prev_px, int sel, float p_own, float wsum, int excl[4], int nex,
             float u, float ur, out float W, out float M) {
    int r = vl_region();
    ivec2 dims = vl_reg[r].head3.zw;
    int taps = int(vl_reg[r].head4.z + 0.5);
    int nl = vl_reg[r].head2.x;
    int rd = (scene.rt_flags.w + 2) % 3;                 // (last frame's region)
    float dist = distance(p, scene.camera_pos.xyz);
    int   y = sel;
    float py = p_own;
    float wtot = wsum;                                    // (own: p_hat x (wsum / p_hat) x 1)
    float Msum = 1.0;
    vec2  base = prev_px * 0.5;
    for (int k = 0; k < taps; ++k) {
        float a = (float(k) + ur) * 2.39996323;
        float rad = 16.0 * sqrt((float(k) + 0.5) / float(taps));       // (32 px at full resolution)
        ivec2 q = ivec2(base + vec2(cos(a), sin(a)) * rad);
        if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, dims))) continue;
        uvec4 e = vl_ru[rd * dims.x * dims.y + q.y * dims.x + q.x];
        int li = int(e.x & 0xFFFFu) - 1;
        if (li < 0 || li >= nl) continue;
        float Wn = uintBitsToFloat(e.y);
        if (!(Wn >= 0.0) || Wn > 1e6) continue;
        float dn = unpackHalf2x16(e.w & 0xFFFFu).x;
        if (abs(dn - dist) > 0.06 * dist + 0.15) continue;           // (another surface)
        if (dot(vl_unoct8(e.w >> 16), n) < 0.85) continue;
        VlLight L = vl_light(li);
        if (vl_pos_hash(L.pos_reach.xyz) != e.z) continue;           // (the light moved, or the list changed)
        bool ex = false;
        for (int t = 0; t < 4; ++t) if (t < nex && excl[t] == li) ex = true;
        if (ex) continue;
        float Mn = float(e.x >> 16);
        float ph = vl_weight(L, p, n, v);
        Msum += Mn;
        float w = ph * Wn * Mn;
        if (w <= 0.0) continue;
        wtot += w;
        float pr = w / wtot;
        if (u < pr) { y = li; py = ph; u = u / pr; }
        else        { u = (u - pr) / max(1.0 - pr, 1e-6); }
    }
    W = y >= 0 ? min(wtot / max(Msum * py, 1e-8), kVlPickCap) : 0.0;
    M = min(Msum, kVlReuseMCap);
    return y;
}
// Keep this pixel's pick for the next frame (one pixel of each 2 x 2 writes). li < 0: none.
// (vl_reuse_store_q: into the half-resolution pixel q whichever pixel of its 2 x 2 picked - the visibility pass's
//  pick, light_vis_pick.comp, is made by the 2 x 2's traced pixel, which goes round)
void vl_reuse_store_q(ivec2 q, vec3 p, vec3 n, int li, float W, float M);
void vl_reuse_store(ivec2 px, vec3 p, vec3 n, int li, float W, float M) {
    if (((px.x | px.y) & 1) != 0) return;
    vl_reuse_store_q(px >> 1, p, n, li, W, M);
}
void vl_reuse_store_q(ivec2 q, vec3 p, vec3 n, int li, float W, float M) {
    int r = vl_region();
    ivec2 dims = vl_reg[r].head3.zw;
    if (any(greaterThanEqual(q, dims))) return;
    int wr = scene.rt_flags.w % 3;
    uvec4 e = uvec4(0u);
    if (li >= 0) {
        e.x = uint(li + 1) | (uint(clamp(M, 1.0, kVlReuseMCap)) << 16);
        e.y = floatBitsToUint(max(W, 0.0));
        e.z = vl_pos_hash(vl_light(li).pos_reach.xyz);
        e.w = (packHalf2x16(vec2(distance(p, scene.camera_pos.xyz), 0.0)) & 0xFFFFu) | (vl_oct8(n) << 16);
    }
    vl_ru[wr * dims.x * dims.y + q.y * dims.x + q.x] = e;
}
#endif

// The per-pixel stratified value for the pick and the shadow ray's point on the lamp: interleaved
// gradient noise stepped by the golden ratio every frame (salt decorrelates uses).
float vl_ign(vec2 px, int frame, float salt) {
    vec2 q = px + vec2(salt * 7.13, salt * 3.71);
    return fract(fract(52.9829189 * fract(dot(q, vec2(0.06711056, 0.00583715)))) + 0.61803399 * float(frame & 255));
}
