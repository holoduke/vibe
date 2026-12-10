// Phase 3 of the deferred-render migration: a fullscreen lighting pass
// that reads the G-buffer + depth + the existing scene UBO/TLAS and
// writes lit colour to staging_color_image_. compose.frag picks
// scene_color vs staging_color at composite-time via the
// deferred_lighting_active_ runtime toggle — default OFF, so the
// existing forward path is byte-identical until Phase 4 promotes the
// deferred output to the canonical scene_color writer.

#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/svgf.h"
#include "engine/vk_engine/state/clutter_shadow.h"
#include "engine/vk_engine/state/clouds.h"
#include "engine/vk_engine/state/sun_shadow.h"
#include "engine/vk_engine/state/atmosphere.h"
#include "engine/vk_engine/state/lights.h"
#include "engine/vk_engine/render/light_vis_lamps.h"
#include "engine/vk_engine/render/lamp_denoise.h"
#include "engine/vk_pipelines.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace vibe {

VkImageView terrain_hit_view();      // (terrain_water_pass.cpp)

// Mirrors the layout of the shader's PC block (std430 packed under push
// constant rules). Total 192 B — under the 256 B threshold all desktop
// GPUs expose.
struct DeferredLightingPC {
    glm::mat4 inv_vp;
    // Previous frame's view-proj — the GI temporal accumulator
    // reprojects each pixel's world position into last frame's screen
    // to fetch its history (in-shader reprojection; static geometry
    // needs no motion-vector plumbing).
    glm::mat4 prev_vp;
    glm::vec4 light_pos[4];   // .xyz pos, .w radius (m); .w == 0 disables
    glm::vec4 light_col[4];   // .rgb colour, .a intensity multiplier
};
static_assert(sizeof(DeferredLightingPC) == 256,
              "DeferredLightingPC layout mismatch — check std140 expectations");


void VulkanEngine::init_deferred_lighting() {
    deferred_desc_sig_ = 0;   // handles may be recreated (even at the same address)
    init_radiance_cache();   // bindings 16-18
    // Descriptor set layout: scene UBO + TLAS + gbuffer0 + gbuffer1 +
    // depth + sun_shadow. Six bindings, all fragment-stage. Reuses the
    // same binding numbers the shader declares.
    {
        // Bindings 0..8. Binding 8 is u_svgf_gi — cube.frag's raw GI
        // output (pre-denoise). Sampling it lets the deferred shader
        // reuse cube.frag's material-aware multi-bounce GI instead of
        // its own 4-ray approximation, closing most of the remaining
        // SAD gap on indoor / shadow-side surfaces. Image is in GENERAL
        // layout when cube.frag writes via imageStore — sampler2D reads
        // are allowed from GENERAL.
        VkDescriptorSetLayoutBinding b[49]{};
        b[0].binding = 0;
        b[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        b[0].descriptorCount = 1;
        b[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        b[1].binding = 1;
        b[1].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        b[1].descriptorCount = 1;
        b[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        for (int i = 2; i < 9; ++i) {
            b[i].binding = i;
            b[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            b[i].descriptorCount = 1;
            b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        // 9/10: GI temporal-denoise history ping-pong (storage images,
        // GENERAL layout — read prev parity, write current parity).
        for (int i = 9; i < 11; ++i) {
            b[i].binding = i;
            b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            b[i].descriptorCount = 1;
            b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        // 11: per-pixel motion vectors (written by the world pass,
        // SHADER_READ_ONLY by the time deferred lighting runs). The GI
        // accumulator uses dilated motion magnitude to shorten history
        // on and around MOVING OBJECTS — camera reprojection alone
        // can't see them and their stale GI ghosted.
        b[11].binding = 11;
        b[11].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[11].descriptorCount = 1;
        b[11].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        // 12/13: fast (3-frame) GI luminance history ping-pong — the
        // fast/slow divergence detector that kills lighting-change
        // ghosts (moving crate shadows) the slow accumulator drags.
        for (int i = 12; i < 14; ++i) {
            b[i].binding = i;
            b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            b[i].descriptorCount = 1;
            b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        // 14: small-object (flowers / ferns / clutter) sun shadow map.
        b[14].binding = 14;
        b[14].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[14].descriptorCount = 1;
        b[14].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        // 15: terrain aux bake (curvature, sky-vis) - horizon AO on terrain.
        b[15].binding = 15;
        b[15].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[15].descriptorCount = 1;
        b[15].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        for (int i = 16; i < 19; ++i) {   // radiance cache keys / acc / res
            b[i].binding = uint32_t(i);
            b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            b[i].descriptorCount = 1;
            b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        b[19] = b[15];            // foliage atlas (leaf cut-outs for shadow rays)
        b[19].binding = 19;
        b[20] = b[15];            // whole-map terrain sun shadow (sun_horizon.cpp)
        b[20].binding = 20;
        b[21] = b[15];            // baked terrain height (lawn blade roots)
        b[21].binding = 21;
        b[22] = b[15];            // grass mask
        b[22].binding = 22;
        b[23] = b[15];            // sunlight through the cloud layer
        b[23].binding = 23;
        b[24] = b[15];            // the sky-view LUT: what the haze of distance fades into (ground_haze.glsl)
        b[24].binding = 24;
        // 25: the TLAS instances' materials table, 26: the lamp list, 27: the albedo textures
        // (the lighting ports: light_port.cpp)
        b[25] = b[16]; b[25].binding = 25;
        b[26] = b[16]; b[26].binding = 26;
        b[27] = b[15]; b[27].binding = 27; b[27].descriptorCount = uint32_t(kTextureCount);
        b[28] = b[15]; b[28].binding = 28;     // last frame's lit picture (the screen march)
        b[29] = b[15]; b[29].binding = 29;     // the wind sea's FFT cascades (water_sim.cpp): the reflected caustics
        b[30] = b[16]; b[30].binding = 30;     // the ground effects' block: the decals (ground_fx.cpp, shaders/ground_decals.glsl)
        b[31] = b[16]; b[31].binding = 31;     // the light list's neighbour reuse: last frame's picks (lights.cpp light_reuse_buffer)
        b[32] = b[9]; b[32].binding = 32;      // the terrain hit record: the water over an object in it (terrain_water_pass.cpp, 2026-12-01)
        // 33..42: the visibility pass (light_vis.cpp): its pictures (33..36 read here, 37..40 and 42 its own) and its tile list (41).
        // Its compute passes use this set and this layout, so every binding is open to the compute stage too.
        for (int i = 33; i < 41; ++i) { b[i] = b[9]; b[i].binding = uint32_t(i); }
        b[41] = b[16]; b[41].binding = 41;
        b[42] = b[9]; b[42].binding = 42;
        b[43] = b[9]; b[43].binding = 43;      // (the lamps' pick of each 2 x 2's traced pixel, rgba32ui, and its sprites' sum: light_vis_pick.comp)
        b[44] = b[9]; b[44].binding = 44;
        // 45..48: the lamps' shadow filter (lamp_denoise.cpp): the lighting pass's record, the two histories, the lit picture
        for (int i = 45; i < 49; ++i) { b[i] = b[9]; b[i].binding = uint32_t(i); }
        for (auto& e : b) e.stageFlags |= VK_SHADER_STAGE_COMPUTE_BIT;
        VkDescriptorSetLayoutCreateInfo dlci{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .bindingCount = 49, .pBindings = b,
        };
        vk_check(vkCreateDescriptorSetLayout(device_, &dlci, nullptr,
                                              &deferred_lighting_desc_layout_),
                 "deferred lighting desc layout");
    }

    // Pipeline layout. Push constant = inverse-VP (64 B) + 4 light_pos
    // vec4 (64 B) + 4 light_col vec4 (64 B) = 192 B total. Vulkan
    // guarantees 128 B minimum; modern desktop GPUs all expose ≥ 256 B,
    // so 192 is safe. (No fallback path — if the device can't take it
    // the pipeline create will report it.)
    {
        VkPushConstantRange pc{};
        pc.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;      // (compute: the visibility pass, light_vis.cpp)
        pc.offset = 0;
        pc.size = sizeof(DeferredLightingPC);
        VkPipelineLayoutCreateInfo plci{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .setLayoutCount = 1, .pSetLayouts = &deferred_lighting_desc_layout_,
            .pushConstantRangeCount = 1, .pPushConstantRanges = &pc,
        };
        vk_check(vkCreatePipelineLayout(device_, &plci, nullptr,
                                         &deferred_lighting_pipeline_layout_),
                 "deferred lighting pipeline layout");
    }

    // Descriptor pool + set.
    {
        VkDescriptorPoolSize sizes[] = {
            { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,             1 },
            { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1 },
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     23 + uint32_t(kTextureCount) },
            { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              24 },
            { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             8 },
        };
        VkDescriptorPoolCreateInfo pci{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .pNext = nullptr, .flags = 0,
            .maxSets = 1,
            .poolSizeCount = 5, .pPoolSizes = sizes,
        };
        vk_check(vkCreateDescriptorPool(device_, &pci, nullptr,
                                         &deferred_lighting_desc_pool_),
                 "deferred lighting desc pool");
        VkDescriptorSetAllocateInfo dsai{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .pNext = nullptr,
            .descriptorPool = deferred_lighting_desc_pool_,
            .descriptorSetCount = 1,
            .pSetLayouts = &deferred_lighting_desc_layout_,
        };
        vk_check(vkAllocateDescriptorSets(device_, &dsai,
                                           &deferred_lighting_desc_set_),
                 "deferred lighting alloc desc set");
        ground_fx_bind_deferred();      // (binding 30: the ground effects' block - ground_fx.cpp; init_ground_fx ran before)
    }

    // Pipeline.
    {
        std::string sd = VIBE_SHADER_DIR;
        deferred_lighting_vert_ = vkpipe::load_shader_module(
            device_, sd + "/deferred_lighting.vert.spv");
        deferred_lighting_frag_ = vkpipe::load_shader_module(
            device_, sd + (g_rt.pos_fetch ? "/deferred_lighting_pf.frag.spv" : "/deferred_lighting.frag.spv"));   // (_pf: reads hit triangles' corners - light_port.cpp)

        vkpipe::GraphicsPipelineConfig cfg{};
        cfg.vert = deferred_lighting_vert_;
        cfg.frag = deferred_lighting_frag_;
        cfg.layout = deferred_lighting_pipeline_layout_;
        cfg.color_formats = { scene_color_format_ };  // writes staging
        cfg.depth_format  = VK_FORMAT_UNDEFINED;
        cfg.depth_test    = false;
        cfg.depth_write   = false;
        cfg.cull          = VK_CULL_MODE_NONE;
        cfg.vbindings.clear();
        cfg.vattrs.clear();
        vkpipe::build_graphics_pipeline_startup(device_, cfg, &deferred_lighting_pipeline_);     // (set at the end of init: vk_pipelines.h "the start's own builds")
    }

    log::info("[deferred] lighting pass initialised "
              "(staging buffer + pipeline ready; default = deferred ON)");
}

void VulkanEngine::destroy_deferred_lighting() {
    destroy_radiance_cache();
    light_port_destroy(allocator_);
    light_vis_destroy(device_, allocator_);
    lamp_dn_destroy(device_, allocator_);
    if (deferred_lighting_pipeline_) {
        vkDestroyPipeline(device_, deferred_lighting_pipeline_, nullptr);
        deferred_lighting_pipeline_ = VK_NULL_HANDLE;
    }
    if (deferred_lighting_pipeline_layout_) {
        vkDestroyPipelineLayout(device_,
                                deferred_lighting_pipeline_layout_, nullptr);
        deferred_lighting_pipeline_layout_ = VK_NULL_HANDLE;
    }
    if (deferred_lighting_vert_) {
        vkDestroyShaderModule(device_, deferred_lighting_vert_, nullptr);
        deferred_lighting_vert_ = VK_NULL_HANDLE;
    }
    if (deferred_lighting_frag_) {
        vkDestroyShaderModule(device_, deferred_lighting_frag_, nullptr);
        deferred_lighting_frag_ = VK_NULL_HANDLE;
    }
    if (deferred_lighting_desc_pool_) {
        vkDestroyDescriptorPool(device_,
                                deferred_lighting_desc_pool_, nullptr);
        deferred_lighting_desc_pool_ = VK_NULL_HANDLE;
        deferred_lighting_desc_set_ = VK_NULL_HANDLE;
    }
    if (deferred_lighting_desc_layout_) {
        vkDestroyDescriptorSetLayout(device_,
                                     deferred_lighting_desc_layout_, nullptr);
        deferred_lighting_desc_layout_ = VK_NULL_HANDLE;
    }
}

void VulkanEngine::render_deferred_lighting(VkCommandBuffer cmd) {
    if (!deferred_lighting_pipeline_) return;
    if (!deferred_lighting_active_) return;     // toggle off — skip pass entirely

    // The visibility pass's pictures for this frame's mode and render size (light_vis.cpp; made again only when
    // one of the two changed).
    if (light_vis_stale(render_extent_)) {
        wait_gpu_frames_idle();
        light_vis_prepare(device_, allocator_, cmd, pipeline_cache_,
                          deferred_lighting_pipeline_layout_, render_extent_);
    }
    if (lamp_dn_stale(render_extent_)) {      // (the lamps' shadow filter's pictures: lamp_denoise.cpp)
        wait_gpu_frames_idle();
        lamp_dn_prepare(device_, allocator_, cmd, pipeline_cache_, deferred_lighting_pipeline_layout_, render_extent_);
    }
    // Refresh descriptor set every frame (cheap — 6 writes). Could be
    // pinned at staging-target recreate; doing it every frame keeps
    // resize / swap-chain paths trivially correct.
    {
        VkDescriptorBufferInfo scene_bi{ scene_ubo_buffer_, 0, VK_WHOLE_SIZE };
        VkWriteDescriptorSetAccelerationStructureKHR tlas_w{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
            .pNext = nullptr,
            .accelerationStructureCount = 1, .pAccelerationStructures = &tlas_,
        };
        VkDescriptorImageInfo g0_ii{ linear_sampler_, gbuffer0_view_,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo g1_ii{ linear_sampler_, gbuffer1_view_,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo dep_ii{ linear_sampler_, depth_view_,
                                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo ss_ii{ linear_sampler_, sun_->shadow_view,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo sc_ii{ linear_sampler_, scene_color_view_,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        // Terrain shadow bake — falls back to gbuffer1 view if unset
        // (e.g. on terrain-less scenes); the shader gates the sample on
        // material_id == 3 anyway, so the bound texture is never read
        // off-terrain. linear_sampler_ matches cube.frag's 5x5 PCF.
        VkImageView terr_v = terrain_shadow_view_ ? terrain_shadow_view_
                                                   : gbuffer1_view_;
        VkDescriptorImageInfo ts_ii{ linear_sampler_, terr_v,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        // SVGF GI image — cube.frag writes raw GI via imageStore in
        // VK_IMAGE_LAYOUT_GENERAL. Sampling a GENERAL-layout image as
        // sampler2D is permitted by the spec when the image was created
        // with both STORAGE and SAMPLED usage bits, which init_svgf_targets
        // does (setup.cpp ~1498). Falls back to gbuffer1 view if missing
        // so the descriptor stays valid for early-init crashes.
        VkImageView svgf_v = svgf_->gi_view ? svgf_->gi_view : gbuffer1_view_;
        VkDescriptorImageInfo svgf_ii{ linear_sampler_, svgf_v,
                                       VK_IMAGE_LAYOUT_GENERAL };
        VkDescriptorImageInfo gih0_ii{ VK_NULL_HANDLE,
                                       deferred_gi_hist_view_[0],
                                       VK_IMAGE_LAYOUT_GENERAL };
        VkDescriptorImageInfo gih1_ii{ VK_NULL_HANDLE,
                                       deferred_gi_hist_view_[1],
                                       VK_IMAGE_LAYOUT_GENERAL };
        VkDescriptorImageInfo mot_ii{ linear_sampler_, motion_vec_view_,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo gif0_ii{ VK_NULL_HANDLE,
                                       deferred_gi_fast_view_[0],
                                       VK_IMAGE_LAYOUT_GENERAL };
        VkDescriptorImageInfo gif1_ii{ VK_NULL_HANDLE,
                                       deferred_gi_fast_view_[1],
                                       VK_IMAGE_LAYOUT_GENERAL };
        VkWriteDescriptorSet w[32]{};
        w[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[0].dstSet = deferred_lighting_desc_set_; w[0].dstBinding = 0;
        w[0].descriptorCount = 1;
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[0].pBufferInfo = &scene_bi;
        w[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[1].pNext = &tlas_w;
        w[1].dstSet = deferred_lighting_desc_set_; w[1].dstBinding = 1;
        w[1].descriptorCount = 1;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        for (int i = 2; i < 9; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = deferred_lighting_desc_set_; w[i].dstBinding = i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        }
        w[2].pImageInfo = &g0_ii;
        w[3].pImageInfo = &g1_ii;
        w[4].pImageInfo = &dep_ii;
        w[5].pImageInfo = &ss_ii;
        w[6].pImageInfo = &sc_ii;
        w[7].pImageInfo = &ts_ii;
        w[8].pImageInfo = &svgf_ii;
        for (int i = 9; i < 11; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = deferred_lighting_desc_set_; w[i].dstBinding = i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        }
        w[9].pImageInfo  = &gih0_ii;
        w[10].pImageInfo = &gih1_ii;
        w[11].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[11].dstSet = deferred_lighting_desc_set_; w[11].dstBinding = 11;
        w[11].descriptorCount = 1;
        w[11].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[11].pImageInfo = &mot_ii;
        for (int i = 12; i < 14; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = deferred_lighting_desc_set_; w[i].dstBinding = i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        }
        w[12].pImageInfo = &gif0_ii;
        w[13].pImageInfo = &gif1_ii;
        VkDescriptorImageInfo cs_ii{ clutter_->shadow_sampler ? clutter_->shadow_sampler : linear_sampler_,
                                     clutter_->shadow_array_view ? clutter_->shadow_array_view : sun_->shadow_view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w[14].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[14].dstSet = deferred_lighting_desc_set_; w[14].dstBinding = 14;
        w[14].descriptorCount = 1;
        w[14].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[14].pImageInfo = &cs_ii;
        VkDescriptorImageInfo aux_ii{ terrain_aux_sampler_ ? terrain_aux_sampler_ : linear_sampler_,
                                      terrain_aux_view_ ? terrain_aux_view_ : clutter_->shadow_view,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w[15] = w[14];
        w[15].dstBinding = 15;
        w[15].pImageInfo = &aux_ii;
        VkDescriptorImageInfo leaf_ii{ texture_sampler_, albedo_textures_[kTexLeaf].view,
                                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w[19] = w[14];
        w[19].dstBinding = 19;
        w[19].pImageInfo = &leaf_ii;
        VkDescriptorImageInfo hz_ii{ sun_->horizon_sampler ? sun_->horizon_sampler : linear_sampler_,
                                     sun_->horizon_view ? sun_->horizon_view : aux_ii.imageView,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w[20] = w[14];
        w[20].dstBinding = 20;
        w[20].pImageInfo = &hz_ii;
        VkDescriptorImageInfo lh_ii{ terrain_height_full_sampler_ ? terrain_height_full_sampler_ : linear_sampler_,
                                     terrain_height_full_view_ ? terrain_height_full_view_ : aux_ii.imageView,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo gm_ii{ linear_sampler_, grass_mask_.view ? grass_mask_.view : aux_ii.imageView,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w[21] = w[14]; w[21].dstBinding = 21; w[21].pImageInfo = &lh_ii;
        w[22] = w[14]; w[22].dstBinding = 22; w[22].pImageInfo = &gm_ii;
        init_cloud_shadow_map();
        VkDescriptorImageInfo cloud_sh_ii{ cloud_->shadow_sampler, cloud_->shadow_map.view, VK_IMAGE_LAYOUT_GENERAL };
        w[23] = w[14]; w[23].dstBinding = 23; w[23].pImageInfo = &cloud_sh_ii;
        // (the atmosphere's pictures are made after this pass is set up: until then any picture -
        //  the shader does not read it while scene.atmo_params.x is 0)
        const bool sky_ok = atmo_ && atmo_->sky.view != VK_NULL_HANDLE;
        VkDescriptorImageInfo sky_ii{ sky_ok ? atmo_->sampler : linear_sampler_, sky_ok ? atmo_->sky.view : aux_ii.imageView,
                                      sky_ok ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w[24] = w[14]; w[24].dstBinding = 24; w[24].pImageInfo = &sky_ii;
        // The lighting ports (light_port.cpp): 25 the materials table, 26 the lamp list, 27 the albedo textures.
        VkDescriptorBufferInfo mat_bi{ materials_buffer_ ? materials_buffer_ : rc_buf_[0], 0, VK_WHOLE_SIZE };
        VkBuffer lamp_b = light_port_lamp_buffer(allocator_);
        VkDescriptorBufferInfo lamp_bi{ lamp_b ? lamp_b : rc_buf_[0], 0, VK_WHOLE_SIZE };
        VkDescriptorImageInfo alb_ii[kTextureCount];
        for (int t = 0; t < kTextureCount; ++t)
            alb_ii[t] = { texture_sampler_, tex_stream_tail_view(t) ? tex_stream_tail_view(t)      // (a streamed slot: the view that stays - tex_stream_gpu.cpp)
                          : albedo_textures_[t].view ? albedo_textures_[t].view : leaf_ii.imageView,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w[25].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[25].dstSet = deferred_lighting_desc_set_; w[25].dstBinding = 25;
        w[25].descriptorCount = 1; w[25].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[25].pBufferInfo = &mat_bi;
        w[26] = w[25]; w[26].dstBinding = 26; w[26].pBufferInfo = &lamp_bi;
        VkBuffer reuse_b = light_reuse_buffer(allocator_, render_extent_);      // (w[30] is binding 31: the neighbour reuse - lights.cpp)
        VkDescriptorBufferInfo reuse_bi{ reuse_b ? reuse_b : rc_buf_[0], 0, VK_WHOLE_SIZE };
        w[30] = w[25]; w[30].dstBinding = 31; w[30].pBufferInfo = &reuse_bi;
        w[27] = w[14]; w[27].dstBinding = 27; w[27].descriptorCount = uint32_t(kTextureCount); w[27].pImageInfo = alb_ii;
        VkDescriptorImageInfo prev_ii{ linear_sampler_, light_port_prev_lit() ? light_port_prev_lit() : gbuffer0_view_,
                                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w[28] = w[14]; w[28].dstBinding = 28; w[28].pImageInfo = &prev_ii;
        VkImageView wv = VK_NULL_HANDLE; VkSampler ws = VK_NULL_HANDLE;
        water_sim_grad_view(wv, ws);      // (the reflected caustics: water_sim.cpp)
        VkDescriptorImageInfo wgrad_ii{ ws ? ws : linear_sampler_, wv ? wv : cs_ii.imageView, wv ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        w[29] = w[14]; w[29].dstBinding = 29; w[29].pImageInfo = &wgrad_ii;
        // (32: the terrain hit record - the water pass leaves its light over an object in the water there; any
        //  storage image until the terrain passes exist: the shader checks a frame stamp before using it)
        VkImageView hitv = terrain_hit_view();
        VkDescriptorImageInfo hit_ii{ VK_NULL_HANDLE, hitv ? hitv : deferred_gi_hist_view_[0], VK_IMAGE_LAYOUT_GENERAL };
        w[31] = w[9]; w[31].dstBinding = 32; w[31].pImageInfo = &hit_ii;
        VkDescriptorBufferInfo rc_bi[3];
        for (int i = 0; i < 3; ++i) {
            rc_bi[i] = { rc_buf_[i], 0, VK_WHOLE_SIZE };
            w[16 + i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[16 + i].dstSet = deferred_lighting_desc_set_;
            w[16 + i].dstBinding = uint32_t(16 + i);
            w[16 + i].descriptorCount = 1;
            w[16 + i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[16 + i].pBufferInfo = &rc_bi[i];
        }
        // Only when a bound handle changed (resize, TLAS rebuild, aux re-bake):
        // 19 descriptor writes every frame were pure CPU overhead.
        uint64_t sig = 1469598103934665603ull;
        for (int i = 0; i < 32; ++i) {
            uint64_t h = w[i].pImageInfo ? uint64_t(reinterpret_cast<uintptr_t>(w[i].pImageInfo->imageView)) ^
                                           (uint64_t(reinterpret_cast<uintptr_t>(w[i].pImageInfo->sampler)) << 1)
                       : w[i].pBufferInfo ? uint64_t(reinterpret_cast<uintptr_t>(w[i].pBufferInfo->buffer))
                       : uint64_t(reinterpret_cast<uintptr_t>(tlas_));
            sig = (sig ^ h) * 1099511628211ull;
        }
        for (int t = 0; t < kTextureCount; ++t)       // (the albedo textures are swapped at run time: seasons, the vegetation shade)
            sig = (sig ^ uint64_t(reinterpret_cast<uintptr_t>(alb_ii[t].imageView))) * 1099511628211ull;
        // (33..42: the visibility pass's pictures and tile list - light_vis.cpp)
        VkImageView lv_views[9]; VkBuffer lv_list = VK_NULL_HANDLE;
        light_vis_bindings(lv_views, lv_list);
        VkDescriptorImageInfo lv_ii[9];
        VkDescriptorBufferInfo lv_bi{ lv_list, 0, VK_WHOLE_SIZE };
        VkWriteDescriptorSet lw[12]{};
        for (int i = 0; i < 9; ++i) {
            lv_ii[i] = { VK_NULL_HANDLE, lv_views[i], VK_IMAGE_LAYOUT_GENERAL };
            lw[i] = w[9]; lw[i].dstBinding = uint32_t(i < 8 ? 33 + i : 42); lw[i].pImageInfo = &lv_ii[i];
            sig = (sig ^ uint64_t(reinterpret_cast<uintptr_t>(lv_views[i]))) * 1099511628211ull;
        }
        lw[9] = w[25]; lw[9].dstBinding = 41; lw[9].pBufferInfo = &lv_bi;
        VkImageView sel_views[2];      // (43, 44: the lamps' pick - render/light_vis_lamps.h)
        light_vis_pick_bindings(sel_views);
        VkDescriptorImageInfo sel_ii[2];
        for (int i = 0; i < 2; ++i) {
            sel_ii[i] = { VK_NULL_HANDLE, sel_views[i], VK_IMAGE_LAYOUT_GENERAL };
            lw[10 + i] = w[9]; lw[10 + i].dstBinding = uint32_t(43 + i); lw[10 + i].pImageInfo = &sel_ii[i];
            sig = (sig ^ uint64_t(reinterpret_cast<uintptr_t>(sel_views[i]))) * 1099511628211ull;
        }
        sig = (sig ^ uint64_t(reinterpret_cast<uintptr_t>(lv_list))) * 1099511628211ull;
        // (45..48: the lamps' shadow filter - lamp_denoise.cpp; 48 the lit picture itself, as a storage image)
        VkImageView dn_views[4];
        lamp_dn_bindings(dn_views);
        dn_views[3] = lamp_dn_active() ? staging_color_view_ : dn_views[1];
        VkDescriptorImageInfo dn_ii[4];
        VkWriteDescriptorSet dw[4]{};
        for (int i = 0; i < 4; ++i) {
            dn_ii[i] = { VK_NULL_HANDLE, dn_views[i], VK_IMAGE_LAYOUT_GENERAL };
            dw[i] = w[9]; dw[i].dstBinding = uint32_t(45 + i); dw[i].pImageInfo = &dn_ii[i];
            sig = (sig ^ uint64_t(reinterpret_cast<uintptr_t>(dn_views[i]))) * 1099511628211ull;
        }
        if (sig != deferred_desc_sig_) {
            wait_gpu_frames_idle();   // the in-flight frame may still use the set
            vkUpdateDescriptorSets(device_, 32, w, 0, nullptr);
            vkUpdateDescriptorSets(device_, 12, lw, 0, nullptr);
            vkUpdateDescriptorSets(device_, 4, dw, 0, nullptr);
            deferred_desc_sig_ = sig;
        }
    }

    // The visibility pass: the sun's shadow and the occlusion rays, before the lighting (light_vis.cpp). It needs
    // the two matrices of this pass's push constants; the whole block is pushed again below.
    {
        DeferredLightingPC lv_pc{};
        lv_pc.inv_vp = current_frame_view_.inv_vp;
        lv_pc.prev_vp = prev_view_proj_valid_ ? prev_view_proj_ : current_frame_view_.vp;
        if (light_vis_dispatch(cmd, deferred_lighting_pipeline_layout_, deferred_lighting_desc_set_, &lv_pc, sizeof(lv_pc), render_extent_))
            prof_mark(cmd, "light_vis");
    }
    // (the water pass's stores into the terrain hit record - binding 32 here - are read below)
    {
        VkMemoryBarrier hb{};
        hb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        hb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        hb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &hb, 0, nullptr, 0, nullptr);
    }
    lamp_dn_begin(cmd);      // (the lamps' shadow filter: this frame's record cleared - lamp_denoise.cpp)
    // Transition staging_color into COLOR_ATTACHMENT layout.
    vkinit::transition_image(cmd, staging_color_image_,
                              VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

    VkClearValue clear{};
    clear.color = { { 0.0f, 0.0f, 0.0f, 0.0f } };
    VkRenderingAttachmentInfo color_att{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .pNext = nullptr,
        .imageView = staging_color_view_,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .resolveMode = VK_RESOLVE_MODE_NONE,
        .resolveImageView = VK_NULL_HANDLE,
        .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = clear,
    };
    VkRenderingInfo ri{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .pNext = nullptr, .flags = 0,
        .renderArea = { {0, 0}, render_extent_ },
        .layerCount = 1, .viewMask = 0,
        .colorAttachmentCount = 1, .pColorAttachments = &color_att,
        .pDepthAttachment = nullptr, .pStencilAttachment = nullptr,
    };
    vkCmdBeginRendering(cmd, &ri);

    VkViewport vp{};
    vp.x = 0.0f; vp.y = 0.0f;
    vp.width  = static_cast<float>(render_extent_.width);
    vp.height = static_cast<float>(render_extent_.height);
    vp.minDepth = 0.0f; vp.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &vp);
    VkRect2D sc{ {0, 0}, render_extent_ };
    vkCmdSetScissor(cmd, 0, 1, &sc);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                       deferred_lighting_pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             deferred_lighting_pipeline_layout_, 0, 1,
                             &deferred_lighting_desc_set_, 0, nullptr);
    // Fill the push-constant struct: inverse-VP + active point lights.
    // Slots 0-1: explosions (see below). Lanterns: scene UBO lamp_lights[].
    DeferredLightingPC pcd{};
    pcd.inv_vp = current_frame_view_.inv_vp;
    pcd.prev_vp = prev_view_proj_valid_ ? prev_view_proj_
                                        : current_frame_view_.vp;
    // Slot 0 used to mirror the muzzle flash here - but the shader also
    // applies the UBO muzzle light (shadow-tested, gun-gated), so it was
    // lit twice, through walls, and blew the gun out. UBO light only now.
    // Slots 0-1: the 2nd and 3rd strongest explosions (the strongest is the
    // UBO muzzle_pos light, same scoring as update_scene_ubo). The shader
    // fires one RT shadow ray per light - several simultaneous explosions
    // (bomb runs, jet crashes) each light and shadow the scene.
    {
        struct Cand { float score; glm::vec3 pos; float inten, radius; };
        std::vector<Cand> cands;
        const glm::vec3 eye = player_.eye_position();
        for (const auto& e : explosions_) {
            if (e.t > 3.5f) continue;
            float inten = e.size * (e.t < 0.12f ? 70.0f : 22.0f * std::exp(-e.t * 1.2f));
            float radius = 170.0f * e.size;
            float d = glm::distance(eye, e.pos);
            cands.push_back({ inten * std::max(0.05f, 1.0f - d / (radius * 2.5f)),
                              e.pos + glm::vec3(0.0f, 9.0f * e.size, 0.0f), inten, radius });
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
        // The top one went to the UBO slot unless the muzzle flash beat it.
        const float muzzle_score = muzzle_flash_timer_ > 0.0f
            ? 2.2f * std::min(1.0f, muzzle_flash_timer_ / kMuzzleFlashDuration) * 0.05f : 0.0f;
        size_t first = (!cands.empty() && cands[0].score > muzzle_score) ? 1 : 0;
        for (int s = 0; s < 2 && first + size_t(s) < cands.size(); ++s) {
            const Cand& c = cands[first + size_t(s)];
            pcd.light_pos[s] = glm::vec4(c.pos, c.radius);
            pcd.light_col[s] = glm::vec4(1.0f, 0.52f, 0.20f, c.inten);
        }
        // (Road lanterns come from the scene UBO now - lamp_lights[] - so
        // explosions no longer switch them off.)
    }
    // Slots 2-3 of light_pos / light_col carry the clutter shadow light-VP
    // (columns 0-1 in light_pos, 2-3 in light_col; shader loop uses 0-1).
    pcd.light_pos[2] = clutter_->shadow_vp[0]; pcd.light_pos[3] = clutter_->shadow_vp[1];
    pcd.light_col[2] = clutter_->shadow_vp[2]; pcd.light_col[3] = clutter_->shadow_vp[3];
    vkCmdPushConstants(cmd, deferred_lighting_pipeline_layout_,
                       VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
                       0, sizeof(pcd), &pcd);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);

    // Leave staging in TRANSFER_SRC so the caller can blit it back into
    // scene_color (the canonical input to SVGF/TAA/compose). Earlier
    // versions transitioned to SHADER_READ_ONLY which silently produced
    // garbage in the downstream blit on NVIDIA — vkCmdBlitImage requires
    // a TRANSFER_SRC_OPTIMAL (or GENERAL) source layout.
    // THE LAMPS' SHADOW, FILTERED (lamp_denoise.cpp, lamp_shadow_dn.comp): the lit picture corrected in place first.
    if (lamp_dn_active()) {
        prof_mark(cmd, "deferred_lighting_main");
        vkinit::transition_image(cmd, staging_color_image_,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        lamp_dn_dispatch(cmd, deferred_lighting_pipeline_layout_, deferred_lighting_desc_set_, render_extent_);
        vkinit::transition_image(cmd, staging_color_image_,
                                  VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        prof_mark(cmd, "lamp_dn");
    } else
    vkinit::transition_image(cmd, staging_color_image_,
                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    // (the screen march's copy of this frame's lit picture, for the next frame: light_port.cpp)
    light_port_copy_lit(cmd, device_, allocator_, staging_color_image_, render_extent_, scene_color_format_);
}

} // namespace vibe
