// THE BRAIN - see brain.h.
#include "npc/brain.h"

#include <algorithm>
#include <cmath>

namespace vibe::npc {

Brain::Brain() = default;

void Brain::clear() {
    kind_.clear(); level_.clear(); floor_.clear(); ceil_.clear(); due_.clear();
    wait_.clear(); since_.clear(); dt_steps_.clear(); every_.clear();
    x_.clear(); z_.clear(); radius_.clear(); dist_.clear(); want_.clear();
    counts_ = Counts{};
}

int Brain::add(Kind k) {
    kind_.push_back(uint8_t(k));
    level_.push_back(uint8_t(k == Kind::Site ? Lod::Asleep : Lod::Full));
    floor_.push_back(uint8_t(Lod::Far)); ceil_.push_back(uint8_t(Lod::Full)); due_.push_back(0);
    wait_.push_back(1); since_.push_back(0); dt_steps_.push_back(1); every_.push_back(1);
    x_.push_back(0.0f); z_.push_back(0.0f); radius_.push_back(0.0f); dist_.push_back(1e9f); want_.push_back(0);
    return int(kind_.size()) - 1;
}

void Brain::set_eyes(const std::vector<glm::vec3>& at, const std::vector<glm::vec2>& dirs) {
    eyes_ = at;
    dirs_ = dirs;
    dirs_.resize(eyes_.size(), glm::vec2(0.0f));
}

bool Brain::watched(glm::vec3 p, float r) const {
    for (const glm::vec3& e : eyes_) {
        const float dx = e.x - p.x, dz = e.z - p.z;
        if (dx * dx + dz * dz < r * r) return true;
    }
    return false;
}

bool Brain::sees(const std::vector<glm::vec3>& eyes, const std::vector<glm::vec2>& dirs, glm::vec3 p, float r) {
    for (size_t i = 0; i < eyes.size(); ++i) {
        const glm::vec2 d(p.x - eyes[i].x, p.z - eyes[i].z);
        const float L = glm::length(d);
        if (L >= r) continue;
        if (L < 14.0f || i >= dirs.size() || glm::dot(dirs[i], dirs[i]) < 0.25f) return true;
        if (glm::dot(d / L, dirs[i]) > 0.26f) return true;
    }
    return false;
}
bool Brain::seen(glm::vec3 p, float r) const { return sees(eyes_, dirs_, p, r); }

float Brain::distance(glm::vec3 p) const {
    float best = 1e9f;
    for (size_t i = 0; i < eyes_.size(); ++i) {
        const float dx = p.x - eyes_[i].x, dz = p.z - eyes_[i].z;
        float L = std::sqrt(dx * dx + dz * dz);
        // (behind his back: further off - but he can turn round in a moment, so never out of reckoning)
        if (L > cfg_.beside && glm::dot(dirs_[i], dirs_[i]) >= 0.25f && (dx * dirs_[i].x + dz * dirs_[i].y) < 0.26f * L) L *= cfg_.behind;
        best = std::min(best, L);
    }
    return best;
}

void Brain::place(int slot, glm::vec3 pos, Lod floor, Lod ceil, float radius) {
    const size_t i = size_t(slot);
    x_[i] = pos.x; z_[i] = pos.z; radius_[i] = radius;
    floor_[i] = uint8_t(floor); ceil_[i] = uint8_t(std::min(int(ceil), int(floor)));      // (a state that demands more than it is worth: the demand counts)
}

void Brain::serve(size_t i, int want, int by_dist) {
    const int cur = level_[i];
    due_[i] = 1;
    dt_steps_[i] = since_[i]; since_[i] = 0;
    int ev = want == 1 ? std::max(cfg_.medium_every, 1) : want == 2 ? std::max(cfg_.far_every, 1) : 1;
    // (new to this level: its first wait is its slot's place in the level's round - the agents of a level do
    //  not all step in the same step)
    if (want != cur && ev > 1) ev = 1 + int((uint32_t(i) * 2654435761u >> 16) % uint32_t(ev));
    level_[i] = uint8_t(want);
    every_[i] = int16_t(ev); wait_[i] = int16_t(ev);
    ++counts_.level[want]; ++counts_.due[want];
    if (want == 0 && by_dist != 0) ++counts_.full_unseen;
}

void Brain::begin_step() {
    ++steps_;
    counts_ = Counts{};
    const size_t n = kind_.size();
    const bool players = !eyes_.empty();
    cand_[0].clear(); cand_[1].clear();
    for (size_t i = 0; i < n; ++i) {
        due_[i] = 0;
        const Kind k = Kind(kind_[i]);
        const Rule& R = cfg_.rule[size_t(k)];
        if (k == Kind::Site) {
            // (plain distance from its edge - as the sites' own rule was; nobody there to tell: asleep)
            float d = 1e9f;
            for (const glm::vec3& e : eyes_) d = std::min(d, std::sqrt((e.x - x_[i]) * (e.x - x_[i]) + (e.z - z_[i]) * (e.z - z_[i])));
            d -= radius_[i];
            dist_[i] = d;
            const bool was = Lod(level_[i]) != Lod::Asleep;
            const bool now = d < (was ? R.sleep_in : R.sleep_out);
            level_[i] = uint8_t(now ? Lod::Full : Lod::Asleep);
            if (!now) ++counts_.level[3];
            continue;
        }
        const float d = players ? distance(glm::vec3(x_[i], 0.0f, z_[i])) : 1e9f;
        dist_[i] = d;
        const int cur = level_[i];
        int by_dist = 0;
        if (on_ && players) {
            if (cur == 0)      by_dist = d > R.full_out ? (d > R.far_in ? 2 : 1) : 0;
            else if (cur == 1) by_dist = d < R.full_in ? 0 : (d > R.far_in ? 2 : 1);
            else               by_dist = d < R.far_out ? (d < R.full_in ? 0 : 1) : 2;
        }
        // (nobody told where the players are, or switched off: FULL whatever the agent's state would be content with -
        //  the world exactly as it was before the brain)
        const int want = on_ && players ? std::clamp(by_dist, int(ceil_[i]), int(floor_[i])) : 0;
        want_[i] = uint8_t(want | (by_dist << 2));
        if (since_[i] < 30000) ++since_[i];
        --wait_[i];
        // (at once: its state demands more detail than it has, or a player is suddenly well inside where it would be FULL)
        const bool urgent = want < cur && (int(floor_[i]) < cur || (want == 0 && d < 0.6f * R.full_in));
        if (wait_[i] > 0 && !urgent) { ++counts_.level[cur]; continue; }
        if (want == 0) serve(i, 0, by_dist);
        else cand_[want - 1].push_back(uint32_t(i));
    }
    // THE BUDGET: of those due at MEDIUM and at FAR, so many a step - who has waited longest first (the same
    // order on every machine: the slot decides between equals). The rest are due next step.
    const int budget[2] = { std::max(cfg_.medium_budget, 1), std::max(cfg_.far_budget, 1) };
    for (int l = 0; l < 2; ++l) {
        std::vector<uint32_t>& c = cand_[l];
        if (int(c.size()) > budget[l]) {
            std::nth_element(c.begin(), c.begin() + budget[l], c.end(), [&](uint32_t a, uint32_t b) { return since_[a] != since_[b] ? since_[a] > since_[b] : a < b; });
            for (size_t q = size_t(budget[l]); q < c.size(); ++q) { wait_[c[q]] = 1; ++counts_.deferred; ++counts_.level[level_[c[q]]]; }
            c.resize(size_t(budget[l]));
        }
        for (uint32_t i : c) serve(i, want_[i] & 3, want_[i] >> 2);
    }
    // (those not due this step that are FULL by their state alone)
    if (on_ && players)
        for (size_t i = 0; i < n; ++i) {
            if (due_[i] || Kind(kind_[i]) == Kind::Site || level_[i] != 0) continue;
            if (dist_[i] > cfg_.rule[size_t(kind_[i])].full_out) ++counts_.full_unseen;
        }
}

}  // namespace vibe::npc
