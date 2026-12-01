#include "game/mesh_pack.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <unordered_map>

namespace vibe::game::meshpack {

namespace {
constexpr char kMagic[4] = { 'P', 'M', 'S', '1' };
constexpr size_t kStride = 8 * sizeof(int32_t);

struct Key { int32_t q[8]; bool operator==(const Key& o) const { return std::memcmp(q, o.q, sizeof(q)) == 0; } };
struct KeyHash {
    size_t operator()(const Key& k) const {
        uint64_t h = 1469598103934665603ull;
        for (int32_t x : k.q) { h ^= uint32_t(x); h *= 1099511628211ull; }
        return size_t(h);
    }
};
double pow10i(int d) { double s = 1.0; for (int i = 0; i < d; ++i) s *= 10.0; return s; }
}  // namespace

bool read_text(const char* path, std::vector<SoupGroup>& out) {
    out.clear();
    FILE* fp = std::fopen(path, "r");
    if (!fp) return false;
    char name[32];
    int tris = 0;
    while (std::fscanf(fp, " mesh %31s %d", name, &tris) == 2) {
        SoupGroup g;
        g.name = name;
        g.v.resize(size_t(tris > 0 ? tris : 0) * 3 * 8);
        bool ok = true;
        for (size_t i = 0; i < g.v.size() && ok; i += 8)
            ok = std::fscanf(fp, "%f %f %f %f %f %f %f %f", &g.v[i], &g.v[i + 1], &g.v[i + 2], &g.v[i + 3],
                             &g.v[i + 4], &g.v[i + 5], &g.v[i + 6], &g.v[i + 7]) == 8;
        if (!ok) break;
        out.push_back(std::move(g));
    }
    std::fclose(fp);
    return !out.empty();
}

bool text_decimals(const char* path, int dec[8]) {
    for (int c = 0; c < 8; ++c) dec[c] = 0;
    FILE* fp = std::fopen(path, "r");
    if (!fp) return false;
    char line[512];
    bool any = false;
    while (std::fgets(line, sizeof(line), fp)) {
        if (std::strncmp(line, "mesh", 4) == 0) continue;
        int col = 0;
        for (char* p = line; *p && col < 8;) {
            while (*p == ' ' || *p == '\t') ++p;
            if (!*p || *p == '\n' || *p == '\r') break;
            int d = 0; bool frac = false;
            while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') {
                if (*p == '.') frac = true;
                else if (frac && *p >= '0' && *p <= '9') ++d;
                else if (*p == 'e' || *p == 'E') d = 6;   // (exponent notation: keep the most)
                ++p;
            }
            if (d > dec[col]) dec[col] = d > 6 ? 6 : d;
            ++col;
            any = true;
        }
    }
    std::fclose(fp);
    return any;
}

bool write_packed(const char* path, const std::vector<SoupGroup>& groups, const int dec_in[8]) {
    int dec[8];
    for (int c = 0; c < 8; ++c) dec[c] = dec_in[c] < 0 ? 0 : dec_in[c] > 6 ? 6 : dec_in[c];
    // A column whose largest value does not fit an int32 at its precision loses a decimal.
    for (int c = 0; c < 8; ++c) {
        double mx = 0.0;
        for (const SoupGroup& g : groups)
            for (size_t i = c; i < g.v.size(); i += 8) mx = std::max(mx, std::fabs(double(g.v[i])));
        while (dec[c] > 0 && mx * pow10i(dec[c]) > 2.0e9) --dec[c];
        if (mx * pow10i(dec[c]) > 2.0e9) return false;
    }
    std::vector<uint8_t> blob;
    auto put = [&](const void* p, size_t n) { const uint8_t* b = static_cast<const uint8_t*>(p); blob.insert(blob.end(), b, b + n); };
    auto put32 = [&](uint32_t x) { put(&x, 4); };
    put(kMagic, 4);
    put32(uint32_t(groups.size()));
    for (int c = 0; c < 8; ++c) put32(uint32_t(dec[c]));
    for (const SoupGroup& g : groups) {
        const size_t n = g.v.size() / 8;
        std::vector<Key> uniq;
        std::vector<uint32_t> idx(n);
        std::unordered_map<Key, uint32_t, KeyHash> seen;
        seen.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            Key k;
            for (int c = 0; c < 8; ++c) k.q[c] = int32_t(std::llround(double(g.v[i * 8 + c]) * pow10i(dec[c])));
            auto it = seen.emplace(k, uint32_t(uniq.size()));
            if (it.second) uniq.push_back(k);
            idx[i] = it.first->second;
        }
        std::vector<uint8_t> vb(meshopt_encodeVertexBufferBound(uniq.size(), kStride));
        vb.resize(meshopt_encodeVertexBuffer(vb.data(), vb.size(), uniq.data(), uniq.size(), kStride));
        std::vector<uint8_t> ib(meshopt_encodeIndexSequenceBound(n, uniq.size()));
        ib.resize(meshopt_encodeIndexSequence(ib.data(), ib.size(), idx.data(), n));
        const uint32_t nl = uint32_t(g.name.size() > 255 ? 255 : g.name.size());
        put32(nl);
        put(g.name.data(), nl);
        put32(uint32_t(n));
        put32(uint32_t(uniq.size()));
        put32(uint32_t(vb.size()));
        put32(uint32_t(ib.size()));
        put(vb.data(), vb.size());
        put(ib.data(), ib.size());
    }
    const std::string tmp = std::string(path) + ".tmp";
    FILE* fp = std::fopen(tmp.c_str(), "wb");
    if (!fp) return false;
    bool ok = std::fwrite(blob.data(), 1, blob.size(), fp) == blob.size();
    ok = (std::fclose(fp) == 0) && ok;
    std::error_code ec;
    if (ok) { std::filesystem::remove(path, ec); std::filesystem::rename(tmp, path, ec); ok = !ec; }
    else std::filesystem::remove(tmp, ec);
    return ok;
}

bool read_packed(const char* path, std::vector<SoupGroup>& out) {
    out.clear();
    FILE* fp = std::fopen(path, "rb");
    if (!fp) return false;
    std::vector<uint8_t> blob;
    if (_fseeki64(fp, 0, SEEK_END) == 0) {
        const long long sz = _ftelli64(fp);
        if (sz > 0 && sz < (1ll << 32)) { blob.resize(size_t(sz)); std::fseek(fp, 0, SEEK_SET); }
    }
    const bool got = !blob.empty() && std::fread(blob.data(), 1, blob.size(), fp) == blob.size();
    std::fclose(fp);
    if (!got) return false;
    size_t at = 0;
    auto get = [&](void* p, size_t n) { if (at + n > blob.size()) return false; std::memcpy(p, blob.data() + at, n); at += n; return true; };
    auto get32 = [&](uint32_t& x) { return get(&x, 4); };
    char magic[4];
    uint32_t ng = 0, dec[8];
    if (!get(magic, 4) || std::memcmp(magic, kMagic, 4) != 0 || !get32(ng) || ng > 100000u) return false;
    double inv[8];
    for (int c = 0; c < 8; ++c) { if (!get32(dec[c]) || dec[c] > 9) return false; inv[c] = pow10i(int(dec[c])); }
    std::vector<int32_t> verts;
    std::vector<uint32_t> idx;
    for (uint32_t gi = 0; gi < ng; ++gi) {
        uint32_t nl = 0, n = 0, nu = 0, vbs = 0, ibs = 0;
        SoupGroup g;
        if (!get32(nl) || nl > 255) return false;
        g.name.resize(nl);
        if ((nl && !get(g.name.data(), nl)) || !get32(n) || !get32(nu) || !get32(vbs) || !get32(ibs)) return false;
        if (n > (1u << 28) || nu > n || at + size_t(vbs) + ibs > blob.size()) return false;
        verts.resize(size_t(nu) * 8);
        idx.resize(n);
        if (nu && meshopt_decodeVertexBuffer(verts.data(), nu, kStride, blob.data() + at, vbs) != 0) return false;
        at += vbs;
        if (n && meshopt_decodeIndexSequence(idx.data(), n, sizeof(uint32_t), blob.data() + at, ibs) != 0) return false;
        at += ibs;
        g.v.resize(size_t(n) * 8);
        for (uint32_t i = 0; i < n; ++i) {
            if (idx[i] >= nu) return false;
            const int32_t* q = &verts[size_t(idx[i]) * 8];
            for (int c = 0; c < 8; ++c) g.v[size_t(i) * 8 + c] = float(double(q[c]) / inv[c]);
        }
        out.push_back(std::move(g));
    }
    return true;
}

std::string packed_path(const char* text_path) {
    std::string p(text_path);
    const size_t dot = p.rfind('.');
    const size_t slash = p.find_last_of("/\\");
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) p.resize(dot);
    return p + ".pmesh";
}

bool read_any(const char* text_path, std::vector<SoupGroup>& out) {
    std::error_code ec;
    if (std::filesystem::exists(text_path, ec)) return read_text(text_path, out);
    return read_packed(packed_path(text_path).c_str(), out);
}

}  // namespace vibe::game::meshpack
