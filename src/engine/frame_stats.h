#pragma once
// Slow-frame counts of a run (VIBE_LOG_FRAME_TIMES=1, engine/cpu_prof.cpp): how many frames took
// over 16.7, over 25 and over 50 ms, and the worst ones with their frame numbers. The first `skip` frames
// (start-up: the world still streams in round the spawn point) are not counted.
// Plain data, no engine types: tests/test_frame_stats.cpp.
#include <cstdint>

namespace framestats {

struct Stats {
    static constexpr int kWorst = 6;
    uint64_t skip = 600;          // frames 1..skip are not counted
    uint64_t counted = 0;
    uint64_t over17 = 0;          // over 16.7 ms: a missed 60 Hz frame
    uint64_t over25 = 0;
    uint64_t over50 = 0;
    double   worst_ms[kWorst] = {};       // sorted, longest first
    uint64_t worst_frame[kWorst] = {};

    // `frame` counts from 1. Returns true when the frame was counted and took over 25 ms.
    bool add(uint64_t frame, double ms) {
        if (frame <= skip) return false;
        ++counted;
        if (ms > 50.0) ++over50;
        if (ms > 25.0) ++over25;
        if (ms > 16.7) ++over17;
        for (int i = 0; i < kWorst; ++i) {
            if (ms <= worst_ms[i]) continue;
            for (int k = kWorst - 1; k > i; --k) { worst_ms[k] = worst_ms[k - 1]; worst_frame[k] = worst_frame[k - 1]; }
            worst_ms[i] = ms; worst_frame[i] = frame;
            break;
        }
        return ms > 25.0;
    }
};

}  // namespace framestats
