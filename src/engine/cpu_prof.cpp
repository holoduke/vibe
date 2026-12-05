#include "engine/cpu_prof.h"

#include "engine/frame_stats.h"
#include "engine/log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

namespace cpuprof {

namespace {
constexpr int kMax = 320;     // (96 was passed on 2026-12-03: every section after it was added into the last one, which then showed as a stall of its own)
Section     g_sections[kMax];
float       g_last_ms[kMax] = {};
float       g_worst_ms[kMax] = {};   // the slowest single frame of each section in the logging window (VIBE_LOG_FRAME_TIMES: logged as [cpuprof-worst])
std::atomic<int> g_count{0};
std::mutex  g_reg_mutex;
int         g_frames = 0;
uint64_t    g_total_frames = 0;
std::chrono::steady_clock::time_point g_last_end{};
// VIBE_LOG_FRAME_TIMES=1: the run's slow frames counted (frame_stats.h; the first 600 frames - the
// world streaming in round the spawn point - are not), every counted frame over 16.7 ms listed with
// its sections like a hitch, the totals logged every 600 frames and at the end of the run.
// VIBE_LOG_FRAME_TIMES=<n>, n >= 2: skip the first n frames instead of 600.
framestats::Stats g_stats;
std::atomic<bool> g_ignore_frame{false};
bool frame_times_on() {
    static const bool on = [] {
        const char* e = std::getenv("VIBE_LOG_FRAME_TIMES");
        if (e && std::atoi(e) >= 2) g_stats.skip = uint64_t(std::atoi(e));
        return e != nullptr;
    }();
    return on;
}
}  // namespace

void ignore_frame_time() { g_ignore_frame.store(true); }

void report_frame_times() {
    if (!frame_times_on()) return;
    std::string w;
    char b[64];
    for (int i = 0; i < framestats::Stats::kWorst && g_stats.worst_ms[i] > 0.0; ++i) {
        std::snprintf(b, sizeof(b), "%s%.1f ms (frame %llu)", i ? ", " : "", g_stats.worst_ms[i],
                      static_cast<unsigned long long>(g_stats.worst_frame[i]));
        w += b;
    }
    vibe::log::infof("[frame-times] frames %llu..%llu: mean %.2f ms, 1 %% worst %.2f ms, 0.1 %% worst %.2f ms, hitches (over the running mean + 4 ms) %llu, over 16.7 ms %llu, over 25 ms %llu, over 50 ms %llu, worst %s",
                      static_cast<unsigned long long>(g_stats.skip + 1), static_cast<unsigned long long>(g_total_frames),
                      g_stats.mean(), g_stats.slowest(0.01), g_stats.slowest(0.001), static_cast<unsigned long long>(g_stats.over_run),
                      static_cast<unsigned long long>(g_stats.over17), static_cast<unsigned long long>(g_stats.over25),
                      static_cast<unsigned long long>(g_stats.over50),
                      w.empty() ? "-" : w.c_str());
}

Section* section(const char* name) {
    std::lock_guard<std::mutex> lk(g_reg_mutex);
    const int n = g_count.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i)
        if (g_sections[i].name == name || std::strcmp(g_sections[i].name, name) == 0)
            return &g_sections[i];
    if (n >= kMax) return &g_sections[kMax - 1];
    g_sections[n].name = name;
    g_count.store(n + 1, std::memory_order_release);
    return &g_sections[n];
}

float last_ms(const char* name) {
    const int n = g_count.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        if (std::strcmp(g_sections[i].name, name) == 0) return g_last_ms[i];
    return 0.0f;
}

void end_frame() {
    const int n = g_count.load(std::memory_order_acquire);
    // Hitch attribution: a frame that took over 28 ms lists every section
    // that spent more than half a millisecond in it, plus the time no
    // section accounts for (driver, OS scheduling, another process).
    {
        const auto now = std::chrono::steady_clock::now();
        const double frame_ms = std::chrono::duration<double, std::milli>(now - g_last_end).count();
        // (as in vk_engine.cpp: much longer than the frames around it, not merely over 28 ms)
        static double avg_ms = 16.0;
        bool hitch = ++g_total_frames > 30 && frame_ms > std::max(28.0, 1.8 * avg_ms) && frame_ms < 5000.0;
        avg_ms += (std::min(frame_ms, 200.0) - avg_ms) * 0.03;
        if (frame_times_on()) {
            // (a frame that wrote a screenshot to disk is the test's own, not the game's)
            const bool own = g_ignore_frame.exchange(false);
            if (!own) g_stats.add(g_total_frames, frame_ms);
            static int explained = 0;                 // (a scene that runs under 60 fps would list every frame: 300 lines at most)
            if (!own && g_total_frames > g_stats.skip && (frame_ms > 16.7 || g_stats.last_over) && explained < 300) { ++explained; hitch = true; }       // (every counted frame that missed 60 Hz is explained)
            if (g_total_frames % 600 == 0) report_frame_times();
        }
        g_last_end = now;
        // VIBE_LOG_CPU_STALL=<ms>: a frame in which one frame-thread section (not a wait for the GPU or the
        // screen: fence-wait, acquire, present, screenshot; not a worker's "...-job") took that long is listed
        // too, whatever the whole frame took - on a machine whose GPU is busy with something else every frame
        // is slow and the hitch rule above no longer picks out the frame thread's own stalls (2026-12-05).
        static const double stall_ms = [] { const char* e = std::getenv("VIBE_LOG_CPU_STALL"); return e ? std::atof(e) : 0.0; }();   // VIBE_LOG_CPU_STALL=<ms>: list a frame whose one frame-thread section took that long (GPU waits and workers not counted)
        if (stall_ms > 0.0 && !hitch) {
            for (int i = 0; i < n && !hitch; ++i) {
                const char* nm = g_sections[i].name;
                const size_t ln = std::strlen(nm);
                if (std::strcmp(nm, "fence-wait") == 0 || std::strcmp(nm, "acquire") == 0 || std::strcmp(nm, "present") == 0 ||
                    std::strcmp(nm, "screenshot") == 0 || (ln > 4 && std::strcmp(nm + ln - 4, "-job") == 0)) continue;
                hitch = double(g_sections[i].frame_ns.load(std::memory_order_relaxed)) * 1e-6 >= stall_ms;
            }
        }
        std::string line;
        char hb[96];
        double covered = 0.0;
        for (int i = 0; i < n; ++i) {
            const double ms = static_cast<double>(g_sections[i].frame_ns.exchange(0, std::memory_order_relaxed)) * 1e-6;
            if (ms > g_worst_ms[i]) g_worst_ms[i] = float(ms);
            if (!hitch || ms < 0.5) continue;
            if (g_sections[i].name[0] != '+') covered += ms;   // '+': nested inside another section
            std::snprintf(hb, sizeof(hb), "%s%s %.1f", line.empty() ? "" : ", ", g_sections[i].name, ms);
            line += hb;
        }
        if (hitch)
            vibe::log::warnf("[hitch] #%llu frame %.1f ms: %s (unaccounted %.1f)",
                              static_cast<unsigned long long>(g_total_frames), frame_ms,
                              line.empty() ? "no section over 0.5 ms" : line.c_str(),
                              std::max(0.0, frame_ms - covered));
    }
    if (++g_frames < 300) return;
    std::string line;
    char buf[96];
    for (int i = 0; i < n; ++i) {
        const uint64_t ns = g_sections[i].ns.exchange(0, std::memory_order_relaxed);
        g_sections[i].calls.store(0, std::memory_order_relaxed);
        g_last_ms[i] = static_cast<float>(static_cast<double>(ns) * 1e-6 / g_frames);
        if (g_last_ms[i] < 0.005f) continue;
        std::snprintf(buf, sizeof(buf), "%s%s %.2f", line.empty() ? "" : ", ",
                      g_sections[i].name, g_last_ms[i]);
        line += buf;
    }
    g_frames = 0;
    vibe::log::infof("[cpuprof] ms/frame: %s", line.c_str());
    if (frame_times_on()) {
        // (with the means above: which sections have single slow frames - a section over 1 ms once in the window is listed)
        std::string wl;
        for (int i = 0; i < n; ++i) {
            if (g_worst_ms[i] >= 1.0f) { std::snprintf(buf, sizeof(buf), "%s%s %.1f", wl.empty() ? "" : ", ", g_sections[i].name, double(g_worst_ms[i])); wl += buf; }
            g_worst_ms[i] = 0.0f;
        }
        vibe::log::infof("[cpuprof-worst] ms in one frame: %s", wl.empty() ? "-" : wl.c_str());
    }
}

}  // namespace cpuprof
