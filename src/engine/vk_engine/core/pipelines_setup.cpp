// Raster + compute pipeline creation and the render-target/attachment
// setup that depends on them: main world pipeline, terrain (mesh/raymarch/
// water), grass, scatter, shadow-LR, SVGF targets, VRS, low-res raymarch
// targets, GPU readback wiring, and the persistent pipeline cache.
// Split out of setup.cpp (maintainability pass).

#include "engine/vk_engine/internal.h"
#include "engine/cache_dir.h"
#include "engine/jobs.h"
#include "engine/vk_engine/state/svgf.h"
#include "engine/vk_engine/state/terrain_raymarch.h"
#include "engine/terrain_keep.h"
#include "engine/vk_engine/state/taa.h"
#include "engine/vk_engine/state/mesh_part_cull.h"
#include "engine/vk_engine/state/part_impostor.h"
#include "engine/vk_pipelines.h"
#include "engine/window.h"

#include <VkBootstrap.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <thread>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace vibe {

void VulkanEngine::init_pipeline() {
    std::string sd = VIBE_SHADER_DIR;
    vert_module_ = vkpipe::load_shader_module(device_, sd + "/cube.vert.spv");
    frag_module_ = vkpipe::load_shader_module(device_, sd + "/cube.frag.spv");

    VkPushConstantRange pc{};
    // Tessellation control/eval stages read pc (mvp/model/prev_mvp) for the
    // near-terrain tess pipeline, so the range must advertise them too —
    // referencing an unbacked stage is the same spec violation that bit
    // shadow.vert (VUID-...-10069).
    pc.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT |
                    VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
                    VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
    pc.offset = 0;
    pc.size = sizeof(PushConstants);

    VkPipelineLayoutCreateInfo plci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pNext = nullptr, .flags = 0,
        .setLayoutCount = 1, .pSetLayouts = &scene_desc_set_layout_,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &pc,
    };
    if (!pipeline_layout_)       // (made already by the early pass: init_terrain_raymarch_pipeline)
    vk_check(vkCreatePipelineLayout(device_, &plci, nullptr, &pipeline_layout_),
             "vkCreatePipelineLayout");

    vkpipe::GraphicsPipelineConfig cfg{};
    cfg.vert = vert_module_;
    cfg.frag = frag_module_;
    cfg.layout = pipeline_layout_;
    // Two color attachments: location 0 = HDR scene color, location 1 = RG16F
    // motion vector. cube.frag emits real per-instance motion via prev_mvp.
    cfg.color_formats = { scene_color_format_, motion_vec_format_,
                          gbuffer0_format_,    gbuffer1_format_ };
    cfg.depth_format = depth_format_;

    VkVertexInputBindingDescription vb{};
    vb.binding = 0;
    vb.stride = sizeof(Vertex);
    vb.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    cfg.vbindings.push_back(vb);

    VkVertexInputAttributeDescription a0{};
    a0.location = 0; a0.binding = 0;
    a0.format = VK_FORMAT_R32G32B32_SFLOAT;
    a0.offset = offsetof(Vertex, position);
    VkVertexInputAttributeDescription a1{};
    a1.location = 1; a1.binding = 0;
    a1.format = VK_FORMAT_R32G32B32_SFLOAT;
    a1.offset = offsetof(Vertex, normal);
    VkVertexInputAttributeDescription a2{};
    a2.location = 2; a2.binding = 0;
    a2.format = VK_FORMAT_R32G32_SFLOAT;
    a2.offset = offsetof(Vertex, uv);
    cfg.vattrs = { a0, a1, a2 };
    // Alpha blending DISABLED for now while diagnosing a "gray floor"
    // flicker on the castle ground when walking backwards. The blend
    // existed to let SPOM wall silhouette pixels (alpha = 0) show
    // terrain through brick cavities, but it appears to also produce
    // slight color drift on floor pixels under TAA + motion. With
    // blend off, opaque cube fragments are unchanged; only the
    // wall-silhouette cavity transparency is lost — visible as the
    // brick edge clipping at the geometric corner instead of
    // showing-through.
    cfg.alpha_blend_color0_only = false;

    vkpipe::build_graphics_pipeline_startup(device_, cfg, &pipeline_);          // (set at the end of init: vk_pipelines.h "the start's own builds")
    {
        frag_gbuf_module_ = vkpipe::load_shader_module(device_, sd + "/cube_gbuf.frag.spv");
        if (frag_gbuf_module_) {
            vkpipe::GraphicsPipelineConfig gcfg = cfg;
            gcfg.frag = frag_gbuf_module_;
            vkpipe::build_graphics_pipeline_startup(device_, gcfg, &pipeline_gbuf_);
        }
    }

    // Skinned characters: the same pipelines with cube_skin.vert and a second vertex stream
    // (bone indices and weights, packed as floats in a Vertex).
    skin_vert_module_ = vkpipe::load_shader_module(device_, sd + "/cube_skin.vert.spv");
    if (skin_vert_module_) {
        vkpipe::GraphicsPipelineConfig scfg = cfg;
        scfg.vert = skin_vert_module_;
        VkVertexInputBindingDescription sb = vb;
        sb.binding = 1;
        scfg.vbindings.push_back(sb);
        VkVertexInputAttributeDescription s0 = a0, s1 = a1, s2 = a2;
        s0.location = 3; s0.binding = 1;
        s1.location = 4; s1.binding = 1;
        s2.location = 5; s2.binding = 1;
        scfg.vattrs = { a0, a1, a2, s0, s1, s2 };
        vkpipe::build_graphics_pipeline_startup(device_, scfg, &pipeline_skin_);
        if (frag_gbuf_module_) {
            scfg.frag = frag_gbuf_module_;
            vkpipe::build_graphics_pipeline_startup(device_, scfg, &pipeline_skin_gbuf_);
        }
    }

    // Depth-only pre-pass pipeline. draw() runs render_world_depth_pass()
    // before the color pass to populate depth_image_ so the color pass's
    // depth_compare=LESS_OR_EQUAL early-rejects occluded fragments before
    // cube.frag's heavy inline-RT body executes. Particles, projectiles and
    // the viewmodel skip the prepass (sparse / screen-space).
    {
        std::string sd2 = VIBE_SHADER_DIR;
        depth_frag_module_ = vkpipe::load_shader_module(device_, sd2 + "/cube_depth.frag.spv");
        depth_vert_module_ = vkpipe::load_shader_module(device_, sd2 + "/cube_depth.vert.spv");
    }
    vkpipe::GraphicsPipelineConfig dcfg = cfg;
    // IMPORTANT: depth pre-pass uses the SAME vert shader as the color
    // pass. Splitting it into a minimal cube_depth.vert sounds like a
    // perf win (no varyings, fewer matrix multiplies) but the SPIR-V
    // optimiser produced gl_Position values that differed from
    // cube.vert by 1 ULP — enough that the color pass's
    // LESS_OR_EQUAL test against the prepass depth flipped per-pixel
    // every frame on the castle floor. Symptom: gray-blue (sky clear
    // colour) flicker on close-by floor pixels when the camera moves.
    dcfg.vert = vert_module_;
    dcfg.frag = depth_frag_module_;
    // Depth-only pre-pass: no color attachments at all. Clear the inherited
    // color_formats vector — otherwise build_graphics_pipeline would pick its
    // size over color_attachment_count and we'd end up with a pipeline that
    // declares 2 color attachments while the prepass render-pass has none.
    dcfg.color_formats.clear();
    dcfg.color_attachment_count = 0;
    dcfg.depth_write = true;
    dcfg.depth_test = true;
    dcfg.depth_compare = VK_COMPARE_OP_LESS;
    depth_pipeline_ = vkpipe::build_graphics_pipeline(device_, dcfg);
    part_batch_keep_configs(cfg, dcfg);      // (the batched mesh parts' builds of these: mesh_part_cull.cpp)
    part_imp_keep_configs(cfg, dcfg);        // (the far mesh-part cards' pipelines: part_impostor.cpp)
    log::info("graphics + depth-prepass pipelines built");
}

void VulkanEngine::init_terrain_pipelines() {
    std::string sd = VIBE_SHADER_DIR;
    terrain_vert_module_ = vkpipe::load_shader_module(device_, sd + "/terrain.vert.spv");
    terrain_shadow_vert_module_ =
        vkpipe::load_shader_module(device_, sd + "/terrain_shadow.vert.spv");

    // Quadtree CLOD vertex input:
    //   binding 0 = shared patch mesh (Vertex reused: position.xyz =
    //               grid_x, skirt_flag, grid_z), per-vertex.
    //   binding 1 = ClodInstance (2×vec4), per-INSTANCE.
    VkVertexInputBindingDescription b0{};
    b0.binding = 0; b0.stride = sizeof(Vertex);
    b0.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputBindingDescription b1{};
    b1.binding = 1; b1.stride = sizeof(ClodInstance);
    b1.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    auto attr = [](uint32_t loc, uint32_t binding, VkFormat fmt, uint32_t off) {
        VkVertexInputAttributeDescription a{};
        a.location = loc; a.binding = binding; a.format = fmt; a.offset = off;
        return a;
    };
    std::vector<VkVertexInputAttributeDescription> vattrs = {
        attr(0, 0, VK_FORMAT_R32G32B32_SFLOAT,    offsetof(Vertex, position)),
        attr(1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0),
        attr(2, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16),
    };

    // Color pass — same color/depth formats as cube pipeline.
    {
        vkpipe::GraphicsPipelineConfig cfg{};
        cfg.vert = terrain_vert_module_;
        cfg.frag = frag_module_;       // shared cube.frag
        cfg.layout = pipeline_layout_;
        cfg.color_formats = { scene_color_format_, motion_vec_format_,
                          gbuffer0_format_,    gbuffer1_format_ };
        cfg.depth_format = depth_format_;
        // Cull NONE: skirt strips are emitted double-sided and steep
        // geomorphed quads can flip winding transiently.
        cfg.cull = VK_CULL_MODE_NONE;
        cfg.vbindings = { b0, b1 };
        cfg.vattrs = vattrs;
        vkpipe::build_graphics_pipeline_startup(device_, cfg, &terrain_pipeline_);          // (these three: set at the end of init - vk_pipelines.h "the start's own builds")
        if (frag_gbuf_module_) {
            // Terrain-only G-buffer variant (falls back to the generic one).
            if (!frag_gbuf_terrain_module_)
                frag_gbuf_terrain_module_ = vkpipe::load_shader_module(
                    device_, std::string(VIBE_SHADER_DIR) + "/cube_gbuf_terrain.frag.spv");
            vkpipe::GraphicsPipelineConfig gcfg = cfg;
            gcfg.frag = frag_gbuf_terrain_module_ ? frag_gbuf_terrain_module_ : frag_gbuf_module_;
            vkpipe::build_graphics_pipeline_startup(device_, gcfg, &terrain_gbuf_pipeline_);
        }
        // Wireframe variant (debug mesh-density view).
        {
            vkpipe::GraphicsPipelineConfig wcfg = cfg;
            wcfg.polygon_mode = VK_POLYGON_MODE_LINE;
            vkpipe::build_graphics_pipeline_startup(device_, wcfg, &terrain_wire_pipeline_);
        }
    }

    // Depth pre-pass — same terrain.vert, so gl_Position is bit-identical
    // to the colour pass and LESS_OR_EQUAL never rejects.
    {
        vkpipe::GraphicsPipelineConfig cfg{};
        cfg.vert = terrain_vert_module_;
        cfg.frag = depth_frag_module_;
        cfg.layout = pipeline_layout_;
        cfg.color_attachment_count = 0;
        cfg.depth_format = depth_format_;
        cfg.depth_compare = VK_COMPARE_OP_LESS;
        cfg.cull = VK_CULL_MODE_NONE;
        cfg.vbindings = { b0, b1 };
        cfg.vattrs = vattrs;
        terrain_depth_pipeline_ = vkpipe::build_graphics_pipeline(device_, cfg);
    }

    // Sun-shadow caster pipeline — terrain_shadow.vert mirrors the height
    // fetch + geomorph so casters match the camera-pass surface. Uses the
    // MAIN pipeline layout (needs set 0 for the heightmap + camera pos),
    // unlike the slim sun_shadow layout the brush casters use.
    {
        vkpipe::GraphicsPipelineConfig cfg{};
        cfg.vert = terrain_shadow_vert_module_;
        cfg.frag = VK_NULL_HANDLE;          // depth-only
        cfg.layout = pipeline_layout_;
        cfg.color_attachment_count = 0;
        cfg.depth_format = VK_FORMAT_D32_SFLOAT;
        cfg.cull = VK_CULL_MODE_NONE;
        cfg.depth_test = true;
        cfg.depth_write = true;
        cfg.depth_compare = VK_COMPARE_OP_LESS;
        cfg.own_depth = true;               // (the shadow map: its own projection and depth picture)
        cfg.depth_bias_enable = true;       // dynamic slope/constant bias
        cfg.vbindings = { b0, b1 };
        cfg.vattrs = vattrs;
        terrain_shadow_pipeline_ = vkpipe::build_graphics_pipeline(device_, cfg);
    }
    log::info("terrain pipelines built (quadtree CDLOD, vertex-free)");
}

void VulkanEngine::destroy_terrain_pipelines() {
    if (terrain_pipeline_)        vkDestroyPipeline(device_, terrain_pipeline_, nullptr);
    if (terrain_gbuf_pipeline_)   vkDestroyPipeline(device_, terrain_gbuf_pipeline_, nullptr);
    terrain_gbuf_pipeline_ = VK_NULL_HANDLE;
    if (terrain_depth_pipeline_)  vkDestroyPipeline(device_, terrain_depth_pipeline_, nullptr);
    if (terrain_wire_pipeline_)   vkDestroyPipeline(device_, terrain_wire_pipeline_, nullptr);
    if (terrain_shadow_pipeline_) vkDestroyPipeline(device_, terrain_shadow_pipeline_, nullptr);
    if (terrain_vert_module_)     vkDestroyShaderModule(device_, terrain_vert_module_, nullptr);
    if (terrain_shadow_vert_module_)
        vkDestroyShaderModule(device_, terrain_shadow_vert_module_, nullptr);
    terrain_pipeline_ = terrain_depth_pipeline_ = VK_NULL_HANDLE;
    terrain_wire_pipeline_ = terrain_shadow_pipeline_ = VK_NULL_HANDLE;
    terrain_vert_module_ = terrain_shadow_vert_module_ = VK_NULL_HANDLE;
}

// The ground shader's variants built on demand (terrain_rm_request_variant): their pipeline set-up.
static vkpipe::GraphicsPipelineConfig g_rm_variant_cfg[3];
static bool g_rm_variant_ok[3] = { false, false, false };
// The mesh terrain's water plane, also on demand (terrain_water_plane_request).
static vkpipe::GraphicsPipelineConfig g_water_plane_cfg;
static bool g_water_plane_ok = false;

static bool g_lite_asked_early = false;

void VulkanEngine::init_terrain_raymarch_pipeline() {
    std::string sd = VIBE_SHADER_DIR;
    // THE EARLY PASS (vk_pipelines.h early_pass; VulkanEngine::init before init_world): the first-start landscape
    // builds are asked for now - with a pipeline layout made here from the scene set's layout (the same lines as
    // init_pipeline, which then keeps it) - and everything else of this function waits for its usual call.
    const bool early = vkpipe::early_pass();
    if (early && !pipeline_layout_ && scene_desc_set_layout_) {
        VkPushConstantRange pc{};
        pc.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
        pc.offset = 0;
        pc.size = sizeof(PushConstants);
        VkPipelineLayoutCreateInfo plci{};
        plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci.setLayoutCount = 1; plci.pSetLayouts = &scene_desc_set_layout_;
        plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pc;
        vk_check(vkCreatePipelineLayout(device_, &plci, nullptr, &pipeline_layout_), "vkCreatePipelineLayout (early)");
    }
    if (early && !pipeline_layout_) return;
    if (!terrain_raymarch_vert_module_) terrain_raymarch_vert_module_ = vkpipe::load_shader_module(
        device_, sd + "/terrain_raymarch.vert.spv");
    if (!early) terrain_raymarch_frag_module_ = vkpipe::load_shader_module(
        device_, sd + "/terrain_raymarch.frag.spv");

    vkpipe::GraphicsPipelineConfig cfg{};
    cfg.vert = terrain_raymarch_vert_module_;
    cfg.frag = terrain_raymarch_frag_module_;
    cfg.layout = pipeline_layout_;          // shares the cube push-constant layout
    cfg.color_formats = { scene_color_format_, motion_vec_format_,
                          gbuffer0_format_,    gbuffer1_format_ };
    cfg.depth_format = depth_format_;
    // No vertex bindings — the vert builds NDC corners from gl_VertexIndex.
    cfg.cull = VK_CULL_MODE_NONE;
    cfg.depth_test = true;
    cfg.depth_write = true;
    // LESS_OR_EQUAL so gl_FragDepth = far_plane fragments don't get
    // rejected by the cleared depth buffer (which is also 1.0).
    cfg.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;
    // Attachment-based VRS — center 1×1, edges 2×2, corners 4×4. Pipeline
    // takes the per-pixel rate from the attachment bound at draw begin.
    cfg.enable_vrs = vrs_supported_;

    // The small first-start build: ready at once, drawn until the full shader is.
    const bool lite_asked = g_lite_asked_early;      // (by the early pass: its builds are on their way)
    g_lite_asked_early = false;
    if (!terrain_raymarch_lite_module_) terrain_raymarch_lite_module_ = vkpipe::load_shader_module(device_, sd + "/terrain_raymarch_lite.frag.spv");
    if (terrain_raymarch_lite_module_ && !lite_asked) {
        vkpipe::GraphicsPipelineConfig li = cfg;
        li.frag = terrain_raymarch_lite_module_;
        vkpipe::build_graphics_pipeline_startup(device_, li, &terrain_raymarch_lite_pipeline_);      // (set at the end of init)
        {       // (the low-resolution terrain pass: a second compile - always, "simplest shading" may ask for it at any time)
            li.color_formats = { scene_color_format_, motion_vec_format_ };
            li.enable_vrs = false;
            vkpipe::build_graphics_pipeline_startup(device_, li, &terrain_raymarch_lite_lr_pipeline_);
        }
    }
    if (early) { g_lite_asked_early = terrain_raymarch_lite_module_ != VK_NULL_HANDLE; return; }
    // The low-resolution march (frame.cpp "march pre-pass"): a cut-down build of the same
    // shader, one R32F output, no depth. Small: the driver compiles it at once.
    tr_->march_module = vkpipe::load_shader_module(device_, sd + "/terrain_march_lo.frag.spv");
    if (tr_->march_module) {
        vkpipe::GraphicsPipelineConfig mo = cfg;
        mo.frag = tr_->march_module;
        mo.color_formats = { VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT };   // the march's distance, the shadow terms
        mo.depth_format = VK_FORMAT_UNDEFINED;
        mo.depth_test = false;
        mo.depth_write = false;
        mo.enable_vrs = false;
        vkpipe::build_graphics_pipeline_startup(device_, mo, &tr_->march_pipeline);
    }
    // The ground's shading rate (terrain_vrs.frag): one R8 number per tile, from the march's picture.
    tr_->vrs_module = vrs_supported_ ? vkpipe::load_shader_module(device_, sd + "/terrain_vrs.frag.spv") : VK_NULL_HANDLE;
    if (tr_->vrs_module) {
        vkpipe::GraphicsPipelineConfig vr = cfg;
        vr.frag = tr_->vrs_module;
        vr.color_formats = { VK_FORMAT_R8_UINT };
        vr.depth_format = VK_FORMAT_UNDEFINED;
        vr.depth_test = false;
        vr.depth_write = false;
        vr.enable_vrs = false;
        tr_->vrs_pipeline = vkpipe::build_graphics_pipeline(device_, vr);
    }
    // Three builds in the background, in the queue of the large builds (vk_pipelines.h: one
    // at a time by default - side by side the driver's compiler took many GB for each):
    // collected by finish_terrain_raymarch_pipeline(). Order: the ground's bake (terrain_bake.cpp),
    // the full shader, its low-resolution build, then the summer build (only 0.2 - 0.4 ms faster
    // than the full one, which is drawn till then) and the mesh terrain's water.
    init_terrain_water_pass();      // (terrain_water_pass.cpp: queued before the ground builds, which need it)
    const VkDevice dev = device_;
    auto build = [dev](const vkpipe::GraphicsPipelineConfig& c, int prio = 0) { return vkpipe::build_graphics_pipeline_async(dev, c, prio); };
    terrain_rm_build_[0] = build(cfg);
    {
        // No snow, no winter code: a build of the same shader without it (0.2 - 0.4 ms).
        terrain_raymarch_summer_module_ = vkpipe::load_shader_module(device_, sd + "/terrain_raymarch_summer.frag.spv");
        if (terrain_raymarch_summer_module_) {
            g_rm_variant_cfg[1] = cfg;
            g_rm_variant_cfg[1].frag = terrain_raymarch_summer_module_;
            g_rm_variant_ok[1] = true;
        }
    }
    {
        g_rm_variant_cfg[2] = cfg;
        g_rm_variant_cfg[2].color_formats = { scene_color_format_, motion_vec_format_ };
        g_rm_variant_cfg[2].enable_vrs = false;
        g_rm_variant_ok[2] = true;
    }
    // (the summer and the low-resolution builds are not compiled at start: only when a frame asks
    //  for them - terrain_rm_request_variant - so a first start compiles what the settings use)
}

// A variant of the ground shader (1 summer, 2 low-resolution) is wanted by this frame: queued once,
// collected by finish_terrain_raymarch_pipeline; the frame draws what it has meanwhile.
void VulkanEngine::terrain_rm_request_variant(int i) {
    if (i < 1 || i > 2 || !g_rm_variant_ok[i] || terrain_rm_build_[i].valid()) return;
    if ((i == 1 && terrain_raymarch_summer_pipeline_) || (i == 2 && terrain_raymarch_lr_pipeline_)) return;
    g_rm_variant_ok[i] = false;
    terrain_rm_build_[i] = vkpipe::build_graphics_pipeline_async(device_, g_rm_variant_cfg[i], i == 1 ? 1 : 0);
}

void VulkanEngine::finish_terrain_raymarch_pipeline(int mode) {
    if (terrain_water_build_.valid() &&
        (mode == 2 || terrain_water_build_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready))
        terrain_water_pipeline_ = terrain_water_build_.get();
    if (!terrain_rm_build_[0].valid() && !terrain_rm_build_[1].valid() && !terrain_rm_build_[2].valid()) return;
    const bool was = terrain_rm_build_[0].valid();
    VkPipeline* dst[3] = { &terrain_raymarch_pipeline_, &terrain_raymarch_summer_pipeline_, &terrain_raymarch_lr_pipeline_ };
    const auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        int left = 0;
        for (int i = 0; i < 3; ++i) {
            if (!terrain_rm_build_[i].valid()) continue;
            if (terrain_rm_build_[i].wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) *dst[i] = terrain_rm_build_[i].get();
            else if (mode == 2 || i == 0) ++left;
        }
        if (left == 0 || mode == 0) {
            if (was && !terrain_rm_build_[0].valid()) log::info("terrain raymarch: the full shader is compiled - in use from this frame");
            break;
        }
        // Still compiling: this only happens on a first start (or after a driver update).
        const float s = std::chrono::duration<float>(std::chrono::steady_clock::now() - t0).count();
        char label[160];
        {
            // (the same numbers as the in-game notice: vk_pipelines.cpp compile_status)
            const vkpipe::CompileStatus cs = vkpipe::compile_status();
            if (cs.active)
                std::snprintf(label, sizeof(label), "Preparing shaders for your graphics card - %d of %d, about %d s left",
                              std::min(cs.total, cs.done + std::max(cs.running, 1)), cs.total, int(cs.remaining + 0.5));
            else
                std::snprintf(label, sizeof(label), "Preparing shaders for your graphics card (%d s)", int(s));
        }
        present_loader_frame(s > 1.5f ? label : "Ready", 0.97f);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (mode == 0) return;
    const float s = std::chrono::duration<float>(std::chrono::steady_clock::now() - t0).count();
    log::infof("terrain raymarch pipeline built (vrs=%s; waited %.1f s after the rest of the start-up)",
               vrs_supported_ ? "on" : "off", s);
}

void VulkanEngine::destroy_terrain_raymarch_pipeline() {
    // A build still running must not outlive its shader modules: wait for it. Quietly - this is
    // shutdown, and presenting "loading" frames here (as the wait at start-up does) ran into
    // frame generation timing out on them: a device-lost error on the way out.
    for (auto& f : terrain_rm_build_) if (f.valid()) f.wait();
    destroy_terrain_water_pass();
    if (terrain_water_build_.valid()) terrain_water_build_.wait();
    finish_terrain_raymarch_pipeline();          // (all ready now: just collects them)
    if (terrain_raymarch_lite_pipeline_)    vkDestroyPipeline(device_, terrain_raymarch_lite_pipeline_, nullptr);
    if (terrain_raymarch_lite_lr_pipeline_) vkDestroyPipeline(device_, terrain_raymarch_lite_lr_pipeline_, nullptr);
    if (terrain_raymarch_lite_module_)      vkDestroyShaderModule(device_, terrain_raymarch_lite_module_, nullptr);
    if (tr_->march_pipeline) vkDestroyPipeline(device_, tr_->march_pipeline, nullptr);
    if (tr_->march_module)   vkDestroyShaderModule(device_, tr_->march_module, nullptr);
    tr_->march_pipeline = VK_NULL_HANDLE;
    tr_->march_module = VK_NULL_HANDLE;
    if (tr_->vrs_pipeline) vkDestroyPipeline(device_, tr_->vrs_pipeline, nullptr);
    if (tr_->vrs_module)   vkDestroyShaderModule(device_, tr_->vrs_module, nullptr);
    tr_->vrs_pipeline = VK_NULL_HANDLE;
    tr_->vrs_module = VK_NULL_HANDLE;
    terrain_raymarch_lite_pipeline_ = terrain_raymarch_lite_lr_pipeline_ = VK_NULL_HANDLE;
    terrain_raymarch_lite_module_ = VK_NULL_HANDLE;
    if (terrain_raymarch_lr_pipeline_) {
        vkDestroyPipeline(device_, terrain_raymarch_lr_pipeline_, nullptr);
        terrain_raymarch_lr_pipeline_ = VK_NULL_HANDLE;
    }
    if (terrain_raymarch_pipeline_) {
        vkDestroyPipeline(device_, terrain_raymarch_pipeline_, nullptr);
        terrain_raymarch_pipeline_ = VK_NULL_HANDLE;
    }
    if (terrain_raymarch_summer_pipeline_) {
        vkDestroyPipeline(device_, terrain_raymarch_summer_pipeline_, nullptr);
        terrain_raymarch_summer_pipeline_ = VK_NULL_HANDLE;
    }
    if (terrain_raymarch_summer_module_) {
        vkDestroyShaderModule(device_, terrain_raymarch_summer_module_, nullptr);
        terrain_raymarch_summer_module_ = VK_NULL_HANDLE;
    }
    if (terrain_raymarch_vert_module_) {
        vkDestroyShaderModule(device_, terrain_raymarch_vert_module_, nullptr);
        terrain_raymarch_vert_module_ = VK_NULL_HANDLE;
    }
    if (terrain_raymarch_frag_module_) {
        vkDestroyShaderModule(device_, terrain_raymarch_frag_module_, nullptr);
        terrain_raymarch_frag_module_ = VK_NULL_HANDLE;
    }
}

void VulkanEngine::init_terrain_water_pipeline() {
    // 64x64 subdivided water grid covering +-2048 m (~64 m per cell).
    // Was a single 2-triangle quad spanning +-8192 m. Perspective-
    // correct interpolation of the world-position varying (vWPos)
    // across triangles that huge has bounded float32 precision in
    // the barycentric weights. At the shoreline (~50-200 m from
    // camera) that translated to ~cm-scale per-frame wobble of
    // wpos.xz as the camera changed, which the user perceived as
    // "the water height jumps" since meshHeight(wpos.xz) -> shore
    // alpha is sensitive to small xz shifts at the iso-line.
    // Smaller triangles bound the barycentric precision tightly
    // (per-triangle vert distance <= 64 m means barycentric error
    // -> world error stays <= mm).
    constexpr int   kGrid = 64;             // 64x64 quads = 65x65 verts
    constexpr float kHalf = 2048.0f;        // +-2048 m total span
    constexpr float kStep = (2.0f * kHalf) / float(kGrid);
    std::vector<Vertex> verts;
    verts.reserve((kGrid + 1) * (kGrid + 1));
    for (int j = 0; j <= kGrid; ++j) {
        for (int i = 0; i <= kGrid; ++i) {
            float x = -kHalf + float(i) * kStep;
            float z = -kHalf + float(j) * kStep;
            Vertex vt{};
            vt.position = { x, 0.0f, z };
            vt.normal   = { 0.0f, 1.0f, 0.0f };
            vt.uv       = { float(i) / float(kGrid),
                            float(j) / float(kGrid) };
            verts.push_back(vt);
        }
    }
    std::vector<uint32_t> indices;
    indices.reserve(kGrid * kGrid * 6);
    for (int j = 0; j < kGrid; ++j) {
        for (int i = 0; i < kGrid; ++i) {
            uint32_t a = uint32_t(j * (kGrid + 1) + i);
            uint32_t b = a + 1;
            uint32_t c = a + (kGrid + 1);
            uint32_t d = c + 1;
            indices.push_back(a); indices.push_back(b); indices.push_back(d);
            indices.push_back(a); indices.push_back(d); indices.push_back(c);
        }
    }
    water_plane_mesh_ = create_mesh_from_data(
        device_, allocator_, graphics_queue_, graphics_queue_family_,
        verts.data(), static_cast<uint32_t>(verts.size()),
        indices.data(), static_cast<uint32_t>(indices.size()));

    std::string sd = VIBE_SHADER_DIR;
    water_vert_module_ = vkpipe::load_shader_module(
        device_, sd + "/water.vert.spv");
    water_frag_module_ = vkpipe::load_shader_module(
        device_, sd + "/water.frag.spv");

    vkpipe::GraphicsPipelineConfig cfg{};
    cfg.vert = water_vert_module_;
    cfg.frag = water_frag_module_;
    cfg.layout = pipeline_layout_;          // shares the cube push-constant layout
    cfg.color_formats = { scene_color_format_, motion_vec_format_,
                          gbuffer0_format_,    gbuffer1_format_ };
    cfg.depth_format = depth_format_;

    VkVertexInputBindingDescription vb{};
    vb.binding = 0;
    vb.stride = sizeof(Vertex);
    vb.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    cfg.vbindings.push_back(vb);
    VkVertexInputAttributeDescription a0{};
    a0.location = 0; a0.binding = 0;
    a0.format = VK_FORMAT_R32G32B32_SFLOAT;
    a0.offset = offsetof(Vertex, position);
    cfg.vattrs = { a0 };

    cfg.cull = VK_CULL_MODE_NONE;           // visible from above and below
    // depth_test ON — the only reliable way to hide water at pixels
    // where terrain is in front. Multiple software approaches
    // (12-step ray-vs-heightmap, adaptive 16-48 step, with/without
    // bias) all had failure modes: foam floating above terrain,
    // residual see-through, killed shore band, etc. The hardware
    // depth-test silhouette wobbles per TAA jitter, which is mostly
    // hidden by the +2 m water-plane lift in water.vert — wobble
    // lives in the transparent band where shore_alpha = 0.
    cfg.depth_test = true;
    cfg.depth_write = false;
    cfg.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;
    // Depth bias enabled so the water plane sits "slightly behind" the
    // terrain mesh at every coplanar pixel. Without bias, the flat
    // water plane and the displaced terrain produce identical NDC
    // depth at their geometric intersection — perspective-interp
    // precision differences between a 2-triangle plane and a finely
    // tessellated mesh flip depth-test pass/fail per pixel as the
    // camera moves, and that flipping reads to the user as "the
    // water height is jumping" at the shoreline. With +bias terrain
    // wins all ties, the visible water/land boundary is the heightmap
    // iso-line decided shader-side via shore_alpha, frame-stable.
    cfg.depth_bias_enable = true;
    // Alpha-blend colour only (motion stays opaque for TAA). The frag
    // feathers the water alpha to 0 over the last ~0.35 m of depth at
    // the shoreline so the terrain↔water plane intersection dissolves
    // into the wet shore instead of z-fighting into a jittery line.
    cfg.alpha_blend_color0_only = true;
    cfg.enable_vrs = vrs_supported_;

    // (Only drawn with the mesh terrain; another large shader. Built on a thread, never waited
    // for: the draw skips it until it is there.)
    // (now only when the mesh terrain draws water: terrain_water_plane_request)
    g_water_plane_cfg = cfg;
    g_water_plane_ok = true;
}

void VulkanEngine::terrain_water_plane_request() {
    if (!g_water_plane_ok || terrain_water_pipeline_ || terrain_water_build_.valid()) return;
    g_water_plane_ok = false;
    terrain_water_build_ = vkpipe::build_graphics_pipeline_async(device_, g_water_plane_cfg, 2);
}

void VulkanEngine::destroy_terrain_water_pipeline() {
    if (terrain_water_build_.valid()) terrain_water_pipeline_ = terrain_water_build_.get();
    if (terrain_water_pipeline_) {
        vkDestroyPipeline(device_, terrain_water_pipeline_, nullptr);
        terrain_water_pipeline_ = VK_NULL_HANDLE;
    }
    if (water_vert_module_) {
        vkDestroyShaderModule(device_, water_vert_module_, nullptr);
        water_vert_module_ = VK_NULL_HANDLE;
    }
    if (water_frag_module_) {
        vkDestroyShaderModule(device_, water_frag_module_, nullptr);
        water_frag_module_ = VK_NULL_HANDLE;
    }
    destroy_mesh(allocator_, water_plane_mesh_);
}

// === Low-res raymarch upscale targets ====================================
//
// Three images sized at render_extent_ × terrain_raymarch_scale: HDR
// color, motion-vec, and a D32 depth. The raymarch pipeline draws into
// these in a separate render pass; the compose pipeline samples them
// (bilinear) and writes upscaled color / motion / gl_FragDepth into
// scene_color / motion_vec_view / depth_view at the start of the main
// world pass with depth-test LESS_OR_EQUAL so the already-prepass-
// populated cube/castle depths properly occlude the procedural surface.
bool VulkanEngine::tr_use_lowres() const {
    // (not with the patch terrain: its depth picture is at full size, and the terrain pass that
    //  reads it is the full-resolution one - terrain_patches.cpp)
    return rt_.terrain_raymarch_enabled &&
           rt_.terrain_raymarch_scale < 0.999f && !terrain_patches_on();
}

// The low-resolution march runs ahead of the terrain pass - the full-resolution one, and the
// low-resolution terrain too (frame.cpp): without it a ray skimming the ground was taken for a
// hit far too early (terrain_raymarch.frag, "starts there too"). What else hangs on the march -
// the shadow terms, the start at the hit, the shading rate - is for the full-resolution pass only.
bool VulkanEngine::tr_march_prepass_on() const {
    // With the patch terrain nothing is marched within the march's reach, so the terrain pass
    // has no use for it. It still runs for the two others that read it: the raymarched lawn
    // (its start distance) and 'sun shadows at low resolution' (which go by the hit's distance,
    // however it was found).
    const bool patch_skip = terrain_patches_on() && !rt_.terrain_rm_shade_lo &&
                            !(rt_.grass_enabled && rt_.grass_raymarch_enabled && !turf_on());
    return rt_.terrain_rm_prepass && rt_.terrain_raymarch_enabled && !patch_skip &&
           tr_->march_pipeline != VK_NULL_HANDLE && tr_->march_view != VK_NULL_HANDLE;
}

void VulkanEngine::init_terrain_raymarch_lowres() {
    // Compute the scaled extent. Floor to int, min 1.
    float s = std::clamp(rt_.terrain_raymarch_scale, 0.25f, 1.0f);
    // Water-only mode (mesh terrain active + water on) skips the whole
    // terrain march — it's cheap, so render it at FULL res. Half/quarter
    // res water was the cause of the gap + stair-step line artifacts
    // along terrain↔water silhouettes (the depth-aware upscale can't
    // reconstruct a clean edge between full-res rasterised terrain and
    // a low-res water buffer).
    if (!rt_.terrain_raymarch_enabled) s = 1.0f;
    // The patch terrain draws its depth picture into the depth target made here: full size.
    if (terrain_patches_on()) s = 1.0f;
    uint32_t lw = std::max<uint32_t>(1u, static_cast<uint32_t>(
        std::round(static_cast<float>(render_extent_.width)  * s)));
    uint32_t lh = std::max<uint32_t>(1u, static_cast<uint32_t>(
        std::round(static_cast<float>(render_extent_.height) * s)));
    tr_->lr_extent = { lw, lh };

    auto make_color = [&](VkFormat fmt, VkImage& img, VmaAllocation& alloc,
                           VkImageView& view, const char* tag) {
        VkImageCreateInfo ici{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = fmt,
            .extent = { lw, lh, 1 },
            .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                     VK_IMAGE_USAGE_SAMPLED_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &ici, &aci, &img, &alloc, nullptr),
                 tag);
        VkImageViewCreateInfo vci{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .pNext = nullptr, .flags = 0, .image = img,
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
            .components = {},
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0, .levelCount = 1,
                .baseArrayLayer = 0, .layerCount = 1,
            },
        };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &view), tag);
    };
    make_color(scene_color_format_,
               tr_->lr_color_image,  tr_->lr_color_alloc,  tr_->lr_color_view,
               "tr_lr_color");
    make_color(motion_vec_format_,
               tr_->lr_motion_image, tr_->lr_motion_alloc, tr_->lr_motion_view,
               "tr_lr_motion");

    // Depth — the compose shader samples this as a normal sampler2D
    // (R32 read), so the image's view aspect is DEPTH but the
    // descriptor type is still combined_image_sampler.
    {
        VkImageCreateInfo ici{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = depth_format_,
            .extent = { lw, lh, 1 },
            .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                     VK_IMAGE_USAGE_SAMPLED_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &ici, &aci,
                                 &tr_->lr_depth_image, &tr_->lr_depth_alloc, nullptr),
                 "tr_lr_depth image");
        VkImageViewCreateInfo vci{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .image = tr_->lr_depth_image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = depth_format_,
            .components = {},
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
                .baseMipLevel = 0, .levelCount = 1,
                .baseArrayLayer = 0, .layerCount = 1,
            },
        };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &tr_->lr_depth_view),
                 "tr_lr_depth view");
    }
    // (readable from the start, whatever draws into them later: bindings 9..11 name them in every
    //  terrain pipeline. With the patch terrain on and the eye in the air (above 260 m) nothing
    //  draws into them at all - the low-resolution march is off and the patches are not drawn -
    //  and the depth target stayed UNDEFINED while sampled, VUID-vkCmdDraw-None-09600; the air
    //  ground bake (terrain_bake.cpp) runs the terrain shader there every frame. Was done only
    //  for the temporal strategy below.)
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
        vkinit::transition_image(cb, tr_->lr_color_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        vkinit::transition_image(cb, tr_->lr_motion_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        vkinit::transition_image_aspect(cb, tr_->lr_depth_image, VK_IMAGE_LAYOUT_UNDEFINED,
                                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
    });

    // Linear sampler — the bilinear upscale is the whole reason we
    // can ship this at half-res without it looking like Minecraft.
    if (!tr_->lr_sampler) {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = VK_FILTER_LINEAR;
        si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk_check(vkCreateSampler(device_, &si, nullptr, &tr_->lr_sampler),
                 "tr_lr_sampler");
    }
    // Depth-dedicated NEAREST sampler — see vk_engine.h comment.
    if (!tr_->lr_depth_sampler) {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = VK_FILTER_NEAREST;
        si.minFilter = VK_FILTER_NEAREST;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk_check(vkCreateSampler(device_, &si, nullptr, &tr_->lr_depth_sampler),
                 "tr_lr_depth_sampler");
    }

    // The low-resolution march's target: R32F, a whole number of full pixels per texel.
    {
        tr_->march_div = std::clamp(rt_.terrain_rm_prepass_div, 2, 4);
        // (ahead of the low-resolution terrain the coarsest will do: that pass only wants a
        //  safe place to start from, and its own pixels are two of the picture's already -
        //  at 2 the march cost as many pixels as the pass it serves: 1.7 ms against 0.7 saved)
        if (tr_use_lowres()) tr_->march_div = 4;
        tr_->march_extent = { (render_extent_.width  + uint32_t(tr_->march_div) - 1) / uint32_t(tr_->march_div),
                             (render_extent_.height + uint32_t(tr_->march_div) - 1) / uint32_t(tr_->march_div) };
        VkImageCreateInfo ici{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R32G32_SFLOAT,
            .extent = { tr_->march_extent.width, tr_->march_extent.height, 1 },
            .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &ici, &aci, &tr_->march_image, &tr_->march_alloc, nullptr), "tr_march image");
        VkImageViewCreateInfo vci{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .pNext = nullptr, .flags = 0, .image = tr_->march_image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R32G32_SFLOAT,
            .components = {},
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0, .levelCount = 1,
                .baseArrayLayer = 0, .layerCount = 1,
            },
        };
        vk_check(vkCreateImageView(device_, &vci, nullptr, &tr_->march_view), "tr_march view");
        // The shadow terms: the same again in RGBA16F.
        ici.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        vk_check(vmaCreateImage(allocator_, &ici, &aci, &tr_->shade_image, &tr_->shade_alloc, nullptr), "tr_shade image");
        vci.image = tr_->shade_image;
        vci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        vk_check(vkCreateImageView(device_, &vci, nullptr, &tr_->shade_view), "tr_shade view");
        // In SHADER_READ_ONLY from the start: the terrain shader's binding must be valid
        // on frames the march is switched off (it is not read then).
        vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
            vkinit::transition_image(cb, tr_->march_image, VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            vkinit::transition_image(cb, tr_->shade_image, VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        });
        VkDescriptorImageInfo mi{};
        mi.sampler     = tr_->lr_depth_sampler;      // NEAREST, clamped (the shader gathers texels)
        mi.imageView   = tr_->march_view;
        mi.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkWriteDescriptorSet mw{};
        mw.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        mw.dstSet = scene_desc_set_;
        mw.dstBinding = 34;
        mw.descriptorCount = 1;
        mw.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        mw.pImageInfo = &mi;
        vkUpdateDescriptorSets(device_, 1, &mw, 0, nullptr);
        mi.imageView = tr_->shade_view;
        mw.dstBinding = 35;
        vkUpdateDescriptorSets(device_, 1, &mw, 0, nullptr);
    }

    // Write descriptor bindings 9, 10, 11. These are stable across
    // resize for the lifetime of the views (we destroy + rewrite on
    // recreate).
    VkDescriptorImageInfo dii_c{};
    dii_c.sampler     = tr_->lr_sampler;
    dii_c.imageView   = tr_->lr_color_view;
    dii_c.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkDescriptorImageInfo dii_m{};
    dii_m.sampler     = tr_->lr_sampler;
    dii_m.imageView   = tr_->lr_motion_view;
    dii_m.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkDescriptorImageInfo dii_d{};
    dii_d.sampler     = tr_->lr_depth_sampler;   // NEAREST — see header comment
    dii_d.imageView   = tr_->lr_depth_view;
    dii_d.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet writes[3] = {};
    for (int i = 0; i < 3; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = scene_desc_set_;
        writes[i].dstBinding = static_cast<uint32_t>(9 + i);
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    writes[0].pImageInfo = &dii_c;
    writes[1].pImageInfo = &dii_m;
    writes[2].pImageInfo = &dii_d;
    vkUpdateDescriptorSets(device_, 3, writes, 0, nullptr);

    // The "temporal" strategy: a second colour and depth target, drawn into in turn with the
    // first (frame.cpp). Bindings 36, 37 - without it they name the first picture again.
    tr_->lr_hist_ok = false;
    tr_->lr_cur_b = false;
    tr_->lr_frame = ~uint64_t(0);
    tr_->lr_jit = tr_->lr_jit_prev = glm::vec2(0.0f);
    if (tr_use_lowres() && rt_.terrain_rm_temporal) {
        // The temporal upscaler's two kept pictures of the terrain (state header;
        // terrain_rm_resolve.frag): colour + distance, at twice the render size. The low-resolution
        // picture visits keep_n x keep_n places inside its own pixel (engine/terrain_keep.h).
        tr_->keep_extent = { render_extent_.width * 2u, render_extent_.height * 2u };
        tr_->keep_n = terrain_keep_places(tr_->keep_extent.width, lw);
        for (int k = 0; k < 2; ++k) {
            VkImage& img = k ? tr_->lrb_depth_image : tr_->lrb_color_image;
            VmaAllocation& al = k ? tr_->lrb_depth_alloc : tr_->lrb_color_alloc;
            VkImageView& view = k ? tr_->lrb_depth_view : tr_->lrb_color_view;
            VkImageCreateInfo ici{};
            ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            ici.imageType = VK_IMAGE_TYPE_2D;
            ici.format = VK_FORMAT_R16G16B16A16_SFLOAT;
            ici.extent = { tr_->keep_extent.width, tr_->keep_extent.height, 1 };
            ici.mipLevels = 1; ici.arrayLayers = 1;
            ici.samples = VK_SAMPLE_COUNT_1_BIT;
            ici.tiling = VK_IMAGE_TILING_OPTIMAL;
            ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            VmaAllocationCreateInfo aci{};
            aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            vk_check(vmaCreateImage(allocator_, &ici, &aci, &img, &al, nullptr), "terrain history image");
            VkImageViewCreateInfo vci{};
            vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vci.image = img;
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
            vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vk_check(vkCreateImageView(device_, &vci, nullptr, &view), "terrain history view");
        }
        // (readable from the start: the compose pass's bindings must be valid before the
        // first frame has drawn into them - they are not used until then; lr_* above)
        vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_, [&](VkCommandBuffer cb) {
            vkinit::transition_image(cb, tr_->lrb_color_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            vkinit::transition_image(cb, tr_->lrb_depth_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        });
    }
    {
        VkDescriptorImageInfo bc = dii_c, bd = dii_d;
        if (tr_->lrb_color_view) bc.imageView = tr_->lrb_color_view;
        if (tr_->lrb_depth_view) { bd = dii_c; bd.imageView = tr_->lrb_depth_view; }      // (a colour picture: the linear sampler)
        VkWriteDescriptorSet bw[2] = { writes[0], writes[2] };
        bw[0].dstBinding = 36; bw[0].pImageInfo = &bc;
        bw[1].dstBinding = 37; bw[1].pImageInfo = &bd;
        vkUpdateDescriptorSets(device_, 2, bw, 0, nullptr);
    }
    log::infof("terrain raymarch low-res targets: %ux%u (%.0f%%)",
               lw, lh, s * 100.0f);
}

void VulkanEngine::init_vrs_attachment() {
    if (!vrs_supported_) return;
    if (vrs_image_ != VK_NULL_HANDLE) return;
    // Attachment is sized so each texel covers a (tile.w × tile.h) block
    // of the LR raymarch render extent. NVIDIA + AMD currently report
    // 8×8 or 16×16. Round up so the attachment covers every pixel even
    // if (extent % tile) != 0; the trailing partial-tile texels just
    // shade slightly extra area, which is harmless.
    // (from the render size itself, as init_terrain_raymarch_lowres works it out: this runs on a
    // render-scale change BEFORE those targets exist, and with their size still zero the rate
    // image came out 1x1 - it never covered the picture)
    const float lr_s = rt_.terrain_raymarch_enabled ? std::clamp(rt_.terrain_raymarch_scale, 0.25f, 1.0f) : 1.0f;
    const uint32_t base_w = std::max<uint32_t>(1, uint32_t(std::round(float(render_extent_.width)  * lr_s)));
    const uint32_t base_h = std::max<uint32_t>(1, uint32_t(std::round(float(render_extent_.height) * lr_s)));
    const uint32_t tw = std::max<uint32_t>(1, vrs_texel_size_.width);
    const uint32_t th = std::max<uint32_t>(1, vrs_texel_size_.height);
    vrs_extent_.width  = (base_w + tw - 1) / tw;
    vrs_extent_.height = (base_h + th - 1) / th;

    VkImageCreateInfo ici{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = nullptr, .flags = 0,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8_UINT,
        .extent = { vrs_extent_.width, vrs_extent_.height, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        // (COLOR_ATTACHMENT: the rate is drawn into it every frame - render_terrain_vrs_rate)
        .usage = VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR |
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(allocator_, &ici, &aci, &vrs_image_, &vrs_alloc_,
                            nullptr), "vrs image");

    VkImageViewCreateInfo vci{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = nullptr, .flags = 0, .image = vrs_image_,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8_UINT,
        .components = {},
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0, .levelCount = 1,
            .baseArrayLayer = 0, .layerCount = 1,
        },
    };
    vk_check(vkCreateImageView(device_, &vci, nullptr, &vrs_view_), "vrs view");

    // What it holds at first: full rate everywhere. The rate itself is drawn into it every
    // frame from the terrain's low-resolution march (terrain_vrs.frag: coarse only where all
    // the ground in a tile is near). It used to be a fixed pattern made here - coarse toward
    // the screen's edges, whatever was there: far mountains at the sides came out in steps.
    const size_t n = static_cast<size_t>(vrs_extent_.width) *
                     static_cast<size_t>(vrs_extent_.height);
    std::vector<uint8_t> rates(n, 0);

    // Stage + copy + final transition to FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL.
    VkBuffer staging = VK_NULL_HANDLE;
    VmaAllocation staging_alloc = nullptr;
    {
        VkBufferCreateInfo bci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .size = n,
            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        VmaAllocationCreateInfo bac{};
        bac.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        bac.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo bai{};
        vk_check(vmaCreateBuffer(allocator_, &bci, &bac, &staging, &staging_alloc,
                                 &bai), "vrs staging");
        std::memcpy(bai.pMappedData, rates.data(), n);
    }
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_,
                            [&](VkCommandBuffer cb) {
        vkinit::transition_image(cb, vrs_image_,
                                  VK_IMAGE_LAYOUT_UNDEFINED,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy region{};
        region.bufferOffset = 0;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = 0;
        region.imageSubresource.baseArrayLayer = 0;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = { vrs_extent_.width, vrs_extent_.height, 1 };
        vkCmdCopyBufferToImage(cb, staging, vrs_image_,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        vkinit::transition_image(cb, vrs_image_,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR);
    });
    vmaDestroyBuffer(allocator_, staging, staging_alloc);
    log::infof("VRS attachment %ux%u uploaded (tile %ux%u)",
               vrs_extent_.width, vrs_extent_.height,
               vrs_texel_size_.width, vrs_texel_size_.height);
}

void VulkanEngine::destroy_vrs_attachment() {
    if (vrs_view_) {
        vkDestroyImageView(device_, vrs_view_, nullptr);
        vrs_view_ = VK_NULL_HANDLE;
    }
    if (vrs_image_) {
        vmaDestroyImage(allocator_, vrs_image_, vrs_alloc_);
        vrs_image_ = VK_NULL_HANDLE;
        vrs_alloc_ = nullptr;
    }
    vrs_extent_ = {};
}

void VulkanEngine::recreate_vrs_attachment() {
    if (!vrs_supported_) return;
    vkDeviceWaitIdle(device_);
    destroy_vrs_attachment();
    init_vrs_attachment();
}

void VulkanEngine::destroy_terrain_raymarch_lowres() {
    if (tr_->shade_view) {
        vkDestroyImageView(device_, tr_->shade_view, nullptr);
        tr_->shade_view = VK_NULL_HANDLE;
    }
    if (tr_->shade_image) {
        vmaDestroyImage(allocator_, tr_->shade_image, tr_->shade_alloc);
        tr_->shade_image = VK_NULL_HANDLE;
        tr_->shade_alloc = nullptr;
    }
    if (tr_->march_view) {
        vkDestroyImageView(device_, tr_->march_view, nullptr);
        tr_->march_view = VK_NULL_HANDLE;
    }
    if (tr_->march_image) {
        vmaDestroyImage(allocator_, tr_->march_image, tr_->march_alloc);
        tr_->march_image = VK_NULL_HANDLE;
        tr_->march_alloc = nullptr;
    }
    if (tr_->lrb_color_view) { vkDestroyImageView(device_, tr_->lrb_color_view, nullptr); tr_->lrb_color_view = VK_NULL_HANDLE; }
    if (tr_->lrb_color_image) { vmaDestroyImage(allocator_, tr_->lrb_color_image, tr_->lrb_color_alloc); tr_->lrb_color_image = VK_NULL_HANDLE; tr_->lrb_color_alloc = nullptr; }
    if (tr_->lrb_depth_view) { vkDestroyImageView(device_, tr_->lrb_depth_view, nullptr); tr_->lrb_depth_view = VK_NULL_HANDLE; }
    if (tr_->lrb_depth_image) { vmaDestroyImage(allocator_, tr_->lrb_depth_image, tr_->lrb_depth_alloc); tr_->lrb_depth_image = VK_NULL_HANDLE; tr_->lrb_depth_alloc = nullptr; }
    if (tr_->lr_color_view) {
        vkDestroyImageView(device_, tr_->lr_color_view, nullptr);
        tr_->lr_color_view = VK_NULL_HANDLE;
    }
    if (tr_->lr_color_image) {
        vmaDestroyImage(allocator_, tr_->lr_color_image, tr_->lr_color_alloc);
        tr_->lr_color_image = VK_NULL_HANDLE;
        tr_->lr_color_alloc = nullptr;
    }
    if (tr_->lr_motion_view) {
        vkDestroyImageView(device_, tr_->lr_motion_view, nullptr);
        tr_->lr_motion_view = VK_NULL_HANDLE;
    }
    if (tr_->lr_motion_image) {
        vmaDestroyImage(allocator_, tr_->lr_motion_image, tr_->lr_motion_alloc);
        tr_->lr_motion_image = VK_NULL_HANDLE;
        tr_->lr_motion_alloc = nullptr;
    }
    if (tr_->lr_depth_view) {
        vkDestroyImageView(device_, tr_->lr_depth_view, nullptr);
        tr_->lr_depth_view = VK_NULL_HANDLE;
    }
    if (tr_->lr_depth_image) {
        vmaDestroyImage(allocator_, tr_->lr_depth_image, tr_->lr_depth_alloc);
        tr_->lr_depth_image = VK_NULL_HANDLE;
        tr_->lr_depth_alloc = nullptr;
    }
    if (tr_->lr_depth_sampler) {
        vkDestroySampler(device_, tr_->lr_depth_sampler, nullptr);
        tr_->lr_depth_sampler = VK_NULL_HANDLE;
    }
    if (tr_->lr_sampler) {
        vkDestroySampler(device_, tr_->lr_sampler, nullptr);
        tr_->lr_sampler = VK_NULL_HANDLE;
    }
}

void VulkanEngine::recreate_terrain_raymarch_lowres() {
    // (asked for from inside a frame: done at the start of the next one - vk_engine.cpp run)
    if (in_frame_) { tr_lowres_recreate_pending_ = true; return; }
    vkDeviceWaitIdle(device_);
    destroy_terrain_raymarch_lowres();
    init_terrain_raymarch_lowres();
}

// Half-rate sun-shadow occlusion buffer: R8_UNORM at render_extent_/2.
// Rendered by a fullscreen PCSS pass (Phase 2), bilateral-upsampled in
// cube.frag (Phase 3). Allocated unconditionally (cheap, ~0.5 MB) so
// the runtime toggle needs no resize; sampled via tr_->lr_sampler.
void VulkanEngine::init_shadow_lr() {
    uint32_t sw = std::max<uint32_t>(1u, render_extent_.width  / 2u);
    uint32_t sh = std::max<uint32_t>(1u, render_extent_.height / 2u);
    shadow_lr_extent_ = { sw, sh };
    VkImageCreateInfo ici{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = nullptr, .flags = 0,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8_UNORM,
        .extent = { sw, sh, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                 VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(allocator_, &ici, &aci,
                            &shadow_lr_image_, &shadow_lr_alloc_, nullptr),
             "shadow_lr image");
    VkImageViewCreateInfo vci{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = nullptr, .flags = 0, .image = shadow_lr_image_,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8_UNORM,
        .components = {},
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0, .levelCount = 1,
            .baseArrayLayer = 0, .layerCount = 1,
        },
    };
    vk_check(vkCreateImageView(device_, &vci, nullptr, &shadow_lr_view_),
             "shadow_lr view");
    log::infof("half-rate shadow buffer: %ux%u R8", sw, sh);
}

void VulkanEngine::destroy_shadow_lr() {
    if (shadow_lr_view_) {
        vkDestroyImageView(device_, shadow_lr_view_, nullptr);
        shadow_lr_view_ = VK_NULL_HANDLE;
    }
    if (shadow_lr_image_) {
        vmaDestroyImage(allocator_, shadow_lr_image_, shadow_lr_alloc_);
        shadow_lr_image_ = VK_NULL_HANDLE;
        shadow_lr_alloc_ = nullptr;
    }
}

// Rewrite scene_desc binding 18 to point at the (possibly newly created)
// shadow_lr_view_. Called after recreate_swapchain destroys+rebuilds the
// half-res image.
static void rewrite_binding18_shadow_lr(VkDevice device,
                                        VkDescriptorSet set,
                                        VkImageView view,
                                        VkSampler sampler) {
    if (!set || !view || !sampler) return;
    VkDescriptorImageInfo sh_bi{ sampler, view,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = set; w.dstBinding = 18; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &sh_bi;
    vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
}

void VulkanEngine::recreate_shadow_lr() {
    vkDeviceWaitIdle(device_);
    destroy_shadow_lr();
    init_shadow_lr();
    rewrite_binding18_shadow_lr(device_, scene_desc_set_,
                                shadow_lr_view_, linear_sampler_);
}

// SVGF GI denoiser — Session 1 plumbing (docs/svgf_plan.md). Allocates
// the R16G16B16A16F storage image cube.frag writes raw per-pixel GI
// irradiance into via imageStore. STORAGE + SAMPLED usage so later
// sessions can also read it from the denoiser passes. Layout starts
// UNDEFINED; vk_engine.cpp transitions to GENERAL before the main
// color pass and leaves it there (storage images can both write and
// sample-read in GENERAL).
void VulkanEngine::init_svgf_targets() {
    deferred_desc_sig_ = 0;   // handles may be recreated (even at the same address)
    uint32_t w = std::max<uint32_t>(1u, render_extent_.width);
    uint32_t h = std::max<uint32_t>(1u, render_extent_.height);
    VkImageCreateInfo ici{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = nullptr, .flags = 0,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .extent = { w, h, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_STORAGE_BIT |
                 VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT,   // needed by clear-to-zero below
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(allocator_, &ici, &aci,
                            &svgf_->gi_image, &svgf_->gi_alloc, nullptr),
             "svgf gi image");
    VkImageViewCreateInfo vci{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = nullptr, .flags = 0, .image = svgf_->gi_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .components = {},
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0, .levelCount = 1,
            .baseArrayLayer = 0, .layerCount = 1,
        },
    };
    vk_check(vkCreateImageView(device_, &vci, nullptr, &svgf_->gi_view),
             "svgf gi view");

    // History ping-pong pair (Session 2). Same format/size. Same one-
    // time UNDEFINED→GENERAL transition. cube.frag indexes by
    // (frame & 1) — even frames read slot 0 / write slot 1, odd frames
    // swap. Race-free under kFrameOverlap=2 because frame F's write
    // target was last touched by F-2 (already retired by F-1's fence).
    for (int s = 0; s < 2; ++s) {
        vk_check(vmaCreateImage(allocator_, &ici, &aci,
                                &svgf_->history_image[s],
                                &svgf_->history_alloc[s], nullptr),
                 "svgf history image");
        VkImageViewCreateInfo hvci = vci;
        hvci.image = svgf_->history_image[s];
        vk_check(vkCreateImageView(device_, &hvci, nullptr,
                                   &svgf_->history_view[s]),
                 "svgf history view");
    }

    // Variance-moments ping-pong pair (4a-deep). R32G32 SFLOAT keeps
    // luminance + luminance^2 EMA estimates without precision loss on
    // HDR pixels (R16F would clip the squared term well below 1, killing
    // the variance estimate). Same render_extent + GENERAL layout +
    // zero-clear behaviour as the irradiance history slots so the very
    // first frame reads a sane prevMoments = (0, 0) and the EMA fully
    // takes the fresh sample (alpha=1 path inside svgf_moments.frag).
    // Also gets STORAGE+SAMPLED so svgf_atrous.frag can sample with
    // texelFetch later if we ever switch to a sampler-based bind.
    VkImageCreateInfo mici = ici;
    mici.format = VK_FORMAT_R32G32_SFLOAT;
    VkImageViewCreateInfo mvci = vci;
    mvci.format = VK_FORMAT_R32G32_SFLOAT;
    for (int s = 0; s < 2; ++s) {
        vk_check(vmaCreateImage(allocator_, &mici, &aci,
                                &svgf_->moments_image[s],
                                &svgf_->moments_alloc[s], nullptr),
                 "svgf moments image");
        mvci.image = svgf_->moments_image[s];
        vk_check(vkCreateImageView(device_, &mvci, nullptr,
                                   &svgf_->moments_view[s]),
                 "svgf moments view");
    }

    // A-trous ping-pong pair (4a-deep). Stays as a colour-attachment +
    // sampled-image pair (no STORAGE) because svgf_atrous.frag is a
    // standard fragment-output pipeline; descriptor uses sampler2D.
    // Format matches svgf_->gi_image/scene_color so the 3-pass chain
    // (scene_color -> atrous[0] -> atrous[1] -> scene_color) doesn't
    // bottleneck on a precision drop.
    VkImageCreateInfo atici{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = nullptr, .flags = 0,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = scene_color_format_,
        .extent = { w, h, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                 VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImageViewCreateInfo atvci{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = nullptr, .flags = 0, .image = VK_NULL_HANDLE,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = scene_color_format_,
        .components = {},
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0, .levelCount = 1,
            .baseArrayLayer = 0, .layerCount = 1,
        },
    };
    for (int s = 0; s < 2; ++s) {
        vk_check(vmaCreateImage(allocator_, &atici, &aci,
                                &svgf_->atrous_image[s],
                                &svgf_->atrous_alloc[s], nullptr),
                 "svgf atrous image");
        atvci.image = svgf_->atrous_image[s];
        vk_check(vkCreateImageView(device_, &atvci, nullptr,
                                   &svgf_->atrous_view[s]),
                 "svgf atrous view");
    }

    // One-time transitions + ZERO CLEAR. R16G16B16A16_SFLOAT and
    // R32G32_SFLOAT allocations can hold NaN/Inf garbage; cube.frag's
    // first-frame imageLoad on history (or svgf_moments.frag on the
    // prev moments slot) would pull those into mix(rgb, NaN, NaN) ->
    // black/firefly pixels everywhere SVGF is enabled. Clear all of
    // gi + history(2) + moments(2) to (0,0,0,0) so M-count=0 ->
    // temporal blend takes the fresh sample only.
    //
    // svgf_->atrous_image entries do not need clearing; they're written
    // before being read in the same frame (always fully overwritten by
    // the previous a-trous pass). They do need to land in
    // SHADER_READ_ONLY so the first atrous pass sampling its OTHER
    // ping-pong slot doesn't read UNDEFINED.
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_,
                            [&](VkCommandBuffer cb) {
        vkinit::transition_image(cb, svgf_->gi_image,
                                 VK_IMAGE_LAYOUT_UNDEFINED,
                                 VK_IMAGE_LAYOUT_GENERAL);
        for (int s = 0; s < 2; ++s) {
            vkinit::transition_image(cb, svgf_->history_image[s],
                                     VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_GENERAL);
            vkinit::transition_image(cb, svgf_->moments_image[s],
                                     VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_GENERAL);
            vkinit::transition_image(cb, svgf_->atrous_image[s],
                                     VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        // Full barrier around the clears: the generic GENERAL transition
        // does not order against TRANSFER writes (sync-validation WAW).
        auto full_barrier = [&]() {
            VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, nullptr,
                                 VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                                 VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                 VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT };
            VkDependencyInfo di{}; di.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            di.memoryBarrierCount = 1; di.pMemoryBarriers = &mb;
            vkCmdPipelineBarrier2(cb, &di);
        };
        VkClearColorValue zero{};
        VkImageSubresourceRange sub{
            VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1
        };
        full_barrier();
        vkCmdClearColorImage(cb, svgf_->gi_image,
                             VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &sub);
        for (int s = 0; s < 2; ++s) {
            vkCmdClearColorImage(cb, svgf_->history_image[s],
                                 VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &sub);
            vkCmdClearColorImage(cb, svgf_->moments_image[s],
                                 VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &sub);
        }
        full_barrier();
    });

    // Initial descriptor writes at bindings 19 / 20 / 21 / 22 / 23.
    if (scene_desc_set_) {
        VkDescriptorImageInfo infos[5] = {
            { VK_NULL_HANDLE, svgf_->gi_view,         VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, svgf_->history_view[0], VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, svgf_->history_view[1], VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, svgf_->moments_view[0], VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, svgf_->moments_view[1], VK_IMAGE_LAYOUT_GENERAL },
        };
        VkWriteDescriptorSet wr[5]{};
        for (int i = 0; i < 5; ++i) {
            wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[i].dstSet = scene_desc_set_;
            wr[i].dstBinding = static_cast<uint32_t>(19 + i);
            wr[i].descriptorCount = 1;
            wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            wr[i].pImageInfo = &infos[i];
        }
        vkUpdateDescriptorSets(device_, 5, wr, 0, nullptr);
    }
    log::infof("[svgf] gi + history(x2) + moments(x2) + atrous(x2) at %ux%u",
               w, h);
}

void VulkanEngine::destroy_svgf_targets() {
    if (svgf_->gi_view) {
        vkDestroyImageView(device_, svgf_->gi_view, nullptr);
        svgf_->gi_view = VK_NULL_HANDLE;
    }
    if (svgf_->gi_image) {
        vmaDestroyImage(allocator_, svgf_->gi_image, svgf_->gi_alloc);
        svgf_->gi_image = VK_NULL_HANDLE;
        svgf_->gi_alloc = nullptr;
    }
    for (int s = 0; s < 2; ++s) {
        if (svgf_->history_view[s]) {
            vkDestroyImageView(device_, svgf_->history_view[s], nullptr);
            svgf_->history_view[s] = VK_NULL_HANDLE;
        }
        if (svgf_->history_image[s]) {
            vmaDestroyImage(allocator_, svgf_->history_image[s],
                            svgf_->history_alloc[s]);
            svgf_->history_image[s] = VK_NULL_HANDLE;
            svgf_->history_alloc[s] = nullptr;
        }
        if (svgf_->moments_view[s]) {
            vkDestroyImageView(device_, svgf_->moments_view[s], nullptr);
            svgf_->moments_view[s] = VK_NULL_HANDLE;
        }
        if (svgf_->moments_image[s]) {
            vmaDestroyImage(allocator_, svgf_->moments_image[s],
                            svgf_->moments_alloc[s]);
            svgf_->moments_image[s] = VK_NULL_HANDLE;
            svgf_->moments_alloc[s] = nullptr;
        }
        if (svgf_->atrous_view[s]) {
            vkDestroyImageView(device_, svgf_->atrous_view[s], nullptr);
            svgf_->atrous_view[s] = VK_NULL_HANDLE;
        }
        if (svgf_->atrous_image[s]) {
            vmaDestroyImage(allocator_, svgf_->atrous_image[s],
                            svgf_->atrous_alloc[s]);
            svgf_->atrous_image[s] = VK_NULL_HANDLE;
            svgf_->atrous_alloc[s] = nullptr;
        }
    }
}

// Rewrite scene_desc bindings 19..23 to point at the (possibly newly
// allocated) SVGF storage views. Used both by initial wire-up (via
// init_svgf_targets's own write block) and the post-swapchain-recreate
// path here. Belt-and-braces: init_svgf_targets already wrote these
// once at allocation, this confirms after a destroy+realloc.
static void rewrite_svgf_storage_bindings(VkDevice device,
                                          VkDescriptorSet set,
                                          VkImageView gi_view,
                                          const VkImageView (&hist)[2],
                                          const VkImageView (&moments)[2]) {
    if (!set || !gi_view) return;
    VkDescriptorImageInfo infos[5] = {
        { VK_NULL_HANDLE, gi_view,     VK_IMAGE_LAYOUT_GENERAL },
        { VK_NULL_HANDLE, hist[0],     VK_IMAGE_LAYOUT_GENERAL },
        { VK_NULL_HANDLE, hist[1],     VK_IMAGE_LAYOUT_GENERAL },
        { VK_NULL_HANDLE, moments[0],  VK_IMAGE_LAYOUT_GENERAL },
        { VK_NULL_HANDLE, moments[1],  VK_IMAGE_LAYOUT_GENERAL },
    };
    VkWriteDescriptorSet w[5]{};
    for (int i = 0; i < 5; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = static_cast<uint32_t>(19 + i);
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w[i].pImageInfo = &infos[i];
    }
    vkUpdateDescriptorSets(device, 5, w, 0, nullptr);
}

void VulkanEngine::recreate_svgf_targets() {
    vkDeviceWaitIdle(device_);
    destroy_svgf_targets();
    init_svgf_targets();
    rewrite_svgf_storage_bindings(device_, scene_desc_set_,
                                  svgf_->gi_view,
                                  svgf_->history_view,
                                  svgf_->moments_view);
    // The a-trous fragment pipeline samples scene_color / depth /
    // moments / atrous_view via its own desc sets; rewrite those too
    // so the chained 3-pass filter follows the new image handles.
    recreate_svgf_pass_targets();
}

void VulkanEngine::init_terrain_raymarch_compose_pipeline() {
    std::string sd = VIBE_SHADER_DIR;
    tr_->compose_frag_module = vkpipe::load_shader_module(
        device_, sd + "/terrain_raymarch_compose.frag.spv");

    vkpipe::GraphicsPipelineConfig cfg{};
    cfg.vert = terrain_raymarch_vert_module_;   // reuse the fullscreen-tri vert
    cfg.frag = tr_->compose_frag_module;
    cfg.layout = pipeline_layout_;
    cfg.color_formats = { scene_color_format_, motion_vec_format_,
                          gbuffer0_format_,    gbuffer1_format_ };
    cfg.depth_format = depth_format_;
    cfg.cull = VK_CULL_MODE_NONE;
    cfg.depth_test = true;
    cfg.depth_write = true;
    // LESS_OR_EQUAL — we want raymarch fragments that beat (or tie) the
    // cube prepass depth. Cube fragments drawn later will pass the
    // same comparison only where they're actually closer than the
    // raymarch.
    cfg.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;
    tr_->compose_pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
    // The terrain's temporal upscaler: the same fullscreen triangle into one colour picture.
    tr_->resolve_frag_module = vkpipe::load_shader_module(device_, sd + "/terrain_rm_resolve.frag.spv");
    if (tr_->resolve_frag_module) {
        vkpipe::GraphicsPipelineConfig rs = cfg;
        rs.frag = tr_->resolve_frag_module;
        rs.color_formats = { VK_FORMAT_R16G16B16A16_SFLOAT };
        rs.depth_format = VK_FORMAT_UNDEFINED;
        rs.depth_test = false;
        rs.depth_write = false;
        tr_->resolve_pipeline = vkpipe::build_graphics_pipeline(device_, rs);
    }
    log::info("terrain raymarch compose pipeline built");
}

void VulkanEngine::destroy_terrain_raymarch_compose_pipeline() {
    if (tr_->resolve_pipeline) { vkDestroyPipeline(device_, tr_->resolve_pipeline, nullptr); tr_->resolve_pipeline = VK_NULL_HANDLE; }
    if (tr_->resolve_frag_module) { vkDestroyShaderModule(device_, tr_->resolve_frag_module, nullptr); tr_->resolve_frag_module = VK_NULL_HANDLE; }
    if (tr_->compose_pipeline) {
        vkDestroyPipeline(device_, tr_->compose_pipeline, nullptr);
        tr_->compose_pipeline = VK_NULL_HANDLE;
    }
    if (tr_->compose_frag_module) {
        vkDestroyShaderModule(device_, tr_->compose_frag_module, nullptr);
        tr_->compose_frag_module = VK_NULL_HANDLE;
    }
}

// init_sun_shadow_pipeline / destroy_sun_shadow_pipeline moved to
// vk_engine/sun_shadow.cpp.

void VulkanEngine::init_grass_pipeline() {
    std::string sd = VIBE_SHADER_DIR;
    grass_vert_module_ = vkpipe::load_shader_module(device_, sd + "/grass.vert.spv");
    grass_frag_module_ = vkpipe::load_shader_module(device_, sd + "/grass.frag.spv");

    vkpipe::GraphicsPipelineConfig cfg{};
    cfg.vert = grass_vert_module_;
    cfg.frag = grass_frag_module_;
    cfg.layout = pipeline_layout_;     // shares cube's layout (push consts)
    cfg.color_formats = { scene_color_format_, motion_vec_format_,
                          gbuffer0_format_,    gbuffer1_format_ };
    cfg.depth_format = depth_format_;

    // Grass uses CULL_NONE — blades are double-sided, the back of a
    // billboard would otherwise vanish when its random rotation faces
    // away from the camera.
    cfg.cull = VK_CULL_MODE_NONE;
    cfg.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;

    // Vertex bindings:
    //   0 = blade mesh per-vertex (Vertex layout, same as cube)
    //   1 = per-instance GrassBlade (3 vec4 entries: pos+pad,
    //       rot+height+pad, tint+pad)
    VkVertexInputBindingDescription b0{};
    b0.binding = 0;
    b0.stride = sizeof(Vertex);
    b0.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputBindingDescription b1{};
    b1.binding = 1;
    b1.stride = static_cast<uint32_t>(sizeof(GrassBlade));
    b1.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    cfg.vbindings = { b0, b1 };

    auto attr = [](uint32_t loc, uint32_t binding, VkFormat fmt, uint32_t off) {
        VkVertexInputAttributeDescription a{};
        a.location = loc; a.binding = binding; a.format = fmt; a.offset = off;
        return a;
    };
    cfg.vattrs = {
        attr(0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)),
        attr(1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)),
        attr(2, 0, VK_FORMAT_R32G32_SFLOAT,    offsetof(Vertex, uv)),
        // GrassBlade layout (matches header):
        //   vec3 pos + float pad     -> vec4 at offset 0
        //   float rot + float h + 2pad -> vec4 at offset 16
        //   vec3 tint + float pad     -> vec4 at offset 32
        attr(3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0),
        attr(4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16),
        attr(5, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 32),
    };

    grass_pipeline_ = vkpipe::build_graphics_pipeline(device_, cfg);
    log::info("grass pipeline built");
}

// Ground clutter (AAA Phase 3) — same structure as the grass pipeline:
// shared cube layout, 4 colour attachments, per-vertex mesh at binding 0
// + per-instance ScatterInstance (2 vec4) at binding 1.
void VulkanEngine::init_scatter_pipeline() {
    std::string sd = VIBE_SHADER_DIR;
    scatter_vert_module_ = vkpipe::load_shader_module(device_, sd + "/scatter.vert.spv");
    scatter_frag_module_ = vkpipe::load_shader_module(device_, sd + "/scatter.frag.spv");

    vkpipe::GraphicsPipelineConfig cfg{};
    cfg.vert = scatter_vert_module_;
    cfg.frag = scatter_frag_module_;
    cfg.layout = pipeline_layout_;
    cfg.color_formats = { scene_color_format_, motion_vec_format_,
                          gbuffer0_format_,    gbuffer1_format_ };
    cfg.depth_format = depth_format_;
    cfg.cull = VK_CULL_MODE_BACK_BIT;
    cfg.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkVertexInputBindingDescription b0{};
    b0.binding = 0; b0.stride = sizeof(Vertex);
    b0.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputBindingDescription b1{};
    b1.binding = 1; b1.stride = sizeof(ScatterInstance);
    b1.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    cfg.vbindings = { b0, b1 };

    auto attr = [](uint32_t loc, uint32_t binding, VkFormat fmt, uint32_t off) {
        VkVertexInputAttributeDescription a{};
        a.location = loc; a.binding = binding; a.format = fmt; a.offset = off;
        return a;
    };
    cfg.vattrs = {
        attr(0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)),
        attr(1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)),
        attr(2, 0, VK_FORMAT_R32G32_SFLOAT,    offsetof(Vertex, uv)),
        attr(3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0),
        attr(4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16),
    };

    scatter_pipeline_ = vkpipe::build_graphics_pipeline(device_, cfg);
    // Plants (flowers / ferns): thin two-sided cards and fronds.
    cfg.cull = VK_CULL_MODE_NONE;
    scatter_plant_pipeline_ = vkpipe::build_graphics_pipeline(device_, cfg);
    log::info("scatter pipeline built (ground clutter)");
}

void VulkanEngine::destroy_scatter_pipeline() {
    if (scatter_plant_pipeline_) {
        vkDestroyPipeline(device_, scatter_plant_pipeline_, nullptr);
        scatter_plant_pipeline_ = VK_NULL_HANDLE;
    }
    if (scatter_pipeline_) {
        vkDestroyPipeline(device_, scatter_pipeline_, nullptr);
        scatter_pipeline_ = VK_NULL_HANDLE;
    }
    if (scatter_vert_module_) {
        vkDestroyShaderModule(device_, scatter_vert_module_, nullptr);
        scatter_vert_module_ = VK_NULL_HANDLE;
    }
    if (scatter_frag_module_) {
        vkDestroyShaderModule(device_, scatter_frag_module_, nullptr);
        scatter_frag_module_ = VK_NULL_HANDLE;
    }
}

void VulkanEngine::init_grass_raymarch_pipeline() {
    std::string sd = VIBE_SHADER_DIR;
    grass_rm_frag_module_ = vkpipe::load_shader_module(device_,
                                sd + "/grass_raymarch.frag.spv");
    vkpipe::GraphicsPipelineConfig cfg{};
    // Reuse taa.vert (fullscreen triangle from gl_VertexIndex). The
    // taa shader module was created in init_taa() and stays alive for
    // the engine's lifetime, so it's safe to reference here.
    cfg.vert = taa_->vert_module;
    cfg.frag = grass_rm_frag_module_;
    cfg.layout = pipeline_layout_;            // shares the cube push-constant layout
    cfg.color_formats = { scene_color_format_, motion_vec_format_,
                          gbuffer0_format_,    gbuffer1_format_ };
    cfg.depth_format  = depth_format_;
    cfg.cull = VK_CULL_MODE_NONE;
    cfg.depth_test = true;
    cfg.depth_write = true;
    // LESS_OR_EQUAL so the fullscreen-tri's gl_FragCoord.z (=1.0) doesn't
    // immediately fail vs whatever the depth pre-pass wrote — the actual
    // depth test gate is gl_FragDepth (the marched hit's projected z),
    // which the shader writes per-pixel.
    cfg.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;
    // Real alpha blending on attachment 0 (color) only. The shader
    // outputs a true edge alpha derived from the SDF distance at the
    // converged hit, so blade silhouettes blend smoothly into the
    // underlying terrain instead of dither-discarding. Attachment 1
    // (motion vector) stays opaque — TAA needs a clean motion read
    // and a blended motion vector would be meaningless.
    cfg.alpha_blend_color0_only = true;
    grass_rm_pipeline_ = vkpipe::build_graphics_pipeline(device_, cfg);
    log::info("grass raymarch pipeline built");
}

void VulkanEngine::destroy_grass_raymarch_pipeline() {
    if (grass_rm_pipeline_) {
        vkDestroyPipeline(device_, grass_rm_pipeline_, nullptr);
        grass_rm_pipeline_ = VK_NULL_HANDLE;
    }
    if (grass_rm_frag_module_) {
        vkDestroyShaderModule(device_, grass_rm_frag_module_, nullptr);
        grass_rm_frag_module_ = VK_NULL_HANDLE;
    }
}

void VulkanEngine::destroy_grass_pipeline() {
    if (grass_pipeline_) vkDestroyPipeline(device_, grass_pipeline_, nullptr);
    if (grass_vert_module_) vkDestroyShaderModule(device_, grass_vert_module_, nullptr);
    if (grass_frag_module_) vkDestroyShaderModule(device_, grass_frag_module_, nullptr);
    grass_pipeline_ = VK_NULL_HANDLE;
    grass_vert_module_ = grass_frag_module_ = VK_NULL_HANDLE;
}

void VulkanEngine::destroy_pipeline() {
    if (pipeline_)         vkDestroyPipeline(device_, pipeline_, nullptr);
    if (pipeline_skin_)      vkDestroyPipeline(device_, pipeline_skin_, nullptr);
    if (pipeline_skin_gbuf_) vkDestroyPipeline(device_, pipeline_skin_gbuf_, nullptr);
    if (skin_vert_module_)   vkDestroyShaderModule(device_, skin_vert_module_, nullptr);
    pipeline_skin_ = pipeline_skin_gbuf_ = VK_NULL_HANDLE;
    skin_vert_module_ = VK_NULL_HANDLE;
    if (pipeline_gbuf_)    vkDestroyPipeline(device_, pipeline_gbuf_, nullptr);
    if (frag_gbuf_module_) vkDestroyShaderModule(device_, frag_gbuf_module_, nullptr);
    if (frag_gbuf_terrain_module_) vkDestroyShaderModule(device_, frag_gbuf_terrain_module_, nullptr);
    frag_gbuf_terrain_module_ = VK_NULL_HANDLE;
    pipeline_gbuf_ = VK_NULL_HANDLE;
    frag_gbuf_module_ = VK_NULL_HANDLE;
    if (depth_pipeline_)   vkDestroyPipeline(device_, depth_pipeline_, nullptr);
    if (shadow_lr_pipeline_) vkDestroyPipeline(device_, shadow_lr_pipeline_, nullptr);
    if (pipeline_layout_)  vkDestroyPipelineLayout(device_, pipeline_layout_, nullptr);
    if (vert_module_)      vkDestroyShaderModule(device_, vert_module_, nullptr);
    if (frag_module_)      vkDestroyShaderModule(device_, frag_module_, nullptr);
    if (depth_frag_module_) vkDestroyShaderModule(device_, depth_frag_module_, nullptr);
    if (depth_vert_module_) vkDestroyShaderModule(device_, depth_vert_module_, nullptr);
    if (shadow_lr_frag_module_) vkDestroyShaderModule(device_, shadow_lr_frag_module_, nullptr);
    pipeline_ = depth_pipeline_ = shadow_lr_pipeline_ = VK_NULL_HANDLE;
    pipeline_layout_ = VK_NULL_HANDLE;
    vert_module_ = frag_module_ = depth_frag_module_ = depth_vert_module_ = VK_NULL_HANDLE;
    shadow_lr_frag_module_ = VK_NULL_HANDLE;
}

// Half-rate shadow producer pipeline (roadmap item #4, Phase 2). Re-uses
// pipeline_layout_ + vert_module_ (cube.vert) so push-constants and
// descriptor sets stay identical to the main color pass. Only delta:
// single R8_UNORM colour attachment, no depth attachment (no depth test
// — accepts a small amount of overdraw to avoid plumbing a half-res
// depth buffer for Phase 2), and the trivial shadow_lr.frag.
void VulkanEngine::init_shadow_lr_pipeline() {
    std::string sd = VIBE_SHADER_DIR;
    shadow_lr_frag_module_ = vkpipe::load_shader_module(
        device_, sd + "/shadow_lr.frag.spv");

    // Replicate the same vertex-attribute layout the main cube pipeline uses.
    VkVertexInputBindingDescription b0{};
    b0.binding = 0; b0.stride = sizeof(Vertex);
    b0.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputAttributeDescription a0{};
    a0.location = 0; a0.binding = 0;
    a0.format = VK_FORMAT_R32G32B32_SFLOAT;
    a0.offset = offsetof(Vertex, position);
    VkVertexInputAttributeDescription a1{};
    a1.location = 1; a1.binding = 0;
    a1.format = VK_FORMAT_R32G32B32_SFLOAT;
    a1.offset = offsetof(Vertex, normal);
    VkVertexInputAttributeDescription a2{};
    a2.location = 2; a2.binding = 0;
    a2.format = VK_FORMAT_R32G32_SFLOAT;
    a2.offset = offsetof(Vertex, uv);

    vkpipe::GraphicsPipelineConfig scfg{};
    scfg.layout = pipeline_layout_;
    scfg.vert = vert_module_;
    scfg.frag = shadow_lr_frag_module_;
    scfg.vbindings = { b0 };
    scfg.vattrs = { a0, a1, a2 };
    scfg.color_formats = { VK_FORMAT_R8_UNORM };
    scfg.color_attachment_count = 1;
    scfg.depth_format = VK_FORMAT_UNDEFINED;
    scfg.depth_test = false;
    scfg.depth_write = false;
    scfg.cull = VK_CULL_MODE_BACK_BIT;
    scfg.alpha_blend_color0_only = false;
    shadow_lr_pipeline_ = vkpipe::build_graphics_pipeline(device_, scfg);

    // Wire the produced image as a sampled texture at scene_desc binding 18
    // for cube.frag's bilateral-upsample consumer (Phase 3). linear_sampler_
    // (CLAMP_TO_EDGE, LINEAR mag/min) gives the bilinear interpolation that
    // is the "bilateral" in this minimum-viable upsample — Phase 3.5 may
    // add depth/normal edge-stopping if silhouette bleed is visible.
    if (scene_desc_set_ && shadow_lr_view_ && linear_sampler_) {
        VkDescriptorImageInfo sh_bi{ linear_sampler_, shadow_lr_view_,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = scene_desc_set_;
        w.dstBinding = 18;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &sh_bi;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    }
    log::info("shadow_lr pipeline built (half-rate sun shadow producer)");
}

// ---------------------------------------------------------------------
// The pipeline cache on disk (vibe_pipeline.cache)
// ---------------------------------------------------------------------
// The driver's compiled pipelines, kept between runs: without it every start compiles all
// shaders again (the terrain shader alone takes a minute or more).
//
// The cache only ever grows: Vulkan has no way to say which entries a run used, so every
// version of every shader that was ever compiled stays in it. On a machine where shaders
// are rebuilt often (development) the file reached 1.4 GB - read at every start, held in
// memory by the driver for the whole run, written back at every exit. So:
//   * it is started afresh when the shaders have changed since it was saved AND it has
//     grown past kPipelineCacheCap (one slow start, then a file of only what is in use);
//   * it is written back only when this run added something to it.
// A machine whose shaders never change (a release) keeps one small cache for ever.

namespace {
// (next to the game; with VIBE_CACHE_DIR in that folder - engine/cache_dir.h)
const std::string kCachePathStr = cache_sibling("vibe_pipeline.cache"), kCacheStampPathStr = cache_sibling("vibe_pipeline.cache.stamp");
const char* const kCachePath = kCachePathStr.c_str();
const char* const kCacheStampPath = kCacheStampPathStr.c_str();
constexpr uintmax_t   kPipelineCacheCap = 400ull * 1024 * 1024;
size_t   g_cache_loaded_size = 0;     // what the driver reported right after loading
uint64_t g_cache_shader_stamp = 0;    // this build's shaders (see shader_set_stamp)
VkDevice g_cache_device = VK_NULL_HANDLE;

// A number that changes when any compiled shader does: names, sizes and CONTENTS of the .spv
// files (40 MB, some tens of milliseconds). Not their write times (until 2026-12-03): each build
// folder (build/, build_<name>/) compiles the same sources at another moment, and the exes of two
// folders run in turn would each have called the other's cache "not for these shaders".
uint64_t shader_set_stamp() {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t v) { for (int i = 0; i < 8; ++i) { h ^= (v >> (i * 8)) & 0xFFu; h *= 1099511628211ull; } };
    std::error_code ec;
    std::vector<std::pair<std::string, std::pair<uint64_t, uint64_t>>> files;
    for (const auto& e : std::filesystem::directory_iterator(vkpipe::shader_dir(), ec)) {
        if (!e.is_regular_file(ec) || e.path().extension() != ".spv") continue;
        const uint64_t sz = static_cast<uint64_t>(e.file_size(ec));
        uint64_t wt = 1469598103934665603ull;         // (the contents' hash, 8 bytes a step)
        if (std::ifstream sf(e.path(), std::ios::binary); sf) {
            std::vector<char> bytes(static_cast<size_t>(sz));
            sf.read(bytes.data(), static_cast<std::streamsize>(sz));
            const size_t got = static_cast<size_t>(sf.gcount());
            for (size_t i = 0; i + 8 <= got; i += 8) { uint64_t w; std::memcpy(&w, bytes.data() + i, 8); wt = (wt ^ w) * 1099511628211ull; wt ^= wt >> 29; }
        }
        files.push_back({ e.path().filename().string(), { sz, wt } });
    }
    std::sort(files.begin(), files.end());       // (the directory's order is not fixed)
    for (const auto& f : files) {
        for (char c : f.first) mix(static_cast<unsigned char>(c));
        mix(f.second.first); mix(f.second.second);
    }
    return h;
}
} // namespace

void VulkanEngine::init_pipeline_cache() {
    // VIBE_NO_PIPELINE_CACHE=1: no cache read or written (with the driver's own disk cache off,
    // __GL_SHADER_DISK_CACHE=0 on NVIDIA, a test copy compiles every shader as a first start does).
    hot::start(device_);              // (engine/shader_hot.h: only with VIBE_HOT=1)
    if (std::getenv("VIBE_NO_PIPELINE_CACHE")) { log::info("pipeline cache: off (VIBE_NO_PIPELINE_CACHE)"); return; }
    g_cache_shader_stamp = shader_set_stamp();
    // (the stamp file: the shaders the cache was saved for, and the size it had then - a
    // cache of another size was written by something else, an older build for one)
    uint64_t saved_stamp = 0, saved_size = 0;
    if (std::ifstream sf(kCacheStampPath); sf) sf >> saved_stamp >> saved_size;

    std::error_code ec;
    const uintmax_t on_disk = std::filesystem::file_size(kCachePath, ec);
    std::vector<char> initial;
    if (!ec && on_disk > 0) {
        if (on_disk > kPipelineCacheCap && (saved_stamp != g_cache_shader_stamp || saved_size != on_disk)) {
            log::infof("pipeline cache: %s is %.0f MB and it is not the one saved for these shaders - starting a "
                       "new one (this start compiles every shader again)", kCachePath, double(on_disk) / 1048576.0);
            std::filesystem::remove(kCachePath, ec);
        } else if (std::ifstream f(kCachePath, std::ios::binary); f) {
            initial.resize(static_cast<size_t>(on_disk));
            f.read(initial.data(), static_cast<std::streamsize>(on_disk));
            log::infof("pipeline cache loaded: %s (%.1f MB)", kCachePath, double(on_disk) / 1048576.0);
        }
    }
    VkPipelineCacheCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    ci.initialDataSize = initial.size();
    ci.pInitialData = initial.empty() ? nullptr : initial.data();
    if (vkCreatePipelineCache(device_, &ci, nullptr, &pipeline_cache_) == VK_SUCCESS) {
        vkpipe::set_pipeline_cache(pipeline_cache_);
        g_cache_loaded_size = 0;
        vkGetPipelineCacheData(device_, pipeline_cache_, &g_cache_loaded_size, nullptr);
        g_cache_device = device_;
    } else {
        log::warnf("pipeline cache create failed; pipelines won't be cached");
        pipeline_cache_ = VK_NULL_HANDLE;
    }
}

// Writes the cache and its stamp when the driver holds more than the file does. Called at exit and -
// pipeline_cache_checkpoint() - whenever a batch of background shader builds has finished: the minutes
// the driver spent on the landscape's shaders are on disk from then on, also when the run is killed or
// crashes later (a test run closed by somebody's build lost them, and the next run compiled again).
static void write_pipeline_cache(VkDevice device_, VkPipelineCache pipeline_cache_, bool quiet_when_same) {
    size_t sz = 0;
    vkGetPipelineCacheData(device_, pipeline_cache_, &sz, nullptr);
    if (sz > 0 && sz == g_cache_loaded_size) {
        if (!quiet_when_same) log::infof("pipeline cache unchanged (%.1f MB): not written", double(sz) / 1048576.0);
    } else if (sz > 0) {
        std::vector<char> blob(sz);
        if (vkGetPipelineCacheData(device_, pipeline_cache_, &sz, blob.data()) == VK_SUCCESS) {
            // To a temporary file first: a crash or a kill in the middle of a large write
            // must not leave half a cache behind.
            const std::string tmp = std::string(kCachePath) + ".tmp";
            bool ok = false;
            if (std::ofstream f(tmp, std::ios::binary); f) {
                f.write(blob.data(), static_cast<std::streamsize>(sz));
                ok = f.good();
            }
            std::error_code ec;
            if (ok) std::filesystem::rename(tmp, kCachePath, ec);
            if (ok && !ec) {
                log::infof("pipeline cache saved: %s (%.1f MB)", kCachePath, double(sz) / 1048576.0);
                g_cache_loaded_size = sz;
            } else {
                log::warnf("pipeline cache: could not write %s", kCachePath);
                std::filesystem::remove(tmp, ec);
            }
        }
    }
    // The shaders this cache is good for (also when nothing was written: after a rebuild
    // that changed no pipeline the stamp still moves on).
    {
        std::error_code ec;
        const uintmax_t now_size = std::filesystem::file_size(kCachePath, ec);
        if (std::ofstream sf(kCacheStampPath); sf) sf << g_cache_shader_stamp << " " << (ec ? 0 : now_size) << "\n";
    }
}

// On a long worker (2026-12-06): asking the driver for tens of megabytes and writing them took 190 - 270 ms
// of the frame thread ("[hitch] autosave") each time a batch of background builds ended - while playing.
// The driver locks the cache itself for vkGetPipelineCacheData against pipeline builds that use it; the
// one thing that must not overlap is the write at exit, which waits for this job first.
static jobs::Group g_cache_job;
void pipeline_cache_checkpoint() {
    const VkPipelineCache cache = vkpipe::pipeline_cache();
    if (!cache || !g_cache_device || g_cache_job.busy()) return;      // (one still writing: the next batch's end, or the exit, saves the rest)
    jobs::run_long(g_cache_job, [dev = g_cache_device, cache] {
        const auto t0 = std::chrono::steady_clock::now();
        write_pipeline_cache(dev, cache, true);
        log::infof("pipeline cache: checkpoint after the background shader builds (%.0f ms, on a worker)",
                   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    });
}

void VulkanEngine::destroy_pipeline_cache() {
    hot::stop(device_);               // (shader hot reload: the pipelines it built are destroyed with the rest)
    if (!pipeline_cache_) return;
    jobs::wait(g_cache_job);          // (a checkpoint still writing the same file)
    write_pipeline_cache(device_, pipeline_cache_, false);
    g_cache_device = VK_NULL_HANDLE;
    vkpipe::set_pipeline_cache(VK_NULL_HANDLE);
    vkDestroyPipelineCache(device_, pipeline_cache_, nullptr);
    pipeline_cache_ = VK_NULL_HANDLE;
}


} // namespace vibe
