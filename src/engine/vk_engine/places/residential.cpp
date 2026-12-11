// SHORESIDE'S BEHAVIOUR, and the game's car models as parked cars (2026-12-09).
//
// The residential quarter itself is DATA now: the place package assets/places/shoreside (made by
// tools/residential/make_shoreside.py), read by the one loader of all packages (places/package_stream.cpp) - its
// houses are the format's "designs on plots" (engine/place_plots.h). What is left here is what a manifest cannot say:
//   place_bay_reserved   the car park's bays the beach's guests drive into stay free of the quarter's own parked cars
//                        (npc/beach_cars.h; hooked by the place's id)
//   resi_test_walk       VIBE_TEST_RESI_WALK=<designs>: the player walks a design's tour (the design sidecars' `walk` lines)
//   resi_read_car_parts  a car kind whole in its own frame, for every package's parked cars
// Its road down from the south highway: engine/highway.cpp; its residents: npc_world.cpp (shoreside.nav); the rules
// of its layout and where it stands: engine/residential.h.
#include "engine/vk_engine/internal.h"
#include "engine/resource.h"
#include "engine/mall_park.h"
#include "engine/place_package.h"
#include "engine/place_plots.h"
#include "engine/world_places.h"
#include "engine/residential.h"
#include "npc/beach_cars.h"
#include "engine/log.h"
#include "game/level.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vibe {

namespace {
const char* const kCarDirs[] = { "saloon", "hatchback", "estate", "suv", "pickup", "muscle" };      // (2026-12-03: the muscle car, one bay in eight)
constexpr float kCarHalfL[] = { 2.40f, 2.10f, 2.40f, 2.35f, 2.65f, 2.50f };
struct Item { game::LevelMesh mesh; std::string mat; };

struct RMat { const char* name; int tex; glm::vec3 tint; float tile; glm::vec3 emissive; bool full_emissive, by_day; };
// The parked cars' materials (the game's car models, as jeep.cpp dresses them; their lamps are off).
const RMat kRMats[] = {
    { "s_paint",    -6, { 0.30f, 0.32f, 0.34f }, 1.0f, {}, false, false },     // (-6: the cars' paint; each car's own colour - ResiCar::paint)
    { "s_paint_dark", -1, { 0.020f, 0.020f, 0.022f }, 1.0f, {}, false, false },
    { "s_carbon",   -1, { 0.030f, 0.031f, 0.034f }, 1.0f, {}, false, false },
    { "s_glass",    -3, { 0.045f, 0.075f, 0.080f }, 1.0f, {}, false, false },
    { "s_rim",      -2, { 0.60f, 0.61f, 0.63f }, 1.0f, {}, false, false },
    { "s_tyre",     -1, { 0.016f, 0.016f, 0.017f }, 1.0f, {}, false, false },
    { "s_brake",    -2, { 0.42f, 0.42f, 0.44f }, 1.0f, {}, false, false },
    { "s_caliper",  -1, { 0.20f, 0.20f, 0.21f }, 1.0f, {}, false, false },
    { "s_seat",     35, { 0.40f, 0.38f, 0.34f }, 0.5f, {}, false, false },
    { "s_dash",     -1, { 0.022f, 0.022f, 0.024f }, 1.0f, {}, false, false },
    { "s_metal",    -4, { 0.70f, 0.71f, 0.73f }, 1.0f, {}, false, false },
    { "s_rubber",   -1, { 0.014f, 0.014f, 0.015f }, 1.0f, {}, false, false },
    { "s_light",    -1, { 0.80f, 0.80f, 0.77f }, 1.0f, {}, false, false },
    { "s_light_red", -1, { 0.42f, 0.02f, 0.02f }, 1.0f, {}, false, false },
    { "s_light_amber", -1, { 0.70f, 0.34f, 0.03f }, 1.0f, {}, false, false },
    { "s_gauge",    -1, { 0.60f, 0.59f, 0.55f }, 1.0f, {}, false, false },
};
const RMat& r_mat(const std::string& name) {
    static const RMat kDefault{ "", -1, { 0.5f, 0.5f, 0.5f }, 1.0f, {}, false, false };
    for (const RMat& k : kRMats) if (name == k.name) return k;
    return kDefault;
}
void r_bounds(game::LevelMesh& m) {
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
}
void r_dress(game::LevelMesh& m, const std::string& mat, glm::vec3 base) {
    const RMat& mt = r_mat(mat);
    m.tex_albedo = m.tex_normal = mt.tex;
    m.tint = mt.tint; m.fallback = mt.tex >= 0 ? mt.tint * 0.5f : mt.tint;
    m.emissive = mt.emissive; m.full_emissive = mt.full_emissive; m.lit_by_day = mt.by_day;
    m.relief = 0.0f;
    for (auto& v : m.verts) { v.p += base; v.u /= mt.tile; v.v /= mt.tile; }
    r_bounds(m);
}
void r_append(game::LevelMesh& dst, const game::LevelMesh& src) {
    const uint32_t i0 = uint32_t(dst.verts.size());
    dst.verts.insert(dst.verts.end(), src.verts.begin(), src.verts.end());
    for (uint32_t ix : src.idx) dst.idx.push_back(i0 + ix);
}
// A wheel's place in car.json: "<name>": [ x, y, z ].
bool r_wheel(const std::string& json, const char* name, glm::vec3& p) {
    const size_t k = json.find(std::string(1, char(34)) + name + char(34));
    if (k == std::string::npos) return false;
    const size_t b = json.find('[', k);
    return b != std::string::npos && std::sscanf(json.c_str() + b, "[ %f , %f , %f", &p.x, &p.y, &p.z) == 3;
}
// A car kind whole in its own frame (front -z, origin on the ground under the middle of the wheelbase): the
// body and its four wheels, one mesh a material.
void r_read_car(int kind, std::vector<Item>& out) {
    const std::string dir = std::string("assets/") + kCarDirs[kind];
    const std::vector<game::MeshGroup> body = game::load_mesh_groups((dir + "/body.mesh").c_str()), whl = game::load_mesh_groups((dir + "/wheel.mesh").c_str());
    if (body.empty()) return;
    const std::vector<game::MeshGroup> whl_rear = game::load_mesh_groups((dir + "/wheel_rear.mesh").c_str());      // (a kind with larger rear wheels: the muscle car)
    std::string json;
    if (FILE* jf = std::fopen((dir + "/car.json").c_str(), "rb")) { char buf[4096]; size_t n; while ((n = std::fread(buf, 1, sizeof(buf), jf)) > 0) json.append(buf, n); std::fclose(jf); }
    std::map<std::string, game::LevelMesh> by;
    for (const auto& g : body) r_append(by[g.name], g.mesh);
    for (const char* w : { "front_left", "front_right", "rear_left", "rear_right" }) {
        glm::vec3 at;
        if (!r_wheel(json, w, at)) continue;
        for (const auto& g : (at.z > 0.0f && !whl_rear.empty() ? whl_rear : whl)) {
            game::LevelMesh m = g.mesh;          // (the wheel's outer side is +x: as it is on the right, turned half round on the left)
            for (auto& v : m.verts) { if (at.x < 0.0f) { v.p.x = -v.p.x; v.p.z = -v.p.z; v.n.x = -v.n.x; v.n.z = -v.n.z; } v.p += at; }
            r_append(by[g.name], m);
        }
    }
    for (auto& kv : by) {
        if (kv.second.idx.empty()) continue;
        Item it; it.mat = kv.first;
        it.mesh = std::move(kv.second);
        r_dress(it.mesh, it.mat, glm::vec3(0.0f));
        out.push_back(std::move(it));
    }
}
}  // namespace

// (package_stream.cpp: every package's parked cars) A car kind whole in its own frame, one dressed mesh a material;
// how many kinds there are; a kind's half length.
int   resi_car_kinds() { return int(std::size(kCarDirs)); }
float resi_car_half_length(int kind) { return kCarHalfL[std::clamp(kind, 0, int(std::size(kCarHalfL)) - 1)]; }
void  resi_read_car_parts(int kind, std::vector<std::pair<std::string, game::LevelMesh>>& out) {
    std::vector<Item> v;
    r_read_car(std::clamp(kind, 0, int(std::size(kCarDirs)) - 1), v);
    for (Item& it : v) out.emplace_back(it.mat, std::move(it.mesh));
}

// BEHAVIOUR BY A PLACE'S ID: a bay of a package that is kept free of its own parked cars (package_stream.cpp asks for
// every bay that would get one). Shoreside's car park: the bays a guest of the beach can turn into and back out of,
// and the bays next to them on either side - a car turning into its bay or backing out of it swings its nose over
// them (npc/beach_cars.h, residential.h THE CAR PARK). `base`: the package's origin; `bay`: in the world.
bool place_bay_reserved(const std::string& id, glm::vec3 base, glm::vec3 bay) {
    // (the shopping centre: of every five bays three are the visitors' who drive there - engine/mall_park.h, npc_world.cpp commute_setup)
    if (id == "mall") { static const bool off = std::getenv("VIBE_NO_MALL_TRAFFIC") != nullptr; return !off && mall_park::bay_reserved(mall_park::from_plot(bay.x - base.x), mall_park::from_plot(bay.z - base.z)); }
    if (id != "shoreside") return false;
    const npc::beachcars::Park park{ base + glm::vec3(resi::kParkMouthX, resi::kStreetTop, resi::kParkMouthZ), glm::vec2(0.0f, -1.0f), resi::kParkLength };
    if (bay.z > park.mouth.z + 0.5f) return false;      // (a drive, not the car park)
    return npc::beachcars::usable(park, bay) || npc::beachcars::usable(park, bay + glm::vec3(0.0f, 0.0f, resi::kBayPitch)) || npc::beachcars::usable(park, bay - glm::vec3(0.0f, 0.0f, resi::kBayPitch));
}

namespace {
// The walks of Shoreside's houses: per plot its design's `walk` lines carried to the world (w 1 = the feet's height is checked).
struct ResiWalks {
    glm::vec3 base{0.0f};
    std::vector<place_package::Plot> plots;
    std::vector<std::string> design;
    std::vector<std::vector<glm::vec4>> tours;
};
ResiWalks r_walks() {
    ResiWalks W;
    for (const place_package::Package* pkp = place_package::open("shoreside"); pkp; pkp = nullptr) {
        const place_package::Package& pk = *pkp;
        W.base = places::home().origin("shoreside", glm::vec3(resi::kOriginX, resi::kOriginY, resi::kOriginZ));
        for (const place_package::Plot& q : pk.plots) {
            const place_package::Design& D = pk.designs[size_t(q.design)];
            const plots::Placement L{ q.at, q.turns, q.mirror };
            std::vector<glm::vec4> tour;
            const res::Blob blob = res::read(pk.uri(D.col));
            const std::string_view t = blob.ok ? blob.text() : std::string_view();
            size_t a = 0;
            while (a < t.size()) {
                size_t e = t.find('\n', a);
                if (e == std::string_view::npos) e = t.size();
                const std::string ln(t.substr(a, e - a));
                a = e + 1;
                glm::vec3 p;
                if (std::sscanf(ln.c_str(), "walk %f %f %f", &p.x, &p.y, &p.z) == 3)
                    tour.push_back(glm::vec4(W.base + plots::to_site(L, glm::vec3(p.x, std::max(p.y, 0.0f), p.z)), p.y > -0.5f ? 1.0f : 0.0f));
            }
            W.plots.push_back(q); W.design.push_back(D.name); W.tours.push_back(std::move(tour));
        }
    }
    return W;
}
}  // namespace

// VIBE_TEST_RESI_WALK=<designs>: THE PLAYER WALKS THE HOUSES (2026-12-03, round 2). Each design's .col file has a tour
// (`walk x y z`, written by make_shoreside.py beside the walls it passes): from the pavement in at the front door,
// through every room, up the stairs, the rooms upstairs, down again and out. A letter of <designs> is the first plot
// of that design (a capital: the first MIRRORED one), e.g. `abcde` or `aAbBcCdDeE`. The player is set down at the
// tour's first point and then walks it with his own movement and collision - the hook only turns him toward the next
// point and pushes the stick. A point is reached within 0.25 m (and, indoors, with his feet at its floor's height:
// that is what catches a fall through a floor or stairs that do not carry). No progress for five seconds = BLOCKED:
// the log says where, he is put on that point, and the walk goes on, so that one run lists every blocker.
// Called from loop_test_input (game_loop_test.cpp). Log lines: `[resiwalk]`.
void VulkanEngine::resi_test_walk(InputFrame& in) {
    static const char* spec = std::getenv("VIBE_TEST_RESI_WALK");
    if (!spec || frame_number_ < 300) return;
    static const ResiWalks R = r_walks();      // (the colliders are the level's from start-up: the walk does not wait for the picture)
    struct Walk { std::vector<int> plots; size_t at = 0, k = 0; bool begun = false, placed = false, done = false; float best = 1e9f; int since = 0, ok = 0, bad = 0, settle = 0; };
    static Walk W;
    if (W.done) return;
    if (!W.begun) {
        W.begun = true;
        for (const char* c = spec; *c; ++c) {
            const char d = char(*c | 0x20); const bool mir = *c >= 'A' && *c <= 'Z';
            for (size_t pi = 0; pi < R.plots.size(); ++pi)
                if (R.design[pi] == std::string(1, d) && R.plots[pi].mirror == mir && pi < R.tours.size() && !R.tours[pi].empty()) { W.plots.push_back(int(pi)); break; }
        }
        log::infof("[resiwalk] %zu houses to walk (%s)", W.plots.size(), spec);
    }
    if (W.at >= W.plots.size()) { W.done = true; log::infof("[resiwalk] ALL DONE"); return; }
    const size_t pi = size_t(W.plots[W.at]);
    const std::vector<glm::vec4>& T = R.tours[pi];
    const float half = game::Player::kHalfExtents.y;
    if (!W.placed) {
        player_.position = glm::vec3(T[0]) + glm::vec3(0.0f, half + 0.35f, 0.0f); player_.velocity = glm::vec3(0.0f);
        W.placed = true; W.k = 0; W.best = 1e9f; W.since = 0; W.ok = W.bad = 0; W.settle = 90;
        log::infof("[resiwalk] plot %zu (no. %d), design %s%s: %zu points", pi, R.plots[pi].number, R.design[pi].c_str(), R.plots[pi].mirror ? " mirrored" : "", T.size());
        return;
    }
    if (W.settle > 0) { --W.settle; return; }           // (the colliders near him are gathered again; he lands)
    if (W.k >= T.size()) {
        log::infof("[resiwalk] plot %zu design %s%s: %d of %zu points reached, %d BLOCKED", pi, R.design[pi].c_str(), R.plots[pi].mirror ? " mirrored" : "", W.ok, T.size(), W.bad);
        ++W.at; W.placed = false;
        return;
    }
    const glm::vec4 tg = T[W.k];
    const glm::vec3 pos = player_.position;
    const float dx = tg.x - pos.x, dz = tg.z - pos.z, d = std::sqrt(dx * dx + dz * dz), feet = pos.y - half;
    auto next = [&]() { ++W.k; W.best = 1e9f; W.since = 0; };
    if (d < 0.25f) {
        const bool level = tg.w < 0.5f || std::abs(feet - tg.y) < 0.30f;
        if (level) { ++W.ok; if (std::getenv("VIBE_LOG_PLACE")) log::infof("[resiwalk]   point %zu reached (feet %.2f)", W.k, double(feet - R.base.y)); }
        else { ++W.bad; log::warnf("[resiwalk]   point %zu reached but his feet are at %.2f, the floor there at %.2f - BLOCKED (fell through, or did not get up)", W.k, double(feet - R.base.y), double(tg.y - R.base.y)); }
        next();
        return;
    }
    player_.yaw = std::atan2(dx, -dz); player_.pitch = -0.15f;
    in.fwd = in.back = in.left = in.right = false;
    in.move_x = 0.0f; in.move_y = glm::clamp(d * 1.6f, 0.35f, 1.0f);
    if (d < W.best - 0.04f) { W.best = d; W.since = 0; }
    else if (++W.since > 300) {
        const place_package::Plot& P = R.plots[pi];
        const glm::vec3 rel = pos - R.base - P.at;
        const glm::vec3 loc = plots::turned(rel, 4 - P.turns);
        ++W.bad;
        log::warnf("[resiwalk]   BLOCKED on the way to point %zu: stands %.2f m from it at (%.2f, %.2f, %.2f), in the plot's frame x %.2f y %.2f feet %.2f", W.k, double(d),
                   double(pos.x), double(pos.y), double(pos.z), double(P.mirror ? -loc.x : loc.x), double(-loc.z), double(feet - R.base.y));
        player_.position = glm::vec3(tg) + glm::vec3(0.0f, half + 0.3f, 0.0f); player_.velocity = glm::vec3(0.0f);
        W.settle = 30;
        next();
    }
}

}  // namespace vibe
