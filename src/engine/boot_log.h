#pragma once
// THE START'S TIMELINE (2026-12-04, "faster start-up"). One line per milestone, always logged:
//   [boot]  3.91 s  device            (+3.77 s)   ram 1535 MB
// The clock starts when WINDOWS CREATED THE PROCESS (not at main(): loading the exe and its DLLs
// is part of what the player waits for). boot::mark("name") from the main thread at a milestone;
// boot::settled(busy) once a frame after the first one: the first time nothing has been loading
// for two seconds it logs "everything loaded" with the moment the last work ended.
// Milestones: main, device, world, textures, init done, first frame, everything loaded.
// docs/ARCHITECTURE.md "Start-up: the timeline and what was done about it".
#include "engine/log.h"

#include <chrono>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace vibe::boot {

// Seconds since the process was created.
inline double now() {
#ifdef _WIN32
    FILETIME c, e, k, u, n;
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) {
        GetSystemTimeAsFileTime(&n);
        const unsigned long long a = (static_cast<unsigned long long>(c.dwHighDateTime) << 32) | c.dwLowDateTime;
        const unsigned long long b = (static_cast<unsigned long long>(n.dwHighDateTime) << 32) | n.dwLowDateTime;
        return double(b - a) * 1e-7;
    }
#endif
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

inline double ram_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) return double(pmc.WorkingSetSize) / 1048576.0;
#endif
    return 0.0;
}

inline double& last_mark() { static double t = 0.0; return t; }

inline void mark(const char* what) {
    const double t = now();
    log::infof("[boot] %6.2f s  %-18s (+%.2f s)   ram %.0f MB", t, what, t - last_mark(), ram_mb());
    last_mark() = t;
}

// Once a frame after the first: `busy` = something is still loading or compiling in the background.
inline void settled(bool busy) {
    static bool done = false;
    static double idle_since = -1.0;
    if (done) return;
    const double t = now();
    if (busy) { idle_since = -1.0; return; }
    if (idle_since < 0.0) idle_since = t;
    if (t - idle_since < 2.0) return;
    done = true;
    log::infof("[boot] %6.2f s  %-18s (+%.2f s)   ram %.0f MB", idle_since, "everything loaded", idle_since - last_mark(), ram_mb());
}

}  // namespace vibe::boot
