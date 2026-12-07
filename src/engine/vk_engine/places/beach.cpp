// SHORESIDE'S BEACH in the game (2026-12-06; the owner: "a nice beach near the sea near the residential town.
// Also with a cocktail bar. People on the beach (during the day; they leave in the evening)").
// Where it lies and its numbers: engine/beach.h and the place `beach` of assets/world/home.places (its sand is a
// `ground slope`; shaders/beach_place.glsl paints it). The model: tools/beach/make_beach.py -> assets/beach/
// beach.mesh, .col, .nav. Its people are the NPC world's: beach.nav is an added site (npc_world.cpp; the day's
// rule: beach.h `present`, npc/npc_people.cpp "THE BEACH").
//
//   place_beach        at start-up (rocket.cpp place_launch_site, after the station): the model's groups into the
//                      level's meshes - A REGISTERED PLACE'S PARTS STREAM (state/place_stream.h: read on a worker
//                      within 420 m, given back beyond 560 m; mesh_lod.h makes their levels) - and beach.col: the
//                      colliders, the lamps (lit from dusk: the light list), the bar's roof (rain stays out), the
//                      palms in the deck's tubs and the marram grass on the dunes (garden_world.cpp)
//
// A group of the model is `<zone>.<material>`: the zone only cuts the model into parts of a few metres to some
// tens of metres (each part is culled and given its level of detail by itself); a zone `d<metres>_<name>` is fine
// detail, drawn within that distance. A material `sway_<material>` is cloth that moves in the wind (the parasols'
// hanging edges, the lifeguard's flag): cube.vert sways it by the weight in its uv, so it is plain coloured.
//
// Hooks: VIBE_NO_BEACH=1 (no model, no people; the sand stays), VIBE_LOG_BEACH=1 (what was placed; the people's
// census: npc_world.cpp).
#include "engine/vk_engine/internal.h"
#include "engine/resource.h"
#include "engine/beach.h"
#include "engine/ground_cover.h"
#include "engine/world_places.h"
#include "engine/log.h"
#include "engine/vk_engine/state/lights.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/beach_party.h"
#include "engine/gpu_particles.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace vibe {
namespace {

constexpr int kLabelTex = 47;      // = VulkanEngine::kTexGoods, the goods atlas (private there: place_beach checks the two agree)
struct BMat {
    const char* name;
    int tex;                 // albedo / normal slot; negative: a finish of cube_surface_helpers.glsl (-1 painted, -2 steel, -3 glass, -4 chrome)
    glm::vec3 tint;
    float tile;              // metres per texture repeat
    glm::vec3 emissive;
    bool full_emissive;      // a lamp's own light: dimmed by day (castle_mesh.cpp), full from dusk
};
// Slots (no new ones: all 53 are taken): 7 rock, 10 sand, 17 weathered timber, 26 oak boards, 29 woven fabric.
const BMat kBMats[] = {
    { "wood_w",   17, { 1.90f, 1.78f, 1.60f }, 1.3f, {}, false },      // sun-bleached boards: walks, deck, sunbeds
    { "wood_d",   17, { 1.00f, 0.84f, 0.66f }, 1.3f, {}, false },      // posts, bearers, the bar's frame
    { "wood_o",   26, { 1.25f, 1.05f, 0.80f }, 1.4f, {}, false },      // oiled: the counter, the furniture
    { "drift",    17, { 1.25f, 1.22f, 1.15f }, 0.6f, {}, false },
    { "thatch",   29, { 0.62f, 0.50f, 0.27f }, 0.35f, {}, false },
    { "thatch_d", 29, { 0.47f, 0.37f, 0.20f }, 0.35f, {}, false },
    { "reed",     29, { 1.00f, 0.84f, 0.54f }, 0.25f, {}, false },
    // the bar's roof (tools/beach/bar_roof.py -> bar_roof.mesh): straw worked out in the shader, no texture
    // (shaders/thatch_finish.glsl: -30 stalks from the uv in metres, -33 the same on a course, -31 their cut ends; `sway_straw` becomes -32)
    { "straw",    -33, { 0.60f, 0.44f, 0.20f }, 1.0f, {}, false },     // a course's bundles (each bundle's own tone is the shader's)
    { "straw_s",  -32, { 0.62f, 0.48f, 0.24f }, 1.0f, {}, false },     // loose stalks lying on the roof (each its own tone, as the fringe)
    { "straw_u",  -30, { 0.42f, 0.32f, 0.16f }, 1.0f, {}, false },     // the underside, out of the sun
    { "straw_end", -31, { 0.60f, 0.49f, 0.28f }, 1.0f, {}, false },
    { "bamboo",   17, { 1.75f, 1.45f, 0.80f }, 0.5f, {}, false },
    { "sand",     -1, { 0.58f, 0.52f, 0.40f }, 1.0f, {}, false },      // the dunes: the colour the ground's own dry sand has at their foot (2026-12-07: 0.36, 0.305, 0.215 drew them as a brown bank against it)
    { "sand_w",   10, { 0.72f, 0.69f, 0.64f }, 0.8f, {}, false },      // damp: sandcastles
    { "rock",      7, { 0.78f, 0.76f, 0.72f }, 2.4f, {}, false },
    { "rope",     29, { 0.70f, 0.58f, 0.38f }, 0.06f, {}, false },
    { "cork",     -1, { 0.52f, 0.36f, 0.20f }, 1.0f, {}, false },
    { "soil",     -1, { 0.10f, 0.075f, 0.05f }, 1.0f, {}, false },
    { "weed",     -1, { 0.035f, 0.055f, 0.022f }, 1.0f, {}, false },
    { "peb_a",    -1, { 0.36f, 0.35f, 0.33f }, 1.0f, {}, false },
    { "peb_b",    -1, { 0.55f, 0.50f, 0.42f }, 1.0f, {}, false },
    { "peb_c",    -1, { 0.20f, 0.19f, 0.19f }, 1.0f, {}, false },
    { "shell",    -1, { 0.80f, 0.74f, 0.66f }, 1.0f, {}, false },
    { "shell_p",  -1, { 0.78f, 0.56f, 0.50f }, 1.0f, {}, false },
    { "net",      -1, { 0.05f, 0.05f, 0.055f }, 1.0f, {}, false },
    { "net_g",    -1, { 0.10f, 0.22f, 0.13f }, 1.0f, {}, false },      // (2026-12-07: a fisherman's green nylon net - its cords)
    { "steel",    -2, { 0.62f, 0.63f, 0.65f }, 1.0f, {}, false },
    { "steel_d",  -1, { 0.050f, 0.052f, 0.058f }, 1.0f, {}, false },
    { "chrome",   -4, { 0.80f, 0.81f, 0.83f }, 1.0f, {}, false },
    { "brass",    -4, { 0.78f, 0.57f, 0.22f }, 1.0f, {}, false },
    { "mirror",   -4, { 0.70f, 0.72f, 0.74f }, 1.0f, {}, false },
    { "glass_c",  -3, { 0.055f, 0.085f, 0.095f }, 1.0f, {}, false },
    { "glass_g",  -3, { 0.020f, 0.085f, 0.030f }, 1.0f, {}, false },
    { "glass_a",  -3, { 0.130f, 0.060f, 0.012f }, 1.0f, {}, false },
    { "glass_b",  -3, { 0.015f, 0.040f, 0.130f }, 1.0f, {}, false },
    { "glass_r",  -3, { 0.130f, 0.018f, 0.022f }, 1.0f, {}, false },
    { "glass_k",  -3, { 0.022f, 0.014f, 0.008f }, 1.0f, {}, false },      // (dark: coffee liqueur, black rum, red wine)
    { "glass_o",  -3, { 0.150f, 0.045f, 0.006f }, 1.0f, {}, false },      // (orange liqueur)
    // the bottles' labels (tools/beach/labels.py): their prints are cells of the goods atlas, read by the label's own uv
    { "label",    kLabelTex, { 1.0f, 1.0f, 1.0f }, 1.0f, {}, false },
    { "chalk",    -1, { 0.022f, 0.026f, 0.024f }, 1.0f, {}, false },
    { "ink_w",    -1, { 0.86f, 0.85f, 0.80f }, 1.0f, { 0.05f, 0.05f, 0.045f }, false },
    { "ink_y",    -1, { 0.90f, 0.66f, 0.16f }, 1.0f, { 0.05f, 0.035f, 0.01f }, false },
    // the evening's kit (make_party.py): the truss, bamboo torches, charred logs; `glow` is lit from code (THE EVENING, below)
    { "truss",   -2, { 0.62f, 0.63f, 0.65f }, 1.0f, {}, false },
    { "bamboo",  -1, { 0.55f, 0.42f, 0.18f }, 1.0f, {}, false },
    { "ember",   -1, { 0.03f, 0.025f, 0.02f }, 1.0f, {}, false },
    { "glow",    -1, { 0.05f, 0.05f, 0.05f }, 1.0f, {}, false },
    { "mirror",  -2, { 0.80f, 0.82f, 0.86f }, 1.0f, {}, false },       // (the mirror ball's facets)
    // what glows from dusk: the string lights' bulbs, the lanterns' flames, the fridges, the till
    // (pass 2: the bulbs are 4 cm and glow a warm 2.2 - at 4.0 on 6.4 cm they burnt out to white blobs with a wide bloom)
    { "bulb",     -1, { 1.00f, 0.74f, 0.40f }, 1.0f, { 2.2f, 1.25f, 0.42f }, true },
    { "fairy",    -1, { 1.00f, 0.70f, 0.34f }, 1.0f, { 1.5f, 0.8f, 0.24f }, true },
    { "lantern",  -1, { 1.00f, 0.72f, 0.36f }, 1.0f, { 4.2f, 2.3f, 0.8f }, true },
    { "paper",    -1, { 0.92f, 0.80f, 0.60f }, 1.0f, { 1.55f, 0.95f, 0.42f }, true },      // (2026-12-07: the way-down lanterns' paper shades - a glow, not a flame)
    { "fridge_in", -1, { 0.80f, 0.90f, 1.00f }, 1.0f, { 0.55f, 0.68f, 0.8f }, true },
    { "screen",   -1, { 0.20f, 0.60f, 0.70f }, 1.0f, { 0.5f, 1.6f, 1.9f }, true },
    // the neon signs (2026-12-07, dressing.py): glass tubes - pink, cyan, amber - and the glow each paints on its board
    // (`_h1` a 5 cm band, `_h2` a 13 cm one: the letters read from afar by these, a tube is under a pixel from 20 m).
    // How bright: beach_bar_lamps by the sign's box (they strike at dusk). The cores stay under ~1.7: brighter, the
    // tone mapping took them to white.
    { "neon_p",    -1, { 1.00f, 0.42f, 0.66f }, 1.0f, { 1.70f, 0.30f, 0.80f }, true },
    { "neon_c",    -1, { 0.50f, 0.92f, 1.00f }, 1.0f, { 0.18f, 1.05f, 1.40f }, true },
    { "neon_a",    -1, { 1.00f, 0.78f, 0.40f }, 1.0f, { 1.50f, 0.78f, 0.18f }, true },
    { "neon_p_h1", -1, { 0.03f, 0.05f, 0.14f }, 1.0f, { 0.50f, 0.07f, 0.24f }, true },
    { "neon_p_h2", -1, { 0.03f, 0.05f, 0.14f }, 1.0f, { 0.17f, 0.025f, 0.085f }, true },
    { "neon_c_h1", -1, { 0.03f, 0.05f, 0.14f }, 1.0f, { 0.04f, 0.30f, 0.42f }, true },
    { "neon_c_h2", -1, { 0.03f, 0.05f, 0.14f }, 1.0f, { 0.015f, 0.10f, 0.14f }, true },
    { "neon_a_h1", -1, { 0.03f, 0.05f, 0.14f }, 1.0f, { 0.45f, 0.22f, 0.05f }, true },
    { "neon_a_h2", -1, { 0.03f, 0.05f, 0.14f }, 1.0f, { 0.15f, 0.075f, 0.017f }, true },
    // cloth (the woven fabric's scan, tinted)
    { "f_white",  29, { 1.55f, 1.50f, 1.40f }, 0.5f, {}, false },
    { "f_sand",   29, { 1.15f, 0.98f, 0.72f }, 0.5f, {}, false },
    { "f_red",    29, { 1.30f, 0.16f, 0.12f }, 0.5f, {}, false },
    { "f_blue",   29, { 0.14f, 0.42f, 1.15f }, 0.5f, {}, false },
    { "f_navy",   29, { 0.07f, 0.13f, 0.34f }, 0.5f, {}, false },
    { "f_teal",   29, { 0.10f, 0.78f, 0.74f }, 0.5f, {}, false },
    { "f_yellow", 29, { 1.50f, 1.05f, 0.14f }, 0.5f, {}, false },
    { "f_orange", 29, { 1.50f, 0.52f, 0.10f }, 0.5f, {}, false },
    { "f_pink",   29, { 1.40f, 0.38f, 0.55f }, 0.5f, {}, false },
    { "f_green",  29, { 0.22f, 0.80f, 0.26f }, 0.5f, {}, false },
    { "f_seam",   -1, { 0.30f, 0.29f, 0.27f }, 1.0f, {}, false },
    // paint and plastic
    { "p_white",  -1, { 0.84f, 0.84f, 0.82f }, 1.0f, {}, false },
    { "p_cream",  -1, { 0.80f, 0.72f, 0.56f }, 1.0f, {}, false },
    { "p_red",    -1, { 0.66f, 0.05f, 0.04f }, 1.0f, {}, false },
    { "p_coral",  -1, { 0.80f, 0.27f, 0.20f }, 1.0f, {}, false },
    { "p_orange", -1, { 0.85f, 0.30f, 0.03f }, 1.0f, {}, false },
    { "p_yellow", -1, { 0.86f, 0.62f, 0.05f }, 1.0f, {}, false },
    { "p_lime",   -1, { 0.36f, 0.62f, 0.06f }, 1.0f, {}, false },
    { "p_green",  -1, { 0.07f, 0.34f, 0.12f }, 1.0f, {}, false },
    { "p_teal",   -1, { 0.05f, 0.44f, 0.44f }, 1.0f, {}, false },
    { "p_blue",   -1, { 0.05f, 0.20f, 0.62f }, 1.0f, {}, false },
    { "p_navy",   -1, { 0.03f, 0.06f, 0.18f }, 1.0f, {}, false },
    { "p_pink",   -1, { 0.82f, 0.25f, 0.38f }, 1.0f, {}, false },
    { "p_grey",   -1, { 0.30f, 0.31f, 0.32f }, 1.0f, {}, false },
    { "p_black",  -1, { 0.022f, 0.022f, 0.025f }, 1.0f, {}, false },
};
glm::vec3 g_sound(0.0f);
void party_read(glm::vec3 base, std::vector<collision::AABB>& boxes);
const BMat* find_bmat(const std::string& n) {
    for (const auto& m : kBMats) if (n == m.name) return &m;
    return nullptr;
}
// Dresses a loaded group: material, uv tile, and its place in the world.
bool b_dress(game::LevelMesh& m, const std::string& group, glm::vec3 base) {
    const size_t dot = group.find('.');
    std::string name = dot == std::string::npos ? group : group.substr(dot + 1);
    if (dot != std::string::npos && group.size() > 2 && group[0] == 'd' && group[1] >= '0' && group[1] <= '9') m.show_m = float(std::atof(group.c_str() + 1));
    const bool sway = name.rfind("sway_", 0) == 0;
    if (sway) name = name.substr(5);
    const BMat* mt = find_bmat(name);
    static const BMat kDefault{ "", -1, { 0.5f, 0.5f, 0.5f }, 1.0f, {}, false };
    const bool known = mt != nullptr;
    if (!mt) mt = &kDefault;
    m.tex_albedo = m.tex_normal = mt->tex;
    m.tint = mt->tint; m.fallback = mt->tex >= 0 ? mt->tint * 0.5f : mt->tint;
    if (sway) {             // (its uv is the wind's weight and phase: no texture - the cloth's colour as paint)
        m.sway = true; m.tex_albedo = m.tex_normal = -1;
        m.tint = m.fallback = mt->tex >= 0 ? glm::min(mt->tint * 0.46f, glm::vec3(0.86f)) : mt->tint;
        if (mt->tex == -33) m.tex_albedo = m.tex_normal = -32;      // (the thatch's hanging stalks: thatch_finish.glsl tones each by the key in its uv)
    }
    m.emissive = mt->emissive; m.full_emissive = mt->full_emissive;
    m.relief = 0.0f;
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    for (auto& v : m.verts) {
        v.p += base;
        if (!sway) { v.u /= mt->tile; v.v /= mt->tile; }
        m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p);
    }
    return known;
}
}  // namespace

// The beach's lamps into this frame's light list (lights.cpp light_list_gather, at night). The kind is the
// fourth number of a `light` line of beach.col (beach_lib.py LIGHT): 0 a lantern on a post, 1 a hanging lamp under
// the bar's thatch, 2 the string lights' pool over the deck, 3 a table's lantern (a glow on its table: no shadow).
static std::vector<glm::vec4> g_lamps;
// THE NEON SIGNS (2026-12-07; dressing.py neon_sign): their boxes (beach.col `neon`) and how lit they are this frame -
// out by day, struck at dusk with a few seconds of flicker (beach_party_tick), out when the bar closes.
static std::vector<std::pair<glm::vec3, glm::vec3>> g_neon;
static float g_neon_k = 0.0f;
static void party_lights_add(glm::vec3 eye);
float beach_bar_lamps(const glm::vec3& at);
void beach_lights_add_(glm::vec3 eye, float night_all) {
    party_lights_add(eye);          // (THE EVENING's lamps, below)
    for (const glm::vec4& l : g_lamps) {
        const glm::vec3 p(l);
        if (glm::distance(p, eye) > 420.0f) continue;
        const int kind = int(l.w + 0.5f);
        if (kind >= 5) {        // (a neon sign's glow on its board and what is round it: cheap, short, in the tubes' colour)
            const float k = night_all * g_neon_k;
            if (k < 0.01f) continue;
            LightIn L; L.pos = p; L.reach = 4.5f; L.falloff = -1.2f; L.size = 0.3f; L.flags = kVlSprite;
            L.col = (kind == 5 ? glm::vec3(1.0f, 0.32f, 0.62f) : glm::vec3(0.25f, 0.85f, 1.0f)) * (1.3f * k);
            light_list_add(L);
            continue;
        }
        // (after closing the bar's lamps are out; the lanterns on their posts - the stairs, the walk, the pier - burn on, lower)
        const float night = night_all * (kind == 0 ? 0.55f + 0.45f * beach_bar_lamps(p) : beach_bar_lamps(p));
        if (night < 0.01f) continue;
        LightIn L;
        L.pos = p;
        if (kind == 4)      { L.reach = 7.0f;  L.falloff = -1.6f; L.size = 0.05f; L.col = glm::vec3(1.0f, 0.64f, 0.30f) * (2.4f * night); L.flags = kVlSprite; }      // (a rattan lantern on the way down: a warm pool, cheap)
        else if (kind == 3) { L.reach = 3.0f;  L.falloff = 2.0f;  L.size = 0.03f; L.col = glm::vec3(1.0f, 0.60f, 0.26f) * (0.9f * night); L.flags = kVlSprite; }
        else if (kind == 2) { L.reach = 10.0f; L.falloff = -2.0f; L.size = 0.06f; L.col = glm::vec3(1.0f, 0.70f, 0.38f) * (4.0f * night); }
        else if (kind == 1) { L.reach = 9.0f;  L.falloff = -1.8f; L.size = 0.05f; L.col = glm::vec3(1.0f, 0.76f, 0.48f) * (3.0f * night); }
        else                { L.reach = 10.0f; L.falloff = -1.8f; L.size = 0.08f; L.col = glm::vec3(1.0f, 0.66f, 0.32f) * (3.6f * night); }
        light_list_add(L);
    }
}

void VulkanEngine::place_beach() {
    static_assert(kLabelTex == kTexGoods, "the bottle labels are cells of the goods atlas");
    if (std::getenv("VIBE_NO_BEACH")) return;                           // no beach model and no beach people (the sand stays: it is the ground)
    const bool lg = std::getenv("VIBE_LOG_BEACH") != nullptr;           // what was placed; with the NPC world: who is on the beach and what they do
    auto groups = game::load_mesh_groups(res::where("asset:beach/beach.mesh").c_str());
    if (groups.empty()) { log::warnf("[beach] assets/beach/beach.mesh missing - no beach (blender -b --python tools/beach/make_beach.py)"); return; }
    for (auto& g : game::load_mesh_groups(res::where("asset:beach/bar_roof.mesh").c_str())) groups.push_back(std::move(g));      // (the bar's thatched roof, a model of its own: tools/beach/bar_roof.py)
    const glm::vec3 base = places::home().origin("beach", glm::vec3(beach::kOriginX, beach::kOriginY, beach::kOriginZ));      // (assets/world/home.places)
    size_t tris = 0; int parts = 0, unknown = 0;
    for (auto& g : groups) {
        tris += g.mesh.idx.size() / 3;
        if (!b_dress(g.mesh, g.name, base)) { ++unknown; log::warnf("[beach] no material for group %s", g.name.c_str()); }
        world_.meshes.push_back(std::move(g.mesh)); ++parts;
    }
    // THE EVENING's kit (make_party.py): what stands still is part of the place; party.col says where its lamps are
    for (auto& g : game::load_mesh_groups(res::where("asset:beach/party.mesh").c_str())) {
        tris += g.mesh.idx.size() / 3;
        if (!b_dress(g.mesh, g.name, base)) { ++unknown; log::warnf("[beach] no material for group %s", g.name.c_str()); }
        world_.meshes.push_back(std::move(g.mesh)); ++parts;
    }
    party_read(base, world_.aabbs);
    int boxes = 0, lights = 0, roofs = 0, plants = 0;
    std::vector<cover::Strip> decks;        // what is laid on the ground to be walked on: no grass on it (engine/ground_cover.h)
    if (FILE* fp = std::fopen(res::where("asset:beach/beach.col").c_str(), "r")) {
        char line[200];
        while (std::fgets(line, sizeof(line), fp)) {
            glm::vec3 a, b; float top = 0.0f;
            if (std::sscanf(line, "box %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) {
                world_.aabbs.push_back({ base + glm::min(a, b), base + glm::max(a, b) });
                ++boxes;
            } else if (std::sscanf(line, "light %f %f %f", &a.x, &a.y, &a.z) == 3) {
                // THE BEACH'S LAMPS ARE ITS OWN LIGHTS (pass 2, "a pale halo round the bar's roof and the lamps"): as
                // lanterns of the old kind (lamp_lights_) each of the twenty shone at a road lantern's 5 out to 34 m,
                // and the air's share of that (froxel_fog.comp local_lights) was a pale blocky cloud over the whole bar.
                // Now each is a small warm light of its kind (beach_lights_add below): short reach, a law that falls
                // off from a metre or two - a pool under each lamp, hardly anything in the air.
                { int kind = 0; float kx, ky, kz; if (std::sscanf(line, "light %f %f %f %d", &kx, &ky, &kz, &kind) < 4) kind = 0;
                  g_lamps.push_back(glm::vec4(base + a, float(kind))); }
                // (the two lamps over the counter burn by day too - a room's lamps, descriptors.cpp: under the deep thatch the bar is in shade at noon)
                if (a.y > 2.6f && a.y < 2.7f && a.x > 9.0f && a.x < 10.5f) room_lights_.push_back(glm::vec4(base + a, 0.7f));
                ++lights;
            } else if (std::sscanf(line, "shelter %f %f %f %f %f", &a.x, &a.z, &b.x, &b.z, &top) == 5) {
                shelters_.push_back({ glm::vec2(base.x + a.x, base.z + a.z), glm::vec2(base.x + b.x, base.z + b.z), base.y + top, 0.0f });
                ++roofs;
            } else if (std::sscanf(line, "neon %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) {
                g_neon.push_back({ base + glm::min(a, b), base + glm::max(a, b) });      // (a neon sign: what is lit inside it follows g_neon_k)
            } else if (std::sscanf(line, "sound %f %f %f", &a.x, &a.y, &a.z) == 3) {
                g_sound = base + a;                      // (the stage's speakers: where the bar's music would play)
            } else if (cover::Strip st; cover::parse_line(line, base, st)) {
                decks.push_back(st);                     // (`deck`: the stairway, the walks, the bar's deck, the pier - beach_lib.py DECK)
            } else if (garden_line(line, base)) ++plants;      // (the tubs' palms, the dunes' marram grass: garden_world.cpp)
        }
        std::fclose(fp);
    }
    cover::home().set("beach", decks);
    if (lg) log::infof("[beach] at (%.0f, %.1f, %.0f): %d parts, %zu triangles, %d colliders, %d lamps, %d roofs, %d plants, %zu footprints%s",
                       base.x, base.y, base.z, parts, tris, boxes, lights, roofs, plants, decks.size(), unknown ? " - SOME GROUPS WITHOUT A MATERIAL" : "");
}

// (the stage's speakers, for the bar's music: beach_music.cpp. False: no beach in this world)
bool beach_sound_place(glm::vec3& p) { p = g_sound; return g_sound != glm::vec3(0.0f); }


// =====================================================================================================
// THE EVENING (2026-12-06, third pass; the owner: "In the evening make music and nice lights at the bar ... Nice
// lighting effects"). The rules are engine/beach_party.h (the programme, the beat, colours, where a head points);
// the music and the beat of this frame are places/beach_music.cpp's (beach_party_now()).
//
// THE KIT is tools/beach/make_party.py's: assets/beach/party.mesh (what stands still: the truss over the stage,
// the lamps' housings, the DJ's things, tiki torches and two fire bowls on the sand - read by place_beach with the
// beach's own model), party_dyn.mesh (what moves or changes colour: a moving head and its lens, the mirror ball,
// each PAR's lens, the LED strips' faces, four groups of little bulbs, the embers, the lanterns' flames) and
// party.col (colliders, and where each thing is).
//
//   beach_party_tick    every frame: how far the show is up (beachparty::show_level x the night), each head's aim
//                       and colour, the washes', the ball's turn and its specks on the floor, the strips' pulse,
//                       the bulbs' twinkle, the flames' flicker; the moving parts' transforms and glow; flame
//                       particles. The parts are made when the player is within 450 m and given back beyond 600 m.
//   beach_party_parts   the parts to draw (signals.cpp signals_parts -> castle_mesh.cpp).
//   beach_lights_add_   REAL LAMPS in the light list (above; the budget is said there).
//   beach_party_fx      fx.cpp: the heads' beams and the washes' cones as soft cards in the air (fx_ribbon.frag
//                       kind 15 - no fog volume: the bar's second pass took a pale cloud out of it and it stays
//                       out), the flames and the lamps' glints as blobs.
// Hooks: VIBE_NO_BEACH_SHOW=1 (no rig lights, beams or flames; the bar's own lamps stay), VIBE_LOG_BEACH=1.
namespace {
namespace bpy = beachparty;
constexpr int kMaxHeads = 6, kMaxPars = 8, kSpecks = 10;
struct Rig {
    bool read = false;
    glm::vec3 base{0.0f};
    std::vector<glm::vec3> heads, torches, lanterns, safety;
    std::vector<std::pair<glm::vec3, glm::vec3>> pars, ledbar, leddeck;
    std::vector<glm::vec4> bowls, floors;
    glm::vec4 ball{0.0f}; glm::vec3 pin{0.0f}, hazer{0.0f};
    // this frame
    double t = 0.0;
    float night = 0.0f, show = 0.0f, fires = 0.0f, warm = 0.0f, open = 0.0f;
    glm::vec3 head_dir[kMaxHeads], head_col[kMaxHeads], head_hit[kMaxHeads];
    glm::vec3 par_col[kMaxPars];
    glm::vec3 speck[kSpecks]; float speck_k[kSpecks] = {}; glm::vec3 speck_col{0.0f};
    glm::vec3 led_col{0.0f};
    float torch_k[16] = {}, bowl_k[4] = {};
    float acc[20] = {};
    glm::vec3 eye{0.0f};
    void* parts = nullptr;                 // std::vector<CastleMeshGpu>* (the engine's type: private to it)
    struct Use { int what; int n; };       // what: 0 head k, 1 head lens k, 2 ball, 3 par k, 4 ledbar, 5 leddeck, 6 twinkle k, 7 embers, 8 lanterns
    std::vector<Use> use;
};
Rig& rig() { static Rig r; return r; }
bool show_off() { static const bool off = std::getenv("VIBE_NO_BEACH_SHOW") != nullptr; return off; }      // the beach bar's rig is dark: no show lights, beams, flames
glm::vec3 v3(bpy::Rgb c) { return glm::vec3(c.r, c.g, c.b); }
// where a ray from over the deck meets the floor: the deck's boards inside its outline, else the sand
glm::vec3 floor_hit(const Rig& R, glm::vec3 p, glm::vec3 d, float max_t) {
    if (d.y > -0.05f) return p + d * max_t;
    const float deck_y = R.base.y + 0.35f;
    float t = (p.y - deck_y) / -d.y;
    glm::vec3 h = p + d * t;
    const glm::vec3 l = h - R.base;
    if (l.x > 21.0f || l.x < 3.0f || l.z < 11.0f || l.z > 35.0f) {        // (off the deck: on to the sand, two steps of the slope)
        for (int i = 0; i < 3; ++i) { t = (p.y - beach::slope_y(h.x)) / -d.y; h = p + d * t; }
    }
    return t > max_t ? p + d * max_t : h;
}
}  // namespace

// The bar's own bulbs, lanterns, fridges and screens (the beach model's lit parts, castle_mesh.cpp): 1 while
// the bar is open, out after closing. 1 for anything that is not at the beach.
float beach_bar_lamps(const glm::vec3& at) {
    const Rig& R = rig();
    if (!R.read) return 1.0f;
    for (const auto& b : g_neon)        // (a neon sign's tubes: their own level - struck at dusk)
        if (at.x >= b.first.x - 0.3f && at.y >= b.first.y - 0.3f && at.z >= b.first.z - 0.3f && at.x <= b.second.x && at.y <= b.second.y && at.z <= b.second.z) return g_neon_k;
    const glm::vec3 l = at - R.base;
    if (l.x < -70.0f || l.x > 110.0f || l.z < -60.0f || l.z > 140.0f) return 1.0f;
    return R.open;
}

void VulkanEngine::beach_party_tick(float dt) {
    Rig& R = rig();
    if (!R.read || !globe::current().home) return;
    const BeachPartyNow& P = beach_party_now();
    const glm::vec3 eye = player_.eye_position();
    R.eye = eye; R.t += double(dt);
    const float night = env_ && env_->night >= 0.0f ? env_->night : 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg);
    const float dark = glm::smoothstep(0.05f, 0.6f, night);
    const bool music = P.slot > bpy::Day;
    // (the bar's lamps: on while it is open - eased over a few seconds when it closes)
    const float open_want = bpy::bar_open(P.hours) ? 1.0f : 0.0f;
    R.open += glm::clamp(open_want - R.open, -dt / 4.0f, dt / 4.0f);
    R.night = night;
    R.warm = night * R.open;
    // (the neon: on while the bar is open and it is getting dark. It strikes with a few seconds of flicker - lit or
    //  not by a hash of the time in 70 ms steps, lit more often the longer it has been on - then burns steady)
    {
        static bool on = false;
        static double struck = 0.0;
        const bool want = open_want > 0.5f && night > 0.22f;
        if (want && !on) struck = R.t;
        on = want;
        float k = 0.0f;
        if (on) {
            const double s = R.t - struck;
            if (s >= 2.8) k = 1.0f;
            else {
                uint32_t hsh = uint32_t(s * 14.0) * 2654435761u; hsh ^= hsh >> 15; hsh *= 2246822519u; hsh ^= hsh >> 13;
                const float f = float(s / 2.8);
                k = float(hsh & 1023u) / 1023.0f < 0.1f + 0.9f * f ? 0.85f + 0.15f * f : 0.06f;
            }
        }
        g_neon_k = k;
    }
    const float show_want = show_off() ? 0.0f : bpy::show_level(P.hours) * dark * (music ? 1.0f : 0.0f);
    R.show += glm::clamp(show_want - R.show, -dt / 3.0f, dt / 3.0f);
    R.fires = show_off() ? 0.0f : bpy::fires_level(P.hours) * (0.35f + 0.65f * dark) * (P.fair < 0.35f ? 0.0f : 1.0f);
    const bpy::Slot slot = music ? P.slot : bpy::Day;
    const bpy::Beat& B = P.beat;
    const float e = P.energy;
    // ---- the moving heads
    const glm::vec3 floor_mid = R.floors.empty() ? R.base + glm::vec3(12.4f, 0.35f, 31.5f)
                                                 : glm::vec3(0.5f * (R.floors[0].x + R.floors[0].z), R.base.y + 0.35f, 0.5f * (R.floors[0].y + R.floors[0].w));
    const int nh = int(std::min(R.heads.size(), size_t(kMaxHeads)));
    for (int k = 0; k < nh; ++k) {
        const bpy::Aim a = bpy::head_aim(k, nh, B.beats, e);
        glm::vec3 f = floor_mid - R.heads[size_t(k)]; f.y = 0.0f; f = glm::normalize(f);
        const float c = std::cos(a.pan), s = std::sin(a.pan);
        const glm::vec3 fh(f.x * c - f.z * s, 0.0f, f.x * s + f.z * c);
        R.head_dir[k] = glm::normalize(fh * std::sin(a.tilt) - glm::vec3(0.0f, std::cos(a.tilt), 0.0f));
        R.head_col[k] = v3(bpy::lamp_colour(slot, B, k, 2)) * (R.show * bpy::pulse(B.phase, 0.82f));
        R.head_hit[k] = floor_hit(R, R.heads[size_t(k)], R.head_dir[k], 19.0f);
    }
    // ---- the washes: a colour a bar, breathing on the beat; without the set a plain warm light on the stage
    const int np = int(std::min(R.pars.size(), size_t(kMaxPars)));
    for (int k = 0; k < np; ++k)
        R.par_col[k] = music ? v3(bpy::lamp_colour(slot, B, k + 1, 1)) * (R.show * bpy::pulse(B.phase, 0.72f))
                             : glm::vec3(1.0f, 0.62f, 0.30f) * (0.35f * R.warm * (show_off() ? 0.0f : 1.0f));
    // ---- the mirror ball: its specks wander over the floor as it turns
    const float turn = float(std::fmod(R.t * double(bpy::kBallTurn), 6.283185307));
    const glm::vec3 bc(R.ball);
    R.speck_col = glm::mix(glm::vec3(1.0f, 0.95f, 0.85f), v3(bpy::lamp_colour(slot, B, 2, 4)), 0.45f) * R.show;
    for (int i = 0; i < kSpecks; ++i) {
        const bpy::Dir d = bpy::ball_speck(i, kSpecks, turn);
        const glm::vec3 dir(d.x, d.y, d.z);
        const glm::vec3 h = floor_hit(R, bc, dir, 15.0f);
        const float reach_m = glm::distance(h, bc);
        R.speck[i] = h; R.speck_k[i] = R.ball.w > 0.0f && reach_m < 14.5f ? 1.0f / (1.0f + 0.02f * reach_m * reach_m) : 0.0f;
    }
    // ---- the strips under the counter and along the deck's edge: the palette's colour over four bars, a soft pulse
    R.led_col = music ? v3(bpy::lamp_colour(slot, B, 3, 4)) * (R.show * (0.55f + 0.45f * bpy::pulse(B.phase, 0.0f)) + 0.25f * R.warm * (1.0f - R.show))
                      : glm::vec3(1.0f, 0.55f, 0.20f) * (0.55f * R.warm);
    if (show_off()) R.led_col = glm::vec3(0.0f);
    // ---- flames
    for (size_t i = 0; i < R.torches.size() && i < 16; ++i) R.torch_k[i] = R.fires * bpy::flicker(uint32_t(i), R.t);
    for (size_t i = 0; i < R.bowls.size() && i < 4; ++i) R.bowl_k[i] = R.fires * bpy::flicker(100u + uint32_t(i), R.t * 0.8);
    const float d_eye = glm::distance(eye, R.base + glm::vec3(14.0f, 0.0f, 24.0f));
    if (R.fires > 0.05f && d_eye < 80.0f && gpup::on()) {
        for (size_t i = 0; i < R.torches.size() && i < 16; ++i) {
            const uint32_t n = gpup::take_rate(R.acc[i], 7.0f * R.fires, dt);
            if (!n) continue;
            gpup::Burst b; b.kind = gpup::Flame; b.count = n; b.pos = R.torches[i] + glm::vec3(0.0f, 0.05f, 0.0f); b.pos_jit = glm::vec3(0.025f, 0.02f, 0.025f);
            b.vel = glm::vec3(0.0f, 0.75f, 0.0f); b.vel_jit = 0.14f; b.size = 0.055f; b.size_jit = 0.35f; b.life = 0.42f; b.life_jit = 0.35f;
            b.color = glm::vec3(1.0f, 0.52f, 0.14f); b.opacity = 1.6f; b.floor_y = R.torches[i].y - 2.5f;
            gpup::emit(b);
        }
        for (size_t i = 0; i < R.bowls.size() && i < 4; ++i) {
            const glm::vec3 c(R.bowls[i]);
            const uint32_t n = gpup::take_rate(R.acc[16 + i], 26.0f * R.fires, dt);
            if (n) {
                gpup::Burst b; b.kind = gpup::Flame; b.count = n; b.pos = c + glm::vec3(0.0f, 0.08f, 0.0f); b.pos_jit = glm::vec3(R.bowls[i].w * 0.7f, 0.04f, R.bowls[i].w * 0.7f);
                b.vel = glm::vec3(0.0f, 1.15f, 0.0f); b.vel_jit = 0.22f; b.size = 0.13f; b.size_jit = 0.4f; b.life = 0.62f; b.life_jit = 0.35f;
                b.color = glm::vec3(1.0f, 0.48f, 0.12f); b.opacity = 1.7f; b.floor_y = c.y - 0.6f;
                gpup::emit(b);
            }
            if (const uint32_t ns = gpup::take_rate(R.acc[18 + i], 1.6f * R.fires, dt)) {
                gpup::Burst b; b.kind = gpup::Spark; b.count = ns; b.pos = c + glm::vec3(0.0f, 0.2f, 0.0f); b.pos_jit = glm::vec3(0.15f, 0.05f, 0.15f);
                b.vel = glm::vec3(0.0f, 1.6f, 0.0f); b.vel_jit = 0.5f; b.size = 0.012f; b.life = 1.3f; b.color = glm::vec3(1.0f, 0.55f, 0.15f); b.opacity = 1.5f; b.floor_y = c.y - 0.6f;
                gpup::emit(b);
            }
        }
    }
    // ---- the parts that move or change colour
    using Parts = std::vector<CastleMeshGpu>;
    Parts* parts = static_cast<Parts*>(R.parts);
    const float d_rig = glm::distance(eye, floor_mid);
    if (!parts && d_rig < 450.0f) {
        auto groups = game::load_mesh_groups(res::where("asset:beach/party_dyn.mesh").c_str());
        if (groups.empty()) {
            static bool warned = false;
            if (!warned) log::warnf("[beach] assets/beach/party_dyn.mesh missing - the bar's rig has no moving lamps (blender -b --python tools/beach/make_party.py)");
            warned = true;
        } else {
            parts = new Parts; R.parts = parts; R.use.clear();
            auto part = [&](game::LevelMesh m, const std::string& group, glm::vec3 at, int what, int n) {
                b_dress(m, group, at);
                if (what != 0 && what != 2 && what != 9) { m.full_emissive = true; m.lit_by_day = true; }      // (.a 2: this file sets how bright it is, by the hour)
                parts->push_back(make_mesh_part(m)); R.use.push_back({ what, n });
            };
            for (const auto& g : groups) {
                const std::string p = g.name.substr(0, g.name.find('.'));
                if (p == "head" || p == "headlens") { for (int k = 0; k < nh; ++k) part(g.mesh, g.name, glm::vec3(0.0f), p == "head" ? 0 : 1, k); }
                else if (p == "ball") part(g.mesh, g.name, glm::vec3(0.0f), 2, 0);
                else if (p.rfind("par", 0) == 0) part(g.mesh, g.name, R.base, 3, std::atoi(p.c_str() + 3));
                else if (p == "ledbar") part(g.mesh, g.name, R.base, 4, 0);
                else if (p == "leddeck") part(g.mesh, g.name, R.base, 5, 0);
                else if (p.rfind("tw", 0) == 0) part(g.mesh, g.name, R.base, 6, std::atoi(p.c_str() + 2));
                else if (p == "embers") part(g.mesh, g.name, R.base, 7, 0);
                else if (p == "lanterns") part(g.mesh, g.name, R.base, 8, 0);
                else part(g.mesh, g.name, R.base, 9, 0);
            }
            if (std::getenv("VIBE_LOG_BEACH")) log::infof("[beach] the rig's moving parts in: %zu parts of %zu groups", parts->size(), groups.size());
        }
    } else if (parts && d_rig > 600.0f) {
        destroy_mesh_parts(*parts); delete parts; R.parts = nullptr; parts = nullptr;
    }
    if (!parts) return;
    for (size_t i = 0; i < parts->size() && i < R.use.size(); ++i) {
        CastleMeshGpu& p = (*parts)[i];
        const Rig::Use u = R.use[i];
        p.xf_prev = p.xf;
        glm::vec3 glow(0.0f); bool lit = false;
        switch (u.what) {
        case 0: case 1: {      // a head: its beam leaves along the model's -y
            const glm::vec3 y = -R.head_dir[u.n];
            glm::vec3 x = glm::cross(y, glm::vec3(0.0f, 0.0f, 1.0f)); x = glm::length(x) > 1e-3f ? glm::normalize(x) : glm::vec3(1.0f, 0.0f, 0.0f);
            const glm::vec3 z = glm::cross(x, y);
            p.xf = glm::mat4(glm::vec4(x, 0.0f), glm::vec4(y, 0.0f), glm::vec4(z, 0.0f), glm::vec4(R.heads[size_t(u.n)], 1.0f));
            if (u.what == 1) { glow = R.head_col[u.n] * 9.0f; lit = true; }
            break; }
        case 2: p.xf = glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(R.ball)), turn, glm::vec3(0.0f, 1.0f, 0.0f)); break;
        case 3: glow = (u.n >= 0 && u.n < np ? R.par_col[u.n] : glm::vec3(0.0f)) * 7.0f; lit = true; break;
        case 4: case 5: glow = R.led_col * 3.2f; lit = true; break;
        case 6: glow = glm::vec3(2.2f, 1.25f, 0.42f) * (R.warm * bpy::twinkle(u.n, R.t) * (show_off() ? 0.0f : 1.0f)); lit = true; break;
        case 7: glow = glm::vec3(3.6f, 0.9f, 0.16f) * (R.bowl_k[0] > 0.0f ? 0.5f * (R.bowl_k[0] + R.bowl_k[1]) : 0.0f); lit = true; break;
        case 8: glow = glm::vec3(4.2f, 2.3f, 0.8f) * R.warm; lit = true; break;
        default: break;
        }
        if (lit) p.emissive = glm::vec4(glow, glm::dot(glow, glm::vec3(1.0f)) > 0.004f ? 2.0f : 0.0f);
        if (u.what == 0 || u.what == 1 || u.what == 2) {       // (its box, for the culling: round where it is)
            const glm::vec3 c(p.xf[3]); p.bmin = c - glm::vec3(0.45f); p.bmax = c + glm::vec3(0.45f);
        }
    }
}

void VulkanEngine::beach_party_parts(std::vector<const CastleMeshGpu*>& out) const {
    const Rig& R = rig();
    if (!R.parts) return;
    for (const CastleMeshGpu& p : *static_cast<const std::vector<CastleMeshGpu>*>(R.parts)) out.push_back(&p);
}

// THE REAL LAMPS of the evening (beach_lights_add_ calls it). The budget, at the evening's height: 4 moving
// heads (spots with a shadow ray), 6 washes, 10 mirror-ball specks, 9 strip lights, 10 torches, 2 fire bowls,
// 3 safety lamps = 44 with the bar's own 25 - all but the heads of the cheap class (kVlSprite: no shadow ray,
// summed exactly), short of reach. Everything else that glows is a lit surface or a card.
static void party_lights_add(glm::vec3 eye) {
    const Rig& R = rig();
    if (!R.read || glm::distance(eye, R.base) > 420.0f) return;
    LightIn L;
    for (const glm::vec3& p : R.safety) {         // (they burn all night, the bar open or closed)
        L = LightIn{}; L.pos = p; L.reach = 6.0f; L.falloff = -1.5f; L.size = 0.04f; L.col = glm::vec3(1.0f, 0.70f, 0.40f) * (1.5f * R.night); L.flags = kVlSprite;
        light_list_add(L);
    }
    if (show_off()) return;
    for (size_t k = 0; k < R.heads.size() && k < size_t(kMaxHeads); ++k) {
        if (R.show < 0.02f) break;
        L = LightIn{}; L.pos = R.heads[k] + R.head_dir[k] * 0.3f; L.dir = R.head_dir[k];
        L.reach = 24.0f; L.falloff = -6.0f; L.size = 0.05f;
        L.cos_outer = std::cos(glm::radians(8.5f)); L.cos_inner = std::cos(glm::radians(5.0f));
        L.col = R.head_col[k] * 36.0f; L.flags = kVlShadow;
        light_list_add(L);
    }
    for (size_t k = 0; k < R.pars.size() && k < size_t(kMaxPars); ++k) {
        if (glm::dot(R.par_col[k], glm::vec3(1.0f)) < 0.01f) continue;
        L = LightIn{}; L.pos = R.pars[k].first + R.pars[k].second * 0.15f; L.dir = R.pars[k].second;
        L.reach = 12.0f; L.falloff = -3.5f; L.size = 0.1f;
        L.cos_outer = std::cos(glm::radians(34.0f)); L.cos_inner = std::cos(glm::radians(16.0f));
        L.col = R.par_col[k] * 7.0f; L.flags = kVlSprite;
        light_list_add(L);
    }
    for (int i = 0; i < kSpecks; ++i) {
        if (R.show < 0.02f || R.speck_k[i] <= 0.0f) continue;
        L = LightIn{}; L.pos = R.speck[i] + glm::vec3(0.0f, 0.22f, 0.0f); L.reach = 0.95f; L.falloff = 2.5f; L.size = 0.02f;
        L.col = R.speck_col * (5.0f * R.speck_k[i]); L.flags = kVlSprite;
        light_list_add(L);
    }
    if (glm::dot(R.led_col, glm::vec3(1.0f)) > 0.01f) {
        auto run = [&](const std::pair<glm::vec3, glm::vec3>& s, float pitch, float reach, float k, glm::vec3 off) {
            const float len = glm::distance(s.first, s.second); const int n = std::max(1, int(len / pitch + 0.5f));
            for (int i = 0; i < n; ++i) {
                L = LightIn{}; L.pos = glm::mix(s.first, s.second, (float(i) + 0.5f) / float(n)) + off; L.reach = reach; L.falloff = 2.0f; L.size = 0.05f;
                L.col = R.led_col * k; L.flags = kVlSprite;
                light_list_add(L);
            }
        };
        for (const auto& s : R.ledbar) run(s, 3.2f, 2.6f, 1.6f, glm::vec3(0.35f, -0.25f, 0.0f));
        for (const auto& s : R.leddeck) run(s, 6.5f, 3.4f, 1.3f, glm::vec3(0.0f, 0.1f, 0.0f));
    }
    for (size_t i = 0; i < R.torches.size() && i < 16; ++i) {
        if (R.torch_k[i] < 0.02f) continue;
        L = LightIn{}; L.pos = R.torches[i] + glm::vec3(0.0f, 0.22f, 0.0f); L.reach = 6.0f; L.falloff = -1.4f; L.size = 0.06f;
        L.col = glm::vec3(1.0f, 0.50f, 0.17f) * (2.4f * R.torch_k[i]); L.flags = kVlSprite;
        light_list_add(L);
    }
    for (size_t i = 0; i < R.bowls.size() && i < 4; ++i) {
        if (R.bowl_k[i] < 0.02f) continue;
        L = LightIn{}; L.pos = glm::vec3(R.bowls[i]) + glm::vec3(0.0f, 0.45f, 0.0f); L.reach = 9.0f; L.falloff = -1.8f; L.size = 0.2f;
        L.col = glm::vec3(1.0f, 0.46f, 0.14f) * (4.2f * R.bowl_k[i]); L.flags = kVlSprite;
        light_list_add(L);
    }
}

// fx.cpp, once a frame: beam(a, b, half width at a, at b, strength at a, at b, colour) - a soft card along a
// light's cone; blob(middle, radius, colour x strength) - a round soft glow turned to the eye.
void beach_party_fx(glm::vec3 eye, const std::function<void(glm::vec3, glm::vec3, float, float, float, float, glm::vec3)>& beam,
                    const std::function<void(glm::vec3, float, glm::vec3)>& blob) {
    const Rig& R = rig();
    if (!R.read || show_off() || glm::distance(eye, R.base + glm::vec3(14.0f, 0.0f, 24.0f)) > 380.0f) return;
    if (R.show > 0.02f) {
        for (size_t k = 0; k < R.heads.size() && k < size_t(kMaxHeads); ++k) {
            const glm::vec3 a = R.heads[k] + R.head_dir[k] * 0.32f, b = R.head_hit[k];
            const float len = glm::distance(a, b);
            if (len < 0.5f) continue;
            const glm::vec3 m = glm::mix(a, b, 0.4f);
            const float w0 = 0.07f, w1 = 0.07f + len * 0.11f, wm = 0.07f + 0.4f * len * 0.11f;
            beam(a, m, w0, wm, 1.0f, 0.5f, R.head_col[k]);
            beam(m, b, wm, w1, 0.5f, 0.16f, R.head_col[k]);
            blob(a, 0.16f, R.head_col[k] * 1.6f);
        }
        for (size_t k = 0; k < R.pars.size() && k < size_t(kMaxPars); ++k) {
            const glm::vec3 a = R.pars[k].first + R.pars[k].second * 0.1f;
            beam(a, a + R.pars[k].second * 3.4f, 0.11f, 1.5f, 0.42f, 0.0f, R.par_col[k]);
            blob(a, 0.2f, R.par_col[k] * 1.2f);
        }
        if (R.ball.w > 0.0f) {      // the pin spot on the ball, and glints on its mirrors as it turns
            const glm::vec3 bc(R.ball);
            beam(R.pin, bc, 0.03f, 0.22f, 0.5f, 0.3f, R.speck_col);
            for (int i = 0; i < 5; ++i) {
                const bpy::Dir d = bpy::ball_speck(i * 2 + 1, kSpecks, float(std::fmod(R.t * 1.9 + 1.3 * i, 6.283185307)));
                const glm::vec3 dir(d.x, std::abs(d.y) - 0.3f, d.z);
                const float tw = std::max(0.0f, glm::dot(glm::normalize(eye - bc), glm::normalize(dir)));
                blob(bc + glm::normalize(dir) * R.ball.w, 0.05f + 0.07f * tw * tw, R.speck_col * (0.6f + 3.0f * tw * tw * tw));
            }
        }
    }
    // flames: a torch is three blobs that lean and flicker, a bowl five; the particles (tick) are the tongues
    for (size_t i = 0; i < R.torches.size() && i < 16; ++i) {
        const float k = R.torch_k[i];
        if (k < 0.02f) continue;
        const float sx = 0.03f * float(std::sin(R.t * 7.3 + 1.7 * double(i))), sz = 0.03f * float(std::sin(R.t * 5.9 + 2.3 * double(i)));
        blob(R.torches[i] + glm::vec3(0.0f, 0.06f, 0.0f), 0.10f, glm::vec3(3.0f, 1.25f, 0.28f) * k);
        blob(R.torches[i] + glm::vec3(sx, 0.17f, sz), 0.085f, glm::vec3(2.8f, 0.95f, 0.16f) * k);
        blob(R.torches[i] + glm::vec3(1.9f * sx, 0.29f, 1.9f * sz), 0.055f, glm::vec3(2.2f, 0.55f, 0.08f) * k);
        blob(R.torches[i] + glm::vec3(0.0f, 0.15f, 0.0f), 0.42f, glm::vec3(0.22f, 0.085f, 0.02f) * k);         // (its halo)
    }
    for (size_t i = 0; i < R.bowls.size() && i < 4; ++i) {
        const float k = R.bowl_k[i];
        if (k < 0.02f) continue;
        const glm::vec3 c(R.bowls[i]); const float r = R.bowls[i].w;
        for (int j = 0; j < 5; ++j) {
            const float a = 1.2566f * float(j) + float(R.t) * 0.3f, h = 0.5f + 0.5f * float(std::sin(R.t * (5.0 + 1.3 * j) + 2.1 * j + 3.0 * double(i)));
            blob(c + glm::vec3(std::cos(a) * r * 0.5f, 0.12f + 0.20f * h, std::sin(a) * r * 0.5f), 0.17f + 0.06f * h, glm::vec3(2.8f, 1.0f, 0.18f) * k);
        }
        blob(c + glm::vec3(0.0f, 0.5f, 0.0f), 0.22f, glm::vec3(2.4f, 0.7f, 0.1f) * k);
        blob(c + glm::vec3(0.0f, 0.3f, 0.0f), 0.95f, glm::vec3(0.26f, 0.095f, 0.022f) * k);
    }
    for (const glm::vec3& p : R.lanterns) if (R.warm > 0.02f) blob(p, 0.16f, glm::vec3(0.75f, 0.42f, 0.14f) * R.warm);
}

namespace {
void party_read(glm::vec3 base, std::vector<collision::AABB>& boxes) {
    Rig& R = rig();
    FILE* fp = std::fopen(res::where("asset:beach/party.col").c_str(), "r");
    if (!fp) { log::warnf("[beach] assets/beach/party.col missing - the bar has no evening rig (blender -b --python tools/beach/make_party.py)"); return; }
    R.base = base; R.read = true;
    char line[200];
    while (std::fgets(line, sizeof(line), fp)) {
        glm::vec3 a, b; float r = 0.0f;
        if (std::sscanf(line, "box %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) boxes.push_back({ base + glm::min(a, b), base + glm::max(a, b) });
        else if (std::sscanf(line, "head %f %f %f", &a.x, &a.y, &a.z) == 3) R.heads.push_back(base + a);
        else if (std::sscanf(line, "par %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) R.pars.push_back({ base + a, glm::normalize(b) });
        else if (std::sscanf(line, "ball %f %f %f %f", &a.x, &a.y, &a.z, &r) == 4) R.ball = glm::vec4(base + a, r);
        else if (std::sscanf(line, "pin %f %f %f", &a.x, &a.y, &a.z) == 3) R.pin = base + a;
        else if (std::sscanf(line, "ledbar %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) R.ledbar.push_back({ base + a, base + b });
        else if (std::sscanf(line, "leddeck %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) R.leddeck.push_back({ base + a, base + b });
        else if (std::sscanf(line, "torch %f %f %f", &a.x, &a.y, &a.z) == 3) R.torches.push_back(base + a);
        else if (std::sscanf(line, "bowl %f %f %f %f", &a.x, &a.y, &a.z, &r) == 4) R.bowls.push_back(glm::vec4(base + a, r));
        else if (std::sscanf(line, "lantern %f %f %f", &a.x, &a.y, &a.z) == 3) R.lanterns.push_back(base + a);
        else if (std::sscanf(line, "hazer %f %f %f", &a.x, &a.y, &a.z) == 3) R.hazer = base + a;
        else if (std::sscanf(line, "safety %f %f %f", &a.x, &a.y, &a.z) == 3) R.safety.push_back(base + a);
        else if (float x0, z0, x1, z1; std::sscanf(line, "floor %f %f %f %f", &x0, &z0, &x1, &z1) == 4) R.floors.push_back(glm::vec4(base.x + x0, base.z + z0, base.x + x1, base.z + z1));
    }
    std::fclose(fp);
    if (std::getenv("VIBE_LOG_BEACH")) log::infof("[beach] the evening's rig: %zu moving heads, %zu washes, a mirror ball %s, %zu torches, %zu fire bowls, %zu lanterns, %zu safety lamps",
                                                  R.heads.size(), R.pars.size(), R.ball.w > 0.0f ? "there" : "missing", R.torches.size(), R.bowls.size(), R.lanterns.size(), R.safety.size());
}
}  // namespace

}  // namespace vibe

// (global: lights.cpp declares it inside a function, and the compiler takes that for the global one)
void beach_lights_add(glm::vec3 eye, float night) { vibe::beach_lights_add_(eye, night); }
