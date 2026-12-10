// What stands beside a highway (engine/highway.h): a steel guard rail along the seaward side
// and reflector posts along the landward one - streamed.
//
// The road is cut into 300 m stretches. A stretch's objects are made from the line of the road
// when the camera comes within kLoad of it (meshes, their ray-tracing structures), at most one
// stretch a frame, and freed when the camera is kFree away - so what exists at any time is the
// kilometre or two around the player, however long the roads are. When the engine re-centres
// by whole tiles (engine/globe.h near_chart) the stretches are not made again: each part's
// transform takes the shift (CastleMeshGpu::xf). Like a site's content
// (sites.cpp) the freed parts wait a dozen frames before they are destroyed (frames in flight
// may still draw them) and nothing new is made while any wait. Home's chart only.
//
// To add another kind of roadside object: make it in build_stretch(). No colliders yet.
// What of it breaks (signs, lamps, reflector posts: 2026-12-04) is listed for roadside_break.cpp at "WHAT BREAKS".
#include "engine/vk_engine/internal.h"
#include "engine/highway.h"
#include "engine/vk_engine/lane_edge.h"
#include "engine/terrain.h"
#include "engine/globe.h"
#include "engine/road_signs.h"
#include "engine/vk_engine/sign_kit.h"
#include "engine/world_places.h"
#include "engine/prop_break.h"
#include "engine/vk_engine/roadside_props.h"
#include "engine/region_tile.h"
#include "engine/mesh_lod.h"
#include "engine/jobs.h"
#include "engine/cpu_prof.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <future>
#include <sstream>

#include <glm/gtc/matrix_transform.hpp>

namespace vibe {

// THE BUS'S PLACES on the coast road (internal.h): the two it had (kBusStopHints: the airfield's road,
// the launch pad's car park) and, since 2026-12-03, one where the mine's haul road leaves the coast road
// ("make also a busstop near exit to mining road") - 60 m along the coast road from that T, on the side of
// it where the ground beside the road lies flatter (a stop either side of the road needs both verges).
// `mine_work`: where who gets out there goes - the haul road's verge, 30 m up it.
// VIBE_NO_MINE_STOP=1: the two only.
std::vector<glm::vec2> bus_stop_hints(float wl, glm::vec3* mine_work) {
    static std::vector<glm::vec2> hints;
    static glm::vec3 work(0.0f);
    if (hints.empty()) {
        hints.assign(kBusStopHints, kBusStopHints + 2);
        // THE AIRFIELD'S STOPS AWAY FROM ITS MOUTH (2026-12-07, traced with VIBE_TRACE_CAR: the two stood 12 m either side of
        // the junction's middle - the northbound bus loaded INSIDE the junction, past its stop line, and the southbound
        // cars swung out round their bus into the middle of the road just where the left turn into the airfield waits).
        // Now the place is kAirfieldStopNorth metres north along the coast road: the northbound stop well beyond the junction,
        // the southbound one well before its stop line.
        // The people who get out walk to the gate as before.
        if (highway::ready() && !highway::line_points(0).empty()) {
            const std::vector<glm::vec3>& C = highway::line_points(0);
            size_t ci = 0; float cd = 1e30f;
            for (size_t i = 0; i < C.size(); ++i) { const float d = glm::distance(glm::vec2(C[i].x, C[i].z), kBusStopHints[0]); if (d < cd) { cd = d; ci = i; } }
            const int north = ci + 1 < C.size() && C[ci + 1].z < C[ci].z ? 1 : -1;      // (the way along the points that goes north)
            float gone = 0.0f; long i = long(ci);
            while (gone < kAirfieldStopNorth && i + north >= 0 && i + north < long(C.size())) { gone += glm::distance(glm::vec2(C[size_t(i)].x, C[size_t(i)].z), glm::vec2(C[size_t(i + north)].x, C[size_t(i + north)].z)); i += north; }
            if (cd < 30.0f && gone >= kAirfieldStopNorth) hints[0] = glm::vec2(C[size_t(i)].x, C[size_t(i)].z);
        }
        // (signs round 2: WHERE it is - and its bay - is the road's own business now: highway.cpp mine_stop, Junction kBay)
        const int ql = highway::road_line("quarry/haul");
        glm::vec2 at(0.0f);
        if (ql >= 0 && highway::mine_stop(at)) {
            const std::vector<glm::vec3>& Q = highway::line_points(ql);
            auto xz = [](glm::vec3 p) { return glm::vec2(p.x, p.z); };
            hints.push_back(at);
            size_t k = 0; float up = 0.0f;
            while (k + 1 < Q.size() && up < 30.0f) { up += glm::distance(xz(Q[k]), xz(Q[k + 1])); ++k; }
            const glm::vec2 d = glm::normalize(xz(Q[k]) - xz(Q[k > 0 ? k - 1 : 0])), n(-d.y, d.x);
            work = Q[k] + glm::vec3(n.x, 0.0f, n.y) * 7.5f;
            (void)wl;
        }
    }
    if (mine_work) *mine_work = work;
    return hints;
}

namespace {

constexpr float  kLoad = 1500.0f, kFree = 1900.0f;      // from the camera to a stretch's middle (m)
constexpr size_t kStretch = 75;                          // stations a stretch (300 m)
// A narrow road's dry-stone wall (lane_edge.h) is streamed with the rest: its stretches have the
// numbers kLaneId + c, and come and go nearer by (stones are small).
constexpr int    kLaneId = 1 << 20;
constexpr float  kLaneLoad = 520.0f, kLaneFree = 700.0f;

void push(game::LevelMesh& m, glm::vec3 p, glm::vec3 n, float u, float v) {
    m.verts.push_back({ p, n, u, v });
    m.bmin = glm::min(m.bmin, p);
    m.bmax = glm::max(m.bmax, p);
}
// (front = cross(b - a, c - a) pointing along the normals: the winding the engine culls by)
void quad(game::LevelMesh& m, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 na, glm::vec3 nb, glm::vec3 nc, glm::vec3 nd) {
    const glm::vec3 g = glm::cross(b - a, c - a);
    const bool flip = glm::dot(g, na + nb + nc + nd) < 0.0f;
    const uint32_t base = uint32_t(m.verts.size());
    push(m, a, na, 0.0f, 0.0f); push(m, b, nb, 1.0f, 0.0f); push(m, c, nc, 1.0f, 1.0f); push(m, d, nd, 0.0f, 1.0f);
    if (flip) m.idx.insert(m.idx.end(), { base, base + 2, base + 1, base, base + 3, base + 2 });
    else      m.idx.insert(m.idx.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
}
void quad(game::LevelMesh& m, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n) { quad(m, a, b, c, d, n, n, n, n); }
// An upright box: `c` on the ground under its middle, half-size hx along ax and hz along az
// (unit, level), from y0 to y1 above c.
void post(game::LevelMesh& m, glm::vec3 c, glm::vec3 ax, glm::vec3 az, float hx, float hz, float y0, float y1) {
    const glm::vec3 X = ax * hx, Z = az * hz, lo(0.0f, y0, 0.0f), hi(0.0f, y1, 0.0f);
    quad(m, c - X - Z + lo, c + X - Z + lo, c + X - Z + hi, c - X - Z + hi, -az);
    quad(m, c - X + Z + lo, c + X + Z + lo, c + X + Z + hi, c - X + Z + hi,  az);
    quad(m, c - X - Z + lo, c - X + Z + lo, c - X + Z + hi, c - X - Z + hi, -ax);
    quad(m, c + X - Z + lo, c + X + Z + lo, c + X + Z + hi, c + X - Z + hi,  ax);
    quad(m, c - X - Z + hi, c + X - Z + hi, c + X + Z + hi, c - X + Z + hi, glm::vec3(0.0f, 1.0f, 0.0f));
}
void finish(game::LevelMesh& m, int tex, glm::vec3 tint) {
    m.tex_albedo = m.tex_normal = tex;
    m.tint = tint; m.fallback = tint;
    m.relief = 0.0f;
}

// Stations 4 m apart along the coast road: where a post stands, which way the road runs and
// on which side the sea is. A few numbers a station, made once (a 26 km road: 6,700 of them);
// the objects themselves are made from these, a stretch at a time.
struct St { glm::vec3 p; glm::vec3 dir; glm::vec3 sea; };
std::vector<St> g_st;
bool g_st_made = false;
// Street lamps: along the road for 2 km either way from the launch site ("starbase"), one every
// 40 m on the landward side. `g_lamp[i]`: station i has one; `g_lamp_light`: where their lights
// are (home coordinates) - the scene's lamp lights take the nearest of them (hw_lamps_near).
std::vector<uint8_t> g_lamp;
std::vector<glm::vec3> g_lamp_light;
std::vector<uint32_t> g_lamp_light_id;        // (each one's thing: prop_break id - a lamp struck down or shot dark gives no light)
const float kLampSide = 7.5f, kLampHigh = 8.0f, kLampArm = 2.4f;
// The junction with the castle lane (highway.h Junction). `g_mouth[i]`: station i lies across
// the lane's mouth - flags: 1 the lane leaves on the landward side (no lamp, no reflector post
// there), 2 on the seaward side (no guard rail there); a bus stop sets both. The stop sign: on the lane's
// right-hand side for whoever drives up to the highway, just before the stop line.
std::vector<uint8_t> g_mouth;
struct StopSign { int station = -1; glm::vec3 base{0.0f}; glm::vec2 w{0.0f}; };     // the station nearest its junction (its stretch makes it), the foot of its post (home coordinates), the way its side road leaves
std::vector<StopSign> g_signs;               // one a junction (highway::junctions())
// A bus bay (highway.h Junction kBay): the station nearest its middle (its stretch makes the kerb), and its record.
struct Bay { int station = -1; highway::Junction J; };
std::vector<Bay> g_bays;
const float kSignU = 7.5f, kSignSide = 3.3f, kSignHigh = 2.2f;      // metres from J along the lane; from the lane's axis; the sign's middle above the road
const float kBreakAt = 0.12f;          // where a post snaps or bends over: above the road's level beside it (its stump's top) - roadside_break.cpp

// A flat polygon (a fan about its first point), seen from the side n points to.
void fan(game::LevelMesh& m, const glm::vec3* p, int n_pts, glm::vec3 n) {
    const uint32_t base = uint32_t(m.verts.size());
    for (int i = 0; i < n_pts; ++i) push(m, p[i], n, 0.0f, 0.0f);
    const bool flip = glm::dot(glm::cross(p[1] - p[0], p[2] - p[0]), n) < 0.0f;
    for (int i = 1; i + 1 < n_pts; ++i) {
        if (flip) m.idx.insert(m.idx.end(), { base, base + uint32_t(i + 1), base + uint32_t(i) });
        else      m.idx.insert(m.idx.end(), { base, base + uint32_t(i), base + uint32_t(i + 1) });
    }
}
// A stop sign: `foot` on the ground, `face` the way its front looks (unit, level), `right` the
// reader's right (unit, level). An octagon 75 cm across - a white rim, a red field, the word in
// white (letters built from bars, five by seven) - on a galvanised post, its middle kSignHigh up.
// (`from`: where its post begins - under the ground when it stands, at the break when it is a loose piece: roadside_break.cpp)
void stop_sign(game::LevelMesh& steel, game::LevelMesh& red, game::LevelMesh& white, glm::vec3 foot, glm::vec3 face, glm::vec3 right, float from = -0.4f) {
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    post(steel, foot, right, face, 0.03f, 0.03f, from, kSignHigh + 0.30f);
    const glm::vec3 c = foot + up * kSignHigh;
    const float R = 0.375f / 0.92388f;                          // (to a corner)
    glm::vec3 o[8], in[8], b[8];
    for (int k = 0; k < 8; ++k) {
        const float th = glm::radians(22.5f + 45.0f * float(k));
        const glm::vec3 r = right * std::cos(th) + up * std::sin(th);
        o[k] = c + face * 0.036f + r * R;
        in[k] = c + face * 0.036f + r * (R * 0.92f);
        b[k] = c + face * 0.031f + r * R;
    }
    for (int k = 0; k < 8; ++k) quad(white, o[k], o[(k + 1) % 8], in[(k + 1) % 8], in[k], face);       // the rim
    fan(red, in, 8, face);
    fan(steel, b, 8, -face);                                    // its back: bare sheet
    static const uint8_t kFont[4][7] = {
        { 0x0E, 0x11, 0x10, 0x0E, 0x01, 0x11, 0x0E },           // S
        { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 },           // T
        { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },           // O
        { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 },           // P
    };
    const float cw = 0.026f, ch = 0.25f / 7.0f;                 // a bar's cell: the letters are a third of the sign high
    const glm::vec3 lc = c + face * 0.041f;
    for (int l = 0; l < 4; ++l)
        for (int row = 0; row < 7; ++row)
            for (int col = 0; col < 5;) {
                if (!(kFont[l][row] & (0x10 >> col))) { ++col; continue; }
                int e = col; while (e < 5 && (kFont[l][row] & (0x10 >> e))) ++e;
                const float x0 = (-11.5f + 6.0f * float(l) + float(col)) * cw, x1 = (-11.5f + 6.0f * float(l) + float(e)) * cw;
                const float y1 = (3.5f - float(row)) * ch, y0 = y1 - ch;
                quad(white, lc + right * x0 + up * y0, lc + right * x1 + up * y0, lc + right * x1 + up * y1, lc + right * x0 + up * y1, face);
                col = e;
            }
}
// A street lamp: its pole from `from` over `b` (the road's level beside it), the arm out over the road (toward
// `sea`), the head with its lit panel (into `lit`: the lamp mesh, or the pole's when it is dark).
void street_lamp(game::LevelMesh& pole, game::LevelMesh& lit, glm::vec3 b, glm::vec3 dir, glm::vec3 sea, float from) {
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    post(pole, b, dir, sea, 0.07f, 0.07f, from, kLampHigh);
    // the arm, out over the road: a flat bar, seen from above and below
    const glm::vec3 a0 = b + up * kLampHigh, a1 = a0 + sea * kLampArm;
    for (float sg : { 1.0f, -1.0f })
        quad(pole, a0 - dir * 0.05f + up * (0.04f * sg), a1 - dir * 0.05f + up * (0.04f * sg), a1 + dir * 0.05f + up * (0.04f * sg), a0 + dir * 0.05f + up * (0.04f * sg), up * sg);
    for (float sg : { 1.0f, -1.0f })
        quad(pole, a0 + dir * (0.05f * sg) - up * 0.04f, a1 + dir * (0.05f * sg) - up * 0.04f, a1 + dir * (0.05f * sg) + up * 0.04f, a0 + dir * (0.05f * sg) + up * 0.04f, dir * sg);
    // the lamp's head at the end of it: a lit panel facing down, a housing over it
    const glm::vec3 h = a1 - up * 0.06f;
    quad(lit, h - sea * 0.55f - dir * 0.16f, h - sea * 0.55f + dir * 0.16f, h + sea * 0.10f + dir * 0.16f, h + sea * 0.10f - dir * 0.16f, -up);
    quad(pole, h - sea * 0.58f - dir * 0.19f + up * 0.10f, h + sea * 0.13f - dir * 0.19f + up * 0.10f, h + sea * 0.13f + dir * 0.19f + up * 0.10f, h - sea * 0.58f + dir * 0.19f + up * 0.10f, up);
}
// A reflector post (a plastic delineator, 1.05 m): white, a black band, two amber reflectors.
void reflector_post(game::LevelMesh& white, game::LevelMesh& black, game::LevelMesh& amber, glm::vec3 b, glm::vec3 dir, glm::vec3 sea, float from) {
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    post(white, b, dir, sea, 0.06f, 0.022f, from, 1.05f);
    post(black, b, dir, sea, 0.063f, 0.025f, 0.74f, 0.96f);
    const glm::vec3 r = b + up * 0.85f;
    for (float sg : { -1.0f, 1.0f }) {
        const glm::vec3 o = r + sea * (sg * 0.027f);
        quad(amber, o - dir * 0.035f - up * 0.07f, o + dir * 0.035f - up * 0.07f, o + dir * 0.035f + up * 0.07f, o - dir * 0.035f + up * 0.07f, sea * sg);
    }
}

// ---------------------------------------------------------------- ROAD SIGNS (2026-12-03)
// Which sign stands where and what it says: engine/road_signs.h, from the level's rules
// (assets/world/home.signs), the places registry and the centre lines - made once, a few numbers
// a sign. Their meshes (sign_kit.h: put together from the kit's letters and plates) are streamed
// like the rest: by 512 m cell of the map, made within kSignLoad of the camera, freed beyond
// kSignFree. Stretch numbers kSignId + cell. Posts are solid (hw_rail_boxes, hw_pole_boxes).
// VIBE_LOG_SIGNS=1: every sign in the log (kind, place, heading, text); VIBE_NO_SIGNS=1: none.
constexpr int   kSignId = 2 << 20;
constexpr float kSignCell = 512.0f, kSignLoad = 1100.0f, kSignFree = 1400.0f;
struct SignRec { road_signs::Sign s; sign_kit::Layout L; glm::vec3 o{0.0f}; float ground[2] = { 0.0f, 0.0f }; };      // o: under its middle, at the height its board is measured from
struct SignCell { int cx = 0, cz = 0; std::vector<int> signs; };
std::vector<SignRec> g_rs;
std::vector<SignCell> g_rs_cells;
bool g_rs_made = false;
glm::vec3 sign_cell_middle(size_t c) { return glm::vec3((float(g_rs_cells[c].cx) + 0.5f) * kSignCell, g_rs[size_t(g_rs_cells[c].signs[0])].o.y, (float(g_rs_cells[c].cz) + 0.5f) * kSignCell); }

// `drawn`: the ground as it is drawn from close by (home coordinates).
void signs_make(float wl, const std::function<float(float, float)>& drawn) {
    g_rs_made = true;
    g_rs.clear(); g_rs_cells.clear();
    if (std::getenv("VIBE_NO_SIGNS")) return;
    std::ifstream f("assets/world/home.signs", std::ios::binary);
    if (!f) { log::warnf("[signs] assets/world/home.signs is not there: no road signs"); return; }
    std::stringstream ss; ss << f.rdbuf();
    road_signs::Rules R; std::string err;
    if (!road_signs::parse(ss.str(), R, &err)) { log::warnf("[signs] assets/world/home.signs: %s - no road signs", err.c_str()); return; }
    if (!sign_kit::kit().ok) { log::warnf("[signs] assets/signs/kit.mesh missing - no road signs (blender -b --python tools/signs/make_signs.py)"); return; }
    road_signs::Input in;
    float sl = 0.0f, lo = 0.0f, hi = 0.0f, steep = 0.0f; int south = -1;
    highway::south_highway(sl, lo, hi, steep, south);
    for (int l = 0; l < highway::line_count(); ++l) {
        road_signs::Road r; r.p = highway::line_points(l); r.k = highway::line_width(l);
        r.name = l == 0 ? "course" : l == 1 ? "castle_lane" : l == south ? "south" : l == highway::tower_road_line() ? "tower_road" : l == highway::hospital_road_line() ? "hospital_road"
               : l == highway::quarry_road_line() ? "quarry_road" : "road" + std::to_string(l);
        // (the interchange's ramps: one-way - 0 and 1 run along their points, 2 and 3 against them, highway.h ramp_line)
        for (int q = 0; q < 4; ++q) if (highway::ramp_line(q) == l) { r.name = "ramp" + std::to_string(q); r.oneway = q < 2 ? 1 : -1; }
        if (r.oneway == 0 && highway::line_is_ramp(l)) { r.name = "ramp"; r.oneway = 1; }
        in.roads.push_back(std::move(r));
    }
    in.place = [](std::string_view id, glm::vec2& at) {
        const places::Place* p = places::home().find(id);
        if (!p) return false;
        if (p->has_at) at = glm::vec2(p->at.x, p->at.z);
        else if (p->shape == places::Shape::Disc) at = glm::vec2(p->a.x, p->a.y);
        else if (p->shape == places::Shape::Rect) at = glm::vec2(0.5f * (p->a.x + p->a.z), 0.5f * (p->a.y + p->a.w));
        else return false;
        return true;
    };
    in.points["bus_stop"] = bus_stop_hints(wl);
    for (const highway::BusPlace& b : highway::bus_places()) in.points["bus_stop"].push_back(b.at);      // (the packages' stops: place_roads.h `busstop`)
    for (const highway::Junction& jn : highway::junctions()) if (jn.on && jn.kind == highway::Junction::kBay) in.points["bus_bay"].push_back(jn.j);      // (its paving reaches further: no sign's foot along it)
    // (a bridge: at the point, or within two points of it either way - the foot stands 7 m to the side)
    in.on_span = [&in](int r, int i) {
        const std::vector<glm::vec3>& P = in.roads[size_t(r)].p;
        for (int k = -2; k <= 2; ++k) {
            const glm::vec3& p = P[size_t(std::clamp(i + k, 0, int(P.size()) - 1))];
            float h = 0.0f;
            if (highway::deck(p.x, p.z, h)) return true;
        }
        return false;
    };
    in.land = [wl](float x, float z) { return world_ground_height_natural(x, z, wl, 9); };
    for (const highway::Junction& jn : highway::junctions()) if (jn.on && jn.kind == highway::Junction::kMouth) in.keep_clear.push_back(glm::vec3(jn.j.x + jn.w.x * 14.0f, jn.j.y + jn.w.y * 14.0f, 20.0f));
    in.keep_clear.push_back(glm::vec3(kStationX + 42.7f, kStationZ, 24.0f));           // (the service station's way in: terrain.h)
    std::string lg;
    std::vector<road_signs::Sign> all = road_signs::generate(R, in, &lg);
    static const bool verbose = std::getenv("VIBE_LOG_SIGNS") != nullptr;
    int in_ground = 0;
    for (road_signs::Sign& s : all) {
        // (a junction of the highway's own records has its stop sign already: g_signs, above)
        if (s.kind == road_signs::Kind::Stop || s.kind == road_signs::Kind::GiveWay) {
            bool have = false;
            for (const StopSign& o : g_signs) have = have || glm::distance(glm::vec2(o.base.x, o.base.z), glm::vec2(s.foot.x, s.foot.z)) < 16.0f;
            if (have) continue;
        }
        SignRec q; q.L = sign_kit::layout(s);
        const glm::vec3 right(s.face.y, 0.0f, -s.face.x);
        float g[2]; float gmax = -1e9f, gmin = 1e9f;
        for (int i = 0; i < q.L.posts; ++i) { const glm::vec3 p = s.foot + right * q.L.post_x[i]; g[i] = drawn(p.x, p.z); gmax = std::max(gmax, g[i]); gmin = std::min(gmin, g[i]); }
        // (the board is measured from the road's surface beside it; on a bank up to a metre high it stands on the bank;
        //  where the ground is a wall or a drop there, no sign)
        float base = s.road >= 0 ? s.foot.y - 0.2f : gmax;
        if (gmax > base + 1.0f || gmin < base - 3.5f || gmin < wl + 0.2f) { ++in_ground; if (verbose) log::infof("[signs] left out (the ground at its foot: %.1f .. %.1f m, the road %.1f): %s at (%.0f, %.0f)", double(gmin), double(gmax), double(s.foot.y), road_signs::kind_name(s.kind), double(s.foot.x), double(s.foot.z)); continue; }
        base = std::max(base, gmax);
        q.o = glm::vec3(s.foot.x, base, s.foot.z);
        for (int i = 0; i < q.L.posts; ++i) q.ground[i] = base - g[i];
        q.s = std::move(s);
        g_rs.push_back(std::move(q));
    }
    for (size_t i = 0; i < g_rs.size(); ++i) {
        const int cx = int(std::floor(g_rs[i].o.x / kSignCell)), cz = int(std::floor(g_rs[i].o.z / kSignCell));
        size_t c = 0;
        while (c < g_rs_cells.size() && !(g_rs_cells[c].cx == cx && g_rs_cells[c].cz == cz)) ++c;
        if (c == g_rs_cells.size()) g_rs_cells.push_back({ cx, cz, {} });
        g_rs_cells[c].signs.push_back(int(i));
    }
    int count[int(road_signs::Kind::kCount)] = {};
    for (const SignRec& q : g_rs) ++count[int(q.s.kind)];
    std::string kinds;
    for (int k = 0; k < int(road_signs::Kind::kCount); ++k) if (count[k]) kinds += std::string(kinds.empty() ? "" : ", ") + std::to_string(count[k]) + " " + road_signs::kind_name(road_signs::Kind(k));
    log::infof("[signs] %zu road signs in %zu cells (%d more had no ground to stand on): %s", g_rs.size(), g_rs_cells.size(), in_ground, kinds.c_str());
    {   // (the generator's own account: what was left out and why, the totals)
        size_t a = 0;
        while (a < lg.size()) { const size_t e = lg.find('\n', a); const std::string line = lg.substr(a, e == std::string::npos ? std::string::npos : e - a); if (!line.empty() && (verbose || (line.rfind("left out", 0) != 0 && line.rfind("join:", 0) != 0))) log::infof("[signs] %s", line.c_str()); if (e == std::string::npos) break; a = e + 1; }
    }
    if (verbose)
        for (const SignRec& q : g_rs) {
            std::string t = q.s.plate;
            for (const road_signs::Row& r : q.s.rows) t += std::string(t.empty() ? "" : " | ") + (r.arrow == 1 ? "^ " : r.arrow == 2 ? "< " : r.arrow == 3 ? "> " : "") + r.text + (r.dist.empty() ? "" : " " + r.dist);
            // (yaw: the heading of who reads it, radians - for a test camera: stand 15 m before it and look this way)
            log::infof("[signs] %-10s at (%.1f, %.1f, %.1f) road %s yaw %.3f%s%s%s", road_signs::kind_name(q.s.kind), double(q.o.x), double(q.o.y), double(q.o.z),
                       q.s.road >= 0 ? in.roads[size_t(q.s.road)].name.c_str() : "-", double(std::atan2(-q.s.face.x, q.s.face.y)), q.s.value ? (" " + std::to_string(q.s.value)).c_str() : "", t.empty() ? "" : ": ", t.c_str());
        }
}

// A sign's meshes, a colour each, into `out` with their materials.
void sign_finish(game::LevelMesh* m, std::vector<game::LevelMesh>& out) {
    for (int k = 0; k < sign_kit::kCols; ++k) {
        if (m[k].idx.empty()) continue;
        finish(m[k], k == sign_kit::Steel ? -5 : -1, sign_kit::kTint[k]);
        // (a sign's face is RETROREFLECTIVE sheeting: albedo code -19 - cube.frag gives it material 14, and the lighting
        //  pass throws a lamp's light back toward the lamp: deferred_lighting.frag "retro". VIBE_NO_RETRO=1: plain paint.
        //  Black is ink, not sheeting.)
        static const bool no_retro = std::getenv("VIBE_NO_RETRO") != nullptr;
        if (k != sign_kit::Steel && k != sign_kit::Black && !no_retro) m[k].tex_albedo = -19;
        if (k != sign_kit::Steel) m[k].emissive = sign_kit::kTint[k] * sign_kit::kGlow;
        out.push_back(std::move(m[k]));
    }
}

// The meshes of cell c's signs (a colour each).
void build_sign_cell(size_t c, std::vector<game::LevelMesh>& out, const globe::Ring& rg) {
    game::LevelMesh m[sign_kit::kCols];
    for (int id : g_rs_cells[c].signs) {
        const SignRec& q = g_rs[size_t(id)];
        // (one that was struck or shot is a piece of its own - roadside_break.cpp; one that fell leaves its stumps)
        const uint32_t bid = prop_break::make_id(prop_break::Source::RoadSign, uint32_t(id));
        const prop_break::Phase ph = prop_break::session_read().phase(bid);
        if (ph != prop_break::Phase::Intact) {
            if (ph == prop_break::Phase::Fallen && !rg.on) {
                sign_kit::Pen P; P.m = m; P.o = q.o; P.face = glm::vec3(q.s.face.x, 0.0f, q.s.face.y); P.right = glm::vec3(q.s.face.y, 0.0f, -q.s.face.x);
                for (int i = 0; i < q.L.posts; ++i) P.post(q.L.post_x[i], -q.ground[i] - 0.6f, -q.ground[i] + kBreakAt, q.L.posts == 2 ? 0.055f : 0.04f);
            }
            continue;
        }
        glm::vec3 o = q.o, face(q.s.face.x, 0.0f, q.s.face.y), right(q.s.face.y, 0.0f, -q.s.face.x);
        if (rg.on) {
            const glm::dmat2 Ji = glm::inverse(rg.J);
            const glm::dvec2 p = rg.wp0 + Ji * (glm::dvec2(o.x, o.z) - rg.h0);
            const glm::dvec2 a = Ji * glm::dvec2(face.x, face.z), b = Ji * glm::dvec2(right.x, right.z);
            o = glm::vec3(float(p.x), o.y, float(p.y));
            face = glm::normalize(glm::vec3(float(a.x), 0.0f, float(a.y)));
            right = glm::normalize(glm::vec3(float(b.x), 0.0f, float(b.y)));
        }
        sign_kit::build(q.s, q.L, o, face, right, q.ground, m);
    }
    sign_finish(m, out);
}
// a sign's posts near a place, as boxes (not one that fell)
void sign_post_boxes(glm::vec3 at, float reach, float half, std::vector<PhysicsWorld::OrientedBox>& out, bool cars = false) {
    for (const SignRec& q : g_rs) {
        if (std::abs(q.o.x - at.x) > reach || std::abs(q.o.z - at.z) > reach) continue;
        const uint32_t bid = prop_break::make_id(prop_break::Source::RoadSign, uint32_t(&q - g_rs.data()));
        if (prop_break::session_read().phase(bid) == prop_break::Phase::Fallen || (cars && !prop_break::session().solid_for_cars(bid))) continue;      // (cars: not one a car is about to snap - roadside_break.cpp)
        const glm::vec3 right(q.s.face.y, 0.0f, -q.s.face.x);
        for (int i = 0; i < q.L.posts; ++i) out.push_back({ q.o + right * q.L.post_x[i] + glm::vec3(0.0f, 1.25f - 0.5f * q.ground[i], 0.0f), glm::vec3(half, 1.30f + 0.5f * q.ground[i], half), 0.0f });
    }
}

void make_stations(glm::vec3 base, float wl) {
    g_st_made = true;
    g_st.clear();
    g_lamp.clear(); g_lamp_light.clear(); g_lamp_light_id.clear();
    if (highway::line_count() == 0) return;
    const std::vector<glm::vec3>& P = highway::line_points(0);
    if (P.size() < 4) return;
    float next = 0.0f, walked = 0.0f;                               // metres along: the next station, the start of this segment
    for (size_t i = 0; i + 1 < P.size(); ++i) {
        const glm::vec3 a = P[i], b = P[i + 1];
        const float len = glm::distance(glm::vec2(a.x, a.z), glm::vec2(b.x, b.z));
        if (len < 1e-3f) continue;
        const glm::vec3 d = glm::normalize(glm::vec3(b.x - a.x, 0.0f, b.z - a.z));
        while (next < walked + len) {
            St s; s.p = glm::mix(a, b, (next - walked) / len); s.dir = d;
            const glm::vec3 n(-d.z, 0.0f, d.x);
            const glm::vec3 q0 = s.p + n * 40.0f, q1 = s.p - n * 40.0f;
            s.sea = world_continent_home(q0.x, q0.z) < world_continent_home(q1.x, q1.z) ? n : -n;
            g_st.push_back(s);
            next += 4.0f;
        }
        walked += len;
    }
    // The direction at a station: from the stations either side of it (a smooth turn through a bend).
    for (size_t i = 1; i + 1 < g_st.size(); ++i) {
        const glm::vec3 d(g_st[i + 1].p.x - g_st[i - 1].p.x, 0.0f, g_st[i + 1].p.z - g_st[i - 1].p.z);
        if (glm::dot(d, d) > 1e-6f) g_st[i].dir = glm::normalize(d);
    }
    // The side the sea is on must not flip from one post to the next (where a headland is cut
    // through): each station takes the side most of its neighbours have.
    std::vector<glm::vec3> sea(g_st.size());
    for (size_t i = 0; i < g_st.size(); ++i) {
        const glm::vec3 n(-g_st[i].dir.z, 0.0f, g_st[i].dir.x);
        float vote = 0.0f;
        for (int k = -40; k <= 40; ++k) {
            const size_t j = size_t(std::clamp(int(i) + k, 0, int(g_st.size()) - 1));
            vote += glm::dot(g_st[j].sea, n);
        }
        sea[i] = vote >= 0.0f ? n : -n;
    }
    for (size_t i = 0; i < g_st.size(); ++i) g_st[i].sea = sea[i];
    // The junction: the stations across the lane's mouth (the lane and its two rounded corners,
    // and a little more), and the stop sign.
    g_mouth.assign(g_st.size(), 0);
    g_signs.clear(); g_bays.clear();
    for (const highway::Junction& jn : highway::junctions()) {
        if (!jn.on || jn.kind == highway::Junction::kGap || jn.kind == highway::Junction::kEnd) continue;
        if (jn.kind == highway::Junction::kBay) {
            // (no rail, lamp or reflector post along the bay, taper to taper: 40 m either way of its middle)
            Bay b; b.J = jn; float bd = 1e30f;
            for (size_t i = 0; i < g_st.size(); ++i) { const glm::vec2 r = glm::vec2(g_st[i].p.x, g_st[i].p.z) - jn.j; if (glm::dot(r, r) < bd) { bd = glm::dot(r, r); b.station = int(i); } }
            if (b.station >= 0 && bd < 40.0f * 40.0f) {
                for (size_t i = size_t(std::max(b.station - 10, 0)); i <= size_t(b.station) + 10 && i < g_st.size(); ++i) g_mouth[i] |= 3;
                g_bays.push_back(b);
            }
            continue;
        }
        int jn_station = -1;
        const glm::vec2 side(-jn.w.y, jn.w.x);
        float bd = 1e30f;
        for (size_t i = 0; i < g_st.size(); ++i) {
            const glm::vec2 r = glm::vec2(g_st[i].p.x, g_st[i].p.z) - jn.j;
            const float d2 = glm::dot(r, r);
            if (d2 < bd) { bd = d2; jn_station = int(i); }
            if (std::abs(glm::dot(r, jn.w)) < 12.0f && std::abs(glm::dot(r, side)) < highway::kPaved * jn.k + std::max(highway::kJnFlare, jn.flare) + 2.5f)
                g_mouth[i] |= glm::dot(glm::vec2(g_st[i].sea.x, g_st[i].sea.z), jn.w) > 0.0f ? 2 : 1;
        }
        if (jn.kind == highway::Junction::kDirtMouth || jn.kind == highway::Junction::kSideMouth) continue;  // (a dirt road's mouth: no post or rail across it, as above - and no stop sign of its own; a side road's on another highway: its sign is the road signs')
        const glm::vec2 right(jn.w.y, -jn.w.x);                  // (of a driver coming up the lane to the highway)
        // (beside the side road's paving: a lane's 4 m, the airfield's 12 m; a wide road's mouth
        //  corners flare further, so its sign stands further back, where they have ended)
        const float su = jn.kind == highway::Junction::kMouth ? 10.0f : kSignU;
        const float sv = highway::kPaved * jn.k + (kSignSide - 2.0f);        // (1.3 m off the paving's edge, as at the lane)
        const glm::vec2 f = jn.j + jn.w * su + right * sv;
        if (jn_station >= 0) g_signs.push_back({ jn_station, glm::vec3(f.x, highway::junction_lane_h(jn, su) - 0.05f, f.y), jn.w });
    }
    // The bus's places (internal.h kBusStopHints): a stop either side of the road, 12 m before and
    // after the nearest point, each 9 m long on a strip 3.4 m deep from the verge - no guard rail
    // along them (2026-11-30: it ran between the kerb and the shelter), no lamp or reflector post
    // in them. Both sides, 24 m (six stations) either way of that point.
    for (const glm::vec2& hint : bus_stop_hints(wl)) {
        size_t k = 0; float bd = 1e30f;
        for (size_t i = 0; i < g_st.size(); ++i) {
            const glm::vec2 r = glm::vec2(g_st[i].p.x, g_st[i].p.z) - hint;
            if (glm::dot(r, r) < bd) { bd = glm::dot(r, r); k = i; }
        }
        if (bd > 40.0f * 40.0f) continue;
        for (size_t i = (k > 6 ? k - 6 : 0); i <= k + 6 && i < g_st.size(); ++i) g_mouth[i] |= 3;
    }
    // The mine's haul road leaves the coast road (a T that is no Junction record): nothing across its mouth on that side.
    if (const int ql = highway::road_line("quarry/haul"); ql >= 0 && highway::line_points(ql).size() > 4) {
        const std::vector<glm::vec3>& Q = highway::line_points(ql);
        const glm::vec2 q0(Q[0].x, Q[0].z);
        for (size_t i = 0; i < g_st.size(); ++i) {
            const glm::vec2 r = q0 - glm::vec2(g_st[i].p.x, g_st[i].p.z);
            if (glm::dot(r, r) < 13.0f * 13.0f) g_mouth[i] |= glm::dot(glm::vec2(g_st[i].sea.x, g_st[i].sea.z), r) > 0.0f ? 2 : 1;
        }
    }
    // A ramp leaves or joins (highway.h ramp_at - the interchange's slip lanes): no rail, lamp or post on that side,
    // two stations to spare either way. (The rail ran between the through lane and the exit.)
    {
        std::vector<uint8_t> rm(g_st.size(), 0);
        for (size_t i = 0; i < g_st.size(); ++i) {
            float rh = 0.0f;
            const glm::vec3 a = g_st[i].p + g_st[i].sea * 7.0f, b = g_st[i].p - g_st[i].sea * 7.0f;
            if (highway::ramp_at(a.x, a.z, 2.5f, rh) && std::abs(rh - g_st[i].p.y) < 1.5f) rm[i] |= 2;
            if (highway::ramp_at(b.x, b.z, 2.5f, rh) && std::abs(rh - g_st[i].p.y) < 1.5f) rm[i] |= 1;
        }
        for (size_t i = 0; i < g_st.size(); ++i) for (size_t j = (i > 2 ? i - 2 : 0); j <= i + 2 && j < g_st.size(); ++j) g_mouth[j] |= rm[i];
    }
    // [roads 2026-12-05] UNDER A FLYOVER: no lamp, rail or reflector post on that side. The interchange's flyovers pass
    // over the course and run beside it a metre or two up; an 8 m lamp of the course stood through R3's and R4's decks
    // and their cars struck its pole at 20 m/s ([drive] "a wall ahead" on the deck, the pole's box face).
    {
        auto deck_over = [](glm::vec3 q, float above) {
            for (int li = 0; li < highway::line_count(); ++li) {
                float h = 0.0f;
                if (highway::line_is_ramp(li) && highway::deck_of(li, q.x, q.z, h) && h > q.y - 0.5f && h < q.y + above) return true;
            }
            return false;
        };
        for (size_t i = 0; i < g_st.size(); ++i) {
            const St& s = g_st[i];
            if (deck_over(s.p + s.sea * 6.5f, 1.5f)) g_mouth[i] |= 2;
            if (deck_over(s.p - s.sea * kLampSide, kLampHigh + 0.5f) || deck_over(s.p - s.sea * (kLampSide - kLampArm), kLampHigh + 0.5f) || deck_over(s.p - s.sea * 6.7f, 1.6f)) g_mouth[i] |= 1;
        }
    }
    // The lamps: the station nearest the launch site, and 500 stations (2 km) either way along
    // the road (the course is a ring: counted round it).
    g_lamp.assign(g_st.size(), 0);
    if (g_st.size() > 20) {
        size_t k0 = 0; float bd = 1e30f;
        for (size_t i = 0; i < g_st.size(); ++i) {
            const float d = glm::distance(glm::vec2(g_st[i].p.x, g_st[i].p.z), glm::vec2(base.x, base.z));
            if (d < bd) { bd = d; k0 = i; }
        }
        const size_t n = g_st.size();
        for (size_t i0 = 5; i0 < n; i0 += 10) {
            size_t i = i0;
            while (i + 1 < n && i < i0 + 5 && (g_mouth[i] & 1)) ++i;      // (not in the mouth of the castle lane: beside it)
            const size_t d = i > k0 ? i - k0 : k0 - i;
            if (std::min(d, n - d) > 500) continue;
            // (not in the mouth of the service station's way in: terrain.h kStation*)
            if (std::abs(g_st[i].p.z - kStationZ) < 19.0f && std::abs(g_st[i].p.x - (kStationX + 42.7f)) < 14.0f) continue;
            if ((g_mouth[i] & 1)) continue;
            g_lamp[i] = 1;
            g_lamp_light.push_back(g_st[i].p - g_st[i].sea * (kLampSide - kLampArm) + glm::vec3(0.0f, kLampHigh - 0.25f, 0.0f));
            g_lamp_light_id.push_back(prop_break::make_id(prop_break::Source::Lamp, uint32_t(i)));
            // (VIBE_LOG_LAMPS=1: where they stand and which way the road runs there - for test views)
            if (static const bool lg = std::getenv("VIBE_LOG_LAMPS") != nullptr; lg && g_lamp_light.size() % 10 == 1)
                log::infof("[lamps] street lamp %zu: road at (%.1f, %.1f, %.1f), running (%.2f, %.2f)", g_lamp_light.size() - 1,
                           double(g_st[i].p.x), double(g_st[i].p.y), double(g_st[i].p.z), double(g_st[i].dir.x), double(g_st[i].dir.z));
        }
    }
}

size_t stretch_count() { return g_st.size() < 3 ? 0 : (g_st.size() - 2) / kStretch + 1; }
glm::vec3 stretch_middle(size_t c) { return g_st[std::min(c * kStretch + kStretch / 2, g_st.size() - 1)].p; }

// The objects of stretch c.
void build_stretch(size_t c, std::vector<game::LevelMesh>& out, const globe::Ring& rg) {
    // (in a chart that is not home's the stations are carried into it: engine/globe.h Ring)
    std::vector<St> carried;
    if (rg.on) {
        const size_t s0 = c * kStretch, s1 = std::min(s0 + kStretch + 3, g_st.size());
        carried = g_st;                                    // (indices as they are; only this stretch's are used)
        const glm::dmat2 Ji = glm::inverse(rg.J);
        for (size_t i = s0; i < s1; ++i) {
            St& s = carried[i];
            const glm::dvec2 p = rg.wp0 + Ji * (glm::dvec2(s.p.x, s.p.z) - rg.h0);
            const glm::dvec2 d = Ji * glm::dvec2(s.dir.x, s.dir.z), w = Ji * glm::dvec2(s.sea.x, s.sea.z);
            s.p = glm::vec3(float(p.x), s.p.y, float(p.y));
            s.dir = glm::normalize(glm::vec3(float(d.x), 0.0f, float(d.y)));
            s.sea = glm::normalize(glm::vec3(float(w.x), 0.0f, float(w.y)));
        }
    }
    const std::vector<St>& st = rg.on ? carried : g_st;
    const size_t c0 = c * kStretch, c1 = std::min(c0 + kStretch, st.size() - 1);       // (its last station is the next one's first)
    const float kRail = 6.35f;                       // the face of the rail, from the centre line
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    // The beam in section (toward the road, up): a W.
    const float prof[5][2] = { { 0.0f, 0.40f }, { 0.045f, 0.47f }, { 0.0f, 0.555f }, { 0.045f, 0.64f }, { 0.0f, 0.71f } };
    game::LevelMesh steel, white, black, amber, pole, lamp, red, kerb, pave;
    auto mouth = [&](size_t i) { return i < g_mouth.size() ? g_mouth[i] : uint8_t(0); };
    // -- a bus bay's kerb and the footway behind it (highway.h Junction kBay; the paving and its paint are the ground's:
    //    terrain_rm_noise_road.glsl rm_bay_*). Along the bay's back edge on both sides of the road, from taper to taper,
    //    left open where the stop's own platform stands (assets/bus/stop.mesh, 9 m of kerb). --
    for (const Bay& bay : g_bays) {
        if (size_t(bay.station) < c0 || size_t(bay.station) >= c1) continue;
        const highway::Junction& J = bay.J;
        const glm::vec2 side(-J.w.y, J.w.x);
        const long i0 = std::max(1L, long(bay.station) - 12), i1 = std::min(long(st.size()) - 2, long(bay.station) + 12);
        for (float sgn : { 1.0f, -1.0f }) {
            const float vc = sgn > 0.0f ? J.hs[0] : J.hs[1];
            bool have = false; glm::vec3 pk{0.0f}, pd{0.0f}; float ph = 0.0f;
            for (long i = i0; i < i1; ++i)
                for (int q = 0; q < 4; ++q) {
                    const float t = 0.25f * float(q);
                    const glm::vec3 hp = glm::mix(g_st[size_t(i)].p, g_st[size_t(i + 1)].p, t);                     // (home coordinates: where along the bay)
                    const float av = std::abs(glm::dot(glm::vec2(hp.x, hp.z) - J.j, side) - vc);
                    const float e = J.hs[2] + J.hs[3] > av ? J.k * (1.0f - glm::smoothstep(J.hs[2], J.hs[2] + J.hs[3], av)) : 0.0f;
                    if (e < 0.06f || av < 4.62f) { have = false; continue; }
                    const glm::vec3 p = glm::mix(st[size_t(i)].p, st[size_t(i + 1)].p, t), d = glm::normalize(glm::mix(st[size_t(i)].dir, st[size_t(i + 1)].dir, t));
                    const glm::vec3 out_v = glm::vec3(-d.z, 0.0f, d.x) * sgn;                                       // (away from the road, on this side)
                    const float lat = highway::kPaved + e;
                    const glm::vec3 k = p + out_v * lat - up * (0.02f * lat);                                       // (the asphalt's edge, at the road's height there)
                    const float h = 0.15f * glm::smoothstep(0.06f, 0.5f, e);                                       // (it rises out of the ground where the taper begins)
                    if (have) {
                        const glm::vec3 a0 = pk - pd * 0.16f, b0 = k - out_v * 0.16f;                               // (the kerb's face toward the road)
                        quad(kerb, a0 - up * 0.3f, b0 - up * 0.3f, b0 + up * h, a0 + up * ph, -out_v);
                        quad(kerb, a0 + up * ph, b0 + up * h, k + up * h, pk + up * ph, up);
                        const float fw = 1.7f;                                                                      // (the footway: pavers behind the kerb, a hand lower)
                        quad(pave, pk + up * (ph - 0.01f), k + up * (h - 0.01f), k + out_v * fw + up * (h - 0.01f), pk + pd * fw + up * (ph - 0.01f), up);
                        quad(pave, pk + pd * fw + up * (ph - 0.01f), k + out_v * fw + up * (h - 0.01f), k + out_v * fw - up * 0.9f, pk + pd * fw - up * 0.9f, out_v);
                    }
                    have = true; pk = k; pd = out_v; ph = h;
                }
        }
    }
    // -- the stop sign at the castle lane's mouth (made with the stretch its junction lies in) --
    for (const StopSign& sg : g_signs) {
        if (size_t(sg.station) < c0 || size_t(sg.station) >= c1) continue;
        glm::vec3 foot = sg.base, face(sg.w.x, 0.0f, sg.w.y), right(sg.w.y, 0.0f, -sg.w.x);
        if (rg.on) {
            const glm::dmat2 Ji = glm::inverse(rg.J);
            const glm::dvec2 p = rg.wp0 + Ji * (glm::dvec2(foot.x, foot.z) - rg.h0);
            const glm::dvec2 a = Ji * glm::dvec2(face.x, face.z), b = Ji * glm::dvec2(right.x, right.z);
            foot = glm::vec3(float(p.x), foot.y, float(p.y));
            face = glm::normalize(glm::vec3(float(a.x), 0.0f, float(a.y)));
            right = glm::normalize(glm::vec3(float(b.x), 0.0f, float(b.y)));
        }
        const uint32_t sid = prop_break::make_id(prop_break::Source::StopSign, uint32_t(&sg - g_signs.data()));
        if (prop_break::session_read().standing_whole(sid)) stop_sign(steel, red, white, foot, face, right);
        else if (prop_break::session_read().phase(sid) == prop_break::Phase::Fallen) post(steel, foot, right, face, 0.03f, 0.03f, -0.4f, kBreakAt);      // (its stump)
    }
    for (size_t i = c0; i < c1; ++i) {
        const St& s = st[i];
        // -- the post of the guard rail: a steel channel behind the beam (not across a side road's mouth) --
        if (!(mouth(i) & 2)) post(steel, s.p + s.sea * (kRail + 0.09f), s.dir, s.sea, 0.045f, 0.06f, -0.25f, 0.72f);
        // -- the beam, from every second station to the one 8 m on, seen from both sides --
        if (i % 2 == 0 && i + 2 < st.size() && !(mouth(i) & 2) && !(mouth(i + 1) & 2) && !(mouth(i + 2) & 2)) {
            const St& e = st[i + 2];
            for (int k = 0; k < 4; ++k) {
                auto at = [&](const St& q, int j) { return q.p + q.sea * (kRail - prof[j][0]) + up * prof[j][1]; };
                auto nr = [&](const St& q) {                      // the normal of this strip, toward the road
                    const float dy = prof[k + 1][1] - prof[k][1], dx = prof[k + 1][0] - prof[k][0];
                    return glm::normalize(-q.sea * dy - up * dx);
                };
                const glm::vec3 a = at(s, k), b = at(e, k), cc = at(e, k + 1), d = at(s, k + 1);
                const glm::vec3 n0 = nr(s), n1 = nr(e);
                quad(steel, a, b, cc, d, n0, n1, n1, n0);
                quad(steel, a, b, cc, d, -n0, -n1, -n1, -n0);
            }
        }
        // -- a street lamp on the landward side (near the launch site only: g_lamp) --
        //    (one that was struck down: its stump; one whose head was shot: dark - roadside_break.cpp)
        if (i < g_lamp.size() && g_lamp[i]) {
            const uint32_t id = prop_break::make_id(prop_break::Source::Lamp, uint32_t(i));
            if (prop_break::session_read().standing_whole(id)) street_lamp(pole, prop_break::session_read().dark(id) ? pole : lamp, s.p - s.sea * kLampSide, s.dir, s.sea, -0.3f);
            else post(pole, s.p - s.sea * kLampSide, s.dir, s.sea, 0.07f, 0.07f, -0.3f, kBreakAt);
        }
        // -- a reflector post on the landward side, every 48 m --
        if (i % 12 == 6 && !(mouth(i) & 1) && prop_break::session_read().standing_whole(prop_break::make_id(prop_break::Source::Reflector, uint32_t(i))))
            reflector_post(white, black, amber, s.p - s.sea * 6.7f, s.dir, s.sea, -0.2f);
    }
    if (!steel.idx.empty()) { finish(steel, -5, glm::vec3(0.56f, 0.58f, 0.60f)); out.push_back(std::move(steel)); }
    if (!white.idx.empty()) { finish(white, -1, glm::vec3(0.80f, 0.80f, 0.78f)); out.push_back(std::move(white)); }
    if (!black.idx.empty()) { finish(black, -1, glm::vec3(0.02f, 0.02f, 0.022f)); out.push_back(std::move(black)); }
    if (!amber.idx.empty()) { finish(amber, -1, glm::vec3(0.95f, 0.50f, 0.06f)); out.push_back(std::move(amber)); }
    if (!pole.idx.empty()) { finish(pole, -5, glm::vec3(0.34f, 0.36f, 0.38f)); out.push_back(std::move(pole)); }
    if (!red.idx.empty()) { finish(red, -1, glm::vec3(0.62f, 0.035f, 0.03f)); out.push_back(std::move(red)); }
    if (!kerb.idx.empty()) { finish(kerb, -1, glm::vec3(0.40f, 0.395f, 0.375f));      /* (2026-12-05: concrete ~0.40; it was 0.60) */ out.push_back(std::move(kerb)); }
    if (!pave.idx.empty()) { finish(pave, -1, glm::vec3(0.40f, 0.39f, 0.37f)); out.push_back(std::move(pave)); }
    if (!lamp.idx.empty()) {
        finish(lamp, -1, glm::vec3(1.0f, 0.96f, 0.86f));
        lamp.emissive = glm::vec3(3.4f, 3.2f, 2.7f); lamp.full_emissive = true;
        out.push_back(std::move(lamp));
    }
}

// ---------------------------------------------------------------- WHAT BREAKS (2026-12-04)
// The road's breakable things for roadside_break.cpp (roadside_props.h): road signs (g_rs), the stop signs
// (g_signs), street lamps and reflector posts (by station). A thing that is not standing whole is left out of its
// chunk above (a fallen one leaves its stump) and drawn as a piece of its own; its chunk is made again when that
// changes (VulkanEngine::hw_chunk_remake). The track's pieces have chunks of their own: kTrackId + cell.
constexpr int kTrackId = 3 << 20;
constexpr float kTrackLoad = 700.0f, kTrackFree = 900.0f;
bool stop_sign_fell(const StopSign& sg) { return prop_break::session_read().phase(prop_break::make_id(prop_break::Source::StopSign, uint32_t(&sg - g_signs.data()))) == prop_break::Phase::Fallen; }
bool lamp_fell(size_t i) { return prop_break::session_read().phase(prop_break::make_id(prop_break::Source::Lamp, uint32_t(i))) == prop_break::Phase::Fallen; }
bool has_reflector(size_t i) { return i < g_st.size() && i % 12 == 6 && !(i < g_mouth.size() && (g_mouth[i] & 1)); }
void finish_piece(std::vector<game::LevelMesh>& out, game::LevelMesh& m, int tex, glm::vec3 tint, glm::vec3 glow = glm::vec3(0.0f)) {
    if (m.idx.empty()) return;
    finish(m, tex, tint); m.emissive = glow;
    out.push_back(std::move(m));
}

}  // namespace

namespace roadside {

using prop_break::Kind;
using prop_break::Source;

static bool road_item_of(uint32_t id, Item& it) {
    const uint32_t i = prop_break::index_of(id);
    it = Item{}; it.id = id;
    switch (prop_break::source_of(id)) {
    case Source::RoadSign: {
        if (i >= g_rs.size()) return false;
        const SignRec& q = g_rs[i];
        it.kind = (q.L.posts == 2 || q.L.w > 1.3f) ? Kind::SignBoard : Kind::SignPlate;
        it.o = q.o; it.az = glm::vec3(q.s.face.x, 0.0f, q.s.face.y); it.ax = glm::vec3(q.s.face.y, 0.0f, -q.s.face.x);
        it.posts = q.L.posts; it.post_x[0] = q.L.post_x[0]; it.post_x[1] = q.L.post_x[1];
        it.post_r = q.L.posts == 2 ? 0.055f : 0.04f;
        it.post_y0 = -std::max(q.ground[0], q.L.posts == 2 ? q.ground[1] : q.ground[0]);
        it.post_y1 = q.L.y0 + q.L.h - 0.04f;
        const float lo = q.L.plate_h > 0.0f ? q.L.y0 - 0.06f - q.L.plate_h : q.L.y0, hi = q.L.y0 + q.L.h;
        it.plate_c = glm::vec3(0.0f, 0.5f * (lo + hi), 0.012f); it.plate_h = glm::vec3(0.5f * std::max(q.L.w, q.L.plate_w), 0.5f * (hi - lo), 0.014f);
        it.com_h = 0.6f * it.plate_c.y + 0.4f * 0.5f * it.post_y1 - it.post_y0; it.len = it.post_y1 - it.post_y0;
        return true;
    }
    case Source::StopSign: {
        if (i >= g_signs.size()) return false;
        const StopSign& sg = g_signs[i];
        it.kind = Kind::SignPlate;
        it.o = sg.base; it.az = glm::vec3(sg.w.x, 0.0f, sg.w.y); it.ax = glm::vec3(sg.w.y, 0.0f, -sg.w.x);
        it.post_r = 0.03f; it.post_y0 = 0.0f; it.post_y1 = kSignHigh + 0.30f;
        it.plate_c = glm::vec3(0.0f, kSignHigh, 0.036f); it.plate_h = glm::vec3(0.375f, 0.375f, 0.012f);
        it.com_h = 1.7f; it.len = it.post_y1;
        return true;
    }
    case Source::Lamp: {
        if (i >= g_lamp.size() || !g_lamp[i] || i >= g_st.size()) return false;
        const St& s = g_st[i];
        it.kind = Kind::LampPost;
        it.o = s.p - s.sea * kLampSide; it.ax = s.dir; it.az = s.sea;
        it.post_r = 0.07f; it.post_y0 = 0.0f; it.post_y1 = kLampHigh;
        it.head_c = glm::vec3(0.0f, kLampHigh - 0.04f, kLampArm - 0.22f); it.head_h = glm::vec3(0.19f, 0.09f, 0.36f);
        it.com_h = 4.4f; it.len = kLampHigh;
        return true;
    }
    case Source::Reflector: {
        if (!has_reflector(i)) return false;
        const St& s = g_st[i];
        it.kind = Kind::ReflectorPost;
        it.o = s.p - s.sea * 6.7f; it.ax = s.dir; it.az = s.sea;
        it.post_r = 0.06f; it.post_y0 = 0.0f; it.post_y1 = 1.05f;
        it.com_h = 0.55f; it.len = 1.05f;
        return true;
    }
    default: return false;
    }
}

bool road_item(uint32_t id, Item& out) { return globe::current().home && road_item_of(id, out); }

void road_items_near(glm::vec3 at, float reach, std::vector<Item>& out) {
    if (!globe::current().home) return;
    auto near_at = [&](glm::vec3 p) { return std::abs(p.x - at.x) < reach && std::abs(p.z - at.z) < reach; };
    Item it;
    for (size_t i = 0; i < g_rs.size(); ++i) if (near_at(g_rs[i].o) && road_item_of(prop_break::make_id(Source::RoadSign, uint32_t(i)), it)) out.push_back(it);
    for (size_t i = 0; i < g_signs.size(); ++i) if (near_at(g_signs[i].base) && road_item_of(prop_break::make_id(Source::StopSign, uint32_t(i)), it)) out.push_back(it);
    if (g_st.empty()) return;
    // (the stations near `at`: 4 m apart along the road - look round the nearest only where the road comes near)
    for (size_t i = 0; i < g_st.size(); ++i) {
        if (!near_at(g_st[i].p)) { if (std::abs(g_st[i].p.x - at.x) > reach + 400.0f || std::abs(g_st[i].p.z - at.z) > reach + 400.0f) i += 60; continue; }
        if (i < g_lamp.size() && g_lamp[i] && road_item_of(prop_break::make_id(Source::Lamp, uint32_t(i)), it)) out.push_back(it);
        if (has_reflector(i) && road_item_of(prop_break::make_id(Source::Reflector, uint32_t(i)), it)) out.push_back(it);
    }
}

void road_piece(uint32_t id, bool whole, std::vector<game::LevelMesh>& meshes, std::vector<PhysicsWorld::StaticBox>& boxes) {
    Item it;
    if (!road_item_of(id, it)) return;
    const uint32_t i = prop_break::index_of(id);
    const glm::vec3 X(1.0f, 0.0f, 0.0f), Z(0.0f, 0.0f, 1.0f), O(0.0f);
    float from = whole ? it.post_y0 - 0.3f : it.post_y0 + kBreakAt;
    switch (prop_break::source_of(id)) {
    case Source::RoadSign: {
        const SignRec& q = g_rs[i];
        float g[2] = { q.ground[0], q.ground[1] };
        if (!whole) for (int k = 0; k < 2; ++k) g[k] -= 0.6f + kBreakAt;
        game::LevelMesh m[sign_kit::kCols];
        sign_kit::build(q.s, q.L, O, Z, X, g, m);
        sign_finish(m, meshes);
        for (int k = 0; k < q.L.posts; ++k) {
            const float y0 = -g[k] - 0.6f, y1 = it.post_y1;
            boxes.push_back({ glm::vec3(q.L.post_x[k], 0.5f * (y0 + y1), -(it.post_r + 0.004f)), glm::vec3(it.post_r, 0.5f * (y1 - y0), it.post_r) });
        }
        boxes.push_back({ it.plate_c, it.plate_h });
        break;
    }
    case Source::StopSign: {
        game::LevelMesh steel, red, white;
        stop_sign(steel, red, white, O, Z, X, from);
        finish_piece(meshes, steel, -5, glm::vec3(0.56f, 0.58f, 0.60f));
        finish_piece(meshes, red, -1, glm::vec3(0.62f, 0.035f, 0.03f));
        finish_piece(meshes, white, -1, glm::vec3(0.80f, 0.80f, 0.78f));
        boxes.push_back({ glm::vec3(0.0f, 0.5f * (from + it.post_y1), 0.0f), glm::vec3(0.03f, 0.5f * (it.post_y1 - from), 0.03f) });
        boxes.push_back({ it.plate_c, it.plate_h });
        break;
    }
    case Source::Lamp: {
        game::LevelMesh pole, lit;
        const bool dark = !whole || prop_break::session_read().dark(id);
        street_lamp(pole, dark ? pole : lit, O, X, Z, from);
        finish_piece(meshes, pole, -5, glm::vec3(0.34f, 0.36f, 0.38f));
        if (!lit.idx.empty()) { finish(lit, -1, glm::vec3(1.0f, 0.96f, 0.86f)); lit.emissive = glm::vec3(3.4f, 3.2f, 2.7f); lit.full_emissive = true; meshes.push_back(std::move(lit)); }
        boxes.push_back({ glm::vec3(0.0f, 0.5f * (from + kLampHigh), 0.0f), glm::vec3(0.07f, 0.5f * (kLampHigh - from), 0.07f) });
        boxes.push_back({ glm::vec3(0.0f, kLampHigh, 0.5f * kLampArm), glm::vec3(0.05f, 0.04f, 0.5f * kLampArm) });
        boxes.push_back({ it.head_c, it.head_h });
        break;
    }
    case Source::Reflector: {
        game::LevelMesh white, black, amber;
        reflector_post(white, black, amber, O, X, Z, from);
        finish_piece(meshes, white, -1, glm::vec3(0.80f, 0.80f, 0.78f));
        finish_piece(meshes, black, -1, glm::vec3(0.02f, 0.02f, 0.022f));
        finish_piece(meshes, amber, -1, glm::vec3(0.95f, 0.50f, 0.06f));
        boxes.push_back({ glm::vec3(0.0f, 0.5f * (from + 1.05f), 0.0f), glm::vec3(0.06f, 0.5f * (1.05f - from), 0.022f) });
        break;
    }
    default: break;
    }
}

int road_chunk_of(uint32_t id) {
    const uint32_t i = prop_break::index_of(id);
    switch (prop_break::source_of(id)) {
    case Source::RoadSign:
        for (size_t c = 0; c < g_rs_cells.size(); ++c) for (int k : g_rs_cells[c].signs) if (uint32_t(k) == i) return kSignId + int(c);
        return -1;
    case Source::StopSign: return i < g_signs.size() && g_signs[i].station >= 0 ? int(size_t(g_signs[i].station) / kStretch) : -1;
    case Source::Lamp: case Source::Reflector: return int(i / kStretch);
    case Source::TrackPost: case Source::TrackBoard: case Source::TrackBale: return track_cell_of(id) >= 0 ? kTrackId + track_cell_of(id) : -1;
    default: return -1;
    }
}

}  // namespace roadside

namespace { uint32_t g_serial = 0; }       // the chart the stretches are laid out in (globe::chart_serial)
void road_probe_log(const std::function<float(float, float)>& drawn, const std::function<float(float, float)>& car,
                    const std::function<std::string(float, float)>& explain);      // (bridges.cpp: VIBE_LOG_ROAD_PROBE)

// The meshes of roadside chunk `id` (a stretch, a lane's wall, a cell of signs, a cell of the track's pieces).
static void hw_build_chunk(int id, std::vector<game::LevelMesh>& lms, const globe::Ring& rg, const lane_edge::Ground& lane_ground) {
    if (id >= kTrackId) roadside::track_cell_meshes(id - kTrackId, lms);
    else if (id >= kSignId) build_sign_cell(size_t(id - kSignId), lms, rg);
    else if (id >= kLaneId) lane_edge::build_stretch(size_t(id - kLaneId), lane_ground, lms);
    else build_stretch(size_t(id), lms, rg);
}

// A CHUNK MADE ON A WORKER (2026-12-05, "slowdowns when loading assets during the game"). Making a
// stretch was 8 - 12 ms on the frame thread every ~4 s at 60 m/s: its meshes, then for each mesh the
// levels of detail (mesh_lod.h: the whole mesh hashed, the cache file read - or the levels made).
// Now a streaming job (jobs::Background) does both: the meshes from the road's line, moved to their
// own origin, and every mesh's levels; the frame thread only hands the result to make_mesh_part
// (the levels stashed for it: stash_mesh_lods, so it neither hashes nor reads) and the async uploads.
// One chunk in the making at a time, one put in a frame. What breaks beside the road is the main
// thread's (prop_break::Session): the job reads a copy taken when it starts (session_read), and a
// result made before something broke - the session's gen() moved on - or for another chart is
// dropped and made again. A chunk remade because something in it broke (roadside_break.cpp) is still
// made at once: hw_chunk_remake without a prepared result.
struct HwBuilt {
    int id = -1;
    std::vector<game::LevelMesh> lms;
    std::vector<MeshLods> lods;            // (one per mesh; levels 0: none)
    glm::vec3 org{0.0f};
    uint32_t serial = 0, gen = 0;
    float ms = 0.0f;                       // (the worker's time: VIBE_LOG_HIGHWAY)
};
namespace {
std::future<HwBuilt> g_hw_job;             // (the chunk being made)
HwBuilt* g_hw_ready = nullptr;             // (hw_chunk_remake takes this one when its id matches)
// (2026-12-05: a chunk made again because something in it broke - roadside_break.cpp - was made whole on the frame
//  thread, its levels of detail too: a new mesh, so the LOD cache missed and simplified it there - 35 - 83 ms frames
//  when a car took down a sign or a lamp. Now it is made at once WITHOUT levels (the car is beside it: drawn whole costs
//  nothing there) and queued here; the worker makes it again with its levels and that one takes its place.)
std::vector<int> g_hw_relod;
int g_hw_relod_job = -1;                    // (the chunk the worker is making again for its levels)
}
static HwBuilt hw_build_async(int id, globe::Ring rg, lane_edge::Ground lane_ground, std::shared_ptr<const prop_break::Session> view,
                              uint32_t serial, uint32_t gen) {
    jobs::Background bg;
    CPU_SCOPE("+hw-build");
    const auto t0 = std::chrono::steady_clock::now();
    prop_break::t_session_view = view.get();
    HwBuilt b;
    b.id = id; b.serial = serial; b.gen = gen;
    hw_build_chunk(id, b.lms, rg, lane_ground);
    prop_break::t_session_view = nullptr;
    // (the vertices relative to a point of the chunk's own: see hw_chunk_remake)
    if (!b.lms.empty() && !b.lms[0].verts.empty()) b.org = glm::round(b.lms[0].verts[0].p);
    static const bool no_lod = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
    b.lods.resize(b.lms.size());
    for (size_t k = 0; k < b.lms.size(); ++k) {
        game::LevelMesh& lm = b.lms[k];
        for (auto& v : lm.verts) v.p -= b.org;
        lm.bmin -= b.org; lm.bmax -= b.org;
        // (the same test make_mesh_part makes before it asks for levels; a sign cell is drawn whole: none)
        if (!(id >= kSignId && id < kTrackId) && !no_lod && !lm.sway && lm.tex_albedo != -3 && !lm.verts.empty() && !lm.idx.empty())
            b.lods[k] = build_mesh_lods_cached(reinterpret_cast<const Vertex*>(lm.verts.data()), lm.verts.size(), lm.idx.data(), lm.idx.size());
    }
    b.ms = float(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return b;
}

// The engine's coordinates have just shifted by whole tiles (old = new + s): every part's
// transform takes the shift, now - a frame later the rail would be drawn 6 km off for a frame.
void VulkanEngine::hw_objects_shift(glm::dvec2 s) {
    const glm::vec3 sh(-float(s.x), 0.0f, -float(s.y));
    if (s != glm::dvec2(0.0)) {
        for (auto& ch : hw_chunks_)
            for (CastleMeshGpu& g : ch.second) {
                g.xf = glm::translate(glm::mat4(1.0f), sh) * g.xf;
                g.xf_prev = g.xf;
                g.bmin += sh; g.bmax += sh;
            }
        ++hw_gen_;                             // (the ray-tracing structure takes the new places)
    }
    g_serial = globe::chart_serial();
}

// Once a frame (game_loop.cpp): frees the stretches left behind, makes the nearest one that is
// wanted and missing.
void VulkanEngine::hw_objects_poll() {
    // (2026-12-05: timed by step - an 83 ms hw-objects frame on a long drive had none of the steps below named)
    { CPU_SCOPE("+hw-break"); rbreak_tick(last_frame_dt_); }          // (what breaks beside the road: cars that strike it, its loose pieces - roadside_break.cpp)
    // What was freed waits out the frames in flight.
    for (auto it = hw_retired_.begin(); it != hw_retired_.end();) {
        if (--it->first > 0) { ++it; continue; }
        CPU_SCOPE("+hw-free");
        destroy_mesh_parts(it->second);
        it = hw_retired_.erase(it);
    }
    if (!highway::ready() || !scene_desc_set_) return;
    if (!g_st_made) {
        if (!launch_site_placed_) return;            // (the lamps stand by the launch site: it has to be there)
        CPU_SCOPE("+hw-stations");
        make_stations(launch_pad_, rt_.water_level);
    }
    // The ground as it is drawn: the home tile's own heights, the formula with the road's shelf beyond it.
    const lane_edge::Ground lane_ground = [this](float x, float z) {
        return (!terrain_data_.heights.empty() && std::abs(x) < 1020.0f && std::abs(z) < 1020.0f) ? sample_terrain_height(x, z) : world_ground_height(x, z, rt_.water_level, 9);
    };
    // VIBE_LOG_ROAD_PROBE=1: once, every road walked - the land as drawn against the road's surface, and steps under a car's wheels (bridges.cpp road_probe_log)
    if (static bool probed = false; !probed && std::getenv("VIBE_LOG_ROAD_PROBE") && globe::current().home) {
        probed = true;
        road_probe_log([&](float x, float z) { const float h = lane_ground(x, z); return h + raymarch_ground_relief(x, z, h, rt_.water_level); },
                       [this](float x, float z) { return car_ground(x, z); },
                       [&](float x, float z) {
                           // (what makes the ground there: the home tile or the formula, the land before the roads, the road's
                           //  shelf, a region's stored ground, the close relief, a car's ground; the nearest road line)
                           const float wl = rt_.water_level;
                           const bool tile = !terrain_data_.heights.empty() && std::abs(x) < 1020.0f && std::abs(z) < 1020.0f;
                           const float nat = world_ground_height_natural(x, z, wl, 9), wg = world_ground_height(x, z, wl, 9);
                           const float lg = lane_ground(x, z), rel = raymarch_ground_relief(x, z, lg, wl), rd = region::ground_delta(x, z);
                           float d = 0.0f, hh = 0.0f, s = 0.0f, dk = 0.0f; int li = -1;
                           const bool nr = highway::nearest(x, z, 64.0f, d, hh, s, li);
                           const bool on_dk = highway::deck(x, z, dk);
                           char b[400];
                           std::snprintf(b, sizeof(b), "%s land %.2f, formula %.2f (region %.2f), drawn %.2f + relief %.2f, car %.2f; nearest line %d d %.2f (x k %.2f m) h %.2f s %.0f; deck %s %.2f; distance %.2f",
                                         tile ? "tile" : "formula", double(nat), double(wg), double(rd), double(lg), double(rel), double(car_ground(x, z)),
                                         nr ? li : -1, double(d), nr ? double(d * highway::line_width(li)) : 0.0, double(hh), double(s), on_dk ? "yes" : "no", double(dk), double(highway::distance(x, z)));
                           return std::string(b);
                       });
    }
    if (!lane_edge::made()) {
        CPU_SCOPE("+hw-lane-make");
        // (no wall across the castle car park's entrance: terrain.h kCastlePark)
        lane_edge::make(lane_ground, [](float x, float z) { return x > kCastlePark[0] - 4.0f && x < kCastlePark[2] + 4.0f && z > kCastlePark[1] - 4.0f && z < kCastlePark[3] + 4.0f; });
        lane_rock_cols_ = lane_edge::walker_boxes();          // (solid for a walker: props.cpp)
    }
    if (!g_rs_made) {
        CPU_SCOPE("+hw-signs-make");
        // (the ground as drawn from close by: the home tile's own heights; beyond it every octave of the formula and its close relief)
        const int oct = std::clamp(rt_.terrain_raymarch_octaves, 4, 24);
        const float wl = rt_.water_level;
        signs_make(wl, [&](float x, float z) {
            if (!terrain_data_.heights.empty() && std::abs(x) < 1020.0f && std::abs(z) < 1020.0f) return sample_terrain_height(x, z);
            const float h = world_ground_height(x, z, wl, oct);
            return h + std::max(0.0f, raymarch_ground_relief(x, z, h, wl));
        });
    }
    // VIBE_TEST_HIGHWAY_RIDE=<m/s>: carries the player along the coast road (tests the streaming).
    {
        static const char* ride = std::getenv("VIBE_TEST_HIGHWAY_RIDE");
        if (ride) {
            // ("<m/s>[,<start, metres along>]")
            static float along = [] { const char* c = std::strchr(std::getenv("VIBE_TEST_HIGHWAY_RIDE"), ','); return c ? float(std::atof(c + 1)) : -3000.0f; }();
            along += float(std::atof(ride)) / 60.0f;
            glm::vec3 rp; glm::vec2 rd;
            if (highway::point_along(along, rp, rd)) {
                // (the road's points are home coordinates: into the chart the engine is in)
                const globe::Chart& rc = globe::current();
                if (!rc.home) { static const globe::Chart hc; const glm::dvec2 q = globe::to_chart(rc, globe::to_planet(hc, double(rp.x), double(rp.z))); rp.x = float(q.x); rp.z = float(q.y); }
                player_.position = rp + glm::vec3(0.0f, 1.0f, 0.0f);
            }
            if (frame_number_ % 120 == 0) log::infof("highway ride: %.0f m along, %zu stretches loaded, %zu waiting to be freed", double(along), hw_chunks_.size(), hw_retired_.size());
        }
    }
    const globe::Ring rg = globe::ring_now();
    const bool here = (globe::current().home || rg.on) && !g_st.empty();
    const bool lane_here = globe::current().home && lane_edge::stretch_count() > 0;      // (the walls: home's chart only)
    glm::vec3 eye = player_.eye_position();
    if (rg.on) { const glm::dvec2 h = rg.to_home(glm::dvec2(eye.x, eye.z)); eye.x = float(h.x); eye.z = float(h.y); }      // (the stations are in home coordinates)
    // Another chart: other coordinates. A shift by whole tiles has been dealt with already, in
    // the step it happened in (hw_objects_shift, from globe_enter): the parts were moved. Any
    // other change (a site's chart, a high one): what was made is freed and made again.
    const bool rechart = g_serial != globe::chart_serial();
    g_serial = globe::chart_serial();
    // Free: everything when home is left, otherwise what is beyond kFree.
    for (size_t k = 0; k < hw_chunks_.size();) {
        const int id = hw_chunks_[k].first;
        const bool track = id >= kTrackId, sign = !track && id >= kSignId, lane = !sign && !track && id >= kLaneId;
        const glm::vec3 m = track ? roadside::track_cell_middle(id - kTrackId) : sign ? sign_cell_middle(size_t(id - kSignId)) : lane ? lane_edge::stretch_middle(size_t(id - kLaneId)) : stretch_middle(size_t(id));
        if ((lane || track ? lane_here : here) && !rechart && glm::distance(glm::vec2(m.x, m.z), glm::vec2(eye.x, eye.z)) < (track ? kTrackFree : sign ? kSignFree : lane ? kLaneFree : kFree) && eye.y - m.y < 2500.0f) { ++k; continue; }
        hw_retired_.emplace_back(12, std::move(hw_chunks_[k].second));
        hw_chunks_.erase(hw_chunks_.begin() + ptrdiff_t(k));
        ++hw_gen_;
    }
    if ((!here && !lane_here) || !hw_retired_.empty()) return;
    // Make: the nearest missing stretch within kLoad, one a frame.
    int want = -1; float best = kLoad;
    const size_t n = here ? stretch_count() : 0;
    // (a wall's stretch first: it is only wanted when the player is near it)
    for (size_t c = 0; lane_here && c < lane_edge::stretch_count(); ++c) {
        if (!lane_edge::stretch_has_wall(c)) continue;
        const glm::vec3 m = lane_edge::stretch_middle(c);
        const float d = glm::distance(glm::vec2(m.x, m.z), glm::vec2(eye.x, eye.z));
        if (d >= std::min(best, kLaneLoad) || eye.y - m.y > 600.0f) continue;
        bool have = false;
        for (const auto& ch : hw_chunks_) if (ch.first == kLaneId + int(c)) { have = true; break; }
        if (!have) { want = kLaneId + int(c); best = d; }
    }
    for (size_t c = 0; want < 0 && c < n; ++c) {
        const glm::vec3 m = stretch_middle(c);
        if (eye.y - m.y > 2000.0f) break;
        const float d = glm::distance(glm::vec2(m.x, m.z), glm::vec2(eye.x, eye.z));
        if (d >= best) continue;
        bool have = false;
        for (const auto& ch : hw_chunks_) if (ch.first == int(c)) { have = true; break; }
        if (!have) { want = int(c); best = d; }
    }
    // (a cell of road signs: when no stretch is wanted - they are read from near by)
    for (size_t c = 0; want < 0 && here && c < g_rs_cells.size(); ++c) {
        const glm::vec3 m = sign_cell_middle(c);
        const float d = glm::distance(glm::vec2(m.x, m.z), glm::vec2(eye.x, eye.z));
        if (d >= std::min(best, kSignLoad) || eye.y - m.y > 1200.0f) continue;
        bool have = false;
        for (const auto& ch : hw_chunks_) if (ch.first == kSignId + int(c)) { have = true; break; }
        if (!have) { want = kSignId + int(c); best = d; }
    }
    // (a cell of the race track's breakable pieces - the track's posts, boards, bales: roadside_break.cpp)
    for (int c = 0; want < 0 && globe::current().home && c < roadside::track_cells(); ++c) {
        const glm::vec3 m = roadside::track_cell_middle(c);
        const float d = glm::distance(glm::vec2(m.x, m.z), glm::vec2(eye.x, eye.z));
        if (d >= std::min(best, kTrackLoad) || eye.y - m.y > 800.0f) continue;
        bool have = false;
        for (const auto& ch : hw_chunks_) if (ch.first == kTrackId + c) { have = true; break; }
        if (!have) { want = kTrackId + c; best = d; }
    }
    // A chunk the worker has finished: put in (one a frame), unless the world moved on under it.
    if (g_hw_job.valid() && g_hw_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        HwBuilt b = g_hw_job.get();
        bool have = false;
        for (const auto& ch : hw_chunks_) if (ch.first == b.id) { have = true; break; }
        const bool relod = b.id == g_hw_relod_job;
        g_hw_relod_job = -1;
        if ((relod ? have : !have) && b.serial == globe::chart_serial() && b.gen == prop_break::session().gen()) {
            CPU_SCOPE("+hw-commit");
            g_hw_ready = &b;
            hw_chunk_remake(b.id);
            g_hw_ready = nullptr;
            static const bool verbose = std::getenv("VIBE_LOG_HIGHWAY") != nullptr;
            if (verbose) log::infof("highway: chunk %d built on a worker in %.1f ms", b.id, double(b.ms));
            return;
        }
        if (relod && have && std::find(g_hw_relod.begin(), g_hw_relod.end(), b.id) == g_hw_relod.end()) g_hw_relod.push_back(b.id);      // (the world moved on: again)
    }
    if (g_hw_job.valid()) return;
    static const bool sync = std::getenv("VIBE_HW_SYNC") != nullptr;      // VIBE_HW_SYNC=1: chunks made on the frame thread as before (A/B of the stall)
    while (want < 0 && !sync && !g_hw_relod.empty()) {
        const int id = g_hw_relod.front();
        g_hw_relod.erase(g_hw_relod.begin());
        for (const auto& ch : hw_chunks_) if (ch.first == id) { want = id; g_hw_relod_job = id; break; }
    }
    if (want < 0) return;
    if (sync) { hw_chunk_remake(want); return; }
    const lane_edge::Ground lg = [this](float x, float z) {
        return (!terrain_data_.heights.empty() && std::abs(x) < 1020.0f && std::abs(z) < 1020.0f) ? sample_terrain_height(x, z) : world_ground_height(x, z, rt_.water_level, 9);
    };
    g_hw_job = std::async(std::launch::async, hw_build_async, want, rg, lg, std::make_shared<const prop_break::Session>(prop_break::session()),
                          globe::chart_serial(), prop_break::session().gen());
}

// Makes roadside chunk `id` (hw_build_chunk) and puts it in: in the place of the one that has that id (that one
// waits out the frames in flight), or as a new one. Also when something in it broke (roadside_break.cpp).
void VulkanEngine::hw_chunk_remake(int want) {
    const lane_edge::Ground lane_ground = [this](float x, float z) {
        return (!terrain_data_.heights.empty() && std::abs(x) < 1020.0f && std::abs(z) < 1020.0f) ? sample_terrain_height(x, z) : world_ground_height(x, z, rt_.water_level, 9);
    };
    std::vector<game::LevelMesh> lms;
    // A stretch's vertices are kept relative to a point of its own (small numbers: exact to a
    // hundredth of a millimetre) and placed by the part's transform - always, so that a part
    // is drawn and traced the same way whether or not the engine has re-centred since.
    glm::vec3 org(0.0f);
    HwBuilt* pre = g_hw_ready && g_hw_ready->id == want ? g_hw_ready : nullptr;      // (made on a worker: moved and its levels made)
    if (pre) { lms = std::move(pre->lms); org = pre->org; }
    else {
        CPU_SCOPE("+hw-remake-build");
        hw_build_chunk(want, lms, globe::ring_now(), lane_ground);
        if (!lms.empty() && !lms[0].verts.empty()) org = glm::round(lms[0].verts[0].p);
    }
    bool present = false;
    for (const auto& ch : hw_chunks_) if (ch.first == want) { present = true; break; }
    const bool sign_cell = want >= kSignId && want < kTrackId;      // (drawn whole: lod_levels = 0 below - its levels were made and thrown away)
    const bool quick = !pre && present && !sign_cell;      // (made again after a break: no levels now - g_hw_relod)
    std::vector<CastleMeshGpu> parts;
    CPU_SCOPE("+hw-remake-parts");
    GpuAsyncBatch upload_batch(device_, graphics_queue_, graphics_queue_family_);      // (mesh.h: the parts' uploads and BLAS builds in one submit - 2026-12-08)
    static const bool no_lod = std::getenv("VIBE_NO_MESH_LOD") != nullptr;
    auto asks_levels = [&](const game::LevelMesh& lm) { return !no_lod && !lm.sway && lm.tex_albedo != -3; };      // (make_mesh_part's test: a stash it would not take must not be left)
    for (size_t k = 0; k < lms.size(); ++k) {
        game::LevelMesh& lm = lms[k];
        if (!pre) {
            for (auto& v : lm.verts) v.p -= org;
            lm.bmin -= org; lm.bmax -= org;
            if ((quick || sign_cell) && asks_levels(lm)) stash_mesh_lods(reinterpret_cast<const Vertex*>(lm.verts.data()), lm.verts.size(), lm.idx.data(), lm.idx.size(), MeshLods{});
        } else if (k < pre->lods.size() && (pre->lods[k].levels > 0 || sign_cell) && asks_levels(lm))
            stash_mesh_lods(reinterpret_cast<const Vertex*>(lm.verts.data()), lm.verts.size(), lm.idx.data(), lm.idx.size(), std::move(pre->lods[k]));
        CastleMeshGpu g = make_mesh_part(lm);
        // (signs round 2: a sign is drawn whole at any distance - its lettering is geometry, and the coarser index
        //  levels of mesh_lod.h took triangles out of the letters from 18 m: boards could not be read)
        if (want >= kSignId && want < kTrackId) g.lod_levels = 0;
        g.xf = glm::translate(glm::mat4(1.0f), org);
        g.xf_prev = g.xf;
        g.bmin += org; g.bmax += org;
        parts.push_back(std::move(g));
    }
    { CPU_SCOPE("+hw-remake-blas"); build_mesh_part_blas(parts); }
    bool swapped = false;
    for (auto& ch : hw_chunks_)
        if (ch.first == want) { hw_retired_.emplace_back(12, std::move(ch.second)); ch.second = std::move(parts); swapped = true; break; }
    if (!swapped) hw_chunks_.emplace_back(want, std::move(parts));
    if (quick && std::find(g_hw_relod.begin(), g_hw_relod.end(), want) == g_hw_relod.end()) g_hw_relod.push_back(want);
    ++hw_gen_;
    static const bool verbose = std::getenv("VIBE_LOG_HIGHWAY") != nullptr;
    if (verbose) log::infof("highway: stretch %d %s (%zu loaded, %zu waiting to be freed)", want, swapped ? "made again" : "made", hw_chunks_.size(), hw_retired_.size());
}

// The guard rail within `reach` of a place, as boxes for the physics (home's chart): one per
// 4 m of rail, turned along the road.
void VulkanEngine::hw_rail_boxes(glm::vec3 at, float reach, std::vector<PhysicsWorld::OrientedBox>& out) const {
    if (!globe::current().home) return;
    lane_edge::car_boxes(at, reach, out);          // (a narrow road's dry-stone wall: lane_edge.cpp)
    if (!g_st_made || g_st.size() < 2) return;
    // (the stop sign's post: thicker than it is, as the rail - a fast car's corner must not pass it between two steps)
    for (const StopSign& sg : g_signs)
        if (std::abs(sg.base.x - at.x) < reach && std::abs(sg.base.z - at.z) < reach && !stop_sign_fell(sg) && prop_break::session().solid_for_cars(prop_break::make_id(prop_break::Source::StopSign, uint32_t(&sg - g_signs.data()))))
            out.push_back({ sg.base + glm::vec3(0.0f, 1.25f, 0.0f), glm::vec3(roadside::kCarPostHalf, 1.30f, roadside::kCarPostHalf), 0.0f });
    sign_post_boxes(at, reach, roadside::kCarPostHalf, out, true);          // (the road signs' posts, as thick)
    // (the street lamps' poles: a car too slow to snap one is stopped by it - roadside_break.cpp takes the faster ones down first)
    for (size_t i = 0; i < g_lamp.size() && i < g_st.size(); ++i) {
        if (!g_lamp[i]) continue;
        const glm::vec3 b = g_st[i].p - g_st[i].sea * kLampSide;
        if (std::abs(b.x - at.x) > reach || std::abs(b.z - at.z) > reach || lamp_fell(i) || !prop_break::session().solid_for_cars(prop_break::make_id(prop_break::Source::Lamp, uint32_t(i)))) continue;
        out.push_back({ b + glm::vec3(0.0f, 0.5f * kLampHigh, 0.0f), glm::vec3(roadside::kCarLampHalf, 0.5f * kLampHigh, roadside::kCarLampHalf), 0.0f });
    }
    roadside::track_boxes(at, reach, out);           // (the race track's corner boards and bales that stand: roadside_break.cpp)
    for (size_t i = 0; i + 1 < g_st.size(); ++i) {
        const St& s = g_st[i];
        if (std::abs(s.p.x - at.x) > reach || std::abs(s.p.z - at.z) > reach) continue;
        if ((g_mouth[i] & 2) || (g_mouth[i + 1] & 2)) continue;      // (no rail across a side road's mouth)
        const St& e = g_st[i + 1];
        const glm::vec3 a = s.p + s.sea * 6.35f, b = e.p + e.sea * 6.35f;
        const glm::vec3 d = b - a;
        const float len = glm::length(glm::vec2(d.x, d.z));
        if (len < 0.5f || len > 6.0f) continue;
        // (a box's own z axis along the rail: turned about the vertical by atan2(dx, dz).
        //  For a car it is 40 cm thick, grown away from the road - the face toward the road is
        //  where the rail's is: a sheet of 12 cm let a fast car's corner through between two
        //  physics steps, and what got through was held. And a little higher than the rail, so
        //  a body leaning over it meets a face, not the top edge. Each box runs a hand's width
        //  into the next: no gap at a bend.)
        const glm::vec3 out_dir = glm::normalize(s.sea + e.sea);
        out.push_back({ 0.5f * (a + b) + glm::vec3(0.0f, 0.50f, 0.0f) + out_dir * 0.14f, glm::vec3(0.20f, 0.46f, 0.5f * len + 0.10f), std::atan2(d.x, d.z) });
    }
}

// The street lamps' poles near `at`, as boxes (for bolts: combat.cpp).
void VulkanEngine::hw_pole_boxes(glm::vec3 at, float reach, std::vector<PhysicsWorld::OrientedBox>& out) const {
    if (!globe::current().home) return;
    for (const StopSign& sg : g_signs)       // (the stop signs')
        if (std::abs(sg.base.x - at.x) < reach && std::abs(sg.base.z - at.z) < reach && !stop_sign_fell(sg))
            out.push_back({ sg.base + glm::vec3(0.0f, 1.25f, 0.0f), glm::vec3(0.05f, 1.30f, 0.05f), 0.0f });
    sign_post_boxes(at, reach, 0.05f, out);
    for (size_t i = 0; i < g_lamp.size() && i < g_st.size(); ++i) {
        if (!g_lamp[i]) continue;
        const glm::vec3 b = g_st[i].p - g_st[i].sea * kLampSide;
        if (std::abs(b.x - at.x) > reach || std::abs(b.z - at.z) > reach || lamp_fell(i)) continue;
        out.push_back({ b + glm::vec3(0.0f, 0.5f * kLampHigh, 0.0f), glm::vec3(0.09f, 0.5f * kLampHigh, 0.09f), 0.0f });
    }
}

// The road's street lamps within `reach` of the eye, for the scene's lamp lights (descriptors.cpp).
void VulkanEngine::hw_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out) const {
    if (!globe::current().home) return;
    for (size_t k = 0; k < g_lamp_light.size(); ++k)
        if (const glm::vec3& l = g_lamp_light[k]; std::abs(l.x - eye.x) < reach && std::abs(l.z - eye.z) < reach && !prop_break::session_read().dark(g_lamp_light_id[k])) out.push_back(l);
}

void VulkanEngine::hw_objects_destroy() {
    if (g_hw_job.valid()) g_hw_job.wait();       // (a chunk still being made: its result is let go)
    g_hw_job = {};
    g_hw_relod.clear(); g_hw_relod_job = -1;
    rbreak_destroy();         // (the loose pieces: roadside_break.cpp)

    for (auto& r : hw_retired_) destroy_mesh_parts(r.second);
    hw_retired_.clear();
    for (auto& c : hw_chunks_) destroy_mesh_parts(c.second);
    hw_chunks_.clear();
}

}  // namespace vibe
