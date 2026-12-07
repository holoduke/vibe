// ONE WAY IN FOR THE WORLD'S FILES: resource.h says what and why.
#include "engine/resource.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

namespace vibe::res {
namespace {

std::mutex g_mx;
std::map<std::string, std::string> g_mounts;        // package id -> its folder
std::set<std::string> g_asked;
Fetch g_fetch;
std::function<void(const std::function<void()>&)> g_wrap;
std::string g_asset_root, g_cache_root;

bool is_file(const std::string& p) {
    std::error_code ec;
    return !p.empty() && std::filesystem::is_regular_file(std::filesystem::u8path(p), ec);
}

// asset: the first root under which the file is (the project root, ../ from the build folder, the source tree).
std::string asset_path(std::string_view rel, bool must_exist) {
    std::string root;
    { std::lock_guard<std::mutex> lk(g_mx); root = g_asset_root; }
    if (!root.empty()) return root + "/" + std::string(rel);
    const std::string r(rel);
    const char* roots[] = { "assets/", "../assets/",
#ifdef VIBE_ASSET_ROOT
                            VIBE_ASSET_ROOT "/assets/",
#endif
                          };
    if (must_exist)
        for (const char* p : roots) if (is_file(std::string(p) + r)) return std::string(p) + r;
    return std::string("assets/") + r;
}

std::string local(std::string_view uri, bool must_exist) {
    const auto starts = [&](std::string_view p) { return uri.substr(0, p.size()) == p; };
    if (starts("asset:")) return asset_path(uri.substr(6), must_exist);
    if (starts("cache:")) {
        std::lock_guard<std::mutex> lk(g_mx);
        return (g_cache_root.empty() ? std::string("cache") : g_cache_root) + "/" + std::string(uri.substr(6));
    }
    if (starts("file:")) return std::string(uri.substr(5));
    if (starts("pkg:")) {
        const std::string_view rest = uri.substr(4);
        const size_t slash = rest.find('/');
        if (slash == std::string_view::npos) return {};
        std::lock_guard<std::mutex> lk(g_mx);
        const auto it = g_mounts.find(std::string(rest.substr(0, slash)));
        if (it == g_mounts.end()) return {};
        return it->second + "/" + std::string(rest.substr(slash + 1));
    }
    return std::string(uri);
}

void ask(std::string_view uri) {
    Fetch f;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        if (!g_fetch || !g_asked.insert(std::string(uri)).second) return;
        f = g_fetch;
    }
    f(std::string(uri));
}

}  // namespace

std::string where(std::string_view uri) { return local(uri, false); }

std::string resolve(std::string_view uri) {
    const std::string p = local(uri, true);
    if (is_file(p)) return p;
    ask(uri);
    return {};
}

bool exists(std::string_view uri) { return is_file(local(uri, true)); }

Blob read(std::string_view uri) {
    Blob b;
    b.path = resolve(uri);
    if (b.path.empty()) { b.error = std::string(uri) + ": not there"; return b; }
    std::ifstream f(std::filesystem::u8path(b.path), std::ios::binary);
    if (!f) { b.error = b.path + ": cannot be opened"; return b; }
    f.seekg(0, std::ios::end);
    const std::streamoff n = f.tellg();
    f.seekg(0, std::ios::beg);
    b.bytes.resize(size_t(n > 0 ? n : 0));
    if (n > 0 && !f.read(reinterpret_cast<char*>(b.bytes.data()), n)) { b.bytes.clear(); b.error = b.path + ": read failed"; return b; }
    b.ok = true;
    return b;
}

std::future<Blob> read_async(std::string uri) {
    std::function<void(const std::function<void()>&)> wrap;
    { std::lock_guard<std::mutex> lk(g_mx); wrap = g_wrap; }
    return std::async(std::launch::async, [uri = std::move(uri), wrap]() {
        Blob b;
        if (wrap) wrap([&] { b = read(uri); }); else b = read(uri);
        return b;
    });
}

void mount(const std::string& id, const std::string& root) { std::lock_guard<std::mutex> lk(g_mx); g_mounts[id] = root; }
void unmount(const std::string& id) { std::lock_guard<std::mutex> lk(g_mx); g_mounts.erase(id); }
std::string mounted(const std::string& id) {
    std::lock_guard<std::mutex> lk(g_mx);
    const auto it = g_mounts.find(id);
    return it == g_mounts.end() ? std::string() : it->second;
}

void set_fetch(Fetch f) { std::lock_guard<std::mutex> lk(g_mx); g_fetch = std::move(f); }
void forget_asked() { std::lock_guard<std::mutex> lk(g_mx); g_asked.clear(); }
void set_worker_wrap(std::function<void(const std::function<void()>&)> wrap) { std::lock_guard<std::mutex> lk(g_mx); g_wrap = std::move(wrap); }

void set_root(std::string_view scheme, const std::string& dir) {
    std::lock_guard<std::mutex> lk(g_mx);
    if (scheme == "asset") g_asset_root = dir;
    else if (scheme == "cache") g_cache_root = dir;
}

uint64_t fnv1a64(const void* data, size_t n) {
    uint64_t h = 14695981039346656037ull;      // (FNV-1a 64: the offset basis, the prime 2^40 + 435)
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

std::string hex64(uint64_t v) {
    char t[20];
    std::snprintf(t, sizeof(t), "%016llx", static_cast<unsigned long long>(v));
    return t;
}

bool parse_hex64(std::string_view s, uint64_t& v) {
    if (s.empty() || s.size() > 16) return false;
    v = 0;
    for (char c : s) {
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return false;
        v = (v << 4) | uint64_t(d);
    }
    return true;
}

}  // namespace vibe::res
