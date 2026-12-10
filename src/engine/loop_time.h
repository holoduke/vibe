#pragma once
// A CLIP'S PLACE ON THE CALLER'S CLOCK WITHOUT A JUMP (2026-12-10, agent "left"; tests tests/test_loop_time.cpp [looptime]).
// A layer played on the caller's clock (CharacterAnimationInput::layer_time) is not faded at its wrap by the animator, and a
// clip not made to loop jumps from its last frame to its first there - the bar group talker's elbow (vk_engine/npc_world.cpp,
// the calm arm layer). Forward and then backward, the place goes on smoothly for ever: 0 .. len .. 0 .. len.
#include <cmath>

namespace looptime {

// The place in a clip of length `len` at the running time `x` (both seconds), back and forth.
inline double back_and_forth(double x, double len) {
    if (!(len > 0.0)) return 0.0;
    double u = std::fmod(x, 2.0 * len);
    if (u < 0.0) u += 2.0 * len;
    return u < len ? u : 2.0 * len - u;
}

}  // namespace looptime
