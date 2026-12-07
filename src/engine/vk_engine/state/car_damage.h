#pragma once
// Car damage, the engine's side (vk_engine/car_damage.cpp; the maths: engine/car_damage.h). What is
// kept per kind of car (its body's vertices, the cage they are bound to) and per damaged car (its
// damage, its own bent copies of the meshes, its fallen pieces). A car never struck has nothing
// here and costs nothing. vk_engine.h holds a pointer (private_state.cpp makes and frees it).
#include "engine/vk_engine.h"
#include "engine/car_damage.h"
#include "engine/mesh.h"

#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace vibe {

struct VulkanEngine::CarDamageState {
    // One kind of car (a model folder): filled by jeep_load, bound to its cage at the first blow.
    struct Model {
        car_damage::Shape  shape;
        car_damage::Pieces pieces;
        float toughness = 1.0f;
        // every drawn part of the body that bends (the body's, the doors', the pieces'): where it is
        // in a car's run of jeep_draw_ (from draw_first), which piece, its vertices as built
        struct Part { size_t offset = 0; int piece = 0; std::vector<Vertex> verts; std::vector<uint32_t> idx; };
        std::vector<Part> parts;
        car_damage::Cage cage;                                      // as built (made at the first blow: cheap)
        std::vector<car_damage::Frame> rest_f;
        std::vector<std::vector<car_damage::Bind>> bind;            // per part, per vertex (a worker thread)
        // the skin's shading after a bend: every vertex in a group with those at its place facing its way
        // (a smooth surface's corners share one; a hard edge's two sides do not), and the group's normal
        // from the faces round it as built - a bent group's normal turns as its faces do (vertices())
        std::vector<std::vector<int>> group;
        std::vector<glm::vec3> group_n0;
        std::future<std::vector<std::vector<car_damage::Bind>>> binding;
        bool bound = false;
    };
    std::unordered_map<std::string, std::shared_ptr<Model>> models;     // by folder

    // One damaged car (by its JeepState).
    struct Car {
        std::shared_ptr<Model> model;
        car_damage::State st;
        uint32_t changes = 0, drawn = 0;          // counts up with every change here; what the meshes show
        float    since_upload = 10.0f;
        // its own bent copies of model->parts, two sets (one drawn while the other is written: no
        // wait for the frames in flight); cur: the set jeep_draw_ shows, -1 the kind's shared meshes
        std::vector<CastleMeshGpu> own[2];
        int       cur = -1;
        uint64_t  swap_frame = 0;
        // a write under way: the vertices being bent (a worker), then the GPU's copy and build (a fence)
        std::future<std::vector<std::vector<Vertex>>> bending;
        uint32_t  bending_changes = 0, pending_changes = 0;
        int       pending_set = -1;
        VkCommandBuffer cb = VK_NULL_HANDLE;
        VkFence   fence = VK_NULL_HANDLE;
        std::vector<std::pair<VkBuffer, VmaAllocation>> temp;      // staging and scratch, freed when the fence is done
        double    bend_ms = 0.0;
        std::vector<CastleMeshGpu> orig;          // what jeep_draw_ had there (the kind's shared meshes)
        // fallen pieces: the body that tumbles (0: none - lying still, or not made here), where the
        // piece's middle is in the car's frame, its place in the world, how long it has lain
        uint32_t  debris[car_damage::kPieces] = {};
        glm::mat4 debris_xf[car_damage::kPieces]{};
        float     debris_t[car_damage::kPieces] = {};
        uint16_t  lost_seen = 0;                  // pieces whose falling off was handled here
        uint8_t   windows_seen = 0;               // windows whose breaking was shown here (the glass's pieces)
        uint32_t  wdebris[4] = {};                // wheels that came off: the body that rolls (0: none), its place, how long
        glm::mat4 wdebris_xf[4]{};
        float     wdebris_t[4] = {};
        bool      wheel_told[4] = {};             // the simulated car was told the wheel is gone
        double    win_shot_at[6] = {};            // (a bolt is tested step after step: the same one again within a moment is not another)
        float     scrape_t = 0.0f;                // contacts that go on are taken at most every 0.1 s
        float     net_t = 0.0f;                   // seconds to its next state on the network
        uint32_t  net_sent = 0xFFFFFFFFu;
        uint32_t  physics_synced = 0;             // the changes the simulated cage-driven car has been told of (its beams' rest)
        bool      placed_dirty = true;            // its pieces must be placed again (a parked car)
        bool      morph_pending = false;          // its cage was dented by a blow: the simulated cage is to take that shape
        std::vector<glm::vec3> draw_pos;          // the cage's shape as drawn: it follows the real one a quarter of the way per write
        float     engine = 1.0f;                  // the engine's health 0..1 (car_engine_health: from the cage's crush; cached for engine_gen)
        uint32_t  engine_gen = 0xFFFFFFFFu;
        float     smoke_acc = 0.0f;               // the bonnet's smoke still owed (puffs)
        // LASER SHOTS (car_shot.cpp): the blast shown, the flames and sparks owed, the wreck's paint (kept to put back
        // when an NPC car's model is lent to another), the pieces thrown by the blast
        bool      exploded_seen = false;
        float     fire_acc = 0.0f, spark_acc = 0.0f, since_blast = 0.0f;
        bool      blackened = false;
        std::vector<glm::vec3> tint0, fallback0;
        std::vector<int>       tex0;              // (and the paint's material: a charred body has no clear coat - jeep.cpp THE PAINT'S FINISH)
        uint16_t  blasted = 0;
        // CRASH SPECTACLE (car_crashfx.cpp, 2026-12-05): a torn-off wheel's start as its owner told it (else worked out
        // here), its body's half width (the body's frame is at its inner face); the fire's emitters and light, the
        // scrape's; what has been told to the other machines (Event::CarFx)
        glm::vec3 wthrow_v[4]{}, wthrow_w[4]{};
        bool      wthrow_set[4] = {};
        float     wbody_hh[4] = {};
        float     last_closing = 0.0f;            // the hardest blow of the last moment (how hard a wheel is thrown)
        float     ff_flame = 0.0f, ff_smoke = 0.0f, ff_ember = 0.0f, ff_scrape = 0.0f, ff_dust = 0.0f;
        uint64_t  flame_vol_frame = 0;            // the frame its flames last went into the smoke volume (car_smoke.cpp, 2026-12-07): car_crashfx.cpp then emits no flame sprites
        float     fire_light = 0.0f, scrape_light = 0.0f;
        glm::vec3 fire_at{0.0f}, scrape_at{0.0f};
        bool      fire_decided = false;           // a dead engine's chance was taken (once)
        float     fire_check_t = 0.0f;
        uint16_t  fx_wheels_sent = 0;
        uint8_t   fx_crack_sent[6] = {};
        uint8_t   fx_windows_sent = 0, fx_fire_sent = 0;
    };
    std::unordered_map<const void*, std::unique_ptr<Car>> cars;
    const void* self_bending = nullptr;        // the car whose cage the physics simulates (it bends by itself: hit() does not push its cage)
    Car* car(const VulkanEngine::JeepState& J, bool make);          // its damage (made, with its kind's cage, when `make`)
    const car_damage::Cage* cage_of(const std::string& dir);      // a kind's cage as built (made now if it is not yet: cheap)
    // one contact on car J: `p` world, `n_out` the way out of J toward what it touched; true: it changed
    bool hit(const VulkanEngine::JeepState& J, glm::vec3 p, glm::vec3 n_out, float closing, float slide, const char* what);
    // THE SOUND of the blows (2026-11-30): what hit() was given this frame; sound() plays the hardest
    // of them (a knock, a crash by how fast they met) and a scrape while one lasts, at the place struck.
    struct Bang { glm::vec3 p; float closing, slide; };
    std::vector<Bang> bangs;
    struct FxHit { glm::vec3 p, n_out; float closing; };      // (hit(): the hard blows of this frame - their spark showers: car_crashfx.cpp)
    std::vector<FxHit> fx_hits;
    float bang_wait = 0.0f, scrape_wait = 0.0f;
    int   sounds = 0;                             // 0 not asked for yet, 1 there, -1 none
    uint32_t sound_rng = 0x3C6EF372u;
    // (the simulated car's own blows: its velocity a frame ago and whose it was; no second deal within struck_t seconds of a blow dealt - car_damage_tick, cars_collide)
    glm::vec3 blow_v{0.0f}; const void* blow_car = nullptr; float struck_t = 0.0f;
    float dealt_t = 0.0f, dealt_v = 0.0f;              // the simulated car's last blow dealt from its contacts: seconds left of that crash, its speed in (car_damage_tick)
    int blow_skip = 0;      // (tests that throw the car: for so many ticks its change of speed is no blow - no dent, no shake)
    float air_t = 0.0f; glm::vec3 air_v{0.0f};         // the simulated car: seconds with no wheel down, its velocity then (a hard landing: car_damage_tick)
    uint32_t crash_seq = 0; glm::vec3 crash_p{0.0f};   // a crash was heard (sound()): counts up, and where - THE CROWD takes it as a threat (npc_world.cpp)
    void sound(class WorldSound& world, class AudioEngine& audio, float dt);
    static std::vector<std::vector<Vertex>> vertices(const Model& M, const car_damage::State& st);     // the bending meshes as a damage says (a worker thread)
    // each shading group's normal from the faces round it (area-weighted), for the parts' positions `pos`
    static void group_normals(const Model& M, const std::vector<std::vector<glm::vec3>>& pos, std::vector<glm::vec3>& out, size_t n);
    VkCommandPool pool = VK_NULL_HANDLE;           // (the writes' command buffers)
    std::vector<uint8_t> flag;                    // per jeep_draw_ entry: 1 = a damaged car's (tex_params.w -2: its scratches)
    std::vector<PhysicsWorld::VehicleContact> contacts;
    uint64_t uploads = 0;                         // (the ray-tracing structure's signature)
    // cost (VIBE_LOG_CAR_DAMAGE)
    double ms_tick = 0.0, ms_upload = 0.0, ms_bind = 0.0;
    int    n_hits = 0, n_upload = 0;
};

}  // namespace vibe
