#include "game/mesh_pack.h"
#include "engine/cache_dir.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <unordered_map>

namespace vibe::game::meshpack {

namespace {
constexpr char kMagic[4] = { 'P', 'M', 'S', '1' };
constexpr char kPartsMagic[4] = { 'P', 'R', 'T', '1' };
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

bool read_text(const char* path, std::vector<SoupGroup>& out, int* parts) {
    out.clear();
    if (parts) *parts = 0;
    FILE* fp = std::fopen(path, "r");
    if (!fp) return false;
    char name[32];
    int tris = 0;
    // (a model in parts: "parts <n>" is the first part's first line - mesh_pack.h. A file that
    // begins with "mesh" gives its 'm' back to the stream.)
    if (int n = 0; std::fscanf(fp, " parts %d", &n) == 1 && parts) *parts = n;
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
        if (std::strncmp(line, "mesh", 4) == 0 || std::strncmp(line, "parts", 5) == 0) continue;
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

bool write_packed(const char* path, const std::vector<SoupGroup>& groups, const int dec_in[8], int parts) {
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
    // (a model in parts: how many, after the groups - an older reader stops before it)
    if (parts > 0) { put(kPartsMagic, 4); put32(uint32_t(parts)); }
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

bool read_packed(const char* path, std::vector<SoupGroup>& out, int* parts) {
    out.clear();
    if (parts) *parts = 0;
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
    if (char pm[4]; parts && get(pm, 4) && std::memcmp(pm, kPartsMagic, 4) == 0) {
        uint32_t n = 0;
        if (get32(n) && n < 64u) *parts = int(n);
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

namespace {
bool read_one(const char* text_path, std::vector<SoupGroup>& out, int* parts = nullptr) {
    std::error_code ec;
    if (std::filesystem::exists(text_path, ec)) return read_text(text_path, out, parts);
    return read_packed(packed_path(text_path).c_str(), out, parts);
}
}  // namespace

// (a source in parts - "x.mesh", "x.2.mesh", ... : mesh_pack.h "cooked models" - is read as one,
// no more parts than the first one names. A part that is missing: meshcook::parts_whole says so.)
bool read_any(const char* text_path, std::vector<SoupGroup>& out) {
    int named = 0;
    if (!read_one(text_path, out, &named)) return false;
    for (int part = 2; part < (named > 0 ? named + 1 : 64); ++part) {
        std::vector<SoupGroup> more;
        if (!read_one(meshcook::part_path(text_path, part).c_str(), more)) break;
        for (SoupGroup& g : more) out.push_back(std::move(g));
    }
    return true;
}

}  // namespace vibe::game::meshpack

// ---- a source in parts, and the cooked copy (mesh_pack.h) ----
namespace vibe::game::meshcook {

std::string part_path(const char* text_path, int part) {
    std::string p(text_path);
    if (part <= 1) return p;
    const size_t dot = p.rfind('.');
    const size_t slash = p.find_last_of("/\\");
    const std::string n = "." + std::to_string(part);
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) return p.substr(0, dot) + n + p.substr(dot);
    return p + n;
}

bool source_key(const char* text_path, Key& out) {
    out = Key{};
    std::error_code ec;
    for (int part = 1; part < 64; ++part) {
        std::string f = part_path(text_path, part);
        if (!std::filesystem::exists(f, ec)) f = meshpack::packed_path(f.c_str());
        const auto sz = std::filesystem::file_size(f, ec);
        if (ec) break;
        const auto tm = std::filesystem::last_write_time(f, ec);
        if (ec) break;
        out.size += uint64_t(sz);
        out.time = int64_t(uint64_t(out.time) * 1000003ull + uint64_t(tm.time_since_epoch().count()));
        ++out.parts;
    }
    return out.parts > 0;
}

namespace {
// What the first part says: the text's first line, a packed copy's last 8 bytes. 0: it does not say.
int named_parts(const char* text_path) {
    std::error_code ec;
    int n = 0;
    if (std::filesystem::exists(text_path, ec)) {
        if (FILE* fp = std::fopen(text_path, "r")) { if (std::fscanf(fp, " parts %d", &n) != 1) n = 0; std::fclose(fp); }
        return n;
    }
    if (FILE* fp = std::fopen(meshpack::packed_path(text_path).c_str(), "rb")) {
        char tail[8];
        if (_fseeki64(fp, -8, SEEK_END) == 0 && std::fread(tail, 1, 8, fp) == 8 && std::memcmp(tail, "PRT1", 4) == 0) {
            uint32_t u = 0; std::memcpy(&u, tail + 4, 4);
            if (u < 64u) n = int(u);
        }
        std::fclose(fp);
    }
    return n;
}
void (*g_report)(const char*) = nullptr;
}  // namespace

bool parts_whole(const char* text_path, std::string* why) {
    Key k;
    if (!source_key(text_path, k)) return true;
    const int named = named_parts(text_path);
    if (named == 0 && k.parts <= 1) return true;
    if (named > 0 && int(k.parts) >= named) return true;      // (parts beyond the number are not read: read_any)
    if (why) {
        char b[600];
        if (named > 0)
            std::snprintf(b, sizeof(b), "%s names %d parts and only %u are there: THE MODEL IS INCOMPLETE - %s is missing (deleted, or not shipped)",
                          text_path, named, k.parts, part_path(text_path, int(k.parts) + 1).c_str());
        else
            std::snprintf(b, sizeof(b), "%s goes on in %u more file(s) and does not say so: its first line must be \"parts %u\" (tools/mesh/split_mesh.pl writes it)",
                          text_path, k.parts - 1, k.parts);
        *why = b;
    }
    return false;
}

void set_report(void (*fn)(const char*)) { g_report = fn; }
void report(const char* line) {
    if (g_report) g_report(line);
    else std::fprintf(stderr, "%s\n", line);
}

std::string cooked_path(const char* text_path) {
    uint64_t h = 1469598103934665603ull;
    for (const char* c = text_path; *c; ++c) { h ^= uint64_t(uint8_t(*c == '\\' ? '/' : *c)); h *= 1099511628211ull; }
    char name[32];
    std::snprintf(name, sizeof(name), "%016llx.vmk", static_cast<unsigned long long>(h));
    return vibe::cache_path("mesh") + "/" + name;
}

namespace {
constexpr uint32_t kCookMagic = 0x324B4D56u;       // "VMK2"
struct Header { uint32_t magic, version; uint64_t key_size; int64_t key_time; uint32_t key_parts, groups; uint64_t file_bytes; };
struct Entry { char name[64]; uint32_t nv, ni; float bmin[3], bmax[3]; uint64_t at; };
}  // namespace

bool read(const std::string& file, const Key& key, std::vector<Group>& out, uint32_t version) {
    out.clear();
    FILE* fp = std::fopen(file.c_str(), "rb");
    if (!fp) return false;
    // (the header first: a stale copy is refused after 40 bytes, not after 60 MB)
    Header hd{};
    bool ok = std::fread(&hd, sizeof(hd), 1, fp) == 1 && hd.magic == kCookMagic && hd.version == version &&
              hd.key_size == key.size && hd.key_time == key.time && hd.key_parts == key.parts &&
              hd.groups < 100000u && hd.file_bytes >= sizeof(Header) + uint64_t(hd.groups) * sizeof(Entry) && hd.file_bytes < (1ull << 33);
    std::vector<uint8_t> blob;
    if (ok) {
        blob.resize(size_t(hd.file_bytes - sizeof(Header)));
        ok = blob.empty() || std::fread(blob.data(), 1, blob.size(), fp) == blob.size();      // (the one read)
    }
    std::fclose(fp);
    if (!ok) return false;
    out.resize(hd.groups);
    for (uint32_t g = 0; g < hd.groups && ok; ++g) {
        Entry e;
        std::memcpy(&e, blob.data() + size_t(g) * sizeof(Entry), sizeof(Entry));
        const uint64_t vb = uint64_t(e.nv) * 8 * sizeof(float), ib = uint64_t(e.ni) * sizeof(uint32_t);
        ok = e.at >= sizeof(Header) + uint64_t(hd.groups) * sizeof(Entry) && e.at + vb + ib <= hd.file_bytes;
        if (!ok) break;
        Group& G = out[g];
        e.name[sizeof(e.name) - 1] = 0;
        G.name = e.name;
        G.verts.resize(size_t(e.nv) * 8); G.idx.resize(e.ni);
        const uint8_t* src = blob.data() + size_t(e.at - sizeof(Header));
        if (vb) std::memcpy(G.verts.data(), src, size_t(vb));
        if (ib) std::memcpy(G.idx.data(), src + vb, size_t(ib));
        for (int k = 0; k < 3; ++k) { G.bmin[k] = e.bmin[k]; G.bmax[k] = e.bmax[k]; }
        for (uint32_t i : G.idx) if (i >= e.nv) { ok = false; break; }
    }
    if (!ok) out.clear();
    return ok;
}

bool write(const std::string& file, const Key& key, const std::vector<Group>& groups, uint32_t version) {
    std::error_code ec;
    const std::filesystem::path dst(file);
    if (dst.has_parent_path()) std::filesystem::create_directories(dst.parent_path(), ec);
    const std::string tmp = file + ".tmp";
    FILE* fp = std::fopen(tmp.c_str(), "wb");
    if (!fp) return false;
    Header hd{ kCookMagic, version, key.size, key.time, key.parts, uint32_t(groups.size()), 0 };
    uint64_t at = sizeof(Header) + uint64_t(groups.size()) * sizeof(Entry);
    std::vector<Entry> table(groups.size());
    for (size_t g = 0; g < groups.size(); ++g) {
        Entry& e = table[g];
        std::memset(&e, 0, sizeof(e));
        std::snprintf(e.name, sizeof(e.name), "%s", groups[g].name.c_str());
        e.nv = uint32_t(groups[g].verts.size() / 8); e.ni = uint32_t(groups[g].idx.size());
        for (int k = 0; k < 3; ++k) { e.bmin[k] = groups[g].bmin[k]; e.bmax[k] = groups[g].bmax[k]; }
        e.at = at;
        at += uint64_t(e.nv) * 8 * sizeof(float) + uint64_t(e.ni) * sizeof(uint32_t);
    }
    hd.file_bytes = at;
    bool ok = std::fwrite(&hd, sizeof(hd), 1, fp) == 1 && (table.empty() || std::fwrite(table.data(), sizeof(Entry), table.size(), fp) == table.size());
    for (const Group& G : groups)
        ok = ok && (G.verts.empty() || std::fwrite(G.verts.data(), sizeof(float), G.verts.size(), fp) == G.verts.size()) &&
             (G.idx.empty() || std::fwrite(G.idx.data(), sizeof(uint32_t), G.idx.size(), fp) == G.idx.size());
    ok = (std::fclose(fp) == 0) && ok;
    if (ok) { std::filesystem::remove(dst, ec); std::filesystem::rename(tmp, dst, ec); ok = !ec; }
    if (!ok) std::filesystem::remove(tmp, ec);
    return ok;
}

}  // namespace vibe::game::meshcook
