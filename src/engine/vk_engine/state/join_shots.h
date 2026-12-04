#pragma once

// The road joins' pictures (vk_engine/places/join_shots.cpp, VIBE_JOIN_SHOTS): what other files ask of them.

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <string>

namespace vibe::join_shots {

// The ground's wetness held for the run (-1: not asked for) - environment.cpp, as VIBE_TEST_WET.
float wet();
// A car's dipped beam standing on the join's seam (the night pictures): false when none - descriptors.cpp, the
// slot of jeep_headlights.
bool beam(glm::vec4& pos, glm::vec4& dir, glm::vec4& col);
// A picture was written (screenshot.cpp): when it is a join's, its two patches are measured and logged.
void measure(const uint8_t* rgb, uint32_t w, uint32_t h, const glm::mat4& vp, const std::string& path);

}  // namespace vibe::join_shots
