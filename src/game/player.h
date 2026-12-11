#pragma once

#include "game/collision.h"
#include "game/level.h"
#include "game/physics.h"
#include "game/vault.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/mat4x4.hpp>

#include <span>

namespace vibe::game {

struct PlayerInput {
    bool fwd = false, back = false, left = false, right = false;
    // The same as an amount, from a controller's stick (x right, y forward, length 0..1).
    // Zero when the keys are used: then the four above count.
    float ax = 0.0f, ay = 0.0f;
    glm::vec2 move_axis() const {
        if (ax != 0.0f || ay != 0.0f) return glm::vec2(ax, ay);
        return glm::vec2(float(right) - float(left), float(fwd) - float(back));
    }
    bool jump = false;
    bool sprint = false;    // Shift held — wishspeed × 1.5 on the ground
    bool aiming = false;    // sights up: a careful walk (x 0.55), no sprint
    bool crawl  = false;    // Ctrl held — wishspeed × 0.4 on the ground
    float mouse_dx = 0.0f;  // pixels of horizontal motion since last update
    float mouse_dy = 0.0f;
    // Override of the kPlayerMove.gravity constant. Engine sets this from
    // RtSettings::gravity each tick so the menu slider can drive fall rate
    // without rebuilding the constexpr MoveParams.
    float gravity = 25.0f;
    // Water. `swim`: the body is deep enough in open water to float -
    // movement follows the view direction (Space up, Ctrl down), with
    // water drag and buoyancy instead of ground friction / gravity.
    // `water_y` is the surface height. `wade` (0..1) slows walking
    // through shallows.
    bool  swim = false;
    float water_y = 0.0f;
    float wade = 0.0f;
};

struct Player {
    // AABB center (NOT feet). The eye sits near the top.
    // Spawn slightly above floor (feet at y≈0.6) so first-frame gravity has room
    // to settle without depenetration kicking in.
    glm::vec3 position{ 0.0f, 1.5f, 12.0f };
    glm::vec3 velocity{ 0.0f };
    float yaw   = 0.0f;   // radians; 0 looks down -Z
    float pitch = 0.0f;   // radians; clamped to (-pi/2, +pi/2)
    bool on_ground = false;
    // 0 = standing, 1 = crawling. Lerped toward in.crawl per tick. Drives the
    // eye-height drop so the camera physically lowers when Ctrl is held.
    // Hitbox is intentionally NOT scaled — avoids the "uncrouch into a low
    // ceiling" trap that needs explicit clearance checks to handle safely.
    float crouch_factor = 0.0f;
    // Smoothing offset for stair step-ups. When slide_move snaps the player
    // up by a step's height, the physics position jumps instantly but the
    // eye is rendered at `position.y + eye_offset_y - step_smooth_offset`
    // — so it keeps its old height for a frame and rises smoothly back as
    // step_smooth_offset decays toward zero.
    // (2026-12-08: steps DOWN go in too, and it goes back to zero by a critically damped spring -
    //  game/step_ease.h; step_smooth_vel is its rate. step_smooth_prev is the offset at the tick before,
    //  drawn between the two with the same weight as the position - world_render.cpp compute_frame_view.)
    float step_smooth_offset = 0.0f;
    float step_smooth_vel = 0.0f;
    float step_smooth_prev = 0.0f;
    // Double-jump state. air_jumps_left starts at kAirJumps when the
    // player leaves the ground; each in-air space press consumes one.
    // jump_edge tracks the previous tick's `in.jump` so we only fire
    // on the leading edge (held-down doesn't burn both jumps in one
    // frame).
    int  air_jumps_left = 0;
    bool jump_edge      = false;
    static constexpr int kAirJumps = 1;        // 1 = double-jump total
    // A vault over a low box (game/vault.h): while active the body follows its path (collision off, checked clear).
    VaultPlan vault;

    // 0.6 m wide, 1.8 m tall — narrower than the previous 0.8 m so the player
    // can fit between closer obstacles (settled boxes, lantern posts, etc.).
    static constexpr glm::vec3 kHalfExtents{ 0.3f, 0.9f, 0.3f };
    // HOW TALL EVERYBODY IS (docs/ARCHITECTURE.md "How tall everybody is").
    // kBodyEyeHeight: the eye over the feet that the character meshes and the cooked animation are
    // made for - the soldier's mesh, every NPC build (player_body.cpp body_scale_) and soldier.qanim
    // (vibe_animcook: re-cook after a change - docs/animation/actions.md). The NPC world's people are
    // this size (times their own people_look height). Model space of every animator is in these units.
    static constexpr float kBodyEyeHeight = 1.66f;
    static constexpr float kBodyCrawlEyeHeight = 1.02f;     // ... crouched (the crawl key): a deep crouch
    // kBodyScale: the player's own soldier against that (2026-12-07, the owner: "our head position is
    // too high, we should be roughly the same as the other npcs"): the people standing about have their
    // eyes at about 1.60 m (VIBE_LOG_HEIGHTS), the player's camera was at 1.66. The player's body - first
    // person, third person, and the copy the others see - is drawn this much smaller (its model matrix
    // carries the scale: net_anim.h player_body_frame), so its eyes are where its camera is.
    // (2026-12-09, the owner: "I find some people relative to us big. Is our head position good?"): 0.964 put the
    // camera at 1.60 m - the eyes of a 1.71 m man - while the people about were drawn against the soldier's 1.66 m eye,
    // 7.5 % bigger than the player's own body (a MetaHuman as tall as the player's identity had its eyes at 1.72). Now
    // the player stands as a 1.80 m man, his eyes at 1.68 m, and every MetaHuman is drawn on the same ruler
    // (engine/mh_people.h drawn_scale): somebody made as tall as the player's identity is exactly as tall as he is.
    static constexpr float kBodyScale = 1.012f;
    // From AABB center, standing: the eye 1.68 m above the feet (kBodyEyeHeight x kBodyScale).
    // (2026-12-07 .. 12-09 0.70, an eye at 1.60 m; 2026-12-01 .. 12-07 it was 0.76, an eye at 1.66 m; before that 0.7.)
    static constexpr float kEyeOffsetStand = kBodyEyeHeight * kBodyScale - 0.9f;
    // Crouched: the eye 0.98 m above the feet, the same crouch on the smaller body (2026-12-01: was
    // -0.5, an eye 0.40 m up - a prone eye on a body that crouches: the animation had to push the
    // hips into the ground and the feet went half a metre under it. The hitbox never changed anyway).
    static constexpr float kEyeOffsetCrawl = kBodyCrawlEyeHeight * kBodyScale - 0.9f;
    static constexpr float kMouseSensitivity = 0.0035f;

    collision::AABB shape() const {
        return { -kHalfExtents, kHalfExtents };
    }

    float eye_offset_y() const {
        return kEyeOffsetStand +
               (kEyeOffsetCrawl - kEyeOffsetStand) * crouch_factor;
    }

    glm::vec3 eye_position() const {
        return position + glm::vec3(0.0f,
                                     eye_offset_y() - step_smooth_offset,
                                     0.0f);
    }

    glm::vec3 forward() const;  // unit vector in look direction
    glm::vec3 right() const;    // unit vector to right of look (horizontal-only)
    glm::mat4 view_matrix() const;
};

// Quake-feel parameters scaled for a 1-unit ≈ 1-meter world.
inline constexpr physics::MoveParams kPlayerMove{
    .ground_friction = 6.0f,
    .ground_accel    = 10.0f,
    .air_accel       = 10.0f,
    .air_wish_cap    = 0.75f,
    .stop_speed      = 2.5f,
    // HUMAN PACES (2026-12-01; was 8 m/s with a sprint of 12 - twice an athlete's run, and no
    // captured gait goes that fast, so the legs were stretched over the ground). The movement key
    // alone is a run, 4.0 m/s; sprint 6.8; crouched 1.6; aiming (sights up) a careful walk of 1.8;
    // a stick pushed part way walks. Multipliers: pace_mult() below. Vehicles and aircraft have
    // their own speeds and are not affected.
    .max_walk_speed  = 4.0f,
    .gravity         = 25.0f,
    // ~1.45 m vertical clearance: jump_speed^2 / (2 * gravity).
    .jump_speed      = 8.5f,
};

// The share of kPlayerMove.max_walk_speed a key combination asks for (the controller, the
// animation's request, the network's reconstruction of it - one rule). Sprint wins over crawl;
// aiming caps it at a careful walk.
inline constexpr float kSprintMult = 1.7f;     // 6.8 m/s
inline constexpr float kCrawlMult  = 0.4f;     // 1.6 m/s, crouched
inline constexpr float kAimMult    = 0.45f;    // 1.8 m/s, sights up
inline constexpr float pace_mult(bool sprint, bool crawl, bool aiming) {
    float m = sprint ? kSprintMult : crawl ? kCrawlMult : 1.0f;
    if (aiming) m = (m < 1.0f ? m : 1.0f) * kAimMult;
    return m;
}

// `static_count` is the number of leading entries in world_aabbs that are
// STATIC level geometry — collision::slide_move uses it so the auto step-up
// only fires on stairs/static brushes, not on pushable dynamic crates.
// Default npos treats every entry as static (matches the convenience
// overload below).
void update_player(Player& p, const PlayerInput& in,
                   std::span<const collision::AABB> world_aabbs, float dt,
                   size_t static_count = static_cast<size_t>(-1));

// Convenience overload: collision against the static level only.
void update_player(Player& p, const PlayerInput& in, const Level& world, float dt);

} // namespace vibe::game
