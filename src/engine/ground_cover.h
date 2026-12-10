#pragma once
// GROUND COVER FOOTPRINTS (2026-12-06; the owner: "the road from beachfront to town has grass over it. make some
// kind of algorithmic rule that when there is wooden road there is no grass. must be scalable").
//
// THE RULE: whatever is BUILT ON the ground to be walked on - a boardwalk, a plank path, timber stairs, a deck, a
// pier, a platform - declares its FOOTPRINT, and no grass, turf, flower, heath or litter grows on a footprint nor
// within kMargin (0.3 m) of its edge. Nothing names a place: the grass asks this registry, the place's own data fills it.
//
//   WHO DECLARES   the model's sidecar file (`<model>.col`, written by its Blender script: beach_lib.py DECK is
//                  called by the functions that lay planks, treads and decks - a walk that is modelled is
//                  declared, nobody types coordinates) or a site's file (`<id>.site`, engine/site_store.h):
//                      deck <x0> <z0> <x1> <z1> <width>
//                  a strip `width` wide along the line (x0, z0) - (x1, z1), square ends, in the place's own
//                  coordinates (x east, z south of its origin). Any direction: a diagonal walk is one line.
//   WHO READS IT   the place's loader hands every line of its file to cover::parse_line and gives the strips to
//                  a Footprints under its own name (set); when the place is given back: remove. home() holds the
//                  home chart's places, site() the one site slot's (vk_engine/places/sites.cpp).
//   WHO ASKS       (1) the near ground's bake (veg_stream.cpp wv_nf_poll): gather() the strips that touch its
//                  512 m window and write "no grass" into the bake's alpha - which every kind of grass beyond
//                  the home tile reads at every distance (tuft_place.comp: long tufts, turf, the far ring, the
//                  flower field, the heath, litter; grass_raymarch.frag: the lawn), so nothing pops;
//                  (2) inside the home tile the lawn mask (terrain_textures.cpp) and every scattered plant
//                  (scatter.h ScatterParams::blocked): covered().
//   COST           a 64 m grid of strip numbers: a question looks at the strips of one cell, gather at the cells
//                  of its box - whatever the number of places in the world. Nothing runs per frame: the bake is a
//                  background job made again when the camera has moved 72 m or the registry's serial changed.
//
// Threads: set / remove on the main thread; a worker takes a copy (gather) before it starts. No engine types
// (tests/test_ground_cover.cpp, tag [cover]).
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace vibe::cover {

constexpr float kMargin = 0.3f;      // m: no ground cover this close to a footprint's edge (a tuft's blades lean that far)
// A picture of `texel` m that is read BILINEARLY with the grass beginning at a quarter (the near ground's bake:
// tuft_place.comp smoothstep(0.25, 0.75, alpha)): a texel must be cut when its middle is within this of a strip, or a
// blade could stand inside the margin wherever the strip falls between two rows. The bare band beside a walk is then
// kMargin .. kMargin + texel wide, by where the walk lies on the grid (tests: every alignment).
constexpr float bake_reach(float texel) { return kMargin + 0.75f * texel; }
constexpr float kCell = 64.0f;       // m: the grid's cell

// An oriented rectangle on the ground: `half` either side of the line a - b (x, z), square ends.
struct Strip { glm::vec2 a{0.0f}, b{0.0f}; float half = 0.0f; };

// How far (x, z) is outside the strip: 0 on it.
inline float distance(const Strip& s, float x, float z) {
    const glm::vec2 d = s.b - s.a;
    const float L = glm::length(d);
    const glm::vec2 u = L > 1e-5f ? d / L : glm::vec2(1.0f, 0.0f);
    const glm::vec2 p = glm::vec2(x, z) - s.a;
    const float t = glm::dot(p, u), w = std::abs(p.x * u.y - p.y * u.x);
    const float dt = std::max(std::max(-t, t - L), 0.0f), dw = std::max(w - s.half, 0.0f);
    return std::sqrt(dt * dt + dw * dw);
}
inline bool on(const Strip& s, float x, float z, float margin = kMargin) { return distance(s, x, z) <= margin; }
// The strip's box with `margin` round it: min x, min z, max x, max z.
inline glm::vec4 box(const Strip& s, float margin = kMargin) {
    const float r = s.half + margin;          // (generous at a diagonal's ends: a box only chooses what is looked at)
    return glm::vec4(std::min(s.a.x, s.b.x) - r, std::min(s.a.y, s.b.y) - r, std::max(s.a.x, s.b.x) + r, std::max(s.a.y, s.b.y) + r);
}

// A line of a place's sidecar file: `deck <x0> <z0> <x1> <z1> <width>`, from the place's origin. False: another line.
inline bool parse_line(const char* line, glm::vec3 base, Strip& out) {
    while (*line == ' ' || *line == '\t') ++line;
    float x0, z0, x1, z1, w;
    if (line[0] != 'd' || std::sscanf(line, "deck %f %f %f %f %f", &x0, &z0, &x1, &z1, &w) != 5) return false;
    if (!(w > 0.0f) || !std::isfinite(x0 + z0 + x1 + z1 + w)) return false;
    out.a = glm::vec2(base.x + x0, base.z + z0); out.b = glm::vec2(base.x + x1, base.z + z1); out.half = 0.5f * w;
    return true;
}

// Sets alpha "no grass" (0) in a square picture of `n` x `n` texels of `texel` m whose texel (0, 0) has its middle at
// (ox, oz): every texel whose middle is on a strip or within `margin` of it (a bilinear picture: bake_reach(texel)). `rgba` has 4 bytes a texel; rows below
// `row0` are left alone. Costs the strips' own area, not strips x texels. Returns the texels cut.
inline size_t cut_alpha(unsigned char* rgba, int n, float ox, float oz, float texel, const std::vector<Strip>& strips,
                        float margin, int row0 = 0) {
    size_t cut = 0;
    for (const Strip& s : strips) {
        const glm::vec4 b = box(s, margin);
        const int i0 = std::max(0, int(std::floor((b.x - ox) / texel))), i1 = std::min(n - 1, int(std::ceil((b.z - ox) / texel)));
        const int j0 = std::max(row0, int(std::floor((b.y - oz) / texel))), j1 = std::min(n - 1, int(std::ceil((b.w - oz) / texel)));
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
                unsigned char& a = rgba[(size_t(j) * size_t(n) + size_t(i)) * 4 + 3];
                if (a != 0 && on(s, ox + float(i) * texel, oz + float(j) * texel, margin)) { a = 0; ++cut; }
            }
    }
    return cut;
}

// The footprints of the places that are loaded, by owner (a place's name), on a grid.
class Footprints {
public:
    // A place's footprints (all of them at once; again = replaced). An empty list is the same as remove.
    void set(const std::string& owner, const std::vector<Strip>& strips) {
        remove(owner);
        if (strips.empty()) return;
        std::vector<uint32_t>& mine = owners_[owner];
        for (const Strip& s : strips) {
            uint32_t k;
            if (!free_.empty()) { k = free_.back(); free_.pop_back(); strips_[k] = s; }
            else { k = uint32_t(strips_.size()); strips_.push_back(s); }
            mine.push_back(k);
            each_cell(box(s), [&](uint64_t c) { grid_[c].push_back(k); });
        }
        count_ += strips.size();
        ++serial_;
    }
    void remove(const std::string& owner) {
        const auto it = owners_.find(owner);
        if (it == owners_.end()) return;
        for (uint32_t k : it->second) {
            each_cell(box(strips_[k]), [&](uint64_t c) {
                const auto g = grid_.find(c);
                if (g == grid_.end()) return;
                g->second.erase(std::remove(g->second.begin(), g->second.end(), k), g->second.end());
                if (g->second.empty()) grid_.erase(g);
            });
            free_.push_back(k);
        }
        count_ -= it->second.size();
        owners_.erase(it);
        ++serial_;
    }
    // Is (x, z) on a footprint, or within `margin` (at most kMargin: the grid's reach) of one?
    bool covered(float x, float z, float margin = kMargin) const {
        if (count_ == 0) return false;
        const auto g = grid_.find(key(cell(x), cell(z)));
        if (g == grid_.end()) return false;
        for (uint32_t k : g->second) if (on(strips_[k], x, z, margin)) return true;
        return false;
    }
    // The strips whose box touches the box lo .. hi (x, z), each once, appended to `out`.
    void gather(glm::vec2 lo, glm::vec2 hi, std::vector<Strip>& out) const {
        if (count_ == 0) return;
        std::vector<uint32_t> ks;
        each_cell(glm::vec4(lo.x, lo.y, hi.x, hi.y), [&](uint64_t c) {
            const auto g = grid_.find(c);
            if (g != grid_.end()) ks.insert(ks.end(), g->second.begin(), g->second.end());
        });
        std::sort(ks.begin(), ks.end());
        ks.erase(std::unique(ks.begin(), ks.end()), ks.end());
        for (uint32_t k : ks) {
            const glm::vec4 b = box(strips_[k]);
            if (b.z >= lo.x && b.x <= hi.x && b.w >= lo.y && b.y <= hi.y) out.push_back(strips_[k]);
        }
    }
    void clear() { if (owners_.empty()) return; strips_.clear(); free_.clear(); grid_.clear(); owners_.clear(); count_ = 0; ++serial_; }      // every owner's (the chart changed)
    size_t size() const { return count_; }               // strips held
    size_t owners() const { return owners_.size(); }
    uint32_t serial() const { return serial_; }          // goes up with every change (the bake is made again)
    // (for tests: the strips one question at (x, z) looks at)
    size_t looked_at(float x, float z) const {
        const auto g = grid_.find(key(cell(x), cell(z)));
        return g == grid_.end() ? 0 : g->second.size();
    }

private:
    static int cell(float v) { return int(std::floor(v / kCell)); }
    static uint64_t key(int cx, int cz) { return (uint64_t(uint32_t(cx)) << 32) | uint64_t(uint32_t(cz)); }
    template <class F> static void each_cell(const glm::vec4& b, F&& f) {
        for (int cz = cell(b.y); cz <= cell(b.w); ++cz)
            for (int cx = cell(b.x); cx <= cell(b.z); ++cx) f(key(cx, cz));
    }
    std::vector<Strip> strips_;
    std::vector<uint32_t> free_;
    std::unordered_map<uint64_t, std::vector<uint32_t>> grid_;
    std::unordered_map<std::string, std::vector<uint32_t>> owners_;
    size_t count_ = 0;
    uint32_t serial_ = 0;
};

// The home chart's places (home coordinates) and the one site slot's (the site's chart).
inline Footprints& home() { static Footprints f; return f; }
inline Footprints& site() { static Footprints f; return f; }
// The place packages' walks carried into a chart that is not home's (2026-12-10; package_stream.cpp pkg_lists_sync
// writes it again at every change of chart: the chart's own coordinates).
inline Footprints& carried() { static Footprints f; return f; }

}  // namespace vibe::cover
