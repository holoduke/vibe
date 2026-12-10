// A PLACE PACKAGE'S BAKED NAVMESH: nav_file.h says what and why.
#include "nav/nav_file.h"

#include <DetourTileCacheBuilder.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <thread>

namespace vibe::nav {

namespace {
uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
struct Out {
    std::vector<uint8_t> b;
    template <class T> void put(const T& v) { const auto* p = reinterpret_cast<const uint8_t*>(&v); b.insert(b.end(), p, p + sizeof(T)); }
};
struct In {
    const uint8_t* p; size_t n, at = 0;
    template <class T> bool get(T& v) { if (at + sizeof(T) > n) return false; std::memcpy(&v, p + at, sizeof(T)); at += sizeof(T); return true; }
};
}  // namespace

bool write_baked(const std::string& path, const Baked& bk, std::string* why) {
    Out body;
    for (const TileLayers& t : bk.tiles) {
        body.put(int32_t(t.tx)); body.put(int32_t(t.tz)); body.put(uint32_t(t.layers.size()));
        for (const auto& L : t.layers) { body.put(uint32_t(L.size())); body.b.insert(body.b.end(), L.begin(), L.end()); }
        body.put(uint32_t(t.cover.size()));
        for (const npc::CoverPoint& c : t.cover) { body.put(c.pos); body.put(c.normal); body.put(uint8_t(c.low ? 1 : 0)); }
    }
    Out head;
    head.b.insert(head.b.end(), { 'V', 'N', 'A', 'V' });
    head.put(kFileFormat);
    head.put(fnv(body.b.data(), body.b.size()));
    head.put(uint32_t(bk.tiles.size()));
    head.put(kCs); head.put(kCh); head.put(kTile); head.put(kAgentRadius);
    head.put(int32_t(DT_TILECACHE_VERSION));
    head.put(bk.rect);
    head.b.resize(kFileHead, 0);
    std::ofstream f(path, std::ios::binary);
    if (!f) { if (why) *why = "cannot write " + path; return false; }
    f.write(reinterpret_cast<const char*>(head.b.data()), std::streamsize(head.b.size()));
    f.write(reinterpret_cast<const char*>(body.b.data()), std::streamsize(body.b.size()));
    return bool(f);
}

bool read_baked(const uint8_t* data, size_t size, Baked& out, std::string* why) {
    out = Baked{};
    const auto no = [&](const char* w) { if (why) *why = w; return false; };
    if (size < kFileHead || std::memcmp(data, "VNAV", 4) != 0) return no("not a baked navmesh");
    In h{ data, kFileHead, 4 };
    uint32_t fmt = 0, n = 0; uint64_t sum = 0; float cs = 0, ch = 0, tile = 0, rad = 0; int32_t lv = 0;
    h.get(fmt); h.get(sum); h.get(n); h.get(cs); h.get(ch); h.get(tile); h.get(rad); h.get(lv); h.get(out.rect);
    if (fmt != kFileFormat) return no("another format of baked navmesh (vibe_navbake writes it again)");
    if (cs != kCs || ch != kCh || tile != kTile || rad != kAgentRadius || lv != DT_TILECACHE_VERSION) return no("baked with other voxels or another walker (vibe_navbake writes it again)");
    if (fnv(data + kFileHead, size - kFileHead) != sum) return no("its tiles do not match its head (a damaged file)");
    In b{ data + kFileHead, size - kFileHead };
    for (uint32_t i = 0; i < n; ++i) {
        TileLayers t; int32_t tx = 0, tz = 0; uint32_t nl = 0, nc = 0;
        if (!b.get(tx) || !b.get(tz) || !b.get(nl) || nl > 32) return no("cut short");
        t.tx = tx; t.tz = tz;
        for (uint32_t k = 0; k < nl; ++k) {
            uint32_t s = 0;
            if (!b.get(s) || s > b.n - b.at) return no("cut short");
            if (s < sizeof(dtTileCacheLayerHeader)) return no("a layer smaller than its own head (a damaged file)");
            t.layers.emplace_back(b.p + b.at, b.p + b.at + s); b.at += s;
        }
        if (!b.get(nc)) return no("cut short");
        for (uint32_t k = 0; k < nc; ++k) { npc::CoverPoint c; uint8_t low = 0; if (!b.get(c.pos) || !b.get(c.normal) || !b.get(low)) return no("cut short"); c.low = low != 0; t.cover.push_back(c); }
        out.tiles.push_back(std::move(t));
    }
    return true;
}

bool read_baked_file(const std::string& path, Baked& out, std::string* why) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (why) *why = "cannot read " + path; return false; }
    const std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return read_baked(d.data(), d.size(), out, why);
}

void col_boxes(const std::string& text, std::vector<Box>& out) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        glm::vec3 p, q; float h0 = 0.0f, h1 = 0.0f;
        if (std::sscanf(line.c_str(), "box %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z) == 6) out.push_back({ glm::min(p, q), glm::max(p, q), kAreaPaved, std::strstr(line.c_str(), " see") != nullptr });
        else if (std::sscanf(line.c_str(), "pad %f %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &h0, &h1) == 6 && std::abs(h1 - h0) < 1e-3f)
            out.push_back({ glm::vec3(std::min(p.x, q.x), -0.7f, std::min(p.z, q.z)), glm::vec3(std::max(p.x, q.x), h0, std::max(p.z, q.z)), kAreaPaved });
        // A ZEBRA (engine/place_marks.h `mark crossing <x> <y> <z> <yaw> <across> <width> <name>`; 2026-12-10): the road under it
        // is not the package's (the land's, or the road system's) - a floor of small boxes along it, a little beyond each
        // kerb, joins the pavements either side in the package's own mesh.
        else if (float yaw = 0.0f, across = 0.0f, width = 0.0f; std::sscanf(line.c_str(), "mark crossing %f %f %f %f %f %f", &p.x, &p.y, &p.z, &yaw, &across, &width) == 6 && across > 0.5f && width > 0.8f) {
            const glm::vec2 w(std::sin(yaw), -std::cos(yaw)), r(w.y, -w.x);
            for (float s = -(across * 0.5f + 0.8f); s <= across * 0.5f + 0.8f; s += 0.4f)
                for (float t = -(width * 0.5f - 0.3f); t <= width * 0.5f - 0.3f + 1e-3f; t += 0.4f) {
                    const glm::vec2 c = glm::vec2(p.x, p.z) + w * s + r * t;
                    out.push_back({ glm::vec3(c.x - 0.3f, p.y - 0.3f, c.y - 0.3f), glm::vec3(c.x + 0.3f, p.y, c.y + 0.3f), kAreaPaved });
                }
        }
    }
}

Baked bake_boxes(const std::vector<Box>& boxes, float* ms) {
    const auto t0 = std::chrono::steady_clock::now();
    Baked bk;
    if (boxes.empty()) { if (ms) *ms = 0.0f; return bk; }
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (const Box& b : boxes) { lo = glm::min(lo, b.lo); hi = glm::max(hi, b.hi); }
    const int tx0 = tile_of(lo.x), tx1 = tile_of(hi.x), tz0 = tile_of(lo.z), tz1 = tile_of(hi.z);
    std::vector<std::pair<int, int>> want;
    for (int z = tz0; z <= tz1; ++z) for (int x = tx0; x <= tx1; ++x) want.push_back({ x, z });
    std::vector<TileLayers> done(want.size());
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t i; (i = next++) < want.size();) {
            TileInput in; in.tx = want[i].first; in.tz = want[i].second;
            const glm::vec4 r = tile_input_rect(in.tx, in.tz);
            for (const Box& b : boxes) if (b.hi.x >= r.x && b.lo.x <= r.z && b.hi.z >= r.y && b.lo.z <= r.w) in.boxes.push_back(b);
            build_tile(in, done[i]);
        }
    };
    const unsigned nt = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
    std::vector<std::thread> th;
    for (unsigned k = 1; k < nt; ++k) th.emplace_back(work);
    work();
    for (std::thread& t : th) t.join();
    for (TileLayers& t : done) if (!t.layers.empty()) bk.tiles.push_back(std::move(t));
    bk.rect = glm::vec4(float(tx0) * kTile, float(tz0) * kTile, float(tx1 + 1) * kTile, float(tz1 + 1) * kTile);
    if (ms) *ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return bk;
}

}  // namespace vibe::nav
