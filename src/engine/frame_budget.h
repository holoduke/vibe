#pragma once
// A frame-thread time budget for streaming work (2026-12-05, "stall2"; docs/ARCHITECTURE.md "Video memory and RAM,
// and loading stalls"). A streamer that makes N things a frame (parts onto the card, boxes sampled) takes the next
// one only while the budget lasts - but always the first, so that it never stops:
//
//     vibe::FrameBudget b(2.0);
//     for (size_t k = 0; k < todo.size(); ++k) { if (k > 0 && b.spent()) break; make(todo[k]); }
//
// A count or triangle budget alone did not bound the time: a part's cost is its allocations and submits more than its
// triangles (the places stream made 60 000 triangles a frame - 30 to 60 ms when they were many small parts).
#include <chrono>

namespace vibe {

struct FrameBudget {
    using clock = std::chrono::steady_clock;
    explicit FrameBudget(double ms) : ms_(ms), t0_(clock::now()) {}
    double used_ms() const { return std::chrono::duration<double, std::milli>(clock::now() - t0_).count(); }
    bool spent() const { return used_ms() >= ms_; }
private:
    double ms_;
    clock::time_point t0_;
};

}  // namespace vibe
