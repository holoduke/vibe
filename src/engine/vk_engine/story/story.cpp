// STORY SCENES: THE CUTSCENE PLAYER (2026-12-10; the rules and the file's grammar: game/story_seq.h; the lizard:
// game/story_lizard.h; docs/ARCHITECTURE.md "Story and cutscenes"). A scene is assets/story/<name>.seq. While it plays:
//   - the player's keys are off (story_input); Esc / pad Start / pad B skip it;
//   - the camera is the scene's (story_view, from world_render.cpp compute_frame_view) and the player is carried with it
//     in free flight, unseen, so the world streams, the listener hears and the LODs choose from where the camera is;
//   - the HUD is the cutscene's (HudMode::Cutscene: nothing of the game) - letterbox, fades, title cards (story_hud);
//   - the light, the weather and the camera's look (motion blur, flares, grain, depth of field) are the scene's
//     (story_env after apply_environment; story_dof for post_fx.cpp); everything the player had is given back after;
//   - the settings are not saved (maybe_autosave_settings waits);
//   - actors: a bus on rails is handed to bus_place as one more bus view (the shuttle bus's model, wheels, engine
//     sound with its Doppler: rocket.cpp) and the traffic stops behind it (story_obstacles); the lizard and its
//     stone are props drawn here (story_parts);
//   - seated people (2026-12-11, the bus interior): `player` is the player's own body on a seat (Ritler: his model and
//     outfit, posed by player_body.cpp with the seat's clips, drawn as tps.cpp draws his own body - story_draw_body),
//     `passenger` one of the NPC world's people seated (a view after its own: story_people_views). A seat `@bus r u f`
//     rides with the bus's frame as drawn (rocket.cpp bus_body_frame: tilted on its wheels), and so does a camera key on
//     `@bus`: inside, nothing moves against the bus.
// Hooks: VIBE_STORY=<scene>[:<frame>] plays a scene from that frame (default 60); VIBE_STORY_AT=<seconds> starts it
// that far in; VIBE_LOG_STORY=1 logs the camera and the actors once a second.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/story.h"
#include "engine/vk_engine/story/story_atlas.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/lights.h"
#include "engine/vk_engine/state/player_seat.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/ui/hud_style.h"
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/gpu_particles.h"
#include "engine/ground_cover.h"
#include "engine/highway.h"
#include "engine/log.h"
#include "engine/terrain.h"
#include "game/film_shot.h"
#include "game/mesh_pack.h"
#include "npc/npc.h"

#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace vibe {

void dress_group(game::LevelMesh& m, const std::string& name);       // rocket.cpp: a model part's material

namespace st = game::story;
namespace film = game::film;

namespace {
constexpr float kPreroll = 4.0f;         // black at the start while the place streams in, its grass included (the clock held at 0)
std::string read_text(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::stringstream ss; ss << f.rdbuf();
    return ss.str();
}
int kind_of(const std::string& k) { return k == "bus" ? 1 : k == "lizard" ? 2 : k == "stone" ? 3 : k == "player" ? 4 : k == "passenger" ? 5 : 0; }
constexpr float kSeatOverFloor = 0.44f;  // (tools/bus/make_bus.py seat(): the cushion's top FL + 0.44 - the player's feet on the floor under it)
// THE FILL (2026-12-11, `look fill <k>`): a film set's bounce card for the stone and the lizard, which the low sun lights
// from behind - a soft, wide light sprite from the camera's side and a little above (shadowed since 2026-12-11), a few metres of reach,
// so it lifts what the lens looks at and nothing of the land; it is never seen itself. Read by lights.cpp
// light_list_gather (story_lights_add), set every frame by story_tick.
struct StoryFill { bool on = false; glm::vec3 pos{0.0f}, aim{0.0f}; float k = 0.0f; };
StoryFill g_fill;
// THE KEY (2026-12-11, liz2, `look key <k>`): a reflector that throws the low sun onto the stone - from the sun's own
// side, 11 degrees up, warm, small (a shadow with an edge), shadowed. The sun itself at 2 - 4 degrees through the
// morning's haze puts next to nothing on the stone's level top (its share goes with the sine of its height), so neither
// a lit side nor the lizard's shadow showed, from whichever side the lens looked; a film crew sets a reflector there.
// Same gate as the fill (the camera within 6 m of the stone); set every frame by story_tick.
StoryFill g_key;
// THE BACK LIGHT (2026-12-11, liz3, a shot's own: `shot <t> back <k> <azimuth> <elevation>`): a second low light for one
// shot, from the side of or behind the subject - it lays the lizard's LONG shadow over the stone where that shot's lens
// sees it, and rims its back. The key comes from the sun's side: from the first camera its shadow falls away behind the
// animal. A narrow beam from 1.7 m, without a highlight (kVlMatte); off while a bus passes the stone.
StoryFill g_back;
// How much of the sun's disc a story scene keeps through the haze (`look sun_disc <k>`, 0 = as the game draws it):
// compose.frag gives back that share of the disc's light the froxel haze took (lens_fx.cpp moon_misc.z). Set by story_tick.
float g_sun_disc = 0.0f;
}  // namespace
float story_sun_disc_k() { return g_sun_disc; }

void story_lights_add_() {
    if (!g_fill.on || g_fill.k < 0.01f) return;      // (the key is set with the fill: no fill, no key)
    LightIn L;
    // (2026-12-11, intro3: SHADOWED - "the lizard casts no shadow": a card's light is cast too. The sun at 2 - 3 degrees
    //  lights the stone's top at a grazing angle and its near side not at all, so the lizard's own sun shadow falls where
    //  the lens cannot see it; this soft one, from the camera's side, lays it on the stone behind and under the lizard)
    L.pos = g_fill.pos; L.reach = 3.0f; L.falloff = 2.0f; L.size = 0.45f; L.flags = kVlShadow | kVlFine;
    L.col = glm::vec3(1.0f, 0.90f, 0.76f) * g_fill.k;          // (warm: the sunlit land and road bounce it)
    L.dir = glm::normalize(g_fill.aim - g_fill.pos); L.cos_outer = std::cos(glm::radians(50.0f)); L.cos_inner = std::cos(glm::radians(25.0f));
    light_list_add(L);
    if (g_key.on && g_key.k >= 0.01f) {
        LightIn K;
        K.pos = g_key.pos; K.reach = 6.0f; K.falloff = 2.0f; K.size = 0.05f; K.flags = kVlShadow | kVlFine;
        K.col = glm::vec3(1.0f, 0.70f, 0.40f) * (5.5f * g_key.k);        // (the sun's colour that low)
        K.dir = glm::normalize(g_key.aim - g_key.pos); K.cos_outer = std::cos(glm::radians(50.0f)); K.cos_inner = std::cos(glm::radians(30.0f));
        light_list_add(K);
    }
    if (g_back.on && g_back.k >= 0.01f) {
        // (liz5: built as the key is - 1.7 m off, the same reach and size; the 3.5 m beam lit the stone and laid no shadow of
        //  the lizard to see - but a narrow beam: the stone's top and no more, a wide one lights the ground under itself
        //  brighter than the stone. kVlMatte: no highlight - toward the lens it was a white sheet over the stone's top)
        LightIn K;
        K.pos = g_back.pos; K.reach = 6.0f; K.falloff = 2.0f; K.size = 0.03f; K.flags = kVlShadow | kVlFine | kVlMatte;
        K.col = glm::vec3(1.0f, 0.72f, 0.42f) * (6.5f * g_back.k);
        K.dir = glm::normalize(g_back.aim - g_back.pos); K.cos_outer = std::cos(glm::radians(10.0f)); K.cos_inner = std::cos(glm::radians(6.0f));
        light_list_add(K);
    }
}

bool VulkanEngine::story_active() const { return story_ && story_->active; }

// The ground as drawn from close by (the raymarch's full relief): what the lizard and its stone sit on.
float VulkanEngine::story_ground(float x, float z) const {
    const float wl = rt_.water_level;
    const int oct = std::clamp(rt_.terrain_raymarch_octaves, 4, 24);
    const float h = world_ground_height(x, z, wl, oct);
    return h + std::max(0.0f, raymarch_ground_relief(x, z, h, wl));
}

bool VulkanEngine::story_start(const std::string& name) {
    if (story_active()) return false;
    if (jeep_driving() || jeep_ride_ >= 0 || pilot_flying() || talk_active()) { log::warnf("[story] '%s' not started: the player is busy (a car, an aircraft, a talk)", name.c_str()); return false; }
    const std::string path = "assets/story/" + name + ".seq";
    const std::string text = read_text(path);
    if (text.empty()) { log::warnf("[story] %s: not there", path.c_str()); return false; }
    st::Seq seq = st::parse(text);
    for (const auto& e : seq.errors) log::warnf("[story] %s %s", path.c_str(), e.c_str());
    if (seq.shots.empty() || seq.length <= 0.0f) { log::warnf("[story] %s: no shots - not played", path.c_str()); return false; }
    if (!story_) story_ = new StoryState();
    StoryState& S = *story_;
    // (the props' models stay loaded; everything else is this scene's)
    S.seq = std::move(seq); S.name = name;
    S.active = true; S.t = 0.0f; S.preroll = kPreroll; S.ending = false; S.end_k = 0.0f;
    S.next_cue = 0; S.last_shot = -1; S.have_view = false; S.prev_skip = true;
    S.srcs.clear();
    // ---- what the player has now, to give back
    if (env_->applied) env_swap_base();
    S.saved_rt = rt_;
    if (env_->applied) env_swap_base();
    for (int i = 0; i < 4; ++i) S.saved_season_w[i] = season_w_[i];
    S.saved_pos = player_.position; S.saved_yaw = player_.yaw; S.saved_pitch = player_.pitch;
    S.saved_fly = fly_mode_; S.saved_holster = holstered_;
    fly_mode_ = true; holstered_ = true; player_.velocity = glm::vec3(0.0f);
    // ---- the scene's light and weather: a still clock at its hour, no weather of the game's, its season
    const st::Env& E = S.seq.env;
    if (E.hour >= 0.0f) { rt_.day_night_enabled = true; rt_.day_length_minutes = 0.0f; rt_.time_of_day = E.hour; }
    rt_.weather_enabled = false;
    if (E.dry) {
        // (summer's land without its rain: no snow, no frost, whatever month the game is in. Autumn until 2026-12-11 - its
        //  orange bushes were a bright blob beside the drone's road. Set once: weights held against the clock's season every
        //  frame jittered by a step a frame, and the drone's road went missing from the ground drawn from the air: set once, it is there)
        rt_.season = 1;
        for (int i = 0; i < 4; ++i) season_w_[i] = i == 1 ? 1.0f : 0.0f;
    }
    // ---- the camera profile (look <key> <value>)
    for (const auto& L : S.seq.look) {
        if (L.key == "motion_blur") { rt_.motion_blur = std::clamp(L.v, 0.0f, 2.0f); rt_.motion_blur_camera = true; }
        else if (L.key == "flare") { rt_.lens_flare_enabled = L.v > 0.0f; rt_.lens_flare_strength = L.v; }
        else if (L.key == "sun_glare") rt_.sun_glare_strength = L.v;
        else if (L.key == "glare") rt_.glare_strength = L.v;
        else if (L.key == "grain") rt_.film_grain = L.v;
        else if (L.key == "vignette") rt_.vignette_strength = L.v;
        else if (L.key == "shafts") rt_.sun_shaft_intensity = L.v;
        else if (L.key == "bloom") rt_.bloom_strength = L.v;
        else if (L.key == "exposure") rt_.exposure_comp_ev = L.v;
        else if (L.key == "mist") rt_.lake_mist = std::clamp(L.v, 0.0f, 3.0f);                // (the mist lying on the water and the low land: atmosphere.cpp)
        else if (L.key == "fog_falloff") rt_.fog_height_falloff = std::max(L.v, 0.001f);       // (the height fog thins out by this per metre: lower = a deeper layer)
    }
    // ---- the actors
    S.live.assign(S.seq.actors.size(), StoryState::Live{});
    S.props.clear(); S.has_stone = false;
    for (size_t i = 0; i < S.seq.actors.size(); ++i) {
        const st::Actor& A = S.seq.actors[i];
        StoryState::Live& L = S.live[i];
        L.kind = kind_of(A.kind);
        L.yaw = glm::radians(S.seq.heading + A.yaw);
        L.pos = story_place(A.at);
        L.look = A.look >= 0 ? A.look : int((uint8_t(npc::Dress::Civilian) << 4) | uint8_t(i % 8));      // (a passenger's clothes, face: npc::View::look)
        for (const st::Place& p : A.path) L.path.push_back(story_place(p));
        if (!A.road.empty()) {          // (on rails along a road of the network: its centre line, a lane's width to the right)
            const float dir = A.road_s1 >= A.road_s0 ? 1.0f : -1.0f;
            const int n = std::max(2, int(std::abs(A.road_s1 - A.road_s0) / 4.0f) + 1);
            for (int k = 0; k < n; ++k) {
                const float s = A.road_s0 + (A.road_s1 - A.road_s0) * float(k) / float(n - 1);
                glm::vec3 p; glm::vec2 d;
                if (!highway::road_point(A.road, s, p, d)) continue;
                d *= dir;
                L.path.push_back(p + glm::vec3(-d.y, 0.0f, d.x) * A.road_lane);
            }
            if (L.path.size() < 2) log::warnf("[story] actor %s: road '%s' %.0f .. %.0f not found", A.name.c_str(), A.road.c_str(), double(A.road_s0), double(A.road_s1));
        }
        if (L.kind == 2) {
            L.liz = st::Lizard{}; L.liz.pos = L.pos; L.liz.yaw = L.yaw;
            for (const st::Act& X : A.acts) {
                st::LizardAct a; a.t = X.t; a.what = X.what; a.a = X.a; a.b = X.b;
                if (X.has_at) { a.has_at = true; a.at = story_place(X.at); }
                if (X.has_yaw) { a.has_yaw = true; a.yaw = glm::radians(S.seq.heading + X.yaw); }
                L.acts.push_back(a);
            }
            std::stable_sort(L.acts.begin(), L.acts.end(), [](const st::LizardAct& x, const st::LizardAct& y) { return x.t < y.t; });
        }
    }
    story_props_setup();
    // VIBE_STORY_AT=<seconds>: the scene from that far in (its actors stepped there; music and sounds from there on)
    if (static const char* at = std::getenv("VIBE_STORY_AT"); at) {      // VIBE_STORY_AT=<seconds>: a story scene starts that far in (its actors stepped there)
        const float t0 = std::max(0.0f, float(std::atof(at)));
        while (S.next_cue < S.seq.cues.size() && S.seq.cues[S.next_cue].t < t0 - 0.05f) {
            // (a music cue before t0 still starts, from where it would be - only the last one)
            ++S.next_cue;
        }
        for (float u = 0.0f; u < t0; u += 1.0f / 60.0f) { S.t = u; story_actors(1.0f / 60.0f); }
        S.t = t0;
    }
    log::infof("[story] '%s' starts: %.1f s, %zu shots, %zu actors, %zu cues (Esc / pad B skips)", name.c_str(), double(S.seq.length),
               S.seq.shots.size(), S.seq.actors.size(), S.seq.cues.size());
    if (std::string_view o; story_player_outfit(o))
        log::infof("[story] the player wears '%.*s'%s", int(o.size()), o.data(), player_outfit_now() > 0 || o == "own" ? "" : " - not an outfit of his body here: his own");
    return true;
}

// A place of the file in the world now (the scene's frame or an actor's).
glm::vec3 VulkanEngine::story_place(const st::Place& p) const {
    const StoryState& S = *story_;
    if (p.actor >= 0 && size_t(p.actor) < S.live.size()) {
        const StoryState::Live& L = S.live[size_t(p.actor)];
        if (L.kind == 1) return glm::vec3(L.frame * glm::vec4(p.p.x, p.p.y, -p.p.z, 1.0f));      // (a bus: its frame as drawn, tilt and all)
        st::Frame f; f.o = L.kind == 2 ? L.liz.pos : L.pos; f.yaw = L.kind == 2 ? L.liz.yaw : L.yaw;
        return f.at(p.p);
    }
    return st::scene_point(S.seq, p.p, [this](float x, float z) { return story_ground(x, z); });
}

void VulkanEngine::story_stop(bool skipped) {
    if (!story_active()) return;
    StoryState& S = *story_;
    log::infof("[story] '%s' %s at %.1f s", S.name.c_str(), skipped ? "skipped" : "ends", double(S.t));
    S.active = false;
    g_fill.on = false; g_key.on = false; g_back.on = false; g_sun_disc = 0.0f;
    cover::home().remove("story_stone");
    S.body_av.drawn = false; S.body_have_prev = false;
    // the sounds
    if (audio_) { if (S.music) audio_->music_stop(S.music, skipped ? 0.6f : 2.5f); S.music = 0; }
    for (auto& q : S.srcs) {
        if (q.music_like) { if (audio_) audio_->music_stop(q.id, 0.3f); }
        else if (world_sound_) world_sound_->source_stop(q.id);
    }
    S.srcs.clear();
    // what the player had (the clock and weather driver recomputes its values from them next frame)
    rt_ = S.saved_rt;
    env_->applied = false;
    for (int i = 0; i < 4; ++i) season_w_[i] = S.saved_season_w[i];
    player_.position = S.saved_pos; prev_player_position_ = S.saved_pos;
    player_.yaw = S.saved_yaw; player_.pitch = S.saved_pitch; player_.velocity = glm::vec3(0.0f);
    fly_mode_ = S.saved_fly; holstered_ = S.saved_holster;
    prev_view_proj_valid_ = false;         // (a cut back to the game: no history across it)
    prev_menu_key_ = true;                 // (the Esc that skipped does not open the menu as well)
    for (auto& P : S.props) P.drawn = false;
}

void VulkanEngine::story_input(InputFrame& in, float /*dt*/) {
    // VIBE_STORY=<scene>[:<frame>]: plays that scene at that frame (default 60) - a test, or a start straight into it
    if (static const char* hook = std::getenv("VIBE_STORY"); hook && state_ == State::Playing) {      // VIBE_STORY=<scene>[:<frame>]: plays assets/story/<scene>.seq at that frame (default 60)
        static bool done = false;
        std::string s = hook; int at = 60;
        if (const size_t c = s.find(':'); c != std::string::npos) { at = std::atoi(s.c_str() + c + 1); s.resize(c); }
        if (!done && int(frame_number_) >= at) { done = true; story_start(s); }
    }
    if (!story_active()) return;
    StoryState& S = *story_;
    const bool skip = in.menu_key || in.nav.back;
    if (skip && !S.prev_skip) { story_stop(true); in = InputFrame{}; return; }
    S.prev_skip = skip;
    InputFrame keep{};
    keep.using_pad = in.using_pad; keep.pad_connected = in.pad_connected; keep.screenshot = in.screenshot;
    in = keep;
}

// The actors one step on (the scene's clock is already at S.t).
void VulkanEngine::story_actors(float dt) {
    StoryState& S = *story_;
    for (size_t i = 0; i < S.live.size(); ++i) {
        StoryState::Live& L = S.live[i];
        const st::Actor& A = S.seq.actors[i];
        if (L.kind == 1 && L.path.size() >= 2) {          // a bus on rails
            const float dist = (S.t - A.start) * A.speed;
            const st::RailPose r = st::rail_at(L.path, dist);
            float total = 0.0f;
            for (size_t k = 0; k + 1 < L.path.size(); ++k) total += glm::length(glm::vec2(L.path[k + 1].x - L.path[k].x, L.path[k + 1].z - L.path[k].z));
            L.pos = r.p; L.pos.y = car_ground(r.p.x, r.p.z); L.yaw = r.yaw;
            L.speed = (dist > 0.0f && dist < total) ? A.speed : 0.0f;
            L.frame = bus_body_frame(L.pos, L.yaw, true);
            L.gone = dist > total + 0.5f;      // (past its rails' end it leaves the scene: a second bus on another stretch is a cut in the journey)
        } else if (L.kind == 2) {
            auto surface = [&](float x, float z) { return story_lizard_surface(x, z); };
            st::lizard_step(L.liz, L.acts, dt, surface);
        }
    }
    // the seated people, after what they ride in: the seat point in its frame, their heading the frame's and their own yaw
    for (size_t i = 0; i < S.live.size(); ++i) {
        StoryState::Live& L = S.live[i];
        if (L.kind != 4 && L.kind != 5) continue;
        const st::Actor& A = S.seq.actors[i];
        L.pos = story_place(A.at);
        const int on = A.at.actor;
        const bool rides = on >= 0 && size_t(on) < S.live.size();
        L.yaw = (rides ? S.live[size_t(on)].yaw : glm::radians(S.seq.heading)) + glm::radians(A.yaw);
        L.speed = rides ? S.live[size_t(on)].speed : 0.0f;
    }
}

// The close ground round the stone (story_props_setup, liz3): its height at (x, z), or g - the ground as drawn - outside it.
template <class StoryState> static float story_patch_h(const StoryState& S, float x, float z, float g) {      // (a template: the state is the engine's own type)
    if (S.ground_h.empty()) return g;
    const float gx = (x - S.ground_g0.x) / StoryState::kGroundCell, gz = (z - S.ground_g0.y) / StoryState::kGroundCell;
    const int ix = int(std::floor(gx)), iz = int(std::floor(gz));
    if (ix < 0 || iz < 0 || ix + 1 >= S.ground_n || iz + 1 >= S.ground_n) return g;
    const float fx = gx - float(ix), fz = gz - float(iz);
    auto at = [&](int a, int b) { return S.ground_h[size_t(b) * size_t(S.ground_n) + size_t(a)]; };
    return std::max(g, (at(ix, iz) * (1.0f - fx) + at(ix + 1, iz) * fx) * (1.0f - fz) + (at(ix, iz + 1) * (1.0f - fx) + at(ix + 1, iz + 1) * fx) * fz);
}

// What the lizard stands on: the ground as drawn, or the stone's top - its own triangles as a 1 cm height grid
// (story_props_setup), in the stone's frame. (Until 2026-12-11 an ellipsoid's guess of the top: on the real dome the
// lizard stood off it in places - "it floats a bit in the air".)
float VulkanEngine::story_lizard_surface(float x, float z) const {
    const StoryState& S = *story_;
    const float g = story_patch_h(S, x, z, story_ground(x, z));
    if (!S.has_stone || S.stone_h.empty()) return g;
    const glm::vec3 d(x - S.stone_c.x, 0.0f, z - S.stone_c.z);
    const glm::vec3 f(std::sin(S.stone_yaw), 0.0f, -std::cos(S.stone_yaw)), r(std::cos(S.stone_yaw), 0.0f, std::sin(S.stone_yaw));
    const float lx = glm::dot(d, r), lz = -glm::dot(d, f);           // (the model's x right, z back)
    const float gx = (lx - S.stone_g0.x) / StoryState::kStoneCell - 0.5f, gz = (lz - S.stone_g0.y) / StoryState::kStoneCell - 0.5f;
    const int ix = int(std::floor(gx)), iz = int(std::floor(gz));
    if (ix < 0 || iz < 0 || ix + 1 >= S.stone_nx || iz + 1 >= S.stone_nz) return g;
    const float fx = gx - float(ix), fz = gz - float(iz);
    auto at = [&](int a, int b) { return S.stone_h[size_t(b) * size_t(S.stone_nx) + size_t(a)]; };
    const float h00 = at(ix, iz), h10 = at(ix + 1, iz), h01 = at(ix, iz + 1), h11 = at(ix + 1, iz + 1);
    if (h00 < -1.0f || h10 < -1.0f || h01 < -1.0f || h11 < -1.0f) {          // (the stone's edge: the highest of what is there)
        const float m = std::max(std::max(h00, h10), std::max(h01, h11));
        return m < -1.0f ? g : std::max(g, S.stone_c.y + m);
    }
    const float h = (h00 * (1.0f - fx) + h10 * fx) * (1.0f - fz) + (h01 * (1.0f - fx) + h11 * fx) * fz;
    return std::max(g, S.stone_c.y + h);
}

void VulkanEngine::story_tick(float dt) {
    if (!story_active()) return;
    StoryState& S = *story_;
    float sdt = 0.0f;
    if (S.preroll > 0.0f) {
        S.preroll -= dt;
        if (S.preroll <= 0.0f) log::infof("[story] the clock starts: frame %llu, audio frame %llu", static_cast<unsigned long long>(frame_number_), static_cast<unsigned long long>(AudioEngine::played_frames()));
    }
    else { sdt = dt; S.t += dt; }
    // VIBE_STORY_SHOTS="<s>,<s>,...": pictures <screenshot>_s0.png .. at those seconds of the scene's clock; the last is
    // the --screenshot one and ends the run (before / after stills of a sequence's shots in one run)
    if (static const char* ss = std::getenv("VIBE_STORY_SHOTS"); ss && !opts_.screenshot_path.empty() && S.preroll <= 0.0f) {      // VIBE_STORY_SHOTS="<s>,<s>,...": story pictures <shot>_s0.png .. at those scene seconds; the last ends the run
        static std::vector<float> at; static size_t next = 0;
        if (at.empty()) for (const char* q = ss; q && *q; q = std::strchr(q, ','), q = q ? q + 1 : q) at.push_back(float(std::atof(q)));
        if (next < at.size() && S.t >= at[next]) {
            if (next + 1 == at.size()) {
                opts_.screenshot_after_frames = int(frame_number_) + 1;
                if (opts_.max_frames >= 0) opts_.max_frames = opts_.screenshot_after_frames + 20;
            } else {
                std::string p = opts_.screenshot_path;
                const size_t dot = p.rfind('.');
                pending_screenshot_path_ = p.substr(0, dot) + "_s" + std::to_string(next) + (dot == std::string::npos ? std::string(".png") : p.substr(dot));
                pending_shot_ui_ = true;          // (with the letterbox and the cards, as the last one)
            }
            ++next;
        }
    }
    S.body_av.drawn = false;           // (player_body.cpp poses the seated player after this: story_body_after_pose)
    story_actors(sdt);
    // ---- cues
    while (S.next_cue < S.seq.cues.size() && S.seq.cues[S.next_cue].t <= S.t) {
        const st::Cue& Q = S.seq.cues[S.next_cue++];
        if (!audio_) continue;
        if (Q.kind == 0) {
            if (S.music) audio_->music_stop(S.music, 1.0f);
            S.music = audio_->music_start(Q.file, Q.vol, Q.fade);
            log::infof("[story] %.2f s: music %s%s", double(S.t), Q.file.c_str(), S.music ? "" : " (could not be played)");
        } else if (Q.kind == 1) {
            if (S.music) audio_->music_stop(S.music, Q.fade);
            S.music = 0;
        } else {
            StoryState::Src q; q.follow = Q.follow; q.until = Q.until; q.vol = Q.vol;
            q.at = Q.positional && Q.follow < 0 ? story_place(Q.at) : glm::vec3(0.0f);
            // (a placed sound is one of the game's clips, by its file's name; anything else plays as it is, unplaced)
            ClipID clip = ClipID::Count;
            const std::string stem = std::filesystem::path(Q.file).stem().string();
            for (int c = 0; c < int(ClipID::Count); ++c) if (audio_->clip_name(ClipID(c)) == stem) { clip = ClipID(c); break; }
            if (Q.positional && clip != ClipID::Count && world_sound_) {
                // (`ref <m>`: heard from further off - the distance within which it is at full loudness; the scene's bus is
                //  heard coming before it is seen)
                sound_space::Shape shape; if (Q.ref > 0.0f) shape.ref_m = Q.ref;
                q.id = world_sound_->source_start(clip, shape, Q.loop);
            } else {
                q.id = audio_->music_start(Q.file, Q.vol, 0.05f); q.music_like = true;
            }
            if (q.id) S.srcs.push_back(q);
            log::infof("[story] %.2f s: sound %s%s", double(S.t), Q.file.c_str(), q.id ? "" : " (could not be played)");
        }
    }
    // ---- a typed card's keys (st::typed_times): one click a letter, the space bar's own for a space - four keys taken by
    //      the letter's place so a word never repeats the same one twice running (assets/story/keys/, tools/story/make_keys.pl).
    //      Unplaced and quiet under the score; each is let go after 0.3 s (music_stop frees it). A scene started part way
    //      (VIBE_STORY_AT) hears no burst of the letters already typed.
    if (S.typed_heard.size() != S.seq.cards.size()) {
        S.typed_heard.resize(S.seq.cards.size());
        for (size_t c = 0; c < S.seq.cards.size(); ++c) S.typed_heard[c] = st::typed_count(S.seq.cards[c], S.t);
    }
    for (size_t c = 0; c < S.seq.cards.size(); ++c) {
        const st::Card& C = S.seq.cards[c];
        if (C.cps <= 0.0f) continue;
        const size_t n = st::typed_count(C, S.t);
        for (size_t& k = S.typed_heard[c]; k < n; ++k) {
            if (!audio_) continue;
            static const char* const kKeys[4] = { "assets/story/keys/key_1.wav", "assets/story/keys/key_2.wav", "assets/story/keys/key_3.wav", "assets/story/keys/key_4.wav" };
            const bool space = C.text[k] == ' ';
            const char* file = space ? "assets/story/keys/space.wav" : kKeys[(k * 7u + (k >> 2)) & 3u];
            StoryState::Src q; q.until = S.t + 0.3f; q.music_like = true;
            q.id = audio_->music_start(file, space ? 0.30f : 0.26f, 0.0f);
            if (q.id) S.srcs.push_back(q);
        }
    }
    for (size_t i = 0; i < S.srcs.size();) {
        StoryState::Src& q = S.srcs[i];
        if (q.until >= 0.0f && S.t >= q.until) {
            if (q.music_like) audio_->music_stop(q.id, 0.4f); else world_sound_->source_stop(q.id);
            S.srcs.erase(S.srcs.begin() + std::ptrdiff_t(i));
            continue;
        }
        if (!q.music_like && world_sound_) {
            glm::vec3 p = q.at, v(0.0f);
            if (q.follow >= 0 && size_t(q.follow) < S.live.size()) {
                const StoryState::Live& L = S.live[size_t(q.follow)];
                p = L.pos + glm::vec3(0.0f, 0.6f, 0.0f);
                v = glm::vec3(std::sin(L.yaw), 0.0f, -std::cos(L.yaw)) * L.speed;
            }
            world_sound_->source_update(q.id, p, v, q.vol);
        }
        ++i;
    }
    // ---- the camera
    const float W = float(std::max(render_extent_.width, 1u)), H = float(std::max(render_extent_.height, 1u));
    auto resolve = [this](const st::Place& p) { return story_place(p); };
    S.cam = st::camera_at(S.seq, S.t, resolve, [&](int a) {
        if (a < 0 || size_t(a) >= S.live.size()) return 10.0f;
        const StoryState::Live& L = S.live[size_t(a)];
        // (the lizard: its EYE - 6 cm ahead of its origin; head-on at close range the trunk's distance left the face soft)
        const glm::vec3 p = L.kind == 2 ? L.liz.pos + glm::vec3(std::sin(L.liz.yaw), 0.0f, -std::cos(L.liz.yaw)) * (0.075f * st::liz::kS) + glm::vec3(0.0f, 0.018f, 0.0f)
                           : (L.kind == 4 || L.kind == 5) ? L.pos + glm::vec3(0.0f, 0.74f, 0.0f)      // (seated: the eyes over the seat)
                           : L.pos + glm::vec3(0.0f, 1.2f, 0.0f);
        return glm::length(p - S.cam.eye);
    });
    if (S.cam.valid) {
        if (S.cam.shot != S.last_shot) { prev_view_proj_valid_ = false; S.last_shot = S.cam.shot; }    // (a cut: no history across it)
        glm::vec3 eye = S.cam.eye, fwd = S.cam.target - S.cam.eye;
        fwd = glm::length(fwd) > 1e-4f ? glm::normalize(fwd) : glm::vec3(0.0f, 0.0f, -1.0f);
        float roll = 0.0f;
        if (S.cam.handheld > 0.0f) {
            const film::Drift d = film::drift(S.t, S.cam.handheld);
            fwd = film::forward_of(film::yaw_of(fwd) + d.yaw, film::pitch_of(fwd) + d.pitch);
            eye += d.shift; roll = d.roll;
        }
        S.eye = eye;
        S.view = glm::lookAt(eye, eye + fwd, glm::vec3(0.0f, 1.0f, 0.0f));
        if (roll != 0.0f) S.view = glm::rotate(glm::mat4(1.0f), roll, glm::vec3(0.0f, 0.0f, 1.0f)) * S.view;
        S.fov = st::fov_of_mm(S.cam.mm, W / H);
        S.have_view = true;
        // the player goes with the camera, unseen: the world streams, the ear hears, the LODs choose from here
        player_.position = eye - glm::vec3(0.0f, player_.eye_offset_y() - player_.step_smooth_offset, 0.0f);
        prev_player_position_ = player_.position;
        player_.velocity = glm::vec3(0.0f);
        player_.yaw = film::yaw_of(fwd); player_.pitch = film::pitch_of(fwd);
    }
    // ---- the bus's dust: sand off the verge whirled up in its wake (look dust <x>)
    if (gpup::on()) {
        const float dust_k = S.seq.look_v("dust", 1.0f);
        for (StoryState::Live& L : S.live) {
            if (L.kind != 1 || L.speed < 4.0f || glm::distance(L.pos, S.eye) > 120.0f || sdt <= 0.0f) continue;
            const glm::vec3 f(std::sin(L.yaw), 0.0f, -std::cos(L.yaw)), r(std::cos(L.yaw), 0.0f, std::sin(L.yaw));
            const float rate = 110.0f * dust_k * glm::smoothstep(4.0f, 20.0f, L.speed);
            if (const uint32_t n = gpup::take_rate(L.dust_acc, rate, sdt)) {
                for (int side = -1; side <= 1; side += 2) {
                    gpup::Burst b; b.kind = gpup::Dust; b.count = std::max(1u, n / 2);
                    b.pos = L.pos - f * 5.2f + r * (1.25f * float(side)) + glm::vec3(0.0f, 0.25f, 0.0f);
                    b.pos_jit = glm::vec3(0.6f, 0.2f, 1.4f);
                    b.vel = f * (L.speed * 0.30f) + r * (1.4f * float(side)) + glm::vec3(0.0f, 1.1f, 0.0f);
                    // (2026-12-11: a thin, pale cloud that thins out. 0.30 dense sandy puffs living 5.5 s piled up into
                    //  an orange blob in the drone's view - the low sun's forward glow on a near-opaque mass. Each puff
                    //  is lighter now and greyer, and lives shorter: the cloud is thick at the wheels only)
                    b.vel_jit = 1.6f; b.size = 0.55f; b.size_jit = 0.45f; b.life = 3.6f; b.life_jit = 0.4f;
                    b.color = glm::vec3(0.60f, 0.56f, 0.50f); b.opacity = 0.13f;
                    b.floor_y = story_ground(b.pos.x, b.pos.z) - 0.05f;
                    gpup::emit(b);
                }
            }
        }
    }
    story_props_place();
    g_sun_disc = std::clamp(S.seq.look_v("sun_disc", 0.0f), 0.0f, 1.0f);
    // the fill on the stone and the lizard while the camera is near them (look fill)
    g_fill.on = false; g_key.on = false; g_back.on = false;
    // (a shot may set the fill's and the key's strength for itself: `shot <t> fill <k> key <k>`)
    const st::Shot* sh = S.cam.shot >= 0 && size_t(S.cam.shot) < S.seq.shots.size() ? &S.seq.shots[size_t(S.cam.shot)] : nullptr;
    if (const float fk = sh && sh->fill >= 0.0f ? sh->fill : S.seq.look_v("fill", 0.0f); fk > 0.0f && S.has_stone && glm::distance(S.eye, S.stone_c) < 6.0f) {
        glm::vec3 to_cam = S.eye - S.stone_c; to_cam.y = 0.0f;
        to_cam = glm::length(to_cam) > 1e-3f ? glm::normalize(to_cam) : glm::vec3(0.0f, 0.0f, 1.0f);
        g_fill.on = true; g_fill.k = fk;
        g_fill.aim = S.stone_c + glm::vec3(0.0f, S.stone_top * 0.7f, 0.0f);
        g_fill.pos = g_fill.aim + to_cam * 1.1f + glm::vec3(0.0f, 0.55f, 0.0f);
        // (liz5: a shot may set the key's strength for itself - `shot <t> key <k>`: two low lights from two sides fill each
        //  other's shadows, so the shot that shows the lizard's shadow turns the key down and leaves one light to cast it)
        if (const float kk = sh && sh->key >= 0.0f ? sh->key : S.seq.look_v("key", 0.0f); kk > 0.0f) {      // (the key: from the sun's side, 11 degrees over the stone's top)
            glm::vec3 sun = env_->sun_dir; sun.y = 0.0f;
            sun = glm::length(sun) > 1e-3f ? glm::normalize(sun) : glm::vec3(1.0f, 0.0f, 0.0f);
            g_key.on = true; g_key.k = kk;
            g_key.aim = S.stone_c + glm::vec3(0.0f, S.stone_top * 0.9f, 0.0f);
            g_key.pos = g_key.aim + sun * 1.7f + glm::vec3(0.0f, 0.33f, 0.0f);
        }
        // (not while a bus is passing: the light stands where the bus drives - the bus takes the low light off the stone as it would)
        bool bus_by = false;
        for (const StoryState::Live& L : S.live) bus_by = bus_by || (L.kind == 1 && glm::distance(L.pos, S.stone_c) < 9.0f);
        if (S.cam.shot >= 0 && size_t(S.cam.shot) < S.seq.shots.size() && S.seq.shots[size_t(S.cam.shot)].back > 0.0f && !bus_by) {      // (this shot's back light)
            const st::Shot& H = S.seq.shots[size_t(S.cam.shot)];
            const float a = glm::radians(S.seq.heading + H.back_az), e = glm::radians(H.back_el);
            g_back.on = true; g_back.k = H.back;
            g_back.aim = S.stone_c + glm::vec3(0.0f, S.stone_top * 0.9f, 0.0f);
            g_back.pos = g_back.aim + glm::vec3(std::sin(a) * std::cos(e), std::sin(e), -std::cos(a) * std::cos(e)) * 1.7f;
        }
    }
    if (static const bool lg = std::getenv("VIBE_LOG_STORY") != nullptr; lg) {      // VIBE_LOG_STORY=1: a story scene logs its camera and actors once a second
        static float acc = 0.0f; acc += dt;
        if (acc >= 1.0f) {
            acc = 0.0f;
            log::infof("[story] t %.2f shot %d eye (%.2f, %.2f, %.2f) mm %.0f focus %.2f f/%.1f", double(S.t), S.cam.shot, double(S.eye.x), double(S.eye.y), double(S.eye.z),
                       double(S.cam.mm), double(S.cam.focus), double(S.cam.fstop));
            {      // (where the sun is in the picture: degrees right of and above the lens's axis)
                const glm::vec3 sd = glm::normalize(env_->sun_dir);
                const glm::vec3 vs = glm::vec3(S.view * glm::vec4(sd, 0.0f));
                log::infof("[story]   the sun %.1f deg right, %.1f deg up of the axis (elevation %.1f)", double(glm::degrees(std::atan2(vs.x, -vs.z))), double(glm::degrees(std::atan2(vs.y, -vs.z))), double(rt_.sun_pitch_deg));
            }
            for (size_t i = 0; i < S.live.size(); ++i) {
                const StoryState::Live& L = S.live[i];
                const glm::vec3 p = L.kind == 2 ? L.liz.pos : L.pos;
                log::infof("[story]   %s at (%.2f, %.2f, %.2f) speed %.1f", S.seq.actors[i].name.c_str(), double(p.x), double(p.y), double(p.z), double(L.kind == 2 ? L.liz.speed : L.speed));
            }
        }
    }
    if (S.t >= S.seq.end_t()) story_stop(false);
}

// After apply_environment: the scene's sun, clouds and haze over what the clock and weather made.
void VulkanEngine::story_env() {
    if (!story_active()) return;
    const StoryState& S = *story_;
    const st::Env& E = S.seq.env;
    if (E.sun_elev > -90.0f) {
        rt_.sun_pitch_deg = E.sun_elev;
        rt_.sun_yaw_deg = 180.0f - (S.seq.heading + E.sun_az);       // (rt_.sun_yaw_deg: 0 = +z; the scene's heading: 0 = -z)
        const float p = glm::radians(rt_.sun_pitch_deg), y = glm::radians(rt_.sun_yaw_deg);
        env_->sun_dir = glm::vec3(std::cos(p) * std::sin(y), std::sin(p), std::cos(p) * std::cos(y));
    }
    if (E.clouds >= 0.0f) rt_.cloud_coverage = E.clouds;
    if (E.haze >= 0.0f) env_->haze_k = E.haze;
    if (const float fog = S.seq.look_v("fog", -1.0f); fog >= 0.0f) rt_.fog_density *= fog;
    if (E.dry) { env_->snow = 0.0f; env_->snowfall = 0.0f; env_->rain = 0.0f; env_->wet = 0.0f; }
}

// Depth of field: the lens's own blur (a thin lens of the shot's focal length and f-number, sharp at its focus).
// Returns 1 when on; radius: the largest blur (half-size pixels), aperture: the coc's scale (post_fx.cpp g.dof).
float VulkanEngine::story_dof(float& focus, float& aperture, float& radius, float out_height) const {
    if (!story_active() || !story_->have_view || story_->cam.fstop <= 0.0f) return 0.0f;
    const StoryState& S = *story_;
    focus = S.cam.focus;
    // (the circle of a point at infinity, in half-size pixels as a radius; the gather's reach is capped - beyond it
    //  everything far is equally soft, which is how a long lens wide open looks anyway)
    const float inf_r = st::coc_inf_share(S.cam.mm, S.cam.fstop, focus) * out_height * 0.25f;
    const float cap = 16.0f * out_height / 1080.0f;      // (64 spiral taps: dof_gather.comp)
    radius = std::max(1.0f, std::min(inf_r, cap));
    aperture = std::max(1.0f, inf_r / radius);
    return 1.0f;
}
float VulkanEngine::story_blur_reach() const { return story_active() ? story_->seq.look_v("blur_reach", 1.0f) : 1.0f; }

bool VulkanEngine::story_view(glm::vec3& eye, glm::mat4& view, float& fov) const {
    if (!story_active() || !story_->have_view) return false;
    eye = story_->eye; view = story_->view; fov = story_->fov;
    return true;
}

// One more bus among the NPC world's (bus_place draws it with the shuttle's model, its wheels and its engine).
void VulkanEngine::story_bus_views(std::vector<npc::View>& views) const {
    if (!story_active()) return;
    for (const StoryState::Live& L : story_->live) {
        if (L.kind != 1 || L.gone) continue;
        npc::View v;
        v.id = 0xFFFE; v.kind = npc::Kind::Car; v.style = npc::kCarBus;
        v.pos = L.pos; v.yaw = L.yaw; v.speed = L.speed;
        views.push_back(v);
    }
}
// THE SEATED PASSENGERS (kind 5): people of the NPC world's kind, seated (npc::Pose::Sit: the seat's top at pos), as views
// after all of its own (from npc::kMaxViews on, as the ambulances' - medic_world.cpp): the people's renderer poses and
// dresses them as anyone seated (npc_world.cpp). Called after the NPC world's systems added theirs.
void VulkanEngine::story_people_views(std::vector<npc::View>& views) const {
    if (!story_active()) return;
    bool any = false;
    for (const StoryState::Live& L : story_->live) any = any || L.kind == 5;
    if (!any) return;
    npc::View none;
    none.kind = npc::Kind::Person; none.hidden = true; none.car = npc::kNoCar; none.pos = glm::vec3(0.0f, -20000.0f, 0.0f);
    while (views.size() < size_t(npc::kMaxViews)) { none.id = uint16_t(views.size()); views.push_back(none); }
    for (const StoryState::Live& L : story_->live) {
        if (L.kind != 5) continue;
        npc::View v;
        v.id = uint16_t(views.size());
        v.kind = npc::Kind::Person; v.pose = npc::Pose::Sit; v.style = 0;
        v.look = uint8_t(L.look); v.car = npc::kNoCar;
        v.pos = L.pos; v.aim = L.pos; v.yaw = L.yaw; v.speed = 0.0f;
        views.push_back(v);
    }
}

// THE PLAYER SEATED (kind 4): his own body on a chair's seat (state/player_seat.h), seated from the start - player_body.cpp
// poses it with the seat's clips (seat_body.cpp) where the scene puts it, not where the camera is.
bool VulkanEngine::story_player_seat(PlayerSeat& out) const {
    if (!story_active()) return false;
    for (const StoryState::Live& L : story_->live) {
        if (L.kind != 4) continue;
        out = PlayerSeat{};
        out.active = true; out.kind = 0; out.seat_pos = L.pos; out.seat_yaw = L.yaw; out.phase = 1.0f;
        return true;
    }
    return false;
}
// ... in the outfit the scene gives him (`outfit uniform`: player_outfit_now picks it up while the scene plays)
bool VulkanEngine::story_player_outfit(std::string_view& name) const {
    if (!story_active()) return false;
    for (size_t i = 0; i < story_->live.size(); ++i)
        if (story_->live[i].kind == 4 && !story_->seq.actors[i].outfit.empty()) { name = story_->seq.actors[i].outfit; return true; }
    return false;
}
// ... and his head held turned (`gaze`, `act t gaze ..`: st::gaze_at) - player_body.cpp hands it to the animator's held look
bool VulkanEngine::story_player_look(float& yaw, float& pitch, float& w) const {
    if (!story_active()) return false;
    for (size_t i = 0; i < story_->live.size(); ++i) {
        if (story_->live[i].kind != 4) continue;
        const st::Gaze g = st::gaze_at(story_->seq.actors[i], story_->t);
        yaw = g.yaw; pitch = g.pitch; w = g.w;
        return g.w > 0.0f;
    }
    return false;
}
// ... posed (player_body.cpp): his body as a body seen from outside, with its head (tps.cpp tps_after_pose's way)
void VulkanEngine::story_body_after_pose(float yaw) {
    if (!story_active()) return;
    StoryState& S = *story_;
    MpAvatar& a = S.body_av;
    a.own = true; a.id = 0;
    a.palette = body_palette_; a.palette_prev = body_palette_prev_;
    a.prev_model = S.body_have_prev ? S.body_prev : body_model_;
    a.model = body_model_;
    S.body_prev = body_model_; S.body_have_prev = true;
    const glm::vec3 f(std::sin(yaw), 0.0f, -std::cos(yaw)), r(std::cos(yaw), 0.0f, std::sin(yaw));
    a.eye = glm::vec3(body_model_[3]) + glm::vec3(0.0f, 1.25f, 0.0f);
    a.view_inv = glm::mat4(glm::vec4(r, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-f, 0.0f), glm::vec4(a.eye, 1.0f));
    a.weapon_offset = body_weapon_offset_; a.fire_offset = body_fire_offset_;
    a.mesh_lod = 0; a.person = 0; a.build = uint8_t(player_build_); a.outfit = uint8_t(player_outfit_now());
    a.corpse = false; a.seated = true; a.unarmed = true; a.face_pack = 0.0f;
    a.drawn = body_palette_ >= 0; a.present = true;
}
bool VulkanEngine::story_draw_body(VkCommandBuffer cmd, const glm::mat4& vp) {
    if (!story_active() || !story_->body_av.drawn) return false;
    PlayerSeat ps;
    if (!story_player_seat(ps)) return false;
    mp_->draw = &story_->body_av;
    draw_viewmodel(cmd, vp, story_->body_av.view_inv);
    mp_->draw = nullptr;
    return true;
}

// The traffic stops behind (and keeps clear of) a bus on rails: it is not one of the NPC world's.
void VulkanEngine::story_obstacles(std::vector<npc::Obstacle>& obs) const {
    if (!story_active()) return;
    for (const StoryState::Live& L : story_->live) {
        if (L.kind != 1 || L.gone) continue;
        npc::Obstacle o;
        o.id = 60000u; o.pos = L.pos; o.yaw = L.yaw; o.vel = glm::vec3(std::sin(L.yaw), 0.0f, -std::cos(L.yaw)) * L.speed;
        o.half_w = 1.3f; o.half_l = 6.2f;
        obs.push_back(o);
    }
}

// ---- the HUD: the letterbox, fades, title cards -------------------------------------------------------------------
void VulkanEngine::story_hud() {
    if (!story_active()) return;
    const StoryState& S = *story_;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float W = disp.x, H = disp.y, s = hud::scale(H);
    const float bar = st::bar_share(st::letterbox_aspect(S.seq, S.t, W / H), W / H) * H;
    if (bar > 0.5f) {
        dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(W, bar), IM_COL32(0, 0, 0, 255));
        dl->AddRectFilled(ImVec2(0.0f, H - bar), ImVec2(W, H), IM_COL32(0, 0, 0, 255));
    }
    // title cards: small and calm, bottom left inside the picture, above the lower bar
    for (const st::Card& C : S.seq.cards) {
        const float a = st::card_alpha(C, S.t);
        if (a <= 0.003f) continue;
        ImFont* f = font_hud_ ? font_hud_ : ImGui::GetFont();
        const float px = 25.0f * s;
        const ImVec2 sz = f->CalcTextSizeA(px, 1e9f, 0.0f, C.text.c_str());
        const ImVec2 p(W * 0.055f, H - bar - sz.y - H * 0.045f);
        // (a typed card: the letters typed so far, then the cursor - a bar solid while keys come, blinking once they stop;
        //  the whole line's place is kept, so it does not move as it grows)
        const size_t n = st::typed_count(C, S.t);
        const char* end = C.text.c_str() + n;
        // (a soft shadow, no box)
        dl->AddText(f, px, ImVec2(p.x + 1.5f * s, p.y + 1.5f * s), IM_COL32(0, 0, 0, int(120.0f * a)), C.text.c_str(), end);
        dl->AddText(f, px, p, IM_COL32(236, 232, 224, int(235.0f * a)), C.text.c_str(), end);
        if (C.cps > 0.0f) {
            const std::vector<float> T = st::typed_times(C);
            const float last = n > 0 ? C.t0 + T[n - 1] : C.t0;
            const bool typing = n < T.size() && S.t - last < 0.45f;
            const bool on = typing || std::fmod(S.t - last, 1.06f) < 0.53f;
            if (on) {
                const float x = p.x + f->CalcTextSizeA(px, 1e9f, 0.0f, C.text.c_str(), end).x + 2.0f * s;
                dl->AddRectFilled(ImVec2(x + 1.5f * s, p.y + 0.12f * sz.y + 1.5f * s), ImVec2(x + 1.5f * s + 2.0f * s, p.y + 0.95f * sz.y + 1.5f * s), IM_COL32(0, 0, 0, int(120.0f * a)));
                dl->AddRectFilled(ImVec2(x, p.y + 0.12f * sz.y), ImVec2(x + 2.0f * s, p.y + 0.95f * sz.y), IM_COL32(236, 232, 224, int(235.0f * a)));
            }
        }
    }
    // fades (black at the start while the place streams in)
    glm::vec3 col(0.0f);
    float k = st::fade_level(S.seq, S.t, col);
    if (S.preroll > 0.0f) { k = 1.0f; col = glm::vec3(0.0f); }
    if (k > 0.002f)
        dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(W, H), IM_COL32(int(col.r * 255.0f), int(col.g * 255.0f), int(col.b * 255.0f), int(std::min(k, 1.0f) * 255.0f)));
}

// ---- the props: the lizard (ten parts) and its stone (tools/story/make_lizard.py) ------------------------------------
void VulkanEngine::story_props_setup() {
    StoryState& S = *story_;
    if (!S.props_tried) {
        S.props_tried = true;
        auto load = [&](const std::string& file, std::vector<CastleMeshGpu>& out) {
            for (auto& g : game::load_mesh_groups(file.c_str())) {
                dress_group(g.mesh, g.name);
                std::vector<CastleMeshGpu> one{ make_mesh_part(g.mesh) };
                build_mesh_part_blas(one);
                out.push_back(one[0]);
            }
            if (out.empty()) log::warnf("[story] %s missing (blender -b --python tools/story/make_lizard.py)", file.c_str());
        };
        for (int k = 0; k < st::liz::kParts; ++k) load(std::string("assets/story/lizard/") + st::liz::part_file(k) + ".mesh", S.liz_proto[k]);
        // (2026-12-11, liz2: THE LIZARD IS DRAWN WHOLE, never a coarser level. Its skin's texture has a seam down the belly's
        //  middle - the atlas's round runs 0 .. 0.5 there, two vertices at one place - and the levels' simplifier joins what
        //  lies at one place (mesh_lod.cpp: permissive, and its welded fallback): the triangles across the seam then run
        //  the whole round of the atlas, the back's dark pattern in a ragged line down the chin and belly - the "crack" of
        //  the peek shot, where the long lens had picked a level. 165 k triangles of a prop seen in close-up only.)
        for (int k = 0; k < st::liz::kParts; ++k) for (CastleMeshGpu& g : S.liz_proto[k]) g.lod_levels = 0;
        load("assets/story/lizard/stone.mesh", S.stone_proto);
        // the ground round the stone: one model per zone of pebbles.mesh (`p3`, `g1`, `t0` - a tuft is two groups)
        for (auto& g : game::load_mesh_groups("assets/story/lizard/pebbles.mesh")) {
            const std::string zone = g.name.substr(0, g.name.find('.'));
            dress_group(g.mesh, g.name);
            std::vector<CastleMeshGpu> one{ make_mesh_part(g.mesh) };
            build_mesh_part_blas(one);
            size_t z = 0;
            while (z < S.dress_names.size() && S.dress_names[z] != zone) ++z;
            if (z == S.dress_names.size()) { S.dress_names.push_back(zone); S.dress_proto.emplace_back(); }
            S.dress_proto[z].push_back(one[0]);
        }
        // the skin's and the stone's pictures (scene binding 79: story/story_atlas.h)
        story_atlas::load(device_, allocator_, graphics_queue_, graphics_queue_family_, scene_desc_set_);
        // (its top as a height grid of its own triangles: what the lizard stands on - story_lizard_surface)
        {
            std::vector<glm::vec3> tri;
            for (auto& g : game::load_mesh_groups("assets/story/lizard/stone.mesh"))
                for (size_t k = 0; k + 2 < g.mesh.idx.size(); k += 3)
                    for (size_t c = 0; c < 3; ++c) tri.push_back(g.mesh.verts[g.mesh.idx[k + c]].p);
            glm::vec3 lo(1e9f), hi(-1e9f);
            for (const glm::vec3& p : tri) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
            if (!tri.empty()) {
                const float cs = StoryState::kStoneCell;
                S.stone_g0 = glm::vec2(lo.x, lo.z);
                S.stone_nx = int((hi.x - lo.x) / cs) + 2; S.stone_nz = int((hi.z - lo.z) / cs) + 2;
                S.stone_h.assign(size_t(S.stone_nx) * size_t(S.stone_nz), -1e9f);
                for (size_t k = 0; k + 2 < tri.size(); k += 3) {
                    const glm::vec3 a = tri[k], b = tri[k + 1], c = tri[k + 2];
                    const float den = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
                    if (std::abs(den) < 1e-12f) continue;
                    const int x0 = std::max(0, int((std::min({ a.x, b.x, c.x }) - lo.x) / cs) - 1), x1 = std::min(S.stone_nx - 1, int((std::max({ a.x, b.x, c.x }) - lo.x) / cs) + 1);
                    const int z0 = std::max(0, int((std::min({ a.z, b.z, c.z }) - lo.z) / cs) - 1), z1 = std::min(S.stone_nz - 1, int((std::max({ a.z, b.z, c.z }) - lo.z) / cs) + 1);
                    for (int iz = z0; iz <= z1; ++iz)
                        for (int ix = x0; ix <= x1; ++ix) {
                            const float px = lo.x + (float(ix) + 0.5f) * cs, pz = lo.z + (float(iz) + 0.5f) * cs;
                            const float w0 = ((b.z - c.z) * (px - c.x) + (c.x - b.x) * (pz - c.z)) / den;
                            const float w1 = ((c.z - a.z) * (px - c.x) + (a.x - c.x) * (pz - c.z)) / den;
                            const float w2 = 1.0f - w0 - w1;
                            if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
                            float& h = S.stone_h[size_t(iz) * size_t(S.stone_nx) + size_t(ix)];
                            h = std::max(h, w0 * a.y + w1 * b.y + w2 * c.y);
                        }
                }
            }
        }
    }
    for (size_t i = 0; i < S.live.size(); ++i) {
        const StoryState::Live& L = S.live[i];
        if (L.kind != 2 && L.kind != 3) continue;
        StoryState::PropInst P; P.actor = int(i);
        if (L.kind == 2) for (int k = 0; k < st::liz::kParts; ++k) P.parts[k] = S.liz_proto[k];
        else {
            P.stone = S.stone_proto;
            // (where the lizard can stand on it: its middle, its top over the ground, its half sizes)
            glm::vec3 lo(1e9f), hi(-1e9f);
            for (const auto& g : S.stone_proto) { lo = glm::min(lo, g.bmin); hi = glm::max(hi, g.bmax); }
            S.has_stone = !S.stone_proto.empty();
            S.stone_c = glm::vec3(L.pos.x, story_ground(L.pos.x, L.pos.z), L.pos.z);
            S.stone_top = S.has_stone ? hi.y : 0.0f;
            S.stone_r = S.has_stone ? glm::vec2(std::max(hi.x, -lo.x), std::max(hi.z, -lo.z)) * 0.92f : glm::vec2(0.1f);
            S.stone_yaw = L.yaw;
            // (liz5: NO GRASS OF THE GROUND'S OWN round the stone - the turf's clumps stood through the close ground as flat
            //  grey and striped patches of a few centimetres; engine/ground_cover.h, given back in story_stop)
            if (S.has_stone) cover::home().set("story_stone", { cover::Strip{ glm::vec2(S.stone_c.x, S.stone_c.z), glm::vec2(S.stone_c.x + 0.01f, S.stone_c.z), StoryState::kGroundR + 0.1f } });
        }
        S.props.push_back(std::move(P));
    }
    // THE GROUND ROUND THE STONE (2026-12-11, agent "lizard"; the owner: "in that shot the ground must be super high detail").
    // The long lens sees the ground at the stone's distance as sharp as the lizard, and the ground as drawn is a texture
    // on a heightfield there. So the stone brings a little set of its own: pebbles (1 - 6 cm), patches of gravel along the
    // road's verge, tufts of green and dry grass - make_lizard.py pebbles.mesh, the scan's surface (-39) - laid round it
    // on the ground as drawn, each tilted to the ground under it. Kept off the asphalt (highway::nearest: d < 5.5), out of
    // the cameras' lines to the stone (every shot whose camera stands within 6 m of it) and out of the lizard's way (its
    // acts run through once here: no pebble where it walks or runs). Same seed: the same set every time.
    [&] {
        S.dressing.clear();
        if (!S.has_stone || S.dress_proto.empty()) return;
        const glm::vec3 c = S.stone_c;
        // (2026-12-11, liz3) THE CLOSE GROUND. The opening looks at a hand's width of ground at the stone's foot from a metre,
        // a third of a millimetre a pixel: the ground as drawn is a texture of centimetres there (blotches), lit by the
        // ground's own rule. So within 90 cm of the stone a fine mesh of earth lies over it: 5 mm cells, a few millimetres
        // of its own relief (three scales of noise - the low light draws it), the scan's surface at 0.12 mm a texel
        // (l_soil, -39), lit and shadowed as the stone and the pebbles are. Its rim sinks under the ground as drawn.
        {
            const float cs = StoryState::kGroundCell, R = StoryState::kGroundR;
            const int n = 2 * int(R / cs) + 1;
            S.ground_n = n; S.ground_g0 = glm::vec2(c.x, c.z) - cs * float(n / 2);
            const float cc = 0.025f; const int nc = int(2.0f * R / cc) + 3;          // (the ground as drawn, sampled every 2.5 cm)
            std::vector<float> G(size_t(nc) * size_t(nc));
            for (int j = 0; j < nc; ++j) for (int i = 0; i < nc; ++i) G[size_t(j) * size_t(nc) + size_t(i)] = story_ground(S.ground_g0.x + float(i) * cc, S.ground_g0.y + float(j) * cc);
            auto hash = [](int a, int b) { uint32_t h = uint32_t(a) * 0x9E3779B1u ^ uint32_t(b) * 0x85EBCA77u; h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; return float(h & 0xFFFFu) / 65535.0f; };
            auto noise = [&](float x, float z) {
                const float fx0 = std::floor(x), fz0 = std::floor(z);
                const int i = int(fx0), j = int(fz0);
                float u = x - fx0, v = z - fz0; u = u * u * (3.0f - 2.0f * u); v = v * v * (3.0f - 2.0f * v);
                return (hash(i, j) * (1.0f - u) + hash(i + 1, j) * u) * (1.0f - v) + (hash(i, j + 1) * (1.0f - u) + hash(i + 1, j + 1) * u) * v - 0.5f;
            };
            S.ground_h.assign(size_t(n) * size_t(n), 0.0f);
            for (int j = 0; j < n; ++j) for (int i = 0; i < n; ++i) {
                const float lx = float(i - n / 2) * cs, lz = float(j - n / 2) * cs;
                const float u = float(i) * cs / cc, v = float(j) * cs / cc;
                const int iu = int(u), iv = int(v); const float fu = u - float(iu), fv = v - float(iv);
                auto g = [&](int a, int b) { return G[size_t(b) * size_t(nc) + size_t(a)]; };
                const float base = (g(iu, iv) * (1.0f - fu) + g(iu + 1, iv) * fu) * (1.0f - fv) + (g(iu, iv + 1) * (1.0f - fu) + g(iu + 1, iv + 1) * fu) * fv;
                const float bump = 0.0050f * noise(lx / 0.060f + 7.3f, lz / 0.060f + 1.9f) + 0.0032f * noise(lx / 0.023f + 3.1f, lz / 0.023f + 8.7f) + 0.0018f * noise(lx / 0.011f, lz / 0.011f);
                const float rr = std::sqrt(lx * lx + lz * lz);
                float rim = std::clamp((rr - (R - 0.12f)) / 0.12f, 0.0f, 1.0f); rim = rim * rim * (3.0f - 2.0f * rim);
                float far_k = std::clamp((rr - 0.35f) / 0.25f, 0.0f, 1.0f); far_k = far_k * far_k * (3.0f - 2.0f * far_k);      // (higher away from the stone: there the ground as drawn came through at 3 cm too)
                S.ground_h[size_t(j) * size_t(n) + size_t(i)] = base + (0.040f + 0.020f * far_k + bump) * (1.0f - rim) - 0.03f * rim;      // (4 cm over the ground as worked out here: the ground as DRAWN stands up to a centimetre and more over that in places - at 8 mm grey islands of it came through)
            }
            if (S.ground_proto.empty()) {
                game::LevelMesh m;
                std::vector<int> id(size_t(n) * size_t(n), -1);
                auto H = [&](int a, int b) { return S.ground_h[size_t(std::clamp(b, 0, n - 1)) * size_t(n) + size_t(std::clamp(a, 0, n - 1))]; };
                for (int j = 0; j < n; ++j) for (int i = 0; i < n; ++i) {
                    const float lx = float(i - n / 2) * cs, lz = float(j - n / 2) * cs;
                    if (lx * lx + lz * lz > R * R) continue;
                    game::LevelVertex v;
                    v.p = glm::vec3(lx, H(i, j) - c.y, lz);
                    v.n = glm::normalize(glm::vec3(H(i - 1, j) - H(i + 1, j), 2.0f * cs, H(i, j - 1) - H(i, j + 1)));
                    v.u = lx; v.v = lz;
                    id[size_t(j) * size_t(n) + size_t(i)] = int(m.verts.size());
                    m.verts.push_back(v);
                }
                for (int j = 0; j + 1 < n; ++j) for (int i = 0; i + 1 < n; ++i) {
                    const int a = id[size_t(j) * size_t(n) + size_t(i)], b = id[size_t(j) * size_t(n) + size_t(i + 1)];
                    const int d = id[size_t(j + 1) * size_t(n) + size_t(i)], e = id[size_t(j + 1) * size_t(n) + size_t(i + 1)];
                    if (a < 0 || b < 0 || d < 0 || e < 0) continue;
                    // (front faces: cross(b - a, c - a) up - x to the right, z toward the viewer)
                    m.idx.insert(m.idx.end(), { uint32_t(a), uint32_t(d), uint32_t(b), uint32_t(b), uint32_t(d), uint32_t(e) });
                }
                dress_group(m, "gp.l_soil");
                std::vector<CastleMeshGpu> one{ make_mesh_part(m) };
                build_mesh_part_blas(one);
                one[0].lod_levels = 0;
                S.ground_proto.push_back(one[0]);
            }
            for (CastleMeshGpu g : S.ground_proto) {
                g.xf = g.xf_prev = glm::translate(glm::mat4(1.0f), c);
                g.bmin = c - glm::vec3(R + 0.05f); g.bmax = c + glm::vec3(R + 0.05f);
                S.dressing.push_back(g);
            }
        }
        // the cameras' lines of sight to the stone
        std::vector<std::pair<glm::vec2, glm::vec2>> sight;
        std::vector<glm::vec2> cams;                 // (the close cameras' places, each once)
        for (const auto& sh : S.seq.shots)
            for (const auto& k : sh.keys) {
                // (a camera in the scene's frame or in the stone's own - `pos @stone r u f`; one that rides something is not here)
                if (k.pos.actor >= 0 && (size_t(k.pos.actor) >= S.live.size() || S.live[size_t(k.pos.actor)].kind != 3)) continue;
                const glm::vec3 e = story_place(k.pos);
                const glm::vec2 e2(e.x, e.z);
                if (glm::length(e2 - glm::vec2(c.x, c.z)) >= 6.0f) continue;
                bool had = false;
                for (const glm::vec2& q : cams) had = had || glm::length(q - e2) < 0.05f;
                if (had) continue;
                cams.push_back(e2);
                sight.push_back({ e2, glm::vec2(c.x, c.z) });
            }
        // (2026-12-11, liz2) THE SUN'S WAY TO THE STONE is kept clear as the cameras' lines are: a tuft of 15 cm at a sun of
        // 4 degrees lays two metres of shadow - over the stone and the lizard the shot is lit for. Three lines, the stone's width.
        if (S.seq.env.sun_elev > -90.0f && S.seq.env.sun_elev < 20.0f) {
            const float sy = glm::radians(S.seq.heading + S.seq.env.sun_az);
            const glm::vec2 sd(std::sin(sy), -std::cos(sy)), sx(-sd.y, sd.x);
            for (int k = -1; k <= 1; ++k) sight.push_back({ glm::vec2(c.x, c.z) + sd * 2.2f + sx * (0.2f * float(k)), glm::vec2(c.x, c.z) + sx * (0.2f * float(k)) });
        }
        // the lizard's way (its acts, run through)
        std::vector<glm::vec2> way;
        for (const auto& L : S.live) {
            if (L.kind != 2) continue;
            st::Lizard z = L.liz;
            auto surface = [&](float x, float zz) { return story_lizard_surface(x, zz); };
            for (float t = 0.0f; t < S.seq.length; t += 1.0f / 30.0f) { st::lizard_step(z, L.acts, 1.0f / 30.0f, surface); way.push_back(glm::vec2(z.pos.x, z.pos.z)); }
        }
        auto seg_d = [](glm::vec2 p, glm::vec2 a, glm::vec2 b) {
            const glm::vec2 ab = b - a; const float t = std::clamp(glm::dot(p - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
            return glm::length(p - (a + ab * t));
        };
        std::vector<int> peb, grav, tuft;
        for (int i = 0; i < int(S.dress_names.size()); ++i) {
            const char k = S.dress_names[size_t(i)][0];
            (k == 'p' ? peb : k == 'g' ? grav : tuft).push_back(i);
        }
        uint32_t rng = 0x5EEDu;
        auto rnd = [&rng] { rng = rng * 1664525u + 1013904223u; return float(rng >> 8) / 16777216.0f; };
        const float sy = std::sin(S.stone_yaw), cy = std::cos(S.stone_yaw);
        auto in_stone = [&](glm::vec2 p, float m) {            // (inside the stone's footprint, m its margin)
            const glm::vec2 d(p.x - c.x, p.y - c.z);
            const glm::vec2 l(d.x * cy + d.y * sy, -d.x * sy + d.y * cy);
            const glm::vec2 r = S.stone_r / 0.92f + m;
            return (l.x * l.x) / (r.x * r.x) + (l.y * l.y) / (r.y * r.y) < 1.0f;
        };
        auto put = [&](int proto, glm::vec2 p, float clear, bool on_asphalt_ok, bool tall) {
            float d = 1e9f, h = 0.0f, s = 0.0f;
            if (highway::nearest(p.x, p.y, 20.0f, d, h, s) && d < (on_asphalt_ok ? 5.2f : 5.55f)) return false;
            if (tall) for (const auto& L : sight) if (seg_d(p, L.first, L.second) < clear + 0.10f && glm::length(p - L.second) > 0.20f) return false;      // (gravel and small pebbles stay under the line)
            for (const glm::vec2& w : way) if (glm::length(p - w) < clear + 0.05f) return false;
            // on the ground as drawn, tilted to it
            const float e = 0.04f;
            auto gh = [&](float x, float z) { return story_patch_h(S, x, z, story_ground(x, z)); };      // (the close ground's own height where it lies)
            const float y0 = gh(p.x, p.y);
            const glm::vec3 n = glm::normalize(glm::vec3(story_ground(p.x - e, p.y) - story_ground(p.x + e, p.y), 2.0f * e, story_ground(p.x, p.y - e) - story_ground(p.x, p.y + e)));
            const float yaw = rnd() * 6.2831853f;
            const glm::vec3 f0(std::sin(yaw), 0.0f, -std::cos(yaw));
            const glm::vec3 r = glm::normalize(glm::cross(f0, n)), f = glm::cross(n, r);
            const glm::mat4 M(glm::vec4(r, 0.0f), glm::vec4(n, 0.0f), glm::vec4(-f, 0.0f), glm::vec4(p.x, y0 - 0.003f, p.y, 1.0f));
            for (CastleMeshGpu g : S.dress_proto[size_t(proto)]) {
                g.xf = g.xf_prev = M;
                g.bmin = glm::vec3(p.x, y0, p.y) - glm::vec3(0.4f); g.bmax = glm::vec3(p.x, y0, p.y) + glm::vec3(0.4f);
                S.dressing.push_back(g);
            }
            return true;
        };
        // gravel along the verge first (it lies under the rest), then pebbles, then the tufts
        for (int i = 0, n = 0; i < 60 && n < 10 && !grav.empty(); ++i) {
            const float a = rnd() * 6.2831853f, rr = 0.35f + 1.5f * rnd();
            const glm::vec2 p(c.x + std::cos(a) * rr, c.z + std::sin(a) * rr);
            float d = 1e9f, h, s;
            if (!highway::nearest(p.x, p.y, 20.0f, d, h, s) || d > 7.5f) continue;
            if (in_stone(p, 0.05f)) continue;
            if (put(grav[size_t(n) % grav.size()], p, 0.0f, true, false)) ++n;
        }
        for (int i = 0, n = 0; i < 400 && n < 46 && !peb.empty(); ++i) {
            const float a = rnd() * 6.2831853f, rr = 0.26f + 1.6f * std::sqrt(rnd());
            const glm::vec2 p(c.x + std::cos(a) * rr, c.z + std::sin(a) * rr);
            if (in_stone(p, 0.02f)) continue;
            // (more small ones than big: the kit's order is by size)
            const int k = std::min(int(peb.size()) - 1, int(rnd() * rnd() * float(peb.size())));
            if (put(peb[size_t(k)], p, 0.03f + 0.004f * float(k), false, k >= 8)) ++n;
        }
        for (int i = 0, n = 0; i < 300 && n < 34 && !tuft.empty(); ++i) {
            const float a = rnd() * 6.2831853f, rr = 0.30f + 1.7f * std::sqrt(rnd());
            const glm::vec2 p(c.x + std::cos(a) * rr, c.z + std::sin(a) * rr);
            if (in_stone(p, 0.03f)) continue;
            if (put(tuft[size_t(n) % tuft.size()], p, 0.10f, false, true)) ++n;
        }
        // (2026-12-11, liz2) THE CLOSE CAMERAS' FOREGROUND: the scatter above is thin (four pebbles a square metre) and a long
        // lens sees a hand's width of ground - by chance, bare ground as drawn. So at the stone's foot on each close camera's
        // side: a patch of gravel and a dozen small pebbles, within the 60 cm the lens sees there (small ones only: nothing
        // stands in the line to the stone).
        for (size_t ci = 0; ci < cams.size(); ++ci) {
            const glm::vec2 c2(c.x, c.z);
            glm::vec2 u = cams[ci] - c2;
            const float far_m = glm::length(u);
            if (far_m < 0.5f) continue;
            u /= far_m;
            const glm::vec2 s(-u.y, u.x);
            float foot = 0.10f;
            while (foot < 0.6f && in_stone(c2 + u * foot, 0.0f)) foot += 0.02f;
            // (liz3: four patches of grit, overlapping, from the stone's foot outward - the earth between the pebbles is strewn)
            for (int k = 0; k < 4 && !grav.empty(); ++k)
                put(grav[(ci + size_t(k)) % grav.size()], c2 + u * (foot + (k == 3 ? 0.02f : 0.14f)) + s * (k == 3 ? 0.05f : 0.17f * float(k - 1)), 0.0f, true, false);
            for (int i = 0, n = 0; i < 80 && n < 22 && !peb.empty(); ++i) {
                const glm::vec2 p = c2 + u * (foot + 0.02f + 0.36f * rnd()) + s * ((rnd() - 0.5f) * 0.60f);
                if (in_stone(p, 0.02f)) continue;
                const int k = std::min(int(peb.size()) - 1, int(rnd() * 7.0f));
                if (put(peb[size_t(k)], p, 0.0f, false, false)) ++n;
            }
        }
        log::infof("[story] the ground round the stone: %zu parts", S.dressing.size());
    }();
}

void VulkanEngine::story_props_place() {
    StoryState& S = *story_;
    for (auto& P : S.props) {
        const StoryState::Live& L = S.live[size_t(P.actor)];
        const bool was = P.drawn;
        if (L.kind == 2) {
            const st::LizardPose pose = st::lizard_pose(L.liz, [this](float x, float z) { return story_lizard_surface(x, z); });
            for (int k = 0; k < st::liz::kParts; ++k)
                for (CastleMeshGpu& g : P.parts[k]) {
                    g.xf_prev = was ? g.xf : pose.part[k]; g.xf = pose.part[k];
                    g.bmin = L.liz.pos - glm::vec3(0.4f); g.bmax = L.liz.pos + glm::vec3(0.4f);
                }
            P.tongue = pose.tongue > 0.04f;
        } else {
            const glm::vec3 f(std::sin(L.yaw), 0.0f, -std::cos(L.yaw)), r(std::cos(L.yaw), 0.0f, std::sin(L.yaw));
            const glm::mat4 M(glm::vec4(r, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-f, 0.0f), glm::vec4(S.stone_c, 1.0f));
            for (CastleMeshGpu& g : P.stone) { g.xf = g.xf_prev = M; g.bmin = S.stone_c - glm::vec3(0.5f); g.bmax = S.stone_c + glm::vec3(0.5f); }
        }
        P.drawn = true;
    }
}

void VulkanEngine::story_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!story_active()) return;
    for (const auto& P : story_->props) {
        if (!P.drawn) continue;
        for (int k = 0; k < st::liz::kParts; ++k) {
            if (k == st::liz::kTongue && !P.tongue) continue;
            for (const CastleMeshGpu& g : P.parts[k]) out.push_back(&g);
        }
        for (const CastleMeshGpu& g : P.stone) out.push_back(&g);
    }
    // (the ground round the stone: with the stone)
    bool stone_drawn = false;
    for (const auto& P : story_->props) stone_drawn = stone_drawn || (P.drawn && !P.stone.empty());
    if (stone_drawn) for (const CastleMeshGpu& g : story_->dressing) out.push_back(&g);
}

}  // namespace vibe
// (lights.cpp declares it at file scope)
void story_lights_add() { vibe::story_lights_add_(); }
float story_sun_disc() { return vibe::story_sun_disc_k(); }      // (lens_fx.cpp declares it at file scope)
