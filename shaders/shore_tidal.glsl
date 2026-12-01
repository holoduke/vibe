// shore_tidal.glsl - the tidal zone on rock at the sea (2026-12-01). Needs scene_ubo.glsl and shore_wet.glsl.
// Included by cube.frag and scatter.frag only (fragment shaders: fwidth). Kept out of shore_wet.glsl, which the
// terrain's shaders include - so they do not change.

// ==== THE TIDAL ZONE ON ROCK (2026-12-01; water_wet bit 131072, VIBE_NO_SHORE_DETAIL) ==========
// Our own rule (the reference game paints its coast rocks; notes outside the repo:
// dev/cd-shaders/seashore/REPORT.md). On anything solid at the open sea - rock formations, boulders,
// piers, stones - by the height z over the sea's MEAN level (the tide's +-0.3 m runs over it):
//   -0.6 .. 0.45   wrack (bladder / serrated wrack): olive-brown lumps, glossy and wet
//    0.1 .. 0.7    green weed (dark olive-emerald) in tufts on the upward faces
//    0.3 .. 1.3    barnacles - a white-grey speckle - and limpets (larger grey cones)
//    1.1 .. 1.9    black lichen, a patchy very dark grey-brown zone, ragged edges and gaps
//    2.0 .. 4.0    orange lichen in small blots on the upward faces
// wet and dark below the high-water line (the tide's top + the splash), every edge ragged by a noise;
// and ROCK POOLS: on up-facing rock in the splash zone, where the surface is low (the material's
// height h, 0..1) and a 0.7 m noise is high, standing water - dark, a mirror, green at its rim.
// The open sea's weight here is cheap (the coast lies 1350 - 1750 m from home: terrain_rm_water.glsl
// wt_sea_k has the exact field - too dear for every mesh pixel; on a far chart the coasts are the sea's).
float sw_sea_level_mean() { return scene.water_params.y - (SW_ON(8192) ? 1.0 : 0.0); }
float sw_sea_k_cheap(vec2 xz) { return scene.globe_info.x > 0.5 ? 1.0 : smoothstep(1350.0, 1750.0, length(xz)); }
// value noise on the three axis planes, weighted by the normal (the same in every tile: tile_noise2)
float sw_tri(vec3 p, vec3 w, float k, vec2 off) {
    return (tile_noise2(p.xz, k, off) * w.y + tile_noise2(p.xy, k, off + 7.0) * w.z + tile_noise2(p.zy, k, off + 13.0) * w.x);
}
// dots on the dominant axis plane: cells of `cell` m, a share `dens` of them holding a dot of radius
// r x cell; faded to its mean coverage where a cell is under ~2 pixels
float sw_speck(vec3 p, vec3 N, float cell, float dens, float r, float seed) {
    vec3  a = abs(N);
    vec2  q = a.y > max(a.x, a.z) ? p.xz : (a.z > a.x ? p.xy : p.zy);
    float n = TILE_N(cell), cs = kTile / n;
    vec2  id = floor(q / cs), f = q / cs - id;
    vec2  w  = tile_wrap(id, n);
    float h0 = tile_h21(w + seed), h1 = tile_h21(w + seed + 17.3), h2 = tile_h21(w + seed + 41.7);
    float d  = length(f - (0.25 + 0.5 * vec2(h1, h2)));
    float rr = r * (0.6 + 0.8 * h0);
    float dot_ = step(1.0 - dens, h0) * (1.0 - smoothstep(rr * 0.75, rr, d));
    float fp = length(fwidth(q)) / cs;
    return mix(dot_, dens * 3.1416 * r * r, smoothstep(0.25, 0.6, fp));
}
// a -> the albedo with the tidal zone laid on; N, rough changed in place; h = the material's height
// 0..1 (0.5 if unknown); k = how much of it is there (0: nothing - leave the pixel alone).
vec3 sw_tidal(vec3 a, inout vec3 N, inout float rough, vec3 wp, float h, out float k) {
    k = 0.0;
    if (!SW_ON(131072) || scene.water_params.x < 0.5) return a;
    float sk = sw_sea_k_cheap(wp.xz);
    float z = wp.y - sw_sea_level_mean();
    if (sk <= 0.0 || z < -1.2 || z > 4.0) return a;
    k = sk;
    vec3  aw = pow(abs(N), vec3(4.0));
    aw /= max(aw.x + aw.y + aw.z, 1e-4);
    float n1 = sw_tri(wp, aw, 1.3, vec2(3.0)), n2 = sw_tri(wp, aw, 4.1, vec2(11.0)), n3 = sw_tri(wp, aw, 0.35, vec2(23.0));
    float zr = z + 0.35 * (n3 - 0.5) + 0.12 * (n1 - 0.5);          // (every band's edge ragged)
    float up = clamp(N.y, 0.0, 1.0);
    vec3  o = a;
    float r = rough;
    // wet below the high-water line: the tide's top (0.3) and the splash over it
    float wet = 1.0 - smoothstep(0.55, 1.0, zr);
    o = sw_wet_albedo(o, sw_wet_m(wet));
    r = mix(r, 0.25 * r, wet);
    // orange lichen blots (dry rock, upward faces)
    float orl = smoothstep(2.0, 2.4, zr) * (1.0 - smoothstep(3.4, 4.0, zr)) * smoothstep(0.2, 0.6, up);
    float ob = sw_speck(wp, N, 0.06, 0.35, 0.45, 5.0) * smoothstep(0.45, 0.65, n2);
    o = mix(o, vec3(0.52, 0.30, 0.05) * (0.8 + 0.4 * n1), orl * ob);
    // black lichen: a patchy zone, not a stripe - its own ragged lower and upper edges (a second noise
    // moves each by up to ~0.35 m), gaps where a 1 m noise is low, very dark grey-brown, not black
    float n4 = sw_tri(wp, aw, 0.9, vec2(31.0));
    float blo = 1.1 + 0.35 * (n4 - 0.5), bhi = 1.85 + 0.45 * (n2 - 0.5);
    float blk = smoothstep(blo, blo + 0.12, zr) * (1.0 - smoothstep(bhi - 0.15, bhi, zr)) * smoothstep(0.42, 0.58, n1 * 0.5 + n4 * 0.5) * 0.85;
    o = mix(o, vec3(0.062, 0.056, 0.046) * (0.8 + 0.4 * n2), blk);
    r = mix(r, 0.7, blk);
    // barnacles and limpets
    float bz = smoothstep(0.25, 0.4, zr) * (1.0 - smoothstep(1.1, 1.35, zr));
    float bar = bz * sw_speck(wp, N, 0.018, 0.75, 0.42, 1.0);
    float lim = bz * sw_speck(wp, N, 0.09, 0.22, 0.3, 9.0);
    o = mix(o, vec3(0.52, 0.50, 0.45) * (0.85 + 0.3 * n2), bar * 0.85);
    o = mix(o, vec3(0.30, 0.27, 0.22), lim);
    r = mix(r, 0.85, max(bar, lim) * (1.0 - wet * 0.5));
    // green weed in patches on the upward faces: dark olive-emerald, in tufts with rock between
    float grn = smoothstep(0.05, 0.15, zr) * (1.0 - smoothstep(0.55, 0.75, zr)) * smoothstep(0.3, 0.7, up) * smoothstep(0.58, 0.68, n1) * smoothstep(0.4, 0.6, n2);
    o = mix(o, vec3(0.035, 0.072, 0.028) * (0.8 + 0.4 * n2), grn);
    // wrack: olive-brown lumps over everything below its top
    float wr = (1.0 - smoothstep(0.3, 0.5, zr)) * smoothstep(-0.75, -0.5, zr) * smoothstep(-0.5, 0.0, N.y + 0.2);
    float wrm = smoothstep(0.38, 0.55, n1 * 0.55 + n2 * 0.45 + 0.15 * (0.45 - zr));
    float W = wr * wrm;
    o = mix(o, vec3(0.085, 0.068, 0.026) * (0.7 + 0.6 * n2), W);
    r = mix(r, 0.3, W);
    if (W > 0.01) N = normalize(N + W * 0.35 * vec3(n2 - 0.5, 0.0, n1 - 0.5));
    // rock pools
    float pool = smoothstep(0.88, 0.96, N.y) * smoothstep(-0.1, 0.1, zr) * (1.0 - smoothstep(1.3, 1.6, zr));
    if (pool > 0.0) {
        float pm = n3 * 0.7 + n1 * 0.3 - 0.45 * clamp(h, 0.0, 1.0);
        float P  = pool * smoothstep(0.44, 0.47, pm);
        float rim = pool * smoothstep(0.40, 0.44, pm) * (1.0 - smoothstep(0.44, 0.47, pm));
        o = mix(o, vec3(0.04, 0.085, 0.03), rim);
        o = mix(o, mix(vec3(0.035, 0.05, 0.035), o * 0.35, 0.4), P);
        r = mix(r, 0.03, P);
        N = normalize(mix(N, vec3(0.0, 1.0, 0.0), P));
    }
    rough = mix(rough, r, sk);
    return mix(a, o, sk);
}

