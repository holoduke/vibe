#pragma once
// Story scenes (vk_engine/story/story.cpp): their state. vk_engine.h knows only the name (story_); made on first
// use. The rules and the file's grammar: game/story_seq.h, game/story_lizard.h; docs/ARCHITECTURE.md "Story and cutscenes".
#include "engine/vk_engine.h"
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
        int kind = 0;                   // 0 other, 1 bus, 2 lizard, 3 stone
        glm::vec3 pos{0.0f}; float yaw = 0.0f; float speed = 0.0f;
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
    // keys
    bool prev_skip = true;
    // the props' models (loaded once)
    bool props_tried = false;
    std::vector<CastleMeshGpu> liz_proto[game::story::liz::kParts];
    std::vector<CastleMeshGpu> stone_proto;
    struct PropInst { int actor = -1; std::vector<CastleMeshGpu> parts[game::story::liz::kParts]; std::vector<CastleMeshGpu> stone; bool drawn = false, tongue = false; };
    std::vector<PropInst> props;
    glm::vec3 stone_c{0.0f}; float stone_top = 0.0f; glm::vec2 stone_r{0.18f, 0.14f}; float stone_yaw = 0.0f; bool has_stone = false;
};

}  // namespace vibe
