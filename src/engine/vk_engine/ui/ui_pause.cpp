// THE PAUSE MENU (2026-12-06, the owner: "make a proper menu ... restart, location (we can select
// location), and settings. Put our current settings under that menu. Make it graphically nice").
//
// Esc / the controller's Start opens it. Its logic - pages, the chosen entry, what a key does - is
// game/menu_nav.h (tests [menu]); this file feeds that one Input a frame, draws what it says and carries
// out what it asks for:
//   RESUME     back into the game
//   RESTART    (asks first) game_restart(): a fresh start - see there what is and is not put back
//   LOCATION   the level's spots (assets/world/<level>.travel, game/travel_spots.h) with a map of the
//              level; choosing one fades to black, moves the player, waits for the place to stream in,
//              sets him down on the nearest safe ground and fades in (menu_travel_*)
//   SETTINGS   the settings window (ui_menu.cpp settings_window_ui) in this menu's colours; Back / Esc
//              lead back here
//   QUIT       closes the game
// Keyboard (arrows / W S, Enter / Space, Esc / Backspace), mouse (the entry under a moving pointer, a
// click) and controller (D-pad / left stick, A, B, Start) all the time - window.cpp InputFrame::nav.
// The look is the HUD's (ui_gamehud.cpp): Bahnschrift, a dark slanted panel, amber for what is chosen;
// every size is a share of the picture's height, so 1280 x 720 and 4K are the same layout.
// The world stands still behind it alone, and goes on in a multiplayer session (vk_engine.cpp world_runs).
//
// Hook: VIBE_TEST_MENU=<page>[:<entry>] (menu_keys below).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/place_stream.h"

#include "engine/globe.h"
#include "engine/highway.h"
#include "engine/log.h"
#include "engine/physics_world.h"
#include "engine/terrain.h"
#include "engine/window.h"
#include "engine/world_places.h"
#include "game/menu_nav.h"
#include "game/travel_spots.h"

#include <imgui.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace vibe {

namespace {

namespace menu = game::menu;
namespace travel = game::travel;

constexpr int kMapN = 96;      // the map's cells each way

struct PauseState {
    menu::State  st;
    menu::Travel go;
    menu::Repeat rep_up, rep_down;
    InputFrame::Nav nav{}, prev{};
    bool   toggle = false;
    int    wheel = 0;
    float  fade = 0.0f;                 // the whole menu, 0..1
    float  page_t = 1.0f;               // seconds since the page changed (its slide-in)
    menu::Page shown = menu::Page::Main;        // the page drawn (kept while the menu fades out)
    int    shown_sel = 0, shown_scroll = 0;
    float  anim[64]{};                  // per entry: how much it is the chosen one, eased
    bool   swallow = false;             // the button that closed the menu is still down: not the game's
    std::string toast; float toast_t = 0.0f;
    // the level's spots
    bool   spots_read = false;
    std::vector<travel::Resolved> spots;
    // the map: a colour per cell, made the first time the Location page opens
    bool   map_made = false;
    glm::vec2 map_min{0.0f}; float map_size = 1.0f;
    std::vector<ImU32> map;
    std::vector<glm::vec2> map_road;
    // travelling
    glm::vec3 hold{0.0f};
    bool   restart_after = false;
};
PauseState g_pm;

const ImU32 kAmber = IM_COL32(255, 150, 40, 255);
const ImU32 kInk   = IM_COL32(14, 15, 18, 255);
const ImU32 kDim   = IM_COL32(176, 182, 192, 255);
const ImU32 kWhite = IM_COL32(245, 247, 250, 255);

ImU32 fade_col(ImU32 c, float a) {
    const int al = int(float((c >> IM_COL32_A_SHIFT) & 0xFF) * glm::clamp(a, 0.0f, 1.0f) + 0.5f);
    return (c & ~IM_COL32_A_MASK) | (ImU32(al) << IM_COL32_A_SHIFT);
}
ImU32 mix_col(ImU32 a, ImU32 b, float t) {
    t = glm::clamp(t, 0.0f, 1.0f);
    ImU32 out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        const float x = float((a >> sh) & 0xFF), y = float((b >> sh) & 0xFF);
        out |= ImU32(int(x + (y - x) * t + 0.5f) & 0xFF) << sh;
    }
    return out;
}
float ease_out(float x) { x = glm::clamp(x, 0.0f, 1.0f); return 1.0f - (1.0f - x) * (1.0f - x) * (1.0f - x); }

}  // namespace

// ---------------------------------------------------------------------------------------------
// The level's spots (assets/world/home.travel) with their places looked up in the registry.
// ---------------------------------------------------------------------------------------------
static void spots_read() {
    PauseState& G = g_pm;
    if (G.spots_read) return;
    G.spots_read = true;
    const char* path = "assets/world/home.travel";
    std::ifstream f(path, std::ios::binary);
    if (!f) { log::errorf("[menu] %s is missing: the Location page is empty", path); return; }
    std::stringstream ss; ss << f.rdbuf();
    std::vector<travel::Spot> raw;
    std::string err;
    if (!travel::parse(ss.str(), raw, &err)) { log::errorf("[menu] %s - %s: the Location page is empty", path, err.c_str()); return; }
    const places::Registry& reg = places::home();
    std::vector<std::string> missing;
    G.spots = travel::resolve(raw, [&](const std::string& id, glm::vec2& o) {
        const places::Place* p = reg.find(id);
        if (!p) return false;
        if (p->has_at) o = glm::vec2(p->at.x, p->at.z);
        else if (p->shape == places::Shape::Rect) o = glm::vec2(0.5f * (p->a.x + p->a.z), 0.5f * (p->a.y + p->a.w));
        else o = glm::vec2(p->a.x, p->a.y);
        return true;
    }, &missing);
    for (const std::string& m : missing) log::warnf("[menu] %s: the spot %s is left out - the level has no such place", path, m.c_str());
    log::infof("[menu] %s: %zu spots", path, G.spots.size());
}

// For the map (ui_map.cpp): the level's spots, and a journey to one asked for there.
const std::vector<game::travel::Resolved>& pause_spots() { spots_read(); return g_pm.spots; }

bool VulkanEngine::menu_travel_to(int spot) {
    PauseState& G = g_pm;
    spots_read();
    if (spot < 0 || spot >= int(G.spots.size()) || G.go.busy()) return false;
    if (pilot_flying()) { G.toast = "TRAVEL: NOT AT AN AIRCRAFT'S CONTROLS - LAND AND GET OUT FIRST"; G.toast_t = 3.5f; return false; }
    G.go.start(spot);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Opening, closing, the keys (once a frame from loop_handle_keys), the test hook.
// ---------------------------------------------------------------------------------------------
void VulkanEngine::menu_close() {
    g_pm.st.page = menu::Page::Closed;
    g_pm.swallow = true;
    state_ = State::Playing;
    window_->set_cursor_captured(true);
}

void VulkanEngine::menu_keys(InputFrame& in, bool menu_edge, float dt) {
    PauseState& G = g_pm;
    if (map_is_open()) { G.prev = in.nav; menu_travel_tick(dt); return; }       // (the full map has the keys: ui_map.cpp)
    G.nav = in.nav;
    G.wheel += in.wheel;
    if (state_ == State::Playing) {
        if (menu_edge && !G.go.busy()) {
            menu::open(G.st);
            G.page_t = 0.0f;
            G.prev = in.nav;
            state_ = State::Paused;
            window_->set_cursor_captured(false);
        }
        // (A closed the menu and is still down: it is not a jump; B: not a crouch)
        if (G.swallow) {
            if (in.nav.accept || in.nav.back) { in.jump = false; in.crawl = false; in.fire = false; in.fire_held = false; }
            else G.swallow = false;
        }
    } else if (menu_edge) {
        G.toggle = true;
    }
    // VIBE_TEST_MENU=<page>[:<entry>]: the menu open at frame 5 on main / restart (its question) / location / settings (controls, cpad, weather: the settings on that tab), that entry chosen; go:<spot id> travels there at frame 60, dorestart restarts at frame 60 (tests)
    static const char* test = std::getenv("VIBE_TEST_MENU");
    if (test && frame_number_ == 5 && std::strncmp(test, "go:", 3) != 0 && std::strcmp(test, "dorestart") != 0) {
        const char* colon = std::strchr(test, ':');
        const int entry = colon ? std::atoi(colon + 1) : -1;
        menu::open(G.st);
        spots_read();
        if (!std::strncmp(test, "restart", 7)) { G.st.sel = G.st.main_sel = int(menu::Item::Restart); G.st.page = menu::Page::Confirm; G.st.sel = std::max(entry, 0); }
        else if (!std::strncmp(test, "location", 8)) { G.st.main_sel = int(menu::Item::Location); G.st.page = menu::Page::Location; G.st.sel = std::clamp(entry, 0, std::max(0, int(G.spots.size()) - 1)); }
        else if (!std::strncmp(test, "settings", 8) || test[0] == 'c' || test[0] == 'w') { G.st.main_sel = int(menu::Item::Settings); G.st.page = menu::Page::Settings; }
        else if (entry >= 0) G.st.sel = std::min(entry, int(menu::Item::Count) - 1);
        G.page_t = 1.0f; G.fade = 1.0f;
        state_ = State::Paused;
        window_->set_cursor_captured(false);
    }
    if (test && frame_number_ == 60) {
        if (!std::strncmp(test, "go:", 3)) {
            spots_read();
            for (size_t i = 0; i < G.spots.size(); ++i) if (G.spots[i].id == test + 3) G.go.start(int(i));
            if (!G.go.busy()) log::errorf("[menu] test: no spot '%s'", test + 3);
        } else if (!std::strcmp(test, "dorestart")) {
            game_restart();
        }
    }
    menu_travel_tick(dt);
}

// ---------------------------------------------------------------------------------------------
// RESTART: a fresh start.
//   Put back: the player on foot at the level's first spot (out of any car), full health, no
//   flying, the first weapon in the hand, nothing half done (reload, crouch). Alone (no other
//   player in the session): every players' car back in its bay as new, crashed aircraft made again.
//   NOT put back: the world's own state - craters, broken walls and glass, the traffic and the
//   people, the clock and the weather - and the settings. In a session with others only the own
//   player starts again: the cars and the world are everybody's.
// ---------------------------------------------------------------------------------------------
void VulkanEngine::game_restart() {
    PauseState& G = g_pm;
    spots_read();
    const bool shared = net_ && !net_->players().empty();
    if (jeep_ && (jeep_driving() || car_entry_busy() || jeep_ride_ >= 0)) jeep_use(true);
    if (jeep_ride_ >= 0) jeep_use(true);
    fly_mode_ = false;
    player_.velocity = glm::vec3(0.0f);
    player_.crouch_factor = 0.0f;
    player_.step_smooth_offset = 0.0f; player_.step_smooth_vel = 0.0f; player_.step_smooth_prev = 0.0f;
    body_reload_left_ = 0.0f;
    weapon_ = 0;
    holstered_ = false;
    if (mp_) { mp_->health = 100.0f; mp_->hurt = 0.0f; }
    wanted_died(net_ ? net_->id() : 0u);      // (WANTED: a restart clears the stars)
    int cars = 0;
    if (!shared) {
        // The players' cars: as new, and back where they stood at the start - by the code that put them
        // there (jeep_tick's first placement runs again for a car that is not posed).
        if (jeep_ && physics_ && !jeep_->driving) {
            if (jeep_->spawned) {
                if (jeep_->patch_busy && jeep_->patch_job.valid()) jeep_->patch_job.wait();
                jeep_->patch_busy = false;
                physics_->vehicle_remove();
                jeep_->spawned = false;
            }
            for (JeepState* c : jeep_all_) { if (c->net_owner) continue; car_damage_reset(*c); ++cars; }
            jeep_->posed = false;
        }
        for (float& t : pilot_respawn_t_) t = 0.0f;
    }
    log::infof("[menu] restart: the player to the start, full health%s", shared ? " (a session with others: the cars and the world are left as they are)"
               : (", " + std::to_string(cars) + " cars as new in their bays").c_str());
    if (!G.spots.empty()) G.go.start(0);
    else {
        globe_go_home();
        player_.position = glm::vec3(30.741f, 27.9f, 118.9f); player_.yaw = 0.6f; player_.pitch = 0.0f;
        prev_player_position_ = player_.position;
    }
}

// ---------------------------------------------------------------------------------------------
// TRAVELLING to a spot (game/menu_nav.h Travel): out to black - the move - the wait - set down - in.
// ---------------------------------------------------------------------------------------------
// The move, behind black: the player stands at the spot (on the ground as drawn there), held.
void VulkanEngine::menu_travel_move(int spot) {
    PauseState& G = g_pm;
    if (spot < 0 || spot >= int(G.spots.size())) return;
    const travel::Resolved& S = G.spots[size_t(spot)];
    if (jeep_ && (jeep_driving() || car_entry_busy() || jeep_ride_ >= 0)) jeep_use(true);
    if (jeep_ride_ >= 0) jeep_use(true);
    fly_mode_ = false;
    globe_go_home();
    const float gy = people_ground(S.xz.x, S.xz.y);
    player_.position = glm::vec3(S.xz.x, gy + game::Player::kHalfExtents.y + 0.3f, S.xz.y);
    player_.velocity = glm::vec3(0.0f);
    player_.yaw = S.yaw; player_.pitch = 0.0f;
    player_.crouch_factor = 0.0f; player_.step_smooth_offset = 0.0f; player_.step_smooth_vel = 0.0f; player_.step_smooth_prev = 0.0f;
    prev_player_position_ = player_.position;
    near_static_src_[0] = SIZE_MAX;
    globe_moved_player_ = true;                 // (a test that holds the player where he stands holds him here now)             // (the player's colliders: taken again there)
    rocket_.cam_yaw = player_.yaw;
    G.hold = player_.position;
    log::infof("[menu] travel: to %s (%.0f, %.0f), the ground there at %.1f m - waiting for the place", S.name.c_str(), double(S.xz.x), double(S.xz.y), double(gy));
}

// Set down for good: the nearest point to the spot that is dry, level, under the open sky (no roof,
// no tree, no car over it) and free of vehicles and people - game/travel_spots.h ring_offset.
void VulkanEngine::menu_travel_set_down(int spot) {
    PauseState& G = g_pm;
    if (spot < 0 || spot >= int(G.spots.size())) return;
    const travel::Resolved& S = G.spots[size_t(spot)];
    const float half = game::Player::kHalfExtents.y;
    glm::vec2 at = S.xz; int used = -1;
    const char* why0 = "";        // why the spot itself was not taken
    const float waited = G.go.t_hold;
    for (int i = 0; i < travel::kRingTries && used < 0; ++i) {
        const glm::vec2 c = S.xz + travel::ring_offset(i);
        const float h = people_ground(c.x, c.y);
        if (h < water_surface_live(c.x, c.y) + 0.15f) { if (i == 0) why0 = "water"; continue; }                                     // in the water
        if (!travel::level_enough(h, people_ground(c.x, c.y - 1.2f), people_ground(c.x + 1.2f, c.y), people_ground(c.x, c.y + 1.2f), people_ground(c.x - 1.2f, c.y))) { if (i == 0) why0 = "not level"; continue; }
        bool open_sky = true;
        if (physics_) {
            static const glm::vec2 kCol[5] = { { 0.0f, 0.0f }, { 0.45f, 0.0f }, { -0.45f, 0.0f }, { 0.0f, 0.45f }, { 0.0f, -0.45f } };
            for (const glm::vec2& o : kCol) {
                const PhysicsWorld::RayHit r = physics_->raycast(glm::vec3(c.x + o.x, h + 30.0f, c.y + o.y), glm::vec3(0.0f, -1.0f, 0.0f), 30.0f - 0.6f);
                if (r.hit) { open_sky = false; break; }
            }
        }
        if (!open_sky) { if (i == 0) why0 = "something over it"; continue; }
        if (!vspace_free(glm::vec3(c.x, h, c.y), 0.0f, 0.8f, 0.8f)) { if (i == 0) why0 = "a vehicle or somebody there"; continue; }                       // a car or somebody stands there
        at = c; used = i;
    }
    const float gy = people_ground(at.x, at.y);
    player_.position = glm::vec3(at.x, gy + half + 0.05f, at.y);
    player_.velocity = glm::vec3(0.0f);
    player_.on_ground = false;
    prev_player_position_ = player_.position;
    near_static_src_[0] = SIZE_MAX;
    globe_moved_player_ = true;                 // (a test that holds the player where he stands holds him here now)
    if (used < 0) log::warnf("[menu] travel: no safe ground within 30 m of %s - set down at the spot itself (%.1f, %.1f, %.1f)", S.name.c_str(), double(at.x), double(player_.position.y), double(at.y));
    else log::infof("[menu] travel: set down at %s (%.1f, %.1f, %.1f), %.1f m from the spot (try %d%s%s), after %.2f s behind black", S.name.c_str(), double(at.x), double(player_.position.y), double(at.y),
                    double(glm::length(at - S.xz)), used, *why0 ? "; the spot itself: " : "", why0, double(waited));
}

void VulkanEngine::menu_travel_tick(float dt) {
    PauseState& G = g_pm;
    if (!G.go.busy()) return;
    // the place has streamed in: none of the level's places is still being read or built
    bool ready = true;
    if (pstream_) for (const auto& p : pstream_->places) if (p.stage == PlaceStreamState::Preparing || p.stage == PlaceStreamState::Building) ready = false;
    const int spot = G.go.spot;
    const int what = G.go.step(glm::clamp(dt, 0.001f, 0.1f), ready);
    if (what == 1) menu_travel_move(spot);
    if (what == 2) menu_travel_set_down(spot);
    if (G.go.stage == menu::Travel::Hold) {            // held where he was put: nothing falls, nothing walks
        player_.position = G.hold;
        player_.velocity = glm::vec3(0.0f);
        prev_player_position_ = G.hold;
    }
}

// ---------------------------------------------------------------------------------------------
// The picture.
// ---------------------------------------------------------------------------------------------
void VulkanEngine::build_menu_ui() {
    aim_assist_hud();                    // (the aim assist's test target, if a test asked for one)
    PauseState& G = g_pm;
    ImGuiIO& io = ImGui::GetIO();
    const float dt = glm::clamp(io.DeltaTime, 0.001f, 0.1f);
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const float s = glm::clamp(H / 1080.0f, 0.5f, 3.0f);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    ImFont* fb = font_hud_big_ ? font_hud_big_ : ImGui::GetFont();
    const bool open = state_ == State::Paused && !map_is_open();      // (the full map pauses too: ui_map.cpp)
    if (open && !G.st.open()) { menu::open(G.st); G.page_t = 0.0f; }
    G.fade = menu::fade_step(G.fade, open, dt);

    // Travelling: the black, and a line saying where to (over everything).
    if (G.go.busy()) {
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const float b = G.go.black();
        fg->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(W, H), IM_COL32(0, 0, 0, int(255.0f * b)));
        if (G.go.spot >= 0 && G.go.spot < int(G.spots.size()) && b > 0.5f) {
            const char* name = G.spots[size_t(G.go.spot)].name.c_str();
            char up[64]; size_t n = 0;
            for (; name[n] && n + 1 < sizeof(up); ++n) up[n] = char(std::toupper(static_cast<unsigned char>(name[n])));
            up[n] = 0;
            const float px = 44.0f * s, a = (b - 0.5f) * 2.0f;
            const ImVec2 sz = fb->CalcTextSizeA(px, 1e9f, 0.0f, up);
            fg->AddText(fb, px, ImVec2(0.5f * (W - sz.x), 0.5f * H - sz.y), fade_col(kWhite, a), up);
            fg->AddRectFilled(ImVec2(0.5f * W - 40.0f * s, 0.5f * H + 10.0f * s), ImVec2(0.5f * W + 40.0f * s, 0.5f * H + 14.0f * s), fade_col(kAmber, a));
        }
    }
    if (G.toast_t > 0.0f) {
        G.toast_t -= dt;
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const float a = glm::clamp(G.toast_t / 0.4f, 0.0f, 1.0f), px = 24.0f * s;
        const ImVec2 sz = fs->CalcTextSizeA(px, 1e9f, 0.0f, G.toast.c_str());
        const ImVec2 p(0.5f * (W - sz.x), H * 0.78f);
        fg->AddRectFilled(ImVec2(p.x - 18.0f * s, p.y - 10.0f * s), ImVec2(p.x + sz.x + 18.0f * s, p.y + sz.y + 10.0f * s), fade_col(IM_COL32(10, 12, 16, 220), a));
        fg->AddRectFilled(ImVec2(p.x - 18.0f * s, p.y - 10.0f * s), ImVec2(p.x - 14.0f * s, p.y + sz.y + 10.0f * s), fade_col(kAmber, a));
        fg->AddText(fs, px, p, fade_col(kWhite, a), G.toast.c_str());
    }
    if (!open && G.fade <= 0.0f) { G.toggle = false; G.wheel = 0; G.prev = G.nav; return; }

    spots_read();
    const int n_spots = int(G.spots.size());
    const bool shared = net_ && !net_->players().empty();
    const bool pad = in_using_pad_;

    // ---- the layout (all of it a share of the height) ----
    const float x0 = 120.0f * s;                              // the left margin
    const float main_y0 = 400.0f * s, main_pitch = 76.0f * s, main_w = 430.0f * s;
    const float list_y0 = 250.0f * s, row_h = 60.0f * s, list_w = 600.0f * s;
    const int   rows_vis = std::clamp(int((H - list_y0 - 120.0f * s) / row_h), 3, 12);
    const float dlg_w = 720.0f * s, dlg_h = 330.0f * s;
    const ImVec2 dlg0(0.5f * (W - dlg_w), 0.5f * (H - dlg_h));
    const float btn_w = 250.0f * s, btn_h = 64.0f * s, btn_y = dlg0.y + dlg_h - btn_h - 34.0f * s;
    menu::Config cfg;
    cfg.locations = n_spots; cfg.quit = true; cfg.visible = rows_vis;
    auto entry_rect = [&](menu::Page page, int i, int scroll, ImVec2& a, ImVec2& b) {
        if (page == menu::Page::Main) { a = ImVec2(x0 - 24.0f * s, main_y0 + main_pitch * float(i)); b = ImVec2(x0 + main_w, a.y + main_pitch - 10.0f * s); return true; }
        if (page == menu::Page::Confirm) { a = ImVec2(i == 0 ? dlg0.x + 0.5f * dlg_w - btn_w - 14.0f * s : dlg0.x + 0.5f * dlg_w + 14.0f * s, btn_y); b = ImVec2(a.x + btn_w, a.y + btn_h); return true; }
        if (page == menu::Page::Location) {
            if (i < scroll || i >= scroll + rows_vis) return false;
            a = ImVec2(x0 - 24.0f * s, list_y0 + row_h * float(i - scroll)); b = ImVec2(x0 + list_w, a.y + row_h - 6.0f * s);
            return true;
        }
        return false;
    };

    // ---- this frame's input, the step, what it asks for ----
    if (open) {
        menu::Input in;
        const bool confirm = G.st.page == menu::Page::Confirm;
        in.up = G.rep_up.step((G.nav.up || (confirm && G.nav.left)) && !G.nav.down, dt);
        in.down = G.rep_down.step((G.nav.down || (confirm && G.nav.right)) && !G.nav.up, dt);
        in.accept = G.nav.accept && !G.prev.accept;
        in.back = G.nav.back && !G.prev.back && G.st.page != menu::Page::Settings;     // (in the settings B is ImGui's first: settings_window_ui)
        in.toggle = G.toggle;
        in.wheel = G.wheel;
        if (rebind_action_ >= 0 || io.WantTextInput) in = menu::Input{};                // (a key being bound, a number being typed: not ours)
        const int n = menu::count(G.st, cfg);
        for (int i = 0; i < n; ++i) {
            ImVec2 a, b;
            if (entry_rect(G.st.page, i, G.st.scroll, a, b) && io.MousePos.x >= a.x && io.MousePos.x < b.x && io.MousePos.y >= a.y && io.MousePos.y < b.y) in.hover = i;
        }
        in.pointer_moved = io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
        in.click = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && G.st.page != menu::Page::Settings;
        const menu::Page before = G.st.page;
        const menu::Cmd cmd = menu::step(G.st, in, cfg);
        if (G.st.page != before && G.st.open()) G.page_t = 0.0f;
        const auto not_flying = [&](const char* what) {
            if (!pilot_flying()) return true;
            G.toast = std::string(what) + ": NOT AT AN AIRCRAFT'S CONTROLS - LAND AND GET OUT FIRST"; G.toast_t = 3.5f;
            return false;
        };
        switch (cmd) {
        case menu::Cmd::Resume: menu_close(); break;
        case menu::Cmd::Restart: menu_close(); if (not_flying("RESTART")) game_restart(); break;
        case menu::Cmd::Travel: menu_close(); if (not_flying("LOCATION") && G.st.travel >= 0 && G.st.travel < n_spots) G.go.start(G.st.travel); break;
        case menu::Cmd::Quit: window_->request_close(); break;
        case menu::Cmd::Map: menu_close(); map_set_open(true); break;
        case menu::Cmd::Story: menu_close(); if (not_flying("STORY MODE")) story_start("intro"); break;      // (the story's first scene; at its end the player plays on: story/story.cpp)
        default: break;
        }
    }
    G.toggle = false; G.wheel = 0; G.prev = G.nav;
    if (G.st.open()) { G.shown = G.st.page; G.shown_sel = G.st.sel; G.shown_scroll = G.st.scroll; }
    G.page_t += dt;
    const menu::Page page = G.shown;
    const int sel = G.shown_sel;
    const float A = G.fade;                                   // everything's alpha
    const float k_page = ease_out(G.page_t / 0.16f);          // the page's slide-in
    const float slide = (1.0f - k_page) * 26.0f * s;
    for (int i = 0; i < 64; ++i) {
        const float want = (i == sel) ? 1.0f : 0.0f;
        G.anim[i] += (want - G.anim[i]) * std::min(1.0f, dt * 16.0f);
    }
    const float now = float(glfwGetTime());

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    auto size_of = [&](ImFont* f, float px, const char* t) { return f->CalcTextSizeA(px, 1e9f, 0.0f, t); };
    auto text = [&](ImFont* f, float px, ImVec2 p, ImU32 col, const char* t, float a = 1.0f) {
        dl->AddText(f, px, ImVec2(p.x + 0.05f * px, p.y + 0.05f * px), fade_col(IM_COL32(0, 0, 0, 150), a * A), t);
        dl->AddText(f, px, p, fade_col(col, a * A), t);
    };
    // letter-spaced capitals (the HUD's labels); returns the width
    auto label = [&](ImVec2 p, float px, ImU32 col, const char* t, float a = 1.0f, float gap = 0.16f) {
        char one[2] = { 0, 0 };
        const float x_start = p.x;
        for (const char* c = t; *c; ++c) {
            one[0] = *c;
            dl->AddText(fs, px, p, fade_col(col, a * A), one);
            p.x += size_of(fs, px, one).x + gap * px;
        }
        return p.x - x_start;
    };
    auto slanted = [&](ImVec2 a, ImVec2 b, float lean, ImU32 col) {
        dl->AddQuadFilled(ImVec2(a.x + lean, a.y), ImVec2(b.x + lean, a.y), ImVec2(b.x, b.y), ImVec2(a.x, b.y), col);
    };

    // ---- the game behind: dimmed, darker toward the left where the text stands, a soft frame ----
    {
        dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(W, H), IM_COL32(6, 8, 12, int(118.0f * A)));
        const ImU32 l = IM_COL32(6, 8, 12, int(205.0f * A)), r = IM_COL32(6, 8, 12, 0);
        dl->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), ImVec2(W * 0.62f, H), l, r, r, l);
        const ImU32 e = IM_COL32(0, 0, 0, int(150.0f * A)), z = IM_COL32(0, 0, 0, 0);
        dl->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), ImVec2(W, 170.0f * s), e, e, z, z);
        dl->AddRectFilledMultiColor(ImVec2(0.0f, H - 190.0f * s), ImVec2(W, H), z, z, e, e);
        if (page == menu::Page::Settings || page == menu::Page::Location)
            dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(W, H), IM_COL32(6, 8, 12, int(70.0f * A * k_page)));
    }

    // ---- the heading: the game's name on Main, the page's name elsewhere ----
    {
        const bool main_like = page == menu::Page::Main || page == menu::Page::Confirm;
        const char* title = main_like ? "VIBE" : page == menu::Page::Location ? "LOCATION" : "SETTINGS";
        const float px = main_like ? 150.0f * s : 78.0f * s;
        const float ty = main_like ? 150.0f * s : 96.0f * s;
        const float off = main_like ? 0.0f : slide;
        // a small line over it
        const float lw = label(ImVec2(x0 + 4.0f * s - off, ty - 30.0f * s), 17.0f * s, kAmber, main_like ? (shared ? "PAUSED FOR YOU  /  THE WORLD GOES ON" : "GAME PAUSED") : "MENU  /", 0.95f);
        (void)lw;
        text(fb, px, ImVec2(x0 - off, ty - 6.0f * s), kWhite, title);
        const ImVec2 tsz = size_of(fb, px, title);
        const float uy = ty + tsz.y * 0.90f;
        slanted(ImVec2(x0 + 2.0f * s - off, uy), ImVec2(x0 + 2.0f * s - off + (main_like ? 120.0f : 84.0f) * s * (0.4f + 0.6f * ease_out(A)), uy + 7.0f * s), 5.0f * s, fade_col(kAmber, A));
        if (main_like) {
            // where the player is and what time it is there
            char buf[96];
            int best = -1; float bd = 1e9f;
            if (globe::current().home) for (int i = 0; i < n_spots; ++i) {
                const float d = glm::distance(G.spots[size_t(i)].xz, glm::vec2(player_.position.x, player_.position.z));
                if (d < bd) { bd = d; best = i; }
            }
            const float hours = std::fmod(std::max(rt_.time_of_day, 0.0f), 24.0f);
            std::snprintf(buf, sizeof(buf), "%02d:%02d", int(hours), int((hours - std::floor(hours)) * 60.0f));
            float lx = x0 + 6.0f * s; const float ly = uy + 34.0f * s;
            lx += label(ImVec2(lx, ly), 17.0f * s, kDim, buf, 0.9f) + 22.0f * s;
            if (best >= 0) {
                std::string where = bd < 60.0f ? G.spots[size_t(best)].name : travel::distance_text(bd) + " FROM " + G.spots[size_t(best)].name;
                for (char& c : where) c = char(std::toupper(static_cast<unsigned char>(c)));
                dl->AddRectFilled(ImVec2(lx - 12.0f * s, ly + 3.0f * s), ImVec2(lx - 10.0f * s, ly + 17.0f * s), fade_col(kDim, 0.5f * A));
                label(ImVec2(lx, ly), 17.0f * s, kDim, where.c_str(), 0.9f);
            }
        }
    }

    // One entry of a list: the chosen one an amber slanted bar with dark text, the others plain.
    auto entry = [&](ImVec2 a, ImVec2 b, int i, const char* name, float px, float alpha, const char* right = nullptr) {
        const float an = G.anim[std::min(i, 63)];
        const float lean = 10.0f * s;
        if (an > 0.01f) {
            const float grow = ease_out(an);
            slanted(ImVec2(a.x, a.y), ImVec2(a.x + (b.x - a.x) * (0.55f + 0.45f * grow), b.y), lean, fade_col(kAmber, an * alpha * A));
            slanted(ImVec2(a.x - 12.0f * s, a.y), ImVec2(a.x - 5.0f * s, b.y), lean, fade_col(kWhite, an * alpha * A));
        }
        const ImVec2 tsz = size_of(fb, px, name);
        const ImVec2 tp(a.x + 24.0f * s + lean * 0.5f + 12.0f * s * an, a.y + 0.5f * ((b.y - a.y) - tsz.y) + 0.04f * px);
        if (an < 0.6f) dl->AddText(fb, px, ImVec2(tp.x + 0.05f * px, tp.y + 0.05f * px), fade_col(IM_COL32(0, 0, 0, 150), alpha * A * (1.0f - an)), name);
        dl->AddText(fb, px, tp, fade_col(mix_col(kDim, kInk, an), alpha * A), name);
        if (right) {
            const float rpx = px * 0.62f;
            const ImVec2 rs = size_of(fs, rpx, right);
            dl->AddText(fs, rpx, ImVec2(b.x - rs.x - 22.0f * s, a.y + 0.5f * ((b.y - a.y) - rs.y)), fade_col(mix_col(kDim, kInk, an), alpha * A * 0.9f), right);
        }
    };

    // ---- Main (also dimmed behind the restart's question) ----
    if (page == menu::Page::Main || page == menu::Page::Confirm) {
        const float al = page == menu::Page::Confirm ? 0.28f : 1.0f;
        const int n = menu::main_count(cfg);
        for (int i = 0; i < n; ++i) {
            ImVec2 a, b; entry_rect(menu::Page::Main, i, 0, a, b);
            const float st_k = ease_out((G.fade * 0.16f + (page == menu::Page::Main ? G.page_t : 1.0f) - 0.025f * float(i)) / 0.16f);      // (the entries come in one after the other)
            a.x -= (1.0f - st_k) * 30.0f * s; b.x -= (1.0f - st_k) * 30.0f * s;
            if (page == menu::Page::Confirm) {
                // (its own choice is Main's "Restart", not the question's)
                const ImVec2 tsz = size_of(fb, 44.0f * s, menu::item_label(menu::Item(i)));
                dl->AddText(fb, 44.0f * s, ImVec2(a.x + 29.0f * s, a.y + 0.5f * ((b.y - a.y) - tsz.y)), fade_col(i == int(menu::Item::Restart) ? kWhite : kDim, al * A), menu::item_label(menu::Item(i)));
            } else {
                entry(a, b, i, menu::item_label(menu::Item(i)), 44.0f * s, al * st_k);
            }
        }
    }

    // ---- the restart's question ----
    if (page == menu::Page::Confirm) {
        const float k = k_page;
        const ImVec2 d0(dlg0.x, dlg0.y + (1.0f - k) * 18.0f * s), d1(d0.x + dlg_w, d0.y + dlg_h);
        dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(W, H), IM_COL32(0, 0, 0, int(90.0f * A * k)));
        dl->AddRectFilled(d0, d1, IM_COL32(12, 14, 19, int(242.0f * A * k)));
        dl->AddRectFilled(d0, ImVec2(d1.x, d0.y + 5.0f * s), fade_col(kAmber, A * k));
        dl->AddRect(d0, d1, IM_COL32(255, 255, 255, int(26.0f * A * k)));
        text(fb, 46.0f * s, ImVec2(d0.x + 44.0f * s, d0.y + 38.0f * s), kWhite, "RESTART?", k);
        const char* l1 = shared ? "You start again at the chapel, on foot, with full health." : "You start again at the chapel, on foot, with full health.";
        const char* l2 = shared ? "The others play on: the cars and the world stay as they are." : "Your cars stand in their bays again, as new. The world's damage stays.";
        text(fs, 24.0f * s, ImVec2(d0.x + 46.0f * s, d0.y + 112.0f * s), kDim, l1, k);
        text(fs, 24.0f * s, ImVec2(d0.x + 46.0f * s, d0.y + 146.0f * s), kDim, l2, k);
        for (int i = 0; i < 2; ++i) {
            ImVec2 a, b; entry_rect(menu::Page::Confirm, i, 0, a, b);
            a.y += (1.0f - k) * 18.0f * s; b.y += (1.0f - k) * 18.0f * s;
            const float an = G.anim[i];
            dl->AddRectFilled(a, b, fade_col(mix_col(IM_COL32(36, 40, 48, 255), kAmber, an), A * k));
            if (an < 0.5f) dl->AddRect(a, b, IM_COL32(255, 255, 255, int(40.0f * A * k)));
            const char* t = i == 0 ? "CANCEL" : "RESTART";
            const ImVec2 tsz = size_of(fb, 30.0f * s, t);
            dl->AddText(fb, 30.0f * s, ImVec2(0.5f * (a.x + b.x - tsz.x), 0.5f * (a.y + b.y - tsz.y) + 1.0f * s), fade_col(mix_col(kWhite, kInk, an), A * k), t);
        }
    }

    // ---- Location: the list, and the level's map with the spot on it ----
    if (page == menu::Page::Location) {
        if (n_spots == 0) text(fs, 26.0f * s, ImVec2(x0, list_y0), kDim, "This level's file names no places (assets/world/home.travel).", k_page);
        const glm::vec2 me(player_.position.x, player_.position.z);
        const bool at_home = globe::current().home;
        for (int i = G.shown_scroll; i < std::min(n_spots, G.shown_scroll + rows_vis); ++i) {
            ImVec2 a, b; if (!entry_rect(menu::Page::Location, i, G.shown_scroll, a, b)) continue;
            a.x -= slide; b.x -= slide;
            const std::string dist = at_home ? travel::distance_text(glm::distance(G.spots[size_t(i)].xz, me)) : std::string();
            std::string up = G.spots[size_t(i)].name;
            for (char& c : up) c = char(std::toupper(static_cast<unsigned char>(c)));
            entry(a, b, i, up.c_str(), 31.0f * s, k_page, dist.c_str());
        }
        if (n_spots > rows_vis) {      // where the window is in the list
            const float y_a = list_y0, y_b = list_y0 + row_h * float(rows_vis) - 6.0f * s, sx = x0 + list_w + 22.0f * s;
            dl->AddRectFilled(ImVec2(sx, y_a), ImVec2(sx + 3.0f * s, y_b), IM_COL32(255, 255, 255, int(28.0f * A * k_page)));
            const float f0 = float(G.shown_scroll) / float(n_spots), f1 = float(G.shown_scroll + rows_vis) / float(n_spots);
            dl->AddRectFilled(ImVec2(sx, glm::mix(y_a, y_b, f0)), ImVec2(sx + 3.0f * s, glm::mix(y_a, y_b, f1)), fade_col(kAmber, A * k_page));
        }
        // the map: made once (the land's height in cells, the water, the coast road)
        if (!G.map_made && n_spots > 0) {
            G.map_made = true;
            glm::vec2 lo(1e9f), hi(-1e9f);
            for (const auto& sp : G.spots) { lo = glm::min(lo, sp.xz); hi = glm::max(hi, sp.xz); }
            const glm::vec2 mid = 0.5f * (lo + hi);
            G.map_size = std::max(hi.x - lo.x, hi.y - lo.y) * 1.16f + 300.0f;
            G.map_min = mid - glm::vec2(0.5f * G.map_size);
            std::vector<float> hgt(size_t(kMapN + 1) * size_t(kMapN + 1));
            const float cell = G.map_size / float(kMapN);
            const float sea = rt_.water_level;
            for (int j = 0; j <= kMapN; ++j) for (int i = 0; i <= kMapN; ++i) {
                const float x = G.map_min.x + cell * float(i), z = G.map_min.y + cell * float(j);
                hgt[size_t(j) * size_t(kMapN + 1) + size_t(i)] = world_ground_height(x, z, sea, 5);
            }
            G.map.resize(size_t(kMapN + 1) * size_t(kMapN + 1));
            for (int j = 0; j <= kMapN; ++j) for (int i = 0; i <= kMapN; ++i) {
                const auto at = [&](int ii, int jj) { return hgt[size_t(std::clamp(jj, 0, kMapN)) * size_t(kMapN + 1) + size_t(std::clamp(ii, 0, kMapN))]; };
                const float h = at(i, j);
                glm::vec3 c;
                if (h < sea + 0.3f) {
                    const float deep = glm::clamp((sea - h) / 30.0f, 0.0f, 1.0f);
                    c = glm::mix(glm::vec3(44.0f, 74.0f, 92.0f), glm::vec3(24.0f, 44.0f, 62.0f), deep);
                } else {
                    const float t = glm::clamp((h - sea) / 170.0f, 0.0f, 1.0f);
                    c = t < 0.5f ? glm::mix(glm::vec3(58.0f, 74.0f, 52.0f), glm::vec3(96.0f, 98.0f, 66.0f), t * 2.0f)
                                 : glm::mix(glm::vec3(96.0f, 98.0f, 66.0f), glm::vec3(138.0f, 130.0f, 116.0f), t * 2.0f - 1.0f);
                    // lit from the north-west: the slopes read as relief
                    const float sx = (at(i + 1, j) - at(i - 1, j)) / (2.0f * cell);
                    const float sz = (at(i, j + 1) - at(i, j - 1)) / (2.0f * cell);
                    c *= glm::clamp(1.0f + (sx + sz) * 0.9f, 0.62f, 1.38f);
                }
                c = glm::clamp(c, glm::vec3(0.0f), glm::vec3(255.0f));
                G.map[size_t(j) * size_t(kMapN + 1) + size_t(i)] = IM_COL32(int(c.x), int(c.y), int(c.z), 255);
            }
            // the coast highway's course, a point every 50 m
            glm::vec3 p0; glm::vec2 d0;
            if (highway::point_along(0.0f, p0, d0)) {
                for (float m = 0.0f; m < 40000.0f; m += 50.0f) {
                    glm::vec3 p; glm::vec2 d;
                    if (!highway::point_along(m, p, d)) break;
                    if (m > 500.0f && glm::distance(glm::vec2(p.x, p.z), glm::vec2(p0.x, p0.z)) < 60.0f) { G.map_road.push_back(glm::vec2(p0.x, p0.z)); break; }
                    G.map_road.push_back(glm::vec2(p.x, p.z));
                }
            }
        }
        if (G.map_made && n_spots > 0) {
            const float side = std::min(H * 0.60f, W * 0.40f);
            const ImVec2 m0(W - 120.0f * s - side + slide, 190.0f * s), m1(m0.x + side, m0.y + side);
            const float a = A * k_page;
            const float cs = side / float(kMapN);
            for (int j = 0; j < kMapN; ++j) for (int i = 0; i < kMapN; ++i) {      // (a colour per corner: the cells blend)
                const auto col = [&](int ii, int jj) { return fade_col(G.map[size_t(jj) * size_t(kMapN + 1) + size_t(ii)], a); };
                dl->AddRectFilledMultiColor(ImVec2(m0.x + cs * float(i), m0.y + cs * float(j)), ImVec2(m0.x + cs * float(i + 1), m0.y + cs * float(j + 1)),
                                            col(i, j), col(i + 1, j), col(i + 1, j + 1), col(i, j + 1));
            }
            dl->AddRectFilled(m0, m1, IM_COL32(8, 10, 14, int(46.0f * a)));
            auto to_map = [&](glm::vec2 w) { return ImVec2(m0.x + (w.x - G.map_min.x) / G.map_size * side, m0.y + (w.y - G.map_min.y) / G.map_size * side); };
            auto inside = [&](glm::vec2 w) { return w.x > G.map_min.x && w.y > G.map_min.y && w.x < G.map_min.x + G.map_size && w.y < G.map_min.y + G.map_size; };
            for (size_t i = 1; i < G.map_road.size(); ++i)
                if (inside(G.map_road[i - 1]) && inside(G.map_road[i])) dl->AddLine(to_map(G.map_road[i - 1]), to_map(G.map_road[i]), IM_COL32(236, 232, 220, int(150.0f * a)), std::max(1.5f * s, 1.0f));
            // frame, corner marks, north
            dl->AddRect(m0, m1, IM_COL32(255, 255, 255, int(46.0f * a)));
            const float t = 22.0f * s, th = std::max(3.0f * s, 2.0f);
            const ImU32 am = fade_col(kAmber, a);
            dl->AddRectFilled(m0, ImVec2(m0.x + t, m0.y + th), am); dl->AddRectFilled(m0, ImVec2(m0.x + th, m0.y + t), am);
            dl->AddRectFilled(ImVec2(m1.x - t, m1.y - th), m1, am); dl->AddRectFilled(ImVec2(m1.x - th, m1.y - t), m1, am);
            dl->AddText(fs, 17.0f * s, ImVec2(m1.x - 26.0f * s, m0.y + 12.0f * s), IM_COL32(245, 247, 250, int(200.0f * a)), "N");
            dl->AddTriangleFilled(ImVec2(m1.x - 20.0f * s, m0.y + 34.0f * s), ImVec2(m1.x - 26.0f * s, m0.y + 46.0f * s), ImVec2(m1.x - 14.0f * s, m0.y + 46.0f * s), IM_COL32(245, 247, 250, int(200.0f * a)));
            {   // a scale: 1 km
                const float km = 1000.0f / G.map_size * side;
                const ImVec2 q(m0.x + 16.0f * s, m1.y - 18.0f * s);
                dl->AddRectFilled(q, ImVec2(q.x + km, q.y + std::max(2.0f * s, 1.5f)), IM_COL32(245, 247, 250, int(200.0f * a)));
                dl->AddText(fs, 15.0f * s, ImVec2(q.x, q.y - 20.0f * s), IM_COL32(245, 247, 250, int(200.0f * a)), "1 KM");
            }
            for (int i = 0; i < n_spots; ++i) {
                if (i == sel) continue;
                const ImVec2 q = to_map(G.spots[size_t(i)].xz);
                dl->AddCircleFilled(q, 5.0f * s, IM_COL32(10, 12, 16, int(200.0f * a)));
                dl->AddCircleFilled(q, 3.2f * s, IM_COL32(245, 247, 250, int(235.0f * a)));
            }
            if (at_home && inside(me)) {       // the player: an arrow the way he looks
                const ImVec2 q = to_map(me);
                const glm::vec2 f(std::sin(player_.yaw), -std::cos(player_.yaw)), r(-f.y, f.x);
                const float u = 9.0f * s;
                dl->AddTriangleFilled(ImVec2(q.x + f.x * u * 1.3f, q.y + f.y * u * 1.3f), ImVec2(q.x - f.x * u * 0.7f + r.x * u * 0.8f, q.y - f.y * u * 0.7f + r.y * u * 0.8f),
                                      ImVec2(q.x - f.x * u * 0.7f - r.x * u * 0.8f, q.y - f.y * u * 0.7f - r.y * u * 0.8f), IM_COL32(120, 210, 255, int(255.0f * a)));
            }
            if (sel >= 0 && sel < n_spots) {
                const travel::Resolved& S = G.spots[size_t(sel)];
                const ImVec2 q = to_map(S.xz);
                const float pulse = 0.5f + 0.5f * std::sin(now * 4.0f);
                dl->AddCircle(q, (12.0f + 5.0f * pulse) * s, fade_col(kAmber, a * (0.9f - 0.5f * pulse)), 32, std::max(2.0f * s, 1.5f));
                dl->AddCircleFilled(q, 7.0f * s, IM_COL32(10, 12, 16, int(230.0f * a)));
                dl->AddCircleFilled(q, 5.0f * s, am);
                // its name on the map, kept inside the frame
                std::string up = S.name;
                for (char& c : up) c = char(std::toupper(static_cast<unsigned char>(c)));
                const ImVec2 ts = size_of(fs, 19.0f * s, up.c_str());
                ImVec2 lp(q.x + 16.0f * s, q.y - ts.y - 6.0f * s);
                if (lp.x + ts.x + 10.0f * s > m1.x) lp.x = q.x - 16.0f * s - ts.x;
                if (lp.y < m0.y + 6.0f * s) lp.y = q.y + 10.0f * s;
                dl->AddRectFilled(ImVec2(lp.x - 7.0f * s, lp.y - 3.0f * s), ImVec2(lp.x + ts.x + 7.0f * s, lp.y + ts.y + 3.0f * s), IM_COL32(10, 12, 16, int(215.0f * a)));
                dl->AddText(fs, 19.0f * s, lp, IM_COL32(245, 247, 250, int(255.0f * a)), up.c_str());
                // under the map: what the place is
                const float uy = m1.y + 18.0f * s;
                dl->AddText(fb, 34.0f * s, ImVec2(m0.x, uy), fade_col(kWhite, a), up.c_str());
                if (!S.note.empty()) dl->AddText(fs, 21.0f * s, ImVec2(m0.x, uy + 42.0f * s), fade_col(kDim, a), S.note.c_str());
            }
        }
    }

    // ---- Settings: the settings window in this menu's colours ----
    if (page == menu::Page::Settings && open) {
        const float font_scale = glm::clamp(H / 1080.0f, 0.85f, 2.4f);
        const float wy = 190.0f * s;
        const float rect[4] = { x0 - 20.0f * s, wy, std::min(W - 2.0f * (x0 - 20.0f * s), 1040.0f * std::max(s, 0.8f)), H - wy - 96.0f * s };
        const ImVec4 amber(1.0f, 0.59f, 0.16f, 1.0f);
        struct C { ImGuiCol idx; ImVec4 v; };
        const C cols[] = {
            { ImGuiCol_Text, ImVec4(0.93f, 0.94f, 0.96f, 1.0f) }, { ImGuiCol_TextDisabled, ImVec4(0.62f, 0.65f, 0.70f, 1.0f) },
            { ImGuiCol_WindowBg, ImVec4(0.045f, 0.052f, 0.070f, 0.93f) }, { ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f) },
            { ImGuiCol_PopupBg, ImVec4(0.055f, 0.062f, 0.085f, 0.98f) }, { ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.12f) },
            { ImGuiCol_FrameBg, ImVec4(0.13f, 0.145f, 0.18f, 1.0f) }, { ImGuiCol_FrameBgHovered, ImVec4(0.20f, 0.22f, 0.27f, 1.0f) },
            { ImGuiCol_FrameBgActive, ImVec4(0.32f, 0.25f, 0.14f, 1.0f) },
            { ImGuiCol_ScrollbarBg, ImVec4(0.0f, 0.0f, 0.0f, 0.18f) }, { ImGuiCol_ScrollbarGrab, ImVec4(0.30f, 0.32f, 0.38f, 1.0f) },
            { ImGuiCol_ScrollbarGrabHovered, ImVec4(0.45f, 0.47f, 0.53f, 1.0f) }, { ImGuiCol_ScrollbarGrabActive, amber },
            { ImGuiCol_CheckMark, amber }, { ImGuiCol_SliderGrab, ImVec4(0.92f, 0.55f, 0.15f, 1.0f) }, { ImGuiCol_SliderGrabActive, ImVec4(1.0f, 0.72f, 0.34f, 1.0f) },
            { ImGuiCol_Button, ImVec4(0.17f, 0.19f, 0.235f, 1.0f) }, { ImGuiCol_ButtonHovered, ImVec4(0.62f, 0.38f, 0.12f, 1.0f) }, { ImGuiCol_ButtonActive, ImVec4(0.90f, 0.53f, 0.14f, 1.0f) },
            { ImGuiCol_Header, ImVec4(0.21f, 0.19f, 0.15f, 1.0f) }, { ImGuiCol_HeaderHovered, ImVec4(0.50f, 0.32f, 0.12f, 1.0f) }, { ImGuiCol_HeaderActive, ImVec4(0.80f, 0.48f, 0.13f, 1.0f) },
            { ImGuiCol_Separator, ImVec4(1.0f, 1.0f, 1.0f, 0.14f) }, { ImGuiCol_SeparatorHovered, amber }, { ImGuiCol_SeparatorActive, amber },
            { ImGuiCol_Tab, ImVec4(0.11f, 0.12f, 0.15f, 1.0f) }, { ImGuiCol_TabHovered, ImVec4(0.62f, 0.38f, 0.12f, 1.0f) }, { ImGuiCol_TabActive, ImVec4(0.80f, 0.47f, 0.13f, 1.0f) },
            { ImGuiCol_TabUnfocused, ImVec4(0.11f, 0.12f, 0.15f, 1.0f) }, { ImGuiCol_TabUnfocusedActive, ImVec4(0.80f, 0.47f, 0.13f, 1.0f) },
            { ImGuiCol_TableHeaderBg, ImVec4(0.12f, 0.13f, 0.165f, 1.0f) }, { ImGuiCol_TableRowBgAlt, ImVec4(1.0f, 1.0f, 1.0f, 0.03f) },
            { ImGuiCol_TableBorderLight, ImVec4(1.0f, 1.0f, 1.0f, 0.07f) }, { ImGuiCol_TableBorderStrong, ImVec4(1.0f, 1.0f, 1.0f, 0.12f) },
            { ImGuiCol_PlotLines, amber }, { ImGuiCol_PlotHistogram, amber }, { ImGuiCol_NavHighlight, amber }, { ImGuiCol_DragDropTarget, amber },
            { ImGuiCol_ResizeGrip, ImVec4(0.0f, 0.0f, 0.0f, 0.0f) },
        };
        for (const C& c : cols) ImGui::PushStyleColor(c.idx, c.v);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 2.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 2.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_TabRounding, 2.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f * font_scale, 16.0f * font_scale));
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, A * k_page);
        const bool back = settings_window_ui(rect, font_scale);
        ImGui::PopStyleVar(7);
        ImGui::PopStyleColor(int(sizeof(cols) / sizeof(cols[0])));
        // an amber edge over the window, as the HUD's panels have
        dl->AddRectFilled(ImVec2(rect[0], rect[1] - 5.0f * s), ImVec2(rect[0] + rect[2], rect[1]), fade_col(kAmber, A * k_page));
        if (back) { G.st.page = menu::Page::Main; G.st.sel = G.st.main_sel; G.page_t = 0.0f; }
    }

    // ---- what the keys do, along the bottom ----
    {
        float hx = x0; const float hy = H - 62.0f * s, px = 19.0f * s;
        auto key_cap = [&](const char* t, ImU32 fill, ImU32 ink, bool round) {
            const ImVec2 ts = size_of(fs, px, t);
            const float w = round ? 30.0f * s : ts.x + 18.0f * s, h = 30.0f * s;
            if (round) dl->AddCircleFilled(ImVec2(hx + 0.5f * w, hy + 0.5f * h), 0.5f * h, fade_col(fill, A), 24);
            else { dl->AddRectFilled(ImVec2(hx, hy), ImVec2(hx + w, hy + h), fade_col(fill, A), 4.0f * s); dl->AddRect(ImVec2(hx, hy), ImVec2(hx + w, hy + h), IM_COL32(255, 255, 255, int(70.0f * A)), 4.0f * s); }
            dl->AddText(fs, px, ImVec2(hx + 0.5f * (w - ts.x), hy + 0.5f * (h - ts.y)), fade_col(ink, A), t);
            hx += w + 10.0f * s;
        };
        auto hint = [&](const char* t) { hx += label(ImVec2(hx, hy + 6.0f * s), 16.0f * s, kDim, t, 0.95f) + 34.0f * s; };
        const ImU32 cap = IM_COL32(40, 44, 52, 235);
        const bool settings = page == menu::Page::Settings;
        if (pad) {
            if (!settings) { key_cap("A", IM_COL32(112, 190, 84, 255), kInk, true); hint(page == menu::Page::Location ? "GO THERE" : "CHOOSE"); }
            else { key_cap("A", IM_COL32(112, 190, 84, 255), kInk, true); hint("CHANGE"); }
            key_cap("B", IM_COL32(222, 82, 70, 255), kInk, true); hint(page == menu::Page::Main ? "RESUME" : "BACK");
            if (!settings) { key_cap("D-PAD", cap, kWhite, false); hint("MOVE"); }
        } else {
            if (!settings) { key_cap("ENTER", cap, kWhite, false); hint(page == menu::Page::Location ? "GO THERE" : "CHOOSE"); }
            key_cap("ESC", cap, kWhite, false); hint(page == menu::Page::Main ? "RESUME" : "BACK");
            if (!settings) { key_cap("W", cap, kWhite, false); key_cap("S", cap, kWhite, false); hint("MOVE"); key_cap("MOUSE", cap, kWhite, false); hint("POINT AND CLICK"); }
        }
    }
}

}  // namespace vibe
