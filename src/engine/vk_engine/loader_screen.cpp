// The loading screen (the frames drawn during start-up and the fade into the game) and the
// notice while the large shaders compile in the background. Split out of vk_engine.cpp.

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
// Pulled in here (not in vk_engine.h) so the unique_ptr<voxel::VoxelWorld>
// member's destructor can be generated in this TU where the type is
// complete. Forward-declared in the header to keep its include surface tight.
// Must be at file scope (NOT inside namespace vibe) so voxel_world.h's
// `namespace vibe::voxel` resolves to the same fully-qualified name as
// the forward decl in vk_engine.h.
#include "engine/voxel/voxel_world.h"

#include "engine/audio.h"
#include "engine/world_sound.h"

#include "engine/frustum.h"
#include "engine/loader.h"
#include "engine/load_progress.h"
#include "engine/gltf_loader.h"
#include "engine/log.h"
#include "engine/texture.h"
#include "engine/window.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"

#include <VkBootstrap.h>
#include <GLFW/glfw3.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>

// stb_image declarations only — implementation owned by skybox.cpp's TU.
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <typeinfo>

#ifndef VIBE_SHADER_DIR
#define VIBE_SHADER_DIR "shaders"
#endif

namespace vibe {

// ---------------------------------------------------------------------
// THE LOADING SCREEN (2026-12-03; docs/ARCHITECTURE.md "The loading screen").
//
//   WHAT IS SHOWN   two pictures made by tools/splash/make_splash.py from the game's own test
//                   shots: assets/loader/splash_panels.jpg (four inked panels, cut to the screen's
//                   shape from the middle) and splash_logo.png (the wordmark, placed by the
//                   screen so it is whole on a screen of any shape). Over them the stage in
//                   words, a percentage, the bar, a tip that changes every few seconds and - on a
//                   first start - the note that shaders are prepared once.
//   WHO DRAWS IT    While the game loads: a thread of its own (loader_early.cpp), with GDI, 60
//                   times a second whatever the main thread is busy with. It asks shown_now()
//                   here what to show. The main thread only reads the window's messages between
//                   its steps (loader::pump()).
//                   Over the game's first frames: draw_loading() below, with ImGui, fading away
//                   (loader_fade_draw_ in the game's ImGui frame) - no cut. Its layout and the
//                   thread's (struct Layout there) are the same numbers: change them together.
//                   VIBE_LOADER_VULKAN=1 (and any system that is not Windows): no painting thread;
//                   draw_loading() is presented from the main thread between its steps, 30 a
//                   second at most (with vertical sync a present sooner than a refresh after the
//                   last one waits for the display, and that wait would be start-up time). That is
//                   why init_imgui() runs before the first loading frame.
//   THE BAR         load_progress::Tracker (engine/load_progress.h): stages weighted by seconds.
//                   kStages holds measured seconds; after a start from a filled shader cache
//                   this machine's own are written to vibe_load_times.txt and used the next time.
//
// Hooks: VIBE_LOG_INIT=1 logs each stage's seconds; the "[loader] start-up" line (always) gives
// the whole time, when the first picture was in the window, the frames shown and the longest
// time without one. VIBE_TEST_LOADER_HOLD=1 keeps the screen over the game with made-up numbers
// (a first start at 62 %), for a picture with --screenshot. VIBE_LOADER_FPS=<n> the Vulkan
// loader's frame rate (30). VIBE_LOADER_FIRST=1 behaves as on a first start.
// ---------------------------------------------------------------------
namespace {

using Clock = std::chrono::steady_clock;

// (the order of loader::Stage; seconds as measured on 2026-12-03, RTX 4080, shader cache filled)
const load_progress::Stage kStages[loader::kStageCount] = {
    { "start",      "Starting the graphics card",               3.90f },
    { "landscape",  "Shaping the landscape",                    1.35f },
    { "places",     "Building roads and places",                1.75f },
    { "forests",    "Placing forests and rocks",                4.70f },
    { "textures",   "Loading textures",                         4.10f },
    { "light",      "Preparing light and shadow",               0.45f },
    { "shaders",    "Preparing shaders",                        0.10f },
    { "shadows",    "Baking shadows",                           0.08f },
    { "effects",    "Setting up water and effects",             0.05f },
    { "models",     "Loading aircraft and the last details",    0.15f },
    { "shaderwait", "Preparing shaders for your graphics card", 0.00f },
};

// (the keys are the defaults of window.cpp kActionInfo; a player who changed them knows)
const char* const kTips[] = {
    "T switches between first and third person.",
    "E gets you into a car or an aircraft, and out again.",
    "G is the vehicle's own function: the siren, the tipper's body.",
    "F12 takes a photo without the HUD. It lands in the screenshots folder.",
    "The rocket is launched from the control house at the pad. C rides along with it.",
    "V lets you fly. H brings you back to where you started.",
    "F is the flashlight. Nights away from the lamps are dark.",
    "1, 2 and 3 pick the laser, the airstrike and the rifle.",
    "Hold Shift to sprint. Ctrl crouches, and dives when you swim.",
    "The middle mouse button changes shoulder in third person.",
    "Traffic makes way for a siren.",
    "Esc opens the menu: graphics, sound, the controls and their keys.",
};
constexpr int kTipCount = int(sizeof(kTips) / sizeof(kTips[0]));
constexpr double kTipPeriod = 5.0;
constexpr float kFadeSeconds = 0.9f;
constexpr const char* kTimesPath = "vibe_load_times.txt";

struct LoaderState {
    load_progress::Tracker tr{ kStages, loader::kStageCount };
    VulkanEngine*   engine = nullptr;
    std::thread::id main_thread;
    bool            begun = false, finished = false, in_frame = false;
    Clock::time_point t0;                 // loader_begin_
    double          last_frame = -1.0;    // (seconds since t0)
    double          interval = 1.0 / 30.0;
    std::string     note;
    std::mutex      m;                    // the tracker and the note: the painting thread reads them (shown_now)
    double          last_poll = -1.0;
    // the pictures
    Texture2D       tex[2];
    VkSampler       sampler = VK_NULL_HANDLE;
    ImTextureID     id[2] = {};
    bool            art_tried = false;
    bool            painted = false;       // the loading thread paints (loader_early.cpp): Vulkan draws only the fade
    bool            fade_ready = false;
    int             fade_w = 0, fade_h = 0;
    bool            art_hdr = false;
    // the numbers for the log
    int             frames = 0;
    double          longest_gap = 0.0;
    int             longest_gap_stage = 0;
    double          first_frame_s = -1.0;  // since VulkanEngine::init() began
    Clock::time_point t_init = Clock::now();   // (the process's start, near enough)
    double          begin_s = 0.0;         // loader_begin_, seconds after that
    // a first start / the last start's counts
    bool            first_start = false;
    int             shaders_last = 0;
    int             tip_first = 0;
    // the fade into the game
    float           fade = -1.0f;          // seconds into the fade (-1: not started)
    int             after_fade_frames = 0;
    bool            hold = false;          // VIBE_TEST_LOADER_HOLD
    float           shown = 0.0f;
    double          anim_t = 0.0;
};
LoaderState g_ld;

double ld_now() { return std::chrono::duration<double>(Clock::now() - g_ld.t0).count(); }

std::string read_text(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// sRGB code value -> PQ code value at paper white (an HDR10 swapchain reads what is written as PQ).
uint8_t g_pq_lut[256];
float   g_pq_lut_paper = -1.0f;
void pq_lut_for(float paper) {
    if (g_pq_lut_paper == paper) return;
    g_pq_lut_paper = paper;
    for (int i = 0; i < 256; ++i) {
        const float c = float(i) / 255.0f;
        const float lin = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        const float lp = std::pow(lin * paper / 10000.0f, 0.1593017578125f);
        const float pq = std::pow((0.8359375f + 18.8515625f * lp) / (1.0f + 18.6875f * lp), 78.84375f);
        g_pq_lut[i] = static_cast<uint8_t>(std::clamp(pq * 255.0f + 0.5f, 0.0f, 255.0f));
    }
}

// The whole screen, into a draw list. alpha 1: the loading screen; less: fading over the game.
void draw_loading(ImDrawList* dl, ImVec2 disp, ImFont* font, float alpha, float progress,
                  const char* words, bool first_start, double t, float zoom = 1.0f) {
    const float W = disp.x, H = disp.y;
    if (W < 8.0f || H < 8.0f) return;
    auto col = [alpha](int r, int g, int b, float a = 1.0f) {
        return IM_COL32(r, g, b, int(std::clamp(255.0f * a * alpha, 0.0f, 255.0f)));
    };
    dl->AddRectFilled(ImVec2(0, 0), disp, col(12, 13, 18));
    // (still while loading - the painting thread's GDI copy of this screen cannot move a picture
    //  by less than a pixel; while it fades over the game it comes a little closer: `zoom`)
    const float pan_x = 0.0f, pan_y = 0.0f;
    if (g_ld.id[0]) {
        const load_progress::Cover c = load_progress::cover_fit(float(g_ld.tex[0].width), float(g_ld.tex[0].height), W, H,
                                                                 zoom, pan_x, pan_y);
        dl->AddImage(g_ld.id[0], ImVec2(0, 0), disp, ImVec2(c.u0, c.v0), ImVec2(c.u1, c.v1), col(255, 255, 255));
    }
    // Darker toward the foot, so the words read on any picture.
    dl->AddRectFilledMultiColor(ImVec2(0, H * 0.58f), ImVec2(W, H), col(6, 7, 10, 0.0f), col(6, 7, 10, 0.0f),
                                col(6, 7, 10, 0.86f), col(6, 7, 10, 0.86f));

    const float margin = std::max(40.0f, W / 18.0f);
    const float bar_w = W - 2.0f * margin;
    const float bar_h = std::max(5.0f, H / 150.0f);
    const float bar_y = H - std::max(64.0f, H / 9.0f);
    const float fs = std::clamp(H / 36.0f, 15.0f, 44.0f);         // the stage line
    const float fs_small = fs * 0.80f;
    auto text = [&](float x, float y, float size, ImU32 c, const char* s) {
        dl->AddText(font, size, ImVec2(x + std::max(1.0f, size * 0.07f), y + std::max(1.0f, size * 0.07f)), col(0, 0, 0, 0.85f), s);
        dl->AddText(font, size, ImVec2(x, y), c, s);
    };
    auto width = [&](float size, const char* s) {
        return (font ? font : ImGui::GetFont())->CalcTextSizeA(size, FLT_MAX, 0.0f, s).x;
    };
    const float line_y = bar_y - fs - std::max(10.0f, fs * 0.45f);

    // The title (wordmark + chapter line): centred, above the stage line; it moves a little against the panels.
    if (g_ld.id[1] && g_ld.tex[1].height > 0) {
        const float asp = float(g_ld.tex[1].width) / float(g_ld.tex[1].height);
        float lw = std::max(64.0f, std::min(W * 0.56f, H * 0.44f * asp));
        const float lh = lw / asp;
        const float room = first_start ? fs_small * 1.9f : fs * 0.5f;
        const float x0 = (W - lw) * 0.5f - pan_x * W * 0.0022f;
        const float y0 = line_y - room - lh - pan_y * H * 0.0022f;
        dl->AddImage(g_ld.id[1], ImVec2(x0, y0), ImVec2(x0 + lw, y0 + lh), ImVec2(0, 0), ImVec2(1, 1), col(255, 255, 255));
    }
    if (first_start)
        text(margin, line_y - fs_small * 1.45f, fs_small, col(255, 214, 150),
             "First start: the game prepares its shaders for your graphics card. This happens only once.");

    // Stage (left), percentage (right).
    text(margin, line_y, fs, col(238, 238, 242), words);
    char pct[16];
    std::snprintf(pct, sizeof(pct), "%d%%", int(std::clamp(progress, 0.0f, 1.0f) * 100.0f + 0.5f));
    text(margin + bar_w - width(fs, pct), line_y, fs, col(255, 168, 70), pct);

    // The bar: track, fill, a light that runs along the fill (it lives while a number stands still).
    const float rad = bar_h * 0.5f;
    dl->AddRectFilled(ImVec2(margin - 1.5f, bar_y - 1.5f), ImVec2(margin + bar_w + 1.5f, bar_y + bar_h + 1.5f), col(0, 0, 0, 0.75f), rad + 1.5f);
    dl->AddRectFilled(ImVec2(margin, bar_y), ImVec2(margin + bar_w, bar_y + bar_h), col(52, 56, 64, 0.95f), rad);
    const float fill = bar_w * std::clamp(progress, 0.0f, 1.0f);
    if (fill > 1.0f) {
        const float fx1 = margin + std::max(fill, bar_h);
        dl->AddRectFilled(ImVec2(margin, bar_y), ImVec2(fx1, bar_y + bar_h), col(255, 146, 44), rad);
        const float ph = float(std::fmod(t * 0.45, 1.0));
        const float cx = margin + (fx1 - margin + fs * 4.0f) * ph - fs * 2.0f;
        const float a0 = std::max(margin, cx - fs * 2.0f), a1 = std::min(fx1, cx + fs * 2.0f);
        if (a1 > a0) {
            const float mid = std::clamp(cx, a0, a1);
            dl->AddRectFilledMultiColor(ImVec2(a0, bar_y), ImVec2(mid, bar_y + bar_h), col(255, 236, 190, 0.0f), col(255, 236, 190, 0.75f),
                                        col(255, 236, 190, 0.75f), col(255, 236, 190, 0.0f));
            dl->AddRectFilledMultiColor(ImVec2(mid, bar_y), ImVec2(a1, bar_y + bar_h), col(255, 236, 190, 0.75f), col(255, 236, 190, 0.0f),
                                        col(255, 236, 190, 0.0f), col(255, 236, 190, 0.75f));
        }
    }

    // The tip under the bar.
    {
        const int ti = load_progress::tip_index(t, kTipCount, kTipPeriod, g_ld.tip_first);
        const float ta = load_progress::tip_alpha(t, kTipPeriod);
        const float ty = bar_y + bar_h + std::max(8.0f, fs * 0.42f);
        const float lw = width(fs_small, "TIP");
        dl->AddText(font, fs_small, ImVec2(margin, ty), col(40, 196, 200, ta), "TIP");
        dl->AddText(font, fs_small, ImVec2(margin + lw + fs_small * 0.7f, ty), col(214, 218, 226, 0.92f * ta), kTips[ti]);
    }
}

// What the stage line says now.
std::string stage_words() {
    const int s = std::max(g_ld.tr.stage(), 0);
    std::string w = g_ld.note.empty() ? kStages[s].words : g_ld.note;
    if (s == loader::kShaders && g_ld.note.empty()) {
        char b[64];
        const int n = vkpipe::shaders_loaded();
        if (g_ld.shaders_last >= n && g_ld.shaders_last > 0) std::snprintf(b, sizeof(b), "  %d / %d", n, g_ld.shaders_last);
        else std::snprintf(b, sizeof(b), "  %d", n);
        w += b;
    }
    return w;
}

}  // namespace

// What engine/loader.h promises.
struct LoaderAccess {
    static void pump() { if (g_ld.engine) g_ld.engine->loader_pump_(); }
    static void frame() { if (g_ld.engine) g_ld.engine->loader_frame_(); }
};

namespace loader {
void pump() {
    if (!g_ld.begun || g_ld.finished || g_ld.in_frame) return;
    if (std::this_thread::get_id() != g_ld.main_thread) return;
    LoaderAccess::pump();
}
void stage(Stage s) {
    if (!g_ld.begun || g_ld.finished || std::this_thread::get_id() != g_ld.main_thread) return;
    if (int(s) <= g_ld.tr.stage()) return;
    {
        std::lock_guard<std::mutex> lk(g_ld.m);
        g_ld.tr.begin(int(s), ld_now());
        g_ld.note.clear();
    }
    // (a frame at once: the new words are seen before the stage's first long step)
    if (!g_ld.in_frame) LoaderAccess::frame();
}
void note(const char* words) {
    if (!g_ld.begun || g_ld.finished || std::this_thread::get_id() != g_ld.main_thread) return;
    { std::lock_guard<std::mutex> lk(g_ld.m); g_ld.note = words ? words : ""; }
    pump();
}
Shown shown_now() {
    Shown sh;
    sh.words = "Starting the graphics card";
    const double t = anim_seconds();
    sh.tip = kTips[load_progress::tip_index(t, kTipCount, kTipPeriod, g_ld.tip_first)];
    sh.tip_alpha = load_progress::tip_alpha(t, kTipPeriod);
    std::lock_guard<std::mutex> lk(g_ld.m);
    if (!g_ld.begun) return sh;
    sh.known = true;
    sh.first_start = g_ld.first_start;
    if (g_ld.tr.stage() == loader::kShaders && g_ld.shaders_last > 0)
        g_ld.tr.set_share(float(vkpipe::shaders_loaded()) / float(g_ld.shaders_last));
    g_ld.shown = sh.progress = g_ld.tr.advance(ld_now());
    sh.words = g_ld.tr.done() ? std::string("Ready") : stage_words();
    return sh;
}
}  // namespace loader

void VulkanEngine::loader_begin_() {
    if (g_ld.begun) return;
    g_ld.engine = this;
    g_ld.main_thread = std::this_thread::get_id();
    g_ld.t0 = Clock::now();
    g_ld.begin_s = std::chrono::duration<double>(g_ld.t0 - g_ld.t_init).count();
    if (const char* e = std::getenv("VIBE_LOADER_FPS")) { const double f = std::atof(e); if (f >= 5.0 && f <= 240.0) g_ld.interval = 1.0 / f; }
    g_ld.hold = std::getenv("VIBE_TEST_LOADER_HOLD") != nullptr;
    g_ld.painted = loader::paints();
    // A first start: no shader cache to speak of. (Asked before init_pipeline_cache: a cache that it
    // then throws away as stale - made for other shaders - is not seen as a first start here.)
    {
        std::error_code ec;
        const uintmax_t sz = std::filesystem::file_size("vibe_pipeline.cache", ec);
        g_ld.first_start = ec || sz < (1u << 20) || std::getenv("VIBE_NO_PIPELINE_CACHE") || std::getenv("VIBE_LOADER_FIRST");
    }
    // This machine's own times, from its last start with a filled cache.
    const load_progress::Times last = load_progress::parse_times(read_text(kTimesPath), kStages, loader::kStageCount);
    g_ld.shaders_last = last.pipelines;
    std::vector<float> secs;
    if (last.complete()) secs = last.seconds;
    else for (const load_progress::Stage& s : kStages) secs.push_back(s.seconds);
    if (g_ld.first_start) {
        // (every shader is compiled: those stages take several times as long, and the lite terrain
        //  shader may be waited for at the end)
        secs[loader::kShaders] = std::max(secs[loader::kShaders] * 6.0f, 8.0f);
        secs[loader::kEffects] = std::max(secs[loader::kEffects] * 3.0f, 2.0f);
        secs[loader::kModels] = std::max(secs[loader::kModels] * 3.0f, 2.0f);
        secs[loader::kShaderWait] = 6.0f;
    } else {
        secs[loader::kShaderWait] = 0.0f;
    }
    { std::lock_guard<std::mutex> lk(g_ld.m); g_ld.tr.set_seconds(secs); }
    g_ld.tip_first = int(std::chrono::system_clock::now().time_since_epoch().count() / 10000000) % kTipCount;
    {
        std::lock_guard<std::mutex> lk(g_ld.m);
        g_ld.tr.begin(loader::kStart, 0.0);
        g_ld.begun = true;
    }
    loader_frame_();
}

void VulkanEngine::ensure_loader_bg_loaded_() { loader_upload_art_(); }

void VulkanEngine::loader_upload_art_() {
    if (g_ld.painted) return;              // (the fade then shows the thread's last picture: loader_fade_draw_)
    const bool again = g_ld.art_tried && g_ld.art_hdr != hdr_active_;
    if (g_ld.art_tried && !again) return;
    if (!imgui_initialized_ || !device_) return;
    g_ld.art_tried = true;
    g_ld.art_hdr = hdr_active_;
    if (!g_ld.sampler) {
        VkSamplerCreateInfo sci{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        if (vkCreateSampler(device_, &sci, nullptr, &g_ld.sampler) != VK_SUCCESS) { g_ld.sampler = VK_NULL_HANDLE; return; }
    }
    if (again) {
        // (the old ones may be in a frame still on its way)
        vkDeviceWaitIdle(device_);
        for (int i = 0; i < 2; ++i) {
            if (g_ld.id[i]) ImGui_ImplVulkan_RemoveTexture(reinterpret_cast<VkDescriptorSet>(static_cast<uintptr_t>(g_ld.id[i])));
            g_ld.id[i] = ImTextureID{};
            if (g_ld.tex[i].ok) destroy_texture_2d(device_, allocator_, g_ld.tex[i]);
        }
    }
    pq_lut_for(std::max(80.0f, rt_.hdr_paper_nits));
    static const char* const kNames[2] = { "loader/splash_panels", "loader/splash_logo" };
    for (int i = 0; i < 2; ++i) {
        int w = 0, h = 0;
        const unsigned char* px = loader::art_pixels(i, w, h);
        if (!px || w <= 0 || h <= 0) {
            log::warnf("[loader] assets/loader/%s missing: the loading screen goes without it", i == 0 ? "splash_panels.jpg" : "splash_logo.png");
            continue;
        }
        std::vector<unsigned char> pq;
        if (hdr_active_) {
            // An HDR10 swapchain takes what is written as PQ: the picture's colours are re-coded
            // here, once (the vertex colours are in the frame, as the game's UI pass does).
            pq.assign(px, px + size_t(w) * size_t(h) * 4);
            for (size_t k = 0; k < pq.size(); k += 4) { pq[k] = g_pq_lut[pq[k]]; pq[k + 1] = g_pq_lut[pq[k + 1]]; pq[k + 2] = g_pq_lut[pq[k + 2]]; }
            px = pq.data();
        }
        // (UNORM: ImGui's pipeline writes colours as they are, as for the HUD's icons)
        g_ld.tex[i] = upload_texture_from_pixels(device_, allocator_, graphics_queue_, graphics_queue_family_,
                                                 px, w, h, VK_FORMAT_R8G8B8A8_UNORM, kNames[i], /*compress=*/false);
        if (g_ld.tex[i].ok)
            g_ld.id[i] = static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(
                ImGui_ImplVulkan_AddTexture(g_ld.sampler, g_ld.tex[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)));
    }
    // (inside an upload batch an upload is only queued: the next frame samples these)
    texture_upload_batch_sync(device_, allocator_, graphics_queue_);
}

void VulkanEngine::destroy_loader_bg_() {
    for (int i = 0; i < 2; ++i) {
        g_ld.id[i] = ImTextureID{};          // (its descriptor set goes with ImGui's pool)
        if (g_ld.tex[i].ok) destroy_texture_2d(device_, allocator_, g_ld.tex[i]);
    }
    if (g_ld.sampler) { vkDestroySampler(device_, g_ld.sampler, nullptr); g_ld.sampler = VK_NULL_HANDLE; }
    g_ld.art_tried = false;                  // (the pictures as read are kept: freed when the fade is over)
}

void VulkanEngine::present_loader_frame(const char* label, float /*progress*/) {
    if (!g_ld.begun) loader_begin_();
    if (label) { std::lock_guard<std::mutex> lk(g_ld.m); g_ld.note = label; }
    loader_frame_();
}

void VulkanEngine::loader_pump_() {
    if (!g_ld.begun || g_ld.finished || g_ld.in_frame) return;
    if (loader::paints()) {
        // The screen is the painting thread's. Here only the window's messages, now and then.
        const double now = ld_now();
        if (now - g_ld.last_poll < 0.03) return;
        g_ld.last_poll = now;
        if (window_) window_->poll_events();
        return;
    }
    if (ld_now() - g_ld.last_frame < g_ld.interval) return;
    loader_frame_();
}

void VulkanEngine::loader_frame_() {
    if (!device_ || !swapchain_ || swapchain_images_.empty() || g_ld.in_frame || !g_ld.begun) return;
    if (loader::paints()) {                // (nothing is presented with Vulkan while the painting thread has the window)
        g_ld.last_poll = ld_now();
        if (window_) window_->poll_events();
        return;
    }
    g_ld.in_frame = true;
    struct Out { ~Out() { g_ld.in_frame = false; } } out_guard;

    // Pump GLFW so the OS doesn't mark the window as "not responding".
    if (window_) window_->poll_events();
    loader_upload_art_();

    const double now = ld_now();
    if (g_ld.last_frame >= 0.0 && now - g_ld.last_frame > g_ld.longest_gap) {
        g_ld.longest_gap = now - g_ld.last_frame;
        g_ld.longest_gap_stage = std::max(g_ld.tr.stage(), 0);
    }
    if (g_ld.first_frame_s < 0.0) g_ld.first_frame_s = std::chrono::duration<double>(Clock::now() - g_ld.t_init).count();
    ++g_ld.frames;
    const loader::Shown sh = loader::shown_now();
    g_ld.anim_t = loader::anim_seconds();

    // The picture, as ImGui draw data.
    ImDrawData* dd = nullptr;
    if (imgui_initialized_) {
        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        draw_loading(ImGui::GetForegroundDrawList(), ImGui::GetIO().DisplaySize, font_hud_, 1.0f, sh.progress,
                     sh.words.c_str(), sh.first_start, g_ld.anim_t);
        ImGui::Render();
        dd = ImGui::GetDrawData();
        if (dd && hdr_active_) {
            pq_lut_for(std::max(80.0f, rt_.hdr_paper_nits));
            for (int l = 0; l < dd->CmdListsCount; ++l)
                for (ImDrawVert& v : dd->CmdLists[l]->VtxBuffer) {
                    const ImU32 c = v.col;
                    v.col = (c & 0xFF000000u) | (ImU32(g_pq_lut[(c >> 16) & 0xFF]) << 16) | (ImU32(g_pq_lut[(c >> 8) & 0xFF]) << 8) | ImU32(g_pq_lut[c & 0xFF]);
                }
        }
    }

    auto& frame = current_frame();
    VIBE_VK_CHECK(vkWaitForFences(device_, 1, &frame.render_fence, VK_TRUE, UINT64_MAX), "loader: vkWaitForFences");

    uint32_t img_idx = 0;
    // Routes through FSR3 SwapChain proxy fns when active, plain Vulkan otherwise.
    VkResult acq = acquire_next_image(kAcquireTimeoutNs, frame.swapchain_semaphore, VK_NULL_HANDLE, &img_idx);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) { resize_requested_ = true; g_ld.last_frame = ld_now(); return; }
    if (swapchain_busy(acq, "loader acquire")) { g_ld.last_frame = ld_now(); return; }      // (no image in time: this loading frame is skipped)
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) VIBE_VK_CHECK(acq, "loader: vkAcquireNextImageKHR");

    VIBE_VK_CHECK(vkResetFences(device_, 1, &frame.render_fence), "loader: vkResetFences");
    VIBE_VK_CHECK(vkResetCommandBuffer(frame.command_buffer, 0), "loader: vkResetCommandBuffer");
    auto bi = vkinit::command_buffer_begin_info(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
    VIBE_VK_CHECK(vkBeginCommandBuffer(frame.command_buffer, &bi), "loader: vkBeginCommandBuffer");

    vkinit::transition_image_src_stage(frame.command_buffer, swapchain_images_[img_idx],
                                       VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                       VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);   // chains with the acquire wait
    VkClearValue clear_bg{};
    clear_bg.color = { { 0.047f, 0.051f, 0.071f, 1.0f } };      // the ink of the panels' gutters
    auto sw_color = vkinit::color_attachment_info(swapchain_views_[img_idx], &clear_bg, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingInfo ri{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .pNext = nullptr, .flags = 0,
        .renderArea = { {0, 0}, swapchain_extent_ },
        .layerCount = 1, .viewMask = 0,
        .colorAttachmentCount = 1, .pColorAttachments = &sw_color,
        .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
    };
    vkCmdBeginRendering(frame.command_buffer, &ri);
    if (dd) ImGui_ImplVulkan_RenderDrawData(dd, frame.command_buffer);
    vkCmdEndRendering(frame.command_buffer);
    vkinit::transition_image(frame.command_buffer, swapchain_images_[img_idx],
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    VIBE_VK_CHECK(vkEndCommandBuffer(frame.command_buffer), "loader: vkEndCommandBuffer");

    auto wait = vkinit::semaphore_submit_info(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, frame.swapchain_semaphore);
    auto signal = vkinit::semaphore_submit_info(VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT, render_semaphores_[img_idx]);
    auto cmd_info = vkinit::command_buffer_submit_info(frame.command_buffer);
    VkSubmitInfo2 submit{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .pNext = nullptr, .flags = 0,
        .waitSemaphoreInfoCount = 1, .pWaitSemaphoreInfos = &wait,
        .commandBufferInfoCount = 1, .pCommandBufferInfos = &cmd_info,
        .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &signal,
    };
    VIBE_VK_CHECK(vkQueueSubmit2(graphics_queue_, 1, &submit, frame.render_fence), "loader: vkQueueSubmit2");

    // Loader-frame present — same proxy-aware path as the gameplay one.
    VkResult pres = queue_present_image(img_idx, render_semaphores_[img_idx]);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) resize_requested_ = true;
    else if (swapchain_busy(pres, "loader present")) {}
    else if (pres != VK_SUCCESS) VIBE_VK_CHECK(pres, "loader: vkQueuePresentKHR");

    ++frame_number_;
    g_ld.last_frame = ld_now();
}

void VulkanEngine::loader_finish_() {
    if (!g_ld.begun || g_ld.finished) return;
    const double now = ld_now();
    { std::lock_guard<std::mutex> lk(g_ld.m); g_ld.tr.finish(now); }
    // (VIBE_LOADER_LINGER=<seconds>: the loading screen stays that long after the work is done - to watch the
    //  clips take their turns, VIBE_LOG_LOADER=1 names each; tests)
    if (const char* lg = std::getenv("VIBE_LOADER_LINGER"); lg && loader::paints()) {      // VIBE_LOADER_LINGER=<seconds>: the loading screen stays that long after the work is done (to watch the clips take turns)
        const double until = ld_now() + std::atof(lg);
        while (ld_now() < until) { loader::pump(); std::this_thread::sleep_for(std::chrono::milliseconds(8)); }
    }
    loader_upload_art_();                 // (again if the saved settings changed the swapchain's format)
    loader_frame_();
    g_ld.finished = true;
    loader::PaintStats ps;
    loader::paint_stats(ps);
    const int paint_frames = ps.frames;
    if (paint_frames > 0) { g_ld.frames = paint_frames; g_ld.longest_gap = ps.longest_gap_s; g_ld.first_frame_s = ps.first_paint_s; }
    if (ps.clips > 0)
        log::infof("[loader] %d clips: playing from %.2f s, %d of them shown during this start, %d with a picture that failed; the panels set %d times (%.0f a second)", ps.clips, ps.clips_first_s, ps.clips_shown, ps.clips_failed, ps.clip_updates,
                   ps.clips_first_s >= 0.0 ? double(ps.clip_updates) / std::max(loader::anim_seconds() - ps.clips_first_s, 0.1) : 0.0);
    const double total = std::chrono::duration<double>(Clock::now() - g_ld.t_init).count();
    const int shaders = vkpipe::shaders_loaded();
    log::infof("[loader] start-up %.2f s: first picture after %.2f s, %d frames (%s), longest time without one %.0f ms; %d shaders%s",
               total, g_ld.first_frame_s, g_ld.frames, paint_frames > 0 ? "painted by the loading thread" : "drawn between the steps",
               g_ld.longest_gap * 1000.0, shaders, g_ld.first_start ? "; a first start" : "");
    if (std::getenv("VIBE_LOG_INIT"))
        for (int i = 0; i < loader::kStageCount; ++i) log::infof("[loader] stage %-10s %6.2f s (expected %.2f)", kStages[i].id, g_ld.tr.measured(i), g_ld.tr.expected(i));
    // This machine's times for the next start - not a first start's: those are the compiler's.
    if (!g_ld.first_start) {
        std::ofstream f(kTimesPath, std::ios::binary | std::ios::trunc);
        if (f) f << load_progress::format_times(g_ld.tr, shaders);
    }
    g_ld.fade = 0.0f;
}

// Over the game's first frames: the same screen, fading away. In the game's ImGui frame.
void VulkanEngine::loader_fade_draw_() {
    if (!g_ld.finished || g_ld.fade < 0.0f) {
        return;
    }
    if (g_ld.fade >= kFadeSeconds && !g_ld.hold) {
        // Over. The pictures are freed a few frames later (the last frame that drew them is long done by then).
        if (++g_ld.after_fade_frames == 8) {
            for (int i = 0; i < 2; ++i) {
                if (g_ld.id[i]) ImGui_ImplVulkan_RemoveTexture(reinterpret_cast<VkDescriptorSet>(static_cast<uintptr_t>(g_ld.id[i])));
                g_ld.id[i] = ImTextureID{};
                if (g_ld.tex[i].ok) destroy_texture_2d(device_, allocator_, g_ld.tex[i]);
            }
            loader::art_free();
            g_ld.fade = -1.0f;
        }
        return;
    }
    loader::early_end();                   // (the painting thread leaves the window: this frame is the first Vulkan presents)
    if (g_ld.painted) {
        // The thread's last picture - panels in mid-motion, words, bar - as one texture: the very
        // pixels the window shows, fading away and coming a little closer.
        if (!g_ld.fade_ready) {
            g_ld.fade_ready = true;
            int w = 0, h = 0;
            const uint32_t* px = loader::last_frame(w, h);
            // VIBE_LOADER_SHOT=<file.ppm>: the painter's last picture, as the window showed it, to a file (pictures of the
            // loading screen with its clips - with VIBE_LOADER_LINGER, VIBE_LOADER_SEED; tools/splash/README.txt)
            if (const char* shot = std::getenv("VIBE_LOADER_SHOT"); shot && px && w > 0 && h > 0) {      // VIBE_LOADER_SHOT=<file.ppm>: the loading screen's last picture to a file
                if (std::FILE* f = std::fopen(shot, "wb")) {
                    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
                    std::vector<unsigned char> row(size_t(w) * 3);
                    for (int y = 0; y < h; ++y) {
                        for (int x = 0; x < w; ++x) {
                            const uint32_t c = px[size_t(y) * size_t(w) + size_t(x)];
                            row[size_t(x) * 3] = static_cast<unsigned char>((c >> 16) & 255);
                            row[size_t(x) * 3 + 1] = static_cast<unsigned char>((c >> 8) & 255);
                            row[size_t(x) * 3 + 2] = static_cast<unsigned char>(c & 255);
                        }
                        std::fwrite(row.data(), 1, row.size(), f);
                    }
                    std::fclose(f);
                    log::infof("[loader] the last picture (%d x %d) written to %s", w, h, shot);
                }
            }
            if (px && w > 0 && h > 0 && imgui_initialized_) {
                std::vector<unsigned char> rgba(size_t(w) * size_t(h) * 4);
                if (hdr_active_) pq_lut_for(std::max(80.0f, rt_.hdr_paper_nits));
                for (size_t i = 0, n = size_t(w) * size_t(h); i < n; ++i) {
                    const uint32_t c = px[i];
                    unsigned char r = static_cast<unsigned char>((c >> 16) & 255), g = static_cast<unsigned char>((c >> 8) & 255), b = static_cast<unsigned char>(c & 255);
                    if (hdr_active_) { r = g_pq_lut[r]; g = g_pq_lut[g]; b = g_pq_lut[b]; }     // (an HDR10 swapchain reads what is written as PQ)
                    rgba[i * 4] = r; rgba[i * 4 + 1] = g; rgba[i * 4 + 2] = b; rgba[i * 4 + 3] = 255;
                }
                if (!g_ld.sampler) {
                    VkSamplerCreateInfo sci{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
                    sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;
                    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
                    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                    sci.maxLod = VK_LOD_CLAMP_NONE;
                    if (vkCreateSampler(device_, &sci, nullptr, &g_ld.sampler) != VK_SUCCESS) g_ld.sampler = VK_NULL_HANDLE;
                }
                if (g_ld.sampler) {
                    g_ld.tex[0] = upload_texture_from_pixels(device_, allocator_, graphics_queue_, graphics_queue_family_,
                                                             rgba.data(), w, h, VK_FORMAT_R8G8B8A8_UNORM, "loader/last picture", /*compress=*/false);
                    texture_upload_batch_sync(device_, allocator_, graphics_queue_);
                    if (g_ld.tex[0].ok)
                        g_ld.id[0] = static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(
                            ImGui_ImplVulkan_AddTexture(g_ld.sampler, g_ld.tex[0].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)));
                }
                g_ld.fade_w = w; g_ld.fade_h = h;
            }
            if (!g_ld.id[0]) { g_ld.fade = kFadeSeconds; return; }          // (nothing to fade: the game is simply there)
        }
        const float dtp = std::min(ImGui::GetIO().DeltaTime, 0.05f);
        const float k = g_ld.fade / kFadeSeconds;
        const float a = 1.0f - load_progress::smoothstep01(k);
        const ImVec2 disp = ImGui::GetIO().DisplaySize;
        const load_progress::Cover c = load_progress::cover_fit(disp.x, disp.y, disp.x, disp.y, 1.0f + 0.04f * load_progress::ease_out_cubic(k));
        ImGui::GetForegroundDrawList()->AddImage(g_ld.id[0], ImVec2(0, 0), disp, ImVec2(c.u0, c.v0), ImVec2(c.u1, c.v1),
                                                 IM_COL32(255, 255, 255, int(std::clamp(a * 255.0f, 0.0f, 255.0f))));
        if (!g_ld.hold) g_ld.fade += dtp;          // (VIBE_TEST_LOADER_HOLD: the painter's last picture stays, for --screenshot)
        return;
    }
    // (the game's first frames can be long ones: a frame counts for 50 ms at most, so the fade is seen)
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.05f);
    g_ld.anim_t = loader::anim_seconds();
    float alpha = 1.0f, progress = 1.0f, zoom = 1.0f;
    std::string words = "Ready";
    bool first = g_ld.first_start;          // (the note stays to the end: the wordmark's place depends on it)
    if (g_ld.hold) {
        progress = 0.62f; first = true;
        words = "Preparing shaders  83 / 133";
    } else {
        // The first frame is drawn in full (the game under it has just appeared), then it goes.
        alpha = 1.0f - load_progress::smoothstep01(g_ld.fade / kFadeSeconds);
        zoom = 1.0f + 0.04f * load_progress::ease_out_cubic(g_ld.fade / kFadeSeconds);
        g_ld.fade += dt;
    }
    draw_loading(ImGui::GetForegroundDrawList(), ImGui::GetIO().DisplaySize, font_hud_, alpha, progress, words.c_str(), first, g_ld.anim_t, zoom);
}

// ---------------------------------------------------------------------
// The notice while the large pipelines compile in the background (vk_pipelines.cpp queue).
// Shown once a batch has run for over a second (builds that come from the pipeline cache finish
// long before), kept until the whole batch is done, then "ready" and a fade. Everything it says
// comes from vkpipe::compile_status(): the queue decides what is listed.
// VIBE_TEST_COMPILE_NOTICE=1 shows it with made-up numbers (a picture without a cold compile).
// ---------------------------------------------------------------------
namespace {
std::string compile_time_words(double s) {
    char b[64];
    if (s < 4.0) return "almost done";
    if (s < 60.0) { std::snprintf(b, sizeof(b), "about %d s left", int(std::ceil(s / 5.0) * 5.0)); return b; }
    const int t = int(std::ceil(s / 10.0) * 10.0);
    if (t % 60 == 0) std::snprintf(b, sizeof(b), "about %d min left", t / 60);
    else std::snprintf(b, sizeof(b), "about %d min %02d s left", t / 60, t % 60);
    return b;
}
}  // namespace

void draw_compile_notice() {
    static const bool fake = std::getenv("VIBE_TEST_COMPILE_NOTICE") != nullptr;
    vkpipe::CompileStatus st = vkpipe::compile_status();
    if (fake) {
        st.total = 5; st.done = 1; st.running = 1; st.active = true;
        st.current = "the landscape"; st.current_elapsed = 41.0; st.current_estimate = 124.0;
        st.remaining = 97.0; st.fraction = 0.38; st.batch_elapsed = 55.0;
    }
    static bool shown = false;
    static double done_at = -1.0;
    const double now = ImGui::GetTime();
    if (st.active) {
        done_at = -1.0;
        if (!shown && (st.batch_elapsed > 1.0 || st.current_elapsed > 1.0)) {
            shown = true;
            log::infof("[pipeline] notice: preparing shaders, %d of %d, %s", st.done + 1, st.total, compile_time_words(st.remaining).c_str());
        }
    } else if (shown && done_at < 0.0) {
        done_at = now;
        log::info("[pipeline] notice: shaders ready");
    }
    if (!shown) return;
    float alpha = 1.0f;
    if (!st.active) {
        const double t = now - done_at;
        if (t > 2.5) { shown = false; done_at = -1.0; return; }
        alpha = t < 1.5 ? 1.0f : float(1.0 - (t - 1.5));       // "ready" for 1.5 s, then a 1 s fade
    }
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float fs = ImGui::GetFontSize();
    auto col = [alpha](int r, int g, int b, float a) { return IM_COL32(r, g, b, int(255.0f * a * alpha)); };
    const char* title = st.active ? "Preparing shaders for your graphics card" : "Shaders ready";
    const char* sub = "This happens once after an update or a driver change. You can play meanwhile;\nthe landscape looks simpler until it is done.";
    char info[256];
    if (st.active) {
        const int n = std::min(st.total, st.done + std::max(st.running, 1));
        std::snprintf(info, sizeof(info), "%d of %d:  %s  -  %s", n, st.total,
                      st.current.empty() ? "waiting for its turn" : st.current.c_str(), compile_time_words(st.remaining).c_str());
    } else {
        std::snprintf(info, sizeof(info), "All %d done in %d s - full detail from now on", st.total, int(st.batch_elapsed + 0.5));
    }
    const ImVec2 ts_title = ImGui::CalcTextSize(title), ts_sub = ImGui::CalcTextSize(sub), ts_info = ImGui::CalcTextSize(info);
    const float pad = fs * 0.9f;
    const float w = std::max({ ts_title.x, ts_sub.x, ts_info.x, fs * 26.0f }) + pad * 2.0f;
    const float bar_h = std::max(4.0f, fs * 0.35f);
    const float h = pad + ts_title.y + fs * 0.35f + ts_sub.y + fs * 0.6f + bar_h + fs * 0.5f + ts_info.y + pad;
    const ImVec2 p0((disp.x - w) * 0.5f, disp.y * 0.05f);
    dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), col(12, 14, 18, 0.78f), fs * 0.5f);
    dl->AddRect(p0, ImVec2(p0.x + w, p0.y + h), col(255, 255, 255, 0.10f), fs * 0.5f);
    float y = p0.y + pad;
    dl->AddText(ImVec2(p0.x + pad, y), col(255, 255, 255, 0.95f), title);
    y += ts_title.y + fs * 0.35f;
    dl->AddText(ImVec2(p0.x + pad, y), col(200, 205, 215, 0.80f), sub);
    y += ts_sub.y + fs * 0.6f;
    // The bar: by estimated time (done builds + the running one's share).
    const float bx0 = p0.x + pad, bx1 = p0.x + w - pad;
    const float f = float(std::clamp(st.fraction, 0.0, 1.0));
    dl->AddRectFilled(ImVec2(bx0, y), ImVec2(bx1, y + bar_h), col(255, 255, 255, 0.12f), bar_h * 0.5f);
    if (f > 0.0f) dl->AddRectFilled(ImVec2(bx0, y), ImVec2(bx0 + (bx1 - bx0) * f, y + bar_h),
                                    st.active ? col(120, 190, 255, 0.90f) : col(130, 220, 150, 0.90f), bar_h * 0.5f);
    if (st.active) {
        // (a soft light running along the filled part: it is working, even while a fraction barely moves)
        const float ph = float(std::fmod(now * 0.6, 1.0));
        const float cx = bx0 + (bx1 - bx0) * f * ph;
        dl->AddRectFilled(ImVec2(std::max(bx0, cx - fs), y), ImVec2(std::min(bx0 + (bx1 - bx0) * f, cx + fs), y + bar_h),
                          col(255, 255, 255, 0.25f), bar_h * 0.5f);
    }
    y += bar_h + fs * 0.5f;
    dl->AddText(ImVec2(p0.x + pad, y), col(225, 230, 240, 0.90f), info);
}

} // namespace vibe
