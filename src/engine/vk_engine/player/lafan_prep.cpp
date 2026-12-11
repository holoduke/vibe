#include "engine/vk_engine/player/lafan_prep.h"

#include "anim/offline/lafan.h"
#include "engine/cache_dir.h"
#include "engine/loader.h"
#include "engine/log.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#endif

namespace vibe::lafan_prep {

namespace {
namespace fs = std::filesystem;

// The dataset as published (tools/anim/lafan_fetch.sh has the same pins).
constexpr const char* kCommit = "94084601bacdf9cc3764b5c73daaeccae6035fac";
constexpr const char* kSha256 = "ea918082b500a5d158e9d3aa39039df04cd42e25f5c02fe8f7e88e8e9365a977";
constexpr uint64_t kZipSize = 144051503ull;
constexpr const char* kZip = "assets/lafan/lafan1.zip";
constexpr const char* kNotice =
    "LaFAN1 dataset (Ubisoft La Forge), CC BY-NC-ND 4.0, used unmodified; adapted locally at run time.\n"
    "Source: https://github.com/ubisoft/ubisoft-laforge-animation-dataset (lafan1/lafan1.zip, the licence text: license.txt\n"
    "beside this file). Harvey, Yurick, Nowrouzezahrai, Pal: \"Robust Motion In-betweening\", ACM Transactions on Graphics\n"
    "39 (4), 2020. Vibe ships this zip exactly as published; the game retargets it to its own skeleton on the player's\n"
    "machine (into its cache folder) and never distributes the result.\n";
constexpr double kDownloadWait = 60.0;      // seconds start-up waits for a download before it goes on without it

enum Phase : int { kIdle, kFetching, kCooking, kReady, kFailed };

struct State {
    std::thread       th;
    std::atomic<int>  phase{kIdle};
    std::atomic<bool> cancel{false}, behind{false};      // behind: start-up went on without it
    std::mutex        m;
    float             share = 0.0f;
    std::string       words, result;
    std::string       base;
    bool              begun = false;
    ~State() { if (th.joinable()) { cancel.store(true); th.join(); } }
} g;

void set(float share, const std::string& w) { std::lock_guard<std::mutex> lk(g.m); g.share = share; g.words = w; }

uint64_t size_of(const char* p) { std::error_code ec; const auto n = fs::file_size(p, ec); return ec ? 0 : uint64_t(n); }

#ifdef _WIN32
std::wstring wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

// GET https://host/path into a file, the progress in g. False with a reason on any failure (no network, not 200, cancelled).
bool download(const std::string& host, const std::string& path, const std::string& file, uint64_t expect, bool show, std::string& why) {
    HINTERNET ses = WinHttpOpen(L"vibe-data/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) { why = "no internet access (WinHttpOpen)"; return false; }
    WinHttpSetTimeouts(ses, 10000, 10000, 15000, 30000);
    HINTERNET con = WinHttpConnect(ses, wide(host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", wide(path).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    bool ok = false;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, sz = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        if (status != 200) why = "the server answered " + std::to_string(status);
        else {
            std::ofstream out(fs::u8path(file), std::ios::binary | std::ios::trunc);
            std::vector<char> buf(1 << 16);
            uint64_t got = 0;
            ok = out.good();
            while (ok) {
                if (g.cancel.load()) { ok = false; why = "cancelled"; break; }
                DWORD avail = 0, n = 0;
                if (!WinHttpQueryDataAvailable(req, &avail)) { ok = false; why = "the connection broke"; break; }
                if (avail == 0) break;
                if (!WinHttpReadData(req, buf.data(), std::min<DWORD>(avail, DWORD(buf.size())), &n)) { ok = false; why = "the connection broke"; break; }
                out.write(buf.data(), n);
                got += n;
                if (show && expect) {
                    char w[96];
                    std::snprintf(w, sizeof(w), "downloading the motion capture (%.0f of %.0f MB)", double(got) / 1e6, double(expect) / 1e6);
                    set(float(double(got) / double(expect)), w);
                }
            }
            if (ok && !out.good()) { ok = false; why = "cannot write " + file; }
        }
    } else why = "no connection to " + host;
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return ok;
}

std::string sha256_hex(const std::string& file) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    std::string hex;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return hex;
    if (BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0) {
        std::ifstream f(fs::u8path(file), std::ios::binary);
        std::vector<char> buf(1 << 20);
        while (f) {
            f.read(buf.data(), std::streamsize(buf.size()));
            if (f.gcount() > 0) BCryptHashData(h, reinterpret_cast<PUCHAR>(buf.data()), ULONG(f.gcount()), 0);
        }
        unsigned char d[32];
        if (BCryptFinishHash(h, d, 32, 0) == 0)
            for (unsigned char c : d) { char x[3]; std::snprintf(x, sizeof(x), "%02x", c); hex += x; }
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return hex;
}
#endif

// The zip, the unmodified one, in place - downloaded when it is missing.
bool fetch(std::string& why) {
    if (size_of(kZip) == kZipSize) return true;
#ifdef _WIN32
    if (std::getenv("VIBE_NO_LAFAN_FETCH")) { why = "assets/lafan/lafan1.zip is missing (VIBE_NO_LAFAN_FETCH)"; return false; }
    g.phase.store(kFetching);
    set(0.0f, "downloading the motion capture");
    std::error_code ec;
    fs::create_directories("assets/lafan", ec);
    const std::string part = std::string(kZip) + ".part";
    const std::string media = std::string("/media/ubisoft/ubisoft-laforge-animation-dataset/") + kCommit + "/lafan1/lafan1.zip";
    if (!download("media.githubusercontent.com", media, part, kZipSize, true, why)) { fs::remove(part, ec); return false; }
    if (size_of(part.c_str()) != kZipSize) { why = "the download has the wrong size"; fs::remove(part, ec); return false; }
    set(1.0f, "checking the download");
    if (sha256_hex(part) != kSha256) { why = "the download does not match its SHA-256"; fs::remove(part, ec); return false; }
    fs::rename(part, kZip, ec);
    if (ec) { why = "cannot put the download in place: " + ec.message(); return false; }
    // its licence text and the notice line beside it (as tools/anim/lafan_fetch.sh writes them)
    std::string w2;
    download("raw.githubusercontent.com", std::string("/ubisoft/ubisoft-laforge-animation-dataset/") + kCommit + "/license.txt", "assets/lafan/license.txt", 0, false, w2);
    std::ofstream(fs::u8path("assets/lafan/NOTICE.txt"), std::ios::trunc) << kNotice;
    log::infof("[lafan] downloaded and checked assets/lafan/lafan1.zip (%.0f MB)", double(kZipSize) / 1e6);
    return true;
#else
    why = "assets/lafan/lafan1.zip is missing";
    return false;
#endif
}

void run() {
    using clock = std::chrono::steady_clock;
    std::string why;
    if (!fetch(why)) {
        log::warnf("[lafan] %s - the shipped animation database is used; tried again at the next start", why.c_str());
        g.phase.store(kFailed);
        return;
    }
    const uint64_t key = anim::offline::file_fingerprint(kZip) ^ (anim::offline::file_fingerprint(g.base) * 0x9E3779B97F4A7C15ull);
    char name[96];
    std::snprintf(name, sizeof(name), "anim/soldier_lafan_v%d_%016llx.qanim", anim::offline::kLafanCookVersion, static_cast<unsigned long long>(key));
    const std::string out = cache_path(name);
    std::error_code ec;
    if (fs::exists(fs::u8path(out), ec)) { { std::lock_guard<std::mutex> lk(g.m); g.result = out; } g.phase.store(kReady); return; }
    g.phase.store(kCooking);
    set(0.0f, "fitting the motion capture to our people");
    const auto t0 = clock::now();
    anim::AnimAsset base, cooked;
    if (!base.load(g.base.c_str(), &why)) { log::warnf("[lafan] %s: %s", g.base.c_str(), why.c_str()); g.phase.store(kFailed); return; }
    anim::offline::LafanStats st;
    const auto prog = [](float s, const char* w) { set(s, std::string("fitting the motion capture to our people: ") + w); };
    const auto lg = [](const std::string& s) { log::infof("[lafan] %s", s.c_str()); };
    // (behind the game: two threads, so the frame keeps its pace; at start-up: all cores)
    const int threads = g.behind.load() ? 2 : 0;
    if (!anim::offline::build_lafan_asset(base, kZip, cooked, st, prog, lg, &why, false, threads, &g.cancel)) {
        log::warnf("[lafan] the cook failed: %s - the shipped animation database is used", why.c_str());
        g.phase.store(kFailed);
        return;
    }
    fs::create_directories(fs::u8path(cache_path("anim")), ec);
    // (older cooks of other keys go: one file of ~60 MB is enough)
    for (const auto& e : fs::directory_iterator(fs::u8path(cache_path("anim")), ec))
        if (e.path().filename().string().rfind("soldier_lafan_", 0) == 0) fs::remove(e.path(), ec);
    const std::string tmp = out + ".tmp";
    if (!cooked.save(tmp.c_str(), &why)) { log::warnf("[lafan] cannot write %s: %s", tmp.c_str(), why.c_str()); g.phase.store(kFailed); return; }
    fs::rename(fs::u8path(tmp), fs::u8path(out), ec);
    if (ec) { log::warnf("[lafan] cannot write %s: %s", out.c_str(), ec.message().c_str()); g.phase.store(kFailed); return; }
    log::infof("[lafan] cooked %s in %.1f s (%d clips from %d takes)", out.c_str(),
               std::chrono::duration<double>(clock::now() - t0).count(), st.clips, st.takes);
    { std::lock_guard<std::mutex> lk(g.m); g.result = out; }
    g.phase.store(kReady);
}

}  // namespace

void begin(const std::string& base_asset) {
    if (g.begun) return;
    g.begun = true;
    if (std::getenv("VIBE_NO_LAFAN")) { g.phase.store(kFailed); return; }
    g.base = base_asset;
    g.th = std::thread([] {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
        run();
    });
}

std::string asset_for_start() {
    if (!g.begun || g.phase.load() == kFailed) return "";
    using clock = std::chrono::steady_clock;
    const auto t0 = clock::now();
    int last_pct = -1;
    std::string last_words;
    for (;;) {
        const int ph = g.phase.load();
        if (ph == kReady) { std::lock_guard<std::mutex> lk(g.m); return g.result; }
        if (ph == kFailed) return "";
        // A download that takes long is left to finish behind the game (it cooks too, for the next start); a cook is waited for.
        if (ph == kFetching && std::chrono::duration<double>(clock::now() - t0).count() > kDownloadWait) {
            g.behind.store(true);
            log::infof("[lafan] the download goes on behind the game; the shipped animation database is used this time");
            return "";
        }
        float share;
        std::string words;
        { std::lock_guard<std::mutex> lk(g.m); share = g.share; words = g.words; }
        const int pct = int(share * 100.0f);
        if (ph != kIdle && (pct != last_pct || words != last_words)) {
            char w[200];
            std::snprintf(w, sizeof(w), "Preparing animations: %s (%d %%)", words.c_str(), pct);
            loader::note(w);
            last_pct = pct;
            last_words = words;
        }
        loader::pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

void shutdown() {
    if (!g.th.joinable()) return;
    g.cancel.store(true);
    g.th.join();
}

}  // namespace vibe::lafan_prep
