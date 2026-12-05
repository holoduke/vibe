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
    // (2026-12-05) the run's mean and its slowest hundredth, and the frames that stand out of their
    // surroundings: more than kOverMs over the running mean of the frames before them ("a hitch" at any frame rate).
    static constexpr int    kBins = 2000;                // of 0.05 ms: 0 .. 100 ms, the last one holds everything longer
    static constexpr double kBinMs = 0.05;
    static constexpr double kOverMs = 4.0;
    uint32_t bins[kBins] = {};
    double   sum_ms = 0.0;
    double   run_ms = 0.0;        // the running mean (a frame weighs 1/30; a long frame at most kOverMs more than the mean)
    uint64_t over_run = 0;        // frames more than kOverMs over run_ms
    bool     last_over = false;   // the frame just added was one of them

    double mean() const { return counted ? sum_ms / double(counted) : 0.0; }
    // The frame time that the slowest `share` of the frames reach or pass (0.01: "the 1 % worst"), to a bin.
    double slowest(double share) const {
        if (!counted) return 0.0;
        const uint64_t want = uint64_t(double(counted) * share) + 1;
        uint64_t n = 0;
        for (int b = kBins - 1; b >= 0; --b) { n += bins[b]; if (n >= want) return double(b) * kBinMs; }
        return 0.0;
    }

    // `frame` counts from 1. Returns true when the frame was counted and took over 25 ms.
    bool add(uint64_t frame, double ms) {
        if (frame <= skip) return false;
        ++counted;
        sum_ms += ms;
        { int b = int(ms / kBinMs); ++bins[b < 0 ? 0 : (b >= kBins ? kBins - 1 : b)]; }
        if (counted == 1) run_ms = ms;
        last_over = ms > run_ms + kOverMs;
        if (last_over) ++over_run;
        run_ms += ((ms < run_ms + kOverMs ? ms : run_ms + kOverMs) - run_ms) / 30.0;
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
