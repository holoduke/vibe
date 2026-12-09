// THE AIRFIELD's behaviour in the green valley north of the river (its place and its ground: engine/airfield.h).
// The field itself - model, vehicles, taxi paint, far stand-in, materials, colliders, lamps, roofs, pads - is a
// PLACE PACKAGE since 2026-12-09: assets/places/airfield/ (tools/airfield/make_airfield.py, make_vehicles.py,
// make_taxi.py), streamed by the one loader of all packages (package_stream.cpp).
//
//   airfield_init      at start-up: the aircraft's stands from the package's sidecar (`jet`, `jetlift`); the road's
//                      last stretch to the coast road, a mesh laid on the ground as it is drawn
//   airfield_poll      the aircraft's parts (once); the road's last stretch on the card while the field is near
//   airfield_parts     the road's last stretch (castle_mesh.cpp mesh_parts_now)
//   airfield_lamps_near   the afterburners' light (descriptors.cpp)
//   THE AIRCRAFT BASED HERE (airfield_jets_tick, airfield_fly, airfield_take_home): the patrol
//   aircraft of props.cpp, two of them based on this field - lined up on runway 09, a take-off
//   roll toward the sea, a climb-out over the coast, then the patrol (props.cpp's AI); after
//   their sorties they come home: out over the sea, a turn onto the final approach of runway 27,
//   a 3 degree glide, the flare, the rollout, a taxi back to the far end, a turn round, and
//   after a pause they take off again. One that is shot down is replaced after a while.
//
// Hooks: VIBE_NO_AIRFIELD=1 (no people, no aircraft, no last stretch of road; the model goes with
// VIBE_NO_PLACE=airfield; the ground stays), VIBE_LOG_AIRFIELD=1 (aircraft phases; streaming: VIBE_LOG_PLACE=airfield), VIBE_AIRFIELD_JET_SOON=1 (the first
// departure after 3 s), VIBE_AIRFIELD_SEARCH=1 (where the field could go: below).
#include "engine/vk_engine/internal.h"
#include "engine/resource.h"
#include "engine/jobs.h"
#include "engine/place_package.h"
#include "engine/world_places.h"
#include "engine/vk_engine/state/airfield.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/airfield.h"
#include "engine/terrain.h"
#include "engine/log.h"
#include "engine/highway.h"
#include "engine/vk_engine/road_tone.h"
#include "engine/globe.h"
#include "engine/gltf_loader.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace vibe {

// VIBE_AIRFIELD_SEARCH=1 (world.cpp, with the home tile's heights at hand): where an east-west
// runway of 1.3 - 1.5 km fits west of the coast road north of the river - every candidate's
// earthwork for a level terrace, the woods on it, the river and the road kept clear. What the
// field's place (engine/airfield.h) was chosen from.
void airfield_site_search(const std::function<float(float, float)>& ground, float wl) {
    constexpr float X0 = -400.0f, Z0 = -1800.0f, S = 10.0f;
    constexpr int NX = 220, NZ = 210;
    std::vector<float> g(size_t(NX) * NZ), fo(size_t(NX) * NZ), rv(size_t(NX) * NZ), hw(size_t(NX) * NZ);
    for (int j = 0; j < NZ; ++j)
        for (int i = 0; i < NX; ++i) {
            const float x = X0 + S * float(i), z = Z0 + S * float(j);
            const float h = ground(x, z), hx = ground(x + 4.0f, z), hz = ground(x, z + 4.0f);
            const float sl = std::hypot(hx - h, hz - h) / 4.0f;
            const size_t k = size_t(j) * NX + i;
            g[k] = h;
            fo[k] = world_forest(x, z, h, 1.0f / std::sqrt(1.0f + sl * sl), wl);
            rv[k] = world_river_distance(x, z);
            hw[k] = world_highway_distance(x, z);
        }
    struct Cand { float zr, xe, len; int side; float level, mean, cut, fill, forest; };
    std::vector<Cand> out;
    for (float len : { 1300.0f, 1500.0f })
        for (int side : { -1, 1 })
            for (float zr = -1700.0f; zr <= 0.0f; zr += 20.0f)
                for (float xe = 1650.0f; xe > 0.0f; xe -= 20.0f) {
                    // terrace: the runway's strip (+-70 m, 150 m beyond each end) and the base
                    // (600 m long from 100 m short of the east end, 260 m deep on `side`)
                    auto inside = [&](float x, float z) {
                        if (x >= xe - len - 150.0f && x <= xe + 150.0f && std::abs(z - zr) <= 70.0f) return true;
                        const float zb = zr + float(side) * 70.0f, zf = zr + float(side) * 330.0f;
                        return x >= xe - 700.0f && x <= xe - 100.0f && z >= std::min(zb, zf) && z <= std::max(zb, zf);
                    };
                    bool ok = true;
                    std::vector<float> hs;
                    float fsum = 0.0f;
                    for (int j = 0; j < NZ && ok; ++j)
                        for (int i = 0; i < NX; ++i) {
                            const float x = X0 + S * float(i), z = Z0 + S * float(j);
                            if (!inside(x, z)) {
                                // the blend ring (40 m) must keep off the road's shelf and the river
                                bool ring = false;
                                for (float dx : { -40.0f, 0.0f, 40.0f }) for (float dz : { -40.0f, 0.0f, 40.0f }) ring = ring || inside(x + dx, z + dz);
                                if (ring) { const size_t k = size_t(j) * NX + i; if (hw[k] < 32.0f || rv[k] < 10.0f) { ok = false; break; } }
                                continue;
                            }
                            const size_t k = size_t(j) * NX + i;
                            if (hw[k] < 32.0f || rv[k] < 25.0f || g[k] < wl + 2.0f) { ok = false; break; }
                            hs.push_back(g[k]); fsum += fo[k];
                        }
                    if (!ok || hs.empty()) continue;
                    // the level that balances cut and fill (the median), and the work
                    std::vector<float> s = hs;
                    std::nth_element(s.begin(), s.begin() + s.size() / 2, s.end());
                    const float lv = s[s.size() / 2];
                    float m = 0.0f, cut = 0.0f, fill = 0.0f;
                    for (float h : hs) { m += std::abs(h - lv); cut = std::max(cut, h - lv); fill = std::max(fill, lv - h); }
                    out.push_back({ zr, xe, len, side, lv, m / float(hs.size()), cut, fill, fsum / float(hs.size()) });
                    break;          // (the easternmost east end that fits at this zr: nearest the sea)
                }
    std::sort(out.begin(), out.end(), [](const Cand& a, const Cand& b) { return a.mean < b.mean; });
    log::infof("[airfield] search: %zu candidates (east-west runway, its east end as far east as the road allows)", out.size());
    for (size_t i = 0; i < out.size() && i < 40; ++i) {
        const Cand& c = out[i];
        log::infof("[airfield]  runway z %.0f, x %.0f..%.0f (%.0f m), base %s: level %.1f, mean earthwork %.1f m, cut %.1f, fill %.1f, woods %.0f %%",
                   double(c.zr), double(c.xe - c.len), double(c.xe), double(c.len), c.side > 0 ? "south" : "north", double(c.level), double(c.mean), double(c.cut), double(c.fill), double(c.forest * 100.0f));
    }
    // and a coarse picture of the ground along the coast road's west side, 1 km north of the bridge
    for (float z = -750.0f; z <= -50.0f; z += 50.0f) {
        std::string row; char b[48];
        for (float x = 150.0f; x <= 1600.0f; x += 50.0f) {
            const int i = int((x - X0) / S), j = int((z - Z0) / S);
            const size_t k = size_t(j) * NX + i;
            std::snprintf(b, sizeof(b), " %4.0f%s", double(g[k]), hw[k] < 15.0f ? "R" : fo[k] > 0.5f ? "w" : " ");
            row += b;
        }
        log::infof("[airfield] z %5.0f:%s", double(z), row.c_str());
    }
    // the road beside it: where it runs and how high, every 25 m
    for (float z = -750.0f; z <= -150.0f; z += 25.0f) {
        float best = 1e9f, bx = 0.0f, bh = 0.0f;
        for (float x = 1350.0f; x <= 1650.0f; x += 0.5f) {
            float d, h, s;
            if (highway::nearest(x, z, 40.0f, d, h, s) && std::abs(d) < std::abs(best)) { best = d; bx = x; bh = h; }
        }
        log::infof("[airfield] road at z %.0f: centre x %.1f, height %.2f; natural ground there %.1f", double(z), double(bx), double(bh), double(world_ground_height_natural(bx, z, wl, 9)));
    }
    // The green valley 1 km north of the bridge: a runway from east end xe westward, the base
    // (aprons, buildings) north or south of it near the east end. A plane with up to 1 % fall
    // along the runway, fitted by least squares; its work.
    for (float len : { 1200.0f, 1400.0f })
        for (float xe : { 1330.0f, 1380.0f, 1420.0f })
            for (float zr = -650.0f; zr <= -150.0f; zr += 25.0f)
                for (int side : { -1, 1 }) {
                    double sx = 0, sh = 0, sxx = 0, sxh = 0; int n = 0; float mx = 0.0f; bool road = false;
                    std::vector<std::pair<float, float>> pts;
                    for (int j = 0; j < NZ; ++j)
                        for (int i = 0; i < NX; ++i) {
                            const float x = X0 + S * float(i), z = Z0 + S * float(j);
                            const bool strip = x >= xe - len - 100.0f && x <= xe + 100.0f && std::abs(z - zr) <= 75.0f;
                            const float zb = zr + float(side) * 75.0f, zf = zr + float(side) * 300.0f;
                            const bool base = x >= xe - 650.0f && x <= xe - 50.0f && z >= std::min(zb, zf) && z <= std::max(zb, zf);
                            if (!strip && !base) continue;
                            const size_t k = size_t(j) * NX + i;
                            if (hw[k] < 40.0f) road = true;
                            sx += x; sh += g[k]; sxx += double(x) * x; sxh += double(x) * g[k]; ++n;
                            pts.push_back({ x, g[k] });
                        }
                    if (!n) continue;
                    double b = (n * sxh - sx * sh) / std::max(1e-6, n * sxx - sx * sx);
                    b = std::clamp(b, -0.01, 0.01);
                    const double a = (sh - b * sx) / n;
                    float m = 0.0f, cut = 0.0f, fill = 0.0f;
                    for (auto& p : pts) { const float d = p.second - float(a + b * p.first); m += std::abs(d); cut = std::max(cut, d); fill = std::max(fill, -d); }
                    mx = m / float(n);
                    log::infof("[airfield] valley: runway z %.0f, x %.0f..%.0f, base %s: level at east end %.1f, fall %.2f %% westward, earthwork mean %.1f cut %.1f fill %.1f%s",
                               double(zr), double(xe - len), double(xe), side > 0 ? "south" : "north", a + b * xe, -b * 100.0, double(mx), double(cut), double(fill), road ? " (ROAD)" : "");
                }
}

// ====================================================================== the place
// THE AIRFIELD ITSELF IS A PLACE PACKAGE since 2026-12-09 (assets/places/airfield/place.pkg): its model, vehicles and
// taxi paint in levels, its far stand-in, the materials (with which are fine detail - `near` - and which stop a bomb -
// `blast`), colliders, lamps, room lamps, roofs, pads and grass-free boxes are data, streamed by the one loader of
// all packages (package_stream.cpp). What is left here is behaviour, found by the place's id: the aircraft's stands
// (the sidecar's `jet` lines, `jetlift`), the road's last stretch (laid on the ground as it is drawn, so made by the
// game), and the aircraft based here (below).
namespace {
constexpr float kIn = 2600.0f, kOut = 3300.0f;        // metres from the field's box: the road's last stretch is made / given back
constexpr float kJetScale = 1.6f;                     // the aircraft of the field (parked and flying), of the model's 6 m: 9.6 m long
constexpr float kFieldBox[4] = { 100.0f, -625.0f, 1515.0f, -250.0f };
bool af_off() { static const bool off = std::getenv("VIBE_NO_AIRFIELD") != nullptr; return off; }
bool af_log() { static const bool on = std::getenv("VIBE_LOG_AIRFIELD") != nullptr; return on; }
// The road's last stretch: the two materials of a mesh made here (the package's own are in its manifest).
void af_dress(game::LevelMesh& m, const std::string& name, glm::vec3 base) {
    const bool road = name == "a_asph_road";      // (the tone of the road in the ground: road_tone.h; else the white paint)
    const float tile = road ? kRoadMeshTile : 1.0f;
    m.tex_albedo = m.tex_normal = road ? 32 /* = VulkanEngine::kTexAsphalt, which is private */ : -1;
    m.tint = road ? glm::vec3(kRoadMeshTint.x, kRoadMeshTint.y, kRoadMeshTint.z) : glm::vec3(0.80f, 0.80f, 0.78f);
    m.fallback = road ? m.tint * 0.5f : m.tint;
    m.emissive = glm::vec3(0.0f); m.full_emissive = false; m.lit_by_day = false;
    m.relief = 0.0f;
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    for (auto& v : m.verts) {
        v.p += base; v.u /= tile; v.v /= tile;
        m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p);
    }
}
float box_dist(glm::vec3 eye) {
    const float dx = std::max({ kFieldBox[0] - eye.x, eye.x - kFieldBox[2], 0.0f }), dz = std::max({ kFieldBox[1] - eye.z, eye.z - kFieldBox[3], 0.0f });
    return std::sqrt(dx * dx + dz * dz);
}
}  // namespace

void VulkanEngine::airfield_init() {
    if (af_off() || airfield_) return;
    airfield_ = new AirfieldState();
    AirfieldState& A = *airfield_;
    A.base = places::home().origin("airfield", glm::vec3(airfield::kOriginX, airfield::kLevel, airfield::kOriginZ));      // (assets/world/home.places)
    place_package::records();     // (the packages are mounted: pkg:airfield/)
    const glm::vec3 b = A.base;
    // The aircraft's stands, and how high the aircraft stand on their gear (the package's sidecars; everything else in
    // them is the loader's).
    for (const char* file : { "pkg:airfield/airfield.col", "pkg:airfield/vehicles.col" }) {
        const res::Blob blob = res::read(file);
        if (!blob.ok) { log::warnf("[airfield] the package airfield has no %s - no aircraft stands (blender -b --python tools/airfield/make_airfield.py)", file + 13); continue; }
        const std::string_view t = blob.text();
        for (size_t a = 0; a < t.size();) {
            size_t e = t.find('\n', a);
            if (e == std::string_view::npos) e = t.size();
            const std::string ln(t.substr(a, e - a));
            a = e + 1;
            glm::vec3 p; float yaw = 0.0f;
            if (std::sscanf(ln.c_str(), "jet %f %f %f %f", &p.x, &p.y, &p.z, &yaw) == 4) A.stands.push_back(glm::vec4(b + p, yaw));
            else if (std::sscanf(ln.c_str(), "jetlift %f", &yaw) == 1) A.jet_lift = yaw;
        }
    }
    // THE ROAD'S LAST STRETCH: from the model's paving (it ends at x 1505 on the terrace) over the
    // ground to the junction's own paving on the coast road (engine/highway.h Junction kMouth: J
    // where the junction is, its asphalt from J out to kJnMouthU). Laid 4 cm over the ground AS IT
    // IS DRAWN - the same ground function, its octaves and close relief (as the control house's path,
    // rocket.cpp) - and going down to it over its last 0.8 m: flush where it meets the junction's
    // paving, whatever height the coast road has there. Cars drive on it (pads, 2 m each).
    for (const highway::Junction& J : highway::junctions()) {
        if (!J.on || J.kind != highway::Junction::kMouth || J.tag != highway::Junction::kTagAirfield) continue;
        const float wl = rt_.water_level;
        const int oct = std::clamp(rt_.terrain_raymarch_octaves, 4, 24);
        airfield::t_no_dip = true;           // (the paving's own skin over the dip, where the stretch begins)
        auto gy = [&](float x, float z) { const float h = world_ground_height(x, z, wl, oct); return h + std::max(0.0f, raymarch_ground_relief(x, z, h, wl)); };
        const float x0 = 1504.4f, x1 = J.j.x - highway::kJnMouthU + 0.6f;      // (u along the side road is in metres)
        game::MeshGroup asph{ "a_asph_road", {} }, paint{ "a_paint_w", {} };      // (a_asph_road: the tone of the road in the ground - road_tone.h)
        const int n = std::max(2, int((x1 - x0) / 0.5f));
        const float zs[5] = { -436.0f, -433.0f, -430.0f, -427.0f, -424.0f };
        auto off = [&](float) { return 0.04f; };       // (it goes down to the coast road at the mouth's end, below)
        auto V = [](game::LevelMesh& m, glm::vec3 p) { m.verts.push_back({ p, glm::vec3(0.0f, 1.0f, 0.0f), p.x, p.z }); return uint32_t(m.verts.size() - 1); };
        std::vector<uint32_t> prev;
        for (int i = 0; i <= n; ++i) {
            const float x = x0 + (x1 - x0) * float(i) / float(n);
            std::vector<uint32_t> row;
            for (float z : zs) row.push_back(V(asph.mesh, glm::vec3(x, gy(x, z) + off(x), z)));
            const uint32_t s0 = V(asph.mesh, glm::vec3(x, gy(x, zs[0]) - 0.35f, zs[0])), s1 = V(asph.mesh, glm::vec3(x, gy(x, zs[4]) - 0.35f, zs[4]));
            if (i > 0) {
                for (int k = 0; k < 4; ++k) asph.mesh.idx.insert(asph.mesh.idx.end(), { prev[size_t(k)], prev[size_t(k) + 1], row[size_t(k) + 1], prev[size_t(k)], row[size_t(k) + 1], row[size_t(k)] });
                asph.mesh.idx.insert(asph.mesh.idx.end(), { prev[5], prev[0], row[0], prev[5], row[0], s0 });          // (the skirts down into the ground)
                asph.mesh.idx.insert(asph.mesh.idx.end(), { prev[4], prev[6], s1, prev[4], s1, row[4] });
            }
            row.push_back(s0); row.push_back(s1);
            prev = row;
            // the edge lines, 15 cm wide, 30 cm in
            for (float ze : { -435.7f, -424.45f }) {
                // (on the asphalt as it is meshed - a column every 3 m across - not on the ground under it)
                const int kz = ze < -430.0f ? 0 : 3;
                auto on = [&](float z) { return glm::mix(gy(x, zs[kz]), gy(x, zs[kz + 1]), (z - zs[kz]) / 3.0f) + off(x) + 0.008f; };
                const uint32_t a = V(paint.mesh, glm::vec3(x, on(ze), ze)), b = V(paint.mesh, glm::vec3(x, on(ze + 0.15f), ze + 0.15f));
                if (i > 0) paint.mesh.idx.insert(paint.mesh.idx.end(), { a - 4, a - 3, b, a - 4, b, a });
                (void)b;
            }
        }
        for (int i = 0; i < n; i += 4) {
            const float xa = x0 + (x1 - x0) * float(i) / float(n), xb = x0 + (x1 - x0) * float(std::min(i + 4, n)) / float(n);
            drive_pads_.push_back({ xa, -436.0f, xb, -424.0f, gy(xa, -430.0f) + off(xa), gy(xb, -430.0f) + off(xb) });
        }
        // THE MOUTH (2026-12-02, the owner: "make sure all exits are nice"): the same asphalt on over the
        // junction's paving to the coast road's edge, its corners rounded (6 m), the edge lines round
        // them, give-way dashes across the lane that leaves. The coast road's edge is found row by row.
        {
            const float R = 6.0f, zn = zs[0], zsd = zs[4];
            auto edge_x = [&](float z) {
                float dd = 0.0f, hh = 0.0f, ss = 0.0f;
                for (float x = J.j.x - 12.0f; x < J.j.x; x += 0.1f)
                    if (highway::nearest(x, z, 40.0f, dd, hh, ss) && dd < 5.4f) return x;
                return J.j.x - 5.4f;
            };
            // (a corner's circle touches the access road's edge and the coast road's edge AS IT RUNS - it
            //  crosses the mouth 14 degrees off square: c the centre, n the way to the coast road's edge,
            //  tz where the circle touches it)
            struct Corner { glm::vec2 c, n; float tz; };
            auto corner = [&](float sd) {
                Corner K;
                const float cz = (sd < 0.0f ? zn : zsd) + sd * R;
                const float k = 0.5f * (edge_x(cz + 1.0f) - edge_x(cz - 1.0f)), nm = std::sqrt(1.0f + k * k);
                K.c = glm::vec2(edge_x(cz) - R * nm, cz);
                K.n = glm::vec2(1.0f, -k) / nm;
                K.tz = cz + R * K.n.y;
                return K;
            };
            const Corner KN = corner(-1.0f), KS = corner(1.0f);
            auto start_x = [&](float z) {
                if (z < zn)  return KN.c.x + std::sqrt(std::max(0.0f, R * R - (z - KN.c.y) * (z - KN.c.y)));
                if (z > zsd) return KS.c.x + std::sqrt(std::max(0.0f, R * R - (z - KS.c.y) * (z - KS.c.y)));
                return x1;
            };
            auto lift = [&](float x, float xe) { return 0.005f + 0.035f * glm::clamp((xe - x) / 0.8f, 0.0f, 1.0f); };
            const int M = 12;
            std::vector<uint32_t> pr; bool pr_out = false;
            const int rows = std::max(8, int((KS.tz - KN.tz) / 0.25f));
            for (int ri = 0; ri <= rows; ++ri) {
                const float z = glm::mix(KN.tz, KS.tz, float(ri) / float(rows));
                const float xe = edge_x(z), xa = std::min(start_x(z), xe);
                const bool out = z < zn - 0.01f || z > zsd + 0.01f;
                std::vector<uint32_t> row;
                for (int j = 0; j <= M; ++j) { const float x = glm::mix(xa, xe, float(j) / float(M)); row.push_back(V(asph.mesh, glm::vec3(x, gy(x, z) + lift(x, xe), z))); }
                row.push_back(V(asph.mesh, glm::vec3(xa, gy(xa, z) - 0.35f, z)));      // (the rim down into the ground)
                if (!pr.empty()) {
                    for (int j = 0; j < M; ++j) asph.mesh.idx.insert(asph.mesh.idx.end(), { pr[size_t(j)], pr[size_t(j) + 1], row[size_t(j) + 1], pr[size_t(j)], row[size_t(j) + 1], row[size_t(j)] });
                    if (out || pr_out) {
                        const uint32_t a = pr[0], b = row[0], c = row[size_t(M) + 1], d = pr[size_t(M) + 1];
                        asph.mesh.idx.insert(asph.mesh.idx.end(), { a, b, c, a, c, d, a, c, b, a, d, c });      // (seen from either side)
                    }
                }
                pr = row; pr_out = out;
            }
            for (float sd : { -1.0f, 1.0f }) {
                const Corner& K = sd < 0.0f ? KN : KS;
                const float b0 = -sd * 1.5708f, b1 = std::atan2(K.n.y, K.n.x);      // (from the access road's edge round to the coast road's)
                auto arc = [&](float t, float r) { const float a = glm::mix(b0, b1, t); return glm::vec2(K.c.x + r * std::cos(a), K.c.y + r * std::sin(a)); };
                const int na = 16;
                for (int i = 0; i + 1 < na; ++i) {
                    const float a0 = float(i) / float(na), a1 = float(i + 1) / float(na);
                    const glm::vec2 q[4] = { arc(a0, R + 0.30f), arc(a1, R + 0.30f), arc(a1, R + 0.45f), arc(a0, R + 0.45f) };
                    uint32_t id[4];
                    for (int k = 0; k < 4; ++k) id[k] = V(paint.mesh, glm::vec3(q[k].x, gy(q[k].x, q[k].y) + lift(q[k].x, edge_x(q[k].y)) + 0.008f, q[k].y));
                    paint.mesh.idx.insert(paint.mesh.idx.end(), { id[0], id[1], id[2], id[0], id[2], id[3] });
                }
            }
            const float xg = edge_x(-427.0f);
            for (float z = -429.65f; z + 0.6f < zsd - 0.3f; z += 0.9f) {
                uint32_t id[4]; int k = 0;
                for (glm::vec2 q : { glm::vec2(xg - 1.7f, z), glm::vec2(xg - 1.7f, z + 0.6f), glm::vec2(xg - 1.2f, z + 0.6f), glm::vec2(xg - 1.2f, z) })
                    id[k++] = V(paint.mesh, glm::vec3(q.x, gy(q.x, q.y) + lift(q.x, xg) + 0.008f, q.y));
                paint.mesh.idx.insert(paint.mesh.idx.end(), { id[0], id[1], id[2], id[0], id[2], id[3] });
            }
            drive_pads_.push_back({ x1, zn, xg, zsd, gy(x1, -430.0f) + 0.04f, gy(xg, -430.0f) + 0.005f });
        }
        airfield::t_no_dip = false;
        // (the triangles face up: cross(b - a, c - a) along +y)
        for (game::MeshGroup* g : { &asph, &paint })
            for (size_t t = 0; t + 2 < g->mesh.idx.size(); t += 3) {
                const glm::vec3 a = g->mesh.verts[g->mesh.idx[t]].p, b = g->mesh.verts[g->mesh.idx[t + 1]].p, c = g->mesh.verts[g->mesh.idx[t + 2]].p;
                const glm::vec3 nn = glm::cross(b - a, c - a);
                const bool skirt = std::abs(nn.y) < 0.2f * glm::length(nn);
                if (!skirt && nn.y < 0.0f) std::swap(g->mesh.idx[t + 1], g->mesh.idx[t + 2]);
            }
        A.mouth.push_back(std::move(asph)); A.mouth.push_back(std::move(paint));
        log::infof("[airfield] the road's last stretch: x %.1f .. %.1f, ground %.2f .. %.2f (the junction at x %.1f, %.2f)", double(x0), double(x1),
                   double(gy(x0, -430.0f)), double(gy(x1, -430.0f)), double(J.j.x), double(J.hs[0]));
    }
    log::infof("[airfield] at (%.0f, %.0f, %.0f): %zu aircraft stands (the place itself is the package airfield)", b.x, b.y, b.z, A.stands.size());
}

void VulkanEngine::airfield_poll() {
    if (!airfield_) return;
    AirfieldState& A = *airfield_;
    for (auto it = A.retired.begin(); it != A.retired.end();) {
        if (--it->first > 0) { ++it; continue; }
        destroy_mesh_parts(it->second);
        it = A.retired.erase(it);
    }
    if (!scene_desc_set_) return;
    airfield_jet_parts_make();                 // (the aircraft's parts and gear: once, on the first frame - airfield.cpp below)
    // THE ROAD'S LAST STRETCH (two small meshes made at start-up from the ground function): on the card while the
    // field is within kIn, given back beyond kOut.
    const float d = globe::current().home ? box_dist(player_.eye_position()) : 1e9f;
    if (A.mouth_parts.empty() && d < kIn && !A.mouth.empty()) {
        if (A.stands.size() > size_t(airfield_flyable_count()))
            log::warnf("[airfield] %zu aircraft stands, %d flyable (net::kMaxPlanes): the rest stay empty", A.stands.size(), airfield_flyable_count());
        for (game::MeshGroup g : A.mouth) {
            af_dress(g.mesh, g.name, glm::vec3(0.0f));      // (world positions already)
            if (!g.mesh.idx.empty()) A.mouth_parts.push_back(make_mesh_part(g.mesh));
        }
        build_mesh_part_blas(A.mouth_parts);
        ++hw_gen_;
        if (af_log()) log::infof("[airfield] the road's last stretch is in: %zu parts (%.0f m from the field)", A.mouth_parts.size(), double(d));
    } else if (!A.mouth_parts.empty() && d > kOut) {
        A.retired.emplace_back(12, std::move(A.mouth_parts)); A.mouth_parts.clear(); ++hw_gen_;
    }
}

void VulkanEngine::airfield_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!airfield_ || !globe::current().home) return;
    for (const CastleMeshGpu& p : airfield_->mouth_parts) out.push_back(&p);
}

void VulkanEngine::airfield_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out) const {
    if (!airfield_ || !globe::current().home) return;
    // (the field's floodlights and rooms are the package's: pkg_stream_lamps_near / pkg_stream_room_lights)
    // the afterburners light the ground and the aircraft at night: a lamp 3 m behind the tail
    if (spacejet_)
        for (const auto& f : spacejet_->flights)
            if (!f.dead && !f.destroying && f.ab > 0.15f && glm::distance(f.pos, eye) < std::min(reach, 600.0f))
                out.push_back(f.pos - glm::normalize(f.fwd) * (6.4f * spacejet_->base_scale * f.scale + 2.5f) - glm::vec3(0.0f, 1.1f, 0.0f));      // (low, under the plume: higher up, the fog lit by it read as a ball of light over the aircraft)
}

void VulkanEngine::airfield_destroy() {
    if (!airfield_) return;
    for (auto& p : airfield_->gear) { std::vector<CastleMeshGpu> one{ p.part }; destroy_mesh_parts(one); }
    airfield_->gear.clear();
    airfield_->jet_inst.clear();
    destroy_mesh_parts(airfield_->jet_body);
    destroy_mesh_parts(airfield_->mouth_parts);
    for (auto& r : airfield_->retired) destroy_mesh_parts(r.second);
    delete airfield_;
    airfield_ = nullptr;
}

// ====================================================================== the aircraft based here
namespace {
constexpr float kRollAccel = 7.0f;      // m/s2 on the take-off roll
constexpr float kRotate = 78.0f;        // m/s: the nose comes up
constexpr float kTaxi = 9.0f;           // m/s
constexpr float kGlide = 0.0524f;       // tan(3 degrees)
constexpr float kJetPartsReach = 350.0f; // m: an aircraft nearer than this is drawn as mesh parts - shadows, ray tracing
float runway_top(float x) { return airfield::level(x) + airfield::kPaveTop; }
glm::vec3 turn_toward(glm::vec3 from, glm::vec3 to, float max_angle) {
    from = glm::normalize(from); to = glm::normalize(to);
    const float c = glm::clamp(glm::dot(from, to), -1.0f, 1.0f);
    const float ang = std::acos(c);
    if (ang <= max_angle || ang < 1e-5f) return to;
    glm::vec3 ax = glm::cross(from, to);
    if (glm::length(ax) < 1e-5f) ax = glm::vec3(0.0f, 1.0f, 0.0f);
    ax = glm::normalize(ax);
    return glm::normalize(from * std::cos(max_angle) + glm::cross(ax, from) * std::sin(max_angle) + ax * glm::dot(ax, from) * (1.0f - std::cos(max_angle)));
}
const char* kPhase[] = { "lined up", "take-off roll", "climb-out", "inbound", "final", "rollout", "taxi back", "turn round" };
}  // namespace

// A new aircraft of the field's own: lined up on runway 09's threshold, waiting. Two at most;
// none while another is on the runway or on final.
void VulkanEngine::airfield_jets_tick(float dt) {
    if (!spacejet_ || spacejet_->meshes.empty()) return;
    if (!game_.aircraft_enabled) {
        // (the aircraft that taxi - npc/taxi.h - are there with or without the game's 'Aircraft': their engines and wheels)
        for (auto& fl : spacejet_->flights) if (!fl.dead && fl.taxi >= 0) airfield_jet_state(fl, dt);
        if (airfield_) {
            for (auto& p : airfield_->puffs) p.age += dt;
            airfield_->puffs.erase(std::remove_if(airfield_->puffs.begin(), airfield_->puffs.end(), [](const AirfieldState::Puff& p) { return p.age > 2.4f; }), airfield_->puffs.end());
        }
        return;
    }
    // (every aircraft's engine and wheels - the patrol's too, with or without the field: before, with
    //  VIBE_NO_AIRFIELD the patrol kept the default throttle and never lit its afterburner)
    for (auto& fl : spacejet_->flights) if (!fl.dead) airfield_jet_state(fl, dt);
    if (!airfield_) return;
    AirfieldState& A = *airfield_;
    static const bool soon = std::getenv("VIBE_AIRFIELD_JET_SOON") != nullptr;
    static bool soon_done = false;
    if (soon && !soon_done) { soon_done = true; A.next_departure = 3.0f; }        // (the first departure only)
    for (auto& p : A.puffs) p.age += dt;
    A.puffs.erase(std::remove_if(A.puffs.begin(), A.puffs.end(), [](const AirfieldState::Puff& p) { return p.age > 2.4f; }), A.puffs.end());
    // VIBE_AIRFIELD_JET_LAND=1: one of the field's aircraft starts out over the sea, coming home.
    // VIBE_AIRFIELD_ROLLOUT=<frame>: at that frame one of the field's aircraft is put on runway 27 just
    // after touch-down (x 1250, 62 m/s, rolling out) - a test of the rollout, the wheels, the shadow.
    {
        static const long ro = [] { const char* e = std::getenv("VIBE_AIRFIELD_ROLLOUT"); return e ? std::atol(e) : -1L; }();
        static bool ro_done = false;
        if (ro >= 0 && !ro_done && long(frame_number_) >= ro) {
            ro_done = true;
            SpacejetFlight f{};
            f.home_base = true; f.mode = JetMode::Base; f.base_phase = 5; f.scale = kJetScale;
            f.pos = glm::vec3(1250.0f, runway_top(1250.0f) + spacejet_->half_h * f.scale + A.jet_lift + 0.02f, airfield::kRwyZ);
            f.fwd = glm::vec3(-1.0f, 0.0f, 0.0f); f.up = glm::vec3(0.0f, 1.0f, 0.0f);
            f.speed = f.prev_speed = 62.0f; f.thr = 0.05f; f.ab = 0.0f; f.gear_up = 0.0f; f.on_wheels = true;
            for (int k = 0; k < 3; ++k) { f.wheel_w[k] = 62.0f / std::max(A.wheel_r[k] * spacejet_->base_scale * f.scale, 0.05f); f.comp[k] = 0.1f; }
            f.id = ++spacejet_->next_id; f.prev_pos = f.pos; f.prev_fwd = f.fwd; f.prev_up = f.up;
            spacejet_->flights.push_back(f);
            A.next_departure = std::max(A.next_departure, 200.0f);
            log::infof("[airfield] aircraft %u put on the rollout (VIBE_AIRFIELD_ROLLOUT)", f.id);
        }
    }
    static bool land_done = std::getenv("VIBE_AIRFIELD_JET_LAND") == nullptr;
    if (!land_done && game_.aircraft_enabled) {
        land_done = true;
        SpacejetFlight f{};
        f.home_base = true; f.mode = JetMode::Base; f.base_phase = 3; f.scale = kJetScale;
        f.pos = glm::vec3(12800.0f, 380.0f, 1200.0f); f.fwd = glm::normalize(glm::vec3(-0.6f, 0.0f, -0.8f)); f.up = glm::vec3(0.0f, 1.0f, 0.0f);
        f.speed = 115.0f; f.sortie_max = 3; f.id = ++spacejet_->next_id;
        f.prev_pos = f.pos; f.prev_fwd = f.fwd; f.prev_up = f.up;
        spacejet_->flights.push_back(f);
        A.next_departure = std::max(A.next_departure, 200.0f);
        log::infof("[airfield] aircraft %u inbound over the sea (VIBE_AIRFIELD_JET_LAND)", f.id);
    }
    // VIBE_AIRFIELD_SHOT_ROLLOUT=<s>: a test copy's screenshot (and its frame count) waits until an
    // aircraft of the field has been rolling out for that many seconds - a picture of the landing
    // whatever the frame rate.
    {
        static const char* sr = std::getenv("VIBE_AIRFIELD_SHOT_ROLLOUT");
        static const float shot_after = sr ? float(std::atof(sr)) : -1.0f;
        static float rolled = 0.0f;
        if (shot_after >= 0.0f && rolled < shot_after) {
            bool rolling = false;
            for (const SpacejetFlight& f : spacejet_->flights)
                if (!f.dead && f.home_base && f.mode == JetMode::Base && f.base_phase == 5) rolling = true;
            if (rolling) rolled += dt;
            if (rolled < shot_after) {         // (held a couple of frames ahead: this tick may run more or less often than frames)
                opts_.screenshot_after_frames = std::max(opts_.screenshot_after_frames, int(frame_number_) + 2);
                if (opts_.max_frames >= 0) opts_.max_frames = std::max(opts_.max_frames, opts_.screenshot_after_frames + 20);      // (a one-shot screenshot ends the run)
            } else if (af_log()) {
                for (const SpacejetFlight& f : spacejet_->flights)
                    if (f.home_base && f.base_phase == 5) log::infof("[airfield] the picture: aircraft %u at (%.0f, %.1f, %.0f), %.0f m/s", f.id, f.pos.x, f.pos.y, f.pos.z, f.speed);
            }
        }
    }
    int based = 0; bool runway_busy = false;
    for (const SpacejetFlight& f : spacejet_->flights) {
        if (f.dead || !f.home_base) continue;
        if (!f.destroying && f.taxi < 0) ++based;      // (the aircraft that taxi are not the patrol's)
        if (f.mode == JetMode::Base && f.base_phase != 2 && f.base_phase != 3) runway_busy = true;
    }
    A.based = based;
    // THE AIR TRAFFIC's movements of this field (2026-12-08, game/air_traffic.h; spacejets.cpp puts them in
    // field_moves when they are due): an ARRIVAL appears out over the sea and comes in on the approach (phase 3)
    // - after its landing it turns round, waits and leaves again; a DEPARTURE lines up when the runway is free (a
    // departure that waited 4 minutes for it is dropped). Until then a new aircraft lined up every 70 - 120 s.
    auto& Z = *spacejet_;
    A.next_departure -= dt;
    if (A.next_departure <= 0.0f && soon) { Z.field_moves.push_back({ game::air::Sortie{ game::air::Kind::Depart, game::air::kField, -1, Z.air_t, 1, 77u }, Z.air_t }); A.next_departure = 1e9f; }
    for (size_t i = 0; i < Z.field_moves.size();) {
        const auto& m = Z.field_moves[i];
        if (m.s.kind == game::air::Kind::Arrive) {
            SpacejetFlight f{};
            f.home_base = true; f.mode = JetMode::Base; f.base_phase = 3; f.base_s = 0.0f; f.scale = kJetScale;
            const glm::vec2 p = game::air::arrival_spawn(Z.coast, m.s.seed);
            f.pos = glm::vec3(p.x, std::max(sample_terrain_height(p.x, p.y), rt_.water_level) + 380.0f, p.y);
            const glm::vec2 to = glm::normalize(glm::vec2(airfield::kRwyX1 + 10000.0f, airfield::kRwyZ) - p + glm::vec2(1e-3f, 0.0f));
            f.fwd = glm::vec3(to.x, 0.0f, to.y); f.up = glm::vec3(0.0f, 1.0f, 0.0f);
            f.speed = 115.0f; f.sortie_max = 1000; f.gear_up = 1.0f; f.id = ++spacejet_->next_id;
            f.prev_pos = f.pos; f.prev_fwd = f.fwd; f.prev_up = f.up;
            spacejet_->flights.push_back(f);
            VulkanEngine::SpacejetState::Route r;
            r.id = f.id; r.seed = m.s.seed; r.kind = game::air::Kind::Arrive; r.sortie = m.s.k;
            Z.routes.push_back(r);
            log::infof("[jets] t=%.0f airfield sortie %d: aircraft %u arrives - out over the sea at (%.0f, %.0f), on its way to the approach of runway 27",
                       Z.air_t, m.s.k, f.id, double(p.x), double(p.y));
            Z.field_moves.erase(Z.field_moves.begin() + long(i));
            continue;
        }
        if (Z.air_t - m.since > 240.0) {
            log::infof("[jets] t=%.0f airfield sortie %d: the departure waited 4 minutes for the runway - dropped", Z.air_t, m.s.k);
            Z.field_moves.erase(Z.field_moves.begin() + long(i));
            continue;
        }
        ++i;
    }
    if (Z.field_moves.empty() || based >= 3 || runway_busy || taxi_runway_held()) return;
    const game::air::Sortie dep = Z.field_moves.front().s;
    Z.field_moves.erase(Z.field_moves.begin());
    SpacejetFlight f{};
    f.home_base = true;
    f.mode = JetMode::Base;
    f.base_phase = 0; f.base_s = 12.0f;                    // (lined up: 12 s, then the roll)
    f.scale = kJetScale;
    f.pos = glm::vec3(airfield::kRwyX0 + 25.0f, runway_top(airfield::kRwyX0 + 25.0f) + spacejet_->half_h * f.scale + A.jet_lift + (A.jet_lift > 0.0f ? 0.02f : 0.0f), airfield::kRwyZ);
    f.gear_up = 0.0f;
    f.fwd = glm::vec3(1.0f, 0.0f, 0.0f); f.up = glm::vec3(0.0f, 1.0f, 0.0f);
    f.speed = 0.0f;
    f.sortie_max = 3 + int(spacejet_->next_id % 3u);
    f.cruise_alt = 140.0f;
    f.id = ++spacejet_->next_id;
    f.prev_pos = f.pos; f.prev_fwd = f.fwd; f.prev_up = f.up;
    spacejet_->flights.push_back(f);
    {
        const game::air::Route d = game::air::departure_route(Z.coast, dep.seed);
        VulkanEngine::SpacejetState::Route r;
        r.id = f.id; r.seed = dep.seed; r.kind = game::air::Kind::Depart; r.sortie = dep.k;
        r.wps = d.wps; r.exit_dir = d.exit_dir; r.speed = d.speed;
        Z.routes.push_back(r);
    }
    log::infof("[jets] t=%.0f airfield sortie %d: aircraft %u lined up on runway 09 to leave", Z.air_t, dep.k, f.id);
}

// THE FLYABLE AIRCRAFT's stands (pilot.cpp): EVERY stand of the field (up to net::kMaxPlanes, the
// network's numbering). (2026-12-01, the owner: "jets outside the hangar are white and untextured. and
// we cannot fly them" - only the first two were flyable; the rest were baked into the static model
// in world space with no paint, as the paint (jet_livery, -9) is laid on in the model's own space.
// Now every parked aircraft is a live flight: painted, shadowed, boardable, flown, replicated.)
int VulkanEngine::airfield_flyable_count() const {
    if (!airfield_) return 0;
    return int(std::min<size_t>(airfield_->stands.size(), size_t(net::kMaxPlanes)));
}
// Where flyable aircraft `stand` stands: its middle (the model's, as a flight's pos), its nose, and how high
// that middle is over the ground on its gear (the flight model's gear_h). False: no such stand.
bool VulkanEngine::airfield_flyable_place(int stand, glm::vec3& pos, glm::vec3& fwd, float& gear_h) const {
    if (!airfield_ || !spacejet_ || stand < 0 || stand >= airfield_flyable_count()) return false;
    const glm::vec4 st = airfield_->stands[size_t(stand)];
    const float lift = airfield_->jet_lift + (airfield_->jet_lift > 0.0f ? 0.02f : 0.0f);
    gear_h = spacejet_->half_h * kJetScale + lift;
    pos = glm::vec3(st.x, st.y + gear_h, st.z);
    fwd = glm::vec3(std::sin(st.w), 0.0f, -std::cos(st.w));          // (the parked model is turned by -w about the vertical: its nose, -z, comes to this)
    return true;
}

// A patrol aircraft of the field's has flown its sorties: home. False: not one of ours.
bool VulkanEngine::airfield_take_home(SpacejetFlight& f) {
    if (!airfield_ || !f.home_base || f.leader_id != 0) return false;
    f.mode = JetMode::Base; f.base_phase = 3; f.base_s = 0.0f; f.mode_t = 0.0f;
    if (af_log()) log::infof("[airfield] aircraft %u comes home", f.id);
    return true;
}

// One step of an aircraft of the field's while it is the field's (JetMode::Base): what the patrol
// AI of props.cpp does not do - the ground, the take-off, the approach, the landing.
void VulkanEngine::airfield_fly(SpacejetFlight& f, float dt) {
    const float hh = (spacejet_ ? spacejet_->half_h : 0.6f) * f.scale;
    const float rz = airfield::kRwyZ;
    const int before = f.base_phase;
    const float lift = (airfield_ ? airfield_->jet_lift : 0.0f) + (airfield_ && airfield_->jet_lift > 0.0f ? 0.02f : 0.0f);
    auto ground_y = [&](float x) { return runway_top(x) + hh + lift; };      // (on its landing gear)
    // THE RUNWAY IS ONE AIRCRAFT'S AT A TIME: lined up, rolling, on final, rolling out, taxiing back
    // or turning round - `others(phases)`: is another of the field's aircraft in one of those?
    auto others = [&](std::initializer_list<int> ph) {
        if (taxi_runway_held()) return true;      // (one of the aircraft that taxi has it: npc/taxi.h's token)
        for (const SpacejetFlight& o : spacejet_->flights) {
            if (&o == &f || o.dead || o.destroying || !o.home_base || o.mode != JetMode::Base) continue;
            for (int p : ph) if (o.base_phase == p) return true;
        }
        return false;
    };
    // the gear: down on the ground and on final, up a few seconds after lift-off
    auto gear_to = [&](float want, float secs) { f.gear_up += glm::clamp(want - f.gear_up, -dt / secs, dt / secs); };
    auto on_ground_move = [&](float accel, float want, float zline = airfield::kRwyZ) {
        f.speed = accel >= 0.0f ? std::min(want, f.speed + accel * dt) : std::max(want, f.speed + accel * dt);
        f.pos += f.fwd * f.speed * dt;
        f.pos.z += (zline - f.pos.z) * std::min(1.0f, dt * 0.8f);        // (on the centre line - or, taxiing back, on its south half: the turn round goes north)
        f.pos.y = ground_y(f.pos.x);
        f.turn_g = 0.0f;
    };
    switch (f.base_phase) {
    case 0:     // lined up
        f.speed = 0.0f; f.pos.y = ground_y(f.pos.x);
        f.base_s -= dt;
        { static const bool runup = std::getenv("VIBE_AIRFIELD_RUNUP") != nullptr; if (runup) f.base_s = std::max(f.base_s, 1.0f); }
        if (f.base_s <= 0.0f && !others({ 4, 5 })) f.base_phase = 1;          // (not while one is on final or rolling out toward it)
        gear_to(0.0f, 1.0f);
        break;
    case 1: {   // the roll; the nose up at kRotate; off the ground a few seconds later
        f.fwd = glm::vec3(1.0f, 0.0f, 0.0f);
        on_ground_move(kRollAccel, 120.0f);
        if (f.speed > kRotate) {
            const float climb = std::min((f.speed - kRotate) * 0.02f, 0.21f);
            f.fwd = glm::normalize(glm::vec3(1.0f, climb, 0.0f));
            f.pos.y = ground_y(f.pos.x) + std::max(0.0f, (f.speed - kRotate - 4.0f) * 0.9f);
            if (f.speed > kRotate + 14.0f) f.base_phase = 2;
        }
        gear_to(0.0f, 1.0f);
        break; }
    case 2: {   // the climb-out over the coast, then the patrol
        f.speed = std::min(f.speed + 6.0f * dt, 125.0f);
        const glm::vec3 want = glm::normalize(glm::vec3(1.0f, 0.2f, 0.0f));
        f.fwd = turn_toward(f.fwd, want, 0.2f * dt);
        f.pos += f.fwd * f.speed * dt;
        f.up = glm::normalize(glm::vec3(0.0f, 1.0f, 0.0f) - f.fwd * f.fwd.y);
        if (f.pos.y > ground_y(f.pos.x) + 12.0f) gear_to(1.0f, 4.0f);          // (gear up once clear of the ground)
        if (f.pos.x > 2400.0f || f.pos.y > 66.0f + 220.0f) {
            f.mode = JetMode::Ingress; f.mode_t = 0.0f;
            f.target = glm::vec3(3000.0f, 0.0f, -600.0f);           // (out over the sea; from there the patrol AI chooses)
            f.base_phase = -1;
            if (af_log()) log::infof("[airfield] aircraft %u climbed out at (%.0f, %.0f, %.0f), %.0f m/s: on its route", f.id, f.pos.x, f.pos.y, f.pos.z, f.speed);
            return;
        }
        break; }
    case 3: {   // inbound: out to a turn-in point 10 km out over the sea (base_s 0), then onto the extended
                //  centre line westward - steering at a point 2 km ahead on it (base_s 1) - 300 m up
        const glm::vec3 fix(airfield::kRwyX1 + 10000.0f, 66.0f + 300.0f, rz);
        glm::vec3 aim;
        if (f.base_s < 0.5f) {
            aim = fix - f.pos;
            if (glm::length(glm::vec2(aim.x, aim.z)) < 1500.0f) f.base_s = 1.0f;
        } else {
            aim = glm::vec3(f.pos.x - 2000.0f, fix.y, rz) - f.pos;
        }
        aim.y = glm::clamp((fix.y - f.pos.y) * 0.15f, -40.0f, 40.0f);
        f.speed += (110.0f - f.speed) * std::min(1.0f, dt * 0.4f);
        const float rate = 3.5f * 9.81f / std::max(f.speed, 40.0f);
        const glm::vec3 nf = turn_toward(f.fwd, glm::normalize(glm::vec3(aim.x, aim.y * 4.0f, aim.z)), rate * dt);
        const glm::vec3 acc = (nf - f.fwd) / std::max(dt, 1e-5f) * f.speed;
        f.turn_g = glm::length(acc) / 9.81f;
        glm::vec3 up_t = acc + glm::vec3(0.0f, 9.81f, 0.0f);
        f.fwd = nf;
        up_t -= f.fwd * glm::dot(up_t, f.fwd);
        if (glm::length(up_t) > 1e-3f) f.up = glm::normalize(glm::mix(f.up, glm::normalize(up_t), 1.0f - std::exp(-dt * 3.0f)));
        f.pos += f.fwd * f.speed * dt;
        const float gnd = std::max(sample_terrain_height(f.pos.x, f.pos.z), rt_.water_level);
        if (f.pos.y < gnd + 120.0f) f.pos.y = gnd + 120.0f;
        // on the centre line, heading west, within 7 km: the final approach
        gear_to(1.0f, 4.0f);
        if (f.base_s > 0.5f && f.fwd.x < -0.97f && std::abs(f.pos.z - rz) < 60.0f && f.pos.x > airfield::kRwyX1 + 2500.0f && f.pos.x < airfield::kRwyX1 + 11000.0f) {
            // (cleared to land only with the runway free: else it extends - back out to the turn-in point and round again)
            if (!others({ 0, 1, 4, 5, 6, 7 })) f.base_phase = 4;
            else if (f.pos.x < airfield::kRwyX1 + 4000.0f) { f.base_s = 0.0f; if (af_log()) log::infof("[airfield] aircraft %u: the runway is not free - extends its approach", f.id); }
        }
        if (f.mode_t > 240.0f && others({ 0, 1, 4, 5, 6, 7 })) f.mode_t = 0.0f;
        if (f.mode_t > 240.0f) { f.pos = glm::vec3(airfield::kRwyX1 + 5000.0f, fix.y, rz); f.fwd = glm::vec3(-1.0f, 0.0f, 0.0f); f.base_phase = 4; }      // (it could not find its way: put on final)
        break; }
    case 4: {   // final: the 3 degree glide to runway 27's aiming point (300 m in), the flare
        const float aim_x = airfield::kRwyX1 - 300.0f;
        const float dist = f.pos.x - aim_x;
        const float gs_y = runway_top(aim_x) + hh + lift + std::max(dist, 0.0f) * kGlide;
        if (dist < 9000.0f) gear_to(0.0f, 4.0f);                              // (gear down on final)
        f.speed += (std::max(72.0f, 72.0f + dist * 0.008f) - f.speed) * std::min(1.0f, dt * 0.5f);
        glm::vec3 want(-1.0f, 0.0f, (rz - f.pos.z) / 400.0f);
        float vy = ((gs_y - f.pos.y) * 0.6f - f.speed * kGlide);                           // (down the glide path, onto it)
        if (f.pos.y < gs_y && dist > 1500.0f) vy = 0.0f;                                          // (below it, far out: level until it is met)
        want.y = vy / std::max(f.speed, 1.0f);
        if (dist < 60.0f) want.y = std::max(want.y, -0.012f);                                // (the flare)
        f.fwd = turn_toward(f.fwd, glm::normalize(want), 0.35f * dt);
        f.up = glm::normalize(glm::mix(f.up, glm::vec3(0.0f, 1.0f, 0.0f), 1.0f - std::exp(-dt * 2.0f)));
        f.up = glm::normalize(f.up - f.fwd * glm::dot(f.up, f.fwd));
        f.pos += f.fwd * f.speed * dt;
        f.turn_g = 0.0f;
        if (f.pos.y <= ground_y(f.pos.x) + 0.05f || (dist < -500.0f)) {
            f.pos.y = ground_y(f.pos.x);
            f.fwd = glm::vec3(-1.0f, 0.0f, 0.0f); f.up = glm::vec3(0.0f, 1.0f, 0.0f);
            f.base_phase = 5;
            log::infof("[airfield] aircraft %u touched down at x %.0f, %.0f m/s", f.id, f.pos.x, f.speed);
        }
        break; }
    case 5:     // the rollout, braking to a taxi
        f.fwd = glm::vec3(-1.0f, 0.0f, 0.0f);
        on_ground_move(-4.5f, kTaxi);         // (brakes and reversers: about 560 m from touch-down)
        gear_to(0.0f, 0.5f);
        if (f.speed <= kTaxi + 0.01f) f.base_phase = 6;
        break;
    case 6:     // the taxi back down the runway to its western end
        f.fwd = glm::vec3(-1.0f, 0.0f, 0.0f);
        on_ground_move(f.speed < kTaxi ? 1.0f : -1.0f, kTaxi, rz + 11.0f);
        if (f.pos.x < airfield::kRwyX0 + 35.0f) { f.base_phase = 7; f.base_s = 0.0f; }
        break;
    case 7: {   // the turn round on the runway's width, slowly
        f.base_s += dt;
        const float a = std::min(f.base_s / 14.0f, 1.0f) * 3.14159265f;        // (half a turn in 14 s, by the north)
        f.fwd = glm::vec3(-std::cos(a), 0.0f, -std::sin(a));
        f.speed = 2.5f;                                                   // (a 11 m radius: the turn stays on the 45 m of the runway)
        f.pos += f.fwd * f.speed * dt;
        gear_to(0.0f, 0.5f);
        f.pos.y = ground_y(f.pos.x);
        if (a >= 3.14159f) { f.fwd = glm::vec3(1.0f, 0.0f, 0.0f); f.base_phase = 0; f.base_s = 40.0f; f.speed = 0.0f; f.sorties = 0; f.t = 0.0f; f.trail.clear(); }
        break; }
    default:
        f.mode = JetMode::Ingress; break;
    }
    if (f.base_phase != before && af_log() && f.base_phase >= 0 && f.base_phase < 8)
        log::infof("[airfield] aircraft %u: %s at (%.0f, %.1f, %.0f), %.0f m/s", f.id, kPhase[f.base_phase], f.pos.x, f.pos.y, f.pos.z, f.speed);
}

// ====================================================================== the aircraft, near: parts, gear, exhaust
// THE AIRCRAFT'S PARTS (made on first use: airfield_poll). The patrol aircraft's model, each of its
// primitives a mesh part in the model's own frame with a ray-tracing structure; the landing gear
// (assets/airfield/jetgear.mesh: "u_" the legs' tops, "lN_" leg N's lower part, "wN_" its wheels)
// the same; the axles and wheel radii from jetgear.txt.
void VulkanEngine::airfield_jet_parts_make() {
    AirfieldState& A = *airfield_;
    if (A.gear_tried) return;
    A.gear_tried = true;
    for (auto& g : game::load_mesh_groups(res::where("asset:airfield/jetgear.mesh").c_str())) {
        if (g.mesh.idx.empty()) continue;
        AirfieldState::GearPart p;
        std::string mat = g.name;
        if (g.name.rfind("u_", 0) == 0) { p.kind = 0; mat = g.name.substr(2); }
        else if (g.name.size() > 3 && (g.name[0] == 'l' || g.name[0] == 'w') && g.name[2] == '_') { p.kind = g.name[0] == 'l' ? 1 : 2; p.leg = std::clamp(g.name[1] - '0', 0, 2); mat = g.name.substr(3); }
        game::LevelMesh& m = g.mesh;
        m.tex_albedo = m.tex_normal = -1; m.relief = 0.0f;
        m.tint = glm::vec3(0.5f);
        if (const place_package::Package* pk = place_package::open("airfield"))      // (the gear's paints are the airfield package's materials)
            if (const place_package::Material* k = pk->material(mat)) m.tint = k->tint;
        m.fallback = m.tint;
        m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
        for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
        std::vector<CastleMeshGpu> one{ make_mesh_part(m) };
        build_mesh_part_blas(one);
        p.part = one[0];
        A.gear.push_back(p);
    }
    if (FILE* fp = std::fopen("assets/airfield/jetgear.txt", "r")) {
        char line[200];
        while (std::fgets(line, sizeof(line), fp)) {
            int li = 0; glm::vec3 c; float r = 0.0f;
            if (std::sscanf(line, "axle %d %f %f %f %f", &li, &c.x, &c.y, &c.z, &r) == 5 && li >= 0 && li < 3) { A.axle[li] = c; A.wheel_r[li] = r; }
            else std::sscanf(line, "legs %f", &A.gear_legs);
        }
        std::fclose(fp);
    }
    if (A.gear.empty()) log::warnf("[airfield] assets/airfield/jetgear.mesh missing - the aircraft fly without gear (tools/airfield/make_vehicles.py)");
    // the model's primitives, as parts
    GltfModel jet = load_gltf("assets/spacejet/scene.gltf");
    for (const GltfPrimitive& pr : jet.primitives) {
        game::LevelMesh m;
        for (const Vertex& v : pr.vertices) m.verts.push_back({ v.position, v.normal, v.uv.x, v.uv.y });
        m.idx = pr.indices;
        if (m.idx.empty()) continue;
        m.tex_albedo = -1; m.tex_normal = -9; m.relief = 0.0f;      // (-9: the aircraft's paint, cube_surface_helpers.glsl jet_livery)
        m.tint = m.fallback = glm::vec3(pr.base_color);
        m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
        for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
        std::vector<CastleMeshGpu> one{ make_mesh_part(m) };
        build_mesh_part_blas(one);
        A.jet_body.push_back(one[0]);
    }
    log::infof("[airfield] the aircraft as parts: %zu of the model, %zu of the gear (axles: nose %.2f, mains %.2f model units)",
               A.jet_body.size(), A.gear.size(), double(A.axle[0].z), double(A.axle[1].z));
}

namespace {
// The aircraft's model matrix (as world_render.cpp builds it for the jets' pass: the asset's nose
// points -z).
glm::mat4 jet_model(glm::vec3 pos, glm::vec3 fwd, glm::vec3 up, float S, glm::vec3 centre_offset) {
    const glm::vec3 z = -glm::normalize(fwd);
    const glm::vec3 x = glm::normalize(glm::cross(up, z));
    const glm::vec3 y = glm::cross(z, x);
    return glm::mat4(glm::vec4(x, 0.0f), glm::vec4(y, 0.0f), glm::vec4(z, 0.0f), glm::vec4(pos, 1.0f)) *
           glm::scale(glm::mat4(1.0f), glm::vec3(S)) * glm::translate(glm::mat4(1.0f), centre_offset);
}
}  // namespace

// Where one part of the gear is, in the model's frame (multiply the model matrix by it): the body sat
// down on its struts (sink = the main legs' compression, pitched nose-down by the nose leg's), a
// lower leg slid up by its compression (the nose leg turned by the steering), a wheel turned about
// its axle; all of the gear raised by gear_up.
glm::mat4 VulkanEngine::airfield_gear_xf(const SpacejetFlight& f, int kind, int leg, float S, bool with_body) const {
    const AirfieldState& A = *airfield_;
    const float iS = 1.0f / std::max(S, 1e-4f);
    glm::mat4 M(1.0f);
    if (with_body) M = airfield_body_xf(f, S);
    if (kind < 0) return M;                                        // (the body itself)
    M = M * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, A.gear_legs * glm::smoothstep(0.0f, 1.0f, f.gear_up), 0.0f));
    if (kind == 0) return M;
    const glm::vec3 ax = A.axle[leg];
    M = M * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, f.comp[leg] * iS, 0.0f));
    if (leg == 0 && std::abs(f.steer) > 1e-4f)
        M = M * glm::translate(glm::mat4(1.0f), glm::vec3(ax.x, 0.0f, ax.z)) * glm::rotate(glm::mat4(1.0f), f.steer, glm::vec3(0.0f, 1.0f, 0.0f)) *
                glm::translate(glm::mat4(1.0f), glm::vec3(-ax.x, 0.0f, -ax.z));
    if (kind == 2) M = M * glm::translate(glm::mat4(1.0f), ax) * glm::rotate(glm::mat4(1.0f), f.wheel_ang[leg], glm::vec3(1.0f, 0.0f, 0.0f)) * glm::translate(glm::mat4(1.0f), -ax);
    return M;
}
glm::mat4 VulkanEngine::airfield_body_xf(const SpacejetFlight& f, float S) const {
    const AirfieldState& A = *airfield_;
    const float iS = 1.0f / std::max(S, 1e-4f);
    const float main = 0.5f * (f.comp[1] + f.comp[2]);
    const float wb = std::max(A.axle[1].z - A.axle[0].z, 0.1f) * S;     // (metres between the nose and the main wheels)
    const float pitch = std::atan2(f.comp[0] - main, wb);                // (nose down when the nose leg is more compressed)
    const glm::vec3 pv(0.0f, A.axle[1].y, A.axle[1].z);
    return glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -main * iS, 0.0f)) * glm::translate(glm::mat4(1.0f), pv) *
           glm::rotate(glm::mat4(1.0f), -pitch, glm::vec3(1.0f, 0.0f, 0.0f)) * glm::translate(glm::mat4(1.0f), -pv);
}

// The engine and the wheels of every aircraft, each frame (from airfield_jets_tick, before they move).
//   THROTTLE / AFTERBURNER from the flight's state: the field's own - lined up idle; the take-off roll
//   and the climb-out in full afterburner, which fades to dry thrust 150 m up; inbound cruise; on
//   final and on the runway no afterburner, idle; taxi idle. The patrol aircraft: cruise, the
//   afterburner in a hard pull (over 4.5 g) and in a loop.
//   WHEELS (the field's aircraft): on the ground they roll - turn rate = ground speed / radius,
//   reached within a tenth of a second (a touch-down spins them up from nothing); in the air they
//   run down (bearing drag, then the brake before they are raised). STRUTS: a spring and a damper a
//   leg, pressed by the weight on the wheels and, braking, more on the nose; at touch-down the
//   sink speed goes into the main legs. Nose wheel: steered through the turn round.
void VulkanEngine::airfield_jet_state(SpacejetFlight& f, float dt) {
    if (dt <= 0.0f) return;
    float thr_t = 0.75f, ab_t = 0.0f;
    if (f.mode == JetMode::Base) {
        switch (f.base_phase) {
        case 0: { static const bool runup = std::getenv("VIBE_AIRFIELD_RUNUP") != nullptr; thr_t = runup ? 1.0f : 0.12f; ab_t = runup ? 1.0f : 0.0f; break; }      // (VIBE_AIRFIELD_RUNUP=1: an engine run-up on the brakes, held)
        case 1: thr_t = 1.0f; ab_t = 1.0f; break;
        case 2: thr_t = 0.9f; ab_t = f.pos.y - runway_top(f.pos.x) < 150.0f ? 1.0f : 0.0f; break;
        case 3: thr_t = 0.55f; break;
        case 4: thr_t = 0.32f; break;
        case 5: thr_t = 0.05f; break;
        default: thr_t = 0.14f; break;
        }
    } else if (f.mode == JetMode::Taxi) {
        thr_t = f.taxi_thr; ab_t = f.taxi_ab;      // (what npc/taxi.h's aircraft does: off on its stand, idle, taxi power, the take-off)
    } else if (f.mode == JetMode::Player) {
        // (a flyable aircraft: the throttle and the afterburner its pilot sets - parked: the engine at idle,
        //  shut down when nobody sits in it)
        thr_t = f.pilot ? std::max(f.fc.throttle, 0.05f) : 0.0f;
        ab_t = f.pilot && f.fc.afterburner ? 1.0f : 0.0f;
    } else {
        ab_t = (f.mode == JetMode::Loop || f.turn_g > 4.5f) ? 1.0f : 0.0f;
        thr_t = 0.72f + 0.25f * ab_t;
    }
    f.thr += glm::clamp(thr_t - f.thr, -dt * 0.6f, dt * 0.8f);
    f.ab += glm::clamp(ab_t - f.ab, -dt * (f.mode == JetMode::Base && f.base_phase >= 4 ? 3.0f : 0.5f), dt * 2.5f);      // (lit in 0.4 s; out in 2 s - at once when it comes in to land)
    if (!(f.home_base || f.flyable) || !airfield_) return;
    const AirfieldState& A = *airfield_;
    const float S = (spacejet_ ? spacejet_->base_scale : 0.4f) * f.scale;
    const bool ground = f.mode == JetMode::Taxi ? f.taxi_ground : f.flyable ? f.fm.on_ground
                                  : f.mode == JetMode::Base && (f.base_phase == 0 || f.base_phase >= 5 || (f.base_phase == 1 && f.speed < kRotate + 4.0f));
    const float decel = (f.prev_speed - f.speed) / dt;
    f.prev_speed = f.speed;
    for (int leg = 0; leg < 3; ++leg) {
        const float r = std::max(A.wheel_r[leg] * S, 0.05f);
        const float want = ground ? f.speed / r : 0.0f;
        if (ground) f.wheel_w[leg] += (want - f.wheel_w[leg]) * std::min(1.0f, dt / 0.10f);
        else f.wheel_w[leg] *= std::exp(-dt * (f.gear_up > 0.01f ? 4.0f : 0.8f));
        f.wheel_ang[leg] = std::fmod(f.wheel_ang[leg] - f.wheel_w[leg] * dt, 6.2831853f);
        // the strut: rest compression with the weight on it, more on the nose under the brakes
        float target = 0.0f;
        if (ground) target = (leg == 0 ? 0.07f : 0.11f) + (leg == 0 ? 0.012f : -0.004f) * glm::clamp(decel, -8.0f, 8.0f);
        const float k = 160.0f, c = 15.0f;
        f.comp_v[leg] += (k * (target - f.comp[leg]) - c * f.comp_v[leg]) * dt;
        f.comp[leg] = glm::clamp(f.comp[leg] + f.comp_v[leg] * dt, -0.02f, 0.16f);
    }
    // the nose wheel: steered through the turn round (phase 7: half a turn in 14 s at 2.5 m/s, right)
    const float steer_t = (f.mode == JetMode::Base && f.base_phase == 7) ? -std::atan2(std::max(A.axle[1].z - A.axle[0].z, 0.1f) * S * (3.14159265f / 14.0f), 2.5f) : 0.0f;
    f.steer += (steer_t - f.steer) * std::min(1.0f, dt * 2.0f);
    if (f.mode == JetMode::Taxi) f.steer = -f.taxi_steer;      // (the sim steers it, at its own rate; here > 0 is left)
    // touch-down: the sink speed into the main struts, a puff of tyre smoke at each main wheel
    if (ground && !f.on_wheels && ((f.mode == JetMode::Base && f.base_phase == 5) || (f.flyable && f.t > 1.0f) || (f.mode == JetMode::Taxi && f.speed > 30.0f))) {
        f.comp_v[1] += 1.4f; f.comp_v[2] += 1.4f;
        const glm::mat4 M = jet_model(f.pos, f.fwd, f.up, S, spacejet_->centre_offset);
        for (int leg = 1; leg < 3; ++leg) {
            const glm::vec3 w = glm::vec3(M * glm::vec4(A.axle[leg], 1.0f));
            for (int k = 0; k < 4; ++k) airfield_->puffs.push_back({ w + glm::vec3(0.0f, -0.3f, float(k) * 0.9f), -0.05f * float(k), 0.8f + 0.25f * float(k) });
        }
    }
    f.on_wheels = ground;
}

// The parts drawn for the aircraft near the eye this frame (once a frame; mesh_parts_now asks
// several times). Within kJetPartsReach - at most four, the nearest - an aircraft is drawn as mesh
// parts: drawn into the G-buffer and the sun's shadow map and put into the ray-tracing structure
// like any mesh part, so it casts and takes shadows; the jets' own pass leaves it out (as_parts).
// Farther, or flashing from a hit, or going down: the jets' pass as before, no cost here.
void VulkanEngine::airfield_jet_instances() {
    AirfieldState& A = *airfield_;
    if (A.inst_frame == frame_number_) return;
    A.inst_frame = frame_number_;
    A.jet_inst.clear();
    if (!spacejet_ || A.jet_body.empty()) { if (spacejet_) for (auto& f : spacejet_->flights) f.as_parts = false; return; }
    static const bool off = std::getenv("VIBE_NO_JET_SHADOWS") != nullptr;
    const glm::vec3 eye = player_.eye_position();
    std::vector<std::pair<float, SpacejetFlight*>> near_f;
    for (auto& f : spacejet_->flights) {
        f.as_parts = false;
        if (off || f.dead || f.destroying || f.hit_flash_t > 0.0f || f.hidden) continue;
        const float d = glm::distance(f.pos, eye);
        if (d < kJetPartsReach) near_f.push_back({ d, &f });
    }
    std::sort(near_f.begin(), near_f.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    if (near_f.size() > 8) near_f.resize(8);       // (the two on the apron, the two in the hangar, the three that taxi)
    for (auto& nf : near_f) {
        SpacejetFlight& f = *nf.second;
        const float S = spacejet_->base_scale * f.scale;
        const glm::mat4 M = jet_model(f.pos, f.fwd, f.up, S, spacejet_->centre_offset);
        const glm::mat4 Mp = jet_model(f.prev_pos, f.prev_fwd, f.prev_up, S, spacejet_->centre_offset);
        auto place = [&](const CastleMeshGpu& src, const glm::mat4& L) {
            CastleMeshGpu g = src;                     // (shares the mesh and its ray-tracing structure)
            g.xf = M * L; g.xf_prev = Mp * L;
            glm::vec3 lo(1e9f), hi(-1e9f);
            for (int k = 0; k < 8; ++k) {
                const glm::vec3 c((k & 1) ? src.bmax.x : src.bmin.x, (k & 2) ? src.bmax.y : src.bmin.y, (k & 4) ? src.bmax.z : src.bmin.z);
                const glm::vec3 w = glm::vec3(g.xf * glm::vec4(c, 1.0f));
                lo = glm::min(lo, w); hi = glm::max(hi, w);
            }
            g.bmin = lo; g.bmax = hi;
            A.jet_inst.push_back(g);
        };
        const glm::mat4 B = (f.home_base || f.flyable) ? airfield_body_xf(f, S) : glm::mat4(1.0f);
        for (const CastleMeshGpu& p : A.jet_body) place(p, B);
        if ((f.home_base || f.flyable) && f.gear_up < 0.97f)
            for (const AirfieldState::GearPart& gp : A.gear) place(gp.part, airfield_gear_xf(f, gp.kind, gp.leg, S, true));
        f.as_parts = true;
    }
    { static size_t last = size_t(-1); if (af_log() && near_f.size() != last) { last = near_f.size(); log::infof("[airfield] aircraft drawn as parts (shadows, ray tracing): %zu, %zu instances", near_f.size(), A.jet_inst.size()); } }
}

// The landing gear of one of the field's aircraft that is drawn in the jets' own pass (far off),
// with its model matrix; the parts' own meshes (airfield_jet_parts_make).
void VulkanEngine::airfield_draw_jet_gear(VkCommandBuffer cmd, const SpacejetFlight& f, const glm::mat4& vp, const glm::mat4& prev_vp,
                                          const glm::mat4& model, const glm::mat4& prev_model) {
    if (!airfield_ || !(f.home_base || f.flyable) || f.gear_up > 0.97f || f.as_parts || airfield_->gear.empty() || !spacejet_) return;
    const float S = spacejet_->base_scale * f.scale;
    for (const AirfieldState::GearPart& p : airfield_->gear) {
        const glm::mat4 L = airfield_gear_xf(f, p.kind, p.leg, S, false);
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &p.part.mesh.vertex_buffer, &off);
        vkCmdBindIndexBuffer(cmd, p.part.mesh.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        PushConstants pc{};
        pc.mvp = vp * model * L;
        pc.model = model * L;
        pc.prev_mvp = prev_vp * prev_model * L;
        pc.color = glm::vec4(p.part.tint, 1.0f);
        pc.emissive = glm::vec4(0.0f);
        pc.tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, 0.0f);
        vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, p.part.mesh.index_count, 1, 0, 0, 0);
    }
}

// THE EXHAUST (fx.cpp's ribbons, for every aircraft that flies; `seg`: from, to, width, alpha,
// colour, kind - 0 smoke, 1 glow, 2 flame: fx_ribbon.frag kind 9, a soft body with a thin core,
// capped so the glare takes only a little of it). Per nozzle - the model has two side by side at
// its tail (its "VENT" pieces: model x +-0.42, y 0.845, z 6.16), D = 0.36 m across:
//   the core: a short hot glow in the nozzle, dull orange at idle to white-yellow at full power;
//   dry thrust: a faint short flame, no afterburner;
//   the afterburner: a long narrow cone anchored at the nozzle on the engine's axis (the model's
//     own -z, through its matrix - so it follows the body's pitch on the struts), 4 - 7 m by
//     throttle, at most 1.7 D wide, translucent, blue-violet at the nozzle to orange to dark red,
//     in 22 pieces each with a flicker of its own; and six shock diamonds - short bright nodes
//     0.85 D apart with darker gaps between, fading down the plume.
// Also the tyre smoke of touch-downs.
void VulkanEngine::airfield_jet_fx(const std::function<void(glm::vec3, glm::vec3, float, float, glm::vec3, int)>& seg,
                                   const std::function<void(glm::vec3, float, glm::vec3)>& blob, float now) {
    if (!spacejet_) return;
    static const glm::vec3 kNozzle[2] = { glm::vec3(-0.42f, 0.845f, 6.16f), glm::vec3(0.42f, 0.845f, 6.16f) };
    for (const auto& f : spacejet_->flights) {
        if (f.dead || f.destroying) continue;
        if (f.taxi >= 0 && f.thr < 0.02f) continue;      // (shut down on its stand: nothing glows)
        const float S = spacejet_->base_scale * f.scale;
        glm::mat4 M = jet_model(f.pos, f.fwd, f.up, S, spacejet_->centre_offset);
        if ((f.home_base || f.flyable) && airfield_ && f.as_parts) M = M * airfield_body_xf(f, S);
        const glm::vec3 back = glm::normalize(glm::vec3(M * glm::vec4(0.0f, 0.0f, 1.0f, 0.0f)));     // (the engine's axis: the model's +z is its tail)
        const float D = 0.45f * S;                                  // (the nozzle's width: its VENT piece, model units x the scale)
        for (int n = 0; n < 2; ++n) {
            const glm::vec3 p0 = glm::vec3(M * glm::vec4(kNozzle[n], 1.0f));
            const float ph = float(f.id) * 1.7f + float(n) * 2.3f;
            auto flick = [&](float k) { return 0.88f + 0.08f * std::sin(now * 43.0f + ph + k * 1.9f) + 0.04f * std::sin(now * 97.0f + ph * 2.1f + k * 3.7f); };
            // THE FLAME AS PUFFS (2026-11-28, the owner: "is the engine exhaust fire perfect AAA? make it"). Ribbons
            // along the engine's axis, seen from behind - the view the pilot's chase camera and every runway
            // watcher has - turned edge-on and zig-zagged into a thin squiggle. Now a dense chain of round soft
            // puffs along the axis (fx_ribbon.frag kind 13, additive): a solid body from every side. Spaced
            // closer than their radius, so no lumps from the side either.
            auto puffs = [&](float x0, float x1, float spacing, auto&& radius, auto&& colour) {
                const int N = std::clamp(int((x1 - x0) / spacing), 2, 120);
                for (int i = 0; i < N; ++i) {
                    const float u = (float(i) + 0.5f) / float(N);
                    const float x = x0 + (x1 - x0) * u;
                    blob(p0 + back * x, radius(u), colour(u, i));
                }
            };
            // the nozzle's own glow: dull orange at idle, white-yellow at full power, blue-white with the afterburner
            {
                const glm::vec3 c = glm::mix(glm::mix(glm::vec3(1.0f, 0.40f, 0.10f), glm::vec3(1.0f, 0.84f, 0.58f), f.thr), glm::vec3(0.85f, 0.85f, 1.0f), f.ab);
                blob(p0 + back * (0.05f * D), 0.75f * D, c * (0.7f + 1.1f * f.thr + 1.8f * f.ab) * flick(0.0f));
            }
            // dry thrust: a short faint flame, mostly heat (the shimmer: airfield_heat_sources)
            if (f.thr > 0.25f && f.ab < 0.95f) {
                const float k = (f.thr - 0.25f) * (1.0f - f.ab);
                const float L = 0.8f + 2.2f * f.thr;
                puffs(0.0f, L, 0.12f,
                      [&](float u) { return D * (0.48f - 0.25f * u); },
                      [&](float u, int i) { return glm::mix(glm::vec3(1.0f, 0.62f, 0.30f), glm::vec3(0.75f, 0.22f, 0.05f), u) * (0.10f * k * (1.0f - u) * flick(float(i) * 0.37f)); });
            }
            if (f.ab < 0.02f) continue;
            const float ab = glm::smoothstep(0.0f, 1.0f, f.ab);
            const float L = (5.5f + 4.0f * f.thr) * ab;                 // (9.5 m at full: about a fuselage length)
            // the body: translucent, widening out of the nozzle and tapering at its end; blue-violet where the
            // burning starts, through pink and orange to a dark red tip; flickering, but never sideways
            puffs(0.0f, L, 0.11f,
                  [&](float u) { return D * 0.72f * (1.0f + 0.55f * std::sin(3.14159f * std::min(u * 1.5f, 1.0f))) * (1.0f - 0.6f * glm::smoothstep(0.62f, 1.0f, u)); },
                  [&](float u, int i) {
                      const glm::vec3 col = u < 0.16f ? glm::mix(glm::vec3(0.45f, 0.48f, 1.0f), glm::vec3(0.95f, 0.55f, 0.85f), u / 0.16f)
                                          : u < 0.45f ? glm::mix(glm::vec3(0.95f, 0.55f, 0.85f), glm::vec3(1.0f, 0.55f, 0.18f), (u - 0.16f) / 0.29f)
                                                      : glm::mix(glm::vec3(1.0f, 0.55f, 0.18f), glm::vec3(0.65f, 0.12f, 0.03f), (u - 0.45f) / 0.55f);
                      return col * (0.22f * ab * std::pow(1.0f - u, 1.1f) * flick(float(i) * 0.31f));
                  });
            // the core: narrow, white-hot, the first half of it
            puffs(0.0f, 0.45f * L, 0.08f,
                  [&](float u) { return D * (0.34f - 0.14f * u); },
                  [&](float u, int i) { return glm::mix(glm::vec3(1.0f, 0.95f, 0.88f), glm::vec3(1.0f, 0.72f, 0.40f), u) * (0.32f * ab * (1.0f - u) * flick(5.0f + float(i) * 0.5f)); });
            // the shock diamonds: bright knots 0.9 D apart, darker between, fading down it - each a bright ring of
            // puffs round a hot point, so they read from behind as rings and from the side as knots
            for (int kd = 0; kd < 7; ++kd) {
                const float x = (0.75f + 0.9f * float(kd)) * D;
                if (x > L * 0.6f) break;
                const float fade = std::pow(0.72f, float(kd)) * ab * flick(10.0f + float(kd));
                const glm::vec3 c = glm::mix(glm::vec3(1.0f, 0.92f, 0.86f), glm::vec3(1.0f, 0.60f, 0.30f), float(kd) / 6.0f);
                blob(p0 + back * x, 0.38f * D, c * (1.3f * fade));
                blob(p0 + back * x, 0.70f * D, c * (0.35f * fade));
            }        }
    }
    taxi_light_blobs(blob, now);       // (the lamps of the aircraft that taxi: taxi_world.cpp)
    // tyre smoke where the wheels touched down: grey puffs that grow, drift and fade
    if (airfield_)
        for (const AirfieldState::Puff& p : airfield_->puffs) {
            if (p.age <= 0.0f) continue;
            const float a = glm::clamp(1.0f - p.age / 2.4f, 0.0f, 1.0f);
            const glm::vec3 c = p.p + glm::vec3(0.0f, 0.4f * p.age, 0.0f) + wind_vel_ * (0.35f * p.age);
            const float w = p.size * (0.6f + 1.4f * p.age);
            seg(c - glm::vec3(0.0f, 0.0f, 0.5f * w), c + glm::vec3(0.0f, 0.0f, 0.5f * w), w, 0.55f * a * a, glm::vec3(0.78f, 0.78f, 0.80f), 0);
        }
}

// THE FLAMES LIGHT WHAT IS ROUND THEM (descriptors.cpp's glow lights): a light a little behind the nozzles
// of every aircraft near the eye whose engines burn hard - orange, strongest with the afterburner (the
// runway, the hangar's front, the aircraft's own tail at night). Pairs: position + radius, colour x strength.
void VulkanEngine::airfield_exhaust_lights(std::vector<glm::vec4>& out) const {
    if (!spacejet_) return;
    pilot_nav_lights(out);          // (the flown aircraft's navigation lights, L: jeep.cpp)
    bus_lights(out);                // (the shuttle bus's head lights after dusk: rocket.cpp)
    taxi_glow_lights(out);          // (the lights of the aircraft that taxi: taxi_world.cpp)
    const glm::vec3 eye = player_.eye_position();
    for (const auto& f : spacejet_->flights) {
        if (f.dead || f.destroying || (f.thr < 0.35f && f.ab < 0.05f)) continue;
        if (glm::distance(f.pos, eye) > 700.0f) continue;
        const float S = spacejet_->base_scale * f.scale;
        const glm::vec3 back = -glm::normalize(f.fwd);
        const glm::vec3 p = f.pos + back * (6.16f * S + 1.2f + 2.0f * f.ab) - glm::normalize(f.up) * 0.2f;
        const float inten = 0.25f * std::max(f.thr - 0.35f, 0.0f) + 1.4f * f.ab;      // (a fire's light: it shows at dusk and on what is near, it does not light the apron by day)
        out.push_back(glm::vec4(p, 6.0f + 12.0f * f.ab));
        out.push_back(glm::vec4(glm::vec3(1.0f, 0.55f, 0.24f) * inten, 0.0f));
    }
}

// Hot air behind the engines (lens_fx.cpp's heat shimmer): every aircraft within 250 m, a source
// at each nozzle's plume, by thrust (idle on the runway: a little; afterburner: a lot).
void VulkanEngine::airfield_heat_sources(std::vector<glm::vec4>& out, glm::vec3 eye) const {
    if (!spacejet_) return;
    for (const auto& f : spacejet_->flights) {
        if (f.dead || f.destroying || glm::distance(f.pos, eye) > 250.0f || (f.taxi >= 0 && f.thr < 0.02f)) continue;
        const float S = spacejet_->base_scale * f.scale;
        const glm::vec3 back = -glm::normalize(f.fwd);
        const glm::vec3 tail = f.pos + back * (6.4f * S);
        // (2026-11-28: the shimmer sat on the flame itself at up to x 3 - it bent the afterburner into a zig-zag.
        //  The hot air that shimmers is beyond the flame, where it has cooled to clear gas; gentler, wider)
        const float k = 0.25f + 0.35f * f.thr + 0.45f * f.ab;
        const float plume = (5.5f + 4.0f * f.thr) * f.ab;
        out.push_back(glm::vec4(tail + back * (plume + 2.0f + 1.5f * f.thr), 1.2f + 1.0f * f.ab + 0.6f * f.thr));
        out.push_back(glm::vec4(k, 0.4f, 0.6f, 6.0f));
    }
}

// The ray-tracing structure's signature (rt.cpp): while an aircraft is near enough to be drawn as
// parts, a new one every frame (its parts move); otherwise nothing changes it.
uint64_t VulkanEngine::airfield_jet_signature() const {
    if (!airfield_ || !spacejet_ || airfield_->jet_body.empty() || !globe::current().home) return 0;
    const glm::vec3 eye = player_.eye_position();
    uint64_t n = 0;
    for (const auto& f : spacejet_->flights)
        if (!f.dead && !f.destroying && glm::distance(f.pos, eye) < kJetPartsReach) ++n;
    return n ? (frame_number_ * 8u + n) : 0;
}

// The aircraft near the eye as mesh parts (castle_mesh.cpp mesh_parts_now puts them FIRST: the
// ray-tracing structure has room for 8192 instances and was full by the time the airfield's parts
// came - the rock formations' thousands of parts go before them - so a jet at the end cast no
// ray-traced shadow).
void VulkanEngine::airfield_jet_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!airfield_ || !globe::current().home) {
        // (away from home none is drawn as parts: else an aircraft near the eye when the chart changed kept
        //  last frame's as_parts and the jets' own pass - world_render.cpp - left it out too)
        if (spacejet_) for (auto& f : spacejet_->flights) f.as_parts = false;
        return;
    }
    const_cast<VulkanEngine*>(this)->airfield_jet_instances();       // (placed once a frame: mesh_parts_now is asked several times)
    for (const CastleMeshGpu& g : airfield_->jet_inst) out.push_back(&g);
}
}  // namespace vibe
