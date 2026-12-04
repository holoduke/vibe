// Run-time texture cache: BC7 copies of the RGBA8 textures the game makes (see tex_cache.h).
#include "engine/tex_cache.h"
#include "engine/jobs.h"
#include "engine/cache_dir.h"

#include "engine/log.h"
#include "engine/tex_pack.h"

#include "bc7decomp.h"
#include "bc7enc.h"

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

namespace vibe::texcache {

namespace {

const std::string kDirStr = cache_path("tex");
const char* const kDir = kDirStr.c_str();

float g_to_lin[256];
std::once_flag g_init;
void init_once() {
    std::call_once(g_init, [] {
        for (int i = 0; i < 256; ++i) {
            const float s = float(i) / 255.0f;
            g_to_lin[i] = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
        }
        bc7enc_compress_block_init();
    });
}
uint8_t lin_to_srgb(float l) {
    l = std::clamp(l, 0.0f, 1.0f);
    const float s = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
    return uint8_t(std::lround(s * 255.0f));
}

// Half size, 2 x 2 average (the last row / column repeated on an odd side) - what the GPU's linear
// blit made (in linear light for an sRGB image).
void half(const std::vector<uint8_t>& s, int sw, int sh, std::vector<uint8_t>& d, int& dw, int& dh, bool srgb) {
    dw = std::max(1, sw / 2); dh = std::max(1, sh / 2);
    d.resize(size_t(dw) * dh * 4);
    for (int y = 0; y < dh; ++y)
        for (int x = 0; x < dw; ++x) {
            const int x0 = std::min(sw - 1, x * 2), x1 = std::min(sw - 1, x * 2 + 1);
            const int y0 = std::min(sh - 1, y * 2), y1 = std::min(sh - 1, y * 2 + 1);
            const uint8_t* p[4] = { &s[(size_t(y0) * sw + x0) * 4], &s[(size_t(y0) * sw + x1) * 4],
                                    &s[(size_t(y1) * sw + x0) * 4], &s[(size_t(y1) * sw + x1) * 4] };
            uint8_t* o = &d[(size_t(y) * dw + x) * 4];
            for (int c = 0; c < 4; ++c) {
                if (srgb && c < 3) o[c] = lin_to_srgb((g_to_lin[p[0][c]] + g_to_lin[p[1][c]] + g_to_lin[p[2][c]] + g_to_lin[p[3][c]]) * 0.25f);
                else o[c] = uint8_t((p[0][c] + p[1][c] + p[2][c] + p[3][c] + 2) / 4);
            }
        }
}

void encode_level(const uint8_t* px, int w, int h, const bc7enc_compress_block_params& prm, uint8_t* out, int threads) {
    const int bw = (w + 3) / 4, bh = (h + 3) / 4;
    std::atomic<int> next{ 0 };
    auto work = [&]() {
        for (int by; (by = next.fetch_add(1)) < bh;)
            for (int bx = 0; bx < bw; ++bx) {
                uint8_t blk[64];
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x) {
                        const int sx = std::min(w - 1, bx * 4 + x), sy = std::min(h - 1, by * 4 + y);
                        std::memcpy(&blk[(y * 4 + x) * 4], &px[(size_t(sy) * w + sx) * 4], 4);
                    }
                bc7enc_compress_block(&out[(size_t(by) * bw + bx) * 16], blk, &prm);
            }
    };
    const int nt = std::max(1, std::min(threads, bh));
    std::vector<std::thread> th;
    for (int i = 1; i < nt; ++i) th.emplace_back(work);
    work();
    for (auto& t : th) t.join();
}

double worst_channel_psnr(const uint8_t* px, int w, int h, const uint8_t* bc) {
    const int bw = (w + 3) / 4, bh = (h + 3) / 4;
    double se[4] = {}; size_t n = 0;
    for (int by = 0; by < bh; ++by)
        for (int bx = 0; bx < bw; ++bx) {
            bc7decomp::color_rgba d[16];
            bc7decomp::unpack_bc7(bc + (size_t(by) * bw + bx) * 16, d);
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) {
                    const int sx = bx * 4 + x, sy = by * 4 + y;
                    if (sx >= w || sy >= h) continue;
                    const uint8_t* s = &px[(size_t(sy) * w + sx) * 4];
                    for (int c = 0; c < 4; ++c) { const double e = double(s[c]) - double(d[y * 4 + x].m_comps[c]); se[c] += e * e; }
                    ++n;
                }
        }
    double worst = 99.0;
    for (double s : se) {
        const double mse = s / double(std::max<size_t>(1, n));
        worst = std::min(worst, mse <= 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse));
    }
    return worst;
}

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
std::string cache_path(const char* label, uint64_t h, const char* ext) {
    char hx[24];
    std::snprintf(hx, sizeof(hx), "%016llx", static_cast<unsigned long long>(h));
    return std::string(kDir) + "/" + label_stem(label) + "-" + hx + ext;
}

// ---- the background encoder ----
struct Job { std::string label, source; std::vector<uint8_t> px; int w = 0, h = 0; bool srgb = false; uint64_t hash = 0; bool rgba_only = false; };

// Every level as plain RGBA8 (what the GPU's blits made): the copy of a map BC7 keeps badly. It takes
// the same video memory as before, but its levels are on disk - no mip making at load, and it can be
// streamed by level (engine/tex_stream.h). Only for maps of 1024 or more a side.
constexpr int kRgbaCopyMinSide = 1024;
std::vector<uint8_t> rgba_mips(const unsigned char* rgba, int w, int h, bool srgb, uint32_t& mips) {
    init_once();
    mips = texpack::full_mip_count(uint32_t(w), uint32_t(h));
    std::vector<uint8_t> out(texpack::mip_offset(uint32_t(w), uint32_t(h), mips, texpack::kFormatRGBA8));
    std::vector<uint8_t> lvl(rgba, rgba + size_t(w) * h * 4), nxt;
    int lw = w, lh = h;
    for (uint32_t m = 0; m < mips; ++m) {
        if (m > 0) { int nw, nh; half(lvl, lw, lh, nxt, nw, nh, srgb); lvl.swap(nxt); lw = nw; lh = nh; }
        std::memcpy(out.data() + texpack::mip_offset(uint32_t(w), uint32_t(h), m, texpack::kFormatRGBA8), lvl.data(), lvl.size());
    }
    return out;
}
std::mutex g_mx;
std::condition_variable g_cv;
std::deque<Job> g_jobs;
size_t g_queued_bytes = 0;
bool g_worker_started = false;
constexpr size_t kMaxQueued = size_t(768) << 20;   // pixel copies waiting (RAM); beyond it, a later start

void run_job(Job& j) {
    const auto t0 = std::chrono::steady_clock::now();
    const int threads = std::max(1, int(std::thread::hardware_concurrency()) / 2);
    uint32_t mips = 0; double worst = 0.0;
    std::vector<uint8_t> data;
    if (!j.rgba_only) data = encode_bc7_mips(j.px.data(), j.w, j.h, j.srgb, mips, worst, threads);
    std::error_code ec;
    std::filesystem::create_directories(kDir, ec);
    const double lim = min_psnr_for(j.label.c_str(), j.srgb);
    bool rgba = j.rgba_only;
    if (!j.rgba_only && worst < lim) {
        std::FILE* f = std::fopen(cache_path(j.label.c_str(), j.hash, ".keep").c_str(), "wb");
        if (f) { std::fprintf(f, "%.2f\n", worst); std::fclose(f); }   // (its PSNR: a lower limit later tries again)
        log::infof("[tex-cache] %s %dx%d stays RGBA8 (BC7 %.1f dB < %.0f dB)", j.label.c_str(), j.w, j.h, worst, lim);
        if ((std::max)(j.w, j.h) < kRgbaCopyMinSide) return;
        rgba = true;
    }
    if (rgba) data = rgba_mips(j.px.data(), j.w, j.h, j.srgb, mips);
    texpack::Image img;
    img.width = uint32_t(j.w); img.height = uint32_t(j.h); img.mips = mips;
    img.format = rgba ? texpack::kFormatRGBA8 : texpack::kFormatBC7; img.flags = j.srgb ? texpack::kFlagSrgbMips : 0;
    img.data = std::move(data);
    // a file's copy goes next to it, keyed by its size and time (read before any decode)
    const bool by_file = !j.source.empty() && texpack::source_key(j.source, img.src_size, img.src_time);
    const std::string out = by_file ? texpack::packed_path(j.source) : cache_path(j.label.c_str(), j.hash, ".vtex"), tmp = out + ".tmp";
    if (!texpack::write(tmp, img)) return;
    std::filesystem::rename(tmp, out, ec);
    log::infof("[tex-cache] made %s %dx%d %s (%.1f dB) in %.1f s", j.label.c_str(), j.w, j.h, rgba ? "RGBA8 levels" : "BC7", worst,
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
        for (const auto& e : std::filesystem::directory_iterator(kDir, ec)) {
            const auto t = std::filesystem::last_write_time(e.path(), ec);
            if (!ec && now - t > std::chrono::hours(24 * 30)) std::filesystem::remove(e.path(), ec);
        }
    }
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> lk(g_mx);
            g_cv.wait(lk, [] { return !g_jobs.empty(); });
            j = std::move(g_jobs.front());
            g_jobs.pop_front();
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

double min_psnr_for(const char* label, bool srgb) {
    std::string l = label ? label : "";
    for (char& c : l) c = char(std::tolower(static_cast<unsigned char>(c)));
    for (const char* k : { "height", "displacement", "ssdm", "_disp", "depth" })
        if (l.find(k) != std::string::npos) return 46.0;
    return 35.0;   // (what the release packer keeps: tools/texpack --min-psnr)
}

std::vector<uint8_t> encode_bc7_mips(const unsigned char* rgba, int w, int h, bool srgb, uint32_t& mips,
                                     double& worst_psnr, int threads) {
    init_once();
    if (threads <= 0) threads = std::max(1, int(std::thread::hardware_concurrency()));
    bc7enc_compress_block_params prm;
    bc7enc_compress_block_params_init(&prm);
    if (!srgb) bc7enc_compress_block_params_init_linear_weights(&prm);
    prm.m_uber_level = 0;
    mips = texpack::full_mip_count(uint32_t(w), uint32_t(h));
    std::vector<uint8_t> out(texpack::mip_offset(uint32_t(w), uint32_t(h), mips));
    std::vector<uint8_t> lvl(rgba, rgba + size_t(w) * h * 4), nxt;
    int lw = w, lh = h;
    for (uint32_t m = 0; m < mips; ++m) {
        if (m > 0) { int nw, nh; half(lvl, lw, lh, nxt, nw, nh, srgb); lvl.swap(nxt); lw = nw; lh = nh; }
        uint8_t* dst = out.data() + texpack::mip_offset(uint32_t(w), uint32_t(h), m);
        encode_level(lvl.data(), lw, lh, prm, dst, threads);
        if (m == 0) worst_psnr = worst_channel_psnr(lvl.data(), lw, lh, dst);
    }
    return out;
}

bool find(const char* label, const unsigned char* rgba, int& w, int& h, bool srgb,
          std::vector<uint8_t>& data, int& mips, uint32_t& format, uint32_t max_dim, std::string* path_out) {
    if (!enabled() || w < 16 || h < 16) return false;
    static const bool log_it = std::getenv("VIBE_LOG_TEX_CACHE") != nullptr;
    const uint64_t hh = pixel_hash(rgba, size_t(w) * h * 4, w, h, srgb);
    texpack::Image img;
    if (!texpack::read(cache_path(label, hh, ".vtex"), img, max_dim)) {
        if (log_it) log::infof("[tex-cache] miss %s %dx%d", label, w, h);
        return false;
    }
    w = int(img.width); h = int(img.height);
    mips = int(img.mips); format = img.format;
    if (path_out) *path_out = cache_path(label, hh, ".vtex");
    data = std::move(img.data);
    {   // used: the 30-day clean-up keeps it
        std::error_code ec;
        std::filesystem::last_write_time(cache_path(label, hh, ".vtex"), std::filesystem::file_time_type::clock::now(), ec);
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
void keep_file_next_to(const char* source, const std::string& cache_file) {
    if (!source || !enabled() || !texpack::usable_packed(source).empty()) return;
    texpack::Image img;
    if (!texpack::read(cache_file, img)) return;
    keep_next_to(source, img.data, int(img.width), int(img.height), int(img.mips), (img.flags & texpack::kFlagSrgbMips) != 0, img.format);
}
void keep_next_to(const char* source, const std::vector<uint8_t>& data, int w, int h, int mips, bool srgb, uint32_t format) {
    if (!source || !enabled() || !texpack::usable_packed(source).empty()) return;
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
