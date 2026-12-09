#pragma once
// The airfield (vk_engine/airfield.cpp; its place and ground: engine/airfield.h): what the engine
// holds of it.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct and
// holds a pointer to it (airfield_). Created by airfield_init(), freed by airfield_destroy().

#include "engine/vk_engine.h"
#include "game/level.h"
#include "game/collision.h"

#include <glm/glm.hpp>

#include <future>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

struct VulkanEngine::AirfieldState {
    // (The place itself - model, colliders, lamps - is the package `airfield`: package_stream.cpp. Here: what its own code holds.)
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;
    std::vector<glm::vec4> stands;              // where aircraft stand: x, y (floor), z, yaw
    glm::vec3 base{0.0f};                       // the model's origin in the world
    // The aircraft based here (airfield_jets_tick): how many are out and when the next one goes.
    float  jet_lift = 0.0f;                     // the parked aircraft stand this high on their landing gear (vehicles.col "jetlift")
    // The flying aircraft's landing gear (assets/airfield/jetgear.mesh): in the model's own frame,
    // drawn with its matrix; made on first use. legs: how far it goes up into the body when raised.
    // kind: 0 the legs' tops (fixed to the body), 1 a leg's lower part (slides with the strut), 2 its
    // wheels (turn about the axle). leg: 0 the nose, 1 left, 2 right. Each a mesh part with its own
    // ray-tracing structure, shared by every aircraft that is drawn as parts (below).
    struct GearPart { CastleMeshGpu part; int kind = 0, leg = 0; };
    std::vector<GearPart> gear;
    bool  gear_tried = false;
    float gear_legs = 1.6f;
    glm::vec3 axle[3] = { glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f) };   // the axles' middles, model frame
    float wheel_r[3] = { 0.5f, 0.7f, 0.7f };                                      // the wheels' radius, model units
    // THE AIRCRAFT AS PARTS (near the eye: drawn, shadowed and traced like any mesh part): the model's
    // primitives in its own frame, with ray-tracing structures; and this frame's copies of them and of
    // the gear, placed (CastleMeshGpu::xf), for the aircraft within kJetPartsReach (four at most).
    std::vector<CastleMeshGpu> jet_body;
    std::vector<CastleMeshGpu> jet_inst;
    uint64_t inst_frame = ~0ull;
    // Tyre smoke where a wheel touched down.
    struct Puff { glm::vec3 p; float age, size; };
    std::vector<Puff> puffs;
    // The access road's last stretch, from the terrace to the junction's paving on the coast road: laid on
    // the ground as it is drawn (made at start from the ground function; given to the model's parts).
    std::vector<game::MeshGroup> mouth;
    std::vector<CastleMeshGpu> mouth_parts;     // ... on the card while the field is near
    float  next_departure = 25.0f;
    int    based = 0;
};

} // namespace vibe
