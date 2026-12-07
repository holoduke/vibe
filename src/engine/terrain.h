#pragma once

// Phase 1 procedural heightmap terrain. One non-streaming region; the
// streaming chunk manager arrives in Phase 2 (see docs/terrain_plan.md).
//
// Coordinate convention:
//   - World +Y is up.
//   - The heightmap grid spans [-extent/2, +extent/2] in X and Z.
//   - height[ix, iz] is the world Y at the cell center.

#include "engine/mesh.h"
#include "engine/river_channel.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <cmath>

#include <cstdint>
#include <vector>

namespace vibe {

struct HeightmapParams {
    int   dim         = 256;     // grid cells per side; vertex grid is dim+1.
    float cell_size   = 4.0f;    // world meters per cell. dim*cell_size = total side.
    int   seed        = 1337;
    float frequency   = 0.0024f; // base fBM frequency (1/m).
    int   octaves     = 6;
    float lacunarity  = 2.05f;
    float gain        = 0.5f;
    float height_scale = 80.0f;  // amplitude.
    // Plateau: a rectangular region forced to a constant height. Used so
    // the castle has a flat foundation regardless of the noise. Disable
    // by setting plateau_extent to zero.
    glm::vec2 plateau_center = glm::vec2(0.0f, 0.0f);
    glm::vec2 plateau_extent = glm::vec2(40.0f, 40.0f); // half-extent
    float     plateau_height = 12.0f;
    float     plateau_blend  = 12.0f;  // smoothstep falloff width
    float     water_level    = 20.9f;  // the river is cut to below this
};

struct Heightmap {
    int   dim   = 0;
    float cell  = 0.0f;
    float origin_x = 0.0f; // world X of grid index 0
    float origin_z = 0.0f; // world Z of grid index 0
    std::vector<float> heights; // (dim+1) * (dim+1)

    int   width()  const { return dim + 1; }
    int   height() const { return dim + 1; }
    float at(int ix, int iz) const {
        return heights[static_cast<size_t>(iz) * static_cast<size_t>(width()) + static_cast<size_t>(ix)];
    }
    float side() const { return static_cast<float>(dim) * cell; }
    // World-space sample at arbitrary (x, z) via bilinear interpolation.
    // Returns 0 if outside the grid (caller decides what to render there).
    float sample_world(float x, float z) const;
};

// FBM heightmap that mirrors the shader's terrain_raymarch.frag exactly:
// 9-octave value-noise FBM with derivative-erosion, ~37° per-octave
// rotation, plateau blend toward p.plateau_height inside the gameplay
// plateau footprint. Used so physics / grass / chunked mesh / BLAS share
// the visible surface when rt_.terrain_raymarch_enabled. Multi-threaded
// — ~38 M FBM evaluations at 2048² takes ~2-3 s on a desktop CPU.
Heightmap generate_heightmap_raymarch(const HeightmapParams& p);

// Height offset from the CPU heightmap (bilinear 9-octave FBM) to the
// surface the raymarcher draws near the camera (`octaves` FBM octaves).
// Used to sit ground clutter on the raymarched terrain.
float raymarch_fine_correction(const Heightmap& hm, const HeightmapParams& p,
                               float x, float z, int octaves);

// The close-range ground relief terrain_raymarch.frag's rm_ground_detail()
// raises the surface by (rills, side cracks, sand ripples; the dirt
// texture's displacement taken at its mean), BEFORE the distance fade and
// the road mask. Always >= 0: up to ~0.25 m. Small plants are lifted by it
// so the relief doesn't swallow them near the camera.
float raymarch_ground_relief(float x, float z, float h, float water_level);

// Ground height of the wider world at (x, z): the landscape formula (`octaves` as the
// raymarcher uses) through the world map - the CPU's copy of shaders/world_map.glsl
// wm_height. For everything outside the baked home tile: walking, flying low, placing things.
float world_ground_height(float x, float z, float water_level, int octaves);
// THE GROUND AS DRAWN (2026-12-07, the owner: "around the fuel station's concrete block, grass is in the air. the
// terrain is much lower"): world_ground_height without the level's `unseen` ground shapes (assets/world/home.places:
// walked on, not drawn - the station's terrace stands on its own walls over the slope, and its 22 m blend raised the
// walked ground up to metres over the drawn slope round the plot). Whatever is DRAWN standing on the ground - grass
// (the near ground's bake), trees, bushes, rock formations, the patch terrain's bounds - takes this; what WALKS or
// DRIVES on the ground (people, cars, the physics) keeps world_ground_height. Equal everywhere but near an unseen shape.
float world_drawn_ground_height(float x, float z, float water_level, int octaves);
// The same without the highways' shelf (engine/highway.h builds its lines from this).
float world_ground_height_natural(float x, float z, float water_level, int octaves);
// While set (on the calling thread), the ground is worked out WITHOUT the service station's
// terrace. The highway plans its route and takes its heights from the land (highway.cpp
// build): with the terrace in that land, moving the station by a few metres sent the road 20 m
// off its course. The road was there first; the station is built beside it.
void world_ground_without_station(bool on);
// The landscape formula's land / sea value at a place in home's chart (0 at the waterline,
// rising inland).
float world_continent_home(float x, float z);
// The same at a place in the CURRENT chart (shaders: rm_continent; any chart), and its distance
// from home (m; shaders: rm_home_dist - 1e9 on a chart beyond home's rules, globe::Ring).
float world_continent_at(float x, float z);
float world_home_distance(float x, float z);
// The river (the formula's wm::river): its course from the spring by the castle to its mouth,
// and the slow sideways wander of the whole channel - the channel's middle lies at a course
// point less the wander there. For what is laid out along it (highway.cpp: the castle lane).
int       world_river_course(const glm::vec2*& pts);
glm::vec2 world_river_wander(glm::vec2 wp);
// The river's natural channel: engine/river_channel.h (world_river_channel, world_river_centre).

// The natural ground at a point of the planet (unit vector G), by the sphere's formula and
// without any site's shaping: for choosing where a site goes.
float world_natural_height(const glm::dvec3& G, float water_level, int octaves);

// Where woods grow, 0..1 (shaders/world_map.glsl wm_forest): the rule trees beyond the home
// tile are placed by and the far landscape is coloured by. `ny`: the ground normal's y.
float world_forest(float x, float z, float h, float ny, float water_level);
// The home formula's woods at home coordinates, whichever chart the engine is in (the streamed
// woods use it as a noise for their old-growth patches).
float world_forest_flat(float hx, float hz, float h, float ny, float water_level);
// Metres from a place in the current chart to the nearest highway's centre line (1e9: none near).
float world_highway_distance(float x, float z);
// In a cut track's earthwork (its bed, ditch, cut bank or fill; highway.h in_track_works), `margin` metres more round it:
// what grows or lies on the land keeps off it. Chart coordinates.
bool world_track_works(float x, float z, float margin = 0.0f);
// Whether a place in the current chart lies on a site's own ground (nothing is planted there by rule).
bool world_site_clearing(float x, float z);
// The launch site: the centre and level of its terrace (shaders/world_map.glsl wm_pad_c / wm_pad_h).
constexpr float kLaunchSiteX = 1500.0f, kLaunchSiteZ = 830.0f, kLaunchSiteH = 36.0f;
// (2026-12-02: the site was moved 100 m inland - room for an access road with a guarded gate. THE COAST ROAD
//  STAYS: it was planned round a pad at x = 1600, and that is still what highway.cpp plans it round; the old
//  terrace stays in assets/world/home.places as well - the road's ground is part of its plan.)
constexpr float kLaunchRoadX = 1600.0f;
// The service station on the coast highway (tools/gasstation; vk_engine/gasstation.cpp): the
// middle of its plot and the level of its terrace, and the terrace's rectangle (x0, z0, x1,
// z1) - shaders/world_map.glsl wm_st_rect / wm_st_h: keep in step.
// The car park at the castle lane's end (highway.cpp build_castle_lane; world.cpp cuts its
// terrace into the home tile; rocket.cpp place_castle_parking builds it): on the knoll east
// of the stone bridge's far end. x0, z0, x1, z1.
constexpr float kCastlePark[4] = { 100.0f, 324.0f, 126.0f, 346.0f };
constexpr float kStationX = 1616.0f, kStationZ = 545.0f, kStationH = 41.825f;
// The tower's plot (tools/tower/make_tower.py; rocket.cpp places it; the terrace: terrain.cpp wm::tower and
// shaders/world_map.glsl wm_tower - keep in step): level at kTowerH, met by the natural ground over 45 m.
// 3.3 km south of the launch pad, on the hill above the coast. x0, z0, x1, z1.
constexpr float kTowerX = 1768.0f, kTowerZ = 4096.0f, kTowerH = 66.0f;
// (the GROUND of the plot lies 45 cm under that: everything on it is paved, and a slab a few centimetres
//  over the terrain lets its stones, relief and grass through - the rule of every paved place)
constexpr float kTowerGround = kTowerH - 0.45f;
constexpr float kTowerRect[4] = { 1684.0f, 4020.0f, 1878.0f, 4172.0f };
// The hospital's plot (tools/hospital/make_hospital.py; rocket.cpp places it; npc/medic.h runs its
// ambulances): north of the tower's, touching it, at the same level - the tower's terrace runs on over it
// (terrain.cpp wm::tower, shaders/world_map.glsl wm_tower: keep in step). Its road comes in at the east
// edge's middle from the south highway (highway.cpp). x0, z0, x1, z1; the middle (the model's origin).
constexpr float kHospitalRect[4] = { 1720.0f, 3900.0f, 1878.0f, 4020.0f };
constexpr float kHospitalX = 1799.0f, kHospitalZ = 3960.0f;
constexpr float kStationRect[4] = { 1586.0f, 507.0f, 1643.0f, 583.0f };
// East of this x (the plot's edge and its kerb) the ground leaves the terrace's level and runs
// as a straight ramp to the road's verge: highway.cpp ground(), terrain_rm_noise_road.glsl
// rm_highway, tools/gasstation/make_gasstation.py ground_east - keep in step.
constexpr float kStationEdge = 1642.6f;

// The river's cut applied to a ground height h at (x, z) (shaders/world_map.glsl wm_river):
// h itself away from the river. For heights that did not come from the formula (a saved sculpt).
float world_river_cut(float h, float x, float z, float water_level);
// Distance (m) from the edge of the river's channel at (x, z): negative in the channel, the
// waterline lies about 5 m outside it. 1e9 away from the river (more than 120 m) and on any
// other part of the planet. For what grows on the banks (world_props.cpp, veg_stream.cpp).
float world_river_distance(float x, float z);

// Builds a single triangulated terrain mesh covering the whole heightmap.
// Used by the merged BLAS for ray traversal — RT shadows / GI / AO see
// the full-resolution surface regardless of raster LOD.
Mesh build_terrain_mesh(VkDevice device, VmaAllocator alloc, VkQueue queue,
                        uint32_t queue_family, const Heightmap& hm);

// CPU-baked sun-shadow map. For each heightmap cell, marches a ray
// toward `sun_dir` and tests whether the ray dips below the heightmap
// at any step. Result is a (width × height × 2) byte array, RG8
// interleaved: R = 0 lit / 255 shadowed, G = blocker distance along
// the sun ray (t / 400 m, 0-255; 0 where lit). Shaders run PCSS on
// it — penumbra width scales with G — while .r-only consumers
// (grass.vert, scatter.vert) keep the old binary semantics.
std::vector<uint8_t> bake_heightmap_shadow(const Heightmap& hm,
                                           glm::vec3 sun_dir);

// Bake a single rectangular tile [ix0..ix0+w) × [iz0..iz0+h) of the
// heightmap into `out_tile` (w*h*2 bytes, row-major RG8). Used by the
// progressive sun-change re-bake to amortize the work across frames
// and prioritize tiles near the camera. Cells outside the heightmap
// bounds are written as 0 (lit) — clamp at sample sites only.
void bake_heightmap_shadow_tile(const Heightmap& hm, glm::vec3 sun_dir,
                                int ix0, int iz0, int w, int h,
                                uint8_t* out_tile);

// Supersampled tile bake. tx0, tz0 are texel coords on a virtual
// `(hm.dim+1) * ss` × `(hm.dim+1) * ss` grid; the world XZ for each
// texel is `origin + (tx + 0.5) * (cell / ss)` so the bake captures
// sub-cell shadow precision (smoother edges, finer medium/far
// detail). Heights are sampled via Heightmap::sample_world (bilinear)
// — no extra heightmap data needed. ss must be ≥ 1.
void bake_heightmap_shadow_tile_ss(const Heightmap& hm, glm::vec3 sun_dir,
                                    int tx0, int tz0, int w, int h, int ss,
                                    uint8_t* out_tile);

// Raster terrain is the quadtree CDLOD path (engine/terrain_clod.h) —
// the chunk-stride LOD system is gone. TerrainChunk survives ONLY as
// the argument shape for rebuild_chunk_vertices, which the sculpt
// pipeline uses to rewrite the FULL BLAS mesh's vertex buffer in place
// (the BLAS holds the buffer's device address, so the buffer must be
// updated, not recreated).
struct TerrainChunk {
    Mesh mesh{};                       // VBO being rewritten (not owned)
    int cx = 0, cz = 0;
    int origin_ix = 0, origin_iz = 0;  // first heightmap sample
    int sample_dim = 0;                // samples per side
    int densify = 1;
    glm::vec3 aabb_min{0.0f};
    glm::vec3 aabb_max{0.0f};
    glm::vec3 center{0.0f};
};

// Rewrite a mesh's vertex buffer (positions + normals + skirts) from the
// (possibly sculpt-mutated) heightmap. Vertex layout matches
// build_terrain_mesh's output, so passing a TerrainChunk wrapping
// terrain_mesh_ with sample_dim = dim+1 refreshes the whole BLAS source
// mesh after a brush stroke.
void rebuild_chunk_vertices(VkDevice device, VmaAllocator alloc, VkQueue queue,
                            uint32_t queue_family,
                            const Heightmap& hm, TerrainChunk& c);

} // namespace vibe
