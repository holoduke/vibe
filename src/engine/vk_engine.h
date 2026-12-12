#pragma once

#include "engine/jobs.h"

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include "engine/frustum.h"
#include "engine/window.h"
#include "engine/mesh.h"
#include "engine/physics_world.h"
#include "engine/skybox.h"
#include "engine/terrain.h"
#include "engine/terrain_clod.h"
#include "engine/grass.h"
#include "engine/scatter.h"
#include "engine/road.h"
#include "engine/world_props.h"
#include "engine/veg_paint.h"
#include "engine/aa_vehicle.h"
#include "engine/rocket_sim.h"
#include "engine/globe.h"
#include "engine/site_store.h"
// (anim/character_animator.h is NOT included here since 2026-12-03: the animator's header changes daily, and 130
//  files include this one. The few files that pose characters include it themselves - forward declarations below.)
#include "engine/texture.h"   // for BackgroundDecodeHandle
#include "engine/vk_engine/settings_types.h"  // RtSettings / GameSettings
#include "game/level.h"
#include "engine/cam_shake.h"
#include "game/player.h"
#include "engine/net/net.h"   // LAN multiplayer session (plain data + Session)
#include "engine/cluster_lod.h"
#include "engine/flight_model.h" // the aircraft a player flies (vk_engine/pilot.cpp)
#include "engine/sound_occlusion.h" // what is between a sound and the ear (vk_engine/sound_env.cpp)
#include "npc/limits.h"         // (npc::kMaxViews. NOT npc/npc.h since 2026-12-03 - forward declarations below; the files that use the NPC world include it)

struct ImFont;      // Dear ImGui (HUD fonts)
namespace vibe::npc { class World; struct View; struct Obstacle; class VehicleSpace; class Works; class NavQuery; }
namespace vibe::game::story { struct Place; }    // (game/story_seq.h)
namespace vibe::anim { struct AnimationSet; class CharacterAnimator; struct CharacterAnimationInput; struct AnimTuning; struct WeaponDef; struct SeatExtras; }
namespace vibe::anim::limb { struct World; }
namespace vibe::paint { struct Item; }          // (engine/paint.h)

#include "engine/object_field.h"
#include <functional>
namespace vibe {
namespace garden { struct Spot; }      // (engine/garden.h)
namespace tricol { struct Mesh; }   // (game/tri_collision.h)
namespace join_state { struct Extra; }   // (engine/net/join_state.h)
enum class HudMode : int;          // (vk_engine/hud_mode.h)
struct HudSet;
struct PlayerSeat;                 // (vk_engine/state/player_seat.h)
struct GlobeChartRef { globe::Chart c; };

// Running totals of validation-layer warnings / errors observed during this
// process. Incremented (atomically — the validation layer is allowed to call
// the messenger callback from worker threads) by the debug_utils messenger
// in vk_engine.cpp; surfaced in the ImGui HUD so new validation regressions
// are visible during dev without grepping logs. Inline so all TUs see the
// same counter instance.
inline std::atomic<uint64_t> g_validation_warning_count{0};
inline std::atomic<uint64_t> g_validation_error_count{0};

class Window;

namespace voxel { class VoxelWorld; }

struct RunOptions {
    int max_frames = -1;
    std::string screenshot_path;
    int screenshot_after_frames = 5;
    // > 1: capture this many CONSECUTIVE frames (PATH.NN.ppm) — temporal
    // artifact diagnostic; lets a frame-diff show flicker that a single
    // still can't.
    int screenshot_burst = 1;
    // Auto-demo: if > 0, the engine forces cursor-capture + Playing state and
    // synthesises walk+turn+shoot input for this many wall-clock seconds, then
    // requests window close. Lets us reproduce shoot+hit gameplay crashes
    // deterministically without manual play.
    float autodemo_seconds = 0.0f;
    // --scene N: teleport the player to one of the deferred-renderer
    // reference scenes (1..7) and lock the camera there. Used to make
    // before/after PPM captures during the G-buffer migration
    // deterministic. 0 = no override.
    int scene = 0;
    // --deferred N: 1 = force deferred lighting pass active; 0 = forward.
    // -1 = leave whatever the default is.
    int deferred = -1;
};

struct FrameData {
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    VkSemaphore swapchain_semaphore = VK_NULL_HANDLE;
    VkFence render_fence = VK_NULL_HANDLE;
    // Async-compute queue: separate command pool/buffer + a binary semaphore
    // signaled when the per-frame TLAS rebuild completes. The graphics
    // submit waits on this before the fragment-shader stage so cube.frag's
    // ray queries see a built TLAS. Both pool and buffer are allocated from
    // the compute queue family (which may equal graphics_queue_family_ on
    // hardware without a dedicated async-compute family).
    VkCommandPool compute_pool = VK_NULL_HANDLE;
    VkCommandBuffer compute_buffer = VK_NULL_HANDLE;
    VkSemaphore tlas_build_done = VK_NULL_HANDLE;
};

constexpr uint32_t kFrameOverlap = 2;

class VulkanEngine {
public:
    VulkanEngine();
    ~VulkanEngine();

    VulkanEngine(const VulkanEngine&) = delete;
    VulkanEngine& operator=(const VulkanEngine&) = delete;

    void init();
    void run(const RunOptions& opts = {});
    void shutdown();

private:
    void init_vulkan();
    void init_swapchain();
    void destroy_swapchain();
    // Destroys the swapchain image views and the per-image render semaphores and forgets the
    // images (not the swapchain itself): before a rebuild or a hand-over to/from the FSR3 proxy.
    void release_swapchain_views();
    void recreate_swapchain();

    // Apply preset levels (0=Low, 1=Med, 2=High, 3=Ultra) to rt_.* fields.
    // Called from the UI when the user picks a preset. Marks rt_ dirty so
    // the autosave debounce re-saves to disk.
    void apply_quality_preset(int level);
    // Graphics quality rows (gfx_quality.cpp).
    struct GfxRow { const char* key; const char* label; const char* tip; void (*apply)(VulkanEngine&, int); };
    static const std::vector<GfxRow>& gfx_rows();
    void apply_gfx_row(int row, int level);
    void apply_gfx_all(int level);
    void gfx_test_hook();
    // "Shading test" (Graphics tab; VIBE_TEST_SHADE, VIBE_TEST_SIMPLE): measuring switches - one
    // part of the picture made plain or taken out, to see what it costs (gfx_quality.cpp).
    // Not saved; everything back at "full" brings the player's settings back.
    struct ShadeRow { const char* key; const char* label; const char* const* names; int levels; const char* help; };
    static constexpr int kShadeRows = 9;
    static const ShadeRow* shade_rows(int& count);
    void apply_shade_test();
    void set_simple_shading(bool on);       // everything plainest / everything full
    void shade_test_hook();
    int  shade_test_[kShadeRows] = { 3, 2, 1, 2, 2, 3, 1, 1, 1 };      // each row's level (the last = full)
    bool simple_shading_ = false;           // any row is below full: the settings in use are not the player's
    int  shade_rm_skip_ = 0;                // the terrain shader's sections the test leaves out (RMDBG bits)
    int  shade_flat_bits_ = 0;              // scene.rt_flags2.y: 2 objects, 4 grass, 8 ground - colour only
    void gfx_quality_ui();
    void auto_scale_tick();                     // settings 'hold frame rate': the render scale follows the load
    void prof_sweep_tick();                     // VIBE_PROF_SWEEP: a list of experiments in one run
    int  prof_rm_skip_ = 0;                     // the terrain shader's sections to leave out (the sweep)
    bool gfx_scale_changed_ = false, gfx_terrain_scale_changed_ = false;
    void apply_foliage_quality(int level);      // how much grows and how far it is drawn
    void apply_shadow_quality(int level);       // how many rays a shadow costs

    // Recompute render_extent_ from swapchain_extent_ × rt_.render_scale and
    // re-create scene_color / history / motion_vec / bloom / depth so the
    // pipeline picks up the new resolution. Cheap (no shaders rebuild).
    // Triggered by the Apply button in the resolution menu.
    void apply_render_scale();
    void init_depth_image();
    void destroy_depth_image();
    void init_commands();
    void init_sync();
    // GPU timestamp watchdog: writes TOP_OF_PIPE / BOTTOM_OF_PIPE
    // timestamps around the main render command buffer per frame slot
    // and reads back the previous-iteration result after the fence
    // wait. Logs a WARN when frame GPU time approaches Windows TDR
    // (~2 s) so we have actionable signal before the device-lost.
    void init_gpu_query_pool();
    void destroy_gpu_query_pool();
    // Called AFTER vkWaitForFences for the slot we're about to record
    // — the slot's GPU work has just finished, so its previous-frame
    // timestamps are now safe to read non-blocking.
    void read_gpu_timestamps_for_slot(uint32_t slot);

    // The loading screen (vk_engine/loader_screen.cpp; engine/loader.h is what the rest of the
    // engine calls; docs/ARCHITECTURE.md "The loading screen"). Drawn with ImGui - which is why
    // init_imgui() runs before the first loading frame - on the same FrameData ring as the game.
    // present_loader_frame: a frame now, `label` as the stage line's detail (nullptr: unchanged);
    // `progress` is no longer read (the bar is load_progress::Tracker's).
    void present_loader_frame(const char* label, float progress);
    void loader_frame_();              // one frame of the loading screen, now
    void loader_pump_();               // ... only when 1/60 s has passed since the last one
    void loader_begin_();              // the first frame can be drawn from here on
    void loader_finish_();             // start-up is over: the times are written, the fade into the game starts
    void loader_fade_draw_();          // in the game's ImGui frame: the screen fading away over the first frames
    void loader_upload_art_();         // the two pictures as textures (again when the swapchain's format changed)
    void ensure_loader_bg_loaded_();
    void destroy_loader_bg_();
    friend struct LoaderAccess;
    void init_readback_buffer();
    void destroy_readback_buffer();
    void init_pipeline();
    void destroy_pipeline();
    void init_world();
    // Lazy-build paths for the rasterised terrain mesh/chunks and the
    // 800k-blade grass buffer. init_world skips these when the matching
    // raymarch flag is on (saves hundreds of MB of VRAM). If the user
    // toggles the flag OFF at runtime, the per-frame settings tick calls
    // these to materialise the buffers on demand. Idempotent — no-op
    // when already built.
    void ensure_terrain_raster_built();
    void ensure_grass_raster_built();
    void init_imgui();
    void destroy_imgui();
    void build_menu_ui();
    // The pause menu (ui/ui_pause.cpp; its logic: game/menu_nav.h, game/travel_spots.h) and the settings window on its Settings page (ui/ui_menu.cpp).
    bool settings_window_ui(const float rect[4], float font_scale);
    void menu_keys(InputFrame& in, bool menu_edge, float dt);
    void menu_close();
    void game_restart();
    void menu_travel_tick(float dt);
    void menu_travel_move(int spot);
    void menu_travel_set_down(int spot);
    bool menu_travel_to(int spot);       // (from the map: refused with a line on screen at an aircraft's controls or while travelling)
    // The map (ui/ui_map.cpp; its rules: game/world_map.h): the minimap in the HUD, the full map on M.
    void map_keys(InputFrame& in, bool& menu_edge, float dt);
    void map_set_open(bool on);
    bool map_is_open() const;
    void build_map_ui();
    void draw_minimap();
    void map_destroy();
    // Aim assist on the controller (player/aim_assist.cpp; its rules: game/aim_assist.h).
    float     aim_assist_look_scale() const;
    void      aim_assist_tick(const InputFrame& in, float dt);
    glm::vec3 aim_assist_bend(glm::vec3 origin, glm::vec3 dir, bool rifle);
    bool      aim_assist_sight(glm::vec3 eye, glm::vec3 at, float radius, float* blocked_at = nullptr) const;
    void      aim_assist_hud();
    void reset_player();
    void init_descriptors();
    void destroy_descriptors();
    void init_rt();
    void destroy_rt();
    void update_scene_ubo();
    void light_port_fill(struct SceneUBO& d);   // the lighting ports' part of the scene block (light_port.cpp)
    void light_list_fill(struct SceneUBO& d);   // the light list for this frame (lights.cpp; state/lights.h)
    void people_caps_fill(struct SceneUBO& d);  // people's capsules for the light (people/people_caps.cpp; engine/people_caps.h)
    void light_list_gather(const struct SceneUBO& d, glm::vec3 eye);   // its cars' and launch site's lights (lights.cpp)
    void rebuild_tlas(VkCommandBuffer cmd);
    // Rebuild static_brush_instances_ / static_brush_materials_ from
    // world_.brushes for the current rt_.textures_enabled. Cheap; called only
    // on init and when textures-toggled.
    void bake_static_brushes();
    // Build the merged-static BLAS once per level. Concatenates every
    // world_.brush into a single world-space triangle soup, then runs an
    // AS-build over it with PREFER_FAST_TRACE. Called from init_rt() AFTER
    // init_world() has populated world_.brushes.
    void bake_merged_static_blas();
    // Build a BLAS over the terrain heightmap mesh. Called once per level
    // load. The terrain mesh itself is created in init_world().
    void bake_terrain_blas();
    // Depth-only pre-pass over the same brush + dyn-prop geometry that
    // render_world() draws — populates depth_image_ so the subsequent color
    // pass's depth_compare=LESS_OR_EQUAL early-rejects occluded fragments
    // before cube.frag's heavy inline-RT body runs. Particles, projectiles
    // and the viewmodel skip the prepass (sparse / screen-space).
    void render_world_depth_pass(VkCommandBuffer cmd);
    void build_hud_ui();
    void load_settings();
    // One-key peek that runs BEFORE init_world so the heightmap source
    // (FBM vs FastNoiseLite) can match what the user toggled last session.
    void preload_terrain_raymarch_flag();
    void save_settings() const;
    // Persisted-settings registry (settings.cpp): calls f(key, member&)
    // for every saved key. Self = VulkanEngine or const VulkanEngine.
    template <class Self, class F> static void visit_settings(Self& s, F&& f);
    // Diff rt_ against last-saved snapshot; debounce-save 500ms after the
    // last detected change so dragging a slider doesn't churn the disk.
    void maybe_autosave_settings(float frame_dt);
    void init_taa();
    void destroy_taa();
    void recreate_taa_targets();
    // Voxel buildings (Session A — visuals only). Builds a procedural
    // tower 100 m north of the castle origin, stores it as a brickmap
    // (16³ bricks of 0.1 m voxels), uploads brick atlas + shape directory
    // as SSBOs, and ray-marches it during the world MRT pass. See
    // src/engine/vk_engine/voxel.cpp + shaders/voxel.{vert,frag}.
    void init_voxel();
    void destroy_voxel();
    void update_voxel_camera_ubo();
    void render_voxels(VkCommandBuffer cmd);
    void init_bloom();
    void destroy_bloom();
    void recreate_bloom_targets();
    void init_compose();
    void destroy_compose();
    // Rewrite compose_desc_sets_[]'s image bindings (history, depth, sky,
    // bloom) so they point at the current views. Needed after a swapchain
    // resize destroys and recreates depth + history + bloom — without this,
    // compose samples freed image views.
    void rewrite_compose_image_bindings();
    void init_exposure();      // called from init_compose()
    void destroy_exposure();
    void dispatch_exposure(VkCommandBuffer cmd);
    void init_radiance_cache();
    void destroy_radiance_cache();
    void dispatch_radiance_cache(VkCommandBuffer cmd);
    void init_atmosphere();    // called from init_compose()
    void destroy_atmosphere();
    void dispatch_atmosphere(VkCommandBuffer cmd);   // per frame, before compose
    void init_clouds();
    void destroy_clouds();
    void dispatch_clouds(VkCommandBuffer cmd);
    // Cloud layer target = internal render resolution (capped at the old
    // fixed 1920x1080 pixel count). Called before command recording.
    void ensure_cloud_target();
    // (the state of this is private to its own files: vk_engine/state/clouds.h)
    struct CloudState;
    CloudState* cloud_ = nullptr;
    void init_fog();
    void destroy_fog();
    void dispatch_fog(VkCommandBuffer cmd);
    // NVIDIA DLSS via Streamline (dlss.cpp), manual hooking. Upscaler
    // backend 2 under the fsr2_enabled master toggle.
    void sl_init_early();          // before the Vulkan instance
    void sl_set_vulkan_info();     // after the device
    // DLSS Frame Generation + Reflex + PCL (dlss.cpp). sl_frame_begin gets
    // the frame's token (Reflex sleep, simulation-start marker); the other
    // markers bracket submit and present. FG needs all of them.
    void sl_frame_begin();
    void sl_marker(int pcl_marker);
    void sl_update_frame_gen(bool game_frame);
    void sl_setup_latency_and_fg(const void* adapter_info);
    // Pre-UI copy of the back buffer, tagged as DLSS-G's HUD-less colour so
    // the frame interpolation leaves the UI (FPS overlay, menus) alone.
    void dlssg_capture_hudless(VkCommandBuffer cmd, uint32_t img_index);
    void dlssg_destroy_hudless();
    VkImage       dlssg_hudless_image_ = VK_NULL_HANDLE;
    VmaAllocation dlssg_hudless_alloc_ = nullptr;
    VkImageView   dlssg_hudless_view_  = VK_NULL_HANDLE;
    VkExtent2D    dlssg_hudless_extent_{ 0, 0 };
    bool dlss_fg_active() const { return dlssg_loaded_ && dlssg_mode_on_; }
    void init_dlss();
    void destroy_dlss();
    void dispatch_dlss(VkCommandBuffer cmd);
    bool dlss_rr_active() const;                  // DLSS Ray Reconstruction replaces SR this frame
    void ensure_rr_guides();
    void dispatch_rr_guides(VkCommandBuffer cmd);
    void destroy_rr_guides();
    void destroy_rr_guide_images();
    VkFormat rr_guide_format(int i) const;
    void sl_shutdown();
    bool dlss_active() const;
    void ensure_dlss_bindings();
    uint64_t deferred_desc_sig_ = 0;   // deferred-lighting descriptor handles last written
    void run_bloom_chain(VkCommandBuffer cmd);
    void init_skybox();
    void destroy_skybox_resources();
    void init_textures();
    // Background-decode kick-off — called BEFORE init_world() so JPG
    // decodes overlap with the terrain mesh upload. Stashes the handle
    // in world_tex_decode_handle_; init_textures() picks it back up.
    void start_world_texture_decodes();
    // CPU-generate the 5 seamless tiling terrain materials (albedo+normal)
    // into texture-array slots 7-11. Called at the end of init_textures().
    void bake_terrain_materials();
    // Phase 1 AAA terrain: photogrammetry PBR sets over the procedural
    // bakes (assets/terrain_pbr). AO baked into albedo, displacement
    // packed into the normal alpha for the POM marcher.
    void load_terrain_pbr_overrides();
    void load_foliage_textures();
    void      leaf_prep_start();
    void      early_texture_prep();
    void destroy_textures();
    // Recreate texture_sampler_ with the FSR2 mip-bias if applicable.
    // Idempotent — bias resolves to 0 when fsr2 is off or render scale
    // == 1.0, producing the same sampler as init_textures.
    void update_texture_sampler_for_fsr2();
    void init_grass_mask_texture();
    // Terrain aux bake (AAA Phases 4/5): RG8 1024² — R = curvature
    // (0.5 flat), G = sky visibility (horizon AO). Binding 26.
    void init_terrain_aux_texture();
    void destroy_terrain_aux_texture();
    VkImage       terrain_aux_image_   = VK_NULL_HANDLE;
    VmaAllocation terrain_aux_alloc_   = nullptr;
    VkImageView   terrain_aux_view_    = VK_NULL_HANDLE;
    VkSampler     terrain_aux_sampler_ = VK_NULL_HANDLE;
    void destroy_grass_mask_texture();
    void init_fog_wisp_texture();
    void destroy_fog_wisp_texture();
    void init_pipeline_cache();
    void destroy_pipeline_cache();
    VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;

    void draw(uint32_t img_index);
    // draw() stages (frame.cpp), in frame order.
    void submit_tlas_build(FrameData& frame);
    void begin_frame_commands(FrameData& frame, uint32_t gpu_query_slot);
    void record_shadow_passes(FrameData& frame);
    void record_terrain_and_world(FrameData& frame);
    void record_lighting_and_upscale(FrameData& frame);
    void record_compose_and_ui(FrameData& frame, uint32_t img_index);
    void render_world(VkCommandBuffer cmd);
    void capture_screenshot(VkCommandBuffer cmd, VkImage src,
                            VkExtent2D extent, VkImageLayout pre_layout);
    void write_ppm(const std::string& path, uint32_t w, uint32_t h);

    FrameData& current_frame() { return frames_[frame_number_ % kFrameOverlap]; }

    // ---- Frames in flight (frame_upload.cpp) ------------------------------
    // Two frames overlap on the GPU: while frame N-1 still executes, the CPU
    // records frame N. Anything the CPU writes per frame must therefore not
    // be memory the in-flight frame reads:
    //   * small per-frame buffers (scene / TAA / TAAU / SVGF / voxel UBOs,
    //     TLAS materials + prev transforms) go through upload_ring_: the
    //     CPU writes a per-slot host staging copy, and flush_frame_uploads()
    //     copies everything into the real buffers at the start of the
    //     graphics command buffer (queue order + one barrier each side
    //     protect the previous frame's reads);
    //   * the TLAS instance input is double-buffered (instances_buffer_[]);
    //   * the TLAS itself is rebuilt on the compute queue only after the
    //     previous frame's graphics work finished (gfx_timeline_).
    struct UploadRing {
        VkBuffer      buf[kFrameOverlap]{};
        VmaAllocation alloc[kFrameOverlap]{};
        uint8_t*      map[kFrameOverlap]{};
        VkDeviceSize  capacity = 0;
        VkDeviceSize  used = 0;
        bool          open = false;     // between begin_frame_uploads and flush
        bool          in_frame = false; // begin_frame_uploads .. graphics submit
        struct Copy { VkBuffer dst; VkBufferCopy region; };
        std::vector<Copy> copies;
    } upload_ring_;
    void init_upload_ring();
    void destroy_upload_ring();
    void begin_frame_uploads();
    // Returns where to write `bytes` destined for dst[dst_offset..]. While
    // the ring is open that is staging memory (copied at flush); otherwise
    // (init, GPU idle) it is `dst_mapped + dst_offset` directly.
    void* upload_alloc(VkBuffer dst, VkDeviceSize dst_offset, VkDeviceSize bytes, void* dst_mapped);
    void  upload(VkBuffer dst, VkDeviceSize dst_offset, const void* src, VkDeviceSize bytes,
                 void* dst_mapped);
    void flush_frame_uploads(VkCommandBuffer cmd);
    // Per-pass UBOs whose contents are known at frame start (written before
    // the flush so no copy lands mid-frame).
    void write_pass_ubos();
    void write_svgf_ubos();
    void wait_gpu_frames_idle();   // all submitted graphics frames finished
    VkSemaphore gfx_timeline_ = VK_NULL_HANDLE;   // signaled by every graphics frame submit
    uint64_t    gfx_timeline_value_ = 0;          // last value signaled

    std::unique_ptr<Window> window_;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debug_messenger_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;

    VkQueue graphics_queue_ = VK_NULL_HANDLE;
    uint32_t graphics_queue_family_ = 0;

    // Async-compute queue used for the per-frame TLAS rebuild. On NVIDIA this
    // is typically a dedicated compute family, allowing the rebuild to run
    // concurrently with the graphics queue's work (the previous frame's
    // raster). On hardware without a separate compute family (e.g. mobile)
    // vk-bootstrap returns a queue from the graphics family — falls back to
    // simply using the graphics queue (no perf gain, no behavior change).
    VkQueue compute_queue_ = VK_NULL_HANDLE;
    uint32_t compute_queue_family_ = 0;
    bool compute_queue_distinct_ = false;  // true iff family != graphics_queue_family_

    VmaAllocator allocator_ = nullptr;

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchain_format_ = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR swapchain_colorspace_ = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    bool hdr_active_ = false;   // swapchain is A2B10G10R10 + HDR10 PQ
    VkExtent2D swapchain_extent_{};
    // Resolution at which the world / TAA / bloom passes render. Equals
    // swapchain_extent_ × rt_.render_scale (clamped to ≥ 1×1). Scene-color,
    // motion-vec, history, depth and bloom mip-0 are all sized off this.
    // Only the final compose pass targets swapchain_extent_; its linear
    // sampler reads `history_color` at render_extent_ to do the (up/down)
    // scale. Updated alongside swapchain_extent_ in recreate_swapchain().
    VkExtent2D render_extent_{};
    std::vector<VkImage> swapchain_images_;
    std::vector<VkImageView> swapchain_views_;
    std::vector<VkSemaphore> render_semaphores_;

    VkImage depth_image_ = VK_NULL_HANDLE;
    VkImageView depth_view_ = VK_NULL_HANDLE;
    VmaAllocation depth_alloc_ = nullptr;
    VkFormat depth_format_ = VK_FORMAT_D32_SFLOAT;
    // Copy of the depth PRE-PASS result, sampled (binding 27) by passes
    // that draw inside the colour pass and therefore cannot read the live
    // depth attachment — the grass raymarcher bounds its march with it.
    VkImage       depth_copy_image_ = VK_NULL_HANDLE;
    VkImageView   depth_copy_view_  = VK_NULL_HANDLE;
    VmaAllocation depth_copy_alloc_ = nullptr;
    VkSampler     depth_copy_sampler_ = VK_NULL_HANDLE;
    void write_depth_copy_binding();
    // Per static brush: bit (axis*2 + (positive side ? 1 : 0)) set when that
    // face is EXPOSED (not mostly covered by a touching/overlapping brush).
    // cube.frag only cuts brick relief into exposed faces, so seams between
    // adjacent wall brushes stay closed while outer corners get real depth.
    std::vector<int> brush_face_mask_;
    void compute_brush_face_masks();
    bool          depth_copy_layout_valid_ = false;   // false until first copy after (re)create

    std::array<FrameData, kFrameOverlap> frames_{};
    uint64_t frame_number_ = 0;
    bool prev_home_key_ = false;                     // H: back to the home spot (by the chapel, facing the castle)
    bool fly_mode_ = false, prev_fly_key_ = false;   // V: free flight, no collision
    bool shadow_rebake_request_ = false;                // menu: 'Recalculate shadows'
    // Seconds-based animation clock (wind, water, grass sway): advanced once
    // per frame from real time so animation speed is frame-rate independent
    // (was frame_number_ * 0.016 - 2.4x too fast at 144 fps). Wrapped hourly.
    float anim_time_ = 0.0f;

    VkBuffer readback_buffer_ = VK_NULL_HANDLE;
    VmaAllocation readback_alloc_ = nullptr;
    VkDeviceSize readback_size_ = 0;

    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkShaderModule vert_module_ = VK_NULL_HANDLE;
    VkShaderModule frag_module_ = VK_NULL_HANDLE;
    // G-buffer-only cube.frag variant (cube_gbuf.frag.spv) + the world /
    // terrain pipelines built from it. Bound instead of pipeline_ /
    // terrain_pipeline_ while deferred_owns_lighting() is true.
    VkShaderModule frag_gbuf_module_ = VK_NULL_HANDLE;
    VkShaderModule frag_gbuf_terrain_module_ = VK_NULL_HANDLE;   // cube_gbuf_terrain (VIBE_TERRAIN_ONLY)
    VkPipeline pipeline_gbuf_ = VK_NULL_HANDLE;
    VkPipeline terrain_gbuf_pipeline_ = VK_NULL_HANDLE;
    bool deferred_owns_lighting() const {
        return deferred_lighting_active_ && deferred_lighting_pipeline_ &&
               !rt_.svgf_enabled && !rt_.gi_restir_enabled;
    }
    VkPipeline world_pipeline() const {
        return (pipeline_gbuf_ && deferred_owns_lighting()) ? pipeline_gbuf_ : pipeline_;
    }
    // Depth-only pipeline used for the early-Z pre-pass; shares pipeline
    // layout + vertex shader with `pipeline_`.
    VkPipeline depth_pipeline_ = VK_NULL_HANDLE;
    // Half-rate sun-shadow producer pipeline (roadmap item #4, Phase 2).
    // Same pipeline_layout_ + cube.vert as the main color pass, but its
    // fragment shader (shadow_lr.frag) writes a single R8 occlusion value
    // per half-res pixel into shadow_lr_image_ via one RT shadow ray. The
    // bilateral-upsample consumer in cube.frag (Phase 3) replaces the
    // expensive inline PCSS trace for brush/dyn surfaces. Pass is skipped
    // entirely when rt_.half_rate_shadows is off.
    VkPipeline     shadow_lr_pipeline_    = VK_NULL_HANDLE;
    VkShaderModule shadow_lr_frag_module_ = VK_NULL_HANDLE;
    void init_shadow_lr_pipeline();
    void render_world_shadow_lr_pass(VkCommandBuffer cmd);
    // Quadtree CDLOD terrain pipelines. The same terrain.vert drives the
    // depth pre-pass and colour pass (identical gl_Position by
    // construction, so LESS_OR_EQUAL never rejects); terrain_shadow.vert
    // mirrors the height fetch for the sun shadow map.
    VkPipeline      terrain_pipeline_        = VK_NULL_HANDLE;
    VkPipeline      terrain_depth_pipeline_  = VK_NULL_HANDLE;
    VkPipeline      terrain_wire_pipeline_   = VK_NULL_HANDLE;
    VkPipeline      terrain_shadow_pipeline_ = VK_NULL_HANDLE;
    VkShaderModule  terrain_vert_module_     = VK_NULL_HANDLE;
    VkShaderModule  terrain_shadow_vert_module_ = VK_NULL_HANDLE;
    void init_terrain_pipelines();
    void destroy_terrain_pipelines();

    // Procedural FBM heightfield ray-marched terrain — selectable
    // alternate to the chunked rasterised path. Fullscreen triangle
    // (gl_VertexIndex 0..2) writes hit-point depth via gl_FragDepth so
    // it composites with rasterised cubes / castle / dyn-props.
    // Toggled by rt_.terrain_raymarch_enabled.
    VkPipeline      terrain_raymarch_pipeline_   = VK_NULL_HANDLE;
    VkPipeline      terrain_raymarch_summer_pipeline_ = VK_NULL_HANDLE;   // the same without winter code: bound while there is no snow
    VkShaderModule  terrain_raymarch_summer_module_ = VK_NULL_HANDLE;
    // The small "first start" build of the terrain shader (VIBE_LITE): drawn until the driver
    // has compiled the full one.
    VkShaderModule  terrain_raymarch_lite_module_ = VK_NULL_HANDLE;
    VkPipeline      terrain_raymarch_lite_pipeline_ = VK_NULL_HANDLE, terrain_raymarch_lite_lr_pipeline_ = VK_NULL_HANDLE;
    std::future<VkPipeline> terrain_water_build_;      // the water-plane shader (mesh terrain only): never waited for
    bool terrain_shaders_compiling() const { return terrain_rm_build_[0].valid(); }
    // Low-res variant: colour + motion only (the low-res pass has 2
    // attachments), no VRS (the VRS image is laid out for full res).
    VkPipeline      terrain_raymarch_lr_pipeline_ = VK_NULL_HANDLE;
    VkShaderModule  terrain_raymarch_vert_module_ = VK_NULL_HANDLE;
    VkShaderModule  terrain_raymarch_frag_module_ = VK_NULL_HANDLE;
    void init_terrain_raymarch_pipeline();
    // The terrain shaders are by far the largest: on a first start the graphics driver takes
    // a minute or more to compile each (after that they come from the pipeline cache). They
    // are compiled side by side on their own threads while the rest of the start-up goes on;
    // finish_terrain_raymarch_pipeline() collects them, keeping the loading screen alive.
    std::future<VkPipeline> terrain_rm_build_[3];
    // (mode 0: take what is ready, never wait - every frame, the game runs on the lite build
    // meanwhile; 1: wait for the main one; 2: wait for all - before they are destroyed.)
    void finish_terrain_raymarch_pipeline(int mode = 2);
    void destroy_terrain_raymarch_pipeline();
    void terrain_rm_request_variant(int i);              // (1 summer, 2 low-resolution: compiled when first wanted)
    void terrain_water_plane_request();                  // (the mesh terrain's water plane: compiled when first wanted)
    // The terrain's hit pass and water pass (vk_engine/terrain_water_pass.cpp): the hit pass finds
    // each pixel's surface and leaves it at binding 64; the ground builds (VIBE_GROUND) shade the
    // ground's pixels from it, the water pass the water's. lr = the low-resolution terrain pass.
    void init_terrain_water_pass();                      // (from init_terrain_raymarch_pipeline)
    void destroy_terrain_water_pass();
    void terrain_water_pass_prepare();                   // (per frame, before recording: the hit picture's size)
    bool terrain_water_pass_ready(bool lr);              // (hit and water pass built: the ground builds may be drawn)
    void render_terrain_hit(VkCommandBuffer cmd, bool lr);   // (a pass of its own, before the terrain's draw)
    void draw_terrain_water_pass(VkCommandBuffer cmd, bool lr);   // (inside the terrain's pass, after the ground)
    void terrain_rm_push(VkCommandBuffer cmd, bool lr);  // (world_render.cpp: the terrain passes' push constants)

    // Rasterised water plane (mesh-terrain mode). A real plane mesh at
    // the water level drawn in the main pass with the verbatim ocean
    // shading (water.frag = terrain_raymarch.frag) so the terrain↔water
    // silhouette is pixel-exact hardware depth — no compose, no analytic
    // depth, no edge gaps / seam lines. Replaces the fullscreen water-
    // only raymarch draw when the mesh terrain is active.
    VkPipeline      terrain_water_pipeline_   = VK_NULL_HANDLE;
    VkShaderModule  water_vert_module_        = VK_NULL_HANDLE;
    VkShaderModule  water_frag_module_        = VK_NULL_HANDLE;
    Mesh            water_plane_mesh_{};
    void init_terrain_water_pipeline();
    void destroy_terrain_water_pipeline();

    // (the state of this is private to its own files: vk_engine/state/terrain_raymarch.h)
    struct TerrainRaymarchState;
    TerrainRaymarchState* tr_ = nullptr;
    // The patch terrain: the visible ground from a rasterised mesh of instanced grid patches
    // instead of the march (vk_engine/terrain_patches.cpp; state: vk_engine/state/terrain_patches.h).
    struct TerrainPatchState;
    TerrainPatchState* tp_ = nullptr;
    void init_terrain_patches();
    void destroy_terrain_patches();
    void update_terrain_patches();                          // pick this frame's patches (before update_scene_ubo)
    void render_terrain_patch_depth(VkCommandBuffer cmd);   // their depth picture, in a pass of its own
    bool terrain_patches_on() const;                        // the setting is on and the renderer can run
    bool terrain_patches_active() const;                    // ... and this frame's ground comes from it
    // The baked ground texture: the ground's material kept in pictures round the camera
    // (vk_engine/terrain_bake.cpp; state: vk_engine/state/terrain_bake.h; shaders/terrain_rm_bake.glsl).
    struct TerrainBakeState;
    TerrainBakeState* tb_ = nullptr;
    void init_terrain_bake();
    void destroy_terrain_bake();
    void update_terrain_bake(VkCommandBuffer cmd);          // draw what is missing of the pictures (before the world pass)
    void terrain_bake_signature(const struct SceneUBO& d);  // hash what the material depends on (update_scene_ubo)
    void terrain_bake_invalidate();                         // the ground itself was changed
    void terrain_bake_redraw(float x0, float z0, float x1, float z1);   // ... inside this box only (chart x, z)
    // The ground's cached sun visibility: the still objects' sun shadow per texel of the far levels
    // of the ground's pictures (vk_engine/ground_sun.cpp; state: vk_engine/state/ground_sun.h;
    // shaders/ground_sun_cache.glsl). The terrain pass reads it beyond the soft-shadow band.
    struct GroundSunState;
    GroundSunState* gsun_ = nullptr;
    void init_ground_sun();
    void destroy_ground_sun();
    void init_kit_atlas();            // the launch site's equipment atlas at scene binding 68 (kit_atlas.cpp)
    void destroy_kit_atlas();
    void update_ground_sun(VkCommandBuffer cmd);            // what is missing or stale of it (after update_terrain_bake)
    // Regions: stored ground (height tiles) anywhere on the planet, streamed round the camera
    // (vk_engine/regions.cpp; state: vk_engine/state/regions.h; engine/region_tile.h, engine/sector.h;
    // docs/ARCHITECTURE.md "Regions").
    struct RegionState;
    RegionState* rg_ = nullptr;
    void init_ground_shapes();                              // the level's ground shapes by cell round the camera: scene binding 78 (vk_engine/terrain/ground_shapes.cpp)
    void destroy_ground_shapes();
    void record_ground_shapes_upload(VkCommandBuffer cmd, uint32_t fslot);
    void init_regions();                                    // the tiles' array texture and the shaders' table
    void destroy_regions();
    void regions_update();                                  // once a frame: what is in reach, read / free, the loaded set
    void record_region_uploads(VkCommandBuffer cmd, uint32_t slot);     // a read or edited tile -> its layer
    void regions_ground_changed(uint64_t tile);             // tell what stands on the ground under that tile (sector::Id::v)
    void regions_box_changed(float x0, float z0, float x1, float z1);   // ... the cheap part of it, inside a box
    const std::vector<float>& regions_home_heights(std::vector<float>& buf) const;     // home's heightmap + the tiles over it
    void regions_refresh_home();
    bool regions_edit_on() const;                           // the terrain brush works on region tiles
    void regions_brush_aim();
    bool regions_brush(float dt);
    void regions_stroke_end();
    bool regions_new_tile_here();
    void regions_stamp_here(int shape, float radius, float height);
    void regions_menu();
    bool terrain_bake_ready() const;                        // the terrain pass may read the pictures this frame
    float terrain_bake_t0() const;                          // ... and the distance their first level is made for
    float terrain_bake_read_t0() const;                     // ... as the terrain pass reads it (+4: no far levels)

    bool tr_march_prepass_on() const;
    void render_terrain_march_prepass(VkCommandBuffer cmd);
    void render_terrain_vrs_rate(VkCommandBuffer cmd);      // the ground's shading rate, from the march's distances
    float tr_vrs_near_m() const;                            // how far out the ground is shaded 2 x 2 this frame (0: nowhere)

    // --- Attachment-based Variable Rate Shading (VK_KHR_fragment_shading_rate) ---
    // Small R8_UINT image sized at (render_extent + tile - 1) / tile. Each
    // texel encodes the shading rate for an N×N pixel block of the
    // framebuffer via `(width_log2 << 2) | height_log2`: 0 = 1×1 (full),
    // 5 = 2×2 (quarter cost), 10 = 4×4 (1/16 cost). Populated once with a
    // center-fine / edge-coarse vignette so distant terrain (which is
    // already LOD'd in the FBM) pays one shader invocation per 4 or 16
    // pixels.
    //
    // Only applied to the LR raymarch render pass — the FBM-heavy
    // fullscreen tri. Compose pass + main world pass stay at native rate.
    bool            vrs_supported_      = false;
    VkExtent2D      vrs_texel_size_{};   // device-reported tile size
    VkExtent2D      vrs_extent_{};       // attachment image extent
    VkImage         vrs_image_          = VK_NULL_HANDLE;
    VmaAllocation   vrs_alloc_          = nullptr;
    VkImageView     vrs_view_           = VK_NULL_HANDLE;
    void init_vrs_attachment();
    void destroy_vrs_attachment();
    void recreate_vrs_attachment();

    // --- Half-rate sun-shadow pass (perf) ---------------------------
    // The expensive inline PCSS sun-shadow ray-query is traced at
    // render_extent_/2 into this R8 occlusion buffer, then bilateral-
    // upsampled in cube.frag (≈75% fewer shadow rays). Reuses the
    // linear tr_lr_sampler_. Gated by rt_.half_rate_shadows; when off
    // the pass is skipped and cube.frag traces inline as before.
    VkImage         shadow_lr_image_ = VK_NULL_HANDLE;
    VmaAllocation   shadow_lr_alloc_ = nullptr;
    VkImageView     shadow_lr_view_  = VK_NULL_HANDLE;
    VkExtent2D      shadow_lr_extent_{};
    void init_shadow_lr();
    void destroy_shadow_lr();
    void recreate_shadow_lr();

    // (the state of this is private to its own files: vk_engine/state/svgf.h)
    struct SvgfState;
    SvgfState* svgf_ = nullptr;
    void init_svgf_targets();
    void destroy_svgf_targets();
    void recreate_svgf_targets();



    void init_svgf_passes();
    void destroy_svgf_passes();
    void recreate_svgf_pass_targets();
    void render_svgf(VkCommandBuffer cmd, uint32_t frame_parity);


    void init_terrain_raymarch_lowres();
    void destroy_terrain_raymarch_lowres();
    // Recreate when render_extent_ or terrain_raymarch_scale changes.
    void recreate_terrain_raymarch_lowres();
    void init_terrain_raymarch_compose_pipeline();
    void destroy_terrain_raymarch_compose_pipeline();
    // Helper: returns true if the LR-upscale path should run this frame.
    bool tr_use_lowres() const;
    // Pass entry-points for the LR raymarch + the upscale composite.
    void render_terrain_raymarch_lr(VkCommandBuffer cmd);
    void render_terrain_raymarch_compose(VkCommandBuffer cmd, bool resolve = false);      // resolve: the temporal upscaler's pass (terrain_rm_resolve.frag)
    VkShaderModule depth_frag_module_ = VK_NULL_HANDLE;
    // Minimal vertex shader bound to the depth-prepass pipeline.
    // Replaces cube.vert in that pipeline so the prepass doesn't pay
    // the cost of model + prev_mvp matrix multiplies and 9 unused
    // varyings (cube_depth.frag is empty — no varyings consumed).
    VkShaderModule depth_vert_module_ = VK_NULL_HANDLE;

    Mesh cube_mesh_{};
    Mesh cylinder_mesh_{};
    Skybox skybox_{};
    // Procedural heightmap data — kept around so the streaming Phase 2
    // and the Phase 4 sculpt brush can read/edit it. Phase 1 only needs
    // it to compute the castle anchor and Jolt collision shape.
    struct TerrainData {
        int   dim = 0;
        float cell = 0.0f;
        float origin_x = 0.0f;
        float origin_z = 0.0f;
        std::vector<float> heights;
    };
    TerrainData terrain_data_{};

    // Bilinearly sample the terrain heightmap at world XZ. Returns 0 if
    // the heightmap isn't loaded or (x, z) is outside its grid. Used by
    // the player update to clamp the kinematic capsule to the ground —
    // Jolt's HeightFieldShape collides with crates/projectiles but the
    // player runs on a custom AABB-sliding path that doesn't query Jolt.
    float sample_terrain_height(float x, float z) const;
    uint32_t  terrain_rev_ = 0;        // counts every change of terrain_data_.heights (craters, sculpting, a load): what bakes from the heights asks it - sun_horizon.cpp

    // PBR-ish material textures. kTextureCount must match the size of the
    // sampler arrays in cube.frag. Slots 0-6 are file-loaded; 7-14 are the
    // terrain PBR materials (incl. proc grass, roof, road), 15 the leaf
    // atlas, 16 bark, 17 lamp timber, 18 the small-plant atlas.
    static constexpr int kFileTextureCount   = 7;
    static constexpr int kTexJeep            = 34;    // the jeep's paint, 35 its seat canvas (assets/jeep/tex)
    static constexpr int kTexScreens         = 36;    // what the pavilion's displays show: 8 pictures, 4 x 2 (assets/office/tex/screens.png)
    static constexpr int kTexStation         = 37;    // the service station's six surfaces, 37..42: brick, asphalt, checker tile, cladding, pavers, wall tile (assets/gasstation/tex)
    static constexpr int kTexBed             = 43;    // the water's bed, 43..46: river stones, silt, steep rock, growth (assets/terrain_pbr; albedo.a = roughness; shaders/water_bed.glsl)
    static constexpr int kTexGoods           = 47;    // the mart's goods: one atlas of every product's print (assets/shop/goods.png; tools/shop/make_goods.py, shop_goods.cpp)
    static constexpr int kTexInterior        = 48;    // room surfaces, 48..52: painted plaster, ceiling tiles, leather, painted metal, veneer (assets/airfield/tex; tools/airfield/make_interior_tex.py)
    static constexpr int kTexPeople          = 53;    // people (2026-12-07; tools/character/make_people.py, shaders/people.glsl): 53 albedo the faces (people_face.jpg), 53 normal their relief / roughness (people_face_n.jpg), 54 normal the atlas' normal maps (people_atlas_n.png)
    static constexpr int kTexMetaHuman       = 55;    // the MetaHuman identities (2026-12-08; tools/character/make_mh_people.py, assets/people_mh/ - git-ignored): 55 the man, 56 the woman - albedo the colour atlas (+ coverage), normal its normal xy, roughness, specular (shaders/people.glsl people_mh_surface)
    static constexpr int kTexMall            = 57;    // the shopping centre (2026-12-10, agent mall2; assets/places/mall/tex, tools/mall/make_mall_tex.py): 57 the concourse's polished black granite (tiles 1.2 m), 58 its atlas - menu boards, posters, screens, packaging, book spines, garment prints; 59 its BRAND atlas - the logos of the self-lit signs (2026-12-10, agent brand; tools/mall/make_brand_tex.py)
    static constexpr int kTerrainMatCount    = 53;    // +ProcGrass, Roof, Road, Leaf atlas, Bark
    static constexpr int kTextureCount       = kFileTextureCount +
                                               kTerrainMatCount;   // 20
    // Albedo/normal-array indices of the baked terrain materials.
    static constexpr int kTexRock  = kFileTextureCount + 0;  // 7
    static constexpr int kTexGrass = kFileTextureCount + 1;  // 8 (stylized PNG)
    static constexpr int kTexDirt  = kFileTextureCount + 2;  // 9
    static constexpr int kTexSand  = kFileTextureCount + 3;  // 10
    static constexpr int kTexSnow  = kFileTextureCount + 4;  // 11
    // 12: the OLD procedural grass texture. probe_grass overwrites
    // slot 8 with the stylized PNG, but this slot keeps the
    // procedurally-baked grass material intact -- cube.frag's splat
    // lerps between slot 12 (no grass blades here) and slot 8 (grass
    // blades grow here), gated by the grass eligibility mask.
    static constexpr int kTexProcGrass = kFileTextureCount + 5;  // 12
    // 13/14: ambientCG roof tiles (castle tower roofs) and cobblestone
    // paving (terrain road). Procedural placeholders, overridden by
    // load_terrain_pbr_overrides() from assets/terrain_pbr/.
    static constexpr int kTexRoof = kFileTextureCount + 6;  // 13
    static constexpr int kTexRoad = kFileTextureCount + 7;  // 14
    // 15: foliage atlas (RGBA, alpha = coverage; broadleaf twig left half,
    // conifer spray right half). 16: tree bark. assets/foliage/.
    static constexpr int kTexLeaf = kFileTextureCount + 8;  // 15
    static constexpr int kTexBark = kFileTextureCount + 9;  // 16
    static constexpr int kTexTimber = kFileTextureCount + 10;  // 17: weathered timber (lamp posts)
    static constexpr int kTexPlant  = kFileTextureCount + 11;  // 18: small-plant atlas (leaf | petal)
    static constexpr int kTexSoldier = kFileTextureCount + 12;  // 19: the player character's texture atlas
    static constexpr int kTexGlass   = kFileTextureCount + 14;  // 21: leaded stained glass (assets/church/stained_glass.png)
    static constexpr int kTexVegShade = kFileTextureCount + 15; // 22: how much vegetation stands over the ground (baked from the placed trees / bushes; world_textures.cpp)
    static constexpr int kTexGrave   = kFileTextureCount + 13;  // 20: old gravestone (assets/church/grave_stone.png)
    static constexpr int kTexHull     = kFileTextureCount + 16;  // 23: the rocket's stainless hull (assets/rocket/hull.png)
    static constexpr int kTexConcrete = kFileTextureCount + 17;  // 24: concrete slabs (assets/rocket/concrete.png)
    // 25..29: the pavilion's materials (assets/office/tex/*.png, 2K; world_textures.cpp): weathering
    // steel, oak boards, polished concrete, board-marked concrete, woven fabric.
    static constexpr int kTexOffice = kFileTextureCount + 18;   // 25: the first of the five
    // 30, 31: the highways' field round the camera (highway_field.cpp; engine/highway.h bake()).
    static constexpr int kTexRoadField = kFileTextureCount + 23;
    // 32, 33: the highway's surface - scanned asphalt and roadside gravel (assets/terrain_pbr).
    static constexpr int kTexAsphalt = kFileTextureCount + 25;
    static constexpr int kTexGravel  = kFileTextureCount + 26;
    struct TextureSlot {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation alloc = nullptr;
        VkImageView view = VK_NULL_HANDLE;
    };
    TextureSlot albedo_textures_[kTextureCount]{};
    TextureSlot normal_textures_[kTextureCount]{};
    // Texture streaming (vk_engine/tex_stream_gpu.cpp; the rule: engine/tex_stream.h): the packed textures in
    // these arrays keep only the mip levels somebody needs, under a budget of video memory.
    void tex_stream_opt_in();                       // before any texture is decoded: which start with their small levels only
    void tex_stream_register();                     // after the slots are filled, before the scene set is written
    void tex_stream_tick();                         // once a frame, in the frame's draw
    void tex_stream_shutdown();                     // before destroy_textures
    VkImageView tex_stream_tail_view(int albedo_slot) const;   // a view that stays while the slot's image is swapped (null: not streamed)
    // Async-decode handle owned for the brief window between
    // start_world_texture_decodes() (kicked off before init_world) and
    // init_textures() (which finishes the futures + uploads). Null at
    // all other times — VulkanEngine::init() is the only owner.
    BackgroundDecodeHandle world_tex_decode_handle_{};
    BackgroundDecodeHandle world_spom_decode_handle_{};
    // Height-map array for SPOM (parallax occlusion). Only the materials
    // that actually need parallax depth get a slot here; cube.frag picks
    // the right entry by albedo index. Order MUST match cube.frag's
    // height_idx_for_albedo() switch:
    //   [0] Bricks078         (albedo idx 1) — castle outer walls
    //   [1] PaintedBricks001  (albedo idx 4) — keep walls
    //   [2] Tiles130          (albedo idx 5) — courtyard floor
    //   [3] Tiles074          (albedo idx 6) — keep interior floor
    //   [4] rocky-rugged      (albedo idx 8 / kTexGrass) -- terrain grass
    //                           band material. Also sampled by
    //                           terrain_tess.tese for vertex displacement.
    // Bumped 5 -> 6: slot 5 holds the rocky-rugged height map so the
    // tess vertex displacement on the grass band can bump the actual
    // visible stones (slot 12 albedo is rocky-rugged) instead of the
    // grass height-map's high-freq noise (slot 4) where no stones are
    // visible. cube.frag's grass-band SPOM lerps between slot 4 (grass)
    // and slot 5 (rocky) by the grass mask.
    static constexpr int kSpomMaterialCount = 6;
    TextureSlot spom_height_textures_[kSpomMaterialCount]{};

    // Grass-density mask. R8 1024² covering 2048m world (≈2 m/texel).
    // Baked at level load: CPU runs the same presence × slope formula
    // both shaders previously evaluated per-pixel, packs the result
    // into a single value the shaders sample once. Replaces the
    // 9-cell noised() storm in grass_raymarch.frag::map() and the
    // duplicate computation in terrain_raymarch.frag::grassEligibility,
    // and is the texture the (forthcoming) drawn-mask editor will paint
    // into.
    TextureSlot grass_mask_{};
    static constexpr int kGrassMaskDim = 1024;
    // CPU mirror of the RG8 grass mask. Populated alongside the GPU
    // upload in init_grass_mask_texture so the GrassAdd/GrassRemove
    // brush can paint into it without rebaking the noise field.
    // `grass_mask_dirty_` triggers a re-upload at the safe point in
    // the next frame.
    std::vector<uint8_t> grass_mask_data_;
    bool grass_mask_dirty_ = false;
    bool grass_raster_attempted_ = false;   // ensure_grass_raster_built ran (even if 0 blades)
    void reupload_grass_mask();
    bool save_grass_mask();
    bool load_grass_mask();
    // (the state of this is private to its own files: vk_engine/state/fog.h)
    struct FogState;
    FogState* fog_ = nullptr;
    // Camera weather and heat (vk_engine/lens_fx.cpp; state: vk_engine/state/lens_fx.h): rain
    // on the lens, heat shimmer, and the block compose.frag reads them (and the moon) from.
    struct LensFxState;
    LensFxState* lens_fx_ = nullptr;
    void init_lens_fx();
    void destroy_lens_fx();
    void write_lens_fx_compose_bindings();     // compose bindings 12 - 14 (both sets)
    void dispatch_lens_fx(VkCommandBuffer cmd);   // per frame, before the sky fill / compose
    // Hot air for the shimmer: [2i] xyz centre, w radius (m); [2i+1] strength, rise (m/s),
    // height / width, pattern scale (1/m). Running cars' exhausts (jeep.cpp). Returns whether
    // the camera is in a car's cabin.
    bool jeep_heat_sources(std::vector<glm::vec4>& out, glm::vec3 eye) const;
    static constexpr int kFogWispDim = 256;
    VkSampler   texture_sampler_ = VK_NULL_HANDLE;
    // Texture index assigned to the four spawnable box variants (so dynamic
    // boxes pick from a wood/metal/painted/brick palette at spawn time).
    static constexpr int kBoxTextureChoices = 4;

    game::Level world_;
    // Per-static-brush model matrix cache. Built once in init_world from
    // (translate(b.center) * scale(b.size)). Static brushes never move,
    // so the depth pre-pass, color pass and sun-shadow pass all reuse
    // these instead of rebuilding ~190 matrices × 3 passes/frame.
    std::vector<glm::mat4> static_brush_models_;
    game::Player player_{};
    std::unique_ptr<PhysicsWorld> physics_;
    std::unique_ptr<class AudioEngine> audio_;
    // every sound that has a place in the world goes through this (engine/world_sound.h): made with audio_, gone before it
    std::unique_ptr<class WorldSound> world_sound_;

    struct DynamicProp {
        uint32_t body_id;
        // Cached PhysicsWorld::BodyHandle (Jolt BodyID's index+seq). All
        // per-frame read paths use this to skip the uint32_t→BodyID hash
        // lookup. 0 = invalid (lookup failed at spawn time).
        uint32_t jolt_handle = 0;
        glm::vec3 full_size;   // for rendering: scale of unit cube mesh
        glm::vec4 color;            // texture-tint
        glm::vec4 fallback_color;   // saturated color used when textures off
        int   tex_albedo = -1;
        int   tex_normal = -1;
        float uv_scale   = 1.0f;
        float buoy       = 1.6f;    // in water: its lift when all under, x its weight (1.6 a crate, timber; < 1 sinks; water_fx.cpp water_bodies_tick)
    };
    std::vector<DynamicProp> dyn_props_;

    // Castle gate — a two-panel hinged wooden door at the north entrance.
    // Each panel swings around a vertical axis at its outer edge. The
    // pair opens automatically when the player gets close and closes
    // again a few seconds after they step out of trigger range. Render
    // path is the same cube-pipeline push-constant draw the brushes use;
    // collision is a single AABB envelope that participates in
    // rebuild_tick_aabbs while the door is mostly closed.
    struct Door {
        glm::vec3 hinge_world;    // pivot point in world space
        glm::vec3 closed_offset;  // hinge → panel-centre vector when shut
        glm::vec3 half_size;      // panel half extents (x = width/2, y = height/2, z = thickness/2)
        float     open_angle;     // target angle when open (signed; rotation about world Y)
        float     angle;          // current angle, lerped each frame
    };
    std::vector<Door> doors_;
    // Seconds since the player was last inside the open-trigger radius.
    // Starts large so doors begin closed. Drives the auto-close timer.
    float door_far_time_ = 999.0f;
    void  init_doors();
    void  update_doors(float dt);
    void  draw_doors(VkCommandBuffer cmd, const glm::mat4& vp,
                     const glm::mat4& prev_vp);

    // Hyper-fast cylinder bullets. Jolt body uses LinearCast motion quality
    // (sweep-cast at the start of each step) so the projectile cannot tunnel
    // through dynamic boxes between physics ticks. Despawn on TTL.
    struct Projectile {
        uint32_t body_id;
        uint32_t jolt_handle = 0;  // cached BodyHandle, see DynamicProp
        float    radius;
        float    half_length;
        float    ttl;            // seconds remaining
        float    initial_speed;  // for impact-detection threshold
        glm::vec3 initial_dir;
        glm::vec3 spawn_origin{0.0f};  // muzzle position — for shot-distance falloff on voxel carves
        glm::vec4 color;
        glm::vec3 emissive;
        // Previous-frame world position — used by update_projectiles to
        // do a swept segment-vs-AABB test against the spacejets. At
        // 220 m/s bullet + ~130 m/s jet closure (~5.8 m per frame at
        // 60 fps) a point-in-AABB test can pass straight through a
        // ~5.5 m extent. The segment test catches those.
        // Sentinel: any-NaN means "first frame, no swept test yet".
        glm::vec3 prev_pos{ std::numeric_limits<float>::quiet_NaN() };
        // Tracer trail tail (VISUAL polyline point, not physics). Starts
        // at the viewmodel BARREL tip — the same anchor as the muzzle
        // flash — and converges smoothly onto the centerline flight path:
        // each frame's visual point is bullet_pos + trail_offset * decay,
        // where decay falls to 0 over the first ~12 m of flight. A hard
        // barrel->centerline join produced a visible corner in the line.
        glm::vec3 trail_prev{0.0f};
        glm::vec3 trail_offset{0.0f};  // barrel tip minus muzzle spawn
        bool      remote = false;      // another player's shot (multiplayer): looks only, no hit decisions
        bool      rifle = false;       // a bullet (the MR-7, an armed NPC's): a warm tracer, not the laser's magenta
        // THE LASER IS A STRAIGHT RAY (2026-12-01, combat.cpp): no body, no gravity, no flight time. Its way is
        // tested in steps along the aim line in the next update (the same tests as a bolt's), up to hs_end:
        // what the physics' ray (hs_stop 1) or a car (2: hs_car, a JeepState) stopped it at, else its range.
        // The beam is drawn once, beam_from (the muzzle when it fired) to where it stopped, fixed in the world.
        bool      hitscan = false;
        float     hs_end = 0.0f;
        int       hs_stop = 0;
        void*     hs_car = nullptr;
        glm::vec3 beam_from{0.0f};
    };
    std::vector<Projectile> projectiles_;
    void fire_projectile(glm::vec3 origin, glm::vec3 direction, bool rifle = false);   // rifle: a bullet, not a laser bolt
    void update_projectiles(float dt);
    // Bullet tracer afterimage. Every frame a projectile lives, the
    // segment it travelled is pushed here and fades over kTracerFade
    // seconds: bright/thick right behind the bullet, dimming and
    // thinning toward the tail. The HDR emissive feeds bloom (glow);
    // the fading ribbon along the flight path reads as motion blur.
    struct TracerSeg {
        glm::vec3 a{0.0f};
        glm::vec3 b{0.0f};
        float age = 0.0f;
        bool  beam = false;      // a laser shot's whole beam (fades over kBeamFade, not kTracerFade)
        bool  rifle = false;     // a bullet's tracer: warm, not magenta
    };
    static constexpr float  kBeamFade = 0.16f;
    std::vector<TracerSeg> tracer_segs_;
    // Short fade => short streak: 220 m/s x 0.07 s ~ 15 m comet that
    // visibly RACES with the bullet. The old 0.22 s left ~50 m of line
    // that read as a static fading beam.
    static constexpr float  kTracerFade = 0.07f;  // seconds to fade out
    static constexpr size_t kTracerMax  = 768;    // hard cap (rapid fire)
    void draw_tracers(VkCommandBuffer cmd, const glm::mat4& vp);
    static constexpr float kProjectileTtl     = 8.0f;   // ~1.7 km flight
    static constexpr float kProjectileSpeed   = 220.0f;   // m/s
    // Laser-beam dimensions. Thicker (4 cm radius) + much longer
    // (1.8 m total) than a regular tracer so the bloom-fed glow reads
    // as a continuous beam, and the persistent length stands in for
    // motion blur (the projectile moves ~220 m/s, would otherwise be
    // a single bright pixel per frame).
    static constexpr float kProjectileRad     = 0.04f;
    static constexpr float kProjectileHalf    = 0.90f;    // (= 1.8 m total)
    static constexpr float kRifleSpeedScale   = 1.6f;     // a rifle bullet flies this much faster than a laser bolt
    static constexpr float kRifleRps          = 11.0f;    // the rifle's rate of fire, held trigger (660 rounds a minute)
    // Aimed: brings the MR-7's red dot, at (0.162, -0.159) in the weapon frame, onto the crosshair.
    static constexpr glm::vec3 kRifleAdsShift{ -0.162f, 0.159f, -0.120f };
    static constexpr float kProjectileMass    = 10.0f;    // kg — really shoves
    static constexpr float kProjectileMinSpeed = 100.0f;  // despawn below this

    // Hit-effect sparks. Jolt sphere bodies for collision (so they bounce
    // realistically off every surface in the world), rendered as thin
    // velocity-stretched cylinders for the streak look. Color follows a
    // blackbody-style cooldown curve over the TTL.
    // Trail length: each particle costs (kSparkTrailLen-1) cylinder draw
    // calls per frame in draw_spark_trails. With kMaxParticles = 384 a length
    // of 8 = 2688 draw calls per frame — that's CPU-side command-buffer
    // work and was the dominant cost when shooting at a wall at high RPM.
    // 4 = 1152 draws → fps recovers most of the way to no-fire baseline.
    static constexpr int kSparkTrailLen = 4;
    struct Particle {
        uint32_t  body_id;
        uint32_t  jolt_handle = 0;  // cached BodyHandle, see DynamicProp
        float     ttl;
        float     ttl_max;
        float     vis_radius;    // visual cylinder radius
        float     vis_base_half; // visual cylinder half-length at zero speed
        // Cached world matrix from this frame's first physics query, valid
        // when valid_world is true. update_particles fills it; rebuild_tlas
        // and draw_spark_trails read it instead of re-locking Jolt.
        glm::mat4 world{1.0f};
        bool      valid_world = false;
        // Ring buffer of recent world-space positions, sampled at render rate.
        // Renderer draws cylinders between consecutive samples → real motion-
        // blur trails. trail_count grows up to kSparkTrailLen.
        glm::vec3 trail[kSparkTrailLen]{};
        int       trail_count = 0;
    };
    std::vector<Particle> particles_;
    void spawn_hit_particles(glm::vec3 pos, glm::vec3 reflect_dir,
                             glm::vec3 incoming_dir);
    void update_particles(float dt);
    void draw_spark_trails(VkCommandBuffer cmd, const glm::mat4& vp);
    // Renders shadow-map debug visuals when rt_.shadow_debug_overlay is on:
    // wireframe of the light ortho frustum, sun-direction line at the
    // player, and a circle at the bake/shadow-map cross-fade boundary.
    // Lines are drawn as thin emissive cylinders (re-uses cylinder mesh).
    void draw_shadow_debug(VkCommandBuffer cmd, const glm::mat4& vp);
    static constexpr int   kParticlesPerHit   = 14;
    static constexpr float kParticleTtl       = 0.6f;
    static constexpr float kParticleColRad    = 0.018f;  // collision sphere
    static constexpr float kParticleVisRad    = 0.008f;  // visual cylinder radius
    static constexpr float kParticleVisBase   = 0.025f;  // visual half-length @ 0 m/s
    static constexpr float kParticleStretch   = 0.06f;   // m of streak per (m/s)
    static constexpr float kParticleMaxStretchMul = 4.0f;
    static constexpr int   kMaxParticles      = 384;

    // Wall decals — small dark "scorch mark" quads placed at each bullet
    // impact, oriented along the surface normal. Capped FIFO; fade out
    // over kDecalTtl. Rendered via the existing brush pipeline (cube
    // mesh scaled flat) so no new pipeline is needed.
    struct Decal {
        // Position + normal in WORLD space if parent_body_id == 0
        // (impact on static brush). For dyn-body impacts pos/normal are
        // stored in the body's LOCAL space; render-time multiplies them
        // by the parent's current world matrix so the decal travels
        // with the moving crate.
        glm::vec3 pos;
        glm::vec3 normal;
        uint32_t  parent_body_id = 0;   // 0 = static / world-space
        uint32_t  parent_handle  = 0;   // cached BodyHandle for parent
        float     size;
        float     age = 0.0f;
        float     ttl;
    };
    std::vector<Decal> decals_;
    static constexpr int   kMaxDecals = 64;
    static constexpr float kDecalTtl  = 45.0f;
    void spawn_impact_decal(glm::vec3 hit_pos, glm::vec3 incoming_dir, const glm::vec3* surface_n = nullptr);
    void update_decals(float dt);
    void draw_decals(VkCommandBuffer cmd, const glm::mat4& vp, const glm::mat4& inv_vp);
    // Speed range / count are scaled by GameSettings::spark_scale at spawn.

    // Viewmodel: a "gun" rendered at a fixed offset from the camera. Two
    // paths:
    //   - assets/gun.glb (the laser, weapon 0) and assets/rifle.glb (weapon 2)
    //     are loaded once (props.cpp init_viewmodel) and drawn as meshes.
    //   - Without gun.glb, a procedural fallback is drawn from the existing
    //     cube + cylinder primitives (barrel, body, grip).
    struct ViewmodelPart {
        enum class Kind { Cube, Cylinder } kind;
        glm::mat4 local;        // local-to-camera offset matrix
        glm::vec4 color;
    };
    std::vector<ViewmodelPart> viewmodel_proc_parts_;
    void init_viewmodel();
    void destroy_viewmodel();
    void draw_viewmodel(VkCommandBuffer cmd, const glm::mat4& vp,
                        const glm::mat4& view_inv);

    // glTF-loaded viewmodel (optional). Each primitive becomes its own Mesh
    // (no separate BLAS — viewmodel is raster-only, so it doesn't cast world
    // shadows or contribute to GI; that's the conventional FPS look).
    struct ViewmodelMesh {
        Mesh mesh;
        glm::vec4 base_color = glm::vec4(0.6f, 0.6f, 0.65f, 1.0f);
        glm::vec3 emissive = glm::vec3(0.0f);       // glowing parts (from the glTF material)
        // A sight's lens (glTF material "Lens"): not drawn with the gun but as glass, after the
        // lighting (glass.cpp glass_lens). Its centre, axis and radius in the model's space.
        bool      lens = false;
        glm::vec3 lens_centre{0.0f}, lens_axis{1.0f, 0.0f, 0.0f};
        float     lens_radius = 0.0f;
        // A red-dot sight: a glowing part on the lens's axis behind it (sight_dot). When the lenses
        // are drawn after the upscaler that part is left out and the lens draws the dot itself,
        // sharp (glass.frag, reticle 2): the lens keeps the dot's size and light here.
        bool      sight_dot = false;
        float     dot_radius = 0.0f;                // (model units; 0: no dot)
        glm::vec3 dot_centre{0.0f}, dot_color{0.0f};
    };
    std::vector<ViewmodelMesh> viewmodel_gltf_;
    glm::mat4 viewmodel_root_offset_{ 1.0f };    // local-to-camera placement
    // The tip of the gun's top barrel in view space (from the model's own vertices: props.cpp).
    // Where the laser leaves the weapon and where the muzzle flash sits.
    glm::vec3 viewmodel_muzzle_{ 0.18f, -0.18f, -0.72f };
    // The rifle (weapon 2, assets/rifle.glb): the same, for the second gun.
    std::vector<ViewmodelMesh> rifle_gltf_;
    glm::mat4 rifle_root_offset_{ 1.0f };
    glm::vec3 rifle_muzzle_{ 0.18f, -0.18f, -0.72f };
    // Where each gun's fore-end is, measured from its model (props.cpp load_gun): the middle of its
    // underside where the support hand holds it, weapon frame. [0] the laser, [1] the rifle; w = 1 when measured.
    glm::vec4 gun_fore_[2]{};
    // The service pistol (2026-12-10, agent "kit"; assets/pistol.glb + pistol_lod1.glb, tools/weapons/make_pistol.py): what a
    // police officer on foot holds (npc.h Item::Pistol; npc_world.cpp). [0] near, [1] from the middle level of detail on.
    std::vector<ViewmodelMesh> pistol_gltf_[2];
    glm::mat4 pistol_root_offset_[2]{ glm::mat4(1.0f), glm::mat4(1.0f) };
    glm::vec3 pistol_muzzle_{ 0.165f, -0.224f, -0.36f };
    void held_pistol_def(anim::WeaponDef& w) const;      // the pistol in two hands, seen from outside (tps.cpp)
    const glm::vec3& held_muzzle(bool rifle) const { return rifle && !rifle_gltf_.empty() ? rifle_muzzle_ : viewmodel_muzzle_; }

    // Spacejet flyover system — glTF asset loaded once, rendered as
    // an instanced flock that periodically streams across the level.
    // No physics, no BLAS; raster-only. Each `SpacejetFlight` is a
    // straight-line path at constant velocity at high altitude over
    // the castle area. spacejet_spawn_timer_ counts down to the
    // next wave (1-5 jets in tight formation, random direction).
    struct SpacejetMesh {
        Mesh mesh;
        glm::vec4 base_color = glm::vec4(0.7f, 0.72f, 0.78f, 1.0f);
    };
    // Full 3D flight state, driven by the plane AI in props.cpp
    // (tick_spacejet): a behaviour state machine (ingress, orbit, bomb
    // run, loop, break turn, egress) on top of a pursuit-steering core
    // that turns the velocity toward a desired direction under a turn-
    // rate limit, banks into the turn (up = lateral accel + gravity) and
    // keeps terrain clearance. Wingmen fly formation slots on a leader.
    enum class JetMode : uint8_t {
        Ingress, Orbit, BombRun, Loop, Turn, Egress, Crash,
        Base,       // on the airfield's runway, taking off or coming in to land (airfield.cpp airfield_fly)
        Player,     // a flyable aircraft: parked, flown by a player, or another machine's (pilot.cpp)
        Taxi        // one of the aircraft that live on the ground and taxi to places (npc/taxi.h; taxi_world.cpp taxi_fly)
    };
    struct SpacejetFlight {
        glm::vec3 pos{};
        glm::vec3 fwd{0.0f, 0.0f, 1.0f};   // unit velocity direction
        glm::vec3 up{0.0f, 1.0f, 0.0f};    // unit, perpendicular to fwd
        float     speed   = 110.0f;
        float     scale   = 1.0f;
        float     t       = 0.0f;           // age (s)
        glm::vec3 prev_pos{};
        glm::vec3 prev_fwd{0.0f, 0.0f, 1.0f};
        glm::vec3 prev_up{0.0f, 1.0f, 0.0f};
        // AI
        JetMode   mode        = JetMode::Ingress;
        float     mode_t      = 0.0f;       // seconds in current mode
        int       sorties     = 0;          // maneuvers flown so far
        int       sortie_max  = 4;
        int       leader      = -1;         // index of leader (-1 = lead)
        uint32_t  id          = 0;          // stable id (leader linking)
        uint32_t  leader_id   = 0;
        glm::vec3 slot{0.0f};               // formation offset (leader frame)
        glm::vec3 target{0.0f};             // waypoint / bomb aim point
        float     orbit_dir   = 1.0f;       // +1 CCW, -1 CW
        float     orbit_r     = 400.0f;
        glm::vec2 orbit_c{0.0f};             // the orbit's middle (x, z): one of the patrol areas (props.cpp jet_zones)
        float     cruise_alt  = 140.0f;
        float     loop_rate   = 0.0f;       // rad/s pitch during a loop
        float     loop_done   = 0.0f;       // accumulated loop angle
        float     turn_g      = 0.0f;       // current lateral load (for vapour)
        bool      bomb_dropped = false;
        bool      strike = false;           // player-called airstrike: friendly, plain bomb, one run
        bool      strike_remote = false;    // ... called by another player (multiplayer): does not drive this player's tablet
        // Contrail: exhaust positions sampled every ~40 ms (newest last).
        struct TrailPt { glm::vec3 p; float t; float g; float smoke = 0.0f; };
        std::vector<TrailPt> trail;
        float     trail_acc = 0.0f;
        // Combat state: 3 hits to kill. hit_flash_t > 0 -> red tint.
        // destroying = shot down: the jet tumbles into the ground and
        // explodes on impact (mode Crash).
        int       hp           = 3;
        float     hit_flash_t  = 0.0f;
        bool      destroying   = false;
        float     destroy_t    = 0.0f;
        bool      dead         = false;     // remove next tick
        // Flyby sound (tick_jet_audio): tracked voice handle, cooldown
        // before the next pass may trigger, clip gain for this pass.
        uint32_t  snd_voice    = 0;
        float     snd_cool     = 0.0f;
        float     snd_vol      = 0.0f;
        float     snd_rate     = 1.0f;      // base playback rate of this pass
        int       snd_clip     = 0;
        bool      snd_peaked   = false;     // clip peak reached (logged once)
        int       aa_hits      = 0;         // anti-aircraft rounds taken
        // Crash: 0 spiral dive, 1 flat spin, 2 tumbling break-up, 3 burning
        // glide-in (picked when shot down). Ballistic velocity + tumble.
        int       crash_kind   = -1;
        glm::vec3 crash_vel{0.0f};
        glm::vec3 tumble_axis{1.0f, 0.0f, 0.0f};
        float     tumble_rate  = 0.0f;
        bool      broke_up     = false;
        // An aircraft based on the airfield (vk_engine/airfield.cpp): it takes off from and lands on
        // the runway there (mode Base: airfield_fly), and flies the patrol in between.
        bool      home_base    = false;
        int       base_phase   = -1;        // (airfield.cpp kPhase)
        float     base_s       = 0.0f;
        float     gear_up      = 0.0f;      // its landing gear: 0 down .. 1 up (airfield.cpp: drawn with the model)
        // The engine and the wheels (airfield.cpp airfield_jet_state, for every aircraft): throttle 0..1 and the
        // afterburner 0..1 (the exhaust: fx.cpp, airfield_jet_fx); per leg (nose, left, right) the wheels' turn
        // (rad) and rate (rad/s), the strut's compression (m) and its rate (spring-damper), the nose wheel's
        // steering (rad); whether it stands on its wheels; whether it is drawn as parts with shadows this frame.
        float     thr          = 0.75f;
        float     ab           = 0.0f;
        float     wheel_ang[3] = { 0.0f, 0.0f, 0.0f };
        float     wheel_w[3]   = { 0.0f, 0.0f, 0.0f };
        float     comp[3]      = { 0.0f, 0.0f, 0.0f };
        float     comp_v[3]    = { 0.0f, 0.0f, 0.0f };
        float     steer        = 0.0f;
        bool      on_wheels    = false;
        bool      as_parts     = false;
        float     prev_speed   = 0.0f;
        // A FLYABLE AIRCRAFT (vk_engine/pilot.cpp; mode Player): parked on its stand at the airfield, flown by
        // a player here, or another machine's (drawn from its states). `plane`: its number, the same on every
        // machine (the stand it was made on); `pilot` 0 nobody here, 1 this machine's player, 2 another's;
        // `owner` the machine that simulates it (0: none - it stands where it was made); `hidden`: not drawn
        // (the pilot's own aircraft, seen from the cockpit). fm / fc: the flight model's state and controls.
        bool      flyable      = false;
        int       plane        = -1;
        uint8_t   pilot        = 0;
        uint32_t  owner        = 0;
        double    net_heard    = 0.0;       // when its owner was last heard (s, the session's clock)
        bool      hidden       = false;
        flight::State    fm{};
        flight::Controls fc{};
        // AN AIRCRAFT THAT TAXIES (npc/taxi.h; vk_engine/taxi_world.cpp; mode Taxi): `taxi` its number in the sim (-1: not one).
        // What the sim says of it, for airfield_jet_state, the sound and the lights: do its engines run, is it on its
        // wheels, throttle, afterburner, the nose wheel (rad, > 0 right), its lights (npc::TaxiPlane::Light bits).
        int       taxi         = -1;
        bool      taxi_engine  = false, taxi_ground = true;
        float     taxi_thr     = 0.0f, taxi_ab = 0.0f, taxi_steer = 0.0f;
        uint8_t   taxi_lights  = 0;
    };
    // Free-falling bomb dropped by a jet near the castle.
    struct Bomb {
        glm::vec3 pos{};
        glm::vec3 vel{};
        glm::vec3 prev_pos{};
        float     t = 0.0f;
        // Retarded (parachute) bomb: canopy opens shortly after release,
        // then it sinks at ~8 m/s and drifts with the wind.
        bool      chute = false;
        float     open = 0.0f;      // canopy inflation 0..1
        float     phase = 0.0f;     // pendulum phase
        // Player-called airstrike bomb: heavier (bigger blast / crater).
        bool      strike = false;
        bool      strike_remote = false;    // another player's airstrike
        float     size = 1.0f;
        // Smoke trail: positions sampled along the fall (newest last).
        struct TrailPt { glm::vec3 p; float t; };
        std::vector<TrailPt> trail;
        float     trail_acc = 0.0f;
    };
    std::vector<Bomb> bombs_;
    // Craters, newest last (make_crater): xyz centre, w bowl radius. The
    // terrain shader turns them to churned mud + ejecta (scene UBO).
    static constexpr int kMaxCraters = 24;
    // GPU half of a crater, recorded into the NEXT frame's command buffer
    // (flush_pending_craters, after the frame-start barrier): the copies and
    // the BLAS refit are then ordered after the previous frame on the queue,
    // so no CPU-side GPU drain is needed (it was 20 of a crater's 21 ms).
    struct PendingCrater {
        VkBuffer stage = VK_NULL_HANDLE; VmaAllocation stage_alloc = nullptr;
        int x0 = 0, z0 = 0, rw = 0, rh = 0;                 // height-texture rect
        int vx0 = 0, vz0 = 0, vw = 0, vh = 0, W = 0;        // terrain-vertex rect (+ grid width)
        VkDeviceSize tex_bytes = 0;
        VkBuffer mask_stage = VK_NULL_HANDLE; VmaAllocation mask_alloc = nullptr;
        int mx0 = 0, mz0 = 0, mw = 0, mh = 0;               // grass-mask rect
    };
    std::vector<PendingCrater> pending_craters_;
    void flush_pending_craters(VkCommandBuffer cmd);
    // Buffers still referenced by in-flight frames: destroyed once every
    // frame slot has cycled (frame_upload.cpp).
    struct RetiredBuffer { VkBuffer buf; VmaAllocation alloc; uint64_t frame; };
    std::vector<RetiredBuffer> retired_buffers_;
    void retire_buffer(VkBuffer b, VmaAllocation a) { if (b) retired_buffers_.push_back({ b, a, frame_number_ }); }
    void collect_retired_buffers(bool all);
    std::vector<glm::vec4> craters_;
    // ---- Weapons: 0 = laser gun, 1 = airstrike tablet, 2 = rifle (keys 1 / 2 / 3) ----
    int  weapon_ = 0;
    // Empty hands (2026-12-05; key 0, the mouse wheel's ring, D-pad right held - game/weapon_select.h): weapon_ is the one
    // that comes back; nothing is drawn in the hands, nothing fires; replicated as weapon 3.
    bool holstered_ = false;
    bool gun_in_hand() const { return (weapon_ == 0 || weapon_ == 2) && !flashlight_on_ && !holstered_; }
    bool tablet_in_hand() const { return weapon_ == 1 && !flashlight_on_ && !holstered_; }
    // SLEEP in a bed (2026-12-05; vk_engine/player/sleep.cpp, the rules: game/sleep.h): E at a bed of a house.
    struct SleepState;
    SleepState* sleep_ = nullptr;
    void      sleep_bed_add(glm::vec3 mid, glm::vec3 head, float width);      // (residential.cpp) a bed of a house
    bool      sleep_use();                            // E: lie down at the bed looked at / get up again
    void      sleep_tick(float dt);                   // the lying down, the fade, the time skip, the getting up
    bool      sleep_busy() const;                     // in a bed: the keys do not move the player, nothing fires
    bool      sleep_view(glm::vec3& eye, glm::mat4& view) const;   // (world_render.cpp) the eye on the pillow
    bool      sleep_body(glm::mat4& model) const;     // (player_body.cpp) the body lying on the bed (third person)
    void      sleep_hud();                            // the prompt at a bed, the fade, the clock
    bool      sleep_flag() const;                     // (multiplayer.cpp) asleep: the others know (net::kFlagSleep)
    void      sleep_destroy();
    // A SEAT (2026-12-10; vk_engine/player/seat.cpp, the rules: game/seat_choice.h, the interface: state/player_seat.h): E at a
    // free chair, bar stool, sunbed or towel of the sites (the NPCs' seats) sits down on it / lies down; E, a movement key or a
    // jump gets up again.
    struct SeatState;
    SeatState* seat_ = nullptr;
public:
    const PlayerSeat& player_seat() const;            // the player's own seat: what the body's clips and pose follow
    // (the body's pose code, every frame it poses the player seated) the posed eye (world, between the eyes): the first-person
    // camera follows it and the body stays drawn in first person. Without it the camera goes to game/seat_choice.h seated_eye
    // and the standing body is not drawn in first person while he is down.
    void      seat_pose_eye(glm::vec3 eye);
private:
    bool      seat_use();                             // E: sit down on the seat offered / get up again
    void      seat_input(InputFrame& in, float dt);   // the keys while seated (any movement or a jump gets up; nothing moves him), the phases, the prompt's seat, the seats held for the players
    bool      seat_busy() const;                      // on a seat, sitting down or getting up: the root is the seat's to move (no walking, no collisions)
    void      seat_place_player();                    // (game_loop.cpp, each physics tick while seat_busy) the root where the seat's phases put it
    bool      seat_view(glm::vec3& eye, glm::mat4& view, bool tps);      // (world_render.cpp) the eye low in the seat (first person) or an orbit round him (third)
    void      seat_after_body();                      // (frame.cpp, after the player's body was posed) no standing body round a seated eye
    void      seat_hud();                             // the prompt at a seat ("SIT" / "LIE DOWN"), "GET UP" while seated
    void      seat_net(net::PlayerState& ls) const;   // (multiplayer.cpp) the seat into this player's state (protocol 53)
    void      seat_destroy();
    void      seat_get_up_(const char* why);          // the place he will stand at, the getting up begins
    bool      seat_somebody_at_(glm::vec3 p, float r, float r_player) const;      // an NPC or another player on / at that place
    // Hand flashlight (F): replaces the weapon in the hand. The lamp lags a
    // little behind the view and bobs with the steps; the beam is a ray-
    // traced spot light (flashlight.cpp).
    bool  flashlight_on_ = false;
    bool  flash_key_prev_ = false;
    // Controls: what is bound to what and the controller's tuning (menu: Controls; saved
    // with the settings), and this frame's state of it for the code outside the main loop.
    InputBindings input_{};
    bool  in_flashlight_ = false;      // the flashlight key / button is down
    bool  in_using_pad_ = false;       // the controller was the last thing touched
    bool  in_pad_connected_ = false;
    int   rebind_action_ = -1;         // menu: the action waiting for a key (-1: none)
    bool  rebind_pad_ = false;         //   ... for a controller button, not a key
    bool  rebind_armed_ = false;       //   ... everything was let go since it was clicked
    // The name of what an action is bound to on the device in use ("E", "Y"): for prompts.
    std::string bind_label(Action a) const;
    bool  flash_init_ = false;
    float flash_yaw_ = 0.0f, flash_pitch_ = 0.0f;   // eased aim
    float flash_phase_ = 0.0f;                       // step cycle
    // (the state of this is private to its own files: vk_engine/state/clutter_shadow.h)
    struct ClutterShadowState;
    ClutterShadowState* clutter_ = nullptr;
    uint32_t lamp_map_valid_ = 0;      // bit i: lantern i's map has been rendered
    int      lamp_map_slot_ = -1;      // lantern to render this frame (-1 = none)
    int      lamp_map_next_ = 0;
    glm::mat4 flash_vp_{0.0f};                       // shadow map matrix (zero = no map this frame)
    glm::vec3 flash_off_{0.0f};                      // lamp position relative to the eye
    float flash_move_ = 0.0f;                        // eased 0..1 walking amount
    glm::vec3 flash_pos_{0.0f}, flash_fwd_{0.0f, 0.0f, -1.0f}, flash_right_{1.0f, 0.0f, 0.0f}, flash_up_{0.0f, 1.0f, 0.0f};
    void tick_flashlight(float dt);
    // The private state structs (vk_engine/state/*.h): made in the constructor, freed in the
    // destructor (vk_engine/private_state.cpp).
    void alloc_private_state();
    void free_private_state();
    // One turn of the main loop, in the order run() calls them (vk_engine/game_loop.cpp).
    void loop_test_input(InputFrame& in, float frame_dt, bool autodemo, bool headless,
                         std::chrono::steady_clock::time_point now,
                         std::chrono::steady_clock::time_point demo_start);
    void loop_handle_keys(InputFrame& in, float frame_dt);
    void loop_weapons_and_edit(InputFrame& in, float frame_dt);
    void loop_simulate(InputFrame& in, float frame_dt);
    void loop_upkeep(InputFrame& in, float frame_dt);
    void phys_stream_tick();      // (world.cpp: the static world's cells near the player and what moves - physics_world.h static_stream)
    void draw_flashlight_model(VkCommandBuffer cmd, const glm::mat4& vp);
    Mesh flash_mesh_[9]{};           // body, bezel, reflector, emitter, glass, switch, sphere, forearm, (spare)
    int   flash_level_ = 1;          // brightness 0..3 (left click cycles; after the brightest back to the lowest)
    void init_flashlight_meshes();
    void destroy_flashlight_meshes();

    // ---- The player's own body (player_body.cpp): a skinned soldier,
    // posed with IK every frame and skinned on the CPU. ----
    struct BodyBone { std::string name; int parent = -1; glm::vec3 head{0.0f}, tail{0.0f}; };
    // Animation (src/anim): one shared set (skeleton, clips, motion database) and one animator per
    // character. The animator turns controller state - or, for another player, the interpolated
    // network state - into joint matrices; pose_character sends them to the GPU, which skins (cube_skin.vert). See docs/animation.
    anim::AnimationSet& anim_set_;                                 // (made in the constructor: its type is not known here)
    std::unique_ptr<anim::CharacterAnimator> body_animator_;      // the local player's
    void pose_character(anim::CharacterAnimator& a, anim::CharacterAnimationInput& in, int* palette, std::vector<glm::vec4>* keep = nullptr, float scale = 1.0f);
    // The same in two steps, for several characters at once: every animator updated (on the job
    // threads: an animator touches nothing but itself and the shared, read-only set), then each
    // pose taken over in turn (pose_finish: the palette and the scratch pose are the engine's).
    // (scale: the body drawn against the model's size - a player's soldier game::Player::kBodyScale; the
    //  input's world-space parts are brought into the model's units for the animator: net_anim.h player_body_frame)
    struct PoseJob { anim::CharacterAnimator* animator; anim::CharacterAnimationInput* in; float scale = 1.0f; };
    void pose_update_all(PoseJob* jobs, int count);
    // (world: what is around the body for the limb guard - people/limb_guard.cpp; nullptr: the body alone, at full weight)
    void pose_finish(anim::CharacterAnimator& a, const anim::CharacterAnimationInput& in, int* palette, std::vector<glm::vec4>* keep = nullptr, int build = 0,
                     const anim::limb::World* world = nullptr);
    // LIMB GUARD (people/limb_guard.cpp, anim/limb_guard.h; 2026-12-07): no limb inside its body or what it touches. Each
    // build's shapes are fitted to its mesh at start (assets/character/limb_guard.txt names them); applied to the pose
    // in body_R_ / the joints just before the palette is written.
    struct LimbGuardState;
    LimbGuardState* limb_guard_ = nullptr;
    const anim::limb::World* limb_guard_pending_ = nullptr;      // (pose_finish -> body_push_pose: the world of the pose being written)
    void init_limb_guard();
    void destroy_limb_guard();
    void limb_guard_apply(std::vector<glm::vec3>& joints, int build, const anim::limb::World* world);
    float limb_guard_weight(glm::vec3 centre) const;      // somebody whose middle is there: near and seen 1, fading out from 25 to 30 m, else 0
    float anim_ground_height(float x, float z, float feet_y) const;   // what a foot at (x, z) stands on
    void apply_anim_tuning(anim::AnimTuning& t) const; // VIBE_ANIM_TUNE
    void anim_debug_overlay();                         // VIBE_ANIM_DEBUG=1 / the menu: chosen clip, costs, contacts, IK targets
    // The animation lab (--animlab / VIBE_ANIMLAB; player/animlab.cpp, docs/animation/animlab.md): its floor, the script's
    // input and keys, the gait numbers after the pose, its cameras, its overlay. All do nothing outside the lab.
    void animlab_build_world();
    void animlab_input(InputFrame& in);
    void animlab_after_pose();
    bool animlab_view(glm::vec3 body, glm::vec3& eye, glm::mat4& view);
    void animlab_overlay();
    bool anim_debug_ = false;
    game::PlayerInput last_pin_{};                     // the movement keys of the last tick (what the player wants)
    uint32_t  body_hit_seq_ = 0;                       // hits the local player took (his own body flinches)
    glm::vec3 body_hit_dir_{0.0f, 0.0f, 1.0f};         //   world: the way the last one travelled
    uint32_t  body_shot_seq_ = 0, body_reload_seq_ = 0;    // count the local player's shots / reloads
    float     body_reload_left_ = 0.0f;                // seconds of reload left (cosmetic: firing ends it)
    bool      prev_reload_key_ = false;
    glm::mat4 body_fire_offset_{1.0f};                 // the weapon the moment a shot leaves it (level, no recoil): view * this
    const glm::mat4* shot_weapon_offset_ = nullptr;    // set while somebody else's shot is replayed: their weapon then
    bool      body_aim_ = false;                       // right mouse held: aiming (rifle in the shoulder); else at the ready
    // Weapon spread: the cone a shot leaves in, shown by the crosshair (model and numbers:
    // game/aim_spread.h; the state of this is private to its own files: vk_engine/state/aim_spread.h)
    struct AimSpreadState;
    AimSpreadState* spread_ = nullptr;
    void      spread_tick(float dt);                   // once a frame (combat.cpp)
    glm::vec3 spread_shot_dir(glm::vec3 forward, bool rifle);   // the direction of the local player's next shot; heats the burst
    // A shot's sound (player/gun_audio.cpp; the layers engine/gun_sound.h, engine/gunfire_synth.h): `local` = the
    // player's own (the close layer at the ear, dry), else somebody else's at `at`, its layers by distance and the
    // surroundings, delayed by the speed of sound. `pistol`: the service pistol's.
    void play_rifle_shot(glm::vec3 at, bool local, bool pistol = false);
    void tick_rifle_sounds(float dt);
    // A bullet's step a -> b (somebody else's, fired at `muzzle`): if it passes the listener near, the pass-by (gun_audio.cpp).
    void bullet_passby(glm::vec3 a, glm::vec3 b, glm::vec3 muzzle);
    glm::mat4 body_weapon_offset_{1.0f};               // recoil, reload, equip: what is carried is drawn at view * this
    glm::vec4 body_cam_bob_{0.0f};                     // first person on foot: the camera's bob from the foot plants (view x, y, z metres; w roll)
    float     anim_ms_ = 0.0f, skin_ms_ = 0.0f;        // this frame, all characters
    int       anim_lod_count_[4]{};
    std::vector<BodyBone> body_bones_;
    std::vector<glm::mat3> body_R_;
    std::vector<glm::vec3> body_P_;
    std::vector<glm::vec3> body_Pb_;                 // (scratch: a build's joints in that pose - body_push_pose)
    // A skinned mesh: two static vertex streams (the rest pose; bone indices and weights packed
    // as floats in a Vertex) and its indices. The soldier's body has no head (the player looks
    // out of it); the head, with helmet and eyes, is a mesh of its own, drawn on other players
    // and the fallen. Both at three levels of detail (tools/character/export_fp.py); a level
    // whose file is missing is the level before it.
    struct SkinMesh { Mesh rest{}, skin{}; uint32_t index_count = 0, vertex_count = 0; };
    static constexpr int kBodyLods = 3;
    SkinMesh      body_lod_[kBodyLods], head_lod_[kBodyLods];
    bool load_skin_mesh(const char* file, SkinMesh& out, bool with_bones, bool rt_part = false, std::vector<glm::vec3>* joints = nullptr);   // joints: the file's own (a build's), at the soldier's scale
    // The other people (player_body.cpp "PEOPLE", state/people.h): outfits, faces, hair, headgear and
    // what they carry; chosen per person from its number (people_look).
    struct PeopleState;
    PeopleState* people_ = nullptr;
    // SWAY (people/sway_people.cpp, engine/sway.h): loose cloth and long hair of the MetaHuman cast on spring bones
    struct SwayState;
    SwayState* sway_ = nullptr;
    const struct SwayCtx* sway_pending_ = nullptr;      // (round body_push_pose: whose pose it is - state/sway.h)
    void sway_init();
    void sway_shutdown();
    bool sway_ctx(uint32_t key, int build, uint32_t person, uint8_t dress, const glm::mat4& model, float dt, bool near_eye, struct SwayCtx& out) const;
    void sway_rows(int build, std::vector<glm::vec4>& rows);
    void init_people();
    void destroy_people();
    // Face shapes (people/face_morph.cpp, state/face_morph.h; 2026-12-07): the nearest full-detail heads reshaped by
    // 52 face units on the GPU before they are skinned. Binding 77 of the scene set exists from the start.
    struct FaceMorphState;
    FaceMorphState* face_morph_ = nullptr;
    void face_morph_create_output();                  // (descriptors.cpp) the state, the output buffer, binding 77
    void face_morph_destroy_output();
    void init_face_morph();                           // (init_people) the heads' shapes from their files, the pass
    void destroy_face_morph();
    void face_morph_dispatch(VkCommandBuffer cmd);    // (frame.cpp, after the poses, before any draw) this frame's faces
    float face_morph_gp_w(uint32_t avatar_id, const SkinMesh* drawn) const;  // pc.grass_params.w for that avatar's head when `drawn` is the shaped mesh (0 = not shaped)
    bool face_morph_drives(uint32_t avatar_id) const; // its jaw, brows and lids are shapes, not bones (npc_world.cpp)
    // Light under the skin: a screen-space blur of the lit skin pixels (skin_blur.cpp, shaders/skin_blur.frag).
    struct SkinBlurState;
    SkinBlurState* skin_blur_ = nullptr;
    bool skin_blur_wanted() const;
    void render_skin_blur(VkCommandBuffer cmd);
    void destroy_skin_blur();
    // The soldiers in the ray-traced scene (vk_engine/body_rt.cpp): the nearest few get a copy,
    // skinned by a compute pass and rebuilt into a BLAS every frame, one set per frame in flight.
    static constexpr uint32_t kRtBodies = 10;      // (6 until 2026-12-01: in a room of twenty most cast no shade and had none - deferred_lighting.frag PEOPLE-4)
    struct RtBody { VkAccelerationStructureKHR as = VK_NULL_HANDLE; VkBuffer buf = VK_NULL_HANDLE, scratch = VK_NULL_HANDLE;
                    VmaAllocation alloc = nullptr, scratch_alloc = nullptr; VkDeviceAddress addr = 0, scratch_addr = 0; };
    struct RtBodyInstance { glm::mat4 model, prev_model; VkDeviceAddress blas; };
    std::vector<Vertex>   body_rt_rest_, body_rt_skin_;      // the level 2 body + head, merged (CPU copy for the upload)
    std::vector<uint32_t> body_rt_idx_;
    uint32_t      body_rt_verts_ = 0, body_rt_tris_ = 0;
    VkBuffer      body_rt_rest_buf_ = VK_NULL_HANDLE, body_rt_skin_buf_ = VK_NULL_HANDLE, body_rt_index_buf_ = VK_NULL_HANDLE;
    VmaAllocation body_rt_rest_alloc_ = nullptr, body_rt_skin_alloc_ = nullptr, body_rt_index_alloc_ = nullptr;
    VkDeviceAddress body_rt_index_addr_ = 0;
    VkBuffer      body_rt_out_buf_[kFrameOverlap]{};         // skinned positions, kRtBodies x vertices
    VmaAllocation body_rt_out_alloc_[kFrameOverlap]{};
    VkDeviceAddress body_rt_out_addr_[kFrameOverlap]{};
    RtBody        body_rt_[kFrameOverlap][kRtBodies]{};
    VkDescriptorSetLayout body_rt_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool body_rt_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet  body_rt_set_[kFrameOverlap]{};
    VkPipelineLayout body_rt_layout_ = VK_NULL_HANDLE;
    VkPipeline       body_rt_pipeline_ = VK_NULL_HANDLE;
    VkShaderModule   body_rt_module_ = VK_NULL_HANDLE;
    std::vector<RtBodyInstance> body_rt_list_;               // this frame's, for rebuild_tlas
    void init_body_rt();
    void destroy_body_rt();
    void record_body_rt(VkCommandBuffer cmd);
    void pose_characters_for_frame();                        // camera of the frame + every soldier's pose (before the TLAS build)
    int  body_mesh_lod(glm::vec3 pos, int previous) const;    // by height on screen
    bool          body_front_ = false;                // VIBE_BODY_FRONT: the local body is looked at from outside (head drawn)
    // The bone palette: three rows (a 3x4 matrix, rest -> posed, model space) per bone, for every
    // character drawn this frame, one region per frame in flight. Binding 33 of the scene set.
    // (a character's region of the palette: 62 bones, the look block (6 rows), its wounds (6 rows) - people.h)
    static constexpr uint32_t kSkinBones = 152, kSkinCharacters = 48;     // (rows 96 .. 151: the chain bones of loose cloth and long hair - engine/sway.h kRows; bones: the 62 + the look block and wounds (rows 62..65) + a MetaHuman build's extra joints from 66: engine/mh_people.h)
    // Regions of the palette: a frame reads its own and the one before (motion vectors) while the
    // next frame's is being written - one more than the frames in flight.
    static constexpr uint32_t kPaletteSlots = kFrameOverlap + 1;
    VkBuffer      body_palette_buf_ = VK_NULL_HANDLE;
    VmaAllocation body_palette_alloc_ = nullptr;
    glm::vec4*    body_palette_map_ = nullptr;
    uint32_t      body_palette_used_ = 0;             // characters pushed this frame
    int           body_palette_ = -1;                 // the local body: its first row this frame
    int           body_palette_prev_ = -1;            //   ... and last frame (-1: none)
    std::vector<glm::vec4> body_rows_;
    int  body_push_pose(std::vector<glm::vec4>* keep = nullptr, int build = 0, bool on_build = false);     // body_R_ / body_P_ -> palette (on a build's joints: people.h); first row, or -1 when full
    int  people_body_build(uint32_t person, uint8_t dress) const;    // which build somebody is drawn and posed on (0 when its meshes are missing)
    int  player_build_ = 0;                                          // the local player's body: 0 the soldier, or a MetaHuman's build (settings player_mh; state/people.h kBuildMh)
    bool metahumans_available() const;                               // the MetaHuman files are there (assets/people_mh: player_body.cpp init_people)
    int  player_mh_build(int choice) const;                          // settings player_mh (0 soldier, 1 man, 2 woman) -> the build, 0 when its files are missing
    // THE PLAYER'S OUTFIT (2026-12-11, agent uniform; player_body.cpp): chosen by name ("uniform" - Ritler's field uniform; "" or
    // "own" his first), resolved against his body now; a story scene's player actor with `outfit` wins while it plays. Sent as
    // net PlayerState::outfit. player_outfit_set: false when the body he has now has no outfit of that name (the name is kept).
    std::string player_outfit_name_;
    bool player_outfit_set(std::string_view name);
    int  player_outfit_now() const;                                  // which of his identity's outfits he wears now (0 the first)
    void grip_log();                                                 // VIBE_LOG_GRIP: the held hands and the held weapon's bore against the crosshair (tps.cpp)
    glm::vec3 view_aim_point(glm::vec3 eye, glm::vec3 fwd) const;    // what a view ray from the eye meets first (the physics, then the ground; tps.cpp) - the first-person weapon's bore converges on it
    struct MpAvatar;
    void avatar_wound(MpAvatar& a, glm::vec3 hit, glm::vec3 dir);      // a bullet hole in somebody drawn (player_body.cpp): it stays on the body
    int  body_push_rows(const std::vector<glm::vec4>& rows);
    VkPipeline pipeline_skin_ = VK_NULL_HANDLE, pipeline_skin_gbuf_ = VK_NULL_HANDLE;
    VkShaderModule skin_vert_module_ = VK_NULL_HANDLE;
    VkPipeline skin_pipeline() const { return (pipeline_skin_gbuf_ && deferred_owns_lighting()) ? pipeline_skin_gbuf_ : pipeline_skin_; }
    float         body_scale_ = 1.0f;
    glm::mat4     body_model_{1.0f};
    bool          body_drawn_ = false;

    // ---- LAN multiplayer (vk_engine/multiplayer.cpp, engine/net) ----
    struct MpAvatar {                                  // another player, as drawn here
        uint32_t      id = 0;                          // 0 = free slot
        int           palette = -1;                    // this frame's first row in the bone palette; -1 = not drawn
        int           palette_prev = -1;               // last frame's (the motion of the limbs); -1 = none
        std::vector<glm::vec4> pose_rows;              // the last pose (re-sent on a frame that is not posed)
        glm::mat4     model{1.0f}, prev_model{1.0f}, view_inv{1.0f};
        mutable glm::mat4 held{1.0f}, held_prev{1.0f}; // what they carry: its place in the world this frame and last (motion vectors)
        mutable uint64_t held_frame = ~uint64_t(0);    // the frame `held` is of
        glm::vec3     eye{0.0f};
        glm::mat4     weapon_offset{1.0f};             // from their animator (recoil, reload, equip)
        glm::mat4     fire_offset{1.0f};               // ... and where a shot of theirs leaves from
        float         settle = 0.0f, recoil_t = 0.0f, muzzle_t = 0.0f;
        std::unique_ptr<anim::CharacterAnimator> animator;
        int           lod = 0, skipped = 0;            // animation level of detail; frames since the last pose
        int           mesh_lod = 0;                    // which mesh is drawn (by size on screen)
        uint32_t      reload_seq = 0;
        uint32_t      hit_seq = 0;                     // counts the hits seen on them (their body flinches)
        bool          was_reloading = false;
        float         combat_t = 1e9f;                 // seconds since they shot or were shot at by us
        float         skip_dt = 0.0f;                  // time not yet given to the animator (a skipped frame)
        bool          teleported = false;              // their state jumped (respawn): told to the animator once
        bool          drawn = false, fresh_pose = true;
        bool          present = false;                 // has a current state: can be hit, whether drawn or not
        glm::vec3     foot_last{1e9f};                 // footprints in the snow
        bool          seated = false;                  // at the wheel of a car this frame (nothing in the hands)
        int           ride = 0;                        // riding beside the driver of car (ride - 1); 0 = not
        float         lean_last = 0.0f;                // (how far out they leaned last frame: going out or coming back - car_entry.cpp ride_lean_layer)
        bool          corpse = false;                  // drawn as a body on the ground: head, no weapon
        float         npc_phase = 0.0f;                // seconds into the loop it plays (npc_world.cpp)
        bool          unarmed = false;                 // nothing in the hands (the station's people: npc_world.cpp)
        bool          pistol = false;                  // armed with the service pistol, not the rifle (an officer on foot: npc_world.cpp)
        bool          own = false;                     // the local player's own body seen in third person (tps.cpp): weapon_offset is its animator's
        float         face[8] = {};                    // the face's expression now (npc_world.cpp kEmotions: smile, wide, furrow, cheek, nose, jaw, brow, lid), eased
        float         face_pack = 0.0f;                // ... the mouth's part of it for the shader (player_body.cpp -> cube_skin.vert)
        uint32_t      person = 0;                      // who this is (0: a player's soldier) and how dressed (npc::Dress): the face, outfit, colours - player_body.cpp people_look
        uint8_t       dress = 0;
        uint8_t       build = 0;                       // ... and on which body (people_body_build): the pose is put on its joints
        uint8_t       outfit = 0;                      // a player's chosen outfit of his identity (0 its first; PlayerState::outfit, player_outfit_now)
        struct Wound { int bone = -1; glm::vec3 c{0.0f}, n{0.0f}; double born = 0.0; float size = 1.0f; };
        std::array<Wound, 3> wounds{};                 // where bullets went in: the bone, the place and the way in, in its rest space (avatar_wound)
        uint8_t       wound_next = 0;
        bool          die = false;                     // killed: the body buckles where it stands, then is a ragdoll (ragdoll.cpp)
        float         dying_t = -1.0f;                 // seconds since the kill while the body still stands (-1: alive)
        net::PlayerState dying_st{};                   // where and how they were then (they themselves respawn elsewhere at once)
        glm::vec3     hit_pos{0.0f}, hit_dir{0.0f};    // the last shot that hit them
        float         hit_power = 0.0f, hit_age = 1e9f;
        // (2026-12-03, car_hits.cpp) what struck them when it was not a shot: 1 a car (hit_vel: the velocity the blow gives
        // the body's middle; hit_edge: the height of the car's front edge), 2 a blast (hit_vel: what it throws them with);
        // hit_lives: struck down but alive (the ambulance's case is somebody hurt)
        uint8_t       hit_kind = 0;
        bool          hit_lives = false;
        glm::vec3     hit_vel{0.0f};
        float         hit_edge = 0.0f;
        bool          foot_left = false;
        net::PlayerState st{};                         // interpolated state this frame
    };
    struct MpFeed { std::string text; float ttl; };
    net::Session* net_ = nullptr;                      // null = multiplayer off
    // (the state of this is private to its own files: vk_engine/state/multiplayer.h)
    struct MultiplayerState;
    MultiplayerState* mp_ = nullptr;
    // ---- The ambulances (medic_world.cpp; the service: npc/medic.h; state: vk_engine/state/medic.h). ----
    struct MedicState;
    MedicState* medic_ = nullptr;
    bool medic_hospital_line(const char* line, glm::vec3 base);      // a line of hospital.col that is one of the medics' ways (rocket.cpp)
    void medic_tick(float dt, float fast);                           // (npc_tick) the service: made, stepped, sent; the bodies it took removed
    void medic_views(std::vector<npc::View>& views);                 // (npc_tick) its ambulances and paramedics after the NPC world's views
    void medic_place_stretchers();                                   // (npc_tick) the stretchers' drawn parts
    void medic_obstacles(std::vector<npc::Obstacle>& obs) const;     // (jeep.cpp npc_feed_obstacles) the traffic keeps clear of them
    // ---- One space for every vehicle (vehicle_space_world.cpp; npc/vehicle_space.h; its state is that file's). ----
    void vspace_tick(const std::vector<glm::vec3>& feet, const std::vector<glm::vec3>& eyes, const std::vector<glm::vec2>& eye_dirs);   // (npc_tick) the players in it, the systems given it
    void vspace_check();                                             // (npc_tick, after the systems stepped) VIBE_LOG_OVERLAP
    bool vspace_free(glm::vec3 pos, float yaw, float half_l, float half_w) const;   // a car put there would touch no vehicle and nobody on foot (spawns, parked cars)
    // ---- Ragdolls (ragdoll.cpp): a killed player's body, handed to the physics. ----
    static constexpr int kCorpseParts = 11;
    struct Corpse {
        uint32_t  rag = 0;                             // physics ragdoll; 0 = free slot
        float     age = 0.0f;
        float     went = 0.0f, fastest = 0.0f;         // how far the pelvis got from where it fell, and its top speed (told in the log once: a body that flies off is a fault)
        glm::vec3 pelvis_last{0.0f};
        bool      told = false;
        MpAvatar  av;                                  // palette + matrices, drawn like a player
        glm::vec3 origin{0.0f};
        std::vector<glm::mat3> R0;                     // per bone at the moment of death (world)
        std::vector<glm::vec3> P0;                     //   (relative to origin)
        bool      on_build = false;                    // P0 are the body's OWN joints (its build's: ragdoll.cpp "on its own joints"), not the soldier's
        glm::quat q0[kCorpseParts]{};
        glm::vec3 p0[kCorpseParts]{};
        glm::mat4 eye0{1.0f};                          // the head's frame then
        glm::vec3 half0[kCorpseParts]{};               // each part's capsule then: half its length (world), ...
        float     rad[kCorpseParts]{}, mass[kCorpseParts]{};      // ... its radius and mass (corpse_bolt_hits)
        float     wet = 0.0f;                          // how much of it is in the water (0..1; ragdoll.cpp corpse_water)
        glm::vec3 vel{0.0f};                           // the pelvis's velocity (its wake in the water solver)
        uint32_t  medic_case = 0;                      // the ambulances' case for this body (npc/medic.h; 0 none): kept while it is open (medic_world.cpp)
        uint32_t  car_pin = 0;                         // the car it died in, its pelvis held there (corpse_obstacles; 0: none)
        bool      pin_tried = false;
        // (2026-12-03, npc/hit_physics.h) what made it a body: 0 a shot (it falls: held to a fall's speeds the first
        // second, unless a car is at it), 1 a car, 2 a blast; fate: -1 by where the shot struck, 0 dead, 1 hurt
        uint8_t   blow = 0;
        int8_t    fate = -1;
        float     walk = 0.0f, held = 0.0f;            // the speed it had on its feet; the fastest it was pushed beyond a fall's speed (logged)
        float     expect = 0.0f;                       // how far the blow's speed should take it (logged against how far it went)
    };
    std::array<Corpse, 6> corpses_{};
    // What struck, when it was not a shot (car_hits.cpp; npc/hit_physics.h): kind 1 a car, 2 a blast; `vel` what it gives
    // the body's middle; `edge` the car's front edge above the road; `fate` 0 dead, 1 hurt, -1 by where a shot struck;
    // `walk` the speed it had on its feet (a shot body's limit along the ground).
    struct CorpseBlow { int kind = 0; glm::vec3 vel{0.0f}; float edge = 0.8f; int fate = -1; float walk = 0.0f; };
    void corpse_spawn(const glm::mat4& model, const glm::mat4& view_inv, glm::vec3 velocity,
                      glm::vec3 hit_pos, glm::vec3 hit_dir, float power, const glm::vec3* part_velocity = nullptr,
                      const MpAvatar* from = nullptr, const CorpseBlow* blow = nullptr);     // from the pose in body_R_/body_P_; `from`: the body that was drawn (its look, its last frame)
    bool corpse_part_centres(const glm::mat4& model, glm::vec3* out) const;      // where the ragdoll's parts are in the pose in body_P_ (kCorpseParts of them)
    bool corpse_bolt_hits(glm::vec3 a, glm::vec3 b, glm::vec3& hit);              // a bolt through a body that fell: a knock, blood
    // Somebody of the NPC world who was shot standing or walking: the body plays the reaction made
    // for where it was hit (a death clip: docs/animation/actions.md) and, as it loses its balance,
    // becomes the physics' (npc_world.cpp npc_dying_pose).
    struct NpcDying;                                   // (vk_engine/state/npc_dying.h)
    std::vector<NpcDying> npc_dying_;
    void npc_dying_pose(float dt);
    void corpses_update(float dt);
    void water_bodies_tick(float dt);      // loose things in the water float or sink, drift (water_fx.cpp)
    void corpse_obstacles(float dt);    // (ragdoll.cpp) chairs and the cars without physics, for the bodies that fell
    bool corpse_props_made_ = false;
    void medic_corpse_fell(Corpse& c, glm::vec3 hit_pos, const MpAvatar* from);      // (corpse_spawn) a body fell: a case for the ambulances - dead, or only wounded (an NPC hit in a limb) - medic_world.cpp
    bool medic_keeps_corpse(const Corpse& c) const;        // (corpses_update) not cleared away while an ambulance comes for it
    void corpses_destroy();
    void draw_corpses(VkCommandBuffer cmd, const glm::mat4& vp);
    void mp_init();
    void mp_shutdown();
    void mp_update(float dt);                          // network + events (main loop)
    void net_audit(float dt);                          // (mp_update) VIBE_LOG_NET: what this machine shows of every shared system, once a second (net_audit.cpp)
    void mp_pose_avatars(float dt);                    // after the local body was posed (frame.cpp)
    void mp_on_local_fire(glm::vec3 origin, glm::vec3 dir, bool rifle);
    bool mp_bolt_hits(glm::vec3 a, glm::vec3 b, glm::vec3& hit);
    void mp_feed(const std::string& line);
    void mp_hud();
    std::vector<unsigned char> bake_veg_shade_pixels() const;   // world_textures.cpp: vegetation cover map
    void rebake_veg_shade();
    void rebind_cluster_instance_buffers();                     // cluster_draw.cpp: after the vegetation buffers were re-made
    void draw_game_hud();                              // ui_gamehud.cpp
    HudMode hud_mode() const;                          // ui_hud.cpp: on foot, driving, riding, rocket view... (hud_mode.h)
    HudSet  hud_set() const;                           // what this frame's HUD shows: every HUD element asks it
    ::ImFont* font_hud_ = nullptr;                // HUD fonts (null: the default font)
    ::ImFont* font_hud_big_ = nullptr;
    // Weapon icons for the HUD bay: assets/hud/weapon_icons.png, four 256 px
    // cells (laser, airstrike, rifle, flashlight), white with alpha - tinted when drawn.
    Texture2D   hud_icons_tex_{};
    VkSampler   hud_icons_sampler_ = VK_NULL_HANDLE;
    uint64_t    hud_icons_id_ = 0;                     // ImTextureID (0 = not loaded)
    void mp_sync_world(float dt);                      // weather + clock: the same on every machine
    void mp_world_swap_own();                          // save_settings: a client's own weather + clock in place while the file is written (twice: back)
    void draw_remote_players(VkCommandBuffer cmd, const glm::mat4& vp);
    void init_player_body();
    void destroy_player_body();
    int  body_bone(const char* name) const;
    void update_player_body(float dt);
    void draw_player_body(VkCommandBuffer cmd, const glm::mat4& vp, const glm::vec3& cam);
    // ---- Sharks in the sea (vk_engine/sharks.cpp; the animals: npc/shark.h) ----
    void sharks_tick(float dt);                      // (pose_characters_for_frame) their step, their poses into the bone palette
    void draw_sharks(VkCommandBuffer cmd);           // (the world pass, after the people)
    void draw_sharks_depth(VkCommandBuffer cmd);     // (the depth pre-pass: the water's cut-out finds them there)
    bool shark_bolt_hits(glm::vec3 a, glm::vec3 b, glm::vec3& hit);      // (combat.cpp, beside npc_bolt_hits)
    void sharks_noise(glm::vec3 at, float reach);    // (a blast: they bolt)
    void destroy_sharks();
    // ---- Third person (tps.cpp; state: vk_engine/state/tps.h). T toggles, middle mouse swaps the shoulder. ----
    glm::vec3 player_eye_drawn_{0.0f};                 // the player's own eye this frame (interpolated), also when the camera is elsewhere
    bool tps_active() const;                           // the setting is on and the player is on foot / swimming
    void tps_keys(InputFrame& in);                     // (loop_handle_keys) T, the shoulder; VIBE_TEST_TPS, VIBE_TEST_TPS_WALK (presses keys)
    bool tps_camera(glm::mat4& view);                  // (compute_frame_view) the camera behind the body; false: first person
    glm::vec3 tps_camera_pos() const;
    bool tps_faces_view() const;                                     // (third person) the body faces the aim this frame, not its travel
    bool tps_body_frame(float& yaw, float& pitch, float& aim_yaw);   // (update_player_body) which way the hips face, the aim's pitch, the aim's yaw from the hips; false: first person
    bool tps_aim_target(glm::vec3& p) const;           // (update_player_body) the crosshair's point the rifle's line goes through, smoothed (world)
    bool tps_net_aim(float& yaw, float& pitch) const;  // (mp_update) third person: the body's aim as sent to the others
    glm::vec3 held_sight(bool rifle) const;            // the gun's rear sight (its rearmost lens) in the weapon frame (tps.cpp)
    void tps_weapon_style(anim::WeaponDef& w, bool on) const;      // a player seen from outside: low ready, hip fire, recoil, eye relief (tps.cpp)
    // THE HELD WEAPON LOWERED (2026-12-10, agent "guns2"; anim CharacterAnimationInput::stow, character_animator.cpp arms "STOWED"):
    // the local player holds what he carries down at his right side in one hand, the muzzle to the ground, the other arm free -
    // eased in and out over about 0.3 s; in his own view it goes down out of the picture. For a talk, a cut scene, a shop:
    // set_weapon_lowered(true) ... (false). In a talk (talk_active) it is lowered by itself. Not replicated: other players
    // see the gun as before.
    void set_weapon_lowered(bool on) { weapon_lowered_ = on; }
    bool weapon_lowered_ = false;
    void held_weapon_def(anim::WeaponDef& w, bool rifle, bool third_person) const;      // THE gun in the hands as drawn - fore-end, muzzle, sight, sight shift + the outside style: the player, other players, the NPCs (tps.cpp)
public:
    // AN NPC'S MUZZLE (2026-12-10, agent "cops"; for the firing code - wanted_world.cpp): the drawn gun's muzzle tip in world space
    // and its bore's direction, from the pose last made for that view index (npc_views_, the agent's index); false when that
    // person is not drawn or holds no gun (then: eye height + the aim). Host and clients alike (npc_world.cpp, engine/held_muzzle.h).
    bool npc_muzzle(uint32_t agent_index, glm::vec3& pos, glm::vec3& dir) const;
private:
    void tps_after_pose(glm::vec3 eye, float yaw, float pitch);      // (update_player_body) what draws the body this frame
    struct TpsState;
    TpsState* tps_ = nullptr;                          // made on first use (tps.cpp), freed by destroy_player_body
    void tps_destroy();
    bool tps_draw_body(VkCommandBuffer cmd, const glm::mat4& vp);      // (world_render) the body + what it holds; false: first person
    glm::vec3 shot_aim(glm::vec3& origin);             // where a shot leaves and its direction: the eye along the view, or (third person) toward what the crosshair is on

    bool prev_weapon_key_[3]{};
    bool airstrike_click_ = false;
    struct Airstrike {
        int       phase = 0;        // 0 ready, 1 aircraft inbound, 2 bomb falling, 3 cooldown
        glm::vec3 target{};
        float     t = 0.0f;         // time in phase
        uint32_t  jet_id = 0;
        bool      aim_valid = false;
        glm::vec3 aim{};            // ground point under the crosshair (tablet equipped)
    } airstrike_;
    void tick_airstrike(float dt, bool fire_pressed);
    bool airstrike_ground_point(glm::vec3 origin, glm::vec3 dir, glm::vec3& out) const;
    void call_airstrike(glm::vec3 target);
    void spawn_airstrike(glm::vec3 target, glm::vec3 dir, bool remote);   // the run itself (also another player's, multiplayer)
    // Unit vector from a parachute bomb toward its canopy.
    glm::vec3 bomb_chute_axis(const Bomb& b) const;
    // Explosion instance (fx.cpp). Rendered as layered effects: flash
    // billboard, raymarched fireball + smoke + ground dust volumes, spark
    // debris (spawn_hit_particles), point light, camera shake, scorch.
    struct Explosion {
        glm::vec3 pos{};
        float     t     = 0.0f;
        float     size  = 1.0f;     // 1 = bomb-sized (fireball ~14 m)
        float     seed  = 0.0f;
        bool      ground = true;    // ground burst: dust ring + scorch
        bool      water  = false;   // burst on open water: spray instead of dust
        glm::vec3 drift{0.0f};      // integrated wind drift of the smoke
    };
    std::vector<Explosion> explosions_;
    struct PendingBoom { glm::vec3 pos; float size; bool ground; float delay; };
    std::vector<PendingBoom> pending_booms_;
    // Cloth flags on selected tower tops (fx.cpp): Verlet grid pinned to
    // a pole, gravity + per-triangle aerodynamic wind force + gusts.
    struct Flag {
        glm::vec3 pole_base{0.0f};
        float     pole_h = 4.6f;
        int       nx = 20, ny = 12;     // grid points (along fly, along hoist)
        float     w = 3.6f, h = 2.2f;   // cloth size (m)
        int       design = 0;
        std::vector<glm::vec3> p, pp;   // current / previous positions
        float     acc = 0.0f;           // fixed-step accumulator
    };
    std::vector<Flag> flags_;
    // (the state of this is private to its own files: vk_engine/state/sun_shadow.h)
    struct SunShadowState;
    SunShadowState* sun_ = nullptr;
    void  init_sun_horizon();
    void  destroy_sun_horizon();
    void  bake_sun_horizon(glm::vec3 light_dir);
    void  tick_sun_horizon();
    void  record_sun_horizon_upload(VkCommandBuffer cmd, uint32_t slot);
    float sun_horizon_visibility(glm::vec3 p) const;
    jobs::Group flags_jobs_;        // cloth sim running on the workers (joined in render_fx)
    glm::vec3 wind_vel_{6.0f, 0.0f, 2.0f};
    float     wind_t_ = 0.0f;
    void init_flags();
    void tick_flags(float dt);
    // THE VIEW SHAKES ON A BLOW (2026-12-03; engine/cam_shake.h - trauma, noise, the push, the field-of-view kick; the
    // setting rt_.camera_shake). view_shake_add: a crash, a hard landing, a jolt, being struck on foot - `dir` the way
    // the view is thrown (world). Stepped once a frame in compute_frame_view (world_render.cpp). VIBE_LOG_SHAKE=1: every
    // blow and, while it lasts, each frame's turn and push. VIBE_TEST_SHAKE=<frame>,<trauma>: a blow at that frame.
    cam_shake::State view_shake_;
    cam_shake::Out   view_shake_out_;
    uint64_t         view_shake_frame_ = ~0ull;
    void      view_shake_add(float trauma, glm::vec3 dir, const char* why);
    // Water FX (water_fx.cpp): splashes (droplets + mist), ring waves fed
    // to the water shader, swimming state.
    struct WaterRipple { glm::vec2 xz; float age; float amp; };
    struct WaterDrop   { glm::vec3 pos, vel; float t, life, size; };
    struct WaterSplash { glm::vec3 pos; float t, scale, seed; };
    std::vector<WaterRipple> water_ripples_;
    std::vector<WaterDrop>   water_drops_;
    std::vector<WaterSplash> water_splashes_;
    bool  water_at(float x, float z) const;
    // The sea's swell at (x, z) now: the surface about water_level (m), the CPU twin of the
    // water shader's wt_swell (terrain_rm_water.glsl). 0 on lakes, the river, at the shore.
    float water_swell_height(float x, float z) const;
    // The water surface at (x, z): the sea's level with its swell, or the stream's own surface
    // where that stands higher (water_fx.cpp; engine/water_course.h).
    float water_surface_y(float x, float z) const;
    // The river's current at (x, z) (m/s, world x z): the CPU twin of the water shader's
    // (terrain_rm_water.glsl wt_river + the current block). 0 away from the river.
    glm::vec2 water_river_flow(float x, float z) const;
    // ... before the piers and rocks bend it (water_fx.cpp): what the shallow-water solver pulls toward.
    glm::vec2 water_course_flow(float x, float z) const;
    // The current that carries things: the shallow-water solver's (read back from the GPU, a few
    // frames late) inside its window round the camera, else water_river_flow (water_solver.cpp).
    // `ring` > 0: the mean round a ring of that radius - the free stream round a body, without the
    // water the body itself drags along (a wader was carried by his own wake).
    glm::vec2 water_flow_at(float x, float z, float ring = 0.0f) const;
    float water_surface_live(float x, float z) const;      // water_surface_y + the solver's wave there, as drawn (water_solver.cpp)
    // Spray and mist at the stream's falls, at rocks the water hits hard, off the sea's whitecaps
    // in a strong wind (water_spray.cpp; drawn by render_fx: droplets kind 4, mist kind 8).
    void tick_water_spray(float dt);
    void water_spray_fx(std::vector<Vertex>& drops, std::vector<Vertex>& mist, glm::vec3 eye, glm::vec3 cam_right, glm::vec3 cam_up);
    void water_fall_curtains(std::vector<Vertex>& out, glm::vec3 eye);
    // The river's sound: one source on the course nearest the listener (water_fx.cpp).
    void  tick_river_sound(float dt);
    void  add_water_ripple(float x, float z, float amp);
    void  spawn_water_splash(glm::vec3 pos, float scale);
    void  tick_water_fx(float dt);
    bool  player_swimming_ = false;
    // Environment driver (environment.cpp): day / night clock + weather.
    struct EnvBase {
        float sun_pitch_deg = 0, sun_yaw_deg = 0, sun_intensity = 0, atmosphere_intensity = 0;
        glm::vec3 sun_color{1.0f}, sky_color{1.0f};
        float cloud_coverage = 0, cloud_density = 0, cloud_speed = 0, fog_density = 0, grass_wind = 0;
        bool  auto_golden_hour = true;
    };
    // (the state of this is private to its own files: vk_engine/state/environment.h)
    struct EnvState;
    EnvState* env_ = nullptr;
    float weather_state_ = 0.0f, weather_target_ = 0.0f, weather_timer_ = 0.0f;
    bool  weather_init_ = false;
    // Footprints in the snow: a ring of the last 32 (the local player and, in multiplayer, the others).
    glm::vec4 footprints_[32]{};      // xy = world xz, z = heading, w = depth 0..1
    int       foot_next_ = 0;
    glm::vec3 foot_last_{1e9f};
    bool      foot_left_ = false;
    void update_footprints(float dt);
    void add_footprint(glm::vec3 pos, float yaw, bool left);
    // Weather as independent amounts (environment.cpp); a weather type is a target for all of them.
    struct Wx { float cover = 0.05f, overcast = 0.0f, rain = 0.0f, thunder = 0.0f, wind = 0.1f, fog = 0.0f,
                      snow = 0.0f, snowfall = 0.0f, dark = 0.0f; };
    struct WxPreset { const char* name; Wx wx; float hour; };
    static constexpr int kWxPresetCount = 11;
    static const WxPreset kWxPresets[kWxPresetCount];
    Wx    wx_cur_{}, wx_tgt_{};
    // Seasons: how much of each is showing (they cross-fade over the transition time).
    float season_w_[4] = { 0.0f, 1.0f, 0.0f, 0.0f };   // spring, summer, autumn, winter
    bool  season_init_ = false;
    float wx_clock_rate_ = 2.0f;      // game hours per second while a weather type turns the clock
    // Far plane and how far objects are drawn. 1500 m on the ground and up to 1 km altitude (unchanged);
    // from the air they grow, so trees and buildings stay visible below (world_render.cpp).
    float view_far_ = 1500.0f, object_far_ = 1450.0f;
    // The vertical field of view of the frame, degrees: 80, narrower while aiming (right mouse).
    // Everything that needs the angle reads this (projection, upscalers, level-of-detail maths).
    float view_fov_deg_ = 80.0f;
    float aim_zoom_ = 0.0f;                            // 0 .. 1, eased
    float rm_air_lod_k_ = 1.0f;        // scales the terrain march's LOD distances (world_render.cpp)
    int   veg_tlas_cache_season_ = -1; // season state the ray-traced vegetation records were made for
    int   wx_last_preset_ = -1;
    float wx_clock_target_ = -1.0f;   // hour the clock is being turned to (-1 = not)
    float cloud_shadow_at(glm::vec3 wp) const;
    glm::vec3 lightning_pos_{0.0f};                        // ground point of the current bolt
    float lightning_timer_ = 6.0f, lightning_t_ = -1.0f, lightning_seed_ = 0.0f;
    uint32_t rain_voice_[2]{};
    void  apply_environment(float dt);
    void  weather_shelter_init();                          // the shelter map round the player (weather_shelter.cpp): with the scene set
    void  weather_shelter_dispatch(VkCommandBuffer cmd);
    void  weather_shelter_destroy();
    void  env_swap_base();
    void  tick_rain_audio(float rain);
    const char* weather_name() const;
    float swim_ripple_acc_ = 0.0f;
    float swim_stroke_t_ = 0.0f;       // swim bob phase
    float player_water_prev_sub_ = 0.0f;
    void spawn_explosion(glm::vec3 pos, float size, bool ground);
    void tick_fx(float dt);
    // (the state of this is private to its own files: vk_engine/state/fx.h)
    struct FxState;
    FxState* fx_ = nullptr;
    static constexpr uint32_t kFxMaxVerts = 65536;
    void init_fx();
    void destroy_fx();
    void render_fx(VkCommandBuffer cmd);
    // (the state of this is private to its own files: vk_engine/state/spacejets.h)
    struct SpacejetState;
    SpacejetState* spacejet_ = nullptr;
    // Last-target HUD state (top-center damage indicator). Set when a
    // bullet damages a plane, decays over kTargetHudFade s. Decoupled
    // from the per-flight hp so the bar can outlive a kill (player still
    // sees "JET 0/3" briefly after the explosion).
    float last_target_hud_ttl_     = 0.0f;
    int   last_target_plane_hp_    = -1;
    int   last_target_plane_hp_max_ = 3;
    // Bright screen flash on plane kill. Set by combat.cpp when hp
    // hits 0, decayed in tick_spacejet, consumed by vk_ui.cpp's hud
    // draw to paint a fullscreen white overlay that fades out.
    float kill_flash_t_            = 0.0f;
    static constexpr float kKillFlashDuration = 0.35f;
    // Break-up pieces: the jet's geometry split spatially at load into
    // wings / nose / fuselage / tail (each keeps its per-material parts).
    // centroid_raw is in raw glTF space (before centre offset / scale).
    struct JetChunk {
        std::vector<SpacejetMesh> parts;
        glm::vec3 centroid_raw{0.0f};
        float     drag_vt = 120.0f;    // terminal velocity of this piece (m/s)
    };
    // Falling wreckage from mid-air break-ups. chunk >= 0: a JetChunk;
    // -1: small generic fragment (dark box). Ballistic with quadratic drag,
    // tumbling, smoking; pops on ground impact.
    struct JetDebris {
        int       chunk = -1;
        glm::vec3 pos{0.0f}, prev_pos{0.0f}, vel{0.0f};
        glm::mat3 rot{1.0f}, prev_rot{1.0f};
        glm::vec3 spin_axis{1.0f, 0.0f, 0.0f};
        float     spin_rate = 0.0f;   // rad/s
        float     scale = 1.0f;       // jet scale (chunks) / box size m (fragments)
        glm::vec3 dims{1.0f, 0.35f, 0.8f};          // fragment box proportions (x scale)
        glm::vec3 color{0.12f, 0.11f, 0.10f};      // fragment colour
        float     vt = 100.0f;        // terminal velocity
        float     t = 0.0f;
        bool      burning = false;
        uint32_t  id = 0;
        std::vector<glm::vec4> trail;   // xyz + birth time (smoke)
        bool      dead = false;
    };
    std::vector<JetDebris> jet_debris_;
    void spawn_jet_breakup(const SpacejetFlight& f);
    void tick_jet_debris(float dt);
    // Trees / bushes inside a ground blast are destroyed: hidden (scale 0
    // in the instance buffer), trunk collider disabled, RT list refreshed,
    // and the trunk thrown out as burning / smoking wood splinters.
    void blast_vegetation(glm::vec3 pos, float radius);
    // Dynamic crater (craters.cpp): bowl + rim pressed into the terrain
    // heightmap, propagated by REGION to the height textures, terrain mesh
    // vertices + BLAS refit, Jolt heightfield and scatter instances.
    void make_crater(glm::vec3 pos, float size);
    // Craters that last, holes in the road, the security centre (security_world.cpp; its state is that file's),
    // and the earth a bomb throws up (blast_dirt.cpp).
    void crater_note(glm::vec3 pos, float rc, float depth, bool stored);   // (make_crater) a new crater: the list, the hazard, the incident
    void craters_frame();                                                  // (tick_fx) the scene UBO's slots - the nearest to the eye - and the hazards
    void hazard_obstacles(std::vector<npc::Obstacle>& obs) const;          // (jeep.cpp npc_feed_obstacles) the holes near a road
    bool offroad_solid(glm::vec3 p, float r) const;                        // what stands off the road there (going round a hole)
    void security_report(int kind, glm::vec3 pos, float severity, float radius = 0.0f);   // THE ONE WAY IN for an incident (npc/security.h IncidentKind)
    void security_tick(float dt);                                          // (tick_fx) dispatch, the flares
    // WANTED (people/wanted_world.cpp, game/wanted.h, npc/armed.h; its state is that file's): the players' stars, the
    // police that hunt them, the armed people's fire. The host's (or a game alone) decides; a client is told.
    void wanted_crime(uint32_t who, int crime, glm::vec3 at);              // a crime by that player (game::wanted::Crime); who: net id, 0 alone
    void wanted_shot(uint32_t who, glm::vec3 origin, glm::vec3 dir);       // a shot of that player's: near people, near armed people
    void wanted_died(uint32_t who);                                        // that player died: his stars go
    void wanted_tick(float dt);                                            // (tick_fx) seen, decay, the hunt, arrests, the armed people's fire
    void wanted_event(const net::Event& e);                                // (multiplayer.cpp) Event NpcFire / Wanted from the host
    void wanted_player_hit(float dmg, glm::vec3 from, glm::vec3 dir);      // this machine's player hit by an NPC's shot
    bool sight_clear(glm::vec3 a, glm::vec3 b, float margin = 0.8f) const; // a line of sight: the static world, through see-through things (npc/armed.h line_seen)
    bool pkg_see_through(glm::vec3 p, glm::vec3 dir, float& through) const; // (package_stream.cpp) p on a see-through collider (`box .. see`): how far along dir to its far side
    bool pkg_collider_see(size_t i) const;                                  // (package_stream.cpp) the packages' collider i (pkg_colliders) is see-through
    // NAVIGATION (people/nav_glue.cpp, src/nav; docs/ARCHITECTURE.md "Navigation"; its state is that file's): the navmesh
    // thread, fed the players, the tiles' ground, the packages' bakes and the obstacles; the host's (or a game alone).
    void nav_tick(float dt);                                               // (npc_tick) feed it, the debug view's snapshot, its log
    void nav_debug_draw();                                                 // (the HUD's pass) VIBE_NAV_DEBUG: the mesh, the paths, cover
    npc::NavQuery* nav_query();                                            // the navmesh's queries (null: none yet) - the fight's, the people's
    struct PkgNav { std::string id, root, navmesh; glm::mat4 X{1.0f}; glm::vec4 plot{0.0f}; std::vector<glm::vec4> cars; std::vector<glm::vec3> probes; };      // (probes: the tops of its widest floors, in the chart - the bake's line-up check)      // (cars: x, y, z, yaw in the package's frame; w the yaw)
    void pkg_nav_list(std::vector<PkgNav>& out, bool probes = false) const;                    // (package_stream.cpp) the packages whose sidecar is in, with a baked navmesh
    bool blast_dirt(glm::vec3 pos, float size, bool on_road);              // (spawn_explosion) false: not done (too small, or off)
    void blast_dirt_tick(float dt);                                        // (tick_fx)
    void record_terrain_blas_refit(VkCommandBuffer cb, VkBuffer* scratch, VmaAllocation* scratch_alloc);
    void* veg_inst_mapped_ = nullptr;
    size_t veg_col_count_ = 0;
    void init_spacejet();
    void destroy_spacejet();
    void tick_spacejet(float dt);                 // move + spawn + despawn
    void tick_jet_audio(float dt);                // predictive flyby sounds
    void play_explosion_audio(glm::vec3 pos, float size);   // distance-modelled boom
    void play_aa_burst_audio(glm::vec3 muzzle, float start_s = 0.0f);   // distance-modelled AA burst recording
    void queue_distant_sound(int clip, glm::vec3 pos, float start_s, float gain, bool gated);
    float aa_burst_gate_t_ = 0.0f;     // s until another gun may start a recording
    float aa_burst_gate_level_ = 0.0f; // loudness of the recording holding the gate
    // AA reports waiting out their speed-of-sound delay (started only when
    // due, so a scheduled shot does not hold an audio voice).
    struct AaSound { float due; glm::vec3 pos; int clip; float vol, pitch, lpf; int order = 2; float start = 0.0f; };
    std::vector<AaSound> aa_sounds_;
    void tick_aa_sounds(float dt);

    // 60 dynamic crates: 100 still let the autodemo TDR (~2.4s on a 4080
    // even with the merged-static BLAS), so we drop further. The bottleneck
    // is per-pixel ray budget × in-flight projectiles + active dyn props,
    // not BLAS topology. Static-brush merge (see rt.cpp::bake_merged_static_blas)
    // already shrank static-side load; this caps the dynamic side.
    static constexpr int   kMaxDynProps    = 60;
    static constexpr float kSpawnInterval  = 0.4f;  // seconds between spawns
    float spawn_timer_ = 0.0f;
    uint32_t spawn_rng_state_ = 0xc0ffee42u;
    void spawn_random_box();

    // Reused buffer of "static brush AABBs + per-tick dynamic-box AABBs" so
    // the player can't walk through Jolt-driven boxes.
    std::vector<collision::AABB> tick_aabbs_;
    // Broadphase for the player tick: the static colliders (level, tree
    // trunks, voxel tower) within kNearRadius of near_static_center_.
    // Refreshed when the player has moved, the source lists changed size,
    // or every few ticks; tick_aabbs_ = this + the dynamic boxes.
    std::vector<collision::AABB> near_static_;
    glm::vec2 near_static_center_{1.0e9f, 1.0e9f};
    size_t    near_static_src_[2] = { SIZE_MAX, SIZE_MAX };
    int       near_static_age_ = 0;
    size_t    tick_static_count_ = 0;   // static prefix length of tick_aabbs_
    // The round ones (AABB::round: boulders, trunks; and the boulders in the water): left out of
    // the boxes above, the walker meets the upright capsule in each (game_loop.cpp, tri_collision.h).
    std::vector<collision::AABB> near_round_, tick_rounds_;
    // Per-dyn-prop AABB cache. Sleeping bodies reuse their last-computed
    // AABB instead of re-running the 8-corner mat-vec each physics tick.
    // At 100 dyn props × 6 ticks/frame × 8 corners that's ~5k mat-vec
    // per frame skipped once the bodies settle. Indexing matches
    // dyn_props_; the cached body_id catches FIFO-eviction renumbering
    // (front-erase shifts every other slot down by 1, so a slot's body
    // identity can change without size changing — without the body_id
    // check the cached AABB would describe a now-removed box and the
    // player would walk through the new occupant).
    struct DynTickAabb {
        collision::AABB aabb{};
        uint32_t body_id = 0;   // 0 = invalid / not populated
    };
    std::vector<DynTickAabb> dyn_tick_aabb_cache_;
    void rebuild_tick_aabbs();

    // Per-frame cache of dynamic-box render state. Computed once at the top of
    // draw() and reused by both rebuild_tlas() (instance writes) and
    // render_world() (frustum culling). Avoids the O(n×3) recomputation that
    // existed when each subsystem queried Jolt independently.
    struct DynRender {
        bool      valid = false;
        // body_id of the dyn_props_ entry this slot was populated from. Lets
        // rebuild_dyn_render_cache() validate the slot still maps to the same
        // body before reusing its cached transform across frames (slot
        // identity changes when boxes despawn / swap-remove reorders dyn_props_).
        uint32_t  body_id = 0;
        glm::mat4 world{1.0f};        // current-frame matrix from Jolt
        // Previous-frame world matrix. Future per-instance motion-vector pass
        // needs prev_world to reproject dynamic surfaces correctly (the
        // current TAA reprojection assumes a static world, which smears
        // trails behind moving boxes). Populated from the slot's previous
        // `world` value before each frame's recompute; equals `world` for
        // sleeping bodies (no motion) and for newly-created slots (no prior).
        glm::mat4 prev_world{1.0f};
        // Cached `world * scale(full_size)` and `prev_world * scale(...)`.
        // Hoisted out of the per-pass draw loops: render_world_depth_pass,
        // render_world_shadow_lr_pass, render_world (color) and rebuild_tlas
        // all need this and were each computing it from scratch -- 4-5
        // mat4 multiplies per dyn prop per frame become 1 (in rebuild_dyn_render_cache).
        glm::mat4 model{1.0f};
        glm::mat4 prev_model{1.0f};
        glm::vec3 aabb_min{0.0f};
        glm::vec3 aabb_max{0.0f};
    };
    std::vector<DynRender> dyn_render_cache_;
    void rebuild_dyn_render_cache();

    // Shooting state.
    int score_ = 0;
    float fire_cooldown_ = 0.0f;   // seconds remaining until next auto-fire shot
    float muzzle_flash_timer_ = 0.0f; // seconds of flash remaining
    float recoil_timer_ = 0.0f;       // seconds since last shot, for kick anim
    static constexpr float kMuzzleFlashDuration = 0.07f;   // ~4 frames @ 60fps
    static constexpr float kRecoilDuration      = 0.14f;   // total kick-then-return
    static constexpr float kRecoilStroke        = 0.05f;   // m of pull-back

    // After the player's tick: push any dynamic box the player is in contact
    // with. `pre_velocity` is the player's velocity *before* slide_move
    // clamped it — that's the velocity that would have continued into the box.
    void apply_player_pushes(glm::vec3 pre_velocity);

    enum class State { Playing, Paused };
    State state_ = State::Playing;
    bool prev_menu_key_ = false;
    bool prev_edit_key_ = false;   // edge-detect E to toggle terrain edit mode
    bool prev_wireframe_key_ = false; // edge-detect 9 to toggle terrain wireframe
    bool prev_brush_mode_prev_ = false;
    bool prev_brush_mode_next_ = false;
    VkDescriptorPool imgui_pool_ = VK_NULL_HANDLE;
    bool imgui_initialized_ = false;

    float pos_log_timer_ = 0.0f;

    // Per-frame draw stats (for HUD).
    int last_draw_static_ = 0;
    int last_draw_dyn_    = 0;
    int last_culled_      = 0;

    // Fixed-timestep physics state.
    float physics_accumulator_ = 0.0f;
    glm::vec3 prev_player_position_{};
    int last_physics_ticks_ = 0;
    float last_frame_dt_ = 0.0f;
    double frame_clock_s_ = 0.0;                 // glfwGetTime() where the frame's dt is measured
    // Time the clock has moved on and the simulation has not (a frame longer than it may
    // simulate: the 1/15 s limit, the limit on physics steps). The cars' network time stamps
    // are behind the clock by this much, so they stay the times of what was simulated; it
    // drains at 1 % of the time that passes (jeep_net_send).
    float  sim_debt_s_ = 0.0f;
    float ema_fps_ = 0.0f;
    // Rolling history for the Three.js-style HUD panels. Each frame
    // appends to the head; PlotLines reads the whole array.
    static constexpr int kStatsHistory = 80;
    float fps_history_[kStatsHistory] = {};
    float ms_history_[kStatsHistory]  = {};
    int   stats_history_head_ = 0;

    // --- Lighting / scene UBO ---
    VkBuffer scene_ubo_buffer_ = VK_NULL_HANDLE;
    VmaAllocation scene_ubo_alloc_ = nullptr;

    VkDescriptorPool scene_desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout scene_desc_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSet scene_desc_set_ = VK_NULL_HANDLE;

    // --- Ray tracing acceleration structures ---
    VkBuffer blas_buffer_ = VK_NULL_HANDLE;
    VmaAllocation blas_alloc_ = nullptr;
    VkAccelerationStructureKHR blas_ = VK_NULL_HANDLE;
    VkDeviceAddress blas_device_address_ = 0;

    // Second BLAS for the projectile cylinder mesh.
    VkBuffer cylinder_blas_buffer_ = VK_NULL_HANDLE;
    VmaAllocation cylinder_blas_alloc_ = nullptr;
    VkAccelerationStructureKHR cylinder_blas_ = VK_NULL_HANDLE;
    VkDeviceAddress cylinder_blas_device_address_ = 0;

    // Merged static-brush BLAS: every world_.brushes box pre-transformed into
    // world space and concatenated into a single triangle soup. One TLAS
    // instance covers the whole castle (vs ~190 small instances), which keeps
    // the TLAS small + reduces per-ray inter-instance traversal overhead.
    // Materials are looked up per-primitive in cube.frag using
    // gl_PrimitiveID / 12 (12 tris per cube) — see kStaticBlasInstSentinel.
    Mesh merged_static_mesh_{};
    VkBuffer merged_static_blas_buffer_ = VK_NULL_HANDLE;
    VmaAllocation merged_static_blas_alloc_ = nullptr;
    VkAccelerationStructureKHR merged_static_blas_ = VK_NULL_HANDLE;
    VkDeviceAddress merged_static_blas_device_address_ = 0;
    uint32_t merged_static_brush_count_ = 0;

    // Phase 1 terrain BLAS: a single full-resolution mesh used by the
    // RT path (shadows / GI / AO see crisp ground regardless of raster
    // LOD). Raster goes through the quadtree CLOD path below — the
    // vertex shader fetches the same heightmap this mesh is built from.
    Mesh terrain_mesh_{};
    VkBuffer terrain_blas_buffer_ = VK_NULL_HANDLE;
    VmaAllocation terrain_blas_alloc_ = nullptr;
    VkAccelerationStructureKHR terrain_blas_ = VK_NULL_HANDLE;
    VkDeviceAddress terrain_blas_device_address_ = 0;
    glm::vec3 terrain_color_ = glm::vec3(0.45f, 0.42f, 0.32f);

    // Quadtree CDLOD raster terrain (Decima-style, vertex-free). One
    // shared grid patch drawn instanced over CPU-selected quadtree
    // nodes; terrain.vert fetches height from the heightmap texture.
    Mesh terrain_clod_patch_{};                 // shared K² grid + skirt
    ClodHeightPyramid terrain_clod_pyramid_{};  // node AABB min/max heights
    std::vector<ClodNode> terrain_clod_nodes_;  // this frame's selection
    // Per-frame instance buffer ring (host-visible, kFrameOverlap slots).
    // Layout per frame slot: [camera-culled instances][shadow-culled
    // instances] — counts tracked below, draws bind with byte offsets.
    VkBuffer      terrain_clod_inst_buf_   = VK_NULL_HANDLE;
    VmaAllocation terrain_clod_inst_alloc_ = nullptr;
    void*         terrain_clod_inst_map_   = nullptr;
    uint32_t      terrain_clod_cam_count_    = 0;
    uint32_t      terrain_clod_shadow_count_ = 0;
    uint32_t      terrain_clod_cam_offset_    = 0;   // bytes, this frame
    uint32_t      terrain_clod_shadow_offset_ = 0;   // bytes, this frame
    static constexpr uint32_t kClodMaxInstances = 4096;  // per list
    void init_terrain_clod();
    void destroy_terrain_clod();
    // Selects quadtree nodes + fills this frame's instance ranges.
    // Camera list culled by current_frame_view_.frustum, shadow list by
    // the sun_shadow_light_vp_ frustum.
    void update_terrain_clod_instances();
    // Fills the shared heightmap-mapping push-constant slots (emissive)
    // used by terrain.vert / terrain_shadow.vert.
    glm::vec4 terrain_clod_hm_params() const;

    // Instanced grass — one shared blade mesh + per-blade transforms.
    // Built once at level load via build_grass(). Pipeline is separate
    // from the cube pipeline because grass uses its own (cheap) shading
    // path — no RT shadows or GI per blade.
    GrassMesh grass_{};
    VkPipeline       grass_pipeline_       = VK_NULL_HANDLE;
    VkShaderModule   grass_vert_module_    = VK_NULL_HANDLE;
    VkShaderModule   grass_frag_module_    = VK_NULL_HANDLE;
    void init_grass_pipeline();
    void destroy_grass_pipeline();

    // Ground clutter (AAA Phase 3): instanced procedural rocks/pebbles
    // scattered by splat-style rules. Same pipeline pattern as grass.
    ScatterSet scatter_{};
    // Castle road (gate -> valley). Built in init_world before the
    // heightmap is cached; drives carving, grass/scatter keep-out and
    // the terrain shader road polyline (SceneUBO road_pts).
    Road castle_road_{};
    // Sites: the planet's hand-made places other than home (vk_engine/sites.cpp explains).
    // The engine holds one site's content at a time, in this slot.
    SiteStore site_store_;                       // where their descriptions come from (engine/site_store.h)
    int       site_loaded_ = -1;                 // the site whose content the slot holds (-1: none)
    uint32_t  site_gen_ = 0;                     // counts the slot's changes (the ray-tracing structure is rebuilt on one)
    int       site_near_ = -1;                   // the nearest site, and how far over the ground (m)
    double    site_near_dist_ = 1e12;
    std::vector<int> site_nearby_idx_;           // the sites the landscape knows now (globe::sites_nearby)
    double    site_retry_at_ = 0.0;              // a missing description is looked for again from then
    int       site_missing_logged_ = -1;
    Road      site_road_{};                      // its street
    glm::vec3 site_center_{0.0f};                // its centre, in its chart
    std::vector<collision::AABB> site_cols_;     // its colliders
    std::vector<glm::vec2> site_phys_xz_;        // ... as given to the physics world (for taking them out again)
    size_t    site_lamp0_ = 0;                   // its lanterns: lamp_lights_ from here on
    void      init_sites();
    void      update_sites();
    bool      load_site(int k);
    void      unload_site();
    void      destroy_sites();
    bool      site_here() const;                 // the slot's content exists where the engine is now
    void      place_house(game::Level& lv, glm::vec3 hp);    // (rocket.cpp)
    void      place_house_path(glm::vec3 hp);                // (rocket.cpp) the control house's slab and path
    std::vector<glm::vec4> room_lights_;         // rooms' ceiling lamps of buildings in the home world (position, strength): lit day and night
    void      place_office();                    // (rocket.cpp) the pavilion by the launch pad
    void      place_gasstation();                // (rocket.cpp) the service station on the coast highway (tools/gasstation)
    void      place_beach();                     // (places/beach.cpp) Shoreside's beach and its bar (tools/beach)
    void      place_packages();                  // (places/place_packages.cpp) every place package's model and sidecars (engine/place_package.h)
    void      place_race_track();                // (places/race_track.cpp) the dirt race track's pieces, paddock and ground tiles (assets/world/home.track)
    // Shelters: what has a roof - a box on the ground plan and the roof's height. Rain and snow
    // do not fall inside them (fx.cpp) and nothing in them gets wet or snowed on (the shaders:
    // scene_sheltered). shelters_: home's; site_shelters_: the loaded site's (sites.cpp).
    struct Shelter { glm::vec2 lo{0.0f}, hi{0.0f}; float top = 0.0f; float clear = 0.0f; };      // (clear: metres round it of paved ground kept clear of snow - the station's forecourt, the airfield's aprons: scene_ubo.glsl scene_cleared)
    std::vector<Shelter> shelters_, site_shelters_;
    void      shelters_near(glm::vec3 eye, float reach, std::vector<Shelter>& out, size_t max_n) const;
    glm::vec3 office_pos_{0.0f};
    glm::vec3 launch_gate_{0.0f};        // the launch site's gate on its access road (rocket.cpp place_parking): its guards' site
    glm::vec3 station_pos_{0.0f};
    // Level, paved places a vehicle drives on that are not the terrain: a rectangle with its
    // height at x0 and at x1 (a ramp when they differ). The vehicle's ground is the higher of
    // the terrain and these (jeep.cpp); round each the ground comes up to it over a metre.
    struct DrivePad { float x0, z0, x1, z1, h0, h1; };
    std::vector<DrivePad> drive_pads_;
    std::vector<glm::vec4> parking_bays_;        // the car park's bays: x, y, z of the middle, w = yaw
    void      place_parking();
    void      place_bridges();                   // (bridges.cpp)
    void      place_castle_parking();            // (rocket.cpp) the car park at the castle lane's end
    std::vector<glm::vec4> home_grass_mown_;     // ... and where it is MOWN: a garden's lawn, a green (the same rectangles; short turf - veg_stream.cpp, tuft_place.comp)
    std::vector<glm::vec4> home_grass_cuts_;     // home's chart: where no grass may grow beyond the home tile (min x, min z, max x, max z)
    // Fields of the flowering meadow (plant_gpu.cpp, tuft_place.comp; at most four): x, z of the
    // middle, radius, how frayed the edge is (m). It grows there wherever the short grass does.
    std::vector<glm::vec4> flower_fields_;
    void      travel_to_site(int k);
    std::vector<int> sites_by_distance(int max_n) const;
    glm::vec4 site_uniform(glm::vec4* shape = nullptr) const;
    void      site_labels_hud();
    std::vector<glm::vec3> lamp_lights_;   // road lantern positions (point lights)
    // Castle mesh parts (round towers, roofs, gate arch) from
    // Level::meshes, lifted to the plateau. Raster through the world
    // pipeline in "static mesh" mode (grass_params.w = -1: UV texturing,
    // no box-only paths); one BLAS each, added to the TLAS every rebuild.
    struct CastleMeshGpu {
        Mesh mesh{};
        int tex_albedo = -1, tex_normal = -1;
        glm::vec3 tint{1.0f}, fallback{0.6f};
        glm::vec3 bmin{0.0f}, bmax{0.0f};
        bool triplanar = false, sway = false;
        float uv_scale = 1.0f;
        float relief = 1.0f;
        float uv_per_m = 0.0f;        // texture repeats per metre of its surface, from its own uvs (make_mesh_part; 0 = not measured): texture streaming's need
        float ssdm = 0.0f;            // screen-space displacement: how far its stones stand out (m), 0 = none (ssdm.cpp)
        int   rock_piece = -1;        // a rock formation: its piece of the kit (the bake's layers: rock_bake.cpp), -1 = not one
        glm::vec4 emissive{0.0f};     // rgb, a = 1 full-emissive
        float show_m = 0.0f;          // LevelMesh::show_m: fine detail, drawn only within this many metres (part_lod.h)
        float point_lamp = 0.0f;      // LevelMesh::point_lamp: lamps of this size (m) with their own glow sprite
        VkAccelerationStructureKHR blas = VK_NULL_HANDLE;
        VkBuffer blas_buf = VK_NULL_HANDLE;
        VmaAllocation blas_alloc = nullptr;
        VkDeviceAddress blas_addr = 0;
        int      cl_part = -1;                 // static cluster LOD (cluster_draw.cpp): part number, -1 = drawn whole
        // Where the part is: its vertices are in the coordinates it was made in, and this
        // carries them to the engine's coordinates now. Identity for what is made where it
        // stands; a shift by whole tiles for what was made before the engine re-centred
        // (highway_furniture.cpp) - so a re-centre moves a part instead of making it again.
        // bmin / bmax are in the engine's coordinates now (shifted with it).
        glm::mat4 xf{1.0f};
        glm::mat4 xf_prev{1.0f};      // where it was a frame ago (motion vectors): = xf for what stands still
        uint32_t cl_count = 0, cl_cmd_base = 0;
        // Coarser levels made beforehand (engine/mesh_lod.h): index lists over the same vertices, after the
        // mesh's own in its index buffer (first index, count), each with the error it makes (m). 0 levels: none.
        uint32_t lod_first[8] = {}, lod_count[8] = {};      // (8 = kMeshLods)
        float    lod_error[8] = {};
        int      lod_levels = 0;
        // The level the camera's passes show and the one it is fading from (dithered cross-fade, mesh_part_cull.cpp):
        // -1 the mesh itself, -2 none yet; lod_since the frame the change began, lod_seen the last frame it was picked.
        mutable int      lod_shown = -2, lod_from = -2;
        mutable uint64_t lod_since = 0, lod_seen = 0;
        // This frame's command slot of the GPU part cull (mesh_part_cull.cpp): valid while cull_frame == frame_number_.
        mutable uint32_t cull_slot = 0;
        mutable uint64_t cull_frame = ~0ull;
        // Its command slot in the sun shadow map's GPU cull (same file): valid while shadow_frame == frame_number_.
        mutable uint32_t shadow_slot = 0;
        mutable uint64_t shadow_frame = ~0ull;
        // The frame its group's far card stands in for it (part_impostor.cpp): the camera's passes skip it then.
        mutable uint64_t imp_frame = ~0ull;
    };
    std::vector<CastleMeshGpu> castle_meshes_;
    // The site's mesh parts (the slot: sites.cpp); what was the site's before, waiting to be
    // freed (frames in flight may still draw or trace it); and every part to draw this frame.
    std::vector<CastleMeshGpu> site_meshes_;
    // Far landmarks (vk_engine/landmarks.cpp): parts that are always there, placed each frame from home coordinates.
    std::vector<CastleMeshGpu> landmark_parts_;
    std::vector<std::pair<glm::vec3, glm::vec3>> landmark_box_;      // each part's bounds in home coordinates
    glm::vec3 landmark_home_{0.0f};
    bool      landmark_placed_ = false;
    void init_landmarks();
    void destroy_landmarks();
    void landmark_parts(std::vector<const CastleMeshGpu*>& out);
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> site_retired_;
    std::vector<const CastleMeshGpu*> mesh_parts_now_;
    const std::vector<const CastleMeshGpu*>& mesh_parts_now();
    // The list is made once a frame (mesh_parts_frame_), in groups of neighbours that stand together, each with
    // the box round its parts (castle_mesh.cpp): a pass tests a group's box before it walks its parts.
    struct MeshPartGroup { uint32_t first = 0, count = 0; glm::vec3 bmin{0.0f}, bmax{0.0f}; bool keep = false; };      // (keep: a lamp among them - never "too small")
    std::vector<MeshPartGroup> mesh_part_groups_;
    uint64_t mesh_parts_frame_ = ~0ull;
    const std::vector<MeshPartGroup>& mesh_part_groups();
    // Of mesh_parts_now: the parts that can move (aircraft, cars, cockpit, bus), sorted - kept out of
    // the cached sun shadows (sun_shadow.cpp, ground_sun.cpp) and of the TLAS's still-caster bit 0x40.
    std::vector<const CastleMeshGpu*> mesh_parts_moving_;
    bool mesh_part_moves(const CastleMeshGpu* gp) const;
    CastleMeshGpu make_mesh_part(const game::LevelMesh& lm);
    void destroy_mesh_parts(std::vector<CastleMeshGpu>& parts);
    // What breaks beside the road: signs, lamps, posts, the track's boards and bales (2026-12-04; places/roadside_break.cpp,
    // its state vk_engine/state/roadside_break.h, the rules engine/prop_break.h; docs/ARCHITECTURE.md "What breaks beside the road").
    struct RoadBreakState;
    RoadBreakState* rbreak_ = nullptr;
    void rbreak_tick(float dt);                                              // cars that strike things, the loose pieces (from hw_objects_poll)
    bool rbreak_bolt(glm::vec3 a, glm::vec3 seg, float& t_best, uint8_t* mat = nullptr);            // a bolt's way since the last step (combat.cpp): true when it struck one first; *mat: what it struck (impact_sparks::Mat)
    void rbreak_blast(glm::vec3 pos, float radius);                         // a blast throws down what stands near it (fx.cpp spawn_explosion)
    void rbreak_parts(std::vector<const CastleMeshGpu*>& out) const;        // the loose pieces, drawn and traced (castle_mesh.cpp mesh_parts_now)
    void rbreak_told(uint32_t to, const float* a, const float* b, float v, uint32_t from);      // another machine's Event PropBreak (multiplayer.cpp)
    void rbreak_join_collect(join_state::Extra& x) const;      // what fell or went dark this session, for a late joiner (multiplayer.cpp)
    void rbreak_join_apply(const join_state::Extra& x);         // (a late joiner: the host's word of it)
    void rbreak_destroy();
    void hw_chunk_remake(int id);                                           // a roadside chunk made (again): highway_furniture.cpp
    // Breakable glass and the weapons' lenses (glass.cpp; its state is private to it:
    // vk_engine/state/glass.h; docs/ARCHITECTURE.md "Breakable glass").
    struct GlassState;
    GlassState* glass_ = nullptr;
    void glass_destroy();
    void glass_tick(float dt);
    int  glass_adopt(int level_mesh);                    // looks at a glass part of the level: its panes, its colliders
    // A place package's glass (2026-12-10): prepared on the worker that reads its file (glass_prep_package: the file's
    // glass group and its other triangles near it -> sheets and panes), taken when the part is on the card, forgotten
    // when the file is given back (render/glass.cpp; places/package_stream.cpp).
    int  glass_adopt_package(const CastleMeshGpu* gpu, void* prep_out, glm::vec3 base);      // (base: where the package stands in home coordinates - its colliders are found there; its glass is kept from it)
    void glass_forget_package(const CastleMeshGpu* gpu);
    int  glass_take(void* prep_out, const CastleMeshGpu* gpu, glm::vec3 bmin, glm::vec3 bmax, glm::vec3 tint, bool pkg, double t_begin);
    void pkg_glass_collider(size_t i, const collision::AABB& box, bool glass);      // (package_stream.cpp: a glass sheet's box in the packages' colliders - moved, and out of the physics' group or back)
public:
    static std::shared_ptr<void> glass_prep_package(const game::LevelMesh& glass, std::vector<glm::vec3>&& near_tris);      // (any thread; render/glass.cpp)
private:
    bool glass_ray(glm::vec3 a, glm::vec3 b, glm::vec3 dir, float energy, bool break_out = false);   // a bolt's way against the glass
    void glass_hit(int part, int pane, glm::vec2 uv, glm::vec3 at, glm::vec3 dir, float energy);
    void glass_burst(int part, int pane, glm::vec3 at, glm::vec3 dir);
    void glass_blast(glm::vec3 pos, float radius);
    void glass_sound(int kind, glm::vec3 at);
    void glass_player_colliders(std::vector<collision::AABB>& out) const;
    bool glass_draws(const CastleMeshGpu* gp) const;     // the glass pass draws this part pane by pane (glass_draw_part)
    void glass_draw_part(VkCommandBuffer cmd, const CastleMeshGpu* gp, const glm::mat4& vp);
    void glass_shard_verts(std::vector<Vertex>& out) const;
    void glass_lens(const ViewmodelMesh& vm, const glm::mat4& model, const glm::mat4& vp, bool own, bool rifle);
    bool glass_lenses_pending() const;
    void glass_draw_lenses(VkCommandBuffer cmd);
    VkImage glass_lens_hr_target(VkImageView* view = nullptr) const;   // the upscaler's output the lenses go into (none: before the upscaler)
    void glass_lens_hr_init();
    void glass_draw_lenses_hr(VkCommandBuffer cmd);     // after the upscaler, at the output's resolution
    void wv_nf_invalidate();                     // (veg_stream.cpp) the near ground is baked again
    void wv_ground_changed(glm::vec2 c, float radius);      // (veg_stream.cpp) the ground there changed: the woods' cells are made again
    void wv_rechart(const globe::Chart& from, const globe::Chart& to, const globe::Chart* from_ptr);       // (veg_stream.cpp) the streamed woods carried into another chart
    // The engine's coordinates have just shifted by whole tiles (old = new + s): what the
    // renderer remembers of the last frame in coordinates is shifted with them, so that
    // nothing reads the shift as motion (rocket.cpp globe_shift_history).
    void globe_shift_history(glm::dvec2 s);
    // The launch site and its rocket (vk_engine/rocket.cpp).
    struct RocketTrailPt { glm::vec3 p; float t; float alt; glm::vec3 v; };
    struct Rocket {
        RocketSim sim;
        int    stage = 0;                    // 0 on the mount, 1 counting down, 2 flying, 3 lost
        float  countdown = 0.0f;             // s to lift-off
        int    beep_at = 0;
        float  button_t = 0.0f;
        double acc = 0.0;                    // simulation time owed
        float  warp = 1.0f;                  // how much faster than the clock the flight runs
        double px = 0.0, py = 0.0, pux = 0.0, puy = 1.0;     // the step before (drawn between the two)
        glm::dvec3 planet_pos{0.0}, planet_axis{0.0, 1.0, 0.0};     // base centre and axis in the planet frame (m from the centre)
        const globe::Chart* last_chart = nullptr;
        glm::dvec3 rel{0.0};                 // from the eye
        globe::Chart saved_chart;
        glm::dvec3 pos{0.0}, prev_pos{0.0};  // base centre, in the engine's coordinates (see tick_rocket)
        glm::vec3  axis{0.0f, 1.0f, 0.0f}, prev_axis{0.0f, 1.0f, 0.0f};
        bool   first = true;
        float  alt = 0.0f;
        float  thr_vis = 0.0f;               // the exhaust as drawn, 0..1
        float  landed_t = 0.0f;
        std::vector<RocketTrailPt> trail;
        float  trail_acc = 0.0f;
        float  pad_smoke_t0 = -1.0f, pad_smoke_end = -1e9f, pad_smoke_k = 0.0f;
        uint32_t voice[2]{};
        bool   test_done = false;
        double test_skip = 0.0;
        // The rocket camera (C): the view rides beside the rocket; the mouse turns it round.
        bool   cam = false;
        float  cam_az = 2.5f, cam_el = 0.22f;
        float  cam_yaw = 0.0f, cam_pitch = 0.0f;         // what the camera was set to last frame
        glm::vec3 saved_pos{0.0f};
        float  saved_yaw = 0.0f, saved_pitch = 0.0f;
        bool   saved_fly = false;
        bool   cam_far_side = false;                     // past the planet's far side (the map position wraps there)
        float  los_t = -100.0f;                          // when the picture was lost there
        // Multiplayer (Event::Rocket): the machine whose button started it tells the others the count
        // and the flight's own time; theirs follow (the flight is a fixed-step simulation, the same
        // everywhere: only its clock is sent).
        bool   net_owner = false;
        float  net_sync_t = 0.0f;                        // s until the next word to the others
        uint32_t net_from = 0;                           // whose launch this machine follows (0: its own / none)
    };
    bool prev_cam_key_ = false;
    // The globe (engine/globe.h; vk_engine/rocket.cpp): the player's chart follows them round the planet.
    bool wv_nf_ok() const;
    float veg_lod_res_scale() const;
    void record_nf_upload(VkCommandBuffer cmd, uint32_t slot);
    bool globe_moved_player_ = false;                    // a re-anchoring changed the player's coordinates this frame
    void globe_update();                                 // re-anchor when the player has left the chart's reach
    void globe_enter(const struct GlobeChartRef& c);     // move the player (same place on the planet) into another chart
    void globe_go_home();                                // ... into home's chart (before anything sets home coordinates)
    glm::dvec3 globe_planet_pos(glm::vec3 p) const;      // a chart position in the planet frame (m from the centre)
    void rocket_toggle_camera();
    Rocket rocket_;
    std::vector<CastleMeshGpu> rocket_parts_;
    std::vector<int>           rocket_part_glow_;
    glm::vec3 launch_pad_{0.0f}, launch_house_{0.0f}, launch_button_{0.0f};
    bool      launch_site_placed_ = false;
    struct RocketFxStrip { std::vector<glm::vec3> p; std::vector<float> w, a; glm::vec3 tint{1.0f}; int kind = 0; };   // 0 smoke, 1 glow
    struct RocketFxFlash { glm::vec3 pos; float r; glm::vec3 tint; };
    void place_launch_site();
    void init_rocket_meshes();
    void destroy_rocket();
    void tick_rocket(float dt);
    bool rocket_button_in_reach() const;
    bool rocket_press_button();
    bool rocket_view(glm::dvec3 pos, glm::vec3 axis, glm::vec3 eye, glm::mat4& model, float& scale, glm::vec3* rel_out = nullptr) const;
    void draw_rocket(VkCommandBuffer cmd, const glm::mat4& vp, const glm::mat4& prev_vp, bool depth_only, VkPipelineLayout shadow_layout);
    void rocket_build_fx(glm::vec3 eye, float px_ang, std::vector<RocketFxStrip>& strips, std::vector<RocketFxFlash>& flashes) const;
    void draw_rocket_hud();
    // Anti-aircraft vehicles (vk_engine/aa.cpp, model in engine/aa_vehicle.cpp).
    struct AaVehicle {
        glm::vec3 pos{0.0f};
        float body_yaw = 0.0f, turret_yaw = 0.0f, gun_pitch = 0.0f, radar_spin = 0.0f;
        float prev_turret_yaw = 0.0f, prev_gun_pitch = 0.0f, prev_radar_spin = 0.0f;
        float cooldown = 0.0f, fire_acc = 0.0f, flash_t = 0.0f, snd_next = 0.0f;
        int   rounds_left = 0;
        int   barrel = 0, flash_barrel = 0;
        // kind 1 = missile launcher: lock-on timer, rails still loaded (bit
        // per rail), reload countdown once empty.
        int   kind = 0;
        float lock_t = 0.0f, reload_t = 0.0f;
        uint32_t rails = 0xFu;
        uint32_t lock_id = 0xFFFFFFFFu;
    };
    // Surface-to-air missile in flight (aa.cpp): boost, lead-pursuit homing
    // with a turn-rate limit, proximity fuse, smoke trail.
    struct SamMissile {
        glm::vec3 pos{0.0f}, prev_pos{0.0f};
        glm::vec3 dir{0.0f, 1.0f, 0.0f}, prev_dir{0.0f, 1.0f, 0.0f};
        float speed = 0.0f, t = 0.0f, lost_t = 0.0f, trail_acc = 0.0f;
        uint32_t target_id = 0xFFFFFFFFu;
        bool dead = false;
        bool will_decoy = false;        // this seeker falls for the flares
        bool flared = false;            // target already reacted
        uint32_t flare_id = 0;          // flare being chased (0 = none)
        std::vector<glm::vec4> trail;   // xyz + birth time
    };
    // Decoy flares dropped by a jet with a missile closing in.
    struct Flare { glm::vec3 pos{0.0f}, vel{0.0f}; float t = 0.0f, life = 3.5f; uint32_t id = 0; };
    std::vector<Flare> flares_;
    uint32_t flare_next_id_ = 1;
    std::vector<SamMissile> sam_missiles_;
    std::vector<CastleMeshGpu> sam_missile_parts_;
    glm::vec3 sam_rail_[4]{};
    std::vector<int> aa_part_vtype_;     // 0 gun vehicle, 1 missile launcher (per aa_parts_ entry)
    void tick_sam(float dt);
    glm::mat4 sam_missile_model(glm::vec3 pos, glm::vec3 dir) const;
    struct AaRound { glm::vec3 pos{0.0f}, prev{0.0f}, vel{0.0f}; float t = 0.0f; bool dead = false; };
    // Screen-space displacement mapping (vk_engine/ssdm.cpp).
    struct SsdmImage { VkImage image = VK_NULL_HANDLE; VmaAllocation alloc = nullptr; VkImageView view = VK_NULL_HANDLE; };
    // (the state of this is private to its own files: vk_engine/state/ssdm.h)
    struct SsdmState;
    SsdmState* ssdm_ = nullptr;
    bool ssdm_ready_ = false, ssdm_failed_ = false, ssdm_first_use_ = true;
    bool init_ssdm();
    void destroy_ssdm();
    void create_ssdm_targets();
    void destroy_ssdm_targets();
    bool ssdm_active() const;                  // on this frame? (the parts it displaces are then drawn without parallax relief)
    bool ground_ssdm_active() const;           // ... and the raymarched ground with it? (ssdm.cpp; the terrain shader then writes its height)
    bool render_ssdm(VkCommandBuffer cmd);     // mid world pass; true = the pass was interrupted (bindings are to be restored)
    glm::vec3 bridge_a_{0.0f}, bridge_b_{0.0f};   // the stone bridge over the river (world.cpp); deck ends
    bool      bridge_placed_ = false;
    size_t    bridge_col_begin_ = 0, bridge_col_end_ = 0;      // its colliders in world_.aabbs
    // world_.meshes index -> castle_meshes_ index (-1: not drawn), for world_.loose.
    std::vector<int> castle_of_level_mesh_;
    // Lamp posts / gravestones whose ground was blown away: gone, a physics body falls instead.
    void drop_loose_objects(glm::vec3 pos, float radius);
    glm::vec3 church_pos_{0.0f};           // chapel site (world.cpp); y = pad height, valid when church_placed_
    bool      church_placed_ = false;
    std::vector<glm::vec3> outposts_;    // outpost tower base points (world.cpp)
    std::vector<AaVehicle> aa_;
    std::vector<AaRound>   aa_rounds_;
    std::vector<CastleMeshGpu> aa_parts_;
    std::vector<int>       aa_part_kind_;
    glm::vec3 aa_model_pivots_[2][3]{};
    glm::vec3 aa_muzzle_[2]{};
    uint32_t  aa_rng_ = 0xF1A7u;
    void place_aa_vehicles(const Heightmap& hm);
    void init_aa_meshes();
    void destroy_aa();
    void tick_aa(float dt);
    void aa_part_models(const AaVehicle& v, bool prev, glm::mat4 out[4]) const;
    void draw_aa(VkCommandBuffer cmd, const glm::mat4& vp, const glm::mat4& prev_vp,
                 const Frustum& fr, bool depth_only, VkPipelineLayout shadow_layout);
    // GPU-driven vegetation + rocks (vk_engine/vegetation.cpp).
    std::vector<VegArchetype> veg_arch_;
    std::vector<VegInstance>  veg_inst_cpu_;
    // World vegetation (vk_engine/veg_stream.cpp): trees and bushes beyond the home tile, in
    // streamed 128 m cells. Their instances live in a pool of kWvPool slots inside the
    // instance buffer, at [veg_world_first_, +kWvPool) - after the home tile's ordinary
    // instances, before the clustered rocks.
public:
    struct WvState;
private:
    static constexpr uint32_t kWvPool = 180000;
    WvState*  wv_ = nullptr;
    uint32_t  veg_world_first_ = UINT32_MAX;
    std::vector<collision::AABB> lane_rock_cols_; // the castle lane's dry-stone wall, for a walker (lane_edge.cpp; set in highway_furniture.cpp)
    std::vector<collision::AABB> wv_cols_;       // trunk colliders of the cells around the player
    uint32_t  wv_quota(size_t arch) const;       // pool slots one archetype may use (its visible lists are sized for it)
    void      wv_insert_pool();                  // (after the instance list was built / rebuilt)
    void      wv_reset();                        // every cell re-applies (the buffers were re-made)
    void      wv_update(glm::vec3 eye);
    void      wv_shutdown();
    void      wv_nf_poll();                      // the baked ground around the camera for the world's grass (frame start)
    // The highways' field (highway_field.cpp): baked round the camera, uploaded with the frame.
    void      hw_poll();
    void      record_hw_upload(VkCommandBuffer cmd, uint32_t slot);
    void      hw_shutdown();
    // The launch site's lights (assets/rocket/site.lights, written by tools/rocket/make_rocket.py):
    // kind 0 = floodlight (dir: where it points), 1 = red obstruction light, 2 = a flashing one.
    struct PadLight { int kind = 0; glm::vec3 pos{0.0f}, dir{0.0f, -1.0f, 0.0f}; };
    std::vector<PadLight> pad_lights_;
    void      hw_shift(glm::dvec2 s);            // the field's window after a shift by whole tiles (old = new + s): moved, not baked again
    // What stands beside a highway (highway_furniture.cpp): streamed - a stretch's objects are
    // made when the camera comes near and freed when it has left.
    void      hw_objects_poll();
    void      hw_objects_destroy();
    // Rock formations (vk_engine/rock_formations.h: the kit and the rule; rock_formations_gpu.cpp:
    // which are drawn at which level, their colliders; state in state/rock_formations.h).
    struct RockfState;
    RockfState* rockf_ = nullptr;
    // The mart's goods (vk_engine/shop_goods.cpp, state/shop_goods.h): its shelves filled from the
    // goods kit, merged into a few parts per level of detail, made near the station, freed away.
    struct ShopState;
    ShopState* shop_ = nullptr;
    void      shop_poll();
    void      shop_parts(std::vector<const CastleMeshGpu*>& out) const;
    bool      shop_owns(const CastleMeshGpu* g) const;
    void      shop_destroy();
    // Garden and house plants (vk_engine/garden_world.cpp, state/garden.h, engine/garden.h): the
    // buildings' planters and pots (.col lines) planted with the foliage generator's garden archetypes.
    struct GardenState;
    GardenState* garden_ = nullptr;
    bool      garden_line(const char* line, glm::vec3 base);           // a .col line: true if it was a planter / pot / plant
    void      garden_instances(std::vector<VegInstance>& out) const;   // appends them as vegetation instances
    bool      garden_instance(const garden::Spot& s, VegInstance& vi) const;      // one plant (a far package's: veg_stream.cpp wv_plants_set)
    void      garden_destroy();
    // The airfield north of the river (vk_engine/airfield.cpp, state/airfield.h; its ground: engine/
    // airfield.h): the model streamed in near it, its colliders and lights, the aircraft based there.
    struct AirfieldState;
    AirfieldState* airfield_ = nullptr;
    void      airfield_init();
    void      airfield_poll();
    void      airfield_parts(std::vector<const CastleMeshGpu*>& out) const;
    void      airfield_destroy();
    const std::vector<collision::AABB>& place_colliders(const char* id) const;      // (package_stream.cpp: a place package's colliders by its id)
    bool      place_drawn_near(const char* id) const;
    // THE PLACE PACKAGES' COLLIDERS, A SET OF THEIR OWN (2026-12-09, step F): the boxes of the packages whose sidecars
    // are in - those within reach of the player, read when they come within it. Everything that asks the level's
    // list (world_.aabbs) for what is solid asks this one too; `gen` changes when the set does.
    const std::vector<collision::AABB>& pkg_colliders() const;
    const std::vector<collision::AABB>& pkg_colliders_own() const;      // ... in the packages' own terms (home coordinates), whatever the chart: what pkg_glass_collider numbers and writes
    uint64_t  pkg_colliders_gen() const;
    bool      pkg_stream_arrive(const std::string& folder);      // a package that arrives while the game runs (a server's): package_stream.cpp
    void      pkg_arrive_poll();      // (package_stream.cpp: an arrival prepared on a worker is put in place)
    bool      pkg_slot_add(const void* record);                  // (a place_package::Record)
    void      pkg_lists_sync();                                  // (package_stream.cpp) the sidecars' roofs, pads, grass cuts, beds and walks in the chart the engine is in
    uint64_t  pkg_lists_gen() const;                             // ... counts their changes (shelters_, drive_pads_, home_grass_cuts_ / _mown_ are the CHART's lists)
    bool      pkg_frame(int slot, glm::mat4& X) const;           // a package's frame (model -> chart) while it is within reach
    bool      sleep_beds_clear();                                // (player/sleep.cpp) false: somebody lies in one
    void      wv_plants_set(const std::string& owner, const std::vector<garden::Spot>& spots);      // (veg_stream.cpp) a far package's planting, in the streamed woods' cells (home coordinates)
    void      pkg_side_apply(uint32_t slot, void* side);         // (package_stream.cpp's SideData, read on a worker)
    void      airfield_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out) const;
    // Shoreside, the residential quarter, is the place package `shoreside` (package_stream.cpp); its behaviour: places/residential.cpp.
    void      resi_test_walk(InputFrame& in);                                           // VIBE_TEST_RESI_WALK: the player walks a house's tour (residential.cpp)
    // The streamed place packages (vk_engine/places/package_stream.cpp; engine/place_package.h format 2): a place in
    // several detail levels, its files streamed by distance, parked cars, lamps - all from its manifest.
    struct PackageStreamState;
    PackageStreamState* pkgs_ = nullptr;
    void      pkg_stream_init();
    void      pkg_stream_poll();
    void      pkg_stream_parts(std::vector<const CastleMeshGpu*>& out) const;
    std::future<std::vector<glm::vec3>> pkg_triangles_near(glm::vec3 lo, glm::vec3 hi) const;      // (package_stream.cpp: the streamed places' triangles that touch the box, read again from their files on a worker)
    void      pkg_stream_destroy();
    void      pkg_stream_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out, std::vector<glm::vec3>* in_rooms = nullptr) const;      // (in_rooms: the `roomlights .. day` lamps at night - lamps in rooms, a lantern's light kept low)
    bool      pkg_stream_room_lights(glm::vec3 eye, std::vector<glm::vec4>& out) const;      // (appends; true if it added any)
    // The service station's fine detail (a second model layer shown by zone and distance) and its music - the
    // diner's jukebox, the shop's radio (vk_engine/station_detail.cpp; engine/station_music.h).
    struct StationDetailState;
    StationDetailState* stdet_ = nullptr;
    void      stdet_init();
    void      stdet_poll();
    void      stdet_destroy();
    bool      stdet_juke_in_reach() const;
    bool      stdet_use();                          // E at the jukebox: the next record
    void      stdet_hud();
    // The sandstone quarry west of the castle (vk_engine/quarry.cpp, state/quarry.h; its ground: engine/quarry.h;
    // its lorries: npc/quarry.h): the lorries, the crusher's sound. The works themselves are the place package `quarry`.
    struct QuarryState;
    QuarryState* quarry_ = nullptr;
    void      quarry_init();
    void      quarry_destroy();
    void      quarry_tick(float dt, float fast);                        // (npc_tick) the lorries: made, stepped, sent; the crusher's sound; dust
    void      quarry_views(std::vector<npc::View>& views);              // (npc_tick) the lorries after the NPC world's and the ambulances' views
    void      quarry_place_loads();                                     // (npc_tick) the heap in each body
    void      quarry_obstacles(std::vector<npc::Obstacle>& obs) const;  // (jeep.cpp) the traffic keeps clear of them
    // The road works (vk_engine/works_depot.cpp, works_world.cpp, state/works.h; the depot's place: engine/works_depot.h;
    // the teams: npc/works.h): the repair teams. The depot itself is the place package `works_depot`.
    struct WorksState;
    WorksState* works_ = nullptr;
    void      works_init();
    void      works_parts(std::vector<const CastleMeshGpu*>& out) const;
    void      works_destroy();
    // The nuclear power station and the power lines (vk_engine/places/power_station.cpp, power_lines.cpp, state/power.h;
    // the station's place: engine/power_station.h; the lines' rules: engine/power_line.h).
    struct PowerState;
    PowerState* power_ = nullptr;
    void      power_init();
    void      power_poll();
    void      power_parts(std::vector<const CastleMeshGpu*>& out) const;
    void      power_destroy();
    void      power_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out) const;
    void      power_fx(glm::vec3 eye, float night, float now, float px_ang, const std::function<void(glm::vec3, float, float, float, glm::vec3)>& glow,
                       const std::function<void(const std::vector<glm::vec3>&, const std::vector<float>&, const std::vector<float>&, glm::vec3)>& wire,
                       const std::function<void(glm::vec3, float, float, float, float, float, float, float)>& steam);
    void      power_lines_init();
    void      power_lines_poll();
    void      power_lines_fx(glm::vec3 eye, float night, float now, float px_ang, const std::function<void(glm::vec3, float, float, float, glm::vec3)>& glow,
                             const std::function<void(const std::vector<glm::vec3>&, const std::vector<float>&, const std::vector<float>&, glm::vec3)>& wire);
    bool      power_wire_hit(glm::vec3 p, float r) const;                // (pilot.cpp) an aircraft against the conductors
    void      power_map(std::vector<uint8_t>& img, int W, int H, float x0, float z0, float mpp) const;      // (world.cpp VIBE_DUMP_MAP)
    void      works_tick(float dt, float fast);                        // (npc_tick) the teams: made, fed the holes in the roads, stepped, sent; what they do to the ground
    void      works_views(std::vector<npc::View>& views);              // (npc_tick) their vehicles and crews after the quarry's views
    // MINI GAMES (2026-12-06; places/race_game.cpp, game/minigame.h, game/race.h): the dirt track's race - its start circle, its pit, the AI cars, the crew
    void      minigame_place();                                    // (place_race_track) the circle's ring and the pit, into the level's meshes
    void      minigame_drive(float dt);                            // after jeep_tick: a race car held through the count, or driven by the crew
    void      minigame_tick(float dt);                             // after the physics: the phases, the AI cars, the laps, the crew
    void      minigame_views(std::vector<npc::View>& views);       // (npc_tick) the drivers, the mechanics, their pickup - after the works' views
    void      minigame_hud();
    void      works_place();                                           // (npc_tick) the roller, the tipping body, cones, tools, the fill, the patches
    void      works_obstacles(std::vector<npc::Obstacle>& obs) const;  // (jeep.cpp) the traffic keeps clear of them
    int       works_car_kind(int agent) const;                         // (jeep.cpp) a view of theirs: which model it is lent (npc/car_kinds.h); -1 not theirs
    const void* works_tipper(int team, float& tip, float& load) const;           // (quarry.cpp quarry_place_loads) the model lent to a team's tipper (a JeepState), its body and load
    void      crater_filled(glm::vec3 pos, float radius);                // (security_world.cpp) a hole made good: its record goes
    bool      works_fill_crater(uint32_t hole, glm::vec3 pos, float radius, float from, float to);      // (works_world.cpp -> craters) the hole's ground raised from one fill to another
    void      airfield_jets_tick(float dt);
    bool      airfield_take_home(SpacejetFlight& f);
    // (world_render.cpp, in the aircraft's draw: its landing gear, for one of the field's, while it is not up)
    void      airfield_draw_jet_gear(VkCommandBuffer cmd, const SpacejetFlight& f, const glm::mat4& vp, const glm::mat4& prev_vp, const glm::mat4& model, const glm::mat4& prev_model);
    void      airfield_jet_parts_make();
    void      airfield_jet_state(SpacejetFlight& f, float dt);
    void      airfield_jet_instances();
    void      airfield_jet_parts(std::vector<const CastleMeshGpu*>& out) const;
    uint64_t  airfield_jet_signature() const;   // (rt.cpp: the ray-tracing structure is built again while an aircraft is drawn as parts)
    glm::mat4 airfield_gear_xf(const SpacejetFlight& f, int kind, int leg, float S, bool with_body) const;
    glm::mat4 airfield_body_xf(const SpacejetFlight& f, float S) const;
    // (seg: a ribbon from, to, width, alpha, colour, kind; blob: a round soft puff of flame - its middle, radius, colour x strength)
    void      airfield_jet_fx(const std::function<void(glm::vec3, glm::vec3, float, float, glm::vec3, int)>& seg,
                              const std::function<void(glm::vec3, float, glm::vec3)>& blob, float now);
    void      airfield_exhaust_lights(std::vector<glm::vec4>& out) const;      // (descriptors.cpp: the flames light the runway - pairs: position + radius, colour x strength)
    void      airfield_heat_sources(std::vector<glm::vec4>& out, glm::vec3 eye) const;
    void      airfield_fly(SpacejetFlight& f, float dt);
    // THE AIRCRAFT THAT TAXI (vk_engine/taxi_world.cpp; the sim: npc/taxi.h)
    void      taxi_tick(float dt);                              // (tick_spacejet) the sim's step, its aircraft as flights
    void      taxi_fly(SpacejetFlight& f, float dt);            // (spacejets.cpp's loop, mode Taxi) one aircraft's pose from the sim
    bool      taxi_runway_held() const;                         // one of them has the runway (airfield.cpp: the field's own jets wait)
    void      taxi_light_blobs(const std::function<void(glm::vec3, float, glm::vec3)>& blob, float now) const;   // (airfield_jet_fx) beacon, navigation lights, strobes, the taxi light's lamp
    void      taxi_glow_lights(std::vector<glm::vec4>& out) const;                                               // (airfield_exhaust_lights) ... as lights on what is round them
    bool      taxi_spot_light(glm::vec4& pos, glm::vec4& dir, glm::vec4& col) const;                           // (descriptors.cpp) the nearest one's taxi / landing light after dusk, in the torch's slot
    // THE AIRCRAFT A PLAYER FLIES (vk_engine/pilot.cpp; the flight model: engine/flight_model.h). The first
    // stands of the airfield hold flyable aircraft (airfield_flyable_place, airfield.cpp: kept out of the
    // parked model); E at one boards it, the flight model flies it, the cockpit (assets/aircraft/
    // cockpit.mesh) is drawn from the pilot's eye, the HUD over it; its states go to the other machines.
    bool      airfield_flyable_place(int stand, glm::vec3& pos, glm::vec3& fwd, float& gear_h) const;   // (airfield.cpp)
    int       airfield_flyable_count() const;
    void      pilot_keep_planes();                  // the flyable aircraft exist (made on their stands, again after a crash)
    bool      pilot_use();                          // E: board the aircraft at hand, or get out of it (stopped on the ground)
    bool      pilot_flying() const;                 // this player sits in an aircraft
    void      pilot_tick(InputFrame& in, float dt); // the controls (before the simulation): stick, throttle, gear, view
    void      pilot_fly(SpacejetFlight& f, float dt);   // one step of a flyable aircraft (spacejets.cpp's loop, mode Player)
    void      pilot_audio_tick(float dt);           // a piloted aircraft's engine, synthesised as it sounds (engine/jet_synth.h)
    void      pilot_audio_stop();
    void      pilot_after(float dt);                // the camera at the cockpit or behind, the cockpit's parts placed
    float     pilot_view_roll() const;              // the cockpit view's roll about the line of sight (world_render.cpp)
    void      pilot_parts(std::vector<const CastleMeshGpu*>& out) const;   // the cockpit, from the eye (castle_mesh.cpp)
    void      world_sound_hud();                    // F9: the world's active sounds on the screen (pilot.cpp)
    void      pilot_hud();                          // speed, height, heading, throttle, the pitch ladder
    void      pilot_net_send(float dt);
    void      pilot_net_receive();
    SpacejetFlight* pilot_plane();                  // the aircraft this player flies (null: none)
    uint32_t  pilot_id_ = 0;                        // its flight's id
    float     pilot_stick_[2] = { 0.0f, 0.0f };     // the stick: roll, pitch (-1 .. 1; the mouse moves it, it springs back)
    float     pilot_throttle_ = 0.0f;
    bool      pilot_gear_ = true;
    bool      pilot_prev_gear_key_ = false, pilot_prev_cam_key_ = false;
    int       pilot_cam_ = 0;                       // the camera: pilot.cpp kPilotCams (0 the cockpit)
    bool      pilot_prev_mid_ = false;
    bool      pilot_lights_ = false, pilot_prev_l_ = false;      // L while flying: the landing light and the navigation lights
    bool      pilot_landing_light(glm::vec4& pos, glm::vec4& dir, glm::vec4& col) const;
    void      pilot_nav_lights(std::vector<glm::vec4>& out) const;
    float     pilot_view_roll_ = 0.0f;
    float     pilot_chase_yaw_ = 0.0f, pilot_chase_pitch_ = 0.0f;
    float     pilot_net_t_ = 0.0f;
    float     pilot_respawn_t_[4] = { 0.0f, 0.0f, 0.0f, 0.0f };   // per flyable number: seconds until it is made again after a crash
    std::vector<CastleMeshGpu> pilot_cockpit_;      // the cockpit's parts (made once; placed each frame)
    // THE FLOWN AIRCRAFT'S SYSTEMS AND WEAPONS (vehicles/air_combat.cpp, its state file-local there; the numbers:
    // engine/air_weapons.h): gear, flaps, afterburner, the controller, the gun, bombs, flares, damage; the
    // anti-aircraft fire at it and the missile warning; all on the network (net::Event::Air).
    void      air_input(InputFrame& in, SpacejetFlight& f, float dt);          // (pilot_tick) keys and the controller
    void      air_airframe(SpacejetFlight& f, flight::Airframe& a);          // (pilot_fly) damage, flaps, the gear's travel into the step
    void      air_after_fly(SpacejetFlight& f, float dt);                    // (pilot_fly) a belly's scrape; shot down
    void      air_tick(float dt);                                           // (tick_aa) rounds, bombs, missiles, the AA sites, the network
    void      air_fx(const std::function<void(glm::vec3, glm::vec3, float, float, float, glm::vec3, int)>& seg,
                     const std::function<void(glm::vec3, float, float, glm::vec3)>& pt, float now);      // (fx.cpp) tracers, smoke
    void      air_hud();                                                    // (pilot_hud) weapons, warnings, the red flash
    void      air_net_event(const net::Event& e);                           // (multiplayer.cpp)
    void      air_join_collect(join_state::Extra& x) const;            // the AA vehicles destroyed, the aircraft's damage, for a late joiner (multiplayer.cpp)
    void      air_join_apply(const join_state::Extra& x);
    bool      air_aa_target(const SpacejetFlight& f, bool missile) const;    // (aa.cpp) may the AA fire at this players' aircraft
    bool      air_aa_off(const AaVehicle& v) const;                          // (aa.cpp) this AA vehicle was destroyed
    bool      air_round_hit(SpacejetFlight& f, glm::vec3 a, glm::vec3 b);    // (aa.cpp) an AA round's way against a players' aircraft
    void      air_sam_launched(SamMissile& s, const AaVehicle& v, int rail); // (aa.cpp) a launcher fired at a players' aircraft
    bool      air_missile(SamMissile& s, float dt);                         // (aa.cpp tick_sam) a missile at a players' aircraft: moved there
    bool      air_test_cam(glm::vec3& eye, glm::vec3& look);                 // (pilot.cpp, VIBE_TEST_AIR w) the test camera
    // the shuttle bus and its stops (rocket.cpp bus_place: drawn where the NPC world has them)
    std::vector<CastleMeshGpu> bus_proto_, stop_proto_;
    std::vector<std::vector<CastleMeshGpu>> bus_inst_, stop_inst_;
    std::vector<char> bus_shown_;
    bool      bus_tried_ = false;
    // (its wheels - six a bus, turned by the way it has gone - and its door, open or shut)
    std::vector<CastleMeshGpu> wheel_proto_, door_open_proto_, door_shut_proto_;
    struct BusLive { std::vector<CastleMeshGpu> wheel[6], door_open, door_shut; float spin = 0.0f; bool doors = false; glm::vec3 pos{0.0f}, fwd{0.0f, 0.0f, -1.0f}; float speed = 0.0f, speed_prev = 0.0f; };
    std::vector<BusLive> bus_live_;
    uint32_t  bus_voice_ = 0; int bus_snd_set_ = -2;
    void      bus_lights(std::vector<glm::vec4>& out) const;
    void      bus_place(const std::vector<npc::View>& views, float dt);
    glm::mat4 bus_body_frame(glm::vec3 pos, float yaw, bool on_wheels) const;   // its frame as drawn (on its four wheels' ground)
    void      bus_parts(std::vector<const CastleMeshGpu*>& out) const;
    // traffic lights (signals.cpp): the model, the junction's clock, the red lights' bars for every vehicle system
    void      signals_setup();
    void      signals_tick(float dt);
    void      signals_space(npc::VehicleSpace& V);
    void      signals_obstacles(std::vector<npc::Obstacle>& obs) const;
    void      signals_parts(std::vector<const CastleMeshGpu*>& out) const;
    std::vector<CastleMeshGpu> sig_dress_;                              // (what stands with them: the car park's gate, the stop lines)
    std::vector<std::vector<CastleMeshGpu>> sig_pole_, sig_lamp_;      // (per light; the lamps three per light)
    // The gates' barriers (vk_engine/gates.cpp; the rules: npc/gate.h): booms that rise for a car and fall behind it.
    void      gates_setup();
    // THE DOORS of the world (vk_engine/doors.cpp; the rules: npc/door.h): shut or open, the key moves them.
    struct WorldDoors;
    WorldDoors* wdoors_ = nullptr;
    void      wdoor_tick(float dt);
    void      wdoor_parts(std::vector<const CastleMeshGpu*>& out) const;
    void      wdoor_player_colliders(std::vector<collision::AABB>& out) const;
    bool      wdoor_use();
    void      wdoor_package_arrived(const std::string& id);      // (doors.cpp) a package that came while the game runs: its designs' doors are hung at the next tick
    void      wdoor_hud();
    // THE PLANE SPOTTERS' VIEWPOINT (places/spotting.cpp; engine/spotting.h): E at the caravan's counter buys, its prompt
    bool      spot_use();
    void      spot_hud();
    void      spot_tick();
    // TALKING TO PEOPLE (2026-12-07; people/talk.cpp - the rules: game/dialog.h, game/film_shot.h; data assets/world/*.dialog)
    struct TalkState;
    TalkState* talk_ = nullptr;
    bool      talk_use();                                     // E: talk to the person looked at
    bool      talk_offered() const;                           // the [E] TALK prompt shows now (player/seat.cpp: a talk takes the key before a seat)
    void      talk_input(InputFrame& in, float dt);           // the talk's keys; the game's are blanked while it runs
    void      talk_tick(float dt);                            // the dialogue, the camera's shots, what the person does
    bool      talk_player_speaking(float* energy = nullptr) const;   // (people/talk.cpp) the player is saying his line in a talk; energy 0 .. 1: his stress now (the eased jaw opening of his line's face curve)
    bool      talk_active() const;                            // a talk (or its camera's way back) is on
    bool      talk_view(glm::vec3& eye, glm::mat4& view, float& fov);   // (world_render.cpp) the film camera
    void      talk_hud();                                     // the prompt, the letterbox, subtitles and choices
    const struct TalkPerson* talk_person(uint16_t view_id) const;   // (npc_world.cpp) how the person talked to is posed
    float     talk_dof(float& focus) const;                   // (post_fx.cpp) depth of field (0 none) and where it is sharp
    bool      talk_glass(glm::mat4& at, int& kind) const;     // (npc_world.cpp) the drink served on the counter
    // STORY SCENES (2026-12-10; vk_engine/story/story.cpp - the rules: game/story_seq.h, game/story_lizard.h; data assets/story/*.seq)
    struct StoryState;
    StoryState* story_ = nullptr;
    bool      story_start(const std::string& name);           // plays assets/story/<name>.seq (false: not there, or the player is busy)
    void      story_stop(bool skipped);                       // ends it and gives the player back what he had
    bool      story_active() const;
    void      story_input(InputFrame& in, float dt);          // its keys (skip); the game's are blanked while it runs
    void      story_tick(float dt);                           // the clock, the actors, the cues, the camera
    void      story_actors(float dt);
    void      story_env();                                    // (game_loop.cpp, after apply_environment) the scene's sun, clouds, haze
    bool      story_view(glm::vec3& eye, glm::mat4& view, float& fov) const;   // (world_render.cpp) the scene's camera
    float     story_dof(float& focus, float& aperture, float& radius, float out_height) const;   // (post_fx.cpp) the lens's depth of field
    float     story_blur_reach() const;                       // (post_fx.cpp) how much longer the motion blur may reach
    void      story_hud();                                    // the letterbox, the fades, the title cards
    void      story_bus_views(std::vector<npc::View>& views) const;   // (jeep.cpp) a bus on rails, drawn as the shuttle bus
    void      story_obstacles(std::vector<npc::Obstacle>& obs) const; // (jeep.cpp) ... and the traffic keeps clear of it
    void      story_parts(std::vector<const CastleMeshGpu*>& out) const;   // (castle_mesh.cpp) the props: the lizard, its stone
    void      story_props_setup();
    void      story_props_place();
    float     story_ground(float x, float z) const;
    glm::vec3 story_place(const game::story::Place& p) const;
    void      story_people_views(std::vector<npc::View>& views) const;   // (npc_world.cpp) the seated passengers, after the NPC world's views
    bool      story_player_seat(PlayerSeat& out) const;       // (player_body.cpp) the player's own body seated in the scene (Ritler)
    void      story_body_after_pose(float yaw);              // (player_body.cpp) ... posed: drawn as a body seen from outside
    bool      story_player_outfit(std::string_view& name) const;   // the player actor's `outfit <name>` while a scene plays (false: none)
    bool      story_player_look(float& yaw, float& pitch, float& w) const;   // the player actor's `gaze` now: degrees from his seat's way, its weight 0..1
    bool      story_draw_body(VkCommandBuffer cmd, const glm::mat4& vp);   // (world_render.cpp) ... and drawn
    float     story_lizard_surface(float x, float z) const;  // the ground as drawn, or the stone's own top (its mesh)
    uint64_t  wdoor_signature() const;
    void      gates_space(npc::VehicleSpace& V, float dt);
    void      gates_obstacles(std::vector<npc::Obstacle>& obs) const;
    void      gates_parts(std::vector<const CastleMeshGpu*>& out) const;
    // THE BEACH BAR'S RIG (places/beach.cpp "THE EVENING"): moving heads, the mirror ball, lamps whose colour follows the music
    void      beach_party_tick(float dt);
    void      beach_party_parts(std::vector<const CastleMeshGpu*>& out) const;
    std::vector<std::vector<CastleMeshGpu>> gate_parts_;               // (per barrier: boom, red lamp, green lamp; then a scanner's ring, red, green)
    glm::vec3 tower_gate_{0.0f};                                        // the tower's car park gate (signals.cpp), and the way back along its road
    glm::vec2 tower_gate_dir_{1.0f, 0.0f};
    bool      pilot_cockpit_tried_ = false;
    // Scree streamed round the camera (vk_engine/scree_stream.cpp, state/scree.h; the rule is
    // scatter.cpp scree_place): generated in cells near the eye, freed out of sight.
    struct ScreeState;
    ScreeState* scree_ = nullptr;
    void      scree_set_params(const ScatterParams& p);
    void      scree_poll();
    void      scree_draw(VkCommandBuffer cmd, const std::function<bool(const ScatterCell&)>& visible);
    void      scree_destroy();
    void      rockf_poll();
    void      rockf_destroy();
    void      rockf_parts(std::vector<const CastleMeshGpu*>& out) const;
    const std::vector<const tricol::Mesh*>& rockf_walk_meshes() const;     // the rock formations' surfaces near the player (the walker)
    void      rockf_drop_colliders();
    void      hw_rail_boxes(glm::vec3 at, float reach, std::vector<PhysicsWorld::OrientedBox>& out) const;     // the guard rail near a place, for physics
    // The jeep (jeep.cpp): a vehicle to drive.
    struct JeepState;
    bool      body_seated_ = false;              // the player's body is in a car's seat this frame
    JeepState* jeep_ = nullptr;                  // the car that is simulated (the one last got into)
    std::vector<JeepState*> jeep_all_;           // all of them; the others stand where they were left
    JeepState* bus_model_ = nullptr;             // the shuttle bus's car (assets/bus): not one of jeep_all_ - the model a taken bus is copied from (jeep.cpp npc_car_make)
    // Car smoke (vk_engine/car_smoke.cpp; the rules: engine/car_smoke.h): exhaust puffs, tyre smoke, the boost's afterfire.
    void  car_smoke_tick(float dt);
    float car_tyre_smoke(JeepState& J, int w, glm::vec3 g, glm::vec3 axle, glm::vec3 up, glm::vec3 v, float dt, bool hard);
    float car_exhaust_shimmer(const JeepState* c) const;
    // Blood as a fluid on the ground (vk_engine/blood_fluid_gpu.cpp; the flow: engine/blood_fluid.h).
    void init_blood_fluid();
    void destroy_blood_fluid();
    static void blood_fluid_set_quality(int q);
    bool blood_fluid_on() const;
    bool blood_fluid_drawing() const;
    bool blood_fluid_add(glm::vec3 at, float volume_m3, float radius, bool may_start);
    void blood_fluid_tick(float dt);
    void blood_fluid_upload(VkCommandBuffer cmd);
    void blood_fluid_draw(VkCommandBuffer cmd);
    float car_boost_view() const;     // 0..1: how far the driven car's boost is in (the view's motion blur: post_fx.cpp)
    // The tyre smoke's flipbook and the air grid behind a smoking car (vk_engine/smoke_volume.cpp).
    void smoke_volume_init();
    void smoke_volume_destroy();
    void smoke_volume_bind(VkDescriptorSet set);
    glm::vec4 smoke_volume_update(VkCommandBuffer cmd, uint32_t slot, float dt);
    void smoke_volume_draw(VkCommandBuffer cmd);        // the marched volume into the FX pass
    void smoke_volume_motion(VkCommandBuffer cmd);      // its motion vectors, after the FX pass
    bool smoke_volume_wanted() const;                   // the setting smoke_volume (VIBE_SMOKE_VOLUME wins)
    int  smoke_detail() const;                          // the setting smoke_detail, 0 low .. 3 ultra (VIBE_SMOKE_DETAIL wins)
    bool smoke_volume_drawing() const;                  // this frame the volume is drawn (the particles hide inside it)
    int  smoke_look() const;          // 0 the procedural billow, 1 the flipbook (VIBE_SMOKE_LOOK)
    int  smoke_air() const;           // 0 vortons, 1 the grid, 2 both (VIBE_SMOKE_AIR)
    static bool car_smoke_old();      // VIBE_SMOKE_OLD=1: exhaust shimmer, tyre puffs and the boost's glow as before 2026-12-03 (to compare)
    void jeep_positions(std::vector<glm::vec3>& out) const;    // where the posed cars stand (grass_trail.cpp)
    JeepState* jeep_load(const std::string& dir, const std::string& json, const glm::vec3* paint = nullptr);
    void      jeep_park(JeepState& J, glm::vec3 pos, float yaw);
    bool      race_car_impulse(JeepState& J, glm::vec3 impulse, glm::vec3 at, bool blow);      // an AI race car (its own cage, race_game.cpp) struck or leaned on: false when J is none (blow: its own contact deals no dent for 0.5 s)
    void      jeep_marks(JeepState& J, float dt);
    bool      jeep_driver(glm::mat4& hip, glm::vec3& hand_l, glm::vec3& hand_r, float& legs, anim::SeatExtras* more = nullptr) const;     // the driver's seat and the wheel's rim, world (player_body.cpp)
    void      jeep_place(JeepState& J, const PhysicsWorld::VehicleState& prev, float dt);
    void      jeep_fx(std::vector<Vertex>& marks, std::vector<Vertex>& puffs, std::vector<Vertex>& glow, glm::vec3 eye, glm::vec3 cam_right, glm::vec3 cam_up);
    bool      jeep_headlights(glm::vec4& pos, glm::vec4& dir, glm::vec4& col) const;     // a car's beam, as the torch's uniforms (descriptors.cpp)   // tyre marks and smoke (fx.cpp)
    std::vector<CastleMeshGpu> jeep_owned_;      // its meshes (body, one wheel, steering wheel)
    std::vector<CastleMeshGpu> jeep_draw_;       // what is drawn: the same, the wheel four times, each with its place
    void      init_jeep();
    void      destroy_jeep();
    void      jeep_spawn();
    void      jeep_feed_world();
    bool      jeep_use(bool instant = false);      // (instant: no getting in or out - killed at the wheel, the car taken over)
    bool      jeep_driving() const;
    // Riding beside the driver of a car another player drives (jeep.cpp): which car, -1 = none.
    int       jeep_ride_ = -1;
    // ... and leaning out of the window to shoot (car_entry.cpp): 0 in .. 1 out, eased; the arc it may fire in
    float     ride_lean_ = 0.0f, ride_bump_t_ = 0.0f;
    float     ride_aim_yaw_ = 0.0f, ride_aim_pitch_ = 0.0f;      // where the passenger aims (the view, or a test's)
    void      ride_test_view();                          // (jeep_ride_place) VIBE_TEST_RIDE_AIM / VIBE_TEST_RIDE_CAM
    glm::mat4 ride_hip(int car, float lean) const;
    bool      ride_seat_pose(int car, float lean, float yaw, float pitch, glm::mat4& hip, glm::vec3& hand_l, glm::vec3& hand_r, float& legs, anim::SeatExtras* more) const;
    void      ride_tick(InputFrame& in, float dt);       // (jeep_tick, a passenger) the lean, the arc
    void      ride_check_bump();                         // (jeep_ride_place) the head out of the window strikes something
    // the lean's clip over the upper body (car_lean_out going out, car_lean_in coming back; `rising`: going out) - car_entry.cpp
    void      ride_lean_layer(int car, float lean, bool rising, anim::CharacterAnimationInput& in) const;
    void      jeep_player_colliders(std::vector<collision::AABB>& out) const;   // the cars as obstacles for a player on foot (jeep.cpp)
    void      corpse_car_bodies(glm::vec3 at, float reach, std::vector<PhysicsWorld::CorpseCar>& out) const;   // the cars without physics, for a fallen body (jeep.cpp)
    // The people and cars of the NPC engine (src/npc), as shown here (npc_world.cpp; the cars: jeep.cpp).
    std::unique_ptr<npc::World> npc_;
    std::vector<npc::View>      npc_views_;      // this frame's
    float                       npc_send_ = 0.0f; // seconds until the host tells the clients again
    std::vector<MpAvatar>       npc_bodies_;     // the people near enough to be drawn
    struct NpcCar { JeepState* car = nullptr; int agent = -1; float roll = 0.0f, pitch = 0.0f, steer = 0.0f, last_speed = 0.0f, lean = 0.0f, dip = 0.0f; glm::vec3 last{0.0f}; float last_yaw = 0.0f; bool still = false; };      // (still: of the pool for cars that stand - posed once, never moved: npc_cars_place)
    std::vector<NpcCar>         npc_cars_;       // cars without physics, lent to the NPC cars nearest the eye
    void      npc_tick(float dt);
    void      npc_pose(float dt);
    void      draw_npc_bodies(VkCommandBuffer cmd, const glm::mat4& vp);
    // Shooting the station's people (npc_world.cpp) and what it leaves (blood: fx.cpp draws it).
    bool      npc_bolt_hits(glm::vec3 a, glm::vec3 b, glm::vec3& hit);
    // (in_dir: the way a drop was going when it landed - its stain is drawn out along it; grow / max_size:
    //  a pool under a body that spreads - npc_hits.cpp)
    struct Blood { glm::vec3 pos{0.0f}, vel{0.0f}; float t = 0.0f, life = 1.0f, size = 0.05f; bool stain = false; float seed = 0.0f;
                   glm::vec3 in_dir{0.0f}; float grow = 0.0f, max_size = 0.0f;
                   glm::vec3 run_dir{0.0f}; float run = 0.0f, run_len = 0.0f, run_v = 0.0f;   // (a stain on a wall runs down: run_len so far, run metres left)
                   uint8_t from_wound = 0; };                                                   // (a drip from a body's wound: it starts a pool where it lands)
    std::vector<Blood> blood_;
    // A body's wound that bleeds (2026-12-01): spurts for the first seconds, then drips that pool under it.
    struct Bleeder { int corpse = -1, part = 0; glm::vec3 local{0.0f}; float t = 0.0f, life = 45.0f, next = 0.0f, pulse = 0.0f; uint32_t rag = 0; };
    std::vector<Bleeder> bleeders_;
    void      blood_wound(int corpse, int part, glm::vec3 local);                  // (ragdoll.cpp corpse_spawn: where the shot struck the body)
    void      spawn_blood(glm::vec3 pos, glm::vec3 dir, bool fatal = false);       // (fatal: a pool spreads where the body lies)
    void      blood_update(float dt);
    bool      npc_take_car(float reach);          // (jeep.cpp) the standing NPC car within reach becomes one of the player's
    // Multiplayer (docs/ARCHITECTURE.md "NPCs and every player"): a shot at somebody and a car that is
    // taken are events; the host's NPC world decides, every machine shows it.
    float     npc_gone_[npc::kMaxViews] = {};
    void      npc_set_ground();                   // (npc_world.cpp: the open land, for the hikers)
    void      npc_crowd_show(float dt);           // (npc_world.cpp THE CROWD: screams, VIBE_LOG_CROWD, VIBE_CROWD_CAM, VIBE_TEST_CROWD_KILL)
    //                // seconds an agent is not shown here although the copy of the host's world still has it (a replica: shot or taken a moment ago)
    std::vector<net::NpcCarTaken> npc_taken_;     // the NPC cars that became players' cars, in the order of their numbers
    std::vector<net::NpcCarTaken> npc_taken_wait_; // ... told of before the ones in front of them
    float     npc_taken_resend_ = -1.0f;          // seconds until this machine tells a player who joined of them
    size_t    npc_players_seen_ = 0;
    float     npc_take_asked_ = 0.0f;             // (a client asked the host for a car: not again for a moment)
    float     npc_nodriver_[npc::kMaxViews] = {};            // seconds a car is shown without the driver nobody of the NPC world sits for (he was shot, and a copy of the host's world has not heard yet)
    void      npc_test_input(InputFrame& in);     // (npc_world.cpp) VIBE_TEST_NPC_SHOOT: aims at somebody and pulls the trigger
    void      npc_car_test(InputFrame& in);       // (jeep.cpp) VIBE_TEST_NPC_CAR: into an NPC car, and away
    void      npc_car_add(const JeepState& kind); // (jeep.cpp) one more car without physics of that kind in the pool lent to the NPC cars
    void      npc_hit(int agent, glm::vec3 hit, glm::vec3 dir);      // (npc_world.cpp) somebody was shot, by whoever
    // ---- Cars that strike people, blasts that throw them (car_hits.cpp; the maths: npc/hit_physics.h) ----
    void      car_hits_tick(float dt);                                    // (npc_tick, after the systems stepped) the NPC cars' strikes, the driven car against people
    bool      npc_struck(int agent, glm::vec3 car_vel, float closing, float car_mass, float edge, bool tell);   // somebody of the NPC world struck by a car: down, hurt or dead
    void      npc_bumped(int agent, glm::vec3 dir);                       // ... touched by one that creeps: a stagger
    void      npc_blast(glm::vec3 centre, float reach, float at_centre);  // a blast: whoever is within reach is thrown (the fallen too)
    void      npc_blasted(int agent, glm::vec3 vel);                      // ... one of them (also told by the network)
    void      player_struck(glm::vec3 car_vel, float closing, float car_mass);   // this machine's player on foot struck by a car
    void      npc_event(const net::Event& e);     // (npc_world.cpp) from the network
    void      rocket_net_event(const net::Event& e);   // (rocket.cpp) another player's launch: the count, the flight's time
    void      rocket_net_send();                       // (rocket.cpp) ours, to the others: on the button, then every 2 s while it counts or flies
    bool      npc_host_take(int agent, uint32_t taker);              // (jeep.cpp) the authority lets the car go and tells everybody
    bool      npc_car_make(const net::NpcCarTaken& t);               // (jeep.cpp) ... and every machine makes it one of the players' cars
    void      npc_taken_record(int agent, net::NpcCarTaken& t) const;  // (jeep.cpp) what a taken car's record says of it (kind, look, paint, where it stands)
    int       car_wire_kind(const JeepState& J) const;                // (jeep.cpp) what kind a players' car is (npc/car_kinds.h; -1 none)
    // THE TOW YARD (places/tow_yard.cpp, 2026-12-09): the players' cars left in a lane are reported to the recovery
    // trucks (tow_yard_scan, the authority, every second); a towed car is parked in the yard (tow_yard_winched: a
    // players' car at once, an NPC car's record kept; tow_yard_delivered: the NPC car made a players' car in a free bay)
    void      tow_yard_scan(float dt, npc::Works& works, std::vector<uint32_t>& reported);
    bool      tow_yard_winched(uint32_t wreck, int view);             // true: the wreck was a players' car
    void      tow_yard_delivered(uint32_t wreck);
    void      tow_yard_feed(npc::Works& works);                       // (2026-12-10: the trucks bring NPC wrecks to the yard itself - the gate, the free bays)
    void      tow_yard_note(uint32_t wreck, int view);
    void      tow_yard_forget(uint32_t wreck, bool unseen);
    void      tow_yard_set(uint32_t wreck, glm::vec3 pos, float yaw);
    void      tow_yard_drop(uint32_t wreck);
    bool      yard_make(net::NpcCarTaken t, glm::vec4 at, const char* what);
    int       npc_service_of(int agent, int& k) const;              // (jeep.cpp) a view that is an ambulance (1) or a quarry lorry (2), its number k; 0 neither
    void      car_work_tick(JeepState& J, float dt, bool driven, bool key = false);   // (jeep.cpp) the vehicle function key (G, Action::Vehicle): an ambulance's siren, a tipper's body; its load
    void      npc_enter_test(InputFrame& in);                       // (jeep.cpp) VIBE_TEST_ENTER=<kind>: to the nearest vehicle of that kind, in, and away
    void      npc_taken_tick(float dt);
    void      car_audio_tick(float dt);          // (jeep.cpp) the engines' sound: the player's car and the nearest others
    // The surroundings for the ear: how much echo where the listener stands, and whether a hill
    // or a wall is between the ear and a source (vk_engine/sound_env.cpp; the state of this is
    // private to its own files: vk_engine/state/sound_env.h).
    struct SoundEnvState;
    SoundEnvState* sound_env_ = nullptr;
    void      sound_env_tick(float dt, bool cabin);
    sound_occl::Result sound_occlusion(glm::vec3 ear, glm::vec3 source) const;    // what is between (engine/sound_occlusion.h)
public:
    // A box that stands between sounds (a prop, a wall without a collision box): heard as its
    // material. Anything with a collider is heard without this (the physics rays find it).
    uint32_t  sound_occluder_add(glm::vec3 lo, glm::vec3 hi, sound_occl::Mat mat);
    void      sound_occluder_remove(uint32_t id);
private:
    std::unordered_map<JeepState*, uint32_t> car_voices_;
    glm::vec3 car_ear_last_{0.0f}, car_ear_vel_{0.0f};
    bool      car_ear_has_ = false;
    bool      cars_need_lights() const;          // (jeep.cpp) evening or night: a car that drives has its lights on
    // A car's lamps as sections (vk_engine/car_lamps.cpp; the rule: engine/car_lamps.h): the model's lamp groups read,
    // each section's emissive from what the car does, the glare per lit cluster, hazard lights after a crash.
    void      car_lamps_scan(JeepState& J, std::vector<game::MeshGroup>& groups);
    glm::vec4 car_lamp_emissive(const JeepState& J, uint8_t section) const;
    void      car_lamps_tick(float dt);
    void      car_lamps_hazard(JeepState& J, float seconds);
    void      car_lamps_glare(std::vector<Vertex>& glow, glm::vec3 eye, glm::vec3 cam_right, glm::vec3 cam_up, float day_k);
    void      npc_cars_init();
    void      npc_cars_place(const std::vector<npc::View>& views, float dt);
    // Cars among cars (jeep.cpp; state: vk_engine/state/car_traffic.h): cars strike each other, the
    // traffic is told of the players' cars, the military police's light bars and sirens.
    struct CarTrafficState;
    CarTrafficState* cars_x_ = nullptr;
    // Car damage (car_damage.cpp; state: vk_engine/state/car_damage.h; the maths: engine/car_damage.h):
    // dents from a cage of beams, scratches, pieces that come off. A car never struck costs nothing.
    // Getting into and out of a car (car_entry.cpp; state: vk_engine/state/car_entry.h; the sequence: engine/car_entry.h):
    // the walk to the door, the hand on the handle, the door swung, the step in, the door pulled shut.
    struct CarEntryState;
    CarEntryState* centry_ = nullptr;
    bool      car_entry_begin(JeepState& J, bool enter);
    bool      car_entry_busy() const;                       // the local player is getting in or out
    void      car_entry_hurry();                            // the key again: quicker
    void      car_entry_cancel();                           // stopped where it is (killed)
    void      car_entry_tick(float dt);                     // (jeep_after_sim) the runs on, the doors, the camera, the ends
    bool      car_entry_pose(uint32_t who, anim::CharacterAnimationInput& in, glm::mat4& model);      // 0: the local player; else a remote player id
    void      car_entry_after_pose(const anim::CharacterAnimator& a, const glm::mat4& model);      // the head, for the camera
    void      car_entry_event(const net::Event& e);
    struct CarDamageState;
    CarDamageState* cdmg_ = nullptr;
    void      car_damage_tick(float dt);            // after the physics: blows and scrapes, fallen pieces, bent meshes, the network
    void      car_damage_destroy();
    glm::mat4 car_piece_m(const JeepState& J, int piece, const glm::mat4& attached, bool prev) const;      // a piece's place: attached, hanging loose, fallen
    glm::mat4 car_cap_m(const JeepState& J, int piece, const glm::mat4& body) const;                     // the dark panel behind a piece: there once it came off
    float     car_steer_bias(const JeepState& J) const;                  // a bent front pulls the steering a little
    float     car_engine_health(const JeepState& J) const;               // 0..1: a crushed front loses power, smokes, dies (car_damage.cpp)
    float     car_engine_power(const JeepState& J) const;                // what of the engine's power is left (0: dead)
    glm::mat4 car_window_m(const JeepState& J, int window, const glm::mat4& host) const;    // a window's glass: in place, wound down, or gone (broken; car_damage.cpp)
    glm::mat4 car_wheel_m(const JeepState& J, int wheel, const glm::mat4& attached) const;  // a wheel: on its car, or come off (on its own tumbling body)
    bool      car_glass_ray(glm::vec3 a, glm::vec3 b, glm::vec3 dir);                     // a bolt's way against the cars' windows (combat.cpp)
    void      car_glass_blast(glm::vec3 pos, float radius);                                // a blast bursts the cars' windows near it
    // The crumple field (car_damage.cpp, at its end; engine/car_deform.h): every car shown can be dented
    void      car_blast(glm::vec3 pos, float size);                                        // a blast dents the cars round it
    void      car_npc_impact(int agent, glm::vec3 p, glm::vec3 n_out, float closing, bool tell);   // a blow to a car of the NPC world (p, the way out of it: world); tell: the other machines too
    void      car_impact_event(const net::Event& e);                                       // ... as another machine tells it (Event::CarImpact)
    float     car_wheel_grip(const JeepState& J, int wheel) const;                         // what a wheel knocked out of line keeps of its grip
    void      car_deform_tests();                                                          // VIBE_TEST_CAR_WALL / _NPC_HIT / _BLAST
    // LASER SHOTS AT CARS (car_shot.cpp, 2026-12-01): the first car on the segment a..b (every car shown: the
    // players', the NPC world's; its body as two boxes - below the windows and the cabin - and its wheels; a
    // ray through a window goes on), and what the shot does to it (car_damage::shot: scorch, tyre, engine, fire,
    // blowing up). car_shot_tick: the fires, the blasts, the flat tyres' sparks (car_damage_tick calls it).
    bool      car_shot_find(glm::vec3 a, glm::vec3 b, glm::vec3& hit, glm::vec3& n_out, JeepState*& car);
    void      car_shot_apply(JeepState& car, glm::vec3 hit, glm::vec3 dir, bool ours);
    void      car_shot_tick(float dt);
    bool      car_tyre_flat(const JeepState& J, int wheel) const;
    void      car_explode_fx(JeepState& J);
    void      car_damage_reset(JeepState& J);      // as new (an NPC car's model lent to another car of the traffic)
    void      car_glass_burst(const JeepState& J, int window);                             // a broken window's glass flies (glass.cpp's pieces)
    // CRASH SPECTACLE (vk_engine/car_crashfx.cpp, 2026-12-05; the rules: engine/car_crashfx.h): a torn-off wheel rolls
    // away on a rubber body, cracked panes, sparks off scraping steel, a wrecked engine's fire; Event::CarFx.
    void      car_crashfx_tick(float dt);                                                  // (car_damage_tick, at its end)
    void      car_crashfx_wheel_spawn(JeepState& J, int wheel);                            // (car_damage_tick) the wheel that came off, as a body of its own
    void      car_crashfx_lights(std::vector<glm::vec4>& out) const;                       // (descriptors.cpp) the fires' and the scrapes' light: pairs (place + reach, colour x strength)
    void      car_crashfx_heat(std::vector<glm::vec4>& out, glm::vec3 eye) const;          // (lens_fx.cpp) the hot air over a burning car shimmers: pairs as airfield_heat_sources
    glm::vec3 cam_eye() const;                                                             // where the camera is (the view's; a test drive may leave the player's body far behind)
    bool      car_glass_crack(const CastleMeshGpu* gp, glm::vec4& at, float& code) const;  // (fx.cpp) a car pane's web: where it was struck (world) + how far it has grown; glass.frag's code
    bool      car_fire_smoke(const JeepState& J, float& mass, float& soot, float& heat, float& rise, float& rate, float& bright, float& radius_k) const;      // (car_smoke.cpp) a burning engine's smoke
    void      car_crashfx_event(const net::Event& e);                                      // (multiplayer.cpp) Event::CarFx from the machine that speaks for the car
    float     jeep_draw_w(const CastleMeshGpu* g) const;                 // tex_params.w of a car's part: -2 a damaged car's (scratches), else -1
    void      car_damage_restore(const JeepState& from, size_t first);   // a copy of a car's parts made at `first`: the kind's own meshes, not the bent ones
    uint64_t  car_damage_signature() const;
    void      car_damage_receive(const uint8_t* d, size_t n, uint16_t key);      // another machine's word on one of its cars (key: which, net_state.h car_key_*)
    void      car_mesh_write(std::vector<CastleMeshGpu>& parts, const std::vector<std::vector<Vertex>>& verts, const std::vector<const std::vector<uint32_t>*>& idx, bool create, VkCommandBuffer cb, std::vector<std::pair<VkBuffer, VmaAllocation>>& temp);
    void      cars_collide(float dt);            // the other cars as bodies for the simulated one; who strikes whom
    void      npc_feed_obstacles();              // the players' cars near the road, for the NPC engine's traffic
    void      npc_car_push(const net::Event& e); // (the host's) a client's car struck an NPC car
    void      police_init();                     // the light bars' meshes
    void      police_place(float dt);            // ... where they are and whether they flash; the traffic's log
    void      siren_audio_tick(float dt);        // the sirens' sound: one voice a police car whose siren is on
    bool      npc_car_seat(int agent, int seat, glm::mat4& hip, glm::vec3& hand_l, glm::vec3& hand_r, float& legs, anim::SeatExtras* more = nullptr) const;
    void      jeep_ride_place();
    bool      jeep_passenger_seat(int car, glm::mat4& hip, glm::vec3& hand_l, glm::vec3& hand_r, float& legs, anim::SeatExtras* more = nullptr) const;
    void      hw_lamps_near(glm::vec3 eye, float reach, std::vector<glm::vec3>& out) const;      // the road's street lamps (highway_furniture.cpp)
    void      hw_pole_boxes(glm::vec3 at, float reach, std::vector<PhysicsWorld::OrientedBox>& out) const;
    void      jeep_grass_press(glm::vec4 out[4]) const;     // the cars the grass lies down under (scene UBO car_press)
    void      jeep_snow_fill(glm::vec4 out[16]) const;      // the snow each car still carries (scene UBO car_snow)
    glm::vec4 jeep_flex() const;                            // the driven cage car's live twist and bend, as shown (scene UBO car_flex)
    void      cars_snow_tick(float dt);                     // snow blown off the cars that drive, settling on those that stand
    float     jeep_fov_extra() const;                       // degrees the driven car's view widens with speed and boost (world_render.cpp)
    float     jeep_view_roll() const;                       // the seat view's roll about the line of sight, radians (world_render.cpp)
    bool      jeep_cockpit() const;                         // the eye is in the driver's seat (the seat view): the driver's head is not drawn
    void      car_tyre_audio(float dt);                     // the driven car's tyres squealing
    void      join_shots_tick();                            // (vk_engine/places/join_shots.cpp, VIBE_JOIN_SHOTS: the road joins' pictures and numbers)
    float     people_ground(float x, float z) const;        // what a person's foot stands on at (x, z): the pads with their edges as they are seen (jeep.cpp)
    float     car_ground(float x, float z) const;           // what a car's wheel stands on at (x, z) (jeep.cpp)
    glm::mat4 car_on_ground(const JeepState& J, glm::vec3 pos, float yaw, glm::vec2* tilt = nullptr) const;     // a car laid on that ground under its four wheels
    void      car_settle(JeepState& J, glm::vec3 pos, float yaw);       // a car standing there on its four wheels, not simulated
    // Multiplayer: the cars this machine simulates are told to the others; theirs are drawn from what they tell (jeep.cpp).
    void      jeep_net_send(float dt);
    void      jeep_net_receive(float dt);
    bool      jeep_seat_of(uint32_t player, glm::mat4& hip, glm::vec3& hand_l, glm::vec3& hand_r, float& legs, anim::SeatExtras* more = nullptr) const;     // the seat of the car that player drives
    static void      jeep_seat(const JeepState& J, glm::mat4& hip, glm::vec3& hand_l, glm::vec3& hand_r, float& legs, anim::SeatExtras* more = nullptr);
    static void      jeep_seat_feet(const JeepState& J, bool passenger, anim::SeatExtras& e);       // where that car has its occupant's feet and back
    static glm::mat4 jeep_wheel_from(const JeepState& J, const glm::mat4& body, int w, float steer, float susp, float roll);
    void      jeep_tick(InputFrame& in, float dt);
    void      jeep_after_sim(float dt);
    void      jeep_hud();
    uint64_t  jeep_signature() const;
    void      hw_objects_shift(glm::dvec2 s);    // after a shift by whole tiles (old = new + s): the parts are moved, in the same step
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> hw_chunks_;      // stretch index, its parts
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> hw_retired_;     // frames left, parts waiting to be destroyed
    uint32_t  hw_gen_ = 0;                       // counts the changes (the ray-tracing structure is rebuilt on one)
    glm::vec4 hw_info_{0.0f};      // window centre x, z; 1 = there is road in it; the window's side (m)
    glm::vec4 hw_bbox_{0.0f};      // where in the window the shelf is: min x, min z, max x, max z
    struct VegLodRange { uint32_t first_vertex, vertex_count, first_index, index_count;
                         uint32_t card_start = 0xFFFFFFFFu; int card_cell = 0; };
    std::vector<VegLodRange>  veg_lod_ranges_;
    // Cluster hierarchies (engine/cluster_lod.h) of the rock archetypes, by archetype (empty = none).
    std::vector<ClusterMesh>  veg_cluster_meshes_;
    // Cluster drawing (vk_engine/cluster_draw.cpp). The clustered instances
    // are the last veg_cluster_count_ of the instance buffer.
    uint32_t      veg_cluster_first_ = 0, veg_cluster_count_ = 0;
    // (the state of this is private to its own files: vk_engine/state/cluster_draw.h)
    struct ClusterDrawState;
    ClusterDrawState* cl_ = nullptr;
    glm::mat4     veg_cull_prev_vp_{1.0f};     // the view the Hi-Z pyramid was made for, as used by this frame's cull
    bool          veg_cull_hiz_on_ = false;    // this frame's cull used the occlusion test
    void          write_cluster_hiz_binding();
    // Small plants on the GPU path (vk_engine/plant_gpu.cpp, plant_cull.comp).
    // (the state of this is private to its own files: vk_engine/state/plant_gpu.h)
    struct PlantGpuState;
    PlantGpuState* pg_ = nullptr;
    void init_plant_gpu();
    void destroy_plant_gpu();
    void write_plant_hiz_binding();
    void cull_plants(VkCommandBuffer cmd);
    void upload_tuft_ground(bool first);            // (plant_gpu.cpp) the rules picture tuft_place.comp reads
    void write_tuft_ground_bindings();              // ... and the height map and lawn mask it reads
    bool turf_on() const;                           // the short grass is drawn as turf clumps (not the raymarched lawn)
    bool draw_plants_gpu(VkCommandBuffer cmd, int species);
    void draw_sea_life_depth(VkCommandBuffer cmd);  // (plant_gpu.cpp) what lives under water, into the depth pre-pass
    // Cluster LOD of the static world meshes (castle, chapel, gravestones).
    // (the state of this is private to its own files: vk_engine/state/static_clusters.h)
    struct StaticClusterState;
    StaticClusterState* scl_ = nullptr;
    struct PlaceStreamState;                           // (places stream: vk_engine/state/place_stream.h, castle_mesh.cpp)
    PlaceStreamState* pstream_ = nullptr;
    struct SclPart {                                   // one clustered mesh part
        VkBuffer      ib_coarse = VK_NULL_HANDLE, ib_full = VK_NULL_HANDLE;   // simplified levels (resident) / all levels (streamed in)
        VmaAllocation coarse_alloc = nullptr, full_alloc = nullptr;
        std::vector<uint32_t> coarse;                  // CPU copy of the simplified levels (prefix of the full buffer)
        uint32_t      fine_count = 0;                  // indices of the finest level (in the stream file)
        std::string   stream_file;
        glm::vec3     bmin{0.0f}, bmax{0.0f};
        float         e1max = 0.0f;                    // largest error of level 1: inside e1max x pixels-per-radian the finest level is needed
        float         tri_px = 0.0f;                   // width of the finest triangles when first drawn (pixels)
        int           state = 0;                       // 0 finest level not loaded, 1 loading, 2 loaded
        std::shared_ptr<void> job;                     // background read (cluster_draw.cpp)
    };
    struct SclRetired { VkBuffer buf; VmaAllocation alloc; int frames; };
    void stream_static_clusters(glm::vec3 eye, float ppr);
    void init_static_clusters();
    void destroy_static_clusters();
    void cull_static_clusters(VkCommandBuffer cmd);
    // GPU visibility of the mesh parts (mesh_part_cull.cpp; state: vk_engine/state/mesh_part_cull.h).
    struct PartCullState;
    PartCullState* pcull_ = nullptr;
    // Object fields (vk_engine/objects.cpp, engine/object_field.h): many objects of a few shared kinds, streamed by map cell.
    struct ObjectsState;
    ObjectsState* objects_ = nullptr;
    struct ObjInst;
    using ObjFill = std::function<void(glm::ivec2 cell, float cell_m, std::vector<objf::Inst>& out)>;
    struct ObjDraw { const CastleMeshGpu* proto = nullptr; const glm::vec4* consts = nullptr; glm::mat4 xf{1.0f}; glm::vec3 lo{0.0f}, hi{0.0f}; int lod = -1; float fade = 0.0f; };      // (fade: 0 = whole; else the share of its pixels drawn - a dithered cross-fade, objects.cpp)
    std::vector<collision::AABB> obj_cols_;      // the solid ones near the player
    int  objects_add_kind(const char* name, std::vector<game::LevelMesh>& meshes, bool collide);
    int  objects_add_layer(float cell_m, float load_r, ObjFill fill);
    void objects_test_setup();
    void objects_poll();
    const std::vector<ObjDraw>& objects_visible(float lod_scale, float half_h, float lod_px);
    const std::vector<ObjDraw>& objects_near_rt() const;
    void objects_destroy();
    void cull_mesh_parts(VkCommandBuffer cmd);
    bool part_cull_draw(VkCommandBuffer cmd, const CastleMeshGpu* gp, bool shadow);
    void destroy_part_cull();
    // Far impostors of mesh parts (part_impostor.cpp; state: vk_engine/state/part_impostor.h): groups of
    // parts baked into octahedral cards, drawn instead of the parts when small on the screen.
    struct PartImpState;
    PartImpState* pimp_ = nullptr;
    void part_imp_frame(VkCommandBuffer cmd);
    void part_imp_draw(VkCommandBuffer cmd, bool depth_only, const glm::mat4& vp, const glm::mat4& prev_vp);
    void destroy_part_impostors();
    // People's occlusion (chr_occl.cpp; state: vk_engine/state/chr_occl.h): the NPC bodies and the
    // other players tested against the Hi-Z pyramid on the GPU; their skinned draws are indirect
    // (0 instances when hidden); the read-back lowers a long-hidden NPC's animation level.
    struct ChrOcclState;
    ChrOcclState* chrocc_ = nullptr;
    void cull_characters(VkCommandBuffer cmd);
    bool chr_occl_draw(VkCommandBuffer cmd, const void* who, uint32_t k, uint32_t index_count);
    bool chr_occl_hidden(uint32_t key) const;
    void destroy_chr_occl();
    // Batched draws of the culled parts (one indirect-count draw a pass) and shadow-caster occlusion
    // (mesh_part_cull.cpp): the batch's draw at the end of draw_castle_meshes; a part's constants
    // (color, emissive, tex_params, grass_params - castle_mesh.cpp); the batch's copy of a part's
    // geometry dropped after its vertices were rewritten (craters.cpp); the MAX pyramid of the sun
    // map built after it is drawn, and what the static clusters' sun selection needs to test against it.
    void part_batch_draw(VkCommandBuffer cmd, bool depth_only, const glm::mat4& vp, const glm::mat4& prev_vp);
    void mesh_part_consts(const CastleMeshGpu* gp, glm::vec4 out[4]);
    void part_geometry_changed(const CastleMeshGpu& g);
    void build_shadow_pyramid(VkCommandBuffer cmd);
    void shadow_pyramid_prepare();
    bool shadow_occl_params(glm::mat4& light_vp, glm::vec4& info) const;
    VkImageView shadow_occl_view() const;
    void init_cluster_draw();
    void destroy_cluster_draw();
    void cull_clusters(VkCommandBuffer cmd);
    void draw_clusters(VkCommandBuffer cmd);
    std::vector<VkDrawIndexedIndirectCommand> veg_cmd_template_;
    Mesh          veg_mesh_{};
    uint32_t      veg_count_ = 0, veg_vis_capacity_ = 0;
    VkBuffer      veg_inst_buf_ = VK_NULL_HANDLE, veg_vis_buf_ = VK_NULL_HANDLE,
                  veg_ind_buf_ = VK_NULL_HANDLE, veg_arch_buf_ = VK_NULL_HANDLE;
    VmaAllocation veg_inst_alloc_ = nullptr, veg_vis_alloc_ = nullptr,
                  veg_ind_alloc_ = nullptr, veg_arch_alloc_ = nullptr;
    VkDescriptorSetLayout veg_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool      veg_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet       veg_set_ = VK_NULL_HANDLE;
    VkPipelineLayout veg_layout_ = VK_NULL_HANDLE, veg_cull_layout_ = VK_NULL_HANDLE;
    VkPipeline veg_cull_pipeline_ = VK_NULL_HANDLE, veg_color_pipeline_ = VK_NULL_HANDLE,
               veg_gbuf_pipeline_ = VK_NULL_HANDLE, veg_depth_pipeline_ = VK_NULL_HANDLE, veg_imp_depth_pipeline_ = VK_NULL_HANDLE;
    VkShaderModule veg_vert_module_ = VK_NULL_HANDLE, veg_cull_module_ = VK_NULL_HANDLE;
    struct VegBlas { VkAccelerationStructureKHR as = VK_NULL_HANDLE; VkBuffer buf = VK_NULL_HANDLE;
                     VmaAllocation alloc = nullptr; VkDeviceAddress addr = 0; };
    std::vector<VegBlas> veg_blas_;
    std::vector<uint32_t> veg_rt_list_;
    int  veg_rt_cell_x_ = 0, veg_rt_cell_z_ = 0;
    float veg_rt_pick_x_ = 0.0f, veg_rt_pick_z_ = 0.0f;   // camera position of the last RT vegetation pick
    bool veg_rt_valid_ = false;
    // Cached TLAS records for veg_rt_list_ (rebuild_tlas): rebuilt only when
    // the list, the material base slot or the texture toggle changes.
    std::vector<uint32_t> veg_tlas_cache_list_;
    std::vector<VkAccelerationStructureInstanceKHR> veg_tlas_inst_;
    uint32_t veg_tlas_cache_base_ = UINT32_MAX;
    bool     veg_tlas_cache_tex_ = false;
    size_t veg_col_begin_ = SIZE_MAX;   // world_.aabbs index where veg colliders start
    static constexpr int kVegDrawLods = 10;  // 9 index ranges of a tree's mesh (engine/veg_lod.h kDrawBuckets; the 4 built meshes are the even ones) + its card
    static constexpr int kVegHizMaxMips = 14;
    std::vector<uint8_t> veg_has_imp_;
    VkBuffer      veg_fade_buf_ = VK_NULL_HANDLE;
    VmaAllocation veg_fade_alloc_ = nullptr;
    VkShaderModule veg_depth_frag_module_ = VK_NULL_HANDLE, veg_hiz_module_ = VK_NULL_HANDLE, veg_imp_depth_frag_module_ = VK_NULL_HANDLE;
    glm::mat4     veg_prev_vp_{1.0f};
    glm::vec3     veg_prev_eye_{0.0f};
    glm::vec3     veg_prev_fwd_{0.0f, 0.0f, -1.0f};
    uint32_t tlas_refits_ = 0;
    // The soldiers (the player's own body, other players, the fallen) into the same maps:
    // skin_shadow.vert on the world pipeline layout (it reads the bone palette).
    VkPipeline     skin_shadow_pipeline_ = VK_NULL_HANDLE;
    VkShaderModule skin_shadow_vert_ = VK_NULL_HANDLE;
    void draw_skinned_shadows(VkCommandBuffer cmd, const glm::mat4& light_vp, bool with_local);
    void init_clutter_shadow();
    void destroy_clutter_shadow();
    void render_clutter_shadow(VkCommandBuffer cmd);
    void update_clutter_shadow_vp();
    float hitch_prev_[6] = {};   // main-loop section ms of the previous frame
    float hitch_draw_[3] = {};   // draw(): tlas fence wait, cpu build, record+submit
    VkImage       veg_hiz_image_ = VK_NULL_HANDLE;
    VmaAllocation veg_hiz_alloc_ = nullptr;
    VkImageView   veg_hiz_view_ = VK_NULL_HANDLE;
    VkImageView   veg_hiz_mip_views_[kVegHizMaxMips]{};
    VkImageView   veg_hiz_src_view_ = VK_NULL_HANDLE;
    VkSampler     veg_hiz_sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout veg_hiz_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool veg_hiz_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet  veg_hiz_sets_[kVegHizMaxMips]{};
    VkPipelineLayout veg_hiz_layout_ = VK_NULL_HANDLE;
    VkPipeline       veg_hiz_pipeline_ = VK_NULL_HANDLE;
    uint32_t veg_hiz_w_ = 0, veg_hiz_h_ = 0, veg_hiz_mips_ = 0;
    bool     veg_hiz_ready_ = false, veg_hiz_have_prev_ = false;
    // The pyramid image has two layers (shaders/hiz_test.glsl): 0 = last frame's depth (the
    // views above), 1 = this frame's patch terrain (build_terrain_hiz). The culls read both
    // through the array view; veg_hiz_view_ stays layer 0 alone.
    VkImageView   veg_hiz_arr_view_ = VK_NULL_HANDLE;
    VkImageView   veg_hiz_t_mip_views_[kVegHizMaxMips]{};
    VkDescriptorSet veg_hiz_t_sets_[kVegHizMaxMips]{};
    VkImageView   veg_hiz_t_src_ = VK_NULL_HANDLE;      // the patch depth the layer-1 sets read
    bool          veg_hiz_terrain_ok_ = false;          // layer 1 holds this frame's terrain
    float         occl_mode_ = 0.0f;                    // this frame's occlusion mode for the culls (hiz_test.glsl)
    void occlusion_begin(VkCommandBuffer cmd);          // vegetation.cpp: layer 0, the camera-cut test, the mode
    void build_terrain_hiz(VkCommandBuffer cmd);        // vegetation.cpp: layer 1 from the patch depth
    void terrain_patches_early(VkCommandBuffer cmd);    // terrain_patches.cpp: cull + draw the patches before the object culls
    void write_patch_hiz_binding();                     // terrain_patches.cpp
    void create_veg_hiz();
    void destroy_veg_hiz();
    void destroy_veg_hiz_pipeline();
    void write_veg_hiz_binding();
    void build_veg_hiz(VkCommandBuffer cmd);
    void init_vegetation_data(const Heightmap& hm);
    void init_vegetation_pipelines();
    void build_veg_blas();
    void cull_vegetation(VkCommandBuffer cmd);
    void draw_vegetation(VkCommandBuffer cmd, bool depth_only);
    void destroy_vegetation();
    void collect_veg_rt_instances(glm::vec3 eye, uint32_t cap, std::vector<uint32_t>& out) const;
    // Small-plant species draw distance for scatter.vert / clutter_shadow.vert
    // (`max_d`: the shader fades plants out by 0.85 x max_d).
    float plant_max_d(int species) const {
        const float d = species == 16 ? 70.0f                                        // water lilies (a heavy mesh: 9000 rafts at 120 m cost 3 ms)
                      : species == 7 ? rt_.reed_draw_distance
                      : species == 15 ? std::max(rt_.ground_draw_distance, rt_.flower_draw_distance)   // grass tufts
                      : species == 17 ? std::clamp(rt_.grass_raymarch_distance, 24.0f, 75.0f) * 0.85f                // turf (plant_gpu.cpp places it to that range)
                      : species == 18 ? 230.0f * 0.85f                                                               // flowering meadow (plant_gpu.cpp places it to that range)
                      : species >= 8 ? rt_.ground_draw_distance : rt_.flower_draw_distance;
        return std::max(10.0f, d) / 0.85f;
    }
    void init_castle_meshes();       // GPU upload (init_world)
    void build_castle_mesh_blas();   // BLAS per part (init_rt)
    void build_mesh_part_blas(std::vector<CastleMeshGpu>& parts);
    void destroy_castle_meshes();
    // Draws every visible castle mesh with the bound pipeline. `depth_only`
    // pushes the depth-prepass constants; `shadow_layout` != null pushes
    // just the light MVP (sun shadow-map pipeline).
    void draw_castle_meshes(VkCommandBuffer cmd, const glm::mat4& vp,
                            const glm::mat4& prev_vp, const Frustum& fr,
                            bool depth_only, VkPipelineLayout shadow_layout);
    VkPipeline     scatter_pipeline_    = VK_NULL_HANDLE;
    VkPipeline     scatter_plant_pipeline_ = VK_NULL_HANDLE;
    VkShaderModule scatter_vert_module_ = VK_NULL_HANDLE;
    VkShaderModule scatter_frag_module_ = VK_NULL_HANDLE;
    void init_scatter_pipeline();
    void destroy_scatter_pipeline();

    // Raymarched grass — fullscreen SDF blade field. Drawn into the same
    // color/motion/depth attachments as cube draws after them, so the
    // depth pre-pass (cubes/castle/dyn) correctly occludes grass. Reuses
    // taa.vert as a fullscreen-triangle vertex shader.
    VkPipeline       grass_rm_pipeline_   = VK_NULL_HANDLE;
    VkShaderModule   grass_rm_frag_module_ = VK_NULL_HANDLE;
    void init_grass_raymarch_pipeline();
    void destroy_grass_raymarch_pipeline();
    void render_grass_raymarch(VkCommandBuffer cmd);
    // The world's slow fields (land / sea, ranges) round the camera as a texture, for the
    // terrain shader (vk_engine/wm_cache.cpp).
    VkImage          wm_cache_image_[2] = {};       // [0] near (4 m a texel), [1] far (160 m)
    VmaAllocation    wm_cache_alloc_[2] = {};
    VkImageView      wm_cache_view_[2]  = {};
    VkSampler        wm_cache_sampler_  = VK_NULL_HANDLE;
    VkPipeline       wm_cache_pipeline_ = VK_NULL_HANDLE;
    VkShaderModule   wm_cache_frag_     = VK_NULL_HANDLE;
    glm::vec2        wm_cache_org_[2] = { glm::vec2(0.0f), glm::vec2(0.0f) };
    bool             wm_cache_valid_ = false;
    bool             wm_cache_dirty_[2] = { false, false };
    float            wm_cache_key_[32] = {};
    void init_wm_cache();
    void destroy_wm_cache();
    void wm_cache_plan(struct SceneUBO& data);
    void wm_cache_bake(VkCommandBuffer cmd);
    // The trail round the player: where people and cars have just been, for plants to lean
    // away from (vk_engine/grass_trail.cpp).
    VkImage          grass_trail_image_[2] = {};    // [0] this frame's (scene binding 41), [1] last frame's (42)
    VmaAllocation    grass_trail_alloc_[2] = {};
    VkImageView      grass_trail_view_[2]  = {};
    VkSampler        grass_trail_sampler_  = VK_NULL_HANDLE;
    VkPipeline       grass_trail_pipeline_ = VK_NULL_HANDLE;
    VkShaderModule   grass_trail_frag_     = VK_NULL_HANDLE;
    glm::vec2        grass_trail_org_ = glm::vec2(0.0f);    // world x, z of the window's corner
    float            grass_trail_time_ = 0.0f;
    void init_grass_trail();
    void destroy_grass_trail();
    void grass_trail_update(VkCommandBuffer cmd);
    // The wind field round the camera (vk_engine/wind_fluid.cpp): scene binding 45.
    void init_wind_fluid();
    void destroy_wind_fluid();
    void wind_fluid_update(VkCommandBuffer cmd);
    // The water's simulation (vk_engine/water_sim.cpp): the wind sea's FFT cascades, the ripple
    // field round the camera; scene bindings 51..53. State private to that file.
    void init_water_sim();
    void destroy_water_sim();
    void water_sim_update(VkCommandBuffer cmd);
    void water_sim_fill(struct SceneUBO& d);
    // The local shallow-water solver round the camera (vk_engine/water_solver.cpp): scene binding
    // 54, its foam particles drawn at the end of render_fx. State private to that file.
    void init_water_solver();
    void destroy_water_solver();
    void water_solver_update(VkCommandBuffer cmd);
    void water_solver_fill(struct SceneUBO& d);
    void water_solver_draw(VkCommandBuffer cmd);
    bool water_solver_drawing() const;
    // GPU particles (vk_engine/gpu_particles_gpu.cpp; emitters: engine/gpu_particles.h): simulated
    // and sorted before render_fx, drawn in it. State private to that file (state/gpu_particles.h).
    void init_gpu_particles();
    void destroy_gpu_particles();
    void gpu_particles_update(VkCommandBuffer cmd);
    void gpu_particles_draw(VkCommandBuffer cmd);
    bool gpu_particles_drawing() const;
    // The open sea's camera-projected grid (vk_engine/water_grid.cpp): its depth picture, scene
    // binding 62, read by the terrain pass for the sea's hit. State private to that file.
    void init_water_grid();
    void destroy_water_grid();
    void water_grid_prepare();                       // (before any recording: size, this frame's on / off)
    void render_water_grid(VkCommandBuffer cmd);
    glm::vec4 grass_trail_window() const;

    // Heightmap raw heights as an R32_SFLOAT texture. Used by the
    // procedural raymarched terrain shader (binding 8) so the
    // procedural surface follows the gameplay heightmap shape.
    // Uploaded once at init from terrain_data_.heights; sculpt edits
    // don't propagate (re-call init_terrain_height_texture to refresh).
    VkImage           terrain_height_image_   = VK_NULL_HANDLE;
    VmaAllocation     terrain_height_alloc_   = nullptr;
    VkImageView       terrain_height_view_    = VK_NULL_HANDLE;
    VkSampler         terrain_height_sampler_ = VK_NULL_HANDLE;
    float             terrain_height_max_     = 0.0f;   // upper-bound for raymarch early-out
    void init_terrain_height_texture();
    void destroy_terrain_height_texture();
    // FULL (non-delta) baked terrain height as its own R32F texture at
    // binding 17 — the exact array the CDLOD mesh + physics are built
    // from. The water path in terrain_raymarch.frag samples THIS in
    // mesh-terrain mode so its shore / showthrough / reflection /
    // self-shadow reference the real mesh surface instead of evaluating
    // the procedural FBM noise. Same dim+1 layout as binding 8.
    VkImage           terrain_height_full_image_   = VK_NULL_HANDLE;
    VmaAllocation     terrain_height_full_alloc_   = nullptr;
    VkImageView       terrain_height_full_view_    = VK_NULL_HANDLE;
    VkSampler         terrain_height_full_sampler_ = VK_NULL_HANDLE;
    void init_terrain_height_full_texture();
    void refresh_terrain_height_full_texture();
    void upload_terrain_height_full_payload(VkImageLayout src_layout);
    // Persist / load the live (possibly sculpt-edited) heightmap to
    // assets/level1_heights.bin. Save writes dim/cell/origin header +
    // raw float data; load is automatic in init_world if the file
    // exists and metadata matches.
    bool save_terrain_heights();
    // Re-upload the heightmap delta (current - baseline) into binding
    // 8 so the raymarch shader's terrainM picks up sculpt edits +
    // plateau-noise + saved-overlay changes. Baseline is captured at
    // level load (the procedural FBM result); only deltas are sent.
    // Cheap (one staging copy of dim×dim×4 bytes); use sparingly.
    void refresh_terrain_height_texture();
    // Set after sculpt / plateau-noise / load so the next frame can
    // call refresh_terrain_height_texture once instead of every brush
    // step.
    bool terrain_height_dirty_ = false;
    // Procedural baseline captured at init_world. delta_to_upload =
    // terrain_data_.heights[i] - terrain_baseline_heights_[i].
    std::vector<float> terrain_baseline_heights_;
    // 32×32 max-height hi-Z grid, baked once at world load from
    // terrain_data_.heights (post sculpt-overlay) + safety margin.
    // Copied into SceneUBO.terrain_max_grid each frame. 1024 floats.
    std::array<float, 1024> terrain_max_grid_{};
    bool terrain_max_grid_ready_ = false;
    // Add stratified noise to the heightmap inside the rectangular
    // plateau region — gives the castle pad some natural relief
    // instead of being a perfect flat. Modifies terrain_data_ in
    // place; caller can save it. Amplitude is in metres.
    void add_plateau_noise(float amplitude_m, float frequency);
    // Re-bake an FBM erosion-style perturbation into every cell that
    // has been raised above the procedural baseline. The result is
    // that smooth dome-shaped sculpt strokes pick up natural-looking
    // ridges + valleys + grain. amplitude_factor controls how strong
    // the perturbation is relative to the local sculpt amount;
    // frequency is the base FBM scale (cycles per metre). Marks all
    // chunks dirty + triggers a delta-texture refresh.
    void add_fbm_erosion_to_sculpted(float amplitude_factor, float frequency);

    // CPU-baked heightmap sun-shadow texture (R8). Sampled by
    // grass.vert per blade so distant grass picks up mountain
    // shadows without firing any RT rays. Re-baked when sun
    // direction changes (sun_pitch/sun_yaw sliders).
    VkImage           terrain_shadow_image_   = VK_NULL_HANDLE;
    VmaAllocation     terrain_shadow_alloc_   = nullptr;
    VkImageView       terrain_shadow_view_    = VK_NULL_HANDLE;
    VkSampler         terrain_shadow_sampler_ = VK_NULL_HANDLE;
    int               terrain_shadow_dim_     = 0;
    glm::vec3         terrain_shadow_sun_dir_ = glm::vec3(0.0f);
    // Async worker-thread bake. The bake CPU work runs entirely off
    // the main thread; main only does (a) sorting + posting the
    // job list when the sun direction changes and (b) draining
    // ready results once per frame and uploading them to the GPU
    // image. Distant tiles arrive with delay (acceptable per spec)
    // but the main FPS is never blocked by bake work.
    struct ShadowBakeTile { int ix, iz, w, h; float dist_sq; };
    struct ShadowBakeJob  { int ix, iz, w, h; int ss; glm::vec3 sun_dir; };
    struct ShadowBakeResult {
        int ix, iz, w, h, ss;
        glm::vec3 sun_dir;
        std::vector<uint8_t> data;
    };
    int terrain_shadow_active_ss_ = 1;  // current texture's supersample factor
    glm::vec3 terrain_shadow_target_sun_dir_ = glm::vec3(0.0f);
    static constexpr int kShadowTileSize           = 64;
    static constexpr int kShadowUploadsPerFrame    = 48;   // 64x64 RG8 tiles: 8 KB each
    // Immutable heightmap snapshot the worker reads — taken once at
    // engine init (after init_world). Sculpt edits don't propagate
    // (acceptable; sculpt is rare and we can rebuild the snapshot
    // explicitly if/when that path matters).
    Heightmap                       terrain_shadow_baker_hm_;
    std::thread                     terrain_shadow_worker_;
    // Extra threads draining the same job queue (startup streams the
    // whole bake in ~1 s instead of ~10 s on one thread).
    std::vector<std::thread>        terrain_shadow_helpers_;
    std::mutex                      terrain_shadow_mutex_;
    std::condition_variable         terrain_shadow_cv_;
    std::deque<ShadowBakeJob>       terrain_shadow_jobs_;     // main → worker
    std::deque<ShadowBakeResult>    terrain_shadow_results_;  // worker → main
    std::atomic<bool>               terrain_shadow_stop_{false};
    // defer_bake: upload a neutral (fully lit) texture now and let the
    // background worker bake it tile by tile, nearest first (startup).
    void rebuild_terrain_shadow_texture(bool defer_bake = false);
    void enqueue_terrain_shadow_rebake(glm::vec3 target_sun);
    void tick_terrain_shadow_progressive();
    void destroy_terrain_shadow_texture();
    // Shared upload helper for init_/refresh_terrain_height_texture.
    void upload_terrain_height_payload(VkImageLayout src_layout);
    void start_terrain_shadow_worker();
    void stop_terrain_shadow_worker();
    void terrain_shadow_worker_loop();

    // Sun shadow map (single-cascade, ortho). Replaces the heightmap-bake
    // path for grass and lets dynamic occluders (castle, dyn-props) cast
    // sun shadows on grass. 2048² D32 depth target rendered each frame
    // via shadow_pipeline_ in render_sun_shadow_pass(). Sampled by
    // grass.vert at scene_desc binding 7 as a sampler2DShadow (hardware
    // PCF). Cube.frag continues to use RT shadow rays — the shadow map
    // here is grass-only for now.
    // Allowed resolutions for the rt_.shadow_map_resolution slider. Anything
    // else snaps to the nearest. 4096 is borderline on weak GPUs; the cap
    // keeps a typo from forcing a huge alloc.
    static constexpr int kShadowMapResolutions[] = { 512, 1024, 2048, 4096, 8192 };
    void init_sun_shadow_resources();
    void destroy_sun_shadow_resources();
    void init_sun_shadow_pipeline();
    void destroy_sun_shadow_pipeline();
    void update_sun_shadow_light_vp();
    void render_sun_shadow_pass(VkCommandBuffer cmd);

    // Phase 4 sculpt state. The brush is driven by the player's center-
    // screen ray; click-and-hold raises/lowers/smooths the heightmap
    // within `terrain_brush_radius` of the hit point. Mutated chunks
    // are rebuilt the next frame; the BLAS + Jolt heightfield are
    // refreshed when the stroke ends (mouse-up) so the per-frame cost
    // stays low.
    // GrassAdd / GrassRemove paint the R channel of grass_mask_ (the
    // eligibility mask sampled by both grass renderers). They reuse the
    // same brush radius / strength / falloff as the height modes; the
    // height array is left alone, so a stroke in either mode never
    // touches collision or geometry.
    // Erode adds the same FBM-with-derivative-erosion detail the
    // raymarched terrain uses, scaled by brush falloff. ErodeSmooth
    // is the inverse: pulls detail back toward the local mean. Both
    // are heightmap modes; the existing one-shot 'Apply FBM erosion
    // to sculpted area' button still exists in the UI.
    enum class TerrainBrushMode {
        Raise, Lower, Smooth, Flatten,
        GrassAdd, GrassRemove,
        Erode, ErodeSmooth,
        ZonePaint            // vegetation zones (veg_zones.cpp); no height change
    };
    // Painted vegetation + edit-mode panel (veg_zones.cpp, veg_paint.h).
    PaintMap paint_;                          // presets + trees / bushes / grass layers
    int   paint_active_ = 1;                  // preset the brush paints with
    bool  paint_dirty_veg_ = false;           // trees / bushes stale (painted or preset edited)
    bool  paint_dirty_grass_ = false;         // grass tufts stale
    bool  paint_unsaved_ = false;
    bool  veg_auto_replant_ = true;
    bool  veg_replant_request_ = false;
    bool  scatter_rebuild_request_ = false;
    bool  edit_cursor_free_ = false;          // M: mouse works the edit panel
    bool  edit_m_prev_ = false;
    HeightmapParams terrain_hp_{};            // kept for rebuilding the small plants
    void  load_paint();
    bool  save_paint();
    void  paint_veg(bool erase);
    void  request_paint_apply(bool everything);
    void  replant_vegetation();
    // The placement itself (the slow part) runs on a worker thread so the
    // game keeps running while a painted stroke is applied.
    struct VegJobResult { std::vector<VegInstance> inst; std::vector<collision::AABB> cols; WorldPropStats st; double ms = 0.0; };
    std::future<VegJobResult> veg_job_;
    bool      veg_job_active_ = false;
    PaintMap  veg_job_paint_;
    Heightmap veg_job_hm_;
    bool      scatter_after_edit_ = false;    // ground cover catches up when edit mode is left
    void  start_veg_replant();
    void  finish_veg_replant(VegJobResult&& r);
    void  build_scatter_from(const Heightmap& hm);
    void  rebuild_scatter();
    void  build_edit_ui();
    WorldPropParams veg_place_params() const;
    static bool brush_mode_is_grass(TerrainBrushMode m) {
        return m == TerrainBrushMode::GrassAdd ||
               m == TerrainBrushMode::GrassRemove;
    }
    bool  terrain_edit_mode_     = false;
    bool  terrain_stroke_active_ = false;     // mouse held since stroke begin
    bool  terrain_blas_dirty_    = false;     // rebuild BLAS at next safe point
    bool  terrain_jolt_dirty_    = false;     // rebuild Jolt heightfield
    TerrainBrushMode terrain_brush_mode_ = TerrainBrushMode::Raise;
    float terrain_brush_radius_  = 6.0f;       // metres
    float terrain_brush_strength_ = 8.0f;      // metres/sec at brush centre
    float terrain_brush_flatten_target_ = 22.0f;
    // Multiply per-cell sculpt delta by `1 + noise·strength` so
    // raise/lower areas pick up FBM-like variation instead of
    // looking like flat squares. 0 = clean / artificial, 1 = strong
    // hill-like noise. Frequency is metres-per-cycle of the base
    // octave (≈ 4 m default = visible bumps without aliasing).
    float terrain_brush_noise_strength_ = 0.6f;
    float terrain_brush_noise_freq_     = 0.25f;
    // When true, the per-cell noise multiplier on Raise/Lower uses the
    // same FBM-with-derivative-erosion the raymarched terrain uses
    // (terrain_raymarch.frag::terrainM), so sculpted hills inherit the
    // ridge/valley character of the surrounding procedural terrain.
    // When false, the cheap 3-octave value-noise is used (faster, but
    // looks like generic bumps that don't match the terrain).
    bool  terrain_brush_use_fbm_erosion_ = true;
    int   terrain_brush_fbm_octaves_     = 6;
    glm::vec3 terrain_brush_world_pos_{0.0f}; // last hit point (UI gizmo)
    bool  terrain_brush_has_hit_ = false;
    void apply_terrain_brush(float dt);
    void refresh_terrain_blas();
    void refresh_terrain_collision();

    VkBuffer tlas_buffer_ = VK_NULL_HANDLE;
    VmaAllocation tlas_alloc_ = nullptr;
    VkAccelerationStructureKHR tlas_ = VK_NULL_HANDLE;
    VkDeviceSize tlas_buffer_size_ = 0;
    // Frames in flight: each frame builds its TLAS into tlas_stage_[slot] on
    // the compute queue (overlapping the previous frame), and the graphics
    // queue clones it into the bound tlas_ at frame start (record_tlas_publish).
    VkBuffer                   tlas_stage_buffer_[kFrameOverlap]{};
    VmaAllocation              tlas_stage_alloc_[kFrameOverlap]{};
    VkAccelerationStructureKHR tlas_stage_[kFrameOverlap]{};
    int                        tlas_last_built_slot_ = -1;   // newest valid stage (UPDATE source)
    bool                       tlas_publish_pending_ = false; // built this frame, clone before use
    void record_tlas_publish(VkCommandBuffer cmd);
    uint32_t tlas_max_instances_ = 0;

    VkBuffer tlas_scratch_buffer_ = VK_NULL_HANDLE;
    VmaAllocation tlas_scratch_alloc_ = nullptr;
    VkDeviceAddress tlas_scratch_address_ = 0;

    // TLAS instance input, one per frame slot: the CPU fills slot N while
    // the compute queue may still be building from slot N-1.
    VkBuffer instances_buffer_[kFrameOverlap]{};
    VmaAllocation instances_alloc_[kFrameOverlap]{};
    void* instances_mapped_[kFrameOverlap]{};
    VkDeviceAddress instances_buffer_address_[kFrameOverlap]{};
    // Dynamic part of materials / prev_transforms for this build (uploaded
    // through the frame upload ring; slots [static_mats, mat_idx)).
    std::vector<glm::vec4> tlas_dyn_mats_;
    std::vector<glm::mat4> tlas_dyn_prevs_;

    // Per-instance material data (color, emissive). Indexed in the shader by
    // the TLAS instance's custom index. Used by the GI bounce to pick up
    // surface color of the hit point.
    VkBuffer materials_buffer_ = VK_NULL_HANDLE;
    VmaAllocation materials_alloc_ = nullptr;
    void* materials_mapped_ = nullptr;

    // Per-instance previous-frame world matrix (mat4 per slot, indexed by
    // TLAS custom index). Foundation for proper motion vectors / SVGF: a
    // future motion-vector pass reads this to reproject a hit's world point
    // through prev_view_proj and computes screen-space delta vs current uv.
    // Static brushes write current = prev (they don't move; reprojection is
    // camera-only). Dynamic props write DynRender::prev_world. Particles &
    // projectiles write current as prev (zero-motion approximation, fine at
    // their sub-pixel size). Buffer is host-mapped, written every frame.
    VkBuffer prev_transforms_buffer_ = VK_NULL_HANDLE;
    VmaAllocation prev_transforms_alloc_ = nullptr;
    void* prev_transforms_mapped_ = nullptr;

    bool rt_initialized_ = false;
    // TLAS instance count from the previous rebuild. When the new build's
    // count matches, rebuild_tlas() uses MODE_UPDATE instead of MODE_BUILD —
    // big perf win since update is much cheaper than full build. Reset to
    // UINT32_MAX to force a full rebuild next frame (e.g., on resize).
    uint32_t prev_tlas_n_ = UINT32_MAX;
    // Skip the TLAS update entirely when the dynamic instance set hasn't
    // moved since last frame. Hash of dyn-prop transforms + projectile
    // poses; if it matches AND nothing structural changed, the existing
    // tlas_ contents are still valid for cube.frag's reads.
    uint64_t prev_dyn_signature_ = 0;
    bool     tlas_first_build_done_ = false;

    // Per-frame camera state shared by render_terrain_raymarch_lr,
    // render_world_depth_pass and render_world. compute_frame_view() at
    // the top of draw() captures it once; the three render methods read
    // from current_frame_view_ instead of each rebuilding aspect/lerp/
    // view/proj/Halton-jitter independently.
    struct FrameView {
        glm::vec3 render_pos{0.0f};
        // Sub-pixel jitter applied to the projection matrix this frame
        // (in NDC units). FSR2's Phase 3 accumulator needs this to
        // cancel jitter when reprojecting the previous frame.
        glm::vec2 jitter{0.0f};
        // Smoothed eye position (render_pos + eye_offset) — must mirror
        // the lerp used for the view matrix, otherwise raymarched passes
        // (terrain, grass) whose ray origin reads scene.camera_pos drift
        // out of sync with rasterised geometry whose mvp uses fv.vp,
        // showing as one-frame "lag" on stop.
        glm::vec3 eye_pos{0.0f};
        glm::mat4 view{1.0f};
        glm::mat4 proj{1.0f};
        glm::mat4 vp{1.0f};
        glm::mat4 inv_vp{1.0f};
        // Cached glm::inverse(view) -- draw_viewmodel needs it and
        // recomputing once per frame is wasteful (the value is purely
        // a function of the same camera state we already captured).
        glm::mat4 inv_view{1.0f};
        // Frustum derived from vp. Extracted once and reused by
        // render_world_depth_pass / render_world_shadow_lr_pass /
        // render_world (3x same vp). Each extract is 6 plane normalise
        // sqrts + a mat4 transpose; not free at 240+ fps.
        Frustum frustum{};
    };
    FrameView current_frame_view_{};
    FrameView compute_frame_view();

    // Static-brush portion of the TLAS instance + material buffer is baked
    // once per (level, textures_enabled) and memcpy'd into slots
    // [0..static_n) every frame instead of being recomputed. Re-baked when
    // textures-toggled (material entries depend on tex_on).
    std::vector<VkAccelerationStructureInstanceKHR> static_brush_instances_;
    std::vector<glm::vec4> static_brush_materials_;  // 3 vec4 per brush
    // Parallel mat4 per brush (the un-transposed model matrix). Used to
    // populate prev_transforms_buffer_'s static slots — static brushes don't
    // move so prev_world == current world; we just memcpy this block.
    std::vector<glm::mat4> static_brush_worlds_;
    bool static_brush_tex_on_ = false;
    bool static_brush_dirty_ = true;
    // Tracks whether the last bake_static_brushes() included the terrain
    // BLAS. Flipped when rt_.terrain_raymarch_enabled toggles → forces a
    // rebake so the TLAS instance set matches the current mode.
    bool terrain_in_tlas_baked_ = false;

    // True when the chunked terrain BLAS should be in the TLAS. Skipped
    // while raymarch terrain is active — the mesh BLAS shape doesn't
    // match the visible FBM surface, so castle/dyn-prop RT shadows would
    // land on the wrong geometry.
    inline bool tlas_includes_terrain_blas() const {
        return terrain_blas_device_address_ != 0 && !rt_.terrain_raymarch_enabled;
    }
    // True when something on screen samples the heightmap-shadow texture
    // (cube.frag's mesh-terrain branch + grass.vert). Raymarch terrain
    // and raymarch grass don't read it.
    inline bool needs_heightmap_shadow() const {
        return !rt_.terrain_raymarch_enabled ||
               (rt_.grass_enabled && !rt_.grass_raymarch_enabled);
    }
    // Set whenever bake_static_brushes() reseeds static_brush_materials_
    // / _worlds_ / _instances_; cleared after the per-frame memcpy
    // copies them into the GPU-visible buffers. Avoids re-uploading
    // ~200 KB of unchanged static data every frame.
    bool static_brush_uploaded_ = false;

    // --- TAA: scene color + history ping-pong ---
    VkImage      scene_color_image_ = VK_NULL_HANDLE;
    VmaAllocation scene_color_alloc_ = nullptr;
    // A copy of the lit frame, made before the glass is drawn: what is seen through a pane
    // (glass.frag, binding 38).
    VkImage       scene_copy_image_ = VK_NULL_HANDLE;
    VmaAllocation scene_copy_alloc_ = nullptr;
    VkImageView   scene_copy_view_ = VK_NULL_HANDLE;
    void          write_scene_copy_binding();
    VkImageView  scene_color_view_ = VK_NULL_HANDLE;
    VkFormat     scene_color_format_ = VK_FORMAT_R16G16B16A16_SFLOAT;

    // Per-pixel screen-space motion vector image: prev_uv - current_uv (in
    // [-1, 1] NDC-half-space). Allocated at swapchain res, recreated on
    // resize alongside scene_color. Sentinel value (0, 0) means "no motion
    // info available" — the TAA shader's existing depth-reconstruct path is
    // used as a fallback. Currently allocated but not yet written by
    // cube.frag — see 4a-svgf-finalize task for the remaining shader work.
    VkImage      motion_vec_image_ = VK_NULL_HANDLE;
    VmaAllocation motion_vec_alloc_ = nullptr;
    VkImageView  motion_vec_view_ = VK_NULL_HANDLE;
    VkFormat     motion_vec_format_ = VK_FORMAT_R16G16_SFLOAT;

    // --- Deferred renderer G-buffer (migration phases 1+) ---
    //   gbuffer0 RGBA8        : albedo.rgb + material_id.a
    //   gbuffer1 R10G10B10A2  : octahedral_normal.rg + roughness.b +
    //                            metallic_flag.a (2-bit, 0 or 1)
    // Both reused across the frame: written by the geometry pass(es) and
    // read by the deferred lighting pass. Allocated at render_extent_
    // alongside scene_color; freed/recreated together.
    VkImage      gbuffer0_image_ = VK_NULL_HANDLE;
    VmaAllocation gbuffer0_alloc_ = nullptr;
    VkImageView  gbuffer0_view_ = VK_NULL_HANDLE;
    VkFormat     gbuffer0_format_ = VK_FORMAT_R8G8B8A8_SRGB;   // sRGB: 8-bit linear albedo banded in darks; alpha (material id) stays linear
    VkImage      gbuffer1_image_ = VK_NULL_HANDLE;
    VmaAllocation gbuffer1_alloc_ = nullptr;
    VkImageView  gbuffer1_view_ = VK_NULL_HANDLE;
    VkFormat     gbuffer1_format_ = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    // Staging colour buffer for the deferred lighting pass (Phase 3).
    // Same RGBA16F format as scene_color so it can be sampled by TAA/
    // SVGF/compose with no descriptor changes. The lighting pass reads
    // gbuffer0+1 + depth + the existing scene-set bindings and writes
    // this; compose picks scene_color vs staging_color via a runtime
    // toggle (deferred_lighting_active_).
    VkImage      staging_color_image_ = VK_NULL_HANDLE;
    VmaAllocation staging_color_alloc_ = nullptr;
    VkImageView  staging_color_view_ = VK_NULL_HANDLE;
    // Deferred GI temporal-denoise history (RGBA16F, render extent,
    // GENERAL layout, ping-pong by frame parity). .rgb = accumulated
    // raw GI irradiance, .a = sample count M. Read/written by
    // deferred_lighting.frag (bindings 9/10 of its set); created and
    // resized alongside the other render-extent targets in taa.cpp.
    VkImage       deferred_gi_hist_image_[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };
    VmaAllocation deferred_gi_hist_alloc_[2] = { nullptr, nullptr };
    VkImageView   deferred_gi_hist_view_[2]  = { VK_NULL_HANDLE, VK_NULL_HANDLE };
    // FAST GI history (R16F luminance, ~3-frame EMA, same ping-pong).
    // The ReBLUR/Lumen anti-lag pattern: when the fast EMA diverges
    // from the slow accumulator above, the lighting itself changed
    // (e.g. a crate's shadow moved off a floor pixel — no motion
    // vector exists THERE) → rescale slow history to the fast
    // luminance and shorten it. Kills shadow ghost trails in ~4 frames.
    VkImage       deferred_gi_fast_image_[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };
    VmaAllocation deferred_gi_fast_alloc_[2] = { nullptr, nullptr };
    VkImageView   deferred_gi_fast_view_[2]  = { VK_NULL_HANDLE, VK_NULL_HANDLE };
    // Now defaults ON: forward path remains bit-perfect (7/7 SAD PASS)
    // and is reachable via --deferred 0 for A/B testing. Deferred
    // matches forward within 0.8-2.0% mean SAD across the seven
    // reference scenes (scene 6 passes the full 1.5% gate); remaining
    // gap is per-pixel GI variance on shadow edges that ReSTIR + SVGF
    // temporal denoise handles in forward but not in this path.
    bool deferred_lighting_active_ = true;
    // Deferred lighting pipeline (Phase 3).
    VkPipeline       deferred_lighting_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout deferred_lighting_pipeline_layout_ = VK_NULL_HANDLE;
    VkShaderModule   deferred_lighting_vert_ = VK_NULL_HANDLE;
    VkShaderModule   deferred_lighting_frag_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout deferred_lighting_desc_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool deferred_lighting_desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet  deferred_lighting_desc_set_ = VK_NULL_HANDLE;
    void init_deferred_lighting();
    void destroy_deferred_lighting();
    void render_deferred_lighting(VkCommandBuffer cmd);

    static constexpr int kHistorySlots = 2;
    VkImage      history_image_[kHistorySlots]{ VK_NULL_HANDLE, VK_NULL_HANDLE };
    VmaAllocation history_alloc_[kHistorySlots]{ nullptr, nullptr };
    VkImageView  history_view_[kHistorySlots]{ VK_NULL_HANDLE, VK_NULL_HANDLE };

    VkSampler    linear_sampler_ = VK_NULL_HANDLE;

    // (the state of this is private to its own files: vk_engine/state/taa.h)
    struct TaaState;
    TaaState* taa_ = nullptr;


    // (the state of this is private to its own files: vk_engine/state/taau.h)
    struct TaauState;
    TaauState* taau_ = nullptr;
    // (the state of this is private to its own files: vk_engine/state/compose.h)
    struct ComposeState;
    ComposeState* compose_ = nullptr;
    // Post effects after the reference game (vk_engine/post_fx.cpp; state: vk_engine/state/post_fx.h):
    // histogram exposure, AgX look, local tone mapping, glare sprites, motion blur, depth of
    // field, colour-blind view. docs/ARCHITECTURE.md "Post effects".
    struct PostFxState;
    PostFxState* pfx_ = nullptr;
    // The ground and the objects on it (vk_engine/ground_fx.cpp; state vk_engine/state/ground_fx.h;
    // shaders/ground_fx.glsl): the paste into the ground, the far ground's capture of placed
    // objects, the deferred decals. Scene set bindings 60 (block) and 61 (capture); deferred set 30.
    struct GroundFxState;
    GroundFxState* gfx_ = nullptr;
    void init_ground_fx();
    void destroy_ground_fx();
    // The rock kit's bake and the breaker pattern (vk_engine/rock_bake.cpp; state/rock_bake.h): scene binding 63.
    struct RockBakeState;
    RockBakeState* rock_bake_ = nullptr;
    void init_rock_bake();
    void destroy_rock_bake();
    glm::vec4 rock_bake_block() const;                 // what the shaders may read of it (gfx.rock)
    // The formations' tops from above, round the camera (rock_bake.cpp / rock_formations_gpu.cpp): what the
    // grass placement stands blades on (tuft_place.comp binding 10).
    void rock_tops_upload(const float* rg);            // kRockTopsN x kRockTopsN pairs (height, flag); row 0 = the header
    VkImageView rock_tops_view() const;
    VkSampler   rock_tops_sampler() const;
    void rockf_tops_poll();
    static constexpr int   kRockTopsN = 384;
    static constexpr float kRockTopsTexel = 0.25f;
    void ground_fx_frame(VkCommandBuffer cmd);         // after the baked ground texture, before the world pass
    void ground_fx_bind_deferred();                    // the block into the deferred lighting set (binding 30)
    void gfx_lsd_capture(VkCommandBuffer cmd);         // the top-down capture: what came into the window / changed
    void gfx_decals_frame();                           // the decals near the camera, culled and binned into tiles
    // GPU DECALS (vk_engine/gpu_decals.cpp; state/gpu_decals.h; shaders/gpu_decal_*): one store of box
    // decals on the GPU - the authored ground decals, the gun's marks, dried blood, tyre marks, crater
    // earth - culled and binned into 16 x 16 tiles every frame, applied to the G-buffer before the
    // lighting. VIBE_NO_GPU_DECALS=1: the old CPU route (ground_decals.glsl), VIBE_LOG_DECALS=1.
    struct GpuDecalState;
    GpuDecalState* gdec_ = nullptr;
    struct GpuDecalSpec {                              // one decal: a box, ay the projection axis (out of the surface)
        glm::vec3 c{0.0f}, ax{0.0f}, ay{0.0f}, az{0.0f};
        int      look = 0;                             // decal_looks.glsl kGd*
        uint32_t flags = 0;                            // gpu_decal.glsl kGdc*: channels, any face, on vehicles / people
        float    strength = 1.0f, ratio = 1.0f, seed = 0.0f;
        float    delay = 0.0f, life = 0.0f, fade_in = 0.0f, fade_out = 0.0f;   // seconds; life 0 = for ever
        glm::vec4 tint{0.0f};                          // multiplies the look's colour (x2) by tint.a
    };
    bool gpu_decals_on() const;                        // the GPU route draws this frame's decals
    void gpu_decal_add(const GpuDecalSpec& s);         // into the ring (the oldest is written over)
    void gpu_decals_authored(const std::vector<GpuDecalSpec>& set);   // the authored set near the camera (ground_fx.cpp)
    void gpu_decal_tyre(const void* car, int wheel, glm::vec3 at, glm::vec3 half_across, glm::vec3 up, float k, bool hard);
    void gpu_decals_shift(glm::dvec2 s);               // the chart moved by s (globe_shift_history)
    void gpu_decals_render(VkCommandBuffer cmd);       // after the world pass, before the deferred lighting (frame.cpp)
    void destroy_gpu_decals();
    // PAINTED MARKINGS (render/paint.cpp; state/paint.h; the file and the bake: engine/paint.h; shaders/paint.*): the
    // places' `paint` files, assets/world/home.paint and the markings code lays (stop lines), as boxes projected onto
    // the G-buffer after the decals. VIBE_NO_PAINT=1: none; VIBE_LOG_PAINT=1: sources, boxes drawn.
    struct PaintState;
    PaintState* marks_paint_ = nullptr;
    struct PkgPaint { std::string id, root, file; glm::mat4 X{1.0f}; };
    void pkg_paint_list(std::vector<PkgPaint>& out) const;      // (package_stream.cpp) the packages whose sidecar is in, with a paint file
    void paint_code_set(const std::string& name, const std::vector<paint::Item>& items);      // markings laid by code, home coordinates (replaces that name's)
    void paint_render(VkCommandBuffer cmd);            // after gpu_decals_render, before the deferred lighting (frame.cpp)
    void destroy_paint();
    void init_post_fx();
    void destroy_post_fx();
    void post_fx_settings_env();                       // VIBE_PFX_<KEY> overrides + clamps (load_settings)
    void post_fx_prepare();                            // CPU side, before any recording (resize, enclosure rays)
    void post_fx_upload(VkCommandBuffer cmd);          // the parameter block (before exposure.comp)
    void post_fx_run(VkCommandBuffer cmd);             // LTM, DoF, motion blur, glare (after exposure.comp)
    void post_fx_bind_compose(int slot, VkImageView hist_src);   // from rewrite_compose_image_bindings
    VkDescriptorSet post_fx_compose_set(int slot) const;         // compose's set for this frame
    // Tracks in snow and sand: stamps = (x, z, the way back this frame x, z), (radius, depth, -, -)
    // pairs; from grass_trail_update, before the world is drawn.
    void post_fx_tracks(VkCommandBuffer cmd, const std::vector<glm::vec4>& stamps, glm::vec3 eye);
    void pfx_create_passes();
    void pfx_create_targets();
    void pfx_destroy_targets();
    void pfx_write_sets();
    void init_taau();
    void destroy_taau();
    void recreate_taau_targets();
    void rewrite_compose_for_taau();

    // (the state of this is private to its own files: vk_engine/state/fsr2.h)
    struct Fsr2State;
    Fsr2State* fsr2_ = nullptr;
    void init_fsr2();
    void destroy_fsr2();
    void recreate_fsr2_context();
    void dispatch_fsr2(VkCommandBuffer cmd);
    void rewrite_compose_for_fsr2();

    // (the state of this is private to its own files: vk_engine/state/fsr3.h)
    struct Fsr3State;
    Fsr3State* fsr3_ = nullptr;
    void init_fsr3();
    void destroy_fsr3();
    void recreate_fsr3_context();
    void dispatch_fsr3(VkCommandBuffer cmd);
    void rewrite_compose_for_fsr3();

    void init_fsr3_fg();
    void destroy_fsr3_fg();
    bool dispatch_fsr3_fg_prepare(VkCommandBuffer cmd);     // (every frame while frame generation runs through the swapchain proxy: fsr3.cpp)
    void fsr3_fg_generation_off();                          // (before either FG context or proxy goes: fsr3.cpp)
    void fsr3_fg_ratio_tick();                              // (after each present: the presented / rendered log line)
    float fg_present_ratio_ = 0.0f;                         // FSR 3: presented / rendered, last measured

    void capture_hudless_snapshot(VkCommandBuffer cmd, uint32_t swapchain_idx);
    void update_fsr3_fg_per_frame_config();
    // FSR 3 generation off / on by the scene's GPU cost (frame.cpp "THE LOW-FRAME-RATE SWITCH"):
    // the running average of gpu_timers_.scene_ms; fg_runtime_disabled_ is the switch.
    float fg_dt_avg_ms_         = 16.6f;
    bool  fg_runtime_disabled_  = false;
    void init_fsr3_swapchain();
    void destroy_fsr3_swapchain();
    // Wrappers that route to SDK fns when the proxy is active.
    VkResult acquire_next_image(uint64_t timeout, VkSemaphore sem, VkFence fence,
                                uint32_t* out_image_index);
    VkResult queue_present_image(uint32_t image_index, VkSemaphore wait_sem);
    // An acquire waits at most this long (a locked screen or a display that is off can hold it for
    // good); VK_TIMEOUT / VK_NOT_READY from acquire or present: the frame is skipped (swapchain_busy
    // says so in the log, at most every few seconds). fsr3.cpp.
    static constexpr uint64_t kAcquireTimeoutNs = 500ull * 1000ull * 1000ull;
    bool swapchain_busy(VkResult r, const char* where);

    // --- ReSTIR GI session 2 — reservoir SSBO foundation ---
    // Two ping-pong storage buffers sized at render_extent_.w * h *
    // sizeof(Reservoir) (48 B per pixel std430). Bound on scene_desc at
    // bindings 15 (read prev) and 16 (write cur). Slot index toggles
    // each frame; on swapchain resize both buffers are recreated.
    // cube.frag writes a 1-sample reservoir per fragment in session 2;
    // session 3 adds the temporal read + WRS combine.
    VkBuffer      reservoir_buf_[2]   { VK_NULL_HANDLE, VK_NULL_HANDLE };
    VmaAllocation reservoir_alloc_[2] { nullptr, nullptr };
    int           reservoir_write_slot_ = 0;
    void init_restir();
    void destroy_restir();
    void recreate_restir_buffers();

    // Auto-exposure: luminance reduction compute (shaders/exposure.comp)
    // writing an adapted log-luminance SSBO that compose binding 4 reads.
    VkBuffer               exposure_buf_ = VK_NULL_HANDLE;
    VmaAllocation          exposure_alloc_ = nullptr;
    VkDescriptorSetLayout  exposure_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool       exposure_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet        exposure_sets_[kHistorySlots]{ VK_NULL_HANDLE, VK_NULL_HANDLE };
    VkPipelineLayout       exposure_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline             exposure_pipeline_ = VK_NULL_HANDLE;
    double                 exposure_last_t_ = 0.0;
    // World-space radiance cache (radiance_cache.cpp, rc_resolve.comp).
    static constexpr uint32_t kRadianceCacheEntries = 1u << 20;
    VkBuffer               rc_buf_[3]{};      // keys, acc, res
    VmaAllocation          rc_alloc_[3]{};
    VkDescriptorSetLayout  rc_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool       rc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet        rc_set_ = VK_NULL_HANDLE;
    VkPipelineLayout       rc_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline             rc_pipeline_ = VK_NULL_HANDLE;
    // Physical atmosphere (Hillaire 2020): transmittance, multi-scatter and
    // sky-view LUTs + aerial-perspective froxel volume (atmosphere.cpp).
    // All images live in GENERAL (storage in atmosphere.comp, sampled in compose).
    struct AtmoImage { VkImage image = VK_NULL_HANDLE; VmaAllocation alloc = nullptr; VkImageView view = VK_NULL_HANDLE; };
    // (the state of this is private to its own files: vk_engine/state/atmosphere.h)
    struct AtmosphereState;
    AtmosphereState* atmo_ = nullptr;
    void init_cloud_shadow_map();
    void destroy_cloud_shadow_map();
    glm::vec3              last_sun_rgb_{1.0f}, last_sky_rgb_{0.5f, 0.7f, 1.0f};
    // (the state of this is private to its own files: vk_engine/state/streamline.h)
    struct StreamlineState;
    StreamlineState* sl_ = nullptr;
    bool                   dlssg_loaded_ = false;       // sl.dlss_g loaded + supported (start-up choice)
    bool                   reflex_ok_ = false;
    bool                   pcl_ok_ = false;
    bool                   dlssg_mode_on_ = false;      // last mode sent to slDLSSGSetOptions
    int                    dlssg_frames_sent_ = -1;
    uint32_t               dlssg_max_frames_ = 1;       // DLSSGState::numFramesToGenerateMax
    bool                   dlssg_tagged_this_frame_ = false;
    float                  dlssg_present_ratio_ = 0.0f; // presented / rendered (from DLSSGState)
    // (the state of this is private to its own files: vk_engine/state/dlss.h)
    struct DlssState;
    DlssState* dlss_ = nullptr;
    // (the state of this is private to its own files: vk_engine/state/rr_guides.h)
    struct RrGuideState;
    RrGuideState* rr_ = nullptr;
    VkShaderModule         sky_fill_frag_module_ = VK_NULL_HANDLE;   // compose.frag -DSKY_FILL
    VkPipeline             sky_fill_pipeline_ = VK_NULL_HANDLE;
    VkShaderModule         clouds_over_frag_module_ = VK_NULL_HANDLE; // compose.frag -DCLOUDS_OVER
    VkPipeline             clouds_over_pipeline_ = VK_NULL_HANDLE;
    bool                   sky_filled_this_frame_ = false;   // the sky-fill pass ran: the scene colour holds the real sky

    // --- Bloom mip chain (Karis-style downsample + tent upsample) ---
    static constexpr int kBloomMips = 5;
    // (the state of this is private to its own files: vk_engine/state/bloom.h)
    struct BloomState;
    BloomState* bloom_ = nullptr;



    glm::mat4 prev_view_proj_{ 1.0f };
    glm::mat4 last_view_proj_{ 1.0f };
    // Cached glm::inverse(last_view_proj_) — recomputed once per frame
    // when last_view_proj_ is updated and reused by TAA + compose +
    // viewmodel paths. Was being inverted 3-4× per frame on the CPU
    // (~150 cycles each).
    glm::mat4 last_inv_view_proj_{ 1.0f };
    bool      prev_view_proj_valid_ = false;
    // Previous frame's jitter (NDC-half-extent units, same convention
    // as FrameView::jitter). Used to compute (cur_jitter − prev_jitter)
    // in the shader so motion vec output excludes the per-frame jitter
    // pattern — FSR3 expects geometric motion only and was reading the
    // jitter delta as real motion → edge wobble.
    glm::vec2 prev_jitter_ = glm::vec2(0.0f);
    int       history_write_slot_ = 0;  // toggles each frame

    // --- GPU stage timing (per-frame timestamp queries) ---
    enum GpuStage {
        kStageTlas = 0,
        kStageScene = 1,
        kStageTaa = 2,
        kStageBlitUi = 3,
        kStageCount = 4,
    };
    static constexpr int kQueriesPerFrame = kStageCount * 2;
    VkQueryPool gpu_query_pool_ = VK_NULL_HANDLE;
    float       gpu_timestamp_period_ns_ = 1.0f;  // ns per tick from device limits
    uint64_t    gpu_query_recorded_mask_ = 0;     // bit i set if frame slot i has data
    struct GpuTimers {
        float tlas_ms = 0.0f;
        float scene_ms = 0.0f;
        float taa_ms = 0.0f;
        float blit_ui_ms = 0.0f;
    } gpu_timers_;
    float gpu_log_timer_ = 0.0f;

    // --- Per-pass GPU profiler ---
    // prof_mark(cmd, "name") writes a timestamp; the time between mark
    // i-1 and mark i is attributed to "name". Results are EMA-smoothed
    // per name and logged once a second alongside the frame total.
    static constexpr uint32_t kProfMaxMarks = 96;   // (48, then 64 were all in use: a pass whose name came after the last free one went unmeasured)
    VkQueryPool prof_pool_ = VK_NULL_HANDLE;
    const char* prof_names_[2][kProfMaxMarks] = {};
    uint32_t    prof_count_[2] = {0, 0};
    bool        prof_valid_[2] = {false, false};
    uint32_t    prof_slot_ = 0;
    struct ProfEntry { const char* name; float ms; };
    ProfEntry   prof_ema_[kProfMaxMarks] = {};
    uint32_t    prof_ema_count_ = 0;
    void prof_begin_frame(VkCommandBuffer cmd, uint32_t slot);
    void prof_mark(VkCommandBuffer cmd, const char* name);
    void prof_read_slot(uint32_t slot);
    void prof_log();

    // Live tuning state. The RtSettings / GameSettings struct definitions
    // were extracted to engine/vk_engine/settings_types.h to shrink this
    // header. rt_ = graphics/render knobs, game_ = gameplay knobs.
    RtSettings   rt_;
    GameSettings game_;

    GameSettings game_last_saved_{};
    GameSettings game_prev_frame_{};

    // Auto-save state.
    //   rt_last_saved_  = snapshot of rt_ at last successful save_settings().
    //   rt_prev_frame_  = snapshot of rt_ at last frame's auto-save check.
    // The debounce uses rt_prev_frame_ to detect "user is *currently* dragging
    // a slider" (timer reset), and rt_last_saved_ to detect "needs to be
    // flushed" (timer counts up). Keeping both stops the timer from resetting
    // forever just because the live struct still differs from the saved one.
    RtSettings rt_last_saved_{};
    RtSettings simple_saved_rt_{};      // the settings as they were when "simplest shading" was switched on
    RtSettings rt_prev_frame_{};
    float      settings_dirty_timer_ = 0.0f;

    // ---- Voxel buildings (Session A) ----
    // (the state of this is private to its own files: vk_engine/state/voxel.h)
    struct VoxelState;
    VoxelState* voxel_ = nullptr;
    // Carve at world `center`/`radius`: clears voxels and flushes ONLY the
    // touched bricks to the GPU atlas (the hole appears instantly, cheap).
    // The expensive structural-collapse + collision rebuild are NOT done
    // here — they're deferred + debounced via process_voxel_updates so a
    // burst of impacts doesn't stall the frame. Returns voxels removed.
    // Carve a sphere out of voxel shape `shape_idx`. shape 0 = main static
    // tower; >0 = a falling chunk (the carve point is in world space and is
    // transformed into the chunk's local frame using its current Jolt body
    // pose). Returns number of voxels removed. Marks the shape dirty so the
    // next process_voxel_updates tick re-runs the collapse on JUST that
    // shape (chunks can split into smaller pieces when shot).
    int  apply_voxel_carve(int shape_idx, glm::vec3 world_center, float radius);
    // Once-per-frame: if a carve happened, run the debounced heavy work
    // (collapse → debris → collision rebuild) at most ~5×/sec, off the
    // bullet-impact hot path. dt in seconds.
    void process_voxel_updates(float dt);
    void rebuild_voxel_collision();
    // Flush a single brick slot's payload to the host-mapped GPU atlas.
    void  flush_voxel_brick_(uint32_t slot);
    // Batched flush: memcpy each slot's brick + a single vmaFlushAllocation
    // across the [min,max] range. Saves ~200 driver calls per large carve.
    void  flush_voxel_bricks_batched_(const std::vector<uint32_t>& slots);

    // ---- Multi-shape chunk support (Session E) ----
    // Active falling voxel chunks. Each is a new VoxelShape in voxel_world_
    // driven by its own Jolt dynamic body. Rendered with voxel.frag via a
    // per-shape model matrix (rotation + translation).
    struct VoxelChunk {
        int      shape_index;     // index into voxel_world_->shapes()
        uint32_t body_id;         // vibe Jolt id
        uint32_t jolt_handle;     // cached BodyHandle
        float    ttl;             // seconds remaining before forced despawn
        float    age = 0.0f;      // seconds since spawn — gates sleep-cull
    };
    // Push fresh chunks (their bricks + directory) to the GPU, sized once at
    // init for thousands of bricks so growth is lock-free memcpys.
    void upload_voxel_growth_();

    bool initialized_ = false;
    // Set when run() catches a DEVICE_LOST-class exception. shutdown() skips
    // vkDeviceWaitIdle in that case — waiting on a hung device just hangs the
    // shutdown thread and adds 2-3s to process exit.
    bool device_lost_ = false;
    // VK_EXT_device_fault — when supported, on a device-lost we ask the
    // driver for the faulting GPU address(es) + vendor fault info and
    // log it, so an otherwise-unreproducible intermittent device-lost
    // leaves hard diagnostic data from the actual occurrence.
    bool device_fault_supported_ = false;
    // GPU vendor, detected before Streamline / the real instance (a throw-
    // away Vulkan instance). Drives the upscaler / frame-generation choice:
    // NVIDIA -> DLSS (+RR, DLSS-G, Reflex), everything else -> FSR 3.1
    // (+ FSR frame generation, AMD Anti-Lag 2 where the driver has it).
    // VIBE_FORCE_VENDOR=amd|nvidia|intel overrides (testing).
    enum class GpuVendor { Unknown, Nvidia, Amd, Intel, Other };
    GpuVendor gpu_vendor_ = GpuVendor::Unknown;
    std::string gpu_name_;
    void detect_gpu_vendor();
    void apply_vendor_upscaler_defaults();   // after load_settings (upscaler_auto)
    // AMD Anti-Lag 2 (VK_AMD_anti_lag).
    bool anti_lag_supported_ = false;
    PFN_vkAntiLagUpdateAMD anti_lag_fn_ = nullptr;
    void anti_lag_mark(bool present_stage);
    void dump_device_fault();
public:
    void dump_device_fault_public() { dump_device_fault(); }   // main.cpp: after a failed init
private:
    // Most-recent TLAS instance count from rebuild_tlas. Surfaced in the
    // per-second telemetry log so we can correlate device-lost events with
    // RT scene size.
    uint32_t last_tlas_n_ = 0;
    bool resize_requested_ = false;
    // Render targets are only rebuilt at the start of a frame (run loop), never in the middle of
    // one: a change made from the menu rebuilt them between the frame's "ensure" step and its
    // drawing, and the frame then read G-buffer views that no longer existed (device lost,
    // 2026-11-23: three crashes on changing the render scale or the quality level in the menu).
    bool in_frame_ = false;
    bool tr_lowres_recreate_pending_ = false;

    RunOptions opts_{};
    bool screenshot_taken_ = false;
    // F12 in-game capture: input handler stores a generated path here,
    // the next render frame writes a PPM to it and clears.
    bool hide_ui_this_frame_ = false;
    bool pending_shot_ui_ = false;          // the queued picture (pending_screenshot_path_) keeps the HUD (the talk's pictures)
    std::string pending_screenshot_path_;
    int  ingame_screenshot_counter_ = 0;
};

} // namespace vibe
