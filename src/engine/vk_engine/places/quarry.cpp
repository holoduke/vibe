// THE SANDSTONE QUARRY in the game (2026-12-01). Its place and ground: engine/quarry.h (+ the shader twin
// shaders/quarry_region.glsl); its haul road: engine/highway.cpp build_quarry_road; the model:
// tools/quarry/make_quarry.py -> assets/quarry/quarry.mesh, .col, .nav; its lorries' loop: npc/quarry.h.
//
//   quarry_init        at start-up, from quarry.col (a few kilobytes): colliders, floodlights, cabin
//                      lamps, roofs (rain stays out), what makes a noise
//   quarry_poll        every frame: THE MODEL IS STREAMED (as the airfield's) - read on a worker when the
//                      eye comes within 1.6 km of the yard (home's chart only), made into GPU parts four a
//                      frame, swapped in; given back beyond 2.1 km (12 frames for the frames in flight)
//   quarry_parts / quarry_colliders / quarry_lamps_near   drawn and traced; a walker's and a car's boxes;
//                      the floodlights at night (descriptors.cpp: the lamp list)
//   quarry_tick        the lorries (npc/quarry.h): made once the roads are built, stepped as fast as the
//                      NPC world, sent by the host (kMsgQuarry); the crusher's sound; dust
//   quarry_views       the lorries as NPC cars of the kind kTipper after the NPC world's and the ambulances'
//                      views (jeep.cpp lends them the tipper's model, orange)
//   quarry_place_loads the heap in each body (one drawn part a lorry, on the lent model's body)
//   quarry_obstacles   the traffic keeps clear of them
// The workers are the NPC world's: assets/quarry/quarry.nav is an added site ("dress worker": high-vis and
// hard hats - npc::Dress::Worker), so they are there only while a player is near.
//
// Hooks: VIBE_NO_QUARRY=1 (no model, lorries or people; the ground and the haul road stay),
// VIBE_LOG_QUARRY=1 (streaming; every 5 s every lorry's phase, place, load, drive left),
// VIBE_QUARRY_LORRIES=<n> (how many, at most npc::Quarry::kFleet).
#include "engine/vk_engine/internal.h"
#include "engine/resource.h"
#include "engine/vk_engine/server_world.h"
#include "engine/jobs.h"
#include "engine/far_model.h"
#include "engine/world_places.h"
#include "engine/vk_engine/state/quarry.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/quarry.h"
#include "engine/terrain.h"
#include "engine/log.h"
#include "engine/cpu_prof.h"
#include "engine/highway.h"
#include "engine/globe.h"
#include "engine/gpu_particles.h"
#include "engine/car_smoke.h"
#include "engine/smoke_volume.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/world_sound.h"
#include "engine/net/net.h"
#include "npc/car_kinds.h"
#include "npc/works.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace vibe {

// THE CRUSHER'S SOUND, made as it plays (no recording): a jaw crusher's low grinding roar (brown noise
// through a slow wobble at the jaw's stroke, ~4.2 a second), a knock at each stroke, stones cracking
// now and then (short bright bursts), the screen's rattle above it.
struct CrusherSynth {
    static constexpr int kRate = 32000;
    uint32_t s = 0x9E3779B9u;
    float brown = 0.0f, lp = 0.0f, hp_prev = 0.0f, phase = 0.0f, crack = 0.0f, crack_lp = 0.0f, rattle = 0.0f;
    float u() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 8388608.0f - 1.0f; }
    size_t read(float* out, size_t frames) {
        const float sr = float(kRate);
        for (size_t i = 0; i < frames; ++i) {
            const float w = u();
            brown = std::clamp(brown * 0.996f + w * 0.05f, -1.0f, 1.0f);
            phase += 4.2f / sr; if (phase >= 1.0f) phase -= 1.0f;
            const float stroke = 0.65f + 0.35f * std::sin(6.2831853f * phase);
            const float knock = std::exp(-phase * 28.0f) * (0.6f + 0.4f * std::sin(6.2831853f * 70.0f * phase));
            if (crack <= 0.0f && u() > 0.99965f) crack = 0.04f + 0.08f * (0.5f + 0.5f * u());
            float c = 0.0f;
            if (crack > 0.0f) { crack -= 1.0f / sr; c = w * (crack * 12.0f); }
            crack_lp += (c - crack_lp) * 0.35f;
            rattle += ((u() > 0.0f ? 1.0f : -1.0f) * 0.5f - rattle) * 0.6f;
            const float rat = rattle * (0.5f + 0.5f * std::sin(6.2831853f * phase * 6.0f)) * 0.12f;
            lp += (brown * stroke - lp) * 0.08f;
            out[i] = std::clamp(lp * 1.8f + knock * 0.35f * w + crack_lp * 0.9f + rat, -1.0f, 1.0f);
        }
        return frames;
    }
};

namespace {
size_t crusher_read(void* u, float* out, size_t n) { return static_cast<CrusherSynth*>(u)->read(out, n); }
constexpr float kIn = 1600.0f, kOut = 2100.0f;        // metres from the yard and pit: streamed in / given back
constexpr float kSiteBox[4] = { -600.0f, 350.0f, -330.0f, 480.0f };
const glm::vec3 kAway(0.0f, -20000.0f, 0.0f);
bool q_off() { static const bool off = std::getenv("VIBE_NO_QUARRY") != nullptr; return off; }
bool q_log() { static const bool on = std::getenv("VIBE_LOG_QUARRY") != nullptr; return on; }

struct QMat { const char* name; int tex; glm::vec3 tint; float tile; glm::vec3 emissive; bool full_emissive, by_day; };
// Slots: 24 concrete, 26 oak, 40 ribbed cladding (the station's and the airfield's sets); -1 painted,
// -2 bare steel, -3 glass, -4 chrome.
const QMat kQMats[] = {
    { "q_steel",    -2, { 0.40f, 0.41f, 0.43f }, 1.0f, {}, false, false },
    { "q_steel_y",  -1, { 0.78f, 0.58f, 0.06f }, 1.0f, {}, false, false },
    { "q_paint_g",  -1, { 0.12f, 0.26f, 0.16f }, 1.0f, {}, false, false },
    { "q_paint_y",  -1, { 0.84f, 0.62f, 0.05f }, 1.0f, {}, false, false },
    { "q_paint_b",  -1, { 0.05f, 0.11f, 0.28f }, 1.0f, {}, false, false },
    { "q_paint_w",  -1, { 0.82f, 0.82f, 0.80f }, 1.0f, {}, false, false },
    { "q_paint_r",  -1, { 0.60f, 0.05f, 0.04f }, 1.0f, {}, false, false },
    { "q_paint_k",  -1, { 0.03f, 0.03f, 0.03f }, 1.0f, {}, false, false },
    { "q_guard",    -1, { 0.80f, 0.60f, 0.05f }, 1.0f, {}, false, false },
    { "q_grate",    -2, { 0.34f, 0.35f, 0.36f }, 1.0f, {}, false, false },
    { "q_rubber",   -1, { 0.022f, 0.022f, 0.024f }, 1.0f, {}, false, false },
    { "q_sand",     24, { 1.70f, 1.30f, 0.86f }, 1.2f, {}, false, false },      // (the stockpiles: the concrete scan's grain, sand-coloured)
    { "q_gravel",   24, { 1.35f, 1.22f, 1.04f }, 0.7f, {}, false, false },
    { "q_sand_c",   24, { 1.80f, 1.48f, 1.04f }, 1.4f, {}, false, false },
    { "q_spoil",    -1, { 0.44f, 0.36f, 0.27f }, 1.0f, {}, false, false },
    { "q_block",    24, { 1.00f, 0.86f, 0.64f }, 2.0f, {}, false, false },
    { "q_block_raw",24, { 0.92f, 0.78f, 0.58f }, 3.0f, {}, false, false },
    { "q_concrete", 24, { 0.95f, 0.95f, 0.92f }, 4.0f, {}, false, false },
    { "q_cabin",    40, { 0.86f, 0.86f, 0.82f }, 2.0f, {}, false, false },
    { "q_cabin_d",  -1, { 0.22f, 0.24f, 0.25f }, 1.0f, {}, false, false },
    { "q_clad",     40, { 0.70f, 0.72f, 0.70f }, 2.0f, {}, false, false },
    { "q_cont",     40, { 0.12f, 0.32f, 0.60f }, 2.0f, {}, false, false },
    { "q_cont_d",   -1, { 0.07f, 0.20f, 0.40f }, 1.0f, {}, false, false },
    { "q_glass",    -3, { 0.055f, 0.085f, 0.095f }, 1.0f, {}, false, false },
    { "q_screen",   -1, { 0.5f, 0.7f, 0.9f }, 1.0f, { 0.30f, 0.50f, 0.70f }, true, true },
    { "q_desk",     -1, { 0.62f, 0.55f, 0.45f }, 1.0f, {}, false, false },
    { "q_seat",     -1, { 0.05f, 0.05f, 0.055f }, 1.0f, {}, false, false },
    { "q_wood",     26, { 0.92f, 0.82f, 0.66f }, 1.0f, {}, false, false },
    { "q_tank",     -1, { 0.10f, 0.26f, 0.13f }, 1.0f, {}, false, false },
    { "q_drum",     -1, { 0.06f, 0.18f, 0.40f }, 1.0f, {}, false, false },
    { "q_plate",    -2, { 0.38f, 0.39f, 0.40f }, 1.0f, {}, false, false },
    { "q_galv",     -2, { 0.60f, 0.61f, 0.62f }, 1.0f, {}, false, false },
    { "q_yellow",   -1, { 0.86f, 0.60f, 0.04f }, 1.0f, {}, false, false },
    { "q_black",    -1, { 0.020f, 0.020f, 0.022f }, 1.0f, {}, false, false },
    { "q_chrome",   -4, { 0.70f, 0.71f, 0.73f }, 1.0f, {}, false, false },
    { "q_tyre",     -1, { 0.020f, 0.020f, 0.021f }, 1.0f, {}, false, false },
    { "q_track",    -2, { 0.16f, 0.15f, 0.14f }, 1.0f, {}, false, false },
    { "q_lamp_w",   -1, { 1.0f, 0.97f, 0.90f }, 1.0f, { 3.4f, 3.3f, 3.0f }, true, false },
    { "q_lamp_r",   -1, { 1.0f, 0.10f, 0.06f }, 1.0f, { 3.4f, 0.30f, 0.20f }, true, true },
    { "q_lamp_g",   -1, { 0.2f, 1.0f, 0.35f }, 1.0f, { 0.5f, 6.5f, 1.2f }, true, true },
    { "q_lamp_a",   -1, { 1.0f, 0.55f, 0.05f }, 1.0f, { 3.0f, 1.6f, 0.15f }, true, true },
};
void q_dress(game::LevelMesh& m, const std::string& name, glm::vec3 base) {
    const QMat* mt = nullptr;
    for (const QMat& k : kQMats) if (name == k.name) { mt = &k; break; }
    static const QMat kDefault{ "", -1, { 0.5f, 0.5f, 0.5f }, 1.0f, {}, false, false };
    if (!mt) mt = &kDefault;
    m.tex_albedo = m.tex_normal = mt->tex;
    m.tint = mt->tint; m.fallback = mt->tex >= 0 ? mt->tint * 0.5f : mt->tint;
    m.emissive = mt->emissive; m.full_emissive = mt->full_emissive; m.lit_by_day = mt->by_day;
    m.relief = 0.0f;
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    for (auto& v : m.verts) {
        v.p += base; v.u /= mt->tile; v.v /= mt->tile;
        m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p);
    }
}
}  // namespace
// (the yards' shared materials, for the road works depot too: works_depot.cpp)
void quarry_dress(game::LevelMesh& m, const std::string& name, glm::vec3 base) { q_dress(m, name, base); }
namespace {
float box_dist(glm::vec3 eye) {
    const float dx = std::max({ kSiteBox[0] - eye.x, eye.x - kSiteBox[2], 0.0f }), dz = std::max({ kSiteBox[1] - eye.z, eye.z - kSiteBox[3], 0.0f });
    return std::sqrt(dx * dx + dz * dz);
}
// The tipper's body (tools/tipper/make_tipper.py TB_*): the floor's height, half its width, from front to back
// (engine frame: front -z).
constexpr float kBedFloor = 1.42f, kBedHW = 1.12f, kBedZ0 = 1.10f, kBedZ1 = 3.24f, kHeap = 0.95f;
}  // namespace

void VulkanEngine::quarry_init() {
    if (q_off() || quarry_) return;
    quarry_ = new QuarryState();
    QuarryState& Q = *quarry_;
    Q.base = places::home().origin("quarry", glm::vec3(quarry::kOriginX, quarry::kF, quarry::kOriginZ));      // (assets/world/home.places)
    FILE* fp = std::fopen(res::where("asset:quarry/quarry.col").c_str(), "r");
    if (!fp) { log::warnf("[quarry] assets/quarry/quarry.col missing - no works at the quarry (blender -b --python tools/quarry/make_quarry.py)"); return; }
    char line[200];
    int shelters = 0;
    const glm::vec3 b = Q.base;
    while (std::fgets(line, sizeof(line), fp)) {
        glm::vec3 p, q; float t = 0.0f; char kind[32] = {};
        if (std::sscanf(line, "box %f %f %f %f %f %f", &p.x, &p.y, &p.z, &q.x, &q.y, &q.z) == 6) Q.cols.push_back({ b + glm::min(p, q), b + glm::max(p, q) });
        else if (std::sscanf(line, "lightin %f %f %f %f", &p.x, &p.y, &p.z, &t) >= 3) Q.room_lights.push_back(glm::vec4(b + p, t > 0.0f ? t : 1.0f));
        else if (std::sscanf(line, "light %f %f %f", &p.x, &p.y, &p.z) == 3) Q.lamps.push_back(b + p);
        else if (std::sscanf(line, "shelter %f %f %f %f %f", &p.x, &p.z, &q.x, &q.z, &t) == 5) { shelters_.push_back({ glm::vec2(b.x + p.x, b.z + p.z), glm::vec2(b.x + q.x, b.z + q.z), b.y + t, 10.0f }); ++shelters; }
        else if (std::sscanf(line, "noise %31s %f %f %f", kind, &p.x, &p.y, &p.z) == 4) Q.noises.push_back({ kind, b + p });
    }
    std::fclose(fp);
    log::infof("[quarry] at (%.0f, %.0f, %.0f): %zu colliders, %zu floodlights, %zu cabin lamps, %d roofs, %zu noises (the model is streamed in within %.0f m)",
               b.x, b.y, b.z, Q.cols.size(), Q.lamps.size(), Q.room_lights.size(), shelters, Q.noises.size(), double(kIn));
}

void VulkanEngine::quarry_poll() {
    if (!quarry_) return;
    QuarryState& Q = *quarry_;
    for (auto it = Q.retired.begin(); it != Q.retired.end();) {
        if (--it->first > 0) { ++it; continue; }
        destroy_mesh_parts(it->second);
        it = Q.retired.erase(it);
    }
    if (!scene_desc_set_) return;
    // THE FAR STAND-IN (engine/far_model.h, 2026-12-07; VIBE_NO_FAR_STANDIN=1: none, as before): read and made on a worker
    // once, from the first frame; drawn while the model is not in (quarry_parts below).
    if (!Q.far_asked && !std::getenv("VIBE_NO_FAR_STANDIN")) {      // VIBE_NO_FAR_STANDIN=1: the airfield, the quarry and the works depot are not drawn at all beyond their model's reach (before 2026-12-07)
        Q.far_asked = true;
        const glm::vec3 base = Q.base;
        Q.far_job = std::async(std::launch::async, [base]() { jobs::Background bg;
            std::vector<game::LevelMesh> ms;
            for (auto& g : game::load_mesh_groups(res::where("asset:quarry/quarry.mesh").c_str())) {
                q_dress(g.mesh, g.name, base);
                ms.push_back(std::move(g.mesh));
            }
            // (shown beyond kOut: an error of a thousandth of the distance is under half a pixel there; what is smaller than
            //  about a pixel across is left out)
            far_model::Stats st;
            std::vector<game::LevelMesh> fm = far_model::build(ms, 0.001f * kOut, 0.0015f * kOut, &st);
            log::infof("[quarry] far stand-in: %zu of %zu groups, %zu of %zu triangles, in %zu parts (one a material)", st.groups_kept, st.groups_in, st.tris_out, st.tris_in, fm.size());
            return fm;
        });
    } else if (Q.far_job.valid() && Q.far_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        for (const game::LevelMesh& m : Q.far_job.get()) Q.far_parts.push_back(make_mesh_part(m));
        build_mesh_part_blas(Q.far_parts);
        ++hw_gen_;
    }
    const bool home = globe::current().home;
    const float d = home ? box_dist(player_.eye_position()) : 1e9f;
    switch (Q.stage) {
    case QuarryState::Out:
        if (d < kIn) {
            const glm::vec3 base = Q.base;
            Q.job = std::async(std::launch::async, [base]() { jobs::Background bg;
                std::vector<game::MeshGroup> g = game::load_mesh_groups(res::where("asset:quarry/quarry.mesh").c_str());
                for (auto& m : g) q_dress(m.mesh, m.name, base);
                return g;
            });
            Q.stage = QuarryState::Reading;
            if (q_log()) log::infof("[quarry] reading the model (%.0f m from the yard)", double(d));
        }
        break;
    case QuarryState::Reading:
        if (Q.job.valid() && Q.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            Q.groups = Q.job.get();
            if (Q.groups.empty()) {
                if (!Q.warned) log::warnf("[quarry] assets/quarry/quarry.mesh missing - the quarry is bare ground (blender -b --python tools/quarry/make_quarry.py)");
                Q.warned = true;
                Q.stage = QuarryState::In;
                break;
            }
            Q.next = 0; Q.building.clear(); Q.tris = 0;
            Q.stage = QuarryState::Building;
        }
        break;
    case QuarryState::Building: {
        if (d > kOut) { destroy_mesh_parts(Q.building); Q.groups.clear(); Q.stage = QuarryState::Out; break; }
        for (int k = 0; k < 4 && Q.next < Q.groups.size(); ++k, ++Q.next) {
            const game::LevelMesh& lm = Q.groups[Q.next].mesh;
            if (lm.idx.empty()) continue;
            std::vector<CastleMeshGpu> one;
            one.push_back(make_mesh_part(lm));
            // (the floodlights' faces: four times as bright, and still dimmed by day - castle_mesh.cpp reads .a 1.25 so)
            if (Q.groups[Q.next].name == "q_lamp_w") one[0].emissive = glm::vec4(glm::vec3(one[0].emissive) * 4.0f, 1.25f);
            build_mesh_part_blas(one);
            Q.building.push_back(one[0]);
            Q.tris += lm.idx.size() / 3;
        }
        if (Q.next < Q.groups.size()) break;
        Q.parts = std::move(Q.building); Q.building.clear(); Q.groups.clear(); Q.groups.shrink_to_fit();
        Q.stage = QuarryState::In;
        ++hw_gen_;
        log::infof("[quarry] the model is in: %zu parts, %zu triangles (%.0f m from the yard)", Q.parts.size(), Q.tris, double(d));
        break; }
    case QuarryState::In:
        if (d > kOut) {
            if (!Q.parts.empty()) { Q.retired.emplace_back(12, std::move(Q.parts)); Q.parts.clear(); ++hw_gen_; }
            Q.stage = QuarryState::Out;
            log::infof("[quarry] the model given back (%.0f m from the yard)", double(d));
        }
        break;
    }
}

void VulkanEngine::quarry_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!quarry_ || !globe::current().home) return;
    if (quarry_->stage != QuarryState::In) { for (const CastleMeshGpu& p : quarry_->far_parts) out.push_back(&p); return; }      // (its far stand-in: engine/far_model.h)
    for (const CastleMeshGpu& p : quarry_->parts) out.push_back(&p);
}

const std::vector<collision::AABB>& VulkanEngine::quarry_colliders() const {
    static const std::vector<collision::AABB> none;
    // (2026-12-07, the engine round: COLLISION BEFORE THE PICTURE - the boxes are read at start-up from the
    //  sidecar and do not depend on the model being on the card. They were given only while the model was in,
    //  so a car set down there by the travel menu, the NPC systems' paths while the player was far, and the
    //  server module had no buildings here. Only a model found missing (a broken install) takes them away.)
    if (!quarry_ || quarry_->warned || !globe::current().home) return none;
    return quarry_->cols;
}

void VulkanEngine::quarry_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out) const {
    if (!quarry_ || quarry_->stage != QuarryState::In || quarry_->parts.empty() || !globe::current().home) return;
    for (const glm::vec3& p : quarry_->lamps) if (glm::distance(p, eye) < reach) out.push_back(p);
    for (const glm::vec4& p : quarry_->room_lights) if (glm::distance(glm::vec3(p), eye) < std::min(reach, 150.0f)) out.push_back(glm::vec3(p));
}

void VulkanEngine::quarry_destroy() {
    if (!quarry_) return;
    if (quarry_->snd && world_sound_) world_sound_->stream_stop(quarry_->snd);
    if (quarry_->job.valid()) quarry_->job.wait();
    if (quarry_->far_job.valid()) quarry_->far_job.wait();
    destroy_mesh_parts(quarry_->far_parts);
    destroy_mesh_parts(quarry_->parts);
    destroy_mesh_parts(quarry_->building);
    for (auto& r : quarry_->retired) destroy_mesh_parts(r.second);
    delete quarry_;
    quarry_ = nullptr;
}

void VulkanEngine::quarry_obstacles(std::vector<npc::Obstacle>& obs) const {
    if (!quarry_) return;
    for (size_t k = 0; k < quarry_->units.size(); ++k) {
        const npc::Quarry::Unit& u = quarry_->units[k];
        if (highway::distance(u.pos.x, u.pos.z) > 20.0f) continue;
        npc::Obstacle o;
        o.id = 61000u + uint32_t(k); o.pos = u.pos; o.yaw = u.yaw;
        o.vel = glm::vec3(std::sin(u.yaw), 0.0f, -std::cos(u.yaw)) * u.speed;
        o.half_w = 1.02f; o.half_l = 3.20f;
        obs.push_back(o);
    }
}

// The lorries: made once the roads are there; stepped; sent by the host; the crusher's sound; the dust.
void VulkanEngine::quarry_tick(float dt, float fast) {
    if (!quarry_) return;
    QuarryState& Q = *quarry_;
    if (!Q.sim && !Q.tried) {
        if (!highway::ready()) return;
        Q.tried = true;
        const int road = highway::quarry_road_line();
        if (road < 0) { log::warnf("[quarry] no haul road (highway.cpp build_quarry_road) - no lorries"); return; }
        auto G = [this](float x, float z) { return glm::vec3(x, people_ground(x, z), z); };
        npc::QuarrySite S;
        // THE YARD'S WAYS (engine/quarry.h; the model leaves them clear: tools/quarry/make_quarry.py LOAD,
        // WEIGH, LANES): in along z 388 from the gate, round at the west end, east along z 400 to the
        // loading bay at x -445; on over the weighbridge at x -363; out of the gate onto the road's out-lane.
        for (glm::vec2 p : { glm::vec2(-343.0f, 388.6f), glm::vec2(-352.0f, 388.2f), glm::vec2(-420.0f, 388.0f), glm::vec2(-458.0f, 388.0f), glm::vec2(-466.0f, 389.5f),
                             glm::vec2(-470.5f, 394.0f), glm::vec2(-466.0f, 398.5f), glm::vec2(-458.0f, 400.0f), glm::vec2(-450.0f, 400.0f), glm::vec2(-445.0f, 400.0f) })
            S.in.push_back(G(p.x, p.y));
        for (glm::vec2 p : { glm::vec2(-430.0f, 400.0f), glm::vec2(-400.0f, 400.0f), glm::vec2(-363.0f, 400.0f) }) S.out.push_back(G(p.x, p.y));
        for (glm::vec2 p : { glm::vec2(-354.0f, 400.0f), glm::vec2(-347.0f, 398.5f), glm::vec2(-342.5f, 393.5f), glm::vec2(-341.5f, 391.4f) }) S.exit.push_back(G(p.x, p.y));
        S.yard = glm::vec4(quarry::kYard[0], quarry::kYard[1], quarry::kYard[2], quarry::kYard[3]);
        // THE DROPS: building works at the far end of the south highway, and a lay-by far out on the course
        float len = 0.0f, lo = 0.0f, hi = 0.0f, st = 0.0f; int south = -1;
        if (highway::south_highway(len, lo, hi, st, south) && south >= 0) S.drops.push_back(highway::line_points(south)[highway::line_points(south).size() - 12]);
        // (2026-12-01: NOT the tower's side road any more - the owner: "lots of mine trucks near the four luxury
        //  buildings, why is that?" - ten lorries queued and tipped sand in front of the houses. The second drop is a
        //  lay-by far out on the course, 55 % of the way round from its start: open country.)
        { const auto& P = highway::line_points(0); if (P.size() > 100) S.drops.push_back(P[size_t(double(P.size()) * 0.55)]); }
        if (S.drops.empty()) S.drops.push_back(highway::line_points(0).front());
        std::vector<npc::RoadGraph::LineIn> lines;
        int lane_li = -1;
        for (int li = 0; li < highway::line_count(); ++li) {
            npc::RoadGraph::LineIn L;
            L.pts = highway::line_points(li);
            L.closed = li == 0;
            const float w = highway::line_width(li);
            L.lane = highway::line_is_ramp(li) ? 0.0f : w < 0.45f ? 1.5f : (w < 0.9f ? 1.4f : 1.9f);
            L.half_w = 5.5f * w;                                 // (the asphalt: 5.5 in a road's own measure - highway.h)
            // (2026-12-01: a ramp is ONE-WAY, in its driving order - R4 and R3 are stored against it: highway.h ramp_line)
            for (int r = 0; r < 4; ++r) if (highway::ramp_line(r) == li) { L.oneway = true; if (r >= 2) std::reverse(L.pts.begin(), L.pts.end()); }
            // (a ONE-LANE road - the castle lane: the lorries keep 1.5 m right of its middle, on its shoulder, and
            //  where two meet the empty one waits: npc/quarry.h QuarrySite::narrow)
            if (!highway::line_is_ramp(li) && w < 0.45f) { S.narrow.push_back(L.pts); lane_li = li; }
            lines.push_back(std::move(L));
        }
        // VIBE_QUARRY_TEST_TIP=1: the only drop is on the castle lane's verge 300 m from the haul road's T, and lorry 4
        // is put 45 m short of it (a lorry tips near home within a few seconds: test shots, VIBE_QUARRY_CAM=tip)
        static const bool test_tip = std::getenv("VIBE_QUARRY_TEST_TIP") != nullptr;
        if (test_tip && lane_li >= 0) {
            const auto& P = highway::line_points(lane_li);
            const glm::vec3 t0 = highway::line_points(road).front();
            size_t ti = 0; float td = 1e30f;
            for (size_t i = 0; i < P.size(); ++i) { const float dd = glm::distance(glm::vec2(P[i].x, P[i].z), glm::vec2(t0.x, t0.z)); if (dd < td) { td = dd; ti = i; } }
            S.drops.assign(1, P[ti > 150 ? ti - 150 : 0]);
        }
        auto sim = std::make_unique<npc::Quarry>();
        if (!sim->set_site(S)) { log::warnf("[quarry] the yard's ways are incomplete - no lorries"); return; }
        sim->set_ground([this](float x, float z) { return people_ground(x, z); });
        const auto t0 = std::chrono::steady_clock::now();
        sim->set_roads(lines);
        static const int n = std::getenv("VIBE_QUARRY_LORRIES") ? std::atoi(std::getenv("VIBE_QUARRY_LORRIES")) : npc::Quarry::kFleet;
        sim->populate(0x5A11Du, n);
        if (test_tip) sim->test_near_drop(4, 45.0f);
        float gd = 0.0f;
        sim->roads().nearest(S.in.front(), &gd);
        log::infof("[quarry] %d lorries; drops at (%.0f, %.0f)%s; the road graph: %zu points, %d piece(s), made in %.1f ms; the gate is %.1f m from the nearest road point",
                   std::min(n, npc::Quarry::kFleet), S.drops[0].x, S.drops[0].z, S.drops.size() > 1 ? " and more" : "", sim->roads().size(), sim->roads().components(),
                   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), double(gd));
        Q.sim = std::move(sim);
    }
    if (!Q.sim) return;
    npc::Quarry& M = *Q.sim;
    // ---- the network: the host's lorries are the lorries
    const net::Role role = net_ ? net_->role() : net::Role::Off;
    if (role == net::Role::Client) {
        std::vector<uint8_t> m;
        if (net_->take_quarry(m) && !M.apply(m.data(), m.size())) log::warnf("[quarry] a damaged state from the host (%zu bytes)", m.size());
    } else if (M.replica()) {
        M.populate(0x5A11Du);
        log::infof("[quarry] the host is gone: this machine runs the lorries now");
    }
    // (VIBE_QUARRY_CAM=tip: the lorries stand still once the eye has been put by one tipping - a still to look at)
    static const bool cam = std::getenv("VIBE_QUARRY_CAM") != nullptr;
    srv().attach(&M);                             // (the server module steps them - server::Server::step_quarry)
    { CPU_SCOPE("+q-step"); srv().step_quarry(cam && Q.cam_done ? 0.0f : dt * fast); }
    { std::istringstream ss(M.take_log()); for (std::string ln; std::getline(ss, ln);) log::warnf("[quarry] %s", ln.c_str()); }      // (lorry steps over 2 ms: npc/quarry.h take_log)
    { std::istringstream rs(M.roads().take_route_log()); for (std::string ln; std::getline(rs, ln);) log::warnf("[quarry] %s", ln.c_str()); }      // (npc/road_graph.h: a drive with no legal way)
    if (role == net::Role::Host && (Q.send -= dt) <= 0.0f) {
        Q.send = 0.25f;
        std::vector<uint8_t> m;
        M.serialize(m);
        // (four a second to a client within 600 m of a lorry, once a second within 2.1 km, every four seconds beyond - server_world.cpp)
        if (!m.empty()) { std::vector<npc::Quarry::Unit> us; M.units(us); std::vector<glm::vec3> where; for (const auto& u : us) where.push_back(u.pos); srv_send_fleet(*net_, 1, m, where, 600.0f); }
    }
    M.units(Q.units);
    for (float& g : Q.gone) g = std::max(0.0f, g - dt);
    if (cam && !Q.cam_done)
        for (const npc::Quarry::Unit& u : Q.units) {
            if (u.phase != npc::Quarry::Phase::Tip || u.tip < 0.9f || u.load > 0.75f || u.load < 0.3f) continue;
            const glm::vec3 f(std::sin(u.yaw), 0.0f, -std::cos(u.yaw)), r(-f.z, 0.0f, f.x);
            const glm::vec3 at = u.pos - f * 4.5f + glm::vec3(0.0f, 1.6f, 0.0f);
            const glm::vec3 from = u.pos - f * 15.0f - r * 3.5f;          // (behind it on the road, from the other lane)
            player_.position = glm::vec3(from.x, people_ground(from.x, from.z) + 1.7f, from.z);
            player_.velocity = glm::vec3(0.0f);
            const glm::vec3 d = at - (player_.position + glm::vec3(0.0f, 0.0f, 0.0f));
            player_.yaw = std::atan2(d.x, -d.z);
            player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
            prev_player_position_ = player_.position;
            globe_moved_player_ = true;
            Q.cam_done = true;
            log::infof("[quarry] cam: the eye at (%.1f, %.1f, %.1f) by a lorry tipping at (%.1f, %.1f, %.1f), tip %.2f, load %.2f", player_.position.x, player_.position.y, player_.position.z, u.pos.x, u.pos.y, u.pos.z, u.tip, u.load);
            break;
        }
    if (q_log() && (Q.log_t -= dt) <= 0.0f) {
        Q.log_t = 5.0f;
        log::infof("[quarry] %d loads tipped so far", M.loads_out());
        log::infof("[quarry] road graph: %d routes planned, %d with no legal way, %d steps against a one-way road", M.roads().routes(), M.roads().no_routes(), M.roads().backwards_steps());
        std::istringstream ds(M.describe());
        for (std::string ln; std::getline(ds, ln);) log::infof("[quarry]   %s", ln.c_str());
    }
    if (!globe::current().home) return;
    const glm::vec3 eye = player_.eye_position();
    // ---- THE CRUSHER'S SOUND (a world sound: placed, heard through what is between - WorldSound)
    CPU_SCOPE("+q-sound-dust");
    if (world_sound_ && !Q.noises.empty()) {
        const glm::vec3 at = Q.noises.front().at;
        const float de = glm::distance(eye, at);
        if (!Q.snd && de < 600.0f && Q.stage == QuarryState::In) {
            if (!Q.synth) Q.synth = std::make_unique<CrusherSynth>();
            Q.snd = world_sound_->stream_start("crusher", crusher_read, Q.synth.get(), CrusherSynth::kRate, sound_space::Shape{ 14.0f, 6000.0f, 900.0f });
        }
        if (Q.snd) {
            world_sound_->stream_update(Q.snd, at, glm::vec3(0.0f), 1.1f);
            if (de > 700.0f || Q.stage != QuarryState::In) { world_sound_->stream_stop(Q.snd); Q.snd = 0; }
        }
    }
    // ---- DUST (GPU particles): the lorries' wheels on the yard's and the pit's ground, the loader's bucket
    //      pouring into a body, the load poured out at a drop, the crusher's and the stackers' discharge
    if (!gpup::on()) return;
    Q.dust_acc.resize(Q.units.size(), 0.0f);
    for (size_t k = 0; k < Q.units.size(); ++k) {
        const npc::Quarry::Unit& u = Q.units[k];
        if (glm::distance(u.pos, eye) > 350.0f) continue;
        const glm::vec3 f(std::sin(u.yaw), 0.0f, -std::cos(u.yaw)), r(-f.z, 0.0f, f.x);
        const float on_dirt = quarry::haul(u.pos.x, u.pos.z) > 0.3f || (u.pos.x > quarry::kYard[0] - 6.0f && u.pos.x < quarry::kYard[2] + 4.0f && u.pos.z > quarry::kYard[1] && u.pos.z < quarry::kYard[3]) ? 1.0f : 0.0f;
        float rate = on_dirt * 22.0f * glm::smoothstep(1.0f, 6.0f, std::abs(u.speed));
        const bool pouring = u.phase == npc::Quarry::Phase::Load && u.load > 0.02f && u.load < 0.999f && std::abs(std::fmod(u.load * 4.0f, 1.0f) - 0.5f) < 0.45f;
        const bool tipping = u.phase == npc::Quarry::Phase::Tip && u.tip > 0.6f && u.load > 0.02f;
        // (2026-12-05: THE WHEELS' DUST into the smoke volume, as every car's - engine/car_smoke.h dust_step / dust_throw, the particle
        //  layer near the wheels -; the particles below only where the volume does not take it)
        if (rate > 0.0f && !pouring && !tipping) {
            car_smoke::WheelIn in;
            in.contact = true; in.v_long = 1.8f * std::abs(u.speed); in.wheel_speed = in.v_long; in.surface = car_smoke::Earth;      // (a loaded lorry's big tyres throw as much at 8 m/s as a car's at 14)
            car_smoke::DustOut du = car_smoke::dust_step(in, std::clamp(std::max(env_->wet, env_->rain * 1.5f), 0.0f, 1.0f), 1.0f);
            du.mass *= 1.5f;      // (a lorry's twin rear wheels)
            const glm::vec3 vel = f * u.speed, up(0.0f, 1.0f, 0.0f);
            int held = 0;
            for (int s = -1; s <= 1; s += 2) {
                const glm::vec3 g = u.pos - f * 2.0f + r * (1.0f * float(s));
                glm::vec3 dpos, dvel;
                car_smoke::dust_throw(u.speed < 0.0f ? -f : f, up, r * float(s), vel, std::abs(u.speed), 0.55f, g, du.roll, du.slide, dpos, dvel);
                held += smokevol::feed_dust(&Q.units[k], dpos, g + up * 0.55f, r, 0.55f, vel, dvel, du.mass, glm::vec3(0.66f, 0.58f, 0.46f)) ? 1 : 0;
            }
            if (held == 2) rate = 0.0f;
        }
        if (pouring || tipping) rate += 70.0f;
        if (const uint32_t cnt = gpup::take_rate(Q.dust_acc[k], rate, dt)) {
            gpup::Burst b; b.kind = gpup::Dust; b.count = cnt;
            if (pouring) { b.pos = u.pos + f * -2.2f + glm::vec3(0.0f, 3.0f, 0.0f); b.pos_jit = glm::vec3(1.0f, 0.4f, 1.0f); b.vel = glm::vec3(0.0f, 0.4f, 0.0f); }
            else if (tipping) { b.pos = u.pos - f * 3.8f + glm::vec3(0.0f, 0.8f, 0.0f); b.pos_jit = glm::vec3(1.0f, 0.4f, 0.6f); b.vel = -f * 1.2f + glm::vec3(0.0f, 0.6f, 0.0f); }
            else { b.pos = u.pos - f * 2.0f + r * ((k & 1) ? 0.95f : -0.95f) + glm::vec3(0.0f, 0.2f, 0.0f); b.pos_jit = glm::vec3(0.4f, 0.1f, 0.4f); b.vel = -f * u.speed * 0.15f + glm::vec3(0.0f, 0.9f, 0.0f); }
            b.vel_jit = 0.9f; b.size = 0.35f; b.size_jit = 0.4f; b.life = 4.0f; b.life_jit = 0.4f;
            b.color = glm::vec3(0.62f, 0.54f, 0.42f); b.opacity = 0.25f;
            b.floor_y = people_ground(b.pos.x, b.pos.z) - 0.05f;
            gpup::emit(b);
        }
        // (tipping: the load itself, a stream of grit off the tail as it pours)
        if (tipping) {
            static thread_local float grit_acc[npc::Quarry::kFleet] = {};
            if (const uint32_t cnt = gpup::take_rate(grit_acc[k % npc::Quarry::kFleet], 260.0f, dt)) {
                gpup::Burst b; b.kind = gpup::Debris; b.count = cnt;
                b.pos = u.pos - f * 3.9f + glm::vec3(0.0f, 1.2f, 0.0f); b.pos_jit = glm::vec3(0.9f, 0.25f, 0.3f);
                b.vel = -f * 1.4f + glm::vec3(0.0f, -0.5f, 0.0f); b.vel_jit = 0.7f;
                b.size = 0.035f; b.size_jit = 0.5f; b.life = 2.5f; b.life_jit = 0.4f;
                b.color = glm::vec3(0.62f, 0.50f, 0.36f); b.opacity = 1.0f;
                b.floor_y = people_ground(b.pos.x, b.pos.z) - 0.02f;
                gpup::emit(b);
            }
        }
    }
    if (Q.stage == QuarryState::In && box_dist(eye) < 400.0f) {
        for (const QuarryState::Noise& n : Q.noises) {
            if (n.kind != "crusher" && n.kind != "screen") continue;
            if (const uint32_t cnt = gpup::take_rate(Q.plant_dust, 10.0f, dt * 0.5f)) {
                gpup::Burst b; b.kind = gpup::Dust; b.count = cnt;
                b.pos = n.at + glm::vec3(0.0f, n.kind == "crusher" ? 1.0f : 3.0f, 0.0f); b.pos_jit = glm::vec3(2.0f, 1.0f, 2.0f);
                b.vel = glm::vec3(0.0f, 0.5f, 0.0f); b.vel_jit = 0.6f; b.size = 0.5f; b.size_jit = 0.4f; b.life = 6.0f; b.life_jit = 0.4f;
                b.color = glm::vec3(0.66f, 0.58f, 0.46f); b.opacity = 0.18f; b.floor_y = quarry::kF - 0.05f;
                gpup::emit(b);
            }
        }
    }
}

// The lorries as NPC views, after the NPC world's and the ambulances' (npc_tick, before the cars are placed):
// lorry k is view view0 + k.
void VulkanEngine::quarry_views(std::vector<npc::View>& views) {
    if (!quarry_ || !quarry_->sim || quarry_->units.empty() || !globe::current().home) return;
    QuarryState& Q = *quarry_;
    npc::View none;
    none.kind = npc::Kind::Person; none.hidden = true; none.car = npc::kNoCar; none.pos = kAway;
    const size_t first = std::max(views.size(), size_t(npc::kMaxViews));
    while (views.size() < first) { none.id = uint16_t(views.size()); views.push_back(none); }
    Q.view0 = first;
    for (size_t k = 0; k < Q.units.size(); ++k) {
        const npc::Quarry::Unit& u = Q.units[k];
        npc::View car;
        car.id = uint16_t(first + k);
        car.kind = npc::Kind::Car;
        const bool moving = std::abs(u.speed) > 0.05f || u.phase == npc::Quarry::Phase::In || u.phase == npc::Quarry::Phase::Haul;
        car.pose = moving ? npc::Pose::Drive : npc::Pose::Park;
        car.look = uint8_t(npc::kTipper);
        car.style = 0;
        car.pos = u.pos; car.yaw = u.yaw; car.speed = u.speed;
        car.car = npc::kNoCar;
        // (taken by a player - npc::Quarry::take puts it far under the world; a copy hides it at once: Q.gone)
        if (u.pos.y < -5000.0f || Q.gone[k % size_t(npc::Quarry::kFleet)] > 0.0f) { car.hidden = true; car.pos = kAway; car.speed = 0.0f; }
        views.push_back(car);
    }
}

// WHAT TIPS (the tipper body is not in the model's body.mesh: tools/tipper/make_tipper.py splits it off):
// for every lorry with a lent model, and every players' tipper, the body (tipbody.mesh) turned about its pivot
// at the back by up to 52 degrees, the tailgate (tailgate.mesh) hanging from its top hinge and swinging out as
// the load goes, the ram from the chassis to the body's front, the load's heap in the body - pressed flat and
// sliding back as it pours. Where a load has been tipped, a heap is left (the last kDropHeaps of them).
namespace {
constexpr int kDropHeaps = 16;
// (engine frame of the tipper: the body's pivot, the tailgate's hinge, the ram's foot and its top on the body)
const glm::vec3 kPivot(0.0f, 1.30f, 3.16f), kGateHinge(0.0f, 2.30f, 3.28f), kRamFoot(-0.15f, 0.98f, 0.93f), kRamTop(-0.15f, 2.35f, 1.01f);
glm::mat4 tilt_of(float tip) {
    return glm::translate(glm::mat4(1.0f), kPivot) * glm::rotate(glm::mat4(1.0f), glm::radians(52.0f) * tip, glm::vec3(1.0f, 0.0f, 0.0f)) * glm::translate(glm::mat4(1.0f), -kPivot);
}
void tip_dress(game::LevelMesh& m, const std::string& g) {
    m.relief = 0.0f; m.emissive = glm::vec3(0.0f); m.full_emissive = false; m.lit_by_day = false;
    int tex = -1; glm::vec3 c(0.5f);
    if (g == "s_paint") c = glm::vec3(0.85f, 0.40f, 0.05f);
    else if (g == "s_paint_dark" || g == "s_tyre") c = glm::vec3(0.035f, 0.035f, 0.04f);
    else if (g == "s_carbon") { tex = -2; c = glm::vec3(0.10f, 0.10f, 0.11f); }
    else if (g == "s_metal") { tex = -4; c = glm::vec3(0.70f, 0.71f, 0.73f); }
    else if (g == "j_metal") { tex = -2; c = glm::vec3(0.50f, 0.51f, 0.52f); }
    else if (g == "s_light_amber") { c = glm::vec3(0.80f, 0.38f, 0.03f); }
    m.tex_albedo = m.tex_normal = tex; m.tint = m.fallback = c;
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
}
// A heap of loose stuff: a lumpy dome over an ellipse (half sizes hx, hz), h high.
game::LevelMesh heap_mesh(float hx, float hz, float h, float y0, float z0, glm::vec3 tint) {
    game::LevelMesh lm;
    lm.bmin = glm::vec3(1e9f); lm.bmax = glm::vec3(-1e9f);
    constexpr int NA = 28, NR = 9;
    auto H = [&](float a, float s) {         // s: 0 the middle .. 1 the edge
        const float lump = 0.10f * std::sin(a * 5.0f + s * 4.0f) + 0.06f * std::sin(a * 11.0f - s * 7.0f);
        return y0 + std::max(0.0f, h * (1.0f - s * s) * (1.0f + lump * s));
    };
    auto P = [&](int i, int j) {
        const float a = 6.2831853f * float(i % NA) / float(NA), s = float(j) / float(NR);
        const float k = 1.0f + 0.12f * std::sin(a * 3.0f + 1.3f) + 0.07f * std::sin(a * 7.0f);
        return glm::vec3(std::cos(a) * hx * s * k, H(a, s), z0 + std::sin(a) * hz * s * k);
    };
    for (int j = 0; j <= NR; ++j)
        for (int i = 0; i < NA; ++i) {
            const glm::vec3 p = P(i, j), pa = P(i + 1, j), pb = P(i, std::min(j + 1, NR)), pc = P(i, std::max(j - 1, 0));
            glm::vec3 n = glm::cross(pb - pc, pa - p);
            if (glm::dot(n, n) < 1e-10f || n.y < 0.0f) n = -n;
            if (glm::dot(n, n) < 1e-10f) n = glm::vec3(0.0f, 1.0f, 0.0f);
            lm.verts.push_back({ p, glm::normalize(n), p.x, p.z });
            lm.bmin = glm::min(lm.bmin, p); lm.bmax = glm::max(lm.bmax, p);
        }
    for (int j = 0; j < NR; ++j)
        for (int i = 0; i < NA; ++i) {
            const uint32_t a = uint32_t(j * NA + i), b = uint32_t(j * NA + (i + 1) % NA), c = a + NA, d = b + NA;
            lm.idx.insert(lm.idx.end(), { a, b, c, b, d, c });
        }
    // (both windings: whichever faces up is drawn)
    const size_t n0 = lm.idx.size();
    for (size_t t = 0; t < n0; t += 3) lm.idx.insert(lm.idx.end(), { lm.idx[t], lm.idx[t + 2], lm.idx[t + 1] });
    lm.tex_albedo = lm.tex_normal = 24; lm.tint = tint; lm.fallback = tint * 0.5f; lm.relief = 0.0f;
    return lm;
}
game::LevelMesh cyl_mesh(float r) {         // along +y from 0 to 1
    game::LevelMesh lm;
    lm.bmin = glm::vec3(-r, 0.0f, -r); lm.bmax = glm::vec3(r, 1.0f, r);
    constexpr int N = 12;
    for (int i = 0; i <= N; ++i) {
        const float a = 6.2831853f * float(i) / float(N);
        const glm::vec3 n(std::cos(a), 0.0f, std::sin(a));
        lm.verts.push_back({ n * r, n, float(i) / float(N), 0.0f });
        lm.verts.push_back({ n * r + glm::vec3(0.0f, 1.0f, 0.0f), n, float(i) / float(N), 1.0f });
    }
    for (int i = 0; i < N; ++i) { const uint32_t a = uint32_t(2 * i); lm.idx.insert(lm.idx.end(), { a, a + 1, a + 2, a + 2, a + 1, a + 3 }); }
    lm.tex_albedo = lm.tex_normal = -4; lm.tint = lm.fallback = glm::vec3(0.70f, 0.71f, 0.73f); lm.relief = 0.0f;
    return lm;
}
// The matrix that takes cyl_mesh from a to b.
glm::mat4 rod(glm::vec3 a, glm::vec3 b) {
    const glm::vec3 d = b - a;
    const float L = std::max(glm::length(d), 1e-4f);
    const glm::vec3 y = d / L;
    const glm::vec3 x = glm::normalize(std::abs(y.x) < 0.9f ? glm::cross(y, glm::vec3(1.0f, 0.0f, 0.0f)) : glm::cross(y, glm::vec3(0.0f, 0.0f, 1.0f)));
    const glm::vec3 z = glm::cross(x, y);
    glm::mat4 m(1.0f);
    m[0] = glm::vec4(x, 0.0f); m[1] = glm::vec4(y * L, 0.0f); m[2] = glm::vec4(z, 0.0f); m[3] = glm::vec4(a, 1.0f);
    return m;
}
}  // namespace

void VulkanEngine::quarry_place_loads() {
    if (!quarry_ || !quarry_->sim) return;
    QuarryState& Q = *quarry_;
    const glm::mat4 away = glm::translate(glm::mat4(1.0f), kAway);
    auto is_tipper = [](const JeepState* J) { return J && J->dir.size() >= 6 && J->dir.compare(J->dir.size() - 6, 6, "tipper") == 0; };
    if (!Q.parts_made) {
        Q.parts_made = true;
        if (jeep_all_.empty()) return;
        std::vector<game::MeshGroup> body = game::load_mesh_groups(res::where("asset:tipper/tipbody.mesh").c_str()), gate = game::load_mesh_groups(res::where("asset:tipper/tailgate.mesh").c_str());
        if (body.empty() || gate.empty()) { log::warnf("[quarry] assets/tipper/tipbody.mesh or tailgate.mesh missing (blender -b --python tools/tipper/make_tipper.py) - no tipper bodies"); return; }
        std::vector<CastleMeshGpu> made;
        for (auto& g : body) { tip_dress(g.mesh, g.name); made.push_back(make_mesh_part(g.mesh)); }
        for (auto& g : gate) { tip_dress(g.mesh, g.name); made.push_back(make_mesh_part(g.mesh)); }
        made.push_back(make_mesh_part(heap_mesh(kBedHW * 0.98f, 0.5f * (kBedZ1 - kBedZ0), kHeap, kBedFloor + 0.02f, 0.5f * (kBedZ0 + kBedZ1), glm::vec3(1.70f, 1.30f, 0.86f))));
        made.push_back(make_mesh_part(cyl_mesh(0.12f)));
        made.push_back(make_mesh_part(cyl_mesh(0.075f)));
        made.push_back(make_mesh_part(heap_mesh(2.3f, 2.0f, 1.25f, -0.15f, 0.0f, glm::vec3(1.70f, 1.30f, 0.86f))));      // (a heap left at a drop)
        build_mesh_part_blas(made);
        for (auto& g : made) jeep_owned_.push_back(g);
        Q.n_body = body.size(); Q.n_gate = gate.size(); Q.per = Q.n_body + Q.n_gate + 3;
        int players = 0;
        for (const JeepState* J : jeep_all_) if (is_tipper(J)) ++players;
        Q.carriers = npc::Quarry::kFleet + players + npc::Quarry::kFleet + npc::Works::kTeams;      // (... and the road works' tippers last: works_world.cpp works_tipper)      // (room for every lorry of the fleet to become a players' tipper: jeep.cpp npc_car_make)
        Q.first = jeep_draw_.size();
        for (int c = 0; c < Q.carriers; ++c)
            for (size_t p = 0; p < Q.per; ++p) { CastleMeshGpu g = made[p]; g.xf = g.xf_prev = away; g.bmin = g.bmax = kAway; jeep_draw_.push_back(g); }
        Q.heaps0 = jeep_draw_.size();
        for (int h = 0; h < kDropHeaps; ++h) { CastleMeshGpu g = made.back(); g.xf = g.xf_prev = away; g.bmin = g.bmax = kAway; jeep_draw_.push_back(g); }
        Q.left.assign(size_t(npc::Quarry::kFleet), 0);
        log::infof("[quarry] tipper bodies: %zu + %zu groups a body, %d carriers (%d players' tippers), %d heaps at the drops", Q.n_body, Q.n_gate, Q.carriers, players, kDropHeaps);
    }
    if (Q.first == 0 || Q.per == 0) return;
    const bool home = globe::current().home;
    auto set = [&](CastleMeshGpu& g, const glm::mat4& X, glm::vec3 lo_l, glm::vec3 hi_l) {
        const bool jump = glm::distance(glm::vec3(g.xf[3]), glm::vec3(X[3])) > 3.0f;
        g.xf_prev = jump ? X : g.xf;
        g.xf = X;
        if (X == away) { g.bmin = g.bmax = kAway; return; }
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 p((c & 1) ? hi_l.x : lo_l.x, (c & 2) ? hi_l.y : lo_l.y, (c & 4) ? hi_l.z : lo_l.z);
            const glm::vec3 w = glm::vec3(X * glm::vec4(p, 1.0f));
            lo = glm::min(lo, w); hi = glm::max(hi, w);
        }
        g.bmin = lo; g.bmax = hi;
    };
    const glm::vec3 kBodyLo(-1.4f, 1.2f, -0.4f), kBodyHi(1.4f, 3.0f, 3.5f);
    int player_i = 0;
    for (int c = 0; c < Q.carriers; ++c) {
        const JeepState* J = nullptr; float tip = 0.0f, load = 0.0f;
        if (c >= Q.carriers - npc::Works::kTeams) {
            J = home ? static_cast<const JeepState*>(works_tipper(c - (Q.carriers - npc::Works::kTeams), tip, load)) : nullptr;
        } else if (c < npc::Quarry::kFleet) {
            if (home && size_t(c) < Q.units.size()) {
                const int view = int(Q.view0) + c;
                for (const NpcCar& nc : npc_cars_) if (nc.agent == view && nc.car && nc.car->posed) { J = nc.car; break; }
                tip = Q.units[size_t(c)].tip; load = Q.units[size_t(c)].load;
            }
        } else {
            int seen = 0;
            for (const JeepState* P : jeep_all_) if (is_tipper(P)) { if (seen == player_i) { J = P->posed && home ? P : nullptr; break; } ++seen; }
            ++player_i;
            if (J) { tip = J->tip; load = J->load; }       // (the players' tipper: its body on the T key, the load it was taken with - jeep.cpp car_work_tick)
        }
        CastleMeshGpu* g = &jeep_draw_[Q.first + size_t(c) * Q.per];
        if (!J) { for (size_t p = 0; p < Q.per; ++p) set(g[p], away, glm::vec3(0.0f), glm::vec3(0.0f)); continue; }
        const glm::mat4 B = J->st.body, T = tilt_of(tip), BT = B * T;
        for (size_t p = 0; p < Q.n_body; ++p) set(g[p], BT, kBodyLo, kBodyHi);
        // the tailgate hangs plumb (its own turn undoes the body's) and swings out as the load pushes on it
        const float swing = glm::radians(32.0f) * glm::smoothstep(0.55f, 0.95f, tip) * (load > 0.05f ? 1.0f : 0.5f);
        const glm::mat4 G = BT * glm::translate(glm::mat4(1.0f), kGateHinge) * glm::rotate(glm::mat4(1.0f), -glm::radians(52.0f) * tip - swing, glm::vec3(1.0f, 0.0f, 0.0f)) * glm::translate(glm::mat4(1.0f), -kGateHinge);
        for (size_t p = 0; p < Q.n_gate; ++p) set(g[Q.n_body + p], G, glm::vec3(-1.4f, 1.2f, 3.0f), glm::vec3(1.4f, 2.5f, 3.6f));
        // the load: in the tilted body, pressed flat and sliding back as it goes
        const size_t ih = Q.n_body + Q.n_gate;
        if (load > 0.01f) {
            const float slide = (tip > 0.5f ? (1.0f - load) * 1.4f : 0.0f);
            const glm::mat4 X = BT * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, kBedFloor, slide)) * glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, std::max(load, 0.02f), 1.0f)) * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -kBedFloor, 0.0f));
            set(g[ih], X, glm::vec3(-kBedHW, kBedFloor, kBedZ0), glm::vec3(kBedHW, kBedFloor + kHeap + 0.1f, kBedZ1));
        } else set(g[ih], away, glm::vec3(0.0f), glm::vec3(0.0f));
        // the ram: its barrel from the chassis, the rod out of it to the body's front
        const glm::vec3 top = glm::vec3(T * glm::vec4(kRamTop, 1.0f));
        const glm::vec3 dir = glm::normalize(top - kRamFoot);
        set(g[ih + 1], B * rod(kRamFoot, kRamFoot + dir * std::min(0.95f, glm::distance(top, kRamFoot))), glm::vec3(-0.12f, 0.0f, -0.12f), glm::vec3(0.12f, 1.0f, 0.12f));
        set(g[ih + 2], B * rod(kRamFoot, top), glm::vec3(-0.08f, 0.0f, -0.08f), glm::vec3(0.08f, 1.0f, 0.08f));
    }
    // THE HEAPS LEFT AT THE DROPS: once a lorry's load is mostly out, a heap where its tail is (on the ground)
    for (size_t k = 0; k < Q.units.size() && k < Q.left.size(); ++k) {
        const npc::Quarry::Unit& u = Q.units[k];
        if (u.phase != npc::Quarry::Phase::Tip) { Q.left[k] = 0; continue; }
        if (Q.left[k] || u.tip < 0.9f || u.load > 0.5f) continue;
        Q.left[k] = 1;
        const glm::vec3 f(std::sin(u.yaw), 0.0f, -std::cos(u.yaw));
        glm::vec3 p = u.pos - f * 5.6f;
        p.y = people_ground(p.x, p.z);
        CastleMeshGpu& g = jeep_draw_[Q.heaps0 + size_t(Q.heap_next)];
        Q.heap_next = (Q.heap_next + 1) % kDropHeaps;
        const glm::mat4 X = glm::translate(glm::mat4(1.0f), p) * glm::rotate(glm::mat4(1.0f), -u.yaw, glm::vec3(0.0f, 1.0f, 0.0f));
        g.xf = g.xf_prev = X;
        set(g, X, glm::vec3(-2.6f, -0.2f, -2.3f), glm::vec3(2.6f, 1.4f, 2.3f));
        g.xf_prev = X;
        if (q_log()) log::infof("[quarry] lorry %zu left its load in a heap at (%.1f, %.1f, %.1f)", k, p.x, p.y, p.z);
    }
}

}  // namespace vibe
