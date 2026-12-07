// GATES THAT WORK (2026-12-02, the owner: "make gates at entrances really working. Car approaches, gate
// opens, gate closes. Real check of a car. At the airbase we need a futuristic scanner, and 2 gates, so the
// car needs to wait in a scanning area").
//
//   THE RULES    npc/gate.h: one barrier is one boom across one lane - down until a vehicle stands before
//                it, a check, up, down behind it. A lock is two of them with a bay between.
//   WHERE        the tower's car park (signals.cpp places its gate: a ticket boom each way - quick, and it
//                stays up for the next car that waits), the launch site (rocket.cpp place_parking: its
//                guards look every car over), the airbase (the booms on its island, and before them THE
//                SCANNER: a first boom, a bay under an arch, the second boom - one car at a time stands
//                between two booms that are down while a plane of light runs along it).
//   THE MODELS   tools/signal/make_gate.py -> assets/signal: boom*.mesh (hinged at its origin, lying along
//                the mesh's +z), gate_lamp_r/g.mesh, scanner.mesh, scan_ring.mesh, scan_red/green.mesh.
//   WHO STOPS    as at a red light (signals.cpp): a boom that is down is a bar on its lane - an
//                npc::Obstacle for the traffic and the commuters, a box in the one space of all vehicles for
//                the rest. It is laid only where nothing stands. Players are not held by it; the boom rises
//                for their car as for any other (they are in the same space).
// VIBE_NO_GATES=1: no booms (the gates stand open, as before). VIBE_LOG_GATES=1: every change.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/server_world.h"
#include "engine/airfield.h"
#include "engine/highway.h"
#include "engine/power_station.h"
#include "engine/log.h"
#include "npc/gate.h"
#include "npc/npc.h"
#include "npc/vehicle_space.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace vibe {

void dress_group(game::LevelMesh& m, const std::string& name);       // rocket.cpp: a model part's material

glm::vec3 places_origin_power();      // (npc_world.cpp: where the power station's model stands - the level's file)

namespace {
struct Bar {
    npc::GateBarrier g;
    const char* name = "";
    glm::mat4 hinge{1.0f};       // the boom's hinge: the boom lies along its +z, and rises about its x
    glm::vec3 bar{0.0f};         // the bar on the lane while it is down
    float     yaw = 0.0f;
    bool      barred = false;
    int       last = -1;
};
struct Scan { int first = -1, second = -1; glm::mat4 at{1.0f}; size_t parts = 0; };      // parts: ring, red, green
struct Gates {
    bool tower = false, site = false, field = false, power = false;
    std::vector<Bar> bars;       // bar k's parts: gate_parts_[3k] the boom, [3k+1] the red lamp, [3k+2] the green one
    std::vector<Scan> scans;
};
Gates& GS() { static Gates g; return g; }
bool gates_off() { static const bool off = std::getenv("VIBE_NO_GATES") != nullptr; return off; }
}  // namespace
// VIBE_NO_STAFF_LANE=1: the airbase without its staff lane's boom and its commuters' lane (the model stays): the gate as before.
bool airfield_staff_lane_off() { static const bool off = std::getenv("VIBE_NO_STAFF_LANE") != nullptr; return off; }
namespace {
uint32_t gbar_key(size_t k) { return npc::vs_key(npc::VSys::None, 0xFFE000u + uint32_t(k)); }
}  // namespace

// Once the places stand: their barriers. (Called every step until all three are there.)
void VulkanEngine::gates_setup() {
    Gates& G = GS();
    if (gates_off() || (G.tower && G.site && G.field && G.power) || !globe::current().home) return;
    auto load = [&](const char* file) {
        std::vector<CastleMeshGpu> out;
        for (auto& g : game::load_mesh_groups(file)) {
            dress_group(g.mesh, g.name);
            std::vector<CastleMeshGpu> one{ make_mesh_part(g.mesh) };
            build_mesh_part_blas(one);
            out.push_back(one[0]);
        }
        if (out.empty()) log::warnf("[gates] %s missing (blender -b --python tools/signal/make_gate.py)", file);
        return out;
    };
    auto placed = [](std::vector<CastleMeshGpu> parts, const glm::mat4& M, float r) {
        const glm::vec3 o(M[3]);
        for (CastleMeshGpu& g : parts) { g.xf = g.xf_prev = M; g.bmin = o - glm::vec3(r, 2.0f, r); g.bmax = o + glm::vec3(r, 8.0f, r); }
        return parts;
    };
    // one barrier: its lane (at, dir, half width), its hinge, where its lamp stands, its boom's model
    auto add = [&](const char* name, npc::GateBarrier g, const glm::mat4& hinge, glm::vec3 lamp, const char* boom) {
        Bar b; b.g = g; b.name = name; b.hinge = hinge;
        const glm::vec2 r(-g.dir.y, g.dir.x), bp = g.at + r * 0.3f;
        b.bar = glm::vec3(bp.x, people_ground(bp.x, bp.y), bp.y);
        b.yaw = std::atan2(g.dir.x, -g.dir.y);
        G.bars.push_back(b);
        srv_world().gates.push_back({ g, name, b.bar, b.yaw, false });      // (the same list, for the server module: boom k is boom k)
        gate_parts_.push_back(placed(load(boom), hinge, 8.0f));
        const glm::mat4 L = glm::translate(glm::mat4(1.0f), lamp);
        gate_parts_.push_back(placed(load("assets/signal/gate_lamp_r.mesh"), L, 2.0f));
        gate_parts_.push_back(placed(load("assets/signal/gate_lamp_g.mesh"), L, 2.0f));
        log::infof("[gates] %s: a boom at (%.0f, %.0f), the lane driven (%.2f, %.2f), checked %.1f s", name, g.at.x, g.at.y, g.dir.x, g.dir.y, g.check_s);
        return int(G.bars.size()) - 1;
    };
    // a gate of make_gate.py (o: its origin, e: back along the road, away from the place): a boom each way, 3.9 m out
    auto pair = [&](const char* in_name, const char* out_name, glm::vec3 o, glm::vec2 e, float check, bool tailgate) {
        const glm::vec3 ex(e.x, 0.0f, e.y), ny(e.y, 0.0f, -e.x);
        const glm::mat4 M(glm::vec4(ex, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-ny, 0.0f), glm::vec4(o, 1.0f));
        for (float s : { 1.0f, -1.0f }) {                      // (the lane in lies on the model's +Y side)
            npc::GateBarrier g;
            g.at = glm::vec2(o.x, o.z) + e * 3.9f + glm::vec2(ny.x, ny.z) * (s * 1.6f);
            g.dir = s > 0.0f ? -e : e;
            g.half_w = 1.6f; g.check_s = check; g.tailgate = tailgate;
            glm::mat4 H = M * glm::translate(glm::mat4(1.0f), glm::vec3(3.9f, 0.95f, -s * 3.55f));
            if (s < 0.0f) H = H * glm::rotate(glm::mat4(1.0f), kPi, glm::vec3(0.0f, 1.0f, 0.0f));
            add(s > 0.0f ? in_name : out_name, g, H, glm::vec3(M * glm::vec4(3.9f, 1.14f, -s * 3.85f, 1.0f)), "assets/signal/boom.mesh");
        }
    };
    if (!G.tower && tower_gate_ != glm::vec3(0.0f)) {
        G.tower = true;
        pair("the car park, in", "the car park, out", tower_gate_, tower_gate_dir_, 0.8f, true);
    }
    if (!G.site && launch_gate_ != glm::vec3(0.0f)) {
        G.site = true;
        pair("the launch site, in", "the launch site, out", launch_gate_, glm::vec2(1.0f, 0.0f), 3.0f, false);
    }
    if (!G.power) {
        // THE POWER STATION (tools/power/make_station.py gate_complex: the lock between its two fences; engine/
        // power_station.h): a boom each way on the inner fence's line, under the canopy by the gatehouse. Its
        // guards look every vehicle over - five seconds - and nobody follows another through.
        G.power = true;
        if (highway::power_road_line() >= 0 && !std::getenv("VIBE_NO_POWER")) {
            const glm::vec3 base = places_origin_power();
            const float gx = power_station::kRoadX, gz = power_station::kGateZ - 3.9f;
            pair("the power station, in", "the power station, out", glm::vec3(gx, base.y + power_station::kSlabTop + 0.03f, gz), glm::vec2(0.0f, 1.0f), 5.0f, false);
        }
    }
    if (!G.field) {
        bool mouth = false;
        for (const highway::Junction& J : highway::junctions()) mouth = mouth || (J.on && J.kind == highway::Junction::kMouth && J.tag == highway::Junction::kTagAirfield);
        if (!mouth) return;
        G.field = true;
        // THE AIRBASE (tools/airfield/make_airfield.py gate(): the island between the lanes at x 1440 .. 1452, a
        // post for each lane's boom on it at x 1447 (in, the north lane) and 1448 (out); the road z -436 .. -424).
        // THE SCANNER stands before the fence: its middle at x 1455.5, the first boom at x 1463.
        const float y = people_ground(1455.5f, -432.5f);
        const glm::mat4 I(1.0f);
        npc::GateBarrier a, b, o;
        a.at = glm::vec2(1463.0f, -432.5f); a.dir = glm::vec2(-1.0f, 0.0f); a.half_w = 2.9f; a.check_s = 1.2f; a.need_clear = true; a.beyond = 15.5f;
        b.at = glm::vec2(1447.0f, -432.5f); b.dir = glm::vec2(-1.0f, 0.0f); b.half_w = 2.9f; b.check_s = 5.0f;
        o.at = glm::vec2(1448.0f, -427.5f); o.dir = glm::vec2(1.0f, 0.0f);  o.half_w = 2.9f; o.check_s = npc::kGateOutCheckS; o.tailgate = true;      // (the way out: npc/gate.h kGateOutCheckS)
        const int ia = add("the airbase's scanner, first boom", a, glm::translate(I, glm::vec3(1463.0f, y + 0.95f, -436.3f)), glm::vec3(1463.0f, y + 1.14f, -436.6f), "assets/signal/boom_long.mesh");
        const int ib = add("the airbase's scanner, second boom", b, glm::rotate(glm::translate(I, glm::vec3(1447.0f, y + 1.05f, -430.0f)), kPi, glm::vec3(0.0f, 1.0f, 0.0f)), glm::vec3(1447.0f, y + 1.2f, -430.0f), "assets/signal/boom_mid.mesh");
        add("the airbase, out", o, glm::translate(I, glm::vec3(1448.0f, y + 1.05f, -430.0f)), glm::vec3(1448.0f, y + 1.2f, -430.0f), "assets/signal/boom_mid.mesh");
        G.bars[size_t(ia)].g.after = ib; G.bars[size_t(ib)].g.after = ia;
        srv_world().gates[size_t(ia)].g.after = ib; srv_world().gates[size_t(ib)].g.after = ia;
        Scan sc; sc.first = ia; sc.second = ib;
        const glm::vec3 so(1455.5f, y, -430.0f);
        sc.at = glm::translate(I, so);
        for (CastleMeshGpu& g : placed(load("assets/signal/scanner.mesh"), sc.at, 16.0f)) sig_dress_.push_back(g);
        sc.parts = gate_parts_.size();
        gate_parts_.push_back(placed(load("assets/signal/scan_ring.mesh"), sc.at, 16.0f));
        gate_parts_.push_back(placed(load("assets/signal/scan_red.mesh"), sc.at, 16.0f));
        gate_parts_.push_back(placed(load("assets/signal/scan_green.mesh"), sc.at, 16.0f));
        G.scans.push_back(sc);
        // (solid: the arch's legs, the masts, the first boom's housing - the model's +Y is north: z = -430 - Y)
        auto solid = [&](float x0, float y0, float x1, float y1, float h) {
            world_.aabbs.push_back({ glm::vec3(so.x + x0, y - 0.4f, so.z - y1), glm::vec3(so.x + x1, y + h, so.z - y0) });
        };
        for (float s : { 1.0f, -1.0f }) solid(-0.5f, std::min(s * 6.5f, s * 7.3f), 0.5f, std::max(s * 6.5f, s * 7.3f), 5.6f);
        for (float x : { -5.6f, -2.8f, 2.8f, 5.6f }) solid(x - 0.14f, 6.25f, x + 0.14f, 6.55f, 3.5f);
        for (float x : { -4.2f, 0.0f, 4.2f }) solid(x - 0.12f, -0.15f, x + 0.12f, 0.15f, 1.1f);
        solid(7.28f, 6.38f, 7.72f, 6.82f, 1.1f);
        // THE STAFF LANE (2026-12-07, the third round of "the entrance to the airfield is causing major traffic jams":
        // the scanner lets one car in every 14 - 20 s and its queue ran back into the coast road's junction). A second
        // lane in, north of the road (make_airfield.py staff_lane, engine/airfield.h kStaffLane*): its own booth on the
        // island and its own boom, a badge check of a few seconds - the commuters who live at the airfield take it
        // (npc_world.cpp); the scanner stays for everybody else. No lock: one boom, nobody follows another through.
        if (!airfield_staff_lane_off()) {
            const float sy = people_ground(airfield::kStaffBoomX, airfield::kStaffLaneZ);
            npc::GateBarrier s;
            s.at = glm::vec2(airfield::kStaffBoomX, airfield::kStaffLaneZ); s.dir = glm::vec2(-1.0f, 0.0f);
            s.half_w = airfield::kStaffLaneHalfW; s.check_s = airfield::kStaffCheckS;
            add("the airbase's staff lane", s, glm::rotate(glm::translate(I, glm::vec3(airfield::kStaffBoomX, sy + 0.95f, airfield::kStaffHingeZ)), kPi, glm::vec3(0.0f, 1.0f, 0.0f)),
                glm::vec3(airfield::kStaffBoomX, sy + 1.14f, airfield::kStaffHingeZ + 0.3f), "assets/signal/boom_staff.mesh");
        }
    }
}

// (signals_space) every barrier's step, its boom, its bar
void VulkanEngine::gates_space(npc::VehicleSpace& V, float dt) {
    gates_setup();
    Gates& G = GS();
    static const bool lg = std::getenv("VIBE_LOG_GATES") != nullptr;
    // (2026-12-03) THE SERVER MODULE decides the booms (server::Server::step_gates: what each one sees, the
    // locks, its bar on the lane); here they are shown. dt < 0: a client's call - nothing is stepped, the
    // booms are as the host told (server::show).
    (void)V;
    server::World& W = srv_world();
    if (dt >= 0.0f) srv().step_gates(dt);
    {
        std::istringstream ls(srv().take_log());
        for (std::string line; std::getline(ls, line);) if (lg) log::infof("%s", line.c_str());
    }
    for (size_t k = 0; k < G.bars.size(); ++k) {
        Bar& b = G.bars[k];
        if (k < W.gates.size()) { b.g = W.gates[k].g; b.barred = W.gates[k].barred; }
        b.last = int(b.g.st);
        // the boom: 84 degrees up, eased at both ends
        const float u = b.g.up * b.g.up * (3.0f - 2.0f * b.g.up);
        const glm::mat4 M = b.hinge * glm::rotate(glm::mat4(1.0f), -glm::radians(84.0f) * u, glm::vec3(1.0f, 0.0f, 0.0f));
        if (3 * k < gate_parts_.size()) for (CastleMeshGpu& p : gate_parts_[3 * k]) { p.xf_prev = p.xf; p.xf = M; }
    }
    // the scanner's plane of light: along the car and back, twice, while the second boom checks it
    for (const Scan& sc : G.scans) {
        const npc::GateBarrier& g = G.bars[size_t(sc.second)].g;
        const float ph = g.st == npc::GateBarrier::Check ? glm::clamp(g.t / std::max(g.check_s, 0.1f), 0.0f, 1.0f) : 0.0f;
        const float x = glm::mix(6.6f, -7.0f, 0.5f - 0.5f * std::cos(ph * 4.0f * kPi));
        const glm::mat4 M = sc.at * glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.0f, 0.0f));
        if (sc.parts < gate_parts_.size()) for (CastleMeshGpu& p : gate_parts_[sc.parts]) { p.xf_prev = p.xf; p.xf = M; }
    }
}

// (signals_obstacles) the booms that are down, as things that stand on the road
void VulkanEngine::gates_obstacles(std::vector<npc::Obstacle>& obs) const {
    const Gates& G = GS();
    for (size_t k = 0; k < G.bars.size(); ++k) {
        const Bar& b = G.bars[k];
        if (!b.barred) continue;
        npc::Obstacle o;
        o.id = 63000u + uint32_t(k); o.pos = b.bar; o.yaw = b.yaw; o.half_w = 0.6f; o.half_l = 0.3f;
        obs.push_back(o);
    }
}

void VulkanEngine::gates_parts(std::vector<const CastleMeshGpu*>& out) const {
    const Gates& G = GS();
    const glm::vec3 eye = player_.eye_position();
    for (size_t k = 0; k < G.bars.size() && 3 * k + 2 < gate_parts_.size(); ++k) {
        const Bar& b = G.bars[k];
        if (glm::distance(b.bar, eye) > 700.0f) continue;
        for (const CastleMeshGpu& g : gate_parts_[3 * k]) out.push_back(&g);
        for (const CastleMeshGpu& g : gate_parts_[3 * k + (b.g.green() ? 2 : 1)]) out.push_back(&g);
    }
    for (const Scan& sc : G.scans) {
        if (sc.parts + 2 >= gate_parts_.size() || glm::distance(glm::vec3(sc.at[3]), eye) > 900.0f) continue;
        const npc::GateBarrier& g = G.bars[size_t(sc.second)].g;
        if (g.st == npc::GateBarrier::Check) for (const CastleMeshGpu& p : gate_parts_[sc.parts]) out.push_back(&p);
        for (const CastleMeshGpu& p : gate_parts_[sc.parts + (g.green() ? 2 : 1)]) out.push_back(&p);
    }
}


// (net_audit.cpp, VIBE_LOG_NET) each boom: its state (0 down, 1 checking, 2 rising, 3 up, 4 falling) and how far up
std::string gates_audit() {
    const Gates& G = GS();
    std::string o = std::to_string(G.bars.size()) + ":";
    for (const Bar& b : G.bars) { char t[32]; std::snprintf(t, sizeof(t), " %d/%.2f", int(b.g.st), double(b.g.up)); o += t; }
    return o;
}

}  // namespace vibe
