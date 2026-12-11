#pragma once

#include <vulkan/vulkan.h>
#include <glm/mat4x4.hpp>

#include <future>
#include <string>
#include <vector>

namespace vibe::vkpipe {

// REVERSED DEPTH (shaders/depth_conv.glsl): what an empty scene depth buffer holds, and a depth test
// written for standard depth as the scene's buffer needs it.
#ifdef VIBE_REVZ
inline constexpr float kSceneDepthClear = 0.0f;
inline constexpr bool  kSceneDepthReversed = true;
#else
inline constexpr float kSceneDepthClear = 1.0f;
inline constexpr bool  kSceneDepthReversed = false;
#endif
// The projection's two depth terms as STANDARD depth has them: shaders turn the (standard) depth they read
// into a distance with these (P[2][2], P[3][2]); of a reversed projection they are -(1 + P[2][2]) and -P[3][2].
inline float std_p22(const glm::mat4& P) { return kSceneDepthReversed ? -(1.0f + P[2][2]) : P[2][2]; }
inline float std_p32(const glm::mat4& P) { return kSceneDepthReversed ? -P[3][2] : P[3][2]; }
inline VkCompareOp scene_depth_compare(VkCompareOp op, bool own_depth) {
    if (!kSceneDepthReversed || own_depth) return op;
    switch (op) {
    case VK_COMPARE_OP_LESS:             return VK_COMPARE_OP_GREATER;
    case VK_COMPARE_OP_LESS_OR_EQUAL:    return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case VK_COMPARE_OP_GREATER:          return VK_COMPARE_OP_LESS;
    case VK_COMPARE_OP_GREATER_OR_EQUAL: return VK_COMPARE_OP_LESS_OR_EQUAL;
    default:                             return op;
    }
}

VkShaderModule load_shader_module(VkDevice device, const std::string& spv_path);

struct GraphicsPipelineConfig {
    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;
    // Optional tessellation stages. When both are set, the builder adds
    // the TESC/TESE stages, switches input-assembly topology to
    // PATCH_LIST, and emits a VkPipelineTessellationStateCreateInfo with
    // `patch_control_points` control points per patch (3 = triangle
    // patches, which lets us reuse a normal triangle index buffer).
    VkShaderModule tesc = VK_NULL_HANDLE;
    VkShaderModule tese = VK_NULL_HANDLE;
    uint32_t patch_control_points = 0;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    // Single-attachment shorthand — used by every pipeline that has exactly
    // one color attachment. For multi-attachment output (e.g. cube.frag
    // writing scene_color at location 0 and motion vector at location 1),
    // populate `color_formats` instead; if non-empty it overrides this.
    VkFormat color_format = VK_FORMAT_UNDEFINED;
    std::vector<VkFormat> color_formats;
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    std::vector<VkVertexInputBindingDescription> vbindings;
    std::vector<VkVertexInputAttributeDescription> vattrs;
    // Wireframe debug — requires the fillModeNonSolid device feature.
    VkPolygonMode polygon_mode = VK_POLYGON_MODE_FILL;
    VkCullModeFlags cull = VK_CULL_MODE_BACK_BIT;
    VkFrontFace front_face = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    bool depth_test = true;
    bool depth_write = true;
    // LESS_OR_EQUAL is the safe default — same behaviour as LESS for geometry
    // drawn once, but lets a depth pre-pass + color pass coexist (the color
    // pass's fragment must pass against the *equal* depth value written
    // earlier).
    VkCompareOp depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;
    // REVERSED DEPTH (shaders/depth_conv.glsl): callers write their test for standard depth (LESS: the
    // nearer wins); in a VIBE_REVZ build the builder turns LESS / LESS_OR_EQUAL / GREATER / GREATER_OR_EQUAL
    // round for every pipeline that draws into the SCENE's depth. A pass with a projection and a depth
    // picture of its own (a shadow map, a height picture from above) sets this and is left as written.
    bool own_depth = false;
    // Triangle STRIPS instead of a triangle list (no primitive restart: one strip a draw or an instance).
    // A grid drawn without a vertex buffer runs its vertex shader twice a grid point this way, not six
    // times (water_grid.cpp).
    bool triangle_strip = false;
    int color_attachment_count = 1;

    // Per-attachment additive blend — used by the bloom upsample pass to
    // accumulate into the larger mip. Applied to ALL color attachments when
    // set; if you need mixed blend modes (one additive, others not) this
    // field needs to grow into a per-attachment vector — no caller needs
    // that today.
    bool additive_blend = false;

    // Standard alpha blending (SRC_ALPHA, ONE_MINUS_SRC_ALPHA) on color
    // attachment 0 ONLY. Used by the raymarched grass pipeline so blade
    // edges get real opacity against the underlying terrain while the
    // motion-vector attachment (location 1) stays opaque (TAA needs an
    // unblended motion read). Mutually exclusive with additive_blend.
    bool alpha_blend_color0_only = false;

    // Premultiplied alpha (ONE, ONE_MINUS_SRC_ALPHA) on all colour
    // attachments. Output alpha 0 = purely additive. Used by the FX pass.
    bool premultiplied_blend = false;

    // Sky fill: colour += src * dst.alpha (dst alpha = sky coverage),
    // alpha left untouched.
    bool dst_alpha_add_blend = false;

    // Each colour attachment's blend state as given (one per attachment; overrides the flags above when
    // its size matches the attachments'). The painted markings (render/paint.cpp) blend three ways at once.
    std::vector<VkPipelineColorBlendAttachmentState> blend_states;

    // Enables VK_DYNAMIC_STATE_DEPTH_BIAS so the caller can drive depth
    // bias per-frame via vkCmdSetDepthBias. Required for the shadow-map
    // depth-only pipeline (slope-scale + constant bias to combat acne).
    bool depth_bias_enable = false;

    // Enables attachment-based Variable Rate Shading on this pipeline.
    // Chains a VkPipelineFragmentShadingRateStateCreateInfoKHR with combiner
    // ops set to KEEP/REPLACE so the per-pixel shading rate is taken from
    // whatever VRS attachment is bound at draw time. Pipeline-rate and
    // primitive-rate paths are intentionally inert — engine drives VRS
    // entirely via the attachment.
    bool enable_vrs = false;
};

VkPipeline build_graphics_pipeline(VkDevice device, const GraphicsPipelineConfig& cfg);

// The same on a thread of its own, for the very large shaders (the terrain march, its
// variants, the ground bake, the mesh-terrain water) that the game starts without and takes
// over when they are ready. The builds run lowest `priority` first, then in the order they were
// asked for, at most compile_jobs() at once: a first-start compile of one of them takes the
// driver's compiler 3-5 GB of memory, and all five side by side took the game to 15 GB in use,
// 21 GB committed. VIBE_PIPELINE_COMPILE_JOBS=<n> sets the number (default 3 since the passes split; a second or third
// starts only while the working set + 1.5 GB stays under VIBE_PIPELINE_COMPILE_BUDGET_GB, default 6).
std::future<VkPipeline> build_graphics_pipeline_async(VkDevice device, const GraphicsPipelineConfig& cfg, int priority = 0);
int compile_jobs();

// THE START'S OWN BUILDS, SIDE BY SIDE (2026-12-04). The pipelines the first frame needs were built where
// they are asked for, one after the other on the main thread: with a filled cache that is milliseconds
// each, on a first-ever start it was 86 s of a 120 s start (the main cube shader 10 s, the lighting pass
// 6 s, the simple landscape 35 s, compose 14 s, the plants' 11 s) while fifteen cores did nothing.
// build_graphics_pipeline_startup asks for the build and returns at once; *out stays VK_NULL_HANDLE
// until startup_builds_finish() - called once, at the end of VulkanEngine::init(), before anything
// draws - which waits for all of them (the loading screen keeps moving) and fills every *out.
// They go through the queue above, ahead of every background build (the playable picture first), as
// many at once as the queue allows. RULES: main thread only; `out` must stay where it is until the
// finish; nothing between the two may read *out; the shader modules must live until the finish (the
// engine's are members, freed at shutdown). After the finish it is the plain synchronous build.
// VIBE_STARTUP_BUILDS_OLD=1: as before, each built where it is asked for.
// THE EARLY PASS (2026-12-04): VulkanEngine::init() calls init_descriptors and
// init_terrain_raymarch_pipeline once BEFORE the world is built, with this set: the first makes only the
// scene set's layout, the second the pipeline layout and the first-start landscape builds (36 s of compile
// on a first-ever start, which then runs under the world's 20 s instead of after it).
void set_early_pass(bool on);
bool early_pass();
void build_graphics_pipeline_startup(VkDevice device, const GraphicsPipelineConfig& cfg, VkPipeline* out);
void startup_builds_finish();
// At shutdown: the builds still waiting for their turn are not started (their futures give
// VK_NULL_HANDLE); a build already running is finished.
void cancel_queued_builds();
// ... and wait for the builds already running to finish (shutdown: they use shader modules and a
// pipeline cache that are destroyed after - freeing a module under a running compile was the
// device-lost on closing during a first-start compile).
void wait_running_builds();
// While held, no queued build starts (so builds asked for together start by priority, not by
// who asked first).
void hold_queued_builds(bool hold);

// What the background builds are doing, for the on-screen notice (loader_screen.cpp
// draw_compile_notice) - read straight from the queue above, so it follows whatever pipelines
// are queued (no list of them anywhere). A "batch" is everything queued since the queue was
// last empty. Estimates come from each build's last real compile time on this machine, kept in
// vibe_pipeline_times.txt next to vibe_pipeline.cache ("<key> <seconds>" a line; only builds
// that took 2 s or more are recorded - a quick one came from the cache and says nothing); a
// build never timed is guessed from its SPIR-V size (12.5 s per MB, at least 2 s: the full
// terrain shader, 10 MB, took 124 s on the RTX 4080).
struct CompileStatus {
    int total = 0;             // builds in this batch
    int done = 0;              // of them finished (or dropped at shutdown)
    int running = 0;
    std::string current;       // the running build's name (the first, if several), in plain words
    double current_elapsed = 0.0, current_estimate = 0.0;   // (s)
    double remaining = 0.0;    // estimated seconds until the whole batch is done
    double fraction = 0.0;     // 0 .. 1, by estimated time
    double batch_elapsed = 0.0;
    bool active = false;       // something is waiting or running
};
CompileStatus compile_status();

// Optional persistent pipeline cache. When set via set_pipeline_cache(), every
// build_graphics_pipeline() call after that hands the cache to Vulkan, so
// equivalent pipelines compile in milliseconds instead of seconds. The engine
// is expected to load the cache from disk at startup, set it here, and write
// the data back at shutdown.
void set_pipeline_cache(VkPipelineCache cache);
VkPipelineCache pipeline_cache();
// True ONCE after a batch of background builds has finished: the moment to write the pipeline cache to
// disk (a run that is killed, or ends before it exits cleanly, then keeps what the driver compiled).
bool take_batch_done();

// WHERE THE COMPILED SHADERS ARE: the folder `shaders` next to the exe that runs (every build folder has
// its own: build/, build_ship/, build_<name>/ - an exe always reads the shaders that were built with it);
// when there is none, `build/shaders` under the folder the game is started from, then the folder compiled in.
// load_shader_module looks a shader up by its file NAME in this folder, whatever folder the caller gave
// (VIBE_SHADER_OVERRIDE_DIR=<dir> first: a shader of the same name there is taken instead).
const std::string& shader_dir();
// The file name (no folder, no ".spv") a module made by load_shader_module came from; "" when unknown.
std::string module_name(VkShaderModule m);

// Shader modules read so far (the loading screen's "Preparing shaders 83 / 133").
int shaders_loaded();

} // namespace vibe::vkpipe
