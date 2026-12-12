#pragma once
// The animation lab (player/animlab.cpp, docs/animation/animlab.md): the two things code outside the engine class asks.
namespace vibe {
// main.cpp, before the engine exists: with --animlab (or VIBE_ANIMLAB set) the switches of what the lab does not need
// (NPCs, place packages, the beach ...), each only when the caller has not set it; and VIBE_ANIMLAB=1 if unset.
void animlab_preset_env();
// VIBE_ANIMLAB is set: the game starts in the lab (read once).
bool animlab_active();
}  // namespace vibe
