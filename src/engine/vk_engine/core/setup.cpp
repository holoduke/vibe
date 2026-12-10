// Vulkan device + swapchain + depth + per-frame command/sync state + GPU
// timestamp queries + readback buffer, plus the recreate_swapchain() path
// that handles window resizes. The pipeline and render-target creation that
// used to live here moved to pipelines_setup.cpp.

#include "engine/vk_engine/internal.h"
#include "engine/crash_handler.h"
#include "engine/vk_engine/state/streamline.h"
#include "engine/vk_engine/state/plants_first_gpu.h"
#include "engine/vk_engine/state/bloom.h"
#include "engine/vk_engine/state/svgf.h"
#include "engine/vk_engine/state/taau.h"
#include "engine/vk_engine/state/clouds.h"
#include "engine/vk_engine/state/terrain_raymarch.h"
#include "engine/vk_engine/state/taa.h"
#include "engine/vk_engine/state/fsr3.h"
#include "engine/vk_engine/state/dlss.h"
#include "engine/vk_pipelines.h"
#include "engine/upscale_plan.h"
#include "engine/window.h"

#include <chrono>
#include <thread>
#include <VkBootstrap.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "engine/vk_engine/prim_stats.h"     // (VIBE_LOG_PRIMS: triangles by kind)

plants_first::StopDepth& plants_first::stop_depth() { static StopDepth s; return s; }

namespace vibe {
void vram_track_functions(VmaVulkanFunctions& f);   // (mem_log.cpp)

void VulkanEngine::detect_gpu_vendor() {
    // Throw-away instance through the plain loader: which GPU will we get?
    // Prefers a discrete GPU, like vk-bootstrap's selector.
    VkApplicationInfo ai{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
    ai.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ici.pApplicationInfo = &ai;
    VkInstance inst = VK_NULL_HANDLE;
    uint32_t vendor = 0;
    if (vkCreateInstance(&ici, nullptr, &inst) == VK_SUCCESS) {
        uint32_t n = 0;
        vkEnumeratePhysicalDevices(inst, &n, nullptr);
        std::vector<VkPhysicalDevice> devs(n);
        vkEnumeratePhysicalDevices(inst, &n, devs.data());
        int best = -1;
        for (uint32_t i = 0; i < n; ++i) {
            VkPhysicalDeviceProperties p{};
            vkGetPhysicalDeviceProperties(devs[i], &p);
            const int score = (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1) *
                              (p.apiVersion >= VK_API_VERSION_1_3 ? 1 : 0);
            if (score > best) { best = score; vendor = p.vendorID; gpu_name_ = p.deviceName; }
        }
        vkDestroyInstance(inst, nullptr);
    }
    gpu_vendor_ = vendor == 0x10DE ? GpuVendor::Nvidia : vendor == 0x1002 ? GpuVendor::Amd
                : vendor == 0x8086 ? GpuVendor::Intel : vendor ? GpuVendor::Other : GpuVendor::Unknown;
    if (const char* e = std::getenv("VIBE_FORCE_VENDOR")) {
        const std::string v = e;
        gpu_vendor_ = v == "amd" ? GpuVendor::Amd : v == "nvidia" ? GpuVendor::Nvidia
                    : v == "intel" ? GpuVendor::Intel : gpu_vendor_;
        log::warnf("[gpu] vendor forced to '%s' (VIBE_FORCE_VENDOR)", e);
    }
    static const char* kNames[] = { "unknown", "NVIDIA", "AMD", "Intel", "other" };
    log::infof("[gpu] %s (vendor %s, 0x%04x)", gpu_name_.c_str(), kNames[int(gpu_vendor_)], vendor);
}

void VulkanEngine::init_vulkan() {
    detect_gpu_vendor();
    // Streamline must be initialised before the VkInstance (manual hooking).
    // NVIDIA only: DLSS / Reflex / DLSS-G need an NVIDIA GPU, and on other
    // vendors its instance / device / swapchain proxies only add risk.
    if (gpu_vendor_ == GpuVendor::Nvidia || gpu_vendor_ == GpuVendor::Unknown) sl_init_early();
    else log::info("[gpu] non-NVIDIA GPU: Streamline (DLSS) skipped - FSR 3.1 path");
    // With Streamline, vk-bootstrap goes through SL's vkGetInstanceProcAddr
    // proxy: SL adds its extensions / features / queues itself and sees the
    // swapchain.
    // Vulkan 1.4 when the loader and the GPU's driver have it; 1.3 is the least the game runs on, and it
    // runs the same on it: nothing of 1.4 is required (the owner's second machine and older drivers).
    // VIBE_VK_13=1: ask for 1.3, as a machine without 1.4 does.
    uint32_t loader_ver = VK_API_VERSION_1_0;
    vkEnumerateInstanceVersion(&loader_ver);
    const bool want14 = std::getenv("VIBE_VK_13") == nullptr && loader_ver >= VK_API_VERSION_1_4;
    vkb::InstanceBuilder builder = sl_->gipa ? vkb::InstanceBuilder(sl_->gipa) : vkb::InstanceBuilder();
    auto& b = builder.set_app_name("Vibe")
                  .request_validation_layers(vk_validation_enabled())
                  .require_api_version(1, want14 ? 4 : 3, 0)
                  .enable_extension("VK_EXT_swapchain_colorspace")
                  .set_debug_callback(&debug_callback)
                  .set_debug_messenger_severity(
                      VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                      VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
                  .set_debug_messenger_type(
                      VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                      VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                      VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT);
    if (vk_validation_enabled()) {
        // Synchronization validation: catches the kind of cross-queue / image-
        // layout / barrier race that produces VK_ERROR_DEVICE_LOST in
        // production. Best-practices flags driver hints. GPU-assisted
        // validation injects checks for shader-side OOB / NaN producers.
        b.add_validation_feature_enable(VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT);
        b.add_validation_feature_enable(VK_VALIDATION_FEATURE_ENABLE_BEST_PRACTICES_EXT);
        b.add_validation_feature_enable(VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT);
        log::info("vk validation features: SYNC + BEST_PRACTICES + GPU_ASSISTED");
    }
    auto inst_ret = b.build();
    if (!inst_ret) throw std::runtime_error("vkb::InstanceBuilder: " +
                                            inst_ret.error().message());
    auto vkb_inst = inst_ret.value();
    instance_ = vkb_inst.instance;
    debug_messenger_ = vkb_inst.debug_messenger;
    log::infof("vk instance created (validation=%s)", vk_validation_enabled() ? "on" : "off");

    // Through Streamline's proxy when it is up: DLSS Frame Generation maps
    // the swapchain's surface back to the window (its vkCreateSwapchainKHR
    // hook fails with "Could not find a window" for a GLFW-made surface).
    surface_ = VK_NULL_HANDLE;
#ifdef _WIN32
    if (sl_->gipa && window_->native_handle()) {
        auto create_fn = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(
            sl_->gipa(instance_, "vkCreateWin32SurfaceKHR"));
        if (create_fn) {
            VkWin32SurfaceCreateInfoKHR sci{};
            sci.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
            sci.hinstance = GetModuleHandleW(nullptr);
            sci.hwnd = static_cast<HWND>(window_->native_handle());
            if (create_fn(instance_, &sci, nullptr, &surface_) != VK_SUCCESS) surface_ = VK_NULL_HANDLE;
        }
    }
#endif
    if (!surface_)
        surface_ = reinterpret_cast<VkSurfaceKHR>(
            window_->create_surface(reinterpret_cast<VkInstance_T*>(instance_)));

    VkPhysicalDeviceVulkan13Features f13{};
    f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    f13.dynamicRendering = VK_TRUE;
    f13.synchronization2 = VK_TRUE;
    f13.shaderDemoteToHelperInvocation = VK_TRUE;   // GLSL demote (alpha-tested shaders)
    f13.privateData = VK_TRUE;   // Streamline (DLSS) private data slots

    VkPhysicalDeviceVulkan12Features f12{};
    f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    f12.bufferDeviceAddress = VK_TRUE;
    f12.drawIndirectCount = VK_TRUE;   // cluster LOD: one indirect draw with a GPU-written count
    f12.descriptorIndexing = VK_TRUE;
    f12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;   // deferred_lighting.frag: nonuniformEXT into a sampler array
    f12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;   // texture streaming: a slot's image is swapped while frames are in flight (tex_stream_gpu.cpp)
    f12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
    f12.shaderFloat16 = VK_TRUE;   // some shaders declare Float16
    f12.timelineSemaphore = VK_TRUE;   // frames in flight: gfx -> next TLAS build
    f12.shaderBufferInt64Atomics = VK_TRUE;   // screen-space displacement: 64-bit atomic max (ssdm_raster.comp)

    VkPhysicalDeviceAccelerationStructureFeaturesKHR as_features{};
    as_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    as_features.accelerationStructure = VK_TRUE;

    VkPhysicalDeviceRayQueryFeaturesKHR rq_features{};
    rq_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    rq_features.rayQuery = VK_TRUE;

    // Base (Vulkan 1.0) features. tessellationShader is required for the
    // near-terrain GPU tessellation pipeline (distance-adaptive subdivision
    // + displacement). Nothing else in the base feature set is requested
    // today, so this is purely additive.
    VkPhysicalDeviceFeatures base_feats{};
    base_feats.tessellationShader = VK_TRUE;
    // Anisotropic filtering — the shared albedo/normal sampler enables it
    // so the big near-horizontal terrain ground plane stays sharp at
    // grazing angles instead of mip-blurring along the view direction.
    base_feats.samplerAnisotropy = VK_TRUE;
    // Wireframe debug view (terrain mesh / tessellation density).
    base_feats.fillModeNonSolid = VK_TRUE;
    // Water + raymarched grass blend colour attachment 0 only (motion /
    // G-buffer stay opaque) — mixed blend states need independentBlend
    // (validation VUID-...-pAttachments-00605 without it).
    base_feats.independentBlend = VK_TRUE;
    // GPU-driven vegetation: one vkCmdDrawIndexedIndirect over many LOD
    // buckets, each with its own firstInstance (visible-list offset).
    base_feats.multiDrawIndirect = VK_TRUE;
    base_feats.drawIndirectFirstInstance = VK_TRUE;
    // cube.frag writes SSBOs / storage images from the fragment stage and
    // some shaders use 16-bit ints; both were used without the features.
    base_feats.fragmentStoresAndAtomics = VK_TRUE;
    base_feats.shaderInt16 = VK_TRUE;
    base_feats.shaderInt64 = VK_TRUE;   // screen-space displacement: 64-bit words (ssdm_raster.comp)
    base_feats.pipelineStatisticsQuery = VK_TRUE;   // (VIBE_LOG_PRIMS: triangles by kind - prim_stats.cpp)
    base_feats.textureCompressionBC = VK_TRUE;      // packed textures (BC7, engine/tex_pack.h), the rock bake (BC5)

    vkb::PhysicalDeviceSelector selector{ vkb_inst };
    auto phys_ret = selector.set_minimum_version(1, 3)
                        .set_required_features(base_feats)
                        .set_required_features_13(f13)
                        .set_required_features_12(f12)
                        .add_required_extension(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME)
                        .add_required_extension(VK_KHR_RAY_QUERY_EXTENSION_NAME)
                        .add_required_extension(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME)
                        // FSR3 (FidelityFX SDK 1.1.4) backend looks up Vulkan
                        // functions via the KHR-suffixed names (e.g.
                        // vkCmdBeginRenderingKHR, vkCmdPipelineBarrier2KHR)
                        // even on a 1.3 device. Without the extensions
                        // explicitly enabled, vkGetDeviceProcAddr returns
                        // NULL for those names and the SDK AVs on first call.
                        // VK_EXT_subgroup_size_control lets the SDK query
                        // wave64 capability for its compute shaders.
                        .add_required_extension(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)
                        .add_required_extension(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME)
                        .add_required_extension(VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME)
                        // VK_KHR_get_memory_requirements2 — promoted to
                        // Vulkan 1.1 core, but the FSR3 SDK loads the
                        // KHR-suffixed alias `vkGetBufferMemoryRequirements2KHR`
                        // via vkGetDeviceProcAddr. That alias only exists when
                        // this extension is explicitly enabled on the device.
                        // Without it the SDK gets NULL and AVs in
                        // ffxCreateContext (proven via procaddr-trace shim).
                        .add_required_extension(VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME)
                        .add_required_extension_features(as_features)
                        .add_required_extension_features(rq_features)
                        .set_surface(surface_)
                        .select();
    if (!phys_ret) throw std::runtime_error("vkb device select: " +
                                            phys_ret.error().message());
    auto vkb_phys = phys_ret.value();
    physical_device_ = vkb_phys.physical_device;
    log::infof("vk physical device: %s", vkb_phys.properties.deviceName);
    {
        // Which Vulkan this run uses, and whose driver: the first thing to read in a log from another machine.
        const uint32_t dv = vkb_phys.properties.apiVersion;
        const bool use14 = want14 && dv >= VK_API_VERSION_1_4;
        VkPhysicalDeviceDriverProperties drv{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
        VkPhysicalDeviceProperties2 p2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
        p2.pNext = &drv;
        vkGetPhysicalDeviceProperties2(physical_device_, &p2);
        log::infof("[gpu] Vulkan %s in use (GPU's driver offers %u.%u.%u, loader %u.%u.%u%s) - driver: %s %s",
                   use14 ? "1.4" : "1.3", VK_API_VERSION_MAJOR(dv), VK_API_VERSION_MINOR(dv), VK_API_VERSION_PATCH(dv),
                   VK_API_VERSION_MAJOR(loader_ver), VK_API_VERSION_MINOR(loader_ver), VK_API_VERSION_PATCH(loader_ver),
                   std::getenv("VIBE_VK_13") ? ", 1.3 asked for by VIBE_VK_13" : "", drv.driverName, drv.driverInfo);
        if (use14) {
            // What 1.4 made part of every driver. The game uses none of it yet (nothing it draws needed
            // one of these as an extension either); the line says what a later change may count on.
            VkPhysicalDeviceVulkan14Features f14{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES };
            VkPhysicalDeviceFeatures2 f2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
            f2.pNext = &f14;
            vkGetPhysicalDeviceFeatures2(physical_device_, &f2);
            log::infof("[gpu] 1.4 features here: push descriptors %d, maintenance5 %d, maintenance6 %d, host image copy %d, "
                       "local read %d, 8-bit indices %d, line modes %d",
                       int(f14.pushDescriptor), int(f14.maintenance5), int(f14.maintenance6), int(f14.hostImageCopy),
                       int(f14.dynamicRenderingLocalRead), int(f14.indexTypeUint8), int(f14.rectangularLines));
        }
    }

    // Attachment-based Variable Rate Shading is optional — enabled only
    // when the device exposes both the extension and the
    // attachmentFragmentShadingRate feature. NVIDIA Turing+, AMD RDNA2+
    // and Intel Arc support it; MoltenVK and older Intel iGPUs don't.
    VkPhysicalDeviceFragmentShadingRateFeaturesKHR vrs_feat{};
    vrs_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;
    bool wants_vrs = vkb_phys.is_extension_present(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);
    if (wants_vrs) {
        VkPhysicalDeviceFeatures2 feats2{};
        feats2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        feats2.pNext = &vrs_feat;
        vkGetPhysicalDeviceFeatures2(physical_device_, &feats2);
        if (vrs_feat.attachmentFragmentShadingRate == VK_TRUE) {
            // Query tile size — needed for the attachment dimensions.
            VkPhysicalDeviceFragmentShadingRatePropertiesKHR vrs_props{};
            vrs_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_PROPERTIES_KHR;
            VkPhysicalDeviceProperties2 props2{};
            props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            props2.pNext = &vrs_props;
            vkGetPhysicalDeviceProperties2(physical_device_, &props2);
            vrs_texel_size_ = vrs_props.minFragmentShadingRateAttachmentTexelSize;
            // Strip the other VRS features we don't use — leaves the
            // attachment-only path enabled and avoids opting in to
            // pipeline/primitive paths the engine doesn't drive.
            vrs_feat.pipelineFragmentShadingRate  = VK_FALSE;
            vrs_feat.primitiveFragmentShadingRate = VK_FALSE;
            vkb_phys.enable_extension_if_present(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);
            vrs_supported_ = true;
            log::infof("VRS with shader depth writes: %s (the raymarched terrain writes its depth)", vrs_props.fragmentShadingRateWithShaderDepthStencilWrites ? "yes" : "no - forced to 1x1 there");
            log::infof("VRS supported — tile %ux%u",
                       vrs_texel_size_.width, vrs_texel_size_.height);
        } else {
            log::info("VRS extension present but attachmentFragmentShadingRate "
                      "feature not exposed — disabling");
        }
    } else {
        log::info("VRS extension not present — full-rate shading everywhere");
    }

    // VK_EXT_device_fault (optional) — lets us call vkGetDeviceFaultInfoEXT
    // on a device-lost to retrieve the faulting GPU address + vendor
    // fault code. Pure diagnostics; no runtime cost when no fault occurs.
    VkPhysicalDeviceFaultFeaturesEXT fault_feat{};
    fault_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT;
    if (vkb_phys.is_extension_present(VK_EXT_DEVICE_FAULT_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 ff2{};
        ff2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        ff2.pNext = &fault_feat;
        vkGetPhysicalDeviceFeatures2(physical_device_, &ff2);
        if (fault_feat.deviceFault == VK_TRUE) {
            vkb_phys.enable_extension_if_present(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
            device_fault_supported_ = true;
            log::info("VK_EXT_device_fault supported — device-lost will dump GPU fault info");
        }
    }
    // AMD Anti-Lag 2: the driver paces the CPU so input is sampled as late
    // as possible (AMD's counterpart of NVIDIA Reflex).
    VkPhysicalDeviceAntiLagFeaturesAMD anti_lag_feat{};
    anti_lag_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ANTI_LAG_FEATURES_AMD;
    if (vkb_phys.is_extension_present(VK_AMD_ANTI_LAG_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 f2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
        f2.pNext = &anti_lag_feat;
        vkGetPhysicalDeviceFeatures2(physical_device_, &f2);
        if (anti_lag_feat.antiLag == VK_TRUE && vkb_phys.enable_extension_if_present(VK_AMD_ANTI_LAG_EXTENSION_NAME))
            anti_lag_supported_ = true;
    }
    log::infof("[gpu] AMD Anti-Lag 2 %s", anti_lag_supported_ ? "available" : "not available");
    // VK_KHR_ray_tracing_position_fetch (optional): a ray query reads the corners of the triangle
    // it hit - the true normal at a bounce-light / reflection hit (light_port.cpp; the deferred
    // pass's _pf build). VIBE_NO_POS_FETCH=1: off, as on a GPU without it.
    VkPhysicalDeviceRayTracingPositionFetchFeaturesKHR pf_feat{};
    pf_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_POSITION_FETCH_FEATURES_KHR;
    if (vkb_phys.is_extension_present(VK_KHR_RAY_TRACING_POSITION_FETCH_EXTENSION_NAME) &&
        std::getenv("VIBE_NO_POS_FETCH") == nullptr) {
        VkPhysicalDeviceFeatures2 f2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
        f2.pNext = &pf_feat;
        vkGetPhysicalDeviceFeatures2(physical_device_, &f2);
        if (pf_feat.rayTracingPositionFetch == VK_TRUE &&
            vkb_phys.enable_extension_if_present(VK_KHR_RAY_TRACING_POSITION_FETCH_EXTENSION_NAME))
            g_rt.pos_fetch = true;
    }
    log::infof("[gpu] ray-traced position fetch %s", g_rt.pos_fetch ? "available (true normals at bounce hits)" : "not available");
    // VK_KHR_compute_shader_derivatives (optional; 2026-12-04, found with the validation layer on the FSR path):
    // the FidelityFX SDK's newer upscaler has compute shaders that take derivatives (its ML prepass) - the SDK's
    // own sample asks the device for this when it is there (Cauldron device_vk.cpp); without it those shaders
    // are outside the specification, which one driver forgives and another need not.
    VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR csd_feat{};
    csd_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR;
    bool csd_on = false;
    if (vkb_phys.is_extension_present(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 f2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
        f2.pNext = &csd_feat;
        vkGetPhysicalDeviceFeatures2(physical_device_, &f2);
        csd_on = (csd_feat.computeDerivativeGroupLinear == VK_TRUE || csd_feat.computeDerivativeGroupQuads == VK_TRUE) &&
                 vkb_phys.enable_extension_if_present(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME);
    }
    log::infof("[gpu] compute shader derivatives %s", csd_on ? "on (the upscaler's compute passes)" : "not available");
    // VK_EXT_memory_budget (optional): the allocator reads the budget the OS gives this process (it
    // shrinks when other programs hold video memory) and its real use, instead of guessing 80 % of the
    // heap - the VRAM budget guard (vram_budget.cpp) acts on it.
    const bool mem_budget_ext = vkb_phys.enable_extension_if_present(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    log::infof("[gpu] memory budget extension %s", mem_budget_ext ? "on" : "not available (budget estimated)");
    if (!device_fault_supported_) {
        log::info("VK_EXT_device_fault not present — device-lost dumps CPU stack only");
    }

    vkb::DeviceBuilder dev_builder{ vkb_phys };
    if (vrs_supported_) dev_builder.add_pNext(&vrs_feat);
    if (device_fault_supported_) dev_builder.add_pNext(&fault_feat);
    if (anti_lag_supported_) dev_builder.add_pNext(&anti_lag_feat);
    if (g_rt.pos_fetch) dev_builder.add_pNext(&pf_feat);
    if (csd_on) dev_builder.add_pNext(&csd_feat);
    // FSR3 SwapChain proxy needs FOUR distinct VkQueue handles
    // (game/asyncCompute/present/imageAcquire). Request 4 queues from
    // the graphics family so we can hand 3 distinct handles plus the
    // compute family's queue to the SDK. Discrete GPUs typically expose
    // 16 queues per family; iGPUs may expose only 1, in which case FG
    // is unavailable but the rest of the engine works.
    {
        uint32_t qf_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_device_, &qf_count, nullptr);
        std::vector<VkQueueFamilyProperties> qf_props(qf_count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_device_, &qf_count, qf_props.data());
        uint32_t gfx_family = 0;
        for (uint32_t i = 0; i < qf_count; ++i) {
            if (qf_props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { gfx_family = i; break; }
        }
        const uint32_t gfx_count = qf_props[gfx_family].queueCount;
        const uint32_t want = (gfx_count >= 4) ? 4u : 1u;
        std::vector<vkb::CustomQueueDescription> qsetup;
        qsetup.emplace_back(gfx_family, std::vector<float>(want, 1.0f));
        // Add the compute family if it's distinct (NVIDIA RTX has one).
        for (uint32_t i = 0; i < qf_count; ++i) {
            if (i == gfx_family) continue;
            if (qf_props[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                qsetup.emplace_back(i, std::vector<float>{1.0f});
                break;
            }
        }
        dev_builder.custom_queue_setup(qsetup);
        log::infof("queue setup: graphics family %u × %u (avail %u), plus %zu more family queue(s)",
                   gfx_family, want, gfx_count, qsetup.size() - 1);
    }
    auto dev_ret = dev_builder.build();
    if (!dev_ret) throw std::runtime_error("vkb device build: " +
                                           dev_ret.error().message());
    auto vkb_dev = dev_ret.value();
    device_ = vkb_dev.device;
    graphics_queue_ = vkb_dev.get_queue(vkb::QueueType::graphics).value();
    graphics_queue_family_ = vkb_dev.get_queue_index(vkb::QueueType::graphics).value();
    log::infof("vk device created, graphics queue family=%u", graphics_queue_family_);

    // Async-compute queue. vk-bootstrap returns a queue from a dedicated
    // compute-only family if available (NVIDIA RTX cards expose one with 8
    // queues), falling back to the graphics family otherwise. We track
    // whether the queues are distinct — if not, the "async TLAS build"
    // path simply records onto the same queue and gains nothing, which is
    // fine and means no behavior change on weaker hardware.
    auto compute_q = vkb_dev.get_queue(vkb::QueueType::compute);
    auto compute_qi = vkb_dev.get_queue_index(vkb::QueueType::compute);
    if (compute_q && compute_qi) {
        compute_queue_ = compute_q.value();
        compute_queue_family_ = compute_qi.value();
    } else {
        compute_queue_ = graphics_queue_;
        compute_queue_family_ = graphics_queue_family_;
    }
    compute_queue_distinct_ = (compute_queue_family_ != graphics_queue_family_);
    log::infof("vk compute queue family=%u (%s)", compute_queue_family_,
               compute_queue_distinct_ ? "ASYNC — separate from graphics"
                                       : "shared with graphics");
    sl_set_vulkan_info();   // DLSS: hand the device to Streamline
    if (anti_lag_supported_)
        anti_lag_fn_ = reinterpret_cast<PFN_vkAntiLagUpdateAMD>(vkGetDeviceProcAddr(device_, "vkAntiLagUpdateAMD"));
    anti_lag_supported_ = anti_lag_fn_ != nullptr;

    // Pull the extra graphics-family queues for the FSR3 SwapChain
    // proxy. Indices 1..3 are populated only when custom_queue_setup
    // requested 4 graphics queues (gfx_count >= 4). On hardware where
    // we got only 1, these stay VK_NULL_HANDLE and FG is unavailable.
    fsr3_->extra_queue_present = VK_NULL_HANDLE;
    fsr3_->extra_queue_acquire = VK_NULL_HANDLE;
    fsr3_->extra_queue_compute = VK_NULL_HANDLE;
    {
        VkQueue q1 = VK_NULL_HANDLE, q2 = VK_NULL_HANDLE, q3 = VK_NULL_HANDLE;
        vkGetDeviceQueue(device_, graphics_queue_family_, 1, &q1);
        vkGetDeviceQueue(device_, graphics_queue_family_, 2, &q2);
        vkGetDeviceQueue(device_, graphics_queue_family_, 3, &q3);
        fsr3_->extra_queue_present = q1;
        fsr3_->extra_queue_acquire = q2;
        // Compute role for SDK: if we have 4 graphics queues, take the
        // 4th and route the SDK to it (keeps async-TLAS on its dedicated
        // family). Otherwise reuse our compute_queue_ as before.
        fsr3_->extra_queue_compute = q3 ? q3 : compute_queue_;
        log::infof("[fsr3 sc] extra graphics queues: present=%p acquire=%p compute=%p",
                   (void*)q1, (void*)q2, (void*)q3);
    }

    VmaAllocatorCreateInfo aci{};
    aci.physicalDevice = physical_device_;
    aci.device = device_;
    aci.instance = instance_;
    aci.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    VmaVulkanFunctions vma_fns{};
    vram_track_functions(vma_fns);           // (VIBE_LOG_VRAM: each image's shape for the report, mem_log.cpp)
    aci.pVulkanFunctions = &vma_fns;
    if (mem_budget_ext) aci.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
    vk_check(vmaCreateAllocator(&aci, &allocator_), "vmaCreateAllocator");

    load_rt_functions(device_);
    log::info("RT extension function pointers loaded");
}

void VulkanEngine::init_swapchain() {
    uint32_t w = 0, h = 0;
    window_->framebuffer_size(w, h);

    // HDR10: pick A2B10G10R10/A2R10G10B10 + ST2084 when the surface offers
    // it (Windows HDR on). Screenshots decode PQ back to sRGB.
    VkSurfaceFormatKHR want{ VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    hdr_active_ = false;
    {
        uint32_t nf = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &nf, nullptr);
        std::vector<VkSurfaceFormatKHR> fmts(nf);
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &nf, fmts.data());
        std::string list;
        for (const auto& f : fmts) {
            list += " " + std::to_string(int(f.format)) + "/" + std::to_string(int(f.colorSpace));
            if (f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT &&
                (f.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ||
                 f.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32) &&
                rt_.hdr_output != 0 && !hdr_active_) {
                want = f;
                hdr_active_ = true;
            }
        }
        log::infof("surface formats (fmt/colorspace):%s -> %s", list.c_str(),
                   hdr_active_ ? "HDR10 PQ" : "SDR sRGB");
    }
    swapchain_colorspace_ = want.colorSpace;

    // (built in a loop: right after the frame-generation proxy is torn down the surface can still
    //  be held by its swapchain for a moment - the build then fails once or twice; the reason is
    //  logged, since the frame loop's catch only knows the type)
    auto build_once = [&]() {
    vkb::SwapchainBuilder sb{ physical_device_, device_, surface_ };
    return sb
        .set_desired_format(want)
        // VIBE_PRESENT_IMMEDIATE=1: no vsync (benchmarking the GPU/CPU
        // frame cost without the refresh-rate cap). Falls back to FIFO.
        // DLSS Frame Generation: no VSync on Vulkan (SDK limitation) - use
        // mailbox (tear-free, uncapped) so generated frames are not queued
        // behind the refresh.
        .set_desired_present_mode((std::getenv("VIBE_PRESENT_IMMEDIATE")) ? VK_PRESENT_MODE_IMMEDIATE_KHR
                                  : dlssg_loaded_ ? VK_PRESENT_MODE_MAILBOX_KHR : VK_PRESENT_MODE_FIFO_KHR)
        .add_fallback_present_mode(VK_PRESENT_MODE_IMMEDIATE_KHR)
        .add_fallback_present_mode(VK_PRESENT_MODE_FIFO_KHR)
        .set_desired_extent(w, h)
        .add_image_usage_flags(VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
        .build();
    };
    auto sc_ret = build_once();
    {   // VIBE_TEST_SWAPCHAIN_FAIL=<n>: the first n starts in a row fail here as if the driver were not back (the start-again path)
        static const int fail_n = [] { const char* e = std::getenv("VIBE_TEST_SWAPCHAIN_FAIL"); return e ? std::atoi(e) : 0; }();
        const char* again = std::getenv("VIBE_START_AGAIN");
        if (!initialized_ && (again ? std::atoi(again) : 0) < fail_n) {
            log::warn("[swapchain] VIBE_TEST_SWAPCHAIN_FAIL: this start acts as if the swapchain could not be made");
            crash::want_start_again("the swapchain could not be made at start-up (test hook)");
            throw std::runtime_error("swapchain build: test hook");
        }
    }
    for (int attempt = 1; !sc_ret && attempt <= 40; ++attempt) {
        log::warnf("[swapchain] build failed (%s, VkResult %d) - attempt %d, trying again", sc_ret.error().message().c_str(),
                   int(sc_ret.vk_result()), attempt);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        vkDeviceWaitIdle(device_);
        sc_ret = build_once();
    }
    if (!sc_ret) {
        log::errorf("[swapchain] build failed for good: %s (VkResult %d)", sc_ret.error().message().c_str(), int(sc_ret.vk_result()));
        // (at start-up this is a driver that is still coming back after it fell over - seen 2026-12-06, 48 s after a
        //  device loss: the device came up in 11 s, then every build failed for 11 s, and a start two minutes later
        //  was fine. Nothing on THIS device will work: main starts the game again from nothing, crash_handler.h)
        if (!initialized_) crash::want_start_again("the swapchain could not be made at start-up");
        throw std::runtime_error("swapchain build: " + sc_ret.error().message());
    }

    auto vkb_sc = sc_ret.value();
    swapchain_ = vkb_sc.swapchain;
    swapchain_extent_ = vkb_sc.extent;
    swapchain_format_ = vkb_sc.image_format;
    swapchain_images_ = vkb_sc.get_images().value();
    swapchain_views_ = vkb_sc.get_image_views().value();

    // Derive render_extent_ from swapchain × user's render_scale slider. Min
    // 1×1 (sub-pixel scales would produce 0-extent images, which is invalid
    // and would crash the image-create call). Round to nearest int.
    {
        // (FSR: never below its own floor - fsr_min_render_scale; an exe that has no upscaler: the
        //  window's size - engine/upscale_plan.h)
        const bool none = fsr3_->no_upscaler;
        const float sc = upscale_plan::render_scale(rt_.render_scale, rt_.fsr2_enabled || none,
                                                    none ? upscale_plan::kNone : rt_.fsr_backend, rt_.fsr_min_render_scale);
        if (sc != std::max(0.1f, rt_.render_scale))
            log::infof("[upscaler] rendering at %.0f %% of the output size (render_scale %.2f; %s)", sc * 100.0f, rt_.render_scale,
                       none ? "this build has no upscaler" : "the FSR floor");
        uint32_t rw = std::max<uint32_t>(1,
            static_cast<uint32_t>(static_cast<float>(swapchain_extent_.width)  * sc + 0.5f));
        uint32_t rh = std::max<uint32_t>(1,
            static_cast<uint32_t>(static_cast<float>(swapchain_extent_.height) * sc + 0.5f));
        render_extent_ = { rw, rh };
        log::infof("render_extent: %ux%u (swapchain %ux%u × %.2f scale)",
                   render_extent_.width, render_extent_.height,
                   swapchain_extent_.width, swapchain_extent_.height, sc);
    }

    auto sem_info = vkinit::semaphore_create_info();
    render_semaphores_.assign(swapchain_images_.size(), VK_NULL_HANDLE);
    for (auto& s : render_semaphores_) {
        vk_check(vkCreateSemaphore(device_, &sem_info, nullptr, &s),
                 "vkCreateSemaphore render (per-image)");
    }
    log::infof("swapchain: %ux%u, %u images, format=%d",
               swapchain_extent_.width, swapchain_extent_.height,
               static_cast<unsigned>(swapchain_images_.size()),
               static_cast<int>(swapchain_format_));
}

void VulkanEngine::release_swapchain_views() {
    for (auto v : swapchain_views_) vkDestroyImageView(device_, v, nullptr);
    swapchain_views_.clear();
    swapchain_images_.clear();
    for (auto s : render_semaphores_) {
        if (s) vkDestroySemaphore(device_, s, nullptr);
    }
    render_semaphores_.clear();
}

void VulkanEngine::destroy_swapchain() {
    // When the FSR3 SwapChain proxy is active, swapchain_ is a wrapped
    // handle internally pointing at FrameInterpolationSwapChainVK*.
    // Calling the standard vkDestroySwapchainKHR on it AVs because
    // the loader expects a real Vulkan swapchain. Tear the proxy down
    // first via the SDK's DestroyContext — that frees the wrapped
    // swapchain and nulls our handle, then the rest of this function
    // skips the (now-NULL) vkDestroySwapchainKHR call below.
    if (fsr3_->swapchain_active) {
        destroy_fsr3_swapchain();
    }
    release_swapchain_views();
    if (swapchain_) {
        // Created through Streamline's proxy (vk-bootstrap got sl_->gipa):
        // with DLSS-G loaded the handle is SL's, so destroy it there too.
        PFN_vkDestroySwapchainKHR destroy_fn = sl_->gdpa
            ? reinterpret_cast<PFN_vkDestroySwapchainKHR>(sl_->gdpa(device_, "vkDestroySwapchainKHR")) : nullptr;
        if (destroy_fn) destroy_fn(device_, swapchain_, nullptr);
        else vkDestroySwapchainKHR(device_, swapchain_, nullptr);
    }
    swapchain_ = VK_NULL_HANDLE;
}

void VulkanEngine::init_depth_image() {
    // Depth attached to the world raster pass — sized to render_extent_ so
    // it matches scene_color / motion_vec. Compose runs at swapchain_extent_
    // and doesn't sample depth-image past TAA (which reads at render res).
    VkImageCreateInfo ici{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = nullptr, .flags = 0,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = depth_format_,
        .extent = { render_extent_.width, render_extent_.height, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                 VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    aci.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    vk_check(vmaCreateImage(allocator_, &ici, &aci, &depth_image_, &depth_alloc_, nullptr),
             "vmaCreateImage depth");

    VkImageViewCreateInfo vci{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = nullptr, .flags = 0,
        .image = depth_image_,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = depth_format_,
        .components = {},
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
            .baseMipLevel = 0, .levelCount = 1,
            .baseArrayLayer = 0, .layerCount = 1,
        },
    };
    vk_check(vkCreateImageView(device_, &vci, nullptr, &depth_view_),
             "vkCreateImageView depth");

    // Prepass depth copy (sampled). Same format so vkCmdCopyImage works.
    {
        VkImageCreateInfo cci = ici;
        cci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo caci{};
        caci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vk_check(vmaCreateImage(allocator_, &cci, &caci, &depth_copy_image_,
                                &depth_copy_alloc_, nullptr),
                 "vmaCreateImage depth copy");
        VkImageViewCreateInfo cvci = vci;
        cvci.image = depth_copy_image_;
        vk_check(vkCreateImageView(device_, &cvci, nullptr, &depth_copy_view_),
                 "vkCreateImageView depth copy");
        // The stop depth (binding 75, state/plants_first_gpu.h): the same picture again, filled after the small plants.
        {
            plants_first::StopDepth& sd = plants_first::stop_depth();
            VmaAllocation sa = nullptr;
            vk_check(vmaCreateImage(allocator_, &cci, &caci, &sd.image, &sa, nullptr), "vmaCreateImage stop depth");
            sd.alloc = sa;
            VkImageViewCreateInfo svci = vci;
            svci.image = sd.image;
            vk_check(vkCreateImageView(device_, &svci, nullptr, &sd.view), "vkCreateImageView stop depth");
            sd.layout_valid = false;
        }
        if (!depth_copy_sampler_) {
            VkSamplerCreateInfo sci{};
            sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
            sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
            sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
            sci.addressModeU = sci.addressModeV = sci.addressModeW =
                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            sci.maxLod = 0.0f;
            vk_check(vkCreateSampler(device_, &sci, nullptr, &depth_copy_sampler_),
                     "depth copy sampler");
        }
    }
    log::info("depth image created");
}

void VulkanEngine::destroy_depth_image() {
    if (depth_view_) vkDestroyImageView(device_, depth_view_, nullptr);
    if (depth_image_) vmaDestroyImage(allocator_, depth_image_, depth_alloc_);
    depth_view_ = VK_NULL_HANDLE;
    depth_image_ = VK_NULL_HANDLE;
    depth_alloc_ = nullptr;
    if (depth_copy_view_) vkDestroyImageView(device_, depth_copy_view_, nullptr);
    if (depth_copy_image_) vmaDestroyImage(allocator_, depth_copy_image_, depth_copy_alloc_);
    depth_copy_view_ = VK_NULL_HANDLE;
    depth_copy_image_ = VK_NULL_HANDLE;
    depth_copy_alloc_ = nullptr;
    depth_copy_layout_valid_ = false;
    plants_first::StopDepth& sd = plants_first::stop_depth();
    if (sd.view) vkDestroyImageView(device_, sd.view, nullptr);
    if (sd.image) vmaDestroyImage(allocator_, sd.image, static_cast<VmaAllocation>(sd.alloc));
    sd = plants_first::StopDepth{};
}

void VulkanEngine::write_scene_copy_binding() {
    if (!scene_desc_set_ || !scene_copy_view_ || !linear_sampler_) return;
    VkDescriptorImageInfo bi{ linear_sampler_, scene_copy_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = scene_desc_set_; w.dstBinding = 38; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &bi;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
}

void VulkanEngine::write_depth_copy_binding() {
    write_scene_copy_binding();
    if (!scene_desc_set_ || !depth_copy_view_ || !depth_copy_sampler_) return;
    VkDescriptorImageInfo bi{ depth_copy_sampler_, depth_copy_view_,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = scene_desc_set_; w.dstBinding = 27; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &bi;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    // (binding 75, the stop depth: the same sampler - state/plants_first.h)
    if (plants_first::stop_depth().view) {
        VkDescriptorImageInfo si{ depth_copy_sampler_, plants_first::stop_depth().view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w.dstBinding = 75;
        w.pImageInfo = &si;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    }
    if (depth_view_) {
        VkDescriptorImageInfo fi{ depth_copy_sampler_, depth_view_,
                                  VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL };
        w.dstBinding = 29;
        w.pImageInfo = &fi;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    }
}

void VulkanEngine::recreate_swapchain() {
    dlssg_destroy_hudless();      // swapchain-sized; recreated on next use
    sl_update_frame_gen(false);   // FG off around window / swapchain changes (SDK rule)
    deferred_desc_sig_ = 0;   // handles may be recreated (even at the same address)
    cloud_->depth_bound = VK_NULL_HANDLE;   // (the same: the clouds' depth binding must be rewritten)
    uint32_t w = 0, h = 0;
    window_->framebuffer_size(w, h);
    const double wait_t0 = glfwGetTime();
    // (a run with a frame limit - a test, a screenshot - started while another program is full-screen can come
    //  up minimised and waited here for ever at no CPU: it brings its window back itself and looks again)
    // (2026-12-09: opts_ is only set in run(), and init() comes here first - apply_render_scale with a saved scale:
    //  a minimised test window then hung the start for ever, GPU idle. main.cpp's player_launch is known from the start.)
    const bool test_run = opts_.max_frames >= 0 || !Window::player_launch;
    while (w == 0 || h == 0) {
        if (test_run) { glfwRestoreWindow(window_->handle()); glfwWaitEventsTimeout(0.25); }
        else glfwWaitEvents();
        window_->framebuffer_size(w, h);
    }
    if (glfwGetTime() - wait_t0 > 1.0)
        log::infof("waited %.0f s for the window to have a size (minimised, or the screen locked / asleep)", glfwGetTime() - wait_t0);
    vkDeviceWaitIdle(device_);
    // (with the FSR3 frame-generation proxy, the FG context goes BEFORE the proxy swapchain -
    //  the order the SDK documents, as the FG-off path in run() does; it used to be torn down
    //  after the proxy was already gone, on every resize, alt-tab and display change; and
    //  destroy_fsr3_fg switches generation off at the swapchain first - the proxy's own
    //  teardown, which used to do that, then found no FG context)
    const bool fg_was = fsr3_->fg_context_valid;
    if (fg_was) destroy_fsr3_fg();
    destroy_swapchain();
    destroy_depth_image();
    init_swapchain();
    init_depth_image();
    write_depth_copy_binding();   // depth copy image was recreated
    if (taa_->desc_pool) recreate_taa_targets();
    // TAAU targets depend on swapchain_extent_; rebuild after swapchain change.
    if (taau_->desc_pool) recreate_taau_targets();
    // Bloom mip 0 is sized to render_extent_/2; if we don't recreate it
    // alongside the swapchain, compose samples a stale-sized texture and
    // bloom appears offset against everything else. The compose desc-set's
    // image bindings (history at 0, depth at 1, bloom at 3) all reference
    // image views that were just destroyed, so rebind them.
    if (bloom_->image) recreate_bloom_targets();
    // LR raymarch targets are sized at render_extent_ × scale; rebuild
    // them too so the upscale compose continues to read valid storage.
    if (shadow_lr_image_) {
        destroy_shadow_lr();
        init_shadow_lr();
    }
    if (svgf_->gi_image) {
        // recreate_svgf_targets also rewrites scene_desc binding 19
        // so it points at the new view.
        recreate_svgf_targets();
    }
    if (tr_->lr_color_image) {
        destroy_terrain_raymarch_lowres();
        init_terrain_raymarch_lowres();
    }
    // VRS attachment is sized in LR-tile units — depends on tr_->lr_extent.
    if (vrs_supported_) recreate_vrs_attachment();
    // FSR2 bakes maxRenderSize/displaySize into its internal allocations,
    // so any swapchain change requires a context recreate. No-op when the
    // SDK isn't compiled in or the context never came up.
    recreate_fsr2_context();
    recreate_fsr3_context();
    // FG context bakes display size into its allocations the same way
    // the upscaler does — recreate when the swapchain changes. No-op
    // when FG was never enabled.
    if (fg_was) init_fsr3_fg();
    // ReSTIR reservoir buffers are sized to render_extent_ and rebound
    // on scene_desc bindings 15/16. recreate_restir_buffers handles the
    // destroy + alloc + descriptor rewrite atomically.
    recreate_restir_buffers();
    rewrite_compose_image_bindings();

    VkDeviceSize needed = static_cast<VkDeviceSize>(swapchain_extent_.width) *
                          swapchain_extent_.height * 4;
    if (needed > readback_size_) {
        destroy_readback_buffer();
        init_readback_buffer();
    }
    resize_requested_ = false;
}

void VulkanEngine::init_commands() {
    auto pool_info = vkinit::command_pool_create_info(
        graphics_queue_family_, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT);
    auto compute_pool_info = vkinit::command_pool_create_info(
        compute_queue_family_, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT);
    for (auto& f : frames_) {
        vk_check(vkCreateCommandPool(device_, &pool_info, nullptr, &f.command_pool),
                 "vkCreateCommandPool");
        auto alloc_info = vkinit::command_buffer_allocate_info(f.command_pool, 1);
        vk_check(vkAllocateCommandBuffers(device_, &alloc_info, &f.command_buffer),
                 "vkAllocateCommandBuffers");

        // Compute-side: separate pool because Vulkan command pools are bound
        // to one queue family. If the compute family equals the graphics
        // family we still allocate a separate pool/buffer pair for clarity
        // (and to avoid threading two command-buffer recordings through one
        // pool, which would force serial recording).
        vk_check(vkCreateCommandPool(device_, &compute_pool_info, nullptr, &f.compute_pool),
                 "vkCreateCommandPool compute");
        auto compute_alloc = vkinit::command_buffer_allocate_info(f.compute_pool, 1);
        vk_check(vkAllocateCommandBuffers(device_, &compute_alloc, &f.compute_buffer),
                 "vkAllocateCommandBuffers compute");
    }
}

void VulkanEngine::init_sync() {
    auto fence_info = vkinit::fence_create_info(VK_FENCE_CREATE_SIGNALED_BIT);
    auto sem_info = vkinit::semaphore_create_info();
    for (auto& f : frames_) {
        vk_check(vkCreateFence(device_, &fence_info, nullptr, &f.render_fence),
                 "vkCreateFence");
        vk_check(vkCreateSemaphore(device_, &sem_info, nullptr, &f.swapchain_semaphore),
                 "vkCreateSemaphore swapchain");
        // Signaled by the compute queue's TLAS rebuild submission, awaited
        // by the graphics queue before fragment shaders sample the TLAS.
        vk_check(vkCreateSemaphore(device_, &sem_info, nullptr, &f.tlas_build_done),
                 "vkCreateSemaphore tlas_build_done");
    }
}

void VulkanEngine::init_gpu_query_pool() {
    // Read the device's timestamp period (ns per tick) and capture it
    // for results-conversion. Devices that don't support graphics-queue
    // timestamps would have timestampComputeAndGraphics=false; on every
    // mainstream desktop GPU it's true so we don't gate on the bit.
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical_device_, &props);
    gpu_timestamp_period_ns_ = props.limits.timestampPeriod;
    if (gpu_timestamp_period_ns_ <= 0.0f) {
        log::warn("[gpu-watchdog] device reports timestampPeriod=0 — GPU "
                  "timing disabled");
        return;
    }
    VkQueryPoolCreateInfo qpci{
        .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .pNext = nullptr, .flags = 0,
        .queryType = VK_QUERY_TYPE_TIMESTAMP,
        .queryCount = static_cast<uint32_t>(kQueriesPerFrame * kFrameOverlap),
        .pipelineStatistics = 0,
    };
    vk_check(vkCreateQueryPool(device_, &qpci, nullptr, &gpu_query_pool_),
             "vkCreateQueryPool gpu");
    // NO host-side vkResetQueryPool here. That call requires the
    // OPTIONAL hostQueryReset feature to be explicitly enabled at
    // device creation (it is NOT implied by Vulkan 1.2/1.3 — the
    // earlier comment was wrong). Calling it without the feature is
    // undefined behaviour and validation flagged it
    // (VUID-vkResetQueryPool-None-02665) — a real device-lost risk.
    // The per-frame vkCmdResetQueryPool in draw() (device-side,
    // always legal) resets each slot before it's written, and
    // gpu_query_recorded_mask_ blocks any read before the first
    // write, so no host reset is needed at all.
    gpu_query_recorded_mask_ = 0;
    log::infof("[gpu-watchdog] query pool created (%u queries, %.1f ns/tick)",
               kQueriesPerFrame * kFrameOverlap, gpu_timestamp_period_ns_);
}

void VulkanEngine::prof_begin_frame(VkCommandBuffer cmd, uint32_t slot) {
    if (!prof_pool_) {
        VkQueryPoolCreateInfo qpci{
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .queryType = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = kProfMaxMarks * 2,
            .pipelineStatistics = 0,
        };
        if (vkCreateQueryPool(device_, &qpci, nullptr, &prof_pool_) != VK_SUCCESS) {
            prof_pool_ = VK_NULL_HANDLE;
            return;
        }
    }
    prims::frame_begin(device_, cmd, slot);       // (VIBE_LOG_PRIMS: prim_stats.cpp)
    prof_slot_ = slot & 1u;
    prof_count_[prof_slot_] = 0;
    vkCmdResetQueryPool(cmd, prof_pool_, prof_slot_ * kProfMaxMarks, kProfMaxMarks);
    prof_mark(cmd, "<start>");
}

void VulkanEngine::prof_mark(VkCommandBuffer cmd, const char* name) {
    if (!prof_pool_) return;
    uint32_t& n = prof_count_[prof_slot_];
    if (n >= kProfMaxMarks) return;
    prof_names_[prof_slot_][n] = name;
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, prof_pool_,
                        prof_slot_ * kProfMaxMarks + n);
    ++n;
    prof_valid_[prof_slot_] = true;
}

void VulkanEngine::prof_read_slot(uint32_t slot) {
    slot &= 1u;
    prims::read(device_, slot);
    if (!prof_pool_ || !prof_valid_[slot] || prof_count_[slot] < 2) return;
    uint64_t ts[kProfMaxMarks] = {};
    const uint32_t n = prof_count_[slot];
    if (vkGetQueryPoolResults(device_, prof_pool_, slot * kProfMaxMarks, n,
                              sizeof(ts), ts, sizeof(uint64_t),
                              VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) return;
    // [forest 2026-12-05] VIBE_LOG_GPU_HITCH=<ms>: a frame whose GPU time is that much (default 3 when set to 1)
    // over the running sum of the passes logs which passes grew ("[gpu-hitch]") - the GPU's side of a hitch,
    // which the CPU's `[hitch]` line only shows as fence-wait / present.
    static const float gpu_hitch_ms = [] { const char* e = std::getenv("VIBE_LOG_GPU_HITCH"); if (!e || !*e) return 0.0f; const float v = float(std::atof(e)); return v <= 1.0f ? 3.0f : v; }();
    if (gpu_hitch_ms > 0.0f && n >= 2 && ts[n - 1] > ts[0] && frame_number_ > 300) {
        float ema_sum = 0.0f;
        for (uint32_t k = 0; k < prof_ema_count_; ++k) ema_sum += prof_ema_[k].ms;
        const float raw_sum = float(double(ts[n - 1] - ts[0]) * double(gpu_timestamp_period_ns_) * 1e-6);
        if (raw_sum > ema_sum + gpu_hitch_ms) {
            std::string s;
            char b[96];
            for (uint32_t i = 1; i < n; ++i) {
                const float ms = ts[i] > ts[i - 1] ? float(double(ts[i] - ts[i - 1]) * double(gpu_timestamp_period_ns_) * 1e-6) : 0.0f;
                float ema = 0.0f;
                for (uint32_t k = 0; k < prof_ema_count_; ++k) if (std::strcmp(prof_ema_[k].name, prof_names_[slot][i]) == 0) { ema = prof_ema_[k].ms; break; }
                if (ms - ema >= 0.4f) { std::snprintf(b, sizeof(b), " %s %.1f (%+.1f)", prof_names_[slot][i], double(ms), double(ms - ema)); s += b; }
            }
            log::warnf("[gpu-hitch] frame %llu: GPU %.1f ms against %.1f:%s", static_cast<unsigned long long>(frame_number_), double(raw_sum), double(ema_sum), s.c_str());
        }
    }
    // A pass that did not run this frame counts as 0 for it (it used to keep its last value
    // for ever: a pass run once stayed in the sum, one run every other frame counted double).
    bool seen[kProfMaxMarks] = {};
    for (uint32_t i = 1; i < n; ++i) {
        const char* nm = prof_names_[slot][i];
        float ms = (ts[i] > ts[i - 1])
            ? static_cast<float>(double(ts[i] - ts[i - 1]) *
                                 double(gpu_timestamp_period_ns_) * 1e-6)
            : 0.0f;
        uint32_t k = 0;
        for (; k < prof_ema_count_; ++k)
            if (std::strcmp(prof_ema_[k].name, nm) == 0) break;
        if (k == prof_ema_count_) {
            if (prof_ema_count_ >= kProfMaxMarks) continue;
            seen[prof_ema_count_] = true;
            prof_ema_[prof_ema_count_++] = { nm, ms };
        } else {
            // (a mark used twice in a frame adds up)
            prof_ema_[k].ms = seen[k] ? prof_ema_[k].ms + ms * 0.1f : prof_ema_[k].ms * 0.9f + ms * 0.1f;
            seen[k] = true;
        }
    }
    for (uint32_t k = 0; k < prof_ema_count_; ++k)
        if (!seen[k]) prof_ema_[k].ms *= 0.9f;
}

void VulkanEngine::prof_log() {
    if (prof_ema_count_ == 0) return;
    std::string s = "gpu-passes";
    char buf[96];
    float total = 0.0f;
    for (uint32_t k = 0; k < prof_ema_count_; ++k) {
        total += prof_ema_[k].ms;
        if (prof_ema_[k].ms < 0.05f) continue;
        std::snprintf(buf, sizeof(buf), " %s=%.2f", prof_ema_[k].name, prof_ema_[k].ms);
        s += buf;
    }
    std::snprintf(buf, sizeof(buf), " | sum=%.2f", total);
    s += buf;
    log::info(s.c_str());
    prims::log_line();
}

void VulkanEngine::destroy_gpu_query_pool() {
    prims::destroy(device_);
    if (prof_pool_) {
        vkDestroyQueryPool(device_, prof_pool_, nullptr);
        prof_pool_ = VK_NULL_HANDLE;
    }
    if (gpu_query_pool_) {
        vkDestroyQueryPool(device_, gpu_query_pool_, nullptr);
        gpu_query_pool_ = VK_NULL_HANDLE;
    }
    gpu_query_recorded_mask_ = 0;
}

void VulkanEngine::read_gpu_timestamps_for_slot(uint32_t slot) {
    // Skip until this slot has been written at least once (first
    // kFrameOverlap frames). The mask bit goes high when draw() records
    // the timestamps for this slot; it stays high for the engine's
    // lifetime since we always re-record each frame.
    if (!gpu_query_pool_) return;
    if ((gpu_query_recorded_mask_ & (uint64_t{1} << slot)) == 0) return;

    // draw() only writes the Scene begin/end pair (kStageScene*2,
    // +1) — TLAS/Taa/BlitUi slots are reset but never written. The
    // earlier code queried all kQueriesPerFrame at once; the 6
    // unwritten queries are "unavailable" so vkGetQueryPoolResults
    // returned VK_NOT_READY and we bailed EVERY frame → the HUD
    // permanently showed 0.00 ms and the TDR watchdog could never
    // fire. Query ONLY the 2 Scene timestamps that are actually
    // written. base_scene = slot's Scene-pair start index.
    const uint32_t base_scene = slot *
        static_cast<uint32_t>(kQueriesPerFrame) +
        static_cast<uint32_t>(kStageScene) * 2u;
    uint64_t ts2[2] = {};
    VkResult r = vkGetQueryPoolResults(device_, gpu_query_pool_,
                                        base_scene, 2,
                                        sizeof(ts2), ts2, sizeof(uint64_t),
                                        VK_QUERY_RESULT_64_BIT);
    if (r != VK_SUCCESS) return;

    float scene_ms = 0.0f;
    if (ts2[1] > ts2[0]) {
        scene_ms = static_cast<float>(
            static_cast<double>(ts2[1] - ts2[0]) *
            static_cast<double>(gpu_timestamp_period_ns_) * 1.0e-6);
    }
    // TLAS/Taa/BlitUi stages aren't individually instrumented yet —
    // the Scene pair brackets the whole frame command buffer, so
    // scene_ms IS the total frame GPU time. Report 0 for the others.
    float tlas_ms    = 0.0f;
    float taa_ms     = 0.0f;
    float blit_ui_ms = 0.0f;
    // EMA so a single spike doesn't dominate the HUD readout. The
    // raw-frame TDR check uses the un-smoothed total below.
    auto ema = [](float prev, float cur) {
        return (prev <= 0.0f) ? cur : (prev * 0.85f + cur * 0.15f);
    };
    gpu_timers_.tlas_ms    = ema(gpu_timers_.tlas_ms,    tlas_ms);
    gpu_timers_.scene_ms   = ema(gpu_timers_.scene_ms,   scene_ms);
    gpu_timers_.taa_ms     = ema(gpu_timers_.taa_ms,     taa_ms);
    gpu_timers_.blit_ui_ms = ema(gpu_timers_.blit_ui_ms, blit_ui_ms);

    float total_raw = tlas_ms + scene_ms + taa_ms + blit_ui_ms;
    // Windows TDR is ~2 s per submit. Warn at 1.5 s so we have signal
    // BEFORE the device-lost fires. Use the raw single-frame total,
    // not the EMA — a single 1.8 s frame will still TDR even if the
    // average is fine.
    if (total_raw > 1500.0f) {
        log::warnf("[gpu-watchdog] frame GPU=%.0f ms (tlas=%.0f scene=%.0f "
                   "taa=%.0f blit=%.0f) — approaching Windows TDR (2000 ms). "
                   "Lower render scale / disable RT to recover.",
                   total_raw, tlas_ms, scene_ms, taa_ms, blit_ui_ms);
    }
}

void VulkanEngine::init_readback_buffer() {
    readback_size_ = static_cast<VkDeviceSize>(swapchain_extent_.width) *
                     swapchain_extent_.height * 4;
    VkBufferCreateInfo bci{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .pNext = nullptr, .flags = 0,
        .size = readback_size_,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0, .pQueueFamilyIndices = nullptr,
    };
    VmaAllocationCreateInfo aci{};
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT;
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    vk_check(vmaCreateBuffer(allocator_, &bci, &aci,
                             &readback_buffer_, &readback_alloc_, nullptr),
             "vmaCreateBuffer readback");
    log::infof("readback buffer allocated (%llu bytes)",
               static_cast<unsigned long long>(readback_size_));
}

void VulkanEngine::destroy_readback_buffer() {
    if (readback_buffer_) {
        vmaDestroyBuffer(allocator_, readback_buffer_, readback_alloc_);
        readback_buffer_ = VK_NULL_HANDLE;
        readback_alloc_ = nullptr;
        readback_size_ = 0;
    }
}

} // namespace vibe

namespace vibe {
// Upscaler / frame generation for the detected GPU (when 'upscaler_auto').
// Runs after load_settings: the saved choice is overridden per vendor so a
// config moved between machines still gets the right path.
void VulkanEngine::apply_vendor_upscaler_defaults() {
    const bool nv = gpu_vendor_ == GpuVendor::Nvidia;
    if (rt_.upscaler_auto) {
        if (nv && dlss_->supported) {
            rt_.fsr2_enabled = true;
            rt_.fsr_backend = 2;          // DLSS (+ RR / DLSS-G as configured)
            log::info("[upscaler] auto: NVIDIA -> DLSS");
        } else {
            rt_.fsr2_enabled = true;
            rt_.fsr_backend = 1;          // FSR 3.1 (ffx-api)
            rt_.dlss_rr = false;
            // Frame generation wish carries over between vendors.
            if (rt_.dlss_fg > 0) rt_.fg_enabled = true;
            log::infof("[upscaler] auto: %s -> FSR 3.1%s", nv ? "NVIDIA without DLSS" : "non-NVIDIA",
                       rt_.fg_enabled ? " + FSR frame generation" : "");
        }
    }
    // What the settings ask for against what this exe can run (engine/upscale_plan.h): an exe built without
    // the upscaler SDKs drew a small picture for an upscaler that was not there ("very blocky", 2026-12-06).
    if (!rt_.fsr2_enabled) return;
#ifdef VIBE_HAVE_FSR2
    const bool fsr2_ok = true;
#else
    const bool fsr2_ok = false;
#endif
    const int asked = rt_.fsr_backend;
    const bool t_none = std::getenv("VIBE_TEST_NO_UPSCALER") != nullptr;   // VIBE_TEST_NO_UPSCALER=1: as an exe built without any upscaler (the fallback: full size, plain anti-aliasing)
    const int runs = t_none ? upscale_plan::kNone
                            : upscale_plan::resolve(asked, fsr3_dll_usable(), fsr2_ok, nv && dlss_->supported);
    if (runs == upscale_plan::kNone) {
        fsr3_->no_upscaler = true;
        rt_.fsr2_enabled = false;     // (for this run: no sub-pixel motion, no texture bias meant for an upscaler)
        log::warn("[upscaler] THIS BUILD HAS NO UPSCALER (built without external/FidelityFX-SDK, or its DLLs are not next to "
                  "the exe): the world is drawn at the window's full size without one - slower, and edges show their steps");
    } else if (asked != 2 && runs != asked) {     // (DLSS that cannot run falls to FSR 2 in frame.cpp, as before)
        rt_.fsr_backend = runs;
        log::warnf("[upscaler] FSR %d cannot run in this build - FSR %d instead", asked == 1 ? 3 : 2, runs == 1 ? 3 : 2);
    }
}

// AMD Anti-Lag 2: once per frame before input / simulation (INPUT stage)
// and right before present (PRESENT stage), with the same frame index.
void VulkanEngine::anti_lag_mark(bool present_stage) {
    if (!anti_lag_fn_) return;
    VkAntiLagPresentationInfoAMD pi{};
    pi.sType = VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD;
    pi.stage = present_stage ? VK_ANTI_LAG_STAGE_PRESENT_AMD : VK_ANTI_LAG_STAGE_INPUT_AMD;
    pi.frameIndex = frame_number_;
    VkAntiLagDataAMD d{};
    d.sType = VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD;
    // OFF while FSR 3's frame-generation swapchain is in use: Anti-Lag paces by the presents it
    // sees, and the SDK's Vulkan swapchain does not tell it which of them are generated (its DX12
    // swapchain does) - it would pace the game against twice the frames it rendered.
    d.mode = (rt_.anti_lag && !fsr3_->swapchain_active) ? VK_ANTI_LAG_MODE_ON_AMD : VK_ANTI_LAG_MODE_OFF_AMD;
    d.maxFPS = 0;
    d.pPresentationInfo = &pi;
    anti_lag_fn_(device_, &d);
}
}  // namespace vibe
