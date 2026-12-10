#pragma once
// THE TRACED TREES KEEP THEIR SLOTS (2026-12-10; render/rt.cpp rebuild_tlas, tests/test_veg_rt_slots.cpp).
// The trees and rocks near the eye are instances of the ray-tracing structure. The set is picked again every
// 12 m the eye moves and whenever a wood cell changes; it used to come back as a new list in another order, so
// every pick made all ~7000 instance records again and forced the structure to be built from nothing.
// Now each tree has a slot it keeps for as long as it is in the set: a pick only touches the slots of the
// trees that came in, left, or changed shape, and the structure is built anew only when one did (a pick that
// changes nothing - a wood cell far away - is a refit like any other frame).
//  - An entry is packed as vegetation.cpp collect_veg_rt_instances makes it: bits 0..23 the instance's index,
//    24..29 how far its shape has shrunk toward the rim of the set (0 whole .. 61), 30..31 its shape level.
//  - A tree is known by its index AND what stands there (`who`): a wood cell that changes gives an index to
//    another tree, which is a tree that left and one that came.
//  - Hysteresis at the rim: a tree comes in only once its shape is past `enter_shrink`, and stays until the
//    pick drops it (shrink 62) - it does not flip in and out while the rim moves a little.
//  - A slot whose tree left is empty (kNone) until another tree takes it, lowest slot first; empty slots at
//    the end are cut off. The slot's number is its place in the structure and its material slot.
#include <cstdint>
#include <vector>

namespace vibe::vegrt {

constexpr uint32_t kNone = 0xFFFFFFFFu;        // an empty slot (shrink 63 is never picked)
constexpr uint32_t kEnterShrink = 56u;         // a tree comes in while a ninth of its shape is still there

inline uint32_t index_of(uint32_t e) { return e & 0x00FFFFFFu; }
inline uint32_t shrink_of(uint32_t e) { return (e >> 24) & 63u; }

struct Slots {
    std::vector<uint32_t> list;        // per slot: the packed entry, or kNone
    std::vector<uint64_t> who;         // per slot: what stands there (0: empty)
    std::vector<uint32_t> slot_of;     // per instance index: its slot, or kNone
    struct Change { uint32_t entered = 0, left = 0, reshaped = 0; };

    void clear() { list.clear(); who.clear(); slot_of.clear(); }

    // want: the pick (any order, each index once). id(index): what stands at that index now, never 0.
    // cap: the most slots. instances: how many indices there are.
    template <class Id>
    Change merge(const std::vector<uint32_t>& want, Id&& id, uint32_t cap, uint32_t instances, uint32_t enter_shrink = kEnterShrink) {
        Change ch;
        if (slot_of.size() != instances) { clear(); slot_of.assign(instances, kNone); }
        seen_.assign(list.size(), 0);
        pending_.clear();
        for (uint32_t e : want) {
            const uint32_t vi = index_of(e);
            if (vi >= instances) continue;
            const uint32_t s = slot_of[vi];
            if (s != kNone && who[s] == id(vi)) {
                seen_[s] = 1;
                if (list[s] != e) { list[s] = e; ++ch.reshaped; }
            } else if (shrink_of(e) < enter_shrink) {
                pending_.push_back(e);
            }
        }
        free_.clear();
        for (uint32_t s = 0; s < uint32_t(list.size()); ++s) {
            if (list[s] != kNone && !seen_[s]) {
                const uint32_t vi = index_of(list[s]);
                if (slot_of[vi] == s) slot_of[vi] = kNone;
                list[s] = kNone; who[s] = 0;
                ++ch.left;
            }
            if (list[s] == kNone) free_.push_back(s);
        }
        size_t next_free = 0;
        for (uint32_t e : pending_) {
            uint32_t s;
            if (next_free < free_.size()) s = free_[next_free++];
            else if (list.size() < cap) { s = uint32_t(list.size()); list.push_back(kNone); who.push_back(0); }
            else break;
            const uint32_t vi = index_of(e);
            list[s] = e; who[s] = id(vi); slot_of[vi] = s;
            ++ch.entered;
        }
        while (!list.empty() && list.back() == kNone) { list.pop_back(); who.pop_back(); }
        return ch;
    }

private:
    std::vector<uint8_t> seen_;
    std::vector<uint32_t> pending_, free_;
};

}  // namespace vibe::vegrt
