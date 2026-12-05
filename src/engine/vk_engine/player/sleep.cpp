// SLEEP IN A BED (2026-12-05; the owner: "make possible to sleep in a bed"). The rules - the phases, the wake hour,
// who may move the clock in multiplayer - are game/sleep.h (tests/test_sleep.cpp); this file is the game's side:
// which bed the eye looks at, the key, the eye going to the pillow, the body lying on the mattress (third person),
// the fade, the clock, the prompt.
//
// THE BEDS: every house of Shoreside has its beds in its .col file (`bed <mid x y z> <head x y z> <width>`, the house's
// own frame; tools/residential/make_shoreside.py bed()); residential.cpp carries them to the world with the house's
// plot (mirror and quarter turns included) and hands each to sleep_bed_add.
//
// Hooks: VIBE_TEST_SLEEP=<frame> lies down in the bed nearest the eye at that frame (the eye is put beside it first,
// looking at it); VIBE_LOG_SLEEP=1 logs the phases.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/log.h"
#include "engine/net/net.h"
#include "engine/window.h"
#include "game/sleep.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace vibe {

struct VulkanEngine::SleepState {
    std::vector<game::Bed> beds;
    game::SleepRun run;
    int   bed = -1;                    // the bed lain in
    int   look = -1;                   // the bed the eye looks at (awake, on foot): the prompt
    glm::vec3 stand_eye{0.0f};         // where the eye was when he lay down (the camera goes from there to the pillow)
    float stand_yaw = 0.0f, stand_pitch = 0.0f;
    float last_hour = -1.0f;           // the clock last frame (a client: the host's night is a jump)
    float slept_h = 0.0f, woke_at = 0.0f;
    game::SleepPhase said = game::SleepPhase::Awake;
};

namespace {
glm::vec3 bed_foot_dir(const game::Bed& b) {          // from the head toward the foot, level
    glm::vec3 d = b.mid - b.head; d.y = 0.0f;
    const float l = glm::length(d);
    return l > 1e-4f ? d / l : glm::vec3(0.0f, 0.0f, 1.0f);
}
}  // namespace

void VulkanEngine::sleep_bed_add(glm::vec3 mid, glm::vec3 head, float width) {
    if (!sleep_) sleep_ = new SleepState();
    sleep_->beds.push_back({ mid, head, width });
}

void VulkanEngine::sleep_destroy() { delete sleep_; sleep_ = nullptr; }

bool VulkanEngine::sleep_busy() const { return sleep_ && sleep_->run.busy(); }
bool VulkanEngine::sleep_flag() const { return sleep_ && sleep_->run.asleep(); }

bool VulkanEngine::sleep_use() {
    if (!sleep_ || state_ != State::Playing) return false;
    SleepState& S = *sleep_;
    if (S.run.busy()) { S.run.get_up(); log::info("[sleep] up again (E)"); return true; }
    if (S.look < 0) return false;
    S.bed = S.look;
    S.stand_eye = player_.eye_position(); S.stand_yaw = player_.yaw; S.stand_pitch = player_.pitch;
    S.run.lie_down();
    holstered_ = true; flashlight_on_ = false;      // (into bed with empty hands; 1 / 2 / 3 or the wheel take one again)
    const game::Bed& b = S.beds[size_t(S.bed)];
    log::infof("[sleep] lies down in the bed at (%.1f, %.1f, %.1f) at %05.2f h; wakes at %05.2f h if everybody sleeps", b.mid.x, b.mid.y, b.mid.z,
               double(rt_.time_of_day), double(game::sleep_wake_hour(rt_.time_of_day)));
    return true;
}

void VulkanEngine::sleep_tick(float dt) {
    if (!sleep_) return;
    SleepState& S = *sleep_;
    // (the test hook: beside the nearest bed, looking at it, then the key)
    if (static const int at = std::getenv("VIBE_TEST_SLEEP") ? std::atoi(std::getenv("VIBE_TEST_SLEEP")) : -1; at >= 0 && !S.beds.empty()) {     // VIBE_TEST_SLEEP=<frame>: tests - beside the nearest bed, then lies down at that frame
        const int f = int(frame_number_);
        if (f == at - 30 || f == at) {
            int best = 0; float bd = 1e18f;
            for (size_t i = 0; i < S.beds.size(); ++i) { const float d = glm::distance(S.beds[i].mid, player_.position); if (d < bd) { bd = d; best = int(i); } }
            const game::Bed& b = S.beds[size_t(best)];
            const glm::vec3 side(-bed_foot_dir(b).z, 0.0f, bed_foot_dir(b).x);
            const glm::vec3 stand = b.mid + side * (0.5f * b.width + 0.55f) + glm::vec3(0.0f, -0.5f + 0.95f, 0.0f);      // (the floor is 0.5 under the mattress's top; the body's middle 0.95 over it)
            player_.position = stand; player_.velocity = glm::vec3(0.0f); prev_player_position_ = stand;
            const glm::vec3 to = b.mid - player_.eye_position();
            player_.yaw = std::atan2(to.x, -to.z);
            player_.pitch = std::atan2(to.y, glm::length(glm::vec2(to.x, to.z)));
            if (f == at) { S.look = best; sleep_use(); }
        }
    }
    if (state_ != State::Playing) return;
    dt = glm::clamp(dt, 0.0f, 0.1f);
    // ---- the bed looked at (awake, on foot): within reach of its outline, in front of the eye, on this floor ----
    S.look = -1;
    if (!S.run.busy() && !jeep_driving() && jeep_ride_ < 0 && !pilot_flying() && !fly_mode_ && !terrain_edit_mode_) {
        const glm::vec3 eye = player_.eye_position(), fwd = player_.forward();
        float best = 0.55f;
        for (size_t i = 0; i < S.beds.size(); ++i) {
            const game::Bed& b = S.beds[i];
            if (std::abs(eye.y - 1.6f - (b.mid.y - 0.5f)) > 0.9f) continue;          // (another floor)
            const glm::vec3 fd = bed_foot_dir(b), sd(-fd.z, 0.0f, fd.x);
            // the nearest point of the mattress's top to the eye
            const glm::vec3 r = eye - b.mid;
            const float u = glm::clamp(glm::dot(r, fd), -1.0f, 1.0f), v = glm::clamp(glm::dot(r, sd), -0.5f * b.width, 0.5f * b.width);
            const glm::vec3 q = b.mid + fd * u + sd * v;
            const glm::vec3 to = q - eye;
            const float d = glm::length(to);
            if (d > 2.3f) continue;
            const float facing = glm::dot(fwd, to / std::max(d, 1e-3f));
            if (facing > best) { best = facing; S.look = int(i); }
        }
    }
    // ---- the phases ----
    if (!S.run.busy()) { S.last_hour = rt_.time_of_day; return; }
    const bool client = net_ && net_->role() == net::Role::Client;
    bool all = S.run.asleep() || S.run.phase == game::SleepPhase::Asleep;
    int n_players = 1, n_asleep = all ? 1 : 0;
    if (net_ && mp_)
        for (const MpAvatar& a : mp_->avatars) {
            if (!a.id) continue;
            ++n_players;
            if (a.st.flags & net::kFlagSleep) ++n_asleep; else all = false;
        }
    const float jump = S.last_hour >= 0.0f ? std::abs(std::fmod(rt_.time_of_day - S.last_hour + 36.0f, 24.0f) - 12.0f) : 0.0f;
    const float before = rt_.time_of_day;
    if (S.run.step(dt, !client, all, jump > 1.0f)) {
        const float wake = game::sleep_wake_hour(before);
        S.slept_h = game::hours_forward(before, wake); S.woke_at = wake;
        rt_.time_of_day = wake;
        wx_clock_target_ = -1.0f;            // (a weather type that was turning the clock lets go of it)
        log::infof("[sleep] the night passes: %05.2f h -> %05.2f h (%.1f hours; %d of %d players asleep)", double(before), double(wake), double(S.slept_h), n_asleep, n_players);
    } else if (client && jump > 1.0f && S.run.slept) {
        S.slept_h = game::hours_forward(S.last_hour, rt_.time_of_day); S.woke_at = rt_.time_of_day;
        log::infof("[sleep] the host's clock moved on %.1f hours: everybody slept", double(S.slept_h));
    }
    S.last_hour = rt_.time_of_day;
    if (S.run.phase != S.said) {
        static const bool lg = std::getenv("VIBE_LOG_SLEEP") != nullptr;      // VIBE_LOG_SLEEP=1: say each phase of lying down, the night and getting up
        if (lg) log::infof("[sleep] phase %d -> %d (%d of %d players asleep)", int(S.said), int(S.run.phase), n_asleep, n_players);
        S.said = S.run.phase;
    }
    if (!S.run.busy()) S.bed = -1;
}

// The eye on the pillow, looking up and a little toward the foot of the bed; from where it stood, eased.
bool VulkanEngine::sleep_view(glm::vec3& eye, glm::mat4& view) const {
    if (!sleep_ || !sleep_->run.busy() || sleep_->bed < 0) return false;
    const SleepState& S = *sleep_;
    const game::Bed& b = S.beds[size_t(S.bed)];
    const float k = S.run.lying();
    const glm::vec3 fd = bed_foot_dir(b);
    if (tps_active()) {
        // Third person: the over-the-shoulder camera has no room in a bedroom (it ended in the wall or outside). A
        // camera of its own: over the side of the bed he came from (the free floor), toward its foot, looking at him.
        glm::vec3 side(S.stand_eye.x - b.mid.x, 0.0f, S.stand_eye.z - b.mid.z);
        side = glm::dot(side, side) > 1e-4f ? glm::normalize(side) : glm::vec3(-fd.z, 0.0f, fd.x);
        eye = b.mid + side * (0.5f * b.width + 0.6f) + fd * 0.5f + glm::vec3(0.0f, 1.25f, 0.0f);
        view = glm::lookAt(eye, b.mid - fd * 0.25f + glm::vec3(0.0f, 0.1f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        return true;
    }
    const glm::vec3 pillow = b.head + fd * 0.12f + glm::vec3(0.0f, 0.22f, 0.0f);
    eye = glm::mix(S.stand_eye, pillow, k);
    const float cp = std::cos(S.stand_pitch);
    const glm::vec3 f0(std::sin(S.stand_yaw) * cp, std::sin(S.stand_pitch), -std::cos(S.stand_yaw) * cp);
    const glm::vec3 f1 = glm::normalize(glm::vec3(0.0f, 1.0f, 0.0f) + fd * 0.55f);
    const glm::vec3 u0(0.0f, 1.0f, 0.0f), u1 = -fd;          // (lying: the top of the picture is toward the head)
    const glm::quat q0 = glm::quatLookAt(f0, u0), q1 = glm::quatLookAt(f1, u1);
    const glm::quat q = glm::slerp(q0, q1, k);
    const glm::vec3 f = q * glm::vec3(0.0f, 0.0f, -1.0f), up = q * glm::vec3(0.0f, 1.0f, 0.0f);
    view = glm::lookAt(eye, eye + f, up);
    return true;
}

// The body on the mattress: on its back, the head on the pillow, the feet toward the foot of the bed - the model
// (x right, y up, -z the way it faces; its origin at the feet) turned so: y along the bed toward the head, -z up.
// From the body standing (`model` in) to that, eased with the lying down.
bool VulkanEngine::sleep_body(glm::mat4& model) const {
    if (!sleep_ || !sleep_->run.busy() || sleep_->bed < 0) return false;
    const SleepState& S = *sleep_;
    const game::Bed& b = S.beds[size_t(S.bed)];
    const glm::vec3 h = -bed_foot_dir(b), up(0.0f, 1.0f, 0.0f), z = -up, x = glm::cross(h, z);
    const glm::vec3 feet = b.head - h * 1.92f + glm::vec3(0.0f, 0.12f, 0.0f);       // (the crown 8 cm from the headboard; the back 12 cm over the mattress)
    const glm::mat4 lying(glm::vec4(x, 0.0f), glm::vec4(h, 0.0f), glm::vec4(z, 0.0f), glm::vec4(feet, 1.0f));
    const float k = S.run.lying();
    const glm::quat q0 = glm::quat_cast(glm::mat3(model)), q1 = glm::quat_cast(glm::mat3(lying));
    glm::mat4 m = glm::mat4_cast(glm::slerp(q0, q1, k));
    m[3] = glm::vec4(glm::mix(glm::vec3(model[3]), feet, k), 1.0f);
    model = m;
    return true;
}

// The prompt at a bed, the dark, and what the night was.
void VulkanEngine::sleep_hud() {
    if (!sleep_ || state_ != State::Playing) return;
    const SleepState& S = *sleep_;
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const float s = glm::clamp(H / 1080.0f, 0.6f, 2.5f);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    const ImU32 kAccent = IM_COL32(255, 150, 40, 255), kPanel = IM_COL32(10, 12, 16, 175), kWhite = IM_COL32(245, 247, 250, 255);
    auto text = [&](float px, ImVec2 p, ImU32 col, const char* tx) {
        dl->AddText(fs, px, ImVec2(p.x + 0.06f * px, p.y + 0.06f * px), IM_COL32(0, 0, 0, 170), tx);
        dl->AddText(fs, px, p, col, tx);
    };
    const std::string key = bind_label(Action::Use);
    auto prompt = [&](float y, const char* t) {          // (the key in its box, what it does - as the doors' prompt)
        const float px = 30.0f * s;
        const ImVec2 sz = fs->CalcTextSizeA(px, 1e9f, 0.0f, t);
        const float kw = std::max(40.0f * s, fs->CalcTextSizeA(px, 1e9f, 0.0f, key.c_str()).x + 18.0f * s);
        const float kh = 40.0f * s, x0 = W * 0.5f - (kw + 14.0f * s + sz.x) * 0.5f;
        dl->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + kw, y + kh), kPanel, 6.0f * s);
        dl->AddRect(ImVec2(x0, y), ImVec2(x0 + kw, y + kh), kAccent, 6.0f * s, 0, 2.0f * s);
        const ImVec2 ks = fs->CalcTextSizeA(px, 1e9f, 0.0f, key.c_str());
        text(px, ImVec2(x0 + (kw - ks.x) * 0.5f, y + 4.0f * s), kWhite, key.c_str());
        text(px, ImVec2(x0 + kw + 14.0f * s, y + 4.0f * s), kWhite, t);
    };
    if (!S.run.busy()) { if (S.look >= 0) prompt(H * 0.62f, "SLEEP"); return; }
    if (const float d = S.run.dark(); d > 0.0f) dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(W, H), IM_COL32(0, 0, 0, int(255.0f * d)));
    char line[96];
    const float px = 34.0f * s;
    if (S.run.phase == game::SleepPhase::Asleep && !S.run.slept) {
        int n = 1, z = 1;
        if (net_ && mp_) for (const MpAvatar& a : mp_->avatars) if (a.id) { ++n; if (a.st.flags & net::kFlagSleep) ++z; }
        if (n > 1) {
            std::snprintf(line, sizeof(line), "WAITING FOR THE OTHERS TO SLEEP  %d / %d", z, n);
            const ImVec2 sz = fs->CalcTextSizeA(px, 1e9f, 0.0f, line);
            text(px, ImVec2(0.5f * (W - sz.x), H * 0.45f), IM_COL32(200, 205, 215, 255), line);
        }
    }
    if (S.run.slept && (S.run.phase == game::SleepPhase::Asleep || S.run.phase == game::SleepPhase::FadeIn)) {
        const int hh = int(S.woke_at) % 24, mm = int((S.woke_at - std::floor(S.woke_at)) * 60.0f);
        std::snprintf(line, sizeof(line), "%02d:%02d   SLEPT %.0f HOURS", hh, mm, double(S.slept_h));
        const ImVec2 sz = fs->CalcTextSizeA(px, 1e9f, 0.0f, line);
        const float a = S.run.phase == game::SleepPhase::FadeIn ? 1.0f - S.run.t / game::SleepRun::kFade : 1.0f;
        text(px, ImVec2(0.5f * (W - sz.x), H * 0.45f), IM_COL32(245, 247, 250, int(255.0f * glm::clamp(a, 0.0f, 1.0f))), line);
    }
    if (S.run.phase != game::SleepPhase::GettingUp) prompt(H * 0.62f, "GET UP");
}

}  // namespace vibe
