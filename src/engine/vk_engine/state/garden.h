#pragma once
// Garden and house plants (vk_engine/garden_world.cpp, engine/garden.h): what the engine holds of them.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct and
// holds a pointer to it (garden_). Created by the first planter / pot line, freed by garden_destroy().

#include "engine/vk_engine.h"
#include "engine/garden.h"

#include <vector>

namespace vibe {

struct VulkanEngine::GardenState {
    std::vector<garden::Spot> spots;     // every plant of every building's planters and pots (world)
};

}  // namespace vibe
