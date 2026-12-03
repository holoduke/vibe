#include "engine/scatter.h"
#include "engine/veg_paint.h"
#include "engine/jobs.h"
#include "engine/road.h"
#include "engine/river_plants.h"
#include "engine/terrain.h"
#include "engine/log.h"
#include <meshoptimizer.h>
#include "engine/lsystem.h"

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <unordered_map>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <random>
#include <vector>

namespace vibe {
float water_level_off(float x, float z);     // (vk_engine/water_fx.cpp: the water's level under the datum - the river falls to the sea)
void river_pier_add(glm::vec2 p, float half_width, float top = 1e5f);    // (vk_engine/water_fx.cpp: the obstacles the current parts round)
void water_boulder_add(glm::vec2 p, float ground, float r);     // (vk_engine/water_fx.cpp: their colliders)
#include "engine/scatter_plant_meshes.inl"   // mesh builders for the small plants: ferns, flowers, reeds, clover, mushrooms, grass tufts, water lilies, the rock
#include "engine/scatter_debris_meshes.inl"  // ... and the small debris placed on the GPU (twigs, leaves, pebbles, needles, cones, litter, gravel, stones; the strand line's wrack, shells, driftwood)
#include "engine/scatter_sea_meshes.inl"     // ... and the sea's life placed on the GPU (sea grass, kelp, fish shoals, gulls, kelp rafts)

// ---- Scree and boulder fields (2026-11-26; the reference game's placement rule for its loose
// rocks): candidates on a 5 m grid, five a cell; where the ground is steep rocky ground or lies
// below a cliff (steeper ground within 14 m uphill); never on ground steeper than 38 degrees (a
// stone does not lie there); gathered into clumps by a six-octave noise; sunk by a random part of
// their height; larger further from the cliff's foot (and, in scatter.vert, larger with distance
// from the eye while they thin out); one rock, the cliff's - no stone families. Streamed round
// the camera in cells (vk_engine/scree_stream.cpp), not placed at start-up. Marked by four whole
// turns added to the rotation (scatter.vert / scatter.frag: rot > 8 pi = an angular scree mesh
// of its own, drawn as it is). out[k]: the rocks of scree mesh k (kScreeMeshes of them).
int scree_place(const ScatterParams& params, const std::function<float(float, float)>& h_at,
                int cx0, int cx1, int cz0, int cz1, std::vector<ScatterInstance>* out, int* at_cliff_out) {
    auto n_y_at = [&](float wx, float wz) {
        float e = 1.0f;
        float dx = h_at(wx + e, wz) - h_at(wx - e, wz);
        float dz = h_at(wx, wz + e) - h_at(wx, wz - e);
        return 2.0f * e / std::sqrt(dx * dx + dz * dz + 4.0f * e * e);
    };
    auto hh = [](int a, int b, int k) {
        uint32_t h = uint32_t(a) * 0x9E3779B1u ^ (uint32_t(b) + 0x7F4A7C15u) * 0x85EBCA6Bu ^ uint32_t(k) * 0xC2B2AE35u;
        h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
        return float(h >> 8) / 16777216.0f;
    };
    auto fbm6 = [](glm::vec2 p) {
        float v = 0.0f, amp = 0.5f;
        glm::vec2 q = p * 1.5f;
        for (int o = 0; o < 6; ++o) {
            v += amp * std::sin(q.x) * std::sin(q.y);
            q = glm::vec2(0.8f * q.x - 0.6f * q.y, 0.6f * q.x + 0.8f * q.y) * 2.02f;
            amp *= 0.5f;
        }
        return v;
    };
    const float cell = kScreeCell;
    int placed = 0, at_cliff = 0;
    for (int cz = cz0; cz < cz1; ++cz)
        for (int cx = cx0; cx < cx1; ++cx) {
            // (a quick look at the cell's middle: level open ground far from any cliff has none)
            const float mx = (float(cx) + 0.5f) * cell, mz = (float(cz) + 0.5f) * cell;
            const float mh = h_at(mx, mz);
            if (mh < params.water_level + 0.3f) continue;
            {
                float steepest = n_y_at(mx, mz);
                for (int k = 0; k < 4; ++k) steepest = (std::min)(steepest, n_y_at(mx + (k < 2 ? (k == 0 ? -12.0f : 12.0f) : 0.0f), mz + (k >= 2 ? (k == 2 ? -12.0f : 12.0f) : 0.0f)));
                if (steepest > 0.88f) continue;
            }
            for (int k = 0; k < 5; ++k) {
                // (the R2 sequence, shifted per cell)
                const float fx = glm::fract(0.7548776f * float(k + 1) + hh(cx, cz, 1)), fz = glm::fract(0.5698403f * float(k + 1) + hh(cx, cz, 2));
                const float wx = (float(cx) + fx) * cell, wz = (float(cz) + fz) * cell;
                const float h = h_at(wx, wz);
                if (h < params.water_level + 0.3f) continue;
                const float ny = n_y_at(wx, wz);
                if (90.0f - 90.0f * ny > 38.0f) continue;                      // the slope limit
                // uphill, and whether a cliff stands there
                const float e = 1.5f;
                glm::vec2 up(h_at(wx + e, wz) - h_at(wx - e, wz), h_at(wx, wz + e) - h_at(wx, wz - e));
                const float ul = glm::length(up);
                float cliff_d = 1e9f;
                if (ul > 1e-4f) {
                    up /= ul;
                    for (float d = 3.0f; d <= 14.1f; d += 2.75f)
                        if (n_y_at(wx + up.x * d, wz + up.y * d) < 0.55f) { cliff_d = d; break; }
                }
                const float w_steep = 0.55f * (1.0f - glm::smoothstep(0.76f, 0.90f, ny)) * (h > params.rock_band_h - 25.0f ? 1.0f : 0.45f);
                const float w_cliff = cliff_d < 1e8f ? 1.0f - 0.45f * cliff_d / 14.0f : 0.0f;
                const float w = (std::max)(w_steep, w_cliff);
                if (w < 0.04f) continue;
                const float clump = glm::clamp(0.45f + 2.4f * fbm6(glm::vec2(wx, wz) * 0.045f), 0.03f, 1.0f);
                if (hh(cx * 5 + k, cz, 3) > w * clump) continue;
                if (params.blocked(wx, wz)) continue;
                if (params.road && wx > params.road->bb_min.x && wx < params.road->bb_max.x &&
                    wz > params.road->bb_min.y && wz < params.road->bb_max.y &&
                    params.road->distance(wx, wz) < params.road->half_width + params.road->shoulder + 1.2f) continue;
                const float r1 = hh(cx * 5 + k, cz, 4), r2 = hh(cx * 5 + k, cz, 5), r3 = hh(cx * 5 + k, cz, 6), r4 = hh(cx * 5 + k, cz, 7);
                float sc = glm::mix(0.07f, 0.55f, r1 * r1 * r1);
                if (cliff_d < 1e8f) sc *= glm::mix(0.8f, 1.9f, cliff_d / 14.0f * r2);      // the big blocks roll furthest
                ScatterInstance si{};
                // Its flat bed lies level and the ground falls away under it (to 38 degrees, and the
                // stone is drawn up to 1.5 x larger far off: scatter.vert): sunk by the sink drawn
                // above only, a slab stood up to ~0.6 of its size over the ground on its downhill
                // side - a grey plate floating over the slope (2026-11-27, at (517, 135)). Now the
                // bed also goes down to the lowest ground under the stone's outline.
                const int kind = (std::min)(int(r4 * float(kScreeMeshes)), kScreeMeshes - 1);
                const ScreeExtent ext = scree_mesh_extent(kind);
                const float R = 0.8f * ext.radius * sc * 1.25f;
                float gmin = h;
                for (int a = 0; a < 8; ++a) {
                    const float t = float(a) * 0.78539816f;
                    gmin = (std::min)(gmin, h_at(wx + R * std::cos(t), wz + R * std::sin(t)));
                }
                const float y_sink = h - sc * (0.12f + 0.42f * r2);
                const float y_bed = gmin - ext.bed * sc - 0.03f;            // (bed: the mesh's lowest point, < 0)
                si.pos_scale = glm::vec4(wx, (std::min)(y_sink, y_bed), wz, sc);
                const float tint = 0.86f + 0.26f * r3;
                si.rot_tint = glm::vec4(r3 * glm::two_pi<float>() + 4.0f * glm::two_pi<float>(), tint * 1.02f, tint, tint * 0.95f);
                out[kind].push_back(si);
                ++placed;
                if (cliff_d < 1e8f) ++at_cliff;
            }
        }
    if (at_cliff_out) *at_cliff_out += at_cliff;
    return placed;
}

// The angular scree meshes (kScreeMeshes): a block broken along 7 - 11 planes - the points of
// an icosphere pulled in to the nearest plane - with flat faces (a normal per triangle) and its
// base 0.3 below the middle, as the lumpy stone's (scatter.vert). Seeded: the same every run.
void build_scree_mesh_data(int kind, std::vector<Vertex>& verts, std::vector<uint32_t>& idx) {
    std::mt19937 rng(uint32_t(0x5C7EE + kind * 7919));
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    // planes: normal, distance (a slab-like stone for kind 3)
    std::vector<glm::vec4> planes;
    const int np = 7 + int(u(rng) * 5.0f);
    const glm::vec3 stretch = kind == 3 ? glm::vec3(1.25f, 0.55f, 1.0f) : glm::vec3(1.0f + 0.35f * u(rng), 0.75f + 0.3f * u(rng), 1.0f);
    for (int i = 0; i < np; ++i) {
        float z = u(rng) * 2.0f - 1.0f, a = u(rng) * glm::two_pi<float>(), r = std::sqrt(1.0f - z * z);
        glm::vec3 n(r * std::cos(a), z, r * std::sin(a));
        if (i == 0) n = glm::vec3(0.0f, -1.0f, 0.0f);            // a flat bed underneath
        planes.push_back(glm::vec4(n, 0.62f + 0.3f * u(rng)));
    }
    // the unit icosphere, subdivided twice
    std::vector<glm::vec3> P;
    std::vector<uint32_t> T;
    { std::vector<Vertex> iv; build_rock_mesh_data(iv, T); for (const Vertex& v : iv) P.push_back(v.position); }
    for (glm::vec3& p : P) {
        glm::vec3 d = glm::normalize(p);
        float r = 1.0f;
        for (const glm::vec4& pl : planes) {
            const float c = glm::dot(d, glm::vec3(pl));
            if (c > 1e-3f) r = (std::min)(r, pl.w / c);
        }
        p = d * r * stretch + glm::vec3(0.0f, 0.30f, 0.0f);
    }
    verts.clear(); idx.clear();
    for (size_t t = 0; t + 2 < T.size(); t += 3) {
        const glm::vec3 a = P[T[t]], b = P[T[t + 1]], c = P[T[t + 2]];
        glm::vec3 n = glm::cross(b - a, c - a);
        const float l = glm::length(n);
        if (l < 1e-9f) continue;
        n /= l;
        if (glm::dot(n, a + b + c - glm::vec3(0.0f, 0.9f, 0.0f)) < 0.0f) n = -n;
        for (const glm::vec3& q : { a, b, c }) {
            idx.push_back(uint32_t(verts.size()));
            verts.push_back(Vertex{ q, n, glm::vec2(0.0f) });
        }
    }
}


ScreeExtent scree_mesh_extent(int kind) {
    static const std::array<ScreeExtent, kScreeMeshes> ext = [] {
        std::array<ScreeExtent, kScreeMeshes> e{};
        for (int k = 0; k < kScreeMeshes; ++k) {
            std::vector<Vertex> v; std::vector<uint32_t> ix;
            build_scree_mesh_data(k, v, ix);
            float r = 0.0f, lo = 0.0f;
            for (const Vertex& q : v) { r = (std::max)(r, std::sqrt(q.position.x * q.position.x + q.position.z * q.position.z)); lo = (std::min)(lo, q.position.y); }
            e[size_t(k)] = ScreeExtent{ (std::max)(r, 0.1f), lo };
        }
        return e;
    }();
    return ext[size_t(std::clamp(kind, 0, kScreeMeshes - 1))];
}

ScatterSet build_scatter(VkDevice device, VmaAllocator alloc, VkQueue queue,
                         uint32_t queue_family, const Heightmap& hm,
                         const ScatterParams& params) {
    ScatterSet s{};
    std::vector<Vertex> verts;
    std::vector<uint32_t> idx;
    build_rock_mesh_data(verts, idx);
    s.rock_mesh = create_mesh_from_data(device, alloc, queue, queue_family,
                                        verts.data(), uint32_t(verts.size()),
                                        idx.data(), uint32_t(idx.size()));
    if (hm.heights.empty() || params.max_instances <= 0) return s;

    std::mt19937 rng(uint32_t(params.seed));
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    const int W = hm.width();
    auto h_at = [&](float wx, float wz) { return hm.sample_world(wx, wz); };
    auto n_y_at = [&](float wx, float wz) {
        float e = 1.0f;
        float dx = h_at(wx + e, wz) - h_at(wx - e, wz);
        float dz = h_at(wx, wz + e) - h_at(wx, wz - e);
        return 2.0f * e / std::sqrt(dx * dx + dz * dz + 4.0f * e * e);
    };
    (void)W;

    std::vector<ScatterInstance> inst;
    inst.reserve(size_t(params.max_instances));
    const int attempts = params.max_instances * 4;
    for (int i = 0; i < attempts &&
                    int(inst.size()) < params.max_instances; ++i) {
        float wx = (u01(rng) * 2.0f - 1.0f) * params.half_extent;
        float wz = (u01(rng) * 2.0f - 1.0f) * params.half_extent;
        if (params.blocked(wx, wz)) continue;
        if (params.road && wx > params.road->bb_min.x && wx < params.road->bb_max.x &&
            wz > params.road->bb_min.y && wz < params.road->bb_max.y &&
            params.road->distance(wx, wz) + 1.6f * road_edge_jitter(wx, wz) <
                params.road->half_width + params.road->shoulder + 0.6f) continue;
        float h = h_at(wx, wz);
        if (h < params.water_level + 0.4f) continue;     // not in/at water
        float ny = n_y_at(wx, wz);
        float slope = 1.0f - ny;

        // Rule weights. Boulders: steep ground or the rock band, plus a
        // sparse scattering everywhere. Pebbles: gentler ground,
        // clustered by a low-frequency hash so they come in patches.
        float rock_w = std::clamp(slope * 2.4f, 0.0f, 1.0f);
        rock_w = (std::max)(rock_w,
                            std::clamp((h - params.rock_band_h) / 25.0f,
                                       0.0f, 1.0f));
        rock_w *= 1.0f - std::clamp((h - params.snow_band_h) / 20.0f,
                                    0.0f, 0.7f);
        float clump = hash31(glm::vec3(std::floor(wx / 9.0f), 7.0f,
                                       std::floor(wz / 9.0f)));
        float pebble_w = (1.0f - slope * 1.5f) * (clump > 0.45f ? 1.0f : 0.15f);

        float r = u01(rng);
        bool boulder = r < rock_w * 0.16f + 0.012f;       // sparse big rocks
        bool pebble  = !boulder && r < 0.55f * std::clamp(pebble_w, 0.0f, 1.0f);
        if (!boulder && !pebble) continue;

        ScatterInstance si{};
        float sc = boulder
            ? 0.15f + u01(rng) * u01(rng) * 0.45f          // 0.15-0.6 m
            : (u01(rng) < 0.28f ? 0.10f + u01(rng) * u01(rng) * 0.20f     // cobbles 0.10-0.30 m
                                : 0.035f + u01(rng) * 0.085f);            // pebbles 0.035-0.12 m
        // Sink proportionally so the flattened base sits in the ground.
        si.pos_scale = glm::vec4(wx, h - sc * 0.18f, wz, sc);
        float tint = 0.8f + u01(rng) * 0.4f;
        // Slight warm/cool per-rock variation around neutral.
        glm::vec3 tc(tint * (0.96f + u01(rng) * 0.08f),
                     tint,
                     tint * (0.94f + u01(rng) * 0.08f));
        // Stone families: most neutral, some dark basalt, pale limestone,
        // red sandstone, blue-grey slate.
        {
            float fam = u01(rng);
            if      (fam < 0.14f) tc *= glm::vec3(0.55f, 0.56f, 0.60f);
            else if (fam < 0.26f) tc *= glm::vec3(1.35f, 1.32f, 1.22f);
            else if (fam < 0.36f) tc *= glm::vec3(1.25f, 0.92f, 0.78f);
            else if (fam < 0.45f) tc *= glm::vec3(0.88f, 0.96f, 1.10f);
        }
        si.rot_tint = glm::vec4(u01(rng) * glm::two_pi<float>(),
                                tc.x, tc.y, tc.z);
        inst.push_back(si);
    }

    // (scree and boulder fields: streamed round the camera - scree_place below, vk_engine/scree_stream.cpp)

    // ---- Boulders in the water: rounded stones 0.4 - 2.5 m (the lumpy rock above, larger), part
    // under water, in clusters: across the lip of each of the stream's steps (the water pours
    // in tongues between them), round the foot of each step, scattered down its runs; and along
    // the shallows by the river's banks in lines. By rule, the same on every PC. Each is an
    // obstacle the current parts round (water_fx.cpp river_pier_add: the water shader's pillow,
    // wake and eddies), and the larger ones (r >= 0.4) are solid (water_boulder_add).
    {
        int nb = 0;
        uint32_t bs = 0xB0D1Du;
        auto bu = [&bs]() { bs ^= bs << 13; bs ^= bs >> 17; bs ^= bs << 5; return float(bs >> 8) / 16777216.0f; };
        auto boulder = [&](glm::vec2 p, float r, float water_y) {
            if (std::abs(p.x) > 1000.0f || std::abs(p.y) > 1000.0f) return;      // (the home tile: not only the scattered stones' square)
            const float g = h_at(p.x, p.y);
            if (water_y - g > 1.9f * r) r = (std::min)((water_y - g) / 1.6f, 1.25f);     // (big enough to show: or under water, as some are)
            ScatterInstance si{};
            si.pos_scale = glm::vec4(p.x, g - r * 0.35f, p.y, r);
            const float tint = 0.55f + 0.3f * bu();
            si.rot_tint = glm::vec4(bu() * glm::two_pi<float>(), tint * 0.95f, tint * 0.97f, tint);
            inst.push_back(si);
            river_pier_add(p, r * 0.9f);
            water_boulder_add(p, g, r);
            ++nb;
        };
        const wc::Course& st = wc::stream(params.water_level);
        for (size_t k = 0; st.ok && k + 1 < st.pts.size(); ++k) {
            const glm::vec4 A = st.pts[k], B = st.pts[k + 1];
            const glm::vec2 a(A), b(B), d = glm::normalize(b - a), nrm(-d.y, d.x);
            const float L = glm::distance(a, b), hw = std::abs(B.w);
            if (B.w < 0.0f) {
                // the lip: 3 - 5 stones across, with gaps between them
                const int n = 3 + int(bu() * 2.99f);
                for (int i = 0; i < n; ++i) {
                    const float lat = hw * (-1.1f + 2.2f * (float(i) + 0.3f + 0.4f * bu()) / float(n));
                    boulder(a + d * (L - 1.6f + 1.2f * bu()) + nrm * lat, 0.25f + 0.45f * bu(), A.z);
                }
                // the foot: 2 - 3 larger ones at the sides of the pool
                const int m = 2 + int(bu() * 1.99f);
                for (int i = 0; i < m; ++i)
                    boulder(b + d * (1.0f + 4.0f * bu()) + nrm * (hw * (bu() < 0.5f ? -1.0f : 1.0f) * (0.4f + 0.6f * bu())), 0.4f + 0.8f * bu(), B.z);
            } else if (A.z - B.z > 0.2f) {
                // (more on a steep sheet: they break it into white water)
                const bool steep = (A.z - B.z) / (std::max)(L, 1.0f) > 0.08f;
                const int n = steep ? 3 + int(bu() * 3.99f) : 1 + int(bu() * 2.99f);
                for (int i = 0; i < n; ++i) {
                    const float t = bu();
                    boulder(a + d * (L * t) + nrm * (hw * (bu() * 2.0f - 1.0f) * 0.9f), 0.25f + 0.5f * bu(), glm::mix(A.z, B.z, t));
                }
            }
        }
        // The river (2026-11-27), where a river leaves its boulders - by its natural channel
        // (terrain.h world_river_channel: pools, riffles, bends): CLUSTERS on the riffles, a key
        // stone with one or two smaller ones lodged against its upstream face and a few sheltered
        // in its lee (the commonest stone pattern of a gravel-bed river); a line along the TOE of
        // the cut bank on the outside of a bend (the bank's armour, washed out of it); none in the
        // pools (sand and silt). The point bars' cobbles are the shore kit's (rock_formations.cpp
        // place_shore). VIBE_RIVER_BOULDERS_OLD=1: the old rule below (a line by one bank every ~45 m).
        static const bool riv_old = [] { const char* e = std::getenv("VIBE_RIVER_BOULDERS_OLD"); return e && *e && *e != '0'; }();
        if (!riv_old) {
            int n_cl = 0, n_toe = 0;
            std::string cl_at;      // (where the clusters are: the log line below - for looking at them)
            for (float s = 150.0f; s < 2450.0f; s += 6.0f) {
                glm::vec2 dir;
                const glm::vec2 c = world_river_centre(s, &dir);
                if (std::abs(c.x) > 990.0f || std::abs(c.y) > 990.0f) continue;
                if (glm::distance(c, glm::vec2(43.4f, 297.4f)) < 60.0f) continue;          // (the stone bridge's pool)
                RiverChannel ch;
                if (!world_river_channel(c.x, c.y, ch) || ch.pool > 0.05f) continue;
                const glm::vec2 nrm(-dir.y, dir.x);
                const float lvl = params.water_level - ch.drop;
                auto depth = [&](glm::vec2 p) { return lvl - h_at(p.x, p.y); };
                // a riffle: a cluster somewhere across it, where the water is 0.2 - 0.95 m deep
                if (bu() < 0.30f * (1.0f - glm::smoothstep(0.15f, 0.55f, ch.P))) {
                    const glm::vec2 k = c + nrm * ((bu() * 2.0f - 1.0f) * 0.75f * ch.W) + dir * (bu() * 6.0f);
                    const float dk = depth(k);
                    if (dk > 0.2f && dk < 0.95f) {
                        // (the key stone stands out of the water - a stone drawn 0.35 r into the bed
                        //  shows 0.65 r: sized by the depth so its top clears the surface)
                        const float rk = std::clamp(dk / 0.6f + 0.15f * bu(), 0.45f, 1.3f);
                        boulder(k, rk, lvl);
                        const int ns = 1 + int(bu() * 1.99f);                                  // (lodged upstream)
                        for (int i = 0; i < ns; ++i) {
                            const float r = 0.18f + 0.15f * bu();
                            boulder(k - dir * (rk * 0.85f + r * 0.6f) + nrm * ((bu() * 2.0f - 1.0f) * rk * 0.8f), r, lvl);
                        }
                        const int nl = 1 + int(bu() * 2.99f);                                  // (sheltered in its lee)
                        for (int i = 0; i < nl; ++i) {
                            const float r = 0.15f + 0.20f * bu();
                            boulder(k + dir * (rk + 0.4f + 2.0f * bu()) + nrm * ((bu() * 2.0f - 1.0f) * rk * 1.1f), r, lvl);
                        }
                        ++n_cl;
                        { char b[48]; std::snprintf(b, sizeof(b), " (%.0f, %.0f) s %.0f", double(k.x), double(k.y), double(s)); cl_at += b; }
                    }
                }
                // the outside of a bend: along the toe of the cut bank, in 0.3 - 1.2 m of water
                const float ab = std::abs(ch.b);
                if (ab > 0.35f && bu() < 0.55f * ab) {
                    const float out = ch.b > 0.0f ? -1.0f : 1.0f;              // (+b turns left: the outside is to the right)
                    float off = 0.3f * ch.W;
                    for (; off < 2.0f * ch.W + 6.0f; off += 0.5f) if (depth(c + nrm * (out * off)) < 1.0f) break;
                    if (off < 2.0f * ch.W + 6.0f) {
                        const int n = 2 + int(bu() * 2.99f);
                        for (int i = 0; i < n; ++i) {
                            const glm::vec2 p = c + dir * (float(i) * 1.9f + bu() * 0.8f) + nrm * (out * (off - 0.4f + 0.9f * bu()));
                            const float dp = depth(p);
                            if (dp > 0.15f && dp < 1.5f) boulder(p, 0.35f + 0.55f * bu(), lvl);
                        }
                        ++n_toe;
                    }
                }
            }
            log::infof("[scatter] river boulders by the channel: %d riffle clusters, %d cut-bank toes; clusters at%s", n_cl, n_toe, cl_at.c_str());
        }
        // the river (the old rule): every ~45 m, by one bank, a line of 3 - 6 where the water is 0.4 - 1.3 m deep
        if (riv_old) {
            const glm::vec2* rp = nullptr;
            const int rn = world_river_course(rp);
            auto world_of = [](glm::vec2 q) { glm::vec2 w = q; for (int k = 0; k < 6; ++k) w = q - world_river_wander(w); return w; };
            float s = 0.0f;
            for (int i = 0; i + 1 < rn; ++i) {
                const glm::vec2 a = rp[i], b = rp[i + 1];
                const float len = glm::distance(a, b);
                const glm::vec2 qd = (b - a) / len, nrm(-qd.y, qd.x);
                for (float u = 20.0f; u < len; u += 45.0f) {
                    if (s + u < 150.0f || bu() > 0.6f) continue;
                    const glm::vec2 q = a + qd * u;
                    if (glm::distance(world_of(q), glm::vec2(43.4f, 297.4f)) < 40.0f) continue;     // (the stone bridge's pool)
                    const float sd = bu() < 0.5f ? -1.0f : 1.0f;
                    // out from the channel's edge until the water is shallow enough
                    float off = 6.0f;
                    for (; off < 16.0f; off += 0.7f) { const glm::vec2 w = world_of(q + nrm * (sd * off)); const float dpt = params.water_level - h_at(w.x, w.y); if (dpt < 1.3f) break; }
                    if (off >= 16.0f) continue;
                    const int n = 3 + int(bu() * 3.99f);
                    for (int j = 0; j < n; ++j) {
                        const glm::vec2 w = world_of(q + qd * (float(j) * 2.6f + bu()) + nrm * (sd * (off + bu() * 1.2f)));
                        const float dpt = params.water_level - h_at(w.x, w.y);
                        if (dpt < 0.2f || dpt > 1.6f) continue;
                        boulder(w, 0.35f + 0.6f * bu(), params.water_level);
                    }
                }
                s += len;
            }
        }
        log::infof("[scatter] %d boulders in the water (the stream's steps and runs, the river's shallows)", nb);
    }

    // ---- Small plants: ferns + three flower species ----
    {
        std::vector<Vertex> pv; std::vector<uint32_t> pi;
        for (int sp = 0; sp < ScatterSet::kPlantSpecies; ++sp) {
            pv.clear(); pi.clear();
            switch (sp) {
            case 0: build_fern(pv, pi); break;
            // { height, nodes, leaves, leaf_len, leaf_w, palmate, branches, branch_len,
            //   petals, head_r, cup, petal_w, raceme, raceme_len, raceme_roll, pedicel_pitch, lean, seed }
            case 1: build_herb(pv, pi, { 0.34f, 5, 3, 0.17f, 0.030f, false, 2, 0.11f, 14, 0.058f, 0.05f, 0.70f, 0, 0.3f, 137.5f, 62.0f, 0.0f, 3u }); break;   // daisy: branched, several heads
            case 2: build_herb(pv, pi, { 0.44f, 5, 3, 0.20f, 0.040f, false, 1, 0.13f, 5, 0.075f, 0.55f, 1.05f, 0, 0.3f, 137.5f, 62.0f, 0.25f, 5u }); break;   // poppy: cup + a bud
            case 3: build_herb(pv, pi, { 0.34f, 3, 3, 0.24f, 0.022f, false, 0, 0.10f, 6, 0.036f, -0.9f, 0.95f, 6, 0.50f, 12.0f, 118.0f, 2.6f, 7u }); break;   // bluebell: one-sided nodding raceme
            case 4: build_herb(pv, pi, { 0.48f, 6, 4, 0.16f, 0.018f, false, 2, 0.14f, 16, 0.050f, 0.20f, 0.45f, 0, 0.3f, 137.5f, 62.0f, 0.0f, 9u }); break;   // cornflower: thin rays, branched
            case 5: build_herb(pv, pi, { 0.26f, 4, 3, 0.13f, 0.045f, false, 3, 0.09f, 5, 0.034f, 0.70f, 1.10f, 0, 0.3f, 137.5f, 62.0f, 0.0f, 11u }); break;  // buttercup: loose cyme of small cups
            case 7: build_reed(pv, pi); break;
            case 8:  build_clover(pv, pi); break;
            case 9:  build_plantain(pv, pi); break;
            case 10: build_dandelion(pv, pi); break;
            case 11: build_nettle(pv, pi); break;
            // foxglove: tall one-sided spike of drooping bells; thistle: branched, purple tufts
            case 12: build_herb(pv, pi, { 0.95f, 4, 4, 0.24f, 0.060f, false, 0, 0.10f, 6, 0.030f, -1.2f, 1.0f, 14, 0.55f, 22.0f, 105.0f, 0.35f, 17u }); break;
            case 13: build_herb(pv, pi, { 0.62f, 6, 5, 0.17f, 0.030f, false, 2, 0.12f, 30, 0.026f, 2.4f, 0.35f, 0, 0.3f, 137.5f, 62.0f, 0.0f, 19u }); break;
            case 14: build_mushrooms(pv, pi); break;
            case 15: build_grass_tuft(pv, pi); break;
            case 17: build_grass_turf(pv, pi); break;
            case 18: build_meadow(pv, pi); break;
            case 16: build_water_lily(pv, pi); break;
            case 19: case 20: case 21: case 22: case 23: case 24: case 25: case 26:
            case 27: case 28: case 29: build_debris(pv, pi, sp - 19); break;      // (27..29: the strand line - wrack, shells, driftwood)
            case 30: case 31: case 32: case 33: case 34: build_sea_life(pv, pi, sp - 30, 0); break;     // (scatter_sea_meshes.inl)
            case 6: build_herb(pv, pi, { 0.66f, 4, 4, 0.20f, 0.040f, true, 0, 0.10f, 5, 0.030f, 0.45f, 0.95f, 12, 0.48f, 137.5f, 58.0f, 0.0f, 13u }); break;  // lupin: palmate leaves, dense spike
            }
            s.plant_mesh[sp] = create_mesh_from_data(device, alloc, queue, queue_family,
                                                     pv.data(), uint32_t(pv.size()),
                                                     pi.data(), uint32_t(pi.size()));
            {   // (box diagonal at scale 1: the clutter shadow maps' caster cut - clutter_shadow.cpp)
                glm::vec3 lo(1e9f), hi(-1e9f);
                for (const Vertex& v : pv) { lo = glm::min(lo, v.position); hi = glm::max(hi, v.position); }
                s.plant_diag[sp] = pv.empty() ? 0.0f : glm::length(hi - lo);
            }
            // Levels of detail. A simplified copy keeps the shape and the
            // per-part colouring (the uv carries the part id and the sway
            // weight, so it is an attribute the simplifier must respect).
            auto simplified = [&](const std::vector<Vertex>& v, const std::vector<uint32_t>& idx, float ratio, uint32_t& tris_out) {
                Mesh m{};
                tris_out = 0;
                if (v.empty() || idx.size() < 36) return m;
                std::vector<uint32_t> out(idx.size());
                const size_t target = std::max<size_t>(12, size_t(float(idx.size()) * ratio) / 3 * 3);
                const float w[2] = { 2.0f, 0.5f };
                float err = 0.0f;
                size_t n = meshopt_simplifyWithAttributes(out.data(), idx.data(), idx.size(), &v[0].position.x, v.size(), sizeof(Vertex),
                                                          &v[0].uv.x, sizeof(Vertex), w, 2, nullptr, target, 0.12f, 0, &err);
                // Thin, loose geometry (blades, petals) often cannot be collapsed that far: then by clustering.
                if (n > size_t(float(idx.size()) * std::min(0.9f, ratio * 1.7f)))
                    n = meshopt_simplifySloppy(out.data(), idx.data(), idx.size(), &v[0].position.x, v.size(), sizeof(Vertex),
                                               nullptr, target, 0.20f, &err);
                if (n < 3 || n >= idx.size()) return m;
                out.resize(n);
                std::vector<Vertex> ov(v.size());
                const size_t nv = meshopt_optimizeVertexFetch(ov.data(), out.data(), out.size(), v.data(), v.size(), sizeof(Vertex));
                tris_out = uint32_t(n / 3);
                return create_mesh_from_data(device, alloc, queue, queue_family, ov.data(), uint32_t(nv), out.data(), uint32_t(out.size()));
            };
            uint32_t t1 = 0, t2 = 0;
            if (sp == 16) {
                std::vector<Vertex> fv; std::vector<uint32_t> fi;
                build_water_lily(fv, fi, true);
                s.plant_mesh_far[sp] = create_mesh_from_data(device, alloc, queue, queue_family,
                                                             fv.data(), uint32_t(fv.size()), fi.data(), uint32_t(fi.size()));
                t1 = uint32_t(fi.size() / 3);
                s.plant_mesh_far2[sp] = simplified(fv, fi, 0.45f, t2);
            } else if (sp == 17 || sp == 18) {
                // (the turf's and the meadow's own far clumps: scatter_plant_meshes.inl)
                for (int lv = 1; lv <= 2; ++lv) {
                    std::vector<Vertex> fv; std::vector<uint32_t> fi;
                    if (sp == 17) build_grass_turf(fv, fi, lv); else build_meadow(fv, fi, lv);
                    (lv == 1 ? s.plant_mesh_far[sp] : s.plant_mesh_far2[sp]) = create_mesh_from_data(device, alloc, queue, queue_family,
                                                             fv.data(), uint32_t(fv.size()), fi.data(), uint32_t(fi.size()));
                    (lv == 1 ? t1 : t2) = uint32_t(fi.size() / 3);
                }
            } else if (sp >= 30) {
                // (sea life: its own lighter builds - the simplifier merges the thin blades and small fish)
                for (int lv = 1; lv <= 2; ++lv) {
                    std::vector<Vertex> fv; std::vector<uint32_t> fi;
                    build_sea_life(fv, fi, sp - 30, lv);
                    (lv == 1 ? s.plant_mesh_far[sp] : s.plant_mesh_far2[sp]) = create_mesh_from_data(device, alloc, queue, queue_family,
                                                             fv.data(), uint32_t(fv.size()), fi.data(), uint32_t(fi.size()));
                    (lv == 1 ? t1 : t2) = uint32_t(fi.size() / 3);
                }
            } else if (!std::getenv("VIBE_NO_PLANT_LOD")) {
                s.plant_mesh_far[sp] = simplified(pv, pi, 0.32f, t1);
                s.plant_mesh_far2[sp] = simplified(pv, pi, 0.11f, t2);
            }
            log::infof("[scatter] species %d mesh: %u tris, far %u, far2 %u", sp, uint32_t(pi.size() / 3), t1, t2);
        }
        std::vector<ScatterInstance> per[ScatterSet::kPlantSpecies];
        const float ext = std::min(params.half_extent * 1.3f, 280.0f);
        for (int i = 0; i < 420000; ++i) {
            float wx = (u01(rng) * 2.0f - 1.0f) * ext;
            float wz = (u01(rng) * 2.0f - 1.0f) * ext;
            if (params.blocked(wx, wz)) continue;
            if (params.road && wx > params.road->bb_min.x && wx < params.road->bb_max.x &&
                wz > params.road->bb_min.y && wz < params.road->bb_max.y &&
                params.road->distance(wx, wz) + road_edge_jitter(wx, wz) < params.road->half_width + 0.4f) continue;
            float h = h_at(wx, wz);
            if (h < params.water_level + 0.6f || h > params.rock_band_h + 5.0f) continue;
            float ny = n_y_at(wx, wz);
            if (ny < 0.8f) continue;
            // Patches: each species owns low-frequency noise regions so
            // flowers come in drifts of one colour, ferns in damp hollows.
            auto patch = [&](float f, float seed) {
                return hash31(glm::vec3(std::floor(wx * f), seed, std::floor(wz * f))) * 0.6f +
                       hash31(glm::vec3(std::floor(wx * f * 3.1f), seed + 9.0f, std::floor(wz * f * 3.1f))) * 0.4f;
            };
            float pf = patch(0.06f, 1.0f), pd = patch(0.05f, 2.0f), pp = patch(0.045f, 3.0f), pb = patch(0.055f, 4.0f);
            float pc = patch(0.05f, 5.0f), pu = patch(0.065f, 6.0f), pl = patch(0.04f, 7.0f);
            int sp = -1;
            float r = u01(rng) / std::max(params.flower_density, 0.01f);
            if (pf > 0.62f && r < 0.22f) sp = 0;
            else if (pd > 0.60f && r < 0.55f) sp = 1;
            else if (pp > 0.64f && r < 0.55f) sp = 2;
            else if (pb > 0.64f && r < 0.55f) sp = 3;
            else if (pc > 0.66f && r < 0.50f) sp = 4;
            else if (pu > 0.63f && r < 0.60f) sp = 5;
            else if (pl > 0.70f && r < 0.40f) sp = 6;
            if (sp < 0) continue;
            ScatterInstance si{};
            float sc = (sp == 0) ? 0.55f + u01(rng) * 0.6f : 1.1f + u01(rng) * 0.6f;
            si.pos_scale = glm::vec4(wx, h - 0.02f, wz, sc);
            glm::vec3 col;
            switch (sp) {
            case 0: col = glm::vec3(0.10f, 0.22f, 0.06f) * (0.8f + 0.4f * u01(rng)); break;
            case 1: col = glm::vec3(0.85f, 0.84f, 0.80f); break;
            case 2: col = glm::vec3(0.75f, 0.06f, 0.03f) * (0.85f + 0.3f * u01(rng)); break;
            case 3: col = glm::vec3(0.22f, 0.20f, 0.62f) * (0.85f + 0.3f * u01(rng)); break;
            case 4: col = glm::vec3(0.16f, 0.26f, 0.85f) * (0.85f + 0.3f * u01(rng)); break;   // cornflower
            case 5: col = glm::vec3(0.95f, 0.76f, 0.06f) * (0.9f + 0.2f * u01(rng)); break;    // buttercup
            default: {   // lupin: pink .. purple drifts
                float k = u01(rng);
                col = glm::mix(glm::vec3(0.80f, 0.30f, 0.55f), glm::vec3(0.45f, 0.22f, 0.75f), k);
                break;
            }
            }
            si.rot_tint = glm::vec4(u01(rng) * glm::two_pi<float>(), col.x, col.y, col.z);
            per[sp].push_back(si);
        }
        // Reed beds along the shore: dense clumps on the wet margin, from a
        // little below the waterline (standing in the shallows) to just above.
        {
            int reeds = 0;
            for (int i = 0; i < 600000 && reeds < 9000; ++i) {
                float wx = (u01(rng) * 2.0f - 1.0f) * ext;
                float wz = (u01(rng) * 2.0f - 1.0f) * ext;
                if (params.blocked(wx, wz)) continue;
                if (params.road && wx > params.road->bb_min.x && wx < params.road->bb_max.x &&
                    wz > params.road->bb_min.y && wz < params.road->bb_max.y &&
                    params.road->distance(wx, wz) < params.road->half_width + params.road->shoulder + 1.0f) continue;
                float h = h_at(wx, wz);
                if (h < params.water_level - 0.35f || h > params.water_level + 0.30f) continue;   // at the waterline only (they stood as lone bright fans in the low meadows up to 0.9 m above it)
                if (n_y_at(wx, wz) < 0.72f) continue;
                // Beds, not a uniform fringe: low-frequency patches plus density
                // falling off with height above the water.
                float bed = hash31(glm::vec3(std::floor(wx * 0.11f), 31.0f, std::floor(wz * 0.11f))) * 0.6f +
                            hash31(glm::vec3(std::floor(wx * 0.37f), 37.0f, std::floor(wz * 0.37f))) * 0.4f;
                float wet = 1.0f - glm::smoothstep(params.water_level + 0.05f, params.water_level + 0.30f, h);
                if (bed < 0.42f || u01(rng) > wet * glm::clamp(params.flower_density, 0.0f, 2.0f)) continue;
                ScatterInstance si{};
                si.pos_scale = glm::vec4(wx, h - 0.03f, wz, 0.75f + 0.55f * u01(rng));
                glm::vec3 col = glm::mix(glm::vec3(0.32f, 0.38f, 0.16f), glm::vec3(0.42f, 0.40f, 0.20f), u01(rng));
                si.rot_tint = glm::vec4(u01(rng) * glm::two_pi<float>(), col.x, col.y, col.z);
                per[7].push_back(si);
                ++reeds;
            }
            // Water lilies: rafts of pads on the quiet shallows, in groups -
            // a group is a patch of 20-60 rafts within a few metres, mostly
            // close to the shore (10 cm to 1.1 m of water).
            {
                int lilies = 0;
                for (int g = 0; g < 90000 && lilies < 9000; ++g) {
                    const float gx = (u01(rng) * 2.0f - 1.0f) * ext, gz = (u01(rng) * 2.0f - 1.0f) * ext;
                    const float gh = h_at(gx, gz);
                    if (gh > params.water_level - 0.12f || gh < params.water_level - 1.0f) continue;
                    const int n = 20 + int(u01(rng) * 40.0f);
                    const float gr = 2.0f + 3.5f * u01(rng);
                    const bool pink = u01(rng) < 0.3f;
                    for (int k = 0; k < n; ++k) {
                        const float a = u01(rng) * glm::two_pi<float>(), d = gr * std::sqrt(u01(rng));
                        const float wx = gx + std::cos(a) * d, wz = gz + std::sin(a) * d;
                        const float h = h_at(wx, wz);
                        if (h > params.water_level - 0.10f || h < params.water_level - 1.15f) continue;
                        // The whole raft must float: no pad may lie on the
                        // shore or poke into the bank (a raft reaches ~0.6 m x scale).
                        const float sc = 0.8f + 0.7f * u01(rng);
                        bool afloat = true;
                        for (int q = 0; q < 8 && afloat; ++q) {
                            const float qa = float(q) * 0.7853982f;
                            if (h_at(wx + std::cos(qa) * 0.72f * sc, wz + std::sin(qa) * 0.72f * sc) > params.water_level - 0.06f) afloat = false;
                        }
                        if (!afloat) continue;
                        ScatterInstance si{};
                        si.pos_scale = glm::vec4(wx, params.water_level, wz, sc);
                        // Flower colour; a raft without a flower is marked by a
                        // dark tint (the shader hides its petals).
                        glm::vec3 col = pink ? glm::vec3(0.92f, 0.55f, 0.66f) : glm::vec3(0.95f, 0.94f, 0.88f);
                        if (u01(rng) < 0.55f) col = glm::vec3(0.02f);
                        si.rot_tint = glm::vec4(u01(rng) * glm::two_pi<float>(), col.x, col.y, col.z);
                        per[16].push_back(si);
                        ++lilies;
                    }
                }
                log::infof("[scatter] %d water lily rafts", lilies);
            }
            // THE RIVER'S OWN PLANTS, along the whole of it inside the home tile. (The passes
            // above scatter within 280 m of the castle only, and find a river's narrow margin
            // by chance: downstream the water was bare.) The rule is engine/river_plants.h -
            // lily rafts on the slow shallows, reed beds at the waterline, ferns, long grass
            // and flowers up the banks. The stations beyond the home tile get the same from
            // vk_engine/river_plants.cpp as the player comes near them.
            if (!std::getenv("VIBE_NO_RIVER_PLANTS")) {
                river_rule::Counts rc;
                const int stations = river_rule::station_count();
                for (int k = 0; k < stations; ++k) {
                    if (!river_rule::in_home(river_rule::station(k).mid)) continue;
                    river_rule::plants_at(k, params.water_level + water_level_off(river_rule::station(k).mid.x, river_rule::station(k).mid.y), h_at,      // (the level there: the river falls to the sea - water_fx.cpp)
                        [&](float x, float z, bool water) {
                            if (params.blocked(x, z)) return true;
                            // (on a road - the castle's, or a highway's line inside the home tile - and, for what stands in the water, under its bridge)
                            return params.road && x > params.road->bb_min.x && x < params.road->bb_max.x && z > params.road->bb_min.y && z < params.road->bb_max.y &&
                                   params.road->distance(x, z) < params.road->half_width + (water ? 2.5f : params.road->shoulder + 1.0f);
                        }, true, per, rc);
                }
                log::infof("[scatter] along the river: %d lily rafts, %d reeds, %d plants on its banks", rc.lilies, rc.reeds, rc.bank);
            }
        }

        // ---- Ground cover. Ecology, the way open-world games layer it:
        // meadows get clover drifts, plantain and dandelions (plantain also
        // crowds trampled path edges); forest edges nettle clumps and
        // foxgloves; the shaded forest floor mushroom clusters; thistles
        // stand alone in rough grass. `cover` = how much tree crown is
        // overhead (0 open .. 1 under a canopy), from a 4 m grid. ----
        {
            const float gd = glm::clamp(params.ground_density, 0.0f, 3.0f);
            const int G = int(std::ceil(2.0f * ext / 4.0f));
            std::vector<float> cover(size_t(G) * size_t(G), 0.0f);
            if (params.trees) {
                for (const glm::vec3& t : *params.trees) {
                    const float R = t.z * 1.35f + 2.0f;
                    const int x0 = std::max(0, int((t.x - R + ext) / 4.0f)), x1 = std::min(G - 1, int((t.x + R + ext) / 4.0f));
                    const int z0 = std::max(0, int((t.y - R + ext) / 4.0f)), z1 = std::min(G - 1, int((t.y + R + ext) / 4.0f));
                    for (int gz = z0; gz <= z1; ++gz)
                        for (int gx = x0; gx <= x1; ++gx) {
                            const float cx = -ext + (float(gx) + 0.5f) * 4.0f, cz = -ext + (float(gz) + 0.5f) * 4.0f;
                            const float d = std::sqrt((cx - t.x) * (cx - t.x) + (cz - t.y) * (cz - t.y));
                            float& c = cover[size_t(gz) * size_t(G) + size_t(gx)];
                            c = std::min(1.0f, c + std::max(0.0f, 1.0f - d / R));
                        }
                }
            }
            auto cover_at = [&](float x, float z) {
                const float fx = (x + ext) / 4.0f - 0.5f, fz = (z + ext) / 4.0f - 0.5f;
                const int ix0 = std::clamp(int(std::floor(fx)), 0, G - 2), iz0 = std::clamp(int(std::floor(fz)), 0, G - 2);
                const float tx = glm::clamp(fx - float(ix0), 0.0f, 1.0f), tz = glm::clamp(fz - float(iz0), 0.0f, 1.0f);
                auto C = [&](int a, int b) { return cover[size_t(b) * size_t(G) + size_t(a)]; };
                return glm::mix(glm::mix(C(ix0, iz0), C(ix0 + 1, iz0), tx), glm::mix(C(ix0, iz0 + 1), C(ix0 + 1, iz0 + 1), tx), tz);
            };
            auto gpatch = [&](float x, float z, float f, float seed) {
                return hash31(glm::vec3(std::floor(x * f), seed, std::floor(z * f))) * 0.6f +
                       hash31(glm::vec3(std::floor(x * f * 3.1f), seed + 9.0f, std::floor(z * f * 3.1f))) * 0.4f;
            };
            const int tries = int(520000.0f * gd);
            for (int i = 0; i < tries; ++i) {
                const float wx = (u01(rng) * 2.0f - 1.0f) * ext;
                const float wz = (u01(rng) * 2.0f - 1.0f) * ext;
                if (params.blocked(wx, wz)) continue;
                float road_d = 1e9f;
                if (params.road && wx > params.road->bb_min.x - 4.0f && wx < params.road->bb_max.x + 4.0f &&
                    wz > params.road->bb_min.y - 4.0f && wz < params.road->bb_max.y + 4.0f)
                    road_d = params.road->distance(wx, wz) + road_edge_jitter(wx, wz) - params.road->half_width;
                if (road_d < 0.35f) continue;                                      // never on the paving
                const float h = h_at(wx, wz);
                if (h < params.water_level + 0.5f || h > params.rock_band_h + 3.0f) continue;
                if (n_y_at(wx, wz) < 0.80f) continue;
                const float cv = cover_at(wx, wz);
                const float edge = std::max(0.0f, 1.0f - std::abs(cv - 0.35f) / 0.35f);   // forest margin, peaks at cover 0.35
                const float verge = 1.0f - glm::smoothstep(0.4f, 3.0f, road_d);           // trampled path edge
                const float r = u01(rng);
                int sp = -1;
                // Weighted pick (probability per try; the try count carries
                // the density slider): the weights encode where each grows.
                float w[7];
                w[0] = (cv < 0.30f && gpatch(wx, wz, 0.07f, 21.0f) > 0.45f) ? 0.40f : 0.0f;                 // clover drifts
                w[1] = (gpatch(wx, wz, 0.09f, 22.0f) > 0.35f ? 0.06f : 0.015f) * (1.0f - cv) + 0.30f * verge;  // plantain (+ path edges)
                w[2] = (cv < 0.35f && gpatch(wx, wz, 0.06f, 23.0f) > 0.30f) ? 0.05f : 0.0f;               // dandelion
                w[3] = gpatch(wx, wz, 0.12f, 24.0f) > 0.45f ? 0.07f * edge : 0.0f;                        // nettle clumps
                w[4] = 0.014f * edge;                                                                   // foxglove
                w[5] = cv < 0.2f ? 0.0035f : 0.0f;                                                      // lone thistles
                w[6] = (cv > 0.45f && gpatch(wx, wz, 0.15f, 25.0f) > 0.58f) ? 0.035f * cv : 0.0f;          // fungi
                float acc = 0.0f;
                for (int k = 0; k < 7; ++k) { acc += w[k]; if (r < acc) { sp = 8 + k; break; } }
                if (sp < 0) continue;
                ScatterInstance si{};
                float sc = 0.85f + 0.4f * u01(rng);
                if (sp == 8) sc = 0.8f + 0.5f * u01(rng);
                if (sp == 11 || sp == 12) sc = 0.8f + 0.45f * u01(rng);
                si.pos_scale = glm::vec4(wx, h - (sp == 14 ? 0.01f : 0.015f), wz, sc);
                glm::vec3 col;
                switch (sp) {
                case 8:  col = u01(rng) < 0.8f ? glm::vec3(0.88f, 0.86f, 0.80f) : glm::vec3(0.85f, 0.55f, 0.65f); break;   // white / pink clover
                case 10: col = glm::vec3(0.98f, 0.74f, 0.04f) * (0.9f + 0.15f * u01(rng)); break;
                case 12: col = glm::mix(glm::vec3(0.80f, 0.32f, 0.62f), glm::vec3(0.62f, 0.25f, 0.70f), u01(rng)); break;
                case 13: col = glm::vec3(0.58f, 0.22f, 0.62f) * (0.85f + 0.3f * u01(rng)); break;
                case 14: {
                    const float k = u01(rng);
                    col = k < 0.08f ? glm::vec3(0.72f, 0.10f, 0.05f)                        // the odd red one
                        : glm::mix(glm::vec3(0.50f, 0.33f, 0.18f), glm::vec3(0.68f, 0.56f, 0.40f), u01(rng));
                    break;
                }
                default: col = glm::vec3(0.6f, 0.6f, 0.6f); break;                          // leaf-only: tint unused
                }
                si.rot_tint = glm::vec4(u01(rng) * glm::two_pi<float>(), col.x, col.y, col.z);
                per[sp].push_back(si);
            }
            // ---- Grass tufts: clumps of long grass over the open ground, in
            // soft patches (smooth low-frequency noise, like the EZ-Tree demo's
            // 'patchiness'), thinning out under the trees. ----
            {
                auto vnoise = [&](float x, float z, float seed) {
                    const float fx = std::floor(x), fz = std::floor(z);
                    float tx = x - fx, tz = z - fz;
                    tx = tx * tx * (3.0f - 2.0f * tx); tz = tz * tz * (3.0f - 2.0f * tz);
                    auto H = [&](float a, float b) { return hash31(glm::vec3(a, seed, b)); };
                    return glm::mix(glm::mix(H(fx, fz), H(fx + 1.0f, fz), tx),
                                    glm::mix(H(fx, fz + 1.0f), H(fx + 1.0f, fz + 1.0f), tx), tz);
                };
                int tufts = 0;
                const int ttries = int(1600000.0f * std::min(gd, 2.0f));
                // One tuft: fresh green to yellow-green, `dry` pulls it to straw.
                auto add_tuft = [&](float wx, float wz, float h, float size, float dry, float r0, float r1, float r2) {
                    ScatterInstance si{};
                    si.pos_scale = glm::vec4(wx, h - 0.02f, wz, size);
                    glm::vec3 col = glm::mix(glm::vec3(0.085f, 0.20f, 0.045f), glm::vec3(0.20f, 0.30f, 0.07f), r0);
                    col = glm::mix(col, glm::vec3(0.34f, 0.31f, 0.13f), glm::clamp(dry, 0.0f, 1.0f) * 0.8f) * (0.85f + 0.3f * r1);
                    si.rot_tint = glm::vec4(r2 * glm::two_pi<float>(), col.x, col.y, col.z);
                    per[15].push_back(si);
                };
                // Own random stream per attempt / per cell (not the shared rng):
                // painting grass somewhere must not move anything else.
                uint32_t trs = 1u;
                auto tu = [&trs]() { trs ^= trs << 13; trs ^= trs >> 17; trs ^= trs << 5; return float(trs >> 8) / 16777216.0f; };
                auto tseed = [&trs](uint32_t k, uint32_t salt) {
                    trs = ((k + 1u) * 2654435761u) ^ salt; trs ^= trs >> 15; trs *= 0x2C1B3C6Du; trs ^= trs >> 12; trs |= 1u;
                };
                static const bool kAutoTufts = std::getenv("VIBE_NO_TUFTS") == nullptr;
                // The automatic tufts are placed on the GPU every frame, as the reference game places
                // its grass (shaders/tuft_place.comp). Here only the picture of the rules that
                // pass reads is made - the game renders one from above; ours comes from the same
                // rules the tufts were placed by before: where no long grass may grow (painted
                // grass has its own tufts below, buildings, the road, water, bare rock), thinner
                // under the trees, drier in places.
                if (kAutoTufts && !params.tufts_cpu) {
                    const int N = ScatterSet::kTuftCapN;
                    s.tuft_cap_ext = ext;
                    s.tuft_rules.assign(size_t(N) * size_t(N) * 4, 0);
                    s.tuft_cap_gen = 1;
                    const float texel = 2.0f * ext / float(N);
                    jobs::parallel_for(N, 4, [&](int j_begin, int j_end) {
                        for (int j = j_begin; j < j_end; ++j)
                            for (int i = 0; i < N; ++i) {
                                const float wx = -ext + (float(i) + 0.5f) * texel, wz = -ext + (float(j) + 0.5f) * texel;
                                const float h = h_at(wx, wz);
                                uint8_t* r = &s.tuft_rules[(size_t(j) * size_t(N) + size_t(i)) * 4];
                                float road_d = 1e9f;
                                if (params.road && wx > params.road->bb_min.x - 4.0f && wx < params.road->bb_max.x + 4.0f &&
                                    wz > params.road->bb_min.y - 4.0f && wz < params.road->bb_max.y + 4.0f)
                                    road_d = params.road->distance(wx, wz);
                                const bool grows = !(params.paint && params.paint->at(kPaintGrass, wx, wz)) && !params.blocked(wx, wz) &&
                                                   !(road_d + road_edge_jitter(wx, wz) - (params.road ? params.road->half_width : 0.0f) < 0.7f) &&
                                                   h >= params.water_level + 0.4f && h <= params.rock_band_h;
                                if (!grows) continue;
                                const float open = 1.0f - glm::smoothstep(0.25f, 0.65f, cover_at(wx, wz));
                                r[0] = uint8_t(std::clamp((0.15f + 0.85f * open) * 255.0f, 1.0f, 255.0f));
                                r[1] = uint8_t(glm::smoothstep(0.55f, 0.8f, vnoise(wx * 0.05f, wz * 0.05f, 47.0f)) * 255.0f);
                            }
                    });
                }
                for (int i = 0; kAutoTufts && params.tufts_cpu && i < ttries && tufts < 120000; ++i) {
                    tseed(uint32_t(i), 0x7F4A7C15u);
                    const float wx = (tu() * 2.0f - 1.0f) * ext;
                    const float wz = (tu() * 2.0f - 1.0f) * ext;
                    if (params.paint && params.paint->at(kPaintGrass, wx, wz)) continue;   // painted: second pass
                    if (params.blocked(wx, wz)) continue;
                    if (params.road && wx > params.road->bb_min.x - 4.0f && wx < params.road->bb_max.x + 4.0f &&
                        wz > params.road->bb_min.y - 4.0f && wz < params.road->bb_max.y + 4.0f &&
                        params.road->distance(wx, wz) + road_edge_jitter(wx, wz) - params.road->half_width < 0.7f) continue;
                    const float h = h_at(wx, wz);
                    if (h < params.water_level + 0.4f || h > params.rock_band_h) continue;
                    if (n_y_at(wx, wz) < 0.78f) continue;
                    const float n = vnoise(wx * 0.022f, wz * 0.022f, 41.0f) * 0.65f + vnoise(wx * 0.075f, wz * 0.075f, 43.0f) * 0.35f;
                    const float open = 1.0f - glm::smoothstep(0.25f, 0.65f, cover_at(wx, wz));
                    const float dens = (0.06f + 0.94f * glm::smoothstep(0.40f, 0.60f, n)) * (0.15f + 0.85f * open);
                    // Clumps, as the reference game's placement makes them (its sceneautomaticplacement
                    // shader: every accepted point brings up to five children on a disc of a metre
                    // round it): a big tuft with a few smaller ones close by, and bare ground
                    // between the clumps - instead of single tufts spread evenly. Fewer points
                    // are accepted to make up for it.
                    if (tu() > dens * 0.42f) continue;
                    const float size = 0.8f + 0.7f * tu();
                    // Drier, strawier clumps here and there.
                    const float dry = glm::smoothstep(0.55f, 0.8f, vnoise(wx * 0.05f, wz * 0.05f, 47.0f)) * tu() * 0.9f;
                    add_tuft(wx, wz, h, size, dry, tu(), tu(), tu());
                    ++tufts;
                    const int kids = 1 + int(tu() * 3.999f);                 // 1 .. 4
                    for (int k = 0; k < kids && tufts < 120000; ++k) {
                        const float ca = tu() * glm::two_pi<float>(), cr = 0.22f + 0.78f * std::sqrt(tu());
                        const float cx = wx + std::cos(ca) * cr, cz = wz + std::sin(ca) * cr;
                        const float csize = size * (0.5f + 0.4f * tu());
                        const float c0 = tu(), c1 = tu(), c2 = tu();
                        if (params.blocked(cx, cz)) continue;
                        if (params.road && params.road->distance(cx, cz) + road_edge_jitter(cx, cz) - params.road->half_width < 0.7f) continue;
                        const float ch = h_at(cx, cz);
                        if (ch < params.water_level + 0.4f || ch > params.rock_band_h || n_y_at(cx, cz) < 0.78f) continue;
                        add_tuft(cx, cz, ch, csize, dry * (0.7f + 0.6f * c0), c0, c1, c2);
                        ++tufts;
                    }
                }
                // Painted grass: every painted cell gets its preset's density,
                // anywhere on the map (not only near the castle).
                int painted = 0;
                if (params.paint && !params.paint->layer[kPaintGrass].empty()) {
                    const auto& lay = params.paint->layer[kPaintGrass];
                    const float cell = PaintMap::cell();
                    for (int j = 0; j < kPaintDim && painted < 260000; ++j)
                        for (int i = 0; i < kPaintDim; ++i) {
                            const uint8_t id = lay[size_t(j) * kPaintDim + size_t(i)];
                            if (id == 0 || id >= params.paint->presets.size()) continue;
                            const PaintPreset& pp = params.paint->presets[id];
                            if (pp.grass_density <= 0.0f) continue;
                            tseed(uint32_t(j * kPaintDim + i), 0x51ED270Bu);
                            const float want = pp.grass_density * 2.4f;          // tufts per 2 m cell
                            int n = int(want);
                            if (tu() < want - float(n)) ++n;
                            for (int k = 0; k < n; ++k) {
                                const float wx = (float(i) + tu()) * cell - 0.5f * kPaintSide;
                                const float wz = (float(j) + tu()) * cell - 0.5f * kPaintSide;
                                const float size = (0.8f + 0.7f * tu()) * glm::clamp(pp.grass_height, 0.3f, 3.0f);
                                const float r0 = tu(), r1 = tu(), r2 = tu();
                                if (params.road && wx > params.road->bb_min.x - 4.0f && wx < params.road->bb_max.x + 4.0f &&
                                    wz > params.road->bb_min.y - 4.0f && wz < params.road->bb_max.y + 4.0f &&
                                    params.road->distance(wx, wz) - params.road->half_width < 0.5f) continue;
                                const float h = h_at(wx, wz);
                                if (h < params.water_level + 0.15f) continue;
                                if (n_y_at(wx, wz) < 0.55f) continue;
                                add_tuft(wx, wz, h, size, pp.grass_dry * (0.75f + 0.25f * r0), r0, r1, r2);
                                ++painted;
                            }
                        }
                }
                log::infof("[scatter] %d grass tufts (+%d painted)", tufts, painted);
            }
        }

        // Lift for the raymarched ground relief (raymarch_ground_relief):
        // packed as whole turns of the Y rotation (4 mm steps), which the
        // vertex shaders read back with floor(rot / 2 pi) and fade with
        // distance exactly like the relief itself (10 - 26 m). Without it the
        // relief (~0.17 m on average) swallowed clover and plantain close by.
        // (Per-instance and independent: spread over the worker pool.)
        // NO PLANT INSIDE A ROCK (2026-12-03, round 3): ferns and flowers stood up through the feet of the home
        // tile's boulders and through the limestone slabs - the plants were placed without knowing the rocks.
        // Taken out here, after the placement: every other plant stays where it was.
        if (!params.rocks.empty()) {
            std::unordered_map<int64_t, std::vector<uint32_t>> cells;
            auto key = [](int cx, int cz) { return (int64_t(cx) << 32) ^ int64_t(uint32_t(cz)); };
            for (uint32_t ri = 0; ri < uint32_t(params.rocks.size()); ++ri) {
                const glm::vec3& f = params.rocks[ri];
                for (int cz = int(std::floor((f.y - f.z) / 8.0f)); cz <= int(std::floor((f.y + f.z) / 8.0f)); ++cz)
                    for (int cx = int(std::floor((f.x - f.z) / 8.0f)); cx <= int(std::floor((f.x + f.z) / 8.0f)); ++cx) cells[key(cx, cz)].push_back(ri);
            }
            size_t gone = 0;
            for (int sp = 0; sp < ScatterSet::kPlantSpecies; ++sp) {
                if (sp == 16) continue;                // (water lilies)
                auto& v = per[sp];
                const size_t before = v.size();
                v.erase(std::remove_if(v.begin(), v.end(), [&](const ScatterInstance& si) {
                    const auto it = cells.find(key(int(std::floor(si.pos_scale.x / 8.0f)), int(std::floor(si.pos_scale.z / 8.0f))));
                    if (it == cells.end()) return false;
                    for (uint32_t ri : it->second) {
                        const glm::vec3& f = params.rocks[ri];
                        const float dx = si.pos_scale.x - f.x, dz = si.pos_scale.z - f.y;
                        if (dx * dx + dz * dz < f.z * f.z) return true;
                    }
                    return false;
                }), v.end());
                gone += before - v.size();
            }
            log::infof("[scatter] %zu small plants taken out of %zu rocks' footprints", gone, params.rocks.size());
        }
        for (int sp = 0; sp < ScatterSet::kPlantSpecies; ++sp)
            jobs::parallel_for(int(per[sp].size()), 2048, [&, sp](int i_begin, int i_end) {
            if (sp == 16) return;                      // water lilies float: no ground relief
            for (int ii = i_begin; ii < i_end; ++ii) {
                ScatterInstance& si = per[sp][size_t(ii)];
                const float x = si.pos_scale.x, z = si.pos_scale.z;
                float d = raymarch_ground_relief(x, z, h_at(x, z), params.water_level);
                if (params.road && x > params.road->bb_min.x - 2.0f && x < params.road->bb_max.x + 2.0f &&
                    z > params.road->bb_min.y - 2.0f && z < params.road->bb_max.y + 2.0f)
                    d *= glm::smoothstep(params.road->half_width + 0.1f, params.road->half_width + 0.9f,
                                         params.road->distance(x, z));
                // Ferns and flowers (species 0-3) stand on thin stems: the drawn
                // ground is up to ~5 cm below this estimate (the soil texture's own
                // displacement is only known on the GPU), which left a visible gap
                // under some of them. Root them that much lower - the ground hides
                // the rest of the stem.
                if (sp <= 3) d -= 0.055f;
                const float q = std::clamp(std::floor(d / 0.004f + 0.5f), 0.0f, 120.0f);
                si.rot_tint.x = std::fmod(si.rot_tint.x, glm::two_pi<float>()) + glm::two_pi<float>() * q;
            }
            });

        std::vector<ScatterInstance> all;
        for (int sp = 0; sp < ScatterSet::kPlantSpecies; ++sp) {
            s.plant_first[sp] = uint32_t(all.size());
            sort_into_cells(per[sp], uint32_t(all.size()), s.plant_cells[sp]);
            s.plant_count[sp] = uint32_t(per[sp].size());
            all.insert(all.end(), per[sp].begin(), per[sp].end());
        }
        if (params.rm_params) {
            s.plant_dy.resize(all.size());
            jobs::parallel_for(int(all.size()), 2048, [&](int i_begin, int i_end) {
                for (int i = i_begin; i < i_end; ++i)
                    s.plant_dy[size_t(i)] = raymarch_fine_correction(hm, *params.rm_params, all[size_t(i)].pos_scale.x,
                                                                     all[size_t(i)].pos_scale.z, params.rm_octaves);
            });
            for (uint32_t i = 0; i < s.plant_count[16]; ++i) s.plant_dy[size_t(s.plant_first[16] + i)] = 0.0f;   // lilies float
        }
        if (!all.empty()) {
            VkBufferCreateInfo pb{};
            pb.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            pb.size = sizeof(ScatterInstance) * all.size();
            pb.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;   // (read by plant_cull.comp)
            VmaAllocationCreateInfo pa{};
            pa.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
            pa.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                       VMA_ALLOCATION_CREATE_MAPPED_BIT;
            VmaAllocationInfo pai{};
            if (vmaCreateBuffer(alloc, &pb, &pa, &s.plant_buffer, &s.plant_alloc, &pai) == VK_SUCCESS) {
                std::memcpy(pai.pMappedData, all.data(), sizeof(ScatterInstance) * all.size());
                s.plant_mapped = pai.pMappedData;
                s.plant_cpu = all;
            }
        }
        for (int sp = 0; sp < ScatterSet::kPlantSpecies; ++sp)
            log::infof("[scatter] species %d: %u instances x %u tris", sp, s.plant_count[sp], s.plant_mesh[sp].index_count / 3);
        log::infof("[scatter] plants: %u ferns, %u daisies, %u poppies, %u bluebells, %u cornflowers, %u buttercups, %u lupins, %u reeds",
                   s.plant_count[0], s.plant_count[1], s.plant_count[2], s.plant_count[3],
                   s.plant_count[4], s.plant_count[5], s.plant_count[6], s.plant_count[7]);
        log::infof("[scatter] ground: %u clover, %u plantain, %u dandelion, %u nettle, %u foxglove, %u thistle, %u fungi",
                   s.plant_count[8], s.plant_count[9], s.plant_count[10], s.plant_count[11],
                   s.plant_count[12], s.plant_count[13], s.plant_count[14]);
    }

    if (inst.empty()) return s;
    sort_into_cells(inst, 0, s.rock_cells);
    const VkDeviceSize bytes = sizeof(ScatterInstance) *
                               VkDeviceSize(inst.size());
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo ai{};
    if (vmaCreateBuffer(alloc, &bci, &aci, &s.instance_buffer,
                        &s.instance_alloc, &ai) != VK_SUCCESS) {
        log::warn("[scatter] instance buffer alloc failed");
        return s;
    }
    std::memcpy(ai.pMappedData, inst.data(), size_t(bytes));
    s.inst_mapped = ai.pMappedData;
    s.inst_cpu = inst;
    if (params.rm_params) {
        s.inst_dy.resize(inst.size());
        jobs::parallel_for(int(inst.size()), 2048, [&](int i_begin, int i_end) {
            for (int i = i_begin; i < i_end; ++i)
                s.inst_dy[size_t(i)] = raymarch_fine_correction(hm, *params.rm_params, inst[size_t(i)].pos_scale.x,
                                                                inst[size_t(i)].pos_scale.z, params.rm_octaves);
        });
    }
    s.instance_count = uint32_t(inst.size());
    log::infof("[scatter] %u clutter instances placed (rock mesh %u tris)",
               s.instance_count, s.rock_mesh.index_count / 3);
    return s;
}

void destroy_scatter(VmaAllocator alloc, ScatterSet& s) {
    destroy_mesh(alloc, s.rock_mesh);
    for (auto& m : s.plant_mesh) if (m.vertex_buffer) destroy_mesh(alloc, m);
    for (auto& m : s.plant_mesh_far) if (m.vertex_buffer) destroy_mesh(alloc, m);
    for (auto& m : s.plant_mesh_far2) if (m.vertex_buffer) destroy_mesh(alloc, m);
    if (s.plant_buffer) {
        vmaDestroyBuffer(alloc, s.plant_buffer, s.plant_alloc);
        s.plant_buffer = VK_NULL_HANDLE;
    }
    if (s.instance_buffer) {
        vmaDestroyBuffer(alloc, s.instance_buffer, s.instance_alloc);
        s.instance_buffer = VK_NULL_HANDLE;
        s.instance_alloc = nullptr;
    }
    s.instance_count = 0;
}

} // namespace vibe

namespace vibe {
void scatter_set_raymarch_surface(ScatterSet& s, bool on) {
    if (s.rm_surface == on) return;
    const float sign = on ? 1.0f : -1.0f;
    auto apply = [&](void* mapped, const std::vector<float>& dy) {
        if (!mapped) return;
        auto* p = static_cast<ScatterInstance*>(mapped);
        for (size_t i = 0; i < dy.size(); ++i) p[i].pos_scale.y += sign * dy[i];
    };
    apply(s.inst_mapped, s.inst_dy);
    apply(s.plant_mapped, s.plant_dy);
    ++s.plant_gen;
    s.rm_surface = on;
}
} // namespace vibe
