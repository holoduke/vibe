#pragma once
// A BOMB'S CRATER, as numbers (no engine types; tests/test_security.cpp "a crater's shape").
//
//   * its size from the blast's (crater_dims) and the height it adds to the home tile's ground at a
//     point (crater_delta: a floor, a steep wall, a raised rim that falls away outside - what
//     vk_engine/craters.cpp writes into the height grid; away from home the hole is a region shape,
//     engine/region_tile.h shape_profile, with the same radius and depth);
//   * THE LIST. Every crater made is kept (CraterRec, up to kCraterKeep - the oldest goes first) and,
//     away from home where the hole itself is kept in the stored ground, written beside it
//     (crater_list_save / _load): a hole found again in a later session is still a crater - bare earth,
//     no grass, no asphalt, a hazard to traffic. The shaders see 24 of them (the scene UBO's list):
//     the nearest to the eye, each staying in the slot it was given for as long as it is among them
//     (crater_slots: a slot's content only changes when its crater has to make room, so the baked
//     ground - terrain_bake.cpp craters_seen - redraws a patch only for a crater that came or went).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace vibe {

struct CraterDims {
    float rc = 0.0f;      // the bowl's radius (m)
    float depth = 0.0f;   // the floor under the ground that was
    float rim = 0.0f;     // the rim's height
    float rmax = 0.0f;    // the ground is changed out to here
};
// A blast of `size` (1.6 an air strike's bomb, 2.3 an aircraft's or a crash): bomb 7.9 m / 4.4 m deep.
inline CraterDims crater_dims(float size) {
    CraterDims d;
    d.rc = 2.4f + 2.4f * size;
    d.depth = 1.0f + 1.5f * size;
    d.rim = 0.30f * d.depth;
    d.rmax = d.rc * 1.7f;
    return d;
}

// Metres the crater adds to the ground (dx, dz) from its middle. `phase`: its own irregularity (0..6.28).
inline float crater_delta(float dx, float dz, const CraterDims& c, float phase) {
    const float r = std::sqrt(dx * dx + dz * dz);
    if (r >= c.rmax) return 0.0f;
    const float ang = std::atan2(dz, dx);
    const float wob = 1.0f + 0.12f * std::sin(ang * 3.0f + phase) + 0.07f * std::sin(ang * 7.0f + phase * 2.1f);
    const float rr = r / (c.rc * wob);
    // Floor out to ~45 % of the radius (slightly dished), then the wall up to the rim.
    float d = 0.0f;
    if (rr < 1.0f) {
        const float t = std::clamp((rr - 0.45f) / 0.55f, 0.0f, 1.0f);
        const float wall = t * t * (3.0f - 2.0f * t);
        d = -c.depth * (1.0f - wall) * (1.0f - 0.12f * rr * rr / 0.2f * 0.2f);
    }
    // The rim: sharp on the inside (the wall's lip), falling away gently outside - and gone at rmax.
    const float k = (rr - 1.02f) / (rr < 1.02f ? 0.10f : 0.34f);
    const float fade = 1.0f - std::clamp((r - 0.85f * c.rmax) / (0.15f * c.rmax), 0.0f, 1.0f);
    d += c.rim * std::exp(-k * k) * fade;
    return d;
}

// A crater in the world.
struct CraterRec {
    glm::vec3 pos{0.0f};      // its middle, at the height of the ground that was
    float     rc = 0.0f;      // bowl radius
    float     depth = 0.0f;
    bool      stored = false; // away from home: the hole is in the stored ground (it is there again next session)
    uint32_t  id = 0;         // its own number (the list's order of making)
};
constexpr int kCraterKeep = 256;      // craters remembered
constexpr int kCraterSlots = 24;      // craters the shaders see (scene_ubo.glsl `craters`)

// The shaders' list: `slots` (xyz middle, w radius; w = 0 an empty slot) and which crater each holds
// (`ids`, 0 none). The kCraterSlots nearest to `eye` are in it; one that is in it stays in its slot.
// Returns how many slots changed.
inline int crater_slots(const std::vector<CraterRec>& all, glm::vec3 eye, std::vector<glm::vec4>& slots, std::vector<uint32_t>& ids, int n_slots = kCraterSlots) {
    slots.resize(size_t(n_slots), glm::vec4(0.0f)); ids.resize(size_t(n_slots), 0u);
    // the nearest n
    std::vector<std::pair<float, int>> by;
    by.reserve(all.size());
    for (size_t i = 0; i < all.size(); ++i) {
        const glm::vec2 d(all[i].pos.x - eye.x, all[i].pos.z - eye.z);
        by.push_back({ glm::dot(d, d), int(i) });
    }
    const size_t n = std::min(by.size(), size_t(n_slots));
    std::partial_sort(by.begin(), by.begin() + ptrdiff_t(n), by.end());
    by.resize(n);
    int changed = 0;
    std::vector<char> placed(n, 0);
    // those already in a slot keep it; a slot whose crater is no longer among the nearest is emptied
    for (int s = 0; s < n_slots; ++s) {
        if (ids[size_t(s)] == 0u) continue;
        bool keep = false;
        for (size_t k = 0; k < n; ++k) {
            const CraterRec& c = all[size_t(by[k].second)];
            if (c.id != ids[size_t(s)]) continue;
            keep = true; placed[k] = 1;
            const glm::vec4 v(c.pos, c.rc);
            if (slots[size_t(s)] != v) { slots[size_t(s)] = v; ++changed; }
            break;
        }
        if (!keep) { ids[size_t(s)] = 0u; slots[size_t(s)] = glm::vec4(0.0f); ++changed; }
    }
    // the others take the free slots
    for (size_t k = 0; k < n; ++k) {
        if (placed[k]) continue;
        const CraterRec& c = all[size_t(by[k].second)];
        for (int s = 0; s < n_slots; ++s)
            if (ids[size_t(s)] == 0u) { ids[size_t(s)] = c.id; slots[size_t(s)] = glm::vec4(c.pos, c.rc); ++changed; break; }
    }
    return changed;
}

// The list as text: a line a crater - "x y z radius depth" (the stored ones only: the others' holes are
// gone with the session). Returns how many were written / read.
inline int crater_list_save(const std::string& path, const std::vector<CraterRec>& all) {
    int n = 0;
    for (const CraterRec& c : all) n += c.stored ? 1 : 0;
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return -1;
    std::fprintf(f, "# craters in the stored ground: x y z radius depth\n");
    for (const CraterRec& c : all)
        if (c.stored) std::fprintf(f, "%.2f %.2f %.2f %.2f %.2f\n", double(c.pos.x), double(c.pos.y), double(c.pos.z), double(c.rc), double(c.depth));
    std::fclose(f);
    return n;
}
inline int crater_list_load(const std::string& path, std::vector<CraterRec>& all, uint32_t& next_id) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return 0;
    char line[160]; int n = 0;
    while (std::fgets(line, sizeof(line), f)) {
        if (line[0] == '#') continue;
        float v[5];
        if (std::sscanf(line, "%f %f %f %f %f", &v[0], &v[1], &v[2], &v[3], &v[4]) != 5) continue;
        if (!(v[3] > 0.3f && v[3] < 60.0f) || int(all.size()) >= kCraterKeep) continue;
        CraterRec c; c.pos = glm::vec3(v[0], v[1], v[2]); c.rc = v[3]; c.depth = v[4]; c.stored = true; c.id = next_id++;
        all.push_back(c); ++n;
    }
    std::fclose(f);
    return n;
}

}  // namespace vibe
