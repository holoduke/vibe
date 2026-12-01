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
#define VL_MAX_LIGHTS 2048
#define VL_GRID       48
#define VL_MAX_REFS   32768

struct VlLight {
    vec4 pos_reach;   // xyz position, w reach (m)
    vec4 col_size;    // rgb colour x intensity, w the source's radius (m)
    vec4 dir_cos;     // xyz spot axis, w cos outer (< -1: all round)
    vec4 info;        // x falloff, y lamp slot or -1, z flags (1 shadow, 2 glow, 4 dipped beam, 8 skip), w cos inner
};
struct VlRegion {
    vec4    head;     // x, y the grid's corner (chart x, z), z cell side (m)
    ivec4   head2;    // x lights, y cells a side, z refs, w cap per cell
    VlLight light[VL_MAX_LIGHTS];
    uvec2   cell[VL_GRID * VL_GRID];
    uint    ref[VL_MAX_REFS];
};
layout(set = VL_SET, binding = VL_BINDING, std430) readonly buffer VibeLights { VlRegion vl_reg[]; };

#define VL_FLAG_SHADOW 1
#define VL_FLAG_GLOW   2
#define VL_FLAG_DIPPED 4
#define VL_FLAG_SKIP   8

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
        if ((vl_flags(L) & VL_FLAG_DIPPED) != 0)     // (a dipped beam: nothing above the axis)
            f *= 1.0 - smoothstep(-0.004, 0.012, fwd.y - L.dir_cos.y);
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

// ONE light of the cell's list by weight: kept with probability w / sum; wratio = sum / w.
int vl_pick(vec3 p, vec3 n, vec3 v, float u, out float wratio) {
    wratio = 0.0;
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

// The per-pixel stratified value for the pick and the shadow ray's point on the lamp: interleaved
// gradient noise stepped by the golden ratio every frame (salt decorrelates uses).
float vl_ign(vec2 px, int frame, float salt) {
    vec2 q = px + vec2(salt * 7.13, salt * 3.71);
    return fract(fract(52.9829189 * fract(dot(q, vec2(0.06711056, 0.00583715)))) + 0.61803399 * float(frame & 255));
}
