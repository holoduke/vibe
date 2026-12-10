// Place packages fetched on demand: engine/place_fetch.h says what and why.
#include "engine/place_fetch.h"
#include "engine/place_package.h"
#include "engine/resource.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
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
    const char* e = std::getenv("VIBE_PLACE_REMOTE");      // VIBE_PLACE_REMOTE=<base URL>: place packages fetched on demand from there (file:///<folder> or http://host[:port]/path) into cache:places - engine/place_fetch.h
    std::string b = e ? e : "";
    while (!b.empty() && (b.back() == '/' || b.back() == '\\')) b.pop_back();
    return b;
}
bool starts(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

// The bytes of one remote file.
bool fetch_bytes(const std::string& rel, std::vector<char>& out, std::string* err) {
    const std::string& b = base();
    if (starts(b, "file://")) {
        std::string path = b.substr(7);
        if (path.size() > 2 && path[0] == '/' && path[2] == ':') path.erase(0, 1);      // (file:///C:/x -> C:/x)
        path += "/" + rel;
        std::ifstream f(fs::u8path(path), std::ios::binary);
        if (!f) { if (err) *err = "not in the remote: " + path; return false; }
        out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        return true;
    }
#ifdef _WIN32
    if (starts(b, "http://")) {
        // http://host[:port]/path - a plain GET through WinHTTP (no TLS here: a local or trusted server; a sealed
        // package's files are checked by their fnv1a64 all the same)
        const std::string rest = b.substr(7);
        const size_t slash = rest.find('/');
        std::string host = rest.substr(0, slash), path = (slash == std::string::npos ? std::string() : rest.substr(slash)) + "/" + rel;
        INTERNET_PORT port = 80;
        if (const size_t c = host.find(':'); c != std::string::npos) { port = INTERNET_PORT(std::atoi(host.c_str() + c + 1)); host.resize(c); }
        auto wide = [](const std::string& s) { return std::wstring(s.begin(), s.end()); };
        bool ok = false;
        HINTERNET ses = WinHttpOpen(L"vibe-place-fetch/1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        HINTERNET con = ses ? WinHttpConnect(ses, wide(host).c_str(), port, 0) : nullptr;
        HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", wide(path).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : nullptr;
        if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
            DWORD status = 0, sz = sizeof(status);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) {
                ok = true;
                for (;;) {
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(req, &avail)) { ok = false; break; }
                    if (avail == 0) break;
                    const size_t at = out.size();
                    out.resize(at + avail);
                    DWORD got = 0;
                    if (!WinHttpReadData(req, out.data() + at, avail, &got)) { ok = false; break; }
                    out.resize(at + got);
                }
            } else if (err) *err = "HTTP " + std::to_string(status) + " for " + path;
        } else if (err) *err = "no answer from " + host;
        if (req) WinHttpCloseHandle(req);
        if (con) WinHttpCloseHandle(con);
        if (ses) WinHttpCloseHandle(ses);
        return ok;
    }
#endif
    if (err) *err = "VIBE_PLACE_REMOTE: not a file:// or http:// URL";
    return false;
}
}  // namespace

std::string& base_ref() { static std::string b = read_base(); return b; }
const std::string& base() { return base_ref(); }
void set_base(const std::string& b) { base_ref() = b; while (!base_ref().empty() && (base_ref().back() == '/' || base_ref().back() == '\\')) base_ref().pop_back(); }
bool on() { return !base().empty(); }

bool get(const std::string& rel, const std::string& dest, std::string* err, uint64_t* bytes) {
    std::vector<char> data;
    if (!fetch_bytes(rel, data, err)) return false;
    std::error_code ec;
    fs::create_directories(fs::u8path(dest).parent_path(), ec);
    const std::string tmp = dest + ".part";
    {
        std::ofstream f(fs::u8path(tmp), std::ios::binary | std::ios::trunc);
        if (!f || !f.write(data.data(), std::streamsize(data.size()))) { if (err) *err = "could not write " + tmp; return false; }
    }
    fs::rename(fs::u8path(tmp), fs::u8path(dest), ec);      // (whole or not at all)
    if (ec) { if (err) *err = "could not put " + dest + " in place"; return false; }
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
bool complete(const std::string& root) {
    std::error_code ec;
    return fs::is_regular_file(fs::u8path(root + "/place.pkg"), ec) && fs::is_regular_file(fs::u8path(root + "/.complete"), ec);
}

bool drop_if_stale(const std::string& root, int want_version) {
    if (!remote_package(root) || !complete(root)) return false;
    std::ifstream mf(fs::u8path(root + "/place.pkg"), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
    mf.close();
    place_package::Package p;
    if (place_package::parse(text, p, nullptr) && p.version >= want_version) return false;
    std::error_code ec;
    fs::remove(fs::u8path(root + "/.complete"), ec);
    return true;
}

bool ensure_package(const std::string& id, const std::string& root, std::string* err, uint64_t* bytes) {
    if (!remote_package(root) || complete(root)) return true;
    uint64_t total = 0, n = 0;
    if (!get(id + "/place.pkg", root + "/place.pkg", err, &n)) return false;
    total += n;
    place_package::Package p;
    std::ifstream mf(fs::u8path(root + "/place.pkg"), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
    mf.close();
    std::string perr;
    if (!place_package::parse(text, p, &perr)) { if (err) *err = "its manifest does not parse: " + perr; return false; }
    // every file it names (and a sealed one's `file` lines: model parts x.2.mesh .. too), each checked when sealed
    std::set<std::string> want;
    for (const std::string& f : p.named_files()) want.insert(f);
    for (const auto& fsum : p.files) want.insert(fsum.path);
    for (const std::string& f : want) {
        const std::string dest = root + "/" + f;
        const place_package::FileSum* sum = nullptr;
        for (const auto& fsum : p.files) if (fsum.path == f) sum = &fsum;
        if (!get(id + "/" + f, dest, err, &n)) return false;
        total += n;
        if (sum) {
            std::ifstream f2(fs::u8path(dest), std::ios::binary);
            const std::vector<char> d((std::istreambuf_iterator<char>(f2)), std::istreambuf_iterator<char>());
            if (d.size() != sum->bytes || res::fnv1a64(d.data(), d.size()) != sum->sum) {
                std::error_code ec; f2.close(); fs::remove(fs::u8path(dest), ec);
                if (err) *err = f + " does not match its manifest";
                return false;
            }
        }
    }
    { std::ofstream done(fs::u8path(root + "/.complete")); done << "fetched from " << base() << "\n"; }      // (the folder is whole: complete())
    if (bytes) *bytes = total;
    return true;
}

}  // namespace vibe::place_fetch
