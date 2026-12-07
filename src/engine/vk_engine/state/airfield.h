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
    // Read once at start from assets/airfield/airfield.col (small): world positions.
    std::vector<collision::AABB> cols;          // colliders (given out only while the model is in)
    std::vector<glm::vec3> lamps;               // floodlights, street lamps, the gate's lamps: night
    std::vector<glm::vec4> room_lights;         // in the rooms: also by day
    std::vector<glm::vec4> stands;              // where aircraft stand: x, y (floor), z, yaw
    glm::vec3 base{0.0f};                       // the model's origin in the world
    // THE MODEL, STREAMED: read on a worker when the eye comes within kIn of the field, made into
    // GPU parts a few a frame, swapped in; given back beyond kOut (and out of home's chart).
    enum Stage { Out, Reading, Building, In };
    Stage stage = Out;
    std::future<std::vector<game::MeshGroup>> job;
    // THE FAR STAND-IN (engine/far_model.h, 2026-12-07): the model's coarse levels merged by material, made on a worker
    // at start-up and drawn whenever the model itself is not in - before, nothing of the place was drawn out there.
    std::future<std::vector<game::LevelMesh>> far_job;
    std::vector<CastleMeshGpu> far_parts;
    bool far_asked = false;
    std::vector<game::MeshGroup> groups;        // (while building)
    size_t next = 0;
    std::vector<CastleMeshGpu> parts, building;
    // DETAIL BY DISTANCE: how far each part is drawn (0: always; the vehicles, the parked aircraft,
    // the fence's wire, the rooms' furniture are cut into 128 m tiles and drawn only near: airfield.cpp
    // af_draw_dist); which of them are drawn now (with some slack either way).
    std::vector<float> part_dist, building_dist;
    std::vector<uint8_t> shown;
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;
    size_t tris = 0;
    bool   warned = false;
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
    float  next_departure = 25.0f;
    int    based = 0;
};

} // namespace vibe
