// The visibility pass's rules (2026-12-05; vk_engine/render/light_vis.cpp, docs/ARCHITECTURE.md "The
// visibility pass"): which pixels the lighting pass lights, which pixel of a 2 x 2 is traced in a frame, when
// last frame's value may stand in for a pixel that was not traced, and how the records are packed.
// The same rules in C++, with their unit tests: src/engine/light_vis_rule.h (tag [lightvis]) -
// KEEP THE TWO IN STEP.
#ifndef LIGHT_VIS_COMMON_GLSL
#define LIGHT_VIS_COMMON_GLSL

// scene.lp_flags.x bits (light_vis.cpp sets them when the pass really ran this frame)
const int kLvOn      = 2048;       // the lighting pass takes its sun shadow / occlusion from the pass's pictures
const int kLvQuarter = 16384;      // one pixel of each 2 x 2 is traced a frame; the pictures are the joined-up ones
const int kLvSet1    = 32768;      // this frame's pictures are the second pair (the first pair holds last frame's)

// Octahedral normal decode - matches cube.frag's encode (the G-buffer's normal).
vec3 octa_decode(vec2 e) {
    e = e * 2.0 - 1.0;
    vec3 n = vec3(e.x, e.y, 1.0 - abs(e.x) - abs(e.y));
    float t = max(-n.z, 0.0);
    n.x += (n.x > 0.0) ? -t : t;
    n.y += (n.y > 0.0) ? -t : t;
    return normalize(n);
}

// A pixel the deferred pass lights with rays (the others are sky, self-lit, or lit already by their own pass).
// Materials: 1 solid, 2 wood / leaf cards, 3 the mesh ground, 4 skin; 9 hair, 10 an eye, 11 cloth,
// 12 / 13 car paint, 14 a road sign's face, 15 brushed metal, 16 asphalt on a mesh.
bool lv_lit_material(int m) { return (m >= 1 && m <= 4) || (m >= 9 && m <= 18); }      // (17: the mouth's inside, 18: a head's plain parts - people_gbuf.glsl)
bool lv_lit_pixel(int m, vec3 albedo, float z_std) {
    return z_std < 0.9999999 && lv_lit_material(m) && dot(albedo, vec3(1.0)) >= 1e-4;
}

// The pixel of every 2 x 2 block that is traced in frame f: (0,0) (1,0) (0,1) (1,1), then again.
ivec2 lv_phase(int f) { return ivec2(f & 1, (f >> 1) & 1); }
bool  lv_traced(ivec2 px, int f) { return (px & ivec2(1)) == lv_phase(f); }
// The traced pixel at or before px on each axis (this frame's samples lie on a lattice of step 2;
// the four round px are this one and its neighbours at +2). May lie one pixel off the screen.
ivec2 lv_base(ivec2 px, int f) { ivec2 o = lv_phase(f); return px - ((px - o) & ivec2(1)); }

// Tiles: a tile is 8 x 8 pixels at the full rate, 16 x 16 at the quarter rate (8 x 8 traced pixels either
// way: one work group). A list entry: x | y << 12 | class << 24.
const uint kLvTileLit = 1u;        // holds pixels the lighting pass lights
const uint kLvTileSun = 2u;        // some of them can be reached by the sun (the sun's shadow is asked there)
uint  lv_tile_pack(ivec2 t, uint cls) { return uint(t.x) | (uint(t.y) << 12) | (cls << 24); }
ivec2 lv_tile_xy(uint e) { return ivec2(int(e & 4095u), int((e >> 12) & 4095u)); }
uint  lv_tile_class(uint e) { return e >> 24; }
// (a list is dispatched as rows of 256 work groups: more tiles than one dimension of a dispatch may hold)
const uint kLvRow = 256u;

// The key picture: view depth, a stamp, the normal. The stamp = the frame (mod 64) + 64 x the value's age
// in frames (0 = traced this frame; exact in a half float).
const float kLvMaxAge = 6.0;       // a value carried longer than this is not carried on: the frame's own samples take over
float lv_stamp(int frame, float age) { return float(frame & 63) + 64.0 * min(age, 15.0); }
int   lv_stamp_frame(float s) { return int(s + 0.5) & 63; }
float lv_stamp_age(float s) { return floor((s + 0.5) / 64.0); }

// May last frame's value at the reprojected place stand in for this pixel? Its stamp must be last frame's,
// it must be young, the depth it was kept with must be the depth this surface had there (3 % + 5 cm; on a
// surface that moves on the screen other than by the camera 1.5 % + 3 cm), and its normal this one's.
bool lv_history_ok(float key_prev, float key_expected, int stamp_frame, int frame, float age, float n_dot, bool moving) {
    if (stamp_frame != ((frame - 1) & 63) || age >= kLvMaxAge) return false;
    if (!(key_prev > 0.0)) return false;
    float tol = moving ? 0.015 * key_expected + 0.03 : 0.03 * key_expected + 0.05;
    return abs(key_prev - key_expected) <= tol && n_dot >= 0.9;
}
// A carried value is held between the least and the most of this frame's samples round the pixel: where
// they agree (a shadow has left, or arrived) the carried value cannot differ - nothing trails.
float lv_clamp(float h, float mn, float mx) { return clamp(h, mn, mx); }
// The share of a carried value that is kept while its surface moves on the screen (pixels a frame): all of it
// standing still (the jitter of the picture is under 0.75), none from 2.5 on - the join of this frame's samples then.
float lv_carry_share(float motion_px) { return 1.0 - smoothstep(0.75, 2.5, motion_px); }
// The weight of one of this frame's samples for a pixel: near in depth, the same way up.
float lv_join_w(float d_px, float d_s, float n_dot) {
    float wz = exp(-abs(d_s - d_px) / (0.02 * d_px + 0.05));
    float c = max(n_dot, 0.0); c *= c; c *= c;
    return wz * c * c;
}

// Normal <-> two numbers (octahedral), for the key picture.
vec2 lv_oct(vec3 n) {
    n /= (abs(n.x) + abs(n.y) + abs(n.z));
    vec2 e = n.y >= 0.0 ? n.xz : (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return e;
}
vec3 lv_unoct(vec2 e) {
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

// The records. Picture A: the sun's shadow (-1: not asked here), the occlusion (-1: no record), the
// sun's tint r and b (its luminance is 1, so g follows). Picture B: the bent cone's turn, the distance
// to what blocks the sun.
vec3 lv_tint_unpack(vec2 rb) { return vec3(rb.x, (1.0 - 0.2126 * rb.x - 0.0722 * rb.y) / 0.7152, rb.y); }

// THE LAMPS' PICK, SHARED IN 2 x 2 (2026-12-05; light_vis_pick.comp writes it, deferred_lighting.frag lv_sel_take
// reads it): the local lights picked for the traced pixel of each 2 x 2 (vl_select_ex + the neighbour reuse),
// taken by the pixels round it. Their shadow rays stay in the lighting pass, every pixel, every frame.
// The record (rgba32ui): x, y the light ids + 1 (two a word; 0 none), z the head (this frame's stamp + 1, how many,
// which of them is the pick of the rest + 1), w the pick's weight (float bits). Beside it (rgba16f) the light
// sprites' sum.
const float kLvSelMinW = 0.3;      // a sample whose join weight is under this is another surface: its pick is not taken
uint lv_sel_ids(int a, int b) { return uint(a + 1) | (uint(b + 1) << 16); }
int  lv_sel_id(uint word, int k) { return int((word >> (16 * k)) & 0xFFFFu) - 1; }
uint lv_sel_head(int frame, int n, int pick) { return uint((frame & 63) + 1) | (uint(n) << 8) | (uint(pick + 1) << 12); }
bool lv_sel_now(uint head, int frame) { return (head & 255u) == uint((frame & 63) + 1); }
int  lv_sel_count(uint head) { return int((head >> 8) & 15u); }
int  lv_sel_pick(uint head) { return int((head >> 12) & 15u) - 1; }
// The weight a sample lends its pick by: alike (join weight) x near (each axis 1 - d / 3, d in pixels: -1 .. 2).
float lv_sel_w(float w_join, vec2 d) {
    return w_join >= kLvSelMinW ? w_join * (1.0 - abs(d.x) / 3.0) * (1.0 - abs(d.y) / 3.0) : 0.0;
}
// Of the alike samples' light-sprite sums (luminance l, weight w > 0 alike): the one to leave out of their join -
// with three or more alike, the brightest when it is over twice the others' mean (+ 0.002); else -1.
int lv_spr_outlier(float l[4], float w[4]) {
    int n = 0, hi = -1; float sl = 0.0, sw = 0.0;
    for (int i = 0; i < 4; ++i) {
        if (!(w[i] > 0.0)) continue;
        ++n; sl += l[i] * w[i]; sw += w[i];
        if (hi < 0 || l[i] > l[hi]) hi = i;
    }
    if (n < 3) return -1;
    float rest = (sl - l[hi] * w[hi]) / max(sw - w[hi], 1e-6);
    return l[hi] > 2.0 * rest + 0.002 ? hi : -1;
}
#endif
