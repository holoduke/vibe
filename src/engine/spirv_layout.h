#pragma once
// DO THE SHADERS ON DISK BELONG TO THIS EXE? (2026-12-04; no engine types; tests/test_spirv_layout.cpp)
//
// The owner, about the second machine: "i dont see a road. just dirt ... around the concrete block of
// fuelstation quite some artifacts. holes and grass in the air". The copy there was made while a build
// ran here. The scene block (shaders/scene_ubo.glsl <-> vk_engine/scene_ubo.h) had grown twice that day,
// in its middle: an exe of one moment with compiled shaders of another reads every member after the
// change from the wrong place - the roads' junctions, the level's ground shapes, the water, where people
// stand - and nothing says so: the picture is simply wrong in a dozen places.
//
// The check: the scene block's LAST member is `layout_end`, in both declarations, and stays last. The
// shader `layout_probe.comp` reads it; here its compiled file is read and the member's byte offset taken
// from it (spirv_block_last_offset: the highest Offset among the members of the uniform block at a
// set / binding - the optimiser may drop unused members and all names, it never moves one). The engine
// compares that with offsetof(SceneUBO, layout_end) at start-up (vk_engine/descriptors.cpp) and stops
// with words when they differ, or when the probe is not there (a shaders folder older than this check).
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace vibe {

// The highest member Offset of the struct behind the Uniform variable decorated (set, binding).
// -1: not valid SPIR-V, or no such block.
inline int spirv_block_last_offset(const uint32_t* w, size_t n, uint32_t set, uint32_t binding) {
    if (!w || n < 5 || w[0] != 0x07230203u) return -1;
    enum : uint32_t { OpTypeStruct = 30, OpTypePointer = 32, OpVariable = 59, OpDecorate = 71, OpMemberDecorate = 72,
                      DecBinding = 33, DecDescriptorSet = 34, DecOffset = 35, StorageUniform = 2 };
    std::unordered_map<uint32_t, uint32_t> set_of, binding_of, pointee, var_type;      // by id
    std::unordered_map<uint32_t, int> last_offset;                                     // by struct id
    std::vector<uint32_t> vars;
    for (size_t i = 5; i < n;) {
        const uint32_t op = w[i] & 0xFFFFu, len = w[i] >> 16;
        if (len == 0 || i + len > n) return -1;
        const uint32_t* a = w + i;
        if (op == OpDecorate && len >= 4 && a[2] == DecDescriptorSet) set_of[a[1]] = a[3];
        else if (op == OpDecorate && len >= 4 && a[2] == DecBinding) binding_of[a[1]] = a[3];
        else if (op == OpMemberDecorate && len >= 5 && a[3] == DecOffset) {
            auto it = last_offset.find(a[1]);
            if (it == last_offset.end() || int(a[4]) > it->second) last_offset[a[1]] = int(a[4]);
        }
        else if (op == OpTypePointer && len >= 4) pointee[a[1]] = a[3];
        else if (op == OpVariable && len >= 4 && a[3] == StorageUniform) { var_type[a[2]] = a[1]; vars.push_back(a[2]); }
        i += len;
    }
    for (uint32_t v : vars) {
        const auto s = set_of.find(v), b = binding_of.find(v);
        if (s == set_of.end() || b == binding_of.end() || s->second != set || b->second != binding) continue;
        const auto p = pointee.find(var_type[v]);
        if (p == pointee.end()) continue;
        const auto o = last_offset.find(p->second);
        if (o != last_offset.end()) return o->second;
    }
    return -1;
}

}  // namespace vibe
