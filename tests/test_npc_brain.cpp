// THE BRAIN (npc/brain.h): the level of simulation of every NPC agent - the level chosen, hysteresis, who is
// due when, the budget, promotion, determinism. And the cost meter's exclusive times (npc/cost.h).
// The NPC world under it (levels in a living world, a far queue kept, what is shown never jumps): test_npc.cpp
// "[brain]".
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "npc/brain.h"
#include "npc/cost.h"
#include "npc/road_table.h"

#include <cmath>
#include <vector>

using namespace vibe;
using npc::Brain;
using npc::Lod;

namespace {
// One step with every slot placed where `pos` says (x along +x from the player at the origin, who looks along +x).
void step(Brain& b, const std::vector<float>& x, Lod floor = Lod::Far, Lod ceil = Lod::Full) {
    for (int i = 0; i < b.size(); ++i) b.place(i, glm::vec3(x[size_t(i)], 0.0f, 0.0f), floor, ceil);
    b.begin_step();
}
void eye(Brain& b, glm::vec3 at = glm::vec3(0.0f), glm::vec2 look = glm::vec2(1.0f, 0.0f)) { b.set_eyes({ at }, { look }); }
// Steps until the slot's level has settled (a level changes only when the agent is due).
Lod settle(Brain& b, const std::vector<float>& x, int slot, Lod floor = Lod::Far, Lod ceil = Lod::Full) {
    for (int i = 0; i < 25; ++i) step(b, x, floor, ceil);
    return b.level(slot);
}
}  // namespace

TEST_CASE("brain: the level follows the distance to the nearest player", "[npc][brain]") {
    Brain b; eye(b);
    const int car = b.add(Brain::Kind::Car), man = b.add(Brain::Kind::Person);
    const Brain::Rule rc = b.config().rule[1], rp = b.config().rule[0];
    REQUIRE(settle(b, { 50.0f, 50.0f }, car) == Lod::Full);
    REQUIRE(b.level(man) == Lod::Full);
    REQUIRE(settle(b, { rc.full_out + 20.0f, rp.full_out + 20.0f }, car) == Lod::Medium);
    REQUIRE(b.level(man) == Lod::Medium);
    REQUIRE(settle(b, { rc.far_in + 50.0f, rp.far_in + 50.0f }, car) == Lod::Far);
    REQUIRE(b.level(man) == Lod::Far);
    // (a person is FAR long before a car is)
    REQUIRE(settle(b, { 300.0f, 300.0f }, car) == Lod::Medium);
    REQUIRE(b.level(man) == Lod::Far);
}

TEST_CASE("brain: nobody told where the players are, or switched off - everybody in full detail, every step", "[npc][brain]") {
    Brain b;
    const int a = b.add(Brain::Kind::Car);
    for (int i = 0; i < 30; ++i) { step(b, { 5000.0f }); REQUIRE(b.level(a) == Lod::Full); REQUIRE(b.due(a)); REQUIRE(b.dt(a) == Catch::Approx(0.1f)); }
    eye(b); b.set_on(false);
    for (int i = 0; i < 30; ++i) { step(b, { 5000.0f }); REQUIRE(b.level(a) == Lod::Full); REQUIRE(b.due(a)); }
    b.set_on(true);
    REQUIRE(settle(b, { 5000.0f }, a) == Lod::Far);
}

TEST_CASE("brain: hysteresis - an agent at a radius does not change level back and forth", "[npc][brain]") {
    Brain b; eye(b);
    const int a = b.add(Brain::Kind::Car);
    const Brain::Rule r = b.config().rule[1];
    // (between the two radii the level is whatever it was)
    const float mid = 0.5f * (r.full_in + r.full_out);
    REQUIRE(settle(b, { 10.0f }, a) == Lod::Full);
    REQUIRE(settle(b, { mid }, a) == Lod::Full);
    REQUIRE(settle(b, { r.full_out + 5.0f }, a) == Lod::Medium);
    REQUIRE(settle(b, { mid }, a) == Lod::Medium);
    REQUIRE(settle(b, { r.full_in - 5.0f }, a) == Lod::Full);
    // (wobbling 3 m either side of one radius: no change at all)
    int changes = 0; Lod was = b.level(a);
    for (int i = 0; i < 400; ++i) {
        step(b, { r.full_in + ((i / 7) % 2 ? 3.0f : -3.0f) });
        if (b.level(a) != was) { ++changes; was = b.level(a); }
    }
    REQUIRE(changes == 0);
    const float fmid = 0.5f * (r.far_in + r.far_out);
    REQUIRE(settle(b, { r.far_in + 5.0f }, a) == Lod::Far);
    REQUIRE(settle(b, { fmid }, a) == Lod::Far);
    REQUIRE(settle(b, { r.far_out - 5.0f }, a) == Lod::Medium);
    REQUIRE(settle(b, { fmid }, a) == Lod::Medium);
}

TEST_CASE("brain: behind a player's back counts as further off, right beside him never; the nearest of all players counts", "[npc][brain]") {
    Brain b;
    const int a = b.add(Brain::Kind::Car);
    const Brain::Rule r = b.config().rule[1];
    const float d = r.full_in - 30.0f;                      // FULL when looked at ...
    eye(b, glm::vec3(0.0f), glm::vec2(1.0f, 0.0f));
    REQUIRE(settle(b, { d }, a) == Lod::Full);
    eye(b, glm::vec3(0.0f), glm::vec2(-1.0f, 0.0f));         // ... the same place behind him: not
    REQUIRE(d * b.config().behind > r.full_out);
    REQUIRE(settle(b, { d }, a) == Lod::Medium);
    REQUIRE(settle(b, { 20.0f }, a) == Lod::Full);           // (right behind him: FULL - he can turn round)
    REQUIRE(b.dist(a) == Catch::Approx(20.0f));
    // a second player far off who looks at it from near: his distance counts
    REQUIRE(settle(b, { 3000.0f }, a) == Lod::Far);
    b.set_eyes({ glm::vec3(0.0f), glm::vec3(2950.0f, 0.0f, 0.0f) }, { glm::vec2(1.0f, 0.0f), glm::vec2(1.0f, 0.0f) });
    REQUIRE(settle(b, { 3000.0f }, a) == Lod::Full);
    REQUIRE(b.dist(a) == Catch::Approx(50.0f));
    // seen / watched: one rule for every system
    eye(b, glm::vec3(0.0f), glm::vec2(1.0f, 0.0f));
    REQUIRE(b.seen(glm::vec3(100.0f, 0.0f, 0.0f), 160.0f));
    REQUIRE_FALSE(b.seen(glm::vec3(-100.0f, 0.0f, 0.0f), 160.0f));       // behind his back
    REQUIRE(b.seen(glm::vec3(-10.0f, 0.0f, 0.0f), 160.0f));              // right beside him
    REQUIRE_FALSE(b.seen(glm::vec3(200.0f, 0.0f, 0.0f), 160.0f));
    REQUIRE(b.watched(glm::vec3(-100.0f, 0.0f, 0.0f), 160.0f));
}

TEST_CASE("brain: what the agent's state allows holds the level - a manoeuvre is FULL anywhere, a parked car FAR beside a player", "[npc][brain]") {
    Brain b; eye(b);
    const int a = b.add(Brain::Kind::Car);
    REQUIRE(settle(b, { 4000.0f }, a, Lod::Full) == Lod::Full);
    REQUIRE(b.counts().full_unseen == 1);                    // (FULL where no player would make it so: counted)
    REQUIRE(settle(b, { 4000.0f }, a, Lod::Medium) == Lod::Medium);
    REQUIRE(b.counts().full_unseen == 0);
    REQUIRE(settle(b, { 4000.0f }, a, Lod::Far) == Lod::Far);
    REQUIRE(settle(b, { 5.0f }, a, Lod::Far, Lod::Far) == Lod::Far);
    REQUIRE(settle(b, { 5.0f }, a, Lod::Far, Lod::Medium) == Lod::Medium);
    REQUIRE(settle(b, { 5.0f }, a, Lod::Full, Lod::Far) == Lod::Full);    // (a demand beats what it is worth)
}

TEST_CASE("brain: who is due when - FULL every step, MEDIUM and FAR at their intervals, spread over the steps, no time lost", "[npc][brain]") {
    Brain b; eye(b);
    const Brain::Rule r = b.config().rule[1];
    const int kN = 60;
    std::vector<float> x;
    for (int i = 0; i < kN; ++i) { b.add(Brain::Kind::Car); x.push_back(i < 20 ? 20.0f : i < 40 ? r.full_out + 40.0f : r.far_in + 100.0f); }
    for (int i = 0; i < 40; ++i) step(b, x);                 // (settled)
    REQUIRE(b.counts().level[0] == 20); REQUIRE(b.counts().level[1] == 20); REQUIRE(b.counts().level[2] == 20);
    std::vector<float> t(size_t(kN), 0.0f);
    std::vector<int> n(size_t(kN), 0);
    int most_far = 0, most_med = 0;
    const int kSteps = 200;
    for (int s = 0; s < kSteps; ++s) {
        step(b, x);
        int far_now = 0, med_now = 0;
        for (int i = 0; i < kN; ++i) {
            if (!b.due(i)) continue;
            t[size_t(i)] += b.dt(i); ++n[size_t(i)];
            if (b.level(i) == Lod::Far) ++far_now;
            if (b.level(i) == Lod::Medium) ++med_now;
        }
        most_far = std::max(most_far, far_now); most_med = std::max(most_med, med_now);
        REQUIRE(b.counts().due[0] == 20);
    }
    for (int i = 0; i < kN; ++i) {
        const int every = i < 20 ? 1 : i < 40 ? b.config().medium_every : b.config().far_every;
        REQUIRE(n[size_t(i)] == kSteps / every);                              // its interval, exactly
        REQUIRE(t[size_t(i)] == Catch::Approx(float(kSteps) * 0.1f).margin(1e-3));      // all of the time, whatever the level
    }
    // (spread: no step has all of a level's agents - at most about a share of them)
    REQUIRE(most_far <= 8);            // 20 over 10 steps: 2 a step if perfectly even
    REQUIRE(most_med <= 17);           // 20 over 2 steps
}

TEST_CASE("brain: the budget - no more of a level in one step than allowed, nobody starves, no time is lost", "[npc][brain]") {
    Brain b; eye(b);
    b.config().far_budget = 3; b.config().medium_budget = 5;
    const Brain::Rule r = b.config().rule[1];
    const int kN = 80;
    std::vector<float> x;
    for (int i = 0; i < kN; ++i) { b.add(Brain::Kind::Car); x.push_back(i < 40 ? r.full_out + 40.0f : r.far_in + 100.0f); }
    for (int i = 0; i < 60; ++i) step(b, x);
    std::vector<float> t(size_t(kN), 0.0f);
    std::vector<int> n(size_t(kN), 0), longest(size_t(kN), 0), wait(size_t(kN), 0), first(size_t(kN), -1);
    int deferred = 0;
    const int kSteps = 600;
    for (int s = 0; s < kSteps; ++s) {
        step(b, x);
        REQUIRE(b.counts().due[1] <= 5);
        REQUIRE(b.counts().due[2] <= 3);
        deferred += b.counts().deferred;
        for (int i = 0; i < kN; ++i) {
            ++wait[size_t(i)];
            if (!b.due(i)) continue;
            longest[size_t(i)] = std::max(longest[size_t(i)], wait[size_t(i)]); wait[size_t(i)] = 0;
            ++n[size_t(i)];
            if (first[size_t(i)] < 0) first[size_t(i)] = s; else t[size_t(i)] += b.dt(i);      // (the time from its first step in the window on)
        }
    }
    REQUIRE(deferred > 0);                                   // (40 MEDIUM want 20 a step, 5 are allowed: the budget bites)
    for (int i = 0; i < kN; ++i) {
        REQUIRE(n[size_t(i)] >= kSteps / 30);                // everybody gets his turn: 40 agents, 3 or 5 a step
        REQUIRE(longest[size_t(i)] <= 30);
        REQUIRE(t[size_t(i)] + float(wait[size_t(i)]) * 0.1f == Catch::Approx(float(kSteps - 1 - first[size_t(i)]) * 0.1f).margin(1e-2));
    }
}

TEST_CASE("brain: promotion - at the end of the agent's own interval, at once when its state demands it or a player is suddenly close", "[npc][brain]") {
    Brain b; eye(b);
    const int a = b.add(Brain::Kind::Car);
    const Brain::Rule r = b.config().rule[1];
    REQUIRE(settle(b, { r.far_in + 200.0f }, a) == Lod::Far);
    // a player comes within the MEDIUM radius: the level changes at its next own step, not before
    while (!b.due(a)) step(b, { r.far_in + 200.0f });
    step(b, { r.far_out - 20.0f });
    int waited = 1;
    while (b.level(a) == Lod::Far) { REQUIRE_FALSE(b.due(a)); step(b, { r.far_out - 20.0f }); ++waited; REQUIRE(waited <= b.config().far_every); }
    REQUIRE(b.level(a) == Lod::Medium);
    REQUIRE(b.due(a));                                       // (the step it changes at is a step of its own)
    REQUIRE(b.dt(a) == Catch::Approx(0.1f * float(b.config().far_every)));       // ... with the whole stretch behind it
    // its state demands FULL (struck, a manoeuvre): at once, with the time since its last step
    REQUIRE(settle(b, { r.far_in + 200.0f }, a) == Lod::Far);
    while (!b.due(a)) step(b, { r.far_in + 200.0f });
    step(b, { r.far_in + 200.0f });
    REQUIRE_FALSE(b.due(a));
    step(b, { r.far_in + 200.0f }, Lod::Full);
    REQUIRE(b.due(a)); REQUIRE(b.level(a) == Lod::Full);
    REQUIRE(b.dt(a) == Catch::Approx(0.2f));
    // a player appears right beside it: at once too
    REQUIRE(settle(b, { r.far_in + 200.0f }, a) == Lod::Far);
    while (!b.due(a)) step(b, { r.far_in + 200.0f });
    step(b, { 25.0f });
    REQUIRE(b.due(a)); REQUIRE(b.level(a) == Lod::Full);
}

TEST_CASE("brain: a site sleeps when the last player is far from its edge and wakes when one comes near", "[npc][brain]") {
    Brain b;
    const int s = b.add(Brain::Kind::Site);
    const Brain::Rule r = b.config().rule[2];
    auto at = [&](float d) { b.place(s, glm::vec3(d + 40.0f, 0.0f, 0.0f), Lod::Far, Lod::Full, 40.0f); b.begin_step(); return b.awake(s); };
    REQUIRE_FALSE(at(100.0f));                               // (nobody told where the players are: asleep)
    eye(b);
    REQUIRE(at(r.sleep_out - 10.0f));
    REQUIRE(at(0.5f * (r.sleep_in + r.sleep_out)));          // between the radii: as it was
    REQUIRE_FALSE(at(r.sleep_in + 10.0f));
    REQUIRE_FALSE(at(0.5f * (r.sleep_in + r.sleep_out)));
    REQUIRE(at(r.sleep_out - 10.0f));
    b.set_on(false);                                         // (the switch is for people and cars: sites sleep as before)
    REQUIRE_FALSE(at(r.sleep_in + 10.0f));
}

TEST_CASE("brain: the same players and places give the same levels and the same steps", "[npc][brain]") {
    auto run = [](std::vector<int>& out) {
        Brain b;
        std::vector<float> x;
        for (int i = 0; i < 150; ++i) { b.add(i % 3 ? Brain::Kind::Car : Brain::Kind::Person); x.push_back(float(i) * 9.0f); }
        for (int s = 0; s < 500; ++s) {
            b.set_eyes({ glm::vec3(float(s) * 2.5f, 0.0f, 0.0f), glm::vec3(900.0f, 0.0f, 50.0f) }, { glm::vec2(1.0f, 0.0f), glm::vec2(0.0f) });
            for (int i = 0; i < b.size(); ++i) b.place(i, glm::vec3(x[size_t(i)] + 0.01f * float(s), 0.0f, 0.0f), (i + s / 50) % 11 == 0 ? Lod::Full : Lod::Far);
            b.begin_step();
            for (int i = 0; i < b.size(); ++i) out.push_back(int(b.level(i)) * 4 + (b.due(i) ? int(b.dt(i) * 10.0f + 0.5f) * 16 + 1 : 0));
        }
    };
    std::vector<int> a, c;
    run(a); run(c);
    REQUIRE(a == c);
}

TEST_CASE("npc cost: a system's time is its own - a scope inside another takes its time out of the outer one", "[npc][brain][npc_cost]") {
    namespace cost = npc::cost;
    cost::enable(true);
    std::string line;
    while (!cost::end_frame(line, 1)) {}                     // (a window of its own)
    volatile double sink = 0.0;
    {
        cost::Scope outer(cost::Commuters);
        for (int i = 0; i < 20000; ++i) sink = sink + std::sqrt(double(i));
        {
            cost::Scope inner(cost::Planner);
            for (int i = 0; i < 400000; ++i) sink = sink + std::sqrt(double(i));
        }
    }
    cost::note_step();
    REQUIRE(cost::end_frame(line, 1));
    const cost::Window& w = cost::last();
    REQUIRE(w.frames == 1); REQUIRE(w.step_frames == 1);
    REQUIRE(w.sys_mean_us[cost::Planner] > 0.0);
    REQUIRE(w.sys_mean_us[cost::Planner] > 3.0 * w.sys_mean_us[cost::Commuters]);      // (20 times the work inside)
    REQUIRE(w.mean_us == Catch::Approx(w.sys_mean_us[cost::Planner] + w.sys_mean_us[cost::Commuters]).epsilon(1e-6));
    REQUIRE(line.find("[npc-cost]") == 0);
    REQUIRE(line.find("planner") != std::string::npos);
    cost::enable(false);
    REQUIRE_FALSE(cost::end_frame(line, 1));
}

TEST_CASE("npc road table: the table gives the road's own places and directions, asks the function no more, keeps a seam", "[npc][brain][road_table]") {
    long calls = 0;
    npc::Road ring;
    ring.length = 2000.0f;
    ring.at = [&calls](float s, glm::vec3& pos, glm::vec2& dir) {
        ++calls;
        const float R = 2000.0f / 6.2831853f, a = s / R;
        pos = glm::vec3(R - R * std::cos(a), 3.0f + 0.01f * s, R * std::sin(a));
        dir = glm::vec2(std::sin(a), std::cos(a));
        return true;
    };
    const npc::Road tab = npc::road_table(ring);
    REQUIRE(tab.length == ring.length);
    const long built = calls;
    REQUIRE(built <= 2002);
    float worst_p = 0.0f, worst_d = 0.0f;
    for (float s = -30.0f; s < 2030.0f; s += 0.37f) {
        glm::vec3 p; glm::vec2 d;
        REQUIRE(tab.at(s, p, d));
        const float sw = s < 0.0f ? s + 2000.0f : s >= 2000.0f ? s - 2000.0f : s;
        const float R = 2000.0f / 6.2831853f, a = sw / R;
        const glm::vec3 q(R - R * std::cos(a), 3.0f + 0.01f * sw, R * std::sin(a));
        // (the height runs up along this ring and falls back at its seam: the last metre is not compared)
        if (sw < 1999.0f) worst_p = std::max(worst_p, glm::distance(p, q));
        worst_d = std::max(worst_d, glm::distance(d, glm::vec2(std::sin(a), std::cos(a))));
        REQUIRE(std::abs(glm::length(d) - 1.0f) < 1e-4f);
    }
    REQUIRE(calls == built);                                 // (the function is not asked again)
    REQUIRE(worst_p < 0.005f);
    REQUIRE(worst_d < 0.002f);
    // a straight road that jumps back at its end: the last metre runs to the END, not across to the start
    npc::Road line;
    line.length = 500.0f;
    line.at = [](float s, glm::vec3& pos, glm::vec2& dir) { pos = glm::vec3(0.0f, 0.0f, s); dir = glm::vec2(0.0f, 1.0f); return true; };
    const npc::Road lt = npc::road_table(line);
    glm::vec3 p; glm::vec2 d;
    REQUIRE(lt.at(499.6f, p, d));
    REQUIRE(p.z > 499.0f);
}

// ================================================================ THE NPC WORLD UNDER THE BRAIN
#include "npc/npc.h"
#include "npc/vehicle_space.h"

#include <algorithm>
#include <sstream>
#include <string>

namespace {
// A circle of 2 km round whose west-most point lies at (40, 0) (tests/test_npc.cpp's road).
npc::Road ring() {
    npc::Road r;
    r.length = 2000.0f;
    r.at = [](float s, glm::vec3& pos, glm::vec2& dir) {
        const float R = 2000.0f / 6.2831853f, a = s / R;
        pos = glm::vec3(40.0f + R - R * std::cos(a), 0.0f, R * std::sin(a));
        dir = glm::vec2(std::sin(a), std::cos(a));
        return true;
    };
    return r;
}
glm::vec3 ring_pt(float s, float off = 0.0f, glm::vec2* dir = nullptr) {
    glm::vec3 p; glm::vec2 d;
    ring().at(s, p, d);
    if (dir) *dir = d;
    return p + glm::vec3(-d.y, 0.0f, d.x) * off;
}
bool drives(const npc::View& v) { return v.kind == npc::Kind::Car && !v.hidden && v.pos.y > -1000.0f; }
}  // namespace

TEST_CASE("brain world: a road with a player on it - every level at once, far cars keep driving, nothing overlaps", "[npc][brain][brain_world]") {
    npc::VehicleSpace space;
    npc::World w;
    w.set_space(&space);
    w.set_road(ring());
    w.populate(5, 30);
    const glm::vec3 eye = ring_pt(0.0f);
    std::vector<glm::vec3> last;
    std::vector<float> way;
    int most[3] = { 0, 0, 0 };
    for (int s = 0; s < 1800; ++s) {
        w.set_eyes({ eye });
        w.update(npc::kStep);
        const std::vector<npc::View>& v = w.state();
        if (last.size() < v.size()) { last.resize(v.size()); way.resize(v.size(), 0.0f); for (size_t i = 0; i < v.size(); ++i) last[i] = v[i].pos; }
        for (size_t i = 0; i < v.size(); ++i) { if (drives(v[i])) way[i] += glm::distance(last[i], v[i].pos); last[i] = v[i].pos; }
        const npc::Brain::Counts& c = w.brain().counts();
        for (int l = 0; l < 3; ++l) most[l] = std::max(most[l], c.level[l]);
        if (s % 10 == 0) REQUIRE(space.overlaps() == 0);
    }
    REQUIRE(most[0] > 0); REQUIRE(most[1] > 0); REQUIRE(most[2] > 5);       // (the ring is 640 m across: most of it is far from one player)
    REQUIRE(w.sane());
    const std::vector<npc::View>& v = w.state();
    int cars = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        if (!drives(v[i]) || v[i].pose != npc::Pose::Drive) continue;
        ++cars;
        INFO("car " << i << " drove " << way[i] << " m in three minutes, level " << w.level(int(i)));
        REQUIRE(way[i] > 1200.0f);                           // (a slow driver's 12 m/s is 2 km in that time)
    }
    REQUIRE(cars >= 20);
}

TEST_CASE("brain world: what is shown of a car never jumps - a player driving round, and one who appears beside a far car", "[npc][brain][brain_world]") {
    npc::VehicleSpace space;
    npc::World w;
    w.set_space(&space);
    w.set_road(ring());
    w.populate(9, 30);
    std::vector<npc::View> was;
    float worst = 0.0f; int promoted = 0;
    std::vector<int> lv;
    auto step = [&](glm::vec3 eye, glm::vec2 look) {
        w.set_eyes({ eye }); w.set_eye_dirs({ look });
        w.update(npc::kStep);
        const std::vector<npc::View>& v = w.state();
        if (lv.size() < v.size()) lv.resize(v.size(), 0);
        for (size_t i = 0; i < v.size() && i < was.size(); ++i) {
            const int l = w.level(int(i));
            if (drives(v[i]) && l < lv[i]) ++promoted;
            lv[i] = l;
            if (!drives(v[i]) || !drives(was[i])) continue;
            const float d = glm::distance(v[i].pos, was[i].pos);
            const float allowed = std::max({ std::abs(v[i].speed), std::abs(was[i].speed), 3.0f }) * npc::kStep * 1.3f + 0.6f;
            worst = std::max(worst, d - allowed);
            INFO("car " << i << " shown " << d << " m further in one step at " << v[i].speed << " m/s (was " << was[i].speed << "), level " << l);
            REQUIRE(d <= allowed);
        }
        was = v;
    };
    // a player driving round the ring at 35 m/s, the way he looks
    for (int s = 0; s < 1200; ++s) { glm::vec2 d; const glm::vec3 e = ring_pt(float(s) * 3.5f, -1.9f, &d); step(e, d); }
    REQUIRE(promoted > 20);                                  // (cars came nearer and were promoted, again and again)
    // ... who then is suddenly somewhere else: beside the car that is furthest from him
    for (int rounds = 0; rounds < 4; ++rounds) {
        const glm::vec3 from = ring_pt(float(rounds) * 500.0f);
        for (int s = 0; s < 60; ++s) step(from, glm::vec2(0.0f));
        int far_car = -1; float fd = 0.0f;
        for (size_t i = 0; i < was.size(); ++i) if (drives(was[i]) && was[i].pose == npc::Pose::Drive && glm::distance(was[i].pos, from) > fd) { fd = glm::distance(was[i].pos, from); far_car = int(i); }
        REQUIRE(far_car >= 0);
        REQUIRE(w.level(far_car) != int(Lod::Full));
        const glm::vec3 beside = was[size_t(far_car)].pos + glm::vec3(8.0f, 0.0f, 0.0f);
        step(beside, glm::vec2(0.0f));
        REQUIRE(w.level(far_car) == int(Lod::Full));          // (at once)
        for (int s = 0; s < 50; ++s) step(beside, glm::vec2(0.0f));
    }
    REQUIRE(worst <= 0.0f);
    REQUIRE(w.sane());
}

TEST_CASE("brain world: a queue that formed far away is that queue when a player arrives", "[npc][brain][brain_world]") {
    npc::VehicleSpace space;
    npc::World w;
    w.set_space(&space);
    w.set_road(ring());
    w.populate(7, 0);
    // both lanes shut at s = 1000 (two cars left across the road), four cars on their way there
    npc::Obstacle a, b;
    a.id = 1; a.pos = ring_pt(1000.0f, 1.9f); b.id = 2; b.pos = ring_pt(1000.0f, -1.9f);
    { glm::vec2 d; ring_pt(1000.0f, 0.0f, &d); a.yaw = b.yaw = std::atan2(d.x, -d.y); }
    std::vector<int> cars;
    for (float s : { 600.0f, 650.0f, 700.0f, 750.0f }) cars.push_back(w.add_car(s, 1, 20.0f));
    for (int c : cars) REQUIRE(c >= 0);
    const glm::vec3 far_eye = ring_pt(0.0f);                 // 640 m from the place
    for (int s = 0; s < 300; ++s) { w.set_eyes({ far_eye }); w.set_obstacles({ a, b }); w.update(npc::kStep); }
    // the queue: all four stand before it, in the order they came, a car's length and more apart - and none in full detail
    std::vector<glm::vec3> stood;
    for (int c : cars) {
        const npc::View& v = w.state()[size_t(c)];
        INFO("car " << c << " at " << v.pos.x << ", " << v.pos.z << " speed " << v.speed << " level " << w.level(c));
        REQUIRE(std::abs(v.speed) < 0.3f);
        REQUIRE(glm::distance(v.pos, a.pos) < 90.0f);
        REQUIRE(w.level(c) != int(Lod::Full));
        stood.push_back(v.pos);
    }
    for (size_t i = 0; i + 1 < stood.size(); ++i) {
        REQUIRE(glm::distance(stood[i], stood[i + 1]) > 4.5f);
        REQUIRE(glm::distance(stood[i], a.pos) > glm::distance(stood[i + 1], a.pos));      // (who started further back stands further back)
    }
    REQUIRE(space.overlaps() == 0);
    // a player arrives beside it
    const glm::vec3 near_eye = ring_pt(960.0f, 14.0f);
    for (int s = 0; s < 30; ++s) {
        w.set_eyes({ near_eye }); w.set_obstacles({ a, b }); w.update(npc::kStep);
        for (size_t i = 0; i < cars.size(); ++i) {
            const npc::View& v = w.state()[size_t(cars[i])];
            INFO("step " << s << " car " << cars[i] << " is " << glm::distance(v.pos, stood[i]) << " m from where it stood");
            REQUIRE(glm::distance(v.pos, stood[i]) < 0.5f);  // (it stands where it stood: not put anywhere, not reset)
        }
        REQUIRE(space.overlaps() == 0);
    }
    for (int c : cars) REQUIRE(w.level(c) == int(Lod::Full));
}

TEST_CASE("brain world: the same seed, the same players and the same steps give the same world", "[npc][brain][brain_world]") {
    auto run = [](std::vector<npc::View>& out) {
        npc::VehicleSpace space;
        npc::World w;
        w.set_space(&space);
        w.set_road(ring());
        w.populate(11, 30);
        for (int s = 0; s < 900; ++s) {
            glm::vec2 d; const glm::vec3 e = ring_pt(float(s) * 2.0f, 3.0f, &d);
            w.set_eyes({ e, ring_pt(1200.0f, 30.0f) }); w.set_eye_dirs({ d, glm::vec2(0.0f) });
            w.update(npc::kStep);
        }
        out = w.state();
    };
    std::vector<npc::View> a, b;
    run(a); run(b);
    REQUIRE(a.size() == b.size());
    for (size_t i = 0; i < a.size(); ++i) {
        REQUIRE(a[i].pos == b[i].pos);
        REQUIRE(a[i].yaw == b[i].yaw);
        REQUIRE(a[i].speed == b[i].speed);
        REQUIRE(a[i].hidden == b[i].hidden);
    }
}

// ---------------------------------------------------------------- the commuters under the brain
namespace {
// tests/test_npc.cpp's small site west of the ring and its commuters' world: a home at the site, an aisle with bays
// beside the ring between 500 and 700 m.
const char* kBrainSite =
    "node w_a -6 0 0\nnode w_b -6 0 10\nnode shop -12 0 10\nnode till -14 0 6\nnode fc 3 0 0\nnode pump13a 10 0 -3\nnode pump13b 10 0 2\n"
    "link w_a w_b\nlink w_b shop\nlink shop till\nlink w_a fc\nlink fc pump13a\nlink fc pump13b\n"
    "seat booth -13 0.5 12 0\nseat booth -13 0.5 13 3.1416\nseat stool -15 0.8 11 1.57\nseat picnic -8 0.5 -6 0\nseat bench -7 0.5 -8 0\nseat chair -14 0.5 14 0\n"
    "spot browse -12 0 8 0\nspot browse -11 0 8 0\nspot pay -14 0 6 1.57\nspot cashier -16 0 6 -1.57\nspot cook -18 0 12 0\nspot serve -16 0 12 0\n"
    "bay -1.25 0 -4 -1.5708\nbay -1.25 0 0 -1.5708\nbay -1.25 0 4 -1.5708\n"
    "stop pump13a 13 0 -2.4 3.1416\nstop pump13b 13 0 2.4 3.1416\n"
    "path in13 38.1 0 -16\npath in13 30 0 -6\npath in13 22 0 -8\npath in13 14 0 -8\npath in13 13 0 -2.4\n"
    "path mid13 13 0 -2.4\npath mid13 13 0 2.4\n"
    "path out13 13 0 2.4\npath out13 14 0 9\npath out13 24 0 8\npath out13 30 0 6\npath out13 38.1 0 17\n"
    "path inpark 38.1 0 -16\npath inpark 30 0 -6\npath inpark 20 0 -12\npath inpark 4 0 -12\npath inpark 3.3 0 -9\n"
    "path aisle 3.3 0 -9\npath aisle 3.3 0 9\n"
    "path outpark 3.3 0 9\npath outpark 8 0 12\npath outpark 24 0 9\npath outpark 30 0 6\npath outpark 38.1 0 17\n";

void brain_commute_world(npc::World& w, int n) {
    REQUIRE(w.load_site_text(kBrainSite, glm::vec3(0.0f)));
    w.set_road(ring());
    auto sst = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
    npc::CommuteSetup S;
    npc::CommuteLane in; in.name = "site:inpark+aisle"; in.v_max = 4.2f;
    npc::CommuteLane out; out.name = "site:outpark"; out.v_max = 4.2f; out.minor = true;
    npc::CommuteLane aisle; aisle.name = "aisle"; aisle.v_max = 5.0f; aisle.minor = true;
    for (float s = 500.0f; s <= 700.0f; s += 2.0f) aisle.pts.push_back(ring_pt(s, 1.9f - 25.0f * sst(500.0f, 545.0f, s) * (1.0f - sst(655.0f, 700.0f, s))));
    npc::CommuteLane turn; turn.name = "site-turn:inpark"; turn.v_max = 6.0f; turn.minor = true;
    S.lanes = { in, out, aisle, turn };
    S.homes.push_back({ "station", 1, 0, 1.0f });
    for (float s = 560.0f; s <= 640.0f; s += 2.6f) {
        glm::vec2 d;
        const glm::vec3 p = ring_pt(s, 1.9f - 25.0f - 5.25f, &d);
        const glm::vec2 left(d.y, -d.x);
        S.bays.push_back({ p, std::atan2(left.x, -left.y), 2 });
    }
    for (int k = 0; k < 6; ++k) S.walk.push_back(ring_pt(600.0f, 1.9f - 25.0f - 4.0f * float(k)));
    REQUIRE(w.set_commute(S, n));
    w.populate(3, 0);                                        // (no traffic of the world's own: the commuters alone - two of the site's visitors backing out of
                                                             //  their bays at once hold each other for good in this small site, in full detail too)
}
struct CommuteRun { std::string log; npc::World::CommuteCount n; int overlaps = 0; int far_most = 0, medium_most = 0; bool sane = false; std::string census; };
// Forty minutes of the commuters' day; `eye`: a player there (null: nobody - everything in full detail).
CommuteRun commute_run(const glm::vec3* eye) {
    npc::VehicleSpace space;
    npc::World w;
    w.set_space(&space);
    brain_commute_world(w, 12);
    CommuteRun r;
    for (int s = 0; s < 24000; ++s) {
        if (eye) w.set_eyes({ *eye });
        w.update(npc::kStep);
        if (s % 20 == 0) r.overlaps = std::max(r.overlaps, space.overlaps());
        if (s % 50 == 0) { const std::string l = w.commute_log(); if (r.log.size() < 6000) { std::istringstream is(l); for (std::string ln; std::getline(is, ln);) if (ln.find("plans ") == std::string::npos) r.log += ln.substr(0, 230) + "\n"; } }
        int lv[3] = { 0, 0, 0 };
        if (s % 10 == 0) {
            const std::vector<npc::View>& v = w.state();
            for (size_t i = size_t(npc::kMaxAgents); i < v.size(); i += 2) if (drives(v[i]) && v[i].pose == npc::Pose::Drive) ++lv[std::min(w.level(int(i)), 2)];
            r.far_most = std::max(r.far_most, lv[2]); r.medium_most = std::max(r.medium_most, lv[1]);
        }
    }
    r.n = w.commute_count();
    r.sane = w.sane();
    r.census = w.commute_census();
    r.log += w.describe_site();
    { const std::vector<npc::View>& v = w.state(); for (size_t i = 0; i < size_t(npc::kMaxAgents) && i < v.size(); ++i) if (v[i].kind == npc::Kind::Car && !v[i].hidden && glm::distance(v[i].pos, glm::vec3(0.0f)) < 60.0f) r.log += "car " + std::to_string(i) + " level " + std::to_string(w.level(int(i))) + " pose " + std::to_string(int(v[i].pose)) + " at " + std::to_string(v[i].pos.x) + " " + std::to_string(v[i].pos.z) + " v " + std::to_string(v[i].speed) + ";  "; }
    return r;
}
}  // namespace

TEST_CASE("brain world: commuters far from every player still drive to work and home - as many trips, nothing overlaps", "[npc][brain][brain_world][commute]") {
    const CommuteRun full = commute_run(nullptr);
    // a player on the far side of the ring: 630 m from the car park, 450 m from the commuters' home
    const glm::vec3 eye = ring_pt(1500.0f, 20.0f);
    const CommuteRun far = commute_run(&eye);
    INFO("in full detail: " << full.census);
    INFO("with a player far off: " << far.census);
    INFO(far.log);
    INFO("levels of the commuters' cars on the road, the most at once: " << far.medium_most << " medium, " << far.far_most << " far");
    REQUIRE(full.n.trips >= 4);
    REQUIRE(far.far_most + far.medium_most >= 3);            // (they were not in full detail)
    REQUIRE(far.far_most >= 1);
    REQUIRE(far.n.trips * 10 >= full.n.trips * 7);           // the day goes on at its pace
    REQUIRE(far.n.stuck <= std::max(full.n.stuck + 3, 5));
    REQUIRE(far.n.off_road == 0);
    REQUIRE(far.n.wrong_way == 0);
    REQUIRE(far.overlaps == 0);                              // no vehicle in another, at any level
    REQUIRE(full.overlaps == 0);
    REQUIRE(far.sane);
}
