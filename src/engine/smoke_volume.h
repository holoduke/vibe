// The air behind a smoking car, as the fluid grid sees it (vk_engine/smoke_volume.cpp runs the grid,
// shaders/smoke_fluid.comp is the passes; car_smoke.cpp fills this every frame). Plain data and the
// one rule of where the grid lies - so that the rule can be tested without a GPU.
#pragma once
#include <glm/glm.hpp>
#include <cmath>
#include <vector>

namespace vibe::smokevol {

constexpr int   kNX = 48, kNY = 24, kNZ = 48;
constexpr float kCell = 0.2f;                 // metres (9.6 x 4.8 x 9.6 m)
constexpr int   kMaxSources = 8;

struct Source { glm::vec3 pos{0.0f}; float radius = 0.4f; glm::vec3 vel{0.0f}; float heat = 0.0f; };

struct Inputs {
    bool      on = false;                     // a car is smoking (or did within the last seconds)
    glm::vec3 focus{0.0f};                    // the middle of the grid's footprint (a little behind the car)
    float     floor_y = 0.0f;                 // the road there
    bool      box = false;                    // the car's body, solid
    glm::vec3 box_c{0.0f}, box_x{1.0f, 0.0f, 0.0f}, box_z{0.0f, 0.0f, 1.0f}, box_half{1.0f}, box_vel{0.0f};
    std::vector<Source> src;
};
inline Inputs& inputs() { static Inputs in; return in; }

// Cell (0,0,0)'s corner, in whole cells: the grid moves in steps of a cell so that the air in it
// stays where it is in the world. Two cells of it lie under the road (the floor is solid).
inline glm::ivec3 origin_cell(glm::vec3 focus, float floor_y) {
    return glm::ivec3(int(std::floor(focus.x / kCell)) - kNX / 2, int(std::floor(floor_y / kCell)) - 2, int(std::floor(focus.z / kCell)) - kNZ / 2);
}
inline glm::vec3 origin_world(glm::ivec3 c) { return glm::vec3(c) * kCell; }

}  // namespace vibe::smokevol
