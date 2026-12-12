// Scene props and dynamic objects: the first-person viewmodel, the swinging
// castle doors, random falling-box spawning, and the per-frame dynamic-prop
// render/TLAS upkeep caches. (The patrol aircraft: spacejets.cpp.)
// Split out of the old monolithic world.cpp (maintainability pass).

#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/rel_view.h"
#include "anim/character_animator.h"
#include "engine/vk_engine/hud_mode.h"
#include "engine/vk_engine/state/voxel.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/audio.h"
#include "engine/world_sound.h"
#include "engine/gltf_loader.h"
#include "engine/grass.h"
#include "engine/skybox.h"
#include "engine/terrain.h"
#include "engine/airfield.h"
#include "engine/texture.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <future>
#include <limits>
#include <utility>
#include <vector>

namespace vibe {

void VulkanEngine::init_viewmodel() {
    init_flashlight_meshes();
    init_player_body();
    // Procedural placeholder gun: a barrel (cylinder) + body (box) + grip
    // (box). Camera-space coords: +X right, +Y up, -Z forward.
    auto rotX = [](float deg) {
        return glm::rotate(glm::mat4(1.0f), glm::radians(deg),
                           glm::vec3(1.0f, 0.0f, 0.0f));
    };
    auto T = [](glm::vec3 t) { return glm::translate(glm::mat4(1.0f), t); };
    auto S = [](glm::vec3 s) { return glm::scale(glm::mat4(1.0f), s); };

    // Dark-grey palette — gunmetal body, near-black sights/barrel,
    // very dark grip. Cooler than the previous bluish metal so the
    // gun reads as black-grey in the lower-right of the screen.
    const glm::vec4 metal(0.18f, 0.18f, 0.18f, 1.0f);
    const glm::vec4 dark (0.08f, 0.08f, 0.08f, 1.0f);
    const glm::vec4 grip (0.11f, 0.11f, 0.11f, 1.0f);

    constexpr float gx = 0.18f;
    constexpr float gy = -0.18f;
    constexpr float body_hz = 0.16f;
    constexpr float body_zc = -0.32f;
    constexpr float barrel_hl = 0.12f;
    constexpr float barrel_zc = body_zc - body_hz - barrel_hl;

    viewmodel_proc_parts_.push_back({
        ViewmodelPart::Kind::Cube,
        T(glm::vec3(gx, gy, body_zc)) * S(glm::vec3(0.045f, 0.045f, body_hz)),
        metal,
    });
    viewmodel_proc_parts_.push_back({
        ViewmodelPart::Kind::Cylinder,
        T(glm::vec3(gx, gy, barrel_zc)) * rotX(90.0f) *
            S(glm::vec3(0.040f, barrel_hl, 0.040f)),
        dark,
    });
    viewmodel_proc_parts_.push_back({
        ViewmodelPart::Kind::Cube,
        T(glm::vec3(gx, gy + 0.050f, body_zc)) *
            S(glm::vec3(0.018f, 0.005f, body_hz * 0.55f)),
        dark,
    });
    viewmodel_proc_parts_.push_back({
        ViewmodelPart::Kind::Cube,
        T(glm::vec3(gx, gy + 0.040f, barrel_zc - barrel_hl + 0.01f)) *
            S(glm::vec3(0.006f, 0.012f, 0.006f)),
        dark,
    });
    viewmodel_proc_parts_.push_back({
        ViewmodelPart::Kind::Cube,
        T(glm::vec3(gx, gy - 0.10f, body_zc + 0.06f)) *
            S(glm::vec3(0.038f, 0.075f, 0.045f)),
        grip,
    });

    // A gun model: centred on its bounding box, the longest side (barrel to butt) scaled to
    // 0.85 m, turned so the barrel (glTF -X, up +Y) points along camera -Z, then placed at
    // `place`. Each model's `place` is measured so its pistol grip lands on WeaponDef::grip_r
    // and its fore-end near grip_l (the hands are fitted there) - another model needs it
    // measured again. Returns false when the file is missing.
    // (`length`: the longest side as drawn - a rifle 0.85 m, the pistol its own 0.217)
    auto load_gun = [&](const char* path, glm::vec3 place, std::vector<ViewmodelMesh>& meshes,
                        glm::mat4& root, glm::vec3& muzzle, glm::vec4& fore, float length = 0.85f) {
        GltfModel gltf = load_gltf(path);
        if (gltf.primitives.empty()) return false;
        glm::vec3 center = (gltf.aabb_min + gltf.aabb_max) * 0.5f;
        glm::vec3 extent = gltf.aabb_max - gltf.aabb_min;
        float max_side = std::max({extent.x, extent.y, extent.z, 1e-3f});
        float scale = length / max_side;
        glm::mat4 rot_yaw = glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        root = glm::translate(glm::mat4(1.0f), place) *
               glm::scale(glm::mat4(1.0f), glm::vec3(scale)) *
               rot_yaw *
               glm::translate(glm::mat4(1.0f), -center);

        {   // The muzzle: the model's foremost point (most negative z in view space); where the
            // gun has more than one barrel, the top one - of what lies within 2 cm of the front,
            // the upper third.
            float zmin = 1e9f;
            for (const auto& prim : gltf.primitives)
                for (const auto& v : prim.vertices) zmin = std::min(zmin, (root * glm::vec4(v.position, 1.0f)).z);
            float ylo = 1e9f, yhi = -1e9f;
            for (const auto& prim : gltf.primitives)
                for (const auto& v : prim.vertices) {
                    const glm::vec3 p(root * glm::vec4(v.position, 1.0f));
                    if (p.z < zmin + 0.02f) { ylo = std::min(ylo, p.y); yhi = std::max(yhi, p.y); }
                }
            glm::vec3 acc(0.0f); float n = 0.0f;
            for (const auto& prim : gltf.primitives)
                for (const auto& v : prim.vertices) {
                    const glm::vec3 p(root * glm::vec4(v.position, 1.0f));
                    if (p.z < zmin + 0.02f && p.y > glm::mix(ylo, yhi, 0.66f)) { acc += p; n += 1.0f; }
                }
            if (n > 0.0f) muzzle = glm::vec3(acc.x / n, acc.y / n, zmin);
            log::infof("viewmodel: %s muzzle at (%.3f, %.3f, %.3f) in view space", path, muzzle.x, muzzle.y, muzzle.z);
        }
        {   // The fore-end where the support hand holds it (WeaponDef::grip_l's distance ahead): the
            // slice of the model there, its lowest point and the middle of what lies within 3 cm
            // above that - the hand goes UNDER the gun, wherever this model's underside is.
            const float gz = anim::default_rifle().grip_l.z;
            float ylo = 1e9f, yhi = -1e9f;
            for (const auto& prim : gltf.primitives)
                for (const auto& v : prim.vertices) {
                    const glm::vec3 p(root * glm::vec4(v.position, 1.0f));
                    if (std::abs(p.z - gz) < 0.02f) { ylo = std::min(ylo, p.y); yhi = std::max(yhi, p.y); }
                }
            float xlo = 1e9f, xhi = -1e9f;
            for (const auto& prim : gltf.primitives)
                for (const auto& v : prim.vertices) {
                    const glm::vec3 p(root * glm::vec4(v.position, 1.0f));
                    if (std::abs(p.z - gz) < 0.02f && p.y < ylo + 0.03f) { xlo = std::min(xlo, p.x); xhi = std::max(xhi, p.x); }
                }
            if (xhi > xlo) {
                // (w: its half width there - WeaponDef::fore_r, what the support hand closes round; 2026-12-10)
                fore = glm::vec4(0.5f * (xlo + xhi), ylo, gz, std::clamp(0.5f * (xhi - xlo), 0.008f, 0.05f));
                log::infof("viewmodel: %s fore-end at z %.3f: underside y %.3f (top %.3f), x %.3f .. %.3f, half width %.3f", path, gz, ylo, yhi, xlo, xhi, double(fore.w));
            }
        }
        // A sight's tube is modelled solid: flat faces of the housing close it in front of or
        // behind its glass, and with the glass clear one would look at them. They are left out.
        // Which: a face of another (unlit) part that lies across the lens's axis (the model's x:
        // the bore) and covers the line of sight - the axis and two points half way to the
        // rim - within 6 cm ahead of the glass or 3 cm behind it. All of that part's triangles
        // in that plane inside the lens's circle go with it (the whole end face, however it was
        // cut into triangles). What only stands ON the axis (a sight's dot) is not such a face.
        struct LensSpan { glm::vec3 lo, hi; };
        std::vector<LensSpan> lens_spans;
        for (const auto& prim : gltf.primitives) {
            if (prim.material != "Lens" || prim.vertices.empty()) continue;
            LensSpan s{ glm::vec3(1e9f), glm::vec3(-1e9f) };
            for (const auto& v : prim.vertices) { s.lo = glm::min(s.lo, v.position); s.hi = glm::max(s.hi, v.position); }
            lens_spans.push_back(s);
        }
        size_t caps_removed = 0;
        for (const auto& prim : gltf.primitives) {
            ViewmodelMesh vm{};
            std::vector<uint32_t> kept;
            const bool lit = prim.emissive.x + prim.emissive.y + prim.emissive.z > 0.0f;
            if (prim.material != "Lens" && !lit && !lens_spans.empty()) {
                const size_t nt = prim.indices.size() / 3;
                auto corner = [&](size_t t, int k) { return prim.vertices[prim.indices[t * 3 + size_t(k)]].position; };
                auto across = [&](size_t t) {            // the triangle's plane is square to the bore
                    const glm::vec3 n = glm::cross(corner(t, 1) - corner(t, 0), corner(t, 2) - corner(t, 0));
                    const float nl = glm::length(n);
                    return nl > 1e-12f && std::abs(n.x) / nl > 0.985f;
                };
                auto covers = [&](size_t t, glm::vec2 q) {  // (y, z) inside the triangle seen along the bore
                    const glm::vec3 a = corner(t, 0), b = corner(t, 1), c = corner(t, 2);
                    const float d = (b.z - c.z) * (a.y - c.y) + (c.y - b.y) * (a.z - c.z);
                    if (std::abs(d) < 1e-14f) return false;
                    const float w0 = ((b.z - c.z) * (q.x - c.y) + (c.y - b.y) * (q.y - c.z)) / d;
                    const float w1 = ((c.z - a.z) * (q.x - c.y) + (a.y - c.y) * (q.y - c.z)) / d;
                    return w0 >= 0.0f && w1 >= 0.0f && w0 + w1 <= 1.0f;
                };
                std::vector<char> drop(nt, 0);
                for (const LensSpan& s : lens_spans) {
                    const glm::vec3 c = 0.5f * (s.lo + s.hi);
                    const float R = 0.5f * std::max(s.hi.y - s.lo.y, s.hi.z - s.lo.z);
                    const glm::vec2 sight[3] = { { c.y, c.z }, { c.y + 0.5f * R, c.z + 0.1f * R }, { c.y - 0.3f * R, c.z - 0.45f * R } };
                    // the planes in which this part covers the line of sight
                    std::vector<float> planes;
                    for (int k = 0; k < 3; ++k) {
                        std::vector<float> here;
                        for (size_t t = 0; t < nt; ++t) {
                            const float x = corner(t, 0).x;
                            if (x < s.lo.x - 0.06f || x > s.hi.x + 0.03f || !across(t) || !covers(t, sight[k])) continue;
                            here.push_back(x);
                        }
                        if (k == 0) planes = here;
                        else planes.erase(std::remove_if(planes.begin(), planes.end(), [&](float x) {
                                 for (float h : here) if (std::abs(h - x) < 0.0003f) return false;
                                 return true; }), planes.end());
                    }
                    for (size_t t = 0; t < nt; ++t) {
                        if (drop[t] || !across(t)) continue;
                        bool in_plane = false;
                        for (float x : planes) if (std::abs(corner(t, 0).x - x) < 0.0003f) in_plane = true;
                        if (!in_plane) continue;
                        float rmax = 0.0f;
                        for (int k = 0; k < 3; ++k) { const glm::vec3 q = corner(t, k); rmax = std::max(rmax, glm::length(glm::vec2(q.y - c.y, q.z - c.z))); }
                        if (rmax < 1.7f * R) drop[t] = 1;
                    }
                }
                kept.reserve(prim.indices.size());
                for (size_t t = 0; t < nt; ++t) {
                    if (drop[t]) { ++caps_removed; continue; }
                    kept.insert(kept.end(), { prim.indices[t * 3], prim.indices[t * 3 + 1], prim.indices[t * 3 + 2] });
                }
            }
            const std::vector<uint32_t>& use = kept.empty() ? prim.indices : kept;
            vm.mesh = create_mesh_from_data(device_, allocator_, graphics_queue_,
                                            graphics_queue_family_,
                                            prim.vertices.data(),
                                            static_cast<uint32_t>(prim.vertices.size()),
                                            use.data(),
                                            static_cast<uint32_t>(use.size()));
            vm.base_color = prim.base_color;
            vm.emissive = prim.emissive;
            // The sight's glass: drawn as glass (glass.cpp), about the gun's own axis (the
            // model's x: the bore) through the middle of the part.
            if (prim.material == "Lens" && !prim.vertices.empty()) {
                glm::vec3 lo(1e9f), hi(-1e9f);
                for (const auto& v : prim.vertices) { lo = glm::min(lo, v.position); hi = glm::max(hi, v.position); }
                vm.lens = true;
                vm.lens_centre = 0.5f * (lo + hi);
                vm.lens_axis = glm::vec3(1.0f, 0.0f, 0.0f);
                vm.lens_radius = 0.5f * std::max(hi.y - lo.y, hi.z - lo.z);
                log::infof("viewmodel: %s has a lens: %zu vertices, %.1f mm across, %.1f mm deep", path, prim.vertices.size(),
                           double(vm.lens_radius) * 2000.0 * double(scale), double(hi.x - lo.x) * 1000.0 * double(scale));
            }
            meshes.push_back(std::move(vm));
        }
        // A red dot: a glowing part standing on a lens's axis (within a third of its radius of
        // it), within a metre of the glass along it: a red dot, or the lit tip of a front post. The lens keeps its size and light.
        for (size_t li = 0; li < meshes.size() && li < gltf.primitives.size(); ++li) {
            ViewmodelMesh& L = meshes[li];
            if (!L.lens) continue;
            for (size_t k = 0; k < meshes.size() && k < gltf.primitives.size(); ++k) {
                const auto& prim = gltf.primitives[k];
                if (meshes[k].lens || prim.vertices.empty() || prim.emissive.x + prim.emissive.y + prim.emissive.z <= 0.0f) continue;
                glm::vec3 lo(1e9f), hi(-1e9f);
                for (const auto& v : prim.vertices) { lo = glm::min(lo, v.position); hi = glm::max(hi, v.position); }
                const glm::vec3 c = 0.5f * (lo + hi);
                const float off = glm::length(glm::vec2(c.y - L.lens_centre.y, c.z - L.lens_centre.z));
                const float ext = 0.5f * std::max(hi.y - lo.y, hi.z - lo.z);
                if (off > L.lens_radius * 0.34f || ext > L.lens_radius * 0.5f || std::abs(c.x - L.lens_centre.x) > 1.0f / std::max(scale, 1e-6f)) {
                    log::infof("viewmodel: %s: a glowing part %.0f mm off its lens's axis, %.1f mm across: not a sight's dot", path,
                               double(off) * 1000.0 * double(scale), double(ext) * 2000.0 * double(scale));
                    continue;
                }
                meshes[k].sight_dot = true;
                L.dot_centre = c;
                L.dot_radius = std::max(ext, 1e-5f);
                L.dot_color = prim.emissive;
                log::infof("viewmodel: %s: a sight's dot on its lens's axis (%.1f mm across, %.0f mm from the glass)", path, double(ext) * 2000.0 * double(scale), double(c.x - L.lens_centre.x) * 1000.0 * double(scale));
            }
        }
        if (caps_removed) log::infof("viewmodel: %s: %zu triangles of the housing behind its lenses left out (the sight is looked through)", path, caps_removed);
        log::infof("viewmodel: %s loaded with %zu primitives", path, meshes.size());
        return true;
    };

    // Weapon 0: the LR-9 laser rifle. Weapon 2: the MR-7 rifle.
    if (load_gun("assets/gun.glb", glm::vec3(0.1615f, -0.2270f, -0.2782f), viewmodel_gltf_, viewmodel_root_offset_, viewmodel_muzzle_, gun_fore_[0])) {
        viewmodel_proc_parts_.clear();
    } else {
        log::info("viewmodel: using procedural placeholder "
                  "(drop assets/gun.glb to override)");
    }
    if (!load_gun("assets/rifle.glb", glm::vec3(0.1617f, -0.2798f, -0.2809f), rifle_gltf_, rifle_root_offset_, rifle_muzzle_, gun_fore_[1]))
        log::info("viewmodel: no assets/rifle.glb - weapon 3 draws the laser gun");
    // The service pistol (tools/weapons/make_pistol.py): its box's centre placed so that the middle of its grip - 6.7 cm
    // behind, 2.4 cm under that centre, the script prints it - lies on WeaponDef::grip_r, where the firing hand is fitted.
    {
        const glm::vec3 place = anim::default_rifle().grip_r - glm::vec3(0.0004f, -0.0236f, 0.0667f);
        glm::vec4 none(0.0f); glm::vec3 mz(pistol_muzzle_);
        if (load_gun("assets/pistol.glb", place, pistol_gltf_[0], pistol_root_offset_[0], pistol_muzzle_, none, 0.2172f)) {
            pistol_muzzle_ = place + glm::vec3(0.0004f, 0.0524f, -0.1081f);      // (the bore's end, as the script prints it - not the slide's upper front edge)
            // (the coarse one: the same box but for what the decimation moved - placed by its own centre the same way)
            if (!load_gun("assets/pistol_lod1.glb", place, pistol_gltf_[1], pistol_root_offset_[1], mz, none, 0.2172f)) pistol_gltf_[1].clear();
        } else log::info("viewmodel: no assets/pistol.glb - an officer with a pistol holds the rifle");
    }
}

void VulkanEngine::destroy_viewmodel() {
    destroy_flashlight_meshes();
    corpses_destroy();
    destroy_player_body();
    destroy_static_clusters();
    destroy_part_cull();
    destroy_gpu_decals();
    destroy_paint();
    destroy_part_impostors();
    destroy_chr_occl();
    destroy_landmarks();
    for (auto& vm : viewmodel_gltf_) destroy_mesh(allocator_, vm.mesh);
    viewmodel_gltf_.clear();
    for (auto& list : pistol_gltf_) { for (auto& vm : list) destroy_mesh(allocator_, vm.mesh); list.clear(); }
    for (auto& vm : rifle_gltf_) destroy_mesh(allocator_, vm.mesh);
    rifle_gltf_.clear();
    viewmodel_proc_parts_.clear();
}

void VulkanEngine::draw_viewmodel(VkCommandBuffer cmd, const glm::mat4& vp_world,
                                  const glm::mat4& view_inv_world) {
    static const bool t_ride_cam = std::getenv("VIBE_TEST_RIDE_CAM") != nullptr;   // (read once: this runs every frame)
    // (a passenger leaned out of the window, seen from outside - VIBE_TEST_RIDE_CAM: the gun in the hands along the aim, from
    //  the leaned-out eye, as other machines draw it - multiplayer.cpp; 2026-11-28)
    const bool lean_out = !mp_->draw && jeep_ride_ >= 0 && t_ride_cam && ride_lean_ > 0.3f;
    const bool at_wheel = mp_->draw ? mp_->draw->seated : (jeep_driving() || car_entry_busy() || (jeep_ride_ >= 0 && t_ride_cam && !lean_out));      // (the driver: his body in the seat, nothing in his hands)
    glm::mat4 view_inv_lean = view_inv_world;
    if (lean_out) {
        const float yw = ride_aim_yaw_, pt = ride_aim_pitch_;
        const glm::vec3 f(std::sin(yw) * std::cos(pt), std::sin(pt), -std::cos(yw) * std::cos(pt));
        glm::vec3 r = glm::cross(f, glm::vec3(0.0f, 1.0f, 0.0f));
        r = glm::length(r) > 1e-3f ? glm::normalize(r) : glm::vec3(1.0f, 0.0f, 0.0f);
        const glm::vec3 e(ride_hip(jeep_ride_, ride_lean_) * glm::vec4(0.0f, 0.70f, 0.0f, 1.0f));
        view_inv_lean = glm::mat4(glm::vec4(r, 0.0f), glm::vec4(glm::cross(r, f), 0.0f), glm::vec4(-f, 0.0f), glm::vec4(e, 1.0f));
    }
    // Drawn relative to the camera: the weapon sits 30 cm from an eye that can be
    // hundreds of km from the world's origin, where a float is centimetres coarse -
    // "world position x view-projection" made it flicker and jump from about 50 km
    // up. Here the big numbers never meet: positions are (camera-relative) small,
    // and the matrix is projection x rotation. Only the lighting gets a world
    // position (pc.model), where a centimetre does not matter.
    const bool rel = (vp_world == current_frame_view_.vp);
    // (the frame's one relative view - state/rel_view.h: the bus's and the cars' parts are drawn from the same eye)
    const RelView* rv = rel ? &rel_view(uint64_t(frame_number_), current_frame_view_.proj, current_frame_view_.view, current_frame_view_.inv_view, current_frame_view_.eye_pos, story_active()) : nullptr;
    const glm::vec3 cam = rel ? rv->cam : glm::vec3(0.0f);
    glm::mat4 view_inv = view_inv_lean;
    view_inv[3] = glm::vec4(glm::vec3(view_inv_lean[3]) - cam, 1.0f);
    const glm::mat4 vp = rel ? rv->vp : vp_world;
    const glm::mat4 to_world = glm::translate(glm::mat4(1.0f), cam);
    // Another player's weapon stands in the world: its motion on screen is the camera's and its
    // own, like any other thing (held_motion: this frame's world place -> last frame's). Only
    // the player's own rides on the camera and has none.
    bool      held_moves = false;
    glm::mat4 held_motion(1.0f);
    auto draw_part = [&](const Mesh& m, const glm::mat4& model,
                         const glm::vec4& color, const glm::vec3& emissive,
                         bool full_emissive) {
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &m.vertex_buffer, &off);
        vkCmdBindIndexBuffer(cmd, m.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        PushConstants pc{};
        pc.mvp = vp * model;
        pc.model = to_world * model;
        // Viewmodel is camera-attached — prev_mvp = mvp gives zero motion,
        // which is what we want for SVGF (the gun shouldn't smear when the
        // camera turns even though world points "moved").
        pc.prev_mvp = pc.mvp;
        // Plus the jitter change: the gun is rendered with this frame's
        // jittered projection, so its previous-frame position is the same
        // clip point under the PREVIOUS jitter (clip.xy += (jc - jp) * w).
        // The shader's jitter cancel then yields exactly 0 (prev = mvp gave
        // -jitter delta and the gun edges shimmered under DLSS).
        if (rt_.fsr2_enabled) {
            glm::mat4 J(1.0f);
            const glm::vec2 dj = current_frame_view_.jitter - prev_jitter_;
            J[3][0] = dj.x;
            J[3][1] = dj.y;
            pc.prev_mvp = J * pc.mvp;
        }
        if (held_moves) pc.prev_mvp = prev_view_proj_ * (held_motion * pc.model);
        pc.color = color;
        pc.emissive = glm::vec4(emissive, full_emissive ? 1.0f : 0.0f);
        // No texture: albedo/normal index -1 (was left at 0, so the gun
        // was triplanar-tinted with the ground texture), uv scale 1.
        pc.tex_params = glm::vec4(-1.0f, -1.0f, 1.0f, -1.0f);      // (w -1: kept clean of the ground paste, cube.frag)
        vkCmdPushConstants(cmd, pipeline_layout_,
                           kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, m.index_count, 1, 0, 0, 0);
    };

    // Recoil: shift the entire viewmodel back along camera +Z (toward the
    // camera) by the kick curve. Camera looks down -Z, so positive +Z = back.
    // With a body, what is carried is placed by that character's animator (recoil, reload,
    // equip) - the same offset its hands were fitted to. Without one: the plain recoil kick.
    float kick = recoil_kick(recoil_timer_, kRecoilDuration, kRecoilStroke);
    glm::mat4 recoil_offset = glm::translate(glm::mat4(1.0f),
                                             glm::vec3(0.0f, 0.0f, kick));
    if (mp_->draw) { if (mp_->draw->animator || mp_->draw->own) recoil_offset = mp_->draw->weapon_offset; }
    else if (body_animator_ && game_.player_body) recoil_offset = body_weapon_offset_;
    glm::mat4 view_inv_recoil = view_inv * recoil_offset;
    if (mp_->draw && rel) {
        const MpAvatar& av = *mp_->draw;                               // (its held_* are mutable: a drawing record)
        const glm::mat4 held = view_inv_world * recoil_offset;
        const uint64_t f = uint64_t(frame_number_);
        if (av.held_frame != f) {
            av.held_prev = (av.held_frame + 1 == f) ? av.held : held;     // (not drawn last frame: no motion of its own)
            av.held = held;
            av.held_frame = f;
        }
        if (prev_view_proj_valid_) {
            held_moves = true;
            held_motion = av.held_prev * glm::inverse(av.held);
        }
    }
    // The player's own body and weapon only where the view has them (hud_mode.h: not from the
    // rocket camera, which stands far from where the player is).
    if (!mp_->draw && !hud_set().viewmodel) return;
    draw_player_body(cmd, vp, cam);        // (vp is camera-relative here: the body's world matrix has to be too)
    if (at_wheel) return;
    if (mp_->draw) {
        // The head is part of the skinned soldier (draw_player_body). Without its file: a box.
        if (!head_lod_[0].index_count) {
        const glm::mat4 hb = view_inv * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 0.09f));
        draw_part(cube_mesh_, hb * glm::scale(glm::mat4(1.0f), glm::vec3(0.17f, 0.22f, 0.20f)),
                  glm::vec4(0.62f, 0.47f, 0.38f, 1.0f), glm::vec3(0.0f), false);
        draw_part(cube_mesh_, hb * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.075f, 0.01f)) *
                              glm::scale(glm::mat4(1.0f), glm::vec3(0.22f, 0.13f, 0.25f)),
                  glm::vec4(0.16f, 0.20f, 0.12f, 1.0f), glm::vec3(0.0f), false);
        }
        if (mp_->draw->corpse || mp_->draw->unarmed) return;          // a body on the ground: no weapon in its hands
    }

    if (flashlight_on_) {              // the flashlight replaces the weapon in the hand
        draw_flashlight_model(cmd, vp);
        return;
    }
    if (holstered_ && !mp_->draw) return;      // empty hands (key 0: game/weapon_select.h) - the arms hang, nothing in them
    if (weapon_ == 1) {
        // Airstrike tablet: a ruggedised slab held low on the right, tilted
        // up toward the eye, with a lit screen (status colour), a target
        // reticle on it and a stub antenna. Camera space: +X right, +Y up,
        // -Z forward; the cube mesh is a unit cube.
        const float now = static_cast<float>(glfwGetTime());
        const glm::mat4 base = view_inv_recoil *
            glm::translate(glm::mat4(1.0f), glm::vec3(0.155f, -0.165f + 0.004f * std::sin(now * 1.3f), -0.40f)) *
            glm::rotate(glm::mat4(1.0f), glm::radians(-14.0f), glm::vec3(0.0f, 1.0f, 0.0f)) *
            glm::rotate(glm::mat4(1.0f), glm::radians(52.0f), glm::vec3(1.0f, 0.0f, 0.0f));
        auto box = [&](glm::vec3 c, glm::vec3 size, glm::vec4 col, glm::vec3 emis, bool full) {
            draw_part(cube_mesh_, base * glm::translate(glm::mat4(1.0f), c) * glm::scale(glm::mat4(1.0f), size),
                      col, emis, full);
        };
        const glm::vec4 shell(0.07f, 0.075f, 0.07f, 1.0f), rubber(0.03f, 0.03f, 0.03f, 1.0f);
        // Status colour: ready = green, inbound = amber (blinking), bomb
        // away = red, cooldown = dim.
        glm::vec3 scr(0.05f, 0.9f, 0.45f);
        float lum = 1.6f;
        if (airstrike_.phase == 1) { scr = glm::vec3(1.0f, 0.62f, 0.08f); lum = 1.2f + 0.9f * (0.5f + 0.5f * std::sin(now * 10.0f)); }
        else if (airstrike_.phase == 2) { scr = glm::vec3(1.0f, 0.12f, 0.05f); lum = 2.4f; }
        else if (airstrike_.phase == 3) { scr = glm::vec3(0.3f, 0.35f, 0.32f); lum = 0.6f; }
        box(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.215f, 0.014f, 0.150f), shell, glm::vec3(0.0f), false);          // body
        for (float sx : { -1.0f, 1.0f })                                                                    // rubber corners
            for (float sz : { -1.0f, 1.0f })
                box(glm::vec3(sx * 0.103f, 0.0f, sz * 0.070f), glm::vec3(0.022f, 0.018f, 0.022f), rubber, glm::vec3(0.0f), false);
        box(glm::vec3(0.0f, 0.0078f, 0.0f), glm::vec3(0.185f, 0.0012f, 0.122f), glm::vec4(scr * 0.10f, 1.0f), scr * (0.35f * lum), true);   // screen
        // Reticle: cross + box, brighter than the screen.
        const glm::vec3 hot = scr * (1.5f * lum);
        box(glm::vec3(0.0f, 0.0090f, 0.0f), glm::vec3(0.150f, 0.0008f, 0.0022f), glm::vec4(scr, 1.0f), hot, true);
        box(glm::vec3(0.0f, 0.0090f, 0.0f), glm::vec3(0.0022f, 0.0008f, 0.100f), glm::vec4(scr, 1.0f), hot, true);
        for (float sx : { -1.0f, 1.0f }) box(glm::vec3(sx * 0.026f, 0.0090f, 0.0f), glm::vec3(0.0022f, 0.0008f, 0.054f), glm::vec4(scr, 1.0f), hot, true);
        for (float sz : { -1.0f, 1.0f }) box(glm::vec3(0.0f, 0.0090f, sz * 0.026f), glm::vec3(0.054f, 0.0008f, 0.0022f), glm::vec4(scr, 1.0f), hot, true);
        box(glm::vec3(0.094f, 0.004f, -0.105f), glm::vec3(0.008f, 0.008f, 0.070f), rubber, glm::vec3(0.0f), false);                     // antenna
        box(glm::vec3(0.094f, 0.004f, -0.142f), glm::vec3(0.010f, 0.010f, 0.010f), glm::vec4(scr, 1.0f), scr * lum, true);             // antenna LED
        return;
    }
    // Reloading: the magazine in the support hand (out on the way down, a fresh one back up).
    {
        const anim::CharacterAnimator* an = mp_->draw ? mp_->draw->animator.get() : (game_.player_body ? body_animator_.get() : nullptr);
        if (an && an->magazine_in_hand())
            draw_part(cube_mesh_, view_inv_recoil * glm::translate(glm::mat4(1.0f), an->magazine_position() + glm::vec3(0.0f, 0.045f, 0.0f)) *
                                  glm::rotate(glm::mat4(1.0f), glm::radians(8.0f), glm::vec3(1.0f, 0.0f, 0.0f)) *
                                  glm::scale(glm::mat4(1.0f), glm::vec3(0.028f, 0.105f, 0.050f)),
                      glm::vec4(0.09f, 0.10f, 0.11f, 1.0f), glm::vec3(0.0f), false);
    }
    // An officer's service pistol (MpAvatar::pistol - npc_world.cpp): the coarse model from the middle level of detail on.
    if (mp_->draw && mp_->draw->pistol && !pistol_gltf_[0].empty()) {
        const int l = mp_->draw->mesh_lod >= 1 && !pistol_gltf_[1].empty() ? 1 : 0;
        const glm::mat4 root = view_inv_recoil * pistol_root_offset_[l];
        for (const auto& vm : pistol_gltf_[l]) draw_part(vm.mesh, root, vm.base_color, vm.emissive, false);
        return;
    }
    {   // weapon 2 is the rifle (when its model is there), otherwise the laser gun
        const bool rifle = weapon_ == 2 && !rifle_gltf_.empty();
        const auto& meshes = rifle ? rifle_gltf_ : viewmodel_gltf_;
        if (!meshes.empty()) {
            glm::mat4 root = view_inv_recoil * (rifle ? rifle_root_offset_ : viewmodel_root_offset_);
            const bool lens_hr = rel && glass_lens_hr_target() != VK_NULL_HANDLE;
            for (const auto& vm : meshes) {
                // (a red dot: the lens draws it, sharp, when it is drawn after the upscaler - glass.cpp)
                if (vm.sight_dot && lens_hr) continue;
                // (a sight's lens is glass: left for the glass pass, after the lighting - glass.cpp)
                if (vm.lens && rel) { glass_lens(vm, root, vp, mp_->draw == nullptr, rifle); continue; }
                draw_part(vm.mesh, root, vm.base_color, vm.emissive, false);
            }
            return;
        }
    }

    for (const auto& p : viewmodel_proc_parts_) {
        glm::mat4 world = view_inv_recoil * p.local;
        const Mesh& mesh = (p.kind == ViewmodelPart::Kind::Cube)
                              ? cube_mesh_ : cylinder_mesh_;
        draw_part(mesh, world, p.color, glm::vec3(0.0f), false);
    }

    // Muzzle flash: a bright, short-lived emissive blob just past the muzzle
    // tip. Bloom downstream halos it dramatically. Anchored so the
    // back face of the (scale-animated) cube always sits past the
    // barrel tip — without this, the small fade-in/out cube floats
    // forward of the tip because scale shrinks but center stays fixed.
    if (muzzle_flash_timer_ > 0.0f) {
        const float barrel_tip_z = viewmodel_muzzle_.z;
        float t = std::min(1.0f, muzzle_flash_timer_ / kMuzzleFlashDuration);
        float intensity = t * t;
        float core_size = 0.04f * (0.6f + 0.4f * t);   // full cube size
        // Center the cube so its back face (toward camera) is exactly at
        // the barrel tip independent of size: center_z = tip - half_size.
        float core_z = barrel_tip_z - core_size * 0.5f;
        glm::vec3 muzzle(viewmodel_muzzle_.x, viewmodel_muzzle_.y, core_z);
        glm::mat4 base = glm::translate(glm::mat4(1.0f), muzzle);

        glm::mat4 core = view_inv_recoil * base *
                         glm::scale(glm::mat4(1.0f), glm::vec3(core_size));
        glm::vec3 core_emi = glm::vec3(8.0f, 6.5f, 3.0f) * intensity;
        draw_part(cube_mesh_, core, glm::vec4(1.0f, 0.85f, 0.45f, 1.0f),
                  core_emi, true);

        glm::mat4 rotX90 = glm::rotate(glm::mat4(1.0f),
                                       glm::radians(90.0f),
                                       glm::vec3(1.0f, 0.0f, 0.0f));
        glm::mat4 tongue = view_inv_recoil * base *
                           glm::translate(glm::mat4(1.0f),
                                          glm::vec3(0.0f, 0.0f, -0.06f * t)) *
                           rotX90 *
                           glm::scale(glm::mat4(1.0f),
                                      glm::vec3(0.025f, 0.06f * t, 0.025f));
        glm::vec3 tongue_emi = glm::vec3(6.0f, 4.5f, 1.6f) * intensity;
        draw_part(cylinder_mesh_, tongue, glm::vec4(1.0f, 0.78f, 0.30f, 1.0f),
                  tongue_emi, true);
    }
}

void VulkanEngine::rebuild_dyn_render_cache() {
    // Resize without reset so we can reuse cached transforms for sleeping
    // bodies.
    dyn_render_cache_.resize(dyn_props_.size());
    if (!physics_) return;
    for (size_t i = 0; i < dyn_props_.size(); ++i) {
        DynRender& dr = dyn_render_cache_[i];
        const uint32_t body = dyn_props_[i].body_id;
        const auto handle = dyn_props_[i].jolt_handle;
        const bool slot_matches = dr.valid && dr.body_id == body;
        // Reuse cached transform if the slot still maps to the same body AND
        // Jolt has put it to sleep.
        if (slot_matches && !physics_->is_body_active_h(handle)) {
            // Sleeping → no motion this frame. Drag prev_world forward.
            dr.prev_world = dr.world;
            // Sleeping bodies: prev_model trails the cached model so
            // motion-vec emit stays zero. (model itself is unchanged.)
            dr.prev_model = dr.model;
            continue;
        }
        // Capture the prior world AND model before we overwrite them.
        glm::mat4 captured_prev = slot_matches ? dr.world : glm::mat4(1.0f);
        glm::mat4 captured_prev_model = slot_matches ? dr.model : glm::mat4(1.0f);
        if (!physics_->get_body_world_matrix_h(handle, dr.world)) {
            dr.valid = false;
            dr.body_id = 0;
            continue;
        }
        if (!slot_matches) captured_prev = dr.world;
        dr.prev_world = captured_prev;
        // World-space AABB of an axis-aligned local box under an affine
        // transform. Shared helper -- exact for any non-shearing transform
        // (which is all Jolt rigid bodies produce).
        world_aabb_of_box(dr.world, dyn_props_[i].full_size * 0.5f,
                          dr.aabb_min, dr.aabb_max);
        dr.valid   = true;
        dr.body_id = body;
        // Bake `world * scale(full_size)` once per frame. Was done
        // per-draw in 4 sites (depth pass, shadow_lr pass, color pass,
        // TLAS writer); ~60 boxes * 4 sites = ~240 mat4 muls/frame
        // collapsed to ~60. The scale matrix itself is a 9-mul build
        // we now do once per body instead of per-pass.
        const glm::mat4 scale_m = glm::scale(glm::mat4(1.0f),
                                              dyn_props_[i].full_size);
        dr.model      = dr.world * scale_m;
        // First-frame-of-slot guard mirrors captured_prev above: keep
        // motion-vec emit zero by holding prev_model == model.
        dr.prev_model = slot_matches ? captured_prev_model : dr.model;
    }
}

void VulkanEngine::rebuild_tick_aabbs() {
    // Static level + every dynamic box's world-space AABB envelope. With
    // rotated boxes we use the AABB of the rotated cube (over-approximation)
    // — the player's collision is still solid against tilted falling crates.
    //
    // Broadphase: the world has tens of thousands of static colliders (every
    // tree trunk), and the slide move tests each one several times per tick.
    // Only the ones in a 24 m column around the player are handed over; the
    // set is refreshed before the player can reach its edge (8 m of travel),
    // when a source list changes size, and every 15 ticks regardless (so an
    // in-place edit of a collider is picked up within a quarter second).
    {
        constexpr float kNearRadius = 24.0f, kRefreshDist = 8.0f;
        // VIBE_WALK_OLD=1: the walker as before 2026-11-27 (boxes for boulders and trunks; the
        // lane's stones and the water's boulders after the static prefix: no step onto them)
        static const bool kWalkOld = std::getenv("VIBE_WALK_OLD") != nullptr;
        const glm::vec2 c(player_.position.x, player_.position.z);
        const size_t nw = world_.aabbs.size(), nv = voxel_->collision_aabbs.size();
        const glm::vec2 dc = c - near_static_center_;
        if (near_static_src_[0] != nw || near_static_src_[1] != nv ||
            ++near_static_age_ >= 15 || glm::dot(dc, dc) > kRefreshDist * kRefreshDist) {
            near_static_.clear();
            near_round_.clear();
            auto take = [&](const std::vector<collision::AABB>& src) {
                for (const auto& a : src)
                    if (a.max.x >= c.x - kNearRadius && a.min.x <= c.x + kNearRadius &&
                        a.max.z >= c.y - kNearRadius && a.min.z <= c.y + kNearRadius)
                        (a.round && !kWalkOld ? near_round_ : near_static_).push_back(a);
            };
            take(world_.aabbs);
            take(pkg_colliders());              // the place packages' (package_stream.cpp: of those within reach)
            if (site_here()) take(site_cols_);  // the site's, where the engine is at one (sites.cpp)
            take(wv_cols_);                     // trees beyond the home tile (veg_stream.cpp)
            take(obj_cols_);                    // the solid objects of the object fields near the player (objects.cpp)
            // Voxel-tower solid boxes count as STATIC geometry (auto step-up
            // onto carved ledges works): they stay in the static prefix.
            take(voxel_->collision_aabbs);
            near_static_center_ = c;
            near_static_src_[0] = nw; near_static_src_[1] = nv;
            near_static_age_ = 0;
        }
    }
    static const bool kWalkOld = std::getenv("VIBE_WALK_OLD") != nullptr;
    tick_aabbs_.assign(near_static_.begin(), near_static_.end());
    tick_rounds_.assign(near_round_.begin(), near_round_.end());
    if (!kWalkOld) {
        // The castle lane's stones stand still: in the static prefix, so a walker steps onto a low
        // one (after it, as before, they counted as moving boxes - no step-up - and a knee-high
        // stone stopped the walk dead).
        if (globe::current().home)
            for (const collision::AABB& a : lane_rock_cols_)
                if (std::abs(0.5f * (a.min.x + a.max.x) - player_.position.x) < 12.0f && std::abs(0.5f * (a.min.z + a.max.z) - player_.position.z) < 12.0f) tick_aabbs_.push_back(a);
        // The boulders in the water (water_fx.cpp water_boulder_add: a box of 0.7 r either way,
        // from 0.35 r under the ground to 0.6 r over it, round a stone of radius r drawn 0.35 r
        // under the ground): as the round stones they are.
        std::vector<collision::AABB> wb;
        water_boulder_colliders(player_.position, 6.0f, wb);
        for (collision::AABB a : wb) {
            const float r = 0.5f * (a.max.x - a.min.x) / 0.7f, ground = a.max.y - 0.6f * r;
            const glm::vec2 c(0.5f * (a.min.x + a.max.x), 0.5f * (a.min.z + a.max.z));
            a.min = glm::vec3(c.x - 0.95f * r, ground - 0.35f * r - 0.95f * r, c.y - 0.95f * r);
            a.max = glm::vec3(c.x + 0.95f * r, ground - 0.35f * r + 0.95f * r, c.y + 0.95f * r);
            a.round = 1;
            tick_rounds_.push_back(a);
        }
    }
    tick_static_count_ = tick_aabbs_.size();
    if (!physics_) return;
    if (dyn_tick_aabb_cache_.size() != dyn_props_.size()) {
        dyn_tick_aabb_cache_.resize(dyn_props_.size());
    }
    for (size_t idx = 0; idx < dyn_props_.size(); ++idx) {
        const auto& dp = dyn_props_[idx];
        DynTickAabb& slot = dyn_tick_aabb_cache_[idx];
        // Slot identity check: the cached entry is only valid if it was
        // populated for THIS body. FIFO eviction (front-erase + push_back)
        // shifts every other slot down by 1, so a slot's body identity can
        // change without dyn_props_.size() changing. Without this guard the
        // stale cached AABB describes a now-removed box and the player
        // walks through the new occupant.
        const bool slot_matches = slot.body_id == dp.body_id;
        const bool active = physics_->is_body_active_h(dp.jolt_handle);
        if (slot_matches && !active) {
            // Sleeping body in a slot we already populated → AABB hasn't
            // moved since last compute, reuse.
            tick_aabbs_.push_back(slot.aabb);
            continue;
        }
        glm::mat4 m;
        if (!physics_->get_body_world_matrix_h(dp.jolt_handle, m)) {
            slot.body_id = 0;   // mark invalid
            continue;
        }
        glm::vec3 mn, mx;
        world_aabb_of_box(m, dp.full_size * 0.5f, mn, mx);
        slot.aabb = {mn, mx};
        slot.body_id = dp.body_id;
        tick_aabbs_.push_back(slot.aabb);
    }
    jeep_player_colliders(tick_aabbs_);          // the cars (not the one the player sits in)
    wdoor_player_colliders(tick_aabbs_);         // the doors' leaves as they stand now (doors.cpp)
    glass_player_colliders(tick_aabbs_);         // the panes still standing in a sheet of glass that has lost one (glass.cpp)
    if (kWalkOld && globe::current().home)         // the castle lane's stones near the player
        for (const collision::AABB& a : lane_rock_cols_)
            if (std::abs(0.5f * (a.min.x + a.max.x) - player_.position.x) < 12.0f && std::abs(0.5f * (a.min.z + a.max.z) - player_.position.z) < 12.0f) tick_aabbs_.push_back(a);
    // (the rock formations are not boxes: the walker meets their surface - game_loop.cpp rock_walk)
    if (kWalkOld) water_boulder_colliders(player_.position, 6.0f, tick_aabbs_);      // the boulders in the stream and the river's shallows (water_fx.cpp)
}

void VulkanEngine::init_doors() {
    // North entrance gap is at z = +11 (castle outer wall half-extent =
    // 11 m), centered on x = 0, gap width 3.2 m, clearance ~3.6 m
    // (set in game/level.cpp). Two panels meet at x = 0 when closed; each
    // hinges on its outer edge so opening swings the inner edges outward
    // away from the courtyard, leaving a clear archway for the player to
    // walk through.
    const float plateau_y       = 22.0f;
    const float ent_half        = 1.6f;
    const float gate_z          = 11.0f;
    const float panel_w_half    = 0.814f;   // 0.78 × 2 = 1.56 m; sub-2 cm gap
                                            // at meet line so the closed
                                            // panels don't z-fight in the
                                            // middle
    const float panel_h_half    = 1.80f;   // 3.4 m tall — fits in 3.6 m gap
    const float panel_t_half    = 0.06f;   // 12 cm thick wooden plank
    const float y_center        = plateau_y + panel_h_half + 0.03f;   // top + hinge edge sit a few cm INSIDE the stone: the
                                            // wall relief is cut back from the opening, so a door
                                            // that only touches it leaves slits of light

    auto make_door = [&](float hinge_x, float closed_dx, float open_a) {
        Door d{};
        d.hinge_world   = glm::vec3(hinge_x, y_center, gate_z);
        d.closed_offset = glm::vec3(closed_dx, 0.0f, 0.0f);
        d.half_size     = glm::vec3(panel_w_half, panel_h_half, panel_t_half);
        d.open_angle    = open_a;
        d.angle         = 0.0f;
        return d;
    };
    // Panels now swing INWARD (toward the courtyard): the gatehouse has a
    // round-arched front passage that an outward swing would clip into.
    // Left panel: hinge on -X side, swings outward (toward +Z) by ~85°.
    doors_.push_back(make_door(-ent_half, +panel_w_half - 0.03f, -1.48f));
    // Right panel: hinge on +X side, swings outward by -85°.
    doors_.push_back(make_door(+ent_half, -panel_w_half + 0.03f, +1.48f));
}

void VulkanEngine::update_doors(float dt) {
    if (doors_.empty()) return;
    // Trigger distance is measured from the player's eye to the midpoint
    // between the two hinges. 5 m gives the doors time to swing fully
    // open at a normal walking pace before the player reaches the gap.
    glm::vec3 mid(0.0f);
    for (const auto& d : doors_) mid += d.hinge_world;
    mid /= float(doors_.size());

    const float dist = glm::length(player_.eye_position() - mid);
    constexpr float kOpenRadius = 5.0f;
    constexpr float kCloseDelay = 3.0f;     // seconds after leaving range
    if (dist < kOpenRadius) door_far_time_ = 0.0f;
    else                    door_far_time_ += dt;
    const bool want_open = door_far_time_ < kCloseDelay;

    const float lerp_k = std::min(1.0f, 4.0f * dt);   // ~250 ms time constant
    for (auto& d : doors_) {
        const float target = want_open ? d.open_angle : 0.0f;
        d.angle += (target - d.angle) * lerp_k;
    }
}

void VulkanEngine::draw_doors(VkCommandBuffer cmd, const glm::mat4& vp,
                              const glm::mat4& prev_vp) {
    if (doors_.empty()) return;
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &cube_mesh_.vertex_buffer, &off);
    vkCmdBindIndexBuffer(cmd, cube_mesh_.index_buffer, 0, VK_INDEX_TYPE_UINT32);
    for (const auto& d : doors_) {
        // Hinge-relative rotation: translate the local cube origin to the
        // panel centre via closed_offset, rotate around the hinge, then
        // place the whole thing in world. cube mesh is unit-cube
        // (-0.5..+0.5), so scale by full panel dimensions (2 × half).
        const glm::mat4 model =
            glm::translate(glm::mat4(1.0f), d.hinge_world) *
            glm::rotate(glm::mat4(1.0f), d.angle, glm::vec3(0, 1, 0)) *
            glm::translate(glm::mat4(1.0f), d.closed_offset) *
            glm::scale(glm::mat4(1.0f), d.half_size * 2.0f);
        PushConstants pc{};
        pc.mvp        = vp * model;
        pc.model      = model;
        pc.prev_mvp   = prev_vp * model;
        pc.color      = glm::vec4(0.55f, 0.33f, 0.16f, 1.0f);   // wood tint
        pc.emissive   = glm::vec4(0.0f);
        // Wood048 lives at albedo index 2 (see init_textures specs[]).
        // tex_params.x/y = albedo+normal slot, .z = uv scale, .w = 0 →
        // world-space triplanar so the planks read consistently across
        // both panels.
        pc.tex_params = glm::vec4(2.0f, 2.0f, 0.7f, 0.0f);
        vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages,
                           0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, cube_mesh_.index_count, 1, 0, 0, 0);
    }
}

void VulkanEngine::spawn_random_box() {
    if (!physics_) return;

    // Spawn around the castle: XY/Z spread covers the keep + courtyard;
    // height seeds well above the highest tower so crates fall onto the
    // walkway / merlons / outside the perimeter.
    //   - terrain plateau ~y22, castle interior ~y22..27, towers ~y32
    //   - spawn 38..50m so crates have airtime to scatter realistically.
    const float plateau_y = terrain_data_.heights.empty() ? 0.0f : 22.0f;
    glm::vec3 pos(frand_range(spawn_rng_state_, -16.0f, 16.0f),
                  plateau_y + frand_range(spawn_rng_state_, 16.0f, 28.0f),
                  frand_range(spawn_rng_state_, -16.0f, 16.0f));

    glm::vec3 euler(frand_range(spawn_rng_state_, -1.2f, 1.2f),
                    frand_range(spawn_rng_state_, -1.2f, 1.2f),
                    frand_range(spawn_rng_state_, -1.2f, 1.2f));

    float side = frand_range(spawn_rng_state_, 0.30f, 0.75f);
    glm::vec3 he(side, side * frand_range(spawn_rng_state_, 0.7f, 1.3f), side);

    static const glm::vec3 palette[] = {
        {1.00f, 0.40f, 0.40f}, {0.40f, 1.00f, 0.40f}, {0.40f, 0.55f, 1.00f},
        {1.00f, 1.00f, 0.30f}, {1.00f, 0.50f, 1.00f}, {0.40f, 1.00f, 1.00f},
        {1.00f, 0.70f, 0.30f}, {0.70f, 0.30f, 0.85f}, {0.85f, 0.85f, 0.85f},
    };
    constexpr int kPaletteCount = sizeof(palette) / sizeof(palette[0]);
    glm::vec3 col = palette[xorshift32(spawn_rng_state_) % kPaletteCount];

    uint32_t id = physics_->add_dynamic_box(pos, he, euler);
    if (id == 0) return;
    DynamicProp p{};
    p.body_id = id;
    p.jolt_handle = physics_->handle_of(id);
    p.full_size = he * 2.0f;
    p.fallback_color = glm::vec4(col, 1.0f);
    int tex = 1 + static_cast<int>(xorshift32(spawn_rng_state_) % 4u);
    p.tex_albedo = tex;
    p.tex_normal = tex;
    p.uv_scale = 1.5f;
    p.color = glm::vec4(glm::mix(glm::vec3(0.9f), col, 0.4f), 1.0f);
    dyn_props_.push_back(p);

    // FIFO eviction: drop the oldest while we exceed the cap.
    while (static_cast<int>(dyn_props_.size()) > kMaxDynProps) {
        physics_->remove_body(dyn_props_.front().body_id);
        dyn_props_.erase(dyn_props_.begin());
    }
}

} // namespace vibe
