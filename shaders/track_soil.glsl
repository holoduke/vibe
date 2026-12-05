// [roads 2026-12-05] Tyre tracks in the soil (track_stamp.comp keeps the WEAR - how often wheels have rolled over a
// place -, track_rim.comp the pushed-up rim, terrain_rm_pebbles.glsl track_soil reads both): how deep a rut that wear
// presses into firm soil. The first pass of a car about 1.7 cm, three 3 cm, then it hardly grows (the earth is packed);
// the ground scales it by how soft it is there (a dirt road less, mud more: terrain_rm_main_ground.glsl).
float track_soil_depth(float wear) { return 0.035 * (1.0 - exp(-0.7 * wear)); }
// [marks 2026-12-05] How clearly that rut MARKS the ground (0..1: the darker, packed earth; the grass laid down along it -
// grass_trail.frag): by the depth the wear gives in firm soil, whatever the ground's softness - one pass of a car 0.8 - 1,
// a walker's 0.2; it fades with the wear (engine/soil_tracks.h mark, the CPU's twin, tested).
float track_soil_mark(float depth) { float x = clamp(depth / (0.035 * 0.55), 0.0, 1.0); return x * x * (3.0 - 2.0 * x); }
// [marks2 2026-12-05] The soil's wear in WORLD-ANCHORED TILES (engine/soil_tracks.h "THE MARKS IN THE WORLD"; track_coarse.comp):
// tiles of 64 m (256^2 texels of 25 cm) in the layers of one array picture, found through a table of 64^2 entries by the
// tile's place mod 64 - (tile x, tile z, slot or -1, 0). The includer declares `u_trk_pool` and `trk_table` (TrkTable).
const float kTrkTileM = 64.0, kTrkTileTexel = 0.25;
const int   kTrkTableN = 64;
ivec2 trk_tile(vec2 p) { return ivec2(floor(p / kTrkTileM)); }
int   trk_table_index(ivec2 t) { return (t.x & (kTrkTableN - 1)) + kTrkTableN * (t.y & (kTrkTableN - 1)); }   // (power of two: & is the mod, negatives too)
int   trk_tile_slot(ivec4 e, ivec2 t) { return (e.z >= 0 && e.x == t.x && e.y == t.y) ? e.z : -1; }
// (the wear at p in its tile's slot; the clamping sampler keeps a tile's edge from reading the next layer's other place)
float trk_tile_wear(sampler2DArray pool, int slot, ivec2 t, vec2 p) {
    return textureLod(pool, vec3((p - vec2(t) * kTrkTileM) * (1.0 / kTrkTileM), float(slot)), 0.0).x;
}
