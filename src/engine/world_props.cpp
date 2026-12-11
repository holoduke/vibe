#include "engine/world_props.h"
#include "engine/veg_paint.h"

#include "engine/road.h"
#include "engine/terrain.h"
#include "engine/airfield.h"
#include "engine/quarry.h"
#include "engine/water_course.h"
#include "engine/world_places.h"
#include "engine/lsystem.h"
#include "engine/log.h"
#include "engine/jobs.h"
#include "engine/eztree.h"
#include "engine/garden.h"
#include "engine/rock_rule.h"       // (the rule for rocks in groups: few, apart, low)
#include "engine/vk_engine/rock_formations.h"     // (rockf::structure_at: the region's bedding, for the boulders' beds)
#include "engine/vk_engine/rock_sandstone.h"      // (rockf::sand_ground: no trees in the sandstone country)
#include "engine/road_clear.h"        // (THE rule that keeps rocks off every road)

#include <glm/geometric.hpp>
#include <glm/common.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <functional>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <cmath>
#include <map>
#include <random>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace vibe {
#include "engine/world_props_meshes.inl"   // mesh builders for trees, bushes and rocks (conifer, broadleaf, pine, shrub, slab rock)

// Boulders sculpted and baked in Blender (tools/rocks/make_rocks.py):
// four meshes per rock; vertex uv = position in the bake atlas. Stored the
// way the vegetation vertex format wants it: u = atlas u, v = 4 (the rock
// material) + 0.45 * atlas v.
static std::vector<std::array<game::LevelMesh, kVegLods>> load_baked_rocks() {
    std::vector<std::array<game::LevelMesh, kVegLods>> rocks;
    std::ifstream f;
    for (const char* p : { "assets/rocks/rocks.qrock", "../assets/rocks/rocks.qrock" }) {
        f.open(p, std::ios::binary);
        if (f.good()) break;
        f.close(); f.clear();
    }
    if (!f.good()) return rocks;
    char magic[4]{};
    uint32_t n = 0;
    f.read(magic, 4);
    f.read(reinterpret_cast<char*>(&n), 4);
    if (std::memcmp(magic, "QRK1", 4) != 0 || n == 0 || n > 64) return rocks;
    rocks.resize(n);
    for (uint32_t r = 0; r < n; ++r)
        for (int l = 0; l < kVegLods; ++l) {
            uint32_t nv = 0, ni = 0;
            f.read(reinterpret_cast<char*>(&nv), 4);
            f.read(reinterpret_cast<char*>(&ni), 4);
            if (!f.good() || nv > 400000 || ni > 2400000) { rocks.clear(); return rocks; }
            std::vector<float> v(size_t(nv) * 8);
            f.read(reinterpret_cast<char*>(v.data()), std::streamsize(v.size() * 4));
            game::LevelMesh& m = rocks[r][size_t(l)];
            m.idx.resize(ni);
            f.read(reinterpret_cast<char*>(m.idx.data()), std::streamsize(size_t(ni) * 4));
            if (!f.good() || ni % 3 != 0 || std::any_of(m.idx.begin(), m.idx.end(), [nv](uint32_t i) { return i >= nv; })) { rocks.clear(); return rocks; }      // (whole triangles on vertices that exist: a bad file read past the vertex buffer)
            m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
            for (uint32_t i = 0; i < nv; ++i) {
                const float* q = &v[size_t(i) * 8];
                push_v(m, { glm::vec3(q[0], q[1], q[2]), glm::normalize(glm::vec3(q[3], q[4], q[5]) + glm::vec3(1e-9f)),
                            q[6], 4.0f + 0.45f * glm::clamp(q[7], 0.0f, 1.0f) });
            }
        }
    log::infof("[veg] %u baked rocks loaded (assets/rocks)", n);
    return rocks;
}

std::vector<VegArchetype> build_veg_archetypes(int seed) {
    const auto baked_rocks = load_baked_rocks();
    int baked_next = 0;
    std::vector<VegArchetype> out;
    std::mt19937 rng{ uint32_t(seed) };
    std::uniform_real_distribution<float> U(0.0f, 1.0f);
    const Ico tiny = make_ico(0), lo = make_ico(1), hi = make_ico(2), ultra = make_ico(3);
    auto finish = [](VegArchetype& a) {
        float rmax = 0.0f, ymax = 0.0f;
        for (const auto& v : a.lods[0].verts) {
            rmax = std::max(rmax, glm::length(glm::vec2(v.p.x, v.p.z)));
            ymax = std::max(ymax, v.p.y);
        }
        a.height = ymax;
        a.radius = std::sqrt(rmax * rmax + ymax * ymax * 0.25f);
    };
    // Pines: 7 variants - young / mature / tall-narrow spruce / broad old
    // pine (height, tier count, base radius).
    for (int v = 0; v < 10; ++v) {                     // (10: was 7)
        VegArchetype a; a.species = 0;
        const float kind = float(v % 4);
        float H  = (kind == 0 ? 8.0f : kind == 1 ? 11.0f : kind == 2 ? 15.0f : 12.0f) + 3.0f * U(rng);
        int   tiers = 6 + int(U(rng) * 3.0f) + (kind == 2 ? 2 : 0);
        float r0 = (kind == 2 ? 1.9f : kind == 3 ? 3.1f : 2.4f) + 0.6f * U(rng);
        PineParams p{ H, tiers, r0, U(rng) * 6.28f, (U(rng) - 0.5f) * 0.6f };
        for (int l = 0; l < kVegLods; ++l) build_pine(a.lods[l], p, l, lo, hi);
        finish(a); out.push_back(std::move(a));
    }
    // Old pines: 3 giants (20 m+), for the old-growth stands.
    for (int v = 0; v < 5; ++v) {
        VegArchetype a; a.species = 0; a.old = true;
        PineParams p{ 20.5f + 2.0f * float(v) + 1.5f * U(rng), 9, 3.5f + 0.5f * U(rng), U(rng) * 6.28f, (U(rng) - 0.5f) * 0.9f, true };
        for (int l = 0; l < kVegLods; ++l) build_pine(a.lods[l], p, l, lo, hi);
        finish(a); out.push_back(std::move(a));
    }
    // Broadleaf: 7 variants - wide oak, tall narrow (birch / poplar-like),
    // round ash, young tree; crown shape + branch count + outer clumps.
    for (int v = 0; v < 11; ++v) {                     // (11: was 7)
        VegArchetype a; a.species = 1;
        const int kind = v % 4;
        const glm::vec2 crown = kind == 0 ? glm::vec2(1.25f, 0.95f)    // wide oak
                              : kind == 1 ? glm::vec2(0.70f, 1.45f)    // tall narrow
                              : kind == 2 ? glm::vec2(1.00f, 1.05f)    // round
                                          : glm::vec2(0.80f, 0.85f);   // young
        OakParams p{ (kind == 1 ? 9.5f : kind == 3 ? 5.5f : 7.0f) + 3.0f * U(rng),
                     4 + int(U(rng) * 3.5f), U(rng) * 6.28f, (1.8f + 0.9f * U(rng)) * crown.x,
                     glm::vec3((U(rng) - 0.5f) * 0.8f, 0.0f, (U(rng) - 0.5f) * 0.8f),
                     crown, 4 + int(U(rng) * 4.0f) };
        for (int l = 0; l < kVegLods; ++l) build_oak(a.lods[l], p, l, lo, hi, tiny, ultra);
        finish(a); out.push_back(std::move(a));
    }
    // Old oaks: 3 veterans - wide, heavy-limbed, for the old-growth stands.
    for (int v = 0; v < 5; ++v) {
        VegArchetype a; a.species = 1; a.old = true;
        const glm::vec2 crown(1.40f + 0.12f * float(v), 0.95f);
        OakParams p{ 11.0f + 1.0f * float(v) + 1.0f * U(rng), 6, U(rng) * 6.28f, 3.2f * crown.x,
                     glm::vec3((U(rng) - 0.5f) * 1.0f, 0.0f, (U(rng) - 0.5f) * 1.0f), crown, 7, true };
        for (int l = 0; l < kVegLods; ++l) build_oak(a.lods[l], p, l, lo, hi, tiny, ultra);
        finish(a); out.push_back(std::move(a));
    }
    // Bushes: 5 variants (low wide / tall / round clusters).
    for (int v = 0; v < 5; ++v) {
        VegArchetype a; a.species = 2;
        BushParams p{ 3 + int(U(rng) * 3.0f), U(rng) * 6.28f,
                      v % 3 == 0 ? 1.35f : v % 3 == 1 ? 0.85f : 1.0f,
                      v % 3 == 0 ? 0.75f : v % 3 == 1 ? 1.45f : 1.0f };
        for (int l = 0; l < kVegLods; ++l) build_bush(a.lods[l], p, l, lo, tiny, hi);
        finish(a); out.push_back(std::move(a));
    }
    // River-bank scrub: 6 variants - bush willows low and tall, and two young alders.
    for (int v = 0; v < 6; ++v) {
        VegArchetype a; a.species = 2; a.riverside = true;
        const float seed = U(rng) * 6.28f;
        const bool alder = v >= 4;
        const float H = alder ? 4.2f + 1.4f * U(rng) : (v % 2 == 0 ? 2.1f + 0.7f * U(rng) : 3.2f + 1.1f * U(rng));
        for (int l = 0; l < kVegLods; ++l) build_river_shrub(a.lods[l], seed, alder, H, l);
        finish(a); out.push_back(std::move(a));
    }
    // Rock LOD meshes: the surface of rock_sdf.glsl's shape function without
    // its finest detail (cracks / grain are added per pixel in cube.frag by
    // evaluating the same function at the mesh surface). Real geometry: the
    // same mesh is drawn, casts the ray-traced shadow and is collided with.
    // 20480 / 5120 / 1280 / 80 triangles.
    const Ico rock_l0 = make_ico(5), rock_l1 = make_ico(4);
    for (int v = 0; v < 8; ++v) {                      // rocks (species 3)
        VegArchetype a; a.species = 3;
        // Deterministic in the variant index: shaders/rock_sdf.glsl evaluates
        // the same function (rock_params) for the per-pixel detail.
        float sd = 3.7f + 6.1f * float(v);
        float strata = (v % 2 == 0) ? 0.55f : 0.0f;
        float amp = 0.26f + 0.1f * glm::fract(float(v) * 0.37f);
        if (v % 3 == 1) {                              // slab formation (rock_params: strata < 0)
            for (int l = 0; l < kVegLods; ++l) build_slab_rock(a.lods[l], sd);
            finish(a); out.push_back(std::move(a));
            continue;
        }
        // Boulders: the Blender-sculpted ones when they are there.
        if (baked_next < int(baked_rocks.size())) {
            for (int l = 0; l < kVegLods; ++l) a.lods[l] = baked_rocks[size_t(baked_next)][size_t(l)];
            a.baked = baked_next++;
            finish(a); out.push_back(std::move(a));
            continue;
        }
        // A boulder is what is left of a block broken along a handful of
        // planes: radius along a direction = the SOFT minimum of the
        // distances to 13 random planes (soft = worn edges) - flat faces
        // meeting in rounded arrises, like fractured rock, instead of a
        // noise-displaced ball. Star-shaped by construction, so pushing an
        // icosphere out to it always gives a valid closed mesh. On top: a
        // little low-frequency swelling, mid-scale lumps, and for the
        // layered variants (v % 3 == 2) recessed bedding joints.
        (void)strata; (void)amp;
        const int np = 13;
        glm::vec3 pn[13]; float ph[13];
        {
            std::mt19937 pr{ uint32_t(1337 + v * 977) };
            std::uniform_real_distribution<float> PU(0.0f, 1.0f);
            for (int k = 0; k < np; ++k) {
                glm::vec3 n(PU(pr) * 2.0f - 1.0f, PU(pr) * 2.0f - 1.0f, PU(pr) * 2.0f - 1.0f);
                if (k < 2) n.y = std::abs(n.y) + 0.9f;            // a top face or two
                if (k == 2) n = glm::vec3(n.x * 0.3f, -1.0f, n.z * 0.3f);   // roughly flat underside
                pn[k] = glm::normalize(n + glm::vec3(1e-4f));
                ph[k] = 0.62f + 0.36f * PU(pr);
            }
        }
        const bool layered = (v % 3) == 2;
        const glm::vec3 bedN = glm::normalize(glm::vec3(0.18f * std::sin(sd), 1.0f, 0.18f * std::cos(sd)));
        auto shape = [&](glm::vec3 d) {
            const float ks = 13.0f;
            float acc = std::exp(-ks * 1.30f);
            for (int k = 0; k < np; ++k) {
                const float c = glm::dot(d, pn[k]);
                if (c > 0.05f) acc += std::exp(-ks * (ph[k] / c));
            }
            float r = -std::log(acc) / ks;
            r *= 1.0f + 0.14f * (fbm(d * 1.4f + glm::vec3(sd), 3) - 0.5f);
            glm::vec3 q = d * r;
            q += d * ((fbm(q * 4.3f + glm::vec3(sd), 3) - 0.5f) * 0.07f);          // mid-scale lumps
            if (layered) {
                // Bedding: slightly tilted layers; the joints between them
                // are weathered back a few centimetres.
                const float bcoord = glm::dot(q, bedN) * 3.4f + 0.5f * fbm(q * 0.9f + glm::vec3(sd * 1.7f), 2);
                const float fr = bcoord - std::floor(bcoord);
                const float joint = 1.0f - glm::smoothstep(0.0f, 0.10f, fr) * (1.0f - glm::smoothstep(0.86f, 1.0f, fr));
                const glm::vec3 lateral = q - bedN * glm::dot(q, bedN);
                q -= lateral * (0.075f * joint);
            }
            return glm::vec3(0.0f, 0.35f, 0.0f) + q;
        };
        const Ico* ic[kVegLods] = { &rock_l0, &rock_l1, &ultra, &lo };
        for (int l = 0; l < kVegLods; ++l) {
            LevelMesh& m = a.lods[l];
            for (const glm::vec3& d : ic[l]->v) push_v(m, { shape(glm::normalize(d)), glm::normalize(d), 0.0f, 4.0f });
            for (uint32_t idx : ic[l]->f) m.idx.push_back(idx);
            std::vector<glm::vec3> nacc(m.verts.size(), glm::vec3(0.0f));
            for (size_t i = 0; i + 2 < m.idx.size(); i += 3) {
                const uint32_t i0 = m.idx[i], i1 = m.idx[i + 1], i2 = m.idx[i + 2];
                const glm::vec3 fn = glm::cross(m.verts[i1].p - m.verts[i0].p, m.verts[i2].p - m.verts[i0].p);
                nacc[i0] += fn; nacc[i1] += fn; nacc[i2] += fn;
            }
            m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
            for (size_t i = 0; i < m.verts.size(); ++i) {
                m.verts[i].n = glm::normalize(nacc[i] + glm::vec3(1e-9f));
                m.bmin = glm::min(m.bmin, m.verts[i].p); m.bmax = glm::max(m.bmax, m.verts[i].p);
            }
        }
        finish(a); out.push_back(std::move(a));
    }
    // STANDING DEAD TREES (2026-11-30): a dead spruce and a dead oak, bare to the twig. The last two of the
    // list (nothing before them changes its number) and from a random stream of their own (nothing before
    // them changes its shape). Planted one in forty, in place of a living tree of their kind.
    {
        std::mt19937 drng{ uint32_t(seed) ^ 0x5EAD7AEEu };
        VegArchetype a; a.species = 0; a.dead = true;
        PineParams p{ 12.5f + 2.0f * U(drng), 7, 2.3f, U(drng) * 6.28f, (U(drng) - 0.5f) * 0.6f, false, true };
        for (int l = 0; l < kVegLods; ++l) build_pine(a.lods[l], p, l, lo, hi);
        finish(a); out.push_back(std::move(a));
        VegArchetype b; b.species = 1; b.dead = true;
        OakParams q{ 9.0f + 2.0f * U(drng), 5, U(drng) * 6.28f, 2.4f, glm::vec3((U(drng) - 0.5f) * 0.8f, 0.0f, (U(drng) - 0.5f) * 0.8f), glm::vec2(1.1f, 1.0f), 5, false, true };
        for (int l = 0; l < kVegLods; ++l) build_oak(b.lods[l], q, l, lo, hi, tiny, ultra);
        finish(b); out.push_back(std::move(b));
    }
    // GARDEN AND HOUSE PLANTS (2026-12-01; garden.h): clipped boxwood, grasses, small trees, house plants -
    // after everything else (nothing before them changes its number). Planted only where the buildings'
    // planters and pots are (VulkanEngine::garden_instances), never by the woods' rules.
    for (int k = 0; k < garden::kKinds; ++k)
        for (int v = 0; v < garden::kVariants; ++v) {
            VegArchetype a; a.species = 2; a.garden = k; a.garden_variant = v;
            float H = 1.0f;
            const EzTreeOptions o = garden::options(k, v, H);
            for (int l = 0; l < kVegLods; ++l) build_ez_tree(a.lods[l], o, kVegDetail[l], H);
            finish(a);
            a.garden_h = o.habit.kind == 5 ? std::max(a.height, 0.1f) : H;      // (a rosette keeps the size it grew to: eztree.cpp)
            a.garden_w = o.clip != 0 ? o.clip_shape.x * H : 0.0f;
            out.push_back(std::move(a));
        }
    if (std::getenv("VIBE_LOG_VEG")) {      // triangles of every tree / bush type, per detail bucket
        for (size_t i = 0; i < out.size(); ++i) {
            const VegArchetype& a = out[i];
            if (a.species > 2) continue;
            log::infof("[vegtris] %zu species %d cell %d%s H %.1f r %.1f: %zu / %zu / %zu / %zu", i, a.species, a.lods[0].card_cell,
                       a.old ? " old" : (a.riverside ? " river" : ""), a.height, a.radius,
                       a.lods[0].idx.size() / 3, a.lods[1].idx.size() / 3, a.lods[2].idx.size() / 3,
                       a.lods[3].idx.size() / 3);
        }
    }
    return out;
}

float river_shrub_density(float x, float z, float h, float ny, float wl) {
    const float e = world_river_distance(x, z);
    if (e > 30.0f) return 0.0f;
    const float up = h - wl;
    if (up < 0.10f || up > 3.2f || ny < 0.60f) return 0.0f;
    // On the bank: from the water's edge (about 5 m outside the channel) back to where the
    // ground has risen a couple of metres; thickest just above the water.
    float d = (1.0f - glm::smoothstep(14.0f, 30.0f, e)) * glm::smoothstep(0.10f, 0.45f, up) * (1.0f - glm::smoothstep(1.6f, 3.2f, up));
    // Thickets with gaps between them, a few bushes wide.
    auto hn = [](float px, float pz) {
        auto hv = [](int ix, int iz) {
            uint32_t n = uint32_t(ix) * 374761393u + uint32_t(iz) * 668265263u; n = (n ^ (n >> 13)) * 1274126177u;
            return float((n ^ (n >> 16)) & 0xFFFFu) / 65535.0f;
        };
        const float fx = std::floor(px), fz = std::floor(pz);
        float tx = px - fx, tz = pz - fz; tx = tx * tx * (3.0f - 2.0f * tx); tz = tz * tz * (3.0f - 2.0f * tz);
        const int ix = int(fx), iz = int(fz);
        return glm::mix(glm::mix(hv(ix, iz), hv(ix + 1, iz), tx), glm::mix(hv(ix, iz + 1), hv(ix + 1, iz + 1), tx), tz);
    };
    const float thick = hn(x / 17.0f, z / 17.0f) * 0.65f + hn(x / 6.0f + 9.0f, z / 6.0f) * 0.35f;
    d *= glm::smoothstep(0.27f, 0.55f, thick);          // (2026-11-25: the gaps a little narrower - about a quarter more scrub)
    // Down the river: the reeds have the banks by the castle's lake; the scrub takes over
    // toward the sea (the river runs away from the castle, so distance from it is how far
    // downstream this is).
    const float down = glm::smoothstep(150.0f, 620.0f, std::sqrt(x * x + z * z));
    return d * glm::mix(0.22f, 1.0f, down);
}

std::vector<VegInstance> place_vegetation(const Heightmap& hm, const Road* road,
                                          const WorldPropParams& P,
                                          const std::vector<VegArchetype>& arch,
                                          std::vector<collision::AABB>& cols,
                                          WorldPropStats& st) {
    std::vector<VegInstance> out;
    if (hm.heights.empty() || arch.empty()) return out;
    // VIBE_LOG_INIT=1: the seconds of each part ("[veg-place] ..."), and at the end a fingerprint of the whole
    // result - two builds that plant the same forest log the same number.
    static const bool kLogParts = std::getenv("VIBE_LOG_INIT") != nullptr;
    auto ph_t = std::chrono::steady_clock::now();
    auto ph = [&](const char* what) {
        const auto n = std::chrono::steady_clock::now();
        if (kLogParts) log::infof("[veg-place] %-10s %6.0f ms (%zu instances so far)", what, std::chrono::duration<double, std::milli>(n - ph_t).count(), out.size());
        ph_t = n;
    };
    std::vector<int> by_species[4];
    std::vector<int> river_pool;                       // river-bank scrub: its own rule below
    std::vector<int> old_trees[2];                     // old-growth pines / broadleaf
    int dead_tree[2] = { -1, -1 };                     // the snag of each kind
    for (size_t i = 0; i < arch.size(); ++i) {
        if (arch[i].garden >= 0) continue;               // (garden plants: only in the buildings' planters)
        if (arch[i].dead && arch[i].species < 2) { dead_tree[arch[i].species] = int(i); continue; }
        if (arch[i].riverside) { river_pool.push_back(int(i)); continue; }
        if (arch[i].old && arch[i].species < 2) old_trees[arch[i].species].push_back(int(i));
        else by_species[arch[i].species].push_back(int(i));
    }
    std::mt19937 rng(uint32_t(P.seed) ^ 0x9E3779B9u);
    std::uniform_real_distribution<float> U(0.0f, 1.0f);
    auto u = [&]() { return U(rng); };
    auto h_at = [&](float x, float z) { return hm.sample_world(x, z); };
    auto ny_at = [&](float x, float z) {
        float e = 1.5f;
        float dx = h_at(x + e, z) - h_at(x - e, z), dz = h_at(x, z + e) - h_at(x, z - e);
        return 2.0f * e / std::sqrt(dx * dx + dz * dz + 4.0f * e * e);
    };
    auto road_d = [&](float x, float z) {
        if (!road || road->empty()) return 1e9f;
        if (x < road->bb_min.x || x > road->bb_max.x || z < road->bb_min.y || z > road->bb_max.y) return 1e9f;
        return road->distance(x, z);
    };
    const places::Registry& PL = places::home();
    const int props_layer = PL.layer("props");
    auto excluded = [&](float x, float z) {
        for (const auto& k : P.keep_out)
            if ((x - k.x) * (x - k.x) + (z - k.y) * (z - k.y) < k.z * k.z) return true;
        if (wc::stream_distance(glm::vec2(x, z), P.water_level) < 2.0f) return true;      // (not in the stream: engine/water_course.h)
        if (world_track_works(x, z, 1.5f)) return true;                    // (not on a cut track's bed, ditch, cut bank or fill: highway.h in_track_works)
        // (not on a hand-made place that keeps the clutter off - the airfield, the quarry:
        //  assets/world/home.places, layer "props"; engine/world_places.h)
        if (PL.blocked(props_layer, x, z, 0.0f)) return true;
        static const bool kSandGround = std::getenv("VIBE_NO_SANDSTONE_GROUND") == nullptr;      // (asked once: the question to the environment was in every try)
        if (kSandGround && rockf::sand_ground(x, z) > 0.0f) return true;   // (the white sandstone country is bare, its soft edge too: vk_engine/rock_sandstone.h)
        return false;
    };
    const float road_clear = road ? road->half_width + road->shoulder : 0.0f;
    // Forest density 0..1 (1 = closed forest). Large-scale noise with high
    // contrast (thick woods / open meadows / thin edges) plus hand-placed
    // zones: dense forest on the far (north-west) shore of the castle
    // lake, an open ring around the castle, and big treeless meadows.
    auto blob = [](float x0, float z0, float cx, float cz, float r) {
        float dx = (x0 - cx) / r, dz = (z0 - cz) / r;
        return std::exp(-(dx * dx + dz * dz) * 2.0f);
    };
    auto forest_exact = [&](float x, float z) {
        float n = fbm(glm::vec3(x * 0.0042f, 11.0f, z * 0.0042f), 3) * 0.8f +
                  fbm(glm::vec3(x * 0.017f, 4.0f, z * 0.017f), 2) * 0.35f;
        float d = std::clamp((n - 0.50f) * 6.0f, 0.0f, 1.0f);
        d = std::max(d, std::min(1.0f, blob(x, z, -70.0f, -200.0f, 190.0f) * 1.6f));   // far shore
        d = std::max(d, std::min(1.0f, blob(x, z, -230.0f, -60.0f, 120.0f) * 1.3f));
        float clear = 1.0f - std::clamp((std::sqrt(x * x + z * z) - 75.0f) / 40.0f, 0.0f, 1.0f);
        clear = std::max(clear, blob(x, z, 170.0f, 140.0f, 110.0f) * 1.4f);           // SE meadow
        clear = std::max(clear, blob(x, z, 40.0f, 330.0f, 120.0f) * 1.4f);
        return std::clamp(d * (1.0f - std::min(clear, 1.0f)), 0.0f, 1.0f);
    };
    // Forest density is smooth (>= ~60 m features + 100 m+ blobs), so a
    // 2 m grid baked on all cores and sampled bilinearly matches it while
    // taking the 5-octave noise out of the 3.5 M-attempt placement loops
    // (startup: ~0.9 s -> ~0.2 s).
    const float fcell = 2.0f;
    const float fext = P.veg_half_extent + 8.0f;
    const int fn = int(std::ceil(2.0f * fext / fcell)) + 2;
    std::vector<float> fgrid(size_t(fn) * size_t(fn));
    {
        const unsigned nt = (std::max)(1u, std::thread::hardware_concurrency());
        std::vector<std::thread> th;
        for (unsigned t = 0; t < nt; ++t)
            th.emplace_back([&, t]() {
                for (int j = int(t); j < fn; j += int(nt))
                    for (int i = 0; i < fn; ++i)
                        fgrid[size_t(j) * size_t(fn) + size_t(i)] =
                            forest_exact(-fext + float(i) * fcell, -fext + float(j) * fcell);
            });
        for (auto& t : th) t.join();
    }
    ph("forest map");
    auto forest = [&](float x, float z) {
        float fx = std::clamp((x + fext) / fcell, 0.0f, float(fn - 1) - 0.001f);
        float fz = std::clamp((z + fext) / fcell, 0.0f, float(fn - 1) - 0.001f);
        int ix = int(fx), iz = int(fz);
        float tx = fx - float(ix), tz = fz - float(iz);
        const float* r0 = &fgrid[size_t(iz) * size_t(fn) + size_t(ix)];
        const float* r1 = r0 + fn;
        return (r0[0] * (1.0f - tx) + r0[1] * tx) * (1.0f - tz) + (r1[0] * (1.0f - tx) + r1[1] * tx) * tz;
    };
    // Dry ground: the trunk AND a 3.5 m ring above water + margin, so
    // shore slopes don't put trees (or their crowns) in the lake.
    auto dry = [&](float x, float z, float margin) {
        if (h_at(x, z) < P.water_level + margin) return false;
        for (int k = 0; k < 6; ++k) {
            float a = float(k) * 1.0472f;
            if (h_at(x + std::cos(a) * 3.5f, z + std::sin(a) * 3.5f) < P.water_level + 0.6f) return false;
        }
        return true;
    };
    // 2.5 m occupancy grid keeps trunks apart.
    std::unordered_set<int64_t> occ;
    auto key2 = [](int x, int z) { return (int64_t(x) << 32) ^ int64_t(uint32_t(z)); };
    auto try_mark = [&](float x, float z, float r) {
        int r2 = int(std::ceil(r / 2.5f));
        int cx = int(std::floor(x / 2.5f)), cz = int(std::floor(z / 2.5f));
        for (int dz = -r2; dz <= r2; ++dz)
            for (int dx = -r2; dx <= r2; ++dx)
                if (occ.count(key2(cx + dx, cz + dz))) return false;
        occ.insert(key2(cx, cz));
        return true;
    };
    const float ext = P.veg_half_extent;
    // Rocks: formations (clusters of 3-7 boulders on slopes / rock band)
    // and lone erratics. Instances of the rock archetypes with a per-
    // instance vertical squash (rot_arch_phase.w).
    // `variant` < 0: any rock type. `sink`: fraction of the rock's height
    // buried (0.12 normal; pavements sit almost flush).
    // (2026-11-27: a cluster or a lone rock is never one of the SLAB archetypes - level plates read as
    //  shelves stuck in a slope; those are kept for the limestone pavements on level ground, which
    //  ask for them by `variant`. And on ground over ~55 degrees the cliff walls are the rock - a
    //  rock asked for there is not stood (`drop_steep`). Neither changes the random sequence: the
    //  same u() calls are made, so the trees after the rocks stand where they did.)
    bool drop_steep = false;
    // ROCKS THAT LIE IN THE GROUND (2026-12-03, the owner: "some rocks are really sticking out with many next to
    // each other. can it be sticking out a little less"). A cluster was 3 - 6 boulders 2.5 - 7 m across within
    // a rock's width of each other, every one sunk 12 % of its height and tipped by the SAME regional dip (up to
    // 50 degrees): a row of teeth. Now each rock has its own numbers from a hash of its place (rk_hash - not
    // from u(): the random sequence, and so every tree after the rocks, stays as it was): 30 - 62 % of it lies
    // under the ground, a share of the region's tilt between 15 and 70 % (never over 26 degrees), and the
    // cluster's rule below thins and spreads its members. VIBE_OLD_ROCKS=1: as before.
    static const bool kOldRocks = std::getenv("VIBE_OLD_ROCKS") != nullptr;
    bool drop_thin = false;             // (a cluster's member left out: set by the cluster's rule)
    float rock_sink_k = 1.0f;           // (the cluster's rule: its small members lie deeper)
    auto rk_hash = [](float x, float z, float k) { return rockrule::hash(x, z, k); };      // (the rule itself: engine/rock_rule.h)
    // (the walls' own threshold - VIBE_CLIFF_SLOPE moves both - and none dropped when the walls are off)
    static const bool kCliffWalls = std::getenv("VIBE_NO_CLIFF_WALLS") == nullptr;
    const float kCliffNy = 1.0f / std::sqrt(1.0f + rockf::cliff_steep_tan() * rockf::cliff_steep_tan());
    // NO BUSH THROUGH A ROCK (2026-12-03, seen 3 m from a boulder: a shrub growing out of the middle of the stone).
    // The bushes never asked where the rocks are. Every rock stood leaves its footprint here (x, z, radius; found
    // through 8 m cells) and a bush whose stem would be inside one is not planted. A bush has its own random
    // numbers per try, so leaving one out moves nothing else.
    std::vector<glm::vec3> rock_fp;
    std::unordered_map<int64_t, std::vector<uint32_t>> rock_fp_cells;
    auto rock_fp_add = [&](float x, float z, float r) {
        const uint32_t id = uint32_t(rock_fp.size());
        rock_fp.push_back(glm::vec3(x, z, r));
        const int x0 = int(std::floor((x - r) / 8.0f)), x1 = int(std::floor((x + r) / 8.0f)), z0 = int(std::floor((z - r) / 8.0f)), z1 = int(std::floor((z + r) / 8.0f));
        for (int cz = z0; cz <= z1; ++cz) for (int cx = x0; cx <= x1; ++cx) rock_fp_cells[(int64_t(cx) << 32) ^ int64_t(uint32_t(cz))].push_back(id);
    };
    auto in_rock = [&](float x, float z, float pad) {
        if (kOldRocks) return false;
        const auto it = rock_fp_cells.find((int64_t(int(std::floor(x / 8.0f))) << 32) ^ int64_t(uint32_t(int(std::floor(z / 8.0f)))));
        if (it == rock_fp_cells.end()) return false;
        for (uint32_t id : it->second) {
            const glm::vec3& f = rock_fp[id];
            const float dx = x - f.x, dz = z - f.y, r = f.z + pad;
            if (dx * dx + dz * dz < r * r) return true;
        }
        return false;
    };
    int rocks_kept_off = 0;             // (rocks whose footprint reached into a kept-clear place: left out)
    auto add_rock_ex =[&](float x, float z, float s, float ysq, int variant, float sink) {
        const auto& pool = by_species[3];
        size_t pi = variant >= 0 ? size_t(variant) % pool.size()
                                 : size_t(u() * float(pool.size())) % pool.size();
        if (variant < 0 && pi % 3 == 1) pi = (pi + 1) % pool.size();
        int ai = pool[pi];
        float gy = h_at(x, z);
        const float rot = u() * 6.2831853f;
        if (!kOldRocks && variant < 0) sink = rockrule::sink_share(rk_hash(x, z, 1.0f), rock_sink_k);
        const float y0 = gy - s * ysq * sink;
        if (drop_steep || drop_thin) return;
        // (2026-12-10: the WHOLE footprint is asked, not only the centre - a cluster's member or a pavement reached into
        //  the castle car park from outside its keep-out discs: rock_rule.h reaches_into. After the u() calls above, so
        //  the random sequence - and every tree after the rocks - stays as it was.)
        {
            const float fr = rockrule::footprint(pi % 3 == 1, s);
            if (rockrule::reaches_into(P.keep_out, x, z, fr) || PL.blocked(props_layer, x, z, fr)) {
                if (rocks_kept_off++ < 16) log::infof("[rock] left out at (%.1f, %.1f): footprint %.1f m reaches into a kept-clear place", double(x), double(z), double(fr));
                return;
            }
            // (2026-12-11: and off EVERY road - the clusters' middles asked the castle lane and the highways only inside
            //  its box, and a member stood up to 12 m from its middle; the whole footprint now, every road: road_clear.h)
            if (road_clear::on_road(x, z, fr, y0, y0 + s * ysq)) {
                road_clear::count(road_clear::kHomeRocks);
                if (road_clear::removed(road_clear::kHomeRocks) <= 24) log::infof("[rocks] on a road: a home boulder at (%.1f, %.1f, %.1f), footprint %.1f m%s", double(x), double(gy), double(z), double(fr), road_clear::keep() ? " (kept: VIBE_ROCKS_ON_ROADS)" : "");
                if (!road_clear::keep()) return;
            }
        }
        VegInstance vi{};
        vi.pos_scale = glm::vec4(x, y0, z, s);
        vi.rot_arch_phase = glm::vec4(rot, float(ai), 0.0f, ysq);
        // (2026-11-27) A sculpted boulder's beds follow the region's bedding (rockf::structure_at,
        // the field the cliff walls and formations follow): turned so its beds' dip runs down the
        // region's dip and TILTED by it (up to 50 degrees; .z of rot_arch_phase is the tilt for a
        // rock - veg.vert, cube.frag's rock branch and the ray-tracing instance in rt.cpp take it).
        // Sunk by what the tilt lifts. The limestone pavements' slabs stay level.
        if (pi % 3 != 1) {
            const glm::vec3 F = rockf::structure_at(x, z);
            const float tilt = kOldRocks ? std::min(F.y, glm::radians(50.0f))
                                         : rockrule::tilt(F.y, rk_hash(x, z, 2.0f));
            vi.rot_arch_phase.x = std::atan2(-std::cos(F.x), std::sin(F.x)) + 0.12f * (rot - 3.1415927f);
            vi.rot_arch_phase.z = tilt;
            vi.pos_scale.y -= 0.35f * s * std::sin(tilt);
        }
        out.push_back(vi);
        rock_fp_add(x, z, rockrule::footprint(pi % 3 == 1, s));
        if (pi % 3 == 1) {
            // Slab formation: one collider per bed, so the steps are steps.
            const float c = std::cos(rot), sn = std::sin(rot);
            for (const SlabBed& b : slab_beds(3.7f + 6.1f * float(pi))) {
                const float top = y0 + (0.35f + b.yc + b.th + 0.018f) * s * ysq;
                const float bot = std::min(gy, y0) - 1.0f;
                // The bed is an irregular rotated polygon; world colliders are
                // axis-aligned boxes. Cover it with a grid of boxes whose
                // centres lie inside the polygon (finer for big pavements), so
                // you stand where the rock is and nowhere else.
                const int N = (s > 3.0f && ysq < 0.45f) ? 4 : (s > 1.6f ? 3 : 2);
                const float R = 1.35f * b.r * s, cell = R / float(N);
                for (int gz = 0; gz < N * 2; ++gz)
                    for (int gx = 0; gx < N * 2; ++gx) {
                        const float wx = (float(gx) + 0.5f) * cell - R, wz = (float(gz) + 0.5f) * cell - R;
                        // world offset -> rock-local (inverse rotation), unit scale
                        const glm::vec2 l = glm::vec2(c * wx + sn * wz, -sn * wx + c * wz) / s - b.off;
                        bool in = true;
                        for (int k = 0; k < 5 && in; ++k)
                            // cell OVERLAPS the bed (centre within the polygon grown by ~half a cell)
                            in = glm::dot(l, glm::vec2(std::cos(b.ang[k]), std::sin(b.ang[k]))) <= b.rad[k] + 0.35f * cell / s;
                        if (!in) continue;
                        cols.push_back({ glm::vec3(x + wx - cell * 0.5f, bot, z + wz - cell * 0.5f),
                                         glm::vec3(x + wx + cell * 0.5f, top, z + wz + cell * 0.5f) });
                    }

            }
            return;
        }
        // Test aid: VIBE_LOG_ROCKS=1 lists the larger boulders near the castle.
        { static const bool kLog = std::getenv("VIBE_LOG_ROCKS") != nullptr; static int shown = 0;
          if (kLog && s > 1.6f && std::abs(x) < 160.0f && std::abs(z) < 160.0f && shown++ < 12)
              log::infof("[rock] baked %d at (%.1f, %.1f, %.1f) scale %.2f", arch[size_t(ai)].baked, x, gy, z, s); }
        float he = s * 0.72f;
        cols.push_back({ glm::vec3(x - he, gy - 1.0f, z - he),
                         glm::vec3(x + he, gy + s * ysq * 1.1f * (kOldRocks ? 1.0f : 1.0f - sink), z + he), 1 });      // (round: the walker meets the stone, not the box)
    };
    auto add_rock = [&](float x, float z, float s, float ysq) { add_rock_ex(x, z, s, ysq, -1, 0.12f); };

    for (int a = 0; a < 60000 && st.formations < P.max_formations; ++a) {
        float x = (u() * 2.0f - 1.0f) * ext, z = (u() * 2.0f - 1.0f) * ext;
        if (std::sqrt(x * x + z * z) < P.castle_clear) continue;
        if (excluded(x, z) || road_d(x, z) < road_clear + 6.0f) continue;
        float h = h_at(x, z);
        if (h < P.water_level + 1.0f) continue;
        float slope = 1.0f - ny_at(x, z);
        float want = std::clamp(slope * 2.2f, 0.0f, 1.0f);
        want = std::max(want, std::clamp((h - P.rock_band_lo + 15.0f) / 30.0f, 0.0f, 1.0f));
        want *= 0.35f + 0.65f * std::clamp(fbm(glm::vec3(x * 0.01f, 3.0f, z * 0.01f), 2) * 2.0f - 0.4f, 0.0f, 1.0f);
        if (u() > want * 0.5f) continue;
        float size = 2.5f + 4.5f * u() * u();
        if (!try_mark(x, z, size * 1.6f)) continue;
        int n = 3 + int(u() * 4.0f);
        drop_steep = kCliffWalls && ny_at(x, z) < kCliffNy;     // (steeper than the cliff walls' slope: theirs - rock_cliffs.cpp)
        float rot0 = u() * 6.2831853f;
        for (int k = 0; k < n; ++k) {
            float ang = rot0 + float(k) * 2.4f + u() * 0.6f;
            float d = (k == 0) ? 0.0f : size * (0.6f + 0.6f * u());
            float s = size * ((k == 0) ? 1.0f : 0.45f + 0.45f * u());
            float ysq = 0.6f + 0.5f * u();
            if (!kOldRocks) {
                // (fewer, further apart, more unlike: the main rock and at most three others - every other
                //  member is left out by its place's hash; the rest stand 0.9 - 1.7 widths of the main rock
                //  away instead of 0.6 - 1.2, are 0.42 - 1 of what they were, lower, and the small ones lie
                //  deepest. The same u() calls as before.)
                const float px = x + std::cos(ang) * d, pz = z + std::sin(ang) * d;
                drop_thin = !rockrule::member_kept(k, rk_hash(px, pz, 3.0f));
                if (k > 0) {
                    const float m = rockrule::member_size(rk_hash(px, pz, 4.0f));
                    d = rockrule::member_apart(d);
                    s *= m;
                    rock_sink_k = rockrule::member_sink_k(m);
                }
                ysq *= rockrule::member_squash(rk_hash(px, pz, 5.0f));
            }
            add_rock_ex(x + std::cos(ang) * d, z + std::sin(ang) * d, s, ysq, -1, 0.12f);
            drop_thin = false; rock_sink_k = 1.0f;
        }
        drop_steep = false;
        ++st.formations;
    }
    for (int a = 0; a < 40000 && st.boulders < P.max_boulders; ++a) {
        float x = (u() * 2.0f - 1.0f) * ext, z = (u() * 2.0f - 1.0f) * ext;
        if (std::sqrt(x * x + z * z) < P.castle_clear) continue;
        if (excluded(x, z) || road_d(x, z) < road_clear + 3.0f) continue;
        float h = h_at(x, z);
        if (h < P.water_level + 0.8f || h > P.tree_line + 30.0f) continue;
        if (ny_at(x, z) < 0.8f) continue;
        float s = 0.9f + 2.0f * u() * u();
        if (!try_mark(x, z, s * 1.2f)) continue;
        add_rock(x, z, s, 0.6f + 0.3f * u());
        ++st.boulders;
    }
    // Limestone pavements: wide, low slab formations lying almost flush
    // with gently sloping ground - worn stepped beds a few metres across.
    {
        int pavements = 0;
        for (int a = 0; a < 30000 && pavements < 140; ++a) {
            float x = (u() * 2.0f - 1.0f) * ext, z = (u() * 2.0f - 1.0f) * ext;
            if (std::sqrt(x * x + z * z) < P.castle_clear + 6.0f) continue;
            if (excluded(x, z) || road_d(x, z) < road_clear + 7.0f) continue;
            float h = h_at(x, z);
            if (h < P.water_level + 1.2f || h > P.tree_line + 20.0f) continue;
            if (ny_at(x, z) < 0.90f) continue;
            float s = 3.5f + 4.5f * u();
            if (!try_mark(x, z, s * 1.25f)) continue;
            const int variant = 1 + 3 * int(u() * 2.99f);          // 1, 4 or 7: the slab archetypes
            add_rock_ex(x, z, s, 0.26f + 0.16f * u(), variant, 0.10f);
            if (pavements < 4) log::infof("[rock] pavement at (%.1f, %.1f, %.1f) size %.1f", x, h, z, s);
            ++pavements;
        }
        log::infof("[rock] %d limestone pavements; %d rocks left out whose footprint reached into a kept-clear place", pavements, rocks_kept_off);
    }
    // Trees. max_trees counts trees only (out already holds the rocks).

    // Test hook: VIBE_TEST_ROCKS=1 lines up one rock of every variant on the
    // open castle road (from about (-45, 52) toward the gate) for inspection.
    if (std::getenv("VIBE_TEST_ROCKS")) {
        for (int k = 0; k < 8; ++k) {
            const float x = -45.0f + 1.25f * float(k) + ((k & 1) ? 2.6f : -2.6f);
            const float z = 52.0f - 3.9f * float(k);
            add_rock_ex(x, z, k % 3 == 1 ? 2.2f : 1.3f, k % 3 == 1 ? 0.5f : 0.85f, k, 0.12f);
        }
    }
    ph("rocks");
    const size_t rocks_placed = out.size();
    // Test hook: VIBE_TEST_TREES=x,z stands one tree of every type in rows of six from there (16 m
    // apart toward +x, a row every 20 m toward +z: conifers first, then the broadleaf trees, in
    // the order of the [vegtris] log lines of VIBE_LOG_VEG), and keeps the wood out of the way.
    float tt_x = 0.0f, tt_z = 0.0f;
    bool  tt_on = false;
    if (const char* e = std::getenv("VIBE_TEST_TREES")) {
        tt_on = std::sscanf(e, "%f,%f", &tt_x, &tt_z) == 2;
        int k = 0;
        for (size_t i = 0; tt_on && i < arch.size(); ++i) {
            if (arch[i].species > 1) continue;
            const float x = tt_x + 16.0f * float(k % 6), z = tt_z + 20.0f * float(k / 6);
            ++k;
            VegInstance vi{};
            vi.pos_scale = glm::vec4(x, h_at(x, z) - 0.05f, z, 1.0f);
            vi.rot_arch_phase = glm::vec4(0.0f, float(i), 0.0f, 0.0f);
            out.push_back(vi);
            log::infof("[vegpos] test tree %zu at (%.1f, %.1f, %.1f), %.1f m tall", i, x, vi.pos_scale.y, z, arch[i].height);
        }
    }
    {   // Dev aid: the rocks nearest the castle (where to look when tuning them).
        std::vector<size_t> ord(out.size());
        for (size_t i = 0; i < ord.size(); ++i) ord[i] = i;
        auto d2 = [&](size_t i) { return out[i].pos_scale.x * out[i].pos_scale.x + out[i].pos_scale.z * out[i].pos_scale.z; };
        std::partial_sort(ord.begin(), ord.begin() + std::min<size_t>(8, ord.size()), ord.end(), [&](size_t a, size_t b) { return d2(a) < d2(b); });
        for (size_t k = 0; k < std::min<size_t>(8, ord.size()); ++k) {
            const auto& r = out[ord[k]];
            log::infof("[rock] near castle: (%.1f, %.1f, %.1f) scale %.2f ysq %.2f arch %d", r.pos_scale.x, r.pos_scale.y, r.pos_scale.z,
                       r.pos_scale.w, r.rot_arch_phase.w, int(r.rot_arch_phase.y + 0.5f));
        }
    }
    // Every attempt draws from its own random stream (seeded by the attempt
    // number): what happens in one place - a painted area, a density change
    // - then cannot shift the trees everywhere else on the map.
    //
    // THE TRIES ARE JUDGED ON ALL CORES (2026-12-04, start-up: the 3 000 000 tree tries were 3.0 s and the
    // 500 000 bush tries 0.5 s of every start, on one thread). Nearly everything a try asks is a question
    // about the land alone - height, slope, water, roads, places, the forest map. So a block of tries is
    // JUDGED on all cores (judge_tree / judge_bush: "would one stand here, which kind, how big"), and
    // the survivors are then TAKEN one by one in the tries' own order for the two things that depend on
    // the plants before them: the occupancy grid and the cap. A taken tree draws the rest of its random
    // numbers from where the judging left its stream. The forest is the same to the last bit
    // (VIBE_LOG_INIT=1 logs a fingerprint: "[veg-place] fingerprint"). VIBE_VEG_PLACE_OLD=1: one thread.
    // RULE: what is asked in judge_* must not depend on `out`, `occ`, or anything a taken plant changes.
    static const bool kPlaceOld = std::getenv("VIBE_VEG_PLACE_OLD") != nullptr;
    const unsigned place_nt = kPlaceOld ? 1u : (std::max)(1u, std::thread::hardware_concurrency());
    const bool place_low = jobs::thread_is_low();       // (the replant runs as a streaming job: its helpers stay low too)
    auto on_all_cores = [&](int a0, int a1, const std::function<void(int, int, int)>& body) {     // body(part, begin, end)
        const int parts = int(place_nt), n = a1 - a0;
        if (parts <= 1 || n < 8192) { body(0, a0, a1); return; }
        auto cut = [&](int p) { return a0 + int(int64_t(n) * p / parts); };
        std::vector<std::thread> th;
        for (int p = 1; p < parts; ++p)
            th.emplace_back([&, p]() {
                if (place_low) { jobs::LowPriority lp; body(p, cut(p), cut(p + 1)); }
                else body(p, cut(p), cut(p + 1));
            });
        body(0, cut(0), cut(1));
        for (auto& t : th) t.join();
    };
    constexpr int kTryBlock = 262144;
    struct TreeTry { float x, z, h, scale; uint32_t rs; bool pine, old_tree; };
    auto judge_tree = [&](int a, TreeTry& T) {
        uint32_t rs = ((uint32_t(a) + 1u) * 2654435761u) ^ (uint32_t(P.seed) * 40503u);
        rs ^= rs >> 15; rs *= 0x2C1B3C6Du; rs ^= rs >> 12; rs |= 1u;
        auto u = [&rs]() { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return float(rs >> 8) / 16777216.0f; };
        float x = (u() * 2.0f - 1.0f) * ext, z = (u() * 2.0f - 1.0f) * ext;
        if (std::sqrt(x * x + z * z) < P.castle_clear) return false;
        if (excluded(x, z) || road_d(x, z) < road_clear + 4.5f) return false;
        if (tt_on && x > tt_x - 30.0f && x < tt_x + 110.0f && z > tt_z - 40.0f && z < tt_z + 100.0f) return false;
        float h = h_at(x, z);
        if (h < std::max(P.grass_band_lo, P.water_level + 2.0f) || h > P.tree_line) return false;
        if (!dry(x, z, 2.0f)) return false;
        if (ny_at(x, z) < 0.72f) return false;
        const PaintPreset* pt = P.paint ? P.paint->at(kPaintTrees, x, z) : nullptr;
        float f = forest(x, z);
        float dens = f * f + 0.004f;                  // rare lone trees in meadows
        if (pt) dens = pt->tree_density;              // painted: the preset decides (0 = none)
        if (u() > dens * P.tree_density) return false;
        bool pine = u() < std::clamp((h - 28.0f) / 30.0f, 0.15f, 0.95f);
        if (pt) pine = u() < pt->pine_share;
        float scale = 0.75f + 0.55f * u();
        if (pt) scale *= std::clamp(pt->tree_size, 0.3f, 2.5f);
        // Old-growth stands: patches of the forest (a few hundred metres
        // across) where the veterans stand - bigger, further apart, with a
        // few ordinary trees between them.
        const float og = fbm(glm::vec3(x * 0.0048f, 57.0f, z * 0.0048f), 2);
        const bool old_tree = og > 0.515f && !old_trees[pine ? 0 : 1].empty() && u() < 0.72f;
        if (old_tree) scale = 0.95f + 0.35f * u();
        T = TreeTry{ x, z, h, scale, rs, pine, old_tree };
        return true;
    };
    {
        std::vector<std::vector<TreeTry>> part(place_nt);
        bool full = false;
        for (int a0 = 0; a0 < P.tree_attempts && !full && int(out.size() - rocks_placed) < P.max_trees; a0 += kTryBlock) {
            for (auto& v : part) v.clear();
            on_all_cores(a0, std::min(P.tree_attempts, a0 + kTryBlock), [&](int p, int b, int e) {
                TreeTry T{};
                for (int a = b; a < e; ++a) if (judge_tree(a, T)) part[size_t(p)].push_back(T);
            });
            for (size_t p = 0; p < part.size() && !full; ++p)
                for (const TreeTry& T : part[p]) {
                    if (!(int(out.size() - rocks_placed) < P.max_trees)) { full = true; break; }
                    const float x = T.x, z = T.z, h = T.h, scale = T.scale;
                    const bool pine = T.pine, old_tree = T.old_tree;
                    uint32_t rs = T.rs;
                    auto u = [&rs]() { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return float(rs >> 8) / 16777216.0f; };
                    if (!try_mark(x, z, (pine ? 1.6f : 2.4f) * scale * (old_tree ? 2.1f : 1.0f))) continue;
                    const auto& pool = old_tree ? old_trees[pine ? 0 : 1] : by_species[pine ? 0 : 1];
                    int ai = pool[size_t(u() * float(pool.size())) % pool.size()];
                    // (one in forty is dead - by its place, not by the random stream the others draw from)
                    if (!old_tree && dead_tree[pine ? 0 : 1] >= 0 && glm::fract(std::sin(x * 12.9898f + z * 78.233f) * 43758.5453f) < 0.025f) ai = dead_tree[pine ? 0 : 1];
                    VegInstance vi{};
                    vi.pos_scale = glm::vec4(x, h - 0.05f, z, scale);
                    vi.rot_arch_phase = glm::vec4(u() * 6.2831853f, float(ai), u() * 6.2831853f, 0.0f);
                    out.push_back(vi);
                    float tr = 0.38f * scale;
                    cols.push_back({ glm::vec3(x - tr, h - 0.5f, z - tr),
                                     glm::vec3(x + tr, h + arch[size_t(ai)].height * scale * 0.6f, z + tr), 1 });
                    if (pine) ++st.pines; else ++st.broadleaf;
                    if (old_tree) ++st.old;
                }
        }
    }
    ph("trees");
    // Bushes (no collision). A bush asks nothing of the bushes before it: the whole try is judged on the
    // cores, and only the cap is kept in the tries' order.
    int bushes = 0;
    auto judge_bush = [&](int a, VegInstance& vi) {
        uint32_t rs = ((uint32_t(a) + 1u) * 2246822519u) ^ (uint32_t(P.seed) * 69069u);
        rs ^= rs >> 15; rs *= 0x2C1B3C6Du; rs ^= rs >> 12; rs |= 1u;
        auto u = [&rs]() { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return float(rs >> 8) / 16777216.0f; };
        float x = (u() * 2.0f - 1.0f) * ext, z = (u() * 2.0f - 1.0f) * ext;
        if (std::sqrt(x * x + z * z) < P.castle_clear - 6.0f) return false;
        if (excluded(x, z) || road_d(x, z) < road_clear + 1.5f) return false;
        float h = h_at(x, z);
        if (h < P.water_level + 1.0f || h > P.tree_line + 8.0f) return false;
        if (ny_at(x, z) < 0.75f) return false;
        const PaintPreset* pb = P.paint ? P.paint->at(kPaintBushes, x, z) : nullptr;
        float f = forest(x, z);
        if (!dry(x, z, 1.2f)) return false;
        // Undergrowth inside forests + thickets along the edges.
        float dens = std::clamp(f * 0.45f + (1.0f - std::abs(f - 0.4f) * 3.0f) * 0.5f, 0.0f, 1.0f) * 0.7f + 0.01f;
        if (pb) dens = pb->bush_density;              // painted: the preset decides (0 = none)
        if (u() > dens * P.bush_density) return false;
        float scale = 0.6f + 0.9f * u();
        const auto& pool = by_species[2];
        int ai = pool[size_t(u() * float(pool.size())) % pool.size()];
        if (in_rock(x, z, 0.35f)) return false;       // (its stem would stand inside a boulder)
        vi = VegInstance{};
        vi.pos_scale = glm::vec4(x, h, z, scale);
        vi.rot_arch_phase = glm::vec4(u() * 6.2831853f, float(ai), u() * 6.2831853f, 0.0f);
        return true;
    };
    {
        std::vector<std::vector<VegInstance>> part(place_nt);
        for (int a0 = 0; a0 < P.bush_attempts && bushes < P.max_bushes; a0 += kTryBlock) {
            for (auto& v : part) v.clear();
            on_all_cores(a0, std::min(P.bush_attempts, a0 + kTryBlock), [&](int p, int b, int e) {
                VegInstance vi{};
                for (int a = b; a < e; ++a) if (judge_bush(a, vi)) part[size_t(p)].push_back(vi);
            });
            for (size_t p = 0; p < part.size() && bushes < P.max_bushes; ++p)
                for (const VegInstance& vi : part[p]) {
                    if (bushes >= P.max_bushes) break;
                    out.push_back(vi);
                    ++bushes;
                }
        }
    }
    ph("bushes");
    // Riverside: scrub on the banks of the river (river_shrub_density). The banks are a
    // narrow strip, so the tries are thrown at the river's own box, and - unlike everything
    // above - right down to the water's edge.
    if (!river_pool.empty()) {
        int placed = 0;
        const float bx0 = std::max(-85.0f, -ext), bx1 = std::min(2095.0f, ext), bz0 = std::max(-110.0f, -ext), bz1 = std::min(780.0f, ext);
        for (int a = 0; a < P.river_attempts && placed < P.max_river_shrubs && bx1 > bx0 && bz1 > bz0; ++a) {
            uint32_t rs = ((uint32_t(a) + 1u) * 2654435761u) ^ (uint32_t(P.seed) * 40503u) ^ 0x51F15EEDu;
            rs ^= rs >> 15; rs *= 0x2C1B3C6Du; rs ^= rs >> 12; rs |= 1u;
            auto u = [&rs]() { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return float(rs >> 8) / 16777216.0f; };
            const float x = bx0 + u() * (bx1 - bx0), z = bz0 + u() * (bz1 - bz0);
            const float pick = u(), size = u(), rot = u(), phase = u(), which = u();
            if (world_river_distance(x, z) > 40.0f) continue;                 // (cheap; most tries end here)
            if (std::sqrt(x * x + z * z) < P.castle_clear) continue;
            if (excluded(x, z) || road_d(x, z) < road_clear + 2.0f) continue;
            const float h = h_at(x, z);
            const float dens = river_shrub_density(x, z, h, ny_at(x, z), P.water_level);
            if (pick > dens * P.bush_density) continue;
            if (in_rock(x, z, 0.35f)) continue;
            const int ai = river_pool[size_t(which * float(river_pool.size())) % river_pool.size()];
            VegInstance vi{};
            vi.pos_scale = glm::vec4(x, h - 0.06f, z, 0.75f + 0.55f * size);
            vi.rot_arch_phase = glm::vec4(rot * 6.2831853f, float(ai), phase * 6.2831853f, 0.0f);
            out.push_back(vi);
            ++placed;
        }
        st.river_shrubs = placed;
        if (std::getenv("VIBE_LOG_VEG")) {            // where to look: a few shrubs and trees for test captures
            int rn = 0, tn = 0, on = 0;
            for (const auto& v : out) {
                const auto& A = arch[size_t(v.rot_arch_phase.y + 0.5f)];
                if (A.riverside && v.pos_scale.x > 300.0f && rn < 4 && ++rn) std::puts(("[vegpos] river " + std::to_string(v.pos_scale.x) + " " + std::to_string(v.pos_scale.y) + " " + std::to_string(v.pos_scale.z)).c_str());
                else if (A.species <= 1 && A.old && on < 4 && ++on) std::puts(("[vegpos] old" + std::to_string(A.species) + " " + std::to_string(v.pos_scale.x) + " " + std::to_string(v.pos_scale.y) + " " + std::to_string(v.pos_scale.z)).c_str());
                else if (A.species <= 1 && !A.old && std::abs(v.pos_scale.x) < 300.0f && tn < 6 && ++tn) std::puts(("[vegpos] tree" + std::to_string(A.species) + " " + std::to_string(v.pos_scale.x) + " " + std::to_string(v.pos_scale.y) + " " + std::to_string(v.pos_scale.z)).c_str());
            }
            std::fflush(stdout);
        }
    }
    ph("river");
    // Painted areas are filled deliberately as well: the random attempts
    // above cover the whole map, so a small painted patch caught few or
    // none of them (painting a bush often planted nothing). Every painted
    // 2 m cell gets its share of plants here, from a random stream of its
    // own (stable from stroke to stroke).
    if (P.paint && !P.paint->empty()) {
        const float cell = PaintMap::cell();
        for (int j = 0; j < kPaintDim; ++j)
            for (int i = 0; i < kPaintDim; ++i) {
                const size_t k = size_t(j) * kPaintDim + size_t(i);
                const uint8_t it = P.paint->layer[kPaintTrees][k], ib = P.paint->layer[kPaintBushes][k];
                if (!it && !ib) continue;
                uint32_t rs = (uint32_t(k) + 1u) * 2654435761u ^ 0x9E3779B9u;
                rs ^= rs >> 15; rs *= 0x2C1B3C6Du; rs ^= rs >> 12; rs |= 1u;
                auto u = [&rs]() { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return float(rs >> 8) / 16777216.0f; };
                const float x = (float(i) + u()) * cell - 0.5f * kPaintSide;
                const float z = (float(j) + u()) * cell - 0.5f * kPaintSide;
                const float h = h_at(x, z);
                if (h < P.water_level + 0.4f || ny_at(x, z) < 0.6f) continue;
                if (it && it < P.paint->presets.size()) {
                    const PaintPreset& pt = P.paint->presets[it];
                    // ~one tree per 5 x 5 m at full density.
                    if (pt.trees && u() < pt.tree_density * 0.16f) {
                        const bool pine = u() < pt.pine_share;
                        const float scale = (0.75f + 0.55f * u()) * std::clamp(pt.tree_size, 0.3f, 2.5f);
                        if (!by_species[pine ? 0 : 1].empty() && try_mark(x, z, (pine ? 1.6f : 2.4f) * scale)) {
                            const auto& pool = by_species[pine ? 0 : 1];
                            const int ai = pool[size_t(u() * float(pool.size())) % pool.size()];
                            VegInstance vi{};
                            vi.pos_scale = glm::vec4(x, h - 0.05f, z, scale);
                            vi.rot_arch_phase = glm::vec4(u() * 6.2831853f, float(ai), u() * 6.2831853f, 0.0f);
                            out.push_back(vi);
                            const float tr = 0.38f * scale;
                            cols.push_back({ glm::vec3(x - tr, h - 0.5f, z - tr),
                                             glm::vec3(x + tr, h + arch[size_t(ai)].height * scale * 0.6f, z + tr), 1 });
                            if (pine) ++st.pines; else ++st.broadleaf;
                        }
                    }
                }
                if (ib && ib < P.paint->presets.size()) {
                    const PaintPreset& pb = P.paint->presets[ib];
                    // ~one bush per 2.5 x 2.5 m at full density.
                    if (pb.bushes && !by_species[2].empty() && u() < pb.bush_density * 0.6f) {
                        const auto& pool = by_species[2];
                        const int ai = pool[size_t(u() * float(pool.size())) % pool.size()];
                        VegInstance vi{};
                        vi.pos_scale = glm::vec4(x, h, z, 0.6f + 0.9f * u());
                        vi.rot_arch_phase = glm::vec4(u() * 6.2831853f, float(ai), u() * 6.2831853f, 0.0f);
                        out.push_back(vi);
                        ++bushes;
                    }
                }
            }
    }
    st.bushes = bushes;
    ph("painted");
    if (std::getenv("VIBE_LOG_VEG")) {      // ... and where the wood is thickest: the six 48 m cells with the most trees (a worst place for a timing run)
        struct Cell { int ix, iz; uint32_t trees, bushes; };
        std::vector<Cell> cells;
        for (const VegInstance& v : out) {
            const VegArchetype& A = arch[size_t(v.rot_arch_phase.y + 0.5f)];
            if (A.species > 2) continue;
            const int ix = int(std::floor(v.pos_scale.x / 48.0f)), iz = int(std::floor(v.pos_scale.z / 48.0f));
            auto it = std::find_if(cells.begin(), cells.end(), [&](const Cell& c) { return c.ix == ix && c.iz == iz; });
            if (it == cells.end()) { cells.push_back({ ix, iz, 0, 0 }); it = cells.end() - 1; }
            ++(A.species == 2 ? it->bushes : it->trees);
        }
        std::sort(cells.begin(), cells.end(), [](const Cell& a, const Cell& b) { return a.trees > b.trees; });
        for (size_t k = 0; k < std::min<size_t>(6, cells.size()); ++k)
            log::infof("[vegpos] dense cell at (%.0f, %.0f): %u trees, %u bushes in 48 m x 48 m", double(cells[k].ix) * 48.0 + 24.0, double(cells[k].iz) * 48.0 + 24.0,
                       cells[k].trees, cells[k].bushes);
    }
    if (kLogParts) {
        uint64_t fp = 1469598103934665603ull;
        auto eat = [&](const void* p, size_t n) { const unsigned char* b = static_cast<const unsigned char*>(p); for (size_t i = 0; i < n; ++i) { fp ^= b[i]; fp *= 1099511628211ull; } };
        for (const VegInstance& v : out) { eat(&v.pos_scale, sizeof(v.pos_scale)); eat(&v.rot_arch_phase, sizeof(v.rot_arch_phase)); }
        for (const collision::AABB& c : cols) { eat(&c.min, sizeof(c.min)); eat(&c.max, sizeof(c.max)); }
        log::infof("[veg-place] fingerprint %016llx (%zu instances, %zu colliders)", static_cast<unsigned long long>(fp), out.size(), cols.size());
    }
    return out;
}

} // namespace vibe
