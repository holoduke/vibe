#pragma once
// Story scenes (vk_engine/story/story.cpp): their state. vk_engine.h knows only the name (story_); made on first
// use. The rules and the file's grammar: game/story_seq.h, game/story_lizard.h; docs/ARCHITECTURE.md "Story and cutscenes".
#include "engine/vk_engine.h"
#include "anim/character_animator.h"   // (MpAvatar holds one: the seated player's drawn body)
#include "game/story_lizard.h"
#include "game/story_seq.h"

#include <string>
#include <vector>

namespace vibe {

struct VulkanEngine::StoryState {
    game::story::Seq seq;
    std::string name;
    bool active = false;
    float t = 0.0f;                     // the scene's clock (seconds)
    float preroll = 0.0f;               // black at t = 0 while the place streams in, before the clock runs
    bool ending = false; float end_k = 0.0f;
    // what the player had before (given back at the end)
    RtSettings saved_rt{};
    float saved_season_w[4] = {};
    glm::vec3 saved_pos{0.0f}; float saved_yaw = 0.0f, saved_pitch = 0.0f;
    bool saved_fly = false, saved_holster = false;
    // the actors as they are now
    struct Live {
        int kind = 0;                   // 0 other, 1 bus, 2 lizard, 3 stone, 4 the player seated, 5 a seated passenger
        glm::vec3 pos{0.0f}; float yaw = 0.0f; float speed = 0.0f;
        glm::mat4 frame{1.0f};          // a bus: its frame as drawn (rocket.cpp bus_body_frame: tilted on its wheels) - what rides in it
        int look = 0;                   // a passenger: npc::View::look
        bool gone = false;              // a bus past the end of its rails: out of the scene (not drawn, not in the traffic's way)
        std::vector<glm::vec3> path;    // world points (a bus on rails)
        game::story::Lizard liz;
        std::vector<game::story::LizardAct> acts;
        float dust_acc = 0.0f;
    };
    std::vector<Live> live;
    // the camera
    game::story::CamOut cam;
    int last_shot = -1;
    glm::vec3 eye{0.0f}; glm::mat4 view{1.0f}; float fov = 40.0f; bool have_view = false;
    // sound
    size_t next_cue = 0;
    uint32_t music = 0;
    struct Src { uint32_t id = 0; int follow = -1; glm::vec3 at{0.0f}; float until = -1.0f, vol = 1.0f; bool music_like = false; };
    std::vector<Src> srcs;
    std::vector<size_t> typed_heard;                 // a typed card's letters whose key has been heard (story_tick)
    // keys
    bool prev_skip = true;
    // the props' models (loaded once)
    bool props_tried = false;
    std::vector<CastleMeshGpu> liz_proto[game::story::liz::kParts];
    std::vector<CastleMeshGpu> stone_proto;
    struct PropInst { int actor = -1; std::vector<CastleMeshGpu> parts[game::story::liz::kParts]; std::vector<CastleMeshGpu> stone; bool drawn = false, tongue = false; };
    std::vector<PropInst> props;
    // the ground round the stone (make_lizard.py pebbles.mesh; story_props_setup lays it): a model per zone, the parts as laid
    std::vector<std::vector<CastleMeshGpu>> dress_proto; std::vector<std::string> dress_names;
    std::vector<CastleMeshGpu> dressing;
    glm::vec3 stone_c{0.0f}; float stone_top = 0.0f; glm::vec2 stone_r{0.18f, 0.14f}; float stone_yaw = 0.0f; bool has_stone = false;
    // the stone's top as a height grid of its own triangles (its frame: x right, z back; 1 cm cells) - what the lizard stands on
    std::vector<float> stone_h; glm::vec2 stone_g0{0.0f}; int stone_nx = 0, stone_nz = 0;
    static constexpr float kStoneCell = 0.01f;
    // the close ground round the stone (2026-12-11, liz3; story_props_setup): a fine mesh of earth laid over the ground as
    // drawn - its model (built once), and its heights (world, 5 mm cells from ground_g0) for what lies or walks on it
    std::vector<CastleMeshGpu> ground_proto;
    std::vector<float> ground_h; glm::vec2 ground_g0{0.0f}; int ground_n = 0;
    static constexpr float kGroundCell = 0.005f, kGroundR = 0.90f;
    // the player's body seated in the scene (kind 4), drawn as a body seen from outside (as tps.cpp draws his own)
    MpAvatar body_av; glm::mat4 body_prev{1.0f}; bool body_have_prev = false;
};

}  // namespace vibe
