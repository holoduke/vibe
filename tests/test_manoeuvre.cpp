// THE MANOEUVRE PLANNER (npc/manoeuvre.h): the plans by themselves, and driven by a bicycle model as the
// traffic's and the commuters' (wheelbase 2.7 m, lock 0.6 rad, the wheel turned at 1.5 rad/s).
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

#include "npc/manoeuvre.h"
#include "npc/vehicle_space.h"

using namespace vibe;

namespace {
constexpr float kPi = 3.14159265f;
float wrapa(float a) { while (a > kPi) a -= 2.0f * kPi; while (a < -kPi) a += 2.0f * kPi; return a; }

struct Box { glm::vec2 c; float yaw, hl, hw; };
struct Disc { glm::vec2 c; float r; };
struct Scene {
    std::vector<Box> boxes; std::vector<Disc> discs;
    void paint(npc::PlanGrid& G) const {
        for (const Box& b : boxes) G.block_box(b.c, b.yaw, b.hl, b.hw);
        for (const Disc& d : discs) G.block_disc(d.c, d.r);
    }
    // the car's real outline against the real shapes (not the grid's cells)
    bool touches(glm::vec2 mid, float yaw, const npc::CarGeom& car) const {
        const npc::VBox me = npc::vs_box(1, glm::vec3(mid.x, 0.0f, mid.y), yaw, car.hl, car.hw);
        for (const Box& b : boxes) if (npc::vs_overlap(me, npc::vs_box(2, glm::vec3(b.c.x, 0.0f, b.c.y), b.yaw, b.hl, b.hw))) return true;
        const glm::vec2 fw(std::sin(yaw), -std::cos(yaw)), rt(std::cos(yaw), std::sin(yaw));
        for (const Disc& d : discs) {
            const glm::vec2 q = d.c - mid;
            const float ex = std::max(std::abs(glm::dot(q, fw)) - car.hl, 0.0f), ez = std::max(std::abs(glm::dot(q, rt)) - car.hw, 0.0f);
            if (ex * ex + ez * ez < d.r * d.r) return true;
        }
        return false;
    }
};

// Every point of a plan: no curve tighter than the car's circle, no jump, the outline clear of the scene.
void check_plan(const npc::Plan& P, const npc::CarGeom& car, const Scene& S, const npc::PlanGrid* G = nullptr) {
    REQUIRE(P.ok);
    REQUIRE(P.pts.size() >= 2);
    const float kmax = 1.0f / car.min_radius();
    for (size_t i = 0; i < P.pts.size(); ++i) {
        const npc::PlanPt& p = P.pts[i];
        REQUIRE(std::abs(p.kappa) <= kmax + 1e-4f);
        REQUIRE_FALSE(S.touches(p.mid, p.yaw, car));
        if (G) REQUIRE(G->surface(p.mid) != npc::kSurfNoGo);
        if (i == 0) continue;
        const npc::PlanPt& a = P.pts[i - 1];
        const float d = glm::distance(a.rear, p.rear);
        REQUIRE(d <= 0.31f);
        // (the heading turns no faster than the tightest circle lets it)
        REQUIRE(std::abs(wrapa(p.yaw - a.yaw)) <= d * kmax + 2e-3f);
        // (and it moves the way it faces - forward or backward, never sideways)
        if (d > 0.05f) {
            const glm::vec2 fw(std::sin(a.yaw), -std::cos(a.yaw));
            const float along = glm::dot(p.rear - a.rear, fw) / d;
            REQUIRE(std::abs(along) > 0.99f);
            REQUIRE((along < 0.0f) == p.rev);
        }
    }
}

struct Drive { bool done = false, failed = false, touched = false; float worst_off = 0.0f, t = 0.0f; glm::vec2 mid{0.0f}; float yaw = 0.0f; int gear_changes = 0; float most_turn_standing = 0.0f; };
// A bicycle model drives the plan with man_step, the wheel turned at 1.5 rad/s.
Drive drive(const std::shared_ptr<const npc::Plan>& P, const npc::CarGeom& car, const Scene& S, npc::CarPose start) {
    const float dt = 0.05f, kSteerRate = 1.5f;
    Drive o;
    npc::ManFollow F; F.begin(P);
    glm::vec2 mid = start.p; float yaw = start.yaw, steer = 0.0f, v = 0.0f; bool was_rev = false;
    for (; o.t < 240.0f; o.t += dt) {
        const npc::ManCmd c = npc::man_step(F, mid, yaw, v, car, false, dt);
        if (c.done) { o.done = true; break; }
        if (c.failed) { o.failed = true; break; }
        if (c.reverse != was_rev) { REQUIRE(v < 0.2f); ++o.gear_changes; was_rev = c.reverse; }      // (a gear is changed standing)
        v = std::max(0.0f, v + std::clamp(c.v - v, -3.2f * dt, 1.8f * dt));
        steer += std::clamp(c.steer - steer, -kSteerRate * dt, kSteerRate * dt);
        const float sv = c.reverse ? -v : v;
        const float y0 = yaw;
        glm::vec2 fw(std::sin(yaw), -std::cos(yaw));
        glm::vec2 rear = mid - fw * (car.wheelbase * 0.5f);
        yaw = wrapa(yaw + sv / car.wheelbase * std::tan(steer) * dt);
        fw = glm::vec2(std::sin(yaw), -std::cos(yaw));
        rear += fw * (sv * dt);
        mid = rear + fw * (car.wheelbase * 0.5f);
        if (v < 0.01f) o.most_turn_standing = std::max(o.most_turn_standing, std::abs(wrapa(yaw - y0)));
        if (S.touches(mid, yaw, car)) o.touched = true;
        float off = 1e9f;
        for (const npc::PlanPt& q : P->pts) off = std::min(off, glm::distance(q.mid, mid));
        o.worst_off = std::max(o.worst_off, off);
    }
    o.mid = mid; o.yaw = yaw;
    return o;
}
}  // namespace

TEST_CASE("plan: round a hole in the lane - a real path by the car's own circle, clear of the hole", "[plan]") {
    // a road along -z; the car in the right-hand lane (x = 1.9), a hole of 4.5 m in that lane 25 m ahead
    npc::CarGeom car;
    Scene S; S.discs.push_back({ glm::vec2(1.9f, -25.0f), 4.5f });
    npc::PlanGrid G; G.reset(glm::vec2(1.9f, -25.0f), 34.0f);
    G.fill([](glm::vec2 p) { return std::abs(p.x) < 3.8f ? npc::kSurfRoad : std::abs(p.x) < 5.5f ? npc::kSurfVerge : std::abs(p.x) < 16.0f ? npc::kSurfGrass : npc::kSurfNoGo; });
    S.paint(G); G.finish();
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f }; rq.goal = { glm::vec2(1.9f, -50.0f), 0.0f };
    const npc::Plan P = npc::plan_now(G, rq);
    INFO("length " << P.length << " m, " << P.expanded << " nodes, " << P.ms << " ms, backed " << P.backed);
    check_plan(P, car, S, &G);
    REQUIRE(P.cusps == 0);                 // (room enough: nobody backs)
    REQUIRE(P.length < 62.0f);
    REQUIRE(P.expanded < 6000);
    // driven: it gets there, never more than half a metre off the plan, never in the hole
    const Drive d = drive(std::make_shared<npc::Plan>(P), car, S, rq.start);
    INFO("worst off the plan " << d.worst_off << " m, " << d.t << " s");
    REQUIRE(d.done);
    REQUIRE_FALSE(d.touched);
    REQUIRE(d.worst_off < 0.5f);
    REQUIRE(glm::distance(d.mid, rq.goal.p) < 1.0f);
}

TEST_CASE("plan: a car that TURNS at a junction with the hole in its turn joins the side road beyond it", "[plan]") {
    // the highway along -z, a side road leaving to the left (-x) at z = -30; the car comes up the right-hand lane and
    // turns left; the hole lies where its turn crosses the junction's middle
    npc::CarGeom car;
    Scene S; S.discs.push_back({ glm::vec2(-0.5f, -29.0f), 4.6f });
    npc::PlanGrid G; G.reset(glm::vec2(-8.0f, -24.0f), 38.0f);
    G.fill([](glm::vec2 p) {
        const bool hwy = std::abs(p.x) < 3.8f, side = p.x < 0.0f && std::abs(p.y + 30.0f) < 3.8f;
        if (hwy || side) return npc::kSurfRoad;
        const float d = std::min(std::abs(p.x) - 3.8f, p.x < 0.0f ? std::abs(p.y + 30.0f) - 3.8f : 1e9f);
        return d < 1.7f ? npc::kSurfVerge : d < 14.0f ? npc::kSurfGrass : npc::kSurfNoGo;
    });
    S.paint(G); G.finish();
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, -6.0f), 0.0f };
    rq.goal = { glm::vec2(-22.0f, -31.9f), -0.5f * kPi };          // on the side road, in its right-hand lane, heading -x
    const npc::Plan P = npc::plan_now(G, rq);
    INFO("length " << P.length << " m, " << P.expanded << " nodes, " << P.ms << " ms, cusps " << P.cusps);
    check_plan(P, car, S, &G);
    REQUIRE(P.length < 75.0f);
    const Drive d = drive(std::make_shared<npc::Plan>(P), car, S, rq.start);
    REQUIRE(d.done);
    REQUIRE_FALSE(d.touched);
    REQUIRE(glm::distance(d.mid, rq.goal.p) < 1.0f);
    REQUIRE(std::abs(wrapa(d.yaw - rq.goal.yaw)) < 0.3f);
}

TEST_CASE("plan: too near what stands to swing out - it backs up first, then goes round", "[plan]") {
    npc::CarGeom car;
    Scene S;
    S.boxes.push_back({ glm::vec2(1.9f, -5.6f), 0.0f, 2.3f, 1.0f });       // a wreck a metre before its nose
    S.boxes.push_back({ glm::vec2(8.0f, -4.0f), 0.0f, 12.0f, 2.0f });      // a wall along the right-hand side
    npc::PlanGrid G; G.reset(glm::vec2(1.9f, -10.0f), 26.0f);
    G.fill([](glm::vec2 p) { return std::abs(p.x) < 3.8f ? npc::kSurfRoad : npc::kSurfGrass; });
    S.paint(G); G.finish();
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f }; rq.goal = { glm::vec2(1.9f, -22.0f), 0.0f };
    const npc::Plan P = npc::plan_now(G, rq);
    INFO("length " << P.length << " m, backed " << P.backed << " m, cusps " << P.cusps << ", " << P.expanded << " nodes, " << P.ms << " ms");
    check_plan(P, car, S, &G);
    REQUIRE(P.cusps >= 1);
    REQUIRE(P.backed > 0.5f);
    REQUIRE(P.pts.front().rev);            // the first move is backward
    const Drive d = drive(std::make_shared<npc::Plan>(P), car, S, rq.start);
    INFO("gear changes " << d.gear_changes << ", worst off " << d.worst_off);
    REQUIRE(d.done);
    REQUIRE_FALSE(d.touched);
    REQUIRE(d.most_turn_standing < 1e-4f);  // (it never turns on the spot)
    // forward only: there is no way (and the search says so within its budget)
    rq.reverse_ok = false; rq.max_nodes = 6000;
    const npc::Plan Q = npc::plan_now(G, rq);
    INFO("forward only: " << Q.expanded << " nodes");
    REQUIRE((!Q.ok || Q.cusps == 0));
}

TEST_CASE("plan: a turn in the road - three moves within the asphalt, into the lane that goes back", "[plan]") {
    npc::CarGeom car;
    Scene S;
    npc::PlanGrid G; G.reset(glm::vec2(0.0f, 0.0f), 22.0f);
    G.fill([](glm::vec2 p) { return std::abs(p.x) < 4.6f ? npc::kSurfRoad : npc::kSurfNoGo; });      // (9.2 m between two walls)
    G.finish();
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f }; rq.goal = { glm::vec2(-1.9f, 6.0f), kPi };
    const npc::Plan P = npc::plan_now(G, rq);
    INFO("length " << P.length << " m, backed " << P.backed << " m, cusps " << P.cusps << ", " << P.expanded << " nodes, " << P.ms << " ms");
    check_plan(P, car, S, &G);
    REQUIRE(P.cusps >= 2);                 // (its circle is 7.9 m across at the axle, the car longer: not in one move)
    REQUIRE(P.cusps <= 6);
    for (const npc::PlanPt& p : P.pts) REQUIRE(std::abs(p.mid.x) < 4.6f);
    const Drive d = drive(std::make_shared<npc::Plan>(P), car, S, rq.start);
    REQUIRE(d.done);
    REQUIRE(std::abs(wrapa(d.yaw - kPi)) < 0.3f);
    REQUIRE(d.most_turn_standing < 1e-4f);
    // a wide road: one sweep, no backing
    npc::PlanGrid W; W.reset(glm::vec2(0.0f, 0.0f), 26.0f);
    W.fill([](glm::vec2 p) { return std::abs(p.x) < 9.0f ? npc::kSurfRoad : npc::kSurfNoGo; });
    W.finish();
    rq.start = { glm::vec2(5.5f, 0.0f), 0.0f }; rq.goal = { glm::vec2(-5.5f, 4.0f), kPi };
    const npc::Plan U = npc::plan_now(W, rq);
    check_plan(U, car, S, &W);
    REQUIRE(U.cusps == 0);
}

TEST_CASE("plan: a one-lane road - no turn there; a lorry backs along it to the junction", "[plan]") {
    npc::CarGeom lorry; lorry.wheelbase = 4.2f; lorry.max_steer = 0.55f; lorry.hl = 3.1f; lorry.hw = 1.15f;
    Scene S;
    npc::PlanGrid G; G.reset(glm::vec2(0.0f, 14.0f), 30.0f);
    // a lane 4.4 m wide along z; at z = 30 it opens into a junction 16 m square
    G.fill([](glm::vec2 p) { return (std::abs(p.x) < 2.2f || (std::abs(p.y - 34.0f) < 8.0f && std::abs(p.x) < 8.0f)) ? npc::kSurfRoad : npc::kSurfNoGo; });
    G.finish();
    npc::PlanRequest rq; rq.car = lorry; rq.start = { glm::vec2(0.0f, 0.0f), 0.0f };
    // turning round where it stands: there is no way, and the search knows within its budget
    rq.goal = { glm::vec2(0.0f, 2.0f), kPi }; rq.max_nodes = 8000;
    const npc::Plan T = npc::plan_now(G, rq);
    INFO("turn: " << T.expanded << " nodes, " << T.ms << " ms, ok " << T.ok << " cusps " << T.cusps << " length " << T.length);
    // (the only way to face back is to back to the junction and turn there: a long way with much backing - or none)
    if (T.ok) { check_plan(T, lorry, S, &G); REQUIRE(T.backed > 20.0f); }
    // backing to the junction: a plan that ARRIVES backing
    rq.goal = { glm::vec2(0.0f, 28.0f), 0.0f }; rq.end_any_gear = true; rq.max_nodes = 24000;
    const npc::Plan B = npc::plan_now(G, rq);
    INFO("back: " << B.length << " m, backed " << B.backed << ", " << B.expanded << " nodes");
    check_plan(B, lorry, S, &G);
    REQUIRE(B.cusps == 0);
    REQUIRE(B.backed > 27.0f);
    for (const npc::PlanPt& p : B.pts) REQUIRE(p.rev);
    const Drive d = drive(std::make_shared<npc::Plan>(B), lorry, S, rq.start);
    REQUIRE(d.done);
    REQUIRE(glm::distance(d.mid, rq.goal.p) < 0.8f);
}

TEST_CASE("plan: boxed in between two cars - out in several moves when the lane beside is free; no way when it is not", "[plan]") {
    npc::CarGeom car;
    Scene S;
    S.boxes.push_back({ glm::vec2(1.9f, -6.4f), 0.0f, 2.28f, 0.94f });     // the car ahead: 1.8 m between the bumpers
    S.boxes.push_back({ glm::vec2(1.9f, 6.4f), 0.0f, 2.28f, 0.94f });      // the car behind
    npc::PlanGrid G; G.reset(glm::vec2(0.0f, 0.0f), 24.0f);
    G.fill([](glm::vec2 p) { return std::abs(p.x) < 4.6f ? npc::kSurfRoad : npc::kSurfNoGo; });
    S.paint(G); G.finish();
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f }; rq.goal = { glm::vec2(-1.9f, 8.0f), kPi };
    const npc::Plan P = npc::plan_now(G, rq);
    INFO("length " << P.length << " m, backed " << P.backed << " m, cusps " << P.cusps << ", " << P.expanded << " nodes, " << P.ms << " ms");
    check_plan(P, car, S, &G);
    REQUIRE(P.cusps >= 2);
    const Drive d = drive(std::make_shared<npc::Plan>(P), car, S, rq.start);
    INFO("driven: worst off " << d.worst_off << ", gear changes " << d.gear_changes);
    REQUIRE(d.done);
    REQUIRE_FALSE(d.touched);
    // the other lane full too (a wall of cars beside it): no way - said, not driven through
    Scene S2 = S;
    S2.boxes.push_back({ glm::vec2(-1.9f, 0.0f), 0.0f, 14.0f, 0.94f });
    npc::PlanGrid G2; G2.reset(glm::vec2(0.0f, 0.0f), 24.0f);
    G2.fill([](glm::vec2 p) { return std::abs(p.x) < 4.6f ? npc::kSurfRoad : npc::kSurfNoGo; });
    S2.paint(G2); G2.finish();
    rq.max_nodes = 12000;
    const npc::Plan Q = npc::plan_now(G2, rq);
    INFO("boxed: " << Q.expanded << " nodes, " << Q.ms << " ms");
    REQUIRE_FALSE(Q.ok);
}

TEST_CASE("plan: grass costs more than asphalt - the way round keeps to the road where the road is free", "[plan]") {
    npc::CarGeom car;
    Scene S; S.boxes.push_back({ glm::vec2(1.9f, -20.0f), 0.0f, 2.3f, 1.0f });        // a wreck in its lane: the other lane is free
    npc::PlanGrid G; G.reset(glm::vec2(0.0f, -20.0f), 30.0f);
    G.fill([](glm::vec2 p) { return std::abs(p.x) < 3.8f ? npc::kSurfRoad : npc::kSurfGrass; });
    S.paint(G); G.finish();
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f }; rq.goal = { glm::vec2(1.9f, -40.0f), 0.0f };
    const npc::Plan P = npc::plan_now(G, rq);
    check_plan(P, car, S, &G);
    float most_left = 0.0f, most_right = 0.0f;
    for (const npc::PlanPt& p : P.pts) { most_left = std::min(most_left, p.mid.x); most_right = std::max(most_right, p.mid.x); }
    INFO("x from " << most_left << " to " << most_right);
    REQUIRE(most_left < -0.5f);            // (round it on the left, over the other lane)
    REQUIRE(most_right < 3.0f);            // (not over the grass on the right)
}

TEST_CASE("plan: the budget - plans that wait are searched in turn, so many nodes a tick; a driven way is proven for the next", "[plan]") {
    npc::CarGeom car;
    auto G = std::make_shared<npc::PlanGrid>();
    G->reset(glm::vec2(1.9f, -25.0f), 34.0f);
    G->fill([](glm::vec2 p) { return std::abs(p.x) < 3.8f ? npc::kSurfRoad : std::abs(p.x) < 16.0f ? npc::kSurfGrass : npc::kSurfNoGo; });
    G->block_disc(glm::vec2(1.9f, -25.0f), 4.5f); G->finish();
    npc::Manoeuvre M; M.set_budget(100, 1);
    REQUIRE(M.may_build());
    REQUIRE_FALSE(M.may_build());          // (one square a tick)
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f }; rq.goal = { glm::vec2(1.9f, -50.0f), 0.0f };
    const int a = M.ask(G, rq);
    rq.start.p.y = 4.0f;
    const int b = M.ask(G, rq);
    std::shared_ptr<const npc::Plan> pa, pb;
    REQUIRE(M.poll(a, pa) == npc::Manoeuvre::St::Wait);
    int ticks = 0; npc::Manoeuvre::St sa = npc::Manoeuvre::St::Wait, sb = npc::Manoeuvre::St::Wait;
    for (; ticks < 400 && (sa == npc::Manoeuvre::St::Wait || sb == npc::Manoeuvre::St::Wait); ++ticks) {
        M.tick();
        if (sa == npc::Manoeuvre::St::Wait) sa = M.poll(a, pa);
        if (sb == npc::Manoeuvre::St::Wait) sb = M.poll(b, pb);
    }
    INFO(M.report());
    REQUIRE(sa == npc::Manoeuvre::St::Done);
    REQUIRE(sb == npc::Manoeuvre::St::Done);
    REQUIRE(pa->ok);
    REQUIRE(ticks >= 2);                   // (it took more than a tick: the budget held)
    REQUIRE(M.stats().nodes <= (long long)(ticks) * 100 + 2);
    REQUIRE(M.poll(a, pa) == npc::Manoeuvre::St::Unknown);
    // the same plan twice from the same question (the server's rule: nothing depends on the clock)
    const npc::Plan again = npc::plan_now(*G, [&] { npc::PlanRequest r = rq; r.start.p.y = 0.0f; return r; }());
    REQUIRE(again.pts.size() == pa->pts.size());
    REQUIRE(glm::distance(again.pts.back().mid, pa->pts.back().mid) < 1e-4f);
    // proven: the next car, standing on the first stretch of it, takes it without a search
    M.prove(77u, pa);
    int join = -1;
    npc::CarPose me{ pa->pts[10].mid + glm::vec2(0.2f, 0.0f), pa->pts[10].yaw };
    REQUIRE(M.proven(77u, me, car, &join) == pa);
    REQUIRE(join >= 8);
    npc::CarGeom bus; bus.hl = 4.3f; bus.wheelbase = 6.0f;
    REQUIRE(M.proven(77u, me, bus) == nullptr);        // (not a way a bus can take for granted)
    REQUIRE(M.proven(77u, npc::CarPose{ glm::vec2(-1.9f, 0.0f), kPi }, car) == nullptr);
}

TEST_CASE("plan: why a vehicle stands, and what it does about it", "[plan][stuck]") {
    npc::StuckIn in;
    in.stood = 2.0f;
    REQUIRE(npc::stuck_decide(in).act == npc::StuckDo::Nothing);
    in.stood = 20.0f; in.waits_by_rule = true; in.ahead = true;
    REQUIRE(npc::stuck_decide(in).act == npc::StuckDo::Wait);                  // a red light
    in.waits_by_rule = false; in.ahead_for_good = true;
    REQUIRE(npc::stuck_decide(in).act == npc::StuckDo::PlanRound);             // a wreck, a hole
    in.ahead_for_good = false; in.ahead_moved = true;
    REQUIRE(npc::stuck_decide(in).act == npc::StuckDo::Wait);                  // a queue that moves
    in.ahead_moved = false; in.stood = 45.0f;
    REQUIRE(npc::stuck_decide(in).act == npc::StuckDo::Wait);                  // a queue that stands, nothing known: patience
    in.closed_ahead = true;
    REQUIRE(npc::stuck_decide(in).act == npc::StuckDo::TurnRound);             // the road is known closed ahead: tens of seconds
    in.closed_ahead = false; in.stood = 130.0f;
    REQUIRE(npc::stuck_decide(in).act == npc::StuckDo::TurnRound);             // a couple of minutes without knowing
    npc::StuckIn w; w.stood = 8.0f; w.guard_s = 5.0f;
    REQUIRE(npc::stuck_decide(w).why == npc::StuckWhy::Wedged);
    REQUIRE(npc::stuck_decide(w).act == npc::StuckDo::BackAndCorrect);
    w.off_path = 3.0f;
    REQUIRE(npc::stuck_decide(w).why == npc::StuckWhy::OffPath);
    w.in_hole = true;
    REQUIRE(npc::stuck_decide(w).why == npc::StuckWhy::InHole);
}

// ---------------------------------------------------------------- PEOPLE FIRST (man_look, the guard)
namespace {
struct Walked { bool done = false, failed = false; float least_gap = 1e9f, fastest_near = 0.0f, t = 0.0f, stood = 0.0f; int strikes = 0; glm::vec2 mid{0.0f}; };
// A car drives the plan in the one space of all vehicles, as the game's systems do: the look along the plan
// (man_look), then the guard. `person(t)`: where somebody on foot is at that time, and how fast he walks.
Walked walk_drive(const std::shared_ptr<const npc::Plan>& P, const npc::CarGeom& car, npc::CarPose start, float seconds,
                  const std::function<void(float, bool, glm::vec2&, glm::vec2&)>& person) {
    const float dt = 0.05f;
    npc::VehicleSpace space; space.set_strikes(true);
    const uint32_t ck = npc::vs_key(npc::VSys::Commute, 1u), pk = npc::vs_key(npc::VSys::Walker, 1u);
    Walked o;
    npc::ManFollow F; F.begin(P);
    glm::vec2 mid = start.p; float yaw = start.yaw, steer = 0.0f, v = 0.0f; bool rev = false, blocked = false;
    for (; o.t < seconds; o.t += dt) {
        glm::vec2 pp, pv; person(o.t, F.on && F.plan && F.plan->pts[size_t(F.i)].rev, pp, pv);
        npc::VBox pb = npc::vs_box(pk, glm::vec3(pp.x, 0.0f, pp.y), 0.0f, 0.3f, 0.3f, 0.0f, npc::kVsPerson); pb.vel = pv;
        space.put(pb);
        npc::VBox me = npc::vs_box(ck, glm::vec3(mid.x, 0.0f, mid.y), yaw, car.hl, car.hw, rev ? -v : v);
        space.put(me);
        const float gap = npc::vs_gap(me, pb);
        o.least_gap = std::min(o.least_gap, gap);
        if (gap < 4.0f) o.fastest_near = std::max(o.fastest_near, v);
        const npc::ManLook lk = npc::man_look(space, me, F, v);
        const npc::ManCmd c = npc::man_step(F, mid, yaw, v, car, blocked, dt);
        if (c.done) { o.done = true; break; }
        if (c.failed) { o.failed = true; break; }
        if (c.reverse != rev) { v = 0.0f; rev = c.reverse; }
        v = std::max(0.0f, v + std::clamp(std::min(c.v, lk.cap) - v, -4.5f * dt, 1.8f * dt));
        if (v < 0.02f) o.stood += dt;
        steer += std::clamp(c.steer - steer, -1.5f * dt, 1.5f * dt);
        const float sv = rev ? -v : v;
        const glm::vec2 m0 = mid; const float y0 = yaw;
        glm::vec2 fw(std::sin(yaw), -std::cos(yaw));
        glm::vec2 rear = mid - fw * (car.wheelbase * 0.5f);
        yaw = wrapa(yaw + sv / car.wheelbase * std::tan(steer) * dt);
        fw = glm::vec2(std::sin(yaw), -std::cos(yaw));
        rear += fw * (sv * dt);
        mid = rear + fw * (car.wheelbase * 0.5f);
        blocked = !space.may_move(npc::vs_box(ck, glm::vec3(mid.x, 0.0f, mid.y), yaw, car.hl, car.hw, sv));
        if (blocked) { mid = m0; yaw = y0; v = 0.0f; }
        std::vector<npc::VehicleSpace::Strike> st; space.take_strikes(st); o.strikes += int(st.size());
    }
    o.mid = mid;
    return o;
}
}  // namespace

TEST_CASE("plan: somebody stands behind a car that backs on its turn - it backs at walking pace and stops short of him", "[plan][people]") {
    npc::CarGeom car;
    npc::PlanGrid G; G.reset(glm::vec2(0.0f, 0.0f), 22.0f);
    G.fill([](glm::vec2 p) { return std::abs(p.x) < 4.6f ? npc::kSurfRoad : npc::kSurfNoGo; });
    G.finish();
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f }; rq.goal = { glm::vec2(-1.9f, 6.0f), kPi };
    const npc::Plan P = npc::plan_now(G, rq);
    REQUIRE(P.ok);
    REQUIRE(P.backed > 1.0f);
    // where its tail is at the end of the first stretch it backs: he stands right there (he came after the plan was made)
    size_t i = 0; while (i < P.pts.size() && !P.pts[i].rev) ++i;
    REQUIRE(i < P.pts.size());
    size_t e = i; while (e + 1 < P.pts.size() && P.pts[e + 1].rev) ++e;
    const glm::vec2 fw(std::sin(P.pts[e].yaw), -std::cos(P.pts[e].yaw));
    const glm::vec2 he = P.pts[e].mid - fw * (car.hl - 0.2f);
    bool came = false;
    const Walked w = walk_drive(std::make_shared<npc::Plan>(P), car, rq.start, 60.0f, [&](float, bool backing, glm::vec2& p, glm::vec2& v) { if (backing) came = true; p = came ? he : glm::vec2(30.0f, 30.0f); v = glm::vec2(0.0f); });      // (he steps there as it begins to back)
    INFO("least gap " << w.least_gap << " m, fastest within 4 m of him " << w.fastest_near << " m/s, strikes " << w.strikes << ", stood " << w.stood << " s");
    REQUIRE(w.strikes == 0);
    REQUIRE(w.least_gap > 0.5f);             // (never at him: it stops well short)
    REQUIRE(w.fastest_near <= 1.45f);        // (walking pace near somebody on foot)
    REQUIRE_FALSE(w.done);                   // (he does not move: it waits - the caller makes a new plan round him)
    // ... and a square painted NOW has him in it with a metre to spare: the new plan keeps clear of him
    {
        npc::VehicleSpace space;
        space.put(npc::vs_box(npc::vs_key(npc::VSys::Walker, 1u), glm::vec3(he.x, 0.0f, he.y), 0.0f, 0.3f, 0.3f, 0.0f, npc::kVsPerson));
        npc::PlanGrid H; H.reset(glm::vec2(0.0f, 0.0f), 22.0f);
        H.fill([](glm::vec2 p) { return std::abs(p.x) < 4.6f ? npc::kSurfRoad : npc::kSurfNoGo; });
        H.block_space(space, npc::vs_key(npc::VSys::Commute, 1u), 0.0f);
        H.finish();
        const npc::Plan Q = npc::plan_now(H, rq);
        // (2026-12-05: he stands right at its tail, so where it begins it is already nearer him than a plan may bring it -
        //  the search now takes moves out of such a start (npc/manoeuvre.cpp start_room_); every pose keeps 0.4 m from him,
        //  or at least never comes nearer than it began)
        const npc::VBox p = npc::vs_box(2, glm::vec3(he.x, 0.0f, he.y), 0.0f, 0.3f, 0.3f);
        const float g0 = npc::vs_gap(npc::vs_box(1, glm::vec3(rq.start.p.x, 0.0f, rq.start.p.y), rq.start.yaw, car.hl, car.hw), p);
        if (Q.ok) for (const npc::PlanPt& q : Q.pts) {
            const npc::VBox b = npc::vs_box(1, glm::vec3(q.mid.x, 0.0f, q.mid.y), q.yaw, car.hl, car.hw);
            REQUIRE(npc::vs_gap(b, p) > std::min(0.4f, g0 - 0.02f));
        }
    }
}

TEST_CASE("plan: somebody walks across a planned way round a hole - the car waits for him, then drives on", "[plan][people]") {
    npc::CarGeom car;
    Scene S; S.discs.push_back({ glm::vec2(1.9f, -25.0f), 4.5f });
    npc::PlanGrid G; G.reset(glm::vec2(1.9f, -25.0f), 34.0f);
    G.fill([](glm::vec2 p) { return std::abs(p.x) < 3.8f ? npc::kSurfRoad : std::abs(p.x) < 5.5f ? npc::kSurfVerge : std::abs(p.x) < 16.0f ? npc::kSurfGrass : npc::kSurfNoGo; });
    S.paint(G); G.finish();
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f }; rq.goal = { glm::vec2(1.9f, -50.0f), 0.0f };
    const npc::Plan P = npc::plan_now(G, rq);
    REQUIRE(P.ok);
    // where the way is furthest over: he walks across it there, out from the far verge and back, as the car comes
    glm::vec2 far_pt = P.pts[0].mid; float t_there = 0.0f;
    for (const npc::PlanPt& q : P.pts) if (q.mid.x < far_pt.x) { far_pt = q.mid; t_there = q.s / 3.5f; }
    const float t0 = std::max(t_there - 4.0f, 0.5f);
    auto person = [&](float t, bool, glm::vec2& p, glm::vec2& v) {
        const float x0 = far_pt.x - 6.0f, x1 = far_pt.x + 1.0f, span = x1 - x0, T = span / 1.4f;
        const float u = t - t0;
        if (u < 0.0f) { p = glm::vec2(x0, far_pt.y); v = glm::vec2(0.0f); }
        else if (u < T) { p = glm::vec2(x0 + 1.4f * u, far_pt.y); v = glm::vec2(1.4f, 0.0f); }
        else if (u < T + 3.0f) { p = glm::vec2(x1, far_pt.y); v = glm::vec2(0.0f); }               // (he stands in the way three seconds)
        else if (u < 2.0f * T + 3.0f) { p = glm::vec2(x1 - 1.4f * (u - T - 3.0f), far_pt.y); v = glm::vec2(-1.4f, 0.0f); }
        else { p = glm::vec2(x0, far_pt.y); v = glm::vec2(0.0f); }
    };
    const Walked w = walk_drive(std::make_shared<npc::Plan>(P), car, rq.start, 120.0f, person);
    INFO("least gap " << w.least_gap << " m, fastest within 4 m of him " << w.fastest_near << " m/s, strikes " << w.strikes << ", stood " << w.stood << " s, " << w.t << " s in all");
    REQUIRE(w.strikes == 0);
    REQUIRE(w.least_gap > 0.5f);
    REQUIRE(w.fastest_near <= 1.45f);
    REQUIRE(w.stood > 1.0f);                 // (it did wait for him)
    REQUIRE(w.done);                         // ... and went on when he was out of its way
    REQUIRE(glm::distance(w.mid, rq.goal.p) < 1.0f);
}

TEST_CASE("people first for a vehicle that only drives: slow by somebody at the roadside, stopped for one who steps out, at a walk past one who stands", "[plan][people][drive]") {
    npc::VehicleSpace space;
    const uint32_t ck = npc::vs_key(npc::VSys::Traffic, 1u), pk = npc::vs_key(npc::VSys::People, 5u);
    const glm::vec2 f(0.0f, 1.0f);
    auto car_at = [&](float z, float v) { return npc::vs_box(ck, glm::vec3(0.0f, 0.0f, z), std::atan2(f.x, -f.y), 2.3f, 0.95f, v); };
    auto person = [&](glm::vec2 p, glm::vec2 v) { npc::VBox b = npc::vs_box(pk, glm::vec3(p.x, 0.0f, p.y), 0.0f, 0.3f, 0.3f, 0.0f, npc::kVsPerson); b.vel = v; space.put(b); };
    // nobody: no cap
    REQUIRE(npc::people_cap(space, car_at(0.0f, 20.0f), f, 20.0f) > 1e8f);
    // somebody stands on the verge 3 m from its line, 40 m on: it lifts off, and passes him slower than it came
    person(glm::vec2(3.0f, 40.0f), glm::vec2(0.0f));
    const float far_cap = npc::people_cap(space, car_at(0.0f, 20.0f), f, 20.0f);
    REQUIRE(far_cap < 20.0f);
    REQUIRE(far_cap > 5.0f);
    REQUIRE(npc::people_cap(space, car_at(36.0f, 8.0f), f, 8.0f) < 10.5f);
    // behind it: nothing
    REQUIRE(npc::people_cap(space, car_at(60.0f, 8.0f), f, 8.0f) > 1e8f);
    // he stands at its flank: a walk
    person(glm::vec2(1.3f, 44.0f), glm::vec2(0.0f));
    REQUIRE(npc::people_cap(space, car_at(40.0f, 3.0f), f, 3.0f) <= 1.2f);
    // one walks onto the strip from the verge, 75 m ahead of a car at 20 m/s: driven with the cap and normal braking
    // (3.5 m/s2) it is stopped before him, and drives on when he is over
    float z = 0.0f, v = 20.0f, nearest = 1e9f; glm::vec2 pp(3.9f, 75.0f); const glm::vec2 pv(-0.5f, 0.0f);
    bool stopped = false, went_on = false;
    for (float t = 0.0f; t < 60.0f; t += 0.05f) {
        pp += pv * 0.05f;
        person(pp, pv);
        const float cap = npc::people_cap(space, car_at(z, v), f, v);
        v = cap < v ? std::max(cap, v - 3.5f * 0.05f) : std::min(20.0f, v + 1.5f * 0.05f);
        z += v * 0.05f;
        if (std::abs(pp.x) < 1.6f) nearest = std::min(nearest, pp.y - (z + 2.3f));
        if (v < 0.05f && std::abs(pp.x) < 3.0f) stopped = true;
        if (stopped && z > 90.0f) went_on = true;
    }
    INFO("nearest its nose came to him while he was on its strip: " << nearest << " m");
    REQUIRE(nearest > 2.0f);
    REQUIRE(stopped);
    REQUIRE(went_on);
}

TEST_CASE("closed lanes are one list for every system, by place and by the way the lane runs; a way round somebody drove is known for a minute", "[plan][closed]") {
    npc::VehicleSpace space;
    space.close_lane(glm::vec2(10.0f, 10.0f), glm::vec2(1.0f, 0.0f), 1);
    space.close_lane(glm::vec2(11.0f, 10.0f), glm::vec2(1.0f, 0.0f), 1);      // (the same place: once)
    REQUIRE(space.closures().size() == 1);
    REQUIRE(space.closed_at(glm::vec2(12.0f, 11.0f), glm::vec2(1.0f, 0.0f)));
    REQUIRE_FALSE(space.closed_at(glm::vec2(12.0f, 11.0f), glm::vec2(-1.0f, 0.0f)));      // (the other direction's lane is open)
    REQUIRE_FALSE(space.closed_at(glm::vec2(40.0f, 11.0f), glm::vec2(1.0f, 0.0f)));
    space.open_lane(glm::vec2(10.0f, 10.0f), glm::vec2(1.0f, 0.0f), 2);       // (not its own: stays)
    REQUIRE(space.closures().size() == 1);
    space.open_lane(glm::vec2(10.0f, 10.0f), glm::vec2(1.0f, 0.0f), 1);
    REQUIRE(space.closures().empty());
    npc::Manoeuvre m;
    REQUIRE(m.since_round(glm::vec2(0.0f), 50.0f) > 100000);
    m.note_round(glm::vec2(5.0f, 5.0f));
    for (int i = 0; i < 10; ++i) m.tick();
    REQUIRE(m.since_round(glm::vec2(0.0f), 50.0f) == 10);
    REQUIRE(m.since_round(glm::vec2(500.0f, 0.0f), 50.0f) > 100000);
}

TEST_CASE("the passage at a blockage: one direction at a time, the other waits until the last one is out, turns change when both wait", "[plan][passage]") {
    npc::TcPassages ps;
    const glm::vec2 hole(100.0f, 50.0f), north(0.0f, -1.0f), south(0.0f, 1.0f);
    // the first to ask has it; one from the other side is refused while the first is in
    REQUIRE(ps.ask(hole, south, 1u));
    REQUIRE_FALSE(ps.ask(hole + glm::vec2(2.0f, 3.0f), north, 101u));       // (the same place, told a little differently)
    REQUIRE(ps.places() == 1);
    // it drives: its place is kept as long as it holds; the other side keeps asking, and keeps being refused
    for (int i = 0; i < 100; ++i) { ps.hold(1u); ps.tick(0.1f); if (i % 5 == 0) REQUIRE_FALSE(ps.ask(hole, north, 101u)); }
    REQUIRE(ps.inside(hole) == 1);
    // more of the first direction go in behind it - five in a turn, then nobody new while the other side waits
    int let_in = 1;
    for (uint32_t k = 2; k <= 9; ++k) { ps.ask(hole, north, 101u); if (ps.ask(hole, south, k)) { ++let_in; ps.hold(k); } }
    REQUIRE(let_in == npc::TcPassages::kRun);
    // nobody from the other side yet: those inside are still driving
    for (int i = 0; i < 30; ++i) { for (uint32_t k = 1; k <= 9; ++k) ps.hold(k); ps.tick(0.1f); REQUIRE_FALSE(ps.ask(hole, north, 101u)); }
    // they are out (no hold any more): after a moment the other direction has the passage, and the first waits
    bool turned = false;
    for (int i = 0; i < 60 && !turned; ++i) { ps.tick(0.1f); ps.ask(hole, south, 10u); turned = ps.ask(hole, north, 101u); }
    REQUIRE(turned);
    REQUIRE_FALSE(ps.ask(hole, south, 10u));
    // one that was let in but whose way was never found does not hold the passage for good
    for (int i = 0; i < 160; ++i) { ps.tick(0.1f); ps.ask(hole, south, 10u); }
    REQUIRE(ps.ask(hole, south, 10u));
    // one that found no way gives the turn up at once
    REQUIRE_FALSE(ps.ask(hole, north, 101u));
    ps.yield(10u);
    bool back = false;
    for (int i = 0; i < 10 && !back; ++i) { ps.tick(0.1f); back = ps.ask(hole, north, 101u); }
    REQUIRE(back);
    // nobody waits on the other side: the direction keeps it, as many as come
    npc::TcPassages one;
    for (uint32_t k = 1; k <= 20; ++k) { REQUIRE(one.ask(hole, south, k)); for (int i = 0; i < 40; ++i) { one.hold(k); one.tick(0.1f); } for (int i = 0; i < 40; ++i) one.tick(0.1f); }
    // forgotten when nobody has asked for two minutes
    for (int i = 0; i < 1300; ++i) one.tick(0.1f);
    REQUIRE(one.places() == 0);
}

TEST_CASE("the passage: a thing in one lane only holds nobody; one over both lanes does", "[plan][passage]") {
    REQUIRE_FALSE(npc::tc_both(1.9f, 2.2f));     // a hole in my lane, 0.3 m over the line
    REQUIRE_FALSE(npc::tc_both(-1.9f, 2.2f));    // ... seen from the other side
    REQUIRE(npc::tc_both(0.0f, 2.3f));           // a crater on the centre line
    REQUIRE(npc::tc_both(1.0f, 5.0f));           // the whole road
    npc::TcPassages ps;
    const glm::vec2 hole(0.0f), a(0.0f, 1.0f), b(0.0f, -1.0f);
    REQUIRE(ps.ask(hole, a, 1u, false));
    REQUIRE(ps.ask(hole, b, 2u, false));         // both go: no contraflow
    REQUIRE(ps.ask(hole, a, 3u, true));          // somebody finds it takes both lanes: from now on it is one
    ps.hold(3u);
    REQUIRE_FALSE(ps.ask(hole, b, 2u, false));
}

// ---------------------------------------------------------------- 2026-12-04: no needless stop-and-back-up
namespace {
// The crater as the game's log drew it (build/trshot/ai_d1.log, VIBE_DUMP_PLAN): it takes the road from the left to
// 2.6 m right of the car's line; the first free pose on the car's line beyond it is 4 m past its edge.
std::shared_ptr<npc::PlanGrid> crater_square(Scene& S) {
    S.boxes.push_back({ glm::vec2(-0.7f, -18.8f), 0.0f, 5.2f, 5.2f });
    auto G = std::make_shared<npc::PlanGrid>();
    G->reset(glm::vec2(1.9f, -20.0f), 36.0f);
    G->fill([](glm::vec2 p) { return std::abs(p.x) < 5.6f ? npc::kSurfRoad : std::abs(p.x) < 7.2f ? npc::kSurfVerge : std::abs(p.x) < 10.4f ? npc::kSurfGrass : npc::kSurfNoGo; });
    S.paint(*G); G->cost_disc(glm::vec2(-0.7f, -18.8f), 6.9f, npc::kSurfRough); G->finish();
    return G;
}
}  // namespace

TEST_CASE("plan: the way round a hole comes back onto its line where the car's circle lets it - no stop and step backward behind the hole", "[plan][smooth]") {
    npc::CarGeom car;
    Scene S; const auto G = crater_square(S);
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f }; rq.goal = { glm::vec2(1.9f, -28.0f), 0.0f }; rq.max_nodes = 16000;
    // THE CAUSE, as it was: ONE goal, the first free pose behind the hole. The car cannot swing back onto its line in
    // the four metres it has: the search finds a way only with a step backward (or none in its budget).
    const npc::Plan one = npc::plan_now(*G, rq);
    INFO("one goal: ok " << one.ok << ", cusps " << one.cusps << ", backed " << one.backed << " m, " << one.expanded << " nodes");
    REQUIRE((!one.ok || one.cusps >= 1));
    // ... with the poses further along its line offered too, it drives round in one sweep
    rq.alt[0] = { glm::vec2(1.9f, -32.0f), 0.0f }; rq.alt[1] = { glm::vec2(1.9f, -37.0f), 0.0f }; rq.alt[2] = { glm::vec2(1.9f, -43.0f), 0.0f }; rq.n_alt = 3;
    const npc::Plan P = npc::plan_now(*G, rq);
    INFO("with further goals: cusps " << P.cusps << ", ends at goal " << P.goal_i << ", " << P.length << " m, " << P.expanded << " nodes, " << P.ms << " ms");
    check_plan(P, car, S, G.get());
    REQUIRE(P.cusps == 0);
    REQUIRE(P.backed == 0.0f);
    REQUIRE(P.goal_i >= 1);
    REQUIRE(glm::distance(P.pts.back().mid, P.goal.p) < 0.4f);      // (goal: the pose it really ends at)
    REQUIRE(P.expanded < 6000);
    const Drive d = drive(std::make_shared<npc::Plan>(P), car, S, rq.start);
    REQUIRE(d.done);
    REQUIRE_FALSE(d.touched);
    REQUIRE(d.gear_changes == 0);
    // a goal that CAN be reached in one sweep is still the one it ends at
    npc::PlanRequest far = rq; far.goal = { glm::vec2(1.9f, -45.0f), 0.0f }; far.alt[0] = { glm::vec2(1.9f, -49.0f), 0.0f }; far.n_alt = 1;
    const npc::Plan Q = npc::plan_now(*G, far);
    REQUIRE(Q.ok);
    REQUIRE(Q.goal_i == 0);
    REQUIRE(Q.cusps == 0);
}

TEST_CASE("re-assessment: a plan made with a step backward is left for the direct way as soon as there is one", "[plan][smooth][reassess]") {
    npc::CarGeom car;
    // a wreck a metre before its nose, a wall along the right: the plan backs up first (as the test above)
    Scene S;
    S.boxes.push_back({ glm::vec2(1.9f, -5.6f), 0.0f, 2.3f, 1.0f });
    S.boxes.push_back({ glm::vec2(8.0f, -4.0f), 0.0f, 12.0f, 2.0f });
    auto surf = [](glm::vec2 p) { return std::abs(p.x) < 3.8f ? npc::kSurfRoad : npc::kSurfGrass; };
    auto G = std::make_shared<npc::PlanGrid>(); G->reset(glm::vec2(1.9f, -10.0f), 26.0f); G->fill(surf); S.paint(*G); G->finish();
    npc::Manoeuvre M;
    npc::PlanRequest rq; rq.car = car; rq.start = { glm::vec2(1.9f, 0.0f), 0.0f }; rq.goal = { glm::vec2(1.9f, -22.0f), 0.0f };
    const int t = M.ask(G, rq);
    std::shared_ptr<const npc::Plan> pl;
    for (int i = 0; i < 200 && M.poll(t, pl) == npc::Manoeuvre::St::Wait; ++i) M.tick();
    REQUIRE(pl);
    REQUIRE(pl->grid == G);                // (a plan of the planner's knows its square)
    REQUIRE(pl->cusps >= 1);
    npc::ManFollow F; F.begin(pl);
    REQUIRE(npc::man_cusp_ahead(F));
    int looks = 0;
    auto clear = [&](const npc::Plan&) { ++looks; return true; };
    // the wreck still stands: no direct way on the plan's square - the plan stays
    REQUIRE_FALSE(npc::man_reassess(F, rq.start.p, rq.start.yaw, 0.0f, clear));
    REQUIRE(F.plan == pl);
    REQUIRE(looks == 0);
    // the wreck is gone (a fresh square): the direct way, forward only, to the same end
    Scene S2; S2.boxes.push_back(S.boxes[1]);
    auto G2 = std::make_shared<npc::PlanGrid>(); G2->reset(glm::vec2(1.9f, -10.0f), 26.0f); G2->fill(surf); S2.paint(*G2); G2->finish();
    // (... but not when the caller's look finds somebody on it)
    REQUIRE_FALSE(npc::man_reassess(F, rq.start.p, rq.start.yaw, 0.0f, [](const npc::Plan&) { return false; }, G2));
    REQUIRE(F.plan == pl);
    // (... nor while it rolls backward: it stops first)
    REQUIRE_FALSE(npc::man_reassess(F, rq.start.p, rq.start.yaw, 1.0f, clear, G2));
    REQUIRE(npc::man_reassess(F, rq.start.p, rq.start.yaw, 0.0f, clear, G2));
    REQUIRE(looks == 1);
    REQUIRE(F.plan != pl);
    REQUIRE(F.on);
    REQUIRE_FALSE(npc::man_cusp_ahead(F));
    REQUIRE(F.plan->cusps == 0);
    REQUIRE(glm::distance(F.plan->pts.back().mid, pl->pts.back().mid) < 0.3f);
    check_plan(*F.plan, car, S2, G2.get());
    const Drive d = drive(F.plan, car, S2, rq.start);
    REQUIRE(d.done);
    REQUIRE_FALSE(d.touched);
    REQUIRE(d.gear_changes == 0);
    // a plan without a move backward is never changed
    npc::ManFollow F2; F2.begin(F.plan);
    REQUIRE_FALSE(npc::man_reassess(F2, rq.start.p, rq.start.yaw, 0.0f, clear, G2));
}
