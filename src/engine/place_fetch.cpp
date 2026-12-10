// Place packages fetched on demand: engine/place_fetch.h says what and why.
#include "engine/place_fetch.h"
#include "engine/place_package.h"
#include "engine/resource.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <semaphore>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#endif

namespace vibe::place_fetch {
namespace fs = std::filesystem;
namespace {
std::string read_base() {
    const char* e = std::getenv("VIBE_PLACE_REMOTE");      // VIBE_PLACE_REMOTE=<base URL>: place packages fetched on demand from there (file:///<folder>, http://host[:port]/path or https://..) into cache:places - engine/place_fetch.h
    std::string b = e ? e : "";
    while (!b.empty() && (b.back() == '/' || b.back() == '\\')) b.pop_back();
    return b;
}
bool starts(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
std::atomic<bool> g_cancel{ false };
std::counting_semaphore<8> g_conns{ kMaxConnections };      // (http requests open at once)
void fail(std::string* err, int* why, int kind, const std::string& text) { if (err) *err = text; if (why) *why = kind; }

// The bytes of one remote file.
bool fetch_bytes(const std::string& rel, std::vector<char>& out, std::string* err, int* why) {
    const std::string& b = base();
    if (g_cancel.load()) { fail(err, why, kCancelled, "stopped"); return false; }
    if (starts(b, "file://")) {
        std::string path = b.substr(7);
        if (path.size() > 2 && path[0] == '/' && path[2] == ':') path.erase(0, 1);      // (file:///C:/x -> C:/x)
        path += "/" + rel;
        std::ifstream f(fs::u8path(path), std::ios::binary);
        if (!f) { fail(err, why, kNotThere, "not in the remote: " + path); return false; }
        out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        return true;
    }
#ifdef _WIN32
    const bool secure = starts(b, "https://");
    if (secure || starts(b, "http://")) {
        // http[s]://host[:port]/path - a GET through WinHTTP; https is the same request with the secure flag (the
        // system's certificate store decides). Every step has a timeout (kTimeoutMs): a worker never hangs on a server
        // that does not answer. A sealed package's files are checked by their fnv1a64 all the same.
        const std::string rest = b.substr(secure ? 8 : 7);
        const size_t slash = rest.find('/');
        std::string host = rest.substr(0, slash), path = (slash == std::string::npos ? std::string() : rest.substr(slash)) + "/" + rel;
        // THE PORT IS ALWAYS THE URL'S OWN (2026-12-10, after a machine ran out of TCP ports during a test): an http remote
        // must name its port - there is NO fallback to port 80 (a machine may forward its port 80 elsewhere: a request
        // meant for a test server then goes round through the forwards). https without a port is 443. Redirects are not
        // followed (one could lead to another port), and at most kMaxConnections requests are open at once.
        int port_n = secure ? int(INTERNET_DEFAULT_HTTPS_PORT) : 0;
        if (const size_t c = host.find(':'); c != std::string::npos) { port_n = std::atoi(host.c_str() + c + 1); host.resize(c); }
        if (port_n <= 0 || port_n > 65535 || host.empty()) { fail(err, why, kBadUrl, "VIBE_PLACE_REMOTE: an http remote must name its host and port (http://host:port/path) - port 80 is never assumed"); return false; }
        const INTERNET_PORT port = INTERNET_PORT(port_n);
        struct Slot { Slot() { g_conns.acquire(); } ~Slot() { g_conns.release(); } } slot;      // (kMaxConnections at once, whoever asks)
        if (g_cancel.load()) { fail(err, why, kCancelled, "stopped"); return false; }
        auto wide = [](const std::string& s) { return std::wstring(s.begin(), s.end()); };
        bool ok = false;
        const bool loopback = host == "127.0.0.1" || host == "localhost";      // (this machine: never through a proxy)
        HINTERNET ses = WinHttpOpen(L"vibe-place-fetch/2", loopback ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (ses) WinHttpSetTimeouts(ses, kTimeoutMs[0], kTimeoutMs[1], kTimeoutMs[2], kTimeoutMs[3]);
        HINTERNET con = ses ? WinHttpConnect(ses, wide(host).c_str(), port, 0) : nullptr;
        HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", wide(path).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0) : nullptr;
        if (req) { DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER; WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never)); }      // (a redirect is an answer that is not 200: refused)
        if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
            DWORD status = 0, sz = sizeof(status);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) {
                ok = true;
                for (;;) {
                    DWORD avail = 0;
                    if (g_cancel.load() || !WinHttpQueryDataAvailable(req, &avail)) { ok = false; break; }
                    if (avail == 0) break;
                    const size_t at = out.size();
                    out.resize(at + avail);
                    DWORD got = 0;
                    if (!WinHttpReadData(req, out.data() + at, avail, &got)) { ok = false; break; }
                    out.resize(at + got);
                }
                if (!ok) fail(err, why, g_cancel.load() ? kCancelled : kNoAnswer, "the answer from " + host + " broke off (" + path + ")");
            } else fail(err, why, status == 404 || status == 410 ? kNotThere : kHttp, "HTTP " + std::to_string(status) + " for " + path);
        } else fail(err, why, kNoAnswer, "no answer from " + host + " (error " + std::to_string(GetLastError()) + ")");
        if (req) WinHttpCloseHandle(req);
        if (con) WinHttpCloseHandle(con);
        if (ses) WinHttpCloseHandle(ses);
        return ok;
    }
#endif
    fail(err, why, kBadUrl, "VIBE_PLACE_REMOTE: not a file://, http:// or https:// URL");
    return false;
}

std::string name_of(const std::string& root) { return fs::u8path(root).filename().generic_string(); }
int marker_version(const std::string& file) {      // -1: no such marker
    std::ifstream f(fs::u8path(file));
    int v = -1; std::string w;
    if (f && (f >> w >> v) && w == "version") return v;
    return f ? 0 : -1;      // (a marker of before versions were written: version 0)
}
void write_marker(const std::string& file, int version) { std::ofstream f(fs::u8path(file), std::ios::trunc); f << "version " << version << "\nfetched from " << base() << "\n"; }
bool read_manifest(const std::string& root, place_package::Package& p, std::string* err, int* why) {
    std::ifstream mf(fs::u8path(root + "/place.pkg"), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
    std::string perr;
    if (!mf || !place_package::parse(text, p, &perr)) { fail(err, why, kManifest, "its manifest does not parse: " + perr); return false; }
    return true;
}
// One file of the package `name` into `dir`, checked against the manifest's line when the package is sealed.
bool get_checked(const place_package::Package& p, const std::string& name, const std::string& f, const std::string& dir, uint64_t& total, std::string* err, int* why) {
    uint64_t n = 0;
    const std::string dest = dir + "/" + f;
    if (!get(name + "/" + f, dest, err, &n, why)) return false;
    total += n;
    for (const auto& fsum : p.files) {
        if (fsum.path != f) continue;
        std::ifstream f2(fs::u8path(dest), std::ios::binary);
        const std::vector<char> d((std::istreambuf_iterator<char>(f2)), std::istreambuf_iterator<char>());
        if (d.size() != fsum.bytes || res::fnv1a64(d.data(), d.size()) != fsum.sum) {
            std::error_code ec; f2.close(); fs::remove(fs::u8path(dest), ec);
            fail(err, why, kMismatch, f + " does not match its manifest");
            return false;
        }
    }
    return true;
}
// A model's further parts in a sealed package (`x.2.mesh` beside `x.mesh`: its `file` lines list them).
void add_parts(const place_package::Package& p, const std::string& file, std::set<std::string>& want) {
    const size_t dot = file.rfind('.');
    if (dot == std::string::npos) return;
    const std::string stem = file.substr(0, dot + 1), ext = file.substr(dot);
    for (const auto& fsum : p.files) {
        const std::string& q = fsum.path;
        if (q.size() <= stem.size() + ext.size() || q.compare(0, stem.size(), stem) || q.compare(q.size() - ext.size(), ext.size(), ext)) continue;
        const std::string mid = q.substr(stem.size(), q.size() - stem.size() - ext.size());
        if (!mid.empty() && std::all_of(mid.begin(), mid.end(), [](char c) { return c >= '0' && c <= '9'; })) want.insert(q);
    }
}

// THE CACHE'S TABLE: a folder's bytes and when it was last wanted; measured once a run (evict), kept up by the fetches.
struct Table {
    std::mutex m;
    bool scanned = false;
    std::map<std::string, CacheEntry> e;
    std::set<std::string> pinned;
    uint64_t limit = 0; bool limit_set = false;
};
Table& table() { static Table t; return t; }
int64_t now_ticks() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
uint64_t folder_bytes(const std::string& root) {
    uint64_t n = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(fs::u8path(root), ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec)) n += uint64_t(it->file_size(ec));
    return n;
}
void measured(const std::string& root) {      // (after a fetch: its entry as it is now)
    Table& T = table();
    const std::string name = name_of(root);
    const uint64_t b = folder_bytes(root);
    std::lock_guard<std::mutex> lk(T.m);
    CacheEntry& c = T.e[name];
    c.name = name; c.bytes = b; c.used = now_ticks(); c.pinned = true;
}
}  // namespace

std::string& base_ref() { static std::string b = read_base(); return b; }
const std::string& base() { return base_ref(); }
void set_base(const std::string& b) { base_ref() = b; while (!base_ref().empty() && (base_ref().back() == '/' || base_ref().back() == '\\')) base_ref().pop_back(); }
bool on() { return !base().empty(); }
void cancel() { g_cancel.store(true); }
bool cancelled() { return g_cancel.load(); }

bool get(const std::string& rel, const std::string& dest, std::string* err, uint64_t* bytes, int* why) {
    std::vector<char> data;
    if (!fetch_bytes(rel, data, err, why)) return false;
    std::error_code ec;
    fs::create_directories(fs::u8path(dest).parent_path(), ec);
    const std::string tmp = dest + ".part";
    {
        std::ofstream f(fs::u8path(tmp), std::ios::binary | std::ios::trunc);
        if (!f || !f.write(data.data(), std::streamsize(data.size()))) { fail(err, why, kWrite, "could not write " + tmp); return false; }
    }
    fs::rename(fs::u8path(tmp), fs::u8path(dest), ec);      // (whole or not at all)
    if (ec) { fail(err, why, kWrite, "could not put " + dest + " in place"); return false; }
    if (bytes) *bytes = data.size();
    return true;
}

bool fetch_index(std::string* err) {
    if (!on()) return false;
    return get(place_package::kIndexFile, res::where("cache:places") + "/" + place_package::kIndexFile, err);
}

bool remote_package(const std::string& root) {
    if (!on()) return false;
    const fs::path cache = fs::u8path(res::where("cache:places")).lexically_normal(), r = fs::u8path(root).lexically_normal();
    return r.parent_path() == cache;
}

int have(const std::string& root, int version) {
    std::error_code ec;
    if (!fs::is_regular_file(fs::u8path(root + "/place.pkg"), ec)) return kNothing;
    if (const int v = marker_version(root + "/.complete"); v >= 0 && (version < 0 || v == version)) return kComplete;
    if (const int v = marker_version(root + "/.standin"); v >= 0 && (version < 0 || v == version)) return kStandin;
    return kNothing;
}

bool drop_if_stale(const std::string& root, int want_version) {
    if (!remote_package(root) || have(root) == kNothing) return false;
    std::ifstream mf(fs::u8path(root + "/place.pkg"), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
    mf.close();
    place_package::Package p;
    if (place_package::parse(text, p, nullptr) && p.version >= want_version) return false;
    std::error_code ec;
    fs::remove(fs::u8path(root + "/.complete"), ec);
    fs::remove(fs::u8path(root + "/.standin"), ec);
    return true;
}

bool ensure_standin(const std::string& name, const std::string& root, int version, const std::vector<std::string>& far_files, std::string* err, uint64_t* bytes, int* why) {
    if (!remote_package(root)) return true;
    if (have(root, version) >= kStandin) { touch(root); return true; }
    // BUILT BESIDE THE CACHE'S FOLDER AND PUT IN PLACE WHOLE: a folder of another version (or one half made) stands
    // until the new one is all here.
    const std::string stage = root + ".new";
    std::error_code ec;
    fs::remove_all(fs::u8path(stage), ec);
    uint64_t total = 0, n = 0;
    const auto drop = [&] { std::error_code e2; fs::remove_all(fs::u8path(stage), e2); return false; };
    if (!get(name + "/place.pkg", stage + "/place.pkg", err, &n, why)) return drop();
    total += n;
    place_package::Package p;
    if (!read_manifest(stage, p, err, why)) return drop();
    if (version >= 0 && p.version != version) { fail(err, why, kMismatch, "the remote's manifest is version " + std::to_string(p.version) + ", its index says " + std::to_string(version)); return drop(); }
    // its small files (everything it names that is not a model), and the stand-in: the files the index names, else
    // the ones its last level draws - with their further parts
    std::set<std::string> want;
    for (const std::string& f : p.named_files()) if (!p.is_model(f)) want.insert(f);
    std::vector<std::string> far_list = far_files;
    if (far_list.empty() && !p.levels.empty())
        for (const auto& r : p.levels.back().draw) if (r.stream >= 0 && !p.streams[size_t(r.stream)].file.empty()) far_list.push_back(p.streams[size_t(r.stream)].file);
    for (const std::string& f : far_list) { if (!p.is_model(f)) continue; want.insert(f); add_parts(p, f, want); }      // (only what the manifest itself names: an index line is not trusted with paths)
    for (const std::string& f : want) {
        if (g_cancel.load()) { fail(err, why, kCancelled, "stopped"); return drop(); }
        if (!get_checked(p, name, f, stage, total, err, why)) return drop();
    }
    write_marker(stage + "/.standin", p.version);
    fs::remove_all(fs::u8path(root), ec);
    fs::rename(fs::u8path(stage), fs::u8path(root), ec);
    if (ec) { fail(err, why, kWrite, "could not put " + root + " in place"); return drop(); }
    touch(root);
    measured(root);
    if (bytes) *bytes = total;
    return true;
}

bool ensure_package(const std::string& name, const std::string& root, std::string* err, uint64_t* bytes, int version, int* why) {
    if (!remote_package(root)) return true;
    const int h = have(root, version);
    if (h == kComplete) { touch(root); return true; }
    uint64_t total = 0;
    if (h == kNothing && !ensure_standin(name, root, version, {}, err, &total, why)) return false;
    place_package::Package p;
    if (!read_manifest(root, p, err, why)) return false;
    // every file it names (and a sealed one's `file` lines: model parts x.2.mesh .. too) that is not here yet
    std::set<std::string> want;
    for (const std::string& f : p.named_files()) want.insert(f);
    for (const auto& fsum : p.files) want.insert(fsum.path);
    std::error_code ec;
    for (const std::string& f : want) {
        if (fs::is_regular_file(fs::u8path(root + "/" + f), ec)) continue;      // (here from step 1: checked then)
        if (g_cancel.load()) { fail(err, why, kCancelled, "stopped"); return false; }
        if (!get_checked(p, name, f, root, total, err, why)) return false;
    }
    write_marker(root + "/.complete", p.version);      // (the folder is whole: have())
    touch(root);
    measured(root);
    if (bytes) *bytes = total;
    return true;
}

// ---------------------------------------------------------------------------- trying again
double retry_delay(int tries, bool perm) {
    if (perm) return 300.0;
    if (tries <= 0) return 0.0;
    return (std::min)(60.0, std::ldexp(1.0, (std::min)(tries, 10)));      // 2, 4, 8, 16, 32, 60, 60 ..
}

// ---------------------------------------------------------------------------- the cache's bound
std::vector<std::string> pick_evictions(std::vector<CacheEntry> e, uint64_t limit) {
    uint64_t total = 0;
    for (const CacheEntry& c : e) total += c.bytes;
    std::sort(e.begin(), e.end(), [](const CacheEntry& a, const CacheEntry& b) { return a.used != b.used ? a.used < b.used : a.name > b.name; });
    std::vector<std::string> out;
    for (const CacheEntry& c : e) {
        if (total <= limit) break;
        if (c.pinned) continue;
        out.push_back(c.name);
        total -= c.bytes;
    }
    return out;
}
uint64_t cache_limit() {
    Table& T = table();
    std::lock_guard<std::mutex> lk(T.m);
    if (!T.limit_set) {
        T.limit_set = true;
        const char* e = std::getenv("VIBE_PLACE_CACHE_MB");      // VIBE_PLACE_CACHE_MB=<n>: the fetched place packages' cache (cache:places) is kept under n megabytes (4096): after a fetch the folders used longest ago are deleted - engine/place_fetch.h
        const double mb = e ? std::atof(e) : 4096.0;
        T.limit = uint64_t((std::max)(mb, 0.0) * 1048576.0);
    }
    return T.limit;
}
void set_cache_limit(uint64_t bytes) { Table& T = table(); std::lock_guard<std::mutex> lk(T.m); T.limit = bytes; T.limit_set = true; T.scanned = false; T.e.clear(); T.pinned.clear(); }
void touch(const std::string& root) {
    { std::ofstream f(fs::u8path(root + "/.used"), std::ios::trunc); f << "used\n"; }
    Table& T = table();
    const std::string name = name_of(root);
    std::lock_guard<std::mutex> lk(T.m);
    T.pinned.insert(name);
    if (const auto it = T.e.find(name); it != T.e.end()) { it->second.used = now_ticks(); it->second.pinned = true; }
}
uint64_t cache_bytes() { Table& T = table(); std::lock_guard<std::mutex> lk(T.m); uint64_t n = 0; for (const auto& kv : T.e) n += kv.second.bytes; return n; }
size_t evict(uint64_t* freed) {
    const uint64_t limit = cache_limit();
    Table& T = table();
    const std::string cache = res::where("cache:places");
    std::error_code ec;
    std::vector<std::string> go;
    {
        std::lock_guard<std::mutex> lk(T.m);
        if (!T.scanned) {      // (once a run: every folder of the cache, its bytes and when it was last wanted)
            T.scanned = true;
            for (fs::directory_iterator it(fs::u8path(cache), ec), end; !ec && it != end; it.increment(ec)) {
                if (!it->is_directory(ec)) continue;
                const std::string name = it->path().filename().generic_string();
                if (name.size() > 4 && name.compare(name.size() - 4, 4, ".new") == 0) continue;      // (a folder being built)
                if (!fs::is_regular_file(it->path() / "place.pkg", ec)) continue;
                CacheEntry c;
                c.name = name; c.bytes = folder_bytes(it->path().generic_string());
                const auto used = fs::last_write_time(it->path() / ".used", ec);
                c.used = ec ? 0 : std::chrono::duration_cast<std::chrono::seconds>(std::chrono::clock_cast<std::chrono::system_clock>(used).time_since_epoch()).count();
                ec.clear();
                if (const auto old = T.e.find(name); old != T.e.end()) c.used = (std::max)(c.used, old->second.used);
                T.e[name] = c;
            }
        }
        std::vector<CacheEntry> list;
        for (auto& kv : T.e) { kv.second.pinned = T.pinned.count(kv.first) != 0; list.push_back(kv.second); }
        go = pick_evictions(std::move(list), limit);
    }
    uint64_t gone = 0; size_t n = 0;
    for (const std::string& name : go) {
        fs::remove_all(fs::u8path(cache + "/" + name), ec);
        std::lock_guard<std::mutex> lk(T.m);
        if (const auto it = T.e.find(name); it != T.e.end()) { gone += it->second.bytes; T.e.erase(it); ++n; }
    }
    if (freed) *freed = gone;
    return n;
}

}  // namespace vibe::place_fetch
