// Texture streaming: the rule (see tex_stream.h).
#include "engine/tex_stream.h"

#include "engine/tex_pack.h"

#include <algorithm>
#include <cmath>

namespace vibe::texstream {

uint64_t bytes_from(const Item& it, int level) {
    const uint32_t l = uint32_t(std::clamp(level, 0, int(it.mips)));
    return uint64_t(texpack::mip_offset(it.w, it.h, it.mips, it.format) - texpack::mip_offset(it.w, it.h, l, it.format));
}

int tail_level(uint32_t w, uint32_t h, uint32_t mips, uint32_t tail_dim) {
    int l = 0;
    while (l + 1 < int(mips) && std::max(w >> l, h >> l) > tail_dim) ++l;
    return l;
}

float lod_for(float dist, float pix_angle, float uv_per_m, uint32_t tex_w, float sampler_bias, float aniso_levels) {
    const float texels_per_pixel = std::max(dist, 0.02f) * pix_angle * std::max(uv_per_m, 1e-4f) * float(tex_w);
    return std::log2(std::max(texels_per_pixel, 1e-6f)) + sampler_bias - aniso_levels;
}

namespace {
int wanted_level(const Item& it, const Config& cfg, float margin) {
    if (it.pinned) return 0;
    if (it.want >= kNobody) return it.tail;
    const int l = int(std::floor(it.want + float(cfg.quality_bias) - margin));
    return std::clamp(l, 0, it.tail);
}
// current top, a raise under way counted as done
int effective(const Item& it) { return it.target >= 0 ? std::min(it.target, it.resident) : it.resident; }
uint64_t sum_at(const std::vector<Item>& items, const Config& cfg, int pressure) {
    uint64_t s = 0;
    for (const Item& it : items) s += bytes_from(it, std::min(it.tail, wanted_level(it, cfg, 0.0f) + pressure));
    return s;
}
}  // namespace

int Planner::goal(const Item& it) const { return std::min(it.tail, wanted_level(it, cfg, 0.0f) + pressure); }

uint64_t Planner::resident_bytes(const std::vector<Item>& items) {
    uint64_t s = 0;
    for (const Item& it : items) s += bytes_from(it, effective(it));
    return s;
}

std::vector<Action> Planner::plan(std::vector<Item>& items, double now, int jobs_running) {
    std::vector<Action> out;
    // ---- pressure: the fewest levels everything gives up so that what is asked for fits ----
    {
        int need = 0;
        while (need < 14 && sum_at(items, cfg, need) > cfg.budget_bytes) ++need;
        if (need > pressure) pressure = need;
        else
            while (pressure > need && sum_at(items, cfg, pressure - 1) <= uint64_t(double(cfg.budget_bytes) * double(cfg.fill))) --pressure;
    }
    // ---- which levels are still needed (with the margin: a drop wants a clear distance) ----
    struct Drop { int item, level; uint64_t frees; bool due; };
    std::vector<Drop> drops;
    struct Raise { int item, level; float want; };
    std::vector<Raise> raises;
    for (int i = 0; i < int(items.size()); ++i) {
        Item& it = items[size_t(i)];
        if (!it.seen) { it.seen = true; it.justified_at = now; it.window_goal = it.tail; }
        const int g = goal(it);
        const int g_drop = std::min(it.tail, wanted_level(it, cfg, cfg.lod_margin) + pressure);
        if (g_drop <= it.resident) { it.justified_at = now; it.window_goal = it.tail; }
        else it.window_goal = std::min(it.window_goal, g_drop);
        if (it.target >= 0) continue;                       // (a load under way: wait for it)
        if (g < it.resident) raises.push_back({ i, g, it.want });
        else if (g_drop > it.resident) {
            const int to = std::max(it.window_goal, it.resident + 1);
            drops.push_back({ i, std::min(to, it.tail), bytes_from(it, it.resident) - bytes_from(it, std::min(to, it.tail)),
                              now - it.justified_at >= double(cfg.drop_after_s) });
        }
    }
    int slots = std::max(0, cfg.max_jobs - jobs_running);
    uint64_t cur = resident_bytes(items);
    auto give = [&](int item, int level, bool raise) {
        Item& it = items[size_t(item)];
        const uint64_t before = bytes_from(it, effective(it));
        it.target = level;
        const uint64_t after = raise ? bytes_from(it, level) : before;      // (a drop frees its memory when it is in)
        cur = cur - before + after;
        out.push_back({ item, level, raise });
        --slots;
    };
    std::sort(drops.begin(), drops.end(), [](const Drop& a, const Drop& b) { return a.frees > b.frees; });
    std::vector<char> dropped(drops.size(), 0);
    // over the budget (it shrank, or the pressure rose): everything not needed goes now
    uint64_t freed_pending = 0;
    for (size_t k = 0; k < drops.size() && slots > 0; ++k) {
        if (cur - std::min(cur, freed_pending) <= cfg.budget_bytes) break;
        give(drops[k].item, drops[k].level, false);
        freed_pending += drops[k].frees;
        dropped[k] = 1;
    }
    // raises: most missing levels first, then the nearest need
    std::sort(raises.begin(), raises.end(), [&](const Raise& a, const Raise& b) {
        const int da = items[size_t(a.item)].resident - a.level, db = items[size_t(b.item)].resident - b.level;
        if (da != db) return da > db;
        if (a.want != b.want) return a.want < b.want;
        return a.item < b.item;
    });
    for (const Raise& r : raises) {
        if (slots <= 0) break;
        Item& it = items[size_t(r.item)];
        const uint64_t have = bytes_from(it, it.resident);
        int level = r.level;
        // (the new image lives beside the old one until the swap, but the old one is freed a few
        //  frames later: the budget counts the state after the swap)
        while (level < it.resident && cur - have + bytes_from(it, level) > cfg.budget_bytes) {
            // make room: let go of what is not needed, without waiting for its delay
            bool made = false;
            for (size_t k = 0; k < drops.size() && slots > 1; ++k) {
                if (dropped[k]) continue;
                give(drops[k].item, drops[k].level, false);
                freed_pending += drops[k].frees;
                dropped[k] = 1;
                made = true;
                break;
            }
            if (made) break;                // (its memory is free once that drop is in: this raise is asked again then)
            ++level;                        // nothing to let go: a coarser level that fits
        }
        if (level < it.resident && cur - have + bytes_from(it, level) <= cfg.budget_bytes && slots > 0) give(r.item, level, true);
    }
    // drops whose delay has passed
    for (size_t k = 0; k < drops.size() && slots > 0; ++k)
        if (!dropped[k] && drops[k].due) { give(drops[k].item, drops[k].level, false); dropped[k] = 1; }
    return out;
}

}  // namespace vibe::texstream
