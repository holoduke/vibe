#include "engine/thread_prio.h"
#include "engine/log.h"
#include <chrono>
#include <cstdlib>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <intrin.h>
#endif

namespace vibe::thread_prio {

void above_normal() {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
}

namespace {
double watch_ms() {
    static const double ms = [] { const char* e = std::getenv("VIBE_LOG_OFF_CPU"); return e ? std::atof(e) : 0.0; }();      // VIBE_LOG_OFF_CPU=<ms>: a watched stretch (tlas, +physics, the frame) that took that long logs how much of it its thread was running - the rest it waited or was off its core
    return ms;
}
// (time stamp ticks a millisecond, measured once over 20 ms against the clock)
double ticks_per_ms() {
#ifdef _WIN32
    static const double k = [] {
        const auto t0 = std::chrono::steady_clock::now();
        const uint64_t c0 = __rdtsc();
        while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(20)) {}
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return double(__rdtsc() - c0) / ms;
    }();
    return k;
#else
    return 1.0;
#endif
}
}  // namespace

bool watching() { return watch_ms() > 0.0; }

Watch::Watch(const char* n) : name(n) {
#ifdef _WIN32
    if (!watching()) return;
    (void)ticks_per_ms();
    ULONG64 c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    cyc0 = c;
    tsc0 = __rdtsc();
#endif
}

Watch::~Watch() {
#ifdef _WIN32
    if (!watching()) return;
    const uint64_t tsc = __rdtsc();
    const double wall = double(tsc - tsc0) / ticks_per_ms();
    if (wall < watch_ms()) return;
    ULONG64 c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    log::infof("[off-cpu] %s: %.1f ms, the thread ran %.1f ms of it", name, wall, double(c - cyc0) / ticks_per_ms());
#endif
}

}  // namespace vibe::thread_prio
