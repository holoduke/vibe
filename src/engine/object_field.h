#pragma once
// Object fields: many placed objects of a few shared KINDS, kept in map cells and streamed
// round the eye (vk_engine/objects.cpp draws, traces and collides them; docs/ARCHITECTURE.md
// "Object fields"). No engine types here - the logic is unit-tested (tests/test_object_field.cpp).
//
//   KIND     one model (its meshes, levels of detail and ray-tracing structure exist ONCE, however
//            many stand in the world). Here only its size: the radius of the sphere round it and
//            the sum of its half-extents (the far small-object cut).
//   INSTANCE 24 bytes: place, turn, size, kind. Nothing else exists per object.
//   CELL     a square of the map. Its instances are sorted by kind into RUNS, with the box round
//            all of them, so a pass decides per cell and per run before it looks at one instance:
//            the work follows what is seen, not what exists.
//   FIELD    the cells loaded now. A cell is wanted while it lies within `load_r` of the eye and is
//            let go beyond `load_r + free_margin` (the margin keeps a cell at the edge from being
//            made and freed over and over). What stands in a cell is a pure function of its
//            coordinates (the engine's fill callback) - or stored data looked up by them.
//
// Coordinates are home coordinates (m); a cell (cx, cz) covers [cx, cx + 1) x [cz, cz + 1) x cell_m.

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace vibe::objf {

struct Inst {
    glm::vec3 pos{0.0f};       // its foot on the ground
    float     yaw = 0.0f;      // radians round the up axis
    float     scale = 1.0f;
    uint32_t  kind = 0;
};

struct Kind {
    float     radius = 1.0f;       // of the sphere round the model at scale 1, centred `centre` above its foot
    glm::vec3 centre{0.0f};
    float     half_sum = 1.0f;     // sum of the box's half-extents at scale 1 (the far small-object cut)
};

struct Run { uint32_t kind = 0, first = 0, count = 0; float max_scale = 1.0f; };

struct Cell {
    glm::ivec2 c{0};
    std::vector<Inst> inst;        // sorted by kind
    std::vector<Run>  runs;
    glm::vec3 bmin{0.0f}, bmax{0.0f};
};

inline uint64_t cell_key(glm::ivec2 c) { return (uint64_t(uint32_t(c.x)) << 32) | uint64_t(uint32_t(c.y)); }

// Sorts a cell's instances by kind, makes its runs and the box round everything in it.
// Instances of a kind the table does not know are dropped.
inline void finish_cell(Cell& C, const std::vector<Kind>& kinds) {
    C.inst.erase(std::remove_if(C.inst.begin(), C.inst.end(), [&](const Inst& i) { return i.kind >= kinds.size(); }), C.inst.end());
    std::stable_sort(C.inst.begin(), C.inst.end(), [](const Inst& a, const Inst& b) { return a.kind < b.kind; });
    C.runs.clear();
    C.bmin = glm::vec3(1e30f); C.bmax = glm::vec3(-1e30f);
    for (uint32_t i = 0; i < C.inst.size(); ++i) {
        const Inst& I = C.inst[i];
        if (C.runs.empty() || C.runs.back().kind != I.kind) C.runs.push_back({ I.kind, i, 0u, 0.0f });
        Run& R = C.runs.back();
        ++R.count;
        R.max_scale = std::max(R.max_scale, I.scale);
        const Kind& K = kinds[I.kind];
        const glm::vec3 m = I.pos + K.centre * I.scale;
        const glm::vec3 r(K.radius * I.scale);
        C.bmin = glm::min(C.bmin, m - r); C.bmax = glm::max(C.bmax, m + r);
    }
    if (C.inst.empty()) C.bmin = C.bmax = glm::vec3(0.0f);
}

// The size on the screen (px) of a sphere of radius r at distance d; px_m = pixels a metre covers at 1 m.
inline float sphere_px(float r, float d, float px_m) { return r * px_m / std::max(d, 0.5f); }

// The far small-object cut (the same rule as part_lod.h part_far_cut): beyond 1024 m, what is under
// saturate((d - 1024) / 1024) x 2 m in the sum of its half-extents is not drawn.
inline bool far_cut(float half_sum, float d) {
    return d > 1024.0f && half_sum < std::clamp((d - 1024.0f) / 1024.0f, 0.0f, 1.0f) * 2.0f;
}

class Field {
public:
    float cell_m = 64.0f;
    float load_r = 1024.0f;
    float free_margin = 96.0f;

    const std::vector<Cell>& cells() const { return cells_; }
    size_t instances() const { return n_inst_; }
    bool has(glm::ivec2 c) const { return index_.find(cell_key(c)) != index_.end(); }

    // Distance from a point to a cell's square (0 inside it).
    float cell_dist(glm::ivec2 c, glm::vec2 p) const {
        const glm::vec2 lo = glm::vec2(c) * cell_m, hi = lo + glm::vec2(cell_m);
        const glm::vec2 q = glm::clamp(p, lo, hi);
        return glm::distance(p, q);
    }

    // The cells within load_r of the eye that are not loaded (nor in `pending`), nearest first, at most `max`.
    std::vector<glm::ivec2> missing(glm::vec2 eye, size_t max, const std::vector<glm::ivec2>* pending = nullptr) const {
        struct Want { float d; glm::ivec2 c; };
        std::vector<Want> w;
        const int r = int(std::ceil(load_r / cell_m)) + 1;
        const glm::ivec2 ec(int(std::floor(eye.x / cell_m)), int(std::floor(eye.y / cell_m)));
        for (int dz = -r; dz <= r; ++dz)
            for (int dx = -r; dx <= r; ++dx) {
                const glm::ivec2 c = ec + glm::ivec2(dx, dz);
                const float d = cell_dist(c, eye);
                if (d > load_r || has(c)) continue;
                if (pending && std::find(pending->begin(), pending->end(), c) != pending->end()) continue;
                w.push_back({ d, c });
            }
        const size_t n = std::min(max, w.size());
        std::partial_sort(w.begin(), w.begin() + ptrdiff_t(n), w.end(), [](const Want& a, const Want& b) {
            return a.d != b.d ? a.d < b.d : (a.c.x != b.c.x ? a.c.x < b.c.x : a.c.y < b.c.y); });
        std::vector<glm::ivec2> out(n);
        for (size_t i = 0; i < n; ++i) out[i] = w[i].c;
        return out;
    }

    // A made cell joins the field (one that is there already, or that is out of reach by now, is dropped).
    bool add(Cell&& C, glm::vec2 eye) {
        if (has(C.c) || cell_dist(C.c, eye) > load_r + free_margin) return false;
        index_[cell_key(C.c)] = uint32_t(cells_.size());
        n_inst_ += C.inst.size();
        cells_.push_back(std::move(C));
        return true;
    }

    // Lets go of the cells beyond load_r + free_margin; returns how many.
    size_t drop_far(glm::vec2 eye) {
        size_t n = 0;
        for (size_t i = 0; i < cells_.size();) {
            if (cell_dist(cells_[i].c, eye) <= load_r + free_margin) { ++i; continue; }
            n_inst_ -= cells_[i].inst.size();
            index_.erase(cell_key(cells_[i].c));
            if (i + 1 != cells_.size()) {
                cells_[i] = std::move(cells_.back());
                index_[cell_key(cells_[i].c)] = uint32_t(i);
            }
            cells_.pop_back();
            ++n;
        }
        return n;
    }

    void clear() { cells_.clear(); index_.clear(); n_inst_ = 0; }

private:
    std::vector<Cell> cells_;
    std::unordered_map<uint64_t, uint32_t> index_;
    size_t n_inst_ = 0;
};

}  // namespace vibe::objf
