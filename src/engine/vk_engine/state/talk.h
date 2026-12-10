#pragma once
// Talking to people (vk_engine/people/talk.cpp): its state. vk_engine.h knows only the name (talk_); made on first
// use. TalkPerson is what npc_world.cpp's posing reads for the one person who is talked to (talk_person()).
#include "engine/vk_engine.h"
#include "game/dialog.h"
#include "game/film_shot.h"

#include <future>
#include <string>
#include <vector>

namespace vibe {

// How the person talked to is posed this frame (world space; npc_world.cpp turns it into the animator's inputs).
struct TalkPerson {
    uint16_t  id = 0xFFFF;             // the view (npc::View::id); 0xFFFF: nobody
    const char* clip = nullptr;        // a loop to play instead of her own (nullptr: the plain stand); "": her own
    bool      own_clip = false;        // keep what she would play (the serve's work at the back bar)
    glm::vec3 look{0.0f};              // where she looks (the player's eyes)
    float     look_w = 50.0f;          // how fixed (50: always)
    uint32_t  look_id = 0;
    int       gesture = 0;             // anim::Gesture's number
    uint32_t  gesture_seq = 0;
    float     gesture_amp = 1.0f, gesture_rate = 1.0f, gesture_blend = 0.0f;      // (calm talk: engine/talk_calm.h; character_animator.h)
    float     hand_env = 0.0f;         // (calm talk: the line's gesture as the right hand turning up on the counter, 0 .. 1 - talk_calm.h hand_env)
    glm::vec3 point_at{0.0f};          // Gesture::Point's target
    int       emotion = 1;             // npc_world.cpp kEmotions (= game/dialog.h kMoods)
    float     jaw = 0.0f, wide = 0.0f, brow = 0.0f;      // added to the face: the mouth while speaking, the brows' lift
    bool      cup = false;             // a glass in her right hand (the serve)
    bool      reach = false;           // the right hand out to `reach_at` (the glass put down)
    glm::vec3 reach_at{0.0f};
};

struct VulkanEngine::TalkState {
    // the dialogues read (assets/world/*.dialog)
    bool loaded = false;
    std::vector<game::dialog::Dialog> dialogs;
    // the talk now
    game::dialog::Runner run;
    int        dlg = -1;
    uint16_t   who = 0xFFFF;           // the person's view id
    std::string name, role;
    bool       female = true;
    bool       player_woman = false;   // the player is on the woman's body: his lines are her recordings (dialog.h player_voice_file)
    double     t = 0.0;                // seconds since the talk began
    float      line_t = 0.0f;          // seconds since the present line / phase began
    int        seen_entered = -1;
    game::dialog::Phase seen_phase = game::dialog::Phase::Done;
    float      side = 1.0f;            // the 180-degree line's side
    // the camera
    float      blend = 0.0f;           // 0 the game's camera .. 1 the film's (in at the start, out at the end)
    bool       leaving = false;        // blending back out
    game::dialog::Shot shot = game::dialog::Shot::Ots;
    game::film::Pose  cam;             // this shot's camera, kept clear of walls
    glm::vec3  start_eye{0.0f}, start_fwd{0.0f, 0.0f, -1.0f};
    float      start_fov = 70.0f;
    glm::vec3  out_eye{0.0f}, out_fwd{0.0f, 0.0f, -1.0f};      // the film camera when the way out began
    float      out_fov = 40.0f;
    bool       cut = false;            // this frame's camera is somewhere else (the upscaler's history starts again)
    glm::vec3  npc_eye{0.0f}, player_eye{0.0f};                // the two heads, eased
    bool       heads_set = false;
    // a clear view of her face (film_shot.h "A CLEAR VIEW OF THE FACE"): the place's triangles near the two (taken
    // when the talk begins), the present shot's move, and whether it is to be found again (a cut, a new line)
    std::vector<glm::vec3> sight_tris;
    std::future<std::vector<glm::vec3>> sight_job;      // (a streamed place's triangles near the two, on their way from its files: package_stream.cpp pkg_triangles_near)
    game::film::Fix fix;
    bool       refit = true;
    // the choices
    int        sel = 0;
    float      sel_anim[game::dialog::kMaxChoices]{};
    float      choices_t = 0.0f;
    // the keys (edges) and what is swallowed after the talk
    InputFrame::Nav prev_nav{};
    bool       prev_e = false, prev_esc = false, prev_fire = false, prev_n[3]{};
    bool       swallow = false;
    float      mouse_x = -1.0f, mouse_y = -1.0f;
    float      sel_box[game::dialog::kMaxChoices][4]{};          // the choices' boxes on the screen (talk_hud; the mouse picks by them)
    bool       test_force = false;     // (VIBE_TEST_TALK: talk_use within 8 m, wherever the player looks)
    // the player before the talk
    bool       was_holstered = false, was_tps = false;
    float      player_yaw0 = 0.0f;
    // the serve
    float      serve_t = -1.0f;        // seconds into the serve (-1: none)
    std::string serve_what;
    bool       glass_on = false;       // a glass stands on the counter
    glm::vec3  glass_at{0.0f};
    float      glass_t = 0.0f;         // seconds it has stood (it goes when the player walks off)
    int        glass_kind = 0;
    glm::vec3  counter_at{0.0f};       // the counter's top between the two (found by a ray)
    // money shown
    std::string paid_text; float paid_t = -10.0f;
    // what she does this frame
    TalkPerson person;
    uint32_t   calm_seq = 0;           // the line whose arm gesture has begun (engine/talk_calm.h)
    double     calm_at = -100.0;       // when it began (seconds on the talk's clock t)
    // the test hook (VIBE_TEST_TALK / _PICK / _SHOTS)
    int        test_at = -1;
    std::vector<int> test_picks;
    size_t     test_pick_i = 0;
    std::string test_shots;            // a prefix: a picture at each new line / choice
    int        test_shot_n = 0;
    float      test_shot_wait = -1.0f;
    std::string test_shot_tag;
};

}  // namespace vibe
