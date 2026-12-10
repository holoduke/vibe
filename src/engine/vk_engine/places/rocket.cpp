// The launch site and its rocket.
//
// The site (assets/rocket/site.mesh, house.mesh - built by tools/rocket/make_rocket.py in
// Blender) stands on a terrace on the coast east of home (terrain.h kLaunchSite*): a concrete
// apron, the launch mount, the tower with its arms, a tank farm, light masts, and up the
// slope a control house with the launch button. They are static level meshes like the chapel.
//
// The rocket (rocket.mesh) is drawn with a model matrix. Pressing E at the button starts a
// ten second count; the flight itself is RocketSim (engine/rocket_sim.h): real orbital
// mechanics in double precision - up to a 180 km orbit, once round the planet, a retrograde
// burn, entry and a powered landing back on the mount. The rocket's place in the world is
// the simulation's, on the round planet: downrange it sinks below the horizon, and a
// revolution later it comes back from the other side.
//
// Far away the rocket is drawn as a proxy: on the line of sight, at a distance the depth
// buffer covers, scaled by the same ratio (so it has its true size on screen), and only
// when neither the planet nor the landscape stands in the way.
// Time runs faster while the rocket is out of sight (a real orbit takes an hour and a half).

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/ui/hud_style.h"
#include "npc/npc.h"
#include "engine/world_places.h"
#include <glm/gtc/matrix_transform.hpp>
#include <fstream>
#include <string>
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/log.h"
#include "engine/terrain.h"
#include "engine/highway.h"
#include "engine/vk_engine/road_join_fit.h"
#include "engine/vk_engine/road_tone.h"
#include "engine/gpu_particles.h"
#include "engine/globe.h"
#include "engine/net/net.h"
#include "game/level.h"
#include "engine/vk_engine/state/lights.h"     // (light_static_from_mesh: the buildings' lit windows and signs)

#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace vibe {

namespace {
constexpr float kMountTop = 20.0f;                       // the mount's table above the terrace (make_rocket.py MZ)
constexpr float kHouseFloor = 0.30f;                     // (make_rocket.py F)
const glm::vec3 kButton(2.55f, kHouseFloor + 1.09f, 0.0f);   // the button's top, house-local (make_rocket.py BUTTON)
constexpr float kRocketLen = 76.0f;
}  // namespace

// A PAVED PLACE IS SOLID (2026-12-01, the owner: "in the parking lot of the hospital I am walking inside
// the concrete"). The tower's and the hospital's plots are levelled 45 cm under their paving
// (terrain.h kTowerGround) and the paving is a drawn slab from 0.7 m down to its top (asphalt +0.06,
// pavers +0.16 / +0.20: make_tower.py / make_hospital.py DEEP, ASPH, WALK). Its `pad` lines told the
// cars (car_ground), the people and the ragdolls (people_ground) where it lies - but the player and
// the physics world stand only on the terrain and the colliders, and the slabs had none: the player
// walked on the terrain 51 - 65 cm under the drawn top, a crate or a bolt fell through to it. So
// every level pad is a solid box as well: from kPaveDeep under the place's origin up to its top, cut
// into tiles of at most 32 m (a box goes to the physics cell of its middle - static_cells.h - and a
// body on it asks for the cells within 24 m of it), into world_.aabbs: the player's colliders and the
// static cells. A sloping pad (h0 != h1) is a ramp, not a box: left as it was. The car's obstacle set
// leaves such floors out (jeep.cpp jeep_feed_world), its wheels have the pad in the ground patch.
// The same for the service station, the officers' houses and the airfield (its slabs lie on a dip of
// 0.4 m: airfield.h kDip; into its own streamed colliders, airfield_colliders). `deep`: the box's
// foot under `base` (the drawn slabs reach 0.7 m down; the station's terrain is at its level).
int paved_colliders(std::vector<collision::AABB>& out, glm::vec3 base, float x0, float z0, float x1, float z1, float h0, float h1, float deep) {
    if (std::abs(h1 - h0) > 1e-3f || x1 - x0 < 0.5f || z1 - z0 < 0.5f) return 0;
    const int nx = int(std::ceil((x1 - x0) / 32.0f)), nz = int(std::ceil((z1 - z0) / 32.0f));
    for (int j = 0; j < nz; ++j)
        for (int i = 0; i < nx; ++i) {
            const float ax = x0 + (x1 - x0) * float(i) / float(nx), bx = x0 + (x1 - x0) * float(i + 1) / float(nx);
            const float az = z0 + (z1 - z0) * float(j) / float(nz), bz = z0 + (z1 - z0) * float(j + 1) / float(nz);
            out.push_back({ base + glm::vec3(ax, deep, az), base + glm::vec3(bx, h0, bz) });
        }
    return nx * nz;
}
namespace {

struct Mat {
    const char* name;
    int tex;                 // albedo / normal slot; -1 = painted, -2 = bare steel (cube_surface_helpers.glsl)
    glm::vec3 tint;
    float tile;              // metres per texture repeat
    glm::vec3 emissive;
    bool full_emissive;
};
// Slots: 5 = Tiles130, 23 = hull steel, 24 = concrete; 25..29 = the pavilion's (weathering
// steel, oak boards, polished concrete, board-marked concrete, woven fabric).
const Mat kMats[] = {
    { "hull",        23, { 1.18f, 1.18f, 1.20f }, 3.6f, {}, false },
    { "dark",        -1, { 0.030f, 0.030f, 0.034f }, 1.0f, {}, false },
    { "vent",        -1, { 0.008f, 0.008f, 0.008f }, 1.0f, {}, false },
    { "fin",         -2, { 0.46f, 0.47f, 0.49f }, 1.0f, {}, false },
    { "engine",      -2, { 0.30f, 0.26f, 0.23f }, 1.0f, {}, false },
    { "engine_in",   -1, { 0.050f, 0.040f, 0.036f }, 1.0f, {}, false },
    { "text",        -1, { 0.020f, 0.020f, 0.022f }, 1.0f, {}, false },
    { "concrete",    24, { 1.00f, 1.00f, 1.00f }, 4.0f, {}, false },
    { "concrete_w",  24, { 0.96f, 0.95f, 0.93f }, 2.0f, {}, false },
    { "steel_plate", -2, { 0.16f, 0.15f, 0.15f }, 1.0f, {}, false },
    { "steel_grey",  -1, { 0.40f, 0.42f, 0.45f }, 1.0f, {}, false },
    { "steel_dark",  -1, { 0.060f, 0.064f, 0.072f }, 1.0f, {}, false },
    { "pipe",        -1, { 0.42f, 0.13f, 0.08f }, 1.0f, {}, false },
    { "white",       -1, { 0.84f, 0.85f, 0.86f }, 1.0f, {}, false },
    { "hazard",      -1, { 0.80f, 0.56f, 0.04f }, 1.0f, {}, false },
    { "paint",       -1, { 0.78f, 0.78f, 0.75f }, 1.0f, {}, false },
    { "lamp",        -1, { 1.0f, 0.96f, 0.86f }, 1.0f, { 3.4f, 3.2f, 2.7f }, true },
    { "lamp_in",     -1, { 1.0f, 0.96f, 0.88f }, 1.0f, { 5.0f, 4.7f, 4.0f }, true },
    { "lamp_red",    -1, { 1.0f, 0.10f, 0.06f }, 1.0f, { 3.4f, 0.22f, 0.14f }, true },
    { "wall_in",     -1, { 0.62f, 0.62f, 0.58f }, 1.0f, { 0.10f, 0.10f, 0.09f }, false },      // (a little of its own light: the room has no window to the sun)
    { "floor",        5, { 0.62f, 0.62f, 0.60f }, 2.0f, { 0.05f, 0.05f, 0.045f }, false },
    { "glass",       -1, { 0.035f, 0.055f, 0.070f }, 1.0f, {}, false },
    { "door",        -1, { 0.16f, 0.22f, 0.20f }, 1.0f, {}, false },
    { "roof",        24, { 0.42f, 0.42f, 0.42f }, 2.0f, {}, false },
    { "console",     -1, { 0.42f, 0.44f, 0.46f }, 1.0f, { 0.06f, 0.065f, 0.07f }, false },
    { "console_top", -1, { 0.06f, 0.06f, 0.07f }, 1.0f, {}, false },
    { "screen",      -1, { 0.10f, 0.60f, 0.35f }, 1.0f, { 0.5f, 2.6f, 1.5f }, true },
    { "button",      -1, { 0.85f, 0.04f, 0.03f }, 1.0f, { 3.6f, 0.10f, 0.06f }, true },
    // The launch site's ground equipment (tools/rocket/pad_kit.py). -24 / -25: a storage vessel's metal jacket and
    // its glossy paint, -21 .. -23 brushed steel (shaders/metal_finish.glsl).
    { "tank_clad",  -24, { 0.74f, 0.75f, 0.76f }, 1.0f, {}, false },
    { "tank_white", -25, { 0.84f, 0.85f, 0.85f }, 1.0f, {}, false },
    // The instruments and fittings (tools/rocket/gse_kit.py; shaders/gse_kit.glsl): -26 the kit's atlas (uv = the place
    // in it), -27 painted steel with chips and run-off (the tint is the paint), -28 zinc-plated fasteners, -29 castings.
    { "gse_kit",    -26, { 1.00f, 1.00f, 1.00f }, 1.0f, {}, false },
    { "gse_p_grey", -27, { 0.36f, 0.39f, 0.41f }, 1.0f, {}, false },
    { "gse_p_blue", -27, { 0.05f, 0.18f, 0.46f }, 1.0f, {}, false },
    { "gse_p_red",  -27, { 0.52f, 0.045f, 0.03f }, 1.0f, {}, false },
    { "gse_p_yel",  -27, { 0.70f, 0.50f, 0.04f }, 1.0f, {}, false },
    { "gse_p_black", -27, { 0.035f, 0.035f, 0.04f }, 1.0f, {}, false },
    { "gse_zinc",   -28, { 0.62f, 0.63f, 0.66f }, 1.0f, {}, false },
    { "gse_cast",   -29, { 0.30f, 0.32f, 0.33f }, 1.0f, {}, false },
    { "gse_brass",   -4, { 0.78f, 0.57f, 0.22f }, 1.0f, {}, false },
    { "gse_rubber",  -1, { 0.022f, 0.022f, 0.024f }, 1.0f, {}, false },
    { "gse_lcd",     -1, { 0.25f, 1.0f, 0.45f }, 1.0f, { 0.5f, 2.4f, 0.9f }, true },
    { "gse_steel",   -5, { 0.40f, 0.42f, 0.44f }, 1.0f, {}, false },
    { "gse_blue",    -1, { 0.04f, 0.17f, 0.50f }, 1.0f, {}, false },
    { "gse_cab",     -1, { 0.58f, 0.60f, 0.58f }, 1.0f, {}, false },
    { "frost",       -1, { 0.90f, 0.93f, 0.96f }, 1.0f, {}, false },
    { "gravel",       0, { 1.05f, 1.02f, 0.98f }, 1.6f, {}, false },
    { "grate",       -5, { 0.16f, 0.17f, 0.18f }, 1.0f, {}, false },
    { "copper",      -2, { 0.78f, 0.42f, 0.24f }, 1.0f, {}, false },
    // The launch operations pavilion (assets/office/office.mesh, tools/office/make_office.py).
    // -3 = glass: see-through (cube.frag), casts no shadow, lets the sun in (rt.cpp).
    { "o_concrete",  28, { 1.12f, 1.10f, 1.07f }, 3.6f, {}, false },
    { "o_joint",     -1, { 0.17f, 0.17f, 0.165f }, 1.0f, {}, false },
    { "o_floor",     27, { 1.02f, 1.02f, 1.03f }, 4.5f, { 0.085f, 0.085f, 0.088f }, false },
    { "o_soffit",    -1, { 0.80f, 0.80f, 0.78f }, 1.0f, { 0.20f, 0.195f, 0.18f }, false },
    { "o_steel",     -1, { 0.045f, 0.047f, 0.052f }, 1.0f, {}, false },
    { "o_metal",     -2, { 0.50f, 0.52f, 0.54f }, 1.0f, {}, false },
    { "o_roof",      -2, { 0.20f, 0.21f, 0.23f }, 1.0f, {}, false },
    { "o_corten",    25, { 0.80f, 0.66f, 0.60f }, 2.8f, {}, false },
    { "o_wall",      48, { 0.766f, 0.754f, 0.719f }, 2.0f, { 0.19f, 0.185f, 0.17f }, false },       // (a little light of its own: a room's walls are never as dark as the sky's share of them)
    { "o_ceiling",   26, { 1.04f, 1.00f, 0.95f }, 2.6f, { 0.30f, 0.245f, 0.17f }, false },
    { "o_wood",      26, { 1.00f, 0.97f, 0.92f }, 2.0f, { 0.07f, 0.055f, 0.036f }, false },
    { "o_glass",     -3, { 0.055f, 0.085f, 0.095f }, 1.0f, {}, false },
    { "o_white",     -1, { 0.84f, 0.84f, 0.82f }, 1.0f, {}, false },
    { "o_black",     -1, { 0.016f, 0.016f, 0.018f }, 1.0f, {}, false },
    { "o_fabric",    29, { 0.26f, 0.44f, 0.52f }, 0.45f, {}, false },
    { "o_orange",    -1, { 0.80f, 0.27f, 0.045f }, 1.0f, {}, false },
    { "o_rug",       29, { 0.95f, 0.88f, 0.80f }, 0.9f, {}, false },
    { "o_soil",      -1, { 0.050f, 0.038f, 0.028f }, 1.0f, {}, false },
    { "o_bark",      -1, { 0.16f, 0.11f, 0.07f }, 1.0f, {}, false },
    { "o_plant",     -1, { 0.075f, 0.23f, 0.060f }, 1.0f, {}, false },
    { "o_plant_d",   -1, { 0.040f, 0.135f, 0.045f }, 1.0f, {}, false },
    { "o_light",     -1, { 1.0f, 0.95f, 0.84f }, 1.0f, { 2.8f, 2.55f, 2.1f }, true },
    { "o_screen",    36, { 1.25f, 1.25f, 1.25f }, 1.0f, { 0.0f, 0.0f, 0.0f }, true },        // (pictures: slot 36, an atlas - cube.frag)
    { "o_screen_b",  -1, { 1.0f, 0.62f, 0.20f }, 1.0f, { 0.95f, 0.50f, 0.10f }, true },
    // The service station (tools/gasstation/make_gasstation.py). Texture slots 37..42.
    { "g_poster",    36, { 0.62f, 0.62f, 0.62f }, 1.0f, { 0.0f, 0.0f, 0.0f }, true },        // (the diner's posters: the lower part of the same atlas, uv = the cell itself, v + 2)
    { "g_brick",     37, { 1.05f, 1.00f, 0.97f }, 1.6f, {}, false },
    { "g_asphalt",   38, { 0.85f, 0.85f, 0.87f }, 3.0f, {}, false },
    { "g_checker",   39, { 1.05f, 1.05f, 1.05f }, 2.4f, { 0.05f, 0.05f, 0.05f }, false },
    { "g_clad",      40, { 1.05f, 1.04f, 1.00f }, 2.0f, {}, false },
    { "g_paver",     41, { 1.00f, 1.00f, 1.00f }, 1.8f, {}, false },
    { "g_subway",    42, { 1.05f, 1.05f, 1.05f }, 1.2f, { 0.10f, 0.10f, 0.10f }, false },
    { "g_kerb",      -1, { 0.40f, 0.40f, 0.385f }, 1.0f, {}, false },     // (2026-12-05: concrete is ~0.40 - at 0.52 the kerb in a car's head lamps burnt out white at night)
    { "g_conc",      -1, { 0.40f, 0.40f, 0.385f }, 1.0f, {}, false },     // (2026-12-05: concrete, ~0.40)
    { "g_line",      -1, { 0.82f, 0.82f, 0.80f }, 1.0f, {}, false },
    { "g_steel",     -1, { 0.050f, 0.052f, 0.058f }, 1.0f, {}, false },
    { "g_metal",     -2, { 0.52f, 0.54f, 0.56f }, 1.0f, {}, false },
    { "g_chrome",    -2, { 0.82f, 0.83f, 0.85f }, 1.0f, {}, false },
    { "g_brushed",  -21, { 0.60f, 0.61f, 0.62f }, 1.0f, {}, false },       // brushed stainless steel: the brush along the piece on level faces (uv v), level on upright ones
    { "g_brushed_u", -22, { 0.60f, 0.61f, 0.62f }, 1.0f, {}, false },      // ... along uv u everywhere
    { "g_brushed_c", -23, { 0.62f, 0.63f, 0.64f }, 1.0f, {}, false },      // ... turned: circles on level faces (uv from the centre)
    { "g_roof",      -2, { 0.22f, 0.23f, 0.25f }, 1.0f, {}, false },
    { "g_white",     -1, { 0.86f, 0.86f, 0.84f }, 1.0f, {}, false },
    { "g_black",     -1, { 0.018f, 0.018f, 0.020f }, 1.0f, {}, false },
    { "g_red",       -1, { 0.62f, 0.035f, 0.030f }, 1.0f, {}, false },
    { "g_yellow",    -1, { 0.86f, 0.62f, 0.03f }, 1.0f, {}, false },
    { "g_wall",      48, { 0.86f, 0.85f, 0.81f }, 2.0f, { 0.20f, 0.195f, 0.18f }, false },
    { "g_ceiling",   48, { 0.17f, 0.18f, 0.20f }, 2.0f, { 0.035f, 0.036f, 0.04f }, false },      // (a dark painted deck with the services under it: make_gasstation.py services())
    { "g_door",      -1, { 0.16f, 0.20f, 0.24f }, 1.0f, {}, false },
    { "g_table",     -1, { 0.78f, 0.76f, 0.70f }, 1.0f, { 0.04f, 0.04f, 0.035f }, false },
    { "g_seat",      50, { 0.92f, 0.07f, 0.06f }, 0.5f, { 0.035f, 0.003f, 0.003f }, false },
    { "g_wood",      26, { 0.95f, 0.90f, 0.82f }, 1.6f, {}, false },
    { "g_soil",      -1, { 0.050f, 0.038f, 0.028f }, 1.0f, {}, false },
    { "g_plant",     -1, { 0.075f, 0.23f, 0.060f }, 1.0f, {}, false },
    { "g_plant_d",   -1, { 0.040f, 0.135f, 0.045f }, 1.0f, {}, false },
    { "g_bun",       -1, { 0.62f, 0.40f, 0.16f }, 1.0f, {}, false },
    { "g_glass",     -3, { 0.055f, 0.085f, 0.095f }, 1.0f, {}, false },
    // The tower's (tools/tower/make_tower.py). g_t_window is -7: a pane whose room is drawn by the shader
    // (cube.frag interior_window: the room behind every window, from the pane's uv = bay, floor).
    { "g_t_window",  -7, { 0.10f, 0.14f, 0.17f }, 1.0f, {}, false },
    { "g_t_spandrel", -2, { 0.060f, 0.075f, 0.095f }, 1.0f, {}, false },
    { "g_t_frame",   -2, { 0.26f, 0.21f, 0.15f }, 1.0f, {}, false },
    { "g_t_brass",   -2, { 0.95f, 0.70f, 0.28f }, 1.0f, {}, false },
    { "g_t_marble",  27, { 1.30f, 1.26f, 1.18f }, 3.2f, { 0.07f, 0.068f, 0.062f }, false },
    { "g_t_stone",   27, { 0.26f, 0.25f, 0.24f }, 2.4f, { 0.012f, 0.012f, 0.012f }, false },
    { "g_t_onyx",    -1, { 1.0f, 0.62f, 0.28f }, 1.0f, { 1.5f, 0.86f, 0.36f }, true },
    { "g_t_crown",   -1, { 1.0f, 0.92f, 0.78f }, 1.0f, { 2.2f, 2.0f, 1.6f }, true },
    { "g_t_rug",     29, { 0.30f, 0.07f, 0.06f }, 1.2f, { 0.012f, 0.003f, 0.003f }, false },
    { "g_t_leather", -1, { 0.085f, 0.050f, 0.030f }, 1.0f, { 0.006f, 0.004f, 0.002f }, false },
    { "g_glass_t",   -3, { 0.012f, 0.020f, 0.024f }, 1.0f, {}, false },     // tinted (privacy) glass: the bus's (glass_shade)
    { "g_p_red",     -1, { 0.66f, 0.05f, 0.04f }, 1.0f, { 0.02f, 0.0f, 0.0f }, false },
    { "g_p_yellow",  -1, { 0.88f, 0.70f, 0.06f }, 1.0f, { 0.02f, 0.016f, 0.0f }, false },
    { "g_p_blue",    -1, { 0.05f, 0.18f, 0.58f }, 1.0f, { 0.0f, 0.004f, 0.016f }, false },
    { "g_p_green",   -1, { 0.06f, 0.42f, 0.12f }, 1.0f, { 0.0f, 0.01f, 0.002f }, false },
    { "g_p_orange",  -1, { 0.86f, 0.32f, 0.04f }, 1.0f, { 0.02f, 0.008f, 0.0f }, false },
    { "g_p_purple",  -1, { 0.34f, 0.10f, 0.46f }, 1.0f, { 0.008f, 0.002f, 0.012f }, false },
    { "g_p_brown",   -1, { 0.20f, 0.10f, 0.045f }, 1.0f, {}, false },
    { "g_light",     -1, { 1.0f, 0.97f, 0.90f }, 1.0f, { 2.6f, 2.5f, 2.25f }, true },
    { "g_fridge",    -1, { 0.92f, 0.95f, 1.0f }, 1.0f, { 0.55f, 0.60f, 0.66f }, false },
    { "g_light_c",   -1, { 0.9f, 0.97f, 1.0f }, 1.0f, { 1.9f, 2.1f, 2.3f }, true },
    { "g_lcd",       -1, { 0.5f, 0.8f, 1.0f }, 1.0f, { 0.28f, 0.55f, 0.75f }, true },
    { "g_neon_r",    -1, { 1.0f, 0.12f, 0.08f }, 1.0f, { 3.2f, 0.22f, 0.12f }, true },
    { "g_neon_w",    -1, { 1.0f, 0.98f, 0.94f }, 1.0f, { 2.4f, 2.35f, 2.2f }, true },
    { "g_neon_b",    -1, { 0.2f, 0.5f, 1.0f }, 1.0f, { 0.25f, 0.9f, 3.0f }, true },
    { "g_neon_g",    -1, { 0.2f, 1.0f, 0.3f }, 1.0f, { 0.2f, 2.6f, 0.4f }, true },
    { "g_neon_y",    -1, { 1.0f, 0.85f, 0.2f }, 1.0f, { 2.8f, 2.1f, 0.2f }, true },
    // (the station's fine detail, tools/gasstation/make_station_detail.py: a diner's colours, printed paper, a pink tube)
    { "g_c_cream",   -1, { 0.88f, 0.80f, 0.62f }, 1.0f, {}, false },
    { "g_c_teal",    -1, { 0.07f, 0.36f, 0.37f }, 1.0f, {}, false },
    { "g_c_mint",    -1, { 0.46f, 0.74f, 0.64f }, 1.0f, {}, false },
    { "g_c_pink",    -1, { 0.84f, 0.33f, 0.44f }, 1.0f, {}, false },
    { "g_c_navy",    -1, { 0.025f, 0.05f, 0.17f }, 1.0f, {}, false },
    { "g_c_grey",    -1, { 0.28f, 0.29f, 0.31f }, 1.0f, {}, false },
    { "g_c_paper",   -1, { 0.90f, 0.89f, 0.84f }, 1.0f, { 0.03f, 0.03f, 0.028f }, false },
    { "g_neon_p",    -1, { 1.0f, 0.25f, 0.65f }, 1.0f, { 3.0f, 0.30f, 1.5f }, true },
    // traffic lights (tools/signal/make_signal.py): the dark lens, and the three lit ones
    { "g_sign_b",    -1, { 0.03f, 0.16f, 0.62f }, 1.0f, { 0.03f, 0.14f, 0.55f }, true },      // (a lit sign: the parking sign's blue, its white letter)
    { "g_sign_w",    -1, { 0.95f, 0.95f, 0.95f }, 1.0f, { 0.85f, 0.85f, 0.85f }, true },
    { "g_scan",      -1, { 0.10f, 0.85f, 1.0f }, 1.0f, { 0.25f, 3.2f, 4.4f }, true },       // (the airbase's scanner: its light)
    { "g_sig_off",   -1, { 0.035f, 0.035f, 0.04f }, 1.0f, {}, false },
    { "g_sig_r",     -1, { 1.0f, 0.10f, 0.06f }, 1.0f, { 5.0f, 0.22f, 0.10f }, true },
    { "g_sig_y",     -1, { 1.0f, 0.70f, 0.10f }, 1.0f, { 4.6f, 2.9f, 0.20f }, true },
    { "g_sig_g",     -1, { 0.10f, 1.0f, 0.55f }, 1.0f, { 0.25f, 4.6f, 2.2f }, true },
};
const Mat* find_mat(const std::string& n) {
    for (const auto& m : kMats) if (n == m.name) return &m;
    return nullptr;
}
// Dresses a loaded group: material, uv tile, and its place in the world.
void dress(game::LevelMesh& m, const std::string& group, glm::vec3 base) {
    // (a group is a material, or `<zone>.<material>`; a zone d<metres>_<name> is fine detail, drawn within that distance)
    const size_t dot = group.find('.');
    const std::string name = dot == std::string::npos ? group : group.substr(dot + 1);
    const Mat* mt = find_mat(name);
    if (dot != std::string::npos && group.size() > 2 && group[0] == 'd' && group[1] >= '0' && group[1] <= '9') m.show_m = float(std::atof(group.c_str() + 1));
    static const Mat kDefault{ "", -1, { 0.5f, 0.5f, 0.5f }, 1.0f, {}, false };
    if (!mt) mt = &kDefault;
    m.tex_albedo = m.tex_normal = mt->tex;
    m.tint = mt->tint; m.fallback = mt->tex >= 0 ? mt->tint * 0.5f : mt->tint;
    m.emissive = mt->emissive; m.full_emissive = mt->full_emissive;
    if (name == "lamp_red") m.point_lamp = 0.4f;          // (the obstruction lights: fx.cpp draws their glow sprites - castle_mesh.cpp)
    m.lit_by_day = mt->full_emissive && (name.rfind("o_", 0) == 0 || name.rfind("g_", 0) == 0);       // (the pavilion's and the station's screens, signs and room lights)
    m.relief = 0.0f;
    m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
    for (auto& v : m.verts) {
        v.p += base; v.u /= mt->tile; v.v /= mt->tile;
        m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p);
    }
}
}  // namespace
// (signals.cpp: a part of a model that is not loaded here)
void dress_group(game::LevelMesh& m, const std::string& name) { dress(m, name, glm::vec3(0.0f)); }
// A model's paving at a road join goes under the ground's road (engine/road_joins.h fit_weight).
void fit_at_joins(game::LevelMesh& m, float water_level, int octaves) { road_joins::fit_mesh(m, water_level, octaves); }
namespace {
const char* phase_name(int p) {
    switch (p) {
        case RocketSim::Ascent:  return "ASCENT";
        case RocketSim::Coast:   return "ORBIT";
        case RocketSim::Deorbit: return "DEORBIT BURN";
        case RocketSim::Entry:   return "ENTRY";
        case RocketSim::Landing: return "LANDING BURN";
        case RocketSim::Landed:  return "LANDED";
        case RocketSim::Crashed: return "LOST";
        default:                 return "ON THE PAD";
    }
}
float hash1(float n) { return glm::fract(std::sin(n * 127.1f) * 43758.5453f); }
}  // namespace

// ------------------------------------------------------------------ the site
// One small stone house (assets/rocket/house.mesh: the launch site's control house; the
// second site's cottages - sites.cpp), its floor's underside at `hp`: mesh parts + colliders.
void VulkanEngine::place_house(game::Level& lv, glm::vec3 hp) {
    (&lv == &world_ ? shelters_ : site_shelters_).push_back({ glm::vec2(hp.x - 3.9f, hp.z - 3.4f), glm::vec2(hp.x + 3.9f, hp.z + 3.4f), hp.y + kHouseFloor + 3.25f });
    auto col = [&](glm::vec3 base, glm::vec3 lo, glm::vec3 hi) { lv.aabbs.push_back({ base + lo, base + hi }); };
    auto house = game::load_mesh_groups("assets/rocket/house.mesh");
    for (auto& g : house) { dress(g.mesh, g.name, hp); lv.meshes.push_back(std::move(g.mesh)); }
    const float F = kHouseFloor, W = F + 3.0f;
    col(hp, { -3.8f, -3.0f, -3.3f }, { 3.8f, F, 3.3f });                                 // plinth + floor
    col(hp, { -3.5f, F, -3.0f }, { -3.2f, W, 3.0f });                                    // west wall
    col(hp, { 3.2f, F, -3.0f }, { 3.5f, W, 3.0f });                                      // east wall (window)
    col(hp, { -3.5f, F, -3.0f }, { 3.5f, W, -2.7f });                                    // north wall
    col(hp, { -3.5f, F, 2.7f }, { -2.5f, W, 3.0f });                                     // south wall, either side of the door
    col(hp, { -1.5f, F, 2.7f }, { 3.5f, W, 3.0f });
    col(hp, { -2.5f, F + 2.1f, 2.7f }, { -1.5f, W, 3.0f });
    col(hp, { -4.0f, W, -3.5f }, { 4.0f, W + 0.34f, 3.5f });                             // roof
    col(hp, { 2.05f, F, -2.2f }, { 3.2f, F + 0.96f, 2.2f });                             // console
    col(hp, { -3.2f, F, -2.7f }, { -2.1f, F + 1.9f, -2.15f });                           // locker
    col(hp, { -2.8f, -1.5f, 3.0f }, { -1.2f, F - 0.02f, 3.9f });                         // steps
    col(hp, { -2.8f, -1.5f, 3.9f }, { -1.2f, F - 0.17f, 4.6f });

}

// The control house's way in (2026-11-27, "the little house is in the grass. make a walk path to
// it. and a concrete slab."): a concrete slab before the door's steps, flush with the ground, and
// a worn gravel path from it curving out to the pad's apron - the nearest paving - ending in a
// step up onto the apron's edge. Both follow the ground (the same 9-octave height the grass bake
// stands on) a few centimetres over it; the grass is cut out under them (home_grass_cuts_, read
// by the near-field bake: veg_stream.cpp) and nothing else needs to know. `hp`: place_house's.
void VulkanEngine::place_house_path(glm::vec3 hp) {
    static const bool off = std::getenv("VIBE_NO_HOUSE_PATH") != nullptr;
    if (off) return;
    const float wl = rt_.water_level;
    // (VIBE_HOUSE_PATH_LIFT=<m>: all of it that much higher - a test aid, to see it from afar)
    static const float lift = [] { const char* e = std::getenv("VIBE_HOUSE_PATH_LIFT"); return e ? float(std::atof(e)) : 0.0f; }();
    // (the ground as DRAWN: all its octaves, as sample_terrain_height takes it beyond the home tile -
    //  the 9-octave height the grass bake uses lay up to a hand under it here, and buried it)
    const int oct = std::clamp(rt_.terrain_raymarch_octaves, 4, 24);
    // (and with its close relief - stones and rills a hand high, terrain.cpp raymarch_ground_relief, as
    //  the shader draws them: laid on the bare formula the path and slab were buried)
    auto ground = [&](float x, float z) { const float h = world_ground_height(x, z, wl, oct); return h + std::max(0.0f, raymarch_ground_relief(x, z, h, wl)) + lift; };
    auto mesh = [](int tex, glm::vec3 tint) {
        game::LevelMesh m;
        m.tex_albedo = m.tex_normal = tex;
        m.tint = tint; m.fallback = tint * 0.3f;
        m.relief = 0.0f;
        return m;
    };
    auto vert = [](game::LevelMesh& m, glm::vec3 p, glm::vec3 n, float tile) {
        const glm::vec2 uv = std::abs(n.y) > 0.6f ? glm::vec2(p.x, p.z) : std::abs(n.x) > 0.6f ? glm::vec2(p.z, p.y) : glm::vec2(p.x, p.y);
        m.verts.push_back({ p, n, uv.x / tile, uv.y / tile });
    };
    auto quad = [&](game::LevelMesh& m, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, float tile) {
        glm::vec3 n = glm::cross(b - a, d - a);
        n = glm::length(n) > 1e-9f ? glm::normalize(n) : glm::vec3(0.0f, 1.0f, 0.0f);
        const uint32_t i0 = uint32_t(m.verts.size());
        for (const glm::vec3& p : { a, b, c, d }) vert(m, p, n, tile);
        m.idx.insert(m.idx.end(), { i0, i0 + 1, i0 + 2, i0, i0 + 2, i0 + 3 });
    };
    // a level block: top at `top`, sides down to `bot` (no bottom)
    auto block = [&](game::LevelMesh& m, glm::vec2 lo, glm::vec2 hi, float top, float bot, float tile) {
        quad(m, { lo.x, top, lo.y }, { lo.x, top, hi.y }, { hi.x, top, hi.y }, { hi.x, top, lo.y }, tile);
        quad(m, { lo.x, bot, hi.y }, { hi.x, bot, hi.y }, { hi.x, top, hi.y }, { lo.x, top, hi.y }, tile);
        quad(m, { hi.x, bot, lo.y }, { lo.x, bot, lo.y }, { lo.x, top, lo.y }, { hi.x, top, lo.y }, tile);
        quad(m, { hi.x, bot, hi.y }, { hi.x, bot, lo.y }, { hi.x, top, lo.y }, { hi.x, top, hi.y }, tile);
        quad(m, { lo.x, bot, lo.y }, { lo.x, bot, hi.y }, { lo.x, top, hi.y }, { lo.x, top, lo.y }, tile);
    };
    auto finish = [&](game::LevelMesh& m) {
        if (m.idx.empty()) return;
        m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
        for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
        world_.meshes.push_back(std::move(m));
    };

    // -- the slab: before the steps (house-local x -2.8 .. -1.2, out to z 4.6), 2.8 x 1.9 m --
    game::LevelMesh conc = mesh(kTexConcrete, glm::vec3(0.92f, 0.91f, 0.88f));
    const glm::vec2 s0(hp.x - 3.4f, hp.z + 4.6f), s1(hp.x - 0.6f, hp.z + 6.5f);
    float gmax = -1e9f, gmin = 1e9f;
    for (float fx = s0.x; fx <= s1.x + 1e-3f; fx += 0.2f) for (float fz = s0.y; fz <= s1.y + 1e-3f; fz += 0.2f) { const float g = ground(fx, fz); gmax = std::max(gmax, g); gmin = std::min(gmin, g); }
    const float slab_top = gmax + 0.03f;           // (over the highest of the ground's close relief under it)
    block(conc, s0, s1, slab_top, gmin - 0.3f, 1.6f);
    home_grass_cuts_.push_back(glm::vec4(s0.x - 0.2f, s0.y - 0.1f, s1.x + 0.2f, s1.y + 0.25f));

    // -- the path: a quadratic curve from the slab's front edge to the apron's west edge --
    const float apron_x = kLaunchSiteX - 70.0f, apron_top = kLaunchSiteH + 0.35f;
    const glm::vec2 A(hp.x - 2.0f, s1.y - 0.05f);
    const glm::vec2 E(apron_x - 0.75f, kLaunchSiteZ - 1.5f);
    const glm::vec2 C(A.x + 2.5f, E.y + 1.5f);                   // (out from the door first, then round toward the pad)
    game::LevelMesh grit = mesh(kTexGravel, glm::vec3(0.82f, 0.76f, 0.66f));
    auto at = [&](float t) { const float u = 1.0f - t; return u * u * A + 2.0f * u * t * C + t * t * E; };
    float len = 0.0f;
    for (int i = 1; i <= 64; ++i) len += glm::distance(at(float(i - 1) / 64.0f), at(float(i) / 64.0f));
    const int n = std::max(8, int(len / 0.4f));
    // (a low bed of grit: 7 cm over the ground along its crown, its edges sloping 18 cm out to
    //  4 cm under it - the ground's close relief, stones and rills a hand high, stands up through
    //  anything laid flat on it)
    constexpr float kCrown = 0.07f, kEdge = 0.18f;
    uint32_t prev = 0;
    for (int i = 0; i <= n; ++i) {
        const float t = float(i) / float(n);
        const glm::vec2 p = at(t);
        const glm::vec2 d = glm::normalize(at(std::min(t + 0.01f, 1.0f)) - at(std::max(t - 0.01f, 0.0f)));
        const glm::vec2 side(-d.y, d.x);
        // worn: about 1.1 m wide, wider where it bends and at the ends, the edges ragged
        const float s = float(i) * 0.4f;
        const float w = 0.55f + 0.08f * std::sin(s * 0.9f + 1.3f) + 0.05f * std::sin(s * 2.7f) + 0.12f * (1.0f - std::min(1.0f, std::min(t, 1.0f - t) * 8.0f));
        const float jl = 0.06f * std::sin(s * 5.3f + 0.7f), jr = 0.06f * std::sin(s * 4.1f + 2.1f);
        const glm::vec2 l = p + side * (w + jl), r = p - side * (w + jr);
        const glm::vec2 lo = l + side * kEdge, ro = r - side * kEdge;
        const uint32_t il = uint32_t(grit.verts.size());
        vert(grit, glm::vec3(lo.x, ground(lo.x, lo.y) - 0.04f, lo.y), glm::vec3(0.0f, 1.0f, 0.0f), 2.0f);
        vert(grit, glm::vec3(l.x, ground(l.x, l.y) + kCrown, l.y), glm::vec3(0.0f, 1.0f, 0.0f), 2.0f);
        vert(grit, glm::vec3(r.x, ground(r.x, r.y) + kCrown, r.y), glm::vec3(0.0f, 1.0f, 0.0f), 2.0f);
        vert(grit, glm::vec3(ro.x, ground(ro.x, ro.y) - 0.04f, ro.y), glm::vec3(0.0f, 1.0f, 0.0f), 2.0f);
        if (i > 0) {
            // (front faces up: cross(b - a, c - a) along the normal, as append_church wants it)
            auto tri = [&](uint32_t i0, uint32_t i1, uint32_t i2) {
                const glm::vec3 a = grit.verts[i0].p, b = grit.verts[i1].p, c = grit.verts[i2].p;
                if (glm::cross(b - a, c - a).y < 0.0f) std::swap(i1, i2);
                grit.idx.insert(grit.idx.end(), { i0, i1, i2 });
            };
            for (uint32_t k = 0; k < 3; ++k) {
                tri(prev + k, prev + k + 1, il + k + 1);
                tri(prev + k, il + k + 1, il + k);
            }
        }
        prev = il;
        if (i % 2 == 0) {
            const float h = w + kEdge + 0.2f;
            home_grass_cuts_.push_back(glm::vec4(p.x - h, p.y - h, p.x + h, p.y + h));
        }
    }
    // a step up onto the apron where the path meets it (and a walker's box for it)
    const float step_top = 0.5f * (ground(E.x, E.y) + apron_top);
    const glm::vec2 st0(E.x - 0.05f, E.y - 0.85f), st1(apron_x + 0.02f, E.y + 0.85f);
    block(conc, st0, st1, step_top, ground(E.x, E.y) - 0.3f, 1.6f);
    world_.aabbs.push_back({ glm::vec3(st0.x, ground(E.x, E.y) - 0.3f, st0.y), glm::vec3(st1.x, step_top, st1.y) });
    home_grass_cuts_.push_back(glm::vec4(st0.x - 0.2f, st0.y - 0.2f, st1.x + 0.2f, st1.y + 0.2f));
    log::infof("[house] path from the door (%.1f, %.1f) to the apron (%.1f, %.1f): %.1f m, %d pieces; slab top %.2f, ground %.2f .. %.2f (9 octaves at the door: %.2f)",
               A.x, A.y, E.x, E.y, len, n, slab_top, gmin, gmax, world_ground_height(A.x, A.y, wl, 9));
    finish(conc);
    finish(grit);
}

void VulkanEngine::place_launch_site() {
    const glm::vec3 pad(kLaunchSiteX, kLaunchSiteH, kLaunchSiteZ);
    auto site = game::load_mesh_groups("assets/rocket/site.mesh");
    if (site.empty()) { log::warnf("[rocket] assets/rocket/site.mesh missing - no launch site"); return; }
    for (auto& g : site) { dress(g.mesh, g.name, pad); world_.meshes.push_back(std::move(g.mesh)); }
    auto col = [&](glm::vec3 base, glm::vec3 lo, glm::vec3 hi) { world_.aabbs.push_back({ base + lo, base + hi }); };
    // (file space is Blender's x, z, -y: the tower stands at z = -14.5)
    col(pad, { -70.0f, -2.5f, -70.0f }, { 70.0f, 0.35f, 70.0f });                       // apron
    for (int k = 0; k < 6; ++k) {                                                       // mount legs
        const float a = 6.2831853f * (float(k) + 0.5f) / 6.0f;
        const glm::vec3 c(7.8f * std::cos(a), 0.0f, -7.8f * std::sin(a));
        col(pad, c + glm::vec3(-1.6f, 0.0f, -1.6f), c + glm::vec3(1.6f, kMountTop - 3.6f, 1.6f));
    }
    for (int k = 0; k < 12; ++k) {                                                      // the table (a ring)
        const float a = 6.2831853f * float(k) / 12.0f;
        const glm::vec3 c(7.3f * std::cos(a), 0.0f, 7.3f * std::sin(a));
        col(pad, c + glm::vec3(-2.1f, kMountTop - 3.6f, -2.1f), c + glm::vec3(2.1f, kMountTop, 2.1f));
    }
    col(pad, { -5.0f, 0.0f, -19.5f }, { 5.0f, 108.6f, -9.5f });                          // tower
    // (the tank farm, the pipe rack, the deflector, cabinets, hydrants: written by tools/rocket/pad_kit.py)
    if (std::ifstream cf("assets/rocket/site.col"); cf) {
        std::string line; int boxes = 0;
        while (std::getline(cf, line)) {
            glm::vec3 a, b;
            if (std::sscanf(line.c_str(), "box %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) { col(pad, a, b); ++boxes; }
        }
        log::infof("[rocket] site.col: %d colliders", boxes);
    } else log::warnf("[rocket] assets/rocket/site.col missing - the ground equipment is not solid (blender -b --python tools/rocket/make_rocket.py)");
    for (float sx : { -1.0f, 1.0f }) for (float sz : { -1.0f, 1.0f })
        col(pad, { sx * 63.0f - 1.0f, 0.0f, sz * 63.0f - 1.0f }, { sx * 63.0f + 1.0f, 34.0f, sz * 63.0f + 1.0f });

    // The control house: west of the pad, on the pad's own level ground (the terrace is flat to
    // 100 m from the pad's centre; the apron ends at 70), its window to the rocket. (It stood
    // 156 m out, on the slope: one corner on the ground, the rest in the air.)
    glm::vec3 hp(kLaunchSiteX - 88.0f, kLaunchSiteH - 0.03f, kLaunchSiteZ - 14.0f);
    // The site's lights (kind, position, direction: tools/rocket/make_rocket.py writes them).
    pad_lights_.clear();
    if (std::ifstream lf("assets/rocket/site.lights"); lf) {
        std::string kind; float x, y, z, dx, dy, dz;
        while (lf >> kind >> x >> y >> z >> dx >> dy >> dz) {
            PadLight L;
            L.kind = kind == "flood" ? 0 : kind == "flash" ? 2 : kind == "work" ? 3 : 1;      // (work: a bulkhead lamp over a vessel's instruments - pad_kit.py)
            L.pos = pad + glm::vec3(x, y, z);
            L.dir = glm::dot(glm::vec3(dx, dy, dz), glm::vec3(dx, dy, dz)) > 1e-6f ? glm::normalize(glm::vec3(dx, dy, dz)) : glm::vec3(0.0f, -1.0f, 0.0f);
            pad_lights_.push_back(L);
        }
    }
    place_house(world_, hp);
    place_house_path(hp);

    place_office();
    place_houses();
    place_gasstation();
    place_beach();                       // (Shoreside's beach and its bar: places/beach.cpp)
    place_packages();                    // (the place packages: their models into the level's meshes, their sidecars - places/place_packages.cpp)
    stdet_init();                        // (the station's fine detail and music: its zones, colliders, where the jukebox stands - station_detail.cpp)
    place_parking();
    place_bridges();
    place_castle_parking();
    airfield_init();                     // (the airfield north of the river: its roofs, pads, colliders - its model is streamed: airfield.cpp)
    quarry_init();                       // (the sandstone quarry west of the castle: what its behaviour needs of the package `quarry` - quarry.cpp)
    power_init();                        // (the nuclear power station on the north coast and the power lines: colliders, lights, the lines' towers as numbers - its model is streamed: power_station.cpp, power_lines.cpp)
    works_init();                        // (the road works depot by the interchange: the teams' bays and gate from the package `works_depot` - works_depot.cpp)
    place_race_track();                  // (the dirt race track: its walls, boards, gantry, paddock - streamed as the level's meshes - and its ground's finer shape: places/race_track.cpp)

    launch_pad_ = pad;
    // A field of yellow flowers round the site: on the level terrace, from the apron out.
    flower_fields_.clear();
    flower_fields_.push_back(glm::vec4(pad.x, pad.z, 205.0f, 30.0f));
    launch_house_ = hp;
    launch_button_ = hp + kButton;
    launch_site_placed_ = true;
    rocket_.sim.reset(RocketSim::kPlanetR + double(pad.y) + double(kMountTop));
    log::infof("[rocket] launch site at (%.0f, %.1f, %.0f), control house at (%.0f, %.1f, %.0f)",
               pad.x, pad.y, pad.z, hp.x, hp.y, hp.z);
}

// The launch operations pavilion: the office north of the pad, its glass front to the rocket.
// Modelled in Blender (tools/office/make_office.py -> assets/office/): office.mesh, one group
// per material, and office.col - what the player bumps into and where its lights hang.
// The shelters within `reach` of the eye, nearest first, at most max_n.
void VulkanEngine::shelters_near(glm::vec3 eye, float reach, std::vector<Shelter>& out, size_t max_n) const {
    out.clear();
    std::vector<std::pair<float, const Shelter*>> order;
    auto take = [&](const std::vector<Shelter>& list) {
        for (const Shelter& s : list) {
            const glm::vec2 c = glm::clamp(glm::vec2(eye.x, eye.z), s.lo, s.hi);
            const float d = glm::distance(c, glm::vec2(eye.x, eye.z));
            if (d < reach) order.push_back({ d, &s });
        }
    };
    if (globe::current().home) take(shelters_);
    if (site_here()) take(site_shelters_);
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (size_t i = 0; i < order.size() && i < max_n; ++i) out.push_back(*order[i].second);
}

// The car park east of the pavilion, between it and the highway: an asphalt slab level with
// the pad's apron (which it joins), marked bays, a kerb, lamp posts, and a ramp down to the road.
void VulkanEngine::place_parking() {
    const float T = kLaunchSiteH + 0.35f;                     // (the apron's top)
    const float X0 = kLaunchSiteX + 26.0f, X1 = kLaunchSiteX + 70.0f, Z0 = kLaunchSiteZ - 106.0f, Z1 = kLaunchSiteZ - 70.0f;
    struct B { game::LevelMesh m; };
    auto start = [](int tex, glm::vec3 tint, glm::vec4 emissive = glm::vec4(0.0f)) {
        game::LevelMesh m;
        m.tex_albedo = m.tex_normal = tex;
        m.tint = tint; m.fallback = tex >= 0 ? tint * 0.25f : tint;
        m.relief = 0.0f;
        m.emissive = glm::vec3(emissive); m.full_emissive = emissive.a > 0.5f;
        return m;
    };
    auto quad = [](game::LevelMesh& m, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, float tile) {
        const glm::vec3 n = glm::normalize(glm::cross(b - a, d - a));
        const uint32_t i0 = uint32_t(m.verts.size());
        for (const glm::vec3& p : { a, b, c, d }) {
            // (texture by the metre: across the larger two of the normal's planes)
            const glm::vec2 uv = std::abs(n.y) > 0.6f ? glm::vec2(p.x, p.z) : std::abs(n.x) > 0.6f ? glm::vec2(p.z, p.y) : glm::vec2(p.x, p.y);
            m.verts.push_back({ p, n, uv.x / tile, uv.y / tile });
        }
        m.idx.insert(m.idx.end(), { i0, i0 + 1, i0 + 2, i0, i0 + 2, i0 + 3 });
    };
    auto box = [&](game::LevelMesh& m, glm::vec3 lo, glm::vec3 hi, float tile, bool bottom = false) {
        quad(m, { lo.x, hi.y, lo.z }, { lo.x, hi.y, hi.z }, { hi.x, hi.y, hi.z }, { hi.x, hi.y, lo.z }, tile);       // top
        quad(m, { lo.x, lo.y, hi.z }, { hi.x, lo.y, hi.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z }, tile);       // +z
        quad(m, { hi.x, lo.y, lo.z }, { lo.x, lo.y, lo.z }, { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, tile);       // -z
        quad(m, { hi.x, lo.y, hi.z }, { hi.x, lo.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, tile);       // +x
        quad(m, { lo.x, lo.y, lo.z }, { lo.x, lo.y, hi.z }, { lo.x, hi.y, hi.z }, { lo.x, hi.y, lo.z }, tile);       // -x
        if (bottom) quad(m, { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, lo.y, hi.z }, { lo.x, lo.y, hi.z }, tile);
    };
    auto finish = [&](game::LevelMesh& m) {
        if (m.idx.empty()) return;
        m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
        for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
        world_.meshes.push_back(std::move(m));
    };
    game::LevelMesh asphalt = start(kTexAsphalt, glm::vec3(0.92f));
    // (the access road and its mouth are one paving with the coast road: road_tone.h - the car park's slab is its own)
    game::LevelMesh road = start(kTexAsphalt, kRoadMeshTint);
    game::LevelMesh paint = start(-1, glm::vec3(0.80f, 0.80f, 0.77f));
    game::LevelMesh kerb = start(24, glm::vec3(1.0f));
    game::LevelMesh steel = start(-5, glm::vec3(0.30f, 0.31f, 0.33f));
    game::LevelMesh lamp = start(-1, glm::vec3(1.0f, 0.96f, 0.86f), glm::vec4(2.6f, 2.4f, 2.0f, 1.0f));

    // -- the slab --
    box(asphalt, { X0, T - 2.8f, Z0 }, { X1, T, Z1 }, 3.0f);
    world_.aabbs.push_back({ glm::vec3(X0, T - 2.8f, Z0), glm::vec3(X1, T, Z1) });
    home_grass_cuts_.push_back(glm::vec4(X0 - 0.6f, Z0 - 0.6f, X1 + 0.6f, Z1 + 0.6f));
    drive_pads_.push_back({ X0, Z0, X1, Z1, T, T });
    // (the apron itself, and no grass on any of it - its corners stood outside the round cut)
    drive_pads_.push_back({ kLaunchSiteX - 70.0f, kLaunchSiteZ - 70.0f, kLaunchSiteX + 70.0f, kLaunchSiteZ + 70.0f, T, T });
    home_grass_cuts_.push_back(glm::vec4(kLaunchSiteX - 71.5f, kLaunchSiteZ - 71.5f, kLaunchSiteX + 71.5f, kLaunchSiteZ + 71.5f));      // (and its gravel skirt, 1.7 m wide: pad_kit.py)

    // -- THE ACCESS ROAD (2026-12-02, the owner: "move it 100 m into the land, so we can have a proper entrance with
    //    guarding"): from the east aisle to the coast road's edge, 120 m of asphalt on the level ground - a slab
    //    as the car park is, falling the 30 cm to the road over its whole length. On it the gate
    //    (tools/signal/make_gate.py: a portal, two booths, raised barriers, flank walls) with its guards
    //    (assets/rocket/gate.nav, npc_world.cpp), and a fence round the pad, the office and the car park. --
    const float az0 = Z0 + 6.4f, az1 = Z0 + 13.6f;               // the north aisle
    const float azc = 0.5f * (az0 + az1);
    game::LevelMesh fence = start(-5, glm::vec3(0.20f, 0.22f, 0.24f));
    {
        float d = 0.0f, h = kLaunchSiteH, s = 0.0f;
        float road_x = X1 + 14.0f;
        // (the road's nearer edge at the aisle's latitude: walk east until the centre line is 5.4 m off)
        for (float x = X1; x < X1 + 220.0f; x += 0.5f)
            if (highway::nearest(x, azc, 40.0f, d, h, s) && d < 5.4f) { road_x = x; break; }
        const float rh = highway::ground(world_ground_height(road_x, azc, rt_.water_level, 9), road_x, azc) + 0.03f;
        // (it lies ON the ground all the way: 2 m pieces, each end at least 12 cm over the ground round it - a straight
        //  fall from the car park to the road went under the road's verge, which is not level)
        // (the ground AS IT IS DRAWN from close by: all its octaves and the close relief on top - with 9 octaves
        //  alone the field's lumps came up through the asphalt before the gate, seen from within 20 m)
        auto drawn = [&](float x, float z) {
            const float gh = world_ground_height(x, z, rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24));
            return gh + std::max(0.0f, raymarch_ground_relief(x, z, gh, rt_.water_level));
        };
        std::vector<glm::vec2> prof;                               // (x, top)
        for (float x = X1; x < road_x - 1.0f; x += 2.0f) {
            const float lin = glm::mix(T, rh, (x - X1) / std::max(road_x - X1, 0.5f));
            float g = -1e9f;
            for (float dx : { -1.0f, -0.5f, 0.0f, 0.5f, 1.0f }) for (float z = az0; z <= az1 + 0.01f; z += 0.6f) g = std::max(g, drawn(x + dx, z));
            prof.push_back({ x, x == X1 ? T : std::max(lin, g + 0.12f) });
        }
        prof.push_back({ road_x, rh });
        auto top_at = [&](float x) {
            for (size_t i = 1; i < prof.size(); ++i)
                if (x <= prof[i].x) return glm::mix(prof[i - 1].y, prof[i].y, std::clamp((x - prof[i - 1].x) / std::max(prof[i].x - prof[i - 1].x, 1e-3f), 0.0f, 1.0f));
            return prof.back().y;
        };
        for (size_t i = 1; i < prof.size(); ++i) {
            const float xa = prof[i - 1].x, xb = prof[i].x, ya = prof[i - 1].y, yb = prof[i].y;
            quad(road, { xa, ya, az0 }, { xa, ya, az1 }, { xb, yb, az1 }, { xb, yb, az0 }, 3.0f);
            quad(road, { xa, ya - 2.8f, az1 }, { xb, yb - 2.8f, az1 }, { xb, yb, az1 }, { xa, ya, az1 }, 3.0f);
            quad(road, { xb, yb - 2.8f, az0 }, { xa, ya - 2.8f, az0 }, { xa, ya, az0 }, { xb, yb, az0 }, 3.0f);
            drive_pads_.push_back({ xa, az0, xb, az1, ya, yb });
            // (a walker's floor on it)
            world_.aabbs.push_back({ glm::vec3(xa, std::min(ya, yb) - 2.8f, az0), glm::vec3(xb, 0.5f * (ya + yb), az1) });
        }
        home_grass_cuts_.push_back(glm::vec4(X1 - 0.5f, az0 - 0.6f, road_x + 0.5f, az1 + 0.6f));
        // its middle line (dashes), an edge line each side
        for (float x = X1 + 2.0f; x + 3.0f < road_x - 2.0f; x += 9.0f)
            quad(paint, { x, top_at(x) + 0.012f, azc - 0.06f }, { x, top_at(x) + 0.012f, azc + 0.06f }, { x + 3.0f, top_at(x + 3.0f) + 0.012f, azc + 0.06f }, { x + 3.0f, top_at(x + 3.0f) + 0.012f, azc - 0.06f }, 1.0f);
        // THE MOUTH on the coast road (the owner: "make sure all exits are nice"): the corners rounded (6 m), the
        // edge lines round them, give-way dashes across the lane that leaves. The coast road's edge is found row
        // by row - it does not cross the access road square.
        {
            const float R = 6.0f;
            auto edge_x = [&](float z) {
                float dd = 0.0f, hh = 0.0f, ss = 0.0f;
                for (float x = road_x - 4.0f; x < road_x + 6.0f; x += 0.1f)
                    if (highway::nearest(x, z, 40.0f, dd, hh, ss) && dd < 5.4f) return x;
                return road_x;
            };
            auto top = [&](float x, float z) { return std::max(top_at(std::min(x, road_x)), drawn(x, z) + 0.05f); };
            auto up = [&](game::LevelMesh& m, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, float tile) {
                if (glm::cross(b - a, d - a).y < 0.0f) quad(m, a, d, c, b, tile); else quad(m, a, b, c, d, tile);
            };
            // (0.9 m ON the coast road's asphalt: its drawn edge is ragged, and verge showed between the two)
            // (2026-12-04: the coast road has a MOUTH here now - engine/highway.cpp, Junction kTagLaunch: the ground
            //  draws the junction's paving and breaks the edge line, so the mesh ends a hand short of the coast
            //  road's edge instead of lying on it - a sheet on the road the ground draws reads as a patch with a lip)
            bool has_mouth = false;
            for (const highway::Junction& J : highway::junctions()) has_mouth = has_mouth || (J.on && J.kind == highway::Junction::kMouth && J.tag == highway::Junction::kTagLaunch);
            const float lap = has_mouth ? -0.10f : 0.9f;
            for (int i = 0; i < 12; ++i) {
                const float za = glm::mix(az0, az1, float(i) / 12.0f), zb = glm::mix(az0, az1, float(i + 1) / 12.0f);
                const float ea = edge_x(za) + lap, eb = edge_x(zb) + lap;
                up(road, { road_x - 0.05f, top(road_x, za), za }, { road_x - 0.05f, top(road_x, zb), zb }, { eb, top(eb, zb), zb }, { ea, top(ea, za), za }, 3.0f);
            }
            for (float sd : { -1.0f, 1.0f }) {                      // north, south
                const float ze = sd < 0.0f ? az0 : az1;             // the access road's edge
                const float xe = edge_x(ze + sd * R);
                const glm::vec2 C(xe - R, ze + sd * R);
                auto arc = [&](float a, float r) { return glm::vec2(C.x + r * std::sin(a), C.y - sd * r * std::cos(a)); };
                const int n = 12;
                for (int i = 0; i < n; ++i) {
                    const float a0 = 1.5708f * float(i) / float(n), a1 = 1.5708f * float(i + 1) / float(n);
                    const glm::vec2 p0 = arc(a0, R), p1 = arc(a1, R);
                    const float e0 = std::max(edge_x(p0.y), p0.x) + lap, e1 = std::max(edge_x(p1.y), p1.x) + lap;
                    up(road, { p0.x, top(p0.x, p0.y), p0.y }, { p1.x, top(p1.x, p1.y), p1.y }, { e1, top(e1, p1.y), p1.y }, { e0, top(e0, p0.y), p0.y }, 3.0f);
                    // (its rim down into the ground)
                    quad(road, { p0.x, top(p0.x, p0.y) - 0.6f, p0.y }, { p1.x, top(p1.x, p1.y) - 0.6f, p1.y }, { p1.x, top(p1.x, p1.y), p1.y }, { p0.x, top(p0.x, p0.y), p0.y }, 3.0f);
                    quad(road, { p1.x, top(p1.x, p1.y) - 0.6f, p1.y }, { p0.x, top(p0.x, p0.y) - 0.6f, p0.y }, { p0.x, top(p0.x, p0.y), p0.y }, { p1.x, top(p1.x, p1.y), p1.y }, 3.0f);
                    // the edge line round the corner
                    const glm::vec2 q0 = arc(a0, R + 0.25f), q1 = arc(a1, R + 0.25f), r0 = arc(a0, R + 0.37f), r1 = arc(a1, R + 0.37f);
                    if (i < n - 3)       // (it ends 20 degrees short of the coast road: its tip lay on the rim over the verge)
                       
                        up(paint, { q0.x, top(q0.x, q0.y) + 0.012f, q0.y }, { q1.x, top(q1.x, q1.y) + 0.012f, q1.y }, { r1.x, top(r1.x, r1.y) + 0.012f, r1.y }, { r0.x, top(r0.x, r0.y) + 0.012f, r0.y }, 1.0f);
                }
                home_grass_cuts_.push_back(glm::vec4(C.x - 0.4f, std::min(ze, C.y) - 0.4f, xe + 1.0f, std::max(ze, C.y) + 0.4f));
                // the straight edge line, as far as the corner begins
                const float z = sd < 0.0f ? az0 + 0.25f : az1 - 0.37f;
                quad(paint, { X1, T + 0.012f, z }, { X1, T + 0.012f, z + 0.12f }, { C.x, top_at(C.x) + 0.012f, z + 0.12f }, { C.x, top_at(C.x) + 0.012f, z }, 1.0f);
            }
            // give way: broad dashes across the lane that leaves (the south one), 1.2 m short of the coast road
            for (float z = azc + 0.35f; z + 0.6f < az1 - 0.3f; z += 0.9f)
                quad(paint, { road_x - 1.7f, top_at(road_x - 1.7f) + 0.012f, z }, { road_x - 1.7f, top_at(road_x - 1.7f) + 0.012f, z + 0.6f }, { road_x - 1.2f, top_at(road_x - 1.2f) + 0.012f, z + 0.6f }, { road_x - 1.2f, top_at(road_x - 1.2f) + 0.012f, z }, 1.0f);
        }
        // THE GATE: 50 m from the car park (70 m and more of road before it: a queue never reaches the coast road)
        const float gx = X1 + 50.0f;
        launch_gate_ = glm::vec3(gx, top_at(gx), azc);
        {
            auto gate = game::load_mesh_groups("assets/signal/gate_site.mesh");
            if (gate.empty()) log::warnf("[parking] assets/signal/gate_site.mesh missing - no gate (blender -b --python tools/signal/make_gate.py)");
            for (auto& g : gate) { dress(g.mesh, g.name, launch_gate_); world_.meshes.push_back(std::move(g.mesh)); }
            // (solid: the flank walls, the portal's columns, the booths, the barriers' housings - make_gate.py's numbers;
            //  the model's +Y is north: game z = gate z - Y)
            auto solid = [&](float x0, float y0, float x1, float y1, float hh) {
                world_.aabbs.push_back({ glm::vec3(gx + x0, launch_gate_.y - 0.6f, azc - std::max(y0, y1)), glm::vec3(gx + x1, launch_gate_.y + hh, azc - std::min(y0, y1)) });
            };
            if (!gate.empty()) for (float sd : { 1.0f, -1.0f }) {
                solid(0.3f, sd * 4.3f, 0.85f, sd * 14.6f, 1.1f);
                solid(8.7f, sd * 4.35f, 9.3f, sd * 4.95f, 5.0f);
                solid(4.9f, sd * 3.95f, 7.3f, sd * 5.65f, 2.5f);
                solid(3.68f, sd * 3.63f, 4.12f, sd * 4.07f, 1.1f);
            }
            home_grass_cuts_.push_back(glm::vec4(gx - 0.5f, azc - 15.0f, gx + 9.8f, azc + 15.0f));
        }
        // THE FENCE: from the gate's walls round the pad, the office and the car park (the houses stand outside
        // it: their lane has a gap in the north side). Posts 3 m apart on the ground as it lies, three rails,
        // bars between. One solid box a side.
        {
            const float fx0 = kLaunchSiteX - 108.0f, fx1 = gx + 0.55f, fz0 = Z0 - 3.0f, fz1 = kLaunchSiteZ + 100.0f, fh = 2.3f;
            auto gy = [&](float x, float z) { return world_ground_height(x, z, rt_.water_level, 9); };
            auto run = [&](glm::vec2 a, glm::vec2 b) {
                const float len = glm::distance(a, b);
                if (len < 0.5f) return;
                const int n = std::max(1, int(std::round(len / 3.0f)));
                const bool along_x = std::abs(b.x - a.x) > std::abs(b.y - a.y);
                float lo = 1e9f, hi = -1e9f;
                for (int i = 0; i <= n; ++i) {
                    const glm::vec2 p = glm::mix(a, b, float(i) / float(n));
                    const float y = gy(p.x, p.y);
                    lo = std::min(lo, y); hi = std::max(hi, y);
                    box(fence, { p.x - 0.05f, y - 0.4f, p.y - 0.05f }, { p.x + 0.05f, y + fh + 0.12f, p.y + 0.05f }, 1.0f);
                    if (i == n) break;
                    const glm::vec2 q = glm::mix(a, b, float(i + 1) / float(n));
                    const float y1 = 0.5f * (y + gy(q.x, q.y));
                    const glm::vec2 mn = glm::min(p, q), mx = glm::max(p, q);
                    for (float rz : { 0.25f, 1.25f, fh })
                        box(fence, along_x ? glm::vec3(mn.x, y1 + rz - 0.03f, mn.y - 0.02f) : glm::vec3(mn.x - 0.02f, y1 + rz - 0.03f, mn.y),
                                   along_x ? glm::vec3(mx.x, y1 + rz + 0.03f, mx.y + 0.02f) : glm::vec3(mx.x + 0.02f, y1 + rz + 0.03f, mx.y), 1.0f, true);
                    for (int k = 1; k < 6; ++k) {
                        const glm::vec2 c = glm::mix(p, q, float(k) / 6.0f);
                        box(fence, { c.x - 0.012f, y1 + 0.25f, c.y - 0.012f }, { c.x + 0.012f, y1 + fh + 0.1f, c.y + 0.012f }, 1.0f);
                    }
                }
                const glm::vec2 mn = glm::min(a, b), mx = glm::max(a, b);
                world_.aabbs.push_back({ glm::vec3(mn.x - 0.05f, lo - 0.4f, mn.y - 0.05f), glm::vec3(mx.x + 0.05f, hi + fh, mx.y + 0.05f) });
            };
            const float hx0 = kLaunchSiteX + 25.0f, hx1 = kLaunchSiteX + 33.0f;      // the houses' lane into the car park (make_houses.py: x 27 .. 31)
            run({ fx1, azc - 14.6f }, { fx1, fz0 });                               // east, north of the gate
            run({ fx1, azc + 14.6f }, { fx1, fz1 });                               //       south of it
            // (the owner, 2026-12-02: "the fence should also go around the 4 buildings" - the north side steps out
            //  round the houses' plot, assets/world/home.places `houses` and 5 m; their lane is inside now)
            (void)hx0; (void)hx1;
            const float nx0 = kLaunchSiteX - 45.0f, nx1 = kLaunchSiteX + 58.0f, nz = kLaunchSiteZ - 162.0f;      // (the row stands askew: its east house reaches x +50)
            run({ fx1, fz0 }, { nx1, fz0 });                                       // north, east of the houses
            run({ nx1, fz0 }, { nx1, nz });                                        // round them: east,
            run({ nx1, nz }, { nx0, nz });                                         //   north,
            run({ nx0, nz }, { nx0, fz0 });                                        //   west
            run({ nx0, fz0 }, { fx0, fz0 });                                       // north, west of the houses
            run({ fx0, fz0 }, { fx0, fz1 });                                       // west
            run({ fx0, fz1 }, { fx1, fz1 });                                       // south
        }
        log::infof("[parking] the car park at (%.0f..%.0f, %.0f..%.0f), its road meets the coast road at x %.1f (%.2f m), the gate at x %.0f", X0, X1, Z0, Z1, road_x, rh, gx);
    }

    // -- bays: a row along the north edge, a double row in the middle; aisles between --
    const float bay_w = 2.7f, bay_d = 5.3f, ln = 0.12f, py = T + 0.012f;
    const int   n_bays = int((X1 - X0 - 5.0f) / bay_w);
    const float bx0 = 0.5f * (X0 + X1) - 0.5f * float(n_bays) * bay_w;
    struct Row { float z0; float yaw; };
    const Row rows[3] = { { Z0 + 0.9f, 0.0f }, { Z0 + 13.6f, 3.14159265f }, { Z0 + 13.6f + bay_d, 0.0f } };
    for (int r = 0; r < 3; ++r) {
        const float z0 = rows[r].z0, z1 = z0 + bay_d;
        for (int k = 0; k <= n_bays; ++k) {
            const float x = bx0 + float(k) * bay_w;
            box(paint, { x - 0.5f * ln, T, z0 }, { x + 0.5f * ln, py, z1 }, 1.0f);
        }
        for (int k = 0; k < n_bays; ++k)
            parking_bays_.push_back(glm::vec4(bx0 + (float(k) + 0.5f) * bay_w, T, 0.5f * (z0 + z1), rows[r].yaw));
    }
    box(paint, { bx0, T, rows[1].z0 + bay_d - 0.5f * ln }, { bx0 + float(n_bays) * bay_w, py, rows[1].z0 + bay_d + 0.5f * ln }, 1.0f);       // between the two middle rows
    box(paint, { bx0, T, rows[0].z0 - 0.5f * ln }, { bx0 + float(n_bays) * bay_w, py, rows[0].z0 + 0.5f * ln }, 1.0f);                         // the north row's head
    // -- the kerb: north and west whole, east but for the way out --
    const float kw = 0.22f, kh = 0.13f;
    box(kerb, { X0, T, Z0 }, { X1, T + kh, Z0 + kw }, 4.0f);
    box(kerb, { X0, T, Z0 }, { X0 + kw, T + kh, Z1 }, 4.0f);
    box(kerb, { X1 - kw, T, Z0 }, { X1, T + kh, az0 }, 4.0f);
    box(kerb, { X1 - kw, T, az1 }, { X1, T + kh, Z1 - 6.0f }, 4.0f);
    // -- lamp posts on the middle rows' line and the north edge --
    for (const glm::vec2& lp : { glm::vec2(X0 + 9.0f, rows[1].z0 + bay_d), glm::vec2(X1 - 9.0f, rows[1].z0 + bay_d), glm::vec2(0.5f * (X0 + X1), Z0 + 0.5f) }) {
        box(steel, { lp.x - 0.07f, T, lp.y - 0.07f }, { lp.x + 0.07f, T + 6.6f, lp.y + 0.07f }, 1.0f);
        box(steel, { lp.x - 0.9f, T + 6.5f, lp.y - 0.10f }, { lp.x + 0.9f, T + 6.62f, lp.y + 0.10f }, 1.0f, true);
        for (float sx : { -0.62f, 0.62f }) {
            box(lamp, { lp.x + sx - 0.24f, T + 6.44f, lp.y - 0.09f }, { lp.x + sx + 0.24f, T + 6.5f, lp.y + 0.09f }, 1.0f, true);
        }
        lamp_lights_.push_back(glm::vec3(lp.x, T + 6.2f, lp.y));
        world_.aabbs.push_back({ glm::vec3(lp.x - 0.1f, T, lp.y - 0.1f), glm::vec3(lp.x + 0.1f, T + 6.6f, lp.y + 0.1f) });
    }
    finish(asphalt);
    for (game::LevelMesh* fm : { &road, &paint }) fit_at_joins(*fm, rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24));      // (the access road's end at the coast road: under the ground's road)
    finish(road); finish(paint); finish(kerb); finish(steel); finish(lamp); finish(fence);
}

// The car park at the castle lane's end (terrain.h kCastlePark; its terrace: world.cpp): 26 x
// 22 m of asphalt on the knoll east of the stone bridge's far end - a row of bays along each
// long side, the aisle between, a kerb all round but for the gate in the north side where the
// lane comes in, two lamps.
void VulkanEngine::place_castle_parking() {
    glm::vec3 le, ld;
    if (!highway::lane_end(le, ld)) return;
    const float X0 = kCastlePark[0], Z0 = kCastlePark[1], X1 = kCastlePark[2], Z1 = kCastlePark[3];
    const float T = le.y + 0.03f;                              // (the terrace lies 45 cm under this: world.cpp)
    auto start = [](int tex, glm::vec3 tint, glm::vec4 emissive = glm::vec4(0.0f)) {
        game::LevelMesh m;
        m.tex_albedo = m.tex_normal = tex;
        m.tint = tint; m.fallback = tex >= 0 ? tint * 0.25f : tint;
        m.relief = 0.0f;
        m.emissive = glm::vec3(emissive); m.full_emissive = emissive.a > 0.5f;
        return m;
    };
    auto quad = [](game::LevelMesh& m, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, float tile) {
        const glm::vec3 n = glm::normalize(glm::cross(b - a, d - a));
        const uint32_t i0 = uint32_t(m.verts.size());
        for (const glm::vec3& p : { a, b, c, d }) {
            const glm::vec2 uv = std::abs(n.y) > 0.6f ? glm::vec2(p.x, p.z) : std::abs(n.x) > 0.6f ? glm::vec2(p.z, p.y) : glm::vec2(p.x, p.y);
            m.verts.push_back({ p, n, uv.x / tile, uv.y / tile });
        }
        m.idx.insert(m.idx.end(), { i0, i0 + 1, i0 + 2, i0, i0 + 2, i0 + 3 });
    };
    auto box = [&](game::LevelMesh& m, glm::vec3 lo, glm::vec3 hi, float tile, bool bottom = false) {
        quad(m, { lo.x, hi.y, lo.z }, { lo.x, hi.y, hi.z }, { hi.x, hi.y, hi.z }, { hi.x, hi.y, lo.z }, tile);
        quad(m, { lo.x, lo.y, hi.z }, { hi.x, lo.y, hi.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z }, tile);
        quad(m, { hi.x, lo.y, lo.z }, { lo.x, lo.y, lo.z }, { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, tile);
        quad(m, { hi.x, lo.y, hi.z }, { hi.x, lo.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, tile);
        quad(m, { lo.x, lo.y, lo.z }, { lo.x, lo.y, hi.z }, { lo.x, hi.y, hi.z }, { lo.x, hi.y, lo.z }, tile);
        if (bottom) quad(m, { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, lo.y, hi.z }, { lo.x, lo.y, hi.z }, tile);
    };
    auto finish = [&](game::LevelMesh& m) {
        if (m.idx.empty()) return;
        m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
        for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
        world_.meshes.push_back(std::move(m));
    };
    game::LevelMesh asphalt = start(kTexAsphalt, glm::vec3(0.92f));
    game::LevelMesh paint = start(-1, glm::vec3(0.80f, 0.80f, 0.77f));
    game::LevelMesh kerb = start(24, glm::vec3(1.0f));
    game::LevelMesh steel = start(-5, glm::vec3(0.30f, 0.31f, 0.33f));
    game::LevelMesh lamp = start(-1, glm::vec3(1.0f, 0.96f, 0.86f), glm::vec4(2.6f, 2.4f, 2.0f, 1.0f));
    game::LevelMesh sign = start(-1, glm::vec3(0.04f, 0.16f, 0.55f));

    // -- the slab. Where the lane comes in (the east side) the GROUND draws the road on to the slab's edge, widening
    //    into it with a bell mouth (highway.h kEnd + end_mouth_out, kLaneMouthR), and the slab's edge dives under it
    //    (fit_at_joins below) - one surface, no lip. (Before 2026-12-10: a 3 m box of mesh asphalt as wide as the gate
    //    lay over the lane's round end.) --
    const int lane = highway::road_line("castle_lane");
    const float hw = highway::kPaved * (lane >= 0 ? highway::line_width(lane) : 0.364f), R = highway::kLaneMouthR;
    const float gz0 = le.z - (hw + R), gz1 = le.z + (hw + R);  // the gate: the mouth's width at the slab's edge
    box(asphalt, { X0, T - 3.0f, Z0 }, { X1, T, Z1 }, 3.0f);
    world_.aabbs.push_back({ glm::vec3(X0, T - 3.0f, Z0), glm::vec3(X1, T - 0.06f, Z1) });       // (its top under the ground's: nothing to walk into at its edge)
    home_grass_cuts_.push_back(glm::vec4(X0 - 0.8f, Z0 - 0.8f, X1 + 3.5f, Z1 + 0.8f));
    drive_pads_.push_back({ X0, Z0, X1, Z1, T, T });
    // -- bays: a row along each long side (north and south), nose to the kerb; the aisle between --
    const float bay_w = 2.7f, bay_d = 5.2f, ln = 0.12f, py = T + 0.03f;
    {
        const int n = int((X1 - X0 - 1.0f) / bay_w);
        const float bx0 = 0.5f * (X0 + X1) - 0.5f * float(n) * bay_w;
        for (int row = 0; row < 2; ++row) {
            const float z0 = row ? Z1 - 0.5f - bay_d : Z0 + 0.5f, z1 = z0 + bay_d, head = row ? z1 : z0;
            for (int k = 0; k <= n; ++k) box(paint, { bx0 + float(k) * bay_w - 0.5f * ln, T, z0 }, { bx0 + float(k) * bay_w + 0.5f * ln, py, z1 }, 1.0f);
            box(paint, { bx0, T, head - 0.5f * ln }, { bx0 + float(n) * bay_w, py, head + 0.5f * ln }, 1.0f);
        }
    }
    // -- the kerb: all round, open at the gate --
    const float kw = 0.24f, kh = 0.14f;
    auto kerb_run = [&](glm::vec3 lo, glm::vec3 hi) {
        box(kerb, lo, hi, 4.0f);
        world_.aabbs.push_back({ lo, hi });
    };
    kerb_run({ X0 - kw, T - 0.4f, Z1 }, { X1 + kw, T + kh, Z1 + kw });
    kerb_run({ X0 - kw, T - 0.4f, Z0 - kw }, { X1 + kw, T + kh, Z0 });
    kerb_run({ X0 - kw, T - 0.4f, Z0 }, { X0, T + kh, Z1 });
    kerb_run({ X1, T - 0.4f, Z0 }, { X1 + kw, T + kh, gz0 });
    kerb_run({ X1, T - 0.4f, gz1 }, { X1 + kw, T + kh, Z1 });
    // -- the bell mouth's kerbs: the east kerb turns out of the gate along each quarter circle (centre R east of the
    //    slab's edge, hw + R to the side of the lane's axis) and runs down to nothing where the road's own edge begins
    //    (the lane has a verge, no kerb). Its inner face is the paving's edge (end_mouth_out = 0). --
    {
        const float yb = le.y - 0.35f;
        constexpr int kSeg = 10;
        for (int side = -1; side <= 1; side += 2) {
            const glm::vec2 c(X1 + R, le.z + float(side) * (hw + R));            // (x, z) of the arc's centre
            for (int k = 0; k < kSeg; ++k) {
                // phi 0: at the road's edge (x = X1 + R, |v| = hw); phi pi/2: at the slab's edge (x = X1, |v| = hw + R)
                const float p0 = 1.5707963f * float(k) / float(kSeg), p1 = 1.5707963f * float(k + 1) / float(kSeg);
                auto at = [&](float ph, float rad) { return glm::vec2(c.x - rad * std::sin(ph), c.y - float(side) * rad * std::cos(ph)); };
                auto rise = [&](float ph) { const float t = std::clamp(ph / 0.6f, 0.0f, 1.0f); return le.y + 0.005f + (T + kh - le.y - 0.005f) * t * t * (3.0f - 2.0f * t); };
                const glm::vec2 i0 = at(p0, R), i1 = at(p1, R), o0 = at(p0, R - kw), o1 = at(p1, R - kw);
                const float t0 = rise(p0), t1 = rise(p1);
                const glm::vec3 I0(i0.x, t0, i0.y), I1(i1.x, t1, i1.y), O0(o0.x, t0, o0.y), O1(o1.x, t1, o1.y);
                const glm::vec3 Ib0(i0.x, yb, i0.y), Ib1(i1.x, yb, i1.y), Ob0(o0.x, yb, o0.y), Ob1(o1.x, yb, o1.y);
                // (wound so that each face looks out: the top up, the inner face to the paving, the outer one away)
                if (side < 0) { quad(kerb, I0, O0, O1, I1, 4.0f); quad(kerb, Ib0, I0, I1, Ib1, 4.0f); quad(kerb, Ob1, O1, O0, Ob0, 4.0f); }
                else          { quad(kerb, I1, O1, O0, I0, 4.0f); quad(kerb, Ib1, I1, I0, Ib0, 4.0f); quad(kerb, Ob0, O0, O1, Ob1, 4.0f); }
                if (std::max(t0, t1) > le.y + 0.06f) world_.aabbs.push_back({ glm::min(glm::min(Ob0, Ib1), glm::min(Ob1, Ib0)), glm::max(glm::max(I0, I1), glm::max(O0, O1)) });
            }
        }
    }
    // -- two lamps on the south side, and a "P" board by the gate --
    for (const glm::vec2& lp : { glm::vec2(X0 + 6.5f, Z1 + 0.12f), glm::vec2(X1 - 6.5f, Z1 + 0.12f) }) {
        box(steel, { lp.x - 0.07f, T, lp.y - 0.07f }, { lp.x + 0.07f, T + 6.0f, lp.y + 0.07f }, 1.0f);
        box(steel, { lp.x - 0.09f, T + 5.9f, lp.y - 1.3f }, { lp.x + 0.09f, T + 6.0f, lp.y + 0.07f }, 1.0f, true);
        box(lamp, { lp.x - 0.20f, T + 5.84f, lp.y - 1.3f }, { lp.x + 0.20f, T + 5.9f, lp.y - 0.7f }, 1.0f, true);
        lamp_lights_.push_back(glm::vec3(lp.x, T + 5.6f, lp.y - 1.0f));
        world_.aabbs.push_back({ glm::vec3(lp.x - 0.1f, T, lp.y - 0.1f), glm::vec3(lp.x + 0.1f, T + 6.0f, lp.y + 0.1f) });
    }
    {   // (the board faces east, toward who comes up the lane: +z is on the reader's right)
        const float sx = X1 + 0.5f, sz = gz1 + 1.0f;
        box(steel, { sx - 0.04f, T, sz - 0.04f }, { sx + 0.04f, T + 2.6f, sz + 0.04f }, 1.0f);
        box(sign, { sx + 0.04f, T + 1.9f, sz - 0.35f }, { sx + 0.06f, T + 2.6f, sz + 0.35f }, 1.0f, true);
        box(paint, { sx + 0.06f, T + 2.0f, sz + 0.08f }, { sx + 0.075f, T + 2.5f, sz + 0.16f }, 1.0f, true);
        box(paint, { sx + 0.06f, T + 2.42f, sz - 0.14f }, { sx + 0.075f, T + 2.5f, sz + 0.08f }, 1.0f, true);
        box(paint, { sx + 0.06f, T + 2.22f, sz - 0.14f }, { sx + 0.075f, T + 2.30f, sz + 0.08f }, 1.0f, true);
        box(paint, { sx + 0.06f, T + 2.22f, sz - 0.16f }, { sx + 0.075f, T + 2.5f, sz - 0.08f }, 1.0f, true);
        world_.aabbs.push_back({ glm::vec3(sx - 0.08f, T, sz - 0.08f), glm::vec3(sx + 0.08f, T + 2.6f, sz + 0.08f) });
    }
    fit_at_joins(asphalt, rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24));      // (the slab's edge under the ground's road: road_joins "castle_gate")
    finish(asphalt); finish(paint); finish(kerb); finish(steel); finish(lamp); finish(sign);
    log::infof("[lane] the castle car park: %.0f x %.0f m at %.2f m, its gate at z %.1f", X1 - X0, Z1 - Z0, T, le.z);
}

void VulkanEngine::place_office() {

    auto groups = game::load_mesh_groups("assets/office/office.mesh");
    if (groups.empty()) { log::warnf("[office] assets/office/office.mesh missing - no office (blender -b --python tools/office/make_office.py)"); return; }
    // On the launch terrace (level within 100 m of the pad): 86 m north of the pad's centre,
    // clear of the apron (70 m) and of the tower.
    const glm::vec3 base = places::home().origin("office", glm::vec3(kLaunchSiteX, kLaunchSiteH, kLaunchSiteZ - 86.0f));       // (assets/world/home.places)
    size_t tris = 0;
    for (auto& g : groups) { tris += g.mesh.idx.size() / 3; dress(g.mesh, g.name, base); fit_at_joins(g.mesh, rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24)); light_static_from_mesh(g.mesh, g.name); world_.meshes.push_back(std::move(g.mesh)); }      // (its glazing's light at night: lights.cpp)
    int boxes = 0, lights = 0;
    if (FILE* fp = std::fopen("assets/office/office.col", "r")) {
        char line[160];
        while (std::fgets(line, sizeof(line), fp)) {
            glm::vec3 a, b;
            if (std::sscanf(line, "box %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) {
                world_.aabbs.push_back({ base + glm::min(a, b), base + glm::max(a, b) });
                ++boxes;
            } else if (std::sscanf(line, "light %f %f %f", &a.x, &a.y, &a.z) == 3) {
                lamp_lights_.push_back(base + a);
                office_lights_.push_back(base + a);
                ++lights;
            } else garden_line(line, base);      // (planters, pots: garden_world.cpp)
        }
        std::fclose(fp);
    }
    // Roofed: the hall and the concrete core (not the terrace under the slatted canopy).
    shelters_.push_back({ glm::vec2(base.x - 18.25f, base.z - 7.25f), glm::vec2(base.x + 19.4f, base.z + 7.2f), base.y + 9.3f });
    // No grass through its floor or its terrace (the near ground's bake: veg_stream.cpp).
    home_grass_cuts_.push_back(glm::vec4(base.x - 19.7f, base.z - 7.8f, base.x + 20.8f, base.z + 16.3f));      // (to the apron: the forecourt)
    office_pos_ = base;
    log::infof("[office] the pavilion at (%.0f, %.1f, %.0f): %zu mesh parts, %zu tris, %d colliders, %d lights",
               base.x, base.y, base.z, groups.size(), tris, boxes, lights);
}

// The service station on the coast highway, 300 m north of the launch pad (the model, its
// colliders, lights, roofs and grass-free rectangles all come from tools/gasstation/
// make_gasstation.py; its terrace is in the landscape formula: terrain.h kStation*).
// THE SENIOR OFFICERS' HOUSES (2026-11-29; tools/houses/make_houses.py): four villas in echelon on
// the launch terrace, north of the pavilion and of the car park, each looking east to the sea,
// each with its carport and drive; a lane along their south side joins the car park. The model's
// origin is (kLaunchSiteX, kLaunchSiteH, kLaunchSiteZ - 132) = (1500, 36, 698). Its materials
// are the pavilion's and the station's (kMats o_* / g_*): no new ones.
void VulkanEngine::place_houses() {
    auto groups = game::load_mesh_groups("assets/houses/houses.mesh");
    if (groups.empty()) { log::warnf("[houses] assets/houses/houses.mesh missing - no officers' houses (blender -b --python tools/houses/make_houses.py)"); return; }
    const glm::vec3 base = places::home().origin("houses", glm::vec3(kLaunchSiteX, kLaunchSiteH, kLaunchSiteZ - 132.0f));      // (assets/world/home.places)
    size_t tris = 0;
    for (auto& g : groups) { tris += g.mesh.idx.size() / 3; dress(g.mesh, g.name, base); world_.meshes.push_back(std::move(g.mesh)); }
    int boxes = 0, lights = 0, roofs = 0;
    if (FILE* fp = std::fopen("assets/houses/houses.col", "r")) {
        char line[160];
        while (std::fgets(line, sizeof(line), fp)) {
            glm::vec3 a, b; float top = 0.0f;
            if (std::sscanf(line, "box %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) {
                world_.aabbs.push_back({ base + glm::min(a, b), base + glm::max(a, b) });
                ++boxes;
            } else if (float k = 1.0f; std::sscanf(line, "lightin %f %f %f %f", &a.x, &a.y, &a.z, &k) >= 3) {
                room_lights_.push_back(glm::vec4(base + a, k));      // (a room's ceiling lamp: lit day and night - descriptors.cpp, with the airfield's)
                ++lights;
            } else if (std::sscanf(line, "light %f %f %f", &a.x, &a.y, &a.z) == 3) {
                lamp_lights_.push_back(base + a);
                ++lights;
            } else if (std::sscanf(line, "shelter %f %f %f %f %f", &a.x, &a.z, &b.x, &b.z, &top) == 5) {
                shelters_.push_back({ glm::vec2(base.x + a.x, base.z + a.z), glm::vec2(base.x + b.x, base.z + b.z), base.y + top, 3.0f });
                ++roofs;
            } else if (std::sscanf(line, "nograss %f %f %f %f", &a.x, &a.z, &b.x, &b.z) == 4) {
                home_grass_cuts_.push_back(glm::vec4(base.x + a.x, base.z + a.z, base.x + b.x, base.z + b.z));
            } else if (float h0 = 0.0f, h1 = 0.0f; std::sscanf(line, "pad %f %f %f %f %f %f", &a.x, &a.z, &b.x, &b.z, &h0, &h1) == 6) {
                drive_pads_.push_back({ base.x + a.x, base.z + a.z, base.x + b.x, base.z + b.z, base.y + h0, base.y + h1 });
                boxes += paved_colliders(world_.aabbs, base, a.x, a.z, b.x, b.z, h0, h1, -0.7f);      // (the drives are solid: paved_colliders)
            } else garden_line(line, base);      // (planters, pots, hedges: garden_world.cpp)
        }
        std::fclose(fp);
    }
    log::infof("[houses] the officers' houses at (%.0f, %.1f, %.0f): %zu mesh parts, %zu tris, %d colliders, %d lights, %d roofs",
               base.x, base.y, base.z, groups.size(), tris, boxes, lights, roofs);
}

// THE SHUTTLE BUS AND ITS STOPS (2026-11-29; tools/bus/make_bus.py; the NPC world drives it and
// lays out the stops: npc.cpp "THE BUS"). Mesh parts with a transform of their own, as the
// aircraft's: one set a bus, one a stop, placed every frame from the NPC world's views.
void VulkanEngine::bus_place(const std::vector<npc::View>& views, float dt) {
    constexpr int kBusWheels = 4;          // (BusLive has room for six: the first bus had twin rear wheels)
    constexpr float kBusAxle = 3.8f, kBusTrack = 1.04f;      // (tools/bus/make_bus.py AXLE; the wheels' middles from the centre line)
    if (!bus_tried_) {
        bus_tried_ = true;
        auto load = [&](const char* file, std::vector<CastleMeshGpu>& out) {
            for (auto& g : game::load_mesh_groups(file)) {
                dress(g.mesh, g.name, glm::vec3(0.0f));
                game::LevelMesh& m = g.mesh;
                m.bmin = glm::vec3(1e9f); m.bmax = glm::vec3(-1e9f);
                for (const auto& v : m.verts) { m.bmin = glm::min(m.bmin, v.p); m.bmax = glm::max(m.bmax, v.p); }
                std::vector<CastleMeshGpu> one{ make_mesh_part(m) };
                build_mesh_part_blas(one);
                out.push_back(one[0]);
            }
        };
        load("assets/bus/bus.mesh", bus_proto_);
        load("assets/bus/stop.mesh", stop_proto_);
        load("assets/bus/wheel.mesh", wheel_proto_);
        load("assets/bus/door_open.mesh", door_open_proto_);
        load("assets/bus/door_shut.mesh", door_shut_proto_);
        log::infof("[bus] the shuttle bus: %zu parts, its stop: %zu parts", bus_proto_.size(), stop_proto_.size());
    }
    if (bus_proto_.empty() || !npc_) return;
    // the stops: once, where the NPC world laid them out (the road toward the model's +z)
    if (stop_inst_.empty() && !stop_proto_.empty()) {
        glm::vec3 kerb; float yaw = 0.0f;
        for (int i = 0; npc_->bus_stop(i, kerb, yaw); ++i) {
            const glm::vec3 fwd(std::sin(yaw), 0.0f, -std::cos(yaw)), right(std::cos(yaw), 0.0f, std::sin(yaw));
            const glm::mat4 M(glm::vec4(-fwd, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-right, 0.0f), glm::vec4(kerb, 1.0f));
            stop_inst_.push_back(stop_proto_);
            for (CastleMeshGpu& g : stop_inst_.back()) { g.xf = g.xf_prev = M; g.bmin = kerb - glm::vec3(6.0f); g.bmax = kerb + glm::vec3(6.0f); }
            world_.aabbs.push_back({ kerb + right * 2.0f - glm::vec3(2.1f, 0.0f, 2.1f) * 0.0f - glm::vec3(0.6f, 0.0f, 0.6f), kerb + right * 2.0f + glm::vec3(0.6f, 2.4f, 0.6f) });
            log::infof("[bus] stop %d at (%.0f, %.1f, %.0f)", i, kerb.x, kerb.y, kerb.z);
        }
    }
    const glm::vec3 eye = player_.eye_position();
    size_t n = 0;
    for (const npc::View& v : views) {
        if (v.kind != npc::Kind::Car || !(v.style & npc::kCarBus)) continue;
        if (bus_inst_.size() <= n) {
            bus_inst_.push_back(bus_proto_); bus_shown_.push_back(0);
            BusLive L; for (int k = 0; k < kBusWheels; ++k) L.wheel[k] = wheel_proto_;      // (slots past kBusWheels stay empty)
            L.door_open = door_open_proto_; L.door_shut = door_shut_proto_;
            bus_live_.push_back(std::move(L));
        }
        const glm::vec3 fwd(std::sin(v.yaw), 0.0f, -std::cos(v.yaw)), right(std::cos(v.yaw), 0.0f, std::sin(v.yaw));
        glm::mat4 M(glm::vec4(right, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-fwd, 0.0f), glm::vec4(v.pos, 1.0f));
        // ON ITS FOUR WHEELS (2026-11-30, the owner: "when the bus is going down hill its front or
        // back is inside the concrete and the other side above"): it was set level at the height of
        // the lane's centre line. Within reach of the eye it lies on the plane through the ground
        // under its four wheels (car_ground, what the cars stand on): height, pitch and roll.
        if (glm::distance(v.pos, eye) < 400.0f) {
            float h[4];         // front right, front left, rear right, rear left (the front is the model's -z)
            for (int k = 0; k < 4; ++k) {
                const glm::vec3 p = v.pos + right * (k % 2 ? -kBusTrack : kBusTrack) + fwd * (k < 2 ? kBusAxle : -kBusAxle);
                h[k] = car_ground(p.x, p.z);
            }
            const float pitch = std::atan2(0.5f * (h[0] + h[1]) - 0.5f * (h[2] + h[3]), 2.0f * kBusAxle);
            const float roll = std::atan2(0.5f * (h[0] + h[2]) - 0.5f * (h[1] + h[3]), 2.0f * kBusTrack);
            M[3].y = 0.25f * (h[0] + h[1] + h[2] + h[3]);
            M = M * glm::rotate(glm::mat4(1.0f), pitch, glm::vec3(1.0f, 0.0f, 0.0f)) * glm::rotate(glm::mat4(1.0f), roll, glm::vec3(0.0f, 0.0f, 1.0f));
        }
        const bool was = bus_shown_[n] != 0;
        bus_shown_[n] = !v.hidden && glm::distance(v.pos, eye) < 1200.0f;
        for (CastleMeshGpu& g : bus_inst_[n]) {
            g.xf_prev = was ? g.xf : M; g.xf = M;
            g.bmin = v.pos - glm::vec3(6.0f); g.bmax = v.pos + glm::vec3(6.0f);
        }
        {
            // its wheels (tools/bus/make_bus.py: four single wheels, the axles 3.8 m ahead of and
            // behind the middle; 0.47 m radius) turned by the way gone, and its door
            BusLive& L = bus_live_[n];
            L.speed_prev = L.speed; L.speed = v.speed; L.pos = v.pos; L.fwd = fwd;
            L.spin = std::fmod(L.spin + v.speed * dt / 0.47f, 6.2831853f);
            L.doors = (v.style & npc::kCarBusDoors) != 0;
            // (1.04 m out: the tyre's face 5 cm inside the skin - at 1.09 it stood flush, and past
            //  the body where the nose rounds in, so it looked cut into the bodywork; 2026-11-30)
            static const glm::vec3 kW[kBusWheels] = { { kBusTrack, 0.47f, -kBusAxle }, { -kBusTrack, 0.47f, -kBusAxle }, { kBusTrack, 0.47f, kBusAxle }, { -kBusTrack, 0.47f, kBusAxle } };
            for (int k = 0; k < kBusWheels; ++k) {
                glm::mat4 W = M * glm::translate(glm::mat4(1.0f), kW[k]) * glm::rotate(glm::mat4(1.0f), -L.spin, glm::vec3(1.0f, 0.0f, 0.0f));
                if (kW[k].x < 0.0f) W = W * glm::rotate(glm::mat4(1.0f), 3.14159265f, glm::vec3(0.0f, 1.0f, 0.0f));
                for (CastleMeshGpu& g : L.wheel[k]) { g.xf_prev = was ? g.xf : W; g.xf = W; g.bmin = v.pos - glm::vec3(6.0f); g.bmax = v.pos + glm::vec3(6.0f); }
            }
            for (auto* d : { &L.door_open, &L.door_shut })
                for (CastleMeshGpu& g : *d) { g.xf_prev = was ? g.xf : M; g.xf = M; g.bmin = v.pos - glm::vec3(6.0f); g.bmax = v.pos + glm::vec3(6.0f); }
        }
        ++n;
    }
    for (size_t i = n; i < bus_shown_.size(); ++i) bus_shown_[i] = 0;
    // ITS ENGINE: one voice, the nearest bus within 220 m (the truck's engine set: a diesel) - idling
    // at a stop, pulling away under load.
    if (audio_) {
        int near_b = -1; float nd = 220.0f;
        for (size_t i = 0; i < n; ++i) { const float d = glm::distance(bus_live_[i].pos, eye); if (bus_shown_[i] && d < nd) { nd = d; near_b = int(i); } }
        if (near_b >= 0 && globe::current().home) {
            if (bus_snd_set_ == -2) bus_snd_set_ = world_sound_->engine_set_load("assets/sounds/engines/bus.txt");
            if (!bus_voice_ && bus_snd_set_ >= 0) { bus_voice_ = world_sound_->engine_start(bus_snd_set_); log::infof("[bus] engine voice %u (set %d)", bus_voice_, bus_snd_set_); }
            if (bus_voice_) {
                const BusLive& L = bus_live_[size_t(near_b)];
                const float acc = (L.speed - L.speed_prev) / std::max(dt, 1e-3f);
                // (its own engine: a straight six baked with the engine simulator at 600 - 2800 rpm - tools/bus/vibe_bus.mr;
                //  four gears of 4.5 m/s each: the revs climb through a gear and fall back into the next; 650 standing)
                const float sp = std::abs(L.speed);
                const int   gear = std::min(int(sp / 4.5f), 3);
                const float bus_rpm = sp < 0.3f ? 650.0f : (gear < 3 ? 1000.0f + 1500.0f * (sp - 4.5f * float(gear)) / 4.5f : 1250.0f + 160.0f * (sp - 13.5f));
                world_sound_->engine_update(bus_voice_, L.pos + glm::vec3(0.0f, 1.0f, 0.0f) - L.fwd * 3.0f, L.fwd * L.speed,
                                      bus_rpm, glm::clamp(0.25f + 0.35f * acc, 0.1f, 1.0f), 0.85f, 0.0f, false, nd < 140.0f);       // (near: simulated as it sounds, if an engine is to be had - world_sound.h)
            }
        } else if (bus_voice_) { world_sound_->engine_stop(bus_voice_); bus_voice_ = 0; }
    }
    if (static const bool lg = std::getenv("VIBE_LOG_BUS") != nullptr; lg && frame_number_ % 120 == 0) {
        for (size_t k = 0; k < views.size(); ++k) {
            const npc::View& v = views[k];
            if (v.kind == npc::Kind::Car && (v.style & npc::kCarBus)) log::infof("[bus] agent %zu at (%.0f, %.1f, %.0f) yaw %.2f speed %.1f", k, v.pos.x, v.pos.y, v.pos.z, v.yaw, v.speed);
        }
        if (frame_number_ % 600 == 0) log::infof("%s", npc_->bus_census().c_str());      // (why each stands: npc.h bus_census)
    }
}

void VulkanEngine::bus_parts(std::vector<const CastleMeshGpu*>& out) const {
    if (!globe::current().home) return;
    for (size_t i = 0; i < bus_inst_.size(); ++i) {
        if (!bus_shown_[i]) continue;
        for (const CastleMeshGpu& g : bus_inst_[i]) out.push_back(&g);
        const BusLive& L = bus_live_[i];
        for (const auto& w : L.wheel) for (const CastleMeshGpu& g : w) out.push_back(&g);
        for (const CastleMeshGpu& g : (L.doors ? L.door_open : L.door_shut)) out.push_back(&g);
    }
    const glm::vec3 eye = player_.eye_position();
    for (const auto& st : stop_inst_)
        if (!st.empty() && glm::distance(glm::vec3(st[0].xf[3]), eye) < 1200.0f) for (const CastleMeshGpu& g : st) out.push_back(&g);
}

// After dusk a bus lights the road ahead of it: a glow light 7 m in front, for the two nearest
// within 250 m (descriptors.cpp, with the aircraft's: pairs of (position, reach), (colour, 0)).
void VulkanEngine::bus_lights(std::vector<glm::vec4>& out) const {
    if (!cars_need_lights()) return;
    const glm::vec3 eye = player_.eye_position();
    int given = 0;
    for (size_t i = 0; i < bus_live_.size() && given < 2; ++i) {
        if (i >= bus_shown_.size() || !bus_shown_[i] || glm::distance(bus_live_[i].pos, eye) > 250.0f) continue;
        const BusLive& L = bus_live_[i];
        out.push_back(glm::vec4(L.pos + L.fwd * 9.0f + glm::vec3(0.0f, 1.2f, 0.0f), 16.0f));
        out.push_back(glm::vec4(glm::vec3(1.0f, 0.95f, 0.85f) * 1.6f, 0.0f));
        ++given;
    }
}

void VulkanEngine::place_gasstation() {


    auto groups = game::load_mesh_groups("assets/gasstation/gasstation.mesh");
    if (groups.empty()) { log::warnf("[station] assets/gasstation/gasstation.mesh missing - no service station (blender -b --python tools/gasstation/make_gasstation.py)"); return; }
    const glm::vec3 base = places::home().origin("service_station", glm::vec3(kStationX, kStationH, kStationZ));      // (assets/world/home.places)
    size_t tris = 0;
    for (auto& g : groups) { tris += g.mesh.idx.size() / 3; dress(g.mesh, g.name, base); fit_at_joins(g.mesh, rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24)); light_static_from_mesh(g.mesh, g.name); world_.meshes.push_back(std::move(g.mesh)); }      // (its neon signs light round them at night: lights.cpp)
    int boxes = 0, lights = 0, roofs = 0;
    if (FILE* fp = std::fopen("assets/gasstation/gasstation.col", "r")) {
        char line[160];
        while (std::fgets(line, sizeof(line), fp)) {
            glm::vec3 a, b; float top = 0.0f;
            if (std::sscanf(line, "box %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) {
                world_.aabbs.push_back({ base + glm::min(a, b), base + glm::max(a, b) });
                ++boxes;
            } else if (std::sscanf(line, "light %f %f %f", &a.x, &a.y, &a.z) == 3) {
                lamp_lights_.push_back(base + a);
                if (a.y < 3.2f && a.x < -8.0f) station_lights_.push_back(base + a);       // (the rooms': also on by day)
                ++lights;
            } else if (std::sscanf(line, "shelter %f %f %f %f %f", &a.x, &a.z, &b.x, &b.z, &top) == 5) {
                shelters_.push_back({ glm::vec2(base.x + a.x, base.z + a.z), glm::vec2(base.x + b.x, base.z + b.z), base.y + top, 14.0f });      // (14 m round it cleared of snow: the forecourt is ploughed)
                ++roofs;
            } else if (std::sscanf(line, "nograss %f %f %f %f", &a.x, &a.z, &b.x, &b.z) == 4) {
                home_grass_cuts_.push_back(glm::vec4(base.x + a.x, base.z + a.z, base.x + b.x, base.z + b.z));
            } else if (float h0 = 0.0f, h1 = 0.0f; std::sscanf(line, "pad %f %f %f %f %f %f", &a.x, &a.z, &b.x, &b.z, &h0, &h1) == 6) {
                drive_pads_.push_back({ base.x + a.x, base.z + a.z, base.x + b.x, base.z + b.z, base.y + h0, base.y + h1 });       // (paved ground a car drives on)
                boxes += paved_colliders(world_.aabbs, base, a.x, a.z, b.x, b.z, h0, h1, -0.7f);      // (and the player stands on: paved_colliders)
            } else garden_line(line, base);      // (planters, pots: garden_world.cpp)
        }
        std::fclose(fp);
    }
    // THE TOWER (2026-11-30; tools/tower/make_tower.py -> assets/tower): a 300 m glass high-rise with a lobby
    // one walks into, a plaza and a car park, on its own level plot (terrain.h kTowerRect) 3.3 km south of
    // the launch pad. Its parts join the level's meshes as the station's do: the big ones are cut into the
    // cluster hierarchy (cluster_lod.h), the small ones have their levels made beforehand (mesh_lod.h), so it
    // is drawn from the lobby's door handle to a sliver on the horizon. Its windows' rooms are the shader's
    // (material -7). VIBE_NO_TOWER=1: none.
    if (!std::getenv("VIBE_NO_TOWER")) {
        auto tg = game::load_mesh_groups("assets/tower/tower.mesh");
        if (tg.empty()) log::warnf("[tower] assets/tower/tower.mesh missing - no tower (blender -b --python tools/tower/make_tower.py)");
        else {
            const glm::vec3 tb = places::home().origin("tower", glm::vec3(kTowerX, kTowerH, kTowerZ));      // (assets/world/home.places)
            size_t ttris = 0;
            for (auto& g : tg) { ttris += g.mesh.idx.size() / 3; dress(g.mesh, g.name, tb); fit_at_joins(g.mesh, rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24)); light_static_from_mesh(g.mesh, g.name); world_.meshes.push_back(std::move(g.mesh)); }      // (its lit rooms light the plaza at night: lights.cpp)
            int tboxes = 0, tlights = 0;
            if (FILE* fp = std::fopen("assets/tower/tower.col", "r")) {
                char line[160];
                while (std::fgets(line, sizeof(line), fp)) {
                    glm::vec3 a, b; float top = 0.0f;
                    if (std::sscanf(line, "box %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) {
                        world_.aabbs.push_back({ tb + glm::min(a, b), tb + glm::max(a, b) }); ++tboxes;
                    } else if (std::sscanf(line, "light %f %f %f", &a.x, &a.y, &a.z) == 3) {
                        lamp_lights_.push_back(tb + a);
                        if (a.y < 11.0f && a.x < -28.0f) station_lights_.push_back(tb + a);       // (the lobby's: on by day too)
                        ++tlights;
                    } else if (std::sscanf(line, "shelter %f %f %f %f %f", &a.x, &a.z, &b.x, &b.z, &top) == 5) {
                        shelters_.push_back({ glm::vec2(tb.x + a.x, tb.z + a.z), glm::vec2(tb.x + b.x, tb.z + b.z), tb.y + top, 6.0f });
                    } else if (std::sscanf(line, "nograss %f %f %f %f", &a.x, &a.z, &b.x, &b.z) == 4) {
                        home_grass_cuts_.push_back(glm::vec4(tb.x + a.x, tb.z + a.z, tb.x + b.x, tb.z + b.z));
                    } else if (float h0 = 0.0f, h1 = 0.0f; std::sscanf(line, "pad %f %f %f %f %f %f", &a.x, &a.z, &b.x, &b.z, &h0, &h1) == 6) {
                        drive_pads_.push_back({ tb.x + a.x, tb.z + a.z, tb.x + b.x, tb.z + b.z, tb.y + h0, tb.y + h1 });
                        tboxes += paved_colliders(world_.aabbs, tb, a.x, a.z, b.x, b.z, h0, h1, -0.7f);      // (the slab is solid)
                    } else garden_line(line, tb);      // (planters, pots: garden_world.cpp)
                }
                std::fclose(fp);
            }
            log::infof("[tower] the tower at (%.0f, %.1f, %.0f): %zu mesh parts, %zu tris, %d colliders, %d lights", tb.x, tb.y, tb.z, tg.size(), ttris, tboxes, tlights);
        }
    }
    // THE HOSPITAL (2026-12-01; tools/hospital/make_hospital.py -> assets/hospital): a ward block with a
    // helipad, the emergency wing and its ambulance bay, the ambulance station, a car park - on its plot
    // north of the tower's (terrain.h kHospitalRect, the same terrace). Placed as the tower is; its file
    // also holds the medics' ways (bay / out / in / stop / apron / door: medic_world.cpp, npc/medic.h).
    // VIBE_NO_HOSPITAL=1: none (and no road to it, no ambulances).
    if (!std::getenv("VIBE_NO_HOSPITAL")) {
        auto hg = game::load_mesh_groups("assets/hospital/hospital.mesh");
        if (hg.empty()) log::warnf("[hospital] assets/hospital/hospital.mesh missing - no hospital (blender -b --python tools/hospital/make_hospital.py)");
        else {
            const glm::vec3 hb = places::home().origin("hospital", glm::vec3(kHospitalX, kTowerH, kHospitalZ));      // (assets/world/home.places)
            size_t htris = 0;
            for (auto& g : hg) { htris += g.mesh.idx.size() / 3; dress(g.mesh, g.name, hb); fit_at_joins(g.mesh, rt_.water_level, std::clamp(rt_.terrain_raymarch_octaves, 4, 24)); light_static_from_mesh(g.mesh, g.name); world_.meshes.push_back(std::move(g.mesh)); }      // (its lit wards and signs: lights.cpp)
            int hboxes = 0, hlights = 0, hways = 0;
            if (FILE* fp = std::fopen("assets/hospital/hospital.col", "r")) {
                char line[160];
                while (std::fgets(line, sizeof(line), fp)) {
                    glm::vec3 a, b; float top = 0.0f;
                    if (std::sscanf(line, "box %f %f %f %f %f %f", &a.x, &a.y, &a.z, &b.x, &b.y, &b.z) == 6) {
                        world_.aabbs.push_back({ hb + glm::min(a, b), hb + glm::max(a, b) }); ++hboxes;
                    } else if (std::sscanf(line, "light %f %f %f", &a.x, &a.y, &a.z) == 3) {
                        lamp_lights_.push_back(hb + a); ++hlights;
                    } else if (std::sscanf(line, "lightin %f %f %f", &a.x, &a.y, &a.z) == 3) {
                        station_lights_.push_back(hb + a); ++hlights;       // (the lobby's, the stretcher hall's, the stair lobbies': on by day too)
                    } else if (std::sscanf(line, "shelter %f %f %f %f %f", &a.x, &a.z, &b.x, &b.z, &top) == 5) {
                        shelters_.push_back({ glm::vec2(hb.x + a.x, hb.z + a.z), glm::vec2(hb.x + b.x, hb.z + b.z), hb.y + top, 6.0f });
                    } else if (std::sscanf(line, "nograss %f %f %f %f", &a.x, &a.z, &b.x, &b.z) == 4) {
                        home_grass_cuts_.push_back(glm::vec4(hb.x + a.x, hb.z + a.z, hb.x + b.x, hb.z + b.z));
                    } else if (float h0 = 0.0f, h1 = 0.0f; std::sscanf(line, "pad %f %f %f %f %f %f", &a.x, &a.z, &b.x, &b.z, &h0, &h1) == 6) {
                        drive_pads_.push_back({ hb.x + a.x, hb.z + a.z, hb.x + b.x, hb.z + b.z, hb.y + h0, hb.y + h1 });
                        hboxes += paved_colliders(world_.aabbs, hb, a.x, a.z, b.x, b.z, h0, h1, -0.7f);      // (the slab is solid)
                    } else if (medic_hospital_line(line, hb)) ++hways;
                    else garden_line(line, hb);      // (planters, beds, trees: garden_world.cpp)
                }
                std::fclose(fp);
            }
            log::infof("[hospital] the hospital at (%.0f, %.1f, %.0f): %zu mesh parts, %zu tris, %d colliders, %d lights, %d points of the medics' ways", hb.x, hb.y, hb.z, hg.size(), htris, hboxes, hlights, hways);
        }
    }
    station_pos_ = base;
    log::infof("[station] the service station at (%.0f, %.1f, %.0f): %zu mesh parts, %zu tris, %d colliders, %d lights, %d roofs",
               base.x, base.y, base.z, groups.size(), tris, boxes, lights, roofs);
}

void VulkanEngine::init_rocket_meshes() {
    if (!launch_site_placed_) return;
    auto groups = game::load_mesh_groups("assets/rocket/rocket.mesh");
    size_t tris = 0;
    for (auto& g : groups) {
        dress(g.mesh, g.name, glm::vec3(0.0f));
        const game::LevelMesh& lm = g.mesh;
        if (lm.idx.empty()) continue;
        CastleMeshGpu p{};
        p.mesh = create_mesh_from_data(device_, allocator_, graphics_queue_, graphics_queue_family_,
                                       reinterpret_cast<const Vertex*>(lm.verts.data()),
                                       uint32_t(lm.verts.size()), lm.idx.data(), uint32_t(lm.idx.size()));
        p.tex_albedo = lm.tex_albedo; p.tex_normal = lm.tex_normal;
        p.tint = lm.tint; p.fallback = lm.fallback;
        p.bmin = lm.bmin; p.bmax = lm.bmax;
        tris += lm.idx.size() / 3;
        rocket_parts_.push_back(p);
        rocket_part_glow_.push_back(g.name == "engine_in" ? 1 : 0);
    }
    log::infof("[rocket] vehicle: %zu mesh parts, %zu tris", rocket_parts_.size(), tris);

    // VIBE_ROCKET_SIMTEST=1: fly the whole mission now, in numbers (the log).
    if (std::getenv("VIBE_ROCKET_SIMTEST")) {
        RocketSim s = rocket_.sim;
        s.liftoff();
        int last = -1; double next = 0.0;
        for (long i = 0; i < 4000000 && s.phase != RocketSim::Landed && s.phase != RocketSim::Crashed; ++i) {
            s.step();
            if (int(s.phase) != last || s.t >= next) {
                log::infof("[rocket] sim t=%.0f %s alt %.2f km v %.0f m/s downrange %.1f km prop %.1f%% g %.2f",
                           s.t, phase_name(s.phase), s.alt / 1000.0, s.speed, s.downrange() / 1000.0, s.propellant() * 100.0, s.gload);
                last = int(s.phase); next = s.t + 120.0;
            }
        }
        log::infof("[rocket] sim end: %s at t=%.0f s, %.2f m from the pad", phase_name(s.phase), s.t, s.x);
    }
}

void VulkanEngine::destroy_rocket() {
    for (auto& g : rocket_parts_) {
        if (g.blas) g_rt.destroy_as(device_, g.blas, nullptr);
        if (g.blas_buf) vmaDestroyBuffer(allocator_, g.blas_buf, g.blas_alloc);
        if (g.mesh.vertex_buffer) destroy_mesh(allocator_, g.mesh);
    }
    rocket_parts_.clear();
    rocket_part_glow_.clear();
}

// ------------------------------------------------------------------ the button
bool VulkanEngine::rocket_button_in_reach() const {
    if (!launch_site_placed_) return false;
    const glm::vec3 eye = player_.eye_position();
    const glm::vec3 to = launch_button_ - eye;
    const float d = glm::length(to);
    if (d > 2.6f) return false;
    const glm::vec3 fwd(std::sin(player_.yaw) * std::cos(player_.pitch), std::sin(player_.pitch), -std::cos(player_.yaw) * std::cos(player_.pitch));
    return d < 0.6f || glm::dot(to / d, fwd) > 0.55f;
}

bool VulkanEngine::rocket_press_button() {
    if (!rocket_button_in_reach()) return false;
    if (rocket_.stage == 0 && (rocket_.sim.phase == RocketSim::Pad || rocket_.sim.phase == RocketSim::Landed)) {
        rocket_.stage = 1;
        rocket_.countdown = 10.0f;
        rocket_.beep_at = 10;
        rocket_.button_t = static_cast<float>(glfwGetTime());
        if (audio_) world_sound_->play_at(ClipID::Beep, launch_button_, 0.9f, 0.0f, 0.0f);
        log::info("[rocket] launch button pressed: T-10");
        rocket_.net_owner = true; rocket_.net_from = 0;       // (the others are told: rocket_net_send)
        rocket_net_send();
    }
    return true;       // (the key was meant for the button either way)
}

// ------------------------------------------------------------------ the globe: charts
// (engine/globe.h) The engine's coordinates are a flat chart of part of the planet. Home's
// chart reaches 300 km; beyond it the player is given a chart of their own, re-anchored
// under them every 40 km, and home's is taken up again on the way back.
glm::dvec3 VulkanEngine::globe_planet_pos(glm::vec3 p) const {
    return globe::to_planet(globe::current(), double(p.x), double(p.z)) * (globe::kR + double(p.y));
}

// A re-centre by whole tiles is not a movement: the last frame's view (what motion vectors and
// every history are reprojected with), the Hi-Z view the vegetation is culled against, the
// footprints and the ripples are carried into the new coordinates. s: old = new + s.
void VulkanEngine::globe_shift_history(glm::dvec2 s) {
    const glm::mat4 T = glm::translate(glm::mat4(1.0f), glm::vec3(float(s.x), 0.0f, float(s.y)));
    prev_view_proj_ = prev_view_proj_ * T;
    last_view_proj_ = last_view_proj_ * T;
    veg_prev_vp_ = veg_prev_vp_ * T;
    veg_cull_prev_vp_ = veg_cull_prev_vp_ * T;
    for (glm::vec4& f : footprints_) { f.x -= float(s.x); f.y -= float(s.y); }
    for (auto& r : water_ripples_) { r.xz.x -= float(s.x); r.xz.y -= float(s.y); }
    hw_shift(s);
    hw_objects_shift(s);
    gpu_decals_shift(s);
}

void VulkanEngine::globe_enter(const GlobeChartRef& ref) {
    const globe::Chart old = globe::current();
    const globe::Chart* old_ptr = &globe::current();
    const globe::Chart& nw = ref.c;
    const glm::dvec3 G = globe::to_planet(old, double(player_.position.x), double(player_.position.z));
    const glm::dmat3 fo = globe::frame_at(old, double(player_.position.x), double(player_.position.z));
    const glm::dvec2 np = globe::to_chart(nw, G);
    const glm::dmat3 fn = globe::frame_at(nw, np.x, np.y);
    // the way the player faces, kept on the planet
    const glm::dvec3 fwd = fo[0] * double(std::sin(player_.yaw)) - fo[2] * double(std::cos(player_.yaw));
    player_.yaw = float(std::atan2(glm::dot(fwd, fn[0]), -glm::dot(fwd, fn[2])));
    const glm::dvec3 vel = fo[0] * double(player_.velocity.x) + fo[2] * double(player_.velocity.z);
    player_.velocity.x = float(glm::dot(vel, fn[0])); player_.velocity.z = float(glm::dot(vel, fn[2]));
    player_.position.x = float(np.x); player_.position.z = float(np.y);
    prev_player_position_ = player_.position;
    globe::set_current(nw);
    globe_moved_player_ = true;
    wv_rechart(old, nw, old_ptr);                        // the streamed woods: the same trees, in the new chart's coordinates
    {
        auto tiled = [](const globe::Chart& c) { return c.home || (!c.high && c.site <= 0); };
        if (tiled(old) && tiled(nw)) globe_shift_history(glm::dvec2(nw.tile - old.tile) * globe::kTile);
        else prev_view_proj_valid_ = false;              // (another place in other coordinates: no history)
    }

    near_static_src_[0] = SIZE_MAX;                      // the player's colliders: taken again (a site's exist only in its chart)
    rocket_.cam_yaw = player_.yaw;
    const glm::dvec2 hz = globe::home_az(G);
    if (nw.home != old.home) log::infof("[globe] %s chart, %.0f km from home (%.0f km east, %.0f km south), frame %llu", nw.home ? "home" : "far",
               glm::length(hz) * 0.001, hz.x * 0.001, hz.y * 0.001, static_cast<unsigned long long>(frame_number_));
    else if (std::getenv("VIBE_LOG_HIGHWAY")) log::infof("[globe] re-centred: tile (%d, %d), frame %llu", nw.tile.x, nw.tile.y, static_cast<unsigned long long>(frame_number_));
}

void VulkanEngine::globe_go_home() {
    if (globe::current().home) return;
    GlobeChartRef h;
    globe_enter(h);
}

void VulkanEngine::globe_update() {
    update_sites();                 // which sites are near, and the one whose content is loaded (sites.cpp)
    const globe::Chart& c = globe::current();
    const double up = double(player_.position.y) - double(rt_.water_level);       // (height over the water: which kind of wandering chart)
    const double x = double(player_.position.x), z = double(player_.position.z);
    double rh;                      // metres from home
    if (c.home) {
        rh = std::hypot(x, z);
        // Home's chart: always near home; further out only high above the ground, where its
        // large coordinates do no harm (engine/globe.h, "Small coordinates").
        // VIBE_TEST_NEAR_CHART=1: leave home's chart 3 km out already (the same place in both kinds of chart, for comparing).
        static const bool test_near = std::getenv("VIBE_TEST_NEAR_CHART") != nullptr;
        // (and at the wheel: the jeep's physics is in home's coordinates - jeep.cpp)
        if (rh < (test_near ? 3000.0 : globe::kHomeNear) || ((up > globe::kHighDown || jeep_driving()) && rh < globe::kHomeReach)) return;
        // AT AN AIRCRAFT'S CONTROLS: home's chart, however far and however low (2026-12-01, the owner
        // flying: "trees suddenly disappearing and appearing again ... multiple times"). The aircraft
        // is flown in home's coordinates and is not carried into another chart (pilot.cpp) - under
        // 900 m, 12 km out, the player was put into a near chart and pulled back by the aircraft
        // the next frame: a change of chart EVERY frame (1 600 in a few seconds of a test flight),
        // each one dropping what the woods' generators had under way - no trees at all out there,
        // and everything that follows the chart laid out again each time.
        if (pilot_flying()) return;
    } else {
        const glm::dvec3 G = globe::to_planet(c, x, z);
        rh = glm::length(globe::home_az(G));
        static const bool test_near2 = std::getenv("VIBE_TEST_NEAR_CHART") != nullptr;
        if (rh < (test_near2 ? 2500.0 : globe::kHomeNearBack) || (rh < globe::kHomeBack && up > globe::kHighUp)) { globe_go_home(); return; }
        // A site's own chart (engine/globe.h): taken up near the site, kept until well away.
        if (c.site > 0 && globe::ground_distance(G, globe::site(c.site).G) < globe::kSiteLeave) return;     // (fixed: never re-anchored)
        if (site_near_ > 0 && site_near_ != c.site && site_near_dist_ < globe::kSiteReach) {
            GlobeChartRef sc; sc.c = globe::site(site_near_).chart;
            globe_enter(sc);
            log::infof("[globe] %s: its chart, %.1f km away", globe::site(site_near_).name.c_str(), site_near_dist_ * 0.001);
            return;
        }
        if (c.site <= 0) {
            // A wandering chart is kept while the player is near its anchor and at the height
            // its kind is for (engine/globe.h, "Small coordinates").
            if (c.high) {
                const double lx = x - c.org.x, lz = z - c.org.y;
                if (lx * lx + lz * lz < globe::kFarReach * globe::kFarReach && up > globe::kHighDown) return;
            } else {
                const double lz = z - globe::kNearOffZ;
                if (std::max(std::abs(x), std::abs(lz)) < globe::kNearReach && up < globe::kHighUp) return;
            }
        }
        // (otherwise: a site was left, or the chart has been outrun or outclimbed - a new one under the player)
    }
    GlobeChartRef nw;
    // (near the ground the small-coordinate kind; with some margin either way, so that a chart
    // is not taken up only to be dropped at the next step)
    const bool want_high = up > 0.5 * (globe::kHighUp + globe::kHighDown) && rh >= globe::kHomeBack;      // (high above the ground near home: home's chart, above)
    nw.c = want_high ? globe::high_chart(c, x, z) : globe::near_chart(c, x, z);
    globe_enter(nw);
}

// ------------------------------------------------------------------ the rocket camera
void VulkanEngine::rocket_toggle_camera() {
    if (!launch_site_placed_) return;
    Rocket& R = rocket_;
    if (!R.cam) {
        if (R.stage != 1 && R.stage != 2) return;        // (something to watch: from the count on)
        R.saved_pos = player_.position; R.saved_yaw = player_.yaw; R.saved_pitch = player_.pitch; R.saved_fly = fly_mode_;
        R.saved_chart = globe::current();
        R.cam = true;
        R.cam_yaw = player_.yaw; R.cam_pitch = player_.pitch;
        R.first = true;
    } else {
        R.cam = false;
        { GlobeChartRef back; back.c = R.saved_chart; globe_enter(back); }
        player_.position = R.saved_pos; prev_player_position_ = player_.position; player_.yaw = R.saved_yaw; player_.pitch = R.saved_pitch;
        player_.velocity = glm::vec3(0.0f);
        fly_mode_ = R.saved_fly;
        R.first = true;
    }
}

// ------------------------------------------------------------------ flight
void VulkanEngine::tick_rocket(float dt) {
    if (!launch_site_placed_) return;
    Rocket& R = rocket_;
    RocketSim& S = R.sim;
    const float now = static_cast<float>(glfwGetTime());

    // VIBE_TEST_ROCKET=<s>: press the button after that many seconds (captures).
    if (static const char* tr = std::getenv("VIBE_TEST_ROCKET"); tr && R.stage == 0 && !R.test_done && now > float(std::atof(tr))) {
        R.test_done = true;
        R.stage = 1; R.countdown = 10.0f; R.beep_at = 10;
        R.net_owner = true; R.net_from = 0;
        rocket_net_send();
        if (const char* skip = std::getenv("VIBE_TEST_ROCKET_T")) R.test_skip = std::atof(skip);
    }

    // Multiplayer: whoever pressed the button tells the others the count and then the flight's time.
    if (R.net_owner && (R.stage == 1 || R.stage == 2)) {
        R.net_sync_t -= dt;
        if (R.net_sync_t <= 0.0f) rocket_net_send();
    } else if (R.stage != 1 && R.stage != 2) { R.net_owner = false; R.net_from = 0; }
    if (R.stage == 1) {                                   // the count
        R.countdown -= dt;
        if (R.countdown < float(R.beep_at) - 1.0f && R.beep_at > 1) {
            --R.beep_at;
            if (audio_) world_sound_->play_at(ClipID::Beep, launch_button_, 0.8f, 0.0f, 0.0f);
        }
        // Ignition at T-3: the engines run up against the hold-down clamps.
        R.thr_vis = glm::clamp((3.0f - R.countdown) / 2.4f, 0.0f, 1.0f);
        if (R.countdown <= 0.0f) {
            S.liftoff();
            R.stage = 2; R.acc = 0.0; R.warp = 1.0f;
            R.px = S.x; R.py = S.y; R.pux = S.ux; R.puy = S.uy;
            R.trail.clear();
            log::info("[rocket] lift-off");
            if (std::getenv("VIBE_TEST_ROCKET_CAM") && !R.cam) rocket_toggle_camera();
            if (R.test_skip > 0.0) { while (S.t < R.test_skip && S.phase != RocketSim::Landed && S.phase != RocketSim::Crashed) S.step(); R.px = S.x; R.py = S.y; R.pux = S.ux; R.puy = S.uy; R.test_skip = 0.0; }
        }
    } else if (R.stage == 2) {
        // Time runs faster while there is nothing to see: the climb above the air, the orbit,
        // the long fall back to the air.
        float want = 1.0f;
        switch (S.phase) {
            case RocketSim::Ascent:  want = S.alt > 75.0e3 ? 5.0f : 1.0f; break;
            case RocketSim::Coast:   want = 60.0f; break;
            case RocketSim::Deorbit: want = 6.0f; break;
            case RocketSim::Entry:   want = S.alt > 110.0e3 ? 60.0f : (S.alt > 55.0e3 ? 5.0f : 1.0f); break;
            default: break;
        }
        R.warp += (want - R.warp) * glm::clamp(dt * (want > R.warp ? 0.5f : 2.5f), 0.0f, 1.0f);
        if (std::abs(want - R.warp) < 0.02f) R.warp = want;
        R.acc += double(dt) * double(R.warp);
        int steps = 0;
        while (R.acc >= RocketSim::kDt && steps < 4000) {
            R.px = S.x; R.py = S.y; R.pux = S.ux; R.puy = S.uy;
            const int before = int(S.phase);
            S.step();
            R.acc -= RocketSim::kDt; ++steps;
            if (int(S.phase) != before)
                log::infof("[rocket] T+%.0f s: %s (alt %.1f km, %.0f m/s, %.0f km downrange, propellant %.1f%%)",
                           S.t, phase_name(S.phase), S.alt / 1000.0, S.speed, S.downrange() / 1000.0, S.propellant() * 100.0);
            if (S.phase == RocketSim::Landed || S.phase == RocketSim::Crashed) { R.acc = 0.0; break; }
        }
        // the plume follows the throttle (all 33 engines = 1; the landing burns a few)
        const float thr = float(S.throttle);
        const float tv = thr > 0.0f ? glm::clamp(std::sqrt(thr) * 1.05f, 0.25f, 1.0f) : 0.0f;
        R.thr_vis += (tv - R.thr_vis) * glm::clamp(dt * 6.0f, 0.0f, 1.0f);
        if (S.phase == RocketSim::Landed) { R.stage = 0; R.landed_t = now; R.warp = 1.0f; }
        if (S.phase == RocketSim::Crashed) {
            if (std::abs(S.x) < 20000.0 && globe::current().home) spawn_explosion(glm::vec3(R.pos), 6.0f, true);
            R.stage = 3; R.landed_t = now; R.warp = 1.0f;
        }
    } else {
        R.thr_vis += (0.0f - R.thr_vis) * glm::clamp(dt * 3.0f, 0.0f, 1.0f);
        // A lost rocket is replaced on the mount after a while.
        if (R.stage == 3 && now - R.landed_t > 20.0f) { S.reset(S.rs); R.stage = 0; }
    }

    // Where it is now (between the last two steps), on the planet: the simulation's plane is
    // the one through the pad's up and east.
    const double al = R.stage == 2 ? glm::clamp(R.acc / RocketSim::kDt, 0.0, 1.0) : 1.0;
    const double sx = R.stage == 2 ? R.px + (S.x - R.px) * al : S.x, sy = R.stage == 2 ? R.py + (S.y - R.py) * al : S.y;
    glm::dvec2 ax(R.pux + (S.ux - R.pux) * al, R.puy + (S.uy - R.puy) * al);
    if (R.stage != 2) ax = glm::dvec2(0.0, 1.0);
    ax = glm::normalize(ax);
    const globe::Chart home_chart{};
    const glm::dmat3 fp = globe::frame_at(home_chart, double(launch_pad_.x), double(launch_pad_.z));
    R.planet_pos = fp[0] * sx + fp[1] * sy;
    R.planet_axis = fp[0] * ax.x + fp[1] * ax.y;
    R.alt = R.stage == 2 ? float(S.alt) : 0.0f;
    if (R.cam) {
        // Riding along: the camera is put beside the rocket, in whatever chart the engine is in
        // (and that follows - globe_update - as the two go round the planet).
        const glm::dvec3 G = glm::normalize(R.planet_pos);
        const double alt_r = glm::length(R.planet_pos) - globe::kR;
        const glm::dvec2 cp = globe::to_chart(globe::current(), G);
        const glm::dmat3 fr = globe::frame_at(globe::current(), cp.x, cp.y);
        const glm::dvec3 lax(glm::dot(R.planet_axis, fr[0]), glm::dot(R.planet_axis, fr[1]), glm::dot(R.planet_axis, fr[2]));
        // the mouse turns the camera round the rocket
        R.cam_az += player_.yaw - R.cam_yaw;
        R.cam_el = glm::clamp(R.cam_el - (player_.pitch - R.cam_pitch), R.alt < 150.0f ? 0.03f : -1.2f, 1.35f);
        const double dist = 190.0;
        const glm::dvec3 off(std::cos(R.cam_el) * std::sin(R.cam_az) * dist, std::sin(R.cam_el) * dist, -std::cos(R.cam_el) * std::cos(R.cam_az) * dist);
        const glm::dvec3 eye_d = glm::dvec3(cp.x, alt_r, cp.y) + lax * 36.0 + off;
        const glm::vec3 look = glm::normalize(glm::vec3(-off));
        fly_mode_ = true;
        player_.velocity = glm::vec3(0.0f);
        player_.position = glm::vec3(eye_d) - (player_.eye_position() - player_.position);
        prev_player_position_ = player_.position;        // (the view is drawn between the last two physics positions)
        player_.yaw = std::atan2(look.x, -look.z);
        player_.pitch = std::asin(glm::clamp(look.y, -1.0f, 1.0f));
        globe_update();
        R.cam_yaw = player_.yaw; R.cam_pitch = player_.pitch;
        if (R.stage != 1 && R.stage != 2 && now - R.landed_t > 12.0f) rocket_toggle_camera();      // the flight is over: back to the player
    }
    // Its place in the engine's coordinates: relative to the eye, in the eye's own east / up /
    // south (the true straight line to it on the round planet - downrange it sinks below the
    // horizon, and it comes back from the other side).
    {
        const globe::Chart& gc = globe::current();
        if (&gc != R.last_chart) { R.first = true; R.last_chart = &gc; }
        const glm::vec3 pe = player_.eye_position();
        const glm::dmat3 fe = globe::frame_at(gc, double(pe.x), double(pe.z));
        const glm::dvec3 rel = R.planet_pos - fe[1] * (globe::kR + double(pe.y));
        R.prev_pos = R.pos; R.prev_axis = R.axis;
        R.pos = glm::dvec3(pe) + glm::dvec3(glm::dot(rel, fe[0]), glm::dot(rel, fe[1]), glm::dot(rel, fe[2]));
        R.axis = glm::normalize(glm::vec3(float(glm::dot(R.planet_axis, fe[0])), float(glm::dot(R.planet_axis, fe[1])), float(glm::dot(R.planet_axis, fe[2]))));
        R.rel = R.pos - glm::dvec3(pe);
    }
    if (R.first) { R.prev_pos = R.pos; R.prev_axis = R.axis; R.first = false; }
    const bool at_home = globe::current().home;

    const glm::vec3 eye = current_frame_view_.eye_pos;
    const float dist = float(glm::length(R.pos - glm::dvec3(eye)));
    const bool flying = R.stage == 2 && S.phase != RocketSim::Landed;

    // Smoke trail: the exhaust left behind in the air (below ~45 km), a sample every 0.12 s.
    R.trail_acc += dt;
    if (at_home && R.thr_vis > 0.2f && flying && R.alt < 45000.0f && R.warp < 1.5f && R.trail_acc > 0.12f) {
        R.trail_acc = 0.0f;
        const glm::dvec3 ex = R.pos - glm::dvec3(R.axis) * 6.0;
        // (how much smoke: all engines on the way up, a few for the landing)
        R.trail.push_back({ glm::vec3(ex), now, R.alt, glm::vec3(-R.axis) * (30.0f * glm::clamp(float(S.throttle) * 1.6f, 0.12f, 1.0f)) });
        if (R.trail.size() > 700) R.trail.erase(R.trail.begin(), R.trail.begin() + 100);
    }
    while (!R.trail.empty() && now - R.trail.front().t > 82.0f) R.trail.erase(R.trail.begin());

    // Clouds round the pad: while the engines burn close to the ground.
    const float near_ground = glm::clamp(1.0f - (float(R.pos.y) - (launch_pad_.y + kMountTop)) / 500.0f, 0.0f, 1.0f);
    const bool blasting = R.thr_vis > 0.05f && near_ground > 0.0f && (R.stage == 1 || flying);
    if (blasting) {
        if (R.pad_smoke_t0 < 0.0f || now - R.pad_smoke_end > 25.0f) R.pad_smoke_t0 = now;
        R.pad_smoke_end = now;
        R.pad_smoke_k = std::min(1.0f, R.pad_smoke_k + dt * 0.5f * R.thr_vis * near_ground);
    } else {
        R.pad_smoke_k = std::max(0.0f, R.pad_smoke_k - dt / 45.0f);
    }
    // THE EXHAUST AS GPU PARTICLES (engine/gpu_particles.h): while the engines burn near the ground the
    // exhaust is thrown down from the nozzles, hits the pad and the ground (the particles collide with the
    // depth buffer and the ground and slide along them) and rolls out into the clouds round the pad,
    // rising and drifting off with the wind. They stand in for the drawn clouds (rocket_build_fx) while on.
    if (blasting && at_home && gpup::on()) {
        const float k = R.thr_vis * near_ground;
        static float acc = 0.0f;
        if (const uint32_t n = gpup::take_rate(acc, 260.0f * k, dt)) {
            gpup::Burst b; b.kind = gpup::Exhaust; b.count = n;
            b.pos = glm::vec3(R.pos - glm::dvec3(R.axis) * 5.0); b.pos_jit = glm::vec3(2.0f);
            b.vel = -R.axis * 70.0f; b.cone = 0.93f; b.speed_jit = 0.4f; b.vel_jit = 6.0f;
            b.size = 3.0f; b.size_jit = 0.35f; b.life = 24.0f; b.life_jit = 0.3f;
            b.color = glm::vec3(0.90f, 0.89f, 0.87f); b.opacity = 0.30f;
            b.floor_y = launch_pad_.y;
            gpup::emit(b);
        }
    }

    // Sound: the roar, by distance (none above the air), and the ground shaking near the pad.
    if (audio_) {
        const float air = 1.0f - glm::smoothstep(40000.0f, 70000.0f, R.alt);
        float vol = R.thr_vis * air * 2.4f / (1.0f + std::pow(dist / 260.0f, 1.25f));
        if (R.stage == 2 && R.warp > 1.5f) vol = 0.0f;
        vol = std::min(vol, 1.6f);
        const glm::vec3 sp = eye + glm::normalize(glm::vec3(R.pos - glm::dvec3(eye)) + glm::vec3(0.0f, 1e-3f, 0.0f)) * std::min(dist, 60.0f);
        if (vol < 0.004f) {
            for (auto& h : R.voice) if (h) { world_sound_->stop_voice(h, 0.6f); h = 0; }
        } else {
            for (int i = 0; i < 2; ++i) {
                if (!R.voice[i] || !world_sound_->voice_playing(R.voice[i])) {
                    const bool second = (i == 1 && R.voice[1] == 0);
                    R.voice[i] = world_sound_->play_tracked(ClipID::RocketRoar, sp, vol, 1.0f, second ? 4.0f : 0.0f);
                } else {
                    world_sound_->set_voice(R.voice[i], sp, vol);
                }
            }
        }
        cam_shake::hold(view_shake_, cam_shake::trauma_of_rumble(R.thr_vis * air * 0.55f / (1.0f + std::pow(dist / 180.0f, 2.0f))));      // (engine/cam_shake.h: the one shake of the view)
    }
}

// ------------------------------------------------------------------ multiplayer
// The rocket on every machine: the flight is a fixed-step simulation (engine/rocket_sim.h) that
// gives the same flight everywhere from the same lift-off, so only its clock travels. The machine
// whose button was pressed sends Event::Rocket (reliable) at once and every 2 s while it counts or
// flies: the stage, the seconds left of the count or the seconds of flight, and the time warp.
// Another machine starts its count there, or - joined late, or behind / ahead by more than the
// link explains - brings its own simulation to that moment (stepped forward; from lift-off
// again if it is ahead). VIBE_LOG_ROCKET_NET=1 logs every word sent and received.
void VulkanEngine::rocket_net_send() {
    Rocket& R = rocket_;
    R.net_sync_t = 2.0f;
    if (!net_ || !R.net_owner || (R.stage != 1 && R.stage != 2)) return;
    net::Event e{};
    e.kind = net::Event::Rocket; e.from = net_->id();
    e.a[0] = float(R.stage);
    e.a[1] = R.stage == 1 ? R.countdown : float(R.sim.t + R.acc);
    e.a[2] = R.warp;
    net_->send_event(e);
    static const bool lg = std::getenv("VIBE_LOG_ROCKET_NET") != nullptr;
    if (lg) log::infof("[rocket] net: sent stage %d, %.2f s, warp %.1f", R.stage, double(e.a[1]), double(e.a[2]));
}

void VulkanEngine::rocket_net_event(const net::Event& e) {
    if (!launch_site_placed_) return;
    Rocket& R = rocket_;
    RocketSim& S = R.sim;
    const int stage = int(std::lround(e.a[0]));
    const float val = e.a[1], warp = e.a[2];
    if (!std::isfinite(val) || !std::isfinite(warp) || val < 0.0f || val > 1.0e6f || (stage != 1 && stage != 2)) return;
    static const bool lg = std::getenv("VIBE_LOG_ROCKET_NET") != nullptr;
    if (R.net_owner) return;                         // (both pressed: each keeps its own; the first word wins on the others)
    const bool on_mount = R.stage == 0 && (S.phase == RocketSim::Pad || S.phase == RocketSim::Landed);
    if (stage == 1) {
        if (!(on_mount || (R.stage == 1 && R.net_from == e.from))) return;
        if (R.stage == 0) {
            if (audio_) world_sound_->play_at(ClipID::Beep, launch_button_, 0.8f, 0.0f, 0.0f);
            if (net_) mp_feed(net_->name_of(e.from) + " started the rocket's count");
            log::infof("[rocket] the count, from another player: T-%.1f", double(val));
        }
        R.stage = 1; R.countdown = val; R.beep_at = std::clamp(int(std::ceil(val)), 1, 10);
        R.net_from = e.from;
        if (lg) log::infof("[rocket] net: count %.2f s from %u", double(val), e.from);
        return;
    }
    // In flight. (about a tenth of a second on the way: at the flight's warp)
    const double target = double(val) + 0.1 * double(std::max(warp, 1.0f));
    const double tol = 0.5 + 0.6 * double(std::max(warp, R.warp));
    bool from_start = false;
    if (R.stage != 2) {
        if (R.stage == 3 && R.net_from != e.from) return;          // (ours was lost; this is somebody else's)
        from_start = true;
    } else if (S.t > target + tol) from_start = true;               // ahead: from the lift-off again
    else if (S.t > target - tol) { R.net_from = e.from; return; }   // in step
    if (from_start) {
        S.reset(S.rs);
        S.liftoff();
        R.stage = 2; R.trail.clear();
        R.thr_vis = std::max(R.thr_vis, 0.5f);
        log::infof("[rocket] the flight, from another player: joined at T+%.1f s", target);
    }
    int steps = 0;
    while (S.t < target && S.phase != RocketSim::Landed && S.phase != RocketSim::Crashed && steps < 400000) { S.step(); ++steps; }
    R.px = S.x; R.py = S.y; R.pux = S.ux; R.puy = S.uy;
    R.acc = 0.0; R.warp = std::clamp(warp, 1.0f, 60.0f);
    R.first = true;                                                   // (no motion vectors across the jump)
    R.net_from = e.from;
    if (lg) log::infof("[rocket] net: flight at T+%.2f s (asked %.2f, %d steps%s)", S.t, target, steps, from_start ? ", from lift-off" : "");
}

// The rocket as the camera sees it: its transform, or `false` when it is out of sight.
bool VulkanEngine::rocket_view(glm::dvec3 pos, glm::vec3 axis, glm::vec3 eye, glm::mat4& model, float& scale, glm::vec3* rel_out) const {
    const glm::dvec3 rel = pos - glm::dvec3(eye);
    const double d = glm::length(rel);
    scale = 1.0f;
    glm::vec3 at = glm::vec3(pos);
    const double lim = 0.9 * double(object_far_);
    if (d > lim) {
        // Behind the planet? (a sphere through the sea, its centre straight below the pad)
        const glm::dvec3 c(double(eye.x), -RocketSim::kPlanetR, double(eye.z));        // (the planet's centre: straight below the eye)
        const glm::dvec3 dir = rel / d, oc = glm::dvec3(eye) - c;
        const double rsea = RocketSim::kPlanetR + double(rt_.water_level);
        const double b = glm::dot(oc, dir), cc = glm::dot(oc, oc) - rsea * rsea;
        const double disc = b * b - cc;
        if (disc > 0.0) { const double t0 = -b - std::sqrt(disc); if (t0 > 0.0 && t0 < d) return false; }
        scale = float(lim / d);
        at = eye + glm::vec3(dir * lim);
        if (rel_out) *rel_out = glm::vec3(dir * lim);
    } else if (rel_out) {
        *rel_out = glm::vec3(rel);
    }
    const glm::vec3 y = glm::normalize(axis), z(0.0f, 0.0f, 1.0f);
    const glm::vec3 x = glm::normalize(glm::cross(y, z));
    model = glm::mat4(glm::vec4(x * scale, 0.0f), glm::vec4(y * scale, 0.0f), glm::vec4(z * scale, 0.0f), glm::vec4(at, 1.0f));
    return true;
}

void VulkanEngine::draw_rocket(VkCommandBuffer cmd, const glm::mat4& vp, const glm::mat4& prev_vp,
                               bool depth_only, VkPipelineLayout shadow_layout) {
    if (rocket_parts_.empty() || rocket_.stage == 3) return;
    const Rocket& R = rocket_;
    const glm::vec3 eye = current_frame_view_.eye_pos;
    glm::mat4 model, prev_model; float s = 1.0f, ps = 1.0f;
    glm::vec3 rel(0.0f), prel(0.0f);
    if (!rocket_view(R.pos, R.axis, eye, model, s, &rel)) return;
    if (!rocket_view(R.prev_pos, R.prev_axis, eye, prev_model, ps, &prel)) { prev_model = model; prel = rel; }
    // Far from the origin (riding along in orbit) a float world position is metres coarse and
    // view-projection x model cancels badly: draw relative to the eye instead.
    const bool far_eye = !shadow_layout && glm::length(eye) > 20000.0f;
    glm::mat4 mvp_rel(1.0f), pmvp_rel(1.0f);
    if (far_eye) {
        const glm::mat4 vr = current_frame_view_.proj * glm::mat4(glm::mat3(current_frame_view_.view));
        glm::mat4 m = model, pm = prev_model;
        m[3] = glm::vec4(rel, 1.0f); pm[3] = glm::vec4(prel, 1.0f);
        mvp_rel = vr * m; pmvp_rel = vr * pm;
    }
    if (shadow_layout && s < 1.0f) return;               // (a far proxy casts no shadow here)
    if (s < 1.0f) {
        // Landscape in the way? March the line of sight over the ground the CPU knows.
        const glm::vec3 to = glm::vec3(R.pos - glm::dvec3(eye));
        const float d = glm::length(to);
        const glm::vec3 dir = to / d;
        const float reach = std::min(d, 12000.0f);
        for (float t = 60.0f; t < reach; t += 40.0f + t * 0.03f) {
            const glm::vec3 p = eye + dir * t;
            if (p.y > 400.0f && dir.y > 0.0f) break;
            if (p.y < sample_terrain_height(p.x, p.z)) return;
        }
    }
    const bool tex_on = rt_.textures_enabled;
    const float night = 1.0f - glm::smoothstep(4.0f, 16.0f, rt_.sun_pitch_deg);
    VkDeviceSize off = 0;
    for (size_t i = 0; i < rocket_parts_.size(); ++i) {
        const CastleMeshGpu& g = rocket_parts_[i];
        vkCmdBindVertexBuffers(cmd, 0, 1, &g.mesh.vertex_buffer, &off);
        vkCmdBindIndexBuffer(cmd, g.mesh.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        if (shadow_layout) {
            const glm::mat4 mvp = vp * model;
            vkCmdPushConstants(cmd, shadow_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4), &mvp);
        } else {
            PushConstants pc{};
            pc.mvp = far_eye ? mvp_rel : vp * model;
            pc.model = model;
            pc.prev_mvp = far_eye ? pmvp_rel : prev_vp * prev_model;
            pc.grass_params = glm::vec4(-1.0f, 0.0f, 0.0f, -1.0f);      // static-mesh mode, vertex UVs, flat
            if (!depth_only) {
                pc.color = glm::vec4(tex_on ? g.tint : g.fallback, 1.0f);
                pc.tex_params = tex_on ? glm::vec4(float(g.tex_albedo), float(g.tex_normal), 1.0f, 0.0f) : glm::vec4(-1.0f, -1.0f, 1.0f, 0.0f);
                glm::vec3 em(0.0f);
                if (rocket_part_glow_[i]) em = glm::vec3(9.0f, 5.0f, 2.2f) * R.thr_vis;             // the bells' insides
                // Entry: the air in front of the engines glows; so does the skirt.
                const float heat = R.stage == 2 ? float(glm::clamp(R.sim.heat, 0.0, 1.0)) : 0.0f;
                if (heat > 0.02f && R.sim.phase == RocketSim::Entry) em += glm::vec3(2.2f, 0.7f, 0.25f) * heat * 0.25f;
                // far away a lit rocket is a point of light: keep it visible by day and night
                if (s < 0.2f) em += glm::vec3(pc.color) * glm::mix(0.6f, 0.05f, night);
                pc.emissive = glm::vec4(em, 0.0f);
            }
            vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
        }
        vkCmdDrawIndexed(cmd, g.mesh.index_count, 1, 0, 0, 0);
    }
}

// Exhaust, smoke and glow, as ribbons for the FX pass (fx.cpp render_fx).
void VulkanEngine::rocket_build_fx(glm::vec3 eye, float px_ang, std::vector<RocketFxStrip>& strips,
                                   std::vector<RocketFxFlash>& flashes) const {
    if (!launch_site_placed_) return;
    const Rocket& R = rocket_;
    const float now = static_cast<float>(glfwGetTime());
    const float lim = 0.9f * object_far_;
    // A point as the camera sees it (far points are pulled in along the line of sight).
    auto see = [&](glm::dvec3 p, float& s) {
        const glm::dvec3 rel = p - glm::dvec3(eye);
        const double d = glm::length(rel);
        s = d > double(lim) ? float(double(lim) / d) : 1.0f;
        return eye + glm::vec3(rel * double(s));
    };
    auto min_w = [&](glm::vec3 p, float w, float px) { return std::max(w, glm::distance(p, eye) * px_ang * px); };

    glm::mat4 model; float rs = 1.0f;
    const bool seen = R.stage != 3 && rocket_view(R.pos, R.axis, eye, model, rs);

    // ---- the exhaust ----
    if (seen && R.thr_vis > 0.01f) {
        const float k = R.thr_vis;
        const float vac = glm::smoothstep(8000.0f, 60000.0f, R.alt);            // the plume opens out as the air thins
        const float flick = 0.9f + 0.1f * std::sin(now * 61.0f) * std::sin(now * 37.0f + 1.3f);
        float s0;
        const glm::vec3 e0 = see(R.pos - glm::dvec3(R.axis) * 1.0, s0);
        const glm::vec3 back = -R.axis;
        const float len = (70.0f + 150.0f * vac) * k * flick * s0;
        const float w0 = (4.2f + 16.0f * vac) * s0;
        auto beam = [&](float l0, float l1, float w, float inten, glm::vec3 tint) {
            RocketFxStrip st; st.kind = 1; st.tint = tint;
            const int n = 6;
            for (int i = 0; i <= n; ++i) {
                const float f = float(i) / float(n), l = l0 + (l1 - l0) * f;
                const glm::vec3 p = e0 + back * l;
                st.p.push_back(p);
                st.w.push_back(min_w(p, w * (1.0f + (0.9f + 2.0f * vac) * f) * (1.0f - 0.55f * f * f), 1.5f));
                st.a.push_back(inten * (1.0f - f) * (1.0f - f) * (i == 0 ? 0.6f : 1.0f));
            }
            strips.push_back(std::move(st));
        };
        beam(0.0f, len, w0 * 1.25f, 1.5f * k * (1.0f - 0.8f * vac), glm::vec3(1.0f, 0.42f, 0.12f));      // the orange body
        beam(0.0f, len * 0.55f, w0 * 0.75f, 2.6f * k * (1.0f - 0.7f * vac), glm::vec3(1.0f, 0.74f, 0.42f));   // the bright core
        beam(0.0f, len * 0.22f, w0 * 0.5f, 3.2f * k, glm::vec3(0.75f, 0.80f, 1.0f));                      // shock-hot at the nozzles
        // glare
        flashes.push_back({ e0 + back * (2.0f * s0), min_w(e0, (11.0f + 4.0f * vac) * s0 * (0.5f + 0.5f * k), 6.0f) * flick,
                            glm::vec3(1.0f, 0.62f, 0.30f) * (1.5f * k * (1.0f - 0.7f * vac)) });
    }
    // ---- entry: a streak of glowing air ----
    if (seen && R.stage == 2 && R.sim.phase == RocketSim::Entry && R.sim.heat > 0.02) {
        const float h = float(glm::clamp(R.sim.heat, 0.0, 1.0));
        float s0;
        const glm::vec3 e0 = see(R.pos, s0);
        const glm::vec3 vdir = glm::normalize(glm::vec3(float(R.sim.vx), float(R.sim.vy), 0.0f));
        RocketFxStrip st; st.kind = 1; st.tint = glm::vec3(1.0f, 0.55f, 0.25f);
        const float len = (400.0f + 2600.0f * h) * s0;
        for (int i = 0; i <= 8; ++i) {
            const float f = float(i) / 8.0f;
            const glm::vec3 p = e0 - vdir * (len * f) + vdir * (20.0f * s0);
            st.p.push_back(p);
            st.w.push_back(min_w(p, (9.0f + 40.0f * f) * s0, 2.0f + 3.0f * h));
            st.a.push_back(1.5f * h * (1.0f - f) * (1.0f - f));
        }
        strips.push_back(std::move(st));
        flashes.push_back({ e0 + vdir * (30.0f * s0), min_w(e0, 34.0f * s0, 5.0f + 7.0f * h), glm::vec3(1.0f, 0.7f, 0.45f) * (1.5f * h) });
    }
    // ---- the smoke trail ----
    const bool fx_home = globe::current().home;
    if (fx_home && R.trail.size() >= 2) {
        RocketFxStrip st; st.kind = 0; st.tint = glm::vec3(0.93f, 0.92f, 0.90f);
        for (const auto& tp : R.trail) {
            const float age = now - tp.t;
            const float thin = 1.0f - glm::smoothstep(20000.0f, 45000.0f, tp.alt);
            const float amt = glm::length(tp.v) / 30.0f;             // 0.12 .. 1
            // the exhaust is thrown back, slows in the air, drifts with the wind and spreads
            const glm::vec3 wp = tp.p + tp.v * (1.0f - std::exp(-age * 0.7f)) / 0.7f + wind_vel_ * (0.5f * age) +
                                 glm::vec3(hash1(tp.t * 3.1f) - 0.5f, 0.15f, hash1(tp.t * 7.7f) - 0.5f) * (age * 1.2f);
            float s;
            const glm::vec3 p = see(glm::dvec3(wp), s);
            st.p.push_back(p);
            // (about half as wide as it was: at a minute old the trail was 400 m across. And it has
            // thinned to nothing by the time its oldest samples are dropped - the tail used to be
            // cut off, still a fifth opaque, twelve seconds of trail at a time.)
            st.w.push_back(min_w(p, (6.0f + 9.0f * std::sqrt(age) + 0.25f * age) * (0.35f + 0.65f * amt) * s, 1.0f));
            const float life = glm::clamp(1.0f - age / 80.0f, 0.0f, 1.0f);
            st.a.push_back(life * life * std::min(1.0f, age * 1.5f) * (0.25f + 0.75f * thin) * (0.3f + 0.7f * amt) * 0.95f);
        }
        strips.push_back(std::move(st));
    }
    // ---- clouds round the pad ----
    if (fx_home && R.pad_smoke_k > 0.005f && R.pad_smoke_t0 >= 0.0f && !gpup::on()) {     // (GPU particles: tick_rocket's exhaust makes them)
        const float age = now - R.pad_smoke_t0;                // since the engines lit
        const float fade = R.pad_smoke_k;
        const glm::vec3 c = launch_pad_ + glm::vec3(0.0f, 1.5f, 0.0f);
        const int kJets = 12;
        for (int j = 0; j < kJets; ++j) {
            const float a = 6.2831853f * (float(j) + 0.37f * hash1(float(j) * 5.3f)) / float(kJets);
            const glm::vec3 dir(std::cos(a), 0.0f, std::sin(a));
            const float reach = (60.0f + 60.0f * hash1(float(j) + 9.0f)) * (1.0f - std::exp(-age * 0.22f)) + 14.0f;
            RocketFxStrip st; st.kind = 0; st.tint = glm::vec3(0.90f, 0.89f, 0.87f);
            const int n = 9;
            for (int i = 0; i <= n; ++i) {
                const float f = float(i) / float(n);
                const float r = 9.0f + reach * f;
                const float billow = std::sin(now * 0.7f + float(j) * 2.1f + f * 5.0f);
                const float up = (3.0f + 26.0f * f * f) * (1.0f - std::exp(-age * 0.15f)) + 2.5f * billow * f;
                float s;
                const glm::vec3 p = see(glm::dvec3(c + dir * r + glm::vec3(0.0f, up, 0.0f) + wind_vel_ * (0.15f * age * f)), s);
                st.p.push_back(p);
                st.w.push_back((7.0f + 24.0f * f + 1.5f * billow) * s * (0.6f + 0.4f * std::min(1.0f, age * 0.3f)));
                st.a.push_back(fade * (i == 0 ? 0.0f : 1.0f) * (1.0f - f * f) * 0.95f);       // (thins to nothing at the tip)
            }
            strips.push_back(std::move(st));
        }
        // the column standing over the mount
        RocketFxStrip st; st.kind = 0; st.tint = glm::vec3(0.88f, 0.87f, 0.85f);
        for (int i = 0; i <= 6; ++i) {
            const float f = float(i) / 6.0f;
            float s;
            const glm::vec3 p = see(glm::dvec3(c + glm::vec3(0.0f, f * 55.0f * (1.0f - std::exp(-age * 0.12f)), 0.0f) + wind_vel_ * (0.4f * age * f * f)), s);
            st.p.push_back(p); st.w.push_back((24.0f + 16.0f * f) * s); st.a.push_back(fade * (1.0f - f) * 0.8f);
        }
        strips.push_back(std::move(st));
    }
}

// ------------------------------------------------------------------ HUD
void VulkanEngine::draw_rocket_hud() {
    if (!launch_site_placed_) return;
    const Rocket& R = rocket_;
    const RocketSim& S = R.sim;
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const float s = glm::clamp(H / 1080.0f, 0.6f, 2.5f);
    ImFont* fs = font_hud_ ? font_hud_ : ImGui::GetFont();
    ImFont* fb = font_hud_big_ ? font_hud_big_ : ImGui::GetFont();
    const ImU32 kDim = hud::kSoft, kWhite = hud::kText;      // (the look: ui/hud_style.h)
    auto text = [&](ImFont* f, float px, ImVec2 p, ImU32 col, const char* t) { hud::text(dl, f, px, p, col, t); };
    auto centred = [&](ImFont* f, float px, float cx, float y, ImU32 col, const char* t) {
        const ImVec2 sz = f->CalcTextSizeA(px, 1e9f, 0.0f, t);
        text(f, px, ImVec2(cx - sz.x * 0.5f, y), col, t);
    };
    const float now = static_cast<float>(glfwGetTime());
    char buf[96];

    // The prompt at the button.
    if (state_ == State::Playing && R.stage == 0 && rocket_button_in_reach()) {
        hud::key_prompt(dl, fs, s, W * 0.5f, H * 0.62f, bind_label(Action::Use).c_str(), "LAUNCH");      // (the key or the controller's button it is bound to: menu, Controls)
    }
    // The count.
    if (R.stage == 1) {
        const int n = std::max(0, int(std::ceil(R.countdown)));
        std::snprintf(buf, sizeof(buf), "T-%d", n);
        const float pulse = 1.0f + 0.08f * (1.0f - glm::fract(R.countdown));
        centred(fb, 120.0f * s * pulse, W * 0.5f, H * 0.16f, R.countdown < 3.0f ? hud::kBad : kWhite, buf);
        centred(fs, 24.0f * s, W * 0.5f, H * 0.16f + 132.0f * s, kDim, R.countdown < 3.0f ? "IGNITION" : "LAUNCH SEQUENCE");
        centred(fs, 19.0f * s, W * 0.5f, H * 0.16f + 166.0f * s, kDim, R.cam ? "C   BACK TO THE GROUND" : "C   ROCKET CAMERA");
        return;
    }
    const bool show = R.stage == 2 || (R.stage != 1 && R.landed_t > 0.0f && now - R.landed_t < 14.0f);
    if (!show) return;

    // Mission panel (top right): phase, clock, and the flight's numbers.
    const float x1 = W - 34.0f * s, x0 = x1 - 400.0f * s, y0 = 150.0f * s, y1 = y0 + 318.0f * s;
    hud::panel(dl, ImVec2(x0, y0), ImVec2(x1, y1), s);
    const int ph = R.stage == 3 ? int(RocketSim::Crashed) : int(S.phase);
    text(fs, 26.0f * s, ImVec2(x0 + 18.0f * s, y0 + 14.0f * s), ph == RocketSim::Crashed ? hud::kBad : kDim, phase_name(ph));
    const int tt = int(S.t);
    std::snprintf(buf, sizeof(buf), "T+%02d:%02d:%02d", tt / 3600, (tt / 60) % 60, tt % 60);
    text(fb, 44.0f * s, ImVec2(x0 + 18.0f * s, y0 + 44.0f * s), kWhite, buf);
    if (R.warp > 1.05f) {
        std::snprintf(buf, sizeof(buf), "TIME x%d", int(R.warp + 0.5f));
        const ImVec2 sz = fs->CalcTextSizeA(20.0f * s, 1e9f, 0.0f, buf);
        text(fs, 20.0f * s, ImVec2(x1 - 18.0f * s - sz.x, y0 + 18.0f * s), kDim, buf);
    }
    auto row = [&](int i, const char* k, const char* v) {
        const float y = y0 + 104.0f * s + float(i) * 30.0f * s;
        text(fs, 19.0f * s, ImVec2(x0 + 18.0f * s, y + 3.0f * s), kDim, k);
        const ImVec2 sz = fs->CalcTextSizeA(25.0f * s, 1e9f, 0.0f, v);
        text(fs, 25.0f * s, ImVec2(x0 + 222.0f * s - sz.x + 30.0f * s, y), kWhite, v);
    };
    if (S.alt < 10000.0) std::snprintf(buf, sizeof(buf), "%.0f m", std::max(S.alt, 0.0)); else std::snprintf(buf, sizeof(buf), "%.1f km", S.alt / 1000.0);
    row(0, "ALTITUDE", buf);
    std::snprintf(buf, sizeof(buf), "%.0f km/h", S.speed * 3.6);
    row(1, "SPEED", buf);
    const double dr = std::abs(S.downrange());
    if (dr < 10000.0) std::snprintf(buf, sizeof(buf), "%.0f m", dr); else std::snprintf(buf, sizeof(buf), "%.0f km", dr / 1000.0);
    row(2, "FROM THE PAD", buf);
    std::snprintf(buf, sizeof(buf), "%.1f g", S.gload);
    row(3, "LOAD", buf);
    std::snprintf(buf, sizeof(buf), "%.1f %%", S.propellant() * 100.0);
    row(4, "PROPELLANT", buf);
    std::snprintf(buf, sizeof(buf), "%d %%", int(S.throttle * 100.0 + 0.5));
    row(5, "THRUST", buf);
    // The planet and where the rocket is round it (the pad on top).
    {
        const float cx = x1 - 70.0f * s, cy = y0 + 196.0f * s, pr = 44.0f * s;
        dl->AddCircleFilled(ImVec2(cx, cy), pr, IM_COL32(28, 52, 84, 230), 48);
        dl->AddCircle(ImVec2(cx, cy), pr, IM_COL32(120, 170, 220, 200), 48, 1.5f * s);
        dl->AddCircle(ImVec2(cx, cy), pr * float((RocketSim::kPlanetR + RocketSim::kOrbitAlt) / RocketSim::kPlanetR) + 3.0f * s,
                      IM_COL32(255, 255, 255, 50), 48, 1.0f * s);
        dl->AddTriangleFilled(ImVec2(cx, cy - pr - 1.0f * s), ImVec2(cx - 4.0f * s, cy - pr - 9.0f * s), ImVec2(cx + 4.0f * s, cy - pr - 9.0f * s), kWhite);
        const float a = float(S.angle());
        const float rr = pr * float((RocketSim::kPlanetR + std::max(S.alt, 0.0)) / RocketSim::kPlanetR) + 3.0f * s * float(std::min(S.alt / RocketSim::kOrbitAlt, 1.0));
        dl->AddCircleFilled(ImVec2(cx + std::sin(a) * rr, cy - std::cos(a) * rr), 4.0f * s, kWhite, 12);
    }
    if (R.stage == 0 && S.phase == RocketSim::Landed)
        centred(fs, 22.0f * s, (x0 + x1) * 0.5f, y1 - 34.0f * s, kWhite, "BACK ON THE MOUNT");
    else if (R.stage == 2)
        centred(fs, 19.0f * s, (x0 + x1) * 0.5f, y1 - 30.0f * s, kDim, R.cam ? "C   BACK TO THE GROUND" : "C   ROCKET CAMERA");
}

}  // namespace vibe
