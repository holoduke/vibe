// mesh_lod.cpp - see mesh_lod.h.
#include "engine/mesh_lod.h"

#include <meshoptimizer.h>
#include "engine/cache_dir.h"
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <unordered_set>
#include <mutex>
#include <thread>

namespace vibe {

namespace {
uint64_t fnv1a(const void* data, size_t n, uint64_t h) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
constexpr uint32_t kCacheVersion = 7;      // bump when the levels are made another way (4: the halving chain, eight levels; 5: loose pieces pruned from the first level; 6: a step that will not go is tried with a later step's error; 7: two-sided sheets get none)
constexpr size_t   kMinTris = 64;           // a mesh under this keeps its one list
constexpr size_t   kFloorTris = 24;         // no level under this many triangles
// The error each step may make at most, as a share of the mesh's size (meshopt_simplifyScale):
// generous - what a level costs on the screen is judged when it is picked (pick_mesh_lod), by its
// error; this only stops a step from flattening the thing outright.
constexpr float kStepMaxErr[kMeshLods] = { 0.004f, 0.008f, 0.016f, 0.03f, 0.06f, 0.1f, 0.15f, 0.2f };
constexpr int   kPruneFrom = 3;             // from this level on, pieces under the error go whole

// A TWO-SIDED SHEET (2026-12-10; the beach's parasols lost their white gores within metres). Cloth, awnings, thatch
// are made as sheets with every triangle twice, back to back (tools/beach/beach_lib.py sheet). Welded by position
// the two sides close every edge, so the simplifier finds no border: it folds a sheet onto itself in its own plane
// and reports an error of millimetres - a parasol's first level had lost a third of its cloth at 2 mm "error"
// (tests/test_mesh_lod.cpp). A mesh whose triangles are mostly such pairs gets no levels: it is drawn whole, and
// its own small size cuts it far off. (Such parts are small: 3 % of the beach's triangles, a fifth of the bus.)
bool mostly_two_sided(const std::vector<uint32_t>& welded) {
    const size_t n = welded.size() / 3;
    if (n == 0) return false;
    auto key = [](uint32_t a, uint32_t b, uint32_t c) {        // (the same key for a triangle's three rotations)
        if (b < a && b < c) { const uint32_t t = a; a = b; b = c; c = t; }
        else if (c < a && c < b) { const uint32_t t = c; c = b; b = a; a = t; }
        uint64_t h = (uint64_t(a) * 0x9E3779B97F4A7C15ull) ^ (uint64_t(b) * 0xC2B2AE3D27D4EB4Full + 0x165667B19E3779F9ull);
        return (h ^ (h >> 29)) * 0xBF58476D1CE4E5B9ull ^ uint64_t(c) * 0x94D049BB133111EBull;
    };
    std::unordered_set<uint64_t> tris;
    tris.reserve(n * 2);
    for (size_t t = 0; t < n; ++t) tris.insert(key(welded[3 * t], welded[3 * t + 1], welded[3 * t + 2]));
    size_t twins = 0;
    for (size_t t = 0; t < n; ++t) twins += tris.count(key(welded[3 * t], welded[3 * t + 2], welded[3 * t + 1]));
    return twins * 2 > n;
}
}  // namespace

MeshLods build_mesh_lods(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count) {
    MeshLods L;
    if (!verts || !indices || index_count < 3 * kMinTris || vertex_count < 16) return L;
    const float scale = meshopt_simplifyScale(&verts[0].position.x, vertex_count, sizeof(Vertex));
    // (what is kept in place beside the shape: the normal - a level must not shade otherwise - and
    //  the texture coordinates; light weights: across a flat-shaded model's seams they differ by a lot)
    const float w[5] = { 0.35f, 0.35f, 0.35f, 0.15f, 0.15f };
    // The mesh WELDED by position (each vertex stands for all that lie where it does): the fallback
    // for a step the careful simplifier cannot make (a face then borrows a neighbour's normal).
    std::vector<uint32_t> welded(index_count);
    meshopt_generateShadowIndexBuffer(welded.data(), indices, index_count, &verts[0].position.x, vertex_count, sizeof(glm::vec3), sizeof(Vertex));
    if (mostly_two_sided(welded)) return L;

    // (each vertex's representative in the welded mesh)
    std::vector<uint32_t> rep(vertex_count);
    for (size_t i = 0; i < vertex_count; ++i) rep[i] = uint32_t(i);
    for (size_t i = 0; i < index_count; ++i) rep[indices[i]] = welded[i];
    std::vector<uint32_t> src(indices, indices + index_count), src_w = welded;
    std::vector<uint32_t> out(index_count), out_w(index_count);
    float err_sum = 0.0f;
    size_t prev = index_count;
    for (int k = 0; k < kMeshLods; ++k) {
        const size_t target = std::max<size_t>(3 * kFloorTris, (prev / 2) / 3 * 3);
        if (target >= prev) break;
        const unsigned opts = meshopt_SimplifyPermissive | (k >= kPruneFrom ? meshopt_SimplifyPrune : 0u);
        // A STEP THAT WILL NOT GO (2026-12-01): a rough surface (a boulder whose every vertex stands off the mean
        // shape) cannot lose half its triangles within the first steps' small errors, and the chain ended there -
        // with NO level at all for a 7 680-triangle stone. The step is tried again with the error of the step two
        // further on, then four: the level it gives is coarse for its place in the chain, but its error is recorded
        // and it is only picked where that error is under the pixel limit (pick_mesh_lod).
        float e = 0.0f;
        size_t n = 0;
        bool use_welded = false;
        for (int lk = k; ; lk += 2) {
        const float lim = kStepMaxErr[lk < kMeshLods ? lk : kMeshLods - 1];
        e = 0.0f; use_welded = false;
        n = meshopt_simplifyWithAttributes(out.data(), src.data(), src.size(), &verts[0].position.x, vertex_count, sizeof(Vertex),
                                                  &verts[0].normal.x, sizeof(Vertex), w, 5, nullptr, target, lim, opts, &e);
        if (n > target + target / 2) {                     // (it would not go: try the welded mesh)
            float e2 = 0.0f;
            const size_t n2 = meshopt_simplify(out_w.data(), src_w.data(), src_w.size(), &verts[0].position.x, vertex_count, sizeof(Vertex),
                                               target, lim, k >= kPruneFrom ? meshopt_SimplifyPrune : 0u, &e2);
            if (n2 >= 3 && n2 < n - n / 5) { n = n2; e = e2; use_welded = true; }
        }
        if (n > prev - prev / 5 && k < kPruneFrom) {        // (made of many loose pieces - road paint, kerbs, slats: let the ones under the error go)
            float e3 = 0.0f;
            const size_t n3 = meshopt_simplify(out_w.data(), src_w.data(), src_w.size(), &verts[0].position.x, vertex_count, sizeof(Vertex),
                                               target, lim, meshopt_SimplifyPrune, &e3);
            if (n3 >= 3 && n3 < n) { n = n3; e = e3; use_welded = true; }
        }
        if ((n >= 3 && n <= prev - prev / 5) || lk >= kMeshLods - 1 || lk >= k + 4) break;
        }
        // (not worth a level of its own unless it is a fifth fewer than the one before; nothing
        //  further will go either)
        if (n < 3 || n > prev - prev / 5) break;
        std::vector<uint32_t>& got = use_welded ? out_w : out;
        got.resize(n);
        meshopt_optimizeVertexCache(got.data(), got.data(), n, vertex_count);
        err_sum += e;
        const int at = L.levels++;
        L.first[at] = uint32_t(L.indices.size());
        L.count[at] = uint32_t(n);
        L.error[at] = err_sum * scale;
        L.indices.insert(L.indices.end(), got.begin(), got.end());
        // The next step starts from this level (both chains: the welded one from its own last
        // result if it made this one, else from this level's indices welded).
        src.assign(got.begin(), got.end());
        src_w.resize(n);
        for (size_t i = 0; i < n; ++i) src_w[i] = rep[got[i]];
        got.resize(index_count);
        prev = n;
        if (n <= 3 * kFloorTris) break;
    }
    return L;
}

namespace {
// (prepare_mesh_lods: results waiting for the build_mesh_lods_cached that asked for them)
struct Stashed { const Vertex* v; size_t nv; const uint32_t* i; size_t ni; MeshLods lods; };
std::mutex g_stash_mutex;
std::vector<Stashed> g_stash;
constexpr size_t kStashMax = 8;
std::atomic<int> g_lods_made{0};     // (levels MADE, not read from the cache: prepare_mesh_lods_many asks)
size_t g_stash_many = 0;            // (prepare_mesh_lods_many: its results are kept beside the eight)
MeshLods lods_from_cache_or_made(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count);
}  // namespace

void prepare_mesh_lods(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count) {
    MeshLods L = lods_from_cache_or_made(verts, vertex_count, indices, index_count);
    std::lock_guard<std::mutex> lk(g_stash_mutex);
    for (auto it = g_stash.begin(); it != g_stash.end();)
        it = (it->v == verts && it->i == indices) ? g_stash.erase(it) : it + 1;
    if (g_stash.size() >= kStashMax + g_stash_many) g_stash.erase(g_stash.begin());
    g_stash.push_back({ verts, vertex_count, indices, index_count, std::move(L) });
}

void stash_mesh_lods(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count, MeshLods lods) {
    std::lock_guard<std::mutex> lk(g_stash_mutex);
    for (auto it = g_stash.begin(); it != g_stash.end();)
        it = (it->v == verts && it->i == indices) ? g_stash.erase(it) : it + 1;
    if (g_stash.size() >= kStashMax + g_stash_many) g_stash.erase(g_stash.begin());
    g_stash.push_back({ verts, vertex_count, indices, index_count, std::move(lods) });
}

void prepare_mesh_lods_many(const std::vector<MeshLodAsk>& asks_in) {
    if (asks_in.empty()) return;
    std::vector<MeshLodAsk> asks = asks_in;
    {   // (a handful of small meshes: starting threads costs more than it saves - the calls that follow do the work themselves)
        size_t total = 0;
        for (const MeshLodAsk& a : asks) total += a.index_count;
        if (asks.size() < 3 || total < 3 * 40000) return;
    }
    { std::lock_guard<std::mutex> lk(g_stash_mutex); g_stash_many += asks.size(); }
    // The first one on this thread says which start this is: its levels had to be MADE (a first-ever start, or a
    // new model) - then every core; they were read - then six threads (at start-up the tree impostor bake has the
    // other cores, and more threads here made a warm start slower: measured).
    // (the largest first: a small one has no levels and says nothing)
    std::swap(asks[0], *std::max_element(asks.begin(), asks.end(), [](const MeshLodAsk& a, const MeshLodAsk& b) { return a.index_count < b.index_count; }));
    const int made0 = g_lods_made.load();
    prepare_mesh_lods(asks[0].verts, asks[0].vertex_count, asks[0].indices, asks[0].index_count);
    const bool cold = g_lods_made.load() != made0;
    std::atomic<size_t> next{1};
    auto work = [&]() {
        for (size_t k = next.fetch_add(1); k < asks.size(); k = next.fetch_add(1))
            prepare_mesh_lods(asks[k].verts, asks[k].vertex_count, asks[k].indices, asks[k].index_count);
    };
    const unsigned nt = (std::min)({ unsigned(asks.size()), cold ? 64u : 6u, (std::max)(1u, std::thread::hardware_concurrency()) });
    std::vector<std::thread> th;
    for (unsigned t = 1; t < nt; ++t) th.emplace_back(work);
    work();
    for (auto& t : th) t.join();
}

void drop_prepared_mesh_lods() {
    std::lock_guard<std::mutex> lk(g_stash_mutex);
    g_stash_many = 0;
    while (g_stash.size() > kStashMax) g_stash.erase(g_stash.begin());
}

MeshLods build_mesh_lods_cached(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count) {
    {
        std::lock_guard<std::mutex> lk(g_stash_mutex);
        for (auto it = g_stash.begin(); it != g_stash.end(); ++it)
            if (it->v == verts && it->nv == vertex_count && it->i == indices && it->ni == index_count) {
                MeshLods L = std::move(it->lods);
                g_stash.erase(it);
                return L;
            }
    }
    return lods_from_cache_or_made(verts, vertex_count, indices, index_count);
}

namespace {
MeshLods lods_from_cache_or_made(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count) {
    MeshLods L;
    if (!verts || !indices || index_count < 3 * kMinTris || vertex_count < 16) return L;
    uint64_t h = 1469598103934665603ull;
    h = fnv1a(verts, vertex_count * sizeof(Vertex), h);
    h = fnv1a(indices, index_count * sizeof(uint32_t), h);
    char name[512];
    std::snprintf(name, sizeof(name), "%s/lod_%016llx.bin", cache_root().c_str(), static_cast<unsigned long long>(h));
    struct Header { uint32_t version, levels, n_indices; uint32_t first[kMeshLods], count[kMeshLods]; float error[kMeshLods]; };
    if (FILE* fp = std::fopen(name, "rb")) {
        Header hd{};
        bool ok = std::fread(&hd, sizeof(hd), 1, fp) == 1 && hd.version == kCacheVersion && hd.levels <= uint32_t(kMeshLods) && hd.n_indices < (1u << 28);
        if (ok) {
            L.indices.resize(hd.n_indices);
            ok = hd.n_indices == 0 || std::fread(L.indices.data(), sizeof(uint32_t), hd.n_indices, fp) == hd.n_indices;
        }
        std::fclose(fp);
        if (ok) {
            L.levels = int(hd.levels);
            for (int k = 0; k < kMeshLods; ++k) { L.first[k] = hd.first[k]; L.count[k] = hd.count[k]; L.error[k] = hd.error[k]; }
            // (an index out of the mesh would be a broken file: then made again)
            for (uint32_t i : L.indices) if (i >= vertex_count) { ok = false; break; }
            if (ok) return L;
        }
        L = MeshLods{};
    }
    g_lods_made.fetch_add(1);
    L = build_mesh_lods(verts, vertex_count, indices, index_count);
    if (FILE* fp = std::fopen(name, "wb")) {
        Header hd{};
        hd.version = kCacheVersion; hd.levels = uint32_t(L.levels); hd.n_indices = uint32_t(L.indices.size());
        for (int k = 0; k < kMeshLods; ++k) { hd.first[k] = L.first[k]; hd.count[k] = L.count[k]; hd.error[k] = L.error[k]; }
        std::fwrite(&hd, sizeof(hd), 1, fp);
        if (!L.indices.empty()) std::fwrite(L.indices.data(), sizeof(uint32_t), L.indices.size(), fp);
        std::fclose(fp);
    }
    return L;
}
}  // namespace

int pick_mesh_lod(const float* err, const uint32_t* count, int levels, uint32_t whole, float diag, float dist,
                  float px_m, float half_h, float lod_px, float quality) {
    if (levels <= 0) return -1;
    const float d = (std::max)(dist, 0.5f);
    const float px = px_m / d;                                   // pixels a metre covers there
    // (1) the reference game's rule: the index i of the first s >= max(0.01, C / 2^(i+1)), as a budget
    const float s = 0.5f * diag * px / (std::max)(half_h, 1.0f);
    float C = quality;
    if (diag <= 2.0f) C *= (std::min)(1.0f, float(whole) / (std::max)(diag * diag, 1e-4f) * 2e-5f);
    int i = 0;
    for (; i <= kMeshLods; ++i) if (s >= (std::max)(0.01f, C / float(1u << (i + 1)))) break;
    const double budget = double(whole) / double(1u << (std::min)(i, kMeshLods));
    int lod = -1;
    for (int k = 0; k < levels; ++k) {
        if (double(lod < 0 ? whole : count[lod]) <= budget) break;    // (within the budget: no coarser)
        if (err[k] * px > kMaxErrPx * lod_px) break;                   // (its error shows: nor any further - the errors grow)
        lod = k;
    }
    // (2) always the coarsest whose error is under lod_px
    for (int k = levels - 1; k > lod; --k) if (err[k] * px < lod_px) { lod = k; break; }
    return lod;
}

}  // namespace vibe
