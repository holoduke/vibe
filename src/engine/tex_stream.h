#pragma once
// TEXTURE STREAMING - the rule (2026-12-03). No Vulkan here: tests/test_tex_stream.cpp, tag [texstream].
//
// A streamed texture keeps only some of its mip chain in video memory: the levels from `resident`
// (0 = the whole texture) down to 1 x 1. Each frame the engine tells the planner the finest level
// anybody needs of each texture (`want`, a fractional level of detail from distance and texel
// density - lod_for) and the planner answers with what to load and what to let go:
//
//   NEED       a texture is raised to floor(want) as soon as there is room: most missing levels
//              first, then the nearest need.
//   BUDGET     the sum of what is resident never passes `budget_bytes`. When everything asked for
//              does not fit, EVERY texture gives up the same number of levels (`pressure`) - the
//              picture loses sharpness evenly instead of one texture going soft.
//   HYSTERESIS three of them, so nothing is loaded and dropped in turns:
//              - a level is let go only when the need has been coarser than it by `lod_margin`
//                for `drop_after_s` seconds on end (walking back and forth past a boundary loads
//                once), or at once when room is needed for a raise;
//              - `pressure` goes up as soon as the budget is passed but comes down only when the
//                sharper state fits in `fill` x budget;
//              - a raise is given out only when it fits under the budget with what is resident.
//   NO HITCH   at most `max_jobs` loads under way at a time (the engine reads the file on a
//              worker, uploads without waiting, swaps the image in when the GPU is done and fades
//              the sampler's lowest level in - vk_engine/tex_stream_gpu.cpp).
#include <cstdint>
#include <vector>

namespace vibe::texstream {

constexpr float kNobody = 99.0f;      // Item::want when nothing asked this round

struct Config {
    uint64_t budget_bytes = uint64_t(1024) << 20;
    float    fill         = 0.85f;    // pressure comes down only when the sharper state fits in fill x budget
    float    drop_after_s = 6.0f;
    float    lod_margin   = 0.6f;
    int      max_jobs     = 2;
    int      quality_bias = 0;        // added to every wanted level (+1: a level coarser everywhere)
};

struct Item {
    uint32_t w = 1, h = 1, mips = 1;  // the whole chain
    uint32_t format = 1;              // texpack::kFormatBC7 / kFormatRGBA8 (bytes per level)
    int   tail = 0;                   // the coarsest top it is ever cut to
    int   resident = 0;               // top level in video memory now
    int   target = -1;                // a load under way to this top (-1: none)
    bool  pinned = false;             // always wanted whole (the ground's materials, what nobody tracks)
    float want = kNobody;             // finest level asked for this round (set by the engine before plan())
    // the planner's own:
    double justified_at = 0.0;        // the last time its resident level was needed
    int    window_goal = 0;           // the finest level needed while it was not
    bool   seen = false;
};

struct Action { int item = -1; int level = 0; bool raise = false; };

// Bytes in video memory of an item kept from `level` down.
uint64_t bytes_from(const Item& it, int level);
// The coarsest top level for a texture when levels over `tail_dim` texels a side may be let go.
int tail_level(uint32_t w, uint32_t h, uint32_t mips, uint32_t tail_dim);

// The level of detail a surface asks of a texture `tex_w` texels wide: `dist` m away, `pix_angle`
// radians a rendered pixel, `uv_per_m` texture repeats per metre on the surface, `sampler_bias` the
// sampler's own (negative under an upscaler), `aniso_levels` how many levels anisotropic filtering
// may reach below (2 for 4x).
float lod_for(float dist, float pix_angle, float uv_per_m, uint32_t tex_w, float sampler_bias, float aniso_levels);

struct Planner {
    Config cfg;
    int    pressure = 0;              // levels everything gives up to fit the budget

    // What to start now. `now` in seconds; `jobs_running` loads already under way. Sets Item::target
    // of what it hands out (the engine sets `resident` and clears `target` when the load is in).
    std::vector<Action> plan(std::vector<Item>& items, double now, int jobs_running);
    // The level item `it` should have (need, quality, pressure) - what plan() works towards.
    int goal(const Item& it) const;
    // Resident bytes (a raise under way counted as done).
    static uint64_t resident_bytes(const std::vector<Item>& items);
};

}  // namespace vibe::texstream
