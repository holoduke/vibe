// mesh_lod.cpp - see mesh_lod.h.
#include "engine/mesh_lod.h"

#include <meshoptimizer.h>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace vibe {

namespace {
uint64_t fnv1a(const void* data, size_t n, uint64_t h) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
constexpr uint32_t kCacheVersion = 2;      // bump when the levels are made another way
// Each level: this share of the mesh's triangles at most, and no further from it than this
// share of its size (the simplifier stops at whichever comes first).
constexpr float kShare[kMeshLods] = { 0.40f, 0.12f, 0.035f };
constexpr float kMaxErr[kMeshLods] = { 0.004f, 0.015f, 0.05f };
}  // namespace

MeshLods build_mesh_lods_cached(const Vertex* verts, size_t vertex_count, const uint32_t* indices, size_t index_count) {
    MeshLods L;
    if (!verts || !indices || index_count < 3 * 300 || vertex_count < 16) return L;
    uint64_t h = 1469598103934665603ull;
    h = fnv1a(verts, vertex_count * sizeof(Vertex), h);
    h = fnv1a(indices, index_count * sizeof(uint32_t), h);
    char name[64];
    std::snprintf(name, sizeof(name), "cache/lod_%016llx.bin", static_cast<unsigned long long>(h));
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

    const float scale = meshopt_simplifyScale(&verts[0].position.x, vertex_count, sizeof(Vertex));
    // (what is kept in place beside the shape: the normal - a level must not shade otherwise -
    //  and the texture coordinates)
    const float w[5] = { 0.6f, 0.6f, 0.6f, 0.35f, 0.35f };
    // Most of the models are flat-shaded: every face has vertices of its own, so every edge is a
    // seam of normals and the careful simplifier can collapse next to nothing. For those the same
    // collapses are done on the mesh WELDED by position (each vertex stands for all that lie where
    // it does: a face then borrows a neighbour's normal), and for the far levels by clustering. A
    // level made that way shades a little otherwise, so it is given an error no smaller than a
    // share of the part's size: it is drawn only once the part is small on the screen.
    std::vector<uint32_t> welded(index_count);
    meshopt_generateShadowIndexBuffer(welded.data(), indices, index_count, &verts[0].position.x, vertex_count, sizeof(glm::vec3), sizeof(Vertex));
    static constexpr float kWeldedFloor[kMeshLods] = { 0.006f, 0.014f, 0.035f };
    std::vector<uint32_t> out(index_count);
    size_t prev = index_count;
    for (int k = 0; k < kMeshLods; ++k) {
        const size_t target = std::max<size_t>(36, size_t(float(index_count) * kShare[k]) / 3 * 3);
        if (target >= prev) break;
        float err = 0.0f, floor_err = 0.0f;
        size_t n = meshopt_simplifyWithAttributes(out.data(), indices, index_count, &verts[0].position.x, vertex_count, sizeof(Vertex),
                                                  &verts[0].normal.x, sizeof(Vertex), w, 5, nullptr, target, kMaxErr[k], 0, &err);
        if (n > target + target / 2) {             // (seams everywhere: welded)
            float e2 = 0.0f;
            const size_t n2 = meshopt_simplify(out.data(), welded.data(), index_count, &verts[0].position.x, vertex_count, sizeof(Vertex), target, kMaxErr[k] * 2.0f, 0, &e2);
            if (n2 >= 3 && n2 < n) { n = n2; err = e2; floor_err = kWeldedFloor[k]; }
        }
        if (k >= 1 && n > target * 2) {            // (loose plates and bars that share no edge: by clustering)
            float e3 = 0.0f;
            const size_t n3 = meshopt_simplifySloppy(out.data(), welded.data(), index_count, &verts[0].position.x, vertex_count, sizeof(Vertex), target, kMaxErr[k] * 3.0f, &e3);
            if (n3 >= 3 && n3 < n) { n = n3; err = e3; floor_err = kWeldedFloor[k] * 1.5f; }
        }
        // (not worth a level of its own unless it is a quarter fewer than the one before)
        if (n < 3 || n > prev - prev / 4) continue;
        out.resize(n);
        meshopt_optimizeVertexCache(out.data(), out.data(), n, vertex_count);
        const int at = L.levels++;
        L.first[at] = uint32_t(L.indices.size());
        L.count[at] = uint32_t(n);
        L.error[at] = (std::max)(err, floor_err) * scale;
        L.indices.insert(L.indices.end(), out.begin(), out.end());
        out.resize(index_count);
        prev = n;
    }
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

}  // namespace vibe
