// The world-space cache's buffers, and the bounce light ARRIVING at a cell (2026-11-24).
// docs/ARCHITECTURE.md "Bounce light from the cache"; radiance_cache.cpp; rc_resolve.comp.
//
// Before including, define:
//   IC_BIND_KEYS, IC_BIND_ACC, IC_BIND_RES   the three bindings in set 0
//   IC_SALT                                  a number of the shader's own: two shaders whose
//                                            bounce light is not the same quantity must not
//                                            share entries
// and have `scene` (scene_ubo.glsl) declared.
//
// One hash grid: cell size doubles every octave of camera distance from 0.5 m. An entry has
// two slots in `acc` and `res`. Bit 1 of an entry's key: 0 = outgoing radiance (the objects'
// pass, rc_store / rc_lookup there), 1 = irradiance (here).
//
// Irradiance: six entries per cell, as an ambient cube. A sample goes to ONE of the three
// axes its normal has a part in, picked with probability n_axis^2 - and is read the same
// way - so a round trunk has no seam where its normal changes its largest axis. The read is
// moved by up to half a cell at random: over pixels and frames that is the trilinear blend
// of the cells around, without the eight look-ups.
// Second slot: x = the part of the rays that reached the sky, y = how many samples the value
// rests on.
layout(std430, set = 0, binding = IC_BIND_KEYS) buffer RcKeys { uint rc_keys[]; };
layout(std430, set = 0, binding = IC_BIND_ACC)  buffer RcAcc  { uvec4 rc_acc[]; };
layout(std430, set = 0, binding = IC_BIND_RES)  buffer RcRes  { vec4 rc_res[]; };
const uint kRcEntries = 1u << 20;
const int  kRcProbe = 8;
// A cell's value is used once it rests on this many one-pixel samples.
const float kIcMinSamples = 32.0;
// The cache round of 2026-12-03 (docs/ARCHITECTURE.md "Bounce light: who traces, and why"; switches
// scene.lp_flags.x, light_port.cpp):
//   g_ic_lvl_add  a leaf's cell is one level coarser (leaves fill a volume thinly: few pixels a cell)
//   g_ic_early    a cell whose samples agree is used from 8 samples on (rc_resolve.comp sets res2.w)
//   g_ic_coarse   every sample also feeds the cell 4x and 16x the size; a pixel whose own cell has no
//                 value yet takes the coarse one and only one such pixel in five traces
int  g_ic_lvl_add = 0;
bool g_ic_early = false;
bool g_ic_coarse = false;
bool g_ic_calm = false;        // (out of the last successful read: the cell is calm - it may be fed at the long period)

uint rc_pcg(uint v) {
    uint s = v * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}
int ic_axis(vec3 n, float r) {
    vec3 a = n * n;
    if (r < a.x) return n.x > 0.0 ? 0 : 1;
    if (r < a.x + a.y) return n.y > 0.0 ? 2 : 3;
    return n.z > 0.0 ? 4 : 5;
}
uvec2 ic_hash(vec3 p, int ax, vec3 jit, int up) {
    vec3 an = vec3(0.0);
    an[ax >> 1] = (ax & 1) == 0 ? 1.0 : -1.0;
    float d = distance(p, scene.camera_pos.xyz);
    int lvl = clamp(int(floor(log2(max(d, 1.0) / 8.0))) + 1, 0, 9) + g_ic_lvl_add + up;
    float cell = 0.5 * exp2(float(lvl));
    ivec3 ip = ivec3(floor((p + an * 0.05) / cell + jit));
    uint h = rc_pcg(uint(ip.x) + rc_pcg(uint(ip.y) + rc_pcg(uint(ip.z) +
             rc_pcg(uint(lvl * 8 + ax) + IC_SALT))));
    uint k = rc_pcg(h ^ 0x9E3779B9u) | 3u;
    return uvec2(h, k);
}
void ic_store_at(uvec2 hk, vec3 irradiance, float sky) {
    for (int i = 0; i < kRcProbe; ++i) {
        uint s = (hk.x + uint(i)) & (kRcEntries - 1u);
        uint prev = atomicCompSwap(rc_keys[s], 0u, hk.y);
        if (prev == 0u || prev == hk.y) {
            uvec3 q = uvec3(clamp(irradiance, vec3(0.0), vec3(64.0)) * 256.0 + 0.5);
            atomicAdd(rc_acc[2u * s].x, q.x);
            atomicAdd(rc_acc[2u * s].y, q.y);
            atomicAdd(rc_acc[2u * s].z, q.z);
            atomicAdd(rc_acc[2u * s].w, 1u);
            atomicAdd(rc_acc[2u * s + 1u].x, uint(clamp(sky, 0.0, 1.0) * 256.0 + 0.5));
            // (the square of the sample's brightness, for the spread of a cell's samples: rc_resolve.comp)
            float l = min(dot(irradiance, vec3(0.2126, 0.7152, 0.0722)), 4.0);
            atomicAdd(rc_acc[2u * s + 1u].y, uint(l * l * 65536.0 + 0.5));
            return;
        }
    }
}
void ic_store(vec3 p, vec3 n, float r_axis, vec3 irradiance, float sky) {
    int ax = ic_axis(n, r_axis);
    ic_store_at(ic_hash(p, ax, vec3(0.0), 0), irradiance, sky);
    if (g_ic_coarse) {
        ic_store_at(ic_hash(p, ax, vec3(0.0), 2), irradiance, sky);
        ic_store_at(ic_hash(p, ax, vec3(0.0), 4), irradiance, sky);
    }
}
// 0 = a settled value; 1 = no entry; 2 = an entry on too few samples; 3 = not fed for 4 s (or never resolved)
int ic_read_why(uvec2 hk, out vec3 irradiance, out float sky) {
    for (int i = 0; i < kRcProbe; ++i) {
        uint s = (hk.x + uint(i)) & (kRcEntries - 1u);
        uint k = rc_keys[s];
        if (k == hk.y) {
            vec4 r = rc_res[2u * s];
            vec4 r2 = rc_res[2u * s + 1u];
            if (!(r.w > 0.5 && r.w < 240.0)) return 3;
            if (r2.y >= kIcMinSamples || (g_ic_early && mod(r2.w, 2.0) > 0.5)) {
                irradiance = r.rgb; sky = r2.x;
                g_ic_calm = r2.w >= 48.0 && r2.y >= 256.0;      // (calm for 24 fed frames: rc_resolve.comp)
                return 0;
            }
            return 2;
        }
        if (k == 0u) return 1;
    }
    return 1;
}
bool ic_read(uvec2 hk, out vec3 irradiance, out float sky) { return ic_read_why(hk, irradiance, sky) == 0; }
// jit: three numbers in 0..1; r_axis: one.
// 'why': ic_read_why of the pixel's own cell when nothing was found (0 = found).
// 'coarse': the value is a 4x / 16x cell's (g_ic_coarse) - the pixel's own cell has none yet.
bool ic_lookup(vec3 p, vec3 n, vec3 jit, float r_axis, out vec3 irradiance, out float sky, out int why, out bool coarse) {
    int ax = ic_axis(n, r_axis);
    why = 0; coarse = false;
    if (ic_read(ic_hash(p, ax, jit - 0.5, 0), irradiance, sky)) return true;
    why = ic_read_why(ic_hash(p, ax, vec3(0.0), 0), irradiance, sky);      // (the cell beside is empty or new: the pixel's own)
    if (why == 0) return true;
    if (g_ic_coarse) {
        coarse = true;
        if (ic_read(ic_hash(p, ax, jit - 0.5, 2), irradiance, sky)) return true;
        if (ic_read(ic_hash(p, ax, vec3(0.0), 2), irradiance, sky)) return true;
        if (ic_read(ic_hash(p, ax, vec3(0.0), 4), irradiance, sky)) return true;
        coarse = false;
    }
    return false;
}
// One pixel in sixteen of a settled cell still traces, and feeds the cell.
bool ic_feeds(uvec2 px, uint frame) {
    return (rc_pcg(px.x * 2713u + px.y * 7919u + frame * 15731u) & 15u) == 0u;
}
// The same share by a fixed turn: 8 x 8 pixel blocks, each traces whole one frame in 'period' (17 for
// a settled cell, 5 for a pixel on a coarse cell's value: both have no common factor with the 32
// frames the ray directions repeat after, so a pixel sees every direction set in time). A block that
// traces whole keeps the GPU's pixel groups together: one pixel in sixteen at random had nearly
// every group wait for its one tracing pixel. (engine/gi_cache_rule.h gi_block_feeds: the same rule, tested)
bool ic_feeds_block(uvec2 px, uint frame, uint period, uint shift) {
    uvec2 b = px >> shift;
    return (rc_pcg(b.x * 2713u + b.y * 7919u) + frame) % period == 0u;
}
