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
#include "engine/beach.h"
#include "engine/world_places.h"
#include "engine/log.h"
#include "engine/vk_engine/state/lights.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace vibe {
namespace {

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
    { "sand",     -1, { 0.36f, 0.305f, 0.215f }, 1.0f, {}, false },    // the dunes: the colour the ground's own sand has up the beach (terrain_rm_main_light.glsl)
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
    { "chalk",    -1, { 0.022f, 0.026f, 0.024f }, 1.0f, {}, false },
    { "ink_w",    -1, { 0.86f, 0.85f, 0.80f }, 1.0f, { 0.05f, 0.05f, 0.045f }, false },
    { "ink_y",    -1, { 0.90f, 0.66f, 0.16f }, 1.0f, { 0.05f, 0.035f, 0.01f }, false },
    // what glows from dusk: the string lights' bulbs, the lanterns' flames, the fridges, the till
    // (pass 2: the bulbs are 4 cm and glow a warm 2.2 - at 4.0 on 6.4 cm they burnt out to white blobs with a wide bloom)
    { "bulb",     -1, { 1.00f, 0.74f, 0.40f }, 1.0f, { 2.2f, 1.25f, 0.42f }, true },
    { "fairy",    -1, { 1.00f, 0.70f, 0.34f }, 1.0f, { 1.5f, 0.8f, 0.24f }, true },
    { "lantern",  -1, { 1.00f, 0.72f, 0.36f }, 1.0f, { 4.2f, 2.3f, 0.8f }, true },
    { "fridge_in", -1, { 0.80f, 0.90f, 1.00f }, 1.0f, { 0.55f, 0.68f, 0.8f }, true },
    { "screen",   -1, { 0.20f, 0.60f, 0.70f }, 1.0f, { 0.5f, 1.6f, 1.9f }, true },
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
void beach_lights_add_(glm::vec3 eye, float night) {
    for (const glm::vec4& l : g_lamps) {
        const glm::vec3 p(l);
        if (glm::distance(p, eye) > 420.0f) continue;
        const int kind = int(l.w + 0.5f);
        LightIn L;
        L.pos = p;
        if (kind == 3)      { L.reach = 3.0f;  L.falloff = 2.0f;  L.size = 0.03f; L.col = glm::vec3(1.0f, 0.60f, 0.26f) * (0.9f * night); L.flags = kVlSprite; }
        else if (kind == 2) { L.reach = 10.0f; L.falloff = -2.0f; L.size = 0.06f; L.col = glm::vec3(1.0f, 0.70f, 0.38f) * (4.0f * night); }
        else if (kind == 1) { L.reach = 9.0f;  L.falloff = -1.8f; L.size = 0.05f; L.col = glm::vec3(1.0f, 0.76f, 0.48f) * (3.0f * night); }
        else                { L.reach = 10.0f; L.falloff = -1.8f; L.size = 0.08f; L.col = glm::vec3(1.0f, 0.66f, 0.32f) * (3.6f * night); }
        light_list_add(L);
    }
}

void VulkanEngine::place_beach() {
    if (std::getenv("VIBE_NO_BEACH")) return;                           // no beach model and no beach people (the sand stays: it is the ground)
    const bool lg = std::getenv("VIBE_LOG_BEACH") != nullptr;           // what was placed; with the NPC world: who is on the beach and what they do
    auto groups = game::load_mesh_groups("assets/beach/beach.mesh");
    if (groups.empty()) { log::warnf("[beach] assets/beach/beach.mesh missing - no beach (blender -b --python tools/beach/make_beach.py)"); return; }
    for (auto& g : game::load_mesh_groups("assets/beach/bar_roof.mesh")) groups.push_back(std::move(g));      // (the bar's thatched roof, a model of its own: tools/beach/bar_roof.py)
    const glm::vec3 base = places::home().origin("beach", glm::vec3(beach::kOriginX, beach::kOriginY, beach::kOriginZ));      // (assets/world/home.places)
    size_t tris = 0; int parts = 0, unknown = 0;
    for (auto& g : groups) {
        tris += g.mesh.idx.size() / 3;
        if (!b_dress(g.mesh, g.name, base)) { ++unknown; log::warnf("[beach] no material for group %s", g.name.c_str()); }
        world_.meshes.push_back(std::move(g.mesh)); ++parts;
    }
    int boxes = 0, lights = 0, roofs = 0, plants = 0;
    if (FILE* fp = std::fopen("assets/beach/beach.col", "r")) {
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
            } else if (std::sscanf(line, "sound %f %f %f", &a.x, &a.y, &a.z) == 3) {
                g_sound = base + a;                      // (the stage's speakers: where the bar's music would play)
            } else if (garden_line(line, base)) ++plants;      // (the tubs' palms, the dunes' marram grass: garden_world.cpp)
        }
        std::fclose(fp);
    }
    if (lg) log::infof("[beach] at (%.0f, %.1f, %.0f): %d parts, %zu triangles, %d colliders, %d lamps, %d roofs, %d plants%s",
                       base.x, base.y, base.z, parts, tris, boxes, lights, roofs, plants, unknown ? " - SOME GROUPS WITHOUT A MATERIAL" : "");
}

// (the stage's speakers, for the bar's music: beach_music.cpp. False: no beach in this world)
bool beach_sound_place(glm::vec3& p) { p = g_sound; return g_sound != glm::vec3(0.0f); }

}  // namespace vibe

// (global: lights.cpp declares it inside a function, and the compiler takes that for the global one)
void beach_lights_add(glm::vec3 eye, float night) { vibe::beach_lights_add_(eye, night); }
