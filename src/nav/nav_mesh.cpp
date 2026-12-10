// ONE NAVMESH: nav_mesh.h says what and why.
#include "nav/nav_mesh.h"

#include <DetourAlloc.h>
#include <DetourCommon.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <DetourTileCache.h>
#include <DetourTileCacheBuilder.h>

#include <algorithm>
#include <chrono>
#include <cstring>

namespace vibe::nav {

namespace {
// Polygon flags from the areas (the TileCache gives every polygon its layer's area).
struct MeshProcess : public dtTileCacheMeshProcess {
    void process(dtNavMeshCreateParams* params, unsigned char* areas, unsigned short* flags) override {
        for (int i = 0; i < params->polyCount; ++i) {
            if (areas[i] == DT_TILECACHE_WALKABLE_AREA) areas[i] = kAreaGround;
            switch (areas[i]) {
            case kAreaRoad: flags[i] = kFlagWalk | kFlagRoad; break;
            case kAreaDoor: flags[i] = kFlagWalk | kFlagDoor; break;
            case kAreaNull: flags[i] = 0; break;
            default: flags[i] = kFlagWalk; break;
            }
        }
    }
};
}  // namespace

struct NavMesh::Impl {
    dtTileCacheAlloc alloc;            // (the default: dtAlloc / dtFree)
    MeshProcess proc;
};

NavMesh::NavMesh() : impl_(std::make_unique<Impl>()) {}
NavMesh::~NavMesh() {
    dtFreeNavMeshQuery(query_);
    dtFreeTileCache(cache_);
    dtFreeNavMesh(mesh_);
}

bool NavMesh::init(int max_layers, int max_obstacles) {
    mesh_ = dtAllocNavMesh();
    cache_ = dtAllocTileCache();
    query_ = dtAllocNavMeshQuery();
    if (!mesh_ || !cache_ || !query_) return false;
    dtNavMeshParams mp{};
    mp.orig[0] = mp.orig[1] = mp.orig[2] = 0.0f;
    mp.tileWidth = mp.tileHeight = kTile;
    mp.maxTiles = max_layers;
    mp.maxPolys = 2048;                // (11 bits of a poly ref: 11 for tiles, 10 for the salt)
    if (dtStatusFailed(mesh_->init(&mp))) return false;
    dtTileCacheParams tp{};
    tp.orig[0] = tp.orig[1] = tp.orig[2] = 0.0f;
    tp.cs = kCs; tp.ch = kCh;
    tp.width = tp.height = kTileCells;
    tp.walkableHeight = kAgentHeight; tp.walkableRadius = kAgentRadius; tp.walkableClimb = kAgentClimb;
    tp.maxSimplificationError = 1.3f;
    tp.maxTiles = max_layers;
    tp.maxObstacles = max_obstacles;
    if (dtStatusFailed(cache_->init(&tp, &impl_->alloc, compressor(), &impl_->proc))) return false;
    if (dtStatusFailed(query_->init(mesh_, 4096))) return false;
    filter_ = std::make_unique<dtQueryFilter>();
    filter_->setIncludeFlags(kFlagWalk);
    filter_->setExcludeFlags(0);
    for (int a = 0; a < 5; ++a) filter_->setAreaCost(a, kAreaCost[a]);
    return true;
}

dtNavMeshQuery* NavMesh::new_query() const {
    dtNavMeshQuery* q = dtAllocNavMeshQuery();
    if (q && dtStatusFailed(q->init(mesh_, 2048))) { dtFreeNavMeshQuery(q); return nullptr; }
    return q;
}
void NavMesh::free_query(dtNavMeshQuery* q) { dtFreeNavMeshQuery(q); }

const std::vector<npc::CoverPoint>* NavMesh::cover(int tx, int tz) const {
    const auto it = tiles_.find(tile_key(tx, tz));
    return it == tiles_.end() ? nullptr : &it->second.cover;
}

void NavMesh::remove_tile(int tx, int tz) {
    if (!cache_) return;
    dtCompressedTileRef refs[32];
    const int n = cache_->getTilesAt(tx, tz, refs, 32);
    for (int i = 0; i < n; ++i) cache_->removeTile(refs[i], nullptr, nullptr);
    const dtMeshTile* mt[32];
    const int m = static_cast<const dtNavMesh*>(mesh_)->getTilesAt(tx, tz, mt, 32);
    std::vector<dtTileRef> drop;
    for (int i = 0; i < m; ++i) drop.push_back(mesh_->getTileRef(mt[i]));
    for (dtTileRef r : drop) mesh_->removeTile(r, nullptr, nullptr);
    tiles_.erase(tile_key(tx, tz));
}

bool NavMesh::add_tile(const TileLayers& t) {
    if (!cache_) return false;
    remove_tile(t.tx, t.tz);
    TileInfo info;
    info.cover = t.cover;
    for (const std::vector<uint8_t>& L : t.layers) {
        unsigned char* data = static_cast<unsigned char*>(dtAlloc(L.size(), DT_ALLOC_PERM));
        if (!data) return false;
        std::memcpy(data, L.data(), L.size());
        dtCompressedTileRef ref = 0;
        if (dtStatusFailed(cache_->addTile(data, int(L.size()), DT_COMPRESSEDTILE_FREE_DATA, &ref))) { dtFree(data); continue; }
        info.bytes += L.size();
    }
    cache_->buildNavMeshTilesAt(t.tx, t.tz, mesh_);
    const dtMeshTile* mt[32];
    const int m = static_cast<const dtNavMesh*>(mesh_)->getTilesAt(t.tx, t.tz, mt, 32);
    for (int i = 0; i < m; ++i) info.bytes += size_t(mt[i]->dataSize);
    tiles_[tile_key(t.tx, t.tz)] = std::move(info);
    return true;
}

uint32_t NavMesh::add_box(glm::vec3 centre, glm::vec3 half, float yaw) {
    dtObstacleRef r = 0;
    const float c[3] = { centre.x, centre.y, centre.z }, h[3] = { half.x, half.y, half.z };
    if (!cache_ || dtStatusFailed(cache_->addBoxObstacle(c, h, -yaw, &r))) return 0;      // (Detour's angle turns the other way: nav_mesh.h)
    return r;
}
uint32_t NavMesh::add_cylinder(glm::vec3 foot, float radius, float height) {
    dtObstacleRef r = 0;
    const float p[3] = { foot.x, foot.y, foot.z };
    if (!cache_ || dtStatusFailed(cache_->addObstacle(p, radius, height, &r))) return 0;
    return r;
}
bool NavMesh::remove_obstacle(uint32_t ref) { return cache_ && ref && dtStatusSucceed(cache_->removeObstacle(ref)); }
int NavMesh::obstacle_count() const {
    if (!cache_) return 0;
    int n = 0;
    for (int i = 0; i < cache_->getObstacleCount(); ++i) n += cache_->getObstacle(i)->state != DT_OBSTACLE_EMPTY;
    return n;
}

bool NavMesh::update(float budget_ms) {
    if (!cache_) return true;
    const auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        bool done = false;
        cache_->update(0.0f, mesh_, &done);
        if (done) return true;
        if (std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count() > budget_ms) return false;
    }
}

namespace {
constexpr int kMaxPolys = 1024;
}

PathStatus NavMesh::find_path(glm::vec3 a, glm::vec3 b, std::vector<glm::vec3>& out, int max_pts, dtNavMeshQuery* q) const {
    out.clear();
    if (!q) q = query_;
    if (!q || !mesh_) return PathStatus::Failed;
    const float ext[3] = { 2.0f, 2.5f, 2.0f };
    dtPolyRef s = 0, e = 0;
    float sp[3], ep[3];
    const float pa[3] = { a.x, a.y, a.z }, pb[3] = { b.x, b.y, b.z };
    q->findNearestPoly(pa, ext, filter_.get(), &s, sp);
    if (!s) return PathStatus::NoStart;
    q->findNearestPoly(pb, ext, filter_.get(), &e, ep);
    if (!e) {
        // (the end is off the mesh: as near to it as one can come - a wider look round it)
        const float far_ext[3] = { 8.0f, 4.0f, 8.0f };
        q->findNearestPoly(pb, far_ext, filter_.get(), &e, ep);
        if (!e) return PathStatus::NoEnd;
    }
    dtPolyRef polys[kMaxPolys];
    int n = 0;
    if (dtStatusFailed(q->findPath(s, e, sp, ep, filter_.get(), polys, &n, kMaxPolys)) || n <= 0) return PathStatus::Failed;
    PathStatus st = PathStatus::Ok;
    if (polys[n - 1] != e) {
        bool over = false;
        q->closestPointOnPoly(polys[n - 1], ep, ep, &over);
        st = PathStatus::Partial;
    }
    std::vector<float> pts(size_t(max_pts) * 3);
    int ns = 0;
    q->findStraightPath(sp, ep, polys, n, pts.data(), nullptr, nullptr, &ns, max_pts, 0);
    for (int i = 0; i < ns; ++i) out.emplace_back(pts[size_t(i) * 3], pts[size_t(i) * 3 + 1], pts[size_t(i) * 3 + 2]);
    return st;
}

bool NavMesh::raycast(glm::vec3 a, glm::vec3 b, dtNavMeshQuery* q) const {
    if (!q) q = query_;
    if (!q || !mesh_) return false;
    const float ext[3] = { 0.5f, 1.5f, 0.5f };
    const float pa[3] = { a.x, a.y, a.z }, pb[3] = { b.x, b.y, b.z };
    dtPolyRef s = 0; float sp[3];
    q->findNearestPoly(pa, ext, filter_.get(), &s, sp);
    if (!s) return false;
    float t = 0.0f, nrm[3];
    dtPolyRef path[64]; int np = 0;
    if (dtStatusFailed(q->raycast(s, sp, pb, filter_.get(), &t, nrm, path, &np, 64))) return false;
    if (t < 1.0f) return false;                       // (FLT_MAX: it reached b's x, z)
    // (and on the floor b is on - not a span a storey under it)
    if (np > 0) {
        float h = 0.0f;
        if (dtStatusSucceed(q->getPolyHeight(path[np - 1], pb, &h)) && std::abs(h - b.y) > 1.5f) return false;
    }
    return true;
}

bool NavMesh::nearest(glm::vec3 p, glm::vec3& out, float reach, dtNavMeshQuery* q) const {
    if (!q) q = query_;
    if (!q || !mesh_) return false;
    const float ext[3] = { reach, 2.0f, reach };
    const float pp[3] = { p.x, p.y, p.z };
    dtPolyRef r = 0; float np[3];
    q->findNearestPoly(pp, ext, filter_.get(), &r, np);
    if (!r) return false;
    out = glm::vec3(np[0], np[1], np[2]);
    return true;
}

void NavMesh::edges(glm::vec3 c, float radius, std::vector<glm::vec3>& border, std::vector<glm::vec3>& inner, int max_lines) const {
    if (!mesh_) return;
    const dtNavMesh* m = mesh_;
    const float r2 = radius * radius;
    for (int ti = 0; ti < m->getMaxTiles(); ++ti) {
        const dtMeshTile* t = m->getTile(ti);
        if (!t || !t->header) continue;
        const float* b0 = t->header->bmin; const float* b1 = t->header->bmax;
        const float dx = std::max({ b0[0] - c.x, c.x - b1[0], 0.0f }), dz = std::max({ b0[2] - c.z, c.z - b1[2], 0.0f });
        if (dx * dx + dz * dz > r2) continue;
        for (int pi = 0; pi < t->header->polyCount; ++pi) {
            const dtPoly& p = t->polys[pi];
            if (p.getType() == DT_POLYTYPE_OFFMESH_CONNECTION) continue;
            for (int j = 0; j < p.vertCount; ++j) {
                const float* va = &t->verts[p.verts[j] * 3];
                const float* vb = &t->verts[p.verts[(j + 1) % p.vertCount] * 3];
                const glm::vec3 A(va[0], va[1], va[2]), B(vb[0], vb[1], vb[2]);
                const glm::vec2 mid(0.5f * (A.x + B.x) - c.x, 0.5f * (A.z + B.z) - c.z);
                if (glm::dot(mid, mid) > r2) continue;
                const bool edge = p.neis[j] == 0;
                // (an inner edge is drawn once: from the polygon whose ref is lower ... both draw it - cheap enough)
                std::vector<glm::vec3>& o = edge ? border : inner;
                if (int((border.size() + inner.size()) / 2) >= max_lines) return;
                o.push_back(A); o.push_back(B);
            }
        }
    }
}

size_t NavMesh::memory_bytes() const {
    size_t n = 0;
    for (const auto& kv : tiles_) n += kv.second.bytes + kv.second.cover.size() * sizeof(npc::CoverPoint);
    return n;
}

}  // namespace vibe::nav
