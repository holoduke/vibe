// THIRD PERSON: the over-the-shoulder camera (T toggles it, the middle mouse button swaps the
// shoulder; setting `third_person`, saved). On foot and swimming only - in a car, an aircraft,
// getting in or out, the rocket camera, the views keep their own cameras (hud_mode() is OnFoot).
//
//  - The camera: behind and to the right of the body, a little above the head (2.7 m back, 0.6 m
//    to the side), looking the way the view looks (mouse / look stick as always). Aiming (right
//    mouse) brings it in to 1.25 m over the shoulder and narrows the view (world_render.cpp).
//    Something between the head and the camera (the physics' bodies - walls, cars, rocks - the
//    player's static colliders, the ground) pulls it in at once; it eases back out. Placed from
//    the interpolated eye of the frame (compute_frame_view), so it follows without jitter.
//  - The crosshair stays in the middle of the screen. Where it points is the first thing the ray
//    from the camera meets BEYOND the body (aim_point); a shot leaves the body's eye toward that
//    point (shot_aim), so it goes where the crosshair is, the barrel's own place only shaping the
//    tracer (combat.cpp).
//  - The body: the local player's own animator, posed as other players see it (first_person off:
//    the rifle shouldered, the head drawn), drawn by the path that draws another player
//    (draw_viewmodel with mp_->draw = this body: motion vectors of its own, the gun in its hands).
//    It turns to the aim when aiming or for 1.5 s after a shot, else to where it goes; standing
//    still it keeps its way. The keys move along the VIEW (player_body.cpp: the wish).
//  - Multiplayer: nothing new is sent - others see the view's yaw as before (the body here can
//    face elsewhere while running; their copy faces the view).
//
// Test hooks: VIBE_TEST_TPS=1 / 0 (on / off, whatever the setting says), VIBE_TEST_TPS_LEFT=1
// (the left shoulder), VIBE_LOG_TPS=1 (camera, distance, aim point once a second),
// VIBE_LOG_HEIGHTS=1 (the player's eye and the nearest drawn person's head, every 2 s).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/hud_mode.h"
#include "engine/vk_engine/state/tps.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/people.h"
#include "engine/physics_world.h"
#include "engine/window.h"
#include "engine/log.h"
#include "game/collision.h"

#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vibe {

namespace {
// The camera's place over the shoulder (metres): back along the view, to the side, above the eye.
constexpr float kBack = 2.7f, kSide = 0.6f, kUp = 0.22f;
constexpr float kBackAds = 1.25f, kSideAds = 0.5f, kUpAds = 0.10f;
constexpr float kMargin = 0.22f;          // kept between the camera and what it would meet
constexpr float kAimRange = 1500.0f;      // the crosshair's ray (beyond: a point that far out)
constexpr float kShotHold = 1.5f;         // seconds the body keeps facing the aim after a shot

float ease(float dt, float tau) { return 1.0f - std::exp(-dt / std::max(tau, 1e-4f)); }
float wrap_pi(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }
}  // namespace

void VulkanEngine::tps_destroy() { delete tps_; tps_ = nullptr; }

bool VulkanEngine::tps_active() const {
    return game_.third_person && body_animator_ && !body_bones_.empty() && !fly_mode_ && !pilot_flying() &&
           hud_mode() == HudMode::OnFoot;
}

void VulkanEngine::tps_keys(const InputFrame& in) {
    if (!tps_) tps_ = new TpsState();
    TpsState& S = *tps_;
    static bool test_done = false;
    if (!test_done) {
        test_done = true;
        if (const char* e = std::getenv("VIBE_TEST_TPS")) game_.third_person = std::atoi(e) != 0;
        if (const char* e = std::getenv("VIBE_TEST_TPS_LEFT")) game_.third_person_left = std::atoi(e) != 0;
    }
    if (state_ == State::Playing) {
        if (in.tps_key && !S.prev_key) {
            game_.third_person = !game_.third_person;
            log::infof("[tps] third person %s (T)", game_.third_person ? "on" : "off");
        }
        if (in.shoulder_key && !S.prev_shoulder && tps_active()) game_.third_person_left = !game_.third_person_left;
    }
    S.prev_key = in.tps_key;
    S.prev_shoulder = in.shoulder_key;

    // VIBE_LOG_HEIGHTS=1: how tall the player stands against the people drawn near (by numbers).
    static const bool log_h = std::getenv("VIBE_LOG_HEIGHTS") != nullptr;
    if (log_h && frame_number_ % 240 == 0) {
        const float eye_feet = game::Player::kHalfExtents.y + player_.eye_offset_y();
        const float ground = sample_terrain_height(player_.position.x, player_.position.z);
        const int head = body_bone("Head");
        log::infof("[heights] player: eye %.3f m above the feet (capsule %.2f m, crouch %.2f), eye %.2f m above the ground here; body scale %.3f -> "
                   "the soldier's crown %.3f m; field of view %.0f across at 16:9 = %.1f vertical, %.0f across this %ux%u window",
                   double(eye_feet), double(2.0f * game::Player::kHalfExtents.y), double(player_.crouch_factor),
                   double(player_.eye_position().y - ground), double(body_scale_), double(1.891f * body_scale_),
                   double(rt_.fov_horizontal_deg), double(rt_.fov_vertical_deg()),
                   double(glm::degrees(2.0f * std::atan(std::tan(glm::radians(rt_.fov_vertical_deg()) * 0.5f) * float(swapchain_extent_.width) / float(std::max(1u, swapchain_extent_.height))))),
                   swapchain_extent_.width, swapchain_extent_.height);
        const MpAvatar* best = nullptr; float bd = 12.0f;
        for (const MpAvatar& a : npc_bodies_) {
            if (!a.drawn) continue;
            const float d = glm::distance(glm::vec3(a.model[3]), player_.position);
            if (d < bd) { bd = d; best = &a; }
        }
        if (best && head >= 0 && best->pose_rows.size() >= size_t(head + 1) * 3) {
            const MpAvatar& a = *best;
            const PersonLook L = a.person ? people_look(a.person, a.dress) : people_soldier_look();
            const glm::mat4 bm = a.model * glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width));
            const glm::vec4* r = &a.pose_rows[size_t(head) * 3];
            const bool built = a.build > 0 && a.build < kPeopleBuilds && people_ && people_->build_joints[a.build].size() > size_t(head);
            const glm::vec3 rest = built ? people_->build_joints[a.build][size_t(head)] : body_bones_[size_t(head)].head;
            const glm::vec3 posed(glm::dot(glm::vec3(r[0]), rest) + r[0].w, glm::dot(glm::vec3(r[1]), rest) + r[1].w, glm::dot(glm::vec3(r[2]), rest) + r[2].w);
            const glm::vec3 hw(bm * glm::vec4(posed, 1.0f));
            const float feet = a.model[3].y;
            // (the crown over the head joint and the eye over it, from the meshes: 1.891 and 1.771 against the joint's 1.736 model units)
            log::infof("[heights] nearest person %.1f m away (%s, build %d, height x%.3f): head joint %.3f m above its feet -> eye ~%.3f, crown ~%.3f m",
                       double(bd), L.female ? "a woman" : "a man", int(a.build), double(L.height), double(hw.y - feet),
                       double(hw.y - feet + 0.035f * body_scale_ * L.height), double(hw.y - feet + 0.155f * body_scale_ * L.height));
        }
    }
}

// The first thing on the segment a -> a + dir * len: the physics' bodies, the player's static
// colliders, the ground. Returns the free length.
static float tps_free_len(const VulkanEngine* e, const PhysicsWorld* ph, const std::vector<collision::AABB>& boxes, size_t n_static,
                          glm::vec3 a, glm::vec3 dir, float len, float (VulkanEngine::*ground)(float, float) const) {
    float best = len;
    if (ph) {
        const PhysicsWorld::RayHit h = ph->raycast(a, dir, len);
        if (h.hit) best = std::min(best, h.distance);
    }
    const glm::vec3 b = a + dir * len;
    for (size_t i = 0; i < std::min(n_static, boxes.size()); ++i) {
        float t;
        if (collision::segment_aabb(a, b, boxes[i].min, boxes[i].max, t) && t > 0.0f) best = std::min(best, t * len);
    }
    // the ground: a few samples along it (the camera stays a little above it)
    const int n = 6;
    for (int i = 1; i <= n; ++i) {
        const float s = best * float(i) / float(n);
        const glm::vec3 p = a + dir * s;
        if (p.y < (e->*ground)(p.x, p.z) + 0.15f) { best = std::max(0.0f, best * float(i - 1) / float(n)); break; }
    }
    return best;
}

// What the crosshair is on: from the camera along the view, beyond the body.
static glm::vec3 tps_aim_point(const VulkanEngine* e, const PhysicsWorld* ph, glm::vec3 cam, glm::vec3 fwd, glm::vec3 eye,
                               float (VulkanEngine::*ground)(float, float) const) {
    const float t0 = std::max(0.0f, glm::dot(eye - cam, fwd)) + 0.3f;
    const glm::vec3 a = cam + fwd * t0;
    float hit = kAimRange;
    if (ph) {
        const PhysicsWorld::RayHit h = ph->raycast(a, fwd, kAimRange);
        if (h.hit) hit = h.distance;
    }
    // the ground (where the physics has no ground: the world beyond the home tile)
    float s = 0.0f, step = 1.0f, prev = 0.0f;
    while (s < std::min(hit, 600.0f)) {
        s = std::min(s + step, std::min(hit, 600.0f));
        const glm::vec3 p = a + fwd * s;
        if (p.y < (e->*ground)(p.x, p.z)) {
            float lo = prev, hi = s;
            for (int k = 0; k < 6; ++k) { const float m = 0.5f * (lo + hi); const glm::vec3 q = a + fwd * m; if (q.y < (e->*ground)(q.x, q.z)) hi = m; else lo = m; }
            hit = hi;
            break;
        }
        prev = s;
        step = std::min(step * 1.12f, 12.0f);
    }
    return a + fwd * hit;
}

bool VulkanEngine::tps_camera(glm::mat4& view) {
    if (!tps_) tps_ = new TpsState();
    TpsState& S = *tps_;
    S.body_ok = false;
    S.on = tps_active();
    if (!S.on) { S.dist = -1.0f; S.body_yaw_set = false; S.have_prev = false; return false; }
    const float dt = glm::clamp(last_frame_dt_, 0.0f, 0.1f);
    const glm::vec3 eye = player_.eye_position();          // (the caller has the interpolated position in place)
    const glm::vec3 fwd = player_.forward();
    const glm::vec3 right = player_.right();
    S.ads += ((body_aim_ ? 1.0f : 0.0f) - S.ads) * ease(dt, 0.08f);
    S.side += ((game_.third_person_left ? -1.0f : 1.0f) - S.side) * ease(dt, 0.12f);
    const float back = glm::mix(kBack, kBackAds, S.ads), side = glm::mix(kSide, kSideAds, S.ads) * S.side, up = glm::mix(kUp, kUpAds, S.ads);
    const auto ground = &VulkanEngine::sample_terrain_height;
    const PhysicsWorld* ph = physics_.get();
    const size_t ns = tick_static_count_;
    // the head, then out to the shoulder (a wall beside the head keeps the camera nearer the middle) ...
    const glm::vec3 pivot = eye + glm::vec3(0.0f, up, 0.0f);
    float side_len = std::abs(side);
    if (side_len > 1e-3f) {
        const glm::vec3 sd = right * (side > 0.0f ? 1.0f : -1.0f);
        side_len = std::max(0.0f, tps_free_len(this, ph, tick_aabbs_, ns, pivot, sd, side_len + kMargin, ground) - kMargin);
    }
    const glm::vec3 shoulder = pivot + right * (side > 0.0f ? side_len : -side_len);
    // ... then back along the view: the nearest of five rays (the middle and four round it), so
    // the camera's own few centimetres do not reach into a wall
    const glm::vec3 cup = glm::normalize(glm::cross(right, fwd));
    float free_back = back + kMargin;
    const glm::vec3 offs[5] = { glm::vec3(0.0f), right * 0.12f, -right * 0.12f, cup * 0.12f, -cup * 0.12f };
    for (const glm::vec3& o : offs) free_back = std::min(free_back, tps_free_len(this, ph, tick_aabbs_, ns, shoulder + o, -fwd, back + kMargin, ground));
    const float want = std::max(0.0f, std::min(back, free_back - kMargin));
    // in at once (never through a wall), out gently
    if (S.dist < 0.0f || want < S.dist) S.dist = want;
    else S.dist += (want - S.dist) * ease(dt, 0.3f);
    const glm::vec3 cam = shoulder - fwd * S.dist;
    S.cam = cam;
    S.eye = eye;
    S.aim_point = tps_aim_point(this, ph, cam, fwd, eye, ground);
    // (in double precision, as Player::view_matrix: far from the origin a float turns the view in steps)
    const glm::dvec3 c(cam);
    view = glm::mat4(glm::lookAt(c, c + glm::dvec3(fwd), glm::dvec3(0.0, 1.0, 0.0)));
    static const bool lg = std::getenv("VIBE_LOG_TPS") != nullptr;
    if (lg && frame_number_ % 60 == 0)
        log::infof("[tps] camera (%.2f %.2f %.2f) %.2f m behind the shoulder (wanted %.2f), side %+.2f, aim %.2f; eye (%.2f %.2f %.2f); crosshair on (%.1f %.1f %.1f), %.1f m",
                   double(cam.x), double(cam.y), double(cam.z), double(S.dist), double(back), double(side), double(S.ads), double(eye.x), double(eye.y), double(eye.z),
                   double(S.aim_point.x), double(S.aim_point.y), double(S.aim_point.z), double(glm::distance(eye, S.aim_point)));
    return true;
}

glm::vec3 VulkanEngine::tps_camera_pos() const { return tps_ ? tps_->cam : player_.eye_position(); }

glm::vec3 VulkanEngine::shot_aim(glm::vec3& origin) {
    origin = player_.eye_position();
    const glm::vec3 fwd = player_.forward();
    if (!tps_ || !tps_->on) return fwd;
    TpsState& S = *tps_;
    // the camera of the last frame, moved with the player since, along the view of now
    const glm::vec3 cam = S.cam + (origin - S.eye);
    const glm::vec3 p = tps_aim_point(this, physics_.get(), cam, fwd, origin, &VulkanEngine::sample_terrain_height);
    const glm::vec3 d = p - origin;
    const float l = glm::length(d);
    if (l < 0.5f) return fwd;
    const glm::vec3 dir = d / l;
    return glm::dot(dir, fwd) > 0.2f ? dir : fwd;      // (what the crosshair is on lies behind the eye: along the view)
}

bool VulkanEngine::tps_body_frame(float& yaw, float& pitch) {
    if (!tps_ || !tps_->on) return false;
    TpsState& S = *tps_;
    const float dt = glm::clamp(last_frame_dt_, 0.0f, 0.1f);
    const double now = glfwGetTime();
    if (body_shot_seq_ != S.shot_seq) { S.shot_seq = body_shot_seq_; S.shot_t = now; }
    const bool aim = body_aim_ || now - S.shot_t < double(kShotHold) || std::getenv("VIBE_TEST_FIRE") != nullptr;
    const glm::vec3 d = S.aim_point - S.eye;
    const float dl = glm::length(d);
    const float aim_yaw = dl > 0.3f ? std::atan2(d.x, -d.z) : player_.yaw;
    const float aim_pitch = dl > 0.3f ? std::asin(glm::clamp(d.y / dl, -1.0f, 1.0f)) : player_.pitch;
    if (!S.body_yaw_set) { S.body_yaw = player_.yaw; S.body_yaw_set = true; }
    float target = S.body_yaw;
    const glm::vec2 v(player_.velocity.x, player_.velocity.z);
    const bool keys = last_pin_.fwd || last_pin_.back || last_pin_.left || last_pin_.right;
    if (aim) target = aim_yaw;
    else if (keys && glm::dot(v, v) > 0.36f) target = std::atan2(v.x, -v.y);
    S.body_yaw = wrap_pi(S.body_yaw + wrap_pi(target - S.body_yaw) * ease(dt, aim ? 0.05f : 0.12f));
    S.aim_w += ((aim ? 1.0f : 0.0f) - S.aim_w) * ease(dt, 0.1f);
    yaw = S.body_yaw;
    pitch = aim_pitch * S.aim_w;
    return true;
}

void VulkanEngine::tps_after_pose(glm::vec3 eye, float yaw, float pitch) {
    if (!tps_ || !tps_->on) return;
    TpsState& S = *tps_;
    MpAvatar& a = S.av;
    a.own = true;
    a.id = 0;
    a.palette = body_palette_;
    a.palette_prev = body_palette_prev_;
    a.prev_model = S.have_prev ? S.prev_model : body_model_;
    a.model = body_model_;
    S.prev_model = body_model_;
    S.have_prev = true;
    // the gun is held at the body's eye along its aim, as other players' are drawn (net_anim.h)
    const glm::vec3 f(std::sin(yaw), 0.0f, -std::cos(yaw)), r(std::cos(yaw), 0.0f, std::sin(yaw));
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const glm::vec3 look(f.x * cp, sp, f.z * cp), u = glm::cross(r, look);
    a.view_inv = glm::mat4(glm::vec4(r, 0.0f), glm::vec4(u, 0.0f), glm::vec4(-look, 0.0f), glm::vec4(eye, 1.0f));
    a.eye = eye;
    a.weapon_offset = body_weapon_offset_;
    a.fire_offset = body_fire_offset_;
    a.mesh_lod = 0;
    a.person = 0;
    a.corpse = a.unarmed = a.seated = false;
    a.face_pack = 0.0f;
    a.drawn = body_palette_ >= 0;
    a.present = true;
    S.body_ok = a.drawn;
}

bool VulkanEngine::tps_draw_body(VkCommandBuffer cmd, const glm::mat4& vp) {
    if (!tps_ || !tps_->on) return false;
    TpsState& S = *tps_;
    // (the camera pulled in to the head by a wall: nothing drawn - it would be inside it)
    if (!S.body_ok || S.dist < 0.45f || !hud_set().viewmodel) return true;
    const float sv_recoil = recoil_timer_;
    mp_->draw = &S.av;
    draw_viewmodel(cmd, vp, S.av.view_inv);
    mp_->draw = nullptr;
    recoil_timer_ = sv_recoil;
    return true;
}

}  // namespace vibe
