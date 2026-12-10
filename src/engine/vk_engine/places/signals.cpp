// TRAFFIC LIGHTS (2026-12-02, the owner: "huge traffic jam at the entrance of the skyscraper ... what about
// traffic lights. Real working ones").
//
// The T junction of the tower's side road with the south highway was run on give-way rules alone: a left
// turn out across one lane into the other, among commuters, lorries and ambulances that each drive by their
// own system. One car caught half across was enough to lock the junction for good. Lights take the
// decision away from the cars: only one stream moves at a time.
//
//   THE MODEL    tools/signal/make_signal.py (Blender) -> assets/signal: a pole with a mast arm over the
//                lane and two heads; the three lit lenses are parts of their own - the one that is on is drawn.
//   WHO DECIDES  the traffic centre (npc/traffic_centre.h): it measures the queues from the one space of all
//                vehicles and gives each stream the green it needs; it clears the middle before the next green
//                and gives a siren its way. Here: where the lights stand, their models, and the bars.
//   WHO STOPS    every system looks for what stands on its way. A red light is a low bar across the lane at
//                the stop line: given to the traffic and the commuters with the players' cars (npc::Obstacle)
//                and put in the one space of all vehicles (npc/vehicle_space.h) for the lorries and the
//                ambulances - they brake for it and queue behind it as behind a car that stands. It is put
//                down only where nothing stands on the line (a car over it when the light changes drives on).
//                Players are not held by it.
// VIBE_NO_SIGNALS=1: none. VIBE_LOG_SIGNALS=1: every change of the lights. VIBE_LOG_TRAFFIC=1: the centre's
// report, every 30 s.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/server_world.h"
#include "engine/highway.h"
#include "engine/vk_engine/road_tone.h"
#include "engine/log.h"
#include "npc/npc.h"
#include "npc/traffic_centre.h"
#include "npc/vehicle_space.h"

#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace vibe {

void dress_group(game::LevelMesh& m, const std::string& name);       // rocket.cpp: a model part's material

namespace {
struct Sig {
    glm::vec3 foot{0.0f};     // the pole's foot
    float     yaw = 0.0f;     // the way the traffic it faces drives (as a View's)
    glm::vec3 bar{0.0f};      // the bar's middle (2 m past the stop line, in the lane)
    int       junction = 0, approach = 0;      // the centre's
    bool      barred = false;
};
struct Signals {
    bool tried = false;
    std::vector<Sig> sigs;
    npc::TrafficCentre& centre = srv_world().centre;      // (the server module's world: its Server steps it on the host, a client is told its phases - src/server)
    float dt = 0.0f, t_report = 0.0f;
    std::vector<int> last;      // (per junction: its phase and stage as last logged)
    int light(const Sig& s) const { return centre.light(s.junction, s.approach); }      // 0 green, 1 amber, 2 red
};
Signals& S() { static Signals s; return s; }
bool sig_off() { static const bool off = std::getenv("VIBE_NO_SIGNALS") != nullptr; return off; }
// The bar is narrow and in the outer half of its lane: whoever drives in that lane meets it, and the lane beside it
// stays free (a commuter brakes for what lies within its half width + the thing's + 0.3 m of its path: a bar as
// wide as the lane stopped the cars turning in past it, in the other lane - the junction locked again).
constexpr float kBarW = 0.5f;
uint32_t bar_key(size_t k) { return npc::vs_key(npc::VSys::None, 0xFFF000u + uint32_t(k)); }
}  // namespace

// Once the roads are there: where the lights stand, and their models.
void VulkanEngine::signals_setup() {
    Signals& G = S();
    if (G.tried) return;
    float len = 0.0f, lo = 0.0f, hi = 0.0f, steep = 0.0f; int bl = -1;
    if (!highway::south_highway(len, lo, hi, steep, bl) || highway::road_line("tower") < 0) return;
    G.tried = true;
    const std::vector<glm::vec3>& B = highway::line_points(bl);
    const std::vector<glm::vec3> T = highway::tower_road_to_gate();      // (to the gate: the line itself runs on under it)
    if (B.size() < 8 || T.size() < 8) return;
    auto xz = [](glm::vec3 p) { return glm::vec2(p.x, p.z); };
    // the junction: the highway's point nearest the side road's end at it
    float df = 1e30f, db = 1e30f;
    for (const glm::vec3& p : B) { df = std::min(df, glm::distance(xz(p), xz(T.front()))); db = std::min(db, glm::distance(xz(p), xz(T.back()))); }
    const bool t_front = df <= db;
    const glm::vec3 t_end = t_front ? T.front() : T.back();
    size_t bi = 0; float bd = 1e30f;
    for (size_t i = 0; i < B.size(); ++i) { const float d = glm::distance(xz(B[i]), xz(t_end)); if (d < bd) { bd = d; bi = i; } }
    bi = std::clamp<size_t>(bi, 1, B.size() - 2);
    const glm::vec2 jc = xz(B[bi]);
    glm::vec2 d_sb = glm::normalize(xz(B[bi + 1]) - xz(B[bi - 1]));
    if (d_sb.y < 0.0f) d_sb = -d_sb;                                   // (southbound: toward +z)
    auto right_of = [](glm::vec2 f) { return glm::vec2(-f.y, f.x); };
    // the side road: its point 11 m from the highway's middle, and the way out along it
    glm::vec2 t_at = xz(t_end), t_dir(1.0f, 0.0f);
    for (size_t k = 0; k < T.size(); ++k) {
        const glm::vec3& p = t_front ? T[k] : T[T.size() - 1 - k];
        if (glm::distance(xz(p), jc) >= 11.0f) { t_at = xz(p); t_dir = glm::normalize(jc - xz(p)); break; }
    }
    auto load = [&](const char* file, std::vector<CastleMeshGpu>& out) {
        for (auto& g : game::load_mesh_groups(file)) {
            dress_group(g.mesh, g.name);
            std::vector<CastleMeshGpu> one{ make_mesh_part(g.mesh) };
            build_mesh_part_blas(one);
            out.push_back(one[0]);
        }
    };
    // THE CAR PARK'S GATE (tools/signal/make_gate.py): at the other end of the side road, turned to it. Its
    // +X runs back along the road, +Y to the left of that; walls, booths and columns are solid.
    {
        const glm::vec3 g_end = t_front ? T.back() : T.front();
        glm::vec2 e(1.0f, 0.0f);
        for (size_t k = 0; k < T.size(); ++k) {
            const glm::vec3& p = t_front ? T[T.size() - 1 - k] : T[k];
            if (glm::distance(xz(p), xz(g_end)) >= 12.0f) { e = glm::normalize(xz(p) - xz(g_end)); break; }
        }
        const glm::vec3 o(g_end.x, people_ground(g_end.x, g_end.z), g_end.z);
        const glm::vec3 ex(e.x, 0.0f, e.y), ny(e.y, 0.0f, -e.x);
        const glm::mat4 M(glm::vec4(ex, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-ny, 0.0f), glm::vec4(o, 1.0f));
        std::vector<CastleMeshGpu> gate;
        load("assets/signal/gate.mesh", gate);
        for (CastleMeshGpu& g : gate) { g.xf = g.xf_prev = M; g.bmin = o - glm::vec3(18.0f, 1.0f, 18.0f); g.bmax = o + glm::vec3(18.0f, 8.0f, 18.0f); sig_dress_.push_back(g); }
        if (!gate.empty()) {
            tower_gate_ = o; tower_gate_dir_ = e;      // (its booms: gates.cpp)
            auto solid = [&](float x0, float y0, float x1, float y1, float h) {
                glm::vec3 lo(1e30f), hi(-1e30f);
                for (int c = 0; c < 4; ++c) {
                    const glm::vec3 p = o + ex * ((c & 1) ? x1 : x0) + ny * ((c & 2) ? y1 : y0);
                    lo = glm::min(lo, p); hi = glm::max(hi, p);
                }
                lo.y = o.y - 0.5f; hi.y = o.y + h;
                world_.aabbs.push_back({ lo, hi });
            };
            for (float s : { 1.0f, -1.0f }) {
                solid(0.3f, s * 4.3f, 0.85f, s * 14.6f, 1.1f);       // the flank wall
                solid(8.7f, s * 4.35f, 9.3f, s * 4.95f, 5.0f);       // the portal's column
                solid(4.9f, s * 3.95f, 7.3f, s * 5.65f, 2.5f);       // the booth
                solid(3.68f, s * 3.63f, 4.12f, s * 4.07f, 1.1f);     // the barrier's housing
            }
            log::infof("[signals] the car park's gate at (%.0f, %.1f, %.0f), the road back along (%.2f, %.2f)", o.x, o.y, o.z, e.x, e.y);
            // THE APRON (2026-12-02, the owner: "I saw ground material through the concrete at some entrances"):
            // the drawn road ends rounded some metres short of the car park's slab (make_tower.py: its east edge
            // 104 m from the tower) - grass lay between the two, under the gate. Asphalt from the slab's edge to
            // 6 m back along the road, on the ground as people stand on it, widening to the gap in the kerb.
            // (2026-12-04, third round: THE ROAD ITSELF NOW RUNS UNDER THE GATE to the slab - highway.cpp, the tower
            //  road's last 10 m - so the asphalt and its lines are the ground's all the way and no sheet of asphalt
            //  lies across the lanes. What is left for a mesh, and it is CONCRETE, a material of its own: a shoulder
            //  each side from the road's edge out to the gap in the slab's kerb, and a short ramp across the lanes
            //  up onto the slab, which lies a few centimetres over the road. VIBE_NO_GATE_ROAD=1: the sheet, as before.)
            if (highway::tower_road_under_gate()) {
                game::LevelMesh ap;
                const float Xa = (kTowerX + 104.0f - 0.15f - o.x) / std::max(e.x, 0.2f), Xb = 0.75f, Xr = Xa + 0.7f;
                const float kIn = 2.95f, kFace = 2.84f;                       // the shoulder's inner edge, the foot of its face
                const int nx = 14;
                const float top = kTowerH + 0.085f;
                auto drawn = [&](const glm::vec3& p) {
                    const float gh = world_ground_height(p.x, p.z, rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24));
                    return std::max(people_ground(p.x, p.z), gh + std::max(0.0f, raymarch_ground_relief(p.x, p.z, gh, rt_.water_level)));
                };
                for (int i = 0; i <= nx; ++i) {
                    const float X = glm::mix(Xa, Xb, float(i) / float(nx));
                    const float half = glm::mix(4.6f, 3.62f, glm::clamp((X - Xa) / std::max(2.0f - Xa, 0.5f), 0.0f, 1.0f));
                    const float end = glm::clamp((Xb - X) / 0.45f, 0.0f, 1.0f);       // (the shoulder runs out into the ground at its road end)
                    const float V[6] = { -half, -kIn, -kFace, kFace, kIn, half };
                    for (int j = 0; j < 6; ++j) {
                        const glm::vec3 p = o + ex * X + ny * V[j];
                        const float g = drawn(p);
                        float y;
                        if (j == 0 || j == 1 || j == 4 || j == 5) y = glm::mix(g - 0.05f, std::max(g + 0.05f, top), end);          // the shoulder's top
                        else y = glm::mix(g - 0.06f, kTowerH + 0.075f, glm::clamp((Xr - X) / 0.7f, 0.0f, 1.0f));                  // the ramp: on the slab's top at its edge, into the road 0.7 m out
                        ap.verts.push_back({ glm::vec3(p.x, y, p.z), glm::vec3(0.0f, 1.0f, 0.0f), p.x / 2.0f, p.z / 2.0f });
                    }
                }
                for (int i = 0; i < nx; ++i) for (int j = 0; j < 5; ++j) {
                    const float X0 = glm::mix(Xa, Xb, float(i) / float(nx));
                    if (j == 2 && X0 > Xr + 0.05f) continue;                  // (between the shoulders only the ramp)
                    const uint32_t a = uint32_t(i * 6 + j), b = a + 1, d = a + 6, c = d + 1;
                    const bool up = glm::cross(ap.verts[b].p - ap.verts[a].p, ap.verts[d].p - ap.verts[a].p).y > 0.0f;
                    if (up) ap.idx.insert(ap.idx.end(), { a, b, c, a, c, d }); else ap.idx.insert(ap.idx.end(), { a, c, b, a, d, c });
                }
                // (flat shading would need split vertices: the faces' own normals, a vertex's the mean of its faces')
                std::vector<glm::vec3> nacc(ap.verts.size(), glm::vec3(0.0f));
                for (size_t t = 0; t + 2 < ap.idx.size(); t += 3) {
                    const glm::vec3 fn = glm::cross(ap.verts[ap.idx[t + 1]].p - ap.verts[ap.idx[t]].p, ap.verts[ap.idx[t + 2]].p - ap.verts[ap.idx[t]].p);
                    for (int q = 0; q < 3; ++q) nacc[ap.idx[t + size_t(q)]] += fn;
                }
                for (size_t v = 0; v < ap.verts.size(); ++v) if (glm::dot(nacc[v], nacc[v]) > 1e-12f) ap.verts[v].n = glm::normalize(nacc[v]);
                ap.bmin = glm::vec3(1e9f); ap.bmax = glm::vec3(-1e9f);
                for (const auto& v : ap.verts) { ap.bmin = glm::min(ap.bmin, v.p); ap.bmax = glm::max(ap.bmax, v.p); }
                dress_group(ap, "o_concrete");
                std::vector<CastleMeshGpu> one{ make_mesh_part(ap) };
                build_mesh_part_blas(one);
                one[0].xf = one[0].xf_prev = glm::mat4(1.0f);
                one[0].bmin = o - glm::vec3(18.0f, 1.0f, 18.0f); one[0].bmax = o + glm::vec3(18.0f, 8.0f, 18.0f);
                sig_dress_.push_back(one[0]);
            } else
            {
                game::LevelMesh ap;
                const float Xa = (kTowerX + 104.0f - 0.15f - o.x) / std::max(e.x, 0.2f), Xb = 6.0f;
                const int nx = 16, nw = 8;
                for (int i = 0; i <= nx; ++i) {
                    const float X = glm::mix(Xa, Xb, float(i) / float(nx));
                    const float half = glm::mix(4.6f, 3.6f, glm::clamp((X - Xa) / std::max(2.0f - Xa, 0.5f), 0.0f, 1.0f));
                    for (int j = 0; j <= nw; ++j) {
                        const glm::vec3 p = o + ex * X + ny * glm::mix(-half, half, float(j) / float(nw));
                        const float lift = 0.008f + 0.03f * glm::clamp((Xb - X) / 1.5f, 0.0f, 1.0f);      // (down to the road at its far end)
                        // (never under the ground as it is drawn there, and never much below the slab's top:
                        //  what people stand on is the sunk ground beside the slab, not what is seen)
                        const float gh = world_ground_height(p.x, p.z, rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24));      // (as it is drawn from close by)
                        const float g = std::max(people_ground(p.x, p.z), gh + std::max(0.0f, raymarch_ground_relief(p.x, p.z, gh, rt_.water_level)));
                        const float y = std::max(g + lift, kTowerH + 0.065f + 0.04f * glm::clamp((X - Xa) / 1.5f, 0.0f, 1.0f) - 0.005f * (X - Xa));      // (over the drawn road's rounded tip as well)
                        ap.verts.push_back({ glm::vec3(p.x, y, p.z), glm::vec3(0.0f, 1.0f, 0.0f), p.x / 3.0f, p.z / 3.0f });
                    }
                }
                for (int i = 0; i < nx; ++i) for (int j = 0; j < nw; ++j) {
                    const uint32_t a = uint32_t(i * (nw + 1) + j), b = a + 1, d = a + uint32_t(nw + 1), c = d + 1;
                    const bool up = glm::cross(ap.verts[b].p - ap.verts[a].p, ap.verts[d].p - ap.verts[a].p).y > 0.0f;
                    if (up) ap.idx.insert(ap.idx.end(), { a, b, c, a, c, d }); else ap.idx.insert(ap.idx.end(), { a, c, b, a, d, c });
                }
                ap.bmin = glm::vec3(1e9f); ap.bmax = glm::vec3(-1e9f);
                for (const auto& v : ap.verts) { ap.bmin = glm::min(ap.bmin, v.p); ap.bmax = glm::max(ap.bmax, v.p); }
                dress_group(ap, "g_asphalt");
                // (one paving with the road the ground draws up to it: road_tone.h - the gate's own asphalt, a
                //  lighter scanned set, made a line across the lane under the portal)
                ap.tex_albedo = ap.tex_normal = kTexAsphalt; ap.tint = kRoadMeshTint; ap.fallback = kRoadMeshTint * 0.25f;
                std::vector<CastleMeshGpu> one{ make_mesh_part(ap) };
                build_mesh_part_blas(one);
                one[0].xf = one[0].xf_prev = glm::mat4(1.0f);
                one[0].bmin = o - glm::vec3(18.0f, 1.0f, 18.0f); one[0].bmax = o + glm::vec3(18.0f, 8.0f, 18.0f);
                sig_dress_.push_back(one[0]);
            }
        }
    }
    // THE CORNERS (2026-12-02, the owner: "the exit to the main road nicer"): marker posts round both corners of the
    // mouth, and a parking sign with an arrow before the junction on each side of the highway. (Tried and
    // dropped: a sheet of asphalt over the mouth with rounded corners, as the ramps have - lying on the road the
    // field draws it read as a patch: matt beside the road's sheen, a lip along its edge. The road's own drawing
    // stays.)
    {
        std::vector<CastleMeshGpu> post, sign_r, sign_l;
        load("assets/signal/post.mesh", post);
        load("assets/signal/psign_r.mesh", sign_r);
        load("assets/signal/psign_l.mesh", sign_l);
        auto put = [&](const std::vector<CastleMeshGpu>& parts, glm::vec2 at, glm::vec2 f, float solid_r) {      // (f: the way its traffic drives)
            const glm::vec3 o(at.x, people_ground(at.x, at.y), at.y), fw3(f.x, 0.0f, f.y), rt3(-f.y, 0.0f, f.x);
            const glm::mat4 M(glm::vec4(rt3, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-fw3, 0.0f), glm::vec4(o, 1.0f));
            for (CastleMeshGpu g : parts) { g.xf = g.xf_prev = M; g.bmin = o - glm::vec3(2.5f, 0.5f, 2.5f); g.bmax = o + glm::vec3(2.5f, 5.0f, 2.5f); sig_dress_.push_back(g); }
            if (solid_r > 0.0f && !parts.empty()) world_.aabbs.push_back({ o - glm::vec3(solid_r, 0.0f, solid_r), o + glm::vec3(solid_r, 3.2f, solid_r) });
        };
        const glm::vec2 u = t_dir, pu(-u.y, u.x);                       // the side road: toward the highway, and across it
        glm::vec2 n = right_of(d_sb); if (glm::dot(n, -u) < 0.0f) n = -n;      // the highway's side the road comes from
        const float un = glm::dot(u, n);
        if (std::abs(un) > 0.3f) {
            for (float s : { -1.0f, 1.0f }) {
                // the corner of the two verges (2.4 m off each road's asphalt: the asphalt flares in the corners), and five posts round it
                const glm::vec2 q = t_at + pu * ((3.0f + 2.4f) * s);
                const glm::vec2 C = q + u * ((highway::kPaved + 2.4f - glm::dot(q - jc, n)) / un);
                const glm::vec2 a = d_sb * (glm::dot(d_sb, pu * s) > 0.0f ? 1.0f : -1.0f), b = -u;
                for (int i = -2; i <= 2; ++i) {
                    const glm::vec2 p = i < 0 ? C + a * (2.6f * float(-i)) : C + b * (2.6f * float(i));
                    put(post, p, i < 0 ? -a : u, 0.0f);
                }
            }
            // the signs: 45 m before the junction, on the right-hand verge of each way
            put(sign_r, jc - d_sb * 45.0f + right_of(d_sb) * (highway::kPaved + 2.2f), d_sb, 0.12f);
            put(sign_l, jc + d_sb * 45.0f - right_of(d_sb) * (highway::kPaved + 2.2f), -d_sb, 0.12f);
        }
    }
    if (sig_off()) return;
    struct In { glm::vec2 stop, f; float lane, verge; int group; };
    std::vector<CastleMeshGpu> proto, lamp[3], line;
    load("assets/signal/stopline.mesh", line);
    load("assets/signal/signal.mesh", proto);
    load("assets/signal/lamp_r.mesh", lamp[0]);
    load("assets/signal/lamp_y.mesh", lamp[1]);
    load("assets/signal/lamp_g.mesh", lamp[2]);
    if (proto.empty() || lamp[0].empty() || lamp[1].empty() || lamp[2].empty()) { log::warnf("[signals] assets/signal is incomplete - no traffic lights"); return; }
    // A T JUNCTION WITH LIGHTS: a highway (d_sb: its southbound way) and a side road coming in (t_at: its point 11 m
    // from the middle, t_dir: toward it; side_lane: its lanes' distance from its middle); `group`: the phase of each
    // approach - southbound, northbound, out of the side road.
    static const char* an[3] = { "southbound", "northbound", "side road" };
    auto junction = [&](const char* name, glm::vec2 jc, glm::vec2 d_sb, glm::vec2 t_at, glm::vec2 t_dir, float side_lane, const int (&group)[3]) {
    const In ins[3] = {
        // (18 m back: the turns in and out sweep through both lanes within ~14 m of the middle - a bar nearer
        //  than that stood in the way of the cars that had green)
        { jc - d_sb * 18.0f, d_sb, 1.9f, 3.1f, group[0] },             // southbound, north of the junction
        { jc + d_sb * 18.0f, -d_sb, 1.9f, 3.1f, group[1] },            // northbound, south of it
        { t_at, t_dir, side_lane, side_lane + 1.2f, group[2] },        // out of the side road
    };
    npc::TcJunction J; J.name = name; J.centre = jc; J.box_r = 10.0f; J.n_phase = 1 + std::max({ group[0], group[1], group[2] });
    for (int a = 0; a < 3; ++a) {
        npc::TcApproach A; A.name = an[a]; A.dir = ins[a].f; A.phase = ins[a].group;
        A.stop = ins[a].stop + right_of(ins[a].f) * ins[a].lane;
        J.app.push_back(A);
    }
    const int ji = G.centre.add(J);
    int ai = 0;
    for (const In& in : ins) {
        Sig s;
        s.junction = ji; s.approach = ai++;
        const glm::vec2 r = right_of(in.f);
        const glm::vec2 lane_c = in.stop + r * in.lane;
        const glm::vec2 foot = lane_c + r * in.verge + in.f * 1.0f, bar = lane_c + r * 0.5f + in.f * 2.0f;      // (the bar: 1 m wide, in the lane's outer half - see kBarW)
        s.foot = glm::vec3(foot.x, people_ground(foot.x, foot.y), foot.y);
        s.bar = glm::vec3(bar.x, people_ground(bar.x, bar.y), bar.y);
        s.yaw = std::atan2(in.f.x, -in.f.y);
        // (the model: the traffic toward its -z, the arm toward -x - the lane lies left of the pole)
        const glm::vec3 fw(in.f.x, 0.0f, in.f.y), rt(r.x, 0.0f, r.y);
        const glm::mat4 M(glm::vec4(rt, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-fw, 0.0f), glm::vec4(s.foot, 1.0f));
        auto place = [&](std::vector<CastleMeshGpu> parts) {
            for (CastleMeshGpu& g : parts) { g.xf = g.xf_prev = M; g.bmin = s.foot - glm::vec3(5.0f, 0.5f, 5.0f); g.bmax = s.foot + glm::vec3(5.0f, 7.0f, 5.0f); }
            return parts;
        };
        sig_pole_.push_back(place(proto));
        // the stop line: painted across the lane (the model is 1 m wide)
        {
            const float w = in.lane * 2.0f - 0.3f;
            const glm::vec3 lp(lane_c.x, people_ground(lane_c.x, lane_c.y) + 0.03f, lane_c.y);
            const glm::mat4 L(glm::vec4(rt * w, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-fw, 0.0f), glm::vec4(lp, 1.0f));
            for (CastleMeshGpu g : line) { g.xf = g.xf_prev = L; g.bmin = lp - glm::vec3(3.0f, 0.5f, 3.0f); g.bmax = lp + glm::vec3(3.0f, 0.5f, 3.0f); sig_dress_.push_back(g); }
        }
        for (int k = 0; k < 3; ++k) sig_lamp_.push_back(place(lamp[k]));      // (per light: red, amber, green)
        world_.aabbs.push_back({ s.foot - glm::vec3(0.16f, 0.0f, 0.16f), s.foot + glm::vec3(0.16f, 6.2f, 0.16f) });      // (the pole is solid)
        log::infof("[signals] a light at (%.0f, %.1f, %.0f) for the %s, its stop line at (%.0f, %.0f)", s.foot.x, s.foot.y, s.foot.z,
                   an[s.approach], lane_c.x, lane_c.y);
        srv_world().lights.push_back({ s.foot, s.bar, s.yaw, s.junction, s.approach, false });      // (the same list, for the server module: light k is light k)
        G.sigs.push_back(std::move(s));
    }
    };
    junction("tower", jc, d_sb, t_at, t_dir, 1.5f, { 0, 0, 1 });
    // THE AIRFIELD'S MOUTH on the coast road (2026-12-07, the owner: "the entrance to the airfield is causing major
    // traffic jams. add traffic lights. same intersection as at the skyscraper"). The cause (VIBE_LOG_JAM with
    // VIBE_JAM_AT at the mouth): those who live at the airfield come home from the south and turn LEFT into it across
    // the southbound lane; each gave way there, in the one northbound lane, and the northbound traffic stood behind
    // it, and the side road's way out waited for gaps in both ways. The tower's two phases (the highway, then the side
    // road) measured best: the longest stand at the mouth 66 s -> 31 s (docs/ARCHITECTURE.md "The airfield round"). Split
    // phases (northbound with the way out, then southbound: the left turn never opposed) were tried and measured worse -
    // a southbound car caught in the middle at the change held the way out. VIBE_NO_AIRFIELD_SIGNALS=1: no lights there.
    if (!std::getenv("VIBE_NO_AIRFIELD_SIGNALS") && !std::getenv("VIBE_NO_AIRFIELD"))
        for (const highway::Junction& M : highway::junctions()) {
            if (!M.on || M.kind != highway::Junction::kMouth || M.tag != highway::Junction::kTagAirfield) continue;
            const std::vector<glm::vec3>& C = highway::line_points(0);
            size_t ci = 0; float cd = 1e30f;
            for (size_t i = 0; i < C.size(); ++i) { const float d = glm::distance(xz(C[i]), M.j); if (d < cd) { cd = d; ci = i; } }
            if (C.size() < 8 || cd > 30.0f) break;
            ci = std::clamp<size_t>(ci, 1, C.size() - 2);
            glm::vec2 sb = glm::normalize(xz(C[ci + 1]) - xz(C[ci - 1]));
            if (sb.y < 0.0f) sb = -sb;
            const glm::vec2 into = -glm::normalize(M.w);                 // (M.w: the way the side road leaves the highway)
            // SPLIT PHASES (2026-12-07, the third round, agent "gate"): the northbound approach with the way out, then the
            // southbound. The left turn in is never opposed - in the tower's phases it waited for gaps INSIDE the box (its
            // nose toward the southbound lane, one car lane, nowhere else to wait); a southbound car (the bus off its stop 70 m
            // north) came on, met it turning and stopped on its way, each waited for the other until one gave up and turned
            // round; the way out, merging past, waited behind them both (VIBE_TRACE_CAR, docs/ARCHITECTURE.md "the third
            // round"). Measured worse in the first round, when the gate was the limit; with the staff lane, mean standing at the
            // mouth 14 -> 0.7 (17:30), 19.6 -> 0.4 (08:00).
            static const int kSplit[3] = { 1, 0, 0 }, kTower[3] = { 0, 0, 1 };
            const bool tower_like = std::getenv("VIBE_AIRFIELD_LIGHTS_TOWER") != nullptr;      // VIBE_AIRFIELD_LIGHTS_TOWER=1: the airfield's lights in the tower's two phases (the highway, then the side road; the left turn in gives way) as in the first two rounds - split phases since the third (below)
            junction("airfield", M.j, sb, M.j - into * 11.0f, into, 2.5f, tower_like ? kTower : kSplit);
            break;
        }
}

// (npc_tick, before the space is filled) the step the centre runs by. VIBE_NPC_FAST (tests): the world runs
// that much faster, so do the lights.
void VulkanEngine::signals_tick(float dt) {
    signals_setup();
    static const float fast = std::getenv("VIBE_NPC_FAST") ? float(std::atof(std::getenv("VIBE_NPC_FAST"))) : 1.0f;
    S().dt = dt * fast;
}

// (vspace_tick) the bars of the red lights in the one space of all vehicles
void VulkanEngine::signals_space(npc::VehicleSpace& V) {
    Signals& G = S();
    gates_space(V, G.dt);                  // (the gates' booms: gates.cpp)
    if (G.sigs.empty()) return;
    // THE CENTRE: it sees the space as the last step left it (every system's vehicles; the bars are no vehicles)
    // (2026-12-03: the server module steps the centre and the bars - server::Server::step_lights)
    srv().step_lights(G.dt);
    static const bool lg = std::getenv("VIBE_LOG_SIGNALS") != nullptr, lt = lg || std::getenv("VIBE_LOG_TRAFFIC") != nullptr;
    if (lg) {
        const auto& JS = G.centre.junctions();
        G.last.resize(JS.size(), -1);
        for (size_t j = 0; j < JS.size(); ++j) {
        const npc::TcJunction& J = JS[j];
        const int now = J.phase * 4 + J.stage;
        if (now != G.last[j]) { static const char* nm[3] = { "green", "amber", "all red" }; log::infof("[signals] %s: phase %d %s (%s; queues %d %d %d, %d in the middle, longest green %.0f s)", J.name.c_str(), J.phase, nm[J.stage], J.why, J.app[0].queued, J.app[1].queued, J.app[2].queued, J.box, double(J.max_green)); }
        G.last[j] = now;
        }
    }
    G.t_report += G.dt;
    if (G.t_report >= 30.0f) { const std::string r = G.centre.report(G.t_report); G.t_report = 0.0f; if (lt) log::infof("[traffic] %s", r.c_str()); }
    for (size_t k = 0; k < G.sigs.size(); ++k) {
        if (k < srv_world().lights.size()) G.sigs[k].barred = srv_world().lights[k].barred;
    }
}

// (npc_feed_obstacles) ... and as things that stand on the road, for the traffic and the commuters
void VulkanEngine::signals_obstacles(std::vector<npc::Obstacle>& obs) const {
    const Signals& G = S();
    gates_obstacles(obs);
    for (size_t k = 0; k < G.sigs.size(); ++k) {
        const Sig& s = G.sigs[k];
        if (!s.barred) continue;
        npc::Obstacle o;
        o.id = 62000u + uint32_t(k); o.pos = s.bar; o.yaw = s.yaw; o.half_w = kBarW; o.half_l = 0.35f;
        obs.push_back(o);
    }
}

void VulkanEngine::signals_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!globe::current().home) return;
    const Signals& G = S();
    const glm::vec3 eye = player_.eye_position();
    gates_parts(out);
    beach_party_parts(out);      // (the beach bar's rig: places/beach.cpp)
    for (const CastleMeshGpu& g : sig_dress_) if (glm::distance(0.5f * (g.bmin + g.bmax), eye) < 1200.0f) out.push_back(&g);      // (the gate, the stop lines)
    for (size_t k = 0; k < G.sigs.size() && k < sig_pole_.size(); ++k) {
        const Sig& s = G.sigs[k];
        if (glm::distance(s.foot, eye) > 900.0f) continue;
        for (const CastleMeshGpu& g : sig_pole_[k]) out.push_back(&g);
        const int st = std::clamp(G.light(s), 0, 2);
        for (const CastleMeshGpu& g : sig_lamp_[k * 3 + size_t(2 - st)]) out.push_back(&g);      // (state 0 green -> lamp 2, 2 red -> lamp 0)
    }
}


// (net_audit.cpp, VIBE_LOG_NET) each light: 0 green, 1 amber, 2 red
std::string signals_audit() {
    const Signals& G = S();
    std::string o = std::to_string(G.sigs.size()) + ":";
    for (const Sig& s : G.sigs) o += " " + std::to_string(G.light(s));
    return o;
}

}  // namespace vibe
