// [roads 2026-12-05] Tyre tracks in the soil (track_stamp.comp keeps the WEAR - how often wheels have rolled over a
// place -, track_rim.comp the pushed-up rim, terrain_rm_pebbles.glsl track_soil reads both): how deep a rut that wear
// presses into the soil.
// [ruts 2026-12-05] One curve for all ground (engine/soil_tracks.h soil_depth: 14 cm x (1 - e^(-wear / 4))); the KIND of
// ground decides how much wear a pass adds and where it stops (soil_tracks.h press_of, at the stamp: the race track 2.5 cm
// the first pass and 10 cm after several laps, a compacted dirt road 1 - 3 cm, a field 1.6 - 4.5 cm, mud deeper).
float track_soil_depth(float wear) { return 0.14 * (1.0 - exp(-max(wear, 0.0) * 0.25)); }
// [marks 2026-12-05] How clearly the wear MARKS the ground (0..1: the darker, packed earth; the grass laid down along it -
// grass_trail.frag): one pass of a car 0.9 - 1, a walker's 0.2; it fades with the wear (engine/soil_tracks.h mark, the CPU's
// twin, tested). [ruts] by the wear itself, not the depth: a compacted road's shallow rut must mark it as clearly.
float track_soil_mark(float wear) { float x = clamp(wear / 0.35, 0.0, 1.0); return x * x * (3.0 - 2.0 * x); }
// [ruts 2026-12-05] THE BERM (soil_tracks.h "THE SHAPE THAT IS DRAWN AND FELT"): relief = kBermGain x max(blur - depth, 0),
// the blur a Gaussian of kBermSigma over 2 kBermR + 1 fine texels each way (track_stamp.comp across, track_rim.comp along).
const float kTrkBermSigma = 0.25, kTrkBermGain = 4.9, kTrkFineTexel = 0.0625;
const int   kTrkBermR = 12;
float trk_berm_w(int u) { float x = float(u) * kTrkFineTexel / kTrkBermSigma; return exp(-0.5 * x * x); }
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
