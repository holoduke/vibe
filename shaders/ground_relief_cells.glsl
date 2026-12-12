// ground_relief_cells.glsl - WHERE THE OPEN GROUND'S BARE FEATURES ARE (2026-12-12, agent "ground"): one rule for the
// terrain, which draws them (terrain_rm_ground_relief.glsl), and the plants' placement (tuft_place.comp), where the
// grass gives way on them and stones lie round an outcrop's foot. The features: dried-mud patches, worn earth, mole
// hills, burrows, rock outcrops. Self-contained: tuft_place.comp has no scene block, so the tile's hash and value noise
// are copies of scene_ubo.glsl tile_wrap / tile_h21 / tile_noise2 (KEEP IN STEP; kGrcTile = kTile) - the same in every
// tile, so nothing moves when the engine re-centres.
const float kGrcTile = 6400.0;
vec2  grc_wrap(vec2 id, float n) { return id - n * floor(id / n + 0.5); }
float grc_h21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 19.19);
    return fract((p3.x + p3.y) * p3.z);
}
float grc_noise(vec2 wp, float k, vec2 off) {
    float n = max(round(kGrcTile * k), 1.0);
    vec2 p = wp * (n / kGrcTile) + off;
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    vec2 i0 = grc_wrap(i, n), i1 = grc_wrap(i + 1.0, n);
    float a = grc_h21(i0), b = grc_h21(vec2(i1.x, i0.y)), c = grc_h21(vec2(i0.x, i1.y)), d = grc_h21(i1);
    return a + (b - a) * u.x + (c - a) * u.y + (a - b - c + d) * u.x * u.y;
}
// a cell's random number s (the cell's number wrapped at the tile, n cells a tile)
float grc_cell(vec2 id, float n, float s) { return grc_h21(grc_wrap(id, n) + vec2(s, 0.37 * s)); }
float grc_cell_size(float c) { return kGrcTile / max(round(kGrcTile / c), 1.0); }
float grc_cells(float c) { return max(round(kGrcTile / c), 1.0); }

// DRIED MUD: level patches of clay of a few metres (ny = the ground's normal's y), 0..1
float grc_dry(vec2 xz, float ny) {
    float dn = grc_noise(xz, 0.09, vec2(13.0)) * 0.7 + grc_noise(xz, 0.31, vec2(5.0)) * 0.3;
    return smoothstep(0.73, 0.79, dn) * smoothstep(0.88, 0.97, ny);
}
// WORN EARTH: where the sward is broken and the soil shows, 0..1 (ragged at its edge: grc_worn_fray)
float grc_worn(vec2 xz) {
    float wn = grc_noise(xz, 0.17, vec2(29.0)) * 0.65 + grc_noise(xz, 0.83, vec2(31.0)) * 0.35;
    return smoothstep(0.62, 0.74, wn);
}
float grc_worn_fray(vec2 xz) { return grc_noise(xz, 1.4, vec2(13.0)) * 0.7 + grc_noise(xz, 4.3, vec2(17.0)) * 0.3; }

// MOLE HILLS and BURROWS: one at most in a cell of 3.2 m. Returns 1 a mole hill, 2 a burrow, 0 none; c its middle,
// R its radius (a burrow: the hole's), H a mole hill's height.
int grc_heap(vec2 xz, float want, out vec2 c, out float R, out float H) {
    float kM = grc_cell_size(3.2), nM = grc_cells(3.2);
    vec2 im = floor(xz / kM);
    float r = grc_cell(im, nM, 11.0);
    c = (im + 0.5 + 0.5 * (vec2(grc_cell(im, nM, 12.0), grc_cell(im, nM, 13.0)) - 0.5)) * kM;
    R = 0.0; H = 0.0;
    if (r < 0.035 * want) { R = mix(0.22, 0.38, grc_cell(im, nM, 14.0)); H = mix(0.08, 0.14, grc_cell(im, nM, 15.0)); return 1; }
    if (r < 0.065 * want) { R = mix(0.06, 0.12, grc_cell(im, nM, 16.0)); return 2; }
    return 0;
}

// OUTCROPS: rock breaking the surface, at most one in a cell of about 5 m. grc_stony: how likely (0..~0.6; more on
// sloping ground). grc_outcrop: its radius (0: none), middle c, random numbers rr, its turn a and its height H.
float grc_stony(vec2 xz, float ny) {
    return 0.06 + 0.35 * smoothstep(0.45, 0.75, grc_noise(xz, 0.035, vec2(71.0))) + 0.30 * (1.0 - smoothstep(0.80, 0.95, ny));
}
float grc_outcrop(vec2 xz, float want, out vec2 c, out vec3 rr, out float a, out float H) {
    float kR = grc_cell_size(5.0), nR = grc_cells(5.0);
    vec2 ir = floor(xz / kR);
    c = vec2(0.0); rr = vec3(0.0); a = 0.0; H = 0.0;
    if (grc_cell(ir, nR, 21.0) >= want) return 0.0;
    rr = vec3(grc_cell(ir, nR, 22.0), grc_cell(ir, nR, 23.0), grc_cell(ir, nR, 24.0));
    float R = mix(0.45, 1.35, rr.x);
    c = (ir + 0.5 + (1.0 - 2.0 * R / kR) * (vec2(rr.y, rr.z) - 0.5)) * kR;
    a = 6.2832 * grc_cell(ir, nR, 25.0);
    H = mix(0.06, 0.15, grc_cell(ir, nR, 26.0)) * (0.6 + 0.3 * R);
    return R;
}

// HOW MUCH THE GRASS GIVES WAY at xz (0 = grows as before, 1 = none): on dried mud, on a mole hill, round a burrow,
// on and close round an outcrop; worn earth keeps a third of its clumps, raggedly. The placement drops that share of
// its candidates (a hashed share: tuft_place.comp); the terrain draws the bare features there.
float grc_bare(vec2 xz, float ny) {
    float b = grc_dry(xz, ny);
    float w = grc_worn(xz);
    if (w > 0.0) b = max(b, 0.67 * w * smoothstep(0.25, 0.65, grc_worn_fray(xz) * 0.7 + 0.3 * w));
    vec2 c; float R, H;
    int k = grc_heap(xz, 1.0, c, R, H);
    if (k > 0) b = max(b, 1.0 - smoothstep(k == 1 ? 1.3 : 1.8, k == 1 ? 1.7 : 2.5, length(xz - c) / R));
    vec3 rr; float a;
    R = grc_outcrop(xz, grc_stony(xz, ny), c, rr, a, H);
    if (R > 0.0) b = max(b, 1.0 - smoothstep(0.8, 1.05, length(xz - c) / R));
    return b;
}
