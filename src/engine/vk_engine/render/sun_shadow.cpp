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

#include <array>
#include <vector>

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

// THE CACHE (2026-12-01; the reference game keeps its static shadow cascades cached and moves them in
// steps, drawing only the moving casters each frame). What does not move - brushes, the mesh parts
// that stand still, the mesh terrain - is drawn into a second depth picture of the map's size, laid
// out by world texel modulo its size in a light frame that is HELD: the sun's direction, its two
// axes across and the origin along it change only when the sun has turned by kCacheDeg
// (VIBE_SHADOW_CACHE_DEG, 0.05 degrees: a shadow tip 30 m from its caster moves a texel or so) or the
// camera has gone 150 m along the sun; then the cache is drawn whole again. The map's window moves
// in steps of 1/32 of its side (the camera stays within 1/64 of the middle); a step draws only the
// strips that came into the window into the cache, and copies the window into the map. Each redraw
// the places the moving casters (props, doors, cars, aircraft, the bus, the aa vehicles, the rocket)
// covered last time are copied back from the cache, and the moving casters are drawn again on top.
// OPT-IN (2026-12-01, measured: no gain - the pass was 0.06 ms): VIBE_SHADOW_CACHE=1 turns it on; by
// default everything is drawn every time, as before, and the cache picture is not made. VIBE_LOG_SHADOW_CACHE=1: counts.
const bool kNoShadowCache = [] { const char* e = std::getenv("VIBE_SHADOW_CACHE"); return !(e && std::atoi(e) != 0); }();
const float kCacheDeg = [] { const char* e = std::getenv("VIBE_SHADOW_CACHE_DEG"); return e ? float(std::atof(e)) : 0.05f; }();
constexpr float kDepthBack = 600.0f, kDepthFront = 400.0f;
// The light's matrix for the world texel rectangle columns [c0, c0 + nc) x rows [r0, r0 + nr) of a
// held frame (R across, U up the picture, D toward the sun, d0 the origin along it): column =
// dot(R, p) / texel, row = -dot(U, p) / texel, depth 0 at d0 + kDepthBack toward the sun. The
// same as the old ortho box when the rectangle is the window round the camera.
glm::mat4 cache_rect_vp(const glm::vec3& R, const glm::vec3& U, const glm::vec3& D, float d0, float texel,
                        int c0, int r0, int nc, int nr) {
    const double sx = 2.0 / (double(nc) * texel), sy = 2.0 / (double(nr) * texel);
    const double zr = 1.0 / double(kDepthBack + kDepthFront);
    glm::mat4 m(0.0f);
    for (int i = 0; i < 3; ++i) {
        m[i][0] = float(double(R[i]) * sx);
        m[i][1] = float(-double(U[i]) * sy);
        m[i][2] = float(-double(D[i]) * zr);
    }
    m[3][0] = float(-2.0 * double(c0) / double(nc) - 1.0);
    m[3][1] = float(-2.0 * double(r0) / double(nr) - 1.0);
    m[3][2] = float((double(d0) + kDepthBack) * zr);
    m[3][3] = 1.0f;
    return m;
}
// A world texel rectangle [c0, c1) x [r0, r1) (each side at most n) as the one to four rectangles of
// a picture of side n it falls on (its place is the world index modulo n): (picture x, y, world
// column, world row, w, h).
void wrap_rects(int c0, int c1, int r0, int r1, int n, std::vector<std::array<int, 6>>& out) {
    if (c1 <= c0 || r1 <= r0) return;
    int xs[2][2], ys[2][2], nx = 0, ny = 0;
    const auto spans = [&](int a, int b, int o[2][2], int& k) {
        const int am = a & (n - 1), len = b - a;
        if (am + len <= n) { o[0][0] = am; o[0][1] = len; k = 1; }
        else { o[0][0] = am; o[0][1] = n - am; o[1][0] = 0; o[1][1] = len - (n - am); k = 2; }
    };
    spans(c0, c1, xs, nx); spans(r0, r1, ys, ny);
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            out.push_back({ xs[i][0], ys[j][0], c0 + (i ? xs[0][1] : 0), r0 + (j ? ys[0][1] : 0), xs[i][1], ys[j][1] });
}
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
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT;        // (the cache's window is copied in: THE CACHE above)
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk_check(vmaCreateImage(allocator_, &ici, &aci,
                             &sun_->shadow_image, &sun_->shadow_alloc, nullptr),
             "sun shadow image");
    // The still casters' cache: the same size, laid out by world texel (THE CACHE above).
    sun_->cache_frame_ok = sun_->cache_s_valid = sun_->cache_l_valid = false;
    sun_->cache_dyn.clear();
    sun_->cache_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!kNoShadowCache) {
        VkImageCreateInfo cci = ici;
        cci.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        vk_check(vmaCreateImage(allocator_, &cci, &aci, &sun_->cache_image, &sun_->cache_alloc, nullptr),
                 "sun shadow cache image");
        VkImageViewCreateInfo cv{};
        cv.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        cv.image = sun_->cache_image;
        cv.viewType = VK_IMAGE_VIEW_TYPE_2D;
        cv.format = VK_FORMAT_D32_SFLOAT;
        cv.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
        vk_check(vkCreateImageView(device_, &cv, nullptr, &sun_->cache_view), "sun shadow cache view");
    }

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
    if (sun_->cache_view) { vkDestroyImageView(device_, sun_->cache_view, nullptr); sun_->cache_view = VK_NULL_HANDLE; }
    if (sun_->cache_image) { vmaDestroyImage(allocator_, sun_->cache_image, sun_->cache_alloc); sun_->cache_image = VK_NULL_HANDLE; sun_->cache_alloc = nullptr; }
    sun_->cache_frame_ok = sun_->cache_s_valid = sun_->cache_l_valid = false;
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
    const float depth_back  = kDepthBack;
    const float depth_front = kDepthFront;

    glm::vec3 cam = player_.eye_position();

    // THE CACHE (above): the held light frame, the window moved in steps.
    if (!kNoShadowCache && sun_->cache_image) {
        SunShadowState& S = *sun_;
        const int dim = S.shadow_dim;
        const float texel = (2.0f * half) / float(dim);
        if (!S.cache_frame_ok || S.cache_dim != dim || S.cache_half != half ||
            glm::dot(sun_dir, S.cache_sun) < std::cos(glm::radians(std::max(kCacheDeg, 1e-4f))) ||
            std::abs(glm::dot(cam, S.cache_sun) - S.cache_d0) > 150.0f) {
            const glm::vec3 up_ref = std::abs(sun_dir.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
            S.cache_sun = sun_dir;
            S.cache_r = glm::normalize(glm::cross(up_ref, sun_dir));
            S.cache_u = glm::normalize(glm::cross(sun_dir, S.cache_r));
            S.cache_d0 = glm::dot(cam, sun_dir);
            S.cache_dim = dim; S.cache_half = half; S.cache_texel = texel;
            S.cache_frame_ok = true;
            S.cache_s_valid = S.cache_l_valid = false;      // (drawn whole at the next redraw)
        }
        const int g = std::max(16, dim / 32);
        const double col = double(glm::dot(cam, S.cache_r)) / double(texel), row = -double(glm::dot(cam, S.cache_u)) / double(texel);
        S.cache_win = glm::ivec2(int(std::llround(col / g)) * g - dim / 2, int(std::llround(row / g)) * g - dim / 2);
        S.shadow_light_vp = cache_rect_vp(S.cache_r, S.cache_u, S.cache_sun, S.cache_d0, texel, S.cache_win.x, S.cache_win.y, dim, dim);
        return;
    }
    sun_->cache_frame_ok = false;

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
    SunShadowState& S = *sun_;
    const bool cached = !kNoShadowCache && S.cache_image && S.cache_frame_ok;
    const int dim = S.shadow_dim;
    const VkExtent2D ext{ static_cast<uint32_t>(dim), static_cast<uint32_t>(dim) };
    const glm::mat4 win_vp = S.shadow_light_vp;

    // The shadow-caster cut, by the window's matrix (a cache piece has the same texel size).
    const CasterCut cut{ win_vp, 0.5f * float(dim), player_.eye_position(),
                         1.0f / std::max(std::sin(glm::radians(rt_.sun_pitch_deg)), 0.2f) };
    uint32_t n_drawn[3] = { 0, 0, 0 }, n_cut[3] = { 0, 0, 0 };     // brushes, mesh parts, props
    // Cached: the map texel rectangles the moving casters are drawn into (copied back from the
    // cache at the next redraw), or "anywhere" (the rocket: no box known here).
    std::vector<glm::ivec4>* dyn_rects = nullptr;
    bool dyn_all = false;
    auto rect_of = [&](const glm::vec3& mn, const glm::vec3& mx) {
        if (!dyn_rects) return;
        glm::vec2 lo(1e9f), hi(-1e9f);
        for (int k = 0; k < 8; ++k) {
            const glm::vec3 p((k & 1) ? mx.x : mn.x, (k & 2) ? mx.y : mn.y, (k & 4) ? mx.z : mn.z);
            const glm::vec4 c = win_vp * glm::vec4(p, 1.0f);
            const glm::vec2 t = (glm::vec2(c) * 0.5f + 0.5f) * float(dim);
            lo = glm::min(lo, t); hi = glm::max(hi, t);
        }
        const glm::ivec4 r(std::max(0, int(std::floor(lo.x)) - 2), std::max(0, int(std::floor(lo.y)) - 2),
                           std::min(dim, int(std::ceil(hi.x)) + 2), std::min(dim, int(std::ceil(hi.y)) + 2));
        if (r.z > r.x && r.w > r.y) dyn_rects->push_back(r);
    };

    // The casters, depth only, with the light matrix `vp` (the viewport and scissor are set by the
    // caller). which: 1 = what stands still, 2 = what moves, 3 = both (no cache).
    auto draw_casters = [&](const glm::mat4& vp, int which) {
        const Frustum light_frustum = extract_frustum(vp);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.shadow_pipeline);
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
        auto push_shadow = [&](const glm::mat4& model) {
            glm::mat4 mvp = vp * model;
            vkCmdPushConstants(cmd, S.shadow_pipeline_layout,
                               VK_SHADER_STAGE_VERTEX_BIT,
                               0, sizeof(glm::mat4), &mvp);
        };
        // Static brushes (castle, towers). Light-frustum cull: only brushes
        // whose AABB intersects the ortho box need rasterising. Cuts ~80%
        // of brush draws when the player isn't inside the keep — was the
        // dominant cost behind the 14-second TDR repro.
        VkDeviceSize cube_off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &cube_off);
        vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        if (which & 1)
            for (size_t i = 0; i < world_.brushes.size(); ++i) {
                const auto& a = world_.render_aabbs[i];
                if (!aabb_visible(light_frustum, a.min, a.max)) continue;
                if (!cut.keep(a.min, a.max)) { ++n_cut[0]; continue; }
                ++n_drawn[0];
                push_shadow(static_brush_models_[i]);   // pre-baked, see init_world
                vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
            }
        if (!castle_meshes_.empty()) {
            if (kNoShadowCut && which == 3) {
                draw_castle_meshes(cmd, vp, vp, light_frustum, true, S.shadow_pipeline_layout);
            } else {
                // The mesh parts with the caster cut: the sun map's own selection (the same draws as
                // draw_castle_meshes' depth-only shadow branch - glass skipped, the sun's cluster
                // selection for clustered parts - minus the parts too small to show in the map).
                VkDeviceSize off = 0;
                const auto& parts_list = mesh_parts_now();
                for (const MeshPartGroup& G : mesh_part_groups()) {
                  if (!aabb_visible(light_frustum, G.bmin, G.bmax)) continue;      // (group by group: castle_mesh.cpp mesh_part_groups)
                  for (uint32_t gi = G.first; gi < G.first + G.count; ++gi) {
                    const CastleMeshGpu* gp = parts_list[gi];
                    const CastleMeshGpu& g = *gp;
                    if (which != 3 && !(which & (mesh_part_moves(gp) ? 2 : 1))) continue;
                    if (!aabb_visible(light_frustum, g.bmin, g.bmax)) continue;
                    if (g.tex_albedo == -3) continue;
                    if (!cut.keep(g.bmin, g.bmax)) { ++n_cut[1]; continue; }
                    ++n_drawn[1];
                    if (which == 2) rect_of(g.bmin, g.bmax);
                    const bool clustered = scl_->ready && g.cl_part >= 0 && size_t(g.cl_part) < scl_->parts.size();
                    vkCmdBindVertexBuffers(cmd, 0, 1, &g.mesh.vertex_buffer, &off);
                    VkBuffer ib = g.mesh.index_buffer;
                    if (clustered) { const SclPart& P = scl_->parts[size_t(g.cl_part)]; ib = (P.state == 2 && P.ib_full) ? P.ib_full : P.ib_coarse; }
                    vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
                    push_shadow(g.xf);
                    if (clustered)
                        vkCmdDrawIndexedIndirectCount(cmd, scl_->cmd_shadow_buf, 256 + VkDeviceSize(g.cl_cmd_base) * sizeof(VkDrawIndexedIndirectCommand),
                                                      scl_->cmd_shadow_buf, VkDeviceSize(g.cl_part) * 4, g.cl_count, sizeof(VkDrawIndexedIndirectCommand));
                    // (its command from the GPU cull: 0 instances when last time's map already covers it -
                    //  mesh_part_cull.cpp; not with the cache: the still parts are drawn into it rarely, whole)
                    else if (!cached && part_cull_draw(cmd, gp, true)) {}
                    else
                        vkCmdDrawIndexed(cmd, g.mesh.index_count, 1, 0, 0, 0);
                }
                }
            }
            if (which & 2) {
                if (dyn_rects)
                    for (const auto& v : aa_)
                        if (aabb_visible(light_frustum, v.pos - glm::vec3(9.0f), v.pos + glm::vec3(9.0f))) rect_of(v.pos - glm::vec3(9.0f), v.pos + glm::vec3(9.0f));
                draw_aa(cmd, vp, vp, light_frustum, true, S.shadow_pipeline_layout);
                if (dyn_rects && !rocket_parts_.empty() && rocket_.stage != 3) {
                    // (its parts' boxes are in the rocket's own frame: carried to the world by its matrix)
                    glm::mat4 rm; float rs = 1.0f;
                    if (!rocket_view(rocket_.pos, rocket_.axis, current_frame_view_.eye_pos, rm, rs)) {}
                    else if (rs >= 1.0f)
                        for (const auto& g : rocket_parts_) {
                            glm::vec3 mn(1e30f), mx(-1e30f);
                            for (int k = 0; k < 8; ++k) {
                                const glm::vec3 p = glm::vec3(rm * glm::vec4((k & 1) ? g.bmax.x : g.bmin.x, (k & 2) ? g.bmax.y : g.bmin.y, (k & 4) ? g.bmax.z : g.bmin.z, 1.0f));
                                mn = glm::min(mn, p); mx = glm::max(mx, p);
                            }
                            if (mx.x - mn.x > 500.0f || mx.y - mn.y > 500.0f) { dyn_all = true; break; }   // (boxes not in its frame after all: the whole map)
                            rect_of(mn, mx);
                        }
                }
                draw_rocket(cmd, vp, vp, true, S.shadow_pipeline_layout);
            }
            vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &cube_off);
            vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        }
        if (which & 2) {
            // Dyn-props — same cube BLAS is the cube mesh; cylinders use their
            // own mesh. Light-frustum cull mirrors the brushes path.
            for (size_t i = 0; i < dyn_props_.size(); ++i) {
                const DynRender& dr = i < dyn_render_cache_.size() ? dyn_render_cache_[i]
                                                                    : DynRender{};
                if (!dr.valid) continue;
                if (!aabb_visible(light_frustum, dr.aabb_min, dr.aabb_max)) continue;
                if (!cut.keep(dr.aabb_min, dr.aabb_max)) { ++n_cut[2]; continue; }
                ++n_drawn[2];
                rect_of(dr.aabb_min, dr.aabb_max);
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
                rect_of(mn, mx);
                push_shadow(model);
                vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
            }
        }
        // Terrain — quadtree CLOD, ONE instanced draw. The instance list was
        // selected with the CAMERA's distance metric (same nodes the main
        // render rasterises) and light-frustum-culled in
        // update_terrain_clod_instances. terrain_shadow.vert mirrors
        // terrain.vert's height fetch + geomorph, so caster geometry matches
        // the visible surface. Needs the MAIN pipeline layout (set 0 for the
        // heightmap texture + camera pos) unlike the slim brush-caster
        // layout above — bind both explicitly.
        if ((which & 1) && terrain_clod_shadow_count_ > 0 && terrain_shadow_pipeline_ &&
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
    };
    auto begin_depth = [&](VkImageView view, VkRect2D area, bool clear) {
        VkClearValue clear_depth{};
        clear_depth.depthStencil.depth = 1.0f;
        VkRenderingAttachmentInfo depth_att{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .pNext = nullptr,
            .imageView = view,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .resolveMode = VK_RESOLVE_MODE_NONE,
            .resolveImageView = VK_NULL_HANDLE,
            .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue = clear_depth,
        };
        VkRenderingInfo ri{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr, .flags = 0,
            .renderArea = area,             // (a clear covers only this)
            .layerCount = 1, .viewMask = 0,
            .colorAttachmentCount = 0, .pColorAttachments = nullptr,
            .pDepthAttachment = &depth_att, .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(cmd, &ri);
        VkViewport vp_state{};
        vp_state.x = float(area.offset.x); vp_state.y = float(area.offset.y);
        vp_state.width = float(area.extent.width);
        vp_state.height = float(area.extent.height);
        vp_state.minDepth = 0.0f; vp_state.maxDepth = 1.0f;
        vkCmdSetViewport(cmd, 0, 1, &vp_state);
        vkCmdSetScissor(cmd, 0, 1, &area);
    };
    auto log_cut = [&]() {   // VIBE_LOG_SHADOW_CUT=1: what the caster cut kept and dropped (every 120th frame)
        static const bool lg = std::getenv("VIBE_LOG_SHADOW_CUT") != nullptr;
        if (lg && frame_number_ % 120 < 2)
            log::infof("[shadow cut] sun map%s%s: brushes %u drawn / %u cut, mesh parts %u / %u, props %u / %u",
                       kNoShadowCut ? " (cut off)" : "", cached ? " (cached: what was drawn this time)" : "",
                       n_drawn[0], n_cut[0], n_drawn[1], n_cut[1], n_drawn[2], n_cut[2]);
    };

    if (!cached) {
        // Everything, every time (the default; the cache only with VIBE_SHADOW_CACHE=1).
        vkinit::transition_image_aspect(cmd, S.shadow_image,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                         VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                         VK_IMAGE_ASPECT_DEPTH_BIT);
        begin_depth(S.shadow_view, VkRect2D{ { 0, 0 }, ext }, true);
        draw_casters(win_vp, 3);
        vkCmdEndRendering(cmd);
        log_cut();
        // Transition back to SHADER_READ_ONLY so grass.vert can sample it.
        vkinit::transition_image_aspect(cmd, S.shadow_image,
                                         VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                         VK_IMAGE_ASPECT_DEPTH_BIT);
        // Its MAX pyramid: the next redraw's casters are tested against it (mesh_part_cull.cpp).
        build_shadow_pyramid(cmd);
        return;
    }

    // THE CACHE (top of the file). 1: what the cache is missing of the window - all of it after the
    // light frame changed, else the strips that came into the window - drawn piece by piece (a
    // piece: one rectangle of the cache picture, with the light matrix of its own world texels).
    const int N = dim;
    const glm::ivec2 win = S.cache_win;
    std::vector<glm::ivec4> world;      // world texel rectangles: column0, row0, column1, row1
    if (!S.cache_s_valid || std::abs(win.x - S.cache_s_win.x) >= N || std::abs(win.y - S.cache_s_win.y) >= N) {
        world.push_back(glm::ivec4(win.x, win.y, win.x + N, win.y + N));
        ++S.cache_full;
    } else if (win != S.cache_s_win) {
        const glm::ivec2 o = S.cache_s_win;
        if (win.x > o.x) world.push_back(glm::ivec4(o.x + N, win.y, win.x + N, win.y + N));
        if (win.x < o.x) world.push_back(glm::ivec4(win.x, win.y, o.x, win.y + N));
        if (win.y > o.y) world.push_back(glm::ivec4(win.x, o.y + N, win.x + N, win.y + N));
        if (win.y < o.y) world.push_back(glm::ivec4(win.x, win.y, win.x + N, o.y));
        ++S.cache_strips;
    }
    S.cache_s_valid = true;
    S.cache_s_win = win;
    std::vector<std::array<int, 6>> pieces;
    for (const glm::ivec4& w : world) wrap_rects(w.x, w.z, w.y, w.w, N, pieces);

    auto bar = [&](VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags ss, VkAccessFlags sa,
                   VkPipelineStageFlags ds, VkAccessFlags da) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout = from; b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = img;
        b.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
        b.srcAccessMask = sa; b.dstAccessMask = da;
        vkCmdPipelineBarrier(cmd, ss, ds, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    const VkPipelineStageFlags kDs = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags kDa = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    if (!pieces.empty()) {
        if (S.cache_layout != VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL)
            bar(S.cache_image, S.cache_layout, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                S.cache_layout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT, 0, kDs, kDa);
        S.cache_layout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        for (const auto& p : pieces) {
            begin_depth(S.cache_view, VkRect2D{ { p[0], p[1] }, { uint32_t(p[4]), uint32_t(p[5]) } }, true);
            draw_casters(cache_rect_vp(S.cache_r, S.cache_u, S.cache_sun, S.cache_d0, S.cache_texel, p[2], p[3], p[4], p[5]), 1);
            vkCmdEndRendering(cmd);
        }
    }

    // 2: the map - the whole window from the cache when it moved (or the cache was drawn), else only
    // where the moving casters were last time. Copy rectangles must not overlap: the places are
    // marked on a grid of 64 x 64 tiles and copied as runs of tiles along each row.
    std::vector<VkImageCopy> copies;
    auto add_copy = [&](int x0, int y0, int x1, int y1) {      // map texels
        std::vector<std::array<int, 6>> pr;
        wrap_rects(win.x + x0, win.x + x1, win.y + y0, win.y + y1, N, pr);
        for (const auto& p : pr) {
            VkImageCopy c{};
            c.srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
            c.dstSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
            c.srcOffset = { p[0], p[1], 0 };
            c.dstOffset = { p[2] - win.x, p[3] - win.y, 0 };
            c.extent = { uint32_t(p[4]), uint32_t(p[5]), 1 };
            copies.push_back(c);
        }
    };
    const bool l_full = !S.cache_l_valid || S.cache_l_win != win || !pieces.empty() || S.cache_dyn_all;
    if (l_full) add_copy(0, 0, N, N);
    else if (!S.cache_dyn.empty()) {
        constexpr int kG = 64;
        const int ts = std::max(1, N / kG);
        std::vector<uint8_t> mark(size_t(kG) * kG, 0);
        for (const glm::ivec4& r : S.cache_dyn)
            for (int ty = std::max(0, r.y / ts); ty <= std::min(kG - 1, (r.w - 1) / ts); ++ty)
                for (int tx = std::max(0, r.x / ts); tx <= std::min(kG - 1, (r.z - 1) / ts); ++tx) mark[size_t(ty) * kG + size_t(tx)] = 1;
        for (int ty = 0; ty < kG; ++ty)
            for (int tx = 0; tx < kG;) {
                if (!mark[size_t(ty) * kG + size_t(tx)]) { ++tx; continue; }
                int e = tx;
                while (e < kG && mark[size_t(ty) * kG + size_t(e)]) ++e;
                add_copy(tx * ts, ty * ts, std::min(N, e * ts), std::min(N, (ty + 1) * ts));
                tx = e;
            }
    }
    if (!copies.empty()) {
        if (S.cache_layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
            bar(S.cache_image, S.cache_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        S.cache_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        bar(S.shadow_image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        vkCmdCopyImage(cmd, S.cache_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, S.shadow_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       uint32_t(copies.size()), copies.data());
        bar(S.shadow_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, kDs, kDa);
    } else {
        bar(S.shadow_image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_READ_BIT, kDs, kDa);
    }

    // 3: the moving casters on top, every redraw; where they went is kept for the next one.
    std::vector<glm::ivec4> now_rects;
    dyn_rects = &now_rects;
    begin_depth(S.shadow_view, VkRect2D{ { 0, 0 }, ext }, false);
    draw_casters(win_vp, 2);
    vkCmdEndRendering(cmd);
    dyn_rects = nullptr;
    S.cache_dyn.swap(now_rects);
    S.cache_dyn_all = dyn_all;
    S.cache_l_valid = true;
    S.cache_l_win = win;
    ++S.cache_redraws;
    log_cut();
    {   // VIBE_LOG_SHADOW_CACHE=1: how often the cache was drawn whole / in strips, what was copied
        static const bool lg = std::getenv("VIBE_LOG_SHADOW_CACHE") != nullptr;
        if (lg && frame_number_ % 120 < 2)
            log::infof("[shadow cache] redraws %u: cache drawn whole %u, strips %u; this time %zu cache pieces, %zu copy rectangles%s, %zu moving-caster rectangles",
                       S.cache_redraws, S.cache_full, S.cache_strips, pieces.size(), copies.size(), l_full ? " (whole window)" : "",
                       S.cache_dyn.size());
    }
    vkinit::transition_image_aspect(cmd, S.shadow_image,
                                     VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_IMAGE_ASPECT_DEPTH_BIT);
    // (no MAX pyramid of the map: the still casters are drawn into the cache rarely and whole, and
    //  the moving ones are never tested against it - mesh_part_cull.cpp; shadow_occl_params then
    //  reports none and the static clusters' sun selection runs without the test)
}

} // namespace vibe
