// A NAVMESH TILE FROM THE WALKABLE WORLD: nav_build.h says what and why.
#include "nav/nav_build.h"

#include <Recast.h>
#include <DetourAlloc.h>
#include <DetourCommon.h>
#include <DetourTileCache.h>
#include <DetourTileCacheBuilder.h>

#include "fastlz.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace vibe::nav {

namespace {

struct FastLZ : public dtTileCacheCompressor {
    int maxCompressedSize(const int bufferSize) override { return int(float(bufferSize) * 1.05f) + 66; }
    dtStatus compress(const unsigned char* buffer, const int bufferSize, unsigned char* compressed, const int, int* compressedSize) override {
        *compressedSize = fastlz_compress(buffer, bufferSize, compressed);
        return DT_SUCCESS;
    }
    dtStatus decompress(const unsigned char* compressed, const int compressedSize, unsigned char* buffer, const int maxBufferSize, int* bufferSize) override {
        *bufferSize = fastlz_decompress(compressed, compressedSize, buffer, maxBufferSize);
        return *bufferSize < 0 ? DT_FAILURE : DT_SUCCESS;
    }
};

// The walker in voxels.
constexpr int kWalkH = int(kAgentHeight / kCh + 0.999f);       // 12
constexpr int kClimb = int(kAgentClimb / kCh + 1e-3f);          // 3
constexpr int kRadius = int(kAgentRadius / kCs + 0.999f);       // 2
constexpr int kBorder = kRadius + 3;

// Owns what Recast allocates for one tile.
struct Work {
    rcHeightfield* solid = nullptr;
    rcCompactHeightfield* chf = nullptr;
    rcHeightfieldLayerSet* lset = nullptr;
    ~Work() { rcFreeHeightField(solid); rcFreeCompactHeightfield(chf); rcFreeHeightfieldLayerSet(lset); }
};

// A box's top is a floor when one can stand on it: not a wall's or a shelf's top (thin, or tall and narrow).
bool box_top_walkable(const Box& b) {
    const float dx = b.hi.x - b.lo.x, dz = b.hi.z - b.lo.z, dy = b.hi.y - b.lo.y;
    if (std::min(dx, dz) < 0.7f) return false;
    return dy <= 1.0f || std::min(dx, dz) >= 2.5f;
}

// ---------------------------------------------------------------- COVER
// From the voxels: every walkable cell of the eroded surface at an edge (its neighbour that way is not walkable) looks
// outward up to 1.2 m for something solid that rises from its floor. How high that is says what kind of cover it is:
//   kCoverLow0 .. kCoverLow1  low cover (a low wall, a planter, a counter): a point anywhere along it;
//   higher                    high cover (a wall, a pillar): a point only at its CORNER - where, a few cells along the
//                             edge, the wall ends or drops to low, so that one can step out to fire.
// Lower than kCoverLow0, or nothing (a drop, the tile's input edge): no cover. Points are kept kCoverSpacing apart.
float probe_obstacle(const rcHeightfield& hf, int x, int z, int dx, int dz, int floor_y, int reach) {
    for (int k = 1; k <= reach; ++k) {
        const int cx = x + dx * k, cz = z + dz * k;
        if (cx < 0 || cz < 0 || cx >= hf.width || cz >= hf.height) return 0.0f;
        int top = -1;
        for (const rcSpan* s = hf.spans[cx + cz * hf.width]; s; s = s->next) {
            if (int(s->smax) <= floor_y + kClimb) continue;                     // (the floor itself, a kerb)
            if (int(s->smin) > floor_y + int(1.0f / kCh)) break;                // (begins over a metre up: a roof, a sign)
            top = int(s->smax);
            // (stacked spans with small gaps are one thing: a fence over a low wall)
            for (const rcSpan* t = s->next; t && int(t->smin) - top < int(0.35f / kCh); t = t->next) top = int(t->smax);
            break;
        }
        if (top >= 0) return float(top - floor_y) * kCh;
    }
    return 0.0f;
}

void find_cover(const rcHeightfield& hf, const rcCompactHeightfield& chf, std::vector<npc::CoverPoint>& out) {
    const int reach = kRadius + 4;
    std::unordered_set<int64_t> taken;
    auto keep = [&](float wx, float wz, int dir) {
        const int64_t k = (int64_t(std::floor(wx / kCoverSpacing)) << 34) ^ (int64_t(std::floor(wz / kCoverSpacing)) << 4) ^ int64_t(dir);
        return taken.insert(k).second;
    };
    // the walkable span of cell (x, z) nearest the height y (voxels), or -1
    auto span_near = [&](int x, int z, int y) {
        if (x < 0 || z < 0 || x >= chf.width || z >= chf.height) return -1;
        const rcCompactCell& c = chf.cells[x + z * chf.width];
        int best = -1, bd = kClimb + 1;
        for (int i = int(c.index), e = int(c.index + c.count); i < e; ++i) {
            if (chf.areas[i] == RC_NULL_AREA) continue;
            const int d = std::abs(int(chf.spans[i].y) - y);
            if (d < bd) { bd = d; best = i; }
        }
        return best;
    };
    for (int z = kBorder; z < chf.height - kBorder; ++z)
        for (int x = kBorder; x < chf.width - kBorder; ++x) {
            const rcCompactCell& c = chf.cells[x + z * chf.width];
            for (int i = int(c.index), e = int(c.index + c.count); i < e; ++i) {
                if (chf.areas[i] == RC_NULL_AREA) continue;
                const rcCompactSpan& s = chf.spans[i];
                for (int dir = 0; dir < 4; ++dir) {
                    const int con = rcGetCon(s, dir);
                    if (con != RC_NOT_CONNECTED) {
                        const int nx = x + rcGetDirOffsetX(dir), nz = z + rcGetDirOffsetY(dir);
                        const int ni = int(chf.cells[nx + nz * chf.width].index) + con;
                        if (chf.areas[ni] != RC_NULL_AREA) continue;           // (open that way)
                    }
                    const int dx = rcGetDirOffsetX(dir), dz = rcGetDirOffsetY(dir);
                    const float h = probe_obstacle(hf, x, z, dx, dz, int(s.y), reach);
                    if (h < kCoverLow0) continue;
                    const bool low = h <= kCoverLow1;
                    if (!low) {
                        // a corner: along the edge (either side) within 0.8 m the high wall ends
                        bool corner = false;
                        for (int side = -1; side <= 1 && !corner; side += 2) {
                            const int px = -dz * side, pz = dx * side;
                            for (int m = 1; m <= 4 && !corner; ++m) {
                                const int ax = x + px * m, az = z + pz * m;
                                if (span_near(ax, az, int(s.y)) < 0) break;     // (the walkable edge ends first)
                                const float h2 = probe_obstacle(hf, ax, az, dx, dz, int(s.y), reach);
                                corner = h2 <= kCoverLow1;
                            }
                        }
                        if (!corner) continue;
                    }
                    const float wx = chf.bmin[0] + (float(x) + 0.5f) * chf.cs, wz = chf.bmin[2] + (float(z) + 0.5f) * chf.cs;
                    if (!keep(wx, wz, dir * 2 + (low ? 1 : 0))) continue;
                    npc::CoverPoint p;
                    p.pos = glm::vec3(wx, chf.bmin[1] + float(s.y) * chf.ch, wz);
                    p.normal = glm::vec3(float(dx), 0.0f, float(dz));
                    p.low = low;
                    out.push_back(p);
                }
            }
        }
}

}  // namespace

::dtTileCacheCompressor* compressor() { static FastLZ c; return &c; }

glm::vec4 tile_rect(int tx, int tz) { return glm::vec4(float(tx) * kTile, float(tz) * kTile, float(tx + 1) * kTile, float(tz + 1) * kTile); }
glm::vec4 tile_input_rect(int tx, int tz) {
    const float b = float(kBorder) * kCs + 0.5f;
    return tile_rect(tx, tz) + glm::vec4(-b, -b, b, b);
}

bool build_tile(const TileInput& in, TileLayers& out, std::string* why) {
    const auto t0 = std::chrono::steady_clock::now();
    out = TileLayers{};
    out.tx = in.tx; out.tz = in.tz;
    rcContext ctx(false);

    // ---- the tile's box (with its border) and the height range of what is in it
    const glm::vec4 r = tile_rect(in.tx, in.tz);
    float bmin[3] = { r.x - float(kBorder) * kCs, 1e30f, r.y - float(kBorder) * kCs };
    float bmax[3] = { r.z + float(kBorder) * kCs, -1e30f, r.w + float(kBorder) * kCs };
    auto inside_xz = [&](float x0, float z0, float x1, float z1) { return x1 >= bmin[0] && x0 <= bmax[0] && z1 >= bmin[2] && z0 <= bmax[2]; };

    // ---- triangles: the ground's cells inside the box, then the given triangles
    std::vector<float> verts;
    std::vector<int> tris;
    std::vector<unsigned char> areas;
    const float walk_cos = std::cos(kAgentSlope * 3.14159265f / 180.0f);
    auto add_tri = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, uint8_t area) {
        const glm::vec3 n = glm::cross(b - a, c - a);
        const float l = glm::length(n);
        const unsigned char ar = (l > 1e-9f && n.y / l >= walk_cos) ? area : RC_NULL_AREA;
        const int base = int(verts.size() / 3);
        for (const glm::vec3& p : { a, b, c }) { verts.push_back(p.x); verts.push_back(p.y); verts.push_back(p.z); bmin[1] = std::min(bmin[1], p.y); bmax[1] = std::max(bmax[1], p.y); }
        tris.push_back(base); tris.push_back(base + 1); tris.push_back(base + 2);
        areas.push_back(ar);
    };
    const Ground& g = in.ground;
    if (!g.empty()) {
        const int i0 = std::max(0, int(std::floor((bmin[0] - g.x0) / g.step))), i1 = std::min(g.nx - 2, int(std::ceil((bmax[0] - g.x0) / g.step)));
        const int j0 = std::max(0, int(std::floor((bmin[2] - g.z0) / g.step))), j1 = std::min(g.nz - 2, int(std::ceil((bmax[2] - g.z0) / g.step)));
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
                const uint8_t area = g.area.empty() ? uint8_t(kAreaGround) : g.area[size_t(j) * size_t(g.nx - 1) + size_t(i)];
                auto P = [&](int a, int b) { return glm::vec3(g.x0 + float(a) * g.step, g.h[size_t(b) * size_t(g.nx) + size_t(a)], g.z0 + float(b) * g.step); };
                add_tri(P(i, j), P(i, j + 1), P(i + 1, j), area);
                add_tri(P(i + 1, j), P(i, j + 1), P(i + 1, j + 1), area);
            }
    }
    for (size_t t = 0; t + 2 < in.tris.idx.size(); t += 3) {
        const glm::vec3 a = in.tris.v[size_t(in.tris.idx[t])], b = in.tris.v[size_t(in.tris.idx[t + 1])], c = in.tris.v[size_t(in.tris.idx[t + 2])];
        if (!inside_xz(std::min({ a.x, b.x, c.x }), std::min({ a.z, b.z, c.z }), std::max({ a.x, b.x, c.x }), std::max({ a.z, b.z, c.z }))) continue;
        add_tri(a, b, c, t / 3 < in.tris.area.size() ? in.tris.area[t / 3] : uint8_t(kAreaGround));
    }
    std::vector<const Box*> boxes;
    for (const Box& b : in.boxes)
        if (inside_xz(b.lo.x, b.lo.z, b.hi.x, b.hi.z) && b.hi.y > b.lo.y) { boxes.push_back(&b); bmin[1] = std::min(bmin[1], b.lo.y); bmax[1] = std::max(bmax[1], b.hi.y); }
    out.tris = int(areas.size()) + int(boxes.size()) * 12;
    if (bmin[1] > bmax[1]) { out.build_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count(); return true; }      // (nothing there)
    bmin[1] -= 1.0f; bmax[1] += kAgentHeight + 1.0f;
    // (a span's height is 13 bits of kCh: 1228 m. A tile that reaches further - a cliff by the sea and a mast on top -
    //  keeps the lowest 1200 m of it)
    bmax[1] = std::min(bmax[1], bmin[1] + 1200.0f);

    const int w = kTileCells + 2 * kBorder;
    Work wk;
    wk.solid = rcAllocHeightfield();
    if (!wk.solid || !rcCreateHeightfield(&ctx, *wk.solid, w, w, bmin, bmax, kCs, kCh)) { if (why) *why = "no memory for the voxels"; return false; }
    if (!tris.empty() && !rcRasterizeTriangles(&ctx, verts.data(), int(verts.size() / 3), tris.data(), areas.data(), int(areas.size()), *wk.solid, kClimb)) { if (why) *why = "rasterising failed"; return false; }
    // the boxes as solid columns (their sides walls, their tops floors where box_top_walkable)
    for (const Box* b : boxes) {
        const int x0 = std::max(0, int(std::floor((b->lo.x - bmin[0]) / kCs))), x1 = std::min(w - 1, int(std::ceil((b->hi.x - bmin[0]) / kCs)) - 1);
        const int z0 = std::max(0, int(std::floor((b->lo.z - bmin[2]) / kCs))), z1 = std::min(w - 1, int(std::ceil((b->hi.z - bmin[2]) / kCs)) - 1);
        const int y0 = std::clamp(int(std::floor((b->lo.y - bmin[1]) / kCh)), 0, RC_SPAN_MAX_HEIGHT - 1);
        const int y1 = std::clamp(int(std::ceil((b->hi.y - bmin[1]) / kCh)), y0 + 1, RC_SPAN_MAX_HEIGHT);
        const unsigned char ar = box_top_walkable(*b) ? b->area : RC_NULL_AREA;
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x)
                if (!rcAddSpan(&ctx, *wk.solid, x, z, (unsigned short)y0, (unsigned short)y1, ar, kClimb)) { if (why) *why = "no memory for a box"; return false; }
    }
    rcFilterLowHangingWalkableObstacles(&ctx, kClimb, *wk.solid);
    rcFilterLedgeSpans(&ctx, kWalkH, kClimb, *wk.solid);
    rcFilterWalkableLowHeightSpans(&ctx, kWalkH, *wk.solid);

    wk.chf = rcAllocCompactHeightfield();
    if (!wk.chf || !rcBuildCompactHeightfield(&ctx, kWalkH, kClimb, *wk.solid, *wk.chf)) { if (why) *why = "compacting failed"; return false; }
    if (!rcErodeWalkableArea(&ctx, kRadius, *wk.chf)) { if (why) *why = "eroding failed"; return false; }

    find_cover(*wk.solid, *wk.chf, out.cover);
    // (no cover behind a see-through collider - a fence's mesh: what one hides behind there is seen and, for sight, not there.
    //  The point's obstacle lies along its normal within 1.2 m.)
    out.cover.erase(std::remove_if(out.cover.begin(), out.cover.end(), [&](const npc::CoverPoint& c) {
        for (const Box& b : in.boxes) {
            if (!b.see) continue;
            for (float d = 0.2f; d <= 1.25f; d += 0.15f) {
                const glm::vec3 q = c.pos + c.normal * d + glm::vec3(0.0f, 0.5f, 0.0f);
                if (q.x >= b.lo.x - 0.05f && q.x <= b.hi.x + 0.05f && q.z >= b.lo.z - 0.05f && q.z <= b.hi.z + 0.05f && q.y >= b.lo.y && q.y <= b.hi.y) return true;
            }
        }
        return false; }), out.cover.end());

    wk.lset = rcAllocHeightfieldLayerSet();
    if (!wk.lset || !rcBuildHeightfieldLayers(&ctx, *wk.chf, kBorder, kWalkH, *wk.lset)) { if (why) *why = "layers failed"; return false; }
    for (int i = 0; i < std::min(wk.lset->nlayers, 32); ++i) {
        const rcHeightfieldLayer& L = wk.lset->layers[i];
        dtTileCacheLayerHeader h;
        h.magic = DT_TILECACHE_MAGIC; h.version = DT_TILECACHE_VERSION;
        h.tx = in.tx; h.ty = in.tz; h.tlayer = i;
        dtVcopy(h.bmin, L.bmin); dtVcopy(h.bmax, L.bmax);
        h.width = (unsigned char)L.width; h.height = (unsigned char)L.height;
        h.minx = (unsigned char)L.minx; h.maxx = (unsigned char)L.maxx; h.miny = (unsigned char)L.miny; h.maxy = (unsigned char)L.maxy;
        h.hmin = (unsigned short)L.hmin; h.hmax = (unsigned short)L.hmax;
        unsigned char* data = nullptr; int size = 0;
        if (dtStatusFailed(dtBuildTileCacheLayer(compressor(), &h, L.heights, L.areas, L.cons, &data, &size))) { if (why) *why = "a layer could not be packed"; return false; }
        out.layers.emplace_back(data, data + size);
        dtFree(data);
    }
    out.build_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

}  // namespace vibe::nav
