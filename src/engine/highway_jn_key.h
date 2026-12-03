#pragma once
// WHAT OF A JUNCTION'S RECORD THE GROUND DEPENDS ON (2026-12-03).
//
// The road field (engine/highway.h bake) is made again whenever the camera has come 600 m from
// its middle. It counts metres along a road from a reference of its own (s_ref: the nearest
// road's metres at the new middle, a whole number of 12 m dash periods - "the pattern keeps its
// place"), and the junctions' records for the shaders (scene.hw_jn, four vec4 a junction) hold
// their metres from that same reference: [1].z for a lane's junction, [2].x and [2].z for a dirt
// road's or a paved side road's mouth. So with every new field those numbers change by a
// multiple of 12 m - and nothing on the ground does: field and record have moved together.
//
// The baked ground texture (vk_engine/terrain_bake.cpp) hashed the records as they are, took
// every new field for a change of the material, and drew all ten of its pictures again - 42
// million texels over 33 frames, three times on the coast drive, the GPU's frames 5 - 8 ms
// longer for half a second each time. It hashes this key instead: the record with those
// numbers taken modulo the dash period (in 1/32 m).
//
// Keep in step with highway.cpp bake() "The records" (the kinds: highway.h Junction::Kind).
#include <cmath>

#include <glm/glm.hpp>

namespace highway {

constexpr float kJnKeyPeriod = 12.0f;        // the dash period s_ref is a whole number of (highway.cpp bake)

// A number of metres counted from the field's reference -> its place in the dash period, in 1/32 m.
inline float jn_key_metres(float m) {
    const float p = m - kJnKeyPeriod * std::floor(m / kJnKeyPeriod);
    const float q = std::round(p * 32.0f);
    return q >= kJnKeyPeriod * 32.0f ? 0.0f : q;
}

// rec: one junction's four vec4 (scene.hw_jn[4 r] ..). key: 16 floats to hash.
inline void jn_bake_key(const glm::vec4* rec, float key[16]) {
    for (int q = 0; q < 4; ++q)
        for (int c = 0; c < 4; ++c) key[4 * q + c] = rec[q][c];
    const int kind = int(rec[1].x + 0.5f);
    if (kind == 1) key[4 * 1 + 2] = jn_key_metres(rec[1].z);                     // kLane: the lane's metres at J
    if (kind == 3 || kind == 5) {                                                // kDirtMouth, kSideMouth
        key[4 * 2 + 0] = jn_key_metres(rec[2].x);                                // the highway's metres at J
        key[4 * 2 + 2] = jn_key_metres(rec[2].z);                                // the side road's
    }
}

}  // namespace highway
