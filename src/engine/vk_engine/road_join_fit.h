#pragma once
// A model's paving fitted at the road joins (engine/road_joins.h "THE EDGE OF A MODEL'S PAVING AT A JOIN";
// vk_engine/places/join_shots.cpp): call it on a mesh whose vertices are in the world's coordinates, before it is
// handed to the GPU. A mesh that reaches no fitted join is left as it is.
namespace vibe::game { struct LevelMesh; }
namespace vibe::road_joins { void fit_mesh(game::LevelMesh& m, float water_level, int octaves); }
