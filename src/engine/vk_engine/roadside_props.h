#pragma once

// The roadside's breakable things as the breaking sees them (2026-12-04): where each stands, its own frame, its
// posts and plate, and its loose part as meshes and boxes. Written by highway_furniture.cpp (road signs, stop
// signs, street lamps, reflector posts) and race_track.cpp (the track's marker posts, corner boards and bales);
// read by roadside_break.cpp. Home coordinates (the home chart's).

#include "engine/physics_world.h"
#include "engine/prop_break.h"
#include "game/level.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace vibe::roadside {

struct Item {
    uint32_t id = 0;
    prop_break::Kind kind = prop_break::Kind::SignPlate;
    glm::vec3 o{0.0f};                     // its frame's origin (the road's level beside it, under its middle)
    glm::vec3 ax{1.0f, 0.0f, 0.0f};        // its own x (level)
    glm::vec3 az{0.0f, 0.0f, 1.0f};        // its own z (level): a sign's face, a lamp's arm
    int   posts = 1;
    float post_x[2] = { 0.0f, 0.0f };      // along x
    float post_r = 0.05f;                  // half its thickness
    float post_y0 = 0.0f, post_y1 = 2.0f;  // the post from where it leaves the ground to its top (own frame)
    glm::vec3 plate_c{0.0f}, plate_h{0.0f};   // the plate / board (own frame box; zero: none)
    glm::vec3 head_c{0.0f}, head_h{0.0f};     // a lamp's head
    float com_h = 1.0f, len = 2.0f;        // its loose part's middle and length over its foot (for the spin of a blow)
};

// What a car meets of a post (2026-12-05): hw_rail_boxes gives a sign's or a stop sign's post to the cars as a square
// box of half side kCarPostHalf, a lamp's pole kCarLampHalf (thicker than they are: a fast car's corner must not pass
// one between two steps). The breaking tests the car against the round that holds that square (car_round) - against
// the thin post itself, a car's corner met the square's edge and was stopped dead without the post ever breaking.
constexpr float kCarPostHalf = 0.09f, kCarLampHalf = 0.12f;
inline float car_round(const Item& it) {
    const float half = (it.kind == prop_break::Kind::LampPost || it.kind == prop_break::Kind::LightPole) ? kCarLampHalf
                     : (it.kind == prop_break::Kind::SignPlate || it.kind == prop_break::Kind::SignBoard) ? kCarPostHalf : 0.0f;
    return std::max(std::max(it.post_r, 0.05f), half * 1.4143f);
}

// THE ROAD'S (highway_furniture.cpp): everything breakable within `reach` (on the ground plan) of `at`, whatever
// state it is in; one by id; its loose part in its own frame - `whole` from under the ground (a sign that stands
// loose: shot, swinging) or from the break up (fallen) - as meshes with their materials and boxes for the physics;
// the roadside chunk that draws it whole (VulkanEngine::hw_chunks_ id; -1: none).
void road_items_near(glm::vec3 at, float reach, std::vector<Item>& out);
bool road_item(uint32_t id, Item& out);
void road_piece(uint32_t id, bool whole, std::vector<game::LevelMesh>& meshes, std::vector<PhysicsWorld::StaticBox>& boxes);
int  road_chunk_of(uint32_t id);

// THE RACE TRACK'S (roadside_break.cpp; race_track.cpp hands them over at start-up): a kit piece's meshes in its
// own frame (x along `ax`, z along `az`, y up from `base`), its kind; the pieces that stand whole are drawn by
// 128 m cell (roadside chunks kTrackId + cell).
void track_add(prop_break::Source src, prop_break::Kind kind, const std::string& piece_name, const std::vector<game::LevelMesh>& meshes, glm::vec3 base, glm::vec3 ax, glm::vec3 az, int walk_col = -1, float lift = 0.0f);      // (walk_col: its box in the level's colliders, -1 none; lift: what of base.y is over the ground - one that lies on another)
int  track_walk_col(uint32_t id);      // (that box, to be taken out when it falls; -1 none)
void track_items_near(glm::vec3 at, float reach, std::vector<Item>& out);
bool track_item(uint32_t id, Item& out);
void track_piece(uint32_t id, bool whole, std::vector<game::LevelMesh>& meshes, std::vector<PhysicsWorld::StaticBox>& boxes);
int  track_cell_of(uint32_t id);
int  track_cells();
glm::vec3 track_cell_middle(int cell);
void track_cell_meshes(int cell, std::vector<game::LevelMesh>& out);
void track_boxes(glm::vec3 at, float reach, std::vector<PhysicsWorld::OrientedBox>& out);      // (what stands of the boards and bales: solid for cars)

// Both (roadside_break.cpp).
inline void items_near(glm::vec3 at, float reach, std::vector<Item>& out) { road_items_near(at, reach, out); track_items_near(at, reach, out); }
inline bool is_track(uint32_t id) { const auto s = prop_break::source_of(id); return s == prop_break::Source::TrackPost || s == prop_break::Source::TrackBoard || s == prop_break::Source::TrackBale; }
inline bool item(uint32_t id, Item& out) { return is_track(id) ? track_item(id, out) : road_item(id, out); }
inline void piece(uint32_t id, bool whole, std::vector<game::LevelMesh>& m, std::vector<PhysicsWorld::StaticBox>& b) { if (is_track(id)) track_piece(id, whole, m, b); else road_piece(id, whole, m, b); }

}  // namespace vibe::roadside
