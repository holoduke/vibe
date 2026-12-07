// TALKING TO PEOPLE (2026-12-07, the owner: "walk up to the barkeeper at the beach bar, press E, she says 'Hello
// stranger, how can I help you?', then 3 options ... on each line the camera cuts film-style in front of the NPC.
// Make it feel cinematic and polished").
//
// The rules are game/dialog.h (the text format, the runner, the mouth from the text) and game/film_shot.h (the shots,
// the 180-degree line, framing on the thirds, the handheld drift); the words are assets/world/*.dialog. Here:
//   talk_use    E within kReach of somebody a dialogue belongs to ("who") and looked at: the talk begins. She is held
//               by the NPC world (npc::World::hold: she stops, turns to the player, her day waits), the weapon goes
//               away, the third-person body is shown (tps.cpp) and the camera blends to the first shot (0.8 s).
//   talk_input  while it runs the game gets no keys: E / Enter / Space / left click / pad A finish the line's
//               typing or go on; the choices by up / down (keys, stick, D-pad), 1 - 4, the mouse (the cursor is
//               free while they are shown) and A / Enter / a click; Esc / pad B end the talk. After the end the
//               keys that ended it are swallowed until let go (E would begin it again, Esc would open the menu).
//   talk_tick   the runner's phases -> the camera's shot (her lines: the shot the line asks for, a close-up by
//               default; the choices and the player's answer: the reverse over her shoulder; the serve: the
//               two-shot), the shots kept clear of walls and the counter (a ray from the head framed to the
//               camera), the cut told to the upscaler, the blend back at the end; what she does (TalkPerson,
//               read by npc_world.cpp): eyes on the player, the line's gesture at its start (a nod, the talking
//               hand, a point, a shrug, a wave, a laugh), the face of the line's mood, the jaw and lips following
//               the letters (dialog.h mouth_at), the serve (to the back bar mixing, back with the glass, the hand
//               out to the counter, the glass stays there); the world's sound a little lower; a soft key and fill
//               light on her face.
//   talk_hud    the [E] TALK prompt; in a talk the letterbox bars, the subtitles (speaker's name, the line typed
//               out on the mouth's clock), the choices in the pause menu's look, cash paid.
// MULTIPLAYER: the talk is the local player's own. On the host the person is held (the others see her stand and
// turn to him); on a client the host's NPC world goes on - she may walk off (the talk then ends). Not sent: the
// host is not told that she is busy (no message for it exists yet).
// Hooks: VIBE_TEST_TALK=<frame> (starts a talk with the nearest talkable person within 8 m), VIBE_TEST_TALK_PICK=2,1
// (the choices taken in turn, 1 = the first; when they run out the first), VIBE_TEST_TALK_SHOTS=<tag> (pictures
// build/trshot/talk_<tag>_NN_<what>.png at each line, choice, answer, the serve and the end - with the HUD - and the
// game closes after the end), VIBE_LOG_TALK=1 (the camera each second).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/talk.h"
#include "engine/vk_engine/state/tps.h"
#include "engine/vk_engine/state/people.h"
#include "engine/vk_engine/state/lights.h"
#include "engine/vk_engine/ui/hud_style.h"
#include "engine/physics_world.h"
#include "engine/window.h"
#include "engine/log.h"
#include "game/collision.h"
#include "npc/npc.h"
#include "anim/person_style.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace vibe {

long long& player_cash();      // (race_game.cpp: the one wallet)

namespace {
namespace dlg = game::dialog;
namespace film = game::film;

constexpr float kReach = 2.6f;           // metres (on the ground) from the player to somebody he can talk to
constexpr float kLookCos = 0.80f;        // ... and looked at: within 37 degrees of the view
constexpr float kBlendS = 0.8f;          // the camera's way in and out
constexpr float kServeS = 5.6f;          // the serve, from the line's end to the glass on the counter and her back
constexpr float kAnswerS = 1.5f;         // the player's chosen words on screen

float g_duck = 1.0f;                     // the world's sound (pilot.cpp multiplies the mix by it)
struct TalkLight { bool on = false; glm::vec3 face{0.0f}, key{0.0f}, fill{0.0f}; float k = 0.0f; };
TalkLight g_light;

// The kinds of person a dialogue's `who` can name.
bool is_who(const std::string& who, const npc::View& v) {
    if (v.kind != npc::Kind::Person || v.hidden) return false;
    if (who == "beach_bartender") return npc::dress_of(v.look) == npc::Dress::Beach && (v.look & 0x88u) == 0x88u;
    return false;
}
bool can_talk_now(const npc::View& v) {
    return v.act == npc::Act::None && npc::mood_of(v.mood) == npc::Mood::Calm &&
           (v.pose == npc::Pose::Stand || v.pose == npc::Pose::Work || (v.pose == npc::Pose::Walk && std::abs(v.speed) < 0.8f));
}
int drink_kind(const std::string& what) {
    if (what.find("Lime") != std::string::npos) return 1;
    if (what.find("Sling") != std::string::npos) return 2;
    if (what.find("Lemonade") != std::string::npos) return 3;
    return 0;
}
float env(float t, float a, float b) {      // 0 -> 1 -> 0 over [a, b]
    if (t <= a || t >= b) return 0.0f;
    return std::sin(3.14159265f * (t - a) / (b - a));
}
std::string upper(std::string s) { for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c))); return s; }
}  // namespace

float talk_world_duck_() { return g_duck; }

// (lights.cpp light_list_gather) A soft key from the camera's side and above, a dimmer fill from the other side:
// diffuse light sprites with a cone, so they light her face and little else.
void talk_lights_add_() {
    if (!g_light.on || g_light.k < 0.01f) return;
    const float k = g_light.k;
    LightIn key;
    key.pos = g_light.key; key.reach = 3.2f; key.falloff = 2.0f; key.size = 0.35f; key.flags = kVlSprite;
    key.col = glm::vec3(1.0f, 0.90f, 0.78f) * (1.1f * k);
    key.dir = glm::normalize(g_light.face - g_light.key); key.cos_outer = std::cos(glm::radians(32.0f)); key.cos_inner = std::cos(glm::radians(14.0f));
    light_list_add(key);
    LightIn fill = key;
    fill.pos = g_light.fill; fill.col = glm::vec3(0.80f, 0.88f, 1.0f) * (0.45f * k);
    fill.dir = glm::normalize(g_light.face - g_light.fill);
    light_list_add(fill);
}

// ---------------------------------------------------------------------------------------------
// Who can be talked to, and where her head is.
// ---------------------------------------------------------------------------------------------
namespace {
template <class TS> void talk_load(TS& T) {
    T.loaded = true;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator("assets/world", ec)) {
        if (e.path().extension() != ".dialog") continue;
        std::ifstream f(e.path(), std::ios::binary);
        std::stringstream ss; ss << f.rdbuf();
        std::string err;
        const size_t n0 = T.dialogs.size();
        if (!dlg::parse(ss.str(), T.dialogs, err)) { T.dialogs.resize(n0); log::errorf("[talk] %s: %s", e.path().string().c_str(), err.c_str()); continue; }
        log::infof("[talk] %s: %d dialogue(s)", e.path().string().c_str(), int(T.dialogs.size() - n0));
    }
}
}  // namespace

// The free length of the segment a -> b (the physics' bodies, the player's static boxes).
static float talk_free(const PhysicsWorld* ph, const std::vector<collision::AABB>& boxes, size_t n_static, glm::vec3 a, glm::vec3 b) {
    const glm::vec3 d = b - a;
    const float len = glm::length(d);
    if (len < 1e-3f) return 0.0f;
    float best = len;
    if (ph) { const PhysicsWorld::RayHit h = ph->raycast(a, d / len, len); if (h.hit) best = std::min(best, h.distance); }
    for (size_t i = 0; i < std::min(n_static, boxes.size()); ++i) {
        float t;
        if (collision::segment_aabb(a, b, boxes[i].min, boxes[i].max, t) && t > 0.0f) best = std::min(best, t * len);
    }
    return best;
}

const TalkPerson* VulkanEngine::talk_person(uint16_t view_id) const {
    if (!talk_ || talk_->person.id == 0xFFFF || talk_->person.id != view_id) return nullptr;
    return &talk_->person;
}

bool VulkanEngine::talk_active() const { return talk_ && (talk_->run.active() || talk_->blend > 0.0f); }

float VulkanEngine::talk_dof(float& focus) const {
    if (!talk_active()) return 0.0f;
    const TalkState& T = *talk_;
    const float k = film::ease(T.blend);
    // (sharp on the face framed; how shallow by the lens: the close-up most)
    const glm::vec3 subj = T.cam.subject;
    focus = std::max(glm::distance(T.cam.eye, subj), 0.6f);
    const float amount = T.shot == dlg::Shot::Close ? 0.9f : T.shot == dlg::Shot::Two || T.shot == dlg::Shot::Wide ? 0.45f : 0.7f;
    return amount * k;
}

bool VulkanEngine::talk_glass(glm::mat4& at, int& kind) const {
    if (!talk_ || !talk_->glass_on) return false;
    at = glm::translate(glm::mat4(1.0f), talk_->glass_at);
    kind = talk_->glass_kind;
    return true;
}

// The head of somebody drawn (the posed head joint), or where it would be.
template <class Bodies, class People, class Bones>
static bool talk_head_of(const Bodies& bodies, const People* people, const Bones& bones, int head, uint16_t id, glm::vec3& out) {
    for (const auto& a : bodies) {
        if (!a.id || !a.drawn || !a.person || ((a.person - 1u) >> 8) != uint32_t(id)) continue;
        if (head < 0 || a.pose_rows.size() < size_t(head + 1) * 3) return false;
        const PersonLook L = people_look(a.person, a.dress);
        const glm::mat4 bm = a.model * glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width));
        const glm::vec4* r = &a.pose_rows[size_t(head) * 3];
        const bool built = a.build > 0 && a.build < kPeopleBuilds && people && people->build_joints[a.build].size() > size_t(head);
        const glm::vec3 rest = built ? people->build_joints[a.build][size_t(head)] : bones[size_t(head)].head;
        const glm::vec3 posed(glm::dot(glm::vec3(r[0]), rest) + r[0].w, glm::dot(glm::vec3(r[1]), rest) + r[1].w, glm::dot(glm::vec3(r[2]), rest) + r[2].w);
        out = glm::vec3(bm * glm::vec4(posed, 1.0f)) + glm::vec3(0.0f, 0.07f, 0.0f);      // (the joint is at the skull's base: the eyes a little over it)
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// Starting and ending.
// ---------------------------------------------------------------------------------------------
namespace {
// The talkable person nearest in front of the player (need_look: within the view's cone too). -1: none.
int talk_find(const std::vector<npc::View>& views, const std::vector<dlg::Dialog>& dialogs, glm::vec3 feet, glm::vec3 eye, glm::vec3 fwd,
              float reach, bool need_look, int& dialog_out) {
    int best = -1; float bd = 1e9f;
    for (size_t i = 0; i < views.size(); ++i) {
        const npc::View& v = views[i];
        if (v.kind != npc::Kind::Person || v.hidden || !can_talk_now(v)) continue;
        const float d = glm::length(glm::vec2(v.pos.x - feet.x, v.pos.z - feet.z));
        if (d > reach || std::abs(v.pos.y - feet.y) > 1.6f) continue;
        int di = -1;
        for (size_t k = 0; k < dialogs.size() && di < 0; ++k) if (is_who(dialogs[k].who, v)) di = int(k);
        if (di < 0) continue;
        const glm::vec3 head = v.pos + glm::vec3(0.0f, 1.55f, 0.0f);
        const float c = glm::dot(glm::normalize(head - eye), fwd);
        if (need_look && c < kLookCos) continue;
        const float score = d - 2.0f * c;
        if (score < bd) { bd = score; best = int(i); dialog_out = di; }
    }
    return best;
}
}  // namespace

bool VulkanEngine::talk_use() {
    if (!talk_) talk_ = new TalkState();
    TalkState& T = *talk_;
    if (!T.loaded) talk_load(T);
    if (talk_active() || T.dialogs.empty() || state_ != State::Playing) return false;
    if (jeep_driving() || jeep_ride_ >= 0 || pilot_flying() || car_entry_busy() || sleep_busy() || fly_mode_) return false;
    int di = -1;
    const int vi = talk_find(npc_views_, T.dialogs, player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f), player_.eye_position(), player_.forward(),
                             T.test_force ? 8.0f : kReach, !T.test_force, di);      // (the test hook: within 8 m, wherever he looks)
    if (vi < 0) return false;
    const npc::View& v = npc_views_[size_t(vi)];
    T.dlg = di; T.who = v.id;
    const dlg::Dialog& D = T.dialogs[size_t(di)];
    T.name = D.name; T.role = D.role;
    T.run = dlg::Runner{};
    T.run.start(D, player_cash());
    T.t = 0.0; T.line_t = 0.0f; T.seen_entered = -1; T.seen_phase = dlg::Phase::Done;
    T.blend = 0.0f; T.leaving = false; T.heads_set = false; T.cut = false;
    T.was_tps = tps_ && tps_->on;
    T.start_eye = T.was_tps ? tps_->cam : player_.eye_position();
    T.start_fwd = player_.forward(); T.start_fov = view_fov_deg_;
    T.was_holstered = holstered_; holstered_ = true; flashlight_on_ = false;
    T.player_yaw0 = player_.yaw;
    T.sel = 0; for (float& a : T.sel_anim) a = 0.0f;
    T.serve_t = -1.0f; T.paid_t = -10.0f;
    T.prev_e = true; T.prev_esc = false; T.prev_fire = false; T.prev_nav = InputFrame::Nav{};
    // the 180-degree line's side: the one with more room for the over-the-shoulder and the close-up
    {
        const glm::vec3 N = v.pos + glm::vec3(0.0f, 1.58f, 0.0f), P = player_.eye_position();
        const float aspect = float(swapchain_extent_.width) / float(std::max(1u, swapchain_extent_.height));
        float room[2] = { 0.0f, 0.0f };
        for (int s = 0; s < 2; ++s) {
            const float side = s ? -1.0f : 1.0f;
            for (dlg::Shot sh : { dlg::Shot::Ots, dlg::Shot::Close, dlg::Shot::Reverse }) {
                const film::Pose p = film::shot(sh, N, P, side, aspect);
                const float full = glm::distance(p.pivot, p.eye);
                room[s] += talk_free(physics_.get(), tick_aabbs_, tick_static_count_, p.pivot, p.eye) / std::max(full, 1e-3f);
            }
        }
        T.side = room[1] > room[0] + 0.05f ? -1.0f : 1.0f;
    }
    if (npc_ && !npc_->replica()) npc_->hold(int(v.id), true, player_.eye_position());
    log::infof("[talk] begins: '%s' with %s (view %d) at (%.1f %.1f %.1f), %.1f m away; the line's side %+.0f", D.id.c_str(), D.name.c_str(), int(v.id),
               double(v.pos.x), double(v.pos.y), double(v.pos.z), double(glm::length(glm::vec2(v.pos.x - player_.position.x, v.pos.z - player_.position.z))), double(T.side));
    return true;
}

// ---------------------------------------------------------------------------------------------
// The keys.
// ---------------------------------------------------------------------------------------------
void VulkanEngine::talk_input(InputFrame& in, float /*dt*/) {
    if (!talk_) return;
    TalkState& T = *talk_;
    auto blank = [&]() {
        const InputFrame::Nav nav = in.nav;
        const bool pad = in.using_pad, padc = in.pad_connected, shot = in.screenshot;
        in = InputFrame{};
        in.nav = nav; in.using_pad = pad; in.pad_connected = padc; in.screenshot = shot;
    };
    if (!talk_active()) {
        if (T.swallow) {      // (what ended the talk is still held: not the game's yet)
            if (in.edit_key || in.menu_key || in.fire_held || in.nav.accept || in.nav.back || in.weapon1 || in.weapon2 || in.weapon3) {
                in.edit_key = in.menu_key = in.fire = in.fire_held = in.jump = in.crawl = in.weapon1 = in.weapon2 = in.weapon3 = false;
            } else T.swallow = false;
        }
        return;
    }
    const bool e_edge = in.edit_key && !T.prev_e;
    const bool esc_edge = in.menu_key && !T.prev_esc;
    const bool click = in.fire_held && !T.prev_fire;
    const bool acc = in.nav.accept && !T.prev_nav.accept;
    const bool back = in.nav.back && !T.prev_nav.back && in.using_pad;      // (pad B; on the keyboard Backspace is not an end)
    const bool up = in.nav.up && !T.prev_nav.up, down = in.nav.down && !T.prev_nav.down;
    const bool num[3] = { in.weapon1 && !T.prev_n[0], in.weapon2 && !T.prev_n[1], in.weapon3 && !T.prev_n[2] };
    T.prev_e = in.edit_key; T.prev_esc = in.menu_key; T.prev_fire = in.fire_held; T.prev_nav = in.nav;
    T.prev_n[0] = in.weapon1; T.prev_n[1] = in.weapon2; T.prev_n[2] = in.weapon3;
    blank();
    if (T.leaving || !T.run.active()) return;
    long long& cash = player_cash();
    if (esc_edge || back) {
        log::info("[talk] ended by the player (Esc)");
        T.run.stop();
        return;
    }
    switch (T.run.phase) {
    case dlg::Phase::Line: {
        if (e_edge || click || acc) {
            const float said = dlg::speak_length(T.run.at().say);
            if (T.line_t < said) T.line_t = said;              // (first press: the whole line at once)
            else T.run.line_done(cash);
        }
        break; }
    case dlg::Phase::Choices: {
        const int n = int(T.run.at().choices.size());
        if (T.choices_t < 0.25f) break;                       // (a press that ended the line is not a choice)
        if (up) T.sel = (T.sel + n - 1) % n;
        if (down) T.sel = (T.sel + 1) % n;
        // the mouse: the entry under it (the cursor is free while the choices are shown: talk_hud keeps their boxes)
        if (!in.using_pad && imgui_initialized_) {
            const ImVec2 mp = ImGui::GetIO().MousePos;
            if (mp.x != T.mouse_x || mp.y != T.mouse_y) {
                T.mouse_x = mp.x; T.mouse_y = mp.y;
                for (int i = 0; i < n; ++i) if (T.sel_box[i][3] > T.sel_box[i][1] && mp.x >= T.sel_box[i][0] && mp.x <= T.sel_box[i][2] && mp.y >= T.sel_box[i][1] && mp.y <= T.sel_box[i][3]) T.sel = i;
            }
        }
        int pick = -1;
        for (int i = 0; i < 3; ++i) if (num[i] && i < n) pick = i;
        if (acc || e_edge) pick = T.sel;
        if (click && !in.using_pad && imgui_initialized_) {
            const ImVec2 mp = ImGui::GetIO().MousePos;
            for (int i = 0; i < n; ++i) if (mp.x >= T.sel_box[i][0] && mp.x <= T.sel_box[i][2] && mp.y >= T.sel_box[i][1] && mp.y <= T.sel_box[i][3]) pick = i;
        }
        if (pick >= 0) { T.sel = pick; T.run.choose(pick); log::infof("[talk] the player chose %d: '%s'", pick + 1, T.run.at().choices[size_t(pick)].text.c_str()); }
        break; }
    case dlg::Phase::Answer:
        if ((e_edge || click || acc) && T.line_t > 0.35f) T.run.answer_done(cash);
        break;
    default: break;
    }
}

// ---------------------------------------------------------------------------------------------
// The talk, every frame.
// ---------------------------------------------------------------------------------------------
void VulkanEngine::talk_tick(float dt) {
    if (!talk_) talk_ = new TalkState();
    TalkState& T = *talk_;
    if (!T.loaded) talk_load(T);
    dt = glm::clamp(dt, 0.0f, 0.1f);
    long long& cash = player_cash();
    // ---- the test hook
    static bool test_read = false;
    if (!test_read) {
        test_read = true;
        if (const char* e = std::getenv("VIBE_TEST_TALK")) T.test_at = std::max(1, std::atoi(e));      // VIBE_TEST_TALK=<frame>: a talk begins at that frame with the nearest talkable person within 8 m (the player turned to her)
        if (const char* e = std::getenv("VIBE_TEST_TALK_PICK")) {      // VIBE_TEST_TALK_PICK=2,1: the choices taken in turn (1 = the first), 1.8 s after they show; when the list runs out, the first
            for (const char* p = e; *p; ) { T.test_picks.push_back(std::atoi(p)); while (*p && *p != ',') ++p; if (*p == ',') ++p; }
        }
        if (const char* e = std::getenv("VIBE_TEST_TALK_SHOTS")) T.test_shots = e;      // VIBE_TEST_TALK_SHOTS=<tag>: pictures build/trshot/talk_<tag>_NN_<what>.png of the talk (with its HUD); the game closes after the end
    }
    auto shoot = [&](const char* what) {
        if (T.test_shots.empty() || !pending_screenshot_path_.empty()) return false;
        char b[256];
        std::snprintf(b, sizeof(b), "build/trshot/talk_%s_%02d_%s.png", T.test_shots.c_str(), ++T.test_shot_n, what);
        pending_screenshot_path_ = b; pending_shot_ui_ = true;
        log::infof("[talk] picture %s", b);
        return true;
    };
    if (T.test_at > 0 && !T.run.active() && T.blend <= 0.0f) {
        const int f = int(frame_number_);
        if (f == T.test_at - 50 || f == T.test_at - 49) {      // (the player turned to her, then the approach's picture with the prompt)
            int di = -1;
            const glm::vec3 feet = player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
            const int vi = talk_find(npc_views_, T.dialogs, feet, player_.eye_position(), player_.forward(), 8.0f, false, di);
            if (vi >= 0) {
                const glm::vec3 d = npc_views_[size_t(vi)].pos + glm::vec3(0.0f, 1.45f, 0.0f) - player_.eye_position();
                player_.yaw = std::atan2(d.x, -d.z);
                player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
            } else if (f == T.test_at - 50) log::error("[talk] test: nobody to talk to within 8 m");
        }
        if (f == T.test_at - 12) shoot("approach");
        if (f == T.test_at) {
            int di = -1;
            const glm::vec3 feet = player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f);
            const int vi = talk_find(npc_views_, T.dialogs, feet, player_.eye_position(), player_.forward(), 8.0f, false, di);
            if (vi >= 0) {
                const glm::vec3 d = npc_views_[size_t(vi)].pos + glm::vec3(0.0f, 1.45f, 0.0f) - player_.eye_position();
                player_.yaw = std::atan2(d.x, -d.z);
                player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
                T.test_force = true;
                talk_use();
                T.test_force = false;
                if (!talk_active()) log::error("[talk] test: the talk did not begin");
            } else log::error("[talk] test: nobody to talk to within 8 m");
        }
    }
    // ---- the glass on the counter stays until the player has gone
    if (T.glass_on) {
        T.glass_t += dt;
        if (glm::distance(T.glass_at, player_.position) > 7.0f || T.glass_t > 240.0f) T.glass_on = false;
    }
    const float duck_want = T.run.active() ? 0.62f : 1.0f;
    g_duck += (duck_want - g_duck) * (1.0f - std::exp(-dt / 0.45f));
    g_light.on = false;
    T.person = TalkPerson{};
    if (!talk_active()) {
        if (T.test_shot_wait >= 0.0f && !T.test_shots.empty()) {      // (after the end: its picture, then the game closes)
            T.test_shot_wait += dt;
            if (T.test_shot_wait > 1.2f && T.test_shot_n < 90 && T.test_shot_tag != "end") { if (shoot("end")) T.test_shot_tag = "end"; }
            if (T.test_shot_wait > 2.6f && window_) { log::info("[talk] test: done, closing"); glfwSetWindowShouldClose(window_->handle(), GLFW_TRUE); }
        }
        return;
    }
    T.t += dt; T.line_t += dt;
    // ---- she is still there?
    const npc::View* v = nullptr;
    for (const npc::View& o : npc_views_) if (o.id == T.who && o.kind == npc::Kind::Person) { v = &o; break; }
    if (T.run.active() && (!v || v->hidden || npc::mood_of(v->mood) != npc::Mood::Calm)) { log::info("[talk] she is gone (or frightened): the talk ends"); T.run.stop(); }
    // ---- the two heads, eased (the camera follows a nod softly, not every jolt)
    {
        glm::vec3 N(0.0f);
        if (!talk_head_of(npc_bodies_, people_, body_bones_, body_bone("Head"), T.who, N)) N = (v ? v->pos : T.npc_eye - glm::vec3(0.0f, 1.58f, 0.0f)) + glm::vec3(0.0f, 1.58f, 0.0f);
        const glm::vec3 P = player_.eye_position();
        if (!T.heads_set) { T.npc_eye = N; T.player_eye = P; T.heads_set = true; }
        const float k = 1.0f - std::exp(-dt / 0.30f);
        T.npc_eye += (N - T.npc_eye) * k; T.player_eye += (P - T.player_eye) * k;
    }
    const glm::vec3 N = T.npc_eye, P = T.player_eye;
    const glm::vec3 a = film::axis(N, P), S = film::side_vec(a, T.side);
    const glm::vec3 feet_n = v ? v->pos : N - glm::vec3(0.0f, 1.58f, 0.0f);
    // ---- a new line, choice or answer: its shot, its timers
    if (T.run.active() && (T.run.entered != T.seen_entered || T.run.phase != T.seen_phase)) {
        T.seen_entered = T.run.entered; T.seen_phase = T.run.phase; T.line_t = 0.0f;
        dlg::Shot want = T.shot;
        const dlg::Node& n = T.run.at();
        switch (T.run.phase) {
        case dlg::Phase::Line:
            want = n.shot == dlg::Shot::Auto ? dlg::Shot::Close : n.shot;
            if (T.run.paid != 0) {
                char b[64]; std::snprintf(b, sizeof(b), "%s$%lld", T.run.paid > 0 ? "-" : "+", std::llabs(T.run.paid));
                T.paid_text = b; T.paid_t = 0.0f;
            }
            log::infof("[talk] %s: \"%s\" (node %s, mood %s)", T.name.c_str(), n.say.c_str(), n.id.c_str(), n.mood.c_str());
            break;
        case dlg::Phase::Serve: {
            want = dlg::Shot::Two; T.serve_t = 0.0f; T.serve_what = n.serve;
            // where the glass goes: on the counter between them, within her reach (a ray down onto it)
            const float d = glm::length(glm::vec2(P.x - feet_n.x, P.z - feet_n.z));
            const glm::vec3 c = feet_n - a * std::min(0.62f, 0.45f * d) - S * 0.10f;      // (a runs from the player to her)
            glm::vec3 top(c.x, feet_n.y + 1.02f, c.z);
            if (physics_) {
                const glm::vec3 from(c.x, feet_n.y + 1.6f, c.z);
                const PhysicsWorld::RayHit h = physics_->raycast(from, glm::vec3(0.0f, -1.0f, 0.0f), 1.2f);
                if (h.hit && h.distance > 0.2f && h.distance < 1.0f) top.y = from.y - h.distance;
            }
            T.counter_at = top;
            log::infof("[talk] serves %s: the counter at (%.2f %.2f %.2f), %.2f m over her feet", n.serve.c_str(), double(top.x), double(top.y), double(top.z), double(top.y - feet_n.y));
            break; }
        case dlg::Phase::Choices:
            want = dlg::Shot::Reverse; T.sel = 0; T.choices_t = 0.0f; T.mouse_x = T.mouse_y = -1.0f;
            for (auto& b : T.sel_box) b[0] = b[1] = b[2] = b[3] = 0.0f;
            if (window_ && !in_using_pad_) window_->set_cursor_captured(false);
            break;
        case dlg::Phase::Answer:
            want = dlg::Shot::Reverse;
            if (window_) window_->set_cursor_captured(true);
            break;
        default: break;
        }
        if (want != T.shot) { T.shot = want; T.cut = T.blend >= 0.999f; }
        if (T.run.phase == dlg::Phase::Line || T.run.phase == dlg::Phase::Choices || T.run.phase == dlg::Phase::Answer || T.run.phase == dlg::Phase::Serve) T.test_shot_wait = 0.0f;
        T.test_shot_tag.clear();
    }
    // ---- the phase's time
    if (T.run.active()) {
        switch (T.run.phase) {
        case dlg::Phase::Line:
            if (T.line_t >= dlg::line_hold(T.run.at())) T.run.line_done(cash);
            break;
        case dlg::Phase::Serve:
            T.serve_t += dt;
            if (T.serve_t >= kServeS) { T.run.serve_done(cash); T.serve_t = -1.0f; }
            break;
        case dlg::Phase::Choices: {
            T.choices_t += dt;
            const int n = int(T.run.at().choices.size());
            for (int i = 0; i < dlg::kMaxChoices; ++i) T.sel_anim[i] += ((i == T.sel ? 1.0f : 0.0f) - T.sel_anim[i]) * std::min(1.0f, dt * 16.0f);
            if (T.test_at > 0 && T.choices_t > 1.8f) {
                int pick = T.test_pick_i < T.test_picks.size() ? T.test_picks[T.test_pick_i] - 1 : 0;
                ++T.test_pick_i;
                pick = std::clamp(pick, 0, n - 1);
                T.sel = pick;
                T.run.choose(pick);
                log::infof("[talk] test: chose %d: '%s'", pick + 1, T.run.at().choices[size_t(pick)].text.c_str());
            }
            break; }
        case dlg::Phase::Answer:
            if (T.line_t >= kAnswerS) T.run.answer_done(cash);
            break;
        default: break;
        }
    }
    // ---- the test's pictures: a line when it is all said, the choices when they are in, the answer, the serve
    if (!T.test_shots.empty() && T.run.active() && T.test_shot_wait >= 0.0f && T.test_shot_tag.empty()) {
        const char* what = nullptr;
        switch (T.run.phase) {
        case dlg::Phase::Line: {
            const dlg::Node& n = T.run.at();
            const float said = dlg::speak_length(n.say);
            if (T.line_t > std::min(said + 0.25f, dlg::line_hold(n) - 0.25f) && T.blend >= 0.999f) what = "line";
            break; }
        case dlg::Phase::Choices: if (T.choices_t > 1.0f) what = "choices"; break;
        case dlg::Phase::Answer: if (T.line_t > 0.8f) what = "answer"; break;
        case dlg::Phase::Serve: if (T.serve_t > 4.1f) what = "serve"; break;
        default: break;
        }
        if (what) {
            std::string tag = what;
            if (T.run.phase == dlg::Phase::Line) tag += "_" + T.run.at().id;
            if (shoot(tag.c_str())) T.test_shot_tag = tag;
        }
    }
    // ---- the end: the camera's way back, her day goes on, the player has his weapon and his keys again
    if (!T.run.active() && !T.leaving) {
        T.leaving = true;
        T.out_eye = T.cam.eye; T.out_fwd = T.cam.fwd; T.out_fov = T.cam.fov;
        if (npc_ && !npc_->replica()) npc_->hold(int(T.who), false);
        holstered_ = T.was_holstered;
        if (window_) window_->set_cursor_captured(true);
        T.swallow = true;
        T.test_shot_wait = 0.0f; T.test_shot_tag.clear();
        log::infof("[talk] ends after %.1f s; cash %lld", T.t, cash);
    }
    // ---- the camera: in, the shots, out
    T.blend = T.leaving ? std::max(0.0f, T.blend - dt / kBlendS) : std::min(1.0f, T.blend + dt / kBlendS);
    {
        const float aspect = float(swapchain_extent_.width) / float(std::max(1u, swapchain_extent_.height));
        film::Pose p = film::shot(T.shot, N, P, T.side, aspect);
        const float full = glm::distance(p.pivot, p.eye);
        const float fr = talk_free(physics_.get(), tick_aabbs_, tick_static_count_, p.pivot, p.eye);
        if (fr < full - 1e-3f) {
            p.eye = p.pivot + (p.eye - p.pivot) / std::max(full, 1e-3f) * std::max(fr - 0.18f, 0.28f);
            film::reframe(p, aspect);
        }
        T.cam = p;
        if (T.cut) { prev_view_proj_valid_ = false; T.cut = false; }      // (a cut: the upscaler and TAA start their history again)
    }
    if (T.blend <= 0.0f && T.leaving) {
        T.leaving = false;
        T.who = 0xFFFF;
        return;
    }
    // ---- the player turns to her (the body in the picture, and the view he will have when it ends)
    if (!T.leaving) {
        const glm::vec3 d = N - player_.eye_position();
        const float want_yaw = std::atan2(d.x, -d.z), want_pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
        const float k = 1.0f - std::exp(-dt / 0.35f);
        player_.yaw += std::remainder(want_yaw - player_.yaw, 6.2831853f) * k;
        player_.pitch += (want_pitch - player_.pitch) * k;
        if (tps_) { tps_->body_yaw = player_.yaw; tps_->body_yaw_v = 0.0f; tps_->body_yaw_set = true; }
    }
    // ---- what she does (TalkPerson: npc_world.cpp)
    if (T.who != 0xFFFF && !T.leaving) {
        TalkPerson& tp = T.person;
        tp.id = T.who;
        tp.look = P; tp.look_w = 50.0f; tp.look_id = 4242u;
        tp.clip = nullptr;
        tp.emotion = dlg::mood_index("content");
        glm::vec3 face_to = P;
        const float lt = T.line_t;
        switch (T.run.phase) {
        case dlg::Phase::Line: {
            const dlg::Node& n = T.run.at();
            tp.emotion = std::max(0, dlg::mood_index(n.mood));
            const dlg::Mouth m = dlg::mouth_at(n.say, lt);
            const bool speaking = lt < dlg::speak_length(n.say);
            tp.jaw = (speaking ? 0.02f : 0.0f) + 0.16f * m.open;
            tp.wide = 0.45f * m.wide;
            tp.brow = 0.35f * env(lt, 0.0f, 1.1f) + 0.12f * m.open * (speaking ? 1.0f : 0.0f);
            const uint32_t seq = 9000u + uint32_t(T.run.entered) * 4u;
            switch (n.gesture) {
            case dlg::Gesture::Nod: tp.look.y -= 0.17f * env(lt, 0.05f, 0.62f); break;
            case dlg::Gesture::Talk: tp.gesture = int(anim::Gesture::Talk); tp.gesture_seq = seq + (lt > 2.8f ? 1u : 0u); break;
            case dlg::Gesture::Point: tp.gesture = int(anim::Gesture::Point); tp.gesture_seq = seq; tp.point_at = N - S * 2.5f + a * 0.6f - glm::vec3(0.0f, 0.15f, 0.0f); break;
            case dlg::Gesture::Shrug: tp.gesture = int(anim::Gesture::Shift); tp.gesture_seq = seq; tp.brow += 0.55f * env(lt, 0.1f, 1.4f); break;
            case dlg::Gesture::Wave:      // (no one-armed wave: the owner, 2026-12-07 - "super bad"; a nod instead)
                tp.look.y -= 0.17f * env(lt, 0.05f, 0.62f); break;
            case dlg::Gesture::Laugh:
                tp.look.y += 0.16f * env(lt, 0.1f, 1.3f);
                tp.jaw += 0.07f * env(lt, 0.1f, 1.3f) * (0.6f + 0.4f * std::sin(lt * 38.0f));
                tp.emotion = std::max(tp.emotion, dlg::mood_index("laughing") * (lt < 1.4f ? 1 : 0));
                break;
            default: break;
            }
            break; }
        case dlg::Phase::Choices:
            tp.emotion = dlg::mood_index("content");
            tp.brow = 0.15f;
            break;
        case dlg::Phase::Answer:
            tp.emotion = dlg::mood_index("amused");
            tp.look.y -= 0.12f * env(lt, 0.45f, 0.95f);      // (a nod: she has heard)
            break;
        case dlg::Phase::Serve: {
            const float st = std::max(T.serve_t, 0.0f);
            if (st < 2.3f) {                                   // to the back bar, mixing
                face_to = feet_n + a * 2.0f + glm::vec3(0.0f, 1.5f, 0.0f);
                tp.clip = "wk_mix";
                tp.look = feet_n + a * 1.2f + glm::vec3(0.0f, 1.0f, 0.0f);
                tp.look_w = 6.0f;
                tp.emotion = dlg::mood_index("focused");
            } else if (st < 3.4f) {                            // back, the glass in the hand
                tp.cup = true;
                tp.emotion = dlg::mood_index("content");
            } else if (st < 4.7f) {                            // the hand out: the glass on the counter
                tp.reach = true;
                tp.reach_at = T.counter_at + glm::vec3(0.0f, 0.07f, 0.0f);
                tp.look = T.counter_at;
                tp.look_w = 8.0f;
                tp.emotion = dlg::mood_index("happy");
                if (st > 3.85f && !T.glass_on) { T.glass_on = true; T.glass_at = T.counter_at; T.glass_t = 0.0f; T.glass_kind = drink_kind(T.serve_what); }
            } else {
                tp.emotion = dlg::mood_index("happy");
                tp.look.y -= 0.12f * env(st, 4.8f, 5.3f);
            }
            break; }
        default: break;
        }
        if (npc_ && !npc_->replica()) npc_->hold(int(T.who), true, face_to);
    }
    // ---- the light on her face
    g_light.on = true;
    g_light.k = film::ease(T.blend);
    g_light.face = N;
    {
        glm::vec3 to_cam = T.cam.eye - N; to_cam.y = 0.0f;
        to_cam = glm::length(to_cam) > 1e-3f ? glm::normalize(to_cam) : -a;
        const glm::vec3 r = glm::normalize(glm::cross(to_cam, glm::vec3(0.0f, 1.0f, 0.0f)));
        g_light.key = N + to_cam * 0.85f + r * 0.45f + glm::vec3(0.0f, 0.42f, 0.0f);
        g_light.fill = N + to_cam * 0.9f - r * 0.75f + glm::vec3(0.0f, 0.05f, 0.0f);
    }
    if (static const bool lg = std::getenv("VIBE_LOG_TALK") != nullptr; lg && frame_number_ % 60 == 0)      // VIBE_LOG_TALK=1: the talk's camera once a second
        log::infof("[talk] shot %d blend %.2f: camera (%.2f %.2f %.2f) fov %.0f, her eyes (%.2f %.2f %.2f) %.2f m, his (%.2f %.2f %.2f)", int(T.shot), double(T.blend),
                   double(T.cam.eye.x), double(T.cam.eye.y), double(T.cam.eye.z), double(T.cam.fov), double(N.x), double(N.y), double(N.z),
                   double(glm::distance(T.cam.eye, N)), double(P.x), double(P.y), double(P.z));
}

// ---------------------------------------------------------------------------------------------
// The camera (tps.cpp tps_camera and world_render.cpp ask).
// ---------------------------------------------------------------------------------------------
bool VulkanEngine::talk_view(glm::vec3& eye, glm::mat4& view, float& fov) {
    if (!talk_active()) return false;
    const TalkState& T = *talk_;
    // the film's camera, handheld
    const film::Drift dr = film::drift(float(T.t), 1.0f);
    glm::vec3 fe = T.cam.eye + dr.shift;
    glm::vec3 ff = film::forward_of(film::yaw_of(T.cam.fwd) + dr.yaw, film::pitch_of(T.cam.fwd) + dr.pitch);
    float ffov = T.cam.fov;
    float roll = dr.roll;
    if (T.leaving) { fe = T.out_eye + dr.shift; ff = T.out_fwd; ffov = T.out_fov; }
    // the game's camera: where it was when the talk began / where it will be (the eye, or the shoulder camera)
    const glm::vec3 ge = T.leaving ? (T.was_tps ? eye : player_.eye_position()) : T.start_eye;
    const glm::vec3 gf = T.leaving ? player_.forward() : T.start_fwd;
    const float gfov = T.leaving ? rt_.fov_vertical_deg() : T.start_fov;
    const float k = film::ease(T.blend);
    eye = glm::mix(ge, fe, k);
    glm::vec3 f = glm::mix(gf, ff, k);
    f = glm::length(f) > 1e-4f ? glm::normalize(f) : ff;
    fov = glm::mix(gfov, ffov, k);
    roll *= k;
    const glm::dvec3 c(eye);
    view = glm::rotate(glm::mat4(1.0f), roll, glm::vec3(0.0f, 0.0f, 1.0f)) * glm::mat4(glm::lookAt(c, c + glm::dvec3(f), glm::dvec3(0.0, 1.0, 0.0)));
    return true;
}

// ---------------------------------------------------------------------------------------------
// The HUD: the prompt; the letterbox, subtitles, choices.
// ---------------------------------------------------------------------------------------------
void VulkanEngine::talk_hud() {
    if (!talk_) talk_ = new TalkState();
    TalkState& T = *talk_;
    if (!T.loaded) talk_load(T);
    if (state_ != State::Playing && !talk_active()) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float W = disp.x, H = disp.y, s = hud::scale(H);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    ImFont* fb = font_hud_big_ ? font_hud_big_ : fs;
    if (!talk_active()) {
        // ---- the prompt (the doors' and the jukebox's look): within reach and looked at
        if (T.dialogs.empty() || jeep_driving() || jeep_ride_ >= 0 || pilot_flying() || car_entry_busy() || sleep_busy() || fly_mode_) return;
        int di = -1;
        const int vi = talk_find(npc_views_, T.dialogs, player_.position - glm::vec3(0.0f, game::Player::kHalfExtents.y, 0.0f), player_.eye_position(), player_.forward(), kReach, true, di);
        if (vi < 0) return;
        const float y = H * 0.62f;
        const float h = hud::key_prompt(dl, fs, s, W * 0.5f, y, bind_label(Action::Use).c_str(), "TALK");
        const std::string who = upper(T.dialogs[size_t(di)].name);
        if (!who.empty()) {
            const float px = 15.0f * s, w = hud::spaced_w(fs, px, who.c_str());
            hud::spaced(dl, fs, px, ImVec2(W * 0.5f - 0.5f * w, y + h + 8.0f * s), hud::kMute, who.c_str());
        }
        return;
    }
    const float k = film::ease(T.blend);
    // ---- the letterbox: 2.39 : 1 at full, sliding in with the camera
    const float bar = std::max(0.0f, 0.5f * (H - W / 2.39f)) * k;
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(W, bar), IM_COL32(0, 0, 0, 255));
    dl->AddRectFilled(ImVec2(0.0f, H - bar), ImVec2(W, H), IM_COL32(0, 0, 0, 255));
    if (!T.run.active() || T.blend < 0.35f) return;
    const float A = glm::smoothstep(0.35f, 0.9f, T.blend);
    const ImU32 kAmber = IM_COL32(255, 150, 40, 255);
    const float wrap = std::min(W * 0.62f, 1180.0f * s);
    const float sub_px = 30.0f * s;
    // a subtitle: the speaker's name small and spaced, the line under it (typed out to `shown` characters; the last
    // few fade in), centred over the lower bar. Returns its top.
    auto subtitle = [&](const std::string& who, ImU32 who_col, const std::string& line, size_t shown, float frac, float alpha, float bottom) {
        const std::string txt = line.substr(0, std::min(shown, line.size()));
        const ImVec2 full = fs->CalcTextSizeA(sub_px, 1e9f, wrap, line.c_str());
        const float x = W * 0.5f - 0.5f * full.x;
        const float top = bottom - full.y;
        // (a soft dark band behind it: readable over sky and sand)
        const ImU32 z = IM_COL32(0, 0, 0, 0), d = IM_COL32(0, 0, 0, int(110.0f * alpha));
        dl->AddRectFilledMultiColor(ImVec2(0.0f, top - 60.0f * s), ImVec2(W, bottom + 18.0f * s), z, z, d, d);
        const float o = std::max(1.0f, 0.05f * sub_px);
        // (the typed part; the character being typed fades in)
        if (!txt.empty()) {
            const std::string done = txt.substr(0, txt.size() - 1);
            dl->AddText(fs, sub_px, ImVec2(x + o, top + o), hud::fade(IM_COL32(0, 0, 0, 170), alpha), txt.c_str(), nullptr, wrap);
            dl->AddText(fs, sub_px, ImVec2(x, top), hud::fade(hud::kText, alpha), done.c_str(), nullptr, wrap);
            dl->AddText(fs, sub_px, ImVec2(x, top), hud::fade(hud::kText, alpha * frac), txt.c_str(), nullptr, wrap);
        }
        if (!who.empty()) {
            const float px = 16.0f * s;
            hud::spaced(dl, fs, px, ImVec2(x, top - 30.0f * s), who_col, who.c_str(), alpha);
            dl->AddRectFilled(ImVec2(x, top - 8.0f * s), ImVec2(x + 26.0f * s, top - 5.5f * s), hud::fade(who_col, alpha));
        }
        return top - 30.0f * s;
    };
    const float bottom = H - std::max(bar, 0.04f * H) - 22.0f * s;
    const dlg::Node& n = T.run.at();
    switch (T.run.phase) {
    case dlg::Phase::Line: {
        const float said = dlg::speak_length(n.say);
        const size_t shown = dlg::chars_shown(n.say, T.line_t);
        float frac = 1.0f;
        if (shown < n.say.size()) {
            const float t0 = dlg::char_start(n.say, shown > 0 ? shown - 1 : 0);
            frac = glm::clamp((T.line_t - t0) / std::max(dlg::char_time(n.say[shown > 0 ? shown - 1 : 0]), 1e-3f), 0.0f, 1.0f);
        }
        const size_t show_n = std::min(n.say.size(), shown + (shown < n.say.size() ? 1 : 0));
        const float fade_in = glm::smoothstep(0.0f, 0.15f, T.line_t);
        subtitle(upper(T.name), kAmber, n.say, show_n, shown >= n.say.size() ? 1.0f : frac, A * fade_in, bottom);
        // (all said: a small mark that a key goes on)
        if (T.line_t > said + 0.4f) {
            const float p = 0.5f + 0.5f * std::sin(float(T.t) * 4.0f);
            dl->AddTriangleFilled(ImVec2(W * 0.5f - 6.0f * s, bottom + 10.0f * s), ImVec2(W * 0.5f + 6.0f * s, bottom + 10.0f * s), ImVec2(W * 0.5f, bottom + 17.0f * s), hud::fade(hud::kSoft, A * (0.35f + 0.4f * p)));
        }
        break; }
    case dlg::Phase::Serve: {
        // (what is made, small and spaced, over the lower bar)
        const std::string what = upper(T.serve_what);
        const float px = 18.0f * s, w = hud::spaced_w(fs, px, what.c_str());
        const float a2 = A * glm::smoothstep(0.0f, 0.4f, T.serve_t) * (1.0f - glm::smoothstep(kServeS - 0.5f, kServeS, T.serve_t));
        hud::spaced(dl, fs, px, ImVec2(W * 0.5f - 0.5f * w, bottom - 20.0f * s), hud::kSoft, what.c_str(), a2);
        dl->AddRectFilled(ImVec2(W * 0.5f - 13.0f * s, bottom + 6.0f * s), ImVec2(W * 0.5f + 13.0f * s, bottom + 8.5f * s), hud::fade(kAmber, a2));
        break; }
    case dlg::Phase::Choices: {
        // her line stays, dimmed, over the choices
        const int cn = int(n.choices.size());
        const float ent_h = 46.0f * s, gap = 6.0f * s;
        const float list_h = float(cn) * ent_h + float(cn - 1) * gap;
        const float list_bottom = bottom;
        const float list_top = list_bottom - list_h;
        const float lw = std::min(W * 0.46f, 760.0f * s);
        const float x0 = W * 0.5f - 0.5f * lw;
        subtitle(upper(T.name), hud::fade(kAmber, 0.7f), n.say, n.say.size(), 1.0f, A * 0.55f, list_top - 26.0f * s);
        const float ct = T.choices_t;
        for (int i = 0; i < cn; ++i) {
            const dlg::Choice& c = n.choices[size_t(i)];
            const float st = film::ease((ct - 0.05f * float(i)) / 0.22f);      // (they come in one after the other)
            const float off = (1.0f - st) * 24.0f * s;
            const ImVec2 p0(x0 - off, list_top + float(i) * (ent_h + gap)), p1(x0 + lw - off, p0.y + ent_h);
            T.sel_box[i][0] = p0.x; T.sel_box[i][1] = p0.y; T.sel_box[i][2] = p1.x; T.sel_box[i][3] = p1.y;
            const float an = T.sel_anim[i];
            const float al = A * st;
            const float lean = 10.0f * s;
            // (the ground of every entry: a dark slanted panel; the chosen one an amber bar that grows, a white tick before it)
            dl->AddQuadFilled(ImVec2(p0.x + lean, p0.y), ImVec2(p1.x + lean, p0.y), ImVec2(p1.x, p1.y), ImVec2(p0.x, p1.y), hud::fade(IM_COL32(10, 12, 16, 200), al));
            if (an > 0.01f) {
                const float gw = (p1.x - p0.x) * (0.55f + 0.45f * film::ease(an));
                dl->AddQuadFilled(ImVec2(p0.x + lean, p0.y), ImVec2(p0.x + gw + lean, p0.y), ImVec2(p0.x + gw, p1.y), ImVec2(p0.x, p1.y), hud::fade(kAmber, an * al));
                dl->AddQuadFilled(ImVec2(p0.x - 12.0f * s + lean, p0.y), ImVec2(p0.x - 5.0f * s + lean, p0.y), ImVec2(p0.x - 5.0f * s, p1.y), ImVec2(p0.x - 12.0f * s, p1.y), hud::fade(hud::kText, an * al));
            }
            const ImU32 ink = hud::mix(IM_COL32(176, 182, 192, 255), IM_COL32(14, 15, 18, 255), an);
            char num[8]; std::snprintf(num, sizeof(num), "%d", i + 1);
            const float px = 25.0f * s;
            const ImVec2 ns = fb->CalcTextSizeA(px * 0.8f, 1e9f, 0.0f, num);
            dl->AddText(fb, px * 0.8f, ImVec2(p0.x + 20.0f * s + lean * 0.5f, p0.y + 0.5f * (ent_h - ns.y)), hud::fade(hud::mix(hud::kMute, IM_COL32(14, 15, 18, 200), an), al), num);
            const ImVec2 ts = fb->CalcTextSizeA(px, 1e9f, 0.0f, c.text.c_str());
            const ImVec2 tp(p0.x + 48.0f * s + lean * 0.5f + 8.0f * s * an, p0.y + 0.5f * (ent_h - ts.y));
            if (an < 0.6f) dl->AddText(fb, px, ImVec2(tp.x + 0.05f * px, tp.y + 0.05f * px), hud::fade(IM_COL32(0, 0, 0, 150), al * (1.0f - an)), c.text.c_str());
            dl->AddText(fb, px, tp, hud::fade(ink, al), c.text.c_str());
            if (!c.note.empty()) {
                const float rpx = px * 0.78f;
                const ImVec2 rs = fs->CalcTextSizeA(rpx, 1e9f, 0.0f, c.note.c_str());
                const long long price = std::atoll(c.note.c_str() + (c.note[0] == '$' ? 1 : 0));
                const bool short_of = c.note[0] == '$' && price > player_cash();
                dl->AddText(fs, rpx, ImVec2(p1.x - rs.x - 22.0f * s, p0.y + 0.5f * (ent_h - rs.y)), hud::fade(short_of && an < 0.5f ? hud::kBad : ink, al * 0.95f), c.note.c_str());
            }
        }
        // (the keys, small, under the list - the device last touched)
        {
            const char* keys = in_using_pad_ ? "A  CHOOSE     B  LEAVE" : "1 - 4 / CLICK  CHOOSE     ESC  LEAVE";
            const float px = 13.0f * s, w = hud::spaced_w(fs, px, keys);
            hud::spaced(dl, fs, px, ImVec2(W * 0.5f - 0.5f * w, list_bottom + 12.0f * s), hud::kMute, keys, A * glm::smoothstep(0.2f, 0.6f, ct));
        }
        break; }
    case dlg::Phase::Answer: {
        const dlg::Choice& c = n.choices[size_t(std::clamp(T.run.answer, 0, int(n.choices.size()) - 1))];
        subtitle("YOU", hud::kSoft, c.text, c.text.size(), 1.0f, A * glm::smoothstep(0.0f, 0.12f, T.line_t), bottom);
        break; }
    default: break;
    }
    // ---- cash paid: top right, inside the bar, for a few seconds (the HUD's own cash is hidden in a talk)
    T.paid_t += ImGui::GetIO().DeltaTime;
    if (T.paid_t >= 0.0f && T.paid_t < 3.2f) {
        const float a2 = A * glm::smoothstep(0.0f, 0.2f, T.paid_t) * (1.0f - glm::smoothstep(2.6f, 3.2f, T.paid_t));
        char b[96]; std::snprintf(b, sizeof(b), "%s   $%lld LEFT", T.paid_text.c_str(), player_cash());
        const float px = 20.0f * s, w = hud::spaced_w(fs, px, b);
        hud::spaced(dl, fs, px, ImVec2(W - w - 40.0f * s, std::max(bar, 20.0f * s) - 30.0f * s + 4.0f * s), T.paid_text[0] == '-' ? hud::kSoft : hud::kGood, b, a2);
    }
}

}  // namespace vibe

// (declared where they are used - pilot.cpp, lights.cpp - in a block, which names the global namespace)
float talk_world_duck() { return vibe::talk_world_duck_(); }
void talk_lights_add() { vibe::talk_lights_add_(); }
