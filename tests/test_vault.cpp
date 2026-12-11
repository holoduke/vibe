// Vaulting over a low box (game/vault.h, game/player.cpp). docs/animation/motionbricks.md section 6c (2026-12-11).
#include "game/player.h"
#include "game/vault.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace vibe;

namespace {
// Flat floor (top y 0) and a wall across the way (-z) `ahead` m in front of x = 0, z = 0: `h` high, `depth` deep.
std::vector<collision::AABB> course(float ahead, float h, float depth, bool gap_under = false) {
    std::vector<collision::AABB> w;
    w.push_back({ glm::vec3(-50.0f, -1.0f, -50.0f), glm::vec3(50.0f, 0.0f, 50.0f) });
    w.push_back({ glm::vec3(-3.0f, gap_under ? 0.5f : 0.0f, -ahead - depth), glm::vec3(3.0f, h, -ahead) });
    return w;
}
struct Run { bool vaulted = false; float max_lift = 0.0f; float min_clear = 1e9f; float end_z = 0.0f; float end_speed = 0.0f; bool through = false; };
// Runs at -z from z = 8 (sprint or the run key + jump pressed at `jump_at` m before the wall), 4 s.
Run run(const std::vector<collision::AABB>& w, float ahead, float depth, bool sprint, float jump_at) {
    game::Player P;
    const float half = game::Player::kHalfExtents.y, dt = 1.0f / 120.0f;
    P.position = glm::vec3(0.0f, half + 0.01f, 8.0f);
    P.yaw = 0.0f;                                   // forward = -z
    for (int i = 0; i < 30; ++i) game::update_player(P, game::PlayerInput{}, w, dt);
    Run r;
    for (int i = 0; i < 120 * 4; ++i) {
        game::PlayerInput in; in.fwd = true; in.sprint = sprint;
        const float front = P.position.z - 0.3f;
        in.jump = jump_at > 0.0f && front < -ahead + jump_at && front > -ahead + jump_at - 0.5f;
        game::update_player(P, in, w, dt);
        if (P.vault.active) r.vaulted = true;
        const float feet = P.position.y - half;
        r.max_lift = std::max(r.max_lift, feet);
        // over the box (the body's footprint overlaps it): the feet over its top
        if (P.position.z - 0.3f < -ahead && P.position.z + 0.3f > -ahead - depth) r.min_clear = std::min(r.min_clear, feet - w[1].max.y);
        if (P.position.z < -ahead - depth - 2.0f && !P.vault.active) break;
    }
    r.end_z = P.position.z;
    r.end_speed = std::sqrt(P.velocity.x * P.velocity.x + P.velocity.z * P.velocity.z);
    r.through = r.end_z < -ahead - depth;
    return r;
}
}  // namespace

TEST_CASE("vault: a waist-high wall is vaulted at a sprint, the feet over its top, the run goes on", "[vault]") {
    const auto w = course(0.0f, 0.95f, 0.4f);
    const Run r = run(w, 0.0f, 0.4f, true, 0.0f);
    REQUIRE(r.vaulted);
    REQUIRE(r.through);
    REQUIRE(r.min_clear >= 0.0f);
    REQUIRE(r.max_lift < 0.95f + 0.2f);
    REQUIRE(r.end_speed > 2.5f);
}

TEST_CASE("vault: a low planter (0.55 m, just over a step) is vaulted at a sprint", "[vault]") {
    // (the shopping centre plaza's planters: 0.75 m boxes on 0.20 m paving - under the old 0.60 m minimum they stopped the body)
    const auto w = course(0.0f, 0.55f, 1.2f);
    const Run r = run(w, 0.0f, 1.2f, true, 0.0f);
    REQUIRE(r.vaulted);
    REQUIRE(r.through);
    REQUIRE(r.min_clear >= 0.0f);
}

TEST_CASE("vault: the run key and jump in reach vault; without either the wall stops the body", "[vault]") {
    const auto w = course(0.0f, 0.9f, 0.6f);
    const Run j = run(w, 0.0f, 0.6f, false, 3.0f);
    REQUIRE(j.vaulted);
    REQUIRE(j.through);
    const Run n = run(w, 0.0f, 0.6f, false, 0.0f);
    REQUIRE_FALSE(n.vaulted);
    REQUIRE_FALSE(n.through);
}

TEST_CASE("vault: what is not vaulted", "[vault]") {
    game::VaultPlan p;
    const glm::vec3 c(0.0f, 0.9f, 8.0f), v(0.0f, 0.0f, -6.0f);
    { const auto w = course(0.0f, 1.5f, 0.4f); REQUIRE_FALSE(game::find_vault(c, 0.9f, v, w, p)); }       // too high
    { const auto w = course(0.0f, 0.4f, 0.4f); REQUIRE_FALSE(game::find_vault(c, 0.9f, v, w, p)); }       // a step (stepped up)
    { const auto w = course(0.0f, 0.9f, 2.5f); REQUIRE_FALSE(game::find_vault(c, 0.9f, v, w, p)); }       // too deep
    { const auto w = course(0.0f, 0.9f, 0.4f, true); REQUIRE_FALSE(game::find_vault(c, 0.9f, v, w, p)); } // a gap under it
    { const auto w = course(0.0f, 0.9f, 0.4f); REQUIRE_FALSE(game::find_vault(glm::vec3(0.0f, 0.9f, 1.0f), 0.9f, v, w, p)); }   // right in front: jumped as before
    {   // something on the far side where the body comes down
        auto w = course(0.0f, 0.9f, 0.4f);
        w.push_back({ glm::vec3(-1.0f, 0.0f, -2.0f), glm::vec3(1.0f, 2.0f, -1.2f) });
        REQUIRE_FALSE(game::find_vault(c, 0.9f, v, w, p));
    }
    { const auto w = course(0.0f, 0.9f, 0.4f); REQUIRE(game::find_vault(glm::vec3(0.0f, 0.9f, 4.0f), 0.9f, v, w, p)); REQUIRE(p.cross_time() >= 0.69f); }
    { const auto w = course(0.0f, 0.9f, 0.4f); REQUIRE_FALSE(game::find_vault(c, 0.9f, v, w, p)); }     // too far yet
}

TEST_CASE("vault: the path is continuous and clears the box", "[vault]") {
    const auto w = course(0.0f, 1.1f, 1.2f);
    game::VaultPlan p;
    REQUIRE(game::find_vault(glm::vec3(0.0f, 0.9f, 4.0f), 0.9f, glm::vec3(0.0f, 0.0f, -4.0f), w, p));
    glm::vec3 prev = game::vault_center(p, 0.0f);
    for (float t = 0.0f; t <= p.duration(); t += 1.0f / 120.0f) {
        const glm::vec3 c = game::vault_center(p, t);
        REQUIRE(glm::length(c - prev) < 0.12f);
        if (c.z - 0.3f < 0.0f && c.z + 0.3f > -1.2f) REQUIRE(c.y - 0.9f >= 1.1f);
        prev = c;
    }
    REQUIRE(std::abs(game::vault_center(p, p.duration()).y - 0.9f) < 1e-4f);
}
