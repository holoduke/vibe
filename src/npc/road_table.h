#pragma once
// A ROAD AS A TABLE (2026-12-04, the cost meter - npc/cost.h). The NPC world asks its road's function where
// a point of the course is some twenty times for every car in every step, and along the WHOLE course for a
// thing it must find on it (1200 questions). The game's function is a search in the highway's line, three
// times over for the direction: about 2 us a question - half of the traffic's step, and 1.6 - 2.8 ms in one
// frame for one thing looked for. road_table() asks the function once every `step` metres and gives back a
// road that reads between two samples (place: a straight line between them - under a millimetre off on a
// bend of 300 m radius at 1 m; direction: between the two, unit length).
//
// For a road whose function is costly. The road must not change afterwards. A course that is not closed in
// space (a test's straight road) keeps its seam: the last sample is the course's end, not its start again.
// (The unit tests' roads are closed forms and are given to the world as they are.)
#include "npc/npc.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace vibe::npc {

inline Road road_table(const Road& r, float step = 1.0f) {
    if (!r.at || r.length <= 0.0f || step <= 0.0f) return r;
    struct Tab { std::vector<glm::vec3> p; std::vector<glm::vec2> d; std::vector<uint8_t> ok; float inv = 0.0f; };
    auto t = std::make_shared<Tab>();
    const int n = std::max(8, int(std::ceil(r.length / step)));
    t->p.resize(size_t(n) + 1); t->d.resize(size_t(n) + 1); t->ok.resize(size_t(n) + 1);
    for (int i = 0; i <= n; ++i)
        t->ok[size_t(i)] = r.at(std::min(r.length * float(i) / float(n), r.length * 0.999999f), t->p[size_t(i)], t->d[size_t(i)]) ? 1 : 0;
    t->inv = float(n) / r.length;
    Road out;
    out.length = r.length;
    out.at = [t, n](float s, glm::vec3& po, glm::vec2& di) {
        float f = s * t->inv;
        int i = int(std::floor(f)); f -= float(i);
        i %= n; if (i < 0) i += n;
        const size_t a = size_t(i), b = a + 1;
        if (!t->ok[a] || !t->ok[b]) return false;
        po = t->p[a] + (t->p[b] - t->p[a]) * f;
        const glm::vec2 m = t->d[a] + (t->d[b] - t->d[a]) * f;
        const float l = glm::length(m);
        di = l > 1e-6f ? m / l : t->d[a];
        return true;
    };
    return out;
}

}  // namespace vibe::npc
