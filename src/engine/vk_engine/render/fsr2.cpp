// FSR2 integration — calls AMD's vendored FidelityFX-FSR2 SDK (MIT,
// see external/FidelityFX-FSR2/LICENSE.txt) via its documented public
// API. No port, no clean-room reimplementation; the actual upscaling
// is done by AMD's shipped compute shaders inside the SDK.
//
// Phase 3 = context lifecycle (init/destroy/recreate)
// Phase 4 = per-frame dispatch + HR output image, compose toggle.
//
// All FSR2 calls are gated on VIBE_HAVE_FSR2 so the engine still
// builds if the submodule wasn't initialized.

#include "engine/vk_pipelines.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/fsr2.h"
#include "engine/vk_engine/state/compose.h"
#include "engine/vk_engine/state/fsr3.h"
#include "engine/upscale_inputs.h"

#include <algorithm>

#ifdef VIBE_HAVE_FSR2
  #include "ffx_fsr2.h"
  #include "vk/ffx_fsr2_vk.h"
  #include <cstdlib>
#endif

namespace vibe {

#ifdef VIBE_HAVE_FSR2
namespace {
// Allocate the HR storage image FSR2 writes its upscaled output into.
// Lives for the lifetime of the FSR2 context — recreated on swapchain
// resize via recreate_fsr2_context.
bool allocate_fsr2_output(VmaAllocator allocator, VkDevice device,
                          VkExtent2D extent, VkFormat format,
                          VkImage& out_img, VmaAllocation& out_alloc,
                          VkImageView& out_view) {
    VkImageCreateInfo ici{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format    = format;
    ici.extent    = { extent.width, extent.height, 1 };
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling  = VK_IMAGE_TILING_OPTIMAL;
    // STORAGE: FSR2 writes via compute shader. SAMPLED: compose reads it.
    // TRANSFER_DST so we can clear it on first frame (helps spot dispatch
    // failures — black instead of garbage).
    ici.usage = VK_IMAGE_USAGE_STORAGE_BIT
              | VK_IMAGE_USAGE_SAMPLED_BIT
              | VK_IMAGE_USAGE_TRANSFER_DST_BIT
              | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;   // (the lenses are drawn into it: glass.cpp glass_draw_lenses_hr)
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    if (vmaCreateImage(allocator, &ici, &aci, &out_img, &out_alloc, nullptr) != VK_SUCCESS)
        return false;

    VkImageViewCreateInfo vci{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vci.image = out_img;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format   = format;
    vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    if (vkCreateImageView(device, &vci, nullptr, &out_view) != VK_SUCCESS) {
        vmaDestroyImage(allocator, out_img, out_alloc);
        out_img = VK_NULL_HANDLE; out_alloc = nullptr;
        return false;
    }
    return true;
}
} // namespace
#endif

upscale_inputs::V2 fsr_motion_scale_now(float rw, float rh);      // (fsr3.cpp)

void VulkanEngine::init_fsr2() {
#ifdef VIBE_HAVE_FSR2
    // Need the swapchain (= displaySize) before context creation. Using
    // displaySize as the worst-case render size lets the context handle
    // any render_scale ≤ 1.0 without recreate per scale change.
    if (fsr2_->context_valid || swapchain_extent_.width == 0) return;

    fsr2_->scratch_size = ffxFsr2GetScratchMemorySizeVK(physical_device_);
    fsr2_->scratch = std::malloc(fsr2_->scratch_size);
    if (!fsr2_->scratch) {
        log::warnf("[fsr2] scratch malloc failed (%zu bytes)", fsr2_->scratch_size);
        return;
    }

    FfxFsr2ContextDescription desc{};
    desc.flags = FFX_FSR2_ENABLE_AUTO_EXPOSURE
               | FFX_FSR2_ENABLE_HIGH_DYNAMIC_RANGE
               | FFX_FSR2_ENABLE_DEBUG_CHECKING
               | (vkpipe::kSceneDepthReversed ? FFX_FSR2_ENABLE_DEPTH_INVERTED : 0);       // (shaders/depth_conv.glsl)
    desc.maxRenderSize.width  = swapchain_extent_.width;
    desc.maxRenderSize.height = swapchain_extent_.height;
    desc.displaySize.width    = swapchain_extent_.width;
    desc.displaySize.height   = swapchain_extent_.height;
    desc.device = ffxGetDeviceVK(device_);

    FfxErrorCode rc = ffxFsr2GetInterfaceVK(
        &desc.callbacks, fsr2_->scratch, fsr2_->scratch_size,
        physical_device_, vkGetDeviceProcAddr);
    if (rc != FFX_OK) {
        log::warnf("[fsr2] ffxFsr2GetInterfaceVK failed: %d", int(rc));
        std::free(fsr2_->scratch);
        fsr2_->scratch = nullptr;
        return;
    }

    auto* ctx = static_cast<FfxFsr2Context*>(std::calloc(1, sizeof(FfxFsr2Context)));
    rc = ffxFsr2ContextCreate(ctx, &desc);
    if (rc != FFX_OK) {
        log::warnf("[fsr2] ffxFsr2ContextCreate failed: %d", int(rc));
        std::free(ctx);
        std::free(fsr2_->scratch);
        fsr2_->scratch = nullptr;
        return;
    }

    if (!allocate_fsr2_output(allocator_, device_, swapchain_extent_,
                              fsr2_->output_format,
                              fsr2_->output_image, fsr2_->output_alloc,
                              fsr2_->output_view)) {
        log::warnf("[fsr2] output image alloc failed");
        ffxFsr2ContextDestroy(ctx);
        std::free(ctx);
        std::free(fsr2_->scratch);
        fsr2_->scratch = nullptr;
        return;
    }

    fsr2_->context = ctx;
    fsr2_->context_valid = true;
    fsr2_->reset_history = true;
    log::infof("[fsr2] context created at displaySize=%ux%u (max render=%ux%u, scratch=%zuKB)",
               swapchain_extent_.width, swapchain_extent_.height,
               desc.maxRenderSize.width, desc.maxRenderSize.height,
               fsr2_->scratch_size / 1024);
#endif
}

void VulkanEngine::destroy_fsr2() {
#ifdef VIBE_HAVE_FSR2
    if (fsr2_->context_valid && fsr2_->context) {
        // Defensive wait — recreate_fsr2_context can fire mid-session
        // when the user changes render scale; engine shutdown already
        // wait-idles. ffxFsr2ContextDestroy frees the SDK's Vulkan objects.
        if (device_) vkDeviceWaitIdle(device_);
        ffxFsr2ContextDestroy(static_cast<FfxFsr2Context*>(fsr2_->context));
        std::free(fsr2_->context);
        fsr2_->context = nullptr;
    }
    fsr2_->context_valid = false;
    if (fsr2_->output_view)  { vkDestroyImageView(device_, fsr2_->output_view, nullptr); fsr2_->output_view = VK_NULL_HANDLE; }
    if (fsr2_->output_image) { vmaDestroyImage(allocator_, fsr2_->output_image, fsr2_->output_alloc); fsr2_->output_image = VK_NULL_HANDLE; fsr2_->output_alloc = nullptr; }
    if (fsr2_->scratch) {
        std::free(fsr2_->scratch);
        fsr2_->scratch = nullptr;
        fsr2_->scratch_size = 0;
    }
#endif
}

void VulkanEngine::recreate_fsr2_context() {
#ifdef VIBE_HAVE_FSR2
    // FSR2 bakes maxRenderSize/displaySize and the output image dims
    // into its allocations, so any swapchain change requires a full
    // recreate. compose_->uses_fsr2 stays true if the toggle is on; the
    // post-pass rewires bindings on the next frame via rewrite_compose_for_fsr2.
    destroy_fsr2();
    init_fsr2();
    // Force a compose rebind on the new view next frame.
    compose_->uses_fsr2 = false;
#endif
}

void VulkanEngine::dispatch_fsr2(VkCommandBuffer cmd) {
#ifdef VIBE_HAVE_FSR2
    if (!fsr2_->context_valid || !fsr2_->output_image) return;

    // Pre-dispatch: output → GENERAL so FSR2's compute writes succeed.
    // FSR2 docs say declared resource state == current Vulkan layout; for
    // FFX_RESOURCE_STATE_UNORDERED_ACCESS the backend assumes GENERAL.
    vkinit::transition_image(cmd, fsr2_->output_image,
                             VK_IMAGE_LAYOUT_UNDEFINED,
                             VK_IMAGE_LAYOUT_GENERAL);

    auto* ctx = static_cast<FfxFsr2Context*>(fsr2_->context);

    FfxFsr2DispatchDescription d{};
    d.commandList = ffxGetCommandListVK(cmd);

    // Inputs are at render_extent_ and currently in SHADER_READ_ONLY
    // (kPostWorld batch transition just happened in the post pass).
    d.color = ffxGetTextureResourceVK(ctx,
        scene_color_image_, scene_color_view_,
        render_extent_.width, render_extent_.height,
        scene_color_format_, L"vibe_scene_color",
        FFX_RESOURCE_STATE_COMPUTE_READ);
    d.depth = ffxGetTextureResourceVK(ctx,
        depth_image_, depth_view_,
        render_extent_.width, render_extent_.height,
        depth_format_, L"vibe_depth",
        FFX_RESOURCE_STATE_COMPUTE_READ);
    d.motionVectors = ffxGetTextureResourceVK(ctx,
        motion_vec_image_, motion_vec_view_,
        render_extent_.width, render_extent_.height,
        motion_vec_format_, L"vibe_motion",
        FFX_RESOURCE_STATE_COMPUTE_READ);
    d.output = ffxGetTextureResourceVK(ctx,
        fsr2_->output_image, fsr2_->output_view,
        swapchain_extent_.width, swapchain_extent_.height,
        fsr2_->output_format, L"vibe_fsr2_out",
        FFX_RESOURCE_STATE_UNORDERED_ACCESS);

    {   // (one place for every upscaler's conventions: engine/upscale_inputs.h. Until 2026-12-06 this path had
        //  the sub-pixel offset with the wrong sign - it never settled - and the motion the wrong way round.)
        const float rw = static_cast<float>(render_extent_.width), rh = static_cast<float>(render_extent_.height);
        const upscale_inputs::V2 jp = upscale_inputs::jitter_pixels(current_frame_view_.jitter.x, current_frame_view_.jitter.y, rw, rh);
        d.jitterOffset.x = jp.x; d.jitterOffset.y = jp.y;
        const upscale_inputs::V2 ms = fsr_motion_scale_now(rw, rh);
        d.motionVectorScale.x = ms.x; d.motionVectorScale.y = ms.y;
    }
    d.renderSize.width    = render_extent_.width;
    d.renderSize.height   = render_extent_.height;

    // No sharpening here: compose.frag sharpens the upscaler's output on every path, by the same slider.
    // (It was on in both: the FSR 2 picture was sharpened twice.)
    d.enableSharpening = false;
    d.sharpness        = 0.0f;
    d.frameTimeDelta   = std::max(0.1f, last_frame_dt_ * 1000.0f);
    d.preExposure      = 1.0f;   // AUTO_EXPOSURE is enabled in context flags
    {   // (a camera cut - travel, respawn, another chart: the history starts again)
        static glm::vec3 last_eye(0.0f);
        const glm::vec3 e = current_frame_view_.eye_pos, de = e - last_eye;
        if (upscale_inputs::camera_cut(prev_view_proj_valid_, de.x, de.y, de.z, last_frame_dt_, e.y)) fsr2_->reset_history = true;
        last_eye = e;
    }
    d.reset            = fsr2_->reset_history;
    fsr2_->reset_history = false;

    // Camera params — must match the projection compute_frame_view used.
    // 80° vertical FOV, 0.05/1500 near/far (see world.cpp).
    d.cameraNear              = 0.05f;
    d.cameraFar               = view_far_;
    d.cameraFovAngleVertical  = glm::radians(view_fov_deg_);
    d.viewSpaceToMetersFactor = 1.0f;

    FfxErrorCode rc = ffxFsr2ContextDispatch(ctx, &d);
    if (rc != FFX_OK) {
        log::warnf("[fsr2] dispatch failed: %d", int(rc));
    }

    // Post-dispatch: FSR2 leaves the output in UNORDERED_ACCESS (= GENERAL).
    // Compose samples it via combined-image-sampler, so transition to
    // SHADER_READ_ONLY for the upcoming bloom + compose passes.
    vkinit::transition_image(cmd, fsr2_->output_image,
                             VK_IMAGE_LAYOUT_GENERAL,
                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
#else
    (void)cmd;
#endif
}

// Compose-source toggle: when fsr2 turns on/off (or after the context
// is recreated by a swapchain resize), point compose's history sampler
// at fsr2_->output_view vs the TAA history. wait_idle is only paid on
// the actual switch, not every frame.
void VulkanEngine::rewrite_compose_for_fsr2() {
#ifdef VIBE_HAVE_FSR2
    // Must equal rewrite_compose_image_bindings()' use_fsr2 exactly, or the
    // two disagree and this rebinds (with a device wait) every frame.
    const bool use_fsr3  = rt_.fsr2_enabled && rt_.fsr_backend == 1 &&
                           fsr3_->output_view != VK_NULL_HANDLE;
    const bool want_fsr2 = !use_fsr3 && rt_.fsr2_enabled && !dlss_active() &&
                           fsr2_->output_view != VK_NULL_HANDLE;   // also the DLSS-unavailable fallback
    if (want_fsr2 == compose_->uses_fsr2) return;
    if (device_) vkDeviceWaitIdle(device_);
    rewrite_compose_image_bindings();
    log::infof("compose source switched to %s", want_fsr2 ? "FSR2" : "TAA/TAAU");
#endif
}

} // namespace vibe
