#include "game/player.h"
#include "game/step_ease.h"
#include <cstdio>
#include <cstdlib>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace vibe::game {

namespace {
constexpr float kHalfPi   = 1.57079632679f;
constexpr float kPitchCap = kHalfPi - 0.01f;
}

glm::vec3 Player::forward() const {
    float cp = std::cos(pitch);
    return { std::sin(yaw) * cp, std::sin(pitch), -std::cos(yaw) * cp };
}

glm::vec3 Player::right() const {
    return { std::cos(yaw), 0.0f, std::sin(yaw) };
}

glm::mat4 Player::view_matrix() const {
    // In double precision: "eye + forward" in floats rounds the look direction once the eye is far
    // from the origin (at 400 km up a float is 3 cm coarse - the view turned in steps of almost
    // two degrees, and looking around in space was jerky).
    const glm::dvec3 eye = glm::dvec3(eye_position());
    return glm::mat4(glm::lookAt(eye, eye + glm::dvec3(forward()), glm::dvec3(0.0, 1.0, 0.0)));
}

void update_player(Player& p, const PlayerInput& in, const Level& world, float dt) {
    update_player(p, in, std::span<const collision::AABB>(world.aabbs), dt);
}

void update_player(Player& p, const PlayerInput& in,
                   std::span<const collision::AABB> world_aabbs, float dt,
                   size_t static_count) {
    // Mouse-look has been moved to the render loop (so it runs at frame rate
    // for low latency, decoupled from fixed-timestep physics). Calls passing
    // mouse_dx/dy here would still apply, but the engine now passes 0.
    if (in.mouse_dx != 0.0f || in.mouse_dy != 0.0f) {
        p.yaw   += in.mouse_dx * Player::kMouseSensitivity;
        p.pitch -= in.mouse_dy * Player::kMouseSensitivity;
        p.pitch = std::clamp(p.pitch, -kPitchCap, kPitchCap);
    }

    // Smooth crouch lerp at ~8/sec (≈125 ms full transition). Decoupled from
    // hitbox to avoid the "uncrouch into a low ceiling" trap.
    {
        static const bool test_crawl = std::getenv("VIBE_TEST_CRAWL") != nullptr;   // capture hook
        float target = ((in.crawl && !in.swim) || test_crawl) ? 1.0f : 0.0f;
        float k = std::min(1.0f, 8.0f * dt);
        p.crouch_factor += (target - p.crouch_factor) * k;
        p.crouch_factor = std::clamp(p.crouch_factor, 0.0f, 1.0f);
    }

    if (in.swim) {
        // ---- Swimming ----
        // Wish direction in 3D: forward follows the view (look down and
        // swim forward = dive), strafe stays horizontal, Space rises,
        // Ctrl sinks.
        const glm::vec3 f3 = p.forward();
        const glm::vec3 r3(std::cos(p.yaw), 0.0f, std::sin(p.yaw));
        glm::vec3 wish3(0.0f);
        const glm::vec2 axis3 = in.move_axis();
        wish3 += f3 * axis3.y + r3 * axis3.x;
        if (in.jump)  wish3.y += 1.0f;
        if (in.crawl) wish3.y -= 1.0f;
        const float wl2 = glm::dot(wish3, wish3);
        const float eye_y = p.position.y + Player::kEyeOffsetStand;
        const float head_out = eye_y - in.water_y;            // > 0: eyes above the surface
        // Water drag (quadratic-ish feel: strong at speed, gentle when slow).
        {
            const float sp = glm::length(p.velocity);
            const float k = 1.6f + 0.35f * sp;
            p.velocity *= 1.0f / (1.0f + k * dt);
        }
        if (wl2 > 1e-6f) {
            const glm::vec3 wd = wish3 / std::sqrt(wl2);
            const float speed = in.sprint ? 5.2f : 3.4f;           // m/s (a strong crawl is ~2)
            p.velocity = physics::accelerate(p.velocity, wd, speed, 7.0f, dt);
        }
        // Buoyancy. The body floats with the eyes ~12 cm above the
        // surface: near the surface a damped spring holds that level
        // (unless the player is actively diving); deeper down the body
        // is almost neutral with a slow rise; anything lifted out of the
        // water falls back under gravity.
        const bool diving = in.crawl || (wl2 > 1e-6f && wish3.y < -0.25f * std::sqrt(wl2));
        const float float_eye = 0.12f;
        if (head_out > float_eye) {
            const float out = std::min(1.0f, (head_out - float_eye) / 0.55f);
            p.velocity.y -= in.gravity * out * dt;
        } else if (!diving) {
            const float below = float_eye - head_out;              // metres under the floating level
            if (below < 0.7f) {
                p.velocity.y += (below * 14.0f - p.velocity.y * 3.0f) * dt;
            } else {
                p.velocity.y += 1.7f * dt;                         // slow natural rise
            }
        }
        // Water jump: Space at the surface kicks the body up far enough
        // to clear a bank or a pier edge.
        const bool jp = in.jump && !p.jump_edge;
        if (jp && head_out > -0.15f) p.velocity.y = std::max(p.velocity.y, 5.2f);
        p.jump_edge = in.jump;
        p.air_jumps_left = Player::kAirJumps;

        auto mv = collision::slide_move(p.shape(), p.position, p.velocity,
                                        world_aabbs, dt, 4, static_count);
        p.position = mv.position;
        p.velocity = mv.velocity;
        p.on_ground = false;
        step_ease::State se{ p.step_smooth_offset, p.step_smooth_vel };
        step_ease::add(se, mv.step_amount);
        step_ease::tick(se, dt);
        p.step_smooth_offset = se.off; p.step_smooth_vel = se.vel;
        return;
    }

    // Build wish direction from input + horizontal axes (no pitch).
    glm::vec3 fwd_h(std::sin(p.yaw), 0.0f, -std::cos(p.yaw));
    glm::vec3 right_h(std::cos(p.yaw), 0.0f, std::sin(p.yaw));

    // (keys: -1 / 0 / 1 each way; a stick: any amount - pushed half way is walking slowly)
    const glm::vec2 axis = in.move_axis();
    glm::vec3 wish = fwd_h * axis.y + right_h * axis.x;

    // A VAULT begins (game/vault.h): on the ground, running at a waist-high box with the sprint key held or jump pressed,
    // pushing that way (not crouched). VIBE_NO_VAULT=1: never (a box is jumped as before).
    {
        static const bool kNoVault = std::getenv("VIBE_NO_VAULT") != nullptr;      // VIBE_NO_VAULT=1: the player never vaults over a low box (game/vault.h; jumping it as before)
        const bool jp = in.jump && !p.jump_edge;
        const glm::vec2 vh(p.velocity.x, p.velocity.z), wh(wish.x, wish.z);
        const bool pushing = glm::length(wh) > 0.1f && glm::length(vh) > 1.0f && glm::dot(glm::normalize(wh), glm::normalize(vh)) > 0.7f;
        VaultPlan plan;
        const char* why = "";
        if (!kNoVault && p.on_ground && !in.crawl && pushing && (in.sprint || jp) &&
            find_vault(p.position, Player::kHalfExtents.y, p.velocity, world_aabbs, plan, {}, &why)) {
            plan.seq = p.vault.seq + 1;
            p.vault = plan;
        }
        // VIBE_LOG_VAULT=1: with the sprint key held (or jump), every 10th tick why no vault began, and the one that did
        static const bool kLogVault = std::getenv("VIBE_LOG_VAULT") != nullptr;      // VIBE_LOG_VAULT=1: on stderr, while sprinting, why the player's vault did or did not begin (game/vault.h find_vault's reason)
        static int vlog = 0;
        if (kLogVault && (in.sprint || jp) && (p.vault.active || ++vlog % 10 == 0 || *why == 'o'))
            std::fprintf(stderr, "[vault] at %.2f %.2f %.2f v %.2f ground %d pushing %d: %s%s\n", double(p.position.x), double(p.position.y), double(p.position.z),
                         double(glm::length(glm::vec2(p.velocity.x, p.velocity.z))), int(p.on_ground), int(pushing), *why ? why : "-",
                         *why == 'o' ? " - VAULT BEGINS" : "");
    }

    // A VAULT under way (game/vault.h): the body on its path; at its end on the ground, running on at its pace.
    if (p.vault.active) {
        p.vault.t += dt;
        const glm::vec3 c = vault_center(p.vault, p.vault.t);
        p.velocity = (c - p.position) / std::max(dt, 1e-4f);
        p.position = c;
        p.on_ground = false;
        if (p.vault.t >= p.vault.duration()) {
            p.vault.active = false;
            p.velocity = glm::vec3(p.vault.dir.x, 0.0f, p.vault.dir.y) * p.vault.speed;
            p.on_ground = true;
        }
        p.jump_edge = in.jump;
        p.air_jumps_left = Player::kAirJumps;
        return;
    }


    float wish_len_sq = glm::dot(wish, wish);
    glm::vec3 wishdir(0.0f);
    float wishspeed = 0.0f;
    if (wish_len_sq > 1e-6f) {
        float len = std::sqrt(wish_len_sq);
        wishdir = wish / len;
        const float amount = std::min(len, 1.0f);
        // Sprint wins over crawl if both keys are held. Air movement keeps
        // the base air_wish_cap regardless — sprint/crawl are ground-only.
        float speed_mult = pace_mult(in.sprint, in.crawl, in.aiming);
        // Wading: water around the legs / waist slows the walk.
        speed_mult *= 1.0f - 0.55f * std::clamp(in.wade, 0.0f, 1.0f);
        wishspeed = kPlayerMove.max_walk_speed * speed_mult * amount;
    }

    // Apply ground friction or air drag style behavior, then accelerate.
    if (p.on_ground) {
        // 0.05 m/s snap threshold (matches Quake's "1 unit/s" for our meters world).
        p.velocity = physics::apply_friction(p.velocity,
            kPlayerMove.ground_friction, kPlayerMove.stop_speed, dt, 0.05f);
        // (2026-12-02) A slow pace accelerates as hard as stop_speed would: the push is accel x wishspeed and
        // friction below stop_speed takes stop_speed x friction, so any wish under 1.5 m/s (aiming at 1.28, a
        // stick pushed a little) never got going - the body stood at 0.1 m/s. Paces of 2.5 m/s and up are as before.
        const float push = wishspeed > 1e-4f ? std::max(wishspeed, kPlayerMove.stop_speed) / wishspeed : 1.0f;
        p.velocity = physics::accelerate(p.velocity, wishdir, wishspeed,
            kPlayerMove.ground_accel * push, dt);
    } else {
        p.velocity = physics::air_accelerate(p.velocity, wishdir, wishspeed,
            kPlayerMove.air_accel, kPlayerMove.air_wish_cap, dt);
    }

    // Gravity (per-tick override from PlayerInput so the menu can drive it).
    p.velocity = physics::apply_gravity(p.velocity, in.gravity, dt);

    // Jump: leading-edge-only so we don't burn the air jump on a single
    // long press. Ground jump uses the regular speed. Air (double) jump
    // gets +10% boost AND a horizontal-speed-scaled extra kick — when
    // strafe-jumping (high horizontal speed), the second jump goes a
    // bit higher than a standing double-jump, rewarding the trick.
    bool jump_pressed = in.jump && !p.jump_edge;
    if (jump_pressed) {
        if (p.on_ground) {
            p.velocity.y = kPlayerMove.jump_speed;
            p.on_ground  = false;
            p.air_jumps_left = game::Player::kAirJumps;
        } else if (p.air_jumps_left > 0) {
            // Base double-jump 10% higher than ground jump.
            float base = kPlayerMove.jump_speed * 1.10f;
            // Strafe bonus: scale with horizontal speed beyond walk
            // speed. At kMaxStrafe (12 m/s — well-tuned strafe-jump
            // chain), add up to +20% on top of the base.
            float hsp = std::sqrt(p.velocity.x * p.velocity.x +
                                   p.velocity.z * p.velocity.z);
            constexpr float kStrafeFloor = kPlayerMove.max_walk_speed;  // 8
            constexpr float kMaxStrafe   = kPlayerMove.max_walk_speed * kSprintMult;   // (12 when the run was 8)
            float strafe = glm::clamp((hsp - kStrafeFloor) /
                                       (kMaxStrafe - kStrafeFloor),
                                       0.0f, 1.0f);
            float jump_y = base * (1.0f + 0.20f * strafe);
            // Take the MAX of (current upward velocity, jump impulse) —
            // a double-jump while already rising shouldn't slow you
            // down, but a double-jump while falling should reset to a
            // full impulse.
            p.velocity.y = std::max(p.velocity.y, jump_y);
            p.air_jumps_left -= 1;
        }
    }
    p.jump_edge = in.jump;

    auto move = collision::slide_move(p.shape(), p.position, p.velocity,
                                       world_aabbs, dt, 4, static_count);
    p.position = move.position;
    p.velocity = move.velocity;
    bool was_grounded = p.on_ground;
    p.on_ground = move.grounded;
    // Refill air jumps the moment we touch ground (rising edge of
    // on_ground). Reset on the immediate jump above doesn't catch
    // landings between jumps.
    // was_grounded also covers terrain: the engine's heightfield snap sets
    // on_ground AFTER this function, so move.grounded alone never saw a
    // terrain landing (air jumps stayed spent after walking off a slope).
    if (p.on_ground || was_grounded) p.air_jumps_left = game::Player::kAirJumps;

    // STEP DOWN (2026-12-08): walking off a tread (on the ground the tick before, not jumping, nothing under
    // the box now) he is put on the floor within a step below instead of falling to it - going down a flight
    // of box stairs was a hop and a landing at every tread (half the frames in the air). The terrain has the
    // same "sticky" rule of its own (game_loop.cpp); this is the boxes'.
    float step = move.step_amount;
    if (was_grounded && !p.on_ground && !jump_pressed && p.velocity.y <= 0.5f) {
        constexpr float kStepDown = 0.45f;          // (collision.cpp kStepHeight: as far down as up)
        const float drop = collision::step_down(p.shape(), p.position, world_aabbs, kStepDown);
        if (drop >= 0.0f) {
            p.position.y -= drop;
            if (p.velocity.y < 0.0f) p.velocity.y = 0.0f;
            p.on_ground = true;
            if (drop > 0.02f) step -= drop;       // (a step's height: eased on the screen; less is a seam)
        }
    }

    // Step smoothing - the renderer subtracts step_smooth_offset from the eye y, so a step up or down a
    // stair reads as an even slope: this tick's step goes in, a critically damped spring takes it out
    // (game/step_ease.h; before 2026-12-08 steps up only, and an exponential decay at 10/s).
    step_ease::State se{ p.step_smooth_offset, p.step_smooth_vel };
    step_ease::add(se, step);
    step_ease::tick(se, dt);
    p.step_smooth_offset = se.off; p.step_smooth_vel = se.vel;
}

} // namespace vibe::game
