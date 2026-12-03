// TURNING ROUND IN THE ROAD (npc/turn_round.h): the turn in three moves by itself, with a bicycle model as the
// traffic's and the commuters' (wheelbase 2.7 m, lock 0.6 rad, the wheel turned at 1.5 rad/s).
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include "npc/turn_round.h"

using namespace vibe;

namespace {
struct Out { bool done = false, failed = false; int moves = 0; float worst_out = 0.0f, t = 0.0f, yaw = 0.0f, lat = 0.0f; };
// A car in the right-hand lane of a road along -z (its centre line x = 0, the asphalt `half` each side), heading -z,
// turns round. `wall`: something stands across the whole road this far ahead of its nose (the guard refuses a move into it).
Out turn(float half, float lane, float hl = 2.35f, float hw = 1.02f, float wall = 1e9f) {
    const float kWheelbase = 2.7f, kMaxSteer = 0.6f, kSteerRate = 1.5f, dt = 0.1f;
    glm::vec2 pos(lane, 0.0f); float yaw = 0.0f, steer = 0.0f, speed = 0.0f;
    glm::vec2 rear = pos - glm::vec2(std::sin(yaw), -std::cos(yaw)) * (kWheelbase * 0.5f);
    npc::TurnRound T; T.begin(3.14159265f);
    Out o; bool blocked = false; float adv = 0.0f;
    const float z_wall = -(hl + wall);
    for (int i = 0; i < 1200; ++i) {
        const npc::TurnCmd c = npc::turn_step(T, pos, yaw, glm::vec2(0.0f), glm::vec2(0.0f, -1.0f), -half, half, hl, hw, kMaxSteer, blocked, adv, dt);
        o.t += dt;
        if (c.done) { o.done = true; break; }
        if (c.failed) { o.failed = true; break; }
        steer += std::clamp(c.steer - steer, -kSteerRate * dt, kSteerRate * dt);
        if (c.reverse != (speed < 0.0f)) speed = 0.0f;
        float sp = std::abs(speed);
        sp = std::max(0.0f, sp + std::clamp(c.v - sp, -3.2f * dt, 1.8f * dt));
        const float v = c.reverse ? -sp : sp;
        const glm::vec2 p0 = pos, r0 = rear; const float y0 = yaw;
        yaw = npc::turn_wrap(yaw + v / kWheelbase * std::tan(steer) * dt);
        const glm::vec2 f(std::sin(yaw), -std::cos(yaw)), r(std::cos(yaw), std::sin(yaw));
        rear += f * v * dt; pos = rear + f * (kWheelbase * 0.5f); speed = v;
        float zmin = 1e9f;
        for (float a : { -1.0f, 1.0f }) for (float b : { -1.0f, 1.0f }) {
            const glm::vec2 q = pos + f * (a * hl) + r * (b * hw);
            o.worst_out = std::max(o.worst_out, std::abs(q.x) - half);
            zmin = std::min(zmin, q.y);
        }
        blocked = zmin < z_wall;
        if (blocked) { pos = p0; rear = r0; yaw = y0; speed = 0.0f; }
        adv = glm::distance(pos, p0);
    }
    o.moves = T.moves; o.yaw = yaw; o.lat = pos.x;
    return o;
}
}  // namespace

TEST_CASE("turning round: three moves within a highway's width, never off the asphalt", "[turn]") {
    const Out o = turn(5.5f, 1.9f);
    INFO("moves " << o.moves << ", " << o.t << " s, furthest out " << o.worst_out << " m, ends at x " << o.lat << " yaw " << o.yaw);
    REQUIRE(o.done);
    REQUIRE(o.moves <= 3);                         // (forward, back, forward)
    REQUIRE(o.worst_out < 0.35f);                  // (a corner may brush the edge line while the wheel comes round)
    REQUIRE(std::abs(npc::turn_wrap(o.yaw - 3.14159265f)) < 0.27f);
    REQUIRE(o.lat < 1.0f);                         // (it ends on the other side of where it began)
    REQUIRE(o.t < 45.0f);
}

TEST_CASE("turning round: a narrower road takes more moves, still within its width", "[turn]") {
    const Out o = turn(3.6f, 1.4f);
    INFO("moves " << o.moves << ", " << o.t << " s, furthest out " << o.worst_out << " m");
    REQUIRE(o.done);
    REQUIRE(o.moves >= 3);
    REQUIRE(o.moves <= 9);
    REQUIRE(o.worst_out < 0.35f);
}

TEST_CASE("turning round: right behind what stands in the road - the guard's refusal is a move's end, not a way through", "[turn]") {
    const Out o = turn(5.5f, 1.9f, 2.35f, 1.02f, 1.5f);
    INFO("moves " << o.moves << ", " << o.t << " s, furthest out " << o.worst_out << " m");
    REQUIRE(o.done);
    REQUIRE(o.worst_out < 0.35f);
    REQUIRE(o.moves <= 7);
}

TEST_CASE("turning round: too narrow a road is not turned in", "[turn]") {
    REQUIRE(npc::turn_fits(11.0f, 4.7f));
    REQUIRE(npc::turn_fits(7.2f, 4.7f));
    REQUIRE(!npc::turn_fits(4.4f, 4.7f));          // (a one-lane road)
    REQUIRE(!npc::turn_fits(11.0f, 11.5f));        // (a bus across a highway)
}
