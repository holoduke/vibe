#pragma once
// A LINE IN THE WORLD DRAWN WITH A WIDTH BY ITS DISTANCE (2026-12-01; the laser's beam, the bolts' tracers:
// combat.cpp draw_tracers, fx.cpp's glow). A line is widened to keep at least a pixel or so on screen; given one
// width for its whole length - from its far end, or its middle - a long beam that starts at the gun was metres wide
// where it passed the camera: an almost screen-wide streak. Here the line is cut into pieces whose length grows with
// their distance from the camera (each ~35 % of it: the width chosen per piece fits it), and the part closer than
// `near_d` in front of the camera (or behind it) is cut away.
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>

namespace vibe {

// f(p0, p1, s0, s1): a piece from p0 to p1, s0 / s1 its distance from `a` along the line.
template <class F>
inline void beam_pieces(glm::vec3 a, glm::vec3 b, glm::vec3 cam, glm::vec3 fwd, float near_d, F&& f) {
    const glm::vec3 ab = b - a;
    const float L = glm::length(ab);
    if (!(L > 1e-4f)) return;
    const glm::vec3 d = ab / L;
    // the part in front of the near distance: depth(s) = da + s * k
    const float da = glm::dot(a - cam, fwd), k = glm::dot(d, fwd);
    float s0 = 0.0f, s1 = L;
    if (std::abs(k) < 1e-6f) { if (da < near_d) return; }
    else {
        const float sc = (near_d - da) / k;      // where it crosses the near distance
        if (k > 0.0f) s0 = std::max(s0, sc); else s1 = std::min(s1, sc);
    }
    if (s1 - s0 < 1e-4f) return;
    float s = s0;
    for (int n = 0; n < 64 && s < s1 - 1e-4f; ++n) {
        const glm::vec3 p = a + d * s;
        float len = std::max(0.2f, 0.35f * glm::distance(p, cam));
        if (n == 63 || s + len > s1) len = s1 - s;
        f(p, a + d * (s + len), s, s + len);
        s += len;
    }
}

}  // namespace vibe
