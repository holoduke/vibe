// Run-time texture cache: BC7 copies of the RGBA8 textures the game makes (see tex_cache.h).
#include "engine/tex_cache.h"
#include "engine/jobs.h"
#include "engine/cache_dir.h"

#include "engine/log.h"
#include "engine/tex_pack.h"

#include "engine/tex_format.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>

namespace vibe::texcache {

namespace {

const std::string kDirStr = cache_path("tex");
const char* const kDir = kDirStr.c_str();

// 64-bit hash of the pixels (and size, kind): which cached copy belongs to them.
uint64_t pixel_hash(const unsigned char* px, size_t bytes, int w, int h, bool srgb) {
    uint64_t a = 0x9E3779B97F4A7C15ull ^ (uint64_t(w) << 32) ^ uint64_t(h) ^ (srgb ? 0x5555ull : 0ull), b = 0xC2B2AE3D27D4EB4Full;
    const size_t n8 = bytes / 8;
    for (size_t i = 0; i < n8; ++i) {
        uint64_t v;
        std::memcpy(&v, px + i * 8, 8);
        if (i & 1) { b ^= v; b *= 0x100000001B3ull; b = (b << 29) | (b >> 35); }
        else       { a ^= v; a *= 0xFF51AFD7ED558CCDull; a = (a << 31) | (a >> 33); }
    }
    for (size_t i = n8 * 8; i < bytes; ++i) a = (a ^ px[i]) * 0x100000001B3ull;
    uint64_t h64 = a ^ (b * 0x9E3779B97F4A7C15ull);
    h64 ^= h64 >> 33; h64 *= 0xFF51AFD7ED558CCDull; h64 ^= h64 >> 33;
    return h64;
}

std::string label_stem(const char* label) {
    std::string s = label ? label : "tex";
    for (char& c : s)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '.') c = '_';
    if (s.size() > 72) s = s.substr(s.size() - 72);
    return s;
}
// The copy's file. THE COOK'S VERSION IS IN THE NAME (2026-12-05, "-v<texpack::kCookVersion>": the format is chosen by
// engine/tex_format.h): a build from before never sees these files and this one never takes an older
// cook's for its own. old_path is where such a copy lies: it is used once more (a texture is never
// RGBA8 for a run because the rule changed) while its new copy is made.
std::string cache_path(const char* label, uint64_t h, const char* ext) {
    char hx[24];
    std::snprintf(hx, sizeof(hx), "%016llx", static_cast<unsigned long long>(h));
    return std::string(kDir) + "/" + label_stem(label) + "-" + hx + "-v" + std::to_string(texpack::kCookVersion) + ext;
}
std::string old_path(const char* label, uint64_t h) {
    char hx[24];
    std::snprintf(hx, sizeof(hx), "%016llx", static_cast<unsigned long long>(h));
    return std::string(kDir) + "/" + label_stem(label) + "-" + hx + ".vtex";
}

// ---- the background encoder ----
struct Job {
    std::string label, source; std::vector<uint8_t> px; int w = 0, h = 0; bool srgb = false; uint64_t hash = 0; bool rgba_only = false;
    FileDecoder decode = nullptr;      // recook_file: the pixels are read from `source` by the worker (w, h: the size wanted)
};

// Every level as plain RGBA8 (what the GPU's blits made): the copy of a map no block format keeps. It
// takes the same video memory as before, but its levels are on disk - no mip making at load, and it can
// be streamed by level (engine/tex_stream.h). Only for maps of 1024 or more a side.
constexpr int kRgbaCopyMinSide = 1024;
std::vector<uint8_t> rgba_mips(const unsigned char* rgba, int w, int h, bool srgb, uint32_t& mips) {
    texfmt::Quality none;
    return texfmt::encode_mips(rgba, w, h, srgb, texpack::kFormatRGBA8, mips, none);
}
std::mutex g_mx;
std::condition_variable g_cv;
std::deque<Job> g_jobs;
size_t g_queued_bytes = 0;
bool g_worker_started = false;
constexpr size_t kMaxQueued = size_t(768) << 20;   // pixel copies waiting (RAM); beyond it, a later start

// VIBE_NO_VTEX_WRITE=1: a file texture's copy is kept in the cache folder like any other, never written
// next to its source (a test with VIBE_CACHE_DIR then leaves the tree's own packed files alone).
bool next_to_source() {
    static const bool on = std::getenv("VIBE_NO_VTEX_WRITE") == nullptr;      // VIBE_NO_VTEX_WRITE=1: no <source>.vtex is written next to a texture file (its copy goes to the cache folder)
    return on;
}

void run_job(Job& j) {
    const auto t0 = std::chrono::steady_clock::now();
    const int threads = std::max(1, int(std::thread::hardware_concurrency()) / 2);
    uint32_t mips = 0; double worst = 0.0;
    std::vector<uint8_t> data;
    uint32_t format = texpack::kFormatRGBA8;
    if (!j.rgba_only) {
        // (the rule and its bars: engine/tex_format.h)
        texfmt::Cooked c = texfmt::cook(j.label.c_str(), j.px.data(), j.w, j.h, j.srgb, threads, 0, false);
        if (c.tried)
            log::infof("[tex-cache] %s %dx%d: %s refused (%.1f dB; smooth blocks %.0f %% at %.2f rms)", j.label.c_str(), j.w, j.h,
                       texfmt::format_name(c.tried), c.tried_q.worst, c.tried_q.smooth_share * 100.0, c.tried_q.smooth_rms);
        format = c.format; mips = c.mips; worst = c.q.worst; data = std::move(c.data);
    }
    std::error_code ec;
    std::filesystem::create_directories(kDir, ec);
    const double lim = min_psnr_for(j.label.c_str(), j.srgb);
    bool rgba = j.rgba_only;
    if (!j.rgba_only && format == texpack::kFormatRGBA8) {
        std::FILE* f = std::fopen(cache_path(j.label.c_str(), j.hash, ".keep").c_str(), "wb");
        if (f) { std::fprintf(f, "%.2f\n", worst); std::fclose(f); }   // (its PSNR: a lower limit later tries again)
        log::infof("[tex-cache] %s %dx%d stays RGBA8 (BC7 %.1f dB < %.0f dB)", j.label.c_str(), j.w, j.h, worst, lim);
        if ((std::max)(j.w, j.h) < kRgbaCopyMinSide) return;
        rgba = true;
    }
    if (rgba) data = rgba_mips(j.px.data(), j.w, j.h, j.srgb, mips);
    texpack::Image img;
    img.width = uint32_t(j.w); img.height = uint32_t(j.h); img.mips = mips;
    img.format = rgba ? texpack::kFormatRGBA8 : format; img.flags = j.srgb ? texpack::kFlagSrgbMips : 0;
    img.data = std::move(data);
    // a file's copy goes next to it, keyed by its size and time (read before any decode)
    const bool by_file = !j.source.empty() && next_to_source() && texpack::source_key(j.source, img.src_size, img.src_time);
    // (a file whose older copy this run may still be reading level by level - recook_file - gets its new
    //  copy beside it as <source>.next.vtex; the next start puts it in place: texpack::promote_next)
    const std::string out = by_file ? (j.decode ? texpack::packed_path(j.source + ".next") : texpack::packed_path(j.source)) : cache_path(j.label.c_str(), j.hash, ".vtex"), tmp = out + ".tmp";
    if (!texpack::write(tmp, img)) return;
    std::filesystem::rename(tmp, out, ec);
    log::infof("[tex-cache] made %s %dx%d %s (%.1f dB) in %.1f s", j.label.c_str(), j.w, j.h, rgba ? "RGBA8 levels" : texfmt::format_name(format), worst,
               std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
}

void worker() {
    jobs::LowPriority lp;      // (writing the cache never takes a core from the frame - jobs.h)
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
    {   // copies not used for 30 days go (their pixels are no longer made: an edited texture)
        std::error_code ec;
        const auto now = std::filesystem::file_time_type::clock::now();
        std::vector<std::filesystem::path> files;
        std::unordered_set<std::string> current;      // "<label>-<hash>" of this cook's copies and markers
        for (const auto& e : std::filesystem::directory_iterator(kDir, ec)) {
            files.push_back(e.path());
            NameParts n;
            if (parse_name(e.path().filename().string(), n) && n.cook == int(texpack::kCookVersion)) current.insert(n.base);
        }
        uint64_t freed = 0; int gone = 0;
        for (const auto& p : files) {
            const auto t = std::filesystem::last_write_time(p, ec);
            if (ec) continue;
            const double hours = std::chrono::duration<double, std::ratio<3600>>(now - t).count();
            NameParts n;
            bool go = hours > 24.0 * 30.0;
            // (an older cook's copies: tex_cache.h old_cook_copy_goes)
            if (!go && parse_name(p.filename().string(), n)) go = old_cook_copy_goes(n, int(texpack::kCookVersion), hours, current.count(n.base) != 0);
            if (!go) continue;
            const auto sz = std::filesystem::file_size(p, ec);
            if (std::filesystem::remove(p, ec)) { freed += ec ? 0 : sz; ++gone; }
        }
        if (gone) log::infof("[tex-cache] clean-up: %d old copies gone, %.0f MB", gone, double(freed) / 1e6);
    }
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> lk(g_mx);
            g_cv.wait(lk, [] { return !g_jobs.empty(); });
            j = std::move(g_jobs.front());
            g_jobs.pop_front();
        }
        if (j.decode) {      // (a file whose packed copy is of an older cook: read here, off the game's threads)
            int w = 0, h = 0;
            if (!j.decode(j.source, j.w, j.h, j.px, w, h) || j.px.size() != size_t(w) * size_t(h) * 4) continue;
            j.w = w; j.h = h;
            j.hash = pixel_hash(j.px.data(), j.px.size(), w, h, j.srgb);
            j.px.shrink_to_fit();
            run_job(j);
            continue;
        }
        run_job(j);
        std::lock_guard<std::mutex> lk(g_mx);
        g_queued_bytes -= j.px.size();
    }
}

}  // namespace

bool enabled() {
    static const bool on = std::getenv("VIBE_NO_TEX_CACHE") == nullptr;
    return on;
}

double min_psnr_for(const char* label, bool srgb) { return texfmt::min_psnr_for(label, srgb); }

std::vector<uint8_t> encode_bc7_mips(const unsigned char* rgba, int w, int h, bool srgb, uint32_t& mips,
                                     double& worst_psnr, int threads) {
    texfmt::Quality q;
    std::vector<uint8_t> out = texfmt::encode_mips(rgba, w, h, srgb, texpack::kFormatBC7, mips, q, threads);
    worst_psnr = q.worst;
    return out;
}

bool find(const char* label, const unsigned char* rgba, int& w, int& h, bool srgb,
          std::vector<uint8_t>& data, int& mips, uint32_t& format, uint32_t max_dim, std::string* path_out, bool* stale) {
    if (stale) *stale = false;
    if (!enabled() || w < 16 || h < 16) return false;
    static const bool log_it = std::getenv("VIBE_LOG_TEX_CACHE") != nullptr;
    const uint64_t hh = pixel_hash(rgba, size_t(w) * h * 4, w, h, srgb);
    texpack::Image img;
    std::string at = cache_path(label, hh, ".vtex");
    if (!texpack::read(at, img, max_dim)) {
        // (an older cook's copy: good for this run; the caller has its new one made)
        at = old_path(label, hh);
        if (!stale || !texpack::read(at, img, max_dim)) {
            if (log_it) log::infof("[tex-cache] miss %s %dx%d", label, w, h);
            return false;
        }
        *stale = true;
    }
    w = int(img.width); h = int(img.height);
    mips = int(img.mips); format = img.format;
    if (path_out) *path_out = at;
    data = std::move(img.data);
    if (!(stale && *stale)) {   // used: the 30-day clean-up keeps it (an older cook's copy is left to age)
        std::error_code ec;
        std::filesystem::last_write_time(at, std::filesystem::file_time_type::clock::now(), ec);
    }
    if (log_it) log::infof("[tex-cache] hit %s %dx%d", label, w, h);
    return true;
}

void schedule(const char* label, const unsigned char* rgba, int w, int h, bool srgb, const char* source) {
    if (!enabled() || w < 16 || h < 16) return;
    const size_t bytes = size_t(w) * h * 4;
    const uint64_t hh = pixel_hash(rgba, bytes, w, h, srgb);
    bool rgba_only = false;
    std::error_code ec;
    {   // keeps badly (the PSNR it had is in the marker): stays RGBA8 - unless the limit is lower now
        const std::string kp = cache_path(label, hh, ".keep");
        if (std::FILE* f = std::fopen(kp.c_str(), "rb")) {
            double was = 0.0;
            const bool known = std::fscanf(f, "%lf", &was) == 1;
            std::fclose(f);
            if (known && was < min_psnr_for(label, srgb)) {
                // (its plain levels, when they are not there yet: made once, without the encoder)
                if ((std::max)(w, h) < kRgbaCopyMinSide || std::filesystem::exists(cache_path(label, hh, ".vtex"), ec) ||
                    (source && !texpack::usable_packed(source).empty())) return;
                rgba_only = true;
            } else std::filesystem::remove(kp, ec);   // (an empty marker - an older build - is tried again)
        }
    }
    static const bool sync = std::getenv("VIBE_TEX_CACHE_SYNC") != nullptr;
    if (sync) {
        Job j;
        j.label = label ? label : "tex";
        if (source) j.source = source;
        j.px.assign(rgba, rgba + bytes);
        j.w = w; j.h = h; j.srgb = srgb; j.hash = hh;
        j.rgba_only = rgba_only;
        run_job(j);
        return;
    }
    std::lock_guard<std::mutex> lk(g_mx);
    if (g_queued_bytes + bytes > kMaxQueued) return;
    for (const Job& j : g_jobs) if (j.hash == hh) return;
    Job j;
    j.label = label ? label : "tex";
    if (source) j.source = source;
    j.px.assign(rgba, rgba + bytes);
    j.w = w; j.h = h; j.srgb = srgb; j.hash = hh;
    j.rgba_only = rgba_only;
    g_queued_bytes += bytes;
    g_jobs.push_back(std::move(j));
    if (!g_worker_started) { g_worker_started = true; std::thread(worker).detach(); }
    g_cv.notify_one();
}

}  // namespace vibe::texcache

namespace vibe::texcache {
bool writes_next_to_source() { return next_to_source(); }
void recook_file(const std::string& source, int w, int h, bool srgb, FileDecoder decode) {
    if (!enabled() || !decode || w < 16 || h < 16) return;
    std::lock_guard<std::mutex> lk(g_mx);
    static std::vector<std::string> asked;      // (once a run for a file)
    if (std::find(asked.begin(), asked.end(), source) != asked.end()) return;
    asked.push_back(source);
    Job j;
    j.label = source; j.source = source;
    j.w = w; j.h = h; j.srgb = srgb; j.decode = decode;
    g_jobs.push_back(std::move(j));
    if (!g_worker_started) { g_worker_started = true; std::thread(worker).detach(); }
    g_cv.notify_one();
}
void keep_file_next_to(const char* source, const std::string& cache_file) {
    if (!source || !enabled() || !next_to_source() || !texpack::usable_packed(source).empty()) return;
    texpack::Image img;
    if (!texpack::read(cache_file, img)) return;
    keep_next_to(source, img.data, int(img.width), int(img.height), int(img.mips), (img.flags & texpack::kFlagSrgbMips) != 0, img.format);
}
void keep_next_to(const char* source, const std::vector<uint8_t>& data, int w, int h, int mips, bool srgb, uint32_t format) {
    if (!source || !enabled() || !next_to_source() || !texpack::usable_packed(source).empty()) return;
    texpack::Image img;
    if (!texpack::source_key(source, img.src_size, img.src_time)) return;
    img.width = uint32_t(w); img.height = uint32_t(h); img.mips = uint32_t(mips);
    img.format = format; img.flags = srgb ? texpack::kFlagSrgbMips : 0;
    img.data = data;
    const std::string out = texpack::packed_path(source), tmp = out + ".tmp";
    std::error_code ec;
    if (texpack::write(tmp, img)) std::filesystem::rename(tmp, out, ec);
}
}  // namespace vibe::texcache
