#pragma once
// The power station (vk_engine/places/power_station.cpp; its place: engine/power_station.h) and the power lines
// (vk_engine/places/power_lines.cpp; the rules: engine/power_line.h): what the engine holds of them.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct and holds a
// pointer to it (power_). Created by power_init(), freed by power_destroy().

#include "engine/vk_engine.h"
#include "engine/power_line.h"
#include "game/level.h"

#include <future>
#include <utility>
#include <vector>

namespace vibe {

struct VulkanEngine::PowerState {
    // ---- THE STATION. Read once at start from assets/power/station.col (small): world positions.
    glm::vec3 base{0.0f};                       // the model's origin in the world
    bool   col_ok = false;
    std::vector<glm::vec3> lamps;               // the floodlights: night
    std::vector<glm::vec4> room_lights;         // under the canopies, in the cabins (w: strength)
    std::vector<glm::vec3> beacons;             // the red aviation lights (towers, stack, domes)
    struct Tower { glm::vec3 foot; float r, h; };
    std::vector<Tower> towers;                  // the cooling towers: where the steam rises
    glm::vec3 gate{0.0f};
    glm::vec3 line_at{0.0f};                    // the switchyard's line gantry: the middle under its beam
    // THE MODEL, STREAMED (as the quarry's): read on a worker when the eye comes near, made into GPU parts a
    // few a frame, swapped in; given back beyond. Until then its FAR version stands there (a few thousand
    // triangles, always loaded): the towers on the horizon.
    enum Stage { Out, Reading, Building, In };
    Stage stage = Out;
    std::future<std::vector<game::MeshGroup>> job;
    std::vector<game::MeshGroup> groups;
    size_t next = 0;
    std::vector<CastleMeshGpu> parts, building, far_parts;
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;
    size_t tris = 0, far_tris = 0;
    bool   warned = false, far_tried = false;
    double t_asked = 0.0;

    // ---- THE LINES (engine/power_line.h): the level's file placed once at start (numbers only), the
    // towers drawn through an object field, the wires near the eye as ribbons and - nearest - as real tubes.
    power::Network net;
    power::Index   index;
    std::vector<power::KindDef> kinds;
    std::vector<uint8_t> sup_sub;               // per support: 1 = a substation's gantry (no tower model)
    struct Sub { glm::vec3 at; int turns; };
    std::vector<Sub> subs;
    std::vector<glm::vec3> line_lamps;          // the substations' yard lamps
    std::vector<glm::vec3> line_beacons;        // the tall towers' peaks
    bool   lines_ok = false, kinds_made = false;
    int    obj_kind[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };      // sus, tall, ang, ball_r, ball_w, sub
    struct Ball { glm::vec3 p; uint8_t white; };
    std::vector<Ball> balls;
    // the wires as tubes, for the spans nearest the eye (their shadows, and the wire from close by)
    struct Near { uint32_t span; std::vector<CastleMeshGpu> part; };
    std::vector<Near> near_spans;
    std::vector<uint32_t> scratch;
    // VIBE_LOG_POWER
    double fx_us = 0.0; uint32_t fx_frames = 0; size_t fx_wires = 0, fx_spans = 0;
};

}  // namespace vibe
