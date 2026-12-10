// CRATERS THAT LAST, HOLES IN THE ROAD, AND THE SECURITY CENTRE IN THE GAME (2026-12-03).
// The owner: "bomb craters should [not] have grass remaining. show only dirt. also when we hit a road." -
// "when a hole is made by a bomb on the road the cars are driving through it like nothing happened ... when
// the hole is really big let cars drive around it, even through grass. also let police come (make it part
// of central security system)".
//
// Three things live here, each a thin layer over a module without engine types:
//
//   THE CRATER LIST (engine/crater_shape.h). make_crater (craters.cpp) digs the hole and calls crater_note:
//   the crater is kept in home coordinates (up to kCraterKeep), the scene UBO's 24 slots hold the nearest
//   to the eye (craters_frame: every frame, slot-stable). The list is the SESSION'S (2026-12-04: nothing of a
//   crater is written to disk - not the list, not the hole: away from the home tile the hole lies in the
//   region store's session tiles, regions.cpp - so a fresh start has no craters). Every shader that draws or plants the ground reads the list:
//   the terrain (crater mud, no paving, the highway's asphalt broken off - terrain_rm_*.glsl), the grass
//   placement (tuft_place.comp: plant_gpu.cpp sends the craters near the eye with its numbers).
//
//   HOLES (npc/hazard.h). A crater deeper than kHoleMinDepth is a hazard: an outline in the one space of
//   all vehicles (VSys::Hazard, parked - the guard keeps every system's vehicles out of it) and an
//   npc::Obstacle with `hole` for the traffic and the commuters (hazard_obstacles, from jeep.cpp
//   npc_feed_obstacles), who go round it - over the verge and the grass where the asphalt is not enough
//   and nothing stands there (offroad_solid, given to the NPC world as set_solid).
//
//   THE SECURITY CENTRE (npc/security.h). security_report() is the one way in for every incident; the
//   centre sends the nearest police car (npc::World::police_send), which comes with its siren, stops
//   clear of the hole with its lights on, its officer gets out, and holds the scene. While it is held,
//   red flares burn on the road before the hole (GPU particles). Only the machine that steps the NPC
//   world runs it.
//
//   HOW TO REPORT SOMETHING NEW: `security_report(int(npc::IncidentKind::ShotsFired), pos, 0.4f)` from
//   wherever the game notices it (kinds: npc/security.h; severity 0..1; radius: how big the thing is, a
//   unit stops 30 m clear of it). Reports within 60 m of an incident still dealt with are that incident.
//
// Hooks: VIBE_LOG_SECURITY=1 (every 5 s the centre's line and each unit's state; its events are always
// logged), VIBE_NO_SECURITY=1 (no dispatch), VIBE_NO_HOLES=1 (craters are no hazards: cars drive in),
// VIBE_TEST_INCIDENT=<frame>,<kind 0..4>,<x>,<z>[,<severity>] (a report without a bomb),
// VIBE_SECURITY_CAM=1 (the eye is put by the first unit that reaches a scene, looking at it and the hole;
// with --screenshot the picture is taken a few seconds after its officer is out).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/server_world.h"
#include "engine/vk_engine/rock_formations.h"
#include "engine/vk_engine/state/regions.h"
#include "engine/crater_shape.h"
#include "engine/globe.h"
#include "engine/gpu_particles.h"
#include "engine/highway.h"
#include "engine/log.h"
#include "engine/terrain.h"
#include "npc/hazard.h"
#include "npc/manoeuvre.h"
#include "npc/npc.h"
#include "npc/security.h"
#include "npc/vehicle_space.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <cstring>
#include <string>
#include <vector>

namespace vibe {

npc::VehicleSpace* vspace_ptr();        // (vehicle_space_world.cpp)
bool wanted_owns_unit(int id);           // (wanted_world.cpp: a police car on the hunt)

namespace {
struct CraterState {
    std::vector<CraterRec> all;         // in HOME coordinates
    std::vector<uint32_t> slot_ids;
    uint32_t next_id = 1;
    bool dirty = true;                  // the slots must be looked at again
    glm::vec3 eye_at{1e9f};
    uint32_t chart = ~0u;
    std::vector<uint32_t> in_space;     // the hazards' keys put in the vehicle space
};
CraterState& cs() { static CraterState s; return s; }

struct RoadFlare { glm::vec3 pos{0.0f}; float acc = 0.0f, acc2 = 0.0f; };
struct SecState {
    npc::SecurityCentre centre;
    float acc = 0.0f, t_log = 0.0f;
    std::vector<RoadFlare> flares; uint32_t flares_for = 0;
    bool cam_done = false;
    bool solid_given = false, roads_given = false, land_given = false;
    float plan_said = 0.0f, plan_draw = 0.0f; int plan_asked = 0, struck_n = 0, struck_plan = 0;
};
SecState& ss() { static SecState s; return s; }

// home coordinates <-> the chart's
glm::vec3 to_home(glm::vec3 p) {
    const globe::Chart& C = globe::current();
    if (C.home) return p;
    const glm::dvec2 h = globe::home_az(globe::to_planet(C, double(p.x), double(p.z)));
    return glm::vec3(float(h.x), p.y, float(h.y));
}
glm::vec3 from_home(glm::vec3 p) {
    const globe::Chart& C = globe::current();
    if (C.home) return p;
    const glm::dvec2 l = globe::to_chart(C, globe::to_planet(globe::Chart(), double(p.x), double(p.z)));
    return glm::vec3(float(l.x), p.y, float(l.y));
}
bool holes_off() { static const bool off = std::getenv("VIBE_NO_HOLES") != nullptr; return off; }
}  // namespace

// ------------------------------------------------------------------------------------------------
// THE CRATER LIST
// ------------------------------------------------------------------------------------------------
void VulkanEngine::crater_note(glm::vec3 pos, float rc, float depth, bool stored) {
    CraterState& S = cs();
    CraterRec c; c.pos = to_home(pos); c.rc = rc; c.depth = depth; c.stored = stored; c.id = S.next_id++;
    // (a bomb into a hole: the new hole's place is the ground that was round the first - not the old one's floor,
    //  where the bomb went off: a commuter's path, 3 m higher, did not see a hole "on another level" and drove in)
    for (const CraterRec& o : S.all)
        if (glm::distance(glm::vec2(o.pos.x, o.pos.z), glm::vec2(c.pos.x, c.pos.z)) < o.rc && o.pos.y > c.pos.y) { c.depth += o.pos.y - c.pos.y; c.pos.y = o.pos.y; }
    // (a new one on top of an old one: the old one's record goes - one hole)
    S.all.erase(std::remove_if(S.all.begin(), S.all.end(), [&](const CraterRec& o) { return glm::distance(glm::vec2(o.pos.x, o.pos.z), glm::vec2(c.pos.x, c.pos.z)) < 0.35f * std::min(o.rc, rc); }), S.all.end());
    S.all.push_back(c);
    if (int(S.all.size()) > kCraterKeep) S.all.erase(S.all.begin());
    S.dirty = true;
    craters_frame();
    // An incident: a hole in a road is one that stays; a blast in the open one that is looked at.
    const float road_d = world_highway_distance(c.pos.x, c.pos.z);
    const bool on_road = road_d < highway::kPaved + 0.6f * rc;
    security_report(int(on_road ? npc::IncidentKind::RoadCrater : npc::IncidentKind::Explosion), pos, on_road ? 0.9f : glm::clamp(0.25f + 0.1f * rc, 0.3f, 0.7f), rc * 1.15f);
}

// Every frame (tick_fx): the list read once, the scene UBO's slots (the nearest to the eye), the hazards.
void VulkanEngine::craters_frame() {
    CraterState& S = cs();
    // VIBE_TEST_FILL=<frame>: at that frame every crater is filled in - its record goes (so the hazard in the vehicle
    // space and the obstacle the traffic is given go with it) and every lane closed near it is open again at once
    // (VehicleSpace::road_repaired: the call a repair team makes when its work is done). The test of a road that
    // opens again. The hole that is DRAWN goes only where it was the scene's own list that drew it: one stamped into
    // the session's height tile (away from home) stays in the ground - the repair item's work.
    if (static const char* tf = std::getenv("VIBE_TEST_FILL"); tf && int(frame_number_) == std::atoi(tf) && !S.all.empty()) {
        npc::VehicleSpace* V = vspace_ptr();
        for (const CraterRec& c : S.all) {
            const glm::vec3 p = from_home(c.pos);
            const int n = V ? V->road_repaired(glm::vec2(p.x, p.z), c.rc * 1.15f + 14.0f) : 0;
            log::infof("[crater] test: the crater at (%.0f, %.0f) is filled in, frame %d; %d closed lane(s) there open again%s", double(p.x), double(p.z), int(frame_number_), n, c.stored ? " (it stays in the stored ground as drawn)" : "");
        }
        S.all.clear(); S.dirty = true;
    }
    const glm::vec3 eye = player_.eye_position();
    const uint32_t chart = globe::chart_serial();
    if (!S.dirty && chart == S.chart && glm::distance(glm::vec2(eye.x, eye.z), glm::vec2(S.eye_at.x, S.eye_at.z)) < 25.0f) return;
    S.dirty = false; S.chart = chart; S.eye_at = eye;
    // (the slots are kept in chart coordinates; empty ones far away, where they touch no pixel)
    std::vector<CraterRec> local = S.all;
    for (CraterRec& c : local) c.pos = from_home(c.pos);
    std::vector<glm::vec4> slots = craters_;
    crater_slots(local, eye, slots, S.slot_ids, kMaxCraters);
    for (size_t i = 0; i < slots.size(); ++i) if (S.slot_ids[i] == 0u) slots[i] = glm::vec4(3.0e6f, 0.0f, 3.0e6f, 0.5f);
    // (the shaders loop over the list's length: no longer than the last slot in use - none at all without craters)
    size_t used = 0;
    for (size_t i = 0; i < slots.size(); ++i) if (S.slot_ids[i] != 0u) used = i + 1;
    slots.resize(used);
    craters_ = slots;
    // ---- the hazards near the eye, in the one space of all vehicles
    npc::VehicleSpace* V = vspace_ptr();
    if (V) {
        for (uint32_t k : S.in_space) V->drop(k);
        S.in_space.clear();
        if (!holes_off())
            for (const CraterRec& c : local) {
                if (c.depth < npc::kHoleMinDepth || glm::distance(glm::vec2(c.pos.x, c.pos.z), glm::vec2(eye.x, eye.z)) > 2500.0f) continue;
                const float h = std::min(c.rc, npc::kVsMaxHalf - 0.1f);
                const uint32_t key = npc::vs_key(npc::VSys::Hazard, c.id);
                V->put(npc::vs_box(key, c.pos, 0.0f, h, h, 0.0f, npc::kVsParked));
                S.in_space.push_back(key);
            }
    }
}

// The holes near a road, for the traffic and the commuters (jeep.cpp npc_feed_obstacles).
void VulkanEngine::hazard_obstacles(std::vector<npc::Obstacle>& obs) const {
    if (holes_off()) return;
    const CraterState& S = cs();
    for (const CraterRec& c : S.all) {
        if (c.depth < npc::kHoleMinDepth) continue;
        const glm::vec3 p = from_home(c.pos);
        // (a hole beside the road is in nobody's way: only those that reach the asphalt, or nearly)
        if (world_highway_distance(c.pos.x, c.pos.z) > highway::kPaved + 1.15f * c.rc + 1.5f) continue;
        npc::Obstacle o;
        o.id = 80000u + (c.id % 10000u); o.pos = p; o.yaw = 0.0f;
        o.half_w = o.half_l = c.rc * 1.15f;          // (out to the foot of the raised rim: nobody drives over its crest)
        o.hole = true;
        obs.push_back(o);
    }
}

// What stands off the road within r of p (a tree's trunk, a rock, a wall, a guard rail): a car going round
// a hole over the verge keeps out of it (npc::World::set_solid). The boxes near where it last asked are kept.
bool VulkanEngine::offroad_solid(glm::vec3 p, float r) const {
    const auto hit = [&](const collision::AABB& a) {
        if (a.max.x - a.min.x > 800.0f || a.max.z - a.min.z > 800.0f) return false;
        if (a.max.y < p.y + 0.45f || a.min.y > p.y + 3.0f) return false;          // (a floor under the wheels, or something overhead)
        const float dx = std::max(std::max(a.min.x - p.x, p.x - a.max.x), 0.0f), dz = std::max(std::max(a.min.z - p.z, p.z - a.max.z), 0.0f);
        return dx * dx + dz * dz < r * r;
    };
    static std::vector<collision::AABB> near_boxes;
    static glm::vec3 near_at(1e9f);
    static size_t near_sig = 0;
    const size_t sig = world_.aabbs.size() + wv_cols_.size() * 31u + obj_cols_.size() * 19u + size_t(pkg_colliders_gen()) * 131u;
    if (sig != near_sig || glm::distance(glm::vec2(p.x, p.z), glm::vec2(near_at.x, near_at.z)) > 80.0f) {
        near_sig = sig; near_at = p;
        near_boxes.clear();
        const auto take = [&](const collision::AABB& a) {
            if (a.max.x > p.x - 260.0f && a.min.x < p.x + 260.0f && a.max.z > p.z - 260.0f && a.min.z < p.z + 260.0f) near_boxes.push_back(a);
        };
        for (const auto& a : world_.aabbs) take(a);
        for (const auto& a : pkg_colliders()) take(a);
        for (const auto& a : wv_cols_) take(a);
        for (const auto& a : obj_cols_) take(a);
    }
    for (const auto& a : near_boxes) if (hit(a)) return true;
    std::vector<PhysicsWorld::OrientedBox> rails;
    hw_rail_boxes(p, r + 3.0f, rails);
    for (const auto& b : rails) {
        const glm::vec2 d(p.x - b.center.x, p.z - b.center.z);
        const float cs_ = std::cos(b.yaw), sn = std::sin(b.yaw);
        const glm::vec2 l(d.x * cs_ + d.y * sn, -d.x * sn + d.y * cs_);
        const float ex = std::max(std::abs(l.x) - b.half_extents.x, 0.0f), ez = std::max(std::abs(l.y) - b.half_extents.z, 0.0f);
        const float fx = std::max(std::abs(l.y) - b.half_extents.x, 0.0f), fz = std::max(std::abs(l.x) - b.half_extents.z, 0.0f);
        if (std::min(ex * ex + ez * ez, fx * fx + fz * fz) < r * r) return true;
    }
    for (const rockf::Inst& in : rockf::instances())
        if (in.piece >= 0 && in.hi.y > p.y + 0.3f && p.x > in.lo.x - r && p.x < in.hi.x + r && p.z > in.lo.z - r && p.z < in.hi.z + r) return true;
    // (water: nobody drives round a hole through the sea)
    if (p.y < rt_.water_level + 0.3f) return true;
    return false;
}

// ------------------------------------------------------------------------------------------------
// THE SECURITY CENTRE
// ------------------------------------------------------------------------------------------------
// THE ONE WAY IN (see the file's header). kind: npc::IncidentKind as an int (callers need not include it
// for the common ones: 0 explosion, 1 road crater, 2 shots fired, 3 car wreck, 4 person hit).
void VulkanEngine::security_report(int kind, glm::vec3 pos, float severity, float radius) {
    static const bool off = std::getenv("VIBE_NO_SECURITY") != nullptr;
    if (off || !npc_ || npc_->replica()) return;
    if (kind < 0 || kind >= int(npc::IncidentKind::kCount) || !std::isfinite(pos.x + pos.y + pos.z)) return;
    SecState& G = ss();
    // SHOTS FIRED (2026-12-03): every shot comes here (combat.cpp, car_shot.cpp). It is an incident when somebody of
    // the NPC world is within 150 m to hear it and call it in - not out in the empty land - and a burst is one call.
    if (kind == int(npc::IncidentKind::ShotsFired)) {
        static double last_t = -1e9; static glm::vec3 last_at(1e9f);
        const double now = G.centre.clock();
        if (now - last_t < 2.0 && glm::distance(last_at, pos) < 60.0f) return;
        bool heard = false;
        for (size_t i = 0; i < npc_views_.size() && !heard; ++i) {
            const npc::View& v = npc_views_[i];
            heard = v.kind == npc::Kind::Person && !v.hidden && std::abs(v.pos.x - pos.x) < 150.0f && std::abs(v.pos.z - pos.z) < 150.0f;
        }
        if (!heard) return;
        last_t = now; last_at = pos;
    }
    G.centre.report(npc::IncidentKind(kind), pos, severity, radius);
    std::istringstream ls(G.centre.take_log());
    for (std::string line; std::getline(ls, line);) log::infof("%s", line.c_str());
}

void VulkanEngine::security_tick(float dt) {
    static const bool off = std::getenv("VIBE_NO_SECURITY") != nullptr;
    if (off || !npc_ || dt <= 0.0f) return;
    SecState& G = ss();
    // (2026-12-03) A CLIENT decides nothing here: the flares the host's centre set out are told (src/server:
    // class Flare) and burn here as they do there.
    const bool shown = npc_->replica();
    if (shown) {
        const std::vector<glm::vec3>& wf = srv_world().flares;
        bool same = wf.size() == G.flares.size();
        for (size_t i = 0; same && i < wf.size(); ++i) same = glm::distance(wf[i], G.flares[i].pos) < 0.1f;
        if (!same) { G.flares.clear(); for (const glm::vec3& p : wf) { RoadFlare f; f.pos = p; G.flares.push_back(f); } }
    }
    if (!G.solid_given) { G.solid_given = true; npc_->set_solid([this](glm::vec3 p, float r) { return offroad_solid(p, r); }); }
    // THE LAND FOR THE MANOEUVRE PLANNER (2026-12-03; npc/manoeuvre.h PlanLand): what stands off the roads in a square
    // of ground - the same things offroad_solid knows (walls, trunks, colliders of every kind, guard rails, the rock
    // formations), handed over ONCE per square as boxes instead of being asked cell by cell -, the ground a car
    // stands on (car_ground: craters and all) and the water's level. A plan made on it keeps out of all of them.
    if (!G.land_given && !shown) {
        G.land_given = true;
        npc::PlanLand L;
        L.ground = [this](float x, float z) { return car_ground(x, z); };
        L.water_y = rt_.water_level;
        L.boxes = [this](glm::vec3 c, float half, std::vector<npc::LandBox>& out) {
            const float x0 = c.x - half, x1 = c.x + half, z0 = c.z - half, z1 = c.z + half;
            const auto take = [&](const collision::AABB& a) {
                if (a.max.x < x0 || a.min.x > x1 || a.max.z < z0 || a.min.z > z1) return;
                if (a.max.x - a.min.x > 800.0f || a.max.z - a.min.z > 800.0f) return;
                const float mx = std::clamp(c.x, a.min.x, a.max.x), mz = std::clamp(c.z, a.min.z, a.max.z);
                const float gy = car_ground(mx, mz);
                if (a.max.y < gy + 0.45f || a.min.y > gy + 3.0f) return;          // (a floor under the wheels, or something overhead)
                npc::LandBox b; b.c = glm::vec2(0.5f * (a.min.x + a.max.x), 0.5f * (a.min.z + a.max.z)); b.yaw = 0.0f;
                b.hw = 0.5f * (a.max.x - a.min.x); b.hl = 0.5f * (a.max.z - a.min.z);      // (yaw 0: forward is -z, so the length is along z)
                out.push_back(b);
            };
            for (const auto& a : world_.aabbs) take(a);
            for (const auto& a : pkg_colliders()) take(a);
            for (const auto& a : wv_cols_) take(a);
            for (const auto& a : obj_cols_) take(a);
            std::vector<PhysicsWorld::OrientedBox> rails;
            hw_rail_boxes(c, half * 1.42f + 3.0f, rails);
            for (const auto& r : rails) {
                // (offroad_solid tries a rail both ways round its yaw; so does this: the longer side along, and across)
                npc::LandBox b; b.c = glm::vec2(r.center.x, r.center.z);
                const float lo = std::min(r.half_extents.x, r.half_extents.z), hi = std::max(r.half_extents.x, r.half_extents.z);
                b.yaw = r.yaw; b.hl = hi; b.hw = lo; out.push_back(b);
                b.yaw = r.yaw + 1.5707963f; out.push_back(b);
            }
            for (const rockf::Inst& in : rockf::instances()) {
                if (in.piece < 0 || in.hi.x < x0 || in.lo.x > x1 || in.hi.z < z0 || in.lo.z > z1) continue;
                if (in.hi.y < car_ground(0.5f * (in.lo.x + in.hi.x), 0.5f * (in.lo.z + in.hi.z)) + 0.3f) continue;
                npc::LandBox b; b.c = glm::vec2(0.5f * (in.lo.x + in.hi.x), 0.5f * (in.lo.z + in.hi.z)); b.yaw = 0.0f;
                b.hw = 0.5f * (in.hi.x - in.lo.x); b.hl = 0.5f * (in.hi.z - in.lo.z);
                out.push_back(b);
            }
        };
        npc_->set_land(L);
        npc_->planner().set_log(std::getenv("VIBE_LOG_PLAN") != nullptr);
    }
    // VIBE_LOG_PLAN=1: every plan asked, found, driven, given up ([plan] lines), and every 30 s what the planner cost.
    // VIBE_SHOW_PLAN=1: the plans vehicles drive now are drawn as rows of sparks (green forward, red backing).
    if (!shown) {
        static const bool log_plan = std::getenv("VIBE_LOG_PLAN") != nullptr, show_plan = std::getenv("VIBE_SHOW_PLAN") != nullptr;
        npc::Manoeuvre& M = npc_->planner();
        // (who struck somebody on foot, and was it driving a plan? - the count the people-first round asked for)
        {
            std::vector<npc::VehicleSpace::Strike> st;
            srv().space().take_strike_notes(st);
            for (const auto& k : st) {
                ++G.struck_n; if (M.driving(k.vehicle)) ++G.struck_plan;
                // (2026-12-04, why the people-first rule did not stop it: how he moved, where he was against the car's line, the heights)
                if (const npc::VBox* pb = srv().space().get(k.person)) if (const npc::VBox* vb = srv().space().get(k.vehicle)) {
                    const glm::vec2 f = vb->fwd(), r(-f.y, f.x), d = pb->c - vb->c;
                    log::infof("[strike] ... he moved at %.1f m/s (%.1f along the car's way, %.1f across it), was %.1f m ahead of its middle and %.1f m right of its line, %.1f m above it; the car did %.1f m/s", double(glm::length(pb->vel)), double(glm::dot(pb->vel, f)), double(glm::dot(pb->vel, r)), double(glm::dot(d, f)), double(glm::dot(d, r)), double(pb->y - vb->y), double(glm::length(vb->vel)));
                }
                log::infof("[strike] %d: somebody on foot struck by %s at (%.0f, %.0f), closing %.1f m/s - %s (%d of %d so far by a vehicle on a plan)", G.struck_n, npc::VehicleSpace::name(k.vehicle).c_str(), double(k.at.x), double(k.at.y), double(k.closing), M.driving(k.vehicle) ? "DRIVING A PLAN" : "not on a plan", G.struck_plan, G.struck_n);
            }
        }
        // (THE ROAD'S EVENTS, 2026-12-04: every lane closed and open again, as the one list of all systems has it)
        {
            std::vector<npc::VehicleSpace::RoadEvent> ev;
            srv().space().take_road_events(ev);
            for (const auto& e : ev) log::infof("[road] lane %s at (%.0f, %.0f) - the lane that runs (%.1f, %.1f); noted by %s", e.closed ? "CLOSED" : "OPEN AGAIN", double(e.p.x), double(e.p.y), double(e.d.x), double(e.d.y), e.by == 1 ? "the commuters" : e.by == 2 ? "the traffic" : "another system");
        }
        if (log_plan) {
            std::istringstream ls(M.take_log());
            for (std::string line; std::getline(ls, line);) log::infof("%s", line.c_str());
            G.plan_said += dt;
            if (G.plan_said >= 30.0f && M.stats().asked != G.plan_asked) { G.plan_said = 0.0f; G.plan_asked = M.stats().asked; log::infof("%s", M.report().c_str()); }
        }
        if (show_plan && gpup::on() && (G.plan_draw -= dt) <= 0.0f) {
            G.plan_draw = 0.2f;
            const glm::vec3 eye = player_.eye_position();
            for (const auto& [key, pl] : M.shown()) {
                if (!pl || pl->pts.empty() || glm::distance(pl->pts[0].mid, glm::vec2(eye.x, eye.z)) > 250.0f) continue;
                for (size_t i = 0; i < pl->pts.size(); i += 2) {
                    const npc::PlanPt& q = pl->pts[i];
                    gpup::Burst s; s.kind = gpup::Flame; s.count = 1; s.pos = glm::vec3(q.mid.x, car_ground(q.mid.x, q.mid.y) + 0.25f, q.mid.y);
                    s.vel = glm::vec3(0.0f, 0.15f, 0.0f); s.vel_jit = 0.02f; s.size = 0.16f; s.life = 0.3f;
                    s.color = q.rev ? glm::vec3(1.0f, 0.08f, 0.05f) : glm::vec3(0.1f, 1.0f, 0.2f); s.opacity = 4.0f; s.floor_y = s.pos.y - 0.3f;
                    gpup::emit(s);
                }
            }
        }
    }
    // THE POLICE OFF THE COURSE (2026-12-03): every road the game has, as one network, for the police cars - the same
    // lines the ambulances and the lorries plan on (medic_world.cpp): the course closed, the ramps one-way in their
    // driving order, each road's own lane offset and asphalt width.
    if (!G.roads_given && !shown && highway::ready()) {
        G.roads_given = true;
        npc_->set_traffic_centre(&srv_world().centre);      // (the commuters tell it where a road is closed: commute.cpp note_block)
        npc_->set_crossings(&srv_world().crossings);        // (who walks asks before he steps on to a zebra: npc/crossing.h)
        std::vector<npc::RoadGraph::LineIn> lines;
        for (int li = 0; li < highway::line_count(); ++li) {
            npc::RoadGraph::LineIn L;
            L.pts = highway::line_points(li);
            L.closed = li == 0;
            const float w = highway::line_width(li);
            L.lane = highway::line_is_ramp(li) || w < 0.45f ? 0.0f : (w < 0.9f ? 1.4f : 1.9f);
            L.half_w = 5.5f * w;
            for (int r = 0; r < 4; ++r) if (highway::ramp_line(r) == li) { L.oneway = true; if (r >= 2) std::reverse(L.pts.begin(), L.pts.end()); }
            lines.push_back(std::move(L));
        }
        npc_->set_road_lines(lines);
        log::infof("[security] the police drive every road: %d lines given to the NPC world", int(lines.size()));
    }
    // VIBE_TEST_INCIDENT=<frame>,<kind>,<x>,<z>[,<severity>]
    if (static const char* ti = std::getenv("VIBE_TEST_INCIDENT"); ti) {
        static bool done = false;
        int at = 0, kind = 0; float x = 0.0f, z = 0.0f, sev = 0.6f;
        if (!done && std::sscanf(ti, "%d,%d,%f,%f,%f", &at, &kind, &x, &z, &sev) >= 4 && int(frame_number_) >= at) {
            done = true;
            security_report(kind, glm::vec3(x, car_ground(x, z), z), sev, 0.0f);
        }
    }
    // VIBE_TEST_INCIDENT_NEAR_POLICE=<frame>,<kind>[,<metres ahead>,<metres aside>[,<severity>]]: at that frame an incident
    // that far ahead of the first police unit (the way it drives) and to its side - default 90 m and 15 m: a unit
    // on the spot in seconds, its officer's walk to the place to watch (tests of npc/officer_scene.h)
    if (static const char* tn = std::getenv("VIBE_TEST_INCIDENT_NEAR_POLICE"); tn && !shown) {      // VIBE_TEST_INCIDENT_NEAR_POLICE=<frame>,<kind>[,<ahead m>,<aside m>[,<severity>]]: an incident just ahead of the first police unit
        static bool done = false; static glm::vec3 was(0.0f);
        int at = 0, kind = 4; float ahead = 90.0f, aside = 15.0f, sev = 0.6f;
        std::sscanf(tn, "%d,%d,%f,%f,%f", &at, &kind, &ahead, &aside, &sev);
        std::vector<npc::World::PoliceUnit> pu;
        npc_->police_units(pu);
        if (!pu.empty() && int(frame_number_) == at - 60) was = pu[0].pos;
        if (!done && !pu.empty() && int(frame_number_) >= at) {
            done = true;
            glm::vec2 d(pu[0].pos.x - was.x, pu[0].pos.z - was.z);
            d = glm::dot(d, d) > 1e-4f ? glm::normalize(d) : glm::vec2(1.0f, 0.0f);
            const glm::vec2 p = glm::vec2(pu[0].pos.x, pu[0].pos.z) + d * ahead + glm::vec2(-d.y, d.x) * aside;
            log::infof("[security] test: an incident %.0f m ahead of unit %d at (%.0f, %.0f), %.0f m to its side", double(ahead), pu[0].id, double(pu[0].pos.x), double(pu[0].pos.z), double(aside));
            security_report(kind, glm::vec3(p.x, car_ground(p.x, p.y), p.y), sev, 0.0f);
        }
    }
    if (!shown) G.acc += dt;
    if (!shown && G.acc >= 0.2f) {
        const float step = G.acc; G.acc = 0.0f;
        std::vector<npc::World::PoliceUnit> pu;
        npc_->police_units(pu);
        std::vector<npc::SecUnit> units;
        // (a unit on the hunt - wanted_world.cpp - is not the centre's: it cannot be sent, and no order of the centre's reaches it)
        for (const auto& u : pu) { npc::SecUnit s; s.id = u.id; s.pos = u.pos; s.state = u.state; s.able = u.able; if (wanted_owns_unit(u.id)) { s.able = false; s.state = 0; } units.push_back(s); }
        std::vector<npc::SecOrder> orders;
        G.centre.tick(step, units, orders);
        for (const npc::SecOrder& o : orders) {
            if (wanted_owns_unit(o.unit)) { if (o.what == npc::SecOrder::Send) G.centre.cannot(o.incident); continue; }
            if (o.what == npc::SecOrder::Release) { npc_->police_release(o.unit); continue; }
            if (!npc_->police_send(o.unit, o.pos, o.hold_s, o.stand_off, o.radius)) G.centre.cannot(o.incident);
        }
        std::istringstream ls(G.centre.take_log());
        for (std::string line; std::getline(ls, line);) log::infof("%s", line.c_str());
        G.t_log += step;
        if (static const bool lg = std::getenv("VIBE_LOG_SECURITY") != nullptr; lg && G.t_log >= 5.0f) {
            G.t_log = 0.0f;
            std::string us;
            for (const auto& u : pu) { char b[96]; std::snprintf(b, sizeof(b), " unit %d %s at (%.0f, %.0f)%s", u.id, u.state == 0 ? "patrols" : u.state == 1 ? "on its way" : u.state == 2 ? "at the scene" : "leaving", double(u.pos.x), double(u.pos.z), u.able ? "" : " (cannot go)"); us += b; }
            log::infof("[security] %s;%s", G.centre.report_line().c_str(), us.c_str());
        }
        // ---- flares before a scene that is held: a line of them across the unit's side of the hole
        const npc::Incident* held = nullptr;
        for (const npc::Incident& i : G.centre.incidents()) if (i.state == npc::Incident::OnScene && (!held || i.severity > held->severity)) held = &i;
        if (!held) { G.flares.clear(); G.flares_for = 0; }
        else if (G.flares_for != held->id) {
            G.flares_for = held->id; G.flares.clear();
            glm::vec3 up(0.0f);
            for (const auto& u : pu) if (u.id == held->unit) up = u.pos;
            glm::vec2 to(held->pos.x - up.x, held->pos.z - up.z);
            const float l = glm::length(to);
            if (l > 1.0f) {
                to /= l;
                const glm::vec2 side(-to.y, to.x);
                // (a row across the lane the car came up, two thirds of the way to the hole, and one by the car)
                const float along = std::max(l - held->radius - 7.0f, 6.0f);
                for (float s : { -2.6f, -0.4f, 1.8f }) {
                    RoadFlare f; const glm::vec2 q = glm::vec2(up.x, up.z) + to * (along + 1.2f * std::abs(s)) + side * (s + 2.5f);
                    f.pos = glm::vec3(q.x, car_ground(q.x, q.y) + 0.05f, q.y);
                    G.flares.push_back(f);
                }
                RoadFlare f; const glm::vec2 q = glm::vec2(up.x, up.z) - to * 9.0f + side * 1.5f;
                f.pos = glm::vec3(q.x, car_ground(q.x, q.y) + 0.05f, q.y);
                G.flares.push_back(f);
                log::infof("[security] incident %u: %zu flares set out on the road", held->id, G.flares.size());
            }
        }
        // VIBE_SECURITY_CAM=1: the eye by the first unit at a scene. =<s1>[,<s2>,...] (seconds, more than 1): as soon as
        // the unit is there (so the place streams in) the eye goes behind its car, over it, looking along the way to the
        // place - its officer on it - and a picture is taken at each of those seconds after it got there (next to the
        // --screenshot's path: _1, _2, ...; the release and the walk back included)
        if (static const char* camv = std::getenv("VIBE_SECURITY_CAM"); camv && std::atof(camv) > 1.0) {      // VIBE_SECURITY_CAM=1: the eye by the first unit at a scene; =<s1>[,<s2>..]: pictures of its officer that long after
            static std::vector<float> at_s; static int placed_frame = -1, next = 0;
            if (at_s.empty()) { for (const char* p = camv; p && *p; ) { at_s.push_back(float(std::atof(p))); p = std::strchr(p, ','); if (p) ++p; } }
            if (held && !G.cam_done)
                for (const auto& u : pu) {
                    if (u.id != held->unit || held->t_state < 0.5f) continue;
                    G.cam_done = true; placed_frame = int(frame_number_) - int(held->t_state * 60.0f);
                    const glm::vec2 c(u.pos.x, u.pos.z), q(held->pos.x, held->pos.z);
                    glm::vec2 to = q - c; const float l = std::max(glm::length(to), 1.0f); to /= l;
                    const glm::vec2 e = c - to * 9.0f + glm::vec2(-to.y, to.x) * 2.5f;
                    const glm::vec3 eye(e.x, car_ground(e.x, e.y) + 3.0f, e.y), aim(c.x + to.x * 0.6f * l, car_ground(c.x + to.x * 0.6f * l, c.y + to.y * 0.6f * l) + 0.8f, c.y + to.y * 0.6f * l);
                    player_.position = eye - (player_.eye_position() - player_.position);
                    const glm::vec3 look = aim - eye;
                    player_.yaw = std::atan2(look.x, -look.z); player_.pitch = std::atan2(look.y, glm::length(glm::vec2(look.x, look.z)));
                    player_.velocity = glm::vec3(0.0f);
                    prev_player_position_ = player_.position; globe_moved_player_ = true;
                    log::infof("[security] test: the eye behind unit %d at incident %u, %.0f s on the scene (the car %.0f m from it)", u.id, held->id, double(held->t_state), double(l));
                }
            if (placed_frame >= 0 && next < int(at_s.size()) && int(frame_number_) >= placed_frame + int(at_s[size_t(next)] * 60.0f) && pending_screenshot_path_.empty() && !opts_.screenshot_path.empty()) {
                const std::string& p = opts_.screenshot_path; const size_t dot = p.rfind('.');
                pending_screenshot_path_ = p.substr(0, dot) + "_" + std::to_string(next + 1) + (dot == std::string::npos ? std::string(".png") : p.substr(dot));
                log::infof("[security] test: picture %d, %.0f s after the unit got there: %s", next + 1, double(at_s[size_t(next)]), pending_screenshot_path_.c_str());
                ++next;
            }
        }
        if (static const bool cam = std::getenv("VIBE_SECURITY_CAM") && std::atof(std::getenv("VIBE_SECURITY_CAM")) <= 1.0; cam && held && !G.cam_done) {
            for (const auto& u : pu) {
                if (u.id != held->unit || held->t_state < 12.0f) continue;
                G.cam_done = true;
                glm::vec2 to(held->pos.x - u.pos.x, held->pos.z - u.pos.z);
                const float l = std::max(glm::length(to), 1.0f); to /= l;
                const glm::vec2 side(-to.y, to.x);
                const glm::vec2 e = glm::vec2(u.pos.x, u.pos.z) - to * 11.0f + side * 5.5f;
                player_.position = glm::vec3(e.x, car_ground(e.x, e.y) + 0.2f, e.y);
                const glm::vec2 look = glm::normalize(glm::vec2(u.pos.x, u.pos.z) + to * (0.45f * l) - e);
                player_.yaw = std::atan2(look.x, -look.y); player_.pitch = -0.10f;
                player_.velocity = glm::vec3(0.0f);
                prev_player_position_ = player_.position; globe_moved_player_ = true;
                if (!opts_.screenshot_path.empty()) opts_.screenshot_after_frames = int(frame_number_) + 300;
                log::infof("[security] test: the eye is put by unit %d at the scene of incident %u", u.id, held->id);
            }
        }
    }
    if (!shown) { std::vector<glm::vec3>& wf = srv_world().flares; wf.clear(); for (const RoadFlare& f : G.flares) wf.push_back(f.pos); }      // (for the clients)
    // ---- the flares burn: a red flame, sparks, a little smoke (GPU particles; a few a frame)
    if (!G.flares.empty() && gpup::on()) {
        const glm::vec3 eye = player_.eye_position();
        for (RoadFlare& f : G.flares) {
            if (glm::distance(f.pos, eye) > 400.0f) continue;
            if (const uint32_t n = gpup::take_rate(f.acc, 40.0f, dt)) {
                gpup::Burst b; b.kind = gpup::Flame; b.count = n; b.pos = f.pos + glm::vec3(0.0f, 0.06f, 0.0f); b.pos_jit = glm::vec3(0.03f);
                b.vel = glm::vec3(0.0f, 0.9f, 0.0f); b.vel_jit = 0.35f; b.size = 0.07f; b.size_jit = 0.4f; b.life = 0.32f; b.life_jit = 0.4f;
                b.color = glm::vec3(1.0f, 0.10f, 0.06f); b.opacity = 3.0f; b.floor_y = f.pos.y - 0.1f;
                gpup::emit(b);
            }
            if (const uint32_t n = gpup::take_rate(f.acc2, 9.0f, dt)) {
                gpup::Burst s; s.kind = gpup::Spark; s.count = n; s.pos = f.pos + glm::vec3(0.0f, 0.08f, 0.0f);
                s.vel = glm::vec3(0.0f, 2.2f, 0.0f); s.vel_jit = 1.3f; s.size = 0.012f; s.life = 0.7f; s.life_jit = 0.5f;
                s.color = glm::vec3(1.0f, 0.25f, 0.12f); s.opacity = 2.0f; s.floor_y = f.pos.y - 0.05f;
                gpup::emit(s);
                gpup::Burst m; m.kind = gpup::Smoke; m.count = 1; m.pos = f.pos + glm::vec3(0.0f, 0.3f, 0.0f); m.vel = glm::vec3(0.0f, 0.8f, 0.0f); m.vel_jit = 0.2f;
                m.size = 0.12f; m.life = 2.5f; m.color = glm::vec3(0.75f, 0.55f, 0.55f); m.opacity = 0.12f; m.floor_y = f.pos.y - 0.1f;
                if ((frame_number_ & 3u) == 0u) gpup::emit(m);
            }
        }
    }
}


// (net_audit.cpp, VIBE_LOG_NET) the incidents and the flares on the road
std::string security_audit() {
    const SecState& G = ss();
    std::string o = G.centre.report_line() + "; flares " + std::to_string(G.flares.size());
    return o;
}

}  // namespace vibe

// ------------------------------------------------------------------------------------------------
// A HOLE MADE GOOD (2026-12-04; the road works: npc/works.h, works_world.cpp)
// ------------------------------------------------------------------------------------------------
namespace vibe {

static std::vector<std::pair<uint32_t, glm::vec2>>& works_dug() { static std::vector<std::pair<uint32_t, glm::vec2>> d; return d; }
// (the session's craters, in home coordinates: the road works look for the ones in a road)
const std::vector<CraterRec>& crater_list_home() { return cs().all; }

// The hole at `pos` (its record `hole`, or the one whose middle lies within its bowl) filled from `from` to `to` of
// its depth (0 as it was dug .. 1 level): the STORED GROUND is raised by that share - the region tile's crater shape
// is linear in its depth, so the same shape with a negative depth takes it away again (regions.cpp, a worker; the
// tile is the session's, in memory) - and the record's depth with it: once less than npc::kHoleMinDepth is left it
// is no hazard any more. False: no such hole here (not dug on this machine yet), or one in home's own height grid
// (those are not refilled: the works are not sent to them).
bool VulkanEngine::works_fill_crater(uint32_t hole, glm::vec3 pos, float radius, float from, float to) {
    CraterState& S = cs();
    auto& dug = works_dug();                                   // (each hole's depth as it was dug, and what the stored ground still has of it)
    const glm::vec3 ph = to_home(pos);
    CraterRec* c = nullptr;
    for (CraterRec& r : S.all) if (hole != 0 && r.id == hole) c = &r;
    if (!c) for (CraterRec& r : S.all) if (glm::distance(glm::vec2(r.pos.x, r.pos.z), glm::vec2(ph.x, ph.z)) < std::max(0.6f * r.rc, 2.0f) && (!c || r.rc > c->rc)) c = &r;
    (void)radius;
    if (!c || !c->stored || !(to > from)) return false;
    float d0 = c->depth;
    bool known = false;
    for (auto& kv : dug) if (kv.first == c->id) { d0 = kv.second.x; known = true; }
    if (!known) { dug.push_back({ c->id, glm::vec2(d0, d0) }); if (dug.size() > 64) dug.erase(dug.begin()); }
    for (auto& kv : dug) if (kv.first == c->id) kv.second.y = std::max(0.0f, d0 * (1.0f - to));
    const glm::vec3 pc = from_home(c->pos);
    region_crater_request(globe::to_planet(globe::current(), double(pc.x), double(pc.z)), double(c->rc), -double((to - from) * d0));
    // (the RECORD stays a hole to the traffic - deeper than npc::kHoleMinDepth - until the roller is done and crater_filled
    //  takes it away: nobody drives over fresh fill or through the crew; the team's own vehicles know it is level)
    c->depth = std::max(npc::kHoleMinDepth + 0.05f, d0 * (1.0f - to));
    S.dirty = true;
    log::infof("[works] the hole at (%.0f, %.0f) filled from %.0f to %.0f %% (%.2f of %.2f m left)", double(pc.x), double(pc.z), double(from * 100.0f), double(to * 100.0f), double(c->depth), double(d0));
    return true;
}

// The hole is gone: its record goes (no mud, the road's asphalt and lines drawn again, no hazard), whatever depth the
// stored ground still had is taken away, no machine digs it any more.
void VulkanEngine::crater_filled(glm::vec3 pos, float radius) {
    CraterState& S = cs();
    const glm::vec3 ph = to_home(pos);
    for (size_t i = S.all.size(); i-- > 0;) {
        const CraterRec& c = S.all[i];
        if (glm::distance(glm::vec2(c.pos.x, c.pos.z), glm::vec2(ph.x, ph.z)) > std::max(0.6f * radius, 2.0f)) continue;
        // (whatever the stored ground still had: a hole nobody filled in steps is taken away whole)
        float left = c.depth;
        for (const auto& kv : works_dug()) if (kv.first == c.id) left = kv.second.y;
        if (c.stored && left > 0.02f) {
            const glm::vec3 pc = from_home(c.pos);
            region_crater_request(globe::to_planet(globe::current(), double(pc.x), double(pc.z)), double(c.rc), -double(left));
        }
        S.all.erase(S.all.begin() + long(i));
        S.dirty = true;
    }
    srv_crater_filled(ph);
}

}  // namespace vibe
