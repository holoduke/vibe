#include "engine/veg_rt_slots.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

// The traced trees keep their slots (engine/veg_rt_slots.h): a pick changes only what came in or left.

using namespace vibe::vegrt;

namespace {
uint32_t entry(uint32_t index, uint32_t shrink = 0, uint32_t level = 1) { return index | (shrink << 24) | (level << 30); }
}  // namespace

TEST_CASE("traced trees: a tree keeps its slot while it is in the set, whatever the pick's order", "[tlas]") {
    std::vector<uint64_t> at(100);
    for (size_t i = 0; i < at.size(); ++i) at[i] = 1000 + i;
    auto id = [&](uint32_t i) { return at[i]; };
    Slots S;
    auto c = S.merge({ entry(5), entry(7), entry(9) }, id, 16, 100);
    REQUIRE(c.entered == 3);
    REQUIRE(S.list.size() == 3);
    const uint32_t s5 = S.slot_of[5], s7 = S.slot_of[7], s9 = S.slot_of[9];
    // the same set in another order: nothing changes
    c = S.merge({ entry(9), entry(5), entry(7) }, id, 16, 100);
    REQUIRE(c.entered + c.left + c.reshaped == 0);
    REQUIRE((S.slot_of[5] == s5 && S.slot_of[7] == s7 && S.slot_of[9] == s9));
    // one leaves, one comes: the new one takes the freed slot, the others stay where they are
    c = S.merge({ entry(9), entry(11), entry(5) }, id, 16, 100);
    REQUIRE((c.entered == 1 && c.left == 1 && c.reshaped == 0));
    REQUIRE((S.slot_of[5] == s5 && S.slot_of[9] == s9 && S.slot_of[11] == s7 && S.slot_of[7] == kNone));
    // another shape of the same tree is the same slot
    c = S.merge({ entry(9, 10, 2), entry(11), entry(5) }, id, 16, 100);
    REQUIRE((c.entered == 0 && c.left == 0 && c.reshaped == 1));
    REQUIRE(S.list[s9] == entry(9, 10, 2));
}

TEST_CASE("traced trees: an index given to another tree is a tree that left and one that came", "[tlas]") {
    std::vector<uint64_t> at = { 11, 12, 13, 14 };
    auto id = [&](uint32_t i) { return at[i]; };
    Slots S;
    S.merge({ entry(0), entry(1), entry(2) }, id, 8, 4);
    at[1] = 99;                 // (a wood cell changed: index 1 is another tree now)
    const auto c = S.merge({ entry(0), entry(1), entry(2) }, id, 8, 4);
    REQUIRE((c.entered == 1 && c.left == 1));
    REQUIRE(S.who[S.slot_of[1]] == 99);
    // a different number of instances: everything starts again
    S.merge({ entry(0) }, id, 8, 3);
    REQUIRE(S.list.size() == 1);
}

TEST_CASE("traced trees: the rim has hysteresis, holes are filled lowest first and cut off at the end", "[tlas]") {
    auto id = [](uint32_t i) { return uint64_t(i) + 1; };
    Slots S;
    // a tree nearly gone at the rim does not come in ...
    auto c = S.merge({ entry(1), entry(2, kEnterShrink) }, id, 8, 10);
    REQUIRE((c.entered == 1 && S.slot_of[2] == kNone));
    // ... but one that is in stays while the pick still has it
    S.merge({ entry(1), entry(2, kEnterShrink - 1) }, id, 8, 10);
    c = S.merge({ entry(1), entry(2, 61) }, id, 8, 10);
    REQUIRE((c.left == 0 && S.slot_of[2] != kNone));
    // holes: the first tree leaves, its slot is empty, the next one in takes it
    S.merge({ entry(2), entry(3), entry(4) }, id, 8, 10);
    REQUIRE(S.list.size() == 3);
    S.merge({ entry(3), entry(4) }, id, 8, 10);
    REQUIRE(S.list.size() == 3);
    REQUIRE(S.list[S.slot_of[3]] == entry(3));
    size_t holes = 0; for (uint32_t e : S.list) holes += e == kNone;
    REQUIRE(holes == 1);
    S.merge({ entry(3), entry(4), entry(5) }, id, 8, 10);
    holes = 0; for (uint32_t e : S.list) holes += e == kNone;
    REQUIRE((holes == 0 && S.list.size() == 3));
    // the last slots empty: cut off
    const uint32_t last = uint32_t(S.list.size()) - 1;
    std::vector<uint32_t> keep;
    for (uint32_t s = 0; s < last; ++s) keep.push_back(S.list[s]);
    S.merge(keep, id, 8, 10);
    REQUIRE(S.list.size() == 2);
    // never more than the cap
    std::vector<uint32_t> many;
    for (uint32_t i = 0; i < 10; ++i) many.push_back(entry(i));
    S.merge(many, id, 4, 10);
    REQUIRE(S.list.size() == 4);
}
