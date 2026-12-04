// THE AMBULANCES IN THE GAME (2026-12-01). The service itself - the fleet, the dispatcher, the drives,
// the paramedics - is npc/medic.h (no renderer, no physics, no network). Here it is joined to the game:
//   * the hospital's ways come from assets/hospital/hospital.col while the hospital is placed
//     (rocket.cpp, beside the tower: medic_hospital_line);
//   * the roads are every highway line (npc/road_graph.h plans on them);
//   * every body that falls (ragdoll.cpp corpse_spawn: a player, a person of the NPC world, a soldier)
//     is a case (medic_corpse_fell); its body is kept while the case is open (medic_keeps_corpse) and
//     taken away when the paramedics have loaded it (Medic::take_done);
//   * the ambulances are shown as NPC cars of the kind kAmbulance (npc/car_kinds.h; jeep.cpp lends them
//     a model, its light bar flashes blue while they drive out and stand at a case, the siren sounds
//     while they drive out), the paramedics as NPC people (in high-vis uniform: npc::Dress::Medic), the stretchers as
//     three parts each drawn here;
//   * multiplayer: the host's service is the service (kMsgMedic, four times a second); the others show
//     what it sends and remove the bodies it says were taken (the nearest body to where it lay).
// Hooks: VIBE_NO_MEDIC=1 (no service), VIBE_LOG_MEDIC=1 (cases, what every ambulance that is out is
// doing, every 2 s), VIBE_TEST_MEDIC=<frame>[,<kind 0 dead / 1 wounded>[,<metres ahead>]] (a case at the
// ground that far before the eye, without a body), VIBE_MEDIC_CAM=1 (when the paramedics reach a body
// the eye is put 9 m from it, looking at it - with VIBE_TEST_HOLD it stays; =hold: and the service stands still there; =walk: the same while they carry the stretcher to the body). The speed: VIBE_NPC_FAST.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/npc_dying.h"
#include "engine/vk_engine/server_world.h"
#include "engine/vk_engine/rock_formations.h"      // (rockf::instances: what stands beside a road)
#include "engine/vk_engine/state/medic.h"
#include "engine/highway.h"
#include "engine/terrain.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/net/net.h"
#include "npc/car_kinds.h"
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>

namespace vibe {

namespace {
const glm::vec3 kAway(0.0f, -20000.0f, 0.0f);
// The stretcher's three parts in its own frame (its middle on the floor of the frame, length along z):
// boxes as (middle, half size).
struct SBox { glm::vec3 c, h; };
const SBox kFrame[] = {
    { { 0.0f, 0.00f, 0.0f }, { 0.30f, 0.03f, 1.00f } },          // the frame
    { { -0.28f, 0.08f, 0.0f }, { 0.02f, 0.06f, 0.95f } },        // the side rails
    { { 0.28f, 0.08f, 0.0f }, { 0.02f, 0.06f, 0.95f } },
    { { 0.0f, 0.02f, -1.08f }, { 0.25f, 0.015f, 0.10f } },       // the handles
    { { 0.0f, 0.02f, 1.08f }, { 0.25f, 0.015f, 0.10f } },
    { { -0.24f, -0.20f, -0.78f }, { 0.02f, 0.18f, 0.02f } },     // the legs, and their wheels
    { { 0.24f, -0.20f, -0.78f }, { 0.02f, 0.18f, 0.02f } },
    { { -0.24f, -0.20f, 0.78f }, { 0.02f, 0.18f, 0.02f } },
    { { 0.24f, -0.20f, 0.78f }, { 0.02f, 0.18f, 0.02f } },
    { { -0.24f, -0.40f, -0.78f }, { 0.03f, 0.04f, 0.05f } },
    { { 0.24f, -0.40f, -0.78f }, { 0.03f, 0.04f, 0.05f } },
    { { -0.24f, -0.40f, 0.78f }, { 0.03f, 0.04f, 0.05f } },
    { { 0.24f, -0.40f, 0.78f }, { 0.03f, 0.04f, 0.05f } },
};
const SBox kMattress[] = { { { 0.0f, 0.07f, 0.0f }, { 0.27f, 0.045f, 0.96f } }, { { 0.0f, 0.13f, -0.80f }, { 0.22f, 0.03f, 0.13f } } };
const SBox kBody[] = { { { 0.0f, 0.22f, 0.10f }, { 0.22f, 0.10f, 0.78f } }, { { 0.0f, 0.24f, -0.78f }, { 0.13f, 0.10f, 0.13f } } };     // (a body under a sheet: torso and legs, the head)

void add_box(game::LevelMesh& lm, glm::vec3 c, glm::vec3 h) {
    for (int k = 0; k < 3; ++k)
        for (int s = -1; s <= 1; s += 2) {
            glm::vec3 n(0.0f), u(0.0f), v(0.0f);
            n[k] = float(s); u[(k + 1) % 3] = 1.0f; v[(k + 2) % 3] = 1.0f;
            const float hu = h[(k + 1) % 3], hv = h[(k + 2) % 3];
            const glm::vec3 o = c + n * h[k];
            glm::vec3 a = o - u * hu - v * hv, b = o + u * hu - v * hv, cc = o + u * hu + v * hv, d = o - u * hu + v * hv;
            if (glm::dot(glm::cross(b - a, d - a), n) < 0.0f) std::swap(b, d);
            const uint32_t i0 = uint32_t(lm.verts.size());
            lm.verts.push_back({ a, n, 0.0f, 0.0f }); lm.verts.push_back({ b, n, 1.0f, 0.0f });
            lm.verts.push_back({ cc, n, 1.0f, 1.0f }); lm.verts.push_back({ d, n, 0.0f, 1.0f });
            lm.idx.insert(lm.idx.end(), { i0, i0 + 1, i0 + 2, i0, i0 + 2, i0 + 3 });
            lm.bmin = glm::min(lm.bmin, glm::min(a, cc)); lm.bmax = glm::max(lm.bmax, glm::max(a, cc));
        }
}
}  // namespace

// A line of hospital.col that is one of the medics' ways (rocket.cpp, while the hospital is placed):
// `bay x y z yaw`, `out x y z`, `in x y z`, `stop x y z yaw`, `apron x y z`, `door x y z` - from its origin.
bool VulkanEngine::medic_hospital_line(const char* line, glm::vec3 base) {
    if (!medic_) return false;
    char kind[16] = {};
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;
    const int n = std::sscanf(line, "%15s %f %f %f %f", kind, &x, &y, &z, &w);
    if (n < 4) return false;
    const glm::vec3 p = base + glm::vec3(x, y, z);
    npc::MedicSite& S = medic_->site;
    const std::string k = kind;
    if (k == "bay" && n == 5) S.bays.push_back(glm::vec4(p, w));
    else if (k == "out") S.out.push_back(p);
    else if (k == "in") S.in.push_back(p);
    else if (k == "apron") S.apron.push_back(p);
    else if (k == "stop" && n == 5) S.stop = glm::vec4(p, w);
    else if (k == "door") S.door = p;
    else return false;
    medic_->placed = true; medic_->base = base;
    S.plot = glm::vec4(kHospitalRect[0], kHospitalRect[1], kHospitalRect[2], kHospitalRect[3]);
    return true;
}

// A body fell (ragdoll.cpp corpse_spawn, the slot already filled): a case for the ambulances. The
// slot's earlier body (it was the oldest, taken for the new one) is no longer there to fetch.
void VulkanEngine::medic_corpse_fell(Corpse& c, glm::vec3 hit_pos, const MpAvatar* from) {
    if (!medic_ || !medic_->sim) return;
    npc::Medic& M = *medic_->sim;
    if (c.medic_case) { M.cancel(c.medic_case); c.medic_case = 0; }
    if (M.replica() || !globe::current().home) return;
    // WOUNDED, NOT DEAD: a person of the NPC world (its body: id 5000 + ...) hit in an arm or a leg - the
    // ragdoll's part nearest the hit is a limb (ragdoll.cpp kParts 3 .. 10) - falls and lies hurt: the
    // ambulance comes with the siren, the paramedics treat him and take him in alive. A hit to the body or
    // the head kills. (A player's or a soldier's body is always a death: they come back by respawning.)
    // VIBE_MEDIC_WOUND_ALL=1: every NPC who falls is only wounded (tests).
    int part = -1; float pd = 1e9f;
    for (int k = 0; k < kCorpseParts; ++k) { const float d = glm::distance(c.p0[k], hit_pos); if (d < pd) { pd = d; part = k; } }
    static const bool all = std::getenv("VIBE_MEDIC_WOUND_ALL") != nullptr;
    const bool npc_body = from && (from->id >= 5000u || (!npc_bodies_.empty() && from >= &npc_bodies_.front() && from <= &npc_bodies_.back()));      // (dying with a clip: npc_dying_, id 5000 + ...; without: one of npc_bodies_)
    // (struck by a car - car_hits.cpp: hurt or dead by the speed of the blow, decided there: Corpse::fate)
    const bool wounded = npc_body && (all || (c.fate >= 0 ? c.fate == 1 : (part >= 3 && pd < 0.6f)));
    c.medic_case = M.report(c.origin, wounded ? npc::Medic::CaseKind::Wounded : npc::Medic::CaseKind::Dead);
    ++medic_->reported;
    if (std::getenv("VIBE_LOG_MEDIC"))
        log::infof("[medic] %s at (%.1f, %.1f, %.1f) (hit nearest ragdoll part %d): case %u; %d ambulances ready, %d cases waiting", wounded ? "somebody wounded" : "a body", c.origin.x, c.origin.y, c.origin.z, part, c.medic_case, M.ready(), M.waiting());
}

// Whether a body that has lain its time is kept: while its case is open (the ambulance is on its way)
// - for at most a quarter of an hour; on a machine that only follows the host, while the host's
// service may still come for it (ten minutes).
bool VulkanEngine::medic_keeps_corpse(const Corpse& c) const {
    if (!medic_ || !medic_->sim) return false;
    if (medic_->sim->replica()) return c.age < 600.0f;
    return c.medic_case && c.age < 900.0f && medic_->sim->open_case(c.medic_case);
}

void VulkanEngine::medic_obstacles(std::vector<npc::Obstacle>& obs) const {
    if (!medic_) return;
    for (size_t k = 0; k < medic_->units.size(); ++k) {
        const npc::Medic::Unit& u = medic_->units[k];
        if (highway::distance(u.pos.x, u.pos.z) > 20.0f) continue;
        npc::Obstacle o;
        o.id = 60000u + uint32_t(k); o.pos = u.pos; o.yaw = u.yaw;
        o.vel = glm::vec3(std::sin(u.yaw), 0.0f, -std::cos(u.yaw)) * u.speed;
        o.half_w = 1.02f; o.half_l = 2.70f;
        obs.push_back(o);
    }
}

void VulkanEngine::medic_tick(float dt, float fast) {
    if (!medic_) return;
    MedicState& S = *medic_;
    // ---- made once the roads and the hospital are there
    if (!S.sim && !S.tried) {
        static const bool off = std::getenv("VIBE_NO_MEDIC") != nullptr;
        if (off || !highway::ready()) { if (off) S.tried = true; return; }
        S.tried = true;
        if (!S.placed) { log::warnf("[medic] no hospital (assets/hospital/hospital.col: blender -b --python tools/hospital/make_hospital.py) - no ambulances"); return; }
        auto sim = std::make_unique<npc::Medic>();
        if (!sim->set_site(S.site)) { log::warnf("[medic] the hospital's ways are incomplete (%zu bays, %zu out, %zu in) - no ambulances", S.site.bays.size(), S.site.out.size(), S.site.in.size()); return; }
        std::vector<npc::RoadGraph::LineIn> lines;
        for (int li = 0; li < highway::line_count(); ++li) {
            npc::RoadGraph::LineIn L;
            L.pts = highway::line_points(li);
            L.closed = li == 0;                                   // (the course)
            const float w = highway::line_width(li);
            // (a ramp and the one-lane castle lane are driven on their middle; the side roads' two
            //  narrow lanes 1.4 m out; the highways' 1.9 m.)
            L.lane = highway::line_is_ramp(li) || w < 0.45f ? 0.0f : (w < 0.9f ? 1.4f : 1.9f);
            L.half_w = 5.5f * w;                                 // (the asphalt: 5.5 in a road's own measure - highway.h)
            // (2026-12-01: a ramp is ONE-WAY, in its driving order - R4 and R3 are stored against it: highway.h ramp_line.
            //  The ambulances drove them both ways.)
            for (int r = 0; r < 4; ++r) if (highway::ramp_line(r) == li) { L.oneway = true; if (r >= 2) std::reverse(L.pts.begin(), L.pts.end()); }
            lines.push_back(std::move(L));
        }
        const auto t0 = std::chrono::steady_clock::now();
        sim->set_roads(lines);
        sim->set_ground([this](float x, float z) { return people_ground(x, z); });
        // What stands off the road (npc/medic.h set_solid: an ambulance going round a standing queue
        // over the verge): the level's boxes, the streamed trees' trunks, the airfield's and the
        // quarry's, the object fields', the guard rails, the rock formations. Asked a few times a
        // second by an ambulance that is held up, not every step.
        sim->set_solid([this](glm::vec3 p, float r) {
            const auto hit = [&](const collision::AABB& a) {
                if (a.max.x - a.min.x > 800.0f || a.max.z - a.min.z > 800.0f) return false;
                if (a.max.y < p.y + 0.45f || a.min.y > p.y + 3.0f) return false;          // (a floor under the wheels, or something overhead)
                const float dx = std::max(std::max(a.min.x - p.x, p.x - a.max.x), 0.0f), dz = std::max(std::max(a.min.z - p.z, p.z - a.max.z), 0.0f);
                return dx * dx + dz * dz < r * r;
            };
            // (the boxes within 260 m of where it last asked, kept: it asks for fifty places along a
            //  verge at a time, and the level has a hundred thousand boxes)
            static std::vector<collision::AABB> near_boxes;
            static glm::vec3 near_at(1e9f);
            static size_t near_sig = 0;
            const size_t sig = world_.aabbs.size() + wv_cols_.size() * 31u + airfield_colliders().size() * 13u + quarry_colliders().size() * 17u + obj_cols_.size() * 19u;
            if (sig != near_sig || glm::distance(glm::vec2(p.x, p.z), glm::vec2(near_at.x, near_at.z)) > 80.0f) {
                near_sig = sig; near_at = p;
                near_boxes.clear();
                const auto take = [&](const collision::AABB& a) {
                    if (a.max.x > p.x - 260.0f && a.min.x < p.x + 260.0f && a.max.z > p.z - 260.0f && a.min.z < p.z + 260.0f) near_boxes.push_back(a);
                };
                for (const auto& a : world_.aabbs) take(a);
                for (const auto& a : wv_cols_) take(a);
                for (const auto& a : airfield_colliders()) take(a);
                for (const auto& a : quarry_colliders()) take(a);
                for (const auto& a : obj_cols_) take(a);
            }
            for (const auto& a : near_boxes) if (hit(a)) return true;
            std::vector<PhysicsWorld::OrientedBox> rails;
            hw_rail_boxes(p, r + 3.0f, rails);
            for (const auto& b : rails) {
                const glm::vec2 d(p.x - b.center.x, p.z - b.center.z);
                const float cs = std::cos(b.yaw), sn = std::sin(b.yaw);
                const glm::vec2 l(d.x * cs + d.y * sn, -d.x * sn + d.y * cs);
                const float ex = std::max(std::abs(l.x) - b.half_extents.x, 0.0f), ez = std::max(std::abs(l.y) - b.half_extents.z, 0.0f);
                // (either way round the yaw: the larger half-extent decides - a rail is long and thin)
                const float fx = std::max(std::abs(l.y) - b.half_extents.x, 0.0f), fz = std::max(std::abs(l.x) - b.half_extents.z, 0.0f);
                if (std::min(ex * ex + ez * ez, fx * fx + fz * fz) < r * r) return true;
            }
            for (const rockf::Inst& in : rockf::instances())
                if (in.piece >= 0 && in.hi.y > p.y + 0.3f && p.x > in.lo.x - r && p.x < in.hi.x + r && p.z > in.lo.z - r && p.z < in.hi.z + r) return true;
            return false;
        });
        sim->populate();
        float gd = 0.0f;
        const int gate = sim->roads().nearest(S.site.out.back(), &gd);
        log::infof("[medic] %d ambulances at the hospital (%.0f, %.0f); the road graph: %zu points, %d joins, %d piece(s), made in %.1f ms; the gate is %.1f m from road point %d",
                   int(S.site.bays.size()), S.base.x, S.base.z, sim->roads().size(), sim->roads().joins(), sim->roads().components(),
                   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), double(gd), gate);
        // (VIBE_LOG_MEDIC / VIBE_LOG_ROADFIT: every line end and what it joins, and the check that every edge lies on asphalt)
        if (std::getenv("VIBE_LOG_MEDIC") || std::getenv("VIBE_LOG_ROADFIT")) {
            std::istringstream js(sim->roads().describe_joins());
            for (std::string ln; std::getline(js, ln);) log::infof("[medic] road graph: %s", ln.c_str());
            glm::vec3 w(0.0f);
            const float off = sim->roads().off_road(&w);
            log::infof("[medic] road graph: %d turns; the furthest any edge comes off the asphalt: %.2f m at (%.1f, %.1f)", sim->roads().turns(), double(off), double(w.x), double(w.z));
        }
        S.sim = std::move(sim);
    }
    if (!S.sim) return;
    npc::Medic& M = *S.sim;
    static const bool lg = std::getenv("VIBE_LOG_MEDIC") != nullptr;
    // ---- the network: the host's service is the service
    const net::Role role = net_ ? net_->role() : net::Role::Off;
    if (role == net::Role::Client) {
        std::vector<uint8_t> m;
        if (net_->take_medic(m) && !M.apply(m.data(), m.size())) log::warnf("[medic] a damaged state from the host (%zu bytes)", m.size());
    } else if (M.replica()) {
        M.populate();                                      // (the host left: this machine runs it now - all ready again)
        log::infof("[medic] the host is gone: this machine runs the ambulances now");
    }
    // ---- test: a case without a body
    if (static const char* tm = std::getenv("VIBE_TEST_MEDIC"); tm && !M.replica()) {
        int at = 0, kind = 0; float ahead = 12.0f;
        std::sscanf(tm, "%d,%d,%f", &at, &kind, &ahead);
        if (int(frame_number_) == at) {
            const glm::vec3 f(std::sin(player_.yaw), 0.0f, -std::cos(player_.yaw));
            glm::vec3 p = player_.position + f * ahead;
            p.y = people_ground(p.x, p.z);
            const uint32_t id = M.report(p, kind ? npc::Medic::CaseKind::Wounded : npc::Medic::CaseKind::Dead);
            log::infof("[medic] test: a case (%s) at (%.1f, %.1f, %.1f): case %u", kind ? "wounded" : "dead", p.x, p.y, p.z, id);
        }
    }
    // ---- the bodies of the open cases: where they lie now
    if (!M.replica() && physics_ && (S.move_t -= dt) <= 0.0f) {
        S.move_t = 1.0f;
        for (Corpse& c : corpses_) {
            if (!c.rag || !c.medic_case) continue;
            glm::vec3 p = c.p0[0]; glm::quat q = c.q0[0];
            if (physics_->ragdoll_part(c.rag, 0, p, q)) M.move_case(c.medic_case, p);
        }
    }
    // ---- step it
    // (VIBE_MEDIC_CAM=hold: the service stands still once the eye has been put by the work - a still to look at)
    static const bool cam_hold = std::getenv("VIBE_MEDIC_CAM") && (std::string(std::getenv("VIBE_MEDIC_CAM")) == "hold" || std::string(std::getenv("VIBE_MEDIC_CAM")) == "walk");
    srv().attach(&M);                             // (the server module steps them - server::Server::step_medic)
    srv().step_medic(cam_hold && S.cam_done ? 0.0f : dt * fast);
    { std::istringstream rs(M.roads().take_route_log()); for (std::string ln; std::getline(rs, ln);) log::warnf("[medic] %s", ln.c_str()); }      // (npc/road_graph.h: a drive with no legal way)
    if (role == net::Role::Host && (S.send -= dt) <= 0.0f) {
        S.send = 0.25f;
        std::vector<uint8_t> m;
        M.serialize(m);
        // (four a second to a client within 600 m of an ambulance, once a second within 2.1 km, every four seconds beyond - server_world.cpp)
        if (!m.empty()) { std::vector<npc::Medic::Unit> us; M.units(us); std::vector<glm::vec3> where; for (const auto& u : us) where.push_back(u.pos); srv_send_fleet(*net_, 0, m, where, 600.0f); }
    }
    // ---- what was fetched: the body goes (into the ambulance)
    for (const npc::Medic::Done& d : M.take_done()) {
        Corpse* hit = nullptr;
        float best = 6.0f;
        for (Corpse& c : corpses_) {
            if (!c.rag) continue;
            if (!M.replica() && c.medic_case == d.id) { hit = &c; break; }
            glm::vec3 p = c.p0[0]; glm::quat q = c.q0[0];
            if (physics_) physics_->ragdoll_part(c.rag, 0, p, q);
            const float dd = glm::distance(p, d.pos);
            if (M.replica() && dd < best) { best = dd; hit = &c; }
        }
        if (hit && physics_) {                    // (the dead or the wounded: on the stretcher now)
            physics_->remove_ragdoll(hit->rag);
            hit->rag = 0; hit->av.drawn = false; hit->medic_case = 0;
        }
        ++S.fetched;
        if (lg) log::infof("[medic] case %u closed at (%.1f, %.1f, %.1f): %s%s", d.id, d.pos.x, d.pos.y, d.pos.z,
                           d.kind == npc::Medic::CaseKind::Dead ? "the body is in the ambulance" : "treated, on the stretcher, in the ambulance", hit ? "" : " (no body found here)");
    }
    M.units(S.units);
    for (float& g : S.gone) g = std::max(0.0f, g - dt);
    if (lg && (S.log_t -= dt) <= 0.0f) {
        S.log_t = 2.0f;
        log::infof("[medic] %d of %zu ambulances ready, %d cases waiting, %d reported, %d closed", M.ready(), S.units.size(), M.waiting(), S.reported, S.fetched);
        log::infof("[medic] road graph: %d routes planned, %d with no legal way, %d steps against a one-way road", M.roads().routes(), M.roads().no_routes(), M.roads().backwards_steps());
        std::istringstream ds(M.describe());
        for (std::string ln; std::getline(ds, ln);) log::infof("[medic]   %s", ln.c_str());
    }
}

// The service's ambulances and paramedics as NPC views, after the NPC world's (npc_tick, before the cars
// are placed): at fixed numbers from npc::kMaxViews on (padding the list with hidden nobodies up to
// there) - the ambulance k is view first + 3k, its two paramedics + 1 and + 2.
void VulkanEngine::medic_views(std::vector<npc::View>& views) {
    if (!medic_ || !medic_->sim || medic_->units.empty()) return;
    MedicState& S = *medic_;
    if (!globe::current().home) return;
    npc::View none;
    none.kind = npc::Kind::Person; none.hidden = true; none.car = npc::kNoCar; none.pos = kAway;
    const size_t first = std::max(views.size(), size_t(npc::kMaxViews));
    while (views.size() < first) { none.id = uint16_t(views.size()); views.push_back(none); }
    S.view0 = first;
    for (size_t k = 0; k < S.units.size(); ++k) {
        const npc::Medic::Unit& u = S.units[k];
        npc::View car;
        car.id = uint16_t(first + 3 * k);
        car.kind = npc::Kind::Car;
        const bool drives = u.phase == npc::Medic::Phase::Out || u.phase == npc::Medic::Phase::Home || u.phase == npc::Medic::Phase::Apron || u.phase == npc::Medic::Phase::Reverse;
        car.pose = drives ? npc::Pose::Drive : npc::Pose::Park;
        car.look = uint8_t(npc::kAmbulance);
        car.style = uint8_t(npc::kCarAmbulance | (u.lights ? npc::kCarSiren : 0));
        car.pos = u.pos; car.yaw = u.yaw; car.speed = u.speed;
        car.car = npc::kNoCar;
        // (taken by a player - npc::Medic::take puts it far under the world; a copy hides it at once: S.gone)
        if (u.pos.y < -5000.0f || S.gone[k % size_t(npc::Medic::kFleet)] > 0.0f) { car.hidden = true; car.pos = kAway; car.speed = 0.0f; car.style = 0; }
        views.push_back(car);
        for (int c = 0; c < 2; ++c) {
            const npc::Medic::Person& P = u.crew[c];
            npc::View p;
            p.id = uint16_t(first + 3 * k + 1 + size_t(c));
            p.kind = npc::Kind::Person;
            p.hidden = !P.shown;
            p.car = npc::kNoCar;
            p.pose = P.pose;
            p.look = uint8_t((uint8_t(npc::Dress::Medic) << 4) | (c == 0 ? 1 : 6));      // (in uniform: player_body.cpp people_look; one brisk, one plain)
            p.pos = P.shown ? P.pos : kAway; p.yaw = P.yaw; p.speed = P.speed;
            p.style = P.pose == npc::Pose::Work ? 0 : (P.pose == npc::Pose::Stand ? 6 : 0);      // (at work: at a machine - the hands busy; waiting: talking)
            p.item = uint8_t(c == 0 ? npc::Item::Toolbox : npc::Item::Bag);      // (the defibrillator's case, the medical bag: never a weapon - npc_world.cpp arms only soldiers)
            views.push_back(p);
        }
    }
}

// The stretchers: drawn where the service says (the eye's frame: the parts are moved, not remade).
void VulkanEngine::medic_place_stretchers() {
    if (!medic_ || !medic_->sim) return;
    MedicState& S = *medic_;
    if (!S.parts_made) {
        S.parts_made = true;
        if (jeep_all_.empty()) return;
        std::vector<CastleMeshGpu> made;
        const SBox* sets[3] = { kFrame, kMattress, kBody };
        const size_t counts[3] = { sizeof(kFrame) / sizeof(kFrame[0]), sizeof(kMattress) / sizeof(kMattress[0]), sizeof(kBody) / sizeof(kBody[0]) };
        const glm::vec3 tint[3] = { { 0.62f, 0.63f, 0.65f }, { 0.10f, 0.32f, 0.62f }, { 0.80f, 0.80f, 0.78f } };
        for (int p = 0; p < 3; ++p) {
            game::LevelMesh lm;
            lm.bmin = glm::vec3(1e9f); lm.bmax = glm::vec3(-1e9f);
            for (size_t i = 0; i < counts[p]; ++i) add_box(lm, sets[p][i].c, sets[p][i].h);
            lm.tex_albedo = lm.tex_normal = p == 0 ? -2 : -1;
            lm.tint = lm.fallback = tint[p];
            lm.relief = 0.0f;
            made.push_back(make_mesh_part(lm));
        }
        build_mesh_part_blas(made);
        for (auto& g : made) jeep_owned_.push_back(g);
        S.first = jeep_draw_.size();
        const glm::mat4 away = glm::translate(glm::mat4(1.0f), kAway);
        for (int k = 0; k < npc::Medic::kFleet; ++k)
            for (int p = 0; p < 3; ++p) {
                CastleMeshGpu g = made[size_t(p)];
                g.xf = g.xf_prev = away; g.bmin = g.bmax = kAway;
                jeep_draw_.push_back(g);
            }
    }
    if (S.first == 0) return;
    const glm::mat4 away = glm::translate(glm::mat4(1.0f), kAway);
    const bool home = globe::current().home;
    for (int k = 0; k < npc::Medic::kFleet; ++k) {
        const npc::Medic::Stretcher* st = (home && size_t(k) < S.units.size() && S.units[size_t(k)].stretcher.shown) ? &S.units[size_t(k)].stretcher : nullptr;
        // (the frame stands on its legs 0.45 m over what it is put on: `pos` is the mattress's height)
        const glm::mat4 M = st ? glm::translate(glm::mat4(1.0f), st->pos - glm::vec3(0.0f, 0.05f, 0.0f)) * glm::rotate(glm::mat4(1.0f), -st->yaw, glm::vec3(0.0f, 1.0f, 0.0f)) : away;
        for (int p = 0; p < 3; ++p) {
            CastleMeshGpu& g = jeep_draw_[S.first + size_t(k) * 3 + size_t(p)];
            const bool show = st && (p < 2 || st->loaded);
            const glm::mat4 X = show ? M : away;
            const bool jump = glm::distance(glm::vec3(g.xf[3]), glm::vec3(X[3])) > 3.0f;
            g.xf_prev = jump ? X : g.xf;
            g.xf = X;
            if (show) {
                const SBox* set = p == 0 ? kFrame : p == 1 ? kMattress : kBody;
                const size_t cnt = p == 0 ? sizeof(kFrame) / sizeof(kFrame[0]) : p == 1 ? 2 : 2;
                glm::vec3 lo(1e9f), hi(-1e9f);
                for (size_t i = 0; i < cnt; ++i) {
                    glm::vec3 a, b;
                    world_aabb_of_box(X * glm::translate(glm::mat4(1.0f), set[i].c), set[i].h, a, b);
                    lo = glm::min(lo, a); hi = glm::max(hi, b);
                }
                g.bmin = lo; g.bmax = hi;
            } else { g.bmin = g.bmax = kAway; }
        }
    }
    // VIBE_MEDIC_CAM=1: when the paramedics are at a body, the eye 9 m from it, looking at it
    if (static const bool cam = std::getenv("VIBE_MEDIC_CAM") != nullptr; cam && !S.cam_done) {
        for (const npc::Medic::Unit& u : S.units) {
            static const bool walk = std::string(std::getenv("VIBE_MEDIC_CAM")) == "walk";      // (=walk: while they carry the stretcher to the body)
            if (walk ? !(u.phase == npc::Medic::Phase::CrewOut && u.crew[0].shown && u.crew[0].speed > 0.5f) : u.phase != npc::Medic::Phase::Work) continue;
            const glm::vec3 at = u.stretcher.pos;
            const glm::vec3 from = at + glm::normalize(glm::vec3(std::cos(u.yaw), 0.0f, std::sin(u.yaw)) * 0.8f + glm::vec3(-std::sin(u.yaw), 0.0f, std::cos(u.yaw)) * 0.6f) * 9.0f;
            player_.position = glm::vec3(from.x, people_ground(from.x, from.z) + 1.7f, from.z);
            player_.velocity = glm::vec3(0.0f);
            const glm::vec3 d = at - (player_.position + glm::vec3(0.0f, 0.0f, 0.0f));
            player_.yaw = std::atan2(d.x, -d.z);
            player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
            prev_player_position_ = player_.position;
            globe_moved_player_ = true;
            S.cam_done = true;
            log::infof("[medic] cam: the eye at (%.1f, %.1f, %.1f) looking at the work at (%.1f, %.1f, %.1f), the ambulance at (%.1f, %.1f, %.1f)",
                       player_.position.x, player_.position.y, player_.position.z, at.x, at.y, at.z, u.pos.x, u.pos.y, u.pos.z);
            break;
        }
    }
}

}  // namespace vibe

namespace vibe {

// VIBE_LOG_ROADFIT=1 (2026-12-01, the owner: "ambulances and maybe other cars coming from the skyscraper go through
// the terrain at the intersection"): every NPC car that moves within 45 m of the tower's or the hospital's T with the
// south highway (traffic, commuters, ambulances, lorries): how far its middle comes beyond the asphalt there
// (highway::nearest, metres; 0 on it) - the worst of each pass logged when the car leaves. Called by npc_world.cpp
// before the cars are placed.
void road_fit_log(const std::vector<npc::View>& views) {
    static const bool on = std::getenv("VIBE_LOG_ROADFIT") != nullptr;
    if (!on || !highway::ready()) return;
    static std::vector<glm::vec2> J;
    static bool init = false;
    if (!init) {
        init = true;
        for (int li : { highway::tower_road_line(), highway::hospital_road_line() }) {
            if (li < 0) continue;
            const glm::vec3 p = highway::line_points(li).front();
            J.push_back(glm::vec2(p.x, p.z));
            log::infof("[roadfit] the T of line %d at (%.1f, %.1f, %.1f)", li, p.x, p.y, p.z);
        }
    }
    struct Pass { bool in = false; float worst = 0.0f, sum = 0.0f; int n = 0; glm::vec2 at{0.0f}; uint8_t look = 0; };
    static std::vector<Pass> passes;
    static int frames = 0, cars_in = 0;
    static float worst_all = 0.0f;
    if (passes.size() < views.size()) passes.resize(views.size());
    ++frames;
    for (size_t i = 0; i < views.size(); ++i) {
        const npc::View& v = views[i];
        Pass& P = passes[i];
        bool near_j = false;
        if (v.kind == npc::Kind::Car && !v.hidden)
            for (const glm::vec2& j : J) if (glm::distance(j, glm::vec2(v.pos.x, v.pos.z)) < 45.0f) near_j = true;
        if (near_j) {
            if (!P.in) { P = Pass{}; P.in = true; P.look = v.look; ++cars_in; }
            if (std::abs(v.speed) < 0.3f) continue;
            float d = 0.0f, h = 0.0f, s = 0.0f; int line = -1;
            float off = 99.0f;
            if (highway::nearest(v.pos.x, v.pos.z, 64.0f, d, h, s, line) && line >= 0) {
                const float w = highway::line_width(line);
                off = std::max(0.0f, (std::abs(d) - 5.5f) * w);
            }
            P.sum += off; ++P.n;
            if (off >= P.worst) { P.worst = off; P.at = glm::vec2(v.pos.x, v.pos.z); }
        } else if (P.in) {
            P.in = false;
            worst_all = std::max(worst_all, P.worst);
            log::infof("[roadfit] view %zu (look %d) passed the T: beyond the asphalt at most %.2f m at (%.1f, %.1f), mean %.2f m over %d frames",
                       i, int(P.look), double(P.worst), double(P.at.x), double(P.at.y), double(P.n ? P.sum / float(P.n) : 0.0f), P.n);
        }
    }
    if (frames % 600 == 0) log::infof("[roadfit] %d car passes so far, the worst %.2f m beyond the asphalt", cars_in, double(worst_all));
}

}  // namespace vibe
