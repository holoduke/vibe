// VulkanEngine implementation.
//
// File map (search "// === Section: " to jump):
//
//   === Section: setup       — instance, device, swapchain, depth, sync
//   === Section: descriptors — scene UBO + materials + texture sampler arrays
//   === Section: rt          — BLAS/TLAS init + per-frame TLAS rebuild
//   === Section: pipeline    — main raster pipeline (cube/cylinder mesh draws)
//   === Section: taa+compose — TAA pingpong, compose pass, bloom mip chain
//   === Section: viewmodel   — procedural / glTF-loaded weapon viewmodel
//   === Section: combat      — projectiles + spark particles + trails
//   === Section: world+ui    — level setup, render_world, ui hooks
//   === Section: settings    — load/save/autosave vibe_settings.cfg
//   === Section: textures    — albedo + normal map upload (calls into
//                              engine/texture.cpp for the per-image work)
//   === Section: skybox      — engine/skybox.cpp wrapper + sun-sync
//   === Section: shutdown    — destroy_* in dependency order
//
// Sub-systems with their own translation units:
//   engine/gltf_loader.cpp — glTF 2.0 → MeshData (used by viewmodel)
//   engine/skybox.cpp      — equirect HDRI/JPG → VkImage + sun extraction
//   engine/texture.cpp     — generic 2D texture upload (used by init_textures)
//   engine/physics_world.cpp — Jolt wrapper (rigid bodies + raycast)
//   engine/mesh.cpp        — cube/cylinder/glTF mesh data → vertex/index VkBuffer
//
#include "engine/vk_engine.h"
#include "engine/vk_engine/player/lafan_prep.h"
#include "engine/boot_log.h"
#include <ctime>
#include <filesystem>
#include <system_error>
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/story/story_atlas.h"
#include "npc/npc.h"
#include "anim/character_animator.h"
#include "engine/vk_engine/state/npc_dying.h"
#include "engine/vk_engine/scene_ubo.h"
#include "engine/vk_engine/state/bloom.h"
#include "engine/vk_engine/state/fog.h"
#include "engine/vk_engine/state/terrain_raymarch.h"
#include "engine/vk_engine/state/taa.h"
#include "engine/vk_engine/state/fsr3.h"
#include "engine/vk_engine/nheight.h"
#include "engine/frame_pacer.h"
// Pulled in here (not in vk_engine.h) so the unique_ptr<voxel::VoxelWorld>
// member's destructor can be generated in this TU where the type is
// complete. Forward-declared in the header to keep its include surface tight.
// Must be at file scope (NOT inside namespace vibe) so voxel_world.h's
// `namespace vibe::voxel` resolves to the same fully-qualified name as
// the forward decl in vk_engine.h.
#include "engine/voxel/voxel_world.h"

#include "engine/audio.h"
#include "engine/world_sound.h"

#include "engine/frustum.h"
#include "engine/gltf_loader.h"
#include "engine/loader.h"
#include "engine/cpu_prof.h"
#include "engine/thread_prio.h"
#include "engine/log.h"
#include "engine/texture.h"
#include "engine/window.h"
#include "engine/vk_initializers.h"
#include "engine/vk_pipelines.h"

#include <cstdlib>
#include <VkBootstrap.h>
#include <GLFW/glfw3.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>

// stb_image declarations only — implementation owned by skybox.cpp's TU.
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeinfo>

#ifndef VIBE_SHADER_DIR
#define VIBE_SHADER_DIR "shaders"
#endif

// (declared here instead of including windows.h, whose macros clash with our names)
extern "C" __declspec(dllimport) void* __stdcall GetCurrentProcess();
extern "C" __declspec(dllimport) int __stdcall TerminateProcess(void*, unsigned int);

namespace vibe {
void process_memory_mb(double& working, double& committed);      // (mem_log.cpp)
void vram_report(VmaAllocator allocator, const char* where);       // (mem_log.cpp)
void gpu_map_frame(uint64_t frame);                                  // (mem_log.cpp: the map of GPU addresses)
void gpu_map_explain(uint64_t addr, uint64_t precision);
void gpu_map_selftest();
void vram_report_targets();                                        // (mem_log.cpp)
void install_big_alloc_log();                                      // (big_alloc_log.cpp: VIBE_LOG_BIG_ALLOC=<MB>)
void mesh_parts_grave_flush();                                    // (castle_mesh.cpp: free the waiting given-back parts now)
void largest_private_rw_mb(double& first, double& second);        // (mem_log.cpp)
// Which step of closing the game is running (the exit watchdog in run() logs it if closing hangs).
static std::atomic<const char*> g_exit_stage{ "running" };

// PushConstants, SceneUBO, debug_callback, spark_blackbody, align_local_y_to,
// recoil_kick, xorshift32 / frand / frand_range, buffer_device_address,
// as_device_address, write_scene_descriptors_once, the RT extension function
// pointers (g_rt) and load_rt_functions all live in
// src/engine/vk_engine/helpers.cpp; declared in
// src/engine/vk_engine/internal.h which we include above.

// Frustum + extract_frustum + aabb_visible live in engine/frustum.h.

VulkanEngine::VulkanEngine() : anim_set_(*new anim::AnimationSet) { alloc_private_state(); }
VulkanEngine::~VulkanEngine() { shutdown(); free_private_state(); delete &anim_set_; }

void VulkanEngine::init() {
    // VIBE_LOG_INIT=1: how long each start-up step took ("[init-step] ...", those over 15 ms).
    auto tm = [t_prev = std::chrono::steady_clock::now()](const char* step) mutable {
        static const bool li = std::getenv("VIBE_LOG_INIT") != nullptr;
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - t_prev).count();
        t_prev = now;
        if (li && ms > 15.0) log::infof("[init-step] %-40s %7.0f ms", step, ms);
        loader::pump();          // (the loading screen keeps moving between the steps)
    };
    log::info("VulkanEngine::init()");
    boot::mark("main");                   // (engine/boot_log.h: the start's timeline, seconds since the process was created)
    install_big_alloc_log();
    // VIBE_LOG_MEM=1: the process's memory after each start-up step ("[mem] init ...").
    auto mem_mark = [](const char* step) {
        static const bool lm = std::getenv("VIBE_LOG_MEM") != nullptr;
        if (!lm) return;
        double ws = 0.0, pv = 0.0;
        process_memory_mb(ws, pv);
        double b1 = 0.0, b2 = 0.0;
        largest_private_rw_mb(b1, b2);
        log::infof("[mem] init %-22s ram %.0f MB in use, %.0f MB committed (largest plain private blocks %.0f, %.0f MB)", step, ws, pv, b1, b2);
    };
    // VIBE_TEST_SIZE=WxH: window size for profiling at the played resolution.
    uint32_t win_w = 1280, win_h = 720;
    if (const char* ts = std::getenv("VIBE_TEST_SIZE")) {
        unsigned tw = 0, th = 0;
        if (std::sscanf(ts, "%ux%u", &tw, &th) == 2 && tw >= 320 && th >= 200) { win_w = tw; win_h = th; }
    }
    // A player's start (no test run asked for: Window::player_launch, set in main.cpp) is a NORMAL WINDOW - title bar,
    // borders, resizable: 80 % of the monitor's work area the first time, then as it was left (its place, its size,
    // maximised, or borderless over the whole monitor: the settings file's window_* keys, engine/window_place.h).
    // Alt+Enter, or Graphics > "window" in the menu, goes between the window and borderless. (2026-12-06 morning it
    // opened borderless over the whole monitor; before that, 1280x720 for everybody.)
    const winplace::Saved win_saved = Window::player_launch ? winplace::read_file(kSettingsPath) : winplace::Saved{};
    const bool borderless = Window::player_launch && win_saved.mode == 1 && !std::getenv("VIBE_WINDOWED");      // VIBE_WINDOWED=1: a player's start as a window even when the game was left borderless
    window_ = std::make_unique<Window>(WindowConfig{ .width = win_w, .height = win_h,
                                                     .title = "Vibe", .player = Window::player_launch, .borderless = borderless, .saved = win_saved });
    log::infof("window: %s", window_->describe().c_str());
    // The loading screen's pictures are read on a thread of their own from here, and painted in
    // the window (GDI) until the swapchain exists: the device takes seconds to come up (loader_early.cpp).
    loader::early_begin(window_->native_handle());
    loader_begin_();                      // (the bar runs from here: its first stage is the graphics device coming up)
    lafan_prep::begin("assets/character/soldier.qanim");      // (2026-12-11: LaFAN1 fetched / cooked on a thread of its own - player/lafan_prep.h)
    // Audio engine starts before Vulkan so a missing audio device just
    // means silence; the renderer keeps working. Clip files are loaded
    // by name from assets/sounds/; missing files are ignored.
    audio_ = std::make_unique<AudioEngine>();
    world_sound_ = std::make_unique<WorldSound>(*audio_);
    audio_->load_clip(ClipID::Shot,   "assets/sounds/shot.ogg");
    audio_->load_clip(ClipID::Impact, "assets/sounds/impact.ogg");
    audio_->load_clip(ClipID::Jump,   "assets/sounds/jump.ogg");
    audio_->load_clip(ClipID::Land,   "assets/sounds/land.ogg");
    // Single shot cut from laser_gun_#4 (0.045-0.225 s, 100 ms fade, -3.5 dB
    // to sit at the old shot level).
    audio_->load_clip(ClipID::Laser,  "assets/sounds/laser_shot.wav");
    // laser_gun_#3 as recorded: a 12-round burst (80 ms apart) plus its echo.
    audio_->load_clip(ClipID::AaBurst, "assets/sounds/aa_burst.wav");
    audio_->load_clip(ClipID::SamLaunch, "assets/sounds/sam_launch.wav");
    audio_->load_clip(ClipID::Splash, "assets/sounds/water_splash.wav");
    audio_->load_clip(ClipID::Rain, "assets/sounds/rain_bed.wav");
    audio_->load_clip(ClipID::RocketRoar, "assets/sounds/rocket_roar.wav");
    audio_->load_clip(ClipID::Beep, "assets/sounds/beep.wav");
    // Full jet flyby recordings; tick_jet_audio() times their peak to each
    // jet's predicted closest approach.
    audio_->load_clip(ClipID::JetFlyby1, "assets/sounds/jet_flyby_1.mp3");
    audio_->load_clip(ClipID::JetFlyby2, "assets/sounds/jet_flyby_2.mp3");
    audio_->load_clip(ClipID::JetFlyby3, "assets/sounds/jet_flyby_3.mp3");
    // Explosions (play_explosion_audio picks close / far by distance).
    for (int i = 0; i < 5; ++i) {
        audio_->load_clip(ClipID(int(ClipID::ExplClose1) + i), "assets/sounds/expl_close_" + std::to_string(i + 1) + ".mp3");
        audio_->load_clip(ClipID(int(ClipID::ExplFar1) + i),   "assets/sounds/expl_far_" + std::to_string(i + 1) + ".mp3");
    }
    for (int i = 0; i < 3; ++i)
        audio_->load_clip(ClipID(int(ClipID::Thunder1) + i), "assets/sounds/thunder_" + std::to_string(i + 1) + ".mp3");
    jobs::init();        // worker pool (world build, frame jobs; and what is begun here)
    early_texture_prep();                 // (world_textures.cpp: disk + processor work, while the device comes up)
    init_vulkan(); tm("init_vulkan");
    boot::mark("device");
    init_pipeline_cache(); tm("init_pipeline_cache");
    if (!loader::paints()) loader::early_end();      // (the thread only read the pictures: the Vulkan loader draws)
    init_swapchain(); tm("init_swapchain");
    init_depth_image(); tm("init_depth_image");
    init_commands(); tm("init_commands");
    init_upload_ring(); tm("init_upload_ring");     // frames-in-flight staging + gfx timeline semaphore
    init_sync(); tm("init_sync");
    init_gpu_query_pool(); tm("init_gpu_query_pool");
    // FSR2 needs the swapchain (displaySize) before its context can be
    // created; the per-frame dispatch path (Phase 4) is still gated on
    // rt_.fsr2_enabled, so the toggle remains the sole runtime switch.
    init_fsr2(); tm("init_fsr2");
    init_dlss(); tm("init_dlss");   // Streamline DLSS output (no-op without SDK / unsupported GPU)
    // ImGui before everything else that is long: the loading screen is drawn with it (loader_screen.cpp).
    init_imgui(); tm("init_imgui");
    loader_upload_art_();                 // (the two pictures as textures: for the fade over the game's first frames)
    // FSR3 init is lazy (only fires when the user picks fsr_backend=1
    // in the UI). The ffx-api SDK's session-2 status was crash-on-
    // create at startup; deferring keeps the engine launchable even
    // if the SDK's create path AVs in the user's environment.
    // Loader is presentable from here on. Each subsequent step is the
    // long-running ones (init_world / init_rt / shadow bake) that the
    // user used to stare at a blank window for.
    loader_frame_();
    init_readback_buffer(); tm("init_readback_buffer");
    // load_settings() runs AFTER init_world (it restores player pose
    // that init_world otherwise overwrites). But init_world needs to
    // know whether to source the heightmap from the shader-matching
    // FBM (when raymarch is enabled) or the default FastNoiseLite path.
    // Peek just that one flag here.
    preload_terrain_raymarch_flag(); tm("preload_terrain_raymarch_flag");
    // The first-start landscape shader is one compile of half a minute: asked for NOW, so that it runs while
    // the world is built (vk_pipelines.h "the early pass"). With a filled cache it is nothing.
    // VIBE_NO_EARLY_SHADERS=1: as before.
    if (!std::getenv("VIBE_NO_EARLY_SHADERS")) {
        vkpipe::set_early_pass(true);
        init_descriptors();
        vkpipe::set_early_pass(false);
        init_pipeline();                      // (the mesh shaders' builds, 12 s each on a first start: also under the world's time. It needs the layout only.)
        vkpipe::set_early_pass(true);
        init_terrain_raymarch_pipeline();
        vkpipe::set_early_pass(false);
        tm("early shaders");
    }
    // Kick off JPG decodes for the world texture set BEFORE init_world
    // starts the multi-second terrain mesh + chunk upload. The decodes
    // run on worker threads while the main thread is busy with terrain;
    // by the time init_textures() needs them they're (mostly) already
    // available and only the serial graphics-queue uploads remain.
    start_world_texture_decodes();
    mem_mark("vulkan + cache");
    loader::stage(loader::kLandscape);      // (init_world moves on to kPlaces and kForests itself)
    init_world(); tm("init_world");
    boot::mark("world");
    mem_mark("world");
    loader::stage(loader::kTextures);
    texture_upload_batch_begin(); tm("texture_upload_batch_begin");
    init_skybox(); tm("init_skybox");
    init_textures(); tm("init_textures");
    texture_upload_batch_flush(device_, allocator_, graphics_queue_); tm("texture_upload_batch_flush");
    if (physics_) physics_->finish_async();     // the terrain's collision shape, built during the texture loading
    boot::mark("textures");
    mem_mark("textures");
    loader::note("Reading your settings");
    load_settings(); tm("load_settings");
    apply_vendor_upscaler_defaults();
    // load_settings reads rt_.render_scale from disk, but init_swapchain
    // already ran with the default scale of 1.0 — render_extent_ is wrong
    // until something forces a recreate. If the saved scale differs from
    // 1.0, apply it now so the user's preferred scale survives a restart
    // without a manual Apply click.
    // Same for hdr_output: init_swapchain picked the colour space from the
    // DEFAULT before the cfg was read.
    const bool hdr_mismatch = (rt_.hdr_output != 0) != hdr_active_;
    if (std::abs(rt_.render_scale - 1.0f) > 1e-3f || hdr_mismatch) {
        const VkFormat fmt_before = swapchain_format_;
        apply_render_scale();
        // ImGui's pipeline was made for the swapchain's first format (the loading screen needs it
        // early): made again when the saved settings chose another (HDR on or off).
        if (imgui_initialized_ && swapchain_format_ != fmt_before) {
            vkDeviceWaitIdle(device_);
            destroy_loader_bg_();          // (its textures are registered with ImGui: uploaded again at the next loading frame)
            destroy_imgui();
            init_imgui();
        }
    }
    // FSR2 mip-bias depends on the loaded fsr2_enabled flag + the actual
    // render_extent_, both of which are only known after the two calls
    // above. The recreated sampler is what write_scene_descriptors_once
    // below captures — without this the FSR2 path runs with bias 0.
    update_texture_sampler_for_fsr2();
    init_descriptors(); tm("init_descriptors");
    init_ground_fx(); tm("init_ground_fx");            // (scene set bindings 60, 61 - written here, with the layout; the deferred set's 30 when that set is made: ground_fx.cpp)
    loader::stage(loader::kLight);
    init_rt(); tm("init_rt");
    tex_stream_register();      // (the packed textures in the slots: streamed by need from here on - tex_stream_gpu.cpp)
    {
        VkImageView alb[kTextureCount]{}, nrm[kTextureCount]{};
        for (int i = 0; i < kTextureCount; ++i) {
            alb[i] = albedo_textures_[i].view;
            nrm[i] = normal_textures_[i].view;
        }
        VkImageView spom[kSpomMaterialCount]{};
        for (int i = 0; i < kSpomMaterialCount; ++i) {
            spom[i] = spom_height_textures_[i].view;
        }
        // Bake grass mask + fog wisp BEFORE descriptor write so the
        // binding-13/14 image views are real (not the slot-0 albedo
        // fallback). Both are CPU-baked, ~1 MB total, runs once.
        init_grass_mask_texture();
        init_terrain_aux_texture();
        init_fog_wisp_texture();
        // ReSTIR reservoir SSBOs at scene_desc bindings 15/16. Allocated
        // here so the descriptor write below captures live handles.
        init_restir();
        write_scene_descriptors_once(device_, scene_desc_set_,
                                     scene_ubo_buffer_, tlas_, materials_buffer_,
                                     prev_transforms_buffer_,
                                     alb, nrm, kTextureCount, texture_sampler_,
                                     spom, kSpomMaterialCount,
                                     grass_mask_.view,
                                     fog_->wisp.view,
                                     // Session 3 aliases both bindings to buf[0]
                                     // (see restir.cpp::init_restir). When session
                                     // 5 ships proper FIF descriptor sets, restore
                                     // buf[1 - write_slot] / buf[write_slot] here.
                                     reservoir_buf_[0],
                                     reservoir_buf_[0]);
        write_depth_copy_binding();   // binding 27 (prepass depth copy)
        nheight::ensure_white(device_, allocator_, graphics_queue_, graphics_queue_family_);
        nheight::write(device_, scene_desc_set_, texture_sampler_, kTextureCount);      // binding 74: the normal maps' heights (nheight.h)
    }
    mem_mark("rt + descriptors");
    loader::stage(loader::kShaders);
    if (!vert_module_) init_pipeline();
    tm("init_pipeline");
    init_voxel(); tm("init_voxel");
    init_doors(); tm("init_doors");
    init_sun_horizon(); tm("init_sun_horizon");          // before the deferred / fog sets that bind it
    init_cloud_shadow_map(); tm("init_cloud_shadow_map");     // likewise (scene set binding 32, deferred 23)
    init_deferred_lighting(); tm("init_deferred_lighting");
    init_terrain_pipelines(); tm("init_terrain_pipelines");
    mem_mark("main pipelines");
    vkpipe::hold_queued_builds(true);    // (the large background builds start by priority once all are asked for: below)
    init_terrain_raymarch_pipeline(); tm("init_terrain_raymarch_pipeline");
    mem_mark("terrain rm (started)");
    init_terrain_patches(); tm("init_terrain_patches");      // before the low-resolution targets: their size depends on it
    init_terrain_bake(); tm("init_terrain_bake");
    init_kit_atlas(); tm("init_kit_atlas");          // (scene set binding 68: valid before any mesh is drawn)
    story_atlas::init(device_, allocator_, graphics_queue_, graphics_queue_family_, scene_desc_set_); tm("story_atlas::init");      // (scene set binding 79: a placeholder until a story scene loads it - story/story_atlas.h)
    init_ground_sun(); tm("init_ground_sun");        // (scene set binding 67: valid before any terrain shader runs)
    init_ground_shapes();                             // (scene set binding 78: valid before any terrain shader runs)
    init_regions(); tm("init_regions");              // (scene set bindings 49, 50: valid before any terrain shader runs)
    mem_mark("bake + regions");
    init_terrain_water_pipeline(); tm("init_terrain_water_pipeline");
    vkpipe::hold_queued_builds(false);
    init_terrain_raymarch_compose_pipeline(); tm("init_terrain_raymarch_compose_pipeline");
    init_terrain_raymarch_lowres(); tm("init_terrain_raymarch_lowres");
    init_shadow_lr(); tm("init_shadow_lr");
    // SVGF GI denoiser storage image (Session 1 — see docs/svgf_plan.md).
    // cube.frag writes raw irradiance to it via imageStore. No
    // consumer in session 1 — just allocates + binds.
    init_svgf_targets(); tm("init_svgf_targets");
    // VRS attachment is sized in LR-tile units, so it must come after
    // init_terrain_raymarch_lowres() has set tr_->lr_extent.
    init_vrs_attachment(); tm("init_vrs_attachment");
    init_sun_shadow_pipeline(); tm("init_sun_shadow_pipeline");
    init_grass_pipeline(); tm("init_grass_pipeline");
    init_scatter_pipeline(); tm("init_scatter_pipeline");
    loader::stage(loader::kShadows);
    // Heightmap raw-heights texture (binding 8) for the procedural
    // raymarched terrain shader. Uploaded once, after descriptors and
    // init_world have populated terrain_data_. Cheap (~16 MB at 2048²
    // R32F).
    init_terrain_height_texture(); tm("init_terrain_height_texture");
    init_terrain_height_full_texture(); tm("init_terrain_height_full_texture");
    // Heightmap shadow texture must be baked AFTER descriptors and the
    // texture itself can be created; depends on terrain_data_ which
    // init_world fills. Done here so the descriptor write at the end
    // of rebuild_terrain_shadow_texture lands on the live scene set.
    rebuild_terrain_shadow_texture(/*defer_bake=*/true); tm("rebuild_terrain_shadow_texture");
    // Async worker thread bakes the heightmap shadow off the main
    // thread. Started after the initial full bake so the texture is
    // valid before grass renders.
    start_terrain_shadow_worker();
    enqueue_terrain_shadow_rebake(terrain_shadow_sun_dir_);   // stream the real bake
    // Sun shadow map (binding 7). Created after descriptors so the
    // one-shot binding-7 write at the end of init_sun_shadow_resources
    // lands on the live scene set.
    init_sun_shadow_resources(); tm("init_sun_shadow_resources");
    loader::stage(loader::kEffects);
    // Order: TAA owns linear_sampler_ + history images that compose samples;
    // bloom must run before compose so binding 3's bloom_->mip_views[0] is
    // live when compose's descriptor set is written.
    init_taa(); tm("init_taa");
    init_taau(); tm("init_taau");
    init_bloom(); tm("init_bloom");
    init_compose(); tm("init_compose");
    // SVGF moments + 3-pass a-trous pipelines (4a-deep). Must run
    // AFTER init_taa() (reuses linear_sampler_ + taa_->vert_module) and
    // AFTER init_svgf_targets() (binds the moments + atrous storage
    // image views). Toggled per-frame via rt_.svgf_enabled; pipelines
    // stand up regardless so the toggle is a per-frame branch.
    init_svgf_passes(); tm("init_svgf_passes");
    // Must run AFTER init_taa() — needs linear_sampler_ for the binding-18
    // descriptor write that lets cube.frag sample the half-res shadow.
    init_shadow_lr_pipeline(); tm("init_shadow_lr_pipeline");
    // Must run AFTER init_taa() — grass raymarch reuses taa_->vert_module
    // as its fullscreen-triangle vertex shader.
    init_grass_raymarch_pipeline(); tm("init_grass_raymarch_pipeline");
    mem_mark("shadows + post");
    init_wm_cache(); tm("init_wm_cache");              // (after init_taa: the same full-screen triangle)
    init_grass_trail(); tm("init_grass_trail");           // (the same triangle; scene bindings 41, 42)
    init_wind_fluid(); tm("init_wind_fluid");            // (scene binding 45)
    init_water_sim(); tm("init_water_sim");             // (scene bindings 51..53)
    init_water_solver(); tm("init_water_solver");          // (scene binding 54)
    init_gpu_particles(); tm("init_gpu_particles");        // (copies scene bindings 17, 29, 45 each frame)
    init_water_grid(); tm("init_water_grid");            // (scene binding 62: the sea's projected grid)
    mem_mark("water");
    loader::stage(loader::kModels);
    init_viewmodel(); tm("init_viewmodel");
    init_spacejet(); tm("init_spacejet");
    init_fx(); tm("init_fx");
    init_flags(); tm("init_flags");
    init_vegetation_pipelines(); tm("init_vegetation_pipelines");
    init_clutter_shadow(); tm("init_clutter_shadow");
    mem_mark("veg + ui (init done)");
    // (The terrain shaders go on compiling in the background; the game starts on the lite build:
    // finish_terrain_raymarch_pipeline(0) in the frame takes them over when they are ready.)
    // The pipelines the first picture needs were asked for along the way and built side by side on the
    // workers (vk_pipelines.h "the start's own builds"): here they are waited for and taken.
    { loader::note("Preparing shaders"); vkpipe::startup_builds_finish(); }
    boot::mark("start's shaders");
    if (!terrain_raymarch_lite_pipeline_) { loader::stage(loader::kShaderWait); finish_terrain_raymarch_pipeline(1); }
    update_scene_ubo();
    loader_finish_();                     // (the last loading frame; the screen then fades over the game's first frames)
    // Loader frames advanced frame_number_ — reset so --frames N and
    // screenshot-after counters in run() count from the first real
    // gameplay frame, not from "real frames + N loader frames".
    frame_number_ = 0;
    if (window_) glfwSetWindowTitle(window_->handle(), "Vibe");
    initialized_ = true;
    log::info("VulkanEngine::init() done");
    boot::mark("init done");
}


// init_imgui / destroy_imgui live in vk_ui.cpp.



// build_hud_ui / build_menu_ui live in vk_ui.cpp.





// Called on a device-lost (device handle still valid per spec). Asks
// the driver — via VK_EXT_device_fault — for the faulting GPU
// address(es) and vendor fault code, and logs them. This is the only
// way to get hard data on an intermittent device-lost that won't
// reproduce under (GPU-slowing) validation.
void VulkanEngine::dump_device_fault() {
    if (!device_fault_supported_ || !device_) return;
    auto pfn = reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(
        vkGetDeviceProcAddr(device_, "vkGetDeviceFaultInfoEXT"));
    if (!pfn) { log::warn("[devfault] vkGetDeviceFaultInfoEXT not loadable"); return; }

    VkDeviceFaultCountsEXT counts{};
    counts.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT;
    VkResult r = pfn(device_, &counts, nullptr);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) {
        log::errorf("[devfault] count query failed (VkResult=%d)", static_cast<int>(r));
        return;
    }
    std::vector<VkDeviceFaultAddressInfoEXT> addrs(counts.addressInfoCount);
    std::vector<VkDeviceFaultVendorInfoEXT>  vend(counts.vendorInfoCount);
    counts.vendorBinarySize = 0;   // don't request the opaque vendor blob
    VkDeviceFaultInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT;
    info.pAddressInfos = addrs.empty() ? nullptr : addrs.data();
    info.pVendorInfos  = vend.empty()  ? nullptr : vend.data();
    r = pfn(device_, &counts, &info);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) {
        log::errorf("[devfault] info query failed (VkResult=%d)", static_cast<int>(r));
        return;
    }
    log::errorf("[devfault] --- GPU DEVICE FAULT ---");
    log::errorf("[devfault] description: %s", info.description);
    for (uint32_t i = 0; i < counts.addressInfoCount; ++i) {
        const VkDeviceFaultAddressInfoEXT& a = addrs[i];
        log::errorf("[devfault] addr[%u] type=%d reported=0x%016llX precision=0x%llX",
                    i, static_cast<int>(a.addressType),
                    static_cast<unsigned long long>(a.reportedAddress),
                    static_cast<unsigned long long>(a.addressPrecision));
        gpu_map_explain(a.reportedAddress, a.addressPrecision);      // (what that address is, or was, in: mem_log.cpp)
    }
    for (uint32_t i = 0; i < counts.vendorInfoCount; ++i) {
        const VkDeviceFaultVendorInfoEXT& v = vend[i];
        log::errorf("[devfault] vendor[%u] '%s' code=0x%016llX data=0x%016llX",
                    i, v.description,
                    static_cast<unsigned long long>(v.vendorFaultCode),
                    static_cast<unsigned long long>(v.vendorFaultData));
    }
    log::errorf("[devfault] --- end GPU DEVICE FAULT ---");
}

void VulkanEngine::run(const RunOptions& opts) {
    {   // a lost device anywhere (not only in the frame's try block below): dump the GPU's fault
        static VulkanEngine* self = nullptr;
        self = this;
        g_device_lost_hook = [] { if (self) { self->device_lost_ = true; self->dump_device_fault(); } };
    }
    opts_ = opts;
    if (opts_.deferred >= 0) deferred_lighting_active_ = (opts_.deferred != 0);
    log::infof("run(): max_frames=%d screenshot='%s' after=%d",
               opts_.max_frames, opts_.screenshot_path.c_str(),
               opts_.screenshot_after_frames);

    bool headless = opts_.max_frames > 0 || !opts_.screenshot_path.empty();
    mp_init();
    bool autodemo = opts_.autodemo_seconds > 0.0f;
    if (!headless) window_->set_cursor_captured(true);
    if (autodemo) {
        window_->set_cursor_captured(true);
        state_ = State::Playing;
        log::infof("[autodemo] running for %.2fs (forward+turn+fire)",
                   opts_.autodemo_seconds);
    }

    // FPS cap = primary monitor's refresh rate. Vulkan's FIFO present mode
    // *should* already pace the swap to the display, but we've measured
    // 500+ fps in this loop on some setups (driver fast-path / multi-
    // monitor mismatch). Letting the CPU outrun the GPU saturates the
    // RT pipeline and triggers TDR (DEVICE_LOST). A simple sleep-to-target
    // at the start of each frame caps the loop at the monitor's rate
    // without changing visuals. Falls back to 144 if GLFW can't read the
    // monitor (rare on Windows).
    int monitor_hz = 0;
    if (auto* monitor = glfwGetPrimaryMonitor()) {
        if (auto* mode = glfwGetVideoMode(monitor)) {
            monitor_hz = mode->refreshRate;
        }
    }
    if (monitor_hz <= 0) monitor_hz = 144;
    const auto frame_target = std::chrono::nanoseconds(1'000'000'000 / monitor_hz);
    log::infof("fps cap: %d Hz (monitor refresh)", monitor_hz);
    FramePacer pacer(frame_target);

    auto last = std::chrono::steady_clock::now();
    auto demo_start = last;
    prev_player_position_ = player_.position;

    // Test hook: VIBE_TEST_SITE=<site>[,<east>,<south>,<yaw>,<pitch>,<height>] starts at that
    // site, that far from its arrival point (captures; with VIBE_TEST_HOLD the camera stays).
    if (const char* ts = std::getenv("VIBE_TEST_SITE")) {
        int k = 0; float dx = 0.0f, dz = 0.0f, yaw = 0.0f, pitch = 0.0f, up = 0.0f;
        std::sscanf(ts, "%d,%f,%f,%f,%f,%f", &k, &dx, &dz, &yaw, &pitch, &up);
        travel_to_site(std::abs(k));
        player_.position += glm::vec3(dx, up, dz);
        if (k < 0) {
            // (a negative number: arrive as a traveller does - in a wandering chart anchored
            // at that spot; globe_update then has to take up the site's chart, or not)
            const globe::Chart sc = globe::current();
            GlobeChartRef w; w.c = globe::near_chart(sc, double(player_.position.x), double(player_.position.z));
            globe_enter(w);
        }
        player_.yaw = yaw; player_.pitch = pitch;
        prev_player_position_ = player_.position;
        if (up > 3.0f) fly_mode_ = true;
    }

    // THE FRAME THREAD KEEPS ITS CORE (2026-12-10, engine/thread_prio.h): one step above normal priority. At normal
    // priority, with a build running beside the game, it was taken off its core in the middle of a frame for a time
    // slice or more - 20 - 60 ms in whatever section it was in (`tlas`, the people's poses, the culls: the longer a
    // section runs, the more often it was the one). It waits for the screen and the GPU every frame, so nothing starves.
    { static const bool normal = std::getenv("VIBE_FRAME_NORMAL_PRIORITY") != nullptr;      // VIBE_FRAME_NORMAL_PRIORITY=1: the frame thread at normal priority, as before 2026-12-10 (to compare)
      if (!normal) thread_prio::above_normal(); }
    while (!window_->should_close()) {
        // (the whole iteration is inside the try below - the resize, the upkeep and ImGui threw past
        //  it before: out of run() with no fault dump and no exit watchdog)
        try {
        { CPU_SCOPE("poll-events"); window_->poll_events(); }
        in_frame_ = false;
        // (a window dragged to another size: not every driver reports the swapchain out of date - then the picture was
        //  stretched to the window. The window's own size is the truth; a minimised one - 0 x 0 - waits for a present to say so.)
        {
            uint32_t fw = 0, fh = 0;
            window_->framebuffer_size(fw, fh);
            if (fw > 0 && fh > 0 && (fw != swapchain_extent_.width || fh != swapchain_extent_.height)) resize_requested_ = true;
        }
        if (resize_requested_) { recreate_swapchain(); tr_lowres_recreate_pending_ = false; }      // (rebuilds the low-resolution terrain targets too)
        if (tr_lowres_recreate_pending_) { tr_lowres_recreate_pending_ = false; recreate_terrain_raymarch_lowres(); }
        in_frame_ = true;

        // Frame-rate cap (see frame_pacer.h). Skipped in headless mode
        // (max_frames / screenshot) so test runs are not throttled.
        // With DLSS Frame Generation the displayed rate is (generated + 1) x
        // the rendered one: cap rendering at refresh / multiplier so no
        // generated frame is thrown away by the mailbox swapchain.
        {
            int fg_mult = dlss_fg_active() ? dlssg_frames_sent_ + 1 : 1;
            if (fsr3_->swapchain_active && fsr3_->fg_context_valid && rt_.fg_enabled && !fg_runtime_disabled_)
                fg_mult = 2;   // FSR 3 frame generation: one generated frame per rendered one
            pacer.set_period(frame_target * fg_mult);
        }
        if (!headless) { CPU_SCOPE("pacer"); pacer.wait(); }
        { CPU_SCOPE("reflex"); sl_frame_begin(); }   // Streamline frame token, Reflex sleep, simulation-start marker
        anti_lag_mark(false);   // AMD Anti-Lag 2: input stage

        auto now = std::chrono::steady_clock::now();
        frame_clock_s_ = glfwGetTime();        // (the moment this frame's time step is measured to: what the network stamps and samples with)
        float frame_dt = std::chrono::duration<float>(now - last).count();
        // Hitch diagnostics: section timings, logged for any slow frame.
        auto hz_mark = [](std::chrono::steady_clock::time_point& t) {
            auto n = std::chrono::steady_clock::now();
            float ms = std::chrono::duration<float, std::milli>(n - t).count();
            t = n;
            return ms;
        };
        auto hz_t = now;
        float hz_ms[6] = {};
        const float hz_frame_ms = frame_dt * 1000.0f;
        if (static FILE* fms = std::getenv("VIBE_LOG_FRAME_MS") ? std::fopen(std::getenv("VIBE_LOG_FRAME_MS"), "w") : nullptr; fms)      // VIBE_LOG_FRAME_MS=<file>: every frame's number, wall time (ms) and the eye's height, a line each (a frame-time trace; use it with VIBE_TEST_REALTIME)
            std::fprintf(fms, "%llu %.3f %.1f\n", static_cast<unsigned long long>(frame_number_), double(hz_frame_ms), double(current_frame_view_.eye_pos.y)), std::fflush(fms);
        // (a hitch is a frame much longer than the ones around it - not every frame of a scene
        // that runs under 36 fps, which filled the log with thousands of these - and at most
        // two lines a second)
        static float hz_avg_ms = 16.0f;
        static uint64_t hz_last_frame = 0;
        const bool hz_is_hitch = hz_frame_ms > std::max(28.0f, 1.8f * hz_avg_ms) && frame_number_ > 30 &&
                                 frame_number_ - hz_last_frame > 30;
        hz_avg_ms = glm::mix(hz_avg_ms, std::min(hz_frame_ms, 200.0f), 0.03f);
        if (hz_is_hitch) hz_last_frame = frame_number_;
        if (hz_is_hitch)
            log::warnf("[hitch] frame %.1f ms | prev: update %.1f, jets+fx %.1f, ui %.1f, fence %.1f, acquire %.1f, draw %.1f "
                       "(draw: tlas-wait %.1f, cpu-build %.1f, record+submit %.1f)",
                       hz_frame_ms, hitch_prev_[0], hitch_prev_[1], hitch_prev_[2], hitch_prev_[3],
                       hitch_prev_[4], hitch_prev_[5], hitch_draw_[0], hitch_draw_[1], hitch_draw_[2]);
        {
            // Rolling average of the draw() split (every ~5 s): how long the
            // CPU waits on the GPU vs builds / records while the GPU idles.
            static double acc[8] = {}; static int acc_n = 0;
            acc[0] += hitch_draw_[0]; acc[1] += hitch_draw_[1]; acc[2] += hitch_draw_[2]; acc[3] += hz_frame_ms;
            acc[4] += hitch_prev_[0]; acc[7] += hitch_prev_[1] + hitch_prev_[2];   // update / jets+fx+ui
            acc[5] += hitch_prev_[3];                                      // slot fence (frame N-2)
            acc[6] += hitch_prev_[4];                                      // acquire
            if (++acc_n >= 300) {
                log::infof("[cpu] avg frame %.2f ms | update %.2f, jets+fx+ui %.2f, slot-fence wait %.2f, acquire %.2f, "
                           "draw: pre-wait %.2f, cpu-build %.2f, record+submit %.2f",
                           acc[3] / acc_n, acc[4] / acc_n, acc[7] / acc_n, acc[5] / acc_n, acc[6] / acc_n,
                           acc[0] / acc_n, acc[1] / acc_n, acc[2] / acc_n);
                for (double& a : acc) a = 0.0;
                acc_n = 0;
            }
        }
        last = now;
        const float real_dt = std::min(frame_dt, 2.0f);
        if (frame_dt > 1.0f / 15.0f) frame_dt = 1.0f / 15.0f;
        if (frame_dt < 1e-6f)        frame_dt = 1.0f / 240.0f;
        // Headless captures (--frames N --screenshot) need bit-stable physics
        // and spawn timing across runs; wallclock-derived dt varies by ~30%
        // run-to-run depending on shader compile, GPU contention, etc. Pin
        // it to a fixed 60 Hz step so crate spawns + Jolt integration land
        // at the same place every time and SAD comparisons are meaningful.
        // (VIBE_TEST_REALTIME=1: the clock's time all the same - tests of what must be even in real
        //  time: the cars' motion, the network)
        static const bool kRealTime = std::getenv("VIBE_TEST_REALTIME") != nullptr;
        if ((opts_.max_frames > 0 || !opts_.screenshot_path.empty()) && !kRealTime) {
            frame_dt = 1.0f / 60.0f;
            // VIBE_SHOT_CLOCK=1: the clock that water, wind, clouds, lamps and effects read (glfwGetTime) goes by the fixed 60 Hz step as well -
            // a video capture, whose frames take long to write, then shows all of them at the game's own speed (tools/video/capture.sh)
            if (static const bool kShotClock = std::getenv("VIBE_SHOT_CLOCK") != nullptr; kShotClock) {      // VIBE_SHOT_CLOCK=1: the clock of water, wind, clouds, lamps (glfwGetTime) steps a 60th of a second a frame like the simulation - video captures at the game's own speed
                static double clk = glfwGetTime();
                clk += 1.0 / 60.0;
                glfwSetTime(clk);
                frame_clock_s_ = clk;
                if (frame_number_ % 300 == 0) log::infof("[shot clock] frame %llu: the clock at %.2f s, a 60th of a second a frame; the eye at (%.1f, %.1f, %.1f)", (unsigned long long)frame_number_, clk, double(player_.position.x), double(player_.position.y), double(player_.position.z));
            }
        } else if (state_ == State::Playing) {
            sim_debt_s_ += std::max(0.0f, real_dt - frame_dt);      // (see sim_debt_s_)
        }
        last_frame_dt_ = frame_dt;
        ema_fps_ = ema_fps_ == 0.0f
                   ? 1.0f / frame_dt
                   : (ema_fps_ * 0.9f + (1.0f / frame_dt) * 0.1f);

        // (how the controller is read: the player's state of the last frame - game/pad_map.h)
        const game::PadMode pad_mode = state_ != State::Playing ? game::PadMode::Menu : pilot_flying() ? game::PadMode::Pilot
                                     : jeep_driving() ? game::PadMode::Driver : jeep_ride_ >= 0 ? game::PadMode::Passenger : game::PadMode::Foot;
        InputFrame in; { CPU_SCOPE("up-input"); in = window_->consume_input(input_, pad_mode); }
        {   // zoomed in (aiming), the same hand movement turns the view less: the picture moves as much as ever
            const double zoom_k = double(std::tan(glm::radians(view_fov_deg_) * 0.5f) / std::tan(glm::radians(rt_.fov_vertical_deg()) * 0.5f));
            in.mouse_dx *= zoom_k;
            in.mouse_dy *= zoom_k;
            in.look_x *= float(zoom_k);
            in.look_y *= float(zoom_k);
        }
        // Typing into a text field (a preset name in the edit panel): the
        // keys belong to the text, not to movement / E / Q / R.
        if (imgui_initialized_ && ImGui::GetIO().WantTextInput) {
            const double mdx = in.mouse_dx, mdy = in.mouse_dy;
            in = InputFrame{};
            in.mouse_dx = mdx; in.mouse_dy = mdy;
        }
        // The menu is waiting for a key to bind (ui_menu.cpp): nothing reaches the game, and
        // the Esc that cancels it does not also close the menu.
        if (rebind_action_ >= 0) {
            in = InputFrame{};
            prev_menu_key_ = true;
        }
        in_flashlight_ = in.flashlight;
        in_using_pad_ = window_->using_gamepad();
        in_pad_connected_ = in.pad_connected;
        // F12 in-game capture: queue a numbered PPM in the working dir.
        // The render frame below picks it up and writes to disk.
        if (in.screenshot && pending_screenshot_path_.empty()) {
            // PNG in screenshots/, named by date and time (never overwrites).
            char buf[96];
            std::error_code ec;
            std::filesystem::create_directories("screenshots", ec);
            const std::time_t tt = std::time(nullptr);
            std::tm tmv{};
            localtime_s(&tmv, &tt);
            std::snprintf(buf, sizeof(buf), "screenshots/vibe_%04d-%02d-%02d_%02d-%02d-%02d_%02d.png",
                          tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec,
                          ingame_screenshot_counter_++ % 100);
            pending_screenshot_path_ = buf;
            log::infof("[screenshot] F12 queued %s", buf);
        }
        { CPU_SCOPE("up-test-input"); loop_test_input(in, frame_dt, autodemo, headless, now, demo_start); }
        talk_input(in, frame_dt);                                     // (people/talk.cpp: a talk takes the keys - the choices, the next line, Esc)
        { CPU_SCOPE("up-seat"); seat_input(in, frame_dt); }              // (player/seat.cpp: on a seat - the keys that get him up, the phases; the seat offered; the seats held for the players)
        story_input(in, frame_dt);                                    // (story/story.cpp: a story scene takes the keys - Esc / pad B skip it)
        { CPU_SCOPE("up-phys-stream"); phys_stream_tick(); }                // (world.cpp: the static world's cells where they are needed, before anything asks the physics)
        { CPU_SCOPE("up-jeep"); jeep_tick(in, frame_dt); }           // (jeep.cpp: the driver's controls, before the physics)
        minigame_drive(frame_dt);                                    // (places/race_game.cpp: a race car held on the grid, or driven by the crew)
        { CPU_SCOPE("up-pilot"); pilot_tick(in, frame_dt); }          // (pilot.cpp: an aircraft's controls - the stick, the throttle, the gear, the view)
        { CPU_SCOPE("up-keys"); loop_handle_keys(in, frame_dt); }

        { CPU_SCOPE("up-weapons"); loop_weapons_and_edit(in, frame_dt); }

        { CPU_SCOPE("up-simulate"); loop_simulate(in, frame_dt); }
        { CPU_SCOPE("up-jeep-after"); jeep_after_sim(frame_dt); }
        { CPU_SCOPE("up-minigame"); minigame_tick(frame_dt); }      // (the mini games: the race at the dirt track - places/race_game.cpp)
        { CPU_SCOPE("up-net"); jeep_net_send(frame_dt); }           // (multiplayer: the cars simulated here, as they are now)
        { CPU_SCOPE("up-pilot-net"); pilot_net_send(frame_dt); }          // (... and the aircraft flown here: pilot.cpp)

        { CPU_SCOPE("up-story"); story_tick(frame_dt); }            // (story/story.cpp: the scene's clock, actors, cues and camera - before the upkeep: the ear and the streaming follow its camera)
        { CPU_SCOPE("up-upkeep"); loop_upkeep(in, frame_dt); }
        { CPU_SCOPE("up-talk"); talk_tick(frame_dt); }              // (people/talk.cpp: the dialogue, the film camera, the person talked to)
        hz_ms[0] = hz_mark(hz_t);
        // Spacejet flyovers: advance active flights, spawn next wave.
        // The pause menu freezes the whole simulation (jets, bombs, AA,
        // particles, their sounds) like it already froze physics; the
        // ticks still run with dt = 0 so everything stays drawn.
        // (In a multiplayer session with others the world is shared and does not stop for one player's menu.)
        const bool world_runs = state_ == State::Playing || (net_ && !net_->players().empty());
        const float sim_dt = world_runs ? frame_dt : 0.0f;
        { CPU_SCOPE("audio-pause"); if (audio_) audio_->set_paused(!world_runs); }
        // Aircraft and bombs keep real time at any frame rate (several small
        // steps on a slow frame instead of slowing down): in multiplayer the
        // same airstrike must land at the same moment for everybody.
        {
            float rem = sim_dt;
            for (int n = 0; n < 8; ++n) {
                const float step = std::min(rem, 0.05f);
                { CPU_SCOPE("jets"); tick_spacejet(step); }
                { CPU_SCOPE("fx"); tick_fx(step); }
                rem -= step;
                if (rem <= 1e-5f) break;
            }
        }
        { CPU_SCOPE("pilot-after"); pilot_after(frame_dt); }             // (pilot.cpp: the view from the aircraft as it is after this frame's steps, the cockpit placed)
        { CPU_SCOPE("water-fx"); tick_water_fx(sim_dt); }
        { CPU_SCOPE("aa"); tick_aa(sim_dt); }
        { CPU_SCOPE("globe"); globe_update(); }
        { CPU_SCOPE("rocket"); tick_rocket(sim_dt); }
        { CPU_SCOPE("autosave"); maybe_autosave_settings(frame_dt); }
        hz_ms[1] = hz_mark(hz_t);

        // ImGui frame begins regardless; we just don't fill it when playing.
        if (imgui_initialized_) {
            CPU_SCOPE("imgui");
            // The menu by controller (D-pad / stick to move, A to press, B back): only while
            // the menu is open - in play the HUD's windows must never take the buttons.
            if (state_ != State::Playing && in_pad_connected_ && rebind_action_ < 0)
                ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
            else
                ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
            { CPU_SCOPE("+ui-new"); ImGui_ImplVulkan_NewFrame(); ImGui_ImplGlfw_NewFrame(); ImGui::NewFrame(); }
            { CPU_SCOPE("+ui-hud"); build_hud_ui(); }      // (the "+ui-*" scopes: which part of the UI a long `imgui` is - 2026-12-08)
            { CPU_SCOPE("+ui-mp"); mp_hud(); }
            { CPU_SCOPE("+ui-jeep"); jeep_hud(); }
            { CPU_SCOPE("+ui-minigame"); minigame_hud(); }                    // (a mini game's label, lights, places and results: places/race_game.cpp)
            { CPU_SCOPE("+ui-talk"); talk_hud(); }                        // (people/talk.cpp: the [E] TALK prompt; in a talk the letterbox, subtitles, choices)
            { CPU_SCOPE("+ui-story"); story_hud(); }                      // (story/story.cpp: a scene's letterbox, fades, title cards)
            world_sound_hud();                 // (F9: the list of the world's sounds)
            { CPU_SCOPE("+ui-pilot"); pilot_hud(); }                       // (an aircraft's HUD, or the prompt at one: pilot.cpp)
            { CPU_SCOPE("+ui-sites"); site_labels_hud(); }                 // the sites' names, from high up (sites.cpp)
            anim_debug_overlay();
            animlab_overlay();                 // (the animation lab's numbers and keys: player/animlab.cpp)
            nav_debug_draw();                  // (VIBE_NAV_DEBUG: the navmesh, paths, cover, obstacles - people/nav_glue.cpp)
            // First start after a shader or driver change: what is compiling, how far, how long
            // (loader_screen.cpp; from the background build queue, vk_pipelines.cpp).
            draw_compile_notice();
            hot::draw_notice();          // (engine/shader_hot.h: VIBE_HOT=1 - what was reloaded, or the compile error)
            loader_fade_draw_();               // (the loading screen fading away over the first frames: loader_screen.cpp)
            { CPU_SCOPE("+ui-map"); build_map_ui(); }                    // the full map on M (ui/ui_map.cpp; over the HUD, under the menu and its fade)
            { CPU_SCOPE("+ui-menu"); build_menu_ui(); }
            // VIBE_TEST_SCALE_UI="300:0.72,600:0.5": the render scale changed at those frames from
            // here, where the menu changes it (in the middle of a frame: the targets
            // are re-allocated at the next frame, settings.cpp - rebuilt on the spot, as before 2026-11-23, the device was lost).
            {
                static const char* seq = std::getenv("VIBE_TEST_SCALE_UI");
                for (const char* p = seq; p && *p; ) {
                    int fr = 0; float sc = 0.0f;
                    if (std::sscanf(p, "%d:%f", &fr, &sc) == 2 && uint64_t(fr) == uint64_t(frame_number_)) {
                        rt_.render_scale = sc;
                        apply_render_scale();
                        in_frame_ = true;
                    }
                    while (*p && *p != ',') ++p;
                    if (*p == ',') ++p;
                }
            }
            { CPU_SCOPE("+ui-render"); ImGui::Render(); }
        }

        // Frame body wrapped in a try/catch so any vk_check throw from a
        // sync/submit call is caught HERE — at the throw site's stack frame,
        // before the runtime_error's heap message can be invalidated by
        // unwinding through the engine's deeper destructors. We log the type
        // and break the loop; shutdown() then sees device_lost_ and skips the
        // vkDeviceWaitIdle that would otherwise stall on the dead GPU.
        {
            // SwapChain-proxy teardown gate — runs BEFORE acquire so we
            // don't leak a swapchain semaphore. When the user toggles
            // FSR off (or FG turns off), the SDK's proxied present
            // doesn't gracefully pass-through — symptom is world
            // geometry stops reaching the screen, only sky-clear
            // survives. Tear the proxy down + rebuild plain swapchain
            // here, then `continue` the loop without touching the
            // half-prepared frame state.
            {
                CPU_SCOPE("swapchain-gate");
                // VIBE_TEST_FG_TEARDOWN="<off_frame>[:<on_frame>]": the frame-generation switch
                // turned off at that frame as the menu does (full proxy teardown to a plain
                // swapchain), and on again at on_frame (proxy created again).
                {
                    static const char* td = std::getenv("VIBE_TEST_FG_TEARDOWN");
                    static int td_off = -1, td_on = -1;
                    static bool parsed = false;
                    if (td && !parsed) { parsed = true; std::sscanf(td, "%d:%d", &td_off, &td_on); }
                    if (td && td_off >= 0 && uint64_t(td_off) == uint64_t(frame_number_) && rt_.fg_enabled) {
                        log::infof("[fsr3 test] frame %d: frame generation switched off (full teardown)", td_off);
                        rt_.fg_enabled = false;
                    }
                    if (td && td_on >= 0 && uint64_t(td_on) == uint64_t(frame_number_) && !rt_.fg_enabled) {
                        log::infof("[fsr3 test] frame %d: frame generation switched on again", td_on);
                        rt_.fg_enabled = true;
                    }
                }
                // The proxy swapchain is wanted while FSR 3 + the frame-generation switch are on.
                // NOT tied to the frame-time auto-off (fg_runtime_disabled_): that only switches
                // generation off in the FG configure call and keeps the proxy (frame.cpp).
                const bool proxy_wanted = rt_.fsr2_enabled && rt_.fg_enabled &&
                                          !fsr3_->fg_fatal && rt_.fsr_backend == 1;
                const bool fg_should_run = proxy_wanted && !fg_runtime_disabled_;
                // A plain swapchain build after a teardown failed earlier: try again (the surface
                // may still have been held for a moment), give up only after the deadline.
                static double plain_retry_at = 0.0;          // (one try every 0.1 s, not one a loop pass)
                if (fsr3_->plain_rebuild_pending && glfwGetTime() < plain_retry_at) continue;
                if (fsr3_->plain_rebuild_pending) {
                    plain_retry_at = glfwGetTime() + 0.1;
                    try {
                        init_swapchain();
                        fsr3_->plain_rebuild_pending = false;
                        log::info("[fsr3 sc] plain swapchain rebuilt on retry");
                    } catch (const std::exception& e) {
                        if (glfwGetTime() > fsr3_->plain_rebuild_deadline) {
                            log::errorf("[fsr3 sc] plain swapchain still cannot be built: %s", e.what());
                            throw;
                        }
                    }
                    continue;
                }
                if (!proxy_wanted && fsr3_->swapchain_active) {
                    // Full teardown, in the order the SDK documents: generation off, FG context
                    // destroyed, swapchain context destroyed, then the proxy swapchain itself
                    // (pOutDestroySwapchainFFXAPI - waits for its presents, stops its presenter
                    // thread, destroys the real swapchain and so frees the surface), queue idle,
                    // and only then a plain swapchain.
                    log::info("[fsr3 sc] FG/FSR turned off — tearing proxy down + restoring plain swapchain");
                    vkDeviceWaitIdle(device_);
                    destroy_fsr3_fg();
                    destroy_fsr3_swapchain();
                    release_swapchain_views();
                    try {
                        init_swapchain();
                    } catch (const std::exception& e) {
                        log::warnf("[fsr3 sc] plain swapchain after teardown failed (%s) - retrying", e.what());
                        fsr3_->plain_rebuild_pending  = true;
                        fsr3_->plain_rebuild_deadline = glfwGetTime() + 10.0;
                    }
                    continue;   // re-enter loop with fresh swapchain
                }
                // Deferred from draw(): create the FG SwapChain proxy between
                // frames (it replaces the swapchain the frame would use).
                if (fsr3_->swapchain_init_pending) {
                    fsr3_->swapchain_init_pending = false;
                    if (fg_should_run && !fsr3_->swapchain_active && !fsr3_->swapchain_fatal) {
                        vkDeviceWaitIdle(device_);
                        init_fsr3_swapchain();
                        continue;
                    }
                }
            }
            hz_ms[2] = hz_mark(hz_t);
            sl_marker(1);   // PCL simulation end
            auto& frame = current_frame();
            {   // (the wait for the GPU to finish the frame that used this slot two frames ago: long
                //  when the GPU was handed more than a frame's work - uploads, BLAS builds, a compile)
                CPU_SCOPE("fence-wait");
                VIBE_VK_CHECK(vkWaitForFences(device_, 1, &frame.render_fence,
                                               VK_TRUE, UINT64_MAX),
                               "vkWaitForFences");
            }
            hz_ms[3] = hz_mark(hz_t);
            // GPU watchdog: this slot's previous-iteration GPU work is
            // now finished (we just waited on its fence) so its
            // timestamps are safe to read non-blocking. Internally
            // logs a WARN at >1500 ms (Windows TDR is ~2 s).
            { CPU_SCOPE("gpu-times");
            read_gpu_timestamps_for_slot(frame_number_ % kFrameOverlap);
            prof_read_slot(frame_number_ % kFrameOverlap); }

            uint32_t img_index = 0;
            VkResult acq;
            { CPU_SCOPE("acquire");
            acq = acquire_next_image(kAcquireTimeoutNs,
                                              frame.swapchain_semaphore,
                                              VK_NULL_HANDLE, &img_index); }
            if (acq == VK_ERROR_OUT_OF_DATE_KHR) { resize_requested_ = true; continue; }
            // (no image in time - the display off, the screen locked, a present held by the driver - or the
            //  frame-generation proxy saying "too far ahead": this pass is skipped, the loop goes on with the
            //  window's events. It waited without a limit before: the game stood in the driver for good.)
            if (swapchain_busy(acq, "acquire")) continue;
            if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
                VIBE_VK_CHECK(acq, "vkAcquireNextImageKHR");
            }

            VIBE_VK_CHECK(vkResetFences(device_, 1, &frame.render_fence),
                           "vkResetFences");
            VIBE_VK_CHECK(vkResetCommandBuffer(frame.command_buffer, 0),
                           "vkResetCommandBuffer");

            hz_ms[4] = hz_mark(hz_t);
            draw(img_index);
            hz_ms[5] = hz_mark(hz_t);
            for (int k = 0; k < 6; ++k) hitch_prev_[k] = hz_ms[k];

            ++frame_number_;
            gpu_map_frame(frame_number_);
            { static const long long gm_at = [] { const char* e = std::getenv("VIBE_TEST_GPU_MAP"); return e ? std::atoll(e) : -1ll; }();      // VIBE_TEST_GPU_MAP=<frame>: the fault dump's address lookup tried on a live and a destroyed buffer (mem_log.cpp)
              if (gm_at >= 0 && frame_number_ == uint64_t(gm_at)) gpu_map_selftest(); }
            cpuprof::end_frame();
            CPU_SCOPE("loop-tail");       // (what follows belongs to the next frame's time: logs, the quality steps)
            { static const char* af = std::getenv("VIBE_TEST_ANIM_FROM");      // VIBE_TEST_ANIM_FROM=<seconds>: the animation clock reads that at the first game frame and runs on (a long play's water, wind and clouds without playing an hour)
              static const double from = af ? std::atof(af) - glfwGetTime() : 0.0;
              anim_time_ = static_cast<float>(std::fmod(glfwGetTime() + from, 3600.0)); }
            // VIBE_TEST_ANIM_TIME=<seconds>: the animation clock stands still at that time (water,
            // wind, clouds the same in every capture: pictures of two builds can be compared).
            { static const char* at = std::getenv("VIBE_TEST_ANIM_TIME"); if (at) anim_time_ = static_cast<float>(std::atof(at)); }
            {
                static bool first_logged = false;
                if (first_logged) {
                    // ("everything loaded": no streaming body running and no shader build waiting, for two seconds)
                    const vkpipe::CompileStatus cs = vkpipe::compile_status();
                    boot::settled(jobs::background_running() > 0 || cs.running > 0 || cs.done < cs.total);
                }
                if (!first_logged) {
                    first_logged = true;
                    boot::mark("first frame");
                    log::infof("[init] first game frame submitted %.0f ms after launch",
                               glfwGetTime() * 1000.0);
                    {   // video memory in use (all allocations of this process, per the driver)
                        VmaBudget bud[VK_MAX_MEMORY_HEAPS]{};
                        vmaGetHeapBudgets(allocator_, bud);
                        VkPhysicalDeviceMemoryProperties mp{};
                        vkGetPhysicalDeviceMemoryProperties(physical_device_, &mp);
                        double used = 0.0, budget = 0.0, ours = 0.0;
                        for (uint32_t h = 0; h < mp.memoryHeapCount; ++h) {
                            if (!(mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
                            used += double(bud[h].usage); budget += double(bud[h].budget); ours += double(bud[h].statistics.allocationBytes);
                        }
                        log::infof("[vram] %.0f MB in use by the game (%.0f MB in engine allocations) of %.0f MB available",
                                   used / 1048576.0, ours / 1048576.0, budget / 1048576.0);
                    }
                }
            }
            prof_sweep_tick();
            auto_scale_tick();
            // (the allocator re-reads the OS's video memory budget once a frame: the texture budget guard)
            vmaSetCurrentFrameIndex(allocator_, uint32_t(frame_number_));
            // VIBE_LOG_VRAM=<frame>: once at that frame, video memory by kind and the biggest allocations,
            // and the process's address space (mem_log.cpp `vram_report`; VIBE_LOG_VRAM_TOP=<n> rows).
            {
                static const long long vr_at = [] { const char* e = std::getenv("VIBE_LOG_VRAM"); return e ? std::atoll(e) : -1LL; }();
                if (vr_at >= 0 && frame_number_ == uint64_t(vr_at)) { vram_report(allocator_, "frame"); vram_report_targets(); }
            }
            // VIBE_LOG_MEM=1: every 600 frames, what the game holds - to see whether moving
            // about the world leaves anything behind (it must come back to where it was).
            // (VIBE_LOG_MEM=<n>, n >= 30: every n frames instead.)
            static const int lm_every = [] { const char* e = std::getenv("VIBE_LOG_MEM"); return !e ? 0 : (std::atoi(e) >= 30 ? std::atoi(e) : 600); }();
            if (lm_every > 0 && frame_number_ % uint64_t(lm_every) == 0) {
                VmaBudget bud[VK_MAX_MEMORY_HEAPS]{};
                vmaGetHeapBudgets(allocator_, bud);
                VkPhysicalDeviceMemoryProperties mp{};
                vkGetPhysicalDeviceMemoryProperties(physical_device_, &mp);
                double used = 0.0, ours = 0.0, host_used = 0.0, host_ours = 0.0; uint64_t allocs = 0, blocks = 0;
                for (uint32_t h = 0; h < mp.memoryHeapCount; ++h) {
                    if (!(mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) {
                        host_used += double(bud[h].usage); host_ours += double(bud[h].statistics.allocationBytes);
                        continue;
                    }
                    used += double(bud[h].usage); ours += double(bud[h].statistics.allocationBytes);
                    allocs += bud[h].statistics.allocationCount; blocks += bud[h].statistics.blockCount;
                }
                double ws = 0.0, pv = 0.0;
                process_memory_mb(ws, pv);
                log::infof("[mem] frame %llu at (%.0f, %.0f): vram %.0f MB (engine %.0f MB, %llu allocations in %llu blocks), host-visible system memory %.0f MB (engine %.0f MB), ram %.0f MB in use, %.0f MB committed | road stretches %zu, mesh parts %zu, boxes %zu, frame %.2f ms",
                           static_cast<unsigned long long>(frame_number_), double(player_.position.x), double(player_.position.z),
                           used / 1048576.0, ours / 1048576.0, static_cast<unsigned long long>(allocs), static_cast<unsigned long long>(blocks),
                           host_used / 1048576.0, host_ours / 1048576.0, ws, pv, hw_chunks_.size(), mesh_parts_now().size(), world_.aabbs.size() + wv_cols_.size(), double(frame_dt) * 1000.0);
            }
            // VIBE_SHOT_WAIT_FULL=1: a test copy's frame count and screenshot wait while the full
            // terrain shader is still compiling (the lite build is drawn meanwhile; how long that takes
            // depends on the machine's load, not on a number of frames).
            {
                static const bool wait_full = std::getenv("VIBE_SHOT_WAIT_FULL") != nullptr;
                if (wait_full && terrain_rm_build_[0].valid()) {
                    if (opts_.max_frames >= 0) ++opts_.max_frames;
                    ++opts_.screenshot_after_frames;
                }
            }
            if (opts_.max_frames >= 0 &&
                static_cast<int>(frame_number_) >= opts_.max_frames) {

                log::infof("max_frames reached (%d), exiting loop",
                           opts_.max_frames);
                break;
            }
            if (!opts_.screenshot_path.empty() && screenshot_taken_) {
                log::info("screenshot captured, exiting loop");
                break;
            }
        }       // (the frame body)
        } catch (const std::exception& e) {
            // typeid().name() is rdata-stored — safe even if e.what()'s heap
            // string has been freed by unwind.
            log::errorf("[run] frame aborted via std::exception (type=%s) — "
                        "marking device_lost and exiting loop",
                        typeid(e).name());
            log::errorf("[run] what: %s", e.what());       // (the exception object lives until the end of this handler)
            // Lost only if the device says so: an ordinary error (out of memory, a failed swapchain
            // build) used to count as lost too, and shutdown then skipped its wait and freed what
            // the frames still in flight were using.
            device_lost_ = device_ && vkDeviceWaitIdle(device_) == VK_ERROR_DEVICE_LOST;
            // The device handle is still valid here (spec allows
            // vkGetDeviceFaultInfoEXT after device-lost) — grab the GPU
            // fault info NOW, before shutdown tears the device down.
            dump_device_fault();
            break;
        }
    }
    // Skip the wait if we already know the device is dead — otherwise we
    // hang in vkDeviceWaitIdle for several seconds before shutdown can run.
    // The way out is watched: test copies of the game hung after their screenshot (no log line
    // after "exiting loop"), held their lock and blocked the next run. If closing takes more than
    // 45 s the watchdog logs the step it stands in (g_exit_stage) and ends the process.
    g_exit_stage.store("device wait idle (end of run)");
    // (Not while the terrain shader's background compile is being waited for - destroy_terrain_
    //  raymarch_pipeline: that is the warm-up a first start after a shader change needs, 1 - 3
    //  minutes, after which the pipeline cache is saved. That wait was what looked like a hang.)
    std::thread([] {
        int waited = 0; bool told = false;
        while (waited < 45) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            const char* st = g_exit_stage.load();
            if (std::strncmp(st, "destroy_terrain", 15) == 0) {      // (the terrain's, its water plane's and its bake's shaders compile on threads)
                if (!told) { told = true; log::info("[exit] waiting for the terrain shader's compile to finish (it is then saved in the pipeline cache)"); }
                continue;
            }
            ++waited;
        }
        log::errorf("[exit] still closing after 45 s, stuck in: %s - ending the process", g_exit_stage.load());
        log::close();
        std::fflush(nullptr);
        TerminateProcess(GetCurrentProcess(), 3);
    }).detach();
    if (device_ && !device_lost_) vkDeviceWaitIdle(device_);
    cpuprof::report_frame_times();      // (VIBE_LOG_FRAME_TIMES=1: the run's slow-frame counts)
    g_exit_stage.store("mp_shutdown");
    mp_shutdown();
    g_exit_stage.store("after run (main)");
}

void nav_shutdown();      // (people/nav_glue.cpp)

void VulkanEngine::shutdown() {
    if (!initialized_) return;
    lafan_prep::shutdown();           // (a LaFAN1 download or cook still running behind the game: stopped)
    vkpipe::cancel_queued_builds();   // (large shader builds still waiting their turn: not started)
    hot::quiesce();                   // (shader hot reload: its watcher stops, a rebuild under way is finished)
    g_exit_stage.store("destroy_terrain: waiting for the running shader builds");      // (the exit watchdog lets a stage named destroy_terrain take its time)
    vkpipe::wait_running_builds();
    // If run() flagged the device as lost, skip vkDeviceWaitIdle — waiting on
    // a hung GPU just stalls shutdown for seconds before returning DEVICE_LOST
    // anyway. Subsequent vkDestroy* calls accept a "device_lost" device.
    if (device_ && !device_lost_) vkDeviceWaitIdle(device_);
    as_check_idle();      // (VIBE_CHECK_TLAS: nothing is in flight now - helpers.cpp)
    log::infof("VulkanEngine::shutdown() (device_lost=%d)",
               device_lost_ ? 1 : 0);
    seat_destroy();

    // Each cleanup step is wrapped so a single failure can't propagate out
    // and abort the whole shutdown — leaving Vulkan / GLFW in a half-torn-
    // down state on the way to process exit. Any exception is logged
    // defensively (exception_ptr inspected via type_info — what() can be
    // unsafe if the exception's internal storage has already been freed by
    // an earlier unwinding step). Cleanup continues regardless.
    auto guarded = [](const char* label, auto&& fn) {
        try {
            g_exit_stage.store(label);
            fn();
        } catch (const std::exception& e) {
            // typeid().name() lives in rdata — safe to log even if the
            // exception's heap-allocated what() string is freed/poisoned
            // (we've seen 0xDD). e.what() itself is intentionally untouched.
            log::errorf("[shutdown] %s threw std::exception (type=%s)",
                        label, typeid(e).name());
        } catch (...) {
            log::errorf("[shutdown] %s threw non-std exception", label);
        }
    };

    guarded("save_settings",  [&]{ save_settings(); });
    guarded("nav_thread",     [&]{ nav_shutdown(); });   // (joined here, not when the statics go: people/nav_glue.cpp)
    // FSR2 owns Vulkan resources via its scratch + context — destroy
    // first so the device + descriptor pool tear-down below isn't
    // racing with the SDK's internal allocator.
    guarded("destroy_fsr2",   [&]{ destroy_fsr2(); });
    guarded("destroy_dlss",   [&]{ destroy_dlss(); });   // while the allocator still exists
    guarded("dlssg_hudless",  [&]{ dlssg_destroy_hudless(); });
    guarded("async_uploads",  [&]{ gpu_async_reap(device_, !device_lost_); });   // (staging and scratch of uploads not yet reaped: mesh.h)
    guarded("retired_buffers", [&]{
        for (auto& c : pending_craters_) { retire_buffer(c.stage, c.stage_alloc); retire_buffer(c.mask_stage, c.mask_alloc); }
        pending_craters_.clear();
        collect_retired_buffers(true);
    });
    guarded("destroy_rr_guides", [&]{ destroy_rr_guides(); });
    // Destroy SwapChain proxy first — it holds Vulkan resources tied
    // to the FG context's pacing state.
    guarded("destroy_fsr3_sc",[&]{ destroy_fsr3_swapchain(); });
    guarded("destroy_fsr3_fg",[&]{ destroy_fsr3_fg(); });
    guarded("destroy_fsr3",   [&]{ destroy_fsr3(); });
    guarded("destroy_restir", [&]{ destroy_restir(); });
    guarded("destroy_imgui",  [&]{ destroy_imgui(); });
    guarded("destroy_loader_bg", [&]{ destroy_loader_bg_(); });
    guarded("destroy_viewmodel", [&]{ destroy_viewmodel(); });
    guarded("destroy_spacejet",  [&]{ destroy_spacejet(); });
    guarded("destroy_fx",        [&]{ destroy_fx(); });
    // Reverse of init order: compose first (samples bloom + TAA history),
    // then bloom (samples scene), then TAA (owns linear_sampler_ + history).
    guarded("destroy_compose", [&]{ destroy_compose(); });
    guarded("destroy_bloom",   [&]{ destroy_bloom(); });
    guarded("destroy_taau",    [&]{ destroy_taau(); });
    // SVGF passes own pipelines + descriptors that reference
    // linear_sampler_ (owned by TAA) and the SVGF storage image views
    // (owned by init_svgf_targets). Tear them down BEFORE destroy_taa
    // (sampler) and destroy_svgf_targets (image views).
    guarded("destroy_svgf_passes", [&]{ destroy_svgf_passes(); });
    guarded("destroy_taa",     [&]{ destroy_taa(); });
    // Order: tear down the renderer's GPU dependencies on dynamic-prop world
    // matrices (TLAS instance buffer) BEFORE destroying the physics world that
    // owns those bodies. Otherwise the renderer's deferred destruction could
    // deref freed Jolt body data.
    guarded("destroy_veg",    [&]{ destroy_vegetation(); });
    guarded("destroy_aa",     [&]{ destroy_aa(); });
    guarded("destroy_rocket", [&]{ destroy_rocket(); });
    guarded("destroy_clutter_shadow", [&]{ destroy_clutter_shadow(); });
    guarded("destroy_sharks", [&]{ destroy_sharks(); });
    guarded("destroy_castle", [&]{ destroy_castle_meshes(); });
    guarded("destroy_rt",     [&]{ destroy_rt(); });
    guarded("physics_.reset", [&]{ physics_.reset(); });
    guarded("jobs::shutdown", [&]{ jobs::shutdown(); });
    guarded("destroy_ground_fx", [&]{ destroy_ground_fx(); });
    guarded("destroy_descriptors", [&]{ destroy_descriptors(); });
    guarded("destroy_upload_ring", [&]{ destroy_upload_ring(); });
    guarded("destroy_meshes", [&]{
        destroy_mesh(allocator_, cube_mesh_);
        destroy_mesh(allocator_, cylinder_mesh_);
    });
    guarded("destroy_gpu_query_pool", [&]{ destroy_gpu_query_pool(); });
    guarded("destroy_skybox", [&]{ destroy_skybox_resources(); });
    guarded("destroy_grass_mask_texture", [&]{ destroy_grass_mask_texture(); });
    guarded("destroy_terrain_aux_texture", [&]{ destroy_terrain_aux_texture(); });
    guarded("destroy_sun_horizon", [&]{ destroy_sun_horizon(); });
    guarded("destroy_cloud_shadow_map", [&]{ destroy_cloud_shadow_map(); });
    guarded("destroy_fog_wisp_texture",   [&]{ destroy_fog_wisp_texture(); });
    guarded("destroy_textures", [&]{ tex_stream_shutdown(); destroy_textures(); });
    guarded("destroy_grass_raymarch_pipeline", [&]{ destroy_grass_raymarch_pipeline(); });
    guarded("destroy_wm_cache", [&]{ destroy_wm_cache(); });
    guarded("destroy_grass_trail", [&]{ destroy_grass_trail(); });
    guarded("destroy_wind_fluid", [&]{ destroy_wind_fluid(); });
    guarded("destroy_water_sim", [&]{ destroy_water_sim(); });
    guarded("destroy_water_solver", [&]{ destroy_water_solver(); });
    guarded("destroy_gpu_particles", [&]{ destroy_gpu_particles(); });
    guarded("destroy_blood_fluid", [&]{ destroy_blood_fluid(); });
    guarded("destroy_water_grid", [&]{ destroy_water_grid(); });
    guarded("destroy_grass_pipeline", [&]{ destroy_grass_pipeline(); });
    guarded("destroy_scatter_pipeline", [&]{ destroy_scatter_pipeline(); });
    guarded("destroy_terrain_height_texture", [&]{ destroy_terrain_height_texture(); });
    guarded("destroy_vrs_attachment", [&]{ destroy_vrs_attachment(); });
    guarded("destroy_terrain_raymarch_lowres", [&]{ destroy_terrain_raymarch_lowres(); });
    guarded("destroy_shadow_lr", [&]{ destroy_shadow_lr(); });
    guarded("destroy_svgf_targets", [&]{ destroy_svgf_targets(); });
    guarded("destroy_terrain_raymarch_compose_pipeline", [&]{ destroy_terrain_raymarch_compose_pipeline(); });
    guarded("destroy_terrain_raymarch_pipeline", [&]{ destroy_terrain_raymarch_pipeline(); });
    guarded("destroy_terrain_patches", [&]{ destroy_terrain_patches(); });
    guarded("destroy_terrain_bake", [&]{ destroy_terrain_bake(); });
    guarded("destroy_ground_sun", [&]{ destroy_ground_sun(); });
    guarded("destroy_kit_atlas", [&]{ destroy_kit_atlas(); });
    guarded("story_atlas::destroy", [&]{ story_atlas::destroy(device_, allocator_); });
    guarded("destroy_regions", [&]{ destroy_regions(); });
    guarded("destroy_ground_shapes", [&]{ destroy_ground_shapes(); });
    guarded("destroy_terrain_water_pipeline", [&]{ destroy_terrain_water_pipeline(); });
    guarded("destroy_terrain_pipelines", [&]{ destroy_terrain_pipelines(); });
    guarded("destroy_sun_shadow_pipeline", [&]{ destroy_sun_shadow_pipeline(); });
    guarded("destroy_voxel", [&]{ destroy_voxel(); });
    guarded("destroy_deferred_lighting", [&]{ destroy_deferred_lighting(); });
    guarded("destroy_pipeline", [&]{ destroy_pipeline(); });
    guarded("destroy_grass", [&]{ destroy_grass(allocator_, grass_); });
    guarded("destroy_plant_gpu", [&]{ destroy_plant_gpu(); });
    guarded("destroy_scatter", [&]{ destroy_scatter(allocator_, scatter_); });
    guarded("stop_terrain_shadow_worker", [&]{ stop_terrain_shadow_worker(); });
    guarded("destroy_terrain_shadow_texture", [&]{ destroy_terrain_shadow_texture(); });
    guarded("destroy_sun_shadow_resources", [&]{ destroy_sun_shadow_resources(); });
    guarded("destroy_pipeline_cache", [&]{ destroy_pipeline_cache(); });
    // Everything of ours is saved and released. What is left - tearing down the
    // device, the instance and the upscaler SDK's plug-ins - took 7 seconds and
    // gives nothing back that the operating system does not reclaim at once:
    // leave now. (VIBE_FULL_SHUTDOWN=1 runs the complete teardown, for leak checks.)
    if (!std::getenv("VIBE_FULL_SHUTDOWN")) {
        log::info("Vibe shutdown (fast exit)");
        log::close();
        std::fflush(nullptr);
        TerminateProcess(GetCurrentProcess(), 0);
    }
    guarded("destroy_readback_buffer", [&]{ destroy_readback_buffer(); });

    guarded("destroy_frames", [&]{
        for (auto& f : frames_) {
            if (f.render_fence) vkDestroyFence(device_, f.render_fence, nullptr);
            if (f.swapchain_semaphore) vkDestroySemaphore(device_, f.swapchain_semaphore, nullptr);
            if (f.tlas_build_done) vkDestroySemaphore(device_, f.tlas_build_done, nullptr);
            if (f.command_pool) vkDestroyCommandPool(device_, f.command_pool, nullptr);
            if (f.compute_pool) vkDestroyCommandPool(device_, f.compute_pool, nullptr);
            f = {};
        }
    });

    guarded("destroy_depth_image", [&]{ destroy_depth_image(); });
    guarded("depth_copy_sampler", [&]{
        if (depth_copy_sampler_) vkDestroySampler(device_, depth_copy_sampler_, nullptr);
        depth_copy_sampler_ = VK_NULL_HANDLE;
    });
    guarded("destroy_swapchain",   [&]{ destroy_swapchain(); });

    guarded("mesh_parts_grave", [&]{ mesh_parts_grave_flush(); std::vector<CastleMeshGpu> none; destroy_mesh_parts(none); });      // (the given-back parts still waiting: castle_mesh.cpp)
    guarded("vmaDestroyAllocator", [&]{
        if (allocator_) vmaDestroyAllocator(allocator_);
        allocator_ = nullptr;
    });

    guarded("sl_shutdown", [&]{ sl_shutdown(); });   // Streamline: before the device
    guarded("destroy_surface_device_instance", [&]{
        if (surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
        if (device_) vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
        if (debug_messenger_) vkb::destroy_debug_utils_messenger(instance_, debug_messenger_);
        debug_messenger_ = VK_NULL_HANDLE;
        if (instance_) vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    });

    guarded("window.reset",   [&]{ window_.reset(); });
    initialized_ = false;
}

} // namespace vibe
