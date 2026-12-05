// The bounce-light cache's two rules that live in shaders, written once more in C++ so that they
// can be tested (tests/test_gi_cache_rule.cpp, tag [gicache]). KEEP IN STEP with:
//   shaders/irradiance_cache.glsl  ic_feeds_block, rc_pcg
//   shaders/rc_resolve.comp        the "spread of the cell's samples" block
// docs/ARCHITECTURE.md "Bounce light: who traces, and why (2026-12-03)".
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vibe::gi_cache {

inline uint32_t pcg(uint32_t v) {
    const uint32_t s = v * 747796405u + 2891336453u;
    const uint32_t w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}

// Which pixels trace this frame to keep a cell fed: 8 x 8 pixel blocks, each whole, one frame in
// 'period'. (17 for a settled cell, 17 on a coarse cell's value with one ray - 5 with the whole set before 2026-12-05 -
// all with no common factor with the 32
// frames after which the ray directions repeat.)
inline bool block_feeds(uint32_t px, uint32_t py, uint32_t frame, uint32_t period, uint32_t shift = 3u) {
    const uint32_t bx = px >> shift, by = py >> shift;
    return (pcg(bx * 2713u + by * 7919u) + frame) % period == 0u;
}

// One frame's samples blended into a cell: the running mean of the brightness and of its square.
struct Cell {
    float mean = 0.0f;      // brightness (each sample capped at 4)
    float mean_sq = 0.0f;
    float count = 0.0f;     // samples the value rests on (capped at 2048)
    float calm = 0.0f;      // frames with samples in a row that agreed with the value (capped at 255)
};
inline void cell_add(Cell& c, float batch_mean, float batch_mean_sq, float batch_count) {
    const float alpha = std::clamp(batch_count / (c.count + batch_count), 0.02f, 1.0f);
    // (calm: this frame's mean within 4 of its standard errors + 10 % of the value the cell had)
    const float m_old = std::min(c.mean, 4.0f);
    const float var_old = std::max(c.mean_sq - m_old * m_old, 0.0f);
    const bool agrees = std::abs(std::min(batch_mean, 4.0f) - m_old) <= 4.0f * std::sqrt(var_old / batch_count) + 0.1f * m_old + 0.004f;
    c.calm = (c.count > 0.0f && agrees) ? std::min(c.calm + 1.0f, 255.0f) : 0.0f;
    c.mean += (batch_mean - c.mean) * alpha;
    c.mean_sq = c.count > 0.0f ? c.mean_sq + (batch_mean_sq - c.mean_sq) * alpha : batch_mean_sq;
    c.count = std::min(c.count + batch_count, 2048.0f);
}
// A cell's value is used before the 32 samples every cell otherwise waits for when its mean
// already stands firm: the standard error under 12 % of the mean (+ a floor for the dark),
// from 8 samples on.
inline bool cell_firm(const Cell& c) {
    const float m = std::min(c.mean, 4.0f);
    const float var = std::max(c.mean_sq - m * m, 0.0f);
    return c.count >= 8.0f && std::sqrt(var / c.count) <= 0.12f * m + 0.004f;
}
// A cell that has been calm for 24 fed frames and rests on 256 samples is fed at the long period.
inline bool cell_calm(const Cell& c) { return c.calm >= 24.0f && c.count >= 256.0f; }
inline bool cell_used(const Cell& c, bool early) { return c.count >= 32.0f || (early && cell_firm(c)); }

}  // namespace vibe::gi_cache
