#pragma once
// THE PLACES' INDEX: WHICH PLACE PACKAGES ARE WITHIN REACH OF A POINT, WITHOUT WALKING THE LIST OF ALL OF THEM
// (2026-12-09; docs/ARCHITECTURE.md "Places as data", step 2).
//
// A world of thousands of places costs, a frame, what is near the camera - not what the level holds. Each package
// leaves ONE small record here at start-up (its id, its box on the ground, the farthest any of its files is read
// from); nothing else of a far package is touched. The records are kept by SECTOR (engine/sector.h: the planet's
// own grid, the same from every chart - the address regions and a server use): a record is listed in every sector
// of kLevel (cells of about 2.4 km) that has a point within its reach. "Which packages can the eye see anything
// of?" is then one look-up of the eye's sector and an exact test of the few records listed there.
//
// The streamed packages' loader (vk_engine/places/package_stream.cpp) asks it when the eye has moved kStride, and
// polls only what it returned (the active set) every frame.
// No engine types: tests/test_place_index.cpp.

#include "engine/globe.h"
#include "engine/sector.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

namespace vibe::place_index {

constexpr int   kLevel = 12;            // sector cells of ~2.4 km
constexpr float kStride = 24.0f;        // the eye's move (m) after which the active set is asked for again
constexpr float kSlack = 2.0f * kStride;  // records are returned this much before they are within reach

struct Entry {
    std::string id;
    glm::vec4 box{0.0f};                // on the ground, home coordinates: x0, z0, x1, z1
    float reach = 0.0f;                 // the farthest anything of it is read or kept from (its largest `free`)
    int   ref = -1;                     // the caller's own number for it (the package's slot)
};

class Index {
public:
    void clear() { entries_.clear(); cells_.clear(); }
    // A record, listed in every sector its box grown by its reach (+ slack) touches. `home`: home's chart (the
    // boxes are in home coordinates).
    uint32_t add(const Entry& e, const globe::Chart& home = globe::Chart{}) {
        const uint32_t k = uint32_t(entries_.size());
        entries_.push_back(e);
        const glm::dvec2 c(0.5 * (double(e.box.x) + e.box.z), 0.5 * (double(e.box.y) + e.box.w));
        const double half = 0.5 * std::hypot(double(e.box.z) - e.box.x, double(e.box.w) - e.box.y);
        std::vector<sector::Id> ids;
        sector::cover(globe::to_planet(home, c.x, c.y), half + double(e.reach) + double(kSlack), kLevel, ids);
        for (const sector::Id id : ids) cells_[id.v].push_back(k);
        return k;
    }
    size_t size() const { return entries_.size(); }
    const Entry& at(uint32_t k) const { return entries_[k]; }

    // The records within their own reach (+ slack) of the point G of the planet, whose home coordinates are
    // (hx, hz): appended to `out` (in the order they were added). One hash look-up and an exact test of that
    // sector's records.
    void within(const glm::dvec3& G, float hx, float hz, std::vector<uint32_t>& out) const {
        const auto it = cells_.find(sector::cell_at(G, kLevel).v);
        if (it == cells_.end()) return;
        for (const uint32_t k : it->second) {
            const Entry& e = entries_[k];
            const float dx = (std::max)((std::max)(e.box.x - hx, hx - e.box.z), 0.0f), dz = (std::max)((std::max)(e.box.y - hz, hz - e.box.w), 0.0f);
            const float r = e.reach + kSlack;
            if (dx * dx + dz * dz <= r * r) out.push_back(k);
        }
    }
    // The same from a position in a chart.
    void within(const globe::Chart& c, double x, double z, std::vector<uint32_t>& out) const {
        const glm::dvec3 G = globe::to_planet(c, x, z);
        const glm::dvec2 h = globe::to_chart(globe::Chart{}, G);       // (home coordinates: the boxes' own)
        within(G, float(h.x), float(h.y), out);
    }
    // (for the tests and the log) the most records any sector lists, and how many sectors list any
    size_t largest_cell() const { size_t n = 0; for (const auto& kv : cells_) n = (std::max)(n, kv.second.size()); return n; }
    size_t cells() const { return cells_.size(); }

private:
    std::vector<Entry> entries_;
    std::unordered_map<uint64_t, std::vector<uint32_t>> cells_;
};

// ---- The bench: made-up packages (VIBE_BENCH_PLACES=<n>[,<km>]) ----
// n records scattered over a square of <km> km (60) round home, each a 60 m plot. The level's file gets a ground
// shape for each (engine/world_places.cpp home()), the streamed packages' loader a slot and an index record
// (package_stream.cpp): what a level of thousands of places costs at start-up and a frame.
inline void bench_read(int& n, float& span_m) {
    static int cn = -1; static float cs = 60000.0f;
    if (cn < 0) {
        cn = 0;
        if (const char* e = std::getenv("VIBE_BENCH_PLACES")) {      // VIBE_BENCH_PLACES=<n>[,<km>]: n made-up place packages scattered over a square of <km> km (60) round home - index records, slots and ground shapes without models: the cost of a level of thousands of places (the log's `[packages] cost` line)
            float km = 0.0f;
            const int got = std::sscanf(e, "%d,%f", &cn, &km);
            if (got < 1 || cn < 0) cn = 0;
            if (got == 2 && km > 1.0f) cs = km * 1000.0f;
        }
    }
    n = cn; span_m = cs;
}
inline int bench_count() { int n; float s; bench_read(n, s); return n; }
// Where made-up package i stands (home coordinates): the same for everyone who asks.
inline glm::vec2 bench_spot(int i) {
    int n; float span; bench_read(n, span);
    auto h = [](uint32_t v) { v ^= v >> 16; v *= 0x7feb352du; v ^= v >> 15; v *= 0x846ca68bu; v ^= v >> 16; return v; };
    const uint32_t a = h(uint32_t(i) * 2u + 1u), b = h(uint32_t(i) * 2u + 2u);
    return glm::vec2((float(a & 0xFFFFFFu) / 16777216.0f - 0.5f) * span, (float(b & 0xFFFFFFu) / 16777216.0f - 0.5f) * span);
}

}  // namespace vibe::place_index
