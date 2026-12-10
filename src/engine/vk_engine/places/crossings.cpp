// PEDESTRIAN CROSSINGS in the game (2026-12-10; the controller: npc/crossing.h, stepped by the server module with the
// lights - server::Server::step_lights). Here: every `mark crossing` of the places' sidecars (engine/place_marks.h)
// becomes a crossing of srv_world().crossings - the shopping centre's (its two junctions' zebras obey the lights:
// places/signals.cpp), its car park's, the bus stop's over the coast road, the airfield's two -, the bars before the
// zebras as things that stand on the road, the log, and what the navigation asks (a zebra is no road to a walker).
// VIBE_NO_CROSSINGS=1: none (nobody waits at a kerb, no car is held for a walker).
// VIBE_LOG_CROSSINGS=1: every 30 s a line per crossing that was used (walked over, cars held, the longest waits).
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/server_world.h"
#include "engine/place_marks.h"
#include "engine/place_package.h"
#include "engine/resource.h"
#include "engine/world_places.h"
#include "engine/airfield.h"
#include "engine/mall_park.h"
#include "engine/log.h"
#include "npc/crossing.h"
#include "npc/npc.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace vibe {

// The marks of a place's sidecar, carried to `base` (the place's origin in the world).
std::vector<place_marks::Mark> place_marks_read(const char* uri, glm::vec3 base) {
    std::vector<place_marks::Mark> out;
    const std::string path = res::resolve(uri);
    if (path.empty()) return out;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    std::string text; char buf[65536]; size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    std::fclose(f);
    return place_marks::parse(text, base);
}

namespace {
struct CrossWorld { bool tried = false; float t_report = 0.0f; std::vector<glm::vec4> rects; };      // (rects: x, z, reach, index - a quick reject for crossing_at)
CrossWorld& CW() { static CrossWorld c; return c; }
}  // namespace

// Once the places and the lights are there (signals_tick): every crossing of the world.
void crossings_setup() {
    CrossWorld& W = CW();
    if (W.tried) return;
    W.tried = true;
    if (std::getenv("VIBE_NO_CROSSINGS")) return;      // VIBE_NO_CROSSINGS=1: no crossing is controlled - nobody waits at a kerb, no car is held for a walker
    npc::Crossings& X = srv_world().crossings;
    const npc::TrafficCentre& centre = srv_world().centre;
    auto junction_of = [&](const std::string& name) {
        const std::string want = name == "main" ? "mall-main" : name == "east" ? "mall-east" : "";
        if (want.empty()) return -1;
        for (size_t j = 0; j < centre.junctions().size(); ++j) if (centre.junctions()[j].name == want) return int(j);
        return -1;
    };
    struct Src { const char* id; const char* uri; glm::vec3 fallback; };
    const Src srcs[] = {
        { "mall", "pkg:mall/mall.col", glm::vec3(0.0f) },
        { "airfield", "pkg:airfield/airfield.col", glm::vec3(airfield::kOriginX, airfield::kLevel, airfield::kOriginZ) },
    };
    for (const Src& s : srcs) {
        if (std::getenv("VIBE_NO_PLACE_PACKAGES") || place_package::hook_names(std::getenv("VIBE_NO_PLACE"), s.id)) continue;
        const glm::vec3 base = places::home().origin(s.id, s.fallback);
        if (base == glm::vec3(0.0f)) continue;
        const std::vector<place_marks::Mark> marks = place_marks_read(s.uri, base);
        for (const place_marks::Mark& m : marks) {
            if (m.kind != "crossing") continue;
            npc::CrossingDef d;
            d.name = m.name; d.c = m.p; d.walk = m.fwd(); d.across = m.a; d.width = m.b; d.refuge = m.refuge;
            d.junction = junction_of(m.name);
            // (its painted stop lines, where the place marks them under the crossing's name: the bus stop's)
            const glm::vec2 road(d.walk.y, -d.walk.x);
            for (const place_marks::Mark& l : marks) {
                if (l.kind != "stopline" || l.name != m.name || d.junction >= 0) continue;
                const float al = glm::dot(glm::vec2(l.p.x - m.p.x, l.p.z - m.p.z), road), h = glm::dot(l.fwd(), road);
                if (std::abs(al) < d.width * 0.5f || std::abs(al) > 12.0f) continue;
                d.line[h > 0.0f ? 0 : 1] = std::abs(al);
            }
            const int i = X.add(d);
            W.rects.push_back(glm::vec4(d.c.x, d.c.z, 0.5f * (d.across + d.width) + 1.0f, float(i)));
            log::infof("[crossing] %s:%s at (%.1f, %.1f, %.1f): %.1f m over the road, %.1f m wide%s%s", s.id, d.name.c_str(), double(d.c.x), double(d.c.y), double(d.c.z), double(d.across), double(d.width),
                       d.junction >= 0 ? ", with the junction's lights" : ", a zebra", d.refuge ? ", an island in its middle" : "");
        }
    }
    log::infof("[crossing] %d crossings", X.count());
}

// (signals_obstacles) the bars that are down before the zebras, as things that stand on the road
void crossings_obstacles(std::vector<npc::Obstacle>& obs) {
    const std::vector<npc::CrossingBar>& B = srv_world().crossings.bars();
    for (size_t k = 0; k < B.size(); ++k) {
        if (!B[k].down) continue;
        npc::Obstacle o;
        o.id = server::kCrossBarObstacle + uint32_t(k); o.pos = B[k].pos; o.yaw = B[k].yaw; o.half_w = B[k].half_w; o.half_l = 0.35f;
        obs.push_back(o);
    }
}

// (signals_space) the log
void crossings_report(float dt) {
    CrossWorld& W = CW();
    npc::Crossings& X = srv_world().crossings;
    if (X.count() == 0) return;
    static const bool lg = std::getenv("VIBE_LOG_CROSSINGS") != nullptr;      // VIBE_LOG_CROSSINGS=1: every 30 s a line per crossing that was used - walked over, cars held, the longest waits, stuck
    W.t_report += dt;
    if (W.t_report < 30.0f) return;
    const std::string r = X.report(W.t_report);
    W.t_report = 0.0f;
    if (!lg) return;
    size_t a = 0;
    while (a < r.size()) { size_t e = r.find('\n', a); if (e == std::string::npos) e = r.size(); log::infof("[crossing] %s", r.substr(a, e - a).c_str()); a = e + 1; }
}

// Is (x, z) on a zebra? (nav_glue.cpp: a road's asphalt there is no road area to a walker - paths route over zebras)
bool crossing_at(float x, float z) {
    const CrossWorld& W = CW();
    for (const glm::vec4& r : W.rects) {
        if (std::abs(x - r.x) > r.z || std::abs(z - r.y) > r.z) continue;
        const npc::CrossingDef& d = srv_world().crossings.def(int(r.w));
        const glm::vec2 rel(x - d.c.x, z - d.c.z), road(d.walk.y, -d.walk.x);
        if (std::abs(glm::dot(rel, d.walk)) < d.across * 0.5f + 1.0f && std::abs(glm::dot(rel, road)) < d.width * 0.5f + 0.3f) return true;
    }
    return false;
}

// THE WAY FROM THE SHOPPING CENTRE'S BUS STOP TO ITS DOORS (npc::World::set_bus_routes): from beside each of the two
// stops - the one on the road's far side first over the stop's zebra - east along the coast road's pavement to the main
// entrance, down the entrance road's west pavement, over the zebra before the gate, along the car park's marked
// walkway (a zebra over the ring road, every aisle and the road before the front) and over the plaza to the doors.
// The pavements are read from the place's sidecar, where the script laid them: its rows of square boxes.
std::vector<std::vector<glm::vec3>> mall_bus_routes() {
    std::vector<std::vector<glm::vec3>> out;
    const glm::vec3 O = places::home().origin("mall", glm::vec3(0.0f));
    const std::string path = res::resolve("pkg:mall/mall.col");
    if (O == glm::vec3(0.0f) || path.empty()) return out;
    const std::vector<place_marks::Mark> marks = place_marks_read("pkg:mall/mall.col", O);
    const place_marks::Mark* zb = place_marks::find(marks, "crossing", "coast:busstop");
    const place_marks::Mark* zg = place_marks::find(marks, "crossing", "main:gate");
    if (!zb || !zg) return out;
    std::vector<glm::vec3> coast, west;      // (the coast road's pavement: boxes 2.5 m square; the entrance road's: two rows of 1.24 m)
    if (FILE* f = std::fopen(path.c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof(line), f)) {
            glm::vec3 a, b;
            if (std::sscanf(line, "box %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) != 6) continue;
            const glm::vec3 s = glm::abs(b - a), c = 0.5f * (a + b);
            if (s.y < 0.7f || s.y > 0.9f || std::abs(s.x - s.z) > 0.05f) continue;
            const glm::vec3 top(O.x + c.x, O.y + std::max(a.y, b.y), O.z + c.z);
            if (s.x > 2.3f && s.x < 2.7f && c.x < -93.0f) coast.push_back(top);
            else if (s.x > 1.0f && s.x < 1.5f && c.z < -81.0f && c.x < zg->p.x - O.x - (zg->p.z - O.z - c.z) * 0.39f) west.push_back(top);      // (west of the entrance road's middle, which runs north-west from the gate)
        }
        std::fclose(f);
    }
    if (coast.size() < 8 || west.size() < 8) { log::warnf("[crossing] the shopping centre's pavements were not found in its sidecar (%zu, %zu boxes) - the bus's riders walk straight", coast.size(), west.size()); return out; }
    std::sort(coast.begin(), coast.end(), [](const glm::vec3& a, const glm::vec3& b) { return a.x < b.x; });      // west to east
    std::sort(west.begin(), west.end(), [](const glm::vec3& a, const glm::vec3& b) { return a.z < b.z; });        // from the coast road down to the gate
    auto thin = [](const std::vector<glm::vec3>& in, size_t group, float step) {      // (the mean of each `group` boxes, then a point every `step` m)
        std::vector<glm::vec3> m, o;
        for (size_t i = 0; i + group <= in.size(); i += group) { glm::vec3 s(0.0f); for (size_t k = 0; k < group; ++k) s += in[i + k]; m.push_back(s / float(group)); }
        for (const glm::vec3& p : m) if (o.empty() || glm::distance(o.back(), p) >= step) o.push_back(p);
        if (!m.empty() && glm::distance(o.back(), m.back()) > 0.5f) o.push_back(m.back());
        return o;
    };
    const glm::vec2 zw = zb->fwd(), zc(zb->p.x, zb->p.z);
    // the zebra's end on the pavement's side, and the pavement from there east
    const glm::vec2 e0 = zc + zw * (zb->a * 0.5f + 1.2f), e1 = zc - zw * (zb->a * 0.5f + 1.2f);
    auto dmin = [&](glm::vec2 q) { float d = 1e9f; for (const glm::vec3& p : coast) d = std::min(d, glm::distance(q, glm::vec2(p.x, p.z))); return d; };
    const bool e0_near = dmin(e0) < dmin(e1);
    const glm::vec2 ze_near = e0_near ? e0 : e1, ze_far = e0_near ? e1 : e0;
    std::vector<glm::vec3> trunk;
    for (const glm::vec3& p : thin(coast, 1, 5.0f)) if (p.x > ze_near.x - 1.0f) trunk.push_back(p);
    for (const glm::vec3& p : thin(west, 2, 4.0f)) trunk.push_back(p);
    while (trunk.size() > 2 && trunk.back().z > zg->p.z - 0.5f) trunk.pop_back();      // (down to the zebra before the gate, not past it)
    {
        namespace mp = mall_park;
        const glm::vec2 gw = zg->fwd(), gc(zg->p.x, zg->p.z);
        glm::vec2 ga = gc + gw * (zg->a * 0.5f + 1.3f), gb = gc - gw * (zg->a * 0.5f + 1.3f);
        if (ga.x > gb.x) std::swap(ga, gb);                                               // (ga: its west end)
        auto P = [&](float x, float z) { return glm::vec3(O.x + x, O.y + (z > -7.0f ? mp::kPlaza : mp::kTop), O.z + z); };
        trunk.push_back(glm::vec3(ga.x, zg->p.y, ga.y)); trunk.push_back(glm::vec3(gb.x, zg->p.y, gb.y));
        trunk.push_back(P(mp::kWalkX, -82.0f));
        for (float z = -78.0f; z < -4.5f; z += 6.0f) trunk.push_back(P(mp::kWalkX, z));
        trunk.push_back(P(mp::kWalkX + 1.5f, -3.5f));
        for (float x = mp::kWalkX + 8.0f; x < -4.0f; x += 8.0f) trunk.push_back(P(x, -3.5f));
        trunk.push_back(P(0.0f, -1.0f)); trunk.push_back(P(0.0f, 4.0f)); trunk.push_back(P(0.0f, 9.0f));
    }
    // from the stop on the pavement's side: straight on to it; from the other: over the zebra first
    std::vector<glm::vec3> a, b;
    for (const place_marks::Mark& m : marks) {
        if (m.kind != "busstop") continue;
        const glm::vec2 k(m.p.x, m.p.z);
        const bool far_side = glm::distance(k, ze_far) < glm::distance(k, ze_near);
        std::vector<glm::vec3>& r = far_side ? b : a;
        if (!r.empty()) continue;
        // (beside the stop: behind its kerb, toward the zebra)
        const glm::vec2 back = glm::vec2(-m.fwd().y, m.fwd().x);
        const glm::vec2 s0 = k + back * 2.6f;
        r.push_back(glm::vec3(s0.x, m.p.y, s0.y));
        if (far_side) { r.push_back(glm::vec3(ze_far.x, zb->p.y, ze_far.y)); r.push_back(glm::vec3(ze_near.x, zb->p.y, ze_near.y)); }
        r.insert(r.end(), trunk.begin(), trunk.end());
    }
    if (!a.empty()) out.push_back(a);
    if (!b.empty()) out.push_back(b);
    float len = 0.0f; for (size_t i = 1; i < trunk.size(); ++i) len += glm::distance(trunk[i], trunk[i - 1]);
    log::infof("[crossing] the shopping centre's bus stop: %zu ways to the doors, %.0f m of pavement, zebras and walkway (%zu + %zu pavement boxes read)", out.size(), double(len), coast.size(), west.size());
    return out;
}

}  // namespace vibe
