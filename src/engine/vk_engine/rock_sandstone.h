#pragma once
// WHITE SANDSTONE (2026-12-01): large areas of pale cross-bedded sandstone formations - slickrock
// domes, a wind-scooped "wave" ridge, hoodoos, a butte, a mesa, an arch, fins, a honeycombed
// (tafoni) block - in a sandstone country by the stream's lower valley and in stretches along
// the river's banks. The kit: tools/rocks/make_formations.py --set sand -> assets/rocks/sand.rockf
// + sand_bake.bin (a sixth kit after the water-worn one; its bake carries the ALBEDO's key -
// shaders/rock_form.glsl rf_sand_colour, normal index -11). The rule and the streaming:
// rock_sandstone.cpp. Where it is (the ground turns sandy cream there too): sand_ground, twin of
// shaders/sandstone_region.glsl.
#include "engine/vk_engine/rock_formations.h"

namespace vibe::rockf {

// How much of the sandstone country (x, z) is in, 0..1 (home coordinates). Thread-safe.
float sand_ground(float x, float z);

// The kit, appended after the others (only after the water-worn kit: the bakes merge in that
// order - rock_bake.cpp). False when the file is missing or holds no sandstone piece.
bool load_sand_kit(const char* path);
int  sand_base();                               // -1: no sandstone kit

// The formations round the camera, made per 96 m cell on a worker (nearest first) within 1.4 km
// and given back beyond 1.65 km. They live in a FIXED block of kSandSlots slots (so the index of
// every formation after them - the cliff walls - never moves); an empty slot has piece -1; a
// slot's generation changes whenever it is emptied or filled. Formations: why 12, look 2.
constexpr size_t kSandSlots = 1500;
bool sand_stream(const CliffEnvFor& env_for, glm::vec3 eye);     // true when the slots changed
void sand_wait();
const std::vector<Inst>& sand_slots();         // kSandSlots long once the kit is loaded, else empty
const std::vector<uint32_t>& sand_slot_gen();

}  // namespace vibe::rockf
