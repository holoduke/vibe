// THE DOORS OF THE WORLD (2026-12-04; the owner: "all doors in the game should be open or closed. and with
// 'e' we can open doors. not doors without something behind it.")
//
//   THE RULES    npc/door.h: what a door is (Def), how it stands (State), how it moves, who may use it, what
//                stops a walker, what goes over the wire. Unit tests: tests/test_door.cpp.
//   WHO DECIDES  the server module (server::Server::step_doors; server::World::doors): the host's, or a machine
//                alone. A client's press of the key goes to the host as net::Event::Door; every leaf here
//                follows what the host says (server::Cls::Door, views.cpp show).
//   THE MODELS   tools/doors/make_doors.py -> assets/doors/kit.mesh: every design once ("<design>.leaf.<mat>"
//                moves, "<design>.frame.<mat>" stays), and once more for the other hand ("<design>~").
//   WHERE        each building's script writes its doors beside its model (assets/<site>/<x>.doors, the format
//                below); kSites lists the files of buildings that stand once, Shoreside's houses have one file
//                per design, hung on every plot of it.
//   COST         a door is 49 numbers until the eye is within door::seen_from of it (90 m; a hangar's leaf 450 m): then its leaf's parts are drawn
//                (copies of the design's: the mesh and its ray-tracing structure are the design's own), and
//                within kDoorSolid of the walker its boxes stop him.
// A .doors line:
//   door <design> <s swing|l slide|r roll> <flags> <hinge x y z> <yaw deg> <width> <height> <travel> <seconds> <shuts itself after s> <paint> <frame 0|1>
// in the model's own frame (z up; the game's x = X, y = Z, z = -Y). flags: door.h (1 locked, 2 automatic, 4 stands
// open at the start, 8 people of the NPC world open it). travel: degrees (+ = counter-clockwise from above),
// metres, or the share of its height. paint: a name of kPaints or #rrggbb. frame: 1 = the design's frame is drawn
// too (0: the building has its own).
// HOOKS: VIBE_LOG_DOORS=1 lists every door (number, place, design); VIBE_TEST_DOOR=<n>[,<n>...] or `near` (all
// within 30 m of the eye) presses the key at those doors (`look`: the player's own key, at the door he looks at) two seconds after the start (VIBE_TEST_DOOR_AT=<seconds>: then; VIBE_TEST_DOOR_AGAIN=<seconds>: once more then); VIBE_TEST_DOOR_HOLD=1
// no door shuts itself (a picture of a door with a closer, open); VIBE_NO_DOORS=1 none.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/ui/hud_style.h"
#include "engine/vk_engine/server_world.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/door_synth.h"
#include "engine/glass_synth.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/net/net.h"
#include "engine/residential.h"
#include "engine/world_places.h"
#include "engine/place_package.h"
#include "engine/resource.h"
#include "engine/world_sound.h"
#include "game/collision.h"
#include "game/level.h"
#include "npc/door.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace vibe {

namespace {
// (a leaf is drawn and told to a client within door::seen_from of the eye: 90 m, a hangar's leaf 450 m)
constexpr float kDoorSolid = 14.0f;     // m: its boxes stop the walker within this
constexpr float kDoorHear = 45.0f;

struct Look { const char* name; int tex; glm::vec3 tint; };
// (-1 painted, -2 bare steel, -3 glass, -4 chrome, 26 oak: residential.cpp's slots)
const Look kDoorLooks[] = {
    { "paint",  -1, { 0.80f, 0.80f, 0.78f } },      // (each door's own colour replaces this)
    { "trim",   -1, { 0.86f, 0.86f, 0.83f } },
    { "steel",  -2, { 0.62f, 0.63f, 0.65f } },
    { "chrome", -4, { 0.70f, 0.71f, 0.73f } },
    { "black",  -1, { 0.022f, 0.022f, 0.024f } },
    { "glass",  -3, { 0.055f, 0.085f, 0.095f } },
    { "sign_w", -1, { 0.88f, 0.88f, 0.86f } },
    { "sign_b", -1, { 0.05f, 0.16f, 0.45f } },
    { "wood",   26, { 0.62f, 0.46f, 0.30f } },
    { "iron",   -1, { 0.035f, 0.035f, 0.04f } },
    { "rubber", -1, { 0.02f, 0.02f, 0.02f } },
};
// A door's paint by name. Shoreside's follow the plot's colour set (KEEP IN STEP with residential.cpp r_scheme).
glm::vec3 paint_of(const std::string& p, int scheme) {
    static const glm::vec3 door[4]  = { { 0.07f, 0.13f, 0.24f }, { 0.42f, 0.06f, 0.05f }, { 0.08f, 0.22f, 0.13f }, { 0.05f, 0.05f, 0.055f } };
    static const glm::vec3 gdoor[4] = { { 0.86f, 0.86f, 0.83f }, { 0.84f, 0.82f, 0.76f }, { 0.34f, 0.38f, 0.44f }, { 0.72f, 0.64f, 0.52f } };
    if (p.size() == 7 && p[0] == '#') {
        const long v = std::strtol(p.c_str() + 1, nullptr, 16);
        auto lin = [](long c) { return std::pow(float(c) / 255.0f, 2.2f); };
        return glm::vec3(lin((v >> 16) & 255), lin((v >> 8) & 255), lin(v & 255));
    }
    if (p == "door") return door[scheme & 3];
    if (p == "gdoor") return gdoor[scheme & 3];
    if (p == "door_in") return glm::vec3(0.86f, 0.85f, 0.81f);
    if (p == "steel") return glm::vec3(0.36f, 0.39f, 0.42f);
    if (p == "white") return glm::vec3(0.84f, 0.84f, 0.82f);
    if (p == "red") return glm::vec3(0.45f, 0.05f, 0.04f);
    if (p == "green") return glm::vec3(0.06f, 0.20f, 0.12f);
    if (p == "wood") return glm::vec3(0.30f, 0.19f, 0.11f);
    return glm::vec3(0.5f);
}
// The buildings that stand once: their doors' file, their name in assets/world/home.places, where they stand
// if that does not say.
struct Site { const char* file; const char* place; glm::vec3 at; };
const Site kSites[] = {
    { "assets/gasstation/station.doors", "service_station", { 1616.0f, 41.825f, 545.0f } },
    { "assets/office/office.doors",      "office",   { 1500.0f, 36.0f, 744.0f } },
    { "assets/houses/villas.doors",      "houses",   { 1500.0f, 36.0f, 698.0f } },
    { "assets/rocket/house.doors",       "control",  { 0.0f, 0.0f, 0.0f } },
    { "assets/rocket/site.doors",        "pad",      { 0.0f, 0.0f, 0.0f } },       // (the pump house)
    { "assets/church/chapel.doors",      "chapel",   { 0.0f, 0.0f, 0.0f } },
    { "assets/tower/tower.doors",        "tower",    { 1768.0f, 66.0f, 4096.0f } },
    { "assets/hospital/hospital.doors",  "hospital", { 1799.0f, 66.0f, 3960.0f } },
    { "assets/places/airfield/airfield.doors", "airfield", { 1200.0f, 66.0f, -450.0f } },
    { "assets/places/quarry/quarry.doors", "quarry",   { -420.0f, 92.0f, 390.0f } },
    { "assets/places/works_depot/depot.doors", "works_depot", { 1581.0f, 53.0f, 2025.0f } },
    { "assets/doors/castle.doors",      "castle_keep", { 0.0f, 0.0f, 0.0f } },       // (written by hand: the castle is built in code, game/level.cpp)
};
bool doors_off() { static const bool off = std::getenv("VIBE_NO_DOORS") != nullptr; return off; }
}  // namespace

struct VulkanEngine::WorldDoors {
    struct Design { float w = 1.0f, h = 2.0f, t = 0.045f; std::vector<CastleMeshGpu> leaf, frame; std::vector<uint8_t> leaf_paint, frame_paint; };
    std::vector<Design> designs;
    std::map<std::string, int> by_name;
    struct Door {
        door::Def def;
        std::string name;
        int design = -1;
        glm::vec3 tint{0.5f}, mid{0.0f}, scale{1.0f};
        bool frame = false;
        float shown = -1.0f;            // the opening last drawn
        glm::mat4 prev{1.0f};
        uint8_t rattle = 0;
        bool known = false;
    };
    std::vector<Door> doors;
    std::vector<CastleMeshGpu> draw;    // this frame's parts
    std::vector<int> close_by;              // the doors that are drawn
    uint64_t sig = 0;
    bool set_up = false, hung = false, sounds = false, sounds_tried = false, tested = false;
    int look = -1;                      // the door the eye may use now
    int said = 0; double said_t = -100.0;         // 1 locked: the prompt says so for a moment
    int key_k = -1; double key_t = -100.0;        // the door the key was last pressed at (the log)
    double t = 0.0;
    std::vector<std::string> late;      // (packages that arrived while the game runs: their designs' doors are hung at the next tick - wdoor_package_arrived)
};

// Once, at home: the kit and every door.
static void wdoor_dress(game::LevelMesh& m, const std::string& mat) {
    const Look* L = &kDoorLooks[0];
    for (const Look& k : kDoorLooks) if (mat == k.name) L = &k;
    m.tex_albedo = m.tex_normal = L->tex;
    m.tint = L->tint; m.fallback = L->tex >= 0 ? L->tint * 0.5f : L->tint;
    m.relief = 0.0f;
}

void VulkanEngine::wdoor_tick(float dt) {
    if (doors_off() || !globe::current().home) return;
    if (!wdoors_) wdoors_ = new WorldDoors();
    WorldDoors& W = *wdoors_;
    server::World& SW = srv_world();
    if (!W.set_up) {
        W.set_up = true;
        // THE KIT
        if (FILE* f = std::fopen("assets/doors/kit.txt", "r")) {
            char line[256], nm[64]; float w, h, t;
            while (std::fgets(line, sizeof(line), f))
                if (std::sscanf(line, "design %63s %f %f %f", nm, &w, &h, &t) == 4)
                    for (const char* hand : { "", "~" }) {
                        WorldDoors::Design D; D.w = w; D.h = h; D.t = t;
                        W.by_name[std::string(nm) + hand] = int(W.designs.size());
                        W.designs.push_back(std::move(D));
                    }
            std::fclose(f);
        }
        size_t tris = 0;
        for (auto& g : game::load_mesh_groups("assets/doors/kit.mesh")) {
            const size_t a = g.name.find('.'), b = g.name.rfind('.');
            if (a == std::string::npos || b == a) continue;
            const auto it = W.by_name.find(g.name.substr(0, a));
            if (it == W.by_name.end()) continue;
            const std::string part = g.name.substr(a + 1, b - a - 1), mat = g.name.substr(b + 1);
            wdoor_dress(g.mesh, mat);
            tris += g.mesh.idx.size() / 3;
            std::vector<CastleMeshGpu> one{ make_mesh_part(g.mesh) };
            build_mesh_part_blas(one);
            WorldDoors::Design& D = W.designs[size_t(it->second)];
            (part == "leaf" ? D.leaf : D.frame).push_back(one[0]);
            (part == "leaf" ? D.leaf_paint : D.frame_paint).push_back(mat == "paint" ? 1 : 0);
        }
        if (W.designs.empty() || tris == 0) { log::warnf("[doors] assets/doors/kit.mesh missing - no doors (blender -b --python tools/doors/make_doors.py)"); return; }
    }
    // THE DOORS: a file's lines, each carried to the world by `place` (a point of the model's frame -> the world) and `turn`
    auto read = [&](const std::string& file, const std::string& who, int scheme, bool mirror, int turns, const glm::vec3& origin) {
            FILE* f = std::fopen(file.c_str(), "r");
            if (!f) return 0;
            char line[512];
            int n = 0;
            while (std::fgets(line, sizeof(line), f)) {
                char design[64], kind[8], paint[32];
                int flags = 0, frame = 0;
                float x, y, z, yaw, w, h, travel, secs, after;
                if (std::sscanf(line, "door %63s %7s %d %f %f %f %f %f %f %f %f %f %31s %d", design, kind, &flags, &x, &y, &z, &yaw, &w, &h, &travel, &secs, &after, paint, &frame) != 14) continue;
                WorldDoors::Door D;
                D.def.kind = kind[0] == 'l' ? door::Kind::Slide : kind[0] == 'r' ? door::Kind::Roll : door::Kind::Swing;
                D.def.flags = uint8_t(flags);
                glm::vec3 local(x, z, -y);
                float a = glm::radians(yaw);
                if (D.def.kind == door::Kind::Swing) travel = glm::radians(travel);
                if (mirror) { local.x = -local.x; a = kPi - a; if (D.def.kind == door::Kind::Swing) travel = -travel; }
                D.def.hinge = origin + resi::turned(local, turns);
                D.def.yaw = a + 0.5f * kPi * float(turns & 3);
                D.def.width = w; D.def.height = h; D.def.travel = travel; D.def.time = std::max(secs, 0.1f); D.def.close_after = after;
                std::string dn = design;
                // (the other hand: a leaf whose yaw grows as it opens has its knuckles on the other face)
                if (D.def.kind == door::Kind::Swing && travel > 0.0f && W.by_name.count(dn + "~")) dn += "~";
                const auto it = W.by_name.find(dn);
                if (it == W.by_name.end()) { log::warnf("[doors] %s: no design '%s' in the kit", file.c_str(), design); continue; }
                D.design = it->second;
                const WorldDoors::Design& G = W.designs[size_t(D.design)];
                D.def.thick = G.t;
                D.scale = glm::vec3(w / G.w, h / G.h, 1.0f);
                D.tint = paint_of(paint, scheme);
                D.frame = frame != 0;
                D.mid = door::doorway(D.def) + glm::vec3(0.0f, 1.0f, 0.0f);
                D.name = who + " #" + std::to_string(n);
                server::DoorEnt E; E.def = D.def; E.st = door::initial(D.def); E.mid = D.mid;
                SW.doors.push_back(E);
                W.doors.push_back(std::move(D));
                ++n;
            }
            std::fclose(f);
            return n;
    };
    if (!W.hung && !W.designs.empty()) {
        W.hung = true;
        int total = 0;
        for (const Site& s : kSites) {
            glm::vec3 at = places::home().origin(s.place, s.at);
            // (buildings the engine places by a rule of its own)
            if (std::strcmp(s.place, "chapel") == 0) { if (!church_placed_) continue; at = church_pos_; }
            if (std::strcmp(s.place, "control") == 0) { if (!launch_site_placed_) continue; at = launch_house_; }
            if (std::strcmp(s.place, "pad") == 0) { if (!launch_site_placed_) continue; at = launch_pad_; }
            const int n = read(s.file, s.place, 0, false, 0, at);
            if (n) log::infof("[doors] %s: %d doors", s.file, n);
            total += n;
        }
        // DESIGNS ON PLOTS (engine/place_package.h): each plot of a package hangs its design's doors, in its colours
        for (const place_package::Record& rec : place_package::records()) {
            if (!rec.doors) continue;                     // (only a package with designs' doors is opened for them)
            const place_package::Package* pkp = place_package::open(rec.id);
            if (!pkp || pkp->plots.empty()) continue;
            const place_package::Package& pk = *pkp;
            const places::Place* pl = places::home().find(pk.id);
            if (!pl || !pl->has_at) continue;
            int n = 0;
            for (const place_package::Plot& q : pk.plots) {
                const place_package::Design& D = pk.designs[size_t(q.design)];
                if (D.doors.empty()) continue;
                n += read(res::resolve(pk.uri(D.doors)), pk.id + " " + std::to_string(q.number), q.colours, q.mirror, q.turns, pl->at + q.at);
            }
            if (n) log::infof("[doors] %s: %d doors on %zu plots", pk.id.c_str(), n, pk.plots.size());
            total += n;
        }
        {   // (the keys on the wire: by name - server/world.h unique_name_ids)
            std::vector<std::string> names; names.reserve(W.doors.size());
            for (const auto& D : W.doors) names.push_back(D.name);
            const std::vector<uint16_t> keys = server::unique_name_ids(names);
            for (size_t k = 0; k < keys.size() && k < SW.doors.size(); ++k) SW.doors[k].key = keys[k];
        }
        log::infof("[doors] %d doors of %zu designs", total, W.designs.size() / 2);
        if (std::getenv("VIBE_LOG_DOORS"))
            for (size_t k = 0; k < W.doors.size(); ++k) {
                const WorldDoors::Door& D = W.doors[k];
                log::infof("[doors] %zu: %s at (%.1f, %.1f, %.1f) yaw %.0f, %s, %.2f x %.2f m, flags %d", k, D.name.c_str(), double(D.mid.x), double(D.mid.y), double(D.mid.z),
                           double(glm::degrees(D.def.yaw)), D.def.kind == door::Kind::Swing ? "swings" : D.def.kind == door::Kind::Slide ? "slides" : "rolls", double(D.def.width), double(D.def.height), int(D.def.flags));
            }
    }
    // A PACKAGE THAT ARRIVED WHILE THE GAME RUNS (2026-12-10; package_stream.cpp tells when its sidecar is in): the doors
    // of its designs are hung now, on every plot. NOTHING ON THE NETWORK IS RENUMBERED for them: a door's key on the wire
    // is 12 bits of its name with the clashes settled over ALL names in sorted order (server/world.h unique_name_ids) -
    // a name more could move a key that is in use. So a late door has NO key (0xFFFF: not told, not asked for): the host
    // and a machine alone open and shut it; a client sees it shut. What a synchronised late door needs is the network's
    // to give - docs/ARCHITECTURE.md "Late arrival: what the network must provide".
    if (W.hung && !W.late.empty()) {
        for (const std::string& id : W.late) {
            bool have = false;
            for (const auto& D : W.doors) have = have || D.name.rfind(id + " ", 0) == 0;
            const place_package::Package* pkp = have ? nullptr : place_package::open(id);
            const places::Place* pl = pkp ? places::home().find(pkp->id) : nullptr;
            if (!pkp || pkp->plots.empty() || !pl || !pl->has_at) continue;
            int n = 0;
            for (const place_package::Plot& q : pkp->plots) {
                const place_package::Design& D = pkp->designs[size_t(q.design)];
                if (!D.doors.empty()) n += read(res::resolve(pkp->uri(D.doors)), pkp->id + " " + std::to_string(q.number), q.colours, q.mirror, q.turns, pl->at + q.at);
            }
            if (n) log::infof("[doors] %s arrived: %d doors hung on %zu plots - this machine's own (no key on the wire)", pkp->id.c_str(), n, pkp->plots.size());
        }
        W.late.clear();
    }
    if (W.doors.empty()) return;
    W.t += double(dt);
    const bool client = net_ && net_->role() == net::Role::Client;
    const glm::vec3 eye = player_.eye_position();
    const glm::vec3 fwd(std::sin(player_.yaw) * std::cos(player_.pitch), std::sin(player_.pitch), -std::cos(player_.yaw) * std::cos(player_.pitch));
    // (the test hook: the key at the doors named, once)
    static const double test_at = [] { const char* e = std::getenv("VIBE_TEST_DOOR_AT"); return e ? std::atof(e) : 2.0; }();
    // (VIBE_TEST_DOOR_AGAIN=<seconds>: the same key once more then - a door opened and shut again, the light of a room after)
    static double test_again = [] { const char* e = std::getenv("VIBE_TEST_DOOR_AGAIN"); return e ? std::atof(e) : -1.0; }();
    if (W.tested && test_again > test_at && W.t > test_again) { W.tested = false; test_again = -1.0; }
    if (!W.tested && W.t > test_at) {
        W.tested = true;
        if (const char* e = std::getenv("VIBE_TEST_DOOR")) {
            int n = 0;
            if (std::strcmp(e, "look") == 0) { n = wdoor_use() ? 1 : 0; }     // (the key itself, at the door the eye looks at: the player's own path)
            else             if (std::strcmp(e, "near") == 0) { for (size_t k = 0; k < W.doors.size(); ++k) if (glm::distance(W.doors[k].mid, eye) < 30.0f) { srv().use_door(k); W.key_k = int(k); W.key_t = W.t; ++n; } }
            else { std::istringstream ss(e); for (std::string tok; std::getline(ss, tok, ',');) { srv().use_door(size_t(std::atoi(tok.c_str()))); ++n; } }
            log::infof("[doors] VIBE_TEST_DOOR: the key at %d doors", n);
        }
    }
    // (VIBE_TEST_DOOR_HOLD=1: no door shuts itself - a closer's door stays open for a picture)
    { static const bool hold = std::getenv("VIBE_TEST_DOOR_HOLD") != nullptr; if (hold) for (auto& d : SW.doors) { d.st.held = 0.0f; if (d.st.by_npc) d.st.by_npc = 0; } }
    // THE HOST steps them (a client's follow what they are told: server_world.cpp -> views.cpp show)
    if (!client) {
        std::vector<glm::vec3> feet;
        if (!jeep_driving()) feet.push_back(player_.position);
        if (mp_) for (const auto& a : mp_->avatars) if (a.id != 0) feet.push_back(glm::vec3(a.model[3]));
        srv().step_doors(dt, &feet);
    }
    // the leaves near the eye: where they stand now, what they sound like
    if (!W.sounds_tried && audio_) {
        W.sounds_tried = true; W.sounds = true;
        for (int k = 0; k < door_synth::kVariants; ++k) {
            char path[96];
            std::snprintf(path, sizeof(path), "assets/sounds/door_%d.wav", k);
            bool there = false;
            if (FILE* f = std::fopen(path, "rb")) { std::fclose(f); there = true; }
            else there = glass_synth::write_wav(path, door_synth::make(k));
            if (there) audio_->load_clip(ClipID(int(ClipID::Door1) + k), path); else W.sounds = false;
        }
    }
    W.draw.clear(); W.close_by.clear();
    uint64_t sig = 1469598103934665603ull;
    W.look = -1;
    float look_d = 1e9f;
    for (size_t k = 0; k < W.doors.size() && k < SW.doors.size(); ++k) {
        WorldDoors::Door& D = W.doors[k];
        const float dist = glm::distance(D.mid, eye);
        if (dist > door::seen_from(D.def)) { D.known = false; continue; }
        const door::State& st = SW.doors[k].st;
        // (sounds: what changed since it was last drawn)
        if (D.known && dist < kDoorHear) {
            const int base = int(ClipID::Door1);
            const bool swing = D.def.kind == door::Kind::Swing, slide = D.def.kind == door::Kind::Slide;
            int clip = -1; float vol = 0.6f; const char* what = "";
            if (st.rattle != D.rattle) { clip = 2; vol = 0.7f; what = "rattles (locked)"; }
            else if (D.shown <= 0.0f && st.open > 0.0f) { clip = swing ? 0 : slide ? 3 : 4; vol = swing ? 0.5f : 0.6f; what = "opens"; }
            else if (D.shown >= 1.0f && st.open < 1.0f) { if (!swing) clip = slide ? 3 : 4; what = "starts to shut"; }
            else if (D.shown > 0.0f && st.open <= 0.0f) { if (swing) clip = 1; what = "is shut"; }
            if (clip >= 0 && W.sounds && world_sound_) world_sound_->play_at(ClipID(base + clip), D.mid, vol);
            // (VIBE_LOG_DOORS: what every door near the eye does, who moved it, and the sound that starts)
            static const bool say = std::getenv("VIBE_LOG_DOORS") != nullptr;
            if (say && what[0])
                log::infof("[doors] %zu %s %s%s%s", k, D.name.c_str(), what,
                           W.t - W.key_t < 0.3 && W.key_k == int(k) ? " - the key" : SW.doors[k].at_it ? ((D.def.flags & door::kAuto) ? " - automatic, somebody is at it" : " - somebody of the NPC world is at it") : "",
                           clip >= 0 ? (W.sounds && world_sound_ ? "; its sound starts" : "; (no sound: audio off)") : "");
        }
        D.rattle = st.rattle;
        const WorldDoors::Design& G = W.designs[size_t(D.design)];
        const glm::mat4 S = glm::scale(glm::mat4(1.0f), D.scale);
        const glm::mat4 M = door::leaf_matrix(D.def, st.open) * S;
        if (!D.known) D.prev = M;
        const float r = std::max(D.def.width, D.def.height) + 0.6f + (D.def.kind == door::Kind::Slide ? std::abs(D.def.travel) : 0.0f);      // (a sliding leaf's box holds its whole run)
        auto put = [&](const std::vector<CastleMeshGpu>& parts, const std::vector<uint8_t>& painted, const glm::mat4& now, const glm::mat4& was) {
            for (size_t i = 0; i < parts.size(); ++i) {
                CastleMeshGpu g = parts[i];
                g.xf = now; g.xf_prev = was;
                g.bmin = D.mid - glm::vec3(r); g.bmax = D.mid + glm::vec3(r);
                if (painted[i]) { g.tint = D.tint; g.fallback = D.tint; }
                W.draw.push_back(g);
            }
        };
        put(G.leaf, G.leaf_paint, M, D.prev);
        if (D.frame) { const glm::mat4 F = door::leaf_matrix(D.def, 0.0f) * S; put(G.frame, G.frame_paint, F, F); }
        D.prev = M; D.shown = st.open; D.known = true;
        W.close_by.push_back(int(k));
        sig = (sig ^ (uint64_t(k) * 0x9E3779B97F4A7C15ull + uint64_t(door::pack(st)))) * 1099511628211ull;
        if (dist < door::kReach + D.def.width + 1.0f && !jeep_driving()) {
            const float rd = door::reach(D.def, st.open, eye, fwd);
            if (rd >= 0.0f && rd < look_d) { look_d = rd; W.look = int(k); }
        }
    }
    W.sig = sig;
}

void VulkanEngine::wdoor_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!wdoors_) return;
    for (const CastleMeshGpu& g : wdoors_->draw) out.push_back(&g);
}

uint64_t VulkanEngine::wdoor_signature() const { return wdoors_ ? wdoors_->sig : 0; }

// What stops the walker: the leaves near him, as they stand now.
void VulkanEngine::wdoor_player_colliders(std::vector<collision::AABB>& out) const {
    if (!wdoors_) return;
    const server::World& SW = srv_world();
    for (int k : wdoors_->close_by) {
        const WorldDoors::Door& D = wdoors_->doors[size_t(k)];
        if (size_t(k) >= SW.doors.size() || glm::distance(D.mid, player_.position) > kDoorSolid) continue;
        door::Box b[door::kMaxBoxes];
        const int n = door::boxes(D.def, SW.doors[size_t(k)].st.open, b, door::kMaxBoxes);
        for (int i = 0; i < n; ++i) out.push_back({ b[i].lo, b[i].hi });
    }
}

// A package that arrived while the game runs has its sidecar in (package_stream.cpp): its doors are hung at the next tick.
void VulkanEngine::wdoor_package_arrived(const std::string& id) {
    if (doors_off()) return;
    if (!wdoors_) wdoors_ = new WorldDoors();
    wdoors_->late.push_back(id);
}

// The key at the door the eye looks at.
bool VulkanEngine::wdoor_use() {
    if (!wdoors_ || wdoors_->look < 0) return false;
    WorldDoors& W = *wdoors_;
    const size_t k = size_t(W.look);
    const bool locked = (W.doors[k].def.flags & door::kLocked) != 0;
    if (net_ && net_->role() == net::Role::Client) {
        net::Event e{}; e.kind = net::Event::Door; e.from = net_->id(); e.to = k < srv_world().doors.size() ? srv_world().doors[k].key : 0xFFFFu;      // (by its key: world.h)
        if (e.to != 0xFFFFu) net_->send_event(e);      // (a door hung late has no key on the wire: the host is not asked - wdoor_tick)
    } else srv().use_door(k);
    if (locked) { W.said = 1; W.said_t = W.t; }
    W.key_k = int(k); W.key_t = W.t;
    log::infof("[doors] %s: %s", W.doors[k].name.c_str(), locked ? "locked" : "the key");
    return true;
}

// The prompt, as the jukebox's: the key and what it does.
void VulkanEngine::wdoor_hud() {
    if (!wdoors_ || state_ != State::Playing || wdoors_->look < 0) return;
    const WorldDoors& W = *wdoors_;
    const size_t k = size_t(W.look);
    const server::World& SW = srv_world();
    if (k >= SW.doors.size()) return;
    const bool locked = (W.doors[k].def.flags & door::kLocked) != 0;
    const char* t = locked ? (W.t - W.said_t < 1.5 ? "LOCKED" : "TRY THE DOOR") : SW.doors[k].st.want ? "CLOSE" : "OPEN";
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float Wd = io.DisplaySize.x, H = io.DisplaySize.y;
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    hud::key_prompt(dl, fs, hud::scale(H), Wd * 0.5f, H * 0.62f, bind_label(Action::Use).c_str(), t);      // (the look: ui/hud_style.h)
}

}  // namespace vibe
