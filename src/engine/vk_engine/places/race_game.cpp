// MINI GAMES in the world, and the first one: THE DIRT TRACK'S RACE (2026-12-06; docs/ARCHITECTURE.md "Mini games").
//
// The rules are not here: game/minigame.h (a mini game's start circle and its phases: idle -> armed -> countdown ->
// running -> finished -> resetting -> idle), game/race.h (gates, laps, places, the AI drivers), game/race_cars.h (an
// AI car's own world: a grid of heights, the other cars as moving boxes). This file is what the engine adds:
//
//   minigame_place   the start circle's ring on the ground as drawn (assets/world/home.minigames) and THE PIT
//                    (assets/track/pit.mesh + pit.col, tools/track/make_pit.py) - in the level's meshes, so streamed
//                    with the track's place like its walls;
//   minigame_drive   after the driver's controls: a race car held on the grid through the count, the player's car
//                    when a crew member (or a test's autopilot) has the wheel;
//   minigame_tick    after the physics: the phases, the three AI cars (each a cage car of its own - the driven car's
//                    physics, not a rail), the laps, the crew that brings the cars back to the grid and mends them;
//   minigame_views   the three drivers, the four mechanics and the crew's pickup, as people and a car of the NPC
//                    world's renderer (npc_tick);
//   minigame_hud     the label over the circle, the prompt, the lights, the places, the results, the cash.
//
// HOW THE OTHER THREE CARS ARE DRIVEN. The physics simulates ONE car (the one the player drives). An AI's car is one
// of jeep_all_ that is posed every frame from a cage car stepped here (race::CarWorld), and it is marked as "driven
// from another machine" (net_owner, net_driven) while somebody of this file sits in it: the driven car's physics then
// meets it as a moving body (jeep.cpp cars_collide), its engine sounds, its brake lights work, and the player cannot
// take it. Nobody passes through anybody: an AI's cage is pushed out of the other cars' boxes, the player's car out
// of theirs.
//
// SINGLE PLAYER. Nothing of this goes over the network: with other players in the session the circle says so and
// does not arm.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/car_damage.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/ui/hud_style.h"
#include "engine/audio.h"
#include "engine/banger.h"
#include "engine/cage_car.h"
#include "engine/car_damage.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/net/net.h"
#include "engine/physics_world.h"
#include "engine/race_track.h"
#include "engine/region_tile.h"
#include "engine/terrain.h"
#include "engine/world_places.h"
#include "engine/world_sound.h"
#include "game/level.h"
#include "game/minigame.h"
#include "game/race.h"
#include "game/race_cars.h"
#include "npc/car_kinds.h"
#include "npc/npc.h"

#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace vibe {
void quarry_dress(game::LevelMesh& m, const std::string& name, glm::vec3 base);      // (quarry.cpp: the yards' shared materials, q_*)
namespace {
namespace mg = game::minigame;
namespace race = game::race;

bool log_on() { static const bool on = std::getenv("VIBE_LOG_RACE") != nullptr; return on; }      // VIBE_LOG_RACE=1: the mini game's phases, every lap, a car put back, the crew's steps, the results
bool off() { static const bool o = std::getenv("VIBE_NO_MINIGAMES") != nullptr; return o; }      // VIBE_NO_MINIGAMES=1: no start circle, no pit, no race (the track as before 2026-12-06)
// VIBE_TEST_RACE=run | quick | results | wreck | armed | leave  (a test): the player is put in the circle, then (all but
// `armed`) in a car that an autopilot races; `quick`: one lap; `results`: one lap, and he stays at the results board;
// `wreck`: 25 s after the start his car is thrown on its roof beside the track and he gets out. `leave`: 4 s after GO
// his car is set down outside the race's area and stands there: the warning, then RACE FAILED (2026-12-08).
// Pictures on the way: build/trshot/race_shot_<count|start|mid|results|crew|leave_warn|leave_failed>.png (without the HUD)
const char* test_mode() { static const char* m = std::getenv("VIBE_TEST_RACE"); return m; }      // VIBE_TEST_RACE=run|quick|results|wreck|armed|leave: a race run by hooks (see above)

const glm::vec3 kAway(0.0f, -20000.0f, 0.0f);
// WHERE THE PIT STANDS: about here - east of the start straight, past the line, on the paddock's terrace; its long side
// along the track. Since 2026-12-07 the exact place is the PIT LANE's (home.track `pit`, race_track::pit_offset): the
// piece's lane (pit.col `lane`) is laid on the lane's middle beside the track's line here, so the garages face the
// lane's dirt and its wall stands between the lane and the track.
const glm::vec2 kPitAt(1360.5f, 2279.0f);
constexpr int   kRacers = 3, kCrew = 4, kPeople = kRacers + kCrew;
constexpr float kStep = 1.0f / 120.0f;
constexpr float kDirtGrip = 0.86f, kDirtDrag = 0.012f, kGravity = 14.2f;      // (the track's dirt and the cars' gravity: tests/test_race_track.cpp)
constexpr uint32_t kFakeOwner = 0x7ACE0000u;

float yaw_of(glm::vec2 f) { return std::atan2(f.x, -f.y); }
glm::vec2 dir_of(float yaw) { return glm::vec2(std::sin(yaw), -std::cos(yaw)); }
float turn_to(float a, float b, float max) { float d = std::remainder(b - a, 6.2831853f); return a + std::clamp(d, -max, max); }

enum class Job : uint8_t { None, Fetch, Fix, Home, Dock, Check, Done };
const char* job_name(Job j) { static const char* k[] = { "none", "fetch", "fix", "home", "dock", "check", "done" }; return k[int(j)]; }

struct Person {
    glm::vec3 pos{0.0f};
    float yaw = 0.0f, speed = 0.0f;
    npc::Pose pose = npc::Pose::Stand;
    bool  shown = true;
    int   car = -1;                    // sitting at this car's wheel
    int   task = -1;                   // a crew member: the car it is busy with
    glm::vec2 home{0.0f}; float home_yaw = 0.0f;
};

struct RaceCar {
    void* J = nullptr;                 // (a JeepState: the engine's private name - JS(c) inside its functions)
    int   slot = 0;                    // the grid slot it stands on, or goes to
    int   who = -1;                    // who has the wheel: -1 nobody, 0..6 a person of this file, 100 the player
    std::unique_ptr<cage_car::Car> sim;      // its own physics, while it is not the car the physics simulates
    float acc = 0.0f;
    race::Driver drv;
    race::Progress prog;
    int   tune = 0;
    Job   job = Job::None;
    float job_t = 0.0f, wait_t = 0.0f, hit_cool = 0.0f;
    race::DriverOut out;               // what its driver wants now
    float s = 0.0f, d = 0.0f; bool on_line = false;
    bool  jumped = false;              // its own physics was set somewhere new this frame (made, put back): no motion drawn across it
};

struct Pickup { int phase = 0; std::vector<glm::vec2> path; size_t seg = 0; glm::vec3 pos{0.0f}; float yaw = 0.0f, speed = 0.0f; int crew = -1, car = -1; float wait = 0.0f; glm::vec2 home{0.0f}; float home_yaw = 0.0f; };

struct RaceGame {
    bool loaded = false, usable = false;
    std::vector<mg::Def> defs;
    mg::Def def;
    mg::Config cfg;
    mg::Machine M;
    glm::vec2 circle{0.0f};
    long long cash = mg::kPocketMoney;      // (one wallet: player_cash(), below - the spotters' caravan takes from it)
    const race_track::Track* T = nullptr;
    race::Course C;
    std::vector<race_track::Slot> slots;
    float slot_s[race::kCars]{}, slot_d[race::kCars]{};
    std::array<RaceCar, race::kCars> car;
    bool cars_found = false;
    race::HeightGrid G; int g_row = 0; bool g_ok = false;
    std::array<Person, kPeople> people;
    Pickup truck;
    // the pit
    bool pit = false; glm::vec2 pit_at{0.0f}, pit_f{0.0f, -1.0f}, pit_r{1.0f, 0.0f}; float pit_y = 0.0f, pit_hx = 12.5f, pit_hz = 7.0f, pit_slab = 0.06f;
    float slab_z0 = -7.0f, slab_z1 = 7.0f, lane_z = -2.5f;       // (pit.col `slab`, `lane`: the concrete's depth across, the lane's middle)
    struct Spot { std::string name; glm::vec2 p; float yaw; };
    std::vector<Spot> spots;
    // the race
    int   player_car = -1;
    float race_t = 0.0f, out_t = 0.0f, flip_t = 0.0f, hold_t = 0.0f, go_t = -100.0f, all_done_t = 0.0f;
    std::array<int, race::kCars> order{ 0, 1, 2, 3 };
    std::array<int, race::kCars> result{ 0, 1, 2, 3 };       // the board's rows (kept through Finished and Resetting)
    std::array<float, race::kCars> res_time{}, res_best{};
    std::array<bool, race::kCars> res_fin{};
    bool  have_result = false;
    int   lights = 0; float toast_t = 0.0f; std::string toast;
    float pay_t = 0.0f;
    float warn = -1.0f, from_area = 0.0f, fail_t = 0.0f;      // left the race's area: the warning's seconds left, how far out; the FAILED board's time
    race::Driver auto_drv;             // the test's autopilot
    bool  test_use = false;
    int   test_stage = 0; float test_t = 0.0f; bool test_shot[8]{};
};
RaceGame g;

const RaceGame::Spot* spot(const char* name) { for (const auto& s : g.spots) if (s.name == name) return &s; return nullptr; }
glm::vec2 xz(glm::vec3 p) { return glm::vec2(p.x, p.z); }
const char* who_name(int car) { return car == g.player_car ? "YOU" : race::driver_tune(g.car[size_t(car)].tune).name; }
void say(const char* fmt, ...) {
    if (!log_on()) return;
    char b[512]; va_list ap; va_start(ap, fmt); std::vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    log::infof("[race] %s", b);
}
void toast(const std::string& s, float t = 3.0f) { g.toast = s; g.toast_t = t; }

// The ground the race is on: the land as the game has it with the track's own shape (race_track.cpp's `ground`: the
// sum the height tiles give once they are in) - the same everywhere on the lap whatever is streamed in.
float track_ground(float x, float z, float water) { return world_ground_height(x, z, water, 9) - region::ground_delta(x, z) + race_track::delta(*g.T, x, z); }

void load_defs() {
    if (g.loaded) return;
    g.loaded = true;
    if (off()) return;
    g.T = race_track::home();
    if (!g.T) return;
    const char* path = "assets/world/home.minigames";
    std::ifstream f(path);
    if (!f) { log::warnf("[minigame] %s missing - no mini games", path); return; }
    std::stringstream ss; ss << f.rdbuf();
    std::string err;
    if (!mg::parse(ss.str(), g.defs, &err)) { log::errorf("[minigame] %s - %s: no mini games", path, err.c_str()); return; }
    const places::Registry& reg = places::home();
    for (const mg::Def& d : g.defs) {
        if (d.kind != "race") { log::warnf("[minigame] %s: '%s' is of a kind this build does not run (%s)", path, d.id.c_str(), d.kind.c_str()); continue; }
        glm::vec2 at;
        if (!mg::resolve(d, [&](const std::string& id, glm::vec2& o) {
                const places::Place* p = reg.find(id);
                if (!p) return false;
                o = p->has_at ? glm::vec2(p->at.x, p->at.z) : glm::vec2(0.5f * (p->a.x + p->a.z), 0.5f * (p->a.y + p->a.w));
                return true;
            }, at)) { log::warnf("[minigame] %s: '%s' is left out - the level has no place %s", path, d.id.c_str(), d.place.c_str()); continue; }
        g.def = d; g.circle = at; g.usable = true;
        break;
    }
    if (!g.usable) return;
    g.cfg.countdown = g.def.countdown;
    if (const char* tm = test_mode()) { const std::string m = tm; if (m == "quick" || m == "results") g.def.laps = 1; if (m == "results") g.cfg.results_max = 1e9f; }
    g.C = race::course_of(*g.T);
    g.slots = race_track::grid_slots(*g.T);
    if (g.slots.size() < size_t(race::kCars)) { g.usable = false; return; }
    for (int i = 0; i < race::kCars; ++i) {
        race_track::Near n;
        race_track::nearest(*g.T, g.slots[size_t(i)].p.x, g.slots[size_t(i)].p.z, 40.0f, n);
        g.slot_s[i] = n.s; g.slot_d[i] = n.d;
    }
    log::infof("[minigame] '%s' (%s): the circle at (%.1f, %.1f), %d laps, %d gates a lap, prizes %s / %s / %s", g.def.name.c_str(), g.def.kind.c_str(),
               double(g.circle.x), double(g.circle.y), g.def.laps, g.C.gates, mg::cash_text(g.def.prize[0]).c_str(), mg::cash_text(g.def.prize[1]).c_str(), mg::cash_text(g.def.prize[2]).c_str());
}

void set_mat(game::LevelMesh& m, glm::vec3 tint, glm::vec3 emissive) {
    m.tex_albedo = m.tex_normal = -1; m.tint = m.fallback = tint; m.emissive = emissive;
    m.full_emissive = emissive != glm::vec3(0.0f); m.lit_by_day = m.full_emissive; m.relief = 0.0f;
}
void add_quad(game::LevelMesh& m, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d) {
    const glm::vec3 n = glm::normalize(glm::cross(b - a, c - a));
    const uint32_t o = uint32_t(m.verts.size());
    for (glm::vec3 p : { a, b, c, d }) { m.verts.push_back({ p, n, p.x, p.z }); m.bmin = glm::min(m.bmin, p); m.bmax = glm::max(m.bmax, p); }
    for (uint32_t i : { 0u, 1u, 2u, 0u, 2u, 3u }) m.idx.push_back(o + i);
}
void add_box(game::LevelMesh& m, glm::vec3 lo, glm::vec3 hi) {
    add_quad(m, { lo.x, hi.y, lo.z }, { lo.x, hi.y, hi.z }, { hi.x, hi.y, hi.z }, { hi.x, hi.y, lo.z });
    add_quad(m, { lo.x, lo.y, hi.z }, { hi.x, lo.y, hi.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z });
    add_quad(m, { hi.x, lo.y, lo.z }, { lo.x, lo.y, lo.z }, { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z });
    add_quad(m, { lo.x, lo.y, lo.z }, { lo.x, lo.y, hi.z }, { lo.x, hi.y, hi.z }, { lo.x, hi.y, lo.z });
    add_quad(m, { hi.x, lo.y, hi.z }, { hi.x, lo.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z });
}
glm::vec2 pit_xz(float x, float z) { return g.pit_at + g.pit_f * x + g.pit_r * z; }
// (on the pit's concrete: the garages' floor and the strip before them - not the lane, which is the ground's dirt)
bool in_pit(glm::vec2 p) { const glm::vec2 q = p - g.pit_at; const float z = glm::dot(q, g.pit_r); return g.pit && std::abs(glm::dot(q, g.pit_f)) < g.pit_hx && z > g.slab_z0 && z < g.slab_z1; }

// THE PIT LANE's point nearest to p within 12 m (its index in pit_line; -1: no pit lane, or p is not by it)
int lane_index(const race_track::Track& T, glm::vec2 p) {
    int best = -1; float bd = 12.0f * 12.0f;
    for (size_t i = 0; i < T.pit_line.size(); ++i) { const glm::vec2 d = glm::vec2(T.pit_line[i].x, T.pit_line[i].z) - p; if (glm::dot(d, d) < bd) { bd = glm::dot(d, d); best = int(i); } }
    return best;
}

// THE RACE'S AREA (Def::leave, 2026-12-08): how far p is beyond the track's edge - 0 on it - or beyond the start
// circle, whichever is nearer (the paddock by the grid is in). The whole line: race_track::nearest answers 64 m at most.
float from_race_area(const race_track::Track& T, glm::vec2 p) {
    float best = 1e18f;
    for (size_t i = 0; i + 1 < T.line.size(); ++i) {
        const glm::vec2 a(T.line[i].x, T.line[i].z), ab = glm::vec2(T.line[i + 1].x, T.line[i + 1].z) - a;
        const float t = std::clamp(glm::dot(p - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
        const glm::vec2 dv = p - (a + ab * t);
        best = std::min(best, glm::dot(dv, dv));
    }
    const float track = std::max(0.0f, std::sqrt(best) - race_track::half_width(T));
    return std::min(track, std::max(0.0f, glm::distance(p, g.circle) - g.def.radius));
}

// a person walks toward a point; true when there
bool go(Person& P, glm::vec2 to, float v, float dt) {
    const glm::vec2 d = to - xz(P.pos);
    const float L = glm::length(d);
    if (L < 0.25f) { P.speed = 0.0f; if (P.pose == npc::Pose::Walk) P.pose = npc::Pose::Stand; return true; }
    const float st = std::min(L, v * dt);
    P.pos.x += d.x / L * st; P.pos.z += d.y / L * st;
    P.yaw = turn_to(P.yaw, yaw_of(d / L), 6.0f * dt);
    P.speed = v; P.pose = npc::Pose::Walk; P.shown = true;
    return false;
}
}  // namespace

// For the map (ui/ui_map.cpp): where the mini game's circle is, its name, and whether it can be started now.
bool minigame_circle(glm::vec2& xz, std::string& name, bool& open_now) {
    if (!g.usable) return false;
    xz = g.circle; name = g.def.name;
    open_now = g.M.phase == mg::Phase::Idle || g.M.phase == mg::Phase::Armed;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// THE CIRCLE'S RING AND THE PIT, into the level's meshes (place_race_track calls this)
void VulkanEngine::minigame_place() {
    load_defs();
    if (!g.usable) return;
    const float wl = rt_.water_level;
    auto ground = [&](float x, float z) { return track_ground(x, z, wl); };
    // THE RING: a lit band on the ground as it lies, a post with a lit head at its north side (seen over the cars)
    {
        game::LevelMesh ring, post;
        set_mat(ring, glm::vec3(1.0f, 0.55f, 0.05f), glm::vec3(3.0f, 1.6f, 0.15f));
        set_mat(post, glm::vec3(0.03f, 0.03f, 0.035f), glm::vec3(0.0f));
        const int n = 56;
        const float r1 = g.def.radius, r0 = r1 - 0.24f;
        for (int i = 0; i < n; ++i) {
            const float a0 = 6.2831853f * float(i) / float(n), a1 = 6.2831853f * float(i + 1) / float(n);
            // (a low lit kerb, over the grass: its top, its outer and its inner side)
            auto P = [&](float a, float r, float up) { const float x = g.circle.x + std::cos(a) * r, z = g.circle.y + std::sin(a) * r; return glm::vec3(x, ground(x, z) + up, z); };
            add_quad(ring, P(a0, r0, 0.16f), P(a0, r1, 0.16f), P(a1, r1, 0.16f), P(a1, r0, 0.16f));
            add_quad(ring, P(a0, r1, 0.16f), P(a0, r1, -0.1f), P(a1, r1, -0.1f), P(a1, r1, 0.16f));
            add_quad(ring, P(a1, r0, 0.16f), P(a1, r0, -0.1f), P(a0, r0, -0.1f), P(a0, r0, 0.16f));
        }
        for (int k = 0; k < 4; ++k) {
            const float a = 0.785398f + 1.570796f * float(k);
            const float x = g.circle.x + std::cos(a) * (r1 + 0.25f), z = g.circle.y + std::sin(a) * (r1 + 0.25f), y = ground(x, z);
            add_box(post, { x - 0.05f, y - 0.2f, z - 0.05f }, { x + 0.05f, y + 1.05f, z + 0.05f });
            add_box(ring, { x - 0.09f, y + 1.05f, z - 0.09f }, { x + 0.09f, y + 1.23f, z + 0.09f });
        }
        world_.meshes.push_back(std::move(ring)); world_.meshes.push_back(std::move(post));
    }
    // THE PIT
    auto groups = game::load_mesh_groups("assets/track/pit.mesh");
    std::ifstream cf("assets/track/pit.col");
    if (groups.empty() || !cf) { log::warnf("[minigame] assets/track/pit.mesh / pit.col missing - the race without its pit (blender -b --python tools/track/make_pit.py)"); return; }
    race_track::Near nr;
    glm::vec2 f(0.0f, -1.0f);
    float pit_s = -1.0f;
    if (race_track::nearest(*g.T, kPitAt.x, kPitAt.y, 60.0f, nr)) { race_track::at(*g.T, nr.s, &f); pit_s = nr.s; }
    g.pit_at = kPitAt; g.pit_f = f; g.pit_r = glm::vec2(-f.y, f.x);
    struct Box { glm::vec3 lo, hi; };
    std::vector<Box> boxes;
    std::string line;
    while (std::getline(cf, line)) {
        std::istringstream ls(line);
        std::string w; ls >> w;
        if (w == "size") ls >> g.pit_hx >> g.pit_hz >> g.pit_slab;
        else if (w == "slab") ls >> g.slab_z0 >> g.slab_z1;
        else if (w == "lane") ls >> g.lane_z;
        else if (w == "box") { Box b; ls >> b.lo.x >> b.lo.y >> b.lo.z >> b.hi.x >> b.hi.y >> b.hi.z; boxes.push_back(b); }
        else if (w == "spot") { RaceGame::Spot s; float x = 0.0f, z = 0.0f; ls >> s.name >> x >> z >> s.yaw; s.p = pit_xz(x, z); s.yaw += yaw_of(f) - 1.5707963f; g.spots.push_back(s); }
    }
    // ON THE PIT LANE: the piece's lane middle on the lane's (its offset beside the line here; the spots were read in
    // the old frame - moved with it)
    if (pit_s >= 0.0f && !g.T->pit_line.empty()) {
        const float off = race_track::pit_offset(*g.T, pit_s);
        if (off != 0.0f) {
            const glm::vec2 at = glm::vec2(race_track::at(*g.T, pit_s).x, race_track::at(*g.T, pit_s).z) + g.pit_r * (off - g.lane_z * (off > 0.0f ? 1.0f : -1.0f));
            for (RaceGame::Spot& s : g.spots) s.p += at - g.pit_at;
            g.pit_at = at;
        }
    }
    // (its slab's top a hand over the highest ground under it: the skirt goes down where the land falls away)
    float y = -1e9f;
    for (float gx : { -g.pit_hx, 0.0f, g.pit_hx }) for (float gz : { -g.pit_hz, 0.0f, g.pit_hz }) { const glm::vec2 q = pit_xz(gx, gz); y = std::max(y, ground(q.x, q.y)); }
    g.pit_y = y - 0.02f;
    size_t tris = 0;
    for (auto& gr : groups) {
        const size_t bar = gr.name.find('|');
        const std::string mat = bar == std::string::npos ? gr.name : gr.name.substr(bar + 1);
        game::LevelMesh& m = gr.mesh;
        if (mat == "t_orange") set_mat(m, glm::vec3(0.90f, 0.27f, 0.03f), glm::vec3(0.0f)); else quarry_dress(m, mat, glm::vec3(0.0f));
        m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
        for (game::LevelVertex& v : m.verts) {
            const glm::vec2 q = pit_xz(v.p.x, v.p.z), n = g.pit_f * v.n.x + g.pit_r * v.n.z;
            v.p = glm::vec3(q.x, g.pit_y + v.p.y, q.y); v.n = glm::vec3(n.x, v.n.y, n.y);
            m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p);
        }
        tris += m.idx.size() / 3;
        world_.meshes.push_back(std::move(m));
    }
    auto solid = [&](glm::vec3 lo, glm::vec3 hi) {
        glm::vec2 a(1e9f), b(-1e9f);
        for (float gx : { lo.x, hi.x }) for (float gz : { lo.z, hi.z }) { const glm::vec2 q = pit_xz(gx, gz); a = glm::min(a, q); b = glm::max(b, q); }
        world_.aabbs.push_back({ glm::vec3(a.x, g.pit_y + lo.y - (lo.y <= 0.001f ? 0.3f : 0.0f), a.y), glm::vec3(b.x, g.pit_y + hi.y, b.y) });
    };
    for (const Box& b : boxes) solid(b.lo, b.hi);
    // (the slab itself, in strips: something to stand and drive on where the land is lower than it)
    for (int i = 0; i < 10; ++i) solid({ -g.pit_hx + 2.0f * g.pit_hx * float(i) / 10.0f, -0.9f, g.slab_z0 }, { -g.pit_hx + 2.0f * g.pit_hx * float(i + 1) / 10.0f, g.pit_slab, g.slab_z1 });
    for (const char* n : { "bay1", "bay3" }) if (const RaceGame::Spot* s = spot(n)) lamp_lights_.push_back(glm::vec3(s->p.x, g.pit_y + 3.3f, s->p.y));
    g.pit = true;
    // the people's places
    for (int i = 0; i < kRacers; ++i) { char n[16]; std::snprintf(n, sizeof(n), "driver%d", i); if (const RaceGame::Spot* s = spot(n)) { g.people[size_t(i)].home = s->p; g.people[size_t(i)].home_yaw = s->yaw; } }
    for (int i = 0; i < kCrew; ++i) { char n[16]; std::snprintf(n, sizeof(n), "crew%d", i); if (const RaceGame::Spot* s = spot(n)) { g.people[size_t(kRacers + i)].home = s->p; g.people[size_t(kRacers + i)].home_yaw = s->yaw; } }
    for (Person& P : g.people) { P.pos = glm::vec3(P.home.x, 0.0f, P.home.y); P.yaw = P.home_yaw; }
    if (const RaceGame::Spot* s = spot("pickup")) { g.truck.home = s->p; g.truck.home_yaw = s->yaw; g.truck.pos = glm::vec3(s->p.x, 0.0f, s->p.y); g.truck.yaw = s->yaw; }
    log::infof("[minigame] the pit at (%.2f, %.2f), along (%.4f, %.4f): %zu triangles, %zu colliders, %zu spots; slab at %.2f m, its concrete %.1f .. %.1f m across", double(g.pit_at.x), double(g.pit_at.y), double(f.x), double(f.y), tris, boxes.size() + 10, g.spots.size(), double(g.pit_y + g.pit_slab), double(g.slab_z0), double(g.slab_z1));
}

namespace {
// What a driver is told about its car.
template <class JS_> race::DriverIn in_of(const JS_& J) {
    race::DriverIn in;
    const glm::mat3 R(J.st.body);
    in.pos = glm::vec3(J.st.body[3]); in.fwd = -R[2]; in.right = R[0]; in.vel = J.st.velocity; in.up_y = R[1].y;
    in.wheels_down = 0; for (int w = 0; w < 4; ++w) in.wheels_down += J.st.wheel_contact[w] ? 1 : 0;
    return in;
}
template <class JS_> race::Solid solid_of(const JS_& J, uint32_t key) {
    race::Solid S;
    float hx, z0, z1; J.body_box(hx, z0, z1);
    S.body = J.st.body; S.lo = glm::vec3(-hx, 0.2f, z0); S.hi = glm::vec3(hx, 1.5f, z1); S.vel = J.st.velocity; S.key = key;
    return S;
}
// The last metres onto a grid slot: straight at it, slowly.
race::DriverOut dock(const RaceCar& c, const race::DriverIn& in, float ahead) {
    race::DriverOut o;
    const race_track::Slot& sl = g.slots[size_t(c.slot)];
    glm::vec2 tp(sl.p.x, sl.p.z);
    if (ahead > 7.0f) { glm::vec2 ad; const glm::vec3 q = race_track::at(*g.T, c.s + 6.0f, &ad); tp = glm::vec2(q.x, q.z) + glm::vec2(-ad.y, ad.x) * g.slot_d[c.slot]; }
    const glm::vec2 to = tp - glm::vec2(in.pos.x, in.pos.z);
    const float tl = glm::length(to);
    const glm::vec2 tn = tl > 1e-3f ? to / tl : glm::vec2(in.fwd.x, in.fwd.z);
    const float err = std::atan2(glm::dot(tn, glm::vec2(in.right.x, in.right.z)), glm::dot(tn, glm::vec2(in.fwd.x, in.fwd.z)));
    const float speed = glm::length(glm::vec2(in.vel.x, in.vel.z));
    const float cap = std::clamp(0.5f * ahead, 1.0f, 7.0f);
    o.steer = std::clamp(err * 2.2f, -1.0f, 1.0f);
    o.throttle = speed < cap ? 0.45f : 0.0f;
    o.brake = speed > cap + 0.7f ? 0.6f : 0.0f;
    return o;
}
}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// AFTER THE DRIVER'S CONTROLS (jeep_tick): the car the physics simulates, when the game has a say in it
void VulkanEngine::minigame_drive(float dt) {
    if (g.test_use) { g.test_use = false; jeep_use(true); }      // (a test gets in or out where the key would: after the controls, before the physics)
    if (!g.usable || !g.cars_found || !physics_ || !jeep_ || !jeep_->spawned) return;
    for (int i = 0; i < race::kCars; ++i) {
        RaceCar& c = g.car[size_t(i)];
        if (c.J != jeep_) continue;
        const bool player = jeep_->driving;
        const bool autopilot = player && test_mode() && g.M.phase == mg::Phase::Running && g.hold_t <= 0.0f && !c.prog.finished && g.test_stage != 5;
        // (held: the count, or just put back on the track)
        if (player && (g.M.phase == mg::Phase::Countdown || g.hold_t > 0.0f)) { physics_->vehicle_input(0.0f, 0.0f, 1.0f, 1.0f, dt, 0.0f); return; }
        if (player && test_mode() && c.prog.finished && g.hold_t <= 0.0f) { physics_->vehicle_input(0.0f, 0.0f, 0.8f, 0.0f, dt, 0.0f); return; }      // (a test: over the line, the autopilot stops)
        if (autopilot || (!player && c.who >= 0 && c.who < kPeople && (c.job == Job::Home || c.job == Job::Dock)))
            physics_->vehicle_input(c.out.throttle, c.out.steer, c.out.brake, c.out.hand, dt, std::max(c.out.throttle, 0.0f));
        return;
    }
}

// A BLOW OR A PUSH FROM ANOTHER CAR (jeep.cpp cars_collide, 2026-12-09). An AI car's cage meets the other cars as boxes
// that move whatever it does (race_cars.h Solid) and the driven car's physics meets it as such a box too: each side
// took the other as of endless mass - rammed from behind the AI car went off at the striker's speed while the striker
// stopped as at a wall (a rubber swap of speeds), and a car leaned on could not be moved. The blow between the two is
// now solved once with both masses (car_crash.h) and each cage given its share; the boxes then only meet what is left.
bool VulkanEngine::race_car_impulse(JeepState& J, glm::vec3 impulse, glm::vec3 at, bool blow) {
    for (RaceCar& c : g.car) {
        if (c.J != &J || !c.sim) continue;
        if (!std::isfinite(impulse.x + impulse.y + impulse.z) || glm::dot(impulse, impulse) < 1e-12f) return true;      // (none: only asked whether it is one)
        if (blow) { c.sim->local_impulse(impulse, at, 1.4f); c.hit_cool = std::max(c.hit_cool, 0.5f); }
        else c.sim->impulse(impulse, at);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------------------
// AFTER THE PHYSICS: the game
void VulkanEngine::minigame_tick(float dt) {
    load_defs();
    if (!g.usable || !jeep_ || dt <= 0.0f || state_ != State::Playing) return;
    auto JS = [](const RaceCar& c) -> JeepState& { return *static_cast<JeepState*>(c.J); };
    const race_track::Track& T = *g.T;
    const glm::vec3 pp = player_.position;
    const float away = glm::distance(xz(pp), g.circle);
    const bool solo = !(net_ && !net_->players().empty());
    // THE FOUR CARS: the bangers that stand on the grid's first four slots
    if (!g.cars_found) {
        if (away > 700.0f) return;
        int n = 0;
        for (int i = 0; i < race::kCars; ++i) {
            g.car[size_t(i)].J = nullptr;
            for (JeepState* c : jeep_all_) {
                if (!c->posed || !banger::is_banger_dir(c->dir)) continue;
                if (glm::distance(xz(glm::vec3(c->st.body[3])), xz(g.slots[size_t(i)].p)) < 2.5f) { g.car[size_t(i)].J = c; g.car[size_t(i)].slot = i; ++n; break; }
            }
        }
        if (n < race::kCars) return;
        g.cars_found = true;
        say("the four cars are on the grid");
    }
    // THE GROUND'S GRID for the AI cars, some rows a frame (once)
    if (!g.g_ok && away < 900.0f) {
        const glm::vec2 lo(T.box.x - 30.0f, T.box.y - 30.0f), hi(T.box.z + 30.0f, T.box.w + 30.0f);
        if (g.g_row == 0) { g.G.org = lo; g.G.cell = 2.0f; g.G.nx = int(std::ceil((hi.x - lo.x) / 2.0f)) + 1; g.G.nz = int(std::ceil((hi.y - lo.y) / 2.0f)) + 1; g.G.h.assign(size_t(g.G.nx) * size_t(g.G.nz), 0.0f); }
        const float wl = rt_.water_level;
        for (int k = 0; k < 6 && g.g_row < g.G.nz; ++k, ++g.g_row)
            for (int i = 0; i < g.G.nx; ++i) g.G.h[size_t(g.g_row) * size_t(g.G.nx) + size_t(i)] = track_ground(lo.x + float(i) * 2.0f, lo.y + float(g.g_row) * 2.0f, wl);
        if (g.g_row >= g.G.nz) {
            g.g_ok = true;
            float worst = 0.0f;
            for (int i = 0; i < race::kCars; ++i) worst = std::max(worst, std::abs(g.G.at(g.slots[size_t(i)].p.x, g.slots[size_t(i)].p.z) - car_ground(g.slots[size_t(i)].p.x, g.slots[size_t(i)].p.z)));
            say("the ground's grid: %d x %d cells of 2 m; at the grid it is within %.2f m of the ground the driven car has", g.G.nx, g.G.nz, double(worst));
        }
    }
    if (away > 1500.0f && g.M.phase == mg::Phase::Idle) return;

    // ---- where everything is
    auto place_p = [&](Person& P) { const float y = people_ground(P.pos.x, P.pos.z); P.pos.y = in_pit(xz(P.pos)) ? std::max(y, g.pit_y + g.pit_slab) : y; };
    int driven = -1;
    for (int i = 0; i < race::kCars; ++i) {
        RaceCar& c = g.car[size_t(i)];
        if (c.J == jeep_ && jeep_->driving) driven = i;
        const glm::vec3 p(JS(c).st.body[3]);
        race_track::Near nr;
        c.on_line = race_track::nearest(T, p.x, p.z, 80.0f, nr);
        if (c.on_line) { c.s = nr.s; c.d = nr.d; }
    }
    auto on_slot = [&](const RaceCar& c) {
        if (c.slot < 0) return false;
        const glm::mat3 R(JS(c).st.body);
        return glm::distance(xz(glm::vec3(JS(c).st.body[3])), xz(g.slots[size_t(c.slot)].p)) < 1.5f && R[1].y > 0.9f;
    };
    auto wrecked = [&](const RaceCar& c) {
        const glm::mat3 R(JS(c).st.body);
        bool bad = R[1].y < 0.35f || car_engine_health(JS(c)) < 0.08f || !c.on_line || std::abs(c.d) > race_track::half_width(T) + 6.0f;
        if (cdmg_) if (auto it = cdmg_->cars.find(c.J); it != cdmg_->cars.end() && it->second) bad = bad || it->second->st.burn > 0.05f || it->second->st.exploded || (it->second->st.lost >> car_damage::kWheelBit) != 0;
        return bad;
    };
    bool ready = g.g_ok && solo;
    for (const RaceCar& c : g.car) {
        // (the car the player is getting into, or has just made the physics' own: where it stands, not how)
        const bool his = c.J == jeep_ && (jeep_->driving || car_entry_busy());
        const bool ok = his ? (c.slot >= 0 && glm::distance(xz(glm::vec3(JS(c).st.body[3])), xz(g.slots[size_t(c.slot)].p)) < 3.0f) : on_slot(c);
        if (!ok && ready && g.M.phase == mg::Phase::Armed) say("not ready: car %d is %.1f m from its slot, up %.2f", int(&c - g.car.data()), c.slot >= 0 ? double(glm::distance(xz(glm::vec3(JS(c).st.body[3])), xz(g.slots[size_t(c.slot)].p))) : -1.0, double(glm::mat3(JS(c).st.body)[1].y));
        ready = ready && ok;
    }
    const bool on_foot = !jeep_->driving && jeep_ride_ < 0;

    // ---- the phases
    mg::In in;
    in.in_circle = on_foot && away < g.def.radius;
    in.nearby = away < 45.0f;
    in.ready = ready;
    in.joined = driven >= 0 && ready;
    const mg::Phase before = g.M.phase;
    if (before == mg::Phase::Countdown || before == mg::Phase::Running) {
        const bool at_wheel = driven == g.player_car;
        g.out_t = (at_wheel || car_entry_busy()) ? 0.0f : g.out_t + dt;
        in.left = g.out_t > 6.0f;
        // (gone too far from the race: the machine warns `grace` seconds, then fails it - minigame.h Def::leave)
        const glm::vec3 me = jeep_->driving ? glm::vec3(jeep_->st.body[3]) : pp;
        g.from_area = from_race_area(T, xz(me));
        in.outside = g.from_area > g.def.leave;
    }
    if (before == mg::Phase::Running) {
        const race::Progress& P = g.car[size_t(g.player_car)].prog;
        bool all_ai = true;
        for (int i = 0; i < race::kCars; ++i) if (i != g.player_car) all_ai = all_ai && g.car[size_t(i)].prog.finished;
        g.all_done_t = all_ai ? g.all_done_t + dt : 0.0f;
        if (P.finished) { in.done = true; in.place = race::place_of(g.order, g.player_car); }
        else if (g.all_done_t > 60.0f) { in.done = true; in.place = -1; }
    }
    if (before == mg::Phase::Finished) in.dismissed = driven != g.player_car && !car_entry_busy();
    if (before == mg::Phase::Resetting) { in.reset_done = true; for (const RaceCar& c : g.car) in.reset_done = in.reset_done && c.job == Job::Done; }
    // (a car left somewhere, or wrecked, with nobody racing: the crew fetches it when the player comes to the circle)
    if (before == mg::Phase::Idle && solo && g.g_ok && !ready && driven < 0 && away < 60.0f) { g.M.phase = mg::Phase::Resetting; g.M.t = 0.0f; }
    mg::Out out = g.M.phase == before ? g.M.step(in, g.def, g.cfg, dt) : mg::Out{};
    if (g.M.phase != before) { out.entered = true; say("%s -> %s (frame %d)", mg::phase_name(before), mg::phase_name(g.M.phase), int(frame_number_)); }
    if (out.warn >= 0.0f && (g.warn < 0.0f || int(std::ceil(out.warn)) != int(std::ceil(g.warn)))) say("outside the race's area: %.0f m beyond it (leave %.0f m) - %d s to come back", double(g.from_area), double(g.def.leave), int(std::ceil(out.warn)));
    g.warn = out.warn;
    if (log_on() && (g.M.phase == mg::Phase::Countdown || (g.M.phase == mg::Phase::Running && g.race_t < 6.0f)) && frame_number_ % 20 == 0)
        for (int i = 0; i < race::kCars; ++i) { const JeepState& J = JS(g.car[size_t(i)]); say("  car %d%s at (%.1f, %.1f, %.1f) up %.2f speed %.1f who %d sim %d", i, &J == jeep_ ? " (physics)" : "", double(J.st.body[3].x), double(J.st.body[3].y), double(J.st.body[3].z), double(glm::mat3(J.st.body)[1].y), double(glm::length(J.st.velocity)), g.car[size_t(i)].who, g.car[size_t(i)].sim ? 1 : 0); }
    const glm::vec3 circle3(g.circle.x, people_ground(g.circle.x, g.circle.y) + 1.5f, g.circle.y);
    auto beep = [&](float vol) { if (audio_ && world_sound_) world_sound_->play_at(ClipID::Beep, jeep_->driving ? glm::vec3(jeep_->st.body[3]) + glm::vec3(0.0f, 1.0f, 0.0f) : circle3, vol, 0.0f, 0.0f); };
    if (out.beep > 0) { g.lights = int(std::ceil(g.cfg.countdown)) - out.beep + 1; beep(0.7f); }

    auto take_wheel = [&](RaceCar& c, int who) {
        c.who = who;
        if (c.J != jeep_ || !jeep_->spawned) { JS(c).net_owner = kFakeOwner; JS(c).net_driven = true; }
        if (who >= 0 && who < kPeople) { g.people[size_t(who)].car = int(&c - g.car.data()); g.people[size_t(who)].shown = true; }
    };
    auto leave_wheel = [&](RaceCar& c) {
        if (c.who >= 0 && c.who < kPeople) {
            Person& P = g.people[size_t(c.who)];
            const glm::vec3 o = glm::vec3(JS(c).st.body * glm::vec4(JS(c).exit_left, 1.0f));
            P.car = -1; P.pos = o; P.pose = npc::Pose::Stand; P.shown = true;
        }
        c.who = -1;
        if (c.sim && !(c.J == jeep_ && jeep_->spawned)) { JeepState& J = JS(c); J.body_prev = J.st.body; jeep_place(J, J.st, 0.0f); }      // (standing from now on: drawn as standing - no motion left in its last frame's parts)
        c.sim.reset();
        if (JS(c).net_owner == kFakeOwner) { JS(c).net_owner = 0; JS(c).net_driven = false; }
    };
    auto start_reset = [&]() {
        for (RaceCar& c : g.car) {
            if (c.job != Job::None) continue;            // (on its cool-down lap, or back already)
            c.job_t = c.wait_t = 0.0f;
            if (on_slot(c) && glm::length(JS(c).st.velocity) < 0.5f) { c.job = Job::Check; if (c.who >= 0 && c.who < kPeople) leave_wheel(c); c.who = -1; continue; }
            c.slot = -1;
            c.job = (c.who >= 0 && c.who < kPeople) ? Job::Home : Job::Fetch;
            c.drv.put_back(0.0f);
        }
        for (int k = 0; k < kCrew; ++k) g.people[size_t(kRacers + k)].task = -1;
        say("the crew resets the cars: %s %s %s %s", job_name(g.car[0].job), job_name(g.car[1].job), job_name(g.car[2].job), job_name(g.car[3].job));
    };

    if (out.entered) switch (g.M.phase) {
    case mg::Phase::Countdown: {
        g.player_car = driven; g.out_t = 0.0f; g.have_result = false; g.lights = 1;
        int r = 0;
        for (int i = 0; i < race::kCars; ++i) {
            RaceCar& c = g.car[size_t(i)];
            c.prog = race::Progress{}; c.drv = race::Driver{}; c.job = Job::None; c.out = race::DriverOut{}; c.out.brake = 1.0f;
            if (i == driven) { c.who = 100; c.tune = 3; continue; }
            c.tune = r; c.who = -1;
            g.people[size_t(r)].task = i;            // (the driver walks to it: below)
            ++r;
        }
        g.auto_drv = race::Driver{};
        say("the player sits in car %d: the count begins", driven);
        break;
    }
    case mg::Phase::Running:
        g.race_t = 0.0f; g.go_t = 0.0f; g.all_done_t = 0.0f; g.flip_t = 0.0f; g.lights = 99; beep(1.0f);
        for (RaceCar& c : g.car) c.slot = -1;        // (the grid is given out anew as they come back)
        say("GO");
        break;
    case mg::Phase::Finished: {
        g.have_result = true; g.result = g.order;
        for (int i = 0; i < race::kCars; ++i) { const race::Progress& P = g.car[size_t(i)].prog; g.res_fin[size_t(i)] = P.finished; g.res_time[size_t(i)] = P.finish_t; g.res_best[size_t(i)] = P.best_lap; }
        if (out.pay > 0) { g.cash += out.pay; g.pay_t = 6.0f; }
        log::infof("[race] THE RESULT: the player %s, wins %s (cash %s)", g.M.place >= 0 ? race::place_name(g.M.place) : "did not finish", mg::cash_text(out.pay).c_str(), mg::cash_text(g.cash).c_str());
        for (int k = 0; k < race::kCars; ++k) {
            const int i = g.order[size_t(k)]; const race::Progress& P = g.car[size_t(i)].prog;
            log::infof("[race]   %s %-6s %s  laps %d  best %s  put back %d x", race::place_name(k), who_name(i), P.finished ? race::time_text(P.finish_t).c_str() : "still out", P.lap, race::time_text(P.best_lap).c_str(), P.resets);
        }
        break;
    }
    case mg::Phase::Resetting:
        if (out.failed) { g.fail_t = 7.0f; g.toast_t = 0.0f; log::infof("[race] FAILED: the player left the race's area (%.0f m beyond it for %.0f s)", double(g.from_area), double(g.def.grace)); }
        else if (out.aborted) { toast("RACE ABANDONED", 4.0f); say("abandoned"); }
        for (int r = 0; r < kRacers; ++r) g.people[size_t(r)].task = -1;
        start_reset();
        break;
    case mg::Phase::Idle:
        for (RaceCar& c : g.car) { c.job = Job::None; c.who = -1; }
        g.player_car = -1;
        say("ready for a new race");
        break;
    default: break;
    }
    g.hold_t = std::max(0.0f, g.hold_t - dt);
    g.toast_t = std::max(0.0f, g.toast_t - dt); g.pay_t = std::max(0.0f, g.pay_t - dt); g.fail_t = std::max(0.0f, g.fail_t - dt);
    if (g.M.phase == mg::Phase::Running) { g.race_t += dt; g.go_t += dt; }
    const bool racing = g.M.phase == mg::Phase::Running || g.M.phase == mg::Phase::Finished;

    // ---- THE DRIVERS before the start: to the grid when the circle is armed, into the cars during the count
    for (int r = 0; r < kRacers; ++r) {
        Person& P = g.people[size_t(r)];
        if (P.car >= 0) continue;
        if (g.M.phase == mg::Phase::Countdown && P.task >= 0) {
            RaceCar& c = g.car[size_t(P.task)];
            const glm::vec2 door = xz(glm::vec3(JS(c).st.body * glm::vec4(JS(c).exit_left, 1.0f)));
            if (go(P, door, 3.2f, dt) || g.M.count_left < 0.8f) { take_wheel(c, r); P.task = -1; }
        } else if (g.M.phase == mg::Phase::Armed) {
            const glm::vec2 f = dir_of(g.slots[1].yaw), rt(-f.y, f.x);
            if (go(P, xz(g.slots[1].p) + rt * 3.3f - f * (2.0f + 2.2f * float(r)), 1.6f, dt)) P.yaw = turn_to(P.yaw, yaw_of(-rt), 4.0f * dt);
        } else if (go(P, P.home, 1.6f, dt)) P.yaw = turn_to(P.yaw, P.home_yaw, 4.0f * dt);
        place_p(P);
    }

    // ---- THE CARS: what each one's driver wants, and the ones with their own physics stepped
    g.order = race::places({ g.car[0].prog, g.car[1].prog, g.car[2].prog, g.car[3].prog }, g.C);
    if (g.M.phase == mg::Phase::Finished) {        // (the board follows the ones still out)
        g.result = g.order;
        for (int i = 0; i < race::kCars; ++i) { const race::Progress& P = g.car[size_t(i)].prog; g.res_fin[size_t(i)] = P.finished; g.res_time[size_t(i)] = P.finish_t; g.res_best[size_t(i)] = P.best_lap; }
    }
    std::array<race::Solid, race::kCars> solid;
    std::array<race::Other, race::kCars> where;
    for (int i = 0; i < race::kCars; ++i) {
        const RaceCar& c = g.car[size_t(i)];
        solid[size_t(i)] = solid_of(JS(c), uint32_t(i));
        where[size_t(i)] = { c.s, c.on_line ? c.d : 99.0f, glm::length(glm::vec2(JS(c).st.velocity.x, JS(c).st.velocity.z)) };
    }
    const float hw = race_track::half_width(T);
    auto put_on_track = [&](RaceCar& c, float s, float d, const char* why) {
        glm::vec2 dir; glm::vec3 p = race_track::at(T, s, &dir);
        d = std::clamp(d, -(hw - 1.6f), hw - 1.6f);
        p.x += -dir.y * d; p.z += dir.x * d;
        // (not into another car: further back until there is room)
        for (int tries = 0; tries < 12; ++tries) {
            bool clear = true;
            for (const RaceCar& o : g.car) if (&o != &c && glm::distance(xz(glm::vec3(JS(o).st.body[3])), xz(p)) < 6.5f) clear = false;
            if (clear) break;
            s = race::wrap(s - 7.0f, T.length); p = race_track::at(T, s, &dir); p.x += -dir.y * d; p.z += dir.x * d;
        }
        const float yaw = yaw_of(dir);
        if (c.J == jeep_ && jeep_->spawned) { p.y = car_ground(p.x, p.z) + 0.35f; physics_->vehicle_teleport(p, -yaw); }
        else if (c.sim) { p.y = g.G.at(p.x, p.z) + 0.25f; c.sim->teleport(glm::rotate(glm::translate(glm::mat4(1.0f), p), -yaw, glm::vec3(0, 1, 0))); c.jumped = true; }
        else car_settle(JS(c), glm::vec3(p.x, 0.0f, p.z), -yaw);
        ++c.prog.resets;
        say("%s put back on the track at %.0f m (%s)", who_name(int(&c - g.car.data())), double(race::wrap(s - g.C.start_s, T.length)), why);
    };
    for (int i = 0; i < race::kCars; ++i) {
        RaceCar& c = g.car[size_t(i)];
        JeepState& J = JS(c);
        const bool phys = &J == jeep_ && J.spawned;
        const bool player = &J == jeep_ && J.driving;
        if (player && c.who != 100 && c.who >= 0) leave_wheel(c);        // (the player took a car somebody of the crew sat in)
        // the player's race: laps, and back on his wheels when he lies on his roof
        if (i == g.player_car && g.M.phase == mg::Phase::Running) {
            if (race::advance(c.prog, g.C, c.s, c.d, c.on_line, dt, g.def.laps)) {
                say("YOU: lap %d in %s%s", c.prog.lap, race::time_text(c.prog.last_lap).c_str(), c.prog.finished ? " - finished" : "");
                toast(c.prog.finished ? "FINISH" : c.prog.lap == g.def.laps - 1 ? "FINAL LAP" : ("LAP " + std::to_string(c.prog.lap + 1)), 2.5f);
            }
            const glm::mat3 R(J.st.body);
            g.flip_t = (player && R[1].y < 0.35f) ? g.flip_t + dt : 0.0f;
            if (g.flip_t > 4.0f) { g.flip_t = 0.0f; put_on_track(c, race::wrap(c.s - 6.0f, T.length), c.d, "on its roof"); g.hold_t = 2.0f; toast("BACK ON TRACK", 2.0f); }
            if (player && test_mode() && g.test_stage != 5) {
                std::vector<race::Other> others;
                for (int j = 0; j < race::kCars; ++j) if (j != i) others.push_back(where[size_t(j)]);
                static const race::DriverTune you{ "YOU", 0.560f, 0.40f, 0.2f, 0.4f, { 1.0f, 1.0f, 1.0f } };
                c.out = race::drive(g.auto_drv, T, you, in_of(J), others, kDirtGrip * kGravity, 1.0f, dt);
                if (g.auto_drv.wants_reset) { put_on_track(c, race::put_back_s(g.auto_drv, T), 0.0f, "the autopilot asked"); g.auto_drv.put_back(0.0f); g.hold_t = 2.0f; }
            }
        }
        if (c.who < 0 || c.who >= kPeople) continue;
        // ---- somebody of this file has the wheel
        if (phys && c.sim) c.sim.reset();
        if (!phys && !c.sim && g.g_ok) {
            cage_car::Params P;
            P.d = J.tune; P.nodes = J.tune.cage_nodes; P.beams = J.tune.cage_beams; P.chassis_k = J.tune.chassis_k; P.chassis_damp = J.tune.chassis_damp;
            glm::vec3 p(J.st.body[3]); const glm::vec3 f = -glm::vec3(J.st.body[2]);
            p.y = g.G.at(p.x, p.z) + 0.25f;
            c.sim = std::make_unique<cage_car::Car>();
            c.sim->init(P, glm::rotate(glm::translate(glm::mat4(1.0f), p), -yaw_of(glm::vec2(f.x, f.z)), glm::vec3(0, 1, 0)));
            const float grip[4] = { kDirtGrip, kDirtGrip, kDirtGrip, kDirtGrip }, drag[4] = { kDirtDrag, kDirtDrag, kDirtDrag, kDirtDrag };
            c.sim->set_surface(grip, drag);
            c.acc = 0.0f; c.jumped = true;
            J.net_owner = kFakeOwner; J.net_driven = true;
        }
        if (!phys && !c.sim) continue;
        std::vector<race::Other> others;
        std::vector<race::Solid> walls;
        for (int j = 0; j < race::kCars; ++j) if (j != i) { others.push_back(where[size_t(j)]); walls.push_back(solid[size_t(j)]); }
        const race::DriverIn din = in_of(J);
        if (g.truck.phase != 0) {        // (the crew's pickup on the track: a car as any other to them)
            race_track::Near tn;
            if (race_track::nearest(T, g.truck.pos.x, g.truck.pos.z, 30.0f, tn)) others.push_back({ tn.s, tn.d, g.truck.speed });
            race::Solid S; S.body = glm::rotate(glm::translate(glm::mat4(1.0f), g.truck.pos), -g.truck.yaw, glm::vec3(0, 1, 0)); S.lo = glm::vec3(-1.0f, 0.2f, -2.7f); S.hi = glm::vec3(1.0f, 1.8f, 2.7f);
            const glm::vec2 tv = dir_of(g.truck.yaw) * g.truck.speed; S.vel = glm::vec3(tv.x, 0.0f, tv.y); S.key = 9;
            walls.push_back(S);
        }
        const float speed = glm::length(glm::vec2(din.vel.x, din.vel.z));
        race::DriverOut o; o.brake = 1.0f; o.hand = 1.0f;
        const bool race_on = racing && g.M.phase != mg::Phase::Countdown && !c.prog.finished && c.job == Job::None;
        if (race_on) {
            // RACING. A light rubber band on the player; put back with time lost when it asks.
            const float lead = c.prog.score(g.C) - g.car[size_t(g.player_car)].prog.score(g.C);
            o = race::drive(c.drv, T, race::driver_tune(c.tune), din, others, kDirtGrip * kGravity, race::rubber_band(lead), dt);
            if (race::advance(c.prog, g.C, c.s, c.d, c.on_line, dt, g.def.laps)) {
                say("%s: lap %d in %s%s", who_name(i), c.prog.lap, race::time_text(c.prog.last_lap).c_str(), c.prog.finished ? " - finished" : "");
                if (c.prog.finished) { c.job = Job::Home; c.slot = -1; }      // (its cool-down lap, round to the grid)
            }
        } else if (c.job == Job::Home || c.job == Job::Dock) {
            if (c.job == Job::Home) {
                static const race::DriverTune easy{ "CREW", 0.50f, 0.36f, 0.0f, 0.2f, { 1.0f, 1.0f, 1.0f } };
                o = race::drive(c.drv, T, c.who < kRacers ? race::driver_tune(c.tune) : easy, din, others, kDirtGrip * kGravity, 0.86f, dt);
                // (the grid ahead: the first free slot is this car's - who comes first stands in front)
                bool used[race::kCars]{};
                for (const RaceCar& q : g.car) if (q.slot >= 0) used[q.slot] = true;
                int want = 0; while (want < race::kCars - 1 && used[want]) ++want;
                const float ahead = race::wrap(g.slot_s[want] - c.s, T.length);
                if (c.on_line && ahead < 32.0f && ahead > 4.0f && !c.drv.wants_reset) { c.slot = want; c.job = Job::Dock; c.wait_t = 0.0f; say("%s's car comes in to slot %d", who_name(i), want + 1); }
            }
            if (c.job == Job::Dock) {
                float ahead = race::wrap(g.slot_s[c.slot] - c.s, T.length);
                if (ahead > 0.5f * T.length) ahead -= T.length;
                o = dock(c, din, ahead);
                // (somebody or something in the way: wait)
                bool blocked = false;
                auto in_way = [&](glm::vec2 q) { const glm::vec2 rel = q - glm::vec2(din.pos.x, din.pos.z); const float a = glm::dot(rel, glm::vec2(din.fwd.x, din.fwd.z)), b = glm::dot(rel, glm::vec2(din.right.x, din.right.z)); return a > 1.5f && a < 7.5f + speed && std::abs(b) < 2.1f; };
                for (int j = 0; j < race::kCars; ++j) if (j != i && in_way(xz(glm::vec3(JS(g.car[size_t(j)]).st.body[3])))) blocked = true;
                if (on_foot && in_way(xz(pp))) blocked = true;
                if (blocked) { o = race::DriverOut{}; o.brake = 1.0f; c.wait_t += dt; }
                const bool open = [&] { for (int j = 0; j < race::kCars; ++j) if (j != i && glm::distance(xz(glm::vec3(JS(g.car[size_t(j)]).st.body[3])), xz(g.slots[size_t(c.slot)].p)) < 4.6f) return false; return !(on_foot && glm::distance(xz(pp), xz(g.slots[size_t(c.slot)].p)) < 3.0f); }();
                if (ahead < 0.45f) { o = race::DriverOut{}; o.brake = 1.0f; o.hand = 1.0f; }
                if (open && ((ahead < 0.45f && speed < 0.4f) || c.wait_t > 8.0f || ahead < -3.0f)) {
                    // ON ITS SLOT: set straight by the crew (a step of under a metre when it drove in; `wait_t`: lifted in)
                    const float miss = glm::distance(xz(din.pos), xz(g.slots[size_t(c.slot)].p));
                    const glm::vec3 sp = g.slots[size_t(c.slot)].p;
                    const float yaw = g.slots[size_t(c.slot)].yaw;
                    say("%s's car on slot %d (set straight over %.1f m%s)", who_name(i), c.slot + 1, double(miss), c.wait_t > 8.0f ? ", lifted in: its way was shut" : "");
                    const int who = c.who;
                    leave_wheel(c);
                    if (phys) { physics_->vehicle_teleport(glm::vec3(sp.x, car_ground(sp.x, sp.z) + 0.3f, sp.z), -yaw); physics_->vehicle_input(0.0f, 0.0f, 1.0f, 1.0f, dt, 0.0f); }
                    else car_settle(J, glm::vec3(sp.x, 0.0f, sp.z), -yaw);
                    if (who >= kRacers) { g.people[size_t(who)].task = i; }      // (the mechanic who brought it looks it over)
                    c.job = Job::Check; c.job_t = 0.0f;
                    continue;
                }
            }
            if (c.drv.wants_reset || (c.sim && car_engine_health(J) < 0.08f)) {
                if (car_engine_health(J) < 0.5f) car_damage_reset(J);
                put_on_track(c, race::put_back_s(c.drv, T), 0.0f, "stuck on its way back");
                c.drv.put_back(1.0f); if (c.job == Job::Dock) { c.job = Job::Home; c.slot = -1; }
                continue;
            }
        }
        if (race_on && (c.drv.wants_reset || car_engine_health(J) < 0.08f)) {
            // (a flying repair: the engine as new, six seconds lost instead of two)
            const bool dead = car_engine_health(J) < 0.08f;
            if (dead) car_damage_reset(J);
            put_on_track(c, race::put_back_s(c.drv, T), 0.0f, dead ? "its engine was dead: mended" : c.drv.flip_t > 3.0f ? "on its roof" : "off the track or stuck");
            c.drv.put_back(dead ? 6.0f : 2.0f);
            continue;
        }
        c.out = o;
        if (phys) continue;            // (minigame_drive hands it to the physics next frame)
        // ITS OWN PHYSICS
        const PhysicsWorld::VehicleState prev = J.st;
        c.acc = std::min(c.acc + dt, 8.0f * kStep);
        race::CarWorld W; W.G = &g.G; W.solids = walls.data(); W.n_solids = walls.size(); W.dt = kStep;
        while (c.acc >= kStep) {
            c.acc -= kStep;
            c.sim->input(o.throttle, o.steer, o.brake, o.hand, std::max(o.throttle, 0.0f));
            c.sim->step(kStep, W);
        }
        if (!c.sim->finite()) { say("%s's car: its physics blew up - set back", who_name(i)); c.sim.reset(); put_on_track(c, c.s, 0.0f, "physics"); continue; }
        const cage_car::Car& K = *c.sim;
        J.st.body = K.pose(); J.st.velocity = K.velocity(); J.st.angular_velocity = K.angular_velocity();
        for (int w = 0; w < 4; ++w) { const auto& Wh = K.wheel(w); J.st.wheel[w] = Wh.xf; J.st.wheel_contact[w] = Wh.contact; J.st.wheel_spin[w] = Wh.spin; J.st.wheel_slip[w] = Wh.slip; J.st.suspension[w] = Wh.len; }
        J.st.steer = K.steer(); J.st.rpm = K.rpm(); J.st.gear = K.gear(); J.st.shifting = K.shifting(); J.st.active = true; J.st.flex = K.flex();
        J.posed = true; J.brake_in = o.brake;
        // WHERE IT WAS DRAWN LAST FRAME (2026-12-08, the owner: "AI of dirt cars are ghosting, especially in the
        // beginning"): the parts' motion is drawn from body_prev to body (castle_mesh.cpp prev_mvp: the motion vectors
        // the upscaler and frame generation follow). Nothing set it for these cars - it stayed where car_settle had put
        // the car on the grid, so every frame of the race said "it came here from its slot": the history was fetched
        // from the grid and the cars were smeared and doubled, the worst near the start. Last frame's pose, as the
        // shoved cars do (jeep.cpp cars_collide); none across a jump (made, put back on the track).
        J.body_prev = c.jumped ? J.st.body : prev.body;
        jeep_place(J, c.jumped ? J.st : prev, dt);
        if (log_on() && g.M.phase == mg::Phase::Running && g.race_t < 8.0f && frame_number_ % 30 == 0)
            say("  %s's car drawn moving %.2f m this frame at %.1f m/s (its step: %.2f m)", who_name(i), double(glm::distance(glm::vec3(J.st.body[3]), glm::vec3(J.body_prev[3]))), double(glm::length(J.st.velocity)), double(glm::length(J.st.velocity) * dt));
        c.jumped = false;
        // (blows dent it as they dent the player's)
        // (one crash, one blow: the hardest fresh contact of the frame, and none for half a second after it)
        c.hit_cool = std::max(0.0f, c.hit_cool - dt);
        const cage_car::Hit* worst = nullptr;
        for (cage_car::Hit& h : c.sim->hits()) { if (h.fresh && h.other != 0 && h.closing > 3.5f && (!worst || h.closing > worst->closing)) worst = &h; }
        if (cdmg_ && worst && c.hit_cool <= 0.0f) { cdmg_->hit(J, worst->point, worst->normal, worst->closing, worst->slide, "a race car"); c.hit_cool = 0.5f; }
        for (cage_car::Hit& h : c.sim->hits()) h.fresh = false;
    }

    // ---- THE CREW: fetch what has no driver, look every car over on its slot
    const bool resetting = g.M.phase == mg::Phase::Resetting;
    auto free_crew = [&]() { int best = -1; for (int k = 0; k < kCrew; ++k) { const Person& P = g.people[size_t(kRacers + k)]; if (P.task < 0 && P.car < 0) { best = kRacers + k; break; } } return best; };
    for (int i = 0; i < race::kCars && (resetting || racing); ++i) {
        RaceCar& c = g.car[size_t(i)];
        JeepState& J = JS(c);
        const glm::vec3 cp(J.st.body[3]);
        if (&J == jeep_ && J.driving) { if (c.job == Job::Fix || c.job == Job::Fetch) { for (Person& P : g.people) if (P.task == i) P.task = -1; c.job = Job::Fetch; } continue; }      // (the player sits in it: they wait)
        int who = -1;
        for (int k = kRacers; k < kPeople; ++k) if (g.people[size_t(k)].task == i) who = k;
        if ((c.job == Job::Home || c.job == Job::Dock) && c.who < 0) { c.job = Job::Fetch; c.slot = -1; c.job_t = 0.0f; }      // (its driver was put out of it)
        if (c.job == Job::Fetch && resetting) {
            if (who < 0) {
                who = free_crew();
                if (who < 0 || g.truck.phase != 0) continue;
                g.people[size_t(who)].task = i;
                const float dist = glm::distance(xz(g.people[size_t(who)].pos), xz(cp));
                say("a mechanic goes for %s's car, %.0f m away%s%s", who_name(i), double(dist), dist > 90.0f ? " - in the pickup" : " - on foot", wrecked(c) ? " (a wreck)" : "");
                if (dist > 90.0f && c.on_line && std::abs(c.d) < 250.0f) {
                    // the pickup: out of the pit lane, round the track to it, and on round to the pit
                    Pickup& K = g.truck;
                    K.path.clear(); K.seg = 0; K.crew = who; K.car = i; K.phase = 1; K.wait = 0.0f;
                    K.path.push_back(xz(K.pos));
                    race_track::Near n0;
                    if (const int ih = lane_index(T, xz(K.pos)); ih >= 0) {
                        // (down the pit lane to its exit, onto the track there - 2026-12-07)
                        for (size_t q = size_t(ih) + 1; q < T.pit_line.size(); ++q) K.path.push_back(glm::vec2(T.pit_line[q].x, T.pit_line[q].z));
                        n0.s = race_track::pit_exit_s(T) - 6.0f;
                    } else {
                        if (const RaceGame::Spot* s = spot("lane_out")) K.path.push_back(s->p);
                        race_track::nearest(T, K.path.back().x, K.path.back().y, 80.0f, n0);
                    }
                    const float span = race::wrap(c.s - 10.0f - (n0.s + 12.0f), T.length);
                    for (float a = 0.0f; a <= span; a += 6.0f) { const glm::vec3 q = race_track::at(T, n0.s + 12.0f + a, nullptr); K.path.push_back(xz(q)); }
                    g.people[size_t(who)].shown = false;
                }
                continue;
            }
            Person& P = g.people[size_t(who)];
            const glm::vec2 by = xz(glm::vec3(J.st.body * glm::vec4(J.exit_left, 1.0f)));
            if (g.truck.phase == 1 && g.truck.crew == who) continue;        // (on his way in the pickup)
            if (!c.on_line || std::abs(c.d) > 250.0f) {
                // (too far off for anybody to walk: brought back on the truck, out of sight - set down behind the grid)
                c.job_t += dt;
                if (c.job_t > 12.0f) { car_damage_reset(J); put_on_track(c, race::wrap(g.slot_s[3] - 45.0f, T.length), 0.0f, "brought back from a long way off"); P.pos = glm::vec3(J.st.body[3]); c.job = Job::Fix; c.job_t = 99.0f; }
                continue;
            }
            if (go(P, by, 3.2f, dt)) { c.job = Job::Fix; c.job_t = 0.0f; }
            place_p(P);
        } else if (c.job == Job::Fix && who >= 0) {
            Person& P = g.people[size_t(who)];
            const bool bad = wrecked(c);
            if (c.job_t < 1.0f && bad && c.job_t + dt >= 1.0f) say("%s's car is a wreck: mended where it lies", who_name(i));
            c.job_t += dt;
            P.pose = npc::Pose::Work; P.yaw = turn_to(P.yaw, yaw_of(xz(cp) - xz(P.pos)), 5.0f * dt); P.shown = true; place_p(P);
            if (c.job_t > (bad ? 5.0f : 1.2f)) {
                if (bad) { car_damage_reset(J); put_on_track(c, c.on_line ? c.s : g.slot_s[3] - 45.0f, c.on_line ? c.d : 0.0f, "righted and mended by the crew"); --c.prog.resets; }
                take_wheel(c, who); P.task = -1; c.drv = race::Driver{}; c.slot = -1; c.job = Job::Home;
                say("a mechanic takes %s's car back to the grid", who_name(i));
            }
        } else if (c.job == Job::Check) {
            if (who < 0) { who = free_crew(); if (who < 0) continue; g.people[size_t(who)].task = i; }
            Person& P = g.people[size_t(who)];
            float hx, z0, z1; J.body_box(hx, z0, z1);
            const glm::vec2 at = xz(glm::vec3(J.st.body * glm::vec4(-hx - 0.55f, 0.0f, z0 * 0.55f, 1.0f)));
            if (!go(P, at, 3.0f, dt)) { place_p(P); continue; }
            const float need = car_engine_health(J) < 0.97f ? 6.0f : 2.5f;
            if (c.job_t == 0.0f) say("a mechanic looks over %s's car on slot %d (%.0f s)", who_name(i), c.slot + 1, double(need));
            c.job_t += dt;
            P.pose = npc::Pose::Work; P.yaw = turn_to(P.yaw, yaw_of(xz(cp) - xz(P.pos)), 5.0f * dt); place_p(P);
            if (c.job_t > need) { car_damage_reset(J); c.job = Job::Done; P.task = -1; P.pose = npc::Pose::Stand; }
        }
    }
    if (log_on() && resetting && frame_number_ % 300 == 0)
        for (int i = 0; i < race::kCars; ++i) { const RaceCar& c = g.car[size_t(i)]; if (c.job != Job::Done) say("  %s's car: %s, who %d, at %.0f m of the lap, %.1f m off the line, %.1f m/s, throttle %.1f brake %.1f%s", who_name(i), job_name(c.job), c.who, double(g.C.rel(c.s)), double(c.d), double(glm::length(JS(c).st.velocity)), double(c.out.throttle), double(c.out.brake), c.J == jeep_ ? " (physics)" : ""); }
    // (the mechanics with nothing to do: back to the pit)
    for (int k = kRacers; k < kPeople; ++k) {
        Person& P = g.people[size_t(k)];
        if (P.car >= 0 || P.task >= 0 || !P.shown) continue;
        if (go(P, P.home, 1.6f, dt)) P.yaw = turn_to(P.yaw, P.home_yaw, 4.0f * dt);
        place_p(P);
    }
    // THE PICKUP
    {
        Pickup& K = g.truck;
        if (K.phase != 0 && K.seg + 1 < K.path.size()) {
            const glm::vec2 to = K.path[K.seg + 1] - xz(K.pos);
            const float L = glm::length(to);
            bool blocked = on_foot && glm::distance(xz(pp), xz(K.pos)) < 7.0f && glm::dot(xz(pp) - xz(K.pos), dir_of(K.yaw)) > 0.0f;
            for (const RaceCar& c : g.car) { const glm::vec2 rel = xz(glm::vec3(JS(c).st.body[3])) - xz(K.pos); const float a = glm::dot(rel, dir_of(K.yaw)); if (a > 0.0f && a < 9.0f && glm::length(rel - dir_of(K.yaw) * a) < 2.6f && int(&c - g.car.data()) != K.car) blocked = true; }
            K.speed = blocked ? 0.0f : std::min(K.speed + 5.0f * dt, 14.0f);
            if (L < 0.5f) ++K.seg;
            else { K.pos.x += to.x / L * std::min(L, K.speed * dt); K.pos.z += to.y / L * std::min(L, K.speed * dt); K.yaw = turn_to(K.yaw, yaw_of(to / L), 1.8f * dt); }
        } else if (K.phase == 1) {
            // there: the mechanic gets out beside it, the pickup goes on round to the pit
            Person& P = g.people[size_t(K.crew)];
            const glm::vec2 r(-dir_of(K.yaw).y, dir_of(K.yaw).x);
            P.pos = K.pos + glm::vec3(-r.x * 1.6f, 0.0f, -r.y * 1.6f); P.shown = true; place_p(P);
            race_track::Near n0; race_track::nearest(T, K.pos.x, K.pos.z, 80.0f, n0);
            race_track::Near n1; glm::vec2 in = K.home;
            const int ih = lane_index(T, K.home);
            if (ih >= 0) n1.s = race_track::pit_entry_s(T) + 4.0f;      // (round to the pit lane's entry, down the lane to the pit - 2026-12-07)
            else {
                if (const RaceGame::Spot* s = spot("lane_in")) in = s->p;
                race_track::nearest(T, in.x, in.y, 80.0f, n1);
            }
            K.path.clear(); K.seg = 0; K.path.push_back(xz(K.pos));
            const float span = race::wrap(n1.s - (n0.s + 16.0f), T.length);
            const float side = g.car[size_t(K.car)].d > 0.0f ? -2.6f : 2.6f;      // (round the car it came for)
            for (float a = 0.0f; a <= span; a += 6.0f) { glm::vec2 ad; const glm::vec3 q = race_track::at(T, n0.s + 16.0f + a, &ad); K.path.push_back(xz(q) + glm::vec2(-ad.y, ad.x) * (a < 30.0f ? side : 0.0f)); }
            if (ih >= 0) for (int q = 2; q <= ih; ++q) K.path.push_back(glm::vec2(T.pit_line[size_t(q)].x, T.pit_line[size_t(q)].z));
            else K.path.push_back(in);
            K.path.push_back(K.home);
            K.phase = 2; K.speed = 0.0f;
        } else if (K.phase == 2) { K.phase = 0; K.speed = 0.0f; K.yaw = K.home_yaw; }
        const float y = car_ground(K.pos.x, K.pos.z);
        K.pos.y = in_pit(xz(K.pos)) ? std::max(y, g.pit_y + g.pit_slab) : y;
    }

    // ---- a test's run (VIBE_TEST_RACE)
    if (const char* tm = test_mode()) {
        g.test_t += dt;
        const std::string mode = tm;
        auto shot = [&](int k, const char* name) { if (!g.test_shot[k]) { g.test_shot[k] = true; pending_screenshot_path_ = std::string("build/trshot/race_shot_") + name + ".png"; say("picture %s", pending_screenshot_path_.c_str()); } };
        if (g.test_stage == 0 && g.test_t > 6.0f && g.g_ok && g.cars_found) {
            player_.position = glm::vec3(g.circle.x, people_ground(g.circle.x, g.circle.y) + 1.0f, g.circle.y); player_.velocity = glm::vec3(0.0f);
            g.test_stage = 1; g.test_t = 0.0f;
        } else if (g.test_stage == 1 && g.test_t > 3.0f && mode != "armed" && g.M.phase == mg::Phase::Armed) {
            // (to the car's door, and in two seconds later: the ground under a car is made ready as somebody comes up to it)
            const JeepState& J = JS(g.car[2]);
            const glm::vec3 door = glm::vec3(J.st.body * glm::vec4(J.exit_left * glm::vec3(1.25f, 1.0f, 1.0f), 1.0f));
            player_.position = glm::vec3(door.x, people_ground(door.x, door.z) + 1.0f, door.z); player_.velocity = glm::vec3(0.0f);
            g.test_stage = 10; g.test_t = 0.0f;
        } else if (g.test_stage == 10 && g.test_t > 2.0f) {
            g.test_use = true;
            g.test_stage = 2; g.test_t = 0.0f;
        } else if (g.test_stage == 2) {
            if (g.M.phase == mg::Phase::Countdown && g.M.count_left < 2.4f) shot(0, "count");
            if (g.M.phase == mg::Phase::Running && g.race_t > 1.6f) shot(4, "start");      // (the cars just off the grid: where they were drawn smeared - 2026-12-08)
            if (g.M.phase == mg::Phase::Running && g.race_t > 30.0f) shot(1, "mid");
            if (mode == "wreck" && g.M.phase == mg::Phase::Running && g.race_t > 25.0f) {
                RaceCar& c = g.car[size_t(g.player_car)];
                glm::vec2 dir; glm::vec3 p = race_track::at(T, c.s, &dir);
                p.x += -dir.y * (hw + 4.0f); p.z += dir.x * (hw + 4.0f); p.y = car_ground(p.x, p.z) + 1.6f;
                physics_->vehicle_teleport(p, -yaw_of(dir) + 0.6f, 3.0f);
                g.test_use = true;
                say("the test: the player's car thrown on its roof beside the track, the player out");
                g.test_stage = 3; g.test_t = 0.0f;
            }
            if (mode == "leave" && g.M.phase == mg::Phase::Running && g.race_t > 4.0f) {
                // (2026-12-08) the player's car set down well outside the race's area, and left standing there
                RaceCar& c = g.car[size_t(g.player_car)];
                glm::vec2 dir; glm::vec3 p = race_track::at(T, c.s, &dir);
                const float out_m = hw + g.def.leave + 40.0f;
                p.x += dir.y * out_m; p.z -= dir.x * out_m; p.y = car_ground(p.x, p.z) + 0.4f;
                physics_->vehicle_teleport(p, -yaw_of(dir));
                say("the test: the player's car set down %.0f m beside the track, outside the race's area (%.0f m from it)", double(out_m), double(from_race_area(T, xz(p))));
                g.test_stage = 5; g.test_t = 0.0f;
            }
            if (g.M.phase == mg::Phase::Finished && g.M.t > 2.0f) shot(2, "results");
            if (g.M.phase == mg::Phase::Finished && g.M.t > 5.0f && jeep_->driving && mode != "results") { g.test_use = true; g.test_stage = 3; g.test_t = 0.0f; }
        } else if (g.test_stage == 5) {
            if (g.warn > 0.0f && g.warn < 6.0f) shot(5, "leave_warn");
            if (g.fail_t > 0.0f && g.fail_t < 6.0f) shot(6, "leave_failed");
            if (g.M.phase == mg::Phase::Resetting && g.test_t > 25.0f && jeep_->driving) { g.test_use = true; g.test_stage = 3; g.test_t = 0.0f; }      // (out: the crew fetches it)
        } else if (g.test_stage == 3) {
            bool work = false; for (const Person& P : g.people) work = work || (P.pose == npc::Pose::Work && P.shown);
            if (g.M.phase == mg::Phase::Resetting && work) shot(3, "crew");
            if (g.M.phase == mg::Phase::Idle) { say("the test: reset done %.0f s after the player got out", double(g.test_t)); g.test_stage = 4; }
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// THE PEOPLE AND THE PICKUP, drawn by the NPC world's renderer
void VulkanEngine::minigame_views(std::vector<npc::View>& views) {
    if (!g.usable || !g.pit || !globe::current().home) return;
    if (glm::distance(xz(player_.position), g.circle) > 1200.0f) return;
    auto JS = [](const RaceCar& c) -> JeepState& { return *static_cast<JeepState*>(c.J); };
    npc::View none;
    none.kind = npc::Kind::Person; none.hidden = true; none.car = npc::kNoCar; none.pos = kAway;
    const size_t first = std::max(views.size(), size_t(npc::kMaxViews));
    while (views.size() < first) { none.id = uint16_t(views.size()); views.push_back(none); }
    static const uint8_t looks[kPeople] = { 2, 5, 8, 1, 4, 7, 10 };
    for (int k = 0; k < kPeople; ++k) {
        const Person& P = g.people[size_t(k)];
        npc::View v;
        v.id = uint16_t(views.size()); v.kind = npc::Kind::Person; v.car = npc::kNoCar;
        v.look = uint8_t((uint8_t(npc::Dress::Worker) << 4) | looks[k]);
        v.hidden = !P.shown; v.pose = P.pose; v.pos = P.shown ? P.pos : kAway; v.yaw = P.yaw; v.speed = P.speed;
        if (k >= kRacers && P.pose == npc::Pose::Stand) v.style = uint8_t(k % 3);
        if (P.car >= 0 && g.cars_found) {
            // (at the wheel: on the driver's seat)
            const JeepState& J = JS(g.car[size_t(P.car)]);
            const glm::vec3 f = -glm::vec3(J.st.body[2]);
            v.hidden = false; v.pose = npc::Pose::Sit; v.speed = 0.0f;
            v.pos = glm::vec3(J.st.body * glm::vec4(J.hip + glm::vec3(0.0f, -0.08f, 0.0f), 1.0f)); v.yaw = yaw_of(glm::vec2(f.x, f.z));
        }
        views.push_back(v);
    }
    npc::View car;
    car.id = uint16_t(views.size()); car.kind = npc::Kind::Car;
    car.pose = g.truck.phase == 0 ? npc::Pose::Park : npc::Pose::Drive;
    car.look = npc::car_look(npc::kPickup, uint8_t(npc::kCarKinds * 2));
    car.pos = g.truck.pos; car.yaw = g.truck.yaw; car.speed = g.truck.speed; car.car = npc::kNoCar;
    views.push_back(car);
}

// THE PLAYER'S CASH (2026-12-07): the race's prizes and what is bought (the spotters' caravan: spotting.cpp) - one wallet.
long long& player_cash() { return g.cash; }

// ---------------------------------------------------------------------------------------------------------------
// THE HUD
void VulkanEngine::minigame_hud() {
    if (!g.usable || !imgui_initialized_ || state_ != State::Playing || !jeep_) return;
    static const bool no_hud = std::getenv("VIBE_SHOT_NO_HUD") != nullptr;
    if (no_hud) return;
    const float away = glm::distance(xz(player_.position), g.circle);
    if (away > 900.0f && g.cash == mg::kPocketMoney && g.warn < 0.0f && g.fail_t <= 0.0f) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float s = hud::scale(disp.y);
    ImFont* f0 = font_hud_ ? font_hud_ : ImGui::GetFont();
    ImFont* f1 = font_hud_big_ ? font_hud_big_ : f0;
    // (the look: ui/hud_style.h - white and grey on translucent panels; red / green / the mission's yellow only where they mean something)
    const ImU32 white = hud::kText, dim = hud::kSoft, mute = hud::kMute, green = hud::kGood, red = hud::kBad;
    auto size_of = [&](ImFont* f, float px, const char* t) { return f->CalcTextSizeA(px, 1e6f, 0.0f, t); };
    auto text = [&](ImFont* f, float px, ImVec2 p, ImU32 col, const char* t) { hud::text(dl, f, px, p, col, t); };
    auto centred = [&](ImFont* f, float px, float cx, float y, ImU32 col, const char* t) { return hud::text_c(dl, f, px, cx, y, col, t); };
    const mg::Phase ph = g.M.phase;
    const bool solo = !(net_ && !net_->players().empty());
    char b[160];
    // (THE CASH is the HUD's own since 2026-12-07: ui_gamehud.cpp, top right, the amount alone)
    // THE LABEL over the circle, close up only (mg::label_alpha: whole within 40 m, gone at 55 m; 2026-12-07 - it was
    // seen from 600 m). From afar the map (M) and the minimap show where the game is (ui/ui_map.cpp).
    const float label_a = mg::label_alpha(away);
    if (label_a > 0.004f && (ph == mg::Phase::Idle || ph == mg::Phase::Armed || ph == mg::Phase::Resetting) && !jeep_->driving) {
        const glm::vec3 at(g.circle.x, people_ground(g.circle.x, g.circle.y) + 3.4f, g.circle.y);
        const glm::vec4 cl = current_frame_view_.vp * glm::vec4(at, 1.0f);
        if (cl.w > 0.3f) {
            const ImVec2 sp((cl.x / cl.w * 0.5f + 0.5f) * disp.x, (cl.y / cl.w * 0.5f + 0.5f) * disp.y);
            if (sp.x > 0.0f && sp.y > 0.0f && sp.x < disp.x && sp.y < disp.y) {
                const float k = s;
                const char* sub = !solo ? "Single player only" : ph == mg::Phase::Resetting ? "Crew is resetting the cars" : ph == mg::Phase::Armed ? "Get in a car" : g.M.must_leave ? "Step out and in again to race" : "Step into the circle";
                std::snprintf(b, sizeof(b), away > 30.0f ? "%s  %.0f m" : "%s", g.def.name.c_str(), double(away));
                const ImVec2 t1 = size_of(f0, 24.0f * k, b), t2 = size_of(f0, 18.0f * k, sub);
                const float w = std::max(t1.x, t2.x) + 48.0f * k, h = t1.y + t2.y + 18.0f * k;
                hud::panel(dl, ImVec2(sp.x - 0.5f * w, sp.y - h), ImVec2(sp.x + 0.5f * w, sp.y), k, label_a);
                // (a small marker of the mission's colour on the panel's left: the same yellow as its icon on the map)
                dl->AddCircleFilled(ImVec2(sp.x - 0.5f * w + 13.0f * k, sp.y - h + 7.0f * k + 0.5f * t1.y), 4.0f * k, hud::fade(ph == mg::Phase::Resetting ? red : hud::kMission, label_a), 12);
                dl->AddLine(ImVec2(sp.x, sp.y), ImVec2(sp.x, sp.y + 10.0f * k), hud::fade(hud::kLine, label_a * 3.0f), 1.0f * k);
                hud::text_c(dl, f0, 24.0f * k, sp.x + 9.0f * k, sp.y - h + 7.0f * k, white, b, label_a);
                hud::text_c(dl, f0, 18.0f * k, sp.x + 9.0f * k, sp.y - h + 9.0f * k + t1.y, ph == mg::Phase::Resetting ? white : dim, sub, label_a);
            }
        }
    }
    const float cx = 0.5f * disp.x;
    // THE PROMPT in the circle
    if (ph == mg::Phase::Armed && solo) {
        std::snprintf(b, sizeof(b), "%s - %d laps - prize %s", g.def.note.empty() ? "Get in a car to race" : g.def.note.c_str(), g.def.laps, mg::cash_text(g.def.prize[0]).c_str());
        const ImVec2 t1 = size_of(f1, 34.0f * s, g.def.name.c_str()), t2 = size_of(f0, 22.0f * s, b);
        const float w = std::max(t1.x, t2.x) + 56.0f * s, y = disp.y * 0.68f;
        hud::panel(dl, ImVec2(cx - 0.5f * w, y), ImVec2(cx + 0.5f * w, y + t1.y + t2.y + 32.0f * s), s);
        centred(f1, 34.0f * s, cx, y + 12.0f * s, white, g.def.name.c_str());
        centred(f0, 22.0f * s, cx, y + 18.0f * s + t1.y, dim, b);
    }
    if (ph == mg::Phase::Resetting && away < 80.0f && !jeep_->driving) {
        int done = 0; for (const RaceCar& c : g.car) done += c.job == Job::Done ? 1 : 0;
        std::snprintf(b, sizeof(b), "Crew is resetting the cars  %d / %d", done, race::kCars);
        hud::message(dl, f0, s, cx, disp.y * 0.80f, b, white);
    }
    // THE LIGHTS: five, one more red each second; all green at GO
    if (ph == mg::Phase::Countdown || (ph == mg::Phase::Running && g.go_t < 1.6f)) {
        const bool go = ph == mg::Phase::Running;
        const int n = std::max(1, int(std::ceil(g.cfg.countdown)));
        const float r = 20.0f * s, gap = 14.0f * s, w = float(n) * 2.0f * r + float(n - 1) * gap, y = disp.y * 0.16f;
        hud::panel(dl, ImVec2(cx - 0.5f * w - 18.0f * s, y - r - 14.0f * s), ImVec2(cx + 0.5f * w + 18.0f * s, y + r + 14.0f * s), s, 1.0f, IM_COL32(10, 12, 16, 200));
        for (int i = 0; i < n; ++i) {
            const ImVec2 c(cx - 0.5f * w + r + float(i) * (2.0f * r + gap), y);
            const bool lit = go || i < g.lights;
            dl->AddCircleFilled(c, r, lit ? (go ? green : red) : IM_COL32(255, 255, 255, 22), 32);
            if (!lit) dl->AddCircle(c, r, hud::kLine, 32, 1.0f * s);
        }
        if (go) centred(f1, 96.0f * s, cx, y + r + 26.0f * s, green, "GO");
        else { std::snprintf(b, sizeof(b), "%d", int(std::ceil(g.M.count_left))); centred(f1, 96.0f * s, cx, y + r + 26.0f * s, white, b); }
    }
    // THE RACE: lap and times on the left, the places under them, the player's place large
    if (ph == mg::Phase::Running && g.player_car >= 0) {
        const race::Progress& P = g.car[size_t(g.player_car)].prog;
        const float x = 34.0f * s, y = 190.0f * s, w = 310.0f * s;
        hud::panel(dl, ImVec2(x, y), ImVec2(x + w, y + 286.0f * s), s);
        std::snprintf(b, sizeof(b), "LAP %d / %d", std::min(P.lap + 1, g.def.laps), g.def.laps);
        text(f1, 34.0f * s, ImVec2(x + 16.0f * s, y + 12.0f * s), white, b);
        const int place = race::place_of(g.order, g.player_car);
        const ImVec2 ps = size_of(f1, 48.0f * s, race::place_name(place));
        text(f1, 48.0f * s, ImVec2(x + w - ps.x - 16.0f * s, y + 6.0f * s), white, race::place_name(place));
        std::snprintf(b, sizeof(b), "TIME  %s", race::time_text(std::max(P.total_t, 0.001f)).c_str()); text(f0, 22.0f * s, ImVec2(x + 16.0f * s, y + 64.0f * s), white, b);
        std::snprintf(b, sizeof(b), "LAP   %s", race::time_text(std::max(P.lap_t, 0.001f)).c_str()); text(f0, 22.0f * s, ImVec2(x + 16.0f * s, y + 91.0f * s), dim, b);
        std::snprintf(b, sizeof(b), "BEST  %s", race::time_text(P.best_lap).c_str()); text(f0, 22.0f * s, ImVec2(x + 16.0f * s, y + 118.0f * s), dim, b);
        dl->AddLine(ImVec2(x + 16.0f * s, y + 148.0f * s), ImVec2(x + w - 16.0f * s, y + 148.0f * s), hud::kLine, 1.0f * s);
        const float lead = g.car[size_t(g.order[0])].prog.score(g.C);
        for (int k = 0; k < race::kCars; ++k) {
            const int i = g.order[size_t(k)];
            const bool me = i == g.player_car;
            const float ry = y + 158.0f * s + float(k) * 31.0f * s;
            if (me) dl->AddRectFilled(ImVec2(x + 8.0f * s, ry - 2.0f * s), ImVec2(x + w - 8.0f * s, ry + 27.0f * s), IM_COL32(255, 255, 255, 30), 4.0f * s);
            const glm::vec3 col = race::driver_tune(g.car[size_t(i)].tune).colour;
            dl->AddRectFilled(ImVec2(x + 14.0f * s, ry + 5.0f * s), ImVec2(x + 18.0f * s, ry + 22.0f * s), me ? white : IM_COL32(int(col.x * 255), int(col.y * 255), int(col.z * 255), 255), 1.0f * s);
            std::snprintf(b, sizeof(b), "%d  %s", k + 1, who_name(i)); text(f0, 22.0f * s, ImVec2(x + 28.0f * s, ry), me ? white : dim, b);
            const race::Progress& Q = g.car[size_t(i)].prog;
            if (Q.finished) std::snprintf(b, sizeof(b), "%s", race::time_text(Q.finish_t).c_str());
            else if (k == 0) std::snprintf(b, sizeof(b), "LAP %d", std::min(Q.lap + 1, g.def.laps));
            else std::snprintf(b, sizeof(b), "+%.0f m", double(std::max(0.0f, lead - Q.score(g.C))));
            const ImVec2 ts = size_of(f0, 22.0f * s, b);
            text(f0, 22.0f * s, ImVec2(x + w - ts.x - 16.0f * s, ry), me ? white : mute, b);
        }
        const char* warn = P.wrong_way ? "WRONG WAY" : P.missed ? "MISSED CHECKPOINT - GO BACK" : g.out_t > 1.0f ? "GET BACK IN THE CAR" : nullptr;
        if (warn && std::fmod(g.race_t, 0.8f) < 0.55f) centred(f1, 46.0f * s, cx, disp.y * 0.26f, red, warn);
    }
    // LEFT THE RACE'S AREA (2026-12-08): the warning with its count, then the FAILED board
    if (g.warn >= 0.0f && (ph == mg::Phase::Countdown || ph == mg::Phase::Running)) {
        std::snprintf(b, sizeof(b), "RETURN TO THE RACE - %d s", int(std::ceil(g.warn)));
        char sub[96]; std::snprintf(sub, sizeof(sub), "You are %.0f m from the track", double(g.from_area));
        const ImVec2 t1 = size_of(f1, 44.0f * s, b), t2 = size_of(f0, 22.0f * s, sub);
        const float w = std::max(t1.x, t2.x) + 64.0f * s, y = disp.y * 0.34f;
        hud::panel(dl, ImVec2(cx - 0.5f * w, y), ImVec2(cx + 0.5f * w, y + t1.y + t2.y + 34.0f * s), s, 1.0f, IM_COL32(10, 12, 16, 205));
        centred(f1, 44.0f * s, cx, y + 12.0f * s, std::fmod(g.warn, 1.0f) > 0.35f ? red : white, b);
        centred(f0, 22.0f * s, cx, y + 20.0f * s + t1.y, dim, sub);
    }
    if (g.fail_t > 0.0f) {
        const float a = std::min(1.0f, g.fail_t / 0.6f);
        const char* sub = "You left the race - the crew takes the cars back to the grid";
        const ImVec2 t1 = size_of(f1, 72.0f * s, "RACE FAILED"), t2 = size_of(f0, 22.0f * s, sub);
        const float w = std::max(t1.x, t2.x) + 72.0f * s, y = disp.y * 0.26f;
        hud::panel(dl, ImVec2(cx - 0.5f * w, y), ImVec2(cx + 0.5f * w, y + t1.y + t2.y + 40.0f * s), s, a, IM_COL32(10, 12, 16, 215));
        hud::text_c(dl, f1, 72.0f * s, cx, y + 14.0f * s, red, "RACE FAILED", a);
        hud::text_c(dl, f0, 22.0f * s, cx, y + 24.0f * s + t1.y, dim, sub, a);
    }
    if (g.toast_t > 0.0f && !(ph == mg::Phase::Running && g.go_t < 1.6f)) centred(f1, 56.0f * s, cx, disp.y * 0.20f, white, g.toast.c_str());
    // THE RESULTS
    if (ph == mg::Phase::Finished && g.have_result) {
        const float w = 620.0f * s, h = 392.0f * s, x = cx - 0.5f * w, y = disp.y * 0.22f;
        hud::panel(dl, ImVec2(x, y), ImVec2(x + w, y + h), s, 1.0f, IM_COL32(10, 12, 16, 205));
        const float tw = hud::spaced_w(f0, 22.0f * s, "RESULTS");
        hud::spaced(dl, f0, 22.0f * s, ImVec2(cx - 0.5f * tw, y + 22.0f * s), white, "RESULTS");
        text(f0, 18.0f * s, ImVec2(x + 300.0f * s, y + 72.0f * s), mute, "TIME"); text(f0, 18.0f * s, ImVec2(x + 420.0f * s, y + 72.0f * s), mute, "BEST LAP"); text(f0, 18.0f * s, ImVec2(x + 540.0f * s, y + 72.0f * s), mute, "PRIZE");
        for (int k = 0; k < race::kCars; ++k) {
            const int i = g.result[size_t(k)];
            const bool me = i == g.player_car;
            const float ry = y + 102.0f * s + float(k) * 44.0f * s;
            if (me) dl->AddRectFilled(ImVec2(x + 12.0f * s, ry - 4.0f * s), ImVec2(x + w - 12.0f * s, ry + 36.0f * s), IM_COL32(255, 255, 255, 30), 4.0f * s);
            const ImU32 col = me ? white : dim;
            text(f1, 30.0f * s, ImVec2(x + 28.0f * s, ry), k == 0 ? hud::kMission : col, race::place_name(k));
            text(f1, 30.0f * s, ImVec2(x + 120.0f * s, ry), col, who_name(i));
            text(f0, 24.0f * s, ImVec2(x + 300.0f * s, ry + 4.0f * s), col, g.res_fin[size_t(i)] ? race::time_text(g.res_time[size_t(i)]).c_str() : "STILL OUT");
            text(f0, 24.0f * s, ImVec2(x + 420.0f * s, ry + 4.0f * s), col, race::time_text(g.res_best[size_t(i)]).c_str());
            const long long prize = mg::prize_for(g.def, k, g.res_fin[size_t(i)]);
            text(f0, 24.0f * s, ImVec2(x + 540.0f * s, ry + 4.0f * s), prize > 0 ? green : col, mg::cash_text(prize).c_str());
        }
        if (g.M.paid > 0) std::snprintf(b, sizeof(b), "YOU FINISHED %s - YOU WIN %s", race::place_name(g.M.place), mg::cash_text(g.M.paid).c_str());
        else if (g.M.place >= 0) std::snprintf(b, sizeof(b), "YOU FINISHED %s", race::place_name(g.M.place));
        else std::snprintf(b, sizeof(b), "DID NOT FINISH");
        centred(f1, 32.0f * s, cx, y + 292.0f * s, g.M.paid > 0 ? green : white, b);
        centred(f0, 20.0f * s, cx, y + 344.0f * s, mute, "Get out of the car - the crew takes it back to the grid");
    }
}

}  // namespace vibe
