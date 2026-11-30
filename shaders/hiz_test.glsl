// hiz_test.glsl - the shared occlusion test of the GPU culls (veg_cull.comp, plant_cull.comp,
// cluster_cull.comp, static_cluster_cull.comp, tuft_place.comp, terrain_patch_cull.comp).
// docs/ARCHITECTURE.md "Occlusion test".
//
// The pyramid (vegetation.cpp, hiz_build.comp) is one image with two layers, MAX of each 2 x 2:
//   layer 0  LAST frame's finished depth (terrain included), as STANDARD depth (near 0 .. far 1,
//            whatever way the buffer runs: dz_std), seen with last frame's view-projection;
//   layer 1  THIS frame's patch terrain (terrain_patches.cpp, drawn before the culls), as view
//            distance in metres (1e30 = no ground there), seen with this frame's view.
// Level 0 is half the render size; level m is max(1, size0 >> m) - a texel of level m holds the
// texels (t0 >> m) of level 0, so a rect is mapped to whole texels exactly.
//
// The test (the reference game's, read from its compiled shaders, in this engine's conventions):
//   * project the box's 8 corners: the screen rect and the nearest view depth; a corner behind
//     the eye -> visible;
//   * layer 0 only: widen the rect by 1.5 x the centre's motion on screen since last frame (in
//     place of switching the test off while the camera turns); any part of the rect off last
//     frame's picture -> visible (nothing is known there);
//   * level = ceil(log2(rect in level-0 texels)) - 2, one coarser while more than 8 texels a
//     side; every texel of the rect is read (at most 8 x 8);
//   * hidden when EVERY texel is nearer than the box by a margin (the reference: 0.3 % of the
//     distance, `saturate(zNear * 0.003)` in its reversed depth), and no texel lies within 1 m
//     of the eye that saw it (the gun, a hand, the car's own bonnet must hide nothing).
// The caller first includes depth_conv.glsl.
#ifndef HIZ_TEST_GLSL
#define HIZ_TEST_GLSL

// The occlusion mode the C++ passes (one float of each pass's push constants):
//   0 off, 1 the old test (VIBE_HIZ_OLD=1: four taps, sphere, near skips), else these bits:
const int HIZ_PREV = 2;      // last frame's pyramid (layer 0) may be used: not a camera cut
const int HIZ_TERR = 4;      // this frame's terrain pyramid (layer 1) is there

// Depth terms of a view-projection m: the buffer's depth z/w = k + c / w (w = view depth).
// (Rows 2 and 3 of a perspective view-projection: row2 = k * row3 + c * (0,0,0,1); the
//  sub-pixel offset of the temporal upscaler is in rows 0 and 1 only.)
vec2 hiz_zterms(mat4 m) {
    vec4 r2 = vec4(m[0][2], m[1][2], m[2][2], m[3][2]);
    vec4 r3 = vec4(m[0][3], m[1][3], m[2][3], m[3][3]);
    float k = dot(r2.xyz, r3.xyz) / max(dot(r3.xyz, r3.xyz), 1e-20);
    return vec2(k, r2.w - k * r3.w);
}
// Standard depth (dz_std) of a point at view depth w.
float hiz_std_at(vec2 kc, float w) { return dz_std(kc.x + kc.y / max(w, 1e-4)); }

// Every texel under the uv rect [lo, hi] of `layer` lies in [zlo, zhi]? (pad: level-0 texels
// added round the rect - a rounding margin, and for layer 1 the frame's sub-pixel offset)
bool hiz_rect_all(sampler2DArray hiz, int layer, vec2 lo, vec2 hi, float zlo, float zhi, float pad) {
    if (zhi < zlo) return false;
    vec2 s0 = vec2(textureSize(hiz, 0).xy);
    vec2 tl = clamp(floor(lo * s0 - pad), vec2(0.0), s0 - 1.0);
    vec2 th = clamp(floor(hi * s0 + pad), vec2(0.0), s0 - 1.0);
    vec2 e = th - tl + 1.0;
    int nm = textureQueryLevels(hiz);
    int m = clamp(int(ceil(log2(max(max(e.x, e.y), 1.0)))) - 2, 0, nm - 1);
    ivec2 a, b;
    for (int it = 0; it < 4; ++it) {
        ivec2 sm = max(ivec2(s0) >> m, ivec2(1));
        a = min(ivec2(tl) >> m, sm - 1);
        b = min(ivec2(th) >> m, sm - 1);
        if (all(lessThanEqual(b - a, ivec2(7))) || m >= nm - 1) break;
        ++m;
    }
    b = min(b, a + 7);                 // (only at the top level, which is never wider)
    for (int y = a.y; y <= b.y; ++y)
        for (int x = a.x; x <= b.x; ++x) {
            float v = texelFetch(hiz, ivec3(x, y, layer), m).r;
            if (v > zhi || v < zlo) return false;
        }
    return true;
}

// Hidden by last frame's depth (layer 0) or by this frame's terrain (layer 1)?
//   bmin, bmax  the box in the world;   prev_vp  the view the layer-0 pyramid was made for;
//   pl          this frame's planes (frustum.cpp: left, right, bottom, top, near, far) - this
//               frame's projection is read from them (x/w = (L - R) / (L + R), ...);
//   eye         this frame's eye.
bool hiz_box_hidden(sampler2DArray hiz, int mode, vec3 bmin, vec3 bmax, mat4 prev_vp, vec4 pl[6], vec3 eye) {
    if (mode < 2) return false;
    if (all(greaterThan(eye, bmin - 0.25)) && all(lessThan(eye, bmax + 0.25))) return false;
    vec3 ctr = 0.5 * (bmin + bmax);
    // This frame's screen position of the centre.
    float L = dot(pl[0].xyz, ctr) + pl[0].w, R = dot(pl[1].xyz, ctr) + pl[1].w;
    float B = dot(pl[2].xyz, ctr) + pl[2].w, T = dot(pl[3].xyz, ctr) + pl[3].w;
    bool cur_ok = L + R > 1e-4 && B + T > 1e-4;
    vec2 uv_cur = vec2((L - R) / max(L + R, 1e-4), (B - T) / max(B + T, 1e-4)) * 0.5 + 0.5;

    if ((mode & HIZ_PREV) != 0 && cur_ok) {
        vec2 lo = vec2(1e9), hi = vec2(-1e9);
        float wmin = 1e30;
        bool ok = true;
        for (int k = 0; k < 8; ++k) {
            vec3 p = vec3((k & 1) != 0 ? bmax.x : bmin.x, (k & 2) != 0 ? bmax.y : bmin.y, (k & 4) != 0 ? bmax.z : bmin.z);
            vec4 c = prev_vp * vec4(p, 1.0);
            if (c.w <= 1e-3) { ok = false; break; }
            vec2 uv = c.xy / c.w * 0.5 + 0.5;
            lo = min(lo, uv); hi = max(hi, uv);
            wmin = min(wmin, c.w);
        }
        if (ok) {
            vec4 cc = prev_vp * vec4(ctr, 1.0);
            vec2 mv = abs(uv_cur - (cc.xy / max(cc.w, 1e-3) * 0.5 + 0.5)) * 1.5;
            lo -= mv; hi += mv;
            if (all(greaterThanEqual(lo, vec2(0.0))) && all(lessThanEqual(hi, vec2(1.0)))) {
                vec2 kc = hiz_zterms(prev_vp);
                // (the margin: 0.3 % of the distance; then two float steps of standard depth - the
                //  pyramid holds 1 - d of a reversed buffer, rounded to 6e-8)
                float zhi = hiz_std_at(kc, wmin / 1.003) - 1.2e-7;
                float zlo = hiz_std_at(kc, 1.0);
                if (hiz_rect_all(hiz, 0, lo, hi, zlo, zhi, 0.5)) return true;
            }
        }
    }
    if ((mode & HIZ_TERR) != 0) {
        // This frame's view: its forward from the side planes (L + R points along it), the screen
        // position from the plane pairs. The ground mesh is not the drawn ground to the
        // centimetre (and things are placed on a coarser ground than it): the box reaches half
        // a metre higher, and the ground must be nearer by a quarter of a metre more.
        vec3 fwd = normalize(pl[0].xyz + pl[1].xyz);
        vec3 tmax = bmax + vec3(0.0, 0.5, 0.0);
        vec2 lo = vec2(1e9), hi = vec2(-1e9);
        float wmin = 1e30;
        for (int k = 0; k < 8; ++k) {
            vec3 p = vec3((k & 1) != 0 ? tmax.x : bmin.x, (k & 2) != 0 ? tmax.y : bmin.y, (k & 4) != 0 ? tmax.z : bmin.z);
            float w = dot(fwd, p - eye);
            float l = dot(pl[0].xyz, p) + pl[0].w, r = dot(pl[1].xyz, p) + pl[1].w;
            float b = dot(pl[2].xyz, p) + pl[2].w, t = dot(pl[3].xyz, p) + pl[3].w;
            if (w <= 1e-3 || l + r <= 1e-5 || b + t <= 1e-5) return false;
            vec2 uv = vec2((l - r) / (l + r), (b - t) / (b + t)) * 0.5 + 0.5;
            lo = min(lo, uv); hi = max(hi, uv);
            wmin = min(wmin, w);
        }
        if (any(lessThan(lo, vec2(0.0))) || any(greaterThan(hi, vec2(1.0)))) return false;
        return hiz_rect_all(hiz, 1, lo, hi, 1.0, wmin / 1.003 - 0.25, 1.0);
    }
    return false;
}

// The same for a sphere: its axis-aligned bounding box.
bool hiz_sphere_hidden(sampler2DArray hiz, int mode, vec3 c, float r, mat4 prev_vp, vec4 pl[6], vec3 eye) {
    return hiz_box_hidden(hiz, mode, c - vec3(r), c + vec3(r), prev_vp, pl, eye);
}
#endif
