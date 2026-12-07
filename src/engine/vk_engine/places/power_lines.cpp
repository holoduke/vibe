// THE POWER LINES in the game (2026-12-06). The rules - the level's file, where towers stand, the catenary - are
// engine/power_line.h (no engine types, tests/test_power_line.cpp); the models: tools/power/make_pylons.py ->
// assets/power/pylons.mesh, pylons.def; the level's lines: assets/world/home.powerlines.
//
//   power_lines_init   at start-up: the file is read and every line's towers are stood on the ground as it is
//                      drawn (numbers only: a few microseconds a tower, so thousands cost nothing to start with).
//                      Their solid boxes go into the level's own list - a car, a walker and an aircraft strike a
//                      tower anywhere, loaded or not -, their feet into the ground cover's footprints (no grass
//                      through the concrete: engine/ground_cover.h).
//   power_lines_poll   on the first frame the KINDS are made (suspension tower, tall, angle / terminal, marker
//                      balls, the substation) and the towers given to an OBJECT FIELD (places/objects.cpp): a
//                      kind's meshes, levels of detail and ray-tracing structure exist once however many towers
//                      stand; cells of 512 m come and go round the eye. A tower's lattice is drawn within
//                      kSilFrom metres, its SILHOUETTE - 72 triangles - beyond.
//                      Every frame: the spans within kTubeIn metres get their wires as tubes (one span a frame,
//                      uploads not waited for) - for the ray-traced shadows only: the camera's passes do not draw them.
//   power_lines_fx     (fx.cpp, through power_fx) THE WIRES: every span within kWireReach of the eye, in view, as
//                      ribbons turned to the eye along the catenary. A wire is 3 cm thick: from 30 m on it is
//                      under a pixel, and a mesh that thin crawls. A ribbon is never narrower than kWirePx
//                      pixels - wide enough that every pixel row it crosses has a pixel centre in it - with its
//                      opacity falling off to its edges, and carries how much thinner the wire is than the
//                      ribbon as its opacity: the wire thins to a faint even line with distance instead of
//                      breaking into dots, and fades out altogether over the last third of the reach.
//                      (Measured wrong first: at 1.25 px without the fall-off the wires were rows of dots.)
//   power_wire_hit     an aircraft against the conductors (pilot.cpp)
//   power_map          VIBE_DUMP_MAP: the lines on the plan (drawn into world.cpp's file at the end of power_lines_init)
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/power.h"
#include "engine/frustum.h"
#include "engine/globe.h"
#include "engine/ground_cover.h"
#include "engine/highway.h"
#include "engine/log.h"
#include "engine/object_field.h"
#include "engine/power_station.h"
#include "engine/terrain.h"
#include "engine/world_places.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace vibe {

void power_dress(game::LevelMesh& m, const std::string& name, glm::vec3 base);      // (power_station.cpp)

namespace {
constexpr float kSilFrom = 450.0f;          // a tower's lattice within, its silhouette beyond (x the tower's scale)
constexpr float kWireReach = 2400.0f;       // the wires are drawn this far
constexpr float kWirePx = 2.6f;             // a ribbon's least width, in render pixels (its opacity falls off to its edges: fx_ribbon.frag kind 16)
constexpr float kWireSeen = 0.7f, kWireFloor = 0.22f, kWireKeep = 1500.0f;      // ... not under the floor within kWireKeep metres; from there the fade to kWireReach          // how a wire under a pixel fades: (its width / the ribbon's) to this power
constexpr float kTubeIn = 110.0f, kTubeOut = 165.0f;      // a span's wires as tubes within / given back beyond
constexpr float kCondR = 0.016f, kEarthR = 0.009f, kBundle = 0.2f;      // a conductor's radius, the earth wire's, half the twin bundle's spacing
bool pl_log() { static const bool on = std::getenv("VIBE_LOG_POWER") != nullptr; return on; }

const char* kKindName[6] = { "sus", "tall", "ang", "ball_r", "ball_w", "sub" };

// the box round a kind's box where the support stands (turned and scaled)
collision::AABB placed_box(const power::Support& s, glm::vec3 lo, glm::vec3 hi) {
    const glm::vec2 f = power::dir_of(s.yaw), r(-f.y, f.x);
    collision::AABB a; a.min = glm::vec3(1e9f); a.max = glm::vec3(-1e9f);
    for (int k = 0; k < 4; ++k) {
        const float x = (k & 1) ? hi.x : lo.x, z = (k & 2) ? hi.z : lo.z;
        const glm::vec2 q = glm::vec2(s.foot.x, s.foot.z) + (r * x + f * z) * s.scale;
        a.min = glm::min(a.min, glm::vec3(q.x, s.foot.y + lo.y * s.scale, q.y)); a.max = glm::max(a.max, glm::vec3(q.x, s.foot.y + hi.y * s.scale, q.y));
    }
    return a;
}

// what an object field's cells hold: made once at start, never changed (a fill reads it on a worker)
struct FieldData { float cell = 512.0f; std::unordered_map<uint64_t, std::vector<objf::Inst>> cells; };
std::shared_ptr<FieldData> g_field;

// one wire of a span as a tube (three sides): for the nearest spans
void tube(game::LevelMesh& m, const power::Catenary& c, float r, glm::vec3 off, int n) {
    const glm::vec3 along = glm::normalize(glm::vec3(c.b.x - c.a.x, 0.0f, c.b.z - c.a.z));
    const glm::vec3 side(-along.z, 0.0f, along.x), up(0.0f, 1.0f, 0.0f);
    const uint32_t base = uint32_t(m.verts.size());
    for (int i = 0; i <= n; ++i) {
        const glm::vec3 p = c.at(float(i) / float(n)) + off;
        for (int k = 0; k < 3; ++k) {
            const float a = 2.0943951f * float(k) + 0.5236f;
            const glm::vec3 nrm = side * std::cos(a) + up * std::sin(a);
            const glm::vec3 q = p + nrm * r;
            m.verts.push_back({ q, nrm, float(k) / 3.0f, float(i) });
            m.bmin = glm::min(m.bmin, q); m.bmax = glm::max(m.bmax, q);
        }
    }
    for (int i = 0; i < n; ++i)
        for (uint32_t k = 0; k < 3; ++k) {
            const uint32_t a = base + uint32_t(i) * 3 + k, b = base + uint32_t(i) * 3 + (k + 1) % 3, c2 = a + 3, d = b + 3;
            for (uint32_t v : { a, c2, b, b, c2, d }) m.idx.push_back(v);
        }
}
}  // namespace

void VulkanEngine::power_lines_init() {
    if (!power_) return;
    PowerState& P = *power_;
    {
        std::ifstream kd("assets/power/pylons.def");
        if (!kd.good() || !power::parse_kinds(kd, P.kinds)) { log::warnf("[power] assets/power/pylons.def missing - no power lines (blender -b --python tools/power/make_pylons.py)"); return; }
    }
    power::File F;
    {
        std::ifstream in("assets/world/home.powerlines");
        std::string err;
        if (!in.good()) { log::warnf("[power] assets/world/home.powerlines missing - no power lines"); return; }
        if (!power::parse(in, F, &err)) { log::warnf("[power] assets/world/home.powerlines: %s - no power lines", err.c_str()); return; }
    }
    const float wl = rt_.water_level;
    const places::Registry& R = places::home();
    const int rocks = R.layer("rocks"), trees = R.layer("trees");
    // a bridge's or a flyover's deck over (x, z): the wires must clear it as they clear the ground, and no tower stands under it
    auto deck_h = [](float x, float z, float& h) {
        bool any = false;
        if (highway::ready()) for (int li = 0; li < highway::line_count(); ++li) { float hh; if (highway::deck_of(li, x, z, hh)) { h = any ? std::max(h, hh) : hh; any = true; } }
        return any;
    };
    const auto t_start = std::chrono::steady_clock::now();
    power::Ground G;
    // the ground as it is drawn from close by (the formula's full octaves and the near relief)
    G.height = [wl, deck_h](float x, float z) {
        const float h = world_ground_height(x, z, wl, 9);
        float top = std::max(h + raymarch_ground_relief(x, z, h, wl), wl), dk;      // (over the water: the water)
        if (deck_h(x, z, dk)) top = std::max(top, dk);                              // (over a bridge: its deck)
        return top;
    };
    G.blocked = [&, wl](float x, float z, float r) {
        for (int k = 0; k < 5; ++k) {       // (not in the water, nor on its edge: the middle and four points round it)
            const float px = x + (k == 1 ? r : k == 2 ? -r : 0.0f), pz = z + (k == 3 ? r : k == 4 ? -r : 0.0f);
            if (world_ground_height(px, pz, wl, 9) < wl + 1.2f) return true;
        }
        if (highway::ready() && highway::distance(x, z) < r + 9.0f) return true;       // (not on a road, nor on its verge)
        for (int k = 0; k < 5; ++k) {                                                  // (not under a flyover)
            float dk; const float e = r + 7.0f;
            if (deck_h(x + (k == 1 ? e : k == 2 ? -e : 0.0f), z + (k == 3 ? e : k == 4 ? -e : 0.0f), dk)) return true;
        }
        // (not in a place: one that keeps the woods off is built on; the rocks' layer catches the rest - but for the
        //  launch site, which keeps rocks 80 m further off than it is built)
        if (trees >= 0 && R.blocked(trees, x, z, r)) return true;
        const places::Place* pl = rocks >= 0 ? R.blocking(rocks, x, z, r) : nullptr;
        return pl && pl->id != "launch_site";
    };
    // (over a road 4 m more than over the land, over water 3 m: a lorry, a mast)
    G.extra = [wl, deck_h](float x, float z) {
        float dk;
        if ((highway::ready() && highway::distance(x, z) < 8.0f) || deck_h(x, z, dk)) return 4.0f;
        return world_ground_height(x, z, wl, 9) < wl ? 3.0f : 0.0f;
    };
    const glm::vec3 base = P.base;
    auto gantry = [&](const power::Node& n, power::Support& s) {
        // THE STATION'S LINE GANTRY (tools/power/make_station.py switchyard: two bays, three phases each, 4.5 m
        // apart, the bays' middles 18 m either side; the strings' ends 16.6 m over the paving; an earth peak at 25 m)
        static const float kX[6] = { -22.5f, -18.0f, -13.5f, 13.5f, 18.0f, 22.5f };
        const glm::vec2 f = power::dir_of(n.yaw), r(-f.y, f.x);
        s.foot.y = base.y;
        for (int i = 0; i < 6; ++i) { const glm::vec2 q = n.p + r * kX[i]; s.in[i] = s.out[i] = glm::vec3(q.x, base.y + 16.6f, q.y); }
        s.in[6] = s.out[6] = glm::vec3(n.p.x, base.y + 25.0f, n.p.y);
        return true;
    };
    for (size_t li = 0; li < F.lines.size(); ++li) power::place(F, li, P.kinds, G, gantry, P.net);
    P.index.build(P.net, 512.0f);
    for (const power::SubDef& sd : F.subs) {
        // a yard stands on a raft at the highest ground under it (its concrete goes 6 m down)
        float top = -1e9f;
        for (float dz = -16.0f; dz <= 16.0f; dz += 8.0f) for (float dx = -16.0f; dx <= 16.0f; dx += 8.0f) top = std::max(top, G.height(sd.p.x + dx, sd.p.y + dz));
        P.subs.push_back({ glm::vec3(sd.p.x, top + 0.15f, sd.p.y), sd.turns });
    }
    // a substation's gantries stand on its raft, not on the ground beside it
    for (power::Support& s : P.net.supports) {
        if (s.kind != power::TowerKind::SubGantry) continue;
        float best = 1e9f; const PowerState::Sub* sb = nullptr;
        for (const PowerState::Sub& q : P.subs) { const float d = glm::distance(glm::vec2(q.at.x, q.at.z), glm::vec2(s.foot.x, s.foot.z)); if (d < best) { best = d; sb = &q; } }
        if (!sb) continue;
        const float dy = sb->at.y - s.foot.y;
        s.foot.y += dy; for (int i = 0; i < 7; ++i) { s.in[i].y += dy; s.out[i].y += dy; }
    }
    // what the object field holds, by cell; what is solid; the feet's footprints; the tall towers' lights
    auto data = std::make_shared<FieldData>();
    auto cell_of = [&](glm::vec3 p) { return objf::cell_key(glm::ivec2(int(std::floor(p.x / data->cell)), int(std::floor(p.z / data->cell)))); };
    auto kdef = [&](const char* nm) -> const power::KindDef* { for (const power::KindDef& k : P.kinds) if (k.name == nm) return &k; return nullptr; };
    std::vector<cover::Strip> strips;
    int n_kind[5] = {};
    size_t boxes = 0;
    for (const power::Support& s : P.net.supports) {
        ++n_kind[int(s.kind)];
        if (s.kind == power::TowerKind::Gantry || s.kind == power::TowerKind::SubGantry) continue;
        const int ki = s.kind == power::TowerKind::Sus ? 0 : s.kind == power::TowerKind::Tall ? 1 : 2;
        objf::Inst I; I.pos = s.foot; I.yaw = -s.yaw; I.scale = s.scale; I.kind = uint32_t(ki);      // (an object's turn runs the other way round: objects.cpp inst_matrix)
        data->cells[cell_of(s.foot)].push_back(I);
        const power::KindDef* k = kdef(kKindName[ki]);
        if (!k) continue;
        for (const auto& b : k->boxes) {
            // (a long thin box - a cross-arm - is cut along its length: the box round a turned box would be a square)
            const glm::vec3 e = b.second - b.first;
            const int cut = std::clamp(int(std::max(e.x, e.z) / std::max(std::min(e.x, e.z), 0.5f) / 2.0f), 1, 8);
            for (int c = 0; c < cut; ++c) {
                glm::vec3 lo = b.first, hi = b.second;
                if (e.x > e.z) { lo.x = b.first.x + e.x * float(c) / float(cut); hi.x = b.first.x + e.x * float(c + 1) / float(cut); }
                else { lo.z = b.first.z + e.z * float(c) / float(cut); hi.z = b.first.z + e.z * float(c + 1) / float(cut); }
                world_.aabbs.push_back(placed_box(s, lo, hi)); ++boxes;
            }
        }
        const glm::vec2 f = power::dir_of(s.yaw), r(-f.y, f.x);
        for (const glm::vec3& ft : k->feet) {
            const glm::vec2 q = glm::vec2(s.foot.x, s.foot.z) + (r * ft.x + f * ft.y) * s.scale;
            strips.push_back({ q - r * (ft.z * s.scale), q + r * (ft.z * s.scale), ft.z * s.scale });
        }
        if (s.kind == power::TowerKind::Tall) P.line_beacons.push_back(s.foot + glm::vec3(0.0f, (k->height + 0.3f) * s.scale, 0.0f));
    }
    if (const power::KindDef* ks = kdef("sub")) {
        for (const PowerState::Sub& sb : P.subs) {
            power::Support s; s.foot = sb.at; s.yaw = float(sb.turns) * 1.5707963f; s.scale = 1.0f;
            objf::Inst I; I.pos = sb.at; I.yaw = -s.yaw; I.scale = 1.0f; I.kind = 5u;
            data->cells[cell_of(sb.at)].push_back(I);
            for (const auto& b : ks->boxes) { world_.aabbs.push_back(placed_box(s, b.first, b.second)); ++boxes; }
            const glm::vec2 f = power::dir_of(s.yaw), r(-f.y, f.x);
            strips.push_back({ glm::vec2(sb.at.x, sb.at.z) - f * 16.0f, glm::vec2(sb.at.x, sb.at.z) + f * 16.0f, 18.0f });
            for (const glm::vec3& l : ks->lights) { const glm::vec2 q = glm::vec2(sb.at.x, sb.at.z) + r * l.x + f * l.z; P.line_lamps.push_back(glm::vec3(q.x, sb.at.y + l.y, q.y)); }
        }
    }
    // AERIAL MARKER BALLS on the earth wire of the spans the file marks: every 35 m, red and white in turn
    for (const power::Span& sp : P.net.spans) {
        if (!sp.balls) continue;
        const power::Catenary c(P.net.supports[sp.a].out[6], P.net.supports[sp.b].in[6], sp.c_earth);
        const int n = std::max(2, int(c.L / 35.0f));
        for (int i = 1; i < n; ++i) {
            objf::Inst I; I.pos = c.at(float(i) / float(n)); I.yaw = 0.0f; I.scale = 1.0f; I.kind = (i % 2) ? 3u : 4u;
            data->cells[cell_of(I.pos)].push_back(I);
        }
    }
    cover::home().set("power_lines", strips);
    g_field = data;
    P.lines_ok = !P.net.supports.empty();
    // what was made of the file, line by line
    for (size_t li = 0; li < F.lines.size(); ++li) {
        int tow = 0, tall = 0, ang = 0, spans = 0; float len = 0.0f, low = 1e9f, longest = 0.0f;
        for (const power::Support& s : P.net.supports) if (s.line == li) { tow += s.kind <= power::TowerKind::Ang; tall += s.kind == power::TowerKind::Tall; ang += s.kind == power::TowerKind::Ang; }
        for (const power::Span& sp : P.net.spans) {
            if (sp.line != li) continue;
            const power::Support &A = P.net.supports[sp.a], &B = P.net.supports[sp.b];
            const float l = glm::distance(glm::vec2(A.foot.x, A.foot.z), glm::vec2(B.foot.x, B.foot.z));
            ++spans; len += l; longest = std::max(longest, l); low = std::min(low, power::span_clearance(A, B, sp.c, G));
        }
        log::infof("[power] line '%s' (%s): %d towers (%d tall, %d angle / terminal), %d spans, %.0f m of wire run, the longest span %.0f m, the least clearance %.1f m",
                   F.lines[li].id.c_str(), F.lines[li].cls == power::Class::Trunk ? "trunk" : "branch", tow, tall, ang, spans, double(len), double(longest), double(low));
    }
    if (pl_log())
        for (size_t i = 0; i < P.net.supports.size(); ++i) {
            const power::Support& s = P.net.supports[i];
            log::infof("[power]   support %zu line %d kind %d at (%.0f, %.1f, %.0f) yaw %.2f", i, int(s.line), int(s.kind), double(s.foot.x), double(s.foot.y), double(s.foot.z), double(s.yaw));
        }
    if (pl_log())
        for (const power::Span& sp : P.net.spans) {
            const power::Support &A = P.net.supports[sp.a], &B = P.net.supports[sp.b];
            const float c = power::span_clearance(A, B, sp.c, G);
            if (c < power::rule_of(F.lines[sp.line].cls).clearance) log::infof("[power]   span %u-%u of '%s' is short of its clearance: %.1f m", sp.a, sp.b, F.lines[sp.line].id.c_str(), double(c));
        }
    if (pl_log()) for (const PowerState::Sub& sb : P.subs) log::infof("[power]   substation at (%.0f, %.1f, %.0f), %d quarter turns", double(sb.at.x), double(sb.at.y), double(sb.at.z), sb.turns);
    log::infof("[power] the lines: placed in %.0f ms; %zu supports, %zu spans, %zu substations, %zu solid boxes, %zu footprints; %d spans short of their clearance%s",
               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_start).count(), P.net.supports.size(), P.net.spans.size(), P.subs.size(), boxes, strips.size(), P.net.short_clearance, highway::ready() ? "" : " (the roads were not there yet: towers may stand on one)");
    // VIBE_DUMP_MAP (world.cpp) wrote its plan before the places were made: the lines and the plot are drawn into
    // that file here (the same statement: <file.ppm>[,x0,z0,x1,z1[,metres per pixel]]).
    if (const char* dm = std::getenv("VIBE_DUMP_MAP")) {
        char file[512] = "map.ppm";
        float x0 = -200.0f, z0 = -150.0f, x1 = 2100.0f, z1 = 1000.0f, mpp = 2.0f;
        std::sscanf(dm, "%511[^,],%f,%f,%f,%f,%f", file, &x0, &z0, &x1, &z1, &mpp);
        int W = 0, H = 0, mx = 0;
        if (FILE* f = std::fopen(file, "rb")) {
            std::vector<uint8_t> img;
            if (std::fscanf(f, "P6 %d %d %d", &W, &H, &mx) == 3 && W > 0 && H > 0 && std::fgetc(f) != EOF) {
                img.resize(size_t(W) * size_t(H) * 3);
                if (std::fread(img.data(), 1, img.size(), f) != img.size()) img.clear();
            }
            std::fclose(f);
            if (!img.empty()) {
                power_map(img, W, H, x0, z0, mpp);
                if (FILE* o = std::fopen(file, "wb")) { std::fprintf(o, "P6\n%d %d\n255\n", W, H); std::fwrite(img.data(), 1, img.size(), o); std::fclose(o); }
                log::infof("[map] the power lines and the station's plot drawn into %s", file);
            }
        }
    }
}

void VulkanEngine::power_lines_poll() {
    if (!power_ || !power_->lines_ok) return;
    PowerState& P = *power_;
    if (!P.kinds_made) {
        P.kinds_made = true;
        // THE KINDS: pylons.mesh's blocks by their first word. A kind's silhouette (material p_sil) is drawn only
        // beyond kSilFrom (show_m < 0: objects.cpp), everything else only within it or its own distance.
        std::vector<game::MeshGroup> groups = game::load_mesh_groups("assets/power/pylons.mesh");
        if (groups.empty()) { log::warnf("[power] assets/power/pylons.mesh missing - the lines have no towers (blender -b --python tools/power/make_pylons.py)"); return; }
        for (int k = 0; k < 6; ++k) {
            std::vector<game::LevelMesh> ms;
            const std::string pre = std::string(kKindName[k]) + ".";
            for (auto& g : groups) {
                if (g.name.compare(0, pre.size(), pre) != 0 || g.mesh.idx.empty()) continue;
                power_dress(g.mesh, g.name, glm::vec3(0.0f));
                const bool sil = g.name.find("p_sil") != std::string::npos;
                const float lim = k == 5 ? 700.0f : kSilFrom;
                if (k == 3 || k == 4) g.mesh.show_m = 0.0f;                    // (a marker ball: one mesh at every distance)
                else if (sil) g.mesh.show_m = -lim;
                else g.mesh.show_m = g.mesh.show_m > 0.0f ? std::min(g.mesh.show_m, lim) : lim;
                ms.push_back(std::move(g.mesh));
            }
            if (!ms.empty()) P.obj_kind[k] = objects_add_kind(kKindName[k], ms, false);
        }
        // the kinds' numbers in the cells are 0..5 in that order: the field's fill maps them
        std::shared_ptr<FieldData> data = g_field;
        int map[6]; for (int k = 0; k < 6; ++k) map[k] = P.obj_kind[k];
        objects_add_layer(data->cell, 7000.0f, [data, map](glm::ivec2 c, float, std::vector<objf::Inst>& out) {
            auto it = data->cells.find(objf::cell_key(c));
            if (it == data->cells.end()) return;
            for (objf::Inst I : it->second) { if (I.kind > 5u || map[I.kind] < 0) continue; I.kind = uint32_t(map[I.kind]); out.push_back(I); }
        });
    }
    // THE NEAREST SPANS' WIRES AS TUBES: one span a frame is made, those left behind are given back
    if (!globe::current().home) return;
    const glm::vec3 eye = player_.eye_position();
    auto span_dist = [&](const power::Span& sp) {
        const power::Support &A = P.net.supports[sp.a], &B = P.net.supports[sp.b];
        const glm::vec3 a = 0.5f * (A.out[0] + A.out[3]), b = 0.5f * (B.in[0] + B.in[3]);
        return power::seg_dist(eye, a, b);
    };
    for (size_t i = 0; i < P.near_spans.size();) {
        if (span_dist(P.net.spans[P.near_spans[i].span]) < kTubeOut) { ++i; continue; }
        P.retired.emplace_back(12, std::move(P.near_spans[i].part));
        P.near_spans.erase(P.near_spans.begin() + ptrdiff_t(i));
        ++hw_gen_;
    }
    P.index.spans_near(eye.x, eye.z, kTubeIn + 30.0f, P.scratch);
    for (uint32_t si : P.scratch) {
        const power::Span& sp = P.net.spans[si];
        if (span_dist(sp) > kTubeIn) continue;
        bool have = false;
        for (const PowerState::Near& n : P.near_spans) have = have || n.span == si;
        if (have) continue;
        const power::Support &A = P.net.supports[sp.a], &B = P.net.supports[sp.b];
        // WHAT CASTS THE WIRES' SHADOWS, NOT WHAT IS SEEN: a 3 cm tube is under a pixel from 14 m in a 720-line
        // picture and crawled as rows of dots under the ribbons (seen in the first pictures along a line). show_m 2 m
        // keeps it out of the camera's passes (part_lod.h part_far_cut) - the ray-traced shadows do not ask that.
        game::LevelMesh lm;
        lm.tex_albedo = lm.tex_normal = -2; lm.tint = lm.fallback = glm::vec3(0.33f, 0.34f, 0.36f); lm.relief = 0.0f; lm.show_m = 2.0f;
        for (int w = 0; w < 7; ++w) {
            const power::Catenary c(A.out[w], B.in[w], w == 6 ? sp.c_earth : sp.c);
            tube(lm, c, w == 6 ? kEarthR : kCondR * 2.0f, glm::vec3(0.0f), std::clamp(int(c.L / 9.0f), 8, 40));
        }
        PowerState::Near nr; nr.span = si;
        nr.part.push_back(make_mesh_part(lm));
        build_mesh_part_blas(nr.part);
        P.near_spans.push_back(std::move(nr));
        ++hw_gen_;
        break;      // (one a frame)
    }
}

void VulkanEngine::power_lines_fx(glm::vec3 eye, float night, float now, float px_ang,
                                  const std::function<void(glm::vec3, float, float, float, glm::vec3)>& glow,
                                  const std::function<void(const std::vector<glm::vec3>&, const std::vector<float>&, const std::vector<float>&, glm::vec3)>& wire) {
    (void)now;
    if (!power_ || !power_->lines_ok) return;
    PowerState& P = *power_;
    const auto t0 = std::chrono::steady_clock::now();
    static const bool no_wires = std::getenv("VIBE_NO_POWER_WIRES") != nullptr;      // VIBE_NO_POWER_WIRES=1: the power lines' wires are not drawn (what they cost: a before / after)
    static const bool thin = std::getenv("VIBE_POWER_WIRES_THIN") != nullptr;        // VIBE_POWER_WIRES_THIN=1: the wires at their true width at every distance, opaque (the crawl the ribbons' rule takes away)
    const FrameView& fv = current_frame_view_;
    static std::vector<glm::vec3> pts; static std::vector<float> ws, as;
    size_t n_wires = 0, n_spans = 0;
    P.index.spans_near(eye.x, eye.z, kWireReach, P.scratch);
    if (no_wires) P.scratch.clear();
    const glm::vec3 tint(0.33f, 0.34f, 0.36f);      // (weathered aluminium is dull grey: a dark line against the sky, hardly seen against the land)
    for (uint32_t si : P.scratch) {
        const power::Span& sp = P.net.spans[si];
        const power::Support &A = P.net.supports[sp.a], &B = P.net.supports[sp.b];
        const glm::vec3 lo = glm::min(glm::min(A.out[0], B.in[0]), glm::min(A.out[3], B.in[3])) - glm::vec3(3.0f, 14.0f, 3.0f), hi = glm::max(A.out[6], B.in[6]) + glm::vec3(12.0f, 1.0f, 12.0f);
        const float db = glm::distance(eye, glm::clamp(eye, lo, hi));
        if (db > kWireReach || !aabb_visible(fv.frustum, glm::min(lo, hi), glm::max(lo, hi))) continue;
        ++n_spans;
        const glm::vec3 d = glm::normalize(glm::vec3(B.foot.x - A.foot.x, 0.0f, B.foot.z - A.foot.z)), side(-d.z, 0.0f, d.x);
        const int n = db < 250.0f ? 22 : db < 800.0f ? 14 : 9;
        for (int w = 0; w < 7; ++w) {
            const power::Catenary c(A.out[w], B.in[w], w == 6 ? sp.c_earth : sp.c);
            // within 140 m the two conductors of a bundle are two wires; beyond it they are one line
            const bool twin = w < 6 && db < 140.0f;
            for (int half = 0; half < (twin ? 2 : 1); ++half) {
                const glm::vec3 off = twin ? side * (half ? kBundle : -kBundle) : glm::vec3(0.0f);
                const float r_true = w == 6 ? kEarthR : twin ? kCondR : kCondR * 2.0f;      // (the bundle as one line: both conductors' width)
                pts.resize(size_t(n) + 1); ws.resize(size_t(n) + 1); as.resize(size_t(n) + 1);
                for (int i = 0; i <= n; ++i) {
                    const glm::vec3 p = c.at(float(i) / float(n)) + off;
                    const float dist = glm::distance(p, eye);
                    const float wmin = thin ? 0.0f : dist * px_ang * kWirePx * 0.5f;
                    const float wd = std::max(r_true, wmin);
                    pts[size_t(i)] = p; ws[size_t(i)] = wd;
                    const float near_k = 1.0f, far_k = 1.0f - glm::smoothstep(kWireKeep, kWireReach, dist);
                    // (by its width alone a 3 cm wire is gone at 200 m in a 720-line picture; the eye sees one against the sky
                    //  five times as far - so the fall is gentler than the width's: kWireSeen)
                    // (... and never under kWireFloor: by the power alone a wire was gone at 600 m. A dark line a few tenths
                    //  opaque is what a conductor is against the sky to a kilometre and a half; then it fades out.)
                    as[size_t(i)] = (thin ? 1.0f : std::max(std::pow(r_true / wd, kWireSeen), w == 6 ? 0.6f * kWireFloor : kWireFloor)) * near_k * far_k;
                }
                wire(pts, ws, as, tint);
                ++n_wires;
            }
            // a bundle's spacers: a short bar between its two conductors every 45 m
            if (twin) {
                const int ns = std::max(1, int(c.L / 45.0f));
                for (int i = 1; i < ns; ++i) {
                    const glm::vec3 p = c.at(float(i) / float(ns));
                    const float wd = std::max(0.025f, glm::distance(p, eye) * px_ang * kWirePx * 0.5f);
                    pts.assign({ p - side * kBundle, p + side * kBundle }); ws.assign(2, wd); as.assign(2, std::pow(0.025f / wd, kWireSeen));
                    wire(pts, ws, as, tint);
                }
            }
        }
    }
    // the tall towers' lights
    const float kb = glm::mix(0.05f, 1.0f, night);
    for (const glm::vec3& p : P.line_beacons) {
        const float d = glm::distance(p, eye);
        if (d < 20.0f || d > 9000.0f) continue;
        glow(p, glm::mix(0.4f, 1.2f, night), 2.2f, 400.0f, glm::vec3(1.0f, 0.06f, 0.03f) * (2.2f * kb));
    }
    P.fx_us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    P.fx_wires += n_wires; P.fx_spans += n_spans;
    if (++P.fx_frames >= 240) {
        if (pl_log()) log::infof("[power] the wires: %.1f spans, %.0f ribbons a frame, %.1f us a frame to make; %zu spans as tubes", double(P.fx_spans) / 240.0, double(P.fx_wires) / 240.0, P.fx_us / 240.0, P.near_spans.size());
        P.fx_us = 0.0; P.fx_frames = 0; P.fx_wires = 0; P.fx_spans = 0;
    }
}

bool VulkanEngine::power_wire_hit(glm::vec3 p, float r) const {
    if (!power_ || !power_->lines_ok) return false;
    static thread_local std::vector<uint32_t> nearby;
    power_->index.spans_near(p.x, p.z, r + 20.0f, nearby);
    for (uint32_t si : nearby) if (power::span_hit(power_->net, power_->net.spans[si], p, r)) return true;
    return false;
}

// (VIBE_DUMP_MAP) The lines on the plan: towers as dots (angle towers bigger), spans as lines, yards as squares.
void VulkanEngine::power_map(std::vector<uint8_t>& img, int W, int H, float x0, float z0, float mpp) const {
    if (!power_) return;
    const PowerState& P = *power_;
    auto px = [&](float x, float z, int r, glm::vec3 c) {
        const int cx = int((x - x0) / mpp), cy = int((z - z0) / mpp);
        for (int j = cy - r; j <= cy + r; ++j) for (int i = cx - r; i <= cx + r; ++i) {
            if (i < 0 || j < 0 || i >= W || j >= H) continue;
            uint8_t* p = &img[(size_t(j) * size_t(W) + size_t(i)) * 3];
            for (int k = 0; k < 3; ++k) p[k] = uint8_t(c[k] * 255.0f);
        }
    };
    for (const power::Span& sp : P.net.spans) {
        const glm::vec3 a = P.net.supports[sp.a].foot, b = P.net.supports[sp.b].foot;
        const int n = std::max(2, int(glm::distance(a, b) / mpp));
        for (int i = 0; i <= n; ++i) { const glm::vec3 p = glm::mix(a, b, float(i) / float(n)); px(p.x, p.z, 0, sp.balls ? glm::vec3(1.0f, 0.4f, 0.1f) : glm::vec3(0.75f, 0.1f, 0.85f)); }
    }
    for (const power::Support& s : P.net.supports) px(s.foot.x, s.foot.z, s.kind == power::TowerKind::Sus ? 1 : 2, s.kind == power::TowerKind::Tall ? glm::vec3(1.0f, 0.2f, 0.2f) : glm::vec3(0.1f, 0.0f, 0.2f));
    for (const PowerState::Sub& s : P.subs) px(s.at.x, s.at.z, std::max(2, int(16.0f / mpp)), glm::vec3(1.0f, 0.9f, 0.1f));
    if (P.col_ok) {
        for (float t = -1.0f; t <= 1.0f; t += 0.01f) {
            px(P.base.x + t * power_station::kHalfX, P.base.z - power_station::kHalfZ, 0, glm::vec3(1.0f, 0.9f, 0.1f)); px(P.base.x + t * power_station::kHalfX, P.base.z + power_station::kHalfZ, 0, glm::vec3(1.0f, 0.9f, 0.1f));
            px(P.base.x - power_station::kHalfX, P.base.z + t * power_station::kHalfZ, 0, glm::vec3(1.0f, 0.9f, 0.1f)); px(P.base.x + power_station::kHalfX, P.base.z + t * power_station::kHalfZ, 0, glm::vec3(1.0f, 0.9f, 0.1f));
        }
        for (const PowerState::Tower& T : P.towers) px(T.foot.x, T.foot.z, std::max(2, int(40.0f / mpp)), glm::vec3(0.9f, 0.9f, 0.9f));
    }
}

}  // namespace vibe
