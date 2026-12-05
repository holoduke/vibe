#pragma once

// A road's height along it where it must climb from one fixed level to another (2026-12-05, the road probe's
// steps: highway.cpp - the hospital's road, the castle lane's landing). Tests: tests/test_road_decks.cpp [profile].

#include <algorithm>
#include <cstddef>
#include <vector>

namespace vibe::road_profile {

// 0 .. 1 over x in [0, L]: an even grade, eased in and out over `e` metres at each end (a trapezoid of grade whose
// area is 1). Its steepest is 1 / (L - e) - where a smoothstep over the same length is 1.5 / L, half as much again in
// the middle.
inline float eased_even(float x, float L, float e) {
    L = (std::max)(L, 1e-3f);
    e = std::clamp(e, 0.0f, 0.5f * L);
    x = std::clamp(x, 0.0f, L);
    const float v = 1.0f / (L - e);
    if (e > 0.0f && x < e) return 0.5f * v * x * x / e;
    if (e > 0.0f && x > L - e) return 1.0f - 0.5f * v * (L - x) * (L - x) / e;
    return v * (x - 0.5f * e);
}

// Heights `h` at points `run[i]` metres apart (run[i]: from point i to i + 1): those `fixed` keep their height,
// every other is kept within `grade` (metres a metre) of them along the way - the least change that does.
inline void limit_to_fixed(std::vector<float>& h, const std::vector<float>& run, const std::vector<bool>& fixed, float grade) {
    const size_t m = h.size();
    if (m == 0 || run.size() + 1 < m || fixed.size() < m) return;
    std::vector<float> lo(m, -1e9f), hi(m, 1e9f);
    for (size_t i = 0; i < m; ++i) if (fixed[i]) lo[i] = hi[i] = h[i];
    for (size_t i = 1; i < m; ++i) { lo[i] = (std::max)(lo[i], lo[i - 1] - grade * run[i - 1]); hi[i] = (std::min)(hi[i], hi[i - 1] + grade * run[i - 1]); }
    for (size_t i = m - 1; i-- > 0;) { lo[i] = (std::max)(lo[i], lo[i + 1] - grade * run[i]); hi[i] = (std::min)(hi[i], hi[i + 1] + grade * run[i]); }
    for (size_t i = 0; i < m; ++i) if (!fixed[i]) h[i] = lo[i] <= hi[i] ? std::clamp(h[i], lo[i], hi[i]) : 0.5f * (lo[i] + hi[i]);
}

}  // namespace vibe::road_profile
