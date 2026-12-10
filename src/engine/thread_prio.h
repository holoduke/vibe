#pragma once
// A THREAD THE FRAME WAITS FOR KEEPS ITS CORE (2026-12-10, docs/ARCHITECTURE.md "Frame hitches on a busy machine").
// With every core taken by other programs (a build beside the game), a thread at normal priority is taken off
// its core when its time slice ends and waits a slice or more of somebody else's to get one back: 15 - 60 ms in
// the middle of whatever it was doing. The frame thread and the threads it waits for within a frame (the frame
// job workers - jobs.cpp - and the physics' workers) run one step above normal: they only ever run a frame's
// work and then wait (for the screen, the GPU, the next job), so they take nothing from anybody that matters.
#include <cstdint>

namespace vibe::thread_prio {

void above_normal();       // the calling thread, one step above normal
// VIBE_LOG_OFF_CPU=<ms>: a watched stretch of a thread that took that long says how much of it the thread was
// really running - the rest it waited (for a lock, for another thread) or was off its core.
bool watching();
struct Watch {
    const char* name;
    uint64_t cyc0 = 0, tsc0 = 0;
    explicit Watch(const char* n);
    ~Watch();
};

}  // namespace vibe::thread_prio
