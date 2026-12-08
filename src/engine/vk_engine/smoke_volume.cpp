// TYRE SMOKE, the GPU side besides the particles themselves (docs/ARCHITECTURE.md "Car smoke", three rounds):
//
//   1. THE FLIPBOOK (2026-12-03): one puff over its life, baked from a small fluid simulation by
//      tools/smoke/make_flipbook.py into assets/smoke/tyre_puff.bin - 8 x 8 frames, three layers.
//      gpu_particles.frag draws a tyre-smoke particle with it. Its own texture (a 2D array), bound in
//      the particles' set (binding 16): not one of the scene's texture slots.
//   2. THE SMOKE VOLUME (2026-12-04; before: only "the air", 48 x 24 x 48 cells that carried the
//      particles): a fluid grid of 128 x 48 x 128 cells of 0.1 m that lies over the smoke round the
//      smoking car and holds the SMOKE ITSELF (shaders/smoke_fluid.comp: advection - MacCormack for
//      the smoke -, the wheels as turning solids that drag the air round and throw the smoke, the
//      road and the body as solids, heat that lifts, vorticity confinement, 12 pressure steps), on
//      its own clock of 1/60 s. A light volume at half the cells (the sun and the sky through the
//      smoke, the small lamps). Drawn by a ray march at half the render size (smoke_march.frag),
//      brought up into the FX pass with the depth in mind (smoke_up.frag), and given its own motion
//      vectors where it covers the picture (smoke_mv.frag). The particles' simulation reads the
//      grid's air (binding 15) and is carried by it; a tyre-smoke particle is hidden inside the grid
//      and shows where the grid ends (engine/smoke_volume.h inside_weight) - the hand-over.
//      engine/smoke_volume.h is what car_smoke.cpp tells it.
//   3. THE CLOUD (fourth round, 2026-12-04): a second, OUTER grid of the same cells at 0.4 m (51 x 19 x 51 m) that
//      lies over the cloud. The same passes run for it, one step for two of the inner grid's; where the inner grid
//      lies it is told what the inner grid holds, and the inner grid's inflow is its air. The march goes through
//      both (short steps in the inner grid, longer ones outside), lit through both light volumes. The ground under
//      the grids is a lattice of heights in the simulation's inputs (car_smoke.cpp fills engine/smoke_volume.h
//      FloorMap); the car's own tyre-smoke particles show only beyond the outer grid.
//
//   4. THE CASCADE (fifth round, 2026-12-04): a THIRD grid, the field (cells of 1.6 m, 205 x 77 x 205 m), so that what
//      a car lays while it drives, what hangs over a place and what OTHER cars make is the same simulated smoke; up
//      to 16 sources (any car's wheels) and 4 car bodies; the air corrected as the smoke is (MacCormack), small
//      eddies stirred into hot thick smoke, the smoke's swelling at the source, the wind's gusts; the grids rest one
//      by one (the finest first). The setting `smoke_detail` (0 low .. 3 ultra; VIBE_SMOKE_DETAIL wins) sets the
//      pressure steps, the air's correction, the march's steps and its picture's size.
//
// The setting `smoke_volume` (menu; VIBE_SMOKE_VOLUME=0|1 wins): 0 = particles only, as round two.
// VIBE_SMOKE_LOOK=0 the procedural billow (round one), 1 the flipbook (default when the file is there).
// VIBE_SMOKE_AIR=0 the vortons only (round one), 1 the grid only, 2 both (default).
// VIBE_LOG_SMOKE=1 says once a second what the grid does.
// VIBE_SMOKE_TUNE="k=v,k=v": the look's numbers without a build (see `tune()` below).
// VIBE_SMOKE_NO_MV=1: no motion vectors of its own (to compare a pan).
#include "engine/vk_engine/internal.h"
#include "engine/smoke_volume.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"
#include "engine/vk_engine/smoke_tracers_gpu.h"
#include "engine/log.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifndef VIBE_SHADER_DIR
#define VIBE_SHADER_DIR "shaders"
#endif

namespace vibe {

namespace {
using namespace smokevol;
enum { V0, V1, D0, D1, D2, P0, P1, CURL, LIGHT, LIGHT2, E0, E1, T0, kImages };      // (E0, E1: the second carried pattern + the turbulence, sixth round; T0: the dust and soot in the smoke, 2026-12-04 - advected through V1, free in passes 1-3)
constexpr int kSimImages = 8;               // V0 .. CURL: read and written by the passes; LIGHT, LIGHT2 written only
constexpr int kNoise = 64;
constexpr float kNoisePeriod = 2.5f;        // metres the noise tiles at as smoke_march.frag looks it up (x 0.4; the wisps x 1.2)
constexpr VkFormat kHalf = VK_FORMAT_R16G16B16A16_SFLOAT;

VkFormat fmt_of(int l) { return l == P0 || l == P1 ? VK_FORMAT_R16_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT; }
VkExtent3D ext_of(int l) {
    if (l == LIGHT || l == LIGHT2) return { uint32_t(kNX / kLightDiv), uint32_t(kNY / kLightDiv), uint32_t(kNZ / kLightDiv) };
    return { uint32_t(kNX), uint32_t(kNY), uint32_t(kNZ) };
}

// shaders/smoke_fluid.comp `In`
struct In {
    glm::vec4 w_centre_r[kMaxSources], w_axle_hw[kMaxSources], w_vel_spin[kMaxSources], w_patch_smoke[kMaxSources], w_throw_heat[kMaxSources];
    glm::vec4 lamp_pos_r[kMaxLamps], lamp_col[kMaxLamps];
    glm::vec4 box_c[kMaxBoxes], box_x[kMaxBoxes], box_z[kMaxBoxes], box_vel[kMaxBoxes];
    glm::vec4 floor_pl, par, par2, par3, par4, wind, sun, floor_org, car, fine_fade, par5;
    glm::vec4 dil, dil2, swirl, lamp_dir[kMaxLamps];
    glm::vec4 w_puff[kMaxSources];                                                     // x a source's puff now (eighth round: the CPU's clock)
    glm::vec4 roll_pos_g[kMaxRolls], roll_axis_r[kMaxRolls], roll_vel_l[kMaxRolls];   // the rolls (engine/smoke_volume.h Roll)
    glm::vec4 kinds;                                                                   // the kinds of smoke (engine/smoke_volume.h KindTune): x settle, y sink, z dust's dilution, w -
    glm::vec4 box_spin[kMaxBoxes];                                                     // x a body's turning (rad/s about up: engine/smoke_volume.h Box::spin)
    float hgt[kFloorN * kFloorN];
};
static_assert(kMaxSources == 16 && kMaxBoxes == 4 && kMaxLamps == 4 && kMaxRolls == 24, "smoke_fluid.comp In's arrays");
static_assert(kFloorN * kFloorN == 1024, "smoke_fluid.comp In.hgt is 256 vec4");
// shaders/smoke_volume.glsl `MarchU`
struct MarchU {
    glm::mat4 inv_vp, prev_vp;
    glm::vec4 org, ext, fwd, par, look, look2, wind_int, wind, albedo, sun_k, lamp_dir, fade, org2, ext2, misc, org3, ext3, fade3, seed, look3, torg, text;
    glm::vec4 kinds, dust_col, soot_col;        // x 1 = the grids hold dust or soot (2026-12-04); the dust's and the soot's albedo
    glm::vec4 cab_c[kMaxBoxes], cab_x[kMaxBoxes], cab_z[kMaxBoxes], cab_y[kMaxBoxes];      // THE CARS' BODIES (2026-12-08): no smoke is drawn inside one (smoke_march.frag sv_in_car)
};

// The numbers of the look and of the motion (VIBE_SMOKE_TUNE="rate=..,sigma=.." changes them for a run).
struct Tune {
    float buoy = 0.7f;          // m/s2 per unit of heat (seventh round: was 2 - tyre smoke is only warm, it spreads sideways at 1-3 m)
    float conf = 14.0f;         // vorticity confinement
    float conf2 = 14.0f;        // ... in the outer grid
    float conf3 = 10.0f;        // ... in the field
    Dilution dil;               // how the smoke goes away (smoke_volume.h; seventh round: one rule for all three grids)
    float roll = 0.25f;         // THE ROLLS off a tyre (eighth round: shed at each puff, engine/smoke_volume.h Roll): the core's rim speed as a share of the tread's
    float rollr = 0.28f;        // ... the core's radius when shed (m)
    float rollmax = 1.5f;       // ... the core's rim speed at most (m/s)
    float slow = 0.6f;          // the air's spin (and a roll's circulation) slowed by this share of the smoke's dilution rate (smoke_volume.h roll_slowing)
    float rollnu = 0.008f;      // ... the core grows: core^2 by 4 x this a second (m2/s)
    float rollf = 10.0f;        // ... how fast the finest grid's air is pulled to the rolls' (1/s)
    float rolljet = 0.5f;       // ... the jet's push it leaves with: this share of the thrown air's speed
    float ribbon = 0.7f;        // the smoke off a tread in RIBBONS (eighth round): how far its density goes up and down within a puff (0 even .. 1)
    float ribbonhz = 5.0f;      // ... ribbons a second
    float marble = 0.45f;       // the MARBLING: how much greyer a crease of the carried lumps is than a crown (smoke_march.frag; eighth round)
    float pufflo = 0.05f;       // the SMOKE between a wheel's bursts (eighth round: each puff a slug of its own; the throw keeps a quarter)
    float pufftau = 0.12f;      // ... a burst's smoke falls off over this (s)
    float swell = 1.5f;         // the room the smoke takes as it comes off a tyre at full smoke (m3/s)
    float eddy = 2.0f;          // the small eddies stirred into hot thick smoke (m/s2; eighth round: was 5 - with the white grain below it scrambled the carried detail cell by cell, so nothing could be seen to turn)
    float gust = 0.35f;         // the gusts: how far the wind at a place departs from its share of the day's wind (smoke_fluid.comp wind_at)
    float edge = 1.0f;          // how far the noise breaks up the thin edge of the smoke (0 not, 1 fully)
    float step3 = 0.8f;         // the march's shortest step in the field (m)
    float lift = 0.0f;          // the lift of the smoke itself (per density, against heat's 1; seventh round: 0 - tyre smoke is only warm, it does not climb in towers)
    float cool = 1.2f;          // the heat's fading (1/s; seventh round: the warmth is mixed away as fast as the smoke is diluted)
    float step2 = 0.22f;        // the march's shortest step in the outer grid (m)
    float damp = 0.25f;         // the air's own damping (1/s)
    float rate = 320.0f;        // density a second at a wheel at full smoke
    float sigma = 12.0f;        // extinction per density (1/m)
    float lump = 1.0f;          // the density the round lumps take off where the noise is low
    float soft = 1.5f;          // what is left, times this
    float wisp = 0.45f;         // the density the wisps take off
    float step = 0.07f;         // the march's shortest step (m)
    float shadow = 1.0f;        // the shadow on the ground
    float heat = 1.3f;          // heat a second at a wheel at full smoke (seventh round: was 3)
    float sdist = 0.12f;        // how far towards the sun the lumps' own shade is looked for (m)
    float sshade = 1.5f;        // ... and its strength
    float multi = 0.55f;        // light scattered many times, against the direct sun
    float sky = 0.36f;          // the sky's light on the smoke
    float shell = 0.12f;        // the shell of dragged air round a tyre (m)
    float drag = 0.6f;          // ... its share of the tread's speed
    float rough = 10.0f;        // the unevenness at the source (m/s2; eighth round: was 40 - a random push per cell and step, a noise that tore the carried detail into a hatch)
    float thr = 0.5f;           // the share of the thrown air's speed the smoke leaves with
    // (sixth round: the swirls)
    float puff = 0.8f;          // the puffs: how far a wheel's throw and smoke go up and down in time (0 steady .. 1)
    float puffhz = 3.2f;        // ... puffs a second
    float reach = 0.6f;         // the throw's reach along the way the tread throws (m; 0.3: a ball)
    float kturb = 0.7f;         // how far the carried eddies follow the air's turbulence (0: as strong everywhere)
    float ero = 1.0f;           // how far the carried noise eats the smoke into lobes (0 not)
    float powder = 0.35f;        // the dark of thin smoke at a lobe's rim and in a crease (0 none)
    float crease = 1.6f;        // the lobes' own shade towards the sun
    float calm = 0.80f;         // the detail left in smoke whose air has come to rest (0..1)
    KindTune kinds;             // the dust's fall, weight and dilution, the albedos of dust and soot (smoke_volume.h; keys settle, sink, ddust)
    FlameTune flame;            // a fire's flame in the fluid: how fast it burns out, its heat, the soot it leaves, its glow (smoke_volume.h; keys fburn, fheat, fsoot, fglow)
};
Tune& tune() {
    static Tune t = [] {
        Tune v;
        if (const char* e = std::getenv("VIBE_SMOKE_TUNE")) {
            const struct { const char* k; float* p; } ks[] = { { "buoy", &v.buoy }, { "conf", &v.conf }, { "damp", &v.damp }, { "rate", &v.rate }, { "sigma", &v.sigma },
                                                                 { "lump", &v.lump }, { "soft", &v.soft }, { "wisp", &v.wisp }, { "step", &v.step }, { "shadow", &v.shadow }, { "heat", &v.heat },
                                                                 { "sdist", &v.sdist }, { "sshade", &v.sshade }, { "multi", &v.multi }, { "sky", &v.sky },
                                                                 { "shell", &v.shell }, { "drag", &v.drag }, { "rough", &v.rough }, { "thr", &v.thr },
                                                                 { "conf2", &v.conf2 }, { "dbase", &v.dil.base }, { "roll", &v.roll }, { "rollr", &v.rollr }, { "rollmax", &v.rollmax }, { "slow", &v.slow }, { "rollnu", &v.rollnu }, { "rollf", &v.rollf }, { "rolljet", &v.rolljet }, { "ribbon", &v.ribbon }, { "ribbonhz", &v.ribbonhz }, { "pufflo", &v.pufflo }, { "marble", &v.marble }, { "pufftau", &v.pufftau }, { "dwind", &v.dil.wind }, { "dturb", &v.dil.turb }, { "dspread", &v.dil.spread }, { "dhalf", &v.dil.half }, { "dfade", &v.dil.fade }, { "dfaint", &v.dil.faint }, { "dfloor", &v.dil.floor }, { "lift", &v.lift }, { "cool", &v.cool }, { "step2", &v.step2 },
                                                                 { "conf3", &v.conf3 }, { "swell", &v.swell }, { "eddy", &v.eddy }, { "gust", &v.gust }, { "step3", &v.step3 }, { "edge", &v.edge },
                                                                 { "puff", &v.puff }, { "puffhz", &v.puffhz }, { "reach", &v.reach }, { "kturb", &v.kturb }, { "ero", &v.ero }, { "powder", &v.powder }, { "crease", &v.crease }, { "calm", &v.calm },
                                                                 { "settle", &v.kinds.settle }, { "sink", &v.kinds.sink }, { "ddust", &v.kinds.dilute },
                                                                 { "fburn", &v.flame.burn }, { "fheat", &v.flame.heat }, { "fsoot", &v.flame.soot_after }, { "fglow", &v.flame.glow } };
            std::string s = e;
            size_t at = 0;
            while (at < s.size()) {
                const size_t end = std::min(s.find(',', at), s.size()), eq = s.find('=', at);
                if (eq != std::string::npos && eq < end)
                    for (const auto& k : ks) if (s.compare(at, eq - at, k.k) == 0) *k.p = float(std::atof(s.c_str() + eq + 1));
                at = end + 1;
            }
        }
        return v;
    }();
    return t;
}

struct SmokeVol {
    bool tried = false, ok = false, book = false;
    VkImage image[kLevels][kImages] = {}; VmaAllocation alloc[kLevels][kImages] = {}; VkImageView view[kLevels][kImages] = {};     // [0] the finest grid, [1] the cloud's, [2] the field's
    VkSampler sampler = VK_NULL_HANDLE, book_sampler = VK_NULL_HANDLE, noise_sampler = VK_NULL_HANDLE, near_sampler = VK_NULL_HANDLE;
    VkImage book_img = VK_NULL_HANDLE; VmaAllocation book_alloc = nullptr; VkImageView book_view = VK_NULL_HANDLE;
    VkImage noise_img = VK_NULL_HANDLE; VmaAllocation noise_alloc = nullptr; VkImageView noise_view = VK_NULL_HANDLE;
    VkBuffer ubo[kLevels][kFrameOverlap] = {}; VmaAllocation ubo_alloc[kLevels][kFrameOverlap] = {}; void* ubo_ptr[kLevels][kFrameOverlap] = {};
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE; VkDescriptorPool pool = VK_NULL_HANDLE; VkDescriptorSet set[kLevels][kFrameOverlap] = {};
    VkPipelineLayout layout = VK_NULL_HANDLE; VkPipeline pipeline = VK_NULL_HANDLE; VkShaderModule module = VK_NULL_HANDLE;
    // the draw
    VkBuffer mubo[kFrameOverlap] = {}; VmaAllocation mubo_alloc[kFrameOverlap] = {}; void* mubo_ptr[kFrameOverlap] = {};
    VkDescriptorSetLayout mdsl = VK_NULL_HANDLE; VkDescriptorSet mset[kFrameOverlap] = {};
    VkPipelineLayout mlayout = VK_NULL_HANDLE;
    VkPipeline march = VK_NULL_HANDLE, up = VK_NULL_HANDLE, mv = VK_NULL_HANDLE;
    VkImage half_img[2] = {}; VmaAllocation half_alloc[2] = {}; VkImageView half_view[2] = {};
    VkExtent2D half_ext{ 0, 0 };
    int div = 2;                            // render pixels a pixel of the marched picture, each way
    struct Grave { VkImage img; VmaAllocation alloc; VkImageView view; uint64_t frame; };
    std::vector<Grave> grave;
    bool drawn = false;                     // this frame's march was made: smoke_volume_draw / _motion use it
    glm::mat4 prev_vp{1.0f}; bool have_prev = false;
    // the simulation
    glm::ivec3 cell[kLevels] = {};          // each grid's corner, in its own cells
    bool lives[kLevels] = {};               // the grid holds moving air (and smoke): it is stepped and drawn
    float owed[kLevels] = {};               // each coarser grid's time not yet simulated (it steps every 2nd / 4th step of the finest clock)
    unsigned step_n = 0;                    // steps of the finest clock so far
    int seed_a[kLevels] = { -1, -1, -1 }, seed_b[kLevels] = { -1, -1, -1 };     // each grid's two carried patterns: the count of starts each was last started at (engine/smoke_volume.h seed_phase)
    int log_stepped[kLevels] = {}, floor_known = 0;
    float floor_lo = 0.0f, floor_hi = 0.0f;  // the lowest and highest ground under the outer grid (VIBE_LOG_SMOKE)
    float idle = 99.0f;                     // seconds since a wheel smoked into it
    float idle_fine = 99.0f;                // ... since one smoked inside the finest grid
    bool live = false;                      // any grid is live
    bool volume = false;                    // ... and holds the smoke itself
    float acc = 0.0f;                       // time not yet simulated
    double wind_int[3] = { 0.0, 0.0, 0.0 };
    float clock = 0.0f;
    float log_t = 0.0f; int log_frames = 0;
    // THE ROLLS off the tyres and each source's puffs (eighth round; engine/smoke_volume.h Roll, PuffClock)
    std::vector<Roll> rolls;
    PuffClock puffs[kMaxSources];
    int log_shed = 0;
    float kinds_idle = 99.0f;               // seconds since a source of dust or engine smoke fed the grids (the march colours by kind while they may hold it)
} g_sv;

int env_int(const char* k, int def) { const char* v = std::getenv(k); return v && *v ? std::atoi(v) : def; }
// THE QUALITY (the setting `smoke_detail`, 0 low .. 3 ultra; VIBE_SMOKE_DETAIL wins): what a step costs and how
// finely the volume is marched. Measured at 1280 x 720: docs/ARCHITECTURE.md "Car smoke, fifth round".
struct Detail {
    int   pressure;         // Jacobi steps (even: the last one writes p0, which the gradient reads)
    bool  correct_air;      // the air's MacCormack pass
    float march;            // the march's steps times this
    int   full_under;       // the marched picture is the render size itself when the render height is at most this, else half
    int   max_steps;        // steps of the finest clock a frame
};
const Detail& detail_of(int q) {
    static const Detail d[4] = { { 6, false, 1.7f, 0, 1 }, { 8, true, 1.3f, 600, 2 }, { 12, true, 1.0f, 800, 2 }, { 20, true, 0.75f, 100000, 2 } };
    return d[std::clamp(q, 0, 3)];
}

// ---- the detail noise: r round lumps on three sizes (what makes smoke look like cauliflower), g finer
//      lumps and wisps. Tiles. Cells with a point each; the value falls with the distance to the nearest.
uint32_t nh(uint32_t x, uint32_t y, uint32_t z, uint32_t s) {
    uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ z * 0xcb1ab31fu ^ s * 0x165667b1u;
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
    return h;
}
float lumps(glm::vec3 p /* 0..1, tiles */, int cells, uint32_t seed) {
    const glm::vec3 g = p * float(cells);
    const glm::ivec3 b = glm::ivec3(glm::floor(g));
    float best = 9.0f;
    for (int z = -1; z <= 1; ++z) for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        const glm::ivec3 c = b + glm::ivec3(x, y, z);
        const glm::ivec3 w = ((c % cells) + cells) % cells;
        const uint32_t h = nh(uint32_t(w.x), uint32_t(w.y), uint32_t(w.z), seed);
        const glm::vec3 pt = glm::vec3(c) + glm::vec3(float(h & 1023u), float((h >> 10) & 1023u), float((h >> 20) & 1023u)) / 1023.0f;
        const glm::vec3 d = pt - g;
        best = std::min(best, glm::dot(d, d));
    }
    return glm::clamp(1.0f - std::sqrt(best), 0.0f, 1.0f);
}
std::vector<uint8_t> make_noise() {
    std::vector<uint8_t> px(size_t(kNoise) * kNoise * kNoise * 4);
    for (int z = 0; z < kNoise; ++z) for (int y = 0; y < kNoise; ++y) for (int x = 0; x < kNoise; ++x) {
        const glm::vec3 p = (glm::vec3(float(x), float(y), float(z)) + 0.5f) / float(kNoise);
        const float a = lumps(p, 3, 1u), b = lumps(p, 6, 2u), c = lumps(p, 12, 3u), d = lumps(p, 5, 4u), e = lumps(p, 10, 5u), h = lumps(p, 4, 6u), i2 = lumps(p, 9, 7u);
        const float r = glm::clamp(0.55f * a + 0.30f * b + 0.15f * c, 0.0f, 1.0f);
        const float g = glm::clamp(0.60f * d + 0.40f * e, 0.0f, 1.0f);
        uint8_t* o = &px[(size_t(z) * kNoise * kNoise + size_t(y) * kNoise + size_t(x)) * 4];
        // (stretched to the whole range: r as made spans about 0.25 .. 0.85)
        o[0] = uint8_t(glm::clamp((r - 0.22f) / 0.62f, 0.0f, 1.0f) * 255.0f + 0.5f);
        o[1] = uint8_t(glm::clamp((g - 0.20f) / 0.62f, 0.0f, 1.0f) * 255.0f + 0.5f);
        // (b: a third pattern - with r and g the three parts of the push the coarser grids' smoke is moved about by)
        o[2] = uint8_t(glm::clamp((0.60f * h + 0.40f * i2 - 0.20f) / 0.62f, 0.0f, 1.0f) * 255.0f + 0.5f); o[3] = 255;
    }
    return px;
}
}  // namespace

int VulkanEngine::smoke_look() const { static const int v = env_int("VIBE_SMOKE_LOOK", 1); return g_sv.book ? v : 0; }
int VulkanEngine::smoke_air() const { static const int v = env_int("VIBE_SMOKE_AIR", 2); return g_sv.pipeline ? v : 0; }
// The smoke is drawn from the grid (the setting `smoke_volume`; VIBE_SMOKE_VOLUME=0|1 wins).
bool VulkanEngine::smoke_volume_wanted() const {
    static const int v = env_int("VIBE_SMOKE_VOLUME", -1);
    return g_sv.pipeline && g_sv.march && g_sv.up && (v >= 0 ? v != 0 : rt_.smoke_volume) && smoke_air() >= 1;
}
bool VulkanEngine::smoke_volume_drawing() const { return g_sv.drawn; }
// The setting `smoke_detail` (0 low, 1 medium, 2 high, 3 ultra; VIBE_SMOKE_DETAIL wins).
int VulkanEngine::smoke_detail() const { static const int v = env_int("VIBE_SMOKE_DETAIL", -1); return std::clamp(v >= 0 ? v : rt_.smoke_detail, 0, 3); }

void VulkanEngine::smoke_volume_init() {
    SmokeVol& G = g_sv;
    if (G.tried) return;
    G.tried = true;
    {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        si.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
        vk_check(vkCreateSampler(device_, &si, nullptr, &G.sampler), "smoke volume sampler");
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk_check(vkCreateSampler(device_, &si, nullptr, &G.book_sampler), "smoke flipbook sampler");
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        vk_check(vkCreateSampler(device_, &si, nullptr, &G.noise_sampler), "smoke noise sampler");
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk_check(vkCreateSampler(device_, &si, nullptr, &G.near_sampler), "smoke half sampler");
    }
    auto make3d = [&](VkFormat f, VkExtent3D e, VkImageUsageFlags usage, VkImage& img, VmaAllocation& al, VkImageView& view, const char* what) {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_3D; ici.format = f; ici.extent = e;
        ici.mipLevels = 1; ici.arrayLayers = 1; ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = usage;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &ici, &aci, &img, &al, nullptr), what);
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = img; vci.viewType = VK_IMAGE_VIEW_TYPE_3D; vci.format = f;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &view), what);
    };
    for (int g = 0; g < kLevels; ++g) for (int l = 0; l < kImages; ++l)
        make3d(fmt_of(l), ext_of(l), VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, G.image[g][l], G.alloc[g][l], G.view[g][l], "smoke volume image");
    make3d(VK_FORMAT_R8G8B8A8_UNORM, { uint32_t(kNoise), uint32_t(kNoise), uint32_t(kNoise) }, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, G.noise_img, G.noise_alloc, G.noise_view, "smoke noise image");
    // ---- the flipbook (or one clear texel when the file is not there: the binding is always valid)
    std::vector<uint8_t> px;
    uint32_t hd[5] = { 1, 1, 3, 1, 1 };
    if (FILE* f = std::fopen("assets/smoke/tyre_puff.bin", "rb")) {
        char tag[4] = {};
        if (std::fread(tag, 1, 4, f) == 4 && std::memcmp(tag, "VSFB", 4) == 0 && std::fread(hd, 4, 5, f) == 5 && hd[0] <= 4096 && hd[1] <= 4096 && hd[2] == 3) {
            px.resize(size_t(hd[0]) * hd[1] * 4 * hd[2]);
            G.book = std::fread(px.data(), 1, px.size(), f) == px.size();
        }
        std::fclose(f);
    }
    if (!G.book) { hd[0] = hd[1] = 1; hd[2] = 3; hd[3] = hd[4] = 1; px.assign(12, 0); log::warnf("[smoke] assets/smoke/tyre_puff.bin missing - tyre smoke keeps the procedural billow"); }
    {
        const std::vector<uint8_t> noise = make_noise();
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D; ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = { hd[0], hd[1], 1 };
        ici.mipLevels = 1; ici.arrayLayers = 3; ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &ici, &aci, &G.book_img, &G.book_alloc, nullptr), "smoke flipbook image");
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = G.book_img; vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; vci.format = VK_FORMAT_R8G8B8A8_UNORM;
        vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 3 };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &G.book_view), "smoke flipbook view");
        VkBuffer stage = VK_NULL_HANDLE; VmaAllocation stage_alloc = nullptr; VmaAllocationInfo info{};
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO; bci.size = px.size() + noise.size(); bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo sci{};
        sci.usage = VMA_MEMORY_USAGE_AUTO;
        sci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        vk_check(vmaCreateBuffer(allocator_, &bci, &sci, &stage, &stage_alloc, &info), "smoke flipbook staging");
        std::memcpy(info.pMappedData, px.data(), px.size());
        std::memcpy(static_cast<uint8_t*>(info.pMappedData) + px.size(), noise.data(), noise.size());
        vmaFlushAllocation(allocator_, stage_alloc, 0, VK_WHOLE_SIZE);
        vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
            auto move = [&](VkImage img, VkImageLayout from, VkImageLayout to, uint32_t layers) {
                VkImageMemoryBarrier b{};
                b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                b.oldLayout = from; b.newLayout = to;
                b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = img; b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers };
                b.srcAccessMask = 0; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            };
            move(G.book_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 3);
            VkBufferImageCopy r{};
            r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 3 };
            r.imageExtent = { hd[0], hd[1], 1 };
            vkCmdCopyBufferToImage(cb, stage, G.book_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
            move(G.book_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 3);
            move(G.noise_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1);
            VkBufferImageCopy n{};
            n.bufferOffset = px.size();
            n.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            n.imageExtent = { uint32_t(kNoise), uint32_t(kNoise), uint32_t(kNoise) };
            vkCmdCopyBufferToImage(cb, stage, G.noise_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &n);
            move(G.noise_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1);
            VkClearColorValue zero{};
            VkImageSubresourceRange all{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            for (int g = 0; g < kLevels; ++g) for (int l = 0; l < kImages; ++l) {
                move(G.image[g][l], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 1);
                vkCmdClearColorImage(cb, G.image[g][l], VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
            }
        });
        vmaDestroyBuffer(allocator_, stage, stage_alloc);
    }
    // ---- the simulation's set (one for each grid): 0..7 the pictures to read, 8..17 the pictures to write, 18 what goes in,
    //      19 / 20 the FINER grid's smoke and air, 21 / 22 the COARSER grid's (its own where there is none: not read)
    {
        constexpr uint32_t kB = 33;       // (23 / 24 e0, e1 to read, 25 / 26 to write, 27 the finer grid's e, 28 the coarser grid's; 29 t0 to read, 30 to write, 31 the finer grid's t0, 32 the coarser grid's)
        auto storage = [](uint32_t i) { return (i >= 8 && i < 18) || i == 25 || i == 26 || i == 30; };
        VkDescriptorSetLayoutBinding b[kB]{};
        for (uint32_t i = 0; i < kB; ++i) {
            b[i].binding = i; b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            b[i].descriptorType = storage(i) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : i == 18 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        }
        VkDescriptorSetLayoutCreateInfo lci{};
        lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        lci.bindingCount = kB; lci.pBindings = b;
        vk_check(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &G.dsl), "smoke volume set layout");
        // the draw's set (set 1; the scene's is set 0): 0 smoke, 1 light, 2 light2, 3 noise, 4 air, 5 MarchU, 6 the marched picture, 7 its aux,
        // 8..11 the outer grid's smoke, light, light2, air, 12..14 the field's smoke, light, light2
        constexpr uint32_t kM = 23;       // (15..17: the three grids' e - the second carried pattern and the turbulence; 18 the particle layer's box: smoke_tracers.cpp; 20..22 the three grids' dust and soot)
        VkDescriptorSetLayoutBinding m[kM]{};
        for (uint32_t i = 0; i < kM; ++i) {
            m[i].binding = i; m[i].descriptorCount = 1; m[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
            m[i].descriptorType = i == 5 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        }
        lci.bindingCount = kM; lci.pBindings = m;
        vk_check(vkCreateDescriptorSetLayout(device_, &lci, nullptr, &G.mdsl), "smoke march set layout");
        VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, (kLevels * 19 + 22) * kFrameOverlap }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kLevels * 13 * kFrameOverlap }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, (kLevels + 1) * kFrameOverlap } };
        VkDescriptorPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pci.maxSets = (kLevels + 1) * kFrameOverlap; pci.poolSizeCount = 3; pci.pPoolSizes = ps;
        vk_check(vkCreateDescriptorPool(device_, &pci, nullptr, &G.pool), "smoke volume pool");
        auto make_ubo = [&](VkDeviceSize size, VkBuffer& buf, VmaAllocation& al, void*& ptr) {
            VkBufferCreateInfo bci{};
            bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO; bci.size = size; bci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
            VmaAllocationCreateInfo aci{};
            aci.usage = VMA_MEMORY_USAGE_AUTO;
            aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
            VmaAllocationInfo info{};
            vk_check(vmaCreateBuffer(allocator_, &bci, &aci, &buf, &al, &info), "smoke volume inputs");
            ptr = info.pMappedData;
            std::memset(ptr, 0, size_t(size));
        };
        for (uint32_t s = 0; s < kFrameOverlap; ++s) {
            make_ubo(sizeof(MarchU), G.mubo[s], G.mubo_alloc[s], G.mubo_ptr[s]);
            VkDescriptorSetAllocateInfo dai{};
            dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            dai.descriptorPool = G.pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &G.dsl;
            for (int g = 0; g < kLevels; ++g) {
                make_ubo(sizeof(In), G.ubo[g][s], G.ubo_alloc[g][s], G.ubo_ptr[g][s]);
                vk_check(vkAllocateDescriptorSets(device_, &dai, &G.set[g][s]), "smoke volume set");
                VkDescriptorImageInfo ii[32]{};
                VkWriteDescriptorSet w[kB]{};
                for (uint32_t i = 0; i < 18; ++i) {
                    ii[i] = { i < 8 ? G.sampler : VK_NULL_HANDLE, G.view[g][i < 8 ? i : i - 8], VK_IMAGE_LAYOUT_GENERAL };
                    w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = G.set[g][s]; w[i].dstBinding = i; w[i].descriptorCount = 1;
                    w[i].descriptorType = i < 8 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                    w[i].pImageInfo = &ii[i];
                }
                VkDescriptorBufferInfo bi{ G.ubo[g][s], 0, VK_WHOLE_SIZE };
                w[18].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[18].dstSet = G.set[g][s]; w[18].dstBinding = 18; w[18].descriptorCount = 1;
                w[18].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; w[18].pBufferInfo = &bi;
                const int fine = g > 0 ? g - 1 : g, coarse = g + 1 < kLevels ? g + 1 : g;
                ii[18] = { G.sampler, G.view[fine][D0], VK_IMAGE_LAYOUT_GENERAL };
                ii[19] = { G.sampler, G.view[fine][V0], VK_IMAGE_LAYOUT_GENERAL };
                ii[20] = { G.sampler, G.view[coarse][D0], VK_IMAGE_LAYOUT_GENERAL };
                ii[21] = { G.sampler, G.view[coarse][V0], VK_IMAGE_LAYOUT_GENERAL };
                ii[22] = { G.sampler, G.view[g][E0], VK_IMAGE_LAYOUT_GENERAL };
                ii[23] = { G.sampler, G.view[g][E1], VK_IMAGE_LAYOUT_GENERAL };
                ii[24] = { VK_NULL_HANDLE, G.view[g][E0], VK_IMAGE_LAYOUT_GENERAL };
                ii[25] = { VK_NULL_HANDLE, G.view[g][E1], VK_IMAGE_LAYOUT_GENERAL };
                ii[26] = { G.sampler, G.view[fine][E0], VK_IMAGE_LAYOUT_GENERAL };
                ii[27] = { G.sampler, G.view[coarse][E0], VK_IMAGE_LAYOUT_GENERAL };
                ii[28] = { G.sampler, G.view[g][T0], VK_IMAGE_LAYOUT_GENERAL };
                ii[29] = { VK_NULL_HANDLE, G.view[g][T0], VK_IMAGE_LAYOUT_GENERAL };
                ii[30] = { G.sampler, G.view[fine][T0], VK_IMAGE_LAYOUT_GENERAL };
                ii[31] = { G.sampler, G.view[coarse][T0], VK_IMAGE_LAYOUT_GENERAL };                for (uint32_t i = 19; i < kB; ++i) {
                    w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = G.set[g][s]; w[i].dstBinding = i; w[i].descriptorCount = 1;
                    w[i].descriptorType = storage(i) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[i].pImageInfo = &ii[i - 1];
                }
                vkUpdateDescriptorSets(device_, kB, w, 0, nullptr);
            }
            dai.pSetLayouts = &G.mdsl;
            vk_check(vkAllocateDescriptorSets(device_, &dai, &G.mset[s]), "smoke march set");
            // (6 and 7 - the marched picture - are written each frame it is made: it follows the render size)
            VkDescriptorImageInfo mi[15] = { { G.sampler, G.view[0][D0], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, G.view[0][LIGHT], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, G.view[0][LIGHT2], VK_IMAGE_LAYOUT_GENERAL },
                                             { G.noise_sampler, G.noise_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, { G.sampler, G.view[0][V0], VK_IMAGE_LAYOUT_GENERAL },
                                             { G.sampler, G.view[1][D0], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, G.view[1][LIGHT], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, G.view[1][LIGHT2], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, G.view[1][V0], VK_IMAGE_LAYOUT_GENERAL },
                                             { G.sampler, G.view[2][D0], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, G.view[2][LIGHT], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, G.view[2][LIGHT2], VK_IMAGE_LAYOUT_GENERAL },
                                             { G.sampler, G.view[0][E0], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, G.view[1][E0], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, G.view[2][E0], VK_IMAGE_LAYOUT_GENERAL } };
            VkWriteDescriptorSet mw[16]{};
            for (uint32_t i = 0; i < 15; ++i) {
                mw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; mw[i].dstSet = G.mset[s]; mw[i].dstBinding = i < 5 ? i : i + 3; mw[i].descriptorCount = 1;
                mw[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; mw[i].pImageInfo = &mi[i];
            }
            VkDescriptorBufferInfo mb{ G.mubo[s], 0, VK_WHOLE_SIZE };
            mw[15].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; mw[15].dstSet = G.mset[s]; mw[15].dstBinding = 5; mw[15].descriptorCount = 1;
            mw[15].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; mw[15].pBufferInfo = &mb;
            vkUpdateDescriptorSets(device_, 16, mw, 0, nullptr);
            // (20..22: the three grids' dust and soot - 2026-12-04, the kinds of smoke)
            VkDescriptorImageInfo ki[3] = { { G.sampler, G.view[0][T0], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, G.view[1][T0], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, G.view[2][T0], VK_IMAGE_LAYOUT_GENERAL } };
            VkWriteDescriptorSet kw[3]{};
            for (uint32_t i = 0; i < 3; ++i) {
                kw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; kw[i].dstSet = G.mset[s]; kw[i].dstBinding = 20 + i; kw[i].descriptorCount = 1;
                kw[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; kw[i].pImageInfo = &ki[i];
            }
            vkUpdateDescriptorSets(device_, 3, kw, 0, nullptr);
        }
    }
    VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(glm::vec4) * 6 };
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1; pli.pSetLayouts = &G.dsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    vk_check(vkCreatePipelineLayout(device_, &pli, nullptr, &G.layout), "smoke volume layout");
    const std::string sd = VIBE_SHADER_DIR;
    G.module = vkpipe::load_shader_module(device_, sd + "/smoke_fluid.comp.spv");
    if (G.module) {
        VkComputePipelineCreateInfo cci{};
        cci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; cci.stage.module = G.module; cci.stage.pName = "main";
        cci.layout = G.layout;
        vk_check(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &cci, nullptr, &G.pipeline), "smoke volume pipeline");
    }
    // ---- the draw: the march (two pictures at half size), the upsample into the FX pass, the motion vectors
    {
        VkDescriptorSetLayout sets[2] = { scene_desc_set_layout_, G.mdsl };
        VkPipelineLayoutCreateInfo pld{};
        pld.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pld.setLayoutCount = 2; pld.pSetLayouts = sets;
        vk_check(vkCreatePipelineLayout(device_, &pld, nullptr, &G.mlayout), "smoke march layout");
        VkShaderModule vm = vkpipe::load_shader_module(device_, sd + "/gpu_particles_full.vert.spv");
        VkShaderModule fm = vkpipe::load_shader_module(device_, sd + "/smoke_march.frag.spv");
        VkShaderModule um = vkpipe::load_shader_module(device_, sd + "/smoke_up.frag.spv");
        VkShaderModule mm = vkpipe::load_shader_module(device_, sd + "/smoke_mv.frag.spv");
        vkpipe::GraphicsPipelineConfig cfg{};
        cfg.vert = vm;
        cfg.layout = G.mlayout;
        cfg.cull = VK_CULL_MODE_NONE;
        cfg.depth_test = false;
        cfg.depth_write = false;
        if (vm && fm) {
            cfg.frag = fm;
            cfg.color_formats = { kHalf, kHalf };
            cfg.color_attachment_count = 2;
            cfg.depth_format = VK_FORMAT_UNDEFINED;
            G.march = vkpipe::build_graphics_pipeline(device_, cfg);
        }
        if (vm && um) {
            cfg.frag = um;
            cfg.color_formats.clear();
            cfg.color_format = scene_color_format_;
            cfg.color_attachment_count = 1;
            cfg.depth_format = depth_format_;
            cfg.premultiplied_blend = true;
            G.up = vkpipe::build_graphics_pipeline(device_, cfg);
        }
        if (vm && mm) {
            cfg.frag = mm;
            cfg.color_format = motion_vec_format_;
            cfg.depth_format = VK_FORMAT_UNDEFINED;
            cfg.premultiplied_blend = false;
            G.mv = vkpipe::build_graphics_pipeline(device_, cfg);
        }
        for (VkShaderModule m : { vm, fm, um, mm }) if (m) vkDestroyShaderModule(device_, m, nullptr);
    }
    // ---- THE PARTICLE LAYER (ninth round: smoke_tracers.cpp) and its box's density in the march's set (binding 18; without it a
    //      picture that is never read - the march looks at it only where the box is live)
    smoketrc::init(device_, allocator_, sd, G.sampler, G.view[0][V0], G.view[0][D0]);
    for (uint32_t s = 0; s < kFrameOverlap; ++s) {
        const VkImageView tv = smoketrc::density_view(), tl = smoketrc::light_view();
        VkDescriptorImageInfo ti[2] = { { G.sampler, tv ? tv : G.view[0][P0], VK_IMAGE_LAYOUT_GENERAL }, { G.sampler, tl ? tl : G.view[0][P0], VK_IMAGE_LAYOUT_GENERAL } };
        VkWriteDescriptorSet tw[2]{};
        for (uint32_t k = 0; k < 2; ++k) {
            tw[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; tw[k].dstSet = G.mset[s]; tw[k].dstBinding = 18 + k; tw[k].descriptorCount = 1;
            tw[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; tw[k].pImageInfo = &ti[k];
        }
        vkUpdateDescriptorSets(device_, 2, tw, 0, nullptr);
    }
    G.ok = true;
    log::infof("[smoke] flipbook %s (%u x %u, %u x %u frames), the smoke volume %s (three grids of %d x %d x %d cells, of %.2f, %.2f and %.2f m, %.0f MB; drawn: %s)", G.book ? "loaded" : "missing", hd[0], hd[1], hd[3], hd[4],
               G.pipeline ? "ready" : "missing", kNX, kNY, kNZ, double(kCell), double(kCellOuter), double(kCellField),
               double(kLevels) * (double(kNX) * kNY * kNZ * (8.0 * 9 + 2.0 * 2) / 1048576.0 + double(kNX) * kNY * kNZ / 8.0 * 16.0 / 1048576.0), G.march && G.up ? "yes" : "no");
}

void VulkanEngine::smoke_volume_destroy() {
    SmokeVol& G = g_sv;
    smoketrc::destroy(device_, allocator_);
    for (VkPipeline p : { G.pipeline, G.march, G.up, G.mv }) if (p) vkDestroyPipeline(device_, p, nullptr);
    if (G.layout) vkDestroyPipelineLayout(device_, G.layout, nullptr);
    if (G.mlayout) vkDestroyPipelineLayout(device_, G.mlayout, nullptr);
    if (G.module) vkDestroyShaderModule(device_, G.module, nullptr);
    if (G.pool) vkDestroyDescriptorPool(device_, G.pool, nullptr);
    if (G.dsl) vkDestroyDescriptorSetLayout(device_, G.dsl, nullptr);
    if (G.mdsl) vkDestroyDescriptorSetLayout(device_, G.mdsl, nullptr);
    for (uint32_t s = 0; s < kFrameOverlap; ++s) {
        for (int g = 0; g < kLevels; ++g) if (G.ubo[g][s]) vmaDestroyBuffer(allocator_, G.ubo[g][s], G.ubo_alloc[g][s]);
        if (G.mubo[s]) vmaDestroyBuffer(allocator_, G.mubo[s], G.mubo_alloc[s]);
    }
    for (VkSampler s : { G.sampler, G.book_sampler, G.noise_sampler, G.near_sampler }) if (s) vkDestroySampler(device_, s, nullptr);
    if (G.book_view) vkDestroyImageView(device_, G.book_view, nullptr);
    if (G.book_img) vmaDestroyImage(allocator_, G.book_img, G.book_alloc);
    if (G.noise_view) vkDestroyImageView(device_, G.noise_view, nullptr);
    if (G.noise_img) vmaDestroyImage(allocator_, G.noise_img, G.noise_alloc);
    for (int g = 0; g < kLevels; ++g) for (int l = 0; l < kImages; ++l) {
        if (G.view[g][l]) vkDestroyImageView(device_, G.view[g][l], nullptr);
        if (G.image[g][l]) vmaDestroyImage(allocator_, G.image[g][l], G.alloc[g][l]);
    }
    for (int i = 0; i < 2; ++i) if (G.half_img[i]) G.grave.push_back({ G.half_img[i], G.half_alloc[i], G.half_view[i], 0 });
    for (const SmokeVol::Grave& g : G.grave) { vkDestroyImageView(device_, g.view, nullptr); vmaDestroyImage(allocator_, g.img, g.alloc); }
    g_sv = SmokeVol{};
}

// The particles' set: 15 the grid's air, 16 the flipbook (every frame: one set per frame in flight).
void VulkanEngine::smoke_volume_bind(VkDescriptorSet set) {
    SmokeVol& G = g_sv;
    VkDescriptorImageInfo ii[2] = { { G.sampler, G.view[0][V0], VK_IMAGE_LAYOUT_GENERAL }, { G.book_sampler, G.book_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
    VkWriteDescriptorSet w[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = set; w[i].dstBinding = 15 + i; w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[i].pImageInfo = &ii[i];
    }
    vkUpdateDescriptorSets(device_, 2, w, 0, nullptr);
}

// Once a frame, before the particles are simulated (the scene's depth is this frame's and readable):
// the simulation's steps, then the march into its half-size picture. Returns the grid's corner (xyz)
// and 1 in w while the particles should read its air.
glm::vec4 VulkanEngine::smoke_volume_update(VkCommandBuffer cmd, uint32_t slot, float dt) {
    SmokeVol& G = g_sv;
    G.drawn = false;
    const FrameView& fv = current_frame_view_;
    struct KeepVp { SmokeVol& G; const glm::mat4& vp; ~KeepVp() { G.prev_vp = vp; G.have_prev = true; } } keep{ G, fv.vp };
    for (size_t i = 0; i < G.grave.size();)
        if (G.grave[i].frame + kFrameOverlap + 1 <= frame_number_) {
            vkDestroyImageView(device_, G.grave[i].view, nullptr); vmaDestroyImage(allocator_, G.grave[i].img, G.grave[i].alloc);
            G.grave[i] = G.grave.back(); G.grave.pop_back();
        } else ++i;
    if (!G.ok || !G.pipeline || smoke_air() == 0) return glm::vec4(0.0f);
    const Inputs& in = inputs();
    const Tune& T = tune();
    const Detail& Q = detail_of(smoke_detail());
    const glm::vec3 wind = test_wind(wind_vel_);
    const bool volume = in.volume && smoke_volume_wanted();
    const size_t n = std::min(in.src.size(), size_t(kMaxSources));
    const int nw = std::clamp(in.wheels, 0, std::min(int(n), kMaxWheels));
    // (of the car's own sources its wheels come first - car_smoke.cpp -, an engine's after them: only wheels are solid, turning cylinders)
    int nsolid = 0;
    while (nsolid < nw && in.src[size_t(nsolid)].kind != KEngine && in.src[size_t(nsolid)].kind != KFlame) ++nsolid;
    // (fed: a wheel smokes somewhere; fed_fine: one of the car's the finest grid serves)
    bool fed = false, fed_fine = false, fed_kinds = false;
    for (size_t i = 0; i < n; ++i) if (in.src[i].smoke > 0.0f) { fed = true; fed_fine = fed_fine || int(i) < nw; fed_kinds = fed_kinds || in.src[i].kind != KTyre; }
    G.kinds_idle = fed_kinds && in.on ? 0.0f : G.kinds_idle + dt;
    fed = fed && in.on; fed_fine = fed_fine && in.on;
    G.idle = fed ? 0.0f : G.idle + dt;
    G.idle_fine = fed_fine ? 0.0f : G.idle_fine + dt;
    for (int k = 0; k < 3; ++k) G.wind_int[k] = std::fmod(G.wind_int[k] + double(wind[k]) * double(kWindShareMid) * double(dt), double(kNoisePeriod) * 100.0);
    // THE GRIDS REST once the smoke is gone: `clear_after` - the densest smoke a grid holds, diluted in this wind until
    // nothing is left (seventh round: 5 - 13 s by the wind; it was 18 s for the finest and 75 s for the others, idle steps of a
    // cloud long gone). The finest rests with the others: what it holds near a tyre is the densest. Nothing live: no passes.
    const float rest_after = volume ? clear_after(glm::length(wind), T.dil) : 12.0f, rest_fine = rest_after;
    if (G.idle > rest_after || !in.on) {
        if (G.live) {
            // (what is left in the pictures is not the next smoke's: read as empty when a grid is next used - the shift is a jump)
            G.live = false; G.acc = 0.0f; G.rolls.clear();
            for (int g = 0; g < kLevels; ++g) { G.lives[g] = false; G.owed[g] = 0.0f; }
        }
        outer_corner() = glm::vec4(0.0f);
        field_corner() = glm::vec4(0.0f);
        return glm::vec4(0.0f);
    }
    const bool want[kLevels] = { G.idle_fine <= rest_fine, volume, volume };
    if (!want[0]) G.lives[0] = false;
    if (!volume) { G.lives[1] = G.lives[2] = false; G.owed[1] = G.owed[2] = 0.0f; }
    float dts = kStep;
    int steps = dt > 0.0f ? steps_for(G.acc, dt, dts) : 0;
    if (steps > Q.max_steps) { dts = std::min(dts * float(steps) / float(Q.max_steps), 2.0f * kStep); steps = Q.max_steps; }
    const glm::ivec3 cnew[kLevels] = { origin_cell(in.focus, in.floor_y), origin_cell_outer(in.focus_outer, in.floor_y), origin_cell_field(in.focus_field, in.floor_y) };
    if (steps > 0) {
        G.live = true; G.volume = volume;
        G.clock = std::fmod(G.clock + dts * float(steps), 1000.0f);

        // THE PUFFS AND THE ROLLS (eighth round): each source's puff clock runs by the simulated time; a wheel of the car the
        // finest grid serves sheds a roll as each of its puffs begins; the rolls travel, grow and slow (engine/smoke_volume.h)
        const float sim_dt = dts * float(steps);
        RollTune rk;
        rk.rim = T.rollmax; rk.share = T.roll; rk.core0 = T.rollr; rk.nu = T.rollnu; rk.link = T.slow; rk.jet_share = T.rolljet;
        rolls_step(G.rolls, sim_dt, in.floor_n, in.floor_d, wind, rk, T.dil);
        In u{};
        for (size_t i = 0; i < n; ++i) {
            const Source& s = in.src[i];
            const bool shed = puff_step(G.puffs[i], sim_dt, T.puffhz, int(i));
            u.w_puff[i] = glm::vec4(puff_value(G.puffs[i].t, G.puffs[i].len, T.puff), G.puffs[i].t, puff_value(G.puffs[i].t, G.puffs[i].len, 1.0f, T.pufftau, T.pufflo), pack_kind(s.kind, s.soot));
            // (an engine's smoke and a wheel's dust come off evenly - a little unevenness, no slugs; only burnt rubber sheds rolls)
            if (s.kind != KTyre) { u.w_puff[i].x = puff_value(G.puffs[i].t, G.puffs[i].len, 0.3f * T.puff); u.w_puff[i].z = puff_value(G.puffs[i].t, G.puffs[i].len, 0.35f, T.pufftau, 0.6f); }
            if (shed && volume && int(i) < nsolid && s.kind == KTyre && s.smoke > 0.05f && T.roll > 0.0f) { rolls_add(G.rolls, shed_roll(s, in.floor_n, rk)); ++G.log_shed; }
            u.w_centre_r[i] = glm::vec4(s.centre, s.radius);
            u.w_axle_hw[i] = glm::vec4(s.axle, s.half_width);
            u.w_vel_spin[i] = glm::vec4(s.car_vel, s.spin);
            u.w_patch_smoke[i] = glm::vec4(s.patch, s.smoke);
            u.w_throw_heat[i] = glm::vec4(s.throw_vel * T.thr, s.heat * T.heat);
        }
        const size_t nl = std::min(in.lamps.size(), size_t(kMaxLamps));
        for (size_t i = 0; i < nl; ++i) {
            u.lamp_pos_r[i] = glm::vec4(in.lamps[i].pos, in.lamps[i].reach);
            u.lamp_col[i] = glm::vec4(in.lamps[i].color, 0.0f);
            u.lamp_dir[i] = glm::vec4(in.lamps[i].dir, 0.0f);
        }
        const size_t nb = std::min(in.boxes.size(), size_t(kMaxBoxes));
        for (size_t i = 0; i < nb; ++i) {
            const Box& b = in.boxes[i];
            u.box_c[i] = glm::vec4(b.c, b.inner > 0.0f ? b.inner : b.half.x);
            u.box_x[i] = glm::vec4(b.x, b.half.x);
            u.box_z[i] = glm::vec4(b.z, b.half.z);
            u.box_vel[i] = glm::vec4(b.vel, b.half.y);
            u.box_spin[i] = glm::vec4(b.spin, 0.0f, 0.0f, 0.0f);
        }
        u.floor_pl = glm::vec4(in.floor_n, in.floor_d);
        u.par2 = glm::vec4(T.rate, T.sigma, float(nl), G.clock);
        u.par3 = glm::vec4(T.shell, T.drag, T.rough, T.lift);
        u.par4 = glm::vec4(T.swell, T.eddy, T.gust, seed_period(0));
        u.par5 = glm::vec4(T.puff, T.puffhz, T.reach, T.kturb);
        u.dil = glm::vec4(T.dil.base, T.dil.wind, T.dil.turb, T.dil.spread);
        u.dil2 = glm::vec4(T.dil.half, T.dil.fade, T.dil.faint, T.dil.floor);
        u.swirl = glm::vec4(float(G.rolls.size()), T.rollf, T.slow, T.flame.heat);
        u.kinds = glm::vec4(T.kinds.settle, T.kinds.sink, T.kinds.dilute, T.flame.burn);
        u.lamp_dir[0].w = T.flame.soot_after;      // (the burnt flame's soot: smoke_fluid.comp pass 3)
        for (size_t i = 0; i < G.rolls.size(); ++i) {
            const Roll& r = G.rolls[i];
            u.roll_pos_g[i] = glm::vec4(r.pos, r.gamma);
            u.roll_axis_r[i] = glm::vec4(r.axis, r.core);
            u.roll_vel_l[i] = glm::vec4(r.vel, r.half_len);
        }
        u.par5.x = T.ribbon; u.par5.y = T.ribbonhz;      // (the puffs' own amount and pace are the CPU's now: w_puff)
        u.wind = glm::vec4(wind, volume ? 1.0f : 0.0f);
        {   // (towards the sun, as descriptors.cpp makes it; under the horizon the light volume looks up at the sky)
            const float pitch = glm::radians(rt_.sun_pitch_deg), yaw = glm::radians(rt_.sun_yaw_deg);
            glm::vec3 sun(std::cos(pitch) * std::sin(yaw), std::max(std::sin(pitch), 0.06f), std::cos(pitch) * std::cos(yaw));
            u.sun = glm::vec4(glm::normalize(sun), T.cool);
        }
        // THE GROUND under the grids: a lattice's heights where they are known, the car's plane where not yet. The
        // two finer grids take the lattice of 1.6 m under the cloud grid, the field its own of 6.4 m.
        const float ny = std::max(in.floor_n.y, 0.2f);
        auto ground = [&](const FloorMap& fm, glm::ivec2 first, bool count) {
            int known = 0;
            float lo = 1.0e9f, hi = -1.0e9f;
            for (int j = 0; j < kFloorN; ++j) for (int i = 0; i < kFloorN; ++i) {
                float h = 0.0f;
                if (fm.get(first.x + i, first.y + j, h)) ++known;
                else { const glm::vec2 p = FloorMap::place(first.x + i, first.y + j, fm.cell); h = (in.floor_d - in.floor_n.x * p.x - in.floor_n.z * p.y) / ny; }
                u.hgt[j * kFloorN + i] = h;
                lo = std::min(lo, h); hi = std::max(hi, h);
            }
            if (count) { G.floor_known = known; G.floor_lo = lo; G.floor_hi = hi; }
            const glm::vec2 p0 = FloorMap::place(first.x, first.y, fm.cell);
            u.floor_org = glm::vec4(p0.x, p0.y, fm.cell, 1.0f);
        };
        ground(in.floor, floor_first(cnew[1]), true);
        u.par = glm::vec4(T.buoy, T.conf, T.damp, 0.0f);
        u.car = glm::vec4(in.car, 0.0f);
        u.fine_fade = glm::vec4(1.0f);
        std::memcpy(G.ubo_ptr[0][slot], &u, sizeof(u));
        vmaFlushAllocation(allocator_, G.ubo_alloc[0][slot], 0, VK_WHOLE_SIZE);
        u.par = glm::vec4(T.buoy, T.conf2, T.damp, 0.0f);
        u.par4.w = seed_period(1);
        u.car.w = 0.0f;
        u.fine_fade = glm::vec4(kFadeSide, kFadeTop, 0.0f, 0.0f);
        std::memcpy(G.ubo_ptr[1][slot], &u, sizeof(u));
        vmaFlushAllocation(allocator_, G.ubo_alloc[1][slot], 0, VK_WHOLE_SIZE);
        ground(in.floor_field, floor_first_field(cnew[2]), false);
        // (the field's ground is its own lattice everywhere: the car's plane, good for 4 m, is not laid over 1.6 m cells)
        u.car = glm::vec4(in.car.x, -1.0e6f, in.car.z, 0.0f);
        u.car.x += 1.0e6f;
        u.par = glm::vec4(T.buoy, T.conf3, T.damp, 0.0f);
        u.par4.w = seed_period(2);
        u.fine_fade = glm::vec4(kOuterFadeSide, kOuterFadeTop, 0.0f, 0.0f);
        std::memcpy(G.ubo_ptr[2][slot], &u, sizeof(u));
        vmaFlushAllocation(allocator_, G.ubo_alloc[2][slot], 0, VK_WHOLE_SIZE);

        VkMemoryBarrier2 mb{};
        mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mb.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT;
        mb.dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_UNIFORM_READ_BIT;
        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.memoryBarrierCount = 1; dep.pMemoryBarriers = &mb;
        struct { glm::vec4 org, grid; glm::ivec4 shift; glm::vec4 fine, coarse; glm::ivec4 cnt; } pc{};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, G.pipeline);
        int bound = -1, fresh = 0;
        glm::ivec3 shift(0);
        // one pass of grid g over a step of `step` seconds
        auto pass = [&](int g, float step, int mode, int psrc, int div = 1) {
            if (bound != g) { vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 1, &G.set[g][slot], 0, nullptr); bound = g; }
            vkCmdPipelineBarrier2(cmd, &dep);
            mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            pc.org = glm::vec4(origin_world_of(g, G.cell[g]), step);
            pc.grid = glm::vec4(cell_of(g), 0.0f, float(mode), float(psrc));
            pc.shift = glm::ivec4(shift, g);
            pc.fine = g > 0 && G.lives[g - 1] ? glm::vec4(origin_world_of(g - 1, G.cell[g - 1]), cell_of(g - 1)) : glm::vec4(0.0f);
            pc.coarse = g + 1 < kLevels && G.lives[g + 1] ? glm::vec4(origin_world_of(g + 1, G.cell[g + 1]), cell_of(g + 1)) : glm::vec4(0.0f);
            pc.cnt = glm::ivec4(int(n), g == 0 ? nsolid : 0, int(nb), (Q.correct_air ? 1 : 0) | fresh);
            vkCmdPushConstants(cmd, G.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
            vkCmdDispatch(cmd, uint32_t(kNX / 8 / div), uint32_t(kNY / 8 / div), uint32_t(kNZ / 8 / div));
        };
        auto step_grid = [&](int g, float step) {
            // (a grid that was resting: what its pictures hold is read as empty - and what the coarser grid holds there comes in)
            shift = G.lives[g] ? cnew[g] - G.cell[g] : glm::ivec3(100000);
            G.cell[g] = cnew[g]; G.lives[g] = true;
            // (the carried patterns: one that is due starts afresh in this step's pass 3 - pc.cnt.w bits 2 and 4)
            const SeedPhase sp = seed_phase(G.clock, seed_period(g));
            fresh = (sp.ia != G.seed_a[g] ? 2 : 0) | (sp.ib != G.seed_b[g] ? 4 : 0);
            G.seed_a[g] = sp.ia; G.seed_b[g] = sp.ib;
            if (volume) { pass(g, step, 1, 0); pass(g, step, 2, 0); }
            pass(g, step, 3, 0);                              // (also what empties the smoke when it is not simulated)
            pass(g, step, 0, 0);
            if (Q.correct_air) pass(g, step, 11, 0);
            pass(g, step, 4, 0); pass(g, step, 5, 0); pass(g, step, 6, 0);
            pass(g, step, 10, 0);
            for (int k = 0; k < Q.pressure; ++k) pass(g, step, 7, k & 1);
            pass(g, step, 8, 0);
            shift = glm::ivec3(0); fresh = 0;
            ++G.log_stepped[g];
        };
        bool stepped[kLevels] = {};
        for (int st = 0; st < steps; ++st) {
            for (int g = 0; g < kLevels; ++g) {
                if (!want[g]) continue;
                G.owed[g] += dts;
                if (!level_steps(g, G.step_n)) continue;
                step_grid(g, std::min(G.owed[g], (g == 0 ? 2.0f : g == 1 ? 4.0f : 8.0f) * kStep));
                G.owed[g] = 0.0f; stepped[g] = true;
            }
            ++G.step_n;
        }
        if (volume)
            for (int g = kLevels - 1; g >= 0; --g) if (stepped[g]) pass(g, dts, 9, 0, kLightDiv);
        mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        vkCmdPipelineBarrier2(cmd, &dep);
    }
    ++G.log_frames;
    if (!G.live) return glm::vec4(0.0f);
    prof_mark(cmd, "smoke_sim");
    const glm::vec4 nowhere(0.0f, -1.0e6f, 0.0f, 0.0f);
    const glm::vec3 org = G.lives[0] ? origin_world(G.cell[0]) : glm::vec3(nowhere);
    const glm::vec3 org2 = G.lives[1] ? origin_world_outer(G.cell[1]) : glm::vec3(nowhere);
    const glm::vec3 org3 = G.lives[2] ? origin_world_field(G.cell[2]) : glm::vec3(nowhere);
    const bool draw = G.volume && volume && G.lives[2] && G.march && G.up;
    outer_corner() = glm::vec4(org2, draw && G.lives[1] ? 1.0f : 0.0f);
    field_corner() = glm::vec4(org3, draw ? 1.0f : 0.0f);

    // ---- THE PARTICLE LAYER (ninth round; smoke_tracers.cpp): the wheels of the car the finest grid serves emit tracers and
    //      vortons; they go with the finest grid's air and are splatted into the detail box the march reads
    smoketrc::FrameOut trc_out;
    {
        smoketrc::FrameIn ti;
        ti.cmd = cmd; ti.slot = slot; ti.dt = dt; ti.frame = frame_number_;
        ti.grid_org = org; ti.grid_ext = extent(); ti.grid_cell = kCell;
        ti.floor_y = in.floor_y; ti.wind = wind; ti.detail = smoke_detail();
        {   const float pitch = glm::radians(rt_.sun_pitch_deg), yaw = glm::radians(rt_.sun_yaw_deg);
            ti.sun = glm::normalize(glm::vec3(std::cos(pitch) * std::sin(yaw), std::max(std::sin(pitch), 0.06f), std::cos(pitch) * std::cos(yaw))); ti.sigma = T.sigma; }
        ti.dil = glm::vec4(T.dil.base, T.dil.wind, T.dil.turb, T.dil.spread); ti.dil2 = glm::vec4(T.dil.half, T.dil.fade, T.dil.faint, T.dil.floor);
        ti.allowed = draw && G.lives[0] && in.on;
        glm::vec3 fsum(0.0f), tsum(0.0f); int fn = 0;
        for (int i = 0; i < nw && ti.allowed; ++i) {
            const Source& s = in.src[size_t(i)];
            if (s.smoke <= 0.0f || s.kind == KEngine || s.kind == KFlame) continue;    // (burnt rubber's and - 2026-12-05 - a wheel's dust: tracers; an engine's smoke is the grids' alone)
            const bool dust = s.kind == KDust;
            smoketrc::Emitter e;
            e.patch = s.patch; e.half_width = s.half_width; e.axle = s.axle; e.spin_sign = s.spin >= 0.0f ? 1.0f : -1.0f;
            e.throw_vel = s.throw_vel * T.thr; e.smoke = dust ? 0.5f * std::min(s.smoke, 1.0f) : s.smoke; e.dust = dust;      // (dust: the vortons by half - the tread rolls it less than a burnout's smoke)
            // (the same mass the finest grid's source puts in: its burst (w_puff.z) and ribbons - smoke_fluid.comp ribbon)
            const PuffClock& pcl = G.puffs[size_t(i)];
            const float rx = 0.5f + 0.5f * std::sin(6.2831853f * T.ribbonhz * pcl.t + 1.7f * float(i));
            const float rib = dust ? 1.0f : (1.0f - std::clamp(T.ribbon, 0.0f, 1.0f)) + std::clamp(T.ribbon, 0.0f, 1.0f) * rx * rx / 0.375f;
            // (dust comes off evenly, as the grid's source of it does: w_puff.z for a kind that is not burnt rubber)
            const float pv = dust ? puff_value(pcl.t, pcl.len, 0.35f, T.pufftau, 0.6f) : puff_value(pcl.t, pcl.len, 1.0f, T.pufftau, T.pufflo);
            e.mass = smoketrc::tune().mass_rate * std::min(s.smoke, 2.5f) * pv * rib * dt;
            ti.em.push_back(e);
            fsum += s.patch; tsum += s.throw_vel - s.car_vel; ++fn;      // (the throw against the car: on a car that drives, its smoke and dust go back)
        }
        static glm::vec3 focus(0.0f);
        if (fn > 0) {
            glm::vec3 td(tsum.x, 0.0f, tsum.z);
            td = glm::length(td) > 1e-3f ? glm::normalize(td) : glm::vec3(0.0f);
            // (the box 1.3 m towards where the smoke goes - less where a wheel would come within 0.5 m of the box's side: four dusting wheels)
            float reach = 0.0f;
            for (const smoketrc::Emitter& e : ti.em) reach = std::max(reach, std::abs(glm::dot(e.patch - fsum / float(fn), td)));
            const glm::vec3 want = fsum / float(fn) + td * std::clamp(0.5f * smoketrc::box_extent().x - 0.5f - reach, 0.0f, 1.3f);
            focus = glm::length(focus) < 1.0f || glm::distance(focus, want) > 3.0f ? want : focus + (want - focus) * std::min(1.0f, 2.0f * dt);
        }
        ti.focus = focus;
        trc_out = smoketrc::update(device_, ti);
        if (trc_out.live) prof_mark(cmd, "smoke_trc");
    }

    // ---- THE MARCH: the volume into its half-size picture (premultiplied colour + coverage; aux)
    if (draw) {
        // (half the render size; the whole of it where the render size is small already - a picture rendered at
        //  640 x 360 for the upscaler would leave the smoke 320 x 180 texels: they showed from 15 m)
        G.div = int(render_extent_.height) <= Q.full_under ? 1 : 2;
        const VkExtent2D hx{ (render_extent_.width + uint32_t(G.div) - 1) / uint32_t(G.div), (render_extent_.height + uint32_t(G.div) - 1) / uint32_t(G.div) };
        if (G.half_ext.width != hx.width || G.half_ext.height != hx.height || !G.half_img[0]) {
            for (int i = 0; i < 2; ++i) {
                if (G.half_img[i]) G.grave.push_back({ G.half_img[i], G.half_alloc[i], G.half_view[i], frame_number_ });
                VkImageCreateInfo ici{};
                ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                ici.imageType = VK_IMAGE_TYPE_2D; ici.format = kHalf;
                ici.extent = { hx.width, hx.height, 1 }; ici.mipLevels = 1; ici.arrayLayers = 1;
                ici.samples = VK_SAMPLE_COUNT_1_BIT; ici.tiling = VK_IMAGE_TILING_OPTIMAL;
                ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
                VmaAllocationCreateInfo aci{}; aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                vk_check(vmaCreateImage(allocator_, &ici, &aci, &G.half_img[i], &G.half_alloc[i], nullptr), "smoke march picture");
                VkImageViewCreateInfo vci{};
                vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                vci.image = G.half_img[i]; vci.viewType = VK_IMAGE_VIEW_TYPE_2D; vci.format = kHalf;
                vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
                vk_check(vkCreateImageView(device_, &vci, nullptr, &G.half_view[i]), "smoke march view");
            }
            G.half_ext = hx;
        }
        {
            VkDescriptorImageInfo ii[2] = { { G.near_sampler, G.half_view[0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, { G.near_sampler, G.half_view[1], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
            VkWriteDescriptorSet w[2]{};
            for (uint32_t i = 0; i < 2; ++i) {
                w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = G.mset[slot]; w[i].dstBinding = 6 + i; w[i].descriptorCount = 1;
                w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[i].pImageInfo = &ii[i];
            }
            vkUpdateDescriptorSets(device_, 2, w, 0, nullptr);
        }
        MarchU m{};
        m.inv_vp = fv.inv_vp;
        m.prev_vp = G.have_prev ? G.prev_vp : fv.vp;
        m.org = glm::vec4(org, kCell);
        m.ext = glm::vec4(extent(), 1.0f);
        m.fwd = glm::vec4(-glm::normalize(glm::vec3(fv.inv_view[2])), in.floor_y);
        m.par = glm::vec4(T.sigma, float(frame_number_ % 64), dt, T.shadow);
        m.look = glm::vec4(T.lump, T.soft, T.wisp, T.step);
        m.look2 = glm::vec4(T.sdist, T.sshade, T.multi, T.sky);
        m.wind_int = glm::vec4(float(G.wind_int[0]), float(G.wind_int[1]), float(G.wind_int[2]), 0.0f);
        m.wind = glm::vec4(wind * kWindShareMid, 0.0f);
        m.albedo = glm::vec4(0.90f, 0.915f, 0.945f, 0.35f);
        m.sun_k = glm::vec4(0.0f);
        glm::vec3 lm(0.0f);
        for (const Lamp& l : in.lamps) lm += l.pos;
        m.lamp_dir = glm::vec4(in.lamps.empty() ? org : lm / float(in.lamps.size()), 0.0f);
        m.fade = glm::vec4(kFadeSide, kFadeTop, kOuterFadeSide, kOuterFadeTop);
        m.org2 = glm::vec4(org2, kCellOuter);
        m.ext2 = glm::vec4(extent_outer(), T.step2);
        m.misc = glm::vec4(float(G.div), Q.march, T.marble, T.calm);
        m.seed = glm::vec4(G.clock, seed_period(0), seed_period(1), seed_period(2));
        static const bool stripes = std::getenv("VIBE_SMOKE_STRIPES") != nullptr;     // VIBE_SMOKE_STRIPES=1: the smoke coloured red and blue in bands by where its air was (they turn as the air turns: a test of the rolls and of the carried detail)
        m.look3 = glm::vec4(T.ero, T.powder, T.crease, stripes ? 1.0f : 0.0f);
        m.torg = glm::vec4(trc_out.corner, trc_out.live ? 1.0f : 0.0f);
        m.text = glm::vec4(smoketrc::box_extent(), smoketrc::kBCell);
        // (the kinds of smoke: coloured by their dust and soot while the grids may still hold any - a cloud lives clear_after)
        static const bool kind_view = std::getenv("VIBE_SMOKE_KIND_VIEW") != nullptr;     // VIBE_SMOKE_KIND_VIEW=1: the smoke volume drawn by its kinds - red the dust's share, green the soot's, blue neither (tyre smoke)
        m.kinds = glm::vec4(G.kinds_idle <= rest_after + 1.0f ? 1.0f : 0.0f, kind_view ? 1.0f : 0.0f, T.flame.glow, 0.0f);      // (z: the flame's glow - smoke_march.frag sv_flame)
        m.dust_col = glm::vec4(glm::dot(in.dust_col, in.dust_col) > 0.0f ? in.dust_col : T.kinds.dust, 0.0f);      // (the ground's own colour: car_smoke.cpp)
        m.soot_col = glm::vec4(T.kinds.soot, 0.0f);
        // (the cars' bodies in the grids - the same boxes the simulation keeps the smoke out of: what interpolation and the
        //  particle layer's splats would still put inside a cabin is not drawn - the owner, 2026-12-08: "smoke ... should
        //  never be inside cars")
        for (size_t i = 0; i < std::min(in.boxes.size(), size_t(kMaxBoxes)); ++i) {
            const Box& b = in.boxes[i];
            m.cab_c[i] = glm::vec4(b.c, b.inner > 0.0f ? b.inner : b.half.x);
            m.cab_x[i] = glm::vec4(b.x, b.half.x);
            m.cab_z[i] = glm::vec4(b.z, b.half.z);
            m.cab_y[i] = glm::vec4(glm::cross(b.z, b.x), b.half.y);
        }
        m.org3 = glm::vec4(org3, kCellField);
        m.ext3 = glm::vec4(extent_field(), T.step3);
        m.fade3 = glm::vec4(kFieldFadeSide, kFieldFadeTop, 0.0f, 0.0f);
        std::memcpy(G.mubo_ptr[slot], &m, sizeof(m));
        vmaFlushAllocation(allocator_, G.mubo_alloc[slot], 0, VK_WHOLE_SIZE);

        for (int i = 0; i < 2; ++i) vkinit::transition_image(cmd, G.half_img[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo ca[2]{};
        for (int i = 0; i < 2; ++i) {
            ca[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            ca[i].imageView = G.half_view[i];
            ca[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ca[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;       // (every pixel is written)
            ca[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        }
        VkRenderingInfo ri{};
        ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea = { { 0, 0 }, G.half_ext };
        ri.layerCount = 1;
        ri.colorAttachmentCount = 2; ri.pColorAttachments = ca;
        vkCmdBeginRendering(cmd, &ri);
        VkViewport vpt{ 0.0f, 0.0f, float(G.half_ext.width), float(G.half_ext.height), 0.0f, 1.0f };
        VkRect2D sc{ { 0, 0 }, G.half_ext };
        vkCmdSetViewport(cmd, 0, 1, &vpt);
        vkCmdSetScissor(cmd, 0, 1, &sc);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.march);
        VkDescriptorSet sets[2] = { scene_desc_set_, G.mset[slot] };
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.mlayout, 0, 2, sets, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        for (int i = 0; i < 2; ++i) vkinit::transition_image(cmd, G.half_img[i], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        G.drawn = true;
        prof_mark(cmd, "smoke_march");
    }

    static const bool log_on = std::getenv("VIBE_LOG_SMOKE") != nullptr;
    if (log_on && (G.log_t += dt) >= 1.0f) {
        log::infof("[smoke] volume: corners (%.1f %.1f %.1f) / (%.1f %.1f %.1f) / (%.1f %.1f %.1f), live %d%d%d, %d of %d ground heights (%.2f .. %.2f m), %zu sources of which %d wheels, %zu bodies, %zu lamps, road %.2f; %d + %d + %d steps in %d frames (%d passes a step), detail %d, marched at 1/%d, drawn %s, %.1f s since a wheel smoked (%.1f in the finest grid); wind %.1f %.1f %.1f; look %d, air %d",
                   double(org.x), double(org.y), double(org.z), double(org2.x), double(org2.y), double(org2.z), double(org3.x), double(org3.y), double(org3.z), G.lives[0] ? 1 : 0, G.lives[1] ? 1 : 0, G.lives[2] ? 1 : 0,
                   G.floor_known, kFloorN * kFloorN, double(G.floor_lo), double(G.floor_hi), n, nw, in.boxes.size(), in.lamps.size(), double(in.floor_y), G.log_stepped[0], G.log_stepped[1], G.log_stepped[2], G.log_frames,
                   8 + Q.pressure + (Q.correct_air ? 1 : 0), smoke_detail(), G.div, G.drawn ? "yes" : "no", double(G.idle), double(G.idle_fine), double(wind.x), double(wind.y), double(wind.z), smoke_look(), smoke_air());
        {   // (the kinds of smoke: how many sources of each, whether the march colours by kind)
            int kc[4] = {};
            for (size_t i = 0; i < n; ++i) ++kc[std::clamp(in.src[i].kind, 0, 3)];
            log::infof("[smoke] kinds: %d tyre, %d engine, %d dust, %d flame sources (%d solid wheels); coloured by kind %s (%.1f s since dust or engine smoke fed it)", kc[0], kc[1], kc[2], kc[3], nsolid,
                       G.kinds_idle <= rest_after + 1.0f ? "yes" : "no", double(G.kinds_idle));
        }
        for (int g = 0; g < kLevels; ++g) G.log_stepped[g] = 0;
        G.log_frames = 0;
        G.log_t = 0.0f;
        if (G.rolls.empty()) G.log_shed = 0; else {
            // (the rolls: how many, how many were shed in the second, the youngest's and the oldest's core turn and size)
            const Roll* y = &G.rolls.front(); const Roll* o = &G.rolls.front();
            for (const Roll& r : G.rolls) { if (r.age < y->age) y = &r; if (r.age > o->age) o = &r; }
            log::infof("[smoke] rolls: %zu alive, %d shed in the last second; youngest %.2f s: %.1f rad/s, core %.2f m at (%.2f %.2f %.2f); oldest %.2f s: %.1f rad/s, core %.2f m at (%.2f %.2f %.2f)",
                       G.rolls.size(), G.log_shed, double(y->age), double(roll_omega(*y)), double(y->core), double(y->pos.x), double(y->pos.y), double(y->pos.z),
                       double(o->age), double(roll_omega(*o)), double(o->core), double(o->pos.x), double(o->pos.y), double(o->pos.z));
            G.log_shed = 0;
        }
    }
    return glm::vec4(org, G.lives[0] ? 1.0f : 0.0f);
}

// In the FX pass (gpu_particles_draw, after the half-size puffs): the marched volume over the lit picture.
void VulkanEngine::smoke_volume_draw(VkCommandBuffer cmd) {
    SmokeVol& G = g_sv;
    if (!G.drawn || !G.up) return;
    const uint32_t slot = uint32_t(frame_number_ % kFrameOverlap);
    VkDescriptorSet sets[2] = { scene_desc_set_, G.mset[slot] };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.up);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.mlayout, 0, 2, sets, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

// After the FX pass: the smoke's own motion vectors where it covers the picture (smoke_mv.frag).
void VulkanEngine::smoke_volume_motion(VkCommandBuffer cmd) {
    SmokeVol& G = g_sv;
    static const bool off = std::getenv("VIBE_SMOKE_NO_MV") != nullptr;
    if (!G.drawn || !G.mv || off || !motion_vec_image_) return;
    const uint32_t slot = uint32_t(frame_number_ % kFrameOverlap);
    vkinit::transition_image(cmd, motion_vec_image_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo ca{};
    ca.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    ca.imageView = motion_vec_view_;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri{};
    ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri.renderArea = { { 0, 0 }, render_extent_ };
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1; ri.pColorAttachments = &ca;
    vkCmdBeginRendering(cmd, &ri);
    VkViewport vpt{ 0.0f, 0.0f, float(render_extent_.width), float(render_extent_.height), 0.0f, 1.0f };
    VkRect2D sc{ { 0, 0 }, render_extent_ };
    vkCmdSetViewport(cmd, 0, 1, &vpt);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    VkDescriptorSet sets[2] = { scene_desc_set_, G.mset[slot] };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.mv);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G.mlayout, 0, 2, sets, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
    vkinit::transition_image(cmd, motion_vec_image_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

}  // namespace vibe
