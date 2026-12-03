// The loading screen's own threads (engine/loader.h; docs/ARCHITECTURE.md "The loading screen").
//
// Start-up is one long row of steps on the main thread, many of them seconds long (the graphics
// device, the vegetation, the textures). Whatever the main thread draws stands still for that
// long. So the loading screen is painted by a thread that does nothing else: it reads the
// pictures and paints the window with plain GDI, about 60 times a second, from the moment the
// window exists until the game's first frame is about to be presented. GDI because it needs
// nothing of the graphics device: the picture is there before Vulkan is, and no queue or
// swapchain is shared with the thread that is busy loading. (Vulkan presents nothing during
// start-up; once it does, GDI is off. The last picture painted is handed to the Vulkan side -
// last_frame() - which fades it away over the game's first frames: the same pixels, no cut.)
//
//   THE STILL     assets/loader/splash_panels.jpg cut to the window's shape, darker toward the
//                 foot, the wordmark (splash_logo.png) over it. In the window within a few
//                 hundredths of a second.
//   THE CLIPS     assets/loader/splash_clips.bin (tools/splash/make_splash.py): for each panel a
//                 short loop of the same scene, moving - JPEG frames at half the still's scale
//                 and the panel's shape as a mask. A second thread decodes them as they are
//                 needed (a few frames a clip in memory, never the whole loop); this thread
//                 blends the two frames round "now" (15 stored a second look fluid at 60), sets
//                 them into the panels through the masks and fades them in over the still once
//                 the first are decoded. A panel with several clips shows them in turn, one
//                 coming in over the other (panel_at). The clock is the wall clock: nothing here waits for the
//                 loading, and the loading waits for nothing here.
//   THE WORDS     what loader::shown_now() (loader_screen.cpp) says: the bar's value, the stage,
//                 the tip. The layout (struct Layout) is draw_loading()'s there - keep in step.
//
// The panels are set again only as often as it is cheap (their cost is measured: at most 40 % of
// this thread's time); the strip with the bar and the words is painted every time.
// On other systems the pictures are only read, and the Vulkan loader draws (loader::paints() false).
//
// Kept apart from loader_screen.cpp because of <windows.h>.
#include "engine/loader.h"
#include "engine/load_progress.h"
#include "engine/log.h"

#include <stb_image.h>      // declarations only - the implementation is in skybox.cpp's unit

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#endif

namespace vibe::loader {
namespace {

struct Picture { unsigned char* px = nullptr; int w = 0, h = 0; };

using Frame = std::shared_ptr<std::vector<uint8_t>>;      // RGB, fw x fh

struct Clip {
    int x = 0, y = 0, w = 0, h = 0;        // the panel's box in the still's pixels
    int fw = 0, fh = 0, frames = 0;
    float fps = 15.0f;
    std::vector<uint8_t> mask;             // fw x fh: the panel's shape
    std::vector<const uint8_t*> blob;      // the frames, JPEG
    std::vector<int> blob_size;
    // decoded frames (the decoding thread puts them in, the painting thread takes them)
    std::mutex m;
    static constexpr int kKept = 6;        // (two shown, two half a second ahead, room to turn over)
    Frame dec[kKept];
    int   dec_idx[kKept] = { -1, -1, -1, -1, -1, -1 };
    Frame get(int idx) {
        std::lock_guard<std::mutex> lk(m);
        for (int i = 0; i < kKept; ++i) if (dec_idx[i] == idx) return dec[i];
        return nullptr;
    }
};

struct Early {
    std::thread       thread, decoder;
    std::atomic<bool> stop{false};
    std::atomic<bool> read_done{false};
    std::atomic<bool> paints{false};
    std::atomic<double> first_paint{-1.0};
    std::atomic<int>  frames{0};
    std::atomic<double> longest_gap{0.0};
    std::atomic<double> clips_t0{-1.0};     // when the clips began to play (-1: not yet)
    std::atomic<double> clips_first{-1.0};  // ... as seconds since early_begin, for the log
    std::atomic<int>  scene_updates{0};
    Picture           pic[2];
    std::vector<uint8_t> clip_file;
    std::vector<std::unique_ptr<Clip>> clips;
    std::vector<std::vector<int>> panels;   // each panel's clips, in the order they take turns (clips with the same box)
    int               art_w = 0, art_h = 0;
    std::vector<uint32_t> last;             // the last picture painted (BGRA), for the fade
    int               last_w = 0, last_h = 0;
    void*             hwnd = nullptr;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    bool              started = false, ended = false;
};
Early g_early;

double seconds_now() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - g_early.t0).count(); }

const char* const kRoots[] = { "assets/loader/", "../assets/loader/", "../../assets/loader/" };   // (the working directory is the project's root, or build/ in some set-ups)

Picture read_picture(const char* name) {
    Picture p;
    for (const char* r : kRoots) {
        const std::string path = std::string(r) + name;
        int n = 0;
        p.px = stbi_load(path.c_str(), &p.w, &p.h, &n, 4);
        if (p.px) return p;
    }
    p.w = p.h = 0;
    return p;
}

// splash_clips.bin, all little-endian (written by tools/splash/make_splash.py write_clips):
//   "VIBECLP1", u32 art_w, art_h, count
//   per clip: i32 x, y, w, h, u32 fw, fh, frames, f32 fps, u32 mask_bytes, u32 frame_bytes[frames]
//   then per clip: the mask (grey JPEG, fw x fh), the frames (JPEG, fw x fh)
bool read_clips() {
    for (const char* r : kRoots) {
        std::ifstream f(std::string(r) + "splash_clips.bin", std::ios::binary);
        if (!f) continue;
        g_early.clip_file.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        break;
    }
    const std::vector<uint8_t>& d = g_early.clip_file;
    size_t pos = 0;
    auto u32 = [&](uint32_t& v) { if (pos + 4 > d.size()) return false; std::memcpy(&v, d.data() + pos, 4); pos += 4; return true; };
    if (d.size() < 20 || std::memcmp(d.data(), "VIBECLP1", 8) != 0) return false;
    pos = 8;
    uint32_t aw = 0, ah = 0, n = 0;
    if (!u32(aw) || !u32(ah) || !u32(n) || n > 16 || aw == 0 || ah == 0) return false;
    std::vector<std::unique_ptr<Clip>> clips;
    std::vector<uint32_t> mask_bytes;
    for (uint32_t c = 0; c < n; ++c) {
        auto cl = std::make_unique<Clip>();
        uint32_t v[9];
        for (uint32_t& x : v) if (!u32(x)) return false;
        cl->x = int(v[0]); cl->y = int(v[1]); cl->w = int(v[2]); cl->h = int(v[3]);
        cl->fw = int(v[4]); cl->fh = int(v[5]); cl->frames = int(v[6]);
        std::memcpy(&cl->fps, &v[7], 4);
        mask_bytes.push_back(v[8]);
        if (cl->w <= 0 || cl->h <= 0 || cl->fw <= 1 || cl->fh <= 1 || cl->fw > 4096 || cl->fh > 4096 || cl->frames < 2 || cl->frames > 4096 ||
            !(cl->fps > 0.5f && cl->fps < 121.0f)) return false;
        cl->blob_size.resize(size_t(cl->frames));
        for (int i = 0; i < cl->frames; ++i) { uint32_t s = 0; if (!u32(s)) return false; cl->blob_size[size_t(i)] = int(s); }
        clips.push_back(std::move(cl));
    }
    for (uint32_t c = 0; c < n; ++c) {
        Clip& cl = *clips[c];
        if (pos + mask_bytes[c] > d.size()) return false;
        int mw = 0, mh = 0, mn = 0;
        unsigned char* m = stbi_load_from_memory(d.data() + pos, int(mask_bytes[c]), &mw, &mh, &mn, 1);
        pos += mask_bytes[c];
        if (!m || mw != cl.fw || mh != cl.fh) { if (m) stbi_image_free(m); return false; }
        cl.mask.assign(m, m + size_t(mw) * size_t(mh));
        stbi_image_free(m);
        for (int i = 0; i < cl.frames; ++i) {
            if (pos + size_t(cl.blob_size[size_t(i)]) > d.size()) return false;
            cl.blob.push_back(d.data() + pos);
            pos += size_t(cl.blob_size[size_t(i)]);
        }
    }
    // Clips with the same box are one panel's: they take turns there, in the file's order.
    std::vector<std::vector<int>> panels;
    for (size_t c = 0; c < clips.size(); ++c) {
        size_t p = 0;
        for (; p < panels.size(); ++p) {
            const Clip& o = *clips[size_t(panels[p][0])];
            if (o.x == clips[c]->x && o.y == clips[c]->y && o.w == clips[c]->w && o.h == clips[c]->h &&
                o.fw == clips[c]->fw && o.fh == clips[c]->fh && o.frames == clips[c]->frames && o.fps == clips[c]->fps) break;
        }
        if (p == panels.size()) panels.emplace_back();
        panels[p].push_back(int(c));
    }
    g_early.art_w = int(aw); g_early.art_h = int(ah);
    g_early.clips = std::move(clips);
    g_early.panels = std::move(panels);
    return true;
}

// What a panel shows `t` seconds into the clips. Its clips take turns, one loop each: clip a at
// frame ka (toward ka + 1 by fa); during the last kTurn seconds of a turn the next clip b comes
// in over it (mix 0 .. 1), already running - so when the turn ends b is simply on. The panels'
// turns are staggered: they never all change at once. Every clip of a panel has the same length.
constexpr double kTurn = 0.8;
struct PanelNow { int a = -1, ka = 0; float fa = 0.0f; int b = -1, kb = 0; float fb = 0.0f; float mix = 0.0f; };
PanelNow panel_at(size_t panel, double t) {
    PanelNow n;
    const std::vector<int>& list = g_early.panels[panel];
    const Clip& c0 = *g_early.clips[size_t(list[0])];
    const double T = double(c0.frames) / double(c0.fps);
    auto frame = [&](double local, int& k, float& f) {
        const double x = std::fmod(std::max(local, 0.0), T) * double(c0.fps);
        const double fl = std::floor(x);
        k = int(fl) % c0.frames; f = float(x - fl);
    };
    if (list.size() < 2) { n.a = list[0]; frame(t, n.ka, n.fa); return n; }
    const double tp = std::max(t, 0.0) + T * double(panel) / double(g_early.panels.size());
    const double turn = std::floor(tp / T);
    const double u = tp - turn * T;
    const size_t i = size_t(std::fmod(turn, double(list.size())));
    n.a = list[i];
    // (the very first turn starts at the clip's first frame - the still's; later ones came in during the turn before)
    frame(turn < 0.5 ? u : u + kTurn, n.ka, n.fa);
    if (u > T - kTurn) {
        n.b = list[(i + 1) % list.size()];
        const double in = u - (T - kTurn);
        frame(in, n.kb, n.fb);
        n.mix = load_progress::smoothstep01(float(in / kTurn));
    }
    return n;
}

// Keeps the frames the panels show now, and those they will show in half a second, decoded.
void decoder_loop() {
    while (!g_early.stop.load(std::memory_order_acquire)) {
        const double t0 = g_early.clips_t0.load();
        const double t = t0 < 0.0 ? 0.0 : seconds_now() - t0;
        // what is wanted, most urgent first: [clip, frame]
        std::vector<std::pair<int, int>> want;
        size_t urgent = 0;
        for (int ahead = 0; ahead < 2; ++ahead) {
            for (size_t p = 0; p < g_early.panels.size(); ++p) {
                const PanelNow n = panel_at(p, t + 0.5 * ahead);
                const int frames = g_early.clips[size_t(n.a)]->frames;
                want.push_back({ n.a, n.ka }); want.push_back({ n.a, (n.ka + 1) % frames });
                if (n.b >= 0) { want.push_back({ n.b, n.kb }); want.push_back({ n.b, (n.kb + 1) % frames }); }
            }
            if (ahead == 0) urgent = want.size();
        }
        bool did = false, all_ready = true;
        for (size_t wi = 0; wi < want.size(); ++wi) {
            Clip& c = *g_early.clips[size_t(want[wi].first)];
            const int idx = want[wi].second;
            bool have = false;
            { std::lock_guard<std::mutex> lk(c.m); for (int i = 0; i < Clip::kKept; ++i) if (c.dec_idx[i] == idx) have = true; }
            if (have) continue;
            if (wi < urgent) all_ready = false;
            int w = 0, h = 0, ch = 0;
            unsigned char* px = stbi_load_from_memory(c.blob[size_t(idx)], c.blob_size[size_t(idx)], &w, &h, &ch, 3);
            did = true;
            if (px && w == c.fw && h == c.fh) {
                Frame fr = std::make_shared<std::vector<uint8_t>>(px, px + size_t(w) * size_t(h) * 3);
                // into an empty place, or that of the frame longest past - never one that is wanted
                std::lock_guard<std::mutex> lk(c.m);
                int best = -1, best_d = -1;
                for (int i = 0; i < Clip::kKept; ++i) {
                    bool wanted = false;
                    for (const auto& wv : want) if (wv.first == want[wi].first && wv.second == c.dec_idx[i]) wanted = true;
                    if (wanted) continue;
                    const int d = c.dec_idx[i] < 0 ? 1 << 30 : ((idx - c.dec_idx[i]) % c.frames + c.frames) % c.frames;
                    if (d > best_d) { best_d = d; best = i; }
                }
                if (best < 0) best = 0;
                c.dec[best] = fr; c.dec_idx[best] = idx;
            }
            if (px) stbi_image_free(px);
            break;                                        // (one decode a round: the clock is read again in between)
        }
        if (t0 < 0.0 && all_ready && !g_early.panels.empty()) {
            g_early.clips_t0.store(seconds_now());
            g_early.clips_first.store(seconds_now());
        }
        if (!did) std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
}

#ifdef _WIN32
// The numbers draw_loading() (loader_screen.cpp) lays the screen out with - keep in step.
struct Layout {
    int margin, bar_w, bar_h, bar_y, fs, fs_small, line_y;
    Layout(int W, int H) {
        margin = int(std::max(40.0f, float(W) / 18.0f));
        bar_w = W - 2 * margin;
        bar_h = int(std::max(5.0f, float(H) / 150.0f));
        bar_y = H - int(std::max(64.0f, float(H) / 9.0f));
        fs = int(std::clamp(float(H) / 36.0f, 15.0f, 44.0f));
        fs_small = int(float(fs) * 0.80f);
        line_y = bar_y - fs - int(std::max(10.0f, float(fs) * 0.45f));
    }
};

// What the window's size fixes: the still without and with its finish, the wordmark, each
// clip's place and tables. Made again when the size changes.
struct ClipMap {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;      // the window's pixels the panel's box covers
    std::vector<int32_t> sx, sy;              // 16.16 frame coordinates for each column / row
    std::vector<uint8_t> mask;                // the panel's shape at the window's scale
    std::vector<uint8_t> mix;                 // the two frames blended (RGB, fw x fh)
};
struct Screen {
    int W = 0, H = 0;
    std::vector<uint32_t> raw;                // the panels cut to the window (BGRA)
    std::vector<uint32_t> still;              // ... darker toward the foot, the wordmark on it
    std::vector<uint16_t> grade;              // per row: how much toward the foot's dark (0 .. 256)
    int lx = 0, ly = 0, lw = 0, lh = 0;       // the wordmark's place
    std::vector<uint32_t> logo;               // premultiplied BGR + alpha in the top byte
    std::vector<ClipMap> maps;
};

inline uint32_t grade_px(uint32_t d, uint32_t a) {
    const uint32_t r = (((d >> 16) & 255) * (256 - a) + 6 * a) >> 8;
    const uint32_t g = (((d >> 8) & 255) * (256 - a) + 7 * a) >> 8;
    const uint32_t b = ((d & 255) * (256 - a) + 10 * a) >> 8;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}
inline uint32_t logo_over(uint32_t d, uint32_t s) {
    const uint32_t a = s >> 24;
    if (!a) return d;
    const uint32_t r = std::min(255u, ((s >> 16) & 255) + ((d >> 16) & 255) * (255 - a) / 255);
    const uint32_t g = std::min(255u, ((s >> 8) & 255) + ((d >> 8) & 255) * (255 - a) / 255);
    const uint32_t b = std::min(255u, (s & 255) + (d & 255) * (255 - a) / 255);
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

void make_screen(Screen& S, int W, int H, bool first_start) {
    S.W = W; S.H = H;
    const Picture& bg = g_early.pic[0];
    const Picture& logo = g_early.pic[1];
    S.raw.assign(size_t(W) * size_t(H), 0xFF0C0D12u);
    load_progress::Cover c{ 0.0f, 0.0f, 1.0f, 1.0f };
    if (bg.px) {
        c = load_progress::cover_fit(float(bg.w), float(bg.h), float(W), float(H));
        // (the picture is larger than most windows: each pixel is the mean of the block it covers)
        const float step_x = (c.u1 - c.u0) * float(bg.w) / float(W), step_y = (c.v1 - c.v0) * float(bg.h) / float(H);
        const int nx = std::clamp(int(step_x + 0.5f), 1, 4), ny = std::clamp(int(step_y + 0.5f), 1, 4);
        for (int y = 0; y < H; ++y) {
            const int sy0 = int((c.v0 * float(bg.h)) + float(y) * step_y);
            uint32_t* dst = S.raw.data() + size_t(y) * size_t(W);
            for (int x = 0; x < W; ++x) {
                const int sx0 = int((c.u0 * float(bg.w)) + float(x) * step_x);
                uint32_t r = 0, g = 0, b = 0;
                for (int j = 0; j < ny; ++j) {
                    const unsigned char* row = bg.px + size_t(std::min(sy0 + j, bg.h - 1)) * size_t(bg.w) * 4;
                    for (int i = 0; i < nx; ++i) {
                        const unsigned char* s = row + size_t(std::min(sx0 + i, bg.w - 1)) * 4;
                        r += s[0]; g += s[1]; b += s[2];
                    }
                }
                const uint32_t n = uint32_t(nx * ny);
                dst[x] = 0xFF000000u | ((r / n) << 16) | ((g / n) << 8) | (b / n);
            }
        }
    }
    // darker toward the foot, so the words read on any picture (0 at 58 % of the height, 86 % at the foot)
    S.grade.assign(size_t(H), 0);
    const int g0 = int(float(H) * 0.58f);
    for (int y = g0; y < H; ++y) S.grade[size_t(y)] = uint16_t(0.86f * 256.0f * float(y - g0) / float(std::max(H - g0, 1)));
    // the wordmark, at the window's scale
    S.logo.clear(); S.lw = S.lh = 0;
    if (logo.px) {
        const Layout L(W, H);
        const float asp = float(logo.w) / float(logo.h);
        S.lw = int(std::max(64.0f, std::min(float(W) * 0.34f, float(H) * 0.30f * asp)));
        S.lh = std::max(1, int(float(S.lw) / asp));
        const int room = first_start ? int(float(L.fs_small) * 1.9f) : int(float(L.fs) * 0.5f);
        S.lx = L.margin - S.lw / 24; S.ly = L.line_y - room - S.lh;
        S.logo.assign(size_t(S.lw) * size_t(S.lh), 0);
        const int nx = std::clamp(logo.w / S.lw, 1, 4), ny = std::clamp(logo.h / S.lh, 1, 4);
        for (int y = 0; y < S.lh; ++y) {
            const int sy0 = y * logo.h / S.lh;
            for (int x = 0; x < S.lw; ++x) {
                const int sx0 = x * logo.w / S.lw;
                uint32_t r = 0, g = 0, b = 0, a = 0;
                for (int j = 0; j < ny; ++j)
                    for (int i = 0; i < nx; ++i) {
                        const unsigned char* s = logo.px + (size_t(std::min(sy0 + j, logo.h - 1)) * size_t(logo.w) + size_t(std::min(sx0 + i, logo.w - 1))) * 4;
                        r += s[0] * s[3]; g += s[1] * s[3]; b += s[2] * s[3]; a += s[3];
                    }
                const uint32_t n = uint32_t(nx * ny) * 255u;
                S.logo[size_t(y) * size_t(S.lw) + size_t(x)] = ((a / uint32_t(nx * ny)) << 24) | ((r / n) << 16) | ((g / n) << 8) | (b / n);
            }
        }
    }
    // the still: the finish over the raw picture
    S.still = S.raw;
    for (int y = 0; y < H; ++y) {
        uint32_t* row = S.still.data() + size_t(y) * size_t(W);
        const uint32_t a = S.grade[size_t(y)];
        if (a) for (int x = 0; x < W; ++x) row[x] = grade_px(row[x], a);
        if (y >= S.ly && y < S.ly + S.lh)
            for (int x = std::max(S.lx, 0); x < std::min(S.lx + S.lw, W); ++x)
                row[x] = logo_over(row[x], S.logo[size_t(y - S.ly) * size_t(S.lw) + size_t(x - S.lx)]);
    }
    // the clips' places: the still's pixels -> the window's, as cover_fit cut it
    S.maps.clear();
    if (!bg.px || g_early.art_w <= 0) return;
    const float u_w = (c.u1 - c.u0) * float(g_early.art_w), v_h = (c.v1 - c.v0) * float(g_early.art_h);
    const float kx = float(W) / u_w, ky = float(H) / v_h;                 // window pixels per still pixel
    const float ox = c.u0 * float(g_early.art_w), oy = c.v0 * float(g_early.art_h);
    for (auto& cp : g_early.clips) {
        const Clip& cl = *cp;
        ClipMap m;
        m.x0 = std::clamp(int(std::floor((float(cl.x) - ox) * kx)), 0, W);
        m.x1 = std::clamp(int(std::ceil((float(cl.x + cl.w) - ox) * kx)), 0, W);
        m.y0 = std::clamp(int(std::floor((float(cl.y) - oy) * ky)), 0, H);
        m.y1 = std::clamp(int(std::ceil((float(cl.y + cl.h) - oy) * ky)), 0, H);
        const int mw = m.x1 - m.x0, mh = m.y1 - m.y0;
        if (mw > 0 && mh > 0) {
            const float fx = float(cl.fw) / float(cl.w), fy = float(cl.fh) / float(cl.h);     // frame pixels per still pixel
            m.sx.resize(size_t(mw)); m.sy.resize(size_t(mh));
            for (int x = 0; x < mw; ++x) {
                const float a = ((float(m.x0 + x) + 0.5f) / kx + ox - float(cl.x)) * fx - 0.5f;
                m.sx[size_t(x)] = int32_t(std::clamp(a, 0.0f, float(cl.fw - 1) - 0.001f) * 65536.0f);
            }
            for (int y = 0; y < mh; ++y) {
                const float a = ((float(m.y0 + y) + 0.5f) / ky + oy - float(cl.y)) * fy - 0.5f;
                m.sy[size_t(y)] = int32_t(std::clamp(a, 0.0f, float(cl.fh - 1) - 0.001f) * 65536.0f);
            }
            m.mask.resize(size_t(mw) * size_t(mh));
            for (int y = 0; y < mh; ++y) {
                const int iy = m.sy[size_t(y)] >> 16; const uint32_t wy = uint32_t(m.sy[size_t(y)] & 0xFFFF) >> 8;
                const uint8_t* r0 = cl.mask.data() + size_t(iy) * size_t(cl.fw);
                const uint8_t* r1 = r0 + cl.fw;
                for (int x = 0; x < mw; ++x) {
                    const int ix = m.sx[size_t(x)] >> 16; const uint32_t wx = uint32_t(m.sx[size_t(x)] & 0xFFFF) >> 8;
                    const uint32_t top = r0[ix] * (256 - wx) + r0[ix + 1] * wx, bot = r1[ix] * (256 - wx) + r1[ix + 1] * wx;
                    m.mask[size_t(y) * size_t(mw) + size_t(x)] = uint8_t((top * (256 - wy) + bot * wy) >> 16);
                }
            }
            m.mix.resize(size_t(cl.fw) * size_t(cl.fh) * 3);
        }
        S.maps.push_back(std::move(m));
    }
}

// One clip's rows y_from .. y_to of its box, into the scene (BGRA): the blended frame through the
// panel's mask over the raw still, then the finish (the dark toward the foot, the wordmark).
void set_clip_rows(const Screen& S, const Clip& cl, const ClipMap& m, uint32_t fade256, uint32_t* scene, int y_from, int y_to) {
    const int mw = m.x1 - m.x0;
    for (int y = y_from; y < y_to; ++y) {
        const int wy_ = m.y0 + y;
        const int iy = m.sy[size_t(y)] >> 16; const uint32_t fy = uint32_t(m.sy[size_t(y)] & 0xFFFF) >> 8;
        const uint8_t* r0 = m.mix.data() + size_t(iy) * size_t(cl.fw) * 3;
        const uint8_t* r1 = r0 + size_t(cl.fw) * 3;
        const uint8_t* mk = m.mask.data() + size_t(y) * size_t(mw);
        const uint32_t* raw = S.raw.data() + size_t(wy_) * size_t(S.W) + size_t(m.x0);
        uint32_t* dst = scene + size_t(wy_) * size_t(S.W) + size_t(m.x0);
        const uint32_t ga = S.grade[size_t(wy_)];
        const bool in_logo_rows = wy_ >= S.ly && wy_ < S.ly + S.lh;
        for (int x = 0; x < mw; ++x) {
            const uint32_t mv = mk[x];
            if (!mv) continue;                           // (another panel's, or a gutter: not this clip's to write)
            const int ix = m.sx[size_t(x)] >> 16; const uint32_t fx = uint32_t(m.sx[size_t(x)] & 0xFFFF) >> 8;
            const uint8_t* p0 = r0 + ix * 3; const uint8_t* p1 = r1 + ix * 3;
            const uint32_t w00 = (256 - fx) * (256 - fy), w10 = fx * (256 - fy), w01 = (256 - fx) * fy, w11 = fx * fy;
            const uint32_t cr = (p0[0] * w00 + p0[3] * w10 + p1[0] * w01 + p1[3] * w11) >> 16;
            const uint32_t cg = (p0[1] * w00 + p0[4] * w10 + p1[1] * w01 + p1[4] * w11) >> 16;
            const uint32_t cb = (p0[2] * w00 + p0[5] * w10 + p1[2] * w01 + p1[5] * w11) >> 16;
            const uint32_t a = (mv * fade256) >> 8;      // 0 .. 255
            const uint32_t d = raw[x];
            const uint32_t r = (((d >> 16) & 255) * (255 - a) + cr * a) / 255;
            const uint32_t g = (((d >> 8) & 255) * (255 - a) + cg * a) / 255;
            const uint32_t b = ((d & 255) * (255 - a) + cb * a) / 255;
            uint32_t px = 0xFF000000u | (r << 16) | (g << 8) | b;
            if (ga) px = grade_px(px, ga);
            if (in_logo_rows) {
                const int lx = m.x0 + x - S.lx;
                if (lx >= 0 && lx < S.lw) px = logo_over(px, S.logo[size_t(wy_ - S.ly) * size_t(S.lw) + size_t(lx)]);
            }
            dst[x] = px;
        }
    }
}

// All panels into the scene as they are `t` seconds in. False: nothing was ready to set.
bool set_clips(Screen& S, uint32_t* scene, double t, float fade) {
    struct Job { const Clip* cl; ClipMap* m; };
    std::vector<Job> jobs;
    std::vector<uint8_t> other;
    for (size_t p = 0; p < g_early.panels.size(); ++p) {
        const PanelNow n = panel_at(p, t);
        if (n.a < 0 || size_t(n.a) >= S.maps.size()) continue;
        // (the panel's clips share one box: the first one's tables and buffer serve them all)
        ClipMap& m = S.maps[size_t(g_early.panels[p][0])];
        if (m.mix.empty()) continue;
        auto blend = [](Clip& cl, int k, float a, uint8_t* o, size_t count) {
            Frame f0 = cl.get(k), f1 = cl.get((k + 1) % cl.frames);
            if (!f0 && !f1) return false;                // (the decoder is behind)
            if (!f0) { f0 = f1; a = 0.0f; }
            if (!f1) { f1 = f0; a = 0.0f; }
            const uint32_t wa = uint32_t(std::clamp(a, 0.0f, 1.0f) * 256.0f);
            const uint8_t* x = f0->data(); const uint8_t* y = f1->data();
            for (size_t j = 0; j < count; ++j) o[j] = uint8_t((x[j] * (256 - wa) + y[j] * wa) >> 8);
            return true;
        };
        Clip& ca = *g_early.clips[size_t(n.a)];
        const size_t count = m.mix.size();
        if (!blend(ca, n.ka, n.fa, m.mix.data(), count)) continue;       // (the panel keeps what it shows)
        if (n.b >= 0 && n.mix > 0.0f) {
            other.resize(count);
            if (blend(*g_early.clips[size_t(n.b)], n.kb, n.fb, other.data(), count)) {
                const uint32_t wb = uint32_t(std::clamp(n.mix, 0.0f, 1.0f) * 256.0f);
                uint8_t* o = m.mix.data();
                for (size_t j = 0; j < count; ++j) o[j] = uint8_t((o[j] * (256 - wb) + other[j] * wb) >> 8);
            }
        }
        jobs.push_back({ &ca, &m });
    }
    if (jobs.empty()) return false;
    const uint32_t fade256 = uint32_t(std::clamp(fade, 0.0f, 1.0f) * 256.0f);
    // A large window: the rows are shared out over a few threads (the painting must stay cheap).
    const int threads = S.W * S.H > 1600 * 900 ? 4 : 1;
    auto run = [&](int part) {
        for (const Job& j : jobs) {
            const int rows = j.m->y1 - j.m->y0;
            set_clip_rows(S, *j.cl, *j.m, fade256, scene, rows * part / threads, rows * (part + 1) / threads);
        }
    };
    if (threads == 1) run(0);
    else {
        std::thread th[3];
        for (int i = 0; i < 3; ++i) th[i] = std::thread(run, i + 1);
        run(0);
        for (std::thread& x : th) x.join();
    }
    return true;
}

struct Canvas {
    HDC dc = nullptr; HBITMAP bmp = nullptr; HGDIOBJ old = nullptr; uint32_t* bits = nullptr; int w = 0, h = 0;
    void make(HDC like, int W, int H) {
        drop();
        dc = CreateCompatibleDC(like);
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        void* p = nullptr;
        bmp = CreateDIBSection(like, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
        bits = static_cast<uint32_t*>(p);
        if (dc && bmp) old = SelectObject(dc, bmp);
        w = W; h = H;
    }
    bool ok() const { return dc && bmp && bits; }
    void drop() {
        if (dc && old) SelectObject(dc, old);
        if (bmp) DeleteObject(bmp);
        if (dc) DeleteDC(dc);
        dc = nullptr; bmp = nullptr; old = nullptr; bits = nullptr; w = h = 0;
    }
};

void paint_loop() {
    HWND hwnd = static_cast<HWND>(g_early.hwnd);
    Screen S;
    Canvas scene, back;                    // the picture (still + clips); what goes to the window
    bool scene_first = false;
    size_t scene_clips = 0;
    HFONT font = nullptr, font_small = nullptr;
    int font_px = 0;
    double last_paint = -1.0, last_full = -1.0, last_scene = -1.0, scene_cost = 0.0;
    while (!g_early.stop.load(std::memory_order_acquire)) {
        RECT rc{};
        if (!hwnd || !GetClientRect(hwnd, &rc)) break;
        const int W = rc.right - rc.left, H = rc.bottom - rc.top;
        if (W < 16 || H < 16) { Sleep(30); continue; }
        const Shown sh = shown_now();
        HDC dc = GetDC(hwnd);
        if (!dc) break;
        bool full = false;
        // (also made again when the clips have been read: their places are part of it)
        const size_t n_clips = g_early.read_done.load(std::memory_order_acquire) ? g_early.clips.size() : 0;
        if (W != scene.w || H != scene.h || sh.first_start != scene_first || n_clips != scene_clips) {
            if (W != scene.w || H != scene.h) { scene.make(dc, W, H); back.make(dc, W, H); }
            if (scene.ok()) {
                make_screen(S, W, H, sh.first_start);
                if (n_clips == 0) S.maps.clear();
                std::memcpy(scene.bits, S.still.data(), S.still.size() * 4);
            }
            scene_first = sh.first_start; scene_clips = n_clips;
            last_scene = -1.0;
            full = true;
        }
        double t = seconds_now();
        if (t - last_full > 0.5) full = true;
        if (scene.ok() && back.ok()) {
            // The clips, when they play and when it is their turn (at most 40 % of this thread's time).
            const double ct0 = g_early.clips_t0.load();
            if (ct0 >= 0.0 && !S.maps.empty() && t - last_scene >= std::max(1.0 / 61.0, scene_cost * 2.5)) {
                const double c0 = seconds_now();
                const float fade = load_progress::smoothstep01(float((t - ct0) / 0.7));       // in over the still
                if (set_clips(S, scene.bits, t - ct0, fade)) {
                    full = true;
                    g_early.scene_updates.fetch_add(1);
                }
                scene_cost = scene_cost * 0.8 + (seconds_now() - c0) * 0.2;
                last_scene = t;
            }
            const Layout L(W, H);
            if (!font || font_px != L.fs) {
                if (font) DeleteObject(font);
                if (font_small) DeleteObject(font_small);
                font_px = L.fs;
                font = CreateFontW(-L.fs, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Bahnschrift");
                font_small = CreateFontW(-L.fs_small, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                         CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Bahnschrift");
            }
            // The strip that always changes: from above the first-start note to the foot.
            const int strip_y = std::clamp(L.line_y - L.fs_small * 2, 0, H - 1);
            const int y_from = full ? 0 : strip_y;
            BitBlt(back.dc, 0, y_from, W, H - y_from, scene.dc, 0, y_from, SRCCOPY);
            auto fill = [&](int x, int y, int w, int h, COLORREF c) {
                if (w <= 0 || h <= 0) return;
                RECT r{ x, y, x + w, y + h };
                HBRUSH b = CreateSolidBrush(c);
                FillRect(back.dc, &r, b);
                DeleteObject(b);
            };
            auto text = [&](HFONT f, int x, int y, COLORREF c, const char* s, bool shadow, bool right) {
                wchar_t w[256];
                const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 256) - 1;
                if (n <= 0) return 0;
                HGDIOBJ of = SelectObject(back.dc, f);
                SIZE sz{};
                GetTextExtentPoint32W(back.dc, w, n, &sz);
                if (right) x -= sz.cx;
                SetBkMode(back.dc, TRANSPARENT);
                if (shadow) {
                    const int o = std::max(1, int(float(font_px) * 0.07f));
                    SetTextColor(back.dc, RGB(0, 0, 0));
                    TextOutW(back.dc, x + o, y + o, w, n);
                }
                SetTextColor(back.dc, c);
                TextOutW(back.dc, x, y, w, n);
                SelectObject(back.dc, of);
                return int(sz.cx);
            };
            if (sh.first_start)
                text(font_small, L.margin, L.line_y - int(float(L.fs_small) * 1.45f), RGB(255, 214, 150),
                     "First start: the game prepares its shaders for your graphics card. This happens only once.", true, false);
            text(font, L.margin, L.line_y, RGB(238, 238, 242), sh.words.c_str(), true, false);
            // the bar
            fill(L.margin - 1, L.bar_y - 1, L.bar_w + 2, L.bar_h + 2, RGB(0, 0, 0));
            fill(L.margin, L.bar_y, L.bar_w, L.bar_h, RGB(52, 56, 64));
            if (sh.known) {
                char pct[16];
                std::snprintf(pct, sizeof(pct), "%d%%", int(std::clamp(sh.progress, 0.0f, 1.0f) * 100.0f + 0.5f));
                text(font, L.margin + L.bar_w, L.line_y, RGB(255, 168, 70), pct, true, true);
                const int fill_w = std::max(int(float(L.bar_w) * std::clamp(sh.progress, 0.0f, 1.0f)), L.bar_h);
                fill(L.margin, L.bar_y, fill_w, L.bar_h, RGB(255, 146, 44));
                // (a light that runs along the fill: it lives while the number stands still)
                const double ph = std::fmod(t * 0.45, 1.0);
                const int half = L.fs;
                const int cx = L.margin + int(double(fill_w + 4 * half) * ph) - 2 * half;
                const int a0 = std::max(L.margin, cx - half), a1 = std::min(L.margin + fill_w, cx + half);
                fill(a0, L.bar_y, a1 - a0, L.bar_h, RGB(255, 196, 120));
                const int b0 = std::max(L.margin, cx - half / 3), b1 = std::min(L.margin + fill_w, cx + half / 3);
                fill(b0, L.bar_y, b1 - b0, L.bar_h, RGB(255, 228, 176));
            } else {
                // how far along is not known: a light on the track
                const double ph = std::fmod(t * 0.55, 1.0);
                const int seg = L.bar_w / 6;
                const int sx = L.margin + int(double(L.bar_w + seg) * ph) - seg;
                const int x0 = std::max(sx, L.margin), x1 = std::min(sx + seg, L.margin + L.bar_w);
                fill(x0, L.bar_y, x1 - x0, L.bar_h, RGB(255, 146, 44));
            }
            // the tip under the bar, faded by mixing toward the dark ground it stands on
            if (sh.tip && sh.tip[0]) {
                const float ta = sh.tip_alpha;
                auto mix = [ta](int r, int g, int b) {
                    return RGB(int(14.0f + (float(r) - 14.0f) * ta), int(15.0f + (float(g) - 15.0f) * ta), int(19.0f + (float(b) - 19.0f) * ta));
                };
                const int ty = L.bar_y + L.bar_h + int(std::max(8.0f, float(L.fs) * 0.42f));
                const int lw = text(font_small, L.margin, ty, mix(40, 196, 200), "TIP", false, false);
                text(font_small, L.margin + lw + int(float(L.fs_small) * 0.7f), ty, mix(200, 204, 212), sh.tip, false, false);
            }
            BitBlt(dc, 0, y_from, W, H - y_from, back.dc, 0, y_from, SRCCOPY);
            const double done = seconds_now();
            if (g_early.first_paint.load() < 0.0) g_early.first_paint.store(done);
            if (last_paint >= 0.0 && done - last_paint > g_early.longest_gap.load()) g_early.longest_gap.store(done - last_paint);
            last_paint = done;
            if (full) last_full = done;
            g_early.frames.fetch_add(1);
        }
        ReleaseDC(hwnd, dc);
        // About 60 a second, in step with the desktop's own redraw (a display may run at 180: the
        // short wait first keeps this thread from painting that often - the cores are for loading).
        Sleep(9);
        if (FAILED(DwmFlush())) Sleep(6);
    }
    // What the window shows now goes to the Vulkan side for the fade (the strip of `back` is
    // always current; above it `back` may be a few frames behind `scene`: take the scene there).
    if (scene.ok() && back.ok()) {
        const Layout L(scene.w, scene.h);
        const int strip_y = std::clamp(L.line_y - L.fs_small * 2, 0, scene.h - 1);
        GdiFlush();
        g_early.last.assign(scene.bits, scene.bits + size_t(scene.w) * size_t(scene.h));
        std::memcpy(g_early.last.data() + size_t(strip_y) * size_t(scene.w), back.bits + size_t(strip_y) * size_t(scene.w),
                    size_t(scene.h - strip_y) * size_t(scene.w) * 4);
        g_early.last_w = scene.w; g_early.last_h = scene.h;
    }
    if (font) DeleteObject(font);
    if (font_small) DeleteObject(font_small);
    scene.drop(); back.drop();
}
#endif

void thread_body() {
    g_early.pic[0] = read_picture("splash_panels.jpg");
    g_early.pic[1] = read_picture("splash_logo.png");
#ifdef _WIN32
    if (g_early.paints.load()) {
        // The still is painted at once; the clips are read behind it (14 MB from the disk) and
        // decoded by a thread of their own. VIBE_LOADER_STILL=1: no clips.
        std::thread reader([] {
            if (!std::getenv("VIBE_LOADER_STILL") && read_clips())
                g_early.decoder = std::thread(decoder_loop);
            g_early.read_done.store(true, std::memory_order_release);
        });
        paint_loop();
        reader.join();
        if (g_early.decoder.joinable()) g_early.decoder.join();
        return;
    }
#endif
    g_early.read_done.store(true, std::memory_order_release);
}

}  // namespace

void early_begin(void* native_window) {
    if (g_early.started) return;
    g_early.started = true;
    g_early.hwnd = native_window;
    g_early.t0 = std::chrono::steady_clock::now();
#ifdef _WIN32
    // VIBE_LOADER_VULKAN=1: this thread only reads the pictures; the loading screen is drawn with
    // Vulkan from the main thread, between its steps (the way of every other system).
    g_early.paints.store(native_window != nullptr && !std::getenv("VIBE_LOADER_VULKAN"));
    // The main thread reads its messages only between two steps of start-up, and some steps take
    // seconds: Windows must not put its "not responding" ghost over the window meanwhile.
    if (g_early.paints.load()) DisableProcessWindowsGhosting();
#endif
    g_early.thread = std::thread(thread_body);
}

void early_end() {
    if (!g_early.started || g_early.ended) return;
    g_early.ended = true;
    g_early.stop.store(true, std::memory_order_release);
    if (g_early.thread.joinable()) g_early.thread.join();
}

bool paints() { return g_early.paints.load() && !g_early.ended; }
double anim_seconds() { return seconds_now(); }

const unsigned char* art_pixels(int which, int& w, int& h) {
    w = h = 0;
    if (!g_early.started || which < 0 || which > 1) return nullptr;
    // (the pictures are read first thing on the thread and not changed after; in the painting
    //  case this is asked only once the thread is over)
    while (!g_early.ended && !g_early.read_done.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    w = g_early.pic[which].w; h = g_early.pic[which].h;
    return g_early.pic[which].px;
}

const uint32_t* last_frame(int& w, int& h) {
    w = g_early.last_w; h = g_early.last_h;
    return g_early.ended && !g_early.last.empty() ? g_early.last.data() : nullptr;
}

void art_free() {
    if (!g_early.started) return;
    early_end();
    for (Picture& p : g_early.pic) { if (p.px) stbi_image_free(p.px); p = Picture{}; }
    g_early.clips.clear();
    g_early.panels.clear();
    std::vector<uint8_t>().swap(g_early.clip_file);
    std::vector<uint32_t>().swap(g_early.last);
    g_early.last_w = g_early.last_h = 0;
}

void paint_stats(PaintStats& s) {
    s.first_paint_s = g_early.first_paint.load();
    s.frames = g_early.frames.load();
    s.longest_gap_s = g_early.longest_gap.load();
    s.clips = int(g_early.clips.size());
    s.clips_first_s = g_early.clips_first.load();
    s.clip_updates = g_early.scene_updates.load();
}

}  // namespace vibe::loader
