#pragma once
// THE ENGINE'S HEALTH FROM THE DAMAGE (2026-12-05; the owner: "cars are breaking too quickly ... the engine goes off
// too quickly"). One pure function for vk_engine/car_damage.cpp car_engine_health and its tests (tests/test_recovery.cpp).
//
// What a blow does (engine/car_damage.cpp: the cage is pushed in by (closing speed - 2.5 m/s) x 0.04 m per m/s, over the
// car's toughness, at most 0.5 m a blow) and what the engine made of it, a normal car (toughness 1), head on:
//
//   closing      crush    before (2026-11-28)          now
//   20 km/h      0.12 m   88 %                          100 %
//   30 km/h      0.23 m   51 %, smoking                 100 % (the owner: "a 30 km/h front hit must leave it running")
//   40 km/h      0.35 m   16 %, smoking, 40 % power     79 %
//   45 km/h      0.40 m   9 %, barely running           56 %, smoking
//   48 km/h+     0.43 m+  dead                          ...
//   50 km/h      0.46 m   dead                          39 %, smoking
//   55 km/h      0.50 m   dead                          dead
//   60 km/h+     0.50 m   dead                          dead ("a heavy front hit of 60 km/h may stop it")
//
// Blows add up: two at 30 km/h in the same place crush the bay ~0.47 m - it runs (30 %), smoking. A jeep (toughness
// 1.4) keeps running at 60 km/h (0.40 m: 53 %); the truck (2.0) at 80 km/h (57 %).
#include <algorithm>

namespace vibe::car_engine {

constexpr float kDead = 0.08f;           // below this it has died (car_engine_power)
constexpr float kSmoke = 0.75f;          // below this the bonnet smokes (car_damage_tick)

inline float smooth(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

// `bay`: how far the engine bay (the front third of the cage) is pushed in at most, metres; `any`: anywhere.
inline float health(float bay, float any) {
    return std::clamp(1.0f - 0.60f * smooth(0.26f, 0.47f, bay) - 0.40f * smooth(0.45f, 0.50f, bay) - 0.20f * smooth(0.45f, 0.90f, any), 0.0f, 1.0f);
}
// The crush of one blow at a closing speed (m/s) - engine/car_damage.cpp's rule, here for the tests' table.
inline float crush_of(float closing, float toughness = 1.0f) { return closing <= 2.5f ? 0.0f : std::min(0.5f, (closing - 2.5f) * 0.04f / std::max(toughness, 0.1f)); }

}  // namespace vibe::car_engine
