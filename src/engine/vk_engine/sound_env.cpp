// THE SURROUNDINGS, FOR THE EAR (docs/ARCHITECTURE.md "Sound in space").
//
// Two things the audio engine cannot know by itself, found here on the game thread with the
// tests the game already has - no ray tracing, nothing on the audio thread:
//
//   sound_env_tick   four times a second: how much comes back where the listener stands
//                    (sound_space::Space -> AudioEngine::set_space, which follows it smoothly).
//                      the land: its height in 8 directions at 6 distances (10 .. 160 m) - how
//                        much of the horizon stands above the ear (a valley, a cutting), and
//                        the nearest steep face (a cliff: one distinct echo, from its side);
//                      walls: the level's big collision boxes within 60 m - 8 rays of 40 m from
//                        the ear (between buildings: many hit; the nearest wall beyond 8 m
//                        gives the echo if no cliff does);
//                      a roof: a shelter over the ear (rain's own test). With walls on most
//                        sides it is a room - what is outside is quieter and dull; without, a
//                        canopy - early reflections only;
//                      the stone bridge over the ear; the woods' density round it.
//   sound_occlusion  for one source, about five times a second (the audio engine asks): is a
//                    hill or a wall in the line from the ear to it. 0 clear .. 1 blocked.
//
// The numbers (how much each adds) are in this file's kXxx constants, set by reasoning and
// the log (VIBE_LOG_SOUND_SPACE=1), not by ear.
#include "engine/vk_engine.h"
#include "engine/vk_engine/state/sound_env.h"

#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/log.h"
#include "engine/cpu_prof.h"
#include "engine/jobs.h"
#include "engine/terrain.h"
#include "engine/ambient_synth.h"
#include "engine/glass_synth.h"
#include "engine/gun_sound.h"
#include "engine/globe.h"
#include "engine/highway.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/car_damage.h"
#include "engine/car_damage.h"

#include <chrono>
#include <filesystem>
#include <memory>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vibe {

namespace {

constexpr float kLookEveryS   = 0.25f;
constexpr float kWallReach    = 250.0f;     // walls are gathered this far round the ear (and again once it has moved 40 m)
constexpr float kOpenAmount   = 0.03f;      // an open field: almost nothing comes back
constexpr float kLandAmount   = 0.55f;      // ... a closed valley adds this
constexpr float kWallAmount   = 0.45f;      // ... walls all round
constexpr float kWoodAmount   = 0.28f;      // ... closed woods
constexpr float kBridgeAmount = 0.70f;      // ... under the bridge
// What is between (sound_occlusion): the physics rays leave this much at each end alone - the
// listener's own body and car, the source's own (a car's engine sits in its body).
constexpr float kEarClearM    = 2.0f;
constexpr float kSourceClearM = 2.5f;
constexpr float kFarCellM     = 32.0f;      // beyond kWallReach the level's big boxes are merged per cell this big ...
constexpr float kFarReach     = 1500.0f;    // ... out to here

// Where a segment a -> b enters a box and leaves it (0..1 along it); false: it misses.
bool segment_box_span(glm::vec3 a, glm::vec3 b, const collision::AABB& box, float& t0, float& t1) {
    t0 = 0.0f; t1 = 1.0f;
    for (int k = 0; k < 3; ++k) {
        const float d = b[k] - a[k];
        if (std::abs(d) < 1.0e-6f) { if (a[k] < box.min[k] || a[k] > box.max[k]) return false; continue; }
        float u0 = (box.min[k] - a[k]) / d, u1 = (box.max[k] - a[k]) / d;
        if (u0 > u1) std::swap(u0, u1);
        t0 = (std::max)(t0, u0); t1 = (std::min)(t1, u1);
        if (t0 > t1) return false;
    }
    return true;
}
// Where a segment a -> b enters a box (0..1 along it), or -1.
float segment_box(glm::vec3 a, glm::vec3 b, const collision::AABB& box) {
    float t0, t1;
    return segment_box_span(a, b, box, t0, t1) ? t0 : -1.0f;
}

// ---- THE WORLD'S OWN SOUNDS (2026-11-30; how each sounds: engine/ambient_synth.h) -------------
// Without them the land was silent but for engines, the river and the rain. Each is there for
// a reason the world gives, and is not there when the reason is not:
//
//   the wind      by the weather's wind (the one that drives the sea and the grass): nothing in a
//                 calm, a low rush that gusts in a breeze. Stronger with height above the ground.
//   leaves        that wind in the woods round the ear (the forest rule, 9 places within 60 m):
//                 none in an open field. Bare in winter, dry in autumn: thinner and duller.
//   grass         ... on open natural ground, not under snow, not on a road or a floor.
//   the surf      where the land meets open water within 600 m (16 directions; not the river,
//                 which has its own sound): a source AT the nearest shore, so it is heard from
//                 its side, louder as one walks down to it, higher with the sea's wind.
//   birds         by day, each from a perch in a tree or a bush near (it sings a few times from
//                 there, then another does): most at dawn and dusk, about a third as much at noon,
//                 fewer in a wind, none in rain; by the season - a full spring, a quieter summer,
//                 little in autumn, in winter a robin or a tit now and then. Which bird: the
//                 chiffchaff and the cuckoo only in spring and summer, sparrows by buildings, the
//                 pigeon in the woods. None over the sea or high in the air.
//   crickets      warm nights and evenings (summer, less in late spring and early autumn) on
//                 grass, not in rain or snow or a strong wind.
//   the owl       at night in or by the woods, far off, once a minute or less.
//
// Indoors and in a car's seat the streams are a quarter as loud and dull (the placed ones go
// through the spatialiser's walls as every source does). Under water: nothing.
// VIBE_NO_AMBIENT=1: none. VIBE_LOG_AMBIENT=1: every 2 s what decides and what comes out, and each bird.
struct Ambient {
    std::unique_ptr<WindSynth> wind; uint32_t wind_snd = 0;
    std::unique_ptr<SurfSynth> surf; uint32_t surf_snd = 0;
    std::unique_ptr<CricketSynth> crickets; uint32_t cricket_snd = 0;
    glm::vec3 surf_at{0.0f}; bool surf_has = false;
    float shore_d = -1.0f; glm::vec3 shore_at{0.0f}; bool at_sea = false;
    float wood = 0.0f, open = 0.0f, agl = 0.0f, look_wait = 0.0f, log_wait = 0.0f;
    // THE TREES THAT STAND (the forest rule says where woods may grow, not what was planted): the tops of
    // the trunks near the ear - the level's own (gathered with the walls) and the streamed cells'.
    std::vector<glm::vec3> trunks_home, trunks;
    int   trees_near = 0;
    int   birds = 0;                              // the clips: 0 not asked for yet, 1 there, -1 none
    struct Perch { glm::vec3 at{0.0f}; int kind = -1, songs = 0; float busy = 0.0f; };
    Perch perch[5];
    struct Singing { uint32_t src; glm::vec3 at; float left, level; };
    std::vector<Singing> singing;
    float bird_wait = 3.0f, owl_wait = 15.0f;
    uint32_t rng = 0x9E3779B9u;
    float rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return float(rng & 0xFFFFFFu) / 16777216.0f; }
};
Ambient g_amb;      // (lives to the end of the program: the audio thread reads its synthesisers)
size_t wind_read(void* u, float* out, size_t n) { return static_cast<WindSynth*>(u)->read(out, n); }
size_t surf_read(void* u, float* out, size_t n) { return static_cast<SurfSynth*>(u)->read(out, n); }
size_t cricket_read(void* u, float* out, size_t n) { return static_cast<CricketSynth*>(u)->read(out, n); }

bool inside(glm::vec3 p, const collision::AABB& b) {
    return p.x > b.min.x && p.x < b.max.x && p.y > b.min.y && p.y < b.max.y && p.z > b.min.z && p.z < b.max.z;
}

// A ROOM'S WALLS round a place: of 8 directions, how many end on something within 15 m at its
// height - a box of the level (a wall, a glass pane: room_boxes, walls) or anything else with a
// collider (a mesh building's walls, a site's): a physics ray that meets more than the ground.
template <class Env, class Ground>      // (Env: VulkanEngine::SoundEnvState - its name is the engine's own)
int closed_sides(glm::vec3 p, const Env& E, const PhysicsWorld* ph, Ground ground) {
    int sides = 0;
    for (int k = 0; k < 8; ++k) {
        const float a = float(k) * 0.78539816f;
        const glm::vec3 dir(std::cos(a), 0.0f, std::sin(a));
        const glm::vec3 to = p + dir * 15.0f;
        bool shut = false;
        for (const auto* list : { &E.room_boxes, &E.walls }) {
            for (const collision::AABB& w : *list) if (!inside(p, w) && segment_box(p, to, w) >= 0.0f) { shut = true; break; }
            if (shut) break;
        }
        if (!shut && ph) {
            const PhysicsWorld::RayHit h = ph->raycast(p, dir, 15.0f);
            shut = h.hit && h.distance > 0.2f && h.position.y > ground(h.position.x, h.position.z) + 0.6f;
        }
        if (shut) ++sides;
    }
    return sides;
}

}  // namespace

// THE MAIN PROCESSOR: what is between the ear and one source (the maths: engine/sound_occlusion.h;
// the audio engine asks for each source it places, the near and loud ones more often, a budget a
// frame - audio.cpp; a gun's report and a shot ask once when they sound).
//   the enclosures   the listener in the car's cabin (its openings: sound_env_tick) or in a room;
//                    the source in a room the listener is not in.
//   the land         the height profile along the line (5 m steps, 6 .. 40 of them): the way
//                    over it, one ridge or several.
//   boxes            the level's walls and buildings near the ear and the boxes the game added
//                    (sound_occluder_add): through them by material and thickness, over their
//                    top (with the land), round their sides.
//   solids           anything else with a collider (a mesh building, a rock, a car): five physics
//                    rays - the line and four round it at the first Fresnel zone's radius (1 kHz)
//                    - each finds the first solid that is not the land or a box, how thick it is
//                    (a ray back from the source) and how high its top is (a ray down onto it).
//   trees            the trunks that stand near the line (with their crowns) and the woods it runs through.
sound_occl::Result VulkanEngine::sound_occlusion(glm::vec3 ear, glm::vec3 source) const {
    namespace so = sound_occl;
    so::Result res;
    if (!sound_env_ || sound_env_->occl_off) return res;
    SoundEnvState& E = *sound_env_;
    const auto t_start = std::chrono::steady_clock::now();
    const glm::vec3 b = source + glm::vec3(0.0f, 0.4f, 0.0f);
    const glm::vec3 dv = b - ear;
    const float d = glm::length(dv);
    // (at the ear: the wind, the crickets, the rain - their callers make them indoors themselves. Measured from
    // the source itself: such a voice is placed where the ear was a frame ago, 0.5 m behind it at 100 km/h -
    // with the 0.4 m lift that took the rain over 0.75 m, and it was given the cabin a second time)
    if (d < 0.75f || glm::distance(source, ear) < 1.5f) return res;
    const float dh = glm::length(glm::vec2(dv.x, dv.z));
    so::Band total{};
    uint16_t what = 0;

    // THE ENCLOSURES. A room: a roof over the place and walls on most sides (as the listener's is found).
    auto room_at = [&](glm::vec3 p, glm::vec2& lo, glm::vec2& hi) {
        std::vector<Shelter> sh;
        shelters_near(p, 1.0f, sh, 4);
        bool roof = false;
        for (const Shelter& r : sh)
            if (p.x > r.lo.x && p.x < r.hi.x && p.z > r.lo.y && p.z < r.hi.y && p.y < r.top) { roof = true; lo = r.lo; hi = r.hi; break; }
        if (!roof) return false;
        return closed_sides(p, E, physics_.get(), [this](float x, float z) { return sample_terrain_height(x, z); }) >= 5;
    };
    auto in_plan = [](glm::vec3 p, glm::vec2 lo, glm::vec2 hi, float m) { return p.x > lo.x - m && p.x < hi.x + m && p.z > lo.y - m && p.z < hi.y + m; };
    // the source is in the listener's own room - or under the same roof: a wide room (the station's mart, 18 x 20 m)
    // does not pass the room test from the middle of its floor (fewer than 5 walls within 15 m) while a source by its
    // ceiling does; both under one roof is one enclosure, not "a room the listener is not in" (2026-12-10)
    const bool with_ear = (E.room || E.roof) && in_plan(b, E.room_lo, E.room_hi, 0.0f);
    glm::vec2 src_lo(0.0f), src_hi(0.0f);
    // (a source on the listener's own vehicle - its engine, tyres, a blow to its body: in the cabin with
    // the listener, never muffled by it, and its body is not between - sound_occlusion.h "ENCLOSURES")
    auto on_own = [&](glm::vec3 p) {
        if (!E.own_car) return false;
        const glm::vec3 l = glm::vec3(E.own_inv * glm::vec4(p, 1.0f));
        return glm::all(glm::greaterThan(l, E.own_lo)) && glm::all(glm::lessThan(l, E.own_hi));
    };
    const bool own = on_own(source);
    const bool src_room = !own && !with_ear && room_at(b, src_lo, src_hi);
    {
        so::Enclosures en;
        en.cabin = E.cabin; en.cabin_open = E.cabin_open; en.room = E.room; en.with_ear = with_ear; en.source_room = src_room; en.own_vehicle = own;
        uint16_t w = 0;
        total = total * so::enclosures(en, &w);
        what |= w;
    }
    // (an enclosure's own walls are what it does: not counted again as boxes)
    auto box_of_room = [&](const collision::AABB& w) {
        auto touches = [&](glm::vec2 lo, glm::vec2 hi) { return w.max.x > lo.x - 1.0f && w.min.x < hi.x + 1.0f && w.max.z > lo.y - 1.0f && w.min.z < hi.y + 1.0f; };
        return (E.room && touches(E.room_lo, E.room_hi)) || (src_room && touches(src_lo, src_hi));
    };

    // THE LAND: its profile along the line, and the woods the line runs through.
    static thread_local std::vector<so::Pt> land, all;
    land.clear(); all.clear();
    const so::Pt pa{ 0.0f, ear.y }, pb{ dh, b.y };
    const int n = std::clamp(int(dh / 5.0f), 6, 40);
    for (int i = 1; i < n; ++i) {
        const float f = float(i) / float(n);
        const glm::vec3 p = ear + dv * f;
        const float h = sample_terrain_height(p.x, p.z);
        land.push_back({ f * dh, h });
        const float agl = p.y - h;
        if (agl > -1.0f && agl < 18.0f && h > rt_.water_level + 0.3f)
            res.woods_m += std::clamp(world_forest(p.x, p.z, h, 1.0f, rt_.water_level), 0.0f, 1.0f) * d / float(n);
    }
    so::Band path{};
    if (dh > 1.0f) {
        const so::Over o = so::over_the_top(pa, pb, land.data(), land.size());
        res.land_z = o.z; res.land_edges = o.edges;
        path = so::barrier(o.z, o.e, o.edges);
        if (o.z > 0.0f) what |= so::kLand;
    }
    const so::Band over_land = path;

    // BOXES on the line.
    so::Band through{};
    const collision::AABB* biggest = nullptr; float biggest_m = 0.0f;
    all = land;
    auto box = [&](const collision::AABB& w, int mat) {
        if (inside(ear, w) || inside(b, w) || box_of_room(w)) return;
        float t0, t1;
        if (!segment_box_span(ear, b, w, t0, t1)) return;
        const float m = (t1 - t0) * d;
        const so::Mat M = mat >= 0 ? so::Mat(mat) : m < 1.5f ? so::Mat::Wall : so::Mat::Building;
        through = through * so::band(so::transmission(M));
        what |= M == so::Mat::Building ? so::kBuilding : so::kWall;
        all.push_back({ t0 * dh, w.max.y }); all.push_back({ t1 * dh, w.max.y });
        ++res.boxes;
        if (m > biggest_m) { biggest_m = m; biggest = &w; }
    };
    for (const collision::AABB& w : E.walls) box(w, -1);
    for (const SoundEnvState::Occluder& o : E.occluders) box(o.box, int(o.mat));
    if (d > kWallReach) for (const collision::AABB& w : E.far_walls) box(w, -1);      // (beyond the near walls: a block a cell, coarse)
    if (res.boxes > 0 && dh > 1.0f) {
        std::sort(all.begin(), all.end(), [](const so::Pt& x, const so::Pt& y) { return x.s < y.s; });
        const so::Over o = so::over_the_top(pa, pb, all.data(), all.size());
        const so::Band top = so::barrier(o.z, o.e, o.edges);
        so::Band round{ 0.0f, 0.0f };
        if (biggest) {      // (round the sides of the biggest one: in plan)
            const so::Round r = so::round_the_sides(ear.x, ear.z, b.x, b.z, biggest->min.x, biggest->min.z, biggest->max.x, biggest->max.z);
            for (int k = 0; k < 2; ++k) if (r.z[k] < 1.0e8f) round = round + so::barrier(r.z[k], r.e[k], r.e[k] > 0.0f ? 2 : 1);
        }
        path = so::least(over_land, top + over_land * (through + round));
    }

    // SOLIDS: five physics rays.
    if (physics_) {
        const glm::vec3 dir = dv / d;
        glm::vec3 side = glm::cross(dir, glm::vec3(0.0f, 1.0f, 0.0f));
        side = glm::dot(side, side) > 1.0e-4f ? glm::normalize(side) : glm::vec3(1.0f, 0.0f, 0.0f);
        const glm::vec3 upv = glm::cross(side, dir);
        const float rf = std::clamp(0.5f * std::sqrt(so::kC / 1000.0f * d), 0.3f, 6.0f);      // (the first Fresnel zone at the middle, 1 kHz)
        const glm::vec3 ends[5] = { b, b + upv * 2.0f * rf, b + side * 2.0f * rf, b - side * 2.0f * rf, b - upv * rf };
        // (even weights: a post or a pole that only the line itself meets is narrower than the zone
        // the sound comes through, and takes a fifth, not more)
        const float wt[5] = { 0.2f, 0.2f, 0.2f, 0.2f, 0.2f };
        auto terrain_like = [&](const PhysicsWorld::RayHit& h) {
            // (the ground, flat or a cliff's face: at or under the height field's height there)
            if (h.position.y < sample_terrain_height(h.position.x, h.position.z) + (h.normal.y > 0.55f ? 0.6f : 1.5f)) return true;
            // (a tree's trunk has a collider: it is counted as a tree, below, not as a wall)
            for (const glm::vec3& tr : g_amb.trunks)
                if (std::abs(tr.x - h.position.x) < 1.2f && std::abs(tr.z - h.position.z) < 1.2f && h.position.y < tr.y + 0.5f) return true;
            return false;
        };
        auto in_a_box = [&](glm::vec3 p, glm::vec3 from, glm::vec3 to, float& exit_t) {
            for (const collision::AABB& w : E.walls) {
                collision::AABB g = w; g.min -= glm::vec3(0.2f); g.max += glm::vec3(0.2f);
                float t0, t1;
                if (inside(p, g) && segment_box_span(from, to, g, t0, t1)) { exit_t = t1; return true; }
            }
            return false;
        };
        auto top_at = [&](glm::vec3 p) {
            const PhysicsWorld::RayHit h = physics_->raycast(p + glm::vec3(0.0f, 40.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 40.5f);
            return h.hit && h.position.y > p.y - 0.1f ? h.position.y : p.y + 0.5f;
        };
        so::Band solids{ 0.0f, 0.0f };
        bool moving_any = false;
        for (int r = 0; r < 5; ++r) {
            const glm::vec3 to = ends[r];
            const glm::vec3 rd = to - ear;
            const float len = glm::length(rd);
            const glm::vec3 u = rd / len;
            // the first solid along the ray that is neither near an end, nor the land, nor a box
            float t = 0.0f, s_in = -1.0f; bool moving = false; glm::vec3 p_in(0.0f);
            for (int k = 0; k < 5 && t < len - kSourceClearM; ++k) {
                const PhysicsWorld::RayHit h = physics_->raycast(ear + u * t, u, len - t);
                if (!h.hit) break;
                const float s = t + h.distance;
                if (s > len - kSourceClearM) break;
                float exit_t;
                if (s < kEarClearM || terrain_like(h) || on_own(h.position)) { t = s + 0.3f; continue; }      // (the listener's own car is never between)
                if (in_a_box(h.position, ear, to, exit_t)) { t = (std::max)(exit_t * len + 0.05f, s + 0.3f); continue; }
                s_in = s; moving = h.dynamic; p_in = h.position;
                break;
            }
            if (s_in < 0.0f) { solids = solids + so::Band{ wt[r], wt[r] }; continue; }
            // how thick: a ray back from the source's side
            float s_out = s_in + 0.2f;
            const float back_from = len - kSourceClearM;
            if (back_from > s_in + 0.2f) {
                const PhysicsWorld::RayHit h = physics_->raycast(ear + u * back_from, -u, back_from - s_in);
                if (h.hit) s_out = (std::max)(back_from - h.distance, s_in + 0.05f);
            }
            const float thick = s_out - s_in;
            const so::Mat M = so::material_of(thick, moving);
            // over its top (where it was met, and where it is left if it is thick)
            const glm::vec3 p_out = ear + u * s_out;
            const float k_h = dh / (std::max)(d, 1.0e-3f);
            const so::Pt tops[2] = { { s_in * k_h, top_at(p_in) }, { s_out * k_h, thick > 1.0f ? top_at(p_out) : top_at(p_in) } };
            const so::Over o = so::over_the_top(pa, { dh, to.y }, tops, 2);
            const so::Band e = so::least(so::barrier(o.z, o.e, o.edges) + so::band(so::transmission(M)), so::Band{});
            solids = solids + e * wt[r];
            res.solid_share += wt[r];
            if (r == 0 || res.solid_m == 0.0f) res.solid_m = thick;
            moving_any |= moving;
        }
        if (res.solid_share > 0.0f) { path = path * solids; what |= moving_any ? so::kCar : so::kSolid; }
    }

    // TREES: the trunks that stand near the line (crowns 2.5 m round, up to 6 m over the trunk's
    // collider), not the ones at either end.
    {
        const glm::vec2 a2(ear.x, ear.z), d2(dv.x, dv.z);
        const float dd = glm::dot(d2, d2);
        if (dd > 1.0f)
            for (const glm::vec3& tr : g_amb.trunks) {
                const glm::vec2 q = glm::vec2(tr.x, tr.z) - a2;
                const float u = glm::dot(q, d2) / dd;
                if (u * dh < 2.0f || (1.0f - u) * dh < 2.0f) continue;
                const glm::vec2 c = q - d2 * u;
                if (glm::dot(c, c) > 2.5f * 2.5f) continue;
                if (ear.y + dv.y * u > tr.y + 6.0f) continue;
                ++res.trees;
            }
        if (res.trees > 0) what |= so::kTrees;
        if (res.woods_m > so::kWoodsFromM) what |= so::kWoods;
        path = path * so::foliage(res.woods_m, res.trees);
    }

    total = total * path;
    const float woods_m = res.woods_m, land_z = res.land_z, solid_share = res.solid_share, solid_m = res.solid_m;
    const int land_edges = res.land_edges, boxes = res.boxes, trees = res.trees;
    res = so::to_result(total);
    res.what = what; res.woods_m = woods_m; res.land_z = land_z; res.land_edges = land_edges; res.boxes = boxes; res.trees = trees;
    res.solid_share = solid_share; res.solid_m = solid_m;
    res.cost_us = std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - t_start).count();
    ++E.probes; E.probe_us += double(res.cost_us); E.probe_us_max = (std::max)(E.probe_us_max, double(res.cost_us));
    return res;
}

uint32_t VulkanEngine::sound_occluder_add(glm::vec3 lo, glm::vec3 hi, sound_occl::Mat mat) {
    if (!sound_env_) return 0;
    SoundEnvState& E = *sound_env_;
    collision::AABB b; b.min = glm::min(lo, hi); b.max = glm::max(lo, hi);
    E.occluders.push_back({ E.next_occluder, b, mat });
    return E.next_occluder++;
}
void VulkanEngine::sound_occluder_remove(uint32_t id) {
    if (!sound_env_) return;
    auto& v = sound_env_->occluders;
    for (size_t i = 0; i < v.size(); ++i) if (v[i].id == id) { v[i] = v.back(); v.pop_back(); return; }
}

// The scan of the level's boxes for the walls near the ear (sound_env_tick): a long job's
// input and output. The game thread touches it only while `busy` is false or the job is done.
struct WallScan {
    jobs::Group job;
    bool busy = false, remake = false;
    glm::vec3 ear{0.0f};
    std::vector<collision::AABB> boxes;                               // in: a copy of the level's
    std::vector<collision::AABB> walls, room_boxes, far_walls, grid;  // out (grid: in too when it is not remade)
    std::vector<glm::vec3> trunks;
};
WallScan g_wall_scan;

void VulkanEngine::sound_env_tick(float dt, bool cabin) {

    if (!audio_ || !audio_->ok() || !sound_env_) return;
    SoundEnvState& E = *sound_env_;
    if (!E.probe_set) {
        E.probe_set = true;
        E.occl_off = std::getenv("VIBE_NO_SOUND_OCCL") != nullptr;
        audio_->set_occlusion_probe([this](glm::vec3 ear, glm::vec3 source) { return sound_occlusion(ear, source); });
        if (E.occl_off) log::infof("[sound-occl] VIBE_NO_SOUND_OCCL: nothing is between; the cabin and the room muffle everything alike (the old way)");
    }
    // the cabin's openings (the driven car's doors, wound-down and broken windows): every frame, cheap
    E.cabin_open = 0.0f;
    if (jeep_ && jeep_->driving) {      // (any view: the weather at the ear is the driver's - below, and the rain)
        const JeepState& J = *jeep_;
        float open = 0.5f * ((std::max)(J.door[0], J.door[1])) + 0.12f * (J.win_down[0] + J.win_down[1]);
        // (no glass in the doors - the open jeep, a windscreen and nothing else: open sides, no roof - hardly a cabin at all)
        if (J.n_win[car_damage::kWinDoorL] == 0 && J.n_win[car_damage::kWinDoorR] == 0) open += 0.85f;
        if (cdmg_)
            if (const CarDamageState::Car* C = cdmg_->car(J, false))
                for (int w = 0; w < car_damage::kWindows; ++w)
                    if (C->st.windows & (1u << w)) open += w == car_damage::kWinFront ? 0.22f : 0.12f;
        E.cabin_open = std::clamp(open, 0.0f, 1.0f);
    }
    // the listener's own vehicle (driven, any view): every frame, it moves
    E.own_car = jeep_ && jeep_->driving && jeep_->posed && !jeep_->boxes.empty();
    if (E.own_car) {
        const JeepState& J = *jeep_;
        E.own_inv = glm::inverse(J.st.body);
        E.own_lo = glm::vec3(1.0e9f); E.own_hi = glm::vec3(-1.0e9f);
        for (const auto& bx : J.boxes) { E.own_lo = glm::min(E.own_lo, bx.center - bx.half_extents); E.own_hi = glm::max(E.own_hi, bx.center + bx.half_extents); }
        E.own_lo -= glm::vec3(0.15f); E.own_hi += glm::vec3(0.15f);
    }
    if (static const bool lg = std::getenv("VIBE_LOG_SOUND_OCCL") != nullptr; lg && (E.cost_log_wait -= dt) <= 0.0f) {
        E.cost_log_wait = 2.0f;
        log::infof("[sound-occl] listener: cabin %d (open %.2f), room %d; %d looks in 2 s, %.0f us each on average, %.0f us the most (%.2f ms a second)",
                   int(E.cabin), double(E.cabin_open), int(E.room), E.probes, E.probes ? E.probe_us / E.probes : 0.0, E.probe_us_max, E.probe_us / 2000.0);
        E.probes = 0; E.probe_us = 0.0; E.probe_us_max = 0.0;
    }
    // THE WORLD'S OWN SOUNDS (the rules: above, at struct Ambient).
    if (static const bool no_ambient = std::getenv("VIBE_NO_AMBIENT") != nullptr; !no_ambient && world_sound_ && env_ && dt > 0.0f) {
        Ambient& A = g_amb;
        static const bool lg = std::getenv("VIBE_LOG_AMBIENT") != nullptr;
        const glm::vec3 ear = player_.eye_position();
        const float wl = rt_.water_level;
        const bool here = globe::current().home && state_ == State::Playing;
        const bool under = rt_.water_enabled && ear.y < water_surface_y(ear.x, ear.z);
        // once a second: the ground, the woods, the shore
        if ((A.look_wait -= dt) <= 0.0f) {
            CPU_SCOPE("+env-look");
            CPU_SCOPE("+env-look");
            A.look_wait = 1.0f;
            const float gh = world_ground_height(ear.x, ear.z, wl, 9);
            A.agl = ear.y - (std::max)(gh, wl);
            A.at_sea = gh < wl - 0.3f && world_river_distance(ear.x, ear.z) > 40.0f;
            float wood = 0.0f;
            for (int k = 0; k < 9; ++k) {
                const float a = float(k) * 1.5707963f + (k > 4 ? 0.785f : 0.0f), r = k == 0 ? 0.0f : k < 5 ? 25.0f : 60.0f;
                const float x = ear.x + std::cos(a) * r, z = ear.z + std::sin(a) * r;
                const float h = world_ground_height(x, z, wl, 6);
                if (h > wl + 0.3f) wood += std::clamp(world_forest(x, z, h, 1.0f, wl), 0.0f, 1.0f) / 9.0f;
            }
            // ... and the trees that stand: a dozen trunks within 45 m is a wood
            A.trunks = A.trunks_home;
            for (const collision::AABB& a : wv_cols_) A.trunks.push_back(glm::vec3(0.5f * (a.min.x + a.max.x), a.max.y, 0.5f * (a.min.z + a.max.z)));
            A.trees_near = 0;
            for (const glm::vec3& t : A.trunks) { const float dx = t.x - ear.x, dz = t.z - ear.z; if (dx * dx + dz * dz < 45.0f * 45.0f) ++A.trees_near; }
            wood = (std::max)(wood, std::clamp(float(A.trees_near) / 12.0f, 0.0f, 1.0f));
            A.wood = wood;
            const bool natural = gh > wl + 0.4f && ear.y - gh < 3.0f && highway::distance(ear.x, ear.z) > 8.0f;
            A.open = natural ? 1.0f - wood : 0.0f;
            // the nearest shore
            A.shore_d = -1.0f;
            if (A.at_sea) { A.shore_d = 0.0f; A.shore_at = glm::vec3(ear.x, wl, ear.z); }
            else {
                static const float kR[10] = { 0.0f, 10.0f, 20.0f, 35.0f, 60.0f, 100.0f, 160.0f, 250.0f, 400.0f, 600.0f };
                for (int k = 0; k < 16; ++k) {
                    const float a = float(k) * 0.39269908f, cx = std::cos(a), cz = std::sin(a);
                    for (int j = 1; j < 10; ++j) {
                        if (A.shore_d >= 0.0f && kR[j - 1] >= A.shore_d) break;
                        const float x = ear.x + cx * kR[j], z = ear.z + cz * kR[j];
                        if (world_ground_height(x, z, wl, 6) >= wl - 0.3f || world_river_distance(x, z) < 40.0f) continue;
                        float lo = kR[j - 1], hi = kR[j];           // (the water's edge between the two)
                        for (int b = 0; b < 4; ++b) { const float m = 0.5f * (lo + hi); (world_ground_height(ear.x + cx * m, ear.z + cz * m, wl, 6) < wl - 0.3f ? hi : lo) = m; }
                        if (A.shore_d < 0.0f || hi < A.shore_d) { A.shore_d = hi; A.shore_at = glm::vec3(ear.x + cx * hi, wl, ear.z + cz * hi); }
                        break;
                    }
                }
            }
        }
        const float wind_ms = env_->water_wind.z;
        const float wind01 = std::clamp((wind_ms - 1.0f) / 17.0f, 0.0f, 1.0f);
        const float high = sound_space::smooth01((A.agl - 30.0f) / 170.0f);
        const float rain = std::clamp(env_->rain, 0.0f, 1.0f), snow = std::clamp(env_->snow, 0.0f, 1.0f);
        const float elev = env_->sun_elev > -500.0f ? env_->sun_elev : rt_.sun_pitch_deg;       // (no clock: the sun stands where it was set)
        // (the driver, in any view: what is placed at the ear - the wind, the leaves, the crickets - is the weather
        // round the driver, heard through the cabin also when the camera is behind the car; what has a place in
        // the world is heard from the camera)
        const bool driver = jeep_ && jeep_->driving;
        const bool inside_now = cabin || driver || E.room;
        float in_gain = inside_now ? 0.25f : 1.0f, in_hz = inside_now ? 1200.0f : 14000.0f;
        if ((cabin || driver) && !E.occl_off) {         // (in a car: the cabin's own rule, as for every other source outside - the open jeep lets most of it in)
            const sound_occl::Result r = sound_occl::outside_at_ear_in_cabin(E.cabin_open);
            in_gain = r.gain; in_hz = (std::min)(r.cutoff_hz, 14000.0f);
        }
        const float on = here && !under ? 1.0f : 0.0f;

        // the wind, the leaves, the grass
        const float leaves = A.wood * std::pow(wind01, 0.6f) * (1.0f - 0.5f * season_w_[3]) * (1.0f - high);
        const float grass = A.open * std::pow(wind01, 0.7f) * (1.0f - snow) * (1.0f - high);
        if (!A.wind_snd && on > 0.0f && wind01 > 0.01f) {
            if (!A.wind) A.wind = std::make_unique<WindSynth>();
            A.wind_snd = world_sound_->stream_start("wind", wind_read, A.wind.get(), WindSynth::kRate, sound_space::Shape{ 6.0f, 14000.0f });
        }
        if (A.wind_snd) {
            A.wind->wind.store(std::clamp(wind01 * (1.0f + 0.6f * high), 0.0f, 1.0f)); A.wind->leaves.store(leaves); A.wind->grass.store(grass);
            A.wind->dry.store(std::clamp(season_w_[3] + 0.6f * season_w_[2], 0.0f, 1.0f));
            world_sound_->stream_update(A.wind_snd, ear, glm::vec3(0.0f), 1.0f * in_gain * on, in_hz);
        }

        // the surf
        const float sea01 = std::clamp(env_->sea_wind / 14.0f, 0.25f, 1.0f);
        const bool shore = on > 0.0f && A.shore_d >= 0.0f;
        if (!A.surf_snd && shore) {
            if (!A.surf) A.surf = std::make_unique<SurfSynth>();
            sound_space::Shape S; S.ref_m = 30.0f; S.top_hz = 7000.0f; S.hear_m = 700.0f; S.excess_db_m = 0.012f; S.air_half_m = 200.0f;
            A.surf_snd = world_sound_->stream_start("surf", surf_read, A.surf.get(), SurfSynth::kRate, S);
            A.surf_at = A.shore_at;
        }
        if (A.surf_snd) {
            if (shore) A.surf_at += (A.shore_at - A.surf_at) * (glm::distance(A.shore_at, A.surf_at) > 400.0f ? 1.0f : (std::min)(1.0f, dt * 1.5f));
            A.surf->sea.store(sea01);
            world_sound_->stream_update(A.surf_snd, A.surf_at, glm::vec3(0.0f), shore ? (A.at_sea ? 0.6f : 1.25f) * (0.6f + 0.4f * sea01) : 0.0f);
        }

        // crickets
        const float warm = std::clamp(season_w_[1] + 0.4f * season_w_[2] + 0.3f * season_w_[0], 0.0f, 1.0f);
        const float dusk = 1.0f - sound_space::smooth01((elev + 4.0f) / 12.0f);
        const float cricket = on * warm * dusk * std::clamp(1.0f - 3.0f * rain, 0.0f, 1.0f) * (1.0f - snow) * (1.0f - 0.6f * A.wood) * (1.0f - high) * (A.at_sea ? 0.0f : 1.0f) * (wind01 < 0.7f ? 1.0f : 0.0f);
        if (!A.cricket_snd && cricket > 0.03f) {
            if (!A.crickets) A.crickets = std::make_unique<CricketSynth>();
            A.cricket_snd = world_sound_->stream_start("crickets", cricket_read, A.crickets.get(), CricketSynth::kRate, sound_space::Shape{ 6.0f, 14000.0f });
        }
        if (A.cricket_snd) {
            const AudioEngine::Heard h = world_sound_->stream_update(A.cricket_snd, ear, glm::vec3(0.0f), 0.40f * cricket * in_gain, in_hz);
            if (cricket <= 0.0f && h.gain < sound_space::kFloor) { world_sound_->stream_stop(A.cricket_snd); A.cricket_snd = 0; }
        }

        // birds
        for (size_t i = 0; i < A.singing.size();) {
            Ambient::Singing& s = A.singing[i];
            s.left -= dt;
            if (s.left <= 0.0f || on <= 0.0f) { world_sound_->source_stop(s.src); A.singing[i] = A.singing.back(); A.singing.pop_back(); continue; }
            world_sound_->source_update(s.src, s.at, glm::vec3(0.0f), s.level, 1.0f);
            ++i;
        }
        for (Ambient::Perch& p : A.perch) p.busy -= dt;
        const float dayf = sound_space::smooth01((elev + 5.0f) / 6.0f);
        const float dawn = std::exp(-((elev - 6.0f) / 9.0f) * ((elev - 6.0f) / 9.0f));
        const float season = season_w_[0] * 1.0f + season_w_[1] * 0.7f + season_w_[2] * 0.3f + season_w_[3] * 0.12f;
        const float activity = on * dayf * (0.35f + 0.65f * dawn) * season * (1.0f - rain) * (1.0f - rain) * (1.0f - 0.5f * wind01) * (1.0f - high) * std::clamp(0.25f + 0.8f * A.wood, 0.0f, 1.0f) * (A.at_sea ? 0.0f : 1.0f);
        auto ensure_clips = [&]() {
            if (A.birds != 0) return A.birds > 0;
            // (one kind a frame: all of them at once stalled the game for 24 ms the first time a bird sang)
            CPU_SCOPE("+env-clips");
            static int k = 0;
            static bool bad = false;
            {
                char path[64]; std::snprintf(path, sizeof(path), "assets/sounds/bird_%d.wav", k + 1);
                std::error_code ec;
                bool there = std::filesystem::exists(path, ec);
                if (!there) { there = glass_synth::write_wav(path, bird::make(k)); log::infof("[ambient] sound %s: %s (engine/ambient_synth.h)", path, there ? "made now" : "could not be written"); }
                if (there) audio_->load_clip(ClipID(int(ClipID::Bird1) + k), path); else bad = true;
            }
            if (++k < bird::kKinds) return false;
            A.birds = bad ? -1 : 1;
            return A.birds > 0;
        };
        // a place in a tree: the woodiest of six tries, lo .. hi m from the ear
        auto perch_at = [&](float lo, float hi, glm::vec3& out) {
            // (in a tree that stands, if any is that far: one of them by chance, in its crown)
            int found = 0;
            for (const glm::vec3& t : A.trunks) {
                const float d = glm::distance(glm::vec2(t.x, t.z), glm::vec2(ear.x, ear.z));
                if (d < lo || d > hi) continue;
                if (A.rnd() * float(++found) < 1.0f) out = t + glm::vec3(1.5f * (A.rnd() - 0.5f), 1.0f + 2.0f * A.rnd(), 1.5f * (A.rnd() - 0.5f));
            }
            if (found) return true;
            float best = -1.0f;
            for (int k = 0; k < 6; ++k) {
                const float a = A.rnd() * 6.2831853f, r = lo + (hi - lo) * A.rnd();
                const float x = ear.x + std::cos(a) * r, z = ear.z + std::sin(a) * r;
                const float h = world_ground_height(x, z, wl, 6);
                if (h < wl + 0.5f) continue;
                const float f = std::clamp(world_forest(x, z, h, 1.0f, wl), 0.0f, 1.0f), score = f + 0.2f * A.rnd();
                if (score > best) { best = score; out = glm::vec3(x, h + 2.0f + 9.0f * f, z); }
            }
            return best >= 0.0f;
        };
        auto sing = [&](int kind, glm::vec3 at, float level) {
            const ClipID id = ClipID(int(ClipID::Bird1) + kind);
            const bool carries = kind == 4 || kind == 5 || kind == 8;      // (the pigeon, the cuckoo, the owl carry)
            sound_space::Shape S; S.ref_m = carries ? 12.0f : 4.0f; S.top_hz = 12000.0f; S.hear_m = carries ? 700.0f : 350.0f;
            const uint32_t src = world_sound_->source_start(id, S, false, 0.0f);
            if (!src) return 0.0f;
            const float len = audio_->clip_seconds(id);
            world_sound_->source_update(src, at, glm::vec3(0.0f), level, 1.0f);
            A.singing.push_back({ src, at, len + 0.3f, level });
            if (lg) log::infof("[ambient] bird %d sings %.0f m off (level %.2f)", kind + 1, double(glm::distance(at, ear)), double(level));
            return len;
        };
        if (activity > 0.02f) {
            if ((A.bird_wait -= dt) <= 0.0f && A.singing.size() < 4 && ensure_clips()) {
                A.bird_wait = (1.3f / activity) * (0.4f + 1.2f * A.rnd());
                Ambient::Perch& p = A.perch[int(A.rnd() * 4.999f)];
                if (p.busy <= 0.0f) {
                    if (p.kind < 0 || p.songs <= 0 || glm::distance(p.at, ear) > 170.0f) {
                        p.kind = -1;
                        if (perch_at(15.0f, 120.0f, p.at)) {
                            const float sp = season_w_[0], su = season_w_[1], au = season_w_[2], wi = season_w_[3];
                            const float w[8] = { sp + 0.6f * su, sp + 0.4f * su + 0.4f * au + 0.8f * wi, (sp + 0.7f * su) * (0.5f + dawn), E.walls.empty() ? 0.15f : 1.2f,
                                                 (0.6f * sp + 0.8f * su + 0.3f * au) * A.wood, A.wood > 0.2f ? 0.35f * sp + 0.1f * su : 0.0f, 0.5f + 0.5f * wi, 0.5f * (sp + su) + 0.4f * (au + wi) };
                            float sum = 0.0f; for (float x : w) sum += x;
                            float pick = A.rnd() * sum;
                            for (int k = 0; k < 8; ++k) { pick -= w[k]; if (pick <= 0.0f || k == 7) { p.kind = k; break; } }
                            p.songs = 2 + int(A.rnd() * 4.99f);
                        }
                    }
                    if (p.kind >= 0) {
                        const float len = sing(p.kind, p.at, 0.45f + 0.2f * A.rnd());
                        --p.songs; p.busy = len + 1.5f + 5.0f * A.rnd();
                    }
                }
            }
        } else A.bird_wait = (std::min)(A.bird_wait, 4.0f);
        // the owl
        if (on > 0.0f && elev < -6.0f && A.wood > 0.2f && rain < 0.1f && high < 0.1f && !A.at_sea) {
            if ((A.owl_wait -= dt) <= 0.0f && ensure_clips()) {
                A.owl_wait = 30.0f + 70.0f * A.rnd();
                glm::vec3 at;
                if (perch_at(70.0f, 220.0f, at)) sing(8, at, 0.7f);
            }
        }
        if (lg && (A.log_wait -= dt) <= 0.0f) {
            A.log_wait = 2.0f;
            log::infof("[ambient] wind %.1f m/s (%.2f), woods %.2f (%d trees within 45 m), open %.2f, %.0f m up, shore %.0f m%s, sun %.0f deg, rain %.2f, inside %d: leaves %.2f grass %.2f (out rms %.4f), surf rms %.4f, crickets %.2f, birds' activity %.2f (%zu singing)",
                       double(wind_ms), double(wind01), double(A.wood), A.trees_near, double(A.open), double(A.agl), double(A.shore_d), A.at_sea ? " (at sea)" : "", double(elev), double(rain), int(inside_now),
                       double(leaves), double(grass), A.wind ? double(A.wind->rms.load()) : 0.0, A.surf ? double(A.surf->rms.load()) : 0.0, double(cricket), double(activity), A.singing.size());
        }
    }
    E.wait -= dt;
    if (E.wait > 0.0f && cabin == E.cabin) return;
    CPU_SCOPE("+env-space");        // (getting in or out of a car is heard at once)
    E.wait = kLookEveryS;
    E.cabin = cabin;
    const glm::vec3 ear = player_.eye_position();
    const bool home = globe::current().home;

    // The walls near: the level's boxes that are big enough to be one (at least 3 m long and
    // 2 m high - not a trunk, a kerb, a parapet, a table).
    // (2026-12-01: the scan goes over EVERY box of the level, twice - 23 ms on the game thread
    //  each time the number of boxes had changed, which with a streamed world is every 5 s: a
    //  hitch. It is a long job now (jobs.h) over a copy of the boxes; the lists it makes are
    //  taken a few frames later, the old ones serve meanwhile.)
    WallScan& WS = g_wall_scan;
    if (WS.busy && !WS.job.busy()) {
        WS.busy = false;
        E.walls.swap(WS.walls); E.room_boxes.swap(WS.room_boxes); E.far_walls.swap(WS.far_walls);
        g_amb.trunks_home.swap(WS.trunks);
        if (WS.remake) E.grid.swap(WS.grid);
    }
    E.grid_wait -= kLookEveryS;
    if (!WS.busy && (glm::distance(ear, E.walls_at) > 40.0f || (home && world_.aabbs.size() != E.grid_sig && E.grid_wait <= 0.0f))) {
        E.grid_wait = 5.0f;         // (the level's boxes changed: looked at again at most every 5 s)
        E.walls_at = ear;
        if (!home) {
            E.walls.clear(); E.room_boxes.clear(); E.far_walls.clear();
            g_amb.trunks_home.clear();
        } else {
            WS.boxes = world_.aabbs;
            WS.ear = ear;
            // THE FAR WALLS: the big boxes merged per 32 m cell, made once (again when the level's boxes change)
            WS.remake = world_.aabbs.size() != E.grid_sig;
            E.grid_sig = world_.aabbs.size();
            if (!WS.remake) WS.grid = E.grid;
            WS.busy = true;
            jobs::run_long(WS.job, [] {
                WallScan& W = g_wall_scan;
                const glm::vec3 ear = W.ear;
                W.walls.clear(); W.room_boxes.clear(); W.far_walls.clear(); W.trunks.clear();
                for (const collision::AABB& a : W.boxes) {
                    const glm::vec3 size = a.max - a.min;
                    if (size.y >= 2.5f && (std::max)(size.x, size.z) < 1.6f && std::abs(a.min.x - ear.x) < kWallReach && std::abs(a.min.z - ear.z) < kWallReach)       // (a trunk)
                        W.trunks.push_back(glm::vec3(0.5f * (a.min.x + a.max.x), a.max.y, 0.5f * (a.min.z + a.max.z)));
                    if (size.y >= 1.8f && (std::max)(size.x, size.z) < 400.0f && glm::distance(glm::clamp(ear, a.min, a.max), ear) < 60.0f) W.room_boxes.push_back(a);
                    if (size.y < 2.0f || (std::max)(size.x, size.z) < 3.0f) continue;
                    const glm::vec3 c = glm::clamp(ear, a.min, a.max);
                    if (glm::distance(c, ear) < kWallReach) W.walls.push_back(a);
                }
                if (W.remake) {
                    std::unordered_map<int64_t, collision::AABB> cells;
                    for (const collision::AABB& a : W.boxes) {
                        const glm::vec3 size = a.max - a.min;
                        if (size.y < 2.5f || (std::max)(size.x, size.z) < 3.0f || (std::max)(size.x, size.z) > 400.0f || a.min.y < -8000.0f) continue;
                        const glm::vec3 c = 0.5f * (a.min + a.max);
                        const int64_t key = (int64_t(std::floor(c.x / kFarCellM)) << 32) ^ (int64_t(std::floor(c.z / kFarCellM)) & 0xFFFFFFFFll);
                        auto it = cells.find(key);
                        if (it == cells.end()) cells.emplace(key, a);
                        else { it->second.min = glm::min(it->second.min, a.min); it->second.max = glm::max(it->second.max, a.max); }
                    }
                    W.grid.clear();
                    for (const auto& kv : cells) W.grid.push_back(kv.second);
                }
                for (const collision::AABB& g : W.grid) {
                    const float dd = glm::distance(glm::clamp(ear, g.min, g.max), ear);
                    if (dd >= kWallReach && dd < kFarReach) W.far_walls.push_back(g);
                }
            });
        }
    }

    sound_space::Space s;
    // What may give the one echo: the best of the faces found (how good, how far, which way).
    float echo_face = 0.0f, echo_r = 0.0f; glm::vec2 echo_dir(0.0f);
    auto echo = [&](float face, float r, glm::vec2 dir) {
        const float score = face * (1.0f - r / 400.0f);
        if (score > echo_face * (1.0f - echo_r / 400.0f)) { echo_face = face; echo_r = r; echo_dir = dir; }
    };

    // The land.
    float land = 0.0f;
    static const float kR[6] = { 10.0f, 20.0f, 35.0f, 60.0f, 100.0f, 160.0f };
    for (int k = 0; k < 8; ++k) {
        const float a = (float(k) + 0.25f) * 0.78539816f;
        const glm::vec2 dir(std::cos(a), std::sin(a));
        float up = 0.0f;
        for (float r : kR) {
            const float h = (std::max)(sample_terrain_height(ear.x + dir.x * r, ear.z + dir.y * r), rt_.water_level);
            const float rise = h - ear.y;
            up = (std::max)(up, rise / r);
            // a face: at least a few metres above the ear and steep to look at (20 degrees and more)
            echo(std::clamp(rise / 6.0f, 0.0f, 1.0f) * std::clamp(rise / r / 0.36f, 0.0f, 1.0f), r, dir);
        }
        land += std::clamp(up / 0.45f, 0.0f, 1.0f) / 8.0f;       // (the horizon 24 degrees up in every direction: closed)
    }

    // Walls: 8 rays of 40 m at the ear's height.
    float walls = 0.0f;
    int   sides = 0;        // ... and how many of them end within 15 m (a room has most)
    for (int k = 0; k < 8; ++k) {
        const float a = float(k) * 0.78539816f;
        const glm::vec2 dir(std::cos(a), std::sin(a));
        const glm::vec3 to = ear + glm::vec3(dir.x, 0.0f, dir.y) * 40.0f;
        float t = 2.0f;
        for (const collision::AABB& w : E.walls) {
            if (inside(ear, w)) continue;
            const float u = segment_box(ear, to, w);
            if (u >= 0.0f) t = (std::min)(t, u);
        }
        if (t > 1.0f) continue;
        const float r = t * 40.0f;
        walls += (1.0f - 0.6f * t) / 8.0f;
        if (r < 15.0f) ++sides;
        if (r > 8.0f) echo(0.7f, r, dir);
    }

    // A roof over the ear (and so: in a room, or under a canopy).
    bool roof = false;
    {
        std::vector<Shelter> sh;
        shelters_near(ear, 1.0f, sh, 4);
        for (const Shelter& r : sh)
            if (ear.x > r.lo.x && ear.x < r.hi.x && ear.z > r.lo.y && ear.z < r.hi.y && ear.y < r.top) { roof = true; E.room_lo = r.lo; E.room_hi = r.hi; }
    }
    // (a room: walls on most sides - the level's boxes, or a mesh building's walls the physics rays meet)
    const bool room = roof && (sides >= 5 || closed_sides(ear, E, physics_.get(), [this](float x, float z) { return sample_terrain_height(x, z); }) >= 5);
    E.room = room; E.roof = roof;

    // The stone bridge over the ear.
    float bridge = 0.0f;
    if (home && bridge_placed_) {
        const float deck = game::stone_bridge_deck_height(bridge_a_, bridge_b_, 2.0f * castle_road_.half_width, ear.x, ear.z);
        if (deck > ear.y + 0.8f) bridge = 1.0f;
    }

    // WHAT STANDS CLOSE, BY THE PHYSICS (2026-12-12, agent "carsnd"): the level's boxes above know only the home
    // level's walls; a road bridge's deck, an underpass, a mesh building's wall, a cliff of rock are colliders
    // of the physics' static world. One ray up (a deck or a roof within 25 m: `over`, also an echo straight
    // down again) and eight round the ear at its height (a face within 25 m that is not the ground: `beside`).
    // Nine rays four times a second. They give Space::close - the own car's share of the echo (sound_space.h
    // kRiddenClose) - and an overhead deck counts as the stone bridge does.
    float over = 0.0f, beside = 0.0f;
    if (physics_) {
        const PhysicsWorld::RayHit up = physics_->raycast_static(ear + glm::vec3(0.0f, 0.3f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 25.0f);
        if (up.hit && up.distance > 0.5f) over = 1.0f - std::clamp((up.distance - 6.0f) / 19.0f, 0.0f, 1.0f);
        for (int k = 0; k < 8; ++k) {
            const float a = (float(k) + 0.5f) * 0.78539816f;
            const glm::vec3 dir(std::cos(a), 0.0f, std::sin(a));
            const PhysicsWorld::RayHit h = physics_->raycast_static(ear, dir, 25.0f);
            if (!h.hit || h.distance < 0.3f || std::abs(h.normal.y) > 0.7f || h.position.y < sample_terrain_height(h.position.x, h.position.z) + 0.8f) continue;
            beside += (1.0f - h.distance / 25.0f) / 8.0f;
            if (h.distance > 8.0f) echo(0.6f, h.distance, glm::vec2(dir.x, dir.z));
        }
    }
    bridge = (std::max)(bridge, over);
    E.close = std::clamp(0.8f * over + 1.6f * beside + 0.6f * walls, 0.0f, 1.0f);

    // The woods round the ear.
    float wood = 0.0f;
    for (int k = 0; k < 5; ++k) {
        const glm::vec2 o = k == 0 ? glm::vec2(0.0f) : 22.0f * glm::vec2(std::cos(float(k) * 1.5707963f), std::sin(float(k) * 1.5707963f));
        const float x = ear.x + o.x, z = ear.z + o.y;
        wood += 0.2f * std::clamp(world_forest(x, z, sample_terrain_height(x, z), 1.0f, rt_.water_level), 0.0f, 1.0f);
    }

    s.amount  = std::clamp(kOpenAmount + kLandAmount * land + kWallAmount * walls + kWoodAmount * wood + kBridgeAmount * bridge + (roof ? 0.15f : 0.0f), 0.0f, 0.9f);
    s.decay_s = std::clamp(0.35f + 1.5f * land + 0.5f * walls + 0.3f * wood + 0.6f * bridge, 0.3f, 2.4f);
    s.early   = std::clamp(0.15f + 1.2f * walls + 0.8f * bridge + 0.3f * land + (roof ? 0.4f : 0.0f), 0.0f, 1.0f);
    s.damp_hz = glm::mix(4500.0f, 1800.0f, wood) + 1500.0f * (std::max)(walls, bridge);        // (leaves take the highs; stone and concrete give them back)
    if (echo_face > 0.15f && echo_r > 0.0f) {
        const glm::vec3 f = player_.forward();
        const glm::vec2 right = glm::vec2(-f.z, f.x) / (std::max)(std::sqrt(f.x * f.x + f.z * f.z), 0.05f);
        s.slap_s   = 2.0f * echo_r / sound_space::kSpeedOfSound;        // (there and back)
        s.slap     = 0.45f * echo_face;
        s.slap_pan = std::clamp(glm::dot(echo_dir, right), -1.0f, 1.0f);
    }
    // (the cabin's and the room's walls are each source's own now - what is between, sound_occlusion;
    // with VIBE_NO_SOUND_OCCL=1 they muffle everything alike, as before)
    if (cabin)     { if (E.occl_off) { s.outside_gain = 0.45f; s.outside_hz = 1400.0f; } }   // (the driver's seat)
    else if (room) {       // (behind walls and glass; and a furnished room is no hall: what comes in from outside does not ring)
        if (E.occl_off) { s.outside_gain = 0.50f; s.outside_hz = 1800.0f; }
        s.slap = 0.0f;
        s.amount = (std::min)(s.amount, 0.25f); s.decay_s = (std::min)(s.decay_s, 0.5f);
    }
    // (in the seat the cabin's glass and body stand between the driver and what comes back: a little less)
    s.close = E.close * (cabin ? 0.7f : 1.0f);
    E.space = s;
    E.echo_land = land; E.echo_walls = walls;
    // THE HILLS (2026-12-11, for a far shot's rolling echoes - engine/gun_sound.h): the land out to a kilometre in
    // 12 directions - how much of the horizon stands above the ear, and how uneven the land is (a hilltop above a
    // valley has slopes all round it too). Once a second, or at once after a jump of 50 m (a test hook, a respawn).
    if ((E.hills_wait -= 0.25f) <= 0.0f || glm::distance(glm::vec2(ear.x, ear.z), E.hills_at) > 50.0f) {
        E.hills_wait = 1.0f; E.hills_at = glm::vec2(ear.x, ear.z);
        float horizon = 0.0f, spread = 0.0f;
        E.echo_hills = gun_sound::hills_measure(ear.x, ear.y, ear.z, rt_.water_level, [this](float x, float z) { return sample_terrain_height(x, z); }, &horizon, &spread);
        if (static const bool lg = std::getenv("VIBE_LOG_GUNSFX") != nullptr; lg)
            log::infof("[gunsfx] surroundings at (%.0f, %.0f): hills %.2f (horizon %.2f, relief %.0f m), land %.2f, walls %.2f",
                       double(ear.x), double(ear.z), double(E.echo_hills), double(horizon), double(spread), double(land), double(walls));
    }
    audio_->set_space(s);

    if (static const bool lg = std::getenv("VIBE_LOG_SOUND_SPACE") != nullptr; lg && E.looks++ % 8 == 0)
        log::infof("[sound-space] surroundings: land %.2f, walls %.2f (%d sides near, %zu boxes), woods %.2f, bridge %.2f (overhead %.2f), near %.2f, roof %d, room %d, cabin %d -> amount %.2f, tail %.2f s, early %.2f, damping %.0f Hz, echo %.2f after %.0f ms from %+.2f, close %.2f, outside x %.2f through %.0f Hz",
                   double(land), double(walls), sides, E.walls.size(), double(wood), double(bridge), double(over), double(beside), int(roof), int(room), int(cabin), double(s.amount), double(s.decay_s), double(s.early), double(s.damp_hz),
                   double(s.slap), double(s.slap_s * 1000.0f), double(s.slap_pan), double(s.close), double(s.outside_gain), double(s.outside_hz));
}

}  // namespace vibe
