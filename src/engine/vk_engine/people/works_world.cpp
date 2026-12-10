// THE ROAD WORKS' TEAMS in the game (2026-12-04; the owner: "a hole in the road gets a repair team - a dump
// truck with sand, a road roller, construction workers"). Their story: npc/works.h (vibe_core: no renderer,
// no network). Their depot: works_depot.cpp. This file is the thin layer between:
//
//   works_tick     the teams made once the roads are built (the depot's bays and gate, the road graph); every
//                  second the session's craters are looked through and each one that reaches a road's asphalt is
//                  REPORTED to the queue (its road's class, how many vehicles stand at it); stepped by the server
//                  module (server::Server::step_works) as fast as the NPC world; sent by the host four times a
//                  second (kMsgWorks, protocol 31). And WHAT THEY DO TO THE WORLD, worked out on every machine
//                  from the teams' states: the hole's ground raised as the fill goes in (works_fill_crater,
//                  security_world.cpp: the stored ground's crater shape taken away in quarters), the hole's
//                  record gone when the roller is done (crater_filled), a patch of fresh asphalt laid on the
//                  ground as it then is (a mesh a patch, made again when the ground changes).
//   works_views    the tipper and the crew's pickup as NPC cars (the models and paint of the pool: jeep.cpp),
//                  the roller's driver in his seat and the crew on foot as people in high-vis and hard hats
//                  (npc::Dress::Worker) - after the quarry's views.
//   works_place    drawn by the game itself, per team: the roller (two halves about its joint, each on the ground
//                  under its drum, the drums turning with the way driven), the light bar and the cones on the
//                  pickup, the cones on the road, a cone / a rake / a shovel in the crew's hands, the loose fill
//                  in the hole; the beacons flash. The tipper's body, tailgate, load and ram are the quarry's
//                  (quarry.cpp quarry_place_loads asks works_tipper).
//   works_obstacles  the traffic keeps clear of the vehicles and the cones.
//
// Hooks: VIBE_NO_WORKS=1 (no teams; the depot stays), VIBE_LOG_WORKS=1 (every 5 s the queue, each team that is
// out, the step's cost in ms; the story's lines are always logged), VIBE_WORKS_FAST=<k> (the WORK goes k times as
// fast - cones, tipping, raking, rolling; the driving is the NPC world's speed, VIBE_NPC_FAST), VIBE_WORKS_TEAMS=<n>,
// VIBE_WORKS_CAM=1 (the eye is put beside the hole when the first team's van is there), VIBE_WORKS_SHOTS=<prefix>
// (a picture <prefix>_<n>_<phase>.png a little into every phase of the first team that is out).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/server_world.h"
#include "engine/vk_engine/state/works.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/regions.h"
#include "engine/crater_shape.h"
#include "engine/works_depot.h"
#include "engine/terrain.h"
#include "engine/log.h"
#include "engine/cpu_prof.h"
#include "engine/highway.h"
#include "engine/globe.h"
#include "engine/gpu_particles.h"
#include "engine/net/net.h"
#include "npc/car_kinds.h"
#include "npc/hazard.h"
#include "npc/vehicle_space.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace vibe {

const void* tow_yard_truck();      // (jeep.cpp: the tow yard's own recovery truck, a players' car; nullptr: none)
bool tow_yard_view(glm::vec3& eye, glm::vec3& at);      // (places/tow_yard.cpp: where to stand to watch its gate and bays)

const std::vector<CraterRec>& crater_list_home();       // (security_world.cpp)
npc::VehicleSpace* vspace_ptr();                        // (vehicle_space_world.cpp)

namespace {
using W_ = npc::Works;
const glm::vec3 kAway(0.0f, -20000.0f, 0.0f);
bool wk_off() { static const bool off = std::getenv("VIBE_NO_WORKS") != nullptr || std::getenv("VIBE_NO_WORKS_DEPOT") != nullptr; return off; }
bool wk_log() { static const bool on = std::getenv("VIBE_LOG_WORKS") != nullptr; return on; }
constexpr int kViewsPerTeam = 6;       // tipper, van, the roller's driver, three men
// What a team draws (state/works.h Inst), in this order.
enum : int { kFront = 0, kRear, kDrum0, kDrum1, kBar, kStack, kCone0, kCarry0 = kCone0 + W_::kCones, kRake = kCarry0 + W_::kCrew, kShovel, kHeap, kInstN };
// (the roller: assets/works/roller.json)
constexpr float kAxle = 1.45f, kDrumR = 0.60f;
const glm::vec3 kSeat(0.0f, 1.70f, 0.46f);

void dress(game::LevelMesh& m, const std::string& g) {
    m.relief = 0.0f; m.emissive = glm::vec3(0.0f); m.full_emissive = false; m.lit_by_day = false;
    int tex = -1; glm::vec3 c(0.5f);
    if (g == "s_paint") c = glm::vec3(0.86f, 0.58f, 0.04f);
    else if (g == "s_paint_dark" || g == "s_tyre" || g == "c_base" || g == "c_black" || g == "s_seat") c = glm::vec3(0.035f, 0.035f, 0.04f);
    else if (g == "s_carbon") { tex = -2; c = glm::vec3(0.10f, 0.10f, 0.11f); }
    else if (g == "s_metal") { tex = -4; c = glm::vec3(0.62f, 0.63f, 0.65f); }
    else if (g == "j_metal") { tex = -2; c = glm::vec3(0.50f, 0.51f, 0.52f); }
    else if (g == "s_light_amber") c = glm::vec3(0.80f, 0.38f, 0.03f);
    else if (g == "s_light_red") c = glm::vec3(0.55f, 0.04f, 0.03f);
    else if (g == "s_light" || g == "s_light_lens") c = glm::vec3(0.85f, 0.85f, 0.80f);
    else if (g == "c_orange") c = glm::vec3(0.95f, 0.28f, 0.03f);
    else if (g == "c_white") c = glm::vec3(0.90f, 0.90f, 0.88f);
    else if (g == "c_red") c = glm::vec3(0.70f, 0.05f, 0.04f);
    else if (g == "w_wood") { tex = 26; c = glm::vec3(0.92f, 0.82f, 0.66f); }
    else if (g == "w_fill") { tex = 24; c = glm::vec3(0.22f, 0.21f, 0.20f); }
    else if (g.rfind("s_beacon", 0) == 0) { c = glm::vec3(1.0f, 0.55f, 0.05f); m.emissive = glm::vec3(6.0f, 3.0f, 0.25f); m.full_emissive = true; m.lit_by_day = true; }
    m.tex_albedo = m.tex_normal = tex; m.tint = c; m.fallback = tex >= 0 ? c * 0.5f : c;
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
}
glm::mat4 yaw_m(glm::vec3 p, float yaw) { return glm::translate(glm::mat4(1.0f), p) * glm::rotate(glm::mat4(1.0f), -yaw, glm::vec3(0.0f, 1.0f, 0.0f)); }
glm::vec2 xz(glm::vec3 p) { return glm::vec2(p.x, p.z); }
float g_dt = 0.016f; double g_now = 0.0;      // (the frame's step and the seconds so far: works_tick gives them to works_place)
}  // namespace

// ---------------------------------------------------------------------------------------------------
// THE TEAMS: made, fed, stepped, sent; what they do to the ground
// ---------------------------------------------------------------------------------------------------
void VulkanEngine::works_tick(float dt, float fast) {
    if (!works_ || wk_off()) return;
    WorksState& W = *works_;
    g_dt = dt; g_now += double(dt);
    if (!W.sim && !W.tried) {
        if (!highway::ready()) return;
        W.tried = true;
        const int road = highway::depot_road_line();
        if (road < 0 || !W.col_ok || W.bays.size() < size_t(W_::kVehicles)) { log::warnf("[works] no depot road or no bays (the package works_depot: depot.col) - no repair teams"); return; }
        npc::WorksSite S;
        S.bays = W.bays;
        S.gate = W.gate;
        const auto& RP = highway::line_points(road);
        S.road = RP[RP.size() > 5 ? RP.size() - 5 : 0];                  // (on the depot's road, 16 m outside the gate)
        S.yard = glm::vec4(W.base.x - works_depot::kHalfX, W.base.z - works_depot::kHalfZ, W.base.x + works_depot::kHalfX, W.base.z + works_depot::kHalfZ);
        // (2026-12-05: the recovery trucks' two bays - the free strip by the gate, facing the yard's far end: npc/works.h Tow)
        for (const glm::vec2 o : { glm::vec2(-30.5f, 9.0f), glm::vec2(-26.0f, 9.0f) }) { const float x = W.base.x + o.x, z = W.base.z + o.y; S.tow_bays.push_back(glm::vec4(x, people_ground(x, z), z, 0.0f)); }
        // (the roads: as the quarry's lorries are given them - quarry.cpp)
        std::vector<npc::RoadGraph::LineIn> lines;
        for (int li = 0; li < highway::line_count(); ++li) {
            npc::RoadGraph::LineIn L;
            L.pts = highway::line_points(li);
            L.closed = li == 0;
            const float w = highway::line_width(li);
            L.lane = highway::line_is_ramp(li) ? 0.0f : w < 0.45f ? 1.5f : (w < 0.9f ? 1.4f : 1.9f);
            L.half_w = 5.5f * w;
            for (int r = 0; r < 4; ++r) if (highway::ramp_line(r) == li) { L.oneway = true; if (r >= 2) std::reverse(L.pts.begin(), L.pts.end()); }
            lines.push_back(std::move(L));
        }
        auto sim = std::make_unique<npc::Works>();
        if (!sim->set_site(S)) { log::warnf("[works] the depot's bays are incomplete - no repair teams"); return; }
        sim->set_ground([this](float x, float z) { return people_ground(x, z); });
        sim->set_roads(lines);
        W.road_lines = lines;
        static const int n = std::getenv("VIBE_WORKS_TEAMS") ? std::atoi(std::getenv("VIBE_WORKS_TEAMS")) : W_::kTeams;
        static const float pace = std::getenv("VIBE_WORKS_FAST") ? float(std::atof(std::getenv("VIBE_WORKS_FAST"))) : 1.0f;
        sim->set_pace(pace);
        sim->populate(n);
        float gd = 0.0f;
        sim->roads().nearest(S.road, &gd);
        log::infof("[works] %d team(s) of a tipper, a roller and a van in the depot's bays; the work at %.1f x; the road graph: %zu points, the depot's road %.1f m from its nearest", std::clamp(n, 0, int(W_::kTeams)), double(pace), sim->roads().size(), double(gd));
        W.sim = std::move(sim);
    }
    if (!W.sim) return;
    npc::Works& M = *W.sim;
    // ---- the network: the host's teams are the teams
    const net::Role role = net_ ? net_->role() : net::Role::Off;
    if (role == net::Role::Client) {
        std::vector<uint8_t> m;
        if (net_->take_works(m) && !M.apply(m.data(), m.size())) log::warnf("[works] a damaged state from the host (%zu bytes)", m.size());
    } else if (M.replica()) {
        M.populate();
        W.reported.clear();
        log::infof("[works] the host is gone: this machine runs the road works now");
    }
    // ---- THE REPORTS (the authority): every hole of the session that reaches a road's asphalt, once; the queue at it
    if (!M.replica() && (W.scan -= dt) <= 0.0f) {
        W.scan = 1.0f;
        CPU_SCOPE("+wk-scan");
        const std::vector<CraterRec>& all = crater_list_home();
        npc::VehicleSpace* V = vspace_ptr();
        for (const CraterRec& c : all) {
            // (a hole in home's own height grid is not refilled - craters.cpp writes that grid one way: not sent to)
            if (!c.stored || c.depth < npc::kHoleMinDepth) continue;
            if (world_highway_distance(c.pos.x, c.pos.z) > highway::kPaved + 0.5f * c.rc) continue;
            const bool known = std::find(W.reported.begin(), W.reported.end(), c.id) != W.reported.end();
            float d = 0.0f, h = 0.0f, s = 0.0f; int line = -1;
            int cls = 1;
            if (highway::nearest(c.pos.x, c.pos.z, 24.0f, d, h, s, line) && line >= 0) { const float w = highway::line_width(line); cls = w >= 0.9f ? 3 : w >= 0.45f ? 2 : 1; }
            const uint32_t job = M.report(c.pos, c.rc * 1.15f, cls, c.id);
            if (!known) { W.reported.push_back(c.id); if (job) log::infof("[works] the hole at (%.0f, %.0f) - %.1f m, %.1f m deep, a class %d road - is job %u", double(c.pos.x), double(c.pos.z), double(c.rc), double(c.depth), cls, job); }
            if (job && V) {
                std::vector<const npc::VBox*> nb;
                V->around(glm::vec2(c.pos.x, c.pos.z), 90.0f, nb);
                int q = 0;
                for (const npc::VBox* b : nb) { const npc::VSys sy = npc::vs_sys(b->key); if ((sy == npc::VSys::Traffic || sy == npc::VSys::Commute || sy == npc::VSys::Quarry) && !(b->flags & (npc::kVsParked | npc::kVsPerson)) && glm::dot(b->vel, b->vel) < 0.25f) ++q; }
                M.set_queue(job, q);
            }
        }
        // (2026-12-05) THE WRECKS ON THE ROADS for the recovery trucks (npc.h World::wrecks): each one that stands on a road's
        // asphalt is reported every second (its id: its view + 1); one no longer there is told off
        // (2026-12-05: THE COMMUTERS' LANES off the highway's lines - the tower's car park, the station's ways - join the
        //  graph once the NPC world has them: a wreck there gets a truck too. Each lane one way, driven on its points)
        if (npc_ && !W.lanes_added) {
            std::vector<std::vector<glm::vec3>> cl;
            npc_->commute_lanes(cl);
            if (!cl.empty()) {
                CPU_SCOPE("+wk-lanes");
                W.lanes_added = true;
                std::vector<npc::RoadGraph::LineIn> lines = W.road_lines;
                int added = 0;
                for (auto& p : cl) {
                    if (p.size() < 2) continue;
                    bool off = false;
                    for (const glm::vec3& q : p) off = off || world_highway_distance(q.x, q.z) > highway::kPaved + 2.0f;
                    if (!off) continue;
                    npc::RoadGraph::LineIn L; L.pts = std::move(p); L.oneway = true; L.lane = 0.0f; L.half_w = 2.5f;
                    lines.push_back(std::move(L)); ++added;
                }
                if (added) { M.set_roads(lines); log::infof("[works] %d of the commuters' lanes (car parks, side ways) added to the road graph: %zu points", added, M.roads().size()); }
            }
        }
        if (npc_) {
            std::vector<npc::World::Wreck> wr;
            npc_->wrecks(wr);
            std::vector<uint32_t> now;
            for (const npc::World::Wreck& r : wr) {
                // (on a road of the trucks' graph - the highway's lines; the tower's side road and the car parks are not)
                float off = 1e9f;
                if (M.roads().nearest(r.pos, &off) < 0 || off > 12.0f) { if (wk_log()) log::infof("[works] a wreck (view %d) at (%.0f, %.0f) is %.1f m from the roads the recovery trucks know - no tow job", r.view, double(r.pos.x), double(r.pos.z), double(off)); continue; }
                const uint32_t id = uint32_t(r.view) + 1u;
                const bool known = std::find(W.wrecks_told.begin(), W.wrecks_told.end(), id) != W.wrecks_told.end();
                if (const uint32_t job = M.report_wreck(id, r.pos, r.yaw, r.hl, r.hw, r.look)) { now.push_back(id); if (!known) { tow_yard_note(id, r.view); log::infof("[works] a wreck on the road at (%.0f, %.0f) (view %d) is tow job %u", double(r.pos.x), double(r.pos.z), r.view, job); } }
            }
            tow_yard_scan(1.0f, M, now);      // (2026-12-09: the players' cars left in a lane - places/tow_yard.cpp)
            tow_yard_feed(M);                 // (2026-12-10: the trucks bring wrecks to the yard itself - its gate, its free bays)
            // (2026-12-10: wrecks taken off the road unseen, far from every player - they stand in the yard; any other that
            //  is no longer told of went by other means - driven away, struck and rolling)
            { std::vector<int> cl; npc_->wrecks_cleared(cl); for (const int v : cl) tow_yard_forget(uint32_t(v) + 1u, true); }
            for (uint32_t id : W.wrecks_told) if (std::find(now.begin(), now.end(), id) == now.end()) { M.cancel_wreck(id); tow_yard_forget(id, false); }
            W.wrecks_told = std::move(now);
        }
        // (a hole that went by other means: its job goes)
        for (size_t i = W.reported.size(); i-- > 0;) {
            const uint32_t id = W.reported[i];
            if (std::find_if(all.begin(), all.end(), [&](const CraterRec& c) { return c.id == id; }) != all.end()) continue;
            M.cancel_hole(id);
            W.reported.erase(W.reported.begin() + long(i));
        }
    }
    // ---- stepped by the server module
    const auto t0 = std::chrono::steady_clock::now();
    srv().attach(&M);
    { CPU_SCOPE("+wk-step"); srv().step_works(dt * fast); }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    W.cpu_ms += ms; W.cpu_peak = std::max(W.cpu_peak, ms); ++W.cpu_n;
    { std::istringstream ls(srv().take_log()); for (std::string ln; std::getline(ls, ln);) log::infof("%s", ln.c_str()); }
    { std::istringstream rs(M.roads().take_route_log()); for (std::string ln; std::getline(rs, ln);) log::warnf("[works] %s", ln.c_str()); }
    M.tows(W.tows);
    // (2026-12-05) A WRECK ON A WINCH (the authority's events): out of the NPC world at once; the model lent to it - its
    // dents and all - goes over to the view that shows it on the truck (works_views), and its old view is not drawn again
    for (const W_::Event& e : M.take_events()) {      // (what they do to the ground is worked out from the states, below: the same on a copy)
        // (2026-12-09, THE TOW YARD: a towed car is parked there - places/tow_yard.cpp; a players' car at once)
        if (e.what == W_::Event::WreckGone && e.hole != 0) { tow_yard_delivered(e.hole); continue; }
        if (e.what == W_::Event::WreckSet && e.hole != 0) { tow_yard_set(e.hole, e.pos, e.yaw); continue; }
        if (e.what == W_::Event::WreckTaken && e.hole != 0 && tow_yard_winched(e.hole, int(e.hole) - 1)) continue;
        if (e.what != W_::Event::WreckTaken || !npc_ || e.hole == 0) continue;
        const int view = int(e.hole) - 1;
        const bool out = npc_->tow_wreck(view);
        log::infof("[works] wreck (view %d) is on recovery truck's winch at (%.0f, %.0f)%s", view, double(e.pos.x), double(e.pos.z), out ? "" : " - it had gone from the NPC world already");
        if (!out) tow_yard_drop(e.hole);
        if (view >= 0 && size_t(view) < npc_views_.size()) npc_views_[size_t(view)].hidden = true;
        for (size_t i = 0; i < W.tows.size() && W.tow_view0 > 0; ++i) {
            if (W.tows[i].wreck != e.hole) continue;
            for (NpcCar& nc : npc_cars_) if (nc.agent == view) { nc.agent = int(W.tow_view0 + 2 * i + 1); break; }
        }
    }
    M.units(W.units);
    M.patches(W.patches);
    if (role == net::Role::Host && (W.send -= dt) <= 0.0f) {
        W.send = 0.25f;
        std::vector<uint8_t> m;
        M.serialize(m);
        std::vector<glm::vec3> where;
        for (const auto& u : W.units) for (const auto& c : u.car) where.push_back(c.pos);
        for (const auto& t : W.tows) where.push_back(t.car.pos);
        if (!m.empty()) srv_send_fleet(*net_, 3, m, where, 600.0f);
    }
    if (!globe::current().home) return;
    // ---- WHAT THEY DO TO THE GROUND (every machine, from the states)
    CPU_SCOPE("+wk-ground");
    W.fill_shown.resize(W.units.size(), 0.0f); W.fill_job.resize(W.units.size(), 0u);
    for (size_t t = 0; t < W.units.size(); ++t) {
        const W_::Unit& u = W.units[t];
        if (u.job != W.fill_job[t]) { W.fill_job[t] = u.job; W.fill_shown[t] = 0.0f; }
        if (u.job == 0) continue;
        const float step = std::floor(u.fill * float(W_::kFillSteps) + 0.02f) / float(W_::kFillSteps);
        if (step > W.fill_shown[t] + 1e-3f && works_fill_crater(0, u.hole, u.radius, W.fill_shown[t], step)) W.fill_shown[t] = step;
    }
    for (const W_::Patch& P : W.patches) {
        bool done = false;
        for (const glm::vec3& q : W.patch_done) done = done || glm::distance(q, P.pos) < 0.5f;
        if (done) continue;
        W.patch_done.push_back(P.pos);
        if (W.patch_done.size() > 64) W.patch_done.erase(W.patch_done.begin());
        crater_filled(P.pos, P.radius);
        W.patch_n = ~size_t(0);
        log::infof("[works] the hole at (%.0f, %.0f) is made good: a patch of %.1f m of fresh asphalt", double(P.pos.x), double(P.pos.z), double(P.radius));
    }
    // ---- tests: the eye beside the hole; pictures of the phases
    const glm::vec3 eye = player_.eye_position();
    static const bool cam = std::getenv("VIBE_WORKS_CAM") != nullptr;
    static const char* shots = std::getenv("VIBE_WORKS_SHOTS");
    for (size_t t = 0; t < W.units.size() && (cam || shots); ++t) {
        const W_::Unit& u = W.units[t];
        if (u.phase == W_::Phase::Ready) continue;
        if (cam && !W.cam_done && u.phase == W_::Phase::Out && glm::distance(xz(u.car[W_::Tipper].pos), xz(u.hole)) < u.radius + 60.0f) {
            const glm::vec2 a = glm::normalize(xz(u.hole) - xz(u.car[W_::Tipper].pos)), r(-a.y, a.x);
            const glm::vec2 from = xz(u.hole) + r * (u.radius + 9.0f) + a * (u.radius + 7.0f);
            player_.position = glm::vec3(from.x, people_ground(from.x, from.y) + 1.7f, from.y);
            player_.velocity = glm::vec3(0.0f);
            const glm::vec3 at = u.hole - glm::vec3(a.x, 0.0f, a.y) * (u.radius + 8.0f) + glm::vec3(0.0f, 1.0f, 0.0f);
            const glm::vec3 d = at - player_.position;
            player_.yaw = std::atan2(d.x, -d.z);
            player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
            prev_player_position_ = player_.position;
            globe_moved_player_ = true;
            W.cam_done = true;
            log::infof("[works] cam: the eye at (%.1f, %.1f, %.1f) beside the hole at (%.1f, %.1f)", double(player_.position.x), double(player_.position.y), double(player_.position.z), double(u.hole.x), double(u.hole.z));
        }
        if (shots) {
            if (int(u.phase) != W.shot_phase) { W.shot_phase = int(u.phase); W.shot_t = 0.0f; W.shot_due = u.phase != W_::Phase::Out; }
            W.shot_t += dt * fast;
            static const float pace = std::getenv("VIBE_WORKS_FAST") ? std::max(0.25f, float(std::atof(std::getenv("VIBE_WORKS_FAST")))) : 1.0f;
            const float wait[int(W_::Phase::kCount)] = { 0.0f, 0.0f, 30.0f / pace, 7.0f, 6.0f, 11.0f / pace, 14.0f / pace, 22.0f / std::min(pace, 3.0f), 6.0f / pace, 10.0f };
            if (W.shot_due && W.shot_t > wait[int(u.phase)] && pending_screenshot_path_.empty()) {
                W.shot_due = false;
                char b[400];
                std::snprintf(b, sizeof(b), "%s_%d_%d.png", shots, W.shot_n++, int(u.phase));
                pending_screenshot_path_ = b;
                log::infof("[works] shot %s: team %zu %s, fill %.2f", b, t, npc::works_phase_name(u.phase), double(u.fill));
            }
        }
        break;
    }
    // (2026-12-05) the recovery trucks: VIBE_WORKS_CAM puts the eye beside the wreck when a truck is 60 m from it;
    // VIBE_WORKS_SHOTS takes a picture <prefix>_tow<i>_<phase>.png as it begins to tilt, to winch and to come level
    for (size_t i = 0; i < W.tows.size() && i < 4 && (cam || shots); ++i) {
        const W_::Tow& T = W.tows[i];
        static bool tow_cam = false;
        static int tow_ph[4] = { -1, -1, -1, -1 };
        if (cam && !tow_cam && T.phase == W_::TowPhase::Out && T.wreck != 0 && npc_) {
            std::vector<npc::World::Wreck> wr; npc_->wrecks(wr);
            for (const npc::World::Wreck& r : wr) {
                if (uint32_t(r.view) + 1u != T.wreck || glm::distance(xz(T.car.pos), xz(r.pos)) > 60.0f) continue;
                const glm::vec2 f(std::sin(r.yaw), -std::cos(r.yaw)), rt(-f.y, f.x);
                const glm::vec2 from = xz(r.pos) + rt * 11.0f + f * 9.0f;
                player_.position = glm::vec3(from.x, people_ground(from.x, from.y) + 1.7f, from.y);
                player_.velocity = glm::vec3(0.0f);
                const glm::vec3 d = r.pos + glm::vec3(0.0f, 0.8f, 0.0f) - player_.position;
                player_.yaw = std::atan2(d.x, -d.z); player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
                prev_player_position_ = player_.position; globe_moved_player_ = true; tow_cam = true;
                log::infof("[works] cam: the eye beside the wreck at (%.0f, %.0f) - recovery truck %zu comes", double(r.pos.x), double(r.pos.z), i);
            }
        }
        // (2026-12-10: ... and in the tow yard, facing its gate and bays, when a truck is 80 m from it with a wreck)
        static bool yard_cam = false;
        if (cam && !yard_cam && T.phase == W_::TowPhase::Yard) {
            glm::vec3 eye, at;
            if (tow_yard_view(eye, at) && glm::distance(xz(T.car.pos), xz(at)) < 80.0f) {
                player_.position = glm::vec3(eye.x, people_ground(eye.x, eye.z) + 1.7f, eye.z);
                player_.velocity = glm::vec3(0.0f);
                const glm::vec3 d = at - player_.position;
                player_.yaw = std::atan2(d.x, -d.z); player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
                prev_player_position_ = player_.position; globe_moved_player_ = true; yard_cam = true;
                log::infof("[works] cam: the eye in the tow yard - recovery truck %zu comes with wreck %u", i, T.wreck);
            }
        }
        if (shots && int(T.phase) != tow_ph[i]) {
            const int was_ph = tow_ph[i]; tow_ph[i] = int(T.phase);
            if ((T.phase == W_::TowPhase::Tilt || T.phase == W_::TowPhase::Winch || T.phase == W_::TowPhase::Level || T.phase == W_::TowPhase::Set || (T.phase == W_::TowPhase::Home && was_ph == int(W_::TowPhase::Set))) && pending_screenshot_path_.empty()) {
                char b[400];
                std::snprintf(b, sizeof(b), "%s_tow%zu_%d.png", shots, i, int(T.phase));
                pending_screenshot_path_ = b;
                log::infof("[works] shot %s: recovery truck %zu, bed %.2f", b, i, double(T.bed));
            }
        }
    }
    if (wk_log() && (W.log_t -= dt) <= 0.0f) {
        W.log_t = 5.0f;
        std::istringstream ds(M.describe());
        for (std::string ln; std::getline(ds, ln);) log::infof("[works]   %s", ln.c_str());
        log::infof("[works]   the step: %.4f ms a frame on average, %.3f ms at most (%d frames)", W.cpu_n ? W.cpu_ms / double(W.cpu_n) : 0.0, W.cpu_peak, W.cpu_n);
        W.cpu_ms = 0.0; W.cpu_peak = 0.0; W.cpu_n = 0;
    }
    // ---- dust and grit where a load goes into the hole
    if (gpup::on()) {
        W.dust_acc.resize(W.units.size() * 2, 0.0f);
        for (size_t t = 0; t < W.units.size(); ++t) {
            const W_::Unit& u = W.units[t];
            const W_::Car& c = u.car[W_::Tipper];
            if (u.phase != W_::Phase::Tip || c.tip < 0.6f || c.load < 0.02f || glm::distance(c.pos, eye) > 350.0f) continue;
            const glm::vec3 f(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
            if (const uint32_t cnt = gpup::take_rate(W.dust_acc[t * 2], 70.0f, dt)) {
                gpup::Burst b; b.kind = gpup::Dust; b.count = cnt;
                b.pos = c.pos - f * 3.8f + glm::vec3(0.0f, 0.8f, 0.0f); b.pos_jit = glm::vec3(1.0f, 0.4f, 0.6f); b.vel = -f * 1.2f + glm::vec3(0.0f, 0.6f, 0.0f);
                b.vel_jit = 0.9f; b.size = 0.35f; b.size_jit = 0.4f; b.life = 4.0f; b.life_jit = 0.4f;
                b.color = glm::vec3(0.62f, 0.54f, 0.42f); b.opacity = 0.25f; b.floor_y = u.hole.y - 3.0f;
                gpup::emit(b);
            }
            if (const uint32_t cnt = gpup::take_rate(W.dust_acc[t * 2 + 1], 260.0f, dt)) {
                gpup::Burst b; b.kind = gpup::Debris; b.count = cnt;
                b.pos = c.pos - f * 3.9f + glm::vec3(0.0f, 1.2f, 0.0f); b.pos_jit = glm::vec3(0.9f, 0.25f, 0.3f);
                b.vel = -f * 1.4f + glm::vec3(0.0f, -0.5f, 0.0f); b.vel_jit = 0.7f;
                b.size = 0.035f; b.size_jit = 0.5f; b.life = 2.5f; b.life_jit = 0.4f;
                b.color = glm::vec3(0.62f, 0.50f, 0.36f); b.opacity = 1.0f; b.floor_y = u.hole.y - 3.0f;
                gpup::emit(b);
            }
        }
    }
}

// The roller's two halves: its joint in the middle on the mean of the ground under its two drums, each half turned
// by half its bend and pitched so that its drum stands on the ground.
static void roller_frames(const W_::Car& c, float g_front, float g_rear, glm::mat4& front, glm::mat4& rear) {
    const float yp = 0.5f * (g_front + g_rear);
    const float tf = std::asin(std::clamp((g_front - yp) / kAxle, -0.4f, 0.4f)), tr = -std::asin(std::clamp((g_rear - yp) / kAxle, -0.4f, 0.4f));
    const glm::vec3 p(c.pos.x, yp, c.pos.z);
    front = yaw_m(p, c.yaw + 0.5f * c.bend) * glm::rotate(glm::mat4(1.0f), tf, glm::vec3(1.0f, 0.0f, 0.0f));
    rear = yaw_m(p, c.yaw - 0.5f * c.bend) * glm::rotate(glm::mat4(1.0f), tr, glm::vec3(1.0f, 0.0f, 0.0f));
}

// The teams as NPC views, after the quarry's: team t's tipper, van, the roller's driver, its three men.
void VulkanEngine::works_views(std::vector<npc::View>& views) {
    if (!works_ || !works_->sim || works_->units.empty() || !globe::current().home) return;
    WorksState& W = *works_;
    npc::View none;
    none.kind = npc::Kind::Person; none.hidden = true; none.car = npc::kNoCar; none.pos = kAway;
    const size_t first = std::max(views.size(), size_t(npc::kMaxViews));
    while (views.size() < first) { none.id = uint16_t(views.size()); views.push_back(none); }
    W.view0 = first;
    for (size_t t = 0; t < W.units.size(); ++t) {
        const W_::Unit& u = W.units[t];
        for (int k = 0; k < 2; ++k) {
            const W_::Car& c = u.car[k == 0 ? W_::Tipper : W_::Van];
            npc::View car;
            car.id = uint16_t(views.size());
            car.kind = npc::Kind::Car;
            car.pose = c.parked ? npc::Pose::Park : npc::Pose::Drive;
            car.look = k == 0 ? uint8_t(npc::kTipper) : npc::car_look(npc::kPickup, uint8_t(npc::kCarKinds * 6));      // (the pickup: one paint for all of them)
            car.style = 0;
            car.pos = c.pos; car.yaw = c.yaw; car.speed = c.speed;
            car.car = npc::kNoCar;
            views.push_back(car);
        }
        // the roller's driver: in his seat while it is out
        {
            const W_::Car& c = u.car[W_::Roller];
            npc::View p;
            p.id = uint16_t(views.size());
            p.kind = npc::Kind::Person; p.car = npc::kNoCar;
            p.hidden = c.parked;
            const glm::vec3 f(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
            glm::mat4 fr, rr;
            roller_frames(c, people_ground(c.pos.x + f.x * kAxle, c.pos.z + f.z * kAxle), people_ground(c.pos.x - f.x * kAxle, c.pos.z - f.z * kAxle), fr, rr);
            p.pos = c.parked ? kAway : glm::vec3(rr * glm::vec4(kSeat, 1.0f));
            p.yaw = c.yaw - 0.5f * c.bend; p.pose = npc::Pose::Sit; p.speed = 0.0f;
            p.look = uint8_t((uint8_t(npc::Dress::Worker) << 4) | 3);
            views.push_back(p);
        }
        for (int k = 0; k < W_::kCrew; ++k) {
            const W_::Person& P = u.crew[k];
            npc::View p;
            p.id = uint16_t(views.size());
            p.kind = npc::Kind::Person; p.car = npc::kNoCar;
            p.hidden = !P.shown;
            p.pose = P.pose;
            p.look = uint8_t((uint8_t(npc::Dress::Worker) << 4) | (k == 0 ? 1 : k == 1 ? 6 : 9));
            p.pos = P.shown ? P.pos : kAway; p.yaw = P.yaw; p.speed = P.speed;
            p.style = 0;
            views.push_back(p);
        }
    }
    // (2026-12-05) THE RECOVERY TRUCKS: truck i at tow_view0 + 2 i (a truck with the recovery trucks' look: assets/towtruck), the
    // wreck it carries at + 1 (npc.h kCarCarried: drawn where it is, nose up by aim.x) - on the deck it goes with the body
    // of the model lent to the truck, so it sits on the bed the game draws there (works_place)
    W.tow_view0 = views.size();
    for (size_t i = 0; i < W.tows.size(); ++i) {
        const W_::Tow& T = W.tows[i];
        npc::View car;
        car.id = uint16_t(views.size());
        car.kind = npc::Kind::Car; car.car = npc::kNoCar; car.style = 0;
        car.pose = T.car.parked ? npc::Pose::Park : npc::Pose::Drive;
        car.look = npc::kTowLook;
        car.hidden = T.car.gone;
        car.pos = T.car.gone ? kAway : T.car.pos; car.yaw = T.car.yaw; car.speed = T.car.speed;
        views.push_back(car);
        npc::View w;
        w.id = uint16_t(views.size());
        w.kind = npc::Kind::Car; w.car = npc::kNoCar; w.style = npc::kCarCarried;
        w.pose = npc::Pose::Park; w.speed = 0.0f; w.look = T.look;
        w.hidden = !T.carrying || T.car.gone;
        w.pos = w.hidden ? kAway : T.wpos; w.yaw = T.wyaw; w.aim = glm::vec3(T.wpitch, 0.0f, 0.0f);
        if (!w.hidden && w.pos.y > T.car.pos.y + 0.05f) {
            for (const NpcCar& nc : npc_cars_)
                if (nc.agent == int(car.id) && nc.car && nc.car->posed) {
                    const glm::vec2 f(std::sin(T.car.yaw), -std::cos(T.car.yaw)), r(-f.y, f.x), d = xz(T.wpos) - xz(T.car.pos);
                    w.pos = glm::vec3(nc.car->st.body * glm::vec4(glm::dot(d, r), T.wpos.y - T.car.pos.y, -glm::dot(d, f), 1.0f));
                    break;
                }
        }
        views.push_back(w);
    }
    W.n_views = views.size() - first;
}

// The model lent to team t's tipper (quarry_place_loads draws its body, tailgate, load and ram on it).
const void* VulkanEngine::works_tipper(int team, float& tip, float& load) const {
    if (!works_ || team < 0 || size_t(team) >= works_->units.size()) return nullptr;
    const int view = int(works_->view0) + team * kViewsPerTeam;
    for (const NpcCar& nc : npc_cars_)
        if (nc.agent == view && nc.car && nc.car->posed) { tip = works_->units[size_t(team)].car[W_::Tipper].tip; load = works_->units[size_t(team)].car[W_::Tipper].load; return nc.car; }
    return nullptr;
}

void VulkanEngine::works_obstacles(std::vector<npc::Obstacle>& obs) const {
    if (!works_) return;
    static const float hl[3] = { 3.20f, 2.25f, 2.70f }, hw[3] = { 1.02f, 0.92f, 1.02f };
    for (size_t t = 0; t < works_->units.size(); ++t) {
        const W_::Unit& u = works_->units[t];
        for (int v = 0; v < W_::kVehicles; ++v) {
            const W_::Car& c = u.car[v];
            if (c.gone || highway::distance(c.pos.x, c.pos.z) > 20.0f) continue;      // (a taken one is a players' car: jeep.cpp)
            npc::Obstacle o;
            o.id = 62000u + uint32_t(t * 4 + size_t(v)); o.pos = c.pos; o.yaw = c.yaw;
            o.vel = glm::vec3(std::sin(c.yaw), 0.0f, -std::cos(c.yaw)) * c.speed;
            o.half_w = hw[v]; o.half_l = hl[v];
            obs.push_back(o);
        }
        for (int k = 0; k < W_::kCones; ++k) {
            if (!(u.cones & (1u << k))) continue;
            npc::Obstacle o;
            o.id = 62100u + uint32_t(t * 16 + size_t(k)); o.pos = u.cone[k]; o.yaw = 0.0f;
            o.half_w = o.half_l = 0.25f;
            obs.push_back(o);
        }
    }
}

// ---------------------------------------------------------------------------------------------------
// WHAT THE GAME DRAWS ITSELF
// ---------------------------------------------------------------------------------------------------
void VulkanEngine::works_place() {
    if (!works_ || !works_->sim) return;
    WorksState& W = *works_;
    const glm::mat4 away = glm::translate(glm::mat4(1.0f), kAway);
    if (!W.parts_made) {
        W.parts_made = true;
        if (jeep_all_.empty()) return;
        // what a team draws, each thing's groups once
        struct Thing { const char* file; int copies; };
        const Thing things[] = { { "assets/works/roller_front.mesh", 1 }, { "assets/works/roller_rear.mesh", 1 }, { "assets/works/roller_drum.mesh", 2 }, { "assets/works/beaconbar.mesh", 1 },
                                 { "assets/works/conestack.mesh", 1 }, { "assets/works/cone.mesh", W_::kCones + W_::kCrew }, { "assets/works/rake.mesh", 1 }, { "assets/works/shovel.mesh", 1 },
                                 { "assets/works/patchheap.mesh", 1 } };
        std::vector<CastleMeshGpu> made;
        std::vector<glm::vec3> lo, hi;
        std::vector<int> beacon;
        struct Span { size_t at, n; };
        std::vector<Span> span;
        for (const Thing& th : things) {
            std::vector<game::MeshGroup> g = game::load_mesh_groups(th.file);
            if (g.empty()) { log::warnf("[works] %s missing (blender -b --python tools/works/make_roller.py) - the teams' roller, cones and tools are not drawn", th.file); return; }
            span.push_back({ made.size(), g.size() });
            for (auto& m : g) {
                dress(m.mesh, m.name);
                made.push_back(make_mesh_part(m.mesh));
                lo.push_back(m.mesh.bmin); hi.push_back(m.mesh.bmax);
                beacon.push_back(m.name == "s_beacon_r" ? 2 : m.name.rfind("s_beacon", 0) == 0 ? 1 : 0);
                if (beacon.back()) W.beacon_on = made.back().emissive;
            }
        }
        build_mesh_part_blas(made);
        for (auto& g : made) jeep_owned_.push_back(g);
        // a team's parts: each thing's groups, as many times as it is there
        W.inst.clear(); W.lo.clear(); W.hi.clear(); W.beacons.clear();
        std::vector<size_t> src;
        for (size_t k = 0; k < sizeof(things) / sizeof(things[0]); ++k)
            for (int c = 0; c < things[k].copies; ++c) {
                W.inst.push_back({ src.size(), span[k].n });
                for (size_t p = 0; p < span[k].n; ++p) {
                    if (beacon[span[k].at + p]) W.beacons.push_back({ src.size(), beacon[span[k].at + p] });
                    src.push_back(span[k].at + p); W.lo.push_back(lo[span[k].at + p]); W.hi.push_back(hi[span[k].at + p]);
                }
            }
        W.per_team = src.size();
        W.first = jeep_draw_.size();
        for (int t = 0; t < W_::kTeams; ++t)
            for (size_t p = 0; p < W.per_team; ++p) { CastleMeshGpu g = made[src[p]]; g.xf = g.xf_prev = away; g.bmin = g.bmax = kAway; jeep_draw_.push_back(g); }
        W.drum_spin.assign(size_t(W_::kTeams), 0.0f);
        log::infof("[works] the teams' own parts: %zu a team (the roller's halves and drums, a light bar, cones, tools, the fill), %d teams", W.per_team, int(W_::kTeams));
    }
    if (W.first == 0 || W.per_team == 0 || int(W.inst.size()) < kInstN) return;
    const bool home = globe::current().home;
    const glm::vec3 eye = player_.eye_position();
    const float dt = std::max(g_dt, 1e-4f);
    const double now = g_now;
    for (int t = 0; t < W_::kTeams; ++t) {
        CastleMeshGpu* g0 = &jeep_draw_[W.first + size_t(t) * W.per_team];
        auto set = [&](int what, const glm::mat4& X) {
            const WorksState::Inst& in = W.inst[size_t(what)];
            for (size_t p = 0; p < in.n; ++p) {
                CastleMeshGpu& g = g0[in.at + p];
                const bool jump = glm::distance(glm::vec3(g.xf[3]), glm::vec3(X[3])) > 3.0f;
                g.xf_prev = jump ? X : g.xf;
                g.xf = X;
                if (X == away) { g.bmin = g.bmax = kAway; continue; }
                glm::vec3 lo(1e9f), hi(-1e9f);
                const glm::vec3 a = W.lo[in.at + p], b = W.hi[in.at + p];
                for (int c = 0; c < 8; ++c) {
                    const glm::vec3 w = glm::vec3(X * glm::vec4((c & 1) ? b.x : a.x, (c & 2) ? b.y : a.y, (c & 4) ? b.z : a.z, 1.0f));
                    lo = glm::min(lo, w); hi = glm::max(hi, w);
                }
                g.bmin = lo; g.bmax = hi;
            }
        };
        const bool have = home && size_t(t) < W.units.size();
        const W_::Unit* u = have ? &W.units[size_t(t)] : nullptr;
        const bool near_any = u && (glm::distance(u->car[W_::Roller].pos, eye) < 900.0f || glm::distance(u->car[W_::Van].pos, eye) < 900.0f || glm::distance(u->hole, eye) < 900.0f);
        if (!near_any) { for (int k = 0; k < kInstN; ++k) set(k, away); continue; }
        // ---- the roller (2026-12-05: none while a player has it - it is a players' car then, jeep.cpp)
        if (u->car[W_::Roller].gone) { set(kFront, away); set(kRear, away); set(kDrum0, away); set(kDrum1, away); }
        else {
            const W_::Car& c = u->car[W_::Roller];
            const glm::vec3 f(std::sin(c.yaw), 0.0f, -std::cos(c.yaw));
            glm::mat4 fr, rr;
            roller_frames(c, people_ground(c.pos.x + f.x * kAxle, c.pos.z + f.z * kAxle), people_ground(c.pos.x - f.x * kAxle, c.pos.z - f.z * kAxle), fr, rr);
            float& spin = W.drum_spin[size_t(t)];
            spin = std::remainder(spin - c.speed / kDrumR * dt, 6.2831853f);
            const glm::mat4 S = glm::rotate(glm::mat4(1.0f), spin, glm::vec3(1.0f, 0.0f, 0.0f));
            set(kFront, fr); set(kRear, rr);
            set(kDrum0, fr * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, kDrumR, -kAxle)) * S);
            set(kDrum1, rr * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, kDrumR, kAxle)) * S);
        }
        // ---- on the pickup: the light bar on its roof, the cones and tools in its bed (the model lent to its view)
        {
            const JeepState* J = nullptr;
            const int view = int(W.view0) + t * kViewsPerTeam + 1;
            for (const NpcCar& nc : npc_cars_) if (nc.agent == view && nc.car && nc.car->posed) { J = nc.car; break; }
            if (J) {
                // (the roof: over the driver's seat, as high as the body's boxes go; the bed: behind the rear axle's line)
                float top = 1.6f;
                for (const auto& b : J->boxes) top = std::max(top, b.center.y + b.half_extents.y);
                set(kBar, J->st.body * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, top + 0.02f, J->seat.z + 0.15f)));
                const bool loaded = u->cones == 0 && u->phase != W_::Phase::Cones && u->phase != W_::Phase::Clear;
                set(kStack, loaded ? J->st.body * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.86f, J->wheel_pos[2].z + 0.25f)) : away);
            } else { set(kBar, away); set(kStack, away); }
        }
        // ---- the cones on the road
        for (int k = 0; k < W_::kCones; ++k)
            set(kCone0 + k, (u->cones & (1u << k)) ? glm::translate(glm::mat4(1.0f), glm::vec3(u->cone[k].x, people_ground(u->cone[k].x, u->cone[k].z), u->cone[k].z)) : away);
        // ---- in the crew's hands (no hand bones here: held before the chest, a tool's head on the ground when he works)
        bool rake = false, shovel = false;
        for (int k = 0; k < W_::kCrew; ++k) {
            const W_::Person& P = u->crew[k];
            const glm::vec3 f(std::sin(P.yaw), 0.0f, -std::cos(P.yaw)), r(-f.z, 0.0f, f.x);
            set(kCarry0 + k, P.shown && P.tool == 1 ? yaw_m(P.pos + f * 0.34f + glm::vec3(0.0f, 0.95f, 0.0f), P.yaw) : away);
            if (P.shown && (P.tool == 2 || P.tool == 3)) {
                // (the tool's handle runs along its +z, its head at +z: held at its middle, the head forward and down)
                const bool busy = P.pose == npc::Pose::Work;
                const float sway = busy ? 0.25f * float(std::sin(now * 2.6 + double(k))) : 0.0f;
                const float pitch = busy ? 0.72f : 1.35f;          // (radians the handle is tipped up from lying flat forward... down to the ground)
                const glm::mat4 X = glm::translate(glm::mat4(1.0f), P.pos + r * 0.28f + f * (busy ? 0.55f + sway : 0.18f) + glm::vec3(0.0f, busy ? 0.62f : 0.95f, 0.0f))
                                    * glm::rotate(glm::mat4(1.0f), -P.yaw + 3.14159265f, glm::vec3(0.0f, 1.0f, 0.0f)) * glm::rotate(glm::mat4(1.0f), busy ? pitch : -pitch, glm::vec3(1.0f, 0.0f, 0.0f));
                set(P.tool == 2 ? kRake : kShovel, X);
                (P.tool == 2 ? rake : shovel) = true;
            }
        }
        if (!rake) set(kRake, away);
        if (!shovel) set(kShovel, away);
        // ---- the loose fill in the hole: from the first of the load until it is raked level
        if (u->job != 0 && u->fill > 0.01f && u->fill < 0.999f) {
            const float rc = u->radius / 1.15f;
            const glm::vec3 p(u->hole.x, people_ground(u->hole.x, u->hole.z) - 0.1f, u->hole.z);
            set(kHeap, glm::translate(glm::mat4(1.0f), p) * glm::scale(glm::mat4(1.0f), glm::vec3(rc * 0.62f, 0.5f + 0.9f * u->fill, rc * 0.62f)));
        } else set(kHeap, away);
        // ---- the beacons: the roller's and the van's, while they are out - two flashes a second, the bar's halves in turn
        for (const auto& b : W.beacons) {
            const bool on_roller = b.first < W.inst[kBar].at;
            const bool out = on_roller ? u->car[W_::Roller].beacon : u->car[W_::Van].beacon;
            const bool lit = out && ((int(now * 4.0) + b.second) % 2 == 0);
            g0[b.first].emissive = lit ? W.beacon_on : glm::vec4(0.0f, 0.0f, 0.0f, W.beacon_on.a);
        }
    }
    // ---- THE RECOVERY TRUCKS (2026-12-05): each one's deck (assets/towtruck/bed.mesh) on its body, slid and tipped by its
    //      tilt (npc/works.h tow_bed: the same numbers that put the wreck on it), and an amber light bar on its cab's roof
    //      (assets/works/beaconbar.mesh) that flashes while it is out - on the model lent to its view
    {
        static bool tow_tried = false;
        if (!tow_tried && !jeep_all_.empty()) {
            tow_tried = true;
            std::vector<game::MeshGroup> bed = game::load_mesh_groups("assets/towtruck/bed.mesh"), bar = game::load_mesh_groups("assets/works/beaconbar.mesh");
            if (bed.empty()) log::warnf("[works] assets/towtruck/bed.mesh missing (TRUCK_TOW=1 blender -b --python tools/truck/make_truck.py) - the recovery trucks have no deck");
            else {
                std::vector<CastleMeshGpu> made;
                W.tow_lo.clear(); W.tow_hi.clear(); W.tow_beacon.clear();
                for (auto* list : { &bed, &bar })
                    for (auto& m : *list) {
                        dress(m.mesh, m.name);
                        made.push_back(make_mesh_part(m.mesh));
                        W.tow_lo.push_back(m.mesh.bmin); W.tow_hi.push_back(m.mesh.bmax);
                        W.tow_beacon.push_back(list == &bar ? (m.name == "s_beacon_r" ? 2 : m.name.rfind("s_beacon", 0) == 0 ? 1 : 0) : 0);
                        if (W.tow_beacon.back()) W.beacon_on = made.back().emissive;
                    }
                build_mesh_part_blas(made);
                for (auto& g : made) jeep_owned_.push_back(g);
                W.tow_bed_n = bed.size(); W.tow_per = made.size(); W.tow_first = jeep_draw_.size();
                for (int i = 0; i < W_::kTows + 1; ++i)      // (+ 1: the tow yard's own truck, a players' car - jeep.cpp tow_yard_truck)
                    for (size_t p = 0; p < W.tow_per; ++p) { CastleMeshGpu g = made[p]; g.xf = g.xf_prev = away; g.bmin = g.bmax = kAway; jeep_draw_.push_back(g); }
            }
        }
        for (int i = 0; W.tow_per > 0 && i < W_::kTows + 1; ++i) {
            CastleMeshGpu* g0 = &jeep_draw_[W.tow_first + size_t(i) * W.tow_per];
            const JeepState* J = nullptr;
            const W_::Tow* T = globe::current().home && size_t(i) < W.tows.size() && !W.tows[size_t(i)].car.gone ? &W.tows[size_t(i)] : nullptr;
            if (T) for (const NpcCar& nc : npc_cars_) if (nc.agent == int(W.tow_view0) + 2 * i && nc.car && nc.car->posed) { J = nc.car; break; }
            if (i == W_::kTows) { T = nullptr; J = static_cast<const JeepState*>(tow_yard_truck()); if (J && !J->posed) J = nullptr; }      // (the yard's: its deck level, its bar dark)
            glm::mat4 bedX = away, barX = away;
            if (J) {
                const W_::BedPose B = W_::tow_bed(T ? T->bed : 0.0f);
                bedX = J->st.body * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, B.tail_h, -B.tail_along)) * glm::rotate(glm::mat4(1.0f), B.slope, glm::vec3(1.0f, 0.0f, 0.0f));
                float top = 2.2f;
                for (const auto& b : J->boxes) top = std::max(top, b.center.y + b.half_extents.y);
                barX = J->st.body * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, top + 0.02f, J->seat.z + 0.15f));
            }
            for (size_t p = 0; p < W.tow_per; ++p) {
                CastleMeshGpu& g = g0[p];
                const glm::mat4 X = p < W.tow_bed_n ? bedX : barX;
                const bool jump = glm::distance(glm::vec3(g.xf[3]), glm::vec3(X[3])) > 3.0f;
                g.xf_prev = jump ? X : g.xf;
                g.xf = X;
                if (X == away) { g.bmin = g.bmax = kAway; continue; }
                glm::vec3 lo(1e9f), hi(-1e9f);
                const glm::vec3 a = W.tow_lo[p], b = W.tow_hi[p];
                for (int c = 0; c < 8; ++c) {
                    const glm::vec3 q = glm::vec3(X * glm::vec4((c & 1) ? b.x : a.x, (c & 2) ? b.y : a.y, (c & 4) ? b.z : a.z, 1.0f));
                    lo = glm::min(lo, q); hi = glm::max(hi, q);
                }
                g.bmin = lo; g.bmax = hi;
                if (W.tow_beacon[p]) {
                    const bool lit = T && T->car.beacon && ((int(now * 4.0) + W.tow_beacon[p]) % 2 == 0);
                    g.emissive = lit ? W.beacon_on : glm::vec4(0.0f, 0.0f, 0.0f, W.beacon_on.a);
                }
            }
        }
    }
    // ---- THE PATCHES of fresh asphalt: a square of dark asphalt along the road, laid on the ground as it is now -
    //      every vertex at the ground's height there, 2.5 cm proud. Made again when a patch comes, when the stored
    //      ground has changed (the hole's last depth is taken away on a worker), when the eye has moved 150 m.
    for (auto it = W.patch_retired.begin(); it != W.patch_retired.end();) {
        if (--it->first > 0) { ++it; continue; }
        destroy_mesh_parts(it->second);
        it = W.patch_retired.erase(it);
    }
    if (home && scene_desc_set_ && (W.patch_n != W.patches.size() || W.patch_rev != region_ground_rev() || glm::distance(xz(W.patch_eye), xz(eye)) > 150.0f)) {
        W.patch_n = W.patches.size(); W.patch_rev = region_ground_rev(); W.patch_eye = eye;
        if (!W.patch_gpu.empty()) { W.patch_retired.emplace_back(12, std::move(W.patch_gpu)); W.patch_gpu.clear(); ++hw_gen_; }
        std::vector<CastleMeshGpu> made;
        for (const W_::Patch& P : W.patches) {
            if (glm::distance(xz(P.pos), xz(eye)) > 700.0f) continue;
            game::LevelMesh lm;
            lm.bmin = glm::vec3(1e9f); lm.bmax = glm::vec3(-1e9f);
            constexpr int N = 22;
            std::vector<uint8_t> on(size_t((N + 1) * (N + 1)), 0);       // (a vertex on the road's asphalt: the patch is cut where the asphalt ends)
            const float h = P.radius / 1.15f * 1.08f;
            const glm::vec2 a(std::sin(P.yaw), -std::cos(P.yaw)), r(-a.y, a.x);
            for (int j = 0; j <= N; ++j)
                for (int i = 0; i <= N; ++i) {
                    const float su = float(i) / float(N) * 2.0f - 1.0f, sv = float(j) / float(N) * 2.0f - 1.0f;
                    const glm::vec2 q = xz(P.pos) + r * (su * h) + a * (sv * h);
                    const glm::vec3 p(q.x, people_ground(q.x, q.y) + 0.03f, q.y);
                    on[size_t(j * (N + 1) + i)] = world_highway_distance(q.x, q.y) < highway::kPaved - 0.15f ? 1 : 0;
                    lm.verts.push_back({ p, glm::vec3(0.0f, 1.0f, 0.0f), p.x * 0.5f, p.z * 0.5f });
                    lm.bmin = glm::min(lm.bmin, p); lm.bmax = glm::max(lm.bmax, p);
                }
            for (int j = 0; j < N; ++j)
                for (int i = 0; i < N; ++i) {
                    const uint32_t v0 = uint32_t(j * (N + 1) + i), v1 = v0 + 1, v2 = v0 + uint32_t(N + 1), v3 = v2 + 1;
                    if (!(on[v0] && on[v1] && on[v2] && on[v3])) continue;
                    lm.idx.insert(lm.idx.end(), { v0, v2, v1, v1, v2, v3, v0, v1, v2, v1, v3, v2 });      // (both windings: whichever faces up is drawn)
                }
            lm.tex_albedo = lm.tex_normal = 24; lm.tint = glm::vec3(0.15f, 0.15f, 0.16f); lm.fallback = lm.tint * 0.5f; lm.relief = 0.0f;
            if (lm.idx.empty()) continue;
            made.push_back(make_mesh_part(lm));
        }
        if (!made.empty()) { build_mesh_part_blas(made); W.patch_gpu = std::move(made); ++hw_gen_; }
    }
}

}  // namespace vibe
