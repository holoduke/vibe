// engine/spirv_layout.h: where the last member of a uniform block lies in a compiled shader - the start-up
// check that an exe and its shaders folder are of the same moment (2026-12-04).
#include "engine/spirv_layout.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace vibe;

namespace {
uint32_t op(uint32_t code, uint32_t words) { return (words << 16) | code; }
// A module with a block at (set, binding) whose members lie at `offsets`, and a second block elsewhere.
std::vector<uint32_t> module_with(uint32_t set, uint32_t binding, const std::vector<uint32_t>& offsets) {
    std::vector<uint32_t> w = { 0x07230203u, 0x00010600u, 0u, 64u, 0u };
    // ids: 1 float, 2 vec4, 3 struct (ours), 4 pointer to 3, 5 variable; 6 struct (other), 7 pointer, 8 variable
    for (uint32_t m = 0; m < offsets.size(); ++m) { const uint32_t i[] = { op(72, 5), 3u, m, 35u, offsets[m] }; w.insert(w.end(), i, i + 5); }
    { const uint32_t i[] = { op(72, 5), 6u, 0u, 35u, 99984u }; w.insert(w.end(), i, i + 5); }
    { const uint32_t i[] = { op(71, 4), 5u, 34u, set, op(71, 4), 5u, 33u, binding }; w.insert(w.end(), i, i + 8); }
    { const uint32_t i[] = { op(71, 4), 8u, 34u, set, op(71, 4), 8u, 33u, binding + 1u }; w.insert(w.end(), i, i + 8); }
    { const uint32_t i[] = { op(22, 3), 1u, 32u, op(23, 4), 2u, 1u, 4u }; w.insert(w.end(), i, i + 7); }
    { std::vector<uint32_t> s = { op(30, uint32_t(2 + offsets.size())), 3u }; for (size_t m = 0; m < offsets.size(); ++m) s.push_back(2u); w.insert(w.end(), s.begin(), s.end()); }
    { const uint32_t i[] = { op(30, 3), 6u, 2u, op(32, 4), 4u, 2u, 3u, op(32, 4), 7u, 2u, 6u, op(59, 4), 4u, 5u, 2u, op(59, 4), 7u, 8u, 2u }; w.insert(w.end(), i, i + 19); }
    return w;
}
}  // namespace

TEST_CASE("spirv layout: the last member's offset of the block at a set and binding", "[spirv]") {
    // (the optimiser drops unused members: the offsets that are left are not a row without gaps)
    const std::vector<uint32_t> w = module_with(0, 0, { 0u, 64u, 14976u, 320u });
    CHECK(spirv_block_last_offset(w.data(), w.size(), 0, 0) == 14976);
    CHECK(spirv_block_last_offset(w.data(), w.size(), 0, 1) == 99984);      // (the other block)
    CHECK(spirv_block_last_offset(w.data(), w.size(), 1, 0) == -1);         // (none there)
    // a block that grew in its middle: the same members, the last one further on - the two are told apart
    const std::vector<uint32_t> grown = module_with(0, 0, { 0u, 64u, 14976u + 128u, 320u });
    CHECK(spirv_block_last_offset(grown.data(), grown.size(), 0, 0) != spirv_block_last_offset(w.data(), w.size(), 0, 0));
    // not a shader, cut short, nothing
    std::vector<uint32_t> bad = w;
    bad[0] = 0x12345678u;
    CHECK(spirv_block_last_offset(bad.data(), bad.size(), 0, 0) == -1);
    CHECK(spirv_block_last_offset(w.data(), w.size() - 2, 0, 0) == -1);
    CHECK(spirv_block_last_offset(nullptr, 0, 0, 0) == -1);
}
