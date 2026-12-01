#pragma once
// A first-fit allocator of ranges [first, first + count) inside a fixed capacity, with merging of
// freed neighbours. Used for the shared vertex and index buffers of the batched mesh-part draws
// (vk_engine/mesh_part_cull.cpp): each part's geometry is copied into one range of each.
// Header-only, no Vulkan: tests/test_range_alloc.cpp.

#include <cstdint>
#include <iterator>
#include <map>

namespace vibe {

class RangeAlloc {
public:
    static constexpr uint32_t kFail = 0xFFFFFFFFu;

    void reset(uint32_t capacity) {
        free_.clear();
        cap_ = capacity;
        used_ = 0;
        if (capacity > 0) free_[0] = capacity;
    }
    // First fit; kFail when no free range is large enough.
    uint32_t alloc(uint32_t count) {
        if (count == 0) return kFail;
        for (auto it = free_.begin(); it != free_.end(); ++it) {
            if (it->second < count) continue;
            const uint32_t first = it->first;
            const uint32_t left = it->second - count;
            free_.erase(it);
            if (left > 0) free_[first + count] = left;
            used_ += count;
            return first;
        }
        return kFail;
    }
    void release(uint32_t first, uint32_t count) {
        if (count == 0 || first == kFail) return;
        used_ -= count;
        auto next = free_.lower_bound(first);
        // merge with the free range before it
        if (next != free_.begin()) {
            auto prev = std::prev(next);
            if (prev->first + prev->second == first) {
                first = prev->first;
                count += prev->second;
                free_.erase(prev);
            }
        }
        // and with the one after it
        if (next != free_.end() && first + count == next->first) {
            count += next->second;
            free_.erase(next);
        }
        free_[first] = count;
    }
    // More room at the end (the buffer behind it grew): [capacity, new_capacity) becomes free,
    // joined to a free range that ends at the old capacity.
    void grow(uint32_t new_capacity) {
        if (new_capacity <= cap_) return;
        const uint32_t first = cap_, count = new_capacity - cap_;
        cap_ = new_capacity;
        used_ += count;            // (release takes it off again)
        release(first, count);
    }
    uint32_t capacity() const { return cap_; }
    uint32_t used() const { return used_; }
    size_t   free_ranges() const { return free_.size(); }

private:
    std::map<uint32_t, uint32_t> free_;      // first -> count
    uint32_t cap_ = 0, used_ = 0;
};

} // namespace vibe
