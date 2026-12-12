// THIRD PERSON: the over-the-shoulder camera (T toggles it, the middle mouse button swaps the
// shoulder; setting `third_person`, saved). On foot and swimming only - in a car, an aircraft,
// getting in or out, the rocket camera, the views keep their own cameras (hud_mode() is OnFoot).
//
//  - The camera: behind and to the right of the body, a little above the head (3.3 m back, 0.65 m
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
#include "anim/character_animator.h"
#include "anim/arm_swivel.h"
#include "engine/fp_body.h"
#include "engine/vk_engine/hud_mode.h"
#include "engine/vk_engine/state/tps.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/people.h"
#include "engine/physics_world.h"
#include "engine/window.h"
#include "engine/log.h"
#include "engine/vk_engine/player/mbricks_player.h"
#include "game/collision.h"

#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vibe {

namespace {
// The camera's place over the shoulder (metres): back along the view, to the side, above the eye.
// (2026-12-03, "show a little more of the character. slightly zoomed out": 2.7 m back / 0.22 m up before -
// the body was cut at the calves; 22 % further back and 8 cm higher shows it to the feet. Aiming is as it was.)
constexpr float kBack = 3.3f, kSide = 0.65f, kUp = 0.30f;
constexpr float kBackAds = 1.25f, kSideAds = 0.5f, kUpAds = 0.10f;
constexpr float kMargin = 0.22f;          // kept between the camera and what it would meet
constexpr float kAimRange = 1500.0f;      // the crosshair's ray (beyond: a point that far out)
constexpr float kShotHold = 1.5f;         // seconds the body keeps facing the aim after a shot

constexpr float kTurnAt = 1.13f;          // radians (65 degrees) the chest may twist from the hips before they turn in place
constexpr float kTurnDone = 0.07f;        // ... and the turn ends within this of the aim

float ease(float dt, float tau) { return 1.0f - std::exp(-dt / std::max(tau, 1e-4f)); }
float wrap_pi(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }
// A critically damped spring (no overshoot, no jitter): x and its velocity v toward `target`,
// half of the way in `halflife` seconds.
void spring(float& x, float& v, float target, float halflife, float dt) {
    const float y = 2.0f * 0.69314718f / std::max(halflife, 1e-4f);
    const float j0 = x - target, j1 = v + j0 * y;
    const float e = std::exp(-y * dt);
    x = e * (j0 + j1 * dt) + target;
    v = e * (v - j1 * y * dt);
}
// The same for an angle: the shorter way round.
void spring_angle(float& x, float& v, float target, float halflife, float dt) {
    spring(x, v, x + wrap_pi(target - x), halflife, dt);
    x = wrap_pi(x);
}
}  // namespace

void VulkanEngine::tps_destroy() { delete tps_; tps_ = nullptr; }

bool VulkanEngine::tps_active() const {
    // (a talk - people/talk.cpp - shows the body too: its film camera stands round the two, over the player's shoulder)
    if (talk_active() && body_animator_ && !body_bones_.empty()) return true;
    return game_.third_person && body_animator_ && !body_bones_.empty() && !fly_mode_ && !pilot_flying() &&
           hud_mode() == HudMode::OnFoot;
}

void VulkanEngine::tps_keys(InputFrame& in) {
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
    // VIBE_TEST_STAGES=<start>,<frames>:<stage>/<stage>/..: several views of the held weapon in ONE run - stage k from frame
    // start + k * frames (the first from the beginning), each "<weapon><f|t>[<orbit>]": the weapon in the hand (as
    // VIBE_TEST_WEAPON: 0, 2; 3 empty hands), first person or third, and in third person the picture's camera as
    // VIBE_TEST_TPS_ORBIT says (e.g. "2t90,1.3,0.35"), then "!" (the weapon lowered) and / or "^" (aimed), and "@<n>" at the end: the
    // player's body (settings player_mh). With VIBE_SHOT_SEQ=<frames>,<stages-1>: a picture at the end of each.
    if (static const char* st = std::getenv("VIBE_TEST_STAGES"); st && state_ == State::Playing) {      // VIBE_TEST_STAGES=<start>,<frames>:<weapon><f|t>[<orbit>][@<body>]/..: several views of the held weapon in one run (weapon, first or third person, the picture camera, the body)
        static int start = 0, every = 0;
        static std::vector<std::string> stages;
        if (every == 0) {
            const char* c = std::strchr(st, ':');
            if (std::sscanf(st, "%d,%d", &start, &every) != 2 || !c) every = -1;
            for (const char* q = c ? c + 1 : nullptr; q && *q;) {
                const char* e = std::strchr(q, '/');
                stages.emplace_back(q, e ? size_t(e - q) : std::strlen(q));
                q = e ? e + 1 : nullptr;
            }
        }
        if (every > 0 && !stages.empty()) {
            const int k = std::min(std::max(int(frame_number_) - start, 0) / every, int(stages.size()) - 1);
            std::string g = stages[size_t(k)];
            // ("...@<n>": the player's body for that stage, as the setting player_mh - 0 soldier, 1 man, 2 woman)
            if (const size_t at = g.find('@'); at != std::string::npos) { game_.player_mh = std::atoi(g.c_str() + at + 1); g.resize(at); }
            // ("...!" last: the held weapon lowered for that stage - vk_engine.h set_weapon_lowered; before "@<n>")
            // ("...^" last: aimed through the sight for that stage, as the right mouse held - 2026-12-10, guns3; "!" and "^" in either order)
            bool lower = false, aim = false;
            while (!g.empty() && (g.back() == '!' || g.back() == '^')) { (g.back() == '!' ? lower : aim) = true; g.pop_back(); }
            set_weapon_lowered(lower);
            if (aim && gun_in_hand()) body_aim_ = true;
            if (g.size() >= 2) {
                weapon_ = std::clamp(g[0] - '0', 0, 3); holstered_ = weapon_ == 3; if (holstered_) weapon_ = 0;
                game_.third_person = g[1] == 't';
                S.test_orbit = g.size() > 2 ? g.substr(2) : std::string();
            }
        }
    }
    // VIBE_TEST_TPS_AIM=<pitch>,<yaw> (degrees): the view held at that pitch and that yaw from where
    // the game started, aiming (right mouse held); the hips stay on the starting yaw (up to kTurnAt).
    if (static const char* ta = std::getenv("VIBE_TEST_TPS_AIM"); ta) {
        if (!S.test_aim) {
            float p = 0.0f, y = 0.0f; int up = 1;
            std::sscanf(ta, "%f,%f,%d", &p, &y, &up);
            S.test_aim = true; S.test_pitch = glm::radians(p); S.test_yaw = glm::radians(y); S.test_base = player_.yaw; S.test_up = up != 0;
        }
        player_.yaw = S.test_base + S.test_yaw;
        player_.pitch = S.test_pitch;
        body_aim_ = S.test_up;              // (a third number 0: the same view at the hip, not aimed)
    }
    // VIBE_TEST_TPS_SHOT=<frame>: one shot's kick at that frame (the body's recoil and hip fire only:
    // nothing leaves the gun) - mid-recoil captures; the "[tps] sight:" line is then logged every frame for 12.
    if (static const int shot_at = std::getenv("VIBE_TEST_TPS_SHOT") ? std::atoi(std::getenv("VIBE_TEST_TPS_SHOT")) : -1; shot_at >= 0 && int(frame_number_) == shot_at)
        ++body_shot_seq_;
    // VIBE_TEST_TPS_WALK=<keys>[,<frame>]: from that frame on (default 120) the movement keys held -
    // any of f b l r (forward, back, left, right) - the view not turned (run without VIBE_TEST_HOLD).
    if (state_ == State::Playing) mbricks_player::test_keys(in, player_.yaw, player_.pitch, frame_number_);      // (VIBE_TEST_MBRICKS: player/mbricks_player.h)
    if (bool third = true; state_ == State::Playing && mbricks_player::test_view(frame_number_, third)) game_.third_person = third;
    if (glm::vec3 tp; state_ == State::Playing && mbricks_player::test_teleport(frame_number_, tp, player_.yaw)) {      // (VIBE_TEST_MBRICKS2=<f>,mall: on to the beach stairway)
        player_.position = tp; player_.velocity = glm::vec3(0.0f); player_.on_ground = false; player_.vault = {};
    }
    if (static const char* tw = std::getenv("VIBE_TEST_TPS_WALK"); tw && state_ == State::Playing) {
        static const int from = std::strchr(tw, ',') ? std::atoi(std::strchr(tw, ',') + 1) : 120;
        if (int(frame_number_) >= from)
            for (const char* c = tw; *c && *c != ','; ++c) {
                if (*c == 'f') in.fwd = true;
                if (*c == 'b') in.back = true;
                if (*c == 'l') in.left = true;
                if (*c == 'r') in.right = true;
                if (*c == 'c') in.crawl = true;        // (crouched)
                if (*c == 's') in.sprint = true;
            }
    }

    // VIBE_LOG_HEIGHTS=1: how tall the player stands against the people drawn near (by numbers).
    static const bool log_h = std::getenv("VIBE_LOG_HEIGHTS") != nullptr;
    // (VIBE_LOG_HEIGHTS=<metres> above 1: the range in which people are measured - 25 m when it is just set; 2026-12-11, agent cast3fix)
    static const float kHeightsRange = log_h && std::atof(std::getenv("VIBE_LOG_HEIGHTS")) > 1.0 ? float(std::atof(std::getenv("VIBE_LOG_HEIGHTS"))) : 25.0f;
    if (log_h && frame_number_ % 240 == 0) {
        const float eye_feet = game::Player::kHalfExtents.y + player_.eye_offset_y();
        const float ground = sample_terrain_height(player_.position.x, player_.position.z);
        const int head = body_bone("Head");
        log::infof("[heights] player: eye %.3f m above the feet (capsule %.2f m, crouch %.2f), eye %.2f m above the ground here; mesh scale %.3f (model eye %.2f m) x the player's %.3f -> "
                   "the player's soldier's crown %.3f m; field of view %.0f across at 16:9 = %.1f vertical, %.0f across this %ux%u window",
                   double(eye_feet), double(2.0f * game::Player::kHalfExtents.y), double(player_.crouch_factor),
                   double(player_.eye_position().y - ground), double(body_scale_), double(game::Player::kBodyEyeHeight), double(game::Player::kBodyScale),
                   double(1.891f * body_scale_ * game::Player::kBodyScale),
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
        // (and every person drawn within 25 m who is not seated: their eyes over their feet, men and women apart)
        if (head >= 0) {
            float sum[2] = { 0.0f, 0.0f }; int n[2] = { 0, 0 };
            for (const MpAvatar& a : npc_bodies_) {
                if (!a.drawn || a.seated || a.corpse || !a.person || a.pose_rows.size() < size_t(head + 1) * 3) continue;
                if (glm::distance(glm::vec3(a.model[3]), player_.position) > kHeightsRange) continue;
                const PersonLook L = people_look(a.person, a.dress);
                const glm::mat4 bm = a.model * glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width));
                const glm::vec4* r = &a.pose_rows[size_t(head) * 3];
                const bool built = a.build > 0 && a.build < kPeopleBuilds && people_ && people_->build_joints[a.build].size() > size_t(head);
                const glm::vec3 rest = built ? people_->build_joints[a.build][size_t(head)] : body_bones_[size_t(head)].head;
                const glm::vec3 posed(glm::dot(glm::vec3(r[0]), rest) + r[0].w, glm::dot(glm::vec3(r[1]), rest) + r[1].w, glm::dot(glm::vec3(r[2]), rest) + r[2].w);
                const float eye = glm::vec3(bm * glm::vec4(posed, 1.0f)).y - a.model[3].y + 0.035f * body_scale_ * L.height;
                sum[L.female ? 1 : 0] += eye; ++n[L.female ? 1 : 0];
                // (who is out of the adult range: an eye under 1.45 or over 1.83 m - a person 1.55 .. 1.95 m tall)
                if (eye < 1.45f || eye > 1.83f) {
                    // (and its hips: a short trunk or bent knees; and the head joint at rest, from the build's own joints)
                    const int hips = body_bone("Hips");
                    float hy = 0.0f;
                    if (hips >= 0 && a.pose_rows.size() >= size_t(hips + 1) * 3) {
                        const glm::vec4* rh = &a.pose_rows[size_t(hips) * 3];
                        const glm::vec3 hr = built ? people_->build_joints[a.build][size_t(hips)] : body_bones_[size_t(hips)].head;
                        hy = glm::vec3(bm * glm::vec4(glm::dot(glm::vec3(rh[0]), hr) + rh[0].w, glm::dot(glm::vec3(rh[1]), hr) + rh[1].w, glm::dot(glm::vec3(rh[2]), hr) + rh[2].w, 1.0f)).y - a.model[3].y;
                    }
                    log::warnf("[heights] person %u (%s, build %d, MetaHuman %d, dress %d, outfit %d, height x%.3f, seated %d, anim level %d, mesh level %d) at %.1f m: eye %.3f m over the feet, hips %.3f; at rest its head joint %.3f",
                               a.person, L.female ? "a woman" : "a man", int(a.build), int(L.mh), int(a.dress), int(L.outfit), double(L.height), int(a.seated), int(a.lod), int(a.mesh_lod),
                               double(glm::distance(glm::vec3(a.model[3]), player_.position)), double(eye), double(hy), double(rest.y * L.height));
                }
            }
            if (n[0] + n[1] > 0)
                log::infof("[heights] people on their feet within 25 m: %d men, eye %.3f m on average; %d women, eye %.3f; all %.3f m (the player's %.3f)",
                           n[0], n[0] ? double(sum[0] / float(n[0])) : 0.0, n[1], n[1] ? double(sum[1] / float(n[1])) : 0.0,
                           double((sum[0] + sum[1]) / float(n[0] + n[1])), double(eye_feet));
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
    if (!S.on) { S.dist = -1.0f; S.body_yaw_set = false; S.have_prev = false; S.depth_set = false; S.aim_set = false; return false; }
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
    {   // the depth the body aims at, eased (on the camera's ray: the crosshair stays on it)
        const float raw = std::log(std::max(glm::dot(S.aim_point - cam, fwd), 0.5f));
        if (!S.depth_set) { S.depth_log = raw; S.depth_v = 0.0f; S.depth_set = true; }
        spring(S.depth_log, S.depth_v, raw, 0.09f, dt);
        S.aim_smooth = cam + fwd * std::exp(S.depth_log);
    }
    // VIBE_TEST_TPS_ORBIT=<degrees>: the picture only is taken from the camera turned that far round
    // the head (the aim, the body and the shots are the unturned camera's) - to see a pose from the side.
    glm::vec3 vcam = cam, vfwd = fwd;
    static const char* orb_env = std::getenv("VIBE_TEST_TPS_ORBIT");
    if (const char* orb = !S.test_orbit.empty() ? S.test_orbit.c_str() : orb_env; orb) {
        const glm::quat q = glm::angleAxis(glm::radians(-float(std::atof(orb))), glm::vec3(0.0f, 1.0f, 0.0f));
        vcam = pivot + q * (cam - pivot);
        vfwd = q * fwd;
        // a second and third number: the picture's camera that many metres from the chest, level, and
        // looking at a point that far (metres) below the eye (close-ups of how the weapon is held)
        // (a fourth: the camera that many metres higher than that point, looking down at it - from above)
        float od = 0.0f, drop = 0.45f, high = 0.0f;
        std::sscanf(orb, "%*f,%f,%f,%f", &od, &drop, &high);
        if (od > 0.0f) {
            const glm::vec3 mid = eye - glm::vec3(0.0f, drop, 0.0f);
            vfwd = q * glm::normalize(glm::vec3(fwd.x, 0.0f, fwd.z) + glm::vec3(1e-5f, 0.0f, 0.0f));
            vcam = mid - vfwd * od + glm::vec3(0.0f, high, 0.0f);
            vfwd = glm::normalize(mid - vcam);
        }
        S.cam = vcam;
    }
    // (a talk's film camera: people/talk.cpp)
    {
        glm::mat4 tv; float tf = 0.0f;
        if (talk_view(vcam, tv, tf)) { S.cam = vcam; view = tv; return true; }
    }
    // (in double precision, as Player::view_matrix: far from the origin a float turns the view in steps)
    const glm::dvec3 c(vcam);
    view = glm::mat4(glm::lookAt(c, c + glm::dvec3(vfwd), glm::dvec3(0.0, 1.0, 0.0)));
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

// THE AIM OFFSET. The aim (eye -> the eased crosshair point) goes through critically damped
// springs; the chest twists to its yaw from the hips (the animator spreads it over the spine,
// CharacterAnimationInput::aim_yaw) and the body bends to its pitch. The hips stay where they are
// until the twist passes kTurnAt, then turn in place to the aim (the motion matcher steps the feet
// round: it is told the facing turns); moving while aiming, they follow the aim at once (a strafe).
// Not aiming, the twist and the pitch ease out and the hips go the way the body goes.
bool VulkanEngine::tps_body_frame(float& yaw, float& pitch, float& aim_yaw) {
    if (!tps_ || !tps_->on) return false;
    TpsState& S = *tps_;
    const float dt = glm::clamp(last_frame_dt_, 0.0f, 0.1f);
    const double now = glfwGetTime();
    if (body_shot_seq_ != S.shot_seq) { S.shot_seq = body_shot_seq_; S.shot_t = now; }
    // (third_person_strafe, the default: always on the aim - the hips follow the view, the body walks
    //  sideways and backwards, the weapon at the hip points at the crosshair; right mouse raises it)
    // (2026-12-12, "gait2": third_person_strafe is off by default - not aiming, the body turns to its travel; facing the view
    //  plain walking was a strafe or a back-pedal on legs warped up to 83 degrees, and the mouse's jitter was in the hips)
    const bool aim = game_.third_person_strafe || body_aim_ || now - S.shot_t < double(kShotHold) || std::getenv("VIBE_TEST_FIRE") != nullptr;
    S.faces_view = aim;
    const glm::vec3 d = S.aim_smooth - S.eye;
    const float dl = glm::length(d);
    const float want_yaw = dl > 0.3f ? std::atan2(d.x, -d.z) : player_.yaw;
    const float want_pitch = dl > 0.3f ? std::asin(glm::clamp(d.y / dl, -1.0f, 1.0f)) : player_.pitch;
    if (!S.aim_set) { S.aim_yaw = want_yaw; S.aim_pitch = want_pitch; S.aim_yaw_v = S.aim_pitch_v = 0.0f; S.aim_set = true; }
    spring_angle(S.aim_yaw, S.aim_yaw_v, want_yaw, 0.035f, dt);
    spring(S.aim_pitch, S.aim_pitch_v, want_pitch, 0.035f, dt);
    if (!S.body_yaw_set) { S.body_yaw = S.test_aim ? S.test_base : player_.yaw; S.body_yaw_v = 0.0f; S.body_yaw_set = true; S.turning = false; }
    const glm::vec2 v(player_.velocity.x, player_.velocity.z);
    const bool keys = last_pin_.fwd || last_pin_.back || last_pin_.left || last_pin_.right;
    const bool moving = keys && glm::dot(v, v) > 0.36f;
    const float twist = wrap_pi(S.aim_yaw - S.body_yaw);
    float target = S.body_yaw, half = 0.12f;
    if (aim) {
        if (moving) { target = S.aim_yaw; half = 0.08f; S.turning = false; }
        else {
            if (std::abs(twist) > kTurnAt) S.turning = true;
            if (S.turning) { target = S.aim_yaw; half = 0.10f; if (std::abs(twist) < kTurnDone) S.turning = false; }
        }
    } else {
        S.turning = false;
        if (moving) target = std::atan2(v.x, -v.y);
    }
    spring_angle(S.body_yaw, S.body_yaw_v, target, half, dt);
    spring(S.aim_w, S.aim_w_v, aim ? 1.0f : 0.0f, aim ? 0.05f : 0.12f, dt);
    S.aim_w = glm::clamp(S.aim_w, 0.0f, 1.0f);
    yaw = S.body_yaw;
    aim_yaw = glm::clamp(wrap_pi(S.aim_yaw - S.body_yaw), -1.55f, 1.55f) * S.aim_w;
    pitch = S.aim_pitch * S.aim_w;
    S.out_yaw = wrap_pi(yaw + aim_yaw);
    S.out_pitch = pitch;
    return true;
}

glm::vec3 VulkanEngine::view_aim_point(glm::vec3 eye, glm::vec3 fwd) const {
    return tps_aim_point(this, physics_.get(), eye, fwd, eye, &VulkanEngine::sample_terrain_height);
}

bool VulkanEngine::tps_faces_view() const { return tps_ && tps_->on && tps_->faces_view; }

bool VulkanEngine::tps_aim_target(glm::vec3& p) const {
    if (!tps_ || !tps_->on || tps_->aim_w < 0.02f) return false;
    p = tps_->aim_smooth;
    return true;
}

// The rear sight of the gun in the hand, in the weapon frame (the frame draw_viewmodel draws it in):
// the rearmost lens's centre (glTF material "Lens"); without one, where the first-person aim puts
// the crosshair (ads_shift_fp), 15 cm in front of the butt.
glm::vec3 VulkanEngine::held_sight(bool rifle) const {
    const bool r = rifle && !rifle_gltf_.empty();
    const std::vector<ViewmodelMesh>& list = r ? rifle_gltf_ : viewmodel_gltf_;
    const glm::mat4& root = r ? rifle_root_offset_ : viewmodel_root_offset_;
    bool found = false;
    glm::vec3 best(0.0f);
    for (const ViewmodelMesh& vm : list) {
        if (!vm.lens) continue;
        const glm::vec3 p(root * glm::vec4(vm.lens_centre, 1.0f));
        if (!found || p.z > best.z) { best = p; found = true; }
    }
    if (found) return best;
    const anim::WeaponDef& w = body_animator_ ? body_animator_->weapon : anim::default_rifle();
    return glm::vec3(-w.ads_shift_fp.x, -w.ads_shift_fp.y, w.butt.z - 0.15f);
}

// THE GUN IN THE HANDS, AS DRAWN (2026-12-10, agent "cops"; the owner: the NPCs' "gun posture is really bad"). Everything an
// animator needs of the gun it fits the hands to, measured from the model that is drawn (props.cpp load_gun): the sight's
// shift in the own view, the fore-end the support hand closes on (grip_l, fore_r), the muzzle and the rear sight; then the
// outside style (tps_weapon_style: the low ready 30 degrees down, hip fire, recoil, eye relief). ONE place for the player's
// own body, every other player's copy (multiplayer.cpp) and the NPC world's armed people (npc_world.cpp): the NPCs had the
// defaults - the support hand fitted to the LR-9's fore-end round an MR-7, the muzzle and sight of neither.
void VulkanEngine::held_weapon_def(anim::WeaponDef& w, bool rifle, bool third_person) const {
    const anim::WeaponDef& d0 = anim::default_rifle();
    const bool mr7 = rifle && !rifle_gltf_.empty();
    w.ads_shift_fp = mr7 ? kRifleAdsShift : d0.ads_shift_fp;
    const glm::vec4 fore = gun_fore_[mr7 ? 1 : 0];
    w.grip_l = fore.w > 0.0f ? glm::vec3(fore) : d0.grip_l;
    w.fore_r = fore.w > 0.0f ? fore.w : d0.fore_r;      // (its half width: the fingers close round it)
    w.muzzle = held_muzzle(rifle);                       // (the bore: through the aim point in third person)
    w.sight = held_sight(rifle);                         // (third person, aiming: the eye behind it)
    tps_weapon_style(w, third_person);
}

// THE SERVICE PISTOL IN TWO HANDS, seen from outside (2026-12-10, agent "kit"; npc.h Item::Pistol - an officer on foot). The
// same chain as a rifle's (CharacterAnimator::arms: the weapon's frame, the hands fitted to grip_r / grip_l, build_fit on
// the body's own joints), with a pistol's measures - there is no stock and no fore-end:
//   the "butt" is the slide's rear end, held out in front of the chest's middle (no shoulder to seat it in: stock 0 - the
//     collarbone is not turned to it, the head not canted);
//   LOW READY: both hands in front of the belly, the muzzle about 45 degrees down; running the same;
//   AIMED (sight_aim): the rear sight on the line from the eye to the target at nearly arm's length (eye_relief 0.44 m);
//   the SUPPORT HAND wraps the firing hand (fore_r 0: grip_l is the palm's own place, the fingers by pose_l): its palm on
//     the grip's left side, the hand pointing forward and up from under the grip, the fingers closed round the front over
//     the firing hand's, the thumb forward along the frame; both elbows down and out (no in-line elbow rule).
void VulkanEngine::held_pistol_def(anim::WeaponDef& w) const {
    const anim::WeaponDef& d0 = anim::default_rifle();
    w = d0;
    const glm::vec3 g = d0.grip_r;
    w.muzzle = pistol_muzzle_;
    w.butt = glm::vec3(pistol_muzzle_.x, pistol_muzzle_.y, pistol_muzzle_.z + 0.191f);       // (the slide's rear, on the bore)
    w.sight = glm::vec3(pistol_muzzle_.x, pistol_muzzle_.y + 0.0185f, w.butt.z - 0.007f);    // (the rear notch)
    w.stock = 0.0f;
    w.fore_r = 0.0f;
    w.grip_l = g + glm::vec3(-0.027f, -0.014f, 0.002f);
    w.l_palm = glm::vec3(1.0f, 0.05f, -0.12f);
    w.l_fingers = glm::vec3(0.10f, 0.42f, -0.90f);
    w.l_thumb = glm::vec3(0.12f, 0.30f, -1.0f);
    w.l_inline = 0.0f;
    w.pose_l = anim::HandPose{ { { 1.05f, 1.15f, 0.55f }, { 1.10f, 1.20f, 0.60f }, { 1.15f, 1.22f, 0.62f }, { 1.20f, 1.25f, 0.65f } },
                               { 0.03f, 0.0f, 0.02f, 0.04f }, { 0.30f, 0.12f, 0.20f } };
    w.shoulder_offset = glm::vec3(-0.15f, -0.06f, -0.40f);
    w.ready_shift = glm::vec3(0.0f, -0.24f, 0.13f);
    w.ready_pitch = -0.80f; w.ready_yaw = 0.0f;
    w.carry_yaw = 0.0f; w.carry_pitch = -0.80f; w.carry_roll = 0.0f;
    w.carry_shift = w.ready_shift;
    w.shoulder_pocket = glm::vec3(-0.16f, 0.20f, -0.50f);
    w.eye_relief = 0.44f;
    w.hip_fire_hold = 0.4f;
    w.recoil_stroke = 0.025f; w.recoil_duration = 0.12f; w.recoil_pitch = 0.11f;
}

// A LOW READY for a player seen from outside (2026-12-01, the owner: "more natural"): the stock at the
// lower ribs, the muzzle about 30 degrees down and a little across the body; a shot from the hip snaps
// it level for a moment (hip_fire_hold) and it sinks again; the recoil a short kick; the shouldered
// pose's eye relief 9 cm (the rifle up to an upright head). The own third-person body and every other
// player's copy (multiplayer.cpp); off: the defaults (first person, the NPC world).
void VulkanEngine::tps_weapon_style(anim::WeaponDef& w, bool on) const {
    const anim::WeaponDef& d0 = anim::default_rifle();
    // (2026-12-04, "the gun sticks inside the player's body": the butt was 0.02 / -0.25 / 0.09 from the shoulder's
    //  offset - 23 cm under the shoulder joint and 2 cm BEHIND it, in the middle of the ribs: the stock and the
    //  receiver were inside the chest and only the barrel came out of the vest. Now 18 cm under the joint and
    //  15 cm in front of it: the butt lies against the front of the vest, the whole rifle is outside the body.
    //  The shift is taken in the body's level frame and the hang takes half of a look up or down:
    //  character_animator.cpp arms.)
    // (VIBE_READY_TP="x,y,z": another place for the butt at the low ready, from the shoulder's offset - right, up, back)
    static const glm::vec3 kReady = [] { glm::vec3 v(0.00f, -0.20f, -0.08f); if (const char* e = std::getenv("VIBE_READY_TP")) std::sscanf(e, "%f,%f,%f", &v.x, &v.y, &v.z); return v; }();
    w.ready_shift = on ? kReady : d0.ready_shift;
    w.ready_pitch = on ? -0.52f : d0.ready_pitch;
    w.ready_yaw = on ? 0.22f : d0.ready_yaw;
    w.hip_fire_hold = on ? 0.4f : d0.hip_fire_hold;
    w.recoil_duration = on ? 0.12f : d0.recoil_duration;
    w.eye_relief = on ? 0.09f : d0.eye_relief;
}

bool VulkanEngine::tps_net_aim(float& yaw, float& pitch) const {
    if (!tps_ || !tps_->on) return false;
    yaw = tps_->out_yaw;
    pitch = tps_->out_pitch;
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
    a.build = uint8_t(player_build_);       // (the own body: the soldier or a MetaHuman - settings player_mh)
    a.corpse = a.seated = false;
    a.unarmed = holstered_ && !flashlight_on_;      // (empty hands: game/weapon_select.h)
    a.face_pack = 0.0f;
    a.drawn = body_palette_ >= 0;
    a.present = true;
    S.body_ok = a.drawn;
    // The aim error: the angle at the muzzle between the rifle's line and the way to the crosshair's
    // point (eased, as the body aims; and the camera ray's own point this frame). VIBE_LOG_TPS=1 or
    // VIBE_TEST_TPS_AIM: twice a second.
    static const bool lg = std::getenv("VIBE_LOG_TPS") != nullptr || std::getenv("VIBE_TEST_TPS_AIM") != nullptr || std::getenv("VIBE_TEST_TPS_WALK") != nullptr;
    static const int shot_at = std::getenv("VIBE_TEST_TPS_SHOT") ? std::atoi(std::getenv("VIBE_TEST_TPS_SHOT")) : -1;
    const bool near_shot = shot_at >= 0 && int(frame_number_) >= shot_at && int(frame_number_) < shot_at + 12;
    if ((lg || near_shot) && body_animator_ && (frame_number_ % 30 == 0 || near_shot)) {
        const glm::vec3 m(body_model_ * glm::vec4(body_animator_->muzzle_position(), 1.0f));
        const glm::vec3 d = glm::normalize(glm::mat3(body_model_) * body_animator_->muzzle_direction());
        auto err = [&](glm::vec3 p) { const glm::vec3 t = p - m; const float l = glm::length(t); return l > 1e-3f ? glm::degrees(std::acos(glm::clamp(glm::dot(d, t / l), -1.0f, 1.0f))) : 0.0f; };
        const glm::vec2 v(player_.velocity.x, player_.velocity.z);
        log::infof("[tps] aim: camera yaw %.1f, hips yaw %.1f deg (%+.1f from the camera), chest twist %+.1f deg, pitch %+.1f deg, on the aim %.2f%s%s; moving %.1f m/s toward %.1f deg; muzzle (%.2f %.2f %.2f); aim error %.2f deg (eased point, %.1f m), %.2f deg (this frame's point, %.1f m)",
                   double(glm::degrees(wrap_pi(player_.yaw))), double(glm::degrees(S.body_yaw)), double(glm::degrees(wrap_pi(S.body_yaw - player_.yaw))),
                   double(glm::degrees(wrap_pi(yaw - S.body_yaw))), double(glm::degrees(pitch)), double(S.aim_w), S.turning ? ", turning" : "", body_aim_ ? ", raised" : ", at the hip",
                   double(glm::length(v)), glm::length(v) > 0.1f ? double(glm::degrees(std::atan2(v.x, -v.y))) : 0.0,
                   double(m.x), double(m.y), double(m.z), double(err(S.aim_smooth)), double(glm::distance(m, S.aim_smooth)), double(err(S.aim_point)), double(glm::distance(m, S.aim_point)));
        log::infof("[tps] sight: frame %llu shouldered %.2f; head pitch %+.1f deg, line of sight %+.1f deg (the head %.1f deg down from it); recoil %.2f; eye to the rear sight %.3f m (%.3f m off its line: %+.3f to the side, %+.3f up); butt to the shoulder pocket %.3f m (to the shoulder joint %.3f m); weapon %d",
                   static_cast<unsigned long long>(frame_number_), double(body_animator_->sight_weight()),
                   double(glm::degrees(body_animator_->head_pitch())), double(glm::degrees(body_animator_->sight_line_pitch())),
                   double(glm::degrees(body_animator_->sight_line_pitch() - body_animator_->head_pitch())), double(body_animator_->debug().recoil),
                   double(body_animator_->eye_to_sight()), double(body_animator_->eye_off_sight_line()),
                   double(body_animator_->eye_off_side()), double(body_animator_->eye_off_up()),
                   double(body_animator_->butt_to_shoulder()), double(body_animator_->butt_to_shoulder_joint()), weapon_);
    }
}

// VIBE_LOG_GRIP=1 (player_body.cpp, every 250 frames): what the hands hold and where the held weapon points.
//  - the weapon as DRAWN (the view - first person the camera, third person the body's aim frame - times weapon_offset) against
//    the weapon the animator fitted the hands to (body_model_ x its W): the muzzle's distance and the bores' angle
//  - the drawn bore against the crosshair's point (first person: the view ray's first hit, third person: tps aim_point):
//    the angle at the muzzle and how far the bore line passes from the point
//  - each held hand: the drawn wrist against the animator's (m), and each finger's bend from the hand (degrees: knuckle,
//    middle, tip) as the animator made it and as drawn
void VulkanEngine::grip_log() {
    if (!body_animator_ || body_bones_.empty()) return;
    const bool third = tps_ && tps_->on && tps_->body_ok;
    const glm::mat4 Vd = third ? tps_->av.view_inv : current_frame_view_.inv_view;
    const glm::mat4 Wd = Vd * (third ? tps_->av.weapon_offset : body_weapon_offset_);
    const glm::vec3 mz_local = held_muzzle(weapon_ == 2);
    const glm::vec3 md(Wd * glm::vec4(mz_local, 1.0f));
    const glm::vec3 bd = glm::normalize(glm::mat3(Wd) * glm::vec3(0.0f, 0.0f, -1.0f));
    const glm::vec3 ma(body_model_ * glm::vec4(body_animator_->muzzle_position(), 1.0f));
    const glm::vec3 ba = glm::normalize(glm::mat3(body_model_) * body_animator_->muzzle_direction());
    glm::vec3 P;
    if (third) P = tps_->aim_point;
    else {
        const glm::vec3 eye = glm::vec3(current_frame_view_.inv_view[3]), f = -glm::normalize(glm::vec3(current_frame_view_.inv_view[2]));
        P = view_aim_point(eye, f);
    }
    const glm::vec3 t = P - md;
    const float tl = std::max(glm::length(t), 1e-3f);
    const float ang = glm::degrees(std::acos(glm::clamp(glm::dot(bd, t / tl), -1.0f, 1.0f)));
    const float miss = glm::length(t - bd * glm::dot(t, bd));
    // (on the screen: where the drawn bore line is at the point's distance, and the point itself, pixels from the middle)
    auto scr = [&](glm::vec3 w) { const glm::vec4 c = current_frame_view_.vp * glm::vec4(w, 1.0f); return glm::vec2(c.x / c.w, c.y / c.w) * 0.5f * glm::vec2(swapchain_extent_.width, swapchain_extent_.height); };
    const glm::vec2 sb = scr(md + bd * glm::dot(t, bd)), sp = scr(P);
    log::infof("[grip] frame %llu %s weapon %d build %d: drawn muzzle vs the animator's %.3f m, bores %.2f deg apart; bore to the crosshair point (%.1f m) %.2f deg, passes it %.3f m off; on screen bore (%.0f, %.0f) point (%.0f, %.0f) px",
               static_cast<unsigned long long>(frame_number_), third ? "third person" : "first person", weapon_, player_build_,
               double(glm::distance(md, ma)), double(glm::degrees(std::acos(glm::clamp(glm::dot(bd, ba), -1.0f, 1.0f)))),
               double(tl), double(ang), double(miss), double(sb.x), double(sb.y), double(sp.x), double(sp.y));
    const std::span<const glm::mat4> am = body_animator_->model();
    static const char* const kF[5] = { "Thumb", "Index", "Middle", "Ring", "Pinky" };
    for (int s = 0; s < 2; ++s) {
        const std::string side = s == 0 ? "Left" : "Right";
        const int hj = body_bone((side + "Hand").c_str());
        if (hj < 0 || size_t(hj) >= am.size() || size_t(hj) >= body_R_.size()) continue;
        const glm::vec3 wa(body_model_ * glm::vec4(glm::vec3(am[size_t(hj)][3]), 1.0f)), wd(body_model_ * glm::vec4(body_Pb_[size_t(hj)], 1.0f));
        const glm::vec3 tg(body_model_ * glm::vec4(body_animator_->debug().hand_target[s], 1.0f));
        char line[512]; int n = 0;
        n += std::snprintf(line + n, sizeof(line) - size_t(n), "[grip]   %s hand: drawn wrist vs the animator's %.3f m, the animator's vs its target %.3f m; fingers (animator / drawn, deg):",
                           side.c_str(), double(glm::distance(wa, wd)), double(glm::distance(wa, tg)));
        for (int f = 0; f < 5; ++f) {
            n += std::snprintf(line + n, sizeof(line) - size_t(n), " %s", kF[f]);
            int parent_a = hj;
            for (int k = 1; k <= 3; ++k) {
                const int j = body_bone((side + "Hand" + kF[f] + char('0' + k)).c_str());
                if (j < 0 || size_t(j) >= am.size() || size_t(j) >= body_R_.size()) continue;
                auto rel = [&](const glm::mat3& a, const glm::mat3& b) { const glm::quat q = glm::normalize(glm::quat_cast(glm::transpose(a) * b)); return glm::degrees(2.0f * std::acos(std::min(std::abs(q.w), 1.0f))); };
                n += std::snprintf(line + n, sizeof(line) - size_t(n), " %.0f/%.0f", double(rel(glm::mat3(am[size_t(parent_a)]), glm::mat3(am[size_t(j)]))),
                                   double(rel(body_R_[size_t(parent_a)], body_R_[size_t(j)])));
                parent_a = j;
            }
        }
        log::infof("%s", line);
    }
    {   // the support hand ON the fore-end as drawn (this body's own joints): its palm's turn to the eye (+1 facing it), and
        // each finger's middle joint, last joint and tip off the fore-end's surface (cm; - inside), the tip's side (+ far)
        const anim::AnimationSet::Hand& H = anim_set_.hand[0];
        const int hj = body_bone("LeftHand");
        const anim::WeaponDef& w = body_animator_->weapon;
        if (H.ok && hj >= 0 && size_t(hj) < body_Pb_.size() && w.fore_r > 0.0f) {
            const glm::vec3 axp(Wd * glm::vec4(w.grip_l + glm::vec3(0.0f, w.fore_r, 0.0f), 1.0f)), axd = glm::normalize(glm::mat3(Wd) * glm::vec3(0.0f, 0.0f, 1.0f));
            const glm::vec3 side_x = glm::normalize(glm::mat3(Wd) * glm::vec3(1.0f, 0.0f, 0.0f));
            const glm::mat3 M(body_model_);
            auto wpos = [&](int j) { return glm::vec3(body_model_ * glm::vec4(body_Pb_[size_t(j)], 1.0f)); };
            auto off = [&](glm::vec3 p) { glm::vec3 d = p - axp; d -= axd * glm::dot(d, axd); return 100.0f * (glm::length(d) - w.fore_r); };
            const glm::vec3 eye = third ? tps_->cam : glm::vec3(current_frame_view_.inv_view[3]);
            const glm::vec3 pn = glm::normalize(M * (body_R_[size_t(hj)] * H.n0)), pa = glm::normalize(M * (body_R_[size_t(hj)] * H.a0));
            const glm::vec3 pc = wpos(hj) + pa * (H.palm * 0.8f * game::Player::kBodyScale) + pn * 0.028f;
            char line[512]; int n = 0;
            n += std::snprintf(line + n, sizeof(line) - size_t(n), "[grip]   support hand on the fore-end (r %.1f cm): palm centre %.1f cm off it, palm to the eye %.2f; fingers mid/last/tip cm off, tip side cm:",
                               double(100.0f * w.fore_r), double(off(pc)), double(glm::dot(pn, glm::normalize(eye - pc))));
            static const char* const kF[4] = { "Index", "Middle", "Ring", "Pinky" };
            for (int f = 0; f < 4; ++f) {
                const int j2 = body_bone((std::string("LeftHand") + kF[f] + "2").c_str()), j3 = body_bone((std::string("LeftHand") + kF[f] + "3").c_str());
                if (j2 < 0 || j3 < 0 || size_t(std::max(j2, j3)) >= body_Pb_.size()) continue;
                const glm::vec3 tip = wpos(j3) + M * (body_R_[size_t(j3)] * H.tip[f]);
                n += std::snprintf(line + n, sizeof(line) - size_t(n), " %s %.1f/%.1f/%.1f %+.1f", kF[f], double(off(wpos(j2))), double(off(wpos(j3))), double(off(tip)),
                                   double(100.0f * glm::dot(tip - axp, side_x)));
                if (const int j1 = body_bone((std::string("LeftHand") + kF[f] + "1").c_str()); j1 >= 0 && size_t(j1) < body_Pb_.size())      // (the knuckle: anim/finger_wrap.h A KNUCKLE AT THE SURFACE)
                    n += std::snprintf(line + n, sizeof(line) - size_t(n), " (knuckle %.1f)", double(off(wpos(j1))));
            }
            log::infof("%s", line);
        }
    }
    {   // (2026-12-10, grip5) each wrist's bend (anim/arm_swivel.h: forearm against the hand's wrist -> middle knuckle, less the
        // canonical skeleton's own at rest), as the animator made it and as drawn on this body
        const anim::SkeletonDef& sk = anim_set_.runtime->skeleton();
        char line[256]; int n = std::snprintf(line, sizeof(line), "[grip]   wrist bend (deg, animator / drawn):");
        for (int s = 0; s < 2; ++s) {
            const std::string side = s == 0 ? "Left" : "Right";
            const int e = body_bone((side + "ForeArm").c_str()), w = body_bone((side + "Hand").c_str()), k = body_bone((side + "HandMiddle1").c_str());
            if (e < 0 || w < 0 || k < 0 || size_t(std::max({ e, w, k })) >= std::min({ am.size(), body_Pb_.size(), sk.rest_pos.size() })) continue;
            const float rest = anim::swivel::wrist_bend_deg(sk.rest_pos[size_t(e)], sk.rest_pos[size_t(w)], sk.rest_pos[size_t(k)]);
            auto ap = [&](int j) { return glm::vec3(am[size_t(j)][3]); };
            n += std::snprintf(line + n, sizeof(line) - size_t(n), " %s %.1f / %.1f", s == 0 ? "support" : "trigger",
                               double(anim::swivel::wrist_bend_deg(ap(e), ap(w), ap(k), rest)),
                               double(anim::swivel::wrist_bend_deg(body_Pb_[size_t(e)], body_Pb_[size_t(w)], body_Pb_[size_t(k)], rest)));
        }
        log::infof("%s", line);
    }
    {   // (2026-12-10, guns2; the owner: the support arm "weirdly twisted") an arm a person has - anim/arm_swivel.h arm_twist, on the
        // DRAWN joints: each forearm's pronation (+) / supination (-) from the neutral, limits -85 .. +80; each upper arm's
        // twist against where the chest carries it, limit 75; and the hand's turn about the forearm BONE (the skin's twist)
        const anim::SkeletonDef& sk = anim_set_.runtime->skeleton();
        const int chest = body_bone("Spine2");
        char line[320]; int n = std::snprintf(line, sizeof(line), "[grip]   arm twist (deg, drawn; pronation -85..80, upper arm +-75):");
        for (int s = 0; s < 2 && chest >= 0 && size_t(chest) < body_R_.size(); ++s) {
            const std::string side = s == 0 ? "Left" : "Right";
            const int u = body_bone((side + "Arm").c_str()), e = body_bone((side + "ForeArm").c_str()), w = body_bone((side + "Hand").c_str());
            if (u < 0 || e < 0 || w < 0 || size_t(std::max({ u, e, w })) >= std::min({ body_Pb_.size(), body_R_.size(), sk.rest_pos.size() }) || !anim_set_.hand[s].ok) continue;
            const anim::swivel::ArmTwist t = anim::swivel::arm_twist(body_Pb_[size_t(u)], body_Pb_[size_t(e)], body_Pb_[size_t(w)], body_R_[size_t(w)] * anim_set_.hand[s].n0,
                                                                    s == 0 ? -1.0f : 1.0f, body_R_[size_t(chest)], sk.rest_pos[size_t(e)] - sk.rest_pos[size_t(u)]);
            const glm::vec3 f0 = glm::normalize(sk.rest_pos[size_t(w)] - sk.rest_pos[size_t(e)]);
            glm::quat q = glm::normalize(glm::quat_cast(glm::transpose(body_R_[size_t(e)]) * body_R_[size_t(w)]));
            if (q.w < 0.0f) q = -q;
            n += std::snprintf(line + n, sizeof(line) - size_t(n), " %s pronation %.0f, upper arm %.0f, hand on the forearm bone %.0f;", s == 0 ? "support" : "trigger",
                               double(t.pron), double(t.upper), double(glm::degrees(2.0f * std::atan2(glm::dot(glm::vec3(q.x, q.y, q.z), f0), q.w))));
        }
        log::infof("%s", line);
    }
    {   // (2026-12-10, grip4) the trigger hand's index tip in the weapon's frame (cm: right, up, toward the butt; grip_r is the
        // palm), and in the player's own view where the arms are from the camera (m: right, up, back) and on the screen
        // (-1..1 each way), the body's head joint against the camera
        const anim::AnimationSet::Hand& Hr = anim_set_.hand[1];
        const glm::mat3 M(body_model_);
        auto wpos = [&](int j) { return glm::vec3(body_model_ * glm::vec4(body_Pb_[size_t(j)], 1.0f)); };
        const glm::mat4 Wi = glm::inverse(Wd);
        if (Hr.ok && Hr.finger[0][2] >= 0 && size_t(Hr.finger[0][2]) < body_Pb_.size()) {
            const int j3 = Hr.finger[0][2];
            const glm::vec3 tip = wpos(j3) + M * (body_R_[size_t(j3)] * Hr.tip[0]);
            const glm::vec3 ti = glm::vec3(Wi * glm::vec4(tip, 1.0f)) * 100.0f, gr = body_animator_->weapon.grip_r * 100.0f;
            log::infof("[grip]   trigger index tip in the weapon frame (%.1f, %.1f, %.1f) cm; the grip's palm centre (%.1f, %.1f, %.1f)",
                       double(ti.x), double(ti.y), double(ti.z), double(gr.x), double(gr.y), double(gr.z));
        }
        if (!third) {
            const glm::mat4 V = glm::inverse(current_frame_view_.inv_view);
            const float ty = current_frame_view_.proj[1][1] != 0.0f ? 1.0f / std::abs(current_frame_view_.proj[1][1]) : 0.56f;
            const float tx = current_frame_view_.proj[0][0] != 0.0f ? 1.0f / std::abs(current_frame_view_.proj[0][0]) : 1.0f;
            char line[640]; int n = 0;
            n += std::snprintf(line + n, sizeof(line) - size_t(n), "[grip]   own view (m from the camera; screen):");
            for (const char* name : { "Head", "LeftArm", "LeftForeArm", "LeftHand" }) {
                const int j = body_bone(name);
                if (j < 0 || size_t(j) >= body_Pb_.size()) continue;
                const glm::vec3 v(V * glm::vec4(wpos(j), 1.0f));
                n += std::snprintf(line + n, sizeof(line) - size_t(n), " %s (%.2f %.2f %.2f)", name, double(v.x), double(v.y), double(v.z));
                if (v.z < -0.02f) n += std::snprintf(line + n, sizeof(line) - size_t(n), " [%.2f %.2f]", double(v.x / -v.z / tx), double(v.y / -v.z / ty));
            }
            log::infof("%s", line);
        }
    }
}

bool VulkanEngine::tps_draw_body(VkCommandBuffer cmd, const glm::mat4& vp) {
    if (!tps_ || !tps_->on) return false;
    TpsState& S = *tps_;
    // (the camera pulled in to the head by a wall: nothing drawn - it would be inside it)
    // (in a talk the film camera is the one that counts: people/talk.cpp - S.cam is its eye)
    const float cam_d = talk_active() ? glm::distance(S.cam, S.eye) : S.dist;
    // (2026-12-10, agent "guns2": in a talk only a camera IN his head leaves the body out - engine/fp_body.h; at the bar a shot
    //  from close behind his shoulder, under 45 cm from his eye, drew no hero at all. And the HUD's "no viewmodel" setting is
    //  about the player's own view: a talk shows him from outside whatever it says.)
    const bool in_talk = talk_active();
    if (!S.body_ok || fpbody::body_hidden_by_camera(cam_d, in_talk) || (!hud_set().viewmodel && !in_talk)) return true;
    const float sv_recoil = recoil_timer_;
    mp_->draw = &S.av;
    draw_viewmodel(cmd, vp, S.av.view_inv);
    mp_->draw = nullptr;
    recoil_timer_ = sv_recoil;
    return true;
}

}  // namespace vibe
