#pragma once

// A road bridge's deck for the physics, and where a bridge's deck and the road in the ground meet (2026-12-05).
// No engine types: the rules are tested in tests/test_road_decks.cpp ([roads]).
//
// The owner: "the exit highway ramps at intersection are impossible to drive on. like invisible walls etc." and "at
// the bridge near fuel station there is a weird bump. breaking all cars". Three causes, three rules here:
//
//  1. THE COLLIDERS FOLLOW THE DRAWN DECK. They were boxes axis-aligned round each metre of deck: on a deck that runs
//     across the axes a box reached metres past its metre, and on a deck that climbs, its flat top stood over the road
//     behind it - steps of up to 20 - 30 cm under every wheel on the castle lane's bridge (6 %, 34 degrees off the
//     axes), boxes reaching over the next ramp at bumper height at a flyover's low end. collider_tris() makes the deck
//     as drawn (vk_engine/places/bridges.cpp: the crown's fall, the kerbs, the walkways, the sides, the underside, the
//     parapets as thin closed boxes) from the drawn deck's own stations; the static world takes them as triangles.
//  2. THE SHELF RUNS UNDER THE DECK'S ENDS. A bridge over water is drawn kOn metres onto the land; the road's field said
//     "no road here" from the span's very end and its 4 m texels took the shelf away over the last texel before it: a
//     trench up to 1.6 m deep in front of every bridge that the cars' ground had (the deck that hides it began at the
//     span's end). field_far(): the field says "no road" only kShelfIn metres inside the span (a quarter of a short one).
//  3. THE DECK ANSWERS FOR ITS OVERRUN. on_deck(): from kOn before the span to kOn after it.
// A ramp's stretches (sheet, flyover, sheet) also left a piece of 4 m between them that was neither - see
// highway.cpp deck_of (a piece between two pieces of deck is deck).

#include <glm/vec3.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <utility>
#include <vector>

namespace vibe::bridge_deck {

constexpr float kOn = 6.0f;            // a bridge over water is drawn this far onto the land at each end (bridges.cpp)
constexpr float kShelfIn = 6.0f;       // the road's shelf runs on this far under its deck

// A span of kind `kind` (highway.cpp Span: 0 a bridge over water, 1 a flyover, 2 a slip lane, 3 a cover) from a to b
// (metres along its line). Does the road's field say "no road in the ground" at s? (`old`: as before 2026-12-05)
inline bool field_far(float a, float b, int kind, float s, bool old = false) {
    if (kind == 3) return false;
    const float m = (kind == 0 && !old) ? std::min(kShelfIn, 0.25f * (b - a)) : 0.0f;
    return s >= a + m && s <= b - m;
}
// Is there a deck at s (its overrun onto the land included)?
inline bool on_deck(float a, float b, int kind, float s, bool old = false) {
    if (kind == 3) return false;
    const float m = (kind == 0 && !old) ? kOn : 0.0f;
    return s >= a - m && s <= b + m;
}

// The deck's cross-section, as bridges.cpp draws it (metres; heights from the crown).
struct Section {
    float pave = 5.5f;       // the asphalt to here from the crown
    float half = 6.6f;       // the deck's half width (the walkway's outer edge)
    float cf = 0.11f;        // the asphalt's edge lies this far under the crown (2 % of 5.5)
    float kerb = 0.15f;      // the kerb's height over the asphalt's edge
    float under = 0.9f;      // the underside, under the crown
    float rail_in = 0.16f;   // the parapet's middle this far inside the deck's edge
    float rail_t = 0.08f;    // half its thickness
    float rail_h = 1.15f;    // its height over the walkway
};
// The top of the deck `o` metres to the side of the crown (the crown's fall to the asphalt's edge - linear, as drawn -,
// the walkway beyond; below the underside outside the deck).
inline float top_at(const Section& S, float o) {
    const float ao = std::abs(o);
    if (ao <= S.pave) return -S.cf * ao / S.pave;
    if (ao <= S.half) return -S.cf + S.kerb;
    return -1e9f;
}
// A station of the drawn deck: the crown's point and the level unit vector to the right.
struct Station { glm::vec3 p; glm::vec3 r; };

// The deck from station to station as triangles (three corners each, each face wound to look outward:
// cross(b - a, c - a) points out). Appended to `out`.
inline void collider_tris(const std::vector<Station>& st, const Section& S, std::vector<glm::vec3>& out) {
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    auto quad = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 face) {
        if (glm::dot(glm::cross(b - a, c - a), face) < 0.0f) std::swap(b, d);
        out.insert(out.end(), { a, b, c, a, c, d });
    };
    for (size_t i = 0; i + 1 < st.size(); ++i) {
        const Station& A = st[i]; const Station& B = st[i + 1];
        auto at = [&](const Station& P, float o, float y) { return P.p + P.r * o + up * y; };
        for (float sd : { -1.0f, 1.0f }) {
            const glm::vec3 side = (A.r + B.r) * (0.5f * sd);
            const float yk = -S.cf + S.kerb;
            quad(at(A, 0.0f, 0.0f), at(B, 0.0f, 0.0f), at(B, sd * S.pave, -S.cf), at(A, sd * S.pave, -S.cf), up);          // the asphalt
            quad(at(A, sd * S.pave, -S.cf), at(B, sd * S.pave, -S.cf), at(B, sd * S.pave, yk), at(A, sd * S.pave, yk), -side);   // the kerb's face
            quad(at(A, sd * S.pave, yk), at(B, sd * S.pave, yk), at(B, sd * S.half, yk), at(A, sd * S.half, yk), up);         // the walkway
            quad(at(A, sd * S.half, yk), at(B, sd * S.half, yk), at(B, sd * S.half, -S.under), at(A, sd * S.half, -S.under), side);   // the side
            const float o0 = sd * (S.half - S.rail_in - S.rail_t), o1 = sd * (S.half - S.rail_in + S.rail_t), y1 = yk + S.rail_h;
            quad(at(A, o0, yk), at(B, o0, yk), at(B, o0, y1), at(A, o0, y1), -side);       // the parapet: its inner face,
            quad(at(A, o0, y1), at(B, o0, y1), at(B, o1, y1), at(A, o1, y1), up);           // its top,
            quad(at(A, o1, yk), at(B, o1, yk), at(B, o1, y1), at(A, o1, y1), side);         // its outer face
        }
        quad(at(A, -S.half, -S.under), at(B, -S.half, -S.under), at(B, S.half, -S.under), at(A, S.half, -S.under), -up);   // the underside
    }
}

// The highest triangle of `tris` straight under (x, top, z) that faces up: its height (false: none). For the tests.
inline bool highest_under(const std::vector<glm::vec3>& tris, float x, float z, float top, float& h) {
    bool hit = false;
    for (size_t i = 0; i + 2 < tris.size(); i += 3) {
        const glm::vec3 a = tris[i], b = tris[i + 1], c = tris[i + 2];
        const glm::vec3 n = glm::cross(b - a, c - a);
        if (n.y <= 1e-6f) continue;
        // (barycentric on the ground plan)
        const float d = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
        if (std::abs(d) < 1e-9f) continue;
        const float u = ((b.z - c.z) * (x - c.x) + (c.x - b.x) * (z - c.z)) / d;
        const float v = ((c.z - a.z) * (x - c.x) + (a.x - c.x) * (z - c.z)) / d;
        if (u < -1e-5f || v < -1e-5f || u + v > 1.0f + 1e-5f) continue;
        const float y = u * a.y + v * b.y + (1.0f - u - v) * c.y;
        if (y > top) continue;
        if (!hit || y > h) { h = y; hit = true; }
    }
    return hit;
}

}  // namespace vibe::bridge_deck
