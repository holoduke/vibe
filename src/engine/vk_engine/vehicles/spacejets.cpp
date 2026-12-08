// The patrol aircraft (the "spacejets"): the model and its break-up chunks (init_spacejet), the
// jet AI and flight core (tick_spacejet), the mid-air break-up and its falling debris, and the
// predictive fly-by audio. Since 2026-12-08 WHAT flies WHEN is the air traffic's schedule (game/air_traffic.h:
// the airfield's movements, patrols from the sea along the coast and round the area, alone or in groups), each
// flight following its route (SpacejetState::routes) through choose_next. State: state/spacejets.h. The airfield's own aircraft (take-off,
// landing, taxi) are airfield.cpp's; they are SpacejetFlights flown by that file in JetMode::Base.
// Split out of props.cpp (2026-11-27 review).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/gltf_loader.h"
#include "engine/terrain.h"
#include "engine/airfield.h"
#include "engine/jet_roar.h"
#include "engine/log.h"
#include "engine/net/net.h"
#include "engine/world_places.h"
#include "game/air_traffic.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

void VulkanEngine::init_spacejet() {
    GltfModel gltf = load_gltf("assets/spacejet/scene.gltf");
    if (gltf.primitives.empty()) {
        log::info("spacejet: no asset at assets/spacejet/scene.gltf — skipping");
        return;
    }
    // Normalise to a sensible visual size — scale so the asset's
    // longest dimension is ~6 m. Per-flight scale jitter multiplies
    // this base value.
    glm::vec3 center = (gltf.aabb_min + gltf.aabb_max) * 0.5f;
    glm::vec3 extent = gltf.aabb_max - gltf.aabb_min;
    float max_side = std::max({extent.x, extent.y, extent.z, 1e-3f});
    spacejet_->centre_offset = -center;
    spacejet_->base_scale    = 6.0f / max_side;
    spacejet_->half_h        = 0.5f * extent.y * spacejet_->base_scale;

    spacejet_->meshes.reserve(gltf.primitives.size());
    for (const auto& prim : gltf.primitives) {
        SpacejetMesh sm{};
        sm.mesh = create_mesh_from_data(device_, allocator_, graphics_queue_,
                                         graphics_queue_family_,
                                         prim.vertices.data(),
                                         static_cast<uint32_t>(prim.vertices.size()),
                                         prim.indices.data(),
                                         static_cast<uint32_t>(prim.indices.size()));
        sm.base_color = prim.base_color;
        spacejet_->meshes.push_back(std::move(sm));
    }
    log::infof("spacejet: loaded %zu primitives, base_scale=%.3f — flyover system armed",
               spacejet_->meshes.size(), spacejet_->base_scale);

    // Break-up chunks: classify every triangle by its centroid in raw model
    // space (nose points -Z): outer |x| = left / right wing, else nose /
    // fuselage / tail along z. Each chunk gets its own index buffer per
    // primitive (shared vertex data), so pieces keep their materials.
    {
        const glm::vec3 lo = gltf.aabb_min, hi = gltf.aabb_max, ext = hi - lo;
        auto classify = [&](const glm::vec3& c) {
            float x = (c.x - center.x) / ext.x, z = (c.z - center.z) / ext.z;
            if (x < -0.17f) return 0;          // left wing
            if (x >  0.17f) return 1;          // right wing
            if (z < -0.20f) return 2;          // nose
            if (z >  0.22f) return 3;          // tail
            return 4;                          // fuselage
        };
        const float vts[5] = { 70.0f, 70.0f, 160.0f, 110.0f, 190.0f };   // flat wings flutter
        spacejet_->chunks.assign(5, JetChunk{});
        glm::dvec3 csum[5]{}; double ccnt[5]{};
        for (const auto& prim : gltf.primitives) {
            std::vector<uint32_t> idx[5];
            for (size_t t = 0; t + 2 < prim.indices.size(); t += 3) {
                const glm::vec3 a = prim.vertices[prim.indices[t]].position;
                const glm::vec3 b = prim.vertices[prim.indices[t + 1]].position;
                const glm::vec3 c = prim.vertices[prim.indices[t + 2]].position;
                const glm::vec3 cc = (a + b + c) / 3.0f;
                int k = classify(cc);
                idx[k].insert(idx[k].end(), { prim.indices[t], prim.indices[t + 1], prim.indices[t + 2] });
                csum[k] += glm::dvec3(cc); ccnt[k] += 1.0;
            }
            for (int k = 0; k < 5; ++k) {
                if (idx[k].empty()) continue;
                SpacejetMesh sm{};
                sm.mesh = create_mesh_from_data(device_, allocator_, graphics_queue_, graphics_queue_family_,
                                                prim.vertices.data(), static_cast<uint32_t>(prim.vertices.size()),
                                                idx[k].data(), static_cast<uint32_t>(idx[k].size()));
                sm.base_color = prim.base_color;
                spacejet_->chunks[size_t(k)].parts.push_back(std::move(sm));
            }
        }
        for (int k = 0; k < 5; ++k) {
            spacejet_->chunks[size_t(k)].centroid_raw = ccnt[k] > 0.0 ? glm::vec3(csum[k] / ccnt[k]) : center;
            spacejet_->chunks[size_t(k)].drag_vt = vts[k];
        }
        log::infof("spacejet: %d break-up chunks", int(spacejet_->chunks.size()));
    }
}

void VulkanEngine::destroy_spacejet() {
    for (auto& sm : spacejet_->meshes) destroy_mesh(allocator_, sm.mesh);
    for (auto& ch : spacejet_->chunks) for (auto& sm : ch.parts) destroy_mesh(allocator_, sm.mesh);
    spacejet_->chunks.clear();
    jet_debris_.clear();
    spacejet_->meshes.clear();
    spacejet_->flights.clear();
}

// ---------------------------------------------------------------------
// Jet AI.
//
// Layered the way flight-game bots usually are:
//   * decision layer  - per-leader state machine picking the next
//                       maneuver (orbit pass, bomb run, loop, reversal,
//                       egress) with weighted randomness so sorties don't
//                       repeat the same pattern;
//   * maneuver layer  - each mode outputs a desired flight direction
//                       (pursuit of a waypoint / circle tangent / loop
//                       pitch program);
//   * flight core     - turns the velocity toward the desired direction
//                       under a g-limited turn rate, banks so lift (up)
//                       points along lateral accel + gravity (correct
//                       coordinated turns and inverted loop tops), trades
//                       speed for altitude, and enforces terrain clearance.
// Wingmen fly formation slots in their leader's frame and copy its bomb
// release. Shot-down jets tumble into the ground and explode.
// ---------------------------------------------------------------------
namespace {
constexpr float kG = 9.81f;

glm::vec3 rotate_toward(const glm::vec3& from, const glm::vec3& to, float max_angle) {
    float c = glm::clamp(glm::dot(from, to), -1.0f, 1.0f);
    float ang = std::acos(c);
    if (ang <= max_angle || ang < 1e-5f) return to;
    glm::vec3 axis = glm::cross(from, to);
    float al = glm::length(axis);
    if (al < 1e-5f) {   // opposite: pick any perpendicular (prefer up)
        axis = glm::cross(from, glm::vec3(0, 1, 0));
        if (glm::length(axis) < 1e-5f) axis = glm::vec3(1, 0, 0);
        al = glm::length(axis);
    }
    axis /= al;
    // Rodrigues
    return glm::normalize(from * std::cos(max_angle) +
                          glm::cross(axis, from) * std::sin(max_angle) +
                          axis * glm::dot(axis, from) * (1.0f - std::cos(max_angle)));
}
glm::vec3 rotate_axis(const glm::vec3& v, const glm::vec3& axis, float a) {
    return v * std::cos(a) + glm::cross(axis, v) * std::sin(a) +
           axis * glm::dot(axis, v) * (1.0f - std::cos(a));
}
}  // namespace

void VulkanEngine::tick_spacejet(float dt) {
    // Test hook: VIBE_TEST_BLAST=x,z,frame fires a crash-sized ground blast.
    {
        static float bx = 0.0f, bz = 0.0f; static int bf = -1;
        static bool init = false;
        if (!init) { init = true; if (const char* e = std::getenv("VIBE_TEST_BLAST")) std::sscanf(e, "%f,%f,%d", &bx, &bz, &bf); }
        if (bf >= 0 && int(frame_number_) == bf)
            spawn_explosion(glm::vec3(bx, sample_terrain_height(bx, bz), bz), 2.3f, true);
    }
    if (last_target_hud_ttl_ > 0.0f) last_target_hud_ttl_ -= dt;
    if (kill_flash_t_       > 0.0f) kill_flash_t_       -= dt;
    if (dt <= 0.0f) {
        // Frozen (pause menu): previous = current, so the stationary jets
        // and debris write zero motion vectors instead of last frame's.
        for (auto& f : spacejet_->flights) { f.prev_pos = f.pos; f.prev_fwd = f.fwd; f.prev_up = f.up; }
        for (auto& d : jet_debris_) { d.prev_pos = d.pos; d.prev_rot = d.rot; }
        return;
    }
    dt = std::min(dt, 0.05f);
    // Tree splinters from any ground blast live in jet_debris_ too: keep
    // them moving even when the jet asset is missing.
    if (spacejet_->meshes.empty()) { tick_jet_debris(dt); return; }

    taxi_tick(dt);                           // (the aircraft that taxi: npc/taxi.h, taxi_world.cpp - with or without the game's 'Aircraft')
    airfield_jets_tick(dt);                  // (the airfield's own aircraft: lined up on its runway in turn - airfield.cpp)
    // Test hook: VIBE_TEST_JET_PASS=<agl>[,<side m>[,<start m>]] - at frame 20 one patrol aircraft starts
    // <start> m (default 3000) west of the player and flies due east past it at <agl> m over the ground,
    // <side> m to the north of it: no AI turns, never shot down, not withdrawn with 'Aircraft' off. For the
    // layers of a jet's sound by height and distance (engine/jet_roar.h; VIBE_LOG_JET_MIX=1).
    static uint32_t test_pass_id = 0;
    {
        static float tp[3] = { -1.0f, 0.0f, 3000.0f };
        static bool tp_read = false;
        if (!tp_read) { tp_read = true; if (const char* e = std::getenv("VIBE_TEST_JET_PASS")) std::sscanf(e, "%f,%f,%f", &tp[0], &tp[1], &tp[2]); }
        if (tp[0] >= 0.0f && test_pass_id == 0 && frame_number_ >= 20) {
            const glm::vec3 eye = player_.eye_position(), dir(1.0f, 0.0f, 0.0f);
            SpacejetFlight t{};
            t.pos = eye - dir * tp[2] - glm::vec3(0.0f, 0.0f, tp[1]);
            t.cruise_alt = tp[0];
            t.pos.y = std::max(sample_terrain_height(t.pos.x, t.pos.z), rt_.water_level) + tp[0];
            t.fwd = dir; t.up = glm::vec3(0.0f, 1.0f, 0.0f); t.speed = 115.0f;
            t.mode = JetMode::Egress; t.target = t.pos + dir * 60000.0f;
            t.hp = 1000000; t.sortie_max = 0;
            t.id = test_pass_id = ++spacejet_->next_id;
            t.prev_pos = t.pos; t.prev_fwd = t.fwd; t.prev_up = t.up;
            spacejet_->flights.push_back(t);
            log::infof("[jets] VIBE_TEST_JET_PASS: id %u from (%.0f, %.0f, %.0f), %.0f m over the ground, passes %.0f m to the side in %.0f s",
                       t.id, double(t.pos.x), double(t.pos.y), double(t.pos.z), double(tp[0]), double(tp[1]), double(tp[2] / t.speed));
        }
    }
    auto& R = spacejet_->rng_state;
    auto ground_h = [&](float x, float z) {
        return std::max(sample_terrain_height(x, z), rt_.water_level);
    };

    // THE PATROL AREAS (jet_zones): the castle, the airbase (the airfield north of the river:
    // engine/airfield.h - until 2026-11-27 the launch site stood for it) and the sea beyond the coast. The
    // sea point is found from the ground itself: the first place east of the pad (then round the
    // compass) where 400 m in a row are under the water line, and 900 m on from there.
    auto& Z = *spacejet_;
    if (Z.zones.empty()) {
        Z.zones.push_back(glm::vec3(0.0f, 0.0f, 520.0f));
        Z.zones.push_back(glm::vec3(0.5f * (airfield::kRwyX0 + airfield::kRwyX1), airfield::kRwyZ - 60.0f, 650.0f));      // (the airfield: its runway's middle)
        glm::vec2 sea(0.0f); bool found = false;
        for (int b = 0; b < 16 && !found; ++b) {
            const float a = float(b) * 0.3926991f;                       // east first, then round
            const glm::vec2 d(std::cos(a), std::sin(a));
            int wet = 0;
            for (float s = 100.0f; s < 9000.0f; s += 50.0f) {
                const glm::vec2 p = glm::vec2(kLaunchSiteX, kLaunchSiteZ) + d * s;
                if (sample_terrain_height(p.x, p.y) < rt_.water_level - 1.0f) { if (++wet >= 8) { sea = p + d * 900.0f; found = true; break; } }
                else wet = 0;
            }
        }
        if (found) Z.zones.push_back(glm::vec3(sea.x, sea.y, 650.0f));
        glm::vec2 lo(1e9f), hi(-1e9f);
        for (const glm::vec3& z : Z.zones) { lo = glm::min(lo, glm::vec2(z) - z.z); hi = glm::max(hi, glm::vec2(z) + z.z); }
        Z.zone_mid = (lo + hi) * 0.5f;
        Z.zone_reach = 0.5f * glm::length(hi - lo) + 900.0f;
        log::infof("[jets] patrol areas: castle, airbase (%.0f, %.0f)%s, middle (%.0f, %.0f), waves from %.0f m",
                   Z.zones[1].x, Z.zones[1].y, found ? "" : " (no sea found)", Z.zone_mid.x, Z.zone_mid.y, Z.zone_reach);
        if (found) log::infof("[jets] patrol area over the sea at (%.0f, %.0f)", sea.x, sea.y);
    }
    // THE COAST the air traffic's routes are made from (game/air_traffic.h Coast), once: the middle of every place of
    // the level (and the airfield), the radius that holds them, and on 24 bearings round that middle how far the land
    // goes before 400 m in a row lie under the water line (up to 20 km; the same ground formula on every machine).
    if (!Z.coast_ready) {
        Z.coast_ready = true;
        std::vector<glm::vec2> pts;
        for (const places::Place& p : places::home().all()) {
            if (p.id == "home_tile") continue;
            glm::vec2 c(0.0f);
            if (p.has_at) c = glm::vec2(p.at.x, p.at.z);
            else if (p.shape == places::Shape::Rect) c = glm::vec2(0.5f * (p.a.x + p.a.z), 0.5f * (p.a.y + p.a.w));
            else if (p.shape == places::Shape::Disc) c = glm::vec2(p.a.x, p.a.y);
            else continue;
            pts.push_back(c);
        }
        pts.push_back(glm::vec2(0.5f * (airfield::kRwyX0 + airfield::kRwyX1), airfield::kRwyZ));
        pts.push_back(glm::vec2(0.0f));                      // (the castle)
        glm::vec2 lo(1e9f), hi(-1e9f);
        for (const glm::vec2& p : pts) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
        game::air::Coast& C = Z.coast;
        C.mid = 0.5f * (lo + hi);
        float r = 0.0f;
        for (const glm::vec2& p : pts) r = std::max(r, glm::distance(p, C.mid));
        C.area_r = std::clamp(r, 1500.0f, 8000.0f);
        C.d.assign(24, -1.0f);
        int seas = 0;
        for (int i = 0; i < 24; ++i) {
            const glm::vec2 d = C.dir(i);
            int wet = 0;
            for (float s = 100.0f; s < 20000.0f; s += 50.0f) {
                const glm::vec2 p = C.mid + d * s;
                if (sample_terrain_height(p.x, p.y) < rt_.water_level - 1.0f) { if (++wet >= 8) { C.d[size_t(i)] = s - 350.0f; ++seas; break; } }
                else wet = 0;
            }
        }
        std::string sea_list;
        for (int i = 0; i < 24; ++i) if (C.d[size_t(i)] >= 0.0f) { char b[32]; std::snprintf(b, sizeof(b), " %d:%.0f", i * 15, double(C.d[size_t(i)])); sea_list += b; }
        log::infof("[jets] air traffic: the area's middle (%.0f, %.0f), radius %.0f m; the sea on %d of 24 bearings (deg:m)%s",
                   double(C.mid.x), double(C.mid.y), double(C.area_r), seas, sea_list.c_str());
    }
    // (an area by chance: the castle a little more often - the guns and the bombs are there)
    auto pick_zone = [&]() -> const glm::vec3& {
        const float u = frand(R);
        const size_t n = Z.zones.size();
        if (n < 2 || u < 0.40f) return Z.zones[0];
        return Z.zones[1 + size_t(frand(R) * float(n - 1)) % (n - 1)];
    };
    auto point_in = [&](const glm::vec3& z, float share) {
        const float a = frand(R) * 6.2831853f, d = std::sqrt(frand(R)) * z.z * share;
        return glm::vec3(z.x + std::cos(a) * d, 0.0f, z.y + std::sin(a) * d);
    };

    // Leader decision: pick the next maneuver.
    auto choose_next = [&](SpacejetFlight& f) {
        f.mode_t = 0.0f;
        ++f.sorties;
        // A FLIGHT OF THE AIR TRAFFIC (game/air_traffic.h): the next waypoint of its route; after the last, away.
        if (SpacejetState::Route* rt = Z.route_of(f.id)) {
            if (rt->kind == game::air::Kind::Arrive) {       // (it landed, turned round and took off again: now it leaves)
                const game::air::Route d = game::air::departure_route(Z.coast, rt->seed + 1u);
                rt->kind = game::air::Kind::Depart; rt->wps = d.wps; rt->next = 0; rt->exit_dir = d.exit_dir; rt->speed = d.speed;
                log::infof("[jets] t=%.0f id %u: the arrival of sortie %d leaves again, out to sea toward (%.0f, %.0f)",
                           Z.air_t, f.id, rt->sortie, double(d.wps.back().xz.x), double(d.wps.back().xz.y));
            }
            if (rt->next < rt->wps.size()) {
                const game::air::Wp& w = rt->wps[rt->next++];
                if (w.bomb && game_.aircraft_bombs) {          // (a pass over the castle with bombs: the old bomb run)
                    f.mode = JetMode::BombRun;
                    f.bomb_dropped = false;
                    const float a = frand(R) * 6.2831853f, d = frand_range(R, 60.0f, 500.0f);
                    f.target = glm::vec3(std::cos(a) * d, 0.0f, std::sin(a) * d);
                    f.target.y = ground_h(f.target.x, f.target.z);
                    return;
                }
                f.mode = JetMode::Ingress;
                f.target = glm::vec3(w.xz.x, 0.0f, w.xz.y);
                f.cruise_alt = w.agl;
                return;
            }
            if (!rt->leaving) log::infof("[jets] t=%.0f id %u: %s sortie %d leaves at (%.0f, %.0f)", Z.air_t, f.id, game::air::kind_name(rt->kind), rt->sortie, double(f.pos.x), double(f.pos.z));
            rt->leaving = true;
            f.mode = JetMode::Egress;
            f.target = f.pos + glm::vec3(rt->exit_dir.x, 0.0f, rt->exit_dir.y) * 30000.0f;
            return;
        }
        if (f.sorties > f.sortie_max) {
            if (airfield_take_home(f)) return;           // (an aircraft of the airfield's: home to land - airfield.cpp)
            f.mode = JetMode::Egress;
            glm::vec3 h(f.fwd.x, 0.0f, f.fwd.z);
            if (glm::length(h) < 1e-3f) h = glm::vec3(1, 0, 0);
            f.target = glm::vec3(Z.zone_mid.x, 0.0f, Z.zone_mid.y) + glm::normalize(h) * (Z.zone_reach + 1600.0f);
            return;
        }
        float agl = f.pos.y - ground_h(f.pos.x, f.pos.z);
        float r = frand(R);
        if (r < 0.36f) {
            f.mode = JetMode::BombRun;
            f.bomb_dropped = false;
            // Aim point: 60..500 m from the castle, avoiding the keep itself.
            float a = frand(R) * 6.2831853f;
            float d = frand_range(R, 60.0f, 500.0f);
            f.target = glm::vec3(std::cos(a) * d, 0.0f, std::sin(a) * d);
            f.target.y = ground_h(f.target.x, f.target.z);
        } else if (r < 0.60f) {
            f.mode = JetMode::Orbit;
            f.orbit_r = frand_range(R, 300.0f, 750.0f);
            { const glm::vec3& oz = pick_zone(); f.orbit_c = glm::vec2(oz.x, oz.y); }
            // Orbit in the direction we're already turning toward.
            glm::vec3 rad = f.pos - glm::vec3(f.orbit_c.x, 0.0f, f.orbit_c.y); rad.y = 0.0f;
            glm::vec3 tang = glm::cross(glm::vec3(0, 1, 0), glm::normalize(rad + glm::vec3(1e-3f)));
            f.orbit_dir = glm::dot(tang, f.fwd) >= 0.0f ? 1.0f : -1.0f;
            f.target.x = frand_range(R, 14.0f, 24.0f);     // orbit duration
        } else if (r < 0.80f && agl > 85.0f && agl < 320.0f) {
            f.mode = JetMode::Loop;
            f.loop_done = 0.0f;
            f.loop_rate = 6.2831853f / frand_range(R, 7.0f, 9.0f);   // ~8 g, r ~150 m
        } else {
            // Reversal: fly on briefly, then a hard climbing 180 back
            // over the castle.
            f.mode = JetMode::Turn;
            glm::vec3 back(-f.fwd.x, 0.0f, -f.fwd.z);
            f.target = glm::normalize(back + glm::vec3(1e-3f, 0.0f, 0.0f));
            f.orbit_dir = (xorshift32(R) & 1u) ? 1.0f : -1.0f;
        }
    };

    // ---- Spawn waves ----
    int alive = 0;
    for (const auto& f : spacejet_->flights) if (!f.dead && !f.destroying && !f.flyable && f.taxi < 0) ++alive;
    // Game setting 'Aircraft' off: no new waves, and the ones in the air are
    // withdrawn (the player's own airstrike aircraft is exempt).
    if (!game_.aircraft_enabled)
        for (auto& f : spacejet_->flights)
            if (!f.strike && !f.flyable && f.taxi < 0 && !f.dead && !f.destroying && f.id != test_pass_id) { f.dead = true; f.trail.clear(); }
    // THE AIR TRAFFIC'S SCHEDULE (2026-12-08, game/air_traffic.h; until then a wave of 2 - 4 every 3.5 - 8 s, up to
    // 14 in the air - the owner: "way too many planes"). Its clock: the session's in multiplayer (so every machine flies
    // the same sorties at the same moments from the same seed), else the game's own time (it stands while paused).
    {
        const bool session = net_ && (net_->role() == net::Role::Host || net_->role() == net::Role::Client || net_->role() == net::Role::Connecting);
        if (Z.air_seed == 0) {
            static const char* fixed = std::getenv("VIBE_AIR_SEED");       // VIBE_AIR_SEED=<n>: the air traffic's schedule from this seed (alone; a session always uses the shared one)
            Z.air_seed = session ? 0x5EEDA1u : fixed ? uint32_t(std::strtoul(fixed, nullptr, 10)) | 1u
                                                     : game::air::hash(uint32_t(std::time(nullptr)), 0xA1u) | 1u;
            log::infof("[jets] air traffic: seed %u%s", Z.air_seed, session ? " (the session's)" : "");
        }
        if (session && net_->clock_known()) Z.air_t = net_->session_ms() / 1000.0;
        else Z.air_t += double(dt);
    }
    if (!game_.aircraft_enabled) Z.field_moves.clear();
    auto launch_patrol = [&](const game::air::Sortie& s) {
        const game::air::Route rt = game::air::patrol_route(Z.coast, s.seed, game_.aircraft_bombs);
        if (rt.wps.empty()) return;
        SpacejetFlight lead{};
        lead.cruise_alt = rt.agl;
        lead.pos = glm::vec3(rt.spawn.x, 0.0f, rt.spawn.y);
        lead.pos.y = ground_h(lead.pos.x, lead.pos.z) + lead.cruise_alt;
        lead.target = glm::vec3(rt.wps[0].xz.x, 0.0f, rt.wps[0].xz.y);
        lead.fwd = glm::normalize(glm::vec3(lead.target.x, 0, lead.target.z) - glm::vec3(lead.pos.x, 0, lead.pos.z) + glm::vec3(1e-3f, 0.0f, 0.0f));
        lead.up = glm::vec3(0, 1, 0);
        lead.speed = rt.speed;
        lead.scale = 1.0f + frand_range(R, -0.1f, 0.3f);
        lead.sortie_max = 1000;
        lead.mode = JetMode::Ingress;
        lead.id = ++spacejet_->next_id;
        lead.prev_pos = lead.pos; lead.prev_fwd = lead.fwd; lead.prev_up = lead.up;
        spacejet_->flights.push_back(lead);
        SpacejetState::Route r;
        r.id = lead.id; r.seed = s.seed; r.kind = game::air::Kind::Patrol; r.sortie = s.k;
        r.wps = rt.wps; r.next = 1; r.exit_dir = rt.exit_dir; r.speed = rt.speed;
        Z.routes.push_back(r);
        // the group: in formation on the leader (a vic, then one in the slot behind)
        const glm::vec3 slots[3] = { {-20.0f, -2.0f, -16.0f}, {20.0f, -3.0f, -16.0f}, {0.0f, -5.0f, -34.0f} };
        for (int i = 1; i < s.group; ++i) {
            SpacejetFlight w = lead;
            w.trail.clear();
            w.id = ++spacejet_->next_id;
            w.leader_id = lead.id;
            w.slot = slots[i - 1];
            glm::vec3 right = glm::normalize(glm::cross(lead.fwd, lead.up));
            w.pos = lead.pos + right * w.slot.x + lead.up * w.slot.y + lead.fwd * w.slot.z;
            w.prev_pos = w.pos;
            w.scale = 1.0f + frand_range(R, -0.1f, 0.3f);
            spacejet_->flights.push_back(w);
        }
        const glm::vec2 from = rt.spawn - Z.coast.mid;
        int bombs = 0; for (const auto& w : rt.wps) bombs += w.bomb ? 1 : 0;
        log::infof("[jets] t=%.0f patrol sortie %d: %s (id %u) in from the sea at %.0f deg (%.0f, %.0f), %.0f m up, %.0f m/s, %zu waypoints%s",
                   Z.air_t, s.k, s.group == 1 ? "a single aircraft" : s.group == 2 ? "a pair" : s.group == 3 ? "a group of 3" : "a group of 4",
                   lead.id, double(glm::degrees(std::atan2(from.y, from.x))), double(rt.spawn.x), double(rt.spawn.y), double(rt.agl), double(rt.speed),
                   rt.wps.size(), bombs ? ", a bombing pass over the castle" : "");
        {
            std::string w;
            for (const auto& p : rt.wps) { char b[48]; std::snprintf(b, sizeof(b), " (%.0f,%.0f)", double(p.xz.x), double(p.xz.y)); w += b; }
            log::infof("[jets]   its route:%s", w.c_str());
        }
    };
    if (game_.aircraft_enabled && Z.coast_ready) {
        std::vector<game::air::Sortie> due;
        game::air::due(Z.air_seed, std::clamp(game_.air_traffic, 1, 3), Z.air_t, Z.air_clock, due);
        // VIBE_AIR_SOON=<n>: a patrol of n aircraft (1..4) at once, 5 s in (a test of the routes and the formation)
        static int soon = [] { const char* e = std::getenv("VIBE_AIR_SOON"); return e ? std::clamp(std::atoi(e), 1, 4) : 0; }();
        if (soon > 0 && Z.air_t > 5.0) {
            game::air::Sortie s = game::air::sortie(Z.air_seed, game::air::kPatrol, 9999, 600.0f);
            s.group = soon; s.start = Z.air_t;
            due.push_back(s);
            soon = 0;
        }
        for (const game::air::Sortie& s : due) {
            if (s.kind == game::air::Kind::Patrol) launch_patrol(s);
            else if (airfield_) {
                Z.field_moves.push_back({ s, Z.air_t });           // (the airfield takes it when its runway is free: airfield.cpp)
                log::infof("[jets] t=%.0f airfield sortie %d: %s is due", Z.air_t, s.k, s.kind == game::air::Kind::Arrive ? "an arrival" : "a departure");
            }
        }
    }
    (void)alive;

    auto find_by_id = [&](uint32_t id) -> SpacejetFlight* {
        if (id == 0) return nullptr;
        for (auto& o : spacejet_->flights)
            if (o.id == id && !o.dead && !o.destroying) return &o;
        return nullptr;
    };

    for (auto& f : spacejet_->flights) {
        f.prev_pos = f.pos; f.prev_fwd = f.fwd; f.prev_up = f.up;
        f.t += dt;
        f.mode_t += dt;
        if (f.hit_flash_t > 0.0f) f.hit_flash_t -= dt;

        // Trail sampling + ageing (also for dead jets until it fades).
        const float kTrailLife = 6.0f;
        while (!f.trail.empty() && f.t - f.trail.front().t > kTrailLife)
            f.trail.erase(f.trail.begin());
        if (f.dead) continue;

        const float half_len = 3.0f * f.scale;   // asset normalised to 6 m
        // Test hook: VIBE_TEST_SHOOTDOWN=<s> downs every jet after <s> s of flight once it is within 450 m of the camera.
        static const float kTestDown = [] { const char* e = std::getenv("VIBE_TEST_SHOOTDOWN"); return e ? float(std::atof(e)) : -1.0f; }();
        if (kTestDown >= 0.0f && !f.destroying && f.t > kTestDown &&
            glm::distance(f.pos, current_frame_view_.eye_pos) < 450.0f) {   // near the camera
            f.destroying = true; f.destroy_t = 0.0f; spawn_explosion(f.pos, 0.55f, false);
        }
        if (f.destroying) {
            // Shot down. Crash styles (picked once, weighted):
            //  0 power dive    - nose pitches straight down, engine still
            //                    pushing for a few seconds: accelerates
            //                    toward ~300 m/s and goes in at full speed;
            //  1 spiral        - one wing loses lift: hard roll, corkscrew
            //                    that steepens and speeds up (~220 m/s);
            //  2 break-up      - fuel tank goes: the airframe explodes in the
            //                    air and splits into wings / nose / fuselage /
            //                    tail + fragments, each falling ballistically
            //                    with its own drag (spawn_jet_breakup);
            //  3 burning glide - keeps some lift: shallow, fast, burning
            //                    descent, belly-in with a chain of explosions.
            // Flight model: gravity + quadratic drag (terminal velocity per
            // style) + residual lift along the airframe's up axis + thrust;
            // the flight path is pulled toward the nose (weathervaning) so
            // the jet flies like a heavy aircraft, not a leaf.
            f.mode = JetMode::Crash;
            if (f.crash_kind < 0) {
                const uint32_t roll = xorshift32(R) % 100u;
                f.crash_kind = roll < 30u ? 0 : roll < 55u ? 1 : roll < 80u ? 2 : 3;
                f.crash_vel = f.fwd * f.speed;
                glm::vec3 a(frand_range(R, -1.0f, 1.0f), frand_range(R, -0.3f, 0.3f), frand_range(R, -1.0f, 1.0f));
                f.tumble_axis = glm::normalize(a + glm::vec3(1e-3f));
                f.tumble_rate = frand_range(R, 2.5f, 4.5f) * ((xorshift32(R) & 1u) ? 1.0f : -1.0f);
            }
            f.destroy_t += dt;
            glm::vec3 right = glm::normalize(glm::cross(f.fwd, f.up));
            float vt = 250.0f, lift = 0.0f, thrust = 0.0f, align = 1.2f;
            // Nose steering referenced to WORLD down (not the airframe's own
            // pitch axis, which spins with the roll and averaged out): aim at
            // the current heading tilted down by atan(1 / k).
            auto nose_toward = [&](glm::vec3 fw, float k, float rate) {
                glm::vec3 hz(fw.x, 0.0f, fw.z);
                hz = glm::length(hz) > 1e-3f ? glm::normalize(hz) : glm::vec3(1, 0, 0);
                glm::vec3 want = glm::normalize(hz * k + glm::vec3(0.0f, -1.0f, 0.0f));
                return glm::normalize(glm::mix(fw, want, 1.0f - std::exp(-dt * rate)));
            };
            switch (f.crash_kind) {
            case 0: {   // power dive: pitch the nose down to ~75-85 deg
                f.fwd = nose_toward(f.fwd, 0.18f, 1.3f);   // ~80 deg down
                f.up  = glm::normalize(rotate_axis(f.up, f.fwd, 0.6f * f.tumble_rate * 0.25f * dt));
                vt = 300.0f; thrust = f.destroy_t < 3.5f ? 14.0f : 0.0f; align = 1.6f;
                break;
            }
            case 1: {   // spiral: fast roll, nose drops and yaws round world-up
                f.up  = glm::normalize(rotate_axis(f.up, f.fwd, f.tumble_rate * dt));
                f.fwd = glm::normalize(rotate_axis(f.fwd, glm::vec3(0, 1, 0), 0.7f * dt * (f.tumble_rate > 0.0f ? 1.0f : -1.0f)));
                f.fwd = nose_toward(f.fwd, 0.65f, 0.55f);  // steepens to ~57 deg
                vt = 220.0f; lift = 0.25f; align = 0.9f;
                break;
            }
            case 2: {   // break-up: brief tumble, then the airframe comes apart
                f.fwd = glm::normalize(rotate_axis(f.fwd, f.tumble_axis, f.tumble_rate * dt));
                f.up  = glm::normalize(rotate_axis(f.up, f.tumble_axis, f.tumble_rate * dt));
                vt = 140.0f; align = 0.0f;
                if (!f.broke_up && f.destroy_t > 0.35f) {
                    f.broke_up = true;
                    spawn_explosion(f.pos, 1.1f, false);
                    spawn_jet_breakup(f);
                    f.dead = true;              // the pieces carry on as debris
                }
                break;
            }
            default: {  // burning glide: shallow descent, wing rock
                float wob = std::sin(f.destroy_t * 2.3f) * 0.35f;
                f.fwd = nose_toward(f.fwd, 3.0f, 0.35f);   // ~18 deg glide slope
                f.up  = glm::normalize(rotate_axis(glm::vec3(0, 1, 0), f.fwd, wob));
                vt = 200.0f; lift = 0.75f; thrust = 3.0f; align = 1.3f;
                break;
            }
            }
            f.up = glm::normalize(f.up - f.fwd * glm::dot(f.up, f.fwd));
            {
                glm::vec3& v = f.crash_vel;
                float s = std::max(glm::length(v), 1.0f);
                const glm::vec3 vd = v / s;
                glm::vec3 acc(0.0f, -kG, 0.0f);
                acc -= vd * (kG * s * s / (vt * vt));                 // drag: balances g at vt
                // Residual lift: perpendicular to the path, along the
                // airframe's up axis; ~lift*g at 150 m/s.
                glm::vec3 lup = f.up - vd * glm::dot(f.up, vd);
                if (glm::length(lup) > 1e-3f) acc += glm::normalize(lup) * (lift * kG * (s * s) / (150.0f * 150.0f));
                acc += f.fwd * thrust;
                v += acc * dt;
                // Weathervaning: the path turns toward the nose (keeps speed).
                if (align > 0.0f) {
                    s = glm::length(v);
                    v = glm::normalize(glm::mix(v / s, f.fwd, 1.0f - std::exp(-dt * align))) * s;
                }
                f.speed = glm::length(v);
            }
            f.pos += f.crash_vel * dt;
            f.turn_g = 0.0f;
            float gh = ground_h(f.pos.x, f.pos.z);
            if (!f.dead && (f.pos.y <= gh + 1.0f || f.destroy_t > 30.0f)) {
                f.pos.y = std::max(f.pos.y, gh);
                const bool water = gh <= rt_.water_level + 0.05f;
                // Huge impact: main blast + secondary detonations (fuel,
                // ordnance) scattered along the momentum direction.
                spawn_explosion(f.pos, water ? 1.6f : 2.3f, true);
                glm::vec3 hv(f.crash_vel.x, 0.0f, f.crash_vel.z);
                float hs = glm::length(hv);
                glm::vec3 hd = hs > 1.0f ? hv / hs : glm::vec3(1, 0, 0);
                int n = (f.crash_kind == 3) ? 4 : 2;
                for (int k = 1; k <= n; ++k) {
                    float along = (f.crash_kind == 3) ? 22.0f * float(k) : frand_range(R, 6.0f, 18.0f);
                    glm::vec3 side = glm::vec3(-hd.z, 0, hd.x) * frand_range(R, -8.0f, 8.0f);
                    glm::vec3 p = f.pos + hd * along + side;
                    p.y = ground_h(p.x, p.z);
                    pending_booms_.push_back({ p, frand_range(R, 0.8f, 1.3f), true,
                                               0.25f * float(k) + frand_range(R, 0.0f, 0.35f) });
                }
                log::infof("[jets] id %u crashed (kind %d) after %.1f s at %.0f m/s, %.0f deg down",
                           f.id, f.crash_kind, f.destroy_t, glm::length(f.crash_vel),
                           glm::degrees(std::asin(glm::clamp(-f.crash_vel.y / std::max(glm::length(f.crash_vel), 1.0f), -1.0f, 1.0f))));
                f.dead = true;
            }
        } else if (f.mode == JetMode::Player) {
            pilot_fly(f, dt);                    // (a flyable aircraft: parked, flown by a player here, or another machine's - pilot.cpp)
        } else if (f.mode == JetMode::Taxi) {
            taxi_fly(f, dt);                     // (an aircraft on the ground going somewhere, or on its circuit: taxi_world.cpp)
        } else if (f.mode == JetMode::Base) {
            airfield_fly(f, dt);                 // (an aircraft of the airfield's on its runway, taking off or landing: airfield.cpp)
        } else {
            SpacejetFlight* lead = find_by_id(f.leader_id);
            if (f.leader_id != 0 && !lead) {
                // promoted to leader (its leader shot down): it flies the rest of the leader's route, if it had one
                const SpacejetState::Route* old = Z.route_of(f.leader_id);
                f.leader_id = 0;
                f.mode = JetMode::Ingress;
                f.target = glm::vec3(0.0f);
                f.mode_t = 0.0f;
                if (old) {
                    SpacejetState::Route r = *old;
                    r.id = f.id;
                    Z.routes.push_back(r);
                    choose_next(f);
                }
            }
            glm::vec3 desired = f.fwd;
            bool hold_alt = true;
            float max_g = 6.0f;
            float speed_cmd = 115.0f;
            const SpacejetState::Route* my_route = Z.route_of(lead ? lead->id : f.id);
            if (my_route) speed_cmd = my_route->speed;
            if (lead) {
                // ---- Wingman: fly the slot, lead it slightly ----
                glm::vec3 lr = glm::normalize(glm::cross(lead->fwd, lead->up));
                glm::vec3 slot_w = lead->pos + lr * f.slot.x + lead->up * f.slot.y +
                                   lead->fwd * f.slot.z;
                glm::vec3 aim = slot_w + lead->fwd * 45.0f - f.pos;
                desired = glm::normalize(aim);
                float along = glm::dot(slot_w - f.pos, lead->fwd);
                speed_cmd = lead->speed + glm::clamp(along * 0.8f, -25.0f, 25.0f);
                max_g = 8.0f;
                hold_alt = false;
                if (lead->mode == JetMode::Loop) {
                    if (f.mode != JetMode::Loop) { f.mode = JetMode::Loop; f.loop_rate = lead->loop_rate; }
                }
                else if (f.mode == JetMode::Loop) f.mode = JetMode::Ingress;
                // Copy the leader's bomb release.
                if (lead->bomb_dropped && !f.bomb_dropped && lead->mode == JetMode::Turn) {
                    f.bomb_dropped = true;
                    Bomb b{};
                    b.pos = f.pos - f.up * 1.5f;
                    b.vel = f.fwd * f.speed;
                    b.prev_pos = b.pos;
                    b.chute = ((lead->id * 7u + uint32_t(lead->sorties)) % 5u) < 3u;
                    b.phase = float(f.id) * 1.7f;
                    if (game_.aircraft_bombs) bombs_.push_back(b);
                }
                if (!lead->bomb_dropped) f.bomb_dropped = false;
            } else {
                // ---- Leader maneuvers ----
                switch (f.mode) {
                case JetMode::Ingress: {
                    glm::vec3 to = f.target - f.pos; to.y = 0.0f;
                    desired = glm::normalize(to + glm::vec3(1e-3f, 0, 0));
                    if (glm::length(to) < 450.0f) choose_next(f);
                    break;
                }
                case JetMode::Orbit: {
                    glm::vec3 rad(f.pos.x - f.orbit_c.x, 0.0f, f.pos.z - f.orbit_c.y);
                    float d = glm::length(rad);
                    glm::vec3 ru = d > 1.0f ? rad / d : glm::vec3(1, 0, 0);
                    glm::vec3 tang = glm::cross(glm::vec3(0, 1, 0), ru) * f.orbit_dir;
                    desired = glm::normalize(tang - ru * glm::clamp((d - f.orbit_r) / f.orbit_r * 2.0f, -1.0f, 1.0f));
                    if (f.mode_t > f.target.x) choose_next(f);
                    break;
                }
                case JetMode::BombRun: {
                    glm::vec3 to = f.target - f.pos; to.y = 0.0f;
                    float hd = glm::length(to);
                    desired = to / std::max(hd, 1e-3f);
                    // Fly the run lower: ~100 m above the aim point.
                    f.cruise_alt = 100.0f;
                    float h = std::max(f.pos.y - f.target.y, 1.0f);
                    // Ballistic impact prediction for a release NOW: the bomb
                    // keeps the jet's velocity (incl. dive), falls h metres.
                    // Light drag (fx.cpp) shortens range ~4 %.
                    glm::vec3 v0 = f.fwd * f.speed;
                    // Airstrike: a level release (the aircraft may still be
                    // settling onto its run altitude - a climbing release
                    // lobbed the bomb from 900 m out).
                    if (f.strike) v0 = glm::normalize(glm::vec3(f.fwd.x, 0.0f, f.fwd.z) + glm::vec3(1e-4f)) * f.speed;
                    float vy = v0.y;
                    float t_fall = (vy + std::sqrt(vy * vy + 2.0f * kG * h)) / kG;
                    glm::vec3 impact = f.pos + glm::vec3(v0.x, 0.0f, v0.z) * (t_fall * 0.96f);
                    {
                        // Free-fall bombs: integrate the same gravity + quadratic
                        // drag the bomb itself flies with (fx.cpp) down to the
                        // target's height. The closed form above (drag as a flat
                        // 4 %) fell 14 m short from a 180 m release.
                        glm::vec3 bp = f.pos - f.up * 1.5f, bv = v0;
                        const float sdt = 0.02f;
                        for (int k = 0; k < 900 && bp.y > f.target.y; ++k) {
                            const float sp = glm::length(bv);
                            bv += (glm::vec3(0.0f, -kG, 0.0f) - bv * (sp * 0.00025f)) * sdt;
                            bp += bv * sdt;
                        }
                        impact = bp;
                    }
                    // Parachute bombs (3 runs in 5): short forward carry until the
                    // canopy bites, then a slow descent drifting with the wind.
                    const bool chute = !f.strike && ((f.id * 7u + uint32_t(f.sorties)) % 5u) < 3u;
                    if (chute)
                        impact = f.pos + glm::vec3(v0.x, 0.0f, v0.z) * 0.74f +
                                 glm::vec3(wind_vel_.x, 0.0f, wind_vel_.z) * (h / 8.5f);
                    glm::vec3 hf = glm::normalize(glm::vec3(f.fwd.x, 0, f.fwd.z) + glm::vec3(1e-4f));
                    glm::vec3 miss = f.target - impact; miss.y = 0.0f;
                    float along = glm::dot(miss, hf);                 // >0: impact short
                    float cross_err = glm::length(miss - hf * along);
                    // The called airstrike always releases: as soon as the predicted impact
                    // reaches the target along the track, whatever the height and however far
                    // the aircraft is off to the side (over high ground it had to fly higher
                    // than the 190 m limit, or could not line up within 35 m - and then flew
                    // past without dropping). The bomb is given the sideways speed that
                    // takes it onto the mark.
                    const bool strike_release = f.strike && along <= 0.0f;
                    if (!f.bomb_dropped && (strike_release || (along <= 0.0f && along > -60.0f &&
                        cross_err < 35.0f && h < 190.0f))) {
                        f.bomb_dropped = true;
                        Bomb b{};
                        b.pos = f.pos - f.up * 1.5f;
                        b.vel = v0;
                        if (f.strike) {
                            glm::vec3 corr = (miss - hf * along) / std::max(t_fall, 0.5f);
                            const float cl = glm::length(corr);
                            if (cl > 70.0f) corr *= 70.0f / cl;
                            b.vel += corr;
                        }
                        b.prev_pos = b.pos;
                        b.chute = chute;
                        b.phase = float(f.id) * 1.7f;
                        if (f.strike) {
                            b.strike = true;
                            b.strike_remote = f.strike_remote;
                            b.size = 1.6f;
                            if (!f.strike_remote) { airstrike_.phase = 2; airstrike_.t = 0.0f; }
                        }
                        if (game_.aircraft_bombs || f.strike) bombs_.push_back(b);
                        log::infof("[jets] bomb away -> (%.0f, %.0f)%s from (%.0f, %.0f, %.0f) h %.0f along %.1f speed %.0f t %.1f", f.target.x, f.target.z, f.strike ? " (airstrike)" : "", f.pos.x, f.pos.y, f.pos.z, h, along, f.speed, f.t);
                        // Pull up and reverse.
                        f.mode = JetMode::Turn;
                        f.mode_t = 0.0f;
                        glm::vec3 back(-f.fwd.x, 0.0f, -f.fwd.z);
                        f.target = glm::normalize(back + glm::vec3(1e-3f, 0, 0));
                        f.cruise_alt = frand_range(R, 120.0f, 170.0f);
                        f.orbit_dir = (xorshift32(R) & 1u) ? 1.0f : -1.0f;
                    } else if (f.mode_t > 45.0f) {
                        choose_next(f);
                    }
                    break;
                }
                case JetMode::Loop:
                    hold_alt = false;
                    break;
                case JetMode::Turn: {
                    // First 2.5 s: climb out straight, then a hard
                    // banked climbing reversal toward `target` heading.
                    if (f.mode_t < 2.5f) {
                        // Fixed ~19 deg climb relative to the HORIZON (was
                        // relative to the nose -> compounding pull-up).
                        glm::vec3 fh = glm::normalize(glm::vec3(f.fwd.x, 0, f.fwd.z) + glm::vec3(1e-4f));
                        desired = glm::normalize(fh + glm::vec3(0, 0.35f, 0));
                        hold_alt = false;
                    } else {
                        // Level banked reversal to the chosen side (the
                        // shortest-arc 180 went up and over - an Immelmann
                        // that left jets 500+ m up).
                        glm::vec3 fh = glm::normalize(glm::vec3(f.fwd.x, 0, f.fwd.z) + glm::vec3(1e-4f));
                        glm::vec3 lat = glm::cross(glm::vec3(0, 1, 0), fh) * f.orbit_dir;
                        desired = glm::normalize(fh * 0.15f + lat);
                        max_g = 6.5f;
                        if (glm::dot(glm::normalize(glm::vec3(f.fwd.x, 0, f.fwd.z) + glm::vec3(1e-4f)),
                                     f.target) > 0.96f) {
                            f.mode = JetMode::Ingress;    // back over the castle
                            f.mode_t = 0.0f;
                            f.target = point_in(pick_zone(), 0.3f);   // back over a patrol area
                        }
                    }
                    if (f.mode_t > 30.0f) choose_next(f);
                    break;
                }
                case JetMode::Egress: {
                    glm::vec3 to = f.target - f.pos; to.y = 0.0f;
                    desired = glm::normalize(to + glm::vec3(1e-3f, 0, 0));
                    glm::vec2 hp(f.pos.x, f.pos.z);
                    if (my_route) {
                        // (the air traffic's: gone once well out beyond the area and far from the player - its group with it)
                        const glm::vec3 eye = current_frame_view_.eye_pos;
                        if (glm::length(hp - Z.coast.mid) > Z.coast.area_r + 5000.0f && glm::distance(glm::vec2(eye.x, eye.z), hp) > 6000.0f) {
                            log::infof("[jets] t=%.0f id %u: %s sortie %d gone at (%.0f, %.0f) after %.0f s", Z.air_t, f.id, game::air::kind_name(my_route->kind),
                                       my_route->sortie, double(f.pos.x), double(f.pos.z), double(f.t));
                            f.dead = true; f.trail.clear();
                            for (auto& o : spacejet_->flights) if (o.leader_id == f.id) { o.dead = true; o.trail.clear(); }
                        }
                    } else if (glm::length(hp - Z.zone_mid) > Z.zone_reach + 400.0f && f.id != test_pass_id) { f.dead = true; f.trail.clear(); }
                    break;
                }
                default: break;
                }
            }

            const float gh_here  = ground_h(f.pos.x, f.pos.z);
            if (f.mode == JetMode::Loop) {
                // Pitch program: constant-rate pull through 360 deg about
                // the wing axis (lift toward the loop centre).
                glm::vec3 right = glm::normalize(glm::cross(f.fwd, f.up));
                float da = f.loop_rate * dt;
                glm::vec3 nf = glm::normalize(rotate_axis(f.fwd, right, da));
                f.up  = glm::normalize(rotate_axis(f.up, right, da));
                f.turn_g = f.loop_rate * f.speed / kG;
                f.fwd = nf;
                f.loop_done += da;
                if (!lead && (f.loop_done >= 6.2831853f || f.pos.y < gh_here + 45.0f)) {
                    // level out (re-erect up) and carry on
                    f.up = glm::vec3(0, 1, 0);
                    choose_next(f);
                }
            } else {
                // ---- Altitude hold + terrain avoidance ----
                if (hold_alt) {
                    float want = gh_here + f.cruise_alt;
                    desired.y += glm::clamp((want - f.pos.y) / 160.0f, -0.35f, 0.35f);
                }
                glm::vec3 ahead = f.pos + f.fwd * f.speed * 3.0f;
                float gh_ahead = std::max(ground_h(ahead.x, ahead.z),
                                          ground_h((f.pos.x + ahead.x) * 0.5f,
                                                   (f.pos.z + ahead.z) * 0.5f));
                float clear = std::min(f.pos.y - gh_here, ahead.y - gh_ahead);
                if (clear < 70.0f)
                    desired.y += glm::clamp((70.0f - clear) / 35.0f, 0.0f, 1.5f);
                desired.y = glm::clamp(desired.y, -0.55f, 0.85f);
                desired = glm::normalize(desired);

                // ---- Flight core: g-limited turn + coordinated bank ----
                float max_rate = max_g * kG / std::max(f.speed, 30.0f);
                glm::vec3 nf = rotate_toward(f.fwd, desired, max_rate * dt);
                glm::vec3 acc = (nf - f.fwd) / std::max(dt, 1e-5f) * f.speed;          // lateral accel
                f.turn_g = glm::length(acc) / kG;
                glm::vec3 up_t = acc + glm::vec3(0.0f, kG, 0.0f);     // lift vector
                f.fwd = nf;
                up_t -= f.fwd * glm::dot(up_t, f.fwd);
                if (glm::length(up_t) > 1e-3f) up_t = glm::normalize(up_t);
                else up_t = f.up;
                float k = 1.0f - std::exp(-dt * 3.5f);                // roll response
                f.up = glm::normalize(glm::mix(f.up, up_t, k));
                f.up = glm::normalize(f.up - f.fwd * glm::dot(f.up, f.fwd));
            }
            // Energy: climbing bleeds speed, diving gains; throttle
            // pulls back toward the commanded speed.
            f.speed += (-kG * f.fwd.y * 0.55f + (speed_cmd - f.speed) * 0.35f) * dt;
            f.speed = glm::clamp(f.speed, 70.0f, 185.0f);
            f.pos += f.fwd * f.speed * dt;
            if (f.pos.y < gh_here + 25.0f) f.pos.y = gh_here + 25.0f;   // hard floor
            if (f.t > (my_route ? 1800.0f : 300.0f) && !f.home_base && !f.flyable) { f.dead = true; }      // (a route round the whole area takes 5 - 8 minutes)
        }

        // Exhaust trail sample.
        f.trail_acc += dt;
        // (no vapour trail from an aircraft on the ground or rolling slowly: it piled up behind one standing on
        //  the runway into a lit ball of smoke - airfield.cpp; nor on the take-off roll, the landing roll)
        if (!f.dead && f.trail_acc >= 0.04f && (f.destroying || (!f.on_wheels && f.speed > 50.0f))) {
            f.trail_acc = 0.0f;
            f.trail.push_back({ f.pos - f.fwd * (half_len * 0.9f), f.t, f.turn_g,
                                f.destroying ? 1.0f : 0.0f });
        }
        (void)half_len;
    }

    // VIBE_AIR_CHASE=<behind>,<up>,<side> (metres): a test picture of a patrol group - from 20 s into the first patrol
    // with wingmen, the eye rides that far behind / over / beside its leader, looking at it; the picture 4 s later.
    if (static const char* chase = std::getenv("VIBE_AIR_CHASE"); chase) {      // VIBE_AIR_CHASE=<behind>,<up>,<side>: the eye rides with the first patrol group from 20 s into it, the picture 4 s later
        static float cb = 70.0f, cu = 14.0f, cs = 25.0f;
        static bool read = false, shot = false;
        if (!read) { read = true; std::sscanf(chase, "%f,%f,%f", &cb, &cu, &cs); }
        for (const auto& f : spacejet_->flights) {
            if (f.dead || f.destroying || f.leader_id != 0 || f.t < 20.0f || !Z.route_of(f.id) || Z.route_of(f.id)->kind != game::air::Kind::Patrol) continue;
            bool group = false;
            for (const auto& o : spacejet_->flights) if (!o.dead && o.leader_id == f.id) group = true;
            if (!group) continue;
            const glm::vec3 hf = glm::normalize(glm::vec3(f.fwd.x, 0.0f, f.fwd.z) + glm::vec3(1e-4f));
            const glm::vec3 rgt(-hf.z, 0.0f, hf.x);
            const glm::vec3 eye = f.pos - hf * cb + glm::vec3(0.0f, cu, 0.0f) + rgt * cs;
            const float eye_h = player_.eye_position().y - player_.position.y;
            fly_mode_ = true;
            player_.position = eye - glm::vec3(0.0f, eye_h, 0.0f);
            const glm::vec3 d = f.pos - hf * 10.0f - eye;
            player_.yaw = std::atan2(d.x, -d.z);
            player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
            player_.velocity = glm::vec3(0.0f);
            prev_player_position_ = player_.position;
            if (!shot) {
                shot = true;
                opts_.screenshot_after_frames = int(frame_number_) + 240;
                if (opts_.max_frames >= 0) opts_.max_frames = opts_.screenshot_after_frames + 20;
                log::infof("[jets] VIBE_AIR_CHASE: riding with patrol leader %u at (%.0f, %.0f, %.0f), the picture in 240 frames", f.id, f.pos.x, f.pos.y, f.pos.z);
            }
            break;
        }
    }
    // Periodic AI trace (every 10 s) - cheap, helps tune behaviour.
    static float ai_log_t = 0.0f;
    ai_log_t += dt;
    static const float trace_every = [] { const char* e = std::getenv("VIBE_LOG_JETS_EVERY"); return e ? std::max(0.5f, float(std::atof(e))) : 10.0f; }();      // VIBE_LOG_JETS_EVERY=<s>: the [jets] trace of every aircraft in the air this often (default 10 s)
    if (ai_log_t > trace_every) {
        ai_log_t = 0.0f;
        static const char* kModeName[] = { "ingress", "orbit", "bombrun", "loop", "turn", "egress", "crash", "base", "player", "taxi" };      // (JetMode, in order)
        for (const auto& f : spacejet_->flights) {
            if (f.dead) continue;
            if ((f.flyable && f.pilot == 0) || (f.taxi >= 0 && f.taxi_ground)) continue;      // (parked, or on the ground taxiing)
            const SpacejetState::Route* rt = Z.route_of(f.leader_id ? f.leader_id : f.id);
            log::infof("[jets] t=%.0f id %u %s%s pos (%.0f, %.0f, %.0f) agl %.0f spd %.0f g %.1f%s%s",
                       Z.air_t, f.id, f.leader_id ? "wing " : "lead ", kModeName[int(f.mode)],
                       f.pos.x, f.pos.y, f.pos.z,
                       f.pos.y - std::max(sample_terrain_height(f.pos.x, f.pos.z), rt_.water_level),
                       f.speed, f.turn_g, rt ? " " : "", rt ? game::air::kind_name(rt->kind) : "");
        }
    }
    // routes of flights no longer here
    Z.routes.erase(std::remove_if(Z.routes.begin(), Z.routes.end(), [&](const SpacejetState::Route& r) {
        for (const auto& f : spacejet_->flights) if (f.id == r.id) return false;
        return true; }), Z.routes.end());
    tick_jet_audio(dt);
    tick_jet_debris(dt);
    for (auto& f : spacejet_->flights)   // voices of removed jets stop with them
        if (f.dead && f.trail.empty() && f.snd_voice && audio_) world_sound_->stop_voice(f.snd_voice, 0.3f);
    spacejet_->flights.erase(
        std::remove_if(spacejet_->flights.begin(), spacejet_->flights.end(),
                       [](const SpacejetFlight& f) { return f.dead && f.trail.empty(); }),
        spacejet_->flights.end());
}

// Predictive flyby audio. Each clip is a recorded single pass whose
// loudness peak marks the closest approach. For every jet we predict, from
// its current position and velocity, WHEN it will pass closest to the
// listener (t_ca) and HOW close (d_min), then:
//   * rate: a pass sweeps by in ~2*sqrt(3)*d_min/speed seconds of
//     "within 6 dB of peak" (inverse-square law); the clip's own 6 dB
//     window is W_ref. Playback rate = W_ref / that, clamped, so fast /
//     close passes play shorter (and a bit higher) and slow / distant ones
//     longer (and lower).
//   * timing: start when t_ca equals the clip's pre-peak length at that
//     rate, so the recorded peak lands on the real closest approach; if
//     the jet is already nearer than that, seek into the clip.
//   * volume from d_min (the clip itself carries approach / recede).
//   * position follows the jet every frame (panning), no attenuation.
// Shot-down / crashing jets fade their pass out (the crash has its own
// explosion sounds).
// Mid-air break-up: every JetChunk becomes a falling piece that starts
// exactly where it sat on the airframe (same rotation, its own centroid),
// with the jet's velocity plus an outward blast kick and a random tumble;
// plus a spray of small burning fragments.
void VulkanEngine::spawn_jet_breakup(const SpacejetFlight& f) {
    auto& R = spacejet_->rng_state;
    const glm::vec3 z = -glm::normalize(f.fwd);
    const glm::vec3 x = glm::normalize(glm::cross(f.up, z));
    const glm::vec3 y = glm::cross(z, x);
    const glm::mat3 rot(x, y, z);
    const float S = spacejet_->base_scale * f.scale;
    static uint32_t next_id = 1;
    for (size_t k = 0; k < spacejet_->chunks.size(); ++k) {
        const JetChunk& ch = spacejet_->chunks[k];
        if (ch.parts.empty()) continue;
        JetDebris d{};
        d.chunk = int(k);
        d.pos = f.pos + rot * (S * (ch.centroid_raw + spacejet_->centre_offset));
        d.prev_pos = d.pos;
        glm::vec3 out = d.pos - f.pos;
        out = glm::length(out) > 1e-3f ? glm::normalize(out) : glm::vec3(0, 1, 0);
        d.vel = f.crash_vel + out * frand_range(R, 8.0f, 22.0f) + glm::vec3(0.0f, frand_range(R, 0.0f, 10.0f), 0.0f);
        d.rot = d.prev_rot = rot;
        glm::vec3 ax(frand_range(R, -1, 1), frand_range(R, -1, 1), frand_range(R, -1, 1));
        d.spin_axis = glm::normalize(ax + glm::vec3(1e-3f));
        d.spin_rate = frand_range(R, 1.5f, 6.0f) * (k < 2 ? 1.6f : 1.0f);   // wings flip faster
        d.scale = f.scale;
        d.vt = ch.drag_vt * frand_range(R, 0.85f, 1.15f);
        d.burning = (k >= 2) || (xorshift32(R) & 1u);
        d.id = next_id++;
        jet_debris_.push_back(std::move(d));
    }
    const int nfrag = 10 + int(xorshift32(R) % 6u);
    for (int i = 0; i < nfrag; ++i) {
        JetDebris d{};
        d.chunk = -1;
        d.pos = d.prev_pos = f.pos;
        glm::vec3 dir(frand_range(R, -1, 1), frand_range(R, -0.6f, 1), frand_range(R, -1, 1));
        d.vel = f.crash_vel * 0.8f + glm::normalize(dir + glm::vec3(1e-3f)) * frand_range(R, 15.0f, 45.0f);
        glm::vec3 ax(frand_range(R, -1, 1), frand_range(R, -1, 1), frand_range(R, -1, 1));
        d.spin_axis = glm::normalize(ax + glm::vec3(1e-3f));
        d.spin_rate = frand_range(R, 4.0f, 12.0f);
        d.scale = frand_range(R, 0.25f, 0.7f) * f.scale;
        d.vt = frand_range(R, 35.0f, 70.0f);
        d.burning = (xorshift32(R) % 3u) == 0u;
        d.id = next_id++;
        jet_debris_.push_back(std::move(d));
    }
    if (jet_debris_.size() > 160) jet_debris_.erase(jet_debris_.begin(), jet_debris_.begin() + 40);
    log::infof("[jets] id %u broke up in the air at %.0f m/s: %zu pieces falling", f.id, glm::length(f.crash_vel), jet_debris_.size());
}

void VulkanEngine::tick_jet_debris(float dt) {
    if (jet_debris_.empty()) return;
    auto& R = spacejet_->rng_state;
    // Impacts are deferred: spawn_explosion -> blast_vegetation appends
    // (and trims) jet_debris_, which would invalidate this loop.
    struct Impact { glm::vec3 pos; float size; };
    std::vector<Impact> impacts;
    for (auto& d : jet_debris_) {
        if (d.dead) continue;
        d.t += dt;
        d.prev_pos = d.pos;
        d.prev_rot = d.rot;
        float s = std::max(glm::length(d.vel), 1.0f);
        glm::vec3 acc(0.0f, -kG, 0.0f);
        acc -= (d.vel / s) * (kG * s * s / (d.vt * d.vt));
        d.vel += acc * dt;
        d.pos += d.vel * dt;
        d.rot = glm::mat3(glm::rotate(glm::mat4(1.0f), d.spin_rate * dt, d.spin_axis)) * d.rot;
        if (d.chunk >= 0 || d.burning) {
            if (d.trail.empty() || d.t - d.trail.back().w > 0.06f) d.trail.push_back(glm::vec4(d.pos, d.t));
            while (!d.trail.empty() && d.t - d.trail.front().w > 3.0f) d.trail.erase(d.trail.begin());
        }
        const float gh = std::max(sample_terrain_height(d.pos.x, d.pos.z), rt_.water_level);
        if (d.pos.y <= gh + 0.3f || d.t > 25.0f) {
            d.pos.y = std::max(d.pos.y, gh);
            if (d.chunk >= 0) impacts.push_back({ d.pos, d.chunk == 4 ? 1.2f : frand_range(R, 0.45f, 0.75f) });
            d.dead = true;
        }
    }
    jet_debris_.erase(std::remove_if(jet_debris_.begin(), jet_debris_.end(),
                                     [](const JetDebris& d) { return d.dead; }),
                      jet_debris_.end());
    for (const Impact& i : impacts) spawn_explosion(i.pos, i.size, true);
}

void VulkanEngine::tick_jet_audio(float dt) {
    if (!audio_) return;
    struct ClipInfo { ClipID id; float peak_s, w_ref_s, len_s, gain; };
    static const ClipInfo kClips[3] = {
        { ClipID::JetFlyby1, 3.70f, 3.50f, 15.0f, 1.00f },
        { ClipID::JetFlyby2, 6.60f, 3.30f, 15.0f, 1.00f },
        { ClipID::JetFlyby3, 3.50f, 2.60f, 15.0f, 1.70f },   // recorded ~5 dB quieter
    };
    const glm::vec3 eye = player_.eye_position();
    static const bool rec_pass = std::getenv("VIBE_JET_RECORDED") != nullptr;
    int active = 0;
    for (const auto& f : spacejet_->flights) if (f.snd_voice && world_sound_->voice_playing(f.snd_voice)) ++active;

    for (auto& f : spacejet_->flights) {
        f.snd_cool = std::max(0.0f, f.snd_cool - dt);
        if (f.snd_voice) {
            if (!world_sound_->voice_playing(f.snd_voice)) {
                f.snd_voice = 0;
                f.snd_cool = 3.0f;
            } else if (f.destroying || f.dead) {
                world_sound_->stop_voice(f.snd_voice, 0.8f);
                f.snd_voice = 0;
                f.snd_cool = 1e9f;          // never again for this jet
            } else {
                // (heard from where the jet was when the sound left: engine/jet_roar.h)
                { const glm::vec3 vj = f.fwd * std::max(f.speed, 1.0f); world_sound_->set_voice(f.snd_voice, f.pos - vj * jet_roar::delay_straight(f.pos, vj, eye), f.snd_vol * (rec_pass ? 1.0f : jet_roar::live.knee * jet_roar::live.undo_duck)); }      // (the jets' knee, x 1/duck: they keep their loudness over the ducked mix - jet_roar.h)
                // Re-predict while approaching (jets turn, loop, orbit):
                // steer the rate within +-15 % of the pass's base rate so
                // the clip's peak keeps landing on the real closest
                // approach; if the jet turns away before the peak, fade.
                const ClipInfo& c = kClips[f.snd_clip];
                const float pos_s = world_sound_->voice_time(f.snd_voice);
                if (pos_s < c.peak_s - 0.3f) {
                    const glm::vec3 r = f.pos - eye;
                    const glm::vec3 v = f.fwd * std::max(f.speed, 1.0f);
                    const float t_ca = -glm::dot(r, v) / glm::dot(v, v);
                    const float d_min = glm::length(r + v * std::max(t_ca, 0.0f));
                    const float t_heard = t_ca + d_min / sound_space::kSpeedOfSound;      // (the closest approach is heard this much later)
                    if (t_heard < -0.5f || d_min > 900.0f) {
                        world_sound_->stop_voice(f.snd_voice, 2.0f);   // no pass coming after all
                        f.snd_voice = 0;
                        f.snd_cool = 2.5f;
                    } else if (t_heard > 0.2f) {
                        float want = (c.peak_s - pos_s) / t_heard;
                        want = glm::clamp(want, f.snd_rate * 0.85f, f.snd_rate * 1.15f);
                        world_sound_->set_voice_rate(f.snd_voice, glm::clamp(want, 0.6f, 1.6f));
                    }
                } else {
                    if (!f.snd_peaked && pos_s >= c.peak_s) {
                        f.snd_peaked = true;
                        const glm::vec3 r = f.pos - eye;
                        const glm::vec3 v = f.fwd * std::max(f.speed, 1.0f);
                        log::infof("[jet-audio] id %u clip peak: jet at %.0f m, closest approach in %.2f s",
                                   f.id, glm::length(r), -glm::dot(r, v) / glm::dot(v, v));
                    }
                    world_sound_->set_voice_rate(f.snd_voice, f.snd_rate);   // recede at the base rate
                }
            }
            continue;
        }
        if (f.dead || f.destroying || f.snd_cool > 0.0f || active >= 4) continue;
        // (every aircraft's engine is synthesised as it sounds - pilot.cpp pilot_audio_tick. A recorded pass
        //  plays for a jet passing at a medium height (engine/jet_roar.h pass_wanted: 150 - 1500 m over the
        //  ground, within 700 m, the listener on the ground), and for every pass with VIBE_JET_RECORDED=1;
        //  never for the aircraft the player flies. VIBE_NO_JET_ROAR=1: none.)
        static const bool rec = std::getenv("VIBE_JET_RECORDED") != nullptr, no_roar = std::getenv("VIBE_NO_JET_ROAR") != nullptr;
        if (f.flyable && (f.pilot != 2 || rec)) continue;

        const glm::vec3 r = f.pos - eye;
        const glm::vec3 v = f.fwd * std::max(f.speed, 1.0f);
        const float v2 = glm::dot(v, v);
        const float t_ca = -glm::dot(r, v) / v2;              // s until closest approach
        const float d_min = glm::length(r + v * std::max(t_ca, 0.0f));
        if (d_min > 700.0f || t_ca < -1.5f) continue;          // too far / long gone
        if (!rec) {
            if (no_roar) continue;
            const float gh = std::max(sample_terrain_height(f.pos.x, f.pos.z), rt_.water_level);
            const float ear_gh = std::max(sample_terrain_height(eye.x, eye.z), rt_.water_level);
            if (!jet_roar::pass_wanted(f.pos.y - gh, d_min, eye.y - ear_gh)) continue;
        }
        const float t_heard = t_ca + d_min / sound_space::kSpeedOfSound;      // (the closest approach is heard this much later)

        const ClipInfo& c = kClips[f.id % 3];
        const float sweep = 3.46f * std::max(d_min, 20.0f) / std::sqrt(v2);
        const float rate = glm::clamp(c.w_ref_s / sweep, 0.75f, 1.4f);
        const float lead = c.peak_s / rate;                    // real seconds before the peak
        if (t_heard > lead) continue;                          // not yet: start later
        // Seek so the clip peak coincides with the heard closest approach (already-near jets).
        const float start_s = std::max(0.0f, c.peak_s - t_heard * rate);
        if (start_s > c.peak_s - 1.5f) continue;   // need an audible approach, never start at the peak
        // (its loudest moment on the jets' physical curve at the closest approach - jet_roar.h pass_volume;
        //  VIBE_JET_RECORDED=1: the old rule)
        float vol = (rec ? glm::clamp(160.0f / std::max(d_min, 25.0f), 0.10f, 1.0f) : jet_roar::pass_volume(d_min)) * c.gain;
        if (f.leader_id != 0) vol *= 0.6f;                     // wingmen under the lead
        f.snd_vol = vol;
        f.snd_rate = rate;
        f.snd_clip = int(f.id % 3);
        f.snd_peaked = false;
        f.snd_voice = world_sound_->play_tracked(c.id, f.pos - v * jet_roar::delay_straight(f.pos, v, eye),
                                                 vol * (rec ? 1.0f : jet_roar::live.knee * jet_roar::live.undo_duck), rate, start_s);
        if (f.snd_voice) {
            ++active;
            log::infof("[jet-audio] id %u pass in %.1f s at %.0f m (speed %.0f): clip %d rate %.2f start %.1f s vol %.2f",
                       f.id, t_ca, d_min, std::sqrt(v2), int(f.id % 3) + 1, rate, start_s, vol);
        }
        else f.snd_cool = 5.0f;
    }
}

}  // namespace vibe
