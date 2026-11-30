// Sun shadow map pass — single-cascade ortho frustum, depth-only render
// of casters from the light's POV. Sampled by cube.frag (binding 7) and
// grass.vert for soft shadows; the heightmap bake handles distant
// terrain that falls outside the ortho box.
//
// Pipeline + resources + light-VP update + render-pass all collected
// here so the cross-file scatter (was: setup.cpp + world.cpp) becomes
// one TU. Methods stay as VulkanEngine members.

#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/sun_shadow.h"
#include "engine/vk_pipelines.h"
#include "engine/frustum.h"
#include "engine/vk_engine/state/static_clusters.h"
#include "engine/log.h"

namespace vibe {

namespace {
// Shadow-caster cut (the sun map). What the map is read for: the sun shadow on grass
// (grass.vert, grass_raymarch.frag), the scatter plants (scatter.vert) and the water
// (terrain_rm_main_water.glsl) - every other surface takes its sun shadow from rays. So a
// caster is dropped when (a) its box, projected into the map, is under kMinTexels texels in
// BOTH x and y (sized by the projected box: a thin long pole spans many texels along its
// length and stays), or (b) it is small and far: box diagonal <= 1 m, more than 16 m from
// the eye, and diagonal / distance <= 0.015. VIBE_NO_SHADOW_CUT=1 switches both off.
const bool kNoShadowCut = std::getenv("VIBE_NO_SHADOW_CUT") != nullptr;
constexpr float kMinTexels = 8.0f;
struct CasterCut {
    glm::mat4 vp;
    float half_dim = 512.0f;        // texels per NDC unit
    glm::vec3 eye{ 0.0f };
    float y_stretch = 1.0f;         // 1 / sin(sun elevation): the map's y runs along the sun's ground direction
    bool keep(const glm::vec3& mn, const glm::vec3& mx) const {
        if (kNoShadowCut) return true;
        const glm::vec3 s = mx - mn;
        // ortho light: NDC extent of a box = sum over its axes of |row| * size (exact, no corners)
        const float tx = (std::abs(vp[0][0]) * s.x + std::abs(vp[1][0]) * s.y + std::abs(vp[2][0]) * s.z) * half_dim;
        // (along the sun's ground direction the shadow on the ground is longer than the caster's
        //  extent seen from the sun: at a low sun a 1 m post throws a 4 m shadow - size it by that)
        const float ty = (std::abs(vp[0][1]) * s.x + std::abs(vp[1][1]) * s.y + std::abs(vp[2][1]) * s.z) * half_dim * y_stretch;
        if (tx < kMinTexels && ty < kMinTexels) return false;
        const float diag = glm::length(s);
        if (diag <= 1.0f) {
            const float d = glm::distance(eye, glm::clamp(eye, mn, mx));
            if (d >= 16.0f && diag <= 0.015f * d) return false;
        }
        return true;
    }
};
}

void VulkanEngine::init_sun_shadow_pipeline() {
    std::string sd = VIBE_SHADER_DIR;
    sun_->shadow_vert_module = vkpipe::load_shader_module(device_, sd + "/shadow.vert.spv");

    // Dedicated pipeline layout — no descriptor sets. Shadow.vert only
    // reads `pc.mvp` (light_view_proj × model already baked on the host);
    // forcing the cube pipeline_layout_ here meant render_sun_shadow_pass
    // had to vkCmdBindDescriptorSets the entire scene set (TLAS + texture
    // arrays + materials SSBO) for code that consumes none of it.
    // 16-byte PC range — only the light-clip mvp matrix. The shadow
    // shader doesn't read model / prev_mvp / color / etc., so pushing
    // the full 256-byte cube PushConstants per draw was wasted host
    // bandwidth (hundreds of KB/frame across all caster draws).
    {
        VkPushConstantRange pc{};
        pc.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
        pc.offset = 0;
        pc.size = sizeof(glm::mat4);
        VkPipelineLayoutCreateInfo plci{};
        plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci.setLayoutCount = 0;
        plci.pSetLayouts = nullptr;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pc;
        vk_check(vkCreatePipelineLayout(device_, &plci, nullptr,
                                         &sun_->shadow_pipeline_layout),
                 "sun shadow pipeline layout");
    }

    vkpipe::GraphicsPipelineConfig cfg{};
    cfg.vert = sun_->shadow_vert_module;
    cfg.frag = VK_NULL_HANDLE;          // depth-only
    cfg.layout = sun_->shadow_pipeline_layout;
    cfg.color_attachment_count = 0;
    cfg.depth_format = VK_FORMAT_D32_SFLOAT;
    // CULL_NONE on shadow casters: at a ground-contact line (cube on
    // terrain) the bottom face is back-facing the light and equals the
    // ground depth, so CULL_FRONT would let the ground test as lit at
    // the contact. Recording both faces with positive depth bias gives
    // a sun-facing caster depth at the contact line and the existing
    // bias still controls self-acne.
    cfg.cull = VK_CULL_MODE_NONE;
    cfg.depth_test = true;
    cfg.depth_write = true;
    cfg.depth_compare = VK_COMPARE_OP_LESS;
    cfg.own_depth = true;       // (the shadow map: its own projection and depth picture)
    cfg.depth_bias_enable = true;        // dynamic slope/constant bias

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

    sun_->shadow_pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
    log::info("sun shadow pipeline built");
}

void VulkanEngine::destroy_sun_shadow_pipeline() {
    if (sun_->shadow_pipeline) {
        vkDestroyPipeline(device_, sun_->shadow_pipeline, nullptr);
        sun_->shadow_pipeline = VK_NULL_HANDLE;
    }
    if (sun_->shadow_pipeline_layout) {
        vkDestroyPipelineLayout(device_, sun_->shadow_pipeline_layout, nullptr);
        sun_->shadow_pipeline_layout = VK_NULL_HANDLE;
    }
    if (sun_->shadow_vert_module) {
        vkDestroyShaderModule(device_, sun_->shadow_vert_module, nullptr);
        sun_->shadow_vert_module = VK_NULL_HANDLE;
    }
}

// Light frustum: ortho box centred on the player. Half-width covers the
// grass distance + slack. Depth along the sun axis is large so far-off
// mountain ridges still register as casters even when the receiver
// (grass) is right under the camera. Texel-snapped each frame to avoid
// crawling shadow edges as the player walks.
void VulkanEngine::init_sun_shadow_resources() {
    // Snap requested resolution to the allowed list. Default 1024 if a
    // settings file from before this slider existed lacks the field.
    int requested = rt_.shadow_map_resolution;
    int snapped = kShadowMapResolutions[1];  // 1024
    int best_diff = std::abs(requested - snapped);
    for (int v : kShadowMapResolutions) {
        int d = std::abs(requested - v);
        if (d < best_diff) { best_diff = d; snapped = v; }
    }
    sun_->shadow_dim = snapped;
    rt_.shadow_map_resolution = snapped;  // write-back so the UI shows the snapped value
    const uint32_t W = static_cast<uint32_t>(sun_->shadow_dim);

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_D32_SFLOAT;
    ici.extent = { W, W, 1 };
    ici.mipLevels = 1; ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(allocator_, &ici, &aci,
                             &sun_->shadow_image, &sun_->shadow_alloc, nullptr),
             "sun shadow image");

    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = sun_->shadow_image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = VK_FORMAT_D32_SFLOAT;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    vci.subresourceRange.baseMipLevel = 0;
    vci.subresourceRange.levelCount = 1;
    vci.subresourceRange.baseArrayLayer = 0;
    vci.subresourceRange.layerCount = 1;
    vk_check(vkCreateImageView(device_, &vci, nullptr, &sun_->shadow_view),
             "sun shadow view");

    // Comparison sampler — sampler2DShadow returns the comparison result
    // (0..1 with PCF) instead of raw depth. LINEAR + 2x2 hardware PCF gives
    // soft penumbra essentially for free.
    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;  // out-of-bounds = lit
    si.compareEnable = VK_TRUE;
    si.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    vk_check(vkCreateSampler(device_, &si, nullptr, &sun_->shadow_sampler),
             "sun shadow sampler");

    // Initial transition into SHADER_READ_ONLY so render_sun_shadow_pass's
    // first transition (READ_ONLY → DEPTH_ATTACHMENT_OPTIMAL) is
    // symmetric with subsequent frames.
    vkinit::one_time_submit(device_, graphics_queue_, graphics_queue_family_,
                            [&](VkCommandBuffer cb) {
        vkinit::transition_image_aspect(cb, sun_->shadow_image,
                                         VK_IMAGE_LAYOUT_UNDEFINED,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                         VK_IMAGE_ASPECT_DEPTH_BIT);
    });

    // Descriptor binding 7 only needs writing once — the image handle
    // doesn't change for the lifetime of the engine.
    VkDescriptorImageInfo dii{};
    dii.sampler = sun_->shadow_sampler;
    dii.imageView = sun_->shadow_view;
    dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = scene_desc_set_;
    w.dstBinding = 7;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &dii;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
}

void VulkanEngine::destroy_sun_shadow_resources() {
    deferred_desc_sig_ = 0;   // deferred lighting samples sun_->shadow_view (binding 5): rebind
    if (sun_->shadow_view) {
        vkDestroyImageView(device_, sun_->shadow_view, nullptr);
        sun_->shadow_view = VK_NULL_HANDLE;
    }
    if (sun_->shadow_image) {
        vmaDestroyImage(allocator_, sun_->shadow_image, sun_->shadow_alloc);
        sun_->shadow_image = VK_NULL_HANDLE;
        sun_->shadow_alloc = nullptr;
    }
    if (sun_->shadow_sampler) {
        vkDestroySampler(device_, sun_->shadow_sampler, nullptr);
        sun_->shadow_sampler = VK_NULL_HANDLE;
    }
}

void VulkanEngine::update_sun_shadow_light_vp() {
    // Sun direction from the user settings (matches cube.frag and the
    // heightmap bake). Light position floats along the sun axis above the
    // player so the ortho frustum's depth range covers nearby grass and
    // distant mountain ridges that need to cast on it.
    float p_rad = glm::radians(rt_.sun_pitch_deg);
    float y_rad = glm::radians(rt_.sun_yaw_deg);
    glm::vec3 sun_dir = glm::normalize(glm::vec3(
        std::sin(y_rad) * std::cos(p_rad),
        std::sin(p_rad),
        std::cos(y_rad) * std::cos(p_rad)));

    // Half-extent of the ortho box, slider-controlled.
    const float half = std::max(rt_.shadow_map_world_half, 30.0f);
    // Sun-axis depth: large so the shadow camera can sit far back along
    // the sun direction and still capture distant cliff peaks.
    const float depth_back  = 600.0f;
    const float depth_front = 400.0f;

    glm::vec3 cam = player_.eye_position();

    // Texel-grid snap: round the light-space view-plane origin to the
    // nearest shadow texel so distant edges don't crawl as the player
    // walks. Pick world axes spanning the light-view plane (any two axes
    // perpendicular to sun_dir).
    glm::vec3 up_ref = std::abs(sun_dir.y) > 0.99f
        ? glm::vec3(0.0f, 0.0f, 1.0f)
        : glm::vec3(0.0f, 1.0f, 0.0f);
    glm::vec3 right_axis = glm::normalize(glm::cross(up_ref, sun_dir));
    glm::vec3 up_axis    = glm::normalize(glm::cross(sun_dir, right_axis));
    float texel = (2.0f * half) / static_cast<float>(sun_->shadow_dim);
    float u = glm::dot(cam, right_axis);
    float v = glm::dot(cam, up_axis);
    u = std::round(u / texel) * texel;
    v = std::round(v / texel) * texel;
    // Reconstruct snapped centre (component along sun_dir doesn't matter
    // for an ortho frustum, but keep player-y so the box is positioned
    // sensibly).
    glm::vec3 snapped_centre = right_axis * u + up_axis * v +
                                sun_dir * glm::dot(cam, sun_dir);

    glm::vec3 light_eye = snapped_centre + sun_dir * depth_back;
    glm::mat4 view = glm::lookAt(light_eye, snapped_centre, up_axis);
    glm::mat4 proj = glm::ortho(-half, half, -half, half,
                                 0.0f, depth_back + depth_front);
    proj[1][1] *= -1.0f;  // match Vulkan-y-flipped convention used elsewhere
    sun_->shadow_light_vp = proj * view;
}

void VulkanEngine::render_sun_shadow_pass(VkCommandBuffer cmd) {
    // Transition into DEPTH_ATTACHMENT_OPTIMAL for the depth-only render.
    vkinit::transition_image_aspect(cmd, sun_->shadow_image,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                     VK_IMAGE_ASPECT_DEPTH_BIT);

    VkClearValue clear_depth{};
    clear_depth.depthStencil.depth = 1.0f;

    VkRenderingAttachmentInfo depth_att{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .pNext = nullptr,
        .imageView = sun_->shadow_view,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .resolveMode = VK_RESOLVE_MODE_NONE,
        .resolveImageView = VK_NULL_HANDLE,
        .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = clear_depth,
    };
    VkExtent2D ext{ static_cast<uint32_t>(sun_->shadow_dim),
                    static_cast<uint32_t>(sun_->shadow_dim) };
    VkRenderingInfo ri{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .pNext = nullptr, .flags = 0,
        .renderArea = { {0, 0}, ext },
        .layerCount = 1, .viewMask = 0,
        .colorAttachmentCount = 0, .pColorAttachments = nullptr,
        .pDepthAttachment = &depth_att, .pStencilAttachment = nullptr,
    };
    vkCmdBeginRendering(cmd, &ri);

    VkViewport vp_state{};
    vp_state.x = 0.0f; vp_state.y = 0.0f;
    vp_state.width = static_cast<float>(sun_->shadow_dim);
    vp_state.height = static_cast<float>(sun_->shadow_dim);
    vp_state.minDepth = 0.0f; vp_state.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &vp_state);
    VkRect2D scissor{ {0, 0}, ext };
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sun_->shadow_pipeline);
    // No descriptor-set bind — shadow.vert consumes only push constants.

    // CULL_NONE makes the front (sun-facing) face write the correct
    // caster depth, so there's no need for positive caster bias to
    // separate caster from receiver. Slope-scaled bias was the
    // direct cause of the contact-line gap: on near-vertical caster
    // faces (cube sides, steep terrain) max(|dz/dx|, |dz/dy|) blows
    // up and the slope factor multiplies that into a multi-metre
    // push, detaching the shadow from the base. Keep only a tiny
    // constant offset to absorb depth-encoding noise.
    vkCmdSetDepthBias(cmd, /*const*/ 0.5f, /*clamp*/ 0.0f, /*slope*/ 0.0f);

    glm::mat4 vp = sun_->shadow_light_vp;
    Frustum light_frustum = extract_frustum(vp);

    auto push_shadow = [&](const glm::mat4& model) {
        glm::mat4 mvp = vp * model;
        vkCmdPushConstants(cmd, sun_->shadow_pipeline_layout,
                           VK_SHADER_STAGE_VERTEX_BIT,
                           0, sizeof(glm::mat4), &mvp);
    };

    // Static brushes (castle, towers). Light-frustum cull: only brushes
    // whose AABB intersects the ortho box need rasterising. Cuts ~80%
    // of brush draws when the player isn't inside the keep — was the
    // dominant cost behind the 14-second TDR repro.
    const CasterCut cut{ vp, 0.5f * float(sun_->shadow_dim), player_.eye_position(),
                         1.0f / std::max(std::sin(glm::radians(rt_.sun_pitch_deg)), 0.2f) };
    uint32_t n_drawn[3] = { 0, 0, 0 }, n_cut[3] = { 0, 0, 0 };     // brushes, mesh parts, props
    VkDeviceSize cube_off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &cube_off);
    vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    for (size_t i = 0; i < world_.brushes.size(); ++i) {
        const auto& a = world_.render_aabbs[i];
        if (!aabb_visible(light_frustum, a.min, a.max)) continue;
        if (!cut.keep(a.min, a.max)) { ++n_cut[0]; continue; }
        ++n_drawn[0];
        push_shadow(static_brush_models_[i]);   // pre-baked, see init_world
        vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
    }
    if (!castle_meshes_.empty()) {
        if (kNoShadowCut) {
            draw_castle_meshes(cmd, vp, vp, light_frustum, true, sun_->shadow_pipeline_layout);
        } else {
            // The mesh parts with the caster cut: the sun map's own selection (the same draws as
            // draw_castle_meshes' depth-only shadow branch - glass skipped, the sun's cluster
            // selection for clustered parts - minus the parts too small to show in the map).
            VkDeviceSize off = 0;
            for (const CastleMeshGpu* gp : mesh_parts_now()) {
                const CastleMeshGpu& g = *gp;
                if (!aabb_visible(light_frustum, g.bmin, g.bmax)) continue;
                if (g.tex_albedo == -3) continue;
                if (!cut.keep(g.bmin, g.bmax)) { ++n_cut[1]; continue; }
                ++n_drawn[1];
                const bool clustered = scl_->ready && g.cl_part >= 0 && size_t(g.cl_part) < scl_->parts.size();
                vkCmdBindVertexBuffers(cmd, 0, 1, &g.mesh.vertex_buffer, &off);
                VkBuffer ib = g.mesh.index_buffer;
                if (clustered) { const SclPart& P = scl_->parts[size_t(g.cl_part)]; ib = (P.state == 2 && P.ib_full) ? P.ib_full : P.ib_coarse; }
                vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
                push_shadow(g.xf);
                if (clustered)
                    vkCmdDrawIndexedIndirectCount(cmd, scl_->cmd_shadow_buf, 256 + VkDeviceSize(g.cl_cmd_base) * sizeof(VkDrawIndexedIndirectCommand),
                                                  scl_->cmd_shadow_buf, VkDeviceSize(g.cl_part) * 4, g.cl_count, sizeof(VkDrawIndexedIndirectCommand));
                // (its command from the GPU cull: 0 instances when last time's map already covers it - mesh_part_cull.cpp)
                else if (part_cull_draw(cmd, gp, true)) {}
                else
                    vkCmdDrawIndexed(cmd, g.mesh.index_count, 1, 0, 0, 0);
            }
        }
        draw_aa(cmd, vp, vp, light_frustum, true, sun_->shadow_pipeline_layout);
        draw_rocket(cmd, vp, vp, true, sun_->shadow_pipeline_layout);
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &cube_off);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }

    // Dyn-props — same cube BLAS is the cube mesh; cylinders use their
    // own mesh. Light-frustum cull mirrors the brushes path.
    for (size_t i = 0; i < dyn_props_.size(); ++i) {
        const DynRender& dr = i < dyn_render_cache_.size() ? dyn_render_cache_[i]
                                                            : DynRender{};
        if (!dr.valid) continue;
        if (!aabb_visible(light_frustum, dr.aabb_min, dr.aabb_max)) continue;
        if (!cut.keep(dr.aabb_min, dr.aabb_max)) { ++n_cut[2]; continue; }
        ++n_drawn[2];
        // dr.model = dr.world * scale(full_size), baked once per frame.
        push_shadow(dr.model);
        vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
    }

    // Castle gate panels — cast shadow with the same hinge-rotated model
    // matrix the colour pass uses. Without this, a closed door let
    // sunlight straight through the entrance and the courtyard read as
    // open even when both panels were visibly shut.
    for (const auto& d : doors_) {
        const glm::mat4 model =
            glm::translate(glm::mat4(1.0f), d.hinge_world) *
            glm::rotate(glm::mat4(1.0f), d.angle, glm::vec3(0, 1, 0)) *
            glm::translate(glm::mat4(1.0f), d.closed_offset) *
            glm::scale(glm::mat4(1.0f), d.half_size * 2.0f);
        // Conservative light-frustum cull: door swing keeps the panel
        // within a 3-m envelope of its hinge, so test that envelope.
        glm::vec3 env = glm::abs(d.half_size) +
                        glm::vec3(glm::length(d.closed_offset));
        glm::vec3 mn = d.hinge_world - env;
        glm::vec3 mx = d.hinge_world + env;
        if (!aabb_visible(light_frustum, mn, mx)) continue;
        push_shadow(model);
        vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
    }

    // Terrain — quadtree CLOD, ONE instanced draw. The instance list was
    // selected with the CAMERA's distance metric (same nodes the main
    // render rasterises) and light-frustum-culled in
    // update_terrain_clod_instances. terrain_shadow.vert mirrors
    // terrain.vert's height fetch + geomorph, so caster geometry matches
    // the visible surface. Needs the MAIN pipeline layout (set 0 for the
    // heightmap texture + camera pos) unlike the slim brush-caster
    // layout above — bind both explicitly.
    if (terrain_clod_shadow_count_ > 0 && terrain_shadow_pipeline_ &&
        !rt_.terrain_raymarch_enabled && terrain_clod_patch_.vertex_buffer) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          terrain_shadow_pipeline_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                pipeline_layout_, 0, 1, &scene_desc_set_,
                                0, nullptr);
        VkBuffer vbufs[2] = { terrain_clod_patch_.vertex_buffer,
                              terrain_clod_inst_buf_ };
        VkDeviceSize voffs[2] = { 0, terrain_clod_shadow_offset_ };
        vkCmdBindVertexBuffers(cmd, 0, 2, vbufs, voffs);
        vkCmdBindIndexBuffer(cmd, terrain_clod_patch_.index_buffer, 0,
                             VK_INDEX_TYPE_UINT32);
        PushConstants pc{};
        pc.mvp = vp;                      // light view-proj
        pc.model = glm::mat4(1.0f);
        pc.emissive = terrain_clod_hm_params();
        pc.grass_params = glm::vec4(rt_.terrain_sand_ripple_scale,
                                    rt_.terrain_grass_line_scale,
                                    rt_.terrain_disp_amp,
                                    rt_.terrain_disp_smooth_mip);
        vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, terrain_clod_patch_.index_count,
                         terrain_clod_shadow_count_, 0, 0, 0);
    }

    vkCmdEndRendering(cmd);
    {   // VIBE_LOG_SHADOW_CUT=1: what the caster cut kept and dropped (every 120th frame)
        static const bool lg = std::getenv("VIBE_LOG_SHADOW_CUT") != nullptr;
        if (lg && frame_number_ % 120 < 2)
            log::infof("[shadow cut] sun map%s: brushes %u drawn / %u cut, mesh parts %u / %u, props %u / %u",
                       kNoShadowCut ? " (cut off)" : "", n_drawn[0], n_cut[0], n_drawn[1], n_cut[1], n_drawn[2], n_cut[2]);
    }

    // Transition back to SHADER_READ_ONLY so grass.vert can sample it.
    vkinit::transition_image_aspect(cmd, sun_->shadow_image,
                                     VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_IMAGE_ASPECT_DEPTH_BIT);
    // Its MAX pyramid: the next redraw's casters are tested against it (mesh_part_cull.cpp).
    build_shadow_pyramid(cmd);
}

} // namespace vibe
